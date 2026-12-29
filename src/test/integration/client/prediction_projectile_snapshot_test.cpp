#include <generated/protocol.h>
#include <generated/protocol7.h>

#include <game/client/components/qmclient/snapshot_entities.h>
#include <game/client/laser_data.h>
#include <game/client/prediction/entities/laser.h>
#include <game/client/prediction/entities/plasma.h>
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

namespace
{
	struct SPlasmaView
	{
		CPredictionCollisionMap m_Map;
		CLayers m_Layers;
		CCollision m_Collision;
		CPredictionTestWorld m_World;
		CNetObj_DDNetLaser m_Shot{};
		CNetObj_Character m_Target{};

		SPlasmaView()
		{
			m_Layers.Init(&m_Map, false);
			m_Collision.Init(&m_Layers);
			m_World.Init(&m_Collision, m_World.TuningList(), nullptr);
			m_World.m_WorldConfig.m_PredictWeapons = true;
			m_World.m_WorldConfig.m_PredictFreeze = true;
			m_World.TuningList()->m_Gravity = 0.0f;
			m_Shot.m_Type = LASERTYPE_PLASMA;
			m_Shot.m_Subtype = 2;
			m_Shot.m_StartTick = 100;
			m_Shot.m_FromX = m_Shot.m_ToX = 80;
			m_Shot.m_FromY = m_Shot.m_ToY = 80;
			m_Target.m_HookedPlayer = -1;
			m_Target.m_Weapon = WEAPON_HAMMER;
			m_Target.m_X = 400;
			m_Target.m_Y = 80;
		}

		void Publish(int Tick, CGameWorld::SPlasmaSnapshot Clock = {0, -1, false}, const CNetObj_DDNetLaser *pPrevious = nullptr)
		{
			m_World.m_GameTick = Tick;
			m_World.m_PlasmaSnapshot = Clock;
			CQmSnapshotEntities Cache;
			Cache.Collect({Clock.m_Connection, IClient::STATE_ONLINE, 1, &m_Shot}, [&](int) { return IClient::CSnapItem{NETOBJTYPE_DDNETLASER, 7, &m_Shot, sizeof(m_Shot)}; }, [&](int Type, int Id) { return Type == NETOBJTYPE_DDNETLASER && Id == 7 ? pPrevious : nullptr; });
			m_World.NetObjBegin(CTeamsCore{}, 0);
			m_World.NetCharAdd(0, &m_Target, nullptr, 0, true);
			Cache.AddToPrediction(m_World);
			ASSERT_TRUE(m_World.NetObjEnd());
		}

		CPlasma *Shot()
		{
			return static_cast<CPlasma *>(m_World.GetEntity(7, CGameWorld::ENTTYPE_PLASMA));
		}

		void Step()
		{
			++m_World.m_GameTick;
			m_World.Tick();
		}
	};
}

TEST(PredictionPlasmaSnapshot, LateSightAndRepeatedPublicationRestoreTheSameNextStep)
{
	SPlasmaView S;
	S.m_Shot.m_FromX = S.m_Shot.m_ToX = 137;
	S.Publish(120);
	auto *pOriginal = S.Shot();
	ASSERT_NE(pOriginal, nullptr);
	for(int i = 0; i < 3; ++i)
	{
		S.Step();
		ASSERT_EQ(S.Shot(), pOriginal);
		EXPECT_NEAR(S.Shot()->GetPos().x, 143.7275f, 0.001f);
		EXPECT_FLOAT_EQ(S.Shot()->GetPos().y, 80.0f);
		S.Publish(120);
		ASSERT_EQ(S.Shot(), pOriginal);
		EXPECT_EQ(S.Shot()->GetPos(), vec2(137, 80));
		EXPECT_EQ(S.Shot()->RenderData().m_StartTick, 100);
	}
}

TEST(PredictionPlasmaSnapshot, OnlyPreviousPositionOfSameShotCanOverrideFallbackAim)
{
	SPlasmaView S;
	S.m_Target.m_X = 137;
	S.m_Target.m_Y = 400;
	S.m_Shot.m_FromX = S.m_Shot.m_ToX = 137;
	auto Previous = S.m_Shot;
	Previous.m_FromX = Previous.m_ToX = 96;
	const auto Check = [&](const CNetObj_DDNetLaser &Prior, int PriorTick, bool Horizontal) {
		S.m_World.Clear();
		S.Publish(120, {0, PriorTick, false}, &Prior);
		S.Step();
		ASSERT_NE(S.Shot(), nullptr);
		EXPECT_NEAR(S.Shot()->GetPos().x, Horizontal ? 143.7275f : 137.0f, 0.001f);
		EXPECT_NEAR(S.Shot()->GetPos().y, Horizontal ? 80.0f : 86.7275f, 0.001f);
	};
	Check(Previous, 110, true);
	Check(Previous, 120, false);
	Check(Previous, 99, false);
	for(auto Field : {&CNetObj_DDNetLaser::m_Owner, &CNetObj_DDNetLaser::m_Subtype,
		    &CNetObj_DDNetLaser::m_Type, &CNetObj_DDNetLaser::m_SwitchNumber, &CNetObj_DDNetLaser::m_StartTick})
	{
		auto Other = Previous;
		++(Other.*Field);
		Check(Other, 110, false);
	}
	Previous.m_Flags = LASERFLAG_NO_PREDICT;
	Check(Previous, 110, false);
}

TEST(PredictionPlasmaSnapshot, SpeculativeMotionAndSameTickCorrectionsNeverTurnAConfirmedShot)
{
	SPlasmaView S;
	S.m_Target.m_X = 80;
	S.m_Target.m_Y = 400;
	S.Publish(100);
	S.Step();
	ASSERT_NE(S.Shot(), nullptr);
	EXPECT_EQ(S.Shot()->GetPos(), vec2(80, 81));
	S.m_Shot.m_FromX = S.m_Shot.m_ToX = 137;
	S.m_Target.m_X = 137;
	S.Publish(120);
	S.m_Shot.m_FromY = S.m_Shot.m_ToY = 110;
	S.Publish(120);
	S.Step();
	ASSERT_NE(S.Shot(), nullptr);
	EXPECT_NEAR(S.Shot()->GetPos().x, 143.7275f, 0.001f);
	EXPECT_FLOAT_EQ(S.Shot()->GetPos().y, 110.0f);

	// 切换到分身连接时，同号、同拍的对象也不能借用原视角的飞行方向。
	S.Publish(120, {1, 119, false});
	S.Step();
	ASSERT_NE(S.Shot(), nullptr);
	EXPECT_FLOAT_EQ(S.Shot()->GetPos().x, 137.0f);
	EXPECT_NEAR(S.Shot()->GetPos().y, 116.7275f, 0.001f);
}

TEST(PredictionPlasmaSnapshot, ReusedObjectNumberStartsWithFreshAgeAndDirection)
{
	SPlasmaView S;
	S.Publish(120);
	S.Step();
	S.m_Target.m_X = 80;
	S.m_Target.m_Y = 400;
	S.m_Shot.m_StartTick = 121;
	S.Publish(121);
	S.Step();
	ASSERT_NE(S.Shot(), nullptr);
	EXPECT_EQ(S.Shot()->GetPos(), vec2(80, 81));
	CGameWorld::CEntityIterator Shots(&S.m_World, CGameWorld::ENTTYPE_PLASMA);
	EXPECT_EQ(Shots.Next(), S.Shot());
	EXPECT_EQ(Shots.Next(), nullptr);
}

TEST(PredictionPlasmaSnapshot, PausePreservesAgeAndOnlyObservedStepsCountOnResume)
{
	SPlasmaView S;
	S.m_Shot.m_FromX = S.m_Shot.m_ToX = 96;
	S.Publish(110);
	S.m_World.m_PlasmaSnapshot = {0, 110, true};
	S.Step();
	S.Step();
	ASSERT_NE(S.Shot(), nullptr);
	EXPECT_EQ(S.Shot()->GetPos(), vec2(96, 80));
	S.Publish(112, {0, 110, true});
	S.Publish(201, {0, 112, true});
	S.m_World.m_PlasmaSnapshot = {0, 201, false};
	for(int i = 0; i < 4; ++i)
		S.Step();
	ASSERT_NE(S.Shot(), nullptr);
	EXPECT_EQ(S.Shot()->GetPos(), vec2(96, 80));
	// 恢复时四拍间隙中实际只飞了两拍，发射拍仍为 100。
	S.m_Shot.m_FromX = S.m_Shot.m_ToX = 101;
	S.Publish(205, {0, 201, false});
	S.Step();
	ASSERT_NE(S.Shot(), nullptr);
	EXPECT_NEAR(S.Shot()->GetPos().x, 104.1384f, 0.001f);
	EXPECT_EQ(S.Shot()->RenderData().m_StartTick, 100);
}

TEST(PredictionPlasmaSnapshot, FirstObservationAfterLongPauseUsesMeasuredMotion)
{
	SPlasmaView S;
	auto Previous = S.m_Shot;
	Previous.m_FromX = Previous.m_ToX = 96;
	S.m_Shot.m_FromX = S.m_Shot.m_ToX = 137;
	S.m_Target.m_X = 137;
	S.m_Target.m_Y = 400;
	S.Publish(300, {0, 290, false}, &Previous);
	S.Step();
	ASSERT_NE(S.Shot(), nullptr);
	EXPECT_NEAR(S.Shot()->GetPos().x, 143.7275f, 0.001f);
	EXPECT_FLOAT_EQ(S.Shot()->GetPos().y, 80.0f);
}

TEST(PredictionPlasmaSnapshot, LastMovementIsKeptButPublicationCannotRestartLifetime)
{
	SPlasmaView S;
	S.Publish(174);
	S.Step();
	ASSERT_NE(S.Shot(), nullptr);
	EXPECT_GT(S.Shot()->GetPos().x, 1000.0f);
	S.Step();
	EXPECT_EQ(S.Shot(), nullptr);
	S.Publish(175);
	ASSERT_NE(S.Shot(), nullptr);
	S.Step();
	EXPECT_EQ(S.Shot(), nullptr);
}

TEST(PredictionPlasmaSnapshot, PredictedDeathDropsShotBeforeItCanHitNearbyTee)
{
	SPlasmaView S;
	S.Publish(100);
	auto Other = S.m_Target;
	Other.m_X = 96;
	auto *pOther = new CCharacter(&S.m_World, 1, &Other);
	S.m_World.InsertEntity(pOther);
	auto *pTarget = S.m_World.GetCharacterById(0);
	ASSERT_NE(pTarget, nullptr);
	pTarget->SetPredictedDead(true);
	S.Step();
	EXPECT_EQ(S.Shot(), nullptr);
	EXPECT_EQ(pOther->m_FreezeTime, 0);
	S.m_World.NetObjAdd(7, NETOBJTYPE_DDNETLASER, &S.m_Shot, nullptr);
	EXPECT_EQ(S.Shot(), nullptr);
}

TEST(PredictionPlasmaSnapshot, MissingTargetSurvivesOnlyWhileItIsHeldByAHook)
{
	SPlasmaView S;
	S.Publish(100);
	auto Hooker = S.m_Target;
	Hooker.m_X = 320;
	Hooker.m_HookState = HOOK_GRABBED;
	Hooker.m_HookedPlayer = 0;
	Hooker.m_HookX = 400;
	Hooker.m_HookY = 80;
	const auto PublishWithoutTarget = [&] {
		++S.m_World.m_GameTick;
		S.m_World.m_PlasmaSnapshot = {0, S.m_World.GameTick() - 1, false};
		S.m_World.NetObjBegin(CTeamsCore{}, 1);
		S.m_World.NetCharAdd(1, &Hooker, nullptr, 0, true);
		S.m_World.NetObjAdd(7, NETOBJTYPE_DDNETLASER, &S.m_Shot, nullptr);
		ASSERT_TRUE(S.m_World.NetObjEnd());
	};
	PublishWithoutTarget();
	ASSERT_NE(S.m_World.GetCharacterById(0), nullptr);
	EXPECT_NE(S.Shot(), nullptr);
	Hooker.m_HookState = HOOK_IDLE;
	Hooker.m_HookedPlayer = -1;
	PublishWithoutTarget();
	EXPECT_EQ(S.m_World.GetCharacterById(0), nullptr);
	EXPECT_EQ(S.Shot(), nullptr);
}

TEST(PredictionPlasmaSnapshot, CopiedPredictionRetainsItsOwnObservationAcrossSourceCorrections)
{
	SPlasmaView S;
	S.Publish(100);
	S.m_Shot.m_FromX = S.m_Shot.m_ToX = 137;
	S.Publish(120);
	CPredictionTestWorld Branch;
	ASSERT_TRUE(Branch.CopyWorld(&S.m_World));
	S.m_Shot.m_FromY = S.m_Shot.m_ToY = 190;
	S.Publish(120);
	++Branch.m_GameTick;
	Branch.Tick();
	const auto *pCopy = Branch.GetEntity(7, CGameWorld::ENTTYPE_PLASMA);
	ASSERT_NE(pCopy, nullptr);
	EXPECT_NEAR(pCopy->GetPos().x, 143.7275f, 0.001f);
	EXPECT_FLOAT_EQ(pCopy->GetPos().y, 80.0f);
	ASSERT_NE(S.Shot(), nullptr);
	EXPECT_EQ(S.Shot()->GetPos(), vec2(137, 190));
}

TEST(PredictionPlasmaSnapshot, LegacyBeamsAndDisabledPredictionDoNotCreateShots)
{
	SPlasmaView S;
	S.m_Shot.m_Flags = LASERFLAG_NO_PREDICT;
	S.Publish(100);
	CNetObj_Laser Legacy{};
	Legacy.m_X = Legacy.m_FromX = Legacy.m_Y = Legacy.m_FromY = 80;
	Legacy.m_StartTick = 100;
	S.m_World.NetObjAdd(7, NETOBJTYPE_LASER, &Legacy, nullptr);
	S.m_World.NetObjAdd(7, protocol7::NETOBJTYPE_LASER, &Legacy, nullptr);
	EXPECT_EQ(S.Shot(), nullptr);
}

TEST(PredictionPlasmaSnapshot, LocalPracticeLaunchDoesNotBorrowNetworkAgeOrPause)
{
	SPlasmaView S;
	S.m_Shot.m_Flags = LASERFLAG_NO_PREDICT;
	S.Publish(120);
	auto Local = ExtractLaserInfoDDNet(&S.m_Shot, nullptr);
	S.m_World.SpawnPlasma(7, Local);
	S.m_World.m_PlasmaSnapshot = {0, 120, true};
	S.Step();
	ASSERT_NE(S.Shot(), nullptr);
	EXPECT_EQ(S.Shot()->GetPos(), vec2(81, 80));
}

TEST(PredictionProjectileSnapshot, ConfirmedOwnerDeathDropsBulletsButMissingOwnerAloneDoesNot)
{
	CPredictionCollisionMap Map;
	CLayers Layers;
	Layers.Init(&Map, false);
	CCollision Collision;
	Collision.Init(&Layers);
	CPredictionTestWorld World;
	World.Init(&Collision, World.TuningList(), nullptr);
	World.m_WorldConfig.m_PredictWeapons = true;
	CNetObj_Character Player{};
	Player.m_X = 400;
	Player.m_Y = 400;
	Player.m_HookedPlayer = -1;
	Player.m_Weapon = WEAPON_GUN;
	World.NetObjBegin(CTeamsCore{}, 0);
	World.NetCharAdd(0, &Player, nullptr, 0, true);
	ASSERT_TRUE(World.NetObjEnd());
	auto *pOwner = World.GetCharacterById(0);
	ASSERT_NE(pOwner, nullptr);
	const auto Add = [&](int Id, int Owner, int Type) {
		CProjectileData Data{};
		Data.m_Type = Type;
		Data.m_Owner = Owner;
		Data.m_StartTick = World.GameTick();
		Data.m_StartPos = vec2(80, 80);
		Data.m_StartVel = vec2(1, 0);
		Data.m_ExtraInfo = true;
		World.InsertEntity(new CProjectile(&World, Id, &Data), true);
	};
	Add(10, 0, WEAPON_GUN);
	Add(11, 0, WEAPON_SHOTGUN);
	Add(12, 0, WEAPON_GRENADE);
	Add(13, 2, WEAPON_GUN);
	Add(14, -1, WEAPON_SHOTGUN);
	CProjectileData Legacy{};
	Legacy.m_Type = WEAPON_GUN;
	Legacy.m_Owner = -1;
	Legacy.m_StartTick = World.GameTick();
	Legacy.m_StartPos = vec2(421, 400);
	Legacy.m_StartVel = vec2(1, 0);
	World.NetObjAdd(15, Legacy);
	auto *pInferred = static_cast<CProjectile *>(World.GetEntity(15, CGameWorld::ENTTYPE_PROJECTILE));
	ASSERT_NE(pInferred, nullptr);
	ASSERT_EQ(pInferred->GetOwner(), 0);
	pOwner->SetPredictedDead(true);
	++World.m_GameTick;
	World.Tick();
	EXPECT_EQ(World.GetEntity(10, CGameWorld::ENTTYPE_PROJECTILE), nullptr);
	EXPECT_EQ(World.GetEntity(11, CGameWorld::ENTTYPE_PROJECTILE), nullptr);
	EXPECT_NE(World.GetEntity(12, CGameWorld::ENTTYPE_PROJECTILE), nullptr);
	EXPECT_NE(World.GetEntity(13, CGameWorld::ENTTYPE_PROJECTILE), nullptr);
	EXPECT_NE(World.GetEntity(14, CGameWorld::ENTTYPE_PROJECTILE), nullptr);
	EXPECT_EQ(World.GetEntity(15, CGameWorld::ENTTYPE_PROJECTILE), pInferred);
	// 明确的发射者信息到达后，同一枚子弹才可以使用死亡销毁规则。
	Legacy.m_ExtraInfo = true;
	Legacy.m_Owner = 0;
	World.NetObjAdd(15, Legacy);
	++World.m_GameTick;
	World.Tick();
	EXPECT_EQ(World.GetEntity(15, CGameWorld::ENTTYPE_PROJECTILE), nullptr);
}
