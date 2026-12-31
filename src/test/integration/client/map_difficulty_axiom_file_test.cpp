#include <base/time.h>

#include <engine/shared/qm_storage_layout.h>
#include <engine/storage.h>

#include <game/client/components/qmclient/map_difficulty_catalog.h>

#include <gtest/gtest.h>
#include <test/support/job_wait.h>
#include <test/support/map_difficulty_axiom.h>
#include <test/support/prediction_allocation_failure.h>
#include <test/support/skin7_refresh_test_engine.h>
#include <test/test.h>

#include <stdexcept>

namespace
{
	using namespace map_difficulty_test;
	constexpr const char *CACHE_PATH = qm_storage::MAP_DIFFICULTY_CACHE_FILE;
	class CMapDifficultyAxiomFile : public testing::Test
	{
		CTestInfo m_Info;

	protected:
		std::unique_ptr<IStorage> m_pStorage;
		CQmMapDifficultyCatalog m_Catalog;
		void SetUp() override
		{
			m_Info.m_DeleteTestStorageFilesOnSuccess = false;
			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			ASSERT_TRUE(qm_storage::EnsureFolder(m_pStorage.get(), qm_storage::CACHE_MAPS_DIR));
			ASSERT_NO_FATAL_FAILURE(Write("qmclient/map_difficulty.sql", "CREATE TABLE map_difficulty(map_name,category,stars); INSERT INTO map_difficulty VALUES('Ddrace','Novice',1);"));
			ASSERT_TRUE(m_Catalog.RecordAxiomMotd(Server(), Motd("Old", "★☆☆").c_str()));
		}
		void Write(const char *pPath, const std::string &Text)
		{
			IOHANDLE File = m_pStorage->OpenFile(pPath, IOFLAG_WRITE, IStorage::TYPE_SAVE);
			if(!File)
				throw std::runtime_error("could not create isolated Axiom fixture");
			const auto Written = io_write(File, Text.data(), static_cast<unsigned>(Text.size()));
			const int Closed = io_close(File);
			ASSERT_EQ(Written, Text.size());
			ASSERT_EQ(Closed, 0);
		}
		std::string Read(const char *pPath)
		{
			std::string Text(4096, '\0');
			IOHANDLE File = m_pStorage->OpenFile(pPath, IOFLAG_READ, IStorage::TYPE_SAVE);
			if(!File)
				throw std::runtime_error("could not read isolated Axiom fixture");
			const unsigned Size = io_read(File, Text.data(), static_cast<unsigned>(Text.size()));
			const int Error = io_error(File);
			const int Closed = io_close(File);
			EXPECT_EQ(Error, 0);
			EXPECT_EQ(Closed, 0);
			Text.resize(Size);
			return Text;
		}
	};
}

TEST_F(CMapDifficultyAxiomFile, SerializationFailureKeepsExistingFilesAndDirtyCacheForRetry)
{
	ASSERT_TRUE(m_Catalog.SaveAxiomCache(m_pStorage.get()));
	const std::string Previous = Read(CACHE_PATH);
	ASSERT_TRUE(m_Catalog.RecordAxiomMotd(Server("New"), Motd("New", "★★★").c_str()));
	char aCandidate[IO_MAX_PATH_LENGTH];
	str_format(aCandidate, sizeof(aCandidate), "%s.%d.tmp", CACHE_PATH, pid());
	ASSERT_NO_FATAL_FAILURE(Write(aCandidate, "previous candidate"));
	bool Saved, Triggered;
	{
		CPredictionAllocationFailure Fault(0);
		Saved = m_Catalog.SaveAxiomCache(m_pStorage.get());
		Triggered = Fault.Triggered();
	}
	ASSERT_TRUE(Triggered);
	EXPECT_FALSE(Saved);
	EXPECT_EQ(Read(aCandidate), "previous candidate");
	EXPECT_EQ(Read(CACHE_PATH), Previous);
	EXPECT_TRUE(m_Catalog.AxiomCacheDirty());
	ASSERT_NE(m_Catalog.FindForServer(Server("New")), nullptr);
	ASSERT_TRUE(m_Catalog.SaveAxiomCache(m_pStorage.get()));
	EXPECT_FALSE(m_Catalog.AxiomCacheDirty());
	CQmMapDifficultyCatalog Restored;
	const std::string Current = Read(CACHE_PATH);
	ASSERT_TRUE(Restored.LoadAxiomCacheJson(Current.data(), Current.size()));
	ASSERT_NE(Restored.FindForServer(Server("New")), nullptr);
	EXPECT_EQ(Restored.FindForServer(Server("New"))->m_Stars, 3);
}

TEST_F(CMapDifficultyAxiomFile, InvalidCacheReloadKeepsPublishedEntriesUntilValidReplacement)
{
	const auto *pOld = m_Catalog.FindForServer(Server());
	ASSERT_NE(pOld, nullptr);
	ASSERT_NO_FATAL_FAILURE(Write(CACHE_PATH, "invalid cache"));
	ASSERT_TRUE(m_Catalog.Load(m_pStorage.get(), nullptr));
	EXPECT_EQ(m_Catalog.FindForServer(Server()), pOld);
	EXPECT_TRUE(m_Catalog.AxiomCacheDirty());
	EXPECT_EQ(pOld->m_Stars, 1);
	ASSERT_NO_FATAL_FAILURE(Write(CACHE_PATH, OLD_CACHE));
	ASSERT_TRUE(m_Catalog.Load(m_pStorage.get(), nullptr));
	ASSERT_NE(m_Catalog.FindForServer(Server()), nullptr);
	EXPECT_FALSE(m_Catalog.AxiomCacheDirty());
	EXPECT_EQ(m_Catalog.FindForServer(Server())->m_Category, "Old");
}

TEST_F(CMapDifficultyAxiomFile, MissingCacheDoesNotDiscardSessionRatingsOrDirtyState)
{
	const auto *pOld = m_Catalog.FindForServer(Server());
	ASSERT_NE(pOld, nullptr);
	ASSERT_TRUE(m_Catalog.Load(m_pStorage.get(), nullptr));
	EXPECT_EQ(m_Catalog.FindForServer(Server()), pOld);
	EXPECT_TRUE(m_Catalog.AxiomCacheDirty());
	ASSERT_TRUE(m_Catalog.SaveAxiomCache(m_pStorage.get()));
	EXPECT_FALSE(m_Catalog.AxiomCacheDirty());
	EXPECT_FALSE(Read(CACHE_PATH).empty());
}

TEST_F(CMapDifficultyAxiomFile, FailedPublicationRemovesTheCandidateAndCanRetry)
{
	ASSERT_TRUE(m_pStorage->CreateFolder(CACHE_PATH, IStorage::TYPE_SAVE));
	EXPECT_FALSE(m_Catalog.SaveAxiomCache(m_pStorage.get()));
	char aCandidate[IO_MAX_PATH_LENGTH];
	str_format(aCandidate, sizeof(aCandidate), "%s.%d.tmp", CACHE_PATH, pid());
	EXPECT_FALSE(m_pStorage->FileExists(aCandidate, IStorage::TYPE_SAVE));
	EXPECT_TRUE(m_Catalog.AxiomCacheDirty());
	ASSERT_NE(m_Catalog.FindForServer(Server()), nullptr);

	ASSERT_TRUE(m_pStorage->RemoveFolder(CACHE_PATH, IStorage::TYPE_SAVE));
	ASSERT_TRUE(m_Catalog.SaveAxiomCache(m_pStorage.get()));
	EXPECT_FALSE(m_Catalog.AxiomCacheDirty());
	CQmMapDifficultyCatalog Restored;
	ASSERT_TRUE(Restored.Load(m_pStorage.get(), nullptr));
	ASSERT_NE(Restored.FindForServer(Server()), nullptr);
	EXPECT_EQ(Restored.FindForServer(Server())->m_Stars, 1);
}

TEST_F(CMapDifficultyAxiomFile, MergesLegacyRootCacheIntoTheNewLocation)
{
	constexpr char aNewCache[] = R"({"version":2,"entries":[{"mode":"Gores","map":"New","category":"New","stars":2,"max_stars":5}]})";
	ASSERT_NO_FATAL_FAILURE(Write(CACHE_PATH, aNewCache));
	ASSERT_NO_FATAL_FAILURE(Write("qmclient/axiom_map_difficulty.json", OLD_CACHE));

	CQmMapDifficultyCatalog Catalog;
	ASSERT_TRUE(Catalog.Load(m_pStorage.get(), nullptr));
	ASSERT_NE(Catalog.FindForServer(Server("New")), nullptr);
	ASSERT_NE(Catalog.FindForServer(Server("Old")), nullptr);
	EXPECT_EQ(Catalog.FindForServer(Server("New"))->m_Stars, 2);
	EXPECT_EQ(Catalog.FindForServer(Server("Old"))->m_Stars, 1);
	// 旧文件补进来的条目需要写回新路径，否则下次启动仍然缺。
	EXPECT_TRUE(Catalog.AxiomCacheDirty());

	ASSERT_TRUE(Catalog.SaveAxiomCache(m_pStorage.get()));
	EXPECT_FALSE(Catalog.AxiomCacheDirty());
	CQmMapDifficultyCatalog Restored;
	ASSERT_TRUE(Restored.Load(m_pStorage.get(), nullptr));
	ASSERT_NE(Restored.FindForServer(Server("New")), nullptr);
	ASSERT_NE(Restored.FindForServer(Server("Old")), nullptr);
	EXPECT_FALSE(Restored.AxiomCacheDirty());
}

TEST_F(CMapDifficultyAxiomFile, BackgroundWriteKeepsChangesArrivingAfterHandoff)
{
	CSkin7RefreshTestEngine Engine;
	const std::string First = m_Catalog.SerializeAxiomCache();
	ASSERT_NO_FATAL_FAILURE(Write(CACHE_PATH, OLD_CACHE));
	m_Catalog.PollCacheWrites(*m_pStorage, Engine, 1);
	ASSERT_NE(Engine.m_pAccepted, nullptr);
	EXPECT_EQ(Read(CACHE_PATH), OLD_CACHE);
	ASSERT_TRUE(m_Catalog.RecordAxiomMotd(Server("New"), Motd("New", "★★☆").c_str()));
	m_Catalog.RequestAxiomCacheWrite();
	m_Catalog.PollCacheWrites(*m_pStorage, Engine, 2);
	EXPECT_EQ(Engine.m_Attempts, 1);
	CJobPool Pool;
	Pool.Init(1);
	ASSERT_TRUE(Pool.TryAdd(Engine.m_pAccepted));
	ASSERT_TRUE(WaitForJobFinished(*Engine.m_pAccepted));
	EXPECT_EQ(Read(CACHE_PATH), First);
	m_Catalog.PollCacheWrites(*m_pStorage, Engine, 3);
	EXPECT_TRUE(m_Catalog.AxiomCacheDirty());
	ASSERT_EQ(Engine.m_Attempts, 2);
	ASSERT_TRUE(Pool.TryAdd(Engine.m_pAccepted));
	ASSERT_TRUE(WaitForJobFinished(*Engine.m_pAccepted));
	m_Catalog.PollCacheWrites(*m_pStorage, Engine, 4);
	EXPECT_FALSE(m_Catalog.AxiomCacheDirty());
	EXPECT_EQ(Read(CACHE_PATH), m_Catalog.SerializeAxiomCache());
}

TEST_F(CMapDifficultyAxiomFile, RejectionBacksOffWithoutTouchingPublishedFile)
{
	CSkin7RefreshTestEngine Engine;
	Engine.m_Accept = false;
	ASSERT_NO_FATAL_FAILURE(Write(CACHE_PATH, OLD_CACHE));
	m_Catalog.PollCacheWrites(*m_pStorage, Engine, 1);
	Engine.m_Accept = true;
	m_Catalog.PollCacheWrites(*m_pStorage, Engine, 2);
	EXPECT_EQ(Engine.m_Attempts, 1);
	EXPECT_TRUE(m_Catalog.AxiomCacheDirty());
	EXPECT_EQ(Read(CACHE_PATH), OLD_CACHE);
	m_Catalog.PollCacheWrites(*m_pStorage, Engine, 1 + 10 * time_freq());
	EXPECT_EQ(Engine.m_Attempts, 2);
	ASSERT_TRUE(m_Catalog.SaveAxiomCache(m_pStorage.get()));
	EXPECT_EQ(Read(CACHE_PATH), m_Catalog.SerializeAxiomCache());
}

TEST_F(CMapDifficultyAxiomFile, ExitTakesOverOldJobOnceAndPublishesNewestData)
{
	CSkin7RefreshTestEngine Engine;
	m_Catalog.PollCacheWrites(*m_pStorage, Engine, 1);
	ASSERT_NE(Engine.m_pAccepted, nullptr);
	ASSERT_TRUE(m_Catalog.RecordAxiomMotd(Server(), Motd("Old", "★★★").c_str()));
	ASSERT_TRUE(m_Catalog.SaveAxiomCache(m_pStorage.get()));
	ASSERT_EQ(Read(CACHE_PATH), m_Catalog.SerializeAxiomCache());

	CJobPool Pool;
	Pool.Init(1);
	ASSERT_TRUE(Pool.TryAdd(Engine.m_pAccepted));
	ASSERT_TRUE(WaitForJobFinished(*Engine.m_pAccepted));
	EXPECT_EQ(Read(CACHE_PATH), m_Catalog.SerializeAxiomCache());
	EXPECT_FALSE(m_Catalog.AxiomCacheDirty());
}

TEST_F(CMapDifficultyAxiomFile, ChangedRecordDuringCaptureRestartsBeforePublishing)
{
	for(int i = 0; i < 160; ++i)
	{
		const std::string Name = "Map" + std::to_string(i);
		ASSERT_TRUE(m_Catalog.RecordAxiomMotd(Server(Name.c_str()), Motd(Name.c_str(), "★☆☆").c_str()));
	}
	CSkin7RefreshTestEngine Engine;
	m_Catalog.PollCacheWrites(*m_pStorage, Engine, 1);
	EXPECT_EQ(Engine.m_Attempts, 0);
	ASSERT_TRUE(m_Catalog.RecordAxiomMotd(Server("Map0"), Motd("Map0", "★★★").c_str()));
	for(int i = 2; i <= 12 && !Engine.m_pAccepted; ++i)
		m_Catalog.PollCacheWrites(*m_pStorage, Engine, i);
	ASSERT_NE(Engine.m_pAccepted, nullptr);
	CJobPool Pool;
	Pool.Init(1);
	ASSERT_TRUE(Pool.TryAdd(Engine.m_pAccepted));
	ASSERT_TRUE(WaitForJobFinished(*Engine.m_pAccepted));
	m_Catalog.PollCacheWrites(*m_pStorage, Engine, 13);
	ASSERT_FALSE(m_Catalog.AxiomCacheDirty());
	CQmMapDifficultyCatalog Restored;
	ASSERT_TRUE(Restored.Load(m_pStorage.get(), nullptr));
	EXPECT_EQ(Restored.SerializeAxiomCache(), m_Catalog.SerializeAxiomCache());
}
