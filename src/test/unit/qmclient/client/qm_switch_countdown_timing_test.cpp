#include <game/client/components/hud_media_island_logic.h>

#include <gtest/gtest.h>

#include <limits>

namespace
{
	constexpr int Max = std::numeric_limits<int>::max();
	constexpr int Min = std::numeric_limits<int>::min();
	struct SMapQuery
	{
		int m_Calls = 0;
		int m_Result = 17;
		vec2 m_Position{};
		int GetPureMapIndex(vec2 Position)
		{
			++m_Calls;
			m_Position = Position;
			return m_Result;
		}
	};
}

TEST(QmSwitchCountdownTiming, NormalTriggerRetainsTheExtraTickAndOwner)
{
	SHudSwitchCountdownTracker Tracker;
	ASSERT_TRUE(Tracker.Track(1, 2, 100, 3, 50, 7, 1));
	EXPECT_EQ(Tracker.Entry(1, 2).m_EndTick, 251);
	EXPECT_EQ(Tracker.Entry(1, 2).m_TouchTick, 100);
	EXPECT_EQ(Tracker.Entry(1, 2).m_ClientId, 7);
	EXPECT_EQ(Tracker.Entry(1, 2).m_Connection, 1);
}

TEST(QmSwitchCountdownTiming, IdleTrackerDoesNotVisitEmptyEntriesAndCanRearm)
{
	SHudSwitchCountdownTracker Tracker;
	int Checks = 0;
	const auto Expire = [&](int, int, int64_t) {
		++Checks;
		return true;
	};
	EXPECT_TRUE(Tracker.Empty());
	EXPECT_FALSE(Tracker.TracksTeam(-1));
	EXPECT_FALSE(Tracker.TracksTeam(NUM_DDRACE_TEAMS));
	EXPECT_FALSE(Tracker.Track(1, 0, 100, 3, 50, 7, 0));
	Tracker.RemoveExpired(Expire);
	EXPECT_EQ(Checks, 0);
	ASSERT_TRUE(Tracker.Track(0, 255, 100, 3, 50, 7, 0));
	EXPECT_TRUE(Tracker.TracksTeam(0));
	Tracker.RemoveExpired(Expire);
	Tracker.RemoveExpired(Expire);
	EXPECT_EQ(Checks, 1);
	EXPECT_TRUE(Tracker.Empty());
	EXPECT_EQ(Tracker.Entry(0, 255).m_EndTick, 0);
	EXPECT_EQ(Tracker.Entry(0, 255).m_TouchTick, 0);
	EXPECT_EQ(Tracker.Entry(0, 255).m_ClientId, -1);
	EXPECT_EQ(Tracker.Entry(0, 255).m_Connection, -1);
	ASSERT_TRUE(Tracker.Track(0, 255, 250, 1, 50, 8, 1));
	EXPECT_TRUE(Tracker.TracksTeam(0));
	Tracker.Reset();
	EXPECT_TRUE(Tracker.Empty());
}

TEST(QmSwitchCountdownTiming, RetouchAndTeamChangeKeepOnlyLiveOwnersAndUnexpiredDeadlines)
{
	SHudSwitchCountdownTracker Tracker;
	constexpr int Last = NUM_DDRACE_TEAMS - 1;
	ASSERT_TRUE(Tracker.Track(0, 1, 100, 2, 50, 7, 0));
	ASSERT_TRUE(Tracker.Track(0, 2, 100, 4, 50, 8, 1));
	ASSERT_TRUE(Tracker.Track(0, 2, 100, 4, 50, 7, 0));
	ASSERT_TRUE(Tracker.Track(Last, 255, 100, 4, 50, 8, 1));
	ASSERT_TRUE(Tracker.Track(Last, 1, Max, 255, 50, 7, 0));
	int Checks = 0;
	Tracker.RemoveExpired([&](int Conn, int ClientId, int64_t EndTick) {
		++Checks;
		return Conn != 0 || ClientId != 7 || EndTick <= 201;
	});
	EXPECT_EQ(Checks, 4);
	EXPECT_TRUE(Tracker.TracksTeam(0));
	EXPECT_TRUE(Tracker.TracksTeam(Last));
	EXPECT_EQ(Tracker.Entry(0, 1).m_EndTick, 0);
	EXPECT_EQ(Tracker.Entry(0, 2).m_EndTick, 301);
	EXPECT_EQ(Tracker.Entry(Last, 255).m_EndTick, 0);
	EXPECT_EQ(Tracker.Entry(Last, 1).m_EndTick, INT64_C(2147496398));
	Tracker.RemoveExpired([](int, int, int64_t EndTick) { return EndTick <= 301; });
	EXPECT_FALSE(Tracker.TracksTeam(0));
	EXPECT_TRUE(Tracker.TracksTeam(Last));
}

TEST(QmSwitchCountdownTiming, ZeroDelayStillExpiresOneTickAfterTheTouch)
{
	SHudSwitchCountdownTracker Tracker;
	ASSERT_TRUE(Tracker.Track(1, 2, 100, 0, 50, 7, 0));
	EXPECT_EQ(Tracker.Entry(1, 2).m_EndTick, 101);
}

TEST(QmSwitchCountdownTiming, LateSnapshotTickDoesNotOverflowTheDeadline)
{
	SHudSwitchCountdownTracker Tracker;
	ASSERT_TRUE(Tracker.Track(1, 2, Max, 255, 50, 7, 0));
	EXPECT_EQ(Tracker.Entry(1, 2).m_EndTick, INT64_C(2147496398));
	EXPECT_EQ(Tracker.Entry(1, 2).m_TouchTick, Max);
}

TEST(QmSwitchCountdownTiming, IntegerInputsAreWidenedBeforeBothMultiplyAndAdd)
{
	SHudSwitchCountdownTracker Tracker;
	ASSERT_TRUE(Tracker.Track(1, 2, Max, Max, Max, 7, 0));
	EXPECT_EQ(Tracker.Entry(1, 2).m_EndTick, INT64_C(4611686016279904257));
}

TEST(QmSwitchCountdownTiming, InvalidTrackingDomainDoesNotReplaceTheExistingSlot)
{
	SHudSwitchCountdownTracker Tracker;
	ASSERT_TRUE(Tracker.Track(1, 2, 100, 3, 50, 7, 0));
	EXPECT_FALSE(Tracker.Track(-1, 2, 200, 3, 50, 7, 0));
	EXPECT_FALSE(Tracker.Track(NUM_DDRACE_TEAMS, 2, 200, 3, 50, 7, 0));
	EXPECT_FALSE(Tracker.Track(1, 0, 200, 3, 50, 7, 0));
	EXPECT_FALSE(Tracker.Track(1, 256, 200, 3, 50, 7, 0));
	EXPECT_FALSE(Tracker.Track(1, 2, 200, -1, 50, 7, 0));
	EXPECT_FALSE(Tracker.Track(1, 2, 200, 3, 0, 7, 0));
	EXPECT_FALSE(Tracker.Track(1, 2, 200, 3, 50, MAX_CLIENTS, 0));
	EXPECT_FALSE(Tracker.Track(1, 2, 200, 3, 50, 7, NUM_DUMMIES));
	EXPECT_EQ(Tracker.Entry(1, 2).m_EndTick, 251);
	EXPECT_EQ(Tracker.Entry(1, 2).m_TouchTick, 100);
}

TEST(QmSwitchCountdownTiming, RetouchReplacesOwnerAndDeadlineTogether)
{
	SHudSwitchCountdownTracker Tracker;
	ASSERT_TRUE(Tracker.Track(1, 2, 100, 3, 50, 7, 0));
	ASSERT_TRUE(Tracker.Track(1, 2, 200, 1, 50, 8, 1));
	EXPECT_EQ(Tracker.Entry(1, 2).m_EndTick, 251);
	EXPECT_EQ(Tracker.Entry(1, 2).m_TouchTick, 200);
	EXPECT_EQ(Tracker.Entry(1, 2).m_ClientId, 8);
	EXPECT_EQ(Tracker.Entry(1, 2).m_Connection, 1);
}

TEST(QmSwitchCountdownTiming, ResetClearsWideDeadlinesAndAllOwnerSlots)
{
	SHudSwitchCountdownTracker Tracker;
	ASSERT_TRUE(Tracker.Track(0, 1, Max, 255, 50, 7, 0));
	ASSERT_TRUE(Tracker.Track(NUM_DDRACE_TEAMS - 1, 255, 100, 0, 50, 8, 1));
	Tracker.Reset();
	for(int Team = 0; Team < NUM_DDRACE_TEAMS; ++Team)
		for(int Number = 0; Number < 256; ++Number)
		{
			ASSERT_EQ(Tracker.Entry(Team, Number).m_EndTick, 0);
			ASSERT_EQ(Tracker.Entry(Team, Number).m_TouchTick, 0);
			ASSERT_EQ(Tracker.Entry(Team, Number).m_ClientId, -1);
			ASSERT_EQ(Tracker.Entry(Team, Number).m_Connection, -1);
		}
}

TEST(QmSwitchCountdownTiming, SecondsKeepCeilingAndExactExpiry)
{
	EXPECT_EQ(QmHudSwitchCountdownSecondsLeft(251, 100, 50), 4u);
	EXPECT_EQ(QmHudSwitchCountdownSecondsLeft(251, 201, 50), 1u);
	EXPECT_EQ(QmHudSwitchCountdownSecondsLeft(251, 250, 50), 1u);
	EXPECT_EQ(QmHudSwitchCountdownSecondsLeft(251, 251, 50), 0u);
	EXPECT_EQ(QmHudSwitchCountdownSecondsLeft(251, 252, 50), 0u);
}

TEST(QmSwitchCountdownTiming, WideRemainingIntervalDoesNotNarrowBeforeCeiling)
{
	EXPECT_EQ(QmHudSwitchCountdownSecondsLeft(INT64_C(2147496398), Min, 50), UINT64_C(85899601));
}

TEST(QmSwitchCountdownTiming, InvalidTickSpeedHasNoVisibleSeconds)
{
	EXPECT_EQ(QmHudSwitchCountdownSecondsLeft(251, 100, 0), 0u);
	EXPECT_EQ(QmHudSwitchCountdownSecondsLeft(251, 100, -1), 0u);
}

TEST(QmSwitchCountdownTiming, SecondsCanRepresentTheCompleteAcceptedEndTickDomain)
{
	EXPECT_EQ(QmHudSwitchCountdownSecondsLeft(std::numeric_limits<int64_t>::max(), Min, 1), UINT64_C(9223372039002259455));
}

TEST(QmSwitchCountdownTiming, InvalidPositionDoesNotEnterTheMapQuery)
{
	SMapQuery Query;
	const float Inf = std::numeric_limits<float>::infinity();
	for(vec2 Position : {vec2(static_cast<float>(Max), 0), vec2(0, Inf), vec2(std::numeric_limits<float>::quiet_NaN(), 0), vec2(std::nextafter(static_cast<float>(Min), -Inf), 0)})
		EXPECT_EQ(QmHudSwitchCountdownMapIndex(Query, Position), -1);
	EXPECT_EQ(Query.m_Calls, 0);
}

TEST(QmSwitchCountdownTiming, ValidPositionKeepsTheOriginalMapQueryAndCoordinates)
{
	SMapQuery Query;
	for(vec2 Position : {vec2(48.25f, -10.5f), vec2(2147483520.0f, 0), vec2(static_cast<float>(Min), 0)})
	{
		EXPECT_EQ(QmHudSwitchCountdownMapIndex(Query, Position), 17);
		EXPECT_EQ(Query.m_Position, Position);
	}
	EXPECT_EQ(Query.m_Calls, 3);
}

TEST(QmSwitchCountdownTiming, MissingMapIndexKeepsItsOriginalFailureResult)
{
	SMapQuery Query;
	Query.m_Result = -1;
	EXPECT_EQ(QmHudSwitchCountdownMapIndex(Query, vec2(48, 48)), -1);
	EXPECT_EQ(Query.m_Calls, 1);
}

TEST(QmSwitchCountdownTiming, TeamRangesStaySortedAfterRetouchExpiryAndReconnect)
{
	SHudSwitchCountdownTracker Tracker;
	ASSERT_TRUE(Tracker.Track(2, 3, 100, 2, 50, 4, 0));
	ASSERT_TRUE(Tracker.Track(1, 255, 101, 2, 50, 4, 0));
	ASSERT_TRUE(Tracker.Track(1, 4, 101, 3, 50, 5, 1));
	ASSERT_TRUE(Tracker.Track(1, 4, 102, 2, 50, 4, 0));
	ASSERT_TRUE(Tracker.Track(0, 1, 100, 2, 50, 5, 1));
	const auto Entries = Tracker.TeamEntries(1);
	ASSERT_EQ(Entries.size(), 2u);
	EXPECT_EQ(Entries[0].m_Number, 4);
	EXPECT_EQ(Entries[0].m_ClientId, 4);
	EXPECT_EQ(Entries[1].m_Number, 255);
	Tracker.RemoveExpired([](int Conn, int, int64_t End) { return Conn == 1 || End <= 202; });
	ASSERT_EQ(Tracker.TeamEntries(1).size(), 1u);
	EXPECT_EQ(Tracker.TeamEntries(1).front().m_Number, 4);
	EXPECT_TRUE(Tracker.TeamEntries(0).empty());
	EXPECT_TRUE(Tracker.TeamEntries(2).empty());
	Tracker.Reset();
	ASSERT_TRUE(Tracker.Track(1, 4, 3, 0, 50, 6, 1));
	EXPECT_EQ(Tracker.Entry(1, 4).m_ClientId, 6);
	EXPECT_EQ(Tracker.Entry(1, 4).m_EndTick, 4);
}
