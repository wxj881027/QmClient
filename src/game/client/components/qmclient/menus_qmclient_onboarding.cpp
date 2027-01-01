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
#include <game/client/components/qmclient/onboarding_search_bridge.h>
#include <game/client/components/qmclient/onboarding_ui.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <algorithm>

namespace
{
	SPopupMenuId s_QmOnboardingPopupId;

	void GetQmOnboardingStepText(int Tour, int Step, const char **ppTitle, const char **ppBody)
	{
		if(Tour == qm_onboarding::TOUR_SETTINGS)
		{
			switch(Step)
			{
			case 0:
				*ppTitle = Localize("Settings at a glance");
				*ppBody = Localize("Settings are grouped by category. Take a quick tour of the layout.");
				break;
			case 1:
				*ppTitle = Localize("Categories and search");
				*ppBody = Localize("Use the sidebar to switch categories, or click the search entry to find a setting by name.");
				break;
			case 2:
				*ppTitle = Localize("Search settings");
				*ppBody = Localize("Press Tab or click Next to accept the suggested keyword and show matching results.");
				break;
			case 3:
				*ppTitle = Localize("Locate the setting");
				*ppBody = Localize("Matching settings are listed below. Click the highlighted Locate button to jump to its category with that setting highlighted.");
				break;
			default:
				*ppTitle = Localize("Setting located");
				*ppBody = Localize("The matching setting is highlighted in its category now. You can adjust it here; replay this tour from Settings, General, Replay settings guide.");
				break;
			}
			return;
		}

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

	void EnsureQmOnboardingStepPage(CMenus *pMenus, int Tour, int Step)
	{
		const qm_onboarding::SStepDef *pSteps = qm_onboarding::TourSteps(Tour);
		if(pSteps == nullptr || Step < 0 || Step >= qm_onboarding::StepCount(Tour))
			return;
		const qm_onboarding::SStepDef &Def = pSteps[Step];
		if(Def.m_Page == qm_onboarding::PAGE_START)
		{
			pMenus->SetShowStart(true);
			return;
		}

		pMenus->SetShowStart(false);
		if(Def.m_Page == qm_onboarding::PAGE_SETTINGS)
		{
			pMenus->SetShowStart(false);
			pMenus->SetMenuPage(CMenus::PAGE_SETTINGS);
			if(Def.m_Target == qm_onboarding::TARGET_SETTINGS_SEARCH_INPUT || Def.m_Target == qm_onboarding::TARGET_SETTINGS_SEARCH_RESULTS || Def.m_Target == qm_onboarding::TARGET_SETTINGS_SEARCH_LOCATE)
			{
				g_Config.m_UiSettingsPage = CMenus::SETTINGS_SEARCH;
				if(Def.m_Target == qm_onboarding::TARGET_SETTINGS_SEARCH_INPUT)
					pMenus->m_GlobalCardSearchInput.Set("");
			}
			else if(Step == 0 || Def.m_Target == qm_onboarding::TARGET_SETTINGS_SIDEBAR)
				g_Config.m_UiSettingsPage = CMenus::SETTINGS_GENERAL;
			return;
		}
		pMenus->SetShowStart(false);
		// 菜单页不一定与 ui_page 同步（例如从设置页重看引导），必须显式切换。
		pMenus->SetMenuPage(CMenus::PAGE_INTERNET);
		if(Def.m_Target == qm_onboarding::TARGET_BROWSER_SEARCH)
			pMenus->RefreshBrowserTab(true);
		// 0 = 筛选页签；进入筛选步骤时确保右栏停在筛选器而不是信息/好友。
		if(Def.m_EnsureFilterTab)
			g_Config.m_UiToolboxPage = 0;
	}

	void OffsetQmOnboardingCard(qm_onboarding::SLayout &Layout, float OffsetX, float OffsetY)
	{
		for(CUIRect *pRect : {&Layout.m_Card, &Layout.m_StepLabel, &Layout.m_CloseButton, &Layout.m_Title, &Layout.m_Body, &Layout.m_Footer, &Layout.m_Secondary, &Layout.m_Primary})
		{
			pRect->x += OffsetX;
			pRect->y += OffsetY;
		}
	}

	CUi::EPopupMenuFunctionResult QmOnboardingPopup(void *pContext, CUIRect View, bool Active)
	{
		CMenus *pMenus = static_cast<CMenus *>(pContext);
		pMenus->RenderQmOnboardingOverlay(View, Active);
		return pMenus->m_QmOnboardingActive ? CUi::POPUP_KEEP_OPEN : CUi::POPUP_CLOSE_CURRENT;
	}
}

void CMenus::StartQmOnboarding(int Tour)
{
	if(Tour < 0 || Tour >= qm_onboarding::TOUR_COUNT)
		return;
	MarkMenuInteraction();
	m_QmOnboardingActive = true;
	m_QmOnboardingTour = Tour;
	m_QmOnboardingStep = 0;
	m_QmOnboardingAnim.Reset();
	qm_onboarding::SearchBridge() = {};
	EnsureQmOnboardingStepPage(this, m_QmOnboardingTour, m_QmOnboardingStep);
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
	if(GameClient()->m_GameConsole.IsActive() || GameClient()->m_KeyBinder.IsActive())
		return;
	if(m_JoinTutorial.m_Queued)
		return;
	if(g_Config.m_QmOnboardingDone == 0)
	{
		StartQmOnboarding(qm_onboarding::TOUR_MAIN);
		return;
	}
	if(g_Config.m_QmSettingsOnboardingDone == 0 && !m_ShowStart && g_Config.m_UiPage == PAGE_SETTINGS)
		StartQmOnboarding(qm_onboarding::TOUR_SETTINGS);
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

static void DrawRoundedDimCutout(CUi *pUi, const CUIRect &Highlight, float Radius, const ColorRGBA &DimColor)
{
	if(pUi == nullptr || pUi->DrawingSuppressed())
		return;
	constexpr int MaxTriangles = 4 * qm_onboarding::ROUNDED_CUTOUT_CORNER_SEGMENTS;
	qm_onboarding::SCutoutTriangle aTriangles[MaxTriangles]{};
	const int TriangleCount = qm_onboarding::BuildRoundedCutoutCornerTriangles(Highlight, Radius, aTriangles, MaxTriangles);
	if(TriangleCount <= 0)
		return;
	IGraphics::CFreeformItem aQuads[MaxTriangles];
	for(int i = 0; i < TriangleCount; ++i)
	{
		const auto &Triangle = aTriangles[i];
		aQuads[i] = IGraphics::CFreeformItem(Triangle.m_Corner, Triangle.m_Corner, Triangle.m_PointA, Triangle.m_PointB);
	}
	IGraphics *pGraphics = pUi->Graphics();
	pGraphics->TextureClear();
	pGraphics->QuadsBegin();
	pGraphics->SetColor(DimColor);
	pGraphics->QuadsDrawFreeform(aQuads, TriangleCount);
	pGraphics->SetColor(ui_token::color::NEUTRAL_WHITE);
	pGraphics->QuadsEnd();
}

void CMenus::RenderQmOnboardingOverlay(CUIRect View, bool Active)
{
	if(!Active || Ui()->RenderOnly())
		return;

	CUi *pUi = Ui();
	ITextRender *pTextRender = TextRender();
	const CUIRect Screen = *pUi->Screen();
	const int Tour = std::clamp(m_QmOnboardingTour, 0, qm_onboarding::TOUR_COUNT - 1);
	const int StepCount = qm_onboarding::StepCount(Tour);
	const qm_onboarding::SStepDef *pSteps = qm_onboarding::TourSteps(Tour);
	const int Step = std::clamp(m_QmOnboardingStep, 0, std::max(0, StepCount - 1));
	const qm_onboarding::SStepDef &StepDef = pSteps[Step];
	const qm_onboarding::SMetrics Metrics = qm_onboarding::ResolveMetrics(Screen);
	const float UiScale = Metrics.m_Scale;

	const char *pTitle = nullptr;
	const char *pBody = nullptr;
	GetQmOnboardingStepText(Tour, Step, &pTitle, &pBody);

	char aStepLabel[64];
	str_format(aStepLabel, sizeof(aStepLabel), Localize("Step %d of %d"), Step + 1, StepCount);
	const CUIRect *pTarget = m_QmOnboardingAnchors.Get(StepDef.m_Target);
	const bool CanLocate = Tour == qm_onboarding::TOUR_SETTINGS && Step == 3 && m_QmOnboardingAnchors.Get(qm_onboarding::TARGET_SETTINGS_SEARCH_LOCATE) != nullptr;
	if(Tour == qm_onboarding::TOUR_SETTINGS && Step == 3 && pTarget == nullptr)
		pTarget = m_QmOnboardingAnchors.Get(qm_onboarding::TARGET_SETTINGS_SEARCH_RESULTS);

	const char *pSecondaryLabel = Step == 0 ? Localize("Skip guide") : Localize("Back");
	const char *pPrimaryLabel = Step == StepCount - 1 ? Localize("Done") : Localize("Next");
	if(CanLocate)
		pPrimaryLabel = Localize("Locate");

	const float ContentWidth = qm_onboarding::ContentWidth(Screen, Metrics);
	const float TitleLineSpacing = qm_onboarding::TextLineSpacing(Metrics.m_TitleSize);
	const float BodyLineSpacing = qm_onboarding::TextLineSpacing(Metrics.m_BodySize);
	const float TitleHeight = MeasureSettingsParagraph(pTextRender, pTitle, ContentWidth, Metrics.m_TitleSize, TitleLineSpacing);
	const float BodyHeight = MeasureSettingsParagraph(pTextRender, pBody, ContentWidth, Metrics.m_BodySize, BodyLineSpacing);
	const qm_onboarding::SLayout Layout = qm_onboarding::BuildLayout(Screen, pTarget, Metrics, TitleHeight, BodyHeight);

	qm_onboarding::SAnimState &Anim = m_QmOnboardingAnim;
	if(Anim.m_Tour != Tour || Anim.m_Step != Step)
	{
		if(Anim.m_HasLastCard)
		{
			Anim.m_FromCard = Anim.m_LastCard;
			Anim.m_HasFromCard = true;
			Anim.m_FromHighlight = Anim.m_LastHighlight;
			Anim.m_FromHasTarget = Anim.m_LastHasTarget;
		}
		Anim.m_Tour = Tour;
		Anim.m_Step = Step;
		++Anim.m_Serial;
	}
	Anim.m_LastCard = Layout.m_Card;
	Anim.m_HasLastCard = true;
	Anim.m_LastHighlight = Layout.m_HasTarget ? Layout.m_Highlight : CUIRect{};
	Anim.m_LastHasTarget = Layout.m_HasTarget;

	CUiV2AnimationRuntime *pAnim = pUi->QmAnimationRuntime();
	const uint64_t TransitionKey = BuildUiAnimNodeKey(MakeUiScopeHash("qm_onboarding_step_transition"), static_cast<uint64_t>(Tour) * 1000 + Anim.m_Serial);
	float Progress = 1.0f;
	if(g_Config.m_QmUiMotionLevel > 0 && pAnim != nullptr)
	{
		if(!pAnim->HasValue(TransitionKey, EUiAnimProperty::ALPHA))
			SetUiPresentationStateValue(*pAnim, TransitionKey, EUiAnimProperty::ALPHA, 0.0f);
		Progress = std::clamp(ResolveUiAnimValue(*pAnim, TransitionKey, EUiAnimProperty::ALPHA, 1.0f, ui_token::motion::PAGE_SLIDE.m_DurationSec, ui_token::motion::PAGE_SLIDE.m_Easing), 0.0f, 1.0f);
	}

	const float SlideRemain = 1.0f - Progress;
	qm_onboarding::SLayout DrawLayout = Layout;
	if(Anim.m_HasFromCard)
	{
		const float DeltaX = (Anim.m_FromCard.x - Layout.m_Card.x) * SlideRemain;
		const float DeltaY = (Anim.m_FromCard.y - Layout.m_Card.y) * SlideRemain;
		OffsetQmOnboardingCard(DrawLayout, DeltaX, DeltaY);
	}

	CUIRect Highlight = Layout.m_Highlight;
	CUIRect aDim[4]{};
	const bool HasAnimatedHighlight = Layout.m_HasTarget;
	if(Layout.m_HasTarget && Anim.m_FromHasTarget && Anim.m_FromHighlight.w > 0.0f && Anim.m_FromHighlight.h > 0.0f)
	{
		Highlight = qm_onboarding::InterpolateRect(Anim.m_FromHighlight, Layout.m_Highlight, Progress);
		qm_onboarding::BuildDimRects(Screen, Highlight, aDim);
	}
	else if(Layout.m_HasTarget)
	{
		for(int DimIndex = 0; DimIndex < 4; ++DimIndex)
			aDim[DimIndex] = Layout.m_aDim[DimIndex];
	}

	const ColorRGBA DimColor = ui_token::color::SURFACE_OVERLAY;
	if(HasAnimatedHighlight)
	{
		for(const CUIRect &Dim : aDim)
		{
			if(Dim.w > 0.0f && Dim.h > 0.0f)
				Dim.Draw(DimColor, IGraphics::CORNER_NONE, 0.0f);
		}
		DrawRoundedDimCutout(pUi, Highlight, ui_token::radius::CARD, DimColor);
	}
	else
	{
		Screen.Draw(DimColor, IGraphics::CORNER_NONE, 0.0f);
	}

	const SUiTheme PanelTheme = ResolveConfiguredSecondaryPanelTheme();
	const ColorRGBA Accent = ui_token::color::ACCENT_PRIMARY;
	if(HasAnimatedHighlight)
	{
		DrawRoundedSurface(pUi, Highlight, ColorRGBA(), Accent, ui_token::radius::CARD, Layout.m_Metrics.m_HighlightBorderWidth);
	}

	const bool CardBlur = g_Config.m_QmGaussianBlur != 0 && pUi->GaussianBlurScopeActive();
	if(CardBlur)
		pUi->RenderGaussianBlur(DrawLayout.m_Card, Progress, IGraphics::CORNER_ALL, ui_token::radius::CARD);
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
	const ColorRGBA CardSurface = CardFill;
	const ColorRGBA CardBorder = ResolveUiStaticBorder(PanelTheme.m_Border);
	DrawRoundedSurface(pUi, DrawLayout.m_Card, CardSurface, CardBorder, ui_token::radius::CARD, ResolveUiStaticBorderWidth(1.0f));

	pTextRender->TextColor(SecondaryText);
	SLabelProperties StepProps;
	StepProps.m_MaxWidth = DrawLayout.m_StepLabel.w;
	StepProps.m_EllipsisAtEnd = true;
	pUi->DoLabel(&DrawLayout.m_StepLabel, aStepLabel, Metrics.m_SmallSize, TEXTALIGN_ML, StepProps);

	static SSettingsParagraphState s_aTitleParagraphs[qm_onboarding::TOUR_COUNT][qm_onboarding::MAX_STEP_COUNT];
	static SSettingsParagraphState s_aBodyParagraphs[qm_onboarding::TOUR_COUNT][qm_onboarding::MAX_STEP_COUNT];
	pTextRender->TextColor(PrimaryText);
	DrawSettingsParagraph(pUi, s_aTitleParagraphs[Tour][Step], DrawLayout.m_Title, pTitle, Metrics.m_TitleSize, TitleLineSpacing);
	pTextRender->TextColor(SecondaryText);
	DrawSettingsParagraph(pUi, s_aBodyParagraphs[Tour][Step], DrawLayout.m_Body, pBody, Metrics.m_BodySize, BodyLineSpacing);
	pTextRender->TextColor(PrimaryText);

	static CButtonContainer s_CloseButton;
	static CButtonContainer s_SecondaryButton;
	static CButtonContainer s_PrimaryButton;
	bool CloseClicked = false;
	if(ui_widget::IconButton(Ctx, &s_CloseButton, EQmIcon::CLOSE, FontIcons::FONT_ICON_XMARK, DrawLayout.m_CloseButton))
		CloseClicked = true;
	if(Ctx.m_pTooltips != nullptr)
		Ctx.m_pTooltips->DoToolTipForRect(&s_CloseButton, &DrawLayout.m_CloseButton, Localize("Skip guide"));

	const bool SecondaryClicked = ui_widget::SecondaryButton(Ctx, &s_SecondaryButton, pSecondaryLabel, DrawLayout.m_Secondary);
	const bool PrimaryClicked = ui_widget::PrimaryButton(Ctx, &s_PrimaryButton, pPrimaryLabel, DrawLayout.m_Primary);
	const bool EscapePressed = pUi->ConsumeHotkey(CUi::HOTKEY_ESCAPE);
	const bool BackPressed = pUi->ConsumeHotkey(CUi::HOTKEY_LEFT);
	const bool EnterPressed = pUi->ConsumeHotkey(CUi::HOTKEY_ENTER);
	const bool NextPressed = pUi->ConsumeHotkey(CUi::HOTKEY_RIGHT);
	const bool TabPressed = Tour == qm_onboarding::TOUR_SETTINGS && Step == 2 && pUi->ConsumeHotkey(CUi::HOTKEY_TAB);

	qm_onboarding::EStepAction Action = qm_onboarding::ACTION_NONE;
	if(PrimaryClicked || EnterPressed || NextPressed || TabPressed)
		Action = qm_onboarding::ACTION_NEXT;
	else if(SecondaryClicked || BackPressed)
		Action = qm_onboarding::ACTION_BACK;
	if(CanLocate && Action == qm_onboarding::ACTION_NONE && pUi->MouseButtonClicked(0))
	{
		const float MouseX = pUi->MouseX();
		const float MouseY = pUi->MouseY();
		if(MouseX >= Layout.m_Highlight.x && MouseX <= Layout.m_Highlight.x + Layout.m_Highlight.w &&
			MouseY >= Layout.m_Highlight.y && MouseY <= Layout.m_Highlight.y + Layout.m_Highlight.h)
			Action = qm_onboarding::ACTION_NEXT;
	}
	if(CloseClicked || EscapePressed)
		Action = qm_onboarding::ACTION_CLOSE;
	if(Action == qm_onboarding::ACTION_NEXT && Tour == qm_onboarding::TOUR_SETTINGS && Step == 2 && m_GlobalCardSearchInput.IsEmpty())
	{
		if(const char *pQuery = m_GlobalSearchHeaderSession.PlaceholderForAccept(m_GlobalCardSearchInput.GetString(), true))
			m_GlobalCardSearchInput.Set(pQuery);
	}
	if(Action == qm_onboarding::ACTION_NEXT && Tour == qm_onboarding::TOUR_SETTINGS && Step == 3 && CanLocate)
		qm_onboarding::SearchBridge().m_LocateRequested = true;
	if(Action != qm_onboarding::ACTION_NONE)
	{
		const qm_onboarding::SStepTransition Transition = qm_onboarding::ApplyStepAction(Step, Action, StepCount);
		if(Transition.m_Close)
		{
			m_QmOnboardingActive = false;
			if(Tour == qm_onboarding::TOUR_SETTINGS)
				g_Config.m_QmSettingsOnboardingDone = 1;
			else
				g_Config.m_QmOnboardingDone = 1;
			pUi->ClosePopupMenu(&s_QmOnboardingPopupId);
		}
		else if(Transition.m_Step != m_QmOnboardingStep)
		{
			m_QmOnboardingStep = Transition.m_Step;
			EnsureQmOnboardingStepPage(this, Tour, m_QmOnboardingStep);
		}
	}
}
