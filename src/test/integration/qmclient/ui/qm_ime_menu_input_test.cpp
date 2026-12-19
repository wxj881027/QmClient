// 菜单搜索框使用的真实 InputField、焦点会话和文本路由协作。
#include <engine/keys.h>

#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/qm_ime_manager.h>

#include <test/support/qm_real_ui_fixture.h>
#include <test/support/qm_ui_test_input.h>

#include <string>

namespace
{
	class CInputFieldGraphics : public qm_ui_test::CRealUiTestGraphics
	{
	public:
		void BlendNone() override {}
		void BlendNormal() override {}
		void BlendAdditive() override {}
		void WrapNormal() override {}
		void WrapClamp() override {}
		void QuadsDraw(CQuadItem *, int) override {}
		void SetColorVertex(const CColorVertex *, size_t) override {}
		void SetColor2(ColorRGBA, ColorRGBA) override {}
	};

	class QmImeMenuInput : public qm_ui_test::CRealUiFixture
	{
	protected:
		CInputFieldGraphics m_Graphics;
		qm_ui_test::CTestInput m_Input;
		qm_ui_test::CTestUiClient m_Client;
		CQmImeTextInputSession m_Session;
		CLineInputBuffered<128> m_Search;
		CLineInputBuffered<128> m_Exclude;
		CUIRect m_Rect{20.0f, 20.0f, 240.0f, 24.0f};

		IInput *UiInput() override { return &m_Input; }
		IClient *UiClient() override { return &m_Client; }
		qm_ui_test::CRealUiTestGraphics *UiGraphics() override { return &m_Graphics; }

		void SetUp() override
		{
			CRealUiFixture::SetUp();
			if(HasFatalFailure())
				return;
			CLineInput::SetTextInputAutoManaged(true);
		}

		void BeginFrame()
		{
			m_Input.Clear();
			m_Ui.ClearHotkeys();
			m_Client.AdvanceFrame();
			m_Ui.Update();
		}

		ui_widget::SInputFieldResult Draw(CLineInput &Field, ui_widget::EInputFieldMode Mode = ui_widget::EInputFieldMode::SEARCH, bool SearchHotkeyEnabled = false, bool ReleaseFocusOnEnter = true)
		{
			ui_widget::SInputFieldOptions Options;
			Options.m_Mode = Mode;
			Options.m_Clearable = true;
			Options.m_SearchHotkeyEnabled = SearchHotkeyEnabled;
			Options.m_ReleaseFocusOnEnter = ReleaseFocusOnEnter;
			Options.m_FontSize = INPUT_FONT_SIZE;
			return ui_widget::InputField(ui_widget::ControlContext(&m_Ui), &Field, m_Rect, Options);
		}

		void Focus(CLineInput &Field, ui_widget::EInputFieldMode Mode = ui_widget::EInputFieldMode::SEARCH)
		{
			m_Ui.SetActiveItem(&Field);
			Draw(Field, Mode);
			ASSERT_EQ(CLineInput::GetActiveInput(), &Field);
		}

		void Key(int Code, bool RawPress = true)
		{
			m_Input.m_RawPressedKey = RawPress ? Code : 0;
			IInput::CEvent Event{};
			Event.m_Key = Code;
			Event.m_Flags = IInput::FLAG_PRESS;
			m_Ui.OnInput(Event);
		}

		void Text(const char *pText)
		{
			IInput::CEvent Event{};
			Event.m_Flags = IInput::FLAG_TEXT;
			str_copy(Event.m_aText, pText);
			m_Ui.OnInput(Event);
		}

		void MoveMouse(vec2 Position)
		{
			const vec2 Pixels = Position * vec2(m_Graphics.WindowWidth(), m_Graphics.WindowHeight()) / m_Ui.Screen()->Size();
			const vec2 Delta = Pixels - m_Ui.UpdatedMousePos();
			m_Ui.OnCursorMove(Delta.x, Delta.y);
		}

		static constexpr float INPUT_FONT_SIZE = 12.0f;

		STextBoundingBox DrawLine(float LineWidth = -1.0f, float LineSpacing = 0.0f)
		{
			m_Ui.MapScreen();
			m_Graphics.m_vLegacyDraws.clear();
			m_Graphics.m_RecordLegacyText = true;
			const auto Box = m_Search.Render(&m_Rect, INPUT_FONT_SIZE, TEXTALIGN_TL, true, LineWidth, LineSpacing);
			m_Graphics.m_RecordLegacyText = false;
			return Box;
		}

		const IGraphics::CQuadItem *CompositionUnderline() const
		{
			for(const auto &Quad : m_Graphics.m_vLegacyDraws)
			{
				if(Quad.m_Color == ui_token::ime::COMPOSITION_SELECTION)
					return &Quad.m_Item;
			}
			return nullptr;
		}

		CTextCursor ReferenceCursor(float LineWidth, float LineSpacing) const
		{
			CTextCursor Cursor;
			Cursor.SetPosition(m_Rect.TopLeft());
			Cursor.m_FontSize = INPUT_FONT_SIZE;
			Cursor.m_LineWidth = LineWidth;
			Cursor.m_LineSpacing = LineSpacing;
			Cursor.m_UseByteOffsets = true;
			return Cursor;
		}

		CTextCursor DrawReference(const char *pText, int CaretByte = -1, float LineWidth = -1.0f, float LineSpacing = 0.0f)
		{
			m_Ui.MapScreen();
			auto Cursor = ReferenceCursor(LineWidth, LineSpacing);
			if(CaretByte >= 0)
			{
				Cursor.m_CursorMode = TEXT_CURSOR_CURSOR_MODE_SET;
				Cursor.m_CursorCharacter = CaretByte;
				Cursor.m_RenderCursor = false;
			}
			m_Ui.TextRender()->TextEx(&Cursor, pText);
			return Cursor;
		}

		STextBoundingBox DrawAndCheckComposition(const char *pDisplay, int SelectionStart, int SelectionEnd, int CaretByte, float LineWidth = -1.0f, float LineSpacing = 0.0f)
		{
			// 对照预期显示串的同一排版；前缀单独量宽会丢失相邻字形的布局信息。
			m_Ui.MapScreen();
			auto ExpectedSelection = ReferenceCursor(LineWidth, LineSpacing);
			ExpectedSelection.m_Flags = 0;
			ExpectedSelection.m_CalculateSelectionMode = TEXT_CURSOR_SELECTION_MODE_SET;
			ExpectedSelection.m_RenderSelection = false;
			ExpectedSelection.m_SelectionStart = SelectionStart;
			ExpectedSelection.m_SelectionEnd = SelectionEnd;
			m_Ui.TextRender()->TextEx(&ExpectedSelection, pDisplay);

			const auto Box = DrawLine(LineWidth, LineSpacing);
			const auto *pUnderline = CompositionUnderline();
			EXPECT_NE(pUnderline, nullptr);
			EXPECT_EQ(ExpectedSelection.m_vSelectionQuads.size(), 1u);
			if(pUnderline && ExpectedSelection.m_vSelectionQuads.size() == 1)
			{
				const auto &Expected = ExpectedSelection.m_vSelectionQuads.front();
				EXPECT_NEAR(pUnderline->m_X, Expected.m_X, m_Ui.PixelSize());
				EXPECT_NEAR(pUnderline->m_Width, Expected.m_Width, m_Ui.PixelSize());
			}
			const auto ExpectedLine = DrawReference(pDisplay, CaretByte, LineWidth, LineSpacing);
			EXPECT_TRUE(ExpectedLine.m_HasCursorRenderedPosition);
			EXPECT_FLOAT_EQ(Box.m_W, ExpectedLine.m_LongestLineWidth);
			EXPECT_NEAR(m_Search.GetCaretPosition().x, ExpectedLine.m_CursorRenderedPosition.x, m_Ui.PixelSize());
			return Box;
		}
	};

	TEST_F(QmImeMenuInput, ImeConsumedEnterKeepsFocusAfterCompositionEndsBeforeDrawing)
	{
		for(const int Code : {KEY_RETURN, KEY_KP_ENTER})
		{
			SCOPED_TRACE(Code);
			BeginFrame();
			Focus(m_Search);
			m_Search.Clear();
			m_Input.m_Composing = true;
			Key(Code);
			m_Input.m_Composing = false;
			Text("中文");
			const auto Result = Draw(m_Search);
			EXPECT_TRUE(m_Search.IsActive());
			EXPECT_FALSE(Result.m_Deactivated);
			EXPECT_FALSE(Result.m_Submitted);
			EXPECT_FALSE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));

			BeginFrame();
			Text("筛选");
			Draw(m_Search);
			EXPECT_STREQ(m_Search.GetString(), "中文筛选");
		}
	}

	TEST_F(QmImeMenuInput, LeftArrowPlacesCaretBetweenFullwidthParentheses)
	{
		m_Rect.h = 64.0f;
		constexpr float FontSize = 40.0f;
		for(const float LineWidth : {-1.0f, m_Rect.w})
		{
			SCOPED_TRACE(LineWidth);
			m_Ui.MapScreen();
			const auto Measure = [&](const char *pText) {
				auto Cursor = ReferenceCursor(LineWidth, 0.0f);
				Cursor.m_Flags = 0;
				Cursor.m_FontSize = FontSize;
				Cursor.m_CalculateVisualBoundingBox = true;
				m_Ui.TextRender()->TextEx(&Cursor, pText);
				return Cursor;
			};
			const auto Closing = Measure("）");
			ASSERT_TRUE(Closing.m_HasVisualBoundingBox);
			const float ClosingWidth = Closing.m_VisualRight - Closing.m_VisualLeft;
			for(const char *pText : {"（）", "中（）"})
			{
				SCOPED_TRACE(pText);
				BeginFrame();
				Focus(m_Search);
				m_Search.Set(pText);
				Key(KEY_LEFT);
				ASSERT_EQ(m_Search.GetCursorOffset(), m_Search.GetLength() - str_length("）"));
				m_Search.Render(&m_Rect, FontSize, TEXTALIGN_TL, true, LineWidth, 0.0f);

				// 用左右括号实际可见的边缘夹住插入点，不把全角留白算成笔画。
				const std::string Prefix(pText, m_Search.GetCursorOffset());
				const auto Left = Measure(Prefix.c_str());
				const auto Pair = Measure(pText);
				ASSERT_TRUE(Left.m_HasVisualBoundingBox && Pair.m_HasVisualBoundingBox);
				const float ClosingLeft = Pair.m_VisualRight - ClosingWidth;
				ASSERT_LT(Left.m_VisualRight, ClosingLeft);
				EXPECT_GE(m_Search.GetCaretPosition().x, Left.m_VisualRight - 0.001f);
				EXPECT_LE(m_Search.GetCaretPosition().x, ClosingLeft + 0.001f);
			}
		}
	}

	TEST_F(QmImeMenuInput, CompositionReplacesFullSelectionForBothDirectionsAndCtrlA)
	{
		for(int SelectionKey : {KEY_HOME, KEY_END, KEY_A})
		{
			SCOPED_TRACE(SelectionKey);
			BeginFrame();
			Focus(m_Search);
			m_Search.Set("DYL");
			m_Search.SetCursorOffset(SelectionKey == KEY_END ? 0 : m_Search.GetLength());
			m_Input.m_Modifier = SelectionKey == KEY_A;
			m_Input.m_Shift = SelectionKey != KEY_A;
			Key(SelectionKey);
			m_Input.m_Modifier = m_Input.m_Shift = false;
			ASSERT_EQ(m_Search.GetSelectionLength(), 3u);

			m_Input.m_Composing = true;
			m_Input.m_CompositionText = "sd";
			m_Input.m_CompositionCursor = 1;
			DrawAndCheckComposition("sd", 0, 2, 1);
			EXPECT_STREQ(m_Search.GetString(), "DYL");
			EXPECT_EQ(m_Search.GetSelectionLength(), 3u);
			m_Input.m_Composing = false;
		}
	}

	TEST_F(QmImeMenuInput, PartialUtf8SelectionUsesDisplayBytesForCaretAndUnderline)
	{
		struct SCase
		{
			const char *m_pOriginal;
			size_t m_Start;
			size_t m_End;
			const char *m_pDisplay;
			const char *m_pPrefix;
			const char *m_pCaretPrefix;
			bool m_Hidden;
		};
		const SCase aCases[] = {
			{"甲乙尾", 0, 3, "输入乙尾", "", "输", false},
			{"甲DYL尾", 3, 6, "甲输入尾", "甲", "甲输", false},
			{"头前DYL", 6, 9, "头前输入", "头前", "头前输", false},
			{"甲DYL尾", 3, 6, "*输入*", "*", "*输", true},
		};
		for(const auto &Case : aCases)
		{
			SCOPED_TRACE(Case.m_pDisplay);
			BeginFrame();
			Focus(m_Search);
			m_Search.Set(Case.m_pOriginal);
			m_Search.SetHidden(Case.m_Hidden);
			m_Search.SetCursorOffset(Case.m_End);
			m_Search.SetSelection(Case.m_Start, Case.m_End);
			m_Input.m_Composing = true;
			m_Input.m_CompositionText = "输入";
			m_Input.m_CompositionCursor = 3;
			const int Start = str_length(Case.m_pPrefix);
			DrawAndCheckComposition(Case.m_pDisplay, Start, Start + str_length("输入"), str_length(Case.m_pCaretPrefix));
			EXPECT_STREQ(m_Search.GetString(), Case.m_pOriginal);
			m_Input.m_Composing = false;
		}
	}

	TEST_F(QmImeMenuInput, CompositionReplacingANewlineUsesTheResultingMultilineLayout)
	{
		BeginFrame();
		Focus(m_Search, ui_widget::EInputFieldMode::MULTILINE);
		m_Search.Set("first\n甲 DYL\nZ");
		m_Search.SetCursorOffset(10);
		m_Search.SetSelection(10, 14);
		m_Input.m_Composing = true;
		m_Input.m_CompositionText = "输入";
		m_Input.m_CompositionCursor = 3;
		const int Start = str_length("first\n甲 ");
		const auto Box = DrawAndCheckComposition("first\n甲 输入Z", Start, Start + str_length("输入"), Start + str_length("输"), m_Rect.w, 2.0f);
		EXPECT_EQ(Box.m_LineCount, 2);
		EXPECT_GT(m_Search.GetCaretPosition().y, Box.m_Y);
		EXPECT_STREQ(m_Search.GetString(), "first\n甲 DYL\nZ");
	}

	TEST_F(QmImeMenuInput, CompositionAtLineBoundariesUnderlinesTheNewTextAndKeepsCaretOnItsLine)
	{
		BeginFrame();
		Focus(m_Search, ui_widget::EInputFieldMode::MULTILINE);
		m_Search.Set("first\nDYL\nZ");
		m_Search.SetCursorOffset(6);
		m_Search.SetSelection(6, 9);
		m_Input.m_Composing = true;
		m_Input.m_CompositionText = "输入";
		m_Input.m_CompositionCursor = 6;
		const int Start = str_length("first\n");
		const int End = Start + str_length("输入");
		const auto Box = DrawAndCheckComposition("first\n输入\nZ", Start, End, End, m_Rect.w, 2.0f);
		EXPECT_EQ(Box.m_LineCount, 3);
		const auto *pUnderline = CompositionUnderline();
		ASSERT_NE(pUnderline, nullptr);
		EXPECT_LT(m_Search.GetCaretPosition().y, pUnderline->m_Y);
	}

	TEST_F(QmImeMenuInput, CandidateOnlyCompositionKeepsSelectionHiddenAndSuppressesPlaceholder)
	{
		BeginFrame();
		Focus(m_Search);
		m_Search.Set("DYL");
		m_Search.SelectAll();
		m_Search.SetEmptyText("Search for settings");
		m_Input.m_Composing = true;
		m_Input.m_CompositionText = "sd";
		EXPECT_FLOAT_EQ(DrawLine().m_W, DrawReference("sd").m_LongestLineWidth);

		m_Input.m_Composing = false;
		m_Input.m_CandidateCount = 3;
		ASSERT_TRUE(m_Input.HasComposition());
		EXPECT_FLOAT_EQ(DrawLine().m_W, 0.0f);
		EXPECT_EQ(CompositionUnderline(), nullptr);
		EXPECT_STREQ(m_Search.GetString(), "DYL");
		EXPECT_EQ(m_Search.GetSelectionLength(), 3u);
		m_Search.Set("");
		EXPECT_FLOAT_EQ(DrawLine().m_W, 0.0f);
	}

	TEST_F(QmImeMenuInput, ImeCommitReplacesTheOriginalSelectedBytes)
	{
		BeginFrame();
		Focus(m_Search);
		m_Search.Set("甲DYL尾");
		m_Search.SetCursorOffset(3);
		m_Search.SetSelection(3, 6);
		m_Input.m_Composing = true;
		m_Input.m_CompositionText = "sd";
		EXPECT_FLOAT_EQ(DrawLine().m_W, DrawReference("甲sd尾").m_LongestLineWidth);
		Key(KEY_RETURN);
		EXPECT_STREQ(m_Search.GetString(), "甲DYL尾");

		m_Input.m_Composing = false;
		Text("猫");
		EXPECT_STREQ(m_Search.GetString(), "甲猫尾");
		EXPECT_EQ(m_Search.GetCursorOffset(), 6u);
		EXPECT_FALSE(m_Search.HasSelection());
	}

	TEST_F(QmImeMenuInput, CancelledCompositionRestoresTheOriginalTextAndSelection)
	{
		BeginFrame();
		Focus(m_Search);
		m_Search.Set("甲DYL尾");
		m_Search.SetCursorOffset(6);
		m_Search.SetSelection(3, 6);
		m_Input.m_Composing = true;
		m_Input.m_CompositionText = "sd";
		EXPECT_FLOAT_EQ(DrawLine().m_W, DrawReference("甲sd尾").m_LongestLineWidth);

		// 模拟输入法消费 Esc 后结束组合，没有提交文字。
		m_Input.m_Composing = false;
		Text("");
		EXPECT_FLOAT_EQ(DrawLine().m_W, DrawReference("甲DYL尾").m_LongestLineWidth);
		EXPECT_EQ(CompositionUnderline(), nullptr);
		EXPECT_STREQ(m_Search.GetString(), "甲DYL尾");
		EXPECT_EQ(m_Search.GetCursorOffset(), 6u);
		EXPECT_EQ(m_Search.GetSelectionStart(), 3u);
		EXPECT_EQ(m_Search.GetSelectionEnd(), 6u);
	}

	TEST_F(QmImeMenuInput, SearchHotkeyFocusesAndSelectsAll)
	{
		m_Search.Set("font search");
		BeginFrame();
		m_Input.m_Modifier = true;
		Key(KEY_F);
		Draw(m_Search, ui_widget::EInputFieldMode::SEARCH, true);
		EXPECT_EQ(CLineInput::GetActiveInput(), &m_Search);
		EXPECT_EQ(m_Search.GetSelectionLength(), m_Search.GetLength());
	}

	TEST_F(QmImeMenuInput, MovingFromAButtonAndClickingSearchKeepsTheNewFocus)
	{
		CButtonContainer ButtonId;
		const CUIRect Button{m_Rect.x, m_Rect.y + m_Rect.h, m_Rect.w, m_Rect.h};
		MoveMouse(Button.Center());
		BeginFrame();
		Draw(m_Search);
		m_Ui.DoButtonLogic(&ButtonId, 0, &Button, BUTTONFLAG_LEFT);

		MoveMouse(m_Rect.Center());
		m_Input.m_HeldKey = KEY_MOUSE_1;
		BeginFrame();
		ASSERT_EQ(m_Ui.HotItem(), &ButtonId);
		Draw(m_Search);
		m_Ui.DoButtonLogic(&ButtonId, 0, &Button, BUTTONFLAG_LEFT);
		EXPECT_EQ(m_Ui.ActiveItem(), &m_Search);
		ASSERT_TRUE(m_Search.IsActive());
		m_Session.UpdateFocus(m_Input, CLineInput::GetActiveInput());
		Text("skin");

		m_Input.m_HeldKey = 0;
		BeginFrame();
		Draw(m_Search);
		EXPECT_TRUE(m_Search.IsActive());
		EXPECT_STREQ(m_Search.GetString(), "skin");
	}

	TEST_F(QmImeMenuInput, ClearingSearchOnceKeepsItReadyForTyping)
	{
		m_Search.Set("old skin");
		MoveMouse(m_Rect.Center());
		BeginFrame();
		Focus(m_Search);
		m_Session.UpdateFocus(m_Input, CLineInput::GetActiveInput());

		const auto Layout = ui_widget::ResolveInputFieldLayout(m_Rect, true, true, 1.0f, 0.0f, 12.0f);
		MoveMouse(Layout.m_ClearRect.Center());
		m_Input.m_HeldKey = KEY_MOUSE_1;
		BeginFrame();
		Draw(m_Search);
		m_Session.UpdateFocus(m_Input, CLineInput::GetActiveInput());

		m_Input.m_HeldKey = 0;
		BeginFrame();
		EXPECT_TRUE(Draw(m_Search).m_Cleared);
		EXPECT_TRUE(m_Search.IsEmpty());
		ASSERT_TRUE(m_Search.IsActive());
		m_Session.UpdateFocus(m_Input, CLineInput::GetActiveInput());
		Text("new skin");
		EXPECT_STREQ(m_Search.GetString(), "new skin");
	}

	TEST_F(QmImeMenuInput, SearchHotkeyLeavesFocusOnTheVisibleInputWhenSearchIsClipped)
	{
		BeginFrame();
		Focus(m_Exclude);
		m_Input.m_Modifier = true;
		Key(KEY_F);
		const CUIRect Clip{m_Rect.x, m_Rect.y + m_Rect.h, m_Rect.w, m_Rect.h};
		m_Ui.ClipEnable(&Clip);
		Draw(m_Search, ui_widget::EInputFieldMode::SEARCH, true);
		m_Ui.ClipDisable();
		Draw(m_Exclude);
		EXPECT_EQ(CLineInput::GetActiveInput(), &m_Exclude);
		Text("visible");
		EXPECT_STREQ(m_Exclude.GetString(), "visible");
	}

	TEST_F(QmImeMenuInput, LiveSearchCanKeepEditingAfterEnter)
	{
		BeginFrame();
		Focus(m_Search);
		Text("skin");
		Key(KEY_RETURN);
		Draw(m_Search, ui_widget::EInputFieldMode::SEARCH, false, false);
		ASSERT_TRUE(m_Search.IsActive());
		BeginFrame();
		Text(" name");
		EXPECT_STREQ(m_Search.GetString(), "skin name");
	}

	TEST_F(QmImeMenuInput, CandidateOnlyCompositionKeepsConfirmationInIme)
	{
		BeginFrame();
		Focus(m_Search);
		m_Input.m_CandidateCount = 5;
		ASSERT_EQ(m_Input.GetCompositionLength(), 0);
		Key(KEY_RETURN);
		const auto Result = Draw(m_Search);
		EXPECT_TRUE(m_Search.IsActive());
		EXPECT_FALSE(Result.m_Submitted);
		EXPECT_FALSE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
	}

	TEST_F(QmImeMenuInput, RoutedEnterSubmitsOnceWithoutRawKeyState)
	{
		BeginFrame();
		Focus(m_Search);
		Text("筛选");
		Key(KEY_RETURN, false);
		const auto Result = Draw(m_Search);
		EXPECT_TRUE(Result.m_Submitted);
		EXPECT_TRUE(Result.m_Deactivated);
		EXPECT_TRUE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
		EXPECT_FALSE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
		BeginFrame();
		EXPECT_FALSE(Draw(m_Search).m_Submitted);
		EXPECT_FALSE(m_Search.IsActive());
	}

	TEST_F(QmImeMenuInput, SwitchingSearchAndExcludeRestartsSessionAndRoutesTextToNewOwner)
	{
		BeginFrame();
		Focus(m_Search);
		m_Session.UpdateFocus(m_Input, CLineInput::GetActiveInput());
		Text("搜索");
		m_Input.m_Composing = true;
		m_Input.m_CandidateCount = 3;
		Focus(m_Exclude);
		m_Session.UpdateFocus(m_Input, CLineInput::GetActiveInput());
		EXPECT_EQ(m_Input.m_TextInputStarts, 2);
		EXPECT_EQ(m_Input.m_TextInputStops, 1);
		EXPECT_FALSE(m_Input.HasComposition());
		Text("排除");
		EXPECT_STREQ(m_Search.GetString(), "搜索");
		EXPECT_STREQ(m_Exclude.GetString(), "排除");
	}

	TEST_F(QmImeMenuInput, UnrenderedPageReleasesSessionAndReopeningAcceptsText)
	{
		BeginFrame();
		Focus(m_Search);
		m_Session.UpdateFocus(m_Input, CLineInput::GetActiveInput());
		ASSERT_TRUE(CLineInput::ValidateActiveInputRenderedThisFrame());
		BeginFrame();
		EXPECT_FALSE(CLineInput::ValidateActiveInputRenderedThisFrame());
		m_Session.UpdateFocus(m_Input, CLineInput::GetActiveInput());
		EXPECT_EQ(m_Input.m_TextInputStops, 1);
		BeginFrame();
		Focus(m_Search);
		m_Session.UpdateFocus(m_Input, CLineInput::GetActiveInput());
		Text("重新输入");
		EXPECT_STREQ(m_Search.GetString(), "重新输入");
		EXPECT_EQ(m_Input.m_TextInputStarts, 2);
	}

	TEST_F(QmImeMenuInput, FullyClippedFieldReleasesFocusAndStopsRoutingText)
	{
		for(const auto Mode : {ui_widget::EInputFieldMode::SEARCH, ui_widget::EInputFieldMode::MULTILINE})
		{
			SCOPED_TRACE(static_cast<int>(Mode));
			BeginFrame();
			m_Search.Clear();
			Focus(m_Search, Mode);
			m_Session.UpdateFocus(m_Input, CLineInput::GetActiveInput());
			Text("Keep");
			m_Input.m_Composing = true;
			m_Input.m_CandidateCount = 3;
			const int StopsBeforeClipping = m_Input.m_TextInputStops;

			BeginFrame();
			const CUIRect PartialClip{m_Rect.x, m_Rect.y + m_Rect.h / 2.0f, m_Rect.w, m_Rect.h};
			m_Ui.ClipEnable(&PartialClip);
			Draw(m_Search, Mode);
			m_Ui.ClipDisable();
			EXPECT_TRUE(m_Search.IsActive());

			BeginFrame();
			const CUIRect FullClip{m_Rect.x, m_Rect.y + m_Rect.h, m_Rect.w, m_Rect.h};
			m_Ui.ClipEnable(&FullClip);
			m_Ui.BeginPreLayoutInput();
			EXPECT_TRUE(Draw(m_Search, Mode).m_Deactivated);
			m_Ui.EndPreLayoutInput();
			m_Ui.ClipDisable();
			m_Session.UpdateFocus(m_Input, CLineInput::GetActiveInput());
			EXPECT_EQ(m_Input.m_TextInputStops, StopsBeforeClipping + 1);
			EXPECT_FALSE(m_Input.HasComposition());
			EXPECT_EQ(CLineInput::GetActiveInput(), nullptr);

			BeginFrame();
			Draw(m_Search, Mode);
			Text(" hidden");
			EXPECT_FALSE(m_Search.IsActive());
			EXPECT_STREQ(m_Search.GetString(), "Keep");
		}
	}

	TEST_F(QmImeMenuInput, ClickingFocusedFieldCancelsCompositionOnceAndKeepsEditing)
	{
		for(const auto Mode : {ui_widget::EInputFieldMode::SEARCH, ui_widget::EInputFieldMode::MULTILINE})
		{
			SCOPED_TRACE(static_cast<int>(Mode));
			BeginFrame();
			m_Search.Clear();
			Focus(m_Search, Mode);
			m_Session.UpdateFocus(m_Input, CLineInput::GetActiveInput());
			const int StartsBeforeClick = m_Input.m_TextInputStarts;
			const int StopsBeforeClick = m_Input.m_TextInputStops;
			m_Input.m_Composing = true;
			m_Input.m_CandidateCount = 3;
			const vec2 Position(m_Rect.x + m_Rect.w * 0.5f, m_Rect.y + m_Rect.h * 0.5f);
			const vec2 Pixels = Position * vec2(m_Graphics.WindowWidth(), m_Graphics.WindowHeight()) / m_Ui.Screen()->Size();
			const vec2 Delta = Pixels - m_Ui.UpdatedMousePos();
			m_Ui.OnCursorMove(Delta.x, Delta.y);
			m_Input.m_HeldKey = KEY_MOUSE_1;
			BeginFrame();
			Draw(m_Search, Mode);
			EXPECT_FALSE(m_Input.HasComposition());
			EXPECT_TRUE(m_Search.IsActive());
			EXPECT_EQ(m_Input.m_TextInputStops, StopsBeforeClick + 1);
			EXPECT_EQ(m_Input.m_TextInputStarts, StartsBeforeClick + 1);
			BeginFrame();
			Draw(m_Search, Mode);
			EXPECT_EQ(m_Input.m_TextInputStops, StopsBeforeClick + 1);
			EXPECT_EQ(m_Input.m_TextInputStarts, StartsBeforeClick + 1);
			m_Input.m_HeldKey = 0;
			BeginFrame();
			Draw(m_Search, Mode);
			Text("恢复");
			EXPECT_STREQ(m_Search.GetString(), "恢复");
		}
	}

	TEST_F(QmImeMenuInput, MultilineEnterInsertsNewlineWithoutSubmitting)
	{
		BeginFrame();
		Focus(m_Search, ui_widget::EInputFieldMode::MULTILINE);
		Text("第一行");
		Key(KEY_RETURN);
		const auto Result = Draw(m_Search, ui_widget::EInputFieldMode::MULTILINE);
		EXPECT_TRUE(m_Search.IsActive());
		EXPECT_FALSE(Result.m_Submitted);
		EXPECT_STREQ(m_Search.GetString(), "第一行\n");
	}

	TEST_F(QmImeMenuInput, ValueSelectorIgnoresImeConsumedEnterAndAcceptsNextRoutedEnter)
	{
		int Id = 0;
		SValueSelectorProperties Props;
		Props.m_UseScroll = false;
		auto DrawValue = [&] { return m_Ui.DoValueSelectorWithState(&Id, &m_Rect, "", 12, 0, 100, Props); };
		const vec2 Position(m_Rect.x + m_Rect.w * 0.5f, m_Rect.y + m_Rect.h * 0.5f);
		const vec2 Pixels = Position * vec2(m_Graphics.WindowWidth(), m_Graphics.WindowHeight()) / m_Ui.Screen()->Size();
		const vec2 Delta = Pixels - m_Ui.UpdatedMousePos();
		m_Ui.OnCursorMove(Delta.x, Delta.y);
		BeginFrame();
		DrawValue();
		m_Input.m_HeldKey = KEY_MOUSE_1;
		BeginFrame();
		DrawValue();
		m_Input.m_HeldKey = 0;
		BeginFrame();
		DrawValue();
		CLineInput *pValueInput = CLineInput::GetActiveInput();
		ASSERT_NE(pValueInput, nullptr);
		m_Input.m_Composing = true;
		Key(KEY_RETURN);
		m_Input.m_Composing = false;
		Text("34");
		EXPECT_EQ(DrawValue().m_Value, 12);
		EXPECT_EQ(CLineInput::GetActiveInput(), pValueInput);
		BeginFrame();
		Key(KEY_RETURN, false);
		EXPECT_EQ(DrawValue().m_Value, 34);
		EXPECT_EQ(CLineInput::GetActiveInput(), nullptr);
		EXPECT_FALSE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
	}
}
