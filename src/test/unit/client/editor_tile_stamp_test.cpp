#include <game/editor/tile_stamp.h>

#include <gtest/gtest.h>

#include <limits>
#include <set>
#include <utility>

namespace
{
	using TCells = std::set<std::pair<int, int>>;
	using EShape = CEditorTileStamp::EShape;

	TCells Collect(const CEditorTileStamp &Stamp, int CenterX = 10, int CenterY = 10, int Width = 21, int Height = 21)
	{
		TCells Cells;
		Stamp.ForEachSpan(CenterX, CenterY, Width, Height, [&](int Y, int First, int Last) {
			EXPECT_LE(First, Last);
			EXPECT_GE(First, 0);
			EXPECT_LT(Last, Width);
			EXPECT_GE(Y, 0);
			EXPECT_LT(Y, Height);
			for(int X = First; X <= Last; ++X)
				EXPECT_TRUE(Cells.emplace(X, Y).second);
		});
		return Cells;
	}
}

TEST(EditorTileStamp, CircleIsCenteredOnThePointedTile)
{
	CEditorTileStamp Stamp;
	CEditorTileStamp::SSettings Options;
	Options.m_Outline = false;
	Options.m_Radius = 1;
	Stamp.Update(Options);
	const TCells Expected{{3, 6}, {2, 7}, {3, 7}, {4, 7}, {3, 8}};
	EXPECT_EQ(Collect(Stamp, 3, 7), Expected);
	EXPECT_EQ(Stamp.NumTiles(), 5);
}

TEST(EditorTileStamp, ChangingRadiusReplacesThePreviewWithoutMovingTheCenter)
{
	CEditorTileStamp Stamp;
	CEditorTileStamp::SSettings Options;
	Options.m_Radius = 4;
	Stamp.Update(Options);
	const auto Ring = Collect(Stamp);
	EXPECT_EQ(Stamp.Width(), 9);
	EXPECT_EQ(Stamp.Height(), 9);
	EXPECT_EQ(Ring.count({10, 10}), 0u);
	EXPECT_EQ(Ring.count({14, 10}), 1u);
	Options.m_Radius = 2;
	Stamp.Update(Options);
	const auto Smaller = Collect(Stamp);
	EXPECT_EQ(Smaller.count({14, 10}), 0u);
	EXPECT_EQ(Smaller.count({12, 10}), 1u);
	EXPECT_EQ(Smaller.count({8, 10}), 1u);
	EXPECT_EQ(Smaller.count({10, 8}), 1u);
	EXPECT_EQ(Smaller.count({10, 12}), 1u);
	EXPECT_EQ(Smaller.size(), static_cast<size_t>(Stamp.NumTiles()));
}

TEST(EditorTileStamp, OutlineGrowsInwardAndCanBecomeSolid)
{
	CEditorTileStamp Stamp;
	CEditorTileStamp::SSettings Options;
	Options.m_Shape = EShape::RECT;
	Options.m_Width = 8;
	Options.m_Height = 6;
	Stamp.Update(Options);
	EXPECT_EQ(Stamp.NumTiles(), 24);
	Options.m_Thickness = 2;
	Stamp.Update(Options);
	EXPECT_EQ(Stamp.NumTiles(), 40);
	EXPECT_EQ(Collect(Stamp).count({10, 10}), 0u);
	Options.m_Thickness = 3;
	Stamp.Update(Options);
	EXPECT_EQ(Stamp.NumTiles(), 48);
	EXPECT_EQ(Collect(Stamp).count({10, 10}), 1u);
}

TEST(EditorTileStamp, RepeatedPlacementClipsAtEachTargetIndependently)
{
	CEditorTileStamp Stamp;
	CEditorTileStamp::SSettings Options;
	Options.m_Shape = EShape::RECT;
	Options.m_Width = 4;
	Options.m_Height = 2;
	Options.m_Outline = false;
	Stamp.Update(Options);
	const TCells AtOrigin{{0, 0}, {1, 0}};
	EXPECT_EQ(Collect(Stamp, 0, 0), AtOrigin);
	EXPECT_EQ(Collect(Stamp, 4, 4, 5, 5).size(), 6u);
	EXPECT_EQ(Collect(Stamp, 4, 4, 12, 12).size(), 8u);
	EXPECT_EQ(Collect(Stamp, 0, 0), AtOrigin);
	EXPECT_TRUE(Collect(Stamp, -10, -10).empty());
	EXPECT_TRUE(Collect(Stamp, 0, 0, 0, 0).empty());
	EXPECT_TRUE(Collect(Stamp, std::numeric_limits<int>::max(), std::numeric_limits<int>::min()).empty());
}

TEST(EditorTileStamp, PolygonSidesChangeTheMaskAndKeepTheRequestedBounds)
{
	CEditorTileStamp Stamp;
	CEditorTileStamp::SSettings Options;
	Options.m_Shape = EShape::NGON;
	Options.m_Outline = false;
	Options.m_Sides = 3;
	Stamp.Update(Options);
	const auto Triangle = Collect(Stamp);
	EXPECT_EQ(Triangle.count({4, 14}), 1u);
	EXPECT_EQ(Triangle.count({10, 6}), 1u);
	EXPECT_EQ(Triangle.count({4, 6}), 0u);
	Options.m_Sides = 6;
	Stamp.Update(Options);
	const auto Hexagon = Collect(Stamp);
	EXPECT_NE(Triangle, Hexagon);
	EXPECT_EQ(Hexagon.count({10, 10}), 1u);
	EXPECT_EQ(Hexagon.count({4, 10}), 1u);
	EXPECT_EQ(Hexagon.count({16, 10}), 1u);
	EXPECT_EQ(Hexagon.size(), static_cast<size_t>(Stamp.NumTiles()));
}

TEST(EditorTileStamp, ThinShapesAndExtremeInputsStayBounded)
{
	CEditorTileStamp Stamp;
	CEditorTileStamp::SSettings Options;
	for(const EShape Shape : {EShape::RECT, EShape::TRIANGLE, EShape::NGON, EShape::ELLIPSE})
	{
		Options.m_Shape = Shape;
		Options.m_Width = 0;
		Options.m_Height = 7;
		Stamp.Update(Options);
		EXPECT_EQ(Collect(Stamp).size(), 7u);
	}
	Options.m_Shape = EShape::CIRCLE;
	Options.m_Radius = std::numeric_limits<int>::max();
	Stamp.Update(Options);
	EXPECT_EQ(Stamp.Width(), CEditorTileStamp::MAX_SIZE);
	EXPECT_EQ(Stamp.Height(), CEditorTileStamp::MAX_SIZE);
	EXPECT_GT(Stamp.NumTiles(), 0);
}

TEST(EditorTileStamp, EllipseAndPolygonOutlinesNeverAddTilesOutsideTheSolidShape)
{
	CEditorTileStamp Stamp;
	CEditorTileStamp::SSettings Options;
	for(const EShape Shape : {EShape::ELLIPSE, EShape::TRIANGLE, EShape::NGON})
	{
		Options.m_Shape = Shape;
		Options.m_Outline = false;
		Stamp.Update(Options);
		const auto Solid = Collect(Stamp);
		Options.m_Outline = true;
		Stamp.Update(Options);
		const auto Outline = Collect(Stamp);
		EXPECT_FALSE(Outline.empty());
		EXPECT_LT(Outline.size(), Solid.size());
		for(const auto &Tile : Outline)
			EXPECT_EQ(Solid.count(Tile), 1u);
	}
}
