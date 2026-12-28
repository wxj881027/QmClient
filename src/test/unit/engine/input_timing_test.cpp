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
