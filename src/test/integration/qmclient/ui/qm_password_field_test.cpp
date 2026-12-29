// 密码输入框显隐切换：通过真实 CUi / 文字引擎 / 动画运行时验证掩码 ↔ 明文的换字过渡。
// 观察点是生产 CLineInput 的换字状态与设备边界提交的文字透明度，不复制过渡公式。
#include <engine/keys.h>
#include <engine/shared/config.h>

#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiTokens.h>

#include <gtest/gtest.h>
#include <test/support/qm_real_ui_fixture.h>
#include <test/support/qm_ui_test_client.h>
#include <test/support/qm_ui_test_input.h>

namespace
{
	class CPasswordFieldTransition : public qm_ui_test::CRealUiFixture
	{
	protected:
		// 依赖干净字形缓存，逐测创建 TextRender。
		bool NeedsFreshTextRender() const override { return true; }
		qm_ui_test::CTestInput m_Input;
		qm_ui_test::CTestUiClient m_Client;
		CLineInputBuffered<128> m_Password;
		ui_widget::SPasswordFieldState m_State;
		const CUIRect m_Rect{40.0f, 40.0f, 260.0f, 28.0f};
		const float m_BodySize = 12.0f;

		IInput *UiInput() override { return &m_Input; }
		IClient *UiClient() override { return &m_Client; }

		void SetUp() override
		{
			CRealUiFixture::SetUp();
			if(HasFatalFailure())
				return;
			g_Config.m_QmUiMotionLevel = 2;
			// Fill 字重没有烘焙帧条，眼睛图标走字形交叉淡化；
			// 测试替身未实现帧条的 BlendNormal GPU 边界，这里只观察正文换字过渡。
			g_Config.m_QmUiIconWeight = 3;
			m_Password.Set("secret");
		}

		void AdvanceFrame()
		{
			m_Client.AdvanceFrame();
			AdvanceAnimFrame();
			m_Ui.Update();
		}

		void Draw()
		{
			UiGraphics()->m_vRoundedSubmissions.clear();
			UiGraphics()->m_vTextSubmissions.clear();
			ui_widget::SPasswordFieldOptions Options;
			Options.m_FontSize = m_BodySize;
			Options.m_TrailingWidth = m_Rect.h;
			ui_widget::PasswordField(ui_widget::ControlContext(&m_Ui), &m_Password, m_Rect, &m_State, Options);
		}

		// 真实点击右端眼睛槽位：按下保持一帧，再松开一帧；状态在松开帧结算。
		void ClickTrailing()
		{
			const ui_widget::SInputFieldLayout Layout = ui_widget::ResolveInputFieldLayout(m_Rect, false, false, 1.0f, m_Rect.h, m_BodySize);
			const CUIRect Action = ui_widget::ResolveInputInlineActionRect(Layout.m_TrailingRect, 1.0f, false);
			const vec2 Position = Action.Center();
			const vec2 Pixels = Position * vec2(UiGraphics()->WindowWidth(), UiGraphics()->WindowHeight()) / m_Ui.Screen()->Size();
			const vec2 Delta = Pixels - m_Ui.UpdatedMousePos();
			m_Ui.OnCursorMove(Delta.x, Delta.y);
			m_Input.m_HeldKey = KEY_MOUSE_1;
			AdvanceFrame();
			Draw();
			m_Input.m_HeldKey = 0;
			AdvanceFrame();
			Draw();
		}
	};

	TEST_F(CPasswordFieldTransition, VisibilityToggleCrossfadesMaskedAndClearText)
	{
		AdvanceFrame();
		Draw();
		ASSERT_TRUE(m_Password.IsHidden());
		EXPECT_FALSE(m_Password.TextSwapState().m_Animating);
		EXPECT_EQ(m_Password.TextSwapState().m_CurrentText, "******");

		ClickTrailing();
		AdvanceFrame();
		Draw();
		EXPECT_FALSE(m_Password.IsHidden());
		EXPECT_TRUE(m_Password.TextSwapState().m_Animating);
		EXPECT_EQ(m_Password.TextSwapState().m_PreviousText, "******");
		EXPECT_EQ(m_Password.TextSwapState().m_CurrentText, "secret");

		for(int i = 0; i < 20; ++i)
		{
			AdvanceFrame();
			Draw();
		}
		EXPECT_FALSE(m_Password.TextSwapState().m_Animating);
		EXPECT_TRUE(m_Password.TextSwapState().m_PreviousText.empty());
		EXPECT_EQ(m_Password.TextSwapState().m_CurrentText, "secret");

		ClickTrailing();
		AdvanceFrame();
		Draw();
		EXPECT_TRUE(m_Password.IsHidden());
		EXPECT_TRUE(m_Password.TextSwapState().m_Animating);
		EXPECT_EQ(m_Password.TextSwapState().m_PreviousText, "secret");
		EXPECT_EQ(m_Password.TextSwapState().m_CurrentText, "******");
	}

	TEST_F(CPasswordFieldTransition, RapidRetoggleReversesFromCurrentDisplay)
	{
		AdvanceFrame();
		Draw();

		ClickTrailing();
		// 第二次点击发生在显隐动画尚未完成时，反向过渡必须从当前显示文本接续。
		ClickTrailing();
		AdvanceFrame();
		Draw();

		EXPECT_FALSE(m_State.m_Visible);
		EXPECT_TRUE(m_Password.IsHidden());
		EXPECT_TRUE(m_Password.TextSwapState().m_Animating);
		EXPECT_EQ(m_Password.TextSwapState().m_PreviousText, "secret");
		EXPECT_EQ(m_Password.TextSwapState().m_CurrentText, "******");
	}

	TEST_F(CPasswordFieldTransition, MotionDisabledToggleSnapsWithoutResidue)
	{
		g_Config.m_QmUiMotionLevel = 0;
		AdvanceFrame();
		Draw();

		ClickTrailing();
		AdvanceFrame();
		Draw();

		EXPECT_FALSE(m_Password.IsHidden());
		EXPECT_FALSE(m_Password.TextSwapState().m_Animating);
		EXPECT_EQ(m_Password.TextSwapState().m_CurrentText, "secret");
	}
} // namespace
