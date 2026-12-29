#include <base/mem.h>

#include <game/client/prediction/snapshot_evolution.h>
#include <game/collision.h>
#include <game/layers.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>
#include <test/support/prediction_quad_map.h>

#include <array>
#include <limits>

namespace
{
	CNetObj_Character FlyingHook(int Tick)
	{
		CNetObj_Character Character{};
		Character.m_Tick = Tick;
		Character.m_X = Character.m_HookX = 16;
		Character.m_Y = Character.m_HookY = 48;
		Character.m_HookState = HOOK_FLYING;
		Character.m_HookedPlayer = -1;
		Character.m_HookDx = 256;
		Character.m_Weapon = WEAPON_GUN;
		Character.m_AmmoCount = 5;
		Character.m_AttackTick = 13;
		return Character;
	}

	struct SPlayer
	{
		CNetObj_Character m_Prev{};
		CNetObj_Character m_Cur{};
		CNetObj_Character m_Raw{};
		CSnapshotEvolution::CHistory m_History;

		void Queue(CSnapshotEvolution::CBatch &Batch, int Id)
		{
			Batch.Add(Id, m_Prev, m_Cur, m_Raw, m_History);
		}
	};

	class PredictionSnapshotEvolution : public testing::Test
	{
	protected:
		CPredictionQuadMap m_Map{200};
		CLayers m_Layers;
		CCollision m_Collision;
		CSnapshotEvolution m_Evolution;
		CSnapshotEvolution::CBatch m_Batch;

		void SetUp() override
		{
			m_Layers.Init(&m_Map, false);
			m_Collision.Init(&m_Layers);
		}

		void EnableMovingWall()
		{
			m_Collision.SetQmAxiomQuadCollision(true);
			ASSERT_TRUE(m_Collision.QmAxiomQuadCollisionEnabled());
			m_Collision.SetQmAxiomQuadTime(0.5);
			ASSERT_TRUE(m_Collision.CheckPoint(148, 48));
		}
	};
}

TEST_F(PredictionSnapshotEvolution, IsolatedWorldReleasesMissingHookWithoutTouchingNearbyCharacters)
{
	SPlayer A, B;
	A.m_Cur = FlyingHook(99);
	A.m_Cur.m_HookState = HOOK_GRABBED;
	A.m_Cur.m_HookedPlayer = 1;
	B.m_Cur = FlyingHook(99);
	B.m_Cur.m_X = 32;
	B.m_Cur.m_HookState = HOOK_IDLE;
	A.Queue(m_Batch, 0);
	B.Queue(m_Batch, 1);
	m_Evolution.Resolve(m_Collision, 0, 99, 100, m_Batch);
	EXPECT_EQ(A.m_Cur.m_HookedPlayer, -1);
	EXPECT_EQ(A.m_Cur.m_HookState, HOOK_RETRACTED);
	EXPECT_EQ(A.m_Cur.m_VelX, 0);
	EXPECT_EQ(B.m_Cur.m_VelX, 0);
	EXPECT_EQ(A.m_Cur.m_VelY, 128);
	EXPECT_EQ(A.m_Cur.m_AmmoCount, 5);
	EXPECT_EQ(A.m_Cur.m_AttackTick, 13);
	EXPECT_EQ(A.m_Raw.m_HookedPlayer, 1);
	EXPECT_EQ(A.m_Raw.m_Tick, 99);
}

TEST_F(PredictionSnapshotEvolution, SnapshotAgeIsBoundedBeforeAnyTickArithmetic)
{
	constexpr int Max = std::numeric_limits<int>::max();
	for(const int Tick : {0, std::numeric_limits<int>::min(), Max - 3 * SERVER_TICK_SPEED - 1})
	{
		auto Current = FlyingHook(Tick);
		CSnapshotEvolution::Advance(m_Collision, Current, Max);
		EXPECT_EQ(Current.m_Tick, Tick);
		EXPECT_EQ(Current.m_VelY, 0);
	}
	auto Boundary = FlyingHook(Max - 3 * SERVER_TICK_SPEED);
	CSnapshotEvolution::Advance(m_Collision, Boundary, Max);
	EXPECT_EQ(Boundary.m_Tick, Max);
	auto Last = FlyingHook(Max - 1);
	CSnapshotEvolution::Advance(m_Collision, Last, Max);
	EXPECT_EQ(Last.m_Tick, Max);
	EXPECT_EQ(Last.m_VelY, 128);
}

TEST_F(PredictionSnapshotEvolution, SameAndFutureSamplesNormalizeWithoutAdvancing)
{
	SPlayer A;
	A.m_Prev = FlyingHook(99);
	A.m_Cur = FlyingHook(101);
	A.m_Cur.m_HookedPlayer = A.m_Prev.m_HookedPlayer = MAX_CLIENTS;
	A.Queue(m_Batch, 0);
	m_Evolution.Resolve(m_Collision, 0, 99, 100, m_Batch);
	EXPECT_EQ(A.m_Prev.m_HookedPlayer, -1);
	EXPECT_EQ(A.m_Cur.m_HookedPlayer, -1);
	EXPECT_EQ(A.m_Prev.m_Tick, 99);
	EXPECT_EQ(A.m_Cur.m_Tick, 101);
	EXPECT_EQ(A.m_Cur.m_VelY, 0);
	EXPECT_EQ(A.m_Raw.m_HookedPlayer, MAX_CLIENTS);
}

TEST_F(PredictionSnapshotEvolution, DifferentStartTicksShareMovingWallButMatchSingleCharacterPhysics)
{
	ASSERT_NO_FATAL_FAILURE(EnableMovingWall());
	std::array<SPlayer, MAX_CLIENTS> aPlayers;
	for(int Id = MAX_CLIENTS - 1; Id >= 0; --Id)
	{
		auto &Player = aPlayers[Id];
		Player.m_Prev = FlyingHook(98 - Id % 3);
		Player.m_Cur = FlyingHook(104 - Id % 7);
		Player.Queue(m_Batch, Id);
	}
	m_Evolution.Resolve(m_Collision, 0, 100, 105, m_Batch);
	EXPECT_DOUBLE_EQ(m_Collision.QmAxiomQuadTime(), 0.5);
	EXPECT_TRUE(m_Collision.CheckPoint(148, 48));
	for(int Id = 0; Id < MAX_CLIENTS; ++Id)
	{
		auto ExpectedPrev = FlyingHook(98 - Id % 3);
		auto ExpectedCur = FlyingHook(104 - Id % 7);
		CSnapshotEvolution::Advance(m_Collision, ExpectedPrev, 100);
		CSnapshotEvolution::Advance(m_Collision, ExpectedCur, 105);
		EXPECT_EQ(mem_comp(&aPlayers[Id].m_Prev, &ExpectedPrev, sizeof(ExpectedPrev)), 0) << Id;
		EXPECT_EQ(mem_comp(&aPlayers[Id].m_Cur, &ExpectedCur, sizeof(ExpectedCur)), 0) << Id;
	}
	EXPECT_EQ(aPlayers[0].m_Cur.m_HookState, HOOK_GRABBED);
	EXPECT_DOUBLE_EQ(m_Collision.QmAxiomQuadTime(), 0.5);
}

TEST_F(PredictionSnapshotEvolution, RoundRestartInvalidatesMovingHookHistory)
{
	ASSERT_NO_FATAL_FAILURE(EnableMovingWall());
	SPlayer A;
	A.m_Cur = FlyingHook(24);
	A.Queue(m_Batch, 0);
	m_Evolution.Resolve(m_Collision, 0, 24, 25, m_Batch);
	ASSERT_EQ(A.m_Cur.m_HookState, HOOK_FLYING);
	m_Collision.SetQmAxiomQuadRoundStartTick(25);
	A.m_Prev = A.m_Cur = FlyingHook(24);
	A.Queue(m_Batch, 0);
	m_Evolution.Resolve(m_Collision, 0, 25, 26, m_Batch);
	EXPECT_EQ(A.m_Prev.m_HookState, HOOK_GRABBED);
	EXPECT_EQ(A.m_Cur.m_HookState, HOOK_GRABBED);
	EXPECT_DOUBLE_EQ(m_Collision.QmAxiomQuadTime(), 0.5);
}

TEST_F(PredictionSnapshotEvolution, SwitchingToDummyNeverResumesOtherConnectionsTrajectory)
{
	SPlayer A;
	A.m_Cur = FlyingHook(24);
	A.Queue(m_Batch, 0);
	m_Evolution.Resolve(m_Collision, 0, 24, 25, m_Batch);
	ASSERT_EQ(A.m_Cur.m_HookState, HOOK_FLYING);
	m_Map.SetGameTile(1, 1, TILE_SOLID);
	A.m_Prev = A.m_Cur = FlyingHook(24);
	A.Queue(m_Batch, 0);
	m_Evolution.Resolve(m_Collision, 1, 25, 26, m_Batch);
	EXPECT_EQ(A.m_Prev.m_HookState, HOOK_GRABBED);
	EXPECT_EQ(A.m_Cur.m_HookState, HOOK_GRABBED);
}

TEST_F(PredictionSnapshotEvolution, ScratchAllocationFailurePreservesAllOutputsAndClearsPendingRows)
{
	ASSERT_NO_FATAL_FAILURE(EnableMovingWall());
	SPlayer A, B;
	A.m_Cur = FlyingHook(101);
	B.m_Cur = FlyingHook(103);
	A.Queue(m_Batch, 0);
	B.Queue(m_Batch, MAX_CLIENTS - 1);
	bool Triggered;
	{
		CPredictionAllocationFailure Failure;
		m_Evolution.Resolve(m_Collision, 0, 103, 104, m_Batch);
		Triggered = Failure.Triggered();
	}
	EXPECT_TRUE(Triggered);
	EXPECT_DOUBLE_EQ(m_Collision.QmAxiomQuadTime(), 0.5);
	auto ExpectedA = FlyingHook(101);
	auto ExpectedB = FlyingHook(103);
	CSnapshotEvolution::Advance(m_Collision, ExpectedA, 104);
	CSnapshotEvolution::Advance(m_Collision, ExpectedB, 104);
	EXPECT_EQ(mem_comp(&A.m_Cur, &ExpectedA, sizeof(ExpectedA)), 0);
	EXPECT_EQ(mem_comp(&B.m_Cur, &ExpectedB, sizeof(ExpectedB)), 0);
	m_Evolution.Resolve(m_Collision, 0, 104, 105, m_Batch);
	EXPECT_EQ(A.m_Cur.m_Tick, 104);
	EXPECT_EQ(B.m_Cur.m_Tick, 104);
}

TEST_F(PredictionSnapshotEvolution, MapReloadAtTheSameAddressDoesNotReusePriorHookFlight)
{
	SPlayer A;
	A.m_Cur = FlyingHook(24);
	A.Queue(m_Batch, 0);
	m_Evolution.Resolve(m_Collision, 0, 24, 25, m_Batch);
	ASSERT_EQ(A.m_Cur.m_HookState, HOOK_FLYING);
	m_Map.SetGameTile(1, 1, TILE_SOLID);
	m_Collision.Init(&m_Layers);
	A.m_Prev = A.m_Cur = FlyingHook(24);
	A.Queue(m_Batch, 0);
	m_Evolution.Resolve(m_Collision, 0, 25, 26, m_Batch);
	EXPECT_EQ(A.m_Prev.m_HookState, HOOK_GRABBED);
	EXPECT_EQ(A.m_Cur.m_HookState, HOOK_GRABBED);
}
