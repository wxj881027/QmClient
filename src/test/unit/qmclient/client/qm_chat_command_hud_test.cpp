#include <game/client/components/qmclient/chat_command_hud.h>

#include <gtest/gtest.h>

namespace
{
	void AddServerCandidates(CQmChatCommandHud &Hud, const char *pInput, size_t Cursor)
	{
		Hud.BeginUpdate(pInput, Cursor, true, 1);
		Hud.AddServerCommand("rank", "?r[player]", "Show rank");
		Hud.AddServerCommand("race", "", "Show time");
		Hud.AddServerCommand("team", "?i[team]", "Join a team");
		Hud.EndUpdate();
		Hud.SetLayout(10.0f, 250.0f, 200.0f, 200.0f, 8.0f, 0.0f, 500.0f);
	}

	float SetSingleRowLayout(CQmChatCommandHud &Hud)
	{
		Hud.SetLayout(10.0f, 250.0f, 200.0f, 1000.0f, 8.0f, 0.0f, 500.0f);
		const float AvailableHeight = Hud.Layout().m_HeaderHeight + Hud.Layout().m_RowHeight + Hud.Layout().m_FooterHeight + 0.1f;
		Hud.SetLayout(10.0f, 100.0f, 200.0f, AvailableHeight, 8.0f, 0.0f, 500.0f);
		return AvailableHeight;
	}

	float RowCenterY(const CQmChatCommandHud &Hud, int Row)
	{
		const auto &Layout = Hud.Layout();
		return Layout.m_Y + Layout.m_HeaderHeight + (Row + 0.5f) * Layout.m_RowHeight;
	}
}

TEST(QmChatCommandHud, ServerPrefixMatchingIsCaseInsensitiveAndKeepsMetadata)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/RA", 3);
	ASSERT_EQ(Hud.Count(), 2);
	EXPECT_EQ(Hud.Candidate(0).m_Name, "/race");
	EXPECT_EQ(Hud.Candidate(1).m_Name, "/rank");
	EXPECT_EQ(Hud.Candidate(1).m_Params, "?r[player]");
	EXPECT_EQ(Hud.Candidate(1).m_Detail, "Show rank");
	EXPECT_EQ(Hud.Candidate(1).m_Label, "/rank ?r[player]");
	EXPECT_TRUE(Hud.Candidate(1).m_HasParams);
	EXPECT_EQ(Hud.Source(), CQmChatCommandHud::ESource::SERVER);
}

TEST(QmChatCommandHud, EmptyOrPlainInputDoesNotShowCandidates)
{
	CQmChatCommandHud Hud;
	for(const char *pInput : {"", "!w", "hello"})
	{
		SCOPED_TRACE(pInput);
		AddServerCandidates(Hud, "/ra", 3);
		AddServerCandidates(Hud, pInput, str_length(pInput));
		EXPECT_EQ(Hud.Source(), CQmChatCommandHud::ESource::NONE);
		EXPECT_EQ(Hud.Count(), 0);
		EXPECT_EQ(Hud.Layout().m_VisibleRows, 0);
	}
}

TEST(QmChatCommandHud, ReplacingCommandPreservesExistingArguments)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/ra \"Player name\"", 3);
	const float Y = RowCenterY(Hud, 1);
	std::string Completion;
	size_t Cursor = 0;
	ASSERT_TRUE(Hud.Press(20.0f, Y, "/ra \"Player name\"", 3));
	ASSERT_TRUE(Hud.Release(20.0f, Y, "/ra \"Player name\"", 3, Completion, Cursor));
	EXPECT_EQ(Completion, "/rank \"Player name\"");
	EXPECT_EQ(Cursor, 5U);
}

TEST(QmChatCommandHud, ArgumentCursorLeavesPlayerAndEmojiCompletionAlone)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/rank Player", 12);
	EXPECT_EQ(Hud.Source(), CQmChatCommandHud::ESource::NONE);
	EXPECT_EQ(Hud.Count(), 0);
	EXPECT_EQ(Hud.Layout().m_VisibleRows, 0);
}

TEST(QmChatCommandHud, ReleaseRequiresPressOnSameCandidate)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/ra", 3);
	const float FirstY = RowCenterY(Hud, 0);
	const float SecondY = RowCenterY(Hud, 1);
	std::string Completion;
	size_t Cursor = 0;
	EXPECT_FALSE(Hud.Press(0.0f, FirstY, "/ra", 3));
	EXPECT_FALSE(Hud.Release(20.0f, FirstY, "/ra", 3, Completion, Cursor));
	ASSERT_TRUE(Hud.Press(20.0f, FirstY, "/ra", 3));
	EXPECT_FALSE(Hud.Release(20.0f, SecondY, "/ra", 3, Completion, Cursor));
	EXPECT_TRUE(Completion.empty());
}

TEST(QmChatCommandHud, EditingOrHidingBetweenPressAndReleaseCancelsSelection)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/ra", 3);
	const float Y = RowCenterY(Hud, 0);
	std::string Completion;
	size_t Cursor = 0;
	ASSERT_TRUE(Hud.Press(20.0f, Y, "/ra", 3));
	EXPECT_FALSE(Hud.Release(20.0f, Y, "/rac", 4, Completion, Cursor));
	ASSERT_TRUE(Hud.Press(20.0f, Y, "/ra", 3));
	Hud.Hide();
	EXPECT_FALSE(Hud.Release(20.0f, Y, "/ra", 3, Completion, Cursor));
}

TEST(QmChatCommandHud, LayoutRespectsAvailableHeightAndScaledMouseCoordinates)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/ra", 3);
	const float AvailableHeight = SetSingleRowLayout(Hud);
	ASSERT_EQ(Hud.Layout().m_VisibleRows, 1);
	EXPECT_FLOAT_EQ(Hud.Layout().m_W, 120.0f);
	EXPECT_GE(Hud.Layout().m_Y, 100.0f - AvailableHeight);
	Hud.SetInputTransform(30.0f, -10.0f, 2.0f);
	EXPECT_EQ(Hud.HoveredRow(70.0f, RowCenterY(Hud, 0) * 2.0f - 10.0f), 0);
	EXPECT_FALSE(Hud.Contains(291.0f, RowCenterY(Hud, 0) * 2.0f - 10.0f));
	EXPECT_FALSE(Hud.Contains(20.0f, RowCenterY(Hud, 0)));
	Hud.SetLayout(10.0f, 100.0f, 200.0f, AvailableHeight - 0.2f, 8.0f, 0.0f, 500.0f);
	EXPECT_EQ(Hud.Layout().m_VisibleRows, 0);
}

TEST(QmChatCommandHud, ScrollingKeepsAllCandidatesReachableAndCancelsPressedRow)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/", 1);
	SetSingleRowLayout(Hud);
	const float Y = RowCenterY(Hud, 0);
	ASSERT_TRUE(Hud.Press(20.0f, Y, "/", 1));
	ASSERT_TRUE(Hud.Scroll(20.0f, Y, 20, "/", 1));
	EXPECT_EQ(Hud.Offset(), 2);
	EXPECT_FALSE(Hud.IsPressed());
	std::string Completion;
	size_t Cursor = 0;
	ASSERT_TRUE(Hud.Press(20.0f, Y, "/", 1));
	ASSERT_TRUE(Hud.Release(20.0f, Y, "/", 1, Completion, Cursor));
	EXPECT_EQ(Completion, "/team ");
	EXPECT_FALSE(Hud.Scroll(0.0f, Y, -1, "/", 1));
}

TEST(QmChatCommandHud, SourceRevisionAndSettingsInvalidateCachedCandidates)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/ra", 3);
	EXPECT_FALSE(Hud.BeginUpdate("/ra", 3, true, 1));
	EXPECT_FALSE(Hud.MatchesSource(2));
	EXPECT_TRUE(Hud.BeginUpdate("/ra", 3, true, 2));
	EXPECT_EQ(Hud.Count(), 0);
	EXPECT_TRUE(Hud.BeginUpdate("/ra", 3, false, 2));
	Hud.AddServerCommand("rank", "", "Show rank");
	EXPECT_EQ(Hud.Count(), 0);
	EXPECT_EQ(Hud.Source(), CQmChatCommandHud::ESource::NONE);
}

TEST(QmChatCommandHud, MovingCaretMovesPanelAndItsClickTarget)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/ra", 3);
	Hud.SetLayout(160.0f, 210.0f, 200.0f, 200.0f, 8.0f, 4.0f, 496.0f);
	EXPECT_FLOAT_EQ(Hud.Layout().m_X, 160.0f);
	EXPECT_FLOAT_EQ(Hud.Layout().m_Y + Hud.Layout().m_H, 210.0f);
	const float Y = RowCenterY(Hud, 1);
	EXPECT_FALSE(Hud.Contains(20.0f, Y));
	ASSERT_TRUE(Hud.Press(170.0f, Y, "/ra", 3));
	std::string Completion;
	size_t Cursor = 0;
	ASSERT_TRUE(Hud.Release(170.0f, Y, "/ra", 3, Completion, Cursor));
	EXPECT_EQ(Completion, "/rank ");
}

TEST(QmChatCommandHud, ScreenEdgesConstrainPanelWithoutChangingCandidateSelection)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/ra", 3);
	Hud.SetLayout(490.0f, 210.0f, 200.0f, 200.0f, 8.0f, 4.0f, 496.0f);
	EXPECT_FLOAT_EQ(Hud.Layout().m_X + Hud.Layout().m_W, 496.0f);
	EXPECT_EQ(Hud.HoveredRow(Hud.Layout().m_X + 5.0f, RowCenterY(Hud, 1)), 1);

	Hud.SetLayout(-20.0f, 210.0f, 200.0f, 200.0f, 8.0f, 4.0f, 84.0f);
	EXPECT_FLOAT_EQ(Hud.Layout().m_X, 4.0f);
	EXPECT_FLOAT_EQ(Hud.Layout().m_W, 80.0f);
	EXPECT_EQ(Hud.HoveredRow(20.0f, RowCenterY(Hud, 0)), 0);
}

TEST(QmChatCommandHud, FullWidthPanelStaysInsideFractionalBounds)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/ra", 3);
	constexpr float ScreenLeft = 10.2f;
	constexpr float ScreenWidth = 200.0f;
	constexpr float ScreenRight = ScreenLeft + ScreenWidth;
	Hud.SetLayout(ScreenLeft, 210.0f, ScreenWidth / CQmChatCommandHud::UI_SCALE, 200.0f, 8.0f, ScreenLeft, ScreenRight);
	const auto &Layout = Hud.Layout();
	ASSERT_GT(Layout.m_VisibleRows, 0);
	EXPECT_EQ(Layout.m_X, ScreenLeft);
	EXPECT_EQ(Layout.m_X + Layout.m_W, ScreenRight);
}

TEST(QmChatCommandHud, FirstDownSelectsFirstCandidateAndFirstUpSelectsLast)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/", 1);
	EXPECT_EQ(Hud.Selected(), -1);
	ASSERT_TRUE(Hud.MoveSelection(1, "/", 1));
	EXPECT_EQ(Hud.Selected(), 0);
	Hud.Hide();
	AddServerCandidates(Hud, "/", 1);
	ASSERT_TRUE(Hud.MoveSelection(-1, "/", 1));
	EXPECT_EQ(Hud.Selected(), Hud.Count() - 1);
}

TEST(QmChatCommandHud, RecalledCommandLeavesBothDirectionsToHistory)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/r", 2);
	ASSERT_EQ(Hud.Count(), 2);

	EXPECT_FALSE(Hud.MoveSelection(-1, "/r", 2, true));
	EXPECT_FALSE(Hud.MoveSelection(-1, "/r", 2, true));
	EXPECT_FALSE(Hud.MoveSelection(1, "/r", 2, true));
	EXPECT_EQ(Hud.Selected(), -1);
	std::string Completion;
	size_t Cursor = 0;
	EXPECT_FALSE(Hud.CompleteSelected("/r", 2, Completion, Cursor));
}

TEST(QmChatCommandHud, LeavingHistoryRestoresCandidateNavigationForSameText)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/r", 2);
	EXPECT_FALSE(Hud.MoveSelection(-1, "/r", 2, true));

	// 草稿可以与最后一条历史相同，退出历史后无需改变文本即可恢复候选导航。
	ASSERT_TRUE(Hud.MoveSelection(1, "/r", 2, false));
	EXPECT_EQ(Hud.Selected(), 0);
	std::string Completion;
	size_t Cursor = 0;
	ASSERT_TRUE(Hud.CompleteSelected("/r", 2, Completion, Cursor));
	EXPECT_EQ(Completion, "/race");
}

TEST(QmChatCommandHud, RecalledCommandStillAllowsExplicitMouseCompletion)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/r", 2);
	EXPECT_FALSE(Hud.MoveSelection(-1, "/r", 2, true));

	const float Y = RowCenterY(Hud, 0);
	ASSERT_TRUE(Hud.Press(20.0f, Y, "/r", 2));
	std::string Completion;
	size_t Cursor = 0;
	ASSERT_TRUE(Hud.Release(20.0f, Y, "/r", 2, Completion, Cursor));
	EXPECT_EQ(Completion, "/race");
}

TEST(QmChatCommandHud, DirectionSelectionWrapsAtBothEnds)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/", 1);
	ASSERT_TRUE(Hud.MoveSelection(1, "/", 1));
	ASSERT_TRUE(Hud.MoveSelection(-1, "/", 1));
	EXPECT_EQ(Hud.Selected(), 2);
	ASSERT_TRUE(Hud.MoveSelection(1, "/", 1));
	EXPECT_EQ(Hud.Selected(), 0);
}

TEST(QmChatCommandHud, SelectionBeforeFirstLayoutBecomesVisibleWhenLayoutIsAvailable)
{
	CQmChatCommandHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate("/", 1, true, 1));
	Hud.AddServerCommand("rank", "?r[player]", "Show rank");
	Hud.AddServerCommand("race", "", "Show time");
	Hud.AddServerCommand("team", "?i[team]", "Join a team");
	Hud.EndUpdate();
	EXPECT_EQ(Hud.Layout().m_VisibleRows, 0);
	ASSERT_TRUE(Hud.MoveSelection(-1, "/", 1));
	EXPECT_EQ(Hud.Selected(), 2);
	SetSingleRowLayout(Hud);
	ASSERT_EQ(Hud.Layout().m_VisibleRows, 1);
	EXPECT_EQ(Hud.Offset(), 2);
	EXPECT_EQ(Hud.HoveredRow(20.0f, RowCenterY(Hud, 0)), Hud.Selected());
}

TEST(QmChatCommandHud, FooterDoesNotSelectOrCompleteACandidate)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/ra", 3);
	SetSingleRowLayout(Hud);
	ASSERT_EQ(Hud.Layout().m_VisibleRows, 1);
	const auto &Layout = Hud.Layout();
	const float FooterY = Layout.m_Y + Layout.m_H - Layout.m_FooterHeight * 0.5f;
	EXPECT_EQ(Hud.HoveredRow(20.0f, FooterY), -1);
	EXPECT_TRUE(Hud.Press(20.0f, FooterY, "/ra", 3));
	std::string Completion;
	size_t Cursor = 0;
	EXPECT_FALSE(Hud.Release(20.0f, FooterY, "/ra", 3, Completion, Cursor));
	EXPECT_TRUE(Completion.empty());
}

TEST(QmChatCommandHud, ClickingOutsidePanelCancelsKeyboardSelection)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/ra", 3);
	ASSERT_TRUE(Hud.MoveSelection(1, "/ra", 3));
	EXPECT_FALSE(Hud.Press(-10.0f, RowCenterY(Hud, 0), "/ra", 3));
	EXPECT_EQ(Hud.Selected(), -1);
	std::string Completion;
	size_t Cursor = 0;
	EXPECT_FALSE(Hud.CompleteSelected("/ra", 3, Completion, Cursor));
}

TEST(QmChatCommandHud, KeyboardSelectionScrollsIntoViewAndCancelsPressedRow)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/", 1);
	SetSingleRowLayout(Hud);
	ASSERT_TRUE(Hud.Press(20.0f, RowCenterY(Hud, 0), "/", 1));
	ASSERT_TRUE(Hud.MoveSelection(-1, "/", 1));
	EXPECT_EQ(Hud.Selected(), 2);
	EXPECT_EQ(Hud.Offset(), 2);
	EXPECT_FALSE(Hud.IsPressed());
	ASSERT_TRUE(Hud.MoveSelection(1, "/", 1));
	EXPECT_EQ(Hud.Selected(), 0);
	EXPECT_EQ(Hud.Offset(), 0);
}

TEST(QmChatCommandHud, CompletionRequiresExplicitKeyboardSelection)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/ra", 3);
	std::string Completion;
	size_t Cursor = 0;
	EXPECT_FALSE(Hud.CompleteSelected("/ra", 3, Completion, Cursor));
	ASSERT_TRUE(Hud.MoveSelection(-1, "/ra", 3));
	ASSERT_TRUE(Hud.CompleteSelected("/ra", 3, Completion, Cursor));
	EXPECT_EQ(Completion, "/rank ");
	EXPECT_EQ(Cursor, Completion.size());
	EXPECT_EQ(Hud.Selected(), -1);
	EXPECT_FALSE(Hud.CompleteSelected("/ra", 3, Completion, Cursor));
}

TEST(QmChatCommandHud, KeyboardCompletionPreservesExistingArguments)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/ra \"Player name\"", 3);
	ASSERT_TRUE(Hud.MoveSelection(-1, "/ra \"Player name\"", 3));
	std::string Completion;
	size_t Cursor = 0;
	ASSERT_TRUE(Hud.CompleteSelected("/ra \"Player name\"", 3, Completion, Cursor));
	EXPECT_EQ(Completion, "/rank \"Player name\"");
	EXPECT_EQ(Cursor, 5U);
}

TEST(QmChatCommandHud, CompletingNoParameterCommandLeavesNoSpaceAndAllowsNextConfirmationToSend)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/ra", 3);
	ASSERT_TRUE(Hud.MoveSelection(1, "/ra", 3));
	std::string Completion;
	size_t Cursor = 0;
	ASSERT_TRUE(Hud.CompleteSelected("/ra", 3, Completion, Cursor));
	EXPECT_EQ(Completion, "/race");
	EXPECT_EQ(Cursor, 5U);
	AddServerCandidates(Hud, "/race", 5);
	EXPECT_EQ(Hud.Selected(), -1);
	EXPECT_FALSE(Hud.CompleteSelected("/race", 5, Completion, Cursor));
}

TEST(QmChatCommandHud, EditingInputOrMovingCursorRejectsStaleKeyboardSelection)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/ra", 3);
	ASSERT_TRUE(Hud.MoveSelection(1, "/ra", 3));
	std::string Completion;
	size_t Cursor = 0;
	EXPECT_FALSE(Hud.CompleteSelected("/rac", 4, Completion, Cursor));
	EXPECT_FALSE(Hud.CompleteSelected("/ra", 2, Completion, Cursor));
	EXPECT_FALSE(Hud.MoveSelection(1, "/rac", 4));
	EXPECT_FALSE(Hud.MoveSelection(1, "/ra", 2));
}

TEST(QmChatCommandHud, UpdatingInputClearsSelectionBeforeRebuildingCandidates)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/ra", 3);
	ASSERT_TRUE(Hud.MoveSelection(-1, "/ra", 3));
	AddServerCandidates(Hud, "/rac", 4);
	EXPECT_EQ(Hud.Selected(), -1);
	ASSERT_EQ(Hud.Count(), 1);
	std::string Completion;
	size_t Cursor = 0;
	EXPECT_FALSE(Hud.CompleteSelected("/rac", 4, Completion, Cursor));
}

TEST(QmChatCommandHud, HidingCancelsKeyboardSelectionAndRejectsFurtherNavigation)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/ra", 3);
	ASSERT_TRUE(Hud.MoveSelection(1, "/ra", 3));
	Hud.Hide();
	EXPECT_EQ(Hud.Selected(), -1);
	EXPECT_FALSE(Hud.MoveSelection(1, "/ra", 3));
	std::string Completion;
	size_t Cursor = 0;
	EXPECT_FALSE(Hud.CompleteSelected("/ra", 3, Completion, Cursor));
}

TEST(QmChatCommandHud, SourceRevisionChangeClearsKeyboardSelection)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/ra", 3);
	ASSERT_TRUE(Hud.MoveSelection(1, "/ra", 3));
	ASSERT_TRUE(Hud.BeginUpdate("/ra", 3, true, 2));
	Hud.AddServerCommand("rank", "?r[player]", "Show rank");
	Hud.EndUpdate();
	Hud.SetLayout(10.0f, 250.0f, 200.0f, 200.0f, 8.0f, 0.0f, 500.0f);
	EXPECT_EQ(Hud.Selected(), -1);
	std::string Completion;
	size_t Cursor = 0;
	EXPECT_FALSE(Hud.CompleteSelected("/ra", 3, Completion, Cursor));
}

TEST(QmChatCommandHud, UnchangedInputKeepsKeyboardSelectionAcrossRefresh)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/ra", 3);
	ASSERT_TRUE(Hud.MoveSelection(-1, "/ra", 3));
	EXPECT_FALSE(Hud.BeginUpdate("/ra", 3, true, 1));
	EXPECT_EQ(Hud.Selected(), 1);
}

TEST(QmChatCommandHud, DisablingCommandsClearsSelectionAndLeavesNavigationAlone)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/ra", 3);
	ASSERT_TRUE(Hud.MoveSelection(1, "/ra", 3));
	ASSERT_TRUE(Hud.BeginUpdate("/ra", 3, false, 1));
	Hud.AddServerCommand("rank", "", "Show rank");
	Hud.EndUpdate();
	EXPECT_EQ(Hud.Selected(), -1);
	EXPECT_FALSE(Hud.MoveSelection(1, "/ra", 3));
}

TEST(QmChatCommandHud, NoMatchingCommandLeavesNavigationAlone)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, "/missing", 8);
	EXPECT_EQ(Hud.Count(), 0);
	EXPECT_FALSE(Hud.MoveSelection(-1, "/missing", 8));
}

TEST(QmChatCommandHud, EmojiTokenAndCommandArgumentEmojiDoNotActivateCommandHud)
{
	CQmChatCommandHud Hud;
	AddServerCandidates(Hud, ":", 1);
	EXPECT_EQ(Hud.Source(), CQmChatCommandHud::ESource::NONE);
	EXPECT_EQ(Hud.Count(), 0);

	AddServerCandidates(Hud, "/w player :a", 12);
	EXPECT_EQ(Hud.Source(), CQmChatCommandHud::ESource::NONE);
	EXPECT_EQ(Hud.Count(), 0);
	EXPECT_FALSE(Hud.MoveSelection(1, "/w player :a", 12));
}

TEST(QmChatCommandContext, InteractionTrackerTracksPendingWhisperClearsOnReplyAndPrunesDisconnect)
{
	QmChatCommandContext::CInteractionTracker Tracker;
	bool aActive[MAX_CLIENTS]{};
	std::string aNames[MAX_CLIENTS];
	aActive[3] = true;
	aNames[3] = "Alice";
	aActive[7] = true;
	aNames[7] = "Bob";

	const auto GetLiveName = [&](int ClientId) -> const char * {
		return (ClientId >= 0 && ClientId < MAX_CLIENTS && aActive[ClientId]) ? aNames[ClientId].c_str() : nullptr;
	};

	const int64_t Freq = 1000;
	Tracker.RecordWhisperReceived(3, "Alice", 10 * Freq);
	EXPECT_EQ(Tracker.PendingWhisperClientId(20 * Freq, Freq, GetLiveName), 3);
	bool ReceivedLast = false;
	EXPECT_EQ(Tracker.MostRecentWhisperPeer(GetLiveName, &ReceivedLast), 3);
	EXPECT_TRUE(ReceivedLast);

	// 超时后仅失效待回复空框提示，历史私信对象仍保留在最近私信排序中。
	EXPECT_EQ(Tracker.PendingWhisperClientId(200 * Freq, Freq, GetLiveName), -1);
	EXPECT_EQ(Tracker.MostRecentWhisperPeer(GetLiveName, &ReceivedLast), 3);

	// 收到新私信切换待回复对象，回复后清除待回复但仍维持最近私信置顶。
	Tracker.RecordWhisperReceived(7, "Bob", 210 * Freq);
	EXPECT_EQ(Tracker.PendingWhisperClientId(215 * Freq, Freq, GetLiveName), 7);
	Tracker.RecordWhisperSent(7, "Bob");
	EXPECT_EQ(Tracker.PendingWhisperClientId(216 * Freq, Freq, GetLiveName), -1);
	EXPECT_EQ(Tracker.MostRecentWhisperPeer(GetLiveName, &ReceivedLast), 7);
	EXPECT_FALSE(ReceivedLast);

	// 玩家离开并被快照清理后，即使有新玩家复用同一槽位也不会继承旧私信上下文。
	aActive[7] = false;
	const uint64_t RevBeforePrune = Tracker.Revision();
	Tracker.PruneInactive([&](int ClientId) { return aActive[ClientId]; });
	EXPECT_GT(Tracker.Revision(), RevBeforePrune);
	aActive[7] = true;
	aNames[7] = "Newcomer";
	EXPECT_EQ(Tracker.MostRecentWhisperPeer(GetLiveName, &ReceivedLast), 3);
	EXPECT_EQ(Tracker.Entry(7).m_WhisperSendSeq, 0U);
}

TEST(QmChatCommandContext, PendingWhisperConsumesAfterFirstChatSessionAndPreservesUnseenNewerWhisper)
{
	QmChatCommandContext::CInteractionTracker Tracker;
	bool aActive[MAX_CLIENTS]{};
	std::string aNames[MAX_CLIENTS];
	aActive[3] = true;
	aNames[3] = "Alice";
	aActive[7] = true;
	aNames[7] = "Bob";

	const auto GetLiveName = [&](int ClientId) -> const char * {
		return (ClientId >= 0 && ClientId < MAX_CLIENTS && aActive[ClientId]) ? aNames[ClientId].c_str() : nullptr;
	};

	const int64_t Freq = 1000;
	Tracker.RecordWhisperReceived(3, "Alice", 10 * Freq);
	const uint64_t FirstSeq = Tracker.PendingWhisperSeq();
	ASSERT_NE(FirstSeq, 0U);
	EXPECT_EQ(Tracker.PendingWhisperClientId(15 * Freq, Freq, GetLiveName), 3);

	// 首次聊天框关闭后消费该条待回复私信，第二次呼出不再出现；但历史私信对象仍供 /w 玩家排序使用。
	Tracker.ConsumePendingWhisper(FirstSeq);
	EXPECT_EQ(Tracker.PendingWhisperClientId(16 * Freq, Freq, GetLiveName), -1);
	EXPECT_EQ(Tracker.PendingWhisperSeq(), 0U);
	EXPECT_EQ(Tracker.MostRecentWhisperPeer(GetLiveName), 3);

	// 再次收到私信后重新激活；若该次会话结束前又收到更新的未展示私信，旧序号消费不会误清掉新私信。
	Tracker.RecordWhisperReceived(3, "Alice", 20 * Freq);
	const uint64_t SecondSeq = Tracker.PendingWhisperSeq();
	Tracker.RecordWhisperReceived(7, "Bob", 25 * Freq);
	const uint64_t ThirdSeq = Tracker.PendingWhisperSeq();
	ASSERT_NE(ThirdSeq, SecondSeq);

	Tracker.ConsumePendingWhisper(SecondSeq);
	EXPECT_EQ(Tracker.PendingWhisperClientId(26 * Freq, Freq, GetLiveName), 7);

	Tracker.ConsumePendingWhisper(ThirdSeq);
	EXPECT_EQ(Tracker.PendingWhisperClientId(27 * Freq, Freq, GetLiveName), -1);
}

TEST(QmChatCommandContext, ParsesDdnetParameterSpecsAndEnumValues)
{
	const auto vWhisperSpecs = QmChatCommandContext::ParseParamSpecs("w", "s[player name] r[message]");
	ASSERT_EQ(vWhisperSpecs.size(), 2U);
	EXPECT_EQ(vWhisperSpecs[0].m_Kind, QmChatCommandContext::EArgKind::PLAYER);
	EXPECT_FALSE(vWhisperSpecs[0].m_IsRest);
	EXPECT_EQ(vWhisperSpecs[1].m_Kind, QmChatCommandContext::EArgKind::NONE);
	EXPECT_TRUE(vWhisperSpecs[1].m_IsRest);
	EXPECT_TRUE(QmChatCommandContext::HasRequiredNextArg(vWhisperSpecs, 0));

	const auto vShowOthersSpecs = QmChatCommandContext::ParseParamSpecs("showothers", "?i['0'|'1'|'2']");
	ASSERT_EQ(vShowOthersSpecs.size(), 1U);
	EXPECT_EQ(vShowOthersSpecs[0].m_Kind, QmChatCommandContext::EArgKind::ENUM);
	EXPECT_EQ(vShowOthersSpecs[0].m_vEnumValues, (std::vector<std::string>{"0", "1", "2"}));
	EXPECT_FALSE(QmChatCommandContext::HasRequiredNextArg(vShowOthersSpecs, 0));

	const auto vSwitchSpecs = QmChatCommandContext::ParseParamSpecs("setswitch", "i[switch] ?i['0'|'1'] ?i[seconds]");
	ASSERT_EQ(vSwitchSpecs.size(), 3U);
	EXPECT_EQ(vSwitchSpecs[0].m_Kind, QmChatCommandContext::EArgKind::NONE);
	EXPECT_EQ(vSwitchSpecs[1].m_Kind, QmChatCommandContext::EArgKind::ENUM);
	EXPECT_EQ(vSwitchSpecs[1].m_vEnumValues, (std::vector<std::string>{"0", "1"}));

	// 简略服务端格式（缺少方括号描述）应自动回退补齐玩家参数语义。
	const auto vMinimalWhisper = QmChatCommandContext::ParseParamSpecs("w", "s r");
	ASSERT_EQ(vMinimalWhisper.size(), 2U);
	EXPECT_EQ(vMinimalWhisper[0].m_Kind, QmChatCommandContext::EArgKind::PLAYER);
}

TEST(QmChatCommandContext, TokenizesQuotedEscapedAndRestArgumentsAtCursor)
{
	const auto vWhisperSpecs = QmChatCommandContext::ParseParamSpecs("w", "s[player name] r[message]");
	const std::string QuotedInput = "/w \"A \\\"B";
	const auto Quoted = QmChatCommandContext::ParseArgumentAtCursor(QuotedInput, QuotedInput.size(), vWhisperSpecs);
	ASSERT_TRUE(Quoted.m_Valid);
	EXPECT_EQ(Quoted.m_ArgIndex, 0U);
	EXPECT_EQ(Quoted.m_ReplaceStart, 3U);
	EXPECT_EQ(Quoted.m_ReplaceEnd, QuotedInput.size());
	EXPECT_TRUE(Quoted.m_Quoted);
	EXPECT_EQ(Quoted.m_Prefix, "A \"B");

	const auto MessageArg = QmChatCommandContext::ParseArgumentAtCursor("/w \"Player A\" hello", 19, vWhisperSpecs);
	ASSERT_TRUE(MessageArg.m_Valid);
	EXPECT_EQ(MessageArg.m_ArgIndex, 1U);

	const auto vRankSpecs = QmChatCommandContext::ParseParamSpecs("rank", "?r[player name]");
	const auto RestArg = QmChatCommandContext::ParseArgumentAtCursor("/rank Nameless T", 16, vRankSpecs);
	ASSERT_TRUE(RestArg.m_Valid);
	EXPECT_EQ(RestArg.m_ArgIndex, 0U);
	EXPECT_EQ(RestArg.m_ReplaceStart, 6U);
	EXPECT_EQ(RestArg.m_ReplaceEnd, 16U);
	EXPECT_TRUE(RestArg.m_IsRest);
	EXPECT_EQ(RestArg.m_Prefix, "Nameless T");
}

TEST(QmChatCommandContext, FormatsWhisperCommandWithEscapingOnlyWhenNeeded)
{
	EXPECT_EQ(QmChatCommandContext::FormatWhisperCommand("w", "Alice", true), "/w Alice ");
	EXPECT_EQ(QmChatCommandContext::FormatWhisperCommand("w", "Player A", true), "/w \"Player A\" ");
	EXPECT_EQ(QmChatCommandContext::FormatWhisperCommand("w", "A\"\\B", false), "/w \"A\\\"\\\\B\"");
}

TEST(QmChatCommandHud, EmptyInputPendingWhisperGhostAcceptsViaTabAndRightArrowWithoutOpeningPopup)
{
	CQmChatCommandHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate("", 0, true, 1));
	ASSERT_TRUE(Hud.NeedsEmptyInputGhost());
	Hud.SetEmptyInputGhost("/w Alice ");
	Hud.EndUpdate();

	EXPECT_EQ(Hud.Source(), CQmChatCommandHud::ESource::NONE);
	EXPECT_EQ(Hud.Count(), 0);
	EXPECT_EQ(Hud.Layout().m_VisibleRows, 0);
	EXPECT_EQ(Hud.GhostText("", 0), "/w Alice ");
	EXPECT_EQ(Hud.GhostText("", 0, true), "");
	EXPECT_FALSE(Hud.MoveSelection(1, "", 0));

	std::string Completion;
	size_t Cursor = 0;
	ASSERT_TRUE(Hud.AcceptGhost("", 0, Completion, Cursor));
	EXPECT_EQ(Completion, "/w Alice ");
	EXPECT_EQ(Cursor, 9U);

	ASSERT_TRUE(Hud.BeginUpdate("", 0, true, 2));
	Hud.SetEmptyInputGhost("/w \"Player A\" ");
	Hud.EndUpdate();
	ASSERT_TRUE(Hud.AcceptCompletion("", 0, Completion, Cursor));
	EXPECT_EQ(Completion, "/w \"Player A\" ");
	EXPECT_EQ(Cursor, 14U);
}

TEST(QmChatCommandHud, ContextualWhisperShortcutRanksFirstAndDrivesInlineGhost)
{
	CQmChatCommandHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate("/", 1, true, 1));
	Hud.AddQuickCommand("w", "/w Alice", "Reply to whisper", true);
	Hud.AddServerCommand("addweapon", "i[weapon-id]", "Give weapon");
	Hud.AddServerCommand("w", "s[player name] r[message]", "Whisper");
	Hud.AddServerCommand("whisper", "s[player name] r[message]", "Whisper");
	Hud.EndUpdate();

	ASSERT_EQ(Hud.Count(), 4);
	EXPECT_EQ(Hud.Candidate(0).m_Name, "/w Alice");
	EXPECT_EQ(Hud.Candidate(0).m_Detail, "Reply to whisper");
	EXPECT_EQ(Hud.GhostText("/", 1), "w Alice ");

	// 切换到普通命令候选时，行内灰字实时同步到当前选中项。
	ASSERT_TRUE(Hud.MoveSelection(1, "/", 1));
	EXPECT_EQ(Hud.GhostText("/", 1), "w Alice ");
	ASSERT_TRUE(Hud.MoveSelection(1, "/", 1));
	EXPECT_EQ(Hud.Candidate(Hud.Selected()).m_Name, "/addweapon");
	EXPECT_EQ(Hud.GhostText("/", 1), "addweapon ");

	// 输入 /w 时仍优先推荐回复私信，其次精确匹配 /w，再其次前缀匹配 /whisper。
	ASSERT_TRUE(Hud.BeginUpdate("/w", 2, true, 1));
	Hud.AddQuickCommand("w", "/w Alice", "Reply to whisper", true);
	Hud.AddServerCommand("whisper", "s[player name] r[message]", "Whisper");
	Hud.AddServerCommand("w", "s[player name] r[message]", "Whisper");
	Hud.EndUpdate();
	ASSERT_EQ(Hud.Count(), 3);
	EXPECT_EQ(Hud.Candidate(0).m_Name, "/w Alice");
	EXPECT_EQ(Hud.Candidate(1).m_Name, "/w");
	EXPECT_EQ(Hud.Candidate(2).m_Name, "/whisper");
	EXPECT_EQ(Hud.GhostText("/w", 2), " Alice ");

	std::string Completion;
	size_t Cursor = 0;
	ASSERT_TRUE(Hud.AcceptCompletion("/w", 2, Completion, Cursor));
	EXPECT_EQ(Completion, "/w Alice ");
	EXPECT_EQ(Cursor, 9U);
}

TEST(QmChatCommandHud, CommandMatchingSupportsExactPrefixAndSubstringRanking)
{
	CQmChatCommandHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate("/tp", 3, true, 1));
	Hud.AddServerCommand("lasttp", "", "Last teleport");
	Hud.AddServerCommand("tpxy", "s[x] s[y]", "Teleport XY");
	Hud.AddServerCommand("tp", "?r[player name]", "Teleport");
	Hud.EndUpdate();

	ASSERT_EQ(Hud.Count(), 3);
	EXPECT_EQ(Hud.Candidate(0).m_Name, "/tp");
	EXPECT_EQ(Hud.Candidate(1).m_Name, "/tpxy");
	EXPECT_EQ(Hud.Candidate(2).m_Name, "/lasttp");
	EXPECT_EQ(Hud.GhostText("/tp", 3), " ");

	// 选中子串匹配项时不输出错误后缀灰字，但 Tab 仍可正常补全。
	ASSERT_TRUE(Hud.MoveSelection(-1, "/tp", 3));
	EXPECT_EQ(Hud.GhostText("/tp", 3), "");
	std::string Completion;
	size_t Cursor = 0;
	EXPECT_FALSE(Hud.AcceptGhost("/tp", 3, Completion, Cursor));
	ASSERT_TRUE(Hud.AcceptCompletion("/tp", 3, Completion, Cursor));
	EXPECT_EQ(Completion, "/lasttp");
	EXPECT_EQ(Cursor, 7U);
}

TEST(QmChatCommandHud, PlayerArgumentCompletionRanksByContextAndAutoQuotesSpaces)
{
	CQmChatCommandHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate("/w ", 3, true, 1));
	ASSERT_EQ(Hud.Source(), CQmChatCommandHud::ESource::ARGUMENT);
	ASSERT_TRUE(Hud.ResolveArgumentSpec("s[player name] r[message]", "Whisper"));
	EXPECT_EQ(Hud.ArgumentKind(), QmChatCommandContext::EArgKind::PLAYER);
	EXPECT_TRUE(Hud.ArgumentExcludesLocal());
	EXPECT_STREQ(Hud.HeaderLabelKey(), "Player completion");

	Hud.AddPlayerCandidate("Zed", "Player", 6, 0);
	Hud.AddPlayerCandidate("FriendOne", "Friend", 5, 0);
	Hud.AddPlayerCandidate("Player A", "Reply to whisper", 0, 10);
	Hud.AddPlayerCandidate("RecentB", "Recent whisper", 1, 8);
	Hud.EndUpdate();

	ASSERT_EQ(Hud.Count(), 4);
	EXPECT_EQ(Hud.Candidate(0).m_Label, "Player A");
	EXPECT_EQ(Hud.Candidate(1).m_Label, "RecentB");
	EXPECT_EQ(Hud.Candidate(2).m_Label, "FriendOne");
	EXPECT_EQ(Hud.Candidate(3).m_Label, "Zed");
	EXPECT_EQ(Hud.GhostText("/w ", 3), "\"Player A\" ");

	std::string Completion;
	size_t Cursor = 0;
	ASSERT_TRUE(Hud.AcceptCompletion("/w ", 3, Completion, Cursor));
	EXPECT_EQ(Completion, "/w \"Player A\" ");
	EXPECT_EQ(Cursor, 14U);

	// 补全进入消息正文参数位后，不再激活命令/参数补全，把空间留给正文和表情补全。
	ASSERT_TRUE(Hud.BeginUpdate("/w \"Player A\" :a", 16, true, 1));
	EXPECT_FALSE(Hud.ResolveArgumentSpec("s[player name] r[message]", "Whisper"));
	Hud.EndUpdate();
	EXPECT_EQ(Hud.Source(), CQmChatCommandHud::ESource::NONE);
	EXPECT_EQ(Hud.Count(), 0);
}

TEST(QmChatCommandHud, UnquotedSpacedPlayerPrefixShowsReadableGhostAndQuotesOnAccept)
{
	CQmChatCommandHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate("/w Pl", 5, true, 1));
	ASSERT_TRUE(Hud.ResolveArgumentSpec("s[player name] r[message]", "Whisper"));
	Hud.AddPlayerCandidate("Player A", "Reply to whisper", 0, 5);
	Hud.EndUpdate();

	EXPECT_EQ(Hud.GhostText("/w Pl", 5), "ayer A ");

	std::string Completion;
	size_t Cursor = 0;
	ASSERT_TRUE(Hud.AcceptGhost("/w Pl", 5, Completion, Cursor));
	EXPECT_EQ(Completion, "/w \"Player A\" ");
	EXPECT_EQ(Cursor, 14U);
}

TEST(QmChatCommandHud, QuotedPlayerPrefixDoesNotDoubleQuoteAndSupportsUtf8Names)
{
	CQmChatCommandHud Hud;
	const std::string Input = "/w \"栖梦";
	ASSERT_TRUE(Hud.BeginUpdate(Input.c_str(), Input.size(), true, 1));
	ASSERT_TRUE(Hud.ResolveArgumentSpec("s[player name] r[message]", "Whisper"));
	Hud.AddPlayerCandidate("栖梦 玩家", "Friend", 5, 0);
	Hud.EndUpdate();

	EXPECT_EQ(Hud.GhostText(Input.c_str(), Input.size()), " 玩家\" ");

	std::string Completion;
	size_t Cursor = 0;
	ASSERT_TRUE(Hud.AcceptCompletion(Input.c_str(), Input.size(), Completion, Cursor));
	EXPECT_EQ(Completion, "/w \"栖梦 玩家\" ");
	EXPECT_EQ(Cursor, Completion.size());
}

TEST(QmChatCommandHud, FinalArgumentCompletionOmitsTrailingSpaceAndSuppressesImmediateReopen)
{
	CQmChatCommandHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate("/lock ", 6, true, 1));
	ASSERT_TRUE(Hud.ResolveArgumentSpec("?i['0'|'1']", "Lock team"));
	EXPECT_EQ(Hud.ArgumentKind(), QmChatCommandContext::EArgKind::ENUM);
	EXPECT_STREQ(Hud.HeaderLabelKey(), "Parameter completion");
	Hud.EndUpdate();

	ASSERT_EQ(Hud.Count(), 2);
	EXPECT_EQ(Hud.Candidate(0).m_Label, "0");
	EXPECT_EQ(Hud.Candidate(1).m_Label, "1");
	EXPECT_EQ(Hud.GhostText("/lock ", 6), "0");

	ASSERT_TRUE(Hud.MoveSelection(1, "/lock ", 6));
	ASSERT_TRUE(Hud.MoveSelection(1, "/lock ", 6));
	EXPECT_EQ(Hud.GhostText("/lock ", 6), "1");

	std::string Completion;
	size_t Cursor = 0;
	ASSERT_TRUE(Hud.CompleteSelected("/lock ", 6, Completion, Cursor));
	EXPECT_EQ(Completion, "/lock 1");
	EXPECT_EQ(Cursor, 7U);

	// 完成最终参数后保持关闭，不立即对刚落地的 /lock 1 重弹自身；退格修改后立刻恢复。
	ASSERT_TRUE(Hud.BeginUpdate("/lock 1", 7, true, 1));
	EXPECT_EQ(Hud.Source(), CQmChatCommandHud::ESource::NONE);
	EXPECT_EQ(Hud.Count(), 0);

	ASSERT_TRUE(Hud.BeginUpdate("/lock ", 6, true, 1));
	ASSERT_TRUE(Hud.ResolveArgumentSpec("?i['0'|'1']", "Lock team"));
	Hud.EndUpdate();
	EXPECT_EQ(Hud.Count(), 2);
}

TEST(QmChatCommandHud, MultiArgumentEnumAndHelpCommandArgumentCompleteAccurately)
{
	CQmChatCommandHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate("/setswitch 4 ", 13, true, 1));
	ASSERT_TRUE(Hud.ResolveArgumentSpec("i[switch] ?i['0'|'1'] ?i[seconds]", "Set switch"));
	Hud.EndUpdate();
	ASSERT_EQ(Hud.Count(), 2);
	EXPECT_EQ(Hud.Candidate(0).m_Label, "0");
	EXPECT_EQ(Hud.Candidate(1).m_Label, "1");

	std::string Completion;
	size_t Cursor = 0;
	ASSERT_TRUE(Hud.AcceptCompletion("/setswitch 4 ", 13, Completion, Cursor));
	EXPECT_EQ(Completion, "/setswitch 4 0");
	EXPECT_EQ(Cursor, 14U);

	ASSERT_TRUE(Hud.BeginUpdate("/help ra", 8, true, 1));
	ASSERT_TRUE(Hud.ResolveArgumentSpec("?r[command]", "Show help"));
	EXPECT_EQ(Hud.ArgumentKind(), QmChatCommandContext::EArgKind::COMMAND);
	Hud.AddCommandArgumentCandidate("rank", "Show rank");
	Hud.AddCommandArgumentCandidate("race", "Show time");
	Hud.EndUpdate();
	ASSERT_EQ(Hud.Count(), 2);
	EXPECT_EQ(Hud.GhostText("/help ra", 8), "ce");
	ASSERT_TRUE(Hud.AcceptGhost("/help ra", 8, Completion, Cursor));
	EXPECT_EQ(Completion, "/help race");
	EXPECT_EQ(Cursor, 10U);
}

TEST(QmChatCommandHud, MidStringArgumentCompletionDoesNotTriggerGhostOrDuplicateSpace)
{
	CQmChatCommandHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate("/w Al hello", 5, true, 1));
	ASSERT_TRUE(Hud.ResolveArgumentSpec("s[player name] r[message]", "Whisper"));
	Hud.AddPlayerCandidate("Alice", "Reply to whisper", 0, 2);
	Hud.EndUpdate();

	// 光标不在行尾时不展示灰字、不抢占右方向键；Tab 替换参数且不插入多余空格。
	EXPECT_EQ(Hud.GhostText("/w Al hello", 5), "");
	std::string Completion;
	size_t Cursor = 0;
	EXPECT_FALSE(Hud.AcceptGhost("/w Al hello", 5, Completion, Cursor));
	ASSERT_TRUE(Hud.AcceptCompletion("/w Al hello", 5, Completion, Cursor));
	EXPECT_EQ(Completion, "/w Alice hello");
	EXPECT_EQ(Cursor, 8U);
}

TEST(QmChatCommandUsage, RecordsOnlyCommandNameAndEvictsLeastUsedOldest)
{
	CQmChatCommandUsage Usage;
	for(const char *pInput : {"", "ordinary", "/", "/ name", "//", "/bad/name"})
		EXPECT_FALSE(Usage.Record(pInput));
	EXPECT_EQ(Usage.Revision(), 0u);
	ASSERT_TRUE(Usage.Record("/SpEc Alice"));
	ASSERT_TRUE(Usage.Record("/oldest"));
	ASSERT_TRUE(Usage.Record("/SPEC\tBob"));
	for(size_t i = 0; i < CQmChatCommandUsage::CAPACITY - 1; ++i)
		ASSERT_TRUE(Usage.Record(("/cmd" + std::to_string(i)).c_str()));
	EXPECT_EQ(Usage.Lookup("sPeC").m_UsageCount, 2u);
	EXPECT_EQ(Usage.Lookup("oldest").m_UsageCount, 0u);
	EXPECT_GT(Usage.Lookup("cmd1").m_LastUsedSeq, Usage.Lookup("cmd0").m_LastUsedSeq);
	EXPECT_EQ(Usage.Serialize().find("Alice"), std::string::npos);
}

TEST(QmChatCommandHud, UsageBreaksTiesWithinMatchRankAndNeverAddsAbsentCommands)
{
	CQmChatCommandHud Hud;
	const auto Populate = [&](const char *pText) {
		ASSERT_TRUE(Hud.BeginUpdate(pText, str_length(pText), true, 1));
		Hud.AddQuickCommand("w", "/w Alice", "Reply");
		Hud.AddServerCommand("spec", "", "", {2, 1});
		Hud.AddServerCommand("spawn", "", "", {1, 5});
		Hud.AddServerCommand("speed", "", "", {1, 7});
		Hud.AddServerCommand("aspec", "", "", {9, 9});
		Hud.AddServerCommand("sp", "", "");
		Hud.AddServerCommand("away", "", "");
		Hud.EndUpdate();
	};
	Populate("/");
	ASSERT_EQ(Hud.Count(), 7);
	const char *apSlash[] = {"/w Alice", "/aspec", "/spec", "/speed", "/spawn", "/away", "/sp"};
	for(int i = 0; i < Hud.Count(); ++i)
		EXPECT_EQ(Hud.Candidate(i).m_Name, apSlash[i]);
	Populate("/sp");
	ASSERT_EQ(Hud.Count(), 5);
	const char *apPrefix[] = {"/sp", "/spec", "/speed", "/spawn", "/aspec"};
	for(int i = 0; i < Hud.Count(); ++i)
		EXPECT_EQ(Hud.Candidate(i).m_Name, apPrefix[i]);
}
