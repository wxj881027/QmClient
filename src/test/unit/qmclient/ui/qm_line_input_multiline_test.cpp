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
