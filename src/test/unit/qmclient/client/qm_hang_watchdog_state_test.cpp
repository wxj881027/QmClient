#include <base/str.h>

#include <engine/client/qm_hang_diagnostics.h>

#include <gtest/gtest.h>

#include <chrono>
#include <future>
#include <limits>

namespace
{
	void PublishHeartbeat(QmHangDiagnostics::CSnapshotStore &Store, int64_t Now, int State, const char *pCurrentMap, const char *pServerAddr)
	{
		QmHangDiagnostics::SSnapshot Snapshot;
		Snapshot.m_LastHeartbeat = Now;
		Snapshot.m_State = State;
		str_copy(Snapshot.m_aCurrentMap, pCurrentMap);
		str_copy(Snapshot.m_aServerAddr, pServerAddr);
		Store.Publish(Snapshot);
	}
}

TEST(QmHangWatchdogState, DoesNotReportBeforeFirstHeartbeat)
{
	QmHangDiagnostics::CSnapshotStore State;
	EXPECT_FALSE(State.TryClaimReport(100, 10).has_value());
	State.StartWatchdog();
	EXPECT_FALSE(State.TryClaimReport(100, 10).has_value());
}

TEST(QmHangWatchdogState, ReportsAtTimeoutBoundaryWithMatchingClientInfo)
{
	QmHangDiagnostics::CSnapshotStore State;
	State.StartWatchdog();
	PublishHeartbeat(State, 20, IClient::STATE_OFFLINE, "", "unknown");
	EXPECT_FALSE(State.TryClaimReport(29, 10).has_value());
	const auto Snapshot = State.TryClaimReport(30, 10);
	ASSERT_TRUE(Snapshot.has_value());
	EXPECT_EQ(Snapshot->m_LastHeartbeat, 20);
	EXPECT_EQ(Snapshot->m_State, IClient::STATE_OFFLINE);
	EXPECT_STREQ(Snapshot->m_aCurrentMap, "");
	EXPECT_STREQ(Snapshot->m_aServerAddr, "unknown");
}

TEST(QmHangWatchdogState, FreshHeartbeatPreventsClaimingPreviousTimeout)
{
	QmHangDiagnostics::CSnapshotStore State;
	State.StartWatchdog();
	PublishHeartbeat(State, 10, IClient::STATE_OFFLINE, "", "unknown");
	// 恢复先于报告领取：不能继续用旧心跳的期限报告新状态。
	PublishHeartbeat(State, 21, IClient::STATE_ONLINE, "race", "127.0.0.1:8303");
	EXPECT_FALSE(State.TryClaimReport(22, 10).has_value());
	const auto Snapshot = State.TryClaimReport(31, 10);
	ASSERT_TRUE(Snapshot.has_value());
	EXPECT_EQ(Snapshot->m_LastHeartbeat, 21);
	EXPECT_EQ(Snapshot->m_State, IClient::STATE_ONLINE);
	EXPECT_STREQ(Snapshot->m_aCurrentMap, "race");
	EXPECT_STREQ(Snapshot->m_aServerAddr, "127.0.0.1:8303");
}

TEST(QmHangWatchdogState, StageUpdatesDoNotExtendTheDeadlineOrChangeAClaimedReport)
{
	using namespace QmHangDiagnostics;
	CSnapshotStore Store;
	Store.StartWatchdog();
	PublishHeartbeat(Store, 10, IClient::STATE_ONLINE, "map", "server");
	Store.MarkStage(EMainStage::CLIENT_UPDATE);
	Store.MarkStage(EMainStage::GRAPHICS_SWAP);
	const auto Snapshot = Store.TryClaimReport(20, 10);
	ASSERT_TRUE(Snapshot.has_value());
	PublishHeartbeat(Store, 21, IClient::STATE_OFFLINE, "", "unknown");
	EXPECT_EQ(Snapshot->m_LastHeartbeat, 10);
	EXPECT_STREQ(MainStageName(Snapshot->m_Stage), "graphics_swap");
	EXPECT_EQ(Store.Read().m_Stage, EMainStage::HEARTBEAT);
}

TEST(QmHangWatchdogState, ClaimedSnapshotSurvivesTwoLaterHeartbeatUpdates)
{
	QmHangDiagnostics::CSnapshotStore State;
	State.StartWatchdog();
	PublishHeartbeat(State, 10, IClient::STATE_LOADING, "old-map", "old-server");
	const auto Snapshot = State.TryClaimReport(20, 10);
	ASSERT_TRUE(Snapshot.has_value());
	PublishHeartbeat(State, 21, IClient::STATE_ONLINE, "new-map", "new-server");
	PublishHeartbeat(State, 22, IClient::STATE_OFFLINE, "", "unknown");
	EXPECT_EQ(Snapshot->m_LastHeartbeat, 10);
	EXPECT_EQ(Snapshot->m_State, IClient::STATE_LOADING);
	EXPECT_STREQ(Snapshot->m_aCurrentMap, "old-map");
	EXPECT_STREQ(Snapshot->m_aServerAddr, "old-server");
}

TEST(QmHangWatchdogState, ReportsOnlyOnceUntilProgressAndRearmsWithoutRestart)
{
	QmHangDiagnostics::CSnapshotStore State;
	State.StartWatchdog();
	PublishHeartbeat(State, 10, IClient::STATE_OFFLINE, "", "unknown");
	ASSERT_TRUE(State.TryClaimReport(20, 10).has_value());
	EXPECT_FALSE(State.TryClaimReport(30, 10).has_value());
	PublishHeartbeat(State, 10, IClient::STATE_OFFLINE, "", "unknown");
	PublishHeartbeat(State, 9, IClient::STATE_OFFLINE, "", "unknown");
	EXPECT_TRUE(State.StillUnresponsive());
	EXPECT_FALSE(State.TryClaimReport(31, 10).has_value());
	PublishHeartbeat(State, 31, IClient::STATE_ONLINE, "race", "server");
	ASSERT_FALSE(State.StillUnresponsive());
	EXPECT_EQ(State.WaitForResolution(), 31);
	EXPECT_FALSE(State.TryClaimReport(40, 10).has_value());
	const auto Next = State.TryClaimReport(41, 10);
	ASSERT_TRUE(Next.has_value());
	EXPECT_STREQ(Next->m_aCurrentMap, "race");
	EXPECT_FALSE(State.TryClaimReport(51, 10).has_value());
	State.StopWatchdog();
	EXPECT_FALSE(State.WaitForResolution().has_value());
	State.StartWatchdog();
	EXPECT_FALSE(State.TryClaimReport(100, 10).has_value());
	PublishHeartbeat(State, 101, IClient::STATE_OFFLINE, "", "unknown");
	EXPECT_TRUE(State.TryClaimReport(111, 10).has_value());
}

TEST(QmHangWatchdogState, SlowStartupAdvancesAcrossStagesAndWithinGameAssets)
{
	using EStage = IClient::EStartupStage;
	using namespace QmHangDiagnostics;
	CSnapshotStore Store;
	Store.StartWatchdog();
	SSnapshot Progress;
	for(const auto Stage : {EStage::GRAPHICS, EStage::AUDIO, EStage::FONTS, EStage::COMPONENTS, EStage::GAME_ASSETS, EStage::GAME_ASSETS})
	{
		Progress.m_StartupStage = Stage;
		Store.Publish(Progress);
		EXPECT_FALSE(Store.TryClaimReport(Progress.m_LastHeartbeat + 10'800'000'000));
		EXPECT_FALSE(Store.TryClaimReport(Progress.m_LastHeartbeat + 29'999'999'999));
		Progress.m_LastHeartbeat += 29'999'999'999;
	}
}

TEST(QmHangWatchdogState, SingleStartupStageTimesOutAtThirtySecondsAndCapturesOnlyOnce)
{
	using namespace QmHangDiagnostics;
	CSnapshotStore Store;
	Store.StartWatchdog();
	SSnapshot Progress;
	Progress.m_StartupStage = IClient::EStartupStage::GRAPHICS;
	Store.Publish(Progress);
	EXPECT_FALSE(Store.TryClaimReport(29'999'999'999));
	const auto Capture = Store.TryClaimReport(30'000'000'000);
	ASSERT_TRUE(Capture);
	EXPECT_TRUE(Capture->Starting());
	EXPECT_STREQ(StartupStageName(Capture->m_StartupStage), "graphics");
	EXPECT_FALSE(Store.TryClaimReport(90'000'000'000));
	EXPECT_TRUE(Store.StillUnresponsive());
	Progress.m_StartupStage = IClient::EStartupStage::AUDIO;
	Progress.m_LastHeartbeat = 91'250'000'000;
	Store.Publish(Progress);
	Progress.m_LastHeartbeat += 100;
	Store.Publish(Progress);
	ASSERT_FALSE(Store.StillUnresponsive());
	EXPECT_EQ(Store.WaitForResolution(), 91'250'000'000);
	const auto Next = Store.TryClaimReport(Progress.m_LastHeartbeat + 30'000'000'000);
	ASSERT_TRUE(Next);
	EXPECT_STREQ(StartupStageName(Next->m_StartupStage), "audio");
}

TEST(QmHangWatchdogState, OfflineMainLoopStartsANewTenSecondDeadline)
{
	using namespace QmHangDiagnostics;
	CSnapshotStore Store;
	Store.StartWatchdog();
	SSnapshot Progress;
	Progress.m_StartupStage = IClient::EStartupStage::FINALIZE;
	Store.Publish(Progress);
	EXPECT_FALSE(Store.TryClaimReport(20'000'000'000));
	PublishHeartbeat(Store, 20'000'000'000, IClient::STATE_OFFLINE, "", "unknown");
	Store.MarkStage(EMainStage::IDLE_WAIT);
	EXPECT_FALSE(Store.TryClaimReport(29'999'999'999));
	const auto Capture = Store.TryClaimReport(30'000'000'000);
	ASSERT_TRUE(Capture);
	EXPECT_FALSE(Capture->Starting());
	EXPECT_EQ(Capture->m_Stage, EMainStage::IDLE_WAIT);
	EXPECT_EQ(Capture->m_State, IClient::STATE_OFFLINE);
}

TEST(QmHangWatchdogState, ShutdownRemainsMonitoredUntilStopWithoutInventingRecovery)
{
	using namespace QmHangDiagnostics;
	CSnapshotStore Store;
	Store.StartWatchdog();
	SSnapshot Progress;
	Progress.m_Stage = EMainStage::SHUTDOWN;
	Store.Publish(Progress);
	const auto Capture = Store.TryClaimReport(10'000'000'000);
	ASSERT_TRUE(Capture);
	EXPECT_EQ(Capture->m_Stage, EMainStage::SHUTDOWN);
	Store.StopWatchdog();
	PublishHeartbeat(Store, 11'000'000'000, IClient::STATE_OFFLINE, "", "unknown");
	EXPECT_FALSE(Store.StillUnresponsive());
	EXPECT_FALSE(Store.WaitForResolution());
	EXPECT_FALSE(Store.TryClaimReport(60'000'000'000));
}

TEST(QmHangWatchdogState, StopPreventsLateReportEvenAfterHeartbeatUpdate)
{
	QmHangDiagnostics::CSnapshotStore State;
	State.StartWatchdog();
	PublishHeartbeat(State, 10, IClient::STATE_OFFLINE, "", "unknown");
	State.StopWatchdog();
	PublishHeartbeat(State, 20, IClient::STATE_ONLINE, "race", "server");
	EXPECT_FALSE(State.TryClaimReport(100, 10).has_value());
	State.StopWatchdog();
	EXPECT_FALSE(State.TryClaimReport(200, 10).has_value());
}

TEST(QmHangWatchdogState, EarlierPollTimeDoesNotConsumeReport)
{
	QmHangDiagnostics::CSnapshotStore State;
	State.StartWatchdog();
	PublishHeartbeat(State, 20, IClient::STATE_OFFLINE, "", "unknown");
	EXPECT_FALSE(State.TryClaimReport(19, 10).has_value());
	EXPECT_TRUE(State.TryClaimReport(30, 10).has_value());
}

TEST(QmHangWatchdogState, ZeroTimestampIsAValidFirstHeartbeat)
{
	QmHangDiagnostics::CSnapshotStore State;
	State.StartWatchdog();
	PublishHeartbeat(State, 0, IClient::STATE_OFFLINE, "", "unknown");
	EXPECT_TRUE(State.TryClaimReport(10, 10).has_value());
}

TEST(QmHangWatchdogState, ElapsedBeyondSignedRangeStillClaimsReport)
{
	QmHangDiagnostics::CSnapshotStore State;
	State.StartWatchdog();
	constexpr int64_t LastHeartbeat = std::numeric_limits<int64_t>::min();
	constexpr int64_t Timeout = std::numeric_limits<int64_t>::max();
	PublishHeartbeat(State, LastHeartbeat, IClient::STATE_LOADING, "map", "unknown");
	EXPECT_FALSE(State.TryClaimReport(-2, Timeout).has_value());
	const auto Snapshot = State.TryClaimReport(0, Timeout);
	ASSERT_TRUE(Snapshot.has_value());
	EXPECT_EQ(Snapshot->m_LastHeartbeat, LastHeartbeat);
}

TEST(QmHangWatchdogState, ConcurrentHeartbeatAndClaimKeepSnapshotFieldsTogether)
{
	QmHangDiagnostics::CSnapshotStore State;
	State.StartWatchdog();
	PublishHeartbeat(State, 0, IClient::STATE_OFFLINE, "menu", "unknown");
	std::promise<void> Start;
	const auto Ready = Start.get_future().share();
	const auto Timeout = std::chrono::seconds(2);
	auto Writer = std::async(std::launch::async, [&] {
		if(Ready.wait_for(Timeout) != std::future_status::ready)
			return false;
		for(int i = 1; i <= 2000; ++i)
		{
			if(i % 2 == 0)
				PublishHeartbeat(State, i, IClient::STATE_OFFLINE, "menu", "unknown");
			else
				PublishHeartbeat(State, i, IClient::STATE_ONLINE, "race", "127.0.0.1:8303");
		}
		return true;
	});
	auto Reader = std::async(std::launch::async, [&]() -> std::optional<QmHangDiagnostics::SSnapshot> {
		if(Ready.wait_for(Timeout) != std::future_status::ready)
			return std::nullopt;
		return State.TryClaimReport(10000, 10);
	});
	Start.set_value();
	ASSERT_EQ(Writer.wait_for(Timeout), std::future_status::ready);
	ASSERT_EQ(Reader.wait_for(Timeout), std::future_status::ready);
	EXPECT_TRUE(Writer.get());
	const auto Snapshot = Reader.get();
	ASSERT_TRUE(Snapshot.has_value());
	if(Snapshot->m_LastHeartbeat % 2 == 0)
	{
		EXPECT_EQ(Snapshot->m_State, IClient::STATE_OFFLINE);
		EXPECT_STREQ(Snapshot->m_aCurrentMap, "menu");
		EXPECT_STREQ(Snapshot->m_aServerAddr, "unknown");
	}
	else
	{
		EXPECT_EQ(Snapshot->m_State, IClient::STATE_ONLINE);
		EXPECT_STREQ(Snapshot->m_aCurrentMap, "race");
		EXPECT_STREQ(Snapshot->m_aServerAddr, "127.0.0.1:8303");
	}
}

TEST(QmHangWatchdogState, ConcurrentReadersClaimOnlyOneReport)
{
	QmHangDiagnostics::CSnapshotStore State;
	State.StartWatchdog();
	PublishHeartbeat(State, 10, IClient::STATE_OFFLINE, "", "unknown");
	auto First = std::async(std::launch::async, [&] { return State.TryClaimReport(20, 10).has_value(); });
	auto Second = std::async(std::launch::async, [&] { return State.TryClaimReport(20, 10).has_value(); });
	const auto Timeout = std::chrono::seconds(2);
	ASSERT_EQ(First.wait_for(Timeout), std::future_status::ready);
	ASSERT_EQ(Second.wait_for(Timeout), std::future_status::ready);
	EXPECT_NE(First.get(), Second.get());
}
