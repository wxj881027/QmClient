/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_QMUI_UIMOTION_H
#define GAME_CLIENT_QMUI_UIMOTION_H

#include "QmAnimResolve.h"
#include "UiContext.h"
#include "UiTokens.h"

#include <algorithm>
#include <cmath>

// 进行中的页面继续沿原侧归位，避免反向点击把可见内容瞬间翻到另一侧。
inline float ResolveUiSwitchDirection(const CUiV2AnimationRuntime &AnimRuntime, uint64_t NodeKey, float CurrentDirection, float RequestedDirection)
{
	return CurrentDirection != 0.0f && AnimRuntime.HasActiveAnimation(NodeKey, EUiAnimProperty::POS_X) ? CurrentDirection : RequestedDirection;
}

// 连续切页只续接当前进度；结束后的下一次切换才重新入场。
inline void BeginUiSwitchAnimation(CUiV2AnimationRuntime &AnimRuntime, uint64_t NodeKey, float DurationSec)
{
	if(!AnimRuntime.HasActiveAnimation(NodeKey, EUiAnimProperty::POS_X))
		AnimRuntime.SetValue(NodeKey, EUiAnimProperty::POS_X, 1.0f);

	SUiAnimRequest Request;
	Request.m_NodeKey = NodeKey;
	Request.m_Property = EUiAnimProperty::POS_X;
	Request.m_Target = 0.0f;
	Request.m_Transition = ui_token::motion::PAGE_SLIDE;
	Request.m_Transition.m_DurationSec = DurationSec;
	Request.m_Transition.m_Priority = 1;
	Request.m_Transition.m_Interrupt = EUiAnimInterruptPolicy::MERGE_TARGET;
	AnimRuntime.RequestAnimation(Request);
}

namespace ui_widget
{

	// 「添加成功」类图标的一次性弹入曲线：三次缓出 + 中段轻微鼓起。
	// Progress 由调用方持有并按真实帧间隔推进，本函数只负责曲线，避免每个
	// 收藏/好友按钮各自抄一份系数。
	inline float IconPopScale(float Progress)
	{
		const float Clamped = std::clamp(Progress, 0.0f, 1.0f);
		const float EaseOut = 1.0f - std::pow(1.0f - Clamped, 3.0f);
		const float Bulge = 1.0f + 0.10f * std::sin(3.14159265f * Clamped);
		return (0.25f + 0.75f * EaseOut) * Bulge;
	}

	inline float IconPopAlpha(float Progress)
	{
		return std::clamp(0.15f + 0.85f * std::clamp(Progress, 0.0f, 1.0f), 0.0f, 1.0f);
	}

	// 推进弹入进度；DurationSec 是整段时长，MotionEnabled=false 时直接落位。
	inline float AdvanceIconPop(float Progress, float Dt, bool MotionEnabled, float DurationSec = 0.35f)
	{
		if(!MotionEnabled || DurationSec <= 0.0f)
			return 1.0f;
		return std::min(1.0f, std::clamp(Progress, 0.0f, 1.0f) + std::max(0.0f, Dt) / DurationSec);
	}

	// 通用 widget 状态值补间：保留传入 transition 的完整运行时语义。
	inline float AnimateStateValue(const IUiContext &Ctx, const void *pId, EUiAnimProperty Property, float Target, const SUiAnimTransition &Transition)
	{
		const uint64_t NodeKey = BuildUiAnimNodeKey(Ctx.m_ScopeHash, reinterpret_cast<uint64_t>(pId));
		if(Ctx.m_pAnim == nullptr)
			return Target;
		return Ctx.m_pAnim->ResolveTargetValue(NodeKey, Property, Target, Transition);
	}

} // namespace ui_widget

#endif
