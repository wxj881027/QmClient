#include <game/collision.h>
#include <game/layers.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>
#include <test/support/prediction_collision_map.h>

#include <array>
#include <limits>
#include <type_traits>
#include <utility>
#include <vector>

namespace
{
	class CollisionSampling : public ::testing::Test
	{
	protected:
		CPredictionCollisionMap m_Map;
		CLayers m_Layers;
		CCollision m_Collision;

		void Initialize()
		{
			m_Layers.Init(&m_Map, false);
			m_Collision.Init(&m_Layers);
			ASSERT_EQ(m_Collision.GetWidth(), 16);
			ASSERT_EQ(m_Collision.GetHeight(), 16);
		}
	};

	// 仅替换已解码地图的第二层存储，采样和图块解释由真实碰撞对象完成。
	template<typename TTile>
	class CExtraLayerMap : public CPredictionCollisionMap
	{
		CMapItemLayerTilemap m_Layer{};

	public:
		std::array<TTile, 16 * 16> m_aTiles{};

		CExtraLayerMap()
		{
			m_Layer = *static_cast<CMapItemLayerTilemap *>(CPredictionCollisionMap::GetItem(1));
			m_Layer.m_Data = -1;
			if constexpr(std::is_same_v<TTile, CSpeedupTile>)
			{
				m_Layer.m_Flags = TILESLAYERFLAG_SPEEDUP;
				m_Layer.m_Speedup = 1;
			}
			else if constexpr(std::is_same_v<TTile, CTuneTile>)
			{
				m_Layer.m_Flags = TILESLAYERFLAG_TUNE;
				m_Layer.m_Tune = 1;
			}
			else
			{
				static_assert(std::is_same_v<TTile, CTile>);
				m_Layer.m_Flags = TILESLAYERFLAG_FRONT;
				m_Layer.m_Front = 1;
			}
		}

		int GetDataSize(int Index) const override
		{
			return Index == 1 ? static_cast<int>(sizeof(m_aTiles)) : CPredictionCollisionMap::GetDataSize(Index);
		}

		void *GetData(int Index) override
		{
			return Index == 1 ? m_aTiles.data() : CPredictionCollisionMap::GetData(Index);
		}

		void *GetItem(int Index, int *pType = nullptr, int *pId = nullptr) override
		{
			void *pItem = CPredictionCollisionMap::GetItem(Index, pType, pId);
			return Index == 2 ? &m_Layer : pItem;
		}
	};
}

TEST_F(CollisionSampling, CancellationInsideOptionalLayerReadDoesNotPublishAMissingLayer)
{
	class CInterruptedMap : public CPredictionCollisionMap
	{
	public:
		bool m_Interrupt = false;

		void *PrepareData(int Index, const std::function<bool()> &Cancelled) override
		{
			m_Interrupt = Index == 1;
			return IMap::PrepareData(Index, Cancelled);
		}
	} Map;
	m_Layers.Init(&Map, false);
	EXPECT_FALSE(m_Collision.Init(&m_Layers, [&] { return std::exchange(Map.m_Interrupt, false); }));
	EXPECT_EQ(m_Collision.Layers(), nullptr);
	EXPECT_EQ(m_Collision.GetWidth(), 0);
	ASSERT_TRUE(m_Collision.Init(&m_Layers, [] { return false; }));
	ASSERT_NE(m_Collision.SwitchLayer(), nullptr);
	EXPECT_EQ(m_Collision.m_HighestSwitchNumber, 3);
	m_Collision.Unload();
}

TEST_F(CollisionSampling, InterruptedSwitchScanClearsAlreadyProcessedDataBeforeRetry)
{
	class CLongSwitchMap : public CPredictionCollisionMap
	{
	public:
		std::vector<CTile> m_vGame;
		std::vector<CSwitchTile> m_vSwitch;

		CLongSwitchMap() :
			m_vGame(256 * 256), m_vSwitch(m_vGame.size())
		{
			for(int i : {1, 2})
			{
				auto &Layer = *static_cast<CMapItemLayerTilemap *>(GetItem(i));
				Layer.m_Width = Layer.m_Height = 256;
			}
			m_vSwitch.front().m_Number = 3;
			m_vSwitch.back().m_Number = 9;
		}

		int GetDataSize(int Index) const override
		{
			return static_cast<int>(Index == 0 ? m_vGame.size() * sizeof(CTile) : m_vSwitch.size() * sizeof(CSwitchTile));
		}
		void *GetData(int Index) override
		{
			return Index == 0 ? static_cast<void *>(m_vGame.data()) : static_cast<void *>(m_vSwitch.data());
		}
	} Map;
	m_Layers.Init(&Map, false);
	EXPECT_FALSE(m_Collision.Init(&m_Layers, [&] { return m_Collision.m_HighestSwitchNumber == 3; }));
	EXPECT_EQ(m_Collision.Layers(), nullptr);
	EXPECT_EQ(m_Collision.SwitchLayer(), nullptr);
	EXPECT_EQ(m_Collision.m_HighestSwitchNumber, 0);
	ASSERT_TRUE(m_Collision.Init(&m_Layers));
	EXPECT_EQ(m_Collision.m_HighestSwitchNumber, 9);
	m_Collision.Unload();
}

TEST_F(CollisionSampling, DeathCornersKeepEdgeRoundingAndExcludeFreezeTiles)
{
	m_Map.SetGameTile(1, 1, TILE_DEATH);
	m_Map.SetGameTile(0, 0, TILE_FREEZE);
	Initialize();
	for(float X : {-9.0f, 9.0f})
	{
		const vec2 Offset(X, -9);
		EXPECT_FALSE(m_Collision.HasDeathAtCorners(vec2(22.49f, 22.49f), Offset));
		EXPECT_TRUE(m_Collision.HasDeathAtCorners(vec2(22.5f, 22.5f), Offset));
		EXPECT_FALSE(m_Collision.HasDeathAtCorners(vec2(-1000, -1000), Offset));
	}
	m_Collision.Unload();
	EXPECT_FALSE(m_Collision.HasDeathAtCorners(vec2(22.5f, 22.5f), vec2(9, -9)));
}

TEST_F(CollisionSampling, CharacterCheckPointsKeepCornerOrderAndSeparateTheCenterSwitch)
{
	m_Map.SetGameTile(1, 1, TILE_DEATH);
	m_Map.SetGameTile(0, 1, TILE_DEATH);
	auto *pSwitch = static_cast<CSwitchTile *>(m_Map.GetData(1));
	pSwitch[17] = {2, TILE_LFREEZE, 0, 17};
	Initialize();

	const vec2 Center(31.5f, 31.5f);
	const auto Samples = m_Collision.CharacterCheckPoints(Center, 9.25f);
	EXPECT_TRUE(Samples.m_Freeze);
	EXPECT_EQ(Samples.m_DeathMask, 0b0101);
	EXPECT_EQ(Samples.m_aCorners[0], vec2(40.75f, 40.75f));
	EXPECT_EQ(Samples.m_aCorners[1], vec2(40.75f, 22.25f));
	EXPECT_EQ(Samples.m_aCorners[2], vec2(22.25f, 40.75f));
	EXPECT_EQ(Samples.m_aCorners[3], vec2(22.25f, 22.25f));
	EXPECT_FALSE(m_Collision.CharacterCheckPoints(vec2(31.49f, 31.49f), 9.25f).m_Freeze);
	EXPECT_EQ(m_Collision.CharacterCheckPoints(vec2(48, 48), 9.25f).m_DeathMask, 0b1111);

	m_Collision.Unload();
	const auto Empty = m_Collision.CharacterCheckPoints(Center, 9.25f);
	EXPECT_EQ(Empty.m_aCorners, Samples.m_aCorners);
	EXPECT_FALSE(Empty.m_Freeze);
	EXPECT_EQ(Empty.m_DeathMask, 0);
}

TEST_F(CollisionSampling, RoundedDeathEntryChecksTheLandingAndOnlyRecordsNewContacts)
{
	m_Map.SetGameTile(1, 1, TILE_DEATH);
	Initialize();
	const vec2 Safe(22.49f, 22.49f);
	const vec2 Edge(22.5f, 22.5f);
	const vec2 Inside(48, 48);
	EXPECT_TRUE(m_Collision.EnteredDeathAtRoundedBox(Safe, Edge, 9.0f));
	EXPECT_FALSE(m_Collision.EnteredDeathAtRoundedBox(Edge, Inside, 9.0f));
	EXPECT_FALSE(m_Collision.EnteredDeathAtRoundedBox(Inside, Inside, 9.0f));
	EXPECT_FALSE(m_Collision.EnteredDeathAtRoundedBox(Inside, Safe, 9.0f));
	EXPECT_FALSE(m_Collision.EnteredDeathAtRoundedBox(Safe, vec2(80, 80), 9.0f));

	// 偏移后再取整，22.2 + 28 / 3 触及 32，先把中心截成整数会漏掉这次接触。
	EXPECT_TRUE(m_Collision.EnteredDeathAtRoundedBox(vec2(22, 22), vec2(22.2f, 22.2f), 28.0f / 3.0f));
	// 大范围下中心可以是唯一命中点。
	EXPECT_FALSE(m_Collision.HasDeathAtCorners(Inside, vec2(20, -20)));
	EXPECT_TRUE(m_Collision.EnteredDeathAtRoundedBox(vec2(-100, -100), Inside, 20.0f));
	m_Collision.Unload();
	EXPECT_FALSE(m_Collision.EnteredDeathAtRoundedBox(Safe, Edge, 9.0f));
}

TEST_F(CollisionSampling, FrontDeathUnderSolidAndCenterOnlyPenaltyRemainDistinct)
{
	CExtraLayerMap<CTile> Map;
	Map.SetGameTile(2, 2, TILE_SOLID);
	Map.m_aTiles[2 * 16 + 2].m_Index = TILE_DEATH;
	Map.m_aTiles[0].m_Index = TILE_LFREEZE;
	m_Layers.Init(&Map, false);
	m_Collision.Init(&m_Layers);
	EXPECT_TRUE(m_Collision.HasDeathAtCorners(vec2(56, 56), vec2(-9, -9)));
	EXPECT_TRUE(m_Collision.EnteredDeathAtRoundedBox(vec2(16, 16), vec2(56, 56), 9.0f));
	EXPECT_EQ(m_Collision.CharacterCheckPoints(vec2(56, 56), 9.0f).m_DeathMask, 0b0001);
	EXPECT_TRUE(m_Collision.CharacterCheckPoints(vec2(16, 16), 9.0f).m_Freeze);
	EXPECT_TRUE(m_Collision.HasPenaltyAt(vec2(16, 16)));
	EXPECT_FALSE(m_Collision.HasDeathAtCorners(vec2(16, 16), vec2(9, -9)));
}

TEST_F(CollisionSampling, GroundFeetKeepBothRoundedEdgesAndRequireSolidTiles)
{
	m_Map.SetGameTile(1, 1, TILE_NOHOOK);
	Initialize();
	EXPECT_FALSE(m_Collision.IsOnGround(vec2(17.5f, 12.49f), 28));
	EXPECT_FALSE(m_Collision.IsOnGround(vec2(17.49f, 12.5f), 28));
	EXPECT_TRUE(m_Collision.IsOnGround(vec2(17.5f, 12.5f), 28));
	EXPECT_TRUE(m_Collision.IsOnGround(vec2(77.49f, 12.5f), 28));
	EXPECT_FALSE(m_Collision.IsOnGround(vec2(77.5f, 12.5f), 28));
	m_Collision.SetCollisionAt(48, 48, TILE_NOLASER);
	EXPECT_FALSE(m_Collision.IsOnGround(vec2(48, 29), 28));
}

TEST_F(CollisionSampling, DoorLineExcludesItsTailAndNeverWritesTheObstacleCell)
{
	m_Map.SetGameTile(2, 0, TILE_NOHOOK);
	Initialize();
	const auto Door = [&](int Index) {
		CDoorTile Tile{};
		m_Collision.GetDoorTile(Index, &Tile);
		return Tile.m_Number;
	};
	const vec2 Start(16, 16), Direction(1, 0);
	m_Collision.SetDoorCollisionLine(Start, Direction, 17, TILE_STOPA, 1);
	EXPECT_EQ(Door(0), 1);
	EXPECT_EQ(Door(1), 0);
	m_Collision.SetDoorCollisionLine(Start, Direction, 18, TILE_STOPA, 2);
	EXPECT_EQ(Door(1), 2);
	m_Collision.SetDoorCollisionAt(80, 16, TILE_STOPA, 0, 3);
	m_Collision.SetDoorCollisionLine(Start, Direction, 160, TILE_STOPA, 256);
	EXPECT_EQ(Door(0), 2);
	m_Collision.SetDoorCollisionLine(Start, Direction, 160, TILE_AIR, 0);
	EXPECT_EQ(Door(0), 0);
	EXPECT_EQ(Door(1), 0);
	EXPECT_EQ(Door(2), 3);
}

TEST_F(CollisionSampling, CharacterProbeUsesRoundedFallbackOnlyForMovement)
{
	m_Map.SetGameTile(1, 1, TILE_STOP);
	auto *pSwitch = static_cast<CSwitchTile *>(m_Map.GetData(1));
	pSwitch[17] = {2, TILE_LFREEZE, 0, 17};
	Initialize();
	const CCollision::CCharacterTileProbe Probe(m_Collision, vec2(31.5f, 31.5f));
	const auto Missing = Probe.Sample(-1, nullptr, nullptr);
	EXPECT_EQ(Missing.m_MoveRestrictions, CANTMOVE_DOWN);
	EXPECT_EQ(Missing.m_Index, -1);
	EXPECT_EQ(Missing.m_Game, TILE_AIR);
	EXPECT_EQ(Missing.m_SwitchType, 0);

	const auto Center = Probe.Sample(17, nullptr, nullptr);
	EXPECT_EQ(Center.m_MoveRestrictions, CANTMOVE_DOWN);
	EXPECT_EQ(Center.m_Game, TILE_STOP);
	EXPECT_EQ(Center.m_SwitchType, TILE_LFREEZE);
	EXPECT_EQ(Center.m_SwitchNumber, 2);
	EXPECT_EQ(Center.m_SwitchDelay, 17);
}

TEST_F(CollisionSampling, CharacterProbeRechecksDoorsWithMultipleDirectionsAndAnOverriddenCenter)
{
	Initialize();
	m_Collision.SetDoorCollisionAt(112, 80, TILE_STOPA, 0, 2);
	m_Collision.SetDoorCollisionAt(80, 112, TILE_STOPA, 0, 2);
	m_Collision.SetDoorCollisionAt(16, 16, TILE_STOP, ROTATION_180, 0);
	const vec2 Pos(80, 80);
	const CCollision::CCharacterTileProbe Probe(m_Collision, Pos);
	const auto Active = [](unsigned char Number, void *pUser) { return Number == *static_cast<int *>(pUser); };
	for(int Number : {0, 1, 2, 0})
	{
		SCOPED_TRACE(Number);
		const auto Sample = Probe.Sample(0, Active, &Number);
		EXPECT_EQ(Sample.m_MoveRestrictions, m_Collision.GetMoveRestrictions(Active, &Number, Pos, 18.0f, 0));
		EXPECT_EQ(Sample.m_MoveRestrictions, Number == 0 ? CANTMOVE_UP : Number == 2 ? CANTMOVE_RIGHT | CANTMOVE_DOWN :
											       0);
	}
}

TEST_F(CollisionSampling, GroundProbeCombinesDirectionsAndOnlyTheCenterCanBeOverridden)
{
	m_Map.SetGameTile(1, 2, TILE_STOP);
	m_Map.SetGameTile(2, 2, TILE_STOPS);
	m_Map.SetGameTile(3, 2, TILE_STOPA);
	static_cast<CTile *>(m_Map.GetData(0))[34].m_Flags = ROTATION_90;
	Initialize();
	const vec2 Pos(80, 80);
	EXPECT_EQ(m_Collision.GetMoveRestrictions(Pos, 0.0f), CANTMOVE_LEFT | CANTMOVE_RIGHT);
	EXPECT_EQ(m_Collision.GetMoveRestrictions(Pos), CANTMOVE_RIGHT);
	EXPECT_EQ(m_Collision.GetMoveRestrictions(nullptr, nullptr, Pos, 18.0f, 33), CANTMOVE_DOWN | CANTMOVE_RIGHT);
	EXPECT_EQ(m_Collision.GetMoveRestrictions(nullptr, nullptr, Pos, 18.0f, std::numeric_limits<int>::max()), CANTMOVE_RIGHT);
}

TEST_F(CollisionSampling, DoorRestrictionsReadTheCurrentSwitchStateIncludingNumberZero)
{
	Initialize();
	m_Collision.SetDoorCollisionAt(112, 80, TILE_STOPA, 0, 2);
	m_Collision.SetDoorCollisionAt(80, 112, TILE_STOPA, 0, 0);
	const auto IsActive = [](unsigned char Number, void *pUser) { return *static_cast<int *>(pUser) == Number; };
	int Active = 2;
	const vec2 Pos(80, 80);
	EXPECT_EQ(m_Collision.GetMoveRestrictions(IsActive, &Active, Pos), CANTMOVE_RIGHT);
	Active = 0;
	EXPECT_EQ(m_Collision.GetMoveRestrictions(IsActive, &Active, Pos), CANTMOVE_DOWN);
	Active = -1;
	EXPECT_EQ(m_Collision.GetMoveRestrictions(IsActive, &Active, Pos), 0);
	EXPECT_EQ(m_Collision.GetMoveRestrictions(Pos), 0);
}

TEST_F(CollisionSampling, StopperCandidatesPreserveNeighborBoundariesAndCurrentDoorGeometry)
{
	m_Map.SetGameTile(0, 0, TILE_STOPA);
	m_Map.SetGameTile(2, 2, TILE_STOPS);
	Initialize();
	EXPECT_FALSE(m_Collision.TileExistsNext(1));
	EXPECT_FALSE(m_Collision.TileExistsNext(16));
	EXPECT_TRUE(m_Collision.TileExistsNext(18));
	EXPECT_TRUE(m_Collision.TileExistsNext(33));
	m_Collision.SetDoorCollisionAt(496, 16, TILE_STOPA, 0, 1);
	EXPECT_TRUE(m_Collision.TileExistsNext(16));
	m_Collision.SetDoorCollisionAt(496, 16, TILE_AIR, 0, 0);
	EXPECT_FALSE(m_Collision.TileExistsNext(16));
}

TEST_F(CollisionSampling, MovingTeeStopsOnTheOriginalSubstepInBothDirections)
{
	m_Map.SetGameTile(2, 1, TILE_SOLID);
	m_Map.SetGameTile(1, 3, TILE_NOHOOK);
	Initialize();
	const vec2 Size(28, 28);
	vec2 Pos(18, 48), Vel(63, 0);
	m_Collision.MoveBox(&Pos, &Vel, Size, vec2(0, 0));
	EXPECT_EQ(Pos, vec2(48.515625f, 48));
	EXPECT_EQ(Vel, vec2(0, 0));

	Pos = vec2(109, 112);
	Vel = vec2(-63, 0);
	m_Collision.MoveBox(&Pos, &Vel, Size, vec2(0, 0));
	EXPECT_EQ(Pos, vec2(77.5f, 112));
	EXPECT_EQ(Vel, vec2(0, 0));
}

TEST_F(CollisionSampling, AReboundUsesEveryRemainingSubstepAndMarksTheGround)
{
	m_Map.SetGameTile(1, 2, TILE_SOLID);
	Initialize();
	vec2 Pos(48, 18), Vel(0, 63);
	bool Grounded = false;
	std::size_t Attempts;
	{
		CPredictionAllocationFailure Failure;
		m_Collision.MoveBox(&Pos, &Vel, vec2(28, 28), vec2(0, 1), &Grounded);
		Attempts = Failure.Attempts();
	}
	EXPECT_EQ(Pos, vec2(48, 17.015625f));
	EXPECT_EQ(Vel, vec2(0, -63));
	EXPECT_TRUE(Grounded);
	EXPECT_EQ(Attempts, 0u);
}

TEST_F(CollisionSampling, AGapBetweenLargeBoxCornersCannotCountAsCheckedAir)
{
	m_Map.SetGameTile(1, 2, TILE_SOLID);
	Initialize();
	vec2 Pos(80, 80), Vel(63, 0);
	const vec2 Size(108, 24);
	ASSERT_FALSE(m_Collision.TestBox(Pos, Size));
	m_Collision.MoveBox(&Pos, &Vel, Size, vec2(0, 0));
	EXPECT_EQ(Pos, vec2(84.921875f, 80));
	EXPECT_EQ(Vel, vec2(0, 0));
}

TEST_F(CollisionSampling, TemporaryTileEditsTakeEffectOnTheNextMove)
{
	Initialize();
	vec2 Pos(18, 48), Vel(63, 0);
	m_Collision.MoveBox(&Pos, &Vel, vec2(28, 28), vec2(0, 0));
	EXPECT_EQ(Pos, vec2(81, 48));
	m_Collision.SetCollisionAt(80, 48, TILE_SOLID);
	Pos = vec2(18, 48);
	m_Collision.MoveBox(&Pos, &Vel, vec2(28, 28), vec2(0, 0));
	EXPECT_EQ(Pos, vec2(48.515625f, 48));
	EXPECT_EQ(Vel, vec2(0, 0));
}

TEST_F(CollisionSampling, PositiveRoundingOverflowIsSeparateFromTheLastClampedCell)
{
	m_Map.SetGameTile(15, 0, TILE_SOLID);
	Initialize();
	const float Upper = static_cast<float>(std::numeric_limits<int>::max());
	const vec2 Start(Upper, 16);
	vec2 Hit, Before;
	EXPECT_EQ(m_Collision.IntersectLine(Start, vec2(192, 16), &Hit, &Before), TILE_SOLID);
	EXPECT_LT(Hit.x, Upper);
	EXPECT_EQ(Before, Start);
}

TEST(CollisionSpeedupSampling, StationaryAndOpenEndedLinesKeepTheFirstSpeedupInTravelOrder)
{
	CExtraLayerMap<CSpeedupTile> Map;
	Map.m_aTiles[18].m_Force = 10;
	Map.m_aTiles[21].m_Force = 5;
	CLayers Layers;
	CCollision Collision;
	Layers.Init(&Map, false);
	Collision.Init(&Layers);
	ASSERT_NE(Collision.SpeedupLayer(), nullptr);
	EXPECT_EQ(Collision.GetIndex(vec2(80, 48), vec2(80, 48)), 18);
	EXPECT_EQ(Collision.GetIndex(vec2(0, 48), vec2(64, 48)), -1);
	EXPECT_EQ(Collision.GetIndex(vec2(1, 48), vec2(65, 48)), 18);
	EXPECT_EQ(Collision.GetIndex(vec2(224, 48), vec2(0, 48)), 21);
}

TEST(CollisionLayerSampling, TuneZonesUseTruncatedCellsAndIgnoreInactiveTileNumbers)
{
	CExtraLayerMap<CTuneTile> Map;
	Map.m_aTiles[0] = {7, TILE_TUNE};
	Map.m_aTiles[1] = {9, TILE_TUNE};
	Map.m_aTiles[2] = {10, 0};
	Map.m_aTiles[15] = {11, TILE_TUNE};
	Map.SetGameTile(2, 0, TILE_FREEZE);
	CLayers Layers;
	CCollision Collision;
	Layers.Init(&Map, false);
	Collision.Init(&Layers);
	ASSERT_NE(Collision.TuneLayer(), nullptr);
	const vec2 Edge(31.75f, 16);
	EXPECT_EQ(Collision.IsTune(Collision.GetPureMapIndex(Edge)), 9);
	EXPECT_EQ(Collision.TuneZoneAt(Edge), 7);
	EXPECT_EQ(Collision.TuneZoneAt(vec2(32.0f, 16)), 9);
	EXPECT_EQ(Collision.TuneZoneAt(vec2(80, 16)), 0);
	EXPECT_EQ(Collision.TuneZoneAt(vec2(112, 16)), 0);
	EXPECT_EQ(Collision.TuneZoneAt(vec2(std::numeric_limits<float>::max(), 16)), 11);
	Collision.Unload();
	EXPECT_EQ(Collision.TuneZoneAt(Edge), 0);
}

TEST(CollisionLayerSampling, FrontLaserBlockerTakesPriorityOverASolidInTheSameCell)
{
	CExtraLayerMap<CTile> Map;
	Map.SetGameTile(1, 1, TILE_SOLID);
	Map.m_aTiles[17].m_Index = TILE_NOLASER;
	Map.m_aTiles[18].m_Index = TILE_STOPA;
	CLayers Layers;
	CCollision Collision;
	Layers.Init(&Map, false);
	Collision.Init(&Layers);
	ASSERT_NE(Collision.FrontLayer(), nullptr);
	const vec2 From(0, 48), To(128, 48);
	EXPECT_EQ(Collision.IntersectNoLaser(From, To, nullptr, nullptr), TILE_NOLASER);
	EXPECT_EQ(Collision.IntersectNoLaserNoWalls(From, To, nullptr, nullptr), TILE_NOLASER);
	EXPECT_EQ(Collision.IntersectLine(From, To, nullptr, nullptr), TILE_SOLID);
	EXPECT_EQ(Collision.GetMoveRestrictions(vec2(48, 48)), CANTMOVE_RIGHT);
}

TEST(CollisionLayerSampling, ThroughWallAtTheEdgeKeepsTheOriginalMissForLongClampedRays)
{
	CExtraLayerMap<CTile> Map;
	Map.SetGameTile(15, 1, TILE_SOLID);
	Map.m_aTiles[31].m_Index = TILE_THROUGH_ALL;
	CLayers Layers;
	CCollision Collision;
	Layers.Init(&Map, false);
	Collision.Init(&Layers);
	ASSERT_NE(Collision.FrontLayer(), nullptr);
	const vec2 From(481, 48), To(1000000000.0f, 48);
	vec2 Hit, Before;
	EXPECT_EQ(Collision.IntersectLineTeleHook(From, To, &Hit, &Before), 0);
	EXPECT_EQ(Hit, To);
	EXPECT_EQ(Before, To);
}
