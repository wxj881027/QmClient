#include <base/borrowed_allocator.h>

#include <engine/engine.h>
#include <engine/gfx/image_loader.h>
#include <engine/shared/jobs.h>
#include <engine/storage.h>

#include <game/client/components/qmclient/theme_catalog.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>
#include <test/support/job_wait.h>
#include <test/support/rejectable_allocation_resource.h>
#include <test/test.h>

#include <array>
#include <cstddef>
#include <memory>
#include <new>
#include <utility>
#include <vector>

namespace
{
	bool DecodePng(const void *pData, unsigned Size, const char *pName, CImageInfo &Image)
	{
		return CImageLoader::LoadPng(pData, Size, pName, Image);
	}
	class CThemeAdmissionEngine : public IEngine
	{
	public:
		bool m_Accept = true;
		bool m_Throw = false;
		int m_Attempts = 0;
		CJobPool *m_pPool = nullptr;
		std::weak_ptr<IJob> m_LastAttempt;
		std::vector<std::shared_ptr<IJob>> m_vAccepted;
		void Init() override {}
		void AddJob(std::shared_ptr<IJob> pJob) override { (void)TryAddJob(std::move(pJob)); }
		bool TryAddJob(std::shared_ptr<IJob> pJob) override
		{
			++m_Attempts;
			m_LastAttempt = pJob;
			if(m_Throw)
				throw std::bad_alloc();
			if(!m_Accept)
				return false;
			if(m_pPool != nullptr)
				return m_pPool->TryAdd(std::move(pJob));
			m_vAccepted.push_back(std::move(pJob));
			return true;
		}
		void ShutdownJobs() override {}
		void SetAdditionalLogger(std::shared_ptr<ILogger> &&) override {}
	};
	class QmThemeIconAdmission : public ::testing::Test
	{
	protected:
		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage;
		CThemeAdmissionEngine m_Engine;
		CTheme m_Theme{"theme", true, true};
		std::vector<std::shared_ptr<CQmThemeIconLoadJob>> m_vJobs;
		void SetUp() override
		{
			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			m_Theme.m_IconPath = "icon.png";
			std::array<uint8_t, 4> aPixel{23, 45, 67, 255};
			CImageInfo Image;
			Image.m_Width = Image.m_Height = 1;
			Image.m_Format = CImageInfo::FORMAT_RGBA;
			Image.m_pData = aPixel.data();
			ASSERT_TRUE(CImageLoader::SavePng(m_pStorage->OpenFile("icon.png", IOFLAG_WRITE, IStorage::TYPE_SAVE), "icon.png", Image));
		}
		bool Queue() { return TryQueueThemeIcon(m_Theme, m_vJobs, *m_pStorage, m_Engine, DecodePng); }
		void ExpectUnrequested()
		{
			EXPECT_FALSE(m_Theme.m_IconLoadRequested);
			EXPECT_FALSE(m_Theme.m_IconLoadFailed);
			EXPECT_TRUE(m_vJobs.empty());
		}
	};
}

TEST_F(QmThemeIconAdmission, RejectionReleasesCandidateAndRestoresRetryState)
{
	m_Engine.m_Accept = false;
	EXPECT_FALSE(Queue());
	ExpectUnrequested();
	EXPECT_TRUE(m_Engine.m_LastAttempt.expired());
	m_Engine.m_Accept = true;
	ASSERT_TRUE(Queue());
	EXPECT_TRUE(m_Theme.m_IconLoadRequested);
	EXPECT_EQ(m_vJobs.size(), 1u);
	EXPECT_EQ(m_Engine.m_Attempts, 2);
}

TEST_F(QmThemeIconAdmission, AdmissionAllocationExceptionRollsBackTrackingAndCanRetry)
{
	m_Engine.m_Throw = true;
	EXPECT_FALSE(Queue());
	ExpectUnrequested();
	EXPECT_TRUE(m_Engine.m_LastAttempt.expired());
	m_Engine.m_Throw = false;
	ASSERT_TRUE(Queue());
	EXPECT_TRUE(m_Theme.m_IconLoadRequested);
	EXPECT_EQ(m_vJobs.size(), 1u);
	EXPECT_EQ(m_Engine.m_Attempts, 2);
}

TEST_F(QmThemeIconAdmission, TrackingAllocationFailureDoesNotSubmitAndSameContainerRecovers)
{
	CRejectableAllocationResource Memory;
	Memory.m_Reject = true;
	std::vector<std::shared_ptr<CQmThemeIconLoadJob>, CBorrowedAllocator<std::shared_ptr<CQmThemeIconLoadJob>>> Jobs(&Memory);
	EXPECT_FALSE(TryQueueThemeIcon(m_Theme, Jobs, *m_pStorage, m_Engine, DecodePng));
	EXPECT_TRUE(Jobs.empty());
	EXPECT_FALSE(m_Theme.m_IconLoadRequested);
	EXPECT_EQ(m_Engine.m_Attempts, 0);
	Memory.m_Reject = false;
	ASSERT_TRUE(TryQueueThemeIcon(m_Theme, Jobs, *m_pStorage, m_Engine, DecodePng));
	EXPECT_EQ(Jobs.size(), 1u);
	EXPECT_TRUE(m_Theme.m_IconLoadRequested);
	EXPECT_EQ(m_Engine.m_Attempts, 1);
}

TEST_F(QmThemeIconAdmission, AcceptedRequestIsNotSubmittedTwice)
{
	ASSERT_TRUE(Queue());
	EXPECT_FALSE(Queue());
	EXPECT_EQ(m_Engine.m_Attempts, 1);
	EXPECT_EQ(m_vJobs.size(), 1u);
}

TEST_F(QmThemeIconAdmission, MissingFileIsCheckedByWorkerAndKeepsFailureTerminal)
{
	m_Theme.m_IconPath = "missing.png";
	std::vector<CTheme> Themes{m_Theme};
	CQmThemeIconQueue Icons;
	CIconBenchmarkGraphics Graphics;
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	m_Engine.m_pPool = &Pool;
	Icons.QueueNext(Themes, *m_pStorage, m_Engine, DecodePng);
	ASSERT_TRUE(Themes[0].m_IconLoadRequested);
	const auto pJob = m_Engine.m_LastAttempt.lock();
	ASSERT_NE(pJob, nullptr);
	ASSERT_TRUE(WaitForJobFinished(*pJob));
	Icons.Poll(Themes, Graphics);
	EXPECT_TRUE(Themes[0].m_IconLoadFailed);
	EXPECT_FALSE(Themes[0].m_IconLoadRequested);
	EXPECT_FALSE(Themes[0].m_IconTexture.IsValid());
	Icons.QueueNext(Themes, *m_pStorage, m_Engine, DecodePng);
	EXPECT_EQ(m_Engine.m_Attempts, 1);
	EXPECT_TRUE(Icons.Idle(Themes));
}

TEST_F(QmThemeIconAdmission, EmptyIconPathStaysUnrequestedWithoutBeingMarkedFailed)
{
	m_Theme.m_IconPath.clear();
	EXPECT_FALSE(Queue());
	ExpectUnrequested();
	EXPECT_EQ(m_Engine.m_Attempts, 0);
}

TEST_F(QmThemeIconAdmission, ExplicitPathOverrideLoadsCacheInsteadOfMissingCover)
{
	m_Theme.m_FileType = EThemeFileType::MAP;
	m_Theme.m_IconPath = "missing.png";
	std::array<uint8_t, 4> aPixel{99, 88, 77, 255};
	CImageInfo Image;
	Image.m_Width = Image.m_Height = 1;
	Image.m_Format = CImageInfo::FORMAT_RGBA;
	Image.m_pData = aPixel.data();
	ASSERT_TRUE(CImageLoader::SavePng(m_pStorage->OpenFile("cache.png", IOFLAG_WRITE, IStorage::TYPE_SAVE), "cache.png", Image));
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	m_Engine.m_pPool = &Pool;
	ASSERT_TRUE(TryQueueThemeIcon(m_Theme, m_vJobs, *m_pStorage, m_Engine, DecodePng, "cache.png"));
	ASSERT_EQ(m_vJobs.size(), 1u);
	ASSERT_TRUE(WaitForJobDone(*m_vJobs[0]));
	auto Result = m_vJobs[0]->TakeResult();
	EXPECT_TRUE(Result.m_Success);
	ASSERT_NE(Result.m_Image.m_pData, nullptr);
	EXPECT_EQ(Result.m_Image.m_pData[0], 99);
	Pool.Shutdown();
	m_Engine.m_pPool = nullptr;
}

TEST_F(QmThemeIconAdmission, ClosedNativePoolRejectsAndReopenedPoolDecodesRetry)
{
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	Pool.Shutdown();
	m_Engine.m_pPool = &Pool;
	EXPECT_FALSE(Queue());
	ExpectUnrequested();
	EXPECT_TRUE(m_Engine.m_LastAttempt.expired());
	ASSERT_TRUE(Pool.TryInit(1));
	ASSERT_TRUE(Queue());
	ASSERT_EQ(m_vJobs.size(), 1u);
	ASSERT_TRUE(WaitForJobDone(*m_vJobs[0]));
	EXPECT_TRUE(m_vJobs[0]->IsCompleted());
	auto Result = m_vJobs[0]->TakeResult();
	EXPECT_TRUE(Result.m_Success);
	ASSERT_NE(Result.m_Image.m_pData, nullptr);
	EXPECT_EQ(Result.m_Image.m_pData[0], 23);
	Pool.Shutdown();
	m_Engine.m_pPool = nullptr;
}

TEST_F(QmThemeIconAdmission, BoundedQueueCancelsOnlyRemovedOrReplacedSourcesOnRescan)
{
	std::vector<CTheme> Themes;
	for(size_t i = 0; i < CQmThemeIconQueue::MAX_JOBS * 2; ++i)
	{
		const auto Name = std::to_string(i);
		auto &Theme = Themes.emplace_back(Name.c_str(), true, true);
		Theme.m_SelectionName = Name;
		Theme.m_IconPath = Name + ".png";
	}
	CQmThemeIconQueue Icons;
	m_Engine.m_Accept = false;
	Icons.QueueNext(Themes, *m_pStorage, m_Engine, DecodePng);
	EXPECT_FALSE(Themes[0].m_IconLoadRequested);
	m_Engine.m_Accept = true;
	for(size_t i = 0; i < Themes.size(); ++i)
		Icons.QueueNext(Themes, *m_pStorage, m_Engine, DecodePng);
	ASSERT_EQ(m_Engine.m_vAccepted.size(), CQmThemeIconQueue::MAX_JOBS);
	ASSERT_TRUE(Themes[0].m_IconLoadRequested);
	// 原行 0 被移除，原行 1 换图，原行 2 只是移动到新位置。
	Themes.erase(Themes.begin());
	Themes[0].m_IconPath = "changed.png";
	Icons.Rebind(Themes);
	EXPECT_EQ(m_Engine.m_vAccepted[0]->State(), IJob::STATE_ABORTED);
	EXPECT_EQ(m_Engine.m_vAccepted[1]->State(), IJob::STATE_ABORTED);
	EXPECT_EQ(m_Engine.m_vAccepted[2]->State(), IJob::STATE_QUEUED);
	EXPECT_FALSE(Themes[0].m_IconLoadRequested);
	EXPECT_TRUE(Themes[1].m_IconLoadRequested);
	Icons.QueueNext(Themes, *m_pStorage, m_Engine, DecodePng);
	EXPECT_TRUE(Themes[0].m_IconLoadRequested);
	Icons.Reset();
	for(const auto &pJob : m_Engine.m_vAccepted)
		EXPECT_EQ(pJob->State(), IJob::STATE_ABORTED);
}

TEST_F(QmThemeIconAdmission, CompletedIconFollowsTheSameEntryAfterReorder)
{
	m_Theme.m_SelectionName = "original";
	std::vector<CTheme> Themes{m_Theme};
	CQmThemeIconQueue Icons;
	CIconBenchmarkGraphics Graphics;
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	m_Engine.m_pPool = &Pool;
	Icons.QueueNext(Themes, *m_pStorage, m_Engine, DecodePng);
	const auto pJob = m_Engine.m_LastAttempt.lock();
	ASSERT_NE(pJob, nullptr);
	ASSERT_TRUE(WaitForJobFinished(*pJob));
	Themes.insert(Themes.begin(), CTheme("different", false, false));
	Icons.Rebind(Themes);
	Icons.Poll(Themes, Graphics);
	EXPECT_FALSE(Themes[0].m_IconTexture.IsValid());
	EXPECT_TRUE(Themes[1].m_IconTexture.IsValid());
	EXPECT_FALSE(Themes[1].m_IconLoadRequested);
	Icons.QueueNext(Themes, *m_pStorage, m_Engine, DecodePng);
	EXPECT_TRUE(Icons.Idle(Themes));
	EXPECT_EQ(m_Engine.m_Attempts, 1);
}

TEST_F(QmThemeIconAdmission, TemporaryUploadRejectionRetainsPixelsWithoutAnotherRead)
{
	class CDelayedUpload final : public CIconBenchmarkGraphics
	{
	public:
		bool m_Ready = false;
		bool TryLoadTextureRawMoveOwned(CImageInfo &Image, int Flags, const char *pName, SGraphicsUploadRelease &Release, CTextureHandle &Texture) override
		{
			return m_Ready && CIconBenchmarkGraphics::TryLoadTextureRawMoveOwned(Image, Flags, pName, Release, Texture);
		}
		CTextureHandle LoadTextureRaw(const CImageInfo &, int, const char *) override { return {}; }
	} Graphics;
	std::vector<CTheme> Themes{m_Theme};
	CQmThemeIconQueue Icons;
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	m_Engine.m_pPool = &Pool;
	Icons.QueueNext(Themes, *m_pStorage, m_Engine, DecodePng);
	const auto pJob = m_Engine.m_LastAttempt.lock();
	ASSERT_NE(pJob, nullptr);
	ASSERT_TRUE(WaitForJobFinished(*pJob));
	Icons.Poll(Themes, Graphics);
	EXPECT_TRUE(Themes[0].m_IconLoadRequested);
	EXPECT_FALSE(Themes[0].m_IconTexture.IsValid());
	ASSERT_TRUE(m_pStorage->RemoveFile("icon.png", IStorage::TYPE_SAVE));
	Icons.QueueNext(Themes, *m_pStorage, m_Engine, DecodePng);
	Graphics.m_Ready = true;
	Icons.Poll(Themes, Graphics);
	EXPECT_TRUE(Themes[0].m_IconTexture.IsValid());
	EXPECT_FALSE(Themes[0].m_IconLoadRequested);
	EXPECT_TRUE(Icons.Idle(Themes));
	EXPECT_EQ(m_Engine.m_Attempts, 1);
}
