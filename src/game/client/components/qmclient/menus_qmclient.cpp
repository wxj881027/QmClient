#include "menus_qmclient_internal.h"

#include <base/perf_timer.h>
#include <base/str.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <game/client/QmUi/QmScroll.h>
#include <game/client/QmUi/SecondaryPanel.h>
#include <game/client/QmUi/SettingsCardCollapseState.h>
#include <game/client/QmUi/UiDogfood.h>
#include <game/client/QmUi/UiNavigation.h>
#include <game/client/QmUi/cards/QmCardMeasureRevision.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/gameclient.h>
#include <game/client/ui_scrollregion.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <iterator>
#include <vector>

using namespace qm_settings_menu;

namespace
{
	bool PerfDebugEnabled()
	{
		return g_Config.m_QmPerfEnabled;
	}

	void LogQmPerfStage(IClient *pClient, const char *pStage, double DurationMs, bool Force = false, const char *pExtra = nullptr)
	{
		if(!PerfDebugEnabled())
			return;
		QmPerfLogStage("perf/qmclient", pStage, DurationMs, Force, pClient, nullptr, nullptr, pExtra);
	}

}

void CMenus::RenderSettingsQmClient(CUIRect MainView, bool PrewarmOnly)
{
	// 文本计划收集等 RenderOnly 场景也要保证绑定缓存可用（幂等）。
	EnsureSettingsBindCache();

	RenderSettingsQmClientContent(MainView, PrewarmOnly);
}

void CMenus::RenderSettingsQmClientContent(CUIRect MainView, bool PrewarmOnly)
{
	// feat-003 dogfood: when dbg_qm_ui_dogfood is on, take over the QmClient
	// settings panel and render the widget gallery. First visible verification
	// of feat-002 (animation runtime) + feat-003 (tokens + 11 widgets).
	if(g_Config.m_DbgQmUiDogfood != 0)
	{
		if(PrewarmOnly)
			return;

		IUiContext Ctx;
		Ctx.m_pUi = Ui();
		Ctx.m_pMenus = this;
		Ctx.m_pTextRender = TextRender();
		Ctx.m_pTooltips = &GameClient()->m_Tooltips;
		Ctx.m_pAnim = PrewarmOnly ? nullptr : &GameClient()->UiRuntimeV2()->AnimRuntime();
		Ctx.m_pTree = PrewarmOnly ? nullptr : &GameClient()->UiRuntimeV2()->Tree();
		Ctx.m_ScopeHash = MakeUiScopeHash("qm_ui_dogfood");
		Ctx.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();
		RenderQmUiDogfood(Ctx, MainView);
		return;
	}

	const bool ReadOnly = PrewarmOnly || Ui()->RenderOnly();
	const float UiScale = ResolveSettingsContentMetrics(MainView.w).m_UiScale;
	const SSettingsSubTabLayoutFrame SubTabs = ResolveSettingsSubTabLayout(MainView, UiScale);
	constexpr int NumTabs = NUMBER_OF_QMCLIENT_SETTINGS_TABS;
	const float TabWidth = SubTabs.m_TabBarRect.w / NumTabs;
	CUIRect aTabSlots[NumTabs];
	CUIRect Remaining = SubTabs.m_TabBarRect;
	for(CUIRect &Slot : aTabSlots)
		Remaining.VSplitLeft(TabWidth, &Slot, &Remaining);

	CPerfTimer StageTimer;
	const int PreviousTab = m_QmClientSettingsTab;
	const int ActiveTab = PreviousTab >= 0 && PreviousTab < NumTabs ? PreviousTab : QMCLIENT_SETTINGS_TAB_VISUAL;
	const int SelectedTab = ui_widget::CapsuleTabBar(TabBarUiContext(), MakeUiScopeHash("settings_qmclient_tabs_capsule"), aTabSlots, NumTabs, ActiveTab, SettingsCapsuleTabBarStyle());
	const int Tab = !ReadOnly && SelectedTab >= 0 ? SelectedTab : ActiveTab;
	if(!ReadOnly)
		m_QmClientSettingsTab = Tab;

	static CButtonContainer s_aTabButtons[NumTabs];
	const char *const apLabels[] = {
		Localize("Visuals"),
		Localize("HUD"),
		Localize("Gameplay", "Settings tab"),
		Localize("Social", "Settings tab"),
		Localize("Tools"),
	};
	static_assert(std::size(apLabels) == NumTabs);
	for(int Index = 0; Index < NumTabs; ++Index)
		DoButton_MenuTab(&s_aTabButtons[Index], apLabels[Index], Tab == Index, &aTabSlots[Index], IGraphics::CORNER_ALL, nullptr, nullptr, nullptr, nullptr, 4.0f, nullptr, nullptr, ui_token::settings::TAB_FONT_SIZE * UiScale, true);
	char aExtra[96];
	str_format(aExtra, sizeof(aExtra), "tab=%s", ms_apQmClientSettingsTabKeys[Tab]);
	LogQmPerfStage(Client(), "tabbar", StageTimer.ElapsedMs(), false, aExtra);

	static int s_PrevQmTab = -1;
	if(!ReadOnly && Tab != s_PrevQmTab)
	{
		if(s_PrevQmTab >= 0 && PerfDebugEnabled())
		{
			char aPayload[128];
			str_format(aPayload, sizeof(aPayload), "event=tab_switch from=%s to=%s", ms_apQmClientSettingsTabKeys[s_PrevQmTab], ms_apQmClientSettingsTabKeys[Tab]);
			QmPerfLogPayload("perf/qmclient", aPayload, Client(), CurrentQmUiPerfPage());
		}
		s_PrevQmTab = Tab;
	}
	RenderSettingsCatalogPage(SubTabs.m_ContentRect, ms_apQmClientSettingsTabKeys[Tab], ReadOnly);
}
