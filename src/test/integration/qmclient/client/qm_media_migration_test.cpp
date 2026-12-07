#include <base/fs_path.h>

#include <engine/storage.h>

#include <game/client/components/qmclient/media_migration.h>
#include <game/client/components/qmclient/media_paths.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>

namespace
{
	class CQmMediaMigrationTest : public ::testing::Test
	{
	protected:
		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage = m_Info.CreateTestStorage();

		std::string Absolute(const char *pName)
		{
			const auto Path = (std::filesystem::absolute(fs_path_from_utf8(m_Info.StoragePath())) / fs_path_from_utf8(pName)).generic_u8string();
			return std::string(reinterpret_cast<const char *>(Path.c_str()), Path.size());
		}

		void Write(const std::string &Path, const char *pContents)
		{
			ASSERT_TRUE(qmclient::media_paths::PrepareWrite(m_pStorage.get(), Path));
			IOHANDLE File = m_pStorage->OpenFile(Path.c_str(), IOFLAG_WRITE, IStorage::TYPE_ABSOLUTE);
			ASSERT_NE(File, nullptr);
			ASSERT_EQ(io_write(File, pContents, str_length(pContents)), str_length(pContents));
			ASSERT_EQ(io_close(File), 0);
		}

		std::string Read(const std::string &Path)
		{
			char *pData = m_pStorage->ReadFileStr(Path.c_str(), IStorage::TYPE_ABSOLUTE);
			EXPECT_NE(pData, nullptr);
			std::string Contents = pData != nullptr ? pData : "";
			free(pData);
			return Contents;
		}
	};
}

TEST_F(CQmMediaMigrationTest, MovesNestedFilesAndKeepsSourceFolders)
{
	const std::string Source = Absolute("old-demos");
	const std::string Target = Absolute("new-demos");
	Write(Source + "/manual.demo", "manual");
	Write(Source + "/auto/race/run.demo", "race");
	Write(Source + "/highlight/run.demo", "highlight");

	const auto Result = qmclient::media_migration::Migrate(m_pStorage.get(), Source, Target, nullptr);
	EXPECT_TRUE(Result.m_Success) << Result.m_Error;
	EXPECT_EQ(Result.m_MovedFiles, 3);
	EXPECT_EQ(Result.m_Failed, 0);
	EXPECT_EQ(Read(Target + "/manual.demo"), "manual");
	EXPECT_EQ(Read(Target + "/auto/race/run.demo"), "race");
	EXPECT_EQ(Read(Target + "/highlight/run.demo"), "highlight");
	// 只移动文件，源目录结构原样保留：旧路径可能还被外部引用，清空目录
	// 会让用户在资源管理器里“凭空丢一层文件夹”。
	EXPECT_TRUE(m_pStorage->FolderExists(Source.c_str(), IStorage::TYPE_ABSOLUTE));
	EXPECT_TRUE(m_pStorage->FolderExists((Source + "/auto").c_str(), IStorage::TYPE_ABSOLUTE));
	EXPECT_TRUE(m_pStorage->FolderExists((Source + "/auto/race").c_str(), IStorage::TYPE_ABSOLUTE));
	EXPECT_TRUE(m_pStorage->FolderExists((Source + "/highlight").c_str(), IStorage::TYPE_ABSOLUTE));
	EXPECT_FALSE(m_pStorage->FileExists((Source + "/manual.demo").c_str(), IStorage::TYPE_ABSOLUTE));
	EXPECT_FALSE(m_pStorage->FileExists((Source + "/auto/race/run.demo").c_str(), IStorage::TYPE_ABSOLUTE));
}

TEST_F(CQmMediaMigrationTest, KeepsBothFilesOnConflict)
{
	const std::string Source = Absolute("old-captures");
	const std::string Target = Absolute("new-captures");
	Write(Source + "/same.png", "old");
	Write(Target + "/same.png", "new");

	const auto Result = qmclient::media_migration::Migrate(m_pStorage.get(), Source, Target, nullptr);
	EXPECT_TRUE(Result.m_Success) << Result.m_Error;
	EXPECT_EQ(Result.m_Conflicts, 1);
	EXPECT_EQ(Read(Target + "/same.png"), "new");
	EXPECT_EQ(Read(Target + "/same (1).png"), "old");
}

TEST_F(CQmMediaMigrationTest, DuplicateFileIsRemovedInsteadOfDuplicated)
{
	const std::string Source = Absolute("old-videos");
	const std::string Target = Absolute("new-videos");
	Write(Source + "/same.mp4", "same");
	Write(Target + "/same.mp4", "same");

	const auto Result = qmclient::media_migration::Migrate(m_pStorage.get(), Source, Target, nullptr);
	EXPECT_TRUE(Result.m_Success) << Result.m_Error;
	EXPECT_EQ(Result.m_RemovedDuplicates, 1);
	EXPECT_EQ(Read(Target + "/same.mp4"), "same");
	EXPECT_FALSE(m_pStorage->FileExists((Target + "/same (1).mp4").c_str(), IStorage::TYPE_ABSOLUTE));
}

TEST_F(CQmMediaMigrationTest, RejectsOverlappingDirectories)
{
	const std::string Source = Absolute("ghosts");
	Write(Source + "/run.gho", "ghost");
	const auto Result = qmclient::media_migration::Migrate(m_pStorage.get(), Source, Source + "/nested", nullptr);
	EXPECT_FALSE(Result.m_Success);
	EXPECT_TRUE(m_pStorage->FileExists((Source + "/run.gho").c_str(), IStorage::TYPE_ABSOLUTE));
}

TEST_F(CQmMediaMigrationTest, RejectsStorageRootAsMediaRoot)
{
	char aRoot[IO_MAX_PATH_LENGTH];
	m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, "", aRoot, sizeof(aRoot));
	const std::string Target = Absolute("safe-target");
	const auto Result = qmclient::media_migration::Migrate(m_pStorage.get(), aRoot, Target, nullptr);
	EXPECT_FALSE(Result.m_Success);
	EXPECT_FALSE(m_pStorage->FolderExists(Target.c_str(), IStorage::TYPE_ABSOLUTE));
}

TEST_F(CQmMediaMigrationTest, RejectsReservedClientFolders)
{
	const std::string Source = Absolute("qmclient/config");
	Write(Source + "/settings_ddnet.cfg", "settings");
	const std::string Target = Absolute("safe-target");
	const auto Result = qmclient::media_migration::Migrate(m_pStorage.get(), Source, Target, nullptr);
	EXPECT_FALSE(Result.m_Success);
	EXPECT_TRUE(m_pStorage->FileExists((Source + "/settings_ddnet.cfg").c_str(), IStorage::TYPE_ABSOLUTE));
}

TEST_F(CQmMediaMigrationTest, CancelLeavesSourceUntouched)
{
	const std::string Source = Absolute("cancel-old");
	const std::string Target = Absolute("cancel-new");
	Write(Source + "/run.demo", "data");
	std::atomic<bool> Cancel{true};
	const auto Result = qmclient::media_migration::Migrate(m_pStorage.get(), Source, Target, &Cancel);
	EXPECT_TRUE(Result.m_Cancelled);
	EXPECT_FALSE(Result.m_Success);
	EXPECT_TRUE(m_pStorage->FileExists((Source + "/run.demo").c_str(), IStorage::TYPE_ABSOLUTE));
}
