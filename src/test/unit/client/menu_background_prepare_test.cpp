#include <game/client/components/background.h>
#include <game/client/components/qmclient/menu_background_prepare.h>

#include <gtest/gtest.h>

#include <chrono>
#include <future>
#include <memory>
#include <new>
#include <thread>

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
	void ExpectPausedDecoder(const std::shared_ptr<CBackgroundVideoPlayback> &pPlayback, FWake Wake, double ExpectedInterval)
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
	ExpectPausedDecoder(pPlayback, Resume, 1.0 / 30.0);
}

TEST(MenuBackgroundVideo, StopWakesPausedDecoderAndReplacementThemeRemainsPaused)
{
	auto pPlayback = std::make_shared<CBackgroundVideoPlayback>();
	pPlayback->SetPaused(true);
	pPlayback->Start(1.0 / 60.0);
	ExpectPausedDecoder(pPlayback, [&] { pPlayback->Stop(); }, 0.0);
	pPlayback->Start(1.0 / 24.0);
	ExpectPausedDecoder(pPlayback, [&] { pPlayback->SetPaused(false); }, 1.0 / 24.0);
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
