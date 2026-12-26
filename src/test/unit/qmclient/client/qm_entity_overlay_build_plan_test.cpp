#include <game/map/qm_entity_overlay_build_plan.h>
#include <game/map/qm_entity_procedural.h>

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

namespace
{
	using CPlan = CQmEntityOverlayBuildPlan;

	std::vector<CPlan::ECategory> ScheduledCategories(const CPlan &Plan)
	{
		std::vector<CPlan::ECategory> vCategories;
		for(auto Category = Plan.NextPresent(); Category != CPlan::NUM_CATEGORIES; Category = Plan.NextPresent(Category + 1))
			vCategories.push_back(Category);
		return vCategories;
	}
}

TEST(QmEntityTilePass, EqualSwitchColorsShareOnePassWithoutAddingStartOrFinishTiles)
{
	int PassCount = 0;
	const ColorRGBA Base(1, 1, 1, 0.5f);
	SQmEntityTilePass::ForEach(SQmEntityTilePass::ELayer::SWITCH, Base, 50,
		[](CPlan::ECategory) { return 100; }, [&](SQmEntityTilePass &Pass) {
			++PassCount;
			EXPECT_EQ(Pass.m_Color, Base);
			for(const int Tile : {TILE_SWITCHOPEN, TILE_SWITCHTIMEDOPEN, TILE_DEATH, TILE_FREEZE, TILE_LFREEZE, TILE_UNFREEZE, TILE_LUNFREEZE, TILE_DFREEZE, TILE_DUNFREEZE})
				EXPECT_TRUE(SQmEntityTilePass::Filter(Tile, &Pass)) << Tile;
			EXPECT_FALSE(SQmEntityTilePass::Filter(TILE_START, &Pass));
			EXPECT_FALSE(SQmEntityTilePass::Filter(TILE_FINISH, &Pass));
		});
	EXPECT_EQ(PassCount, 1);
}

TEST(QmEntityTilePass, SpecialLayersKeepDistinctTintsAndSkipHiddenGroupsInOrder)
{
	const ColorRGBA Base(0.8f, 0.9f, 1, 0.5f);
	const std::array<int, 5> aAlpha{50, 100, 100, 0, 50};
	std::vector<SQmEntityTilePass> vPasses;
	SQmEntityTilePass::ForEach(SQmEntityTilePass::ELayer::SPECIAL, Base, 50,
		[&](CPlan::ECategory Category) { return aAlpha.at(Category); },
		[&](const SQmEntityTilePass &Pass) { vPasses.push_back(Pass); });
	ASSERT_EQ(vPasses.size(), 4u);
	EXPECT_EQ(vPasses[0].m_Color, ColorRGBA(1, 1, 1, 0.25f));
	EXPECT_EQ(vPasses[1].m_Color, ColorRGBA(1, 1, 1, 0.5f));
	EXPECT_EQ(vPasses[2].m_Color, vPasses[0].m_Color);
	EXPECT_EQ(vPasses[3].m_Color, Base);
	const std::array<std::vector<int>, 4> aExpected{{
		{TILE_DEATH},
		{TILE_FREEZE, TILE_UNFREEZE, TILE_LFREEZE, TILE_LUNFREEZE},
		{TILE_DUNFREEZE},
		{TILE_START, TILE_FINISH},
	}};
	for(size_t i = 0; i < vPasses.size(); ++i)
	{
		std::vector<int> vMatches;
		for(int Tile = 0; Tile <= 255; ++Tile)
		{
			if(SQmEntityTilePass::Filter(static_cast<unsigned char>(Tile), &vPasses[i]))
				vMatches.push_back(Tile);
		}
		EXPECT_EQ(vMatches, aExpected[i]);
	}
}

TEST(QmEntityTilePass, HiddenSwitchBaseDoesNotHideIndependentFreezeTiles)
{
	int PassCount = 0;
	SQmEntityTilePass::ForEach(SQmEntityTilePass::ELayer::SWITCH, ColorRGBA(1, 1, 1, 0), 100,
		[](CPlan::ECategory Category) { return Category == CPlan::FREEZE ? 75 : 0; },
		[&](SQmEntityTilePass &Pass) {
			++PassCount;
			EXPECT_FLOAT_EQ(Pass.m_Color.a, 0.75f);
			EXPECT_TRUE(SQmEntityTilePass::Filter(TILE_LFREEZE, &Pass));
			EXPECT_FALSE(SQmEntityTilePass::Filter(TILE_DEATH, &Pass));
			EXPECT_FALSE(SQmEntityTilePass::Filter(TILE_SWITCHOPEN, &Pass));
			EXPECT_FALSE(SQmEntityTilePass::Filter(TILE_UNFREEZE, &Pass));
		});
	EXPECT_EQ(PassCount, 1);
}

TEST(QmEntityOverlayBuildPlan, EmptyAndOrdinaryTilesDoNotScheduleSpecialLayers)
{
	CPlan Plan;
	EXPECT_TRUE(ScheduledCategories(Plan).empty());
	for(const int Index : {TILE_AIR, TILE_SOLID, TILE_NOHOOK, TILE_SWITCHTIMEDOPEN})
		Plan.Record(Index);
	EXPECT_TRUE(ScheduledCategories(Plan).empty());
}

TEST(QmEntityOverlayBuildPlan, LiveFreezeAliasesScheduleTheirMatchingLayers)
{
	CPlan Plan;
	Plan.Record(TILE_LFREEZE);
	Plan.Record(TILE_LUNFREEZE);
	EXPECT_EQ(ScheduledCategories(Plan), (std::vector<CPlan::ECategory>{CPlan::FREEZE, CPlan::UNFREEZE}));
}

TEST(QmEntityOverlayBuildPlan, RepeatedTilesAndAliasesBuildEachCategoryOnce)
{
	CPlan Plan;
	for(const int Index : {TILE_LFREEZE, TILE_FREEZE, TILE_FREEZE, TILE_LUNFREEZE, TILE_UNFREEZE})
		Plan.Record(Index);
	EXPECT_EQ(ScheduledCategories(Plan), (std::vector<CPlan::ECategory>{CPlan::FREEZE, CPlan::UNFREEZE}));
}

TEST(QmEntityOverlayBuildPlan, MixedTilesKeepTheExistingSpecialLayerOrder)
{
	CPlan Plan;
	for(const int Index : {TILE_DUNFREEZE, TILE_DFREEZE, TILE_UNFREEZE, TILE_FREEZE, TILE_DEATH, TILE_AIR})
		Plan.Record(Index);
	EXPECT_EQ(ScheduledCategories(Plan), (std::vector<CPlan::ECategory>{CPlan::DEATH, CPlan::FREEZE, CPlan::UNFREEZE, CPlan::DEEP_FREEZE, CPlan::DEEP_UNFREEZE}));
}

TEST(QmEntityOverlayBuildPlan, FreshPlanDoesNotRetainPreviousMapCategories)
{
	CPlan Plan;
	Plan.Record(TILE_DEATH);
	ASSERT_EQ(ScheduledCategories(Plan), (std::vector<CPlan::ECategory>{CPlan::DEATH}));
	Plan = CPlan{};
	Plan.Record(TILE_DUNFREEZE);
	EXPECT_EQ(ScheduledCategories(Plan), (std::vector<CPlan::ECategory>{CPlan::DEEP_UNFREEZE}));
}

TEST(QmEntityOverlayBuildPlan, FreezeCategoriesDoNotScheduleDeathOrOrdinaryTiles)
{
	CPlan Plan;
	for(const int Index : {TILE_DEATH, TILE_FREEZE, TILE_SWITCHTIMEDOPEN, TILE_LUNFREEZE})
		Plan.Record(Index, false);
	EXPECT_EQ(ScheduledCategories(Plan), (std::vector<CPlan::ECategory>{CPlan::FREEZE, CPlan::UNFREEZE}));
}

TEST(QmEntityOverlayBuildPlan, SurfaceEdgeCacheClipsToViewAndKeepsOwnedFillets)
{
	CQmEntitySurfaceEdges Edges;
	ASSERT_TRUE(Edges.Begin(4, 3));
	Edges.Add(2, 0, {0});
	Edges.Add(0, 1, {0});
	Edges.Add(1, 1, {QM_ENTITY_INTERIOR_NEIGHBORS});
	Edges.Add(2, 1, {QM_ENTITY_INTERIOR_NEIGHBORS | (QM_ENTITY_CORNER_TOP_LEFT << 8)});
	Edges.Add(3, 1, {QM_ENTITY_NEIGHBOR_TOP});
	Edges.Add(2, 2, {0});
	Edges.Finish();
	std::vector<ivec2> vVisible;
	const auto Visit = [&](int X, int Y) { vVisible.emplace_back(X, Y); };
	Edges.ForEach(1, 1, 3, 2, Visit);
	EXPECT_EQ(vVisible, (std::vector<ivec2>{{2, 1}}));

	Edges.Clear();
	vVisible.clear();
	Edges.ForEach(1, 1, 3, 2, Visit);
	EXPECT_EQ(vVisible, (std::vector<ivec2>{{1, 1}, {2, 1}}));
}

TEST(QmEntityOverlayBuildPlan, SparseViewportKeepsTheOriginalTeleCellIndices)
{
	CQmEntitySurfaceEdges Cells;
	ASSERT_TRUE(Cells.Begin(9, 6));
	Cells.Add(3, 0, {});
	Cells.Add(0, 1, {});
	Cells.Add(4, 1, {});
	Cells.Add(7, 1, {});
	Cells.Add(2, 4, {});
	Cells.Add(3, 4, {});
	Cells.Add(1, 5, {});
	Cells.Finish();

	std::vector<ivec2> vVisible;
	std::vector<size_t> vIndices;
	Cells.ForEachIndexed(2, 1, 7, 5, [&](int X, int Y, std::optional<size_t> Index) {
		ASSERT_TRUE(Index.has_value());
		vVisible.emplace_back(X, Y);
		vIndices.push_back(*Index);
	});
	EXPECT_EQ(vVisible, (std::vector<ivec2>{{4, 1}, {2, 4}, {3, 4}}));
	EXPECT_EQ(vIndices, (std::vector<size_t>{2, 4, 5}));

	ASSERT_TRUE(Cells.Begin(1, 2));
	Cells.Add(0, 1, {});
	Cells.Finish();
	vVisible.clear();
	Cells.ForEach(-3, -1, 3, 8, [&](int X, int Y) { vVisible.emplace_back(X, Y); });
	EXPECT_EQ(vVisible, (std::vector<ivec2>{{0, 1}}));
}

TEST(QmEntityOverlayBuildPlan, OversizedSurfaceCacheFallsBackWithoutPublishingPartialIndices)
{
	CQmEntitySurfaceEdges Cells;
	ASSERT_TRUE(Cells.Begin(4, 4));
	Cells.Add(1, 1, {});
	Cells.Finish();
	EXPECT_FALSE(Cells.Begin(65536, 65536));
	std::vector<ivec2> vVisible;
	Cells.ForEachIndexed(1, 1, 3, 2, [&](int X, int Y, std::optional<size_t> Index) {
		EXPECT_FALSE(Index.has_value());
		vVisible.emplace_back(X, Y);
	});
	EXPECT_EQ(vVisible, (std::vector<ivec2>{{1, 1}, {2, 1}}));
}

TEST(QmEntityOverlayBuildPlan, ProceduralFillReplacesEverySupportedCategory)
{
	for(const int Style : {0, 1, 2})
	{
		EXPECT_EQ(QmEntityProceduralFillReplacesCategory(Style, CPlan::DEATH), Style != 0);
		EXPECT_EQ(QmEntityProceduralFillReplacesCategory(Style, CPlan::FREEZE), Style != 0);
		EXPECT_EQ(QmEntityProceduralFillReplacesCategory(Style, CPlan::UNFREEZE), Style != 0);
		EXPECT_EQ(QmEntityProceduralFillReplacesCategory(Style, CPlan::DEEP_FREEZE), Style != 0);
		EXPECT_EQ(QmEntityProceduralFillReplacesCategory(Style, CPlan::DEEP_UNFREEZE), Style != 0);
		EXPECT_EQ(QmEntityProceduralFillReplacesCategory(Style, CPlan::START_LINE), Style != 0);
		EXPECT_EQ(QmEntityProceduralFillReplacesCategory(Style, CPlan::FINISH), Style != 0);
	}
	EXPECT_TRUE(QmEntityProceduralFillReplacesCategory(99, CPlan::FREEZE));
}

TEST(QmEntityOverlayBuildPlan, ProceduralGridKeepsBothWallMaterialsAndLiveFreezeAliases)
{
	EXPECT_EQ(QmEntityGridTypeForTile(TILE_AIR), QM_ENTITY_GRID_NONE);
	EXPECT_EQ(QmEntityGridTypeForTile(TILE_SWITCHTIMEDOPEN), QM_ENTITY_GRID_NONE);
	EXPECT_EQ(QmEntityGridTypeForTile(TILE_SOLID), QM_ENTITY_GRID_WALL_SOLID);
	EXPECT_EQ(QmEntityGridTypeForTile(TILE_NOHOOK), QM_ENTITY_GRID_WALL_NOHOOK);
	EXPECT_EQ(QmEntityGridTypeForTile(TILE_LFREEZE), CPlan::FREEZE + 1);
	EXPECT_EQ(QmEntityGridTypeForTile(TILE_LUNFREEZE), CPlan::UNFREEZE + 1);
	EXPECT_EQ(QmEntityGridTypeForTile(TILE_DFREEZE), CPlan::DEEP_FREEZE + 1);
	EXPECT_EQ(QmEntityGridTypeForTile(TILE_DUNFREEZE), CPlan::DEEP_UNFREEZE + 1);
	EXPECT_EQ(QmEntityGridTypeForTile(TILE_DEATH), CPlan::DEATH + 1);
	EXPECT_EQ(QmEntityGridTypeForTile(TILE_START), CPlan::START_LINE + 1);
	EXPECT_EQ(QmEntityGridTypeForTile(TILE_FINISH), CPlan::FINISH + 1);
}

TEST(QmEntityOverlayBuildPlan, RepeatedWallsAndEmptyGapsDoNotShareNeighbors)
{
	constexpr int Width = 14;
	std::array<unsigned, Width> aTopology{};
	QmBuildEntitySurfaceTopology(Width, 1, aTopology, [](int X, int) {
		return X < 5 || X > 8 ? QM_ENTITY_GRID_WALL_SOLID : QM_ENTITY_GRID_NONE;
	});
	for(const int Offset : {0, 9})
	{
		EXPECT_EQ(aTopology[Offset], QM_ENTITY_NEIGHBOR_RIGHT);
		for(int X = 1; X < 4; ++X)
			EXPECT_EQ(aTopology[Offset + X], QM_ENTITY_NEIGHBOR_LEFT | QM_ENTITY_NEIGHBOR_RIGHT);
		EXPECT_EQ(aTopology[Offset + 4], QM_ENTITY_NEIGHBOR_LEFT);
	}
	for(int X = 5; X <= 8; ++X)
		EXPECT_EQ(aTopology[X], 0u);
}

TEST(QmEntityOverlayBuildPlan, WallRunsClipToViewAndKeepMaterialAndBoundaryChanges)
{
	constexpr unsigned Interior = QM_ENTITY_INTERIOR_NEIGHBORS;
	constexpr unsigned Boundary = Interior & ~QM_ENTITY_NEIGHBOR_TOP;
	const uint8_t aGrid[] = {8, 8, 8, 8, 9, 9, 0, 8, 8, 8, 8, 8, 8, 8};
	const uint32_t aSurface[] = {Interior, Interior, Interior, Boundary, Interior, Interior, 0,
		Interior, Interior, Interior, Interior, Interior, Interior, Interior};
	CQmEntityWallRuns Runs;
	Runs.Build(7, 2, aGrid, aSurface);
	using TSpan = std::array<int, 5>;
	std::vector<TSpan> vVisible;
	const auto Collect = [&](int Start, int Row, int End, int Category, unsigned Neighbors) {
		vVisible.push_back({Start, Row, End, Category, static_cast<int>(Neighbors)});
	};
	Runs.ForEach(1, -1, 5, 1, Collect);
	EXPECT_EQ(vVisible, (std::vector<TSpan>{{1, 0, 3, 0, Interior}, {3, 0, 4, 0, Boundary}, {4, 0, 5, 1, Interior}}));
	vVisible.clear();
	Runs.ForEach(2, 1, 6, 9, Collect);
	EXPECT_EQ(vVisible, (std::vector<TSpan>{{2, 1, 6, 0, Interior}}));
	Runs.Build(7, 1, aGrid, aSurface);
	EXPECT_FALSE(Runs.Valid());
}

TEST(QmEntityOverlayBuildPlan, ProceduralFillColorUsesSpecifiedTintAndComposedOpacity)
{
	const auto Death = QmEntityProceduralFillColor(1, CPlan::DEATH, 100, 100);
	EXPECT_NEAR(Death.r, 0xD6 / 255.0f, 0.0001f);
	EXPECT_NEAR(Death.g, 0x45 / 255.0f, 0.0001f);
	EXPECT_NEAR(Death.b, 0x45 / 255.0f, 0.0001f);
	EXPECT_NEAR(Death.a, 0.16f, 0.0001f);

	const auto Freeze = QmEntityProceduralFillColor(2, CPlan::FREEZE, 50, 40);
	EXPECT_NEAR(Freeze.r, 0x5A / 255.0f, 0.0001f);
	EXPECT_NEAR(Freeze.g, 0xA9 / 255.0f, 0.0001f);
	EXPECT_NEAR(Freeze.b, 0xE6 / 255.0f, 0.0001f);
	EXPECT_NEAR(Freeze.a, 0.22f * 0.5f * 0.4f, 0.0001f);

	EXPECT_EQ(QmEntityProceduralFillColor(1, CPlan::NUM_CATEGORIES, 100, 100).a, 0.0f);
	EXPECT_EQ(QmEntityProceduralFillColor(0, CPlan::FREEZE, 100, 100).a, 0.0f);
	EXPECT_EQ(QmEntityProceduralFillColor(1, CPlan::FREEZE, -50, 500).a, 0.0f);
	EXPECT_NEAR(QmEntityProceduralFillColor(1, CPlan::FREEZE, 500, 500).a, 0.22f, 0.0001f);
}

TEST(QmEntityOverlayBuildPlan, StartAndFinishUseTheirOwnProceduralCategories)
{
	CPlan Plan;
	Plan.Record(TILE_START);
	Plan.Record(TILE_FINISH);
	EXPECT_EQ(ScheduledCategories(Plan), (std::vector<CPlan::ECategory>{CPlan::START_LINE, CPlan::FINISH}));

	const auto Start = QmEntityProceduralFillColor(1, CPlan::START_LINE, 100, 100);
	EXPECT_NEAR(Start.r, 0x2F / 255.0f, 0.0001f);
	EXPECT_NEAR(Start.g, 0x9E / 255.0f, 0.0001f);
	EXPECT_NEAR(Start.b, 0x63 / 255.0f, 0.0001f);
	EXPECT_NEAR(Start.a, 0.20f, 0.0001f);
}

TEST(QmEntityProcedural, SolidStartAndFinishMosaicsUseTwoByTwoReferenceContrast)
{
	const ColorRGBA Base(0.4f, 0.6f, 0.8f, 0.5f);
	EXPECT_EQ(QmEntityMosaicCells(QM_ENTITY_STYLE_SOLID), 2);

	const auto StartBright = QmEntityMosaicCellColor(QM_ENTITY_STYLE_SOLID, true, Base, 0, 0);
	const auto StartMuted = QmEntityMosaicCellColor(QM_ENTITY_STYLE_SOLID, true, Base, 0, 1);
	const auto FinishMuted = QmEntityMosaicCellColor(QM_ENTITY_STYLE_SOLID, false, Base, 0, 1);
	EXPECT_NEAR(StartBright.a, Base.a, 0.0001f);
	EXPECT_NEAR(StartMuted.a, Base.a * (0.16f / 0.55f), 0.0001f);
	EXPECT_NEAR(FinishMuted.a, Base.a * (0.16f / 0.48f), 0.0001f);
}

TEST(QmEntityProcedural, EnamelMosaicUsesFourQuadrantsWithCheckerDetails)
{
	const ColorRGBA Base(0.5f, 0.5f, 0.5f, 0.75f);
	EXPECT_EQ(QmEntityMosaicCells(QM_ENTITY_STYLE_ENAMEL), 4);

	const auto Light = QmEntityMosaicCellColor(QM_ENTITY_STYLE_ENAMEL, true, Base, 0, 0);
	const auto LightCheck = QmEntityMosaicCellColor(QM_ENTITY_STYLE_ENAMEL, true, Base, 0, 1);
	const auto Dark = QmEntityMosaicCellColor(QM_ENTITY_STYLE_ENAMEL, true, Base, 0, 2);
	EXPECT_NEAR(Light.a, Base.a, 0.0001f);
	EXPECT_NEAR(LightCheck.a, Base.a, 0.0001f);
	EXPECT_NE(Light.r, LightCheck.r);
	EXPECT_NE(Light.r, Dark.r);
	EXPECT_NEAR(Dark.a, Base.a, 0.0001f);
}

TEST(QmEntityProcedural, BorderPulseHasBoundedLowFrequencyBrightness)
{
	EXPECT_NEAR(QmEntityPulseBrightness(0.0f), 0.68f, 0.0001f);
	EXPECT_NEAR(QmEntityPulseBrightness(0.8f), 1.0f, 0.0001f);
	EXPECT_NEAR(QmEntityPulseBrightness(2.4f), 0.36f, 0.0001f);
	EXPECT_NEAR(QmEntityPulseBrightness(3.2f), 0.68f, 0.0001f);
	EXPECT_EQ(QmEntityPulseBrightness(std::numeric_limits<float>::infinity()), 1.0f);
}

TEST(QmEntityProcedural, BorderEffectsResolveIndependentlyForEveryRenderedTileType)
{
	const std::array<int, QM_ENTITY_EFFECT_TARGET_COUNT> aEffects = {
		QM_ENTITY_EFFECT_GLOW,
		QM_ENTITY_EFFECT_PULSE,
		QM_ENTITY_EFFECT_OFF,
		QM_ENTITY_EFFECT_GLOW,
		QM_ENTITY_EFFECT_PULSE,
		QM_ENTITY_EFFECT_OFF,
		QM_ENTITY_EFFECT_GLOW,
		QM_ENTITY_EFFECT_PULSE,
		QM_ENTITY_EFFECT_OFF,
		QM_ENTITY_EFFECT_GLOW,
		QM_ENTITY_EFFECT_PULSE,
	};
	const int aTypes[] = {
		QM_ENTITY_GRID_WALL_SOLID,
		QM_ENTITY_GRID_WALL_NOHOOK,
		CPlan::DEATH + 1,
		CPlan::FREEZE + 1,
		CPlan::DEEP_FREEZE + 1,
		CPlan::UNFREEZE + 1,
		CPlan::DEEP_UNFREEZE + 1,
		CPlan::START_LINE + 1,
		CPlan::FINISH + 1,
		QM_ENTITY_SURFACE_TELE_ENTRANCE,
		TILE_TELEOUT,
	};

	ASSERT_EQ(std::size(aTypes), std::size(aEffects));
	for(size_t Index = 0; Index < std::size(aTypes); ++Index)
	{
		EXPECT_EQ(QmEntityEffectTargetForType(aTypes[Index]), static_cast<int>(Index));
		EXPECT_EQ(QmEntityEffectForType(aTypes[Index], aEffects), aEffects[Index]);
	}
	EXPECT_EQ(QmEntityEffectForType(TILE_AIR, aEffects), QM_ENTITY_EFFECT_OFF);
}

TEST(QmEntityProcedural, RoundedCornersOnlyApplyToRegionOuterCorners)
{
	EXPECT_EQ(QmEntityRoundedCornerMask(0), QM_ENTITY_CORNER_TOP_LEFT | QM_ENTITY_CORNER_TOP_RIGHT | QM_ENTITY_CORNER_BOTTOM_RIGHT | QM_ENTITY_CORNER_BOTTOM_LEFT);
	EXPECT_EQ(QmEntityRoundedCornerMask(QM_ENTITY_NEIGHBOR_LEFT), QM_ENTITY_CORNER_TOP_RIGHT | QM_ENTITY_CORNER_BOTTOM_RIGHT);
	EXPECT_EQ(QmEntityRoundedCornerMask(QM_ENTITY_NEIGHBOR_RIGHT), QM_ENTITY_CORNER_TOP_LEFT | QM_ENTITY_CORNER_BOTTOM_LEFT);
	EXPECT_EQ(QmEntityRoundedCornerMask(QM_ENTITY_NEIGHBOR_TOP), QM_ENTITY_CORNER_BOTTOM_LEFT | QM_ENTITY_CORNER_BOTTOM_RIGHT);
	EXPECT_EQ(QmEntityRoundedCornerMask(QM_ENTITY_NEIGHBOR_BOTTOM), QM_ENTITY_CORNER_TOP_LEFT | QM_ENTITY_CORNER_TOP_RIGHT);
	EXPECT_EQ(QmEntityRoundedCornerMask(QM_ENTITY_NEIGHBOR_LEFT | QM_ENTITY_NEIGHBOR_TOP), QM_ENTITY_CORNER_BOTTOM_RIGHT);
	EXPECT_EQ(QmEntityRoundedCornerMask(QM_ENTITY_NEIGHBOR_LEFT | QM_ENTITY_NEIGHBOR_RIGHT), 0);
}

TEST(QmEntityProcedural, ConcaveFilletNeedsExactlyOneEmptyCornerQuadrant)
{
	auto Grid = [](bool NW, bool NE, bool SE, bool SW) {
		return [=](int X, int Y) {
			if(X == 0 && Y == 0)
				return NW;
			if(X == 1 && Y == 0)
				return NE;
			if(X == 1 && Y == 1)
				return SE;
			if(X == 0 && Y == 1)
				return SW;
			return false;
		};
	};
	EXPECT_EQ(QmEntityConcaveEmptyQuadrant(1, 1, Grid(false, true, true, true)), QM_ENTITY_CORNER_TOP_LEFT);
	EXPECT_EQ(QmEntityConcaveEmptyQuadrant(1, 1, Grid(true, false, true, true)), QM_ENTITY_CORNER_TOP_RIGHT);
	EXPECT_EQ(QmEntityConcaveEmptyQuadrant(1, 1, Grid(true, true, false, true)), QM_ENTITY_CORNER_BOTTOM_RIGHT);
	EXPECT_EQ(QmEntityConcaveEmptyQuadrant(1, 1, Grid(true, true, true, false)), QM_ENTITY_CORNER_BOTTOM_LEFT);
	EXPECT_EQ(QmEntityConcaveEmptyQuadrant(1, 1, Grid(true, true, true, true)), 0u);
	EXPECT_EQ(QmEntityConcaveEmptyQuadrant(1, 1, Grid(false, false, true, true)), 0u);
	EXPECT_EQ(QmEntityConcaveEmptyQuadrant(1, 1, Grid(false, false, false, true)), 0u);
}

TEST(QmEntityProcedural, MotionLevelAndDeathDistanceControlBrightness)
{
	const auto Still = QmResolveEntityMotion(1, 0, CPlan::FREEZE, 1.0f, 0.0f);
	EXPECT_EQ(Still.m_Brightness, 1.0f);
	EXPECT_EQ(Still.m_ScrollX, 0.0f);

	const auto Standard = QmResolveEntityMotion(1, 1, CPlan::FREEZE, 1.0f, 0.0f);
	const auto Enhanced = QmResolveEntityMotion(1, 2, CPlan::FREEZE, 1.0f, 0.0f);
	EXPECT_GT(Enhanced.m_ScrollX, Standard.m_ScrollX);

	const auto Enamel = QmResolveEntityMotion(QM_ENTITY_STYLE_ENAMEL, 2, CPlan::FREEZE, 1.0f, 0.0f);
	EXPECT_FLOAT_EQ(Enamel.m_Brightness, Enhanced.m_Brightness);
	const auto Skin = QmResolveEntityMotion(QM_ENTITY_STYLE_SKIN, 2, CPlan::FREEZE, 1.0f, 0.0f);
	EXPECT_FLOAT_EQ(Skin.m_Brightness, 1.0f);

	const auto FarDeath = QmResolveEntityMotion(1, 1, CPlan::DEATH, 0.4f, 10.0f);
	const auto NearDeath = QmResolveEntityMotion(1, 1, CPlan::DEATH, 0.4f, 0.0f);
	EXPECT_GT(std::abs(NearDeath.m_Brightness - 1.0f), std::abs(FarDeath.m_Brightness - 1.0f));
}

TEST(QmEntityProcedural, MaterialUvKeepsWorldSpaceContinuousAcrossRepeatBoundary)
{
	SQmEntityMaterial Material;
	Material.m_Period = 256.0f;
	Material.m_Phase = vec2(0.0f, 0.0f);
	const vec2 Before = QmEntityMaterialUV(vec2(255.0f, 0.0f), Material);
	const vec2 After = QmEntityMaterialUV(vec2(257.0f, 0.0f), Material);
	// 跨周期时 UV 只能随世界坐标继续前进，不能跳回 0；跳回会把四边形的
	// 一整段插值拉成斜向条纹。
	EXPECT_NEAR(After.x - Before.x, 2.0f / Material.m_Period, 1.0e-5f);
	EXPECT_EQ(After.y, Before.y);
}

TEST(QmEntityProcedural, MaterialVariantsDifferentiateFreezeAndUnfreeze)
{
	const SQmEntityMotion Motion;
	const auto Freeze = QmEntityMaterialForCategory(true, CPlan::FREEZE, Motion);
	const auto Unfreeze = QmEntityMaterialForCategory(true, CPlan::UNFREEZE, Motion);
	const auto DeepFreeze = QmEntityMaterialForCategory(true, CPlan::DEEP_FREEZE, Motion);
	const auto Light = QmEntityMaterialForCategory(false, CPlan::FREEZE, Motion);

	EXPECT_TRUE(Freeze.m_Textured);
	EXPECT_FALSE(Light.m_Textured);
	EXPECT_FLOAT_EQ(Freeze.m_Scale.x, 1.0f);
	EXPECT_FLOAT_EQ(Freeze.m_Scale.y, 1.0f);
	EXPECT_GT(Unfreeze.m_Scale.y, Unfreeze.m_Scale.x);
	EXPECT_NE(DeepFreeze.m_Rotation, 0.0f);
	for(const auto &Material : {Freeze, Unfreeze, DeepFreeze})
	{
		EXPECT_GE(Material.m_Phase.x, 0.0f);
		EXPECT_LT(Material.m_Phase.x, 1.0f);
		EXPECT_GE(Material.m_Phase.y, 0.0f);
		EXPECT_LT(Material.m_Phase.y, 1.0f);
	}
}

TEST(QmEntityOverlayBuildPlan, CheckpointStateFollowsCurrentNumber)
{
	using EState = EQmEntityCheckpointState;
	EXPECT_EQ(QmEntityCheckpointState(0, 5), EState::UNKNOWN);
	EXPECT_EQ(QmEntityCheckpointState(5, 0), EState::UNKNOWN);
	EXPECT_EQ(QmEntityCheckpointState(3, 5), EState::PASSED);
	EXPECT_EQ(QmEntityCheckpointState(5, 5), EState::PASSED);
	EXPECT_EQ(QmEntityCheckpointState(6, 5), EState::NEXT);
	EXPECT_EQ(QmEntityCheckpointState(9, 5), EState::FUTURE);
}

TEST(QmEntityOverlayBuildPlan, CheckpointTintKeepsSemanticAlpha)
{
	const ColorRGBA Base(1.0f, 1.0f, 1.0f, 0.4f);
	const ColorRGBA Next = QmEntityCheckpointTint(EQmEntityCheckpointState::NEXT, Base);
	const ColorRGBA Passed = QmEntityCheckpointTint(EQmEntityCheckpointState::PASSED, Base, 1.0f);
	const ColorRGBA Transition = QmEntityCheckpointTint(EQmEntityCheckpointState::PASSED, Base, 0.0f);
	EXPECT_FLOAT_EQ(Next.a, Base.a);
	EXPECT_LT(Passed.a, Base.a);
	EXPECT_GT(Passed.g, Passed.r);
	// 刚触发时仍是金色，400ms 内才转绿。
	EXPECT_GT(Transition.r, Transition.g);
}

TEST(QmEntityOverlayBuildPlan, MapColorMixPreservesPaletteAlphaAndSemanticBrightness)
{
	const ColorRGBA Palette(0.84f, 0.27f, 0.27f, 0.23f);
	const ColorRGBA Map(0.0f, 1.0f, 0.0f, 1.0f);
	EXPECT_EQ(QmMixEntityMapColor(Palette, Map, 0).r, Palette.r);
	const ColorRGBA Mixed = QmMixEntityMapColor(Palette, Map, 100);
	EXPECT_FLOAT_EQ(Mixed.a, Palette.a);
	EXPECT_LT(Mixed.r, 0.2f);
	EXPECT_GT(Mixed.g, 0.3f);
	EXPECT_LT(Mixed.g, 0.8f);
	// 无效地图色必须原样回退。
	const ColorRGBA Missing = QmMixEntityMapColor(Palette, ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f), 100);
	EXPECT_EQ(Missing.r, Palette.r);
}

TEST(QmEntityProcedural, PackedCellBitsRoundTrip)
{
	const unsigned Packed = QmEntityPackCellBits(5, (int)CPlan::FINISH, true, true, 100);
	EXPECT_EQ(Packed & 0xFu, 5u);
	EXPECT_EQ((Packed >> 4) & 0x7u, (unsigned)CPlan::FINISH);
	EXPECT_NE(Packed & (1u << 7), 0u);
	EXPECT_NE(Packed & (1u << 8), 0u);
	EXPECT_EQ((Packed >> 9) & 0x7Fu, 100u);
}

TEST(QmEntityProcedural, WallGridTypesStayOutsideEntityCategories)
{
	// 墙体复用同一张类型网格，但类型编号必须落在实体分类之外。
	EXPECT_FALSE(QmEntityGridIsWallType(0));
	EXPECT_FALSE(QmEntityGridIsWallType((int)CPlan::FREEZE + 1));
	EXPECT_TRUE(QmEntityGridIsWallType(QM_ENTITY_GRID_WALL_SOLID));
	EXPECT_TRUE(QmEntityGridIsWallType(QM_ENTITY_GRID_WALL_NOHOOK));
	EXPECT_EQ(QmEntityWallCategory(QM_ENTITY_GRID_WALL_SOLID), 0);
	EXPECT_EQ(QmEntityWallCategory(QM_ENTITY_GRID_WALL_NOHOOK), 1);
	// 墙体色板只有两项，任意其它类型都必须落到可钩色而不是越界。
	EXPECT_EQ(QmEntityWallCategory((int)CPlan::FINISH + 1), 0);
}

TEST(QmEntityProcedural, RectangularStripsKeepTheirPerimeterInFreeformSubmission)
{
	const std::array<vec2, 4> aPerimeter = {vec2(0, 0), vec2(32, 0), vec2(32, 3), vec2(0, 3)};
	const auto aFreeform = QmEntityFreeformOrder(aPerimeter);
	EXPECT_EQ(aFreeform[0], vec2(0, 0));
	EXPECT_EQ(aFreeform[1], vec2(32, 0));
	EXPECT_EQ(aFreeform[2], vec2(0, 3));
	EXPECT_EQ(aFreeform[3], vec2(32, 3));
}

TEST(QmEntityProcedural, BatchBoundaryExcludesSharedEdges)
{
	EXPECT_EQ(QmEntityBatchBoundaryMask(QM_ENTITY_NEIGHBOR_LEFT | QM_ENTITY_NEIGHBOR_RIGHT), QM_ENTITY_NEIGHBOR_TOP | QM_ENTITY_NEIGHBOR_BOTTOM);
	EXPECT_EQ(QmEntityBatchBoundaryMask(15), 0u);
}

TEST(QmEntityProcedural, SevenSegmentDigitsCoverEverySegment)
{
	EXPECT_EQ(QmEntitySevenSegmentMask(0), 0x3Fu);
	EXPECT_EQ(QmEntitySevenSegmentMask(8), 0x7Fu);
	EXPECT_EQ(QmEntitySevenSegmentMask(-1), 0u);
	EXPECT_EQ(QmEntitySevenSegmentMask(10), 0u);
	for(int Digit = 0; Digit <= 9; ++Digit)
		EXPECT_NE(QmEntitySevenSegmentMask(Digit), 0u);
}

TEST(QmEntityProcedural, ArcSegmentsScaleWithPixelRadiusAndRejectInvalidInputs)
{
	EXPECT_EQ(QmEntityArcSegments(std::numeric_limits<float>::quiet_NaN()), 1);
	EXPECT_EQ(QmEntityArcSegments(-1.0f), 1);
	EXPECT_EQ(QmEntityArcSegments(0.0f), 1);
	EXPECT_EQ(QmEntityArcSegments(std::numeric_limits<float>::infinity()), 16);
	EXPECT_EQ(QmEntityArcSegments(2.0f), 4);

	int Previous = 0;
	for(const float Radius : {0.25f, 1.0f, 4.0f, 16.0f, 64.0f, 1000000.0f})
	{
		const int Segments = QmEntityArcSegments(Radius);
		EXPECT_GE(Segments, Previous);
		EXPECT_GE(Segments, 1);
		EXPECT_LE(Segments, 16);
		EXPECT_EQ(16 % Segments, 0);
		Previous = Segments;
	}
}
TEST(QmEntityOverlayBuildPlan, RoundedMaterialSeamPreservesTheSharedOutsideContour)
{
	const int Freeze = CQmEntityOverlayBuildPlan::FREEZE + 1;
	const int Unfreeze = CQmEntityOverlayBuildPlan::UNFREEZE + 1;
	constexpr int Wall = QM_ENTITY_GRID_WALL_SOLID;
	const auto CheckEnclosed = [&](int Material, int Surround) {
		std::array<unsigned, 9> aTopology;
		QmBuildEntitySurfaceTopology(3, 3, aTopology, [&](int X, int Y) {
			return X == 1 && Y == 1 ? Material : Surround;
		});
		return SQmEntityCellTopology{aTopology[4]};
	};
	for(const auto Topology : {CheckEnclosed(Wall, Freeze), CheckEnclosed(Unfreeze, Freeze)})
	{
		EXPECT_EQ(Topology.Neighbors(), QM_ENTITY_INTERIOR_NEIGHBORS);
		EXPECT_EQ(Topology.OwnedFillets(), 0u);
		for(int Corner = 0; Corner < 4; ++Corner)
			EXPECT_EQ(Topology.SeamMaterial(Corner), Freeze);
	}
}

TEST(QmEntityOverlayBuildPlan, MaterialTransitionAlongStraightOutsideEdgeHasNoSeam)
{
	const int Freeze = CQmEntityOverlayBuildPlan::FREEZE + 1;
	constexpr int Wall = QM_ENTITY_GRID_WALL_SOLID;
	for(const auto Outside : {ivec2(0, -1), ivec2(1, 0), ivec2(0, 1), ivec2(-1, 0)})
	{
		const ivec2 Interface(-Outside.y, Outside.x);
		std::array<unsigned, 25> aTopology;
		QmBuildEntitySurfaceTopology(5, 5, aTopology, [&](int X, int Y) {
			if((X - 2) * Outside.x + (Y - 2) * Outside.y > 0)
				return 0;
			return (X - 2) * Interface.x + (Y - 2) * Interface.y > 0 ? Freeze : Wall;
		});
		const SQmEntityCellTopology WallTopology{aTopology[12]};
		const SQmEntityCellTopology FreezeTopology{aTopology[12 + Interface.y * 5 + Interface.x]};
		for(const auto Topology : {WallTopology, FreezeTopology})
		{
			EXPECT_EQ(Topology.MaterialSeams(), 0u) << Outside.x << ", " << Outside.y;
			EXPECT_EQ(QmEntityRoundedCornerMask(Topology.Neighbors()), 0u);
		}
	}
}

TEST(QmEntityOverlayBuildPlan, ThreeMaterialJunctionDoesNotRoundOneSideOfTheSharedEdge)
{
	const int Unfreeze = CQmEntityOverlayBuildPlan::UNFREEZE + 1;
	constexpr int Solid = QM_ENTITY_GRID_WALL_SOLID;
	constexpr int NoHook = QM_ENTITY_GRID_WALL_NOHOOK;
	const int aaMaterials[2][2] = {{Solid, Solid}, {NoHook, Unfreeze}};
	std::array<unsigned, 4> aTopology;
	QmBuildEntitySurfaceTopology(2, 2, aTopology, [&](int X, int Y) { return aaMaterials[Y][X]; });
	const SQmEntityCellTopology Wall{aTopology[2]};
	const SQmEntityCellTopology Other{aTopology[3]};
	EXPECT_EQ(Wall.SeamMaterial(1), 0);
	EXPECT_EQ(Other.SeamMaterial(0), 0);
	EXPECT_EQ(QmEntityRoundedCornerMask(Wall.Neighbors()) & QM_ENTITY_CORNER_TOP_RIGHT, 0u);
	EXPECT_EQ(QmEntityRoundedCornerMask(Other.Neighbors()) & QM_ENTITY_CORNER_TOP_LEFT, 0u);
	EXPECT_NE(QmEntityRoundedCornerMask(Other.Neighbors()) & QM_ENTITY_CORNER_BOTTOM_RIGHT, 0u);
}

TEST(QmEntityOverlayBuildPlan, SharedGridVertexAssignsOneFilletForEveryEmptyQuadrant)
{
	constexpr int s_aCorners[] = {2, 3, 1, 0};
	for(int Empty = 0; Empty < 4; ++Empty)
	{
		std::array<unsigned, 4> aTopology;
		QmBuildEntitySurfaceTopology(2, 2, aTopology, [&](int X, int Y) {
			return Y * 2 + X == Empty ? 0 : QM_ENTITY_GRID_WALL_SOLID;
		});
		for(int Cell = 0; Cell < 4; ++Cell)
		{
			const SQmEntityCellTopology Topology{aTopology[Cell]};
			const unsigned Corner = 1u << s_aCorners[Cell];
			EXPECT_EQ(Topology.ConcaveCorners(), Cell == Empty ? 0u : Corner);
			EXPECT_EQ(Topology.OwnedFillets(), Cell == 3 - Empty ? Corner : 0u);
		}
	}
}

TEST(QmEntityOverlayBuildPlan, WaterWallJunctionAssignsCurvesToTheCorrectMaterial)
{
	constexpr int aCorners[] = {2, 3, 1, 0};
	const int Water = CQmEntityOverlayBuildPlan::FREEZE + 1;
	for(int Empty = 0; Empty < 4; ++Empty)
	{
		for(int WaterCell = 0; WaterCell < 4; ++WaterCell)
		{
			if(WaterCell == Empty)
				continue;
			for(const bool WaterVisible : {true, false})
			{
				SCOPED_TRACE(Empty);
				SCOPED_TRACE(WaterCell);
				SCOPED_TRACE(WaterVisible);
				std::array<unsigned, 4> aTopology;
				QmBuildEntitySurfaceTopology(2, 2, aTopology, [&](int X, int Y) -> int {
					const int Cell = Y * 2 + X;
					if(Cell == Empty)
						return 0;
					if(Cell == WaterCell)
						return WaterVisible ? Water : 0;
					return QM_ENTITY_GRID_WALL_NOHOOK;
				});
				for(int Cell = 0; Cell < 4; ++Cell)
				{
					const SQmEntityCellTopology Topology{aTopology[Cell]};
					const unsigned Corner = 1u << aCorners[Cell];
					const bool DiagonalWalls = WaterCell == 3 - Empty;
					const bool OwnsFillet = WaterVisible && Cell == 3 - Empty;
					EXPECT_EQ(Topology.ConcaveCorners() & Corner, WaterVisible && Cell != Empty ? Corner : 0u);
					EXPECT_EQ(Topology.OwnedFillets() & Corner, OwnsFillet ? Corner : 0u);
					EXPECT_EQ(Topology.CellSeams() & (15u << (4 * aCorners[Cell])), 0u);
					const int FilletMaterial = DiagonalWalls ? static_cast<int>(QM_ENTITY_GRID_WALL_NOHOOK) : Water;
					EXPECT_EQ(Topology.SeamMaterial(aCorners[Cell]), OwnsFillet ? FilletMaterial : 0);
					if(Cell != Empty && (WaterVisible || Cell != WaterCell))
					{
						const bool ExposedWallCorner = !WaterVisible && WaterCell == 3 - Empty;
						EXPECT_EQ(QmEntityRoundedCornerMask(Topology.Neighbors()) & Corner, ExposedWallCorner ? Corner : 0u);
					}
				}
			}
		}
	}
}

TEST(QmEntityOverlayBuildPlan, SurfaceVertexSolverAssignsDiagonalWallFilletToTheWaterCell)
{
	const int Water = CQmEntityOverlayBuildPlan::FREEZE + 1;
	const auto Vertex = QmResolveEntitySurfaceVertex({0, QM_ENTITY_GRID_WALL_SOLID, Water, QM_ENTITY_GRID_WALL_NOHOOK});
	EXPECT_EQ(Vertex.m_aOwnedFillets[2], QM_ENTITY_CORNER_TOP_LEFT);
	EXPECT_EQ(Vertex.m_aaSeamMaterials[2][0], QM_ENTITY_GRID_WALL_NOHOOK);
	EXPECT_EQ(Vertex.m_aOwnedFillets[1], 0u);
	EXPECT_EQ(Vertex.m_aOwnedFillets[3], 0u);
}

TEST(QmEntityOverlayBuildPlan, VisibleTeleEntranceKeepsSharedWallCornersSquare)
{
	constexpr int aCorners[] = {2, 3, 1, 0};
	for(int Wall = 0; Wall < 4; ++Wall)
	{
		for(const int Adjacent : {Wall ^ 1, Wall ^ 2})
		{
			for(const bool TeleVisible : {false, true})
			{
				SCOPED_TRACE(Wall);
				SCOPED_TRACE(Adjacent);
				SCOPED_TRACE(TeleVisible);
				const auto Material = [&](int X, int Y) -> int {
					if(X < 0 || Y < 0 || X >= 2 || Y >= 2)
						return 0;
					const int Index = Y * 2 + X;
					if(Index == Wall)
						return QM_ENTITY_GRID_WALL_NOHOOK;
					return Index == Adjacent && QmEntityVisibleTeleEntrance(TILE_TELEINEVIL, TeleVisible, false) ? QM_ENTITY_SURFACE_TELE_ENTRANCE : 0;
				};
				std::array<unsigned, 4> aTopology;
				QmBuildEntitySurfaceTopology(2, 2, aTopology, Material);
				const SQmEntityCellTopology WallTopology{aTopology[Wall]};
				const unsigned WallCorner = 1u << aCorners[Wall];
				EXPECT_EQ(QmEntityRoundedCornerMask(WallTopology.Neighbors()) & WallCorner, TeleVisible ? 0u : WallCorner);
				const unsigned TeleNeighbors = QmEntityCardinalNeighbors(Adjacent % 2, Adjacent / 2, Material);
				EXPECT_EQ(QmEntityRoundedCornerMask(TeleNeighbors) & (1u << aCorners[Adjacent]), 0u);
			}
		}
	}
}

TEST(QmEntityOverlayBuildPlan, TeleExitDoesNotOccupyAFullSurfaceTile)
{
	EXPECT_FALSE(QmEntityVisibleTeleEntrance(TILE_TELEOUT, true, true));
	EXPECT_FALSE(QmEntityVisibleTeleEntrance(TILE_TELECHECKOUT, true, true));
	EXPECT_FALSE(QmEntityVisibleTeleEntrance(TILE_TELECHECKIN, true, false));
	EXPECT_TRUE(QmEntityVisibleTeleEntrance(TILE_TELECHECKIN, false, true));
}

TEST(QmEntityOverlayBuildPlan, DiagonalContactLeavesBothOutsideCornersRound)
{
	for(int Diagonal = 0; Diagonal < 2; ++Diagonal)
	{
		std::array<unsigned, 4> aTopology;
		QmBuildEntitySurfaceTopology(2, 2, aTopology, [&](int X, int Y) {
			return (X ^ Y) == Diagonal ? QM_ENTITY_GRID_WALL_NOHOOK : 0;
		});
		for(const unsigned Bits : aTopology)
			EXPECT_EQ(Bits, 0u);
	}
}

TEST(QmEntityOverlayBuildPlan, MapEdgeModeControlsOutermostSurfaceContour)
{
	std::array<unsigned, 1> aFiniteTopology;
	std::array<unsigned, 1> aExtendedTopology;
	const auto Sample = [=](int X, int Y) {
		EXPECT_EQ(X, 0);
		EXPECT_EQ(Y, 0);
		return QM_ENTITY_GRID_WALL_SOLID;
	};

	QmBuildEntitySurfaceTopology(1, 1, aFiniteTopology, Sample, false);
	QmBuildEntitySurfaceTopology(1, 1, aExtendedTopology, Sample, true);

	const SQmEntityCellTopology Finite{aFiniteTopology[0]};
	const SQmEntityCellTopology Extended{aExtendedTopology[0]};
	EXPECT_EQ(Finite.Neighbors(), 0u);
	EXPECT_EQ(Extended.Neighbors(), QM_ENTITY_INTERIOR_NEIGHBORS);
	EXPECT_EQ(Extended.OwnedFillets(), 0u);
	EXPECT_EQ(Extended.MaterialSeams(), 0u);
}

TEST(QmEntityOverlayBuildPlan, MapEdgeExtensionCoversVisibleOutsideStripsAndCorners)
{
	constexpr int Width = 2;
	constexpr int Height = 2;
	const int aaMaterials[Height][Width] = {
		{QM_ENTITY_GRID_WALL_SOLID, QM_ENTITY_GRID_WALL_NOHOOK},
		{QM_ENTITY_GRID_WALL_NOHOOK, QM_ENTITY_GRID_WALL_SOLID},
	};
	std::vector<SQmEntityMapEdgeExtension> vExtensions;
	QmForEachEntityMapEdgeExtension(Width, Height, -1, -1, 3, 3, [&](int X, int Y) {
		EXPECT_GE(X, 0);
		EXPECT_LT(X, Width);
		EXPECT_GE(Y, 0);
		EXPECT_LT(Y, Height);
		return aaMaterials[Y][X]; }, [&](const SQmEntityMapEdgeExtension &Extension) { vExtensions.push_back(Extension); });

	ASSERT_EQ(vExtensions.size(), 12u);
	const auto Covers = [&](int X, int Y, int ExpectedMaterial) {
		const auto Count = std::count_if(vExtensions.begin(), vExtensions.end(), [&](const SQmEntityMapEdgeExtension &Extension) {
			return X >= Extension.m_X && X < Extension.m_X + Extension.m_Width &&
			       Y >= Extension.m_Y && Y < Extension.m_Y + Extension.m_Height;
		});
		ASSERT_EQ(Count, 1) << X << ", " << Y;
		const auto Extension = std::find_if(vExtensions.begin(), vExtensions.end(), [&](const SQmEntityMapEdgeExtension &Candidate) {
			return X >= Candidate.m_X && X < Candidate.m_X + Candidate.m_Width &&
			       Y >= Candidate.m_Y && Y < Candidate.m_Y + Candidate.m_Height;
		});
		EXPECT_EQ(Extension->m_Material, ExpectedMaterial) << X << ", " << Y;
	};
	for(int X = -1; X < 3; ++X)
	{
		Covers(X, -1, X <= 0 ? QM_ENTITY_GRID_WALL_SOLID : QM_ENTITY_GRID_WALL_NOHOOK);
		Covers(X, 2, X <= 0 ? QM_ENTITY_GRID_WALL_NOHOOK : QM_ENTITY_GRID_WALL_SOLID);
	}
	for(int Y = 0; Y < Height; ++Y)
	{
		Covers(-1, Y, Y == 0 ? QM_ENTITY_GRID_WALL_SOLID : QM_ENTITY_GRID_WALL_NOHOOK);
		Covers(2, Y, Y == 0 ? QM_ENTITY_GRID_WALL_NOHOOK : QM_ENTITY_GRID_WALL_SOLID);
	}
}

TEST(QmEntityOverlayBuildPlan, MapEdgeExtensionHandlesViewportEntirelyOutsideMap)
{
	std::vector<SQmEntityMapEdgeExtension> vExtensions;
	QmForEachEntityMapEdgeExtension(2, 2, -3, -2, 0, -1, [](int X, int Y) {
		EXPECT_EQ(X, 0);
		EXPECT_EQ(Y, 0);
		return QM_ENTITY_GRID_WALL_SOLID; }, [&](const SQmEntityMapEdgeExtension &Extension) { vExtensions.push_back(Extension); });

	ASSERT_EQ(vExtensions.size(), 1u);
	EXPECT_EQ(vExtensions[0].m_X, -3);
	EXPECT_EQ(vExtensions[0].m_Y, -2);
	EXPECT_EQ(vExtensions[0].m_Width, 3);
	EXPECT_EQ(vExtensions[0].m_Height, 1);
	EXPECT_EQ(vExtensions[0].m_Material, QM_ENTITY_GRID_WALL_SOLID);
}
