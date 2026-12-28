#include <game/client/components/particles.h>

#include <gtest/gtest.h>

#include <limits>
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
