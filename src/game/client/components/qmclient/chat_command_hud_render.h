#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_COMMAND_HUD_RENDER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_COMMAND_HUD_RENDER_H

#include "chat_command_hud.h"

#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmChatCompletionAppearance.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTextRenderState.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <new>

inline void QmRenderChatCommandHud(const CQmChatCommandHud &Hud, CUi *pUi, ITextRender *pTextRender, vec2 MousePos)
{
	const auto &Layout = Hud.Layout();
	if(Layout.m_VisibleRows == 0)
		return;

	const float Scale = CQmChatCommandHud::UI_SCALE;
	const float FontSize = Layout.m_FontSize;
	const float LayoutScale = FontSize / ui_token::font::BODY;
	const float PanelPaddingX = ui_token::chat::command_hud::PANEL_PADDING_X * LayoutScale;
	const float PanelPaddingY = ui_token::chat::command_hud::PANEL_PADDING_Y * LayoutScale;
	const float RowMarginX = ui_token::chat::command_hud::ROW_MARGIN_X * LayoutScale;
	const float RowMarginY = ui_token::chat::command_hud::ROW_MARGIN_Y * LayoutScale;
	const float RowTextInsetX = RowMarginX + ui_token::chat::command_hud::ROW_TEXT_INSET_X * LayoutScale;
	const float FooterFontSize = FontSize * ui_token::chat::command_hud::FOOTER_FONT_RATIO;
	const SQmChatCompletionAppearance Appearance = QmChatCompletionAppearance();
	const auto &Ime = Appearance.m_Theme;
	const float Rounding = ui_token::chat::command_hud::PANEL_RADIUS * LayoutScale;
	const CUIRect Panel{Layout.m_X, Layout.m_Y, Layout.m_W, Layout.m_H};
	SRoundedSurfaceParams SurfaceParams;
	SurfaceParams.m_Radius = Rounding;
	float ScreenLeft, ScreenTop, ScreenRight, ScreenBottom;
	pUi->Graphics()->GetScreen(&ScreenLeft, &ScreenTop, &ScreenRight, &ScreenBottom);
	SurfaceParams.m_PixelSize = (ScreenBottom - ScreenTop) / std::max(1, pUi->Graphics()->ScreenHeight());
	CUIRect Shadow = Panel;
	Shadow.x += Ime.m_ShadowX * Scale;
	Shadow.y += Ime.m_ShadowY * 0.65f * Scale;
	DrawRoundedSurface(pUi->Graphics(), Shadow, Ime.m_PanelShadow.WithMultipliedAlpha(0.46f), ColorRGBA(), SurfaceParams);
	Shadow = Panel;
	Shadow.y += Ime.m_ShadowY * 1.7f * Scale;
	DrawRoundedSurface(pUi->Graphics(), Shadow, Ime.m_PanelShadow.WithMultipliedAlpha(0.28f), ColorRGBA(), SurfaceParams);
	if(Appearance.m_BackgroundOpacity < 0.999f && g_Config.m_QmGaussianBlur != 0)
		pUi->RenderGaussianBlur(Panel, Appearance.m_BackgroundOpacity, IGraphics::CORNER_ALL, Rounding);
	CUiScopedGaussianBlurSuppression BlurSuppression(pUi);
	const ColorRGBA PanelBorder = ResolveUiStaticBorder(Ime.m_PanelBorder);
	SurfaceParams.m_BorderWidth = PanelBorder.a > 0.0f ? Ime.m_BorderInset * Scale : 0.0f;
	DrawRoundedSurface(pUi->Graphics(), Panel, Appearance.m_Background, PanelBorder, SurfaceParams);
	const CUiScopedTextRenderState TextState(*pTextRender);
	pTextRender->TextOutlineColor(ResolveUiSurfaceForeground(Ime.m_Text).WithAlpha(pTextRender->GetTextOutlineColor().a));
	// 标题、行文字与底栏提示共用同一条左基线：胶囊比文字多缩一档，
	// 标题仍对齐文字而不是胶囊外缘。
	CUIRect Header{Panel.x + PanelPaddingX + RowTextInsetX, Panel.y + PanelPaddingY, std::max(0.0f, Panel.w - 2.0f * (PanelPaddingX + RowTextInsetX)), Layout.m_HeaderFontSize};
	CUIRect CountRect;
	Header.VSplitRight(ui_token::chat::command_hud::HEADER_COUNT_WIDTH * LayoutScale, &Header, &CountRect);
	SLabelProperties LabelProps;
	LabelProps.m_EllipsisAtEnd = true;
	LabelProps.m_StopAtEnd = true;
	LabelProps.m_DisallowNewline = true;
	LabelProps.m_EnableWidthCheck = false;
	// HUD 已按自身坐标缩放字号，不能再被菜单标签默认的最小字号放大。
	LabelProps.m_MinimumFontSize = 0.0f;
	const auto DrawLabel = [&](const CUIRect &Rect, const char *pText, float Size, int Align, ColorRGBA Color) {
		LabelProps.m_MaxWidth = Rect.w;
		pTextRender->TextColor(Color);
		try
		{
			pUi->DoLabel(&Rect, pText, Size, Align, LabelProps);
		}
		catch(const std::bad_alloc &)
		{
			// 文字引擎接管未释放的容器。本帧略过此标签，下帧照常重试。
		}
	};
	DrawLabel(Header, Localize(Hud.HeaderLabelKey()), Layout.m_HeaderFontSize, TEXTALIGN_ML, Ime.m_Text);
	char aCount[48];
	str_format(aCount, sizeof(aCount), "%d-%d / %d", Hud.Offset() + 1, Hud.Offset() + Layout.m_VisibleRows, Hud.Count());
	DrawLabel(CountRect, aCount, FontSize * 0.7f, TEXTALIGN_MR, Ime.m_TextMuted);
	// 分隔线与聊天行菜单共用渐隐细线，不再用整条高对比实线割开标题和行。
	const CUIRect Divider{Panel.x + PanelPaddingX, Panel.y + Layout.m_HeaderHeight - ui_token::spacing::XS * 0.5f, std::max(0.0f, Panel.w - 2.0f * PanelPaddingX), ui_token::spacing::XS};
	ui_widget::DrawFadeDivider(pUi, Divider, ui_widget::EDividerShape::TAPERED);

	const int HoveredRow = Hud.HoveredRow(MousePos.x, MousePos.y);
	for(int Row = 0; Row < Layout.m_VisibleRows; ++Row)
	{
		const int Index = Hud.Offset() + Row;
		const auto &Candidate = Hud.Candidate(Index);
		const CUIRect Rect{Panel.x + PanelPaddingX, Panel.y + Layout.m_HeaderHeight + Row * Layout.m_RowHeight, Panel.w - 2.0f * PanelPaddingX, Layout.m_RowHeight};
		const bool Selected = Hud.Selected() == Index;
		const bool Hovered = HoveredRow == Index;
		// 未用方向键显式选中时，首项是 Tab / 右方向键的默认接受目标，用更柔和的底色给出视觉提示。
		const bool DefaultPrimary = Hud.Selected() < 0 && HoveredRow < 0 && Index == 0;
		const bool Highlighted = Selected || Hovered || DefaultPrimary;
		if(Highlighted)
		{
			// 选中底四周内缩，文字与行背景之间留出呼吸感；末行也不会覆盖面板底圆角。
			CUIRect Selection = Rect;
			Selection.x += RowMarginX;
			Selection.w = std::max(0.0f, Selection.w - 2.0f * RowMarginX);
			Selection.y += RowMarginY;
			Selection.h = std::max(0.0f, Selection.h - 2.0f * RowMarginY);
			SurfaceParams.m_BorderWidth = 0.0f;
			SurfaceParams.m_Radius = std::min(ui_token::chat::command_hud::ROW_RADIUS * LayoutScale, Selection.h * 0.5f);
			DrawRoundedSurface(pUi->Graphics(), Selection, Ime.m_SelectedBg.WithMultipliedAlpha(Selected ? 1.0f : 0.65f), ColorRGBA(), SurfaceParams);
		}
		// 名称 + 说明作为一个整块在行格内垂直居中；胶囊纵向内缩后，
		// 文字仍能上下各留出一条稳定的呼吸缝。
		const float DetailHeight = Layout.m_DetailFontSize > 0.0f ? CQmChatCommandHud::ROW_LINE_GAP + Layout.m_DetailFontSize : 0.0f;
		const float TextBlockHeight = FontSize + DetailHeight;
		const float TextTop = Rect.y + std::max(0.0f, (Rect.h - TextBlockHeight) * 0.5f);
		CUIRect Name{Rect.x + RowTextInsetX, TextTop, std::max(0.0f, Rect.w - 2.0f * RowTextInsetX), FontSize + Scale};
		const float DetailWidth = Name.w;
		if(Candidate.m_UsageCount)
		{
			namespace Token = ui_token::chat::command_hud;
			char aUsage[32];
			str_format(aUsage, sizeof(aUsage), "×%u", Candidate.m_UsageCount);
			const float Size = FontSize * Token::USAGE_FONT_RATIO;
			const float Gap = FontSize * Token::USAGE_GAP_EM;
			const float Width = pTextRender->TextWidth(Size, aUsage);
			// 命令名优先，窄面板放不下两者时不绘制次数。
			if(Width + Gap + pTextRender->TextWidth(FontSize, Candidate.m_Name.c_str()) <= Name.w)
			{
				CUIRect Badge;
				Name.VSplitRight(Width, &Name, &Badge);
				Name.w -= Gap;
				DrawLabel(Badge, aUsage, Size, TEXTALIGN_MR, Ime.m_TextMuted.WithMultipliedAlpha(Token::USAGE_TEXT_ALPHA));
			}
		}
		DrawLabel(Name, Candidate.m_Label.c_str(), FontSize, TEXTALIGN_ML, Highlighted ? Ime.m_TextSelected : Ime.m_Text);
		if(Layout.m_DetailFontSize > 0.0f)
		{
			const CUIRect Detail{Name.x, Name.y + Name.h + CQmChatCommandHud::ROW_LINE_GAP, DetailWidth, Layout.m_DetailFontSize + Scale};
			DrawLabel(Detail, Candidate.m_Detail.c_str(), Layout.m_DetailFontSize, TEXTALIGN_ML, Ime.m_TextMuted);
		}
	}

	const float FooterTop = Panel.y + Panel.h - Layout.m_FooterHeight;
	const CUIRect FooterDivider{Panel.x + PanelPaddingX, FooterTop - ui_token::spacing::XS * 0.5f, std::max(0.0f, Panel.w - 2.0f * PanelPaddingX), ui_token::spacing::XS};
	ui_widget::DrawFadeDivider(pUi, FooterDivider, ui_widget::EDividerShape::TAPERED);
	const CUIRect Footer{Panel.x + PanelPaddingX + RowTextInsetX, FooterTop + ui_token::chat::command_hud::FOOTER_GAP * LayoutScale, std::max(0.0f, Panel.w - 2.0f * (PanelPaddingX + RowTextInsetX)), FooterFontSize + Scale};
	char aFooter[256];
	str_format(aFooter, sizeof(aFooter), "%s · → %s", Localize("Tab / Enter: apply · Up/Down: select"), Localize("Parameter completion"));
	DrawLabel(Footer, aFooter, FooterFontSize, TEXTALIGN_ML, Ime.m_TextMuted);
}

#endif
