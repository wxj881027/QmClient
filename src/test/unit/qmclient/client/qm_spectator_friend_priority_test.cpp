#include <game/client/components/qmclient/spectator_friend_priority.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <algorithm>
#include <vector>

TEST(QmSpectatorFriendPriority, KeepsRelativeOrderInsideEachGroup)
{
	// 好友在下标 1 与 3；分区后好友整体前置，但组内相对顺序不变。
	const bool aIsFriend[] = {false, true, false, true, false};
	std::vector<int> vOrder(5, -1);

	const int FriendCount = qm_spectator_friends::BuildFriendFirstOrder(aIsFriend, 5, vOrder.data());

	EXPECT_EQ(FriendCount, 2);
	const std::vector<int> vExpected = {1, 3, 0, 2, 4};
	EXPECT_EQ(vOrder, vExpected);
}

TEST(QmSpectatorFriendPriority, WithoutFriendsOrderIsUnchanged)
{
	const bool aIsFriend[] = {false, false, false};
	std::vector<int> vOrder(3, -1);

	const int FriendCount = qm_spectator_friends::BuildFriendFirstOrder(aIsFriend, 3, vOrder.data());

	EXPECT_EQ(FriendCount, 0);
	const std::vector<int> vExpected = {0, 1, 2};
	EXPECT_EQ(vOrder, vExpected);
}

TEST(QmSpectatorFriendPriority, ServerLabelsFollowIdsAndRefreshOnPrivacyAndFilterChanges)
{
	struct SGame
	{
		bool m_Hide = false;
		mutable int m_Names = 0;
		bool ShouldHideStreamerIdentity(int Id) const { return m_Hide && Id == 2; }
		void FormatStreamerName(int Id, char *pText, int Size) const
		{
			++m_Names;
			str_copy(pText, ShouldHideStreamerIdentity(Id) ? "2" : Id == 2 ? "two" : "one", Size);
		}
		void FormatStreamerClan(int Id, char *pText, int Size) const
		{
			str_copy(pText, ShouldHideStreamerIdentity(Id) ? "" : "clan", Size);
		}
	} Game;
	qm_spectator_friends::CSelectorLabels Labels;
	scoreboard_score::SLabelScope Scope{1, 1, true};
	EXPECT_STREQ(Labels.Player(Game, 2, Scope).m_Label.m_aName, "two");
	EXPECT_STREQ(Labels.Player(Game, 1, Scope).m_Label.m_aName, "one");
	EXPECT_STREQ(Labels.Player(Game, 2, Scope).m_Label.m_aClan, "clan");
	EXPECT_EQ(Game.m_Names, 2);
	Game.m_Hide = true;
	++Scope.m_VisibilityRevision;
	const auto &Hidden = Labels.Player(Game, 2, Scope).m_Label;
	EXPECT_TRUE(Hidden.m_Hidden);
	EXPECT_STREQ(Hidden.m_aName, "2");
	EXPECT_STREQ(Hidden.m_aClan, "");
	++Scope.m_FilterRevision;
	Labels.Player(Game, 2, Scope);
	EXPECT_EQ(Game.m_Names, 4);
}

TEST(QmSpectatorFriendPriority, TeamLanguageAndIdPaddingInvalidateIndependently)
{
	qm_spectator_friends::CSelectorLabels Labels;
	int Formatted = 0;
	const auto Label = [&](char (&aText)[32]) {
		++Formatted;
		str_copy(aText, "Team 7");
	};
	EXPECT_STREQ(Labels.Team(7, 1, Label), "Team 7");
	EXPECT_STREQ(Labels.Team(7, 1, Label), "Team 7");
	EXPECT_EQ(Formatted, 1);
	EXPECT_STREQ(Labels.Team(7, 2, [](char (&aText)[32]) { str_copy(aText, "队伍 7"); }), "队伍 7");
	qm_spectator_friends::CSelectorLabels::SPlayer Row;
	EXPECT_STREQ(Row.Id(8, [](char (&aText)[16]) { str_copy(aText, "2: "); }), "2: ");
	EXPECT_STREQ(Row.Id(10, [](char (&aText)[16]) { str_copy(aText, " 2: "); }), " 2: ");
}

TEST(QmSpectatorFriendPriority, AllFriendsFillsOrderWithIdentity)
{
	const bool aIsFriend[] = {true, true, true, true};
	std::vector<int> vOrder(4, -1);

	const int FriendCount = qm_spectator_friends::BuildFriendFirstOrder(aIsFriend, 4, vOrder.data());

	EXPECT_EQ(FriendCount, 4);
	const std::vector<int> vExpected = {0, 1, 2, 3};
	EXPECT_EQ(vOrder, vExpected);
}

TEST(QmSpectatorFriendPriority, EmptyInputWritesNothing)
{
	// Count <= 0 时不得读写 pOrder，返回值即好友分组长度 0。
	bool IsFriend = true;
	int Order = -1;

	EXPECT_EQ(qm_spectator_friends::BuildFriendFirstOrder(&IsFriend, 0, &Order), 0);
	EXPECT_EQ(Order, -1);
	EXPECT_EQ(qm_spectator_friends::BuildFriendFirstOrder(&IsFriend, -3, &Order), 0);
	EXPECT_EQ(Order, -1);
}

TEST(QmSpectatorFriendPriority, EveryInputIndexAppearsExactlyOnce)
{
	// 分区是重排而非筛选：输出必须是输入下标的一个排列。
	const bool aIsFriend[] = {true, false, true, false, true, false, false};
	std::vector<int> vOrder(7, -1);

	const int FriendCount = qm_spectator_friends::BuildFriendFirstOrder(aIsFriend, 7, vOrder.data());

	EXPECT_EQ(FriendCount, 3);
	std::vector<int> vSorted = vOrder;
	std::sort(vSorted.begin(), vSorted.end());
	const std::vector<int> vExpected = {0, 1, 2, 3, 4, 5, 6};
	EXPECT_EQ(vSorted, vExpected);
	// 前 FriendCount 项必须全为好友。
	for(int i = 0; i < FriendCount; ++i)
		EXPECT_TRUE(aIsFriend[vOrder[i]]);
}

TEST(QmSpectatorFriendPriority, DisablingPriorityRestoresOriginalOrderAndRemovesGroupHeader)
{
	const bool aIsFriend[] = {false, true, false, true};
	std::vector<int> vOrder(4, -1);
	EXPECT_EQ(qm_spectator_friends::BuildFriendFirstOrder(aIsFriend, 4, vOrder.data(), true), 2);
	EXPECT_EQ(vOrder, (std::vector<int>{1, 3, 0, 2}));

	EXPECT_EQ(qm_spectator_friends::BuildFriendFirstOrder(aIsFriend, 4, vOrder.data(), false), 0);
	EXPECT_EQ(vOrder, (std::vector<int>{0, 1, 2, 3}));

	EXPECT_EQ(qm_spectator_friends::BuildFriendFirstOrder(aIsFriend, 4, vOrder.data(), true), 2);
	EXPECT_EQ(vOrder, (std::vector<int>{1, 3, 0, 2}));
}

TEST(QmSpectatorFriendPriority, GhostRowsStayBehindEveryServerPlayer)
{
	// 前四项是服务器玩家，后两项是影子；好友优先只能重排服务器玩家，
	// 影子必须整体留在尾部，才能由旁观面板另起独立列。
	const bool aIsFriend[] = {true, false, true, false, false, false};
	std::vector<int> vOrder(6, -1);

	const int FriendCount = qm_spectator_friends::BuildFriendFirstOrder(aIsFriend, 6, vOrder.data());

	EXPECT_EQ(FriendCount, 2);
	EXPECT_EQ(vOrder, (std::vector<int>{0, 2, 1, 3, 4, 5}));
	const int GhostStartOrder = 6 - 2;
	EXPECT_EQ(GhostStartOrder, 4);
	EXPECT_EQ(vOrder[GhostStartOrder], 4);
	EXPECT_EQ(vOrder[GhostStartOrder + 1], 5);
}

TEST(QmSpectatorFriendPriority, FullColumnIncludesBothGroupTitles)
{
	EXPECT_FLOAT_EQ(qm_spectator_friends::MaxColumnHeight(8, 1, 8, 60.0f, 15.0f), 510.0f);
	EXPECT_FLOAT_EQ(qm_spectator_friends::MaxColumnHeight(8, 0, 8, 60.0f, 15.0f), 480.0f);
	EXPECT_FLOAT_EQ(qm_spectator_friends::MaxColumnHeight(8, 8, 8, 60.0f, 15.0f), 495.0f);
}

TEST(QmSpectatorFriendPriority, GroupAtColumnBoundaryOnlyAddsHeightToItsOwnColumn)
{
	EXPECT_FLOAT_EQ(qm_spectator_friends::MaxColumnHeight(16, 8, 8, 60.0f, 15.0f), 495.0f);
	EXPECT_FLOAT_EQ(qm_spectator_friends::MaxColumnHeight(16, 1, 8, 60.0f, 15.0f), 510.0f);
	EXPECT_FLOAT_EQ(qm_spectator_friends::MaxColumnHeight(17, 16, 8, 60.0f, 15.0f), 495.0f);
}

TEST(QmSpectatorFriendPriority, DenseColumnsIncludeGroupTitlesWithoutAccumulatingOtherColumns)
{
	EXPECT_FLOAT_EQ(qm_spectator_friends::MaxColumnHeight(64, 1, 16, 30.0f, 15.0f), 510.0f);
	EXPECT_FLOAT_EQ(qm_spectator_friends::MaxColumnHeight(96, 24, 24, 19.0f, 12.0f), 468.0f);
	EXPECT_FLOAT_EQ(qm_spectator_friends::MaxColumnHeight(128, 1, 32, 15.0f, 12.0f), 504.0f);
	EXPECT_FLOAT_EQ(qm_spectator_friends::MaxColumnHeight(0, 0, 8, 60.0f, 15.0f), 0.0f);
}
