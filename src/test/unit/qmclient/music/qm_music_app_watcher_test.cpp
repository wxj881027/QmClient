#include <game/client/components/qmclient/music_app_watcher.h>
#include <game/client/components/qmclient/qm_music_hook_registry.h>

#include <gtest/gtest.h>
#include <test/support/job_wait.h>

#include <atomic>
#include <cstddef>
#include <memory>
#include <optional>

TEST(QmMusicAppWatcher, SingleProcessSnapshotCombinesAllRegisteredApplications)
{
	const SQmMusicHookEntry aHooks[] = {
		{nullptr, "a", "a", L"cloudmusic.exe"},
		{nullptr, "b", "b", L"SodaMusic.exe"},
		{nullptr, "c", "c", L"Spotify.exe"},
		{nullptr, "d", "d", nullptr},
	};
	uint64_t Mask = 0;
	for(const wchar_t *pName : {L"explorer.exe", L"CLOUDMUSIC.EXE", L"spotify.exe", L"Spotify.exe"})
		Mask |= QmMusicHookMaskForProcess(pName, aHooks, std::size(aHooks));
	EXPECT_EQ(Mask, uint64_t(5));
	EXPECT_EQ(QmMusicHookMaskForProcess(L"sodamusic.exe", aHooks, std::size(aHooks)), uint64_t(2));
	EXPECT_EQ(QmMusicHookMaskForProcess(L"cloudmusic.exe.bak", aHooks, std::size(aHooks)), uint64_t(0));
	EXPECT_EQ(QmMusicHookMaskForProcess(L"", aHooks, std::size(aHooks)), uint64_t(0));
}

TEST(QmMusicAppWatcher, PendingProcessScanDoesNotWaitOrExposePartialResult)
{
	CSemaphore Started;
	CSemaphore FinishScan;
	CJobPool Pool;
	Pool.Init(1);
	auto pScan = std::make_shared<CQmMusicAppScanJob>([&] {
		Started.Signal();
		FinishScan.Wait();
		return uint64_t(5);
	});
	uint64_t Mask = 99;
	EXPECT_FALSE(pScan->TryGetResult(Mask));
	EXPECT_EQ(Mask, uint64_t(99));
	Pool.Add(pScan);
	Started.Wait();
	// worker 仍在枚举时，主线程轮询必须直接返回，且不能发布未完成的数据。
	EXPECT_FALSE(pScan->TryGetResult(Mask));
	EXPECT_EQ(Mask, uint64_t(99));
	FinishScan.Signal();
	Pool.Shutdown();
	ASSERT_TRUE(pScan->TryGetResult(Mask));
	EXPECT_EQ(Mask, uint64_t(5));
}

TEST(QmMusicAppWatcher, FailedProcessScanLeavesMaskUntouchedAndEmptySnapshotIsValid)
{
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	auto pFailedScan = std::make_shared<CQmMusicAppScanJob>([] { return std::nullopt; });
	auto pEmptyScan = std::make_shared<CQmMusicAppScanJob>([] { return uint64_t(0); });
	ASSERT_TRUE(Pool.TryAdd(pFailedScan));
	ASSERT_TRUE(Pool.TryAdd(pEmptyScan));
	ASSERT_TRUE(WaitForJobDone(*pFailedScan));
	ASSERT_TRUE(WaitForJobDone(*pEmptyScan));
	Pool.Shutdown();

	uint64_t Mask = 5;
	EXPECT_TRUE(pFailedScan->Done());
	EXPECT_FALSE(pFailedScan->TryGetResult(Mask));
	EXPECT_EQ(Mask, uint64_t(5));
	ASSERT_TRUE(pEmptyScan->TryGetResult(Mask));
	EXPECT_EQ(Mask, uint64_t(0));
}

TEST(QmMusicAppWatcher, ProcessScanOutlivesWatcherReferenceWithoutCallback)
{
	CSemaphore Started;
	CSemaphore FinishScan;
	std::atomic<bool> Completed = false;
	CJobPool Pool;
	Pool.Init(1);
	auto pScan = std::make_shared<CQmMusicAppScanJob>([&] {
		Started.Signal();
		FinishScan.Wait();
		Completed = true;
		return uint64_t(0);
	});
	Pool.Add(pScan);
	Started.Wait();
	// 模拟组件退出时释放引用；后台任务只写自己的结果，无需访问组件。
	pScan.reset();
	FinishScan.Signal();
	Pool.Shutdown();
	EXPECT_TRUE(Completed.load());
}

TEST(QmMusicAppWatcher, RecognizesPlayersBySessionIdentifierWithoutMatchingHelpers)
{
	EXPECT_EQ(QmPlayingMusicSource(R"(C:\Music\CloudMusic.exe)"), EQmMusicSource::NETEASE);
	EXPECT_EQ(QmPlayingMusicSource("SodaMusic.exe"), EQmMusicSource::SODA);
	EXPECT_EQ(QmPlayingMusicSource("SpotifyAB.SpotifyMusic_zpdnekdrzrea0!Spotify"), EQmMusicSource::SPOTIFY);
	EXPECT_EQ(QmPlayingMusicSource("kugou.exe"), EQmMusicSource::KUGOU);
	EXPECT_EQ(QmPlayingMusicSource("com.tencent.QQMusic"), EQmMusicSource::QQMUSIC);
	EXPECT_EQ(QmPlayingMusicSource("cn.toside.music.desktop"), EQmMusicSource::LX_MUSIC);
	EXPECT_EQ(QmPlayingMusicSource("lx-music-desktop.exe"), EQmMusicSource::LX_MUSIC);
	EXPECT_EQ(QmPlayingMusicSource("SpotifyHelper.exe"), EQmMusicSource::NONE);
	EXPECT_EQ(QmPlayingMusicSource(R"(C:\Music\Spotify\Spotify.Helper.exe)"), EQmMusicSource::NONE);
	EXPECT_EQ(QmPlayingMusicSource("C:/Music/CloudMusic/QQMusic.exe"), EQmMusicSource::QQMUSIC);
	EXPECT_EQ(QmPlayingMusicSource("C:/Music/Spotify/helper.exe"), EQmMusicSource::NONE);
	EXPECT_EQ(QmPlayingMusicSource("chrome.exe"), EQmMusicSource::NONE);
	EXPECT_EQ(QmPlayingMusicSource(nullptr), EQmMusicSource::NONE);
}

TEST(QmMusicAppWatcher, PlayingSessionWinsEvenWhenTheRunningAppsDoNotChange)
{
	size_t Count;
	const auto *pHooks = QmMusicHookRegistry(&Count);
	const uint64_t Spotify = QmMusicHookMaskForProcess(L"Spotify.exe", pHooks, Count);
	const uint64_t QQMusic = QmMusicHookMaskForProcess(L"QQMusic.exe", pHooks, Count);
	CQmMusicSourceSelection Selection;
	const auto Current = [&] { return Selection.Active(true, true, EQmMusicSource::NETEASE); };
	Selection.Update(nullptr, Spotify | QQMusic);
	EXPECT_EQ(Current(), EQmMusicSource::NETEASE);
	Selection.Update("Spotify.exe", Spotify | QQMusic);
	EXPECT_EQ(Current(), EQmMusicSource::SPOTIFY);
	Selection.Update("QQMusic.exe", Spotify | QQMusic);
	EXPECT_EQ(Current(), EQmMusicSource::QQMUSIC);
	Selection.Update("chrome.exe", Spotify | QQMusic);
	EXPECT_EQ(Current(), EQmMusicSource::QQMUSIC);
	Selection.Update(nullptr, 0);
	EXPECT_EQ(Current(), EQmMusicSource::QQMUSIC);
	Selection.Update("chrome.exe", Spotify);
	EXPECT_EQ(Current(), EQmMusicSource::SPOTIFY);
	Selection.Update("SodaMusic.exe", Spotify);
	EXPECT_EQ(Current(), EQmMusicSource::SODA);
}

TEST(QmMusicAppWatcher, DisablingLyricsOrFollowingDoesNotReplaceManualSource)
{
	CQmMusicSourceSelection Selection;
	const auto Manual = EQmMusicSource::LX_MUSIC;
	Selection.Update("cloudmusic.exe", 0);
	EXPECT_EQ(Selection.Active(true, true, Manual), EQmMusicSource::NETEASE);
	EXPECT_EQ(Selection.Active(false, true, Manual), EQmMusicSource::NONE);
	EXPECT_EQ(Selection.Active(false, false, Manual), EQmMusicSource::NONE);
	EXPECT_EQ(Selection.Active(true, false, Manual), Manual);
	Selection.Reset();
	EXPECT_EQ(Selection.Active(true, true, Manual), Manual);
	EXPECT_EQ(Selection.Active(true, true, EQmMusicSource::NONE), EQmMusicSource::NONE);
}
