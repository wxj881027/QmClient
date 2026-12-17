#include <game/editor/auto_tile.h>
#include <game/editor/auto_tile_editor.h>
#include <game/editor/mapitems/layer_tiles.h>

#include <gtest/gtest.h>

#include <array>
#include <map>
#include <vector>

using namespace EditorAutoTile;

TEST(EditorAutoTile, OneFillTileCoversTheWholeOutlineIncludingBoundaries)
{
	SRecipe Recipe;
	Recipe.m_aPatterns[0].m_aSlots[CENTER] = 42;
	const auto Plan = Compile(Recipe, false);
	ASSERT_TRUE(Plan);
	CTile aTiles[4]{};
	aTiles[0].m_Index = 7;
	aTiles[1].m_Index = 255;
	aTiles[2].m_Index = 6;
	const STiles View{aTiles, 2, 2};
	EXPECT_EQ(Plan->At(View, 0, 0), 42);
	EXPECT_EQ(Plan->At(View, 1, 0), 42);
	EXPECT_EQ(Plan->At(View, 0, 1), 42);
	EXPECT_EQ(Plan->At(View, 1, 1), 0);
	EXPECT_EQ(Plan->At(View, 2, 0), 0);
	EXPECT_EQ(Plan->At(View, -1, 1), 0);
	EXPECT_EQ(aTiles[1].m_Index, 255);
}

TEST(EditorAutoTile, NineSlicePlacesEdgesOutsideCornersAndCenterInAtlasOrder)
{
	SRecipe Recipe;
	ASSERT_TRUE(Recipe.m_aPatterns[0].AssignBlock(Recipe.m_Grid, 17));
	const auto Plan = Compile(Recipe, false);
	ASSERT_TRUE(Plan);
	CTile aTiles[9]{};
	for(int i = 0; i < 9; ++i)
		aTiles[i].m_Index = (uint8_t)(i + 1);
	const STiles View{aTiles, 3, 3};
	const int aExpected[] = {17, 18, 19, 33, 34, 35, 49, 50, 51};
	for(int i = 0; i < 9; ++i)
		EXPECT_EQ(Plan->At(View, i % 3, i / 3), aExpected[i]);
}

TEST(EditorAutoTile, MissingDiagonalSelectsInnerCornerAndMissingSideSelectsEdge)
{
	SRecipe Recipe;
	auto &Pattern = Recipe.m_aPatterns[0];
	ASSERT_TRUE(Pattern.AssignBlock(Recipe.m_Grid, 17));
	Pattern.m_aSlots[INNER_TOP_RIGHT] = 91;
	const auto Plan = Compile(Recipe, false);
	ASSERT_TRUE(Plan);
	CTile aTiles[9]{};
	for(auto &Tile : aTiles)
		Tile.m_Index = 1;
	const STiles View{aTiles, 3, 3};
	aTiles[2].m_Index = 0;
	EXPECT_EQ(Plan->At(View, 1, 1), 91);
	aTiles[5].m_Index = 0;
	EXPECT_EQ(Plan->At(View, 1, 1), 35);
	aTiles[1].m_Index = 0;
	EXPECT_EQ(Plan->At(View, 1, 1), 19);
}

TEST(EditorAutoTile, EachGameTerrainHasIndependentEdgesAndSpawnStaysEmpty)
{
	SRecipe Recipe;
	Recipe.m_aPatterns[1].m_aSlots[CENTER] = 7;
	Recipe.m_aPatterns[1].m_aSlots[RIGHT] = 8;
	Recipe.m_aPatterns[3].m_aSlots[CENTER] = 18;
	Recipe.m_aPatterns[4].m_aSlots[CENTER] = 29;
	const auto Plan = Compile(Recipe, true);
	ASSERT_TRUE(Plan);
	CTile aTiles[6]{};
	aTiles[0].m_Index = aTiles[1].m_Index = TILE_SOLID;
	aTiles[2].m_Index = TILE_NOHOOK;
	aTiles[3].m_Index = TILE_FREEZE;
	aTiles[4].m_Index = ENTITY_OFFSET + ENTITY_SPAWN;
	aTiles[5].m_Index = TILE_DEATH;
	const STiles View{aTiles, 6, 1};
	EXPECT_EQ(Plan->At(View, 0, 0), 7);
	EXPECT_EQ(Plan->At(View, 1, 0), 8);
	EXPECT_EQ(Plan->At(View, 2, 0), 18);
	EXPECT_EQ(Plan->At(View, 3, 0), 29);
	EXPECT_EQ(Plan->At(View, 4, 0), 0);
	EXPECT_EQ(Plan->At(View, 5, 0), 0);
}

TEST(EditorAutoTile, CustomRulesHonorPriorityEmptySidesAndWildcards)
{
	SRecipe Recipe;
	auto &Pattern = Recipe.m_aPatterns[0];
	Pattern.m_aSlots[CENTER] = 2;
	Pattern.m_aRules[0] = {41, NeighborBit(LEFT), NeighborBit(RIGHT)};
	Pattern.m_aRules[1] = {15, NeighborBit(LEFT), 0};
	const auto Plan = Compile(Recipe, false);
	ASSERT_TRUE(Plan);
	CTile aTiles[6]{};
	aTiles[0].m_Index = aTiles[1].m_Index = aTiles[2].m_Index = aTiles[5].m_Index = 7;
	const STiles View{aTiles, 3, 2};
	EXPECT_EQ(Plan->At(View, 2, 0), 41);
	EXPECT_EQ(Plan->At(View, 1, 0), 15);
	EXPECT_EQ(Plan->At(View, 0, 0), 2);
	EXPECT_EQ(Plan->At(View, 0, 1), 0);
}

TEST(EditorAutoTile, InvalidNineSliceNeverPartiallyReplacesManualChoices)
{
	SPattern Pattern;
	Pattern.m_aSlots[CENTER] = 9;
	Pattern.m_aSlots[INNER_BOTTOM_RIGHT] = 83;
	const auto Original = Pattern;
	EXPECT_FALSE(Pattern.AssignBlock({}, 0));
	EXPECT_FALSE(Pattern.AssignBlock({}, 15));
	EXPECT_FALSE(Pattern.AssignBlock({}, 224));
	EXPECT_EQ(Pattern, Original);
	ASSERT_TRUE(Pattern.AssignBlock({}, 221));
	EXPECT_EQ(Pattern.m_aSlots[BOTTOM_RIGHT], 255);
	EXPECT_EQ(Pattern.m_aSlots[INNER_BOTTOM_RIGHT], 83);
}

TEST(EditorAutoTile, RejectsReservedOrOutOfRangeCellsAndConflictingNeighbors)
{
	SRecipe Recipe;
	Recipe.m_aPatterns[0].m_aSlots[CENTER] = 0;
	EXPECT_FALSE(Compile(Recipe, false));
	Recipe.m_aPatterns[0].m_aSlots[CENTER] = 256;
	EXPECT_FALSE(Compile(Recipe, false));
	Recipe.m_aPatterns[0].m_aSlots[CENTER] = 1;
	Recipe.m_aPatterns[0].m_aRules[0] = {35, 1, 1};
	EXPECT_FALSE(Compile(Recipe, false));
	Recipe.m_aPatterns[0].m_aRules[0] = {};
	Recipe.m_Grid = {0, 3, false};
	EXPECT_FALSE(Compile(Recipe, false));
	EXPECT_EQ(SPage::For(Recipe.m_Grid, 1).m_Count, 0);
}

TEST(EditorAutoTile, ARepeatedImageUsesOneNonzeroTileAndDoesNotChangeOriginalPixels)
{
	SRecipe Recipe;
	Recipe.m_Grid = {1, 1, false};
	Recipe.m_aPatterns[1].m_aSlots[CENTER] = 0;
	Recipe.m_aPatterns[4].m_aSlots[TOP] = 0;
	const auto Plan = Compile(Recipe, true);
	ASSERT_TRUE(Plan);
	ASSERT_EQ(Plan->m_NumCells, 1);
	EXPECT_EQ(Plan->m_aCells[1], 0);
	const int Size = PackedSize(Recipe.m_Grid, 1, 1);
	ASSERT_EQ(Size, 16);
	const std::array<uint8_t, 4> Input{51, 49, 33, 209};
	std::vector<uint8_t> Packed(Size * Size * 4, 255);
	ASSERT_TRUE(Pack(Recipe.m_Grid, *Plan, 1, 1, Input, Packed));
	EXPECT_EQ(Packed[3], 0);
	EXPECT_EQ(Packed[4], 51);
	EXPECT_EQ(Packed[7], 209);
	EXPECT_EQ(Packed[11], 0);
	EXPECT_EQ(PackedSize(Recipe.m_Grid, 4096, 4096), 2048);
}

TEST(EditorAutoTile, UnevenCutsKeepLastColumnAndDoNotSampleTheNextTile)
{
	SRecipe Recipe;
	Recipe.m_Grid = {2, 1, false};
	Recipe.m_aPatterns[0].m_aSlots[CENTER] = 1;
	const auto Plan = Compile(Recipe, false);
	ASSERT_TRUE(Plan);
	const int Size = PackedSize(Recipe.m_Grid, 3, 1);
	ASSERT_EQ(Size, 32);
	const std::array<uint8_t, 12> Input{255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 128};
	std::vector<uint8_t> Output(Size * Size * 4, 0);
	ASSERT_TRUE(Pack(Recipe.m_Grid, *Plan, 3, 1, Input, Output));
	EXPECT_EQ(Output[8], 0);
	EXPECT_EQ(Output[9], 255);
	EXPECT_EQ(Output[14], 255);
	EXPECT_EQ(Output[15], 128);
	EXPECT_EQ(Output[Size * 4 + 15], 128);
	EXPECT_FALSE(Pack(Recipe.m_Grid, *Plan, 3, 1, std::span(Input).first(8), Output));
	Output.pop_back();
	EXPECT_FALSE(Pack(Recipe.m_Grid, *Plan, 3, 1, Input, Output));
}

TEST(EditorAutoTile, LargeGridPacksTheChosenCellOnly)
{
	SRecipe Recipe;
	Recipe.m_Grid = {256, 256, false};
	Recipe.m_aPatterns[0].m_aSlots[CENTER] = 65535;
	const auto Plan = Compile(Recipe, false);
	ASSERT_TRUE(Plan);
	EXPECT_EQ(Plan->m_NumCells, 1);
	EXPECT_EQ(Plan->m_aCells[1], 65535);
	std::vector<uint8_t> Image(256 * 256 * 4, 0);
	Image.back() = 128;
	std::array<uint8_t, 16 * 16 * 4> Out{};
	ASSERT_TRUE(Pack(Recipe.m_Grid, *Plan, 256, 256, Image, Out));
	EXPECT_EQ(Out[7], 128);
}

TEST(EditorAutoTile, PresetsRoundTripAndMalformedDataCannotReplaceDraft)
{
	SRecipe Recipe;
	Recipe.m_Grid = {5, 4, false};
	Recipe.m_aPatterns[3].m_aSlots[INNER_TOP_LEFT] = 0;
	Recipe.m_aPatterns[4].m_aRules.back() = {19, 7, 248};
	const auto Text = Serialize(Recipe);
	ASSERT_LE(Text.size(), MAX_PRESET_SIZE);
	ASSERT_EQ(Parse(Text), Recipe);
	EXPECT_FALSE(Parse(Text.substr(0, Text.size() / 2)));
	EXPECT_FALSE(Parse(Text + " 1"));
	EXPECT_FALSE(Parse("QmAutoTile 2 16 16 1"));
	EXPECT_FALSE(Parse("QmAutoTile 1 9999999999999999999999999 1 0"));
	EXPECT_FALSE(Parse(std::string(MAX_PRESET_SIZE + 1, ' ')));
	SAuthoring Edit;
	Edit.SelectImage(true, 16, 16);
	ASSERT_TRUE(Edit.Assign(61));
	EXPECT_FALSE(Edit.Restore(Recipe, 3, 4));
	EXPECT_EQ(Edit.Cell(), 61);
	ASSERT_TRUE(Edit.Restore(Recipe, 20, 16));
	EXPECT_EQ(Edit.Recipe(), Recipe);
}

TEST(EditorAutoTile, LastPartialPageKeepsTheOriginalRowStride)
{
	const SGrid Grid{19, 17, false};
	const SPage Page = SPage::For(Grid, 100);
	ASSERT_EQ(Page.m_Count, 4);
	EXPECT_EQ(Page.m_Width, 3);
	EXPECT_EQ(Page.m_Height, 1);
	EXPECT_EQ(Page.Hit(Grid, 0, 0), 320);
	EXPECT_EQ(Page.Hit(Grid, 0.95f, 0.95f), 322);
	EXPECT_EQ(Page.Hit(Grid, 1, 0), EMPTY);
	EXPECT_EQ(Page.Hit(Grid, -0.1f, 0), EMPTY);
	EXPECT_EQ(SPage::For({}, 0).Hit({}, 0, 0), EMPTY);
}

TEST(EditorAutoTile, SwitchingModesKeepsSeparateDraftsAndAssignsTheActiveTerrain)
{
	SAuthoring Edit;
	Edit.SelectImage(true, 512, 512);
	ASSERT_EQ(Edit.m_Mode, SAuthoring::ATLAS);
	ASSERT_TRUE(Edit.Assign(45));
	Edit.m_Terrain = 4;
	Edit.SelectMode(SAuthoring::SINGLE);
	EXPECT_EQ(Edit.Cell(), 0);
	EXPECT_EQ(Edit.Recipe().m_aPatterns[1].m_aSlots[CENTER], EMPTY);
	Edit.SelectMode(SAuthoring::GRID);
	Edit.SetGrid(4, 4);
	Edit.m_Block = true;
	ASSERT_FALSE(Edit.Assign(2));
	EXPECT_TRUE(Edit.m_Block);
	ASSERT_TRUE(Edit.Assign(0));
	EXPECT_FALSE(Edit.m_Block);
	EXPECT_EQ(Edit.Cell(), 5);
	Edit.SelectMode(SAuthoring::ATLAS);
	EXPECT_EQ(Edit.Cell(), EMPTY);
	Edit.m_Terrain = 1;
	EXPECT_EQ(Edit.Cell(), 45);
	Edit.SelectImage(false, 20, 20);
	EXPECT_EQ(Edit.m_Terrain, 0);
	EXPECT_EQ(Edit.m_Mode, SAuthoring::SINGLE);
	EXPECT_EQ(Edit.Cell(), 0);
}

TEST(EditorAutoTile, NeighborCycleChangesOnlyTheChosenCondition)
{
	SAuthoring Edit;
	Edit.m_Custom = true;
	ASSERT_TRUE(Edit.Assign(13));
	auto &Rule = Edit.Rule();
	Rule.Cycle(TOP);
	Rule.Cycle(BOTTOM);
	EXPECT_EQ(Rule.m_Same, NeighborBit(TOP) | NeighborBit(BOTTOM));
	Rule.Cycle(TOP);
	EXPECT_EQ(Rule.m_Different, NeighborBit(TOP));
	EXPECT_EQ(Rule.m_Same, NeighborBit(BOTTOM));
	Rule.Cycle(TOP);
	Rule.Cycle(CENTER);
	EXPECT_EQ(Rule.m_Different, 0);
	EXPECT_EQ(Edit.Cell(), 13);
	EXPECT_EQ(Edit.Pattern().m_aSlots[CENTER], EMPTY);
}

namespace
{
	using THistory = EditorTileStateChangeHistory<STileStateChange>;
	using TOutput = std::map<int, int>;

	SRecipe LineRecipe()
	{
		SRecipe Recipe;
		auto &Slots = Recipe.m_aPatterns[0].m_aSlots;
		Slots[CENTER] = 44;
		Slots[LEFT] = 34;
		Slots[RIGHT] = 35;
		return Recipe;
	}
}

TEST(EditorAutoTile, ExtendingAPlatformUpdatesTheOldEndAndCreatesANewEnd)
{
	const auto Plan = Compile(LineRecipe(), false);
	ASSERT_TRUE(Plan);
	CTile aSource[5]{}, aArt[5]{};
	aSource[1].m_Index = aSource[2].m_Index = aSource[3].m_Index = 1;
	aArt[1].m_Index = 34;
	aArt[2].m_Index = 35;
	aArt[2].m_Flags = TILEFLAG_OPAQUE;
	THistory History;
	History[0][3] = {true, {}, aSource[3]};
	TOutput Updated;
	Plan->Changes({aSource, 5, 1}, {aArt, 5, 1}, History, [&](int X, int Y, uint8_t Tile) {
		EXPECT_EQ(Y, 0);
		Updated.emplace(X, Tile);
	});
	const TOutput Expected{{2, 44}, {3, 35}};
	EXPECT_EQ(Updated, Expected);

	aArt[2].m_Index = 44;
	aArt[3].m_Index = 35;
	History[0][3] = {true, aSource[3], {}};
	aSource[3] = {};
	Updated.clear();
	Plan->Changes({aSource, 5, 1}, {aArt, 5, 1}, History, [&](int X, int, uint8_t Tile) { Updated.emplace(X, Tile); });
	const TOutput Erased{{2, 35}, {3, 0}};
	EXPECT_EQ(Updated, Erased);
}

TEST(EditorAutoTile, AStrokeRespectsRepaintedErasedAndRotatedNeighbors)
{
	const auto Plan = Compile(LineRecipe(), false);
	ASSERT_TRUE(Plan);
	CTile aSource[3]{}, aArt[3]{};
	aSource[0].m_Index = aSource[1].m_Index = aSource[2].m_Index = 1;
	THistory History;
	History[0][2] = {true, {}, aSource[2]};
	for(CTile Manual : {CTile{99, 0, 0, 0}, CTile{}, CTile{35, TILEFLAG_YFLIP, 0, 0}})
	{
		aArt[1] = Manual;
		TOutput Updated;
		Plan->Changes({aSource, 3, 1}, {aArt, 3, 1}, History, [&](int X, int, uint8_t Tile) { Updated.emplace(X, Tile); });
		const TOutput Expected{{2, 35}};
		EXPECT_EQ(Updated, Expected);
	}
}

TEST(EditorAutoTile, ChangingTerrainUpdatesDiagonalNeighborsEvenWhenBothTilesAreSolid)
{
	SRecipe Recipe;
	Recipe.m_aPatterns[1].m_aSlots[CENTER] = 2;
	Recipe.m_aPatterns[1].m_aSlots[INNER_TOP_LEFT] = 12;
	Recipe.m_aPatterns[3].m_aSlots[CENTER] = 22;
	const auto Plan = Compile(Recipe, true);
	ASSERT_TRUE(Plan);
	CTile aSource[9]{}, aArt[9]{};
	for(int i = 0; i < 9; ++i)
	{
		aSource[i].m_Index = TILE_SOLID;
		aArt[i].m_Index = 2;
	}
	THistory History;
	History[0][0] = {true, aSource[0], {TILE_NOHOOK, 0, 0, 0}};
	aSource[0].m_Index = TILE_NOHOOK;
	TOutput Updated;
	Plan->Changes({aSource, 3, 3}, {aArt, 3, 3}, History, [&](int X, int Y, uint8_t Tile) { Updated.emplace(Y * 3 + X, Tile); });
	const TOutput Expected{{0, 22}, {4, 12}};
	EXPECT_EQ(Updated, Expected);
}

TEST(EditorAutoTile, FollowSkipsUnavailableOrResizedLayers)
{
	const auto Plan = Compile(LineRecipe(), false);
	ASSERT_TRUE(Plan);
	CTile aSource[4]{}, aArt[4]{};
	aSource[0].m_Index = 1;
	THistory History;
	History[0][0] = {true, {}, aSource[0]};
	const auto Unexpected = [](int, int, uint8_t) { ADD_FAILURE(); };
	Plan->Changes({aSource, 2, 2}, {aArt, 1, 2}, History, Unexpected);
	Plan->Changes({aSource, 2, 2}, {aArt, 2, 1}, History, Unexpected);
	Plan->Changes({aSource, 2, 2}, {nullptr, 2, 2}, History, Unexpected);
	Plan->Changes({nullptr, 2, 2}, {aArt, 2, 2}, History, Unexpected);
}

TEST(EditorAutoTile, PaintingSeparateSegmentsLeavesTheGapAlone)
{
	const auto Plan = Compile(LineRecipe(), false);
	ASSERT_TRUE(Plan);
	CTile aSource[9]{}, aArt[9]{};
	THistory History;
	for(int X : {0, 1, 2, 7, 8})
	{
		aSource[X].m_Index = 1;
		History[0][X] = {true, {}, aSource[X]};
	}
	// 中间有一块之前未铺图的地形。补画两端时不应顺便重铺中间。
	aSource[4].m_Index = 1;
	TOutput Updated;
	Plan->Changes({aSource, 9, 1}, {aArt, 9, 1}, History, [&](int X, int, uint8_t Tile) {
		EXPECT_TRUE(Updated.emplace(X, Tile).second);
	});
	const TOutput Expected{{0, 34}, {1, 44}, {2, 35}, {7, 34}, {8, 35}};
	EXPECT_EQ(Updated, Expected);
}

TEST(EditorAutoTile, ChangingAnOutlineTileWithoutChangingOccupancyEmitsNothing)
{
	const auto Plan = Compile(LineRecipe(), false);
	ASSERT_TRUE(Plan);
	CTile aSource[1]{{5, 0, 0, 0}}, aArt[1]{{34, 0, 0, 0}};
	THistory History;
	History[0][0] = {true, {4, 0, 0, 0}, aSource[0]};
	History[-1][-1] = {true, {}, aSource[0]};
	Plan->Changes({aSource, 1, 1}, {aArt, 1, 1}, History, [](int, int, uint8_t) { ADD_FAILURE(); });
}
