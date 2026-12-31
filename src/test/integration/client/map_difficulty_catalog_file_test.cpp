#include <base/time.h>

#include <engine/serverbrowser.h>
#include <engine/shared/qm_storage_layout.h>
#include <engine/storage.h>

#include <game/client/components/qmclient/map_difficulty_catalog.h>

#include <gtest/gtest.h>
#include <test/support/job_wait.h>
#include <test/support/map_http_recorder.h>
#include <test/support/skin7_refresh_test_engine.h>
#include <test/test.h>

#include <cstring>

namespace
{
	constexpr const char *PATH = "qmclient/map_difficulty.sql";
	constexpr const char *SQL = "CREATE TABLE map_difficulty(map_name TEXT,category TEXT,stars INTEGER);"
				    "INSERT INTO map_difficulty VALUES('New','Brutal',4);";
	constexpr size_t MAX_BYTES = 2 * 1024 * 1024;
	class MapDifficultyCatalogFile : public ::testing::Test
	{
		CTestInfo m_Info;

	protected:
		std::unique_ptr<IStorage> m_pStorage;
		CQmMapDifficultyCatalog m_Catalog;
		const CQmMapDifficultyCatalog::SEntry *m_pOld = nullptr;
		void SetUp() override
		{
			m_Info.m_DeleteTestStorageFilesOnSuccess = false;
			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			ASSERT_TRUE(m_pStorage->CreateFolder("qmclient", IStorage::TYPE_SAVE));
			constexpr char aOld[] = "CREATE TABLE map_difficulty(map_name TEXT,category TEXT,stars INTEGER);"
						"INSERT INTO map_difficulty VALUES('Old','Novice',1);";
			ASSERT_TRUE(m_Catalog.LoadSqlText(aOld, sizeof(aOld) - 1));
			m_pOld = m_Catalog.Find("Old");
			ASSERT_NE(m_pOld, nullptr);
		}
		void Write(const std::string &Text, const char *pPath = PATH)
		{
			const IOHANDLE File = m_pStorage->OpenFile(pPath, IOFLAG_WRITE, IStorage::TYPE_SAVE);
			ASSERT_NE(File, nullptr);
			const unsigned Written = io_write(File, Text.data(), static_cast<unsigned>(Text.size()));
			const int Closed = io_close(File);
			EXPECT_EQ(Written, Text.size());
			EXPECT_EQ(Closed, 0);
		}
		void ExpectOld()
		{
			ASSERT_EQ(m_Catalog.Find("Old"), m_pOld);
			EXPECT_EQ(m_pOld->m_Stars, 1);
			EXPECT_EQ(m_Catalog.Size(), 1);
		}
	};
}

TEST_F(MapDifficultyCatalogFile, LoadsSqlThroughTheExistingStorageSearch)
{
	ASSERT_NO_FATAL_FAILURE(Write(SQL));
	ASSERT_TRUE(m_Catalog.Load(m_pStorage.get(), nullptr));
	EXPECT_EQ(m_Catalog.Find("Old"), nullptr);
	ASSERT_NE(m_Catalog.Find("New"), nullptr);
	EXPECT_EQ(m_Catalog.Find("New")->m_Stars, 4);
}

TEST_F(MapDifficultyCatalogFile, FileWithOnlyRejectedRowsKeepsTheOldDirectory)
{
	ASSERT_NO_FATAL_FAILURE(Write("CREATE TABLE map_difficulty(map_name,category,stars);"
				      "INSERT INTO map_difficulty VALUES('Bad','Novice',4294967297);"));
	EXPECT_FALSE(m_Catalog.Load(m_pStorage.get(), nullptr));
	ExpectOld();
}

TEST_F(MapDifficultyCatalogFile, MissingStorageKeepsTheOldDirectory)
{
	EXPECT_FALSE(m_Catalog.Load(nullptr, nullptr));
	ExpectOld();
}

TEST_F(MapDifficultyCatalogFile, OverBudgetFileKeepsOldRowsAndAllowsAValidReload)
{
	std::string Text = SQL;
	Text.resize(MAX_BYTES + 1, ' ');
	ASSERT_NO_FATAL_FAILURE(Write(Text));
	EXPECT_FALSE(m_Catalog.Load(m_pStorage.get(), nullptr));
	ExpectOld();
	ASSERT_NO_FATAL_FAILURE(Write(SQL));
	ASSERT_TRUE(m_Catalog.Load(m_pStorage.get(), nullptr));
	EXPECT_NE(m_Catalog.Find("New"), nullptr);
}

TEST_F(MapDifficultyCatalogFile, ExactExistingByteLimitStillLoadsSuccessfully)
{
	std::string Text = SQL;
	Text.resize(MAX_BYTES, ' ');
	ASSERT_NO_FATAL_FAILURE(Write(Text));
	ASSERT_TRUE(m_Catalog.Load(m_pStorage.get(), nullptr));
	EXPECT_NE(m_Catalog.Find("New"), nullptr);
}

TEST_F(MapDifficultyCatalogFile, InvalidSqlKeepsOldRowsAndCanBeReplacedByAValidFile)
{
	ASSERT_NO_FATAL_FAILURE(Write("invalid SQL"));
	EXPECT_FALSE(m_Catalog.Load(m_pStorage.get(), nullptr));
	ExpectOld();
	ASSERT_NO_FATAL_FAILURE(Write(SQL));
	ASSERT_TRUE(m_Catalog.Load(m_pStorage.get(), nullptr));
	EXPECT_NE(m_Catalog.Find("New"), nullptr);
}

TEST_F(MapDifficultyCatalogFile, EmbeddedNulFileDoesNotPublishItsValidPrefix)
{
	ASSERT_NO_FATAL_FAILURE(Write(std::string(SQL) + '\0' + "invalid SQL"));
	EXPECT_FALSE(m_Catalog.Load(m_pStorage.get(), nullptr));
	ExpectOld();
}

TEST_F(MapDifficultyCatalogFile, EmptyFileKeepsTheOldDirectory)
{
	ASSERT_NO_FATAL_FAILURE(Write(""));
	EXPECT_FALSE(m_Catalog.Load(m_pStorage.get(), nullptr));
	ExpectOld();
}

TEST_F(MapDifficultyCatalogFile, NonFileInFirstStorageRootKeepsOldRowsUntilRemoved)
{
	for(const char *pDirectory : {"catalog_save", "catalog_save/qmclient", "catalog_app",
		    "catalog_app/data", "catalog_app/data/mapres", "catalog_app/data/qmclient"})
		ASSERT_TRUE(m_pStorage->CreateFolder(pDirectory, IStorage::TYPE_SAVE));
	ASSERT_NO_FATAL_FAILURE(Write(SQL, "catalog_app/data/qmclient/map_difficulty.sql"));
	char aSave[IO_MAX_PATH_LENGTH], aExecutable[IO_MAX_PATH_LENGTH];
	m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, "catalog_save", aSave, sizeof(aSave));
	m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, "catalog_app/client.exe", aExecutable, sizeof(aExecutable));
	const char *apArgs[] = {aExecutable};
	const auto pLayered = CreateTempStorage(aSave, 1, apArgs);
	ASSERT_NE(pLayered, nullptr);
	ASSERT_TRUE(pLayered->CreateFolder(PATH, IStorage::TYPE_SAVE));

	EXPECT_FALSE(m_Catalog.Load(pLayered.get(), nullptr));
	ExpectOld();
	ASSERT_TRUE(pLayered->RemoveFolder(PATH, IStorage::TYPE_SAVE));
	ASSERT_TRUE(m_Catalog.Load(pLayered.get(), nullptr));
	EXPECT_NE(m_Catalog.Find("New"), nullptr);
}

TEST_F(MapDifficultyCatalogFile, DownloadedDifficultySurvivesRestartWithoutBundledSql)
{
	MapHttpTest::CHttpRecorder Http;
	CQmMapDifficultyCatalog Catalog(MapHttpTest::CreateResponse);
	CServerInfo Server{};
	str_copy(Server.m_aGameType, "DDNet");
	str_copy(Server.m_aMap, "New map");
	Catalog.RequestDdnetDifficulty(Server, Http, time_freq());
	ASSERT_EQ(Http.m_vRequests.size(), 1u);
	Http.m_vRequests[0]->Finish(R"({"name":"New map","type":"Brutal","difficulty":4})");
	ASSERT_TRUE(Catalog.PollDdnetRequests(time_freq()));
	ASSERT_TRUE(Catalog.SaveDdnetCache(m_pStorage.get()));
	EXPECT_FALSE(Catalog.DdnetCacheDirty());
	EXPECT_TRUE(m_pStorage->FileExists(qm_storage::DDNET_MAP_DIFFICULTY_CACHE_FILE, IStorage::TYPE_SAVE));

	CQmMapDifficultyCatalog Restored;
	ASSERT_TRUE(Restored.Load(m_pStorage.get(), nullptr));
	ASSERT_NE(Restored.FindForServer(Server), nullptr);
	EXPECT_EQ(Restored.FindForServer(Server)->m_Stars, 4);
	EXPECT_FALSE(Restored.DdnetCacheDirty());
}

TEST_F(MapDifficultyCatalogFile, FailedDdnetSaveRetainsDirtyDataAndCleansCandidateForRetry)
{
	MapHttpTest::CHttpRecorder Http;
	CQmMapDifficultyCatalog Catalog(MapHttpTest::CreateResponse);
	CServerInfo Server{};
	str_copy(Server.m_aGameType, "DDNet");
	str_copy(Server.m_aMap, "New map");
	Catalog.RequestDdnetDifficulty(Server, Http, time_freq());
	ASSERT_EQ(Http.m_vRequests.size(), 1u);
	Http.m_vRequests[0]->Finish(R"({"name":"New map","type":"Brutal","difficulty":4})");
	ASSERT_TRUE(Catalog.PollDdnetRequests(time_freq()));
	ASSERT_TRUE(qm_storage::EnsureFolder(m_pStorage.get(), qm_storage::CACHE_MAPS_DIR));
	ASSERT_TRUE(m_pStorage->CreateFolder(qm_storage::DDNET_MAP_DIFFICULTY_CACHE_FILE, IStorage::TYPE_SAVE));
	EXPECT_FALSE(Catalog.SaveDdnetCache(m_pStorage.get()));
	EXPECT_TRUE(Catalog.DdnetCacheDirty());
	ASSERT_NE(Catalog.FindForServer(Server), nullptr);
	char aCandidate[IO_MAX_PATH_LENGTH];
	str_format(aCandidate, sizeof(aCandidate), "%s.%d.tmp", qm_storage::DDNET_MAP_DIFFICULTY_CACHE_FILE, pid());
	EXPECT_FALSE(m_pStorage->FileExists(aCandidate, IStorage::TYPE_SAVE));
	ASSERT_TRUE(m_pStorage->RemoveFolder(qm_storage::DDNET_MAP_DIFFICULTY_CACHE_FILE, IStorage::TYPE_SAVE));
	ASSERT_TRUE(Catalog.SaveDdnetCache(m_pStorage.get()));
	EXPECT_FALSE(Catalog.DdnetCacheDirty());
}

TEST_F(MapDifficultyCatalogFile, CorruptDdnetCacheKeepsSqlFallbackAndCanBeReplaced)
{
	ASSERT_TRUE(qm_storage::EnsureFolder(m_pStorage.get(), qm_storage::CACHE_MAPS_DIR));
	ASSERT_NO_FATAL_FAILURE(Write(SQL));
	ASSERT_NO_FATAL_FAILURE(Write("invalid cache", qm_storage::DDNET_MAP_DIFFICULTY_CACHE_FILE));
	ASSERT_TRUE(m_Catalog.Load(m_pStorage.get(), nullptr));
	ASSERT_NE(m_Catalog.Find("New"), nullptr);
	EXPECT_EQ(m_Catalog.Find("Reef"), nullptr);
	ASSERT_NO_FATAL_FAILURE(Write(R"({"version":1,"entries":[{"name":"Reef","type":"Brutal","difficulty":4}]})", qm_storage::DDNET_MAP_DIFFICULTY_CACHE_FILE));
	ASSERT_TRUE(m_Catalog.Load(m_pStorage.get(), nullptr));
	ASSERT_NE(m_Catalog.Find("Reef"), nullptr);
	EXPECT_EQ(m_Catalog.Find("Reef")->m_Stars, 4);
}

TEST_F(MapDifficultyCatalogFile, BackgroundFailureKeepsDataUntilRetryPublishes)
{
	MapHttpTest::CHttpRecorder Http;
	CSkin7RefreshTestEngine Engine;
	CJobPool Pool;
	Pool.Init(1);
	Engine.m_pPool = &Pool;
	CQmMapDifficultyCatalog Catalog(MapHttpTest::CreateResponse);
	CServerInfo Server{};
	str_copy(Server.m_aGameType, "DDNet");
	str_copy(Server.m_aMap, "New map");
	Catalog.RequestDdnetDifficulty(Server, Http, time_freq());
	ASSERT_EQ(Http.m_vRequests.size(), 1u);
	Http.m_vRequests[0]->Finish(R"({"name":"NEW map","type":"Brutal","difficulty":4})");
	ASSERT_TRUE(Catalog.PollDdnetRequests(time_freq()));

	ASSERT_TRUE(qm_storage::EnsureFolder(m_pStorage.get(), qm_storage::CACHE_MAPS_DIR));
	const char *pPath = qm_storage::DDNET_MAP_DIFFICULTY_CACHE_FILE;
	ASSERT_TRUE(m_pStorage->CreateFolder(pPath, IStorage::TYPE_SAVE));
	Catalog.PollCacheWrites(*m_pStorage, Engine, 1);
	ASSERT_NE(Engine.m_pAccepted, nullptr);
	ASSERT_TRUE(WaitForJobFinished(*Engine.m_pAccepted));
	Catalog.PollCacheWrites(*m_pStorage, Engine, 2);
	ASSERT_TRUE(Catalog.DdnetCacheDirty());
	ASSERT_EQ(Engine.m_Attempts, 1);
	ASSERT_TRUE(m_pStorage->RemoveFolder(pPath, IStorage::TYPE_SAVE));
	Catalog.PollCacheWrites(*m_pStorage, Engine, 2 + 10 * time_freq());
	ASSERT_EQ(Engine.m_Attempts, 2);
	ASSERT_TRUE(WaitForJobFinished(*Engine.m_pAccepted));
	Catalog.PollCacheWrites(*m_pStorage, Engine, 3 + 10 * time_freq());
	EXPECT_FALSE(Catalog.DdnetCacheDirty());
	CQmMapDifficultyCatalog Restored;
	ASSERT_TRUE(Restored.Load(m_pStorage.get(), nullptr));
	EXPECT_EQ(Restored.SerializeDdnetCache(), Catalog.SerializeDdnetCache());
}
