// 真实 UI、lineinput 与文字引擎的事件/绘制协作；不模拟完整客户端或编辑器。
#include <engine/keys.h>

#include <game/client/QmUi/UiForms.h>
#include <game/client/qm_ime_manager.h>
#include <game/editor/editor_server_settings_completion.h>

#include <test/support/qm_real_ui_fixture.h>
#include <test/support/qm_ui_test_client.h>
#include <test/support/qm_ui_test_input.h>

#include <string>
#include <vector>

namespace
{
	class QmEditorTextInput : public qm_ui_test::CRealUiFixture
	{
	protected:
		class CEditorInput : public qm_ui_test::CTestInput
		{
		public:
			const char *GetCandidate(int Index) const override { return Index == 0 ? "地" : "第"; }
			int GetCandidateSelectedIndex() const override { return 1; }
		};

		CEditorInput m_Input;
		qm_ui_test::CTestUiClient m_Client;
		CLineInputNumber m_Number;
		CLineInputBuffered<256> m_First;
		CLineInputBuffered<256> m_Second;
		CLineInputBuffered<8> m_Small;
		CLineInputBuffered<16> m_ClipboardField;
		std::vector<std::string> m_vClipboardLines;
		CUIRect m_Rect{10.0f, 10.0f, 160.0f, 20.0f};

		IInput *UiInput() override { return &m_Input; }
		IClient *UiClient() override { return &m_Client; }

		bool Draw(CLineInput &Field)
		{
			return m_Ui.DoEditBox(&Field, &m_Rect, 12.0f);
		}

		bool Draw(CLineInput &Field, bool ReleaseOnEnter)
		{
			CUi::SEditBoxRenderOptions Options;
			Options.m_ReleaseFocusOnEnter = ReleaseOnEnter;
			return m_Ui.DoEditBox(&Field, &m_Rect, 12.0f, IGraphics::CORNER_ALL, {}, TEXTALIGN_ML, Options);
		}

		void Focus(CLineInput &Field)
		{
			// 直接使用公开焦点入口，不伪造鼠标命中或编辑算法。
			m_Ui.SetActiveItem(&Field);
			Draw(Field);
			ASSERT_EQ(CLineInput::GetActiveInput(), &Field);
		}

		bool Text(const char *pText)
		{
			IInput::CEvent Event{};
			Event.m_Flags = IInput::FLAG_TEXT;
			str_copy(Event.m_aText, pText);
			return m_Ui.OnInput(Event);
		}

		void RecordClipboardLines(CLineInput &Field)
		{
			// 回调仅保存生产接口给出的文本，不复制分行或容量裁剪逻辑。
			Field.SetClipboardLineCallback([this](const char *pLine) { m_vClipboardLines.emplace_back(pLine); });
		}

		bool Paste(CLineInput &Field, const std::string &Text)
		{
			m_Input.m_Clipboard = Text;
			m_Input.m_Modifier = true;
			const bool Handled = Key(KEY_V);
			m_Input.m_Modifier = false;
			Draw(Field, false);
			return Handled;
		}

		bool Key(int KeyCode, bool RawPress = false)
		{
			m_Input.m_RawPressedKey = RawPress ? KeyCode : 0;
			IInput::CEvent Event{};
			Event.m_Flags = IInput::FLAG_PRESS;
			Event.m_Key = KeyCode;
			return m_Ui.OnInput(Event);
		}
	};

	TEST_F(QmEditorTextInput, RetainedEnterKeepsNumberAndCallerHotkey)
	{
		m_Number.SetInteger(1);
		Focus(m_Number);
		m_Number.SelectAll();
		ASSERT_TRUE(Text("123"));
		EXPECT_TRUE(Draw(m_Number, false));
		EXPECT_EQ(m_Number.GetInteger(), 123);
		ASSERT_TRUE(Key(KEY_RETURN));
		Draw(m_Number, false);
		EXPECT_TRUE(m_Number.IsActive());
		EXPECT_EQ(m_Number.GetInteger(), 123);
		EXPECT_TRUE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
		EXPECT_FALSE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
	}

	TEST(QmCuiTooltipHost, UnboundUiIgnoresTooltipRequests)
	{
		CUi Ui;
		const CUIRect Rect{10.0f, 10.0f, 120.0f, 20.0f};
		Ui.SetCardLabelHintsEnabled(true);
		EXPECT_EQ(Ui.QmTooltips(), nullptr);
		Ui.DoButtonTooltip(&Ui, &Rect, "hint");
		Ui.DoConfigTooltip(&Ui, &Rect, &Rect);
		Ui.DoTooltip(&Ui, &Rect, "hint");
		Ui.DoSmallTooltip(&Ui, &Rect, "hint");
		EXPECT_STREQ(Ui.PrepareCardLabel(&Rect, "Label (hint)", false), "Label (hint)");
	}

	TEST_F(QmEditorTextInput, RetainedEnterKeepsCommandTextAndCallerHotkey)
	{
		Focus(m_First);
		ASSERT_TRUE(Text("sv_name 测试"));
		EXPECT_TRUE(Draw(m_First, false));
		EXPECT_STREQ(m_First.GetString(), "sv_name 测试");
		ASSERT_TRUE(Key(KEY_RETURN));
		Draw(m_First, false);
		EXPECT_TRUE(m_First.IsActive());
		EXPECT_STREQ(m_First.GetString(), "sv_name 测试");
		EXPECT_TRUE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
		EXPECT_FALSE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
	}

	TEST_F(QmEditorTextInput, DefaultEnterReleasesActiveFieldAndPreservesOuterConfirmation)
	{
		for(int KeyCode : {KEY_RETURN, KEY_KP_ENTER})
		{
			SCOPED_TRACE(KeyCode);
			Focus(m_First);
			ASSERT_TRUE(Key(KeyCode, true));
			Draw(m_First);
			EXPECT_FALSE(m_First.IsActive());
			EXPECT_EQ(CLineInput::GetActiveInput(), nullptr);
			EXPECT_TRUE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
			EXPECT_FALSE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
			m_Input.Clear();
			Focus(m_Second);
			Draw(m_Second);
			EXPECT_TRUE(m_Second.IsActive());
			m_Ui.ReleaseActiveTextInput(&m_Second);
		}
	}

	TEST_F(QmEditorTextInput, InactiveFieldDoesNotStealEnterFromRetainedActiveField)
	{
		Focus(m_First);
		ASSERT_TRUE(Key(KEY_RETURN));
		Draw(m_Second);
		EXPECT_TRUE(m_First.IsActive());
		Draw(m_First, false);
		EXPECT_TRUE(m_First.IsActive());
		EXPECT_TRUE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
		EXPECT_FALSE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
	}

	TEST_F(QmEditorTextInput, InactiveFieldDoesNotConsumeDefaultActiveFieldSubmit)
	{
		Focus(m_First);
		ASSERT_TRUE(Key(KEY_RETURN));
		Draw(m_Second);
		EXPECT_TRUE(m_First.IsActive());
		Draw(m_First);
		EXPECT_FALSE(m_First.IsActive());
		EXPECT_TRUE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
		EXPECT_FALSE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
	}

	TEST_F(QmEditorTextInput, SaveFilenamePublishesCandidatesAtTheCaretBeforeCommit)
	{
		m_Rect = {80.0f, m_Ui.Screen()->h - 120.0f, 300.0f, 15.0f};
		m_Ui.MapScreen();
		Focus(m_First);
		ASSERT_TRUE(Text("map"));
		m_Input.m_Composing = true;
		m_Input.m_CompositionText = "di";
		m_Input.m_CompositionCursor = 2;
		m_Input.m_CandidateCount = 2;
		m_Ui.DoEditBox(&m_First, &m_Rect, 10.0f);
		const int Starts = m_Input.m_TextInputStarts;
		const auto Frame = QmImePrepareEditorFrame(m_Input, true, 1);
		ASSERT_EQ(Frame.m_Action, EQmImeCandidateRenderAction::POPUP);
		ASSERT_EQ(Frame.m_pOwner, &m_First);
		ASSERT_TRUE(Frame.m_State.has_value());
		EXPECT_TRUE(QmImeHasPopupContent(*Frame.m_State));
		EXPECT_EQ(Frame.m_State->m_vCandidates, (std::vector<std::string>{"地", "第"}));
		EXPECT_EQ(Frame.m_State->m_SelectedIndex, 1);
		EXPECT_EQ(Frame.m_State->m_Composition, "di");
		EXPECT_GT(Frame.m_State->m_AnchorScreen.x, 0.0f);
		EXPECT_GT(Frame.m_State->m_AnchorScreen.y, m_Ui.Graphics()->ScreenHeight() * 0.5f);
		EXPECT_GT(Frame.m_State->m_LineHeightScreen, 0.0f);
		EXPECT_STREQ(m_First.GetString(), "map");
		EXPECT_EQ(m_Input.m_TextInputStarts, Starts);
		EXPECT_TRUE(m_First.IsActive());

		m_Input.m_Composing = false;
		m_Input.m_CandidateCount = 0;
		ASSERT_TRUE(Text("第"));
		Draw(m_First);
		const auto Committed = QmImePrepareEditorFrame(m_Input, true, 1);
		ASSERT_TRUE(Committed.m_State.has_value());
		EXPECT_FALSE(QmImeHasPopupContent(*Committed.m_State));
		EXPECT_STREQ(m_First.GetString(), "map第");
	}

	TEST_F(QmEditorTextInput, SwitchingFieldsAndClosingTheDialogRetiresEditorCandidates)
	{
		Focus(m_First);
		m_Input.m_CandidateCount = 2;
		Draw(m_First);
		const auto First = QmImePrepareEditorFrame(m_Input, true, 1);
		ASSERT_TRUE(First.m_State.has_value());
		ASSERT_TRUE(QmImeHasPopupContent(*First.m_State));
		Focus(m_Second);
		const auto Second = QmImePrepareEditorFrame(m_Input, true, 1);
		EXPECT_EQ(Second.m_pOwner, &m_Second);
		ASSERT_TRUE(Second.m_State.has_value());
		EXPECT_FALSE(QmImeHasPopupContent(*Second.m_State));

		// 关闭后下一帧不再绘制输入框，即使设备仍有候选也不能继续显示。
		m_Input.m_CandidateCount = 2;
		const auto Closed = QmImePrepareEditorFrame(m_Input, true, 1);
		EXPECT_EQ(Closed.m_pOwner, nullptr);
		EXPECT_EQ(Closed.m_Action, EQmImeCandidateRenderAction::VALIDATE_ONLY);
		EXPECT_FALSE(Closed.m_State.has_value());
		EXPECT_FALSE(m_Second.IsActive());
	}

	TEST_F(QmEditorTextInput, ClosingAfterTheFilenameWasDrawnDiscardsItsCandidatesImmediately)
	{
		Focus(m_First);
		m_Input.m_Composing = true;
		m_Input.m_CandidateCount = 2;
		Draw(m_First);
		m_Ui.ReleaseActiveTextInput(&m_First);
		const auto Closed = QmImePrepareEditorFrame(m_Input, true, 1);
		EXPECT_EQ(Closed.m_Action, EQmImeCandidateRenderAction::VALIDATE_ONLY);
		EXPECT_FALSE(Closed.m_State.has_value());
		EXPECT_FALSE(m_Input.HasComposition());

		Focus(m_First);
		const auto Reopened = QmImePrepareEditorFrame(m_Input, true, 1);
		ASSERT_TRUE(Reopened.m_State.has_value());
		EXPECT_FALSE(QmImeHasPopupContent(*Reopened.m_State));
	}

	TEST_F(QmEditorTextInput, EditorRespectsLegacyAndNativeCandidateModes)
	{
		Focus(m_First);
		m_Input.m_CandidateCount = 2;
		Draw(m_First);
		const auto Legacy = QmImePrepareEditorFrame(m_Input, true, 0);
		EXPECT_EQ(Legacy.m_Action, EQmImeCandidateRenderAction::LEGACY);
		EXPECT_FALSE(Legacy.m_State.has_value());
		Draw(m_First);
		const auto Native = QmImePrepareEditorFrame(m_Input, false, 1);
		EXPECT_EQ(Native.m_Action, EQmImeCandidateRenderAction::VALIDATE_ONLY);
		EXPECT_FALSE(Native.m_State.has_value());
		EXPECT_TRUE(m_First.IsActive());
		EXPECT_EQ(m_Input.m_CandidateCount, 2);
	}

	TEST_F(QmEditorTextInput, ImeConsumedEnterDoesNotReleaseDespiteRawKeyPress)
	{
		Focus(m_First);
		ASSERT_TRUE(Text("name"));
		Draw(m_First);
		m_Input.m_Composing = true;
		ASSERT_TRUE(Key(KEY_RETURN, true));
		ASSERT_TRUE(m_Input.KeyPress(KEY_RETURN));
		EXPECT_FALSE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
		Draw(m_First);
		EXPECT_TRUE(m_First.IsActive());
		EXPECT_STREQ(m_First.GetString(), "name");
		m_Input.m_Composing = false;
		m_Input.Clear();
		ASSERT_TRUE(Key(KEY_RETURN));
		Draw(m_First);
		EXPECT_FALSE(m_First.IsActive());
	}

	TEST_F(QmEditorTextInput, SwitchingFieldsAndReopeningRoutesTextOnlyToCurrentField)
	{
		Focus(m_First);
		ASSERT_TRUE(Text("123"));
		Draw(m_First, false);
		Focus(m_Second);
		ASSERT_TRUE(Text("command"));
		Draw(m_First, false);
		Draw(m_Second, false);
		EXPECT_FALSE(m_First.IsActive());
		EXPECT_TRUE(m_Second.IsActive());
		EXPECT_STREQ(m_First.GetString(), "123");
		EXPECT_STREQ(m_Second.GetString(), "command");
		m_Ui.ReleaseActiveTextInput(&m_Second);
		EXPECT_FALSE(Text("ignored"));
		EXPECT_STREQ(m_Second.GetString(), "command");
		Focus(m_First);
		ASSERT_TRUE(Text("4"));
		Draw(m_First, false);
		EXPECT_STREQ(m_First.GetString(), "1234");
		EXPECT_STREQ(m_Second.GetString(), "command");
	}

	TEST_F(QmEditorTextInput, EmptyTextCanRetainEnterAndAcceptSubsequentTyping)
	{
		Focus(m_First);
		ASSERT_TRUE(Key(KEY_RETURN));
		Draw(m_First, false);
		EXPECT_TRUE(m_First.IsActive());
		EXPECT_TRUE(m_First.IsEmpty());
		EXPECT_TRUE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
		ASSERT_TRUE(Text("7"));
		EXPECT_TRUE(Draw(m_First, false));
		EXPECT_STREQ(m_First.GetString(), "7");
	}

	TEST_F(QmEditorTextInput, PasteReplacesSelectionWithinBufferAndRetainsCallerEnter)
	{
		Focus(m_Small);
		ASSERT_TRUE(Text("123"));
		Draw(m_Small, false);
		m_Small.SetCursorOffset(2);
		m_Small.SetSelection(1, 2);
		m_Input.m_Clipboard = "AB";
		m_Input.m_Modifier = true;
		ASSERT_TRUE(Key(KEY_V));
		EXPECT_TRUE(Draw(m_Small, false));
		EXPECT_STREQ(m_Small.GetString(), "1AB3");
		m_Small.SelectAll();
		m_Input.m_Clipboard = "abcdefghijk";
		ASSERT_TRUE(Key(KEY_V));
		Draw(m_Small, false);
		EXPECT_STREQ(m_Small.GetString(), "abcdefg");
		EXPECT_EQ(m_Small.GetLength(), 7u);
		EXPECT_LE(m_Small.GetCursorOffset(), m_Small.GetLength());
		m_Input.m_Modifier = false;
		ASSERT_TRUE(Key(KEY_RETURN));
		Draw(m_Small, false);
		EXPECT_TRUE(m_Small.IsActive());
		EXPECT_TRUE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
	}

	TEST_F(QmEditorTextInput, EmptyClipboardKeepsTheSelectedTextAndCursor)
	{
		m_First.Set("abcd");
		Focus(m_First);
		m_First.SetCursorOffset(3);
		m_First.SetSelection(1, 3);
		ASSERT_TRUE(Paste(m_First, ""));
		EXPECT_STREQ(m_First.GetString(), "abcd");
		EXPECT_EQ(m_First.GetCursorOffset(), 3u);
		EXPECT_EQ(m_First.GetSelectionStart(), 1u);
		EXPECT_EQ(m_First.GetSelectionEnd(), 3u);
		EXPECT_TRUE(m_First.IsActive());
	}

	TEST_F(QmEditorTextInput, EmptyClipboardDoesNotCallLineCallbacksAndNextPasteWorks)
	{
		m_First.Set("abcd");
		Focus(m_First);
		m_First.SetCursorOffset(3);
		m_First.SetSelection(1, 3);
		RecordClipboardLines(m_First);
		ASSERT_TRUE(Paste(m_First, ""));
		EXPECT_TRUE(m_vClipboardLines.empty());
		EXPECT_STREQ(m_First.GetString(), "abcd");
		ASSERT_TRUE(Paste(m_First, "X\nnext"));
		EXPECT_EQ(m_vClipboardLines, (std::vector<std::string>{"aXd"}));
		EXPECT_STREQ(m_First.GetString(), "next");
		EXPECT_FALSE(m_First.HasSelection());
		EXPECT_TRUE(m_First.IsActive());
	}

	TEST_F(QmEditorTextInput, MultilinePasteLimitsEveryCallbackAndKeepsLastLine)
	{
		Focus(m_Small);
		RecordClipboardLines(m_Small);
		ASSERT_TRUE(Paste(m_Small, "first\n" + std::string(4096, 'a') + "\n" + std::string(4096, 'b') + "\nlast"));
		EXPECT_EQ(m_vClipboardLines, (std::vector<std::string>{"first", "aaaaaaa", "bbbbbbb"}));
		EXPECT_STREQ(m_Small.GetString(), "last");
		EXPECT_EQ(m_Small.GetCursorOffset(), 4u);
		EXPECT_TRUE(m_Small.IsActive());
	}

	TEST_F(QmEditorTextInput, MultilinePasteAppendsFirstLineBeforeCallback)
	{
		m_First.Set("pre:");
		m_First.SelectNothing();
		Focus(m_First);
		RecordClipboardLines(m_First);
		ASSERT_TRUE(Paste(m_First, "cmd\nsecond\nlast"));
		EXPECT_EQ(m_vClipboardLines, (std::vector<std::string>{"pre:cmd", "second"}));
		EXPECT_STREQ(m_First.GetString(), "last");
	}

	TEST_F(QmEditorTextInput, MultilinePasteReplacesSelectionOnlyInFirstCallback)
	{
		m_First.Set("abcd");
		Focus(m_First);
		m_First.SetCursorOffset(3);
		m_First.SetSelection(1, 3);
		RecordClipboardLines(m_First);
		ASSERT_TRUE(Paste(m_First, "X\nsecond\ntail"));
		EXPECT_EQ(m_vClipboardLines, (std::vector<std::string>{"aXd", "second"}));
		EXPECT_STREQ(m_First.GetString(), "tail");
		EXPECT_EQ(m_First.GetSelectionLength(), 0u);
	}

	TEST_F(QmEditorTextInput, MultilinePastePreservesEmptyCallbacksAndStripsCrLf)
	{
		Focus(m_First);
		RecordClipboardLines(m_First);
		ASSERT_TRUE(Paste(m_First, "\nfirst\r\n\nsecond\r\ntail"));
		EXPECT_EQ(m_vClipboardLines, (std::vector<std::string>{"", "first", "", "second"}));
		EXPECT_STREQ(m_First.GetString(), "tail");
	}

	TEST_F(QmEditorTextInput, TrailingNewlineCallsCompletedLinesAndLeavesEmptyInput)
	{
		Focus(m_First);
		RecordClipboardLines(m_First);
		ASSERT_TRUE(Paste(m_First, "first\nsecond\n"));
		EXPECT_EQ(m_vClipboardLines, (std::vector<std::string>{"first", "second"}));
		EXPECT_TRUE(m_First.IsEmpty());
		EXPECT_EQ(m_First.GetCursorOffset(), 0u);
	}

	TEST_F(QmEditorTextInput, MultilinePasteTruncatesUtf8AtWholeCharactersInCallbacksAndTail)
	{
		struct SCase
		{
			const char *m_pLine;
			const char *m_pExpected;
		};
		const SCase aCases[] = {
			{"中文中文中文中文中文中文", "中文中文中"},
			{"x中文中文中文中文", "x中文中文"},
			{"😀😀😀😀😀", "😀😀😀"},
		};
		Focus(m_ClipboardField);
		RecordClipboardLines(m_ClipboardField);
		for(const auto &Case : aCases)
		{
			SCOPED_TRACE(Case.m_pLine);
			m_ClipboardField.Clear();
			m_vClipboardLines.clear();
			ASSERT_TRUE(Paste(m_ClipboardField, std::string("first\n") + Case.m_pLine + "\n" + Case.m_pLine));
			EXPECT_EQ(m_vClipboardLines, (std::vector<std::string>{"first", Case.m_pExpected}));
			EXPECT_STREQ(m_ClipboardField.GetString(), Case.m_pExpected);
			EXPECT_LE(m_ClipboardField.GetLength(), 15u);
			EXPECT_EQ(m_ClipboardField.GetCursorOffset(), m_ClipboardField.GetLength());
		}
	}

	TEST_F(QmEditorTextInput, EmptyAndSingleLinePasteDoNotCallCallbackAndNextPasteStillWorks)
	{
		m_First.Set("pre:");
		m_First.SelectNothing();
		Focus(m_First);
		RecordClipboardLines(m_First);
		ASSERT_TRUE(Paste(m_First, ""));
		EXPECT_TRUE(m_vClipboardLines.empty());
		EXPECT_STREQ(m_First.GetString(), "pre:");
		ASSERT_TRUE(Paste(m_First, "cmd"));
		EXPECT_TRUE(m_vClipboardLines.empty());
		EXPECT_STREQ(m_First.GetString(), "pre:cmd");
		ASSERT_TRUE(Paste(m_First, "\ntail"));
		EXPECT_EQ(m_vClipboardLines, (std::vector<std::string>{"pre:cmd"}));
		EXPECT_STREQ(m_First.GetString(), "tail");
		ASSERT_TRUE(Paste(m_First, "X\nnext"));
		EXPECT_EQ(m_vClipboardLines, (std::vector<std::string>{"pre:cmd", "tailX"}));
		EXPECT_STREQ(m_First.GetString(), "next");
	}

	TEST_F(QmEditorTextInput, RemovingClipboardCallbackRestoresSingleLinePaste)
	{
		Focus(m_First);
		RecordClipboardLines(m_First);
		ASSERT_TRUE(Paste(m_First, "first\npre:"));
		EXPECT_EQ(m_vClipboardLines, (std::vector<std::string>{"first"}));
		m_First.SetClipboardLineCallback({});
		ASSERT_TRUE(Paste(m_First, "a\nb\nc"));
		EXPECT_EQ(m_vClipboardLines, (std::vector<std::string>{"first"}));
		EXPECT_STREQ(m_First.GetString(), "pre:a b c");
	}

	TEST_F(QmEditorTextInput, InputFieldLeavesFirstEnterForOuterSave)
	{
		IUiContext Ctx;
		Ctx.m_pUi = &m_Ui;
		ui_widget::SInputFieldOptions Options;
		Options.m_Clearable = false;
		for(int KeyCode : {KEY_RETURN, KEY_KP_ENTER})
		{
			SCOPED_TRACE(KeyCode);
			m_Ui.SetActiveItem(&m_First);
			ui_widget::InputField(Ctx, &m_First, m_Rect, Options);
			ASSERT_TRUE(m_First.IsActive());
			ASSERT_TRUE(Text("note"));
			ui_widget::InputField(Ctx, &m_First, m_Rect, Options);
			ASSERT_TRUE(Key(KeyCode, true));
			const auto Result = ui_widget::InputField(Ctx, &m_First, m_Rect, Options);
			EXPECT_TRUE(Result.m_Submitted);
			EXPECT_FALSE(m_First.IsActive());
			EXPECT_STREQ(m_First.GetString(), "note");
			EXPECT_TRUE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
			EXPECT_FALSE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
			m_Input.Clear();
			m_First.Clear();
		}
	}

	TEST_F(QmEditorTextInput, InputFieldDoesNotSubmitCompositionEnter)
	{
		IUiContext Ctx;
		Ctx.m_pUi = &m_Ui;
		ui_widget::SInputFieldOptions Options;
		Options.m_Clearable = false;
		m_Ui.SetActiveItem(&m_First);
		ui_widget::InputField(Ctx, &m_First, m_Rect, Options);
		ASSERT_TRUE(m_First.IsActive());
		m_Input.m_Composing = true;
		ASSERT_TRUE(Key(KEY_RETURN, true));
		const auto Result = ui_widget::InputField(Ctx, &m_First, m_Rect, Options);
		EXPECT_FALSE(Result.m_Submitted);
		EXPECT_TRUE(m_First.IsActive());
		EXPECT_FALSE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
		m_Input.m_Composing = false;
		m_Input.Clear();
		ASSERT_TRUE(Key(KEY_RETURN));
		ui_widget::InputField(Ctx, &m_First, m_Rect, Options);
		EXPECT_FALSE(m_First.IsActive());
		EXPECT_TRUE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
		EXPECT_FALSE(m_Ui.ConsumeHotkey(CUi::HOTKEY_ENTER));
	}
	TEST_F(QmEditorTextInput, MotionKeepsEnglishAndUtf8TextLayoutAndCaretAtEnd)
	{
		g_Config.m_QmUiMotionLevel = 2;
		Focus(m_First);
		for(const char *pText : {"a", "d", " 测试", "中文", "123"})
		{
			SCOPED_TRACE(pText);
			ASSERT_TRUE(Text(pText));
			const std::string Expected = m_First.GetString();
			const auto Measured = m_Ui.TextRender()->TextBoundingBox(12.0f, Expected.c_str());
			for(int Frame = 0; Frame < 3; ++Frame)
			{
				const auto Rendered = m_First.Render(&m_Rect, 12.0f, TEXTALIGN_ML, true, -1.0f, 0.0f);
				EXPECT_STREQ(m_First.GetString(), Expected.c_str());
				EXPECT_NEAR(Rendered.m_W, Measured.m_W, 0.05f);
				EXPECT_EQ(m_First.GetCursorOffset(), Expected.size());
				EXPECT_GE(m_First.GetCaretPosition().x, m_Rect.x);
				EXPECT_LE(m_First.GetCaretPosition().x, m_Rect.x + m_Rect.w);
				EXPECT_GE(m_First.GetCaretPosition().y, m_Rect.y);
				EXPECT_LE(m_First.GetCaretPosition().y, m_Rect.y + m_Rect.h);
			}
		}
	}

	TEST_F(QmEditorTextInput, SingleLineCaretYDoesNotMoveWhenGlyphsGainAscendersOrDescenders)
	{
		Focus(m_First);
		float ExpectedY = 0.0f;
		bool HasExpected = false;
		for(const char *pText : {"ca", "ch", "cg", "123", "测试"})
		{
			SCOPED_TRACE(pText);
			m_First.Set(pText);
			m_First.Render(&m_Rect, 12.0f, TEXTALIGN_ML, true, -1.0f, 0.0f);
			const float CaretY = m_First.GetCaretPosition().y;
			if(!HasExpected)
			{
				ExpectedY = CaretY;
				HasExpected = true;
			}
			else
			{
				// 单行输入按固定字体行高居中：字形上伸/下伸不能改变整行与光标位置。
				EXPECT_NEAR(CaretY, ExpectedY, 0.01f);
			}
		}
	}

	TEST_F(QmEditorTextInput, SettingsCompletionSurvivesModifierReleaseBeforeDraw)
	{
		Focus(m_First);
		CQmEditorSettingsCompletion Completion;
		// 输入泵已处理整批事件，绘制前 Ctrl 和 Space 都已松开。
		m_Input.m_Modifier = false;
		m_Input.m_RawPressedKey = 0;
		IInput::CEvent Event{};
		Event.m_Flags = IInput::FLAG_PRESS;
		Event.m_Key = KEY_LCTRL;
		EXPECT_FALSE(Completion.OnInput(&m_First, m_Input, Event));
		Event.m_Key = KEY_SPACE;
		EXPECT_TRUE(Completion.OnInput(&m_First, m_Input, Event));
		Event.m_Flags = IInput::FLAG_RELEASE;
		Event.m_Key = KEY_LCTRL;
		EXPECT_FALSE(Completion.OnInput(&m_First, m_Input, Event));
		Event.m_Key = KEY_SPACE;
		EXPECT_FALSE(Completion.OnInput(&m_First, m_Input, Event));
		EXPECT_TRUE(Completion.Request(m_First, m_Input, false));
		EXPECT_FALSE(Completion.Request(m_First, m_Input, false));
		EXPECT_STREQ(m_First.GetString(), "");
		EXPECT_EQ(m_First.GetCursorOffset(), 0u);
	}

	TEST_F(QmEditorTextInput, SettingsCompletionDoesNotDeleteCharacterBeforeCursor)
	{
		m_First.Set("sv_test");
		Focus(m_First);
		m_First.SetCursorOffset(3);
		CQmEditorSettingsCompletion Completion;
		m_Input.m_Modifier = true;
		IInput::CEvent Event{};
		Event.m_Flags = IInput::FLAG_PRESS;
		Event.m_Key = KEY_SPACE;
		ASSERT_TRUE(Completion.OnInput(&m_First, m_Input, Event));
		EXPECT_TRUE(Completion.Request(m_First, m_Input, false));
		EXPECT_STREQ(m_First.GetString(), "sv_test");
		EXPECT_EQ(m_First.GetCursorOffset(), 3u);
	}

	TEST_F(QmEditorTextInput, SettingsShortcutCannotStealOtherFieldFocus)
	{
		Focus(m_Second);
		CQmEditorSettingsCompletion Completion;
		m_Input.m_Modifier = true;
		IInput::CEvent Event{};
		Event.m_Flags = IInput::FLAG_PRESS;
		Event.m_Key = KEY_SPACE;
		EXPECT_FALSE(Completion.OnInput(&m_First, m_Input, Event));
		EXPECT_FALSE(Completion.Request(m_First, m_Input, false));
		EXPECT_TRUE(m_Second.IsActive());
		EXPECT_TRUE(Completion.Request(m_First, m_Input, true));
		EXPECT_TRUE(m_First.IsActive());
	}

	TEST_F(QmEditorTextInput, SettingsCompletionDefersDuringImeComposition)
	{
		Focus(m_First);
		CQmEditorSettingsCompletion Completion;
		m_Input.m_Composing = true;
		m_Input.m_Modifier = true;
		IInput::CEvent Event{};
		Event.m_Flags = IInput::FLAG_PRESS;
		Event.m_Key = KEY_SPACE;
		EXPECT_FALSE(Completion.OnInput(&m_First, m_Input, Event));
		EXPECT_FALSE(Completion.Request(m_First, m_Input, false));
		EXPECT_FALSE(Completion.Request(m_First, m_Input, true));
		m_Input.m_Composing = false;
		EXPECT_FALSE(Completion.Request(m_First, m_Input, false));
		EXPECT_TRUE(Completion.Request(m_First, m_Input, true));
	}

	TEST_F(QmEditorTextInput, SettingsCompletionConsumesAssociatedSpaceAfterModifierRelease)
	{
		Focus(m_First);
		CQmEditorSettingsCompletion Completion;
		m_Input.m_Modifier = true;
		IInput::CEvent Event{};
		Event.m_Flags = IInput::FLAG_PRESS;
		Event.m_Key = KEY_SPACE;
		Event.m_InputCount = 1;
		ASSERT_TRUE(Completion.OnInput(&m_First, m_Input, Event));
		m_Input.m_Modifier = false;
		Event.m_Flags = IInput::FLAG_TEXT;
		Event.m_Key = KEY_UNKNOWN;
		str_copy(Event.m_aText, " ");
		EXPECT_TRUE(Completion.OnInput(&m_First, m_Input, Event));
		EXPECT_STREQ(m_First.GetString(), "");
		// 同批第二个文本和之后批次的普通空格仍交由真实输入框处理。
		EXPECT_FALSE(Completion.OnInput(&m_First, m_Input, Event));
		EXPECT_TRUE(m_Ui.OnInput(Event));
		EXPECT_STREQ(m_First.GetString(), " ");
		Event.m_InputCount = 2;
		EXPECT_FALSE(Completion.OnInput(&m_First, m_Input, Event));
		EXPECT_TRUE(m_Ui.OnInput(Event));
		EXPECT_STREQ(m_First.GetString(), "  ");
	}

	TEST_F(QmEditorTextInput, SettingsCompletionDoesNotInferSwallowedSpaceAndAcceptsShiftShortcut)
	{
		Focus(m_First);
		CQmEditorSettingsCompletion Completion;
		IInput::CEvent Event{};
		Event.m_Flags = IInput::FLAG_PRESS;
		for(int KeyCode : {KEY_LCTRL, KEY_LSHIFT})
		{
			Event.m_Key = KeyCode;
			EXPECT_FALSE(Completion.OnInput(&m_First, m_Input, Event));
		}
		EXPECT_FALSE(Completion.Request(m_First, m_Input, false));
		// 新一批收到 Ctrl+Shift+Space 时补全；没有 Space 事件则不猜测。
		m_Input.m_Modifier = true;
		Event.m_Key = KEY_LCTRL;
		EXPECT_FALSE(Completion.OnInput(&m_First, m_Input, Event));
		Event.m_Key = KEY_LSHIFT;
		EXPECT_FALSE(Completion.OnInput(&m_First, m_Input, Event));
		Event.m_Key = KEY_SPACE;
		EXPECT_TRUE(Completion.OnInput(&m_First, m_Input, Event));
		EXPECT_TRUE(Completion.Request(m_First, m_Input, false));
		EXPECT_STREQ(m_First.GetString(), "");
	}

	TEST_F(QmEditorTextInput, SettingsCompletionPendingRequestCannotSurviveFocusLoss)
	{
		Focus(m_First);
		CQmEditorSettingsCompletion Completion;
		m_Input.m_Modifier = true;
		IInput::CEvent Event{};
		Event.m_Flags = IInput::FLAG_PRESS;
		Event.m_Key = KEY_SPACE;
		ASSERT_TRUE(Completion.OnInput(&m_First, m_Input, Event));
		Focus(m_Second);
		EXPECT_FALSE(Completion.Request(m_First, m_Input, false));
		Focus(m_First);
		EXPECT_FALSE(Completion.Request(m_First, m_Input, false));
	}

	TEST_F(QmEditorTextInput, SettingsCompletionOtherDrawnFieldCannotDiscardRequest)
	{
		Focus(m_First);
		CQmEditorSettingsCompletion Completion;
		m_Input.m_Modifier = true;
		IInput::CEvent Event{};
		Event.m_Flags = IInput::FLAG_PRESS;
		Event.m_Key = KEY_SPACE;
		ASSERT_TRUE(Completion.OnInput(&m_First, m_Input, Event));
		EXPECT_FALSE(Completion.Request(m_Second, m_Input, false));
		EXPECT_TRUE(Completion.Request(m_First, m_Input, false));
	}

	TEST_F(QmEditorTextInput, SettingsCompletionRepeatCannotReopenDismissedList)
	{
		Focus(m_First);
		CQmEditorSettingsCompletion Completion;
		m_Input.m_Modifier = true;
		IInput::CEvent Event{};
		Event.m_Flags = IInput::FLAG_PRESS;
		Event.m_Key = KEY_SPACE;
		ASSERT_TRUE(Completion.OnInput(&m_First, m_Input, Event));
		ASSERT_TRUE(Completion.Request(m_First, m_Input, false));
		Event.m_Flags |= IInput::FLAG_REPEAT;
		EXPECT_TRUE(Completion.OnInput(&m_First, m_Input, Event));
		EXPECT_FALSE(Completion.Request(m_First, m_Input, false));
	}

	TEST_F(QmEditorTextInput, SettingsCompletionOrdinaryTextCannotRequestList)
	{
		Focus(m_First);
		CQmEditorSettingsCompletion Completion;
		m_Input.m_Modifier = true;
		m_Input.m_RawPressedKey = KEY_SPACE;
		IInput::CEvent Event{};
		Event.m_Flags = IInput::FLAG_TEXT;
		str_copy(Event.m_aText, "x");
		EXPECT_FALSE(Completion.OnInput(&m_First, m_Input, Event));
		EXPECT_TRUE(m_Ui.OnInput(Event));
		EXPECT_STREQ(m_First.GetString(), "x");
		EXPECT_FALSE(Completion.Request(m_First, m_Input, false));
	}

	TEST_F(QmEditorTextInput, SettingsCompletionMouseRequestPreservesTextAndCursor)
	{
		m_First.Set("sv_test");
		m_First.SetCursorOffset(3);
		Focus(m_Second);
		CQmEditorSettingsCompletion Completion;
		EXPECT_TRUE(Completion.Request(m_First, m_Input, true));
		EXPECT_TRUE(m_First.IsActive());
		EXPECT_STREQ(m_First.GetString(), "sv_test");
		EXPECT_EQ(m_First.GetCursorOffset(), 3u);
	}

	TEST_F(QmEditorTextInput, SettingsCompletionKeepsOtherHeldModifierAfterRelease)
	{
		Focus(m_First);
		CQmEditorSettingsCompletion Completion;
		IInput::CEvent Event{};
		Event.m_Flags = IInput::FLAG_PRESS;
		for(int KeyCode : {KEY_LCTRL, KEY_RCTRL})
		{
			Event.m_Key = KeyCode;
			EXPECT_FALSE(Completion.OnInput(&m_First, m_Input, Event));
		}
		Event.m_Flags = IInput::FLAG_RELEASE;
		Event.m_Key = KEY_LCTRL;
		EXPECT_FALSE(Completion.OnInput(&m_First, m_Input, Event));
		Event.m_Flags = IInput::FLAG_PRESS;
		Event.m_Key = KEY_SPACE;
		EXPECT_TRUE(Completion.OnInput(&m_First, m_Input, Event));
		EXPECT_TRUE(Completion.Request(m_First, m_Input, false));
	}

	TEST_F(QmEditorTextInput, SettingsCompletionCancelsWhenCompositionStartsBeforeDraw)
	{
		Focus(m_First);
		CQmEditorSettingsCompletion Completion;
		m_Input.m_Modifier = true;
		IInput::CEvent Event{};
		Event.m_Flags = IInput::FLAG_PRESS;
		Event.m_Key = KEY_SPACE;
		ASSERT_TRUE(Completion.OnInput(&m_First, m_Input, Event));
		m_Input.m_Composing = true;
		EXPECT_FALSE(Completion.Request(m_First, m_Input, false));
		m_Input.m_Composing = false;
		EXPECT_FALSE(Completion.Request(m_First, m_Input, false));
	}

	TEST_F(QmEditorTextInput, SettingsCompletionUnroutedPressIsConsumedOnceWhileHeld)
	{
		Focus(m_First);
		CQmEditorSettingsCompletion Completion;
		m_Input.m_Modifier = true;
		m_Input.m_RawPressedKey = KEY_SPACE;
		m_Input.m_HeldKey = KEY_SPACE;
		EXPECT_FALSE(Completion.Request(m_Second, m_Input, false));
		EXPECT_TRUE(Completion.Request(m_First, m_Input, false));
		EXPECT_FALSE(Completion.Request(m_First, m_Input, false));
		// 下一帧的 KeyPress 也可能来自重复按下，不能重开已关闭列表。
		EXPECT_FALSE(Completion.Request(m_First, m_Input, false));
		m_Input.m_HeldKey = 0;
		m_Input.Clear();
		EXPECT_FALSE(Completion.Request(m_First, m_Input, false));
		m_Input.m_HeldKey = KEY_SPACE;
		m_Input.m_RawPressedKey = KEY_SPACE;
		EXPECT_TRUE(Completion.Request(m_First, m_Input, false));
	}

	TEST_F(QmEditorTextInput, SettingsCompletionRoutedRepeatCannotUseFrameFallback)
	{
		Focus(m_First);
		CQmEditorSettingsCompletion Completion;
		m_Input.m_Modifier = true;
		m_Input.m_RawPressedKey = KEY_SPACE;
		m_Input.m_HeldKey = KEY_SPACE;
		IInput::CEvent Event{};
		Event.m_Key = KEY_SPACE;
		Event.m_Flags = IInput::FLAG_PRESS | IInput::FLAG_REPEAT;
		EXPECT_TRUE(Completion.OnInput(&m_First, m_Input, Event));
		EXPECT_FALSE(Completion.Request(m_First, m_Input, false));
		EXPECT_FALSE(Completion.Request(m_First, m_Input, false));
	}

	TEST_F(QmEditorTextInput, SettingsCompletionCtrlAfterOrdinarySpaceDoesNotRequest)
	{
		Focus(m_First);
		CQmEditorSettingsCompletion Completion;
		m_Input.m_RawPressedKey = KEY_SPACE;
		m_Input.m_HeldKey = KEY_SPACE;
		IInput::CEvent Event{};
		Event.m_Key = KEY_SPACE;
		Event.m_Flags = IInput::FLAG_PRESS;
		EXPECT_FALSE(Completion.OnInput(&m_First, m_Input, Event));
		Event.m_Key = KEY_LCTRL;
		m_Input.m_Modifier = true;
		EXPECT_FALSE(Completion.OnInput(&m_First, m_Input, Event));
		EXPECT_FALSE(Completion.Request(m_First, m_Input, false));
		EXPECT_FALSE(Completion.Request(m_First, m_Input, false));
	}

	TEST_F(QmEditorTextInput, SettingsCompletionCtrlHeldAcrossDrawRecognizesNextSpace)
	{
		Focus(m_First);
		CQmEditorSettingsCompletion Completion;
		m_Input.m_Modifier = true;
		IInput::CEvent Event{};
		Event.m_Key = KEY_LCTRL;
		Event.m_Flags = IInput::FLAG_PRESS;
		EXPECT_FALSE(Completion.OnInput(&m_First, m_Input, Event));
		EXPECT_FALSE(Completion.Request(m_First, m_Input, false));
		Event.m_Key = KEY_SPACE;
		EXPECT_TRUE(Completion.OnInput(&m_First, m_Input, Event));
		EXPECT_TRUE(Completion.Request(m_First, m_Input, false));
	}

	TEST_F(QmEditorTextInput, SettingsCompletionFrameFallbackDoesNotStealFocusOrReplayComposition)
	{
		Focus(m_Second);
		CQmEditorSettingsCompletion Completion;
		m_Input.m_Modifier = true;
		m_Input.m_RawPressedKey = KEY_SPACE;
		m_Input.m_HeldKey = KEY_SPACE;
		EXPECT_FALSE(Completion.Request(m_First, m_Input, false));
		EXPECT_TRUE(m_Second.IsActive());
		Focus(m_First);
		m_Input.m_Composing = true;
		EXPECT_FALSE(Completion.Request(m_First, m_Input, false));
		m_Input.m_Composing = false;
		EXPECT_FALSE(Completion.Request(m_First, m_Input, false));
	}

	TEST_F(QmEditorTextInput, AllCommandsIgnoresPrefixAndCancelPreservesUtf8Selection)
	{
		m_First.Set("tune gravity 0.5 # 中文");
		Focus(m_First);
		m_First.SetCursorOffset(8);
		m_First.SetSelection(5, 8);
		CQmEditorSettingsCommandBrowser Browser;
		EXPECT_FALSE(Browser.Matches("sv_deepfly", "tune"));
		Browser.Open();
		for(const char *pPrefix : {"tune", "gravity", "# 中文", "unknown"})
		{
			SCOPED_TRACE(pPrefix);
			EXPECT_TRUE(Browser.Matches("sv_deepfly", pPrefix));
			EXPECT_TRUE(Browser.Matches("tune_zone", pPrefix));
		}
		EXPECT_STREQ(m_First.GetString(), "tune gravity 0.5 # 中文");
		EXPECT_EQ(m_First.GetCursorOffset(), 8u);
		EXPECT_EQ(m_First.GetSelectionLength(), 3u);
		Browser.Close();
		EXPECT_FALSE(Browser.IsOpen());
		EXPECT_STREQ(m_First.GetString(), "tune gravity 0.5 # 中文");
		EXPECT_EQ(m_First.GetCursorOffset(), 8u);
		EXPECT_EQ(m_First.GetSelectionLength(), 3u);
		EXPECT_FALSE(Browser.Select(m_First, "sv_deepfly"));
		EXPECT_TRUE(Browser.Matches("tune_zone", "TuNe"));
	}

	TEST_F(QmEditorTextInput, AllCommandsSelectionReplacesLineOnlyAfterChoosing)
	{
		m_First.Set("unknown 123 # 中文");
		Focus(m_First);
		m_First.SetCursorOffset(9);
		CQmEditorSettingsCommandBrowser Browser;
		Browser.Open();
		EXPECT_FALSE(Browser.Select(m_First, ""));
		EXPECT_TRUE(Browser.IsOpen());
		EXPECT_STREQ(m_First.GetString(), "unknown 123 # 中文");
		EXPECT_TRUE(Browser.Select(m_First, "tune_zone"));
		EXPECT_STREQ(m_First.GetString(), "tune_zone");
		EXPECT_EQ(m_First.GetCursorOffset(), m_First.GetLength());
		EXPECT_FALSE(Browser.IsOpen());
		EXPECT_FALSE(Browser.Select(m_First, "sv_deepfly"));
		Browser.Open();
		EXPECT_TRUE(Browser.Select(m_First, "sv_deepfly"));
		EXPECT_STREQ(m_First.GetString(), "sv_deepfly");
	}

	TEST_F(QmEditorTextInput, SettingsDropdownClickRestoresInputAfterOutsideRelease)
	{
		m_First.Set("tune gravity 0.5");
		Focus(m_First);
		m_First.SetCursorOffset(8);
		m_First.SetSelection(5, 8);
		CUIRect DropdownRect = m_Rect;
		DropdownRect.y += m_Rect.h + 0.1f;
		DropdownRect.h = 100.0f;
		const vec2 Pixels = DropdownRect.Center() * vec2(m_Ui.Graphics()->WindowWidth(), m_Ui.Graphics()->WindowHeight()) / m_Ui.Screen()->Size();
		m_Ui.OnCursorMove(Pixels.x, Pixels.y);
		m_Input.m_HeldKey = KEY_MOUSE_1;
		m_Client.AdvanceFrame();
		m_Ui.Update();
		Draw(m_First);
		ASSERT_FALSE(m_First.IsActive());
		EXPECT_TRUE(CQmEditorSettingsCommandBrowser::RestoreInputOnClick(m_Ui, m_First, DropdownRect, true));
		EXPECT_TRUE(m_First.IsActive());
		EXPECT_STREQ(m_First.GetString(), "tune gravity 0.5");
		EXPECT_EQ(m_First.GetCursorOffset(), 8u);
		EXPECT_EQ(m_First.GetSelectionLength(), 3u);
	}

	TEST_F(QmEditorTextInput, SettingsDropdownOutsideOrHiddenClickCannotStealFocus)
	{
		Focus(m_Second);
		const vec2 Pixels = m_Rect.Center() * vec2(m_Ui.Graphics()->WindowWidth(), m_Ui.Graphics()->WindowHeight()) / m_Ui.Screen()->Size();
		m_Ui.OnCursorMove(Pixels.x, Pixels.y);
		m_Input.m_HeldKey = KEY_MOUSE_1;
		m_Client.AdvanceFrame();
		m_Ui.Update();
		EXPECT_FALSE(CQmEditorSettingsCommandBrowser::RestoreInputOnClick(m_Ui, m_First, m_Rect, false));
		CUIRect DropdownRect = m_Rect;
		DropdownRect.y += m_Rect.h;
		EXPECT_FALSE(CQmEditorSettingsCommandBrowser::RestoreInputOnClick(m_Ui, m_First, DropdownRect, true));
		EXPECT_TRUE(m_Second.IsActive());
	}

	TEST_F(QmEditorTextInput, SettingsCompletionShiftOnlyLeavesOrdinarySpaceForInput)
	{
		Focus(m_First);
		CQmEditorSettingsCompletion Completion;
		IInput::CEvent Event{};
		Event.m_Flags = IInput::FLAG_PRESS;
		Event.m_Key = KEY_LSHIFT;
		EXPECT_FALSE(Completion.OnInput(&m_First, m_Input, Event));
		Event.m_Key = KEY_SPACE;
		EXPECT_FALSE(Completion.OnInput(&m_First, m_Input, Event));
		Event.m_Flags = IInput::FLAG_TEXT;
		Event.m_Key = KEY_UNKNOWN;
		str_copy(Event.m_aText, " ");
		EXPECT_FALSE(Completion.OnInput(&m_First, m_Input, Event));
		EXPECT_TRUE(m_Ui.OnInput(Event));
		EXPECT_STREQ(m_First.GetString(), " ");
		EXPECT_FALSE(Completion.Request(m_First, m_Input, false));
	}
}
