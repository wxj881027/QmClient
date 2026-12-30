#include <base/math.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/SecondaryPanel.h>
#include <game/client/QmUi/SettingsParagraph.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiContext.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiSurfaceText.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/onboarding_ui.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <algorithm>

namespace
{
	SPopupMenuId s_QmOnboardingPopupId;

	void GetQmOnboardingStepText(int Step, const char **ppTitle, const char **ppBody)
	{
		switch(Step)
		{
		case 0:
			*ppTitle = Localize("Welcome to QmClient");
			*ppBody = Localize("This client is built on DDNet. Take half a minute to learn how to find a server, try the tutorial and start playing.");
			break;
		case 1:
			*ppTitle = Localize("Start playing");
			*ppBody = Localize("Click Play to open the server browser and choose a map and server.");
			break;
		case 2:
			*ppTitle = Localize("Try the tutorial");
			*ppBody = Localize("New to DDNet? Click Tutorial to join the official tutorial map and learn movement, hooking and the basics.");
			break;
		case 3:
			*ppTitle = Localize("Search servers");
			*ppBody = Localize("Type a map name, server name or player name in the search box. Try Beginner or Kobra 2 to find a server quickly.");
			break;
		case 4:
			*ppTitle = Localize("Filter maps");
			*ppBody = Localize("Use the filters on the right to narrow the list by difficulty, type, country or community. Novice is a good start for new players.");
			break;
		case 5:
			*ppTitle = Localize("Choose and join");
			*ppBody = Localize("Check players, map and ping, then double-click a server row or press the connect button at the bottom right to join.");
			break;
		default:
			*ppTitle = Localize("You are all set");
			*ppBody = Localize("That is the basics. You can replay this guide later from Settings, General, Replay onboarding guide.");
			break;
		}
	}

	void EnsureQmOnboardingStepPage(CMenus *pMenus, int Step)
	{
		if(Step < 0 || Step >= qm_onboarding::STEP_COUNT)
			return;
		const qm_onboarding::SStepDef &Def = qm_onboarding::STEPS[Step];
		if(Def.m_Page == qm_onboarding::PAGE_START)
		{
			pMenus->SetShowStart(true);
			return;
		}

		pMenus->SetShowStart(false);
		if(g_Config.m_UiPage != CMenus::PAGE_INTERNET)
			pMenus->SetMenuPage(CMenus::PAGE_INTERNET);
		if(Def.m_Target == qm_onboarding::TARGET_BROWSER_SEARCH)
			pMenus->RefreshBrowserTab(true);
		// 0 = 筛选页签；进入筛选步骤时确保右栏停在筛选器而不是信息/好友。
		if(Def.m_EnsureFilterTab)
			g_Config.m_UiToolboxPage = 0;
	}

	CUi::EPopupMenuFunctionResult QmOnboardingPopup(void *pContext, CUIRect View, bool Active)
	{
		CMenus *pMenus = static_cast<CMenus *>(pContext);
		pMenus->RenderQmOnboardingOverlay(View, Active);
		return pMenus->m_QmOnboardingActive ? CUi::POPUP_KEEP_OPEN : CUi::POPUP_CLOSE_CURRENT;
	}
}

void CMenus::StartQmOnboarding()
{
	MarkMenuInteraction();
	m_QmOnboardingActive = true;
	m_QmOnboardingStep = 0;
	EnsureQmOnboardingStepPage(this, m_QmOnboardingStep);
}

void CMenus::UpdateQmOnboarding(int ClientState)
{
	if(Ui()->RenderOnly())
		return;
	if(m_QmOnboardingActive)
	{
		if(ClientState != IClient::STATE_OFFLINE || m_Popup != POPUP_NONE)
		{
			m_QmOnboardingActive = false;
			Ui()->ClosePopupMenu(&s_QmOnboardingPopupId);
		}
		return;
	}
	if(ClientState != IClient::STATE_OFFLINE || m_Popup != POPUP_NONE)
		return;
	if(g_Config.m_QmOnboardingDone != 0)
		return;
	if(GameClient()->m_GameConsole.IsActive() || GameClient()->m_KeyBinder.IsActive())
		return;
	if(m_JoinTutorial.m_Queued)
		return;
	StartQmOnboarding();
}

void CMenus::SubmitQmOnboardingOverlay()
{
	if(!m_QmOnboardingActive || Ui()->RenderOnly())
		return;
	const CUIRect Screen = *Ui()->Screen();
	SPopupMenuProperties Props;
	Props.m_CenterInViewport = true;
	Props.m_BlockUnderlyingPointerInput = true;
	Props.m_BlockUnderlyingScroll = true;
	Props.m_AutoReposition = false;
	Props.m_Animate = false;
	Props.m_ContentInset = 0.0f;
	Props.m_TransparentShell = true;
	Props.m_OnClosed = [this]() {
		m_QmOnboardingActive = false;
	};
	Ui()->DoPopupMenu(&s_QmOnboardingPopupId, Screen.x, Screen.y, Screen.w, Screen.h, this, QmOnboardingPopup, Props);
}

void CMenus::RenderQmOnboardingOverlay(CUIRect View, bool Active)
{
	if(!Active || Ui()->RenderOnly())
		return;

	CUi *pUi = Ui();
	ITextRender *pTextRender = TextRender();
	const CUIRect Screen = *pUi->Screen();
	const int Step = std::clamp(m_QmOnboardingStep, 0, qm_onboarding::STEP_COUNT - 1);
	const qm_onboarding::SStepDef &StepDef = qm_onboarding::STEPS[Step];
	const qm_onboarding::SMetrics Metrics = qm_onboarding::ResolveMetrics(Screen);
	const float UiScale = Metrics.m_Scale;

	const char *pTitle = nullptr;
	const char *pBody = nullptr;
	GetQmOnboardingStepText(Step, &pTitle, &pBody);

	char aStepLabel[64];
	str_format(aStepLabel, sizeof(aStepLabel), Localize("Step %d of %d"), Step + 1, qm_onboarding::STEP_COUNT);
	const char *pSecondaryLabel = Step == 0 ? Localize("Skip guide") : Localize("Back");
	const char *pPrimaryLabel = Step == qm_onboarding::STEP_COUNT - 1 ? Localize("Done") : Localize("Next");

	const float ContentWidth = qm_onboarding::ContentWidth(Screen, Metrics);
	const float TitleLineSpacing = qm_onboarding::TextLineSpacing(Metrics.m_TitleSize);
	const float BodyLineSpacing = qm_onboarding::TextLineSpacing(Metrics.m_BodySize);
	const float TitleHeight = MeasureSettingsParagraph(pTextRender, pTitle, ContentWidth, Metrics.m_TitleSize, TitleLineSpacing);
	const float BodyHeight = MeasureSettingsParagraph(pTextRender, pBody, ContentWidth, Metrics.m_BodySize, BodyLineSpacing);
	const CUIRect *pTarget = m_QmOnboardingAnchors.Get(StepDef.m_Target);
	const qm_onboarding::SLayout Layout = qm_onboarding::BuildLayout(Screen, pTarget, Metrics, TitleHeight, BodyHeight);

	float Progress = 1.0f;
	if(g_Config.m_QmUiMotionLevel > 0)
	{
		if(CUiV2AnimationRuntime *pAnim = pUi->QmAnimationRuntime())
		{
			const uint64_t NodeKey = BuildUiAnimNodeKey(MakeUiScopeHash("qm_onboarding_popup"), (uint64_t)(Step + 1));
			Progress = std::clamp(ResolveUiAnimValue(*pAnim, NodeKey, EUiAnimProperty::ALPHA, 1.0f, ui_token::motion::MODAL_IN.m_DurationSec, ui_token::motion::MODAL_IN.m_Easing), 0.0f, 1.0f);
		}
	}

	const ColorRGBA DimColor = ui_token::color::SURFACE_OVERLAY.WithAlpha(ui_token::color::SURFACE_OVERLAY.a * Progress);
	if(Layout.m_HasTarget)
	{
		for(const CUIRect &Dim : Layout.m_aDim)
		{
			if(Dim.w > 0.0f && Dim.h > 0.0f)
				Dim.Draw(DimColor, IGraphics::CORNER_NONE, 0.0f);
		}
	}
	else
	{
		Screen.Draw(DimColor, IGraphics::CORNER_NONE, 0.0f);
	}

	const SUiTheme PanelTheme = ResolveConfiguredSecondaryPanelTheme();
	const ColorRGBA Accent = ui_token::color::ACCENT_PRIMARY;
	if(Layout.m_HasTarget)
	{
		DrawRoundedSurface(pUi, Layout.m_Highlight, ColorRGBA(), Accent.WithAlpha(Accent.a * Progress), ui_token::radius::CARD, Layout.m_Metrics.m_HighlightBorderWidth);
	}

	const bool CardBlur = g_Config.m_QmGaussianBlur != 0 && pUi->GaussianBlurScopeActive();
	if(CardBlur)
		pUi->RenderGaussianBlur(Layout.m_Card, Progress, IGraphics::CORNER_ALL, ui_token::radius::CARD);
	ColorRGBA CardFill = PanelTheme.m_Surface;
	if(!CardBlur)
	{
		// 关闭背景模糊时，默认黑色低透明弹层底会直接变成纯黑；
		// 用抬升底板合成主题表面再叠一层高光，保留主题色调与层级。
		const ColorRGBA Elevated = ui_token::color::SURFACE_ELEVATED.WithAlpha(1.0f);
		CardFill = CompositeUiSurface(ui_token::color::SURFACE_HIGHLIGHT, CompositeUiSurface(PanelTheme.m_Surface, Elevated));
	}

	IUiContext Ctx = SettingsUiContext("qm_onboarding_popup", UiScale);
	Ctx.m_pTheme = &PanelTheme;
	Ctx.m_pTooltips = &GameClient()->m_Tooltips;
	CUiScopedSurfaceText SurfaceText(pTextRender, CardFill);
	CUiScopedControlAlphaScale ContentAlpha(pUi, Progress);
	const ColorRGBA BasePrimaryText = pTextRender->GetTextColor();
	const ColorRGBA PrimaryText = BasePrimaryText.WithAlpha(BasePrimaryText.a * Progress);
	const ColorRGBA SecondaryText = BasePrimaryText.WithMultipliedAlpha(ui_token::color::TEXT_SECONDARY.a).WithAlpha(BasePrimaryText.a * ui_token::color::TEXT_SECONDARY.a * Progress);
	const ColorRGBA CardSurface = CardFill.WithAlpha(CardFill.a * Progress);
	const ColorRGBA CardBorder = ResolveUiStaticBorder(PanelTheme.m_Border).WithAlpha(PanelTheme.m_Border.a * Progress);
	DrawRoundedSurface(pUi, Layout.m_Card, CardSurface, CardBorder, ui_token::radius::CARD, ResolveUiStaticBorderWidth(1.0f));

	pTextRender->TextColor(SecondaryText);
	SLabelProperties StepProps;
	StepProps.m_MaxWidth = Layout.m_StepLabel.w;
	StepProps.m_EllipsisAtEnd = true;
	pUi->DoLabel(&Layout.m_StepLabel, aStepLabel, Metrics.m_SmallSize, TEXTALIGN_ML, StepProps);

	static SSettingsParagraphState s_aTitleParagraphs[qm_onboarding::STEP_COUNT];
	static SSettingsParagraphState s_aBodyParagraphs[qm_onboarding::STEP_COUNT];
	pTextRender->TextColor(PrimaryText);
	DrawSettingsParagraph(pUi, s_aTitleParagraphs[Step], Layout.m_Title, pTitle, Metrics.m_TitleSize, TitleLineSpacing);
	pTextRender->TextColor(SecondaryText);
	DrawSettingsParagraph(pUi, s_aBodyParagraphs[Step], Layout.m_Body, pBody, Metrics.m_BodySize, BodyLineSpacing);
	pTextRender->TextColor(PrimaryText);

	static CButtonContainer s_CloseButton;
	static CButtonContainer s_SecondaryButton;
	static CButtonContainer s_PrimaryButton;
	bool CloseClicked = false;
	if(ui_widget::IconButton(Ctx, &s_CloseButton, EQmIcon::CLOSE, FontIcons::FONT_ICON_XMARK, Layout.m_CloseButton))
		CloseClicked = true;
	if(Ctx.m_pTooltips != nullptr)
		Ctx.m_pTooltips->DoToolTipForRect(&s_CloseButton, &Layout.m_CloseButton, Localize("Skip guide"));

	const bool SecondaryClicked = ui_widget::SecondaryButton(Ctx, &s_SecondaryButton, pSecondaryLabel, Layout.m_Secondary);
	const bool PrimaryClicked = ui_widget::PrimaryButton(Ctx, &s_PrimaryButton, pPrimaryLabel, Layout.m_Primary);
	const bool EscapePressed = pUi->ConsumeHotkey(CUi::HOTKEY_ESCAPE);
	const bool BackPressed = pUi->ConsumeHotkey(CUi::HOTKEY_LEFT);
	const bool EnterPressed = pUi->ConsumeHotkey(CUi::HOTKEY_ENTER);
	const bool NextPressed = pUi->ConsumeHotkey(CUi::HOTKEY_RIGHT);

	qm_onboarding::EStepAction Action = qm_onboarding::ACTION_NONE;
	if(PrimaryClicked || EnterPressed || NextPressed)
		Action = qm_onboarding::ACTION_NEXT;
	else if(SecondaryClicked || BackPressed)
		Action = qm_onboarding::ACTION_BACK;
	if(CloseClicked || EscapePressed)
		Action = qm_onboarding::ACTION_CLOSE;
	if(Action != qm_onboarding::ACTION_NONE)
	{
		const qm_onboarding::SStepTransition Transition = qm_onboarding::ApplyStepAction(Step, Action);
		if(Transition.m_Close)
		{
			m_QmOnboardingActive = false;
			g_Config.m_QmOnboardingDone = 1;
			pUi->ClosePopupMenu(&s_QmOnboardingPopupId);
		}
		else if(Transition.m_Step != m_QmOnboardingStep)
		{
			m_QmOnboardingStep = Transition.m_Step;
			EnsureQmOnboardingStepPage(this, m_QmOnboardingStep);
		}
	}
}
