#include <engine/client/prediction_window.h>

#include <gtest/gtest.h>

namespace
{
	constexpr int64_t TICK = SPredictionWindow::TICK;

	void ExpectPhase(const SPredictionWindow::SPoint &Point, int Tick, float Intra)
	{
		EXPECT_EQ(Point.m_Tick, Tick);
		EXPECT_FLOAT_EQ(Point.m_Intra, Intra);
	}
}

TEST(PredictionWindow, CrossedClocksKeepSignedLeadButNeverSampleBeyondPrediction)
{
	const SPredictionWindow Window{1, 42 * TICK, 41 * TICK + TICK / 4};
	EXPECT_FLOAT_EQ(Window.LeadMs(), -15.0f);
	for(float Mix : {-1.0f, 0.0f, 0.5f, 1.0f, 2.0f})
	{
		ExpectPhase(Window.Sample(Mix), 42, 0.25f);
		ExpectPhase(Window.Sample(Mix, 4), 42, 0.25f);
	}
}

TEST(PredictionWindow, FreezeLagIsBoundedByBothTheConfiguredDelayAndGameTime)
{
	const SPredictionWindow Window{2, 95 * TICK, 100 * TICK};
	ExpectPhase(Window.Sample(-0.25f), 96, 0.0f);
	ExpectPhase(Window.Sample(0.5f), 98, 0.5f);
	ExpectPhase(Window.Sample(0.0f, 7), 96, 0.0f);
	ExpectPhase(Window.Sample(0.0f, 3), 98, 0.0f);
	ExpectPhase(Window.Sample(0.25f, 3), 98, 0.75f);
	ExpectPhase(Window.Sample(0.0f, 0), 101, 0.0f);
	ExpectPhase(Window.Sample(1.25f, 4), 101, 0.0f);
}

TEST(PredictionWindow, LocalPresentationHoldsOnlyTheDisplayedEndpointAcrossAClockCorrection)
{
	const SPredictionWindow Raw{3, 48 * TICK, 50 * TICK - TICK / 4};
	const auto Held = Raw.Presented(51, 0.25f);
	ExpectPhase(Held.Sample(1.0f), 51, 0.25f);
	ExpectPhase(Held.Sample(0.0f, 1), 50, 0.25f);
	ExpectPhase(Held.Sample(0.0f), 49, 0.0f);
	ExpectPhase(Raw.Sample(1.0f), 50, 0.75f);
	ExpectPhase(Raw.Presented(50, 0.5f).Sample(1.0f), 50, 0.75f);
	EXPECT_FLOAT_EQ(Raw.LeadMs(), 35.0f);
	EXPECT_EQ(Held.m_At, Raw.m_At);
}

TEST(PredictionWindow, ProjectileOffsetRespectsWholeTicksAndNeverRetreatsPastTheSnapshot)
{
	const SPredictionWindow Window{4, 20 * TICK, 25 * TICK + TICK / 2};
	EXPECT_EQ(Window.ProjectileTick(26, 21, 0, 100), 26);
	EXPECT_EQ(Window.ProjectileTick(26, 21, 0, 50), 24);
	EXPECT_EQ(Window.ProjectileTick(26, 21, 39, 0), 25);
	EXPECT_EQ(Window.ProjectileTick(26, 21, 40, 100), 24);
	EXPECT_EQ(Window.ProjectileTick(26, 21, 500, 0), 22);
	EXPECT_EQ(Window.ProjectileTick(26, 24, 500, 0), 25);
	EXPECT_EQ(Window.ProjectileTick(26, 26, 500, 0), 26);
}

TEST(PredictionWindow, LongSessionKeepsTheFractionAtTheServerTickBoundary)
{
	constexpr int Last = 1'000'000'000;
	const SPredictionWindow Window{5, (Last - 1) * TICK, Last * TICK + TICK / 2};
	ExpectPhase(Window.Sample(0.5f), Last, 0.75f);
	ExpectPhase(Window.Sample(1.0f), Last + 1, 0.5f);
}

TEST(PredictionWindow, DelayedPresentationUsesAdjacentEndpointsEvenAtLargeTickNumbers)
{
	const SPredictionWindow Window{0, 20 * TICK, 23 * TICK + TICK / 2};
	EXPECT_FLOAT_EQ(Window.Lag(0.5f, 5), 1.75f);
	EXPECT_FLOAT_EQ(Window.Lag(0.0f, 2), 2.0f);
	EXPECT_FLOAT_EQ(Window.Lag(1.0f, 2), 0.0f);
	constexpr int Now = 1'000'000'000;
	ExpectPhase(SPredictionWindow::Delayed(Now, 0.25f, -1.75f), Now - 2, 0.5f);
	ExpectPhase(SPredictionWindow::Delayed(Now, 0.5f, -0.5f), Now, 0.0f);
	ExpectPhase(SPredictionWindow::Delayed(Now, 1.0f, 0.0f), Now, 1.0f);
	ExpectPhase(SPredictionWindow::Delayed(Now, 0.25f, 0.75f), Now, 0.25f);
}
