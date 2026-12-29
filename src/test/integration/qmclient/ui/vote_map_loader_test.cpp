#include <base/str.h>
#include <base/system.h>

#include <engine/engine.h>
#include <engine/http.h>
#include <engine/shared/jobs.h>

#include <game/client/QmUi/QmVoteMenu.h>
#include <game/client/components/qmclient/axiom_scores_data.h>
#include <game/client/components/qmclient/vote_map_loader.h>

#include <gtest/gtest.h>
#include <test/support/job_wait.h>
#include <test/support/map_http_recorder.h>

#include <utility>

namespace
{
	class CDeferredEngine : public IEngine
	{
	public:
		std::vector<std::shared_ptr<IJob>> m_vJobs;
		void Init() override {}
		void AddJob(std::shared_ptr<IJob> pJob) override { m_vJobs.push_back(std::move(pJob)); }
		void ShutdownJobs() override {}
		void SetAdditionalLogger(std::shared_ptr<ILogger> &&) override {}
		void CompleteJobs(IJob::EJobState Expected = IJob::STATE_DONE)
		{
			CJobPool Pool;
			Pool.Init(1);
			for(const auto &pJob : m_vJobs)
				Pool.Add(pJob);
			for(const auto &pJob : m_vJobs)
			{
				EXPECT_TRUE(WaitForJobFinished(*pJob));
				EXPECT_EQ(pJob->State(), Expected);
			}
			Pool.Shutdown();
			m_vJobs.clear();
		}
	};

	class VoteMapLoader : public ::testing::Test
	{
	protected:
		MapHttpTest::CHttpRecorder m_Http;
		CDeferredEngine m_Engine;
		CQmVoteMapLoader m_Loader{MapHttpTest::CreateResponse};
		const QmVoteMaps::SMap m_Alpha{"Alpha", "Author", "Novice"};
		const QmVoteMaps::SMap m_Beta{"Beta", "Author", "Brutal"};
		void Update(float Now = 1.0f) { m_Loader.Update(&m_Http, &m_Engine, Now); }
		void Publish()
		{
			Update();
			m_Engine.CompleteJobs();
			Update();
		}
		void LoadCatalog()
		{
			Update();
			ASSERT_EQ(m_Http.m_vRequests.size(), 1u);
			m_Http.m_vRequests[0]->Finish(R"([{"name":"Alpha","type":"Novice","difficulty":1}])");
			Publish();
			ASSERT_EQ(m_Loader.Maps().size(), 1u);
		}
	};
}

TEST_F(VoteMapLoader, LivePointsRefreshUnselectedMapsAndFiltersAcrossCategories)
{
	CQmMapDifficultyCatalog Catalog(MapHttpTest::CreateResponse);
	const int64_t Now = time_get();
	Catalog.RequestDdnetRatings(m_Http, Now);
	Catalog.RequestDdnetRatings(m_Http, Now + 1, true);
	ASSERT_EQ(m_Http.m_vRequests.size(), 1u);
	m_Http.m_vRequests.front()->Finish(R"({"types":{
		"Brutal":{"maps":{"Alpha":{"points":27},"Beta":{"points":30}}},
		"DDmaX.Nut":{"maps":{"alpha":{"points":8}}},
		"Solo":{"maps":{"Zero":{"points":0}}},
		"Unknown":{"maps":{"Other":{"points":9}}}
	}})");
	CQmAxiomRequestBudget Budget;
	EXPECT_FALSE(Catalog.PollCompleted(m_Engine, Budget, Now));
	EXPECT_EQ(Catalog.RatingsRevision(), 0u);
	EXPECT_TRUE(Catalog.DdnetRatingsPending());
	m_Engine.CompleteJobs();
	EXPECT_TRUE(Catalog.PollCompleted(m_Engine, Budget, Now));
	EXPECT_FALSE(Catalog.DdnetRatingsPending());
	EXPECT_FALSE(Catalog.Empty());
	EXPECT_EQ(Catalog.Size(), 4);
	ASSERT_NE(Catalog.Find("Alpha"), nullptr);
	EXPECT_EQ(Catalog.Find("Alpha")->m_Stars, 4);
	ASSERT_NE(Catalog.Find("Zero"), nullptr);
	EXPECT_EQ(Catalog.Find("Zero")->m_Stars, 0);
	EXPECT_EQ(Catalog.CurrentDdnetRating("Other"), nullptr);

	std::vector<QmVoteMaps::SMap> vReleased{
		{"Alpha", "Original author", "Brutal", "2020", "cover", 5, 30},
		{"alpha", "Second author", "DDmaX.Nut", "2021", "", 1, 4},
		{"Beta", "Event author", "Event", "2022", "", 5, 20}};
	std::vector<QmVoteMaps::SMap> vRows;
	ASSERT_TRUE(QmTryPrepareDdnetVoteMaps(vReleased, nullptr, vRows, &Catalog));
	ASSERT_EQ(vRows.size(), 3u);
	EXPECT_EQ(vRows[0].m_Mapper, "Original author");
	EXPECT_EQ(vRows[0].m_Thumbnail, "cover");
	EXPECT_EQ(vRows[0].m_Stars, 4);
	EXPECT_EQ(vRows[0].m_Points, 27);
	EXPECT_EQ(vRows[1].m_Stars, 2);
	EXPECT_EQ(vRows[2].m_Category, "Brutal");
	EXPECT_EQ(vRows[2].m_Points, 30);
	QmVoteMaps::SFilter Filter;
	Filter.m_Category = "Brutal";
	Filter.m_StarMask = 1 << 4;
	EXPECT_TRUE(QmVoteMaps::Matches(vRows[0], Filter, false, QmVoteMaps::ECompletion::UNKNOWN));
	EXPECT_FALSE(QmVoteMaps::Matches(vRows[2], Filter, false, QmVoteMaps::ECompletion::UNKNOWN));
	EXPECT_EQ(vReleased[0].m_Stars, 5);
}

TEST_F(VoteMapLoader, LiveRatingsShareRequestsAndKeepTheLastGoodSnapshotOnFailureOrCancellation)
{
	CQmMapDifficultyCatalog Catalog(MapHttpTest::CreateResponse);
	const int64_t Now = time_get();
	const auto PublishRatings = [&](const char *pJson) {
		m_Http.m_vRequests.back()->Finish(pJson);
		EXPECT_FALSE(Catalog.PollDdnetRatings(m_Engine));
		m_Engine.CompleteJobs();
		return Catalog.PollDdnetRatings(m_Engine);
	};
	const char *pFirst = R"({"types":{"Brutal":{"maps":{"Reef":{"points":27}}}}})";
	Catalog.RequestDdnetRatings(m_Http, Now);
	ASSERT_EQ(m_Http.m_vRequests.size(), 1u);
	EXPECT_TRUE(PublishRatings(pFirst));
	const auto Revision = Catalog.Revision();
	Catalog.RequestDdnetRatings(m_Http, Now + 59 * time_freq());
	ASSERT_EQ(m_Http.m_vRequests.size(), 1u);
	Catalog.RequestDdnetRatings(m_Http, Now + 60 * time_freq());
	ASSERT_EQ(m_Http.m_vRequests.size(), 2u);
	EXPECT_FALSE(PublishRatings(pFirst));
	EXPECT_EQ(Catalog.Revision(), Revision);
	for(const char *pBad : {"invalid", R"({"types":{"Brutal":{"maps":{"Reef":{"points":28}}}}})",
		    R"({"types":{"Novice":{"maps":{"Reef":{"points":2},"Incomplete":{}}}}})",
		    R"({"types":{"Novice":{"maps":{"Reef":{"points":2}}},"Solo":{"maps":{"Reef":{"points":4}}}}})"})
	{
		const auto Count = m_Http.m_vRequests.size();
		Catalog.RequestDdnetRatings(m_Http, Now + (60 + Count * 4) * time_freq(), true);
		ASSERT_EQ(m_Http.m_vRequests.size(), Count + 1);
		EXPECT_FALSE(PublishRatings(pBad));
		EXPECT_EQ(Catalog.Revision(), Revision);
	}
	Catalog.RequestDdnetRatings(m_Http, Now + 90 * time_freq(), true);
	m_Http.m_vRequests.back()->Finish(R"({"types":{"Brutal":{"maps":{"Reef":{"points":30}}}}})");
	EXPECT_FALSE(Catalog.PollDdnetRatings(m_Engine));
	ASSERT_EQ(m_Engine.m_vJobs.size(), 1u);
	Catalog.CancelDdnetRequests();
	EXPECT_EQ(m_Engine.m_vJobs.front()->State(), IJob::STATE_ABORTED);
	m_Engine.CompleteJobs(IJob::STATE_ABORTED);
	EXPECT_FALSE(Catalog.PollDdnetRatings(m_Engine));
	ASSERT_NE(Catalog.Find("Reef"), nullptr);
	EXPECT_EQ(Catalog.Find("Reef")->m_Stars, 4);
	Catalog.RequestDdnetRatings(m_Http, Now + 91 * time_freq());
	Catalog.CancelDdnetRequests();
	EXPECT_TRUE(m_Http.m_vRequests.back()->m_Aborted);
}

TEST_F(VoteMapLoader, AxiomUsesSelectedMapDetailsAndSharesTheOpenApiBudget)
{
	CQmAxiomRequestBudget Budget;
	const int64_t WindowStart = time_get();
	m_Loader.SetAxiomMode(EQmAxiomMode::GORES);
	m_Loader.Select(&m_Alpha, 0.0f);
	m_Loader.Update(&m_Http, &m_Engine, 0.1f, &Budget);
	EXPECT_TRUE(m_Http.m_vRequests.empty());
	m_Loader.Update(&m_Http, &m_Engine, 1.1f, &Budget, "example");
	ASSERT_EQ(m_Http.m_vRequests.size(), 1u);
	EXPECT_TRUE(Budget.TryStart(WindowStart, false));
	EXPECT_TRUE(Budget.TryStart(WindowStart, false));
	EXPECT_FALSE(Budget.TryStart(WindowStart, false));
	const auto &pRequest = m_Http.m_vRequests.front();
	EXPECT_EQ(pRequest->m_Header, "Authorization: Bearer example");
	EXPECT_STREQ(pRequest->Url(), "https://api.axiom.teeworlds.cn/v1/open/map/info?mode=gores&map=Alpha");
	pRequest->Finish(R"({"code":200,"data":{"map":"Alpha","median_time":83.2,"finisher_count":42}})");
	m_Loader.Update(&m_Http, &m_Engine, 1.2f, &Budget);
	m_Engine.CompleteJobs();
	m_Loader.Update(&m_Http, &m_Engine, 1.3f, &Budget);
	ASSERT_NE(m_Loader.Details(), nullptr);
	EXPECT_EQ(m_Loader.Details()->m_Finishers, 42);
	EXPECT_DOUBLE_EQ(m_Loader.Details()->m_MedianSeconds, 83.2);
	EXPECT_LT(m_Loader.Details()->m_AverageSeconds, 0.0);
}

TEST_F(VoteMapLoader, SwitchingCommunityDiscardsPendingMapDetails)
{
	CQmAxiomRequestBudget Budget;
	m_Loader.SetAxiomMode(EQmAxiomMode::AXRACE);
	m_Loader.Select(&m_Beta, 0.0f);
	m_Loader.Update(&m_Http, &m_Engine, 1.0f, &Budget);
	ASSERT_EQ(m_Http.m_vRequests.size(), 1u);
	EXPECT_STREQ(m_Http.m_vRequests.front()->Url(), "https://api.axiom.teeworlds.cn/v1/open/map/info?mode=axrace&map=Beta");
	EXPECT_TRUE(m_Http.m_vRequests.front()->m_Header.empty());
	m_Loader.SetAxiomMode(EQmAxiomMode::NONE);
	EXPECT_TRUE(m_Http.m_vRequests.front()->m_Aborted);
	Update();
	ASSERT_EQ(m_Http.m_vRequests.size(), 2u);
	EXPECT_STREQ(m_Http.m_vRequests.back()->Url(), "https://ddnet.org/releases/maps.json");
	EXPECT_TRUE(m_Http.m_vRequests.back()->m_Header.empty());
	EXPECT_EQ(m_Loader.Details(), nullptr);
}

TEST_F(VoteMapLoader, PublishesCatalogOnlyAfterBackgroundParsingCompletes)
{
	Update();
	ASSERT_EQ(m_Http.m_vRequests.size(), 1u);
	m_Http.m_vRequests[0]->Finish(R"([{"name":"Alpha","type":"Novice","difficulty":1}])");
	Update();
	EXPECT_TRUE(m_Loader.Maps().empty());
	EXPECT_TRUE(m_Loader.Loading());
	m_Engine.CompleteJobs();
	Update();
	ASSERT_EQ(m_Loader.Maps().size(), 1u);
	EXPECT_EQ(m_Loader.Revision(), 1u);
	EXPECT_FALSE(m_Loader.Loading());
}

TEST_F(VoteMapLoader, FailedRefreshKeepsCatalogAndExplicitRetryRecovers)
{
	ASSERT_NO_FATAL_FAILURE(LoadCatalog());
	m_Loader.Refresh(&m_Http);
	m_Http.m_vRequests.back()->Fail();
	Update();
	EXPECT_TRUE(m_Loader.Error());
	EXPECT_EQ(m_Loader.Maps()[0].m_Name, "Alpha");
	EXPECT_EQ(m_Loader.Revision(), 1u);
	m_Loader.Refresh(&m_Http);
	m_Http.m_vRequests.back()->Finish("invalid json");
	Publish();
	EXPECT_TRUE(m_Loader.Error());
	EXPECT_EQ(m_Loader.Maps()[0].m_Name, "Alpha");
	m_Loader.Refresh(&m_Http);
	m_Http.m_vRequests.back()->Finish(R"([{"name":"Beta","type":"Brutal","difficulty":3}])");
	Publish();
	EXPECT_FALSE(m_Loader.Error());
	EXPECT_EQ(m_Loader.Maps()[0].m_Name, "Beta");
	EXPECT_EQ(m_Loader.Revision(), 2u);
}

TEST_F(VoteMapLoader, RefreshDiscardsAlreadyQueuedOldCatalog)
{
	Update();
	m_Http.m_vRequests.back()->Finish(R"([{"name":"Old","type":"Novice","difficulty":1}])");
	Update();
	m_Loader.Refresh(&m_Http);
	m_Engine.CompleteJobs();
	Update();
	EXPECT_TRUE(m_Loader.Maps().empty());
	m_Http.m_vRequests.back()->Finish(R"([{"name":"New","type":"Novice","difficulty":1}])");
	Publish();
	ASSERT_EQ(m_Loader.Maps().size(), 1u);
	EXPECT_EQ(m_Loader.Maps()[0].m_Name, "New");
}

TEST_F(VoteMapLoader, AppliesNewerOfficialRatingOnlyToTheSelectedMapAndKeepsItAcrossAStaleRefresh)
{
	Update();
	const char *pOldCatalog = R"([{"name":"Alpha","type":"Brutal","difficulty":5,"points":30},{"name":"alpha","type":"Moderate","difficulty":2,"points":9}])";
	m_Http.m_vRequests.back()->Finish(pOldCatalog);
	Publish();
	ASSERT_EQ(m_Loader.Maps().size(), 2u);
	m_Loader.Select(&m_Loader.Maps()[0], 0.0f);
	Update();
	ASSERT_EQ(m_Http.m_vRequests.size(), 2u);
	m_Http.m_vRequests.back()->Finish(R"({"name":"Alpha","type":"Brutal","difficulty":4,"points":27,"finishers":10})");
	Publish();
	EXPECT_EQ(m_Loader.Revision(), 2u);
	EXPECT_EQ(m_Loader.Maps()[0].m_Stars, 4);
	EXPECT_EQ(m_Loader.Maps()[0].m_Points, 27);
	EXPECT_EQ(m_Loader.Maps()[1].m_Stars, 2);
	m_Loader.Refresh(&m_Http);
	m_Http.m_vRequests.back()->Finish(pOldCatalog);
	Publish();
	ASSERT_EQ(m_Loader.Maps().size(), 2u);
	EXPECT_EQ(m_Loader.Maps()[0].m_Stars, 4);
	EXPECT_EQ(m_Loader.Maps()[0].m_Points, 27);
	EXPECT_EQ(m_Http.m_vRequests.size(), 3u);
}

TEST_F(VoteMapLoader, DebouncesSelectionAndDoesNotRepeatDetailRequestEveryFrame)
{
	ASSERT_NO_FATAL_FAILURE(LoadCatalog());
	m_Loader.Select(&m_Alpha, 10.0f);
	Update(10.1f);
	EXPECT_EQ(m_Http.m_vRequests.size(), 1u);
	m_Loader.Select(&m_Beta, 10.2f);
	Update(10.4f);
	EXPECT_EQ(m_Http.m_vRequests.size(), 1u);
	Update(10.6f);
	EXPECT_EQ(m_Http.m_vRequests.size(), 2u);
	m_Loader.Select(&m_Beta, 10.7f);
	Update(11.0f);
	EXPECT_EQ(m_Http.m_vRequests.size(), 2u);
}

TEST_F(VoteMapLoader, SelectionChangeRejectsQueuedStatisticsForPreviousMap)
{
	ASSERT_NO_FATAL_FAILURE(LoadCatalog());
	m_Loader.Select(&m_Alpha, 0.0f);
	Update();
	m_Http.m_vRequests.back()->Finish(R"({"name":"Alpha","type":"Novice","finishers":10,"average_time":60})");
	Update();
	m_Loader.Select(&m_Beta, 1.0f);
	m_Engine.CompleteJobs();
	Update(1.1f);
	EXPECT_EQ(m_Loader.Details(), nullptr);
	Update(1.5f);
	m_Http.m_vRequests.back()->Finish(R"({"name":"Beta","type":"Brutal","finishers":20,"average_time":120})");
	Publish();
	ASSERT_NE(m_Loader.Details(), nullptr);
	EXPECT_EQ(m_Loader.Details()->m_Finishers, 20);
}

TEST_F(VoteMapLoader, DetailFailureCanRetryWithoutReloadingCatalog)
{
	ASSERT_NO_FATAL_FAILURE(LoadCatalog());
	m_Loader.Select(&m_Alpha, 0.0f);
	Update();
	m_Http.m_vRequests.back()->Fail();
	Update();
	EXPECT_TRUE(m_Loader.DetailsError());
	m_Loader.RetryDetails();
	Update();
	ASSERT_EQ(m_Http.m_vRequests.size(), 3u);
	m_Http.m_vRequests.back()->Finish(R"({"name":"Alpha","type":"Novice","finishers":10})");
	Publish();
	ASSERT_NE(m_Loader.Details(), nullptr);
	EXPECT_FALSE(m_Loader.DetailsError());
	EXPECT_EQ(m_Loader.Revision(), 1u);
}

TEST_F(VoteMapLoader, SuspendCancelsTransportAndReopeningReusesSuccessfulCatalog)
{
	ASSERT_NO_FATAL_FAILURE(LoadCatalog());
	m_Loader.Select(&m_Alpha, 0.0f);
	Update();
	const auto pRequest = m_Http.m_vRequests.back();
	m_Loader.Suspend();
	m_Loader.Suspend();
	EXPECT_TRUE(pRequest->m_Aborted);
	pRequest->Finish(R"({"name":"Alpha","type":"Novice","finishers":99})");
	Update();
	EXPECT_EQ(m_Http.m_vRequests.size(), 2u);
	EXPECT_EQ(m_Loader.Details(), nullptr);
	EXPECT_EQ(m_Loader.Maps().size(), 1u);
	m_Loader.Select(&m_Alpha, 0.0f);
	Update();
	EXPECT_EQ(m_Http.m_vRequests.size(), 3u);
}

TEST_F(VoteMapLoader, SuspendDiscardsQueuedCatalogAndAllowsFreshOpen)
{
	Update();
	m_Http.m_vRequests.back()->Finish(R"([{"name":"Old","type":"Novice","difficulty":1}])");
	Update();
	m_Loader.Suspend();
	m_Engine.CompleteJobs();
	Update();
	EXPECT_TRUE(m_Loader.Maps().empty());
	EXPECT_EQ(m_Http.m_vRequests.size(), 2u);
}
