#include <base/mem.h>

#include <game/client/components/qmclient/dummy_input.h>
#include <game/client/laser_data.h>
#include <game/client/prediction/entities/projectile.h>
#include <game/client/prediction/input_step.h>
#include <game/client/prediction/qpi_branch.h>
#include <game/collision.h>
#include <game/layers.h>
#include <game/mapitems.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>
#include <test/support/prediction_quad_map.h>
#include <test/support/prediction_world.h>

#include <array>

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

		void AddPeer(int Id, int X)
		{
			CNetObj_Character Other{};
			Other.m_X = X;
			Other.m_Y = 256;
			Other.m_HookedPlayer = -1;
			Other.m_Weapon = WEAPON_HAMMER;
			m_Regular.NetCharAdd(Id, &Other, nullptr, 0, false, true);
			ASSERT_NE(m_Regular.GetCharacterById(Id), nullptr);
		}

		void ObserveFirstHook(CQpiBranch &Branch, bool WithTarget = false)
		{
			if(WithTarget)
			{
				CNetObj_Character Target{};
				Target.m_X = 144;
				Target.m_Y = 48;
				Target.m_HookedPlayer = -1;
				Target.m_Weapon = WEAPON_HAMMER;
				m_Regular.NetCharAdd(1, &Target, nullptr, 0, false, true);
				ASSERT_NE(m_Regular.GetCharacterById(1), nullptr);
				m_Regular.m_Teams.Team(1, m_Regular.m_Teams.Team(0));
				EditCharacterCore(m_Regular.GetCharacterById(0), [](CCharacterCore &Core) { Core.SetHookedPlayer(1); });
			}
			auto Previous = m_Hold;
			Previous.m_Hook = 0;
			ASSERT_TRUE(Branch.Simulate(m_Regular, 101, 0, -1, {&Previous, nullptr, false}, false, [](int, bool, CGameWorld &) {}));
			ASSERT_NO_FATAL_FAILURE(Step(m_Regular));
			ASSERT_EQ(m_Regular.GetCharacterById(0)->Core()->HookedPlayer(), WithTarget ? 1 : -1);
			Branch.ObserveHook(m_Regular, 0, -1, &m_Hold, true);
			ASSERT_TRUE(Branch.TrackingHook());
		}

		void ExpectRejectedFlight(CQpiBranch &Branch)
		{
			int Calls = 0;
			const auto Count = [&](int, bool, CGameWorld &) { ++Calls; };
			EXPECT_FLOAT_EQ(Branch.AdvanceHook(m_Regular, 102, 0, -1, {&m_Hold, nullptr, false}, Count), 0.0f);
			EXPECT_EQ(Calls, 0);
			EXPECT_FALSE(Branch.TrackingHook());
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

TEST_F(PredictionMovingMap, SinglePlayerSmoothingPreservesMapTimeAndTheMovingHook)
{
	ASSERT_TRUE(m_Preview.RefreshSmoothingBaseline(m_Regular, false));
	ASSERT_TRUE(m_Preview.MatchesPredictionMap(m_Snapshot));
	ASSERT_NO_FATAL_FAILURE(Step(m_Preview));
	EXPECT_EQ(m_Preview.GetCharacterById(0)->Core()->m_HookPos, vec2(52, 48));
	EXPECT_EQ(m_Regular.GetCharacterById(0)->Core()->m_HookPos, vec2(48, 48));
	EXPECT_DOUBLE_EQ(m_Collision.QmAxiomQuadTime(), 0.5);
}

TEST_F(PredictionMovingMap, RoundRestartAtTheSameTickInvalidatesBothSidesOfTheFork)
{
	ASSERT_NO_FATAL_FAILURE(Step(m_Regular));
	ASSERT_TRUE(m_Preview.ForkFastInput(m_Regular));
	ASSERT_NO_FATAL_FAILURE(Step(m_Preview));
	m_Collision.SetQmAxiomQuadRoundStartTick(100);
	EXPECT_TRUE(m_Regular.CanResumePrediction(m_Snapshot, SERVER_TICK_SPEED));
	EXPECT_EQ(m_Preview.FastInputReuse(m_Regular, 102), CGameWorld::EPredictionReuse::COMPLETE);
	m_Collision.SetQmAxiomQuadRoundStartTick(101);
	EXPECT_EQ(m_Preview.FastInputReuse(m_Regular, 102), CGameWorld::EPredictionReuse::NONE);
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

TEST_F(PredictionMovingMap, PracticeDoorUsesItsOwnTickAndWithdrawsTheOldTailAsTheWallApproaches)
{
	CLaserData Data{};
	Data.m_To = vec2(16, 48);
	Data.m_From = vec2(240, 48);
	Data.m_SwitchNumber = 1;
	m_Snapshot.SpawnDoor(7, Data, false);
	const auto Door = [&](int X) {
		CDoorTile Tile{};
		m_Collision.GetDoorTile(m_Collision.GetPureMapIndex(vec2(X, 48)), &Tile);
		return Tile.m_Index;
	};

	// 显示时间的墙在 x=32。用练习时钟裁剪时，墙进入 x=128 开始的格子内部。
	m_Collision.SetQmAxiomQuadTime(0.0);
	m_Snapshot.m_GameTick = 125;
	m_Snapshot.ResetDoorCollision(SERVER_TICK_SPEED);
	ASSERT_EQ(Door(144), TILE_STOPA);
	EXPECT_EQ(Door(176), TILE_AIR);
	EXPECT_DOUBLE_EQ(m_Collision.QmAxiomQuadTime(), 0.0);

	const auto Revision = m_Collision.PredictionRevision();
	m_Snapshot.m_GameTick = 126;
	m_Snapshot.ResetDoorCollision(SERVER_TICK_SPEED);
	EXPECT_EQ(m_Collision.PredictionRevision(), Revision);
	m_Snapshot.m_GameTick = 104;
	m_Snapshot.ResetDoorCollision(SERVER_TICK_SPEED);
	EXPECT_EQ(Door(48), TILE_STOPA);
	EXPECT_EQ(Door(80), TILE_AIR);
	EXPECT_EQ(Door(144), TILE_AIR);
	EXPECT_NE(m_Collision.PredictionRevision(), Revision);
	EXPECT_DOUBLE_EQ(m_Collision.QmAxiomQuadTime(), 0.0);

	// 重新拉长后在显示时间下销毁。清除不能被近处的墙挡住。
	m_Snapshot.m_GameTick = 135;
	m_Snapshot.ResetDoorCollision(SERVER_TICK_SPEED);
	ASSERT_EQ(Door(176), TILE_STOPA);
	m_Snapshot.Clear();
	EXPECT_EQ(Door(16), TILE_AIR);
	EXPECT_EQ(Door(176), TILE_AIR);
	EXPECT_DOUBLE_EQ(m_Collision.QmAxiomQuadTime(), 0.0);
}

TEST_F(PredictionMovingMap, DoorHandoffChecksItsOwnClockBeforeAcceptingAnEquivalentRay)
{
	CLaserData Data{};
	Data.m_To = vec2(16, 48);
	Data.m_From = vec2(240, 48);
	Data.m_SwitchNumber = 1;
	m_Snapshot.SpawnDoor(7, Data, false);
	m_Snapshot.m_GameTick = 125;
	m_Snapshot.ResetDoorCollision(SERVER_TICK_SPEED);
	const auto Revision = m_Collision.PredictionRevision();
	ASSERT_TRUE(m_Preview.CopyWorldClean(&m_Snapshot));
	m_Preview.m_GameTick = 126;
	m_Preview.ResetDoorCollision(SERVER_TICK_SPEED);
	EXPECT_EQ(m_Collision.PredictionRevision(), Revision);
	const int Index = m_Collision.GetPureMapIndex(vec2(144, 48));
	CDoorTile Tile{};
	m_Collision.GetDoorTile(Index, &Tile);
	ASSERT_EQ(Tile.m_Number, 1);

	m_Snapshot.m_GameTick = 104;
	m_Snapshot.ResetDoorCollision(SERVER_TICK_SPEED);
	m_Preview.Clear();
	EXPECT_NE(m_Collision.PredictionRevision(), Revision);
	m_Collision.GetDoorTile(Index, &Tile);
	EXPECT_EQ(Tile.m_Index, TILE_AIR);
	m_Collision.GetDoorTile(m_Collision.GetPureMapIndex(vec2(16, 48)), &Tile);
	EXPECT_EQ(Tile.m_Number, 1);
	EXPECT_DOUBLE_EQ(m_Collision.QmAxiomQuadTime(), 0.5);
}

TEST_F(PredictionMovingMap, PracticeStepReclipsOnlyWhenDoorCoverageChangesAndRestoresViewTime)
{
	CLaserData Data{};
	Data.m_To = vec2(16, 48);
	Data.m_From = vec2(240, 48);
	Data.m_SwitchNumber = 1;
	m_Snapshot.SpawnDoor(7, Data, false);
	m_Snapshot.m_GameTick = 125;
	m_Collision.SetQmAxiomQuadTime(0.0);
	m_Snapshot.ResetDoorCollision(SERVER_TICK_SPEED);
	const int Index = m_Collision.GetPureMapIndex(vec2(144, 48));
	CDoorTile Tile{};
	m_Collision.GetDoorTile(Index, &Tile);
	ASSERT_EQ(Tile.m_Number, 1);
	const auto Revision = m_Collision.PredictionRevision();
	CPredictionTestWorld Stepped;
	ASSERT_TRUE(Stepped.CopyWorldClean(&m_Snapshot));
	Stepped.m_GameTick = 126;
	ASSERT_TRUE(m_Snapshot.CommitPracticeStep(Stepped, SERVER_TICK_SPEED));
	EXPECT_EQ(m_Collision.PredictionRevision(), Revision);
	EXPECT_DOUBLE_EQ(m_Collision.QmAxiomQuadTime(), 0.0);

	Stepped.m_GameTick = 104;
	ASSERT_TRUE(m_Snapshot.CommitPracticeStep(Stepped, SERVER_TICK_SPEED));
	m_Collision.GetDoorTile(Index, &Tile);
	EXPECT_EQ(Tile.m_Index, TILE_AIR);
	EXPECT_NE(m_Collision.PredictionRevision(), Revision);
	EXPECT_DOUBLE_EQ(m_Collision.QmAxiomQuadTime(), 0.0);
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

TEST_F(PredictionMovingMap, ReaimAtSameTickMatchesFreshDelayedSimulationAndKeepsRegularHook)
{
	CQpiBranch Replay;
	CGameWorld *pReplayed = nullptr;
	const auto Capture = [&](int, bool, CGameWorld &World) { pReplayed = &World; };
	CNetObj_PlayerInput Released{};
	Released.m_TargetX = -100;
	const SPredictionInputs Previous{&Released, nullptr, false};
	ASSERT_TRUE(Replay.Simulate(m_Regular, 101, 0, -1, Previous, false, Capture));
	ASSERT_NE(pReplayed, nullptr);
	ASSERT_NE(pReplayed->GetCharacterById(0)->Core()->m_HookState, HOOK_GRABBED);
	pReplayed->GetCharacterById(0)->m_FreezeTime = 90;
	pReplayed->GetCharacterById(0)->SetPredictedDead(true);
	pReplayed = nullptr;

	const SPredictionInputs Hold{&m_Hold, nullptr, false};
	ASSERT_TRUE(Replay.Simulate(m_Regular, 101, 0, -1, Hold, true, Capture));
	ASSERT_NE(pReplayed, nullptr);
	CQpiBranch Fresh;
	CGameWorld *pFresh = nullptr;
	ASSERT_TRUE(Fresh.Simulate(m_Regular, 101, 0, -1, Hold, false, [&](int, bool, CGameWorld &World) { pFresh = &World; }));
	ASSERT_NE(pFresh, nullptr);
	CNetObj_CharacterCore Expected{}, Actual{};
	const auto *pActor = pReplayed->GetCharacterById(0);
	const auto *pExpected = pFresh->GetCharacterById(0);
	ASSERT_NE(pActor, nullptr);
	ASSERT_NE(pExpected, nullptr);
	pActor->Core()->Write(&Actual);
	pExpected->Core()->Write(&Expected);
	EXPECT_EQ(mem_comp(&Actual, &Expected, sizeof(Actual)), 0);
	EXPECT_EQ(pActor->Core()->m_HookPos, vec2(52, 48));
	EXPECT_EQ(pActor->m_FreezeTime, pExpected->m_FreezeTime);
	EXPECT_FALSE(pActor->IsPredictedDead());
	EXPECT_EQ(pReplayed->GetAliveCharacterById(0), pActor);
	EXPECT_EQ(pReplayed->m_Core.m_apCharacters[0], pActor->Core());
	EXPECT_EQ(m_Regular.GetCharacterById(0)->Core()->m_HookPos, vec2(48, 48));
	EXPECT_DOUBLE_EQ(m_Collision.QmAxiomQuadTime(), 0.5);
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

TEST_F(PredictionMovingMap, FlightDropsChangedHookTimerEvenWithAnIdenticalPublishedOutcome)
{
	CQpiBranch Branch;
	ASSERT_NO_FATAL_FAILURE(ObserveFirstHook(Branch));
	auto *pMain = m_Regular.GetCharacterById(0);
	const auto Original = SQpiOutcome::Predicted(*pMain);
	EditCharacterCore(pMain, [](CCharacterCore &Core) { ++Core.m_HookTick; });
	ASSERT_EQ(SQpiOutcome::Predicted(*pMain), Original);
	ExpectRejectedFlight(Branch);
}

TEST_F(PredictionMovingMap, FlightRejectsSameTickReconstructionWithDifferentHookDirection)
{
	CQpiBranch Branch;
	ASSERT_NO_FATAL_FAILURE(ObserveFirstHook(Branch));
	ASSERT_TRUE(m_Preview.CopyWorldClean(&m_Regular));
	EditCharacterCore(m_Preview.GetCharacterById(0), [](CCharacterCore &Core) { Core.m_HookDir.y += 1.0f / 256.0f; });
	ASSERT_TRUE(m_Regular.CopyWorldClean(&m_Preview));
	ExpectRejectedFlight(Branch);
}

TEST_F(PredictionMovingMap, TargetSoloCorrectionInvalidatesTheOriginalFlight)
{
	CQpiBranch Branch;
	ASSERT_NO_FATAL_FAILURE(ObserveFirstHook(Branch, true));
	m_Regular.m_Teams.SetSolo(1, !m_Regular.m_Teams.GetSolo(1));
	ExpectRejectedFlight(Branch);
}

TEST_F(PredictionMovingMap, HookTuningCorrectionInvalidatesTheOriginalFlight)
{
	CQpiBranch Branch;
	ASSERT_NO_FATAL_FAILURE(ObserveFirstHook(Branch));
	EditCharacterCore(m_Regular.GetCharacterById(0), [](CCharacterCore &Core) { Core.m_Tuning.m_HookDragSpeed = 0.0f; });
	ExpectRejectedFlight(Branch);
}

TEST_F(PredictionMovingMap, FlightDiscardsHookedPlayerCorrectionBeforeMeasuringInputDelay)
{
	CQpiBranch Branch;
	ASSERT_NO_FATAL_FAILURE(ObserveFirstHook(Branch, true));
	const auto Local = SQpiOutcome::Predicted(*m_Regular.GetCharacterById(0));
	EditCharacterCore(m_Regular.GetCharacterById(1), [](CCharacterCore &Core) { Core.m_Pos.x += 16.0f; });
	ASSERT_EQ(SQpiOutcome::Predicted(*m_Regular.GetCharacterById(0)), Local);
	ExpectRejectedFlight(Branch);
}

TEST_F(PredictionMovingMap, FlightCannotUseRemovedTargetFromItsOldDelayedWorld)
{
	CQpiBranch Branch;
	ASSERT_NO_FATAL_FAILURE(ObserveFirstHook(Branch, true));
	m_Regular.GetCharacterById(1)->Destroy();
	ASSERT_EQ(m_Regular.GetCharacterById(0)->Core()->HookedPlayer(), 1);
	ExpectRejectedFlight(Branch);
}

TEST_F(PredictionMovingMap, FlightAdvancesAfterEquivalentRestoreDespiteNormalDelayedHookDifference)
{
	CQpiBranch Branch;
	ASSERT_NO_FATAL_FAILURE(ObserveFirstHook(Branch, true));
	ASSERT_TRUE(m_Preview.CopyWorldClean(&m_Regular));
	ASSERT_TRUE(m_Regular.CopyWorldClean(&m_Preview));
	auto *pMain = m_Regular.GetCharacterById(0);
	const auto Local = SQpiOutcome::Predicted(*pMain);
	pMain->m_CanMoveInFreeze = true;
	int Calls = 0;
	const auto Record = [&](int, bool Direct, CGameWorld &Late) {
		if(!Direct)
			return;
		++Calls;
		EXPECT_NE(Late.GetCharacterById(0), pMain);
		EXPECT_NE(Late.GetCharacterById(0)->Core()->HookedPlayer(), 1);
		EXPECT_TRUE(Late.GetCharacterById(0)->m_CanMoveInFreeze);
	};
	Branch.AdvanceHook(m_Regular, 102, 0, -1, {&m_Hold, nullptr, false}, Record);
	EXPECT_EQ(Calls, 1);
	EXPECT_EQ(SQpiOutcome::Predicted(*pMain), Local);
	EXPECT_TRUE(m_Regular.GetCharacterById(1)->Core()->m_AttachedPlayers.contains(0));
}

TEST_F(PredictionMovingMap, ReaimReplaysEveryActualShotAndRetainsOnlyTheUnchangedDelayedInput)
{
	using EReuse = CGameWorld::EPredictionReuse;
	m_Regular.m_WorldConfig.m_PredictWeapons = true;
	m_Regular.m_WorldConfig.m_InfiniteAmmo = true;
	auto *pRegular = m_Regular.GetCharacterById(0);
	pRegular->SetWeaponGot(WEAPON_GUN, true);
	pRegular->SetWeaponAmmo(WEAPON_GUN, -1);
	pRegular->SetActiveWeapon(WEAPON_GUN);
	pRegular->SetReloadTimer(0);
	pRegular->OnDirectInput(&m_Hold);
	pRegular->OnDirectInput(&m_Hold);
	CQpiBranch Branch;
	int Calls = 0;
	const auto Record = [&](int, bool Direct, CGameWorld &) { Calls += Direct; };
	const SPredictionInputs Previous{&m_Hold, nullptr, false};

	for(const ivec2 Aim : {ivec2(0, 100), ivec2(-100, 0)})
	{
		const auto Reuse = m_Preview.FastInputReuse(m_Regular, 101);
		ASSERT_NE(Reuse, EReuse::COMPLETE);
		ASSERT_TRUE(m_Preview.ForkFastInput(m_Regular));
		ASSERT_TRUE(Branch.Simulate(m_Preview, 101, 0, -1, Previous, Reuse != EReuse::NONE, Record));
		auto Fire = m_Hold;
		Fire.m_TargetX = Aim.x;
		Fire.m_TargetY = Aim.y;
		Fire.m_Fire = 1;
		const SPredictionInputs Actual{&Fire, nullptr, false};
		Actual.Apply(m_Preview, 101, *m_Preview.GetCharacterById(0), nullptr, [](int, bool, CGameWorld &) {});
		auto *pShot = static_cast<CProjectile *>(CGameWorld::CEntityIterator(&m_Preview, CGameWorld::ENTTYPE_PROJECTILE).Next());
		ASSERT_NE(pShot, nullptr);
		EXPECT_EQ(pShot->GetDirection(), normalize(vec2(Aim.x, Aim.y)));
		EXPECT_EQ(pShot->GetStartTick(), 100);
		EXPECT_EQ(pShot->NextEntity(), nullptr);
		m_Preview.Tick();
		EXPECT_EQ(m_Preview.FastInputReuse(m_Regular, 101), EReuse::SOURCE_ONLY);
		EXPECT_EQ(CGameWorld::CEntityIterator(&m_Regular, CGameWorld::ENTTYPE_PROJECTILE).Next(), nullptr);
	}
	EXPECT_EQ(Calls, 1);
	EXPECT_EQ(m_Regular.GetCharacterById(0), pRegular);
	EXPECT_EQ(pRegular->GetReloadTimer(), 0);
}

TEST_F(PredictionMovingMap, CommittingAHookReusesOnlyTheHeldBranchFromThatPreview)
{
	CQmAxiomQuadTimeScope Time(&m_Collision);
	m_Collision.SetQmAxiomQuadTick(101, SERVER_TICK_SPEED);
	CQpiBranch Branch, Fresh;
	auto Released = m_Hold;
	Released.m_Hook = 0;
	const SPredictionInputs Previous{&Released, nullptr, false};
	int Calls = 0;
	const auto Count = [&](int, bool Direct, CGameWorld &) { Calls += Direct; };
	ASSERT_TRUE(m_Preview.ForkFastInput(m_Regular));
	ASSERT_TRUE(Branch.Simulate(m_Preview, 101, 0, -1, Previous, false, Count));
	EXPECT_FALSE(Branch.CanPromotePreview(m_Preview, m_Regular, 101));
	ASSERT_NO_FATAL_FAILURE(Step(m_Preview));

	ASSERT_TRUE(m_Regular.TryResumePrediction(m_Snapshot, SERVER_TICK_SPEED));
	const bool Reuse = Branch.CanPromotePreview(m_Preview, m_Regular, 101);
	ASSERT_TRUE(Reuse);
	EXPECT_FALSE(Branch.CanPromotePreview(m_Preview, m_Regular, 102));
	ASSERT_TRUE(Branch.Simulate(m_Regular, 101, 0, -1, Previous, Reuse, Count));
	EXPECT_EQ(Calls, 1);
	ASSERT_TRUE(Fresh.Simulate(m_Regular, 101, 0, -1, Previous, false, Count));
	EXPECT_EQ(Calls, 2);
	ASSERT_NO_FATAL_FAILURE(Step(m_Regular));
	EXPECT_FLOAT_EQ(Branch.Difference(m_Regular, 0), Fresh.Difference(m_Regular, 0));
	for(auto *pBranch : {&Branch, &Fresh})
	{
		pBranch->ObserveHook(m_Regular, 0, -1, &m_Hold, true);
		EXPECT_TRUE(pBranch->TrackingHook());
	}
	m_Collision.SetQmAxiomQuadTick(102, SERVER_TICK_SPEED);
	const SPredictionInputs Held{&m_Hold, nullptr, false};
	const auto Ignore = [](int, bool, CGameWorld &) {};
	EXPECT_FLOAT_EQ(Branch.AdvanceHook(m_Regular, 102, 0, -1, Held, Ignore),
		Fresh.AdvanceHook(m_Regular, 102, 0, -1, Held, Ignore));
}

TEST_F(PredictionMovingMap, PromotedBranchStillChecksHeldInputAndSourceGeometry)
{
	CQpiBranch Branch;
	int Calls = 0;
	const auto Count = [&](int, bool Direct, CGameWorld &) { Calls += Direct; };
	ASSERT_TRUE(m_Preview.ForkFastInput(m_Regular));
	ASSERT_TRUE(Branch.Simulate(m_Preview, 101, 0, -1, {&m_Hold, nullptr, false}, false, Count));
	ASSERT_NO_FATAL_FAILURE(Step(m_Preview));
	const bool Reuse = Branch.CanPromotePreview(m_Preview, m_Regular, 101);
	ASSERT_TRUE(Reuse);
	auto Changed = m_Hold;
	Changed.m_Direction = 1;
	ASSERT_TRUE(Branch.Simulate(m_Regular, 101, 0, -1, {&Changed, nullptr, false}, Reuse, Count));
	EXPECT_EQ(Calls, 2);
	m_Collision.SetQmAxiomQuadRoundStartTick(101);
	EXPECT_FALSE(Branch.CanPromotePreview(m_Preview, m_Regular, 101));
}

TEST_F(PredictionMovingMap, ChangingTheSourceSwitchPermanentlyRevokesAnAlreadyModifiedPreview)
{
	using EReuse = CGameWorld::EPredictionReuse;
	m_Regular.InitSwitchers(1);
	ASSERT_TRUE(m_Preview.ForkFastInput(m_Regular));
	ASSERT_NO_FATAL_FAILURE(Step(m_Preview));
	ASSERT_EQ(m_Preview.FastInputReuse(m_Regular, 101), EReuse::COMPLETE);
	ASSERT_TRUE(m_Preview.TrySetSwitchState(1, 0, TILE_SWITCHTIMEDCLOSE, 1));
	ASSERT_EQ(m_Preview.FastInputReuse(m_Regular, 101), EReuse::SOURCE_ONLY);
	EXPECT_FALSE(m_Preview.Switchers()[1].m_aStatus[0]);
	EXPECT_TRUE(m_Regular.Switchers()[1].m_aStatus[0]);
	ASSERT_TRUE(m_Regular.TrySetSwitchState(1, 0, TILE_SWITCHCLOSE, 0));
	EXPECT_EQ(m_Preview.FastInputReuse(m_Regular, 101), EReuse::NONE);
	ASSERT_TRUE(m_Preview.TrySetSwitchState(1, 0, TILE_SWITCHOPEN, 0));
	EXPECT_EQ(m_Preview.FastInputReuse(m_Regular, 101), EReuse::NONE);
	ASSERT_TRUE(m_Preview.ForkFastInput(m_Regular));
	EXPECT_FALSE(m_Preview.Switchers()[1].m_aStatus[0]);
}

TEST_F(PredictionMovingMap, ChangingActorIdentityForcesNewProbeEvenWithAnIdenticalHeldInput)
{
	CNetObj_Character Other{};
	Other.m_X = 160;
	Other.m_Y = 48;
	Other.m_HookedPlayer = -1;
	Other.m_Weapon = WEAPON_HAMMER;
	m_Regular.NetCharAdd(1, &Other, nullptr, 0, false, true);
	ASSERT_NE(m_Regular.GetCharacterById(1), nullptr);
	CQpiBranch Branch;
	const SPredictionInputs Previous{&m_Hold, nullptr, false};
	int Calls = 0;
	const auto Record = [&](int, bool Direct, CGameWorld &) { Calls += Direct; };
	ASSERT_TRUE(Branch.Simulate(m_Regular, 101, 0, -1, Previous, false, Record));
	ASSERT_TRUE(Branch.Simulate(m_Regular, 101, 0, 1, Previous, true, Record));
	ASSERT_TRUE(Branch.Simulate(m_Regular, 101, 1, 0, Previous, true, Record));
	ASSERT_TRUE(Branch.Simulate(m_Regular, 101, 1, 0, Previous, true, Record));
	EXPECT_EQ(Calls, 3);
}

TEST_F(PredictionMovingMap, DelayedCopiedDirectionKeepsTheDummyShotAndHookOnTheCurrentAim)
{
	m_Regular.m_WorldConfig.m_PredictWeapons = true;
	m_Regular.m_WorldConfig.m_InfiniteAmmo = true;
	m_Regular.GlobalTuning()->m_JetpackStrength = 0.0f;
	CNetObj_Character Other{};
	Other.m_X = Other.m_Y = 256;
	Other.m_HookedPlayer = -1;
	Other.m_Weapon = WEAPON_GUN;
	m_Regular.NetCharAdd(1, &Other, nullptr, 0, false, true);
	auto *pDummy = m_Regular.GetCharacterById(1);
	ASSERT_NE(pDummy, nullptr);
	pDummy->SetWeaponGot(WEAPON_GUN, true);
	pDummy->SetWeaponAmmo(WEAPON_GUN, -1);
	pDummy->SetActiveWeapon(WEAPON_GUN);
	pDummy->SetReloadTimer(0);

	CNetObj_PlayerInput Previous{}, Main{};
	Previous.m_Direction = -1;
	Previous.m_TargetX = 100;
	pDummy->OnDirectInput(&Previous);
	pDummy->OnDirectInput(&Previous);
	Main.m_Direction = 1;
	Main.m_TargetY = -100;
	const SDummyInputRoute Route{true, true, 0, 1, 1};
	const auto Actual = Route.Preview(Previous, Main, Previous);
	const auto Held = SDummyInputRoute::DelayedCopyWithIndependentButtons(Previous, Actual);
	CQpiBranch Branch;
	CGameWorld *pDelayed = nullptr;
	const auto Capture = [&](int, bool, CGameWorld &World) { pDelayed = &World; };
	ASSERT_TRUE(Branch.Simulate(m_Regular, 101, 0, 1, {&m_Hold, &Held, false}, false, Capture));
	ASSERT_NE(pDelayed, nullptr);
	const auto *pOther = pDelayed->GetCharacterById(1);
	ASSERT_NE(pOther, nullptr);
	EXPECT_EQ(pOther->Core()->m_Direction, -1);
	ASSERT_EQ(pOther->Core()->m_HookState, HOOK_FLYING);
	EXPECT_EQ(pOther->Core()->m_HookDir, vec2(0, -1));
	const auto *pShot = static_cast<CProjectile *>(CGameWorld::CEntityIterator(pDelayed, CGameWorld::ENTTYPE_PROJECTILE).Next());
	ASSERT_NE(pShot, nullptr);
	EXPECT_EQ(pShot->GetOwner(), 1);
	EXPECT_EQ(pShot->GetDirection(), pOther->Core()->m_HookDir);
	EXPECT_EQ(pShot->NextEntity(), nullptr);
	EXPECT_EQ(pDummy->Core()->m_HookState, HOOK_IDLE);
	EXPECT_EQ(CGameWorld::CEntityIterator(&m_Regular, CGameWorld::ENTTYPE_PROJECTILE).Next(), nullptr);
}

TEST_F(PredictionMovingMap, PreviewComparisonStillPublishesEveryActorAfterTheFirstDivergentPeer)
{
	ASSERT_NO_FATAL_FAILURE(AddPeer(MAX_CLIENTS - 1, 256));
	ASSERT_NO_FATAL_FAILURE(AddPeer(3, 96));
	ASSERT_NO_FATAL_FAILURE(AddPeer(MAX_CLIENTS / 2, 176));
	CQpiBranch Branch;
	ASSERT_TRUE(Branch.Simulate(m_Regular, 101, 0, -1, {&m_Hold, nullptr, false}, false, [](int, bool, CGameWorld &) {}));
	ASSERT_NO_FATAL_FAILURE(Step(m_Regular));
	ASSERT_EQ(Branch.Difference(m_Regular, 0), 0.0f);
	m_Regular.GetCharacterById(3)->m_FreezeTime = 50;
	const float Independent = Branch.Difference(m_Regular, 0);
	ASSERT_FLOAT_EQ(Independent, 1.0f);

	std::array<int, MAX_CLIENTS> aVisited{};
	size_t Count = 0;
	size_t Unfrozen = 0;
	bool Allocated;
	float Combined;
	{
		CPredictionAllocationFailure Failure;
		Combined = Branch.DifferenceAndVisit(m_Regular, 0, [&](int Id, const CCharacter &Actor) {
			aVisited[Count++] = Id;
			if(Actor.m_FreezeTime)
				return;
			++Unfrozen;
		});
		Allocated = Failure.Triggered();
	}
	EXPECT_FALSE(Allocated);
	EXPECT_FLOAT_EQ(Combined, Independent);
	ASSERT_EQ(Count, 4u);
	EXPECT_EQ(Unfrozen, 3u);
	EXPECT_EQ(aVisited[0], 0);
	EXPECT_EQ(aVisited[1], 3);
	EXPECT_EQ(aVisited[2], MAX_CLIENTS / 2);
	EXPECT_EQ(aVisited[3], MAX_CLIENTS - 1);
}

TEST_F(PredictionMovingMap, PreviewPublishesOnlyActualActorsWhenProbeMembershipChangesOrIsDiscarded)
{
	ASSERT_NO_FATAL_FAILURE(AddPeer(8, 96));
	ASSERT_NO_FATAL_FAILURE(AddPeer(5, 192));
	CQpiBranch Branch;
	ASSERT_TRUE(Branch.Simulate(m_Regular, 101, 0, -1, {&m_Hold, nullptr, false}, false, [](int, bool, CGameWorld &) {}));
	ASSERT_NO_FATAL_FAILURE(Step(m_Regular));
	m_Regular.GetCharacterById(5)->Destroy();
	int Calls = 0;
	const auto Publish = [&](int Id, const CCharacter &Actor) {
		EXPECT_EQ(&Actor, m_Regular.GetCharacterById(Id));
		EXPECT_EQ(Id, Calls++ == 0 ? 0 : 8);
	};
	EXPECT_FLOAT_EQ(Branch.DifferenceAndVisit(m_Regular, 0, Publish), 1.0f);
	EXPECT_EQ(Calls, 2);
	Calls = 0;
	Branch.Reset();
	EXPECT_FLOAT_EQ(Branch.DifferenceAndVisit(m_Regular, 0, Publish), 0.0f);
	EXPECT_EQ(Calls, 2);
}

TEST_F(PredictionMovingMap, CharacterVisitKeepsOriginalMembershipButChecksEachCurrentSlot)
{
	ASSERT_NO_FATAL_FAILURE(AddPeer(4, 112));
	ASSERT_NO_FATAL_FAILURE(AddPeer(9, 192));
	int Calls = 0;
	m_Regular.VisitCharacters([&](int Id, const CCharacter &Actor) {
		++Calls;
		EXPECT_EQ(&Actor, m_Regular.GetCharacterById(Id));
		if(Id == 0)
		{
			m_Regular.GetCharacterById(4)->Destroy();
			AddPeer(7, 160);
			return;
		}
		EXPECT_EQ(Id, 9);
	});
	EXPECT_EQ(Calls, 2);
	EXPECT_NE(m_Regular.GetCharacterById(7), nullptr);
}

TEST_F(PredictionMovingMap, DiscardingTheDelayedProbeDuringPublicationStillVisitsActualPeers)
{
	ASSERT_NO_FATAL_FAILURE(AddPeer(3, 208));
	CQpiBranch Branch;
	ASSERT_TRUE(Branch.Simulate(m_Regular, 101, 0, -1, {&m_Hold, nullptr, false}, false, [](int, bool, CGameWorld &) {}));
	ASSERT_NO_FATAL_FAILURE(Step(m_Regular));
	int Calls = 0;
	const auto Discard = [&](int Id, const CCharacter &) {
		if(Id == 0)
			Branch.Reset();
		++Calls;
	};
	EXPECT_FLOAT_EQ(Branch.DifferenceAndVisit(m_Regular, 0, Discard), 0.0f);
	EXPECT_EQ(Calls, 2);
}
