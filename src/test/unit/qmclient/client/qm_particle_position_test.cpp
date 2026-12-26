#include <game/client/components/particles.h>

#include <gtest/gtest.h>

#include <limits>
#include <vector>

TEST(QmParticleRender, FadingUsesTheEffectAlphaAndPreservesTheParticleColor)
{
	CParticle Particle;
	Particle.SetDefault();
	Particle.m_Color = ColorRGBA(0.25f, 0.5f, 0.75f, 0.15f);
	EXPECT_EQ(Particle.RenderColor(0.5f), Particle.m_Color);
	Particle.m_UseAlphaFading = true;
	Particle.m_StartAlpha = 1.0f;
	Particle.m_EndAlpha = 0.0f;
	EXPECT_EQ(Particle.RenderColor(0.25f), ColorRGBA(0.25f, 0.5f, 0.75f, 0.75f));
	EXPECT_FLOAT_EQ(Particle.m_Color.a, 0.15f);
}

TEST(QmParticleRender, CombinesOnlyAdjacentSpritesWithIdenticalSubmittedColor)
{
	CParticleRenderBatch::TInstances aInstances;
	CParticleRenderBatch Batch(aInstances);
	std::vector<int> vSprites;
	std::vector<int> vCounts;
	std::vector<int> vAlphas;
	std::vector<float> vPositions;
	const auto Submit = [&](int Sprite, ColorRGBA Color, const IGraphics::SRenderSpriteInfo *pInstances, int Count) {
		vSprites.push_back(Sprite);
		vCounts.push_back(Count);
		vAlphas.push_back(IGraphics::NormalizeColor(Color).a);
		for(int i = 0; i < Count; ++i)
			vPositions.push_back(pInstances[i].m_Pos.x);
	};
	Batch.Flush(Submit);
	Batch.Add(1, ColorRGBA(1, 1, 1, 0.5f), {{10, 0}, 1, 0}, Submit);
	Batch.Add(1, ColorRGBA(1, 1, 1, 0.501f), {{20, 0}, 1, 0}, Submit);
	Batch.Add(1, ColorRGBA(1, 1, 1, 0.49f), {{30, 0}, 1, 0}, Submit);
	Batch.Add(2, ColorRGBA(1, 1, 1, 0.49f), {{40, 0}, 1, 0}, Submit);
	Batch.Add(1, ColorRGBA(1, 1, 1, 0.49f), {{50, 0}, 1, 0}, Submit);
	Batch.Add(1, ColorRGBA(0, 1, 1, 0.49f), {{60, 0}, 1, 0}, Submit);
	Batch.Flush(Submit);
	Batch.Flush(Submit);
	EXPECT_EQ(vSprites, (std::vector<int>{1, 1, 2, 1, 1}));
	EXPECT_EQ(vCounts, (std::vector<int>{2, 1, 1, 1, 1}));
	EXPECT_EQ(vAlphas, (std::vector<int>{128, 125, 125, 125, 125}));
	EXPECT_EQ(vPositions, (std::vector<float>{10, 20, 30, 40, 50, 60}));
}

TEST(QmParticleRender, ReusesInstanceStorageWithoutLosingTheFirstParticleAfterCapacity)
{
	CParticleRenderBatch::TInstances aInstances;
	CParticleRenderBatch Batch(aInstances);
	std::vector<int> vCounts;
	const auto Submit = [&](int, ColorRGBA, const IGraphics::SRenderSpriteInfo *pInstances, int Count) {
		vCounts.push_back(Count);
		ASSERT_GT(Count, 0);
		EXPECT_EQ(pInstances[0].m_Pos.x, vCounts.size() == 1 ? 0.0f : static_cast<float>(gs_GraphicsMaxParticlesRenderCount));
		EXPECT_FLOAT_EQ(pInstances[Count - 1].m_Rotation, -0.5f);
	};
	for(size_t i = 0; i <= gs_GraphicsMaxParticlesRenderCount; ++i)
		Batch.Add(3, ColorRGBA(1, 1, 1, 1), {{static_cast<float>(i), 0}, 1.25f, -0.5f}, Submit);
	Batch.Flush(Submit);
	EXPECT_TRUE(Batch.Empty());
	EXPECT_EQ(vCounts, (std::vector<int>{static_cast<int>(gs_GraphicsMaxParticlesRenderCount), 1}));
}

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
