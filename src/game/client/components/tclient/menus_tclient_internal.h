#ifndef GAME_CLIENT_COMPONENTS_TCLIENT_MENUS_TCLIENT_INTERNAL_H
#define GAME_CLIENT_COMPONENTS_TCLIENT_MENUS_TCLIENT_INTERNAL_H

#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/cards/QmCardCatalogTClientInternal.h>

namespace qm_tclient_menu
{
	inline constexpr int ResolveTClientSettingsTab(int Tab)
	{
		return Tab >= 0 && Tab < qm_tclient_cards::NUMBER_OF_TCLIENT_TABS ? Tab : qm_tclient_cards::TCLIENT_TAB_BINDWHEEL;
	}

	inline constexpr int TClientTabFromSession(int Tab)
	{
		// 会话缓存中的工具页仍使用旧索引 1–4，已移除的 0 回到绑定菜单。
		return Tab > 0 ? ResolveTClientSettingsTab(Tab - 1) : qm_tclient_cards::TCLIENT_TAB_BINDWHEEL;
	}

	inline constexpr int TClientTabToSession(int Tab)
	{
		return ResolveTClientSettingsTab(Tab) + 1;
	}

	// 保留旧视觉、HUD 和功能页的会话编号，3、4 留给旧贡献者页和配置页。
	inline constexpr int LEGACY_QM_CONFIGS_TAB = 4;
	inline constexpr int QmClientTabToSession(int Tab)
	{
		constexpr int aSessionTabs[] = {0, 2, 1, 5, 6};
		static_assert(std::size(aSessionTabs) == CMenus::NUMBER_OF_QMCLIENT_SETTINGS_TABS);
		return Tab >= 0 && Tab < CMenus::NUMBER_OF_QMCLIENT_SETTINGS_TABS ? aSessionTabs[Tab] : aSessionTabs[CMenus::QMCLIENT_SETTINGS_TAB_VISUAL];
	}

	inline constexpr int QmClientTabFromSession(int Tab)
	{
		for(int Index = 0; Index < CMenus::NUMBER_OF_QMCLIENT_SETTINGS_TABS; ++Index)
			if(QmClientTabToSession(Index) == Tab)
				return Index;
		return CMenus::QMCLIENT_SETTINGS_TAB_VISUAL;
	}

	inline CUIRect TClientSettingsContentView(CUIRect MainView, CUIRect *pTabBar = nullptr)
	{
		const SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(MainView.w);
		const SSettingsSubTabLayoutFrame SubTabs = ResolveSettingsSubTabLayout(MainView, Metrics.m_UiScale);
		if(pTabBar != nullptr)
			*pTabBar = SubTabs.m_TabBarRect;
		return SubTabs.m_ContentRect;
	}

	// 设置页推进开发者 Tee 预览时间；绘制和预热沿用同一份进程内状态。
	void AdvancePreviewTime(float FrameTime);
}

#endif
