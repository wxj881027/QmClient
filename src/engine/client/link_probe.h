#ifndef ENGINE_CLIENT_LINK_PROBE_H
#define ENGINE_CLIENT_LINK_PROBE_H

#include <engine/shared/uuid_manager.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>

class CLinkProbeTracker
{
	struct CPending
	{
		CUuid m_Id = {};
		int64_t m_SentTime = -1;
		bool m_Confirmed = false;
	};

	std::array<CPending, 64> m_aPending = {};
	// 保留从低槽位开始分配、确认同 ID 首项的顺序。最早发送时间只控制是否需结算，
	// 时间窗到期判断独立进行，即使当前没有在途样本也能发布统计。
	uint64_t m_Occupied = 0;
	int64_t m_OldestSentTime = 0;
	int64_t m_LastFrameTime = -1;
	int64_t m_WindowStart = 0;
	uint64_t m_WindowSamples = 0;
	uint64_t m_WindowUnconfirmed = 0;
	uint64_t m_LastWindowSamples = 0;
	uint64_t m_TotalSamples = 0;
	uint64_t m_TotalUnconfirmed = 0;
	uint64_t m_TotalIgnored = 0;
	float m_UnconfirmedPercent = 0.0f;
	bool m_HasEstimate = false;

public:
	void Reset(int64_t Now)
	{
		m_Occupied = 0;
		m_LastFrameTime = Now;
		m_WindowStart = Now;
		m_WindowSamples = 0;
		m_WindowUnconfirmed = 0;
		m_LastWindowSamples = 0;
		m_TotalSamples = 0;
		m_TotalUnconfirmed = 0;
		m_TotalIgnored = 0;
		m_UnconfirmedPercent = 0.0f;
		m_HasEstimate = false;
	}

	void OnFrame(int64_t Now, int64_t Frequency)
	{
		// 主线程暂停期间无法判断回复何时到达，取消在途样本并冻结窗口时钟。
		if(m_LastFrameTime >= 0 && Now - m_LastFrameTime > Frequency / 4)
		{
			m_TotalIgnored += std::popcount(m_Occupied);
			m_Occupied = 0;
			m_WindowStart += Now - m_LastFrameTime;
		}
		m_LastFrameTime = Now;
	}

	bool RecordSent(const CUuid &Id, int64_t Now)
	{
		const uint64_t Free = ~m_Occupied;
		if(Now < 0 || !Free)
			return false;
		const int Slot = std::countr_zero(Free);
		if(!m_Occupied || Now < m_OldestSentTime)
			m_OldestSentTime = Now;
		m_aPending[Slot] = {Id, Now, false};
		m_Occupied |= uint64_t{1} << Slot;
		return true;
	}

	bool Confirm(const CUuid &Id)
	{
		for(uint64_t Slots = m_Occupied; Slots; Slots &= Slots - 1)
		{
			auto &Pending = m_aPending[std::countr_zero(Slots)];
			if(Pending.m_Id == Id)
			{
				Pending.m_Confirmed = true;
				return true;
			}
		}
		return false;
	}

	void Update(int64_t Now, int64_t Frequency, bool Drained = true)
	{
		// 成功和未确认样本都等满两秒再结算，避免窗口只提前计入快速回复。
		// 回复可能仍在本地队列中。沿用主线程停顿的容限，等待收空后再同时结算两类结果。
		// 持续积压时只丢弃超出容限的样本，避免积压本身触发额外上行副本。
		const int64_t Deadline = 2 * Frequency + (Drained ? 0 : Frequency / 4);
		if(m_Occupied && Now - m_OldestSentTime >= Deadline)
		{
			const uint64_t Previous = m_Occupied;
			m_Occupied = 0;
			for(uint64_t Slots = Previous; Slots; Slots &= Slots - 1)
			{
				const int Slot = std::countr_zero(Slots);
				const auto &Pending = m_aPending[Slot];
				if(Now - Pending.m_SentTime < Deadline)
				{
					if(!m_Occupied || Pending.m_SentTime < m_OldestSentTime)
						m_OldestSentTime = Pending.m_SentTime;
					m_Occupied |= uint64_t{1} << Slot;
					continue;
				}
				if(!Drained)
				{
					++m_TotalIgnored;
					continue;
				}
				m_WindowSamples++;
				m_TotalSamples++;
				if(!Pending.m_Confirmed)
				{
					m_WindowUnconfirmed++;
					m_TotalUnconfirmed++;
				}
			}
		}
		if(m_WindowSamples >= 10 && Now - m_WindowStart >= 10 * Frequency)
		{
			const float RawPercent = m_WindowUnconfirmed * 100.0f / m_WindowSamples;
			m_UnconfirmedPercent = m_HasEstimate ? 0.5f * RawPercent + 0.5f * m_UnconfirmedPercent : RawPercent;
			m_HasEstimate = true;
			m_LastWindowSamples = m_WindowSamples;
			m_WindowSamples = 0;
			m_WindowUnconfirmed = 0;
			m_WindowStart = Now;
		}
	}

	bool HasEstimate() const { return m_HasEstimate; }
	float UnconfirmedPercent() const { return m_UnconfirmedPercent; }
	uint64_t WindowSamples() const { return m_HasEstimate ? m_LastWindowSamples : m_WindowSamples; }
	uint64_t TotalSamples() const { return m_TotalSamples; }
	uint64_t TotalUnconfirmed() const { return m_TotalUnconfirmed; }
	uint64_t TotalIgnored() const { return m_TotalIgnored; }

	int Copies(int Limit) const
	{
		int AutoDup = 1;
		if(m_HasEstimate)
		{
			if(m_UnconfirmedPercent > 10.0f)
				AutoDup = 3;
			else if(m_UnconfirmedPercent >= 2.0f)
				AutoDup = 2;
		}
		return std::min(AutoDup, Limit);
	}
};

#endif
