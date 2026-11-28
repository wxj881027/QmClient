#include <game/map/qm_entity_overlay_build_plan.h>
#include <game/map/qm_entity_procedural.h>

#include <gtest/gtest.h>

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

TEST(QmEntityOverlayBuildPlan, ProceduralFillReplacesEverySupportedCategory)
{
	for(const int Style : {0, 1, 2})
	{
		EXPECT_EQ(QmEntityProceduralFillReplacesCategory(Style, CPlan::DEATH), Style != 0);
		EXPECT_EQ(QmEntityProceduralFillReplacesCategory(Style, CPlan::FREEZE), Style != 0);
		EXPECT_EQ(QmEntityProceduralFillReplacesCategory(Style, CPlan::UNFREEZE), Style != 0);
		EXPECT_EQ(QmEntityProceduralFillReplacesCategory(Style, CPlan::DEEP_FREEZE), Style != 0);
		EXPECT_EQ(QmEntityProceduralFillReplacesCategory(Style, CPlan::DEEP_UNFREEZE), Style != 0);
		EXPECT_EQ(QmEntityProceduralFillReplacesCategory(Style, CPlan::START), Style != 0);
		EXPECT_EQ(QmEntityProceduralFillReplacesCategory(Style, CPlan::FINISH), Style != 0);
	}
	EXPECT_TRUE(QmEntityProceduralFillReplacesCategory(99, CPlan::FREEZE));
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
	EXPECT_EQ(ScheduledCategories(Plan), (std::vector<CPlan::ECategory>{CPlan::START, CPlan::FINISH}));

	const auto Start = QmEntityProceduralFillColor(1, CPlan::START, 100, 100);
	EXPECT_NEAR(Start.r, 0x2F / 255.0f, 0.0001f);
	EXPECT_NEAR(Start.g, 0x9E / 255.0f, 0.0001f);
	EXPECT_NEAR(Start.b, 0x63 / 255.0f, 0.0001f);
	EXPECT_NEAR(Start.a, 0.20f, 0.0001f);
}

TEST(QmEntityProcedural, RoundedCornersOnlyApplyToRegionOuterCorners)
{
	EXPECT_EQ(QmEntityRoundedCornerMask(0), QM_ENTITY_CORNER_TOP_LEFT | QM_ENTITY_CORNER_TOP_RIGHT | QM_ENTITY_CORNER_BOTTOM_RIGHT | QM_ENTITY_CORNER_BOTTOM_LEFT);
	EXPECT_EQ(QmEntityRoundedCornerMask(QM_ENTITY_NEIGHBOR_LEFT), 0);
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

	// 轻量样式只保留底色和描边，纹理与动效都必须关闭。
	const auto Light = QmResolveEntityMotion(2, 2, CPlan::FREEZE, 1.0f, 0.0f);
	EXPECT_EQ(Light.m_Brightness, 1.0f);
	EXPECT_EQ(Light.m_ScrollX, 0.0f);
	EXPECT_EQ(Light.m_ScrollY, 0.0f);

	const auto FarDeath = QmResolveEntityMotion(1, 1, CPlan::DEATH, 0.4f, 10.0f);
	const auto NearDeath = QmResolveEntityMotion(1, 1, CPlan::DEATH, 0.4f, 0.0f);
	EXPECT_GT(std::abs(NearDeath.m_Brightness - 1.0f), std::abs(FarDeath.m_Brightness - 1.0f));

	const auto FreezePulse = QmResolveEntityMotion(1, 2, CPlan::FREEZE, 1.0f, 0.0f);
	EXPECT_EQ(QmEntityFillBrightness(CPlan::FREEZE, FreezePulse), FreezePulse.m_Brightness);
	EXPECT_EQ(QmEntityFillBrightness(CPlan::DEATH, NearDeath), 1.0f);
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

TEST(QmEntityProcedural, SevenSegmentDigitsCoverEverySegment)
{
	EXPECT_EQ(QmEntitySevenSegmentMask(0), 0x3Fu);
	EXPECT_EQ(QmEntitySevenSegmentMask(8), 0x7Fu);
	EXPECT_EQ(QmEntitySevenSegmentMask(-1), 0u);
	EXPECT_EQ(QmEntitySevenSegmentMask(10), 0u);
	for(int Digit = 0; Digit <= 9; ++Digit)
		EXPECT_NE(QmEntitySevenSegmentMask(Digit), 0u);
}
