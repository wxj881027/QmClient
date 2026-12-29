#include <game/client/components/qmclient/bind_overview.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <iterator>
#include <vector>

using namespace qm_bind_overview;

TEST(QmBindOverview, KnownCommandsMapToTheirGroups)
{
	EXPECT_EQ(GroupForCommand("+left"), EBindOptionGroup::MOVEMENT);
	EXPECT_EQ(GroupForCommand("+right"), EBindOptionGroup::MOVEMENT);
	EXPECT_EQ(GroupForCommand("say /pause"), EBindOptionGroup::MOVEMENT);
	EXPECT_EQ(GroupForCommand("say /spec"), EBindOptionGroup::MOVEMENT);
	EXPECT_EQ(GroupForCommand("kill"), EBindOptionGroup::MOVEMENT);
	EXPECT_EQ(GroupForCommand("+weapon1"), EBindOptionGroup::WEAPON);
	EXPECT_EQ(GroupForCommand("+nextweapon"), EBindOptionGroup::WEAPON);
	EXPECT_EQ(GroupForCommand("vote yes"), EBindOptionGroup::VOTING);
	EXPECT_EQ(GroupForCommand("+show_chat; chat all"), EBindOptionGroup::CHAT);
	EXPECT_EQ(GroupForCommand("+qm_voice_ptt"), EBindOptionGroup::CHAT);
	EXPECT_EQ(GroupForCommand("toggle cl_dummy 0 1"), EBindOptionGroup::DUMMY);
	EXPECT_EQ(GroupForCommand("dummy_connect"), EBindOptionGroup::DUMMY);
	EXPECT_EQ(GroupForCommand("+toggle_restore cl_dummy_hook 1"), EBindOptionGroup::DUMMY);
	EXPECT_EQ(GroupForCommand("screenshot"), EBindOptionGroup::MISCELLANEOUS);
	EXPECT_EQ(GroupForCommand("toggle_emote_launcher"), EBindOptionGroup::MISCELLANEOUS);
	EXPECT_EQ(GroupForCommand("qm_timeout_disconnect"), EBindOptionGroup::MISCELLANEOUS);
	EXPECT_EQ(GroupForCommand("+bindmenu identity"), EBindOptionGroup::BIND_MENU);
	EXPECT_EQ(GroupForCommand("+bindmenu chat"), EBindOptionGroup::BIND_MENU);
	EXPECT_EQ(GroupForCommand("+bindmenu assets"), EBindOptionGroup::BIND_MENU);
	EXPECT_EQ(GroupForCommand("+bindmenu custom"), EBindOptionGroup::BIND_MENU);
	EXPECT_EQ(GroupForCommand("+bindmenu custom-2"), EBindOptionGroup::BIND_MENU);
	EXPECT_EQ(GroupForCommand("+pie_menu"), EBindOptionGroup::QM_MODES);
	EXPECT_EQ(GroupForCommand("+bindmenu practice"), EBindOptionGroup::FAST_PRACTICE);
	EXPECT_EQ(GroupForCommand("qm_solo_split"), EBindOptionGroup::QM_MODES);
	EXPECT_EQ(GroupForCommand("qm_solo_split_enter"), EBindOptionGroup::QM_MODES);
	EXPECT_EQ(GroupForCommand("qm_solo_split_leave"), EBindOptionGroup::QM_MODES);
	EXPECT_EQ(GroupForCommand("toggle qm_focus_mode 0 1"), EBindOptionGroup::QM_MODES);
	EXPECT_EQ(GroupForCommand("toggle qm_gores 0 1"), EBindOptionGroup::QM_MODES);
	EXPECT_EQ(GroupForCommand("qm_self_kill_toggle"), EBindOptionGroup::QM_MODES);
	EXPECT_EQ(GroupForCommand("qm_self_kill_on"), EBindOptionGroup::QM_MODES);
	EXPECT_EQ(GroupForCommand("qm_self_kill_off"), EBindOptionGroup::QM_MODES);
	EXPECT_EQ(GroupForCommand("toggle qm_show_others_ghosts 0 1"), EBindOptionGroup::QM_MODES);
	EXPECT_EQ(GroupForCommand("+bg_draw"), EBindOptionGroup::QM_MODES);
}

TEST(QmBindOverview, UnknownCommandsFallBackToCustom)
{
	// 默认键位与特殊命令里不在已知动作表中的条目归入“其他”（CUSTOM）。
	EXPECT_EQ(GroupForCommand("+scoreboard"), EBindOptionGroup::MISCELLANEOUS);
	EXPECT_EQ(GroupForCommand("bindfile"), EBindOptionGroup::CUSTOM);
	EXPECT_EQ(GroupForCommand("toggle cl_show_perf 0 1"), EBindOptionGroup::CUSTOM);
	EXPECT_EQ(GroupForCommand(""), EBindOptionGroup::CUSTOM);
}

TEST(QmBindOverview, SingingIsListedInMiscellaneous)
{
	EXPECT_EQ(GroupForCommand("+qm_sing"), EBindOptionGroup::MISCELLANEOUS);
}

TEST(QmBindOverview, FastPracticeMenuCommandsAndGhostToggleHaveTheirOwnGroup)
{
	for(const auto &Entry : qm_practice_menu::s_aFastPracticeEntries)
	{
		if(str_comp(Entry.m_pCommand, "+bindmenu practice") == 0)
			continue;
		EXPECT_EQ(GroupForCommand(Entry.m_pCommand), EBindOptionGroup::FAST_PRACTICE) << Entry.m_pCommand;
		if(Entry.m_pActiveCommand != nullptr)
			EXPECT_EQ(GroupForCommand(Entry.m_pActiveCommand), EBindOptionGroup::FAST_PRACTICE) << Entry.m_pActiveCommand;
	}
	EXPECT_EQ(GroupForCommand("toggle qm_fast_practice_show_main_world 0 1"), EBindOptionGroup::FAST_PRACTICE);
	EXPECT_EQ(GroupForCommand(qm_bind_menu::TriggerCommand(qm_bind_menu::EMenu::PRACTICE)), EBindOptionGroup::FAST_PRACTICE);
	EXPECT_TRUE(std::any_of(std::begin(s_aFastPracticeBindActions), std::end(s_aFastPracticeBindActions), [](const SKnownBindAction &Action) {
		return str_comp(Action.m_pCommand, qm_bind_menu::TriggerCommand(qm_bind_menu::EMenu::PRACTICE)) == 0;
	}));
}

TEST(QmBindOverview, CommandMatchIsExactNotPrefixOrCaseInsensitive)
{
	EXPECT_EQ(GroupForCommand("+lef"), EBindOptionGroup::CUSTOM);
	EXPECT_EQ(GroupForCommand("+left2"), EBindOptionGroup::CUSTOM);
	EXPECT_EQ(GroupForCommand("+left "), EBindOptionGroup::CUSTOM);
	EXPECT_EQ(GroupForCommand(" +left"), EBindOptionGroup::CUSTOM);
	EXPECT_EQ(GroupForCommand("+LEFT"), EBindOptionGroup::CUSTOM);
	EXPECT_EQ(GroupForCommand("Kill"), EBindOptionGroup::CUSTOM);
}

TEST(QmBindOverview, CommonActionsRecognizeEquivalentCustomBindings)
{
	const struct
	{
		const char *m_pCommand;
		const char *m_pCanonical;
	} aCases[] = {
		{" +jump;   +left ", "+left; +jump"},
		{"+right;+jump; emote 2", "+right; +jump"},
		{"+jump;echo \"right; +fire\"; +RIGHT", "+right; +jump"},
		{"echo HDF 模式; bind mouse1 \"+toggle cl_dummy_hammer 1 0\"; bind mouse2 +hook", PRESET_HDF_MODE},
		{"echo DF 模式; bind mouse1 \"+fire; +toggle cl_dummy_hammer 1 0\"; bind mouse2 +hook", PRESET_DF_MODE},
		{"echo rescue; +toggle_restore inp_mousesens 1", "+toggle_restore inp_mousesens 1"},
		{"+toggle cl_mouse_max_distance 2 350; +toggle_restore inp_mousesens 1", PRESET_AIM_45},
		{"echo 你正在使用 45° 瞄准; +toggle cl_mouse_max_distance 2 400; +toggle_restore inp_mousesens 1", PRESET_AIM_45},
	};
	for(const auto &Example : aCases)
	{
		SCOPED_TRACE(Example.m_pCommand);
		const auto *pAction = FindKnownAction(Example.m_pCommand);
		ASSERT_NE(pAction, nullptr);
		EXPECT_EQ(pAction->m_Group, EBindOptionGroup::COMMON);
		EXPECT_STREQ(pAction->m_pCommand, Example.m_pCanonical);
	}
}

TEST(QmBindOverview, FormatPresetBindCommandLocalizesEchoAndUsesConfiguredMaxDistance)
{
	EXPECT_EQ(FormatPresetBindCommand(PRESET_HDF_MODE, 350, "HDF 模式"),
		"echo HDF 模式; bind mouse1 \"+toggle cl_dummy_hammer 1 0\"; bind mouse2 +hook");
	EXPECT_EQ(FormatPresetBindCommand(PRESET_DF_MODE, 350, "DF 模式"),
		"echo DF 模式; bind mouse1 \"+fire; +toggle cl_dummy_hammer 1 0\"; bind mouse2 +hook");
	EXPECT_EQ(FormatPresetBindCommand(PRESET_AIM_45, 350, "你正在使用 45° 瞄准"),
		"echo 你正在使用 45° 瞄准; +toggle cl_mouse_max_distance 2 350; +toggle_restore inp_mousesens 1");
	EXPECT_EQ(FormatPresetBindCommand(PRESET_AIM_45, 2, "45°"),
		"echo 45°; +toggle cl_mouse_max_distance 2 400; +toggle_restore inp_mousesens 1");
	EXPECT_EQ(FormatPresetBindCommand(PRESET_HDF_MODE, 350, "HDF; \"quoted\""),
		"echo \"HDF; \\\"quoted\\\"\"; bind mouse1 \"+toggle cl_dummy_hammer 1 0\"; bind mouse2 +hook");
}

TEST(QmBindOverview, ExtraGameplayCommandsAndQuotedScriptsRemainCustom)
{
	for(const char *pCommand : {"+left; +jump; +fire", "+left; +jump; +jump", "+left; +jump; emote_fake",
		    "+toggle cl_dummy_hammer 1 0; +hook", "+fire; +toggle cl_dummy_hammer 1 0", "+toggle_restore inp_mousesens 12",
		    "+toggle cl_mouse_max_distance 3 350; +toggle_restore inp_mousesens 1",
		    "echo \"+left; +jump\"", "bind x \"+jump; +right\"", "+jump; +left; echo \"unterminated",
		    "+jump; +right; exec other.cfg", "emote 1; echo example"})
		EXPECT_EQ(GroupForCommand(pCommand), EBindOptionGroup::CUSTOM) << pCommand;
}

TEST(QmBindOverview, EveryKnownActionResolvesToItsDeclaredGroup)
{
	for(const SKnownBindAction &Action : s_aKnownBindActions)
	{
		EXPECT_EQ(GroupForCommand(Action.m_pCommand), Action.m_Group) << Action.m_pCommand;
	}
}

TEST(QmBindOverview, KnownActionCommandsAreUnique)
{
	// 表内命令重复会让 GroupForCommand 命中错误分组，必须保持唯一。
	for(size_t Left = 0; Left < std::size(s_aKnownBindActions); ++Left)
	{
		for(size_t Right = Left + 1; Right < std::size(s_aKnownBindActions); ++Right)
		{
			EXPECT_NE(str_comp(s_aKnownBindActions[Left].m_pCommand, s_aKnownBindActions[Right].m_pCommand), 0) << s_aKnownBindActions[Left].m_pCommand;
		}
	}
}

TEST(QmBindOverview, SerializeWritesKeyEqualsCommandPerLine)
{
	const std::vector<SBindOverviewEntry> Entries = {
		{"A", "+left"},
		{"ctrl+shift+g", "toggle cl_show_perf 0 1"},
		{"mouse1", "+fire"},
	};
	EXPECT_EQ(Serialize(Entries),
		"A = +left\n"
		"ctrl+shift+g = toggle cl_show_perf 0 1\n"
		"mouse1 = +fire\n");
}

TEST(QmBindOverview, SerializeEmptyListProducesEmptyText)
{
	EXPECT_EQ(Serialize({}), "");
	EXPECT_TRUE(Serialize(std::vector<SBindOverviewEntry>{}).empty());
}
