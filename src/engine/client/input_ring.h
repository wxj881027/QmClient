#ifndef ENGINE_CLIENT_INPUT_RING_H
#define ENGINE_CLIENT_INPUT_RING_H

#include <engine/client/enums.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <type_traits>

// 输入按发送序号占槽，按游戏 tick 读取。连续写入只移动首尾，时钟回调时只搬小索引。
// 同 tick 按槽号降序排列，区间的最后一项仍是原来从 0 开始扫描时最先命中的输入。
template<size_t Words, size_t Capacity = 200>
class CInputRing
{
	static_assert(Words > 0 && Capacity > 0);

public:
	struct STiming
	{
		int64_t m_PredictedTime;
		int64_t m_PredictionMargin;
		int64_t m_Time = -1;
		int64_t m_FrameAt = 0;

		// 预测位置来自取样帧，服务器余量来自实际收到输入时的时刻。改用提交时刻作起点，
		// 可抵消取样后到提交前的本地排队。结果直接投影到本帧，回包等待不能再加一次。
		int64_t ClockTarget(int64_t FrameTime, int64_t TimeLeft, bool Smooth) const
		{
			return m_PredictedTime + (FrameTime - m_Time) - TimeLeft + (Smooth ? m_PredictionMargin : 0);
		}
	};

private:
	using TIndex = std::conditional_t<(Capacity <= UINT16_MAX), uint16_t, size_t>;
	struct SKey
	{
		int m_Tick;
		TIndex m_Slot;
		TIndex m_Data;
	};
	std::array<SKey, Capacity> m_aOrder;
	std::array<STiming, Capacity> m_aTiming;
	// 写入槽始终在已发布的 Capacity 次输入之外。组包取消时不覆盖最旧输入，也不推进版本。
	int m_aaData[Capacity + 1][Words]{};
	// 最近成功提交的输入仍在已发布的槽里。下次发布、重建时钟或断线时取消其补发资格。
	size_t m_PacketWords = 0;
	int m_PacketTick = -1;
	int m_PacketAck = -1;
	int m_SampledTick = -1;
	bool m_SnapshotRequested = false;
	enum class ESlot : uint8_t
	{
		EMPTY,
		HELD,
		SENT,
	};
	std::array<ESlot, Capacity> m_aSlots{};
	std::array<SInputLink, Capacity> m_aLinks{};
	size_t m_Head = 0;
	size_t m_Count = 0;
	size_t m_Next = 0;
	size_t m_Write = 0;
	uint64_t m_Revision = 1;

	void AdvanceRevision()
	{
		if(++m_Revision == 0)
			++m_Revision;
	}

	size_t Index(size_t Offset) const
	{
		const size_t Pos = m_Head + Offset;
		return Pos >= Capacity ? Pos - Capacity : Pos;
	}
	const SKey &Key(size_t Offset) const { return m_aOrder[Index(Offset)]; }

	size_t After(int Tick) const
	{
		if(!m_Count || Key(m_Count - 1).m_Tick <= Tick)
			return m_Count;
		size_t Lo = 0, Hi = m_Count - 1;
		while(Lo < Hi)
		{
			const size_t Mid = Lo + (Hi - Lo) / 2;
			if(Key(Mid).m_Tick <= Tick)
				Lo = Mid + 1;
			else
				Hi = Mid;
		}
		return Lo;
	}

	void Evict()
	{
		if(m_aSlots[m_Next] == ESlot::EMPTY)
			return;
		size_t Pos = 0;
		while(Key(Pos).m_Slot != m_Next)
			++Pos;
		for(; Pos > 0; --Pos)
			m_aOrder[Index(Pos)] = Key(Pos - 1);
		m_Head = Index(1);
		--m_Count;
	}

public:
	void Reset()
	{
		m_Head = m_Count = m_Next = m_Write = 0;
		m_PacketWords = 0;
		m_SampledTick = -1;
		m_SnapshotRequested = false;
		m_aSlots.fill(ESlot::EMPTY);
		AdvanceRevision();
	}

	// 预测时钟重建后，旧输入仍可延续按住状态，旧发送时间却不能再校正新时钟。
	// 删除错误时间线上尚未到达的输入，保留发送槽位和分身强制发送的奇偶节奏。
	void Rebase(int FirstTick)
	{
		m_PacketWords = 0;
		m_SampledTick = -1;
		while(m_Count && Key(m_Count - 1).m_Tick >= FirstTick)
			m_aSlots[Key(--m_Count).m_Slot] = ESlot::EMPTY;
		for(size_t i = 0; i < m_Count; ++i)
			m_aSlots[Key(i).m_Slot] = ESlot::HELD;
		AdvanceRevision();
	}

	size_t NextSlot() const { return m_Next; }
	int LatestTick() const { return m_Count ? Key(m_Count - 1).m_Tick : -1; }
	uint64_t Revision() const { return m_Revision; }
	int *WriteBuffer() { return m_aaData[m_Write]; }

	void Publish(int Tick, STiming Timing, bool Sent = true, SInputLink Link = {})
	{
		m_PacketWords = 0;
		Evict();
		m_aSlots[m_Next] = ESlot::EMPTY;
		if(Tick != -1)
		{
			m_aSlots[m_Next] = Sent ? ESlot::SENT : ESlot::HELD;
			size_t Pos = m_Count;
			while(Pos)
			{
				const auto &Prev = Key(Pos - 1);
				if(Prev.m_Tick < Tick || (Prev.m_Tick == Tick && Prev.m_Slot > m_Next))
					break;
				m_aOrder[Index(Pos)] = Prev;
				--Pos;
			}
			m_aOrder[Index(Pos)] = {Tick, static_cast<TIndex>(m_Next), static_cast<TIndex>(m_Write)};
			m_aTiming[m_Next] = Timing;
			m_aLinks[m_Next] = Link;
			++m_Count;
		}
		m_Next = (m_Next + 1) % Capacity;
		m_Write = (m_Write + 1) % (Capacity + 1);
		AdvanceRevision();
	}

	// 收包阶段早于本帧输入分发。没有可复用载荷时只记请求，不在这里读取控制器。
	// 当拍已经采样过但处于空闲时，保留请求到下一拍，避免多消费一次短按或分身锤。
	void RequestSnapshot() { m_SnapshotRequested = true; }
	bool NeedsSample(int Tick) const { return m_SnapshotRequested && m_SampledTick != Tick; }

	bool BeginSample(int Tick, int Ack, bool RecoveryOnly = false)
	{
		// 仅补缺失连接时，已经恢复的快照会取消请求。没有读取控制器就不能占用本拍。
		if(Ack >= 0)
			m_SnapshotRequested = false;
		if(RecoveryOnly && !NeedsSample(Tick))
			return false;
		// 分身锤等控制器即使被要求同步也可能没有可发载荷。请求保留到发包成功或快照恢复。
		m_SampledTick = Tick;
		return m_SnapshotRequested;
	}

	template<typename TSend>
	void Send(int Tick, STiming Timing, int Ack, size_t Count, TSend &&Transmit, SInputLink Link = {})
	{
		if(!Count || Count > Words)
			return;
		const auto SentAt = Transmit(Ack, Tick, std::span<const int>(m_aaData[m_Write]).first(Count));
		const bool Sent = SentAt && *SentAt >= 0;
		Timing.m_Time = Sent ? *SentAt : -1;
		// 发送失败仍保留本地输入，但不能伪造网络回报样本。
		Publish(Tick, Timing, Sent, Link);
		m_SampledTick = Tick;
		m_SnapshotRequested = !Sent && Ack < 0;
		if(Sent)
		{
			m_PacketWords = Count;
			m_PacketTick = Tick;
			m_PacketAck = Ack;
		}
	}

	template<typename TSend>
	bool Resync(int Tick, TSend &&Transmit)
	{
		if(!m_PacketWords || Tick != m_PacketTick)
			return false;
		// 同一拍只补发一次。发送失败则允许下一个缺基准包重试，或由下次正常采样携带请求。
		if(m_PacketAck != -1)
		{
			// 读实际提交的槽，不能按拍号重新选取。一次补采样也可能复用同一拍。
			const size_t Previous = m_Write == 0 ? Capacity : m_Write - 1;
			const auto SentAt = Transmit(-1, Tick, std::span<const int>(m_aaData[Previous]).first(m_PacketWords));
			if(SentAt && *SentAt >= 0)
				m_PacketAck = -1;
		}
		m_SnapshotRequested = m_PacketAck != -1;
		return true;
	}

	// 换控后视角的预测拍可能落后于同一物理连接已经发出的输入。服务端同拍只取一个槽，
	// 不能再消费新的短按。空闲、提交失败和时钟重建后保留的按住状态都没有发送凭据。
	template<typename TSend>
	bool ReuseSubmitted(int Tick, int Ack, TSend &&Transmit)
	{
		if(!SentAt(Tick))
			return false;
		// 历史槽只证明该拍发过，只有最近一包仍保存确切长度。旧拍没有可重发载荷时，
		// 让下一拍带上快照请求，不能为此再次向控制器取样。
		m_SampledTick = Tick;
		if(Ack >= 0)
			m_SnapshotRequested = false;
		else if(m_SnapshotRequested)
			Resync(Tick, Transmit);
		return true;
	}

	// 服务器反馈只允许精确匹配，不能使用之前按住的输入对应的发送时间。
	const STiming *SentAt(int Tick) const
	{
		size_t End = After(Tick);
		while(End && Key(End - 1).m_Tick == Tick)
		{
			const size_t Slot = Key(--End).m_Slot;
			if(m_aSlots[Slot] == ESlot::SENT)
				return &m_aTiming[Slot];
		}
		return nullptr;
	}

	// 服务器只对首次超过已收 tick 的输入回报余量。重发跨过槽尾时，按发送先后
	// 选首份样本，不改变本地预测读取同 tick 输入的规则。
	const STiming *FirstSentAt(int Tick) const
	{
		size_t End = After(Tick);
		const STiming *pFirst = nullptr;
		while(End && Key(End - 1).m_Tick == Tick)
		{
			const size_t Slot = Key(--End).m_Slot;
			if(m_aSlots[Slot] != ESlot::SENT)
				continue;
			if(Slot >= m_Next)
				return &m_aTiming[Slot];
			if(!pFirst)
				pFirst = &m_aTiming[Slot];
		}
		return pFirst;
	}

	const STiming *FeedbackFor(int Tick, int64_t ReceivedAt, bool Precision) const
	{
		const STiming *pSent = Precision ? FirstSentAt(Tick) : SentAt(Tick);
		// 分块可能跨帧排队。时钟重建后即使重新发送同一拍，先前已入队的回包也不属于它。
		if(!Precision && pSent && ReceivedAt < pSent->m_Time)
			pSent = FirstSentAt(Tick);
		return pSent && pSent->m_Time >= 0 && ReceivedAt >= pSent->m_Time ? pSent : nullptr;
	}

	const int *Latest(int Tick) const
	{
		const size_t End = After(Tick);
		return End ? m_aaData[Key(End - 1).m_Data] : nullptr;
	}

	// 只有这一拍实际取样的动作才能随主控一起推迟。沿用旧包时分身没有新边沿。
	// 按 Latest 选中的同一槽位取来源，兼容同拍补发、重排和时钟重建。
	SInputLink LinkAt(int Tick) const
	{
		const size_t End = After(Tick);
		if(!End || Key(End - 1).m_Tick != Tick)
			return {};
		return m_aLinks[Key(End - 1).m_Slot];
	}

	void Range(int FirstTick, std::span<const int *> Inputs) const
	{
		size_t End = After(FirstTick);
		const int *pInput = End ? m_aaData[Key(End - 1).m_Data] : nullptr;
		int64_t Tick = FirstTick;
		for(auto &pOut : Inputs)
		{
			while(End < m_Count && Key(End).m_Tick <= Tick)
				pInput = m_aaData[Key(End++).m_Data];
			pOut = pInput;
			++Tick;
		}
	}
};

#endif
