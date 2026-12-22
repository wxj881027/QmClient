#include <base/detect.h>

#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/cards/QmCardCatalog.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

TEST(QmGeneralCards, InternalSettingsCanFindTheirSharedCardBeforeOpeningThePage)
{
	qm_card_order::CModel Model;
	Model.SetEntries(qm_card_registry::BuildDefaultEntries());
	struct SCase
	{
		const char *m_pQuery;
		const char *m_pCard;
	};
	const SCase aCases[] = {
		{"cl_dyncam", "deck:general-game"},
		{"Switch weapon when out of ammo", "deck:general-game"},
		{"qm_spawn_weapon", "deck:general-game"},
		{"出生默认武器", "deck:general-game"},
		{"重生默认武器", "deck:general-game"},
		{"动态镜头", "deck:general-game"},
		{"cl_languagefile", "deck:general-language"},
		{"qm_language_follow_system", "deck:general-language"},
		{"Follow system language", "deck:general-language"},
		{"跟随系统语言", "deck:general-language"},
		{"cl_refresh_rate", "deck:graphics-display"},
		{"省电", "deck:graphics-display"},
		{"qm_net_qos", "deck:ddnet-prediction"},
		{"cl_auto_demo_max", "deck:general-recording"},
		{"Automatically take statboard screenshot", "deck:general-recording"},
		{"自动录像", "deck:general-recording"},
#if defined(CONF_FAMILY_WINDOWS)
		{"qm_screenshot_clipboard", "deck:general-recording"},
		{"Automatically copy manual screenshots to clipboard", "deck:general-recording"},
		{"剪贴板", "deck:general-recording"},
#endif
		{"Chat Binds", "deck:tclient-info-files"},
		{"Export configuration package", "deck:tclient-info-files"},
		{"导出配置包", "deck:tclient-info-files"},
		{"配置文件", "deck:tclient-info-files"},
	};
	for(const auto &Case : aCases)
	{
		SCOPED_TRACE(Case.m_pQuery);
		const auto Results = qm_card_registry::SearchCards(Case.m_pQuery, Model);
		const auto It = std::find_if(Results.begin(), Results.end(), [&](const auto &Result) {
			return std::string(Result.m_pStableId) == Case.m_pCard;
		});
		ASSERT_NE(It, Results.end());
		EXPECT_TRUE(qm_card_catalog::HasCardModule(It->m_pStableId));
		EXPECT_STREQ(It->m_Target.m_pStableId, Case.m_pCard);
	}
}

TEST(QmGeneralCards, SearchKeepsTheUsersSavedCardLocation)
{
	const auto Defaults = qm_card_registry::BuildDefaultEntries();
	qm_card_order::CModel Model;
	Model.SetEntries(Defaults);
	Model.MoveToTab("deck:graphics-display", "function", 2, 0);
	char aSaved[32768];
	ASSERT_TRUE(Model.Serialize(aSaved, sizeof(aSaved)));
	qm_card_order::CModel Reloaded;
	ASSERT_TRUE(Reloaded.LoadMerged(aSaved, Defaults));
	const auto Results = qm_card_registry::SearchCards("cl_refresh_rate", Reloaded);
	const auto It = std::find_if(Results.begin(), Results.end(), [](const auto &Result) {
		return std::string(Result.m_pStableId) == "deck:graphics-display";
	});
	ASSERT_NE(It, Results.end());
	EXPECT_STREQ(It->m_Target.m_pTab, "function");
	EXPECT_TRUE(qm_card_catalog::HasCardModule(It->m_pStableId));
}
