#include "QmTextSwap.h"

#include "QmAnimResolve.h"
#include "QmAnimationBackend.h"
#include "UiForms.h"
#include "UiSurfaceText.h"
#include "UiTheme.h"

#include <engine/shared/config.h>

#include <game/client/ui.h>

#include <algorithm>
#include <utility>

bool qm_text_swap::SState::Update(const uint64_t ContentId, const char *pText)
{
	const char *pSafeText = pText != nullptr ? pText : "";
	if(!m_Initialized)
	{
		m_Initialized = true;
		m_ContentId = ContentId;
		m_CurrentText = pSafeText;
		return false;
	}

	if(ContentId == m_ContentId)
	{
		// 同一内容的编辑不触发换字动画，避免逐字输入时整行闪烁。
		m_CurrentText = pSafeText;
		return false;
	}

	m_ContentId = ContentId;
	m_PreviousText = std::move(m_CurrentText);
	m_CurrentText = pSafeText;
	if(m_PreviousText == m_CurrentText)
	{
		m_PreviousText.clear();
		m_Animating = false;
		m_PendingRestart = false;
		return false;
	}

	m_Animating = true;
	m_PendingRestart = true;
	return true;
}

void qm_text_swap::SState::Reset()
{
	m_PreviousText.clear();
	m_CurrentText.clear();
	m_ContentId = 0;
	m_Initialized = false;
	m_Animating = false;
	m_PendingRestart = false;
}

qm_text_swap::SBinding qm_text_swap::Resolve(const IUiContext &Ctx, SState &State, const uint64_t NodeKey,
	const uint64_t ContentId, const char *pText, const SUiAnimTransition &Transition)
{
	SBinding Binding;
	State.Update(ContentId, pText);
	Binding.m_pToText = State.m_CurrentText.c_str();
	if(!State.m_Animating)
		return Binding;

	CUiV2AnimationRuntime *pAnim = Ctx.m_pAnim != nullptr ? Ctx.m_pAnim :
								(Ctx.m_pUi != nullptr ? Ctx.m_pUi->QmAnimationRuntime() : nullptr);
	if(pAnim == nullptr)
	{
		State.m_PreviousText.clear();
		State.m_Animating = false;
		State.m_PendingRestart = false;
		return Binding;
	}

	// 只让真实出图趟推进轨道；启动值 0 在只读趟也先写入，避免同一帧的
	// 背景回放层读到未初始化的旧值而闪一帧完整新文本。
	const bool Blocked = Ctx.m_pUi != nullptr && Ctx.m_pUi->AnimationsBlocked();
	if(State.m_PendingRestart)
	{
		pAnim->SetValue(NodeKey, EUiAnimProperty::ALPHA, 0.0f);
		if(!Blocked)
			State.m_PendingRestart = false;
	}
	const float Progress = Blocked ?
				       pAnim->GetValue(NodeKey, EUiAnimProperty::ALPHA, 1.0f) :
				       ResolveUiAnimValue(*pAnim, NodeKey, EUiAnimProperty::ALPHA, 1.0f,
					       Transition.m_DurationSec, Transition.m_Easing);
	const bool Active = pAnim->HasActiveAnimation(NodeKey, EUiAnimProperty::ALPHA);
	if(!Active && !Blocked)
	{
		State.m_PreviousText.clear();
		State.m_Animating = false;
		Binding.m_pToText = State.m_CurrentText.c_str();
		return Binding;
	}

	Binding.m_pFromText = State.m_PreviousText.empty() ? nullptr : State.m_PreviousText.c_str();
	Binding.m_Progress = std::clamp(Progress, 0.0f, 1.0f);
	Binding.m_Active = State.m_Animating;
	return Binding;
}

float qm_text_swap::SlideDistance()
{
	return g_Config.m_QmUiMotionLevel <= 1 ? ui_token::text_swap::SLIDE_REDUCED : ui_token::text_swap::SLIDE;
}

float qm_text_swap::FromOffsetY(const SBinding &Binding)
{
	return Binding.m_Active ? -SlideDistance() * Binding.m_Progress : 0.0f;
}

float qm_text_swap::ToOffsetY(const SBinding &Binding)
{
	return Binding.m_Active ? SlideDistance() * (1.0f - Binding.m_Progress) : 0.0f;
}

void qm_text_swap::DrawInputEcho(CUi &Ui, const CUIRect &Rect, const float UiScale, const float BodySize,
	const SBinding &Binding, const bool InputActive, const float TrailingWidth)
{
	if(InputActive || !Binding.m_Active || Binding.m_pFromText == nullptr || Binding.m_pFromText[0] == '\0' ||
		Binding.m_Progress >= 0.999f)
		return;

	const ui_widget::SInputFieldLayout Layout =
		ui_widget::ResolveInputFieldLayout(Rect, false, false, UiScale, TrailingWidth, BodySize, 0.0f);
	CUIRect TextRect = Layout.m_ContentRect;
	TextRect.y += FromOffsetY(Binding);

	SLabelProperties Props;
	Props.m_MaxWidth = std::max(1.0f, TextRect.w);
	Props.m_DisallowNewline = true;
	Props.m_EllipsisAtEnd = true;
	const float FontSize = std::min(BodySize, Rect.h * CUi::ms_FontmodHeight);

	// 和输入框共用同一块底色与前景色；退场只压透明度，不再手写「正文 × Fade /
	// 描边 × Fade²」。CUiScopedControlAlphaScale 就是从属行显隐用的那条路径，
	// 黑色描边会先于正文退掉，不会在尾巴上留下一层发黑的轮廓。
	CUiScopedSurfaceText SurfaceText(Ui.TextRender(), ResolveConfiguredInputSurface());
	CUiScopedControlAlphaScale Fade(&Ui, 1.0f - Binding.m_Progress);
	Ui.ClipEnable(&Rect);
	Ui.DoLabel(&TextRect, Binding.m_pFromText, FontSize, TEXTALIGN_ML, Props);
	Ui.ClipDisable();
}
