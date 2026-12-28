#include <generated/protocol.h>
#include <generated/protocol7.h>

#include <game/client/components/qmclient/snapshot_entities.h>
#include <game/client/laser_data.h>
#include <game/client/prediction/entities/laser.h>
#include <game/client/prediction/entities/projectile.h>
#include <game/client/projectile_data.h>
#include <game/collision.h>
#include <game/layers.h>

#include <gtest/gtest.h>
#include <test/support/prediction_collision_map.h>
#include <test/support/prediction_world.h>

#include <iterator>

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

TEST(PredictionSnapshotObjects, DoorSelectionUsesDecodedTypeExtensionsAndOriginalOrder)
{
	CPredictionCollisionMap Map;
	CLayers Layers;
	Layers.Init(&Map, false);
	CCollision Collision;
	Collision.Init(&Layers);
	CPredictionTestWorld World;
	World.Init(&Collision, World.TuningList(), nullptr);
	World.m_WorldConfig.m_PredictTiles = true;
	World.m_WorldConfig.m_IsDDRace = true;
	CNetObj_Laser Legacy{};
	Legacy.m_X = 80;
	Legacy.m_FromX = 144;
	Legacy.m_Y = Legacy.m_FromY = 80;
	CNetObj_EntityEx Extension{};
	Extension.m_EntityClass = ENTITYCLASS_DOOR;
	Extension.m_SwitchNumber = 2;
	CNetObj_DDNetLaser Native{};
	Native.m_FromX = 144;
	Native.m_ToX = 80;
	Native.m_FromY = Native.m_ToY = 176;
	Native.m_Owner = -1;
	Native.m_Type = LASERTYPE_DOOR;
	Native.m_SwitchNumber = 3;
	auto Ignored = Native;
	Ignored.m_Flags = LASERFLAG_NO_PREDICT;
	auto Other = Native;
	Other.m_Type = LASERTYPE_FREEZE;
	Other.m_SwitchNumber = 0;
	auto Shot = MakeSnapshotShot(World.GameTick());

	// 0.7 的普通激光由翻译层原样沿用类型与载荷。两种普通激光都通过 EntityEx 识别。
	const IClient::CSnapItem aItems[] = {
		{NETOBJTYPE_DDNETLASER, 16, &Native, sizeof(Native)},
		{NETOBJTYPE_DDNETPROJECTILE, 7, &Shot, sizeof(Shot)},
		{NETOBJTYPE_DDNETLASER, 13, &Other, sizeof(Other)},
		{NETOBJTYPE_ENTITYEX, 13, &Extension, sizeof(Extension)},
		{NETOBJTYPE_ENTITYEX, 8, &Extension, sizeof(Extension)},
		{NETOBJTYPE_LASER, 8, &Legacy, sizeof(Legacy)},
		{NETOBJTYPE_DDNETLASER, 12, &Ignored, sizeof(Ignored)},
		{protocol7::NETOBJTYPE_LASER, 3, &Legacy, sizeof(Legacy)},
		{NETOBJTYPE_ENTITYEX, 3, &Extension, sizeof(Extension)},
	};
	CQmSnapshotEntities Cache;
	Cache.Collect({0, IClient::STATE_ONLINE, static_cast<int>(std::size(aItems)), &Native}, [&](int Index) { return aItems[Index]; });
	World.NetObjBegin(CTeamsCore{}, World.m_LocalClientId);
	Cache.AddToPrediction(World);
	ASSERT_TRUE(World.NetObjEnd());
	EXPECT_EQ(World.GetEntity(7, CGameWorld::ENTTYPE_PROJECTILE), nullptr);
	EXPECT_EQ(World.GetEntity(12, CGameWorld::ENTTYPE_DOOR), nullptr);
	EXPECT_EQ(World.GetEntity(13, CGameWorld::ENTTYPE_DOOR), nullptr);
	{
		CGameWorld::CEntityIterator Doors(&World, CGameWorld::ENTTYPE_DOOR);
		for(int Id : {16, 8, 3})
		{
			const auto *pDoor = Doors.Next();
			ASSERT_NE(pDoor, nullptr);
			EXPECT_EQ(pDoor->GetId(), Id);
			EXPECT_EQ(pDoor->m_Number, Id == 16 ? 3 : 2);
		}
		EXPECT_EQ(Doors.Next(), nullptr);
	}
	// 同一次发布内改预测范围，完整武器路径仍从相同的解码值建世界。
	World.m_WorldConfig.m_PredictWeapons = true;
	World.NetObjBegin(CTeamsCore{}, World.m_LocalClientId);
	Cache.AddToPrediction(World);
	ASSERT_TRUE(World.NetObjEnd());
	EXPECT_NE(World.GetEntity(7, CGameWorld::ENTTYPE_PROJECTILE), nullptr);
	EXPECT_NE(World.GetEntity(16, CGameWorld::ENTTYPE_DOOR), nullptr);
}

TEST(PredictionSnapshotObjects, ResetOrConnectionSwitchDoesNotReuseOldDoorIndices)
{
	CPredictionCollisionMap Map;
	CLayers Layers;
	Layers.Init(&Map, false);
	CCollision Collision;
	Collision.Init(&Layers);
	CPredictionTestWorld World;
	World.Init(&Collision, World.TuningList(), nullptr);
	World.m_WorldConfig.m_PredictTiles = true;
	CNetObj_Laser Beam{};
	CNetObj_EntityEx Extension{};
	Extension.m_EntityClass = ENTITYCLASS_DOOR;
	Extension.m_SwitchNumber = 1;
	IClient::CSnapItem aItems[] = {
		{NETOBJTYPE_LASER, 5, &Beam, sizeof(Beam)},
		{NETOBJTYPE_ENTITYEX, 5, &Extension, sizeof(Extension)},
	};
	CQmSnapshotEntities Cache;
	const auto Read = [&](int Index) { return aItems[Index]; };
	const CQmSnapshotEntities::SView View{0, IClient::STATE_DEMOPLAYBACK, 2, &Beam};
	Cache.Collect(View, Read);
	Cache.AddToPrediction(World);
	ASSERT_NE(World.GetEntity(5, CGameWorld::ENTTYPE_DOOR), nullptr);
	World.Clear();
	Cache.Reset();
	Extension.m_EntityClass = ENTITYCLASS_LIGHT;
	Cache.Collect(View, Read);
	Cache.AddToPrediction(World);
	EXPECT_EQ(World.GetEntity(5, CGameWorld::ENTTYPE_DOOR), nullptr);
	ASSERT_EQ(Cache.Objects(World).Lasers().size(), 1u);
	EXPECT_EQ(Cache.Objects(World).Lasers()[0].m_Type, LASERTYPE_FREEZE);

	Extension.m_EntityClass = ENTITYCLASS_DOOR;
	aItems[0].m_Id = aItems[1].m_Id = 18;
	Cache.Collect({1, View.m_State, 2, &Beam}, Read);
	Cache.AddToPrediction(World);
	EXPECT_NE(World.GetEntity(18, CGameWorld::ENTTYPE_DOOR), nullptr);
	EXPECT_EQ(World.GetEntity(5, CGameWorld::ENTTYPE_DOOR), nullptr);
}

TEST(PredictionProjectileSnapshot, LookupKeepsChainOrderAcrossCollisionsAndReusedIds)
{
	CPredictionTestWorld World;
	World.m_WorldConfig.m_IsDDRace = true;
	World.m_WorldConfig.m_PredictWeapons = true;
	const auto Previous = MakeSnapshotShot(World.GameTick() - 2);
	const auto Current = MakeSnapshotShot(World.GameTick());
	World.NetObjBegin(CTeamsCore{}, World.m_LocalClientId);
	for(const int Id : {7, 2055, 4103, 65535})
		World.NetObjAdd(Id, NETOBJTYPE_DDNETPROJECTILE, &Previous, nullptr);
	const auto *pOriginal = World.FindMatch(2055, NETOBJTYPE_DDNETPROJECTILE, &Previous);
	ASSERT_NE(pOriginal, nullptr);
	// 同一批快照先从短链查询，再跨过自动索引阈值，保留最初一批实体的身份。
	for(int Id = 100; Id < 132; ++Id)
		World.NetObjAdd(Id, NETOBJTYPE_DDNETPROJECTILE, &Previous, nullptr);
	EXPECT_EQ(World.FindMatch(2055, NETOBJTYPE_DDNETPROJECTILE, &Previous), pOriginal);
	for(const int Id : {7, 2055, 4103, 65535})
	{
		const auto *pMatch = World.FindMatch(Id, NETOBJTYPE_DDNETPROJECTILE, &Previous);
		ASSERT_NE(pMatch, nullptr);
		EXPECT_EQ(pMatch->GetId(), Id);
		EXPECT_EQ(pMatch, World.GetEntity(Id, CGameWorld::ENTTYPE_PROJECTILE));
	}
	EXPECT_EQ(World.FindMatch(6151, NETOBJTYPE_DDNETPROJECTILE, &Previous), nullptr);
	World.NetObjAdd(2055, NETOBJTYPE_DDNETPROJECTILE, &Current, nullptr);
	EXPECT_EQ(World.FindMatch(2055, NETOBJTYPE_DDNETPROJECTILE, &Previous), nullptr);
	auto *pLatest = World.FindMatch(2055, NETOBJTYPE_DDNETPROJECTILE, &Current);
	ASSERT_NE(pLatest, nullptr);
	EXPECT_NE(pLatest, pOriginal);
	EXPECT_EQ(pLatest, World.GetEntity(2055, CGameWorld::ENTTYPE_PROJECTILE));
	EXPECT_EQ(World.FindMatch(7, NETOBJTYPE_DDNETPROJECTILE, &Previous), World.GetEntity(7, CGameWorld::ENTTYPE_PROJECTILE));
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
		for(int Id = 0; Id < 32; ++Id)
			pWorld->NetObjAdd(Id, NETOBJTYPE_DDNETPROJECTILE, &Shot, nullptr);
		ASSERT_TRUE(pWorld->NetObjEnd());
	}
	const auto *pDummy = Dummy.FindMatch(17, NETOBJTYPE_DDNETPROJECTILE, &Shot);
	ASSERT_NE(pDummy, nullptr);
	EXPECT_EQ(pDummy, Dummy.GetEntity(17, CGameWorld::ENTTYPE_PROJECTILE));
	EXPECT_NE(pDummy, Main.FindMatch(17, NETOBJTYPE_DDNETPROJECTILE, &Shot));
}

TEST(PredictionProjectileSnapshot, LocalClaimPreservesDuplicateOrderWhenTargetSharesMinusOneSlot)
{
	for(int FillerCount : {0, 32})
	{
		CPredictionTestWorld World;
		World.m_WorldConfig.m_PredictWeapons = true;
		CProjectileData Shot{};
		Shot.m_StartPos = vec2(96, 64);
		Shot.m_StartVel = vec2(1, 0);
		Shot.m_StartTick = World.GameTick();
		Shot.m_Type = WEAPON_GUN;
		Shot.m_Owner = -1;
		const auto Add = [&](int Id, int Tick) {
			auto Data = Shot;
			Data.m_StartTick = Tick;
			auto *pShot = new CProjectile(&World, Id, &Data);
			World.InsertEntity(pShot, true);
			return pShot;
		};
		auto *pOlder = Add(511, Shot.m_StartTick - 1);
		auto *pLocalEarlier = Add(-1, Shot.m_StartTick - 2);
		auto *pFirst = Add(-1, Shot.m_StartTick);
		auto *pUnrelated = Add(1023, Shot.m_StartTick);
		auto *pSecond = Add(-1, Shot.m_StartTick);
		for(int Id = 0; Id < FillerCount; ++Id)
			Add(Id, Shot.m_StartTick);

		World.NetObjAdd(511, Shot);
		EXPECT_EQ(pFirst->GetId(), 511);
		EXPECT_EQ(pSecond->GetId(), -1);
		EXPECT_EQ(World.GetEntity(511, CGameWorld::ENTTYPE_PROJECTILE), pOlder);
		EXPECT_EQ(World.GetEntity(-1, CGameWorld::ENTTYPE_PROJECTILE), pLocalEarlier);
		World.NetObjAdd(511, Shot);
		EXPECT_EQ(pSecond->GetId(), 511);
		pOlder->Destroy();
		EXPECT_EQ(World.FindMatch(511, Shot), pFirst);
		pFirst->Destroy();
		EXPECT_EQ(World.FindMatch(511, Shot), pSecond);
		EXPECT_EQ(World.FindMatch(1023, Shot), pUnrelated);
	}
}

TEST(PredictionProjectileSnapshot, LaserClaimTruncatesOnlyTheMatchingLocalBeam)
{
	CPredictionTestWorld World;
	World.m_WorldConfig.m_PredictWeapons = true;
	CLaserData Beam{};
	Beam.m_From = vec2(64, 64);
	Beam.m_To = vec2(256, 64);
	Beam.m_StartTick = World.GameTick();
	Beam.m_Type = LASERTYPE_RIFLE;
	Beam.m_Owner = -1;
	Beam.m_Predict = true;
	auto *pMatch = new CLaser(&World, -1, &Beam);
	World.InsertEntity(pMatch);
	auto Other = Beam;
	Other.m_To = vec2(64, 256);
	for(int i = 0; i < 20; ++i)
		World.InsertEntity(new CLaser(&World, -1, &Other));
	auto *pFirst = World.GetEntity(-1, CGameWorld::ENTTYPE_LASER);
	ASSERT_NE(pFirst, nullptr);
	ASSERT_NE(pFirst, pMatch);
	Beam.m_To = vec2(128, 64);
	World.NetObjAdd(11, Beam);
	EXPECT_EQ(World.GetEntity(-1, CGameWorld::ENTTYPE_LASER), pFirst);
	EXPECT_EQ(World.FindMatch(11, Beam), pMatch);
	EXPECT_EQ(pMatch->m_Pos, Beam.m_To);
	EXPECT_EQ(pFirst->m_Pos, Other.m_To);
}
