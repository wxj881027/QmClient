#include <engine/client/input_ring.h>

#include <gtest/gtest.h>

#include <limits>
#include <optional>

namespace
{
	auto SubmitAt(int64_t Time)
	{
		return [Time](int, int, std::span<const int>) { return std::optional<int64_t>{Time}; };
	}

	std::optional<int64_t> FailedSubmission(int, int, std::span<const int>)
	{
		return std::nullopt;
	}

	template<size_t Capacity>
	const int *Send(CInputRing<2, Capacity> &Ring, int Tick, int Value)
	{
		int *pBuffer = Ring.WriteBuffer();
		pBuffer[0] = Value;
		pBuffer[1] = 0;
		Ring.Publish(Tick, {Tick, Value, 0});
		return pBuffer;
	}
}

TEST(QmInputRing, FindsTheLatestRecordNotAfterTheRequestedTick)
{
	CInputRing<2, 8> Ring;
	const int *pFirst = Send(Ring, 106, 106);
	const int *pLast = Send(Ring, 112, 112);
	Send(Ring, 100, 100);
	EXPECT_EQ(Ring.Latest(108), pFirst);
	EXPECT_EQ(Ring.Latest(200), pLast);
	ASSERT_NE(Ring.SentAt(106), nullptr);
	EXPECT_EQ(Ring.SentAt(106)->m_PredictedTime, 106);
	EXPECT_EQ(Ring.SentAt(108), nullptr);
}

TEST(QmInputRing, FindsRecordsWhoseSlotDoesNotMatchTheirTick)
{
	CInputRing<2, 8> Ring;
	ASSERT_NE(207 % 8, Ring.NextSlot());
	const auto *pInput = Send(Ring, 207, 207);
	EXPECT_EQ(Ring.Latest(207), pInput);
	EXPECT_EQ(*pInput, 207);
}

TEST(QmInputRing, ReturnsNothingBeforeTheOldestRecordOrOnAnEmptyRing)
{
	CInputRing<2, 8> Ring;
	EXPECT_EQ(Ring.Latest(1000), nullptr);
	Send(Ring, 300, 300);
	EXPECT_EQ(Ring.Latest(299), nullptr);
}

TEST(QmInputRing, KeepsReturningTheSameRecordForTicksBeyondIt)
{
	CInputRing<2, 8> Ring;
	const auto *pHeld = Send(Ring, 500, 500);
	for(int Tick = 500; Tick <= 505; Tick++)
		EXPECT_EQ(Ring.Latest(Tick), pHeld) << Tick;
}

TEST(QmInputRing, RangeCarriesHeldInputsAcrossWrapAndSkipsFutureChanges)
{
	CInputRing<2, 4> Ring;
	Send(Ring, 75, 0);
	Send(Ring, 82, 0);
	Send(Ring, 91, 1);
	const int *pHeld = Send(Ring, 98, 2);
	const int *pNext = Send(Ring, 102, 3);
	Send(Ring, 105, 4);
	const int *apInputs[5];
	Ring.Range(100, apInputs);
	EXPECT_EQ(apInputs[0], pHeld);
	EXPECT_EQ(apInputs[1], apInputs[0]);
	EXPECT_EQ(apInputs[2], pNext);
	EXPECT_EQ(apInputs[4], apInputs[2]);
	EXPECT_EQ(Ring.SentAt(82), nullptr);
}

TEST(QmInputRing, RangeMatchesSingleLookupsForUnorderedAndDuplicateTicks)
{
	CInputRing<2, 8> Ring;
	const int *pLast = Send(Ring, 113, 1);
	const int *pFirst = Send(Ring, 100, 2);
	Send(Ring, 113, 3);
	const int *pMiddle = Send(Ring, 101, 4);
	Send(Ring, 100, 5);
	const int *apInputs[50];
	for(const int Start : {95, 100, 101, 112, 113, 120})
	{
		Ring.Range(Start, apInputs);
		for(int Offset = 0; Offset < 50; ++Offset)
		{
			const int Tick = Start + Offset;
			const int *pExpected = Tick < 100 ? nullptr : Tick < 101 ? pFirst : Tick < 113 ? pMiddle : pLast;
			EXPECT_EQ(apInputs[Offset], pExpected) << Tick;
			EXPECT_EQ(Ring.Latest(Tick), pExpected) << Tick;
		}
	}
}

TEST(QmInputRing, ReusingRangeAfterSwitchAndResetDoesNotCarryOldInputs)
{
	CInputRing<2, 4> Main, Dummy;
	const int *pMain = Send(Main, 499, 1);
	const int *pDummy = Send(Dummy, 501, 2);
	const int *apInputs[3];
	Main.Range(500, apInputs);
	EXPECT_EQ(apInputs[2], pMain);
	Dummy.Range(500, apInputs);
	EXPECT_EQ(apInputs[0], nullptr);
	EXPECT_EQ(apInputs[1], pDummy);
	Dummy.Reset();
	Dummy.Range(500, apInputs);
	for(const int *pInput : apInputs)
		EXPECT_EQ(pInput, nullptr);
	EXPECT_EQ(Dummy.SentAt(501), nullptr);
	EXPECT_EQ(Dummy.NextSlot(), 0u);
	Dummy.Range(500, {});
}

TEST(QmInputRing, InputLinksFollowTheSelectedPacketAcrossDuplicatesWrapAndRebase)
{
	CInputRing<2, 3> Ring;
	const SInputLink Copy{true, false};
	const SInputLink Own{true, true};
	const auto Capture = [&](int Tick, int Value, SInputLink Link) {
		Ring.WriteBuffer()[0] = Value;
		Ring.Publish(Tick, {Tick, 2, 33}, true, Link);
	};
	Capture(30, 1, Copy);
	Capture(30, 2, Own);
	Capture(29, 3, {});
	ASSERT_NE(Ring.Latest(30), nullptr);
	EXPECT_EQ(*Ring.Latest(30), 1);
	EXPECT_EQ(Ring.LinkAt(30), Copy);
	EXPECT_EQ(Ring.LinkAt(29), SInputLink{});
	EXPECT_EQ(Ring.LinkAt(31), SInputLink{});
	Capture(31, 4, Copy);
	EXPECT_EQ(*Ring.Latest(30), 2);
	EXPECT_EQ(Ring.LinkAt(30), Own);
	Ring.Rebase(31);
	EXPECT_EQ(*Ring.Latest(31), 2);
	EXPECT_EQ(Ring.LinkAt(31), SInputLink{});
	EXPECT_EQ(Ring.LinkAt(30), Own);
	Ring.Reset();
	EXPECT_EQ(Ring.LinkAt(30), SInputLink{});
}

TEST(QmInputRing, LocalInputLinksAreNotPacketPayloadOrTransmissionFeedback)
{
	CInputRing<2, 3> Ring;
	const SInputLink Own{true, true};
	Ring.WriteBuffer()[0] = 61;
	Ring.Send(32, {400, 5}, 27, 1, [&](int Ack, int Tick, std::span<const int> Data) {
		EXPECT_EQ(Ack, 27);
		EXPECT_EQ(Tick, 32);
		EXPECT_EQ(Data.size(), 1u);
		EXPECT_EQ(Data[0], 61);
		EXPECT_EQ(Data.data(), Ring.WriteBuffer());
		return std::optional<int64_t>{}; }, Own);
	EXPECT_EQ(Ring.LinkAt(32), Own);
	ASSERT_NE(Ring.Latest(32), nullptr);
	EXPECT_EQ(*Ring.Latest(32), 61);
	EXPECT_EQ(Ring.SentAt(32), nullptr);
	EXPECT_EQ(Ring.LinkAt(33), SInputLink{});
}

TEST(QmInputRing, FeedbackKeepsTheFrameOfTheActualTransmission)
{
	CInputRing<2, 3> Ring;
	Ring.WriteBuffer()[0] = 1;
	Ring.Send(20, {.m_PredictedTime = 398, .m_PredictionMargin = 10, .m_FrameAt = 100}, 12, 1,
		[](int, int, std::span<const int>) { return std::optional<int64_t>{103}; });
	Ring.Send(20, {.m_PredictedTime = 399, .m_PredictionMargin = 10, .m_FrameAt = 106}, 12, 1,
		[](int, int, std::span<const int>) { return std::optional<int64_t>{107}; });
	const auto *pSent = Ring.FeedbackFor(20, 125, true);
	ASSERT_NE(pSent, nullptr);
	EXPECT_EQ(pSent->m_FrameAt, 100);
	EXPECT_EQ(pSent->m_Time, 103);
}

TEST(QmInputRing, ReplacingLowerSlotRevealsOtherSendAtSameTick)
{
	CInputRing<2, 3> Ring;
	Send(Ring, 11, 1);
	Send(Ring, 10, 2);
	Send(Ring, 10, 3);
	Send(Ring, 10, 4);
	ASSERT_NE(Ring.SentAt(10), nullptr);
	EXPECT_EQ(Ring.SentAt(10)->m_PredictionMargin, 4);
	EXPECT_EQ(Ring.Latest(9), nullptr);
	Send(Ring, 14, 5);
	Send(Ring, 10, 6);
	Send(Ring, -1, 7);
	ASSERT_NE(Ring.SentAt(10), nullptr);
	EXPECT_EQ(Ring.SentAt(10)->m_PredictionMargin, 6);
	EXPECT_EQ(Ring.SentAt(-1), nullptr);
	EXPECT_EQ(Ring.SentAt(11), nullptr);
}

TEST(QmInputRing, RangeHandlesTickLimitsAndSingleSlot)
{
	CInputRing<2, 1> Ring;
	Send(Ring, std::numeric_limits<int>::min(), 5);
	const int *pLast = Send(Ring, std::numeric_limits<int>::max(), 6);
	const int *apInputs[3];
	Ring.Range(std::numeric_limits<int>::max() - 1, apInputs);
	EXPECT_EQ(apInputs[0], nullptr);
	EXPECT_EQ(apInputs[1], pLast);
	EXPECT_EQ(apInputs[2], pLast);
}

TEST(QmInputRing, UnsentWritesNeverReplaceTheOldestPublishedInput)
{
	CInputRing<2, 2> Ring;
	const auto Begin = Ring.Revision();
	const auto *pFirst = Send(Ring, 18, 100);
	const auto *pSecond = Send(Ring, 21, 200);
	const auto Full = Ring.Revision();
	EXPECT_NE(Begin, Full);
	for(int i = 0; i < 50; ++i)
		Ring.WriteBuffer()[0] = i;
	EXPECT_EQ(Ring.Revision(), Full);
	EXPECT_EQ(Ring.Latest(18), pFirst);
	EXPECT_EQ(*pFirst, 100);
	EXPECT_EQ(*pSecond, 200);
	Ring.Publish(23, {23, 0, 0});
	EXPECT_NE(Ring.Revision(), Full);
	EXPECT_EQ(Ring.Latest(18), nullptr);
	EXPECT_EQ(*Ring.Latest(23), 49);
	const auto Sent = Ring.Revision();
	Ring.Reset();
	EXPECT_NE(Ring.Revision(), Sent);
	EXPECT_EQ(Ring.Latest(23), nullptr);
}

TEST(QmInputRing, SkippedRecordsAndDataBuffersWrapIndependentlyOfLogicalSlots)
{
	CInputRing<2, 3> Ring;
	for(int i = 0; i < 40; ++i)
	{
		const auto *pFirst = Send(Ring, 7, i);
		Send(Ring, -1, -1);
		const auto *pOther = Send(Ring, 7, 100 + i);
		EXPECT_EQ(Ring.Latest(7), pFirst);
		EXPECT_EQ(*Ring.Latest(7), i);
		EXPECT_EQ(*pOther, 100 + i);
		EXPECT_EQ(Ring.SentAt(7)->m_PredictionMargin, i);
	}
}

TEST(QmInputRing, TimingReplyUsesFirstRetainedSendAcrossSlotWrap)
{
	CInputRing<2, 4> Ring;
	Send(Ring, 8, 1);
	Send(Ring, 9, 2);
	Send(Ring, 10, 3);
	Send(Ring, 10, 4);
	const auto *pWrapped = Send(Ring, 10, 5);
	ASSERT_NE(Ring.FirstSentAt(10), nullptr);
	EXPECT_EQ(Ring.FirstSentAt(10)->m_PredictionMargin, 3);
	EXPECT_EQ(Ring.Latest(10), pWrapped);
	Send(Ring, 11, 6);
	Send(Ring, 12, 7);
	ASSERT_NE(Ring.FirstSentAt(10), nullptr);
	EXPECT_EQ(Ring.FirstSentAt(10)->m_PredictionMargin, 4);
	Send(Ring, 13, 8);
	ASSERT_NE(Ring.FirstSentAt(10), nullptr);
	EXPECT_EQ(Ring.FirstSentAt(10)->m_PredictionMargin, 5);
	Send(Ring, 14, 9);
	EXPECT_EQ(Ring.FirstSentAt(10), nullptr);
}

TEST(QmInputRing, ClockRebaseKeepsHeldControlsButDiscardsFutureAndOldFeedback)
{
	CInputRing<2, 5> Ring;
	Send(Ring, 91, 1);
	Send(Ring, 120, 2);
	const auto *pHeld = Send(Ring, 97, 3);
	Send(Ring, 100, 4);
	Send(Ring, 110, 5);
	Send(Ring, 100, 6);
	const size_t Next = Ring.NextSlot();
	const auto Revision = Ring.Revision();
	EXPECT_EQ(Ring.LatestTick(), 120);
	Ring.Rebase(100);
	EXPECT_EQ(Ring.LatestTick(), 97);
	EXPECT_NE(Ring.Revision(), Revision);
	EXPECT_EQ(Ring.NextSlot(), Next);
	EXPECT_EQ(Ring.Latest(120), pHeld);
	EXPECT_EQ(Ring.SentAt(97), nullptr);
	EXPECT_EQ(Ring.FirstSentAt(97), nullptr);
	EXPECT_EQ(Ring.FirstSentAt(100), nullptr);
	const auto *pFresh = Send(Ring, 100, 7);
	EXPECT_EQ(Ring.Latest(99), pHeld);
	EXPECT_EQ(Ring.Latest(120), pFresh);
	ASSERT_NE(Ring.SentAt(100), nullptr);
	EXPECT_EQ(Ring.SentAt(100)->m_PredictionMargin, 7);
	Send(Ring, 101, 8);
	EXPECT_EQ(Ring.Latest(99), nullptr);
	for(int Tick = 102; Tick < 130; ++Tick)
		Send(Ring, Tick, Tick);
	EXPECT_EQ(Ring.Latest(124), nullptr);
	ASSERT_NE(Ring.FirstSentAt(125), nullptr);
	EXPECT_EQ(Ring.FirstSentAt(125)->m_PredictionMargin, 125);
}

TEST(QmInputRing, ViewChangeOnlyReservesThePhysicalConnectionThatActuallySentThisTick)
{
	CInputRing<2, 3> Main, Dummy;
	ASSERT_FALSE(Main.BeginSample(104, 96));
	ASSERT_FALSE(Dummy.BeginSample(104, 96));
	Main.WriteBuffer()[0] = 5;
	Main.Send(104, {1040, 8}, 96, 1, SubmitAt(1032));
	const auto Revision = Main.Revision();
	EXPECT_TRUE(Main.ReuseSubmitted(104, 96, FailedSubmission));
	EXPECT_EQ(Main.Revision(), Revision);
	EXPECT_FALSE(Main.ReuseSubmitted(105, 96, FailedSubmission));
	EXPECT_FALSE(Dummy.ReuseSubmitted(104, 96, FailedSubmission));

	Dummy.WriteBuffer()[0] = 7;
	Dummy.Send(104, {1040, 8}, 96, 1, FailedSubmission);
	ASSERT_NE(Dummy.Latest(104), nullptr);
	EXPECT_FALSE(Dummy.ReuseSubmitted(104, 96, FailedSubmission));
	Dummy.WriteBuffer()[0] = 9;
	Dummy.Send(104, {1040, 8}, 96, 1, SubmitAt(1035));
	EXPECT_TRUE(Dummy.ReuseSubmitted(104, 96, FailedSubmission));

	Main.Rebase(105);
	ASSERT_NE(Main.Latest(104), nullptr);
	EXPECT_FALSE(Main.ReuseSubmitted(104, 96, FailedSubmission));
	Dummy.Rebase(104);
	EXPECT_FALSE(Dummy.ReuseSubmitted(104, 96, FailedSubmission));
	Dummy.WriteBuffer()[0] = 11;
	Dummy.Send(104, {1040, 8}, 96, 1, SubmitAt(1036));
	Dummy.Reset();
	EXPECT_FALSE(Dummy.ReuseSubmitted(104, 96, FailedSubmission));
}

TEST(QmInputRing, SameTickViewChangeRetriesOnlyTheMissingSnapshotWithTheSubmittedPayload)
{
	CInputRing<2, 3> Ring;
	Ring.WriteBuffer()[0] = 19;
	Ring.Send(100, {1000, 9}, 94, 1, SubmitAt(991));
	const auto Revision = Ring.Revision();
	ASSERT_TRUE(Ring.Resync(100, FailedSubmission));
	Ring.WriteBuffer()[0] = 42;
	int Retries = 0;
	const auto Retry = [&](int Ack, int Tick, std::span<const int> Data) {
		++Retries;
		EXPECT_EQ(Ack, -1);
		EXPECT_EQ(Tick, 100);
		EXPECT_EQ(Data.size(), 1u);
		EXPECT_EQ(Data[0], 19);
		return std::optional<int64_t>{996};
	};
	EXPECT_TRUE(Ring.ReuseSubmitted(100, -1, Retry));
	EXPECT_TRUE(Ring.ReuseSubmitted(100, -1, Retry));
	EXPECT_EQ(Retries, 1);
	EXPECT_EQ(Ring.Revision(), Revision);
	EXPECT_FALSE(Ring.NeedsSample(101));
	Ring.RequestSnapshot();
	EXPECT_TRUE(Ring.ReuseSubmitted(100, 98, Retry));
	EXPECT_FALSE(Ring.NeedsSample(101));
	EXPECT_EQ(Retries, 1);
}

TEST(QmInputRing, EarlierViewKeepsAnAlreadySubmittedTickWhileWaitingForTheNextResyncPayload)
{
	CInputRing<2, 3> Ring;
	Ring.WriteBuffer()[0] = 4;
	Ring.Send(101, {1010, 8}, 95, 1, SubmitAt(1002));
	Ring.WriteBuffer()[0] = 6;
	Ring.Send(102, {1020, 8}, 96, 1, SubmitAt(1012));
	Ring.RequestSnapshot();
	int Retries = 0;
	const auto Transmit = [&](int, int, std::span<const int>) {
		++Retries;
		return std::optional<int64_t>{1030};
	};
	ASSERT_TRUE(Ring.NeedsSample(101));
	EXPECT_TRUE(Ring.ReuseSubmitted(101, -1, Transmit));
	EXPECT_FALSE(Ring.NeedsSample(101));
	EXPECT_EQ(Retries, 0);
	ASSERT_NE(Ring.Latest(101), nullptr);
	EXPECT_EQ(Ring.Latest(101)[0], 4);
	EXPECT_TRUE(Ring.NeedsSample(103));
	EXPECT_FALSE(Ring.ReuseSubmitted(103, -1, Transmit));
	EXPECT_TRUE(Ring.BeginSample(103, -1, true));
}

TEST(QmInputRing, SnapshotResyncReusesOnlyTheTransmittedInputOnceWithoutAdvancingHistory)
{
	CInputRing<2, 3> Ring;
	auto *pPublished = Ring.WriteBuffer();
	pPublished[0] = 42;
	pPublished[1] = 75;
	int Packets = 0;
	const auto Transmit = [&](int Ack, int Tick, std::span<const int> Data) {
		EXPECT_EQ(Ack, Packets ? -1 : 97);
		EXPECT_EQ(Tick, 103);
		EXPECT_EQ(Data.size(), 2u);
		EXPECT_EQ(Data.data(), pPublished);
		EXPECT_EQ(Data[0], 42);
		EXPECT_EQ(Data[1], 75);
		++Packets;
		return std::optional<int64_t>{Packets == 1 ? 1000 : 1100};
	};
	Ring.Send(103, {1010, 10}, 97, 2, Transmit);
	ASSERT_EQ(Packets, 1);
	const auto Revision = Ring.Revision();
	const size_t Slot = Ring.NextSlot();
	ASSERT_NE(Ring.Latest(103), nullptr);
	EXPECT_EQ(*Ring.Latest(103), 42);
	// 后一拍即使已经写入但还未提交，也不能污染上一拍的重发。
	Ring.WriteBuffer()[0] = 17;
	EXPECT_FALSE(Ring.Resync(102, Transmit));
	EXPECT_TRUE(Ring.Resync(103, Transmit));
	EXPECT_TRUE(Ring.Resync(103, Transmit));
	EXPECT_FALSE(Ring.Resync(104, Transmit));
	EXPECT_EQ(Packets, 2);
	EXPECT_EQ(Ring.Revision(), Revision);
	EXPECT_EQ(Ring.NextSlot(), Slot);
	ASSERT_NE(Ring.FirstSentAt(103), nullptr);
	EXPECT_EQ(Ring.FirstSentAt(103)->m_Time, 1000);
	Ring.Rebase(104);
	EXPECT_FALSE(Ring.Resync(103, Transmit));
}

TEST(QmInputRing, ResyncRetriesTransportFailureAndDropsPayloadOnDisconnect)
{
	CInputRing<2, 3> Ring;
	int Attempts = 0;
	const auto Retry = [&](int Ack, int Tick, std::span<const int> Data) {
		EXPECT_EQ(Tick, 110);
		EXPECT_EQ(Data.size(), 1u);
		if(Ack >= 0)
			return std::optional<int64_t>{1090};
		return ++Attempts >= 2 ? std::optional<int64_t>{1095} : std::nullopt;
	};
	Ring.WriteBuffer()[0] = 8;
	Ring.Send(110, {1100, 8}, 100, 1, Retry);
	EXPECT_TRUE(Ring.Resync(110, Retry));
	EXPECT_TRUE(Ring.Resync(110, Retry));
	EXPECT_TRUE(Ring.Resync(110, Retry));
	EXPECT_EQ(Attempts, 2);
	Ring.Reset();
	EXPECT_FALSE(Ring.Resync(110, Retry));
	Ring.WriteBuffer()[0] = 9;
	Ring.Send(110, {1105, 8}, -1, 1, SubmitAt(1095));
	EXPECT_TRUE(Ring.Resync(110, Retry));
	EXPECT_EQ(Attempts, 2);
}

TEST(QmInputRing, FailedTransmissionCanPredictLocallyWithoutBeingAttributedNetworkFeedback)
{
	CInputRing<2, 3> Ring;
	Ring.WriteBuffer()[0] = 15;
	Ring.Send(120, {1200, 10}, 101, 1, FailedSubmission);
	ASSERT_NE(Ring.Latest(120), nullptr);
	EXPECT_EQ(*Ring.Latest(120), 15);
	EXPECT_EQ(Ring.SentAt(120), nullptr);
	EXPECT_EQ(Ring.FirstSentAt(120), nullptr);
	EXPECT_FALSE(Ring.Resync(120, FailedSubmission));
	Send(Ring, 120, 17);
	ASSERT_NE(Ring.FirstSentAt(120), nullptr);
	EXPECT_EQ(Ring.FirstSentAt(120)->m_PredictionMargin, 17);
}

TEST(QmInputRing, MissingSnapshotDefersSamplingUntilInputDispatchAndOnlyForThatConnection)
{
	CInputRing<2, 3> Main, Dummy;
	Dummy.RequestSnapshot();
	Dummy.RequestSnapshot();
	EXPECT_FALSE(Main.NeedsSample(101));
	EXPECT_TRUE(Dummy.NeedsSample(101));
	EXPECT_TRUE(Dummy.BeginSample(101, -1));
	EXPECT_FALSE(Dummy.NeedsSample(101));
	Dummy.WriteBuffer()[0] = 5;
	Dummy.Send(101, {1010, 10}, -1, 1, SubmitAt(1000));
	EXPECT_FALSE(Dummy.NeedsSample(102));
	EXPECT_FALSE(Main.BeginSample(101, 97));
}

TEST(QmInputRing, IdleInputAlreadySampledDoesNotConsumeAnotherActionInTheSameTick)
{
	CInputRing<2, 3> Ring;
	ASSERT_FALSE(Ring.BeginSample(101, 97));
	Ring.RequestSnapshot();
	EXPECT_FALSE(Ring.NeedsSample(101));
	EXPECT_TRUE(Ring.NeedsSample(102));
	EXPECT_TRUE(Ring.BeginSample(102, -1));
	// 这一拍的分身锤没有载荷，仍然不能重复推进计数器。
	EXPECT_FALSE(Ring.NeedsSample(102));
	EXPECT_TRUE(Ring.BeginSample(103, -1));
	Ring.WriteBuffer()[0] = 7;
	Ring.Send(103, {1030, 10}, -1, 1, SubmitAt(1020));
	EXPECT_FALSE(Ring.BeginSample(104, -1));
}

TEST(QmInputRing, RecoveryBeforeSamplingOrConnectionChangeCancelsOutstandingRequest)
{
	CInputRing<2, 3> Ring;
	Ring.RequestSnapshot();
	EXPECT_FALSE(Ring.BeginSample(100, 98));
	EXPECT_FALSE(Ring.NeedsSample(101));
	Ring.RequestSnapshot();
	Ring.Reset();
	EXPECT_FALSE(Ring.NeedsSample(101));
	Ring.RequestSnapshot();
	Ring.Rebase(102);
	EXPECT_TRUE(Ring.BeginSample(102, -1));
}

TEST(QmInputRing, FailedSnapshotRequestRetriesOnTheNextNormalSampleWithoutAnotherBadPacket)
{
	CInputRing<2, 3> Ring;
	Ring.WriteBuffer()[0] = 3;
	Ring.Send(101, {1010, 10}, 98, 1, SubmitAt(1000));
	ASSERT_TRUE(Ring.Resync(101, FailedSubmission));
	EXPECT_FALSE(Ring.NeedsSample(101));
	ASSERT_TRUE(Ring.BeginSample(102, -1));
	Ring.WriteBuffer()[0] = 4;
	Ring.Send(102, {1020, 10}, -1, 1, FailedSubmission);
	EXPECT_FALSE(Ring.NeedsSample(102));
	EXPECT_TRUE(Ring.BeginSample(103, -1));
}

TEST(QmInputRing, LocalWorkBeforeSubmittingAnInputDoesNotBecomeNetworkDelay)
{
	CInputRing<2, 4> Ring;
	Ring.WriteBuffer()[0] = 3;
	Ring.Send(110, {2100, 10}, 103, 1, SubmitAt(1000));
	const auto *pImmediate = Ring.FeedbackFor(110, 1020, true);
	ASSERT_NE(pImmediate, nullptr);
	EXPECT_EQ(pImmediate->ClockTarget(1030, 7, false), 2123);
	EXPECT_EQ(pImmediate->ClockTarget(1030, 7, true), 2133);

	// 同一取样位置晚 12 个单位提交，服务器报告的余量也会相应少 12。
	Ring.Reset();
	Ring.WriteBuffer()[0] = 3;
	Ring.Send(110, {2100, 10}, 103, 1, SubmitAt(1012));
	const auto *pDelayed = Ring.FeedbackFor(110, 1030, true);
	ASSERT_NE(pDelayed, nullptr);
	EXPECT_EQ(pDelayed->m_Time, 1012);
	EXPECT_EQ(pDelayed->ClockTarget(1030, -5, false), 2123);
	EXPECT_EQ(pDelayed->ClockTarget(1030, -5, true), 2133);
	// 回报解包再晚一帧，只向这一帧投影一次。
	EXPECT_EQ(pDelayed->ClockTarget(1050, -5, false), 2143);
}

TEST(QmInputRing, BufferedFeedbackCannotMatchAReusedTickAfterClockRepair)
{
	CInputRing<2, 4> Ring;
	Ring.WriteBuffer()[0] = 3;
	Ring.Send(110, {2100, 10}, 103, 1, SubmitAt(1000));
	ASSERT_NE(Ring.FeedbackFor(110, 1005, true), nullptr);
	Ring.Rebase(110);
	Ring.WriteBuffer()[0] = 4;
	Ring.Send(110, {3100, 10}, 103, 1, SubmitAt(1020));
	for(bool Precision : {false, true})
	{
		EXPECT_EQ(Ring.FeedbackFor(110, 1005, Precision), nullptr);
		EXPECT_EQ(Ring.FeedbackFor(110, -1, Precision), nullptr);
		const auto *pNew = Ring.FeedbackFor(110, 1020, Precision);
		ASSERT_NE(pNew, nullptr);
		EXPECT_EQ(pNew->m_PredictedTime, 3100);
	}
}

TEST(QmInputRing, FeedbackBeforeARepeatCanStillUseTheFirstSubmissionAcrossWrap)
{
	CInputRing<2, 3> Ring;
	Send(Ring, 107, 1);
	Send(Ring, 108, 2);
	Ring.WriteBuffer()[0] = 3;
	Ring.Send(110, {2100, 10}, 103, 1, SubmitAt(1000));
	Ring.WriteBuffer()[0] = 4;
	Ring.Send(110, {2200, 20}, 103, 1, SubmitAt(1010));
	ASSERT_NE(Ring.FeedbackFor(110, 1005, false), nullptr);
	EXPECT_EQ(Ring.FeedbackFor(110, 1005, false)->m_Time, 1000);
	ASSERT_NE(Ring.FeedbackFor(110, 1020, false), nullptr);
	EXPECT_EQ(Ring.FeedbackFor(110, 1020, false)->m_Time, 1010);
	ASSERT_NE(Ring.FeedbackFor(110, 1020, true), nullptr);
	EXPECT_EQ(Ring.FeedbackFor(110, 1020, true)->m_Time, 1000);
}

TEST(QmInputRing, SnapshotRecoveryUsesLastSubmissionAcrossWrapEvenIfPredictionSelectsAnEarlierSlot)
{
	CInputRing<2, 2> Ring;
	Send(Ring, 40, 10);
	Send(Ring, 41, 11);
	Ring.WriteBuffer()[0] = 12;
	Ring.Send(42, {100, 5}, 40, 1, SubmitAt(90));
	Ring.WriteBuffer()[0] = 13;
	Ring.Send(42, {101, 5}, 40, 1, SubmitAt(92));
	ASSERT_NE(Ring.Latest(42), nullptr);
	EXPECT_EQ(*Ring.Latest(42), 12);
	Ring.WriteBuffer()[0] = 14;
	int Calls = 0;
	const auto SendAgain = [&](int Ack, int Tick, std::span<const int> Input) {
		EXPECT_EQ(Ack, -1);
		EXPECT_EQ(Tick, 42);
		EXPECT_EQ(Input.size(), 1u);
		EXPECT_EQ(Input[0], 13);
		return std::optional<int64_t>{++Calls == 1 ? -1 : 97};
	};
	ASSERT_TRUE(Ring.Resync(42, SendAgain));
	ASSERT_TRUE(Ring.Resync(42, SendAgain));
	ASSERT_TRUE(Ring.Resync(42, SendAgain));
	EXPECT_EQ(Calls, 2);
	EXPECT_EQ(*Ring.Latest(42), 12);
}

TEST(QmInputRing, CancelledRecoveryCannotConsumeAnUnobservedTickOnEitherConnection)
{
	CInputRing<2, 3> Main;
	CInputRing<2, 3> Dummy;
	Main.RequestSnapshot();
	// 同一轮收包中基准已经恢复。主号取消请求，分身没有请求，两边都没有读取实体按键。
	EXPECT_FALSE(Main.BeginSample(202, 199, true));
	EXPECT_FALSE(Dummy.BeginSample(202, -1, true));
	EXPECT_FALSE(Main.NeedsSample(202));
	EXPECT_FALSE(Dummy.NeedsSample(202));

	Main.RequestSnapshot();
	Dummy.RequestSnapshot();
	EXPECT_TRUE(Main.NeedsSample(202));
	EXPECT_TRUE(Dummy.NeedsSample(202));
	EXPECT_TRUE(Main.BeginSample(202, -1, true));
	EXPECT_FALSE(Main.BeginSample(202, -1, true));
	EXPECT_TRUE(Dummy.BeginSample(202, -1, true));
	EXPECT_FALSE(Dummy.BeginSample(202, -1, true));
	EXPECT_TRUE(Main.NeedsSample(203));
	EXPECT_TRUE(Dummy.NeedsSample(203));
}
