// 菜单搜索框使用的真实 InputField、焦点会话和文本路由协作。
#include <engine/keys.h>

#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/qm_ime_manager.h>

#include <test/support/qm_real_ui_fixture.h>
#include <test/support/qm_ui_test_input.h>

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
			Options.m_FontSize = 12.0f;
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

		float TextWidth(const char *pText) const
		{
			return m_Ui.TextRender()->TextWidth(INPUT_FONT_SIZE, pText);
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
			const auto Box = DrawLine();
			EXPECT_FLOAT_EQ(Box.m_W, TextWidth("sd"));
			EXPECT_NEAR(m_Search.GetCaretPosition().x, m_Rect.x + TextWidth("s"), m_Ui.PixelSize());
			const auto *pUnderline = CompositionUnderline();
			ASSERT_NE(pUnderline, nullptr);
			EXPECT_NEAR(pUnderline->m_X, m_Rect.x, m_Ui.PixelSize());
			EXPECT_NEAR(pUnderline->m_Width, TextWidth("sd"), m_Ui.PixelSize());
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
			const auto Box = DrawLine();
			EXPECT_FLOAT_EQ(Box.m_W, TextWidth(Case.m_pDisplay));
			EXPECT_NEAR(m_Search.GetCaretPosition().x, m_Rect.x + TextWidth(Case.m_pCaretPrefix), m_Ui.PixelSize());
			const auto *pUnderline = CompositionUnderline();
			ASSERT_NE(pUnderline, nullptr);
			EXPECT_NEAR(pUnderline->m_X, m_Rect.x + TextWidth(Case.m_pPrefix), m_Ui.PixelSize());
			EXPECT_NEAR(pUnderline->m_Width, TextWidth("输入"), m_Ui.PixelSize());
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
		const auto Box = DrawLine(m_Rect.w, 2.0f);
		EXPECT_EQ(Box.m_LineCount, 2);
		EXPECT_FLOAT_EQ(Box.m_W, TextWidth("甲 输入Z"));
		EXPECT_GT(m_Search.GetCaretPosition().y, Box.m_Y);
		EXPECT_NEAR(m_Search.GetCaretPosition().x, m_Rect.x + TextWidth("甲 输"), m_Ui.PixelSize());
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
		const auto Box = DrawLine(m_Rect.w, 2.0f);
		EXPECT_EQ(Box.m_LineCount, 3);
		const auto *pUnderline = CompositionUnderline();
		ASSERT_NE(pUnderline, nullptr);
		EXPECT_NEAR(pUnderline->m_X, m_Rect.x, m_Ui.PixelSize());
		EXPECT_NEAR(pUnderline->m_Width, TextWidth("输入"), m_Ui.PixelSize());
		EXPECT_NEAR(m_Search.GetCaretPosition().x, m_Rect.x + TextWidth("输入"), m_Ui.PixelSize());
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
		EXPECT_FLOAT_EQ(DrawLine().m_W, TextWidth("sd"));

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
		EXPECT_FLOAT_EQ(DrawLine().m_W, TextWidth("甲sd尾"));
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
		EXPECT_FLOAT_EQ(DrawLine().m_W, TextWidth("甲sd尾"));

		// 模拟输入法消费 Esc 后结束组合，没有提交文字。
		m_Input.m_Composing = false;
		Text("");
		EXPECT_FLOAT_EQ(DrawLine().m_W, TextWidth("甲DYL尾"));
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

	TEST_F(QmImeMenuInput, ConfirmingClearKeepsTheSearchReadyForTyping)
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
		EXPECT_FALSE(Draw(m_Search).m_Cleared);
		EXPECT_STREQ(m_Search.GetString(), "old skin");
		m_Input.m_HeldKey = KEY_MOUSE_1;
		BeginFrame();
		Draw(m_Search);
		m_Input.m_HeldKey = 0;
		BeginFrame();
		EXPECT_TRUE(Draw(m_Search).m_Cleared);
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
