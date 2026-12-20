#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_PERF_MOUSE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_PERF_MOUSE_H

#include <algorithm>
#include <array>
#include <cstdint>

// 只在主线程采集。每个有本地准星绘制的提交帧取最后一次生效的鼠标采样。
// 记录阶段耗时，不记录鼠标坐标、按键或设备标识。
class CQmPerfMouse
{
public:
	class CDistribution
	{
		// 短间隔按 10 微秒分桶，超过 20 毫秒后按 1 毫秒分桶，分位数取桶上界。
		static constexpr int FINE_MS = 20;
		static constexpr int BINS_PER_MS = 100;
		static constexpr int FINE_BINS = FINE_MS * BINS_PER_MS;
		static constexpr int MAX_MS = 1000;
		std::array<uint32_t, FINE_BINS + MAX_MS - FINE_MS + 1> m_aBins{};
		uint64_t m_Count = 0;
		int64_t m_MaxNs = 0;

	public:
		void Record(int64_t Ns)
		{
			if(Ns < 0)
				return;
			if(Ns <= MAX_MS * 1'000'000)
			{
				constexpr int StepNs = 1'000'000 / BINS_PER_MS;
				const auto Bin = Ns <= FINE_MS * 1'000'000 ?
							 (Ns + StepNs - 1) / StepNs :
							 FINE_BINS + (Ns + 999'999) / 1'000'000 - FINE_MS;
				++m_aBins[Bin];
			}
			m_MaxNs = std::max(m_MaxNs, Ns);
			++m_Count;
		}

		uint64_t Count() const { return m_Count; }
		double MaxMs() const { return m_MaxNs / 1e6; }

		double PercentileMs(int Percent) const
		{
			if(m_Count == 0 || Percent < 1 || Percent > 100)
				return -1.0;
			uint64_t Remaining = (m_Count * Percent + 99) / 100;
			for(int i = 0; i < (int)m_aBins.size(); ++i)
			{
				if(Remaining <= m_aBins[i])
					return i <= FINE_BINS ? (double)i / BINS_PER_MS : FINE_MS + (i - FINE_BINS);
				Remaining -= m_aBins[i];
			}
			return -1.0; // 超过 1 秒的样本仍计入总数与最大值，不伪造分位数。
		}
	};

	CDistribution m_PollGap;
	CDistribution m_PollToRead;
	CDistribution m_ReadToCursor;
	CDistribution m_ReadToSwap;
	uint64_t m_Coalesced = 0;

	void Poll(int64_t Now)
	{
		m_GapNs = m_PollNs > 0 && Now >= m_PollNs ? Now - m_PollNs : -1;
		m_PollNs = Now;
	}

	void Motion(int Dummy, int64_t ReadNs)
	{
		if(m_PollNs <= 0 || ReadNs < m_PollNs)
			return;
		if(m_Dummy == Dummy)
			++m_Coalesced;
		m_Dummy = Dummy;
		m_ReadNs = ReadNs;
		m_ReadGapNs = m_GapNs;
		m_PollToReadNs = ReadNs - m_PollNs;
		m_CursorNs = 0;
	}

	void Cursor(int Dummy, int64_t Now)
	{
		if(Dummy == m_Dummy)
			m_CursorNs = Now;
	}

	void Swap(int Dummy, int64_t Now)
	{
		if(m_Dummy == Dummy && m_CursorNs >= m_ReadNs && m_ReadNs > 0 && Now >= m_CursorNs)
		{
			if(m_ReadGapNs >= 0)
				m_PollGap.Record(m_ReadGapNs);
			m_PollToRead.Record(m_PollToReadNs);
			m_ReadToCursor.Record(m_CursorNs - m_ReadNs);
			m_ReadToSwap.Record(Now - m_ReadNs);
		}
		m_Dummy = -1;
		m_CursorNs = 0;
	}

	void Interrupt()
	{
		m_Dummy = -1;
		m_PollNs = 0;
		m_CursorNs = 0;
	}

private:
	int m_Dummy = -1;
	int64_t m_PollNs = 0;
	int64_t m_GapNs = -1;
	int64_t m_ReadGapNs = -1;
	int64_t m_PollToReadNs = 0;
	int64_t m_ReadNs = 0;
	int64_t m_CursorNs = 0;
};

inline CQmPerfMouse &QmPerfMouse()
{
	static CQmPerfMouse s_Mouse;
	return s_Mouse;
}

#endif
