#ifndef ENGINE_CLIENT_INPUT_TIMING_H
#define ENGINE_CLIENT_INPUT_TIMING_H

#include "enums.h"
#include "qm_input_margin.h"
#include "smooth_time.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>

// 两个连接发送的输入可以指向同一个服务器 tick。各自的到达余量都有效，
// 但重复修正共享时钟会使双开时的调速依赖回包顺序和包数。
class CInputTiming
{
	using TTime = std::chrono::nanoseconds;
	using TMs = std::chrono::milliseconds;

public:
	using SSentClock = CQmInputMargin::SSentClock;

	struct SLatency
	{
		TTime m_At{};
		float m_AverageMs = 0.0f;
		float m_JitterMs = 0.0f;
	};

private:
	struct SConnection
	{
		CQmInputMargin m_Margin;
		SLatency m_Latency;
		int m_LastTick = -1;
		TTime m_LastCritical{};
		int m_LastCriticalTick = -1;
		TTime m_LastRequired{};
		bool m_ClockAligned = false;
		bool m_Synchronized = false;
		TTime m_ReserveUntil{};
		TTime m_Reserve{};

		void Observe(int Tick, int SentMs, int LeftMs, TTime Now, std::optional<SSentClock> SentClock)
		{
			m_ClockAligned = SentClock.has_value();
			if(m_ClockAligned && !m_Synchronized && LeftMs >= 2)
			{
				// 首次追上服务器以前，快照钟到预测钟的跨度会一次增长接近整段往返延迟。
				// 仅用首次准时回报划分这一段，稳定运行后不能用一次准时回包清空真实抖动。
				m_Synchronized = true;
				if(m_LastCriticalTick >= 0)
					m_Latency = {};
			}
			m_Margin.Observe(Tick, SentMs, LeftMs, Now, SentClock);
			if(LeftMs >= 2)
				return;
			// 一次卡顿不增加网络延迟。半秒内两份不同输入都险些错过时，以较小的证据补足余量。
			const TTime Required = (SentClock ? SentClock->m_Base : TTime::zero()) + TMs(std::clamp<int64_t>((int64_t)SentMs - LeftMs + 2, 1, 300));
			// 一次收包可能读到先前积压的多份反馈。接收时刻接近还不够，输入本身也必须发生在半秒内。
			if(m_LastCriticalTick >= 0 && Now >= m_LastCritical && Now - m_LastCritical <= TMs(500) &&
				(int64_t)Tick - m_LastCriticalTick <= SERVER_TICK_SPEED / 2)
			{
				const TTime Confirmed = std::min(m_LastRequired, Required);
				m_Reserve = std::max(ProtectedPhase(Now).value_or(Confirmed), Confirmed);
				m_ReserveUntil = Now + TMs(2000);
			}
			m_LastCritical = Now;
			m_LastCriticalTick = Tick;
			m_LastRequired = Required;
		}

		std::optional<TTime> ProtectedPhase(TTime Now) const
		{
			// 经过最长保护跨度后，相对旧时钟的峰值也不能在下一次险迟到时重新生效。
			if(m_ReserveUntil == TTime::zero() || Now - m_ReserveUntil >= TMs(300) * 150)
				return std::nullopt;
			return m_Reserve - std::max(TTime::zero(), Now - m_ReserveUntil) / 150;
		}

		TTime Reserve(TTime Now, TTime Base) const
		{
			// 保留的是避免再次迟到所需的总提前量。预测时钟已追上时不再重复叠加保护。
			return std::max(TTime::zero(), ProtectedPhase(Now).value_or(Base) - Base);
		}
	};
	std::array<SConnection, NUM_DUMMIES> m_aConnections{};
	int m_LastClockTick = -1;
	std::array<int, NUM_DUMMIES> m_aLastPreviousViewTicks{-1, -1};
	bool m_RetryClock = false;
	bool m_Precision = false;
	bool m_HasHistory = false;
	bool m_Smooth = false;
	int m_LastBaseMs = 0;
	TTime m_LastUpdate{};
	TTime m_Applied{};
	TTime m_RiseUntil{};

public:
	struct SReply
	{
		bool m_Fresh;
		bool m_CorrectClock;
		bool m_CurrentView = false;
	};

	// 服务器已追到本拍时，常规预测区间为空，但实时输入仍能预览下一拍。
	// 绝不回放落后于快照的输入，也不为预览改变发包时钟。
	static bool NeedsPrediction(int Tick, int Snapshot, int Limit, bool Preview)
	{
		const int64_t Distance = static_cast<int64_t>(Tick) - Snapshot;
		return Distance < Limit && (Distance > 0 || (Preview && Distance == 0 && Tick > 0));
	}

	struct SPhase
	{
		TTime m_WithoutMargin;
		TTime m_TickDuration;
		int m_PredictedTick;

		TTime BoundIncrease(TTime Applied, TTime Target) const
		{
			if(Target <= Applied || m_PredictedTick <= 0 || m_TickDuration <= TTime::zero())
				return Target;
			const TTime Current = m_WithoutMargin + Applied;
			if(Current < TTime::zero())
				return Target;

			// 时钟本身已经越过发包边界时，余量增长不能再越过下一拍。
			// 卡顿造成的自然追帧照常进行，只约束本次自动新增的部分。
			TTime Available = m_TickDuration - TTime(1);
			if(Current / m_TickDuration >= m_PredictedTick)
				Available -= Current % m_TickDuration;
			return std::min(Target, Applied + Available);
		}
	};

	struct SPrediction
	{
		int m_Tick;
		float m_Intra;
		int64_t m_ResetTime;

		// 每拍的输入只发一次。校时短暂退过边界时，上一拍的 99% 不能用在已发送的新一拍。
		// 保留最后一次有效进度，等时钟追上。真正的时间线重置不继承旧进度。
		float PresentationIntra(int PublishedTick, float PublishedIntra) const
		{
			if(m_ResetTime || m_Tick > PublishedTick)
				return m_Intra;
			return m_Tick == PublishedTick ? std::max(PublishedIntra, m_Intra) : PublishedIntra;
		}
	};

	// 时钟偏差过大时，本轮发包和插值必须一起改用新时间，不能再发布校正前的 tick。
	static SPrediction SamplePrediction(int64_t Predicted, int PreviousSnapshot, int64_t CurrentStart, int Limit, int Speed, int64_t Frequency)
	{
		const bool Outside = Predicted < 0 || Predicted > std::numeric_limits<int64_t>::max() / Speed;
		int64_t Previous = Outside ? 0 : Predicted * Speed / Frequency;
		int64_t ResetTime = 0;
		const int64_t Offset = Previous + 1 - PreviousSnapshot;
		if(Outside || Offset > Limit || Offset < -Limit)
		{
			ResetTime = CurrentStart + 2 * Frequency / Speed;
			Predicted = ResetTime;
			Previous = Predicted * Speed / Frequency;
		}
		const int64_t Start = Previous * Frequency / Speed;
		const int64_t End = (Previous + 1) * Frequency / Speed;
		return {static_cast<int>(Previous + 1), (Predicted - Start) / (float)(End - Start), ResetTime};
	}

	void Reset() { *this = {}; }
	void SetPrecision(bool Enabled)
	{
		if(Enabled != m_Precision)
		{
			// 切换精确输入不会撤回已发的包。旧视角的回报仍只能校时，不能改变当前画面。
			const auto aPreviousViewTicks = m_aLastPreviousViewTicks;
			Reset();
			m_aLastPreviousViewTicks = aPreviousViewTicks;
			m_Precision = Enabled;
		}
	}

	void DisconnectDummy()
	{
		m_aConnections[1] = {};
		m_aLastPreviousViewTicks[1] = -1;
	}

	// 物理连接继续接收在途回报，但切视角前发出的输入不再影响当前画面的提前量。
	void BeginView(int Slot, int LastSentTick) { m_aLastPreviousViewTicks[Slot] = LastSentTick; }

	float JitterMs(int Slot) const { return m_aConnections[Slot].m_Latency.m_JitterMs; }

	// 两条连接的快照时钟各自平滑。切换视角时不能把两者之间的固定偏差算成网络抖动。
	const SLatency &ObserveLatency(int Slot, float LiveMs, TTime Now)
	{
		m_HasHistory = true;
		auto &Latency = m_aConnections[Slot].m_Latency;
		if(Latency.m_At == TTime::zero() || Now < Latency.m_At || Now - Latency.m_At >= TMs(1000))
			Latency = {Now, LiveMs, 0.0f};
		else if(Now - Latency.m_At > TMs(50))
		{
			const float Delta = LiveMs - Latency.m_AverageMs;
			Latency.m_AverageMs += Delta * 0.15f;
			Latency.m_JitterMs += (std::abs(Delta) - Latency.m_JitterMs) * 0.15f;
			Latency.m_At = Now;
		}
		return Latency;
	}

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
		m_RiseUntil = {};
	}

	SReply Observe(int Slot, int Tick, int SentMs, int LeftMs, TTime Now, bool Adaptive, bool Dual, std::optional<SSentClock> SentClock = std::nullopt)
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
			Connection.Observe(Tick, SentMs, LeftMs, Now, SentClock);
		const bool CorrectClock = Tick > m_LastClockTick || (Tick == m_LastClockTick && m_RetryClock && !CSmoothTime::IsSpike(LeftMs));
		if(CorrectClock)
		{
			m_LastClockTick = Tick;
			m_RetryClock = false;
		}
		return {true, CorrectClock, Tick > m_aLastPreviousViewTicks[Slot]};
	}

	// 第一份回报被平滑时钟判为尖峰并忽略时，另一条连接仍可用同拍的正常回报校正一次。
	void ClockSampleIgnored(int Tick)
	{
		if(m_Precision && Tick == m_LastClockTick)
			m_RetryClock = true;
	}

	TTime Apply(int BaseMs, int EstimateMs, TTime Now, bool ConnectionProblems, bool Smooth, bool Dual, bool Unstable, const SPhase &Phase = {})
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
		constexpr int MAX_RISE_MS = 1000 / SERVER_TICK_SPEED - 1;
		const TTime Limit = TMs(std::min(300, EstimateMs + MAX_RISE_MS));
		for(int Slot = 0; Slot < (Dual ? NUM_DUMMIES : 1); ++Slot)
		{
			auto &Connection = m_aConnections[Slot];
			const TTime Base = Connection.m_ClockAligned ? Phase.m_WithoutMargin - Now : TTime::zero();
			// 连接已回报实际收包余量时，快照插值的波动不再单独撤销已验证的收缩。
			if(Unstable && !Connection.m_ClockAligned)
				Connection.m_Margin.RestartWarmup(Now);
			Target = std::max(Target, Connection.m_Margin.Apply(BaseMs, EstimateMs, Now, ConnectionProblems || Smooth, Base));
			if(!Smooth)
				Target = std::max(Target, std::min(Connection.Reserve(Now, Base), Limit));
		}

		if(m_Applied != TTime::zero() && Now >= m_LastUpdate)
		{
			// 同帧收到多份迟到回报，可能同时撤销此前的收缩并增加保护，二者合计会超过一拍。
			if(!Smooth && Target > m_Applied && Phase.m_PredictedTick > 0)
			{
				// 未能一次补齐的余量按真实时间恢复增长空间。高帧率下不能靠多次调用在数百微秒内连跳多拍。
				const TTime Used = std::max(TTime::zero(), m_RiseUntil - Now);
				const TTime Available = std::max(TTime::zero(), TMs(MAX_RISE_MS) - Used);
				Target = Phase.BoundIncrease(m_Applied, std::min(Target, m_Applied + Available));
				m_RiseUntil = Now + Used + (Target - m_Applied);
			}
			// 即使两条连接在同一帧恢复，也不能因骤减边距把预测时钟拨回上一个 tick。
			const TTime Elapsed = Now - m_LastUpdate;
			Target = std::max(Target, m_Applied - Elapsed / 8);
		}
		else
			m_RiseUntil = {};
		m_LastUpdate = Now;
		m_Applied = Target;
		return Target;
	}
};

#endif
