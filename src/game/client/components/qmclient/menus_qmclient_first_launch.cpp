#include "first_launch_ui.h"

#include <base/str.h>

#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/QmUi/SecondaryPanel.h>
#include <game/client/QmUi/SettingsParagraph.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiSurfaceText.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/components/menus.h>
#include <game/client/gameclient.h>
#include <game/client/ui_scrollregion.h>
#include <game/localization.h>

#include <algorithm>

namespace
{
	// 按钮在 ui_widget::PrimaryButton / SecondaryButton 里按 Rect 宽省略，宽度按文案实测给，
	// 翻译长了按钮一起变宽，不把标签截成半个词。
	float ResolveButtonWidth(ITextRender *pTextRender, const qm_first_launch::SMetrics &Metrics, const char *pLabel, float MaxWidth)
	{
		const float FontSize = ui_token::control::BodySizeFromScale(Metrics.m_Scale);
		const float Natural = ui_token::control::ResolveTextMaxWidth(pTextRender->TextWidth(FontSize, pLabel)) +
				      2.0f * ui_token::control::PadX(FontSize) +
				      ui_token::spacing::SM * Metrics.m_Scale;
		const float Width = std::max(Metrics.m_ButtonMinWidth, Natural);
		return std::min(std::max(0.0f, MaxWidth), Width);
	}
}

void CMenus::RenderQmFirstLaunchPopup(CUIRect Screen)
{
	// 欢迎页是阻断式引导：整屏登记为弹层命中区，避免点遮罩被当作「点外面」关掉。
	AddMenuHitRegion(Screen);

	const SUiTheme PanelTheme = ResolveConfiguredSecondaryPanelTheme();
	const qm_first_launch::SMetrics Metrics = qm_first_launch::ResolveMetrics(Screen);
	ITextRender *pTextRender = TextRender();
	IUiContext Ctx = SettingsUiContext("qm_first_launch_popup", Metrics.m_Scale);
	Ctx.m_pTheme = &PanelTheme;

	const char *pTitle = Localize("Welcome to DDRaceNetwork");
	const char *pIntro = Localize("DDraceNetwork is a cooperative online game where the goal is for you and your group of tees to reach the finish line of the map. As a newcomer you should start on Novice servers, which host the easiest maps. Consider the ping to choose a server close to you.");
	const char *pTip = Localize("Use k key to kill (restart), q to pause and watch other players. See settings for other key binds.");
	const char *pRecommend = Localize("It's recommended that you check the settings to adjust them to your liking before joining a server.");
	const char *pNameLabel = Localize("Nickname");
	const char *pToggleLabel = Localize("Show DDNet map finishes in server browser");
	char aToggleHint[256];
	str_format(aToggleHint, sizeof(aToggleHint), "(%s)", Localize("transmits your player name to info.ddnet.org"));
	const char *pSkipLabel = Localize("Skip Tutorial");
	const char *pJoinLabel = Localize("Join Tutorial Server");

	const float InWidth = qm_first_launch::ContentWidth(Screen, Metrics);
	const float ToggleTextW = qm_first_launch::ToggleTextWidth(Screen, Metrics);

	const float BodyLineSpacing = qm_first_launch::TextLineSpacing(Metrics.m_BodySize);
	const float SmallLineSpacing = qm_first_launch::TextLineSpacing(Metrics.m_SmallSize);
	const float LabelLineSpacing = qm_first_launch::TextLineSpacing(Metrics.m_LabelSize);
	qm_first_launch::SMeasurements Meas;
	Meas.m_IntroHeight = MeasureSettingsParagraph(pTextRender, pIntro, InWidth, Metrics.m_BodySize, BodyLineSpacing);
	Meas.m_TipHeight = MeasureSettingsParagraph(pTextRender, pTip, qm_first_launch::TipTextWidth(Screen, Metrics), Metrics.m_SmallSize, SmallLineSpacing);
	Meas.m_RecommendHeight = MeasureSettingsParagraph(pTextRender, pRecommend, InWidth, Metrics.m_SmallSize, SmallLineSpacing);
	Meas.m_NameLabelHeight = MeasureSettingsParagraph(pTextRender, pNameLabel, qm_first_launch::NameLabelMeasureWidth(Screen, Metrics), Metrics.m_LabelSize, LabelLineSpacing);
	Meas.m_ToggleLabelHeight = MeasureSettingsParagraph(pTextRender, pToggleLabel, ToggleTextW, Metrics.m_LabelSize, LabelLineSpacing);
	Meas.m_ToggleHintHeight = MeasureSettingsParagraph(pTextRender, aToggleHint, ToggleTextW, Metrics.m_SmallSize, SmallLineSpacing);
	Meas.m_PrimaryButtonWidth = ResolveButtonWidth(pTextRender, Metrics, pJoinLabel, InWidth);
	Meas.m_SecondaryButtonWidth = ResolveButtonWidth(pTextRender, Metrics, pSkipLabel, InWidth);

	const qm_first_launch::SLayout Layout = qm_first_launch::BuildLayout(Screen, Metrics, Meas);

	// 与二级面板同源：共用遮罩、模糊、主题表面与静态边框，不加投影。
	ui_widget::DrawSecondaryPanelChrome(Ctx, Screen, Layout.m_Card);

	CUiScopedSurfaceText SurfaceText(pTextRender, PanelTheme.m_Surface);
	const ColorRGBA PrimaryText = pTextRender->GetTextColor();
	const ColorRGBA SecondaryText = PrimaryText.WithMultipliedAlpha(ui_token::color::TEXT_SECONDARY.a);

	Ui()->DoLabel(&Layout.m_Title, pTitle, Metrics.m_TitleSize, TEXTALIGN_MC, {.m_MaxWidth = Layout.m_Title.w, .m_EllipsisAtEnd = true});

	// 正文在滚动区内；滚动偏移只作用于正文矩形，标题与页脚按钮固定。
	static CScrollRegion s_ScrollRegion;
	CScrollRegionParams ScrollParams = QmScrollRegionParamsForSize(EQmScrollSize::MEDIUM, Metrics.m_Scale);
	ScrollParams.m_ScrollbarOverlay = true;
	CUIRect BodyView = Layout.m_BodyViewport;
	s_ScrollRegion.Begin(&BodyView, &ScrollParams);
	const float OffsetY = BodyView.y - Layout.m_BodyViewport.y;
	const auto Shifted = [OffsetY](const CUIRect &Rect) {
		return CUIRect{Rect.x, Rect.y + OffsetY, Rect.w, Rect.h};
	};

	const CUIRect Intro = Shifted(Layout.m_Intro);
	const CUIRect TipAccent = Shifted(Layout.m_TipAccent);
	const CUIRect TipText = Shifted(Layout.m_TipText);
	const CUIRect Recommend = Shifted(Layout.m_Recommend);
	const CUIRect FormPanel = Shifted(Layout.m_FormPanel);
	const CUIRect NameLabel = Shifted(Layout.m_NameLabel);
	const CUIRect NameField = Shifted(Layout.m_NameField);
	const CUIRect ToggleRow = Shifted(Layout.m_ToggleRow);
	const CUIRect ToggleLabel = Shifted(Layout.m_ToggleLabel);
	const CUIRect ToggleHint = Shifted(Layout.m_ToggleHint);
	const CUIRect ToggleControl = Shifted(Layout.m_ToggleControl);

	pTextRender->TextColor(PrimaryText);
	static SSettingsParagraphState s_IntroParagraph;
	DrawSettingsParagraph(Ui(), s_IntroParagraph, Intro, pIntro, Metrics.m_BodySize, BodyLineSpacing);

	DrawRoundedSurface(Ctx, TipAccent, PanelTheme.m_Accent, ui_token::color::COLOR_TRANSPARENT, ui_token::radius::PILL);
	pTextRender->TextColor(SecondaryText);
	static SSettingsParagraphState s_TipParagraph;
	static SSettingsParagraphState s_RecommendParagraph;
	DrawSettingsParagraph(Ui(), s_TipParagraph, TipText, pTip, Metrics.m_SmallSize, SmallLineSpacing);
	DrawSettingsParagraph(Ui(), s_RecommendParagraph, Recommend, pRecommend, Metrics.m_SmallSize, SmallLineSpacing);

	DrawRoundedSurface(Ctx, FormPanel, ResolveConfiguredControlSurface(), ResolveUiStaticBorder(PanelTheme.m_Border), ui_token::radius::MENU, ResolveUiStaticBorderWidth(1.0f));

	pTextRender->TextColor(PrimaryText);
	SLabelProperties NameLabelProps;
	NameLabelProps.m_MaxWidth = NameLabel.w;
	NameLabelProps.m_LineSpacing = LabelLineSpacing;
	NameLabelProps.m_EllipsisAtEnd = !Layout.m_NameStacked;
	Ui()->DoLabel(&NameLabel, pNameLabel, Metrics.m_LabelSize, Layout.m_NameStacked ? TEXTALIGN_TL : TEXTALIGN_ML, NameLabelProps);

	static CLineInput s_PlayerNameInput(g_Config.m_PlayerName, sizeof(g_Config.m_PlayerName));
	ui_widget::SInputFieldOptions NameOptions;
	NameOptions.m_pPlaceholder = Client()->PlayerName();
	NameOptions.m_FontSize = Metrics.m_BodySize;
	NameOptions.m_Clearable = true;
	ui_widget::InputField(Ctx, &s_PlayerNameInput, NameField, NameOptions);

	static SSettingsParagraphState s_ToggleLabelParagraph;
	static SSettingsParagraphState s_ToggleHintParagraph;
	DrawSettingsParagraph(Ui(), s_ToggleLabelParagraph, ToggleLabel, pToggleLabel, Metrics.m_LabelSize, LabelLineSpacing);
	pTextRender->TextColor(SecondaryText);
	DrawSettingsParagraph(Ui(), s_ToggleHintParagraph, ToggleHint, aToggleHint, Metrics.m_SmallSize, SmallLineSpacing);

	static char s_ToggleId;
	bool ToggleValue = g_Config.m_BrIndicateFinished != 0;
	if(ui_widget::ToggleInput(Ctx, &s_ToggleId, &ToggleValue, ToggleControl, ToggleRow).m_Changed)
		g_Config.m_BrIndicateFinished = ToggleValue ? 1 : 0;
	ui_widget::DrawToggle(Ctx, &s_ToggleId, ToggleValue, ToggleControl, true, true, &ToggleRow);

	s_ScrollRegion.AddRect({Layout.m_BodyViewport.x, Layout.m_BodyViewport.y + OffsetY, Layout.m_ContentWidth, Layout.m_BodyContentHeight});
	s_ScrollRegion.End();

	pTextRender->TextColor(PrimaryText);
	static CButtonContainer s_SkipTutorialButton;
	const bool SkipClicked = ui_widget::SecondaryButton(Ctx, &s_SkipTutorialButton, pSkipLabel, Layout.m_SecondaryButton);
	static CButtonContainer s_JoinTutorialButton;
	const bool JoinClicked = ui_widget::PrimaryButton(Ctx, &s_JoinTutorialButton, pJoinLabel, Layout.m_PrimaryButton);

	const bool EscapePressed = Ui()->ConsumeHotkey(CUi::HOTKEY_ESCAPE);
	const bool EnterPressed = Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER);
	CUi::SConfirmPopupContext::EConfirmationResult Confirmation = CUi::SConfirmPopupContext::UNSET;
	if(SkipClicked || EscapePressed)
		Confirmation = CUi::SConfirmPopupContext::CANCELED;
	else if(JoinClicked || EnterPressed)
		Confirmation = CUi::SConfirmPopupContext::CONFIRMED;
	if(Confirmation != CUi::SConfirmPopupContext::UNSET)
	{
		Client()->RequestDDNetInfo();
		m_Popup = g_Config.m_BrIndicateFinished ? POPUP_POINTS : POPUP_NONE;
		if(Confirmation == CUi::SConfirmPopupContext::CONFIRMED)
			JoinTutorial();
		else
			m_JoinTutorial.m_Queued = false;
	}
}
