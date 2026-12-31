#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SMOOTHNESS_SAMPLES_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SMOOTHNESS_SAMPLES_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace qm_smoothness
{
	// 设备回报可能晚于交换缓冲，也可能因交换链重建缺失。图形线程独写，退出后按帧号合并。
	struct SGpuCompletion
	{
		uint64_t m_Sequence = 0;
		uint64_t m_Submit = 0;
		uint64_t m_Start = 0;
		uint64_t m_End = 0;
		uint64_t m_DurationNs = 0;
		uint64_t m_DeviationNs = 0;
	};

	struct SGpuTarget
	{
		SGpuCompletion *m_pSlot = nullptr;
		uint64_t m_Sequence = 0;

		void Complete(uint64_t Submit, uint64_t DurationNs, uint64_t Start, uint64_t End, uint64_t DeviationNs) const
		{
			if(m_pSlot && m_Sequence > m_pSlot->m_Sequence)
				*m_pSlot = {m_Sequence, Submit, Start, End, DurationNs, DeviationNs};
		}
	};

	// 首次开启时分配。槽位地址固定，序号从 1 开始，回绕后仅保留最新样本。
	template<typename T, size_t Capacity>
	class CRing
	{
		static_assert(Capacity > 0);
		std::unique_ptr<T[]> m_pRows = std::make_unique<T[]>(Capacity);
		uint64_t m_Written = 0;

	public:
		T &Append()
		{
			T &Row = m_pRows[m_Written++ % Capacity];
			Row = {};
			return Row;
		}

		// 后续快照按序号回填。槽位一旦回绕，旧序号不能写到下一轮的帧。
		T *Find(uint64_t Sequence)
		{
			return Sequence && Sequence <= m_Written && m_Written - Sequence < Capacity ?
				       &m_pRows[(Sequence - 1) % Capacity] :
				       nullptr;
		}

		uint64_t Written() const { return m_Written; }
		size_t Size() const { return std::min<uint64_t>(m_Written, Capacity); }
		const T &At(size_t Index) const { return m_pRows[(m_Written - Size() + Index) % Capacity]; }
	};

	// 只有主线程读写。每次循环重新开始，未经过的阶段不沿用上次数字。
	struct SLoop
	{
		enum EStep
		{
			INPUT,
			NETWORK_START,
			NETWORK_END,
			GAME_UPDATE,
			PREDICTION_END,
			UPDATE_END,
			COUNT
		};
		int64_t m_Start = 0;
		std::array<int64_t, COUNT> m_aElapsed{};

		void Start(int64_t Now)
		{
			m_Start = Now;
			m_aElapsed.fill(-1);
		}

		void Mark(EStep Step, int64_t Now)
		{
			if(Now >= m_Start)
				m_aElapsed[Step] = Now - m_Start;
		}
	};

	// 每个物理连接独立配对。网络回报只说明服务器给过这一拍的到达余量，
	// 不能把未匹配回报当成丢包，也不能把回报当成物理已执行的证明。
	struct SDelivery
	{
		int m_Slot;
		int m_Tick;
		int64_t m_Sent;
		int m_Direction;
		int m_Hook;
		int m_Jump;
		int m_Fire = 0; // 保留发包时的完整按键计数，同一锤的补发仍使用相同计数。
		int64_t m_Received = -1;
		int m_MarginMs = 0;
		int m_LeftMs = 0;
	};

	template<size_t Capacity>
	class CDeliveries : public CRing<SDelivery, Capacity>
	{
		// 回报只能引用尚在输入历史里的拍。标签冲突或已被覆盖时直接丢弃。
		std::array<std::array<uint64_t, 256>, 2> m_aaLatest{};

	public:
		void Sent(int Slot, int Tick, int64_t At, int Direction, int Hook, int Jump, int Fire = 0)
		{
			if(static_cast<size_t>(Slot) >= m_aaLatest.size() || At < 0 || Tick < 0)
				return;
			this->Append() = {Slot, Tick, At, Direction, Hook, Jump, Fire};
			auto &aLatest = m_aaLatest[Slot];
			aLatest[Tick % aLatest.size()] = this->Written();
		}

		void Feedback(int Slot, int Tick, int64_t Sent, int64_t Received, int MarginMs, int LeftMs)
		{
			if(static_cast<size_t>(Slot) >= m_aaLatest.size() || Tick < 0 || Received < Sent)
				return;
			const auto &aLatest = m_aaLatest[Slot];
			auto *pDelivery = this->Find(aLatest[Tick % aLatest.size()]);
			if(!pDelivery || pDelivery->m_Tick != Tick || pDelivery->m_Sent != Sent || pDelivery->m_Received >= 0)
				return;
			pDelivery->m_Received = Received;
			pDelivery->m_MarginMs = MarginMs;
			pDelivery->m_LeftMs = LeftMs;
		}

		void WriteCsv(auto &Out) const
		{
			Out << "slot,tick,sent_ns,direction,hook,jump,received_ns,margin_ms,left_ms,fire\n";
			for(size_t i = 0; i < this->Size(); ++i)
			{
				const auto &D = this->At(i);
				Out << D.m_Slot << ',' << D.m_Tick << ',' << D.m_Sent << ',' << D.m_Direction << ',' << D.m_Hook << ','
				    << D.m_Jump << ',' << D.m_Received << ',' << D.m_MarginMs << ',' << D.m_LeftMs << ',' << D.m_Fire << '\n';
			}
		}
	};

	// 先按 SDL 队列顺序配对，只有绑定实际改变移动方向才进入等待绘制状态。
	class CInputSamples
	{
		struct SKey
		{
			int m_Key;
			bool m_Down;
			int64_t m_Time;
		};
		std::array<SKey, 64> m_aKeys{};
		uint32_t m_Count = 0;
		size_t m_Read = 0;
		size_t m_End = 0;
		int m_Dummy = -1;
		int m_Direction = 0;
		int m_LastDrawn = 0;
		int64_t m_KeyTime = 0;
		int64_t m_MouseTime = 0;

	public:
		void Key(uint32_t Count, int Code, bool Down, int64_t Time)
		{
			if(Count != m_Count)
			{
				m_Count = Count;
				m_Read = m_End = 0;
			}
			if(m_End < m_aKeys.size())
				m_aKeys[m_End++] = {Code, Down, Time};
		}

		int64_t TakeKey(uint32_t Count, int Code, bool Down)
		{
			if(Count == m_Count && m_Read < m_End && m_aKeys[m_Read].m_Key == Code && m_aKeys[m_Read].m_Down == Down)
				return m_aKeys[m_Read++].m_Time;
			return 0;
		}

		void Direction(int Dummy, int Value, int64_t Time)
		{
			m_KeyTime = Dummy == m_Dummy && Value != m_LastDrawn ? Time : 0;
			m_Direction = Value;
		}

		void Mouse(int Dummy, int64_t Time)
		{
			m_MouseTime = Dummy == m_Dummy ? Time : 0;
		}

		int64_t DrawPlayer(int Dummy, int Direction, int64_t Now)
		{
			if(m_Dummy != Dummy)
			{
				Reset();
				m_Dummy = Dummy;
			}
			m_LastDrawn = Direction;
			if(Direction != m_Direction)
				return 0;
			const int64_t Time = m_KeyTime;
			m_KeyTime = 0;
			return Time > 0 && Now >= Time && Now - Time <= 1'000'000'000 ? Time : 0;
		}

		int64_t DrawCursor(int Dummy)
		{
			const int64_t Time = m_MouseTime;
			m_MouseTime = 0;
			return Dummy == m_Dummy ? Time : 0;
		}

		void Reset()
		{
			m_KeyTime = m_MouseTime = 0;
			m_Dummy = -1;
			m_Read = m_End = 0;
		}
	};
}

#endif
