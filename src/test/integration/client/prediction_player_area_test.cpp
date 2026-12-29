#include <game/collision.h>
#include <game/layers.h>
#include <game/player_area_index.h>

#include <gtest/gtest.h>
#include <test/support/prediction_collision_map.h>
#include <test/support/prediction_world.h>

#include <limits>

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

		CPlayerAreaWorld()
		{
			m_Layers.Init(&m_Map, false);
			m_Collision.Init(&m_Layers);
			m_Direct.Init(&m_Collision, m_Direct.TuningList(), nullptr);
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
				m_Direct.GetCharacterById(Id)->m_PredictedDead = true;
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
