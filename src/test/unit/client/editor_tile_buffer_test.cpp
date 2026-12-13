#include <game/editor/editor_tile_buffer.h>

#include <gtest/gtest.h>

#include <array>
#include <limits>

using EditorTiles::CGrid;
using EditorTiles::SIDE;
using EditorTiles::SVertex;

namespace
{
	void MarkClean(CGrid &Grid)
	{
		for(auto &Block : Grid.m_vBlocks)
			Block.m_Dirty = false;
	}
}

TEST(EditorTileBuffer, OneStampRefreshesJustTheFourBlocksItTouches)
{
	CGrid Grid(SIDE * 3, SIDE * 2, true);
	ASSERT_EQ(Grid.m_vBlocks.size(), 6u);
	EXPECT_TRUE(Grid.Block(2, 1).m_Dirty);
	MarkClean(Grid);
	Grid.Invalidate(SIDE - 5, SIDE - 5, 11, 11);
	for(int Row = 0; Row < 2; ++Row)
	{
		EXPECT_TRUE(Grid.Block(0, Row).m_Dirty);
		EXPECT_TRUE(Grid.Block(1, Row).m_Dirty);
		EXPECT_FALSE(Grid.Block(2, Row).m_Dirty);
	}
}

TEST(EditorTileBuffer, LocalChangesAccumulateUntilTheNextOverview)
{
	CGrid Grid(SIDE * 2 + 1, SIDE + 1, true);
	MarkClean(Grid);
	Grid.Invalidate(0, 0, SIDE, SIDE);
	Grid.Invalidate(SIDE * 2, SIDE, 1, 1);
	EXPECT_TRUE(Grid.Block(0, 0).m_Dirty);
	EXPECT_FALSE(Grid.Block(1, 0).m_Dirty);
	EXPECT_FALSE(Grid.Block(0, 1).m_Dirty);
	EXPECT_FALSE(Grid.Block(1, 1).m_Dirty);
	EXPECT_TRUE(Grid.Block(2, 1).m_Dirty);
}

TEST(EditorTileBuffer, ClipsPartialEdgeBlocksAndRejectsEmptyEdits)
{
	CGrid Grid(SIDE + 7, SIDE, true);
	MarkClean(Grid);
	Grid.Invalidate(-10, -8, 10, 100);
	Grid.Invalidate(-10, -8, 12, 8);
	Grid.Invalidate(0, 0, 0, 1);
	Grid.Invalidate(SIDE + 7, 5, 1, 1);
	EXPECT_FALSE(Grid.Block(0, 0).m_Dirty);
	EXPECT_FALSE(Grid.Block(1, 0).m_Dirty);
	Grid.Invalidate(SIDE + 6, SIDE - 1, std::numeric_limits<int>::max(), 99);
	EXPECT_FALSE(Grid.Block(0, 0).m_Dirty);
	EXPECT_TRUE(Grid.Block(1, 0).m_Dirty);
	Grid.Invalidate(-1, -2, 2, 3);
	EXPECT_TRUE(Grid.Block(0, 0).m_Dirty);
}

TEST(EditorTileBuffer, SkipsAirAndKeepsAbsolutePositionsAcrossBlocks)
{
	std::vector<SVertex> vVertices;
	EditorTiles::AppendTile(vVertices, CTile{TILE_AIR}, 0, 0);
	EXPECT_TRUE(vVertices.empty());
	EditorTiles::AppendTile(vVertices, CTile{TILE_SOLID}, SIDE + 1, SIDE - 1);
	ASSERT_EQ(vVertices.size(), 4u);
	EXPECT_EQ(vVertices[0].m_Position, vec2((SIDE + 1) * 32, (SIDE - 1) * 32));
	EXPECT_EQ(vVertices[2].m_Position, vec2((SIDE + 2) * 32, SIDE * 32));
}

TEST(EditorTileBuffer, FlipsAndRotationsAddressTheSameAtlasTile)
{
	struct SCase
	{
		int m_Flags;
		std::array<int, 4> m_aCorners;
	};
	// 四个角从左上顺时针排列，纹理坐标的高位为纵坐标。
	constexpr SCase aCases[] = {
		{0, {0, 1, 3, 2}},
		{TILEFLAG_XFLIP, {1, 0, 2, 3}},
		{TILEFLAG_YFLIP, {2, 3, 1, 0}},
		{ROTATION_180, {3, 2, 0, 1}},
		{ROTATION_90, {2, 0, 1, 3}},
		{TILEFLAG_ROTATE | TILEFLAG_XFLIP, {3, 1, 0, 2}},
		{TILEFLAG_ROTATE | TILEFLAG_YFLIP, {0, 2, 3, 1}},
		{ROTATION_270, {1, 3, 2, 0}},
	};
	for(const auto &Case : aCases)
	{
		std::vector<SVertex> vVertices;
		CTile Tile{255};
		Tile.m_Flags = Case.m_Flags | TILEFLAG_OPAQUE;
		EditorTiles::AppendTile(vVertices, Tile, 0, 0);
		ASSERT_EQ(vVertices.size(), 4u);
		for(size_t i = 0; i < vVertices.size(); ++i)
		{
			const auto &UV = vVertices[i].m_TexCoord;
			EXPECT_EQ(UV.x + 2 * UV.y, Case.m_aCorners[i]);
			EXPECT_EQ(UV.z, 255);
			EXPECT_EQ(UV.w, (Case.m_Flags & TILEFLAG_ROTATE) != 0);
		}
	}
}
