#include <base/fs.h>

#include <game/client/components/qmclient/custom_community_info.h>

#include <gtest/gtest.h>
#include <test/support/info_download_response.h>
#include <test/support/serverbrowser_fixture.h>
#include <test/test.h>

#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <utility>

namespace
{
	class QmCustomCommunityCacheDownload : public ServerBrowserTests::CServerBrowserFixture
	{
	protected:
		CTestInfo m_TestInfo;
		std::unique_ptr<IStorage> m_pStorage;
		CInfoDownloadTestEngine m_Engine;
		CCompletionEvent m_Wake;
		CQmCustomCommunityRefresh m_Refresh;
		using ESource = CQmCustomCommunityRefresh::ESource;

		static std::string Body(const char *pId)
		{
			return std::string(R"({"location":"eu","communities":[{"id":")") + pId +
			       R"(","name":"Custom","has_finishes":false,"icon":{"sha256":"0000000000000000000000000000000000000000000000000000000000000000","url":"https://community.test/icon"},"servers":[{"name":"Country","flagId":1,"servers":{"Race":["127.0.0.1:8302"]}}]}]})";
		}
		const std::string m_Old = Body("old");
		const std::string m_New = Body("new");
		void SetUp() override
		{
			CServerBrowserFixture::SetUp();
			m_pStorage = m_TestInfo.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			ASSERT_TRUE(qm_storage::EnsureStorageLayout(m_pStorage.get()));
			CServerBrowserTestAccess::SetStorage(m_Browser, m_pStorage.get());
			ASSERT_NO_FATAL_FAILURE(WriteInfoDownloadCache(m_pStorage.get(), QMCLIENT_CUSTOM_COMMUNITIES_INFO_FILE, m_Old));
		}
		void TearDown() override
		{
			m_Refresh.Cancel(m_Browser);
			m_Engine.m_pWaiting.reset();
			CServerBrowserFixture::TearDown();
		}
		std::shared_ptr<CInfoDownloadTestRequest> Request()
		{
			return std::make_shared<CInfoDownloadTestRequest>(m_pStorage.get(), QMCLIENT_CUSTOM_COMMUNITIES_INFO_FILE);
		}
		std::string Cached() { return ReadInfoDownloadCache(m_pStorage.get(), QMCLIENT_CUSTOM_COMMUNITIES_INFO_FILE); }
		bool Begin(const std::shared_ptr<IHttpRequest> &pRequest = nullptr)
		{
			return QmBeginCustomCommunityInfo(m_Engine, m_Browser, m_pStorage.get(), pRequest, m_Wake.Signal());
		}
		std::optional<CServerBrowser::SInfoResult> Poll() { return m_Browser.PollCustomInfoUpdate(m_Engine); }
		ESource Pump() { return m_Refresh.Poll(m_Engine, m_Browser, m_pStorage.get(), m_Wake.Signal()); }
		const json_value *Accept(const std::shared_ptr<IHttpRequest> &pRequest = nullptr)
		{
			if(!Begin(pRequest))
				return nullptr;
			for(int Step = 0; Step < 2; ++Step)
			{
				m_Engine.Step();
				if(const auto Result = Poll())
					return Result->m_pInfo;
			}
			ADD_FAILURE() << "Custom community update did not settle";
			return nullptr;
		}
		void PublishBoth(bool OfficialFirst);
	};
}

TEST_F(QmCustomCommunityCacheDownload, StartupCacheIsReadAndParsedByWorkerBeforePublication)
{
	ASSERT_TRUE(Begin());
	EXPECT_FALSE(Poll());
	EXPECT_FALSE(m_Wake.Take());
	ASSERT_NO_FATAL_FAILURE(WriteInfoDownloadCache(m_pStorage.get(), QMCLIENT_CUSTOM_COMMUNITIES_INFO_FILE, m_New));
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
	while(!m_Wake.Take())
	{
		ASSERT_LT(std::chrono::steady_clock::now(), Deadline);
		std::this_thread::yield();
	}
	EXPECT_EQ(m_Browser.Community("new"), nullptr);
	const auto Result = Poll();
	ASSERT_TRUE(Result && Result->m_Changed && Result->m_pInfo);
	EXPECT_STREQ((*Result->m_pInfo)["communities"][0]["id"], "new");
	EXPECT_NE(m_Browser.Community("new"), nullptr);
	EXPECT_FALSE(Poll());
}

TEST_F(QmCustomCommunityCacheDownload, WorkerOnlyPreparesAndAcceptancePublishesTheCache)
{
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(m_New));
	ASSERT_TRUE(Begin(pRequest));
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	EXPECT_EQ(Cached(), m_Old);
	EXPECT_FALSE(Poll());
	EXPECT_EQ(Cached(), m_Old);
	EXPECT_TRUE(fs_is_file(pRequest->TemporaryPath()));
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	EXPECT_EQ(Cached(), m_New);
	EXPECT_EQ(m_Browser.Community("new"), nullptr);
	const auto Result = Poll();
	ASSERT_TRUE(Result && Result->m_pInfo);
	EXPECT_STREQ((*Result->m_pInfo)["communities"][0]["id"], "new");
	EXPECT_FALSE(fs_is_file(pRequest->TemporaryPath()));
}

TEST_F(QmCustomCommunityCacheDownload, InvalidResponseKeepsTheOldCacheAndDiscardsTheCandidate)
{
	ASSERT_NE(Accept(), nullptr);
	const auto *pOld = m_Browser.Community("old");
	ASSERT_NE(pOld, nullptr);
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish("{invalid"));
	EXPECT_EQ(Accept(pRequest), nullptr);
	EXPECT_EQ(Cached(), m_Old);
	EXPECT_EQ(m_Browser.Community("old"), pOld);
	EXPECT_EQ(pRequest->State(), EHttpState::ERROR);
	EXPECT_FALSE(fs_is_file(pRequest->TemporaryPath()));
}

TEST_F(QmCustomCommunityCacheDownload, MissingOrNonArrayCommunitiesKeepsTheOldCache)
{
	const char *apInvalidBodies[] = {
		"{}",
		R"({"communities":null})",
		R"({"communities":{}})",
		R"({"communities":"none"})",
		R"({"communities":0})",
		R"({"communities":false})",
	};
	for(const char *pBody : apInvalidBodies)
	{
		SCOPED_TRACE(pBody);
		auto pRequest = Request();
		ASSERT_NO_FATAL_FAILURE(pRequest->Finish(pBody));
		ASSERT_EQ(pRequest->State(), EHttpState::DONE);
		EXPECT_EQ(Accept(pRequest), nullptr);
		EXPECT_EQ(Cached(), m_Old);
		EXPECT_EQ(pRequest->State(), EHttpState::ERROR);
		EXPECT_FALSE(fs_is_file(pRequest->TemporaryPath()));
	}
}

TEST_F(QmCustomCommunityCacheDownload, CacheObjectWithoutArrayDoesNotAuthorizeIdenticalDownload)
{
	ASSERT_NO_FATAL_FAILURE(WriteInfoDownloadCache(m_pStorage.get(), QMCLIENT_CUSTOM_COMMUNITIES_INFO_FILE, "{}"));
	ASSERT_NE(Accept(), nullptr);
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish("{}"));
	EXPECT_EQ(Accept(pRequest), nullptr);
	EXPECT_EQ(pRequest->State(), EHttpState::ERROR);
	EXPECT_EQ(Cached(), "{}");
}

TEST_F(QmCustomCommunityCacheDownload, EmptyCommunitiesArrayReplacesTheOldCache)
{
	ASSERT_NE(Accept(), nullptr);
	const std::string Empty = R"({"communities":[]})";
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(Empty));
	const auto *pInfo = Accept(pRequest);
	ASSERT_NE(pInfo, nullptr);
	const json_value &Communities = (*pInfo)["communities"];
	ASSERT_EQ(Communities.type, json_array);
	EXPECT_EQ(Communities.u.array.length, 0u);
	EXPECT_EQ(m_Browser.Community("old"), nullptr);
	EXPECT_EQ(Cached(), Empty);
	EXPECT_FALSE(fs_is_file(pRequest->TemporaryPath()));
}

TEST_F(QmCustomCommunityCacheDownload, FailedRenameDoesNotPublishThePreparedInfo)
{
	ASSERT_NE(Accept(), nullptr);
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(m_New));
	ASSERT_TRUE(Begin(pRequest));
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	EXPECT_FALSE(Poll());
	ASSERT_EQ(fs_remove(pRequest->TemporaryPath()), 0);
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	const auto Result = Poll();
	ASSERT_TRUE(Result);
	EXPECT_EQ(Result->m_pInfo, nullptr);
	EXPECT_EQ(pRequest->State(), EHttpState::ERROR);
	EXPECT_EQ(Cached(), m_Old);
	EXPECT_NE(m_Browser.Community("old"), nullptr);
	EXPECT_EQ(m_Browser.Community("new"), nullptr);
}

TEST_F(QmCustomCommunityCacheDownload, ClosedPoolDiscardsTheCandidateAndNextRequestCanPublish)
{
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(m_New));
	const std::string TemporaryPath = pRequest->TemporaryPath();
	m_Engine.m_Reject = true;
	EXPECT_FALSE(Begin(pRequest));
	EXPECT_FALSE(fs_is_file(TemporaryPath.c_str()));
	EXPECT_EQ(Cached(), m_Old);
	m_Engine.m_Reject = false;
	auto pRetry = Request();
	ASSERT_NO_FATAL_FAILURE(pRetry->Finish(m_New));
	ASSERT_NE(Accept(pRetry), nullptr);
	EXPECT_EQ(Cached(), m_New);
}

TEST_F(QmCustomCommunityCacheDownload, RejectedFileJobCannotReplaceTheVisibleCache)
{
	ASSERT_NE(Accept(), nullptr);
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(m_New));
	ASSERT_TRUE(Begin(pRequest));
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	m_Engine.m_Reject = true;
	const auto Result = Poll();
	ASSERT_TRUE(Result);
	EXPECT_EQ(Result->m_pInfo, nullptr);
	EXPECT_FALSE(fs_is_file(pRequest->TemporaryPath()));
	EXPECT_EQ(pRequest->State(), EHttpState::ERROR);
	EXPECT_EQ(Cached(), m_Old);
	EXPECT_NE(m_Browser.Community("old"), nullptr);
}

TEST_F(QmCustomCommunityCacheDownload, CancelBeforeQueueingCannotPublishTheResponse)
{
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(m_New));
	const std::string TemporaryPath = pRequest->TemporaryPath();
	m_Refresh.Start(m_Browser, true);
	m_Refresh.SetTransfer(pRequest);
	m_Refresh.Cancel(m_Browser);
	EXPECT_TRUE(pRequest->IsAbortRequested());
	EXPECT_FALSE(m_Refresh.Pending(m_Browser));
	EXPECT_FALSE(m_Engine.m_pWaiting);
	pRequest.reset();
	EXPECT_EQ(Cached(), m_Old);
	EXPECT_FALSE(fs_is_file(TemporaryPath.c_str()));
}

TEST_F(QmCustomCommunityCacheDownload, CancelAfterParsingCannotPublishThePreparedResult)
{
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(m_New));
	ASSERT_TRUE(Begin(pRequest));
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	m_Browser.CancelCustomInfoUpdate();
	EXPECT_FALSE(Poll());
	EXPECT_FALSE(m_Browser.CustomInfoPending());
	EXPECT_EQ(Cached(), m_Old);
	EXPECT_FALSE(fs_is_file(pRequest->TemporaryPath()));
}

TEST_F(QmCustomCommunityCacheDownload, ResponseAbortAfterParsingRejectsAcceptance)
{
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(m_New));
	ASSERT_TRUE(Begin(pRequest));
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	pRequest->Abort();
	const auto Result = Poll();
	ASSERT_TRUE(Result);
	EXPECT_EQ(Result->m_pInfo, nullptr);
	EXPECT_EQ(pRequest->State(), EHttpState::ERROR);
	EXPECT_EQ(Cached(), m_Old);
}

TEST_F(QmCustomCommunityCacheDownload, CorrectedResponseCanReplaceARejectedCandidate)
{
	auto pInvalid = Request();
	ASSERT_NO_FATAL_FAILURE(pInvalid->Finish("[]"));
	EXPECT_EQ(Accept(pInvalid), nullptr);
	EXPECT_EQ(Cached(), m_Old);
	auto pValid = Request();
	ASSERT_NO_FATAL_FAILURE(pValid->Finish(m_New));
	ASSERT_NE(Accept(pValid), nullptr);
	EXPECT_EQ(Cached(), m_New);
}

TEST_F(QmCustomCommunityCacheDownload, RepeatedTakeDoesNotValidateTwice)
{
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(m_New));
	ASSERT_NE(Accept(pRequest), nullptr);
	EXPECT_FALSE(Poll());
	EXPECT_FALSE(m_Engine.m_pWaiting);
	EXPECT_EQ(pRequest->State(), EHttpState::DONE);
	EXPECT_EQ(Cached(), m_New);
}

TEST_F(QmCustomCommunityCacheDownload, CancelledJobOwnsItsResponseUntilItIsReleased)
{
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(m_New));
	const std::string TemporaryPath = pRequest->TemporaryPath();
	std::weak_ptr<IHttpRequest> pWeak = pRequest;
	ASSERT_TRUE(Begin(pRequest));
	pRequest.reset();
	ASSERT_FALSE(pWeak.expired());
	m_Browser.CancelCustomInfoUpdate();
	EXPECT_FALSE(pWeak.expired());
	m_Engine.m_pWaiting.reset();
	EXPECT_TRUE(pWeak.expired());
	EXPECT_EQ(Cached(), m_Old);
	EXPECT_FALSE(fs_is_file(TemporaryPath.c_str()));
}

TEST_F(QmCustomCommunityCacheDownload, FailedTransferDoesNotReadTheOldCacheAsANewResponse)
{
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(m_New, EHttpState::ERROR));
	EXPECT_FALSE(Begin(pRequest));
	EXPECT_FALSE(m_Engine.m_pWaiting);
	EXPECT_EQ(Cached(), m_Old);
}

TEST_F(QmCustomCommunityCacheDownload, RepeatedContentKeepsExistingRowsAndRestoresTheFile)
{
	const auto *pInfo = Accept();
	ASSERT_NE(pInfo, nullptr);
	const auto *pCommunity = m_Browser.Community("old");
	ASSERT_NE(pCommunity, nullptr);
	EXPECT_EQ(Accept(), pInfo);
	ASSERT_NO_FATAL_FAILURE(WriteInfoDownloadCache(m_pStorage.get(), QMCLIENT_CUSTOM_COMMUNITIES_INFO_FILE, m_New));
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(m_Old));
	ASSERT_TRUE(Begin(pRequest));
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	const auto Result = Poll();
	ASSERT_TRUE(Result);
	EXPECT_FALSE(Result->m_Changed);
	EXPECT_EQ(Result->m_pInfo, pInfo);
	EXPECT_EQ(m_Browser.Community("old"), pCommunity);
	EXPECT_FALSE(m_Engine.m_pWaiting);
	EXPECT_EQ(Cached(), m_Old);
}

TEST_F(QmCustomCommunityCacheDownload, ChangedLocalFileReplacesPreviousCacheEvenWhenTransferFails)
{
	ASSERT_NE(Accept(), nullptr);
	ASSERT_NO_FATAL_FAILURE(WriteInfoDownloadCache(m_pStorage.get(), QMCLIENT_CUSTOM_COMMUNITIES_INFO_FILE, m_New));
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish("invalid"));
	m_Refresh.Start(m_Browser, true);
	m_Refresh.SetTransfer(pRequest);
	EXPECT_EQ(Pump(), ESource::NONE);
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	EXPECT_EQ(Pump(), ESource::CACHE);
	EXPECT_NE(m_Browser.Community("new"), nullptr);
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	EXPECT_EQ(Pump(), ESource::NONE);
	EXPECT_FALSE(m_Refresh.Pending(m_Browser));
	EXPECT_EQ(Cached(), m_New);
	EXPECT_EQ(m_Browser.Community("old"), nullptr);
	EXPECT_NE(m_Browser.Community("new"), nullptr);
}

TEST_F(QmCustomCommunityCacheDownload, SupersededWriterFinishesBeforeTheNextCacheReadAndCommit)
{
	auto pFirst = Request();
	auto pLatest = Request();
	ASSERT_NO_FATAL_FAILURE(pFirst->Finish(Body("ignored")));
	ASSERT_NO_FATAL_FAILURE(pLatest->Finish(m_New));
	m_Refresh.Start(m_Browser, true);
	m_Refresh.SetTransfer(pFirst);
	EXPECT_EQ(Pump(), ESource::NONE);
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	EXPECT_EQ(Pump(), ESource::CACHE);
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	EXPECT_EQ(Pump(), ESource::NONE);
	ASSERT_TRUE(m_Engine.m_pWaiting);
	const auto pWriting = m_Engine.m_pWaiting;
	m_Refresh.Start(m_Browser, true);
	m_Refresh.SetTransfer(pLatest);
	EXPECT_EQ(Pump(), ESource::NONE);
	EXPECT_TRUE(pFirst->IsAbortRequested());
	EXPECT_EQ(m_Engine.m_pWaiting, pWriting);
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	EXPECT_EQ(Cached(), m_Old);
	EXPECT_EQ(Pump(), ESource::NONE);
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	EXPECT_EQ(Pump(), ESource::NONE);
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	EXPECT_EQ(Pump(), ESource::NONE);
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	EXPECT_EQ(Pump(), ESource::RESPONSE);
	EXPECT_EQ(Cached(), m_New);
	EXPECT_EQ(m_Browser.Community("ignored"), nullptr);
	EXPECT_NE(m_Browser.Community("new"), nullptr);
	EXPECT_FALSE(m_Refresh.Pending(m_Browser));
}

TEST_F(QmCustomCommunityCacheDownload, DisablingCustomSourceRetainsTheFileAndRemovesItFromTheBrowser)
{
	ASSERT_NE(Accept(), nullptr);
	m_Refresh.Start(m_Browser, false);
	EXPECT_EQ(Pump(), ESource::NONE);
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	EXPECT_EQ(Pump(), ESource::CLEAR);
	EXPECT_EQ(m_Browser.Community("old"), nullptr);
	EXPECT_EQ(Cached(), m_Old);
	EXPECT_FALSE(m_Refresh.Pending(m_Browser));
}

TEST_F(QmCustomCommunityCacheDownload, ShutdownRetractsTheWriterBeforeItRuns)
{
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(m_New));
	ASSERT_TRUE(Begin(pRequest));
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	EXPECT_FALSE(Poll());
	m_Browser.Shutdown();
	EXPECT_FALSE(m_Browser.CustomInfoPending());
	m_Engine.m_pWaiting.reset();
	EXPECT_TRUE(pRequest->IsAbortRequested());
	EXPECT_EQ(Cached(), m_Old);
	EXPECT_FALSE(fs_is_file(pRequest->TemporaryPath()));
}

void QmCustomCommunityCacheDownload::PublishBoth(bool OfficialFirst)
{
	CInfoDownloadTestEngine Official;
	ASSERT_NO_FATAL_FAILURE(WriteInfoDownloadCache(m_pStorage.get(), DDNET_INFO_FILE, Body("before")));
	ASSERT_NE(m_Browser.LoadDDNetInfo(), nullptr);
	auto pOfficial = std::make_shared<CInfoDownloadTestRequest>(m_pStorage.get(), DDNET_INFO_FILE);
	auto pCustom = Request();
	ASSERT_NO_FATAL_FAILURE(pOfficial->Finish(Body("official")));
	ASSERT_NO_FATAL_FAILURE(pCustom->Finish(Body("custom")));
	ASSERT_TRUE(m_Browser.BeginDDNetInfoUpdate(Official, pOfficial));
	ASSERT_TRUE(Begin(pCustom));
	ASSERT_NO_FATAL_FAILURE(Official.Step());
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	EXPECT_FALSE(m_Browser.PollDDNetInfoUpdate(Official));
	EXPECT_FALSE(Poll());

	auto &First = OfficialFirst ? Official : m_Engine;
	auto &Last = OfficialFirst ? m_Engine : Official;
	const auto Publish = [&](bool IsOfficial) { return IsOfficial ? m_Browser.PollDDNetInfoUpdate(Official) : Poll(); };
	ASSERT_NO_FATAL_FAILURE(First.Step());
	const auto Leading = Publish(OfficialFirst);
	ASSERT_TRUE(Leading && Leading->m_Changed);
	EXPECT_NE(m_Browser.Community(OfficialFirst ? "official" : "custom"), nullptr);
	EXPECT_EQ(m_Browser.Community(OfficialFirst ? "custom" : "official"), nullptr);
	ASSERT_NO_FATAL_FAILURE(Last.Step());
	EXPECT_FALSE(Publish(!OfficialFirst));
	// 后到的一方必须在后台与刚发布的文档重新合并，不能再写第二次文件。
	EXPECT_FALSE(fs_is_file(pOfficial->TemporaryPath()));
	EXPECT_FALSE(fs_is_file(pCustom->TemporaryPath()));
	ASSERT_NO_FATAL_FAILURE(Last.Step());
	const auto Trailing = Publish(!OfficialFirst);
	ASSERT_TRUE(Trailing && Trailing->m_Changed);
	EXPECT_EQ(m_Browser.Community("before"), nullptr);
	EXPECT_NE(m_Browser.Community("custom"), nullptr);
	EXPECT_NE(m_Browser.Community("official"), nullptr);
	EXPECT_FALSE(m_Browser.DDNetInfoPending());
	EXPECT_FALSE(m_Browser.CustomInfoPending());
	EXPECT_EQ(Cached(), Body("custom"));
	EXPECT_EQ(ReadInfoDownloadCache(m_pStorage.get(), DDNET_INFO_FILE), Body("official"));
}

TEST_F(QmCustomCommunityCacheDownload, OfficialPublicationDuringCustomFileCommitPreservesBothDocuments)
{
	ASSERT_NO_FATAL_FAILURE(PublishBoth(true));
}

TEST_F(QmCustomCommunityCacheDownload, CustomPublicationDuringOfficialFileCommitPreservesBothDocuments)
{
	ASSERT_NO_FATAL_FAILURE(PublishBoth(false));
}

TEST_F(QmCustomCommunityCacheDownload, LocalOverrideSupersedesAQueuedCustomWriter)
{
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(m_New));
	ASSERT_TRUE(Begin(pRequest));
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	EXPECT_FALSE(Poll());
	CServerBrowserTestAccess::SetCustomSource(m_Browser, [](auto &Entries) { Entries.clear(); });
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	const auto Result = Poll();
	ASSERT_TRUE(Result);
	EXPECT_EQ(Result->m_pInfo, nullptr);
	EXPECT_EQ(m_Browser.Community("new"), nullptr);
	EXPECT_EQ(Cached(), m_Old);
}
