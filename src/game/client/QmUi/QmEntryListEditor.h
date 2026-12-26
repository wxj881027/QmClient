#ifndef GAME_CLIENT_QMUI_QMENTRYLISTEDITOR_H
#define GAME_CLIENT_QMUI_QMENTRYLISTEDITOR_H

#include "UiButtons.h"
#include "UiContext.h"

#include <game/client/ui_listbox.h>

#include <algorithm>
#include <cstddef>
#include <deque>
#include <functional>
#include <vector>

// 条目列表编辑器（Entry List Editor）：标题 + 右上角添加 + 可选条目列表 +
// 行尾垃圾桶。垃圾桶常态透明、悬浮才描边，点击先走二次确认；详情表单由调用点
// 在列表下方自行绘制，组件只负责列表本身。
//
// 接入点：TClient 绑定菜单的预设、选项列表。通过逐项删除权限与行渲染器
// 适配内置项保护、自定义预览、图标或多列；业务数据和详情输入焦点仍由调用点管理。
namespace qm_entry_list_editor
{
	struct SMetrics
	{
		float m_UiScale = 1.0f;
		float m_HeaderHeight = 24.0f;
		float m_RowHeight = 40.0f;
		float m_BodySize = 15.0f;
		float m_SmallSize = 12.0f;
		float m_HeaderGap = 6.0f;
	};

	struct SItem
	{
		const char *m_pTitle = nullptr;
		const char *m_pSubtitle = nullptr;
		bool m_CanDelete = true;
	};

	// 自定义行内容：参数依次为上下文、去掉行尾动作后的内容区、条目、索引、是否选中。
	// 不设置时组件画默认的两行标题/副标题；绑定预览、战争列表等需要图标或多列时接这里。
	using FRowRenderer = std::function<void(const IUiContext &, const CUIRect &, const SItem &, int, bool)>;

	struct SOptions
	{
		bool m_ShowHeader = true;
		int m_MaxVisibleRows = 4;
		bool m_AllowAdd = true;
		bool m_AllowDelete = true;
		// 默认只在行悬浮或选中时显示删除图标。
		bool m_AlwaysShowDelete = false;
		bool m_HasSecondaryAction = false;
		EQmIcon m_SecondaryActionIcon{};
		const char *m_pSecondaryActionFallbackIcon = nullptr;
		const char *m_pSecondaryActionTooltip = nullptr;
		const char *m_pEmptyText = nullptr;
		const char *m_pAddTooltip = nullptr;
		const char *m_pDeleteTooltip = nullptr;
		// 删除确认文案；为空时按条目标题生成 Delete "<标题>"?。
		const char *m_pDeleteConfirmMessage = nullptr;
		FRowRenderer m_RowRenderer = nullptr;
	};

	// 默认行文本布局：只有副标题真的存在时才为它留高度，单行条目垂直居中。
	inline void ResolveRowTextRects(const CUIRect &Content, const SMetrics &Metrics, const bool HasSubtitle, CUIRect *pTitle, CUIRect *pSubtitle)
	{
		const float TitleHeight = std::min(Content.h, Metrics.m_BodySize * 1.35f);
		const float SubtitleHeight = HasSubtitle ? std::min(std::max(0.0f, Content.h - TitleHeight), Metrics.m_SmallSize * 1.35f) : 0.0f;
		const float TextHeight = TitleHeight + SubtitleHeight;
		const float TextTop = Content.y + std::max(0.0f, (Content.h - TextHeight) * 0.5f);
		if(pTitle != nullptr)
			*pTitle = {Content.x, TextTop, Content.w, TitleHeight};
		if(pSubtitle != nullptr)
			*pSubtitle = {Content.x, TextTop + TitleHeight, Content.w, SubtitleHeight};
	}

	struct SLayout
	{
		CUIRect m_Header;
		CUIRect m_List;
		int m_VisibleRows = 0;
		float m_ContainerPadding = 0.0f;
	};

	struct SResult
	{
		bool m_AddClicked = false;
		bool m_SecondaryActionClicked = false;
		bool m_ItemClicked = false;
		int m_Selected = -1;
		int m_Delete = -1;
	};

	struct SState
	{
		CListBox m_List;
		CButtonContainer m_AddButton;
		CButtonContainer m_SecondaryActionButton;
		// 行与删除按钮的 UI id 必须跨帧稳定：deque 只在尾部增删，已有元素地址不变。
		std::deque<CButtonContainer> m_vRowIds;
		std::deque<CButtonContainer> m_vDeleteButtons;

		void EnsureCount(const std::size_t Count)
		{
			while(m_vRowIds.size() < Count)
				m_vRowIds.emplace_back();
			while(m_vDeleteButtons.size() < Count)
				m_vDeleteButtons.emplace_back();
			while(m_vRowIds.size() > Count)
				m_vRowIds.pop_back();
			while(m_vDeleteButtons.size() > Count)
				m_vDeleteButtons.pop_back();
		}

		void ScrollToSelected()
		{
			m_List.ScrollToSelected();
		}
	};

	// 纯几何：标题行、标题与列表之间的缝、列表区。测量趟与绘制趟共用。
	inline SLayout ResolveLayout(const CUIRect &Rect, const SMetrics &Metrics, const int ItemCount, const SOptions &Options)
	{
		SLayout Layout;
		if(!Options.m_ShowHeader)
		{
			Layout.m_List = Rect;
			Layout.m_VisibleRows = ui_token::list::VisibleRows(std::max(1, ItemCount), 1, 1, std::max(1, Options.m_MaxVisibleRows));
			Layout.m_ContainerPadding = ui_token::list::ContainerPadding(Metrics.m_RowHeight);
			return Layout;
		}
		const float HeaderHeight = std::min(std::max(0.0f, Metrics.m_HeaderHeight), std::max(0.0f, Rect.h));
		Layout.m_Header = CUIRect{Rect.x, Rect.y, Rect.w, HeaderHeight};

		const float Gap = std::min(std::max(0.0f, Metrics.m_HeaderGap), std::max(0.0f, Rect.h - HeaderHeight));
		Layout.m_List = CUIRect{
			Rect.x,
			Rect.y + HeaderHeight + Gap,
			Rect.w,
			std::max(0.0f, Rect.h - HeaderHeight - Gap)};
		Layout.m_VisibleRows = ui_token::list::VisibleRows(std::max(1, ItemCount), 1, 1, std::max(1, Options.m_MaxVisibleRows));
		Layout.m_ContainerPadding = ui_token::list::ContainerPadding(Metrics.m_RowHeight);
		return Layout;
	}

	// 供 CSettingsContentLayoutFlow::Control 使用的高度；空列表也保留一行空态。
	inline float ResolveHeight(const SMetrics &Metrics, const int ItemCount, const SOptions &Options)
	{
		const int VisibleRows = ui_token::list::VisibleRows(std::max(1, ItemCount), 1, 1, std::max(1, Options.m_MaxVisibleRows));
		const float Padding = ui_token::list::ContainerPadding(Metrics.m_RowHeight);
		return (Options.m_ShowHeader ? std::max(0.0f, Metrics.m_HeaderHeight) + std::max(0.0f, Metrics.m_HeaderGap) : 0.0f) +
		       ui_token::list::PaddedRowsHeight(VisibleRows, Metrics.m_RowHeight, ui_token::list::ROW_SPACING, Padding);
	}

	// SelectedIndex 为 -1 表示无选中项。返回的 m_Selected 只在点击/键盘改变选中时有效。
	SResult Do(const IUiContext &Ctx, SState &State, const CUIRect &Rect, const SMetrics &Metrics, const char *pTitle,
		const std::vector<SItem> &vItems, int SelectedIndex, bool Enabled, const SOptions &Options = {});
} // namespace qm_entry_list_editor

#endif
