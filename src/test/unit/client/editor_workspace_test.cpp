#include <game/editor/editor_tool_wheel.h>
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

using namespace EditorWorkspace;

TEST(EditorWorkspace, DefaultPanelLeavesFullWidthForPainting)
{
	CPanels Panels;
	const CUIRect Screen{0, 0, 1066, 600};
	const auto Default = Layout(Screen, DEFAULT_TREE, Panels.Page(), 0);
	EXPECT_FLOAT_EQ(Default.m_View.w, Screen.w);
	EXPECT_GE(Default.m_View.h, Screen.h * 0.9f);
	EXPECT_FLOAT_EQ(Default.m_Tree.w, 0);
	EXPECT_TRUE(Hit(Default.m_Zoom, Default.m_Zoom.Center()));
	EXPECT_FALSE(Overlap(Default.m_View, Default.m_Zoom));
	EXPECT_FALSE(Overlap(Default.m_Status, Default.m_Zoom));
}

TEST(EditorWorkspace, ResizingAndScalingLeaveAnUnobstructedCanvas)
{
	const std::array<CUIRect, 5> aScreens{{{0, 0, 400, 300}, {0, 0, 533.33f, 300}, {0, 0, 800, 600}, {0, 0, 1066.67f, 600}, {16, 10, 2800, 1200}}};
	for(const auto &Screen : aScreens)
		for(const auto Page : {EPanel::CLOSED, EPanel::LAYERS, EPanel::INSPECTOR, EPanel::VIEW, EPanel::IMAGES, EPanel::SOUNDS})
			for(const float Tree : {-100.0f, DEFAULT_TREE, 10000.0f})
			{
				const auto Work = Layout(Screen, Tree, Page, 500.0f);
				EXPECT_GE(Work.m_View.w + 0.001f, 0.46f * Screen.w);
				EXPECT_GE(Work.m_View.h, 8 * ROW);
				const CUIRect aPanels[] = {Work.m_Menu, Work.m_Tabs, Work.m_Content, Work.m_View, Work.m_Extra, Work.m_Status, Work.m_Zoom};
				for(const auto &Panel : aPanels)
				{
					if(Panel.w <= 0 || Panel.h <= 0)
						continue;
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

TEST(EditorWorkspace, LayersInspectorAndAssetsShareOnePanelAndTabPosition)
{
	const CUIRect Screen{0, 0, 1066, 600};
	const auto Layers = Layout(Screen, 240, EPanel::LAYERS, 0);
	for(auto Page : {EPanel::INSPECTOR, EPanel::VIEW, EPanel::IMAGES, EPanel::SOUNDS})
	{
		const auto Other = Layout(Screen, 240, Page, 0);
		EXPECT_FLOAT_EQ(Other.m_View.w, Layers.m_View.w);
		EXPECT_FLOAT_EQ(Other.m_View.x, Screen.x);
		EXPECT_FLOAT_EQ(Other.m_View.h, Layers.m_View.h);
		EXPECT_FLOAT_EQ(Other.m_Tabs.x, Layers.m_Tabs.x);
		EXPECT_FLOAT_EQ(Other.m_Tabs.y, Layers.m_Tabs.y);
		EXPECT_FLOAT_EQ(Other.m_Content.h, Layers.m_Content.h);
		EXPECT_FLOAT_EQ(Other.m_Content.x, Screen.x + Other.m_View.w);
	}
}

TEST(EditorWorkspace, ClosingTheExtraEditorRestoresTheOriginalCanvas)
{
	const CUIRect Screen{0, 0, 1066, 600};
	const auto Normal = Layout(Screen, 240, EPanel::LAYERS, 0);
	const auto History = Layout(Screen, 240, EPanel::LAYERS, 250);
	const auto Restored = Layout(Screen, 240, EPanel::LAYERS, -1);
	EXPECT_FLOAT_EQ(History.m_Extra.h, 250.0f);
	EXPECT_FLOAT_EQ(History.m_View.h + History.m_Extra.h, Normal.m_View.h);
	EXPECT_FLOAT_EQ(Normal.m_View.h, Restored.m_View.h);
	EXPECT_FLOAT_EQ(History.m_Tree.h, History.m_View.h);
	EXPECT_FLOAT_EQ(History.m_Extra.w, Screen.w);
	EXPECT_FLOAT_EQ(History.m_Extra.x, Screen.x);
	EXPECT_FLOAT_EQ(Restored.m_Tree.h, Normal.m_Tree.h);
}

TEST(EditorWorkspace, OptionsRestoreThePreviousPanelWithoutReopeningManuallyDismissedSettings)
{
	CPanels Panels;
	Panels.OnTool(2);
	EXPECT_EQ(Panels.Page(), EPanel::INSPECTOR);
	Panels.OnTool(-1);
	EXPECT_FALSE(Panels.Open());
	Panels.Show(EPanel::LAYERS);
	Panels.OnTool(2);
	Panels.OnTool(3);
	EXPECT_TRUE(Panels.Automatic());
	Panels.OnTool(-1);
	EXPECT_EQ(Panels.Page(), EPanel::LAYERS);
	Panels.OnTool(2);
	Panels.Show(EPanel::CLOSED);
	Panels.OnTool(2);
	EXPECT_FALSE(Panels.Open());
	EXPECT_EQ(Panels.Last(), EPanel::LAYERS);
	Panels.OnTool(3);
	EXPECT_EQ(Panels.Page(), EPanel::INSPECTOR);
	Panels.Show(EPanel::VIEW);
	Panels.OnTool(-1);
	EXPECT_EQ(Panels.Page(), EPanel::VIEW);
	Panels.Show(EPanel::IMAGES);
	Panels.OnTool(1);
	EXPECT_EQ(Panels.Page(), EPanel::IMAGES);
	EXPECT_EQ(Panels.Last(), EPanel::VIEW);
}

TEST(EditorWorkspace, FloatingControlsDoNotPassClicksThroughToTheMap)
{
	const CUIRect View{220, 36, 630, 540};
	const auto Widgets = Canvas(View, {}, 12, true, true);
	EXPECT_FALSE(Widgets.Contains(View.Center()));
	EXPECT_TRUE(Widgets.Contains(Widgets.m_Context.Center()));
	EXPECT_TRUE(Widgets.Contains(Widgets.m_Navigator.Center()));
	EXPECT_TRUE(Widgets.Contains(Widgets.m_Palette.m_Grip.Center()));
	EXPECT_TRUE(Widgets.Contains(Widgets.m_Palette.Tool(11).Center()));
	EXPECT_TRUE(Widgets.Contains(Widgets.m_Palette.m_Wheel.Center()));
	const auto Quiet = Canvas(View, {}, 12, false, false);
	EXPECT_FALSE(Quiet.Contains(Widgets.m_Navigator.Center()));
	EXPECT_FALSE(Quiet.Contains(Widgets.m_Context.Center()));
	EXPECT_FALSE(Overlap(Widgets.m_Context, Widgets.m_Navigator));
	EXPECT_FALSE(Overlap(Widgets.m_Palette.m_Box, Widgets.m_Navigator));
	EXPECT_FALSE(Canvas({0, 0, 120, 40}, {}, 12, true, true).Contains({10, 10}));
}

TEST(EditorWorkspace, FloatingPaletteStaysReachableAfterDraggingResizingAndFolding)
{
	const CUIRect View{0, 36, 1066, 540};
	SPalette Palette;
	const auto Frame = Palette.Place(View, 12);
	EXPECT_EQ(Frame.m_Columns, 1);
	Palette.m_Grab = {10, 5};
	Palette.Drag(View, Frame.m_Box, {3000, 2000});
	const auto Corner = Canvas(View, Palette, 12, true, true);
	EXPECT_FLOAT_EQ(Corner.m_Palette.m_Box.x + Corner.m_Palette.m_Box.w, View.w - INSET);
	EXPECT_FLOAT_EQ(Corner.m_Palette.m_Box.y + Corner.m_Palette.m_Box.h, View.y + View.h - INSET);
	EXPECT_FALSE(Overlap(Corner.m_Navigator, Corner.m_Palette.m_Box));
	const CUIRect Small{10, 20, 370, 252};
	const auto Compact = Palette.Place(Small, 12);
	EXPECT_GE(Compact.m_Columns, 2);
	for(int i = 0; i < 12; ++i)
	{
		EXPECT_TRUE(Hit(Small, Compact.Tool(i).Center()));
		EXPECT_FALSE(Overlap(Compact.Tool(i), Compact.m_Wheel));
		EXPECT_FALSE(Overlap(Compact.Tool(i), Compact.m_Grip));
	}
	Palette.m_Folded = true;
	const auto Folded = Palette.Place(Small, 12);
	EXPECT_LT(Folded.m_Box.h, Compact.m_Box.h);
	EXPECT_TRUE(Hit(Small, Folded.m_Wheel.Center()));
	Palette.Drag(Small, Folded.m_Box, {-200, -100});
	EXPECT_FLOAT_EQ(Palette.Place(Small, 12).m_Box.x, Small.x + INSET);
	EXPECT_FLOAT_EQ(Palette.Place(Small, 12).m_Box.y, Small.y + INSET);
}

TEST(EditorWorkspace, FoldingKeepsTheHandleInReachAndRestoresTheOriginalPosition)
{
	for(const CUIRect View : {CUIRect{0, 36, 1066, 540}, CUIRect{100, 64, 440, 240}})
	{
		SPalette Palette;
		Palette.m_Position = {0.4f, 0.55f};
		const auto Expanded = Palette.Place(View, SPalette::NUM_TOOLS);
		Palette.ToggleFold(View, SPalette::NUM_TOOLS);
		const auto Folded = Palette.Place(View, SPalette::NUM_TOOLS);
		EXPECT_LT(Folded.m_Box.h, Expanded.m_Box.h);
		EXPECT_TRUE(Hit(Folded.m_Grip, Expanded.m_Grip.Center()));
		Palette.ToggleFold(View, SPalette::NUM_TOOLS);
		const auto Restored = Palette.Place(View, SPalette::NUM_TOOLS);
		EXPECT_NEAR(Expanded.m_Box.x, Restored.m_Box.x, 0.001f);
		EXPECT_NEAR(Expanded.m_Box.y, Restored.m_Box.y, 0.001f);
		Palette.ToggleFold(View, SPalette::NUM_TOOLS);
		Palette.Drag(View, Folded.m_Box, {10000, 10000});
		Palette.ToggleFold(View, SPalette::NUM_TOOLS);
		const auto Corner = Palette.Place(View, SPalette::NUM_TOOLS);
		EXPECT_TRUE(Hit(View, Corner.m_Grip.Center()));
		EXPECT_TRUE(Hit(View, Corner.m_Wheel.Center()));
	}
}

TEST(EditorWorkspace, FitCentersTheWholeGameLayerBetweenUnequalPanels)
{
	const CUIRect Screen{0, 0, 1066, 600};
	const CUIRect View = EditorWorkspace::Layout(Screen, 240, EPanel::INSPECTOR, 96).m_View;
	const vec2 WorldSize(1430.0f, 804.0f);
	for(const vec2 MapSize : {vec2(1600, 1600), vec2(50, 36) * 32.0f, vec2(6400, 960), vec2(512, 3200), vec2(2210, 110) * 32.0f, vec2(80, 1800) * 32.0f})
	{
		const auto Frame = EditorWorkspace::FrameGameLayer(Screen, View, MapSize, WorldSize);
		const auto Project = [&](vec2 Point) {
			return Screen.Center() + (Point - Frame.m_WorldOffset - Frame.m_EditorOffset) / Frame.m_Zoom * vec2(Screen.w / WorldSize.x, Screen.h / WorldSize.y);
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

TEST(EditorWorkspace, FitKeepsTheGameAndFixedBackgroundCenteredTogether)
{
	const CUIRect Screen{0, 0, 1066, 600};
	const vec2 MapSize(1600.0f, 1152.0f);
	const vec2 WorldSize(1430.0f, 804.0f);
	const auto Full = FrameGameLayer(Screen, Screen, MapSize, WorldSize);
	for(const EPanel Page : {EPanel::CLOSED, EPanel::LAYERS, EPanel::INSPECTOR})
	{
		const CUIRect View = Layout(Screen, DEFAULT_TREE, Page, 110).m_View;
		const auto Frame = FrameGameLayer(Screen, View, MapSize, WorldSize);
		EXPECT_EQ(Frame.m_WorldOffset, Full.m_WorldOffset);
		const vec2 BackgroundOrigin = Screen.Center() - Frame.m_EditorOffset / Frame.m_Zoom * (Screen.Size() / WorldSize);
		EXPECT_NEAR(BackgroundOrigin.x, View.Center().x, 0.001f);
		EXPECT_NEAR(BackgroundOrigin.y, View.Center().y, 0.001f);
	}
}

TEST(EditorWorkspace, FitKeepsEdgeTilesClearOfTheToolbarOnNarrowCanvases)
{
	const CUIRect Screen{0, 0, 800, 600};
	const auto View = Layout(Screen, DEFAULT_TREE, EPanel::LAYERS, 0).m_View;
	const vec2 World(1200, 900);
	const vec2 MapSize(1600, 1152);
	const auto Plain = FrameGameLayer(Screen, View, MapSize, World);
	for(const float Dock : {0.0f, 1.0f, 0.5f})
	{
		SPalette Palette;
		Palette.m_Position = {Dock, 0.5f};
		const CUIRect Box = Palette.Place(View, SPalette::NUM_TOOLS).m_Box;
		const auto Frame = FrameGameLayer(Screen, View, MapSize, World, Box);
		const float Scale = Screen.w / (World.x * Frame.m_Zoom);
		const float Left = Screen.Center().x - (Frame.m_WorldOffset.x + Frame.m_EditorOffset.x) * Scale;
		const float Right = Left + MapSize.x * Scale;
		EXPECT_GT(Left, View.x);
		EXPECT_LT(Right, View.x + View.w);
		if(Dock == 0)
			EXPECT_GT(Left, Box.x + Box.w);
		else if(Dock == 1)
			EXPECT_LT(Right, Box.x);
		else
			EXPECT_FLOAT_EQ(Frame.m_Zoom, Plain.m_Zoom);
		const vec2 Tall(720, 2600);
		const auto TallFrame = FrameGameLayer(Screen, View, Tall, World, Box);
		EXPECT_EQ(TallFrame.m_EditorOffset, FrameGameLayer(Screen, View, Tall, World).m_EditorOffset);
	}
}

TEST(EditorWorkspace, SingleHeaderOnSixteenByTenAndWrappedDocumentTabsOnNarrowScreens)
{
	const auto Compact = Layout({0, 0, 533, 300}, 160, EPanel::CLOSED, 0);
	const auto Wide = Layout({0, 0, 960, 600}, 160, EPanel::CLOSED, 0);
	EXPECT_GT(Compact.m_Menu.h, Wide.m_Menu.h);
	EXPECT_FLOAT_EQ(Wide.m_Menu.h, HEADER);
	EXPECT_FLOAT_EQ(Compact.m_View.y, Compact.m_Menu.h);
}

TEST(EditorToolWheel, DirectionAndReleaseChooseTheSameSectorIncludingLongGestures)
{
	const CUIRect Box = SWheel::Bounds({0, 0, 960, 600}, {480, 300});
	constexpr vec2 aDirections[] = {{0, -1}, {1, -1}, {1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}};
	for(int i = 0; i < SWheel::COUNT; ++i)
	{
		SWheel Wheel;
		Wheel.m_Held = true;
		Wheel.m_Origin = Box.Center();
		const int Target = Wheel.Hover(Box, Box.Center() + aDirections[i] * 70.0f, 0.5f);
		EXPECT_EQ(Target, i);
		EXPECT_EQ(Wheel.Hover(Box, Box.Center() + aDirections[i] * 300.0f, 1.0f), i);
		EXPECT_EQ(Wheel.Decide(Target, false, true, false, false), SWheel::WAIT);
		EXPECT_EQ(Wheel.Decide(Target, false, false, false, false), i);
	}
}

TEST(EditorToolWheel, CenterEscapeAndStationaryEdgeGesturesCancel)
{
	SWheel Wheel;
	Wheel.m_Held = true;
	Wheel.m_Origin = {7, 32};
	const CUIRect Box = SWheel::Bounds({0, 0, 400, 300}, Wheel.m_Origin);
	EXPECT_GE(Box.x, 0);
	EXPECT_GE(Box.y, 0);
	EXPECT_LE(Box.y + Box.h, 300);
	EXPECT_LE(Box.x + Box.w, 400);
	EXPECT_EQ(Wheel.Hover(Box, Wheel.m_Origin, 1), SWheel::CANCEL);
	EXPECT_EQ(Wheel.Hover(Box, Box.Center(), 1), SWheel::CANCEL);
	EXPECT_EQ(Wheel.Decide(-1, false, false, false, false), SWheel::CANCEL);
	EXPECT_EQ(Wheel.Decide(1, true, false, false, false), SWheel::CANCEL);
}

TEST(EditorToolWheel, ClickRequiresReleaseInTheOriginalSector)
{
	SWheel Wheel;
	EXPECT_EQ(Wheel.Decide(1, false, false, false, false), SWheel::WAIT);
	EXPECT_EQ(Wheel.Decide(1, false, false, true, true), SWheel::WAIT);
	EXPECT_EQ(Wheel.Decide(2, false, false, false, false), SWheel::CANCEL);
	Wheel = {};
	EXPECT_EQ(Wheel.Decide(3, false, false, true, true), SWheel::WAIT);
	EXPECT_EQ(Wheel.Decide(3, false, false, false, false), 3);
}

TEST(EditorCommandSearch, MatchesWholeCharactersAndSkipsUnrelatedOnes)
{
	EXPECT_TRUE(CQuickAction::MatchesLabel("预生成图形", "生形"));
	EXPECT_TRUE(CQuickAction::MatchesLabel("Map settings", "mSET"));
	EXPECT_FALSE(CQuickAction::MatchesLabel("预生成图形", "形图"));
	EXPECT_FALSE(CQuickAction::MatchesLabel("文丰", "新"));
	EXPECT_FALSE(CQuickAction::MatchesLabel("Draw", "\xe6\x96"));
}
