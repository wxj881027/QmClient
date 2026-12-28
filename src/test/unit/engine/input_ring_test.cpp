#include <engine/client/input_ring.h>

#include <gtest/gtest.h>

#include <limits>

namespace
{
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
