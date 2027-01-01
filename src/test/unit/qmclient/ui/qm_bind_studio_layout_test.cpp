#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/qmclient/bind_key_guide.h>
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
}

TEST(QmBindStudioLayout, FullCanvasExtendsBehindTheInspectorWithoutHidingOverviewKeys)
{
	using namespace qm_bind_studio;
	const CUIRect aScreens[] = {{0, 0, 640, 480}, {0, 0, 800, 600}, {20, 50, 1066, 600}, {0, 0, 1422, 600}, {0, 0, 2560, 1080}};
	for(const auto &Screen : aScreens)
	{
		const float Scale = ResolveBindStudioMetrics(Screen.w).m_UiScale;
		const auto Layout = LayoutWorkspace2D(Screen, Scale);
		EXPECT_TRUE(RectInsideScreen(Layout.m_Inspector, Screen));
		EXPECT_TRUE(RectInsideScreen(Layout.m_Canvas, Screen));
		EXPECT_TRUE(RectInsideScreen(Layout.m_Inspector, Layout.m_Canvas));
		EXPECT_TRUE(RectInsideScreen(Layout.m_KeyboardArea, Layout.m_Canvas));
		EXPECT_FALSE(RectsOverlap(Layout.m_KeyboardArea, Layout.m_Inspector));
		EXPECT_TRUE(RectInsideScreen(Layout.Grip(Scale), Layout.m_Inspector));
		EXPECT_FLOAT_EQ(Layout.m_Cfg.x + Layout.m_Cfg.w, Layout.m_Inspector.x + Layout.m_Inspector.w);
		EXPECT_FALSE(RectsOverlap(Layout.m_Back, Layout.m_Models));
		EXPECT_FALSE(RectsOverlap(Layout.m_Models, Layout.m_Cfg));
		for(const auto &Rect : {Layout.m_Back, Layout.m_Models, Layout.m_Cfg})
		{
			EXPECT_TRUE(RectInsideScreen(Rect, Screen));
			EXPECT_FALSE(RectsOverlap(Rect, Layout.m_Canvas));
			EXPECT_FALSE(RectsOverlap(Rect, Layout.m_Inspector));
		}
		for(const auto Grid : {vec2(23.0f, 6.35f), vec2(4.0f, 6.0f)})
		{
			const auto Board = LayoutKeyboard2D(Layout.m_KeyboardArea, Grid, 7);
			ASSERT_GT(Board.m_Pitch, 0.0f);
			EXPECT_NEAR(Board.m_Board.Center().x, Layout.m_KeyboardArea.Center().x, 0.01f);
			EXPECT_NEAR(Board.m_Mouse.Center().x, Layout.m_KeyboardArea.Center().x, 0.01f);
			EXPECT_FALSE(RectsOverlap(Board.m_Board, Board.m_Mouse));
			const auto TopLeft = Board.KeyRect(0, 0, 1, 1);
			const auto TallEnter = Board.KeyRect(Grid.x - 1, Grid.y - 2, 1, 2);
			EXPECT_FLOAT_EQ(TopLeft.w, TopLeft.h);
			EXPECT_GT(TallEnter.h, TopLeft.h * 2);
			for(const auto &Rect : {TopLeft, TallEnter, Board.MouseRect(0), Board.MouseRect(6)})
			{
				EXPECT_TRUE(RectInsideScreen(Rect, Layout.m_KeyboardArea));
				EXPECT_FALSE(RectsOverlap(Rect, Layout.m_Inspector));
			}
		}
	}
}

TEST(QmBindStudioLayout, DragKeepsTheGrabPointClampsToCanvasAndSurvivesResize)
{
	using namespace qm_bind_studio;
	const CUIRect Screen{50.0f, 25.0f, 1066.0f, 600.0f};
	SInspectorPosition Position;
	auto Layout = LayoutWorkspace2D(Screen, 1.0f, Position);
	const vec2 Start = Layout.Grip(1.0f).Center();
	const vec2 Delta(-105.0f, 10.0f);
	const auto Board = Layout.m_KeyboardArea;
	Position.Begin(Layout, Start);
	Position.Drag(Layout, Start + Delta);
	EXPECT_NEAR(length(Layout.Grip(1.0f).Center() - Start - Delta), 0.0f, 0.001f);
	EXPECT_EQ(Layout.m_KeyboardArea.Center(), Board.Center());
	Position.Drag(Layout, vec2(-100.0f, -100.0f));
	EXPECT_EQ(Layout.m_Inspector.TopLeft(), Layout.m_Canvas.TopLeft());
	const auto Resized = LayoutWorkspace2D({80, 60, 640, 480}, 0.9f, Position);
	EXPECT_EQ(Resized.m_Inspector.TopLeft(), Resized.m_Canvas.TopLeft());
	Position.Drag(Layout, vec2(3000.0f, 3000.0f));
	EXPECT_TRUE(RectInsideScreen(Layout.m_Inspector, Layout.m_Canvas));
	EXPECT_NEAR(length(Layout.m_Inspector.TopLeft() + Layout.m_Inspector.Size() - Layout.m_Canvas.TopLeft() - Layout.m_Canvas.Size()), 0.0f, 0.001f);
}

TEST(QmBindStudioLayout, FloatingControlsRemainSeparateFromTheScrollAreaAfterDragging)
{
	using namespace qm_bind_studio;
	const CUIRect aScreens[] = {{0, 0, 480, 360}, {0, 0, 640, 480}, {20, 50, 1066, 600}, {0, 0, 1422, 600}};
	for(const auto &Screen : aScreens)
	{
		const auto Metrics = ResolveBindStudioMetrics(Screen.w);
		SInspectorPosition Position;
		auto Workspace = LayoutWorkspace2D(Screen, Metrics.m_UiScale);
		const vec2 Start = Workspace.Grip(Metrics.m_UiScale).Center();
		Position.Begin(Workspace, Start);
		Position.Drag(Workspace, Workspace.m_Canvas.TopLeft());
		const auto Inspector = LayoutInspector(Workspace, Metrics);
		const CUIRect aRects[] = {Workspace.Grip(Metrics.m_UiScale), Inspector.m_Icon, Inspector.m_Capture, Inspector.m_Undo,
			Inspector.m_Modifiers, Inspector.m_Tabs, Inspector.m_Content};
		for(const auto &Rect : aRects)
		{
			EXPECT_TRUE(RectInsideScreen(Rect, Workspace.m_Inspector));
			for(const auto &Other : aRects)
			{
				if(&Rect == &Other)
					break;
				EXPECT_FALSE(RectsOverlap(Rect, Other));
			}
		}
		EXPECT_FLOAT_EQ(Inspector.m_Content.x, Inspector.m_Tabs.x);
		EXPECT_FLOAT_EQ(Inspector.m_Content.w, Inspector.m_Tabs.w);
		EXPECT_GT(Inspector.m_Content.h, 2.0f * Metrics.m_ListRowHeight + 2.0f * Metrics.m_InputHeight);
	}
}

TEST(QmBindStudioLayout, CommandAndAddShareTheRowWhenThereIsRoom)
{
	using namespace qm_bind_studio;
	const auto Metrics = ResolveBindStudioMetrics(1066.0f);
	const auto Workspace = LayoutWorkspace2D({0, 0, 1066, 600}, Metrics.m_UiScale);
	CUIRect Row = LayoutInspector(Workspace, Metrics).m_Content;
	Row.h = Metrics.m_InputHeight;
	CUIRect Input = Row, Add{};
	ASSERT_TRUE(SplitCommandRow(Input, Add, 24.0f, Metrics));
	EXPECT_TRUE(RectInsideScreen(Input, Row));
	EXPECT_TRUE(RectInsideScreen(Add, Row));
	EXPECT_GT(Add.x, Input.x + Input.w);
	EXPECT_GT(Input.w, Add.w);
	EXPECT_FLOAT_EQ(Input.h, Add.h);
	EXPECT_FLOAT_EQ(Add.x + Add.w, Row.x + Row.w);
}

TEST(QmBindStudioLayout, WrappingTheAddButtonKeepsTheFullInputWidth)
{
	using namespace qm_bind_studio;
	const auto Metrics = ResolveBindStudioMetrics(640.0f);
	CUIRect Narrow{5, 10, 110, Metrics.m_InputHeight};
	CUIRect Wide{5, 10, 220, Metrics.m_InputHeight};
	CUIRect Add{};
	EXPECT_FALSE(SplitCommandRow(Narrow, Add, 24.0f, Metrics));
	EXPECT_FLOAT_EQ(Narrow.w, 110.0f);
	EXPECT_FALSE(SplitCommandRow(Wide, Add, 165.0f, Metrics));
	EXPECT_FLOAT_EQ(Wide.w, 220.0f);
}

TEST(QmBindStudioLayout, OverviewBadgesDoNotReduceTheCommandWidth)
{
	using namespace qm_bind_studio;
	const auto Metrics = ResolveBindStudioMetrics(640.0f);
	CUIRect Row{20, 80, 180, Metrics.m_ListRowHeight};
	const auto Plain = LayoutOverviewRow(Row, Metrics);
	EXPECT_TRUE(RectInsideScreen(Plain.m_Key, Row));
	EXPECT_TRUE(RectInsideScreen(Plain.m_Command, Row));
	EXPECT_FALSE(RectsOverlap(Plain.m_Key, Plain.m_Command));
	EXPECT_FLOAT_EQ(Plain.m_Badge.h, 0.0f);
	Row.h += Metrics.m_BadgeHeight + Metrics.m_LineSpacing;
	const auto Tagged = LayoutOverviewRow(Row, Metrics);
	EXPECT_TRUE(RectInsideScreen(Tagged.m_Badge, Row));
	EXPECT_GE(Tagged.m_Badge.y, Tagged.m_Command.y + Tagged.m_Command.h);
	EXPECT_FLOAT_EQ(Tagged.m_Badge.x, Tagged.m_Command.x);
	EXPECT_FLOAT_EQ(Plain.m_Command.x, Tagged.m_Command.x);
	EXPECT_FLOAT_EQ(Plain.m_Command.w, Tagged.m_Command.w);
}

TEST(QmBindStudioLayout, LeaderAnchorsStayOnTheProjectedKeyAndReachTheNearestPanelEdge)
{
	using namespace qm_bind_studio;
	const auto Layout = LayoutWorkspace2D({40, 18, 1066, 600}, 1.0f);
	const auto Board = LayoutKeyboard2D(Layout.m_KeyboardArea, vec2(23.0f, 6.35f), 7);
	const CUIRect Key = Board.KeyRect(12.0f, 3.35f, 1.0f, 1.0f);
	CUIRect Left = Layout.m_Inspector;
	Left.x = Layout.m_Canvas.x;
	for(float Progress : {0.0f, 0.25f, 0.6f, 1.0f})
	{
		const SKeyboard2DCamera Camera(Board, Key.Center() + vec2(8, 4), Progress);
		for(const auto &Panel : {Layout.m_Inspector, Left})
		{
			const auto Guide = LayoutKeyGuide(Layout.m_Canvas, Panel, Camera, Key, 1.0f);
			ASSERT_TRUE(Guide.Visible());
			const vec2 Source = Camera.Unproject(Guide.m_Anchor);
			EXPECT_TRUE(PointInRect(Key, Source.x, Source.y));
			EXPECT_FLOAT_EQ(Guide.m_Dock.x, Panel.x > Key.x ? Panel.x : Panel.x + Panel.w);
			EXPECT_FLOAT_EQ(Guide.m_Dock.y, Guide.m_Anchor.y);
			EXPECT_TRUE(PointInRect(Panel, Guide.m_Dock.x, Guide.m_Dock.y));
		}
	}
}

TEST(QmBindStudioLayout, LeaderStartsOnTheVisiblePartOfEdgeKeysAndMouseButtons)
{
	using namespace qm_bind_studio;
	const auto Layout = LayoutWorkspace2D({30, 25, 800, 600}, 1.0f);
	const auto Board = LayoutKeyboard2D(Layout.m_KeyboardArea, vec2(23.0f, 6.35f), 7);
	const CUIRect Top{Layout.m_Inspector.x - 48.0f, Layout.m_Canvas.y + 4.0f, 32.0f, 32.0f};
	for(const auto &Key : {Top, Board.KeyRect(22, 4.35f, 1, 2), Board.KeyRect(3.75f, 5.35f, 6.25f, 1), Board.MouseRect(6)})
	{
		const SKeyboard2DCamera Camera(Board, Key.Center(), 1.0f);
		const auto Guide = LayoutKeyGuide(Layout.m_Canvas, Layout.m_Inspector, Camera, Key, 1.0f);
		ASSERT_TRUE(Guide.Visible());
		const vec2 Source = Camera.Unproject(Guide.m_Anchor);
		EXPECT_TRUE(PointInRect(Key, Source.x, Source.y));
		EXPECT_TRUE(PointInRect(Layout.m_Canvas, Guide.m_Anchor.x, Guide.m_Anchor.y));
		EXPECT_FALSE(PointInRect(Layout.m_Inspector, Guide.m_Anchor.x, Guide.m_Anchor.y));
		EXPECT_TRUE(PointInRect(Layout.m_Inspector, Guide.m_Dock.x, Guide.m_Dock.y));
	}
}

TEST(QmBindStudioLayout, LeaderAttachesVerticallyOrHidesWhenThePanelCoversTheKey)
{
	using namespace qm_bind_studio;
	const CUIRect Canvas{25, 30, 750, 580};
	const auto Board = LayoutKeyboard2D(Canvas, vec2(23.0f, 6.35f), 7);
	const CUIRect Key{320, 260, 40, 42};
	const SKeyboard2DCamera Camera(Board, Key.Center(), 0.9f);
	for(const CUIRect Panel : {CUIRect{230, 62, 260, 160}, CUIRect{230, 365, 260, 180}})
	{
		const auto Guide = LayoutKeyGuide(Canvas, Panel, Camera, Key, 1.0f);
		ASSERT_TRUE(Guide.Visible());
		EXPECT_FLOAT_EQ(Guide.m_Dock.y, Panel.y < Key.y ? Panel.y + Panel.h : Panel.y);
		EXPECT_FLOAT_EQ(Guide.m_Dock.x, Guide.m_Anchor.x);
	}
	EXPECT_FALSE(LayoutKeyGuide(Canvas, Canvas, Camera, Key, 1.0f).Visible());
	EXPECT_FALSE(LayoutKeyGuide(Canvas, {450, 50, 275, 480}, Camera, {}, 1.0f).Visible());
}

TEST(QmBindStudioLayout, DiagonalLeaderMeetsThePanelOutsideItsRoundedCorners)
{
	using namespace qm_bind_studio;
	const CUIRect Canvas{0, 0, 850, 540};
	const CUIRect Panel{510, 165, 260, 235};
	const auto Board = LayoutKeyboard2D(Canvas, vec2(23.0f, 6.35f), 7);
	for(const CUIRect Key : {CUIRect{80, 25, 40, 40}, CUIRect{90, 460, 40, 40}})
	{
		const SKeyboard2DCamera Camera(Board, Key.Center(), 1.0f);
		const auto Guide = LayoutKeyGuide(Canvas, Panel, Camera, Key, 1.0f);
		ASSERT_TRUE(Guide.Visible());
		EXPECT_FLOAT_EQ(Guide.m_Dock.x, Panel.x);
		const float Inset = ui_token::bind_studio::RADIUS_CARD;
		EXPECT_FLOAT_EQ(Guide.m_Dock.y, Key.y < Panel.y ? Panel.y + Inset : Panel.y + Panel.h - Inset);
	}
}

TEST(QmBindStudioLayout, ShortLeaderRemainsVisibleWhenThePanelIsNextToTheKey)
{
	using namespace qm_bind_studio;
	const CUIRect Canvas{0, 0, 600, 350};
	const CUIRect Panel{22, 0, 578, 350};
	const CUIRect Key{1, 120, 20, 25};
	const SKeyboard2DCamera Camera({}, Key.Center(), 0.0f);
	const auto Guide = LayoutKeyGuide(Canvas, Panel, Camera, Key, 1.0f);
	ASSERT_TRUE(Guide.Visible());
	EXPECT_TRUE(PointInRect(Key, Guide.m_Anchor.x, Guide.m_Anchor.y));
	EXPECT_FLOAT_EQ(Guide.m_Dock.x, Panel.x);
	EXPECT_FLOAT_EQ(Guide.m_Dock.y, Guide.m_Anchor.y);
}

TEST(QmBindStudioLayout, ConfirmedKeySurvivesRepeatedTripsToTheInspectorUntilAnotherClick)
{
	qm_bind_studio::SKeyboard2DPointer Input;
	using EPhase = qm_bind_studio::SKeyboard2DPointer::EPhase;
	EXPECT_EQ(Input.Update(KEY_W, false, EPhase::HOVER).m_Focus, KEY_W);
	EXPECT_EQ(Input.Update(KEY_T, false, EPhase::HOVER).m_Focus, KEY_T);
	EXPECT_FALSE(Input.Locked());
	Input.Update(KEY_T, false, EPhase::PRESS);
	const auto Click = Input.Update(KEY_T, false, EPhase::RELEASE);
	ASSERT_TRUE(Click.m_Clicked);
	ASSERT_EQ(Click.m_Focus, KEY_T);
	ASSERT_TRUE(Input.Locked());
	for(int Key : {KEY_RSHIFT, KEY_LEFT, KEY_UNKNOWN, KEY_UP, KEY_MOUSE_3})
	{
		EXPECT_EQ(Input.Update(Key, false, EPhase::HOVER).m_Focus, KEY_UNKNOWN);
		for(auto Phase : {EPhase::HOVER, EPhase::PRESS, EPhase::RELEASE, EPhase::BLOCKED})
			EXPECT_EQ(Input.Update(KEY_UNKNOWN, true, Phase).m_Focus, KEY_UNKNOWN);
		EXPECT_EQ(Input.Update(Key, false, EPhase::HOVER).m_Focus, KEY_UNKNOWN);
		EXPECT_TRUE(Input.Locked());
	}

	EXPECT_EQ(Input.Update(KEY_Y, false, EPhase::PRESS).m_Focus, KEY_UNKNOWN);
	const auto Next = Input.Update(KEY_Y, false, EPhase::RELEASE);
	EXPECT_TRUE(Next.m_Clicked);
	EXPECT_EQ(Next.m_Focus, KEY_Y);
	EXPECT_TRUE(Input.Locked());
	EXPECT_EQ(Input.Update(KEY_MOUSE_5, false, EPhase::HOVER).m_Focus, KEY_UNKNOWN);
}

TEST(QmBindStudioLayout, OnlyACompleteBackgroundClickReleasesTheConfirmedKey)
{
	qm_bind_studio::SKeyboard2DPointer Input;
	using EPhase = qm_bind_studio::SKeyboard2DPointer::EPhase;
	Input.LockKey(KEY_T);
	Input.Update(KEY_UNKNOWN, false, EPhase::RELEASE);
	EXPECT_TRUE(Input.Locked());
	Input.Update(KEY_Y, false, EPhase::PRESS);
	Input.Update(KEY_UNKNOWN, false, EPhase::RELEASE);
	EXPECT_TRUE(Input.Locked());
	Input.Update(KEY_UNKNOWN, false, EPhase::PRESS);
	EXPECT_FALSE(Input.Update(KEY_Y, false, EPhase::RELEASE).m_Clicked);
	EXPECT_TRUE(Input.Locked());
	for(auto Phase : {EPhase::BLOCKED, EPhase::HOVER})
	{
		Input.Update(KEY_UNKNOWN, false, EPhase::PRESS);
		Input.Update(KEY_UNKNOWN, true, Phase);
		Input.Update(KEY_UNKNOWN, false, EPhase::RELEASE);
		EXPECT_TRUE(Input.Locked());
	}

	Input.Update(KEY_UNKNOWN, false, EPhase::PRESS);
	EXPECT_TRUE(Input.Locked());
	const auto Released = Input.Update(KEY_UNKNOWN, false, EPhase::RELEASE);
	EXPECT_FALSE(Released.m_Clicked);
	EXPECT_EQ(Released.m_Focus, KEY_UNKNOWN);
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
		bool m_RejectScratch = false;
		bool m_Resolved = false;
		uint32_t m_Generation = 0;

		uint32_t GraphicsResourcesResetVersion() const override { return m_Generation; }
		bool IsRenderTargetGaussianBlurSupported() const override { return true; }
		CRenderTargetHandle CreateRenderTarget(int Width, int Height) override
		{
			if((m_RejectLargeTarget && Width > 1000) || (m_RejectScratch && m_Sizes.size() == 1))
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
		bool GaussianBlurRenderTarget(CRenderTargetHandle Source, const std::array<CRenderTargetHandle, DUAL_KAWASE_PYRAMID_MAX_LEVELS> &aTemporary,
			CRenderTargetHandle Destination, const SGaussianBlurParams &Params) override
		{
			EXPECT_FALSE(m_Active.IsValid());
			EXPECT_NE(Source.Id(), Destination.Id());
			EXPECT_NE(aTemporary[0].Id(), Source.Id());
			EXPECT_NE(aTemporary[0].Id(), Destination.Id());
			m_BlurSize = m_Sizes.at(Source.Id());
			EXPECT_EQ(m_BlurSize, m_Sizes.at(aTemporary[0].Id()));
			EXPECT_EQ(m_BlurSize, m_Sizes.at(Destination.Id()));
			return true;
		}
		bool KarisDownsampleRenderTarget(CRenderTargetHandle Source, CRenderTargetHandle Destination) override
		{
			EXPECT_EQ(m_Sizes.at(Source.Id()), m_Sizes.at(Destination.Id()) * 2);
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
		if(Reject)
		{
			Graphics.m_RejectLargeTarget = false;
			ASSERT_TRUE(Blur.Render(Graphics, Canvas, Focus, 1.5f, [&] { ++Draws; }));
			EXPECT_TRUE(Graphics.m_Resolved);
			EXPECT_EQ(Draws, 2);
			EXPECT_EQ(Graphics.m_Sizes.size(), 4u);
		}
		Blur.Release(&Graphics);
		EXPECT_TRUE(Graphics.m_Sizes.empty());
	}
}

TEST(QmBindStudioKeycaps, MissingBlurScratchDoesNotDrawAndCanRecoverWithoutResizing)
{
	using namespace qm_bind_studio;
	const CUIRect Canvas{0, 0, 900, 600};
	const auto Board = LayoutKeyboard2D(Canvas, vec2(23.0f, 6.35f), 7);
	const auto Key = Board.KeyRect(2, 4, 1, 1);
	const SKeyboard2DCamera Camera(Board, Key.Center(), 1.0f);
	const SKeyboard2DFocus Focus(Camera, Key, Key, Board.m_Pitch);
	CKeyboardTargetGraphics Graphics;
	CKeyboard2DBlur Blur;
	int Draws = 0;
	Graphics.m_RejectScratch = true;
	EXPECT_FALSE(Blur.Render(Graphics, Canvas, Focus, 1.5f, [&] { ++Draws; }));
	EXPECT_EQ(Draws, 0);
	EXPECT_TRUE(Graphics.m_Sizes.empty());
	Graphics.m_RejectScratch = false;
	EXPECT_TRUE(Blur.Render(Graphics, Canvas, Focus, 1.5f, [&] { ++Draws; }));
	EXPECT_EQ(Draws, 1);
	EXPECT_EQ(Graphics.m_Sizes.size(), 4u);
	Blur.Release(&Graphics);
	EXPECT_TRUE(Graphics.m_Sizes.empty());
}

TEST(QmBindStudioKeycaps, DeviceResetDuringSupersamplingDoesNotDrawIntoTheOldSharpLayer)
{
	using namespace qm_bind_studio;
	const CUIRect Canvas{0, 0, 900, 600};
	const auto Board = LayoutKeyboard2D(Canvas, vec2(23.0f, 6.35f), 7);
	const auto Key = Board.KeyRect(2, 4, 1, 1);
	const SKeyboard2DCamera Camera(Board, Key.Center(), 1.0f);
	const SKeyboard2DFocus Focus(Camera, Key, Key, Board.m_Pitch);
	CKeyboardTargetGraphics Graphics;
	CKeyboard2DBlur Blur;
	int Draws = 0;
	EXPECT_FALSE(Blur.Render(Graphics, Canvas, Focus, 1.5f, [&] {
		++Draws;
		++Graphics.m_Generation;
		Graphics.m_Active.Invalidate();
		Graphics.m_Sizes.clear();
		Graphics.m_NextId = 1;
	}));
	EXPECT_EQ(Draws, 1);
	EXPECT_FALSE(Graphics.m_Resolved);
	EXPECT_TRUE(Blur.Render(Graphics, Canvas, Focus, 1.5f, [&] { ++Draws; }));
	EXPECT_EQ(Draws, 2);
	EXPECT_TRUE(Graphics.m_Resolved);
	Blur.Release(&Graphics);
	EXPECT_TRUE(Graphics.m_Sizes.empty());
}
