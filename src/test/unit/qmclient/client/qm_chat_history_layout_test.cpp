#include <game/client/components/qmclient/chat_history_layout.h>

#include <gtest/gtest.h>

TEST(QmChatHistoryIndex, OverwritingOldestSlotRetiresForcedVisibility)
{
	CQmChatHistoryIndex<3> History;
	History.Appended(1, true);
	History.Appended(2, false);
	History.Appended(0, false);
	EXPECT_TRUE(History.HasForcedLine());
	History.Appended(1, false);
	EXPECT_FALSE(History.HasForcedLine());
	EXPECT_EQ(History.Count(), 3);

	const auto Lines = History.Visible(1, {}, [](int) { return true; });
	ASSERT_EQ(Lines.size(), 3U);
	EXPECT_EQ(Lines[0], 1);
	EXPECT_EQ(Lines[1], 0);
	EXPECT_EQ(Lines[2], 2);
}

TEST(QmChatHistoryIndex, ReusesFilteredOrderUntilFocusOrHistoryChanges)
{
	CQmChatHistoryIndex<4> History;
	History.Appended(3, false);
	History.Appended(0, false);
	History.Appended(1, false);
	int Checks = 0;
	const auto HidePlayers = [&](int Index) {
		++Checks;
		return Index != 0;
	};
	const std::array<bool, 4> aFilter = {true, false, false, false};
	const auto Lines = History.Visible(1, aFilter, HidePlayers);
	ASSERT_EQ(Lines.size(), 2U);
	EXPECT_EQ(Lines[0], 1);
	EXPECT_EQ(Lines[1], 3);
	const int FirstChecks = Checks;
	EXPECT_EQ(History.Visible(1, aFilter, HidePlayers).size(), 2U);
	EXPECT_EQ(Checks, FirstChecks);

	History.Appended(2, false);
	const auto Next = History.Visible(2, aFilter, HidePlayers);
	ASSERT_EQ(Next.size(), 3U);
	EXPECT_EQ(Next.front(), 2);
	EXPECT_EQ(Next.back(), 3);
	const auto All = History.Visible(2, {}, [](int) { return true; });
	ASSERT_EQ(All.size(), 4U);
	EXPECT_EQ(All[2], 0);
}

TEST(QmChatHistoryIndex, ClearRemovesAllVisibleAndForcedSlotsBeforeReuse)
{
	CQmChatHistoryIndex<4> History;
	const auto ShowAll = [](int) { return true; };
	History.Appended(2, true);
	History.Appended(3, false);
	EXPECT_EQ(History.Visible(3, {}, ShowAll).size(), 2U);

	History.Clear();
	EXPECT_TRUE(History.Visible(3, {}, ShowAll).empty());
	EXPECT_FALSE(History.HasForcedLine());
	EXPECT_EQ(History.Count(), 0);
	History.Appended(0, false);
	const auto Reopened = History.Visible(0, {}, ShowAll);
	ASSERT_EQ(Reopened.size(), 1U);
	EXPECT_EQ(Reopened[0], 0);
}

TEST(QmChatHistoryLayout, AnimatedLineUsesFullTextHeightAndPartialStackSpace)
{
	CQmChatHistoryLayout<4> Layout(100.0f, 2.0f, 80.0f);
	ASSERT_TRUE(Layout.Place(2, 18.0f, 0.5f));
	ASSERT_TRUE(Layout.Place(1, 12.0f, 1.0f));
	EXPECT_FALSE(Layout.Place(0, 12.0f, 1.0f));
	const auto Rows = Layout.Rows();
	ASSERT_EQ(Rows.size(), 2U);
	EXPECT_EQ(Rows[0].m_LineIndex, 2);
	EXPECT_FLOAT_EQ(Rows[0].m_Height, 18.0f);
	EXPECT_FLOAT_EQ(Rows[0].m_TargetY, 80.0f);
	EXPECT_EQ(Rows[1].m_LineIndex, 1);
	EXPECT_FLOAT_EQ(Rows[1].m_TargetY, 76.0f);
}

TEST(QmChatHistoryLayout, UnmeasuredRowReservesSpaceWithoutBlockingOlderMessages)
{
	CQmChatHistoryLayout<3> Layout(50.0f, 1.0f, 10.0f);
	ASSERT_TRUE(Layout.Place(2, 9.0f, 1.0f));
	ASSERT_TRUE(Layout.Advance(7.0f, 1.0f));
	ASSERT_TRUE(Layout.Place(0, 11.0f, 1.0f));
	const auto Rows = Layout.Rows();
	ASSERT_EQ(Rows.size(), 2U);
	EXPECT_EQ(Rows[1].m_LineIndex, 0);
	EXPECT_FLOAT_EQ(Rows[1].m_TargetY, 20.0f);
}

TEST(QmChatHistoryLayout, FullyCollapsedOrExactlyClippedLinesHaveNoGeometry)
{
	CQmChatHistoryLayout<2> Collapsed(40.0f, 1.0f, 30.0f);
	EXPECT_FALSE(Collapsed.Place(1, 9.0f, 0.0f));
	EXPECT_TRUE(Collapsed.Rows().empty());

	CQmChatHistoryLayout<2> Clipped(40.0f, 1.0f, 30.0f);
	ASSERT_TRUE(Clipped.Place(1, 9.0f, 1.0f));
	EXPECT_FALSE(Clipped.Place(0, 9.0f, 1.0f));
	ASSERT_EQ(Clipped.Rows().size(), 1U);
	EXPECT_EQ(Clipped.Rows()[0].m_LineIndex, 1);
}
