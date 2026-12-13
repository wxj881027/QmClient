#include <generated/protocol.h>

#include <game/client/prediction/entities/projectile.h>
#include <game/client/projectile_data.h>

#include <gtest/gtest.h>
#include <test/support/prediction_world.h>

TEST(PredictionProjectileSnapshot, WorldCopyKeepsPublishedProjectileAfterSourceIsCleared)
{
	CPredictionTestWorld Source, Predicted;
	Source.m_WorldConfig.m_IsDDRace = true;
	Source.m_WorldConfig.m_PredictWeapons = true;

	const int Id = 7;
	CNetObj_DDNetProjectile Snapshot{};
	Snapshot.m_X = 9600;
	Snapshot.m_Y = 6400;
	Snapshot.m_VelX = 1000000;
	Snapshot.m_Type = WEAPON_SHOTGUN;
	Snapshot.m_StartTick = Source.GameTick() - 2;
	Snapshot.m_Owner = -1;
	Snapshot.m_SwitchNumber = 2;
	Snapshot.m_Flags = PROJECTILEFLAG_BOUNCE_HORIZONTAL | PROJECTILEFLAG_FREEZE;
	Source.NetObjBegin(CTeamsCore{}, Source.m_LocalClientId);
	Source.NetObjAdd(Id, NETOBJTYPE_DDNETPROJECTILE, &Snapshot, nullptr);
	Source.NetObjEnd();
	ASSERT_TRUE(Predicted.CopyWorld(&Source));
	Source.Clear();

	const auto *pProjectile = static_cast<CProjectile *>(Predicted.GetEntity(Id, CGameWorld::ENTTYPE_PROJECTILE));
	ASSERT_NE(pProjectile, nullptr);
	const CProjectileData Data = pProjectile->GetData();
	EXPECT_EQ(Data.m_StartPos, vec2(96, 64));
	EXPECT_EQ(Data.m_StartVel, vec2(1, 0));
	EXPECT_EQ(Data.m_Type, WEAPON_SHOTGUN);
	EXPECT_EQ(Data.m_StartTick, Snapshot.m_StartTick);
	EXPECT_EQ(Data.m_Owner, -1);
	EXPECT_EQ(Data.m_SwitchNumber, 2);
	EXPECT_TRUE(Data.m_Freeze);
	EXPECT_EQ(Data.m_Bouncing, 1);
}

namespace
{
	CNetObj_DDNetProjectile MakeSnapshotShot(int Tick)
	{
		CNetObj_DDNetProjectile Shot{};
		Shot.m_X = 9600;
		Shot.m_Y = 6400;
		Shot.m_VelX = 1000000;
		Shot.m_Type = WEAPON_SHOTGUN;
		Shot.m_StartTick = Tick;
		Shot.m_Owner = -1;
		Shot.m_Flags = PROJECTILEFLAG_FREEZE;
		return Shot;
	}
}

TEST(PredictionProjectileSnapshot, BatchLookupKeepsChainOrderAcrossCollisionsAndReusedIds)
{
	CPredictionTestWorld World;
	World.m_WorldConfig.m_IsDDRace = true;
	World.m_WorldConfig.m_PredictWeapons = true;
	const auto Previous = MakeSnapshotShot(World.GameTick() - 2);
	const auto Current = MakeSnapshotShot(World.GameTick());
	World.NetObjBegin(CTeamsCore{}, World.m_LocalClientId);
	{
		CGameWorld::CProjectileIndex Batch(World, 128);
		for(const int Id : {7, 2055, 4103, 65535})
			World.NetObjAdd(Id, NETOBJTYPE_DDNETPROJECTILE, &Previous, nullptr, &Batch);
		for(const int Id : {7, 2055, 4103, 65535})
		{
			const auto *pOriginal = World.FindMatch(Id, NETOBJTYPE_DDNETPROJECTILE, &Previous);
			ASSERT_NE(pOriginal, nullptr);
			EXPECT_EQ(World.FindMatch(Id, NETOBJTYPE_DDNETPROJECTILE, &Previous, &Batch), pOriginal);
		}
		EXPECT_EQ(World.FindMatch(6151, NETOBJTYPE_DDNETPROJECTILE, &Previous, &Batch), nullptr);
		World.NetObjAdd(2055, NETOBJTYPE_DDNETPROJECTILE, &Current, nullptr, &Batch);
		EXPECT_EQ(World.FindMatch(2055, NETOBJTYPE_DDNETPROJECTILE, &Previous, &Batch), nullptr);
		auto *pLatest = World.FindMatch(2055, NETOBJTYPE_DDNETPROJECTILE, &Current, &Batch);
		ASSERT_NE(pLatest, nullptr);
		EXPECT_EQ(pLatest, World.GetEntity(2055, CGameWorld::ENTTYPE_PROJECTILE));
		EXPECT_EQ(World.FindMatch(7, NETOBJTYPE_DDNETPROJECTILE, &Previous, &Batch), World.GetEntity(7, CGameWorld::ENTTYPE_PROJECTILE));
	}
	ASSERT_TRUE(World.NetObjEnd());
}

TEST(PredictionProjectileSnapshot, SwitchingWorldsNeverBorrowsAnotherViewsProjectile)
{
	CPredictionTestWorld Main, Dummy;
	const auto Shot = MakeSnapshotShot(Main.GameTick() - 2);
	for(auto *pWorld : {&Main, &Dummy})
	{
		pWorld->m_WorldConfig.m_IsDDRace = true;
		pWorld->m_WorldConfig.m_PredictWeapons = true;
		pWorld->NetObjBegin(CTeamsCore{}, pWorld->m_LocalClientId);
		pWorld->NetObjAdd(17, NETOBJTYPE_DDNETPROJECTILE, &Shot, nullptr);
		ASSERT_TRUE(pWorld->NetObjEnd());
	}
	const CGameWorld::CProjectileIndex Batch(Main, 800);
	const auto *pDummy = Dummy.FindMatch(17, NETOBJTYPE_DDNETPROJECTILE, &Shot, &Batch);
	ASSERT_NE(pDummy, nullptr);
	EXPECT_EQ(pDummy, Dummy.GetEntity(17, CGameWorld::ENTTYPE_PROJECTILE));
	EXPECT_NE(pDummy, Main.FindMatch(17, NETOBJTYPE_DDNETPROJECTILE, &Shot, &Batch));
}
