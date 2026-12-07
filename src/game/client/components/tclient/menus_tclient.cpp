#include "menus_tclient_internal.h"

#include <base/perf_timer.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <game/client/QmUi/QmLocalizedLabels.h>
#include <game/client/QmUi/UiNavigation.h>
#include <game/client/components/menus.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

using namespace qm_tclient_cards;
using namespace qm_tclient_menu;

void CMenus::RenderSettingsTClient(CUIRect MainView, bool PrewarmOnly)
{
	const bool ReadOnly = PrewarmOnly || Ui()->RenderOnly();
	if(!ReadOnly)
		EnsureSettingsBindCache();

	const SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(MainView.w);
	const CTClientCardMetricsScope PageMetrics(Metrics);
	CPerfTimer RenderTimer;
	if(!ReadOnly)
		AdvancePreviewTime(Client()->RenderFrameTime());

	CUIRect TabBar;
	const int ActiveTab = ResolveTClientSettingsTab(m_TClientSettingsTab);

	MainView = TClientSettingsContentView(MainView, &TabBar);
	const float TabWidth = TabBar.w / (float)NUMBER_OF_TCLIENT_TABS;
	static CButtonContainer s_aPageTabs[NUMBER_OF_TCLIENT_TABS] = {};
	// 页签文字缓存自有副本：语言文件每次加载都会重建字符串堆，A→B→A 快速切换时
	// 仅比较文件名会留下指向旧堆的指针，表现为页签乱码。
	static CQmLocalizedLabelCache s_TClientTabNames;
	const bool TabNamesRefreshed = s_TClientTabNames.Refresh(g_Config.m_ClLanguagefile,
		{
			Localizable("Bind Menus"),
			Localizable("War List"),
			Localizable("Chat Binds"),
			Localizable("Status Bar"),
		});
	if(TabNamesRefreshed && !ReadOnly)
	{
		InvalidateTClientSettingsRuntimeCacheSections(ESettingsCacheDirtyReason::LANGUAGE);
	}

	CUIRect aTabSlots[NUMBER_OF_TCLIENT_TABS];
	CUIRect Remaining = TabBar;
	for(CUIRect &Slot : aTabSlots)
		Remaining.VSplitLeft(TabWidth, &Slot, &Remaining);
	const int SelectedTab = ui_widget::CapsuleTabBar(TabBarUiContext(), MakeUiScopeHash("settings_tclient_tabs_capsule"), aTabSlots, NUMBER_OF_TCLIENT_TABS, ActiveTab, SettingsCapsuleTabBarStyle());
	const int Tab = !ReadOnly && SelectedTab >= 0 ? SelectedTab : ActiveTab;
	if(!ReadOnly)
		m_TClientSettingsTab = Tab;
	for(int Index = 0; Index < NUMBER_OF_TCLIENT_TABS; ++Index)
		DoButton_MenuTab(&s_aPageTabs[Index], s_TClientTabNames.Get(Index), Tab == Index, &aTabSlots[Index], IGraphics::CORNER_ALL, nullptr, nullptr, nullptr, nullptr, 4.0f, nullptr, nullptr, ui_token::settings::TAB_FONT_SIZE * Metrics.m_UiScale, true);

	CUIRect ContentView = MainView;
	// 子 Tab 的入场由设置 Card Deck 统一处理，避免和页面级位移动效叠加。
	const bool TransitionActive = false;

	{
		CPerfTimer StageTimer;
		switch(Tab)
		{
		case TCLIENT_TAB_BINDWHEEL: RenderSettingsTClientBindWheel(ContentView, ReadOnly); break;
		case TCLIENT_TAB_WARLIST: RenderSettingsTClientWarList(ContentView, ReadOnly); break;
		case TCLIENT_TAB_BINDCHAT: RenderSettingsTClientChatBinds(ContentView, ReadOnly); break;
		case TCLIENT_TAB_STATUSBAR: RenderSettingsTClientStatusBar(ContentView, ReadOnly); break;
		}
		char aExtra[96];
		str_format(aExtra, sizeof(aExtra), "tab=%d transition=%d", Tab, TransitionActive ? 1 : 0);
		LogTClientPerfStageEx("tclient_tab", nullptr, ETClientSettingsPerfStage::TAB_SHELL, StageTimer.ElapsedMs(), TransitionActive, aExtra);
		const char *pTabShellStage = nullptr;
		switch(Tab)
		{
		case TCLIENT_TAB_BINDCHAT: pTabShellStage = "tclient_tab_3_shell"; break;
		case TCLIENT_TAB_STATUSBAR: pTabShellStage = "tclient_tab_4_shell"; break;
		default: break;
		}
		if(pTabShellStage != nullptr)
			LogTClientPerfStage(pTabShellStage, StageTimer.ElapsedMs(), TransitionActive, aExtra);
		LogTClientPerfStage("tclient_tab_content", StageTimer.ElapsedMs(), TransitionActive, aExtra);
	}

	char aExtra[96];
	str_format(aExtra, sizeof(aExtra), "tab=%d transition=%d", Tab, TransitionActive ? 1 : 0);
	LogTClientPerfStage("tclient_page_total", RenderTimer.ElapsedMs(), false, aExtra);
	if(!ReadOnly)
	{
		m_SettingsRuntimeMetadata.m_LastTClientTab = Tab;
		m_SettingsRuntimeMetadata.m_Valid = true;
	}
}

void CMenus::RenderSettingsTClientBindWheel(CUIRect MainView, bool PrewarmOnly)
{
	RenderSettingsCatalogPage(MainView, "tclient-bind-wheel", PrewarmOnly);
}

void CMenus::RenderSettingsTClientChatBinds(CUIRect MainView, bool PrewarmOnly)
{
	RenderSettingsCatalogPage(MainView, "tclient-chat-binds", PrewarmOnly);
}

void CMenus::RenderSettingsTClientWarList(CUIRect MainView, bool PrewarmOnly)
{
	RenderSettingsCatalogPage(MainView, "tclient-warlist", PrewarmOnly);
}

void CMenus::RenderSettingsTClientStatusBar(CUIRect MainView, bool PrewarmOnly)
{
	RenderSettingsCatalogPage(MainView, "tclient-status-bar", PrewarmOnly);
}

void CMenus::RenderSettingsTClientProfiles(CUIRect MainView, bool PrewarmOnly)
{
	RenderSettingsCatalogPage(MainView, "tclient-profiles", PrewarmOnly);
}
