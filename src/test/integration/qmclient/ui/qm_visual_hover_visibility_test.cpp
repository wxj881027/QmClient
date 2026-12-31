// 控件外观悬浮判定的语义矩阵：趟次门、遮挡门，以及不同控件类型在同一趟里的一致性。
// 只通过真实 CUi 的判定与真实控件提交的填充色验证，不复刻实现里的条件。
#include <engine/keys.h>

#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiContext.h>
#include <game/client/QmUi/UiNavigation.h>
#include <game/client/components/qmclient/chat_scrollbar.h>

#include <test/support/qm_real_ui_fixture.h>
#include <test/support/qm_ui_test_client.h>
#include <test/support/qm_ui_test_input.h>

namespace
{
	class QmVisualHoverVisibility : public qm_ui_test::CRealUiFixture
	{
	protected:
		qm_ui_test::CTestInput m_Input;
		qm_ui_test::CTestUiClient m_Client;
		IInput *UiInput() override { return &m_Input; }
		IClient *UiClient() override { return &m_Client; }

		void MoveCursorTo(vec2 Position)
		{
			const vec2 Pixels = Position * vec2(m_Ui.Graphics()->WindowWidth(), m_Ui.Graphics()->WindowHeight()) / m_Ui.Screen()->Size();
			const vec2 Delta = Pixels - m_Ui.UpdatedMousePos();
			m_Ui.OnCursorMove(Delta.x, Delta.y);
		}
		void Frame(vec2 Position)
		{
			MoveCursorTo(Position);
			m_Client.AdvanceFrame();
			m_Ui.Update();
		}
	};
}

TEST_F(QmVisualHoverVisibility, SurfaceHoverFollowsRenderPassDepth)
{
	const CUIRect Row{40, 40, 240, 24};
	Frame({80, 50});

	// 正常出图趟：外观与输入判定都认为指针在控件上。
	EXPECT_TRUE(m_Ui.VisualSurfaceHovered(&Row));
	EXPECT_TRUE(m_Ui.VisualMouseHovered(&Row));
	EXPECT_TRUE(m_Ui.MouseHovered(&Row));

	// 内容 DRAW 回放（声明式卡片的最终出图）：外观保留反馈，输入不响应。
	{
		CUiScopedBackgroundRender Content(&m_Ui, true);
		EXPECT_TRUE(m_Ui.VisualSurfaceHovered(&Row));
		EXPECT_TRUE(m_Ui.VisualMouseHovered(&Row));
		EXPECT_FALSE(m_Ui.MouseHovered(&Row));
	}

	// 纯背景趟（控制台开合时的下层快照）：外观必须熄灭，否则背板与前景各说一套。
	{
		CUiScopedBackgroundRender Background(&m_Ui);
		EXPECT_FALSE(m_Ui.VisualSurfaceHovered(&Row));
		EXPECT_FALSE(m_Ui.VisualMouseHovered(&Row));
	}

	// 测量 / 文字预热趟：既不推进动画也不出反馈。
	m_Ui.BeginRenderOnly();
	EXPECT_FALSE(m_Ui.VisualSurfaceHovered(&Row));
	m_Ui.EndRenderOnly();

	// 指针离开后不悬浮。
	Frame({320, 320});
	EXPECT_FALSE(m_Ui.VisualSurfaceHovered(&Row));
}

TEST_F(QmVisualHoverVisibility, BlockingPopupSuppressesUnderlyingSurfaceHover)
{
	const CUIRect Row{40, 40, 240, 24};
	Frame({80, 50});

	struct SProbe
	{
		CUi *m_pUi = nullptr;
		bool m_ContentHovered = false;
	};
	SProbe Probe{&m_Ui};
	SPopupMenuId PopupId;
	SPopupMenuProperties Props;
	Props.m_BlockUnderlyingPointerInput = true;
	Props.m_Animate = false;
	Props.m_AutoReposition = false;
	const auto KeepOpen = [](void *pContext, CUIRect View, bool) {
		auto &PopupProbe = *static_cast<SProbe *>(pContext);
		PopupProbe.m_ContentHovered = PopupProbe.m_pUi->VisualSurfaceHovered(&View);
		return CUi::POPUP_KEEP_OPEN;
	};
	m_Ui.DoPopupMenu(&PopupId, 320, 320, 200, 100, &Probe, KeepOpen, Props);
	ASSERT_TRUE(m_Ui.IsPopupOpen(&PopupId));
	ASSERT_TRUE(m_Ui.PointerInputBlocked());

	// 下拉框等阻断弹层打开时，底层控件不显示悬浮外观（含回放趟）；
	// 与输入判定保持同一份遮挡语义。
	EXPECT_FALSE(m_Ui.VisualSurfaceHovered(&Row));
	EXPECT_FALSE(m_Ui.VisualMouseHovered(&Row));
	EXPECT_FALSE(m_Ui.MouseHovered(&Row));

	// 弹层自身内容在 CQmPopupInputScope 内绘制，仍保留悬浮反馈。
	Frame({400, 360});
	m_Ui.RenderPopupMenus();
	EXPECT_TRUE(Probe.m_ContentHovered);

	m_Ui.ClosePopupMenus();
	Frame({80, 50});
	EXPECT_TRUE(m_Ui.VisualSurfaceHovered(&Row));
}

TEST_F(QmVisualHoverVisibility, CenteredModalPanelSuppressesUnderlyingSurfaceHover)
{
	const CUIRect Row{40, 40, 240, 24};
	Frame({80, 50});

	struct SProbe
	{
		CUi *m_pUi = nullptr;
		bool m_PopupContentHovered = false;
	};
	SProbe Probe{&m_Ui};
	SPopupMenuId PopupId;
	SPopupMenuProperties Props;
	Props.m_CenterInViewport = true;
	Props.m_BlockUnderlyingPointerInput = true;
	Props.m_Animate = false;
	Props.m_AutoReposition = false;
	const auto KeepOpen = [](void *pContext, CUIRect View, bool) {
		auto &PopupProbe = *static_cast<SProbe *>(pContext);
		PopupProbe.m_PopupContentHovered = PopupProbe.m_pUi->VisualSurfaceHovered(&View);
		return CUi::POPUP_KEEP_OPEN;
	};
	m_Ui.DoPopupMenu(&PopupId, 20, 20, 400, 300, &Probe, KeepOpen, Props);
	ASSERT_TRUE(m_Ui.IsPopupOpen(&PopupId));
	// 页面先于弹层绘制：居中模态面板打开期间，底层控件不能亮。
	EXPECT_FALSE(m_Ui.VisualSurfaceHovered(&Row));
	EXPECT_FALSE(m_Ui.VisualHotItem(&Row));

	// 居中面板忽略调用点坐标；把指针移到视口中心，弹层内容仍应保留悬浮。
	Frame({m_Ui.Screen()->w * 0.5f, m_Ui.Screen()->h * 0.5f});
	m_Ui.RenderPopupMenus();
	EXPECT_TRUE(Probe.m_PopupContentHovered);

	m_Ui.ClosePopupMenus();
	Frame({80, 50});
	EXPECT_TRUE(m_Ui.VisualSurfaceHovered(&Row));
}

TEST_F(QmVisualHoverVisibility, SplitActionButtonFrameAgreesWithItsHalvesInBackgroundPass)
{
	CButtonContainer Left;
	CButtonContainer Right;
	const CUIRect Rect{40, 40, 240, 24};
	auto &Graphics = *static_cast<qm_ui_test::CRealUiTestGraphics *>(m_Ui.Graphics());
	const auto DrawGroup = [&] {
		Graphics.m_vRoundedSubmissions.clear();
		ui_widget::SplitActionButton(ui_widget::ControlContext(&m_Ui), &Left, "Left", &Right, "Right", Rect, false, false);
		EXPECT_FALSE(Graphics.m_vRoundedSubmissions.empty());
		return Graphics.m_vRoundedSubmissions.back();
	};

	// 正常出图趟、指针离开控件：静息描边基准。
	Frame({320, 320});
	const auto IdleFrame = DrawGroup();

	// 正常出图趟、指针落在左半：外框是最后提交的一圈描边（填充为空）。
	Frame({60, 52});
	const auto ActiveFrame = DrawGroup();
	EXPECT_FLOAT_EQ(ActiveFrame.m_FillColor.w, 0.0f);
	ASSERT_GT(ActiveFrame.m_BorderColor.a, 0.0f);
	ASSERT_NE(IdleFrame.m_BorderColor.a, ActiveFrame.m_BorderColor.a);

	// 纯背景趟：两半不再画悬浮底色，外框也必须一起退回静息描边，
	// 否则会出现「半边不亮、外框单独发亮」的割裂。
	{
		CUiScopedBackgroundRender Background(&m_Ui);
		const auto BackgroundFrame = DrawGroup();
		EXPECT_LT(BackgroundFrame.m_BorderColor.a, ActiveFrame.m_BorderColor.a);
	}

	// 被上层阻断弹层遮挡：外观与输入一起退回静息档，两半与外框保持同一档描边。
	SPopupMenuId PopupId;
	SPopupMenuProperties Props;
	Props.m_BlockUnderlyingPointerInput = true;
	const auto KeepOpen = [](void *, CUIRect, bool) { return CUi::POPUP_KEEP_OPEN; };
	m_Ui.DoPopupMenu(&PopupId, 320, 320, 200, 100, nullptr, KeepOpen, Props);
	ASSERT_TRUE(m_Ui.IsPopupOpen(&PopupId));
	const auto BlockedFrame = DrawGroup();
	EXPECT_FLOAT_EQ(BlockedFrame.m_BorderColor.a, IdleFrame.m_BorderColor.a);
	m_Ui.ClosePopupMenus();
}

TEST_F(QmVisualHoverVisibility, TextAndIconButtonsAgreeOnHoverVisualInEachPass)
{
	// 颜色插值会让同一状态在不同帧返回不同填充，这里只验证「状态到颜色」的映射。
	const int SavedInterpolation = g_Config.m_QmUiColorInterpolation;
	g_Config.m_QmUiColorInterpolation = 0;

	CButtonContainer TextButton;
	CButtonContainer IconButton;
	const CUIRect TextRect{40, 40, 200, 24};
	const CUIRect IconRect{40, 80, 24, 24};
	auto &Graphics = *static_cast<qm_ui_test::CRealUiTestGraphics *>(m_Ui.Graphics());

	const auto Fill = [&](const auto &Draw) {
		Graphics.m_vRoundedSubmissions.clear();
		Draw();
		EXPECT_FALSE(Graphics.m_vRoundedSubmissions.empty());
		return Graphics.m_vRoundedSubmissions.back().m_FillColor;
	};
	const auto TextFill = [&] {
		return Fill([&] { ui_widget::SecondaryButton(ui_widget::ControlContext(&m_Ui), &TextButton, "Action", TextRect); });
	};
	const auto IconFill = [&] {
		return Fill([&] { ui_widget::IconButton(ui_widget::ControlContext(&m_Ui), &IconButton, "gear", IconRect, false); });
	};

	// 静息态。
	Frame({320, 320});
	const vec4 TextIdle = TextFill();
	const vec4 IconIdle = IconFill();

	// 正常出图趟：悬停各自改变自己的填充，互不串扰。
	Frame({80, 50});
	const vec4 TextHovered = TextFill();
	EXPECT_NE(TextHovered, TextIdle);
	EXPECT_EQ(IconFill(), IconIdle);

	Frame({48, 88});
	const vec4 IconHovered = IconFill();
	EXPECT_NE(IconHovered, IconIdle);
	EXPECT_EQ(TextFill(), TextIdle);

	// 纯背景趟：两类控件必须同时熄灭悬停反馈，不允许一种亮一种不亮。
	Frame({80, 50});
	{
		CUiScopedBackgroundRender Background(&m_Ui);
		EXPECT_EQ(TextFill(), TextIdle);
	}
	Frame({48, 88});
	{
		CUiScopedBackgroundRender Background(&m_Ui);
		EXPECT_EQ(IconFill(), IconIdle);
	}

	g_Config.m_QmUiColorInterpolation = SavedInterpolation;
}

TEST_F(QmVisualHoverVisibility, PointerInputSuppressionOnlyCoversItsScope)
{
	const CUIRect Row{40, 40, 240, 24};
	Frame({80, 50});
	ASSERT_TRUE(m_Ui.MouseHovered(&Row));
	ASSERT_FALSE(m_Ui.PointerInputSuppressed());

	{
		CUiScopedPointerInputSuppression Suppression(&m_Ui, true);
		EXPECT_TRUE(m_Ui.PointerInputSuppressed());
		// 命中与按钮状态按未按下处理，绘制与外观判定不受影响。
		EXPECT_FALSE(m_Ui.MouseHovered(&Row));
		EXPECT_FALSE(m_Ui.VisualMouseHovered(&Row));
		EXPECT_TRUE(m_Ui.VisualSurfaceHovered(&Row));
		EXPECT_EQ(m_Ui.MouseButton(0), 0);
		EXPECT_EQ(m_Ui.MouseButtonClicked(0), 0);
	}

	EXPECT_FALSE(m_Ui.PointerInputSuppressed());
	EXPECT_TRUE(m_Ui.MouseHovered(&Row));

	// 非激活的作用域只占位，不改变任何判定。
	{
		CUiScopedPointerInputSuppression Suppression(&m_Ui, false);
		EXPECT_FALSE(m_Ui.PointerInputSuppressed());
		EXPECT_TRUE(m_Ui.MouseHovered(&Row));
	}
}

TEST_F(QmVisualHoverVisibility, PressInsideSuppressedContentDoesNotActivate)
{
	CButtonContainer Button;
	const CUIRect Row{40, 40, 240, 24};
	const auto FrameWithButton = [&](bool Pressed) {
		m_Input.m_HeldKey = Pressed ? KEY_MOUSE_1 : 0;
		Frame({80, 50});
	};
	const auto Click = [&]() {
		return m_Ui.DoButtonLogic(&Button, 0, &Row, BUTTONFLAG_LEFT);
	};

	// 按下落在过渡趟内：既不成为活动项，也不会在释放时补发一次点击。
	FrameWithButton(true);
	{
		CUiScopedPointerInputSuppression Suppression(&m_Ui, true);
		EXPECT_EQ(Click(), 0);
	}
	EXPECT_EQ(m_Ui.ActiveItem(), nullptr);
	FrameWithButton(false);
	EXPECT_EQ(Click(), 0);
	EXPECT_EQ(m_Ui.ActiveItem(), nullptr);

	// 过渡开始前已经按住的旧点击同样被取消，不能在过渡结束后补发。
	FrameWithButton(true);
	EXPECT_EQ(Click(), 0);
	ASSERT_EQ(m_Ui.ActiveItem(), static_cast<const void *>(&Button));
	{
		CUiScopedPointerInputSuppression Suppression(&m_Ui, true);
		EXPECT_EQ(Click(), 0);
	}
	EXPECT_EQ(m_Ui.ActiveItem(), nullptr);
	FrameWithButton(false);
	EXPECT_EQ(Click(), 0);

	// 过渡结束后的普通按下/释放仍然正常激活一次。
	FrameWithButton(true);
	EXPECT_EQ(Click(), 0);
	FrameWithButton(false);
	EXPECT_EQ(Click(), 1);
}

TEST_F(QmVisualHoverVisibility, ChatScrollbarHoverDoesNotStartAButtonPress)
{
	const CUIRect Rail{40, 40, 8, 120};
	const CUIRect Thumb{40, 40, 8, 30};
	Frame(Thumb.Center());
	QmDrawChatScrollbar(&m_Ui, Rail, Thumb, false, true);
	EXPECT_EQ(m_Ui.NextHotItem(), nullptr);
	QmDrawChatScrollbar(&m_Ui, Rail, Thumb, true, true);
	EXPECT_EQ(m_Ui.NextHotItem(), QmChatScrollbarId());

	// 聊天尚未开始拖动时，单独绘制悬浮反馈不能接管按键。
	m_Input.m_HeldKey = KEY_MOUSE_1;
	Frame(Thumb.Center());
	QmDrawChatScrollbar(&m_Ui, Rail, Thumb, true, true);
	EXPECT_EQ(m_Ui.ActiveItem(), nullptr);
	m_Ui.SetActiveItem(QmChatScrollbarId());
	QmDrawChatScrollbar(&m_Ui, Rail, Thumb, true, true, true);
	EXPECT_TRUE(m_Ui.IsActiveItem(QmChatScrollbarId()));
}

TEST_F(QmVisualHoverVisibility, ButtonCannotClaimOrExtendAManualDragWithTheSameId)
{
	const CUIRect Rail{40, 40, 8, 120};
	const void *pId = QmChatScrollbarId();
	m_Input.m_HeldKey = KEY_MOUSE_1;
	Frame(Rail.Center());
	m_Ui.SetActiveItem(pId);
	EXPECT_EQ(m_Ui.DoButtonLogic(pId, 0, &Rail, BUTTONFLAG_LEFT), 0);
	EXPECT_TRUE(m_Ui.IsActiveItem(pId));

	// 拖动来源消失后，普通按钮不能替它续期，也不能在松手时补发点击。
	m_Input.m_HeldKey = 0;
	m_Ui.StartCheck();
	Frame(Rail.Center());
	EXPECT_EQ(m_Ui.DoButtonLogic(pId, 0, &Rail, BUTTONFLAG_LEFT), 0);
	m_Ui.FinishCheck();
	EXPECT_EQ(m_Ui.ActiveItem(), nullptr);
}

TEST_F(QmVisualHoverVisibility, ManualCaptureCancelsPreviousButtonReleaseAndAllowsFreshClicks)
{
	CButtonContainer Button;
	const CUIRect Row{40, 40, 240, 24};
	const auto Click = [&]() { return m_Ui.DoButtonLogic(&Button, 0, &Row, BUTTONFLAG_RIGHT); };
	Frame(Row.Center());
	Click();
	m_Input.m_HeldKey = KEY_MOUSE_2;
	Frame(Row.Center());
	ASSERT_EQ(Click(), 0);
	ASSERT_TRUE(m_Ui.IsActiveItem(&Button));

	// 同一个控件切到手动拖动后，旧的右键按下不再属于普通按钮。
	m_Ui.SetActiveItem(&Button);
	m_Input.m_HeldKey = 0;
	Frame(Row.Center());
	EXPECT_EQ(Click(), 0);
	EXPECT_TRUE(m_Ui.IsActiveItem(&Button));
	m_Ui.SetActiveItem(nullptr);

	Frame(Row.Center());
	Click();
	m_Input.m_HeldKey = KEY_MOUSE_2;
	Frame(Row.Center());
	EXPECT_EQ(Click(), 0);
	m_Input.m_HeldKey = 0;
	Frame(Row.Center());
	EXPECT_EQ(Click(), 2);
	EXPECT_EQ(Click(), 0);
}

TEST_F(QmVisualHoverVisibility, ReleasingHiddenFilterDoesNotKeepPreviousPageButtonActive)
{
	CButtonContainer OpenEditor, Back;
	CLineInputBuffered<64> Filter;
	const CUIRect MenuSlot{40, 40, 120, 24};
	const CUIRect BackButton{20, 80, 80, 24};
	IUiContext Context;
	Context.m_pUi = &m_Ui;

	// 导航栏在按下时切页，下一帧不再绘制入口按钮。
	Frame(MenuSlot.Center());
	m_Ui.DoButtonLogic(&OpenEditor, 0, &MenuSlot, BUTTONFLAG_LEFT);
	m_Input.m_HeldKey = KEY_MOUSE_1;
	m_Ui.StartCheck();
	Frame(MenuSlot.Center());
	ASSERT_EQ(ui_widget::CapsuleTabBarPressedIndex(Context, &MenuSlot, 1), 0);
	m_Ui.DoButtonLogic(&OpenEditor, 0, &MenuSlot, BUTTONFLAG_LEFT);
	m_Ui.FinishCheck();
	ASSERT_TRUE(m_Ui.IsActiveItem(&OpenEditor));

	// 绑定页每帧释放已收起的功能选择器搜索框，旧按钮应随页面离开。
	m_Input.m_HeldKey = 0;
	m_Ui.StartCheck();
	Frame(BackButton.Center());
	m_Ui.ReleaseActiveTextInput(&Filter);
	m_Ui.FinishCheck();
	EXPECT_EQ(m_Ui.ActiveItem(), nullptr);
	EXPECT_EQ(m_Ui.HotItem(), nullptr);

	const auto BackFrame = [&](bool Held) {
		m_Input.m_HeldKey = Held ? KEY_MOUSE_1 : 0;
		m_Ui.StartCheck();
		Frame(BackButton.Center());
		const int Result = m_Ui.DoButtonLogic(&Back, 0, &BackButton, BUTTONFLAG_LEFT);
		m_Ui.ReleaseActiveTextInput(&Filter);
		m_Ui.FinishCheck();
		return Result;
	};
	EXPECT_EQ(BackFrame(false), 0);
	EXPECT_EQ(BackFrame(true), 0);
	EXPECT_TRUE(m_Ui.IsActiveItem(&Back));
	EXPECT_EQ(BackFrame(false), 1);
}

TEST_F(QmVisualHoverVisibility, PointerHandoffPreservesPositionAndRequiresANewPress)
{
	CButtonContainer Button;
	const CUIRect Row{40, 40, 240, 24};
	const vec2 Position(80, 50);
	const auto Click = [&]() { return m_Ui.DoButtonLogic(&Button, 0, &Row, BUTTONFLAG_LEFT); };

	Frame(Position);
	Click();
	m_Input.m_HeldKey = KEY_MOUSE_1;
	Frame(Position);
	Click();
	ASSERT_EQ(m_Ui.ActiveItem(), static_cast<const void *>(&Button));

	const vec2 Remembered = m_Ui.UpdatedMousePos();
	m_Ui.ResetPointerInputForHandoff();
	EXPECT_EQ(m_Ui.UpdatedMousePos(), Remembered);
	Frame(Position);
	EXPECT_EQ(m_Ui.MouseButton(0), 0);
	EXPECT_EQ(Click(), 0);
	Frame(Position);
	EXPECT_EQ(Click(), 0);
	EXPECT_EQ(m_Ui.ActiveItem(), nullptr);

	m_Input.m_HeldKey = 0;
	Frame(Position);
	EXPECT_EQ(Click(), 0);
	m_Input.m_HeldKey = KEY_MOUSE_1;
	Frame(Position);
	EXPECT_EQ(Click(), 0);
	ASSERT_EQ(m_Ui.ActiveItem(), static_cast<const void *>(&Button));
	m_Input.m_HeldKey = 0;
	Frame(Position);
	EXPECT_EQ(Click(), 1);
}
