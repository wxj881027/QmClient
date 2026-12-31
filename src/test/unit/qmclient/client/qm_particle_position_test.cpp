#include <game/client/components/damageind.h>
#include <game/client/components/particles.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>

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
	qm_particles::CQuadBatch Batch(Graphics);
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
	qm_particles::CQuadBatch Batch(Graphics);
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
	qm_particles::CQuadBatch Batch(Graphics);
	for(int i = 0; i < 513; ++i)
		Batch.Add({static_cast<float>(i), 0}, 2, 0, ColorRGBA(1, 1, 1, 1));
	Batch.Flush();

	EXPECT_GT(Graphics.m_vBatchSizes.size(), 1u);
	ASSERT_EQ(Graphics.m_vQuads.size(), 513u);
	for(size_t i = 0; i < Graphics.m_vQuads.size(); ++i)
		EXPECT_EQ(Graphics.m_vQuads[i][0].m_Pos, vec2(static_cast<float>(i) - 1, -1));
}

namespace
{
	class CDamageIndGraphics final : public CIconBenchmarkGraphics
	{
	public:
		using CIconBenchmarkGraphics::SetColor;
		bool m_UseLayerFallback = false;
		float m_Rotation = 0.0f;
		ColorRGBA m_Color;
		std::vector<SRenderSpriteInfo> m_vInstances;
		std::vector<int> m_vCounts;
		std::vector<float> m_vAlpha;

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
		void RenderSpriteLayers(int ContainerIndex, std::span<const SSpriteLayer> Layers) override
		{
			if(m_UseLayerFallback)
				return IGraphics::RenderSpriteLayers(ContainerIndex, Layers);
			EXPECT_EQ(ContainerIndex, 17);
			m_vCounts.push_back(static_cast<int>(Layers.size()));
			for(const auto &Layer : Layers)
			{
				EXPECT_EQ(Layer.m_QuadOffset, 0);
				EXPECT_FLOAT_EQ(Layer.m_Scale.x, Layer.m_Scale.y);
				m_vInstances.push_back({Layer.m_Position, Layer.m_Scale.x, Layer.m_Rotation});
				m_vAlpha.push_back(Layer.m_Color.a);
			}
		}
	};
}

TEST(QmDamageIndRender, FreezeStarsAndDamageKeepOrderRotationAndFadeAcrossColorChanges)
{
	CDamageIndGraphics Graphics;
	CDamageIndBatch Renderer(Graphics, 17, {});
	float aFreezeAlpha[MAX_CLIENTS]{};
	aFreezeAlpha[2] = 0.5f;
	const SDamageIndItem aItems[] = {
		{{0, 0}, {1, 0}, 0.5f, -0.5f, {1, 1, 1, 0.5f}},
		{{40, 20}, {0, 1}, 0.4f, -1.0f, {1, 1, 1, 1}, 2},
		{{10, 10}, {0, 0}, 0.05f, 0.0f, {1, 1, 1, 1}, 2},
		{{20, 20}, {0, 0}, 0.2f, 1.0f, {1, 1, 1, 0.5f}},
	};
	Renderer.DrawWorld(aItems, CScreenRect(0, 0, 100, 100), aFreezeAlpha);
	EXPECT_EQ(Graphics.m_vCounts, (std::vector<int>{4}));
	EXPECT_EQ(Graphics.m_vAlpha, (std::vector<float>{0.5f, 0.5f, 0.25f, 0.5f}));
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
	Graphics.m_UseLayerFallback = true;
	CDamageIndBatch Renderer(Graphics, 17, {});
	float aFreezeAlpha[MAX_CLIENTS]{};
	aFreezeAlpha[1] = 0.75f;
	const SDamageIndItem aItems[] = {
		{{-25, 0}, {1, 0}, 0.5f, -1.0f, {1, 1, 1, 1}, 1},
		{{50, 0}, {1, 0}, 0.5f, 0.0f, {1, 1, 1, 1}, 1},
		{{25, 0}, {1, 0}, 0.5f, 2.0f, {1, 1, 1, 1}, 1},
	};
	Renderer.DrawWorld(aItems, CScreenRect(0, 0, 100, 100), aFreezeAlpha);
	EXPECT_EQ(Graphics.m_vCounts, (std::vector<int>{1, 1}));
	EXPECT_EQ(Graphics.m_vAlpha, (std::vector<float>{0.75f, 0.75f}));
	ASSERT_EQ(Graphics.m_vInstances.size(), 2u);
	EXPECT_EQ(Graphics.m_vInstances[0].m_Pos, vec2(50, 0));
	EXPECT_EQ(Graphics.m_vInstances[1].m_Pos, vec2(100, 0));
	EXPECT_FLOAT_EQ(Graphics.m_vInstances[1].m_Rotation, 3.0f);
}
