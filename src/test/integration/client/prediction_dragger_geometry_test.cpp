#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/client/laser_data.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/entities/dragger.h>
#include <game/collision.h>
#include <game/layers.h>

#include <gtest/gtest.h>
#include <test/support/prediction_collision_map.h>
#include <test/support/prediction_world.h>

#include <cmath>
#include <limits>

namespace
{
	struct CRangeScope
	{
		int m_Previous = g_Config.m_SvDraggerRange;
		CRangeScope() { g_Config.m_SvDraggerRange = 512; }
		~CRangeScope() { g_Config.m_SvDraggerRange = m_Previous; }
	};

	struct CScenario
	{
		CRangeScope m_Range;
		CCollision m_Collision;
		CPredictionTestWorld m_World;
		CCharacter *m_pCharacter;

		CScenario()
		{
			m_World.Init(&m_Collision, m_World.TuningList(), nullptr);
			CNetObj_Character Input{};
			Input.m_X = std::numeric_limits<int>::max();
			Input.m_HookedPlayer = -1;
			Input.m_Weapon = WEAPON_HAMMER;
			Input.m_Emote = EMOTE_NORMAL;
			m_pCharacter = new CCharacter(&m_World, 0, &Input);
			m_World.InsertEntity(m_pCharacter);
		}

		CCharacter *AppendCharacter(int Id, vec2 Pos)
		{
			CNetObj_Character Input{};
			Input.m_HookedPlayer = -1;
			Input.m_Weapon = WEAPON_HAMMER;
			auto *pOther = new CCharacter(&m_World, Id, &Input);
			m_World.InsertEntity(pOther, true);
			pOther->m_Pos = Pos;
			return pOther;
		}

		CLaserData Data(int Subtype = 0)
		{
			CLaserData Data{};
			Data.m_From = vec2(std::nextafter(2147483648.0f, 0.0f), 0);
			Data.m_To = Data.m_From;
			Data.m_Owner = 0;
			Data.m_Type = LASERTYPE_DRAGGER;
			Data.m_ExtraInfo = true;
			Data.m_Predict = true;
			Data.m_Subtype = Subtype;
			return Data;
		}
	};
}

TEST(PredictionDraggerGeometry, ExistingTargetWithUnrepresentablePositionIsNotAccelerated)
{
	for(const int Subtype : {0, 1})
	{
		SCOPED_TRACE(Subtype);
		CScenario S;
		auto Data = S.Data(Subtype);
		CDragger Dragger(&S.m_World, 7, &Data);
		Dragger.Tick();
		EXPECT_EQ(S.m_pCharacter->Core()->m_Vel, vec2(0, 0));
		EXPECT_EQ(Dragger.GetPos(), Data.m_From);
	}
}

TEST(PredictionDraggerGeometry, PeriodicCandidateScanRejectsUnrepresentableTarget)
{
	CScenario S;
	S.m_World.m_GameTick = 98;
	auto Data = S.Data();
	Data.m_Owner = -1;
	CDragger Dragger(&S.m_World, 7, &Data);
	Dragger.Tick();
	EXPECT_EQ(S.m_pCharacter->Core()->m_Vel, vec2(0, 0));
}

TEST(PredictionDraggerGeometry, NonfiniteOriginDoesNotPropagateNonfiniteForce)
{
	CScenario S;
	auto Data = S.Data(1);
	Data.m_From.x = std::numeric_limits<float>::quiet_NaN();
	CDragger Dragger(&S.m_World, 7, &Data);
	Dragger.Tick();
	EXPECT_EQ(S.m_pCharacter->Core()->m_Vel, vec2(0, 0));
}

TEST(PredictionDraggerGeometry, ValidIgnoreWallsBeamKeepsNormalAttraction)
{
	CScenario S;
	S.m_pCharacter->m_Pos = vec2(100, 0);
	EditCharacterCore(S.m_pCharacter, [&](CCharacterCore &Core) { Core.m_Pos = S.m_pCharacter->m_Pos; });
	auto Data = S.Data(1);
	Data.m_From = vec2(0, 0);
	CDragger Dragger(&S.m_World, 7, &Data);
	Dragger.Tick();
	EXPECT_EQ(S.m_pCharacter->Core()->m_Vel, vec2(-1, 0));
}

TEST(PredictionDraggerGeometry, ResetBeamWaitsForNextPeriodicScanBeforeRecovery)
{
	CScenario S;
	auto Data = S.Data(1);
	CDragger Dragger(&S.m_World, 7, &Data);
	Dragger.Tick();
	S.m_pCharacter->m_Pos = Data.m_From - vec2(128, 0);
	EditCharacterCore(S.m_pCharacter, [&](CCharacterCore &Core) { Core.m_Pos = S.m_pCharacter->m_Pos; });
	Dragger.Tick();
	EXPECT_EQ(S.m_pCharacter->Core()->m_Vel, vec2(0, 0));
	S.m_World.m_GameTick = 105;
	Dragger.Tick();
	EXPECT_EQ(S.m_pCharacter->Core()->m_Vel, vec2(1, 0));
}

TEST(PredictionDraggerGeometry, RetainsReachableTargetBeforeCloserPlayerAndRechecksLaterTicks)
{
	CScenario S;
	S.m_World.m_GameTick = 98;
	auto Data = S.Data(1);
	Data.m_From = vec2(0, 0);
	S.m_pCharacter->m_Pos = vec2(250, 0);
	auto *pNear = S.AppendCharacter(1, vec2(0, 60));
	CDragger Dragger(&S.m_World, 7, &Data);
	Dragger.Tick();
	ASSERT_TRUE(Dragger.RenderData(0));
	EXPECT_EQ(Dragger.RenderData(0)->m_Owner, 0);
	EXPECT_EQ(pNear->Core()->m_Vel, vec2(0, 0));

	S.m_World.m_GameTick++;
	S.m_pCharacter->m_Pos = vec2(512, 0);
	Dragger.Tick();
	EXPECT_EQ(Dragger.RenderData(0)->m_Owner, -1);
	S.m_World.m_GameTick = 105;
	Dragger.Tick();
	EXPECT_EQ(Dragger.RenderData(0)->m_Owner, 1);
	EXPECT_EQ(pNear->Core()->m_Vel, normalize(vec2(0, -60)));
}

TEST(PredictionDraggerGeometry, IntegerDistanceTiesAndZeroSentinelFollowEntityOrder)
{
	for(const float First : {100.75f, 0.75f})
	{
		CScenario S;
		S.m_World.m_GameTick = 98;
		auto Data = S.Data(1);
		Data.m_From = vec2(0, 0);
		Data.m_Owner = -1;
		S.m_pCharacter->m_Pos = vec2(First, 0);
		S.AppendCharacter(1, vec2(100.25f, 0));
		CDragger Dragger(&S.m_World, 7, &Data);
		Dragger.Tick();
		ASSERT_TRUE(Dragger.RenderData(0));
		EXPECT_EQ(Dragger.RenderData(0)->m_Owner, First < 1.f ? 1 : 0);
	}
}

TEST(PredictionDraggerGeometry, RechecksRegisteredCharacterWhenIdsAreDuplicated)
{
	CScenario S;
	S.m_World.m_GameTick = 98;
	auto Data = S.Data(1);
	Data.m_From = vec2(0, 0);
	S.m_pCharacter->m_Pos = vec2(100, 0);
	auto *pRegistered = S.AppendCharacter(0, vec2(600, 0));
	ASSERT_EQ(S.m_World.GetCharacterById(0), pRegistered);
	CDragger Dragger(&S.m_World, 7, &Data);
	Dragger.Tick();
	ASSERT_TRUE(Dragger.RenderData(0));
	EXPECT_EQ(Dragger.RenderData(0)->m_Owner, -1);
	EXPECT_EQ(pRegistered->Core()->m_Vel, vec2(0, 0));
	EXPECT_EQ(S.m_pCharacter->Core()->m_Vel, vec2(0, 0));
}

TEST(PredictionDraggerGeometry, BlockedTargetFallsBackOnlyToAReachableCandidate)
{
	CPredictionCollisionMap Map;
	Map.SetGameTile(2, 0, TILE_SOLID);
	CLayers Layers;
	Layers.Init(&Map, false);
	CScenario S;
	S.m_Collision.Init(&Layers);
	S.m_World.m_GameTick = 98;
	auto Data = S.Data();
	Data.m_From = vec2(16, 16);
	S.m_pCharacter->m_Pos = vec2(112, 16);
	S.AppendCharacter(1, vec2(100, 16));
	auto *pReachable = S.AppendCharacter(2, vec2(16, 160));
	CDragger Dragger(&S.m_World, 7, &Data);
	Dragger.Tick();
	ASSERT_TRUE(Dragger.RenderData(0));
	EXPECT_EQ(Dragger.RenderData(0)->m_Owner, 2);
	EXPECT_EQ(pReachable->Core()->m_Vel, normalize(vec2(0, -144)));
}

TEST(PredictionDraggerGeometry, PreferredIdOutsideTheHitLimitDoesNotBypassEntityOrder)
{
	CScenario S;
	S.m_World.m_GameTick = 98;
	auto Data = S.Data(1);
	Data.m_From = vec2(0, 0);
	Data.m_Owner = 2;
	for(int i = 0; i < MAX_CLIENTS; ++i)
		S.AppendCharacter(1, vec2(100, 0));
	S.AppendCharacter(2, vec2(50, 0));
	CDragger Dragger(&S.m_World, 7, &Data);
	Dragger.Tick();
	ASSERT_TRUE(Dragger.RenderData(0));
	EXPECT_EQ(Dragger.RenderData(0)->m_Owner, 1);
}
