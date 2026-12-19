#include <base/windows.h>

#include <engine/config.h>
#include <engine/console.h>
#include <engine/kernel.h>
#include <engine/shared/config.h>
#include <engine/shared/qm_storage_layout.h>
#include <engine/storage.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iterator>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if defined(CONF_FAMILY_WINDOWS)
#include <windows.h>
#endif

namespace
{
	constexpr const char *SETTINGS_PATH = "qmclient/settings.cfg";

	std::string EncodeUtf16(std::u16string_view Text, bool BigEndian)
	{
		std::string Encoded;
		for(const char16_t Unit : Text)
		{
			const char LowByte = static_cast<char>(Unit & 0xff);
			const char HighByte = static_cast<char>(Unit >> 8);
			Encoded.push_back(BigEndian ? HighByte : LowByte);
			Encoded.push_back(BigEndian ? LowByte : HighByte);
		}
		return Encoded;
	}

	struct SWarListSaveState
	{
		bool m_Failed = false;
		const char *m_pLine = "# original warlist";
		static void Save(IConfigManager *pConfig, void *pUser)
		{
			const auto &State = *static_cast<SWarListSaveState *>(pUser);
			if(State.m_Failed)
				pConfig->MarkSaveFailed(ConfigDomain::TCLIENTWARLIST);
			else
				pConfig->WriteLine(State.m_pLine, ConfigDomain::TCLIENTWARLIST);
		}
	};

	struct SThrowingSaveState
	{
		bool m_Throw = false;
		bool m_WritePrefix = true;
		bool m_StandardException = true;
		static void Save(IConfigManager *pConfig, void *pUser)
		{
			const auto &State = *static_cast<SThrowingSaveState *>(pUser);
			if(State.m_WritePrefix)
				pConfig->WriteLine("# callback prefix");
			if(State.m_Throw)
			{
				if(State.m_StandardException)
					throw std::bad_alloc();
				throw 1;
			}
			pConfig->WriteLine("# callback complete");
		}
	};

	class CConfigSession
	{
		std::unique_ptr<IKernel> m_pKernel{IKernel::Create()};
		std::unique_ptr<IConsole> m_pConsole{CreateConsole(CFGFLAG_CLIENT)};
		std::unique_ptr<IConfigManager> m_pConfig{CreateConfigManager()};

	public:
		explicit CConfigSession(IStorage *pStorage)
		{
			m_pKernel->RegisterInterface(pStorage, false);
			m_pKernel->RegisterInterface(m_pConsole.get(), false);
			m_pKernel->RegisterInterface(m_pConfig.get(), false);
			m_pConsole->Init();
			m_pConfig->Init();
			m_pConsole->StoreCommands(false);
			g_Config.m_ClSaveSettings = 1;
		}

		IConfigManager *Config() { return m_pConfig.get(); }
		bool Load(const char *pPath = SETTINGS_PATH)
		{
			return m_pConsole->ExecuteFile(pPath, IConsole::CLIENT_ID_UNSPECIFIED, false, IStorage::TYPE_SAVE, true);
		}
	};

	class CConfigPersistence : public testing::Test
	{
	protected:
		CConfig m_PreviousConfig = g_Config;
		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage;

		void SetUp() override
		{
			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			ASSERT_TRUE(m_pStorage->CreateFolder("qmclient", IStorage::TYPE_SAVE));
			ASSERT_TRUE(m_pStorage->CreateFolder(qm_storage::CONFIG_DIR, IStorage::TYPE_SAVE));
		}

		void TearDown() override { g_Config = m_PreviousConfig; }

		void Write(const char *pPath, std::string_view Content)
		{
			IOHANDLE File = m_pStorage->OpenFile(pPath, IOFLAG_WRITE, IStorage::TYPE_SAVE);
			ASSERT_NE(File, nullptr);
			EXPECT_EQ(io_write(File, Content.data(), Content.size()), Content.size());
			EXPECT_EQ(io_close(File), 0);
		}

		std::string Read(const char *pPath = SETTINGS_PATH)
		{
			void *pData = nullptr;
			unsigned Length = 0;
			const bool Success = m_pStorage->ReadFile(pPath, IStorage::TYPE_SAVE, &pData, &Length);
			std::unique_ptr<void, decltype(&free)> pContent(pData, free);
			EXPECT_TRUE(Success);
			return Success ? std::string(static_cast<const char *>(pData), Length) : std::string();
		}
	};
}

TEST_F(CConfigPersistence, CallbackReportedFailurePreservesSettingsAndWarListEvenWithForce)
{
	CConfigSession Session(m_pStorage.get());
	SWarListSaveState State;
	Session.Config()->RegisterCallback(SWarListSaveState::Save, &State, ConfigDomain::TCLIENTWARLIST);
	ASSERT_TRUE(Session.Config()->Save());
	const char *pWarPath = s_aConfigDomains[ConfigDomain::TCLIENTWARLIST].m_aConfigPath;
	const std::string OldSettings = Read();
	const std::string OldWarList = Read(pWarPath);
	g_Config.m_ClShowhud = !g_Config.m_ClShowhud;
	State.m_Failed = true;
	State.m_pLine = "# new warlist";
	EXPECT_FALSE(Session.Config()->Save());
	EXPECT_EQ(Read(), OldSettings);
	EXPECT_EQ(Read(pWarPath), OldWarList);
	EXPECT_FALSE(Session.Config()->Save(true));
	EXPECT_EQ(Read(), OldSettings);
	EXPECT_EQ(Read(pWarPath), OldWarList);
}

TEST_F(CConfigPersistence, CallbackFailureIsScopedToTheAttemptAndASuccessfulRetryCanPublish)
{
	CConfigSession Session(m_pStorage.get());
	SWarListSaveState State;
	State.m_Failed = true;
	Session.Config()->RegisterCallback(SWarListSaveState::Save, &State, ConfigDomain::TCLIENTWARLIST);
	EXPECT_FALSE(Session.Config()->Save());
	State.m_Failed = false;
	State.m_pLine = "# retry warlist";
	ASSERT_TRUE(Session.Config()->Save());
	const char *pWarPath = s_aConfigDomains[ConfigDomain::TCLIENTWARLIST].m_aConfigPath;
	EXPECT_NE(Read(pWarPath).find("# retry warlist"), std::string::npos);
}

TEST_F(CConfigPersistence, RepeatedSaveUpdatesOwnBaselineAndReloadsSettings)
{
	CConfigSession Session(m_pStorage.get());
	g_Config.m_ClShowhud = 0;
	ASSERT_TRUE(Session.Config()->Save());
	EXPECT_NE(Read().find("cl_showhud 0"), std::string::npos);
	g_Config.m_ClShowhud = 1;
	ASSERT_TRUE(Session.Config()->Save());
	EXPECT_EQ(Read().find("cl_showhud 0"), std::string::npos);

	CConfigSession Reloaded(m_pStorage.get());
	ASSERT_TRUE(Reloaded.Load());
	EXPECT_EQ(g_Config.m_ClShowhud, 1);
}

TEST_F(CConfigPersistence, DisabledSaveLeavesSettingsUntilExplicitForcedSave)
{
	Write(SETTINGS_PATH, "cl_showhud 0\n");
	CConfigSession Session(m_pStorage.get());
	ASSERT_TRUE(Session.Load());
	g_Config.m_ClShowhud = 1;
	g_Config.m_ClSaveSettings = 0;
	EXPECT_TRUE(Session.Config()->Save());
	EXPECT_EQ(Read(), "cl_showhud 0\n");
	ASSERT_TRUE(Session.Config()->Save(true));
	EXPECT_EQ(Read().find("cl_showhud 0"), std::string::npos);
}

TEST_F(CConfigPersistence, UnmodifiedSecondSessionSavesItsOwnSettingsAfterFirstSession)
{
	CConfigSession First(m_pStorage.get());
	CConfigSession Stale(m_pStorage.get());
	// 模拟双开后依次退出：第二实例没有修改启动时的默认值，仍按最后保存者生效。
	// 两个管理器在真实文件上保存；全局配置显式切换为对应实例的内存值。
	g_Config.m_ClShowhud = 0;
	ASSERT_TRUE(First.Config()->Save());
	EXPECT_NE(Read().find("cl_showhud 0"), std::string::npos);
	g_Config.m_ClShowhud = 1;
	ASSERT_TRUE(Stale.Config()->Save());
	EXPECT_EQ(Read().find("cl_showhud 0"), std::string::npos);
	ASSERT_TRUE(Stale.Config()->Save(true));
	ASSERT_TRUE(Stale.Config()->Save());
}

TEST_F(CConfigPersistence, IndependentSaveWritersCanCloseInReverseOrderAndSaveAgain)
{
	Write(SETTINGS_PATH, "cl_showhud 0\n");
	const char *apArgs[] = {"config-persistence-test"};
	auto pOtherStorage = CreateTempStorage(m_Info.StoragePath(), std::size(apArgs), apArgs);
	ASSERT_NE(pOtherStorage, nullptr);
	CConfigSession First(m_pStorage.get());
	ASSERT_TRUE(First.Load());
	CConfigSession Second(pOtherStorage.get());
	ASSERT_TRUE(Second.Load());

	g_Config.m_ClShowhud = 1;
	ASSERT_TRUE(Second.Config()->Save());
	EXPECT_EQ(Read().find("cl_showhud 0"), std::string::npos);
	g_Config.m_ClShowhud = 0;
	ASSERT_TRUE(First.Config()->Save(true));
	EXPECT_NE(Read().find("cl_showhud 0"), std::string::npos);
	g_Config.m_ClShowhud = 1;
	ASSERT_TRUE(Second.Config()->Save());
	EXPECT_EQ(Read().find("cl_showhud 0"), std::string::npos);
}

TEST_F(CConfigPersistence, NewSessionCanLoadAndSaveAfterAnotherSessionWrites)
{
	CConfigSession First(m_pStorage.get());
	g_Config.m_ClShowhud = 0;
	ASSERT_TRUE(First.Config()->Save());

	CConfigSession Reloaded(m_pStorage.get());
	ASSERT_TRUE(Reloaded.Load());
	EXPECT_EQ(g_Config.m_ClShowhud, 0);
	g_Config.m_ClShowhud = 1;
	ASSERT_TRUE(Reloaded.Config()->Save());
	EXPECT_EQ(Read().find("cl_showhud 0"), std::string::npos);
}

TEST_F(CConfigPersistence, ReadableSettingsCreatedBeforeSaveCanBeReplaced)
{
	CConfigSession Session(m_pStorage.get());
	Write(SETTINGS_PATH, "cl_showhud 0\n");
	ASSERT_TRUE(Session.Config()->Save());
	EXPECT_EQ(Read().find("cl_showhud 0"), std::string::npos);
}

TEST_F(CConfigPersistence, ReadableExternalChangeBeforeSaveUsesLastWriterPolicy)
{
	Write(SETTINGS_PATH, "cl_showhud 0\n");
	CConfigSession Session(m_pStorage.get());
	ASSERT_TRUE(Session.Load());
	Write(SETTINGS_PATH, "cl_showhud 1\n");
	ASSERT_TRUE(Session.Config()->Save());
	EXPECT_NE(Read().find("cl_showhud 0"), std::string::npos);
}

TEST_F(CConfigPersistence, DeletedExternalSettingsAreNotRecreatedByStaleSession)
{
	Write(SETTINGS_PATH, "cl_showhud 0\n");
	CConfigSession Session(m_pStorage.get());
	ASSERT_TRUE(Session.Load());
	ASSERT_TRUE(m_pStorage->RemoveFile(SETTINGS_PATH, IStorage::TYPE_SAVE));
	EXPECT_FALSE(Session.Config()->Save());
	EXPECT_FALSE(m_pStorage->FileExists(SETTINGS_PATH, IStorage::TYPE_SAVE));
}

TEST_F(CConfigPersistence, ReadableCommandDomainChangeBeforeSaveUsesLastWriterPolicy)
{
	Write(SETTINGS_PATH, "cl_showhud 0\n");
	Write(qm_storage::PROFILES_FILE, "echo original\n");
	CConfigSession Session(m_pStorage.get());
	Write(qm_storage::PROFILES_FILE, "echo external\n");
	Session.Config()->RegisterCallback([](IConfigManager *pConfig, void *) {
		pConfig->WriteLine("echo last-writer", ConfigDomain::TCLIENTPROFILES);
	},
		nullptr, ConfigDomain::TCLIENTPROFILES);
	ASSERT_TRUE(Session.Config()->Save());
	EXPECT_EQ(Read().find("cl_showhud 0"), std::string::npos);
	EXPECT_NE(Read(qm_storage::PROFILES_FILE).find("echo last-writer"), std::string::npos);
}

TEST_F(CConfigPersistence, UnreadableExternalChangeBeforeSaveStillPreservesOriginal)
{
	Write(SETTINGS_PATH, "cl_showhud 0\n");
	CConfigSession Session(m_pStorage.get());
	ASSERT_TRUE(Session.Load());
	const std::string Invalid = "cl_showhud 1\nplayer_name \"bad\xff\"\n";
	Write(SETTINGS_PATH, Invalid);
	EXPECT_FALSE(Session.Config()->Save(true));
	EXPECT_EQ(Read(), Invalid);
}

TEST_F(CConfigPersistence, InitiallyUnreadableSessionCannotSaveEvenAfterExternalRepair)
{
	Write(SETTINGS_PATH, "player_name \"bad\xff\"\n");
	CConfigSession Session(m_pStorage.get());
	EXPECT_FALSE(Session.Load());
	Write(SETTINGS_PATH, "cl_showhud 0\n");
	EXPECT_FALSE(Session.Config()->Save(true));
	EXPECT_EQ(Read(), "cl_showhud 0\n");
}

TEST_F(CConfigPersistence, InvalidUtf8RejectsWholeLoadAndProtectsOriginal)
{
	const std::string Invalid = "cl_showhud 0\nplayer_name \"bad\xff\"\n";
	Write(SETTINGS_PATH, Invalid);
	CConfigSession Session(m_pStorage.get());
	EXPECT_FALSE(Session.Load());
	EXPECT_EQ(g_Config.m_ClShowhud, DefaultConfig::ClShowhud);
	EXPECT_FALSE(Session.Config()->Save(true));
	EXPECT_EQ(Read(), Invalid);
}

TEST_F(CConfigPersistence, ControlCharacterRejectsWholeLoadAndProtectsOriginal)
{
	const std::string Invalid = "cl_showhud 0\necho bad\x01\n";
	Write(SETTINGS_PATH, Invalid);
	CConfigSession Session(m_pStorage.get());
	EXPECT_FALSE(Session.Load());
	EXPECT_EQ(g_Config.m_ClShowhud, DefaultConfig::ClShowhud);
	EXPECT_FALSE(Session.Config()->Save());
	EXPECT_EQ(Read(), Invalid);
}

TEST_F(CConfigPersistence, NullByteRejectsWholeLoadAndProtectsOriginal)
{
	std::string Invalid = "cl_showhud 0\n";
	Invalid.push_back('\0');
	Invalid += "echo ignored\n";
	Write(SETTINGS_PATH, Invalid);
	CConfigSession Session(m_pStorage.get());
	EXPECT_FALSE(Session.Load());
	EXPECT_EQ(g_Config.m_ClShowhud, DefaultConfig::ClShowhud);
	EXPECT_FALSE(Session.Config()->Save());
	EXPECT_EQ(Read(), Invalid);
}

TEST_F(CConfigPersistence, ValidBomCrLfAndChineseTextLoadAndSave)
{
	Write(SETTINGS_PATH, "\xef\xbb\xbf"
			     "cl_showhud 0\r\nplayer_name \"中文名字\"\r\n");
	CConfigSession Session(m_pStorage.get());
	ASSERT_TRUE(Session.Load());
	EXPECT_EQ(g_Config.m_ClShowhud, 0);
	EXPECT_STREQ(g_Config.m_PlayerName, "中文名字");
	ASSERT_TRUE(Session.Config()->Save());
	EXPECT_NE(Read().find("中文名字"), std::string::npos);
}

TEST_F(CConfigPersistence, StrictlyLoadedUtf16SettingsCanBeSavedAndReloaded)
{
	Write(SETTINGS_PATH, EncodeUtf16(u"\ufeffcl_showhud 1\r\nplayer_name \"中文名字\"\r\n", true));
	CConfigSession Session(m_pStorage.get());
	ASSERT_TRUE(Session.Load());
	ASSERT_EQ(g_Config.m_ClShowhud, 1);
	ASSERT_STREQ(g_Config.m_PlayerName, "中文名字");
	g_Config.m_ClShowhud = 0;

	ASSERT_TRUE(Session.Config()->Save());
	EXPECT_EQ(Read().find('\0'), std::string::npos);
	CConfigSession Reloaded(m_pStorage.get());
	ASSERT_TRUE(Reloaded.Load());
	EXPECT_EQ(g_Config.m_ClShowhud, 0);
	EXPECT_STREQ(g_Config.m_PlayerName, "中文名字");
}

TEST_F(CConfigPersistence, InvalidUtf16TextIsNotOverwritten)
{
	const std::string Invalid = EncodeUtf16(u"\ufeffcl_showhud 0\necho bad\x01\n", false);
	Write(SETTINGS_PATH, Invalid);
	CConfigSession Session(m_pStorage.get());

	EXPECT_FALSE(Session.Load());
	EXPECT_FALSE(Session.Config()->Save(true));
	EXPECT_EQ(Read(), Invalid);
}

TEST_F(CConfigPersistence, LegacyConfigCanBeLoadedAndSavedToMergedFile)
{
	Write("settings_qmclient.cfg", "tc_show_chat_client 0\n");
	CConfigSession Session(m_pStorage.get());
	ASSERT_TRUE(Session.Load("settings_qmclient.cfg"));
	ASSERT_TRUE(Session.Config()->Save(true));
	EXPECT_NE(Read().find("qm_show_chat_client 0"), std::string::npos);
	EXPECT_EQ(Read().find("tc_show_chat_client"), std::string::npos);
}

TEST_F(CConfigPersistence, PartialV2MigrationPreservesPreviousQmSettings)
{
	constexpr const char *pLegacyPath = "settings_qmclient.cfg";
	Write("qmclient/settings_ddnet.cfg", "cl_showhud 0\n");
	Write(pLegacyPath, "tc_jump_hint_text \"legacy jump hint\"\n");

	CConfigSession Session(m_pStorage.get());
	std::vector<const char *> vPaths;
	QmGetVariableConfigLoadPaths(m_pStorage.get(), vPaths);
	for(const char *pPath : vPaths)
		ASSERT_TRUE(Session.Load(pPath));
	ASSERT_TRUE(Session.Config()->Save(true));
	ASSERT_TRUE(QmFinalizeConfigMigration(m_pStorage.get()));
	EXPECT_FALSE(m_pStorage->FileExists(pLegacyPath, IStorage::TYPE_SAVE));

	CConfigSession Reloaded(m_pStorage.get());
	ASSERT_TRUE(Reloaded.Load());
	EXPECT_EQ(g_Config.m_ClShowhud, 0);
	EXPECT_STREQ(g_Config.m_QmJumpHintText, "legacy jump hint");
}

#if defined(CONF_FAMILY_UNIX)
TEST_F(CConfigPersistence, SaveRejectsPathThatWouldAliasTheMainConfig)
{
	// 正式路径刚好能容纳，追加临时后缀后则会被旧的拼接逻辑截成正式路径。
	constexpr size_t ROOT_LENGTH = IO_MAX_PATH_LENGTH - 2 - std::string_view(SETTINGS_PATH).size();
	const std::string FirstLevel = std::string(m_Info.StoragePath()) + "/" + std::string(220, 'a');
	ASSERT_LT(FirstLevel.size() + 1, ROOT_LENGTH);
	const std::string Root = FirstLevel + "/" + std::string(ROOT_LENGTH - FirstLevel.size() - 1, 'b');
	ASSERT_EQ(fs_makedir(FirstLevel.c_str()), 0);
	ASSERT_EQ(fs_makedir(Root.c_str()), 0);
	const std::string ExecutablePath = testing::internal::GetArgvs().front();
	const char *apArgs[] = {ExecutablePath.c_str()};
	m_pStorage = CreateTempStorage(Root.c_str(), std::size(apArgs), apArgs);
	ASSERT_NE(m_pStorage, nullptr);
	ASSERT_TRUE(m_pStorage->CreateFolder("qmclient", IStorage::TYPE_SAVE));
	Write(SETTINGS_PATH, "cl_showhud 0\n");

	CConfigSession Session(m_pStorage.get());
	ASSERT_TRUE(Session.Load());
	g_Config.m_ClShowhud = 1;
	EXPECT_FALSE(Session.Config()->Save());
	EXPECT_STREQ(Session.Config()->LastSaveError(), "stage=path path=qmclient/settings.cfg");
	EXPECT_EQ(Read(), "cl_showhud 0\n");
}
#endif

TEST_F(CConfigPersistence, StagingFailureKeepsAllExistingConfigFiles)
{
	Write(SETTINGS_PATH, "cl_showhud 0\n");
	Write(qm_storage::PROFILES_FILE, "echo original\n");
	CConfigSession Session(m_pStorage.get());
	char aTempPath[IO_MAX_PATH_LENGTH];
	IStorage::FormatTmpPath(aTempPath, sizeof(aTempPath), qm_storage::PROFILES_FILE);
	ASSERT_TRUE(m_pStorage->CreateFolder(aTempPath, IStorage::TYPE_SAVE));
	g_Config.m_ClShowhud = 1;
	EXPECT_FALSE(Session.Config()->Save());
	EXPECT_EQ(Read(), "cl_showhud 0\n");
	EXPECT_EQ(Read(qm_storage::PROFILES_FILE), "echo original\n");
	ASSERT_TRUE(m_pStorage->RemoveFolder(aTempPath, IStorage::TYPE_SAVE));
	EXPECT_TRUE(Session.Config()->Save());
}

#if defined(CONF_FAMILY_UNIX)
TEST_F(CConfigPersistence, MissingCandidateAtValidationKeepsExistingSettings)
{
	const char *pWarList = s_aConfigDomains[ConfigDomain::TCLIENTWARLIST].m_aConfigPath;
	Write(SETTINGS_PATH, "cl_showhud 0\n");
	Write(pWarList, "# existing war list\n");
	CConfigSession Session(m_pStorage.get());
	ASSERT_TRUE(Session.Load());

	Session.Config()->RegisterCallback([](IConfigManager *, void *pUser) {
		auto *pStorage = static_cast<IStorage *>(pUser);
		char aCandidate[IO_MAX_PATH_LENGTH];
		IStorage::FormatTmpPath(aCandidate, sizeof(aCandidate), s_aConfigDomains[ConfigDomain::TCLIENTWARLIST].m_aConfigPath);
		EXPECT_TRUE(pStorage->RemoveFile(aCandidate, IStorage::TYPE_SAVE));
	},
		m_pStorage.get(), ConfigDomain::TCLIENTWARLIST);
	g_Config.m_ClShowhud = 1;

	EXPECT_FALSE(Session.Config()->Save());
	EXPECT_TRUE(std::string_view(Session.Config()->LastSaveError()).starts_with("stage=read_tmp "));
	EXPECT_EQ(Read(), "cl_showhud 0\n");
	EXPECT_EQ(Read(pWarList), "# existing war list\n");
}
#endif

TEST_F(CConfigPersistence, ChangeDuringSerializationKeepsExternalSettings)
{
	Write(SETTINGS_PATH, "cl_showhud 0\n");
	CConfigSession Session(m_pStorage.get());
	Session.Config()->RegisterCallback([](IConfigManager *, void *pUser) {
		auto *pStorage = static_cast<IStorage *>(pUser);
		IOHANDLE File = pStorage->OpenFile(SETTINGS_PATH, IOFLAG_WRITE, IStorage::TYPE_SAVE);
		ASSERT_NE(File, nullptr);
		const char *pContent = "cl_showhud 1\n";
		EXPECT_EQ(io_write(File, pContent, str_length(pContent)), static_cast<unsigned>(str_length(pContent)));
		EXPECT_EQ(io_close(File), 0);
	},
		m_pStorage.get());
	EXPECT_FALSE(Session.Config()->Save());
	EXPECT_EQ(Read(), "cl_showhud 1\n");
}

TEST_F(CConfigPersistence, ReencodingDuringSerializationKeepsExternalSettings)
{
	Write(SETTINGS_PATH, EncodeUtf16(u"\ufeffcl_showhud 0\n", false));
	CConfigSession Session(m_pStorage.get());
	ASSERT_TRUE(Session.Load());
	g_Config.m_ClShowhud = 1;
	Session.Config()->RegisterCallback([](IConfigManager *, void *pUser) {
		auto *pStorage = static_cast<IStorage *>(pUser);
		IOHANDLE File = pStorage->OpenFile(SETTINGS_PATH, IOFLAG_WRITE, IStorage::TYPE_SAVE);
		ASSERT_NE(File, nullptr);
		constexpr std::string_view CONTENT = "cl_showhud 0\n";
		EXPECT_EQ(io_write(File, CONTENT.data(), CONTENT.size()), CONTENT.size());
		EXPECT_EQ(io_close(File), 0);
	},
		m_pStorage.get());

	EXPECT_FALSE(Session.Config()->Save(true));
	EXPECT_STREQ(Session.Config()->LastSaveError(), "stage=read path=qmclient/settings.cfg");
	EXPECT_EQ(Read(), "cl_showhud 0\n");
}

TEST_F(CConfigPersistence, ConcurrentWriterIsRejectedAndLockIsReleasedAfterSave)
{
	CConfigSession First(m_pStorage.get());
	CConfigSession Other(m_pStorage.get());
	struct SContext
	{
		IConfigManager *m_pOther;
		bool m_Attempted = false;
		bool m_Result = true;
	} Context{Other.Config()};
	First.Config()->RegisterCallback([](IConfigManager *, void *pUser) {
		auto &SaveContext = *static_cast<SContext *>(pUser);
		SaveContext.m_Attempted = true;
		SaveContext.m_Result = SaveContext.m_pOther->Save();
	},
		&Context);
	ASSERT_TRUE(First.Config()->Save());
	EXPECT_TRUE(Context.m_Attempted);
	EXPECT_FALSE(Context.m_Result);
	// 保存返回后锁必须已释放，本实例可以再次保存。
	EXPECT_TRUE(First.Config()->Save());
}

TEST_F(CConfigPersistence, ReentrantSaveDoesNotDisturbOuterStagedFiles)
{
	CConfigSession Session(m_pStorage.get());
	bool NestedResult = true;
	Session.Config()->RegisterCallback([](IConfigManager *pConfig, void *pUser) {
		*static_cast<bool *>(pUser) = pConfig->Save();
	},
		&NestedResult);
	g_Config.m_ClShowhud = 0;
	ASSERT_TRUE(Session.Config()->Save());
	EXPECT_FALSE(NestedResult);
	EXPECT_NE(Read().find("cl_showhud 0"), std::string::npos);
}

#if defined(CONF_FAMILY_WINDOWS)
TEST_F(CConfigPersistence, SaveWaitsForAnotherInstanceReleasingTheLock)
{
	CConfigSession Session(m_pStorage.get());
	ASSERT_TRUE(m_pStorage->CreateFolder(qm_storage::RUNTIME_DIR, IStorage::TYPE_SAVE));
	char aLockPath[IO_MAX_PATH_LENGTH];
	m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, qm_storage::CONFIG_SAVE_LOCK_FILE, aLockPath, sizeof(aLockPath));
	const std::wstring Path = windows_utf8_to_wide(aLockPath);
	std::atomic<bool> Holding{false};
	std::atomic<bool> Acquired{false};
	std::atomic<bool> Release{false};
	std::thread Holder([&]() {
		const HANDLE File = CreateFileW(Path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		Acquired = File != INVALID_HANDLE_VALUE;
		Holding = true;
		while(!Release)
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		if(File != INVALID_HANDLE_VALUE)
			CloseHandle(File);
	});
	while(!Holding)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	if(!Acquired)
	{
		Release = true;
		Holder.join();
		FAIL() << "could not hold the config save lock";
	}
	std::thread Releaser([&]() {
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		Release = true;
	});
	g_Config.m_ClShowhud = 0;
	// 另一个实例的保存只需几十毫秒；这次保存应等它放锁而不是立即报错。
	EXPECT_TRUE(Session.Config()->Save(true));
	Releaser.join();
	Holder.join();
	EXPECT_NE(Read().find("cl_showhud 0"), std::string::npos);
}

TEST_F(CConfigPersistence, SaveRetriesReplacementWhileTargetIsBrieflyOpen)
{
	CConfigSession Session(m_pStorage.get());
	Write(SETTINGS_PATH, "cl_showhud 0\n");
	char aPath[IO_MAX_PATH_LENGTH];
	m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, SETTINGS_PATH, aPath, sizeof(aPath));
	const std::wstring Path = windows_utf8_to_wide(aPath);
	std::atomic<bool> Holding{false};
	std::atomic<bool> Acquired{false};
	// 只允许读、不允许删除：读取与保存前的校验都能通过，替换目标则会被短暂挡住。
	std::thread Reader([&]() {
		const HANDLE File = CreateFileW(Path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		Acquired = File != INVALID_HANDLE_VALUE;
		Holding = true;
		std::this_thread::sleep_for(std::chrono::milliseconds(80));
		if(File != INVALID_HANDLE_VALUE)
			CloseHandle(File);
	});
	while(!Holding)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	if(!Acquired)
	{
		Reader.join();
		FAIL() << "could not open the settings file for reading";
	}
	g_Config.m_ClShowhud = 1;
	EXPECT_TRUE(Session.Config()->Save(true));
	Reader.join();
	EXPECT_EQ(Read().find("cl_showhud 0"), std::string::npos);
}

TEST_F(CConfigPersistence, ReadOnlyTargetRemainsInPlaceWhenReplacementFails)
{
	Write(SETTINGS_PATH, "cl_showhud 0\n");
	CConfigSession Session(m_pStorage.get());
	char aPath[IO_MAX_PATH_LENGTH];
	m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, SETTINGS_PATH, aPath, sizeof(aPath));
	const std::wstring Path = windows_utf8_to_wide(aPath);
	ASSERT_NE(SetFileAttributesW(Path.c_str(), FILE_ATTRIBUTE_READONLY), FALSE);
	struct SRestoreAttributes
	{
		const std::wstring &m_Path;
		~SRestoreAttributes() { SetFileAttributesW(m_Path.c_str(), FILE_ATTRIBUTE_NORMAL); }
	} Restore{Path};
	g_Config.m_ClShowhud = 1;
	EXPECT_FALSE(Session.Config()->Save());
	EXPECT_NE(std::string(Session.Config()->LastSaveError()).find("stage=replace"), std::string::npos);
	EXPECT_NE(std::string(Session.Config()->LastSaveError()).find(SETTINGS_PATH), std::string::npos);
	EXPECT_EQ(Read(), "cl_showhud 0\n");
	EXPECT_NE(GetFileAttributesW(Path.c_str()) & FILE_ATTRIBUTE_READONLY, 0u);
	char aTempPath[IO_MAX_PATH_LENGTH];
	IStorage::FormatTmpPath(aTempPath, sizeof(aTempPath), SETTINGS_PATH);
	EXPECT_TRUE(m_pStorage->FileExists(aTempPath, IStorage::TYPE_SAVE));
	ASSERT_NE(SetFileAttributesW(Path.c_str(), FILE_ATTRIBUTE_NORMAL), FALSE);
	EXPECT_TRUE(Session.Config()->Save());
	EXPECT_STREQ(Session.Config()->LastSaveError(), "");
}

TEST_F(CConfigPersistence, ExclusiveExternalReaderCausesLoadAndSaveFailureWithoutDataLoss)
{
	Write(SETTINGS_PATH, "cl_showhud 0\n");
	char aPath[IO_MAX_PATH_LENGTH];
	m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, SETTINGS_PATH, aPath, sizeof(aPath));
	const std::wstring Path = windows_utf8_to_wide(aPath);
	const HANDLE File = CreateFileW(Path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	ASSERT_NE(File, INVALID_HANDLE_VALUE);
	struct SCloseHandle
	{
		HANDLE m_File;
		~SCloseHandle()
		{
			if(m_File != INVALID_HANDLE_VALUE)
				CloseHandle(m_File);
		}
	} Close{File};
	CConfigSession Session(m_pStorage.get());
	EXPECT_FALSE(Session.Load());
	EXPECT_FALSE(Session.Config()->Save(true));
	EXPECT_NE(std::string(Session.Config()->LastSaveError()).find("stage=read"), std::string::npos);
	ASSERT_NE(CloseHandle(Close.m_File), FALSE);
	Close.m_File = INVALID_HANDLE_VALUE;
	EXPECT_EQ(Read(), "cl_showhud 0\n");
	CConfigSession Reloaded(m_pStorage.get());
	EXPECT_TRUE(Reloaded.Load());
	EXPECT_TRUE(Reloaded.Config()->Save());
}
#endif

TEST_F(CConfigPersistence, CallbackAllocationExceptionPreservesBothFilesAndAllowsSameSessionRetry)
{
	CConfigSession Session(m_pStorage.get());
	SThrowingSaveState State;
	SWarListSaveState WarList;
	Session.Config()->RegisterCallback(SThrowingSaveState::Save, &State);
	Session.Config()->RegisterCallback(SWarListSaveState::Save, &WarList, ConfigDomain::TCLIENTWARLIST);
	ASSERT_TRUE(Session.Config()->Save());
	const char *pWarPath = s_aConfigDomains[ConfigDomain::TCLIENTWARLIST].m_aConfigPath;
	const std::string OldSettings = Read();
	const std::string OldWarList = Read(pWarPath);
	char aSettingsCandidate[IO_MAX_PATH_LENGTH], aWarListCandidate[IO_MAX_PATH_LENGTH];
	IStorage::FormatTmpPath(aSettingsCandidate, sizeof(aSettingsCandidate), SETTINGS_PATH);
	IStorage::FormatTmpPath(aWarListCandidate, sizeof(aWarListCandidate), pWarPath);
	g_Config.m_ClShowhud = !g_Config.m_ClShowhud;
	WarList.m_pLine = "# changed warlist";
	State.m_Throw = true;
	for(bool Prefix : {false, true})
	{
		State.m_WritePrefix = Prefix;
		EXPECT_FALSE(Session.Config()->Save(true));
		EXPECT_EQ(Read(), OldSettings);
		EXPECT_EQ(Read(pWarPath), OldWarList);
		EXPECT_FALSE(m_pStorage->FileExists(aSettingsCandidate, IStorage::TYPE_SAVE));
		EXPECT_FALSE(m_pStorage->FileExists(aWarListCandidate, IStorage::TYPE_SAVE));
	}
	State.m_Throw = false;
	ASSERT_TRUE(Session.Config()->Save());
	EXPECT_NE(Read().find("# callback complete"), std::string::npos);
	EXPECT_NE(Read(pWarPath).find("# changed warlist"), std::string::npos);
}

TEST_F(CConfigPersistence, NonStandardCallbackExceptionDoesNotPublishItsPrefix)
{
	CConfigSession Session(m_pStorage.get());
	SThrowingSaveState State;
	Session.Config()->RegisterCallback(SThrowingSaveState::Save, &State);
	ASSERT_TRUE(Session.Config()->Save());
	const std::string Before = Read();
	State.m_Throw = true;
	State.m_StandardException = false;
	EXPECT_FALSE(Session.Config()->Save());
	EXPECT_EQ(Read(), Before);
	State.m_Throw = false;
	ASSERT_TRUE(Session.Config()->Save());
}

TEST_F(CConfigPersistence, CallbackExceptionReleasesTheSaveLockForAnotherSession)
{
	CConfigSession First(m_pStorage.get());
	SThrowingSaveState State;
	State.m_Throw = true;
	First.Config()->RegisterCallback(SThrowingSaveState::Save, &State);
	EXPECT_FALSE(First.Config()->Save());
	CConfigSession Second(m_pStorage.get());
	g_Config.m_ClShowhud = 0;
	ASSERT_TRUE(Second.Config()->Save());
	EXPECT_NE(Read().find("cl_showhud 0"), std::string::npos);
	State.m_Throw = false;
	ASSERT_TRUE(First.Config()->Save());
}

TEST_F(CConfigPersistence, NestedSaveIsRejectedWithoutDisturbingTheOuterCandidate)
{
	CConfigSession Session(m_pStorage.get());
	bool NestedResult = true;
	Session.Config()->RegisterCallback([](IConfigManager *pConfig, void *pUser) {
		pConfig->WriteLine("# before nested save");
		*static_cast<bool *>(pUser) = pConfig->Save(true);
		pConfig->WriteLine("# after nested save");
	},
		&NestedResult);
	ASSERT_TRUE(Session.Config()->Save());
	EXPECT_FALSE(NestedResult);
	const std::string Content = Read();
	EXPECT_NE(Content.find("# before nested save"), std::string::npos);
	EXPECT_NE(Content.find("# after nested save"), std::string::npos);
	EXPECT_TRUE(Session.Config()->Save());
}
