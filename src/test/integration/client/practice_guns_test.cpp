#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/client/components/qmclient/map_mechanism_builder.h>
#include <game/client/components/qmclient/practice_predict_plan.h>
#include <game/client/components/qmclient/practice_tick_shift.h>
#include <game/client/pickup_data.h>
#include <game/client/prediction/entities/plasma.h>
#include <game/client/prediction/entities/practice_light.h>
#include <game/client/prediction/practice_guns.h>
#include <game/collision.h>
#include <game/layers.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>
#include <test/support/prediction_collision_map.h>
#include <test/support/prediction_world.h>

#include <new>
#include <utility>
#include <vector>

namespace
{
	struct SScenario
	{
		CPredictionCollisionMap m_Map;
		CLayers m_Layers;
		CCollision m_Collision;
		CPredictionTestWorld m_World;
		int m_FreezeDelay = g_Config.m_SvFreezeDelay;

		SScenario()
		{
			g_Config.m_SvFreezeDelay = 3;
			m_Layers.Init(&m_Map, false);
			m_Collision.Init(&m_Layers);
			m_World.Init(&m_Collision, m_World.TuningList(), nullptr);
			m_World.m_WorldConfig.m_PredictFreeze = true;
			m_World.m_WorldConfig.m_PredictDDRace = true;
			m_World.TuningList()->m_Gravity = 0.0f;
		}
		~SScenario() { g_Config.m_SvFreezeDelay = m_FreezeDelay; }

		CCharacter *Add(int Id, int X, int Team = 0)
		{
			CNetObj_Character Input{};
			Input.m_HookedPlayer = -1;
			Input.m_Weapon = WEAPON_HAMMER;
			Input.m_X = X;
			Input.m_Y = 80;
			auto *pChar = new CCharacter(&m_World, Id, &Input);
			m_World.InsertEntity(pChar);
			m_World.Teams()->Team(Id, Team);
			return pChar;
		}

		int Build(const SPracticeGunSettings &Settings = {}, std::vector<qm_map_mechanisms::SSnapshotLaser> *pSnapshots = nullptr)
		{
			int Next = 1000;
			qm_map_mechanisms::SBuildOptions Options;
			Options.m_pGunSettings = &Settings;
			Options.m_pSnapshots = pSnapshots;
			return qm_map_mechanisms::Build(m_World, Next, Options).m_Guns;
		}
	};

	std::vector<CLaserData> Shots(CGameWorld &World)
	{
		std::vector<CLaserData> vShots;
		CGameWorld::CEntityIterator Iterator(&World, CGameWorld::ENTTYPE_PLASMA);
		while(auto *pEntity = Iterator.Next())
			vShots.push_back(static_cast<CPlasma *>(pEntity)->RenderData());
		return vShots;
	}

	std::vector<CLaserData> VisibleGuns(const CGameWorld &World, vec2 Min, vec2 Max)
	{
		std::vector<CLaserData> vGuns;
		World.m_PracticeGuns.ForEachVisible(Min, Max, [&](const CPracticeGuns::SView &Gun) {
			vGuns.push_back(Gun.RenderData(98));
		});
		return vGuns;
	}

	void Step(CGameWorld &World, int Tick)
	{
		World.m_GameTick = Tick;
		World.Tick();
	}
}

TEST(PracticeGuns, TileControlsFreezeUnfreezeExplosionAndFirstMovement)
{
	for(const auto &[Tile, Subtype] : {std::pair{ENTITY_PLASMAU, 0}, std::pair{ENTITY_PLASMAE, 1},
		     std::pair{ENTITY_PLASMAF, 2}, std::pair{ENTITY_PLASMA, 3}})
	{
		SCOPED_TRACE(Tile);
		SScenario S;
		S.m_Map.SetGameTile(2, 2, ENTITY_OFFSET + Tile);
		ASSERT_EQ(S.Build(), 1);
		auto *pChar = S.Add(0, 104);
		if(!(Subtype & 2))
			ASSERT_TRUE(pChar->Freeze(2));
		Step(S.m_World, 101);
		const auto vShots = Shots(S.m_World);
		ASSERT_EQ(vShots.size(), 1u);
		EXPECT_EQ(vShots[0].m_From, vec2(80, 80));
		EXPECT_EQ(vShots[0].m_StartTick, 101);
		EXPECT_EQ(vShots[0].m_Owner, 0);
		EXPECT_EQ(vShots[0].m_Subtype, Subtype);
		Step(S.m_World, 102);
		EXPECT_TRUE(Shots(S.m_World).empty());
		EXPECT_EQ(pChar->m_FreezeTime > 0, (Subtype & 2) != 0);
		EXPECT_EQ(pChar->Core()->m_Vel.x > 0, (Subtype & 1) != 0);
	}
}

TEST(PracticeGuns, ThawingShotActsBeforeStationaryFreezeBeam)
{
	for(bool Frozen : {false, true})
	{
		SCOPED_TRACE(Frozen);
		SScenario S;
		S.m_Map.SetGameTile(2, 2, ENTITY_OFFSET + ENTITY_PLASMAU);
		ASSERT_EQ(S.Build(), 1);
		auto *pTarget = S.Add(0, 104);
		Step(S.m_World, 101);
		ASSERT_EQ(Shots(S.m_World).size(), 1u);
		if(Frozen)
			ASSERT_TRUE(pTarget->Freeze(2));
		auto *pLight = S.m_World.SpawnLight(vec2(104, 48), 0.0f, 64, 0, 0);
		pLight->m_CurveLength = 64;
		pLight->RefreshGeometry();
		Step(S.m_World, 102);
		EXPECT_TRUE(Shots(S.m_World).empty());
		EXPECT_EQ(pTarget->Core()->m_FreezeStart, 102);
		EXPECT_GT(pTarget->m_FreezeTime, 0);
	}
}

TEST(PracticeGuns, DeadPlayerCannotInterceptTheBeamOrConsumeTheTeamImpulse)
{
	for(bool Crowded : {false, true})
	{
		SCOPED_TRACE(Crowded);
		SScenario S;
		auto *pTarget = S.Add(0, 104);
		auto *pDead = S.Add(1, 81);
		pDead->m_PredictedDead = true;
		if(Crowded)
		{
			for(int Id = 2; Id < 20; ++Id)
				S.Add(Id, 400, 1);
			for(int i = 0; i < 8; ++i)
			{
				auto *pLight = S.m_World.SpawnLight(vec2(81, 48), 0.0f, 64, 0, 0);
				pLight->m_CurveLength = 64;
				pLight->RefreshGeometry();
			}
		}

		vec2 Hit;
		EXPECT_EQ(S.m_World.IntersectCharacter(vec2(40, 80), vec2(160, 80), 0.0f, Hit, nullptr), pTarget);
		S.m_World.CreateExplosion(vec2(80, 80), -1, WEAPON_GRENADE, true, -1, CClientMask().set());
		EXPECT_GT(pTarget->Core()->m_Vel.x, 0.0f);
		EXPECT_EQ(pDead->Core()->m_Vel.x, 0.0f);
		Step(S.m_World, 101);
		EXPECT_EQ(pDead->m_FreezeTime, 0);
		if(Crowded)
			EXPECT_GT(pTarget->m_FreezeTime, 0);
		EXPECT_EQ(S.m_World.GetCharacterById(1), pDead);
	}
}

TEST(PracticeGuns, SameShotHittingTeeAndWallKeepsBothEffectsAcrossReplay)
{
	SScenario S;
	S.m_World.m_WorldConfig.m_IsDDRace = true;
	S.m_World.m_WorldConfig.m_PredictEvents = true;
	S.m_World.m_GameTick = 102;
	S.m_Map.SetGameTile(3, 2, TILE_NOLASER);
	auto *pTarget = S.Add(0, 104);
	CLaserData Shot{};
	Shot.m_Type = LASERTYPE_PLASMA;
	Shot.m_Owner = 0;
	Shot.m_From = Shot.m_To = vec2(95, 80);
	Shot.m_StartTick = 101;
	Shot.m_Subtype = 1;
	auto Launch = [&](int Id) {
		S.m_World.SpawnPlasma(Id, Shot);
		auto *pShot = S.m_World.GetEntity(Id, CGameWorld::ENTTYPE_PLASMA);
		ASSERT_NE(pShot, nullptr);
		pShot->Tick();
		pShot->Destroy();
	};

	Launch(100000);
	const auto &Events = S.m_World.m_PredictedEvents.Entries();
	ASSERT_EQ(Events.size(), 2u);
	EXPECT_EQ(Events[0].m_ExplosionOrigin, EExplosionOrigin::PRACTICE_CHARACTER);
	EXPECT_EQ(Events[1].m_ExplosionOrigin, EExplosionOrigin::PRACTICE_WALL);
	for(const auto &Event : Events)
	{
		EXPECT_EQ(Event.m_EventId, NETEVENTTYPE_EXPLOSION);
		EXPECT_EQ(Event.m_VisualOwner, 0);
		EXPECT_EQ(Event.m_Pos, vec2(96, 80));
	}
	EXPECT_FLOAT_EQ(pTarget->Core()->m_Vel.x, 4.0f * S.m_World.GlobalTuning()->m_ExplosionStrength);
	Launch(100000);
	EXPECT_EQ(S.m_World.m_PredictedEvents.Entries().size(), 2u);
	Launch(100001);
	EXPECT_EQ(S.m_World.m_PredictedEvents.Entries().size(), 4u);
}

TEST(PracticeGuns, SuperPlayerNearBlastCannotAbsorbTargetImpulse)
{
	SScenario S;
	S.m_Map.SetGameTile(2, 2, ENTITY_OFFSET + ENTITY_PLASMA);
	ASSERT_EQ(S.Build(), 1);
	auto *pTarget = S.Add(0, 104);
	auto *pSuper = S.Add(1, 176, S.m_World.Teams()->TeamSuper());
	Step(S.m_World, 101);
	ASSERT_EQ(Shots(S.m_World).size(), 1u);
	Step(S.m_World, 102);
	EXPECT_TRUE(Shots(S.m_World).empty());
	EXPECT_GT(pTarget->m_FreezeTime, 0);
	EXPECT_GT(pTarget->Core()->m_Vel.x, 0.0f);
	EXPECT_EQ(pSuper->Core()->m_Vel.x, 0.0f);
}

TEST(PracticeGuns, MapExplosionPushesFirstEligibleCharacterPerTeam)
{
	SScenario S;
	auto *pEarlier = S.Add(0, 88);
	auto *pFirst = S.Add(1, 128);
	auto *pOther = S.Add(2, 64, 1);
	auto *pSuper = S.Add(3, 104, S.m_World.Teams()->TeamSuper());
	S.m_World.CreateExplosion(vec2(80, 80), -1, WEAPON_GRENADE, true, -1, CClientMask().set());
	EXPECT_EQ(pEarlier->Core()->m_Vel.x, 0.0f);
	EXPECT_GT(pFirst->Core()->m_Vel.x, 0.0f);
	EXPECT_LT(pOther->Core()->m_Vel.x, 0.0f);
	EXPECT_EQ(pSuper->Core()->m_Vel.x, 0.0f);
}

TEST(PracticeGuns, SelectsNearestPerTeamPlusSoloInServerOrder)
{
	SScenario S;
	S.m_Map.SetGameTile(2, 2, ENTITY_OFFSET + ENTITY_PLASMA);
	ASSERT_EQ(S.Build(), 1);
	S.Add(0, 352);
	S.Add(1, 280, 1);
	S.Add(2, 208);
	S.Add(3, 144);
	S.Add(4, 112, S.m_World.Teams()->TeamSuper());
	S.Add(5, 110)->m_PredictedDead = true;
	S.m_World.Teams()->SetSolo(3, true);
	Step(S.m_World, 100);
	const auto vShots = Shots(S.m_World);
	ASSERT_EQ(vShots.size(), 3u);
	// 服务端按 ID 升序发射并插入链首。
	EXPECT_EQ(vShots[0].m_Owner, 3);
	EXPECT_EQ(vShots[1].m_Owner, 2);
	EXPECT_EQ(vShots[2].m_Owner, 1);
}

TEST(PracticeGuns, WallAndDisabledRatePreventFire)
{
	SScenario S;
	S.m_Map.SetGameTile(2, 2, ENTITY_OFFSET + ENTITY_PLASMAF);
	S.m_Map.SetGameTile(4, 2, TILE_SOLID);
	ASSERT_EQ(S.Build(), 1);
	S.Add(0, 240);
	Step(S.m_World, 100);
	EXPECT_TRUE(Shots(S.m_World).empty());
	S.m_Map.SetGameTile(4, 2, TILE_AIR);
	ASSERT_EQ(S.Build({700, 0}), 1);
	Step(S.m_World, 101);
	EXPECT_TRUE(Shots(S.m_World).empty());
	ASSERT_EQ(S.Build({160 - static_cast<int>(CCharacterCore::PhysicalSize()), 3}), 1);
	Step(S.m_World, 102);
	EXPECT_TRUE(Shots(S.m_World).empty());
	ASSERT_EQ(S.Build({161 - static_cast<int>(CCharacterCore::PhysicalSize()), 3}), 1);
	Step(S.m_World, 103);
	EXPECT_EQ(Shots(S.m_World).size(), 1u);
}

TEST(PracticeGuns, SwitchGatesLaunchButDoesNotDisarmAnExistingShot)
{
	SScenario S;
	auto *pSwitch = static_cast<CSwitchTile *>(S.m_Map.GetData(1));
	pSwitch[2 * 16 + 2].m_Type = ENTITY_OFFSET + ENTITY_PLASMAF;
	pSwitch[2 * 16 + 2].m_Number = 2;
	ASSERT_EQ(S.Build(), 1);
	auto *pChar = S.Add(0, 104);
	S.m_World.EditSwitchers().resize(3);
	ASSERT_TRUE(S.m_World.TrySetSwitchState(2, 0, TILE_SWITCHCLOSE, 0));
	Step(S.m_World, 100);
	EXPECT_TRUE(Shots(S.m_World).empty());
	ASSERT_TRUE(S.m_World.TrySetSwitchState(2, 0, TILE_SWITCHOPEN, 0));
	Step(S.m_World, 101);
	const auto vShots = Shots(S.m_World);
	ASSERT_EQ(vShots.size(), 1u);
	EXPECT_EQ(vShots[0].m_SwitchNumber, 0);
	ASSERT_TRUE(S.m_World.TrySetSwitchState(2, 0, TILE_SWITCHCLOSE, 0));
	Step(S.m_World, 102);
	EXPECT_GT(pChar->m_FreezeTime, 0);
	EXPECT_TRUE(Shots(S.m_World).empty());
}

TEST(PracticeGuns, EntryVisualForkAndRestartKeepEveryPlatformOnTheOriginalSchedule)
{
	SScenario S;
	for(int X : {2, 4, 6, 8})
		S.m_Map.SetGameTile(X, 2, TILE_CP);
	S.m_World.m_PracticeGuns.Reset({700, 0});
	S.m_World.m_PracticeGuns.Add(vec2(80, 80), 0, 2, vec2(0, -4));
	auto *pLight = S.m_World.SpawnLight(vec2(144, 80), 0.0f, 96, 0, 0);
	pLight->m_CurveLength = 96;
	pLight->m_AngularSpeed = 0.01f;
	pLight->RefreshGeometry();
	CLaserData Dragger{};
	Dragger.m_From = Dragger.m_To = vec2(208, 80);
	Dragger.m_Owner = -1;
	S.m_World.SpawnDragger(20, Dragger);
	CPickupData Pickup{};
	Pickup.m_Pos = vec2(272, 80);
	Pickup.m_Type = POWERUP_WEAPON;
	Pickup.m_Subtype = WEAPON_SHOTGUN;
	S.m_World.SpawnPickup(21, Pickup);
	S.m_World.InitSwitchers(1);
	S.m_World.ApplySwitchState(1, 0, true, 110);

	// 服务器第 100 拍进入，预测第 104 拍；下一次移动仍应在进入后第 5 步。
	ASSERT_TRUE(QmPractice::TrySetWorldTick(S.m_World, QmPracticeClockTarget(104, S.m_World.GameTick())));
	ASSERT_EQ(S.m_World.GameTick(), 104);
	EXPECT_EQ(S.m_World.Switchers()[1].m_aEndTick[0], 114);
	CPredictionTestWorld Start;
	CPredictionTestWorld Visual;
	ASSERT_TRUE(Start.CopyWorldClean(&S.m_World));
	ASSERT_TRUE(Visual.CopyWorldClean(&S.m_World));
	CPredictionTestWorld Restart;
	ASSERT_TRUE(Restart.CopyWorldClean(&Start));
	ASSERT_TRUE(QmPractice::TrySetWorldTick(Restart, 200));
	EXPECT_EQ(Restart.Switchers()[1].m_aEndTick[0], 210);
	for(int StepIndex = 1; StepIndex <= 12; ++StepIndex)
	{
		const float Y = StepIndex < 5 ? 80.0f : (StepIndex < 12 ? 76.0f : 72.0f);
		for(CGameWorld *pWorld : {&S.m_World, &Visual, &Restart})
		{
			Step(*pWorld, pWorld->GameTick() + 1);
			EXPECT_EQ(pWorld->Switchers()[1].m_aStatus[0], StepIndex < 10);
			const vec2 GunPos(80, Y);
			EXPECT_EQ(VisibleGuns(*pWorld, GunPos, GunPos).size(), 1u) << StepIndex;
			for(const auto &[Type, X] : {std::pair{CGameWorld::ENTTYPE_LIGHT, 144}, std::pair{CGameWorld::ENTTYPE_DRAGGER, 208},
				    std::pair{CGameWorld::ENTTYPE_PICKUP, 272}})
			{
				CGameWorld::CEntityIterator It(pWorld, Type);
				const auto *pEntity = It.Next();
				ASSERT_NE(pEntity, nullptr);
				EXPECT_EQ(pEntity->GetPos(), vec2(X, Y)) << StepIndex;
			}
		}
	}
	const vec2 Origin(80, 80);
	EXPECT_EQ(VisibleGuns(Start, Origin, Origin).size(), 1u);
	EXPECT_EQ(Start.GameTick(), 104);
}

TEST(PracticeGuns, RebindingRebuildsOnlyDoorsAndRetainsTheRunningMechanisms)
{
	SScenario S;
	S.m_Map.SetGameTile(2, 2, ENTITY_OFFSET + ENTITY_DOOR);
	S.m_Map.SetGameTile(2, 3, ENTITY_OFFSET + ENTITY_LASER_SHORT);
	S.m_Map.SetGameTile(6, 2, ENTITY_OFFSET + ENTITY_LASER_STOP);
	S.m_Map.SetGameTile(6, 3, ENTITY_OFFSET + ENTITY_LASER_SHORT);
	S.m_Map.SetGameTile(10, 2, ENTITY_OFFSET + ENTITY_DRAGGER_WEAK);
	S.m_Map.SetGameTile(2, 8, ENTITY_OFFSET + ENTITY_HEALTH_1);
	S.m_Map.SetGameTile(6, 8, ENTITY_OFFSET + ENTITY_PLASMAF);
	S.m_World.m_PracticeGuns.Reset({700, 0});
	const vec2 Existing(104, 140);
	S.m_World.m_PracticeGuns.Add(Existing, 0, 2);
	SPracticeGunSettings Settings{};
	qm_map_mechanisms::SBuildOptions Options;
	Options.m_DoorsOnly = true;
	Options.m_RegisterDoorCollision = false;
	Options.m_pGunSettings = &Settings;
	int Next = 100;
	const auto Counts = qm_map_mechanisms::Build(S.m_World, Next, Options);
	EXPECT_EQ(Counts.m_Doors, 1);
	EXPECT_EQ(Counts.m_Lights, 0);
	EXPECT_EQ(Counts.m_Draggers, 0);
	EXPECT_EQ(Counts.m_Pickups, 0);
	EXPECT_EQ(Counts.m_Guns, 0);
	EXPECT_EQ(Next, 101);
	EXPECT_EQ(VisibleGuns(S.m_World, Existing, Existing).size(), 1u);
}

TEST(PracticeGuns, ForkPauseAndRewindKeepIndependentFireDeadlines)
{
	SScenario S;
	S.m_Map.SetGameTile(2, 2, ENTITY_OFFSET + ENTITY_PLASMAF);
	ASSERT_EQ(S.Build({700, 5}), 1);
	S.Add(0, 400);
	CPredictionTestWorld Entry, Visual;
	ASSERT_TRUE(Entry.CopyWorldClean(&S.m_World));
	Step(S.m_World, 100);
	ASSERT_TRUE(Visual.CopyWorldClean(&S.m_World));
	ASSERT_TRUE(QmPractice::TryShiftTicks(Visual, 200, {}));
	Step(Visual, 309);
	const auto vShifted = Shots(Visual);
	ASSERT_EQ(vShifted.size(), 1u);
	EXPECT_EQ(vShifted[0].m_StartTick, 300);
	Step(Visual, 310);
	EXPECT_EQ(Shots(Visual).size(), 2u);
	Step(S.m_World, 109);
	EXPECT_EQ(Shots(S.m_World).size(), 1u);
	Step(S.m_World, 110);
	EXPECT_EQ(Shots(S.m_World).size(), 2u);
	ASSERT_TRUE(S.m_World.CopyWorldClean(&Entry));
	EXPECT_TRUE(Shots(S.m_World).empty());
	Step(S.m_World, 100);
	EXPECT_EQ(Shots(S.m_World).size(), 1u);
	S.m_World.Clear();
	EXPECT_EQ(S.m_World.m_PracticeGuns.Size(), 0u);
}

TEST(PracticeGuns, MovingLauncherAndStaticBlocksSurviveIndependentForks)
{
	SScenario S;
	S.m_Map.SetGameTile(2, 2, TILE_CP);
	auto *pSwitch = static_cast<CSwitchTile *>(S.m_Map.GetData(1));
	pSwitch[2 * 16 + 2].m_Type = ENTITY_OFFSET + ENTITY_PLASMAF;
	for(int y = 10; y < 14; ++y)
		for(int x = 0; x < 16; ++x)
			S.m_Map.SetGameTile(x, y, ENTITY_OFFSET + ENTITY_PLASMA);
	ASSERT_EQ(S.Build({90, 3}), 65);
	S.Add(0, 152);
	CPredictionTestWorld Other;
	ASSERT_TRUE(Other.CopyWorldClean(&S.m_World));
	Step(S.m_World, 105);
	Step(Other, 106);
	const auto vMoved = Shots(S.m_World);
	const auto vStatic = Shots(Other);
	ASSERT_EQ(vMoved.size(), 1u);
	ASSERT_EQ(vStatic.size(), 1u);
	EXPECT_EQ(vMoved[0].m_From, vec2(80, 76));
	EXPECT_EQ(vStatic[0].m_From, vec2(80, 80));
}

TEST(PracticeGuns, MissingTargetRetiresProjectileWithoutAffectingOtherTeam)
{
	SScenario S;
	S.m_Map.SetGameTile(2, 2, ENTITY_OFFSET + ENTITY_PLASMA);
	ASSERT_EQ(S.Build(), 1);
	S.Add(0, 240);
	auto *pOther = S.Add(1, 400, 1);
	Step(S.m_World, 100);
	ASSERT_EQ(Shots(S.m_World).size(), 2u);
	S.m_World.GetCharacterById(0)->Destroy();
	Step(S.m_World, 101);
	const auto vShots = Shots(S.m_World);
	ASSERT_EQ(vShots.size(), 1u);
	EXPECT_EQ(vShots[0].m_Owner, 1);
	EXPECT_EQ(pOther->m_FreezeTime, 0);
}

TEST(PracticeGuns, FailedLaunchDoesNotConsumeCooldown)
{
	for(size_t Failure : {0u, 1u})
	{
		SScenario S;
		S.m_Map.SetGameTile(2, 2, ENTITY_OFFSET + ENTITY_PLASMA);
		ASSERT_EQ(S.Build(), 1);
		S.Add(0, 240);
		bool Triggered;
		{
			CPredictionAllocationFailure Fail(Failure);
			Step(S.m_World, 100);
			Triggered = Fail.Triggered();
		}
		ASSERT_TRUE(Triggered);
		EXPECT_TRUE(Shots(S.m_World).empty());
		Step(S.m_World, 101);
		EXPECT_EQ(Shots(S.m_World).size(), 1u);
	}
}

TEST(PracticeGuns, PartialSnapshotCannotMoveAStationaryGunOntoItsNeighbor)
{
	SScenario S;
	S.m_Map.SetGameTile(2, 2, ENTITY_OFFSET + ENTITY_PLASMAF);
	S.m_Map.SetGameTile(12, 2, ENTITY_OFFSET + ENTITY_PLASMAF);
	const vec2 Neighbor(400, 80);
	std::vector<qm_map_mechanisms::SSnapshotLaser> vVisible = {
		{Neighbor, Neighbor, -1, LASERTYPE_GUN, 0, false, 2},
	};
	ASSERT_EQ(S.Build({}, &vVisible), 2);
	S.Add(0, 240);
	Step(S.m_World, 100);
	const auto vShots = Shots(S.m_World);
	ASSERT_EQ(vShots.size(), 2u);
	EXPECT_EQ(vShots[0].m_From, vec2(80, 80));
	EXPECT_EQ(vShots[1].m_From, Neighbor);
	EXPECT_TRUE(vVisible[0].m_Used);
}

TEST(PracticeGuns, MovingGunOnlyAdoptsReachableSnapshotOfMatchingTypeAndKeepsVelocity)
{
	SScenario S;
	S.m_Map.SetGameTile(2, 9, TILE_CP);
	auto *pSwitch = static_cast<CSwitchTile *>(S.m_Map.GetData(1));
	pSwitch[9 * 16 + 2].m_Type = ENTITY_OFFSET + ENTITY_PLASMAF;
	const vec2 WrongType(80, 300);
	const vec2 WrongPath(83, 296);
	const vec2 Correct(80, 216);
	std::vector<qm_map_mechanisms::SSnapshotLaser> vVisible = {
		{WrongType, WrongType, -1, LASERTYPE_GUN, 0, false, 1},
		{WrongPath, WrongPath, -1, LASERTYPE_GUN, 0, false, 2},
		{Correct, Correct, -1, LASERTYPE_GUN, 0, false, 2},
	};
	ASSERT_EQ(S.Build({}, &vVisible), 1);
	EXPECT_FALSE(vVisible[0].m_Used);
	EXPECT_FALSE(vVisible[1].m_Used);
	EXPECT_TRUE(vVisible[2].m_Used);
	S.Add(0, 200);
	Step(S.m_World, 105);
	const auto vShots = Shots(S.m_World);
	ASSERT_EQ(vShots.size(), 1u);
	EXPECT_EQ(vShots[0].m_From, vec2(80, 212));
}

TEST(PracticeGuns, LongTrackFollowsTurnsAndFiresAlongTheRecoveredLeg)
{
	SScenario S;
	auto *pGame = static_cast<CTile *>(S.m_Map.GetData(0));
	auto *pSwitch = static_cast<CSwitchTile *>(S.m_Map.GetData(1));
	pSwitch[14 * 16 + 1].m_Type = ENTITY_OFFSET + ENTITY_PLASMAF;
	S.m_Map.SetGameTile(1, 14, TILE_CP);
	S.m_Map.SetGameTile(1, 1, TILE_CP);
	pGame[1 * 16 + 1].m_Flags = ROTATION_90;

	// 从 (48,464) 向上，首次进入转向格时 y=60。之后水平移动到 (464,60)。
	const vec2 Target(464, 60);
	std::vector<qm_map_mechanisms::SSnapshotLaser> vVisible = {
		{vec2(462, 60), {}, -1, LASERTYPE_GUN, 0, false, 2},
		{vec2(464, 64), {}, -1, LASERTYPE_GUN, 0, false, 2},
		{vec2(44, 60), {}, -1, LASERTYPE_GUN, 0, false, 2},
		{Target, Target, -1, LASERTYPE_GUN, 1, false, 2},
		{Target, Target, -1, LASERTYPE_GUN, 0, false, 1},
		{Target, Target, -1, LASERTYPE_GUN, 0, false, 2},
	};
	ASSERT_EQ(S.Build({}, &vVisible), 1);
	for(size_t i = 0; i + 1 < vVisible.size(); ++i)
		EXPECT_FALSE(vVisible[i].m_Used);
	EXPECT_TRUE(vVisible.back().m_Used);
	S.Add(0, 420);
	Step(S.m_World, 105);
	const auto vShots = Shots(S.m_World);
	ASSERT_EQ(vShots.size(), 1u);
	EXPECT_EQ(vShots.front().m_From, vec2(468, 60));
}

TEST(PracticeGuns, FastMoverKeepsItsStrideBeyondTheLastMapCell)
{
	SScenario S;
	S.m_Map.SetGameTile(2, 14, TILE_CP_F);
	auto *pSwitch = static_cast<CSwitchTile *>(S.m_Map.GetData(1));
	pSwitch[14 * 16 + 2].m_Type = ENTITY_OFFSET + ENTITY_PLASMAU;
	const vec2 Target(80, -64);
	std::vector<qm_map_mechanisms::SSnapshotLaser> vVisible = {
		{vec2(80, -60), {}, -1, LASERTYPE_GUN, 0, false, 0},
		{Target, Target, -1, LASERTYPE_GUN, 0, false, 0},
	};
	ASSERT_EQ(S.Build({700, 0}, &vVisible), 1);
	EXPECT_FALSE(vVisible.front().m_Used);
	EXPECT_TRUE(vVisible.back().m_Used);
	Step(S.m_World, 105);
	const vec2 Moved(80, -80);
	EXPECT_EQ(VisibleGuns(S.m_World, Moved, Moved).size(), 1u);
}

TEST(PracticeGuns, TrackMayJoinACycleThatNeverRevisitsTheOrigin)
{
	SScenario S;
	auto *pGame = static_cast<CTile *>(S.m_Map.GetData(0));
	auto *pSwitch = static_cast<CSwitchTile *>(S.m_Map.GetData(1));
	pSwitch[14 * 16 + 1].m_Type = ENTITY_OFFSET + ENTITY_PLASMA;
	for(const auto &[Index, Flags] : {std::pair{14 * 16 + 1, ROTATION_0}, std::pair{1 * 16 + 1, ROTATION_90},
		     std::pair{1 * 16 + 14, ROTATION_180}, std::pair{14 * 16 + 14, ROTATION_270}})
	{
		pGame[Index].m_Index = TILE_CP;
		pGame[Index].m_Flags = Flags;
	}
	// 首次上行 x=48；绕一圈后上行 x=60，之后每圈都经过同一落点。
	const vec2 Target(60, 84);
	std::vector<qm_map_mechanisms::SSnapshotLaser> vVisible = {
		{Target, Target, -1, LASERTYPE_GUN, 0, false, 3},
		{vec2(64, 84), {}, -1, LASERTYPE_GUN, 0, false, 3},
	};
	ASSERT_EQ(S.Build({700, 0}, &vVisible), 1);
	EXPECT_TRUE(vVisible.front().m_Used);
	EXPECT_FALSE(vVisible.back().m_Used);
	Step(S.m_World, 105);
	const vec2 Moved(60, 80);
	EXPECT_EQ(VisibleGuns(S.m_World, Moved, Moved).size(), 1u);
}

TEST(PracticeGuns, ExactStationaryPlacementWinsBeforeAnEarlierMoverCanClaimIt)
{
	SScenario S;
	auto *pGame = static_cast<CTile *>(S.m_Map.GetData(0));
	auto *pSwitch = static_cast<CSwitchTile *>(S.m_Map.GetData(1));
	pSwitch[3 * 16 + 2].m_Type = ENTITY_OFFSET + ENTITY_PLASMAF;
	pSwitch[9 * 16 + 2].m_Type = ENTITY_OFFSET + ENTITY_PLASMAF;
	S.m_Map.SetGameTile(2, 3, TILE_CP);
	pGame[3 * 16 + 2].m_Flags = ROTATION_180;
	const vec2 Stationary(80, 304);
	const vec2 Moving(80, 432);
	std::vector<qm_map_mechanisms::SSnapshotLaser> vVisible = {
		{Stationary, Stationary, -1, LASERTYPE_GUN, 0, false, 2},
		{Moving, Moving, -1, LASERTYPE_GUN, 0, false, 2},
	};
	ASSERT_EQ(S.Build({700, 0}, &vVisible), 2);
	EXPECT_TRUE(vVisible.front().m_Used);
	EXPECT_TRUE(vVisible.back().m_Used);
	Step(S.m_World, 105);
	const auto vGuns = VisibleGuns(S.m_World, vec2(0, 0), vec2(512, 512));
	ASSERT_EQ(vGuns.size(), 2u);
	EXPECT_EQ(vGuns[0].m_To, Stationary);
	EXPECT_EQ(vGuns[1].m_To, vec2(80, 436));
}

TEST(PracticeGuns, TwoMovingLaunchersCannotClaimTheSameAmbiguousSnapshot)
{
	SScenario S;
	auto *pSwitch = static_cast<CSwitchTile *>(S.m_Map.GetData(1));
	for(int Y : {4, 13})
	{
		S.m_Map.SetGameTile(2, Y, TILE_CP);
		pSwitch[Y * 16 + 2].m_Type = ENTITY_OFFSET + ENTITY_PLASMAF;
	}
	const vec2 Target(80, 96);
	std::vector<qm_map_mechanisms::SSnapshotLaser> vVisible = {{Target, Target, -1, LASERTYPE_GUN, 0, false, 2}};
	ASSERT_EQ(S.Build({700, 0}, &vVisible), 2);
	EXPECT_FALSE(vVisible.front().m_Used);
	const auto vGuns = VisibleGuns(S.m_World, vec2(0, 0), vec2(512, 512));
	ASSERT_EQ(vGuns.size(), 2u);
	EXPECT_EQ(vGuns[0].m_To, vec2(80, 432));
	EXPECT_EQ(vGuns[1].m_To, vec2(80, 144));
}

TEST(PracticeGuns, OneMoverWithConflictingSnapshotsKeepsItsMapOrigin)
{
	SScenario S;
	S.m_Map.SetGameTile(2, 9, TILE_CP);
	auto *pSwitch = static_cast<CSwitchTile *>(S.m_Map.GetData(1));
	pSwitch[9 * 16 + 2].m_Type = ENTITY_OFFSET + ENTITY_PLASMAF;
	std::vector<qm_map_mechanisms::SSnapshotLaser> vVisible = {
		{vec2(80, 80), {}, -1, LASERTYPE_GUN, 0, false, 2},
		{vec2(80, 100), {}, -1, LASERTYPE_GUN, 0, false, 2},
	};
	ASSERT_EQ(S.Build({700, 0}, &vVisible), 1);
	EXPECT_FALSE(vVisible.front().m_Used);
	EXPECT_FALSE(vVisible.back().m_Used);
	const vec2 Origin(80, 304);
	EXPECT_EQ(VisibleGuns(S.m_World, Origin, Origin).size(), 1u);
}

TEST(PracticeGuns, ReturningAlongTheSameLineDoesNotInventAHeading)
{
	SScenario S;
	auto *pGame = static_cast<CTile *>(S.m_Map.GetData(0));
	auto *pSwitch = static_cast<CSwitchTile *>(S.m_Map.GetData(1));
	pSwitch[9 * 16 + 2].m_Type = ENTITY_OFFSET + ENTITY_PLASMAF;
	S.m_Map.SetGameTile(2, 9, TILE_CP);
	S.m_Map.SetGameTile(2, 1, TILE_CP);
	pGame[1 * 16 + 2].m_Flags = ROTATION_180;
	const vec2 Crossing(80, 140);
	std::vector<qm_map_mechanisms::SSnapshotLaser> vVisible = {{Crossing, Crossing, -1, LASERTYPE_GUN, 0, false, 2}};
	ASSERT_EQ(S.Build({700, 0}, &vVisible), 1);
	EXPECT_FALSE(vVisible.front().m_Used);
	Step(S.m_World, 105);
	const vec2 Moved(80, 300);
	EXPECT_EQ(VisibleGuns(S.m_World, Moved, Moved).size(), 1u);
}

TEST(PracticeGuns, MatchingAnExactSubtypeLeavesTheLegacySnapshotForTheOtherLayer)
{
	SScenario S;
	S.m_Map.SetGameTile(2, 2, ENTITY_OFFSET + ENTITY_PLASMAF);
	auto *pSwitch = static_cast<CSwitchTile *>(S.m_Map.GetData(1));
	pSwitch[2 * 16 + 2].m_Type = ENTITY_OFFSET + ENTITY_PLASMAU;
	const vec2 Shared(80, 80);
	std::vector<qm_map_mechanisms::SSnapshotLaser> vVisible = {
		{Shared, Shared, -1, LASERTYPE_GUN, 0, false, -1},
		{Shared, Shared, -1, LASERTYPE_GUN, 0, false, 2},
	};
	ASSERT_EQ(S.Build({700, 0}, &vVisible), 2);
	EXPECT_TRUE(vVisible.front().m_Used);
	EXPECT_TRUE(vVisible.back().m_Used);
	const auto vGuns = VisibleGuns(S.m_World, Shared, Shared);
	ASSERT_EQ(vGuns.size(), 2u);
	EXPECT_EQ(vGuns[0].m_Subtype, 0);
	EXPECT_EQ(vGuns[1].m_Subtype, 2);
}

TEST(PracticeGuns, DisabledLaunchersKeepTheirOwnLaserAppearanceAndSwitch)
{
	SScenario S;
	auto *pSwitch = static_cast<CSwitchTile *>(S.m_Map.GetData(1));
	pSwitch[2 * 16 + 2].m_Type = ENTITY_OFFSET + ENTITY_PLASMAE;
	pSwitch[2 * 16 + 2].m_Number = 2;
	ASSERT_EQ(S.Build({700, 0}), 1);
	S.Add(0, 240);
	Step(S.m_World, 101);
	EXPECT_TRUE(Shots(S.m_World).empty());
	const auto vGuns = VisibleGuns(S.m_World, vec2(80, 80), vec2(80, 80));
	ASSERT_EQ(vGuns.size(), 1u);
	const auto &Gun = vGuns.front();
	EXPECT_EQ(Gun.m_From, vec2(80, 80));
	EXPECT_EQ(Gun.m_To, Gun.m_From);
	EXPECT_EQ(Gun.m_StartTick, 98);
	EXPECT_TRUE(Gun.m_ExtraInfo);
	EXPECT_EQ(Gun.m_Owner, -1);
	EXPECT_EQ(Gun.m_Type, LASERTYPE_GUN);
	EXPECT_EQ(Gun.m_SwitchNumber, 2);
	EXPECT_EQ(Gun.m_Subtype, 1);
	EXPECT_TRUE(Gun.m_Predict);
}

TEST(PracticeGuns, VisibleLaunchersKeepServerOrderAcrossCulledBlocksAndReset)
{
	SScenario S;
	auto &Guns = S.m_World.m_PracticeGuns;
	const vec2 Min(80, 80);
	const vec2 Max(112, 112);
	EXPECT_TRUE(VisibleGuns(S.m_World, Min, Max).empty());
	Guns.Add(Min, 0, 0);
	for(int i = 0; i < 63; ++i)
		Guns.Add(vec2(240, 240), 0, 1);
	Guns.Add(Max, 0, 2);
	Guns.Add(Min, 0, 3);
	const auto vGuns = VisibleGuns(S.m_World, Min, Max);
	ASSERT_EQ(vGuns.size(), 3u);
	EXPECT_EQ(vGuns[0].m_Subtype, 3);
	EXPECT_EQ(vGuns[1].m_Subtype, 2);
	EXPECT_EQ(vGuns[2].m_Subtype, 0);
	Guns.Reset({});
	EXPECT_TRUE(VisibleGuns(S.m_World, Min, Max).empty());
}

TEST(PracticeGuns, MovingLauncherLeavesInitialBoundsOnlyInSteppedWorld)
{
	SScenario S;
	S.m_Map.SetGameTile(2, 2, TILE_CP);
	auto *pSwitch = static_cast<CSwitchTile *>(S.m_Map.GetData(1));
	pSwitch[2 * 16 + 2].m_Type = ENTITY_OFFSET + ENTITY_PLASMAF;
	ASSERT_EQ(S.Build({700, 0}), 1);
	CPredictionTestWorld Other;
	ASSERT_TRUE(Other.CopyWorldClean(&S.m_World));
	Step(S.m_World, 105);
	const vec2 Initial(80, 80);
	const vec2 Moved(80, 76);
	const auto vGuns = VisibleGuns(S.m_World, Moved, Moved);
	ASSERT_EQ(vGuns.size(), 1u);
	EXPECT_EQ(vGuns.front().m_To, Moved);
	EXPECT_TRUE(VisibleGuns(S.m_World, Initial, Initial).empty());
	EXPECT_TRUE(VisibleGuns(Other, Moved, Moved).empty());
	EXPECT_EQ(VisibleGuns(Other, Initial, Initial).size(), 1u);
}

TEST(PracticeGuns, SeparatedLocalAndDummyKeepStrictRangeAndLauncherOrder)
{
	SScenario S;
	auto &Guns = S.m_World.m_PracticeGuns;
	Guns.Reset({32, 3});
	Guns.Add(vec2(139, 80), 0, 1);
	Guns.Add(vec2(140, 80), 0, 2);
	for(int i = 0; i < 62; ++i)
		Guns.Add(vec2(240, 80), 0, 3);
	Guns.Add(vec2(372, 80), 0, 2);
	Guns.Add(vec2(373, 80), 0, 1);
	S.Add(0, 80);
	S.Add(1, 432);
	Step(S.m_World, 100);
	const auto vShots = Shots(S.m_World);
	ASSERT_EQ(vShots.size(), 2u);
	EXPECT_EQ(vShots[0].m_From, vec2(139, 80));
	EXPECT_EQ(vShots[0].m_Owner, 0);
	EXPECT_EQ(vShots[1].m_From, vec2(373, 80));
	EXPECT_EQ(vShots[1].m_Owner, 1);
}

TEST(PracticeGuns, EqualDistancesAndZeroUseServerEntityOrder)
{
	SScenario S;
	auto &Guns = S.m_World.m_PracticeGuns;
	Guns.Reset({100, 3});
	Guns.Add(vec2(120, 80), 0, 2);
	Guns.Add(vec2(160, 80), 0, 2);
	S.Add(0, 80);
	S.Add(1, 160);
	Step(S.m_World, 100);
	const auto vShots = Shots(S.m_World);
	ASSERT_EQ(vShots.size(), 2u);
	// 编号 1 在实体链首，等距时保留。距离为零时服务端仍让下一名队友替换。
	EXPECT_EQ(vShots[0].m_From, vec2(120, 80));
	EXPECT_EQ(vShots[0].m_Owner, 1);
	EXPECT_EQ(vShots[1].m_From, vec2(160, 80));
	EXPECT_EQ(vShots[1].m_Owner, 0);
}

TEST(PracticeGuns, ThirdCharacterRemainsEligibleOutsideFirstTwoWindows)
{
	SScenario S;
	auto &Guns = S.m_World.m_PracticeGuns;
	Guns.Reset({32, 3});
	Guns.Add(vec2(96, 80), 0, 2);
	for(int i = 0; i < 63; ++i)
		Guns.Add(vec2(240, 80), 0, 2);
	S.Add(0, 80);
	S.Add(1, 384);
	S.Add(2, 448);
	Step(S.m_World, 100);
	const auto vShots = Shots(S.m_World);
	ASSERT_EQ(vShots.size(), 1u);
	EXPECT_EQ(vShots[0].m_From, vec2(96, 80));
	EXPECT_EQ(vShots[0].m_Owner, 0);
}

TEST(PracticeGuns, AddingALauncherToOneForkKeepsExistingCooldownOnTheOldGun)
{
	SScenario S;
	S.m_World.m_PracticeGuns.Reset({500, 5});
	S.m_World.m_PracticeGuns.Add(vec2(80, 80), 0, 2);
	S.Add(0, 180);
	Step(S.m_World, 100);
	auto *pShot = CGameWorld::CEntityIterator(&S.m_World, CGameWorld::ENTTYPE_PLASMA).Next();
	ASSERT_NE(pShot, nullptr);
	pShot->Destroy();
	CPredictionTestWorld Fork;
	ASSERT_TRUE(Fork.CopyWorldClean(&S.m_World));
	Fork.m_PracticeGuns.Add(vec2(240, 80), 0, 2);
	Step(S.m_World, 101);
	Step(Fork, 101);
	EXPECT_TRUE(Shots(S.m_World).empty());
	const auto vNew = Shots(Fork);
	ASSERT_EQ(vNew.size(), 1u);
	EXPECT_EQ(vNew[0].m_From, vec2(240, 80));
	auto *pNewShot = CGameWorld::CEntityIterator(&Fork, CGameWorld::ENTTYPE_PLASMA).Next();
	ASSERT_NE(pNewShot, nullptr);
	pNewShot->Destroy();
	Step(Fork, 110);
	const auto vOld = Shots(Fork);
	ASSERT_EQ(vOld.size(), 1u);
	EXPECT_EQ(vOld[0].m_From, vec2(80, 80));
}

TEST(PracticeGuns, FailedBlockAppendCanRetryAtAnotherPositionWithoutAStaleBound)
{
	SScenario S;
	for(int i = 0; i < 32; ++i)
		S.m_World.m_PracticeGuns.Add(vec2(240, 80), 0, 1);
	const vec2 Retry(112, 80);
	bool SawFailure = false;
	bool ReachedSuccess = false;
	for(size_t Index = 0; Index < 12; ++Index)
	{
		CPredictionTestWorld Fork;
		ASSERT_TRUE(Fork.CopyWorldClean(&S.m_World));
		bool Added = false;
		bool Triggered;
		{
			CPredictionAllocationFailure Failure(Index);
			try
			{
				Fork.m_PracticeGuns.Add(vec2(16, 80), 0, 2);
				Added = true;
			}
			catch(const std::bad_alloc &)
			{
			}
			Triggered = Failure.Triggered();
		}
		if(Added)
		{
			EXPECT_FALSE(Triggered);
			ReachedSuccess = true;
			break;
		}
		ASSERT_TRUE(Triggered);
		SawFailure = true;
		EXPECT_EQ(Fork.m_PracticeGuns.Size(), 32u);
		Fork.m_PracticeGuns.Add(Retry, 0, 3);
		const auto vGuns = VisibleGuns(Fork, Retry, Retry);
		ASSERT_EQ(vGuns.size(), 1u);
		EXPECT_EQ(vGuns[0].m_Subtype, 3);
		EXPECT_TRUE(VisibleGuns(S.m_World, Retry, Retry).empty());
	}
	EXPECT_TRUE(SawFailure);
	EXPECT_TRUE(ReachedSuccess);
}
