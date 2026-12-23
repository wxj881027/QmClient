#include <game/client/components/qmclient/scoreboard_skin.h>

#include <gtest/gtest.h>

TEST(QmScoreboardSkin, CopiesMainAndDummyConfiguration)
{
	CConfig Config;
	Config.m_ClDummy = 0;
	ASSERT_TRUE(QmCopyScoreboardSkin(Config, false, "tw", 1, 10, 20));
	EXPECT_STREQ(Config.m_ClPlayerSkin, "tw");
	EXPECT_EQ(Config.m_ClPlayerColorBody, 10);
	EXPECT_EQ(Config.m_ClPlayerColorFeet, 20);
	Config.m_ClDummy = 1;
	ASSERT_TRUE(QmCopyScoreboardSkin(Config, false, "dummy", 0, 30, 40));
	EXPECT_STREQ(Config.m_ClDummySkin, "dummy");
	EXPECT_EQ(Config.m_ClDummyColorBody, 30);
}

TEST(QmScoreboardSkin, CopiesOnlyVisibleColorsEvenWhenCustomizationIsOff)
{
	CConfig Config{};
	ASSERT_TRUE(QmCopyScoreboardSkin(Config, false, "tw", 0, 0x01123456, 0x04abcdef));
	EXPECT_EQ(Config.m_ClPlayerColorBody, 0x123456u);
	EXPECT_EQ(Config.m_ClPlayerColorFeet, 0xabcdefu);
	EXPECT_EQ(Config.m_ClPlayerUseCustomColor, 0);
	Config.m_ClDummy = 1;
	ASSERT_TRUE(QmCopyScoreboardSkin(Config, false, "tw", 1, -1, 0x03123456));
	EXPECT_EQ(Config.m_ClDummyColorBody, 0xffffffu);
	EXPECT_EQ(Config.m_ClDummyColorFeet, 0x123456u);
	EXPECT_FALSE(QmCopyScoreboardSkin(Config, true, "ignored", 0, 0, 0));
	EXPECT_EQ(Config.m_ClDummyColorFeet, 0x123456u);
}

TEST(QmScoreboardSkin, RejectsSixupAndEmptyNames)
{
	CConfig Config;
	EXPECT_FALSE(QmCopyScoreboardSkin(Config, true, "tw", 1, 1, 1));
	EXPECT_FALSE(QmCopyScoreboardSkin(Config, false, "", 1, 1, 1));
}
