#include <base/str.h>

#include <engine/shared/qm_storage_layout.h>
#include <engine/storage.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>

namespace
{
	class CQmUserdirMigration : public testing::Test
	{
	protected:
		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage;
		std::filesystem::path m_LegacyDir;

		void SetUp() override
		{
			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			m_LegacyDir = std::filesystem::absolute(m_Info.StoragePath()) / "teeworlds_legacy";
			std::filesystem::create_directories(m_LegacyDir);
		}

		void WriteLegacy(const char *pRelativePath, const std::string &Content)
		{
			const std::filesystem::path Path = m_LegacyDir / pRelativePath;
			std::filesystem::create_directories(Path.parent_path());
			std::ofstream File(Path, std::ios::binary | std::ios::trunc);
			ASSERT_TRUE(File) << Path;
			File << Content;
			ASSERT_TRUE(File) << Path;
		}

		std::string ReadLegacy(const char *pRelativePath)
		{
			std::ifstream File(m_LegacyDir / pRelativePath, std::ios::binary);
			if(!File)
				return {};
			return std::string(std::istreambuf_iterator<char>(File), std::istreambuf_iterator<char>());
		}

		void WriteTarget(const char *pRelativePath, const std::string &Content)
		{
			std::string Folder(pRelativePath);
			const size_t Slash = Folder.rfind('/');
			if(Slash != std::string::npos)
			{
				Folder.resize(Slash);
				ASSERT_TRUE(qm_storage::EnsureFolder(m_pStorage.get(), Folder.c_str())) << Folder;
			}
			IOHANDLE File = m_pStorage->OpenFile(pRelativePath, IOFLAG_WRITE, IStorage::TYPE_SAVE);
			ASSERT_NE(File, nullptr) << pRelativePath;
			ASSERT_EQ(io_write(File, Content.data(), Content.size()), Content.size()) << pRelativePath;
			ASSERT_EQ(io_close(File), 0) << pRelativePath;
		}

		std::string ReadTarget(const char *pRelativePath)
		{
			char *pContent = m_pStorage->ReadFileStr(pRelativePath, IStorage::TYPE_SAVE);
			if(pContent == nullptr)
				return {};
			std::string Content(pContent);
			free(pContent);
			return Content;
		}
	};
}

TEST_F(CQmUserdirMigration, CopiesMissingQmDataAndKeepsExistingTargetFiles)
{
	WriteLegacy("qmclient/settings.cfg", "cl_name Legacy\n");
	WriteLegacy("qmclient/config/qmclient_profiles.cfg", "legacy profiles\n");
	WriteLegacy("qmclient/state/maps/notes.json", "legacy notes\n");
	WriteLegacy("qmclient/cache/network/serverlist.json", "legacy cache\n");
	WriteLegacy("settings_ddnet.cfg", "legacy official\n");
	WriteLegacy("settings_qmclient.cfg", "legacy qm legacy\n");
	WriteLegacy("autoexec.cfg", "bind x say legacy\n");

	WriteTarget("qmclient/config/qmclient_profiles.cfg", "current profiles\n");
	WriteTarget("settings_ddnet.cfg", "current official\n");
	WriteTarget("settings_qmclient.cfg", "current qm legacy\n");

	ASSERT_TRUE(qm_storage::MigrateLegacyUserDirectory(m_pStorage.get(), m_LegacyDir.string().c_str()));

	EXPECT_EQ(ReadTarget("qmclient/settings.cfg"), "cl_name Legacy\n");
	EXPECT_EQ(ReadTarget("qmclient/config/qmclient_profiles.cfg"), "current profiles\n");
	EXPECT_EQ(ReadTarget("qmclient/state/maps/notes.json"), "legacy notes\n");
	EXPECT_EQ(ReadTarget("settings_ddnet.cfg"), "current official\n");
	EXPECT_EQ(ReadTarget("settings_qmclient.cfg"), "current qm legacy\n");
	EXPECT_EQ(ReadTarget("autoexec.cfg"), "bind x say legacy\n");
	EXPECT_FALSE(m_pStorage->FileExists("qmclient/cache/network/serverlist.json", IStorage::TYPE_SAVE));
	EXPECT_EQ(ReadTarget(qm_storage::USERDIR_MIGRATION_MARKER_FILE), "1\n");
	EXPECT_EQ(ReadLegacy("qmclient/settings.cfg"), "cl_name Legacy\n");
}

TEST_F(CQmUserdirMigration, KeepsCurrentConfigurationWhenTargetAlreadyUsesQmClient)
{
	WriteTarget("qmclient/settings.cfg", "cl_name Current\n");
	WriteLegacy("qmclient/settings.cfg", "cl_name Stale\n");
	WriteLegacy("qmclient/state/maps/notes.json", "stale notes\n");

	ASSERT_TRUE(qm_storage::MigrateLegacyUserDirectory(m_pStorage.get(), m_LegacyDir.string().c_str()));

	EXPECT_EQ(ReadTarget("qmclient/settings.cfg"), "cl_name Current\n");
	EXPECT_FALSE(m_pStorage->FileExists("qmclient/state/maps/notes.json", IStorage::TYPE_SAVE));
	EXPECT_FALSE(m_pStorage->FileExists(qm_storage::USERDIR_MIGRATION_MARKER_FILE, IStorage::TYPE_SAVE));
}

TEST_F(CQmUserdirMigration, IgnoresLegacyDirectoryWithoutQmClientData)
{
	WriteLegacy("settings.cfg", "cl_name Vanilla Teeworlds\n");
	WriteLegacy("masters.cfg", "add_master 1.2.3.4:8300\n");

	ASSERT_TRUE(qm_storage::MigrateLegacyUserDirectory(m_pStorage.get(), m_LegacyDir.string().c_str()));

	EXPECT_FALSE(m_pStorage->FileExists("settings.cfg", IStorage::TYPE_SAVE));
	EXPECT_FALSE(m_pStorage->FolderExists("qmclient", IStorage::TYPE_SAVE));
	EXPECT_FALSE(m_pStorage->FileExists(qm_storage::USERDIR_MIGRATION_MARKER_FILE, IStorage::TYPE_SAVE));
}

TEST_F(CQmUserdirMigration, MigratesRootOnlyLegacyConfig)
{
	WriteLegacy("settings_qmclient.cfg", "qm_fast_input 1\n");
	WriteLegacy("qmclient_profiles.cfg", "legacy profiles\n");

	ASSERT_TRUE(qm_storage::MigrateLegacyUserDirectory(m_pStorage.get(), m_LegacyDir.string().c_str()));

	EXPECT_EQ(ReadTarget("settings_qmclient.cfg"), "qm_fast_input 1\n");
	EXPECT_EQ(ReadTarget("qmclient_profiles.cfg"), "legacy profiles\n");
	EXPECT_EQ(ReadTarget(qm_storage::USERDIR_MIGRATION_MARKER_FILE), "1\n");
}

TEST_F(CQmUserdirMigration, MigratedLegacyLayoutIsNormalizedAfterCopy)
{
	WriteLegacy("qmclient/settings.cfg", "qm_fast_input 1\n");
	WriteLegacy("qmclient/qmclient_profiles.cfg", "legacy profiles\n");
	WriteLegacy("qmclient/statistics.json", "legacy statistics\n");

	ASSERT_TRUE(qm_storage::MigrateLegacyUserDirectory(m_pStorage.get(), m_LegacyDir.string().c_str()));
	ASSERT_TRUE(qm_storage::MigrateStorageLayout(m_pStorage.get()));

	EXPECT_EQ(ReadTarget("qmclient/settings.cfg"), "qm_fast_input 1\n");
	EXPECT_EQ(ReadTarget(qm_storage::PROFILES_FILE), "legacy profiles\n");
	EXPECT_EQ(ReadTarget(qm_storage::STATISTICS_FILE), "legacy statistics\n");
	EXPECT_FALSE(m_pStorage->FileExists("qmclient/qmclient_profiles.cfg", IStorage::TYPE_SAVE));
	EXPECT_FALSE(m_pStorage->FileExists("qmclient/statistics.json", IStorage::TYPE_SAVE));
}

TEST_F(CQmUserdirMigration, MigrationRunsOnlyOnceAfterCompletionMarker)
{
	WriteLegacy("qmclient/settings.cfg", "first\n");
	ASSERT_TRUE(qm_storage::MigrateLegacyUserDirectory(m_pStorage.get(), m_LegacyDir.string().c_str()));
	EXPECT_EQ(ReadTarget("qmclient/settings.cfg"), "first\n");

	WriteLegacy("qmclient/settings.cfg", "second\n");
	WriteLegacy("autoexec.cfg", "bind y say second\n");
	ASSERT_TRUE(qm_storage::MigrateLegacyUserDirectory(m_pStorage.get(), m_LegacyDir.string().c_str()));

	EXPECT_EQ(ReadTarget("qmclient/settings.cfg"), "first\n");
	EXPECT_FALSE(m_pStorage->FileExists("autoexec.cfg", IStorage::TYPE_SAVE));
}
