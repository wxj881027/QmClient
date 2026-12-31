#include <engine/client/network_wait.h>

#if defined(CONF_FAMILY_WINDOWS)
#include <base/windows_udp_receive.h>
#endif

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <vector>

namespace
{
	using namespace std::chrono_literals;
	using TTime = std::chrono::nanoseconds;

	class CPumpDriver
	{
	public:
		TTime m_Now = 10ms;
		std::array<TTime, 3> m_aCost{};
		std::array<int, 3> m_aAvailable{};
		std::array<int, 3> m_aAttempts{};
		std::array<int, 3> m_aDelivered{};
		std::array<int, 3> m_aYields{};
		std::array<TTime, 3> m_aFirstDeadline{};
		std::vector<int> m_vOrder;

		CNetworkWait::SPumpResult Run(int First, TTime Budget, int MaxChunks = 256)
		{
			const auto End = m_Now + Budget;
			const auto Receive = [&](int Conn, TTime Deadline, CNetClient::CReceiveTurn &) {
				EXPECT_LE(m_Now, Deadline);
				EXPECT_LE(Deadline, End);
				EXPECT_LT(m_Now, End);
				if(!m_aAttempts[Conn])
					m_aFirstDeadline[Conn] = Deadline;
				++m_aAttempts[Conn];
				if(m_aYields[Conn])
				{
					--m_aYields[Conn];
					m_Now = Deadline;
					return CNetClient::EReceive::YIELDED;
				}
				m_Now += m_aCost[Conn];
				if(!m_aAvailable[Conn])
					return CNetClient::EReceive::DRAINED;
				--m_aAvailable[Conn];
				++m_aDelivered[Conn];
				m_vOrder.push_back(Conn);
				return CNetClient::EReceive::CHUNK;
			};
			return CNetworkWait::PumpConnections<3>(First, m_Now, Budget, MaxChunks, [&] { return m_Now; }, Receive);
		}
	};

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
		bool m_ContactPolled = false;
		bool m_ContactReady = false;
		bool m_Ready = false;
		ENetUdpWake m_WindowWake = ENetUdpWake::QUIET;
		int m_WindowWaits = 0;

		void Run(TTime Duration)
		{
			const auto Clock = [&] { return m_Now; };
			const auto Input = [&] { return m_Now >= m_InputAt; };
			const auto Read = [&](CNetworkWait::SReaders Readers, TTime Timeout, bool WatchInput) {
				++m_Reads;
				m_MainPolled |= Readers.m_Main;
				m_DummyPolled |= Readers.m_Dummy;
				m_ContactPolled |= Readers.m_Contact;
				m_LongestRead = std::max(m_LongestRead, Timeout);
				if(WatchInput && m_WindowWake != ENetUdpWake::QUIET)
				{
					++m_WindowWaits;
					m_Now += 80us;
					return m_WindowWake;
				}
				m_Now += std::max(TTime(100us), Timeout);
				return m_Ready || (Readers.m_Contact && m_ContactReady) ? ENetUdpWake::READABLE : ENetUdpWake::QUIET;
			};
			const auto Sleep = [&](TTime Delay) {
				m_Slept += Delay;
				m_Now += Delay;
			};
			m_Wait.Wait(m_Now, m_Now + Duration, m_State, Clock, Input, Read, Sleep);
		}
	};
}

TEST(NetworkPump, OrdinaryTrafficDrainsEachConnectionInItsScheduledOrder)
{
	CPumpDriver Driver;
	Driver.m_aAvailable = {2, 1, 2};
	const auto Result = Driver.Run(2, 2ms);
	EXPECT_EQ(Result.m_Chunks, 5);
	EXPECT_EQ(Result.m_NextFirst, 0);
	EXPECT_EQ(Driver.m_vOrder, (std::vector<int>{2, 2, 0, 0, 1}));
	EXPECT_EQ(Driver.m_aAttempts, (std::array<int, 3>{3, 2, 3}));
}

TEST(NetworkPump, FullMainDummyAndBrowserQueuesShareTheChunkLimitAcrossRotations)
{
	CPumpDriver Driver;
	Driver.m_aAvailable = {300, 300, 300};
	int First = 0;
	for(int Frame = 0; Frame < 3; ++Frame)
	{
		const auto Before = Driver.m_aDelivered;
		const auto Result = Driver.Run(First, 2ms);
		EXPECT_EQ(Result.m_Chunks, 256);
		for(int Conn = 0; Conn < 3; ++Conn)
			EXPECT_GT(Driver.m_aDelivered[Conn], Before[Conn]);
		First = Result.m_NextFirst;
	}
	EXPECT_EQ(Driver.m_aDelivered, (std::array<int, 3>{256, 256, 256}));
}

TEST(NetworkPump, BusyConnectionReusesIdleSharesWithoutRepollingEmptyPeers)
{
	CPumpDriver Driver;
	Driver.m_aAvailable = {500, 0, 0};
	const auto Result = Driver.Run(0, 2ms);
	EXPECT_EQ(Result.m_Chunks, 256);
	EXPECT_EQ(Driver.m_aDelivered, (std::array<int, 3>{256, 0, 0}));
	EXPECT_EQ(Driver.m_aAttempts, (std::array<int, 3>{256, 1, 1}));
}

TEST(NetworkPump, SharedTimeLimitProtectsBothPlayersWhenBrowserGoesFirst)
{
	CPumpDriver Driver;
	Driver.m_aAvailable = {100, 100, 100};
	Driver.m_aCost = {100us, 100us, 100us};
	const auto Start = Driver.m_Now;
	const auto Result = Driver.Run(2, 900us);
	EXPECT_EQ(Result.m_Chunks, 9);
	EXPECT_EQ(Driver.m_Now - Start, 900us);
	EXPECT_EQ(Driver.m_aDelivered, (std::array<int, 3>{3, 3, 3}));
}

TEST(NetworkPump, ControlOnlyTrafficYieldsToBothPlayersAndCanResumeInTheSameFrame)
{
	CPumpDriver Driver;
	Driver.m_aAvailable = {1, 1, 1};
	Driver.m_aCost = {100us, 100us, 0ns};
	Driver.m_aYields[2] = 1;
	const auto Start = Driver.m_Now;
	const auto Result = Driver.Run(2, 900us);
	EXPECT_EQ(Driver.m_aFirstDeadline[2], Start + 300us);
	EXPECT_EQ(Driver.m_aFirstDeadline[0], Start + 600us);
	EXPECT_EQ(Driver.m_aFirstDeadline[1], Start + 900us);
	EXPECT_EQ(Driver.m_vOrder, (std::vector<int>{0, 1, 2}));
	EXPECT_EQ(Driver.m_aAttempts, (std::array<int, 3>{2, 2, 3}));
	EXPECT_EQ(Result.m_Chunks, 3);
	EXPECT_EQ(Driver.m_Now, Start + 700us);
}

TEST(NetworkPump, YieldDoesNotUseTheOnlyChunkSlotOrPretendTheQueueIsEmpty)
{
	CPumpDriver Driver;
	Driver.m_aYields[0] = 1;
	Driver.m_aAvailable = {1, 1, 0};
	const auto Result = Driver.Run(0, 3ms, 1);
	EXPECT_EQ(Result.m_Chunks, 1);
	EXPECT_EQ(Driver.m_vOrder, (std::vector<int>{1}));
	EXPECT_EQ(Result.m_NextFirst, 2);
	EXPECT_EQ(Driver.m_aAvailable[0], 1);
}

TEST(NetworkPump, OverrunFromControlOnlyOrSlowChunkResumesAtTheUnvisitedPeer)
{
	for(int Delivered : {0, 1})
	{
		CPumpDriver Driver;
		Driver.m_aAvailable = {0, Delivered, 1};
		Driver.m_aCost = {0ns, 3ms, 0ns};
		const auto Result = Driver.Run(0, 2ms);
		EXPECT_EQ(Result.m_Chunks, Delivered);
		EXPECT_EQ(Result.m_NextFirst, 2);
		EXPECT_EQ(Driver.m_aAttempts[2], 0);
		Driver.m_vOrder.clear();
		Driver.Run(Result.m_NextFirst, 2ms);
		ASSERT_FALSE(Driver.m_vOrder.empty());
		EXPECT_EQ(Driver.m_vOrder.front(), 2);
	}
}

TEST(NetworkPump, EmptyLoadingAllowanceCannotReadAndSmallFinalBudgetStillMakesProgress)
{
	CPumpDriver Driver;
	Driver.m_aAvailable = {2, 2, 2};
	EXPECT_EQ(Driver.Run(0, 0ns).m_Chunks, 0);
	EXPECT_EQ(Driver.Run(0, 2ms, 0).m_Chunks, 0);
	EXPECT_EQ(Driver.m_aAttempts, (std::array<int, 3>{}));
	const auto Result = Driver.Run(1, 1ns, 1);
	EXPECT_EQ(Result.m_Chunks, 1);
	EXPECT_EQ(Result.m_NextFirst, 2);
	EXPECT_EQ(Driver.m_vOrder, (std::vector<int>{1}));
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

TEST(NetworkWait, OnlyPendingBrowserQueriesCanInterruptTheGameWait)
{
	CWaitDriver Idle;
	Idle.m_ContactReady = true;
	Idle.Run(10ms);
	EXPECT_FALSE(Idle.m_ContactPolled);
	EXPECT_FALSE(Idle.m_Wait.ConsumeReadWake());

	CWaitDriver Active;
	Active.m_State.m_ContactPending = true;
	Active.m_State.m_DummyConnected = true;
	Active.m_ContactReady = true;
	Active.Run(20ms);
	EXPECT_TRUE(Active.m_MainPolled);
	EXPECT_TRUE(Active.m_DummyPolled);
	EXPECT_TRUE(Active.m_ContactPolled);
	EXPECT_EQ(Active.m_Reads, 1);
	EXPECT_TRUE(Active.m_Wait.ConsumeReadWake());
	EXPECT_FALSE(Active.m_Wait.ConsumeReadWake());
}

TEST(NetworkWait, BrowserCanWakeDuringWriterBackpressureButNeverBeforePendingInput)
{
	for(const bool Input : {false, true})
	{
		CWaitDriver Driver;
		Driver.m_State.m_ContactPending = true;
		Driver.m_State.m_WriterPaused = true;
		Driver.m_ContactReady = true;
		if(Input)
			Driver.m_InputAt = Driver.m_Now;
		Driver.Run(10ms);
		EXPECT_FALSE(Driver.m_MainPolled);
		EXPECT_EQ(Driver.m_ContactPolled, !Input);
		EXPECT_EQ(Driver.m_Wait.ConsumeReadWake(), !Input);
		EXPECT_EQ(Driver.m_Slept, 0ns);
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
	Driver.m_State.m_ContactPending = true;
	Driver.m_ContactReady = true;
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

TEST(NetworkWait, WindowInputInterruptsBeforePeriodicCheckWithoutInventingNetworkTraffic)
{
	CWaitDriver Driver;
	Driver.m_WindowWake = ENetUdpWake::LOCAL_INPUT;
	Driver.m_InputAt = Driver.m_Now + 80us;
	Driver.Run(50ms);
	EXPECT_EQ(Driver.m_Now, Driver.m_InputAt);
	EXPECT_EQ(Driver.m_Reads, 1);
	EXPECT_FALSE(Driver.m_Wait.ConsumeReadWake());
}

TEST(NetworkWait, EmptyWindowWakeOrFailureFallsBackOnceAndRearmsNextWait)
{
	for(const auto Wake : {ENetUdpWake::LOCAL_INPUT, ENetUdpWake::FALLBACK})
	{
		CWaitDriver Driver;
		Driver.m_WindowWake = Wake;
		Driver.m_Ready = true;
		for(int Call = 1; Call <= 2; ++Call)
		{
			Driver.Run(20ms);
			EXPECT_EQ(Driver.m_WindowWaits, Call);
			EXPECT_EQ(Driver.m_Reads, 2 * Call);
			EXPECT_TRUE(Driver.m_Wait.ConsumeReadWake());
		}
	}
}

TEST(NetworkWait, PendingMessageDoesNotSpinAndNewInputOfTheSameTypeCanInterruptAgain)
{
	CNetworkWait::CInputHint Input;
	EXPECT_FALSE(Input.NewInputOnly());
	EXPECT_TRUE(Input.Observe(1, 0));
	EXPECT_TRUE(Input.NewInputOnly());
	EXPECT_FALSE(Input.Observe(1, 0));
	EXPECT_TRUE(Input.Observe(1, 1));
	EXPECT_TRUE(Input.Observe(3, 0));
	EXPECT_FALSE(Input.Observe(2, 0));
	EXPECT_FALSE(Input.Observe(0, 2));
	EXPECT_FALSE(Input.NewInputOnly());
	EXPECT_TRUE(Input.Observe(2, 0));
}

#if defined(CONF_FAMILY_WINDOWS)
TEST(NetworkWait, SubMillisecondTimerDoesNotSkipAnSdlOnlyInputCheck)
{
	CWaitDriver Driver;
	Driver.m_InputAt = Driver.m_Now + 200us;
	Driver.Run(1400us);
	EXPECT_EQ(Driver.m_LongestRead, 250us);
	EXPECT_EQ(Driver.m_Now, Driver.m_InputAt + 50us);
	EXPECT_FALSE(Driver.m_Wait.ConsumeReadWake());
}

TEST(NetworkWait, WindowTimerAndBothConnectionEventsAreDistinct)
{
	int aIds[3]{};
	WSAEVENT aHandles[3]{&aIds[0], &aIds[1]};
	const auto Arm = [&](HANDLE pTimer, const LARGE_INTEGER *pDue, LONG Period, auto, auto, BOOL Resume) {
		EXPECT_EQ(pTimer, &aIds[2]);
		EXPECT_EQ(pDue->QuadPart, -3547);
		EXPECT_EQ(Period, 0);
		EXPECT_EQ(Resume, FALSE);
		return true;
	};
	const auto Run = [&](DWORD Result) {
		const auto Wait = [&](DWORD Count, const HANDLE *pHandles, DWORD TimeoutMs, DWORD Mask, DWORD Flags) {
			EXPECT_EQ(Count, 3u);
			EXPECT_EQ(pHandles[0], &aIds[0]);
			EXPECT_EQ(pHandles[1], &aIds[1]);
			EXPECT_EQ(pHandles[2], &aIds[2]);
			EXPECT_EQ(TimeoutMs, 1u);
			EXPECT_EQ(Mask, static_cast<DWORD>(QS_INPUT));
			EXPECT_EQ(Flags, static_cast<DWORD>(MWMO_INPUTAVAILABLE));
			return Result;
		};
		return WindowsWaitForUdpInput(aHandles, 2, 354799ns, &aIds[2], false, Arm, Wait);
	};
	EXPECT_EQ(Run(WAIT_OBJECT_0), ENetUdpWake::READABLE);
	EXPECT_EQ(Run(WAIT_OBJECT_0 + 1), ENetUdpWake::READABLE);
	EXPECT_EQ(Run(WAIT_OBJECT_0 + 2), ENetUdpWake::QUIET);
	EXPECT_EQ(Run(WAIT_OBJECT_0 + 3), ENetUdpWake::LOCAL_INPUT);
	EXPECT_EQ(Run(WAIT_TIMEOUT), ENetUdpWake::QUIET);
	EXPECT_EQ(Run(WAIT_FAILED), ENetUdpWake::FALLBACK);
}

TEST(NetworkWait, FailedTimerDoesNotRoundSubMillisecondDeadlineUp)
{
	int Source = 0;
	int Timer = 0;
	WSAEVENT aHandles[2]{&Source};
	int Arms = 0;
	int Waits = 0;
	const auto Arm = [&](auto...) {
		++Arms;
		return false;
	};
	const auto Wait = [&](DWORD Count, const HANDLE *pHandles, DWORD TimeoutMs, DWORD, DWORD Flags) {
		++Waits;
		EXPECT_EQ(Count, 1u);
		EXPECT_EQ(pHandles[0], &Source);
		EXPECT_EQ(TimeoutMs, 1u);
		EXPECT_EQ(Flags, 0u);
		return WAIT_TIMEOUT;
	};
	EXPECT_EQ(WindowsWaitForUdpInput(aHandles, 1, 500us, nullptr, true, Arm, Wait), ENetUdpWake::FALLBACK);
	EXPECT_EQ(WindowsWaitForUdpInput(aHandles, 1, 99ns, &Timer, true, Arm, Wait), ENetUdpWake::FALLBACK);
	EXPECT_EQ(WindowsWaitForUdpInput(aHandles, 1, 500us, &Timer, true, Arm, Wait), ENetUdpWake::FALLBACK);
	EXPECT_EQ(Arms, 1);
	EXPECT_EQ(Waits, 0);
	EXPECT_EQ(WindowsWaitForUdpInput(aHandles, 1, 1ms, &Timer, true, Arm, Wait), ENetUdpWake::QUIET);
	EXPECT_EQ(Waits, 1);
}

TEST(NetworkWait, LoadingPauseCanWaitForWindowInputWithNoSocket)
{
	int Timer = 0;
	WSAEVENT aHandles[1]{};
	const auto Arm = [](auto...) { return true; };
	const auto Wait = [&](DWORD Count, const HANDLE *pHandles, DWORD, DWORD, DWORD) {
		EXPECT_EQ(Count, 1u);
		EXPECT_EQ(pHandles[0], &Timer);
		return WAIT_OBJECT_0 + Count;
	};
	EXPECT_EQ(WindowsWaitForUdpInput(aHandles, 0, 500us, &Timer, false, Arm, Wait), ENetUdpWake::LOCAL_INPUT);
}
#endif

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

TEST(NetworkWait, AcceleratingPredictionWakesBeforeTheOriginalRenderDeadline)
{
	const auto Accelerating = [](int64_t Now) { return 1000 + 3 * (Now - 100); };
	EXPECT_EQ(CNetworkWait::PredictionDeadline(100, 200, 1060, Accelerating), 120);
	EXPECT_EQ(CNetworkWait::PredictionDeadline(100, 130, 1061, Accelerating), 121);
	EXPECT_EQ(CNetworkWait::PredictionDeadline(100, 115, 1060, Accelerating), 115);
	const auto CatchUp = [](int64_t Now) { return Now + std::min<int64_t>(4 * Now, 40); };
	EXPECT_EQ(CNetworkWait::PredictionDeadline(0, 200, 100, CatchUp), 60);
}

TEST(NetworkWait, SteadyAndSlowerPredictionsKeepTheOldUpperBound)
{
	int Samples = 0;
	const auto Steady = [&](int64_t Now) {
		++Samples;
		return Now + 500;
	};
	EXPECT_EQ(CNetworkWait::PredictionDeadline(100, 90, 650, Steady), 90);
	EXPECT_EQ(Samples, 0);
	EXPECT_EQ(CNetworkWait::PredictionDeadline(100, 200, 650, Steady), 150);
	EXPECT_EQ(Samples, 2);
	EXPECT_EQ(CNetworkWait::PredictionDeadline(160, 200, 650, Steady), 160);
	EXPECT_EQ(Samples, 3);
	const auto Slowing = [](int64_t Now) { return 500 + Now / 2; };
	EXPECT_EQ(CNetworkWait::PredictionDeadline(100, 200, 620, Slowing), 170);
}

TEST(NetworkPump, OnlyACompletedReadCanMarkAConnectionDrained)
{
	CPumpDriver Driver;
	Driver.m_aAvailable = {0, 2, 1};
	const auto Limited = Driver.Run(0, 3ms, 1);
	EXPECT_TRUE(Limited.Drained(0));
	EXPECT_FALSE(Limited.Drained(1));
	EXPECT_FALSE(Limited.Drained(2));
	const auto Next = Driver.Run(Limited.m_NextFirst, 3ms);
	for(int Conn = 0; Conn < 3; ++Conn)
		EXPECT_TRUE(Next.Drained(Conn));
}

TEST(NetworkPump, PausesAndReadErrorsDoNotReportAnEmptyQueue)
{
	auto Now = 1ms;
	const auto Result = CNetworkWait::PumpConnections<3>(0, Now, 2ms, 256, [&] { return Now; }, [](int Conn, TTime, CNetClient::CReceiveTurn &) { return Conn == 1 ? CNetClient::EReceive::DRAINED : CNetClient::EReceive::STOPPED; });
	EXPECT_FALSE(Result.Drained(0));
	EXPECT_TRUE(Result.Drained(1));
	EXPECT_FALSE(Result.Drained(2));
}
