#include <game/client/QmUi/QmPopconfirm.h>
#include <game/client/QmUi/UiTokens.h>

#include <test/support/qm_real_ui_fixture.h>
#include <test/support/qm_ui_test_client.h>
#include <test/support/qm_ui_test_input.h>

namespace
{
	class QmPopconfirmSource : public qm_ui_test::CRealUiFixture
	{
	protected:
		qm_ui_test::CTestInput m_Input;
		qm_ui_test::CTestUiClient m_Client;
		SQmPopconfirmContext m_Confirm;

		IInput *UiInput() override { return &m_Input; }
		IClient *UiClient() override { return &m_Client; }

		void TearDown() override
		{
			m_Ui.ClosePopupMenus(false);
			CRealUiFixture::TearDown();
		}

		void Frame(bool SourceVisible, bool DrawPopups = true, const CUIRect *pBounds = nullptr)
		{
			m_Client.AdvanceFrame();
			m_Ui.Update();
			if(SourceVisible)
				QmShowPopconfirm(&m_Ui, &m_Confirm, {80.0f, 60.0f, 24.0f, 16.0f}, pBounds);
			if(DrawPopups)
				m_Ui.RenderPopupMenus();
		}
	};
}

TEST_F(QmPopconfirmSource, LeavingTheAssetSourceCancelsAndReleasesPointerInput)
{
	str_copy(m_Confirm.m_aMessage, "Delete this asset?");
	m_Confirm.DefaultButtons();
	Frame(true);
	ASSERT_TRUE(m_Ui.IsPopupOpen(&m_Confirm));
	ASSERT_TRUE(m_Ui.PointerInputBlocked());

	Frame(true);
	Frame(true);
	EXPECT_TRUE(m_Ui.IsPopupOpen(&m_Confirm));
	EXPECT_FALSE(m_Confirm.m_Canceled);

	Frame(false);
	EXPECT_FALSE(m_Ui.IsPopupOpen(&m_Confirm));
	EXPECT_FALSE(m_Ui.PointerInputBlocked());
	EXPECT_TRUE(m_Confirm.m_Canceled);
	EXPECT_FALSE(m_Confirm.m_Confirmed);
}

TEST_F(QmPopconfirmSource, UiUpdateCancelsEvenWhenPopupDrawingStops)
{
	str_copy(m_Confirm.m_aMessage, "Delete this asset?");
	m_Confirm.DefaultButtons();
	Frame(true);
	ASSERT_TRUE(m_Ui.IsPopupOpen(&m_Confirm));

	Frame(false, false);
	Frame(false, false);
	EXPECT_FALSE(m_Ui.IsPopupOpen(&m_Confirm));
	EXPECT_FALSE(m_Ui.PointerInputBlocked());
	EXPECT_TRUE(m_Confirm.m_Canceled);
	EXPECT_FALSE(m_Confirm.m_Confirmed);
}

TEST_F(QmPopconfirmSource, ShortMessageLeavesRoomForBothLocalizedButtonsAndDangerTone)
{
	m_Ui.MapScreen();
	str_copy(m_Confirm.m_aMessage, "Delete \"1th\"?");
	str_copy(m_Confirm.m_aCancel, "Keep asset");
	str_copy(m_Confirm.m_aConfirm, "Delete asset");
	m_Confirm.m_ToneDanger = true;
	Frame(true);

	const CUIRect *pPopup = m_Ui.GetPopupMenuRect(&m_Confirm);
	ASSERT_NE(pPopup, nullptr);
	EXPECT_GE(pPopup->w, ui_token::popconfirm::MIN_WIDTH);
	EXPECT_LE(pPopup->w, ui_token::popconfirm::MAX_WIDTH);
	const auto &vSurfaces = Graphics().m_vRoundedSubmissions;
	ASSERT_GE(vSurfaces.size(), 2u);
	const auto &Cancel = vSurfaces[vSurfaces.size() - 2].m_Rect;
	const auto &Confirm = vSurfaces.back().m_Rect;
	const float Inset = ui_token::dropdown::EntryInsetX(ui_token::popconfirm::FONT_SIZE, ui_token::popconfirm::BUTTON_HEIGHT) + ui_token::popconfirm::BUTTON_PADDING;
	EXPECT_GE(Cancel.z - 2 * Inset + m_Ui.PixelSize(), m_Ui.TextRender()->TextWidth(ui_token::popconfirm::FONT_SIZE, m_Confirm.m_aCancel));
	EXPECT_GE(Confirm.z - 2 * Inset + m_Ui.PixelSize(), m_Ui.TextRender()->TextWidth(ui_token::popconfirm::FONT_SIZE, m_Confirm.m_aConfirm));
	const auto &Danger = ui_token::color::DANGER;
	EXPECT_EQ(vSurfaces.back().m_FillColor, vec4(Danger.r, Danger.g, Danger.b, Danger.a));

	ASSERT_FALSE(Graphics().m_vTextSubmissions.empty());
	const auto &Clip = Graphics().m_vTextSubmissions.front().m_Clip;
	const float PixelScale = Graphics().ScreenHeight() / m_Ui.Screen()->h;
	EXPECT_LE((Clip.m_Y + Clip.m_H) / PixelScale, Cancel.y);
	const auto Message = m_Ui.TextRender()->TextBoundingBox(ui_token::popconfirm::FONT_SIZE, m_Confirm.m_aMessage,
		-1, pPopup->w - 2 * ui_token::popconfirm::PADDING, ui_token::popconfirm::LINE_SPACING);
	EXPECT_EQ(Message.m_LineCount, 1);
	EXPECT_NEAR(Clip.m_H / PixelScale, Message.m_H, m_Ui.PixelSize());
}

TEST_F(QmPopconfirmSource, WrappedMessageUsesLineSpacingAndItsOwnSpaceAboveButtons)
{
	m_Ui.MapScreen();
	m_Confirm.DefaultButtons();
	str_copy(m_Confirm.m_aMessage, "Download \"1th\"?\nThis asset will be available locally.");
	const CUIRect Bounds{30.0f, 25.0f, 128.0f, 125.0f};
	Frame(true, true, &Bounds);

	const CUIRect *pPopup = m_Ui.GetPopupMenuRect(&m_Confirm);
	ASSERT_NE(pPopup, nullptr);
	EXPECT_GE(pPopup->x, Bounds.x);
	EXPECT_GE(pPopup->y, Bounds.y);
	EXPECT_LE(pPopup->x + pPopup->w, Bounds.x + Bounds.w);
	EXPECT_LE(pPopup->y + pPopup->h, Bounds.y + Bounds.h);
	ASSERT_FALSE(Graphics().m_vTextSubmissions.empty());
	const auto &Clip = Graphics().m_vTextSubmissions.front().m_Clip;
	const float PixelScale = Graphics().ScreenHeight() / m_Ui.Screen()->h;
	const float ContentWidth = pPopup->w - 2 * ui_token::popconfirm::PADDING;
	const float FontSize = ui_token::popconfirm::FONT_SIZE;
	const auto Message = m_Ui.TextRender()->TextBoundingBox(FontSize, m_Confirm.m_aMessage, -1, ContentWidth, ui_token::popconfirm::LINE_SPACING);
	EXPECT_GT(Message.m_LineCount, 1);
	EXPECT_GT(Clip.m_H / PixelScale, m_Ui.TextRender()->TextBoundingBox(FontSize, m_Confirm.m_aMessage, -1, ContentWidth).m_H);
	EXPECT_NEAR(Clip.m_H / PixelScale, Message.m_H, m_Ui.PixelSize());
	ASSERT_GE(Graphics().m_vRoundedSubmissions.size(), 2u);
	EXPECT_LT((Clip.m_Y + Clip.m_H) / PixelScale, Graphics().m_vRoundedSubmissions.back().m_Rect.y);
	const auto &Danger = ui_token::color::DANGER;
	EXPECT_NE(Graphics().m_vRoundedSubmissions.back().m_FillColor, vec4(Danger.r, Danger.g, Danger.b, Danger.a));
}
