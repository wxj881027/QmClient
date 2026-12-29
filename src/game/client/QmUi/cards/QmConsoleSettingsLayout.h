#ifndef GAME_CLIENT_QMUI_CARDS_QMCONSOLESETTINGSLAYOUT_H
#define GAME_CLIENT_QMUI_CARDS_QMCONSOLESETTINGSLAYOUT_H

#include "QmConsoleSchemeList.h"

#include <game/client/QmUi/SecondaryPanel.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/components/qmclient/console_appearance.h>

#include <algorithm>

namespace QmConsoleSettingsLayout
{
	inline float PreviewHeight(int FontSize)
	{
		return QmConsoleAppearance::FontSize(FontSize) * 2.0f + 12.0f;
	}

	// 列表限高：可见行数有上限，方案再多也不会把预览和重置按钮挤出面板。
	static constexpr int k_MaxVisibleSchemeRows = 8;

	// 一行方案比普通列表行略高：色板是两行 ANSI 方格，压到普通行高会糊在一起。
	inline float SchemeRowHeight(const SSettingsContentMetrics &Metrics)
	{
		return Metrics.m_ListRowHeight + Metrics.m_LineSpacing;
	}

	// 只量可滚动的内置配色；历史三项是固定表头，高度由调用方按行单独占位。
	inline float SchemeListHeight(const SSettingsContentMetrics &Metrics)
	{
		// 历史三项也在这个列表里滚动，可选行数就是整份方案表。
		const int Rows = std::min(qm_console_scheme_list::Count(), k_MaxVisibleSchemeRows);
		return static_cast<float>(std::max(Rows, 1)) * SchemeRowHeight(Metrics);
	}

	inline float ContentHeight(const SSettingsContentMetrics &Metrics, bool Custom, int FontSize)
	{
		// 与 RenderQmConsoleContent 的 Flow 自动行前距 + 末行底部间距一致：
		// 六行通用设置（字号、背景不透明度、行距、链接悬停色相、命令高亮、配色标题）、
		// 配色列表、自定义九行取色和预览，共 8 + 9(Custom) 行，每行一档 LineSpacing。
		const int Rows = 6 + 1 + 1 + (Custom ? 9 : 0);
		const float BaseHeight = 6.0f * Metrics.m_LineHeight + SchemeListHeight(Metrics) + PreviewHeight(FontSize) +
					 (Custom ? 9.0f * ResolveSettingsColorRowLayout({}, Metrics, false, false).m_ConsumedHeight : 0.0f);
		return BaseHeight + Rows * Metrics.m_LineSpacing;
	}

	inline CUIRect PanelRect(const CUIRect &Viewport, bool Custom, int FontSize)
	{
		const float Width = std::min(440.0f, std::max(0.0f, Viewport.w) * 0.90f);
		const float Inset = CUi::PopupMenuContentInset();
		const auto Header = ui_widget::ResolveSecondaryPanelMetrics(Width);
		const auto Metrics = ResolveSettingsContentMetrics(std::max(0.0f, Width - Inset - 2.0f * Header.m_Margin));
		const float DesiredHeight = Inset + Header.ContentHeight(0, 0, 0) + ContentHeight(Metrics, Custom, FontSize);
		const float Height = std::min(DesiredHeight, std::max(0.0f, Viewport.h) * 0.90f);
		return {Viewport.x + (Viewport.w - Width) * 0.5f, Viewport.y + (Viewport.h - Height) * 0.5f, Width, Height};
	}
}

#endif
