#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SCOREBOARD_FOOTER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SCOREBOARD_FOOTER_H

#include <game/client/ui_rect.h>

#include <algorithm>
#include <cmath>

// 底栏三块共用一套尺寸：媒体胶囊 54、旁观者与按键提示同为 22 高/11 号字，间距 5。
inline constexpr float QmScoreboardFooterMediaHeight = 54.0f;
inline constexpr float QmScoreboardFooterPillHeight = 22.0f;
inline constexpr float QmScoreboardFooterPillFontSize = 11.0f;
inline constexpr float QmScoreboardFooterGap = 5.0f;
inline constexpr float QmScoreboardFooterScreenMargin = 5.0f;
inline constexpr float QmScoreboardFooterGoalsHeight = 25.0f;
inline constexpr float QmScoreboardFooterGoalsGap = 5.0f;
inline constexpr float QmScoreboardFooterHeight =
	QmScoreboardFooterMediaHeight + QmScoreboardFooterGap + QmScoreboardFooterPillHeight + QmScoreboardFooterGap + QmScoreboardFooterPillHeight;

// 主面板高度给完整底栏（媒体 + 旁观者 + 提示）、面板间隙和屏幕底边让位；
// 存在比分/时间/回合 Goals 行时再额外扣掉该行与间距，避免底栏越出屏幕。
inline float QmScoreboardPanelHeight(float ScreenHeight, float PanelTop, bool ReserveGoals = false)
{
	const float GoalsExtra = ReserveGoals ? QmScoreboardFooterGoalsHeight + QmScoreboardFooterGoalsGap : 0.0f;
	return std::min(415.0f, std::max(0.0f, ScreenHeight - PanelTop - (QmScoreboardFooterGap + QmScoreboardFooterHeight + QmScoreboardFooterScreenMargin + GoalsExtra)));
}

// 手机滚动模式：面板高度吃满可视区，滚动列表不再挤在默认高度里。
inline float QmScoreboardScrollPanelHeight(float ScreenHeight, float PanelTop)
{
	return std::min(520.0f, std::max(0.0f, ScreenHeight - PanelTop - 30.0f));
}

// 计分板底栏：区块从上往下堆叠，宽度按实测内容收缩并水平居中，不再整宽占位。
// ContentWidth 为该区块内容宽度（已含左右内边距）；返回矩形 w/h 为 0 表示该区块
// 不存在——此时不推进游标，所以空区块不会在底栏中间留下空白。
inline CUIRect QmScoreboardFooterBlock(CUIRect Area, float &CursorY, float ContentWidth, float Height, float Gap)
{
	CUIRect Block{};
	if(ContentWidth <= 0.0f || Height <= 0.0f || Area.w <= 0.0f)
		return Block;
	Block.w = std::min(ContentWidth, Area.w);
	Block.h = Height;
	Block.x = Area.x + (Area.w - Block.w) * 0.5f;
	Block.y = CursorY;
	CursorY = Block.y + Block.h + Gap;
	return Block;
}

// 从 CursorY 起还剩多少高度：旁观者面板按它收缩，任何区块都不越出底栏。
inline float QmScoreboardFooterRemainingHeight(CUIRect Area, float CursorY)
{
	return std::max(0.0f, Area.y + Area.h - CursorY);
}

// 提示条固定占底栏最后一段：先把它从可分配高度里扣掉，旁观者再吃剩余空间，
// 否则旁观者排满后提示条会被推到屏幕外。
inline CUIRect QmScoreboardFooterAreaWithHintReserved(CUIRect Area, bool HasHint, float HintHeight, float Gap)
{
	if(HasHint)
		Area.h = std::max(0.0f, Area.h - std::max(0.0f, HintHeight) - std::max(0.0f, Gap));
	return Area;
}

// 可用高度不足一个胶囊时不显示旁观者面板；否则按整数行限制，文本不会超出背景。
inline int QmScoreboardSpectatorMaxLines(float AvailableHeight, float FontSize, float VerticalPadding)
{
	if(FontSize <= 0.0f || AvailableHeight < FontSize + VerticalPadding)
		return 0;
	return std::max(1, static_cast<int>(std::floor((AvailableHeight - VerticalPadding) / FontSize)));
}

// 旁观者背景按实际行数收缩，避免人少时留下一大片空面板；
// 行数超过上限时按上限截断，不越出可用高度。
inline float QmScoreboardSpectatorPanelHeight(float AvailableHeight, int LineCount, int MaxLines, float FontSize, float VerticalPadding)
{
	const int VisibleLines = std::min(LineCount, MaxLines);
	return std::min(AvailableHeight, std::max(0, VisibleLines) * FontSize + VerticalPadding);
}

#endif
