#include <game/client/components/qmclient/scoreboard_team_modes.h>

#include <gtest/gtest.h>

namespace
{
	using TModes = std::array<SQmScoreboardTeamModeState, NUM_DDRACE_TEAMS>;
	using TPresence = std::array<bool, NUM_DDRACE_TEAMS>;
}

TEST(QmScoreboardTeamModeLifecycle, DisbandThenTeamIdReuseDoesNotRestoreOldIcons)
{
	constexpr int Team = 3;
	TModes Modes{}, Cached{};
	TPresence Present{};
	Present[Team] = true;
	AccumulateQmScoreboardTeamModeState(Modes[Team], true, CHARACTERFLAG_PRACTICE_MODE | CHARACTERFLAG_LOCK_MODE);
	CacheAndRestoreQmScoreboardTeamModes(Modes, Present, Cached);
	ASSERT_TRUE(Cached[Team].Practice());
	Modes = {};
	Present = {};
	CacheAndRestoreQmScoreboardTeamModes(Modes, Present, Cached);
	EXPECT_FALSE(Cached[Team].m_Known);
	EXPECT_EQ(Cached[Team].m_Flags, 0);
	Present[Team] = true;
	CacheAndRestoreQmScoreboardTeamModes(Modes, Present, Cached);
	EXPECT_FALSE(Modes[Team].m_Known);
	EXPECT_FALSE(Modes[Team].Practice());
	EXPECT_FALSE(Modes[Team].Locked());
}

TEST(QmScoreboardTeamModeLifecycle, FilteredRowsLeaveOtherTeamCachesUntouched)
{
	TModes Modes{}, Cached{};
	TPresence Present{};
	Present[2] = Present[4] = true;
	AccumulateQmScoreboardTeamModeState(Modes[2], true, CHARACTERFLAG_PRACTICE_MODE);
	AccumulateQmScoreboardTeamModeState(Modes[4], true, CHARACTERFLAG_LOCK_MODE);
	CacheAndRestoreQmScoreboardTeamModes(Modes, Present, Cached);
	TModes RedRows{}, BlueRows{};
	TPresence RedPresent{}, BluePresent{};
	RedPresent[2] = true;
	BluePresent[4] = true;
	RestoreQmScoreboardTeamModes(RedRows, RedPresent, Cached);
	RestoreQmScoreboardTeamModes(BlueRows, BluePresent, Cached);
	EXPECT_TRUE(RedRows[2].Practice());
	EXPECT_FALSE(RedRows[4].m_Known);
	EXPECT_TRUE(BlueRows[4].Locked());
	EXPECT_FALSE(BlueRows[2].m_Known);
	EXPECT_TRUE(Cached[2].Practice());
	EXPECT_TRUE(Cached[4].Locked());
}

TEST(QmScoreboardTeamModeLifecycle, PartialKnownRowFlagsDoNotReplaceCompleteTeamAggregation)
{
	constexpr int Team = 3;
	TModes Modes{}, Cached{};
	TPresence Present{};
	Present[Team] = true;
	AccumulateQmScoreboardTeamModeState(Modes[Team], true, CHARACTERFLAG_PRACTICE_MODE | CHARACTERFLAG_LOCK_MODE);
	CacheAndRestoreQmScoreboardTeamModes(Modes, Present, Cached);
	TModes Filtered{};
	AccumulateQmScoreboardTeamModeState(Filtered[Team], true, CHARACTERFLAG_PRACTICE_MODE);
	RestoreQmScoreboardTeamModes(Filtered, Present, Cached);
	EXPECT_FALSE(Filtered[Team].Locked());
	EXPECT_TRUE(Cached[Team].Locked());
	Modes = {};
	CacheAndRestoreQmScoreboardTeamModes(Modes, Present, Cached);
	EXPECT_TRUE(Modes[Team].Practice());
	EXPECT_TRUE(Modes[Team].Locked());
}

TEST(QmScoreboardTeamModeLifecycle, ConfirmedModeClearOverridesCachedIconsWhenCharactersDisappear)
{
	constexpr int Team = 3;
	TModes Modes{}, Cached{};
	TPresence Present{};
	Present[Team] = true;
	AccumulateQmScoreboardTeamModeState(Modes[Team], true, CHARACTERFLAG_PRACTICE_MODE | CHARACTERFLAG_TEAM0_MODE | CHARACTERFLAG_LOCK_MODE);
	CacheAndRestoreQmScoreboardTeamModes(Modes, Present, Cached);
	Modes = {};
	AccumulateQmScoreboardTeamModeState(Modes[Team], true, 0);
	CacheAndRestoreQmScoreboardTeamModes(Modes, Present, Cached);
	Modes = {};
	CacheAndRestoreQmScoreboardTeamModes(Modes, Present, Cached);
	EXPECT_TRUE(Modes[Team].m_Known);
	EXPECT_EQ(Modes[Team].m_Flags, 0);
}

TEST(QmScoreboardTeamModeLifecycle, FilterHidingWholeTeamKeepsCacheUntilCompleteSnapshotConfirmsAbsence)
{
	constexpr int Team = NUM_DDRACE_TEAMS - 1;
	TModes Modes{}, Cached{};
	TPresence Present{};
	Present[Team] = true;
	AccumulateQmScoreboardTeamModeState(Modes[Team], true, CHARACTERFLAG_LOCK_MODE);
	CacheAndRestoreQmScoreboardTeamModes(Modes, Present, Cached);
	Modes = {};
	Present = {};
	RestoreQmScoreboardTeamModes(Modes, Present, Cached);
	EXPECT_FALSE(Modes[Team].m_Known);
	EXPECT_TRUE(Cached[Team].Locked());
	Present[Team] = true;
	RestoreQmScoreboardTeamModes(Modes, Present, Cached);
	EXPECT_TRUE(Modes[Team].Locked());
	Modes = {};
	Present = {};
	CacheAndRestoreQmScoreboardTeamModes(Modes, Present, Cached);
	EXPECT_FALSE(Cached[Team].m_Known);
}

TEST(QmScoreboardTeamModeLifecycle, SourceBoundariesSurviveDeathGroupingAndColumnSplits)
{
	CScoreboardPlayerRowPlan Plan;
	Plan.Begin();
	Plan.Add(7, TEAM_FLOCK, false, false, 0);
	Plan.Add(8, 2, false, true, CHARACTERFLAG_LOCK_MODE);
	Plan.Add(5, 2, true, false, 0);
	Plan.Add(6, 3, true, false, 0);
	Plan.Add(3, 3, false, true, 0);
	const int Carry = Plan.Finish({}, [](int) { return false; });

	ASSERT_EQ(Plan.m_Count, 5);
	EXPECT_EQ(Plan.Row(0).m_ClientId, 7);
	EXPECT_EQ(Plan.Row(1).m_ClientId, 8);
	EXPECT_EQ(Plan.Row(2).m_ClientId, 3);
	EXPECT_EQ(Plan.Row(3).m_ClientId, 5);
	EXPECT_EQ(Plan.Row(4).m_ClientId, 6);
	EXPECT_FALSE(Plan.Row(1).m_EndsTeam);
	EXPECT_TRUE(Plan.Row(2).m_EndsTeam);
	EXPECT_EQ(Plan.Row(2).m_TeamSize, 2);
	EXPECT_TRUE(Plan.Row(3).m_HasIcons);
	EXPECT_FALSE(Plan.Row(4).m_EndsTeam);
	EXPECT_EQ(Carry, 1);
	EXPECT_EQ(Plan.Counts(0, 2).m_Labels, 0);
	EXPECT_EQ(Plan.Counts(2, 5).m_Labels, 2);
	EXPECT_EQ(Plan.Counts(2, 5).m_Icons, 1);
	EXPECT_EQ(Plan.Counts(3, 3).m_Icons, 0);

	CScoreboardPlayerRowPlan Blue;
	for(int Initial : {Carry, 0})
	{
		Blue.Begin();
		Blue.Add(1, 4, false, false, 0);
		EXPECT_EQ(Blue.Finish({}, [](int) { return false; }, Initial), 0);
		EXPECT_EQ(Blue.Row(0).m_TeamSize, Initial + 1);
	}
}

TEST(QmScoreboardTeamModeLifecycle, RankAndIconChangesKeepGeometryButShowCurrentPlayersAndFlags)
{
	CScoreboardPlayerRowPlan Plan;
	const auto Publish = [&](int First, int Last, bool Dead, int Flags) {
		Plan.Begin();
		Plan.Add(First, 4, Dead, true, Flags);
		Plan.Add(Last, 4, false, false, 0);
		Plan.Finish({}, [](int) { return false; });
	};
	Publish(1, 7, false, CHARACTERFLAG_LOCK_MODE);
	const auto Original = Plan.LayoutRevision();
	ASSERT_TRUE(Plan.Row(1).m_HasIcons);
	Publish(7, 1, false, CHARACTERFLAG_PRACTICE_MODE);
	EXPECT_EQ(Plan.LayoutRevision(), Original);
	EXPECT_EQ(Plan.Row(0).m_ClientId, 7);
	EXPECT_EQ(Plan.Row(1).m_ClientId, 1);
	EXPECT_TRUE(Plan.m_aTeamModes[4].Practice());
	EXPECT_FALSE(Plan.m_aTeamModes[4].Locked());
	Publish(7, 1, false, 0);
	EXPECT_NE(Plan.LayoutRevision(), Original);
	EXPECT_EQ(Plan.Counts(0, 2).m_Icons, 0);
	const auto NoIcons = Plan.LayoutRevision();
	Publish(7, 1, true, 0);
	EXPECT_NE(Plan.LayoutRevision(), NoIcons);
	EXPECT_TRUE(Plan.Row(1).m_Dead);
	EXPECT_EQ(Plan.Row(1).m_ClientId, 7);
}

TEST(QmScoreboardTeamModeLifecycle, DisappearingCharactersAndEmptyRosterRefreshTheLabelBudget)
{
	CScoreboardPlayerRowPlan Plan;
	TModes Cached{};
	AccumulateQmScoreboardTeamModeState(Cached[5], true, CHARACTERFLAG_PRACTICE_MODE);
	Plan.Begin();
	Plan.Add(3, 5, false, false, 0);
	Plan.Add(4, TEAM_SUPER, false, false, 0);
	Plan.Finish(Cached, [](int Team) { return Team == TEAM_SUPER; });
	EXPECT_EQ(Plan.Counts(0, 2).m_Icons, 2);
	EXPECT_TRUE(Plan.m_aTeamModes[5].Practice());
	EXPECT_TRUE(Plan.m_aTeamModes[TEAM_SUPER].Locked());

	Plan.Begin();
	Plan.Finish({}, [](int) { return false; });
	EXPECT_EQ(Plan.m_Count, 0);
	EXPECT_EQ(Plan.Counts(0, 0).m_Icons, 0);
	Plan.Begin();
	Plan.Add(4, 5, false, false, 0);
	Plan.Finish({}, [](int) { return false; });
	EXPECT_EQ(Plan.Counts(0, 1).m_Labels, 1);
	EXPECT_EQ(Plan.Counts(0, 1).m_Icons, 0);
	EXPECT_FALSE(Plan.m_aTeamModes[5].m_Known);
}

TEST(QmScoreboardTeamModeLifecycle, FullRosterCarriesOneTeamAcrossAllThreeDisplayColumns)
{
	CScoreboardPlayerRowPlan Plan;
	Plan.Begin();
	for(int Id = 0; Id < MAX_CLIENTS; ++Id)
		Plan.Add(Id, 5, false, Id == 0, CHARACTERFLAG_LOCK_MODE);
	Plan.Finish({}, [](int) { return false; });
	ASSERT_EQ(Plan.m_Count, MAX_CLIENTS);
	EXPECT_EQ(Plan.Counts(0, 43).m_Labels, 0);
	EXPECT_EQ(Plan.Counts(43, 86).m_Labels, 0);
	EXPECT_EQ(Plan.Counts(86, MAX_CLIENTS).m_Labels, 1);
	EXPECT_EQ(Plan.Counts(86, MAX_CLIENTS).m_Icons, 1);
	EXPECT_EQ(Plan.Row(MAX_CLIENTS - 1).m_TeamSize, MAX_CLIENTS);

	Plan.Begin();
	Plan.Add(MAX_CLIENTS - 1, TEAM_FLOCK, false, false, 0);
	Plan.Finish({}, [](int) { return false; });
	EXPECT_EQ(Plan.m_Count, 1);
	EXPECT_EQ(Plan.Counts(0, 1).m_Labels, 0);
	EXPECT_EQ(Plan.Row(0).m_ClientId, MAX_CLIENTS - 1);
}
