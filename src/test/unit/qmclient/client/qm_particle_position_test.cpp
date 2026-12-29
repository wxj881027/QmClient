#include <game/client/components/particles.h>

#include <gtest/gtest.h>

#include <limits>
#include <memory>
#include <vector>

TEST(QmParticlePosition, OrdinaryAndOffMapCoordinatesCanCollide)
{
	EXPECT_TRUE(CParticle::CanCollideAt(vec2(0.0f, 0.0f)));
	EXPECT_TRUE(CParticle::CanCollideAt(vec2(-0.75f, 32.5f)));
	EXPECT_TRUE(CParticle::CanCollideAt(vec2(-100000.0f, 100000.0f)));
}

TEST(QmParticlePosition, KeepsExactlyRepresentableIntLowerBoundary)
{
	EXPECT_TRUE(CParticle::CanCollideAt(vec2(-2147483648.0f, 0.0f)));
	EXPECT_FALSE(CParticle::CanCollideAt(vec2(std::nextafter(-2147483648.0f, -std::numeric_limits<float>::infinity()), 0.0f)));
}

TEST(QmParticlePosition, RejectsIntMaximumRoundedUpToFloat)
{
	EXPECT_FALSE(CParticle::CanCollideAt(vec2(static_cast<float>(std::numeric_limits<int>::max()), 0.0f)));
	EXPECT_TRUE(CParticle::CanCollideAt(vec2(std::nextafter(2147483648.0f, 0.0f), 0.0f)));
	EXPECT_FALSE(CParticle::CanCollideAt(vec2(0.0f, 2147483648.0f)));
}

TEST(QmParticlePosition, RejectsNonFiniteCollisionCoordinates)
{
	for(float Value : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()})
	{
		EXPECT_FALSE(CParticle::CanCollideAt(vec2(Value, 0.0f)));
		EXPECT_FALSE(CParticle::CanCollideAt(vec2(0.0f, Value)));
	}
}

TEST(QmParticleMovement, ValidationDoesNotChangeOrdinaryTrajectory)
{
	CParticle Particle;
	Particle.SetDefault();
	Particle.m_Pos = vec2(10.25f, -4.5f);
	Particle.m_Vel = vec2(20.0f, 30.0f);
	EXPECT_TRUE(Particle.CanMove(vec2(2.0f, 3.0f)));
	EXPECT_EQ(Particle.m_Pos, vec2(10.25f, -4.5f));
	EXPECT_EQ(Particle.m_Vel, vec2(20.0f, 30.0f));
}

TEST(QmParticleMovement, RejectsInvalidCurrentPointEvenWhenEndpointIsValid)
{
	CParticle Particle;
	Particle.SetDefault();
	Particle.m_Pos = vec2(2147483648.0f, 0.0f);
	EXPECT_FALSE(Particle.CanMove(vec2(-2147483648.0f, 0.0f)));
}

TEST(QmParticleMovement, RejectsEndpointOutsideCollisionIntegerRange)
{
	CParticle Particle;
	Particle.SetDefault();
	Particle.m_Pos = vec2(std::nextafter(2147483648.0f, 0.0f), 0.0f);
	EXPECT_FALSE(Particle.CanMove(vec2(256.0f, 0.0f)));
	EXPECT_TRUE(Particle.CanMove(vec2(-256.0f, 0.0f)));
}

TEST(QmParticleMovement, OffMapMotionInsideNumericDomainIsKept)
{
	CParticle Particle;
	Particle.SetDefault();
	Particle.m_Pos = vec2(-100000.0f, 100000.0f);
	EXPECT_TRUE(Particle.CanMove(vec2(-50.0f, 50.0f)));
}

TEST(QmParticleMovement, RejectsOverflowedEndpointWithoutCollision)
{
	CParticle Particle;
	Particle.SetDefault();
	Particle.m_Collides = false;
	Particle.m_Pos = vec2(std::numeric_limits<float>::max(), 0.0f);
	EXPECT_FALSE(Particle.CanMove(vec2(std::numeric_limits<float>::max(), 0.0f)));
}

TEST(QmParticleMovement, RejectsNonFiniteDisplacement)
{
	CParticle Particle;
	Particle.SetDefault();
	for(float Value : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()})
	{
		EXPECT_FALSE(Particle.CanMove(vec2(Value, 0.0f)));
		EXPECT_FALSE(Particle.CanMove(vec2(0.0f, Value)));
	}
}

TEST(QmParticleMovement, NonCollidingParticleKeepsLargeFiniteCoordinates)
{
	CParticle Particle;
	Particle.SetDefault();
	Particle.m_Collides = false;
	Particle.m_Pos = vec2(4294967296.0f, -4294967296.0f);
	EXPECT_TRUE(Particle.CanMove(vec2(0.0f, 0.0f)));
	EXPECT_TRUE(Particle.CanMove(vec2(1024.0f, -1024.0f)));
}

TEST(QmParticleMovement, NonCollidingParticleStillRejectsNonFiniteState)
{
	CParticle Particle;
	Particle.SetDefault();
	Particle.m_Collides = false;
	Particle.m_Pos = vec2(std::numeric_limits<float>::quiet_NaN(), 0.0f);
	EXPECT_FALSE(Particle.CanMove(vec2(0.0f, 0.0f)));
}

TEST(QmParticleSprite, AgedSpawnAndReusedSlotsKeepPositionTintAndInterpolation)
{
	CParticle Particle;
	Particle.SetDefault();
	Particle.m_Pos = vec2(7.5f, -9.25f);
	Particle.m_Rot = 0.875f;
	Particle.m_LifeSpan = 2.f;
	Particle.m_Spr = 7;
	Particle.m_Color = ColorRGBA(0.625f, 0.25f, 1.f, 0.1f);
	Particle.m_StartSize = 8.f;
	Particle.m_EndSize = 24.f;
	Particle.m_UseAlphaFading = true;
	Particle.m_StartAlpha = 0.75f;
	Particle.m_EndAlpha = 0.25f;
	qm_particles::SMotion Motion;
	qm_particles::SSprite Sprite;
	Motion.Start(Particle, 0.5f, Sprite);
	EXPECT_FLOAT_EQ(Sprite.m_Info.m_Scale, 12.f);
	EXPECT_EQ(Sprite.m_Info.m_Pos, Particle.m_Pos);
	EXPECT_EQ(Sprite.m_Info.m_Rotation, Particle.m_Rot);
	EXPECT_EQ(Sprite.m_Color, Particle.m_Color.WithAlpha(0.625f));
	Motion.m_Life = 2.f;
	Motion.UpdateSprite(Sprite);
	EXPECT_FLOAT_EQ(Sprite.m_Info.m_Scale, 24.f);
	EXPECT_EQ(Sprite.m_Color, Particle.m_Color.WithAlpha(0.25f));

	Particle.m_UseAlphaFading = false;
	Particle.m_Spr = 11;
	Motion.Start(Particle, 0.f, Sprite);
	EXPECT_EQ(Sprite.m_Color, Particle.m_Color);
	EXPECT_FLOAT_EQ(Sprite.m_Info.m_Scale, 8.f);
	EXPECT_EQ(Sprite.m_Spr, 11);
}

TEST(QmParticleSprite, StationaryShortcutExcludesCollisionGravityAndInvalidFriction)
{
	CParticle Particle;
	Particle.SetDefault();
	Particle.m_LifeSpan = 1.f;
	Particle.m_Spr = 3;
	qm_particles::SMotion Motion;
	qm_particles::SSprite Sprite;
	const auto Stationary = [&] {
		Motion.Start(Particle, 0.f, Sprite);
		return Motion.m_Stationary;
	};
	EXPECT_FALSE(Stationary());
	Particle.m_Collides = false;
	EXPECT_TRUE(Stationary());
	Particle.m_Gravity = -30.f;
	EXPECT_FALSE(Stationary());
	Particle.m_Gravity = 0.f;
	Particle.m_Vel.y = -0.001f;
	EXPECT_FALSE(Stationary());
	Particle.m_Vel.y = 0.f;
	Particle.m_Friction = std::numeric_limits<float>::infinity();
	EXPECT_FALSE(Stationary());
}

TEST(QmParticleSprite, ViewMasksPreserveNewestFirstOrderAndResetBetweenCameras)
{
	qm_particles::SVisibleSlots Slots{};
	const auto Read = [&](bool Shell) {
		std::vector<int> vIndices;
		Slots.Visit(Shell, [&](int Slot) { vIndices.push_back(Slot); });
		return vIndices;
	};
	Slots.Select(0, true, true);
	Slots.Select(31, true, true);
	Slots.Select(17, false, true);
	Slots.Select(5, true, true);
	EXPECT_EQ(Read(false), (std::vector<int>{31, 5, 0}));
	EXPECT_EQ(Read(true), (std::vector<int>{31, 17, 5, 0}));
	Slots = {};
	Slots.Select(16, false, true);
	EXPECT_TRUE(Read(false).empty());
	EXPECT_EQ(Read(true), (std::vector<int>{16}));
}

TEST(QmParticleBurst, CapacityAndInvalidPositionsDoNotShortenTheGeneratorSequence)
{
	const vec2 Pos(30.5f, 42.f);
	int Generated = 0;
	std::vector<int> vStored;
	const auto Generate = [&](CParticle &Particle) {
		EXPECT_EQ(Particle.m_Rot, 0.f);
		EXPECT_TRUE(Particle.m_Collides);
		Particle.m_Spr = Generated++;
		Particle.m_Rot = 1.f;
	};
	const auto Store = [&](const CParticle &Particle) {
		EXPECT_EQ(Particle.m_Pos, Pos);
		vStored.push_back(Particle.m_Spr);
	};
	EXPECT_EQ(qm_particles::EmitBurst(Pos, 5, 2, Generate, Store), 2);
	EXPECT_EQ(qm_particles::EmitBurst(Pos, 3, 0, Generate, Store), 0);
	EXPECT_EQ(qm_particles::EmitBurst({std::numeric_limits<float>::infinity(), 0}, 4, 4, Generate, Store), 0);
	EXPECT_EQ(qm_particles::EmitBurst(Pos, 2, 4, Generate, Store), 2);
	EXPECT_EQ(Generated, 14);
	EXPECT_EQ(vStored, (std::vector<int>{0, 1, 12, 13}));
}

namespace
{
	CParticle ParticleWithId(int Id)
	{
		CParticle Particle;
		Particle.SetDefault();
		Particle.m_Spr = Id;
		Particle.m_LifeSpan = 5.f;
		Particle.m_Pos = vec2(float(Id), 0);
		Particle.m_Vel = vec2(-float(Id), 1.f);
		Particle.m_StartSize = Particle.m_EndSize = 8.f;
		Particle.m_Color = ColorRGBA(0.123456f, 0.765432f, 0.2f, float(Id) / 2048.f);
		return Particle;
	}
}

TEST(QmParticlePool, ExpiryDropsAMiddlePageWithoutReorderingTheSurvivingInstances)
{
	using namespace qm_particles;
	CParticlePool<2, 128> Pool;
	for(int Id = 0; Id < 98; ++Id)
		ASSERT_TRUE(Pool.Append(0, ParticleWithId(Id), 0.f));
	int Next = 97;
	Pool.Update(0, [&](SMotion &, SSprite &Sprite) {
		EXPECT_EQ(Sprite.m_Spr, Next--);
		return Sprite.m_Spr == 0 || Sprite.m_Spr == 31 || Sprite.m_Spr == 64 || Sprite.m_Spr == 97;
	});
	EXPECT_EQ(Next, -1);
	ASSERT_TRUE(Pool.Append(0, ParticleWithId(98), 0.f));
	ASSERT_TRUE(Pool.Append(1, ParticleWithId(99), 0.f));

	std::vector<int> vIds;
	Pool.VisitPages(0, [&](const SPage &Page) {
		Page.VisitVisible({{-10, -10}, {120, 10}}, 1.f, [&](int Slot, bool Body) {
			EXPECT_TRUE(Body);
			vIds.push_back(Page.m_aSprites[Slot].m_Spr);
		});
	});
	EXPECT_EQ(vIds, (std::vector<int>{98, 97, 64, 31, 0}));
	EXPECT_EQ(Pool.Available(), 122);
	EXPECT_EQ(Pool.Newest(1).m_Spr, 99);
}

TEST(QmParticlePool, SparseBurstsKeepMotionAndUnroundedColorWhenSpaceRunsOut)
{
	using namespace qm_particles;
	CParticlePool<2, 96> Pool;
	ASSERT_TRUE(Pool.Append(1, ParticleWithId(1700), 2.f));
	// 每轮只保留最后一粒。总发射量多次超过池容量，另一组始终保留一粒。
	for(int Burst = 0; Burst < 40; ++Burst)
	{
		for(int i = 0; i < 32; ++i)
			ASSERT_TRUE(Pool.Append(0, ParticleWithId(Burst * 32 + i), 0.25f));
		Pool.Update(0, [](SMotion &, SSprite &Sprite) { return Sprite.m_Spr % 32 == 31; });
		ASSERT_EQ(Pool.Available(), 94 - Burst);
	}
	int Expected = 1279;
	Pool.Update(0, [&](SMotion &Motion, SSprite &Sprite) {
		const auto Original = ParticleWithId(Expected);
		EXPECT_EQ(Sprite.m_Spr, Original.m_Spr);
		EXPECT_EQ(Sprite.m_Info.m_Pos, Original.m_Pos);
		EXPECT_EQ(Sprite.m_Color, Original.m_Color);
		EXPECT_EQ(Motion.m_Vel, Original.m_Vel);
		EXPECT_EQ(Motion.m_Life, 0.25f);
		Expected -= 32;
		return true;
	});
	EXPECT_EQ(Expected, -1);
	EXPECT_EQ(Pool.Newest(1).m_Color, ParticleWithId(1700).m_Color);
}

TEST(QmParticlePool, WorldAndPreviewShareCapacityAndReleaseOnlyTheirOwnSlots)
{
	using TPool = qm_particles::CParticlePool<CParticles::NUM_GROUPS>;
	auto pPool = std::make_unique<TPool>();
	const auto Particle = ParticleWithId(7);
	constexpr int World = CParticles::GROUP_GENERAL;
	constexpr int Preview = CParticles::GROUP_PREVIEW_EXTRA;
	ASSERT_EQ(pPool->Available(), 8192);
	for(int i = 0; i < 8192; ++i)
		ASSERT_TRUE(pPool->Append(i % 2 ? World : Preview, Particle, 0.f));
	EXPECT_FALSE(pPool->Append(World, Particle, 0.f));
	pPool->Clear(Preview);
	pPool->Clear(Preview);
	EXPECT_EQ(pPool->Available(), 4096);
	EXPECT_TRUE(pPool->Empty(Preview));
	EXPECT_FALSE(pPool->Empty(World));
	for(int i = 0; i < 4096; ++i)
		ASSERT_TRUE(pPool->Append(World, Particle, 0.f));
	EXPECT_FALSE(pPool->Append(Preview, Particle, 0.f));
	pPool->Reset();
	EXPECT_TRUE(pPool->Empty());
	EXPECT_EQ(pPool->Available(), 8192);
	ASSERT_TRUE(pPool->Append(Preview, ParticleWithId(12), 0.f));
	EXPECT_EQ(pPool->Newest(Preview).m_Spr, 12);
	EXPECT_TRUE(pPool->Empty(World));
}

TEST(QmParticlePool, TheSamePageHasIndependentBodyShellAndBlurVisibilityInEachView)
{
	using namespace qm_particles;
	CParticlePool<1, 32> Pool;
	const SView Main{{-20, -20}, {20, 20}};
	const SView Mini{{38, -10}, {42, 10}};
	const auto Visible = [&](const SView &View, float Factor) {
		std::vector<int> vIds;
		Pool.VisitPages(0, [&](const SPage &Page) {
			Page.VisitVisible(View, Factor, [&](int Slot, bool Body) {
				const int Id = Page.m_aSprites[Slot].m_Spr;
				vIds.push_back(Body ? Id : -Id);
			});
		});
		return vIds;
	};
	ASSERT_TRUE(Pool.Append(0, ParticleWithId(40), 0.f));
	EXPECT_TRUE(Visible(Main, 2.f).empty());
	EXPECT_EQ(Visible(Main, 4.f), (std::vector<int>{-40}));
	EXPECT_EQ(Visible(Mini, 1.f), (std::vector<int>{40}));
	ASSERT_TRUE(Pool.Append(0, ParticleWithId(29), 0.f));
	EXPECT_EQ(Visible(Main, 2.f), (std::vector<int>{-29}));
	EXPECT_EQ(Visible(Main, 4.f), (std::vector<int>{-29, -40}));
	Pool.Update(0, [](SMotion &, SSprite &Sprite) {
		Sprite.m_Info.m_Pos = vec2(-20, -20);
		Sprite.m_Info.m_Scale = 0.f;
		return Sprite.m_Spr == 40;
	});
	EXPECT_EQ(Visible(Main, 1.f), (std::vector<int>{40}));
	EXPECT_TRUE(Visible(Mini, 4.f).empty());
	EXPECT_EQ(Pool.Newest(0).m_Spr, 40);
}

TEST(QmParticlePool, AnOveragedShrinkingSpriteStillUsesTheSignedSizeAtTheViewportEdge)
{
	using namespace qm_particles;
	CParticlePool<1, 32> Pool;
	CParticle Particle = ParticleWithId(20);
	Particle.m_EndSize = 0.f;
	ASSERT_TRUE(Pool.Append(0, Particle, 6.f));
	ASSERT_LT(Pool.Newest(0).m_Info.m_Scale, 0.f);
	Pool.VisitPages(0, [](const SPage &Page) {
		Page.VisitVisible({{-20, -20}, {20, 20}}, 1.f, [](int, bool) { ADD_FAILURE(); });
	});
}
