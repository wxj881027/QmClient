#include <generated/protocol.h>

#include <game/client/laser_data.h>
#include <game/client/prediction/entities/laser.h>
#include <game/client/prediction/entities/projectile.h>
#include <game/client/projectile_data.h>
#include <game/collision.h>
#include <game/layers.h>
#include <game/mapitems.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>
#include <test/support/prediction_quad_map.h>
#include <test/support/prediction_world.h>

#include <cmath>
#include <limits>
#include <utility>

namespace
{
	// 只开放标记的观察点，构造、反射和移除仍由生产激光和预测世界完成。
	class CObservedLaser final : public CLaser
	{
	public:
		using CEntity::IsMarkedForDestroy;
		using CLaser::CLaser;
	};

	CProjectileData ProjectileData(int StartTick, int Type = WEAPON_GUN)
	{
		CProjectileData Data{};
		Data.m_StartPos = vec2(0, 0);
		Data.m_StartVel = vec2(1, 0);
		Data.m_StartTick = StartTick;
		Data.m_Type = Type;
		return Data;
	}

	void AddSpentLaser(CPredictionTestWorld &World, int StartTick)
	{
		World.TuningList()->m_LaserReach = -1.0f;
		CLaserData Data{};
		Data.m_From = vec2(0, 0);
		Data.m_To = vec2(1, 0);
		Data.m_Type = LASERTYPE_RIFLE;
		Data.m_StartTick = StartTick;
		World.InsertEntity(new CLaser(&World, 7, &Data));
	}
}

TEST(PredictionEntityNumeric, PastProjectileLifetimeDoesNotWrapIntoFuture)
{
	CPredictionTestWorld World;
	World.m_GameTick = 200;
	World.TuningList()->m_GunLifetime = 2.0f;
	const auto Data = ProjectileData(std::numeric_limits<int>::min());
	CProjectile Projectile(&World, 7, &Data);
	EXPECT_EQ(Projectile.GetLifeSpan(), -2147483748LL);
	EXPECT_EQ(Projectile.GetData().m_StartTick, std::numeric_limits<int>::min());
}

TEST(PredictionEntityNumeric, FutureProjectileLifetimeDoesNotWrapNegative)
{
	CPredictionTestWorld World;
	World.m_GameTick = -200;
	World.TuningList()->m_GunLifetime = 2.0f;
	const auto Data = ProjectileData(std::numeric_limits<int>::max());
	CProjectile Projectile(&World, 7, &Data);
	EXPECT_EQ(Projectile.GetLifeSpan(), 2147483947LL);
}

TEST(PredictionEntityNumeric, OrdinaryProjectileLifetimesKeepNegativeSentinels)
{
	CPredictionTestWorld World;
	World.TuningList()->m_GunLifetime = 2.0f;
	const auto Data = ProjectileData(0);
	for(const auto &[Tick, Expected] : {std::pair{99, 1}, {100, 0}, {101, -1}, {102, -2}})
	{
		SCOPED_TRACE(Tick);
		World.m_GameTick = Tick;
		CProjectile Projectile(&World, 7, &Data);
		EXPECT_EQ(Projectile.GetLifeSpan(), Expected);
	}
}

TEST(PredictionEntityNumeric, MatchingDDRaceShotgunRefreshKeepsWideLifetime)
{
	CPredictionTestWorld World;
	World.m_GameTick = 1000;
	World.m_WorldConfig.m_IsDDRace = true;
	World.m_WorldConfig.m_PredictWeapons = true;
	const auto Data = ProjectileData(std::numeric_limits<int>::min(), WEAPON_SHOTGUN);
	auto *pProjectile = new CProjectile(&World, 7, &Data);
	World.InsertEntity(pProjectile);
	ASSERT_EQ(pProjectile->GetLifeSpan(), -2147483648LL);
	World.m_GameTick = 2000;
	CNetObj_Projectile Net{};
	Net.m_Type = WEAPON_SHOTGUN;
	Net.m_VelX = 100;
	Net.m_StartTick = std::numeric_limits<int>::min();
	World.NetObjAdd(7, NETOBJTYPE_PROJECTILE, &Net, nullptr);
	ASSERT_EQ(World.GetEntity(7, CGameWorld::ENTTYPE_PROJECTILE), pProjectile);
	EXPECT_EQ(pProjectile->GetLifeSpan(), -2147484648LL);
	EXPECT_EQ(pProjectile->SnapTicks(), 0);
}

TEST(PredictionEntityNumeric, WorldCopiesPreserveWideLifetimeAndWireStartTick)
{
	CPredictionTestWorld Source, Linked, Clean;
	Source.m_GameTick = -200;
	Source.TuningList()->m_GunLifetime = 2.0f;
	const auto Data = ProjectileData(std::numeric_limits<int>::max());
	Source.InsertEntity(new CProjectile(&Source, 7, &Data));
	ASSERT_TRUE(Linked.CopyWorld(&Source));
	ASSERT_TRUE(Clean.CopyWorldClean(&Source));
	for(CGameWorld *pWorld : {&Linked, &Clean})
	{
		auto *pProjectile = static_cast<CProjectile *>(pWorld->GetEntity(7, CGameWorld::ENTTYPE_PROJECTILE));
		ASSERT_NE(pProjectile, nullptr);
		EXPECT_EQ(pProjectile->GetLifeSpan(), 2147483947LL);
		EXPECT_EQ(pProjectile->GetData().m_StartTick, std::numeric_limits<int>::max());
	}
}

TEST(PredictionEntityNumeric, ProjectileComputedOutOfRangePointIsRemovedBeforeMapQuery)
{
	CCollision Collision;
	CPredictionTestWorld World;
	World.Init(&Collision, World.TuningList(), nullptr);
	World.m_GameTick = 1;
	World.TuningList()->m_GunSpeed = 6400.0f;
	World.TuningList()->m_GunCurvature = 0.0f;
	auto Data = ProjectileData(0);
	Data.m_StartPos = vec2(std::nextafter(2147483648.0f, 0.0f), 0);
	auto *pProjectile = new CProjectile(&World, 7, &Data);
	World.InsertEntity(pProjectile);
	const int64_t LifeSpan = pProjectile->GetLifeSpan();
	// 默认碰撞对象没有地图；被测路径必须在访问瓦片之前拒绝几何。
	pProjectile->Tick();
	EXPECT_EQ(pProjectile->GetLifeSpan(), LifeSpan);
	World.Tick();
	EXPECT_EQ(CGameWorld::CEntityIterator(&World, CGameWorld::ENTTYPE_PROJECTILE).Next(), nullptr);
}

TEST(PredictionEntityNumeric, LayerClipRejectsInvalidNumericPositions)
{
	CCollision Collision;
	CPredictionTestWorld World;
	World.Init(&Collision, World.TuningList(), nullptr);
	CEntity Entity(&World, CGameWorld::ENTTYPE_FLAG);
	const float Nan = std::numeric_limits<float>::quiet_NaN();
	const float Infinity = std::numeric_limits<float>::infinity();
	for(const vec2 Pos : {vec2(Nan, 0), vec2(0, Nan), vec2(Infinity, 0), vec2(0, -Infinity), vec2(2147483648.0f, 0)})
		EXPECT_TRUE(Entity.GameLayerClipped(Pos));
}

TEST(PredictionEntityNumeric, LayerClipKeepsExistingTwoHundredTileMargin)
{
	CCollision Collision;
	CPredictionTestWorld World;
	World.Init(&Collision, World.TuningList(), nullptr);
	CEntity Entity(&World, CGameWorld::ENTTYPE_FLAG);
	for(const vec2 Pos : {vec2(6431, 0), vec2(-6431, 0), vec2(0, 6431), vec2(0, -6431)})
		EXPECT_FALSE(Entity.GameLayerClipped(Pos));
	for(const vec2 Pos : {vec2(6432, 0), vec2(-6432, 0), vec2(0, 6432), vec2(0, -6432), vec2(-2147483648.0f, 0), vec2(2147483520.0f, 0)})
		EXPECT_TRUE(Entity.GameLayerClipped(Pos));
}

TEST(PredictionEntityNumeric, BaseConstructionInitializesGameLayerForStackCopies)
{
	CPredictionTestWorld World;
	CEntity Source(&World, CGameWorld::ENTTYPE_FLAG);
	CEntity Copy(Source);
	EXPECT_EQ(Source.m_Number, 0);
	EXPECT_EQ(Source.m_Layer, LAYER_GAME);
	EXPECT_EQ(Copy.m_Number, Source.m_Number);
	EXPECT_EQ(Copy.m_Layer, Source.m_Layer);
}

TEST(PredictionEntityNumeric, NonVanillaLaserDelayHandlesOppositeTickExtremes)
{
	CPredictionTestWorld World;
	World.m_GameTick = std::numeric_limits<int>::max();
	AddSpentLaser(World, std::numeric_limits<int>::min());
	World.Tick();
	EXPECT_EQ(CGameWorld::CEntityIterator(&World, CGameWorld::ENTTYPE_LASER).Next(), nullptr);
}

TEST(PredictionEntityNumeric, NonVanillaLaserDelayKeepsStrictFractionalThreshold)
{
	CPredictionTestWorld World;
	World.TuningList()->m_LaserBounceDelay = 150.0f;
	World.m_GameTick = std::numeric_limits<int>::max() - 1;
	AddSpentLaser(World, std::numeric_limits<int>::max() - 8);
	World.Tick();
	ASSERT_NE(CGameWorld::CEntityIterator(&World, CGameWorld::ENTTYPE_LASER).Next(), nullptr);
	World.m_GameTick = std::numeric_limits<int>::max();
	World.Tick();
	EXPECT_EQ(CGameWorld::CEntityIterator(&World, CGameWorld::ENTTYPE_LASER).Next(), nullptr);
}

TEST(PredictionEntityNumeric, VanillaLaserKeepsExistingUpperTickFloatRounding)
{
	CPredictionTestWorld World;
	World.m_WorldConfig.m_IsVanilla = true;
	World.TuningList()->m_LaserBounceDelay = 0.0f;
	World.m_GameTick = std::numeric_limits<int>::max();
	AddSpentLaser(World, std::numeric_limits<int>::max() - 1);
	World.Tick();
	EXPECT_NE(CGameWorld::CEntityIterator(&World, CGameWorld::ENTTYPE_LASER).Next(), nullptr);
}

TEST(PredictionEntityNumeric, LocalLaserComputedOutOfRangeEndpointIsRemovedBeforeMapQuery)
{
	CCollision Collision;
	CPredictionTestWorld World;
	World.Init(&Collision, World.TuningList(), nullptr);
	const vec2 Start(std::nextafter(2147483648.0f, 0.0f), 0);
	auto *pLaser = new CObservedLaser(&World, Start, vec2(1, 0), 128.0f, -1, WEAPON_LASER);
	EXPECT_EQ(pLaser->GetPos(), Start);
	EXPECT_EQ(pLaser->GetFrom(), Start);
	EXPECT_TRUE(pLaser->IsMarkedForDestroy());
	World.Tick();
	EXPECT_EQ(CGameWorld::CEntityIterator(&World, CGameWorld::ENTTYPE_LASER).Next(), nullptr);
}

TEST(PredictionEntityNumeric, LaserHitsAndReflectsFromQuadWithoutAllocatingForEitherRay)
{
	CPredictionQuadMap Map;
	CLayers Layers;
	Layers.Init(&Map, false);
	CCollision Collision;
	Collision.Init(&Layers);
	Collision.SetQmAxiomQuadCollision(true);
	ASSERT_TRUE(Collision.QmAxiomQuadCollisionEnabled());

	CPredictionTestWorld World;
	World.Init(&Collision, World.TuningList(), nullptr);
	World.TuningList()->m_LaserBounceDelay = 0.0f;
	const vec2 Start(16, 48);
	const vec2 Direction(1, 0);
	constexpr float Reach = 128.0f;
	World.TuningList()->m_LaserBounceNum = 1;
	World.TuningList()->m_LaserBounceCost = 0.0f;
	const CObservedLaser *pLaser;
	size_t Allocations;
	{
		// 只允许激光实体本身的分配。碰撞索引在加载时构造，射线与反射都不得再申请内存。
		CPredictionAllocationFailure Failure(1);
		pLaser = new CObservedLaser(&World, Start, Direction, Reach, -1, WEAPON_LASER);
		Allocations = Failure.Attempts();
	}
	ASSERT_EQ(Allocations, 1u);
	ASSERT_FALSE(pLaser->IsMarkedForDestroy());
	EXPECT_EQ(pLaser->GetFrom(), Start);
	const vec2 Contact = pLaser->GetPos();
	EXPECT_NEAR(Contact.x, 31.99f, 0.001f);
	EXPECT_FLOAT_EQ(Contact.y, Start.y);

	++World.m_GameTick;
	{
		CPredictionAllocationFailure Failure;
		World.Tick();
		Allocations = Failure.Attempts();
	}
	ASSERT_EQ(Allocations, 0u);
	ASSERT_EQ(CGameWorld::CEntityIterator(&World, CGameWorld::ENTTYPE_LASER).Next(), pLaser);
	EXPECT_EQ(pLaser->GetFrom(), Contact);
	EXPECT_NEAR(pLaser->GetPos().x, Contact.x - (Reach - distance(Start, Contact)), 0.001f);
	EXPECT_FLOAT_EQ(pLaser->GetPos().y, Start.y);
	++World.m_GameTick;
	World.Tick();
	EXPECT_EQ(CGameWorld::CEntityIterator(&World, CGameWorld::ENTTYPE_LASER).Next(), nullptr);
}
