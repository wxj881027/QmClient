// 确认弹窗的结果契约：点确认/取消写 m_Result，Esc 或点外面关闭时保持 UNSET。
// 批 3 的迁移都靠轮询 m_Result，并且把「弹窗已经不在栈上」当成取消，所以这三条必须锁住。
#include <engine/keys.h>

#include <game/client/QmUi/UiTokens.h>
#include <game/client/ui.h>

#include <test/support/qm_real_ui_fixture.h>
#include <test/support/qm_ui_test_client.h>
#include <test/support/qm_ui_test_input.h>

#include <string>

namespace
{
	class QmConfirmPopupResult : public qm_ui_test::CRealUiFixture
	{
	protected:
		bool NeedsFreshTextRender() const override { return true; }
		qm_ui_test::CTestInput m_Input;
		qm_ui_test::CTestUiClient m_Client;
		IInput *UiInput() override { return &m_Input; }
		IClient *UiClient() override { return &m_Client; }

		void Frame(vec2 Position, bool Pressed)
		{
			const vec2 Pixels = Position * vec2(m_Ui.Graphics()->WindowWidth(), m_Ui.Graphics()->WindowHeight()) / m_Ui.Screen()->Size();
			const vec2 Delta = Pixels - m_Ui.UpdatedMousePos();
			m_Ui.OnCursorMove(Delta.x, Delta.y);
			m_Input.m_HeldKey = Pressed ? KEY_MOUSE_1 : 0;
			m_Client.AdvanceFrame();
			m_Ui.Update();
			m_Ui.RenderPopupMenus();
		}

		void Key(int Code)
		{
			IInput::CEvent Event{};
			Event.m_Key = Code;
			Event.m_Flags = IInput::FLAG_PRESS;
			ASSERT_TRUE(m_Ui.OnInput(Event));
		}

		// 把面板渲染一帧，再从真实提交里取按钮：弹窗内容内边距（POPUP_MARGIN）
		// 会改变按钮相对外框的位置，测试不该自己重算布局。
		void ShowUntitledPanel(CUi::SConfirmPopupContext &Context, const char *pMessage)
		{
			Context.DefaultButtons();
			str_copy(Context.m_aMessage, pMessage);
			m_Ui.ShowPopupConfirm(0.0f, 0.0f, &Context);
			UiGraphics()->m_vRoundedSubmissions.clear();
			Frame({0.0f, 0.0f}, false);
		}

		void ShowDisconnectPanel(CUi::SConfirmPopupContext &Context)
		{
			Context.DefaultButtons();
			Context.m_Tone = CUi::SConfirmPopupContext::ETone::DANGER;
			str_copy(Context.m_aTitle, "Disconnect");
			str_copy(Context.m_aPositiveButtonLabel, "Disconnect");
			str_copy(Context.m_aMessage, "Are you sure that you want to disconnect?");
			m_Ui.ShowPopupConfirm(0.0f, 0.0f, &Context);
			UiGraphics()->m_vRoundedSubmissions.clear();
			Frame({0.0f, 0.0f}, false);
		}

		// 从真实绘制提交获取按钮坐标，不在测试中重新计算面板布局。
		CUIRect RenderedPanelButton(bool Confirm)
		{
			const auto &vSubmissions = UiGraphics()->m_vRoundedSubmissions;
			const vec4 Rect = vSubmissions.at(vSubmissions.size() - (Confirm ? 1 : 2)).m_Rect;
			return {Rect.x, Rect.y, Rect.z, Rect.w};
		}
	};
}

TEST_F(QmConfirmPopupResult, ClickingConfirmWritesConfirmedResult)
{
	CUi::SConfirmPopupContext Context;
	Context.m_Tone = CUi::SConfirmPopupContext::ETone::DANGER;
	ShowUntitledPanel(Context, "Delete this skin?");
	const CUIRect Button = RenderedPanelButton(true);
	const vec2 Center = Button.Center();

	Frame(Center, false);
	EXPECT_EQ(Context.m_Result, CUi::SConfirmPopupContext::UNSET);
	Frame(Center, true);
	Frame(Center, false);
	EXPECT_EQ(Context.m_Result, CUi::SConfirmPopupContext::CONFIRMED);
	EXPECT_FALSE(m_Ui.IsPopupOpen(&Context));
}

TEST_F(QmConfirmPopupResult, CancelingWritesCanceledResult)
{
	CUi::SConfirmPopupContext Context;
	ShowUntitledPanel(Context, "Reset the controls?");
	const CUIRect Button = RenderedPanelButton(false);
	const vec2 Center = Button.Center();

	Frame(Center, false);
	Frame(Center, true);
	Frame(Center, false);
	EXPECT_EQ(Context.m_Result, CUi::SConfirmPopupContext::CANCELED);
	EXPECT_FALSE(m_Ui.IsPopupOpen(&Context));
}

TEST_F(QmConfirmPopupResult, UntitledPanelButtonsLeaveVerticalTextBreathingRoom)
{
	CUi::SConfirmPopupContext Context;
	ShowUntitledPanel(Context, "Remove this friend?");
	const CUIRect *pPopup = m_Ui.GetPopupMenuRect(&Context);
	ASSERT_NE(pPopup, nullptr);
	const CUIRect Confirm = RenderedPanelButton(true);
	const CUIRect Cancel = RenderedPanelButton(false);
	constexpr float SubPixelSlack = 1.0f;
	EXPECT_NEAR(Confirm.h, Cancel.h, SubPixelSlack);
	EXPECT_GE(Confirm.h, ui_token::confirm_dialog::BUTTON_HEIGHT - SubPixelSlack);
	EXPECT_GE(Cancel.x - pPopup->x, ui_token::confirm_dialog::PADDING - SubPixelSlack);
	EXPECT_GE(Confirm.x - (Cancel.x + Cancel.w), ui_token::confirm_dialog::BUTTON_SPACING - SubPixelSlack);
	EXPECT_GE(pPopup->y + pPopup->h - (Confirm.y + Confirm.h), ui_token::confirm_dialog::PADDING - SubPixelSlack);
	// 确认键上方至少容纳正文顶部内边距、一行正文和正文到按钮的间距。
	EXPECT_GE(Confirm.y - pPopup->y, ui_token::confirm_dialog::PADDING + ui_token::confirm_dialog::FONT_SIZE + ui_token::confirm_dialog::LABEL_GAP - SubPixelSlack);

	Frame(Confirm.Center(), false);
	Frame(Confirm.Center(), true);
	Frame(Confirm.Center(), false);
	EXPECT_EQ(Context.m_Result, CUi::SConfirmPopupContext::CONFIRMED);
}

TEST_F(QmConfirmPopupResult, UntitledPanelKeepsChineseMessageOnOneLine)
{
	CUi::SConfirmPopupContext Context;
	ShowUntitledPanel(Context, "Remove this friend?");
	const CUIRect *pShortPopup = m_Ui.GetPopupMenuRect(&Context);
	ASSERT_NE(pShortPopup, nullptr);
	const CUIRect ShortPopup = *pShortPopup;
	m_Ui.ClosePopupMenu(&Context);

	ShowUntitledPanel(Context, "确定要将好友 \"Anna34\" 从你的好友列表中删除？");
	const CUIRect *pLongPopup = m_Ui.GetPopupMenuRect(&Context);
	ASSERT_NE(pLongPopup, nullptr);
	constexpr float SubPixelSlack = 1.0f;
	EXPECT_GE(pLongPopup->w, ShortPopup.w);
	// 屏幕足够宽时保持单行，不因固定的 200px 正文上限掉成两行。
	EXPECT_NEAR(pLongPopup->h, ShortPopup.h, SubPixelSlack);
}

TEST_F(QmConfirmPopupResult, UntitledPanelCapsWidthAtTokenMaximum)
{
	CUi::SConfirmPopupContext Context;
	const std::string LongMessage(200, 'W');
	ShowUntitledPanel(Context, LongMessage.c_str());
	const CUIRect *pPopup = m_Ui.GetPopupMenuRect(&Context);
	ASSERT_NE(pPopup, nullptr);
	constexpr float SubPixelSlack = 1.0f;
	EXPECT_LE(pPopup->w, ui_token::confirm_dialog::MAX_WIDTH + SubPixelSlack);
}

TEST_F(QmConfirmPopupResult, EscapeClosesWithoutResultSoCallersTreatItAsCancel)
{
	CUi::SConfirmPopupContext Context;
	Context.DefaultButtons();
	str_copy(Context.m_aMessage, "Remove this friend?");
	m_Ui.ShowPopupConfirm(0.0f, 0.0f, &Context);
	Frame({0.0f, 0.0f}, false);
	ASSERT_TRUE(m_Ui.IsPopupOpen(&Context));
	Key(KEY_ESCAPE);
	Frame({0.0f, 0.0f}, false);
	EXPECT_FALSE(m_Ui.IsPopupOpen(&Context));
	// 迁移点的轮询把「已经不在栈上」当取消：这里锁住这个前提，
	// 避免以后有人改成 Esc 也写 CANCELED 却不改调用方。
	EXPECT_EQ(Context.m_Result, CUi::SConfirmPopupContext::UNSET);
}

TEST_F(QmConfirmPopupResult, TitledPanelKeepsReadableSpacingAndConfirmsFromRenderedButton)
{
	CUi::SConfirmPopupContext Context;
	ShowDisconnectPanel(Context);
	const CUIRect *pPopup = m_Ui.GetPopupMenuRect(&Context);
	ASSERT_NE(pPopup, nullptr);
	EXPECT_GE(pPopup->w, ui_token::confirm_dialog::MIN_WIDTH);
	EXPECT_NEAR(pPopup->Center().x, m_Ui.Screen()->Center().x, 0.01f);
	EXPECT_NEAR(pPopup->Center().y, m_Ui.Screen()->Center().y, 0.01f);
	const CUIRect Confirm = RenderedPanelButton(true);
	const CUIRect Cancel = RenderedPanelButton(false);
	// 面板布局落在浮点坐标上，进场动画与 UiScale 换算会带来不足一像素的舍入；
	// 允许 1px 误差，仍能挡住「按钮贴边/挤在一起」这类真实回退。
	constexpr float SubPixelSlack = 1.0f;
	EXPECT_GE(Confirm.h, ui_token::confirm_dialog::BUTTON_HEIGHT - SubPixelSlack);
	EXPECT_GE(Cancel.x - pPopup->x, ui_token::spacing::LG - SubPixelSlack);
	EXPECT_GE(Confirm.x - (Cancel.x + Cancel.w), ui_token::spacing::SM - SubPixelSlack);
	EXPECT_GE(pPopup->y + pPopup->h - (Confirm.y + Confirm.h), ui_token::spacing::LG - SubPixelSlack);
	const auto &ConfirmSurface = UiGraphics()->m_vRoundedSubmissions.back();
	EXPECT_FLOAT_EQ(ConfirmSurface.m_FillColor.r, ui_token::color::DANGER.r);
	EXPECT_FLOAT_EQ(ConfirmSurface.m_FillColor.g, ui_token::color::DANGER.g);
	EXPECT_FLOAT_EQ(ConfirmSurface.m_FillColor.b, ui_token::color::DANGER.b);

	Frame(Confirm.Center(), false);
	Frame(Confirm.Center(), true);
	Frame(Confirm.Center(), false);
	EXPECT_EQ(Context.m_Result, CUi::SConfirmPopupContext::CONFIRMED);
	EXPECT_FALSE(m_Ui.IsPopupOpen(&Context));
}

TEST_F(QmConfirmPopupResult, CancelingTitledPanelDoesNotConfirmAndReopenClearsResult)
{
	CUi::SConfirmPopupContext Context;
	ShowDisconnectPanel(Context);
	const CUIRect Cancel = RenderedPanelButton(false);
	Frame(Cancel.Center(), false);
	Frame(Cancel.Center(), true);
	Frame(Cancel.Center(), false);
	EXPECT_EQ(Context.m_Result, CUi::SConfirmPopupContext::CANCELED);
	EXPECT_FALSE(m_Ui.IsPopupOpen(&Context));

	ShowDisconnectPanel(Context);
	EXPECT_EQ(Context.m_Result, CUi::SConfirmPopupContext::UNSET);
	EXPECT_TRUE(m_Ui.IsPopupOpen(&Context));
}

TEST_F(QmConfirmPopupResult, TitledPanelIgnoresEnterAndEscapeClosesAsCancel)
{
	CUi::SConfirmPopupContext Context;
	ShowDisconnectPanel(Context);
	Key(KEY_RETURN);
	Frame({0.0f, 0.0f}, false);
	EXPECT_EQ(Context.m_Result, CUi::SConfirmPopupContext::UNSET);
	EXPECT_TRUE(m_Ui.IsPopupOpen(&Context));

	Key(KEY_ESCAPE);
	Frame({0.0f, 0.0f}, false);
	EXPECT_EQ(Context.m_Result, CUi::SConfirmPopupContext::UNSET);
	EXPECT_FALSE(m_Ui.IsPopupOpen(&Context));
}

TEST_F(QmConfirmPopupResult, TitledPanelGrowsForLongWarningWithinViewport)
{
	CUi::SConfirmPopupContext Context;
	ShowDisconnectPanel(Context);
	const CUIRect *pPopup = m_Ui.GetPopupMenuRect(&Context);
	ASSERT_NE(pPopup, nullptr);
	const float ShortHeight = pPopup->h;
	m_Ui.ClosePopupMenu(&Context);
	for(int i = 0; i < 4; ++i)
		str_append(Context.m_aMessage, "\n\nThere are unsaved changes in the touch controls editor. Saving first is recommended.");
	m_Ui.ShowPopupConfirm(0.0f, 0.0f, &Context);
	pPopup = m_Ui.GetPopupMenuRect(&Context);
	ASSERT_NE(pPopup, nullptr);
	EXPECT_GT(pPopup->h, ShortHeight);
	EXPECT_LE(pPopup->w, ui_token::confirm_dialog::MAX_WIDTH);
	EXPECT_GE(pPopup->y, m_Ui.Screen()->y);
	EXPECT_LE(pPopup->y + pPopup->h, m_Ui.Screen()->y + m_Ui.Screen()->h);
}

TEST_F(QmConfirmPopupResult, TitleIsOptionalForTheSameAdaptiveWidthAndButtonRow)
{
	m_Ui.MapScreen();
	for(bool Titled : {false, true})
	{
		SCOPED_TRACE(Titled);
		CUi::SConfirmPopupContext Context;
		if(Titled)
			str_copy(Context.m_aTitle, "Reset");
		ShowUntitledPanel(Context, "Reset settings?");
		const CUIRect *pPopup = m_Ui.GetPopupMenuRect(&Context);
		ASSERT_NE(pPopup, nullptr);
		EXPECT_FLOAT_EQ(pPopup->w, ui_token::confirm_dialog::MIN_WIDTH);
		const auto Cancel = RenderedPanelButton(false);
		const auto Confirm = RenderedPanelButton(true);
		EXPECT_NEAR(Confirm.h, ui_token::confirm_dialog::BUTTON_HEIGHT, m_Ui.PixelSize());
		EXPECT_NEAR(Confirm.x - (Cancel.x + Cancel.w), ui_token::confirm_dialog::BUTTON_SPACING, m_Ui.PixelSize());
		m_Ui.ClosePopupMenu(&Context);

		const std::string LongMessage(100, 'W');
		ShowUntitledPanel(Context, LongMessage.c_str());
		pPopup = m_Ui.GetPopupMenuRect(&Context);
		ASSERT_NE(pPopup, nullptr);
		EXPECT_FLOAT_EQ(pPopup->w, ui_token::confirm_dialog::MAX_WIDTH);
		m_Ui.ClosePopupMenu(&Context);
	}
}

TEST_F(QmConfirmPopupResult, MessageUsesItsMeasuredContentWidthAndLineSpacing)
{
	m_Ui.MapScreen();
	CUi::SMessagePopupContext Context;
	Context.ErrorColor();
	str_copy(Context.m_aMessage, "Unable to save the file.\nChoose a different folder.");
	m_Ui.ShowPopupMessage(0.0f, 0.0f, &Context);
	Frame({0.0f, 0.0f}, false);

	const CUIRect *pPopup = m_Ui.GetPopupMenuRect(&Context);
	ASSERT_NE(pPopup, nullptr);
	ASSERT_FALSE(Graphics().m_vTextSubmissions.empty());
	const auto &Clip = Graphics().m_vTextSubmissions.back().m_Clip;
	const float ContentWidth = pPopup->w - 2 * ui_token::confirm_dialog::PADDING;
	const float PixelScaleY = Graphics().ScreenHeight() / m_Ui.Screen()->h;
	EXPECT_NEAR(Clip.m_W * m_Ui.PixelSize(), ContentWidth, m_Ui.PixelSize());
	const auto Message = m_Ui.TextRender()->TextBoundingBox(ui_token::confirm_dialog::FONT_SIZE, Context.m_aMessage,
		-1, ContentWidth, ui_token::confirm_dialog::LINE_SPACING);
	EXPECT_EQ(Message.m_LineCount, 2);
	EXPECT_NEAR(Clip.m_H / PixelScaleY, Message.m_H, 1.0f / PixelScaleY);
	EXPECT_EQ(Context.m_TextColor, ui_token::color::DANGER);

	Key(KEY_RETURN);
	Frame({0.0f, 0.0f}, false);
	EXPECT_FALSE(m_Ui.IsPopupOpen(&Context));
}

TEST_F(QmConfirmPopupResult, DangerActionOnEitherButtonRetainsHoverAndPressFeedback)
{
	m_Ui.MapScreen();
	g_Config.m_QmUiTextColorMode = 3;
	g_Config.m_QmUiTextCustomColor = color_cast<ColorHSLA>(ui_token::color::DANGER).Pack(false);
	for(bool Confirm : {false, true})
	{
		SCOPED_TRACE(Confirm);
		CUi::SConfirmPopupContext Context;
		Context.m_Tone = Confirm ? CUi::SConfirmPopupContext::ETone::DANGER : CUi::SConfirmPopupContext::ETone::NEUTRAL;
		Context.m_CancelTone = Confirm ? CUi::SConfirmPopupContext::ETone::NEUTRAL : CUi::SConfirmPopupContext::ETone::DANGER;
		Graphics().m_vTextSubmissions.clear();
		ShowUntitledPanel(Context, "Discard changes?");
		const vec2 Position = RenderedPanelButton(Confirm).Center();
		const auto Fill = [&]() { return Graphics().m_vRoundedSubmissions.at(Graphics().m_vRoundedSubmissions.size() - (Confirm ? 1 : 2)).m_FillColor; };
		const auto &DangerColor = ui_token::color::DANGER;
		const vec4 Danger(DangerColor.r, DangerColor.g, DangerColor.b, DangerColor.a);
		EXPECT_EQ(Fill(), Danger);
		const auto &vLabels = Graphics().m_vTextSubmissions;
		ASSERT_GE(vLabels.size(), 2u);
		const auto Outline = vLabels[vLabels.size() - (Confirm ? 1 : 2)].m_OutlineColor;
		EXPECT_EQ(Outline, ui_token::color::NEUTRAL_WHITE.WithAlpha(Outline.a));
		Frame(Position, false);
		const auto Hovered = Fill();
		EXPECT_NE(Hovered, Danger);
		Frame(Position, true);
		Frame(Position, true);
		EXPECT_NE(Fill(), Hovered);
		Frame(Position, false);
		EXPECT_EQ(Context.m_Result, Confirm ? CUi::SConfirmPopupContext::CONFIRMED : CUi::SConfirmPopupContext::CANCELED);
	}
}
