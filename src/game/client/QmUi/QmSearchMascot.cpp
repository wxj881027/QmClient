#include "QmSearchMascot.h"

#include "UiSurface.h"

#include <game/client/animstate.h>
#include <game/client/render.h>
#include <game/client/ui.h>

#include <algorithm>

void qm_search_mascot::Render(CUi *pUi, CRenderTools *pRenderTools, const CTeeRenderInfo &SkinInfo, const CUIRect &Rect, const SPose &Pose, vec2 Direction)
{
	if(!Pose.m_Draw || pUi->DrawingSuppressed() || Rect.w <= 0.0f || Rect.h <= 0.0f)
		return;
	const float Size = std::min(Rect.w, Rect.h);
	// 地面软影随弹跳高度收缩；只用圆角面片，不引入额外贴图。
	const float Lift = std::clamp(-Pose.m_OffsetY / std::max(1.0f, Size * 0.35f), 0.0f, 1.0f);
	const float ShadowScale = 1.0f - Lift * 0.3f;
	CUIRect Shadow{
		Rect.x + Rect.w * (1.0f - 0.6f * ShadowScale) * 0.5f,
		Rect.y + Rect.h - Rect.h * 0.08f * ShadowScale,
		Rect.w * 0.6f * ShadowScale,
		Rect.h * 0.08f * ShadowScale};
	const ColorRGBA ShadowFill = ui_token::color::SURFACE_SHADOW.WithMultipliedAlpha(Pose.m_Alpha);
	DrawRoundedSurface(pUi, Shadow, ShadowFill, ui_token::color::COLOR_TRANSPARENT, Shadow.h * 0.5f);

	CTeeRenderInfo Info = SkinInfo;
	Info.m_Size = Size;
	vec2 OffsetToMid;
	CRenderTools::GetRenderTeeOffsetToRenderedTee(CAnimState::GetIdle(), &Info, OffsetToMid);
	const vec2 Position = Rect.Center() + OffsetToMid + vec2(0.0f, Pose.m_OffsetY);
	pRenderTools->RenderTee(CAnimState::GetIdle(), &Info, Pose.m_Emote, Direction, Position, Pose.m_Alpha,
		vec2(Pose.m_BodyScaleX, Pose.m_BodyScaleY), vec2(Pose.m_FeetScaleX, Pose.m_FeetScaleY), Pose.m_BodyAngle, Pose.m_FeetAngle);
}
