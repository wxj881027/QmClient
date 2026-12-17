#include <game/editor/tile_region.h>

#include <gtest/gtest.h>

namespace
{
	constexpr int s_aaMap[][4] = {
		{1, 1, 2, 1},
		{2, 1, 2, 1},
		{2, 2, 1, 1},
	};

	int At(int X, int Y)
	{
		return s_aaMap[Y][X];
	}
}

TEST(EditorTileRegion, BucketStopsAtDiagonalContact)
{
	std::vector<EditorTileRegion::SCell> vCells;
	ASSERT_TRUE(EditorTileRegion::Collect(4, 3, {0, 0}, false, 3, At, vCells));
	ASSERT_EQ(vCells.size(), 3u);
	for(const auto &Cell : vCells)
	{
		EXPECT_EQ(At(Cell.m_X, Cell.m_Y), 1);
		EXPECT_LT(Cell.m_X, 2);
	}
}

TEST(EditorTileRegion, ShiftReplacesEveryMatchingTileAcrossBarriers)
{
	std::vector<EditorTileRegion::SCell> vCells;
	ASSERT_TRUE(EditorTileRegion::Collect(4, 3, {3, 2}, true, 7, At, vCells));
	ASSERT_EQ(vCells.size(), 7u);
	for(const auto &Cell : vCells)
		EXPECT_EQ(At(Cell.m_X, Cell.m_Y), 1);
}

TEST(EditorTileRegion, LargeFillsNeverReturnAPartialStroke)
{
	std::vector<EditorTileRegion::SCell> vCells;
	for(const bool All : {true, false})
	{
		EXPECT_FALSE(EditorTileRegion::Collect(4, 3, {0, 0}, All, 2, At, vCells));
		EXPECT_TRUE(vCells.empty());
	}
}

TEST(EditorTileRegion, StartingOutsideClearsThePreviousResult)
{
	std::vector<EditorTileRegion::SCell> vCells{{1, 1}};
	EXPECT_TRUE(EditorTileRegion::Collect(4, 3, {4, 0}, false, 4, At, vCells));
	EXPECT_TRUE(vCells.empty());
	EXPECT_TRUE(EditorTileRegion::Collect(4, 3, {-1, 1}, true, 4, At, vCells));
	EXPECT_TRUE(vCells.empty());
}

TEST(EditorTileRegion, ConstrainedDragsRespectTheStartAndQuadrant)
{
	const ivec2 Start(20, 30);
	EXPECT_EQ(EditorTileRegion::Snap(Start, {8, 32}, false), ivec2(8, 30));
	EXPECT_EQ(EditorTileRegion::Snap(Start, {18, 38}, false), ivec2(20, 38));
	EXPECT_EQ(EditorTileRegion::Snap(Start, {14, 38}, false), ivec2(12, 38));
	EXPECT_EQ(EditorTileRegion::Snap(Start, {8, 32}, true), ivec2(8, 42));
	EXPECT_EQ(EditorTileRegion::Snap(Start, Start, true), Start);
}
