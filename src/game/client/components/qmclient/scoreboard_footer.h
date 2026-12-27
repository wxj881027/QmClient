#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SCOREBOARD_FOOTER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SCOREBOARD_FOOTER_H

#include "scoreboard_team_modes.h"

#include <game/client/ui_rect.h>

#include <array>

// 同帧内先按快照姓名顺序筛选，再按需准备文本。测量和绘制的换行点可能不同，
// 因此两次都独立处理截断，只复用确实排到的观众标签。
class CQmScoreboardSpectators
{
public:
	struct SLabel
	{
		char m_aId[16];
		char m_aName[MAX_NAME_LENGTH];
		char m_aClan[MAX_CLAN_LENGTH];
		bool m_SameClan;
		bool m_Authed;
	};

private:
	struct SEntry
	{
		int m_ClientId;
		bool m_Prepared;
		SLabel m_Label;
	};
	std::array<SEntry, MAX_CLIENTS> m_aEntries;
	int m_Count = 0;

public:
	template<typename TIsSpec>
	CQmScoreboardSpectators(const CNetObj_PlayerInfo *const (&apInfoByName)[MAX_CLIENTS], bool IsTeamPlay, TIsSpec IsSpec)
	{
		for(const auto *pInfo : apInfoByName)
		{
			if(!pInfo || pInfo->m_Team != TEAM_SPECTATORS)
				continue;
			if(QmScoreboardEffectivePlayerTeam(pInfo->m_Team, IsSpec(pInfo->m_ClientId), IsTeamPlay) != TEAM_SPECTATORS)
				continue;
			auto &Entry = m_aEntries[m_Count++];
			Entry.m_ClientId = pInfo->m_ClientId;
			Entry.m_Prepared = false;
		}
	}

	int Count() const { return m_Count; }

	template<typename TPrepare>
	const SLabel &Label(int Index, TPrepare Prepare)
	{
		auto &Entry = m_aEntries[Index];
		if(!Entry.m_Prepared)
		{
			Entry.m_Label = {};
			Prepare(Entry.m_ClientId, Entry.m_Label);
			Entry.m_Prepared = true;
		}
		return Entry.m_Label;
	}
};

// 默认主面板向下增加 30，保留底栏 100、面板间隙 5 和屏幕底边 5。
inline float QmScoreboardPanelHeight(float ScreenHeight, float PanelTop)
{
	return std::min(415.0f, std::max(0.0f, ScreenHeight - PanelTop - 110.0f));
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

// 旁观者背景按实际行数收缩，避免人少时留下一大片空面板；
// 行数超过上限时按上限截断，不越出可用高度。
inline float QmScoreboardSpectatorPanelHeight(float AvailableHeight, int LineCount, int MaxLines, float FontSize, float VerticalPadding)
{
	const int VisibleLines = std::min(LineCount, MaxLines);
	return std::min(AvailableHeight, std::max(0, VisibleLines) * FontSize + VerticalPadding);
}

#endif
