#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SNAPSHOT_PLAYER_ORDER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SNAPSHOT_PLAYER_ORDER_H

#include <generated/protocol.h>

#include <game/teamscore.h>

#include <algorithm>
#include <array>
#include <span>

// 先确定各队在结果中的起点，再依次写入。队内保留传入的名字或分数顺序。
inline void QmOrderSnapshotByTeam(const CTeamsCore &Teams, std::span<const CNetObj_PlayerInfo *const, MAX_CLIENTS> Players, std::span<const CNetObj_PlayerInfo *, MAX_CLIENTS> Result)
{
	std::array<int, NUM_DDRACE_TEAMS> aNext{};
	std::array<int, MAX_CLIENTS> aTeams;
	for(int i = 0; i < MAX_CLIENTS; ++i)
	{
		const auto *pPlayer = Players[i];
		const int Team = pPlayer ? Teams.Team(pPlayer->m_ClientId) : -1;
		aTeams[i] = Team;
		if(Team >= TEAM_FLOCK && Team < NUM_DDRACE_TEAMS)
			++aNext[Team];
	}

	int Count = 0;
	for(int &Next : aNext)
	{
		const int Size = Next;
		Next = Count;
		Count += Size;
	}
	for(int i = 0; i < MAX_CLIENTS; ++i)
	{
		const int Team = aTeams[i];
		if(Team >= TEAM_FLOCK && Team < NUM_DDRACE_TEAMS)
			Result[aNext[Team]++] = Players[i];
	}
	std::fill(Result.begin() + Count, Result.end(), nullptr);
}

#endif
