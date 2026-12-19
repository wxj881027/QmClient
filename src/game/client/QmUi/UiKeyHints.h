#ifndef GAME_CLIENT_QMUI_UIKEYHINTS_H
#define GAME_CLIENT_QMUI_UIKEYHINTS_H

#include "UiContext.h"
#include "UiSurface.h"
#include "UiTheme.h"
#include "UiTokens.h"

#include <engine/textrender.h>

#include <game/client/qm_icon.h>
#include <game/client/ui.h>

#include <algorithm>
#include <cmath>

namespace ui_widget
{
	// 操作提示条里的单条提示：一个或多个键帽 + 对应动作文案。
	// 键名由调用点全部大写传入（ESC、SPACE、R 等），方向键用 ← → ↑ ↓。
	struct SKeyHintItem
	{
		const char *m_pKey;
		const char *m_pLabel;
		// 方向键等图标键用 Qm 图标绘制，避免 Unicode 箭头字形在不同 fallback 字体里
		// 视觉基线偏下；普通字母/数字键保持文本。
		EQmIcon m_Icon = EQmIcon::COUNT;
		const char *m_pIconFallback = nullptr;
		// 成对方向键合成一组提示（← → 同一项、↑ ↓ 同一项），共享一个说明标签。
		EQmIcon m_Icon2 = EQmIcon::COUNT;
		const char *m_pIconFallback2 = nullptr;
	};

	struct SKeyHintMetrics
	{
		float m_FontSize = ui_token::font::SMALL;
		float m_FirstKeyWidth = 0.0f;
		float m_SecondKeyWidth = 0.0f;
		float m_KeyWidth = 0.0f;
		float m_LabelWidth = 0.0f;
	};

	// 独立键帽的统一外观；默认走全局控件表面和配置文字色，聊天补全等特殊面板可传自定义颜色。
	struct SKeyCapStyle
	{
		bool m_UseConfiguredSurface = true;
		bool m_UseConfiguredText = true;
		ColorRGBA m_Fill = ui_token::color::COLOR_TRANSPARENT;
		ColorRGBA m_Border = ui_token::color::COLOR_TRANSPARENT;
		ColorRGBA m_Text = ui_token::color::TEXT_PRIMARY;
		float m_Radius = ui_token::radius::TIGHT;
	};

	// 所有“按哪个键”提示统一走这一个键帽绘制：圆角底、边框、居中文本/图标。
	inline void DrawKeyCap(const IUiContext &Ctx, const CUIRect &Rect, const char *pKey, const float FontSize = ui_token::font::SMALL,
		const EQmIcon Icon = EQmIcon::COUNT, const char *pIconFallback = nullptr, const SKeyCapStyle *pStyle = nullptr)
	{
		if(Ctx.m_pUi == nullptr || Rect.w <= 0.0f || Rect.h <= 0.0f)
			return;
		const SKeyCapStyle Style = pStyle != nullptr ? *pStyle : SKeyCapStyle{};
		const ColorRGBA Fill = Style.m_UseConfiguredSurface ? ResolveConfiguredControlSurface() : Style.m_Fill;
		const ColorRGBA Border = Style.m_UseConfiguredSurface ? ResolveUiStaticBorder(ui_token::color::BORDER_SUBTLE) : Style.m_Border;
		const float PixelSize = Ctx.m_pUi->PixelSize();
		const float BorderWidth = Style.m_UseConfiguredSurface ? ResolveUiStaticBorderWidth(PixelSize) : (Border.a > 0.0f ? PixelSize : 0.0f);
		DrawRoundedSurface(Ctx, Rect, Fill, Border, Style.m_Radius, BorderWidth);
		if(Ctx.m_pUi->DrawingSuppressed())
			return;
		ITextRender *pTextRender = Ctx.m_pTextRender != nullptr ? Ctx.m_pTextRender : Ctx.m_pUi->TextRender();
		const ColorRGBA TextColor = Style.m_UseConfiguredText ? ResolveConfiguredTextColor() : Style.m_Text;
		const ColorRGBA PreviousColor = pTextRender != nullptr ? pTextRender->GetTextColor() : TextColor;
		if(pTextRender != nullptr)
			pTextRender->TextColor(TextColor);
		CUIRect LabelRect = Rect;
		SLabelProperties Props;
		Props.m_EnableWidthCheck = false;
		Props.m_MinimumFontSize = 0.0f;
		Props.m_DisallowNewline = true;
		if(Icon != EQmIcon::COUNT)
			Ctx.m_pUi->DoLabel_QmIcon(&LabelRect, Icon, pIconFallback, FontSize, TEXTALIGN_MC);
		else
			Ctx.m_pUi->DoLabel(&LabelRect, pKey != nullptr ? pKey : "", FontSize, TEXTALIGN_MC, Props);
		if(pTextRender != nullptr)
			pTextRender->TextColor(PreviousColor);
	}

	inline float KeyHintHeight(const float FontSize = ui_token::font::SMALL)
	{
		return std::max(ui_token::settings::ROW_HEIGHT + ui_token::spacing::XS, FontSize + 2.0f * ui_token::spacing::XS);
	}

	inline float KeyHintKeyWidth(ITextRender &TextRender, const char *pKey, const EQmIcon Icon, const float FontSize)
	{
		float Width = 0.0f;
		if(pKey != nullptr && pKey[0] != '\0')
			Width = std::ceil(TextRender.TextWidth(FontSize, pKey)) + 2.0f * ui_token::spacing::XS + 2.0f;
		if(Icon != EQmIcon::COUNT)
			Width = std::max(Width, std::ceil(FontSize) + 2.0f * ui_token::spacing::XS + 2.0f);
		return Width;
	}

	inline SKeyHintMetrics ResolveKeyHintMetrics(const IUiContext &Ctx, const SKeyHintItem &Item, const float FontSize)
	{
		SKeyHintMetrics Metrics;
		Metrics.m_FontSize = FontSize;
		ITextRender *pTextRender = Ctx.m_pTextRender != nullptr ? Ctx.m_pTextRender : (Ctx.m_pUi != nullptr ? Ctx.m_pUi->TextRender() : nullptr);
		if(pTextRender == nullptr)
			return Metrics;
		// 文本宽度含亚像素误差，直接作为 DoLabel 的最大宽度会把最后一个字吃掉变成省略号。
		// 统一向上取整再留一像素余量，并在绘制键帽时关闭宽度检查。
		Metrics.m_FirstKeyWidth = KeyHintKeyWidth(*pTextRender, Item.m_pKey, Item.m_Icon, FontSize);
		if(Item.m_Icon2 != EQmIcon::COUNT)
			Metrics.m_SecondKeyWidth = KeyHintKeyWidth(*pTextRender, nullptr, Item.m_Icon2, FontSize);
		Metrics.m_KeyWidth = Metrics.m_FirstKeyWidth + (Metrics.m_SecondKeyWidth > 0.0f ? ui_token::spacing::XS + Metrics.m_SecondKeyWidth : 0.0f);
		Metrics.m_LabelWidth = Item.m_pLabel != nullptr ? std::ceil(pTextRender->TextWidth(FontSize, Item.m_pLabel)) + 1.0f : 0.0f;
		return Metrics;
	}

	inline float MeasureKeyHintPill(const IUiContext &Ctx, const SKeyHintItem *pItems, const int Count, const float FontSize = ui_token::font::SMALL)
	{
		if(pItems == nullptr || Count <= 0)
			return 0.0f;
		float Width = 2.0f * ui_token::spacing::SM;
		for(int i = 0; i < Count; ++i)
		{
			const auto Metrics = ResolveKeyHintMetrics(Ctx, pItems[i], FontSize);
			if(i > 0)
				Width += ui_token::spacing::MD;
			Width += Metrics.m_KeyWidth;
			if(Metrics.m_LabelWidth > 0.0f)
				Width += ui_token::spacing::XS + Metrics.m_LabelWidth;
		}
		return Width;
	}

	// 左上角操作提示：外层是真正按半高裁剪的胶囊，内部每个按键独立成键帽。
	// 背景、键帽、边框、文字颜色全部取 UiTheme / ui_token::color，不再各写一套圆角矩形。
	inline void DrawKeyHintPill(const IUiContext &Ctx, const CUIRect &Rect, const SKeyHintItem *pItems, const int Count, const float FontSize = ui_token::font::SMALL)
	{
		if(Ctx.m_pUi == nullptr || pItems == nullptr || Count <= 0 || Rect.w <= 0.0f || Rect.h <= 0.0f)
			return;

		const float Radius = ui_token::radius::PILL;
		DrawRoundedSurface(Ctx, Rect, ui_token::color::SURFACE_OVERLAY, ui_token::color::COLOR_TRANSPARENT, Radius);
		if(Ctx.m_pUi->DrawingSuppressed())
			return;

		ITextRender *pTextRender = Ctx.m_pTextRender != nullptr ? Ctx.m_pTextRender : Ctx.m_pUi->TextRender();
		// 键帽四周与胶囊外缘和文字都留出明显边距；只缩小键帽，不把背景贴到胶囊边上。
		const float KeyInset = std::min(ui_token::spacing::XS, Rect.h * 0.2f);
		const float KeyHeight = std::max(0.0f, Rect.h - 2.0f * KeyInset);
		const float KeyY = Rect.y + KeyInset;
		CUIRect Row = Rect;
		Row.VMargin(ui_token::spacing::SM, &Row);
		const CUIRect Clip = Row;
		if(Row.w <= 0.0f)
			return;
		Ctx.m_pUi->ClipEnable(&Clip);
		const auto DrawKey = [&](const float Width, const char *pKey, const EQmIcon Icon, const char *pFallback) {
			if(Width <= 0.0f || Row.w <= 0.0f)
				return;
			const float DrawWidth = std::min(Width, Row.w);
			const CUIRect KeyRect{Row.x, KeyY, DrawWidth, KeyHeight};
			DrawKeyCap(Ctx, KeyRect, pKey, FontSize, Icon, pFallback);
			Row.VSplitLeft(DrawWidth, nullptr, &Row);
		};
		for(int i = 0; i < Count && Row.w > 0.0f; ++i)
		{
			const auto Metrics = ResolveKeyHintMetrics(Ctx, pItems[i], FontSize);
			if(i > 0)
			{
				const float Gap = std::min(ui_token::spacing::MD, Row.w);
				Row.VSplitLeft(Gap, nullptr, &Row);
			}
			if(Row.w <= 0.0f)
				break;
			DrawKey(Metrics.m_FirstKeyWidth, pItems[i].m_pKey, pItems[i].m_Icon, pItems[i].m_pIconFallback);
			if(Metrics.m_SecondKeyWidth > 0.0f && Row.w > 0.0f)
			{
				const float PairGap = std::min(ui_token::spacing::XS, Row.w);
				Row.VSplitLeft(PairGap, nullptr, &Row);
				DrawKey(Metrics.m_SecondKeyWidth, nullptr, pItems[i].m_Icon2, pItems[i].m_pIconFallback2);
			}
			if(Metrics.m_LabelWidth > 0.0f && Row.w > 0.0f)
			{
				const float LabelGap = std::min(ui_token::spacing::XS, Row.w);
				Row.VSplitLeft(LabelGap, nullptr, &Row);
				CUIRect LabelRect{Row.x, Rect.y, std::min(Metrics.m_LabelWidth, Row.w), Rect.h};
				SLabelProperties LabelProps;
				LabelProps.m_MaxWidth = LabelRect.w;
				LabelProps.m_EnableWidthCheck = false;
				Ctx.m_pUi->DoLabel(&LabelRect, pItems[i].m_pLabel, FontSize, TEXTALIGN_ML, LabelProps);
				Row.VSplitLeft(LabelRect.w, nullptr, &Row);
			}
		}
		Ctx.m_pUi->ClipDisable();
	}
} // namespace ui_widget

#endif
