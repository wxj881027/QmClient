#include <game/editor/editor_workspace.h>
#include <game/editor/quick_action.h>

#include <gtest/gtest.h>

#include <array>

namespace
{
	bool Overlap(const CUIRect &A, const CUIRect &B)
	{
		return A.w > 0 && A.h > 0 && B.w > 0 && B.h > 0 &&
		       A.x < B.x + B.w - 0.001f && B.x < A.x + A.w - 0.001f &&
		       A.y < B.y + B.h - 0.001f && B.y < A.y + A.h - 0.001f;
	}
}

TEST(EditorWorkspace, ResizingAndScalingLeaveAnUnobstructedCanvas)
{
	const std::array<CUIRect, 5> aScreens{{{0, 0, 400, 300}, {0, 0, 533.33f, 300}, {0, 0, 800, 600}, {0, 0, 1066.67f, 600}, {16, 10, 2800, 1200}}};
	for(const auto &Screen : aScreens)
	{
		for(const float Tree : {-100.0f, EditorWorkspace::DEFAULT_TREE, 10000.0f})
		{
			const auto Layout = EditorWorkspace::Layout(Screen, Tree, true, 500.0f);
			EXPECT_GE(Layout.m_View.w + 0.001f, 0.35f * Screen.w);
			EXPECT_GT(Layout.m_View.h, 0.0f);
			const CUIRect aPanels[] = {Layout.m_Menu, Layout.m_Toolbar, Layout.m_Rail, Layout.m_Tree, Layout.m_View, Layout.m_Tools, Layout.m_Extra, Layout.m_Status};
			for(const auto &Panel : aPanels)
			{
				EXPECT_GE(Panel.x, Screen.x);
				EXPECT_GE(Panel.y, Screen.y);
				EXPECT_LE(Panel.x + Panel.w, Screen.x + Screen.w + 0.001f);
				EXPECT_LE(Panel.y + Panel.h, Screen.y + Screen.h + 0.001f);
				for(const auto &Other : aPanels)
					if(&Other != &Panel)
						EXPECT_FALSE(Overlap(Panel, Other));
			}
		}
	}
}

TEST(EditorWorkspace, BrowsingAssetsKeepsTheTabAnchorsAndReturnsInspectorSpaceToTheCanvas)
{
	const CUIRect Screen{0, 0, 1066, 600};
	const auto Layers = EditorWorkspace::Layout(Screen, 155, true, 0);
	const auto Assets = EditorWorkspace::Layout(Screen, 155, false, 0);
	EXPECT_FLOAT_EQ(Assets.m_View.w, Layers.m_View.w + Layers.m_Tools.w);
	EXPECT_FLOAT_EQ(Assets.m_View.x, Layers.m_View.x);
	EXPECT_FLOAT_EQ(Assets.m_Tree.w, Layers.m_Tree.w + Layers.m_Rail.w);
	EXPECT_FLOAT_EQ(Assets.m_Tools.w, 0.0f);
	EXPECT_FLOAT_EQ(Assets.m_Rail.w, 0.0f);
	EXPECT_FLOAT_EQ(Assets.m_View.h, Layers.m_View.h);
}

TEST(EditorWorkspace, ClosingTheExtraEditorRestoresTheOriginalCanvas)
{
	const CUIRect Screen{0, 0, 1066, 600};
	const auto Normal = EditorWorkspace::Layout(Screen, 150, true, 0);
	const auto History = EditorWorkspace::Layout(Screen, 150, true, 250);
	const auto Restored = EditorWorkspace::Layout(Screen, 150, true, -1);
	EXPECT_FLOAT_EQ(History.m_Extra.h, 250.0f);
	EXPECT_FLOAT_EQ(History.m_View.h + History.m_Extra.h, Normal.m_View.h);
	EXPECT_FLOAT_EQ(Normal.m_View.h, Restored.m_View.h);
	EXPECT_FLOAT_EQ(History.m_Tools.h, History.m_View.h);
	EXPECT_FLOAT_EQ(History.m_Tree.h, History.m_View.h);
	EXPECT_FLOAT_EQ(History.m_Extra.w, Screen.w);
	EXPECT_FLOAT_EQ(History.m_Extra.x, Screen.x);
	EXPECT_FLOAT_EQ(Restored.m_Tools.h, Normal.m_Tools.h);
}

TEST(EditorWorkspace, FloatingControlsDoNotPassClicksThroughToTheMap)
{
	const CUIRect View{220, 36, 630, 540};
	const auto Widgets = EditorWorkspace::Canvas(View, true);
	EXPECT_FALSE(Widgets.Contains(View.Center()));
	EXPECT_TRUE(Widgets.Contains(Widgets.m_Context.Center()));
	EXPECT_TRUE(Widgets.Contains(Widgets.m_Navigator.Center()));
	EXPECT_TRUE(Widgets.Contains(Widgets.m_Zoom.Center()));
	EXPECT_FALSE(EditorWorkspace::Canvas(View, false).Contains(Widgets.m_Navigator.Center()));
	EXPECT_FALSE(Overlap(Widgets.m_Context, Widgets.m_Navigator));
	EXPECT_FALSE(Overlap(Widgets.m_Zoom, Widgets.m_Navigator));
	EXPECT_FALSE(EditorWorkspace::Canvas({0, 0, 120, 40}, true).Contains({10, 10}));
}

TEST(EditorWorkspace, FitCentersTheWholeGameLayerBetweenUnequalPanels)
{
	const CUIRect Screen{0, 0, 1066, 600};
	const CUIRect View = EditorWorkspace::Layout(Screen, 240, true, 96).m_View;
	const vec2 WorldSize(1430.0f, 804.0f);
	for(const vec2 MapSize : {vec2(1600, 1600), vec2(50, 36) * 32.0f, vec2(6400, 960), vec2(512, 3200), vec2(2210, 110) * 32.0f, vec2(80, 1800) * 32.0f})
	{
		const auto Frame = EditorWorkspace::FrameGameLayer(Screen, View, MapSize, WorldSize);
		const auto Project = [&](vec2 Point) {
			return Screen.Center() + (Point - Frame.m_Center) / Frame.m_Zoom * vec2(Screen.w / WorldSize.x, Screen.h / WorldSize.y);
		};
		const vec2 Center = Project(MapSize * 0.5f);
		EXPECT_NEAR(Center.x, View.Center().x, 0.001f);
		EXPECT_NEAR(Center.y, View.Center().y, 0.001f);
		EXPECT_GT(Project(vec2(0, 0)).x, View.x);
		EXPECT_GT(Project(vec2(0, 0)).y, View.y);
		EXPECT_LT(Project(MapSize).x, View.x + View.w);
		EXPECT_LT(Project(MapSize).y, View.y + View.h);
	}
}

TEST(EditorWorkspace, CommandsWrapOnSixteenByTenToKeepTheMapTabAccessible)
{
	const auto Compact = EditorWorkspace::Layout({0, 0, 960, 600}, 160, true, 0);
	const auto Wide = EditorWorkspace::Layout({0, 0, 1066, 600}, 160, true, 0);
	EXPECT_GT(Compact.m_Toolbar.h, 0.0f);
	EXPECT_FLOAT_EQ(Wide.m_Toolbar.h, 0.0f);
}

TEST(EditorCommandSearch, MatchesWholeCharactersAndSkipsUnrelatedOnes)
{
	EXPECT_TRUE(CQuickAction::MatchesLabel("预生成图形", "生形"));
	EXPECT_TRUE(CQuickAction::MatchesLabel("Map settings", "mSET"));
	EXPECT_FALSE(CQuickAction::MatchesLabel("预生成图形", "形图"));
	EXPECT_FALSE(CQuickAction::MatchesLabel("文丰", "新"));
	EXPECT_FALSE(CQuickAction::MatchesLabel("Draw", "\xe6\x96"));
}
