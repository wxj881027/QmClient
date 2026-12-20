#include <base/fs.h>

#include <engine/shared/json.h>
#include <engine/storage.h>

#include <game/client/components/qmclient/qm_local_state_file.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <cstdlib>
#include <memory>
#include <string>

namespace
{
	class CQmLocalStateFileTest : public ::testing::Test
	{
	protected:
		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage;

		void SetUp() override
		{
			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
		}

		std::string StorageRoot() const
		{
			char aRoot[IO_MAX_PATH_LENGTH];
			m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, "", aRoot, sizeof(aRoot));
			std::string Root = aRoot;
			for(char &Char : Root)
			{
				if(Char == '\\')
					Char = '/';
			}
			while(Root.size() > 1 && Root.back() == '/')
				Root.pop_back();
			return Root;
		}

		std::string ReadFile(const std::string &Path) const
		{
			void *pData = nullptr;
			unsigned Size = 0;
			if(!m_pStorage->ReadFile(Path.c_str(), IStorage::TYPE_ABSOLUTE, &pData, &Size))
				return {};
			const std::unique_ptr<void, decltype(&free)> Owner(pData, free);
			return pData != nullptr ? std::string(static_cast<const char *>(pData), Size) : std::string();
		}
	};
} // namespace

TEST(QmLocalStateFile, SerializeExposesDocumentedFields)
{
	SQmLocalStateSnapshot State;
	State.m_Online = true;
	State.m_DummyConnected = true;
	State.m_Active = 0;
	State.m_Main = {true, true, false, 512340, false};
	State.m_Dummy = {true, false, false, 0, true};

	const std::string Json = qm_local_state_file::Serialize(State, 1797000000123LL);
	std::unique_ptr<json_value, decltype(&json_value_free)> Root(json_parse(Json.c_str(), Json.size()), json_value_free);
	ASSERT_NE(Root, nullptr);
	ASSERT_EQ(Root->type, json_object);
	EXPECT_EQ(json_int_get(json_object_get(Root.get(), "schema")), qm_local_state_file::SCHEMA_VERSION);

	const json_value *pTime = json_object_get(Root.get(), "time");
	ASSERT_NE(pTime, nullptr);
	EXPECT_EQ(pTime->type, json_integer);
	EXPECT_EQ(pTime->u.integer, 1797000000123LL);
	EXPECT_EQ(json_boolean_get(json_object_get(Root.get(), "online")), 1);
	EXPECT_EQ(json_boolean_get(json_object_get(Root.get(), "dummy_connected")), 1);
	EXPECT_EQ(json_int_get(json_object_get(Root.get(), "active")), 0);

	const json_value *pMain = json_object_get(Root.get(), "main");
	const json_value *pDummy = json_object_get(Root.get(), "dummy");
	ASSERT_NE(pMain, nullptr);
	ASSERT_NE(pDummy, nullptr);
	EXPECT_EQ(json_boolean_get(json_object_get(pMain, "alive")), 1);
	EXPECT_EQ(json_boolean_get(json_object_get(pMain, "frozen")), 1);
	EXPECT_EQ(json_boolean_get(json_object_get(pMain, "deep_frozen")), 0);
	EXPECT_EQ(json_int_get(json_object_get(pMain, "freeze_end")), 512340);
	EXPECT_EQ(json_boolean_get(json_object_get(pMain, "spec")), 0);
	EXPECT_EQ(json_boolean_get(json_object_get(pDummy, "alive")), 1);
	EXPECT_EQ(json_boolean_get(json_object_get(pDummy, "frozen")), 0);
	EXPECT_EQ(json_boolean_get(json_object_get(pDummy, "deep_frozen")), 0);
	EXPECT_EQ(json_int_get(json_object_get(pDummy, "freeze_end")), 0);
	EXPECT_EQ(json_boolean_get(json_object_get(pDummy, "spec")), 1);
}

TEST_F(CQmLocalStateFileTest, RelativePathAnchorsAtConfigDirectoryAndAbsoluteIsKept)
{
	const std::string Root = StorageRoot();
	ASSERT_FALSE(Root.empty());

	EXPECT_EQ(qm_local_state_file::ResolveConfiguredPath(m_pStorage.get(), "state/local.json"), Root + "/state/local.json");
	EXPECT_EQ(qm_local_state_file::ResolveConfiguredPath(m_pStorage.get(), "state\\local.json"), Root + "/state/local.json");

	std::string Absolute = Root + "/absolute.json";
	EXPECT_EQ(qm_local_state_file::ResolveConfiguredPath(m_pStorage.get(), Absolute.c_str()), Absolute);
}

TEST_F(CQmLocalStateFileTest, InvalidConfiguredPathsAreRejected)
{
	EXPECT_TRUE(qm_local_state_file::ResolveConfiguredPath(m_pStorage.get(), "").empty());
	EXPECT_TRUE(qm_local_state_file::ResolveConfiguredPath(m_pStorage.get(), ".").empty());
	EXPECT_TRUE(qm_local_state_file::ResolveConfiguredPath(m_pStorage.get(), "..").empty());
	EXPECT_TRUE(qm_local_state_file::ResolveConfiguredPath(m_pStorage.get(), "../state.json").empty());
	EXPECT_TRUE(qm_local_state_file::ResolveConfiguredPath(m_pStorage.get(), "state/../state.json").empty());
	EXPECT_TRUE(qm_local_state_file::ResolveConfiguredPath(m_pStorage.get(), "state/").empty());
	EXPECT_TRUE(qm_local_state_file::ResolveConfiguredPath(m_pStorage.get(), std::string(IO_MAX_PATH_LENGTH, 'a').c_str()).empty());
}

TEST_F(CQmLocalStateFileTest, AtomicWriteReplacesFileAndLeavesNoTemporary)
{
	const std::string Path = qm_local_state_file::ResolveConfiguredPath(m_pStorage.get(), "qmclient/local_state.json");
	ASSERT_FALSE(Path.empty());
	ASSERT_TRUE(qm_local_state_file::WriteAtomic(Path.c_str(), "old"));
	ASSERT_EQ(ReadFile(Path), "old");

	EXPECT_TRUE(qm_local_state_file::WriteAtomic(Path.c_str(), "new"));
	EXPECT_EQ(ReadFile(Path), "new");

	char aTemporary[IO_MAX_PATH_LENGTH];
	IStorage::FormatTmpPath(aTemporary, sizeof(aTemporary), Path.c_str());
	EXPECT_FALSE(fs_is_file(aTemporary));
}

TEST_F(CQmLocalStateFileTest, AtomicWriteFailureKeepsTargetAndCleansTemporary)
{
	const std::string Directory = StorageRoot() + "/target-directory";
	ASSERT_EQ(fs_makedir(Directory.c_str()), 0);

	EXPECT_FALSE(qm_local_state_file::WriteAtomic(Directory.c_str(), "should-not-replace-directory"));
	EXPECT_TRUE(fs_is_dir(Directory.c_str()));

	char aTemporary[IO_MAX_PATH_LENGTH];
	IStorage::FormatTmpPath(aTemporary, sizeof(aTemporary), Directory.c_str());
	EXPECT_FALSE(fs_is_file(aTemporary));
}
