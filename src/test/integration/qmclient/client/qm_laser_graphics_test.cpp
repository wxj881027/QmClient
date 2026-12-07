#include <generated/protocol.h>

#include <game/client/components/qmclient/qm_laser_render.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>

#include <array>
#include <vector>

namespace
{
	class CLaserGraphics : public CIconBenchmarkGraphics
	{
		std::array<float, 4> m_aAlpha{};

	public:
		struct SVertex
		{
			vec2 m_Pos;
			float m_Alpha;
		};

		bool m_Additive = false;
		std::vector<SVertex> m_vVertices;

		void BlendAdditive() override { m_Additive = true; }
		void SetColor4(ColorRGBA TopLeft, ColorRGBA TopRight, ColorRGBA BottomLeft, ColorRGBA BottomRight) override
		{
			m_aAlpha = {TopLeft.a, TopRight.a, BottomRight.a, BottomLeft.a};
		}

		void QuadsDrawFreeform(const CFreeformItem *pItems, int Count) override
		{
			for(int i = 0; i < Count; ++i)
			{
				const CFreeformItem &Item = pItems[i];
				m_vVertices.push_back({vec2(Item.m_X0, Item.m_Y0), m_aAlpha[0]});
				m_vVertices.push_back({vec2(Item.m_X1, Item.m_Y1), m_aAlpha[1]});
				m_vVertices.push_back({vec2(Item.m_X2, Item.m_Y2), m_aAlpha[2]});
				m_vVertices.push_back({vec2(Item.m_X3, Item.m_Y3), m_aAlpha[3]});
			}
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
			EXPECT_FLOAT_EQ(Vertex.m_Alpha, 0.0f);
		else
			EXPECT_GT(Vertex.m_Alpha, 0.0f);
	}
}
