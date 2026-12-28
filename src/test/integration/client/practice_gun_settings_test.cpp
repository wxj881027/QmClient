#include <engine/config.h>
#include <engine/console.h>
#include <engine/kernel.h>
#include <engine/shared/config.h>
#include <engine/storage.h>

#include <game/client/client_map_settings.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <memory>

namespace
{
	class PracticeGunSettingsIntegration : public testing::Test
	{
	protected:
		CConfig m_PreviousConfig = g_Config;
		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage;
		std::unique_ptr<IKernel> m_pKernel{IKernel::Create()};
		std::unique_ptr<IConsole> m_pConsole{CreateConsole(CFGFLAG_CLIENT)};
		std::unique_ptr<IConfigManager> m_pConfig{CreateConfigManager()};

		void SetUp() override
		{
			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			m_pKernel->RegisterInterface(m_pStorage.get(), false);
			m_pKernel->RegisterInterface(m_pConsole.get(), false);
			m_pKernel->RegisterInterface(m_pConfig.get(), false);
			m_pConsole->Init();
			m_pConfig->Init();
			m_pConsole->StoreCommands(false);
		}

		void TearDown() override { g_Config = m_PreviousConfig; }

		SPracticeGunSettings Load(const char *pData, int Size)
		{
			m_pConfig->ResetGameSettings();
			return ApplyClientMapSettings(*m_pConsole, pData, Size);
		}
	};
}

TEST_F(PracticeGunSettingsIntegration, ClientConsoleReadsGameVariablesInMapOrderAndSnapshotsValues)
{
	const char aSettings[] = "sv_plasma_range 885\0SV_PLASMA_RANGE \"1234\"; sv_plasma_per_sec 0 # sv_plasma_per_sec 45";
	const auto First = Load(aSettings, sizeof(aSettings));
	EXPECT_EQ(First.m_Range, 1234);
	EXPECT_EQ(First.m_PerSecond, 0);

	const char aNext[] = "sv_plasma_per_sec 9";
	const auto Second = Load(aNext, sizeof(aNext));
	EXPECT_EQ(Second.m_Range, 700);
	EXPECT_EQ(Second.m_PerSecond, 9);
	const auto Empty = Load(nullptr, 0);
	EXPECT_EQ(Empty.m_Range, 700);
	EXPECT_EQ(Empty.m_PerSecond, 3);
	EXPECT_EQ(First.m_Range, 1234);
	EXPECT_EQ(First.m_PerSecond, 0);
}

TEST_F(PracticeGunSettingsIntegration, ServerLimitsAndIntegerValidationUseRegisteredConfig)
{
	const char aLarge[] = "sv_plasma_range 100000\0sv_plasma_per_sec 80\0sv_plasma_range invalid\0sv_plasma_per_sec 2.5";
	const auto High = Load(aLarge, sizeof(aLarge));
	EXPECT_EQ(High.m_Range, 99999);
	EXPECT_EQ(High.m_PerSecond, 50);

	const char aSmall[] = "sv_plasma_range -20\0sv_plasma_per_sec -2";
	const auto Low = Load(aSmall, sizeof(aSmall));
	EXPECT_EQ(Low.m_Range, 1);
	EXPECT_EQ(Low.m_PerSecond, 0);
}

TEST_F(PracticeGunSettingsIntegration, ExecutesOnlyExistingGameCommandsOnceAndRejectsMalformedBlock)
{
	int GameCalls = 0;
	int ForbiddenCalls = 0;
	const auto Count = [](IConsole::IResult *, void *pUser) { ++*static_cast<int *>(pUser); };
	m_pConsole->Register("test_map_allowed", "", CFGFLAG_SERVER | CFGFLAG_GAME, Count, &GameCalls, "");
	m_pConsole->Register("test_map_client", "", CFGFLAG_CLIENT, Count, &ForbiddenCalls, "");
	m_pConsole->Register("test_map_server", "", CFGFLAG_SERVER, Count, &ForbiddenCalls, "");

	const char aSettings[] = "test_map_allowed;test_map_client;test_map_server\0sv_plasma_range 960";
	const auto Valid = Load(aSettings, sizeof(aSettings));
	EXPECT_EQ(Valid.m_Range, 960);
	EXPECT_EQ(GameCalls, 1);
	EXPECT_EQ(ForbiddenCalls, 0);

	const auto Truncated = Load(aSettings, sizeof(aSettings) - 1);
	EXPECT_EQ(Truncated.m_Range, 700);
	EXPECT_EQ(Truncated.m_PerSecond, 3);
	EXPECT_EQ(GameCalls, 1);
	EXPECT_EQ(ForbiddenCalls, 0);
}
