#ifndef ENGINE_CLIENT_QM_INPUT_MARGIN_H
#define ENGINE_CLIENT_QM_INPUT_MARGIN_H

#include <engine/shared/protocol.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>

// 用服务器返回的收包余量校验自动预测估值。只在连续稳定的连接上回收额外余量。
class CQmInputMargin
{
	using TTime = std::chrono::nanoseconds;

public:
	struct SSentClock
	{
		TTime m_Base;
		TTime m_Intra{};
		TTime m_FrameAt{};

		static SSentClock Sample(int Tick, TTime Predicted, TTime At, int SentMs, TTime FrameAt)
		{
			constexpr TTime Duration = TTime(std::chrono::seconds(1)) / SERVER_TICK_SPEED;
			const TTime Intra = Predicted - (static_cast<int64_t>(Tick) - 1) * Duration;
			// 服务器只按整毫秒回报。与下方加回的发送余量使用同一取整，保留其余的亚毫秒部分。
			return {Predicted - At - std::chrono::milliseconds(SentMs), Intra >= TTime::zero() && Intra < Duration ? Intra : TTime::zero(), FrameAt};
		}
	};

private:
	static constexpr auto MAX_GAP = std::chrono::milliseconds(500);
	static constexpr auto WARMUP = std::chrono::seconds(2);
	// 连续稳定后，每经过 150 毫秒最多回收 1 毫秒。
	static constexpr int RECOVERY_DIVISOR = 150;
	// 回报充足时，最多用预测时间的 1/40 回收多余余量。连续半秒且至少十个不同的收包拍才采信。
	static constexpr int CALIBRATED_DIVISOR = 40;
	static constexpr int CALIBRATION_SAMPLES = 10;
	static constexpr auto CALIBRATION_WINDOW = std::chrono::milliseconds(500);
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
	struct SNeed
	{
		TTime m_Total = TTime::min();
		TTime m_Network = TTime::min();

		void Include(const SNeed &Other)
		{
			m_Total = std::max(m_Total, Other.m_Total);
			m_Network = std::max(m_Network, Other.m_Network);
		}
	};
	struct SFrameAges
	{
		TTime m_Max{};
		TTime m_Second{};
		TTime m_MaxFrame{};

		void Observe(TTime Age, TTime Frame)
		{
			// 慢帧和这一帧末尾发出的输入可能先后被观察到。保留不同帧的两个峰值，
			// 算实际缺口的 m_Total 不受去重影响。
			if(Frame != TTime::zero() && m_MaxFrame == Frame)
				m_Max = std::max(m_Max, Age);
			else if(Age > m_Max)
			{
				m_Second = m_Max;
				m_Max = Age;
				m_MaxFrame = Frame;
			}
			else
				m_Second = std::max(m_Second, Age);
		}

		TTime Repeated(const SFrameAges &Previous) const
		{
			const TTime Second = std::max(m_Second, Previous.m_Second);
			if(m_MaxFrame != TTime::zero() && m_MaxFrame == Previous.m_MaxFrame)
				return Second;
			return std::max(Second, std::min(m_Max, Previous.m_Max));
		}
	};
	std::array<SNeed, DELAY_HISTORY_SECONDS + 1> m_aDelayPeaks{};
	SNeed m_Recent;
	SFrameAges m_CurrentFrames;
	SFrameAges m_PreviousFrames;
	TTime m_FirstAmple{};
	int m_AmpleCount = 0;
	bool m_Calibrated = false;

	void PauseReduction(TTime Now)
	{
		m_ReduceFrom = Now + WARMUP;
		m_AmpleCount = 0;
		m_Calibrated = false;
	}

public:
	void Reset() { *this = {}; }

	void RestartWarmup(TTime Now)
	{
		m_Reduction = {};
		PauseReduction(Now);
	}

	void Observe(int Tick, int SentMarginMs, int TimeLeftMs, TTime Now, std::optional<SSentClock> SentClock = std::nullopt)
	{
		if(Tick <= m_LastTick || Now < m_LastReply)
			return;

		const auto Second = std::chrono::duration_cast<std::chrono::seconds>(Now);
		auto &Peak = m_aDelayPeaks[Second.count() % m_aDelayPeaks.size()];
		if(m_LastTick < 0 || Now - m_LastReply > MAX_GAP)
		{
			m_aDelayPeaks.fill({});
			m_Recent = {};
			m_PreviousFrames = m_CurrentFrames = {};
			RestartWarmup(Now);
		}
		else if(Second != std::chrono::duration_cast<std::chrono::seconds>(m_LastReply))
		{
			// 间隔不超过半秒，只会跨过一个槽位。旧峰过期时保留后来的较小峰值。
			Peak = {};
			m_Recent = {};
			for(const auto &Need : m_aDelayPeaks)
				m_Recent.Include(Need);
			m_PreviousFrames = m_CurrentFrames;
			m_CurrentFrames = {};
		}

		// 回包可能跨过余量调整，必须和发送该输入时的值比较。服务器按整毫秒
		// 返回剩余时间，零仍可能准时，但不适合继续缩短余量。
		const int AllowedLossMs = std::min(TOLERANCE_MS, m_BaseMs / 2);
		const int64_t LossMs = static_cast<int64_t>(SentMarginMs) - TimeLeftMs;
		if(SentClock)
		{
			// 精准输入能还原发包时不含余量的预测时钟相对单调钟的偏移。把每次实测需求
			// 放到这一坐标系内取峰值，校时已追上的部分就不会被当成持续十五秒的网络抖动。
			const TTime Required = SentClock->m_Base + std::chrono::milliseconds(std::clamp<int64_t>(LossMs + TOLERANCE_MS, -300, 300));
			// 最慢的网络包可能刚好在拍首发出。扣除帧内等待后再配上近期反复出现的发送相位，
			// 防止迟到的旧包占用下一次按键的目标拍。一次卡帧不能抬高网络估计。
			const SNeed Need{Required, Required - SentClock->m_Intra - std::chrono::milliseconds(TOLERANCE_MS - DELAY_HEADROOM_MS)};
			Peak.Include(Need);
			m_Recent.Include(Need);
			m_CurrentFrames.Observe(SentClock->m_Intra, SentClock->m_FrameAt);
			// 险些错过时暂停回收。实际缺口由本次回报补齐，不能把已经证实多余的
			// 十几毫秒全部加到同一帧，造成一次几乎跨拍的突然加速。
			if(TimeLeftMs <= DELAY_HEADROOM_MS)
				PauseReduction(Now);
			else if(TimeLeftMs < 2 * TOLERANCE_MS)
			{
				m_AmpleCount = 0;
				m_Calibrated = false;
			}
			else if(!m_Calibrated)
			{
				if(m_AmpleCount == 0)
					m_FirstAmple = Now;
				m_AmpleCount = std::min(m_AmpleCount + 1, CALIBRATION_SAMPLES);
				if(m_AmpleCount == CALIBRATION_SAMPLES && Now - m_FirstAmple >= CALIBRATION_WINDOW)
				{
					m_Calibrated = true;
					m_ReduceFrom = Now;
				}
			}
		}
		else if(LossMs > AllowedLossMs)
		{
			// 新峰值立即恢复估值。相同的波动仍有足够余量时，避免反复跳回估值。
			const auto Required = std::chrono::milliseconds(std::clamp<int64_t>(LossMs + DELAY_HEADROOM_MS, m_BaseMs, 300));
			if(Required > m_Recent.m_Total || TimeLeftMs <= DELAY_HEADROOM_MS || m_BaseMs <= DELAY_HEADROOM_MS)
				RestartWarmup(Now);
			Peak.Include({Required});
			m_Recent.Include({Required});
		}
		else if(TimeLeftMs <= 0 || LossMs < -TOLERANCE_MS)
			RestartWarmup(Now);
		m_LastTick = Tick;
		m_LastReply = Now;
	}

	TTime Apply(int BaseMs, int EstimatedMs, TTime Now, bool KeepEstimate, TTime Base = {})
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
			m_Reduction += (Now - m_ReduceFrom) / (m_Calibrated ? CALIBRATED_DIVISOR : RECOVERY_DIVISOR);
			m_ReduceFrom = Now;
		}
		// 持续按住方向时不必每拍发包。只看已回报的包会漏掉按键恰好落在帧末的情形，
		// 尤其在 60 Hz 显示与 50 Hz 物理频率接近时。跨拍卡顿不属于拍内采样等待。
		const TTime Elapsed = Now - m_LastUpdate;
		if(m_Recent.m_Network != TTime::min() && m_LastUpdate != TTime::zero() && Elapsed > TTime::zero() &&
			Elapsed < TTime(std::chrono::seconds(1)) / SERVER_TICK_SPEED)
			m_CurrentFrames.Observe(Elapsed, Now);
		// 当前秒与上一秒合并取次大值。切换帧率后，旧帧的影响比网络峰值更早退出。
		const TTime Required = std::max(m_Recent.m_Total, m_Recent.m_Network + m_CurrentFrames.Repeated(m_PreviousFrames));
		const auto Floor = std::max<TTime>(std::chrono::milliseconds(BaseMs), Required == TTime::min() ? TTime::zero() : Required - Base);
		const TTime Limit = std::clamp<TTime>(std::chrono::milliseconds(EstimatedMs) - Floor, TTime::zero(), std::chrono::milliseconds(MAX_REDUCTION_MS));
		m_Reduction = std::min(m_Reduction, Limit);
		TTime Target = std::chrono::milliseconds(EstimatedMs) - m_Reduction;
		if(m_Recent.m_Network != TTime::min() && m_Applied > TTime::zero() && Target > m_Applied)
		{
			// 给最差实收样本留两毫秒的缺口要立即补。网络估值和帧相位组合出的额外保护
			// 按实际经过的时间增加，避免守时的单包把画面推过发包边界。
			const TTime Urgent = m_Recent.m_Total - Base - std::chrono::milliseconds(TOLERANCE_MS - DELAY_HEADROOM_MS);
			Target = std::min(Target, std::max(Urgent, m_Applied + Elapsed / ESTIMATE_DECAY_DIVISOR));
		}

		// 直接减去一整毫秒可能使高帧率下的预测跨回上一 tick。仅限制下降速度，
		// 需要增加保护时仍在这次更新里生效。
		m_Applied = std::clamp(m_Applied - Elapsed / ESTIMATE_DECAY_DIVISOR, Target, Target + MAX_HOLD);
		m_LastUpdate = Now;
		return m_Applied;
	}
};

#endif
