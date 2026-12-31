#include <engine/shared/qm_background_refresh.h>

#include <gtest/gtest.h>

using namespace std::chrono_literals;

TEST(QmBackgroundRefresh, FollowDisplayUsesDetectedDisplayRate)
{
	EXPECT_EQ(QmResolveBackgroundRefreshRate(EQmBackgroundRefreshMode::FOLLOW_DISPLAY, 144, 160, 0), 160);
	EXPECT_EQ(QmResolveBackgroundRefreshRate(EQmBackgroundRefreshMode::FOLLOW_DISPLAY, 144, 1000, 0), 1000);
}

TEST(QmBackgroundRefresh, FollowDisplayFallsBackWhenDisplayRateIsUnusable)
{
	EXPECT_EQ(QmResolveBackgroundRefreshRate(EQmBackgroundRefreshMode::FOLLOW_DISPLAY, 144, 0, 0), QM_BACKGROUND_REFRESH_FALLBACK_RATE);
	EXPECT_EQ(QmResolveBackgroundRefreshRate(EQmBackgroundRefreshMode::FOLLOW_DISPLAY, 144, 5, 0), QM_BACKGROUND_REFRESH_FALLBACK_RATE);
	EXPECT_EQ(QmResolveBackgroundRefreshRate(EQmBackgroundRefreshMode::FOLLOW_DISPLAY, 144, 1001, 0), QM_BACKGROUND_REFRESH_FALLBACK_RATE);
	EXPECT_EQ(QmResolveBackgroundRefreshRate(EQmBackgroundRefreshMode::FOLLOW_DISPLAY, 144, -1, 0), QM_BACKGROUND_REFRESH_FALLBACK_RATE);
}

TEST(QmBackgroundRefresh, CustomUsesStoredInactiveRate)
{
	EXPECT_EQ(QmResolveBackgroundRefreshRate(EQmBackgroundRefreshMode::CUSTOM, 144, 160, 0), 144);
	EXPECT_EQ(QmResolveBackgroundRefreshRate(EQmBackgroundRefreshMode::CUSTOM, 0, 160, 0), 0);
	EXPECT_EQ(QmResolveBackgroundRefreshRate(EQmBackgroundRefreshMode::CUSTOM, -5, 160, 0), 0);
}

TEST(QmBackgroundRefresh, UnlimitedIgnoresAllRates)
{
	EXPECT_EQ(QmResolveBackgroundRefreshRate(EQmBackgroundRefreshMode::UNLIMITED, 144, 160, 120), 0);
	EXPECT_EQ(QmResolveBackgroundRefreshRate(EQmBackgroundRefreshMode::UNLIMITED, 0, 0, 0), 0);
}

TEST(QmBackgroundRefresh, BackgroundNeverExceedsActiveUpdateRate)
{
	// 前台把更新频率压到 120 时，失焦后不能反而按 160 跑。
	EXPECT_EQ(QmResolveBackgroundRefreshRate(EQmBackgroundRefreshMode::FOLLOW_DISPLAY, 0, 160, 120), 120);
	EXPECT_EQ(QmResolveBackgroundRefreshRate(EQmBackgroundRefreshMode::CUSTOM, 200, 160, 144), 144);
	// 前台不限（0）时后台按自己的上限走。
	EXPECT_EQ(QmResolveBackgroundRefreshRate(EQmBackgroundRefreshMode::FOLLOW_DISPLAY, 0, 160, 0), 160);
}

TEST(QmBackgroundRefresh, UnknownModeFallsBackToFollowDisplay)
{
	EXPECT_EQ(QmBackgroundRefreshModeFromConfig(-1), EQmBackgroundRefreshMode::FOLLOW_DISPLAY);
	EXPECT_EQ(QmBackgroundRefreshModeFromConfig(3), EQmBackgroundRefreshMode::FOLLOW_DISPLAY);
	EXPECT_EQ(QmBackgroundRefreshModeFromConfig(1), EQmBackgroundRefreshMode::CUSTOM);
	EXPECT_EQ(QmBackgroundRefreshModeFromConfig(2), EQmBackgroundRefreshMode::UNLIMITED);
}

TEST(QmBackgroundRefresh, ExpiredDeadlineSkipsBothWaits)
{
	for(const auto Delay : {0ns, -1ns})
	{
		QmWaitForWindowsIdle(Delay, [](int64_t, uint32_t) {
				ADD_FAILURE();
				return false; }, [](uint32_t) { ADD_FAILURE(); });
	}
}

TEST(QmBackgroundRefresh, FractionalFrameUsesOneRelativeTimerWithFiniteTimeout)
{
	int Calls = 0;
	QmWaitForWindowsIdle(3547666ns, [&](int64_t DueTime, uint32_t TimeoutMs) {
			++Calls;
			EXPECT_EQ(DueTime, -35477);
			EXPECT_EQ(TimeoutMs, 4u);
			return true; }, [](uint32_t) { ADD_FAILURE(); });
	EXPECT_EQ(Calls, 1);
}

TEST(QmBackgroundRefresh, TimerFailureFallsBackOnceEvenForSubTickWaits)
{
	int Sleeps = 0;
	QmWaitForWindowsIdle(1ns, [](int64_t DueTime, uint32_t TimeoutMs) {
			EXPECT_EQ(DueTime, -1);
			EXPECT_EQ(TimeoutMs, 1u);
			return false; }, [&](uint32_t Milliseconds) {
			++Sleeps;
			EXPECT_EQ(Milliseconds, 1u); });
	EXPECT_EQ(Sleeps, 1);
}

TEST(QmBackgroundRefresh, ExcessiveDeadlineCannotExceedOneHertzFrame)
{
	int Calls = 0;
	QmWaitForWindowsIdle(std::chrono::nanoseconds::max(), [&](int64_t DueTime, uint32_t TimeoutMs) {
			++Calls;
			EXPECT_EQ(DueTime, -10000000);
			EXPECT_EQ(TimeoutMs, 1000u);
			return true; }, [](uint32_t) { ADD_FAILURE(); });
	EXPECT_EQ(Calls, 1);
}

TEST(QmBackgroundRefresh, ShortBackgroundFrameSuppressesRepeatedWindowNotificationsUntilDeadline)
{
	CQmWindowsIdle Idle;
	using EWake = CQmWindowsIdle::EWake;
	int Calls = 0;
	const auto Wait = [&](int64_t DueTime, uint32_t TimeoutMs, bool WatchFocus) {
		++Calls;
		EXPECT_EQ(WatchFocus, Calls != 2);
		if(Calls == 2)
		{
			EXPECT_EQ(DueTime, -80000);
			EXPECT_EQ(TimeoutMs, 8u);
		}
		return WatchFocus ? EWake::WINDOW : EWake::ELAPSED;
	};
	const auto NoSleep = [](uint32_t) { ADD_FAILURE(); };
	Idle.Wait(12ms, 3s, true, Wait, NoSleep);
	EXPECT_EQ(Calls, 1);
	Idle.Wait(8ms, 3s, true, Wait, NoSleep);
	Idle.Wait(12ms, 4s, true, Wait, NoSleep);
	EXPECT_EQ(Calls, 3);
}

TEST(QmBackgroundRefresh, LongBackgroundFrameRearmsWindowWakeAfterOneBoundedWait)
{
	CQmWindowsIdle Idle;
	using EWake = CQmWindowsIdle::EWake;
	int Calls = 0;
	const auto Wait = [&](int64_t DueTime, uint32_t TimeoutMs, bool WatchFocus) {
		++Calls;
		if(Calls == 2)
		{
			EXPECT_FALSE(WatchFocus);
			EXPECT_EQ(DueTime, -320000);
			EXPECT_EQ(TimeoutMs, 32u);
			return EWake::ELAPSED;
		}
		EXPECT_TRUE(WatchFocus);
		EXPECT_EQ(TimeoutMs, Calls == 1 ? 1000u : 868u);
		return EWake::WINDOW;
	};
	const auto NoSleep = [](uint32_t) { ADD_FAILURE(); };
	// 第一条通知与焦点无关，冷却后同一帧内再次激活应能提前返回。
	Idle.Wait(1s, 3s, true, Wait, NoSleep);
	Idle.Wait(900ms, 3s, true, Wait, NoSleep);
	Idle.Wait(868ms, 3s, true, Wait, NoSleep);
	EXPECT_EQ(Calls, 3);
}

TEST(QmBackgroundRefresh, QuietBackgroundFrameStillUsesOneFullWait)
{
	CQmWindowsIdle Idle;
	int Calls = 0;
	Idle.Wait(1s, 3s, true, [&](int64_t DueTime, uint32_t TimeoutMs, bool WatchFocus) {
			++Calls;
			EXPECT_TRUE(WatchFocus);
			EXPECT_EQ(DueTime, -10000000);
			EXPECT_EQ(TimeoutMs, 1000u);
			return CQmWindowsIdle::EWake::ELAPSED; }, [](uint32_t) { ADD_FAILURE(); });
	EXPECT_EQ(Calls, 1);
}

TEST(QmBackgroundRefresh, ForegroundIdleDoesNotConsumeBackgroundNotifications)
{
	CQmWindowsIdle Idle;
	using EWake = CQmWindowsIdle::EWake;
	int Watches = 0;
	for(const bool Inactive : {true, false, true})
	{
		Idle.Wait(400us, 2s, Inactive, [&](int64_t DueTime, uint32_t TimeoutMs, bool WatchFocus) {
			EXPECT_EQ(DueTime, -4000);
			EXPECT_EQ(TimeoutMs, 1u);
			EXPECT_EQ(WatchFocus, Inactive);
			if(WatchFocus)
				++Watches;
			return WatchFocus ? EWake::WINDOW : EWake::ELAPSED; }, [](uint32_t) { ADD_FAILURE(); });
	}
	EXPECT_EQ(Watches, 2);
}

TEST(QmBackgroundRefresh, FailedWindowWaitFallsBackOnceAndExpiredDeadlineNeverBlocks)
{
	CQmWindowsIdle Idle;
	int Attempts = 0;
	int Sleeps = 0;
	for(const auto Delay : {std::chrono::nanoseconds(1s), 0ns, -1ns})
	{
		Idle.Wait(Delay, 3s, true, [&](int64_t, uint32_t, bool WatchFocus) {
			++Attempts;
			EXPECT_TRUE(WatchFocus);
			return CQmWindowsIdle::EWake::FAILED; }, [&](uint32_t Milliseconds) {
			++Sleeps;
			EXPECT_EQ(Milliseconds, 1000u); });
	}
	EXPECT_EQ(Attempts, 1);
	EXPECT_EQ(Sleeps, 1);
}
