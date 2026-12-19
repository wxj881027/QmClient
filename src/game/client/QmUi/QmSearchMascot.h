#ifndef GAME_CLIENT_QMUI_QMSEARCHMASCOT_H
#define GAME_CLIENT_QMUI_QMSEARCHMASCOT_H

#include "UiTokens.h"

#include <base/vmath.h>

#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/client/render.h>
#include <game/client/ui_rect.h>

#include <algorithm>
#include <cmath>

class CUi;
class CRenderTools;

// 搜索页右下角的程序化吉祥物：复用现有 Tee 皮肤渲染，不做 Live2D 运行时，
// 也不引入新贴图；待机呼吸、看向鼠标和戳一戳弹跳全部由这里的纯函数推进。
namespace qm_search_mascot
{
	// 空态气泡只展示一条短提示，避免和搜索标题、推荐词抢视线。
	inline constexpr const char *TIPS[] = {
		"按 Tab 直接搜索推荐词",
		"输入「唱歌」能找到控制-杂项",
		"搜索支持设置名和关键词",
		"回车结束编辑，结果自动定位",
		"点我一下试试？",
		"鼠标靠近时我会看向你",
		"结果页里我也在右下角陪你",
	};
	inline constexpr int NUM_TIPS = sizeof(TIPS) / sizeof(TIPS[0]);

	inline constexpr float IDLE_BOB_RATIO = 0.035f; // 上下浮动幅度 × 尺寸
	inline constexpr float IDLE_BREATH_RATIO = 0.020f; // 呼吸挤压幅度 × 尺寸
	inline constexpr float LEAN_ANGLE_RATIO = 0.020f; // 侧倾角 × 2π
	inline constexpr float POKE_IMPULSE_RATIO = 1.2f; // 戳一戳的向上初速 × 尺寸/秒
	inline constexpr float BOB_SPRING = 120.0f;
	inline constexpr float BOB_DAMPING = 14.0f;
	inline constexpr float LEAN_SMOOTHING = 8.0f;
	inline constexpr float POKE_EMOTE_SECONDS = 0.9f;
	inline constexpr float POKE_RESET_SECONDS = 120.0f; // 连续这么久没有点击就回到开心阶段

	struct SState
	{
		float m_Time = 0.0f;
		float m_Bob = 0.0f;
		float m_BobVelocity = 0.0f;
		float m_Lean = 0.0f;
		float m_Visibility = 0.0f;
		int m_EmoteStage = 0;
		int m_EmoteStageRemaining = 0;
		int m_EmoteOverride = EMOTE_NORMAL;
		float m_EmoteTimer = 0.0f;
		float m_IdleTime = 0.0f;
	};

	struct SPose
	{
		bool m_Draw = false;
		float m_OffsetY = 0.0f;
		float m_BodyScaleX = 1.0f;
		float m_BodyScaleY = 1.0f;
		float m_FeetScaleX = 1.0f;
		float m_FeetScaleY = 1.0f;
		float m_BodyAngle = 0.0f;
		float m_FeetAngle = 0.0f;
		float m_Alpha = 0.0f;
		int m_Emote = EMOTE_NORMAL;
	};

	// 前三个阶段固定顺序：开心→惊讶→眨眼，每段随机持续 1~3 次点击；三段结束后进入随机池。
	inline int NextPokeEmote(SState &State, unsigned RandomBits)
	{
		static constexpr int s_aStageEmotes[] = {EMOTE_HAPPY, EMOTE_SURPRISE, EMOTE_BLINK};
		static constexpr int s_aPool[] = {EMOTE_HAPPY, EMOTE_SURPRISE, EMOTE_BLINK, EMOTE_ANGRY, EMOTE_PAIN};
		const int StageCount = (int)(sizeof(s_aStageEmotes) / sizeof(s_aStageEmotes[0]));
		const int PoolCount = (int)(sizeof(s_aPool) / sizeof(s_aPool[0]));
		if(State.m_EmoteStage < StageCount)
		{
			if(State.m_EmoteStageRemaining <= 0)
				State.m_EmoteStageRemaining = 1 + (int)((RandomBits >> 3) % 3u);
			const int Emote = s_aStageEmotes[State.m_EmoteStage];
			State.m_EmoteStageRemaining--;
			if(State.m_EmoteStageRemaining <= 0)
				State.m_EmoteStage++;
			return Emote;
		}
		return s_aPool[(int)((RandomBits >> 1) % (unsigned)PoolCount)];
	}

	inline float MascotSize(const CUIRect &Viewport, float UiScale, bool Docked = false)
	{
		const float Scale = std::max(UiScale, 0.1f);
		const float Margin = (Docked ? ui_token::global_search::MASCOT_DOCKED_MARGIN : ui_token::global_search::MASCOT_MARGIN) * Scale;
		float Size = ui_token::global_search::MASCOT_SIZE * (Docked ? ui_token::global_search::MASCOT_DOCKED_SCALE : 1.0f) * Scale;
		Size = std::min(Size, Viewport.h * ui_token::global_search::MASCOT_MAX_VP_HEIGHT);
		Size = std::min(Size, Viewport.w * ui_token::global_search::MASCOT_MAX_VP_WIDTH);
		Size = std::min(Size, std::max(0.0f, std::min(Viewport.w, Viewport.h) - Margin * 2.0f));
		return std::max(0.0f, Size);
	}

	// 贴右下角摆放；可选避让矩形用于不让吉祥物压住空态搜索条。
	inline CUIRect ResolveLayout(const CUIRect &Viewport, const CUIRect *pAvoidRect, float UiScale)
	{
		const float Scale = std::max(UiScale, 0.1f);
		const float Size = MascotSize(Viewport, UiScale, false);
		if(Size <= 0.0f)
			return {Viewport.x, Viewport.y, 0.0f, 0.0f};
		const float Margin = ui_token::global_search::MASCOT_MARGIN * Scale;
		CUIRect Rect{Viewport.x + Viewport.w - Margin - Size, Viewport.y + Viewport.h - Margin - Size, Size, Size};
		if(pAvoidRect != nullptr)
			Rect.y = std::min(Rect.y, pAvoidRect->y - ui_token::global_search::MASCOT_FIELD_GAP * Scale - Size);
		Rect.x = std::clamp(Rect.x, Viewport.x, std::max(Viewport.x, Viewport.x + Viewport.w - Size));
		Rect.y = std::clamp(Rect.y, Viewport.y, std::max(Viewport.y, Viewport.y + Viewport.h - Size));
		return Rect;
	}

	// 结果态：贴在输入条右端，和输入条底边对齐；右侧放不下（含滚动条）时返回空矩形。
	inline CUIRect ResolveDockedLayout(const CUIRect &Viewport, const CUIRect &Field, float UiScale)
	{
		const float Scale = std::max(UiScale, 0.1f);
		const float Size = MascotSize(Viewport, UiScale, true);
		if(Size <= 0.0f)
			return {Viewport.x, Viewport.y, 0.0f, 0.0f};
		const float Margin = ui_token::global_search::MASCOT_DOCKED_MARGIN * Scale;
		const float X = Field.x + Field.w + ui_token::global_search::MASCOT_FIELD_GAP_X * Scale;
		const float Y = Viewport.y + Viewport.h - Margin - Size;
		if(X + Size > Viewport.x + Viewport.w - Margin)
			return {Viewport.x, Viewport.y, 0.0f, 0.0f};
		return {X, Y, Size, Size};
	}

	// 气泡尾尖锚在 Tee 头顶，左右夹进视口；上方空间不足时整体下移。
	inline vec2 ResolveBubbleAnchor(const CUIRect &Viewport, const CUIRect &Mascot, vec2 BubbleSize, float TailHeight, float UiScale)
	{
		const float Scale = std::max(UiScale, 0.1f);
		const float Margin = ui_token::global_search::MASCOT_MARGIN * Scale;
		vec2 Anchor(Mascot.x + Mascot.w * 0.5f, Mascot.y - ui_token::global_search::MASCOT_BUBBLE_GAP * Scale);
		const float HalfWidth = BubbleSize.x * 0.5f;
		const float MinX = Viewport.x + Margin + HalfWidth;
		const float MaxX = Viewport.x + Viewport.w - Margin - HalfWidth;
		Anchor.x = MinX <= MaxX ? std::clamp(Anchor.x, MinX, MaxX) : Viewport.x + Viewport.w * 0.5f;
		Anchor.y = std::max(Anchor.y, Viewport.y + Margin + BubbleSize.y + std::max(0.0f, TailHeight));
		return Anchor;
	}

	inline vec2 ResolveLookDirection(vec2 MouseDelta)
	{
		const float Distance = length(MouseDelta);
		return Distance > 0.001f ? MouseDelta / Distance : vec2(0.0f, 0.0f);
	}

	// LeanTarget 为 -1..1 的鼠标水平偏移；Poked 只在可交互帧传入。
	inline void Advance(SState &State, float Dt, float Size, float LeanTarget, bool Visible, bool Poked, bool MotionEnabled, unsigned RandomBits = 0)
	{
		Dt = std::clamp(Dt, 0.0f, 0.05f);
		const float TargetVisibility = Visible ? 1.0f : 0.0f;
		const float FadeStep = (MotionEnabled ? 8.0f : 1000.0f) * Dt;
		State.m_Visibility += std::clamp(TargetVisibility - State.m_Visibility, -FadeStep, FadeStep);
		if(Poked && Visible)
		{
			State.m_EmoteOverride = NextPokeEmote(State, RandomBits);
			State.m_EmoteTimer = POKE_EMOTE_SECONDS;
			State.m_IdleTime = 0.0f;
			if(MotionEnabled && Size > 0.0f)
				State.m_BobVelocity = -POKE_IMPULSE_RATIO * Size;
		}
		else if(Visible)
		{
			// 闲置计时独立于页面会话：停手久了从开心阶段重新开始。
			State.m_IdleTime = std::min(State.m_IdleTime + Dt, POKE_RESET_SECONDS);
			if(State.m_IdleTime >= POKE_RESET_SECONDS)
			{
				State.m_EmoteStage = 0;
				State.m_EmoteStageRemaining = 0;
			}
		}
		State.m_EmoteTimer = std::max(0.0f, State.m_EmoteTimer - Dt);
		if(!Visible)
		{
			// 隐藏时冻结姿态，避免下次进入从上一次弹跳位置开始。
			State.m_Bob = 0.0f;
			State.m_BobVelocity = 0.0f;
			State.m_Lean = 0.0f;
			State.m_EmoteTimer = 0.0f;
			State.m_EmoteOverride = EMOTE_NORMAL;
			State.m_EmoteStage = 0;
			State.m_EmoteStageRemaining = 0;
			State.m_IdleTime = 0.0f;
			return;
		}
		if(!MotionEnabled)
		{
			State.m_Time = 0.0f;
			State.m_Bob = 0.0f;
			State.m_BobVelocity = 0.0f;
			State.m_Lean = 0.0f;
			return;
		}
		State.m_Time += Dt;
		State.m_BobVelocity += (-BOB_SPRING * State.m_Bob - BOB_DAMPING * State.m_BobVelocity) * Dt;
		State.m_Bob = std::clamp(State.m_Bob + State.m_BobVelocity * Dt, -Size * 0.5f, Size * 0.3f);
		const float TargetLean = std::clamp(LeanTarget, -1.0f, 1.0f);
		State.m_Lean += (TargetLean - State.m_Lean) * (1.0f - std::exp(-LEAN_SMOOTHING * Dt));
	}

	inline SPose ResolvePose(const SState &State, float Size, bool MotionEnabled, bool NearCursor)
	{
		SPose Pose;
		Pose.m_Alpha = std::clamp(State.m_Visibility, 0.0f, 1.0f);
		if(Pose.m_Alpha <= 0.001f || Size <= 0.0f)
			return Pose;
		Pose.m_Draw = true;
		Pose.m_Emote = State.m_EmoteTimer > 0.0f ? State.m_EmoteOverride : (NearCursor ? EMOTE_HAPPY : EMOTE_NORMAL);
		if(!MotionEnabled)
			return Pose;
		const float Breath = std::sin(State.m_Time * 2.0f);
		Pose.m_OffsetY = State.m_Bob - IDLE_BOB_RATIO * Size * std::sin(State.m_Time * 1.35f);
		Pose.m_BodyScaleX = 1.0f - IDLE_BREATH_RATIO * 0.5f * Breath;
		Pose.m_BodyScaleY = 1.0f + IDLE_BREATH_RATIO * Breath;
		Pose.m_FeetScaleX = 1.0f + IDLE_BREATH_RATIO * 0.25f * Breath;
		Pose.m_FeetScaleY = 1.0f - IDLE_BREATH_RATIO * 0.2f * Breath;
		Pose.m_BodyAngle = State.m_Lean * LEAN_ANGLE_RATIO;
		Pose.m_FeetAngle = -State.m_Lean * LEAN_ANGLE_RATIO * 0.35f;
		return Pose;
	}

	inline CTeeRenderInfo ResolveSkinInfo(const CSkin *pSkin, const CConfig &Config)
	{
		CTeeRenderInfo Info;
		Info.Apply(pSkin);
		Info.ApplyColors(Config.m_ClPlayerUseCustomColor, Config.m_ClPlayerColorBody, Config.m_ClPlayerColorFeet);
		return Info;
	}

	void Render(CUi *pUi, CRenderTools *pRenderTools, const CTeeRenderInfo &SkinInfo, const CUIRect &Rect, const SPose &Pose, vec2 Direction);
} // namespace qm_search_mascot

#endif
