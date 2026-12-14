#include <game/editor/editor_palette.h>
#include <game/editor/editor_workspace.h>

#include <gtest/gtest.h>

#include <array>

using EditorPalette::SRegion;

TEST(EditorPalette, AtlasEdgeDoesNotWrapToTheNextRow)
{
	const CUIRect Grid{120, 75, 136, 136};
	EXPECT_EQ(SRegion::TileAt(Grid, {120, 75}), 0);
	EXPECT_EQ(SRegion::TileAt(Grid, {128.5f, 83.5f}), 17);
	EXPECT_EQ(SRegion::TileAt(Grid, {255.9f, 210.9f}), 255);
	EXPECT_EQ(SRegion::TileAt(Grid, {256, 75}), -1);
	EXPECT_EQ(SRegion::TileAt(Grid, {120, 211}), -1);
	EXPECT_EQ(SRegion::TileAt(Grid, {119.9f, 75}), -1);
	EXPECT_EQ(SRegion::TileAt({}, {0, 0}), -1);
}

TEST(EditorPalette, ReverseDragGrabsTheSameWholeTree)
{
	const CUIRect Picker{0, 0, 512, 512};
	for(const auto &Pair : std::array<ivec2, 4>{{{36, 86}, {86, 36}, {38, 84}, {84, 38}}})
	{
		const CUIRect Rect = SRegion::Between(Pair.x, Pair.y).Rect(Picker);
		EXPECT_EQ(Rect.x, 4 * 32);
		EXPECT_EQ(Rect.y, 2 * 32);
		EXPECT_EQ(Rect.w, 3 * 32);
		EXPECT_EQ(Rect.h, 4 * 32);
	}
}

TEST(EditorPalette, OneClickAndWholeSheetIncludeTheirEndpoints)
{
	const SRegion Cell = SRegion::Between(255, 255);
	EXPECT_EQ(Cell.m_X, 15);
	EXPECT_EQ(Cell.m_Y, 15);
	EXPECT_EQ(Cell.m_Width, 1);
	EXPECT_EQ(Cell.m_Height, 1);
	const SRegion Full = SRegion::Between(240, 15);
	EXPECT_EQ(Full.m_Width, 16);
	EXPECT_EQ(Full.m_Height, 16);
}

TEST(EditorPalette, RotatedBrushStillPointsAtTheOriginalAtlasSelection)
{
	const CTile aBrush[] = {{35, 0, 0, 0}, {19, 0, 0, 0}, {36, 0, 0, 0}, {20, 0, 0, 0}, {37, 0, 0, 0}, {21, 0, 0, 0}};
	const auto Result = SRegion::FromBrush(aBrush, 2, 3);
	ASSERT_TRUE(Result);
	EXPECT_EQ(Result->m_X, 3);
	EXPECT_EQ(Result->m_Y, 1);
	EXPECT_EQ(Result->m_Width, 3);
	EXPECT_EQ(Result->m_Height, 2);
}

TEST(EditorPalette, MapSamplesWithHolesOrDuplicatesDoNotHighlightUnrelatedTiles)
{
	const CTile aHoles[] = {{21, 0, 0, 0}, {22, 0, 0, 0}, {37, 0, 0, 0}, {39, 0, 0, 0}};
	const CTile aDuplicate[] = {{21, 0, 0, 0}, {22, 0, 0, 0}, {37, 0, 0, 0}, {37, 0, 0, 0}};
	EXPECT_FALSE(SRegion::FromBrush(aHoles, 2, 2));
	EXPECT_FALSE(SRegion::FromBrush(aDuplicate, 2, 2));
	EXPECT_FALSE(SRegion::FromBrush(nullptr, 2, 2));
	EXPECT_FALSE(SRegion::FromBrush(aHoles, 100000, 100000));
}

TEST(EditorWorkspace, SoloTracksSelectionAndDoesNotHideOtherGroupsWhenEmpty)
{
	std::vector<int> vSelected{1, 4};
	const EditorWorkspace::CLayerFilter Solo(true, 2, vSelected);
	EXPECT_TRUE(Solo.ShowGroup(2));
	EXPECT_FALSE(Solo.ShowGroup(0));
	EXPECT_FALSE(Solo.ShowLayer(0));
	EXPECT_TRUE(Solo.ShowLayer(1));
	EXPECT_TRUE(Solo.ShowLayer(4));
	const EditorWorkspace::CLayerFilter Full(false, 2, vSelected);
	EXPECT_TRUE(Full.ShowGroup(0));
	EXPECT_TRUE(Full.ShowLayer(0));
	vSelected.clear();
	const EditorWorkspace::CLayerFilter Empty(true, 2, vSelected);
	EXPECT_TRUE(Empty.ShowGroup(0));
	EXPECT_TRUE(Empty.ShowLayer(0));
}
