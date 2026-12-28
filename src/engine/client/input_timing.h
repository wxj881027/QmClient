#ifndef ENGINE_CLIENT_INPUT_TIMING_H
#define ENGINE_CLIENT_INPUT_TIMING_H

#include "enums.h"
#include "qm_input_margin.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>

// 两个连接发送的输入可以指向同一个服务器 tick。各自的到达余量都有效，
// 但重复修正共享时钟会使双开时的调速依赖回包顺序和包数。
class CInputTiming
{
	using TTime = std::chrono::nanoseconds;
	using TMs = std::chrono::milliseconds;

	struct SConnection
	{
		CQmInputMargin m_Margin;
		int m_LastTick = -1;
		TTime m_LastCritical{};
		int m_LastRequiredMs = 0;
		TTime m_ReserveUntil{};
		TTime m_Reserve{};

		void Observe(int Tick, int SentMs, int LeftMs, TTime Now)
		{
			m_Margin.Observe(Tick, SentMs, LeftMs, Now);
			if(LeftMs >= 2)
				return;
			// 一次卡顿不增加网络延迟。半秒内两份不同输入都险些错过时，以较小的证据补足余量。
			const int RequiredMs = (int)std::clamp<int64_t>((int64_t)SentMs - LeftMs + 2, 1, 300);
			if(m_LastRequiredMs && Now >= m_LastCritical && Now - m_LastCritical <= TMs(500))
			{
				const TTime Confirmed = TMs(std::min(m_LastRequiredMs, RequiredMs));
				m_Reserve = std::max(Reserve(Now), Confirmed);
				m_ReserveUntil = Now + TMs(2000);
			}
			m_LastCritical = Now;
			m_LastRequiredMs = RequiredMs;
		}

		TTime Reserve(TTime Now) const
		{
			const auto Decay = std::max(TTime::zero(), Now - m_ReserveUntil) / 150;
			return std::max(TTime::zero(), m_Reserve - Decay);
		}
	};
	std::array<SConnection, NUM_DUMMIES> m_aConnections{};
	int m_LastClockTick = -1;
	bool m_Precision = false;
	bool m_HasHistory = false;
	bool m_Smooth = false;
	int m_LastBaseMs = 0;
	TTime m_LastUpdate{};
	TTime m_Applied{};

public:
	struct SReply
	{
		bool m_Fresh;
		bool m_CorrectClock;
	};

	void Reset() { *this = {}; }
	void SetPrecision(bool Enabled)
	{
		if(Enabled != m_Precision)
		{
			Reset();
			m_Precision = Enabled;
		}
	}

	void DisconnectDummy() { m_aConnections[1] = {}; }

	void ClearMargin()
	{
		if(!m_HasHistory)
			return;
		m_HasHistory = false;
		m_LastBaseMs = 0;
		for(auto &Connection : m_aConnections)
		{
			const int LastTick = Connection.m_LastTick;
			Connection = {};
			Connection.m_LastTick = LastTick;
		}
		m_Applied = {};
		m_LastUpdate = {};
	}

	SReply Observe(int Slot, int Tick, int SentMs, int LeftMs, TTime Now, bool Adaptive, bool Dual)
	{
		auto &Connection = m_aConnections[Slot];
		m_HasHistory |= Adaptive;
		if(!m_Precision)
		{
			if(Adaptive && Slot == 0 && !Dual)
				Connection.m_Margin.Observe(Tick, SentMs, LeftMs, Now);
			return {true, true};
		}
		if(Tick <= Connection.m_LastTick)
			return {false, false};
		Connection.m_LastTick = Tick;
		if(Adaptive)
			Connection.Observe(Tick, SentMs, LeftMs, Now);
		const bool CorrectClock = Tick > m_LastClockTick;
		m_LastClockTick = std::max(m_LastClockTick, Tick);
		return {true, CorrectClock};
	}

	TTime Apply(int BaseMs, int EstimateMs, TTime Now, bool ConnectionProblems, bool Smooth, bool Dual, bool Unstable)
	{
		if(m_Precision && m_LastBaseMs > 0 && (m_Smooth != Smooth || m_LastBaseMs != BaseMs))
			ClearMargin();
		m_HasHistory = true;
		m_Smooth = Smooth;
		m_LastBaseMs = BaseMs;
		if(!m_Precision)
		{
			auto &Margin = m_aConnections[0].m_Margin;
			if(Unstable)
				Margin.RestartWarmup(Now);
			m_Applied = Margin.Apply(BaseMs, EstimateMs, Now, ConnectionProblems || Smooth || Dual);
			return m_Applied;
		}

		TTime Target = TMs(BaseMs);
		// 只使用实际收包余量。单次波动最多加一个 tick 以内，平滑开关仍由原时钟处理。
		const TTime Limit = TMs(std::min(300, EstimateMs + 1000 / SERVER_TICK_SPEED - 1));
		for(int Slot = 0; Slot < (Dual ? NUM_DUMMIES : 1); ++Slot)
		{
			auto &Connection = m_aConnections[Slot];
			if(Unstable)
				Connection.m_Margin.RestartWarmup(Now);
			Target = std::max(Target, Connection.m_Margin.Apply(BaseMs, EstimateMs, Now, ConnectionProblems || Smooth));
			if(!Smooth)
				Target = std::max(Target, std::min(Connection.Reserve(Now), Limit));
		}

		if(m_Applied != TTime::zero() && Now >= m_LastUpdate)
		{
			// 即使两条连接在同一帧恢复，也不能因骤减边距把预测时钟拨回上一个 tick。
			const TTime Elapsed = Now - m_LastUpdate;
			Target = std::max(Target, m_Applied - Elapsed / 8);
		}
		m_LastUpdate = Now;
		m_Applied = Target;
		return Target;
	}
};

#endif
