#include <game/client/components/qmclient/perf_mouse.h>

#include <gtest/gtest.h>

TEST(QmPerfMouse, TracksTheUpdateWhoseMotionReachesTheLocalCursor)
{
	CQmPerfMouse Mouse;
	Mouse.Poll(1'000'000);
	Mouse.Poll(2'000'000);
	Mouse.Motion(0, 2'200'000);
	Mouse.Poll(2'500'000);
	Mouse.Cursor(0, 3'000'000);
	Mouse.Swap(0, 4'000'000);
	EXPECT_EQ(Mouse.m_PollGap.Count(), 1u);
	EXPECT_DOUBLE_EQ(Mouse.m_PollGap.MaxMs(), 1.0);
	EXPECT_DOUBLE_EQ(Mouse.m_PollToRead.MaxMs(), 0.2);
	EXPECT_DOUBLE_EQ(Mouse.m_ReadToCursor.MaxMs(), 0.8);
	EXPECT_DOUBLE_EQ(Mouse.m_ReadToSwap.MaxMs(), 1.8);
}

TEST(QmPerfMouse, MultipleInputsBeforeOneRenderUseTheLatestRead)
{
	CQmPerfMouse Mouse;
	Mouse.Poll(1'000'000);
	Mouse.Motion(0, 1'100'000);
	Mouse.Poll(3'000'000);
	Mouse.Motion(0, 3'100'000);
	Mouse.Cursor(0, 3'200'000);
	Mouse.Swap(0, 3'300'000);
	Mouse.Swap(0, 5'000'000);
	EXPECT_EQ(Mouse.m_Coalesced, 1u);
	EXPECT_EQ(Mouse.m_ReadToSwap.Count(), 1u);
	EXPECT_DOUBLE_EQ(Mouse.m_ReadToSwap.MaxMs(), 0.2);
}

TEST(QmPerfMouse, HiddenCursorFocusLossAndDummySwitchCannotLeakIntoLaterFrames)
{
	CQmPerfMouse Mouse;
	Mouse.Poll(10);
	Mouse.Motion(0, 20);
	Mouse.Swap(0, 30);
	Mouse.Cursor(0, 40);
	Mouse.Swap(0, 50);
	Mouse.Poll(60);
	Mouse.Motion(0, 70);
	Mouse.Cursor(1, 80);
	Mouse.Swap(1, 90);
	Mouse.Poll(100);
	Mouse.Motion(1, 110);
	Mouse.Interrupt();
	Mouse.Cursor(1, 120);
	Mouse.Swap(1, 130);
	EXPECT_EQ(Mouse.m_ReadToSwap.Count(), 0u);
	Mouse.Poll(2'000'000);
	Mouse.Motion(1, 2'100'000);
	Mouse.Cursor(1, 2'200'000);
	Mouse.Swap(1, 2'300'000);
	EXPECT_EQ(Mouse.m_ReadToSwap.Count(), 1u);
	EXPECT_EQ(Mouse.m_PollGap.Count(), 0u);
}

TEST(QmPerfMouse, PercentilesRoundUpAndReportOutliersBeyondTheLastBucket)
{
	CQmPerfMouse::CDistribution Samples;
	EXPECT_LT(Samples.PercentileMs(50), 0.0);
	for(int i = 0; i < 50; ++i)
		Samples.Record(1'001);
	for(int i = 0; i < 45; ++i)
		Samples.Record(20'000'000);
	Samples.Record(20'000'001);
	Samples.Record(1'000'000'000);
	for(int i = 0; i < 3; ++i)
		Samples.Record(1'500'000'000);
	EXPECT_DOUBLE_EQ(Samples.PercentileMs(50), 0.01);
	EXPECT_DOUBLE_EQ(Samples.PercentileMs(95), 20.0);
	EXPECT_DOUBLE_EQ(Samples.PercentileMs(96), 21.0);
	EXPECT_DOUBLE_EQ(Samples.PercentileMs(97), 1000.0);
	EXPECT_LT(Samples.PercentileMs(99), 0.0);
	EXPECT_DOUBLE_EQ(Samples.MaxMs(), 1500.0);
}
