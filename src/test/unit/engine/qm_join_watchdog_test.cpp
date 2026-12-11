#include <engine/shared/qm_join_watchdog.h>

#include <gtest/gtest.h>

namespace
{
	constexpr int64_t TEST_FREQUENCY = 1000;
	constexpr int TEST_TIMEOUT_MS = 5000;
}

TEST(QmJoinWatchdog, DisabledDoesNotFire)
{
	CQmJoinWatchdog Watchdog;
	EXPECT_EQ(Watchdog.Update(true, 0, TEST_FREQUENCY, false, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::NONE);
	EXPECT_EQ(Watchdog.Update(true, 60000, TEST_FREQUENCY, false, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::NONE);
	EXPECT_EQ(Watchdog.Retries(), 0);
}

TEST(QmJoinWatchdog, StartsTimerOnlyWhileWaitingForInitialMapInfo)
{
	CQmJoinWatchdog Watchdog;
	EXPECT_EQ(Watchdog.Update(false, 0, TEST_FREQUENCY, true, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::NONE);
	EXPECT_EQ(Watchdog.Update(true, 0, TEST_FREQUENCY, true, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::NONE);
	EXPECT_EQ(Watchdog.Update(true, TEST_TIMEOUT_MS - 1, TEST_FREQUENCY, true, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::NONE);
	EXPECT_EQ(Watchdog.Update(true, TEST_TIMEOUT_MS, TEST_FREQUENCY, true, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::RETRY);
	EXPECT_EQ(Watchdog.Retries(), 1);
}

TEST(QmJoinWatchdog, LeavesInitialStageResetsTimer)
{
	CQmJoinWatchdog Watchdog;
	EXPECT_EQ(Watchdog.Update(true, 0, TEST_FREQUENCY, true, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::NONE);
	EXPECT_EQ(Watchdog.Update(false, TEST_TIMEOUT_MS - 1, TEST_FREQUENCY, true, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::NONE);
	EXPECT_EQ(Watchdog.Update(true, TEST_TIMEOUT_MS, TEST_FREQUENCY, true, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::NONE);
	EXPECT_EQ(Watchdog.Update(true, TEST_TIMEOUT_MS * 2 - 1, TEST_FREQUENCY, true, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::NONE);
	EXPECT_EQ(Watchdog.Update(true, TEST_TIMEOUT_MS * 2, TEST_FREQUENCY, true, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::RETRY);
}

TEST(QmJoinWatchdog, RetriesUpToLimitThenAborts)
{
	CQmJoinWatchdog Watchdog;
	EXPECT_EQ(Watchdog.Update(true, 0, TEST_FREQUENCY, true, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::NONE);
	EXPECT_EQ(Watchdog.Update(true, TEST_TIMEOUT_MS, TEST_FREQUENCY, true, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::RETRY);
	EXPECT_EQ(Watchdog.Update(true, TEST_TIMEOUT_MS * 2, TEST_FREQUENCY, true, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::RETRY);
	EXPECT_EQ(Watchdog.Update(true, TEST_TIMEOUT_MS * 3, TEST_FREQUENCY, true, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::ABORT);
	EXPECT_EQ(Watchdog.Retries(), 2);
}

TEST(QmJoinWatchdog, ZeroRetriesAbortsAfterTimeout)
{
	CQmJoinWatchdog Watchdog;
	EXPECT_EQ(Watchdog.Update(true, 0, TEST_FREQUENCY, true, TEST_TIMEOUT_MS, 0), EQmJoinWatchdogAction::NONE);
	EXPECT_EQ(Watchdog.Update(true, TEST_TIMEOUT_MS, TEST_FREQUENCY, true, TEST_TIMEOUT_MS, 0), EQmJoinWatchdogAction::ABORT);
	EXPECT_EQ(Watchdog.Retries(), 0);
}

TEST(QmJoinWatchdog, ResetClearsRetriesAndWaitingTimer)
{
	CQmJoinWatchdog Watchdog;
	EXPECT_EQ(Watchdog.Update(true, 0, TEST_FREQUENCY, true, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::NONE);
	EXPECT_EQ(Watchdog.Update(true, TEST_TIMEOUT_MS, TEST_FREQUENCY, true, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::RETRY);
	Watchdog.Reset();
	EXPECT_EQ(Watchdog.Retries(), 0);
	EXPECT_EQ(Watchdog.Update(true, TEST_TIMEOUT_MS * 2, TEST_FREQUENCY, true, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::NONE);
	EXPECT_EQ(Watchdog.Update(true, TEST_TIMEOUT_MS * 3, TEST_FREQUENCY, true, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::RETRY);
}

TEST(QmJoinWatchdog, OnlineResetsPendingRetries)
{
	CQmJoinWatchdog Watchdog;
	EXPECT_EQ(Watchdog.Update(true, 0, TEST_FREQUENCY, true, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::NONE);
	EXPECT_EQ(Watchdog.Update(true, TEST_TIMEOUT_MS, TEST_FREQUENCY, true, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::RETRY);
	Watchdog.OnOnline();
	EXPECT_EQ(Watchdog.Retries(), 0);
}

TEST(QmJoinWatchdog, FrequencyIsTreatedAsTicksPerSecond)
{
	CQmJoinWatchdog Watchdog;
	EXPECT_EQ(Watchdog.Update(true, 0, 10000, true, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::NONE);
	EXPECT_EQ(Watchdog.Update(true, 49999, 10000, true, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::NONE);
	EXPECT_EQ(Watchdog.Update(true, 50000, 10000, true, TEST_TIMEOUT_MS, 2), EQmJoinWatchdogAction::RETRY);
}
