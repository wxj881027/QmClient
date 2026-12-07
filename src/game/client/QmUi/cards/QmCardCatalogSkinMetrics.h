#ifndef GAME_CLIENT_QMUI_CARDS_QMCARDCATALOGSKINMETRICS_H
#define GAME_CLIENT_QMUI_CARDS_QMCARDCATALOGSKINMETRICS_H

#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiTokens.h>

inline float ResolveQmVisualSkinTransitionHeight(const SSettingsContentMetrics &Metrics, const bool Enabled)
{
	// 偷皮和动画开关始终可见，五行高级参数仅在开启动画时显示。
	return (2.0f + (Enabled ? 5.0f : 0.0f)) * Metrics.m_RowStep;
}

struct SSettingsTeeDrownPreviewLayout
{
	CUIRect m_Inner;
	CUIRect m_Floor;
	CUIRect m_Freeze;
	float m_TileSize = 0.0f;
	float m_TeeSize = 0.0f;
	vec2 m_TeeBase = vec2(0.0f, 0.0f);
};

inline SSettingsTeeDrownPreviewLayout ResolveSettingsTeeDrownPreviewLayout(const CUIRect &View, const SSettingsContentMetrics &Metrics)
{
	SSettingsTeeDrownPreviewLayout Layout;
	Layout.m_Inner = View;
	if(Layout.m_Inner.w <= 0.0f || Layout.m_Inner.h <= 0.0f)
		return Layout;

	Layout.m_TileSize = std::max(1.0f, std::round(ui_token::tee_preview::TILE_SIZE * Metrics.m_UiScale));
	const float FloorHeight = std::min(Layout.m_Inner.h, Layout.m_TileSize * ui_token::tee_preview::FLOOR_ROWS);
	Layout.m_Floor = {Layout.m_Inner.x, Layout.m_Inner.y + Layout.m_Inner.h - FloorHeight, Layout.m_Inner.w, FloorHeight};
	Layout.m_Freeze = {Layout.m_Inner.x, Layout.m_Inner.y, Layout.m_Inner.w, Layout.m_Floor.y - Layout.m_Inner.y};
	if(Layout.m_Floor.h <= 0.0f)
		return Layout;

	Layout.m_TeeSize = std::min(Layout.m_TileSize * ui_token::tee_preview::TEE_HEIGHT_TILES, Layout.m_Freeze.h);
	Layout.m_TeeBase = vec2(Layout.m_Inner.x + Layout.m_Inner.w * 0.5f, Layout.m_Floor.y);
	return Layout;
}

#endif // GAME_CLIENT_QMUI_CARDS_QMCARDCATALOGSKINMETRICS_H
