#include <game/client/components/qmclient/snapshot_player_order.h>

#include <gtest/gtest.h>

TEST(QmSnapshotPlayerOrder, SparseRosterKeepsRelativeOrderWithinEachTeam)
{
	CTeamsCore Teams;
	CNetObj_PlayerInfo aPlayers[5]{};
	const CNetObj_PlayerInfo *apSorted[MAX_CLIENTS]{};
	const CNetObj_PlayerInfo *apResult[MAX_CLIENTS]{};
	const int aIds[] = {MAX_CLIENTS - 1, 13, 12, 0, 3};
	const int aTeams[] = {TEAM_SUPER, 17, TEAM_FLOCK, 17, TEAM_FLOCK};
	for(int i = 0; i < 5; ++i)
	{
		aPlayers[i].m_ClientId = aIds[i];
		Teams.Team(aIds[i], aTeams[i]);
		apSorted[2 * i] = &aPlayers[i];
	}

	QmOrderSnapshotByTeam(Teams, apSorted, apResult);
	EXPECT_EQ(apResult[0], &aPlayers[2]);
	EXPECT_EQ(apResult[1], &aPlayers[4]);
	EXPECT_EQ(apResult[2], &aPlayers[1]);
	EXPECT_EQ(apResult[3], &aPlayers[3]);
	EXPECT_EQ(apResult[4], &aPlayers[0]);
	EXPECT_EQ(apResult[5], nullptr);

	Teams.Team(13, TEAM_SUPER);
	apSorted[4] = nullptr;
	QmOrderSnapshotByTeam(Teams, apSorted, apResult);
	EXPECT_EQ(apResult[0], &aPlayers[4]);
	EXPECT_EQ(apResult[1], &aPlayers[3]);
	EXPECT_EQ(apResult[2], &aPlayers[0]);
	EXPECT_EQ(apResult[3], &aPlayers[1]);
	EXPECT_EQ(apResult[4], nullptr);
}

TEST(QmSnapshotPlayerOrder, FullSingleTeamAndThenEmpty)
{
	CTeamsCore Teams;
	CNetObj_PlayerInfo aPlayers[MAX_CLIENTS]{};
	const CNetObj_PlayerInfo *apSorted[MAX_CLIENTS]{};
	const CNetObj_PlayerInfo *apResult[MAX_CLIENTS]{};
	for(int i = 0; i < MAX_CLIENTS; ++i)
	{
		aPlayers[i].m_ClientId = i;
		Teams.Team(i, TEAM_SUPER);
		apSorted[MAX_CLIENTS - 1 - i] = &aPlayers[i];
	}
	QmOrderSnapshotByTeam(Teams, apSorted, apResult);
	for(int i = 0; i < MAX_CLIENTS; ++i)
		EXPECT_EQ(apResult[i], apSorted[i]);
	std::fill(std::begin(apSorted), std::end(apSorted), nullptr);
	QmOrderSnapshotByTeam(Teams, apSorted, apResult);
	for(const auto *pPlayer : apResult)
		EXPECT_EQ(pPlayer, nullptr);
}
