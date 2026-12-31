#include <game/client/components/system_media_controls.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>

#include <chrono>
#include <cstdint>
#include <limits>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace
{
	using namespace std::chrono_literals;
	using SystemMediaControls::EMediaRequestStatus;

	class CHandleFactory : public CIconBenchmarkGraphics
	{
	public:
		using IGraphics::CreateTextureHandle;
	};

	struct SMediaPoll
	{
		std::chrono::steady_clock::time_point m_Time{};
		int m_Polls = 0;
		EMediaRequestStatus m_Status = EMediaRequestStatus::PENDING;
		bool m_Stop = false;

		bool Wait()
		{
			return SystemMediaControls::WaitForMediaRequest(
				[&] { return m_Status; },
				[&] { return m_Stop || m_Polls >= 250; },
				[&] { return m_Time; },
				[&](std::chrono::steady_clock::duration Slice) {
					++m_Polls;
					m_Time += Slice;
				});
		}
	};
}

TEST(QmMediaPublication, NewPlaybackSupersedesOldStateWhileArtCanWaitForGraphics)
{
	CSystemMediaControls::CPlaybackPublication Published;
	CHandleFactory Graphics;
	CSystemMediaControls::SPlayback Worker;
	CSystemMediaControls::SState Main;
	Main.m_AlbumArtGeneration = 17;
	Main.m_AlbumArt = Graphics.CreateTextureHandle(3, 1);
	EXPECT_FALSE(Published.Pending(true));
	Worker.m_CanSetVolume = true;
	Worker.m_VolumeGeneration = 21;
	Published.Publish(Worker);
	EXPECT_TRUE(Published.AcceptsVolume(21));
	Worker.m_VolumeGeneration = 22;
	Worker.m_PositionMs = 650;
	Published.Publish(Worker);
	EXPECT_FALSE(Published.AcceptsVolume(21));
	EXPECT_TRUE(Published.Pending(false));
	ASSERT_TRUE(Published.Read(Main, true));
	EXPECT_EQ(Main.m_PositionMs, 650);
	EXPECT_EQ(Main.m_VolumeGeneration, 22u);
	EXPECT_FALSE(Published.Pending(false));
	EXPECT_TRUE(Published.Pending(true));
	ASSERT_TRUE(Published.Read(Main, false));
	EXPECT_EQ(Main.m_AlbumArtGeneration, 17u);
	EXPECT_EQ(Main.m_AlbumArt.Id(), 3);
	EXPECT_EQ(Main.m_AlbumArt.Generation(), 1u);
	EXPECT_FALSE(Published.Pending(true));
}

TEST(QmMediaPublication, DisableCanClearLocalPlaybackAndAWorkerResetDiscardsStaleVolume)
{
	CSystemMediaControls::CPlaybackPublication Published;
	CSystemMediaControls::SPlayback Worker, Main;
	Worker.m_CanSetVolume = true;
	Worker.m_VolumeGeneration = 7;
	Published.Publish(Worker);
	ASSERT_TRUE(Published.Read(Main, false));
	EXPECT_FALSE(Published.Pending(false));
	Main = {};
	ASSERT_TRUE(Published.Read(Main, false));
	EXPECT_EQ(Main.m_VolumeGeneration, 7u);
	Published.Clear();
	EXPECT_TRUE(Published.Pending(false));
	EXPECT_FALSE(Published.AcceptsVolume(7));
	EXPECT_FALSE(Published.Read(Main, false));
	EXPECT_FALSE(Published.Pending(true));
}

TEST(QmMediaPublication, WorkerPublicationNotifiesTheReaderBeforeItAcquiresTheSharedLock)
{
	CSystemMediaControls::CPlaybackPublication Published;
	std::mutex Mutex;
	std::thread Worker([&] {
		CSystemMediaControls::SPlayback Playback;
		Playback.m_SessionGeneration = 6;
		Playback.m_PositionMs = 100;
		const std::scoped_lock Lock(Mutex);
		Published.Publish(Playback);
	});
	const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while(!Published.Pending(false) && std::chrono::steady_clock::now() < Deadline)
		std::this_thread::yield();
	const bool Notified = Published.Pending(false);
	CSystemMediaControls::SPlayback Main;
	bool HasMedia;
	{
		const std::scoped_lock Lock(Mutex);
		HasMedia = Published.Read(Main, false);
	}
	Worker.join();
	EXPECT_TRUE(Notified);
	ASSERT_TRUE(HasMedia);
	EXPECT_EQ(Main.m_SessionGeneration, 6u);
	EXPECT_EQ(Main.m_PositionMs, 100);
	EXPECT_FALSE(Published.Pending(false));
}

TEST(QmMediaPublication, ClearSupersedesUnreadPlaybackAndAllowsRecovery)
{
	CSystemMediaControls::CPlaybackPublication Published;
	CSystemMediaControls::SPlayback Main;
	Published.Publish({});
	Published.Clear();
	ASSERT_TRUE(Published.Pending(false));
	EXPECT_FALSE(Published.Read(Main, false));
	EXPECT_FALSE(Published.Pending(true));
	Published.Publish({});
	ASSERT_TRUE(Published.Pending(false));
	EXPECT_TRUE(Published.Read(Main, false));
}

TEST(QmMediaSmtcRecovery, PendingRequestReturnsWhenTheBudgetExpires)
{
	SMediaPoll Poll;
	const auto Start = Poll.m_Time;
	EXPECT_FALSE(Poll.Wait());
	EXPECT_EQ(std::chrono::duration_cast<std::chrono::milliseconds>(Poll.m_Time - Start).count(), 3000);
	EXPECT_LT(Poll.m_Polls, 250);
}

TEST(QmMediaSmtcRecovery, TerminalRequestsAndShutdownNeedNoSleep)
{
	SMediaPoll Poll;
	Poll.m_Status = EMediaRequestStatus::COMPLETE;
	EXPECT_TRUE(Poll.Wait());
	EXPECT_EQ(Poll.m_Polls, 0);

	Poll.m_Status = EMediaRequestStatus::FAILED;
	EXPECT_FALSE(Poll.Wait());
	EXPECT_EQ(Poll.m_Polls, 0);

	Poll.m_Status = EMediaRequestStatus::PENDING;
	Poll.m_Stop = true;
	EXPECT_FALSE(Poll.Wait());
	EXPECT_EQ(Poll.m_Polls, 0);
}

TEST(QmMediaSmtcRecovery, CompletionDuringPollingReturnsBeforeTheDeadline)
{
	std::chrono::steady_clock::time_point Time{};
	int Polls = 0;
	EXPECT_TRUE(SystemMediaControls::WaitForMediaRequest(
		[&] { return Polls >= 2 ? EMediaRequestStatus::COMPLETE : EMediaRequestStatus::PENDING; },
		[&] { return Polls >= 4; },
		[&] { return Time; },
		[&](std::chrono::steady_clock::duration Slice) {
			++Polls;
			Time += Slice;
		}));
	EXPECT_EQ(Polls, 2);
	EXPECT_LT(Time.time_since_epoch(), 1s);
}

TEST(QmMediaSmtcRecovery, ProjectsNearEndAcrossTheFullNativeTimelineRange)
{
	using namespace SystemMediaControls;
	constexpr int64_t Now = 100'000'000'000LL;
	STimelineProperties Timeline{
		std::numeric_limits<int64_t>::min(),
		std::numeric_limits<int64_t>::max(),
		0,
		Now - 6 * HUNDRED_NS_PER_SECOND,
	};
	EXPECT_FALSE(MediaTimelineLooksStale(Timeline, Now, 1.0));
	Timeline.m_Position100ns = Timeline.m_End100ns;
	EXPECT_TRUE(MediaTimelineLooksStale(Timeline, Now, 1.0));
	std::swap(Timeline.m_Start100ns, Timeline.m_End100ns);
	EXPECT_FALSE(MediaTimelineLooksStale(Timeline, Now, 1.0));
}

TEST(QmMediaSmtcRecovery, InvalidTimelineStampOrRateCannotDemotePlaying)
{
	using namespace SystemMediaControls;
	constexpr int64_t Now = 100'000'000'000LL;
	STimelineProperties Timeline{0, 10 * HUNDRED_NS_PER_SECOND, 10 * HUNDRED_NS_PER_SECOND, Now + 1};
	EXPECT_FALSE(MediaTimelineLooksStale(Timeline, Now, 1.0));
	Timeline.m_LastUpdatedUtc100ns = 0;
	EXPECT_FALSE(MediaTimelineLooksStale(Timeline, Now, 1.0));
	Timeline.m_LastUpdatedUtc100ns = Now - 6 * HUNDRED_NS_PER_SECOND;
	EXPECT_FALSE(MediaTimelineLooksStale(Timeline, Now, 0.0));
	EXPECT_FALSE(MediaTimelineLooksStale(Timeline, Now, std::numeric_limits<double>::infinity()));
}

TEST(QmMediaSmtcRecovery, TrimsUnicodeWhitespaceAndUsesAlbumArtistBeforeSubtitle)
{
	using namespace SystemMediaControls;
	EXPECT_EQ(TrimMediaText(" \t　A Theme　\n"), "A Theme");
	EXPECT_EQ(TrimMediaText("\r\n　"), "");
	EXPECT_EQ(SelectMediaArtist(" Artist ", "Album Artist", "Subtitle"), "Artist");
	EXPECT_EQ(SelectMediaArtist("　", " Album Artist ", "Subtitle"), "Album Artist");
	EXPECT_EQ(SelectMediaArtist("", "\t", " Subtitle "), "Subtitle");
}

TEST(QmMediaSmtcRecovery, TransientMetadataFailureKeepsLastGoodMetadata)
{
	SystemMediaControls::CSmtcMetadataRecovery Recovery;
	const std::chrono::steady_clock::time_point Now{};
	EXPECT_TRUE(Recovery.KeepCachedAfterFailure(Now));
	Recovery.Reset();
	EXPECT_TRUE(Recovery.KeepCachedAfterFailure(Now + 50ms));
	EXPECT_TRUE(Recovery.KeepCachedAfterFailure(Now + 200ms));
	EXPECT_FALSE(Recovery.KeepCachedAfterFailure(Now + 350ms));
}

TEST(QmMediaSmtcRecovery, MetadataGraceAlsoExpiresAfterAWait)
{
	SystemMediaControls::CSmtcMetadataRecovery Recovery;
	const std::chrono::steady_clock::time_point Now{};
	EXPECT_TRUE(Recovery.KeepCachedAfterFailure(Now));
	EXPECT_FALSE(Recovery.KeepCachedAfterFailure(Now + 2s));
}

TEST(QmMediaSmtcRecovery, PlaybackEventsCoalesceWithoutLosingAMetadataChangeOrPostponingIt)
{
	using namespace SystemMediaControls;
	CSmtcRefreshSchedule Schedule;
	const TSmtcTime Now{};
	EXPECT_FALSE(Schedule.BeginRefresh(Now));
	EXPECT_TRUE(Schedule.NotifyEvent(false));
	const auto Due = Schedule.NextRefresh(Now + 1s);
	EXPECT_GT(Due, Now);
	EXPECT_LT(Due, Now + 1s);
	for(int i = 0; i < 1000; ++i)
		EXPECT_FALSE(Schedule.NotifyEvent(i == 4));
	EXPECT_EQ(Schedule.NextRefresh(Now + 1s), Due);
	EXPECT_TRUE(Schedule.BeginRefresh(Due));
	EXPECT_FALSE(Schedule.HasMediaPropertiesChange());
	EXPECT_EQ(Schedule.NextRefresh(Now + 1s), Now + 1s);
}

TEST(QmMediaSmtcRecovery, CommandsAndEarlierPollsBypassPlaybackEventDelay)
{
	using namespace SystemMediaControls;
	CSmtcRefreshSchedule Schedule;
	const TSmtcTime Now{};
	Schedule.BeginRefresh(Now);
	Schedule.NotifyEvent(true);
	EXPECT_EQ(Schedule.NextRefresh(Now + 1ms), Now + 1ms);
	Schedule.NotifyImmediate(false);
	Schedule.NotifyEvent(false);
	EXPECT_LE(Schedule.NextRefresh(Now + 1s), Now);
	EXPECT_TRUE(Schedule.BeginRefresh(Now));
}

TEST(QmMediaSmtcRecovery, InterruptedCoverReadsBackOffButANewTrackCanStartImmediately)
{
	using namespace SystemMediaControls;
	const TSmtcTime Now{};
	CAlbumArtRefresh Refresh;
	ASSERT_TRUE(Refresh.BeginTrack({1, {"First", "", ""}}, Now));
	Refresh.DeferProbe(Now);
	Refresh.RequestProbe(Now + 1ms);
	EXPECT_FALSE(Refresh.ProbeDue(Now + 1ms));
	EXPECT_LE(Refresh.NextProbe(), Now + 1s);
	ASSERT_TRUE(Refresh.BeginTrack({1, {"Second", "", ""}}, Now + 2ms));
	EXPECT_TRUE(Refresh.ProbeDue(Now + 2ms));
}

TEST(QmMediaSmtcRecovery, RepeatedSameTrackNotificationsDoNotContinuouslyDecodeTheCover)
{
	using namespace SystemMediaControls;
	const TSmtcTime Now{};
	CAlbumArtRefresh Refresh;
	Refresh.BeginTrack({1, {"Track", "", ""}}, Now);
	ASSERT_EQ(Refresh.FinishProbe(Now, SAlbumArtFingerprint{16, 123}), EAlbumArtProbeResult::PUBLISH);
	Refresh.RequestProbe(Now + 200ms);
	EXPECT_FALSE(Refresh.ProbeDue(Now + 200ms));
	EXPECT_LE(Refresh.NextProbe(), Now + 1s);
	Refresh.RequestProbe(Now + 250ms, true);
	EXPECT_TRUE(Refresh.ProbeDue(Now + 250ms));
}

TEST(QmMediaSmtcRecovery, FailedUploadCannotTriggerAnImmediateDecodeLoop)
{
	using namespace SystemMediaControls;
	const TSmtcTime Now{};
	CAlbumArtRefresh Refresh;
	Refresh.BeginTrack({1, {"Track", "", ""}}, Now);
	ASSERT_EQ(Refresh.FinishProbe(Now, SAlbumArtFingerprint{16, 123}), EAlbumArtProbeResult::PUBLISH);
	Refresh.RequestProbe(Now, true);
	EXPECT_FALSE(Refresh.ProbeDue(Now));
	EXPECT_TRUE(Refresh.ProbeDue(Now + 200ms));
}

TEST(QmMediaSmtcRecovery, SourcePixelBudgetAppliesBeforeScalingWithoutOverflow)
{
	using SystemMediaControls::AlbumArtSourceFitsBudget;
	EXPECT_TRUE(AlbumArtSourceFitsBudget(4096, 4096));
	EXPECT_TRUE(AlbumArtSourceFitsBudget(1920, 1080));
	EXPECT_FALSE(AlbumArtSourceFitsBudget(0, 1080));
	EXPECT_FALSE(AlbumArtSourceFitsBudget(4096, 4097));
	EXPECT_FALSE(AlbumArtSourceFitsBudget(65536, 65536));
}

TEST(QmMediaSmtcRecovery, MissingThumbnailRetriesAndCanArriveLate)
{
	using namespace SystemMediaControls;
	constexpr SAlbumArtFingerprint Art{16, 0x123};
	const std::chrono::steady_clock::time_point Now{};
	CAlbumArtRefresh Refresh;

	EXPECT_TRUE(Refresh.BeginTrack({1, {"Track", "Artist", "Album"}}, Now));
	EXPECT_TRUE(Refresh.ProbeDue(Now));
	EXPECT_EQ(Refresh.FinishProbe(Now, std::nullopt), EAlbumArtProbeResult::RETRY_MISSING);
	EXPECT_FALSE(Refresh.ProbeDue(Now + 10ms));
	EXPECT_TRUE(Refresh.ProbeDue(Now + 300ms));
	EXPECT_EQ(Refresh.FinishProbe(Now + 300ms, Art), EAlbumArtProbeResult::PUBLISH);
	EXPECT_FALSE(Refresh.ProbeDue(Now + 1s));
}

TEST(QmMediaSmtcRecovery, ExpiredThumbnailWindowCanReopenOnMediaEvent)
{
	using namespace SystemMediaControls;
	const std::chrono::steady_clock::time_point Now{};
	CAlbumArtRefresh Refresh;
	Refresh.BeginTrack({1, {"Track", "", ""}}, Now);
	EXPECT_EQ(Refresh.FinishProbe(Now + 4s, std::nullopt), EAlbumArtProbeResult::NO_ART);
	EXPECT_FALSE(Refresh.ProbeDue(Now + 10s));
	Refresh.RequestProbe(Now + 10s);
	EXPECT_TRUE(Refresh.ProbeDue(Now + 10s));
	EXPECT_EQ(Refresh.FinishProbe(Now + 10s, SAlbumArtFingerprint{16, 0x123}), EAlbumArtProbeResult::PUBLISH);
}

TEST(QmMediaSmtcRecovery, PreviousTrackFingerprintDoesNotLockInTheNewTrack)
{
	using namespace SystemMediaControls;
	constexpr SAlbumArtFingerprint OldArt{16, 0x123};
	constexpr SAlbumArtFingerprint NewArt{16, 0x456};
	const std::chrono::steady_clock::time_point Now{};
	CAlbumArtRefresh Refresh;

	Refresh.BeginTrack({1, {"First", "Artist", "Album"}}, Now);
	ASSERT_EQ(Refresh.FinishProbe(Now, OldArt), EAlbumArtProbeResult::PUBLISH);
	Refresh.BeginTrack({1, {"Next", "Artist", "Album"}}, Now + 1s);
	EXPECT_EQ(Refresh.FinishProbe(Now + 1s, OldArt), EAlbumArtProbeResult::RETRY_PREVIOUS);
	EXPECT_FALSE(Refresh.ProbeDue(Now + 1010ms));
	EXPECT_TRUE(Refresh.ProbeDue(Now + 1300ms));
	EXPECT_EQ(Refresh.FinishProbe(Now + 1300ms, NewArt), EAlbumArtProbeResult::PUBLISH);
}

TEST(QmMediaSmtcRecovery, SharedAlbumCoverCanBeAcceptedAfterTheRetryWindow)
{
	using namespace SystemMediaControls;
	constexpr SAlbumArtFingerprint Art{16, 0x123};
	const std::chrono::steady_clock::time_point Now{};
	CAlbumArtRefresh Refresh;

	Refresh.BeginTrack({1, {"First", "Artist", "Album"}}, Now);
	ASSERT_EQ(Refresh.FinishProbe(Now, Art), EAlbumArtProbeResult::PUBLISH);
	Refresh.BeginTrack({1, {"Next", "Artist", "Album"}}, Now + 1s);
	EXPECT_EQ(Refresh.FinishProbe(Now + 1s, Art), EAlbumArtProbeResult::RETRY_PREVIOUS);
	EXPECT_EQ(Refresh.FinishProbe(Now + 5s, Art), EAlbumArtProbeResult::PUBLISH);
	EXPECT_FALSE(Refresh.ProbeDue(Now + 6s));
}

TEST(QmMediaSmtcRecovery, AlbumArtKeySeparatesIdenticalMetadataAcrossSessions)
{
	using namespace SystemMediaControls;
	const std::chrono::steady_clock::time_point Now{};
	CAlbumArtRefresh Refresh;
	const SMediaText Text{"Track", "Artist", "Album"};
	ASSERT_TRUE(Refresh.BeginTrack({1, Text}, Now));
	EXPECT_FALSE(Refresh.BeginTrack({1, Text}, Now));
	EXPECT_TRUE(Refresh.BeginTrack({2, Text}, Now));
	EXPECT_TRUE(Refresh.ProbeDue(Now));
}

TEST(QmMediaSmtcRecovery, RetainsOutgoingTexturesAcrossAnEmptyCoverAndItsLateReplacement)
{
	using namespace SystemMediaControls;
	CHandleFactory Graphics;
	const TAlbumArtTextures First{Graphics.CreateTextureHandle(1, 1), Graphics.CreateTextureHandle(2, 1)};
	const TAlbumArtTextures Second{Graphics.CreateTextureHandle(3, 1), Graphics.CreateTextureHandle(4, 1)};
	TAlbumArtTextures Outgoing{};

	EXPECT_FALSE(RetireAlbumArtTextures(First, Outgoing)[1].IsValid());
	EXPECT_EQ(Outgoing[1].Id(), 2);
	EXPECT_FALSE(RetireAlbumArtTextures({}, Outgoing)[1].IsValid());
	EXPECT_EQ(Outgoing[1].Id(), 2);

	const auto Evicted = RetireAlbumArtTextures(Second, Outgoing);
	EXPECT_EQ(Evicted[0].Id(), 1);
	EXPECT_EQ(Evicted[1].Id(), 2);
	EXPECT_EQ(Outgoing[0].Id(), 3);
	EXPECT_EQ(Outgoing[1].Id(), 4);
}

TEST(QmMediaSmtcRecovery, ResourceResetCanRepublishAnUnchangedCover)
{
	using namespace SystemMediaControls;
	constexpr SAlbumArtFingerprint Art{16, 0x123};
	const std::chrono::steady_clock::time_point Now{};
	CAlbumArtRefresh Refresh;
	Refresh.BeginTrack({1, {"Track", "", ""}}, Now);
	ASSERT_EQ(Refresh.FinishProbe(Now, Art), EAlbumArtProbeResult::PUBLISH);
	Refresh.RequestProbe(Now + 1s);
	EXPECT_EQ(Refresh.FinishProbe(Now + 1s, Art), EAlbumArtProbeResult::UNCHANGED);
	Refresh.RequestProbe(Now + 2s, true);
	EXPECT_TRUE(Refresh.ProbeDue(Now + 2s));
	EXPECT_EQ(Refresh.FinishProbe(Now + 2s, Art), EAlbumArtProbeResult::PUBLISH);
}

TEST(QmMediaSmtcRecovery, CoverFingerprintChangesWithDecodedPixels)
{
	const uint8_t aBefore[] = {255, 0, 0, 255};
	const uint8_t aUnchanged[] = {255, 0, 0, 255};
	const uint8_t aAfter[] = {254, 0, 0, 255};
	EXPECT_EQ(SystemMediaControls::AlbumArtFingerprint(aBefore), SystemMediaControls::AlbumArtFingerprint(aUnchanged));
	EXPECT_NE(SystemMediaControls::AlbumArtFingerprint(aBefore), SystemMediaControls::AlbumArtFingerprint(aAfter));
}

TEST(QmMediaSmtcRecovery, WideAndTallThumbnailsAreCenterCropped)
{
	using namespace SystemMediaControls;
	constexpr SAlbumArtCrop Wide = AlbumArtCenterCrop(256, 144);
	EXPECT_EQ(Wide.m_X, 56u);
	EXPECT_EQ(Wide.m_Y, 0u);
	EXPECT_EQ(Wide.m_Size, 144u);
	constexpr SAlbumArtCrop Tall = AlbumArtCenterCrop(143, 256);
	EXPECT_EQ(Tall.m_X, 0u);
	EXPECT_EQ(Tall.m_Y, 56u);
	EXPECT_EQ(Tall.m_Size, 143u);
	EXPECT_EQ(AlbumArtCenterCrop(128, 128).m_Size, 128u);
	EXPECT_EQ(AlbumArtCenterCrop(0, 160).m_Size, 0u);
}
