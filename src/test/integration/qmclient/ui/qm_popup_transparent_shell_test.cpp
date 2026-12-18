#include <engine/keys.h>

#include <game/client/ui.h>

#include <test/support/qm_real_ui_fixture.h>
#include <test/support/qm_ui_test_client.h>
#include <test/support/qm_ui_test_input.h>

namespace
{
	struct SOverlayProbe
	{
		int m_Draws = 0;
	};

	CUi::EPopupMenuFunctionResult TransparentShellProbe(void *pContext, CUIRect View, bool Active)
	{
		(void)View;
		(void)Active;
		static_cast<SOverlayProbe *>(pContext)->m_Draws++;
		return CUi::POPUP_KEEP_OPEN;
	}

	class QmPopupTransparentShell : public qm_ui_test::CRealUiFixture
	{
	protected:
		qm_ui_test::CTestInput m_Input;
		qm_ui_test::CTestUiClient m_Client;
		IInput *UiInput() override { return &m_Input; }
		IClient *UiClient() override { return &m_Client; }

		void Frame(vec2 Position)
		{
			const vec2 Pixels = Position * vec2(m_Ui.Graphics()->WindowWidth(), m_Ui.Graphics()->WindowHeight()) / m_Ui.Screen()->Size();
			const vec2 Delta = Pixels - m_Ui.UpdatedMousePos();
			m_Ui.OnCursorMove(Delta.x, Delta.y);
			m_Client.AdvanceFrame();
			m_Ui.Update();
			m_Ui.RenderPopupMenus();
		}
	};
}

TEST_F(QmPopupTransparentShell, BlocksUnderlyingInputWithoutDrawingPopupChrome)
{
	static SPopupMenuId s_PopupId;
	SOverlayProbe Probe;
	SPopupMenuProperties Props;
	Props.m_CenterInViewport = true;
	Props.m_BlockUnderlyingPointerInput = true;
	Props.m_AutoReposition = false;
	Props.m_Animate = false;
	Props.m_ContentInset = 0.0f;
	Props.m_TransparentShell = true;
	const CUIRect Screen = *m_Ui.Screen();
	m_Ui.DoPopupMenu(&s_PopupId, Screen.x, Screen.y, Screen.w, Screen.h, &Probe, TransparentShellProbe, Props);
	UiGraphics()->m_vRoundedSubmissions.clear();
	Frame({Screen.x + Screen.w * 0.5f, Screen.y + Screen.h * 0.5f});

	EXPECT_TRUE(m_Ui.IsPopupOpen(&s_PopupId));
	EXPECT_TRUE(m_Ui.PointerInputBlocked());
	EXPECT_GT(Probe.m_Draws, 0);
	EXPECT_TRUE(UiGraphics()->m_vRoundedSubmissions.empty());
	m_Ui.ClosePopupMenus();
}
