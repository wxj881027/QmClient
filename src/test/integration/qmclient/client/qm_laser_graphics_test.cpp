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
		bool m_Drawing = false;
		int m_Batches = 0;
		std::vector<GL_SVertex> m_vVertices;
		std::array<GL_SColor, 4> m_aColors{};

		void BlendAdditive() override { m_Additive = true; }
		void BlendNormal() override { m_Additive = false; }
		void QuadsBegin() override
		{
			EXPECT_FALSE(m_Drawing);
			m_Drawing = true;
		}
		void QuadsEnd() override
		{
			EXPECT_TRUE(m_Drawing);
			m_Drawing = false;
		}
		void SetColor4(ColorRGBA TopLeft, ColorRGBA TopRight, ColorRGBA BottomLeft, ColorRGBA BottomRight) override
		{
			m_aColors = {NormalizeColor(TopLeft), NormalizeColor(TopRight), NormalizeColor(BottomRight), NormalizeColor(BottomLeft)};
		}
		void QuadsDrawSolid(std::span<const TSolidQuad> Quads) override
		{
			EXPECT_TRUE(m_Drawing);
			EXPECT_FALSE(Quads.empty());
			++m_Batches;
			// 通过真实的兼容后端展开，逐顶点检查最终传入图形接口的颜色。
			IGraphics::QuadsDrawSolid(Quads);
		}
		void QuadsDrawVertices(std::span<const TQuadVertices> Quads) override
		{
			for(const auto &Quad : Quads)
				m_vVertices.insert(m_vVertices.end(), Quad.begin(), Quad.end());
		}
	};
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
	ASSERT_EQ(Graphics.m_vVertices.size(), 8u);
	for(const auto &Vertex : Graphics.m_vVertices)
	{
		if(distance(Vertex.m_Pos, Impact) > 2.0f)
			EXPECT_EQ(Vertex.m_Color.a, 0);
		else
			EXPECT_GT(Vertex.m_Color.a, 0);
	}
}

TEST(QmLaserGraphics, SolidBatchKeepsEveryCornerAndPassOrderAcrossStyles)
{
	using namespace qm_laser;
	for(const auto Style : {EStyle::OPTICAL, EStyle::PULSE, EStyle::PLASMA, EStyle::PRISM})
	{
		const auto Laser = PrepareLaser(vec2(22.75f, -30.f), vec2(1311.f, 200.625f), ColorRGBA(0.3f, 0.1f, 0.6f, 0.84f),
			ColorRGBA(0.9f, 0.5f, 0.2f, 1.f), 1.5f, 36.f, 50, 0.83f, LASERTYPE_RIFLE, {Style, 1.f, 1.f, 0.93f, 1.f, 0.9f, true});
		ASSERT_TRUE(Laser);
		CLaserGraphics Graphics;
		for(const auto Pass : {EPass::NORMAL, EPass::ADDITIVE})
		{
			std::vector<SQuad> vExpected;
			BuildLaserPass(*Laser, Pass, {&vExpected, [](void *pContext, const SQuad &Quad) {
				static_cast<std::vector<SQuad> *>(pContext)->push_back(Quad);
			}});
			ASSERT_FALSE(vExpected.empty());
			const auto Start = Graphics.m_vVertices.size();
			const int Batches = Graphics.m_Batches;
			DrawLaserPass(Graphics, *Laser, Pass);
			ASSERT_FALSE(Graphics.m_Drawing);
			EXPECT_EQ(Graphics.m_Additive, Pass == EPass::ADDITIVE);
			EXPECT_EQ(Graphics.m_Batches - Batches, 1);
			ASSERT_EQ(Graphics.m_vVertices.size(), Start + vExpected.size() * 4);
			size_t Vertex = Start;
			for(const auto &Quad : vExpected)
			{
				for(int Corner : {0, 1, 3, 2})
				{
					const auto &Actual = Graphics.m_vVertices[Vertex++];
					EXPECT_EQ(Actual.m_Pos, Quad.m_aPositions[Corner]);
					const GL_SColor Expected = IGraphics::NormalizeColor(Quad.m_Color.WithMultipliedAlpha(Quad.m_aAlphaFactors[Corner]));
					EXPECT_EQ(Actual.m_Color, Expected);
					if(&Quad == &vExpected.back())
						EXPECT_EQ(Graphics.m_aColors[Corner], Expected);
				}
			}
		}
	}
}
