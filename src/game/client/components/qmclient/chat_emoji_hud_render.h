#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_EMOJI_HUD_RENDER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_EMOJI_HUD_RENDER_H

#include "chat_emoji.h"
#include "chat_emoji_hud.h"

#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmChatCompletionAppearance.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiKeyHints.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTextRenderState.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <algorithm>
#include <new>

template<typename FDrawEmoji>
inline void QmRenderChatEmojiHudWithDrawer(const CQmChatEmojiHud &Hud, CUi *pUi, ITextRender *pTextRender, vec2 MousePos, FDrawEmoji &&DrawEmoji)
{
	namespace Token = ui_token::chat::emoji_hud;
	const auto &Layout = Hud.Layout();
	if(Layout.m_VisibleRows <= 0 || Layout.m_Columns <= 0)
		return;

	const float ChromeScale = Token::CHROME_SCALE;
	const SQmChatCompletionAppearance Appearance = QmChatCompletionAppearance();
	const auto &Ime = Appearance.m_Theme;
	const float Rounding = Ime.m_Radius * ChromeScale;
	const CUIRect Panel{Layout.m_X, Layout.m_Y, Layout.m_W, Layout.m_H};

	SRoundedSurfaceParams SurfaceParams;
	SurfaceParams.m_Radius = Rounding;
	float ScreenLeft, ScreenTop, ScreenRight, ScreenBottom;
	pUi->Graphics()->GetScreen(&ScreenLeft, &ScreenTop, &ScreenRight, &ScreenBottom);
	SurfaceParams.m_PixelSize = (ScreenBottom - ScreenTop) / std::max(1, pUi->Graphics()->ScreenHeight());

	CUIRect Shadow = Panel;
	Shadow.x += Ime.m_ShadowX * ChromeScale;
	Shadow.y += Ime.m_ShadowY * Token::SHADOW_NEAR_Y_SCALE * ChromeScale;
	DrawRoundedSurface(pUi->Graphics(), Shadow, Ime.m_PanelShadow.WithMultipliedAlpha(Token::SHADOW_NEAR_ALPHA), ui_token::color::COLOR_TRANSPARENT, SurfaceParams);
	Shadow = Panel;
	Shadow.y += Ime.m_ShadowY * Token::SHADOW_FAR_Y_SCALE * ChromeScale;
	DrawRoundedSurface(pUi->Graphics(), Shadow, Ime.m_PanelShadow.WithMultipliedAlpha(Token::SHADOW_FAR_ALPHA), ui_token::color::COLOR_TRANSPARENT, SurfaceParams);

	if(Appearance.m_BackgroundOpacity < 0.999f && g_Config.m_QmGaussianBlur != 0)
		pUi->RenderGaussianBlur(Panel, Appearance.m_BackgroundOpacity, IGraphics::CORNER_ALL, Rounding);
	CUiScopedGaussianBlurSuppression BlurSuppression(pUi);
	const ColorRGBA PanelBorder = ResolveUiStaticBorder(Ime.m_PanelBorder);
	SurfaceParams.m_BorderWidth = PanelBorder.a > 0.0f ? Ime.m_BorderInset * ChromeScale : 0.0f;
	DrawRoundedSurface(pUi->Graphics(), Panel, Appearance.m_Background, PanelBorder, SurfaceParams);

	const CUiScopedTextRenderState TextState(*pTextRender);
	pTextRender->TextOutlineColor(ResolveUiSurfaceForeground(Ime.m_Text).WithAlpha(pTextRender->GetTextOutlineColor().a));
	SLabelProperties LabelProps;
	LabelProps.m_EllipsisAtEnd = true;
	LabelProps.m_StopAtEnd = true;
	LabelProps.m_DisallowNewline = true;
	LabelProps.m_EnableWidthCheck = false;
	// HUD 已按聊天坐标缩放字号，不能再被菜单标签默认的最小字号放大。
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

	CUIRect Header{Panel.x + Token::PANEL_PADDING_X, Panel.y, std::max(0.0f, Panel.w - Token::PANEL_PADDING_X * 2.0f), Layout.m_HeaderHeight};
	CUIRect CountRect;
	const float CountWidth = std::min(Token::HEADER_COUNT_WIDTH, Header.w * 0.4f);
	Header.VSplitRight(CountWidth, &Header, &CountRect);
	DrawLabel(Header, Hud.Browsing() ? Localize("Emoticons") : Localize("Emoji completion"), Layout.m_HeaderFontSize, TEXTALIGN_ML, Ime.m_Text);

	const int FirstVisible = Hud.FirstVisibleIndex();
	const int LastVisible = Hud.LastVisibleIndex();
	char aCount[48];
	if(FirstVisible == 0 && LastVisible == Hud.Count())
		str_format(aCount, sizeof(aCount), "%d", Hud.Count());
	else
		str_format(aCount, sizeof(aCount), "%d-%d / %d", FirstVisible + 1, LastVisible, Hud.Count());
	DrawLabel(CountRect, aCount, Layout.m_HeaderFontSize * Token::COUNT_FONT_RATIO, TEXTALIGN_MR, Ime.m_TextMuted);

	const CUIRect Divider{Panel.x + Token::PANEL_PADDING_X, Panel.y + Layout.m_HeaderHeight - ui_token::spacing::XS * 0.5f, std::max(0.0f, Panel.w - Token::PANEL_PADDING_X * 2.0f), ui_token::spacing::XS};
	ui_widget::DrawFadeDivider(pUi, Divider, ui_widget::EDividerShape::TAPERED);

	const int HoveredIndex = Hud.HoveredIndex(MousePos.x, MousePos.y);
	for(int Index = FirstVisible; Index < LastVisible; ++Index)
	{
		CQmChatEmojiHud::SRect CellGeom;
		if(!Hud.CellRect(Index, CellGeom))
			continue;
		const auto &Candidate = Hud.Candidate(Index);
		const CUIRect Cell{CellGeom.m_X, CellGeom.m_Y, CellGeom.m_W, CellGeom.m_H};
		const bool Selected = Hud.Selected() == Index;
		const bool Highlighted = Selected || HoveredIndex == Index;

		if(Highlighted)
		{
			SRoundedSurfaceParams CellParams = SurfaceParams;
			CellParams.m_Radius = std::min(Token::CELL_RADIUS, std::min(Cell.w, Cell.h) * 0.5f);
			CellParams.m_BorderWidth = Ime.m_BorderInset * ChromeScale;
			const ColorRGBA FillColor = Ime.m_SelectedBg.WithMultipliedAlpha(Selected ? 1.0f : Token::HOVER_BG_ALPHA);
			const ColorRGBA BorderColor = Ime.m_TextSelected.WithMultipliedAlpha(Selected ? Token::SELECTED_BORDER_ALPHA : Token::HOVER_BORDER_ALPHA);
			DrawRoundedSurface(pUi->Graphics(), Cell, FillColor, BorderColor, CellParams);
		}

		const float Grow = Highlighted ? Token::CELL_HOVER_GROW : 0.0f;
		const float DrawEmojiSize = std::min(Layout.m_EmojiSize + Grow, std::min(Cell.w - 1.0f, Layout.m_EmojiSize + Token::CELL_PADDING_TOP));
		const float EmojiX = Cell.x + (Cell.w - DrawEmojiSize) * 0.5f;
		const float EmojiY = Cell.y + Token::CELL_PADDING_TOP + (Layout.m_EmojiSize - DrawEmojiSize) * 0.5f;
		const CUIRect EmojiRect{EmojiX, EmojiY, DrawEmojiSize, DrawEmojiSize};

		if(!DrawEmoji(Candidate.m_Emoji, EmojiRect))
		{
			// 贴图异步解码中时绘制柔和占位块，避免宫格出现空洞。
			SRoundedSurfaceParams PlaceholderParams = SurfaceParams;
			PlaceholderParams.m_Radius = std::min(Token::CELL_RADIUS, DrawEmojiSize * 0.25f);
			PlaceholderParams.m_BorderWidth = Ime.m_BorderInset * ChromeScale;
			DrawRoundedSurface(pUi->Graphics(), EmojiRect,
				Ime.m_Text.WithMultipliedAlpha(Token::PLACEHOLDER_BG_ALPHA),
				Ime.m_PanelBorder.WithMultipliedAlpha(Token::PLACEHOLDER_BORDER_ALPHA),
				PlaceholderParams);
		}

		const float CodeY = Cell.y + Token::CELL_PADDING_TOP + Layout.m_EmojiSize + Token::CELL_EMOJI_CODE_GAP;
		const float CodeH = std::max(Layout.m_CodeFontSize, Cell.y + Cell.h - Token::CELL_PADDING_BOTTOM - CodeY);
		const CUIRect CodeRect{Cell.x + 1.0f, CodeY, std::max(0.0f, Cell.w - 2.0f), CodeH};
		DrawLabel(CodeRect, Candidate.m_Code.c_str(), Layout.m_CodeFontSize, TEXTALIGN_MC, Highlighted ? Ime.m_TextSelected : Ime.m_Text);
	}

	CQmChatEmojiHud::SRect TrackGeom;
	CQmChatEmojiHud::SRect ThumbGeom;
	if(Hud.ScrollbarTrackRect(TrackGeom) && Hud.ScrollbarThumbRect(ThumbGeom))
	{
		SRoundedSurfaceParams RailParams = SurfaceParams;
		RailParams.m_BorderWidth = 0.0f;
		RailParams.m_Radius = TrackGeom.m_W * 0.5f;
		const CUIRect Track{TrackGeom.m_X, TrackGeom.m_Y, TrackGeom.m_W, TrackGeom.m_H};
		const CUIRect Thumb{ThumbGeom.m_X, ThumbGeom.m_Y, ThumbGeom.m_W, ThumbGeom.m_H};
		DrawRoundedSurface(pUi->Graphics(), Track, Ime.m_PanelBorder.WithMultipliedAlpha(0.55f), ui_token::color::COLOR_TRANSPARENT, RailParams);
		DrawRoundedSurface(pUi->Graphics(), Thumb, Ime.m_TextMuted.WithMultipliedAlpha(0.85f), ui_token::color::COLOR_TRANSPARENT, RailParams);
	}
}

inline void QmRenderChatEmojiHud(const CQmChatEmojiHud &Hud, CUi *pUi, ITextRender *pTextRender, vec2 MousePos, CQmChatEmoji *pEmoji = nullptr)
{
	QmRenderChatEmojiHudWithDrawer(Hud, pUi, pTextRender, MousePos, [&](EQmChatEmoji Emoji, const CUIRect &EmojiRect) {
		if(pEmoji == nullptr || !pEmoji->CanRender(Emoji))
			return false;
		pEmoji->Render(Emoji, EmojiRect.x, EmojiRect.y, EmojiRect.w, EmojiRect.h, 1.0f);
		return true;
	});
}

inline void QmRenderChatInlineEmoji(CQmChatInlineEmoji &Hint, CUi &Ui, vec2 Caret, const CUIRect &InputRect, float FontSize)
{
	namespace Token = ui_token::chat::inline_emoji;
	const auto *pEntry = Hint.Shown();
	if(!pEntry)
		return;

	ITextRender &Text = *Ui.TextRender();
	const CUiScopedTextRenderState TextState(Text);
	const float Gap = FontSize * Token::GAP_EM;
	const float Padding = FontSize * Token::PADDING_EM;
	const float WordSize = FontSize * Token::WORD_SCALE;
	const float KeySize = FontSize * Token::KEY_SCALE;
	const float Height = FontSize * Token::HEIGHT_EM;
	const float KeyHeight = FontSize * Token::KEY_HEIGHT_EM;
	constexpr const char *pKey = "Tab";
	constexpr const char *pCycle = "Shift+Tab";
	const auto *pNextEmoji = Hint.NextEmoji();
	const char *pValue = Hint.PlayerSelected() ? Hint.Player().data() : pEntry->m_pEmoji;
	const char *pNext = pNextEmoji ? pNextEmoji->m_pEmoji : nullptr;
	if(Hint.NextIsPlayer())
		pNext = Hint.Player().data();
	const float ValueSize = Hint.PlayerSelected() ? WordSize : FontSize;
	const float NextSize = Hint.NextIsPlayer() ? WordSize : FontSize;
	char aLabel[32] = {};
	if(!Hint.PlayerSelected())
		str_format(aLabel, sizeof(aLabel), "%.*s →", static_cast<int>(pEntry->m_Word.size()), pEntry->m_Word.data());

	const float KeyWidth = Text.TextWidth(KeySize, pKey) + 2.0f * Gap;
	const float ValueWidth = Text.TextWidth(ValueSize, pValue);
	const float CycleWidth = pNext ? Text.TextWidth(KeySize, pCycle) + 2.0f * Gap : 0.0f;
	const float NextWidth = pNext ? Text.TextWidth(NextSize, pNext) : 0.0f;
	const float CompactWidth = Padding * 2.0f + KeyWidth + Gap + ValueWidth + (pNext ? CycleWidth + NextWidth + Gap * 3.0f : 0.0f);
	const CScreenRect Screen = Ui.Graphics()->GetScreen();
	float LabelWidth = aLabel[0] ? Text.TextWidth(WordSize, aLabel) + Gap : 0.0f;
	if(CompactWidth + LabelWidth + 2.0f * Gap > Screen.Width())
		LabelWidth = 0.0f;
	const float Width = CompactWidth + LabelWidth;

	// 多行草稿也避开整个正文区。HUD 移到屏幕上沿时改在正文下方显示。
	float Y = InputRect.y - Gap - Height;
	if(Y < Screen.m_TopLeft.y + Gap)
		Y = InputRect.y + InputRect.h + Gap;
	if(Width + 2.0f * Gap > Screen.Width() || Y + Height > Screen.m_BottomRight.y - Gap || !Screen.Inside(Caret))
	{
		Hint.Hide();
		return;
	}
	const float X = std::clamp(Caret.x - Width * 0.5f, Screen.m_TopLeft.x + Gap, Screen.m_BottomRight.x - Gap - Width);
	const CUIRect Panel{X, Y, Width, Height};
	const CUIRect Key{X + Padding, Y + (Height - KeyHeight) * 0.5f, KeyWidth, KeyHeight};
	const CUIRect Label{Key.x + Key.w + Gap, Y, LabelWidth, Height};
	const CUIRect Value{Label.x + LabelWidth, Y, ValueWidth, Height};
	const CUIRect Cycle{Value.x + Value.w + Gap * 2.0f, Key.y, CycleWidth, KeyHeight};
	const CUIRect Next{Cycle.x + Cycle.w + Gap, Y, NextWidth, Height};
	const auto Theme = QmChatCompletionAppearance().m_Theme;
	const float Alpha = Hint.Alpha();
	const float Pixel = Screen.Height() / std::max(1, Ui.Graphics()->ScreenHeight());
	const CUiScopedGaussianBlurSuppression BlurSuppression(&Ui);
	DrawRoundedSurface(&Ui, Panel, Theme.m_PanelBg.WithMultipliedAlpha(Alpha), Theme.m_PanelBorder.WithMultipliedAlpha(Alpha), Height * 0.5f, Pixel);
	// 补全提示里的 Tab / Shift+Tab 也使用公共键帽组件，只覆盖主题色与圆角。
	IUiContext KeyCtx;
	KeyCtx.m_pUi = &Ui;
	KeyCtx.m_pTextRender = &Text;
	ui_widget::SKeyCapStyle KeyStyle;
	KeyStyle.m_UseConfiguredSurface = false;
	KeyStyle.m_UseConfiguredText = false;
	KeyStyle.m_Fill = Theme.m_SelectedBg.WithMultipliedAlpha(Alpha);
	KeyStyle.m_Border = Theme.m_TextMuted.WithMultipliedAlpha(Alpha);
	KeyStyle.m_Text = Theme.m_Text.WithMultipliedAlpha(Alpha);
	KeyStyle.m_Radius = Gap;
	ui_widget::SKeyCapStyle CycleStyle = KeyStyle;
	CycleStyle.m_Fill = Theme.m_PanelBg.WithMultipliedAlpha(Alpha);
	CycleStyle.m_Border = Theme.m_PanelBorder.WithMultipliedAlpha(Alpha);

	SLabelProperties Props;
	Props.m_EnableWidthCheck = false;
	Props.m_MinimumFontSize = 0.0f;
	Props.m_DisallowNewline = true;
	Text.TextOutlineColor(ui_token::color::COLOR_TRANSPARENT);
	try
	{
		ui_widget::DrawKeyCap(KeyCtx, Key, pKey, KeySize, EQmIcon::COUNT, nullptr, &KeyStyle);
		if(LabelWidth > 0.0f)
		{
			Text.TextColor(Theme.m_Text.WithMultipliedAlpha(Alpha));
			Ui.DoLabel(&Label, aLabel, WordSize, TEXTALIGN_ML, Props);
		}
		Text.TextColor(Theme.m_TextSelected.WithMultipliedAlpha(Alpha));
		Ui.DoLabel(&Value, pValue, ValueSize, TEXTALIGN_MC, Props);
		if(pNext)
		{
			ui_widget::DrawKeyCap(KeyCtx, Cycle, pCycle, KeySize, EQmIcon::COUNT, nullptr, &CycleStyle);
			Text.TextColor(Theme.m_Text.WithMultipliedAlpha(Alpha));
			Ui.DoLabel(&Next, pNext, NextSize, TEXTALIGN_MC, Props);
		}
	}
	catch(const std::bad_alloc &)
	{
		// 本帧没能显示完整建议，Tab 不应替换看不见的内容。
		Hint.Hide();
	}
}

#endif
