#include <game/client/components/qmclient/wheel_presets.h>
#include <game/client/components/tclient/skinprofiles.h>

#include <gtest/gtest.h>

using namespace qm_wheel_presets;

TEST(QmWheelPresets, ExactUnnamedProfileTakesPriorityOverAnEarlierNamedSuperset)
{
	CProfile LabelOnly;
	str_copy(LabelOnly.m_Label, "Clan style");
	str_copy(LabelOnly.m_Clan, "Qm");
	LabelOnly.Set(PROFILE_FIELD_CLAN, true);
	CProfile WithName = LabelOnly;
	str_copy(WithName.m_Name, "Fixed");
	str_copy(WithName.m_Label, "Fixed name profile");
	WithName.Set(PROFILE_FIELD_NAME, true);

	SPreset Preset;
	ApplyProfileToIdentity(LabelOnly, 0, Preset);
	const std::vector<CProfile> vProfiles{WithName, LabelOnly};
	EXPECT_EQ(MatchProfile(Preset.m_aTees[0], vProfiles), 1);
	EXPECT_STREQ(DefaultIdentityTitle(Preset, vProfiles, "Identity"), "Clan style");
	EXPECT_EQ(MatchProfile(Preset.m_aTees[0], {WithName}), 0);
}

TEST(QmWheelPresets, NamePresetChangesOnlyTheSelectedTeeName)
{
	SPreset Preset;
	Preset.m_aTees[1].m_aValues[NAME] = "分身";
	Preset.m_aTees[1].m_aValues[CLAN] = "unused";
	std::string Command;
	ASSERT_TRUE(BuildCommand(Preset, Command));
	const auto Restored = ParseCommand(Command);
	ASSERT_TRUE(Restored);
	EXPECT_EQ(Restored->m_Type, EType::NAME);
	EXPECT_EQ(Restored->m_aTees[1].m_aValues[NAME], "分身");
	EXPECT_FALSE(Restored->m_aTees[1].m_aValues[CLAN]);
	EXPECT_FALSE(Restored->m_aTees[0].m_aValues[NAME]);
}

TEST(QmWheelPresets, IdentityKeepsDistinctMainAndDummyValues)
{
	SPreset Preset;
	Preset.m_Type = EType::IDENTITY;
	Preset.m_aTees[0].m_aValues[NAME] = "DYL";
	Preset.m_aTees[1].m_aValues[NAME] = "YL";
	Preset.m_aTees[0].m_aValues[SKIN] = "default_v2";
	Preset.m_aTees[1].m_aValues[SKIN] = "default";
	Preset.m_aTees[0].m_aValues[CLAN] = "";
	Preset.m_aTees[0].m_aValues[CUSTOM_COLORS] = "0";
	Preset.m_aTees[1].m_aValues[CUSTOM_COLORS] = "1";
	Preset.m_aTees[1].m_aValues[BODY_COLOR] = "1048831";
	Preset.m_aTees[1].m_aValues[FEET_COLOR] = "2603775";
	std::string Command;
	ASSERT_TRUE(BuildCommand(Preset, Command));
	const auto Restored = ParseCommand(Command);
	ASSERT_TRUE(Restored);
	EXPECT_EQ(Restored->m_Type, EType::IDENTITY);
	EXPECT_EQ(Restored->m_aTees[0].m_aValues, Preset.m_aTees[0].m_aValues);
	EXPECT_EQ(Restored->m_aTees[1].m_aValues, Preset.m_aTees[1].m_aValues);
}

TEST(QmWheelPresets, MixedAssignmentsDoNotCreateACombinedPreset)
{
	const auto Preset = ParseCommand("player_skin \"default\"; cl_asset_game \"default\"; say_team \"help\"");
	EXPECT_FALSE(Preset);
}

TEST(QmWheelPresets, PartialIdentityDoesNotTurnUnspecifiedFieldsIntoResets)
{
	const auto Preset = ParseCommand("player_skin \"default\"; player_clan \"\"");
	ASSERT_TRUE(Preset);
	EXPECT_EQ(Preset->m_Type, EType::IDENTITY);
	EXPECT_FALSE(Preset->m_aTees[0].m_aValues[NAME]);
	EXPECT_FALSE(Preset->m_aTees[0].m_aValues[CUSTOM_COLORS]);
	ASSERT_TRUE(Preset->m_aTees[0].m_aValues[CLAN]);
	EXPECT_TRUE(Preset->m_aTees[0].m_aValues[CLAN]->empty());
}

TEST(QmWheelPresets, ChatPreservesQuotesBackslashesAndSemicolons)
{
	SPreset Preset;
	Preset.m_Type = EType::CHAT;
	Preset.m_Chat = "hi \"tee\"; path\\name # text";
	Preset.m_TeamChat = true;
	std::string Command;
	ASSERT_TRUE(BuildCommand(Preset, Command));
	const auto Restored = ParseCommand(Command);
	ASSERT_TRUE(Restored);
	EXPECT_EQ(Restored->m_Type, EType::CHAT);
	EXPECT_TRUE(Restored->m_TeamChat);
	EXPECT_EQ(Restored->m_Chat, Preset.m_Chat);
}

TEST(QmWheelPresets, AssetSnapshotKeepsAllSupportedCategories)
{
	SPreset Preset;
	Preset.m_Type = EType::ASSETS;
	for(int Index = 0; Index < NUM_ASSETS; ++Index)
		Preset.m_aAssets[Index] = "资源 " + std::to_string(Index);
	std::string Command;
	ASSERT_TRUE(BuildCommand(Preset, Command));
	const auto Restored = ParseCommand(Command);
	ASSERT_TRUE(Restored);
	EXPECT_EQ(Restored->m_Type, EType::ASSETS);
	EXPECT_EQ(Restored->m_aAssets, Preset.m_aAssets);
}

TEST(QmWheelPresets, EmptyAssetFieldsKeepExistingSelections)
{
	SPreset Preset;
	Preset.m_Type = EType::ASSETS;
	Preset.m_aAssets[1] = "default";
	std::string Command;
	ASSERT_TRUE(BuildCommand(Preset, Command));
	const auto Restored = ParseCommand(Command);
	ASSERT_TRUE(Restored);
	EXPECT_TRUE(Restored->m_aAssets[0].empty());
	EXPECT_EQ(Restored->m_aAssets[1], "default");
	EXPECT_TRUE(Restored->m_aAssets[2].empty());
}

TEST(QmWheelPresets, InvalidValuesDoNotReplaceThePreviousCommand)
{
	SPreset Preset;
	Preset.m_Type = EType::IDENTITY;
	std::string Command = "unchanged";
	for(const auto &Value : {"-1", "2", "invalid"})
	{
		SCOPED_TRACE(Value);
		Preset.m_aTees[0].m_aValues[CUSTOM_COLORS] = Value;
		EXPECT_FALSE(BuildCommand(Preset, Command));
		EXPECT_EQ(Command, "unchanged");
	}
}

TEST(QmWheelPresets, RejectsControlCharactersAndInvalidUtf8)
{
	SPreset Preset;
	Preset.m_Type = EType::CHAT;
	std::string Command;
	for(const auto &Value : {std::string("a\nb"), std::string("a\rb"), std::string("a\0b", 3), std::string("\xff")})
	{
		Preset.m_Chat = Value;
		EXPECT_FALSE(BuildCommand(Preset, Command));
	}
}

TEST(QmWheelPresets, RejectsValuesThatWouldBeTruncatedByPlayerConfiguration)
{
	SPreset Preset;
	Preset.m_aTees[0].m_aValues[NAME] = std::string(15, 'a');
	std::string Command;
	EXPECT_TRUE(BuildCommand(Preset, Command));
	Preset.m_aTees[0].m_aValues[NAME] = std::string(16, 'a');
	EXPECT_FALSE(BuildCommand(Preset, Command));
}

TEST(QmWheelPresets, ChecksWheelCapacityAfterEscapingAllFields)
{
	SPreset Preset;
	Preset.m_Type = EType::ASSETS;
	Preset.m_aAssets.fill(std::string(49, 'a'));
	std::string Command;
	EXPECT_TRUE(BuildCommand(Preset, Command));
	Preset.m_aAssets.fill(std::string(49, '"'));
	EXPECT_FALSE(BuildCommand(Preset, Command));
}

TEST(QmWheelPresets, CountryCodesMatchPlayerConfigurationRange)
{
	SPreset Preset;
	Preset.m_Type = EType::IDENTITY;
	std::string Command;
	for(const char *pCode : {"-999", "999"})
	{
		SCOPED_TRACE(pCode);
		Preset.m_aTees[0].m_aValues[COUNTRY] = pCode;
		ASSERT_TRUE(BuildCommand(Preset, Command));
		const auto Restored = ParseCommand(Command);
		ASSERT_TRUE(Restored);
		EXPECT_EQ(Restored->m_aTees[0].m_aValues[COUNTRY], pCode);
	}

	Preset.m_aTees[0].m_aValues[COUNTRY] = "-1000";
	EXPECT_FALSE(BuildCommand(Preset, Command));
	Preset.m_aTees[0].m_aValues[COUNTRY] = "1000";
	EXPECT_FALSE(BuildCommand(Preset, Command));
	EXPECT_FALSE(ParseCommand("player_country 1000"));
}

TEST(QmWheelPresets, CustomScriptsRemainOutsideThePresetEditor)
{
	for(const char *pCommand : {"exec DYL.cfg", "say \"hi\"; kill", "say \"hi\"; say \"again\"", "player_name \"one\"; player_name \"two\"", "player_name \"unterminated", "player_default_eyes 6", "player_color_body 16777216", "player_country -1000", "cl_asset_game \"\""})
	{
		SCOPED_TRACE(pCommand);
		EXPECT_FALSE(ParseCommand(pCommand));
	}
}

TEST(QmWheelPresets, EmptyPresetsCannotCreateNoOpWheelEntries)
{
	std::string Command;
	for(EType Type : {EType::NAME, EType::IDENTITY, EType::CHAT, EType::ASSETS})
	{
		SPreset Preset;
		Preset.m_Type = Type;
		EXPECT_FALSE(BuildCommand(Preset, Command));
	}
}

TEST(QmWheelPresets, CommandsAreClassifiedIntoVisualMenus)
{
	EXPECT_EQ(MenuForType(EType::NAME), qm_bind_menu::EMenu::IDENTITY);
	EXPECT_EQ(MenuForType(EType::IDENTITY), qm_bind_menu::EMenu::IDENTITY);
	EXPECT_EQ(MenuForType(EType::CHAT), qm_bind_menu::EMenu::CHAT);
	EXPECT_EQ(MenuForType(EType::ASSETS), qm_bind_menu::EMenu::ASSETS);
	EXPECT_STREQ(AssetCategoryName(0), "Entities");
	EXPECT_STREQ(AssetCategoryName(NUM_ASSETS - 1), "Strong / Weak");

	EXPECT_EQ(MenuForCommand("player_name \"DYL\""), qm_bind_menu::EMenu::IDENTITY);
	EXPECT_EQ(MenuForCommand("say_team \"ready\""), qm_bind_menu::EMenu::CHAT);
	EXPECT_EQ(MenuForCommand("cl_asset_game \"gamepack\""), qm_bind_menu::EMenu::ASSETS);
	EXPECT_EQ(MenuForCommand("exec DYL.cfg"), std::nullopt);
}

TEST(QmWheelPresets, LegacyConfigKeepsIdentityForVisualPreview)
{
	const auto Preset = ParseLegacyConfig(
		"# old bind wheel identity\n"
		"player_name \"DYL\"\n"
		"player_clan \"Wolf\"\n"
		"player_skin \"default_v2\"\n"
		"player_use_custom_color 1\n"
		"player_color_body 1048831\n"
		"player_color_feet 2603775\n"
		"cl_asset_game \"gamepack\"\n"
		"say \"ready\"\n"
		"unbindall\n");
	ASSERT_TRUE(Preset);
	EXPECT_EQ(Preset->m_Type, EType::IDENTITY);
	ASSERT_TRUE(Preset->m_aTees[0].m_aValues[NAME]);
	EXPECT_EQ(*Preset->m_aTees[0].m_aValues[NAME], "DYL");
	ASSERT_TRUE(Preset->m_aTees[0].m_aValues[CLAN]);
	EXPECT_EQ(*Preset->m_aTees[0].m_aValues[CLAN], "Wolf");
	ASSERT_TRUE(Preset->m_aTees[0].m_aValues[SKIN]);
	EXPECT_EQ(*Preset->m_aTees[0].m_aValues[SKIN], "default_v2");
	EXPECT_EQ(Preset->m_aAssets[1], "gamepack");
	EXPECT_EQ(Preset->m_Chat, "ready");
}

TEST(QmWheelPresets, LegacyConfigHonorsQuotedCommentsAndLineSeparators)
{
	const auto Preset = ParseLegacyConfig(
		"player_name \"A#B\" # trailing comment\n"
		"player_clan \"C\"\r\n"
		"echo ignored\n");
	ASSERT_TRUE(Preset);
	ASSERT_TRUE(Preset->m_aTees[0].m_aValues[NAME]);
	EXPECT_EQ(*Preset->m_aTees[0].m_aValues[NAME], "A#B");
	ASSERT_TRUE(Preset->m_aTees[0].m_aValues[CLAN]);
	EXPECT_EQ(*Preset->m_aTees[0].m_aValues[CLAN], "C");
}

TEST(QmWheelPresets, ExecPathOnlyAcceptsOneScriptCommand)
{
	EXPECT_EQ(ExecPath("exec Binds/主号.cfg"), std::optional<std::string>("Binds/主号.cfg"));
	EXPECT_EQ(ExecPath("exec \"Binds/name with spaces.cfg\""), std::optional<std::string>("Binds/name with spaces.cfg"));
	// 把反斜杠路径放在断言宏外，避免 MSVC 在生成失败提示时再次解释中文前的转义。
	const std::optional<std::string> Expected = R"(Binds\改名字\改名字_轮盘版\狼ヤミ.cfg)";
	const char *pPlain = R"(exec Binds\改名字\改名字_轮盘版\狼ヤミ.cfg)";
	const char *pQuoted = R"(exec "Binds\改名字\改名字_轮盘版\狼ヤミ.cfg")";
	EXPECT_EQ(ExecPath(pPlain), Expected);
	EXPECT_EQ(ExecPath(pQuoted), Expected);
	EXPECT_FALSE(ExecPath("exec one.cfg; exec two.cfg"));
	EXPECT_FALSE(ExecPath("exec \"one.cfg\" trailing"));
	EXPECT_FALSE(ExecPath("exec one.cfg\nsay injected"));
	EXPECT_FALSE(ExecPath("player_name DYL"));
}

TEST(QmWheelPresets, LegacyWheelTriggerFindsTheConfigExecutedByTheKey)
{
	EXPECT_EQ(LegacyWheelExecPath("exec 加载改名字轮盘.cfg; +bindwheel"), std::optional<std::string>("加载改名字轮盘.cfg"));
	EXPECT_EQ(LegacyWheelExecPath("+bindwheel; exec \"Binds/轮盘 副本.cfg\"; echo loaded"),
		std::optional<std::string>("Binds/轮盘 副本.cfg"));
	EXPECT_EQ(LegacyWheelExecPath("exec 加载.cfg; say migrate; +bindwheel"),
		std::optional<std::string>("加载.cfg"));
	EXPECT_FALSE(LegacyWheelExecPath("exec 加载改名字轮盘.cfg"));
	EXPECT_FALSE(LegacyWheelExecPath("+bindwheel"));
	EXPECT_FALSE(LegacyWheelExecPath("exec a.cfg; exec b.cfg; +bindwheel"));
	EXPECT_FALSE(LegacyWheelExecPath("exec a.cfg; +bindwheel identity"));
}

TEST(QmWheelPresets, LegacyWheelMigrationKeepsOtherActionsAndReplacesTheOldTrigger)
{
	EXPECT_EQ(MigrateLegacyWheelCommand("exec 加载改名字轮盘.cfg; +bindwheel", "加载改名字轮盘.cfg", "custom-2"),
		std::optional<std::string>("+bindmenu custom-2"));
	EXPECT_EQ(MigrateLegacyWheelCommand("exec 加载改名字轮盘.cfg; say ready; +bindwheel", "加载改名字轮盘.cfg", "custom-2"),
		std::optional<std::string>("say ready; +bindmenu custom-2"));
	EXPECT_EQ(MigrateLegacyWheelCommand("exec keep.cfg; exec source.cfg; +bindwheel; echo done", "source.cfg", "custom-2"),
		std::optional<std::string>("exec keep.cfg; echo done; +bindmenu custom-2"));
	EXPECT_FALSE(MigrateLegacyWheelCommand("exec \"unterminated", "source.cfg", "custom-2"));
	EXPECT_FALSE(MigrateLegacyWheelCommand("exec source.cfg; +bindwheel", "source.cfg", ""));
	EXPECT_FALSE(MigrateLegacyWheelCommand("exec source.cfg; say ready", "source.cfg", "custom-2"));
	EXPECT_FALSE(MigrateLegacyWheelCommand("exec other.cfg; +bindwheel", "source.cfg", "custom-2"));
}

TEST(QmWheelPresets, LegacyWheelConfigCollectsBindwheelEntriesWithoutExecutingThem)
{
	const auto Config = ParseLegacyWheelConfig(
		"# generated by the old wheel editor\n"
		"delete_all_bindwheel_binds\n"
		"add_bindwheel \"DYL\" \"exec DYL.cfg\"\n"
		"add_bindwheel \"语录\" \"say \\\"a;b\\\"; echo kept\" # trailing\n");
	ASSERT_TRUE(Config);
	EXPECT_TRUE(Config->m_HasDeleteAll);
	ASSERT_EQ(Config->m_vEntries.size(), 2u);
	EXPECT_EQ(Config->m_vEntries[0].m_Name, "DYL");
	EXPECT_EQ(Config->m_vEntries[0].m_Command, "exec DYL.cfg");
	EXPECT_EQ(Config->m_vEntries[1].m_Name, "语录");
	EXPECT_EQ(Config->m_vEntries[1].m_Command, "say \"a;b\"; echo kept");
}

TEST(QmWheelPresets, LegacyWheelConfigRejectsScriptsWithAdditionalActions)
{
	EXPECT_FALSE(ParseLegacyWheelConfig("add_bindwheel \"name\" \"say ready\"\nplayer_name updated\n"));
}

TEST(QmWheelPresets, LegacyWheelConfigRejectsMalformedBindwheelLines)
{
	EXPECT_FALSE(ParseLegacyWheelConfig("add_bindwheel \"missing command\"\n"));
	EXPECT_FALSE(ParseLegacyWheelConfig("add_bindwheel \"name\" \"unterminated\n"));
}

TEST(QmWheelPresets, LegacyWheelConfigAcceptsTheOlderSlotCommand)
{
	const auto Config = ParseLegacyWheelConfig("bindwheel 0 \"旧条目\" \"say old\"\n");
	ASSERT_TRUE(Config);
	ASSERT_EQ(Config->m_vEntries.size(), 1u);
	EXPECT_EQ(Config->m_vEntries[0].m_Name, "旧条目");
	EXPECT_EQ(Config->m_vEntries[0].m_Command, "say old");
	EXPECT_FALSE(ParseLegacyWheelConfig("bindwheel 0 \"missing command\"\n"));
}

TEST(QmWheelPresets, LegacyWheelConfigClearsEarlierEntriesAndReplacesIndexedSlots)
{
	const auto Config = ParseLegacyWheelConfig(
		"add_bindwheel \"discarded\" \"say old\"\n"
		"delete_all_bindwheel_binds\n"
		"bindwheel 2 \"third\" \"say third\"\n"
		"bindwheel 0 \"first\" \"say first\"\n"
		"bindwheel 2 \"replacement\" \"say updated\"\n"
		"add_bindwheel \"last\" \"say last\"\n");
	ASSERT_TRUE(Config);
	ASSERT_EQ(Config->m_vEntries.size(), 3u);
	EXPECT_EQ(Config->m_vEntries[0].m_Name, "first");
	EXPECT_EQ(Config->m_vEntries[1].m_Command, "say updated");
	EXPECT_EQ(Config->m_vEntries[2].m_Name, "last");
}
