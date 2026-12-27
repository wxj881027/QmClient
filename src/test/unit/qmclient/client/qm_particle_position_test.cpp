#include <game/client/components/damageind.h>
#include <game/client/components/particles.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>

#include <limits>
#include <vector>

namespace
{
	class CParticleGraphics final : public CIconBenchmarkGraphics
	{
	public:
		using CIconBenchmarkGraphics::SetColor;
		std::vector<TQuadVertices> m_vQuads;
		std::vector<size_t> m_vBatchSizes;
		float m_Rotation = 0.0f;
		ColorRGBA m_Color;
		CQuadItem m_Rotated{};
		ColorRGBA m_RotatedColor;
		float m_RotatedAngle = 0.0f;
		size_t m_QuadsBeforeRotation = 0;

		void QuadsSetRotation(float Angle) override { m_Rotation = Angle; }
		void SetColor(ColorRGBA Color) override { m_Color = Color; }
		void QuadsDrawVertices(std::span<const TQuadVertices> Quads) override
		{
			m_vBatchSizes.push_back(Quads.size());
			m_vQuads.insert(m_vQuads.end(), Quads.begin(), Quads.end());
		}
		void QuadsDraw(CQuadItem *pItems, int Count) override
		{
			ASSERT_EQ(Count, 1);
			m_QuadsBeforeRotation = m_vQuads.size();
			m_Rotated = pItems[0];
			m_RotatedColor = m_Color;
			m_RotatedAngle = m_Rotation;
		}
	};
}

TEST(QmParticleRender, AdjacentUnrotatedQuadsKeepIndividualColorsAndTextureCoordinates)
{
	CParticleGraphics Graphics;
	CParticleQuadBatch Batch(Graphics);
	const ColorRGBA First(1.0f, 0.5f, 0.0f, 0.25f);
	const ColorRGBA Second(0.0f, 1.0f, 0.5f, 0.75f);
	Batch.Add({10, -5}, 5, 0, First);
	Batch.Add({30, 20}, 0, 0, Second);
	Batch.Flush();
	Batch.Flush();

	ASSERT_EQ(Graphics.m_vBatchSizes, (std::vector<size_t>{2}));
	const auto &Quad = Graphics.m_vQuads[0];
	EXPECT_EQ(Quad[0].m_Pos, vec2(7.5f, -7.5f));
	EXPECT_EQ(Quad[1].m_Pos, vec2(12.5f, -7.5f));
	EXPECT_EQ(Quad[2].m_Pos, vec2(12.5f, -2.5f));
	EXPECT_EQ(Quad[3].m_Pos, vec2(7.5f, -2.5f));
	EXPECT_EQ(Quad[0].m_Tex, vec2(0, 0));
	EXPECT_EQ(Quad[1].m_Tex, vec2(1, 0));
	EXPECT_EQ(Quad[2].m_Tex, vec2(1, 1));
	EXPECT_EQ(Quad[3].m_Tex, vec2(0, 1));
	for(const auto &Vertex : Quad)
		EXPECT_EQ(Vertex.m_Color, GL_SColor(255, 128, 0, 64));
	for(const auto &Vertex : Graphics.m_vQuads[1])
	{
		EXPECT_EQ(Vertex.m_Pos, vec2(30, 20));
		EXPECT_EQ(Vertex.m_Color, GL_SColor(0, 255, 128, 191));
	}
	EXPECT_EQ(Graphics.m_Color, Second);
}

TEST(QmParticleRender, RotationPreservesDrawOrderAndTheNextTrailRestoresItsOwnState)
{
	CParticleGraphics Graphics;
	CParticleQuadBatch Batch(Graphics);
	const ColorRGBA Trail(1, 1, 1, 0.25f);
	const ColorRGBA Rotated(1, 0, 0, 0.5f);
	Batch.Add({10, 20}, 4, 0, Trail);
	Batch.Add({30, 40}, 8, -0.75f, Rotated);
	Batch.Add({50, 60}, 12, 0, Trail);
	Batch.Flush();

	EXPECT_EQ(Graphics.m_QuadsBeforeRotation, 1u);
	EXPECT_EQ(Graphics.m_Rotated, IGraphics::CQuadItem(30, 40, 8, 8));
	EXPECT_EQ(Graphics.m_RotatedColor, Rotated);
	EXPECT_EQ(Graphics.m_RotatedAngle, -0.75f);
	ASSERT_EQ(Graphics.m_vBatchSizes, (std::vector<size_t>{1, 1}));
	EXPECT_EQ(Graphics.m_vQuads[0][0].m_Pos, vec2(8, 18));
	EXPECT_EQ(Graphics.m_vQuads[1][0].m_Pos, vec2(44, 54));
	EXPECT_EQ(Graphics.m_Rotation, 0.0f);
	EXPECT_EQ(Graphics.m_Color, Trail);
}

TEST(QmParticleRender, LongTrailKeepsEveryQuadInOrderAcrossSubmissions)
{
	CParticleGraphics Graphics;
	CParticleQuadBatch Batch(Graphics);
	for(int i = 0; i < 513; ++i)
		Batch.Add({static_cast<float>(i), 0}, 2, 0, ColorRGBA(1, 1, 1, 1));
	Batch.Flush();

	EXPECT_GT(Graphics.m_vBatchSizes.size(), 1u);
	ASSERT_EQ(Graphics.m_vQuads.size(), 513u);
	for(size_t i = 0; i < Graphics.m_vQuads.size(); ++i)
		EXPECT_EQ(Graphics.m_vQuads[i][0].m_Pos, vec2(static_cast<float>(i) - 1, -1));
}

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

namespace
{
	class CDamageIndGraphics final : public CIconBenchmarkGraphics
	{
	public:
		using CIconBenchmarkGraphics::SetColor;
		bool m_Buffered = true;
		float m_Rotation = 0.0f;
		ColorRGBA m_Color;
		std::vector<SRenderSpriteInfo> m_vInstances;
		std::vector<int> m_vCounts;
		std::vector<float> m_vAlpha;

		bool IsQuadContainerBufferingEnabled() override { return m_Buffered; }
		void SetColor(ColorRGBA Color) override { m_Color = Color; }
		void QuadsSetRotation(float Angle) override { m_Rotation = Angle; }
		void RenderQuadContainerAsSprite(int ContainerIndex, int QuadOffset, float X, float Y, float ScaleX, float ScaleY) override
		{
			EXPECT_EQ(ContainerIndex, 17);
			EXPECT_EQ(QuadOffset, 0);
			EXPECT_FLOAT_EQ(ScaleX, ScaleY);
			m_vInstances.push_back({{X, Y}, ScaleX, m_Rotation});
			m_vCounts.push_back(1);
			m_vAlpha.push_back(m_Color.a);
		}
		void RenderQuadContainerAsSpriteMultiple(int ContainerIndex, int QuadOffset, int DrawCount, SRenderSpriteInfo *pInstances) override
		{
			EXPECT_TRUE(m_Buffered);
			EXPECT_EQ(ContainerIndex, 17);
			EXPECT_EQ(QuadOffset, 0);
			ASSERT_GT(DrawCount, 1);
			m_vInstances.insert(m_vInstances.end(), pInstances, pInstances + DrawCount);
			m_vCounts.push_back(DrawCount);
			m_vAlpha.push_back(m_Color.a);
		}
	};
}

TEST(QmDamageIndRender, FreezeStarsAndDamageKeepOrderRotationAndFadeAcrossColorChanges)
{
	CDamageIndGraphics Graphics;
	CDamageIndRenderer Renderer;
	float aFreezeAlpha[MAX_CLIENTS]{};
	aFreezeAlpha[2] = 0.5f;
	const SDamageIndItem aItems[] = {
		{{0, 0}, {1, 0}, 0.5f, -0.5f, {1, 1, 1, 0.5f}},
		{{40, 20}, {0, 1}, 0.4f, -1.0f, {1, 1, 1, 1}, 2},
		{{10, 10}, {0, 0}, 0.05f, 0.0f, {1, 1, 1, 1}, 2},
		{{20, 20}, {0, 0}, 0.2f, 1.0f, {1, 1, 1, 0.5f}},
	};
	Renderer.Draw(Graphics, 17, aItems, CScreenRect(0, 0, 100, 100), aFreezeAlpha);
	EXPECT_EQ(Graphics.m_vCounts, (std::vector<int>{2, 1, 1}));
	EXPECT_EQ(Graphics.m_vAlpha, (std::vector<float>{0.5f, 0.25f, 0.5f}));
	ASSERT_EQ(Graphics.m_vInstances.size(), 4u);
	EXPECT_EQ(Graphics.m_vInstances[0].m_Pos, vec2(75, 0));
	EXPECT_FLOAT_EQ(Graphics.m_vInstances[0].m_Rotation, 0.5f);
	EXPECT_EQ(Graphics.m_vInstances[1].m_Pos, vec2(40, 95));
	EXPECT_FLOAT_EQ(Graphics.m_vInstances[1].m_Rotation, -0.2f);
	EXPECT_EQ(Graphics.m_vInstances[2].m_Pos, vec2(10, 10));
	EXPECT_FLOAT_EQ(Graphics.m_vInstances[3].m_Rotation, 1.4f);
}

TEST(QmDamageIndRender, UnbufferedStarsClipAtAnimatedPositionAndSubmitIndividually)
{
	CDamageIndGraphics Graphics;
	Graphics.m_Buffered = false;
	CDamageIndRenderer Renderer;
	float aFreezeAlpha[MAX_CLIENTS]{};
	aFreezeAlpha[1] = 0.75f;
	const SDamageIndItem aItems[] = {
		{{-25, 0}, {1, 0}, 0.5f, -1.0f, {1, 1, 1, 1}, 1},
		{{50, 0}, {1, 0}, 0.5f, 0.0f, {1, 1, 1, 1}, 1},
		{{25, 0}, {1, 0}, 0.5f, 2.0f, {1, 1, 1, 1}, 1},
	};
	Renderer.Draw(Graphics, 17, aItems, CScreenRect(0, 0, 100, 100), aFreezeAlpha);
	EXPECT_EQ(Graphics.m_vCounts, (std::vector<int>{1, 1}));
	EXPECT_EQ(Graphics.m_vAlpha, (std::vector<float>{0.75f, 0.75f}));
	ASSERT_EQ(Graphics.m_vInstances.size(), 2u);
	EXPECT_EQ(Graphics.m_vInstances[0].m_Pos, vec2(50, 0));
	EXPECT_EQ(Graphics.m_vInstances[1].m_Pos, vec2(100, 0));
	EXPECT_FLOAT_EQ(Graphics.m_vInstances[1].m_Rotation, 3.0f);
}
