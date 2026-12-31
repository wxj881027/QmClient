#include "QmCardCatalog.h"
#include "QmCardCatalogTClientInternal.h"
#include "QmCardMeasureRevision.h"

#include <base/perf_timer.h>
#include <base/str.h>

#include <engine/shared/config.h>

#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/QmModuleLayoutAdapter.h>
#include <game/client/QmUi/QmScroll.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/menus_qmclient_internal.h>
#include <game/client/gameclient.h>
#include <game/client/ui_scrollregion.h>

#include <array>
#include <map>
#include <optional>
#include <string>
#include <utility>

namespace qm_card_catalog
{

	uint64_t QmCardRenderHook::PrepareStandardCardFamily(const SQmCardBuildContext &Ctx, int Family, std::vector<SSettingsCardDefinition> *pCards)
	{
		if(Ctx.m_pMenus == nullptr)
			return 0;
		switch(Family)
		{
		case 0: return Ctx.m_pMenus->BuildPlayerSettingsCards(Ctx, pCards);
		case 1:
		// 图像页「视觉效果」子页签与显示类卡片共用同一个构建器。
		case 12: return Ctx.m_pMenus->BuildGraphicsSettingsCards(Ctx, pCards);
		case 2: return Ctx.m_pMenus->BuildSoundSettingsCards(Ctx, pCards);
		case 3: return Ctx.m_pMenus->BuildDDNetSettingsCards(Ctx, pCards);
		case 10: return Ctx.m_pMenus->BuildTee7SettingsCards(Ctx, pCards);
		// DDNet 页「网络补偿」子页签与常规子页签共用同一个 DDNet 卡片构建器，
		// 由 BuildStandardCard 按 stableId 取走本卡。
		case 11: return Ctx.m_pMenus->BuildDDNetSettingsCards(Ctx, pCards);
		default:
			if(Family >= 4 && Family < (int)10)
				return Ctx.m_pMenus->BuildAppearanceSettingsCards(Ctx, pCards, Family - 4);
			return 0;
		}
	}

	uint64_t QmCardRenderHook::PrepareStandardCards(const SQmCardBuildContext &Ctx, const std::vector<const char *> &vStableIds)
	{
		std::array<bool, STANDARD_FAMILY_COUNT> aPrepared{};
		uint64_t Revision = 0;
		for(const char *pStableId : vStableIds)
		{
			const int Family = StandardCardFamily(pStableId);
			if(Family < 0 || aPrepared[Family])
				continue;
			aPrepared[Family] = true;
			Revision = Revision * 1099511628211ULL ^ PrepareStandardCardFamily(Ctx, Family, nullptr);
		}
		return Revision;
	}

	bool CCardBuildBatch::BuildStandardCard(int Family, const char *pStableId, SSettingsCardDefinition &Out)
	{
		auto &Prepared = m_aFamilies[Family];
		const auto Take = [&]() {
			for(auto &Card : Prepared->m_vDefinitions)
			{
				if(!Card.m_Spec.m_pStableId || str_comp(Card.m_Spec.m_pStableId, pStableId) != 0)
					continue;
				const char *pOriginalId = std::exchange(Card.m_Spec.m_pStableId, nullptr);
				Out = std::move(Card);
				Out.m_Spec.m_pStableId = pOriginalId;
				if(!Out.m_ResolveContentLayout)
					Out.m_MeasureRevision = Out.m_MeasureRevision * 1099511628211ULL ^ Prepared->m_Revision;
				return true;
			}
			return false;
		};
		if(Prepared && Take())
			return true;
		// 同一 ID 再次出现时仍需独立的闭包和输入身份，重新构建该组。
		auto &Group = Prepared.emplace();
		Group.m_Revision = QmCardRenderHook::PrepareStandardCardFamily(m_Ctx, Family, &Group.m_vDefinitions);
		return Take();
	}
}

void CMenus::RenderSettingsCatalogPage(CUIRect MainView, const char *pTab, bool PrewarmOnly)
{
	// 页面内部耗时拆分：入口、卡片准备、卡片渲染三段，打开页面慢时能指出具体哪段。
	const auto QmPageMs = [] { return time_get() * 1000.0 / (double)time_freq(); };
	const double QmEntryMs = QmPageMs();
	const bool ReadOnly = PrewarmOnly || Ui()->RenderOnly();
	if(m_SettingsTextContextPage >= 0)
	{
		m_SettingsTextContextTab = SettingsTextPlanVisibleContext(false)[2];
		m_SettingsTextContextSubtab = m_SettingsTextContextTab;
	}
	std::optional<qm_tclient_cards::CUiRenderOnlyGuard> ReadOnlyGuard;
	if(ReadOnly && !Ui()->RenderOnly())
		ReadOnlyGuard.emplace(Ui());
	static std::map<std::string, CScrollRegion> s_ScrollRegions;
	CScrollRegion *pScroll = Ui()->MeasurementOnly() ? nullptr : &s_ScrollRegions[pTab];
	qm_card_catalog::SQmCardBuildContext Ctx;
	Ctx.m_pMenus = this;
	Ctx.m_ReadOnly = ReadOnly;
	Ctx.m_Metrics = ResolveSettingsContentMetrics(MainView.w);
	Ctx.m_Page = SettingsPageLayout(MainView, Ctx.m_Metrics.m_UiScale);
	m_SettingsPopupViewport = Ctx.m_Page.m_ScrollViewport;
	Ctx.m_LabelWidth = ResolveSettingsCardLabelWidth(Ctx.m_Page.m_TwoColumns ? Ctx.m_Page.m_aColumns[0].w : Ctx.m_Page.m_ContentViewport.w, Ctx.m_Metrics);
	Ctx.m_UiContext = SettingsUiContext(pTab, Ctx.m_Metrics.m_UiScale);
	if(ReadOnly)
	{
		Ctx.m_UiContext.m_pAnim = nullptr;
		Ctx.m_UiContext.m_pTree = nullptr;
	}
	Ctx.m_pScrollRegion = pScroll;
	const auto &vIds = qm_card_catalog::CatalogPageStableIds(pTab);
	const double QmPrepareStartMs = QmPageMs();
	const auto CardStyle = QmSettingsCardStyle(Ctx.m_Metrics.m_UiScale);
	Ctx.m_Padding = CardStyle.m_Padding;
	Ctx.m_CornerRadius = CardStyle.m_CornerRadius;
	const auto FunctionLayout = qm_settings_menu::ResolveFunctionCardLayoutState(*GameClient(), str_comp(pTab, "qm-social") == 0);
	uint64_t ContentRevision = qm_card_catalog::QmCardRenderHook::PrepareStandardCards(Ctx, vIds);
	ContentRevision = ContentRevision * 1099511628211ULL ^ qm_card_catalog::QmCardRenderHook::PrepareTClientCards(Ctx, vIds);
	for(const char *pId : vIds)
	{
		qm_module::EQmModuleId ModuleId;
		if(str_startswith(pId, "qm:") != nullptr && qm_module::QmModuleIdFromStableId(pId, &ModuleId))
			ContentRevision = ContentRevision * 1099511628211ULL ^ qm_card_catalog::MeasureModuleCardRevision(ModuleId, FunctionLayout);
	}
	const double QmPrepareMs = QmPageMs() - QmPrepareStartMs;
	const uint64_t Revision = ResolveSettingsCardDefinitionsRevision(m_SettingsCardDeckDisplayCycle, m_MenuTextPoolGeneration, MainView.w, ContentRevision);
	const auto BuildDefinitions = [Ctx, &vIds](std::vector<SSettingsCardDefinition> &vCards) {
		qm_card_catalog::BuildCards(Ctx, vIds, vCards);
	};
	if(!ReadOnly && !m_SettingsCardFocusStableId.empty())
	{
		m_SettingsCardDeck.RequestReveal(m_SettingsCardFocusStableId.c_str());
		m_SettingsCardFocusStableId.clear();
	}
	const auto ScrollPolicy = QmResolveScrollPolicy({EQmScrollProfile::SETTINGS_OUTER}, Ctx.m_Metrics.m_UiScale, 0.0f);
	const CScrollRegionParams ScrollParams = QmScrollRegionParamsFromPolicy(ScrollPolicy);
	SSettingsCardDeckInput InputState;
	InputState.m_AllowHeaderDrag = !ReadOnly;
	InputState.m_pScrollParams = Ui()->MeasurementOnly() ? nullptr : &ScrollParams;
	if(!ReadOnly)
	{
		InputState.m_MouseX = Ui()->MouseX();
		InputState.m_MouseY = Ui()->MouseY();
		InputState.m_MousePressed = Ui()->MouseButtonClicked(0);
		InputState.m_MouseDown = Ui()->MouseButton(0);
		InputState.m_MouseReleased = !InputState.m_MouseDown && Ui()->LastMouseButton(0);
		InputState.m_CtrlPressed = Input()->ModifierIsPressed();
		InputState.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();
		InputState.m_pScrollParams = &ScrollParams;
	}
	const uint64_t MeasurementEnvironmentRevision = ResolveSettingsCardDefinitionsRevision(m_SettingsCardDeckDisplayCycle, m_MenuTextPoolGeneration, MainView.w, 0);
	qm_card_catalog::ResetCardBuildTimings();
	const double CatalogRenderStart = time_get() * 1000.0 / (double)time_freq();
	SSettingsCardDeckVisualOptions VisualOptions = SettingsCardDeckVisualOptions();
	if(str_comp(pTab, "graphics-visual") == 0)
		VisualOptions.m_LeadingFullWidthCards = 1;
	const auto Result = SettingsCardDeckForRenderPass().RenderCached(Ctx.m_UiContext, Ctx.m_Page, pTab, Revision, BuildDefinitions, SettingsCardOrderModelForRenderPass(), pScroll, InputState, SettingsCardMotionSpec(), VisualOptions, MeasurementEnvironmentRevision);
	qm_card_catalog::LogCardBuildTimings(pTab);
	{
		const double Now = QmPageMs();
		const double Total = Now - QmEntryMs;
		if(Total > 30.0 || PrewarmOnly || str_comp(pTab, "graphics") == 0 || str_comp(pTab, "graphics-visual") == 0)
			dbg_msg("perf/page", "page=%s prewarm=%d total=%.1fms prepare=%.1fms deck=%.1fms renderonly=%d measure=%d", pTab, PrewarmOnly ? 1 : 0,
				Total, QmPrepareMs, Now - CatalogRenderStart, Ui()->RenderOnly() ? 1 : 0, Ui()->MeasurementOnly() ? 1 : 0);
	}
	if(!ReadOnly && Result.m_OrderChanged)
		SaveSettingsCardOrderModel();
}
