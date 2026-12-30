// 请抬头享受阳光｜日子很好 我很我---------致咩子
/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_QMUI_QMMOTION_H
#define GAME_CLIENT_QMUI_QMMOTION_H

#include "QmAnimationBackend.h"

namespace qm_motion
{
	inline int NormalizeMotionLevel(int MotionLevel)
	{
		return qm_animation::NormalizeMotionLevel(MotionLevel);
	}

	inline SUiAnimTransition ApplyMotionLevel(SUiAnimTransition Transition, int MotionLevel)
	{
		return qm_animation::ApplyMotionLevel(Transition, MotionLevel);
	}

	// 图片纹理/图标就绪后的统一淡入：按全局动态效果档位取 0.25s / 0.15s / 直接就位。
	// 起始时间由调用方按资源身份或绘制单元格保存并置 0 重播；测量趟只读，
	// 避免预布局/预热提前开始淡入。没有资源加载逻辑的静态绘制不受影响。
	inline float ResolveSmoothAppearFade(int64_t *pStart, int64_t Now, int64_t Frequency, int MotionLevel,
		const SUiAnimTransition &Transition, const SUiAnimTransition &Reduced, bool MeasurementOnly = false)
	{
		if(MeasurementOnly || MotionLevel <= 0 || pStart == nullptr)
			return 1.0f;
		Frequency = std::max<int64_t>(1, Frequency);
		if(*pStart == 0)
			*pStart = Now;
		const SUiAnimTransition &Active = MotionLevel == 1 ? Reduced : Transition;
		const float Duration = std::max(0.001f, Active.m_DurationSec);
		const float Elapsed = static_cast<float>(Now - *pStart) / static_cast<float>(Frequency);
		const float T = std::clamp(Elapsed / Duration, 0.0f, 1.0f);
		return T * T * (3.0f - 2.0f * T);
	}
} // namespace qm_motion

#endif
