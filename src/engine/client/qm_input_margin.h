#ifndef ENGINE_CLIENT_QM_INPUT_MARGIN_H
#define ENGINE_CLIENT_QM_INPUT_MARGIN_H

#include <engine/shared/protocol.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>

// 用服务器返回的收包余量校验自动预测估值。只在连续稳定的连接上回收额外余量。
class CQmInputMargin
{
	using TTime = std::chrono::nanoseconds;
	static constexpr auto MAX_GAP = std::chrono::milliseconds(500);
	static constexpr auto WARMUP = std::chrono::seconds(2);
	// 连续稳定后，每经过 150 毫秒最多回收 1 毫秒。
	static constexpr int RECOVERY_DIVISOR = 150;
	// 网络估值以整毫秒变化。将小幅下降摊到数帧，最多额外保留 4 毫秒。
	static constexpr int ESTIMATE_DECAY_DIVISOR = 8;
	static constexpr auto MAX_HOLD = std::chrono::milliseconds(4);
	static constexpr int TOLERANCE_MS = 4;
	// 突发之间可能有数秒平静，保留当前秒和之前 15 秒各自需要的余量。
	static constexpr int DELAY_HISTORY_SECONDS = 15;
	static constexpr int DELAY_HEADROOM_MS = 2;
	// 突然恢复保护时，收回的余量本身不能使预测跨过一整个 tick。
	static constexpr int MAX_REDUCTION_MS = 1000 / SERVER_TICK_SPEED - 1;

	TTime m_LastReply{};
	TTime m_ReduceFrom{};
	TTime m_Reduction{};
	TTime m_LastUpdate{};
	TTime m_Applied{};
	int m_LastTick = -1;
	int m_BaseMs = 0;
	std::array<int, DELAY_HISTORY_SECONDS + 1> m_aDelayPeaks{};
	int m_RecentMarginMs = 0;

public:
	void Reset() { *this = {}; }

	void RestartWarmup(TTime Now)
	{
		m_Reduction = {};
		m_ReduceFrom = Now + WARMUP;
	}

	void Observe(int Tick, int SentMarginMs, int TimeLeftMs, TTime Now)
	{
		if(Tick <= m_LastTick || Now < m_LastReply)
			return;

		const auto Second = std::chrono::duration_cast<std::chrono::seconds>(Now);
		int &Peak = m_aDelayPeaks[Second.count() % m_aDelayPeaks.size()];
		if(m_LastTick < 0 || Now - m_LastReply > MAX_GAP)
		{
			m_aDelayPeaks.fill(0);
			m_RecentMarginMs = 0;
			RestartWarmup(Now);
		}
		else if(Second != std::chrono::duration_cast<std::chrono::seconds>(m_LastReply))
		{
			// 间隔不超过半秒，只会跨过一个槽位。旧峰过期时保留后来的较小峰值。
			Peak = 0;
			m_RecentMarginMs = *std::max_element(m_aDelayPeaks.begin(), m_aDelayPeaks.end());
		}

		// 回包可能跨过余量调整，必须和发送该输入时的值比较。服务器按整毫秒
		// 返回剩余时间，零仍可能准时，但不适合继续缩短余量。
		const int AllowedLossMs = std::min(TOLERANCE_MS, m_BaseMs / 2);
		const int64_t LossMs = static_cast<int64_t>(SentMarginMs) - TimeLeftMs;
		if(LossMs > AllowedLossMs)
		{
			// 新峰值立即恢复估值。相同的波动仍有足够余量时，避免反复跳回估值。
			const int RequiredMs = static_cast<int>(std::clamp<int64_t>(LossMs + DELAY_HEADROOM_MS, m_BaseMs, 300));
			if(RequiredMs > m_RecentMarginMs || TimeLeftMs <= DELAY_HEADROOM_MS || m_BaseMs <= DELAY_HEADROOM_MS)
				RestartWarmup(Now);
			Peak = std::max(Peak, RequiredMs);
			m_RecentMarginMs = std::max(m_RecentMarginMs, RequiredMs);
		}
		else if(TimeLeftMs <= 0 || LossMs < -TOLERANCE_MS)
			RestartWarmup(Now);
		m_LastTick = Tick;
		m_LastReply = Now;
	}

	TTime Apply(int BaseMs, int EstimatedMs, TTime Now, bool KeepEstimate)
	{
		if(m_BaseMs != BaseMs || KeepEstimate || Now < m_LastUpdate || Now < m_LastReply || (m_LastTick >= 0 && Now - m_LastReply > MAX_GAP))
		{
			Reset();
			m_BaseMs = BaseMs;
		}
		if(m_LastTick < 0)
			return std::chrono::milliseconds(EstimatedMs);

		// 只按两次更新之间过去的时间回收，同一帧收到多条反馈也不会加速。
		if(Now > m_ReduceFrom)
		{
			m_Reduction += (Now - m_ReduceFrom) / RECOVERY_DIVISOR;
			m_ReduceFrom = Now;
		}
		const int FloorMs = std::max(BaseMs, m_RecentMarginMs);
		const TTime Limit = std::chrono::milliseconds(std::clamp(EstimatedMs - FloorMs, 0, MAX_REDUCTION_MS));
		m_Reduction = std::min(m_Reduction, Limit);
		const TTime Target = std::chrono::milliseconds(EstimatedMs) - m_Reduction;

		// 直接减去一整毫秒可能使高帧率下的预测跨回上一 tick。仅限制下降速度，
		// 需要增加保护时仍在这次更新里生效。
		m_Applied = std::clamp(m_Applied - (Now - m_LastUpdate) / ESTIMATE_DECAY_DIVISOR, Target, Target + MAX_HOLD);
		m_LastUpdate = Now;
		return m_Applied;
	}
};

#endif
