#include <engine/map.h>
#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/client/components/qmclient/speedup_reverse_hint_logic.h>
#include <game/collision.h>
#include <game/layers.h>
#include <game/mapitems.h>

#include <gtest/gtest.h>
#include <test/support/prediction_world.h>

#include <array>

namespace
{
	using namespace qm_speedup_reverse_hint;

	constexpr int MAP_SIZE = 24;
	constexpr int LANE = 5;
	constexpr int FIRST = 6;

	struct SSpeedup
	{
		int m_Angle = 0;
		int m_Force = 1;
		int m_MaxSpeed = 25;
		int m_Type = TILE_SPEED_BOOST;
		int m_TuneZone = 0;
		int m_Overlay = TILE_AIR;
	};

	// 只替换地图数据存储。图层、碰撞、角色 Tick 和加速砖逻辑全走生产入口。
	class CSpeedupTestMap : public IMap
	{
		CMapItemGroup m_Group{};
		std::array<CMapItemLayerTilemap, 3> m_aLayers{};
		std::array<CTile, MAP_SIZE * MAP_SIZE> m_aGame{};
		std::array<CSpeedupTile, MAP_SIZE * MAP_SIZE> m_aSpeedup{};
		std::array<CTuneTile, MAP_SIZE * MAP_SIZE> m_aTune{};

	public:
		CSpeedupTestMap()
		{
			m_Group.m_Version = 3;
			m_Group.m_NumLayers = NumData();
			m_Group.m_ParallaxX = m_Group.m_ParallaxY = 100;
			for(CMapItemLayerTilemap &Layer : m_aLayers)
			{
				Layer.m_Layer.m_Type = LAYERTYPE_TILES;
				Layer.m_Version = 3;
				Layer.m_Width = Layer.m_Height = MAP_SIZE;
				Layer.m_Data = -1;
			}
			m_aLayers[0].m_Flags = TILESLAYERFLAG_GAME;
			m_aLayers[0].m_Data = 0;
			m_aLayers[1].m_Flags = TILESLAYERFLAG_SPEEDUP;
			m_aLayers[1].m_Speedup = 1;
			m_aLayers[2].m_Flags = TILESLAYERFLAG_TUNE;
			m_aLayers[2].m_Tune = 2;
		}

		void SetGameTile(int X, int Y, int Tile)
		{
			m_aGame[Y * MAP_SIZE + X].m_Index = static_cast<unsigned char>(Tile);
		}

		void SetSpeedup(int X, int Y, const SSpeedup &Speedup)
		{
			const int Index = Y * MAP_SIZE + X;
			CSpeedupTile &Tile = m_aSpeedup[Index];
			Tile.m_Angle = static_cast<short>(Speedup.m_Angle);
			Tile.m_Force = static_cast<unsigned char>(Speedup.m_Force);
			Tile.m_MaxSpeed = static_cast<unsigned char>(Speedup.m_MaxSpeed);
			Tile.m_Type = static_cast<unsigned char>(Speedup.m_Type);
			if(Speedup.m_TuneZone)
				m_aTune[Index] = {static_cast<unsigned char>(Speedup.m_TuneZone), TILE_TUNE};
			SetGameTile(X, Y, Speedup.m_Overlay);
		}

		SCell Cell(int X, int Y) const
		{
			const int Index = Y * MAP_SIZE + X;
			const auto &Tile = m_aSpeedup[Index];
			const auto Solid = [](int Type) { return Type == TILE_SOLID || Type == TILE_NOHOOK; };
			SCell Cell{};
			Cell.m_Angle = Tile.m_Angle;
			Cell.m_Force = Tile.m_Force;
			Cell.m_MaxSpeed = Tile.m_MaxSpeed;
			Cell.m_Type = Tile.m_Type;
			Cell.m_TuneZone = m_aTune[Index].m_Number;
			Cell.m_Freeze = FreezeAt(m_aGame[Index].m_Index, TILE_AIR);
			Cell.m_Solid = Solid(m_aGame[Index].m_Index);
			Cell.m_HasSolidBelow = Y + 1 < MAP_SIZE && Solid(m_aGame[Index + MAP_SIZE].m_Index);
			return Cell;
		}

		int GetDataSize(int Index) const override
		{
			const std::array<int, 3> aSizes{sizeof(m_aGame), sizeof(m_aSpeedup), sizeof(m_aTune)};
			return Index >= 0 && Index < NumData() ? aSizes[Index] : 0;
		}
		void *GetData(int Index) override
		{
			const std::array<void *, 3> apData{m_aGame.data(), m_aSpeedup.data(), m_aTune.data()};
			return Index >= 0 && Index < NumData() ? apData[Index] : nullptr;
		}
		void *GetDataSwapped(int Index) override { return GetData(Index); }
		const char *GetDataString(int) override { return nullptr; }
		void UnloadData(int) override {}
		int NumData() const override { return m_aLayers.size(); }
		int GetItemSize(int Index) override
		{
			return Index == 0 ? sizeof(m_Group) : (Index > 0 && Index < NumItems() ? sizeof(m_aLayers[0]) : 0);
		}
		void *GetItem(int Index, int *pType = nullptr, int *pId = nullptr) override
		{
			if(Index < 0 || Index >= NumItems())
				return nullptr;
			if(pType)
				*pType = Index == 0 ? MAPITEMTYPE_GROUP : MAPITEMTYPE_LAYER;
			if(pId)
				*pId = Index == 0 ? 0 : Index - 1;
			return Index == 0 ? static_cast<void *>(&m_Group) : &m_aLayers[Index - 1];
		}
		void GetType(int Type, int *pStart, int *pNum) override
		{
			*pStart = Type == MAPITEMTYPE_LAYER ? 1 : 0;
			*pNum = Type == MAPITEMTYPE_GROUP ? 1 : (Type == MAPITEMTYPE_LAYER ? NumData() : 0);
		}
		int FindItemIndex(int Type, int Id) override
		{
			if(Type == MAPITEMTYPE_GROUP && Id == 0)
				return 0;
			return Type == MAPITEMTYPE_LAYER && Id >= 0 && Id < NumData() ? 1 + Id : -1;
		}
		void *FindItem(int Type, int Id) override { return GetItem(FindItemIndex(Type, Id)); }
		int NumItems() const override { return NumData() + 1; }
	};

	class CQmSpeedupReverseHintTest : public ::testing::Test
	{
		const int m_FreezeDelay = g_Config.m_SvFreezeDelay;

	protected:
		CSpeedupTestMap m_Map;
		CLayers m_Layers;
		CCollision m_Collision;
		std::array<CTuningParams, 2> m_aTuning{};
		CPredictionTestWorld m_World;
		CCharacter *m_pCharacter = nullptr;

		~CQmSpeedupReverseHintTest() override
		{
			g_Config.m_SvFreezeDelay = m_FreezeDelay;
		}

		std::vector<SRun> Runs() const
		{
			return BuildRuns(MAP_SIZE, MAP_SIZE, [this](int X, int Y) { return m_Map.Cell(X, Y); });
		}

		void InitCollision()
		{
			m_Layers.Init(&m_Map, false);
			m_Collision.Init(&m_Layers);
			ASSERT_EQ(m_Collision.GetWidth(), MAP_SIZE);
		}

		void Spawn(const SRun &Run, int Offset, vec2 Velocity)
		{
			m_World.Clear();
			InitCollision();
			g_Config.m_SvFreezeDelay = 3;
			m_World.Init(&m_Collision, m_aTuning.data(), nullptr);
			m_World.m_WorldConfig.m_PredictDDRace = true;
			m_World.m_WorldConfig.m_PredictTiles = true;
			m_World.m_WorldConfig.m_PredictFreeze = true;
			m_World.m_WorldConfig.m_UseTuneZones = true;
			const int Major = Run.EntryPixel() - Run.m_Push * Offset;
			const int Minor = Run.m_Lane * TILE_SIZE + TILE_SIZE / 2;
			CNetObj_Character Snap{};
			Snap.m_X = Run.m_Axis == EAxis::X ? Major : Minor;
			Snap.m_Y = Run.m_Axis == EAxis::X ? Minor : Major;
			Snap.m_HookedPlayer = -1;
			Snap.m_Weapon = WEAPON_HAMMER;
			m_pCharacter = new CCharacter(&m_World, 0, &Snap);
			m_World.InsertEntity(m_pCharacter);
			EditCharacterCore(m_pCharacter, [&](CCharacterCore &Core) { Core.m_Vel = Velocity; });
			CNetObj_PlayerInput Input{};
			Input.m_TargetY = -1;
			Input.m_Direction = Run.m_Axis == EAxis::X ? -Run.m_Push : 0;
			m_pCharacter->OnPredictedInput(&Input);
		}

		void SetUp() override
		{
			// 水平场景默认保持在同一通道。竖向测试会单独恢复重力。
			m_aTuning[0].m_Gravity = 0.0f;
			m_aTuning[1].m_Gravity = 0.0f;
		}

		int TickPrediction(const SRun &Run)
		{
			++m_World.m_GameTick;
			m_World.Tick();
			const CCharacterCore &Core = *m_pCharacter->Core();
			const int MapPos = static_cast<int>(Run.m_Axis == EAxis::X ? Core.m_Pos.x : Core.m_Pos.y);
			return Run.m_Push * (Run.EntryPixel() - MapPos);
		}

		vec2 Velocity() const { return m_pCharacter->Core()->m_Vel; }
		bool Frozen() const { return m_pCharacter->m_FreezeTime > 0; }
		int TuneZone() const { return m_pCharacter->GetOverriddenTuneZone(); }

		void ExpectTick(const SRun &Run, SState &State)
		{
			Step(Run, m_aTuning, State);
			EXPECT_EQ(TickPrediction(Run), State.m_Pos);
			EXPECT_EQ(Velocity().x, State.m_Vel.x);
			EXPECT_EQ(Velocity().y, State.m_Vel.y);
		}
	};

	SState At(int Offset, vec2 Velocity)
	{
		SState State{};
		State.m_Pos = State.m_PreviousPos = Offset;
		State.m_Vel = Velocity;
		return State;
	}

	SCluster HorizontalTarget(int First, int Last, int Lane)
	{
		SCluster Target{};
		Target.m_Axis = EAxis::X;
		Target.m_Push = 1;
		Target.m_First = First;
		Target.m_Last = Last;
		Target.m_FirstLane = Target.m_LastLane = Lane;
		return Target;
	}
}

TEST_F(CQmSpeedupReverseHintTest, LegacySpeedLimitRaisesSmallMaxAndUsesTruncatedSpeedLeft)
{
	m_Map.SetSpeedup(FIRST, LANE, {0, 3, 1, TILE_SPEED_BOOST_OLD});
	const auto vRuns = Runs();
	ASSERT_EQ(vRuns.size(), 1u);
	const auto &Run = vRuns.front();
	auto State = At(12, vec2(-1.25f, 0.0f));
	Spawn(Run, State.m_Pos, State.m_Vel);
	ExpectTick(Run, State);
	EXPECT_EQ(Velocity().x, 1.0f);
}

TEST_F(CQmSpeedupReverseHintTest, ConsecutiveOldAndNewBoostsMatchPredictionUntilExit)
{
	m_Map.SetSpeedup(FIRST, LANE, {0, 3, 0, TILE_SPEED_BOOST_OLD});
	m_Map.SetSpeedup(FIRST + 1, LANE, {0, 5, 40, TILE_SPEED_BOOST});
	const auto vRuns = Runs();
	ASSERT_EQ(vRuns.size(), 1u);
	const auto &Run = vRuns.front();
	auto State = At(0, vec2(-32.0f, 0.0f));
	Spawn(Run, State.m_Pos, State.m_Vel);
	for(int Tick = 0; Tick < 6 && State.m_Pos < 2 * TILE_SIZE; ++Tick)
	{
		SCOPED_TRACE(Tick);
		ExpectTick(Run, State);
	}
	EXPECT_GE(State.m_Pos, 2 * TILE_SIZE);
	const auto Thresholds = Solve(Run, m_aTuning);
	ASSERT_TRUE(Thresholds.m_Guaranteed);
	ASSERT_TRUE(Thresholds.m_Minimum);
	EXPECT_LE(*Thresholds.m_Minimum, *Thresholds.m_Guaranteed);
}

TEST_F(CQmSpeedupReverseHintTest, GuaranteedSpeedReachesTheExitAtEveryEntryPhase)
{
	m_aTuning[0].m_VelrampStart = 100000.0f;
	m_Map.SetSpeedup(FIRST, LANE, {0, 3, 0, TILE_SPEED_BOOST_OLD});
	m_Map.SetSpeedup(FIRST + 1, LANE, {0, 5, 40, TILE_SPEED_BOOST});
	const auto vRuns = Runs();
	ASSERT_EQ(vRuns.size(), 1u);
	const auto &Run = vRuns.front();
	const auto Thresholds = Solve(Run, m_aTuning);
	ASSERT_TRUE(Thresholds.m_Guaranteed);
	// 多留一个速度量化单位，避开真实碰撞子步的半像素累积误差。
	const auto Vel = vec2(-*Thresholds.m_Guaranteed * TILE_SIZE / TICK_SPEED - 1.0f / VELOCITY_SCALE, 0.0f);
	for(int Phase = 0; Phase < TILE_SIZE; ++Phase)
	{
		SCOPED_TRACE(Phase);
		Spawn(Run, Phase, Vel);
		int Pos = Phase;
		for(int Tick = 0; Tick < 2 * TILE_SIZE && Pos < Run.Length(); ++Tick)
			Pos = TickPrediction(Run);
		EXPECT_GE(Pos, Run.Length());
	}
}

TEST_F(CQmSpeedupReverseHintTest, NewBoostWithZeroMaxUsesTheCurrentTuneZoneRamp)
{
	m_aTuning[1].m_VelrampStart = 1000.0f;
	m_aTuning[1].m_VelrampRange = 700.0f;
	m_aTuning[1].m_VelrampCurvature = 2.0f;
	m_Map.SetSpeedup(FIRST, LANE, {0, 4, 0, TILE_SPEED_BOOST, 1});
	const auto vRuns = Runs();
	ASSERT_EQ(vRuns.size(), 1u);
	const auto &Run = vRuns.front();
	auto State = At(17, vec2(32.0f, 0.0f));
	Spawn(Run, State.m_Pos, State.m_Vel);
	ExpectTick(Run, State);
	EXPECT_EQ(TuneZone(), 1);
	EXPECT_NEAR(Velocity().x, 20.0f, 0.25f);
}

TEST_F(CQmSpeedupReverseHintTest, SingleOverwriteTileCanBeSkippedInPrediction)
{
	m_aTuning[0].m_Gravity = 0.5f;
	m_Map.SetSpeedup(FIRST, LANE, {0, 255, 27, TILE_SPEED_BOOST_OLD});
	const auto vRuns = Runs();
	ASSERT_EQ(vRuns.size(), 1u);
	const auto &Run = vRuns.front();
	const auto Thresholds = Solve(Run, m_aTuning);
	EXPECT_FALSE(Thresholds.m_Guaranteed);
	ASSERT_TRUE(Thresholds.m_Minimum);
	EXPECT_TRUE(Thresholds.m_JumpOnly);
	EXPECT_NEAR(*Thresholds.m_Minimum, 50.8f, 0.2f);
	EXPECT_EQ(Classify(Thresholds, *Thresholds.m_Minimum), EState::MARGINAL);
	auto Below = At(-1, vec2(-40.0f, 0.0f));
	Spawn(Run, Below.m_Pos, Below.m_Vel);
	ExpectTick(Run, Below);
	EXPECT_LT(Below.m_Pos, TILE_SIZE);

	auto Above = At(-1, vec2(-45.0f, 0.0f));
	Spawn(Run, Above.m_Pos, Above.m_Vel);
	ExpectTick(Run, Above);
	EXPECT_GE(Above.m_Pos, TILE_SIZE);
	EXPECT_LT(Velocity().x, 0.0f);
}

TEST_F(CQmSpeedupReverseHintTest, TwoOverwriteTilesExceedDefaultHorizontalJumpDistance)
{
	m_aTuning[0].m_Gravity = 0.5f;
	for(int X : {FIRST, FIRST + 1})
		m_Map.SetSpeedup(X, LANE, {0, 255, 27, TILE_SPEED_BOOST_OLD});
	const auto vRuns = Runs();
	ASSERT_EQ(vRuns.size(), 1u);
	const auto &Run = vRuns.front();
	const auto Thresholds = Solve(Run, m_aTuning);
	EXPECT_FALSE(Thresholds.m_Guaranteed);
	EXPECT_FALSE(Thresholds.m_Minimum);
	EXPECT_EQ(Classify(Thresholds, 1000.0f), EState::FAIL);
	auto State = At(-1, vec2(-119.0f, 0.0f));
	Spawn(Run, State.m_Pos, State.m_Vel);
	ExpectTick(Run, State);
	EXPECT_GE(State.m_Pos, 0);
	EXPECT_LT(State.m_Pos, 2 * TILE_SIZE);
	ExpectTick(Run, State);
	EXPECT_EQ(Velocity().x, 5.0f);
}

TEST_F(CQmSpeedupReverseHintTest, FreezeRemovesControlAndUnfreezeRestoresItOnTheFollowingTick)
{
	m_Map.SetSpeedup(FIRST + 2, LANE, {0, 1, 25, TILE_SPEED_BOOST, 0, TILE_FREEZE});
	m_Map.SetSpeedup(FIRST + 1, LANE, {0, 1, 25, TILE_SPEED_BOOST, 0, TILE_UNFREEZE});
	m_Map.SetSpeedup(FIRST, LANE, {});
	const auto vRuns = Runs();
	ASSERT_EQ(vRuns.size(), 1u);
	const auto &Run = vRuns.front();
	auto State = At(0, vec2(-24.125f, 0.0f));
	Spawn(Run, State.m_Pos, State.m_Vel);
	ExpectTick(Run, State);
	ASSERT_TRUE(Frozen());
	ExpectTick(Run, State);
	ASSERT_TRUE(Frozen());
	ExpectTick(Run, State);
	ASSERT_FALSE(Frozen());
	ExpectTick(Run, State);
}

TEST_F(CQmSpeedupReverseHintTest, LiveFreezeAndLiveUnfreezeUseTheSameInputGateAsPrediction)
{
	m_Map.SetSpeedup(FIRST + 2, LANE, {0, 1, 25, TILE_SPEED_BOOST, 0, TILE_LFREEZE});
	m_Map.SetSpeedup(FIRST + 1, LANE, {0, 1, 25, TILE_SPEED_BOOST, 0, TILE_LUNFREEZE});
	m_Map.SetSpeedup(FIRST, LANE, {});
	const auto vRuns = Runs();
	ASSERT_EQ(vRuns.size(), 1u);
	const auto &Run = vRuns.front();
	auto State = At(0, vec2(-24.125f, 0.0f));
	Spawn(Run, State.m_Pos, State.m_Vel);
	for(int Tick = 0; Tick < 4; ++Tick)
	{
		SCOPED_TRACE(Tick);
		ExpectTick(Run, State);
		EXPECT_EQ(m_pCharacter->Core()->m_LiveFrozen, Tick < 2);
	}
}

TEST_F(CQmSpeedupReverseHintTest, DeepUnfreezeLeavesTheNormalFreezeUntilUnfreeze)
{
	m_aTuning[0].m_AirControlSpeed = 30.0f;
	m_Map.SetSpeedup(FIRST + 3, LANE, {0, 1, 25, TILE_SPEED_BOOST, 0, TILE_DFREEZE});
	m_Map.SetSpeedup(FIRST + 2, LANE, {0, 1, 25, TILE_SPEED_BOOST, 0, TILE_DUNFREEZE});
	m_Map.SetSpeedup(FIRST + 1, LANE, {0, 1, 25, TILE_SPEED_BOOST, 0, TILE_UNFREEZE});
	m_Map.SetSpeedup(FIRST, LANE, {});
	const auto vRuns = Runs();
	ASSERT_EQ(vRuns.size(), 1u);
	const auto &Run = vRuns.front();
	auto State = At(0, vec2(-19.5f, 0.0f));
	Spawn(Run, State.m_Pos, State.m_Vel);
	const std::array aDeepFrozen{true, true, false, false, false, false};
	const std::array aFrozen{false, true, true, true, false, false};
	for(size_t Tick = 0; Tick < aFrozen.size(); ++Tick)
	{
		SCOPED_TRACE(Tick);
		ExpectTick(Run, State);
		EXPECT_EQ(m_pCharacter->Core()->m_DeepFrozen, aDeepFrozen[Tick]);
		EXPECT_EQ(Frozen(), aFrozen[Tick]);
		EXPECT_EQ((State.m_Frozen & DEEP_FREEZE) != 0, aDeepFrozen[Tick]);
		EXPECT_EQ((State.m_Frozen & FREEZE) != 0, aFrozen[Tick]);
	}
}

TEST_F(CQmSpeedupReverseHintTest, HorizontalTickUsesGroundOrAirControl)
{
	for(bool Grounded : {true, false})
	{
		SCOPED_TRACE(Grounded);
		for(int X = 0; X < MAP_SIZE; ++X)
			m_Map.SetGameTile(X, LANE + 1, Grounded ? TILE_SOLID : TILE_AIR);
		m_Map.SetSpeedup(FIRST, LANE, {0, 1, 25, TILE_SPEED_BOOST});
		const auto vRuns = Runs();
		ASSERT_EQ(vRuns.size(), 1u);
		const auto &Run = vRuns.front();
		auto State = At(8, vec2(-2.25f, 0.0f));
		Spawn(Run, State.m_Pos, State.m_Vel);
		ExpectTick(Run, State);
		EXPECT_EQ(Velocity().x, Grounded ? -3.25f : -2.75f);
	}
}

TEST_F(CQmSpeedupReverseHintTest, VerticalGravityOpposesClimbingAndAssistsDescending)
{
	m_aTuning[0].m_Gravity = 0.75f;
	m_Map.SetSpeedup(LANE, FIRST, {90, 2, 25, TILE_SPEED_BOOST});
	m_Map.SetSpeedup(LANE + 2, FIRST, {270, 2, 25, TILE_SPEED_BOOST});
	const auto vRuns = Runs();
	ASSERT_EQ(vRuns.size(), 2u);
	for(const auto &Run : vRuns)
	{
		SCOPED_TRACE(Run.m_Push);
		auto State = At(0, vec2(0.0f, -11.25f * Run.m_Push));
		Spawn(Run, State.m_Pos, State.m_Vel);
		ExpectTick(Run, State);
		EXPECT_EQ(Velocity().y, Run.m_Push > 0 ? -8.5f : 10.0f);
	}
}

TEST_F(CQmSpeedupReverseHintTest, PrimaryAxisRunsNormalizeAnglesAndStopAtSolids)
{
	m_Map.SetSpeedup(FIRST, LANE, {-360, 1});
	m_Map.SetSpeedup(FIRST + 1, LANE, {360, 2, 15, TILE_SPEED_BOOST_OLD, 1});
	m_Map.SetSpeedup(FIRST + 2, LANE, {0, 1, 25, TILE_SPEED_BOOST, 0, TILE_NOHOOK});
	m_Map.SetSpeedup(FIRST + 3, LANE, {});
	m_Map.SetSpeedup(FIRST + 4, LANE, {45, 1});
	m_Map.SetSpeedup(FIRST + 5, LANE, {0, 1, 25, TILE_SPEED_BOOST, 0, TILE_SOLID});
	const auto vRuns = Runs();
	ASSERT_EQ(vRuns.size(), 2u);
	const auto &Run = vRuns.front();
	EXPECT_EQ(Run.m_Axis, EAxis::X);
	EXPECT_EQ(Run.m_First, FIRST);
	EXPECT_EQ(Run.m_Last, FIRST + 1);
	ASSERT_EQ(Run.m_vCells.size(), 2u);
	EXPECT_EQ(Run.m_vCells[1].m_Force, 2);
	EXPECT_EQ(Run.m_vCells[1].m_MaxSpeed, 15);
	EXPECT_EQ(Run.m_vCells[1].m_Type, TILE_SPEED_BOOST_OLD);
	EXPECT_EQ(Run.m_vCells[1].m_TuneZone, 1);
	EXPECT_EQ(vRuns.back().m_First, FIRST + 3);
	EXPECT_EQ(vRuns.back().m_Last, FIRST + 3);
}

TEST_F(CQmSpeedupReverseHintTest, VisualClusterMergesEqualLanesAndSeparatesDifferentGroundThreshold)
{
	for(int Y = LANE; Y < LANE + 3; ++Y)
		for(int X : {FIRST, FIRST + 1})
			m_Map.SetSpeedup(X, Y, {0, 2, 25, TILE_SPEED_BOOST});
	for(int X = 0; X < MAP_SIZE; ++X)
		m_Map.SetGameTile(X, LANE + 3, TILE_SOLID);
	const auto vRuns = Runs();
	ASSERT_EQ(vRuns.size(), 3u);
	const std::array aThresholds{Solve(vRuns[0], m_aTuning), Solve(vRuns[1], m_aTuning), Solve(vRuns[2], m_aTuning)};
	ASSERT_TRUE(aThresholds[0].m_Guaranteed);
	ASSERT_TRUE(aThresholds[2].m_Guaranteed);
	EXPECT_EQ(aThresholds[0].m_Guaranteed, aThresholds[1].m_Guaranteed);
	EXPECT_GT(*aThresholds[0].m_Guaranteed, *aThresholds[2].m_Guaranteed);
	const auto vClusters = BuildClusters(vRuns, aThresholds);
	ASSERT_EQ(vClusters.size(), 2u);
	EXPECT_EQ(vClusters[0].m_FirstLane, LANE);
	EXPECT_EQ(vClusters[0].m_LastLane, LANE + 1);
	EXPECT_EQ(vClusters[1].m_FirstLane, LANE + 2);
	EXPECT_EQ(vClusters[1].m_LastLane, LANE + 2);
}

TEST_F(CQmSpeedupReverseHintTest, CollisionRayRejectsTargetBehindSolidWall)
{
	m_Map.SetGameTile(FIRST + 2, LANE, TILE_SOLID);
	InitCollision();
	const std::array aTargets{HorizontalTarget(FIRST, FIRST + 1, LANE)};
	const vec2 Pos((FIRST + 4) * TILE_SIZE, LANE * TILE_SIZE + TILE_SIZE / 2);
	const auto Clear = [](vec2, vec2) { return false; };
	const auto Blocked = [&](vec2 From, vec2 To) { return m_Collision.IntersectLine(From, To, nullptr, nullptr) != 0; };
	EXPECT_EQ(FindTarget(aTargets, Pos, vec2(-10.0f, 0.0f), Clear), &aTargets[0]);
	EXPECT_EQ(FindTarget(aTargets, Pos, vec2(-10.0f, 0.0f), Blocked), nullptr);
}

TEST(QmSpeedupReverseHint, SelectsOnlyTheHighestPriorityReachableRun)
{
	const std::array aTargets{HorizontalTarget(FIRST, FIRST, LANE), HorizontalTarget(FIRST + 2, FIRST + 2, LANE)};
	const auto Clear = [](vec2, vec2) { return false; };
	const float Y = LANE * TILE_SIZE + TILE_SIZE / 2;
	EXPECT_EQ(FindTarget(aTargets, vec2((FIRST + 2) * TILE_SIZE + 16, Y), vec2(-8.0f, 0.0f), Clear), &aTargets[1]);
	EXPECT_EQ(FindTarget(aTargets, vec2((FIRST + 4) * TILE_SIZE, Y), vec2(-8.0f, 0.0f), Clear), &aTargets[1]);
	EXPECT_EQ(FindTarget(aTargets, vec2((FIRST + 4) * TILE_SIZE, Y), vec2(0.0f, 0.0f), Clear), &aTargets[1]);
	EXPECT_EQ(FindTarget(aTargets, vec2((FIRST + 11) * TILE_SIZE, Y), vec2(0.0f, 0.0f), Clear), nullptr);
	EXPECT_EQ(FindTarget(aTargets, vec2((FIRST + 16) * TILE_SIZE, Y), vec2(-16.0f, 0.0f), Clear), &aTargets[1]);
	EXPECT_EQ(FindTarget(aTargets, vec2((FIRST + 4) * TILE_SIZE, Y + 3 * TILE_SIZE), vec2(-8.0f, 0.0f), Clear), nullptr);
	EXPECT_EQ(FindTarget(aTargets, vec2((FIRST - 1) * TILE_SIZE, Y), vec2(8.0f, 0.0f), Clear), nullptr);
}

TEST(QmSpeedupReverseHint, CoordinateWakeMatrixKeepsAtLeastTheTargetAxis)
{
	SCluster Target = HorizontalTarget(FIRST, FIRST, LANE);
	Target.m_Thresholds.m_Minimum = 20.0f;
	Target.m_Thresholds.m_Guaranteed = 30.0f;
	const std::array aSpeeds{30.0f, 20.0f, 19.0f};
	const std::array aStates{EState::PASS, EState::MARGINAL, EState::FAIL};
	const bool aaCanWake[3][3]{{true, false, false}, {true, true, false}, {true, true, false}};
	for(EAxis Axis : {EAxis::X, EAxis::Y})
	{
		Target.m_Axis = Axis;
		const bool ShowX = Axis == EAxis::Y;
		const bool ShowY = Axis == EAxis::X;
		for(bool Visible : {false, true})
			for(int Mode = 0; Mode < 3; ++Mode)
				for(size_t Color = 0; Color < aStates.size(); ++Color)
				{
					SCOPED_TRACE(::testing::Message() << "axis=" << static_cast<int>(Axis) << " visible=" << Visible << " mode=" << Mode << " color=" << Color);
					const auto State = Classify(Target.m_Thresholds, aSpeeds[Color]);
					EXPECT_EQ(State, aStates[Color]);
					const auto Row = ResolveCoords(Visible, ShowX, ShowY, Mode, &Target, State);
					const bool Wake = !Visible && aaCanWake[Mode][Color];
					EXPECT_EQ(Row.m_ShowGo, Visible || Wake);
					EXPECT_EQ(Row.m_ShowX, Wake || (Visible && ShowX));
					EXPECT_EQ(Row.m_ShowY, Wake || (Visible && ShowY));
				}
	}
	const auto Row = ResolveCoords(true, true, false, 2, nullptr, EState::PASS);
	EXPECT_TRUE(Row.m_ShowX);
	EXPECT_FALSE(Row.m_ShowY);
	EXPECT_FALSE(Row.m_ShowGo);
}
