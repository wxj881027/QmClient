#include <engine/storage.h>

#include <game/client/components/qmclient/bind_workshop.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <algorithm>
#include <cstdlib>
#include <memory>
#include <string>

using namespace qm_bind_workshop;

namespace
{
	std::string ReadCfg(IStorage &Storage, const char *pFileName)
	{
		std::unique_ptr<char, decltype(&std::free)> pContent(Storage.ReadFileStr(pFileName, IStorage::TYPE_SAVE), std::free);
		return pContent ? pContent.get() : "";
	}
}

TEST(QmBindWorkshopCfgSave, ReexportReplacesTheWholeCfg)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	ASSERT_TRUE(SaveCfgFile(*pStorage, "flow.cfg", "echo original longer line\n"));
	ASSERT_TRUE(SaveCfgFile(*pStorage, "flow.cfg", "echo latest\n"));
	EXPECT_EQ(ReadCfg(*pStorage, "flow.cfg"), "echo latest\n");
}

TEST(QmBindWorkshopCfgSave, FailedReplacementLeavesDestinationAndRemovesCandidate)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	ASSERT_TRUE(pStorage->CreateFolder("blocked.cfg", IStorage::TYPE_SAVE));
	EXPECT_FALSE(SaveCfgFile(*pStorage, "blocked.cfg", "echo example\n"));
	EXPECT_TRUE(pStorage->FolderExists("blocked.cfg", IStorage::TYPE_SAVE));
	int NumFiles = 0;
	pStorage->ListDirectory(IStorage::TYPE_SAVE, "", [](const char *, int IsDir, int, void *pUser) {
		if(!IsDir)
			++*static_cast<int *>(pUser);
		return 0; }, &NumFiles);
	EXPECT_EQ(NumFiles, 0);
}

TEST(QmBindWorkshopCfgSave, EmptyCfgCanBeCreatedAndCanReplaceExistingContent)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	ASSERT_TRUE(SaveCfgFile(*pStorage, "empty.cfg", "", nullptr, 0, false));
	EXPECT_TRUE(pStorage->FileExists("empty.cfg", IStorage::TYPE_SAVE));
	ASSERT_TRUE(SaveCfgFile(*pStorage, "empty.cfg", "echo old\n"));
	ASSERT_TRUE(SaveCfgFile(*pStorage, "empty.cfg", ""));
	const IOHANDLE File = pStorage->OpenFile("empty.cfg", IOFLAG_READ, IStorage::TYPE_SAVE);
	ASSERT_NE(File, nullptr);
	EXPECT_EQ(io_length(File), 0);
	EXPECT_EQ(io_close(File), 0);
}

TEST(QmBindWorkshopCfgSave, CreatingCfgDoesNotReplaceAnExistingDestination)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	ASSERT_TRUE(SaveCfgFile(*pStorage, "draft.cfg", "echo original\n"));
	EXPECT_FALSE(SaveCfgFile(*pStorage, "draft.cfg", "echo draft\n", nullptr, 0, false));
	EXPECT_EQ(ReadCfg(*pStorage, "draft.cfg"), "echo original\n");
}

TEST(QmBindWorkshopCfgSave, PresetIsInstalledOnlyWhenBothCfgsExist)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	ASSERT_TRUE(pStorage->CreateFolder(CFG_FOLDER, IStorage::TYPE_SAVE));
	const auto &vPresets = BuiltinPresets();
	const auto It = std::find_if(vPresets.begin(), vPresets.end(), [](const SPreset &Preset) { return Preset.m_Id == "keys_lock"; });
	ASSERT_NE(It, vPresets.end());
	const SPreset &Preset = *It;
	ASSERT_TRUE(SaveCfgFile(*pStorage, CfgFileName(Preset, 0).c_str(), BuildCfgContent(Preset, 0)));
	EXPECT_FALSE(HasCompleteBuiltinCfgSet(*pStorage, Preset));
	ASSERT_TRUE(SaveCfgFile(*pStorage, CfgFileName(Preset, 1).c_str(), BuildCfgContent(Preset, 1)));
	EXPECT_TRUE(HasCompleteBuiltinCfgSet(*pStorage, Preset));
}
