#include <game/client/components/qmclient/smoothness_samples.h>

#include <gtest/gtest.h>

#include <sstream>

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

TEST(QmSmoothness, MainLoopUsesRealElapsedTimeAndDropsInactiveStages)
{
	qm_smoothness::SLoop Loop;
	Loop.Start(200);
	Loop.Mark(Loop.INPUT, 210);
	Loop.Mark(Loop.NETWORK_END, 300);
	EXPECT_EQ(Loop.m_aElapsed[Loop.INPUT], 10);
	EXPECT_EQ(Loop.m_aElapsed[Loop.NETWORK_START], -1);
	EXPECT_EQ(Loop.m_aElapsed[Loop.NETWORK_END], 100);
	Loop.Start(450);
	Loop.Mark(Loop.INPUT, 449);
	for(const auto Elapsed : Loop.m_aElapsed)
		EXPECT_EQ(Elapsed, -1);
}

TEST(QmSmoothness, ServerTimingOnlyPairsOnceWithTheActualConnectionAndSubmission)
{
	qm_smoothness::CDeliveries<3> Packets;
	Packets.Sent(0, 100, 650, -1, 0, 1);
	Packets.Sent(1, 100, 651, 0, 1, 0);
	Packets.Feedback(1, 100, 651, 668, 19, -3);
	Packets.Feedback(1, 100, 651, 669, 21, 2);
	Packets.Feedback(0, 100, 651, 668, 19, 3);
	Packets.Feedback(0, 100, 650, 649, 19, 3);
	Packets.Sent(0, 100, 680, 1, 0, 0);
	Packets.Feedback(0, 100, 650, 700, 19, 3);
	ASSERT_EQ(Packets.Size(), 3u);
	EXPECT_EQ(Packets.At(0).m_Received, -1);
	EXPECT_EQ(Packets.At(1).m_Received, 668);
	EXPECT_EQ(Packets.At(1).m_LeftMs, -3);
	EXPECT_EQ(Packets.At(1).m_MarginMs, 19);
	EXPECT_EQ(Packets.At(2).m_Received, -1);
	Packets.Sent(0, 356, 760, 0, 0, 0);
	Packets.Feedback(0, 100, 680, 700, 19, 3);
	EXPECT_EQ(Packets.At(2).m_Tick, 356);
	EXPECT_EQ(Packets.At(2).m_Received, -1);
	Packets.Feedback(0, 356, 760, 770, 20, 5);
	EXPECT_EQ(Packets.At(2).m_Received, 770);
}

TEST(QmSmoothness, DeliveryCsvAppendsTheSubmittedFireCounterForEachConnectionAndResend)
{
	qm_smoothness::CDeliveries<4> Packets;
	Packets.Sent(0, 100, 650, -1, 0, 1, 8);
	Packets.Sent(1, 100, 651, 0, 1, 0, 63);
	Packets.Sent(1, 100, 660, 0, 1, 0, 63);
	Packets.Sent(1, 125, 920, 0, 0, 0, 1);
	Packets.Feedback(1, 100, 660, 670, 19, -3);
	Packets.Feedback(0, 100, 650, 675, 20, 5);

	std::ostringstream Csv;
	Packets.WriteCsv(Csv);
	EXPECT_EQ(Csv.str(),
		"slot,tick,sent_ns,direction,hook,jump,received_ns,margin_ms,left_ms,fire\n"
		"0,100,650,-1,0,1,675,20,5,8\n"
		"1,100,651,0,1,0,-1,0,0,63\n"
		"1,100,660,0,1,0,670,19,-3,63\n"
		"1,125,920,0,0,0,-1,0,0,1\n");
}

TEST(QmSmoothness, DeliveryRingRetainsSeparateFireCountersWhenTheSameTickIsResampled)
{
	qm_smoothness::CDeliveries<2> Packets;
	Packets.Sent(0, 100, 650, 0, 0, 0, 7);
	Packets.Sent(0, 100, 655, 0, 0, 0, 9);
	Packets.Feedback(0, 100, 650, 670, 12, 4);
	ASSERT_EQ(Packets.Size(), 2u);
	EXPECT_EQ(Packets.At(0).m_Fire, 7);
	EXPECT_EQ(Packets.At(1).m_Fire, 9);
	EXPECT_EQ(Packets.At(1).m_Received, -1);

	Packets.Sent(1, 101, 680, 1, 0, 0);
	EXPECT_EQ(Packets.At(0).m_Fire, 9);
	EXPECT_EQ(Packets.At(1).m_Fire, 0);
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

TEST(QmSmoothness, LateGpuReadbackCannotOverwriteANewerFrameAfterRingWrap)
{
	qm_smoothness::SGpuCompletion Slot;
	const qm_smoothness::SGpuTarget Early{&Slot, 3};
	const qm_smoothness::SGpuTarget Later{&Slot, 7};
	Later.Complete(80, 1000, 90, 100, 12);
	Early.Complete(1, 200, 3, 4, 5);
	EXPECT_EQ(Slot.m_Sequence, 7u);
	EXPECT_EQ(Slot.m_Submit, 80u);
	EXPECT_EQ(Slot.m_Start, 90u);
	EXPECT_EQ(Slot.m_End, 100u);
	EXPECT_EQ(Slot.m_DurationNs, 1000u);
	EXPECT_EQ(Slot.m_DeviationNs, 12u);
	const qm_smoothness::SGpuTarget Uncalibrated{&Slot, 11};
	Uncalibrated.Complete(140, 300, 0, 0, 0);
	EXPECT_EQ(Slot.m_Sequence, 11u);
	EXPECT_EQ(Slot.m_DurationNs, 300u);
	EXPECT_EQ(Slot.m_End, 0u);
}
