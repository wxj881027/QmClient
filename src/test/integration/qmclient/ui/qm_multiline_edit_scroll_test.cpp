// 多行输入框的纵向滚动：长文里光标必须留在可视带内，短文本不能被平白顶起来。
// 走真实 CUi、真实文字排版与真实 lineinput，不模拟光标或行高。
#include <engine/keys.h>

#include <game/client/QmUi/UiTextCaret.h>
#include <game/client/lineinput.h>
#include <game/client/ui.h>

#include <test/support/qm_real_ui_fixture.h>
#include <test/support/qm_ui_test_client.h>
#include <test/support/qm_ui_test_input.h>

#include <chrono>
#include <cmath>
#include <thread>

namespace
{
	class QmMultilineEditScroll : public qm_ui_test::CRealUiFixture
	{
	protected:
		bool NeedsFreshTextRender() const override { return true; }
		qm_ui_test::CTestInput m_Input;
		qm_ui_test::CTestUiClient m_Client;
		CLineInputBuffered<4096> m_Field;
		// 40px 高、字号 12、行间距 3：大约只能容下两行半文字。
		CUIRect m_Rect{10.0f, 10.0f, 240.0f, 40.0f};

		IInput *UiInput() override { return &m_Input; }
		IClient *UiClient() override { return &m_Client; }

		void Draw() { m_Ui.DoEditBoxMultiLine(&m_Field, &m_Rect, 12.0f, 3.0f, TEXTALIGN_TL); }

		void DrawFrames(int Count)
		{
			for(int Index = 0; Index < Count; ++Index)
				Draw();
		}

		void Focus()
		{
			m_Ui.SetActiveItem(&m_Field);
			Draw();
			ASSERT_EQ(CLineInput::GetActiveInput(), &m_Field);
			ASSERT_TRUE(m_Field.Multiline());
		}

		void TypeText(const char *pText)
		{
			IInput::CEvent Event{};
			Event.m_Flags = IInput::FLAG_TEXT;
			str_copy(Event.m_aText, pText);
			m_Ui.OnInput(Event);
		}

		bool Key(int KeyCode)
		{
			m_Input.m_RawPressedKey = 0;
			IInput::CEvent Event{};
			Event.m_Flags = IInput::FLAG_PRESS;
			Event.m_Key = KeyCode;
			return m_Ui.OnInput(Event);
		}
	};
}

TEST_F(QmMultilineEditScroll, CaretStaysInsideVisibleBandForLongText)
{
	m_Field.Set("");
	Focus();
	for(int Index = 0; Index < 12; ++Index)
		TypeText("line\n");
	// 平滑滚动要几帧才走完，这里显式推进帧。
	DrawFrames(120);

	EXPECT_EQ(m_Field.GetLength(), 60u);
	EXPECT_EQ(m_Field.GetCursorOffset(), 60u);
	EXPECT_GT(m_Field.GetScrollOffsetY(), 0.0f);
	const vec2 Caret = m_Field.GetCaretPosition();
	EXPECT_GE(Caret.y, m_Rect.y - 1.0f) << "scroll=" << m_Field.GetScrollOffsetY();
	EXPECT_LE(Caret.y, m_Rect.y + m_Rect.h) << "scroll=" << m_Field.GetScrollOffsetY();
}

TEST_F(QmMultilineEditScroll, ScrollingBackToTopClearsTheOffset)
{
	m_Field.Set("");
	Focus();
	for(int Index = 0; Index < 12; ++Index)
		TypeText("line\n");
	DrawFrames(120);
	ASSERT_GT(m_Field.GetScrollOffsetY(), 0.0f);

	// 回到文本开头（与真实操作一致，用 Home 键移动光标）：可见带应该重新贴回顶部。
	ASSERT_TRUE(Key(KEY_HOME));
	DrawFrames(120);
	EXPECT_LE(m_Field.GetScrollOffsetY(), 0.001f);
}

TEST_F(QmMultilineEditScroll, ShortTextNeverScrolls)
{
	m_Field.Set("one line only");
	Focus();
	TypeText("!");
	DrawFrames(30);

	EXPECT_LE(m_Field.GetScrollOffsetY(), 0.001f);
}
// 顶端对齐的多行输入必须真的留出上下内边距：正文与光标不能贴着输入框上沿。
TEST_F(QmMultilineEditScroll, TopAlignedTextStartsWithVerticalSpacing)
{
	m_Field.Set("one line only");
	Focus();
	DrawFrames(2);
	EXPECT_NEAR(m_Field.GetCaretPosition().y, m_Rect.y + ui_token::cfg_editor::EDITBOX_V_SPACING, 0.5f);
}

TEST_F(QmMultilineEditScroll, ClickAfterNewlineInsertsOnTheEmptySecondLine)
{
	m_Field.Set("1wada\n");
	Focus();
	const vec2 SecondLine = m_Field.GetCaretPosition();
	ASSERT_GT(SecondLine.y, m_Rect.y);

	auto &Selection = *m_Field.GetMouseSelection();
	Selection.m_Selecting = true;
	Selection.m_PressMouse = Selection.m_ReleaseMouse = SecondLine + vec2(8.0f, 3.0f);
	// 直接走 CLineInput::Render 时须与 DoEditBoxMultiLine 同源：先切掉纵向内边距。
	CUIRect TextRect = m_Rect;
	TextRect.HMargin(ui_token::cfg_editor::EDITBOX_V_SPACING, &TextRect);
	m_Field.Render(&TextRect, 12.0f, TEXTALIGN_TL, true, TextRect.w, 3.0f);
	EXPECT_EQ(m_Field.GetCursorOffset(), 6u);
	EXPECT_NEAR(m_Field.GetCaretPosition().y, SecondLine.y, 0.01f);
	TypeText("x");
	EXPECT_STREQ(m_Field.GetString(), "1wada\nx");
}

TEST_F(QmMultilineEditScroll, OffsetsDistinguishBothSidesOfConsecutiveNewlines)
{
	m_Field.Set("中\n\nend");
	Focus();
	float PreviousY = m_Rect.y - 1.0f;
	for(size_t Offset : {3u, 4u, 5u})
	{
		m_Field.SetCursorOffset(Offset);
		m_Field.SelectNothing();
		Draw();
		EXPECT_GT(m_Field.GetCaretPosition().y, PreviousY) << Offset;
		PreviousY = m_Field.GetCaretPosition().y;
	}
}

TEST_F(QmMultilineEditScroll, ZeroHeightAnchorPreservesBottomAlignment)
{
	// 控制台传入零高度的底部锚点，输入文字应始终排在锚点上方。
	const CUIRect Anchor{10.0f, 200.0f, 0.0f, 0.0f};
	for(bool Active : {false, true})
	{
		SCOPED_TRACE(Active);
		if(Active)
			m_Field.Activate(EInputPriority::CONSOLE);
		for(float FontSize : {10.0f, 16.0f, 24.0f})
		{
			SCOPED_TRACE(FontSize);
			for(const char *pText : {"d", "中文"})
			{
				SCOPED_TRACE(pText);
				m_Field.Set(pText);
				const auto Bounds = m_Field.Render(&Anchor, FontSize, TEXTALIGN_BL, true, 200.0f, 1.0f);
				ASSERT_EQ(Bounds.m_LineCount, 1);
				EXPECT_GT(Bounds.m_H, 0.0f);
				EXPECT_NEAR(Bounds.m_Y + Bounds.m_H, Anchor.y, 0.001f);
			}
		}
		m_Field.Deactivate();
	}
}

TEST_F(QmMultilineEditScroll, ZeroHeightAnchorWrapsUpwardAndRestoresSingleLine)
{
	const CUIRect Anchor{10.0f, 200.0f, 0.0f, 0.0f};
	for(bool Active : {false, true})
	{
		SCOPED_TRACE(Active);
		if(Active)
			m_Field.Activate(EInputPriority::CONSOLE);
		m_Field.Set("d");
		const auto SingleLine = m_Field.Render(&Anchor, 12.0f, TEXTALIGN_BL, true, 120.0f, 1.0f);
		ASSERT_EQ(SingleLine.m_LineCount, 1);

		m_Field.Set("echo first_argument second_argument third_argument fourth_argument");
		const auto Wrapped = m_Field.Render(&Anchor, 12.0f, TEXTALIGN_BL, true, 120.0f, 1.0f);
		ASSERT_GT(Wrapped.m_LineCount, 1);
		EXPECT_LT(Wrapped.m_Y, SingleLine.m_Y);
		EXPECT_NEAR(Wrapped.m_Y + Wrapped.m_H, Anchor.y, 0.001f);

		m_Field.Set("d");
		const auto Restored = m_Field.Render(&Anchor, 12.0f, TEXTALIGN_BL, true, 120.0f, 1.0f);
		EXPECT_EQ(Restored.m_LineCount, 1);
		EXPECT_NEAR(Restored.m_Y, SingleLine.m_Y, 0.001f);
		EXPECT_NEAR(Restored.m_Y + Restored.m_H, Anchor.y, 0.001f);
		m_Field.Deactivate();
	}
}

TEST_F(QmMultilineEditScroll, CursorMoveHoldsCaretVisibleForAFullBlinkPhase)
{
	m_Field.Set("abc");
	Focus();
	// 清掉 Focus 帧可能留下的保持窗口，确保断言只由本次方向键移位触发。
	m_Field.KeepCaretVisibleUntil(0.0);
	ASSERT_FALSE(m_Field.CaretHeldVisible(qm_text_caret::NowSeconds()));

	ASSERT_TRUE(Key(KEY_LEFT));
	EXPECT_EQ(m_Field.GetCursorOffset(), 2u);
	Draw();

	const double Now = qm_text_caret::NowSeconds();
	EXPECT_TRUE(m_Field.CaretHeldVisible(Now));
	EXPECT_FALSE(m_Field.CaretHeldVisible(Now + ui_token::motion::CARET_BLINK_PERIOD_SEC + 0.1));
}

TEST_F(QmMultilineEditScroll, ActivationStartsCaretInVisiblePhase)
{
	// 动效等级 0 时光标恒亮，覆盖不到相位，这里必须打开闪烁。
	g_Config.m_QmUiMotionLevel = 2;
	m_Field.Set("abc");
	const double Period = ui_token::motion::CARET_BLINK_PERIOD_SEC;
	const double Visible = Period * ui_token::motion::CARET_BLINK_DUTY;
	// 等到进程时钟的灭相中段再激活：若光标直接沿用绝对时间相位，这一帧会整帧不画。
	const double WaitStart = qm_text_caret::NowSeconds();
	for(;;)
	{
		const double Now = qm_text_caret::NowSeconds();
		const double Phase = std::fmod(Now, Period);
		if(Phase > Visible + 0.05 && Phase < Period - 0.05)
			break;
		ASSERT_LT(Now - WaitStart, Period * 2.0) << "未等到灭相窗口，时钟前提不成立";
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}

	const ColorRGBA CaretColor{1.0f, 0.0f, 1.0f, 1.0f};
	m_Field.Activate(EInputPriority::UI);
	UiGraphics()->m_vRoundedSubmissions.clear();
	m_Ui.TextRender()->TextColor(CaretColor);
	m_Field.Render(&m_Rect, 12.0f, TEXTALIGN_TL, false, m_Rect.w, 3.0f);

	bool CaretRendered = false;
	for(const auto &Surface : UiGraphics()->m_vRoundedSubmissions)
	{
		if(std::abs(Surface.m_FillColor.r - CaretColor.r) < 0.01f &&
			std::abs(Surface.m_FillColor.g - CaretColor.g) < 0.01f &&
			std::abs(Surface.m_FillColor.b - CaretColor.b) < 0.01f)
		{
			CaretRendered = true;
			break;
		}
	}
	EXPECT_TRUE(CaretRendered);
	m_Field.Deactivate();
}
