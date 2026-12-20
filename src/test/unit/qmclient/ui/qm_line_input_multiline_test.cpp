#include <engine/input.h>
#include <engine/keys.h>

#include <game/client/lineinput.h>

#include <gtest/gtest.h>
#include <test/support/qm_ui_test_input.h>

#include <optional>

namespace
{
	// CLineInput 的输入设备是静态依赖，测试前后都要装回/摘掉，避免污染其它 suite。
	class CScopedLineInputInput
	{
		qm_ui_test::CTestInput m_Input;

	public:
		CScopedLineInputInput() { CLineInput::Init(nullptr, nullptr, &m_Input, nullptr); }
		~CScopedLineInputInput() { CLineInput::Init(nullptr, nullptr, nullptr, nullptr); }
		qm_ui_test::CTestInput &Input() { return m_Input; }
	};

	IInput::CEvent PressEvent(int Key)
	{
		IInput::CEvent Event{};
		Event.m_Key = Key;
		Event.m_Flags = IInput::FLAG_PRESS;
		return Event;
	}

	IInput::CEvent TextEvent(const char *pText)
	{
		IInput::CEvent Event{};
		Event.m_Flags = IInput::FLAG_TEXT;
		str_copy(Event.m_aText, pText);
		return Event;
	}
} // namespace

TEST(LineInput, CopyingUnboundInputStartsWithEmptyTextMetrics)
{
	char aPreviousText[] = "\xc3\xa9";
	std::optional<CLineInput> Input(std::in_place, aPreviousText, sizeof(aPreviousText));
	ASSERT_EQ(Input->GetLength(), 2u);
	ASSERT_EQ(Input->GetNumChars(), 1u);

	Input.emplace();
	const CLineInput Copy(*Input);

	EXPECT_EQ(Copy.GetLength(), 0u);
	EXPECT_EQ(Copy.GetNumChars(), 0u);
}

TEST(LineInputMultiline, EnterInsertsNewlineAtCursor)
{
	CScopedLineInputInput Scoped;
	CLineInputBuffered<64> Line;
	Line.SetMultiline(true);
	Line.Set("ab");
	Line.SetCursorOffset(1);

	EXPECT_TRUE(Line.ProcessInput(PressEvent(KEY_RETURN)));
	EXPECT_STREQ(Line.GetString(), "a\nb");
	// 光标应停在插入的换行之后，继续输入就接在下一行。
	EXPECT_EQ(Line.GetCursorOffset(), 2u);
}

TEST(LineInputMultiline, EnterIsIgnoredUnlessMultiline)
{
	CScopedLineInputInput Scoped;
	CLineInputBuffered<64> Line;
	Line.Set("ab");

	EXPECT_FALSE(Line.ProcessInput(PressEvent(KEY_RETURN)));
	EXPECT_STREQ(Line.GetString(), "ab");
	EXPECT_EQ(Line.GetCursorOffset(), 2u);
}

TEST(LineInputMultiline, PasteKeepsLineBreaksAndNormalizesCrLf)
{
	CScopedLineInputInput Scoped;
	Scoped.Input().m_Modifier = true;
	Scoped.Input().m_Clipboard = "a\r\nb\rc";
	CLineInputBuffered<64> Line;
	Line.SetMultiline(true);
	Line.Set("");

	EXPECT_TRUE(Line.ProcessInput(PressEvent(KEY_V)));
	EXPECT_STREQ(Line.GetString(), "a\nb\nc");
}

TEST(LineInputMultiline, SingleLinePasteStillFlattensLineBreaks)
{
	CScopedLineInputInput Scoped;
	Scoped.Input().m_Modifier = true;
	Scoped.Input().m_Clipboard = "a\nb";
	CLineInputBuffered<64> Line;
	Line.Set("");

	EXPECT_TRUE(Line.ProcessInput(PressEvent(KEY_V)));
	EXPECT_STREQ(Line.GetString(), "a b");
}

TEST(LineInput, LongHiddenTextMasksEveryCharacter)
{
	CLineInputBuffered<512> Line;
	const std::string Text(180, 'a');
	Line.Set(Text.c_str());
	Line.SetHidden(true);
	EXPECT_EQ(std::string(Line.GetDisplayedString()), std::string(Text.size(), '*'));
}

TEST(LineInput, HiddenCursorOffsetsFollowUtf8Boundaries)
{
	CLineInputBuffered<32> Line;
	Line.Set("a界b");
	Line.SetHidden(true);
	EXPECT_EQ(Line.OffsetFromActualToDisplay(4), 2u);
	EXPECT_EQ(Line.OffsetFromDisplayToActual(2), 4u);
}

TEST(LineInputUndo, ClearWithUndoRestoresTextCursorAndSelection)
{
	CLineInputBuffered<64> Line;
	Line.SetUndoEnabled(true);
	Line.Set("hello");
	Line.SetSelection(0, 5);
	ASSERT_EQ(Line.GetCursorOffset(), 5u);

	Line.ClearWithUndo(0, 1'000);
	EXPECT_TRUE(Line.IsEmpty());
	EXPECT_EQ(Line.ResolveClearAction(0), CLineInput::EClearAction::UNDO);

	ASSERT_TRUE(Line.Undo());
	EXPECT_STREQ(Line.GetString(), "hello");
	EXPECT_EQ(Line.GetCursorOffset(), 5u);
	EXPECT_EQ(Line.GetSelectionStart(), 0u);
	EXPECT_EQ(Line.GetSelectionEnd(), 5u);
	EXPECT_EQ(Line.ResolveClearAction(0), CLineInput::EClearAction::NONE);
}

TEST(LineInputUndo, CtrlZAndCtrlYStepThroughTextHistory)
{
	CScopedLineInputInput Scoped;
	CLineInputBuffered<64> Line;
	Line.SetUndoEnabled(true);
	Line.Set("ab");

	ASSERT_TRUE(Line.ProcessInput(TextEvent("c")));
	EXPECT_STREQ(Line.GetString(), "abc");

	Scoped.Input().m_Modifier = true;
	ASSERT_TRUE(Line.ProcessInput(PressEvent(KEY_Z)));
	EXPECT_STREQ(Line.GetString(), "ab");
	ASSERT_TRUE(Line.ProcessInput(PressEvent(KEY_Y)));
	EXPECT_STREQ(Line.GetString(), "abc");
	ASSERT_TRUE(Line.ProcessInput(PressEvent(KEY_Z)));
	Scoped.Input().m_Shift = true;
	ASSERT_TRUE(Line.ProcessInput(PressEvent(KEY_Z)));
	EXPECT_STREQ(Line.GetString(), "abc");
}

TEST(LineInputUndo, ProgrammaticSetAndCursorMovesDoNotFillHistory)
{
	CScopedLineInputInput Scoped;
	CLineInputBuffered<64> Line;
	Line.SetUndoEnabled(true);
	Line.Set("abc");
	EXPECT_FALSE(Line.CanUndo());

	Scoped.Input().m_Modifier = false;
	ASSERT_TRUE(Line.ProcessInput(PressEvent(KEY_LEFT)));
	EXPECT_FALSE(Line.CanUndo());

	Line.Set("abcd");
	EXPECT_FALSE(Line.CanUndo());
}

TEST(LineInputUndo, ClearUndoButtonExpiresWhileKeyboardUndoRemainsAvailable)
{
	CLineInputBuffered<64> Line;
	Line.SetUndoEnabled(true);
	Line.Set("x");
	Line.ClearWithUndo(0, 100);
	EXPECT_EQ(Line.ResolveClearAction(50), CLineInput::EClearAction::UNDO);
	EXPECT_EQ(Line.ResolveClearAction(101), CLineInput::EClearAction::NONE);
	EXPECT_TRUE(Line.IsEmpty());
	EXPECT_TRUE(Line.Undo());
	EXPECT_STREQ(Line.GetString(), "x");
}

TEST(LineInputMultiline, CaretHoldExtendsOnRepeatedMovementAndIsLocalToField)
{
	CLineInputBuffered<64> Editor;
	CLineInputBuffered<64> Other;
	Editor.KeepCaretVisibleUntil(1.5);
	EXPECT_TRUE(Editor.CaretHeldVisible(1.4));
	EXPECT_FALSE(Other.CaretHeldVisible(1.4));
	Editor.KeepCaretVisibleUntil(1.9);
	EXPECT_TRUE(Editor.CaretHeldVisible(1.6));
	EXPECT_FALSE(Editor.CaretHeldVisible(1.9));
}
