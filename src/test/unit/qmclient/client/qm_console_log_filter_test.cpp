// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include <game/client/components/qm_console_log_filter.h>

#include <gtest/gtest.h>

// 控制台分类按钮是「风扇式多选」：分类只认日志行的 system 名，不靠内容关键字猜。
// 这里覆盖分类边界、整行解析与掩码匹配三块。

TEST(QmConsoleLogFilter, BindsSystemIsItsOwnCategory)
{
	EXPECT_EQ(QmClassifyConsoleLogSystem("binds"), QM_CONSOLE_LOG_CATEGORY_BINDS);
	EXPECT_EQ(QmClassifyConsoleLogSystem("binds/extra"), QM_CONSOLE_LOG_CATEGORY_BINDS);
	// 前缀相同但不同 system 不能被吞进 Binds
	EXPECT_EQ(QmClassifyConsoleLogSystem("bindsomething"), QM_CONSOLE_LOG_CATEGORY_CLIENT);
	EXPECT_EQ(QmNormalizeConsoleLogFilterMask(QM_CONSOLE_LOG_CATEGORY_BINDS), QM_CONSOLE_LOG_CATEGORY_BINDS);
}

TEST(QmConsoleLogFilter, PlayerChatIsPlayerCategory)
{
	EXPECT_EQ(QmClassifyConsoleLogSystem("chat/all"), QM_CONSOLE_LOG_CATEGORY_PLAYER);
	EXPECT_EQ(QmClassifyConsoleLogSystem("chat/team"), QM_CONSOLE_LOG_CATEGORY_PLAYER);
	EXPECT_EQ(QmClassifyConsoleLogSystem("chat/whisper"), QM_CONSOLE_LOG_CATEGORY_PLAYER);
	// system 名大小写不敏感
	EXPECT_EQ(QmClassifyConsoleLogSystem("CHAT/TEAM"), QM_CONSOLE_LOG_CATEGORY_PLAYER);
}

TEST(QmConsoleLogFilter, CommandEchoesAreCommandCategory)
{
	// 你敲命令的服务器回复
	EXPECT_EQ(QmClassifyConsoleLogSystem("chatresp"), QM_CONSOLE_LOG_CATEGORY_COMMAND);
	// exec / echo / 报错提示
	EXPECT_EQ(QmClassifyConsoleLogSystem("console"), QM_CONSOLE_LOG_CATEGORY_COMMAND);
	// 脚本与菜单输出
	EXPECT_EQ(QmClassifyConsoleLogSystem("chat/client"), QM_CONSOLE_LOG_CATEGORY_COMMAND);
}

TEST(QmConsoleLogFilter, ServerMessagesAreServerCategory)
{
	// 服务器播报与投票走 chat/server，与玩家说话、客户端命令回复分开
	EXPECT_EQ(QmClassifyConsoleLogSystem("chat/server"), QM_CONSOLE_LOG_CATEGORY_SERVER);
	EXPECT_EQ(QmClassifyConsoleLogSystem("server"), QM_CONSOLE_LOG_CATEGORY_SERVER);
	// 服务器下发的 MOTD 属于服务器消息
	EXPECT_EQ(QmClassifyConsoleLogSystem("motd"), QM_CONSOLE_LOG_CATEGORY_SERVER);
	// 名字相近的客户端 system 不能被吞进服务器类
	EXPECT_EQ(QmClassifyConsoleLogSystem("serverbrowser"), QM_CONSOLE_LOG_CATEGORY_CLIENT);
	EXPECT_EQ(QmClassifyConsoleLogSystem("motd_cache"), QM_CONSOLE_LOG_CATEGORY_CLIENT);
}

TEST(QmConsoleLogFilter, ClientDebugLogsAreClientCategory)
{
	EXPECT_EQ(QmClassifyConsoleLogSystem("client"), QM_CONSOLE_LOG_CATEGORY_CLIENT);
	EXPECT_EQ(QmClassifyConsoleLogSystem("client/network"), QM_CONSOLE_LOG_CATEGORY_CLIENT);
	EXPECT_EQ(QmClassifyConsoleLogSystem("demo_recorder"), QM_CONSOLE_LOG_CATEGORY_CLIENT);
	EXPECT_EQ(QmClassifyConsoleLogSystem("input/focus"), QM_CONSOLE_LOG_CATEGORY_CLIENT);
	EXPECT_EQ(QmClassifyConsoleLogSystem("lxmusic"), QM_CONSOLE_LOG_CATEGORY_CLIENT);
	EXPECT_EQ(QmClassifyConsoleLogSystem("gfx/vulkan"), QM_CONSOLE_LOG_CATEGORY_CLIENT);
	EXPECT_EQ(QmClassifyConsoleLogSystem("storage"), QM_CONSOLE_LOG_CATEGORY_CLIENT);
	EXPECT_EQ(QmClassifyConsoleLogSystem(nullptr), QM_CONSOLE_LOG_CATEGORY_CLIENT);
	EXPECT_EQ(QmClassifyConsoleLogSystem(""), QM_CONSOLE_LOG_CATEGORY_CLIENT);
}

TEST(QmConsoleLogFilter, ClassifiesWholeLogLineBySystemName)
{
	const char *pBindLine = "2026-09-11 20:45:42 I binds: bound w = +weapon1";
	EXPECT_EQ(QmClassifyConsoleLogLine(pBindLine, str_length(pBindLine)), QM_CONSOLE_LOG_CATEGORY_BINDS);

	const char *pPlayerLine = "2026-09-11 20:45:42 I chat/team: hd: go left";
	EXPECT_EQ(QmClassifyConsoleLogLine(pPlayerLine, str_length(pPlayerLine)), QM_CONSOLE_LOG_CATEGORY_PLAYER);

	const char *pExecLine = "2026-09-11 20:50:40 I console: executing 'bind\\shift\\s.cfg'";
	EXPECT_EQ(QmClassifyConsoleLogLine(pExecLine, str_length(pExecLine)), QM_CONSOLE_LOG_CATEGORY_COMMAND);

	const char *pMenuLine = "2026-09-11 20:50:40 I chat/client: === 车车 菜单 ===";
	EXPECT_EQ(QmClassifyConsoleLogLine(pMenuLine, str_length(pMenuLine)), QM_CONSOLE_LOG_CATEGORY_COMMAND);

	const char *pServerLine = "2026-09-11 20:50:40 I chat/server: *** 服务器已重置";
	EXPECT_EQ(QmClassifyConsoleLogLine(pServerLine, str_length(pServerLine)), QM_CONSOLE_LOG_CATEGORY_SERVER);

	const char *pMotdLine = "2026-09-11 20:50:40 I motd: DDraceNetwork - ddnet.org";
	EXPECT_EQ(QmClassifyConsoleLogLine(pMotdLine, str_length(pMotdLine)), QM_CONSOLE_LOG_CATEGORY_SERVER);

	const char *pClientLine = "2026-09-11 20:50:40 I demo_recorder: Recording to 'demos/auto/run.demo'";
	EXPECT_EQ(QmClassifyConsoleLogLine(pClientLine, str_length(pClientLine)), QM_CONSOLE_LOG_CATEGORY_CLIENT);

	// 内容里出现 "binds" 字样但 system 不是 binds，不应误判
	const char *pTrapLine = "2026-09-11 20:45:42 I chat/all: someone: binds are broken";
	EXPECT_EQ(QmClassifyConsoleLogLine(pTrapLine, str_length(pTrapLine)), QM_CONSOLE_LOG_CATEGORY_PLAYER);

	// 取不到 system 名时退化为客户端类，而不是崩或者误判
	const char *pNoSystem = "plain message without system prefix";
	EXPECT_EQ(QmClassifyConsoleLogLine(pNoSystem, str_length(pNoSystem)), QM_CONSOLE_LOG_CATEGORY_CLIENT);
	EXPECT_EQ(QmClassifyConsoleLogLine(nullptr, 0), QM_CONSOLE_LOG_CATEGORY_CLIENT);
	EXPECT_EQ(QmClassifyConsoleLogLine("", 0), QM_CONSOLE_LOG_CATEGORY_CLIENT);
}

TEST(QmConsoleLogFilter, ExtractConsoleLogSystem)
{
	char aBuf[64];
	const char *pLine = "2026-09-11 20:45:42 I binds: bound w = +weapon1";
	ASSERT_TRUE(QmExtractConsoleLogSystem(pLine, str_length(pLine), aBuf, sizeof(aBuf)));
	EXPECT_STREQ(aBuf, "binds");

	const char *pPlayerLine = "2026-09-11 20:45:42 I chat/whisper: hd: hi";
	ASSERT_TRUE(QmExtractConsoleLogSystem(pPlayerLine, str_length(pPlayerLine), aBuf, sizeof(aBuf)));
	EXPECT_STREQ(aBuf, "chat/whisper");

	// 长度截断到 system 名尚未写完时，取最后一段作不完整 system 名。
	ASSERT_TRUE(QmExtractConsoleLogSystem(pLine, 24, aBuf, sizeof(aBuf)));
	EXPECT_STREQ(aBuf, "bi");

	EXPECT_FALSE(QmExtractConsoleLogSystem("no separator here", 17, aBuf, sizeof(aBuf)));
	EXPECT_FALSE(QmExtractConsoleLogSystem(nullptr, 0, aBuf, sizeof(aBuf)));
}

TEST(QmConsoleLogFilter, FilterMaskSelectsCategories)
{
	// 只点亮 Binds：只有 binds 行通过
	EXPECT_TRUE(QmConsoleLogCategoryPassesFilter(QM_CONSOLE_LOG_CATEGORY_BINDS, QM_CONSOLE_LOG_CATEGORY_BINDS));
	EXPECT_FALSE(QmConsoleLogCategoryPassesFilter(QM_CONSOLE_LOG_CATEGORY_PLAYER, QM_CONSOLE_LOG_CATEGORY_BINDS));
	EXPECT_FALSE(QmConsoleLogCategoryPassesFilter(QM_CONSOLE_LOG_CATEGORY_COMMAND, QM_CONSOLE_LOG_CATEGORY_BINDS));
	EXPECT_FALSE(QmConsoleLogCategoryPassesFilter(QM_CONSOLE_LOG_CATEGORY_CLIENT, QM_CONSOLE_LOG_CATEGORY_BINDS));
	EXPECT_FALSE(QmConsoleLogCategoryPassesFilter(QM_CONSOLE_LOG_CATEGORY_SERVER, QM_CONSOLE_LOG_CATEGORY_BINDS));

	// 服务器类与客户端类彼此独立：只看服务器日志时客户端诊断不通过，反之亦然
	EXPECT_TRUE(QmConsoleLogCategoryPassesFilter(QM_CONSOLE_LOG_CATEGORY_SERVER, QM_CONSOLE_LOG_CATEGORY_SERVER));
	EXPECT_FALSE(QmConsoleLogCategoryPassesFilter(QM_CONSOLE_LOG_CATEGORY_CLIENT, QM_CONSOLE_LOG_CATEGORY_SERVER));
	EXPECT_TRUE(QmConsoleLogCategoryPassesFilter(QM_CONSOLE_LOG_CATEGORY_CLIENT, QM_CONSOLE_LOG_CATEGORY_CLIENT));
	EXPECT_FALSE(QmConsoleLogCategoryPassesFilter(QM_CONSOLE_LOG_CATEGORY_SERVER, QM_CONSOLE_LOG_CATEGORY_CLIENT));

	// 全亮：全部通过
	for(const int Category : {QM_CONSOLE_LOG_CATEGORY_CLIENT, QM_CONSOLE_LOG_CATEGORY_PLAYER, QM_CONSOLE_LOG_CATEGORY_COMMAND, QM_CONSOLE_LOG_CATEGORY_BINDS, QM_CONSOLE_LOG_CATEGORY_SERVER})
	{
		EXPECT_TRUE(QmConsoleLogCategoryPassesFilter(Category, QM_CONSOLE_LOG_CATEGORY_ALL));
	}
}

TEST(QmConsoleLogFilter, EmptyMaskExcludesEveryCategory)
{
	// 全部排除是合法状态：日志为空，但顶栏按钮仍然可以恢复。
	EXPECT_EQ(QmNormalizeConsoleLogFilterMask(0), 0);
	EXPECT_EQ(QmNormalizeConsoleLogFilterMask(QM_CONSOLE_LOG_CATEGORY_PLAYER | QM_CONSOLE_LOG_CATEGORY_CLIENT),
		QM_CONSOLE_LOG_CATEGORY_PLAYER | QM_CONSOLE_LOG_CATEGORY_CLIENT);
	for(const int Category : {QM_CONSOLE_LOG_CATEGORY_CLIENT, QM_CONSOLE_LOG_CATEGORY_PLAYER, QM_CONSOLE_LOG_CATEGORY_COMMAND, QM_CONSOLE_LOG_CATEGORY_BINDS, QM_CONSOLE_LOG_CATEGORY_SERVER})
	{
		EXPECT_FALSE(QmConsoleLogCategoryPassesFilter(Category, 0));
		EXPECT_FALSE(QmConsoleLogFilterButtonActive(0, Category));
	}
	EXPECT_FALSE(QmConsoleLogFilterButtonActive(0, QM_CONSOLE_LOG_CATEGORY_ALL));

	// 非法位被清掉
	EXPECT_EQ(QmNormalizeConsoleLogFilterMask(0x7F), QM_CONSOLE_LOG_CATEGORY_ALL);
	EXPECT_EQ(QmNormalizeConsoleLogFilterMask(1 << 20), 0);
	EXPECT_EQ(QmNormalizeConsoleLogFilterMask(QM_CONSOLE_LOG_CATEGORY_PLAYER | (1 << 20)), QM_CONSOLE_LOG_CATEGORY_PLAYER);
}

TEST(QmConsoleLogFilter, AllButtonIsSelectedOnlyWhenEveryCategoryIsEnabled)
{
	EXPECT_FALSE(QmConsoleLogFilterButtonActive(QM_CONSOLE_LOG_CATEGORY_PLAYER, QM_CONSOLE_LOG_CATEGORY_ALL));
	EXPECT_TRUE(QmConsoleLogFilterButtonActive(QM_CONSOLE_LOG_CATEGORY_ALL, QM_CONSOLE_LOG_CATEGORY_ALL));
	EXPECT_TRUE(QmConsoleLogFilterButtonActive(QM_CONSOLE_LOG_CATEGORY_PLAYER, QM_CONSOLE_LOG_CATEGORY_PLAYER));
	EXPECT_TRUE(QmConsoleLogFilterButtonActive(
		QM_CONSOLE_LOG_CATEGORY_PLAYER | QM_CONSOLE_LOG_CATEGORY_CLIENT, QM_CONSOLE_LOG_CATEGORY_PLAYER));
	EXPECT_FALSE(QmConsoleLogFilterButtonActive(QM_CONSOLE_LOG_CATEGORY_CLIENT, QM_CONSOLE_LOG_CATEGORY_PLAYER));
}

TEST(QmConsoleLogFilter, TogglingCategoryExcludesAndRestoresOnlyThatCategory)
{
	const int ExcludedPlayer = QmToggleConsoleLogFilterCategory(QM_CONSOLE_LOG_CATEGORY_ALL, QM_CONSOLE_LOG_CATEGORY_PLAYER);
	EXPECT_EQ(ExcludedPlayer, QM_CONSOLE_LOG_CATEGORY_CLIENT | QM_CONSOLE_LOG_CATEGORY_COMMAND | QM_CONSOLE_LOG_CATEGORY_BINDS | QM_CONSOLE_LOG_CATEGORY_SERVER);
	EXPECT_FALSE(QmConsoleLogCategoryPassesFilter(QM_CONSOLE_LOG_CATEGORY_PLAYER, ExcludedPlayer));
	for(const int Category : {QM_CONSOLE_LOG_CATEGORY_CLIENT, QM_CONSOLE_LOG_CATEGORY_COMMAND, QM_CONSOLE_LOG_CATEGORY_BINDS, QM_CONSOLE_LOG_CATEGORY_SERVER})
	{
		EXPECT_TRUE(QmConsoleLogCategoryPassesFilter(Category, ExcludedPlayer));
		EXPECT_TRUE(QmConsoleLogFilterButtonActive(ExcludedPlayer, Category));
	}
	EXPECT_FALSE(QmConsoleLogFilterButtonActive(ExcludedPlayer, QM_CONSOLE_LOG_CATEGORY_PLAYER));
	EXPECT_FALSE(QmConsoleLogFilterButtonActive(ExcludedPlayer, QM_CONSOLE_LOG_CATEGORY_ALL));

	EXPECT_EQ(QmToggleConsoleLogFilterCategory(ExcludedPlayer, QM_CONSOLE_LOG_CATEGORY_PLAYER), QM_CONSOLE_LOG_CATEGORY_ALL);
}

TEST(QmConsoleLogFilter, MultipleCategoryTogglesKeepEarlierExclusions)
{
	const int ExcludedPlayer = QmToggleConsoleLogFilterCategory(QM_CONSOLE_LOG_CATEGORY_ALL, QM_CONSOLE_LOG_CATEGORY_PLAYER);
	const int ExcludedPlayerAndBinds = QmToggleConsoleLogFilterCategory(ExcludedPlayer, QM_CONSOLE_LOG_CATEGORY_BINDS);
	EXPECT_EQ(ExcludedPlayerAndBinds, QM_CONSOLE_LOG_CATEGORY_CLIENT | QM_CONSOLE_LOG_CATEGORY_COMMAND | QM_CONSOLE_LOG_CATEGORY_SERVER);
	EXPECT_FALSE(QmConsoleLogCategoryPassesFilter(QM_CONSOLE_LOG_CATEGORY_PLAYER, ExcludedPlayerAndBinds));
	EXPECT_FALSE(QmConsoleLogCategoryPassesFilter(QM_CONSOLE_LOG_CATEGORY_BINDS, ExcludedPlayerAndBinds));
	EXPECT_TRUE(QmConsoleLogCategoryPassesFilter(QM_CONSOLE_LOG_CATEGORY_CLIENT, ExcludedPlayerAndBinds));
	EXPECT_TRUE(QmConsoleLogCategoryPassesFilter(QM_CONSOLE_LOG_CATEGORY_COMMAND, ExcludedPlayerAndBinds));
	EXPECT_TRUE(QmConsoleLogCategoryPassesFilter(QM_CONSOLE_LOG_CATEGORY_SERVER, ExcludedPlayerAndBinds));
	EXPECT_FALSE(QmConsoleLogFilterButtonActive(ExcludedPlayerAndBinds, QM_CONSOLE_LOG_CATEGORY_ALL));
}

TEST(QmConsoleLogFilter, AllButtonRestoresEveryExcludedCategory)
{
	const int ExcludedPlayerAndBinds = QmToggleConsoleLogFilterCategory(
		QmToggleConsoleLogFilterCategory(QM_CONSOLE_LOG_CATEGORY_ALL, QM_CONSOLE_LOG_CATEGORY_PLAYER),
		QM_CONSOLE_LOG_CATEGORY_BINDS);
	const int Restored = QmToggleConsoleLogFilterCategory(ExcludedPlayerAndBinds, QM_CONSOLE_LOG_CATEGORY_ALL);
	EXPECT_EQ(Restored, QM_CONSOLE_LOG_CATEGORY_ALL);
	EXPECT_EQ(QmToggleConsoleLogFilterCategory(Restored, QM_CONSOLE_LOG_CATEGORY_ALL), QM_CONSOLE_LOG_CATEGORY_ALL);
	EXPECT_TRUE(QmConsoleLogFilterButtonActive(Restored, QM_CONSOLE_LOG_CATEGORY_ALL));
}

TEST(QmConsoleLogFilter, TurningOffLastCategoryKeepsEmptyStateRecoverable)
{
	int Mask = QM_CONSOLE_LOG_CATEGORY_ALL;
	for(const int Category : {QM_CONSOLE_LOG_CATEGORY_PLAYER, QM_CONSOLE_LOG_CATEGORY_CLIENT, QM_CONSOLE_LOG_CATEGORY_SERVER, QM_CONSOLE_LOG_CATEGORY_COMMAND, QM_CONSOLE_LOG_CATEGORY_BINDS})
		Mask = QmToggleConsoleLogFilterCategory(Mask, Category);
	EXPECT_EQ(Mask, 0);

	// 空状态下任一分类按钮或「全部」都可恢复。
	EXPECT_EQ(QmToggleConsoleLogFilterCategory(Mask, QM_CONSOLE_LOG_CATEGORY_PLAYER), QM_CONSOLE_LOG_CATEGORY_PLAYER);
	EXPECT_EQ(QmToggleConsoleLogFilterCategory(Mask, QM_CONSOLE_LOG_CATEGORY_ALL), QM_CONSOLE_LOG_CATEGORY_ALL);
}
