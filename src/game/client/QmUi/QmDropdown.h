/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_QMUI_QMDROPDOWN_H
#define GAME_CLIENT_QMUI_QMDROPDOWN_H

#include "QmScroll.h"
#include "UiTheme.h"
#include "UiTokens.h"

#include <base/borrowed_allocator.h>

#include <game/client/ui_rect.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

struct SQmDropdownVisualStyle
{
	ColorRGBA m_TriggerColor = ResolveConfiguredControlSurface();
	ColorRGBA m_PopupBackgroundColor = ResolveDropdownSurface(g_Config.m_QmUiLayerColor, g_Config.m_QmUiLayerOpacity);
	ColorRGBA m_PopupBorderColor = ResolveUiStaticBorder(color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmUiCardBorderColor, true)));
	ColorRGBA m_ActiveEntryColor = ResolveConfiguredAccentColor().WithAlpha(0.22f);
	bool m_TransparentEntries = true;
};

inline SQmDropdownVisualStyle QmSettingsDropdownVisualStyle(const SUiTheme &Theme, const ColorRGBA &PopupBorderColor, const SUiTheme &PopupTheme = ResolveConfiguredDropdownListTheme())
{
	SQmDropdownVisualStyle Style;
	Style.m_TriggerColor = ResolveConfiguredControlSurface();
	// 列表拥有独立背景；触发器使用按钮角色。
	Style.m_PopupBackgroundColor = PopupTheme.m_Surface;
	Style.m_PopupBorderColor = ResolveUiStaticBorder(PopupBorderColor);
	Style.m_ActiveEntryColor = Theme.m_Selected;
	return Style;
}

struct SQmDropdownGeometryConfig
{
	float m_Width = 0.0f;
	float m_Height = 0.0f;
	float m_Gap = 0.0f;
	float m_Margin = 0.0f;
	float m_RowHeight = 0.0f;
	float m_RowSpacing = 0.0f;
	float m_FixedHeight = 0.0f;
	float m_LeadingRowSpacing = 0.0f;
	bool m_PreferBelow = true;
	// 锚点对齐模式（外框包裹触发按钮+列表）：弹层宽度恒等于请求宽度、
	// 左缘恒对齐锚点，跳过水平钳制/压缩——否则几像素的水平偏移会让
	// 渲染端的锚点对齐判定失败，退回独立画边框，按钮与列表视觉断开。
	// 垂直方向（放不下时收缩/翻转到上方）不受影响。
	bool m_AlignToAnchor = false;
};

struct SQmDropdownGeometryResult
{
	CUIRect m_Rect{};
	bool m_AnchorVisible = false;
	bool m_PopupVisible = false;
	bool m_PlacedBelow = true;
	bool m_Clamped = false;
};

struct SQmDropdownPopupPolicy
{
	int m_ItemCount = 0;
	int m_MaxVisibleItems = QM_POPUP_LIST_MAX_VISIBLE_ITEMS;
	float m_ContentHeight = 0.0f;
	float m_PreferredHeight = 0.0f;
};

struct SQmDropdownInput
{
	bool m_TogglePressed = false;
	int m_InitialIndex = -1;
	bool m_ClickOutside = false;
	bool m_KeyUp = false;
	bool m_KeyDown = false;
	bool m_KeyEnter = false;
	bool m_KeyEscape = false;
	bool m_KeepOpenWhenEmpty = false;
	int m_HoveredIndex = -1;
	bool m_MouseSelectPressed = false;
};

struct SQmDropdownUpdateResult
{
	bool m_Opened = false;
	bool m_Closed = false;
	bool m_Selected = false;
	int m_SelectedIndex = -1;
};

// 下拉框触发按钮与弹层条目是同一个视觉件：圆角都按行高推导成胶囊（半角，上限卡片档）。
// 触发器以前固定取 radius::BASE(8)，而 DoButton_PopupMenu 画的条目按行高取胶囊，
// 于是展开瞬间按钮是圆角矩形、列表是胶囊，两层接缝处的圆角对不上。
// 触发器与条目都从这里取档，改口径只改一处；调用点不得再各挑一个固定半径。
inline float QmDropdownEntryRadius(const float RowHeight)
{
	return ui_token::list::RowRadius(RowHeight);
}

inline float QmDropdownFixedHeight(const bool HasMessage, const float MessageHeight, const float OuterHeight)
{
	return std::max(0.0f, OuterHeight) + (HasMessage ? std::max(0.0f, MessageHeight) : 0.0f);
}

SQmDropdownGeometryResult QmComputeDropdownPopupGeometry(const CUIRect &AnchorRect, const CUIRect &ViewportRect, const SQmDropdownGeometryConfig &Config);
SQmDropdownPopupPolicy QmResolveDropdownPopupPolicy(int ItemCount, float EntryHeight, float EntrySpacing, bool HasMessage, float MessageHeight, float OuterHeight, int MinimumVisibleItems = 0);
bool QmDropdownPopupScrollable(const SQmDropdownPopupPolicy &Policy, float PopupHeight);
bool QmDropdownPopupBlocksUnderlying(bool PopupVisible);
bool QmDropdownSourceAlive(uint64_t CurrentFrame, uint64_t LastSourceFrame, bool AnchorFullyVisible);
bool QmDropdownShouldKeepPopupAliveWhenDisabled(bool PopupOpen, bool ClosePopupWhenDisabled);
bool QmDropdownAnchorFullyVisible(const CUIRect &AnchorRect, const CUIRect &ViewportRect);
bool QmDropdownActiveItemShouldScrollIntoView(bool ScrollRequested, bool ActiveEntry);
bool QmDropdownShouldRequestActiveScroll(bool PopupOpen, int PreviousActiveIndex, int ActiveIndex);
bool QmDropdownEntriesMatch(const std::vector<std::string> &vEntries, const char *const *pEntries, int ItemCount);
int QmResolveDropdownSelection(int CurrentSelection, int PopupSelection, const std::vector<std::string> &vPopupEntries, const char *const *pEntries, int ItemCount);

// 搜索保留原始索引，过滤后的键盘/鼠标选择不能误选原列表同一位置的字体。
class CQmDropdownSearch
{
public:
	enum class EUpdateResult
	{
		UNCHANGED,
		UPDATED,
		FAILED,
	};
	CQmDropdownSearch() = default;
	// 只影响源快照容器；内存域须存活到容器存储销毁，Reset 不结束借用。
	explicit CQmDropdownSearch(IAllocationResource *pSourceMemory) :
		m_vSource(CBorrowedAllocator<std::string>{pSourceMemory}) {}
	bool Update(const std::vector<std::string> &vEntries, const char *pQuery);
	// 失败保留完整旧缓存，调用者不能把旧匹配套用到新来源。
	[[nodiscard]] EUpdateResult TryUpdate(const std::vector<std::string> &vEntries, const char *pQuery) noexcept;
	int SourceIndex(int VisibleIndex) const;
	const std::vector<int> &Indices() const { return m_vIndices; }
	void Reset();

private:
	std::vector<std::string, CBorrowedAllocator<std::string>> m_vSource;
	std::string m_Query;
	std::vector<int> m_vIndices;
	bool m_Initialized = false;
};

// 子弹层拥有键盘选择；父触发控件失活时不影响活动子层。
SQmDropdownUpdateResult QmUpdateDropdownPopupSelection(const SQmDropdownInput &Input, int ItemCount, bool Active, int &ActiveIndex);

class CQmDropdownState
{
public:
	void Reset();
	bool Disable(bool PopupOpen);
	SQmDropdownUpdateResult Update(const SQmDropdownInput &Input, int ItemCount);

	bool IsOpen() const { return m_Open; }
	int ActiveIndex() const { return m_ActiveIndex; }

private:
	bool m_Open = false;
	int m_ActiveIndex = -1;
};

#endif
