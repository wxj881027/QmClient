#include <engine/client/frame_pacer.h>

#include <gtest/gtest.h>

namespace
{
	constexpr int64_t Ms = time_freq() / 1000;

	TEST(FramePacer, BusyBackendKeepsTheDueFrameUntilSubmission)
	{
		CFramePacer Pacer;
		ASSERT_TRUE(Pacer.Begin(0, 100, 0, true));
		Pacer.Submitted(0);
		EXPECT_EQ(Pacer.WakeTime(0, false), 10 * Ms);
		ASSERT_TRUE(Pacer.Begin(10 * Ms, 100, 0, true));
		// 上一帧的命令缓冲稍晚归还，期间不提交，不能错过这个限帧周期。
		EXPECT_LE(Pacer.WakeTime(10 * Ms, false), 10 * Ms);
		ASSERT_TRUE(Pacer.Begin(10 * Ms + 50000, 100, 0, true));
		Pacer.Submitted(10 * Ms + 50000);
		EXPECT_FALSE(Pacer.Begin(11 * Ms, 100, 0, true));
		EXPECT_EQ(Pacer.WakeTime(11 * Ms, false), 20 * Ms);
	}

	TEST(FramePacer, EarlyPacketAndFasterUpdatesDoNotMoveRenderPhase)
	{
		CFramePacer Pacer;
		ASSERT_TRUE(Pacer.Begin(0, 200, 50, true));
		Pacer.Submitted(0);
		EXPECT_FALSE(Pacer.Begin(Ms, 200, 50, true));
		EXPECT_EQ(Pacer.WakeTime(Ms, false), 5 * Ms);
		for(int i = 1; i != 4; ++i)
		{
			EXPECT_FALSE(Pacer.Begin(i * 5 * Ms, 200, 50, true));
			EXPECT_EQ(Pacer.WakeTime(i * 5 * Ms, false), (i + 1) * 5 * Ms);
		}
		EXPECT_TRUE(Pacer.Begin(20 * Ms, 200, 50, true));
	}

	TEST(FramePacer, NoDoubleSubmissionAfterBlockingThroughMultipleFrames)
	{
		CFramePacer Pacer;
		ASSERT_TRUE(Pacer.Begin(0, 100, 0, true));
		Pacer.Submitted(0);
		ASSERT_TRUE(Pacer.Begin(10 * Ms, 100, 0, true));
		ASSERT_TRUE(Pacer.Begin(34 * Ms, 100, 0, true));
		ASSERT_TRUE(Pacer.Begin(37 * Ms, 100, 0, true));
		Pacer.Submitted(37 * Ms);
		EXPECT_EQ(Pacer.WakeTime(37 * Ms, false), 47 * Ms);
		EXPECT_FALSE(Pacer.Begin(37 * Ms + 1, 100, 0, true));
		EXPECT_FALSE(Pacer.Begin(47 * Ms - 1, 100, 0, true));
		EXPECT_TRUE(Pacer.Begin(47 * Ms, 100, 0, true));
	}

	TEST(FramePacer, FractionalPeriodsKeepTheirPhaseWithLateWakes)
	{
		CFramePacer Pacer;
		constexpr int Rate = 144;
		constexpr int64_t Start = 5000 * time_freq();
		ASSERT_TRUE(Pacer.Begin(Start, 0, Rate, true));
		Pacer.Submitted(Start);
		for(int Frame = 1; Frame <= Rate * 10; ++Frame)
		{
			const int64_t Due = Start + Frame * time_freq() / Rate;
			EXPECT_EQ(Pacer.WakeTime(Due - 1, false), Due);
			ASSERT_FALSE(Pacer.Begin(Due - 1, 0, Rate, true));
			ASSERT_TRUE(Pacer.Begin(Due + 5000, 0, Rate, true));
			Pacer.Submitted(Due + 5000);
		}
	}

	TEST(FramePacer, ReconfigurationResetsOnlyTheChangedRate)
	{
		CFramePacer Pacer;
		ASSERT_TRUE(Pacer.Begin(0, 20, 144, true));
		EXPECT_EQ(Pacer.RenderRate(), 20);
		Pacer.Submitted(0);
		EXPECT_FALSE(Pacer.Begin(Ms, 20, 0, true));
		EXPECT_EQ(Pacer.WakeTime(Ms, false), 50 * Ms);
		ASSERT_TRUE(Pacer.Begin(2 * Ms, 500, 100, true));
		Pacer.Submitted(2 * Ms);
		EXPECT_FALSE(Pacer.Begin(3 * Ms, 0, 100, true));
		EXPECT_EQ(Pacer.WakeTime(3 * Ms, false), 12 * Ms);
		EXPECT_TRUE(Pacer.Begin(4 * Ms, 0, 0, true));
		EXPECT_EQ(Pacer.WakeTime(4 * Ms, false), CFramePacer::NO_DEADLINE);
		EXPECT_TRUE(Pacer.Begin(4 * Ms + 1, 0, 0, true));
	}

	TEST(FramePacer, RestoreDoesNotInheritHiddenLoadingDeadline)
	{
		CFramePacer Pacer;
		ASSERT_TRUE(Pacer.Begin(0, 20, 10, true));
		Pacer.Submitted(0);
		EXPECT_FALSE(Pacer.Begin(10 * Ms, 20, 10, false));
		EXPECT_TRUE(Pacer.Begin(50 * Ms, 20, 10, false));
		EXPECT_EQ(Pacer.WakeTime(50 * Ms, true), 100 * Ms);
		EXPECT_TRUE(Pacer.Begin(51 * Ms, 20, 10, true));
		Pacer.Submitted(51 * Ms);
		EXPECT_EQ(Pacer.WakeTime(51 * Ms, false), 100 * Ms);
	}

	TEST(FramePacer, InactiveBusyBackendWaitsForUpdateWithoutLosingPendingFrame)
	{
		CFramePacer Pacer;
		ASSERT_TRUE(Pacer.Begin(0, 20, 0, true));
		EXPECT_EQ(Pacer.WakeTime(0, true), 50 * Ms);
		EXPECT_TRUE(Pacer.Begin(5 * Ms, 20, 0, true));
		EXPECT_LE(Pacer.WakeTime(5 * Ms, false), 5 * Ms);
		Pacer.Submitted(5 * Ms);
		EXPECT_EQ(Pacer.WakeTime(5 * Ms, false), 50 * Ms);
	}

	using EWork = CFramePacer::EConnectionWork;

	TEST(FramePacer, MapPreparationRunsBetweenSlowFramesWithoutExtraSubmissions)
	{
		CFramePacer Pacer;
		ASSERT_TRUE(Pacer.Begin(0, 1, 0, true));
		EXPECT_TRUE(Pacer.ScheduleConnection(0, EWork::WAITING, 144, true));
		Pacer.Submitted(0);
		EXPECT_EQ(Pacer.WakeTime(0, true), time_freq() / 60);

		// 工作线程比下一次网络轮询更早完成，第一批资源当场接手。
		ASSERT_FALSE(Pacer.Begin(Ms, 1, 0, true));
		EXPECT_TRUE(Pacer.ScheduleConnection(Ms, EWork::PREPARING, 144, false));
		const auto Next = Pacer.WakeTime(Ms, true);
		EXPECT_GT(Next, Ms);
		EXPECT_LT(Next, 10 * Ms);
		EXPECT_FALSE(Pacer.ScheduleConnection(Ms + 1000, EWork::PREPARING, 144, false));
		EXPECT_EQ(Pacer.WakeTime(Ms + 1000, true), Next);
		EXPECT_FALSE(Pacer.Begin(Next, 1, 0, true));
		EXPECT_TRUE(Pacer.ScheduleConnection(Next, EWork::PREPARING, 144, false));

		// 连接完成后，只保留原本的后台刷新时间。
		EXPECT_FALSE(Pacer.ScheduleConnection(Next, EWork::NONE, 144, false));
		EXPECT_EQ(Pacer.WakeTime(Next, true), time_freq());
		EXPECT_TRUE(Pacer.Begin(time_freq(), 1, 0, true));
	}

	TEST(FramePacer, PreparationDoesNotDisplaceTheNextFrameOrReplayPastWork)
	{
		CFramePacer Pacer;
		ASSERT_TRUE(Pacer.Begin(0, 30, 0, true));
		Pacer.Submitted(0);
		const auto RenderAt = Pacer.WakeTime(0, false);
		ASSERT_FALSE(Pacer.Begin(RenderAt - Ms, 30, 0, true));
		EXPECT_FALSE(Pacer.ScheduleConnection(RenderAt - Ms, EWork::PREPARING, 60, false));
		EXPECT_EQ(Pacer.WakeTime(RenderAt - Ms, false), RenderAt);
		EXPECT_TRUE(Pacer.Begin(RenderAt, 30, 0, true));
		EXPECT_TRUE(Pacer.ScheduleConnection(RenderAt, EWork::PREPARING, 60, true));
		Pacer.Submitted(RenderAt);
		EXPECT_TRUE(Pacer.ScheduleConnection(RenderAt + 20 * Ms, EWork::PREPARING, 60, false));
		EXPECT_GT(Pacer.WakeTime(RenderAt + 20 * Ms, false), RenderAt + 20 * Ms);
	}

	TEST(FramePacer, HiddenLoadingKeepsProgressAndRestoringUnlimitedFramesNeverSleeps)
	{
		CFramePacer Pacer;
		EXPECT_TRUE(Pacer.Begin(0, 1, 0, false));
		ASSERT_TRUE(Pacer.ScheduleConnection(0, EWork::PREPARING, 60, false));
		const auto Next = Pacer.WakeTime(0, true);
		EXPECT_LT(Next, time_freq() / 60);
		EXPECT_FALSE(Pacer.Begin(Next, 1, 0, false));
		EXPECT_TRUE(Pacer.ScheduleConnection(Next, EWork::PREPARING, 60, false));
		for(auto Work : {EWork::PREPARING, EWork::WAITING, EWork::NONE})
		{
			EXPECT_TRUE(Pacer.Begin(Next, 0, 0, true));
			EXPECT_TRUE(Pacer.ScheduleConnection(Next, Work, 60, true));
			Pacer.Submitted(Next);
			EXPECT_EQ(Pacer.WakeTime(Next, false), CFramePacer::NO_DEADLINE);
		}
	}
}
