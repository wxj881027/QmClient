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
		QmWaitForWindowsIdle(Delay,
			[](int64_t, uint32_t) {
				ADD_FAILURE();
				return false;
			},
			[](uint32_t) { ADD_FAILURE(); });
	}
}

TEST(QmBackgroundRefresh, FractionalFrameUsesOneRelativeTimerWithFiniteTimeout)
{
	int Calls = 0;
	QmWaitForWindowsIdle(3547666ns,
		[&](int64_t DueTime, uint32_t TimeoutMs) {
			++Calls;
			EXPECT_EQ(DueTime, -35477);
			EXPECT_EQ(TimeoutMs, 4u);
			return true;
		},
		[](uint32_t) { ADD_FAILURE(); });
	EXPECT_EQ(Calls, 1);
}

TEST(QmBackgroundRefresh, TimerFailureFallsBackOnceEvenForSubTickWaits)
{
	int Sleeps = 0;
	QmWaitForWindowsIdle(1ns,
		[](int64_t DueTime, uint32_t TimeoutMs) {
			EXPECT_EQ(DueTime, -1);
			EXPECT_EQ(TimeoutMs, 1u);
			return false;
		},
		[&](uint32_t Milliseconds) {
			++Sleeps;
			EXPECT_EQ(Milliseconds, 1u);
		});
	EXPECT_EQ(Sleeps, 1);
}

TEST(QmBackgroundRefresh, ExcessiveDeadlineCannotExceedOneHertzFrame)
{
	int Calls = 0;
	QmWaitForWindowsIdle(std::chrono::nanoseconds::max(),
		[&](int64_t DueTime, uint32_t TimeoutMs) {
			++Calls;
			EXPECT_EQ(DueTime, -10000000);
			EXPECT_EQ(TimeoutMs, 1000u);
			return true;
		},
		[](uint32_t) { ADD_FAILURE(); });
	EXPECT_EQ(Calls, 1);
}
