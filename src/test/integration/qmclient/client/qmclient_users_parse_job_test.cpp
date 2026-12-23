#include <base/system.h>

#include <engine/shared/http_curl.h>

#include <game/client/components/qmclient/bestclient_detection.h>
#include <game/client/components/qmclient/qm_realtime.h>
#include <game/client/components/qmclient/qmclient_users_parse_job.h>

#include <gtest/gtest.h>
#if !defined(CONF_PLATFORM_EMSCRIPTEN)
#include <test/support/http_curl_test_peer.h>
#endif
#include <test/support/job_wait.h>

#include <cstring>
#include <memory>
#include <new>
#include <utility>
#include <vector>

namespace
{
	constexpr const char *USERS = R"({"type":"users","data":{"users":[{"server_address":"one:8303","player_name":"Alice","qid":"one"},{"server_address":"one:8303","player_name":"Dummy","dummy":true},{"server_address":"two:8303","player_name":"Other"}]}})";

	std::shared_ptr<const json_value> Payload()
	{
		SQmRealtimeMessage Message;
		EXPECT_TRUE(ParseQmRealtimeMessage(USERS, std::strlen(USERS), Message));
		return Message.m_pPayload;
	}

	class CFailedUsersJob : public CQmClientUsersParseJob
	{
		void Run() override { throw std::bad_alloc(); }

	public:
		using CQmClientUsersParseJob::CQmClientUsersParseJob;
	};

	class CUsersParseEngine : public IEngine
	{
	public:
		bool m_Accept = true;
		bool m_Throw = false;
		int m_Attempts = 0;
		CJobPool *m_pPool = nullptr;
		IJob::EJobState m_LastNativeState = IJob::STATE_DONE;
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
			if(m_pPool)
			{
				const bool Accepted = m_pPool->TryAdd(pJob);
				m_LastNativeState = pJob->State();
				return Accepted;
			}
			m_vAccepted.push_back(std::move(pJob));
			return true;
		}
		void ShutdownJobs() override {}
		void SetAdditionalLogger(std::shared_ptr<ILogger> &&) override {}
	};

	bool Queue(std::shared_ptr<IJob> &pPending, std::shared_ptr<const json_value> &pPayload, IEngine &Engine)
	{
		return TryQueueQmClientUsersParseJob(pPending, pPayload, Engine, [](const auto &pInput) {
			return std::make_shared<CQmClientUsersParseJob>(pInput, "one:8303", 900, 12);
		});
	}

	std::shared_ptr<CQmClientUsersParseJob> CompletedJob(std::weak_ptr<const json_value> *pInputOwner = nullptr)
	{
		auto pInput = Payload();
		if(pInputOwner)
			*pInputOwner = pInput;
		auto pJob = std::make_shared<CQmClientUsersParseJob>(std::move(pInput), "one:8303", 900, 12);
		CJobPool Pool;
		if(!Pool.TryInit(1))
		{
			ADD_FAILURE() << "could not initialize native job pool";
			return nullptr;
		}
		if(!Pool.TryAdd(pJob))
		{
			ADD_FAILURE() << "native pool rejected parse job";
			return nullptr;
		}
		const auto Done = WaitForJobDone(*pJob);
		EXPECT_TRUE(Done);
		Pool.Shutdown();
		return Done ? pJob : nullptr;
	}
}

TEST(QmClientUsersParseJob, FactoryBadAllocRetainsSnapshotWithoutDispatch)
{
	CUsersParseEngine Engine;
	std::shared_ptr<IJob> pPending;
	auto pInput = Payload();
	ASSERT_NE(pInput, nullptr);
	const auto pOriginal = pInput;
	EXPECT_FALSE(TryQueueQmClientUsersParseJob(pPending, pInput, Engine, [](const auto &) -> std::shared_ptr<IJob> {
		throw std::bad_alloc();
	}));
	EXPECT_EQ(pPending, nullptr);
	EXPECT_EQ(pInput, pOriginal);
	EXPECT_EQ(Engine.m_Attempts, 0);
	ASSERT_TRUE(Queue(pPending, pInput, Engine));
	EXPECT_NE(pPending, nullptr);
	EXPECT_EQ(pInput, nullptr);
}

TEST(QmClientUsersParseJob, SubmitBadAllocRetainsSnapshotWithoutPublishingWaitingJob)
{
	CUsersParseEngine Engine;
	Engine.m_Throw = true;
	std::shared_ptr<IJob> pPending;
	auto pInput = Payload();
	const auto pOriginal = pInput;
	EXPECT_FALSE(Queue(pPending, pInput, Engine));
	EXPECT_EQ(pPending, nullptr);
	EXPECT_EQ(pInput, pOriginal);
	EXPECT_TRUE(Engine.m_LastAttempt.expired());
	Engine.m_Throw = false;
	ASSERT_TRUE(Queue(pPending, pInput, Engine));
	EXPECT_EQ(Engine.m_Attempts, 2);
}

TEST(QmClientUsersParseJob, RejectedEngineAllowsRetryWithSameSnapshot)
{
	CUsersParseEngine Engine;
	Engine.m_Accept = false;
	std::shared_ptr<IJob> pPending;
	auto pInput = Payload();
	const auto pOriginal = pInput;
	EXPECT_FALSE(Queue(pPending, pInput, Engine));
	EXPECT_EQ(pPending, nullptr);
	EXPECT_EQ(pInput, pOriginal);
	EXPECT_TRUE(Engine.m_LastAttempt.expired());
	Engine.m_Accept = true;
	ASSERT_TRUE(Queue(pPending, pInput, Engine));
	ASSERT_EQ(Engine.m_vAccepted.size(), 1u);
	EXPECT_EQ(pPending, Engine.m_vAccepted[0]);
	EXPECT_EQ(pInput, nullptr);
}

TEST(QmClientUsersParseJob, NativePoolParsesOwnedSnapshotAfterOriginalMessageExpires)
{
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	CUsersParseEngine Engine;
	Engine.m_pPool = &Pool;
	std::shared_ptr<IJob> pPending;
	auto pInput = Payload();
	ASSERT_NE(pInput, nullptr);
	std::weak_ptr<const json_value> InputOwner = pInput;
	ASSERT_TRUE(Queue(pPending, pInput, Engine));
	EXPECT_EQ(pInput, nullptr);
	ASSERT_NE(pPending, nullptr);
	ASSERT_TRUE(WaitForJobDone(*pPending));
	Pool.Shutdown();
	EXPECT_TRUE(InputOwner.expired());
	auto pJob = std::static_pointer_cast<CQmClientUsersParseJob>(pPending);
	EXPECT_STREQ(pJob->ServerAddress(), "one:8303");
	EXPECT_EQ(pJob->ExpireTick(), 900);
	EXPECT_EQ(pJob->ConnectionTick(), 12);
	const auto Result = pJob->TakeResult();
	ASSERT_TRUE(Result.m_Parsed);
	EXPECT_EQ(Result.m_OnlineUserCount, 2);
	EXPECT_EQ(Result.m_OnlineDummyCount, 1);
	ASSERT_EQ(Result.m_vServerDistribution.size(), 2u);
	ASSERT_EQ(Result.m_vLocalServerMarks.size(), 2u);
	EXPECT_EQ(Result.m_vLocalServerMarks[0].m_Name, "Alice");
	EXPECT_EQ(Result.m_vLocalServerMarks[0].m_Qid, "one");
	EXPECT_FALSE(pJob->TakeResult().m_Parsed);
}

TEST(QmClientUsersParseJob, ExistingJobKeepsIdentityAndDoesNotConsumeNewerSnapshot)
{
	CUsersParseEngine Engine;
	std::shared_ptr<IJob> pPending;
	auto pInput = Payload();
	ASSERT_TRUE(Queue(pPending, pInput, Engine));
	const auto pAccepted = pPending;
	pInput = Payload();
	const auto pNewer = pInput;
	EXPECT_FALSE(Queue(pPending, pInput, Engine));
	EXPECT_EQ(pPending, pAccepted);
	EXPECT_EQ(pInput, pNewer);
	EXPECT_EQ(Engine.m_Attempts, 1);
}

TEST(QmClientUsersParseJob, ClosedPoolRejectsQueuedCandidateAndReopenedPoolCanRetry)
{
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	Pool.Shutdown();
	CUsersParseEngine Engine;
	Engine.m_pPool = &Pool;
	std::shared_ptr<IJob> pPending;
	auto pInput = Payload();
	EXPECT_FALSE(Queue(pPending, pInput, Engine));
	EXPECT_EQ(pPending, nullptr);
	EXPECT_NE(pInput, nullptr);
	EXPECT_EQ(Engine.m_LastNativeState, IJob::STATE_QUEUED);
	EXPECT_TRUE(Engine.m_LastAttempt.expired());
	ASSERT_TRUE(Pool.TryInit(1));
	ASSERT_TRUE(Queue(pPending, pInput, Engine));
	ASSERT_TRUE(WaitForJobDone(*pPending));
	Pool.Shutdown();
	EXPECT_TRUE(std::static_pointer_cast<CQmClientUsersParseJob>(pPending)->TakeResult().m_Parsed);
}

TEST(QmClientUsersParseJob, EmptyInputDoesNotConstructOrDispatchJob)
{
	CUsersParseEngine Engine;
	std::shared_ptr<IJob> pPending;
	std::shared_ptr<const json_value> pInput;
	int Constructs = 0;
	EXPECT_FALSE(TryQueueQmClientUsersParseJob(pPending, pInput, Engine, [&](const auto &pPayload) {
		++Constructs;
		return std::make_shared<CQmClientUsersParseJob>(pPayload, "one:8303", 900, 12);
	}));
	EXPECT_EQ(Constructs, 0);
	EXPECT_EQ(Engine.m_Attempts, 0);
}

TEST(QmClientUsersParseJob, QueuedPublicationWaitsWithoutConsumingInput)
{
	using EPublish = CQmClientUsersParseJob::EPublishResult;
	auto pJob = std::make_shared<CQmClientUsersParseJob>(Payload(), "one:8303", 900, 12);
	int Calls = 0;
	EXPECT_EQ(pJob->PublishResult(true, [&](auto &) { ++Calls; return true; }), EPublish::WAITING);
	EXPECT_EQ(Calls, 0);
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	ASSERT_TRUE(Pool.TryAdd(pJob));
	ASSERT_TRUE(WaitForJobDone(*pJob));
	Pool.Shutdown();
	EXPECT_EQ(pJob->PublishResult(false, [&](auto &Result) {
		++Calls;
		EXPECT_TRUE(Result.m_Parsed);
		EXPECT_EQ(Result.m_OnlineUserCount, 2);
		return true;
	}),
		EPublish::PUBLISHED);
	EXPECT_EQ(Calls, 1);
}

TEST(QmClientUsersParseJob, RejectedPublicationRetainsParsedResultUntilAcceptedOnce)
{
	using EPublish = CQmClientUsersParseJob::EPublishResult;
	auto pJob = CompletedJob();
	ASSERT_NE(pJob, nullptr);
	for(int Attempt = 0; Attempt < 2; ++Attempt)
	{
		EXPECT_EQ(pJob->PublishResult(false, [](auto &Result) {
			EXPECT_TRUE(Result.m_Parsed);
			EXPECT_EQ(Result.m_OnlineUserCount, 2);
			EXPECT_EQ(Result.m_vLocalServerMarks.size(), 2u);
			return false;
		}),
			EPublish::RETRY);
	}
	SQmClientUsersParseResult Published;
	EXPECT_EQ(pJob->PublishResult(false, [&](auto &Result) { Published = std::move(Result); return true; }), EPublish::PUBLISHED);
	EXPECT_TRUE(Published.m_Parsed);
	EXPECT_EQ(Published.m_OnlineUserCount, 2);
	ASSERT_EQ(Published.m_vLocalServerMarks.size(), 2u);
	EXPECT_EQ(Published.m_vLocalServerMarks[0].m_Name, "Alice");
	int Calls = 0;
	EXPECT_EQ(pJob->PublishResult(false, [&](auto &) { ++Calls; return true; }), EPublish::INVALID);
	EXPECT_EQ(Calls, 0);
}

TEST(QmClientUsersParseJob, PublisherBadAllocCanRetryAfterInputTreeWasReleased)
{
	using EPublish = CQmClientUsersParseJob::EPublishResult;
	std::weak_ptr<const json_value> InputOwner;
	auto pJob = CompletedJob(&InputOwner);
	ASSERT_NE(pJob, nullptr);
	ASSERT_TRUE(InputOwner.expired());
	EXPECT_EQ(pJob->PublishResult(false, [](auto &) -> bool { throw std::bad_alloc(); }), EPublish::RETRY);
	EXPECT_EQ(pJob->ExpireTick(), 900);
	EXPECT_EQ(pJob->ConnectionTick(), 12);
	EXPECT_EQ(pJob->PublishResult(false, [](auto &Result) {
		EXPECT_EQ(Result.m_OnlineDummyCount, 1);
		EXPECT_EQ(Result.m_vServerDistribution.size(), 2u);
		return true;
	}),
		EPublish::PUBLISHED);
	EXPECT_TRUE(InputOwner.expired());
	EXPECT_EQ(pJob->ExpireTick(), 900);
}

TEST(QmClientUsersParseJob, NewerSnapshotSupersedesFailedResultWithoutCallingPublisher)
{
	using EPublish = CQmClientUsersParseJob::EPublishResult;
	auto pJob = CompletedJob();
	ASSERT_NE(pJob, nullptr);
	ASSERT_EQ(pJob->PublishResult(false, [](auto &) { return false; }), EPublish::RETRY);
	int Calls = 0;
	EXPECT_EQ(pJob->PublishResult(true, [&](auto &) { ++Calls; return true; }), EPublish::SUPERSEDED);
	EXPECT_EQ(Calls, 0);
	EXPECT_FALSE(pJob->TakeResult().m_Parsed);
}

TEST(QmClientUsersParseJob, NewerSnapshotAlsoSupersedesFreshCompletedResult)
{
	using EPublish = CQmClientUsersParseJob::EPublishResult;
	auto pJob = CompletedJob();
	ASSERT_NE(pJob, nullptr);
	int Calls = 0;
	EXPECT_EQ(pJob->PublishResult(true, [&](auto &) { ++Calls; return true; }), EPublish::SUPERSEDED);
	EXPECT_EQ(Calls, 0);
	EXPECT_FALSE(pJob->TakeResult().m_Parsed);
}

TEST(QmClientUsersParseJob, FailedWorkerDoesNotInvokeResultPublisher)
{
	using EPublish = CQmClientUsersParseJob::EPublishResult;
	auto pJob = std::make_shared<CFailedUsersJob>(Payload(), "one:8303", 900, 12);
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	ASSERT_TRUE(Pool.TryAdd(pJob));
	ASSERT_TRUE(WaitForJobFinished(*pJob));
	Pool.Shutdown();
	ASSERT_EQ(pJob->State(), IJob::STATE_FAILED);
	int Calls = 0;
	EXPECT_EQ(pJob->PublishResult(false, [&](auto &) { ++Calls; return true; }), EPublish::INVALID);
	EXPECT_EQ(Calls, 0);
}

TEST(QmClientUsersParseJob, NewerSnapshotSupersedesFailedWorkerWithoutPublishing)
{
	using EPublish = CQmClientUsersParseJob::EPublishResult;
	auto pJob = std::make_shared<CFailedUsersJob>(Payload(), "one:8303", 900, 12);
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	ASSERT_TRUE(Pool.TryAdd(pJob));
	ASSERT_TRUE(WaitForJobFinished(*pJob));
	Pool.Shutdown();
	ASSERT_EQ(pJob->State(), IJob::STATE_FAILED);
	int Calls = 0;
	EXPECT_EQ(pJob->PublishResult(true, [&](auto &) { ++Calls; return true; }), EPublish::SUPERSEDED);
	EXPECT_EQ(Calls, 0);
}

#if !defined(CONF_PLATFORM_EMSCRIPTEN)
namespace
{
	using namespace std::chrono_literals;

	class CListHttp : public IHttp
	{
	public:
		int m_Runs = 0;
		std::shared_ptr<CHttpRequestCurl> m_pLast;
		void Run(std::shared_ptr<IHttpRequest> pRequest) override
		{
			++m_Runs;
			m_pLast = std::static_pointer_cast<CHttpRequestCurl>(std::move(pRequest));
		}
		bool HasIpresolveBug() const override { return false; }
	};

	class QmBestClientDetection : public ::testing::Test
	{
	protected:
		static constexpr const char *LIST = R"({"192.0.2.1:8303":["Tee"]})";
		CUsersParseEngine m_Engine;
		CListHttp m_Http;
		NETADDR m_Server{};
		bestclient::TPlayers m_Players{};
		bestclient::CDetection m_Detection;

		void SetUp() override
		{
			ASSERT_EQ(net_addr_from_str(&m_Server, "192.0.2.1:8303"), 0);
			str_copy(m_Players[2], "Tee");
		}

		void Update(std::chrono::seconds Now)
		{
			m_Detection.OnSnapshot(m_Server, m_Players);
			m_Detection.Update(&m_Server, m_Http, m_Engine, Now);
		}

		void ParseResponse(std::chrono::seconds Now, const char *pJson = LIST)
		{
			ASSERT_NE(m_Http.m_pLast, nullptr);
			ASSERT_EQ(CHttpRequestCurlTestPeer::Body(*m_Http.m_pLast, pJson), std::strlen(pJson));
			CHttpRequestCurlTestPeer::CompleteResponse(*m_Http.m_pLast, 200);
			Update(Now);
			ASSERT_EQ(m_Engine.m_vAccepted.size(), 1u);
			CJobPool Pool;
			ASSERT_TRUE(Pool.TryInit(1));
			auto pJob = std::move(m_Engine.m_vAccepted.front());
			m_Engine.m_vAccepted.clear();
			ASSERT_TRUE(Pool.TryAdd(pJob));
			ASSERT_TRUE(WaitForJobDone(*pJob));
			Pool.Shutdown();
		}
	};

	TEST_F(QmBestClientDetection, OfflineAndDisabledDoNotRequestAndActiveFetchIsSingleFlight)
	{
		m_Detection.Update(nullptr, m_Http, m_Engine, 0s);
		m_Detection.Update(&m_Server, m_Http, m_Engine, 0s);
		ASSERT_EQ(m_Http.m_Runs, 0);
		Update(1s);
		Update(2s);
		Update(3s);
		ASSERT_EQ(m_Http.m_Runs, 1);
		const auto &pTask = m_Http.m_pLast;
		ASSERT_NE(pTask, nullptr);
		EXPECT_STREQ(pTask->Url(), "https://150.241.70.188:8779/users.json");
		EXPECT_EQ(pTask->Dest(), nullptr);
		EXPECT_GT(pTask->RequestTimeoutMs(), 0);
		EXPECT_FALSE(CHttpRequestCurlTestPeer::RequestHeaders(*pTask));
		m_Detection.Reset();
		EXPECT_TRUE(pTask->IsAbortRequested());
		EXPECT_FALSE(m_Detection.Matches(2, "Tee", 3s));
	}

	TEST_F(QmBestClientDetection, PublishesOnlyAfterWorkerAndClearsImmediatelyOnValidEmpty)
	{
		Update(0s);
		ParseResponse(1s);
		EXPECT_FALSE(m_Detection.Matches(2, "Tee", 1s));
		Update(1s);
		EXPECT_TRUE(m_Detection.Matches(2, "Tee", 1s));
		EXPECT_FALSE(m_Detection.Matches(2, "Other", 1s));
		Update(30s);
		EXPECT_EQ(m_Http.m_Runs, 1);
		Update(35s);
		ASSERT_EQ(m_Http.m_Runs, 2);
		ParseResponse(36s, "[]");
		Update(36s);
		EXPECT_FALSE(m_Detection.Matches(2, "Tee", 36s));
	}

	TEST_F(QmBestClientDetection, RequestRequiresHttpsAndCapsTheReceivedBody)
	{
		Update(0s);
		ASSERT_NE(m_Http.m_pLast, nullptr);
		std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> pHandle(curl_easy_init(), curl_easy_cleanup);
		ASSERT_NE(pHandle, nullptr);
		CHttpRequestCurl Plain("http://example.invalid/");
		Plain.AllowInsecureProtocol();
		Plain.RequireHttpsWithCa("unused");
		EXPECT_FALSE(CHttpRequestCurlTestPeer::Prepare(Plain, pHandle.get()));
		curl_easy_reset(pHandle.get());
		CHttpRequestCurl EmptyCa("https://example.invalid/");
		EmptyCa.RequireHttpsWithCa("");
		EXPECT_FALSE(CHttpRequestCurlTestPeer::Prepare(EmptyCa, pHandle.get()));
		curl_easy_reset(pHandle.get());
#if LIBCURL_VERSION_NUM >= 0x074d00 && defined(CONF_FAMILY_WINDOWS)
		ASSERT_TRUE(CHttpRequestCurlTestPeer::Prepare(*m_Http.m_pLast, pHandle.get()));
#endif
		EXPECT_EQ(CHttpRequestCurlTestPeer::Body(*m_Http.m_pLast, std::string(bestclient::MAX_BYTES + 1, ' ')), 0u);
		CHttpRequestCurlTestPeer::CompleteResponse(*m_Http.m_pLast, 200);
		Update(1s);
		EXPECT_EQ(m_Engine.m_Attempts, 0);
	}

	TEST_F(QmBestClientDetection, DisableRemovesPublishedMatchAndAbortsQueuedParse)
	{
		Update(0s);
		ParseResponse(1s);
		Update(1s);
		ASSERT_TRUE(m_Detection.Matches(2, "Tee", 1s));
		Update(35s);
		CHttpRequestCurlTestPeer::Body(*m_Http.m_pLast, LIST);
		CHttpRequestCurlTestPeer::CompleteResponse(*m_Http.m_pLast, 200);
		Update(36s);
		ASSERT_EQ(m_Engine.m_vAccepted.size(), 1u);
		m_Detection.Reset();
		EXPECT_EQ(m_Engine.m_vAccepted.front()->State(), IJob::STATE_ABORTED);
		EXPECT_FALSE(m_Detection.Matches(2, "Tee", 36s));
		m_Detection.Update(nullptr, m_Http, m_Engine, 90s);
		EXPECT_EQ(m_Http.m_Runs, 2);
	}

	TEST_F(QmBestClientDetection, RenameOrSlotReuseInvalidatesEvenACompletedWorker)
	{
		Update(0s);
		ParseResponse(1s);
		m_Players[2] = {};
		m_Detection.OnSnapshot(m_Server, m_Players);
		str_copy(m_Players[2], "Tee");
		Update(2s);
		EXPECT_FALSE(m_Detection.Matches(2, "Tee", 2s));
		Update(36s);
		ParseResponse(37s);
		Update(37s);
		ASSERT_TRUE(m_Detection.Matches(2, "Tee", 37s));
		str_copy(m_Players[2], "Other");
		Update(38s);
		EXPECT_FALSE(m_Detection.Matches(2, "Other", 38s));
		str_copy(m_Players[2], "Tee");
		Update(39s);
		EXPECT_FALSE(m_Detection.Matches(2, "Tee", 39s));
	}

	TEST_F(QmBestClientDetection, SwitchAndReconnectDiscardRequestsAndCompletedResults)
	{
		Update(0s);
		const auto pOld = m_Http.m_pLast;
		m_Server.port++;
		Update(3s);
		EXPECT_TRUE(pOld->IsAbortRequested());
		EXPECT_EQ(m_Http.m_Runs, 1);
		CHttpRequestCurlTestPeer::CompleteResponse(*pOld, 200);
		Update(4s);
		EXPECT_EQ(m_Http.m_Runs, 2);
		EXPECT_EQ(m_Engine.m_Attempts, 0);
		ParseResponse(5s, R"({"192.0.2.1:8304":["Tee"]})");
		m_Detection.Reset();
		Update(7s);
		EXPECT_FALSE(m_Detection.Matches(2, "Tee", 7s));
		EXPECT_EQ(m_Http.m_Runs, 3);
	}

	TEST_F(QmBestClientDetection, TlsFailureAndTimeoutBackOffWithoutExtendingCache)
	{
		Update(0s);
		ParseResponse(1s);
		Update(1s);
		Update(35s);
		ASSERT_EQ(m_Http.m_Runs, 2);
		CHttpRequestCurlTestPeer::Complete(*m_Http.m_pLast, nullptr, CURLE_PEER_FAILED_VERIFICATION);
		Update(36s);
		EXPECT_EQ(m_Engine.m_Attempts, 1);
		EXPECT_TRUE(m_Detection.Matches(2, "Tee", 59s));
		EXPECT_FALSE(m_Detection.Matches(2, "Tee", 60s));
		Update(70s);
		ASSERT_EQ(m_Http.m_Runs, 3);
		CHttpRequestCurlTestPeer::Complete(*m_Http.m_pLast, nullptr, CURLE_OPERATION_TIMEDOUT);
		Update(71s);
		Update(115s);
		EXPECT_EQ(m_Http.m_Runs, 3);
		Update(135s);
		EXPECT_EQ(m_Http.m_Runs, 4);
	}

	TEST_F(QmBestClientDetection, RejectsRedirectAndRespectsUnavailableServiceRetryAfter)
	{
		Update(0s);
		CHttpRequestCurlTestPeer::CompleteResponse(*m_Http.m_pLast, 302);
		Update(1s);
		EXPECT_EQ(m_Engine.m_Attempts, 0);
		Update(35s);
		ASSERT_EQ(m_Http.m_Runs, 2);
		CHttpRequestCurlTestPeer::Header(*m_Http.m_pLast, "Retry-After: 120\r\n");
		CHttpRequestCurlTestPeer::CompleteResponse(*m_Http.m_pLast, 503);
		Update(36s);
		Update(110s);
		EXPECT_EQ(m_Http.m_Runs, 2);
		Update(157s);
		EXPECT_EQ(m_Http.m_Runs, 3);
		EXPECT_EQ(m_Engine.m_Attempts, 0);
	}
}
#endif
