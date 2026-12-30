#include <base/fs.h>

#include <engine/engine.h>
#include <engine/http_response_validation.h>
#include <engine/shared/jobs.h>
#include <engine/storage.h>

#include <test/support/info_download_response.h>
#include <test/support/job_wait.h>
#include <test/support/serverbrowser_fixture.h>
#include <test/test.h>

#include <memory>
#include <new>
#include <string>
#include <vector>

namespace
{
	class ServerBrowserInfoDownload : public ServerBrowserTests::CServerBrowserFixture
	{
	protected:
		CTestInfo m_TestInfo;
		CInfoDownloadTestEngine m_Engine;
		std::unique_ptr<IStorage> m_pStorage;
		void SetUp() override
		{
			CServerBrowserFixture::SetUp();
			m_pStorage = m_TestInfo.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			CServerBrowserTestAccess::SetStorage(m_Browser, m_pStorage.get());
		}
		std::string Info(const char *pId)
		{
			return std::string(R"({"location":"eu","communities":[{"id":")") + pId +
			       R"(","name":"Community","has_finishes":false,"icon":{"sha256":"0000000000000000000000000000000000000000000000000000000000000000","url":"https://community.test/icon"},"servers":[{"name":"Country","flagId":1,"servers":{"Race":["127.0.0.1:8301"]}}]}]})";
		}
		void LoadInitial()
		{
			ASSERT_NO_FATAL_FAILURE(WriteInfoDownloadCache(m_pStorage.get(), DDNET_INFO_FILE, Info("old")));
			ASSERT_NE(m_Browser.LoadDDNetInfo(), nullptr);
			ASSERT_NE(m_Browser.Community("old"), nullptr);
		}
		std::shared_ptr<CInfoDownloadTestRequest> Request()
		{
			return std::make_shared<CInfoDownloadTestRequest>(m_pStorage.get(), DDNET_INFO_FILE);
		}
		const json_value *Accept(const std::shared_ptr<IHttpRequest> &pResponse)
		{
			if(!m_Browser.BeginDDNetInfoUpdate(m_Engine, pResponse))
				return nullptr;
			for(int Step = 0; Step < 2; ++Step)
			{
				m_Engine.Step();
				if(const auto Result = m_Browser.PollDDNetInfoUpdate(m_Engine))
					return Result->m_pInfo;
			}
			ADD_FAILURE() << "DDNet info did not finish after parsing and file publication";
			return nullptr;
		}
		std::string Cached() { return ReadInfoDownloadCache(m_pStorage.get(), DDNET_INFO_FILE); }
	};
}

TEST_F(ServerBrowserInfoDownload, ValidResponseStaysTemporaryUntilMetadataIsAccepted)
{
	ASSERT_NO_FATAL_FAILURE(LoadInitial());
	const auto *pOldInfo = CServerBrowserTestAccess::Info(m_Browser);
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(Info("new")));
	EXPECT_EQ(Cached(), Info("old"));
	EXPECT_EQ(CServerBrowserTestAccess::Info(m_Browser), pOldInfo);
	ASSERT_NE(Accept(pRequest), nullptr);
	EXPECT_EQ(Cached(), Info("new"));
	EXPECT_NE(m_Browser.Community("new"), nullptr);
	EXPECT_EQ(m_Browser.DDNetInfoSha256(), pRequest->ResultSha256());
	EXPECT_FALSE(fs_is_file(pRequest->TemporaryPath()));
}

TEST_F(ServerBrowserInfoDownload, MalformedResponseRetainsDiskAndPublishedMetadata)
{
	ASSERT_NO_FATAL_FAILURE(LoadInitial());
	const auto *pOldInfo = CServerBrowserTestAccess::Info(m_Browser);
	const auto *pOldCommunity = m_Browser.Community("old");
	const auto Digest = m_Browser.DDNetInfoSha256();
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish("{invalid"));
	EXPECT_EQ(Accept(pRequest), nullptr);
	EXPECT_EQ(Cached(), Info("old"));
	EXPECT_EQ(CServerBrowserTestAccess::Info(m_Browser), pOldInfo);
	EXPECT_EQ(m_Browser.Community("old"), pOldCommunity);
	EXPECT_EQ(m_Browser.DDNetInfoSha256(), Digest);
	EXPECT_EQ(pRequest->State(), EHttpState::ERROR);
	EXPECT_FALSE(fs_is_file(pRequest->TemporaryPath()));
}

TEST_F(ServerBrowserInfoDownload, NonObjectRootsNeverReplaceTheCache)
{
	ASSERT_NO_FATAL_FAILURE(LoadInitial());
	for(const char *pBody : {"[]", "null", "7", "\"text\""})
	{
		SCOPED_TRACE(pBody);
		auto pRequest = Request();
		ASSERT_NO_FATAL_FAILURE(pRequest->Finish(pBody));
		EXPECT_EQ(Accept(pRequest), nullptr);
		EXPECT_EQ(Cached(), Info("old"));
		EXPECT_EQ(pRequest->State(), EHttpState::ERROR);
	}
}

TEST_F(ServerBrowserInfoDownload, EmptyResponseDoesNotReplaceTheCache)
{
	ASSERT_NO_FATAL_FAILURE(LoadInitial());
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(""));
	EXPECT_EQ(Accept(pRequest), nullptr);
	EXPECT_EQ(Cached(), Info("old"));
	EXPECT_EQ(pRequest->State(), EHttpState::ERROR);
}

TEST_F(ServerBrowserInfoDownload, MetadataPreparationFailureDiscardsTheCandidateAndAllowsRetry)
{
	ASSERT_NO_FATAL_FAILURE(LoadInitial());
	const auto *pOldInfo = CServerBrowserTestAccess::Info(m_Browser);
	CServerBrowserTestAccess::SetCustomSource(m_Browser, [](std::vector<json_value *> &) { throw std::bad_alloc(); });
	auto pRejected = Request();
	ASSERT_NO_FATAL_FAILURE(pRejected->Finish(Info("new")));
	EXPECT_EQ(Accept(pRejected), nullptr);
	EXPECT_EQ(Cached(), Info("old"));
	EXPECT_EQ(CServerBrowserTestAccess::Info(m_Browser), pOldInfo);
	EXPECT_EQ(pRejected->State(), EHttpState::ERROR);
	EXPECT_FALSE(fs_is_file(pRejected->TemporaryPath()));
	CServerBrowserTestAccess::SetCustomSource(m_Browser, nullptr);
	auto pRetry = Request();
	ASSERT_NO_FATAL_FAILURE(pRetry->Finish(Info("new")));
	ASSERT_NE(Accept(pRetry), nullptr);
	EXPECT_EQ(Cached(), Info("new"));
}

TEST_F(ServerBrowserInfoDownload, FailedFilePublicationDoesNotCommitPreparedMetadata)
{
	ASSERT_NO_FATAL_FAILURE(LoadInitial());
	const auto *pOldInfo = CServerBrowserTestAccess::Info(m_Browser);
	const auto Digest = m_Browser.DDNetInfoSha256();
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(Info("new")));
	ASSERT_EQ(fs_remove(pRequest->TemporaryPath()), 0);
	EXPECT_EQ(Accept(pRequest), nullptr);
	EXPECT_EQ(pRequest->State(), EHttpState::ERROR);
	EXPECT_EQ(Cached(), Info("old"));
	EXPECT_EQ(CServerBrowserTestAccess::Info(m_Browser), pOldInfo);
	EXPECT_EQ(m_Browser.DDNetInfoSha256(), Digest);
}

TEST_F(ServerBrowserInfoDownload, CancelledCompletedResponseCannotReplaceTheCache)
{
	ASSERT_NO_FATAL_FAILURE(LoadInitial());
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(Info("new")));
	pRequest->Abort();
	EXPECT_EQ(Accept(pRequest), nullptr);
	EXPECT_EQ(pRequest->State(), EHttpState::ERROR);
	EXPECT_EQ(Cached(), Info("old"));
	EXPECT_NE(m_Browser.Community("old"), nullptr);
	EXPECT_FALSE(fs_is_file(pRequest->TemporaryPath()));
}

TEST_F(ServerBrowserInfoDownload, FailedTransferNeverConsumesTheDownloadedBody)
{
	ASSERT_NO_FATAL_FAILURE(LoadInitial());
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(Info("new"), EHttpState::ERROR));
	EXPECT_EQ(Accept(pRequest), nullptr);
	EXPECT_EQ(Cached(), Info("old"));
	EXPECT_NE(m_Browser.Community("old"), nullptr);
	EXPECT_FALSE(fs_is_file(pRequest->TemporaryPath()));
}

TEST_F(ServerBrowserInfoDownload, UnconsumedResponseDestructionDiscardsItsTemporaryFile)
{
	ASSERT_NO_FATAL_FAILURE(LoadInitial());
	std::string TemporaryPath;
	{
		auto pRequest = Request();
		ASSERT_NO_FATAL_FAILURE(pRequest->Finish(Info("new")));
		TemporaryPath = pRequest->TemporaryPath();
		EXPECT_TRUE(fs_is_file(TemporaryPath.c_str()));
	}
	EXPECT_EQ(Cached(), Info("old"));
	EXPECT_FALSE(fs_is_file(TemporaryPath.c_str()));
}

TEST_F(ServerBrowserInfoDownload, KnownDigestCanPublishWithoutRebuildingMetadata)
{
	ASSERT_NO_FATAL_FAILURE(LoadInitial());
	const auto *pOldInfo = CServerBrowserTestAccess::Info(m_Browser);
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(Info("old")));
	ASSERT_EQ(m_Browser.DDNetInfoSha256(), pRequest->ResultSha256());
	CHttpResponseValidation Validation(*pRequest);
	EXPECT_TRUE(Validation.Commit());
	EXPECT_FALSE(Validation.Commit());
	EXPECT_EQ(pRequest->State(), EHttpState::DONE);
	EXPECT_EQ(CServerBrowserTestAccess::Info(m_Browser), pOldInfo);
	EXPECT_FALSE(fs_is_file(pRequest->TemporaryPath()));
}

TEST_F(ServerBrowserInfoDownload, PublicationRebindsWhenFiltersChangeBetweenParsingAndFileReplacement)
{
	ASSERT_NO_FATAL_FAILURE(LoadInitial());
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(Info("new")));
	ASSERT_TRUE(m_Browser.BeginDDNetInfoUpdate(m_Engine, pRequest));
	EXPECT_FALSE(m_Browser.PollDDNetInfoUpdate(m_Engine));
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	EXPECT_FALSE(m_Browser.PollDDNetInfoUpdate(m_Engine));
	EXPECT_EQ(Cached(), Info("old"));
	EXPECT_NE(m_Browser.Community("old"), nullptr);
	EXPECT_EQ(m_Browser.Community("new"), nullptr);
	m_Browser.FavoriteCommunitiesFilter().Add("new");
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	EXPECT_EQ(Cached(), Info("new"));
	EXPECT_NE(m_Browser.Community("old"), nullptr);
	auto Result = m_Browser.PollDDNetInfoUpdate(m_Engine);
	ASSERT_TRUE(Result);
	EXPECT_TRUE(Result->m_Changed);
	EXPECT_NE(Result->m_pInfo, nullptr);
	EXPECT_NE(m_Browser.Community("new"), nullptr);
	EXPECT_FALSE(m_Browser.FavoriteCommunitiesFilter().Empty());
	EXPECT_FALSE(m_Browser.DDNetInfoPending());
	EXPECT_FALSE(m_Browser.PollDDNetInfoUpdate(m_Engine));
}

TEST_F(ServerBrowserInfoDownload, ChangedCustomSourceCannotPublishAStaleSelection)
{
	ASSERT_NO_FATAL_FAILURE(LoadInitial());
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(Info("new")));
	ASSERT_TRUE(m_Browser.BeginDDNetInfoUpdate(m_Engine, pRequest));
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	EXPECT_FALSE(m_Browser.PollDDNetInfoUpdate(m_Engine));
	CServerBrowserTestAccess::SetCustomSource(m_Browser, [](auto &Entries) { Entries.clear(); });
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	const auto Result = m_Browser.PollDDNetInfoUpdate(m_Engine);
	ASSERT_TRUE(Result && Result->m_pInfo);
	EXPECT_EQ(m_Browser.Community("new"), nullptr);
	EXPECT_EQ(m_Browser.Community("old"), nullptr);
	EXPECT_EQ(Cached(), Info("new"));
	CServerBrowserTestAccess::SetCustomSource(m_Browser, nullptr);
	EXPECT_TRUE(m_Browser.LoadDDNetServers());
	EXPECT_NE(m_Browser.Community("new"), nullptr);
}

TEST_F(ServerBrowserInfoDownload, RejectedPrepareAndCommitJobsRetainCurrentMetadataAndCache)
{
	ASSERT_NO_FATAL_FAILURE(LoadInitial());
	for(bool RejectImmediately : {true, false})
	{
		auto pRequest = Request();
		ASSERT_NO_FATAL_FAILURE(pRequest->Finish(Info("new")));
		m_Engine.m_Reject = RejectImmediately;
		EXPECT_EQ(m_Browser.BeginDDNetInfoUpdate(m_Engine, pRequest), !RejectImmediately);
		if(!RejectImmediately)
		{
			ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
			m_Engine.m_Reject = true;
			const auto Result = m_Browser.PollDDNetInfoUpdate(m_Engine);
			ASSERT_TRUE(Result);
			EXPECT_EQ(Result->m_pInfo, nullptr);
		}
		EXPECT_EQ(Cached(), Info("old"));
		EXPECT_NE(m_Browser.Community("old"), nullptr);
		EXPECT_EQ(pRequest->State(), EHttpState::ERROR);
		EXPECT_FALSE(m_Browser.DDNetInfoPending());
		EXPECT_FALSE(fs_is_file(pRequest->TemporaryPath()));
	}
}

TEST_F(ServerBrowserInfoDownload, UnchangedDigestQueuesOnlyFilePublication)
{
	ASSERT_NO_FATAL_FAILURE(LoadInitial());
	auto pRequest = Request();
	const auto *pOld = CServerBrowserTestAccess::Info(m_Browser);
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(Info("old")));
	ASSERT_TRUE(m_Browser.BeginDDNetInfoUpdate(m_Engine, pRequest));
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	const auto Result = m_Browser.PollDDNetInfoUpdate(m_Engine);
	ASSERT_TRUE(Result);
	EXPECT_EQ(Result->m_pInfo, pOld);
	EXPECT_FALSE(Result->m_Changed);
	EXPECT_FALSE(m_Engine.m_pWaiting);
	EXPECT_EQ(pRequest->State(), EHttpState::DONE);
	EXPECT_FALSE(fs_is_file(pRequest->TemporaryPath()));
}

TEST_F(ServerBrowserInfoDownload, AbortingBetweenParseAndCommitDiscardsNewInfo)
{
	ASSERT_NO_FATAL_FAILURE(LoadInitial());
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(Info("new")));
	ASSERT_TRUE(m_Browser.BeginDDNetInfoUpdate(m_Engine, pRequest));
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	EXPECT_FALSE(m_Browser.PollDDNetInfoUpdate(m_Engine));
	pRequest->Abort();
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	const auto Result = m_Browser.PollDDNetInfoUpdate(m_Engine);
	ASSERT_TRUE(Result);
	EXPECT_EQ(Result->m_pInfo, nullptr);
	EXPECT_EQ(Cached(), Info("old"));
	EXPECT_NE(m_Browser.Community("old"), nullptr);
	EXPECT_FALSE(fs_is_file(pRequest->TemporaryPath()));
}

TEST_F(ServerBrowserInfoDownload, EqualDownloadRechecksLocalReplacementOnWorkerBeforeBinding)
{
	ASSERT_NO_FATAL_FAILURE(LoadInitial());
	auto pRequest = Request();
	ASSERT_NO_FATAL_FAILURE(pRequest->Finish(Info("old")));
	ASSERT_TRUE(m_Browser.BeginDDNetInfoUpdate(m_Engine, pRequest));
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	ASSERT_NO_FATAL_FAILURE(WriteInfoDownloadCache(m_pStorage.get(), DDNET_INFO_FILE, Info("local")));
	ASSERT_NE(m_Browser.LoadDDNetInfo(), nullptr);
	EXPECT_FALSE(m_Browser.PollDDNetInfoUpdate(m_Engine));
	ASSERT_NO_FATAL_FAILURE(WriteInfoDownloadCache(m_pStorage.get(), DDNET_INFO_FILE, Info("latest")));
	ASSERT_NO_FATAL_FAILURE(m_Engine.Step());
	const auto Result = m_Browser.PollDDNetInfoUpdate(m_Engine);
	ASSERT_TRUE(Result && Result->m_Changed && Result->m_pInfo);
	EXPECT_NE(m_Browser.Community("latest"), nullptr);
	EXPECT_EQ(m_Browser.Community("local"), nullptr);
	EXPECT_EQ(m_Browser.Community("old"), nullptr);
	EXPECT_EQ(Cached(), Info("latest"));
}
