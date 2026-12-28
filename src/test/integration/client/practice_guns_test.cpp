#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/client/components/qmclient/map_mechanism_builder.h>
#include <game/client/components/qmclient/practice_tick_shift.h>
#include <game/client/prediction/entities/plasma.h>
#include <game/collision.h>
#include <game/layers.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>
#include <test/support/prediction_collision_map.h>
#include <test/support/prediction_world.h>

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

		int Build(const SPracticeGunSettings &Settings = {})
		{
			int Next = 1000;
			qm_map_mechanisms::SBuildOptions Options;
			Options.m_pGunSettings = &Settings;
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
