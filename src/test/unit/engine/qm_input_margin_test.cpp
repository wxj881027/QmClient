#include <engine/client/qm_input_margin.h>

#include <gtest/gtest.h>

#include <chrono>
#include <limits>

namespace
{
	using namespace std::chrono_literals;

	class QmInputMargin : public ::testing::Test
	{
	protected:
		CQmInputMargin m_Margin;
		std::chrono::nanoseconds m_Now = 1s;
		int m_Tick = 100;
		std::chrono::nanoseconds m_Applied = 22ms;

		int SentMs() const
		{
			return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(m_Applied).count());
		}

		void SetUp() override
		{
			m_Applied = m_Margin.Apply(10, 22, m_Now, false);
		}

		std::chrono::nanoseconds Reply(int TimeLeftMs, std::chrono::nanoseconds Elapsed = 40ms)
		{
			m_Now += Elapsed;
			m_Tick += 2;
			m_Margin.Observe(m_Tick, SentMs(), TimeLeftMs, m_Now);
			m_Applied = m_Margin.Apply(10, 22, m_Now, false);
			return m_Applied;
		}

		void Stable()
		{
			for(int i = 0; i < 140; ++i)
				Reply(SentMs());
		}
	};
}

TEST_F(QmInputMargin, StableRepliesGraduallyReachConfiguredBase)
{
	EXPECT_EQ(m_Applied, 22ms);
	for(int i = 0; i < 40; ++i)
		EXPECT_EQ(Reply(23), 22ms);
	for(int i = 0; i < 100; ++i)
	{
		const auto Before = m_Applied;
		Reply(SentMs() + 1);
		EXPECT_GE(m_Applied, Before - 1ms);
		EXPECT_LE(m_Applied, Before);
		EXPECT_GE(m_Applied, 10ms);
	}
	EXPECT_EQ(m_Applied, 10ms);
}

TEST_F(QmInputMargin, RepeatedOrReorderedRepliesCannotEstablishStability)
{
	Reply(22);
	for(int i = 0; i < 100; ++i)
	{
		m_Now += 40ms;
		m_Margin.Observe(m_Tick - i % 2, 22, 22, m_Now);
		EXPECT_EQ(m_Margin.Apply(10, 22, m_Now, false), 22ms);
	}
}

TEST_F(QmInputMargin, MeasuresEachReplyAgainstTheMarginSentWithItsInput)
{
	Stable();
	ASSERT_EQ(m_Applied, 10ms);
	m_Margin.Observe(++m_Tick, 16, 16, m_Now += 40ms);
	EXPECT_EQ(m_Margin.Apply(10, 22, m_Now, false), 10ms);
	m_Margin.Observe(++m_Tick, 16, 10, m_Now += 40ms);
	EXPECT_EQ(m_Margin.Apply(10, 22, m_Now, false), 22ms);
}

TEST_F(QmInputMargin, TightOrIrregularTimingRestoresProtectionAndRequiresNewEvidence)
{
	for(const int Remaining : {0, 4, 21, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()})
	{
		// 每种反馈单独从稳定状态开始，避免上一种异常的保护期影响下一种。
		m_Margin.Reset();
		m_Applied = m_Margin.Apply(10, 22, m_Now, false);
		Stable();
		ASSERT_EQ(m_Applied, 10ms);
		EXPECT_EQ(Reply(Remaining), 22ms);
		EXPECT_EQ(Reply(22), 22ms);
	}
}

TEST_F(QmInputMargin, RepeatedJitterWithinTheAvailableMarginDoesNotKeepMovingTheClock)
{
	Stable();
	EXPECT_EQ(Reply(5), 22ms);
	Stable();
	ASSERT_EQ(m_Applied, 10ms);
	for(int i = 0; i < 4; ++i)
	{
		EXPECT_EQ(Reply(3), 10ms);
		Stable();
	}
	EXPECT_EQ(Reply(0), 22ms);
}

TEST_F(QmInputMargin, SmallerVariationsCannotKeepAnOldPeakForever)
{
	Stable();
	ASSERT_EQ(Reply(-5), 22ms);
	for(int i = 0; i < 4; ++i)
	{
		Stable();
		if(i < 2)
			EXPECT_GE(m_Applied, 17ms);
		Reply(SentMs() - 5);
	}
	Stable();
	EXPECT_EQ(m_Applied, 10ms);
}

TEST_F(QmInputMargin, ExpiringTheLargestPeakPreservesMoreRecentSmallerDelays)
{
	Stable();
	// 间隔十秒的两次突发分别消耗 18 和 14 毫秒。第三次突发之前，
	// 第一次已过期，第二次仍应保留，不能一起掉回基础余量。
	ASSERT_EQ(Reply(-8), 22ms);
	for(int i = 0; i < 249; ++i)
		Reply(SentMs());
	const auto Largest = m_Applied;
	ASSERT_GE(Largest, 20ms);
	Reply(SentMs() - 14);
	for(int i = 0; i < 249; ++i)
		Reply(SentMs());
	EXPECT_LT(m_Applied, Largest);
	EXPECT_GE(m_Applied, 16ms);
	Stable();
	Stable();
	EXPECT_EQ(m_Applied, 10ms);
}

TEST_F(QmInputMargin, RecentDelayKeepsEnoughRoomForAnotherIsolatedBurst)
{
	Stable();
	ASSERT_EQ(m_Applied, 10ms);
	EXPECT_EQ(Reply(-3), 22ms);
	Stable();
	EXPECT_GE(m_Applied, 15ms);
	EXPECT_LT(m_Applied, 22ms);

	// 第二次抖动已经准时，但只靠基础余量仍会迟到。
	for(int i = 0; i < 100; ++i)
		Reply(SentMs());
	ASSERT_GE(m_Applied, 15ms);
	EXPECT_EQ(Reply(SentMs() - 13), 22ms);
	Stable();
	Stable();
	EXPECT_GE(m_Applied, 15ms);
	Stable();
	EXPECT_EQ(m_Applied, 10ms);
}

TEST_F(QmInputMargin, ARecentBurstCannotRaiseTheEstimateOrLeakIntoAnotherSession)
{
	Stable();
	EXPECT_EQ(Reply(std::numeric_limits<int>::min()), 22ms);
	Stable();
	EXPECT_EQ(m_Applied, 22ms);
	m_Margin.Reset();
	m_Applied = m_Margin.Apply(10, 22, m_Now, false);
	Stable();
	EXPECT_EQ(m_Applied, 10ms);
	EXPECT_EQ(Reply(-3), 22ms);
	EXPECT_EQ(m_Margin.Apply(10, 22, m_Now += 1s, false), 22ms);
	Stable();
	EXPECT_EQ(m_Applied, 10ms);
}

TEST_F(QmInputMargin, ExpiringDelayProtectionCannotDropAFastFrameByOneMillisecond)
{
	Stable();
	ASSERT_EQ(Reply(-3), 22ms);
	Stable();
	ASSERT_GT(m_Applied, 10ms);
	for(int i = 0; i < 225; ++i)
		Reply(SentMs());
	ASSERT_GT(m_Applied, 10ms);
	for(int i = 0; i < 8000; ++i)
	{
		const auto Before = m_Applied;
		m_Now += 250us;
		if(i % 160 == 0)
			m_Margin.Observe(++m_Tick, SentMs(), SentMs(), m_Now);
		m_Applied = m_Margin.Apply(10, 22, m_Now, false);
		ASSERT_GT(m_Applied, Before - 250us);
		ASSERT_LE(m_Applied, Before);
	}
	EXPECT_EQ(m_Applied, 10ms);
}

TEST_F(QmInputMargin, MissingFeedbackOrAConnectionProblemRestoresProtection)
{
	Stable();
	ASSERT_EQ(m_Applied, 10ms);
	EXPECT_EQ(m_Margin.Apply(10, 22, m_Now += 1s, false), 22ms);
	Stable();
	ASSERT_EQ(m_Applied, 10ms);
	EXPECT_EQ(m_Margin.Apply(10, 32, m_Now, true), 32ms);
	EXPECT_EQ(m_Margin.Apply(10, 22, m_Now, false), 22ms);
}

TEST_F(QmInputMargin, BaseChangeOrResetDropsEvidenceFromThePreviousSession)
{
	Stable();
	ASSERT_EQ(m_Applied, 10ms);
	EXPECT_EQ(m_Margin.Apply(20, 30, m_Now, false), 30ms);
	EXPECT_EQ(m_Margin.Apply(10, 22, m_Now, false), 22ms);
	Stable();
	ASSERT_EQ(m_Applied, 10ms);
	m_Margin.Reset();
	EXPECT_EQ(m_Margin.Apply(10, 22, m_Now, false), 22ms);
	m_Tick = 1;
	Stable();
	EXPECT_EQ(m_Applied, 10ms);
}

TEST_F(QmInputMargin, CannotBankUnusedReductionWhileTheEstimateIsAtTheBase)
{
	for(int i = 0; i < 200; ++i)
	{
		m_Now += 40ms;
		m_Margin.Observe(++m_Tick, 10, 11, m_Now);
		EXPECT_EQ(m_Margin.Apply(10, 10, m_Now, false), 10ms);
	}
	EXPECT_EQ(m_Margin.Apply(10, 22, m_Now, false), 22ms);
}

TEST_F(QmInputMargin, AHighLatencyLinkCannotAccumulateAFullTickOfReduction)
{
	for(int i = 0; i < 250; ++i)
	{
		m_Now += 40ms;
		m_Margin.Observe(++m_Tick, SentMs(), SentMs(), m_Now);
		m_Applied = m_Margin.Apply(10, 48, m_Now, false);
	}
	EXPECT_LT(m_Applied, 48ms);
	EXPECT_LT(48ms - m_Applied, 1000ms / SERVER_TICK_SPEED);
}

TEST_F(QmInputMargin, SmallConfiguredMarginNeedsTighterTiming)
{
	m_Margin.Apply(2, 15, m_Now, false);
	for(int i = 0; i < 150; ++i)
	{
		m_Now += 40ms;
		m_Margin.Observe(++m_Tick, 15, 13, m_Now);
		EXPECT_EQ(m_Margin.Apply(2, 15, m_Now, false), 15ms);
	}
}

TEST_F(QmInputMargin, RecoveryNeverRewindsThePredictionClockBetweenFastFrames)
{
	constexpr auto Interval = 250us;
	auto Previous = m_Now + m_Applied;
	for(int Frame = 0; Frame < 16000; ++Frame)
	{
		m_Now += Interval;
		if(Frame % 160 == 0)
			m_Margin.Observe(++m_Tick, SentMs(), SentMs(), m_Now);
		m_Applied = m_Margin.Apply(10, 22, m_Now, false);
		const auto Current = m_Now + m_Applied;
		ASSERT_GT(Current, Previous);
		ASSERT_LE(Current - Previous, Interval);
		Previous = Current;
	}
	EXPECT_EQ(m_Applied, 10ms);
}

TEST_F(QmInputMargin, RepliesDeliveredInABatchDoNotAccelerateRecovery)
{
	for(int i = 0; i < 60; ++i)
		Reply(SentMs());
	const auto Before = m_Applied;
	ASSERT_LT(Before, 22ms);
	ASSERT_GT(Before, 10ms);
	for(int i = 0; i < 10; ++i)
		EXPECT_EQ(Reply(SentMs(), 0ns), Before);
	EXPECT_EQ(Reply(0, 0ns), 22ms);
}

TEST_F(QmInputMargin, AnIntegerEstimateDropCannotRewindFastFramesDuringJitter)
{
	m_Margin.Observe(m_Tick, 25, 25, m_Now);
	auto Applied = m_Margin.Apply(10, 25, m_Now, false);
	ASSERT_EQ(Applied, 25ms);
	auto Previous = m_Now + Applied;
	for(int Frame = 0; Frame < 80; ++Frame)
	{
		m_Now += 250us;
		m_Margin.RestartWarmup(m_Now);
		Applied = m_Margin.Apply(10, 24, m_Now, false);
		EXPECT_GT(m_Now + Applied, Previous);
		EXPECT_GE(Applied, 24ms);
		EXPECT_LE(Applied, 25ms);
		Previous = m_Now + Applied;
	}
	EXPECT_EQ(Applied, 24ms);
	EXPECT_EQ(m_Margin.Apply(10, 31, m_Now, false), 31ms);
}

TEST_F(QmInputMargin, JitterRestartsWarmupAndDoesNotDelayAnIncrease)
{
	Stable();
	ASSERT_EQ(m_Applied, 10ms);
	m_Margin.RestartWarmup(m_Now);
	m_Applied = m_Margin.Apply(10, 22, m_Now, false);
	EXPECT_EQ(m_Applied, 22ms);
	for(int i = 0; i < 40; ++i)
		EXPECT_EQ(Reply(22), 22ms);
	Stable();
	EXPECT_EQ(m_Applied, 10ms);
}

TEST_F(QmInputMargin, ASharpEstimateDropCannotHoldExcessMarginAcrossModes)
{
	m_Margin.Observe(m_Tick, 10, 10, m_Now);
	ASSERT_EQ(m_Margin.Apply(10, 180, m_Now, false), 180ms);
	const auto Applied = m_Margin.Apply(10, 22, m_Now += 250us, false);
	EXPECT_LE(Applied, 26ms);
	EXPECT_GE(Applied, 22ms);
	EXPECT_EQ(m_Margin.Apply(10, 22, m_Now += 40ms, false), 22ms);
	ASSERT_EQ(m_Margin.Apply(10, 48, m_Now, false), 48ms);
	EXPECT_EQ(m_Margin.Apply(10, 22, m_Now, true), 22ms);
	EXPECT_EQ(m_Margin.Apply(10, 20, m_Now, false), 20ms);
}
