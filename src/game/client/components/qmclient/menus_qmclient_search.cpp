#include "menus_qmclient_internal.h"
#include "search_answers.h"
#include "settings_global_search_cache.h"

#include <base/secure.h>
#include <base/str.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/QmChatBubble.h>
#include <game/client/QmUi/QmScroll.h>
#include <game/client/QmUi/QmSearchHeader.h>
#include <game/client/QmUi/QmSearchMascot.h>
#include <game/client/QmUi/SettingsCardCollapseState.h>
#include <game/client/QmUi/SettingsCardContentBridge.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsSearchReveal.h>
#include <game/client/QmUi/SettingsSearchSession.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiKeyHints.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTextRenderState.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/QmUi/cards/QmCardCatalogSearch.h>
#include <game/client/QmUi/cards/QmCardMeasureRevision.h>
#include <game/client/QmUi/cards/QmSearchAnswerCard.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/onboarding_search_bridge.h>
#include <game/client/components/sounds.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/ui_scrollregion.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace qm_settings_menu;

namespace
{
	using SQmGlobalSearchCard = qm_card_registry::SCardSearchResult;
}

void CMenus::RenderSettingsGlobalSearch(CUIRect MainView, bool PrewarmOnly)
{
	RenderSettingsGlobalSearchContent(MainView, PrewarmOnly);
}

void CMenus::RenderSettingsGlobalSearchContent(CUIRect MainView, bool PrewarmOnly)
{
	const SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(MainView.w);
	const float UiScale = Metrics.m_UiScale;
	const float BodySize = Metrics.m_BodySize;
	const float SmallSize = Metrics.m_SmallSize;
	const float LineHeight = Metrics.m_LineHeight;
	const float LineSpacing = Metrics.m_LineSpacing;
	const SSettingsPageLayoutFrame Page = SettingsPageLayout(MainView, UiScale);
	const bool ReadOnly = PrewarmOnly || Ui()->RenderOnly();
	if(!ReadOnly && !Ui()->DrawingSuppressed() && m_GlobalSearchHeaderSession.NeedsEntry(m_SettingsCardDeckDisplayCycle))
	{
		m_GlobalSearchHeaderSession.Enter(m_SettingsCardDeckDisplayCycle,
			secure_rand_below(m_GlobalSearchHeaderSession.ChoiceCount()),
			secure_rand_below(qm_search_header::NUM_LOGOS),
			secure_rand_below(m_GlobalSearchHeaderSession.PlaceholderChoiceCount()));
		m_GlobalSearchMascot = qm_search_mascot::SState{};
		m_GlobalSearchTipIndex = secure_rand_below(qm_search_mascot::NUM_TIPS);
	}
	const bool SearchInputAvailable = !ReadOnly && !Ui()->IsPopupOpen() && !GameClient()->m_GameConsole.IsActive() && !GameClient()->m_KeyBinder.IsActive();
	IUiContext SearchCtx = SettingsUiContext("settings_global_search", UiScale);
	if(ReadOnly)
	{
		SearchCtx.m_pAnim = nullptr;
		SearchCtx.m_pTree = nullptr;
	}
	static CScrollRegion s_GlobalSearchScrollRegion;
	static std::array<bool, qm_module::QmModuleCount> s_aGlobalSearchCollapsed = {};
	static std::array<CButtonContainer, qm_module::QmModuleCount> s_aGlobalSearchCollapseButtons;
	qm_card_collapse::SyncQmModules(s_aGlobalSearchCollapsed);
	auto ToggleSearchCollapsed = [](void *pUser, qm_module::EQmModuleId Id) {
		bool *pCollapsed = static_cast<bool *>(pUser);
		if(pCollapsed == nullptr)
			return;
		const int Index = std::clamp((int)Id, 0, (int)qm_module::QmModuleCount - 1);
		if(qm_card_collapse::SetQmModuleCollapsed(Id, !pCollapsed[Index]))
			pCollapsed[Index] = !pCollapsed[Index];
	};

	CLineInputBuffered<128> &ModuleSearchInput = m_GlobalCardSearchInput;
	const char *pModuleSearch = ModuleSearchInput.GetString();
	const bool HasSearchQuery = !ModuleSearchInput.IsEmpty();
	static char s_aLastSearchQuery[128] = {};
	// 只在可交互帧记录查询变化：预热/背景绘制同样会进入本函数，
	// 若在那里推进记录，真正处理输入的帧就看不到变化，滚动不会回顶。
	if(!ReadOnly && str_comp(s_aLastSearchQuery, pModuleSearch) != 0)
	{
		str_copy(s_aLastSearchQuery, pModuleSearch, sizeof(s_aLastSearchQuery));
		if(HasSearchQuery)
			s_GlobalSearchScrollRegion.SetScrollOffsetY(0.0f);
	}
	static CSettingsGlobalSearchCache s_GlobalSearchCache;
	static std::shared_ptr<qm_card_catalog::SSearchAnswerCardState> s_GlobalSearchAnswerCardState;
	static qm_card_catalog::SQmCardBuildContext s_GlobalSearchCardBuild;
	static qm_card_catalog::SQmFunctionCardLayoutState s_GlobalSearchFunctionCardLayout;
	static const char *s_pGlobalSearchLocateId = nullptr;
	// 分类布局只用于解析搜索和导航；以下两个模型仅属于搜索页，不持久化。
	const bool Sixup = Client()->IsSixup();
	bool CacheCurrent = false;
	bool ResultsReadOnly = true;
	const SSettingsGlobalSearchResults *pSearchResults = nullptr;
	std::optional<uint64_t> DefinitionsRevision;
	try
	{
		CacheCurrent = s_GlobalSearchCache.TryUpdate(pModuleSearch, g_Config.m_ClLanguagefile, Sixup, m_MenuTextPoolGeneration, SettingsCardOrderModel(), Storage());
		// 更新失败时旧结果可见，交互等查询重试成功后恢复。
		ResultsReadOnly = ReadOnly || !CacheCurrent;
		if(s_GlobalSearchCache.HasSnapshot())
		{
			pSearchResults = &s_GlobalSearchCache.Results();
			const auto &vVisibleCards = pSearchResults->m_vAllVisibleCards;
			s_GlobalSearchFunctionCardLayout = ResolveFunctionCardLayoutState(*GameClient(), true);
			qm_card_catalog::SQmCardBuildContext StandardPrepare;
			StandardPrepare.m_pMenus = this;
			StandardPrepare.m_ReadOnly = ResultsReadOnly;
			StandardPrepare.m_Page = Page;
			StandardPrepare.m_Metrics = Metrics;
			StandardPrepare.m_UiContext = SearchCtx;
			StandardPrepare.m_pScrollRegion = Ui()->MeasurementOnly() ? nullptr : &s_GlobalSearchScrollRegion;
			std::vector<const char *> vStandardIds;
			vStandardIds.reserve(vVisibleCards.size());
			for(const auto &Card : vVisibleCards)
				vStandardIds.push_back(Card.m_pStableId);
			uint64_t CardLayoutRevision = str_quickhash("global-search");
			CardLayoutRevision ^= qm_card_catalog::QmCardRenderHook::PrepareStandardCards(StandardPrepare, vStandardIds);
			CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ qm_card_catalog::QmCardRenderHook::PrepareTClientCards(StandardPrepare, vStandardIds);
			CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ str_quickhash(pModuleSearch != nullptr ? pModuleSearch : "");
			CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ s_GlobalSearchCache.Revision();
			CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ (Sixup ? 1u : 0u);
			CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ (ResultsReadOnly ? 1u : 0u);
			CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ qm_card_catalog::MeasureModuleCardsRevision(s_GlobalSearchFunctionCardLayout);
			CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ qm_card_catalog::MeasureContentRevision(g_Localization.Languages().size(), GameClient()->m_MenuBackground.GetThemes().size());
			if(std::any_of(vVisibleCards.begin(), vVisibleCards.end(), [](const SQmGlobalSearchCard &Card) { return str_startswith(Card.m_pStableId, "deck:controls-") != nullptr || str_comp(Card.m_pStableId, "qm:key_binds") == 0; }))
				CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ qm_card_catalog::QmCardRenderHook::PrepareControlsCards(this, MainView.w, ResultsReadOnly, StandardPrepare.m_pScrollRegion);
			CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ s_GlobalSearchFunctionCardLayout.m_BlockWordsRevision;
			for(const SQmGlobalSearchCard &Card : vVisibleCards)
				CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ str_quickhash(Card.m_pStableId);
			DefinitionsRevision = ResolveSettingsCardDefinitionsRevision(m_SettingsCardDeckDisplayCycle, m_MenuTextPoolGeneration, MainView.w, CardLayoutRevision);
		}
	}
	catch(const std::bad_alloc &)
	{
		// 前台保留输入框，下帧重新准备。文字计划由收集器丢弃本轮候选并重试。
		if(PrewarmOnly)
			throw;
	}
	catch(const std::length_error &)
	{
		if(PrewarmOnly)
			throw;
	}
	const bool HasSnapshot = pSearchResults != nullptr;
	int SearchMatchedGlobalCardCount = 0;
	int SearchAnswerCount = 0;
	int WikiMatchCount = 0;
	if(HasSnapshot)
	{
		SearchMatchedGlobalCardCount = (int)pSearchResults->m_vAllVisibleCards.size();
		const auto &SearchAnswers = pSearchResults->m_Answers;
		SearchAnswerCount = SearchAnswers.m_pAnswer != nullptr ? 1 : (int)SearchAnswers.m_vCandidates.size();
		WikiMatchCount = (int)pSearchResults->m_vWikiMatches.size();
	}

	const SQmSettingsCardStyle CardStyle = QmSettingsCardStyle(UiScale);
	s_GlobalSearchCardBuild = {};
	s_GlobalSearchCardBuild.m_pMenus = this;
	s_GlobalSearchCardBuild.m_ReadOnly = ResultsReadOnly;
	s_GlobalSearchCardBuild.m_Page = Page;
	s_GlobalSearchCardBuild.m_Metrics = Metrics;
	s_GlobalSearchCardBuild.m_LabelWidth = ResolveSettingsCardLabelWidth(Page.m_TwoColumns ? Page.m_aColumns[0].w : Page.m_ContentViewport.w, Metrics);
	s_GlobalSearchCardBuild.m_UiContext = SearchCtx;
	s_GlobalSearchCardBuild.m_pScrollRegion = Ui()->MeasurementOnly() ? nullptr : &s_GlobalSearchScrollRegion;
	s_GlobalSearchCardBuild.m_Padding = CardStyle.m_Padding;
	s_GlobalSearchCardBuild.m_CornerRadius = CardStyle.m_CornerRadius;
	s_GlobalSearchCardBuild.m_pCollapsed = s_aGlobalSearchCollapsed.data();
	s_GlobalSearchCardBuild.m_pCollapseButtons = s_aGlobalSearchCollapseButtons.data();
	s_GlobalSearchCardBuild.m_pToggleCollapsed = ToggleSearchCollapsed;
	s_GlobalSearchCardBuild.m_pToggleCollapsedUser = s_aGlobalSearchCollapsed.data();
	s_GlobalSearchCardBuild.m_pFunctionLayout = &s_GlobalSearchFunctionCardLayout;

	if(!ResultsReadOnly && DefinitionsRevision)
	{
		if(HasSearchQuery)
		{
			try
			{
				std::vector<qm_settings_reveal::SPreview> vPreviews;
				vPreviews.reserve(pSearchResults->m_vAllVisibleCards.size());
				for(const SQmGlobalSearchCard &Card : pSearchResults->m_vAllVisibleCards)
				{
					if(!Card.m_vMatchKeys.empty())
						vPreviews.push_back({Card.m_pStableId, Card.m_vMatchKeys});
				}
				qm_settings_reveal::SetPreviews(vPreviews);
			}
			catch(const std::bad_alloc &)
			{
				// 候选未备齐时保留旧预览及原期限，下帧重新准备。
			}
			catch(const std::length_error &)
			{
			}
		}
		else
		{
			qm_settings_reveal::Clear();
		}
	}
	// s_GlobalSearchCardBuild 是函数内静态对象，直接引用即可，无需附加捕获。
	const auto BuildDefinitions = [this, UiScale, SmallSize, LineHeight, LineSpacing, Metrics, SearchMatchedGlobalCardCount, ResultsReadOnly, SearchCtx, pSearchResults, SearchAnswerCount, WikiMatchCount](std::vector<SSettingsCardDefinition> &vCards) {
		vCards.reserve(SearchMatchedGlobalCardCount + WikiMatchCount + 2);
		// 搜索输入卡片已脱离卡组，在 RenderCached 之前手动绘制并定位。
		if(SearchAnswerCount > 0)
		{
			if(!s_GlobalSearchAnswerCardState)
				s_GlobalSearchAnswerCardState = qm_card_catalog::CreateSearchAnswerCardState();
			SSettingsCardDefinition AnswerCard;
			qm_card_catalog::BuildSearchAnswerCard({Ui(), TextRender(), Input(), Storage(), Client(), &GameClient()->m_Tooltips}, pSearchResults->m_Answers, ResultsReadOnly, Metrics, [this](const char *pQuestion) { m_GlobalCardSearchInput.Set(pQuestion); }, AnswerCard, s_GlobalSearchAnswerCardState);
			vCards.push_back(std::move(AnswerCard));
		}
		if(WikiMatchCount > 0)
		{
			const bool PreferChinese = str_find_nocase(g_Config.m_ClLanguagefile, "chinese") != nullptr;
			for(const auto &Match : pSearchResults->m_vWikiMatches)
			{
				SSettingsCardDefinition WikiCard;
				qm_card_catalog::BuildDdnetWikiSearchCard(SearchCtx, Match, PreferChinese, ResultsReadOnly, Metrics, WikiCard);
				vCards.push_back(std::move(WikiCard));
			}
		}

		SSettingsCardDefinition EmptyCard;
		EmptyCard.m_Spec = {"deck:global-search-empty", Localize("Search"), qm_card_registry::ResolveLocalizedDescription("deck:global-search-results")};
		EmptyCard.m_RenderMeasured = [this, SmallSize, LineHeight](CUIRect &Content) {
			CSettingsContentLayoutFlow Flow(Content);
			Flow.Text("search-empty", Localize("No matching features found. Try other keywords"), 0, SmallSize, {}, [this, SmallSize](const CUIRect &Row, const char *pText) {
				SLabelProperties Props;
				Props.m_MaxWidth = Row.w;
				Props.m_EnableWidthCheck = false;
				Ui()->DoLabel(&Row, pText, SmallSize, TEXTALIGN_ML, Props); }, LineHeight);
		};
		qm_settings_content::UseDeclaredContent(EmptyCard, Ui(), TextRender(), LineSpacing);
		// 无匹配态已改为无卡片居中提示，保留模型条目维持缓存排序稳定，不在卡组内画空卡。
		EmptyCard.m_IsVisible = [] {
			return false;
		};
		vCards.push_back(std::move(EmptyCard));

		for(const SQmGlobalSearchCard &Card : pSearchResults->m_vAllVisibleCards)
		{
			static std::unordered_map<std::string, CButtonContainer> s_GlobalSearchActionButtons;
			SSettingsCardDefinition Definition;
			if(!qm_card_catalog::BuildCard(s_GlobalSearchCardBuild, Card.m_pStableId, Definition))
			{
				const qm_card_registry::SCardDefault *pDefault = qm_card_registry::FindByStableId(Card.m_pStableId);
				Definition.m_Spec = {Card.m_pStableId, pDefault != nullptr && pDefault->m_pTitle != nullptr ? Localize(pDefault->m_pTitle) : Localize("Global card"), qm_card_registry::ResolveLocalizedDescription(Card.m_pStableId)};
				// 兜底卡无法复用原页面的卡片构建器（构建闭包绑定在各自页面），
				// 退化为「描述 + 定位按钮」的导航卡，而不是只有一行定位。
				CButtonContainer *pOpenButton = &s_GlobalSearchActionButtons[std::string("open:") + Card.m_pStableId];
				Definition.m_RenderMeasured = [this, Description = Card.m_Description, pStableId = Card.m_pStableId, pOpenButton, ResultsReadOnly, LineHeight, LineSpacing, SmallSize, Metrics](CUIRect &Content) {
					CSettingsContentLayoutFlow Flow(Content);
					CUIRect Row;
					Flow.Text("search-description", Description.c_str(), 0, SmallSize, {}, [this, SmallSize](const CUIRect &DescriptionRow, const char *pText) {
						SLabelProperties Props;
						Props.m_MaxWidth = DescriptionRow.w;
						Props.m_EnableWidthCheck = false;
						Ui()->DoLabel(&DescriptionRow, pText, SmallSize, TEXTALIGN_ML, Props); }, LineHeight);
					if(!Flow.Control("search-locate", LineHeight, Row, LineSpacing * 0.65f))
						return;
					const char *pLabel = Localize("Locate");
					const CUIRect LocateButton = ResolveSettingsActionGroupLayout(Row, 1, Metrics, 0.0f).m_aButtons[0];
					if(LocateButton.w <= 0.0f)
						return;
					if(!ResultsReadOnly && Ui()->DoButtonLogic(pOpenButton, 0, &LocateButton, BUTTONFLAG_LEFT))
					{
						s_pGlobalSearchLocateId = pStableId;
						return;
					}
					// 完整按钮组件：圆角底 + 居中文本，而非纯文本。
					ui_widget::DrawButtonSurface(ui_widget::ControlContext(Ui()), pOpenButton, LocateButton);
					Ui()->DoLabel(&LocateButton, pLabel, SmallSize, TEXTALIGN_MC);
				};
				qm_settings_content::UseDeclaredContent(Definition, Ui(), TextRender(), LineSpacing);
				vCards.push_back(std::move(Definition));
				continue;
			}
			CButtonContainer *pLocateButton = &s_GlobalSearchActionButtons[std::string("locate:") + Card.m_pStableId];
			Definition.m_LeadingHeaderActionWidth = TextRender()->TextWidth(SmallSize, Localize("Locate")) + 16.0f * UiScale;
			Definition.m_LeadingHeaderAction = [this, pStableId = Card.m_pStableId, pLocateButton, ResultsReadOnly, UiScale, SmallSize, SearchCtx](const SSettingsCardFrame &Frame, bool) {
				if(ResultsReadOnly)
					return;
				// 定位使用 Deck 预留的最左操作区，不再覆盖宽度或说明按钮。
				const char *pLabel = Localize("Locate");
				const CUIRect LocateButton = Frame.m_LeadingHeaderActionRect;
				if(LocateButton.w <= 0.0f || LocateButton.h <= 0.0f)
					return;
				qm_onboarding::SSearchBridge &OnboardingLocateBridge = qm_onboarding::SearchBridge();
				if(!OnboardingLocateBridge.m_LocateAnchorCaptured && m_QmOnboardingActive && m_QmOnboardingTour == qm_onboarding::TOUR_SETTINGS && m_QmOnboardingStep == 3)
				{
					QmOnboardingSetAnchor(qm_onboarding::TARGET_SETTINGS_SEARCH_LOCATE, LocateButton);
					OnboardingLocateBridge.m_LocateAnchorCaptured = true;
				}
				if(Ui()->DoButtonLogic(pLocateButton, 0, &LocateButton, BUTTONFLAG_LEFT))
				{
					s_pGlobalSearchLocateId = pStableId;
					return;
				}
				// 完整按钮组件：圆角底 + 居中文本，而非纯文本。
				const bool Hovered = Ui()->MouseHovered(&LocateButton);
				const float Radius = std::min(ui_token::radius::TIGHT * UiScale, std::min(LocateButton.w, LocateButton.h) * 0.25f);
				const ColorRGBA ChromeColor(1.0f, 1.0f, 1.0f, Hovered ? 0.28f : 0.18f);
				if(LocateButton.w < TextRender()->TextWidth(SmallSize, pLabel) + 16.0f * UiScale)
				{
					RenderSettingsCardHeaderIcon(SearchCtx, LocateButton, EQmIcon::ARROW_RIGHT, FontIcons::FONT_ICON_CHEVRON_RIGHT, 1.0f, pLocateButton);
				}
				else
				{
					DrawRoundedSurface(Ui(), LocateButton, ChromeColor, ChromeColor, Radius);
					Ui()->DoLabel(&LocateButton, pLabel, SmallSize, TEXTALIGN_MC);
				}
				GameClient()->m_Tooltips.DoSmallToolTip(pLocateButton, &LocateButton, pLabel, SmallSize);
			};
			vCards.push_back(std::move(Definition));
		}
	};

	const SQmResolvedScrollPolicy ScrollPolicy = QmResolveScrollPolicy({EQmScrollProfile::SETTINGS_OUTER}, UiScale, 0.0f);
	const CScrollRegionParams ScrollParams = QmScrollRegionParamsFromPolicy(ScrollPolicy);
	const SCardMotionSpec Motion = SettingsCardMotionSpec();

	// —— 无卡片悬浮搜索栏 ——
	// 空态保持 Logo、标语和居中的大号输入条；输入查询后输入条沉到结果区底部，
	// 吉祥物贴着输入条右侧，结果卡只占输入条上方的空间。
	const float HeroFieldHeight = qm_search_header::GlobalSearchFieldHeight(BodySize, UiScale, false);
	const float SubtitleWidth = qm_search_header::SubtitleWidth(Page.m_ContentViewport);
	const float SubtitleHeight = !HasSearchQuery && SubtitleWidth > 0.0f ?
					     TextRender()->TextBoundingBox(14.0f * UiScale, m_GlobalSearchHeaderSession.Text(), -1, SubtitleWidth).m_H + 8.0f * UiScale :
					     0.0f;
	const auto HeaderLayout = qm_search_header::Layout(Page.m_ContentViewport, HeroFieldHeight, UiScale, m_GlobalSearchHeaderSession.LogoIndex(), SubtitleHeight);
	const auto SearchLayout = qm_search_header::ResolveGlobalSearchLayout(
		Page.m_ContentViewport, BodySize, UiScale, HasSearchQuery, HeaderLayout.m_InputOffsetY);
	CUIRect AnimatedBarRect = SearchLayout.m_Field;
	if(!ReadOnly && !PrewarmOnly && !Ui()->MeasurementOnly())
	{
		QmOnboardingSetAnchor(qm_onboarding::TARGET_SETTINGS_SEARCH_INPUT, AnimatedBarRect);
		QmOnboardingSetAnchor(qm_onboarding::TARGET_SETTINGS_SEARCH_RESULTS, SearchLayout.m_ResultsViewport);
	}
	CUiV2AnimationRuntime *pSearchAnimRuntime = ReadOnly ? nullptr : &GameClient()->UiRuntimeV2()->AnimRuntime();
	if(pSearchAnimRuntime != nullptr)
	{
		const uint64_t BarAnimKey = BuildUiAnimNodeKey(str_quickhash("global-search"), str_quickhash("global-search-bar-rect"));
		AnimatedBarRect.x = ResolveUiAnimValue(*pSearchAnimRuntime, BarAnimKey, EUiAnimProperty::POS_X, SearchLayout.m_Field.x, Motion.m_ReflowDuration, EEasing::EASE_OUT_QUART);
		AnimatedBarRect.y = ResolveUiAnimValue(*pSearchAnimRuntime, BarAnimKey, EUiAnimProperty::POS_Y, SearchLayout.m_Field.y, Motion.m_ReflowDuration, EEasing::EASE_OUT_QUART);
		AnimatedBarRect.w = ResolveUiAnimValue(*pSearchAnimRuntime, BarAnimKey, EUiAnimProperty::WIDTH, SearchLayout.m_Field.w, Motion.m_ReflowDuration, EEasing::EASE_OUT_QUART);
		AnimatedBarRect.h = ResolveUiAnimValue(*pSearchAnimRuntime, BarAnimKey, EUiAnimProperty::HEIGHT, SearchLayout.m_Field.h, Motion.m_ReflowDuration, EEasing::EASE_OUT_QUART);
	}
	const float AnimatedTopDelta = AnimatedBarRect.y - SearchLayout.m_Field.y;

	// 右下角吉祥物沿用本体皮肤和配色。空态带 Tips 气泡，结果态缩一档停在输入条右侧；
	// 横向空间不足时由布局解析器直接隐藏。
	const auto RenderMascot = [this, &Page, &AnimatedBarRect, HasSearchQuery, ReadOnly, UiScale, SmallSize]() {
		if(QmSettingsMobilePlatform() || Ui()->MeasurementOnly())
			return;
		const CUIRect MascotRect = HasSearchQuery ?
						   qm_search_mascot::ResolveDockedLayout(Page.m_ContentViewport, AnimatedBarRect, UiScale) :
						   qm_search_mascot::ResolveLayout(Page.m_ContentViewport, &AnimatedBarRect, UiScale);
		if(MascotRect.w <= 0.0f)
			return;
		const vec2 MascotCenter = MascotRect.Center() + vec2(0.0f, -MascotRect.h * 0.12f);
		const vec2 MouseDelta = Ui()->MousePos() - MascotCenter;
		const float LookRadius = MascotRect.h * ui_token::global_search::MASCOT_LOOK_RADIUS_RATIO;
		const bool NearCursor = dot(MouseDelta, MouseDelta) < LookRadius * LookRadius;
		const vec2 LookDirection = qm_search_mascot::ResolveLookDirection(MouseDelta);
		const float LeanTarget = NearCursor ? std::clamp(MouseDelta.x / (MascotRect.w * 1.6f), -1.0f, 1.0f) : 0.0f;
		const bool MotionEnabled = g_Config.m_QmUiMotionLevel > 0;
		bool Poked = false;
		if(!ReadOnly)
		{
			static char s_GlobalSearchMascotButtonId;
			Poked = Ui()->DoButtonLogic(&s_GlobalSearchMascotButtonId, 0, &MascotRect, BUTTONFLAG_LEFT) != 0;
			if(Poked)
				GameClient()->m_Sounds.Play(CSounds::CHN_GUI, SOUND_QM_MASCOT_POKE, 0.7f);
			qm_search_mascot::Advance(m_GlobalSearchMascot, GameClient()->UiRuntimeV2()->FrameDt(), MascotRect.w, LeanTarget, true, Poked, MotionEnabled,
				(unsigned)secure_rand_below(1 << 16));
		}
		const qm_search_mascot::SPose MascotPose = qm_search_mascot::ResolvePose(m_GlobalSearchMascot, MascotRect.w, MotionEnabled, NearCursor && !ReadOnly);
		if(!MascotPose.m_Draw)
			return;

		const CTeeRenderInfo MascotInfo = qm_search_mascot::ResolveSkinInfo(GameClient()->m_Skins.FindUnprefixed(g_Config.m_ClPlayerSkin), g_Config);
		Ui()->ClipEnable(&Page.m_ContentViewport);
		qm_search_mascot::Render(Ui(), RenderTools(), MascotInfo, MascotRect, MascotPose, LookDirection);
		Ui()->ClipDisable();
		if(HasSearchQuery)
			return;

		const char *pTip = qm_search_mascot::TIPS[std::clamp(m_GlobalSearchTipIndex, 0, qm_search_mascot::NUM_TIPS - 1)];
		const float TipFontSize = SmallSize;
		const STextBoundingBox TipBounds = TextRender()->TextBoundingBox(TipFontSize, pTip, -1, -1.0f, 0.0f, TEXTFLAG_DISALLOW_NEWLINE);
		const vec2 TipTextSize(TipBounds.m_W, TipBounds.m_H);
		const auto BubbleStyle = qm_chat_bubble::EStyle::COMIC;
		const auto NaturalBubble = qm_chat_bubble::Layout(vec2(0.0f, 0.0f), TipTextSize, TipFontSize, 1.0f, BubbleStyle);
		const vec2 BubbleAnchor = qm_search_mascot::ResolveBubbleAnchor(Page.m_ContentViewport, MascotRect, NaturalBubble.m_Size, NaturalBubble.m_TailHeight, UiScale);
		const auto Bubble = qm_chat_bubble::Layout(BubbleAnchor, TipTextSize, TipFontSize, 1.0f, BubbleStyle);
		const CUIRect BubbleRect{Bubble.m_Position.x, Bubble.m_Position.y, Bubble.m_Size.x, Bubble.m_Size.y + Bubble.m_TailHeight};
		const float FieldGap = ui_token::global_search::MASCOT_FIELD_GAP * UiScale;
		const bool BubbleOverlapsField = BubbleRect.x < AnimatedBarRect.x + AnimatedBarRect.w &&
						 BubbleRect.x + BubbleRect.w > AnimatedBarRect.x &&
						 BubbleRect.y < AnimatedBarRect.y + AnimatedBarRect.h + FieldGap &&
						 BubbleRect.y + BubbleRect.h > AnimatedBarRect.y - FieldGap;
		const float MaxBubbleWidth = std::min(Page.m_ContentViewport.w,
			ui_token::global_search::MASCOT_BUBBLE_MAX_WIDTH * std::max(UiScale, 0.1f));
		const bool BubbleTooWide = Bubble.m_Size.x > MaxBubbleWidth;
		if(BubbleOverlapsField || BubbleTooWide)
			return;

		const CUiScopedTextRenderState TextState(*TextRender());
		const auto BubbleColors = qm_chat_bubble::Palette(BubbleStyle, true, ui_token::color::SURFACE_ELEVATED, ui_token::color::TEXT_PRIMARY, MascotPose.m_Alpha);
		qm_chat_bubble::Render(Graphics(), Bubble, BubbleColors);
		CTextCursor BubbleCursor;
		BubbleCursor.m_FontSize = TipFontSize;
		// 气泡按单行测量，绘制也使用自然宽度，避免 fallback 字形把末尾挤到下一行。
		BubbleCursor.m_LineWidth = -1.0f;
		BubbleCursor.m_Flags = TEXTFLAG_RENDER | TEXTFLAG_DISALLOW_NEWLINE;
		BubbleCursor.SetPosition(Bubble.m_TextPosition);
		qm_chat_bubble::RenderText(TextRender(), BubbleCursor, pTip, BubbleColors.m_Text,
			TextRender()->DefaultTextOutlineColor().WithMultipliedAlpha(BubbleColors.m_Text.a));
	};

	const auto RenderSuggestionChips = [this, UiScale, SmallSize, ReadOnly, SearchCtx](const CUIRect &Area, std::array<CButtonContainer, ui_token::search_bar::MAX_SUGGESTION_CHIPS> &aButtons) {
		const int SuggestionCount = m_GlobalSearchHeaderSession.SuggestionCount();
		if(Area.w <= 0.0f || Area.h <= 0.0f || SuggestionCount <= 0)
			return;
		std::array<float, ui_token::search_bar::MAX_SUGGESTION_CHIPS> aWidths{};
		for(int i = 0; i < SuggestionCount; ++i)
		{
			const char *pWord = m_GlobalSearchHeaderSession.Suggestion(i);
			aWidths[i] = pWord != nullptr ? TextRender()->TextWidth(SmallSize, pWord) : 0.0f;
		}
		const auto Chips = qm_search_header::ResolveSuggestionRowLayout(Area, aWidths.data(), SuggestionCount, UiScale);
		if(Chips.m_Count <= 0)
			return;
		const ColorRGBA ChipBaseFill = ResolveConfiguredControlSurface().WithMultipliedAlpha(ui_token::search_bar::CHIP_SURFACE_ALPHA);
		const ColorRGBA ConfiguredText = ResolveConfiguredTextColor();
		const ColorRGBA PreviousTextColor = TextRender()->GetTextColor();
		const float PadX = ui_token::search_bar::CHIP_PAD_X * UiScale;
		for(int i = 0; i < Chips.m_Count; ++i)
		{
			const char *pWord = m_GlobalSearchHeaderSession.Suggestion(i);
			if(pWord == nullptr)
				continue;
			const CUIRect &ChipRect = Chips.m_aChips[i];
			const bool Clicked = !ReadOnly && !Ui()->IsPopupOpen() && Ui()->DoButtonLogic(&aButtons[i], 0, &ChipRect, BUTTONFLAG_LEFT) != 0;
			if(!Ui()->MeasurementOnly() && !Ui()->DrawingSuppressed())
			{
				ui_widget::SButtonSurfaceOptions ChipOptions;
				ChipOptions.m_Role = EUiButtonRole::SECONDARY;
				ChipOptions.m_Radius = ui_token::radius::PILL;
				ChipOptions.m_Color = ChipBaseFill;
				ui_widget::DrawButtonSurface(SearchCtx, &aButtons[i], ChipRect, ChipOptions);
			}
			const bool Hovered = !ReadOnly && Ui()->VisualSurfaceHovered(&ChipRect);
			CUIRect LabelRect = ChipRect;
			LabelRect.VMargin(std::min(PadX, ChipRect.w * 0.25f), &LabelRect);
			SLabelProperties Props;
			Props.m_MaxWidth = std::max(1.0f, LabelRect.w);
			Props.m_EllipsisAtEnd = true;
			TextRender()->TextColor(ConfiguredText.WithMultipliedAlpha(Hovered ? 1.0f : ui_token::search_bar::CHIP_TEXT_ALPHA));
			Ui()->DoLabel(&LabelRect, pWord, SmallSize, TEXTALIGN_MC, Props);
			if(Clicked)
			{
				m_GlobalCardSearchInput.Set(pWord);
				Ui()->ReleaseActiveTextInput(&m_GlobalCardSearchInput);
			}
		}
		TextRender()->TextColor(PreviousTextColor);
	};

	if(!HasSearchQuery)
	{
		Ui()->ClipEnable(&Page.m_ContentViewport);
		try
		{
			const CUiScopedTextRenderState HeaderTextState(*TextRender());
			qm_search_header::Render(Ui(), Graphics(), TextRender(), HeaderLayout, m_GlobalSearchHeaderSession.Text(), UiScale, AnimatedTopDelta);
		}
		catch(...)
		{
			// 文字预热退出时只弹出自己的裁剪层，先恢复搜索标题的裁剪。
			Ui()->ClipDisable();
			throw;
		}
		Ui()->ClipDisable();
	}
	if(m_SettingsPopupViewport.w <= 0.0f)
		m_SettingsPopupViewport = Page.m_ScrollViewport;

	// 无匹配结果时以清爽的无卡片居中提示承接，并附快捷推荐词方便一键换词。
	const bool ShowZeroResults = HasSearchQuery && HasSnapshot && SearchMatchedGlobalCardCount == 0 && SearchAnswerCount == 0 && WikiMatchCount == 0;
	if(ShowZeroResults && DefinitionsRevision)
	{
		const CUIRect &EmptyView = SearchLayout.m_ResultsViewport;
		if(EmptyView.w > 0.0f && EmptyView.h > 0.0f)
		{
			float CursorY = EmptyView.y + ui_token::search_bar::EMPTY_STATE_TOP_GAP * UiScale;
			const float IconSide = ui_token::search_bar::EMPTY_ICON_SIZE * UiScale;
			if(CursorY + IconSide <= EmptyView.y + EmptyView.h && !Ui()->MeasurementOnly() && !Ui()->DrawingSuppressed())
			{
				const CUIRect IconRect{EmptyView.x + (EmptyView.w - IconSide) * 0.5f, CursorY, IconSide, IconSide};
				Ui()->DrawQmIcon(IconRect, EQmIcon::SEARCH, FontIcons::FONT_ICON_MAGNIFYING_GLASS, ResolveConfiguredTextColor().WithMultipliedAlpha(0.42f));
			}
			CursorY += IconSide + ui_token::search_bar::EMPTY_TEXT_GAP * UiScale;
			const char *pEmptyText = Localize("No matching features found. Try other keywords");
			const float MessageWidth = std::min(EmptyView.w, ui_token::search_bar::HERO_MAX_WIDTH * UiScale);
			const float MessageHeight = std::max(LineHeight, TextRender()->TextBoundingBox(BodySize, pEmptyText, -1, std::max(1.0f, MessageWidth)).m_H + LineSpacing);
			if(CursorY + MessageHeight <= EmptyView.y + EmptyView.h)
			{
				const CUIRect MessageRect{EmptyView.x + (EmptyView.w - MessageWidth) * 0.5f, CursorY, MessageWidth, MessageHeight};
				SLabelProperties Props;
				Props.m_MaxWidth = MessageRect.w;
				Props.m_EnableWidthCheck = false;
				TextRender()->TextColor(ui_token::color::TEXT_SECONDARY);
				Ui()->DoLabel(&MessageRect, pEmptyText, BodySize, TEXTALIGN_MC, Props);
				TextRender()->TextColor(TextRender()->DefaultTextColor());
			}
			CursorY += MessageHeight + ui_token::search_bar::BAR_TO_CHIPS_GAP * UiScale;
			const float ChipHeight = ui_token::search_bar::CHIP_HEIGHT * UiScale;
			if(CursorY + ChipHeight <= EmptyView.y + EmptyView.h)
			{
				static std::array<CButtonContainer, ui_token::search_bar::MAX_SUGGESTION_CHIPS> s_aEmptySuggestionButtons;
				const CUIRect EmptyChipsArea{EmptyView.x + (EmptyView.w - MessageWidth) * 0.5f, CursorY, MessageWidth, ChipHeight};
				RenderSuggestionChips(EmptyChipsArea, s_aEmptySuggestionButtons);
			}
		}
	}
	else if(HasSearchQuery && DefinitionsRevision && pSearchResults != nullptr)
	{
		SSettingsPageLayoutFrame DeckPage = Page;
		const CUIRect &ResultsViewport = SearchLayout.m_ResultsViewport;
		DeckPage.m_ScrollViewport = ResultsViewport;
		DeckPage.m_UnreservedScrollViewport = ResultsViewport;
		DeckPage.m_ContentViewport = ResultsViewport;
		DeckPage.m_aColumns[0] = {ResultsViewport.x, ResultsViewport.y, std::max(0.0f, (ResultsViewport.w - DeckPage.m_CardGap) * 0.5f), ResultsViewport.h};
		DeckPage.m_aColumns[1] = {
			DeckPage.m_aColumns[0].x + DeckPage.m_aColumns[0].w + DeckPage.m_CardGap,
			ResultsViewport.y,
			std::max(0.0f, ResultsViewport.w - DeckPage.m_aColumns[0].w - DeckPage.m_CardGap),
			ResultsViewport.h};
		DeckPage.m_TwoColumns = ResultsViewport.w >= ui_token::settings::TWO_COLUMN_MIN_WIDTH;
		if(!DeckPage.m_TwoColumns)
		{
			DeckPage.m_aColumns[0] = ResultsViewport;
			DeckPage.m_aColumns[1] = {};
		}
		// 搜索结果复用各页卡片定义；下拉框弹层必须使用当前结果卡组的实时 viewport。
		m_SettingsPopupViewport = DeckPage.m_ScrollViewport;

		SSettingsCardDeckInput InputState;
		InputState.m_MouseX = ResultsReadOnly ? 0.0f : Ui()->MouseX();
		InputState.m_MouseY = ResultsReadOnly ? 0.0f : Ui()->MouseY();
		InputState.m_MousePressed = !ResultsReadOnly && Ui()->MouseButtonClicked(0);
		InputState.m_MouseDown = !ResultsReadOnly && Ui()->MouseButton(0);
		InputState.m_MouseReleased = !ResultsReadOnly && !InputState.m_MouseDown && Ui()->LastMouseButton(0);
		InputState.m_CtrlPressed = false;
		// 搜索结果按匹配顺序排列，不修改分类页的持久布局。
		InputState.m_AllowHeaderDrag = false;
		InputState.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();
		InputState.m_pScrollParams = Ui()->MeasurementOnly() ? nullptr : &ScrollParams;
		const uint64_t MeasurementEnvironmentRevision = ResolveSettingsCardDefinitionsRevision(m_SettingsCardDeckDisplayCycle, m_MenuTextPoolGeneration, MainView.w, 0);
		auto VisualOptions = SettingsCardDeckVisualOptions();
		// 答案默认占据整行，先于左右两列设置卡片。
		VisualOptions.m_LeadingFullWidthCards = 2;
		static CSettingsCardDeck s_GlobalSearchPrewarmDeck;
		CSettingsCardDeck &CardDeck = Ui()->MeasurementOnly() ? s_GlobalSearchPrewarmDeck : m_SettingsCardDeck;
		qm_card_order::CModel &DeckOrderModel = s_GlobalSearchCache.OrderModel(Ui()->MeasurementOnly());
		qm_onboarding::SSearchBridge &OnboardingSearchBridge = qm_onboarding::SearchBridge();
		OnboardingSearchBridge.m_LocateAnchorCaptured = false;
		s_pGlobalSearchLocateId = nullptr;
		if(std::exchange(OnboardingSearchBridge.m_LocateRequested, false) && HasSnapshot && pSearchResults != nullptr)
		{
			const auto &vCards = pSearchResults->m_vAllVisibleCards;
			const auto LocateIt = std::find_if(vCards.begin(), vCards.end(), [](const SQmGlobalSearchCard &Card) {
				return Card.m_Target.m_pStableId != nullptr && Card.m_Target.m_pStableId[0] != '\0';
			});
			if(LocateIt != vCards.end())
				s_pGlobalSearchLocateId = LocateIt->m_pStableId;
		}
		const auto RenderResults = [&] {
			CardDeck.RenderCached(SearchCtx, DeckPage, "global-search", *DefinitionsRevision, BuildDefinitions, DeckOrderModel, Ui()->MeasurementOnly() ? nullptr : &s_GlobalSearchScrollRegion, InputState, Motion, VisualOptions, MeasurementEnvironmentRevision);
		};
		if(CacheCurrent)
			RenderResults();
		else
		{
			const CUiScopedBackgroundRender PendingResults(Ui());
			RenderResults();
		}
		// 卡组按稳定 ID 消费定位请求，等搜索卡组结束后再把请求交给目标页。
		if(const char *pLocateId = std::exchange(s_pGlobalSearchLocateId, nullptr))
		{
			const auto &vCards = pSearchResults->m_vAllVisibleCards;
			const auto It = std::find_if(vCards.begin(), vCards.end(), [pLocateId](const SQmGlobalSearchCard &Card) {
				return str_comp(Card.m_pStableId, pLocateId) == 0;
			});
			if(It != vCards.end() && NavigateToSettingsCard(It->m_Target, It->m_pStableId, It->m_vMatchKeys))
				Ui()->ReleaseActiveTextInput(&m_GlobalCardSearchInput);
		}
	}

	// 进入「搜索」页第一帧自动聚焦输入框：同时建立 ActiveItem 与 CLineInput 激活态，
	// 之后由 DoEditBox 的激活维持逻辑接管；一次性消费，点击其他控件可正常移走焦点。
	// 页签在按下帧切换页面，同一帧的这次按下会让 DoEditBox 判成「点击输入框外部」并
	// 立刻释放刚建立的焦点；推迟到按下事件已消费的下一帧再聚焦，避免聚焦被同一次点击撤销。
	if(SearchInputAvailable && m_FocusSettingsSearchOnEntry && !Ui()->MouseButtonClicked(0))
	{
		m_FocusSettingsSearchOnEntry = false;
		Ui()->SetActiveItem(&m_GlobalCardSearchInput);
		m_GlobalCardSearchInput.Activate(EInputPriority::UI);
		m_GlobalCardSearchInput.SelectAll();
	}
	// 空查询时 Tab 直接接受当前推荐词，与普通输入框的 Tab 导航互斥。
	if(SearchInputAvailable && ModuleSearchInput.IsEmpty() && !Input()->ShiftIsPressed() && Ui()->ConsumeHotkey(CUi::HOTKEY_TAB))
	{
		if(const char *pQuery = m_GlobalSearchHeaderSession.PlaceholderForAccept(ModuleSearchInput.GetString(), true))
		{
			ModuleSearchInput.Set(pQuery);
			ReleaseSettingsSearchInput(Ui(), &ModuleSearchInput);
		}
	}
	if(AnimatedBarRect.w > 0.0f && AnimatedBarRect.h > 0.0f)
	{
		const float SearchInputFontSize = BodySize * (HasSearchQuery ? ui_token::global_search::DOCKED_FONT_RATIO : ui_token::global_search::HERO_FONT_RATIO);
		const float ShellRadius = ui_widget::ResolveInputCapsuleRadius(AnimatedBarRect, true);
		qm_search_header::RenderBarShadow(SearchCtx, AnimatedBarRect, ShellRadius, UiScale);
		static CButtonContainer s_GlobalSearchSubmitButton;
		IUiContext InputCtx = SettingsUiContext("settings_global_search_field", UiScale);
		if(ReadOnly)
		{
			InputCtx.m_pAnim = nullptr;
			InputCtx.m_pTree = nullptr;
		}
		ui_widget::SInputFieldOptions InputOptions;
		InputOptions.m_Mode = ui_widget::EInputFieldMode::SEARCH;
		InputOptions.m_FullPill = true;
		InputOptions.m_FocusGlow = false;
		InputOptions.m_Clearable = HasSearchQuery;
		InputOptions.m_SearchHotkeyEnabled = SearchInputAvailable;
		InputOptions.m_FontSize = SearchInputFontSize;
		InputOptions.m_MinTextWidth = SearchInputFontSize * 2.0f;
		// 推荐词、Tab 键帽和动作提示由下方统一自绘，两种状态保持同一套基线。
		InputOptions.m_pPlaceholder = "";
		if(HasSearchQuery)
		{
			// 结果态沿用目标设计：清除叉在左、圆形前进按钮固定在最右端。
			InputOptions.m_AllowClearWithTrailingAction = true;
			InputOptions.m_pTrailingActionId = &s_GlobalSearchSubmitButton;
			InputOptions.m_pTrailingActionIcon = FontIcons::FONT_ICON_CHEVRON_RIGHT;
			InputOptions.m_TrailingActionQmIcon = static_cast<int>(EQmIcon::ARROW_RIGHT);
			InputOptions.m_TrailingActionFill = Ui()->QmControlTheme().m_Selected;
		}
		const CUiScopedMeasurement PrewarmInput(Ui(), PrewarmOnly && !Ui()->RenderOnly());
		const ui_widget::SInputFieldResult InputResult = ui_widget::InputField(InputCtx, &ModuleSearchInput, AnimatedBarRect, InputOptions);
		if(!ReadOnly)
		{
			if(HasSearchQuery)
			{
				const auto FieldLayout = ui_widget::ResolveInputFieldLayout(
					AnimatedBarRect, true, true, UiScale, AnimatedBarRect.h, SearchInputFontSize, InputOptions.m_MinTextWidth);
				const CUIRect SubmitRect = ui_widget::ResolveInputInlineActionRect(FieldLayout.m_TrailingRect, UiScale, true);
				if(SubmitRect.w > 0.0f && SubmitRect.h > 0.0f)
					GameClient()->m_Tooltips.DoToolTip(&s_GlobalSearchSubmitButton, &SubmitRect, Localize("Search"));
			}
			if(const char *pQuery = m_GlobalSearchHeaderSession.PlaceholderForSubmit(ModuleSearchInput.GetString(), InputResult.m_Submitted, InputResult.m_TrailingAction))
				ModuleSearchInput.Set(pQuery);
		}

		const bool ShowSuggestion = ModuleSearchInput.IsEmpty() && !Input()->HasComposition();
		if(ShowSuggestion)
		{
			const auto FieldLayout = ui_widget::ResolveInputFieldLayout(
				AnimatedBarRect, true, true, UiScale, 0.0f, SearchInputFontSize, InputOptions.m_MinTextWidth);
			CUIRect HintContent = FieldLayout.m_ContentRect;
			const float CaretGutter = ui_token::global_search::HINT_CARET_GUTTER * UiScale;
			HintContent.x += CaretGutter;
			HintContent.w = std::max(0.0f, HintContent.w - CaretGutter);
			const char *pSuggestion = m_GlobalSearchHeaderSession.Placeholder();
			const char *pAction = Localize("Search");
			const float HintTextSize = SmallSize * ui_token::global_search::HINT_TEXT_SIZE_RATIO;
			const float SuggestionWidth = TextRender()->TextWidth(SearchInputFontSize, pSuggestion);
			const float ActionWidth = TextRender()->TextWidth(HintTextSize, pAction);
			const float KeyPad = ui_token::global_search::HINT_KEY_PAD_X * UiScale;
			const float KeyWidth = std::max(TextRender()->TextWidth(SmallSize, "TAB") + KeyPad * 2.0f, ui_token::global_search::HINT_KEY_MIN_WIDTH * UiScale);
			const float KeyHeight = std::min(AnimatedBarRect.h, AnimatedBarRect.h * ui_token::global_search::HINT_KEY_HEIGHT_RATIO);
			const qm_search_header::SSearchHintLayout HintLayout = qm_search_header::ResolveSearchHintLayout(
				HintContent, SuggestionWidth, KeyWidth, ActionWidth, KeyHeight, UiScale);

			SLabelProperties SuggestionProps;
			SuggestionProps.m_MaxWidth = HintLayout.m_Suggestion.w;
			SuggestionProps.m_EllipsisAtEnd = true;
			SuggestionProps.SetColor(ui_token::color::TEXT_SECONDARY.WithAlpha(ui_token::global_search::SUGGESTION_ALPHA));
			Ui()->DoLabel(&HintLayout.m_Suggestion, pSuggestion, SearchInputFontSize, TEXTALIGN_ML, SuggestionProps);

			ui_widget::DrawKeyCap(InputCtx, HintLayout.m_Key, "TAB", SmallSize);

			SLabelProperties ActionProps;
			ActionProps.m_MaxWidth = HintLayout.m_Action.w;
			ActionProps.m_EllipsisAtEnd = true;
			ActionProps.SetColor(ui_token::color::TEXT_SECONDARY.WithAlpha(ui_token::global_search::HINT_ALPHA));
			Ui()->DoLabel(&HintLayout.m_Action, pAction, HintTextSize, TEXTALIGN_ML, ActionProps);
		}
	}
	RenderMascot();
}

void CMenus::ReleaseQmClientSettingsSearchInput()
{
	ReleaseSettingsSearchInput(Ui(), &m_GlobalCardSearchInput);
	m_GlobalSearchHeaderSession.Leave();
	// 离页和关闭菜单只释放输入焦点，查询及匹配缓存保留到用户清空或重启。
	m_FocusSettingsSearchOnEntry = g_Config.m_UiSettingsPage == SETTINGS_SEARCH;
}
