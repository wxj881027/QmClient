#ifndef GAME_CLIENT_QMUI_THEMESELECTIONLAYOUT_H
#define GAME_CLIENT_QMUI_THEMESELECTIONLAYOUT_H

#include <game/client/ui.h>
#include <game/client/ui_rect.h>

#include <algorithm>

struct SThemeSelectionRowLayout
{
	CUIRect m_Icon;
	CUIRect m_Label;
};

struct SThemeHeaderActionLayout
{
	CUIRect m_Header;
	CUIRect m_ThemesDirectory;
	CUIRect m_Refresh;
};

// 主题标题行右侧同时放「主题目录」和「刷新」两个方形按钮。
// 两个按钮都从剩余区域的最右端切分，窄卡片时按剩余宽度收缩，保证永不重叠。
inline SThemeHeaderActionLayout ResolveThemeHeaderActionLayout(const CUIRect &HeaderRow, const float ButtonSide, const float RightInset, const float ButtonSpacing)
{
	SThemeHeaderActionLayout Layout;
	const float Width = std::max(0.0f, HeaderRow.w);
	Layout.m_Header = {HeaderRow.x, HeaderRow.y, Width, std::max(0.0f, HeaderRow.h)};
	const float Inset = std::min(std::max(0.0f, RightInset), Width);
	const float Spacing = std::min(std::max(0.0f, ButtonSpacing), Width - Inset);
	// 两个按钮平分可用宽度：正常卡片保持原尺寸，极端窄宽度时一起等比收缩。
	const float Side = std::min(std::max(0.0f, ButtonSide), std::max(0.0f, (Width - Inset - Spacing) * 0.5f));
	Layout.m_Header.VSplitRight(Inset, &Layout.m_Header, nullptr);
	Layout.m_Header.VSplitRight(Side, &Layout.m_Header, &Layout.m_Refresh);
	Layout.m_Header.VSplitRight(Spacing, &Layout.m_Header, nullptr);
	Layout.m_Header.VSplitRight(Side, &Layout.m_Header, &Layout.m_ThemesDirectory);
	return Layout;
}

// 名称优先保留实际文字宽度；窄卡片缩小预览，而不是把内置选项挤成省略号。
inline SThemeSelectionRowLayout ResolveThemeSelectionRowLayout(const CUIRect &Row, float NameWidth, float Spacing)
{
	const float Width = std::max(0.0f, Row.w);
	const float Gap = std::min(std::max(0.0f, Spacing), Width);
	const float IconWidth = std::min(std::max(0.0f, Row.h * 2.0f), std::max(0.0f, Width - std::max(0.0f, NameWidth) - Gap));
	const float UsedGap = IconWidth > 0.0f ? Gap : 0.0f;
	return {{Row.x, Row.y, IconWidth, Row.h}, {Row.x + IconWidth + UsedGap, Row.y, Width - IconWidth - UsedGap, Row.h}};
}

inline CLabelResult DrawThemeSelectionLabel(CUi *pUi, const CUIRect &Rect, const char *pName, float FontSize)
{
	if(pUi == nullptr || Rect.w <= 0.0f || Rect.h <= 0.0f)
		return {};
	SLabelProperties Props;
	Props.m_MaxWidth = std::max(0.0f, Rect.w);
	Props.m_EllipsisAtEnd = true;
	// 主题名称是原始数据，括号不能被设置卡片拆成悬浮说明。
	const CQmCardLabelHintScope ThemeNameHints(pUi, false);
	return pUi->DoLabel(&Rect, pName, FontSize, TEXTALIGN_ML, Props);
}

#endif
