#include <game/client/components/tclient/warlist.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>

TEST(QmWarListPlayers, NameAndClanRemainIndependentAcrossSlotReuse)
{
	CQmWarListModel Model;
	ASSERT_TRUE(Model.AddWarEntry("Alice", "", "friendly", "team"));
	ASSERT_TRUE(Model.AddWarEntry("", "Rivals", "blocked", "enemy"));
	Model.RefreshWarTypeIndices();
	ASSERT_TRUE(Model.RebuildWarEntryLookup());

	CWarPlayerData Player;
	ASSERT_TRUE(Player.Refresh(Model, "Alice", "Rivals"));
	EXPECT_TRUE(Player.Enemy());
	EXPECT_TRUE(Player.m_WarName);
	EXPECT_TRUE(Player.m_WarClan);
	EXPECT_STREQ(Player.m_aReason, "friendly");
	EXPECT_FALSE(Player.Current(Model.Revision(), "Alice", "Other"));
	ASSERT_TRUE(Player.Refresh(Model, "Alice", "Other"));
	EXPECT_FALSE(Player.Enemy());
	EXPECT_FALSE(Player.m_WarClan);
	EXPECT_TRUE(Player.m_WarName);
	EXPECT_FALSE(Player.Current(Model.Revision(), "Bob", "Other"));
	ASSERT_TRUE(Player.Refresh(Model, "Bob", "Other"));
	EXPECT_STREQ(Player.m_aReason, "");
	EXPECT_FALSE(Player.m_WarName);
	EXPECT_FALSE(Player.m_WarClan);
}

TEST(QmWarListPlayers, EditingRuleInvalidatesOtherwiseUnchangedSlot)
{
	CQmWarListModel Model;
	ASSERT_TRUE(Model.AddWarEntry("Player", "", "old", "enemy"));
	Model.RefreshWarTypeIndices();
	ASSERT_TRUE(Model.RebuildWarEntryLookup());
	CWarPlayerData Player;
	ASSERT_TRUE(Player.Refresh(Model, "Player", ""));
	ASSERT_TRUE(Player.Current(Model.Revision(), "Player", ""));
	ASSERT_TRUE(Player.Enemy());

	Model.UpdateWarEntry(0, "Player", "", "new", Model.FindWarType("team"));
	EXPECT_FALSE(Player.Current(Model.Revision(), "Player", ""));
	// 编辑后索引还未重建，使用模型现有的线性查找回退。
	ASSERT_TRUE(Player.Refresh(Model, "Player", ""));
	EXPECT_FALSE(Player.Enemy());
	EXPECT_STREQ(Player.m_aReason, "new");
	EXPECT_FALSE(Player.m_WarGroupMatches[WARLIST_BUILTIN_GROUP_ENEMY]);
	EXPECT_TRUE(Player.m_WarGroupMatches[WARLIST_BUILTIN_GROUP_TEAM]);
}

TEST(QmWarListPlayers, DepartureClearsAllDisplayAndPrivacyStateUntilRejoined)
{
	CQmWarListModel Model;
	ASSERT_TRUE(Model.AddWarEntry("A", "", "reason", "enemy"));
	Model.RefreshWarTypeIndices();
	CWarPlayerData Player;
	ASSERT_TRUE(Player.Refresh(Model, "A", ""));
	Player.Departed();
	EXPECT_FALSE(Player.Current(Model.Revision(), "A", ""));
	EXPECT_FALSE(Player.Enemy());
	EXPECT_FALSE(Player.m_WarName);
	EXPECT_FALSE(Player.m_WarGroupMatches[WARLIST_BUILTIN_GROUP_ENEMY]);
	EXPECT_STREQ(Player.m_aReason, "");
	ASSERT_TRUE(Player.Refresh(Model, "A", ""));
	EXPECT_TRUE(Player.Enemy());
	EXPECT_STREQ(Player.m_aReason, "reason");
}

TEST(QmWarListPlayers, FailedGroupGrowthCannotPublishOrRetainAnEnemyDecision)
{
	CQmWarListModel Model;
	ASSERT_TRUE(Model.AddWarEntry("A", "", "reason", "enemy"));
	Model.RefreshWarTypeIndices();
	CWarPlayerData Player;
	ASSERT_TRUE(Player.Refresh(Model, "A", ""));
	ASSERT_TRUE(Player.Enemy());
	ASSERT_TRUE(Model.AddWarEntry("B", "", "new", "custom"));
	// 容器初始容量由平台决定。确保这次刷新确实需要扩容。
	const size_t Capacity = Player.m_WarGroupMatches.capacity();
	for(size_t i = Model.m_WarTypes.size(); i <= Capacity; ++i)
	{
		char aType[MAX_WARLIST_TYPE_LENGTH];
		str_format(aType, sizeof(aType), "g%u", (unsigned)i);
		ASSERT_TRUE(Model.AddWarType(aType, ColorRGBA(1, 0, 0, 1)));
	}
	ASSERT_TRUE(Model.RebuildWarEntryLookup());
	ASSERT_GT(Model.m_WarTypes.size(), Capacity);
	bool Prepared;
	bool Failed;
	{
		CPredictionAllocationFailure Failure;
		Prepared = Player.Refresh(Model, "B", "");
		Failed = Failure.Triggered();
	}
	ASSERT_TRUE(Failed);
	EXPECT_FALSE(Prepared);
	EXPECT_FALSE(Player.Enemy());
	EXPECT_FALSE(Player.Current(Model.Revision(), "B", ""));
	EXPECT_FALSE(Player.Current(Model.Revision(), "A", ""));
	EXPECT_STREQ(Player.m_aReason, "");
	ASSERT_TRUE(Player.Refresh(Model, "B", ""));
	EXPECT_TRUE(Player.Current(Model.Revision(), "B", ""));
	EXPECT_STREQ(Player.m_aReason, "new");
	EXPECT_FALSE(Player.Enemy());
}
