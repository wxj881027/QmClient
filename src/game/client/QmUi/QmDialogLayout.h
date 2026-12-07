#ifndef GAME_CLIENT_QMUI_QMDIALOGLAYOUT_H
#define GAME_CLIENT_QMUI_QMDIALOGLAYOUT_H

#include "UiTextRenderState.h"
#include "UiTokens.h"

#include <engine/textrender.h>

#include <game/client/ui.h>

#include <algorithm>
#include <initializer_list>
#include <optional>

namespace qm_dialog
{
	struct SMetrics
	{
		float m_MinWidth;
		float m_MaxWidth;
		float m_FontSize;
		float m_LineSpacing;
		float m_Padding;
		float m_LabelGap;
		float m_ButtonHeight;
		float m_ButtonSpacing;
		float m_ButtonPadding;
		float m_ButtonMinFontSize;
		float m_TitleFontSize = 0.0f;
		float m_TitleHeight = 0.0f;
		float m_TitleGap = 0.0f;
	};

	inline SMetrics ConfirmMetrics(float Scale = 1.0f)
	{
		using namespace ui_token::confirm_dialog;
		return {MIN_WIDTH * Scale, MAX_WIDTH * Scale, FONT_SIZE * Scale, LINE_SPACING * Scale, PADDING * Scale,
			LABEL_GAP * Scale, BUTTON_HEIGHT * Scale, BUTTON_SPACING * Scale, BUTTON_PADDING * Scale, BUTTON_MIN_FONT_SIZE * Scale,
			TITLE_FONT_SIZE * Scale, TITLE_HEIGHT * Scale, TITLE_GAP * Scale};
	}

	inline constexpr SMetrics POPCONFIRM_METRICS = {
		ui_token::popconfirm::MIN_WIDTH, ui_token::popconfirm::MAX_WIDTH, ui_token::popconfirm::FONT_SIZE,
		ui_token::popconfirm::LINE_SPACING, ui_token::popconfirm::PADDING, ui_token::popconfirm::LABEL_GAP,
		ui_token::popconfirm::BUTTON_HEIGHT, ui_token::popconfirm::BUTTON_SPACING, ui_token::popconfirm::BUTTON_PADDING,
		ui_token::popconfirm::BUTTON_MIN_FONT_SIZE};

	inline CUIRect InsetBounds(CUIRect Bounds, float Margin)
	{
		Bounds.w = std::max(0.0f, Bounds.w);
		Bounds.h = std::max(0.0f, Bounds.h);
		Bounds.Margin(vec2(std::min(Margin, Bounds.w / 4.0f), std::min(Margin, Bounds.h / 4.0f)), &Bounds);
		return Bounds;
	}

	struct SSize
	{
		float m_Width;
		float m_Height;
		float m_Inset;
	};

	inline SSize Measure(ITextRender &Text, const CUIRect &Available, const SMetrics &Metrics,
		const char *pMessage, std::initializer_list<const char *> ButtonLabels = {}, const char *pTitle = "")
	{
		const auto NaturalWidth = [&](float FontSize, const char *pLabel) {
			return pLabel[0] == '\0' ? 0.0f : ui_token::control::ResolveTextMaxWidth(Text.TextWidth(FontSize, pLabel));
		};
		const int ButtonCount = static_cast<int>(ButtonLabels.size());
		const bool HasButtons = ButtonCount > 0;
		float ButtonsWidth = 0.0f;
		if(HasButtons)
		{
			float WidestLabel = 0.0f;
			for(const char *pLabel : ButtonLabels)
				WidestLabel = std::max(WidestLabel, NaturalWidth(Metrics.m_FontSize, pLabel));
			const float ButtonInset = Metrics.m_ButtonPadding + ui_token::dropdown::EntryInsetX(Metrics.m_FontSize, Metrics.m_ButtonHeight);
			ButtonsWidth = ButtonCount * (WidestLabel + 2.0f * ButtonInset) + (ButtonCount - 1) * Metrics.m_ButtonSpacing;
		}

		const float ContentWidth = std::max({NaturalWidth(Metrics.m_FontSize, pMessage), NaturalWidth(Metrics.m_TitleFontSize, pTitle), ButtonsWidth});
		const float MaxWidth = std::max(0.0f, std::min(Metrics.m_MaxWidth, Available.w));
		const float Width = std::clamp(ContentWidth + 2.0f * Metrics.m_Padding, std::min(Metrics.m_MinWidth, MaxWidth), MaxWidth);
		const float Inset = std::min({Metrics.m_Padding, Width / 4.0f, std::max(0.0f, Available.h) / 4.0f});
		const float LineWidth = Width - 2.0f * Inset;
		const float MessageHeight = LineWidth > 0.0f && pMessage[0] != '\0' ?
						    Text.TextBoundingBox(Metrics.m_FontSize, pMessage, -1, LineWidth, Metrics.m_LineSpacing).m_H :
						    0.0f;
		const float TitleHeight = pTitle[0] != '\0' ? Metrics.m_TitleHeight + Metrics.m_TitleGap : 0.0f;
		const float ActionHeight = HasButtons ? Metrics.m_ButtonHeight + Metrics.m_LabelGap : 0.0f;
		const float Height = std::min(std::max(0.0f, Available.h), MessageHeight + TitleHeight + ActionHeight + 2.0f * Inset);
		return {Width, Height, Inset};
	}

	inline CUIRect DrawContent(CUi &Ui, CUIRect View, const SMetrics &Metrics, const char *pMessage,
		bool HasButtons, const char *pTitle = "", std::optional<ColorRGBA> TextColor = std::nullopt)
	{
		CUIRect Buttons{};
		if(HasButtons)
		{
			View.HSplitBottom(std::min(View.h, Metrics.m_ButtonHeight), &View, &Buttons);
			View.h = std::max(0.0f, View.h - Metrics.m_LabelGap);
		}

		if(Ui.DrawingSuppressed() || View.w <= 0.0f || View.h <= 0.0f)
			return Buttons;

		if(pTitle[0] != '\0' && View.h >= Metrics.m_TitleHeight)
		{
			CUIRect Title;
			View.HSplitTop(Metrics.m_TitleHeight, &Title, &View);
			Ui.DoLabel(&Title, pTitle, Metrics.m_TitleFontSize, TEXTALIGN_ML,
				{.m_MaxWidth = Title.w, .m_DisallowNewline = true, .m_EllipsisAtEnd = true, .m_MinimumFontSize = Metrics.m_ButtonMinFontSize});
			View.HSplitTop(std::min(View.h, Metrics.m_TitleGap), nullptr, &View);
		}

		if(View.h > 0.0f && pMessage[0] != '\0')
		{
			ITextRender &Text = *Ui.TextRender();
			const CUiScopedTextRenderState TextState(Text);
			if(TextColor)
				Text.TextColor(*TextColor);
			CTextCursor Cursor;
			Cursor.SetPosition(vec2(View.x, View.y));
			Cursor.m_FontSize = Metrics.m_FontSize;
			Cursor.m_LineWidth = View.w;
			Cursor.m_LineSpacing = Metrics.m_LineSpacing;
			// 视口过矮时保留完整按钮区，正文只绘制在分给它的空间内。
			Ui.ClipEnable(&View);
			try
			{
				Text.TextEx(&Cursor, pMessage);
			}
			catch(...)
			{
				Ui.ClipDisable();
				throw;
			}
			Ui.ClipDisable();
		}
		return Buttons;
	}

	inline bool DrawButton(CUi &Ui, CButtonContainer &Id, const CUIRect &Row, const SMetrics &Metrics,
		const char *pLabel, int Index, int Count, bool Danger = false)
	{
		if(Row.w <= 0.0f || Row.h <= 0.0f)
			return false;

		const float Spacing = std::min(Metrics.m_ButtonSpacing, Row.w / (2.0f * Count));
		const float Width = (Row.w - (Count - 1) * Spacing) / Count;
		const CUIRect Button{Row.x + Index * (Width + Spacing), Row.y, Width, Row.h};
		const float Padding = std::min({Metrics.m_ButtonPadding, Button.w / 8.0f, Button.h / 3.0f});
		const float FontSize = std::min(Metrics.m_FontSize, Button.h - 2.0f * Padding);
		const float InsetX = std::min(ui_token::dropdown::EntryInsetX(FontSize, Button.h), Button.w / 4.0f);
		return Ui.DoButton_PopupMenu(&Id, FontSize >= 1.0f ? pLabel : "", &Button, FontSize, TEXTALIGN_MC,
			Padding, false, true, Danger ? std::optional<ColorRGBA>(ui_token::color::DANGER) : std::nullopt,
			std::min(Metrics.m_ButtonMinFontSize, FontSize), InsetX, false, ui_token::confirm_dialog::BUTTON_TEXT_CONTRAST);
	}
} // namespace qm_dialog

#endif // GAME_CLIENT_QMUI_QMDIALOGLAYOUT_H
