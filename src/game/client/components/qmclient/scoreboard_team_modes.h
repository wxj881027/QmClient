// 请抬头享受阳光｜日子很好 我很我---------致咩子
#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SCOREBOARD_TEAM_MODES_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SCOREBOARD_TEAM_MODES_H

#include <generated/protocol.h>

#include <game/teamscore.h>

#include <algorithm>
#include <array>

constexpr int QM_SCOREBOARD_TEAM_MODE_MASK = CHARACTERFLAG_PRACTICE_MODE | CHARACTERFLAG_TEAM0_MODE | CHARACTERFLAG_LOCK_MODE;

struct SQmScoreboardTeamModeState
{
	bool m_Known = false;
	int m_Flags = 0;

	constexpr bool Practice() const { return (m_Flags & CHARACTERFLAG_PRACTICE_MODE) != 0; }
	constexpr bool Team0Mode() const { return (m_Flags & CHARACTERFLAG_TEAM0_MODE) != 0; }
	constexpr bool Locked() const { return (m_Flags & CHARACTERFLAG_LOCK_MODE) != 0; }
};

inline void AccumulateQmScoreboardTeamModeState(SQmScoreboardTeamModeState &State, bool HasExtendedDisplayInfo, int CharacterFlags)
{
	if(!HasExtendedDisplayInfo)
		return;
	State.m_Known = true;
	State.m_Flags |= CharacterFlags & QM_SCOREBOARD_TEAM_MODE_MASK;
}

// 分身/本体分处不同队伍时，当前连接的快照可能完全不包含另一角色。服务端锁队
// 确认已足以补上锁图标，但仅在角色快照缺席时使用，角色可见后仍以实际标志为准。
inline void ApplyQmScoreboardTeamLockHint(SQmScoreboardTeamModeState &State, bool Locked)
{
	if(State.m_Known || !Locked)
		return;
	State.m_Known = true;
	State.m_Flags |= CHARACTERFLAG_LOCK_MODE;
}

constexpr int QmScoreboardEffectivePlayerTeam(int PlayerTeam, bool IsSpec, bool IsTeamPlay)
{
	return !IsTeamPlay && IsSpec && PlayerTeam == TEAM_SPECTATORS ? TEAM_GAME : PlayerTeam;
}

struct SQmScoreboardPlayerRow
{
	const CNetObj_PlayerInfo *m_pInfo = nullptr;
	int m_DDTeam = TEAM_FLOCK;
	bool m_Dead = false;
	int m_NextSourceDDTeam = TEAM_FLOCK;
};

// 队伍标签按筛选后的原始相邻关系显示，阵亡行移到末尾时仍保留该关系。
template<typename TGetRow>
int QmCollectScoreboardRows(std::array<SQmScoreboardPlayerRow, MAX_CLIENTS> &aRows, TGetRow GetRow)
{
	int Alive = 0;
	int DeadBegin = MAX_CLIENTS;
	SQmScoreboardPlayerRow *pPrevious = nullptr;
	for(int i = 0; i < MAX_CLIENTS; ++i)
	{
		const auto Row = GetRow(i);
		if(!Row.m_pInfo)
			continue;
		if(pPrevious)
			pPrevious->m_NextSourceDDTeam = Row.m_DDTeam;
		auto &Stored = aRows[Row.m_Dead ? --DeadBegin : Alive++];
		Stored = Row;
		pPrevious = &Stored;
	}
	if(DeadBegin != MAX_CLIENTS)
	{
		// 从两端写入同一块行缓冲，最后恢复阵亡行的原顺序并去掉中间空位。
		std::reverse(aRows.begin() + DeadBegin, aRows.end());
		if(Alive < DeadBegin)
			std::copy(aRows.begin() + DeadBegin, aRows.end(), aRows.begin() + Alive);
	}
	return Alive + (MAX_CLIENTS - DeadBegin);
}

// 筛选后的行计划只读取缓存，不能用未显示的成员或局部标记覆盖完整快照缓存。
inline void RestoreQmScoreboardTeamModes(
	std::array<SQmScoreboardTeamModeState, NUM_DDRACE_TEAMS> &aTeamModes,
	const std::array<bool, NUM_DDRACE_TEAMS> &aTeamHasPlayer,
	const std::array<SQmScoreboardTeamModeState, NUM_DDRACE_TEAMS> &aCachedTeamModes)
{
	for(int Team = TEAM_FLOCK; Team < NUM_DDRACE_TEAMS; ++Team)
	{
		if(!aTeamModes[Team].m_Known && aTeamHasPlayer[Team] && aCachedTeamModes[Team].m_Known)
			aTeamModes[Team] = aCachedTeamModes[Team];
	}
}

// 仅完整玩家快照可以更新缓存；角色信息暂缺时保留，队伍成员全部消失时清除。
inline void CacheAndRestoreQmScoreboardTeamModes(
	std::array<SQmScoreboardTeamModeState, NUM_DDRACE_TEAMS> &aTeamModes,
	const std::array<bool, NUM_DDRACE_TEAMS> &aTeamHasPlayer,
	std::array<SQmScoreboardTeamModeState, NUM_DDRACE_TEAMS> &aCachedTeamModes)
{
	for(int Team = TEAM_FLOCK; Team < NUM_DDRACE_TEAMS; ++Team)
	{
		if(aTeamModes[Team].m_Known)
			aCachedTeamModes[Team] = aTeamModes[Team];
		else if(!aTeamHasPlayer[Team])
			aCachedTeamModes[Team] = {};
	}
	RestoreQmScoreboardTeamModes(aTeamModes, aTeamHasPlayer, aCachedTeamModes);
}

#endif
