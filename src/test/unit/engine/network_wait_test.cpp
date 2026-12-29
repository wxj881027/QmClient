#include <engine/client/network_wait.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>

namespace
{
	using namespace std::chrono_literals;
	using TTime = std::chrono::nanoseconds;

	class CWaitDriver
	{
	public:
		CNetworkWait m_Wait;
		CNetworkWait::SState m_State{{true, false}, {true, false}, false, false, false, false};
		TTime m_Now = 10ms;
		TTime m_InputAt = TTime::max();
		TTime m_Slept{};
		TTime m_LongestRead{};
		int m_Reads = 0;
		bool m_MainPolled = false;
		bool m_DummyPolled = false;
		bool m_Ready = false;

		void Run(TTime Duration)
		{
			const auto Clock = [&] { return m_Now; };
			const auto Input = [&] { return m_Now >= m_InputAt; };
			const auto Read = [&](bool Main, bool Dummy, TTime Timeout) {
				++m_Reads;
				m_MainPolled |= Main;
				m_DummyPolled |= Dummy;
				m_LongestRead = std::max(m_LongestRead, Timeout);
				m_Now += std::max(TTime(100us), Timeout);
				return m_Ready;
			};
			const auto Sleep = [&](TTime Delay) {
				m_Slept += Delay;
				m_Now += Delay;
			};
			m_Wait.Wait(m_Now, m_Now + Duration, m_State, Clock, Input, Read, Sleep);
		}
	};
}

TEST(NetworkWait, BufferedChunksWakeWithoutReadingAndHintIsConsumedOnce)
{
	CWaitDriver Driver;
	Driver.m_State.m_Main.m_Buffered = true;
	Driver.Run(4ms);
	EXPECT_EQ(Driver.m_Reads, 0);
	EXPECT_EQ(Driver.m_Slept, 0ns);
	EXPECT_TRUE(Driver.m_Wait.ConsumeReadWake());
	EXPECT_FALSE(Driver.m_Wait.ConsumeReadWake());
}

TEST(NetworkWait, DummyHandshakeWakesBeforeTheConnectionIsOnline)
{
	CWaitDriver Driver;
	Driver.m_State.m_DummyConnecting = true;
	Driver.m_Ready = true;
	Driver.Run(20ms);
	EXPECT_EQ(Driver.m_Reads, 1);
	EXPECT_TRUE(Driver.m_MainPolled);
	EXPECT_TRUE(Driver.m_DummyPolled);
	EXPECT_TRUE(Driver.m_Wait.ConsumeReadWake());
}

TEST(NetworkWait, InactiveOrClosedDummyCannotWakeFromStaleData)
{
	for(const bool Open : {false, true})
	{
		CWaitDriver Driver;
		Driver.m_State.m_Dummy.m_Open = Open;
		Driver.m_State.m_Dummy.m_Buffered = true;
		Driver.m_State.m_DummyConnected = !Open;
		Driver.Run(1ms);
		EXPECT_TRUE(Driver.m_MainPolled);
		EXPECT_FALSE(Driver.m_DummyPolled);
		EXPECT_FALSE(Driver.m_Wait.ConsumeReadWake());
	}
}

TEST(NetworkWait, WriterBackpressureSuspendsOnlyMain)
{
	CWaitDriver Driver;
	Driver.m_State.m_WriterPaused = true;
	Driver.m_State.m_Main.m_Buffered = true;
	Driver.Run(20ms);
	EXPECT_EQ(Driver.m_Reads, 0);
	EXPECT_GT(Driver.m_Slept, 0ns);
	EXPECT_LE(Driver.m_Slept, 1ms);
	EXPECT_FALSE(Driver.m_Wait.ConsumeReadWake());

	Driver.m_State.m_DummyConnected = true;
	Driver.m_Ready = true;
	Driver.Run(20ms);
	EXPECT_FALSE(Driver.m_MainPolled);
	EXPECT_TRUE(Driver.m_DummyPolled);
	EXPECT_TRUE(Driver.m_Wait.ConsumeReadWake());
}

TEST(NetworkWait, LoadingBudgetReopensOnTheExistingFrameBoundary)
{
	CWaitDriver Driver;
	Driver.m_State.m_Loading = true;
	Driver.m_State.m_Main.m_Buffered = true;
	Driver.m_State.m_DummyConnecting = true;
	auto &Wait = Driver.m_Wait;
	ASSERT_EQ(Wait.BeginPump(10ms, true, 100, 2ms), 3ms);
	Wait.AccountLoading(2ms);
	ASSERT_EQ(Wait.BeginPump(12ms, true, 100, 2ms), 1ms);
	Wait.AccountLoading(1ms);
	ASSERT_EQ(Wait.BeginPump(13ms, true, 100, 2ms), 0ns);
	Driver.m_Now = 19500us;
	Driver.Run(40ms);
	EXPECT_EQ(Driver.m_Now, 20ms);
	EXPECT_EQ(Driver.m_Reads, 0);
	EXPECT_FALSE(Wait.ConsumeReadWake());

	ASSERT_EQ(Wait.BeginPump(20ms, true, 100, 2ms), 3ms);
	Driver.Run(10ms);
	EXPECT_EQ(Driver.m_Reads, 0);
	EXPECT_TRUE(Wait.ConsumeReadWake());
}

TEST(NetworkWait, LeavingLoadingDoesNotCarrySpentTimeIntoTheNextMap)
{
	CNetworkWait Wait;
	const auto Full = Wait.BeginPump(10ms, true, 120, 2ms);
	Wait.AccountLoading(Full + 1us);
	EXPECT_EQ(Wait.BeginPump(14ms, true, 120, 2ms), 0ns);
	EXPECT_EQ(Wait.BeginPump(14ms, false, 0, 2ms), 2ms);
	EXPECT_EQ(Wait.BeginPump(15ms, true, 120, 2ms), Full);
}

TEST(NetworkWait, PendingLocalInputIsNeverDelayedByAReadOrWriter)
{
	for(const bool Paused : {false, true})
	{
		CWaitDriver Driver;
		Driver.m_State.m_WriterPaused = Paused;
		Driver.m_InputAt = Driver.m_Now;
		Driver.Run(20ms);
		EXPECT_EQ(Driver.m_Reads, 0);
		EXPECT_EQ(Driver.m_Slept, 0ns);
		EXPECT_FALSE(Driver.m_Wait.ConsumeReadWake());
	}
}

TEST(NetworkWait, InputArrivingDuringALongWaitInterruptsFurtherBlocking)
{
	CWaitDriver Driver;
	Driver.m_InputAt = Driver.m_Now + 100us;
	Driver.Run(50ms);
	EXPECT_GE(Driver.m_Now, Driver.m_InputAt);
	EXPECT_LT(Driver.m_Now, Driver.m_InputAt + 1ms);
	EXPECT_LE(Driver.m_LongestRead, 1ms);
	EXPECT_FALSE(Driver.m_Wait.ConsumeReadWake());
}

TEST(NetworkWait, PastDeadlineDoesNotPollAndFinalSliceDoesNotBlock)
{
	CWaitDriver Driver;
	Driver.Run(-1ns);
	EXPECT_EQ(Driver.m_Reads, 0);
	Driver.Run(500us);
	EXPECT_GT(Driver.m_Reads, 0);
	EXPECT_EQ(Driver.m_LongestRead, 0ns);
	EXPECT_FALSE(Driver.m_Wait.ConsumeReadWake());
}
