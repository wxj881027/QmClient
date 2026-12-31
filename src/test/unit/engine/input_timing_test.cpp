#include <engine/client/input_timing.h>

#include <gtest/gtest.h>

#include <chrono>
#include <limits>

namespace
{
	using namespace std::chrono_literals;

	class InputTiming : public testing::Test
	{
	protected:
		CInputTiming m_Timing;

		void SetUp() override
		{
			m_Timing.SetPrecision(true);
			ASSERT_EQ(ApplyAt(1s), 12ms);
		}

		std::chrono::nanoseconds ApplyAt(std::chrono::nanoseconds Now, bool Dual = false)
		{
			return m_Timing.Apply(10, 12, Now, false, false, Dual, false);
		}
	};
}

TEST_F(InputTiming, TwoConnectionsContributeTheirOwnFeedbackButCorrectClockOnce)
{
	const auto A = m_Timing.Observe(0, 110, 12, 10, 1010ms, true, true);
	const auto B = m_Timing.Observe(1, 110, 12, -8, 1015ms, true, true);
	EXPECT_TRUE(A.m_Fresh && A.m_CorrectClock);
	EXPECT_TRUE(B.m_Fresh);
	EXPECT_FALSE(B.m_CorrectClock);
	EXPECT_FALSE(m_Timing.Observe(1, 110, 12, -15, 1020ms, true, true).m_Fresh);
	EXPECT_FALSE(m_Timing.Observe(0, 108, 12, -15, 1020ms, true, true).m_CorrectClock);
	EXPECT_EQ(ApplyAt(1020ms, true), 12ms);

	EXPECT_TRUE(m_Timing.Observe(1, 112, 12, -4, 1050ms, true, true).m_CorrectClock);
	EXPECT_FALSE(m_Timing.Observe(0, 111, 12, 11, 1051ms, true, true).m_CorrectClock);
	EXPECT_EQ(ApplyAt(1052ms, true), 18ms);
	m_Timing.DisconnectDummy();
	EXPECT_EQ(ApplyAt(1152ms), 12ms);
	EXPECT_TRUE(m_Timing.Observe(1, 112, 12, -1, 1152ms, true, true).m_Fresh);
}

TEST_F(InputTiming, LateSpikeCannotRaiseReserveWithoutASecondRecentMiss)
{
	m_Timing.Observe(0, 103, 12, -70, 1040ms, true, false);
	EXPECT_EQ(ApplyAt(1040ms), 12ms);
	m_Timing.Observe(0, 131, 12, -2, 1600ms, true, false);
	EXPECT_EQ(ApplyAt(1600ms), 12ms);
	m_Timing.Observe(0, 132, 12, -3, 1620ms, true, false);
	EXPECT_EQ(ApplyAt(1620ms), 16ms);
	EXPECT_EQ(ApplyAt(1620ms), 16ms);
	EXPECT_EQ(ApplyAt(3s), 16ms);
	EXPECT_EQ(ApplyAt(5s), 12ms);
}

TEST_F(InputTiming, LargeNegativeFeedbackIsBoundedAndModeChangesClearHistory)
{
	const int Lowest = std::numeric_limits<int>::min();
	m_Timing.Observe(0, 100, 12, Lowest, 1020ms, true, false);
	m_Timing.Observe(0, 101, 12, Lowest, 1040ms, true, false);
	EXPECT_EQ(ApplyAt(1040ms), 31ms);
	EXPECT_EQ(m_Timing.Apply(10, 12, 1050ms, false, true, false, false), 12ms);
	EXPECT_FALSE(m_Timing.Observe(0, 101, 12, 10, 1051ms, false, false).m_CorrectClock);
	m_Timing.ClearMargin();
	EXPECT_FALSE(m_Timing.Observe(0, 101, 12, 10, 1052ms, false, false).m_CorrectClock);
	m_Timing.SetPrecision(false);
	EXPECT_TRUE(m_Timing.Observe(0, 101, 12, 10, 1053ms, true, false).m_CorrectClock);
	m_Timing.SetPrecision(true);
	EXPECT_EQ(ApplyAt(1070ms), 12ms);
	EXPECT_TRUE(m_Timing.Observe(0, 1, 12, 10, 1071ms, true, false).m_CorrectClock);
}

TEST_F(InputTiming, ReleasingReserveIsBasedOnElapsedTimeNotFrameCount)
{
	m_Timing.Observe(1, 100, 12, -8, 1020ms, true, true);
	m_Timing.Observe(1, 101, 12, -8, 1040ms, true, true);
	const auto Raised = ApplyAt(1040ms, true);
	ASSERT_GT(Raised, 12ms);
	m_Timing.DisconnectDummy();
	auto Fast = m_Timing;
	auto Time = 1040ms;
	for(int i = 0; i < 40; ++i)
	{
		Time += 1ms;
		Fast.Apply(10, 12, Time, false, false, false, false);
	}
	EXPECT_EQ(Fast.Apply(10, 12, Time, false, false, false, false), ApplyAt(Time));
	EXPECT_GT(ApplyAt(Time), 12ms);
}

TEST_F(InputTiming, LegacyModeKeepsItsSingleAndDualConnectionBehavior)
{
	m_Timing.SetPrecision(false);
	for(int Tick = 1; Tick <= 150; ++Tick)
	{
		const auto Now = 1s + 40ms * Tick;
		EXPECT_TRUE(m_Timing.Observe(0, Tick, 12, 12, Now, true, true).m_CorrectClock);
		EXPECT_TRUE(m_Timing.Observe(1, Tick, 12, -8, Now, true, true).m_CorrectClock);
		EXPECT_EQ(ApplyAt(Now, true), 12ms);
	}
}

TEST_F(InputTiming, IgnoredSpikeLeavesSameTickAvailableForHealthyPeer)
{
	ASSERT_TRUE(m_Timing.Observe(1, 100, 12, -70, 1020ms, false, true).m_CorrectClock);
	m_Timing.ClockSampleIgnored(100);
	EXPECT_FALSE(m_Timing.Observe(1, 100, 12, 9, 1021ms, false, true).m_Fresh);
	EXPECT_FALSE(m_Timing.Observe(0, 99, 12, 7, 1022ms, false, true).m_CorrectClock);
	EXPECT_TRUE(m_Timing.Observe(0, 100, 12, 7, 1023ms, false, true).m_CorrectClock);
	m_Timing.DisconnectDummy();
	EXPECT_FALSE(m_Timing.Observe(1, 100, 12, 12, 1024ms, false, true).m_CorrectClock);
}

TEST_F(InputTiming, DuplicateSpikesAndDelayedRetriesNeverCorrectNewerClock)
{
	ASSERT_TRUE(m_Timing.Observe(0, 100, 12, -60, 1020ms, false, true).m_CorrectClock);
	m_Timing.ClockSampleIgnored(100);
	EXPECT_FALSE(m_Timing.Observe(1, 100, 12, -65, 1021ms, false, true).m_CorrectClock);
	ASSERT_TRUE(m_Timing.Observe(1, 101, 12, 9, 1040ms, false, true).m_CorrectClock);
	m_Timing.ClockSampleIgnored(100);
	EXPECT_FALSE(m_Timing.Observe(0, 101, 12, 10, 1041ms, false, true).m_CorrectClock);
}

TEST(InputClock, DriftRepairSelectsSendTickAndInterpolationFromSameClock)
{
	const int64_t aSamples[] = {0, 4000000000LL, 42949672960000000LL, std::numeric_limits<int64_t>::min(), std::numeric_limits<int64_t>::max()};
	for(const int64_t Now : aSamples)
	{
		const auto Prediction = CInputTiming::SamplePrediction(Now, 99, 2000000000, 50, 50, 1000000000);
		EXPECT_EQ(Prediction.m_ResetTime, 2040000000);
		EXPECT_EQ(Prediction.m_Tick, 103);
		EXPECT_FLOAT_EQ(Prediction.m_Intra, 0.0f);
	}
}

TEST(InputClock, ValidInterpolationAtLatencyBoundaryIsNotRebased)
{
	const auto Early = CInputTiming::SamplePrediction(965, 99, 2000, 50, 50, 1000);
	EXPECT_EQ(Early.m_ResetTime, 0);
	EXPECT_EQ(Early.m_Tick, 49);
	EXPECT_FLOAT_EQ(Early.m_Intra, 0.25f);
	const auto Late = CInputTiming::SamplePrediction(2975, 99, 2000, 50, 50, 1000);
	EXPECT_EQ(Late.m_ResetTime, 0);
	EXPECT_EQ(Late.m_Tick, 149);
	EXPECT_FLOAT_EQ(Late.m_Intra, 0.75f);
}

TEST_F(InputTiming, ViewChangeNeverBecomesNetworkJitter)
{
	m_Timing.ObserveLatency(0, 40.0f, 1s);
	m_Timing.ObserveLatency(1, 95.0f, 1060ms);
	EXPECT_FLOAT_EQ(m_Timing.JitterMs(0), 0.0f);
	EXPECT_FLOAT_EQ(m_Timing.JitterMs(1), 0.0f);
	const auto &Main = m_Timing.ObserveLatency(0, 60.0f, 1120ms);
	EXPECT_FLOAT_EQ(Main.m_AverageMs, 43.0f);
	EXPECT_FLOAT_EQ(Main.m_JitterMs, 3.0f);
	m_Timing.ObserveLatency(1, 55.0f, 1180ms);
	EXPECT_FLOAT_EQ(m_Timing.JitterMs(1), 6.0f);
	m_Timing.DisconnectDummy();
	EXPECT_FLOAT_EQ(m_Timing.JitterMs(1), 0.0f);
	EXPECT_FLOAT_EQ(m_Timing.JitterMs(0), 3.0f);
	EXPECT_FLOAT_EQ(m_Timing.ObserveLatency(1, 25.0f, 1190ms).m_AverageMs, 25.0f);
	EXPECT_FLOAT_EQ(m_Timing.ObserveLatency(0, 90.0f, 3s).m_JitterMs, 0.0f);
}

TEST_F(InputTiming, PreviousViewRepliesStillCorrectSharedClockWithoutAdjustingNewVisualLead)
{
	m_Timing.BeginView(1, 110);
	const auto Old = m_Timing.Observe(1, 110, 12, -2, 1040ms, true, true);
	EXPECT_TRUE(Old.m_Fresh);
	EXPECT_TRUE(Old.m_CorrectClock);
	EXPECT_FALSE(Old.m_CurrentView);
	const auto New = m_Timing.Observe(1, 111, 12, 6, 1060ms, true, true);
	EXPECT_TRUE(New.m_CurrentView);
	EXPECT_FALSE(m_Timing.Observe(1, 111, 12, -1, 1061ms, true, true).m_CurrentView);
	m_Timing.Reset();
	m_Timing.SetPrecision(true);
	EXPECT_TRUE(m_Timing.Observe(0, 80, 12, 6, 1080ms, true, false).m_CurrentView);
}

TEST_F(InputTiming, PrecisionToggleKeepsInFlightRepliesOnThePreviousView)
{
	m_Timing.BeginView(1, 110);
	m_Timing.SetPrecision(false);
	m_Timing.SetPrecision(true);
	const auto Delayed = m_Timing.Observe(1, 110, 12, -4, 1250ms, true, true);
	EXPECT_TRUE(Delayed.m_Fresh);
	EXPECT_TRUE(Delayed.m_CorrectClock);
	EXPECT_FALSE(Delayed.m_CurrentView);
	EXPECT_TRUE(m_Timing.Observe(1, 111, 12, 8, 1270ms, true, true).m_CurrentView);

	m_Timing.Reset();
	m_Timing.SetPrecision(true);
	EXPECT_TRUE(m_Timing.Observe(1, 80, 12, 8, 1350ms, true, true).m_CurrentView);
}

TEST_F(InputTiming, ReconnectingDummyOnlyForgetsItsOwnViewBoundary)
{
	m_Timing.BeginView(1, 120);
	m_Timing.BeginView(0, 125);
	m_Timing.DisconnectDummy();
	EXPECT_FALSE(m_Timing.Observe(0, 124, 12, -4, 1120ms, true, false).m_CurrentView);
	EXPECT_TRUE(m_Timing.Observe(0, 126, 12, 8, 1160ms, true, false).m_CurrentView);
	const auto Reconnected = m_Timing.Observe(1, 119, 12, 8, 1180ms, true, true);
	EXPECT_TRUE(Reconnected.m_CurrentView);
	EXPECT_FALSE(Reconnected.m_CorrectClock);
}

TEST(InputClock, ACorrectionAcrossTheSentTickBoundaryCannotReplayThePreviousPhase)
{
	const auto Sample = [](int64_t Now) {
		return CInputTiming::SamplePrediction(Now, 98, 2000000000, 50, 50, 1000000000);
	};
	const auto Before = Sample(2002000000);
	ASSERT_EQ(Before.m_Tick, 101);
	EXPECT_FLOAT_EQ(Before.m_Intra, .1f);
	const auto Earlier = Sample(1999000000);
	EXPECT_EQ(Earlier.m_Tick, 100);
	EXPECT_FLOAT_EQ(Earlier.m_Intra, .95f);
	EXPECT_FLOAT_EQ(Earlier.PresentationIntra(101, .1f), .1f);
	EXPECT_FLOAT_EQ(Sample(2001000000).PresentationIntra(101, .1f), .1f);
	EXPECT_FLOAT_EQ(Sample(2003000000).PresentationIntra(101, .1f), .15f);
	EXPECT_FLOAT_EQ(Sample(2020000000).PresentationIntra(101, .99f), 0.0f);
	const auto Reset = Sample(0);
	ASSERT_NE(Reset.m_ResetTime, 0);
	EXPECT_FLOAT_EQ(Reset.PresentationIntra(1000, .9f), Reset.m_Intra);
}

TEST(InputClock, LivePreviewSurvivesAnAuthoritativeSnapshotCatchingThePrediction)
{
	// 本机 50Hz 预测中，快照从 308 一次推进到 310，预测端点仍是 310。
	EXPECT_TRUE(CInputTiming::NeedsPrediction(310, 308, 50, true));
	EXPECT_TRUE(CInputTiming::NeedsPrediction(310, 310, 50, true));
	EXPECT_TRUE(CInputTiming::NeedsPrediction(311, 310, 50, true));
	EXPECT_FALSE(CInputTiming::NeedsPrediction(310, 310, 50, false));
	EXPECT_TRUE(CInputTiming::NeedsPrediction(311, 310, 50, false));
	EXPECT_FALSE(CInputTiming::NeedsPrediction(310, 311, 50, true));
	EXPECT_FALSE(CInputTiming::NeedsPrediction(360, 310, 50, true));
	EXPECT_FALSE(CInputTiming::NeedsPrediction(0, 0, 50, true));
	EXPECT_TRUE(CInputTiming::NeedsPrediction(std::numeric_limits<int>::max(), std::numeric_limits<int>::max() - 1, 50, true));
}

TEST_F(InputTiming, BatchedLateRepliesCannotSkipAnInputAfterStableReduction)
{
	auto Now = 1000ms;
	auto Applied = m_Timing.Apply(10, 40, Now, false, false, false, false);
	for(int Tick = 1; Tick <= 150; ++Tick)
	{
		Now += 40ms;
		const int Sent = (int)std::chrono::duration_cast<std::chrono::milliseconds>(Applied).count();
		m_Timing.Observe(0, Tick, Sent, Sent, Now, true, false);
		Applied = m_Timing.Apply(10, 40, Now, false, false, false, false);
	}
	ASSERT_EQ(Applied, 21ms);

	Now += 40ms;
	m_Timing.Observe(0, 151, 21, -48, Now, true, false);
	m_Timing.Observe(0, 152, 21, -48, Now, true, false);
	// 旧时间已到了发第 154 拍的窗口，不能由自动余量直接推到第 155 拍。
	const CInputTiming::SPhase Phase{3058ms, 20ms, 153};
	const auto Protected = m_Timing.Apply(10, 40, Now, false, false, false, false, Phase);
	EXPECT_GT(Protected, Applied);
	EXPECT_LT(Phase.m_WithoutMargin + Protected, 3080ms);
	EXPECT_EQ(m_Timing.Apply(10, 40, Now, false, false, false, false, Phase), Protected);
	const auto Next = m_Timing.Apply(10, 40, Now + 1ms, false, false, false, false, {3059ms, 20ms, 154});
	EXPECT_GT(Next, Protected);
	EXPECT_LT(3059ms + Next, 3100ms);
	const auto Fast = m_Timing.Apply(10, 40, Now + 2ms, false, false, false, false, {3060ms, 20ms, 155});
	EXPECT_LE(Fast, Applied + 19ms + 2ms);
	EXPECT_EQ(m_Timing.Apply(10, 40, Now + 21ms, false, false, false, false, {3079ms, 20ms, 156}), 59ms);
}

TEST(InputPhase, BoundsOnlyAdditionalAutomaticLeadWithoutDelayingClockCatchUp)
{
	const CInputTiming::SPhase Before{1989ms, 20ms, 100};
	EXPECT_EQ(Before.BoundIncrease(10ms, 16ms), 16ms);
	EXPECT_LT(Before.BoundIncrease(10ms, 45ms), 30ms);
	const CInputTiming::SPhase AtBoundary{1990ms, 20ms, 100};
	EXPECT_EQ(AtBoundary.BoundIncrease(10ms, 16ms), 16ms);
	const CInputTiming::SPhase CatchUp{2089ms, 20ms, 100};
	const auto Increase = CatchUp.BoundIncrease(10ms, 30ms);
	EXPECT_GE(Increase, 10ms);
	EXPECT_LT(2089ms + Increase, 2100ms);
	EXPECT_EQ(CatchUp.BoundIncrease(10ms, 8ms), 8ms);
	const CInputTiming::SPhase NoHistory{};
	EXPECT_EQ(NoHistory.BoundIncrease(10ms, 50ms), 50ms);
}

TEST_F(InputTiming, BufferedRepliesFromDistantInputTicksDoNotConfirmTheSameBurst)
{
	m_Timing.Observe(0, 100, 12, -9, 1200ms, true, false);
	m_Timing.Observe(0, 150, 12, -9, 1200ms, true, false);
	EXPECT_EQ(ApplyAt(1200ms), 12ms);
	m_Timing.Observe(0, 151, 12, -4, 1200ms, true, false);
	EXPECT_EQ(ApplyAt(1200ms), 18ms);
}

TEST_F(InputTiming, RepeatedRenderSamplesDoNotIncreaseRiseBudget)
{
	auto Fast = m_Timing;
	const CInputTiming::SPhase Phase{2000ms, 20ms, 101};
	const auto Raise = [&](CInputTiming &Timing, std::chrono::nanoseconds At) {
		return Timing.Apply(10, 70, At, false, false, false, false, Phase);
	};
	EXPECT_EQ(Raise(m_Timing, 1100ms), 31ms);
	EXPECT_EQ(Raise(Fast, 1100ms), 31ms);
	for(int i = 1; i < 40; ++i)
		EXPECT_LE(Raise(Fast, 1100ms + i * 250us), 31ms + i * 250us);
	EXPECT_EQ(Raise(m_Timing, 1110ms), Raise(Fast, 1110ms));
}
