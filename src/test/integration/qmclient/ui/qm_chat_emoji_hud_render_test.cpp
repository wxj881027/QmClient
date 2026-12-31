#include <game/client/QmUi/UiTheme.h>
#include <game/client/components/qmclient/chat_emoji_hud_render.h>
#include <game/client/components/qmclient/chat_input_layout.h>
#include <game/client/components/qmclient/console_appearance.h>

#include <test/support/qm_real_ui_fixture.h>
#include <test/support/qm_ui_test_input.h>

#include <algorithm>
#include <utility>
#include <vector>

using QmChatEmojiHudRender = qm_ui_test::CRealUiFixture;

namespace
{
	class QmChatInlineEmoji : public qm_ui_test::CRealUiFixture
	{
	protected:
		class CKeys : public qm_ui_test::CTestInput
		{
		public:
			bool m_Alt = false;
			bool AltIsPressed() const override { return m_Alt; }
		};

		CKeys m_Keys;
		CLineInputBuffered<128> m_Line;
		CQmChatInlineEmoji m_Hint;

		IInput *UiInput() override { return &m_Keys; }
		void Update(bool Available = true) { m_Hint.Update(m_Line, m_Keys, Available, m_AnimRuntime); }
		bool Press(int Key, bool Available = true)
		{
			return m_Hint.TryAccept({IInput::FLAG_PRESS, Key, 0, {}}, m_Line, m_Keys, Available);
		}
	};

	class QmChatTabCompletion : public QmChatInlineEmoji
	{
	protected:
		CQmChatTabCompletion m_Tab;
		std::vector<const char *> m_vPlayers{"无语czd"};
		uint64_t m_Revision = 1;
		int m_Scans = 0;

		auto Players()
		{
			return [this](auto Add) {
				++m_Scans;
				for(const char *pPlayer : m_vPlayers)
					Add(pPlayer);
			};
		}

		void Preview(bool Enabled = true)
		{
			m_Tab.Update(m_Line, m_Keys, Enabled, m_AnimRuntime, m_Revision, Players());
		}

		bool Tab(bool Shift = false, bool Enabled = true)
		{
			m_Keys.m_Shift = Shift;
			return m_Tab.Complete(m_Line, m_Keys, Enabled, m_Revision, Players());
		}
	};
}

TEST_F(QmChatTabCompletion, TabUsesDisplayedPlayerAndCyclesOnlyNamesInBothDirections)
{
	m_vPlayers = {"啊无语", "无语czd", "无语xy"};
	m_Line.Set("无语");
	Preview();
	ASSERT_TRUE(m_Tab.m_Emoji.PlayerSelected());
	EXPECT_EQ(m_Tab.m_Emoji.Player(), "无语czd");
	ASSERT_TRUE(Tab());
	EXPECT_STREQ(m_Line.GetString(), "无语czd: ");
	Preview();
	EXPECT_EQ(m_Tab.m_Emoji.Shown(), nullptr);
	ASSERT_TRUE(Tab());
	EXPECT_STREQ(m_Line.GetString(), "无语xy: ");
	ASSERT_TRUE(Tab(true));
	EXPECT_STREQ(m_Line.GetString(), "无语czd: ");
	ASSERT_TRUE(Tab(true));
	EXPECT_STREQ(m_Line.GetString(), "啊无语: ");
	EXPECT_EQ(m_Scans, 1);
}

TEST_F(QmChatTabCompletion, ShiftTabPreviewsEachEmojiAndReturnsToPlayerWithoutEditing)
{
	m_Line.Set("无语");
	Preview();
	ASSERT_TRUE(Tab(true));
	Preview();
	EXPECT_FALSE(m_Tab.m_Emoji.PlayerSelected());
	EXPECT_EQ(m_Tab.m_Emoji.SelectedIndex(), 0u);
	ASSERT_TRUE(Tab(true));
	EXPECT_EQ(m_Tab.m_Emoji.SelectedIndex(), 1u);
	ASSERT_TRUE(Tab(true));
	EXPECT_TRUE(m_Tab.m_Emoji.PlayerSelected());
	EXPECT_STREQ(m_Line.GetString(), "无语");
	ASSERT_TRUE(Tab(true));
	ASSERT_TRUE(Tab());
	EXPECT_STREQ(m_Line.GetString(), "🙃");
	EXPECT_EQ(m_Scans, 1);
}

TEST_F(QmChatTabCompletion, SingleEmojiCanBeChosenWithoutTouchingSurroundingText)
{
	m_vPlayers = {"生气了"};
	m_Line.Set("前 生气了 后");
	m_Line.SetCursorOffset(str_length("前 生气"));
	Preview();
	ASSERT_TRUE(m_Tab.m_Emoji.PlayerSelected());
	ASSERT_TRUE(Tab(true));
	ASSERT_TRUE(Tab());
	EXPECT_STREQ(m_Line.GetString(), "前 😡了 后");
	EXPECT_EQ(m_Line.GetCursorOffset(), str_length("前 😡"));
}

TEST_F(QmChatTabCompletion, NameUsesWholeTokenAndKeepsExistingSeparatorAndSuffix)
{
	m_Line.Set("无语 后文");
	m_Line.SetCursorOffset(str_length("无语"));
	Preview();
	ASSERT_TRUE(Tab());
	EXPECT_STREQ(m_Line.GetString(), "无语czd: 后文");
	EXPECT_EQ(m_Line.GetCursorOffset(), str_length("无语czd:"));
	m_Line.Set("前 无语c 后文");
	m_Line.SetCursorOffset(str_length("前 无语"));
	Preview();
	ASSERT_TRUE(Tab());
	EXPECT_STREQ(m_Line.GetString(), "前 无语czd 后文");
}

TEST_F(QmChatTabCompletion, NoPlayerKeepsEmojiCycleAndCachesMissesUntilRosterChanges)
{
	m_Line.Set("笑死");
	for(int i = 0; i < 8; ++i)
		Preview();
	EXPECT_EQ(m_Scans, 1);
	ASSERT_TRUE(Tab(true));
	ASSERT_TRUE(Tab());
	EXPECT_STREQ(m_Line.GetString(), "🤣");
	EXPECT_EQ(m_Scans, 1);
	m_Line.Set("普通文本");
	Preview();
	EXPECT_EQ(m_Scans, 1);
	m_Line.Set("无语");
	Preview();
	ASSERT_TRUE(m_Tab.m_Emoji.PlayerSelected());
	m_vPlayers.clear();
	++m_Revision;
	EXPECT_FALSE(Tab());
	EXPECT_STREQ(m_Line.GetString(), "无语");
	Preview();
	ASSERT_TRUE(Tab());
	EXPECT_STREQ(m_Line.GetString(), "🙃");
}

TEST_F(QmChatTabCompletion, DepartureCannotReplaceAnExplicitlySelectedEmojiWithTheDefault)
{
	m_Line.Set("无语");
	Preview();
	ASSERT_TRUE(Tab(true));
	ASSERT_TRUE(Tab(true));
	m_vPlayers.clear();
	++m_Revision;
	ASSERT_TRUE(Tab());
	EXPECT_STREQ(m_Line.GetString(), "😶");
}

TEST_F(QmChatTabCompletion, SameWordAtDifferentCursorCannotReuseExplicitEmojiSelection)
{
	m_Line.Set("无语 无语");
	Preview();
	ASSERT_TRUE(Tab(true));
	m_Line.SetCursorOffset(str_length("无语"));
	ASSERT_TRUE(Tab());
	EXPECT_STREQ(m_Line.GetString(), "无语czd: 无语");
}

TEST_F(QmChatTabCompletion, CompositionSelectionAndModifiersCannotFallThroughToNames)
{
	m_Line.Set("无语");
	Preview();
	m_Keys.m_Composing = true;
	EXPECT_FALSE(Tab());
	m_Keys.m_Composing = false;
	m_Keys.m_CandidateCount = 2;
	EXPECT_FALSE(Tab(true));
	m_Keys.m_CandidateCount = 0;
	m_Line.SelectAll();
	EXPECT_FALSE(Tab());
	m_Line.SelectNothing();
	m_Keys.m_Modifier = true;
	EXPECT_FALSE(Tab());
	m_Keys.m_Modifier = false;
	m_Keys.m_Alt = true;
	EXPECT_FALSE(Tab());
	EXPECT_STREQ(m_Line.GetString(), "无语");
}

TEST_F(QmChatTabCompletion, DisabledHintAndTabBeforeFirstFrameStillCompleteNames)
{
	m_Line.Set("无语");
	Preview(false);
	ASSERT_EQ(m_Tab.m_Emoji.Shown(), nullptr);
	EXPECT_EQ(m_Scans, 0);
	ASSERT_TRUE(Tab(false, false));
	EXPECT_STREQ(m_Line.GetString(), "无语czd: ");
	m_Tab.Reset();
	m_Line.Set("无语");
	ASSERT_TRUE(Tab());
	EXPECT_STREQ(m_Line.GetString(), "无语czd: ");
}

TEST_F(QmChatTabCompletion, RosterChangeDuringCycleSkipsDeparturesAndUsesOriginalQuery)
{
	m_vPlayers = {"无语a", "无语b", "无语c"};
	m_Line.Set("无语");
	Preview();
	ASSERT_TRUE(Tab());
	m_vPlayers = {"无语a", "别名", "无语c"};
	++m_Revision;
	ASSERT_TRUE(Tab());
	EXPECT_STREQ(m_Line.GetString(), "无语c: ");
	m_vPlayers.clear();
	++m_Revision;
	EXPECT_FALSE(Tab());
	EXPECT_STREQ(m_Line.GetString(), "无语c: ");
}

TEST_F(QmChatTabCompletion, InvalidOrOversizedNamesCannotConsumeEmojiOrTruncateSuffix)
{
	m_vPlayers = {"", nullptr, "无语czd"};
	CLineInputBuffered<sizeof("无语 后文")> Full;
	Full.Set("无语 后文");
	Full.SetCursorOffset(str_length("无语"));
	m_Tab.Update(Full, m_Keys, true, m_AnimRuntime, m_Revision, Players());
	ASSERT_FALSE(m_Tab.m_Emoji.PlayerSelected());
	ASSERT_TRUE(m_Tab.Complete(Full, m_Keys, true, m_Revision, Players()));
	EXPECT_STREQ(Full.GetString(), "🙃 后文");
}

TEST_F(QmChatTabCompletion, CommandArgumentKeepsQuotesAndOneUndoRestoresOriginalQuery)
{
	m_vPlayers = {"Al Lee", "Alic\"e"};
	m_Line.SetUndoEnabled(true);
	m_Line.Set("/w al 后文");
	m_Line.SetCursorOffset(str_length("/w al"));
	Preview();
	EXPECT_EQ(m_Tab.m_Emoji.Shown(), nullptr);
	ASSERT_TRUE(Tab());
	EXPECT_STREQ(m_Line.GetString(), "/w \"Al Lee\" 后文");
	ASSERT_TRUE(Tab());
	EXPECT_STREQ(m_Line.GetString(), "/w \"Alic\\\"e\" 后文");
	ASSERT_TRUE(m_Line.Undo());
	EXPECT_STREQ(m_Line.GetString(), "/w al 后文");
	EXPECT_EQ(m_Line.GetCursorOffset(), str_length("/w al"));
}

TEST_F(QmChatTabCompletion, PlainShiftTabStartsWithLastNameAndEditingCancelsTheCycle)
{
	m_vPlayers = {"Al", "Alex", "Bob"};
	m_Line.Set("al");
	ASSERT_TRUE(Tab(true));
	EXPECT_STREQ(m_Line.GetString(), "Alex: ");
	m_Line.Set("bo");
	ASSERT_TRUE(Tab());
	EXPECT_STREQ(m_Line.GetString(), "Bob: ");
}

TEST_F(QmChatTabCompletion, PreviewShowsTheActualNextChoiceAndClearsHistoryForBothKeys)
{
	m_vPlayers = {"无语abcdefghi"};
	m_Line.Set("无语");
	const CUIRect Input{0, 245, 240, 18};
	Graphics().MapScreen(0, 0, 240, 300);
	Preview();
	auto &Hint = m_Tab.m_Emoji;
	for(int i = 0; i < 3; ++i)
	{
		ASSERT_NE(Hint.Shown(), nullptr);
		EXPECT_EQ(Hint.PlayerSelected(), i == 0);
		EXPECT_EQ(Hint.NextIsPlayer(), i == 2);
		if(i < 2)
		{
			ASSERT_NE(Hint.NextEmoji(), nullptr);
			EXPECT_STREQ(Hint.NextEmoji()->m_pEmoji, i == 0 ? "🙃" : "😶");
		}
		Graphics().m_vRoundedSubmissions.clear();
		Graphics().m_vTextSubmissions.clear();
		QmRenderChatInlineEmoji(Hint, m_Ui, vec2(237, 245), Input, 8);
		ASSERT_GE(Graphics().m_vRoundedSubmissions.size(), 3u);
		ASSERT_GE(Graphics().m_vTextSubmissions.size(), 4u);
		const vec4 Panel = Graphics().m_vRoundedSubmissions.front().m_Rect;
		EXPECT_GT(Panel.y, QmChatHistoryBottom(Input.y, 8, true));
		EXPECT_LT(Panel.y + Panel.w, Input.y);
		EXPECT_GE(Panel.x, 0);
		EXPECT_LE(Panel.x + Panel.z, 240);
		ASSERT_TRUE(Tab(true));
	}
	EXPECT_TRUE(Hint.PlayerSelected());
	EXPECT_STREQ(m_Line.GetString(), "无语");
}

TEST_F(QmChatInlineEmoji, OnlyReplacesTheWordToTheLeftOfTheCaret)
{
	m_Line.Set("我有点生气了😅");
	m_Line.SetCursorOffset(str_length("我有点生气"));
	Update();
	ASSERT_NE(m_Hint.Shown(), nullptr);
	EXPECT_STREQ(m_Hint.Shown()->m_pEmoji, "😡");
	EXPECT_STREQ(m_Line.GetString(), "我有点生气了😅");
	EXPECT_EQ(m_Line.GetCursorOffset(), str_length("我有点生气"));
	ASSERT_TRUE(Press(KEY_TAB));
	EXPECT_STREQ(m_Line.GetString(), "我有点😡了😅");
	EXPECT_EQ(m_Line.GetCursorOffset(), str_length("我有点😡"));
	EXPECT_FALSE(m_Line.HasSelection());
	EXPECT_EQ(m_Hint.Shown(), nullptr);
	EXPECT_FALSE(Press(KEY_TAB));
}

TEST_F(QmChatInlineEmoji, ShiftTabCyclesWithoutEditingAndOnlyTabCountsAcrossRestarts)
{
	CTestInfo Info;
	str_append(Info.m_aStoragePath, "/inline-usage");
	auto pStorage = Info.CreateTestStorage();
	ASSERT_TRUE(pStorage);
	m_Line.Set("我的草稿笑死后文");
	m_Line.SetCursorOffset(str_length("我的草稿笑死"));
	Update();
	ASSERT_EQ(m_Hint.ChoiceCount(), 2u);
	EXPECT_STREQ(m_Hint.Shown()->m_pEmoji, "😂");
	m_Keys.m_Shift = true;
	ASSERT_TRUE(Press(KEY_TAB));
	Update();
	EXPECT_STREQ(m_Line.GetString(), "我的草稿笑死后文");
	EXPECT_EQ(m_Hint.SelectedIndex(), 1u);
	ASSERT_NE(m_Hint.Shown(), nullptr);
	EXPECT_STREQ(m_Hint.Shown()->m_pEmoji, "🤣");
	ASSERT_TRUE(Press(KEY_TAB));
	EXPECT_EQ(m_Hint.SelectedIndex(), 0u);
	ASSERT_TRUE(Press(KEY_TAB));
	m_Keys.m_Shift = false;
	ASSERT_TRUE(Press(KEY_TAB));
	EXPECT_STREQ(m_Line.GetString(), "我的草稿🤣后文");
	EXPECT_TRUE(m_Hint.SaveUsage(*pStorage));

	CQmChatInlineEmoji Restart;
	Restart.LoadUsage(*pStorage);
	m_Line.Set("笑死");
	Restart.Update(m_Line, m_Keys, true, m_AnimRuntime);
	ASSERT_NE(Restart.Shown(), nullptr);
	EXPECT_STREQ(Restart.Shown()->m_pEmoji, "🤣");
	m_Line.Set("哈哈哈");
	Restart.Update(m_Line, m_Keys, true, m_AnimRuntime);
	ASSERT_NE(Restart.Shown(), nullptr);
	EXPECT_STREQ(Restart.Shown()->m_pEmoji, "😂");
}

TEST_F(QmChatInlineEmoji, CountsBeatRecentUseAndLongerWordsBeatPopularSuffixes)
{
	for(int i = 0; i < 3; ++i)
	{
		m_Line.Set("哈哈");
		Update();
		ASSERT_TRUE(Press(KEY_TAB));
		m_Line.Set("笑死");
		Update();
		ASSERT_TRUE(Press(KEY_TAB));
	}
	m_Line.Set("笑死");
	Update();
	m_Keys.m_Shift = true;
	ASSERT_TRUE(Press(KEY_TAB));
	m_Keys.m_Shift = false;
	ASSERT_TRUE(Press(KEY_TAB));
	EXPECT_STREQ(m_Line.GetString(), "🤣");
	m_Line.Set("笑死");
	Update();
	ASSERT_NE(m_Hint.Shown(), nullptr);
	EXPECT_STREQ(m_Hint.Shown()->m_pEmoji, "😂");
	m_Line.Set("哈哈哈");
	Update();
	ASSERT_NE(m_Hint.Shown(), nullptr);
	EXPECT_EQ(m_Hint.Shown()->m_Word, "哈哈哈");
	m_Keys.m_Shift = true;
	ASSERT_TRUE(Press(KEY_TAB));
	m_Hint.Hide();
	m_Keys.m_Shift = false;
	Update();
	ASSERT_NE(m_Hint.Shown(), nullptr);
	EXPECT_STREQ(m_Hint.Shown()->m_pEmoji, "😂");
}

TEST_F(QmChatInlineEmoji, FullBufferKeepsTheVariationSelectorAndSuffix)
{
	CLineInputBuffered<sizeof("我爱心你"), 4> Line;
	Line.Set("我爱心你");
	Line.SetCursorOffset(str_length("我爱心"));
	m_Hint.Update(Line, m_Keys, true, m_AnimRuntime);
	ASSERT_TRUE(m_Hint.TryAccept({IInput::FLAG_PRESS, KEY_TAB, 0, {}}, Line, m_Keys, true));
	EXPECT_STREQ(Line.GetString(), "我❤️你");
	EXPECT_EQ(Line.GetCursorOffset(), str_length("我❤️"));
	EXPECT_EQ(Line.GetNumChars(), 4u);
}

TEST_F(QmChatInlineEmoji, TypingBackspaceAndCaretMovesInvalidateTheLastFrame)
{
	m_Line.Set("我有点生气");
	Update();
	ASSERT_NE(m_Hint.Shown(), nullptr);
	ASSERT_TRUE(m_Line.ProcessInput({IInput::FLAG_TEXT, KEY_UNKNOWN, 0, "了"}));
	EXPECT_FALSE(Press(KEY_TAB));
	EXPECT_STREQ(m_Line.GetString(), "我有点生气了");
	Update();
	EXPECT_EQ(m_Hint.Shown(), nullptr);
	ASSERT_TRUE(m_Line.ProcessInput({IInput::FLAG_PRESS, KEY_BACKSPACE, 0, {}}));
	Update();
	ASSERT_NE(m_Hint.Shown(), nullptr);
	ASSERT_TRUE(m_Line.ProcessInput({IInput::FLAG_PRESS, KEY_LEFT, 0, {}}));
	EXPECT_FALSE(Press(KEY_TAB));
	EXPECT_STREQ(m_Line.GetString(), "我有点生气");
	Update();
	EXPECT_EQ(m_Hint.Shown(), nullptr);
}

TEST_F(QmChatInlineEmoji, ChangedWordAtSameOffsetRequiresAFreshPreview)
{
	m_Line.Set("生气");
	Update();
	m_Line.Set("伤心");
	EXPECT_FALSE(Press(KEY_TAB));
	EXPECT_STREQ(m_Line.GetString(), "伤心");
	Update();
	ASSERT_TRUE(Press(KEY_TAB));
	EXPECT_STREQ(m_Line.GetString(), "😢");
}

TEST_F(QmChatInlineEmoji, EnterModifiedTabAndTabReleaseKeepTheDraft)
{
	m_Line.Set("生气");
	Update();
	EXPECT_FALSE(Press(KEY_RETURN));
	EXPECT_FALSE(Press(KEY_KP_ENTER));
	EXPECT_FALSE(m_Hint.TryAccept({IInput::FLAG_RELEASE, KEY_TAB, 0, {}}, m_Line, m_Keys, true));
	for(bool *pModifier : {&m_Keys.m_Shift, &m_Keys.m_Modifier, &m_Keys.m_Alt})
	{
		*pModifier = true;
		EXPECT_FALSE(Press(KEY_TAB));
		*pModifier = false;
	}
	EXPECT_STREQ(m_Line.GetString(), "生气");
	EXPECT_TRUE(Press(KEY_TAB));
}

TEST_F(QmChatInlineEmoji, CompositionCandidatesSelectionAndLostOwnershipBlockPreviewAndAcceptance)
{
	m_Line.Set("生气");
	Update();
	m_Keys.m_Composing = true;
	EXPECT_FALSE(Press(KEY_TAB));
	Update();
	EXPECT_EQ(m_Hint.Shown(), nullptr);
	m_Keys.m_Composing = false;
	m_Keys.m_CandidateCount = 3;
	Update();
	EXPECT_EQ(m_Hint.Shown(), nullptr);
	m_Keys.m_CandidateCount = 0;
	Update();
	ASSERT_NE(m_Hint.Shown(), nullptr);
	m_Line.SelectAll();
	EXPECT_FALSE(Press(KEY_TAB));
	Update();
	EXPECT_EQ(m_Hint.Shown(), nullptr);
	m_Line.SelectNothing();
	Update();
	ASSERT_NE(m_Hint.Shown(), nullptr);
	EXPECT_FALSE(Press(KEY_TAB, false));
	Update(false);
	EXPECT_EQ(m_Hint.Shown(), nullptr);
	EXPECT_STREQ(m_Line.GetString(), "生气");
}

TEST_F(QmChatInlineEmoji, FadeContinuesForSameCandidateAndStopsWhenMotionIsDisabled)
{
	g_Config.m_QmUiMotionLevel = 2;
	m_Line.Set("生气");
	Update();
	const float Start = m_Hint.Alpha();
	EXPECT_GT(Start, 0.0f);
	EXPECT_LT(Start, 0.5f);
	AdvanceAnimFrame(0.05f);
	Update();
	const float Partial = m_Hint.Alpha();
	EXPECT_GT(Partial, Start);
	EXPECT_LT(Partial, 1.0f);
	m_Line.Set("我生气");
	Update();
	EXPECT_FLOAT_EQ(m_Hint.Alpha(), Partial);
	m_Line.Set("谢谢");
	Update();
	EXPECT_FLOAT_EQ(m_Hint.Alpha(), Start);
	g_Config.m_QmUiMotionLevel = 0;
	Update();
	EXPECT_FLOAT_EQ(m_Hint.Alpha(), 1.0f);
	g_Config.m_QmUiMotionLevel = 2;
	Update();
	EXPECT_FLOAT_EQ(m_Hint.Alpha(), 1.0f);
	m_Hint.Hide();
	EXPECT_FALSE(Press(KEY_TAB));
	Update();
	EXPECT_FLOAT_EQ(m_Hint.Alpha(), Start);
}

TEST_F(QmChatInlineEmoji, PreviewStaysOnScreenAndOutsideBothInputLines)
{
	m_Line.Set("破纪录");
	Graphics().MapScreen(0.0f, 0.0f, 400.0f, 300.0f);
	const auto Color = m_Ui.TextRender()->GetTextColor();
	for(vec2 Caret : {vec2(1, 274), vec2(399, 274), vec2(200, 10)})
	{
		Update();
		Graphics().m_vRoundedSubmissions.clear();
		Graphics().m_vTextSubmissions.clear();
		const CUIRect Input{0.0f, Caret.y - 8.0f, 400.0f, 18.0f};
		QmRenderChatInlineEmoji(m_Hint, m_Ui, Caret, Input, 8.0f);
		ASSERT_FALSE(Graphics().m_vRoundedSubmissions.empty());
		ASSERT_GE(Graphics().m_vTextSubmissions.size(), 3u);
		const vec4 Panel = Graphics().m_vRoundedSubmissions.front().m_Rect;
		EXPECT_GE(Panel.x, 0.0f);
		EXPECT_GE(Panel.y, 0.0f);
		EXPECT_LE(Panel.x + Panel.z, 400.0f);
		EXPECT_LE(Panel.y + Panel.w, 300.0f);
		EXPECT_TRUE(Panel.y + Panel.w <= Input.y || Panel.y >= Input.y + Input.h);
		EXPECT_EQ(m_Ui.TextRender()->GetTextColor(), Color);
	}
	Graphics().MapScreen(0.0f, 0.0f, 12.0f, 15.0f);
	QmRenderChatInlineEmoji(m_Hint, m_Ui, vec2(6, 5), {0, 5, 12, 8}, 8.0f);
	EXPECT_FALSE(Press(KEY_TAB));
	EXPECT_STREQ(m_Line.GetString(), "破纪录");
}

TEST_F(QmChatEmojiHudRender, DrawsLargeSquareEmojiTilesAndRecoversFromLabelAllocationFailure)
{
	CQmChatEmojiHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate(":", 1, true));
	for(const auto &Emoji : QM_CHAT_EMOJI_DEFINITIONS)
		Hud.AddEmoji(Emoji);
	Hud.EndUpdate();
	Hud.SetLayout(20.0f, 260.0f, 220.0f, 8.0f, 4.0f, 520.0f);
	ASSERT_EQ(Hud.Layout().m_Columns, 8);
	ASSERT_EQ(Hud.Layout().m_VisibleRows, 2);
	ASSERT_TRUE(Hud.MoveSelection(1, ":", 1));

	auto *pTextRender = m_Ui.TextRender();
	const ColorRGBA CallerColor(0.2f, 0.3f, 0.4f, 0.8f);
	pTextRender->TextColor(CallerColor);

	std::vector<std::pair<EQmChatEmoji, CUIRect>> vDrawnEmojis;
	const auto Draw = [&] {
		vDrawnEmojis.clear();
		QmRenderChatEmojiHudWithDrawer(Hud, &m_Ui, pTextRender, vec2(0.0f, 0.0f), [&](EQmChatEmoji Emoji, const CUIRect &Rect) {
			vDrawnEmojis.emplace_back(Emoji, Rect);
			return true;
		});
	};

	Draw();
	ASSERT_EQ(vDrawnEmojis.size(), QM_CHAT_EMOJI_COUNT);
	for(const auto &[Emoji, Rect] : vDrawnEmojis)
	{
		EXPECT_NE(Emoji, EQmChatEmoji::NONE);
		EXPECT_FLOAT_EQ(Rect.w, Rect.h);
		EXPECT_GE(Rect.w, Hud.Layout().m_EmojiSize);
	}
	// 选中项应略微放大（或至少不小于基准尺寸）。
	EXPECT_GT(vDrawnEmojis[0].second.w, vDrawnEmojis[1].second.w);
	const size_t LabelCount = Graphics().m_vTextSubmissions.size();
	// 至少包含标题、计数与 16 个短码标签。
	ASSERT_GE(LabelCount, QM_CHAT_EMOJI_COUNT + 2);

	Graphics().m_vTextSubmissions.clear();
	Graphics().m_FailBufferObjectCreate = true;
	EXPECT_NO_THROW(Draw());
	EXPECT_FALSE(Graphics().m_FailBufferObjectCreate);
	EXPECT_EQ(Graphics().m_vTextSubmissions.size() + 1, LabelCount);
	EXPECT_EQ(pTextRender->GetTextColor(), CallerColor);
	pTextRender->QmTextFrameEnd();

	Graphics().m_vTextSubmissions.clear();
	Draw();
	EXPECT_EQ(Graphics().m_vTextSubmissions.size(), LabelCount);
	EXPECT_EQ(pTextRender->GetTextColor(), CallerColor);
}

TEST_F(QmChatEmojiHudRender, UnloadedEmojiTextureFallsBackToPlaceholderAndOverflowDrawsScrollbar)
{
	CQmChatEmojiHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate(":", 1, true));
	for(const auto &Emoji : QM_CHAT_EMOJI_DEFINITIONS)
		Hud.AddEmoji(Emoji);
	Hud.EndUpdate();
	Hud.SetLayout(10.0f, 260.0f, 220.0f, 8.0f, 4.0f, 134.0f);
	ASSERT_TRUE(Hud.Layout().m_HasScrollbar);

	auto *pTextRender = m_Ui.TextRender();

	int RequestedDraws = 0;
	EXPECT_NO_THROW(QmRenderChatEmojiHudWithDrawer(Hud, &m_Ui, pTextRender, vec2(0.0f, 0.0f), [&](EQmChatEmoji, const CUIRect &) {
		++RequestedDraws;
		return false;
	}));
	EXPECT_EQ(RequestedDraws, Hud.LastVisibleIndex() - Hud.FirstVisibleIndex());
	EXPECT_GE(Graphics().m_vTextSubmissions.size(), static_cast<size_t>(RequestedDraws + 2));
}

TEST_F(QmChatEmojiHudRender, OpenGridUsesCompletionTokensAndAccentSelection)
{
	CQmChatEmojiHud Hud;
	ASSERT_TRUE(Hud.BeginUpdate(":", 1, true));
	Hud.AddEmoji(QM_CHAT_EMOJI_DEFINITIONS.front());
	Hud.EndUpdate();
	Hud.SetLayout(20.0f, 260.0f, 220.0f, 8.0f, 4.0f, 520.0f);
	ASSERT_TRUE(Hud.MoveSelection(1, ":", 1));

	const auto CheckColors = [&] {
		auto &vSurfaces = Graphics().m_vRoundedSubmissions;
		vSurfaces.clear();
		QmRenderChatEmojiHudWithDrawer(Hud, &m_Ui, m_Ui.TextRender(), vec2(0, 0), [](EQmChatEmoji, const CUIRect &) { return true; });
		const auto HasFill = [&](ColorRGBA Color) {
			return std::any_of(vSurfaces.begin(), vSurfaces.end(), [&](const auto &Surface) {
				return Surface.m_FillColor == vec4(Color.r, Color.g, Color.b, Color.a);
			});
		};
		EXPECT_TRUE(HasFill(ResolveConfiguredHudIslandBackground()));
		// 选中底与命令补全共享全局强调色，不再跟随控制台命令语法色。
		EXPECT_TRUE(HasFill(ResolveConfiguredAccentColor().WithAlpha(0.22f)));
	};
	g_Config.m_QmHudIslandBgColor = 0x000040;
	g_Config.m_QmHudIslandBgOpacity = 80;
	g_Config.m_QmConsoleColorScheme = QmConsoleAppearance::k_BuiltinSchemeBase;
	g_Config.m_QmConsoleOpacity = 85;
	CheckColors();
	g_Config.m_QmConsoleColorScheme = QmConsoleAppearance::CONFIG_CUSTOM_SCHEME;
	g_Config.m_QmConsoleBackgroundColor = 0x756532;
	g_Config.m_QmConsoleCommandColor = 0x10C090;
	g_Config.m_QmConsoleOpacity = 35;
	CheckColors();
}

TEST_F(QmChatEmojiHudRender, BrowserTileAcceptsClickWithoutColonAndPreservesSuffix)
{
	CQmChatEmojiHud Hud;
	Hud.ToggleBrowser("abcd", 2);
	Hud.SetLayout(20, 260, 220, 8, 4, 520);
	std::vector<CUIRect> vTiles;
	QmRenderChatEmojiHudWithDrawer(Hud, &m_Ui, m_Ui.TextRender(), vec2(-1, -1), [&](EQmChatEmoji, const CUIRect &Tile) {
		vTiles.push_back(Tile);
		return true;
	});
	ASSERT_EQ(vTiles.size(), QM_CHAT_EMOJI_COUNT);
	const vec2 Center = vTiles[1].Center();
	ASSERT_TRUE(Hud.Press(Center.x, Center.y, "abcd", 2));
	std::string Text;
	size_t Cursor;
	ASSERT_TRUE(Hud.Release(Center.x, Center.y, "abcd", 2, Text, Cursor));
	EXPECT_EQ(Text, "ab:bxcd");
	EXPECT_EQ(Cursor, 5u);
}
