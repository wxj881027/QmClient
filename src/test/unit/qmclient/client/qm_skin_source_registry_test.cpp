#include <engine/storage.h>

#include <game/client/components/qmclient/skin_source_registry.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <memory>

TEST(QmSkinSourceRegistry, PersistsSourcesWithCaseInsensitiveIdentity)
{
	CTestInfo Info;
	std::unique_ptr<IStorage> pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	ASSERT_TRUE(pStorage->CreateFolder("downloadedskins", IStorage::TYPE_SAVE));

	CSkinSourceRegistry Registry;
	EXPECT_FALSE(Registry.Find("Alpha").has_value());
	EXPECT_TRUE(Registry.Set("Alpha", ESkinSource::DDSTATS));
	EXPECT_FALSE(Registry.Set("alpha", ESkinSource::DDSTATS));
	ASSERT_TRUE(Registry.Find("ALPHA").has_value());
	EXPECT_EQ(Registry.Find("ALPHA").value(), ESkinSource::DDSTATS);

	ASSERT_TRUE(Registry.Save(pStorage.get()));
	EXPECT_TRUE(pStorage->FileExists(CSkinSourceRegistry::FILE, IStorage::TYPE_SAVE));

	CSkinSourceRegistry Loaded;
	Loaded.Load(pStorage.get());
	ASSERT_TRUE(Loaded.Find("alpha").has_value());
	EXPECT_EQ(Loaded.Find("alpha").value(), ESkinSource::DDSTATS);

	EXPECT_TRUE(Loaded.Set("Alpha", ESkinSource::COMMUNITY));
	ASSERT_TRUE(Loaded.Save(pStorage.get()));

	CSkinSourceRegistry Reloaded;
	Reloaded.Load(pStorage.get());
	ASSERT_TRUE(Reloaded.Find("ALPHA").has_value());
	EXPECT_EQ(Reloaded.Find("ALPHA").value(), ESkinSource::COMMUNITY);
}

TEST(QmSkinSourceRegistry, IgnoresUnknownAndLocalSources)
{
	CSkinSourceRegistry Registry;
	EXPECT_FALSE(Registry.Set("Alpha", ESkinSource::UNKNOWN));
	EXPECT_FALSE(Registry.Set("Alpha", ESkinSource::LOCAL));
	EXPECT_TRUE(Registry.Empty());
}

TEST(QmSkinSourceRegistry, BackgroundSaveUsesSnapshotAndPreservesNewerChanges)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	ASSERT_TRUE(pStorage->CreateFolder("downloadedskins", IStorage::TYPE_SAVE));
	CSkinSourceRegistry Registry;
	ASSERT_TRUE(Registry.Set("Alpha", ESkinSource::DDSTATS));
	auto pSave = std::make_shared<CSkinSourceSaveJob>(pStorage.get(), Registry);
	ASSERT_TRUE(Registry.Set("Alpha", ESkinSource::COMMUNITY));

	CJobPool Jobs;
	Jobs.Init(1);
	ASSERT_TRUE(Jobs.TryAdd(pSave));
	Jobs.Shutdown();
	ASSERT_TRUE(pSave->Saved());
	pSave->Acknowledge(Registry);
	EXPECT_TRUE(Registry.Dirty());

	CSkinSourceRegistry Loaded;
	Loaded.Load(pStorage.get());
	EXPECT_EQ(Loaded.Find("alpha"), ESkinSource::DDSTATS);
	ASSERT_TRUE(Registry.Save(pStorage.get()));
	Loaded.Load(pStorage.get());
	EXPECT_EQ(Loaded.Find("alpha"), ESkinSource::COMMUNITY);
}

TEST(QmSkinSourceRegistry, BackgroundSaveReportsWriteFailure)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	CSkinSourceRegistry Registry;
	ASSERT_TRUE(Registry.Set("Alpha", ESkinSource::DDSTATS));
	auto pSave = std::make_shared<CSkinSourceSaveJob>(pStorage.get(), Registry);
	CJobPool Jobs;
	Jobs.Init(1);
	ASSERT_TRUE(Jobs.TryAdd(pSave));
	Jobs.Shutdown();
	EXPECT_TRUE(pSave->Finished());
	EXPECT_FALSE(pSave->Saved());
	pSave->Acknowledge(Registry);
	EXPECT_TRUE(Registry.Dirty());
	ASSERT_TRUE(pStorage->CreateFolder("downloadedskins", IStorage::TYPE_SAVE));
	EXPECT_TRUE(Registry.Save(pStorage.get()));
}

TEST(QmSkinSourceRegistry, SuccessfulBackgroundSaveAcknowledgesOnlyMatchingRevision)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	ASSERT_TRUE(pStorage->CreateFolder("downloadedskins", IStorage::TYPE_SAVE));
	CSkinSourceRegistry Registry;
	ASSERT_TRUE(Registry.Set("Alpha", ESkinSource::DDSTATS));
	auto pSave = std::make_shared<CSkinSourceSaveJob>(pStorage.get(), Registry);
	pSave->Acknowledge(Registry);
	ASSERT_TRUE(Registry.Dirty());
	CJobPool Jobs;
	ASSERT_TRUE(Jobs.TryInit(1));
	ASSERT_TRUE(Jobs.TryAdd(pSave));
	Jobs.Shutdown();
	ASSERT_TRUE(pSave->Saved());
	pSave->Acknowledge(Registry);
	EXPECT_FALSE(Registry.Dirty());
	EXPECT_FALSE(Registry.Set("ALPHA", ESkinSource::DDSTATS));
	EXPECT_FALSE(Registry.Dirty());

	Registry.Clear();
	pSave->Acknowledge(Registry);
	EXPECT_TRUE(Registry.Dirty());
	ASSERT_TRUE(Registry.Save(pStorage.get()));
	CSkinSourceRegistry Reloaded;
	Reloaded.Load(pStorage.get());
	EXPECT_TRUE(Reloaded.Empty());
}

TEST(QmSkinSourceRegistry, FirstChangeSavesImmediately)
{
	EXPECT_TRUE(SkinSourceSaveShouldFlush(true, false, 500, 0, 1000));
}

TEST(QmSkinSourceRegistry, RepeatedChangesWithinIntervalStayCoalesced)
{
	EXPECT_FALSE(SkinSourceSaveShouldFlush(true, true, 1499, 500, 1000));
	EXPECT_TRUE(SkinSourceSaveShouldFlush(true, true, 1500, 500, 1000));
	EXPECT_TRUE(SkinSourceSaveShouldFlush(true, true, 2600, 500, 1000));
}

TEST(QmSkinSourceRegistry, CleanRegistryNeverSaves)
{
	EXPECT_FALSE(SkinSourceSaveShouldFlush(false, false, 500, 0, 1000));
	EXPECT_FALSE(SkinSourceSaveShouldFlush(false, true, 5000, 500, 1000));
}
