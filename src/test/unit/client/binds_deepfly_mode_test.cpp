#include <game/client/components/binds_deepfly_mode.h>

#include <engine/keys.h>

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

TEST(BindCommandNormalization, LeavesRoomForTerminatorWhenSeparatorAndCharacterDoNotFit)
{
	char aNormalized[] = ".....";
	NormalizeBindCommand("ab c", aNormalized, 4);
	EXPECT_STREQ(aNormalized, "ab");
	EXPECT_EQ(aNormalized[4], '.');

	NormalizeBindCommand("ab c", aNormalized, 5);
	EXPECT_STREQ(aNormalized, "ab c");
}

TEST(DeepflyBindMode, EndsAtAnUnquotedComment)
{
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("echo \"DF #1; ready\"; +fire # note; +toggle cl_dummy_hammer 1 0"), DEEPFLY_MODE_NORMAL);
}

TEST(DeepflyBindMode, AcceptsTheConsoleMultiCommandPrefix)
{
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("mc;+fire;+toggle cl_dummy_hammer 1 0"), DEEPFLY_MODE_DF);
}

TEST(TopLevelBindCommand, KeepsLongArgumentsAndContinuesAfterSeparator)
{
	const std::string LongCommand = "+toggle cl_dummy_hammer " + std::string(2048, '0') + "1 0";
	const std::string Binding = LongCommand + ";+fire";
	std::vector<std::string> vCommands;
	ForEachTopLevelBindCommand(Binding.c_str(), [&](const char *pCommand) {
		vCommands.emplace_back(pCommand);
	});
	EXPECT_EQ(vCommands, (std::vector<std::string>{LongCommand, "+fire"}));
}

static bool ResolveTestExecFile(void *pUserData, const char *pFilename, std::string &OutContent)
{
	const auto &Files = *static_cast<const std::map<std::string, std::string> *>(pUserData);
	const auto It = Files.find(pFilename);
	if(It == Files.end())
		return false;
	OutContent = It->second;
	return true;
}

TEST(DeepflyBindMode, ResolvesLeafExecScriptsAsInlinedInputCommands)
{
	std::map<std::string, std::string> Files = {
		{"Bind\\切飞不卡锤\\fire.cfg", "+fire\n"},
		{"Bind\\DF.cfg", "echo DF 模式\r\nbind mouse2 \"+fire; +toggle cl_dummy_hammer 1 0\"\r\nbind mouse1 +hook\r\n"},
	};
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("exec Bind\\切飞不卡锤\\fire.cfg; +toggle cl_dummy_hammer 1 0", ResolveTestExecFile, &Files), DEEPFLY_MODE_DF);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("exec Bind\\切飞不卡锤\\fire.cfg; +toggle cl_dummy_hammer 1 0; exec Echo.cfg", ResolveTestExecFile, &Files), DEEPFLY_MODE_CUSTOM);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("exec Bind\\DF.cfg", ResolveTestExecFile, &Files), DEEPFLY_MODE_NONE);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("+fire; +toggle cl_dummy_hammer 1 0; exec Bind\\DF.cfg", ResolveTestExecFile, &Files), DEEPFLY_MODE_CUSTOM);
}

TEST(DeepflyBindMode, PrimaryMouseFireBindingsDecideTheMode)
{
	const SDeepflyBinding aNormalWithSpareDf[] = {
		{KEY_I, "+fire; +toggle cl_dummy_hammer 1 0"},
		{KEY_MOUSE_1, "+hook"},
		{KEY_MOUSE_2, "+fire"},
	};
	EXPECT_EQ(DetectDeepflyModeFromBindings(aNormalWithSpareDf, std::size(aNormalWithSpareDf)), DEEPFLY_MODE_NORMAL);

	const SDeepflyBinding aDfWithExecFire[] = {
		{KEY_I, "+fire; +toggle cl_dummy_hammer 1 0"},
		{KEY_MOUSE_1, "+hook"},
		{KEY_MOUSE_2, "exec Bind\\切飞不卡锤\\fire.cfg; +toggle cl_dummy_hammer 1 0"},
	};
	std::map<std::string, std::string> Files = {{"Bind\\切飞不卡锤\\fire.cfg", "+fire\n"}};
	EXPECT_EQ(DetectDeepflyModeFromBindings(aDfWithExecFire, std::size(aDfWithExecFire), ResolveTestExecFile, &Files), DEEPFLY_MODE_DF);

	const SDeepflyBinding aKeyboardFire[] = {
		{KEY_MOUSE_1, "+hook"},
		{KEY_MOUSE_2, "+hook"},
		{KEY_I, "+fire; +toggle cl_dummy_hammer 1 0"},
	};
	EXPECT_EQ(DetectDeepflyModeFromBindings(aKeyboardFire, std::size(aKeyboardFire)), DEEPFLY_MODE_DF);
}

TEST(DeepflyBindMode, DetectsPfFromHookAndDummyHammerToggle)
{
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("+hook; +toggle cl_dummy_hammer 1 0"), DEEPFLY_MODE_PF);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("+toggle cl_dummy_hammer 1 0; +hook; +emote"), DEEPFLY_MODE_PF);
	EXPECT_EQ(DetectDeepflyModeFromBindCommand("+hook; +toggle cl_dummy_hammer 1 0; +left"), DEEPFLY_MODE_CUSTOM);

	// 鼠标左右键互换：mouse1 出钩带分身锤，mouse2 开火 → PF。
	const SDeepflyBinding aSwappedPf[] = {
		{KEY_MOUSE_1, "+hook; +toggle cl_dummy_hammer 1 0"},
		{KEY_MOUSE_2, "+fire"},
	};
	EXPECT_EQ(DetectDeepflyModeFromBindings(aSwappedPf, std::size(aSwappedPf)), DEEPFLY_MODE_PF);
}
