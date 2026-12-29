#include <base/mem.h>

#include <game/client/prediction/input_step.h>
#include <game/client/prediction/qpi_branch.h>
#include <game/collision.h>
#include <game/layers.h>

#include <gtest/gtest.h>
#include <test/support/prediction_quad_map.h>
#include <test/support/prediction_world.h>

namespace
{
	class PredictionMovingMap : public testing::Test
	{
	protected:
		CPredictionQuadMap m_Map{200};
		CLayers m_Layers;
		CCollision m_Collision;
		CPredictionTestWorld m_Snapshot;
		CPredictionTestWorld m_Regular;
		CPredictionTestWorld m_Preview;
		CNetObj_PlayerInput m_Hold{};

		void SetUp() override
		{
			m_Layers.Init(&m_Map, false);
			m_Collision.Init(&m_Layers);
			m_Collision.SetQmAxiomQuadCollision(true);
			ASSERT_TRUE(m_Collision.QmAxiomQuadCollisionEnabled());
			m_Collision.SetQmAxiomQuadRoundStartTick(100);
			m_Collision.SetQmAxiomQuadTime(0.5);

			m_Snapshot.Init(&m_Collision, m_Snapshot.TuningList(), nullptr);
			m_Snapshot.m_GameTick = 100;
			CNetObj_Character Initial{};
			Initial.m_X = 16;
			Initial.m_Y = Initial.m_HookY = 48;
			Initial.m_HookX = 48;
			Initial.m_HookState = HOOK_GRABBED;
			Initial.m_HookedPlayer = -1;
			Initial.m_Weapon = WEAPON_HAMMER;
			m_Snapshot.NetObjBegin(CTeamsCore{}, 0);
			m_Snapshot.NetCharAdd(0, &Initial, nullptr, 0, true, true);
			ASSERT_TRUE(m_Snapshot.NetObjEnd());
			ASSERT_TRUE(m_Regular.CopyWorldKeepingEvents(m_Snapshot));
			ASSERT_TRUE(m_Regular.CanResumePrediction(m_Snapshot, SERVER_TICK_SPEED));
			m_Hold.m_TargetX = 100;
			m_Hold.m_Hook = 1;
		}

		void Step(CGameWorld &World)
		{
			const int Tick = World.GameTick() + 1;
			CQmAxiomQuadTimeScope Time(&m_Collision);
			m_Collision.SetQmAxiomQuadTick(Tick, SERVER_TICK_SPEED);
			auto *pCharacter = World.GetCharacterById(0);
			ASSERT_NE(pCharacter, nullptr);
			SPredictionInputs{&m_Hold, nullptr, false}.Apply(World, Tick, *pCharacter, nullptr, [](int, bool, CGameWorld &) {});
			World.Tick();
		}
	};
}

TEST_F(PredictionMovingMap, ResumeTracksHookAtEachPhysicsTickAndRestoresRenderTime)
{
	ASSERT_NO_FATAL_FAILURE(Step(m_Regular));
	ASSERT_EQ(m_Regular.GetCharacterById(0)->Core()->m_HookPos, vec2(52, 48));
	EXPECT_DOUBLE_EQ(m_Collision.QmAxiomQuadTime(), 0.5);

	m_Collision.SetQmAxiomQuadTime(0.75);
	ASSERT_TRUE(m_Regular.TryResumePrediction(m_Snapshot, SERVER_TICK_SPEED));
	ASSERT_NO_FATAL_FAILURE(Step(m_Regular));
	EXPECT_EQ(m_Regular.GetCharacterById(0)->Core()->m_HookPos, vec2(56, 48));
	EXPECT_EQ(m_Snapshot.GetCharacterById(0)->Core()->m_HookPos, vec2(48, 48));
	EXPECT_DOUBLE_EQ(m_Collision.QmAxiomQuadTime(), 0.75);

	ASSERT_TRUE(m_Preview.CopyWorldForSimulation(m_Snapshot));
	ASSERT_NO_FATAL_FAILURE(Step(m_Preview));
	ASSERT_NO_FATAL_FAILURE(Step(m_Preview));
	CNetObj_CharacterCore Whole{}, Resumed{};
	m_Preview.GetCharacterById(0)->Core()->Write(&Whole);
	m_Regular.GetCharacterById(0)->Core()->Write(&Resumed);
	EXPECT_EQ(mem_comp(&Whole, &Resumed, sizeof(Whole)), 0);
	EXPECT_DOUBLE_EQ(m_Collision.QmAxiomQuadTime(), 0.75);
}

TEST_F(PredictionMovingMap, RoundRestartAtTheSameTickInvalidatesBothSidesOfTheFork)
{
	ASSERT_NO_FATAL_FAILURE(Step(m_Regular));
	ASSERT_TRUE(m_Preview.ForkFastInput(m_Regular));
	ASSERT_NO_FATAL_FAILURE(Step(m_Preview));
	m_Collision.SetQmAxiomQuadRoundStartTick(100);
	EXPECT_TRUE(m_Regular.CanResumePrediction(m_Snapshot, SERVER_TICK_SPEED));
	EXPECT_TRUE(m_Preview.CanReuseFastInput(m_Regular, 102));
	m_Collision.SetQmAxiomQuadRoundStartTick(101);
	EXPECT_FALSE(m_Preview.CanReuseFastInput(m_Regular, 102));
	EXPECT_FALSE(m_Regular.TryResumePrediction(m_Snapshot, SERVER_TICK_SPEED));
}

TEST_F(PredictionMovingMap, ReloadAndReenableRejectOldGeometryEvenAtTheSameAddress)
{
	m_Collision.SetQmAxiomQuadCollision(false);
	EXPECT_FALSE(m_Regular.CanResumePrediction(m_Snapshot, SERVER_TICK_SPEED));
	m_Collision.SetQmAxiomQuadCollision(true);
	EXPECT_FALSE(m_Regular.CanResumePrediction(m_Snapshot, SERVER_TICK_SPEED));
	ASSERT_TRUE(m_Regular.CopyWorldKeepingEvents(m_Snapshot));
	m_Collision.Init(&m_Layers);
	m_Collision.SetQmAxiomQuadCollision(true);
	m_Collision.SetQmAxiomQuadRoundStartTick(100);
	EXPECT_FALSE(m_Regular.CanResumePrediction(m_Snapshot, SERVER_TICK_SPEED));
}

TEST_F(PredictionMovingMap, UnchangedDoorCellsAndStaticTilesRetainExistingPrediction)
{
	m_Collision.SetQmAxiomQuadCollision(false);
	const vec2 Door(192, 192);
	m_Collision.SetDoorCollisionLine(Door, vec2(1, 0), 65, TILE_STOPA, 2);
	ASSERT_TRUE(m_Regular.CopyWorldKeepingEvents(m_Snapshot));
	m_Collision.SetQmAxiomQuadCollision(false);
	m_Collision.SetQmAxiomQuadRoundStartTick(200);
	m_Collision.SetDoorCollisionLine(Door, vec2(1, 0), 65, TILE_STOPA, 2);
	m_Collision.SetDoorCollisionAt(192, 192, TILE_STOPA, 0, 2);
	m_Collision.SetCollisionAt(320, 320, TILE_AIR);
	EXPECT_TRUE(m_Regular.CanResumePrediction(m_Snapshot, SERVER_TICK_SPEED));
	m_Collision.SetDoorCollisionAt(192, 192, TILE_STOPA, 0, 3);
	EXPECT_FALSE(m_Regular.CanResumePrediction(m_Snapshot, SERVER_TICK_SPEED));
	ASSERT_TRUE(m_Regular.CopyWorldKeepingEvents(m_Snapshot));
	m_Collision.SetDoorCollisionLine(Door, vec2(1, 0), 65, TILE_AIR, 0);
	EXPECT_FALSE(m_Regular.CanResumePrediction(m_Snapshot, SERVER_TICK_SPEED));
	ASSERT_TRUE(m_Regular.CopyWorldKeepingEvents(m_Snapshot));
	m_Collision.SetCollisionAt(320, 320, TILE_SOLID);
	EXPECT_FALSE(m_Regular.CanResumePrediction(m_Snapshot, SERVER_TICK_SPEED));
}

TEST_F(PredictionMovingMap, FlightComparisonAndDelayedInputDiscardChangedGeometry)
{
	CQpiBranch Branch;
	CNetObj_PlayerInput Held{};
	Held.m_TargetX = 100;
	const SPredictionInputs Previous{&Held, nullptr, false};
	int Calls = 0;
	const auto Record = [&](int, bool Direct, CGameWorld &) { Calls += Direct; };
	ASSERT_TRUE(Branch.Simulate(m_Regular, 101, 0, -1, Previous, false, Record));
	m_Collision.SetQmAxiomQuadTime(0.75);
	ASSERT_TRUE(Branch.Simulate(m_Regular, 101, 0, -1, Previous, true, Record));
	EXPECT_EQ(Calls, 1);
	m_Collision.SetQmAxiomQuadRoundStartTick(99);
	ASSERT_TRUE(Branch.Simulate(m_Regular, 101, 0, -1, Previous, true, Record));
	EXPECT_EQ(Calls, 2);

	ASSERT_NO_FATAL_FAILURE(Step(m_Regular));
	Branch.ObserveHook(m_Regular, 0, -1, &m_Hold, true);
	ASSERT_TRUE(Branch.TrackingHook());
	m_Collision.SetQmAxiomQuadRoundStartTick(100);
	EXPECT_FLOAT_EQ(Branch.AdvanceHook(m_Regular, 102, 0, -1, {&m_Hold, nullptr, false}, Record), 0.0f);
	EXPECT_FALSE(Branch.TrackingHook());
	EXPECT_EQ(Calls, 2);
}
