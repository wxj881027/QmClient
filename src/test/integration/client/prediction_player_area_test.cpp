#include <engine/shared/config.h>

#include <game/client/prediction/entities/dragger.h>
#include <game/client/prediction/qpi_branch.h>
#include <game/client/prediction/qpi_frame.h>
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

TEST(PredictionPlayerArea, HookReplacedByCloserTargetCannotPullASeparateContactGroupIntoThePreview)
{
	for(bool Independent : {false, true})
	{
		SCOPED_TRACE(Independent);
		CPlayerAreaWorld World;
		World.m_Direct.m_WorldConfig.m_NoWeakHookAndBounce = Independent;
		// 钩头从 106 飞向 186。先试到 1，再被更近的 64 替代。1 和 2 之间还有真实推挤。
		World.Add(0, 64, 128, 0, HOOK_FLYING);
		World.Add(1, 193, 128);
		World.Add(2, 215, 128);
		World.Add(64, 132, 128);
		World.m_Direct.GetCharacterById(0)->m_IsLocal = true;
		World.Pad();
		ASSERT_TRUE(World.m_Indexed.CopyWorldClean(&World.m_Direct));
		CQpiFrame Direct, Indexed;
		{
			CGameWorld::CInteractionScope ObserveDirect(World.m_Direct, &Direct.BeginRegular(101, 0));
			CGameWorld::CInteractionScope ObserveIndexed(World.m_Indexed, &Indexed.BeginRegular(101, 0));
			World.CompareTick();
		}

		const auto Check = [](CGameWorld &Actors, CQpiFrame &Frame) {
			ASSERT_EQ(Actors.GetCharacterById(0)->Core()->HookedPlayer(), 64);
			EXPECT_TRUE(Actors.GetCharacterById(1)->Core()->m_AttachedPlayers.empty());
			EXPECT_TRUE(Actors.GetCharacterById(64)->Core()->m_AttachedPlayers.contains(0));
			// 原有动态 AntiPing 仍收到候选通知，不让它替代真实物理接触。
			EXPECT_TRUE(Actors.GetCharacterById(1)->IsInterfering());
			EXPECT_TRUE(Actors.GetCharacterById(64)->IsInterfering());
			auto &Links = Frame.Begin(101, 0);
			EXPECT_TRUE(Links.Linked(0, 64));
			EXPECT_TRUE(Links.Linked(1, 2));
			EXPECT_FALSE(Links.Linked(0, 1));
			EXPECT_FALSE(Links.Linked(0, 2));
			for(int Id : {0, 1, 2, 64})
				Frame.Track(Id, -1, Actors.GetCharacterById(Id)->Core()->HookedPlayer(), -1, -1, -1);
			Frame.Publish(101, 0, false, [](int, auto &) {});
			EXPECT_NE(Frame.Select(64, false).Linked(), nullptr);
			EXPECT_EQ(Frame.Select(1, false).m_pCharacter, nullptr);
			EXPECT_EQ(Frame.Select(2, false).m_pCharacter, nullptr);
		};
		Check(World.m_Direct, Direct);
		Check(World.m_Indexed, Indexed);
	}
}

TEST(PredictionPlayerArea, DelayedHookCannotBlameInputForAPlayerCorrectedDuringFlight)
{
	struct SNormalPrediction
	{
		int m_Debug = std::exchange(g_Config.m_Debug, 0);
		int m_Events = std::exchange(g_Config.m_DbgPredictEvents, 0);
		~SNormalPrediction()
		{
			g_Config.m_Debug = m_Debug;
			g_Config.m_DbgPredictEvents = m_Events;
		}
	} Normal;
	enum class ECorrection
	{
		NONE,
		MOVED,
		SOLO,
		EARLIER,
		UNRELATED
	};
	for(auto Correction : {ECorrection::NONE, ECorrection::MOVED, ECorrection::SOLO, ECorrection::EARLIER, ECorrection::UNRELATED})
	{
		SCOPED_TRACE(static_cast<int>(Correction));
		CPlayerAreaWorld World;
		World.Add(0, 80, 80);
		World.Add(1, 330, 80, -10);
		World.Add(64, 400, 300);
		auto &Actual = World.m_Direct;
		auto *pMain = Actual.GetCharacterById(0);
		CNetObj_PlayerInput Idle{};
		Idle.m_TargetX = 1;
		auto Hook = Idle;
		Hook.m_Hook = 1;
		const SPredictionInputs Launch{&Hook, nullptr, false};
		CQpiBranch Branch;
		CGameWorld *pLate = nullptr;
		const auto Capture = [&](int Tick, bool Direct, CGameWorld &Late) {
			if(Tick == 103 && Direct)
				pLate = &Late;
		};
		const auto PublishPeers = [&] {
			auto *pPeers = Branch.HookPeers(Actual.GameTick());
			ASSERT_NE(pPeers, nullptr);
			Actual.VisitCharacters([&](int Id, const CCharacter &Actor) {
				if(Id != 0)
					pPeers->Observe(Id, Actor, Actual.m_Teams);
			});
		};
		ASSERT_TRUE(Branch.Simulate(Actual, 101, 0, -1, {&Idle, nullptr, false}, false, Capture));
		for(int Tick : {101, 102})
		{
			if(Tick == 102)
				ASSERT_FLOAT_EQ(Branch.AdvanceHook(Actual, Tick, 0, -1, Launch, Capture), 0.0f);
			Launch.Apply(Actual, Tick, *pMain, nullptr, [](int, bool, CGameWorld &) {});
			Actual.Tick();
			ASSERT_EQ(pMain->Core()->m_HookState, HOOK_FLYING);
			Branch.ObserveHook(Actual, 0, -1, &Hook, Tick == 101);
			ASSERT_NO_FATAL_FAILURE(PublishPeers());
			if(Tick == 101 && Correction == ECorrection::EARLIER)
				EditCharacterCore(Actual.GetCharacterById(1), [](CCharacterCore &Core) { Core.m_Pos.y += 64; });
			if(Tick == 102)
			{
				if(Correction == ECorrection::MOVED)
					EditCharacterCore(Actual.GetCharacterById(1), [](CCharacterCore &Core) { Core.m_Pos.x += 64; });
				else if(Correction == ECorrection::SOLO)
					Actual.Teams()->SetSolo(1, true);
				else if(Correction == ECorrection::UNRELATED)
					EditCharacterCore(Actual.GetCharacterById(64), [](CCharacterCore &Core) { Core.m_Pos.x += 64; });
			}
			// 同拍重建。相同状态、无关玩家的移动都不应撤销本来有效的比较。
			ASSERT_NO_FATAL_FAILURE(PublishPeers());
		}
		// 第二段钩头到 282。玩家 1 从 320 走到 310 后才进入抓取半径，晚一拍确实可能命中。
		ASSERT_EQ(pMain->Core()->m_HookPos, vec2(282, 80));
		const float Risk = Branch.AdvanceHook(Actual, 103, 0, -1, Launch, Capture);
		ASSERT_NE(pLate, nullptr);
		EXPECT_EQ(pLate->GetCharacterById(0)->Core()->HookedPlayer(), 1);
		EXPECT_EQ(pMain->Core()->HookedPlayer(), -1);
		EXPECT_EQ(Actual.GameTick(), 102);
		const bool Valid = Correction == ECorrection::NONE || Correction == ECorrection::UNRELATED;
		EXPECT_FLOAT_EQ(Risk, Valid ? 1.0f : 0.0f);
		EXPECT_FALSE(Branch.TrackingHook());
	}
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
