#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/qmclient/bind_keyboard_2d.h>
#include <game/client/components/qmclient/bind_keyboard_2d_blur.h>
#include <game/client/components/qmclient/bind_keyboard_2d_keycap.h>
#include <game/client/components/qmclient/bind_studio_layout.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>
#include <test/support/qm_anim_test_helpers.h>

#include <unordered_map>

namespace
{
	bool RectsOverlap(const CUIRect &A, const CUIRect &B)
	{
		if(A.w <= 0.0f || A.h <= 0.0f || B.w <= 0.0f || B.h <= 0.0f)
			return false;
		return A.x < B.x + B.w - 0.01f &&
		       A.x + A.w > B.x + 0.01f &&
		       A.y < B.y + B.h - 0.01f &&
		       A.y + A.h > B.y + 0.01f;
	}

	bool RectInsideScreen(const CUIRect &Inner, const CUIRect &Screen)
	{
		return Inner.w > 0.0f &&
		       Inner.h > 0.0f &&
		       Inner.x >= Screen.x - 0.01f &&
		       Inner.y >= Screen.y - 0.01f &&
		       Inner.x + Inner.w <= Screen.x + Screen.w + 0.01f &&
		       Inner.y + Inner.h <= Screen.y + Screen.h + 0.01f;
	}
} // namespace

TEST(QmBindStudioLayout, StudioTokensStayMoreCompactThanSettingsMetrics)
{
	const SSettingsContentMetrics SettingsMetrics = ResolveSettingsContentMetrics(1066.67f);
	const SSettingsContentMetrics StudioMetrics = qm_bind_studio::ResolveBindStudioMetrics(1066.67f);

	EXPECT_LT(StudioMetrics.m_BodySize, SettingsMetrics.m_BodySize);
	EXPECT_LT(StudioMetrics.m_SmallSize, SettingsMetrics.m_SmallSize);
	EXPECT_LT(StudioMetrics.m_HeadlineSize, SettingsMetrics.m_HeadlineSize);
	EXPECT_LT(StudioMetrics.m_LineHeight, SettingsMetrics.m_LineHeight);
	EXPECT_LT(ui_token::bind_studio::TOP_ISLAND_WIDTH_COMPACT, ui_token::bind_studio::TOP_ISLAND_WIDTH_EXPANDED);
	EXPECT_LT(ui_token::bind_studio::BOTTOM_ISLAND_WIDTH_COMPACT, ui_token::bind_studio::BOTTOM_ISLAND_WIDTH_EXPANDED);
	EXPECT_LT(ui_token::bind_studio::ISLAND_HEIGHT_COMPACT, ui_token::bind_studio::BOTTOM_ISLAND_HEIGHT_EXPANDED);
}

TEST(QmBindStudioLayout, FloatingIslandsStayWithinBoundsAndNeverOverlapAcrossExtremeResolutions)
{
	constexpr CUIRect aScreens[] = {
		{0.0f, 0.0f, 800.0f, 600.0f},
		{0.0f, 0.0f, 1066.67f, 600.0f},
		{0.0f, 0.0f, 1920.0f, 1080.0f},
		{0.0f, 0.0f, 2560.0f, 1440.0f},
		{0.0f, 0.0f, 3840.0f, 2160.0f},
	};
	constexpr float aProgress[] = {0.0f, 0.5f, 1.0f};

	for(const CUIRect &Screen : aScreens)
	{
		const float Scale = qm_bind_studio::ResolveBindStudioScale(Screen.w);
		for(const float TopP : aProgress)
		{
			for(const float BotP : aProgress)
			{
				for(const float DrawerP : aProgress)
				{
					const auto Layout = qm_bind_studio::ComputeBindStudioLayout(
						Screen, Scale, TopP, BotP, DrawerP, Screen.x + Screen.w * 0.5f, Screen.y + Screen.h * 0.5f, 1.0f);
					EXPECT_TRUE(RectInsideScreen(Layout.m_TopLeftSubIsland, Screen));
					EXPECT_TRUE(RectInsideScreen(Layout.m_TopIsland, Screen));
					EXPECT_TRUE(RectInsideScreen(Layout.m_TopSubIsland, Screen));
					EXPECT_TRUE(RectInsideScreen(Layout.m_BottomIsland, Screen));
					EXPECT_TRUE(RectInsideScreen(Layout.m_RightCollapsedTab, Screen));
					EXPECT_FALSE(RectsOverlap(Layout.m_TopLeftSubIsland, Layout.m_TopIsland));
					EXPECT_FALSE(RectsOverlap(Layout.m_TopLeftSubIsland, Layout.m_TopSubIsland));
					EXPECT_FALSE(RectsOverlap(Layout.m_TopLeftSubIsland, Layout.m_BottomIsland));
					EXPECT_FALSE(RectsOverlap(Layout.m_TopIsland, Layout.m_TopSubIsland));
					EXPECT_FALSE(RectsOverlap(Layout.m_TopSubIsland, Layout.m_BottomIsland));
					EXPECT_FALSE(RectsOverlap(Layout.m_TopIsland, Layout.m_BottomIsland));
					if(DrawerP >= 0.99f)
					{
						EXPECT_TRUE(RectInsideScreen(Layout.m_RightDrawer, Screen));
						EXPECT_FALSE(RectsOverlap(Layout.m_TopLeftSubIsland, Layout.m_RightDrawer));
						EXPECT_FALSE(RectsOverlap(Layout.m_TopIsland, Layout.m_RightDrawer));
						EXPECT_FALSE(RectsOverlap(Layout.m_TopSubIsland, Layout.m_RightDrawer));
						EXPECT_FALSE(RectsOverlap(Layout.m_BottomIsland, Layout.m_RightDrawer));
					}
					else if(DrawerP <= 0.01f)
					{
						EXPECT_FALSE(RectsOverlap(Layout.m_TopLeftSubIsland, Layout.m_RightCollapsedTab));
						EXPECT_FALSE(RectsOverlap(Layout.m_TopIsland, Layout.m_RightCollapsedTab));
						EXPECT_FALSE(RectsOverlap(Layout.m_TopSubIsland, Layout.m_RightCollapsedTab));
						EXPECT_FALSE(RectsOverlap(Layout.m_BottomIsland, Layout.m_RightCollapsedTab));
					}
				}
			}
		}
	}
}

TEST(QmBindStudioLayout, HoverRevealPinAndActiveInputControlDrawerAndIslandTargets)
{
	const CUIRect Screen{0.0f, 0.0f, 1066.67f, 600.0f};
	const float Scale = qm_bind_studio::ResolveBindStudioScale(Screen.w);
	const auto IdleLayout = qm_bind_studio::ComputeBindStudioLayout(Screen, Scale, 0.0f, 0.0f, 0.0f, 500.0f, 300.0f);
	EXPECT_FALSE(IdleLayout.m_PointerOccludes3D);

	qm_bind_studio::SChromeState Chrome;
	const auto IdleTargets = qm_bind_studio::EvaluateBindStudioTargets(Screen, Scale, Chrome, IdleLayout, 500.0f, 300.0f, false, false, false);
	EXPECT_FALSE(IdleTargets.m_TopExpanded);
	EXPECT_FALSE(IdleTargets.m_BottomExpanded);
	EXPECT_FALSE(IdleTargets.m_DrawerVisible);

	// 悬停顶部、底部与右侧唤醒带，分别展开对应模块
	const auto TopHover = qm_bind_studio::EvaluateBindStudioTargets(Screen, Scale, Chrome, IdleLayout, Screen.w * 0.5f, 12.0f, false, false, false);
	EXPECT_TRUE(TopHover.m_TopExpanded);
	EXPECT_FALSE(TopHover.m_BottomExpanded);
	EXPECT_FALSE(TopHover.m_DrawerVisible);

	const auto BottomHover = qm_bind_studio::EvaluateBindStudioTargets(Screen, Scale, Chrome, IdleLayout, Screen.w * 0.5f, Screen.h - 12.0f, false, false, false);
	EXPECT_FALSE(BottomHover.m_TopExpanded);
	EXPECT_TRUE(BottomHover.m_BottomExpanded);
	EXPECT_FALSE(BottomHover.m_DrawerVisible);

	const auto RightEdgeHover = qm_bind_studio::EvaluateBindStudioTargets(Screen, Scale, Chrome, IdleLayout, Screen.w - 8.0f, Screen.h * 0.5f, false, false, false);
	EXPECT_TRUE(RightEdgeHover.m_DrawerVisible);

	// 在键盘中央输入/弹窗/按键捕获期间离开抽屉，抽屉保持打开防止打断编辑
	const auto TypingGuard = qm_bind_studio::EvaluateBindStudioTargets(Screen, Scale, Chrome, IdleLayout, 200.0f, 300.0f, true, false, false);
	EXPECT_TRUE(TypingGuard.m_DrawerVisible);

	// 点击 3D 键帽后即使指针仍在画面正中，抽屉也保持打开
	Chrome.m_DrawerHeldByKeyClick = true;
	const auto KeyHeld = qm_bind_studio::EvaluateBindStudioTargets(Screen, Scale, Chrome, IdleLayout, 420.0f, 300.0f, false, false, false);
	EXPECT_TRUE(KeyHeld.m_DrawerVisible);

	// 抽屉完全展开时指针落在抽屉内会屏蔽底层 3D 视口交互
	const auto OpenLayout = qm_bind_studio::ComputeBindStudioLayout(Screen, Scale, 0.0f, 0.0f, 1.0f, Screen.w - 40.0f, Screen.h * 0.5f);
	EXPECT_TRUE(OpenLayout.m_PointerOccludes3D);

	// 右副灵动岛弹出时指针悬停其上同样屏蔽 3D 视口交互
	const auto SubProbe = qm_bind_studio::ComputeBindStudioLayout(Screen, Scale, 0.0f, 0.0f, 0.0f, 500.0f, 300.0f, 1.0f);
	const auto SubHover = qm_bind_studio::ComputeBindStudioLayout(
		Screen, Scale, 0.0f, 0.0f, 0.0f,
		SubProbe.m_TopSubIsland.x + SubProbe.m_TopSubIsland.w * 0.5f,
		SubProbe.m_TopSubIsland.y + SubProbe.m_TopSubIsland.h * 0.5f,
		1.0f);
	EXPECT_TRUE(SubHover.m_PointerOccludes3D);

	// 左侧常驻返回副灵动岛悬停也屏蔽 3D 视口交互
	const auto LeftSubHover = qm_bind_studio::ComputeBindStudioLayout(
		Screen, Scale, 0.0f, 0.0f, 0.0f,
		SubProbe.m_TopLeftSubIsland.x + SubProbe.m_TopLeftSubIsland.w * 0.5f,
		SubProbe.m_TopLeftSubIsland.y + SubProbe.m_TopLeftSubIsland.h * 0.5f,
		0.0f);
	EXPECT_TRUE(LeftSubHover.m_PointerOccludes3D);
}

TEST(QmBindStudioLayout, TopIslandRequiresDwellAndKeepsClusterExpandedAcrossSubIslands)
{
	const CUIRect Screen{0.0f, 0.0f, 1920.0f, 1080.0f};
	const float Scale = qm_bind_studio::ResolveBindStudioScale(Screen.w);
	const auto CompactLayout = qm_bind_studio::ComputeBindStudioLayout(Screen, Scale, 0.0f, 0.0f, 0.0f, 500.0f, 500.0f, 1.0f);

	// 顶部收折态外部空白区不应触发展开
	qm_bind_studio::SChromeState Chrome;
	const float SkyLeftX = CompactLayout.m_TopIsland.x - 140.0f;
	const auto SkyHover = qm_bind_studio::EvaluateBindStudioTargets(
		Screen, Scale, Chrome, CompactLayout,
		SkyLeftX, CompactLayout.m_TopIsland.y + CompactLayout.m_TopIsland.h * 0.5f,
		false, false, false, 0.30f, &Chrome);
	EXPECT_FALSE(SkyHover.m_TopExpanded);

	// 移入紧凑主岛未满 0.11s 驻留阈值时不展开，跨过阈值后展开
	const float CenterX = CompactLayout.m_TopIsland.x + CompactLayout.m_TopIsland.w * 0.5f;
	const float CenterY = CompactLayout.m_TopIsland.y + CompactLayout.m_TopIsland.h * 0.5f;
	const auto EarlyHover = qm_bind_studio::EvaluateBindStudioTargets(
		Screen, Scale, Chrome, CompactLayout, CenterX, CenterY, false, false, false, 0.05f, &Chrome);
	EXPECT_FALSE(EarlyHover.m_TopExpanded);

	const auto DwellHover = qm_bind_studio::EvaluateBindStudioTargets(
		Screen, Scale, Chrome, CompactLayout, CenterX, CenterY, false, false, false, 0.08f, &Chrome);
	EXPECT_TRUE(DwellHover.m_TopExpanded);

	// 展开后指针穿过间距移到右副灵动岛与左副灵动岛，仍保持展开不回缩
	const auto ExpandedLayout = qm_bind_studio::ComputeBindStudioLayout(Screen, Scale, 1.0f, 0.0f, 0.0f, CenterX, CenterY, 1.0f);
	const float GapToRightX = ExpandedLayout.m_TopIsland.x + ExpandedLayout.m_TopIsland.w + 2.0f;
	const auto BridgeRight = qm_bind_studio::EvaluateBindStudioTargets(
		Screen, Scale, Chrome, ExpandedLayout, GapToRightX, CenterY, false, false, false, 0.04f, &Chrome);
	EXPECT_TRUE(BridgeRight.m_TopExpanded);

	const float RightSubCenterX = ExpandedLayout.m_TopSubIsland.x + ExpandedLayout.m_TopSubIsland.w * 0.5f;
	const auto OnRightSub = qm_bind_studio::EvaluateBindStudioTargets(
		Screen, Scale, Chrome, ExpandedLayout, RightSubCenterX, CenterY, false, false, false, 0.30f, &Chrome);
	EXPECT_TRUE(OnRightSub.m_TopExpanded);

	const float LeftSubCenterX = ExpandedLayout.m_TopLeftSubIsland.x + ExpandedLayout.m_TopLeftSubIsland.w * 0.5f;
	const auto OnLeftSub = qm_bind_studio::EvaluateBindStudioTargets(
		Screen, Scale, Chrome, ExpandedLayout, LeftSubCenterX, CenterY, false, false, false, 0.30f, &Chrome);
	EXPECT_TRUE(OnLeftSub.m_TopExpanded);

	// 离开整簇区域后先处于 0.24s 宽限期内保持展开，超过宽限期后才收回
	const auto GraceHold = qm_bind_studio::EvaluateBindStudioTargets(
		Screen, Scale, Chrome, ExpandedLayout, Screen.w * 0.5f, 400.0f, false, false, false, 0.10f, &Chrome);
	EXPECT_TRUE(GraceHold.m_TopExpanded);

	const auto Released = qm_bind_studio::EvaluateBindStudioTargets(
		Screen, Scale, Chrome, ExpandedLayout, Screen.w * 0.5f, 400.0f, false, false, false, 0.20f, &Chrome);
	EXPECT_FALSE(Released.m_TopExpanded);
}

TEST(QmBindStudioLayout, CompactModeButtonsDoNotExpandOutFromUnderThePointer)
{
	using namespace qm_bind_studio;
	const CUIRect Screen{0.0f, 0.0f, 1066.67f, 600.0f};
	const float Scale = ResolveBindStudioScale(Screen.w);
	const auto Layout = ComputeBindStudioLayout(Screen, Scale, 0, 0, 0, 0, 0);
	const CUIRect Selector = CompactCanvasSelector(Layout.m_TopIsland, Scale);
	ASSERT_TRUE(RectInsideScreen(Selector, Layout.m_TopIsland));
	SChromeState Chrome;
	for(int i = 0; i < 3; ++i)
	{
		const float X = Selector.x + (i + 0.5f) * Selector.w / 3.0f;
		const auto Targets = EvaluateBindStudioTargets(Screen, Scale, Chrome, Layout, X, Selector.Center().y, false, false, false, 0.25f, &Chrome);
		EXPECT_FALSE(Targets.m_TopExpanded);
	}
	const auto Summary = Layout.m_TopIsland.Center();
	EXPECT_TRUE(EvaluateBindStudioTargets(Screen, Scale, Chrome, Layout, Summary.x, Summary.y, false, false, false, 0.25f, &Chrome).m_TopExpanded);
}

TEST(QmBindStudioLayout, FixedColumnsKeepTheToolbarAndKeysSeparateFromTheInspector)
{
	using namespace qm_bind_studio;
	const CUIRect aScreens[] = {{0, 0, 640, 480}, {0, 0, 800, 600}, {20, 50, 1066, 600}, {0, 0, 1422, 600}, {0, 0, 2560, 1080}};
	for(const auto &Screen : aScreens)
	{
		const float Scale = ResolveBindStudioMetrics(Screen.w, ECanvasMode::KEYBOARD_2D).m_UiScale;
		const auto Layout = LayoutWorkspace2D(Screen, Scale);
		EXPECT_TRUE(RectInsideScreen(Layout.m_Inspector, Screen));
		EXPECT_TRUE(RectInsideScreen(Layout.m_Canvas, Screen));
		EXPECT_FALSE(RectsOverlap(Layout.m_Canvas, Layout.m_Inspector));
		EXPECT_FLOAT_EQ(Layout.m_Canvas.y, Layout.m_Inspector.y);
		EXPECT_FLOAT_EQ(Layout.m_Canvas.h, Layout.m_Inspector.h);
		EXPECT_FLOAT_EQ(Layout.m_Modes.x, Layout.m_Inspector.x);
		EXPECT_FLOAT_EQ(Layout.m_Modes.w, Layout.m_Inspector.w);
		EXPECT_FALSE(RectsOverlap(Layout.m_Back, Layout.m_Models));
		EXPECT_FALSE(RectsOverlap(Layout.m_Models, Layout.m_Modes));
		for(const auto &Rect : {Layout.m_Back, Layout.m_Models, Layout.m_Modes})
		{
			EXPECT_TRUE(RectInsideScreen(Rect, Screen));
			EXPECT_FALSE(RectsOverlap(Rect, Layout.m_Canvas));
			EXPECT_FALSE(RectsOverlap(Rect, Layout.m_Inspector));
		}
		for(const auto Grid : {vec2(23.0f, 6.35f), vec2(4.0f, 6.0f)})
		{
			const auto Board = LayoutKeyboard2D(Layout.m_Canvas, Grid, 7);
			ASSERT_GT(Board.m_Pitch, 0.0f);
			EXPECT_NEAR(Board.m_Board.Center().x, Layout.m_Canvas.Center().x, 0.01f);
			EXPECT_NEAR(Board.m_Mouse.Center().x, Layout.m_Canvas.Center().x, 0.01f);
			EXPECT_FALSE(RectsOverlap(Board.m_Board, Board.m_Mouse));
			const auto TopLeft = Board.KeyRect(0, 0, 1, 1);
			const auto TallEnter = Board.KeyRect(Grid.x - 1, Grid.y - 2, 1, 2);
			EXPECT_FLOAT_EQ(TopLeft.w, TopLeft.h);
			EXPECT_GT(TallEnter.h, TopLeft.h * 2);
			for(const auto &Rect : {TopLeft, TallEnter, Board.MouseRect(0), Board.MouseRect(6)})
			{
				EXPECT_TRUE(RectInsideScreen(Rect, Layout.m_Canvas));
				EXPECT_FALSE(RectsOverlap(Rect, Layout.m_Inspector));
			}
		}
	}
}

TEST(QmBindStudioLayout, HoverFollowsImmediatelyAndClickProtectsTheRouteToTheInspector)
{
	qm_bind_studio::SKeyboard2DPointer Input;
	using EPhase = qm_bind_studio::SKeyboard2DPointer::EPhase;
	EXPECT_EQ(Input.Update(KEY_W, false, EPhase::HOVER).m_Focus, KEY_W);
	EXPECT_EQ(Input.Update(KEY_A, false, EPhase::HOVER).m_Focus, KEY_A);
	Input.Update(KEY_A, false, EPhase::PRESS);
	const auto Click = Input.Update(KEY_A, false, EPhase::RELEASE);
	EXPECT_TRUE(Click.m_Clicked);
	EXPECT_EQ(Click.m_Focus, KEY_A);
	EXPECT_TRUE(Input.Locked());
	for(int Key : {KEY_S, KEY_D, KEY_UNKNOWN, KEY_KP_ENTER, KEY_MOUSE_3})
		EXPECT_EQ(Input.Update(Key, false, EPhase::HOVER).m_Focus, KEY_UNKNOWN);

	// 弹窗挡着右栏时不能解除锁定。
	Input.Update(KEY_UNKNOWN, true, EPhase::BLOCKED);
	EXPECT_EQ(Input.Update(KEY_D, false, EPhase::HOVER).m_Focus, KEY_UNKNOWN);
	EXPECT_EQ(Input.Update(KEY_UNKNOWN, true, EPhase::HOVER).m_Focus, KEY_UNKNOWN);
	EXPECT_EQ(Input.Update(KEY_UNKNOWN, false, EPhase::HOVER).m_Focus, KEY_UNKNOWN);
	EXPECT_TRUE(Input.Locked());
	EXPECT_EQ(Input.Update(KEY_MOUSE_5, false, EPhase::HOVER).m_Focus, KEY_MOUSE_5);
	EXPECT_FALSE(Input.Locked());
	EXPECT_EQ(Input.Update(KEY_SPACE, false, EPhase::HOVER).m_Focus, KEY_SPACE);
}

TEST(QmBindStudioLayout, KeyboardClickMustStartAndEndOnTheSameUnobstructedKey)
{
	qm_bind_studio::SKeyboard2DPointer Input;
	using EPhase = qm_bind_studio::SKeyboard2DPointer::EPhase;
	EXPECT_FALSE(Input.Update(KEY_A, false, EPhase::PRESS).m_Clicked);
	EXPECT_EQ(Input.Update(KEY_D, false, EPhase::DRAG).m_Focus, KEY_UNKNOWN);
	EXPECT_FALSE(Input.Update(KEY_D, false, EPhase::RELEASE).m_Clicked);
	EXPECT_FALSE(Input.Locked());
	Input.Update(KEY_A, false, EPhase::PRESS);
	EXPECT_EQ(Input.Update(KEY_A, false, EPhase::BLOCKED).m_Focus, KEY_UNKNOWN);
	EXPECT_FALSE(Input.Update(KEY_A, false, EPhase::RELEASE).m_Clicked);

	// 已锁定时也可以直接点另一个键，只有完整点击才换锁。
	for(int Key : {KEY_A, KEY_SPACE, KEY_KP_ENTER, KEY_MOUSE_WHEEL_DOWN, KEY_MOUSE_5})
	{
		EXPECT_FALSE(Input.Update(Key, false, EPhase::PRESS).m_Clicked);
		const auto Released = Input.Update(Key, false, EPhase::RELEASE);
		EXPECT_TRUE(Released.m_Clicked);
		EXPECT_EQ(Released.m_Focus, Key);
		EXPECT_FALSE(Input.Update(Key, false, EPhase::RELEASE).m_Clicked);
		EXPECT_TRUE(Input.Locked());
	}
}

TEST(QmBindStudioLayout, ObliqueCameraKeepsItsPivotFixedAndMagnifiesNearbyKeys)
{
	using namespace qm_bind_studio;
	const auto Board = LayoutKeyboard2D({20, 30, 820, 520}, vec2(23.0f, 6.35f), 7);
	const auto Pivot = Board.KeyRect(5, 2, 1, 1).Center();
	const auto Top = Board.KeyRect(5, 0, 1, 1).Center();
	const auto Bottom = Board.KeyRect(5, 5, 1, 1).Center();
	const vec2 Across(Board.m_Pitch, 0.0f);
	const SKeyboard2DCamera Flat(Board, Pivot, 0.0f);
	EXPECT_EQ(Flat.Project(Top), Top);
	EXPECT_EQ(Flat.Project(Bottom), Bottom);
	for(float Amount : {0.0f, 0.15f, 0.72f, 1.0f, 0.48f, 0.0f})
	{
		const SKeyboard2DCamera Camera(Board, Pivot, Amount);
		EXPECT_EQ(Camera.Project(Pivot), Pivot);
		for(const auto &Point : {Top, Bottom, Board.m_Board.TopLeft(), Board.MouseRect(6).Center()})
		{
			const vec2 Recovered = Camera.Unproject(Camera.Project(Point));
			EXPECT_NEAR(Recovered.x, Point.x, 0.001f);
			EXPECT_NEAR(Recovered.y, Point.y, 0.001f);
		}
	}
	const SKeyboard2DCamera Close(Board, Pivot, 1.0f);
	EXPECT_GT(length(Close.Project(Pivot + Across) - Pivot), Board.m_Pitch * 1.4f);
	EXPECT_GT(Close.Project(Pivot + Across).y, Pivot.y);
	EXPECT_GT(length(Close.Project(Bottom + Across) - Close.Project(Bottom)),
		length(Close.Project(Top + Across) - Close.Project(Top)));
}

TEST(QmBindStudioLayout, DepthOfFieldKeepsWholeLongKeysAndNeighborsClear)
{
	using namespace qm_bind_studio;
	const auto Board = LayoutKeyboard2D({20, 30, 820, 520}, vec2(23.0f, 6.35f), 7);
	for(const auto &Key : {Board.KeyRect(0, 0, 1, 1), Board.KeyRect(3, 5, 6.25f, 1), Board.KeyRect(22, 4, 1, 2), Board.MouseRect(0)})
	{
		const SKeyboard2DCamera Camera(Board, Key.Center(), 1.0f);
		const SKeyboard2DFocus Focus(Camera, Key, Key, Board.m_Pitch);
		for(float X : {-1.0f, 0.0f, 1.0f})
			for(float Y : {-1.0f, 0.0f, 1.0f})
			{
				const vec2 Offset(X * Board.m_Pitch, Y * Board.m_Pitch);
				EXPECT_FLOAT_EQ(Focus.BlurAt(Camera.Project(Key.TopLeft() + Offset)), 0.0f);
				EXPECT_FLOAT_EQ(Focus.BlurAt(Camera.Project(Key.TopLeft() + Key.Size() + Offset)), 0.0f);
			}
		const vec2 Right(Focus.m_Clear.x + Focus.m_Clear.w, Focus.m_Clear.Center().y);
		const float Near = Focus.BlurAt(Right + vec2(Board.m_Pitch, 0.0f));
		const float Far = Focus.BlurAt(Right + vec2(3.0f * Board.m_Pitch, 0.0f));
		EXPECT_GT(Near, 0.0f);
		EXPECT_GT(Far, Near);
		EXPECT_LT(Far, 1.0f);
		EXPECT_FLOAT_EQ(Focus.BlurAt(Right + vec2(Focus.Outer().w, 0.0f)), 1.0f);
	}
}

TEST(QmBindStudioLayout, CameraSettlesWithoutOvershootAfterReversingDirection)
{
	using namespace qm_bind_studio;
	CScopedQmFullMotion FullMotion;
	CUiV2AnimationRuntime Anim;
	CKeyboard2DMotion Motion;
	const vec2 Start(3.0f, 2.0f);
	const vec2 End(14.0f, 5.0f);
	Motion.UpdateCamera(Anim, Start, true, false);
	EXPECT_EQ(Motion.PivotGrid(), Start);
	EXPECT_FLOAT_EQ(Motion.Progress(), 0.0f);
	Anim.Advance(1.0f / 60.0f);
	Motion.UpdateCamera(Anim, Start, true, false);
	EXPECT_GT(Motion.Progress(), 0.0f);
	EXPECT_LT(Motion.Progress(), 0.2f);
	Motion.UpdateCamera(Anim, End, true, false);
	Anim.Advance(1.0f / 60.0f);
	Motion.UpdateCamera(Anim, End, true, false);
	EXPECT_GT(Motion.PivotGrid().x, Start.x);
	EXPECT_LT(Motion.PivotGrid().x, End.x);

	// 反向之前，后端已经按旧方向推进了一帧，显示值不能继续向旧目标滑动。
	for(int Frame = 0; Frame < 40; ++Frame)
	{
		const float Zoom = Motion.Progress();
		const vec2 Pivot = Motion.PivotGrid();
		Anim.Advance(1.0f / 60.0f);
		Motion.UpdateCamera(Anim, Start, false, false);
		EXPECT_LE(Motion.Progress(), Zoom);
		EXPECT_GE(Motion.Progress(), 0.0f);
		EXPECT_LE(Motion.PivotGrid().x, Pivot.x);
		EXPECT_LE(Motion.PivotGrid().y, Pivot.y);
		EXPECT_GE(Motion.PivotGrid().x, Start.x);
		EXPECT_GE(Motion.PivotGrid().y, Start.y);
	}
	EXPECT_FLOAT_EQ(Motion.Progress(), 0.0f);
	EXPECT_EQ(Motion.PivotGrid(), Start);
	Motion.UpdateCamera(Anim, End, true, false);
	EXPECT_EQ(Motion.PivotGrid(), End);
}

TEST(QmBindStudioLayout, FocusSlidesAndResizesWithoutBlurringTheNewKeyOrItsNeighbors)
{
	using namespace qm_bind_studio;
	CScopedQmFullMotion FullMotion;
	CUiV2AnimationRuntime Anim;
	CKeyboard2DMotion Motion;
	const auto Board = LayoutKeyboard2D({20, 30, 820, 520}, vec2(23.0f, 6.35f), 7);
	const auto Small = Board.KeyRect(2, 4, 1, 1);
	const auto Wide = Board.KeyRect(3, 5, 6.25f, 1);
	Motion.UpdateCamera(Anim, vec2(2.5f, 4.5f), true, false);
	AdvanceQmAnimFor(Anim, 0.6f);
	Motion.UpdateCamera(Anim, vec2(2.5f, 4.5f), true, false);
	Motion.FocusRect(Anim, Board, Small, false);
	Motion.FocusRect(Anim, Board, Wide, false);
	Anim.Advance(1.0f / 60.0f);
	const auto Moving = Motion.FocusRect(Anim, Board, Wide, false);
	EXPECT_GT(Moving.w, Small.w);
	EXPECT_LT(Moving.w, Wide.w);
	EXPECT_GT(Moving.y, Small.y);
	EXPECT_LT(Moving.y, Wide.y);
	const SKeyboard2DCamera Camera(Board, Small.Center(), Motion.Progress());
	const SKeyboard2DFocus Focus(Camera, Wide, Moving, Board.m_Pitch);
	EXPECT_NEAR(Focus.m_Outline.Center().x, Moving.Center().x, 0.001f);
	const vec2 Step(Board.m_Pitch, 0.0f);
	EXPECT_FLOAT_EQ(Focus.BlurAt(Camera.Project(Wide.TopLeft() - Step)), 0.0f);
	EXPECT_FLOAT_EQ(Focus.BlurAt(Camera.Project(Wide.TopLeft() + Wide.Size() + Step)), 0.0f);

	Anim.Advance(1.0f / 60.0f);
	const auto ReadOnly = Motion.FocusRect(Anim, Board, Small, true);
	EXPECT_EQ(ReadOnly.Center(), Moving.Center());
	const auto Reversed = Motion.FocusRect(Anim, Board, Small, false);
	EXPECT_LE(Reversed.w, Moving.w);
	EXPECT_LE(Reversed.Center().x, Moving.Center().x);
	AdvanceQmAnimFor(Anim, 0.4f);
	const auto Rest = Motion.FocusRect(Anim, Board, Small, false);
	EXPECT_NEAR(Rest.x, Small.x, 0.001f);
	EXPECT_NEAR(Rest.w, Small.w, 0.001f);
}

TEST(QmBindStudioLayout, DisablingMotionSettlesTheCurrentCameraAndClearsOldFocus)
{
	using namespace qm_bind_studio;
	CScopedQmFullMotion FullMotion;
	CUiV2AnimationRuntime Anim;
	CKeyboard2DMotion Motion;
	const auto Board = LayoutKeyboard2D({20, 30, 820, 520}, vec2(23.0f, 6.35f), 7);
	const auto First = Board.KeyRect(2, 4, 1, 1);
	const auto Last = Board.MouseRect(3);
	const vec2 Start(2.5f, 4.5f);
	const vec2 End(10.5f, 3.5f);
	Motion.UpdateCamera(Anim, Start, true, false);
	Anim.Advance(1.0f / 60.0f);
	Motion.UpdateCamera(Anim, End, true, false);
	Motion.FocusRect(Anim, Board, First, false);
	Motion.FocusRect(Anim, Board, Last, false);
	g_Config.m_QmUiMotionLevel = 0;
	Motion.UpdateCamera(Anim, End, true, false);
	EXPECT_EQ(Motion.PivotGrid(), End);
	EXPECT_FLOAT_EQ(Motion.Progress(), 1.0f);
	EXPECT_NEAR(Motion.FocusRect(Anim, Board, Last, false).x, Last.x, 0.001f);
	Motion.UpdateCamera(Anim, End, false, false);
	EXPECT_FLOAT_EQ(Motion.Progress(), 0.0f);
	Motion.FocusRect(Anim, Board, Last, false);
	g_Config.m_QmUiMotionLevel = 2;
	Motion.UpdateCamera(Anim, Start, true, false);
	Anim.Advance(1.0f / 60.0f);
	Motion.UpdateCamera(Anim, Start, true, false);
	EXPECT_NEAR(Motion.FocusRect(Anim, Board, First, false).x, First.x, 0.001f);
}

TEST(QmBindStudioKeycaps, EmptyKeysHaveLightLegendsAndThinOutlinesWhileSelectionFillsTheWholeKey)
{
	using namespace qm_bind_studio;
	const CUIRect Key{40, 50, 48, 48};
	const ColorRGBA Accent(0.40f, 0.75f, 1.0f);
	const auto Empty = ResolveKeycapStyle(KEY_F, false, false, 0.0f, Accent, Key.h, 1.0f);
	const auto Bound = ResolveKeycapStyle(KEY_F, true, false, 0.0f, Accent, Key.h, 1.0f);
	const float Dark = UiSurfaceLuminance(Empty.m_Face);
	EXPECT_GT((UiSurfaceLuminance(Bound.m_Face) + 0.05f) / (Dark + 0.05f), 5.0f);
	EXPECT_GT((UiSurfaceLuminance(Empty.m_Ink) + 0.05f) / (Dark + 0.05f), 4.5f);
	EXPECT_FLOAT_EQ(Bound.m_Stroke, 0.0f);
	int Layers = 0;
	Empty.ForEachLayer(Key, false, [&](const CUIRect &Rect, bool Solid, ColorRGBA Color) {
		EXPECT_EQ(Solid, Layers == 1);
		EXPECT_EQ(Color, Solid ? Empty.m_Face : Empty.m_Ink);
		EXPECT_NEAR(Rect.Center().x, Key.Center().x, 0.001f);
		if(Solid)
		{
			EXPECT_GT(Rect.x, Key.x);
			EXPECT_LT(Rect.x - Key.x, 1.5f);
		}
		++Layers;
	});
	EXPECT_EQ(Layers, 2);
	for(bool HasBind : {false, true})
	{
		const auto Selected = ResolveKeycapStyle(KEY_F, HasBind, true, 0.8f, Accent, Key.h, 1.0f);
		Layers = 0;
		Selected.ForEachLayer(Key, false, [&](const CUIRect &Rect, bool Solid, ColorRGBA Color) {
			EXPECT_TRUE(Solid);
			EXPECT_EQ(Color, Accent);
			EXPECT_EQ(Rect.Size(), Key.Size());
			++Layers;
		});
		EXPECT_EQ(Layers, 1);
	}
}

TEST(QmBindStudioKeycaps, RotatedKeycapsSampleTransparentMarginsWithoutSplittingTheLongKey)
{
	using namespace qm_bind_studio;
	for(const int Key : {KEY_A, KEY_SPACE, KEY_KP_PLUS, KEY_MOUSE_WHEEL_UP})
	{
		const auto Image = KeycapImage(Key);
		const CUIRect Rect{40, 60, Key == KEY_SPACE ? 295.0f : 44.0f, Key == KEY_KP_PLUS ? 95.0f : 44.0f};
		for(bool Solid : {true, false})
		{
			const int Tile = Solid ? Image.m_Solid : Image.m_Outline;
			const float TileX = static_cast<float>(Tile % KEYCAP_COLUMNS);
			const float TileY = static_cast<float>(KEYCAP_ROWS - 1 - Tile / KEYCAP_COLUMNS);
			int Slices = 0;
			vec4 Previous{};
			ForEachKeycapSlice(Rect, Image, Solid, [&](vec4 Bounds, vec4 UV) {
				EXPECT_GT(UV.x * KEYCAP_COLUMNS, TileX);
				EXPECT_GT(UV.y * KEYCAP_ROWS, TileY);
				EXPECT_LT(UV.z * KEYCAP_COLUMNS, TileX + 1.0f);
				EXPECT_LT(UV.w * KEYCAP_ROWS, TileY + 1.0f);
				if(Slices == 0)
				{
					EXPECT_LT(Bounds.x, Rect.x);
					EXPECT_LT(Bounds.y, Rect.y);
					EXPECT_LT((UV.x * KEYCAP_COLUMNS - TileX) * KEYCAP_TILE, (KEYCAP_TILE - Image.m_Width) * 0.5f);
				}
				else if(Key == KEY_SPACE)
					EXPECT_FLOAT_EQ(Bounds.x, Previous.z);
				else
					EXPECT_FLOAT_EQ(Bounds.y, Previous.w);
				Previous = Bounds;
				++Slices;
			});
			EXPECT_EQ(Slices, Key == KEY_SPACE || Key == KEY_KP_PLUS ? 5 : 1);
			EXPECT_GT(Previous.z, Rect.x + Rect.w);
			EXPECT_GT(Previous.w, Rect.y + Rect.h);
		}
	}
}

namespace
{
	class CKeyboardTargetGraphics final : public CIconBenchmarkGraphics
	{
	public:
		std::unordered_map<int, ivec2> m_Sizes;
		CRenderTargetHandle m_Active;
		ivec2 m_BlurSize{};
		ivec2 m_FocusSize{};
		bool m_RejectLargeTarget = false;
		bool m_Resolved = false;

		bool IsRenderTargetGaussianBlurSupported() const override { return true; }
		CRenderTargetHandle CreateRenderTarget(int Width, int Height) override
		{
			if(m_RejectLargeTarget && Width > 1000)
				return {};
			const auto Target = CreateRenderTargetHandle(m_NextId++);
			m_Sizes.emplace(Target.Id(), ivec2(Width, Height));
			return Target;
		}
		void DestroyRenderTarget(CRenderTargetHandle *pTarget) override
		{
			EXPECT_EQ(m_Sizes.erase(pTarget->Id()), 1u);
			pTarget->Invalidate();
		}
		bool BeginRenderTarget(CRenderTargetHandle Target, ColorRGBA ClearColor) override
		{
			EXPECT_FALSE(m_Active.IsValid());
			m_Active = Target;
			return true;
		}
		void EndRenderTarget() override { m_Active.Invalidate(); }
		void DrawRenderTarget(CRenderTargetHandle Target, const SRenderTargetDrawParams &Params) override
		{
			if(m_Active.IsValid())
			{
				EXPECT_TRUE(Params.m_Opaque);
				EXPECT_EQ(m_Sizes.at(Target.Id()), m_Sizes.at(m_Active.Id()) * 2);
				m_Resolved = true;
			}
			else if(Params.m_EdgeFeather > 0.0f)
				m_FocusSize = m_Sizes.at(Target.Id());
		}
		bool GaussianBlurRenderTarget(CRenderTargetHandle Source, const std::array<CRenderTargetHandle, DUAL_KAWASE_PYRAMID_LEVELS> &aTemporary,
			CRenderTargetHandle Destination, const SGaussianBlurParams &Params) override
		{
			m_BlurSize = m_Sizes.at(Source.Id());
			EXPECT_EQ(m_BlurSize, m_Sizes.at(aTemporary[0].Id()));
			EXPECT_EQ(m_BlurSize, m_Sizes.at(Destination.Id()));
			return true;
		}
	};
}

TEST(QmBindStudioKeycaps, SupersamplingDoesNotEnlargeTheBlurPassOrRequireHighResolutionTargets)
{
	using namespace qm_bind_studio;
	const CUIRect Canvas{0, 0, 900, 600};
	const auto Board = LayoutKeyboard2D(Canvas, vec2(23.0f, 6.35f), 7);
	const auto Key = Board.KeyRect(2, 4, 1, 1);
	const SKeyboard2DCamera Camera(Board, Key.Center(), 1.0f);
	const SKeyboard2DFocus Focus(Camera, Key, Key, Board.m_Pitch);
	for(bool Reject : {false, true})
	{
		CKeyboardTargetGraphics Graphics;
		Graphics.m_RejectLargeTarget = Reject;
		CKeyboard2DBlur Blur;
		int Draws = 0;
		ASSERT_TRUE(Blur.Render(Graphics, Canvas, Focus, 1.5f, [&] {
			EXPECT_EQ(Graphics.m_Sizes.at(Graphics.m_Active.Id()), Reject ? ivec2(900, 600) : ivec2(1800, 1200));
			++Draws;
		}));
		EXPECT_EQ(Draws, 1);
		EXPECT_EQ(Graphics.m_Resolved, !Reject);
		EXPECT_EQ(Graphics.m_BlurSize, ivec2(900, 600));
		EXPECT_EQ(Graphics.m_FocusSize, ivec2(900, 600));
		EXPECT_FALSE(Graphics.m_Active.IsValid());
		Blur.Release(&Graphics);
		EXPECT_TRUE(Graphics.m_Sizes.empty());
	}
}
