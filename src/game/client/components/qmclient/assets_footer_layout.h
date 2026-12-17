#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_ASSETS_FOOTER_LAYOUT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_ASSETS_FOOTER_LAYOUT_H

#include <game/client/QmUi/UiTokens.h>

#include <algorithm>

// 资源页底部搜索框宽度：搜索、排序下拉、方向按钮与工具按钮始终单行，
// 空间不足时只压缩搜索框到最低档，不换行也不把搜索拉满整行。
inline float AssetsFooterSearchWidth(
	float MainWidth,
	float ToolbarWidth,
	float ToolbarGap,
	float SortControlsWidth,
	float SortGap)
{
	const float Available = MainWidth - ToolbarWidth - ToolbarGap - SortControlsWidth - SortGap;
	return std::clamp(Available,
		ui_token::assets_card::FOOTER_SEARCH_MIN_WIDTH,
		ui_token::assets_card::FOOTER_SEARCH_MAX_WIDTH);
}

#endif
