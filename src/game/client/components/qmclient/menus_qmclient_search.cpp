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
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTextRenderState.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/QmUi/cards/QmCardCatalogSearch.h>
#include <game/client/QmUi/cards/QmCardMeasureRevision.h>
#include <game/client/QmUi/cards/QmSearchAnswerCard.h>
#include <game/client/components/menus.h>
#include <game/client/components/sounds.h>
#include <game/client/gameclient.h>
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
	CLineInputBuffered<128> &ModuleSearchInput = m_GlobalCardSearchInput;
	const bool SearchInputAvailable = !ReadOnly && !Ui()->IsPopupOpen() && !GameClient()->m_GameConsole.IsActive() && !GameClient()->m_KeyBinder.IsActive();
	// 进入「搜索」页的一次性聚焦请求：页签点击帧仍处于按下状态，
	// 等这次点击被消费后再建立焦点，避免 DoEditBox 判定点击外部并立刻释放。
	if(SearchInputAvailable && m_FocusSettingsSearchOnEntry && !Ui()->MouseButtonClicked(0))
	{
		m_FocusSettingsSearchOnEntry = false;
		Ui()->SetActiveItem(&ModuleSearchInput);
		ModuleSearchInput.Activate(EInputPriority::UI);
		ModuleSearchInput.SelectAll();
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
			s_GlobalSearchFunctionCardLayout = ResolveFunctionCardLayoutState(GameClient()->m_CrossServerFollow.IsActive());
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
			if(std::any_of(vVisibleCards.begin(), vVisibleCards.end(), [](const SQmGlobalSearchCard &Card) { return str_startswith(Card.m_pStableId, "deck:controls-") != nullptr; }))
				CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ qm_card_catalog::QmCardRenderHook::PrepareControlsCards(this, MainView.w, ResultsReadOnly, StandardPrepare.m_pScrollRegion);
			CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ s_GlobalSearchFunctionCardLayout.m_BlockWordsRevision;
			CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ s_GlobalSearchFunctionCardLayout.m_KeywordRulesRevision;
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
	const auto BuildDefinitions = [this, UiScale, SmallSize, LineHeight, LineSpacing, Metrics, SearchMatchedGlobalCardCount, HasSearchQuery, ReadOnly = ResultsReadOnly, SearchCtx, pSearchResults, SearchAnswerCount, WikiMatchCount](std::vector<SSettingsCardDefinition> &vCards) {
		vCards.reserve(SearchMatchedGlobalCardCount + WikiMatchCount + 2);
		// 搜索输入卡片已脱离卡组，在 RenderCached 之前手动绘制并定位。
		if(SearchAnswerCount > 0)
		{
			if(!s_GlobalSearchAnswerCardState)
				s_GlobalSearchAnswerCardState = qm_card_catalog::CreateSearchAnswerCardState();
			SSettingsCardDefinition AnswerCard;
			qm_card_catalog::BuildSearchAnswerCard({Ui(), TextRender(), Input(), Storage(), Client(), &GameClient()->m_Tooltips}, pSearchResults->m_Answers, ReadOnly, Metrics, [this](const char *pQuestion) { m_GlobalCardSearchInput.Set(pQuestion); }, AnswerCard, s_GlobalSearchAnswerCardState);
			vCards.push_back(std::move(AnswerCard));
		}
		if(WikiMatchCount > 0)
		{
			const bool PreferChinese = str_find_nocase(g_Config.m_ClLanguagefile, "chinese") != nullptr;
			for(const auto &Match : pSearchResults->m_vWikiMatches)
			{
				SSettingsCardDefinition WikiCard;
				qm_card_catalog::BuildDdnetWikiSearchCard(SearchCtx, Match, PreferChinese, ReadOnly, Metrics, WikiCard);
				vCards.push_back(std::move(WikiCard));
			}
		}

		SSettingsCardDefinition EmptyCard;
		EmptyCard.m_Spec = {"deck:global-search-empty", Localize("Search"), qm_card_registry::ResolveLocalizedDescription("deck:global-search-results")};
		EmptyCard.m_RenderMeasured = [this, SmallSize, LineHeight](CUIRect &Content) {
			CSettingsContentLayoutFlow Flow(Content);
			Flow.Text("search-empty", Localize("No matching features found. Try other keywords"), 0, SmallSize, 0, {}, [this, SmallSize](const CUIRect &Row, const char *pText) {
				SLabelProperties Props;
				Props.m_MaxWidth = Row.w;
				Props.m_EnableWidthCheck = false;
				Ui()->DoLabel(&Row, pText, SmallSize, TEXTALIGN_ML, Props); }, LineHeight);
		};
		qm_settings_content::UseDeclaredContent(EmptyCard, Ui(), TextRender());
		EmptyCard.m_IsVisible = [HasSearchQuery, SearchMatchedGlobalCardCount, SearchAnswerCount, WikiMatchCount] {
			return HasSearchQuery && SearchMatchedGlobalCardCount == 0 && SearchAnswerCount == 0 && WikiMatchCount == 0;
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
				Definition.m_RenderMeasured = [this, Description = Card.m_Description, pStableId = Card.m_pStableId, pOpenButton, ReadOnly, LineHeight, LineSpacing, SmallSize, Metrics](CUIRect &Content) {
					CSettingsContentLayoutFlow Flow(Content);
					CUIRect Row;
					Flow.Text("search-description", Description.c_str(), 0, SmallSize, LineSpacing * 0.65f, {}, [this, SmallSize](const CUIRect &DescriptionRow, const char *pText) {
						SLabelProperties Props;
						Props.m_MaxWidth = DescriptionRow.w;
						Props.m_EnableWidthCheck = false;
						Ui()->DoLabel(&DescriptionRow, pText, SmallSize, TEXTALIGN_ML, Props); }, LineHeight);
					if(!Flow.Control("search-locate", LineHeight, Row))
						return;
					const char *pLabel = Localize("Locate");
					const CUIRect LocateButton = ResolveSettingsActionGroupLayout(Row, 1, Metrics, 0.0f).m_aButtons[0];
					if(LocateButton.w <= 0.0f)
						return;
					if(!ReadOnly && Ui()->DoButtonLogic(pOpenButton, 0, &LocateButton, BUTTONFLAG_LEFT))
					{
						s_pGlobalSearchLocateId = pStableId;
						return;
					}
					// 完整按钮组件：圆角底 + 居中文本，而非纯文本。
					ui_widget::DrawButtonSurface(ui_widget::ControlContext(Ui()), pOpenButton, LocateButton);
					Ui()->DoLabel(&LocateButton, pLabel, SmallSize, TEXTALIGN_MC);
				};
				qm_settings_content::UseDeclaredContent(Definition, Ui(), TextRender());
				vCards.push_back(std::move(Definition));
				continue;
			}
			CButtonContainer *pLocateButton = &s_GlobalSearchActionButtons[std::string("locate:") + Card.m_pStableId];
			Definition.m_LeadingHeaderActionWidth = TextRender()->TextWidth(SmallSize, Localize("Locate")) + 16.0f * UiScale;
			Definition.m_LeadingHeaderAction = [this, pStableId = Card.m_pStableId, pLocateButton, ReadOnly, UiScale, SmallSize, SearchCtx](const SSettingsCardFrame &Frame, bool) {
				if(ReadOnly)
					return;
				// 定位使用 Deck 预留的最左操作区，不再覆盖宽度或说明按钮。
				const char *pLabel = Localize("Locate");
				const CUIRect LocateButton = Frame.m_LeadingHeaderActionRect;
				if(LocateButton.w <= 0.0f || LocateButton.h <= 0.0f)
					return;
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

	const float HeroFieldHeight = qm_search_header::GlobalSearchFieldHeight(BodySize, UiScale, false);
	const float SubtitleWidth = qm_search_header::SubtitleWidth(Page.m_ContentViewport);
	const float SubtitleHeight = !HasSearchQuery && SubtitleWidth > 0.0f ?
					     TextRender()->TextBoundingBox(14.0f * UiScale, m_GlobalSearchHeaderSession.Text(), -1, SubtitleWidth).m_H + 8.0f * UiScale :
					     0.0f;
	const auto HeaderLayout = qm_search_header::Layout(Page.m_ContentViewport, HeroFieldHeight, UiScale, m_GlobalSearchHeaderSession.LogoIndex(), SubtitleHeight);
	const qm_search_header::SGlobalSearchLayout SearchLayout = qm_search_header::ResolveGlobalSearchLayout(
		Page.m_ContentViewport, BodySize, UiScale, HasSearchQuery, HeaderLayout.m_InputOffsetY);
	float SearchFieldY = SearchLayout.m_Field.y;
	float SearchFieldWidth = SearchLayout.m_Field.w;
	float SearchFieldHeight = SearchLayout.m_Field.h;
	CUiV2AnimationRuntime *pSearchAnimRuntime = ReadOnly ? nullptr : &GameClient()->UiRuntimeV2()->AnimRuntime();
	if(pSearchAnimRuntime != nullptr)
	{
		const uint64_t SearchFieldKey = BuildUiAnimNodeKey(str_quickhash("global-search"), str_quickhash("global-search-field"));
		SearchFieldY = ResolveUiAnimValue(*pSearchAnimRuntime, SearchFieldKey, EUiAnimProperty::POS_Y, SearchLayout.m_Field.y, Motion.m_ReflowDuration, EEasing::EASE_OUT);
		SearchFieldWidth = ResolveUiAnimValue(*pSearchAnimRuntime, SearchFieldKey, EUiAnimProperty::WIDTH, SearchLayout.m_Field.w, Motion.m_ReflowDuration, EEasing::EASE_OUT);
		SearchFieldHeight = ResolveUiAnimValue(*pSearchAnimRuntime, SearchFieldKey, EUiAnimProperty::HEIGHT, SearchLayout.m_Field.h, Motion.m_ReflowDuration, EEasing::EASE_OUT);
	}
	const CUIRect SearchFieldRect{
		Page.m_ContentViewport.x + (Page.m_ContentViewport.w - SearchFieldWidth) * 0.5f,
		SearchFieldY,
		SearchFieldWidth,
		SearchFieldHeight};
	if(!HasSearchQuery)
	{
		Ui()->ClipEnable(&Page.m_ContentViewport);
		try
		{
			const CUiScopedTextRenderState HeaderTextState(*TextRender());
			qm_search_header::Render(Ui(), Graphics(), TextRender(), HeaderLayout, m_GlobalSearchHeaderSession.Text(), UiScale, 0.0f);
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

	// 搜索结果占输入条上方的余下空间；输入条固定在底部，不再套设置卡片壳。
	if(HasSearchQuery && DefinitionsRevision && pSearchResults != nullptr)
	{
		SSettingsPageLayoutFrame DeckPage = Page;
		const CUIRect ResultsViewport = SearchLayout.m_ResultsViewport;
		DeckPage.m_ScrollViewport = ResultsViewport;
		DeckPage.m_UnreservedScrollViewport = ResultsViewport;
		DeckPage.m_ContentViewport = ResultsViewport;
		DeckPage.m_aColumns[0] = {ResultsViewport.x, ResultsViewport.y, std::max(0.0f, (ResultsViewport.w - DeckPage.m_CardGap) * 0.5f), ResultsViewport.h};
		DeckPage.m_aColumns[1] = {DeckPage.m_aColumns[0].x + DeckPage.m_aColumns[0].w + DeckPage.m_CardGap, ResultsViewport.y,
			std::max(0.0f, ResultsViewport.w - DeckPage.m_aColumns[0].w - DeckPage.m_CardGap), ResultsViewport.h};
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
		s_pGlobalSearchLocateId = nullptr;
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

	// 右下角吉祥物：只复用玩家皮肤，不做 Live2D 运行时。
	// 空态带 Tips 气泡；结果态缩一档停在输入条右侧，横向空间不足时让位隐藏。
	// 画在卡组之后，保证结果页里不会被最后一行卡片切掉头部。
	if(!QmSettingsMobilePlatform() && !Ui()->MeasurementOnly())
	{
		const CUIRect MascotRect = HasSearchQuery ?
						   qm_search_mascot::ResolveDockedLayout(Page.m_ContentViewport, SearchFieldRect, UiScale) :
						   qm_search_mascot::ResolveLayout(Page.m_ContentViewport, &SearchFieldRect, UiScale);
		if(MascotRect.w > 0.0f)
		{
			const vec2 MascotCenter = MascotRect.Center() + vec2(0.0f, -MascotRect.h * 0.12f);
			const vec2 MouseDelta = Ui()->MousePos() - MascotCenter;
			const float MouseDistance = length(MouseDelta);
			const bool NearCursor = MouseDistance < MascotRect.h * ui_token::global_search::MASCOT_LOOK_RADIUS_RATIO;
			vec2 LookDirection(1.0f, 0.0f);
			if(MouseDistance > 0.001f)
			{
				vec2 RawDirection = MouseDelta / MouseDistance;
				// Tee 的眼睛朝向按 x 符号镜像，必须保持面向右侧。
				RawDirection.x = std::max(RawDirection.x, 0.05f);
				LookDirection = normalize(RawDirection);
			}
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
			if(MascotPose.m_Draw)
			{
				CTeeRenderInfo MascotInfo;
				MascotInfo.Apply(GameClient()->m_Skins.Find(g_Config.m_ClPlayerSkin));
				Ui()->ClipEnable(&Page.m_ContentViewport);
				qm_search_mascot::Render(Ui(), RenderTools(), MascotInfo, MascotRect, MascotPose, LookDirection);
				Ui()->ClipDisable();
				// 空态气泡：随机 Tips，尾尖锚在 Tee 头顶，复用聊天皮肤的气泡几何。
				if(!HasSearchQuery)
				{
					const char *pTip = qm_search_mascot::TIPS[std::clamp(m_GlobalSearchTipIndex, 0, qm_search_mascot::NUM_TIPS - 1)];
					const float TipFontSize = SmallSize;
					const vec2 TipTextSize(TextRender()->TextWidth(TipFontSize, pTip), TextRender()->TextBoundingBox(TipFontSize, pTip).m_H);
					const auto BubbleStyle = qm_chat_bubble::EStyle::COMIC;
					const auto NaturalBubble = qm_chat_bubble::Layout(vec2(0.0f, 0.0f), TipTextSize, TipFontSize, 1.0f, BubbleStyle);
					const vec2 BubbleAnchor = qm_search_mascot::ResolveBubbleAnchor(Page.m_ContentViewport, MascotRect, NaturalBubble.m_Size, NaturalBubble.m_TailHeight, UiScale);
					const auto Bubble = qm_chat_bubble::Layout(BubbleAnchor, TipTextSize, TipFontSize, 1.0f, BubbleStyle);
					// 视口过矮时气泡会顶到空态搜索条：宁可不画气泡，也不让两层控件叠在一起。
					const CUIRect BubbleRect{Bubble.m_Position.x, Bubble.m_Position.y, Bubble.m_Size.x, Bubble.m_Size.y + Bubble.m_TailHeight};
					const float FieldGap = ui_token::global_search::MASCOT_FIELD_GAP * UiScale;
					const bool BubbleOverlapsField = BubbleRect.x < SearchFieldRect.x + SearchFieldRect.w &&
									 BubbleRect.x + BubbleRect.w > SearchFieldRect.x &&
									 BubbleRect.y < SearchFieldRect.y + SearchFieldRect.h + FieldGap &&
									 BubbleRect.y + BubbleRect.h > SearchFieldRect.y - FieldGap;
					const bool BubbleTooWide = Bubble.m_Size.x > ui_token::global_search::MASCOT_BUBBLE_MAX_WIDTH * std::max(UiScale, 0.1f);
					if(!BubbleOverlapsField && !BubbleTooWide)
					{
						const auto BubbleColors = qm_chat_bubble::Palette(BubbleStyle, true, ui_token::color::SURFACE_ELEVATED, ui_token::color::TEXT_PRIMARY, MascotPose.m_Alpha);
						qm_chat_bubble::Render(Graphics(), Bubble, BubbleColors);
						CTextCursor BubbleCursor;
						BubbleCursor.m_FontSize = TipFontSize;
						BubbleCursor.m_LineWidth = TipTextSize.x + 1.0f;
						BubbleCursor.m_Flags = TEXTFLAG_RENDER;
						BubbleCursor.SetPosition(Bubble.m_TextPosition);
						qm_chat_bubble::RenderText(TextRender(), BubbleCursor, pTip, BubbleColors.m_Text,
							TextRender()->DefaultTextOutlineColor().WithMultipliedAlpha(BubbleColors.m_Text.a));
					}
				}
			}
		}
	}

	if(SearchFieldRect.w <= 0.0f || SearchFieldRect.h <= 0.0f)
		return;
	IUiContext InputCtx = SettingsUiContext("settings_global_search_field", UiScale);
	if(ReadOnly)
	{
		InputCtx.m_pAnim = nullptr;
		InputCtx.m_pTree = nullptr;
	}
	const float SearchInputFontSize = BodySize * (HasSearchQuery ? ui_token::global_search::DOCKED_FONT_RATIO : ui_token::global_search::HERO_FONT_RATIO);
	// 空输入时聚焦与否都走同一条自绘提示路径，避免提示文本换字体/基线造成抖动。
	const bool ShowSuggestion = ModuleSearchInput.IsEmpty() && !Input()->HasComposition();
	ui_widget::SInputFieldOptions InputOptions;
	InputOptions.m_Mode = ui_widget::EInputFieldMode::SEARCH;
	InputOptions.m_Clearable = true;
	InputOptions.m_SearchHotkeyEnabled = SearchInputAvailable;
	InputOptions.m_FontSize = SearchInputFontSize;
	InputOptions.m_MinTextWidth = SearchInputFontSize * 2.0f;
	InputOptions.m_ShellRadius = ui_token::radius::PILL;
	// 推荐词统一由下面自绘，才能把「Tab」紧接在词后并保持两种状态同高。
	InputOptions.m_pPlaceholder = "";
	const CUiScopedMeasurement PrewarmInput(Ui(), PrewarmOnly && !Ui()->RenderOnly());
	const ui_widget::SInputFieldResult SearchInputResult = ui_widget::InputField(InputCtx, &ModuleSearchInput, SearchFieldRect, InputOptions);
	if(!ReadOnly && SearchInputResult.m_Cleared)
		qm_settings_reveal::Clear();

	if(ShowSuggestion)
	{
		const auto FieldLayout = ui_widget::ResolveInputFieldLayout(SearchFieldRect, true, true, UiScale, 0.0f, SearchInputFontSize, InputOptions.m_MinTextWidth);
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
		const float KeyWidth = std::max(TextRender()->TextWidth(SmallSize, "Tab") + KeyPad * 2.0f, ui_token::global_search::HINT_KEY_MIN_WIDTH * UiScale);
		const float KeyHeight = std::min(SearchFieldRect.h, SearchFieldRect.h * ui_token::global_search::HINT_KEY_HEIGHT_RATIO);
		const qm_search_header::SSearchHintLayout HintLayout = qm_search_header::ResolveSearchHintLayout(
			HintContent, SuggestionWidth, KeyWidth, ActionWidth, KeyHeight, UiScale);

		SLabelProperties SuggestionProps;
		SuggestionProps.m_MaxWidth = HintLayout.m_Suggestion.w;
		SuggestionProps.m_EllipsisAtEnd = true;
		SuggestionProps.SetColor(ui_token::color::TEXT_SECONDARY.WithAlpha(ui_token::global_search::SUGGESTION_ALPHA));
		Ui()->DoLabel(&HintLayout.m_Suggestion, pSuggestion, SearchInputFontSize, TEXTALIGN_ML, SuggestionProps);

		static CButtonContainer s_GlobalSearchHintKey;
		ui_widget::SButtonSurfaceOptions KeyOptions;
		KeyOptions.m_Role = EUiButtonRole::SECONDARY;
		KeyOptions.m_Radius = ui_token::radius::TIGHT;
		KeyOptions.m_BorderWidth = ui_token::feedback::ICON_BORDER_WIDTH;
		KeyOptions.m_HoveredOverride = false;
		const ColorRGBA KeyFill = ui_widget::DrawButtonSurface(InputCtx, &s_GlobalSearchHintKey, HintLayout.m_Key, KeyOptions);
		CUiScopedSurfaceText KeyText(TextRender(), KeyFill);
		Ui()->DoLabel(&HintLayout.m_Key, "Tab", SmallSize, TEXTALIGN_MC);
		SLabelProperties ActionProps;
		ActionProps.m_MaxWidth = HintLayout.m_Action.w;
		ActionProps.m_EllipsisAtEnd = true;
		ActionProps.SetColor(ui_token::color::TEXT_SECONDARY.WithAlpha(ui_token::global_search::HINT_ALPHA));
		Ui()->DoLabel(&HintLayout.m_Action, pAction, HintTextSize, TEXTALIGN_ML, ActionProps);
	}
}

void CMenus::ReleaseQmClientSettingsSearchInput()
{
	ReleaseSettingsSearchInput(Ui(), &m_GlobalCardSearchInput);
	m_GlobalSearchHeaderSession.Leave();
	// 离页和关闭菜单只释放输入焦点，查询及匹配缓存保留到用户清空或重启。
	m_FocusSettingsSearchOnEntry = g_Config.m_UiSettingsPage == SETTINGS_SEARCH;
}
