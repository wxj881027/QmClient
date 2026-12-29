#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_PRACTICE_PREDICT_PLAN_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_PRACTICE_PREDICT_PLAN_H

#include <base/time.h>
#include <base/vmath.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

// 进入练习时只借用一次联机 tick 作为起点。整数余量保留不足一个 tick 的时间，
// 让多次短帧与一次长帧产生相同的步数和插值相位。
class CPracticeClock
{
public:
	void Start(int Tick, int64_t Now)
	{
		m_Tick = Tick;
		m_LastTime = Now;
		m_Remainder = 0;
	}

	bool Advance(int64_t Now, int TickSpeed)
	{
		if(Now <= m_LastTime || TickSpeed <= 0)
			return false;

		const uint64_t Elapsed = static_cast<uint64_t>(Now) - static_cast<uint64_t>(m_LastTime);
		const int64_t Frequency = time_freq();
		// 客户端本身挂起超过两秒时保留原相位，恢复后不一次性补算整段。
		if(Elapsed > 2 * static_cast<uint64_t>(Frequency))
		{
			m_LastTime = Now;
			return false;
		}

		// 先确认整拍和余量都可发布。达到时钟上限时保留最后一次有效采样。
		if(Elapsed > static_cast<uint64_t>((std::numeric_limits<int64_t>::max() - m_Remainder) / TickSpeed))
			return false;
		const int64_t Total = m_Remainder + static_cast<int64_t>(Elapsed) * TickSpeed;
		const int64_t Steps = Total / Frequency;
		if(Steps > static_cast<int64_t>(std::numeric_limits<int>::max()) - m_Tick)
			return false;
		m_LastTime = Now;
		m_Remainder = Total % Frequency;
		m_Tick = static_cast<int>(m_Tick + Steps);
		return Steps > 0;
	}

	int Tick() const { return m_Tick; }
	float IntraTick() const { return static_cast<float>(m_Remainder) / static_cast<float>(time_freq()); }

private:
	int m_Tick = 0;
	int64_t m_LastTime = 0;
	int64_t m_Remainder = 0;
};

// 练习本体、分身各有一份位置记录。联机快照可能与分支同 tick 却处于不同位置。
class CPracticePositionHistory
{
	struct SSample
	{
		int m_Tick = -1;
		vec2 m_Pos = vec2(0.0f, 0.0f);
	};
	std::array<SSample, 200> m_aSamples{};

public:
	void Record(int Tick, vec2 Pos)
	{
		if(Tick >= 0)
			m_aSamples[static_cast<std::size_t>(Tick) % m_aSamples.size()] = {Tick, Pos};
	}

	const vec2 *Find(int Tick) const
	{
		if(Tick < 0)
			return nullptr;
		const SSample &Sample = m_aSamples[static_cast<std::size_t>(Tick) % m_aSamples.size()];
		return Sample.m_Tick == Tick ? &Sample.m_Pos : nullptr;
	}

	vec2 Interpolate(int Tick, float Intra, vec2 Fallback) const
	{
		const vec2 *pPrev = Tick > 0 ? Find(Tick - 1) : nullptr;
		const vec2 *pCur = Find(Tick);
		return pPrev && pCur ? mix(*pPrev, *pCur, Intra) : Fallback;
	}
};

// 快速练习两条预测循环共用的 tick 计划与发布节拍。
//
// 主循环把分支世界从 BaseTick 推进到本地时钟，视觉循环从本地末帧外推
// FastInputTicks 帧，给快速输入提供预览。两条循环维护同一组预测状态
// （m_PreviousPrediction、m_PredictedChar、m_aClients[].m_Predicted、
// 分支位置记录），过去各自写一份 tick 判断，出过「末帧核心写错 tick」
// 和「新预测 tick 反馈重复播放」的问题。这里只放不依赖 CGameClient 的
// 纯判定，循环本身按判定结果发布，行为测试直接覆盖这些判定。

struct SPracticePredictTickPlan
{
	// 循环覆盖 [m_FirstTick, m_FinalTickSelf]，两端都执行。
	// 当世界已到 int 上界，下一拍仍要能表示为空区间的起点。
	int64_t m_FirstTick = 0;
	int m_FinalTickSelf = 0;
	// 其他玩家核心最终发布的 tick。主循环等于 m_FinalTickSelf；
	// 视觉循环在关闭「快速输入作用于他人」时停在真实末帧。
	int m_FinalTickOthers = 0;

	bool Empty() const { return m_FirstTick > m_FinalTickSelf; }
	bool Covers(int Tick) const { return Tick >= m_FirstTick && Tick <= m_FinalTickSelf; }
	int64_t StepCount() const { return Empty() ? 0 : m_FinalTickSelf - m_FirstTick + 1; }
	bool PublishesSelfFinal(int Tick) const { return Tick == m_FinalTickSelf; }
	bool PublishesOthersFinal(int Tick) const { return Tick == m_FinalTickOthers; }
};

// FastInputTicks = 0 生成主循环计划：BaseTick 是分支世界当前 tick，
// FinalTickRegular 是本地时钟的目标 tick，循环补齐中间缺失的 tick。
// FastInputTicks > 0 生成视觉外推计划：BaseTick 传入 FinalTickRegular，
// 调用方在此之前已保证 FastInputTicks 为正。
// PredictOthers 只影响其他玩家的最终发布时机，主循环固定覆盖所有人。
inline SPracticePredictTickPlan QmBuildPracticePredictTickPlan(int BaseTick, int FinalTickRegular, int FastInputTicks, bool PredictOthers)
{
	SPracticePredictTickPlan Plan;
	Plan.m_FirstTick = static_cast<int64_t>(BaseTick) + 1;
	const int64_t Preview = static_cast<int64_t>(FinalTickRegular) + FastInputTicks;
	// 视觉外推越界时仍可发布真实末拍，不能让预测循环回绕到负时钟。
	Plan.m_FinalTickSelf = Preview >= std::numeric_limits<int>::min() && Preview <= std::numeric_limits<int>::max() ?
				       static_cast<int>(Preview) :
				       FinalTickRegular;
	Plan.m_FinalTickOthers = PredictOthers ? Plan.m_FinalTickSelf : FinalTickRegular;
	return Plan;
}

// 新预测 tick 反馈（跳跃特效、跳跃与钩子音效）每个输入槽位只消费一次。
// 调用方是主循环，tick 天然不超过真实末帧；视觉循环不播放反馈。
inline bool QmPracticeConsumeNewPredictedTick(int Tick, int &LastConsumedTick)
{
	if(Tick <= LastConsumedTick)
		return false;
	LastConsumedTick = Tick;
	return true;
}

// 进入练习时的起始 tick。cl_dummy 刚切到分身连接时，这条连接的预测 tick 还停在 0，
// 直接对齐会让分支世界倒退回零点；取较大值保证时钟只前进、不倒退。
inline int QmPracticeClockTarget(int PredTick, int BranchTick)
{
	return PredTick > BranchTick ? PredTick : BranchTick;
}

// 分支状态恢复后积压超过两秒，平移时间相关实体，避免集中补算阻塞主线程。
inline bool QmPracticeCatchUpNeedsShift(int64_t StepCount, int GameTickSpeed)
{
	return StepCount > static_cast<int64_t>(GameTickSpeed) * 2;
}

// 单 tick 的预测状态发布动作。步进前写「上一帧」，步进后写「当前帧」；
// 本体角色与其他人可以停在不同 tick（视觉外推只延长本体时）。
// 两条循环都按这份判定发布，避免某一处漏写或写错 tick。
struct SPracticePublishActions
{
	bool m_CapturePreviousFrame = false;
	bool m_PublishPrevRole = false;
	bool m_PublishPrevOthers = false;
	bool m_PublishPredRole = false;
	bool m_PublishPredOthers = false;
};

inline SPracticePublishActions QmResolvePracticePublishActions(const SPracticePredictTickPlan &Plan, int Tick)
{
	SPracticePublishActions Actions;
	// 步进前的世界就是上一帧：镜头插值与预测差分都从这里取。
	if(Plan.PublishesSelfFinal(Tick))
	{
		Actions.m_CapturePreviousFrame = true;
		Actions.m_PublishPrevRole = true;
		Actions.m_PublishPredRole = true;
	}
	Actions.m_PublishPrevOthers = Plan.PublishesOthersFinal(Tick);
	Actions.m_PublishPredOthers = Plan.PublishesOthersFinal(Tick);
	return Actions;
}

#endif
