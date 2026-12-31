#include <game/mapitems.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>
#include <test/support/prediction_world.h>

#include <limits>

namespace
{
	class PredictionSwitchState : public ::testing::Test
	{
	protected:
		CPredictionTestWorld m_World;

		void SetUp() override
		{
			m_World.EditSwitchers().resize(3);
			for(auto &Switcher : m_World.EditSwitchers())
			{
				Switcher.m_Initial = true;
				for(int Team = 0; Team < NUM_DDRACE_TEAMS; ++Team)
				{
					Switcher.m_aStatus[Team] = true;
					Switcher.m_aEndTick[Team] = 123;
					Switcher.m_aType[Team] = TILE_SWITCHOPEN;
					Switcher.m_aLastUpdateTick[Team] = 70;
				}
			}
		}

		void ExpectUnchanged(const std::vector<SSwitchers> &Before, int UpdatedNumber = -1, int UpdatedTeam = -1)
		{
			ASSERT_EQ(m_World.Switchers().size(), Before.size());
			for(size_t Number = 0; Number < Before.size(); ++Number)
			{
				SCOPED_TRACE(Number);
				const auto &Actual = m_World.Switchers()[Number];
				EXPECT_EQ(Actual.m_Initial, Before[Number].m_Initial);
				for(int Team = 0; Team < NUM_DDRACE_TEAMS; ++Team)
				{
					if(static_cast<int>(Number) == UpdatedNumber && Team == UpdatedTeam)
						continue;
					SCOPED_TRACE(Team);
					EXPECT_EQ(Actual.m_aStatus[Team], Before[Number].m_aStatus[Team]);
					EXPECT_EQ(Actual.m_aEndTick[Team], Before[Number].m_aEndTick[Team]);
					EXPECT_EQ(Actual.m_aType[Team], Before[Number].m_aType[Team]);
					EXPECT_EQ(Actual.m_aLastUpdateTick[Team], Before[Number].m_aLastUpdateTick[Team]);
				}
			}
		}
	};
}

TEST_F(PredictionSwitchState, PermanentOpenClearsOldDeadline)
{
	m_World.EditSwitchers()[1].m_aStatus[2] = false;
	ASSERT_TRUE(m_World.TrySetSwitchState(1, 2, TILE_SWITCHOPEN, 255));
	const auto &Switcher = m_World.Switchers()[1];
	EXPECT_TRUE(Switcher.m_aStatus[2]);
	EXPECT_EQ(Switcher.m_aEndTick[2], 0);
	EXPECT_EQ(Switcher.m_aType[2], TILE_SWITCHOPEN);
	EXPECT_EQ(Switcher.m_aLastUpdateTick[2], 100);
}

TEST_F(PredictionSwitchState, PermanentCloseClearsOldDeadline)
{
	ASSERT_TRUE(m_World.TrySetSwitchState(1, 2, TILE_SWITCHCLOSE, -1));
	const auto &Switcher = m_World.Switchers()[1];
	EXPECT_FALSE(Switcher.m_aStatus[2]);
	EXPECT_EQ(Switcher.m_aEndTick[2], 0);
	EXPECT_EQ(Switcher.m_aType[2], TILE_SWITCHCLOSE);
	EXPECT_EQ(Switcher.m_aLastUpdateTick[2], 100);
}

TEST_F(PredictionSwitchState, MixedTeamsExpireIndependentlyAfterCopy)
{
	ASSERT_TRUE(m_World.TrySetSwitchState(1, TEAM_FLOCK, TILE_SWITCHTIMEDOPEN, 0));
	ASSERT_TRUE(m_World.TrySetSwitchState(1, 1, TILE_SWITCHTIMEDCLOSE, 1));
	ASSERT_TRUE(m_World.TrySetSwitchState(1, 2, TILE_SWITCHTIMEDOPEN, 0));
	ASSERT_TRUE(m_World.TrySetSwitchState(1, TEAM_SUPER, TILE_SWITCHTIMEDCLOSE, 0));
	CPredictionTestWorld Copy;
	ASSERT_TRUE(Copy.CopyWorld(&m_World));
	Copy.m_GameTick = 101;
	Copy.Tick();
	const auto &State = Copy.Switchers()[1];
	EXPECT_EQ(State.m_aType[TEAM_FLOCK], TILE_SWITCHCLOSE);
	EXPECT_EQ(State.m_aType[1], TILE_SWITCHTIMEDCLOSE);
	EXPECT_EQ(State.m_aType[2], TILE_SWITCHCLOSE);
	EXPECT_EQ(State.m_aType[TEAM_SUPER], TILE_SWITCHOPEN);
	EXPECT_EQ(State.m_aEndTick[TEAM_SUPER], 0);
	EXPECT_TRUE(State.m_aStatus[TEAM_SUPER]);
	EXPECT_EQ(m_World.Switchers()[1].m_aType[TEAM_SUPER], TILE_SWITCHTIMEDCLOSE);
	Copy.m_GameTick = 151;
	Copy.Tick();
	EXPECT_TRUE(State.m_aStatus[1]);
	EXPECT_EQ(State.m_aEndTick[1], 0);
	EXPECT_EQ(State.m_aEndTick[3], 123);
}

TEST_F(PredictionSwitchState, TimedOpenAtZeroDelayRemainsOpenUntilNextTick)
{
	ASSERT_TRUE(m_World.TrySetSwitchState(1, 2, TILE_SWITCHTIMEDOPEN, 0));
	m_World.Tick();
	ASSERT_TRUE(m_World.Switchers()[1].m_aStatus[2]);
	EXPECT_EQ(m_World.Switchers()[1].m_aEndTick[2], 101);
	m_World.m_GameTick = 101;
	m_World.Tick();
	EXPECT_FALSE(m_World.Switchers()[1].m_aStatus[2]);
	EXPECT_EQ(m_World.Switchers()[1].m_aEndTick[2], 0);
	EXPECT_EQ(m_World.Switchers()[1].m_aType[2], TILE_SWITCHCLOSE);
	EXPECT_EQ(m_World.Switchers()[1].m_aLastUpdateTick[2], 100);
}

TEST_F(PredictionSwitchState, TimedCloseReopensExactlyAtDeadline)
{
	ASSERT_TRUE(m_World.TrySetSwitchState(1, 2, TILE_SWITCHTIMEDCLOSE, 2));
	m_World.m_GameTick = 200;
	m_World.Tick();
	ASSERT_FALSE(m_World.Switchers()[1].m_aStatus[2]);
	EXPECT_EQ(m_World.Switchers()[1].m_aEndTick[2], 201);
	m_World.m_GameTick = 201;
	m_World.Tick();
	EXPECT_TRUE(m_World.Switchers()[1].m_aStatus[2]);
	EXPECT_EQ(m_World.Switchers()[1].m_aType[2], TILE_SWITCHOPEN);
	EXPECT_EQ(m_World.Switchers()[1].m_aLastUpdateTick[2], 100);
}

TEST_F(PredictionSwitchState, OverflowingTimedOpenKeepsWholeSwitchTable)
{
	m_World.m_GameTick = std::numeric_limits<int>::max();
	const auto Before = m_World.Switchers();
	EXPECT_FALSE(m_World.TrySetSwitchState(1, 2, TILE_SWITCHTIMEDOPEN, 0));
	ExpectUnchanged(Before);
}

TEST_F(PredictionSwitchState, OverflowingTimedCloseKeepsWholeSwitchTable)
{
	m_World.m_GameTick = std::numeric_limits<int>::max() - 50;
	const auto Before = m_World.Switchers();
	EXPECT_FALSE(m_World.TrySetSwitchState(1, 2, TILE_SWITCHTIMEDCLOSE, 1));
	ExpectUnchanged(Before);
}

TEST_F(PredictionSwitchState, ExactMaximumDeadlineExpiresNormally)
{
	m_World.m_GameTick = std::numeric_limits<int>::max() - 1;
	ASSERT_TRUE(m_World.TrySetSwitchState(1, 2, TILE_SWITCHTIMEDOPEN, 0));
	EXPECT_EQ(m_World.Switchers()[1].m_aEndTick[2], std::numeric_limits<int>::max());
	m_World.m_GameTick = std::numeric_limits<int>::max();
	m_World.Tick();
	EXPECT_FALSE(m_World.Switchers()[1].m_aStatus[2]);
}

TEST_F(PredictionSwitchState, FullMapDelayCanReachExactMaximumDeadline)
{
	m_World.m_GameTick = std::numeric_limits<int>::max() - 12751;
	ASSERT_TRUE(m_World.TrySetSwitchState(1, 2, TILE_SWITCHTIMEDCLOSE, 255));
	EXPECT_EQ(m_World.Switchers()[1].m_aEndTick[2], std::numeric_limits<int>::max());
}

TEST_F(PredictionSwitchState, PermanentSwitchAtMaximumTickDoesNotNeedFutureDeadline)
{
	m_World.m_GameTick = std::numeric_limits<int>::max();
	ASSERT_TRUE(m_World.TrySetSwitchState(1, 2, TILE_SWITCHOPEN, 0));
	EXPECT_EQ(m_World.Switchers()[1].m_aEndTick[2], 0);
	EXPECT_EQ(m_World.Switchers()[1].m_aLastUpdateTick[2], std::numeric_limits<int>::max());
}

TEST_F(PredictionSwitchState, InvalidNumbersDoNotWriteAnyEntry)
{
	const auto Before = m_World.Switchers();
	for(const int Number : {-1, 0, 3, std::numeric_limits<int>::max()})
	{
		EXPECT_FALSE(m_World.TrySetSwitchState(Number, 2, TILE_SWITCHOPEN, 0));
		ExpectUnchanged(Before);
	}
}

TEST_F(PredictionSwitchState, InvalidTeamDoesNotWriteAnyEntry)
{
	const auto Before = m_World.Switchers();
	for(const int Team : {-1, static_cast<int>(NUM_DDRACE_TEAMS), std::numeric_limits<int>::max()})
	{
		EXPECT_FALSE(m_World.TrySetSwitchState(1, Team, TILE_SWITCHOPEN, 0));
		ExpectUnchanged(Before);
	}
}

TEST_F(PredictionSwitchState, UnsupportedTypeKeepsWholeSwitchTable)
{
	const auto Before = m_World.Switchers();
	EXPECT_FALSE(m_World.TrySetSwitchState(1, 2, TILE_FREEZE, 0));
	ExpectUnchanged(Before);
}

TEST_F(PredictionSwitchState, NegativeTimedDelayKeepsWholeSwitchTable)
{
	const auto Before = m_World.Switchers();
	EXPECT_FALSE(m_World.TrySetSwitchState(1, 2, TILE_SWITCHTIMEDOPEN, -1));
	ExpectUnchanged(Before);
}

TEST_F(PredictionSwitchState, LargeDelayIsCheckedBeforeMultiplicationCanNarrow)
{
	const auto Before = m_World.Switchers();
	EXPECT_FALSE(m_World.TrySetSwitchState(1, 2, TILE_SWITCHTIMEDCLOSE, std::numeric_limits<int>::max()));
	ExpectUnchanged(Before);
}

TEST_F(PredictionSwitchState, UpdateLeavesOtherTeamsAndSwitchesAlone)
{
	const auto Before = m_World.Switchers();
	ASSERT_TRUE(m_World.TrySetSwitchState(1, 2, TILE_SWITCHCLOSE, 0));
	ExpectUnchanged(Before, 1, 2);
}

TEST_F(PredictionSwitchState, FailedUpdateCanBeRetriedAtRepresentableTick)
{
	m_World.m_GameTick = std::numeric_limits<int>::max();
	EXPECT_FALSE(m_World.TrySetSwitchState(1, 2, TILE_SWITCHTIMEDCLOSE, 0));
	m_World.m_GameTick = 100;
	ASSERT_TRUE(m_World.TrySetSwitchState(1, 2, TILE_SWITCHTIMEDCLOSE, 0));
	EXPECT_FALSE(m_World.Switchers()[1].m_aStatus[2]);
	EXPECT_EQ(m_World.Switchers()[1].m_aEndTick[2], 101);
}

TEST_F(PredictionSwitchState, PreparedSwitchUpdateDoesNotAllocate)
{
	bool Updated, Allocated;
	{
		CPredictionAllocationFailure Failure;
		Updated = m_World.TrySetSwitchState(1, 2, TILE_SWITCHTIMEDOPEN, 2);
		Allocated = Failure.Triggered();
	}
	EXPECT_TRUE(Updated);
	EXPECT_FALSE(Allocated);
	EXPECT_EQ(m_World.Switchers()[1].m_aEndTick[2], 201);
}

TEST_F(PredictionSwitchState, ReschedulingAndCancellationIgnoreOldWakeups)
{
	m_World.InitSwitchers(2);
	m_World.ApplySwitchState(1, 3, false, 101);
	m_World.ApplySwitchState(1, 3, false, 105);
	m_World.ApplySwitchState(1, 4, false, 103);
	m_World.ApplySwitchState(2, 3, true, 102);
	m_World.ApplySwitchState(2, 3, true, 0);
	m_World.m_GameTick = 103;
	m_World.Tick();
	EXPECT_FALSE(m_World.Switchers()[1].m_aStatus[3]);
	EXPECT_TRUE(m_World.Switchers()[1].m_aStatus[4]);
	EXPECT_TRUE(m_World.Switchers()[2].m_aStatus[3]);
	m_World.m_GameTick = 106;
	m_World.Tick();
	EXPECT_TRUE(m_World.Switchers()[1].m_aStatus[3]);
	EXPECT_EQ(m_World.Switchers()[1].m_aEndTick[3], 0);
}

TEST_F(PredictionSwitchState, ForksWithSameTickAndWriteCountCorrectlyRejoin)
{
	m_World.InitSwitchers(255);
	m_World.ApplySwitchState(0, 1, true, 101);
	CPredictionTestWorld Child;
	ASSERT_TRUE(Child.CopyWorld(&m_World));
	m_World.ApplySwitchState(255, TEAM_SUPER, false, 105);
	Child.ApplySwitchState(255, TEAM_SUPER, true, 104);
	ASSERT_TRUE(Child.CopyWorld(&m_World));
	EXPECT_FALSE(Child.Switchers()[255].m_aStatus[TEAM_SUPER]);
	Child.m_GameTick = 104;
	Child.Tick();
	EXPECT_FALSE(Child.Switchers()[0].m_aStatus[1]);
	EXPECT_FALSE(Child.Switchers()[255].m_aStatus[TEAM_SUPER]);
	EXPECT_TRUE(m_World.Switchers()[0].m_aStatus[1]);
	ASSERT_TRUE(Child.CopyWorld(&m_World));
	EXPECT_TRUE(Child.Switchers()[0].m_aStatus[1]);
	Child.m_GameTick = 105;
	Child.Tick();
	EXPECT_TRUE(Child.Switchers()[255].m_aStatus[TEAM_SUPER]);
	EXPECT_FALSE(m_World.Switchers()[255].m_aStatus[TEAM_SUPER]);
}

TEST_F(PredictionSwitchState, BulkReplacementAndMapResetRebuildDeadlines)
{
	m_World.InitSwitchers(2);
	m_World.ApplySwitchState(2, 1, true, 150);
	m_World.EditSwitchers()[2].m_aEndTick[1] = 100;
	m_World.Tick();
	EXPECT_FALSE(m_World.Switchers()[2].m_aStatus[1]);
	m_World.InitSwitchers(2);
	m_World.m_GameTick = 150;
	m_World.Tick();
	EXPECT_TRUE(m_World.Switchers()[2].m_aStatus[1]);
	m_World.InitSwitchers(0);
	m_World.Tick();
	EXPECT_TRUE(m_World.Switchers().empty());
}
