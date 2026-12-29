#include <game/client/components/background.h>
#include <game/client/components/qmclient/menu_background_prepare.h>

#include <gtest/gtest.h>

#include <chrono>
#include <future>
#include <memory>
#include <new>
#include <thread>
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
	std::vector<uint8_t> vDisplayed{1};
	auto *pOld = vDisplayed.data();
	ASSERT_TRUE(pPlayback->Prepare([](auto &vNext, double &Delay) {
		vNext = {2};
		Delay = 0.25;
		return true;
	}));
	int Attempts = 0;
	const uint8_t *pNext = nullptr;
	const auto Upload = [&](const auto &vNext) {
		EXPECT_EQ(vNext, std::vector<uint8_t>{2});
		if(++Attempts == 1)
		{
			pNext = vNext.data();
			return false;
		}
		EXPECT_EQ(vNext.data(), pNext);
		return true;
	};
	EXPECT_FALSE(pPlayback->Present(10.125, vDisplayed, Upload));
	EXPECT_EQ(Attempts, 0);
	EXPECT_FALSE(pPlayback->Present(10.25, vDisplayed, Upload));
	EXPECT_EQ(vDisplayed, std::vector<uint8_t>{1});
	EXPECT_FALSE(pPlayback->CanDecode());
	ExpectBlockedDecoder(pPlayback, [&] { EXPECT_TRUE(pPlayback->Present(10.26, vDisplayed, Upload)); }, 0.25);
	EXPECT_EQ(Attempts, 2);
	EXPECT_EQ(vDisplayed.data(), pNext);
	EXPECT_TRUE(pPlayback->Prepare([&](auto &vNext, double &Delay) {
		EXPECT_EQ(vNext.data(), pOld);
		vNext = {3};
		Delay = 0.25;
		return true;
	}));
	// 上传推迟了 10ms，不应逐帧累积为播放漂移。
	EXPECT_TRUE(pPlayback->Present(10.5, vDisplayed, [](auto &) { return true; }));
	EXPECT_EQ(vDisplayed, std::vector<uint8_t>{3});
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
	std::vector<uint8_t> vDisplayed{4};
	const auto Upload = [](auto &) { return true; };
	Playback.SetPaused(true, 1.125);
	EXPECT_FALSE(Playback.Present(40.0, vDisplayed, Upload));
	Playback.SetPaused(false, 41.125);
	EXPECT_FALSE(Playback.Present(41.2, vDisplayed, Upload));
	EXPECT_TRUE(Playback.Present(41.25, vDisplayed, Upload));
	EXPECT_EQ(vDisplayed, std::vector<uint8_t>{7});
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
	std::vector<uint8_t> vDisplayed{5};
	EXPECT_FALSE(pPlayback->Present(30.0, vDisplayed, [](auto &) { return true; }));
	EXPECT_EQ(vDisplayed, std::vector<uint8_t>{5});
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
	std::vector<uint8_t> vDisplayed;
	EXPECT_FALSE(Playback.Present(1.0, vDisplayed, [](auto &) { return true; }));
	EXPECT_TRUE(vDisplayed.empty());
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
