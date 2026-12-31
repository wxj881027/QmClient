// 请抬头享受阳光｜日子很好 我很我---------致咩子
#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SCOREBOARD_TEAM_MODES_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SCOREBOARD_TEAM_MODES_H

#include <generated/protocol.h>

#include <game/teamscore.h>

#include <array>
#include <cstdint>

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

// 玩家目录已经按成绩和 DDTeam 排序。这里仅记录本栏的投影，跨快照不保留网络对象指针。
class CScoreboardPlayerRowPlan
{
public:
	struct SRow
	{
		int m_ClientId;
		int m_DDTeam;
		bool m_Dead;
		bool m_EndsTeam;
		bool m_HasIcons;
		int m_TeamSize;
	};

	struct SCounts
	{
		int m_Labels;
		int m_Icons;
	};

	int m_Count = 0;
	std::array<SQmScoreboardTeamModeState, NUM_DDRACE_TEAMS> m_aTeamModes{};

	void Begin()
	{
		m_PreviousCount = m_Count;
		m_Count = 0;
		m_Alive = 0;
		m_LayoutChanged = false;
		m_aTeamModes = {};
		m_aTeamHasPlayer = {};
	}

	void Add(int ClientId, int DDTeam, bool Dead, bool HasExtendedDisplayInfo, int Flags)
	{
		auto &Row = m_aSource[m_Count++];
		// 同队内只换名次时，沿用原位置的分组和高度，玩家资料仍按新编号读取。
		if(Row.m_DDTeam != DDTeam || Row.m_Dead != Dead)
			m_LayoutChanged = true;
		Row.m_ClientId = ClientId;
		Row.m_DDTeam = DDTeam;
		Row.m_Dead = Dead;
		m_Alive += !Dead;
		if(DDTeam >= TEAM_FLOCK && DDTeam < NUM_DDRACE_TEAMS)
		{
			m_aTeamHasPlayer[DDTeam] = true;
			AccumulateQmScoreboardTeamModeState(m_aTeamModes[DDTeam], HasExtendedDisplayInfo, Flags);
		}
	}

	template<typename TLocked>
	int Finish(const std::array<SQmScoreboardTeamModeState, NUM_DDRACE_TEAMS> &aCachedModes, TLocked Locked, int Carry = 0)
	{
		for(int Team = TEAM_FLOCK; Team < NUM_DDRACE_TEAMS; ++Team)
			if(m_aTeamHasPlayer[Team])
				ApplyQmScoreboardTeamLockHint(m_aTeamModes[Team], Locked(Team));
		RestoreQmScoreboardTeamModes(m_aTeamModes, m_aTeamHasPlayer, aCachedModes);

		// 先按同栏原始顺序确定队尾，再把死亡行稳定移到最后。图标换种类不改变占位。
		m_LayoutChanged |= m_Count != m_PreviousCount;
		for(int i = 0; i < m_Count; ++i)
		{
			auto &Row = m_aSource[i];
			const int Team = Row.m_DDTeam;
			Row.m_EndsTeam = Team != TEAM_FLOCK && (i + 1 == m_Count || Team != m_aSource[i + 1].m_DDTeam);
			const bool HasIcons = Row.m_EndsTeam && Team >= TEAM_FLOCK && Team < NUM_DDRACE_TEAMS &&
					      m_aTeamModes[Team].m_Known && m_aTeamModes[Team].m_Flags != 0;
			m_LayoutChanged |= Row.m_HasIcons != HasIcons;
			Row.m_HasIcons = HasIcons;
		}
		if(!m_LayoutChanged && m_InitialSize == Carry)
			return m_RemainingSize;

		if(m_LayoutChanged)
		{
			++m_LayoutRevision;
			int Alive = 0;
			int Dead = m_Alive;
			for(int i = 0; i < m_Count; ++i)
				m_aOrder[m_aSource[i].m_Dead ? Dead++ : Alive++] = i;
		}

		// 按原绘制顺序累计，队尾在死亡行之前时，后面的计数继续带到下一栏。
		m_InitialSize = Carry;
		for(int i = 0; i < m_Count; ++i)
		{
			auto &Entry = m_aSource[m_aOrder[i]];
			m_aPrefix[i + 1] = {m_aPrefix[i].m_Labels + Entry.m_EndsTeam, m_aPrefix[i].m_Icons + Entry.m_HasIcons};
			if(Entry.m_DDTeam != TEAM_FLOCK)
				++Carry;
			Entry.m_TeamSize = Carry;
			if(Entry.m_EndsTeam)
				Carry = 0;
		}
		m_RemainingSize = Carry;
		return Carry;
	}

	const SRow &Row(int Index) const { return m_aSource[m_aOrder[Index]]; }
	uint64_t LayoutRevision() const { return m_LayoutRevision; }
	SCounts Counts(int First, int End) const
	{
		return {m_aPrefix[End].m_Labels - m_aPrefix[First].m_Labels, m_aPrefix[End].m_Icons - m_aPrefix[First].m_Icons};
	}

private:
	std::array<SRow, MAX_CLIENTS> m_aSource{};
	std::array<int, MAX_CLIENTS> m_aOrder{};
	std::array<SCounts, MAX_CLIENTS + 1> m_aPrefix{};
	std::array<bool, NUM_DDRACE_TEAMS> m_aTeamHasPlayer{};
	uint64_t m_LayoutRevision = 0;
	int m_PreviousCount = 0;
	int m_Alive = 0;
	int m_InitialSize = 0;
	int m_RemainingSize = 0;
	bool m_LayoutChanged = false;
};

#endif
