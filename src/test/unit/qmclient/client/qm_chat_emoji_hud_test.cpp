#include <game/client/components/qmclient/chat_command_hud.h>
#include <game/client/components/qmclient/chat_emoji_hud.h>

#include <gtest/gtest.h>

#include <set>

namespace
{
	void PopulateAllEmojis(CQmChatEmojiHud &Hud, const char *pInput, size_t Cursor, bool Enabled = true)
	{
		if(Hud.BeginUpdate(pInput, Cursor, Enabled))
		{
			for(const auto &Emoji : QM_CHAT_EMOJI_DEFINITIONS)
				Hud.AddEmoji(Emoji);
			Hud.EndUpdate();
		}
		Hud.SetLayout(20.0f, 260.0f, 220.0f, 8.0f, 4.0f, 520.0f);
	}

	std::pair<float, float> CellCenter(const CQmChatEmojiHud &Hud, int CandidateIndex)
	{
		CQmChatEmojiHud::SRect Rect;
		EXPECT_TRUE(Hud.CellRect(CandidateIndex, Rect));
		return {Rect.m_X + Rect.m_W * 0.5f, Rect.m_Y + Rect.m_H * 0.5f};
	}
}

TEST(QmChatInlineEmojiWords, EveryPairIsUniqueAndFitsInPlaceEvenInAFullDraft)
{
	std::set<std::pair<std::string_view, std::string_view>> Pairs;
	std::set<std::string_view> Words;
	std::set<std::string_view> Emojis;
	for(const auto &Entry : CQmChatInlineEmoji::ms_aEntries)
	{
		SCOPED_TRACE(Entry.m_Word.data());
		EXPECT_TRUE(Pairs.emplace(Entry.m_Word, Entry.m_pEmoji).second);
		Words.insert(Entry.m_Word);
		Emojis.insert(Entry.m_pEmoji);
		ASSERT_TRUE(str_utf8_check(Entry.m_pEmoji));
		ASSERT_TRUE(str_utf8_check(Entry.m_Word.data()));
		EXPECT_LE((size_t)str_length(Entry.m_pEmoji), Entry.m_Word.size());
		EXPECT_LE(str_utf8_offset_bytes_to_chars(Entry.m_pEmoji, str_length(Entry.m_pEmoji)), str_utf8_offset_bytes_to_chars(Entry.m_Word.data(), Entry.m_Word.size()));
		const auto *pFirst = CQmChatInlineEmoji::Match(Entry.m_Word, Entry.m_Word.size());
		ASSERT_NE(pFirst, nullptr);
		EXPECT_EQ(pFirst->m_Word, Entry.m_Word);
	}
	EXPECT_GT(Words.size(), Emojis.size());
	EXPECT_GT(Pairs.size(), Words.size());
	EXPECT_GE(Emojis.size(), 50u);
}

TEST(QmChatInlineEmojiWords, SynonymsOfferTheSameDefaultEmoji)
{
	for(const char *pWord : {"笑死", "笑哭", "哈哈哈"})
	{
		const auto *pChoice = CQmChatInlineEmoji::Match(pWord, str_length(pWord));
		ASSERT_NE(pChoice, nullptr);
		EXPECT_STREQ(pChoice->m_pEmoji, "😂");
	}
}

TEST(QmChatInlineEmojiWords, TakesLongestSuffixAtCursorInsteadOfSearchingTheSentence)
{
	const auto *pLong = CQmChatInlineEmoji::Match("刚破纪录了", str_length("刚破纪录"));
	ASSERT_NE(pLong, nullptr);
	EXPECT_EQ(pLong->m_Word, "破纪录");
	EXPECT_STREQ(pLong->m_pEmoji, "🎉");
	const auto *pShort = CQmChatInlineEmoji::Match("新纪录", str_length("新纪录"));
	ASSERT_NE(pShort, nullptr);
	EXPECT_STREQ(pShort->m_pEmoji, "🏆");
	EXPECT_EQ(CQmChatInlineEmoji::Match("刚破纪录了", str_length("刚破纪录了")), nullptr);
	EXPECT_EQ(CQmChatInlineEmoji::Match("生气", 0), nullptr);
	EXPECT_EQ(CQmChatInlineEmoji::Match("生气", 5), nullptr);
	EXPECT_EQ(CQmChatInlineEmoji::Match("生气", 7), nullptr);
}

TEST(QmChatInlineEmojiWords, IgnoresCommandsShortcutsAndColonCompletion)
{
	for(const char *pText : {"", "/w Alice 生气", "/生气", ":生气", "你好 ：生气", "﹕生气", "sq", "gg", "hi", "666", "气", "？", "!"})
	{
		SCOPED_TRACE(pText);
		EXPECT_EQ(CQmChatInlineEmoji::Match(pText, str_length(pText)), nullptr);
	}
}

TEST(QmChatEmojiHud, ColonTokenAndBrowserRetainControlUntilInputChanges)
{
	CQmChatEmojiHud Hud;
	for(const char *pInput : {":", "：s", "你好 :sq", "﹕x生气"})
	{
		SCOPED_TRACE(pInput);
		PopulateAllEmojis(Hud, pInput, str_length(pInput));
		EXPECT_TRUE(Hud.OwnsEmojiInput());
	}
	PopulateAllEmojis(Hud, "生气", str_length("生气"));
	EXPECT_FALSE(Hud.OwnsEmojiInput());
	Hud.ToggleBrowser("生气", str_length("生气"));
	EXPECT_TRUE(Hud.OwnsEmojiInput());
	Hud.Dismiss();
	EXPECT_FALSE(Hud.OwnsEmojiInput());
}

TEST(QmChatEmojiHud, AllBuiltinEmojisArrangeIntoFullEightByTwoGridWithLargeIcons)
{
	CQmChatEmojiHud Hud;
	PopulateAllEmojis(Hud, ":", 1);
	ASSERT_EQ(Hud.Count(), (int)QM_CHAT_EMOJI_COUNT);

	const auto &Layout = Hud.Layout();
	EXPECT_EQ(Layout.m_Columns, 8);
	EXPECT_EQ(Layout.m_TotalRows, 2);
	EXPECT_EQ(Layout.m_VisibleRows, 2);
	EXPECT_FALSE(Layout.m_HasScrollbar);
	EXPECT_EQ(Hud.FirstVisibleIndex(), 0);
	EXPECT_EQ(Hud.LastVisibleIndex(), 16);
	EXPECT_GE(Layout.m_EmojiSize, ui_token::chat::emoji_hud::EMOJI_SIZE_MIN);

	// 与命令补全单行高度对比：表情宫格的图标本身就远大于旧的文字行高。
	CQmChatCommandHud CommandHud;
	CommandHud.BeginUpdate("/", 1, true, 1);
	CommandHud.AddServerCommand("rank", "?r[player]", "Show rank");
	CommandHud.EndUpdate();
	CommandHud.SetLayout(20.0f, 260.0f, 200.0f, 220.0f, 8.0f, 4.0f, 520.0f);
	EXPECT_GT(Layout.m_EmojiSize, CommandHud.Layout().m_RowHeight);
}

TEST(QmChatEmojiHud, PrefixFilteringShrinksGridColumnsAndPreservesDefinitionOrder)
{
	CQmChatEmojiHud Hud;
	PopulateAllEmojis(Hud, ":S", 2);
	ASSERT_EQ(Hud.Count(), 2);
	EXPECT_EQ(Hud.Candidate(0).m_Code, ":sq");
	EXPECT_EQ(Hud.Candidate(0).m_Emoji, EQmChatEmoji::ANGRY);
	EXPECT_EQ(Hud.Candidate(1).m_Code, ":sd");
	EXPECT_EQ(Hud.Candidate(1).m_Emoji, EQmChatEmoji::DEAD);
	EXPECT_EQ(Hud.Layout().m_Columns, 2);
	EXPECT_EQ(Hud.Layout().m_TotalRows, 1);
	EXPECT_EQ(Hud.Layout().m_VisibleRows, 1);
	EXPECT_FALSE(Hud.Layout().m_HasScrollbar);
}

TEST(QmChatEmojiHud, EmptyOrNonColonInputStaysInactive)
{
	CQmChatEmojiHud Hud;
	for(const char *pInput : {"", "hello", "/rank", "hello:"})
	{
		SCOPED_TRACE(pInput);
		PopulateAllEmojis(Hud, pInput, str_length(pInput));
		EXPECT_FALSE(Hud.Active());
		EXPECT_FALSE(Hud.Visible());
		EXPECT_EQ(Hud.Count(), 0);
	}
}

TEST(QmChatEmojiHud, NarrowViewportAdaptsColumnsEnablesScrollbarAndScrollsByRow)
{
	CQmChatEmojiHud Hud;
	PopulateAllEmojis(Hud, ":", 1);
	// 可用宽 130 放不下 8 列，应缩成 4 列 4 行，并因超过 3 个可见行开启滚动条。
	Hud.SetLayout(10.0f, 260.0f, 220.0f, 8.0f, 4.0f, 134.0f);
	const auto &Layout = Hud.Layout();
	ASSERT_GT(Layout.m_VisibleRows, 0);
	EXPECT_LE(Layout.m_W, 130.0f + 0.001f);
	EXPECT_LT(Layout.m_Columns, 8);
	EXPECT_TRUE(Layout.m_HasScrollbar);
	EXPECT_LT(Layout.m_VisibleRows, Layout.m_TotalRows);

	CQmChatEmojiHud::SRect Track;
	CQmChatEmojiHud::SRect ThumbTop;
	ASSERT_TRUE(Hud.ScrollbarTrackRect(Track));
	ASSERT_TRUE(Hud.ScrollbarThumbRect(ThumbTop));
	EXPECT_LE(Track.m_X + Track.m_W, Layout.m_X + Layout.m_W);

	const auto [CenterX, CenterY] = CellCenter(Hud, 0);
	ASSERT_TRUE(Hud.Scroll(CenterX, CenterY, 1, ":", 1));
	EXPECT_EQ(Hud.RowOffset(), 1);
	CQmChatEmojiHud::SRect ThumbScrolled;
	ASSERT_TRUE(Hud.ScrollbarThumbRect(ThumbScrolled));
	EXPECT_GT(ThumbScrolled.m_Y, ThumbTop.m_Y);
}

TEST(QmChatEmojiHud, InsufficientSpaceHidesPanelCleanly)
{
	CQmChatEmojiHud Hud;
	PopulateAllEmojis(Hud, ":", 1);
	Hud.SetLayout(20.0f, 260.0f, 20.0f, 8.0f, 4.0f, 520.0f);
	EXPECT_FALSE(Hud.Visible());
	EXPECT_EQ(Hud.Layout().m_VisibleRows, 0);

	Hud.SetLayout(20.0f, 260.0f, 220.0f, 8.0f, 4.0f, 20.0f);
	EXPECT_FALSE(Hud.Visible());
	EXPECT_EQ(Hud.Layout().m_VisibleRows, 0);
}

TEST(QmChatEmojiHud, TwoDimensionalKeyboardNavigationMovesAcrossRowsAndColumns)
{
	CQmChatEmojiHud Hud;
	PopulateAllEmojis(Hud, ":", 1);
	ASSERT_EQ(Hud.Layout().m_Columns, 8);

	// 未进入键盘选中态前，左右键交还输入框光标移动。
	EXPECT_FALSE(Hud.MoveSelectionHorizontal(1, ":", 1));
	EXPECT_FALSE(Hud.MoveSelectionHorizontal(-1, ":", 1));
	EXPECT_EQ(Hud.Selected(), -1);

	// 首次按 Down 选中第 0 格，再按 Down 落到正下方第 8 格。
	ASSERT_TRUE(Hud.MoveSelection(1, ":", 1));
	EXPECT_EQ(Hud.Selected(), 0);
	ASSERT_TRUE(Hud.MoveSelection(1, ":", 1));
	EXPECT_EQ(Hud.Selected(), 8);

	// 进入选中后左右键横向移动。
	ASSERT_TRUE(Hud.MoveSelectionHorizontal(1, ":", 1));
	EXPECT_EQ(Hud.Selected(), 9);
	ASSERT_TRUE(Hud.MoveSelection(1, ":", 1));
	EXPECT_EQ(Hud.Selected(), 2);

	// Up 与 Down 互为精确逆操作。
	ASSERT_TRUE(Hud.MoveSelection(-1, ":", 1));
	EXPECT_EQ(Hud.Selected(), 9);
	ASSERT_TRUE(Hud.MoveSelectionHorizontal(-1, ":", 1));
	EXPECT_EQ(Hud.Selected(), 8);
	ASSERT_TRUE(Hud.MoveSelection(-1, ":", 1));
	EXPECT_EQ(Hud.Selected(), 0);
	ASSERT_TRUE(Hud.MoveSelection(-1, ":", 1));
	EXPECT_EQ(Hud.Selected(), 15);
}

TEST(QmChatEmojiHud, VerticalNavigationVisitsEveryCellOnRaggedGridAndWrapsInversely)
{
	CQmChatEmojiHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate(":", 1, true));
	for(int i = 0; i < 10; ++i)
		Hud.AddEmoji(QM_CHAT_EMOJI_DEFINITIONS[i]);
	Hud.EndUpdate();
	// 宽度只够 6 列，10 个候选项排成 6 + 4 两行（末行缺 2 格）。
	Hud.SetLayout(10.0f, 260.0f, 220.0f, 8.0f, 4.0f, 194.0f);
	ASSERT_EQ(Hud.Layout().m_Columns, 6);
	ASSERT_EQ(Hud.Layout().m_TotalRows, 2);

	std::set<int> Visited;
	std::vector<int> ForwardOrder;
	for(int Step = 0; Step < 10; ++Step)
	{
		ASSERT_TRUE(Hud.MoveSelection(1, ":", 1));
		Visited.insert(Hud.Selected());
		ForwardOrder.push_back(Hud.Selected());
	}
	EXPECT_EQ(Visited.size(), 10U);
	// 再按一次回到起点。
	ASSERT_TRUE(Hud.MoveSelection(1, ":", 1));
	EXPECT_EQ(Hud.Selected(), ForwardOrder.front());

	// 反向 Up 应按完全相反顺序遍历。
	for(int Step = 9; Step >= 0; --Step)
	{
		ASSERT_TRUE(Hud.MoveSelection(-1, ":", 1));
		EXPECT_EQ(Hud.Selected(), ForwardOrder[Step]);
	}
}

TEST(QmChatEmojiHud, KeyboardSelectionAutoScrollsHiddenRowsIntoView)
{
	CQmChatEmojiHud Hud;
	PopulateAllEmojis(Hud, ":", 1);
	// 高度只够显示 1 行，共 2 行。
	const float SingleRowHeight = Hud.Layout().m_HeaderHeight + ui_token::chat::emoji_hud::PANEL_PADDING_Y * 2.0f + Hud.Layout().m_CellHeight + 0.5f;
	Hud.SetLayout(20.0f, 260.0f, SingleRowHeight, 8.0f, 4.0f, 520.0f);
	ASSERT_EQ(Hud.Layout().m_VisibleRows, 1);
	ASSERT_EQ(Hud.RowOffset(), 0);

	ASSERT_TRUE(Hud.MoveSelection(-1, ":", 1));
	EXPECT_EQ(Hud.Selected(), 15);
	EXPECT_EQ(Hud.RowOffset(), 1);
	CQmChatEmojiHud::SRect SelectedRect;
	EXPECT_TRUE(Hud.CellRect(15, SelectedRect));
}

TEST(QmChatEmojiHud, MouseHitTestRespectsCellBoundsTrailingEmptySlotsAndInputTransform)
{
	CQmChatEmojiHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate(":", 1, true));
	for(int i = 0; i < 10; ++i)
		Hud.AddEmoji(QM_CHAT_EMOJI_DEFINITIONS[i]);
	Hud.EndUpdate();
	Hud.SetLayout(10.0f, 260.0f, 220.0f, 8.0f, 4.0f, 194.0f);
	ASSERT_EQ(Hud.Layout().m_Columns, 6);

	const auto [Cell9X, Cell9Y] = CellCenter(Hud, 9);
	EXPECT_EQ(Hud.HoveredIndex(Cell9X, Cell9Y), 9);

	// 末行第 5 列（索引 10）为空位，命中必须返回 -1。
	const float TrailingEmptyX = Cell9X + Hud.Layout().m_CellWidth + Hud.Layout().m_CellGap;
	EXPECT_EQ(Hud.HoveredIndex(TrailingEmptyX, Cell9Y), -1);

	// 输入变换后缩放坐标仍准确命中。
	Hud.SetInputTransform(30.0f, -15.0f, 2.0f);
	EXPECT_EQ(Hud.HoveredIndex(Cell9X * 2.0f + 30.0f, Cell9Y * 2.0f - 15.0f), 9);
	EXPECT_EQ(Hud.HoveredIndex(Cell9X, Cell9Y), -1);
}

TEST(QmChatEmojiHud, CompletionPreservesSurroundingTextAndFullwidthColon)
{
	CQmChatEmojiHud Hud;
	PopulateAllEmojis(Hud, "hello :a tail", 8);
	ASSERT_EQ(Hud.Count(), 1);
	ASSERT_TRUE(Hud.MoveSelection(1, "hello :a tail", 8));
	std::string Completion;
	size_t Cursor = 0;
	ASSERT_TRUE(Hud.CompleteSelected("hello :a tail", 8, Completion, Cursor));
	EXPECT_EQ(Completion, "hello :ax tail");
	EXPECT_EQ(Cursor, 9U);
	EXPECT_FALSE(Hud.Active());

	const char *pFullwidth = "hello ：A tail";
	const size_t FullwidthCursor = str_length("hello ：A");
	PopulateAllEmojis(Hud, pFullwidth, FullwidthCursor);
	ASSERT_EQ(Hud.Count(), 1);
	const auto [CellX, CellY] = CellCenter(Hud, 0);
	ASSERT_TRUE(Hud.Press(CellX, CellY, pFullwidth, FullwidthCursor));
	ASSERT_TRUE(Hud.Release(CellX, CellY, pFullwidth, FullwidthCursor, Completion, Cursor));
	EXPECT_EQ(Completion, "hello ：ax tail");
	EXPECT_EQ(Cursor, (size_t)str_length("hello ：ax"));
}

TEST(QmChatEmojiHud, CommandArgumentEmojiCanCompleteWhileHistoryNavigationYieldsArrows)
{
	CQmChatEmojiHud Hud;
	PopulateAllEmojis(Hud, "/w player :a", 12);
	ASSERT_EQ(Hud.Count(), 1);
	EXPECT_FALSE(Hud.MoveSelection(-1, "/w player :a", 12, true));
	EXPECT_FALSE(Hud.MoveSelection(1, "/w player :a", 12, true));
	EXPECT_EQ(Hud.Selected(), -1);

	ASSERT_TRUE(Hud.MoveSelection(1, "/w player :a", 12, false));
	std::string Completion;
	size_t Cursor = 0;
	ASSERT_TRUE(Hud.CompleteSelected("/w player :a", 12, Completion, Cursor));
	EXPECT_EQ(Completion, "/w player :ax");
	EXPECT_EQ(Cursor, 13U);
}

TEST(QmChatEmojiHud, ReleaseMismatchAndDisablingClearSelection)
{
	CQmChatEmojiHud Hud;
	PopulateAllEmojis(Hud, ":", 1);
	const auto [X0, Y0] = CellCenter(Hud, 0);
	const auto [X1, Y1] = CellCenter(Hud, 1);
	std::string Completion;
	size_t Cursor = 0;

	ASSERT_TRUE(Hud.Press(X0, Y0, ":", 1));
	EXPECT_FALSE(Hud.Release(X1, Y1, ":", 1, Completion, Cursor));
	EXPECT_TRUE(Completion.empty());

	ASSERT_TRUE(Hud.MoveSelection(1, ":", 1));
	EXPECT_EQ(Hud.Selected(), 0);
	ASSERT_TRUE(Hud.BeginUpdate(":", 1, false));
	Hud.AddEmoji(QM_CHAT_EMOJI_DEFINITIONS[0]);
	Hud.EndUpdate();
	EXPECT_FALSE(Hud.Active());
	EXPECT_EQ(Hud.Selected(), -1);
	EXPECT_EQ(Hud.Count(), 0);
}

TEST(QmChatEmojiHud, BrowserInsertsAtUtf8CursorWithoutReplacingAdjacentText)
{
	CQmChatEmojiHud Hud;
	const char *pDraft = "前缀后缀";
	const size_t Cursor = str_length("前缀");
	Hud.ToggleBrowser(pDraft, Cursor);
	ASSERT_TRUE(Hud.Browsing(pDraft, Cursor));
	ASSERT_EQ(Hud.Count(), (int)QM_CHAT_EMOJI_COUNT);
	ASSERT_TRUE(Hud.MoveSelectionHorizontal(1, pDraft, Cursor));
	std::string Result;
	size_t End;
	ASSERT_TRUE(Hud.CompleteSelected(pDraft, Cursor, Result, End));
	EXPECT_EQ(Result, "前缀:bx后缀");
	EXPECT_EQ(End, str_length("前缀:bx"));
	EXPECT_FALSE(Hud.Active());
}

TEST(QmChatEmojiHud, ToggleAndDismissStayClosedUntilDraftChanges)
{
	CQmChatEmojiHud Hud;
	Hud.ToggleBrowser("", 0);
	Hud.ToggleBrowser("", 0);
	PopulateAllEmojis(Hud, "", 0);
	EXPECT_FALSE(Hud.Active());
	Hud.ToggleBrowser("", 0);
	PopulateAllEmojis(Hud, ":s", 2);
	EXPECT_FALSE(Hud.Browsing(":s", 2));
	ASSERT_EQ(Hud.Count(), 2);
	Hud.Dismiss();
	PopulateAllEmojis(Hud, ":s", 2);
	EXPECT_FALSE(Hud.Active());
	Hud.ToggleBrowser(":s", 2);
	PopulateAllEmojis(Hud, "/", 1);
	EXPECT_FALSE(Hud.Active());
}
