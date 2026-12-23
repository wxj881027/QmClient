#include <game/client/components/hud_media_island_logic.h>

#include <gtest/gtest.h>

TEST(QmHudMediaIslandVisibility, DisabledIslandClearsVisibleAreaAndHudAvoidance)
{
	// 关闭总开关后，即使缓存、换位切片与投票都处于可见状态，也不能显示灵动岛。
	EXPECT_FALSE(QmHudMediaIslandVisible(false, true, true, true));
	EXPECT_FALSE(QmHudMediaIslandVisible(false, true, false, false));
	EXPECT_FALSE(QmHudMediaIslandVisible(false, false, false, false));
	// 开启时任一可见来源都会占用空间。
	EXPECT_TRUE(QmHudMediaIslandVisible(true, true, false, false));
	EXPECT_TRUE(QmHudMediaIslandVisible(true, false, true, false));
	EXPECT_TRUE(QmHudMediaIslandVisible(true, false, false, true));
	EXPECT_FALSE(QmHudMediaIslandVisible(true, false, false, false));

	// 关闭后 HUD 避让区域归零，开启时保留计算出的右边界。
	EXPECT_FLOAT_EQ(QmHudMediaIslandAvoidanceRight(false, 0.0f), 0.0f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandAvoidanceRight(false, 240.0f), 0.0f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandAvoidanceRight(true, 0.0f), 0.0f);
	EXPECT_FLOAT_EQ(QmHudMediaIslandAvoidanceRight(true, 240.0f), 240.0f);
}

TEST(QmHudMediaIslandVisibility, InactiveFramesSkipContentAndOnlyHideAnExistingIsland)
{
	using EAction = EHudMediaIslandFrameAction;
	int Reads = 0;
	const auto HasContent = [&] {
		++Reads;
		return true;
	};
	EXPECT_EQ(QmHudMediaIslandFrameAction(false, true, false, HasContent), EAction::IDLE);
	EXPECT_EQ(QmHudMediaIslandFrameAction(false, true, true, HasContent), EAction::HIDE);
	EXPECT_EQ(QmHudMediaIslandFrameAction(false, false, true, HasContent), EAction::HIDE);
	EXPECT_EQ(QmHudMediaIslandFrameAction(true, false, false, HasContent), EAction::IDLE);
	EXPECT_EQ(Reads, 0);
	EXPECT_EQ(QmHudMediaIslandFrameAction(true, true, false, HasContent), EAction::RENDER);
	EXPECT_EQ(Reads, 1);
}

TEST(QmHudMediaIslandVisibility, HidingTheHudKeepsAnExistingIslandUntilItsContentDisappears)
{
	using EAction = EHudMediaIslandFrameAction;
	const auto Visible = [] { return true; };
	const auto Empty = [] { return false; };
	EXPECT_EQ(QmHudMediaIslandFrameAction(true, false, true, Visible), EAction::IDLE);
	EXPECT_EQ(QmHudMediaIslandFrameAction(true, true, true, Visible), EAction::RENDER);
	EXPECT_EQ(QmHudMediaIslandFrameAction(true, false, true, Empty), EAction::HIDE);
	EXPECT_EQ(QmHudMediaIslandFrameAction(true, true, true, Empty), EAction::HIDE);
	EXPECT_EQ(QmHudMediaIslandFrameAction(true, true, false, Empty), EAction::IDLE);
}
