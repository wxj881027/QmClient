#include <engine/storage.h>

#include <game/client/components/qmclient/demo_clips.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <memory>

using namespace qm_demo_clips;

TEST(QmDemoClipsStorage, SeparateReplayPathsRestoreTheirOwnDrafts)
{
	CTestInfo Info;
	const std::unique_ptr<IStorage> pStorage = Info.CreateTestStorage();
	ASSERT_TRUE(pStorage);
	char aFirst[IO_MAX_PATH_LENGTH], aSecond[IO_MAX_PATH_LENGTH];
	pStorage->GetCompletePath(IStorage::TYPE_SAVE, "first.demo", aFirst, sizeof(aFirst));
	pStorage->GetCompletePath(IStorage::TYPE_SAVE, "second.demo", aSecond, sizeof(aSecond));

	ASSERT_TRUE(SaveDraft(*pStorage, aFirst, {{40, 100, 160, "Finish", true}}));
	ASSERT_TRUE(SaveDraft(*pStorage, aSecond, {{4, 180, -1, "Start", false}}));
	std::vector<SClip> vClips;
	ASSERT_EQ(LoadDraft(*pStorage, aFirst, vClips), EDraftLoad::LOADED);
	ASSERT_EQ(vClips.size(), 1u);
	EXPECT_EQ(vClips[0].m_Id, 40);
	ASSERT_EQ(LoadDraft(*pStorage, aSecond, vClips), EDraftLoad::LOADED);
	ASSERT_EQ(vClips.size(), 1u);
	EXPECT_EQ(vClips[0].m_Id, 4);
	EXPECT_EQ(vClips[0].m_EndTick, -1);
	EXPECT_FALSE(vClips[0].m_Enabled);
}

TEST(QmDemoClipsStorage, AbsentAndDamagedDraftsAreDistinguished)
{
	CTestInfo Info;
	const std::unique_ptr<IStorage> pStorage = Info.CreateTestStorage();
	ASSERT_TRUE(pStorage);
	char aSource[IO_MAX_PATH_LENGTH];
	pStorage->GetCompletePath(IStorage::TYPE_SAVE, "test.demo", aSource, sizeof(aSource));

	std::vector<SClip> vClips;
	EXPECT_EQ(LoadDraft(*pStorage, aSource, vClips), EDraftLoad::MISSING);
	IOHANDLE File = pStorage->OpenFile("test.demo.qm-clips.json", IOFLAG_WRITE, IStorage::TYPE_SAVE);
	ASSERT_NE(File, nullptr);
	const char aTruncated[] = R"({"version":1,"clips":[)";
	EXPECT_EQ(io_write(File, aTruncated, sizeof(aTruncated) - 1), sizeof(aTruncated) - 1);
	ASSERT_EQ(io_close(File), 0);
	EXPECT_EQ(LoadDraft(*pStorage, aSource, vClips), EDraftLoad::FAILED);
	ASSERT_TRUE(SaveDraft(*pStorage, aSource, {{1, 100, 150, {}, true}}));
	EXPECT_EQ(LoadDraft(*pStorage, aSource, vClips), EDraftLoad::LOADED);
}
