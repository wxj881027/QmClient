#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_ASSETS_PREVIEW_LAYOUT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_ASSETS_PREVIEW_LAYOUT_H

#include <game/client/QmUi/UiTokens.h>
#include <game/client/ui_rect.h>

#include <algorithm>

// 资源大图预览的纯几何：目标图适配、从卡片按钮原点到大图的共享元素插值、
// 底部悬浮信息条随展开进度出场。渲染与测试共用这一份。
inline CUIRect AssetsPreviewAvailableRect(const CUIRect &Screen)
{
	const float MarginX = std::max(ui_token::spacing::LG, Screen.w * 0.08f);
	const float MarginTop = std::max(ui_token::spacing::LG, Screen.h * 0.06f);
	const float BottomReserve = std::max(72.0f, Screen.h * 0.16f);
	CUIRect Available;
	Available.x = Screen.x + MarginX;
	Available.y = Screen.y + MarginTop;
	Available.w = std::max(0.0f, Screen.w - 2.0f * MarginX);
	Available.h = std::max(0.0f, Screen.h - MarginTop - BottomReserve);
	return Available;
}

inline CUIRect AssetsPreviewTargetImageRect(const CUIRect &Screen, float ContentWidth, float ContentHeight)
{
	const CUIRect Available = AssetsPreviewAvailableRect(Screen);
	const float SafeWidth = std::max(ContentWidth, 1.0f);
	const float SafeHeight = std::max(ContentHeight, 1.0f);
	const float Scale = std::min(Available.w / SafeWidth, Available.h / SafeHeight);
	const float Width = SafeWidth * Scale;
	const float Height = SafeHeight * Scale;
	return CUIRect{
		Available.x + (Available.w - Width) * 0.5f,
		Available.y + (Available.h - Height) * 0.5f,
		Width,
		Height};
}

inline CUIRect AssetsPreviewInterpolateRect(const CUIRect &Origin, const CUIRect &Target, float Progress)
{
	const float T = std::clamp(Progress, 0.0f, 1.0f);
	return CUIRect{
		Origin.x + (Target.x - Origin.x) * T,
		Origin.y + (Target.y - Origin.y) * T,
		Origin.w + (Target.w - Origin.w) * T,
		Origin.h + (Target.h - Origin.h) * T};
}

inline float AssetsPreviewInterpolateRadius(const CUIRect &Origin, const CUIRect &Target, float Progress, float TargetRadius)
{
	const float T = std::clamp(Progress, 0.0f, 1.0f);
	const float OriginRadius = std::min(Origin.w, Origin.h) * 0.5f;
	const float ClampedTarget = std::clamp(TargetRadius, 0.0f, std::min(Target.w, Target.h) * 0.5f);
	return std::max(0.0f, OriginRadius + (ClampedTarget - OriginRadius) * T);
}

inline float AssetsPreviewInfoReveal(float Progress)
{
	return std::clamp((Progress - 0.25f) / 0.75f, 0.0f, 1.0f);
}

// SDF 圆角图片按当前显示矩形铺满整张纹理时的 UV 缩放；缩放为 0 会采样不到图。
inline vec2 AssetsPreviewImageUVScale(const CUIRect &Rect)
{
	return vec2(1.0f / std::max(Rect.w, 0.0001f), 1.0f / std::max(Rect.h, 0.0001f));
}

#endif
