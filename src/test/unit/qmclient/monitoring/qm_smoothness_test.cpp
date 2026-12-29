#include <game/client/components/qmclient/smoothness_samples.h>

#include <gtest/gtest.h>

TEST(QmSmoothness, WrapKeepsNewestFramesInCaptureOrder)
{
	qm_smoothness::CRing<int, 3> Ring;
	EXPECT_EQ(Ring.Size(), 0u);
	for(int i = 1; i <= 8; ++i)
		Ring.Append() = i;
	EXPECT_EQ(Ring.Written(), 8u);
	ASSERT_EQ(Ring.Size(), 3u);
	EXPECT_EQ(Ring.At(0), 6);
	EXPECT_EQ(Ring.At(1), 7);
	EXPECT_EQ(Ring.At(2), 8);
}

TEST(QmSmoothness, ReusedSlotClearsOldPresentAndInput)
{
	qm_smoothness::CRing<int, 1> Ring;
	Ring.Append() = 10;
	EXPECT_EQ(Ring.Append(), 0);
	EXPECT_EQ(Ring.Size(), 1u);
}

TEST(QmSmoothness, FirstRenderUsingTheChangedDirectionConsumesTheEventOnce)
{
	qm_smoothness::CInputSamples Samples;
	Samples.DrawPlayer(0, 0, 10);
	Samples.Key(1, 7, true, 20);
	EXPECT_EQ(Samples.TakeKey(1, 8, true), 0);
	Samples.Direction(0, 1, Samples.TakeKey(1, 7, true));
	EXPECT_EQ(Samples.TakeKey(1, 7, true), 0);
	EXPECT_EQ(Samples.DrawPlayer(0, 0, 30), 0);
	EXPECT_EQ(Samples.DrawPlayer(0, 1, 40), 20);
	EXPECT_EQ(Samples.DrawPlayer(0, 1, 50), 0);
}

TEST(QmSmoothness, CancelledOrStaleInputsDoNotReachUnrelatedFrames)
{
	qm_smoothness::CInputSamples Samples;
	Samples.DrawPlayer(0, 0, 1);
	Samples.Direction(0, 1, 2);
	Samples.Direction(0, 0, 3);
	EXPECT_EQ(Samples.DrawPlayer(0, 0, 4), 0);
	Samples.Direction(0, 1, 5);
	EXPECT_EQ(Samples.DrawPlayer(0, 1, 2'000'000'000), 0);
	Samples.Mouse(0, 10);
	Samples.Direction(0, -1, 11);
	EXPECT_EQ(Samples.DrawPlayer(1, -1, 12), 0);
	EXPECT_EQ(Samples.DrawCursor(1), 0);
}

TEST(QmSmoothness, MouseUsesLatestAcceptedMotionAndResetsOnInterruption)
{
	qm_smoothness::CInputSamples Samples;
	Samples.DrawPlayer(0, 0, 1);
	Samples.Mouse(0, 2);
	Samples.Mouse(0, 3);
	EXPECT_EQ(Samples.DrawCursor(0), 3);
	EXPECT_EQ(Samples.DrawCursor(0), 0);
	Samples.Mouse(0, 4);
	Samples.Reset();
	EXPECT_EQ(Samples.DrawCursor(0), 0);
}

TEST(QmSmoothness, SnapshotCanOnlyBackfillTheRequestedLiveFrame)
{
	qm_smoothness::CRing<int, 2> Ring;
	EXPECT_EQ(Ring.Find(0), nullptr);
	Ring.Append() = 10;
	EXPECT_EQ(Ring.Find(2), nullptr);
	Ring.Append() = 20;
	ASSERT_NE(Ring.Find(1), nullptr);
	*Ring.Find(1) = 11;
	EXPECT_EQ(Ring.At(0), 11);
	Ring.Append() = 30;
	EXPECT_EQ(Ring.Find(1), nullptr);
	EXPECT_EQ(Ring.Find(3), &Ring.At(1));
	EXPECT_EQ(Ring.At(1), 30);
}
