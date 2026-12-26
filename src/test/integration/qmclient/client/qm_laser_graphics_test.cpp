#include <generated/protocol.h>

#include <game/client/components/qmclient/qm_laser_render.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>

#include <array>
#include <span>
#include <vector>

namespace
{
	class CLaserGraphics : public CIconBenchmarkGraphics
	{
	public:
		bool m_Additive = false;
		int m_Batches = 0;
		int m_ColorChanges = 0;
		std::array<ColorRGBA, 4> m_aColors{};
		std::vector<TQuadVertices> m_vQuads;

		void BlendNormal() override { m_Additive = false; }
		void BlendAdditive() override { m_Additive = true; }
		void SetColor4(ColorRGBA TopLeft, ColorRGBA TopRight, ColorRGBA BottomLeft, ColorRGBA BottomRight) override
		{
			++m_ColorChanges;
			m_aColors = {TopLeft, TopRight, BottomRight, BottomLeft};
		}

		void QuadsDrawVertices(std::span<const TQuadVertices> Quads) override
		{
			EXPECT_FALSE(Quads.empty());
			++m_Batches;
			m_vQuads.insert(m_vQuads.end(), Quads.begin(), Quads.end());
		}
	};

	class CDraggerGraphics : public CIconBenchmarkGraphics
	{
		ColorRGBA m_Color;

	public:
		struct SLayer
		{
			int m_Container;
			int m_Offset;
			ColorRGBA m_Color;
			std::vector<SRenderSpriteInfo> m_vSprites;
		};
		std::vector<SLayer> m_vLayers;
		float m_Rotation = 0.0f;

		using CIconBenchmarkGraphics::SetColor;
		void SetColor(ColorRGBA Color) override { m_Color = Color; }
		void QuadsSetRotation(float Angle) override { m_Rotation = Angle; }
		void RenderQuadContainerAsSpriteMultiple(int ContainerIndex, int QuadOffset, int DrawCount, SRenderSpriteInfo *pRenderInfo) override
		{
			m_vLayers.push_back({ContainerIndex, QuadOffset, m_Color, {pRenderInfo, pRenderInfo + DrawCount}});
		}
	};
}

TEST(QmLaserGraphics, DraggerKeepsPulleyBeforeOrbsAndReusesTheirPoseForBothLayers)
{
	const vec2 From(63, -118);
	const ColorRGBA Outer(0.2f, 0.4f, 0.1f, 0.7f);
	const ColorRGBA Inner(0.7f, 0.8f, 0.4f, 0.9f);
	for(const bool DrawPulley : {true, false})
	{
		CDraggerGraphics Graphics;
		qm_laser::DrawDraggerHead(Graphics, 7, 15, From, DrawPulley, -90.0f, Outer, Inner);
		ASSERT_EQ(Graphics.m_vLayers.size(), 2u);
		const size_t FirstOrb = DrawPulley ? 1 : 0;
		const std::array<vec2, 3> aOffsets{vec2(0, -10), vec2(8.660254f, 5), vec2(-8.660254f, 5)};
		for(size_t i = 0; i < Graphics.m_vLayers.size(); ++i)
		{
			const auto &Layer = Graphics.m_vLayers[i];
			EXPECT_EQ(Layer.m_Container, 7);
			EXPECT_EQ(Layer.m_Offset, 15);
			EXPECT_EQ(Layer.m_Color, i == 0 ? Outer : Inner);
			ASSERT_EQ(Layer.m_vSprites.size(), FirstOrb + 3);
			if(DrawPulley)
			{
				const auto &Pulley = Layer.m_vSprites.front();
				EXPECT_EQ(Pulley.m_Pos, From);
				EXPECT_FLOAT_EQ(Pulley.m_Scale, i == 0 ? 1.0f : 0.8f);
				EXPECT_FLOAT_EQ(Pulley.m_Rotation, 0.0f);
			}
			for(size_t j = 0; j < aOffsets.size(); ++j)
			{
				const auto &Orb = Layer.m_vSprites[FirstOrb + j];
				EXPECT_NEAR(Orb.m_Pos.x, From.x + aOffsets[j].x, 0.0001f);
				EXPECT_NEAR(Orb.m_Pos.y, From.y + aOffsets[j].y, 0.0001f);
				EXPECT_FLOAT_EQ(Orb.m_Scale, i == 0 ? 0.75f : 0.55f);
				EXPECT_FLOAT_EQ(Orb.m_Rotation, -90.0f + static_cast<float>(j) * (2.0f * pi / 3.0f));
			}
		}
		EXPECT_FLOAT_EQ(Graphics.m_Rotation, Graphics.m_vLayers.back().m_vSprites.back().m_Rotation);
	}
}

TEST(QmLaserGraphics, AdditiveStarHasTransparentTipsAtBothEndsOfEachRay)
{
	const vec2 Impact(12.0f, -23.0f);
	const ColorRGBA Outline(0.2f, 0.05f, 0.05f, 0.5f);
	const ColorRGBA Inner(1.0f, 0.6f, 0.2f, 0.75f);
	const auto Laser = qm_laser::PrepareLaser(Impact, Impact, Outline, Inner, 4.0f, 25.0f, 50, 0.5f, LASERTYPE_RIFLE,
		{qm_laser::EStyle::OPTICAL, 0.0f, 1.0f, 1.0f, 1.0f, 0.4f, true});
	ASSERT_TRUE(Laser);

	CLaserGraphics Graphics;
	qm_laser::DrawLaserPass(Graphics, *Laser, qm_laser::EPass::ADDITIVE);
	EXPECT_TRUE(Graphics.m_Additive);
	ASSERT_EQ(Graphics.m_vQuads.size(), 2u);
	for(const auto &Quad : Graphics.m_vQuads)
	{
		for(const auto &Vertex : Quad)
		{
			if(distance(Vertex.m_Pos, Impact) > 2.0f)
				EXPECT_EQ(Vertex.m_Color.a, 0);
			else
				EXPECT_GT(Vertex.m_Color.a, 0);
		}
	}
}

TEST(QmLaserGraphics, BatchesPreserveContourOrderGradientsAndFinalColorAcrossStyles)
{
	using namespace qm_laser;
	for(const auto Style : {EStyle::OPTICAL, EStyle::PULSE, EStyle::PLASMA, EStyle::PRISM})
	{
		const auto Laser = PrepareLaser(vec2(-320, 20), vec2(700, -213), ColorRGBA(0.3f, 0.2f, 0.1f, 0.5f),
			ColorRGBA(0.9f, 0.8f, 0.7f, 0.75f), 1.0f, 18.0f, 50, 0.9f, LASERTYPE_RIFLE,
			{Style, 1.0f, 1.0f, 0.8f, 1.0f, 0.4f, true});
		ASSERT_TRUE(Laser);
		for(const auto Pass : {EPass::NORMAL, EPass::ADDITIVE})
		{
			std::vector<SQuad> vGeometry;
			BuildLaserPass(*Laser, Pass, {&vGeometry, [](void *pContext, const SQuad &Quad) {
							     static_cast<std::vector<SQuad> *>(pContext)->push_back(Quad);
						     }});
			ASSERT_FALSE(vGeometry.empty());
			CLaserGraphics Graphics;
			Graphics.m_Additive = Pass == EPass::NORMAL;
			DrawLaserPass(Graphics, *Laser, Pass);
			EXPECT_EQ(Graphics.m_Additive, Pass == EPass::ADDITIVE);
			ASSERT_EQ(Graphics.m_vQuads.size(), vGeometry.size());
			EXPECT_LT(Graphics.m_Batches, static_cast<int>(vGeometry.size()));
			if(Pass == EPass::ADDITIVE && Style == EStyle::PLASMA)
				EXPECT_GT(Graphics.m_Batches, 1);
			EXPECT_EQ(Graphics.m_ColorChanges, 1);
			constexpr std::array<size_t, 4> aOrder{0, 1, 3, 2};
			constexpr std::array<vec2, 4> aTex{vec2(0, 0), vec2(1, 0), vec2(0, 1), vec2(1, 1)};
			for(size_t i = 0; i < vGeometry.size(); ++i)
			{
				const auto &Expected = vGeometry[i];
				for(size_t j = 0; j < aOrder.size(); ++j)
				{
					const size_t Corner = aOrder[j];
					const auto &Vertex = Graphics.m_vQuads[i][j];
					const auto Color = Expected.m_Color.WithMultipliedAlpha(Expected.m_aAlphaFactors[Corner]);
					EXPECT_EQ(Vertex.m_Pos, Expected.m_aPositions[Corner]);
					EXPECT_EQ(Vertex.m_Tex, aTex[j]);
					EXPECT_EQ(Vertex.m_Color, IGraphics::NormalizeColor(Color));
					if(i + 1 == vGeometry.size())
						EXPECT_EQ(Graphics.m_aColors[Corner], Color);
				}
			}
		}
	}
}

TEST(QmLaserGraphics, EmptyBodyDoesNotSubmitVerticesOrOverrideColor)
{
	using namespace qm_laser;
	const auto Laser = PrepareLaser(vec2(0, 0), vec2(0, 0), ColorRGBA(1, 0, 0), ColorRGBA(1, 1, 1),
		0.0f, 1.0f, 50, 1.0f, LASERTYPE_RIFLE, {EStyle::OPTICAL, 1.0f, 1.0f, 1.0f, 1.0f, 0.4f, true});
	ASSERT_TRUE(Laser);
	CLaserGraphics Graphics;
	DrawLaserPass(Graphics, *Laser, EPass::NORMAL);
	EXPECT_EQ(Graphics.m_Batches, 0);
	EXPECT_EQ(Graphics.m_ColorChanges, 0);
}
