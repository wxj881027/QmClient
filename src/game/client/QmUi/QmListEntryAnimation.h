#ifndef GAME_CLIENT_QMUI_QMLISTENTRYANIMATION_H
#define GAME_CLIENT_QMUI_QMLISTENTRYANIMATION_H

#include <game/client/QmUi/QmAnimationBackend.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/ui_rect.h>

#include <algorithm>
#include <cstdint>

enum class EQmListEntryRenderPass
{
	INTERACTIVE,
	BACKGROUND,
	MEASUREMENT,
};

constexpr bool QmListBoxShouldStartEntryAnimation(bool Enabled, bool MeasurementOnly, int64_t LastRenderTime, int64_t Now, int64_t InactiveGap)
{
	return Enabled && !MeasurementOnly && (LastRenderTime == 0 || Now - LastRenderTime > InactiveGap);
}

constexpr bool QmListBoxEntryAnimationFinished(bool Enabled, bool MeasurementOnly, float ElapsedSeconds, float DurationSeconds)
{
	return !Enabled || (!MeasurementOnly && (DurationSeconds <= 0.0f || ElapsedSeconds >= DurationSeconds));
}

// 整列同步淡入：所有行共用同一透明度，不做逐行错开与位移。
// 逐行波浪会让长列表底部迟到、刷新/筛选后反复重播时显得拖沓（实机反馈讨厌波浪），
// 通用列表统一收敛为同步淡入；方向感留给页面/TAB 级横滑承担。
// Full（motion 2）：0.20s 缓出淡入；Reduced（motion 1）：0.10s 缓出淡入。
// 曲线为无状态闭式解（ease-out 三次），虚拟化行随滚动进出视口不单独计时。
inline float QmListEntryFade(float ElapsedSeconds, int MotionLevel)
{
	if(MotionLevel <= 0 || ElapsedSeconds < 0.0f)
		return 1.0f;
	const float DurationSec = MotionLevel == 1 ? ui_token::motion::LIST_ENTRY_FADE_REDUCED.m_DurationSec : ui_token::motion::LIST_ENTRY_FADE.m_DurationSec;
	const float Fade = std::clamp(ElapsedSeconds / DurationSec, 0.0f, 1.0f);
	const float Inverse = 1.0f - Fade;
	return 1.0f - Inverse * Inverse * Inverse;
}

inline constexpr float QmListEntryDurationSeconds(int MotionLevel)
{
	return MotionLevel == 1 ? ui_token::motion::LIST_ENTRY_FADE_REDUCED.m_DurationSec : ui_token::motion::LIST_ENTRY_FADE.m_DurationSec;
}

// 可见列表共用同一入场生命周期；测量只读取布局，不延长可见时间。
class CQmListEntryAnimation
{
	int64_t m_LastRenderTime = 0;
	int64_t m_StartTime = 0;

public:
	void Reset()
	{
		m_LastRenderTime = 0;
		m_StartTime = 0;
	}

	// 返回本次入场动画已流逝秒数；未在动画中返回 -1。整列透明度由调用方
	// 按 QmListEntryFade 计算，本类只承载生命周期。
	float Resolve(int64_t Now, int64_t Frequency, bool Enabled, int MotionLevel, EQmListEntryRenderPass Pass)
	{
		Frequency = std::max<int64_t>(1, Frequency);
		Enabled = Enabled && MotionLevel > 0;
		const bool MeasurementOnly = Pass == EQmListEntryRenderPass::MEASUREMENT;
		if(!Enabled && !MeasurementOnly)
			m_StartTime = 0;
		else if(QmListBoxShouldStartEntryAnimation(Enabled, MeasurementOnly, m_LastRenderTime, Now, Frequency * 2 / 5))
			m_StartTime = Now;
		float Elapsed = -1.0f;
		if(!MeasurementOnly && Enabled && m_StartTime > 0)
		{
			Elapsed = static_cast<float>(Now - m_StartTime) / static_cast<float>(Frequency);
			if(QmListBoxEntryAnimationFinished(Enabled, MeasurementOnly, Elapsed, QmListEntryDurationSeconds(MotionLevel)))
			{
				m_StartTime = 0;
				Elapsed = -1.0f;
			}
		}
		if(!MeasurementOnly)
			m_LastRenderTime = Now;
		return Elapsed;
	}
};

#endif
