#ifndef GAME_CLIENT_QMUI_UIBUTTONSTYLE_H
#define GAME_CLIENT_QMUI_UIBUTTONSTYLE_H

#include "UiTheme.h"

enum class EUiButtonGeometry
{
	CONTROL,
	START_MENU,
};

// 按用途复用既有圆角；轨道分割不改变所属按钮的数值。
inline float ResolveUiTextButtonRadius(EUiButtonGeometry Geometry = EUiButtonGeometry::CONTROL)
{
	return Geometry == EUiButtonGeometry::START_MENU ? ui_token::radius::MENU : ui_token::radius::BASE;
}

// 按钮表面的实际圆角：长条（宽 ≥ 1.8 倍高）给胶囊端头，接近方形的仍按用途档位，
// 否则方按钮会被压成圆形。填充、外层描边、焦点环必须都走这一处——早先填充按
// 长宽比取胶囊、描边却按用途档位取 8/10，于是悬浮时「填充是胶囊、边框是圆角矩形」。
inline float ResolveUiSurfaceRadius(const CUIRect &Surface, EUiButtonGeometry Geometry = EUiButtonGeometry::CONTROL)
{
	return Surface.w >= Surface.h * 1.8f ? ui_token::radius::PILL : ResolveUiTextButtonRadius(Geometry);
}

struct SUiSecondaryButtonStyle
{
	ColorRGBA m_Fill;
	ColorRGBA m_Border;
};

enum class EUiButtonRole
{
	SECONDARY,
	PRIMARY,
	ICON,
	LIST_ENTRY,
};

struct SUiButtonState
{
	bool m_Enabled = true;
	bool m_Hovered = false;
	bool m_Pressed = false;
	bool m_Selected = false;
};

// 保留基础表面的透明度；状态反馈作为前景覆盖层合成。
inline ColorRGBA BlendUiButtonSurface(ColorRGBA Surface, ColorRGBA Overlay)
{
	const float OverlayAlpha = std::clamp(Overlay.a, 0.0f, 1.0f);
	const float BaseAlpha = std::clamp(Surface.a, 0.0f, 1.0f) * (1.0f - OverlayAlpha);
	const float Alpha = OverlayAlpha + BaseAlpha;
	if(Alpha <= 0.0f)
		return Surface.WithAlpha(0.0f);
	return ColorRGBA(
		(Overlay.r * OverlayAlpha + Surface.r * BaseAlpha) / Alpha,
		(Overlay.g * OverlayAlpha + Surface.g * BaseAlpha) / Alpha,
		(Overlay.b * OverlayAlpha + Surface.b * BaseAlpha) / Alpha, Alpha);
}

// 次级按钮保留配置底色，用公共明暗反馈保证透明或浅色主题也有可见反馈。
inline SUiSecondaryButtonStyle ResolveUiSecondaryButtonStyle(ColorRGBA Surface, ColorRGBA Backdrop, bool Enabled, bool Hovered, bool Pressed)
{
	SUiSecondaryButtonStyle Style{Surface, ResolveUiStaticBorder(ui_token::color::BORDER_SUBTLE)};
	// 拖出按钮时收起按压反馈，点击提交仍由 CUi 的捕获/释放逻辑负责。
	if(!Enabled || !Hovered)
		return Style;
	const ColorRGBA Feedback = ResolveUiIconButtonFeedback(CompositeUiSurface(Surface, Backdrop), true, Hovered, Pressed);
	Style.m_Fill = BlendUiButtonSurface(Surface, Feedback);
	// 填充叠加用自动对比色（深底压白、浅底压黑），描边不跟着走：描边只表达
	// 「这里有反馈」，全站统一取白色悬浮描边。以前描边复用了同一份 Feedback，
	// 于是开关「关着白边、打开黑边」，与按钮的悬停白边割裂。
	Style.m_Border = ui_token::feedback::HOVER_BORDER;
	return Style;
}

// 滑块沿用基础轨道选出的前景，悬浮遮罩和轨道动画不再触发黑白反转。
inline SUiToggleStyle ResolveUiToggleFeedbackStyle(const SUiToggleStyle &Base, ColorRGBA Track, ColorRGBA Backdrop, bool Enabled, bool Hovered, bool Pressed)
{
	const auto Feedback = ResolveUiSecondaryButtonStyle(Track, Backdrop, Enabled, Hovered, Pressed);
	SUiToggleStyle Style = Base;
	Style.m_Track = Feedback.m_Fill;
	Style.m_Border = Feedback.m_Border;
	return Style;
}

// 同类按钮只保留用途差异，主题、禁用和鼠标反馈由这一处解析。
// ListEntryBorder：LIST_ENTRY 默认「选中/悬浮只有填充、不描边」（弹层条目与列表
// 胶囊行同一视觉件）。卡片形态的列表项（资源贴图、皮肤、指令工坊）由调用点显式
// 打开，改为悬浮勾一圈白边；其余角色不受影响。
inline SUiSecondaryButtonStyle ResolveUiButtonStyle(EUiButtonRole Role, ColorRGBA Surface, ColorRGBA Backdrop, const SUiTheme &Theme, const SUiButtonState &State, bool ListEntryBorder = false)
{
	if(Role == EUiButtonRole::PRIMARY)
		Surface = Theme.m_Accent.WithAlpha(Theme.m_Accent.a * 0.18f);
	if(State.m_Selected)
		Surface = BlendUiButtonSurface(Surface, Theme.m_Selected);
	if(!State.m_Enabled)
		Surface.a *= 0.65f;
	if(Role == EUiButtonRole::PRIMARY && State.m_Enabled && State.m_Hovered)
		Surface = Theme.m_Accent;
	auto Style = ResolveUiSecondaryButtonStyle(Surface, Backdrop, State.m_Enabled, State.m_Hovered, State.m_Pressed);
	// 选中态常驻边框只在「显示静态边框」模式下绘制；无边框模式由选中填充承担持续可见性。
	if(State.m_Selected && State.m_Enabled && Role != EUiButtonRole::LIST_ENTRY && UiStaticBordersEnabled())
		Style.m_Border = ResolveUiSecondaryButtonStyle(Surface, Backdrop, true, !State.m_Hovered, false).m_Border;
	// 弹层条目与列表胶囊行是同一个视觉件：选中/悬停只由填充深浅表达，默认不描边。
	// 描边来自反馈遮罩（0.70 白），会在选中项上勾出一圈白边，与「选中 = 填充」的口径相反；
	// 这里清空后，上层 DrawButtonSurface 的 ResolveActiveButtonBorder 也对该 role 早退。
	if(Role == EUiButtonRole::LIST_ENTRY && !ListEntryBorder)
		Style.m_Border = ColorRGBA();
	return Style;
}

#endif
