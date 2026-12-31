#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_ONBOARDING_SEARCH_BRIDGE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_ONBOARDING_SEARCH_BRIDGE_H

// 设置搜索导览与搜索页之间的轻量交互桥：
// 搜索页记录首个「定位」按钮锚点，导览点击后请求搜索页执行一次定位跳转。
namespace qm_onboarding
{
	struct SSearchBridge
	{
		bool m_LocateAnchorCaptured = false;
		bool m_LocateRequested = false;
	};

	inline SSearchBridge &SearchBridge()
	{
		static SSearchBridge State;
		return State;
	}
} // namespace qm_onboarding

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_ONBOARDING_SEARCH_BRIDGE_H
