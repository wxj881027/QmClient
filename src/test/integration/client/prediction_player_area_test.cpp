#include <engine/shared/config.h>

#include <game/client/prediction/entities/dragger.h>
#include <game/collision.h>
#include <game/layers.h>
#include <game/player_area_index.h>

#include <gtest/gtest.h>
#include <test/support/prediction_collision_map.h>
#include <test/support/prediction_world.h>

#include <limits>
#include <utility>

namespace
{
	class CPlayerAreaWorld
	{
		CPredictionCollisionMap m_Map;
		CLayers m_Layers;
		CCollision m_Collision;

	public:
		CPredictionTestWorld m_Direct;
		CPredictionTestWorld m_Indexed;

		explicit CPlayerAreaWorld(bool DeathTile = false)
		{
			if(DeathTile)
				m_Map.SetGameTile(2, 2, TILE_DEATH);
			m_Layers.Init(&m_Map, false);
			m_Collision.Init(&m_Layers);
			m_Direct.Init(&m_Collision, m_Direct.TuningList(), nullptr);
			m_Direct.m_WorldConfig.m_PredictDDRace = DeathTile;
			m_Direct.m_WorldConfig.m_PredictTiles = DeathTile;
			m_Direct.m_WorldConfig.m_PredictDeath = DeathTile;
			auto &Tuning = *m_Direct.TuningList();
			Tuning.m_Gravity = 0.0f;
			Tuning.m_AirFriction = 1.0f;
			Tuning.m_VelrampStart = 100000.0f;
		}

		void Add(int Id, int X, int Y, int Velocity = 0, int Hook = HOOK_IDLE, int Target = -1)
		{
			CNetObj_Character Data{};
			Data.m_X = X;
			Data.m_Y = Y;
			Data.m_VelX = Velocity * 256;
			Data.m_HookState = Hook;
			Data.m_HookX = X + 42;
			Data.m_HookY = Y;
			Data.m_HookDx = 256;
			Data.m_HookedPlayer = Target;
			Data.m_Weapon = WEAPON_HAMMER;
			Data.m_Health = 10;
			m_Direct.Teams()->Team(Id, TEAM_FLOCK);
			m_Direct.InsertEntity(new CCharacter(&m_Direct, Id, &Data), true);
		}

		void Pad()
		{
			for(int Id = 20; Id < 40; ++Id)
			{
				Add(Id, 448, 448);
				m_Direct.GetCharacterById(Id)->SetPredictedDead(true);
			}
		}

		void CompareTick()
		{
			++m_Direct.m_GameTick;
			++m_Indexed.m_GameTick;
			m_Direct.Tick();
			m_Indexed.Tick();
			for(int Id : m_Direct.CharacterIds())
			{
				SCOPED_TRACE(Id);
				const auto &A = *m_Direct.GetCharacterById(Id)->Core();
				ASSERT_NE(m_Indexed.GetCharacterById(Id), nullptr);
				const auto &B = *m_Indexed.GetCharacterById(Id)->Core();
				EXPECT_EQ(m_Direct.GetCharacterById(Id)->IsPredictedDead(), m_Indexed.GetCharacterById(Id)->IsPredictedDead());
				EXPECT_EQ(m_Direct.GetAliveCharacterById(Id) != nullptr, m_Indexed.GetAliveCharacterById(Id) != nullptr);
				EXPECT_EQ(A.m_Pos, B.m_Pos);
				EXPECT_EQ(A.m_Vel, B.m_Vel);
				EXPECT_EQ(A.m_HookPos, B.m_HookPos);
				EXPECT_EQ(A.HookedPlayer(), B.HookedPlayer());
				EXPECT_EQ(A.m_TriggeredEvents, B.m_TriggeredEvents);
				EXPECT_EQ(A.m_AttachedPlayers, B.m_AttachedPlayers);
			}
		}
	};
}

TEST(PredictionPlayerArea, LaterMoverHitsAnAlreadyQuantizedCharacterAcrossACellBoundary)
{
	CPlayerAreaWorld World;
	// 先移动的高编号角色跨过横坐标 128，后移动的角色扫过范围完全不覆盖原格。
	World.Add(92, 118, 96, 21);
	World.Add(1, 181, 96, -20);
	World.Pad();
	// 外部角色链走直接路径，复制后的内部链走按编号筛选的路径。
	ASSERT_TRUE(World.m_Indexed.CopyWorldClean(&World.m_Direct));
	World.CompareTick();
	EXPECT_EQ(World.m_Indexed.GetCharacterById(92)->Core()->m_Pos.x, 139.0f);
	EXPECT_GT(World.m_Indexed.GetCharacterById(1)->Core()->m_Pos.x, 161.0f);
}

TEST(PredictionPlayerArea, EqualHookCandidatesUsePlayerOrderAndDistantHookKeepsPulling)
{
	for(bool Independent : {false, true})
	{
		SCOPED_TRACE(Independent);
		CPlayerAreaWorld World;
		World.m_Direct.m_WorldConfig.m_NoWeakHookAndBounce = Independent;
		World.Add(100, 188, 128);
		World.Add(7, 188, 128);
		World.Add(3, 64, 128, 0, HOOK_FLYING);
		World.Add(89, 352, 300);
		World.Add(2, 64, 300, 0, HOOK_GRABBED, 89);
		World.Pad();
		ASSERT_TRUE(World.m_Indexed.CopyWorldClean(&World.m_Direct));
		World.CompareTick();
		EXPECT_EQ(World.m_Indexed.GetCharacterById(3)->Core()->HookedPlayer(), 7);
		EXPECT_LT(World.m_Indexed.GetCharacterById(89)->Core()->m_Vel.x, 0.0f);
		for(int Step = 0; Step < 12; ++Step)
			World.CompareTick();
	}
}

TEST(PredictionPlayerArea, ReorderedCrowdRemainsIdenticalToDirectPhysics)
{
	CPlayerAreaWorld World;
	for(int Rank = 0; Rank < MAX_CLIENTS; ++Rank)
	{
		const int Id = (Rank * 37 + 11) % MAX_CLIENTS;
		World.Add(Id, 40 + (Rank % 16) * 28, 54 + (Rank / 16) * 31, Id % 15 - 7, Id % 9 ? HOOK_IDLE : HOOK_FLYING);
		if(Id % 6 == 0)
			World.m_Direct.Teams()->Team(Id, 1);
	}
	ASSERT_TRUE(World.m_Indexed.CopyWorldClean(&World.m_Direct));
	for(int Step = 0; Step < 15; ++Step)
	{
		SCOPED_TRACE(Step);
		World.CompareTick();
	}
}

TEST(PredictionPlayerArea, LongSweepsAndInvalidBoundsCannotExcludePlayersOrReviveMissingSlots)
{
	CPlayerAreaIndex Index;
	ASSERT_TRUE(Index.Include(7, vec2(-129, -128)));
	ASSERT_TRUE(Index.Include(12, vec2(700, 1200)));
	ASSERT_TRUE(Index.Include(100, vec2(1000, 1000)));
	CClientIdSet Players;
	Players.insert(7);
	Players.insert(100);
	EXPECT_EQ(Index.Narrow(Players, vec2(-3000, -200), vec2(3000, 2000)), Players);
	EXPECT_EQ(Index.Narrow(Players, vec2(0, 0), vec2(std::numeric_limits<float>::infinity(), 0)), Players);
	const auto Near = Index.Narrow(Players, vec2(-129, -128), vec2(-129, -128), 12);
	EXPECT_TRUE(Near.contains(7));
	EXPECT_FALSE(Near.contains(12));
	EXPECT_FALSE(Near.contains(100));
	ASSERT_TRUE(Index.Include(100, vec2(-129, -128)));
	EXPECT_EQ(Index.Narrow(Players, vec2(-129, -128), vec2(-129, -128)), Players);
}

TEST(PredictionPlayerArea, DeathTileReleasesSweepWithinSameTickWithoutLosingCameraObject)
{
	for(bool Independent : {false, true})
	{
		SCOPED_TRACE(Independent);
		CPlayerAreaWorld World(true);
		World.m_Direct.m_WorldConfig.m_NoWeakHookAndBounce = Independent;
		World.Add(87, 80, 80);
		World.Add(3, 145, 80, -80);
		World.Pad();
		ASSERT_TRUE(World.m_Indexed.CopyWorldClean(&World.m_Direct));
		World.CompareTick();
		for(auto *pWorld : {&World.m_Direct, &World.m_Indexed})
		{
			auto *pDead = pWorld->GetCharacterById(87);
			ASSERT_NE(pDead, nullptr);
			EXPECT_TRUE(pDead->IsPredictedDead());
			EXPECT_TRUE(pWorld->CharacterIds().contains(87));
			EXPECT_EQ(pWorld->GetAliveCharacterById(87), nullptr);
			EXPECT_EQ(pWorld->m_Core.m_apCharacters[87], nullptr);
			EXPECT_EQ(pDead->Core()->m_Pos, vec2(80, 80));
			EXPECT_EQ(pWorld->GetCharacterById(3)->Core()->m_Pos, vec2(65, 80));
		}
	}
}

TEST(PredictionPlayerArea, MissingPhysicalSlotCannotCatchHookOrPushNeighbour)
{
	CPlayerAreaWorld World;
	World.Add(87, 144, 128);
	World.Add(7, 188, 128);
	World.Add(3, 64, 128, 0, HOOK_FLYING);
	World.Add(9, 192, 300);
	World.Add(8, 216, 300);
	World.m_Direct.GetCharacterById(87)->SetPredictedDead(true);
	World.m_Direct.GetCharacterById(8)->SetPredictedDead(true);
	World.Pad();
	ASSERT_TRUE(World.m_Indexed.CopyWorldClean(&World.m_Direct));
	World.CompareTick();
	const auto *pHooker = World.m_Indexed.GetCharacterById(3);
	ASSERT_NE(pHooker, nullptr);
	EXPECT_EQ(pHooker->Core()->HookedPlayer(), 7);
	EXPECT_TRUE(World.m_Indexed.GetCharacterById(7)->Core()->m_AttachedPlayers.contains(3));
	EXPECT_TRUE(World.m_Indexed.GetCharacterById(87)->Core()->m_AttachedPlayers.empty());
	EXPECT_EQ(World.m_Indexed.GetCharacterById(9)->Core()->m_Pos, vec2(192, 300));
	EXPECT_EQ(World.m_Indexed.GetCharacterById(9)->Core()->m_Vel, vec2(0, 0));
}

TEST(PredictionPlayerArea, HeldHookRetractsOnHookersOwnStepAndCannotPullAfterDeath)
{
	for(bool Independent : {false, true})
		for(bool TargetFirst : {false, true})
		{
			SCOPED_TRACE(Independent);
			SCOPED_TRACE(TargetFirst);
			CPlayerAreaWorld World(true);
			World.m_Direct.m_WorldConfig.m_NoWeakHookAndBounce = Independent;
			if(TargetFirst)
				World.Add(87, 80, 80);
			World.Add(1, 208, 80, 0, HOOK_GRABBED, 87);
			if(!TargetFirst)
				World.Add(87, 80, 80);
			World.Pad();
			ASSERT_TRUE(World.m_Indexed.CopyWorldClean(&World.m_Direct));
			World.CompareTick();
			const auto *pHooker = World.m_Indexed.GetCharacterById(1);
			const auto *pTarget = World.m_Indexed.GetCharacterById(87);
			ASSERT_NE(pHooker, nullptr);
			ASSERT_NE(pTarget, nullptr);
			ASSERT_TRUE(pTarget->IsPredictedDead());
			EXPECT_TRUE(pTarget->Core()->m_AttachedPlayers.empty());
			// 分开 PreTick 时，本拍的挂接检查已先于死亡执行，但死亡后的拉力仍必须跳过。
			EXPECT_EQ(pHooker->Core()->HookedPlayer(), TargetFirst && !Independent ? -1 : 87);
			if(TargetFirst)
				EXPECT_FLOAT_EQ(pHooker->Core()->m_Vel.x, 0.0f);
			else
				EXPECT_LT(pHooker->Core()->m_Vel.x, 0.0f);
			World.CompareTick();
			EXPECT_EQ(pHooker->Core()->HookedPlayer(), -1);
			EXPECT_EQ(pHooker->Core()->m_HookState, HOOK_RETRACTED);
		}
}

TEST(PredictionPlayerArea, RestoredTargetOnlyReconnectsHooksThatAreStillHeld)
{
	CPlayerAreaWorld World;
	World.Add(87, 196, 80);
	World.Add(4, 64, 80, 0, HOOK_GRABBED, 87);
	World.Add(6, 324, 80, 0, HOOK_GRABBED, 87);
	auto *pTarget = World.m_Direct.GetCharacterById(87);
	ASSERT_TRUE(pTarget->Core()->m_AttachedPlayers.contains(4));
	ASSERT_TRUE(pTarget->Core()->m_AttachedPlayers.contains(6));
	pTarget->SetPredictedDead(true);
	World.m_Direct.GetCharacterById(4)->ReleaseHook();
	pTarget->SetPredictedDead(false);
	ASSERT_EQ(World.m_Direct.GetAliveCharacterById(87), pTarget);
	EXPECT_FALSE(pTarget->Core()->m_AttachedPlayers.contains(4));
	EXPECT_TRUE(pTarget->Core()->m_AttachedPlayers.contains(6));
	World.Pad();
	ASSERT_TRUE(World.m_Indexed.CopyWorldClean(&World.m_Direct));
	World.CompareTick();
	EXPECT_GT(pTarget->Core()->m_Vel.x, 0.0f);
}

TEST(PredictionPlayerArea, StaleCopyCannotAlterRegisteredTeamOrHookWhenDeathChanges)
{
	CPlayerAreaWorld World;
	World.Add(2, 224, 128);
	World.Add(7, 96, 128, 0, HOOK_GRABBED, 2);
	auto *pOriginal = World.m_Direct.GetCharacterById(7);
	auto *pTarget = World.m_Direct.GetCharacterById(2);
	ASSERT_TRUE(pTarget->Core()->m_AttachedPlayers.contains(7));
	pOriginal->SetSolo(true);
	{
		CCharacter Detached(*pOriginal);
		Detached.SetPredictedDead(true);
		EXPECT_TRUE(pTarget->Core()->m_AttachedPlayers.contains(7));
		EXPECT_EQ(World.m_Direct.GetAliveCharacterById(7), pOriginal);
		Detached.SetPredictedDead(false);
		EXPECT_EQ(World.m_Direct.m_Core.m_apCharacters[7], pOriginal->Core());
		EXPECT_TRUE(World.m_Direct.Teams()->GetSolo(7));
	}
	World.Add(7, 172, 128, 0, HOOK_GRABBED, 2);
	auto *pReplacement = World.m_Direct.GetCharacterById(7);
	ASSERT_NE(pOriginal, pReplacement);
	pOriginal->SetPredictedDead(true);
	pOriginal->SetPredictedDead(false);
	EXPECT_EQ(World.m_Direct.GetAliveCharacterById(7), pReplacement);
	EXPECT_EQ(World.m_Direct.m_Core.m_apCharacters[7], pReplacement->Core());
	EXPECT_TRUE(pTarget->Core()->m_AttachedPlayers.contains(7));
}

TEST(PredictionPlayerArea, DraggerDropsDeadTargetBetweenSearchesAndFindsRestoredTarget)
{
	struct SRange
	{
		int m_Previous = std::exchange(g_Config.m_SvDraggerRange, 320);
		~SRange() { g_Config.m_SvDraggerRange = m_Previous; }
	} Range;
	CPlayerAreaWorld World;
	World.Add(1, 208, 80);
	auto &Live = World.m_Direct;
	auto *pTarget = Live.GetCharacterById(1);
	CLaserData Data{};
	Data.m_From = vec2(80, 80);
	Data.m_To = pTarget->GetPos();
	Data.m_Owner = 1;
	Data.m_Type = LASERTYPE_DRAGGER;
	Live.SpawnDragger(13, Data);
	auto *pDragger = static_cast<CDragger *>(Live.GetEntity(13, CGameWorld::ENTTYPE_DRAGGER));
	ASSERT_NE(pDragger, nullptr);
	pTarget->SetPredictedDead(true);
	ASSERT_TRUE(pDragger->RenderData(TEAM_FLOCK));
	EXPECT_EQ(pDragger->RenderData(TEAM_FLOCK)->m_Owner, -1);
	Live.m_GameTick = 101;
	ASSERT_FALSE(Live.IsMoverTick());
	Live.Tick();
	EXPECT_EQ(pTarget->Core()->m_Vel, vec2(0, 0));
	EXPECT_EQ(Live.FindFirstCharacterInRadius(1, Data.m_From, 320).m_pCharacter, nullptr);
	pTarget->SetPredictedDead(false);
	Live.m_GameTick = 105;
	ASSERT_TRUE(Live.IsMoverTick());
	Live.Tick();
	EXPECT_LT(pTarget->Core()->m_Vel.x, 0.0f);
	ASSERT_TRUE(pDragger->RenderData(TEAM_FLOCK));
	EXPECT_EQ(pDragger->RenderData(TEAM_FLOCK)->m_Owner, 1);
}
