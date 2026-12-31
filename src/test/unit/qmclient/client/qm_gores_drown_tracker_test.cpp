#include <game/client/components/qmclient/gores_drown_tracker.h>

#include <gtest/gtest.h>

namespace
{
	void Observe(CQmGoresDrownTracker &Tracker, int ClientId, bool Frozen, bool Hooking = false, int Team = 1, bool IncludeTeamZero = true)
	{
		Tracker.Observe(ClientId, true, "player", "clan", Team, true, Frozen, Hooking, false, IncludeTeamZero);
	}

	void ObserveOnStart(CQmGoresDrownTracker &Tracker, int ClientId, int Team = 1)
	{
		Tracker.Observe(ClientId, true, "player", "clan", Team, true, false, false, true, true);
	}
}

TEST(QmGoresDrownTracker, TeamZeroCountsAndAppearsWhenIncluded)
{
	CQmGoresDrownTracker Tracker;
	Observe(Tracker, 1, false, false, TEAM_FLOCK);
	Observe(Tracker, 1, true, false, TEAM_FLOCK);
	Observe(Tracker, 1, true, true, TEAM_FLOCK);
	EXPECT_EQ(Tracker.Count(1), 1);
	EXPECT_TRUE(CQmGoresDrownTracker::IsBoardVisible(true, true, TEAM_FLOCK, true));
	EXPECT_TRUE(CQmGoresDrownTracker::IsSameTrackedTeam(TEAM_FLOCK, TEAM_FLOCK, true));
	EXPECT_FALSE(CQmGoresDrownTracker::IsSameTrackedTeam(TEAM_FLOCK, 1, true));
	Observe(Tracker, 1, false, false, TEAM_FLOCK);
	Observe(Tracker, 1, false, true, TEAM_FLOCK);
	Observe(Tracker, 1, true, false, TEAM_FLOCK);
	EXPECT_EQ(Tracker.Count(1), 2);
}

TEST(QmGoresDrownTracker, TeamZeroDoesNotCountOrAppearWhenExcluded)
{
	CQmGoresDrownTracker Tracker;
	Observe(Tracker, 1, false, false, TEAM_FLOCK, false);
	Observe(Tracker, 1, true, false, TEAM_FLOCK, false);
	EXPECT_EQ(Tracker.Count(1), 0);
	EXPECT_FALSE(CQmGoresDrownTracker::IsBoardVisible(true, true, TEAM_FLOCK, false));
	EXPECT_FALSE(CQmGoresDrownTracker::IsSameTrackedTeam(TEAM_FLOCK, TEAM_FLOCK, false));
}

TEST(QmGoresDrownTracker, ExcludingThenIncludingTeamZeroClearsCountAndRebuildsBaseline)
{
	CQmGoresDrownTracker Tracker;
	Observe(Tracker, 1, false, false, TEAM_FLOCK);
	Observe(Tracker, 1, true, false, TEAM_FLOCK);
	ASSERT_EQ(Tracker.Count(1), 1);
	Observe(Tracker, 1, true, true, TEAM_FLOCK, false);
	EXPECT_EQ(Tracker.Count(1), 0);
	Observe(Tracker, 1, true, true, TEAM_FLOCK);
	Observe(Tracker, 1, false, false, TEAM_FLOCK);
	Observe(Tracker, 1, true, false, TEAM_FLOCK);
	EXPECT_EQ(Tracker.Count(1), 0);
	Observe(Tracker, 1, false, false, TEAM_FLOCK);
	Observe(Tracker, 1, false, true, TEAM_FLOCK);
	Observe(Tracker, 1, true, false, TEAM_FLOCK);
	EXPECT_EQ(Tracker.Count(1), 1);
}

TEST(QmGoresDrownTracker, TeamZeroPolicyChangesPreserveNonZeroCountAndRearming)
{
	CQmGoresDrownTracker Tracker;
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, true);
	Observe(Tracker, 1, true, false, 1, false);
	EXPECT_EQ(Tracker.Count(1), 1);
	Observe(Tracker, 1, false, false, 1, false);
	Observe(Tracker, 1, false, true, 1, false);
	Observe(Tracker, 1, true);
	EXPECT_EQ(Tracker.Count(1), 2);
}

TEST(QmGoresDrownTracker, BoardIncludesOnlyMatchingDdraceTeamWithEitherTeamZeroPolicy)
{
	for(bool IncludeTeamZero : {false, true})
	{
		SCOPED_TRACE(IncludeTeamZero);
		EXPECT_TRUE(CQmGoresDrownTracker::IsSameTrackedTeam(3, 3, IncludeTeamZero));
		EXPECT_FALSE(CQmGoresDrownTracker::IsSameTrackedTeam(3, 4, IncludeTeamZero));
		EXPECT_FALSE(CQmGoresDrownTracker::IsSameTrackedTeam(3, TEAM_FLOCK, IncludeTeamZero));
	}
}

TEST(QmGoresDrownTracker, FirstFallCountsOnceWhileFreezeContinues)
{
	CQmGoresDrownTracker Tracker;
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, true);
	Observe(Tracker, 1, true);
	Observe(Tracker, 1, true, true);
	EXPECT_EQ(Tracker.Count(1), 1);
}

TEST(QmGoresDrownTracker, InitiallyFrozenPlayerEstablishesBaseline)
{
	CQmGoresDrownTracker Tracker;
	Observe(Tracker, 1, true);
	EXPECT_EQ(Tracker.Count(1), 0);
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, true);
	EXPECT_EQ(Tracker.Count(1), 0);
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, false, true);
	Observe(Tracker, 1, true);
	EXPECT_EQ(Tracker.Count(1), 1);
}

TEST(QmGoresDrownTracker, RescueNeedsNewHookBeforeNextFall)
{
	CQmGoresDrownTracker Tracker;
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, true);
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, true);
	EXPECT_EQ(Tracker.Count(1), 1);
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, false, true);
	Observe(Tracker, 1, true);
	EXPECT_EQ(Tracker.Count(1), 2);
}

TEST(QmGoresDrownTracker, HookStartedWhileFrozenDoesNotRearmAfterRescue)
{
	CQmGoresDrownTracker Tracker;
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, true);
	Observe(Tracker, 1, true, true);
	Observe(Tracker, 1, false, true);
	Observe(Tracker, 1, true, true);
	EXPECT_EQ(Tracker.Count(1), 1);
	Observe(Tracker, 1, false, true);
	Observe(Tracker, 1, false, false);
	Observe(Tracker, 1, false, true);
	Observe(Tracker, 1, true);
	EXPECT_EQ(Tracker.Count(1), 2);
}

TEST(QmGoresDrownTracker, TeammatesHaveIndependentCounts)
{
	CQmGoresDrownTracker Tracker;
	Observe(Tracker, 1, false);
	Observe(Tracker, 2, false);
	Observe(Tracker, 1, true);
	Observe(Tracker, 2, true);
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, false, true);
	Observe(Tracker, 1, true);
	EXPECT_EQ(Tracker.Count(1), 2);
	EXPECT_EQ(Tracker.Count(2), 1);
}

TEST(QmGoresDrownTracker, ChangingDdraceTeamStartsNewCount)
{
	CQmGoresDrownTracker Tracker;
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, true);
	Observe(Tracker, 1, true, false, 2);
	EXPECT_EQ(Tracker.Count(1), 0);
	Observe(Tracker, 1, false, false, 2);
	Observe(Tracker, 1, false, true, 2);
	Observe(Tracker, 1, true, false, 2);
	EXPECT_EQ(Tracker.Count(1), 1);
}

TEST(QmGoresDrownTracker, EnteringAndStayingOnStartPreservesCount)
{
	CQmGoresDrownTracker Tracker;
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, true);
	ASSERT_EQ(Tracker.Count(1), 1);
	ObserveOnStart(Tracker, 1);
	EXPECT_EQ(Tracker.Count(1), 1);
	ObserveOnStart(Tracker, 1);
	EXPECT_EQ(Tracker.Count(1), 1);
}

TEST(QmGoresDrownTracker, LeavingStartClearsOnlyThatPlayersCount)
{
	for(int Team : {static_cast<int>(TEAM_FLOCK), 1})
	{
		SCOPED_TRACE(Team);
		CQmGoresDrownTracker Tracker;
		Observe(Tracker, 1, false, false, Team);
		Observe(Tracker, 2, false, false, Team);
		Observe(Tracker, 1, true, false, Team);
		Observe(Tracker, 2, true, false, Team);
		ASSERT_EQ(Tracker.Count(1), 1);
		ASSERT_EQ(Tracker.Count(2), 1);
		ObserveOnStart(Tracker, 1, Team);
		Observe(Tracker, 1, false, false, Team);
		EXPECT_EQ(Tracker.Count(1), 0);
		EXPECT_EQ(Tracker.Count(2), 1);
	}
}

TEST(QmGoresDrownTracker, FirstFallAfterLeavingStartCountsWithoutNewHook)
{
	CQmGoresDrownTracker Tracker;
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, true);
	ObserveOnStart(Tracker, 1);
	Observe(Tracker, 1, false);
	ASSERT_EQ(Tracker.Count(1), 0);
	Observe(Tracker, 1, true);
	EXPECT_EQ(Tracker.Count(1), 1);
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, true);
	EXPECT_EQ(Tracker.Count(1), 1);
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, false, true);
	Observe(Tracker, 1, true);
	EXPECT_EQ(Tracker.Count(1), 2);
}

TEST(QmGoresDrownTracker, LeavingStartWhileFrozenEstablishesNewBaseline)
{
	CQmGoresDrownTracker Tracker;
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, true);
	ASSERT_EQ(Tracker.Count(1), 1);
	ObserveOnStart(Tracker, 1);
	Observe(Tracker, 1, true);
	EXPECT_EQ(Tracker.Count(1), 0);
	Observe(Tracker, 1, true);
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, true);
	EXPECT_EQ(Tracker.Count(1), 0);
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, false, true);
	Observe(Tracker, 1, true);
	EXPECT_EQ(Tracker.Count(1), 1);
}

TEST(QmGoresDrownTracker, ReturningToStartClearsCountOnlyOnNextDeparture)
{
	CQmGoresDrownTracker Tracker;
	ObserveOnStart(Tracker, 1);
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, true);
	ASSERT_EQ(Tracker.Count(1), 1);
	Observe(Tracker, 1, true);
	EXPECT_EQ(Tracker.Count(1), 1);
	ObserveOnStart(Tracker, 1);
	EXPECT_EQ(Tracker.Count(1), 1);
	Observe(Tracker, 1, false);
	EXPECT_EQ(Tracker.Count(1), 0);
	Observe(Tracker, 1, true);
	EXPECT_EQ(Tracker.Count(1), 1);
}

TEST(QmGoresDrownTracker, MissingCharacterDoesNotImplyLeavingStart)
{
	CQmGoresDrownTracker Tracker;
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, true);
	ObserveOnStart(Tracker, 1);
	Tracker.Observe(1, true, "player", "clan", 1, false, false, false, false, true);
	EXPECT_EQ(Tracker.Count(1), 1);
	Observe(Tracker, 1, false);
	EXPECT_EQ(Tracker.Count(1), 1);
	ObserveOnStart(Tracker, 1);
	Observe(Tracker, 1, false);
	EXPECT_EQ(Tracker.Count(1), 0);
}

TEST(QmGoresDrownTracker, ReusedClientIdCannotInheritDepartedPlayersCount)
{
	CQmGoresDrownTracker Tracker;
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, true);
	Tracker.Observe(1, false, "player", "clan", 1, false, false, false, false, true);
	Observe(Tracker, 1, true);
	EXPECT_EQ(Tracker.Count(1), 0);
}

TEST(QmGoresDrownTracker, IdentityChangeCannotInheritPreviousCount)
{
	CQmGoresDrownTracker Tracker;
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, true);
	Tracker.Observe(1, true, "replacement", "clan", 1, true, true, false, false, true);
	EXPECT_EQ(Tracker.Count(1), 0);
}

TEST(QmGoresDrownTracker, MissingCharacterKeepsCountAndRebuildsFreezeBaseline)
{
	CQmGoresDrownTracker Tracker;
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, true);
	Tracker.Observe(1, true, "player", "clan", 1, false, false, false, false, true);
	EXPECT_EQ(Tracker.Count(1), 1);
	Observe(Tracker, 1, true);
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, true);
	EXPECT_EQ(Tracker.Count(1), 1);
}

TEST(QmGoresDrownTracker, ResetClearsCountsAndFirstObservationState)
{
	CQmGoresDrownTracker Tracker;
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, true);
	Tracker.Reset();
	EXPECT_EQ(Tracker.Count(1), 0);
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, true);
	EXPECT_EQ(Tracker.Count(1), 1);
}

TEST(QmGoresDrownTracker, BoardHidesOutsideGoresOrWithoutLocalPlayer)
{
	for(bool IncludeTeamZero : {false, true})
	{
		SCOPED_TRACE(IncludeTeamZero);
		EXPECT_FALSE(CQmGoresDrownTracker::IsBoardVisible(false, true, 1, IncludeTeamZero));
		EXPECT_FALSE(CQmGoresDrownTracker::IsBoardVisible(false, true, TEAM_FLOCK, IncludeTeamZero));
		EXPECT_FALSE(CQmGoresDrownTracker::IsBoardVisible(true, false, 1, IncludeTeamZero));
		EXPECT_FALSE(CQmGoresDrownTracker::IsBoardVisible(true, true, -1, IncludeTeamZero));
		EXPECT_FALSE(CQmGoresDrownTracker::IsBoardVisible(true, true, NUM_DDRACE_TEAMS, IncludeTeamZero));
		EXPECT_TRUE(CQmGoresDrownTracker::IsBoardVisible(true, true, 1, IncludeTeamZero));
		EXPECT_TRUE(CQmGoresDrownTracker::IsBoardVisible(true, true, NUM_DDRACE_TEAMS - 1, IncludeTeamZero));
	}
}

TEST(QmGoresDrownTracker, InvalidTeamsCannotCountOrMatchWithEitherTeamZeroPolicy)
{
	for(bool IncludeTeamZero : {false, true})
	{
		SCOPED_TRACE(IncludeTeamZero);
		for(int Team : {-1, static_cast<int>(NUM_DDRACE_TEAMS)})
		{
			SCOPED_TRACE(Team);
			CQmGoresDrownTracker Tracker;
			Observe(Tracker, 1, false, false, Team, IncludeTeamZero);
			Observe(Tracker, 1, true, false, Team, IncludeTeamZero);
			EXPECT_EQ(Tracker.Count(1), 0);
			EXPECT_FALSE(CQmGoresDrownTracker::IsSameTrackedTeam(Team, Team, IncludeTeamZero));
		}
	}
}

TEST(QmGoresDrownTracker, MovingBetweenTeamZeroAndNonZeroStartsNewBaseline)
{
	CQmGoresDrownTracker Tracker;
	Observe(Tracker, 1, false, false, TEAM_FLOCK);
	Observe(Tracker, 1, true, false, TEAM_FLOCK);
	ASSERT_EQ(Tracker.Count(1), 1);
	Observe(Tracker, 1, true);
	EXPECT_EQ(Tracker.Count(1), 0);
	Observe(Tracker, 1, false);
	Observe(Tracker, 1, false, true);
	Observe(Tracker, 1, true);
	ASSERT_EQ(Tracker.Count(1), 1);
	Observe(Tracker, 1, true, false, TEAM_FLOCK);
	EXPECT_EQ(Tracker.Count(1), 0);
	Observe(Tracker, 1, false, false, TEAM_FLOCK);
	Observe(Tracker, 1, false, true, TEAM_FLOCK);
	Observe(Tracker, 1, true, false, TEAM_FLOCK);
	EXPECT_EQ(Tracker.Count(1), 1);
}

TEST(QmGoresDrownTracker, VisibleRowsKeepHighestCountsAndBreakTiesByClientId)
{
	CQmGoresDrownTracker::CBoardRanking Ranking;
	CQmGoresDrownTracker::SEntry aEntries[] = {{3, 1}, {7, 4}, {2, 4}, {1, 2}, {4, 6}};
	auto Rows = Ranking.Visible(aEntries, 2);
	ASSERT_EQ(Rows.size(), 2u);
	EXPECT_EQ(Rows[0].m_ClientId, 4);
	EXPECT_EQ(Rows[1].m_ClientId, 2);
	Rows = Ranking.Visible(aEntries, 9);
	ASSERT_EQ(Rows.size(), 5u);
	EXPECT_EQ(Rows[2].m_ClientId, 7);
	EXPECT_TRUE(Ranking.Visible({}, 4).empty());
}

TEST(QmGoresDrownTracker, VisibleRowsRespectBoardLimits)
{
	CQmGoresDrownTracker::CBoardRanking Ranking;
	CQmGoresDrownTracker::SEntry aEntries[17];
	for(int Id = 0; Id < 17; ++Id)
		aEntries[Id] = {Id, Id};
	EXPECT_EQ(Ranking.Visible(aEntries, 0).size(), 1u);
	const auto Rows = Ranking.Visible(aEntries, 17);
	ASSERT_EQ(Rows.size(), 16u);
	EXPECT_EQ(Rows.front().m_ClientId, 16);
	EXPECT_EQ(Rows.back().m_ClientId, 1);
}

TEST(QmGoresDrownTracker, RankingRefreshesWhenScoresOrTeammatesChange)
{
	CQmGoresDrownTracker::CBoardRanking Ranking;
	CQmGoresDrownTracker::SEntry aEntries[] = {{1, 3}, {2, 2}};
	auto CheckLeader = [&](int ExpectedClientId) {
		const auto Rows = Ranking.Visible(aEntries, 1);
		ASSERT_EQ(Rows.size(), 1u);
		EXPECT_EQ(Rows[0].m_ClientId, ExpectedClientId);
	};
	CheckLeader(1);
	CheckLeader(1);
	aEntries[1].m_Count = 4;
	CheckLeader(2);
	aEntries[1].m_ClientId = 3;
	CheckLeader(3);
}

TEST(QmGoresDrownTracker, FullRosterKeepsLateLeadersWhenChangingRowsAndReturningToPreview)
{
	CQmGoresDrownTracker::CBoardRanking Ranking;
	CQmGoresDrownTracker::SEntry aEntries[MAX_CLIENTS];
	for(int Id = 0; Id < MAX_CLIENTS; ++Id)
		aEntries[Id] = {Id, Id == MAX_CLIENTS - 1 ? 4 : 2};
	const auto Short = Ranking.Visible(aEntries, 3);
	ASSERT_EQ(Short.size(), 3u);
	EXPECT_EQ(Short[0].m_ClientId, MAX_CLIENTS - 1);
	EXPECT_EQ(Short[1].m_ClientId, 0);
	EXPECT_EQ(Short[2].m_ClientId, 1);
	const auto Long = Ranking.Visible(aEntries, 16);
	ASSERT_EQ(Long.size(), 16u);
	EXPECT_EQ(Long.back().m_ClientId, 14);
	EXPECT_EQ(aEntries[0].m_ClientId, 0);
	const CQmGoresDrownTracker::SEntry aDemo[] = {{-1, 0}};
	const auto Preview = Ranking.Visible(aDemo, 8);
	ASSERT_EQ(Preview.size(), 1u);
	EXPECT_EQ(Preview.front().m_ClientId, -1);
}
