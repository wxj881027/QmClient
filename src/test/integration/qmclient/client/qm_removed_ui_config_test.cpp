#include <engine/config.h>
#include <engine/console.h>
#include <engine/kernel.h>
#include <engine/shared/config.h>
#include <engine/storage.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <cstdlib>
#include <memory>
#include <string>

namespace
{
	class CQmRemovedUiConfig : public testing::Test
	{
	protected:
		void SetUp() override
		{
			m_pStorage = m_TestInfo.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			m_pKernel.reset(IKernel::Create());
			m_pConsole = CreateConsole(CFGFLAG_CLIENT);
			m_pConfigManager.reset(CreateConfigManager());
			m_pKernel->RegisterInterface(m_pStorage.get(), false);
			m_pKernel->RegisterInterface(m_pConsole.get(), false);
			m_pKernel->RegisterInterface(m_pConfigManager.get(), false);
			m_pConsole->Init();
			m_pConfigManager->Init();
			m_pConsole->StoreCommands(false);
			g_Config.m_ClSaveSettings = 1;
		}

		void TearDown() override
		{
			g_Config = m_PreviousConfig;
		}

		void LoadLegacyConfig(const std::string &Contents)
		{
			IOHANDLE File = m_pStorage->OpenFile("legacy-ui.cfg", IOFLAG_WRITE, IStorage::TYPE_SAVE);
			ASSERT_NE(File, nullptr);
			EXPECT_EQ(io_write(File, Contents.data(), static_cast<unsigned>(Contents.size())), Contents.size());
			ASSERT_EQ(io_close(File), 0);

			m_pConsole->SetUnknownCommandCallback([](const char *pCommand, void *pUser) {
				static_cast<IConfigManager *>(pUser)->StoreUnknownCommand(pCommand);
				return true;
			},
				m_pConfigManager.get());
			ASSERT_TRUE(m_pConsole->ExecuteFile("legacy-ui.cfg", IConsole::CLIENT_ID_UNSPECIFIED, false, IStorage::TYPE_SAVE));
		}

		std::string ReadSavedConfig()
		{
			IOHANDLE File = m_pStorage->OpenFile(s_aConfigDomains[ConfigDomain::QMCLIENT].m_aConfigPath, IOFLAG_READ, IStorage::TYPE_SAVE);
			if(!File)
				return {};
			char *pText = io_read_all_str(File);
			io_close(File);
			const std::string Text = pText != nullptr ? pText : "";
			free(pText);
			return Text;
		}

		CConfig m_PreviousConfig = g_Config;
		CTestInfo m_TestInfo;
		std::unique_ptr<IStorage> m_pStorage;
		std::unique_ptr<IKernel> m_pKernel;
		std::unique_ptr<IConsole> m_pConsole;
		std::unique_ptr<IConfigManager> m_pConfigManager;
	};
}

TEST_F(CQmRemovedUiConfig, LegacySwitchIsNotRegistered)
{
	EXPECT_EQ(m_pConsole->GetCommandInfo("qm_new_ui", CFGFLAG_CLIENT, false), nullptr);
	EXPECT_EQ(m_pConsole->GetCommandInfo("qm_enhanced_rendering", CFGFLAG_CLIENT, false), nullptr);
	EXPECT_EQ(m_pConsole->GetCommandInfo("qm_enhanced_sdf", CFGFLAG_CLIENT, false), nullptr);
}

TEST_F(CQmRemovedUiConfig, RemovedEnhancedSwitchesAreNotSaved)
{
	m_pConfigManager->StoreUnknownCommand("qm_enhanced_rendering 2", ConfigDomain::QMCLIENT);
	m_pConfigManager->StoreUnknownCommand("qm_enhanced_sdf 0", ConfigDomain::QMCLIENT);
	ASSERT_TRUE(m_pConfigManager->Save());
	const std::string Saved = ReadSavedConfig();
	EXPECT_EQ(Saved.find("qm_enhanced_rendering 2"), std::string::npos);
	EXPECT_EQ(Saved.find("qm_enhanced_sdf 0"), std::string::npos);
}

TEST_F(CQmRemovedUiConfig, RemovedBlurSwitchesCannotOverrideMasterAndAreNotSaved)
{
	EXPECT_EQ(m_pConsole->GetCommandInfo("qm_enhanced_blur", CFGFLAG_CLIENT, false), nullptr);
	EXPECT_EQ(m_pConsole->GetCommandInfo("qm_ui_popup_blur", CFGFLAG_CLIENT, false), nullptr);
	g_Config.m_QmGaussianBlur = 1;
	m_pConfigManager->StoreUnknownCommand("qm_enhanced_blur 0", ConfigDomain::QMCLIENT);
	m_pConfigManager->StoreUnknownCommand("QM_UI_POPUP_BLUR 0", ConfigDomain::QMCLIENT);
	m_pConfigManager->StoreUnknownCommand("qm_ui_popup_blur_extra 7", ConfigDomain::QMCLIENT);
	EXPECT_EQ(g_Config.m_QmGaussianBlur, 1);
	ASSERT_TRUE(m_pConfigManager->Save());
	const std::string Saved = ReadSavedConfig();
	EXPECT_EQ(Saved.find("qm_enhanced_blur 0"), std::string::npos);
	EXPECT_EQ(Saved.find("QM_UI_POPUP_BLUR 0"), std::string::npos);
	EXPECT_NE(Saved.find("qm_ui_popup_blur_extra 7"), std::string::npos);
	m_pConsole->ExecuteLine("qm_gaussian_blur 0");
	EXPECT_EQ(g_Config.m_QmGaussianBlur, 0);
	m_pConsole->ExecuteLine("qm_gaussian_blur 1");
	EXPECT_EQ(g_Config.m_QmGaussianBlur, 1);
}

TEST_F(CQmRemovedUiConfig, SavingLegacyFileDropsUiSwitchAndPreservesOtherSettings)
{
	const char aLegacyConfig[] =
		"qm_new_ui 0\n"
		"QM_NEW_UI 1\n"
		"\tqm_new_ui\t1\n"
		"qm_new_ui_extra 2\n"
		"qm_future_setting 7\n"
		"cl_showhud 0\n";
	ASSERT_NO_FATAL_FAILURE(LoadLegacyConfig(aLegacyConfig));
	EXPECT_EQ(g_Config.m_ClShowhud, 0);

	for(int SaveIndex = 0; SaveIndex < 2; ++SaveIndex)
	{
		SCOPED_TRACE(SaveIndex);
		ASSERT_TRUE(m_pConfigManager->Save());
		const std::string Saved = ReadSavedConfig();
		EXPECT_EQ(Saved.find("qm_new_ui 0"), std::string::npos);
		EXPECT_EQ(Saved.find("QM_NEW_UI 1"), std::string::npos);
		EXPECT_EQ(Saved.find("qm_new_ui\t1"), std::string::npos);
		EXPECT_NE(Saved.find("qm_new_ui_extra 2"), std::string::npos);
		EXPECT_NE(Saved.find("qm_future_setting 7"), std::string::npos);
		EXPECT_NE(Saved.find("cl_showhud 0"), std::string::npos);
	}
}

TEST_F(CQmRemovedUiConfig, ObsoleteSettingsAndTheirAliasesAreNotRegisteredOrSaved)
{
	const char *apRemoved[] = {
		"qm_better_scoreboard",
		"qm_pred_margin_in_freeze",
		"qm_pred_margin_in_freeze_amount",
		"qm_warlist_spectate",
		"tc_pred_margin_in_freeze",
		"tc_pred_margin_in_freeze_amount",
		"tc_warlist_spectate",
		"qm_voice_agc_enable",
		"qm_voice_filter_enable",
		"qm_voice_noise_suppress_enable",
		"qm_voice_noise_suppress_strength",
		"qm_voice_comp_threshold",
		"qm_voice_comp_ratio",
		"qm_voice_comp_attack_ms",
		"qm_voice_comp_release_ms",
		"qm_voice_comp_makeup",
		"qm_voice_limiter",
		"qm_voice_group_mode",
	};
	std::string LegacyConfig;
	for(const char *pName : apRemoved)
	{
		EXPECT_EQ(m_pConsole->GetCommandInfo(pName, CFGFLAG_CLIENT, false), nullptr) << pName;
		LegacyConfig += std::string(pName) + " 1\n";
	}
	LegacyConfig +=
		"\tQM_VOICE_AGC_ENABLE\t1\n"
		"TC_WARLIST_SPECTATE 0\n"
		"qm_voice_agc_enable_extra 7\n"
		"tc_pred_margin_in_freeze_future 9\n"
		"qm_voice_mic_volume 135\n"
		"qm_scoreboard_points 1\n"
		"tc_warlist_scoreboard 0\n";
	ASSERT_NO_FATAL_FAILURE(LoadLegacyConfig(LegacyConfig));
	EXPECT_EQ(g_Config.m_QmVoiceMicVolume, 135);
	EXPECT_EQ(g_Config.m_QmScoreboardPoints, 1);
	EXPECT_EQ(g_Config.m_QmWarListScoreboard, 0);

	for(int SaveIndex = 0; SaveIndex < 2; ++SaveIndex)
	{
		SCOPED_TRACE(SaveIndex);
		ASSERT_TRUE(m_pConfigManager->Save());
		const std::string Saved = ReadSavedConfig();
		for(const char *pName : apRemoved)
			EXPECT_EQ(Saved.find(std::string(pName) + " "), std::string::npos) << pName;
		EXPECT_EQ(Saved.find("QM_VOICE_AGC_ENABLE"), std::string::npos);
		EXPECT_EQ(Saved.find("TC_WARLIST_SPECTATE"), std::string::npos);
		EXPECT_NE(Saved.find("qm_voice_agc_enable_extra 7"), std::string::npos);
		EXPECT_NE(Saved.find("tc_pred_margin_in_freeze_future 9"), std::string::npos);
		EXPECT_NE(Saved.find("qm_voice_mic_volume 135"), std::string::npos);
		EXPECT_NE(Saved.find("qm_scoreboard_points 1"), std::string::npos);
		EXPECT_NE(Saved.find("qm_warlist_scoreboard 0"), std::string::npos);
	}
}
