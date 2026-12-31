#include <game/client/component_dispatch.h>
#include <game/client/components/qmclient/music_app_watcher.h>
#include <game/client/components/qmclient/qm_music_hook_registry.h>

#include <gtest/gtest.h>
#include <test/support/job_wait.h>

#include <atomic>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

TEST(QmMusicAppWatcher, SwitchingServicesWakesTheNewSourceBeforeThePreviousSourceSleeps)
{
	class CService final : public COnDemandUpdateComponent
	{
	public:
		int Sizeof() const override { return sizeof(*this); }
		void OnUpdate() override {}
		void Stop() { SetUpdateActive(false); }
	};
	struct SClient
	{
		CService m_NeteaseIntegration;
		CService m_MusicLyricsIntegration;
		CService m_SpotifyIntegration;
		CService m_LxMusicIntegration;
	};
	CComponentDispatch Dispatch;
	CService Watcher;
	SClient Client;
	Dispatch.Register(&Watcher, "watcher");
	Dispatch.Register(&Client.m_NeteaseIntegration, "netease");
	Dispatch.Register(&Client.m_MusicLyricsIntegration, "shared");
	Dispatch.Register(&Client.m_SpotifyIntegration, "spotify");
	Dispatch.Register(&Client.m_LxMusicIntegration, "lx");
	Watcher.RequestUpdate();
	const auto Advance = [&](EQmMusicSource Source) {
		std::vector<size_t> vUpdates;
		CService *pFollowing = nullptr;
		Dispatch.VisitUpdates([&](size_t Index) {
			if(Index == 0)
			{
				QmVisitMusicIntegration(Source, Client, [&](CService &Service) {
					Service.RequestUpdate();
					pFollowing = &Service;
				});
				return;
			}
			vUpdates.push_back(Index);
			auto *pService = static_cast<CService *>(Dispatch.All()[Index]);
			if(pService != pFollowing)
				pService->Stop();
		});
		return vUpdates;
	};
	EXPECT_TRUE(Advance(EQmMusicSource::NONE).empty());
	EXPECT_EQ(Advance(EQmMusicSource::SPOTIFY), (std::vector<size_t>{3}));
	EXPECT_EQ(Advance(EQmMusicSource::NETEASE), (std::vector<size_t>{1, 3}));
	EXPECT_EQ(Advance(EQmMusicSource::SODA), (std::vector<size_t>{1, 2}));
	EXPECT_EQ(Advance(EQmMusicSource::KUGOU), (std::vector<size_t>{2}));
	EXPECT_EQ(Advance(EQmMusicSource::QQMUSIC), (std::vector<size_t>{2}));
	EXPECT_EQ(Advance(EQmMusicSource::LX_MUSIC), (std::vector<size_t>{2, 4}));
	EXPECT_EQ(Advance(EQmMusicSource::NONE), (std::vector<size_t>{4}));
	EXPECT_TRUE(Advance(EQmMusicSource::NONE).empty());
}

TEST(QmMusicAppWatcher, ReadingANewerSessionDoesNotChangeTheAlreadySelectedSource)
{
	CQmMusicSourceSelection Selection;
	std::string App = "Spotify.exe";
	ASSERT_TRUE(Selection.UpdateSession(App.c_str(), true));
	App = "QQMusic.exe";
	EXPECT_EQ(Selection.ResolveApp(App.c_str()), EQmMusicSource::QQMUSIC);
	EXPECT_EQ(Selection.Active(true), EQmMusicSource::SPOTIFY);
	ASSERT_TRUE(Selection.UpdateSession(App.c_str(), false));
	EXPECT_EQ(Selection.Active(true), EQmMusicSource::NONE);
	ASSERT_TRUE(Selection.UpdateSession(App.c_str(), true));
	EXPECT_EQ(Selection.Active(true), EQmMusicSource::QQMUSIC);

	const std::string Prefix(150, 'x');
	EXPECT_EQ(Selection.ResolveApp((Prefix + "/cloudmusic.exe").c_str()), EQmMusicSource::NETEASE);
	EXPECT_EQ(Selection.ResolveApp((Prefix + "/QQMusic.exe").c_str()), EQmMusicSource::QQMUSIC);
	Selection.Reset();
	EXPECT_EQ(Selection.ResolveApp(""), EQmMusicSource::NONE);
	EXPECT_EQ(Selection.Active(true), EQmMusicSource::NONE);
}

TEST(QmMusicAppWatcher, SingleProcessSnapshotCombinesAllRegisteredApplications)
{
	const SQmMusicHookEntry aHooks[] = {
		{L"cloudmusic.exe"},
		{L"SodaMusic.exe"},
		{L"Spotify.exe"},
		{nullptr},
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
	EXPECT_EQ(QmPlayingMusicSource("QQ Music"), EQmMusicSource::QQMUSIC);
	EXPECT_EQ(QmPlayingMusicSource("QQ音乐"), EQmMusicSource::QQMUSIC);
	EXPECT_EQ(QmPlayingMusicSource("Tencent.QQMusic.exe"), EQmMusicSource::QQMUSIC);
	EXPECT_EQ(QmPlayingMusicSource("QQMusicHelper.exe"), EQmMusicSource::NONE);
	EXPECT_EQ(QmPlayingMusicSource("QQ音乐助手"), EQmMusicSource::NONE);
	EXPECT_EQ(QmPlayingMusicSource("网易云音乐"), EQmMusicSource::NETEASE);
	EXPECT_EQ(QmPlayingMusicSource("NetEase Cloud Music"), EQmMusicSource::NETEASE);
	EXPECT_EQ(QmPlayingMusicSource("cn.toside.music.desktop"), EQmMusicSource::LX_MUSIC);
	EXPECT_EQ(QmPlayingMusicSource("lx-music-desktop.exe"), EQmMusicSource::LX_MUSIC);
	EXPECT_EQ(QmPlayingMusicSource("SpotifyHelper.exe"), EQmMusicSource::NONE);
	EXPECT_EQ(QmPlayingMusicSource(R"(C:\Music\Spotify\Spotify.Helper.exe)"), EQmMusicSource::NONE);
	EXPECT_EQ(QmPlayingMusicSource("C:/Music/CloudMusic/QQMusic.exe"), EQmMusicSource::QQMUSIC);
	EXPECT_EQ(QmPlayingMusicSource("C:/Music/Spotify/helper.exe"), EQmMusicSource::NONE);
	EXPECT_EQ(QmPlayingMusicSource("chrome.exe"), EQmMusicSource::NONE);
	EXPECT_EQ(QmPlayingMusicSource(nullptr), EQmMusicSource::NONE);
}

TEST(QmMusicAppWatcher, ChangingPlayersTakesPriorityOverLateScanResults)
{
	CQmMusicSourceSelection Selection;
	EXPECT_TRUE(Selection.UpdateSession("Spotify.exe"));
	EXPECT_EQ(Selection.Active(true), EQmMusicSource::SPOTIFY);
	EXPECT_TRUE(Selection.UpdateSession("QQMusic.exe"));
	Selection.UpdateRunningApps(1);
	EXPECT_EQ(Selection.Active(true), EQmMusicSource::QQMUSIC);
	EXPECT_FALSE(Selection.UpdateSession(nullptr));
	EXPECT_EQ(Selection.Active(true), EQmMusicSource::NONE);
}

TEST(QmMusicAppWatcher, PausedSupportedSessionKeepsSourceButUnsupportedSessionDoesNotActivateBackgroundPlayer)
{
	CQmMusicSourceSelection Selection;
	Selection.UpdateSession("cloudmusic.exe");
	EXPECT_EQ(Selection.Active(true), EQmMusicSource::NETEASE);
	EXPECT_EQ(Selection.Active(false), EQmMusicSource::NONE);
	// 暂停仍属于活动会话：保留来源供 API/歌词集成继续提供暂停态信息，且不被后台进程扫描覆盖。
	EXPECT_TRUE(Selection.UpdateSession("cloudmusic.exe", true));
	Selection.UpdateRunningApps(1);
	EXPECT_EQ(Selection.Active(true), EQmMusicSource::NETEASE);
	EXPECT_TRUE(Selection.UpdateSession("lx-music-desktop.exe", true));
	EXPECT_EQ(Selection.Active(true), EQmMusicSource::LX_MUSIC);
	// 停止会话不保留来源，同时阻止后台播放器覆盖。
	EXPECT_TRUE(Selection.UpdateSession("cloudmusic.exe", false));
	Selection.UpdateRunningApps(1);
	EXPECT_EQ(Selection.Active(true), EQmMusicSource::NONE);
	EXPECT_TRUE(Selection.UpdateSession("chrome.exe"));
	Selection.UpdateRunningApps(1);
	EXPECT_EQ(Selection.Active(true), EQmMusicSource::NONE);
	Selection.UpdateSession("SodaMusic.exe");
	EXPECT_EQ(Selection.Active(true), EQmMusicSource::SODA);
	Selection.Reset();
	EXPECT_EQ(Selection.Active(true), EQmMusicSource::NONE);
}

TEST(QmMusicAppWatcher, SingleAppFallbackClearsWhenProcessesDisappearOrBecomeAmbiguous)
{
	size_t Count;
	const auto *pHooks = QmMusicHookRegistry(&Count);
	const uint64_t Spotify = QmMusicHookMaskForProcess(L"Spotify.exe", pHooks, Count);
	const uint64_t QQMusic = QmMusicHookMaskForProcess(L"QQMusic.exe", pHooks, Count);
	CQmMusicSourceSelection Selection;
	EXPECT_FALSE(Selection.UpdateSession(nullptr));
	Selection.UpdateRunningApps(Spotify);
	EXPECT_EQ(Selection.Active(true), EQmMusicSource::SPOTIFY);
	EXPECT_FALSE(Selection.UpdateSession(nullptr));
	EXPECT_EQ(Selection.Active(true), EQmMusicSource::SPOTIFY);
	Selection.UpdateRunningApps(Spotify | QQMusic);
	EXPECT_EQ(Selection.Active(true), EQmMusicSource::NONE);
	Selection.UpdateRunningApps(QQMusic);
	EXPECT_EQ(Selection.Active(true), EQmMusicSource::QQMUSIC);
	Selection.UpdateRunningApps(0);
	EXPECT_EQ(Selection.Active(true), EQmMusicSource::NONE);
}
