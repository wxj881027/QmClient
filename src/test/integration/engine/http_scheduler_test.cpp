#include <engine/shared/http_curl.h>

#include <gtest/gtest.h>

#if !defined(CONF_PLATFORM_EMSCRIPTEN)
#include <base/fs.h>

#include <engine/storage.h>

#include <test/support/async_io_wait.h>
#include <test/support/http_curl_scheduler_test_peer.h>
#include <test/support/http_curl_test_peer.h>
#include <test/test.h>

#include <functional>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace
{
	class CPreparedRequest : public CHttpRequestCurl
	{
	public:
		explicit CPreparedRequest(const char *pUrl = "https://scheduler.test/body") :
			CHttpRequestCurl(pUrl) { LogProgress(HTTPLOG::NONE); }
		int m_ConfigureCalls = 0;
		bool m_ThrowBefore = false;
		bool m_ThrowAfter = false;
		bool m_ConfigureFails = false;
		std::function<void()> m_PrepareAction;
		std::string TemporaryPath() const { return m_aDestAbsoluteTmp; }

	private:
		bool ConfigureHandle(CURL *pHandle) override
		{
			++m_ConfigureCalls;
			if(m_PrepareAction)
				m_PrepareAction();
			if(m_ThrowBefore)
				throw std::bad_alloc();
			if(m_ConfigureFails)
				return false;
			const bool Result = CHttpRequestCurl::ConfigureHandle(pHandle);
			if(m_ThrowAfter)
				throw std::bad_alloc();
			return Result;
		}
	};

	class CCompletion : public IHttpRequest::IProgressCallback
	{
	public:
		int m_Calls = 0;
		bool m_Throw = false;
		EHttpState m_Observed = EHttpState::QUEUED;
		std::function<void()> m_Action;
		void OnProgress() override {}
		void OnCompletion(EHttpState State) override
		{
			++m_Calls;
			m_Observed = State;
			if(m_Action)
				m_Action();
			if(m_Throw)
				throw std::bad_alloc();
		}
	};

	class HttpScheduler : public ::testing::Test
	{
	protected:
		CHttpCurlSchedulerTestPeer m_Http;
		void SetUp() override { ASSERT_TRUE(m_Http.Ready()); }
		std::shared_ptr<CPreparedRequest> Submit(const char *pUrl = "https://scheduler.test/body")
		{
			auto pRequest = std::make_shared<CPreparedRequest>(pUrl);
			m_Http.Run(pRequest);
			return pRequest;
		}
	};

	class HttpDohFallback : public HttpScheduler
	{
	protected:
		static constexpr const char *DDNET_URL = "https://ddnet.org/players/?json2=a";
		const std::chrono::steady_clock::time_point m_Now{};
		CScopedHttpEnvironmentVariable m_NoProxy{"no_proxy"};

		void SetUp() override
		{
			HttpScheduler::SetUp();
			ASSERT_EQ(m_NoProxy.Set("*"), 0);
		}
	};
}

TEST_F(HttpDohFallback, ReplacesFailedHandleAndPublishesOnlyTheFinalError)
{
	static thread_local int s_CleanupCalls;
	s_CleanupCalls = 0;
	m_Http.SetEasyCleanup([](CURL *pHandle) {
		++s_CleanupCalls;
		curl_easy_cleanup(pHandle);
	});

	auto pRequest = std::make_shared<CPreparedRequest>(DDNET_URL);
	pRequest->Proxy("");
	pRequest->PostJson("{}");
	pRequest->Header("X-Test: kept");
	auto pCompletion = std::make_shared<CCompletion>();
	pRequest->SetProgressCallback(pCompletion);
	m_Http.Run(pRequest);
	ASSERT_TRUE(m_Http.Pump(m_Now));
	EXPECT_EQ(CHttpRequestCurlTestPeer::DnsShare(*pRequest), nullptr);
	const auto *pHeaders = CHttpRequestCurlTestPeer::RequestHeaders(*pRequest);
	ASSERT_NE(pHeaders, nullptr);

	ASSERT_TRUE(m_Http.Complete(pRequest.get(), CURLE_COULDNT_RESOLVE_HOST, m_Now));
	EXPECT_EQ(s_CleanupCalls, 1);
	EXPECT_EQ(pRequest->State(), EHttpState::RUNNING);
	EXPECT_EQ(pCompletion->m_Calls, 0);
	EXPECT_EQ(pRequest->m_ConfigureCalls, 2);
	EXPECT_EQ(m_Http.RunningForHost("ddnet.org"), 1u);
	EXPECT_NE(CHttpRequestCurlTestPeer::DnsShare(*pRequest), nullptr);
	const auto *pBootstrap = CHttpRequestCurlTestPeer::DnsBootstrap(*pRequest);
	ASSERT_NE(pBootstrap, nullptr);
	EXPECT_STREQ(pBootstrap->data, "dns.alidns.com:443:223.5.5.5,223.6.6.6");
	EXPECT_EQ(CHttpRequestCurlTestPeer::RequestHeaders(*pRequest), pHeaders);
	ASSERT_NE(pHeaders->next, nullptr);
	EXPECT_STREQ(pHeaders->next->data, "Content-Type: application/json");
	EXPECT_EQ(pHeaders->next->next, nullptr);

	ASSERT_TRUE(m_Http.Complete(pRequest.get(), CURLE_COULDNT_RESOLVE_HOST, m_Now));
	EXPECT_EQ(s_CleanupCalls, 2);
	EXPECT_EQ(pRequest->State(), EHttpState::ERROR);
	EXPECT_EQ(pCompletion->m_Calls, 1);
	EXPECT_EQ(pRequest->m_ConfigureCalls, 2);
	EXPECT_EQ(m_Http.Running(), 0u);
	EXPECT_EQ(CHttpRequestCurlTestPeer::DnsShare(*pRequest), nullptr);
	EXPECT_EQ(CHttpRequestCurlTestPeer::DnsBootstrap(*pRequest), nullptr);

	auto pNext = Submit(DDNET_URL);
	ASSERT_TRUE(m_Http.Pump(m_Now));
	EXPECT_EQ(CHttpRequestCurlTestPeer::DnsShare(*pNext), nullptr);
}

TEST_F(HttpDohFallback, CancelledRequestDoesNotRetry)
{
	auto pRequest = Submit(DDNET_URL);
	ASSERT_TRUE(m_Http.Pump(m_Now));
	pRequest->Abort();
	ASSERT_TRUE(m_Http.Complete(pRequest.get(), CURLE_COULDNT_RESOLVE_HOST, m_Now));
	EXPECT_EQ(pRequest->State(), EHttpState::ABORTED);
	EXPECT_EQ(pRequest->m_ConfigureCalls, 1);
	EXPECT_EQ(m_Http.Running(), 0u);
}

TEST_F(HttpDohFallback, AnEnvironmentProxyRoutePreventsRetry)
{
	CScopedHttpEnvironmentVariable Proxy("https_proxy");
	ASSERT_EQ(Proxy.Set("socks5://proxy.test:1080"), 0);
	ASSERT_EQ(m_NoProxy.Set("unrelated.test"), 0);

	auto pRequest = Submit(DDNET_URL);
	ASSERT_TRUE(m_Http.Pump(m_Now));
	ASSERT_TRUE(m_Http.Complete(pRequest.get(), CURLE_COULDNT_RESOLVE_HOST, m_Now));
	EXPECT_EQ(pRequest->State(), EHttpState::ERROR);
	EXPECT_EQ(pRequest->m_ConfigureCalls, 1);
}

TEST_F(HttpDohFallback, EnvironmentBypassMustAlsoCoverTheDohResolver)
{
	CScopedHttpEnvironmentVariable Proxy("https_proxy");
	ASSERT_EQ(Proxy.Set("socks5://proxy.test:1080"), 0);

	ASSERT_EQ(m_NoProxy.Set("ddnet.org"), 0);
	auto pProxiedResolver = Submit(DDNET_URL);
	ASSERT_TRUE(m_Http.Pump(m_Now));
	ASSERT_TRUE(m_Http.Complete(pProxiedResolver.get(), CURLE_COULDNT_RESOLVE_HOST, m_Now));
	EXPECT_EQ(pProxiedResolver->State(), EHttpState::ERROR);
	EXPECT_EQ(pProxiedResolver->m_ConfigureCalls, 1);

	ASSERT_EQ(m_NoProxy.Set("ddnet.org,dns.alidns.com"), 0);
	auto pDirect = Submit(DDNET_URL);
	ASSERT_TRUE(m_Http.Pump(m_Now));
	ASSERT_TRUE(m_Http.Complete(pDirect.get(), CURLE_COULDNT_RESOLVE_HOST, m_Now));
	EXPECT_EQ(pDirect->State(), EHttpState::RUNNING);
	EXPECT_NE(CHttpRequestCurlTestPeer::DnsShare(*pDirect), nullptr);
}

TEST_F(HttpDohFallback, UnlistedUrlOnTheSameHostCannotRetry)
{
	auto pRequest = Submit("https://ddnet.org/players/?json=a");
	ASSERT_TRUE(m_Http.Pump(m_Now));
	ASSERT_TRUE(m_Http.Complete(pRequest.get(), CURLE_COULDNT_RESOLVE_HOST, m_Now));
	EXPECT_EQ(pRequest->State(), EHttpState::ERROR);
	EXPECT_EQ(pRequest->m_ConfigureCalls, 1);
}

TEST_F(HttpDohFallback, SuccessfulRetryRemembersOnlyAllowlistedRequestsOnTheSameHost)
{
	auto pFirst = Submit(DDNET_URL);
	ASSERT_TRUE(m_Http.Pump(m_Now));
	ASSERT_TRUE(m_Http.Complete(pFirst.get(), CURLE_COULDNT_RESOLVE_HOST, m_Now));
	ASSERT_TRUE(m_Http.Complete(pFirst.get(), CURLE_OK, m_Now));
	ASSERT_EQ(pFirst->State(), EHttpState::DONE);

	auto pSameHost = Submit("https://ddnet.org/players/?json2=b");
	auto pOtherPath = Submit("https://ddnet.org/about/");
	auto pOtherHost = Submit("https://ddstats.tw/player/json?player=a");
	auto pProxy = std::make_shared<CPreparedRequest>(DDNET_URL);
	pProxy->Proxy("socks5://proxy.test:1080");
	m_Http.Run(pProxy);
	ASSERT_TRUE(m_Http.Pump(m_Now + std::chrono::seconds(119)));
	EXPECT_NE(CHttpRequestCurlTestPeer::DnsShare(*pSameHost), nullptr);
	EXPECT_EQ(CHttpRequestCurlTestPeer::DnsShare(*pOtherPath), nullptr);
	EXPECT_EQ(CHttpRequestCurlTestPeer::DnsShare(*pOtherHost), nullptr);
	EXPECT_EQ(CHttpRequestCurlTestPeer::DnsShare(*pProxy), nullptr);
	ASSERT_TRUE(m_Http.Complete(pProxy.get(), CURLE_COULDNT_RESOLVE_HOST, m_Now));
	EXPECT_EQ(pProxy->State(), EHttpState::ERROR);
	EXPECT_EQ(pProxy->m_ConfigureCalls, 1);

	// 记忆期直接走 DoH 的请求只执行一次。
	ASSERT_TRUE(m_Http.Complete(pSameHost.get(), CURLE_COULDNT_RESOLVE_HOST, m_Now + std::chrono::seconds(119)));
	EXPECT_EQ(pSameHost->State(), EHttpState::ERROR);
	EXPECT_EQ(pSameHost->m_ConfigureCalls, 1);
}

TEST_F(HttpDohFallback, RememberedSuccessDoesNotExtendTheWindow)
{
	auto pFirst = Submit(DDNET_URL);
	ASSERT_TRUE(m_Http.Pump(m_Now));
	ASSERT_TRUE(m_Http.Complete(pFirst.get(), CURLE_COULDNT_RESOLVE_HOST, m_Now));
	ASSERT_TRUE(m_Http.Complete(pFirst.get(), CURLE_OK, m_Now));
	ASSERT_EQ(pFirst->State(), EHttpState::DONE);

	auto pRemembered = Submit(DDNET_URL);
	const auto BeforeExpiry = m_Now + std::chrono::seconds(119);
	ASSERT_TRUE(m_Http.Pump(BeforeExpiry));
	ASSERT_NE(CHttpRequestCurlTestPeer::DnsShare(*pRemembered), nullptr);
	ASSERT_TRUE(m_Http.Complete(pRemembered.get(), CURLE_OK, BeforeExpiry));
	EXPECT_EQ(pRemembered->State(), EHttpState::DONE);

	auto pExpired = Submit(DDNET_URL);
	ASSERT_TRUE(m_Http.Pump(m_Now + std::chrono::seconds(120)));
	EXPECT_EQ(CHttpRequestCurlTestPeer::DnsShare(*pExpired), nullptr);
}

TEST_F(HttpDohFallback, FailedRetryPreparationReleasesDnsAndTheCandidateFile)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	auto pRequest = std::make_shared<CPreparedRequest>(DDNET_URL);
	pRequest->WriteToFile(pStorage.get(), "score.json", IStorage::TYPE_SAVE);
	m_Http.Run(pRequest);
	ASSERT_TRUE(m_Http.Pump(m_Now));
	ASSERT_TRUE(fs_is_file(pRequest->TemporaryPath().c_str()));

	pRequest->m_ThrowAfter = true;
	ASSERT_TRUE(m_Http.Complete(pRequest.get(), CURLE_COULDNT_RESOLVE_HOST, m_Now));
	EXPECT_EQ(pRequest->m_ConfigureCalls, 2);
	EXPECT_EQ(pRequest->State(), EHttpState::ERROR);
	EXPECT_EQ(m_Http.Running(), 0u);
	EXPECT_EQ(CHttpRequestCurlTestPeer::DnsShare(*pRequest), nullptr);
	EXPECT_EQ(CHttpRequestCurlTestPeer::DnsBootstrap(*pRequest), nullptr);
	EXPECT_FALSE(fs_is_file(pRequest->TemporaryPath().c_str()));
}

TEST_F(HttpScheduler, DuplicateQueuedOrRunningSubmissionDoesNotStartAnotherTransfer)
{
	auto pRequest = Submit();
	m_Http.Run(pRequest);
	ASSERT_EQ(m_Http.Pending().size(), 1u);
	ASSERT_TRUE(m_Http.Pump());
	EXPECT_EQ(pRequest->State(), EHttpState::RUNNING);
	EXPECT_EQ(pRequest->m_ConfigureCalls, 1);
	m_Http.Run(pRequest);
	EXPECT_TRUE(m_Http.Pending().empty());
	EXPECT_EQ(m_Http.Running(), 1u);
}

TEST_F(HttpScheduler, PreviouslyCancelledRequestCompletesWithoutConfiguringTransport)
{
	auto pRequest = std::make_shared<CPreparedRequest>();
	pRequest->Abort();
	m_Http.Run(pRequest);
	ASSERT_TRUE(m_Http.Pump());
	EXPECT_EQ(pRequest->State(), EHttpState::ABORTED);
	EXPECT_EQ(pRequest->m_ConfigureCalls, 0);
	EXPECT_EQ(m_Http.Running(), 0u);
}

TEST_F(HttpScheduler, RequestIsTrackedBeforeExternalConfigurationBegins)
{
	auto pRequest = std::make_shared<CPreparedRequest>();
	bool Tracked = false;
	pRequest->m_PrepareAction = [&] { Tracked = m_Http.Tracked(pRequest.get()); };
	m_Http.Run(pRequest);
	ASSERT_TRUE(m_Http.Pump());
	EXPECT_TRUE(Tracked);
	EXPECT_EQ(pRequest->State(), EHttpState::RUNNING);
}

TEST_F(HttpScheduler, ConfigurationExceptionFailsOneRequestAndContinuesTheBatch)
{
	auto pFailed = std::make_shared<CPreparedRequest>();
	pFailed->m_ThrowBefore = true;
	auto pConsumer = std::make_shared<CCompletion>();
	pFailed->SetProgressCallback(pConsumer);
	m_Http.Run(pFailed);
	auto pNext = Submit();
	EXPECT_NO_THROW(EXPECT_TRUE(m_Http.Pump()));
	EXPECT_EQ(pFailed->State(), EHttpState::ERROR);
	EXPECT_EQ(pConsumer->m_Observed, EHttpState::ERROR);
	EXPECT_EQ(pConsumer->m_Calls, 1);
	EXPECT_FALSE(m_Http.Tracked(pFailed.get()));
	EXPECT_EQ(pNext->State(), EHttpState::RUNNING);
	EXPECT_EQ(m_Http.RunningForHost("scheduler.test"), 1u);
}

TEST_F(HttpScheduler, EasyHandleCreationFailureLeavesOtherRequestsRunning)
{
	auto pRunning = Submit();
	ASSERT_TRUE(m_Http.Pump());
	ASSERT_EQ(pRunning->State(), EHttpState::RUNNING);

	static thread_local bool FailNext;
	m_Http.SetEasyInit([]() -> CURL * {
		return std::exchange(FailNext, false) ? nullptr : curl_easy_init();
	});
	FailNext = true;
	auto pFailed = Submit();
	auto pNext = Submit();
	ASSERT_TRUE(m_Http.Pump());

	EXPECT_EQ(pFailed->State(), EHttpState::ERROR);
	EXPECT_EQ(pFailed->m_ConfigureCalls, 0);
	EXPECT_EQ(pRunning->State(), EHttpState::RUNNING);
	EXPECT_EQ(pNext->State(), EHttpState::RUNNING);
	EXPECT_EQ(m_Http.Running(), 2u);
}

TEST_F(HttpScheduler, ConfigurationFalsePublishesLocalError)
{
	auto pRequest = std::make_shared<CPreparedRequest>();
	pRequest->m_ConfigureFails = true;
	m_Http.Run(pRequest);
	ASSERT_TRUE(m_Http.Pump());
	EXPECT_EQ(pRequest->State(), EHttpState::ERROR);
	EXPECT_FALSE(m_Http.Tracked(pRequest.get()));
	EXPECT_TRUE(m_Http.Pending().empty());
}

TEST_F(HttpScheduler, CancellationDuringFailedPreparationTakesPriority)
{
	auto pRequest = std::make_shared<CPreparedRequest>();
	pRequest->m_ThrowBefore = true;
	pRequest->m_PrepareAction = [pRawRequest = pRequest.get()] { pRawRequest->Abort(); };
	m_Http.Run(pRequest);
	ASSERT_TRUE(m_Http.Pump());
	EXPECT_EQ(pRequest->State(), EHttpState::ABORTED);
	EXPECT_FALSE(m_Http.Tracked(pRequest.get()));
}

TEST_F(HttpScheduler, KnownFileDigestCompletesWithoutOpeningAnotherTransfer)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	IOHANDLE File = pStorage->OpenFile("cached.bin", IOFLAG_WRITE, IStorage::TYPE_SAVE);
	ASSERT_NE(File, nullptr);
	EXPECT_EQ(io_write(File, "cached", 6), 6u);
	EXPECT_EQ(io_close(File), 0);
	auto pRequest = std::make_shared<CPreparedRequest>();
	pRequest->WriteToFile(pStorage.get(), "cached.bin", IStorage::TYPE_SAVE);
	pRequest->ExpectSha256(sha256("cached", 6));
	auto pConsumer = std::make_shared<CCompletion>();
	pRequest->SetProgressCallback(pConsumer);
	m_Http.Run(pRequest);
	ASSERT_TRUE(m_Http.Pump());
	EXPECT_EQ(pRequest->State(), EHttpState::DONE);
	EXPECT_EQ(pRequest->m_ConfigureCalls, 0);
	EXPECT_EQ(pConsumer->m_Calls, 1);
	EXPECT_EQ(pConsumer->m_Observed, EHttpState::DONE);
	EXPECT_EQ(m_Http.Running(), 0u);
}

TEST_F(HttpScheduler, ExceptionAfterOpeningCandidateClosesAndRemovesIt)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	auto pRequest = std::make_shared<CPreparedRequest>();
	pRequest->WriteToFile(pStorage.get(), "download.bin", IStorage::TYPE_SAVE);
	pRequest->m_ThrowAfter = true;
	m_Http.Run(pRequest);
	EXPECT_NO_THROW(EXPECT_TRUE(m_Http.Pump()));
	EXPECT_EQ(pRequest->State(), EHttpState::ERROR);
	EXPECT_FALSE(fs_is_file(pRequest->TemporaryPath().c_str()));
	EXPECT_FALSE(m_Http.Tracked(pRequest.get()));
}

TEST_F(HttpScheduler, PerHostLimitDefersOnlyThatHostAndCancellationReleasesCapacity)
{
	std::vector<std::shared_ptr<CPreparedRequest>> vpRequests;
	for(int Index = 0; Index < 9; ++Index)
		vpRequests.push_back(Submit());
	auto pOther = Submit("https://other.test/body");
	ASSERT_TRUE(m_Http.Pump());
	EXPECT_EQ(m_Http.RunningForHost("scheduler.test"), 8u);
	EXPECT_EQ(pOther->State(), EHttpState::RUNNING);
	EXPECT_EQ(vpRequests.back()->State(), EHttpState::QUEUED);
	vpRequests.front()->Abort();
	m_Http.Cancel();
	EXPECT_EQ(vpRequests.front()->State(), EHttpState::ABORTED);
	EXPECT_EQ(m_Http.RunningForHost("scheduler.test"), 7u);
	ASSERT_TRUE(m_Http.Pump());
	EXPECT_EQ(vpRequests.back()->State(), EHttpState::RUNNING);
	EXPECT_EQ(m_Http.RunningForHost("scheduler.test"), 8u);
}

TEST_F(HttpScheduler, GlobalLimitDefersSeventeenthRequestAcrossDifferentHosts)
{
	std::vector<std::shared_ptr<CPreparedRequest>> vpRequests;
	for(int Index = 0; Index < 17; ++Index)
	{
		const std::string Url = "https://host" + std::to_string(Index) + ".test/body";
		vpRequests.push_back(Submit(Url.c_str()));
	}
	ASSERT_TRUE(m_Http.Pump());
	EXPECT_EQ(m_Http.Running(), 16u);
	EXPECT_EQ(vpRequests.back()->State(), EHttpState::QUEUED);
	EXPECT_EQ(vpRequests.back()->m_ConfigureCalls, 0);
	vpRequests.front()->Abort();
	m_Http.Cancel();
	ASSERT_TRUE(m_Http.Pump());
	EXPECT_EQ(vpRequests.back()->State(), EHttpState::RUNNING);
	EXPECT_EQ(m_Http.Running(), 16u);
}

TEST_F(HttpScheduler, DeferredRequestsRetainPriorityOverLaterSubmissions)
{
	std::vector<std::shared_ptr<CPreparedRequest>> vpRequests;
	for(int Index = 0; Index < 10; ++Index)
		vpRequests.push_back(Submit());
	ASSERT_TRUE(m_Http.Pump());
	auto pNewest = Submit();
	vpRequests.front()->Abort();
	m_Http.Cancel();
	ASSERT_TRUE(m_Http.Pump());
	EXPECT_EQ(vpRequests[8]->State(), EHttpState::RUNNING);
	const auto Pending = m_Http.Pending();
	ASSERT_EQ(Pending.size(), 2u);
	EXPECT_EQ(Pending[0], vpRequests[9]);
	EXPECT_EQ(Pending[1], pNewest);
}

TEST_F(HttpScheduler, CancelledDeferredRequestCompletesWhileHostRemainsFull)
{
	for(int Index = 0; Index < 8; ++Index)
		Submit();
	auto pDeferred = Submit();
	ASSERT_TRUE(m_Http.Pump());
	pDeferred->Abort();
	ASSERT_TRUE(m_Http.Pump());
	EXPECT_EQ(pDeferred->State(), EHttpState::ABORTED);
	EXPECT_EQ(pDeferred->m_ConfigureCalls, 0);
	EXPECT_TRUE(m_Http.Pending().empty());
	EXPECT_EQ(m_Http.Running(), 8u);
}

TEST_F(HttpScheduler, CompletedRequestCannotBeResubmittedOrNotifyTwice)
{
	auto pRequest = Submit();
	auto pConsumer = std::make_shared<CCompletion>();
	pRequest->SetProgressCallback(pConsumer);
	ASSERT_TRUE(m_Http.Pump());
	pRequest->Abort();
	m_Http.Cancel();
	m_Http.Run(pRequest);
	EXPECT_TRUE(m_Http.Pending().empty());
	EXPECT_EQ(pConsumer->m_Calls, 1);
	EXPECT_EQ(pRequest->m_ConfigureCalls, 1);
	EXPECT_EQ(pRequest->State(), EHttpState::ABORTED);
}

TEST_F(HttpScheduler, ShutdownCompletesRunningDeferredAndNewPendingRequests)
{
	std::vector<std::shared_ptr<CPreparedRequest>> vpRequests;
	for(int Index = 0; Index < 9; ++Index)
		vpRequests.push_back(Submit());
	ASSERT_TRUE(m_Http.Pump());
	vpRequests.push_back(Submit("https://another.test/body"));
	m_Http.Drain();
	for(const auto &pRequest : vpRequests)
		EXPECT_EQ(pRequest->State(), EHttpState::ABORTED);
	EXPECT_TRUE(m_Http.Pending().empty());
	EXPECT_EQ(m_Http.Running(), 0u);
}

TEST(HttpSchedulerFailure, PollFailureCompletesRequestsAndReleasesTransport)
{
	ASSERT_TRUE(WaitForAsyncIo([] {
		struct CProbe
		{
			CHttpCurl m_Http;
			std::shared_ptr<CPreparedRequest> m_pActive = std::make_shared<CPreparedRequest>();
			std::shared_ptr<CPreparedRequest> m_pPending = std::make_shared<CPreparedRequest>();
			int m_Polls = 0;
			EHttpState m_ActiveAtFailure = EHttpState::QUEUED;
			int m_CleanupOrder = 0;
			int m_EasyCleanup = 0;
			int m_MultiCleanup = 0;
			int m_GlobalCleanup = 0;
		};
		CProbe Probe;
		static thread_local CProbe *pProbe;
		pProbe = &Probe;
		auto pCompletion = std::make_shared<CCompletion>();
		Probe.m_pActive->SetProgressCallback(pCompletion);

		CHttpCurlSchedulerTestPeer::RunWithTransportHooks(Probe.m_Http, [](CURLM *, curl_waitfd *, unsigned int, int, int *pEvents) {
			*pEvents = 0;
			if(++pProbe->m_Polls == 1)
			{
				// 首轮只入队，perform 尚无活动传输。下一轮在 perform 前模拟轮询失败。
				pProbe->m_Http.Run(pProbe->m_pActive);
				return CURLM_OK;
			}
			pProbe->m_ActiveAtFailure = pProbe->m_pActive->State();
			pProbe->m_Http.Run(pProbe->m_pPending);
			return CURLM_INTERNAL_ERROR; }, [](CURL *pHandle) {
				pProbe->m_EasyCleanup = ++pProbe->m_CleanupOrder;
				curl_easy_cleanup(pHandle); }, [](CURLM *pHandle) {
				pProbe->m_MultiCleanup = ++pProbe->m_CleanupOrder;
				return curl_multi_cleanup(pHandle); }, [] {
				pProbe->m_GlobalCleanup = ++pProbe->m_CleanupOrder;
				curl_global_cleanup(); });
		pProbe = nullptr;

		EXPECT_EQ(Probe.m_ActiveAtFailure, EHttpState::RUNNING);
		EXPECT_EQ(Probe.m_pActive->State(), EHttpState::ABORTED);
		EXPECT_EQ(Probe.m_pPending->State(), EHttpState::ABORTED);
		EXPECT_EQ(Probe.m_pPending->m_ConfigureCalls, 0);
		EXPECT_EQ(pCompletion->m_Calls, 1);
		EXPECT_EQ(Probe.m_EasyCleanup, 1);
		EXPECT_EQ(Probe.m_MultiCleanup, 2);
		EXPECT_EQ(Probe.m_GlobalCleanup, 3);
		EXPECT_EQ(Probe.m_CleanupOrder, 3);
	}));
}

TEST_F(HttpScheduler, FailedPreparationConsumerCanSubmitAnotherRequest)
{
	auto pFailed = std::make_shared<CPreparedRequest>();
	pFailed->m_ThrowBefore = true;
	auto pNext = std::make_shared<CPreparedRequest>();
	auto pConsumer = std::make_shared<CCompletion>();
	pConsumer->m_Action = [this, pNext] { m_Http.Run(pNext); };
	pFailed->SetProgressCallback(pConsumer);
	m_Http.Run(pFailed);
	ASSERT_TRUE(m_Http.Pump());
	EXPECT_EQ(pFailed->State(), EHttpState::ERROR);
	ASSERT_EQ(m_Http.Pending().size(), 1u);
	ASSERT_TRUE(m_Http.Pump());
	EXPECT_EQ(pNext->State(), EHttpState::RUNNING);
}

TEST_F(HttpScheduler, ConsumerExceptionDoesNotRepeatFailedPreparationOrStopFollowingRequest)
{
	auto pFailed = std::make_shared<CPreparedRequest>();
	pFailed->m_ThrowBefore = true;
	auto pConsumer = std::make_shared<CCompletion>();
	pConsumer->m_Throw = true;
	pFailed->SetProgressCallback(pConsumer);
	m_Http.Run(pFailed);
	auto pNext = Submit();
	ASSERT_TRUE(m_Http.Pump());
	EXPECT_EQ(pFailed->State(), EHttpState::ERROR);
	EXPECT_EQ(pConsumer->m_Calls, 1);
	EXPECT_EQ(pFailed->m_ConfigureCalls, 1);
	EXPECT_EQ(pNext->State(), EHttpState::RUNNING);
}

TEST(HttpSchedulerReentry, RejectedCompletionCanSubmitAnotherRequestWithoutHoldingQueueLock)
{
	ASSERT_TRUE(WaitForAsyncIo([] {
		CHttpCurlSchedulerTestPeer Http;
		ASSERT_TRUE(Http.Ready());
		Http.RejectNewRequests();
		auto pFirst = std::make_shared<CPreparedRequest>();
		auto pSecond = std::make_shared<CPreparedRequest>();
		auto pConsumer = std::make_shared<CCompletion>();
		pConsumer->m_Action = [&Http, pSecond] { Http.Run(pSecond); };
		pFirst->SetProgressCallback(pConsumer);
		Http.Run(pFirst);
		EXPECT_EQ(pFirst->State(), EHttpState::ABORTED);
		EXPECT_EQ(pSecond->State(), EHttpState::ABORTED);
		EXPECT_EQ(pConsumer->m_Calls, 1);
	}));
}

TEST(HttpSchedulerReentry, PendingShutdownCompletionCanSubmitAnotherRequest)
{
	ASSERT_TRUE(WaitForAsyncIo([] {
		CHttpCurlSchedulerTestPeer Http;
		ASSERT_TRUE(Http.Ready());
		auto pFirst = std::make_shared<CPreparedRequest>();
		auto pSecond = std::make_shared<CPreparedRequest>();
		auto pConsumer = std::make_shared<CCompletion>();
		pConsumer->m_Action = [&Http, pSecond] { Http.Run(pSecond); };
		pFirst->SetProgressCallback(pConsumer);
		Http.Run(pFirst);
		Http.Drain();
		EXPECT_EQ(pFirst->State(), EHttpState::ABORTED);
		EXPECT_EQ(pSecond->State(), EHttpState::ABORTED);
		EXPECT_EQ(pConsumer->m_Calls, 1);
		EXPECT_TRUE(Http.Pending().empty());
	}));
}

TEST(HttpSchedulerReentry, RunningShutdownCompletionCanSubmitAnotherRequest)
{
	ASSERT_TRUE(WaitForAsyncIo([] {
		CHttpCurlSchedulerTestPeer Http;
		ASSERT_TRUE(Http.Ready());
		auto pFirst = std::make_shared<CPreparedRequest>();
		auto pSecond = std::make_shared<CPreparedRequest>();
		auto pConsumer = std::make_shared<CCompletion>();
		pConsumer->m_Action = [&Http, pSecond] { Http.Run(pSecond); };
		pFirst->SetProgressCallback(pConsumer);
		Http.Run(pFirst);
		ASSERT_TRUE(Http.Pump());
		Http.Drain();
		EXPECT_EQ(pFirst->State(), EHttpState::ABORTED);
		EXPECT_EQ(pSecond->State(), EHttpState::ABORTED);
		EXPECT_EQ(Http.Running(), 0u);
		EXPECT_EQ(pConsumer->m_Calls, 1);
	}));
}
#else
#include <engine/shared/http_emscripten.h>
#include <engine/storage.h>

#include <emscripten/emscripten.h>
#include <test/test.h>

#include <chrono>
#include <memory>

namespace
{
	bool WaitForRequest(const IHttpRequest &Request)
	{
		const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		while(!Request.Done() && std::chrono::steady_clock::now() < Deadline)
			emscripten_sleep(1);
		return Request.Done();
	}
}

TEST(HttpEmscriptenScheduler, CancelledRequestWithMatchingCacheCompletesAborted)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	IOHANDLE File = pStorage->OpenFile("cached.bin", IOFLAG_WRITE, IStorage::TYPE_SAVE);
	ASSERT_NE(File, nullptr);
	EXPECT_EQ(io_write(File, "cached", 6), 6u);
	ASSERT_EQ(io_close(File), 0);

	CHttpEmscripten Http;
	ASSERT_TRUE(Http.Init(std::chrono::milliseconds(0)));
	std::shared_ptr<IHttpRequest> pRequest = HttpGetFile("data:application/octet-stream,unused", pStorage.get(), "cached.bin", IStorage::TYPE_SAVE);
	pRequest->ExpectSha256(sha256("cached", 6));
	pRequest->Abort();
	Http.Run(pRequest);

	ASSERT_TRUE(WaitForRequest(*pRequest));
	EXPECT_EQ(pRequest->State(), EHttpState::ABORTED);
	EXPECT_TRUE(pStorage->FileExists("cached.bin", IStorage::TYPE_SAVE));
}

TEST(HttpEmscriptenScheduler, UnopenableDestinationCompletesWithError)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	IOHANDLE File = pStorage->OpenFile("blocked", IOFLAG_WRITE, IStorage::TYPE_SAVE);
	ASSERT_NE(File, nullptr);
	ASSERT_EQ(io_close(File), 0);

	CHttpEmscripten Http;
	ASSERT_TRUE(Http.Init(std::chrono::milliseconds(0)));
	std::shared_ptr<IHttpRequest> pRequest = HttpGetFile("data:application/octet-stream,unused", pStorage.get(), "blocked/response.bin", IStorage::TYPE_SAVE);
	Http.Run(pRequest);

	ASSERT_TRUE(WaitForRequest(*pRequest));
	EXPECT_EQ(pRequest->State(), EHttpState::ERROR);
}
#endif
