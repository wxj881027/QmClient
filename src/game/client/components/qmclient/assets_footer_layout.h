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

// 工具栏按钮总宽度（按钮之间已计入 ToolbarGap）。
inline float AssetsFooterToolbarWidth(const float *pButtonWidths, int ButtonCount, float ToolbarGap)
{
	float Width = 0.0f;
	for(int Index = 0; Index < ButtonCount; ++Index)
	{
		if(Index > 0)
			Width += ToolbarGap;
		Width += std::max(0.0f, pButtonWidths[Index]);
	}
	return Width;
}

// 工具栏按钮在给定宽度内按顺序换行时需要占用的行数。
// 单个按钮超过可用宽度时按可用宽度夹取，极端窄窗口也不会越出面板。
inline int AssetsFooterToolbarRowCount(const float *pButtonWidths, int ButtonCount, float AvailableWidth, float ToolbarGap)
{
	if(ButtonCount <= 0)
		return 0;
	const float Available = std::max(0.0f, AvailableWidth);
	int Rows = 1;
	float RowWidth = 0.0f;
	for(int Index = 0; Index < ButtonCount; ++Index)
	{
		const float ButtonWidth = std::clamp(pButtonWidths[Index], 0.0f, Available);
		if(RowWidth > 0.0f && RowWidth + ToolbarGap + ButtonWidth > Available + 0.001f)
		{
			Rows++;
			RowWidth = ButtonWidth;
		}
		else
		{
			if(RowWidth > 0.0f)
				RowWidth += ToolbarGap;
			RowWidth += ButtonWidth;
		}
	}
	return Rows;
}

struct SAssetsFooterLayout
{
	float m_SearchWidth = 0.0f;
	float m_LeftClusterWidth = 0.0f;
	float m_ToolbarWidth = 0.0f;
	// true：搜索/排序与工具栏同排（宽屏原布局）；false：工具栏另起行并按宽度换行。
	bool m_ToolbarInline = true;
	int m_ToolbarRows = 0;
	float m_RowHeight = 0.0f;
	float m_RowGap = 0.0f;
	float m_FooterHeight = 0.0f;
};

// 资源页底部布局求解：优先保持单行；单行放不下时搜索/排序独占首行，
// 工具栏在下方按整行宽度从左到右换行，底部高度随行数增长，列表区域同步让出空间。
inline SAssetsFooterLayout ResolveAssetsFooterLayout(
	float MainWidth,
	const float *pToolbarButtonWidths,
	int ToolbarButtonCount,
	float ToolbarGap,
	float SortControlsWidth,
	float SortGap,
	float RowHeight,
	float RowGap)
{
	SAssetsFooterLayout Layout;
	Layout.m_RowHeight = std::max(0.0f, RowHeight);
	Layout.m_RowGap = std::max(0.0f, RowGap);
	Layout.m_ToolbarWidth = AssetsFooterToolbarWidth(pToolbarButtonWidths, ToolbarButtonCount, ToolbarGap);

	// 搜索/排序簇本身不能越界：极窄宽度下允许搜索框低于常规最小档。
	const float MaxSearchWidth = std::max(0.0f, MainWidth - SortGap - SortControlsWidth);
	const float InlineSearchWidth = AssetsFooterSearchWidth(MainWidth, Layout.m_ToolbarWidth, ToolbarGap, SortControlsWidth, SortGap);
	const float InlineLeftClusterWidth = std::min(InlineSearchWidth, MaxSearchWidth) + SortGap + SortControlsWidth;
	const float InlineToolbarAreaWidth = std::max(0.0f, MainWidth - InlineLeftClusterWidth - ToolbarGap);
	const bool FitsInline = Layout.m_ToolbarWidth <= InlineToolbarAreaWidth + 0.001f;

	if(FitsInline)
	{
		Layout.m_SearchWidth = std::min(InlineSearchWidth, MaxSearchWidth);
		Layout.m_LeftClusterWidth = InlineLeftClusterWidth;
		Layout.m_ToolbarInline = true;
		Layout.m_ToolbarRows = ToolbarButtonCount > 0 ? 1 : 0;
		Layout.m_FooterHeight = Layout.m_RowHeight;
		return Layout;
	}

	// 换行后搜索框不再与工具按钮抢同一行，可用回常规上限。
	Layout.m_SearchWidth = std::clamp(MaxSearchWidth,
		ui_token::assets_card::FOOTER_SEARCH_MIN_WIDTH,
		ui_token::assets_card::FOOTER_SEARCH_MAX_WIDTH);
	Layout.m_LeftClusterWidth = Layout.m_SearchWidth + SortGap + SortControlsWidth;
	Layout.m_ToolbarInline = false;
	Layout.m_ToolbarRows = AssetsFooterToolbarRowCount(pToolbarButtonWidths, ToolbarButtonCount, MainWidth, ToolbarGap);
	const int TotalRows = 1 + Layout.m_ToolbarRows;
	Layout.m_FooterHeight = TotalRows * Layout.m_RowHeight + (TotalRows - 1) * Layout.m_RowGap;
	return Layout;
}

#endif
