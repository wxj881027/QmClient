// 下载会话与真实作业池、隔离存储协作；fake 只替换 HTTP 传输和图片解码边界。
#include <base/borrowed_allocator.h>
#include <base/system.h>

#include <engine/storage.h>

#include <game/client/components/qmclient/skin_download_session.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <chrono>
#include <cstdlib>
#include <functional>
#include <future>
#include <new>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace
{
	class CTrackingMemory : public IAllocationResource
	{
		void *Allocate(size_t Bytes, size_t Alignment) override
		{
			if(m_Fail)
				throw std::bad_alloc();
			return IAllocationResource::AllocateDefault(Bytes, Alignment);
		}
		void Deallocate(void *pData, size_t Bytes, size_t Alignment) noexcept override { IAllocationResource::DeallocateDefault(pData, Bytes, Alignment); }

	public:
		bool m_Fail = false;
	};
	class CTestSkinDataJob : public IQmSkinDataJob
	{
		bool m_SourceValid;
		std::optional<time_t> m_Modified;
		bool m_Valid = false;
		void Run() override { m_Valid = m_SourceValid; }

	public:
		explicit CTestSkinDataJob(bool Valid, std::optional<time_t> Modified = std::nullopt, EPriority Priority = EPriority::NORMAL) :
			IQmSkinDataJob(Priority), m_SourceValid(Valid), m_Modified(Modified) { Abortable(true); }
		bool HasData() const override { return m_Valid; }
		std::optional<time_t> CacheModified() const override { return m_Modified; }
	};

	class CTestSkinRequest : public IHttpRequest
	{
	public:
		std::thread::id m_CommitThread;
		std::promise<void> m_RenameStarted;
		std::future<void> m_AllowRename;
		int RenameResponseFile(bool AllowDestinationRemoval) override
		{
			m_CommitThread = std::this_thread::get_id();
			if(m_AllowRename.valid())
			{
				m_RenameStarted.set_value();
				if(m_AllowRename.wait_for(std::chrono::seconds(5)) != std::future_status::ready)
					return -1;
			}
			return IHttpRequest::RenameResponseFile(AllowDestinationRemoval);
		}

		CTestSkinRequest(const char *pUrl, IStorage *pStorage, bool Unconditional) :
			IHttpRequest(pUrl)
		{
			WriteToFileAndMemory(pStorage, "downloadedskins/test.png", IStorage::TYPE_SAVE);
			m_IfModifiedSince = Unconditional ? -1 : 1;
			m_State = EHttpState::RUNNING;
		}
		void Header(const char *) override {}
		void Finish(int Status, const char *pBody = "new-valid-image")
		{
			m_StatusCode = Status;
			m_ResponseLength = str_length(pBody);
			m_pBuffer = static_cast<unsigned char *>(malloc(m_ResponseLength));
			mem_copy(m_pBuffer, pBody, m_ResponseLength);
			IOHANDLE File = io_open(m_aDestAbsoluteTmp, IOFLAG_WRITE);
			ASSERT_NE(File, nullptr);
			io_write(File, pBody, m_ResponseLength);
			io_close(File);
			m_State = EHttpState::DONE;
		}
		void Fail() { m_State = EHttpState::ERROR; }
		bool Unconditional() const { return m_IfModifiedSince < 0; }
		HTTPLOG LogSetting() const { return m_LogProgress; }
		const CTimeout &TimeoutSetting() const { return m_Timeout; }
		const char *TemporaryPath() const { return m_aDestAbsoluteTmp; }
	};
	class CTestSkinHttp : public IHttp
	{
	public:
		std::vector<std::shared_ptr<CTestSkinRequest>> m_vRequests;
		bool m_ThrowBeforeAccept = false;
		std::shared_ptr<CTestSkinRequest> m_pRejected;
		void Run(std::shared_ptr<IHttpRequest> pRequest) override
		{
			if(m_ThrowBeforeAccept)
			{
				m_pRejected = std::static_pointer_cast<CTestSkinRequest>(pRequest);
				throw std::bad_alloc();
			}
			m_vRequests.push_back(std::static_pointer_cast<CTestSkinRequest>(pRequest));
		}
		bool HasIpresolveBug() const override { return false; }
	};

	class QmSkinDownloadSession : public ::testing::Test
	{
	protected:
		using EResult = CQmSkinDownloadSession::EResult;
		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage;
		CJobPool m_Pool;
		CTestSkinHttp m_Http;
		CQmSkinCacheWrites m_CacheWrites;
		std::vector<std::shared_ptr<IJob>> m_vJobs;
		bool m_DecodeValid = true;
		bool m_DecodeThrows = false;
		std::optional<time_t> m_CacheModified;
		std::optional<time_t> m_VerifiedModified;
		int m_RequestCalls = 0, m_RequestThrowAt = 0;
		int m_SubmitCalls = 0, m_SubmitThrowAt = 0;
		bool m_HoldSubmission = false;
		std::shared_ptr<IJob> m_pLastSubmitted;
		bool m_PoolStopped = false;
		void SetUp() override
		{
			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			ASSERT_TRUE(m_pStorage->CreateFolder("downloadedskins", IStorage::TYPE_SAVE));
			m_Pool.Init(1);
		}
		void StopPool()
		{
			if(!m_PoolStopped)
			{
				m_Pool.Shutdown();
				m_PoolStopped = true;
			}
		}
		void TearDown() override { StopPool(); }
		void WaitJobs()
		{
			const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
			for(const auto &pJob : m_vJobs)
			{
				while(!pJob->Done() && std::chrono::steady_clock::now() < Deadline)
					std::this_thread::yield();
				ASSERT_TRUE(pJob->Done());
			}
		}
		std::unique_ptr<CQmSkinDownloadSession> Create(bool CacheValid, bool Community = true, bool SameUrl = false, bool DdStats = false, std::string CacheUrl = "https://official.test/test.png")
		{
			std::vector<CQmSkinDownloadSession::SSource> vSources{{"https://official.test/test.png", ESkinSource::OFFICIAL}};
			if(Community)
				vSources.push_back({SameUrl ? "https://official.test/test.png" : "https://community.test/test.png", ESkinSource::COMMUNITY});
			if(DdStats)
				vSources.push_back({"https://ddstats.test/test.png", ESkinSource::DDSTATS});
			auto Request = [this](const char *pUrl, bool Unconditional) {
				if(++m_RequestCalls == m_RequestThrowAt)
					throw std::bad_alloc();
				return std::make_shared<CTestSkinRequest>(pUrl, m_pStorage.get(), Unconditional);
			};
			auto Decode = [this](std::shared_ptr<IHttpRequest>, IJob::EPriority Priority) {
				if(m_DecodeThrows)
					throw std::bad_alloc();
				return std::make_shared<CTestSkinDataJob>(m_DecodeValid, std::nullopt, Priority);
			};
			auto Submit = [this](std::shared_ptr<IJob> pJob) {
				m_pLastSubmitted = pJob;
				if(++m_SubmitCalls == m_SubmitThrowAt)
					throw std::bad_alloc();
				if(m_HoldSubmission)
					return true;
				m_vJobs.push_back(pJob);
				return m_Pool.TryAdd(std::move(pJob));
			};
			return std::make_unique<CQmSkinDownloadSession>(m_Http, m_CacheWrites, std::move(vSources),
				std::make_shared<CTestSkinDataJob>(CacheValid, m_CacheModified),
				std::move(Request), std::move(Decode), std::move(Submit), std::move(CacheUrl), m_VerifiedModified, m_pStorage.get());
		}
		void WriteCache(const char *pBody)
		{
			IOHANDLE File = m_pStorage->OpenFile("downloadedskins/test.png", IOFLAG_WRITE, IStorage::TYPE_SAVE);
			ASSERT_NE(File, nullptr);
			io_write(File, pBody, str_length(pBody));
			io_close(File);
		}
		std::string ReadCache()
		{
			char *pData = m_pStorage->ReadFileStr("downloadedskins/test.png", IStorage::TYPE_SAVE);
			if(!pData)
				return {};
			std::string Data(pData);
			free(pData);
			return Data;
		}
		void BeginWithoutCache(CQmSkinDownloadSession &Session)
		{
			WaitJobs();
			ASSERT_EQ(Session.Poll(), EResult::WAITING);
			ASSERT_EQ(m_Http.m_vRequests.size(), 1u);
		}
		void CommitDecodedImage(CQmSkinDownloadSession &Session)
		{
			ASSERT_EQ(Session.Poll(), EResult::WAITING);
			EXPECT_FALSE(Session.DownloadedSource().has_value());
			EXPECT_TRUE(Session.DownloadedUrl().empty());
			EXPECT_EQ(Session.TakeReadyJob(), nullptr);
			WaitJobs();
		}
	};
}

TEST_F(QmSkinDownloadSession, ValidCacheIsReadyBeforeNetworkCompletes)
{
	auto pSession = Create(true);
	WaitJobs();
	EXPECT_EQ(pSession->Poll(), EResult::READY);
	ASSERT_EQ(m_Http.m_vRequests.size(), 1u);
	EXPECT_FALSE(m_Http.m_vRequests[0]->Done());
	auto pReady = pSession->TakeReadyJob();
	ASSERT_NE(pReady, nullptr);
	EXPECT_TRUE(pReady->HasData());
	EXPECT_EQ(pSession->Poll(), EResult::WAITING);
	EXPECT_EQ(pSession->TakeReadyJob(), nullptr);
}

TEST_F(QmSkinDownloadSession, ChangedFileTimeRejectsPreviouslyVerifiedUrlAndUnexpectedNotModified)
{
	m_CacheModified = 51;
	m_VerifiedModified = 50;
	auto pSession = Create(true);
	WaitJobs();
	ASSERT_EQ(pSession->Poll(), EResult::READY);
	ASSERT_NE(pSession->TakeReadyJob(), nullptr);
	ASSERT_EQ(m_Http.m_vRequests.size(), 1u);
	EXPECT_TRUE(m_Http.m_vRequests.front()->Unconditional());
	m_Http.m_vRequests.front()->Finish(304);
	EXPECT_EQ(pSession->Poll(), EResult::WAITING);
	ASSERT_EQ(m_Http.m_vRequests.size(), 2u);
	EXPECT_TRUE(m_Http.m_vRequests.back()->Unconditional());
	EXPECT_FALSE(pSession->DownloadedSource().has_value());
}

TEST_F(QmSkinDownloadSession, MatchingVerifiedFileTimeStillAllowsConditionalRequest)
{
	WriteCache("verified");
	m_CacheModified = 50;
	m_VerifiedModified = 50;
	auto pSession = Create(true);
	WaitJobs();
	ASSERT_EQ(pSession->Poll(), EResult::READY);
	ASSERT_NE(pSession->TakeReadyJob(), nullptr);
	ASSERT_EQ(m_Http.m_vRequests.size(), 1u);
	EXPECT_FALSE(m_Http.m_vRequests.front()->Unconditional());
	m_Http.m_vRequests.front()->Finish(304);
	EXPECT_EQ(pSession->Poll(), EResult::DONE);
	EXPECT_EQ(pSession->DownloadedSource(), ESkinSource::OFFICIAL);
	EXPECT_EQ(ReadCache(), "verified");
}

TEST_F(QmSkinDownloadSession, PendingNetworkDoesNotOccupySingleWorker)
{
	auto pSession = Create(false);
	BeginWithoutCache(*pSession);
	auto pOther = std::make_shared<CTestSkinDataJob>(true);
	m_vJobs.push_back(pOther);
	m_Pool.Add(pOther);
	WaitJobs();
	EXPECT_TRUE(pOther->HasData());
	EXPECT_FALSE(m_Http.m_vRequests[0]->Done());
}

TEST_F(QmSkinDownloadSession, OfficialNotFoundFallsBackToEnabledCommunity)
{
	auto pSession = Create(false);
	BeginWithoutCache(*pSession);
	m_Http.m_vRequests[0]->Finish(404);
	EXPECT_EQ(pSession->Poll(), EResult::WAITING);
	ASSERT_EQ(m_Http.m_vRequests.size(), 2u);
	EXPECT_STREQ(m_Http.m_vRequests[1]->Url(), "https://community.test/test.png");
	EXPECT_TRUE(m_Http.m_vRequests[1]->Unconditional());
	m_Http.m_vRequests[1]->Finish(200);
	EXPECT_EQ(pSession->Poll(), EResult::WAITING);
	WaitJobs();
	CommitDecodedImage(*pSession);
	EXPECT_EQ(pSession->Poll(), EResult::READY);
	ASSERT_TRUE(pSession->DownloadedSource().has_value());
	EXPECT_EQ(pSession->DownloadedSource().value(), ESkinSource::COMMUNITY);
	time_t Created = 0, Modified = 0;
	ASSERT_TRUE(m_pStorage->RetrieveTimes("downloadedskins/test.png", IStorage::TYPE_SAVE, &Created, &Modified));
	EXPECT_EQ(pSession->DownloadedModified(), Modified);
	EXPECT_NE(pSession->TakeReadyJob(), nullptr);
	EXPECT_EQ(pSession->Poll(), EResult::DONE);
	EXPECT_EQ(ReadCache(), "new-valid-image");
}

TEST_F(QmSkinDownloadSession, FallsBackToDdStatsAfterApprovedSources)
{
	auto pSession = Create(false, true, false, true);
	BeginWithoutCache(*pSession);
	m_Http.m_vRequests[0]->Finish(404);
	ASSERT_EQ(pSession->Poll(), EResult::WAITING);
	ASSERT_EQ(m_Http.m_vRequests.size(), 2u);
	m_Http.m_vRequests[1]->Finish(404);
	ASSERT_EQ(pSession->Poll(), EResult::WAITING);
	ASSERT_EQ(m_Http.m_vRequests.size(), 3u);
	EXPECT_STREQ(m_Http.m_vRequests[2]->Url(), "https://ddstats.test/test.png");
	EXPECT_TRUE(m_Http.m_vRequests[2]->Unconditional());
	m_Http.m_vRequests[2]->Finish(200);
	ASSERT_EQ(pSession->Poll(), EResult::WAITING);
	WaitJobs();
	CommitDecodedImage(*pSession);
	ASSERT_EQ(pSession->Poll(), EResult::READY);
	ASSERT_TRUE(pSession->DownloadedSource().has_value());
	EXPECT_EQ(pSession->DownloadedSource().value(), ESkinSource::DDSTATS);
	EXPECT_NE(pSession->TakeReadyJob(), nullptr);
	EXPECT_EQ(pSession->Poll(), EResult::DONE);
}

TEST_F(QmSkinDownloadSession, DdStatsDisabledStopsAfterApprovedSources)
{
	auto pSession = Create(false, true, false, false);
	BeginWithoutCache(*pSession);
	m_Http.m_vRequests[0]->Finish(404);
	ASSERT_EQ(pSession->Poll(), EResult::WAITING);
	ASSERT_EQ(m_Http.m_vRequests.size(), 2u);
	m_Http.m_vRequests[1]->Finish(404);
	EXPECT_EQ(pSession->Poll(), EResult::NOT_FOUND);
	EXPECT_EQ(m_Http.m_vRequests.size(), 2u);
	EXPECT_FALSE(pSession->DownloadedSource().has_value());
}

TEST_F(QmSkinDownloadSession, CommunityDisabledDoesNotFallBack)
{
	auto pSession = Create(false, false);
	BeginWithoutCache(*pSession);
	m_Http.m_vRequests[0]->Finish(404);
	EXPECT_EQ(pSession->Poll(), EResult::NOT_FOUND);
	EXPECT_EQ(m_Http.m_vRequests.size(), 1u);
}

TEST_F(QmSkinDownloadSession, IdenticalUrlsDoNotDuplicateRequest)
{
	auto pSession = Create(false, true, true);
	BeginWithoutCache(*pSession);
	m_Http.m_vRequests[0]->Finish(404);
	EXPECT_EQ(pSession->Poll(), EResult::NOT_FOUND);
	EXPECT_EQ(m_Http.m_vRequests.size(), 1u);
}

TEST_F(QmSkinDownloadSession, BothSourcesNotFoundEndsWithoutRetryLoop)
{
	auto pSession = Create(false);
	BeginWithoutCache(*pSession);
	m_Http.m_vRequests[0]->Finish(404);
	ASSERT_EQ(pSession->Poll(), EResult::WAITING);
	ASSERT_EQ(m_Http.m_vRequests.size(), 2u);
	m_Http.m_vRequests[1]->Finish(404);
	EXPECT_EQ(pSession->Poll(), EResult::NOT_FOUND);
	EXPECT_EQ(pSession->Poll(), EResult::NOT_FOUND);
	EXPECT_EQ(m_Http.m_vRequests.size(), 2u);
}

TEST_F(QmSkinDownloadSession, ServerFailureDoesNotChangeSource)
{
	auto pSession = Create(false);
	BeginWithoutCache(*pSession);
	m_Http.m_vRequests[0]->Finish(503);
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
	EXPECT_EQ(m_Http.m_vRequests.size(), 1u);
}

TEST_F(QmSkinDownloadSession, NetworkFailureWithoutCacheEndsInError)
{
	auto pSession = Create(false);
	BeginWithoutCache(*pSession);
	m_Http.m_vRequests[0]->Fail();
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
	EXPECT_EQ(m_Http.m_vRequests.size(), 1u);
}

TEST_F(QmSkinDownloadSession, NetworkFailureKeepsDeliveredCache)
{
	WriteCache("old-valid-image");
	auto pSession = Create(true);
	WaitJobs();
	ASSERT_EQ(pSession->Poll(), EResult::READY);
	auto pReady = pSession->TakeReadyJob();
	m_Http.m_vRequests[0]->Fail();
	EXPECT_EQ(pSession->Poll(), EResult::DONE);
	EXPECT_TRUE(pReady->HasData());
	EXPECT_EQ(ReadCache(), "old-valid-image");
}

TEST_F(QmSkinDownloadSession, NotModifiedKeepsValidCacheWithoutDecode)
{
	WriteCache("old-valid-image");
	auto pSession = Create(true);
	WaitJobs();
	ASSERT_EQ(pSession->Poll(), EResult::READY);
	pSession->TakeReadyJob();
	m_Http.m_vRequests[0]->Finish(304);
	EXPECT_EQ(pSession->Poll(), EResult::DONE);
	EXPECT_EQ(m_vJobs.size(), 1u);
	EXPECT_EQ(ReadCache(), "old-valid-image");
}

TEST_F(QmSkinDownloadSession, NotModifiedWithInvalidCacheRetriesUnconditionally)
{
	auto pSession = Create(false);
	BeginWithoutCache(*pSession);
	m_Http.m_vRequests[0]->Finish(304);
	EXPECT_EQ(pSession->Poll(), EResult::WAITING);
	ASSERT_EQ(m_Http.m_vRequests.size(), 2u);
	EXPECT_TRUE(m_Http.m_vRequests[1]->Unconditional());
	m_Http.m_vRequests[1]->Finish(304);
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
	EXPECT_EQ(m_Http.m_vRequests.size(), 2u);
}

TEST_F(QmSkinDownloadSession, CacheFromDifferentUrlIsNotAttributedToAnUnexpectedNotModifiedResponse)
{
	WriteCache("old-valid-image");
	auto pSession = Create(true, true, false, false, "https://community.test/test.png");
	WaitJobs();
	ASSERT_EQ(pSession->Poll(), EResult::READY);
	pSession->TakeReadyJob();
	ASSERT_EQ(m_Http.m_vRequests.size(), 1u);
	EXPECT_TRUE(m_Http.m_vRequests.front()->Unconditional());
	m_Http.m_vRequests.front()->Finish(304);
	ASSERT_EQ(pSession->Poll(), EResult::WAITING);
	ASSERT_EQ(m_Http.m_vRequests.size(), 2u);
	m_Http.m_vRequests.back()->Finish(304);
	EXPECT_EQ(pSession->Poll(), EResult::DONE);
	EXPECT_FALSE(pSession->DownloadedSource().has_value());
	EXPECT_EQ(ReadCache(), "old-valid-image");
}

TEST_F(QmSkinDownloadSession, InvalidDownloadedImageDoesNotOverwriteValidCache)
{
	WriteCache("old-valid-image");
	m_DecodeValid = false;
	auto pSession = Create(true);
	WaitJobs();
	ASSERT_EQ(pSession->Poll(), EResult::READY);
	pSession->TakeReadyJob();
	m_Http.m_vRequests[0]->Finish(200, "broken-image");
	ASSERT_EQ(pSession->Poll(), EResult::WAITING);
	WaitJobs();
	EXPECT_EQ(pSession->Poll(), EResult::DONE);
	EXPECT_EQ(pSession->TakeReadyJob(), nullptr);
	EXPECT_EQ(ReadCache(), "old-valid-image");
}

TEST_F(QmSkinDownloadSession, InvalidDownloadedImageWithoutCacheEndsInError)
{
	m_DecodeValid = false;
	auto pSession = Create(false);
	BeginWithoutCache(*pSession);
	m_Http.m_vRequests[0]->Finish(200, "broken-image");
	ASSERT_EQ(pSession->Poll(), EResult::WAITING);
	WaitJobs();
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
	EXPECT_EQ(ReadCache(), "");
}

TEST_F(QmSkinDownloadSession, ValidUpdateIsDeliveredAfterValidation)
{
	WriteCache("old-valid-image");
	auto pSession = Create(true);
	WaitJobs();
	ASSERT_EQ(pSession->Poll(), EResult::READY);
	pSession->TakeReadyJob();
	m_Http.m_vRequests[0]->Finish(200);
	ASSERT_EQ(pSession->Poll(), EResult::WAITING);
	EXPECT_EQ(ReadCache(), "old-valid-image");
	WaitJobs();
	CommitDecodedImage(*pSession);
	EXPECT_EQ(pSession->Poll(), EResult::READY);
	EXPECT_NE(m_Http.m_vRequests[0]->m_CommitThread, std::thread::id{});
	EXPECT_NE(m_Http.m_vRequests[0]->m_CommitThread, std::this_thread::get_id());
	EXPECT_EQ(ReadCache(), "new-valid-image");
	EXPECT_NE(pSession->TakeReadyJob(), nullptr);
	EXPECT_EQ(pSession->Poll(), EResult::DONE);
}

TEST_F(QmSkinDownloadSession, FailedCacheCommitDoesNotPublishCandidateOrSource)
{
	WriteCache("old-valid-image");
	auto pSession = Create(true);
	WaitJobs();
	ASSERT_EQ(pSession->Poll(), EResult::READY);
	ASSERT_NE(pSession->TakeReadyJob(), nullptr);
	m_Http.m_vRequests[0]->Finish(200);
	ASSERT_EQ(pSession->Poll(), EResult::WAITING);
	WaitJobs();
	ASSERT_EQ(fs_remove(m_Http.m_vRequests[0]->TemporaryPath()), 0);
	CommitDecodedImage(*pSession);
	EXPECT_EQ(pSession->Poll(), EResult::DONE);
	EXPECT_EQ(pSession->TakeReadyJob(), nullptr);
	EXPECT_FALSE(pSession->DownloadedSource().has_value());
	EXPECT_TRUE(pSession->DownloadedUrl().empty());
	EXPECT_FALSE(m_CacheWrites.IsBusy("downloadedskins/test.png"));
	EXPECT_EQ(ReadCache(), "old-valid-image");
}

TEST_F(QmSkinDownloadSession, RepeatedPollDoesNotResubmitDecode)
{
	auto pSession = Create(false);
	BeginWithoutCache(*pSession);
	m_Http.m_vRequests[0]->Finish(200);
	ASSERT_EQ(pSession->Poll(), EResult::WAITING);
	WaitJobs();
	CommitDecodedImage(*pSession);
	EXPECT_EQ(pSession->Poll(), EResult::READY);
	EXPECT_EQ(pSession->Poll(), EResult::READY);
	EXPECT_EQ(m_vJobs.size(), 3u);
	pSession->TakeReadyJob();
	EXPECT_EQ(pSession->Poll(), EResult::DONE);
}

TEST_F(QmSkinDownloadSession, CancelQueuedCommitPreventsOldSessionReplacingNewImage)
{
	WriteCache("previous-image");
	auto pOld = Create(false);
	BeginWithoutCache(*pOld);
	m_Http.m_vRequests[0]->Finish(200, "obsolete-image");
	ASSERT_EQ(pOld->Poll(), EResult::WAITING);
	WaitJobs();
	m_HoldSubmission = true;
	ASSERT_EQ(pOld->Poll(), EResult::WAITING);
	auto pQueued = m_pLastSubmitted;
	ASSERT_NE(pQueued, nullptr);
	EXPECT_EQ(pOld->Poll(), EResult::WAITING);
	EXPECT_EQ(m_SubmitCalls, 3);
	EXPECT_EQ(ReadCache(), "previous-image");
	pOld->Cancel();
	pOld->Cancel();
	EXPECT_EQ(pOld->Poll(), EResult::DONE);
	EXPECT_FALSE(m_CacheWrites.IsBusy("downloadedskins/test.png"));
	EXPECT_FALSE(fs_is_file(m_Http.m_vRequests[0]->TemporaryPath()));
	EXPECT_EQ(ReadCache(), "previous-image");
	m_HoldSubmission = false;
	auto pNew = Create(false);
	WaitJobs();
	ASSERT_EQ(pNew->Poll(), EResult::WAITING);
	ASSERT_EQ(m_Http.m_vRequests.size(), 2u);
	m_Http.m_vRequests[1]->Finish(200, "newer-image");
	ASSERT_EQ(pNew->Poll(), EResult::WAITING);
	WaitJobs();
	CommitDecodedImage(*pNew);
	ASSERT_EQ(pNew->Poll(), EResult::READY);
	m_Pool.Add(pQueued);
	StopPool();
	EXPECT_EQ(ReadCache(), "newer-image");
	EXPECT_EQ(pOld->TakeReadyJob(), nullptr);
}

TEST_F(QmSkinDownloadSession, DecodedImageWaitsForSamePathWithoutResubmittingDecode)
{
	auto pSession = Create(false);
	BeginWithoutCache(*pSession);
	m_Http.m_vRequests.front()->Finish(200);
	ASSERT_EQ(pSession->Poll(), EResult::WAITING);
	WaitJobs();
	auto pPrevious = m_CacheWrites.TryAcquire("downloadedskins/TEST.png");
	ASSERT_NE(pPrevious, nullptr);
	EXPECT_EQ(pSession->Poll(), EResult::WAITING);
	EXPECT_EQ(pSession->Poll(), EResult::WAITING);
	EXPECT_EQ(m_SubmitCalls, 2);
	EXPECT_EQ(pSession->TakeReadyJob(), nullptr);
	pPrevious.reset();
	CommitDecodedImage(*pSession);
	ASSERT_EQ(pSession->Poll(), EResult::READY);
	EXPECT_EQ(m_SubmitCalls, 3);
	EXPECT_EQ(ReadCache(), "new-valid-image");
}

TEST_F(QmSkinDownloadSession, CancelReturnsWhileRenameIsBlockedAndOnlyDefersTheSameCachePath)
{
	WriteCache("previous-image");
	auto pOld = Create(false);
	BeginWithoutCache(*pOld);
	const auto pRequest = m_Http.m_vRequests.front();
	pRequest->Finish(200, "first-image");
	ASSERT_EQ(pOld->Poll(), EResult::WAITING);
	WaitJobs();

	std::promise<void> AllowRename;
	pRequest->m_AllowRename = AllowRename.get_future();
	auto Started = pRequest->m_RenameStarted.get_future();
	ASSERT_EQ(pOld->Poll(), EResult::WAITING);
	auto pCommit = m_pLastSubmitted;
	ASSERT_EQ(Started.wait_for(std::chrono::seconds(5)), std::future_status::ready);
	EXPECT_EQ(pOld->Poll(), EResult::WAITING);
	pOld->Cancel();
	EXPECT_EQ(pOld->Poll(), EResult::DONE);
	EXPECT_EQ(pOld->TakeReadyJob(), nullptr);
	EXPECT_FALSE(pOld->DownloadedSource().has_value());
	pOld.reset();

	// 替换已进入系统调用，销毁会话不能等它返回，也不能提前允许同名缓存写入。
	EXPECT_FALSE(pCommit->Finished());
	EXPECT_TRUE(m_CacheWrites.IsBusy("downloadedskins/TEST.png"));
	EXPECT_FALSE(m_CacheWrites.IsBusy("downloadedskins/other.png"));
	EXPECT_EQ(ReadCache(), "previous-image");
	AllowRename.set_value();
	const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while(!pCommit->Finished() && std::chrono::steady_clock::now() < Deadline)
		std::this_thread::yield();
	ASSERT_TRUE(pCommit->Finished());
	EXPECT_FALSE(m_CacheWrites.IsBusy(pRequest->Dest()));
	EXPECT_EQ(ReadCache(), "first-image");

	auto pNew = Create(false);
	WaitJobs();
	ASSERT_EQ(pNew->Poll(), EResult::WAITING);
	ASSERT_EQ(m_Http.m_vRequests.size(), 2u);
	m_Http.m_vRequests.back()->Finish(200, "newer-image");
	ASSERT_EQ(pNew->Poll(), EResult::WAITING);
	WaitJobs();
	CommitDecodedImage(*pNew);
	ASSERT_EQ(pNew->Poll(), EResult::READY);
	EXPECT_EQ(ReadCache(), "newer-image");
}

TEST_F(QmSkinDownloadSession, RejectedCommitKeepsPublishedCache)
{
	WriteCache("old-valid-image");
	auto pSession = Create(true);
	WaitJobs();
	ASSERT_EQ(pSession->Poll(), EResult::READY);
	ASSERT_NE(pSession->TakeReadyJob(), nullptr);
	m_Http.m_vRequests[0]->Finish(200);
	ASSERT_EQ(pSession->Poll(), EResult::WAITING);
	WaitJobs();
	StopPool();
	ASSERT_EQ(pSession->Poll(), EResult::WAITING);
	EXPECT_EQ(pSession->Poll(), EResult::DONE);
	EXPECT_FALSE(pSession->DownloadedSource().has_value());
	EXPECT_EQ(pSession->TakeReadyJob(), nullptr);
	EXPECT_FALSE(fs_is_file(m_Http.m_vRequests[0]->TemporaryPath()));
	EXPECT_EQ(ReadCache(), "old-valid-image");
}

TEST_F(QmSkinDownloadSession, CommitSubmissionAllocationFailureCleansUpCandidate)
{
	auto pSession = Create(false);
	BeginWithoutCache(*pSession);
	m_Http.m_vRequests[0]->Finish(200);
	ASSERT_EQ(pSession->Poll(), EResult::WAITING);
	WaitJobs();
	m_SubmitThrowAt = 3;
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
	EXPECT_EQ(pSession->TakeReadyJob(), nullptr);
	EXPECT_FALSE(pSession->DownloadedSource().has_value());
	EXPECT_FALSE(fs_is_file(m_Http.m_vRequests[0]->TemporaryPath()));
	EXPECT_TRUE(ReadCache().empty());
}

TEST_F(QmSkinDownloadSession, CancelDuringDecodePreventsLateCacheReplacement)
{
	WriteCache("old-valid-image");
	auto pSession = Create(false);
	BeginWithoutCache(*pSession);
	m_Http.m_vRequests[0]->Finish(200);
	ASSERT_EQ(pSession->Poll(), EResult::WAITING);
	pSession->Cancel();
	WaitJobs();
	EXPECT_EQ(pSession->Poll(), EResult::DONE);
	EXPECT_EQ(pSession->TakeReadyJob(), nullptr);
	EXPECT_EQ(ReadCache(), "old-valid-image");
}

TEST_F(QmSkinDownloadSession, CancelDuringNetworkStopsPollingAndFallback)
{
	auto pSession = Create(false);
	BeginWithoutCache(*pSession);
	pSession->Cancel();
	pSession->Cancel();
	EXPECT_TRUE(m_Http.m_vRequests[0]->IsAbortRequested());
	EXPECT_EQ(pSession->Poll(), EResult::DONE);
	EXPECT_EQ(m_Http.m_vRequests.size(), 1u);
}

TEST_F(QmSkinDownloadSession, RequestsHaveFiniteDeadlineAndFailureLogging)
{
	auto pSession = Create(false);
	BeginWithoutCache(*pSession);
	const auto &pRequest = m_Http.m_vRequests[0];
	EXPECT_GT(pRequest->TimeoutSetting().m_TimeoutMs, 0);
	EXPECT_GT(pRequest->TimeoutSetting().m_ConnectTimeoutMs, 0);
	EXPECT_EQ(pRequest->LogSetting(), HTTPLOG::FAILURE);
}

TEST_F(QmSkinDownloadSession, CancelBeforeCacheCompletesNeverStartsNetwork)
{
	auto pSession = Create(true);
	pSession->Cancel();
	WaitJobs();
	EXPECT_EQ(pSession->Poll(), EResult::DONE);
	EXPECT_EQ(pSession->TakeReadyJob(), nullptr);
	EXPECT_TRUE(m_Http.m_vRequests.empty());
}

TEST_F(QmSkinDownloadSession, BothSourcesNotFoundKeepDeliveredCache)
{
	WriteCache("old-valid-image");
	auto pSession = Create(true);
	WaitJobs();
	ASSERT_EQ(pSession->Poll(), EResult::READY);
	pSession->TakeReadyJob();
	m_Http.m_vRequests[0]->Finish(404);
	ASSERT_EQ(pSession->Poll(), EResult::WAITING);
	ASSERT_EQ(m_Http.m_vRequests.size(), 2u);
	m_Http.m_vRequests[1]->Finish(404);
	EXPECT_EQ(pSession->Poll(), EResult::DONE);
	EXPECT_EQ(ReadCache(), "old-valid-image");
}

TEST_F(QmSkinDownloadSession, NewSessionAfterCancellationCanDeliverReplacement)
{
	WriteCache("old-valid-image");
	auto pOld = Create(false);
	BeginWithoutCache(*pOld);
	m_Http.m_vRequests[0]->Finish(200, "obsolete-image");
	ASSERT_EQ(pOld->Poll(), EResult::WAITING);
	pOld->Cancel();
	WaitJobs();
	auto pNew = Create(false);
	WaitJobs();
	ASSERT_EQ(pNew->Poll(), EResult::WAITING);
	ASSERT_EQ(m_Http.m_vRequests.size(), 2u);
	m_Http.m_vRequests[1]->Finish(200, "current-image");
	ASSERT_EQ(pNew->Poll(), EResult::WAITING);
	WaitJobs();
	CommitDecodedImage(*pNew);
	EXPECT_EQ(pNew->Poll(), EResult::READY);
	EXPECT_EQ(ReadCache(), "current-image");
	EXPECT_EQ(pOld->Poll(), EResult::DONE);
	pNew->TakeReadyJob();
}

TEST_F(QmSkinDownloadSession, InitialSubmissionAllocationFailureTerminatesAndAbortsCacheJob)
{
	m_SubmitThrowAt = 1;
	auto pSession = Create(false);
	ASSERT_NE(m_pLastSubmitted, nullptr);
	EXPECT_EQ(m_pLastSubmitted->State(), IJob::STATE_ABORTED);
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
	EXPECT_EQ(pSession->TakeReadyJob(), nullptr);
	EXPECT_TRUE(m_Http.m_vRequests.empty());
}

TEST_F(QmSkinDownloadSession, RequestFactoryAllocationFailureIsTerminalWithoutCache)
{
	m_RequestThrowAt = 1;
	auto pSession = Create(false);
	WaitJobs();
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
	EXPECT_EQ(m_RequestCalls, 1);
	EXPECT_TRUE(m_Http.m_vRequests.empty());
}

TEST_F(QmSkinDownloadSession, RequestAllocationFailureStillDeliversPreparedCacheOnce)
{
	WriteCache("old-valid-image");
	m_RequestThrowAt = 1;
	auto pSession = Create(true);
	WaitJobs();
	EXPECT_EQ(pSession->Poll(), EResult::READY);
	EXPECT_EQ(pSession->Poll(), EResult::READY);
	auto pReady = pSession->TakeReadyJob();
	ASSERT_NE(pReady, nullptr);
	EXPECT_TRUE(pReady->HasData());
	EXPECT_EQ(pSession->Poll(), EResult::DONE);
	EXPECT_EQ(pSession->TakeReadyJob(), nullptr);
	EXPECT_EQ(m_RequestCalls, 1);
	EXPECT_EQ(ReadCache(), "old-valid-image");
}

TEST_F(QmSkinDownloadSession, DecodeAllocationFailureRejectsTemporaryFileAndPreservesDiskCache)
{
	WriteCache("old-valid-image");
	auto pSession = Create(false);
	BeginWithoutCache(*pSession);
	m_Http.m_vRequests[0]->Finish(200, "candidate-image");
	ASSERT_TRUE(fs_is_file(m_Http.m_vRequests[0]->TemporaryPath()));
	m_DecodeThrows = true;
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
	EXPECT_EQ(pSession->TakeReadyJob(), nullptr);
	EXPECT_EQ(ReadCache(), "old-valid-image");
	EXPECT_FALSE(fs_is_file(m_Http.m_vRequests[0]->TemporaryPath()));
}

TEST_F(QmSkinDownloadSession, DecodeSubmissionAllocationFailureAbortsCandidateInsteadOfWaiting)
{
	WriteCache("old-valid-image");
	auto pSession = Create(false);
	BeginWithoutCache(*pSession);
	m_Http.m_vRequests[0]->Finish(200, "candidate-image");
	m_SubmitThrowAt = 2;
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
	ASSERT_NE(m_pLastSubmitted, nullptr);
	EXPECT_EQ(m_pLastSubmitted->State(), IJob::STATE_ABORTED);
	EXPECT_EQ(m_vJobs.size(), 1u);
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
	EXPECT_EQ(ReadCache(), "old-valid-image");
}

TEST_F(QmSkinDownloadSession, CommunityFallbackAllocationFailureDoesNotRetryOrLeavePendingRequest)
{
	auto pSession = Create(false);
	BeginWithoutCache(*pSession);
	m_RequestThrowAt = 2;
	m_Http.m_vRequests[0]->Finish(404);
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
	EXPECT_EQ(m_Http.m_vRequests.size(), 1u);
	EXPECT_EQ(m_RequestCalls, 2);
}

TEST_F(QmSkinDownloadSession, UnconditionalRetryAllocationFailureEndsInvalidCacheUpdate)
{
	auto pSession = Create(false);
	BeginWithoutCache(*pSession);
	m_RequestThrowAt = 2;
	m_Http.m_vRequests[0]->Finish(304);
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
	EXPECT_EQ(m_Http.m_vRequests.size(), 1u);
	EXPECT_EQ(m_RequestCalls, 2);
}

TEST_F(QmSkinDownloadSession, DecodeAllocationFailureKeepsAlreadyDeliveredCache)
{
	WriteCache("old-valid-image");
	auto pSession = Create(true);
	WaitJobs();
	ASSERT_EQ(pSession->Poll(), EResult::READY);
	auto pReady = pSession->TakeReadyJob();
	m_Http.m_vRequests[0]->Finish(200, "candidate-image");
	m_DecodeThrows = true;
	EXPECT_EQ(pSession->Poll(), EResult::DONE);
	ASSERT_NE(pReady, nullptr);
	EXPECT_TRUE(pReady->HasData());
	EXPECT_EQ(pSession->TakeReadyJob(), nullptr);
	EXPECT_EQ(ReadCache(), "old-valid-image");
}

TEST_F(QmSkinDownloadSession, NewSessionCanRecoverAfterAllocationFailureAndOldCancelIsIdempotent)
{
	m_RequestThrowAt = 1;
	auto pOld = Create(false);
	WaitJobs();
	ASSERT_EQ(pOld->Poll(), EResult::ERROR);
	pOld->Cancel();
	pOld->Cancel();
	EXPECT_EQ(pOld->Poll(), EResult::DONE);
	m_RequestThrowAt = 0;
	auto pNew = Create(false);
	BeginWithoutCache(*pNew);
	m_Http.m_vRequests[0]->Finish(200, "recovered-image");
	ASSERT_EQ(pNew->Poll(), EResult::WAITING);
	WaitJobs();
	CommitDecodedImage(*pNew);
	EXPECT_EQ(pNew->Poll(), EResult::READY);
	EXPECT_EQ(ReadCache(), "recovered-image");
	pNew->TakeReadyJob();
	EXPECT_EQ(pNew->Poll(), EResult::DONE);
	EXPECT_EQ(m_RequestCalls, 2);
}

TEST_F(QmSkinDownloadSession, ClosedPoolRejectsCacheReadWithoutStartingHttp)
{
	StopPool();
	auto pSession = Create(false);
	ASSERT_NE(m_pLastSubmitted, nullptr);
	EXPECT_EQ(m_pLastSubmitted->State(), IJob::STATE_ABORTED);
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
	EXPECT_TRUE(m_Http.m_vRequests.empty());
	EXPECT_EQ(m_RequestCalls, 0);
}

TEST_F(QmSkinDownloadSession, CancelledAcceptedCacheJobDoesNotStartHttp)
{
	m_HoldSubmission = true;
	auto pSession = Create(false);
	ASSERT_NE(m_pLastSubmitted, nullptr);
	ASSERT_TRUE(m_pLastSubmitted->Abort());
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
	EXPECT_EQ(pSession->PendingJob(), nullptr);
	EXPECT_TRUE(m_Http.m_vRequests.empty());
}

TEST_F(QmSkinDownloadSession, ClosedRealJobPoolAbortsRejectedDecodeAndSessionDoesNotHang)
{
	auto pSession = Create(false);
	BeginWithoutCache(*pSession);
	StopPool();
	m_Http.m_vRequests[0]->Finish(200);
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
	ASSERT_NE(m_pLastSubmitted, nullptr);
	EXPECT_EQ(m_pLastSubmitted->State(), IJob::STATE_ABORTED);
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
	EXPECT_EQ(m_Http.m_vRequests[0]->State(), EHttpState::ERROR);
	EXPECT_FALSE(fs_is_file(m_Http.m_vRequests[0]->TemporaryPath()));
}

TEST_F(QmSkinDownloadSession, PromotionDuringHttpIsInheritedByDecodeAndCommit)
{
	class CBlockWorker final : public IJob
	{
		void Run() override
		{
			m_Started.set_value();
			(void)m_Release.get_future().wait_for(std::chrono::seconds(5));
		}

	public:
		std::promise<void> m_Started;
		std::promise<void> m_Release;
	};

	auto pSession = Create(false);
	BeginWithoutCache(*pSession);
	ASSERT_EQ(pSession->Poll(IJob::EPriority::INTERACTIVE), EResult::WAITING);
	m_Http.m_vRequests[0]->Finish(200);
	for(int Stage = 0; Stage < 2; ++Stage)
	{
		auto pBlocker = std::make_shared<CBlockWorker>();
		ASSERT_TRUE(m_Pool.TryAdd(pBlocker));
		ASSERT_EQ(pBlocker->m_Started.get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);
		ASSERT_EQ(pSession->Poll(IJob::EPriority::BACKGROUND), EResult::WAITING);
		auto *pQueued = pSession->PendingJob();
		ASSERT_NE(pQueued, nullptr);
		ASSERT_EQ(pQueued->State(), IJob::STATE_QUEUED);
		EXPECT_FALSE(m_Pool.PromoteJob(*pQueued, IJob::EPriority::INTERACTIVE));
		pBlocker->m_Release.set_value();
		WaitJobs();
	}
	ASSERT_EQ(pSession->Poll(), EResult::READY);
	EXPECT_NE(pSession->TakeReadyJob(), nullptr);
	EXPECT_EQ(ReadCache(), "new-valid-image");
}

TEST_F(QmSkinDownloadSession, ExternalHttpSubmissionAllocationFailureAbortsPreparedRequest)
{
	// 只验证外部提交边界；现行native Run已自行处理内部pending分配失败。
	m_Http.m_ThrowBeforeAccept = true;
	auto pSession = Create(false);
	WaitJobs();
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
	ASSERT_NE(m_Http.m_pRejected, nullptr);
	EXPECT_TRUE(m_Http.m_pRejected->IsAbortRequested());
	EXPECT_TRUE(m_Http.m_vRequests.empty());
	EXPECT_EQ(pSession->Poll(), EResult::ERROR);
}

using QmSkinDownloadSessionTracking = QmSkinDownloadSession;

TEST_F(QmSkinDownloadSessionTracking, TrackedCreationRegistersOwnerBeforeNormalPolling)
{
	std::vector<std::string> Names;
	auto pSession = QmCreateTrackedSkinDownloadSession(Names, "test", [&] { return Create(false); });
	ASSERT_NE(pSession, nullptr);
	ASSERT_EQ(Names.size(), 1u);
	EXPECT_EQ(Names[0], "test");
	BeginWithoutCache(*pSession);
	EXPECT_EQ(m_Http.m_vRequests.size(), 1u);
}

TEST_F(QmSkinDownloadSessionTracking, ExistingTrackingNameDoesNotAllocateRegistryStorageOrDuplicateEntry)
{
	CTrackingMemory Memory;
	std::vector<std::string, CBorrowedAllocator<std::string>> Names(&Memory);
	Names.emplace_back("test");
	Memory.m_Fail = true;
	auto pSession = QmCreateTrackedSkinDownloadSession(Names, "test", [&] { return Create(false); });
	ASSERT_NE(pSession, nullptr);
	EXPECT_EQ(Names.size(), 1u);
	BeginWithoutCache(*pSession);
}

TEST_F(QmSkinDownloadSessionTracking, TrackingAllocationFailureCancelsCandidateAndPreservesRegistry)
{
	CTrackingMemory Memory;
	std::vector<std::string, CBorrowedAllocator<std::string>> Names(&Memory);
	Names.reserve(1);
	const auto Capacity = Names.capacity();
	while(Names.size() < Capacity)
		Names.emplace_back("kept");
	Memory.m_Fail = true;
	auto pSession = QmCreateTrackedSkinDownloadSession(Names, "test", [&] { return Create(false); });
	EXPECT_EQ(pSession, nullptr);
	EXPECT_EQ(Names.size(), Capacity);
	EXPECT_EQ(Names[0], "kept");
	WaitJobs();
	ASSERT_NE(m_pLastSubmitted, nullptr);
	EXPECT_EQ(m_pLastSubmitted->State(), IJob::STATE_ABORTED);
	EXPECT_TRUE(m_Http.m_vRequests.empty());
}

TEST_F(QmSkinDownloadSessionTracking, TrackingFailureCanRetryWithANewCandidate)
{
	CTrackingMemory Memory;
	std::vector<std::string, CBorrowedAllocator<std::string>> Names(&Memory);
	Memory.m_Fail = true;
	EXPECT_EQ(QmCreateTrackedSkinDownloadSession(Names, "test", [&] { return Create(false); }), nullptr);
	Memory.m_Fail = false;
	auto pSession = QmCreateTrackedSkinDownloadSession(Names, "test", [&] { return Create(false); });
	ASSERT_NE(pSession, nullptr);
	ASSERT_EQ(Names.size(), 1u);
	EXPECT_EQ(Names[0], "test");
	EXPECT_EQ(m_SubmitCalls, 2);
	BeginWithoutCache(*pSession);
}

TEST_F(QmSkinDownloadSessionTracking, FailedNewTrackingDoesNotCancelExistingSession)
{
	auto pExisting = Create(false);
	CTrackingMemory Memory;
	std::vector<std::string, CBorrowedAllocator<std::string>> Names(&Memory);
	Memory.m_Fail = true;
	auto pRejected = QmCreateTrackedSkinDownloadSession(Names, "new", [&] { return Create(false); });
	EXPECT_EQ(pRejected, nullptr);
	EXPECT_TRUE(Names.empty());
	BeginWithoutCache(*pExisting);
	EXPECT_EQ(m_Http.m_vRequests.size(), 1u);
}
