#include <game/client/components/envelope_state.h>

#include <gtest/gtest.h>

#include <limits>

using namespace std::chrono_literals;

TEST(EnvelopeStateTime, SnapshotSamplingKeepsTickSpacingAndMapOffset)
{
	const auto Sample = EnvelopeStateTime::OnlineSampleTime(990, 1002, 1000, 0.25, false, -2);
	ASSERT_TRUE(Sample);
	EXPECT_EQ(*Sample, 208ms);
}

TEST(EnvelopeStateTime, PredictionSamplesBetweenThePreviousAndPredictedTick)
{
	const auto Sample = EnvelopeStateTime::OnlineSampleTime(990, 1002, 0, 0.25, true, 0);
	ASSERT_TRUE(Sample);
	EXPECT_EQ(*Sample, 225ms);
}

TEST(EnvelopeStateTime, RoundStartDifferenceCanExceedTheSnapshotIntegerRange)
{
	const auto Sample = EnvelopeStateTime::OnlineSampleTime(std::numeric_limits<int>::min(), 101, 100, 0.5, false, 0);
	ASSERT_TRUE(Sample);
	EXPECT_EQ(*Sample, 42949674970ms);
}

TEST(EnvelopeStateTime, TickSpacingIsWidenedBeforeInterpolation)
{
	const auto Sample = EnvelopeStateTime::OnlineSampleTime(0, std::numeric_limits<int>::max(), std::numeric_limits<int>::min(), 0.5, false, 0);
	ASSERT_TRUE(Sample);
	EXPECT_EQ(*Sample, -10ms);
}

TEST(EnvelopeStateTime, InvalidFractionDoesNotProduceASample)
{
	EXPECT_FALSE(EnvelopeStateTime::OnlineSampleTime(0, 1, 0, std::numeric_limits<double>::infinity(), false, 0));
	EXPECT_FALSE(EnvelopeStateTime::OnlineSampleTime(0, 1, 0, std::numeric_limits<double>::quiet_NaN(), true, 0));
}

TEST(EnvelopeStateTime, OutOfRangeNanosecondSumDoesNotProduceASample)
{
	EXPECT_FALSE(EnvelopeStateTime::OnlineSampleTime(std::numeric_limits<int>::min(), std::numeric_limits<int>::max(), std::numeric_limits<int>::max() - 1, 4.6e11, false, 0));
}

TEST(EnvelopeStateTime, MovingWaterTracksFractionalFastInputOnlyOnPredictedTicks)
{
	EXPECT_NEAR(EnvelopeStateTime::MovingQuadSeconds(100, 112, 108, 0.25, true, 15), 0.240, 1e-9);
	EXPECT_NEAR(EnvelopeStateTime::MovingQuadSeconds(100, 112, 108, 0.25, false, 15), 0.180, 1e-9);
	EXPECT_NEAR(EnvelopeStateTime::MovingQuadSeconds(100, 108, 0, 0.5, true, 0), 0.150, 1e-9);
}

TEST(EnvelopeStateTime, MovingWaterPreservesFractionalQpiTimeAcrossTickBoundaries)
{
	// 0.7 + 0.78125 拍跨过常规末拍。提前量含 0.625 毫秒，不能四舍五入。
	const auto Before = EnvelopeStateTime::MovingQuadSeconds(12300000, 12300012, 0, .7 + .78125, true, 0);
	const auto After = EnvelopeStateTime::MovingQuadSeconds(12300000, 12300013, 0, .48125, true, 0);
	EXPECT_NEAR(Before, .249625, 1e-9);
	EXPECT_NEAR(Before, After, 1e-9);
}

TEST(EnvelopeStateTime, GhostWaterUsesSourceRoundAndStartOfPlaybackTick)
{
	EXPECT_DOUBLE_EQ(EnvelopeStateTime::GhostQuadSeconds(32000, 32011, 0.25), 0.225);
	EXPECT_DOUBLE_EQ(EnvelopeStateTime::GhostQuadSeconds(32000, 32000, 0.0), 0.0);
	EXPECT_DOUBLE_EQ(EnvelopeStateTime::GhostQuadSeconds(0, 100, 0.5), 2.01);
}
