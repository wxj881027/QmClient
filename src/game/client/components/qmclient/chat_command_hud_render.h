#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_COMMAND_HUD_RENDER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_COMMAND_HUD_RENDER_H

#include "chat_command_hud.h"

#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmChatCompletionAppearance.h>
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
	const SQmChatCompletionAppearance Appearance = QmChatCompletionAppearance(g_Config);
	const auto &Ime = Appearance.m_Theme;
	const float Rounding = Ime.m_Radius * Scale;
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
	SurfaceParams.m_BorderWidth = Ime.m_BorderInset * Scale;
	DrawRoundedSurface(pUi->Graphics(), Panel, Appearance.m_Background, Ime.m_PanelBorder, SurfaceParams);
	const CUiScopedTextRenderState TextState(*pTextRender);
	pTextRender->TextOutlineColor(ResolveUiSurfaceForeground(Ime.m_Text).WithAlpha(pTextRender->GetTextOutlineColor().a));
	CUIRect Header{Panel.x + 5.0f * Scale, Panel.y, Panel.w - 10.0f * Scale, Layout.m_HeaderHeight};
	CUIRect CountRect;
	Header.VSplitRight(44.0f * Scale, &Header, &CountRect);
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
	const CUIRect Divider{Panel.x + 5.0f * Scale, Panel.y + Layout.m_HeaderHeight - Scale, Panel.w - 10.0f * Scale, 0.5f * Scale};
	Divider.Draw(Ime.m_PanelBorder, IGraphics::CORNER_NONE, 0.0f);

	const int HoveredRow = Hud.HoveredRow(MousePos.x, MousePos.y);
	for(int Row = 0; Row < Layout.m_VisibleRows; ++Row)
	{
		const int Index = Hud.Offset() + Row;
		const auto &Candidate = Hud.Candidate(Index);
		const CUIRect Rect{Panel.x, Panel.y + Layout.m_HeaderHeight + Row * Layout.m_RowHeight, Panel.w, Layout.m_RowHeight};
		const bool Selected = Hud.Selected() == Index;
		const bool Hovered = HoveredRow == Index;
		// 未用方向键显式选中时，首项是 Tab / 右方向键的默认接受目标，用更柔和的底色给出视觉提示。
		const bool DefaultPrimary = Hud.Selected() < 0 && HoveredRow < 0 && Index == 0;
		const bool Highlighted = Selected || Hovered || DefaultPrimary;
		if(Highlighted)
		{
			// 内缩并保留圆角，末行选中时不会覆盖面板底部的圆角边界。
			const float Inset = Scale;
			CUIRect Selection;
			Rect.Margin(Inset, &Selection);
			SurfaceParams.m_BorderWidth = 0.0f;
			SurfaceParams.m_Radius = std::min(Rounding - Inset, Selection.h * 0.5f);
			const float HighlightAlpha = Selected ? 1.0f : (Hovered ? 0.65f : 0.40f);
			DrawRoundedSurface(pUi->Graphics(), Selection, Ime.m_SelectedBg.WithMultipliedAlpha(HighlightAlpha), ColorRGBA(), SurfaceParams);
		}
		CUIRect Name{Rect.x + 5.0f * Scale, Rect.y + CQmChatCommandHud::ROW_PADDING_Y, Rect.w - 10.0f * Scale, FontSize + Scale};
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
		DrawLabel(Name, Candidate.m_Label.c_str(), FontSize, TEXTALIGN_ML, (Selected || Hovered || DefaultPrimary) ? Ime.m_TextSelected : Ime.m_Text);
		if(Layout.m_DetailFontSize > 0.0f)
		{
			const CUIRect Detail{Name.x, Name.y + Name.h + CQmChatCommandHud::ROW_LINE_GAP, DetailWidth, Layout.m_DetailFontSize + Scale};
			DrawLabel(Detail, Candidate.m_Detail.c_str(), Layout.m_DetailFontSize, TEXTALIGN_ML, Ime.m_TextMuted);
		}
	}
}

#endif
