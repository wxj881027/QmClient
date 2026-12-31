#include <game/client/components/background.h>
#include <game/client/components/qmclient/menu_background_prepare.h>

#include <gtest/gtest.h>

#include <chrono>
#include <future>
#include <memory>
#include <new>
#include <span>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace
{
	// 只替换资源分配边界，不模拟地图、菜单或交接状态。
	struct CPreparedResource
	{
		int &m_Alive;
		int m_Id;
		CPreparedResource(int &Alive, int Id) :
			m_Alive(Alive), m_Id(Id) { ++m_Alive; }
		~CPreparedResource() { --m_Alive; }
	};
	struct CResourceFactory
	{
		int m_Alive = 0;
		int m_Attempts = 0;
		int m_FailAt = 0;
		std::unique_ptr<CPreparedResource> Create()
		{
			const int Id = ++m_Attempts;
			if(Id == m_FailAt)
				throw std::bad_alloc();
			return std::make_unique<CPreparedResource>(m_Alive, Id);
		}
	};
}

TEST(MenuBackgroundPrepare, CompleteCandidatesRemainOwnedUntilCallerReleasesThem)
{
	CResourceFactory Factory;
	bool Initialised = false;
	{
		auto Create = [&Factory] { return Factory.Create(); };
		auto Prepared = PrepareMenuBackgroundResources(Create, Create, Create, Create, [&](auto &Candidate) {
			EXPECT_EQ(Factory.m_Alive, 4);
			EXPECT_EQ(Candidate.m_pMap->m_Id, 1);
			EXPECT_EQ(Candidate.m_pLayers->m_Id, 2);
			EXPECT_EQ(Candidate.m_pImages->m_Id, 3);
			EXPECT_EQ(Candidate.m_pRenderer->m_Id, 4);
			Initialised = true;
		});
		EXPECT_TRUE(Initialised);
		EXPECT_EQ(Factory.m_Alive, 4);
		EXPECT_NE(Prepared.m_pRenderer, nullptr);
	}
	EXPECT_EQ(Factory.m_Alive, 0);
}

TEST(MenuBackgroundPrepare, EveryFactoryFailureReleasesEarlierCandidatesWithoutInitialising)
{
	for(int FailAt = 1; FailAt <= 4; ++FailAt)
	{
		SCOPED_TRACE(FailAt);
		CResourceFactory Factory;
		Factory.m_FailAt = FailAt;
		int Initialisations = 0;
		auto Create = [&Factory] { return Factory.Create(); };
		EXPECT_THROW(PrepareMenuBackgroundResources(Create, Create, Create, Create, [&](auto &) { ++Initialisations; }), std::bad_alloc);
		EXPECT_EQ(Factory.m_Attempts, FailAt);
		EXPECT_EQ(Initialisations, 0);
		EXPECT_EQ(Factory.m_Alive, 0);
	}
}

TEST(MenuBackgroundPrepare, InitialisationFailureReleasesAllPreparedResources)
{
	CResourceFactory Factory;
	auto Create = [&Factory] { return Factory.Create(); };
	EXPECT_THROW(PrepareMenuBackgroundResources(Create, Create, Create, Create, [&](auto &) {
		EXPECT_EQ(Factory.m_Alive, 4);
		throw std::bad_alloc();
	}),
		std::bad_alloc);
	EXPECT_EQ(Factory.m_Attempts, 4);
	EXPECT_EQ(Factory.m_Alive, 0);
}

namespace
{
	// 模拟唯一的解码线程。即使漏发唤醒通知，失败分支也不会悬挂测试或引用栈上的对象。
	template<typename FWake>
	void ExpectBlockedDecoder(const std::shared_ptr<CBackgroundVideoPlayback> &pPlayback, FWake Wake, double ExpectedInterval)
	{
		using namespace std::chrono_literals;
		std::promise<void> StartedPromise;
		auto Ready = StartedPromise.get_future();
		std::promise<double> ResultPromise;
		auto Done = ResultPromise.get_future();
		std::thread Decoder([pPlayback, Started = std::move(StartedPromise), Result = std::move(ResultPromise)]() mutable {
			double Interval = 0.0;
			Started.set_value();
			Result.set_value(pPlayback->WaitForDecode(Interval) ? Interval : 0.0);
		});
		EXPECT_EQ(Ready.wait_for(2s), std::future_status::ready);
		EXPECT_EQ(Done.wait_for(30ms), std::future_status::timeout);
		Wake();
		if(Done.wait_for(2s) != std::future_status::ready)
		{
			pPlayback->Stop();
			Decoder.detach();
			FAIL() << "Decoder did not wake up";
		}
		Decoder.join();
		EXPECT_DOUBLE_EQ(Done.get(), ExpectedInterval);
	}
} // namespace

TEST(MenuBackgroundVideo, ResumeUsesNewPlaybackInterval)
{
	auto pPlayback = std::make_shared<CBackgroundVideoPlayback>();
	pPlayback->Start(1.0 / 60.0);
	pPlayback->SetPaused(true);
	const auto Resume = [&] {
		pPlayback->SetFrameInterval(1.0 / 30.0);
		pPlayback->SetPaused(false);
	};
	ExpectBlockedDecoder(pPlayback, Resume, 1.0 / 30.0);
}

TEST(MenuBackgroundVideo, StopWakesPausedDecoderAndReplacementThemeRemainsPaused)
{
	auto pPlayback = std::make_shared<CBackgroundVideoPlayback>();
	pPlayback->SetPaused(true);
	pPlayback->Start(1.0 / 60.0);
	ExpectBlockedDecoder(pPlayback, [&] { pPlayback->Stop(); }, 0.0);
	pPlayback->Start(1.0 / 24.0);
	ExpectBlockedDecoder(pPlayback, [&] { pPlayback->SetPaused(false); }, 1.0 / 24.0);
}

TEST(MenuBackgroundVideo, StopBeforeWaitCannotBeUndoneByShowingMenu)
{
	CBackgroundVideoPlayback Playback;
	Playback.Start(1.0 / 60.0);
	Playback.SetPaused(true);
	Playback.Stop();
	Playback.SetPaused(false);
	double Interval = 0.0;
	EXPECT_FALSE(Playback.WaitForDecode(Interval));
}

TEST(MenuBackgroundVideo, RefusedUploadRetainsTheFrameAndBlocksDecodeUntilAccepted)
{
	auto pPlayback = std::make_shared<CBackgroundVideoPlayback>();
	pPlayback->Start(0.25, 10.0);
	CBackgroundVideoFrame Displayed;
	Displayed.ForDecode() = {1};
	auto *pOld = Displayed.Pixels().data();
	ASSERT_TRUE(pPlayback->Prepare([](auto &vNext, double &Delay) {
		vNext = {2};
		Delay = 0.25;
		return true;
	}));
	int Attempts = 0;
	const uint8_t *pNext = nullptr;
	const auto Upload = [&](const CBackgroundVideoFrame &Frame) {
		const auto vNext = Frame.Pixels();
		EXPECT_EQ(vNext.size(), 1u);
		if(vNext.size() != 1)
			return false;
		EXPECT_EQ(vNext.front(), 2);
		if(++Attempts == 1)
		{
			pNext = vNext.data();
			return false;
		}
		EXPECT_EQ(vNext.data(), pNext);
		return true;
	};
	EXPECT_FALSE(pPlayback->Present(10.125, Displayed, Upload));
	EXPECT_EQ(Attempts, 0);
	EXPECT_FALSE(pPlayback->Present(10.25, Displayed, Upload));
	ASSERT_EQ(Displayed.Pixels().size(), 1u);
	EXPECT_EQ(Displayed.Pixels().front(), 1);
	EXPECT_FALSE(pPlayback->CanDecode());
	ExpectBlockedDecoder(pPlayback, [&] { EXPECT_TRUE(pPlayback->Present(10.26, Displayed, Upload)); }, 0.25);
	EXPECT_EQ(Attempts, 2);
	EXPECT_EQ(Displayed.Pixels().data(), pNext);
	EXPECT_TRUE(pPlayback->Prepare([&](auto &vNext, double &Delay) {
		EXPECT_EQ(vNext.data(), pOld);
		vNext = {3};
		Delay = 0.25;
		return true;
	}));
	// 上传推迟了 10ms，不应逐帧累积为播放漂移。
	EXPECT_TRUE(pPlayback->Present(10.5, Displayed, [](auto &) { return true; }));
	ASSERT_EQ(Displayed.Pixels().size(), 1u);
	EXPECT_EQ(Displayed.Pixels().front(), 3);
}

TEST(MenuBackgroundVideo, PauseFreezesRemainingPresentationDelayAndRetainsPreparedFrame)
{
	CBackgroundVideoPlayback Playback;
	Playback.Start(0.25, 1.0);
	ASSERT_TRUE(Playback.Prepare([](auto &vNext, double &Delay) {
		Delay = 0.25;
		vNext = {7};
		return true;
	}));
	CBackgroundVideoFrame Displayed;
	Displayed.ForDecode() = {4};
	const auto Upload = [](auto &) { return true; };
	Playback.SetPaused(true, 1.125);
	EXPECT_FALSE(Playback.Present(40.0, Displayed, Upload));
	Playback.SetPaused(false, 41.125);
	EXPECT_FALSE(Playback.Present(41.2, Displayed, Upload));
	EXPECT_TRUE(Playback.Present(41.25, Displayed, Upload));
	ASSERT_EQ(Displayed.Pixels().size(), 1u);
	EXPECT_EQ(Displayed.Pixels().front(), 7);
}

TEST(MenuBackgroundVideo, StopWakesFullSlotAndReplacementCannotConsumePriorFrame)
{
	auto pPlayback = std::make_shared<CBackgroundVideoPlayback>();
	pPlayback->Start(0.25);
	ASSERT_TRUE(pPlayback->Prepare([](auto &vNext, double &Delay) {
		Delay = 0.25;
		vNext = {9};
		return true;
	}));
	ExpectBlockedDecoder(pPlayback, [&] { pPlayback->Stop(); }, 0.0);
	pPlayback->ReleaseAfterJoin();
	pPlayback->Start(0.125);
	CBackgroundVideoFrame Displayed;
	Displayed.ForDecode() = {5};
	EXPECT_FALSE(pPlayback->Present(30.0, Displayed, [](auto &) { return true; }));
	ASSERT_EQ(Displayed.Pixels().size(), 1u);
	EXPECT_EQ(Displayed.Pixels().front(), 5);
	EXPECT_TRUE(pPlayback->CanDecode());
}

TEST(MenuBackgroundVideo, StopDuringDecodePreventsPublication)
{
	CBackgroundVideoPlayback Playback;
	Playback.Start(0.25);
	EXPECT_FALSE(Playback.Prepare([&](auto &vNext, double &Delay) {
		Delay = 0.25;
		vNext = {8};
		Playback.Stop();
		return true;
	}));
	EXPECT_FALSE(Playback.CanDecode());
	CBackgroundVideoFrame Displayed;
	EXPECT_FALSE(Playback.Present(1.0, Displayed, [](auto &) { return true; }));
	EXPECT_TRUE(Displayed.Pixels().empty());
}

TEST(MenuBackgroundVideo, QueuedPixelsSurviveDecoderReuseAndThemeReplacement)
{
	SGraphicsUploadRelease Held;
	CBackgroundVideoFrame Displayed;
	Displayed.ForDecode() = {1, 2, 3, 4};
	const auto *pOriginal = Displayed.Pixels().data();
	ASSERT_TRUE(Displayed.Upload([&](std::span<const uint8_t> Pixels, SGraphicsUploadRelease &Release) {
		EXPECT_EQ(Pixels.data(), pOriginal);
		Held = std::exchange(Release, {});
		return true;
	}));
	EXPECT_FALSE(Displayed.Writable());
	CBackgroundVideoPlayback Playback;
	Playback.Start(0.25);
	auto Decode = [](auto &vPixels, double &Delay) {
		vPixels.assign(4, 8);
		Delay = 0.25;
		return true;
	};
	EXPECT_TRUE(Playback.Prepare(Decode));
	EXPECT_TRUE(Playback.Present(0.25, Displayed, [](auto &) { return true; }));
	EXPECT_TRUE(Playback.Prepare(Decode));
	Playback.Stop();
	Playback.ReleaseAfterJoin();
	Displayed = {};
	EXPECT_EQ(pOriginal[0], 1);
	EXPECT_EQ(pOriginal[3], 4);
	ASSERT_NE(Held.m_pfnRelease, nullptr);
	Held.m_pfnRelease(Held.m_pContext);
}

TEST(MenuBackgroundVideo, RefusalAndExceptionsReleaseOnlyTheirOwnUploadBorrow)
{
	CBackgroundVideoFrame Frame;
	Frame.ForDecode() = {3, 2, 1, 0};
	SGraphicsUploadRelease Held;
	ASSERT_TRUE(Frame.Upload([&](auto, auto &Release) {
		Held = std::exchange(Release, {});
		return true;
	}));
	EXPECT_FALSE(Frame.Upload([](auto, auto &) { return false; }));
	EXPECT_THROW(Frame.Upload([](auto, auto &) -> bool { throw std::runtime_error("upload failed"); }), std::runtime_error);
	EXPECT_FALSE(Frame.Writable());
	ASSERT_NE(Held.m_pfnRelease, nullptr);
	Held.m_pfnRelease(Held.m_pContext);
	EXPECT_TRUE(Frame.Writable());
	EXPECT_EQ(Frame.ForDecode(), (std::vector<uint8_t>{3, 2, 1, 0}));
}

TEST(MenuBackgroundVideo, RepeatedDrawsBeforePublicationAndDueTimeNeverBorrowPixels)
{
	CBackgroundVideoPlayback Playback;
	CBackgroundVideoFrame Displayed;
	Playback.Start(0.125, 2.0);
	int Uploads = 0;
	auto Present = [&](double Now) {
		return Playback.Present(Now, Displayed, [&](auto &Frame) {
			++Uploads;
			return Frame.Upload([](auto Pixels, auto &) { return Pixels.size() == 4 && Pixels[3] == 7; });
		});
	};
	EXPECT_FALSE(Present(20.0));
	ASSERT_TRUE(Playback.Prepare([&](auto &vPixels, double &Delay) {
		vPixels = {1, 2, 3, 7};
		Delay = 0.125;
		EXPECT_FALSE(Present(20.0));
		return true;
	}));
	for(int Frame = 0; Frame < 256; ++Frame)
		EXPECT_FALSE(Present(2.0 + Frame / 2048.0));
	EXPECT_EQ(Uploads, 0);
	EXPECT_FALSE(Playback.CanDecode());
	EXPECT_TRUE(Present(2.125));
	EXPECT_TRUE(Playback.CanDecode());
	EXPECT_FALSE(Present(2.125));
	EXPECT_EQ(Uploads, 1);
}

TEST(MenuBackgroundVideo, SourceTimestampsKeepRoundedSamplesAndLoopTail)
{
	CBackgroundVideoTimeline Timeline;
	const double Source = 1.0 / 30.0;
	ASSERT_TRUE(Timeline.Select(5.0, Source, Source));
	ASSERT_TRUE(Timeline.Select(5.0333333, Source, Source));
	EXPECT_NEAR(Timeline.Delay(), 0.0333333, 1e-9);
	ASSERT_TRUE(Timeline.Select(5.12, Source, Source));
	EXPECT_NEAR(Timeline.Delay(), 0.0866667, 1e-9);
	Timeline.Restart(0.2, Source);
	ASSERT_TRUE(Timeline.Select(5.0, Source, Source));
	EXPECT_NEAR(Timeline.Delay(), 0.08, 1e-9);
	ASSERT_TRUE(Timeline.Select(-1.0, Source, Source));
	EXPECT_DOUBLE_EQ(Timeline.Delay(), Source);
}

TEST(MenuBackgroundVideo, ConfiguredFrameSelectionDoesNotRoundDownNonIntegralRate)
{
	CBackgroundVideoTimeline Timeline;
	int Selected = 0;
	double Elapsed = 0.0;
	for(int Frame = 0; Frame <= 120; ++Frame)
	{
		if(Timeline.Select(Frame / 60.0, 1.0 / 60.0, 1.0 / 24.0))
		{
			++Selected;
			Elapsed += Timeline.Delay();
		}
	}
	EXPECT_EQ(Selected, 49);
	EXPECT_NEAR(Elapsed, 2.0, 1e-9);
}
