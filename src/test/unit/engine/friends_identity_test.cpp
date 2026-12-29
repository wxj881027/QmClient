#include <base/str.h>

#include <engine/client/friends.h>
#include <engine/shared/config.h>

#include <gtest/gtest.h>

#include <memory>
#include <string>

namespace
{
	class FriendsIdentity : public ::testing::Test
	{
		int m_PreviousIgnoreClan = g_Config.m_ClFriendsIgnoreClan;

	protected:
		std::unique_ptr<CFriends> m_pFriends = std::make_unique<CFriends>();
		void SetUp() override { g_Config.m_ClFriendsIgnoreClan = 0; }
		void TearDown() override { g_Config.m_ClFriendsIgnoreClan = m_PreviousIgnoreClan; }
	};
}

TEST_F(FriendsIdentity, TruncatedNameCanBeFoundAndRemovedUsingItsStoredIdentity)
{
	const std::string Name(MAX_NAME_LENGTH + 8, 'N');
	const std::string StoredName(MAX_NAME_LENGTH - 1, 'N');
	m_pFriends->AddFriend(Name.c_str(), "Clan");
	ASSERT_EQ(m_pFriends->NumFriends(), 1);
	EXPECT_STREQ(m_pFriends->GetFriend(0)->m_aName, StoredName.c_str());
	EXPECT_TRUE(m_pFriends->IsFriend(StoredName.c_str(), "Clan", true));
	m_pFriends->RemoveFriend(StoredName.c_str(), "Clan");
	EXPECT_EQ(m_pFriends->NumFriends(), 0);
}

TEST_F(FriendsIdentity, TruncatedClanUsesTheStoredClanForPlayerMatching)
{
	const std::string Clan(MAX_CLAN_LENGTH + 8, 'C');
	const std::string StoredClan(MAX_CLAN_LENGTH - 1, 'C');
	m_pFriends->AddFriend("Alice", Clan.c_str());
	ASSERT_EQ(m_pFriends->NumFriends(), 1);
	EXPECT_STREQ(m_pFriends->GetFriend(0)->m_aClan, StoredClan.c_str());
	EXPECT_EQ(m_pFriends->GetFriendState("Alice", StoredClan.c_str()), IFriends::FRIEND_PLAYER);
	m_pFriends->RemoveFriend("Alice", StoredClan.c_str());
	EXPECT_EQ(m_pFriends->NumFriends(), 0);
}

TEST_F(FriendsIdentity, RepeatingAnOverlongInputKeepsOneEntryAndItsRevision)
{
	const std::string Name(MAX_NAME_LENGTH + 8, 'N');
	m_pFriends->AddFriend(Name.c_str(), "Clan");
	const uint64_t Added = m_pFriends->Revision();
	m_pFriends->AddFriend(Name.c_str(), "Clan");
	EXPECT_EQ(m_pFriends->NumFriends(), 1);
	EXPECT_EQ(m_pFriends->Revision(), Added);
}

TEST_F(FriendsIdentity, RepeatingTheStoredIdentityUpdatesCategoryAndKeepsPinAndNote)
{
	const std::string Name(MAX_NAME_LENGTH + 8, 'N');
	const std::string StoredName(MAX_NAME_LENGTH - 1, 'N');
	ASSERT_TRUE(m_pFriends->AddCategory("Teammates"));
	m_pFriends->AddFriend(Name.c_str(), "Clan");
	ASSERT_TRUE(m_pFriends->SetFriendPinned(StoredName.c_str(), "Clan", true));
	ASSERT_TRUE(m_pFriends->SetFriendNote(StoredName.c_str(), "Clan", "keep note"));
	const uint64_t Before = m_pFriends->Revision();
	m_pFriends->AddFriend(Name.c_str(), "Clan", "Teammates");
	EXPECT_EQ(m_pFriends->NumFriends(), 1);
	EXPECT_TRUE(m_pFriends->IsFriendPinned(StoredName.c_str(), "Clan"));
	EXPECT_STREQ(m_pFriends->GetFriendNote(StoredName.c_str(), "Clan"), "keep note");
	EXPECT_STREQ(m_pFriends->GetFriendCategory(StoredName.c_str(), "Clan"), "Teammates");
	EXPECT_EQ(m_pFriends->Revision(), Before + 1);
}

TEST_F(FriendsIdentity, Utf8TruncationKeepsOnlyTheCompletePrefixAsIdentity)
{
	const std::string Prefix(MAX_NAME_LENGTH - 2, 'A');
	const std::string Name = Prefix + "中";
	m_pFriends->AddFriend(Name.c_str(), "Clan");
	ASSERT_EQ(m_pFriends->NumFriends(), 1);
	EXPECT_STREQ(m_pFriends->GetFriend(0)->m_aName, Prefix.c_str());
	EXPECT_TRUE(m_pFriends->IsFriend(Prefix.c_str(), "Clan", true));
	m_pFriends->RemoveFriend(Prefix.c_str(), "Clan");
	EXPECT_EQ(m_pFriends->NumFriends(), 0);
}

TEST_F(FriendsIdentity, TruncatedClanFriendStillMatchesOtherMembers)
{
	const std::string Clan(MAX_CLAN_LENGTH + 8, 'C');
	const std::string StoredClan(MAX_CLAN_LENGTH - 1, 'C');
	m_pFriends->AddFriend("", Clan.c_str());
	EXPECT_EQ(m_pFriends->GetFriendState("Other", StoredClan.c_str()), IFriends::FRIEND_CLAN);
	m_pFriends->RemoveFriend("", StoredClan.c_str());
	EXPECT_EQ(m_pFriends->NumFriends(), 0);
}

TEST_F(FriendsIdentity, IgnoreClanStillKeepsTheExistingStoredClan)
{
	g_Config.m_ClFriendsIgnoreClan = 1;
	const std::string Name(MAX_NAME_LENGTH + 8, 'N');
	const std::string StoredName(MAX_NAME_LENGTH - 1, 'N');
	m_pFriends->AddFriend(Name.c_str(), "Original");
	m_pFriends->AddFriend(Name.c_str(), "Changed");
	ASSERT_EQ(m_pFriends->NumFriends(), 1);
	EXPECT_STREQ(m_pFriends->GetFriend(0)->m_aClan, "Original");
	EXPECT_TRUE(m_pFriends->IsFriend(StoredName.c_str(), "Changed", true));
}

TEST_F(FriendsIdentity, SameNameRespectsStoredOrderAndClanFallbackAfterRemoval)
{
	m_pFriends->AddFriend("", "Blue");
	m_pFriends->AddFriend("Alice", "Green");
	m_pFriends->AddFriend("Alice", "Blue");
	ASSERT_TRUE(m_pFriends->SetFriendNote("Alice", "Green", "first"));
	ASSERT_TRUE(m_pFriends->SetFriendNote("Alice", "Blue", "second"));
	EXPECT_EQ(m_pFriends->MatchIdentity("Alice", "Blue", false).m_Index, 2);
	EXPECT_EQ(m_pFriends->MatchIdentity("Alice", "Blue", true).m_Index, 1);
	const auto OtherClan = m_pFriends->MatchIdentity("Alice", "Pink", false);
	EXPECT_EQ(OtherClan.m_Index, -1);
	EXPECT_TRUE(OtherClan.m_KnownName);
	EXPECT_FALSE(m_pFriends->MatchIdentity("Bob", "Blue", true).m_KnownName);
	EXPECT_EQ(m_pFriends->GetFriendState("Alice", "Blue"), IFriends::FRIEND_PLAYER);
	EXPECT_EQ(m_pFriends->GetFriendState("Bob", "Blue"), IFriends::FRIEND_CLAN);
	EXPECT_FALSE(m_pFriends->IsFriend("Bob", "Blue", true));
	EXPECT_TRUE(m_pFriends->IsFriend("Bob", "Blue", false));
	g_Config.m_ClFriendsIgnoreClan = 1;
	EXPECT_STREQ(m_pFriends->GetFriendNote("Alice", "Blue"), "first");
	m_pFriends->RemoveFriend("Alice", "Pink");
	EXPECT_STREQ(m_pFriends->GetFriendNote("Alice", "Pink"), "second");
	EXPECT_EQ(m_pFriends->MatchIdentity("Alice", "Blue", false).m_Index, 1);
	m_pFriends->RemoveFriend("", "Blue");
	EXPECT_EQ(m_pFriends->GetFriendState("Bob", "Blue"), IFriends::FRIEND_NO);
	EXPECT_EQ(m_pFriends->MatchIdentity("Alice", "Blue", false).m_Index, 0);
}

TEST_F(FriendsIdentity, CollidingNamesAndClanRemainSeparateOnReplacement)
{
	// 三项从同一个槽开始查找，匹配时仍需核对保存的完整字节。
	ASSERT_EQ(str_quickhash("Ab"), str_quickhash("BA"));
	m_pFriends->AddFriend("Ab", "Friends");
	m_pFriends->AddFriend("BA", "Friends");
	m_pFriends->AddFriend("", "BA");
	m_pFriends->RemoveFriend("Ab", "Friends");
	EXPECT_FALSE(m_pFriends->IsFriend("Ab", "Friends", true));
	EXPECT_TRUE(m_pFriends->IsFriend("BA", "Friends", true));
	EXPECT_EQ(m_pFriends->GetFriendState("Ab", "BA"), IFriends::FRIEND_CLAN);

	CFriendList Replacement;
	Replacement.m_vCategories = {IFriends::DEFAULT_CATEGORY, IFriends::CLAN_MEMBERS_CATEGORY, IFriends::OFFLINE_CATEGORY};
	auto Player = *m_pFriends->GetFriend(0);
	str_copy(Player.m_aName, "New");
	Replacement.m_vFriends.push_back(Player);
	ASSERT_TRUE(m_pFriends->ReplaceAll(Replacement));
	EXPECT_EQ(m_pFriends->GetFriendState("BA", "Friends"), IFriends::FRIEND_NO);
	EXPECT_EQ(m_pFriends->GetFriendState("Ab", "BA"), IFriends::FRIEND_NO);
	EXPECT_EQ(m_pFriends->MatchIdentity("New", "Friends", false).m_Index, 0);
	Replacement.m_vFriends.push_back(Player);
	EXPECT_FALSE(m_pFriends->ReplaceAll(Replacement));
	EXPECT_TRUE(m_pFriends->IsFriend("New", "Friends", true));
}

TEST_F(FriendsIdentity, FullListCanStillMissAndReuseRemovedSlot)
{
	for(int Index = 0; Index < IFriends::MAX_FRIENDS; ++Index)
		m_pFriends->AddFriend(std::to_string(Index).c_str(), "Players");
	ASSERT_EQ(m_pFriends->NumFriends(), IFriends::MAX_FRIENDS);
	const auto Last = std::to_string(IFriends::MAX_FRIENDS - 1);
	EXPECT_EQ(m_pFriends->MatchIdentity(Last.c_str(), "Players", false).m_Index, IFriends::MAX_FRIENDS - 1);
	EXPECT_FALSE(m_pFriends->IsFriend("missing", "Players", false));
	m_pFriends->RemoveFriend(0);
	m_pFriends->AddFriend("", "Players");
	EXPECT_EQ(m_pFriends->MatchIdentity(Last.c_str(), "Players", false).m_Index, IFriends::MAX_FRIENDS - 2);
	EXPECT_EQ(m_pFriends->GetFriendState("0", "Players"), IFriends::FRIEND_CLAN);
}
