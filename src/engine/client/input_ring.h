#ifndef ENGINE_CLIENT_INPUT_RING_H
#define ENGINE_CLIENT_INPUT_RING_H

#include <array>
#include <cstddef>
#include <cstdint>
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
		int64_t m_Time;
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
	std::array<bool, Capacity> m_aValid{};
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
		if(!m_aValid[m_Next])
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
		m_aValid.fill(false);
		AdvanceRevision();
	}

	size_t NextSlot() const { return m_Next; }
	uint64_t Revision() const { return m_Revision; }
	int *WriteBuffer() { return m_aaData[m_Write]; }

	void Publish(int Tick, STiming Timing)
	{
		Evict();
		m_aValid[m_Next] = Tick != -1;
		if(Tick != -1)
		{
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
			++m_Count;
		}
		m_Next = (m_Next + 1) % Capacity;
		m_Write = (m_Write + 1) % (Capacity + 1);
		AdvanceRevision();
	}

	// 服务器反馈只允许精确匹配，不能使用之前按住的输入对应的发送时间。
	const STiming *SentAt(int Tick) const
	{
		const size_t End = After(Tick);
		if(!End || Key(End - 1).m_Tick != Tick)
			return nullptr;
		return &m_aTiming[Key(End - 1).m_Slot];
	}

	const int *Latest(int Tick) const
	{
		const size_t End = After(Tick);
		return End ? m_aaData[Key(End - 1).m_Data] : nullptr;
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
