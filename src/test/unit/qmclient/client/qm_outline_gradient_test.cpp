#include <game/client/components/qmclient/solid_quad_batch.h>
#include <game/map/qm_outline_gradient.h>
#include <game/map/qm_outline_gradient_render.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>

#include <array>
#include <span>
#include <vector>

TEST(QmOutlineRegions, RegionBoundsIncludeConnectedTilesInOtherRows)
{
	const int aTiles[] = {
		1,
		1,
		0,
		1,
		1,
		0,
		1,
		1,
		0,
		0,
		2,
		2,
		1,
		0,
		0,
	};
	qm_outline::CRegions Regions;
	Regions.Ensure(5, 3, [&](size_t Index) { return aTiles[Index]; });

	EXPECT_EQ(Regions.At(0, 0), (qm_outline::SRegion{0, 3}));
	EXPECT_EQ(Regions.At(12, 2), (qm_outline::SRegion{0, 3}));
	EXPECT_EQ(Regions.At(3, 3), (qm_outline::SRegion{3, 5}));
	EXPECT_EQ(Regions.At(10, 0), (qm_outline::SRegion{0, 2}));
}

TEST(QmOutlineRegions, LoadingAnotherMapDiscardsThePreviousRegionBounds)
{
	qm_outline::CRegions Regions;
	Regions.Ensure(4, 2, [](size_t) { return 1; });
	ASSERT_EQ(Regions.At(1, 1), (qm_outline::SRegion{0, 4}));

	Regions.Clear();
	Regions.Ensure(4, 2, [](size_t Index) { return Index % 4 == 1 ? 1 : 0; });

	EXPECT_EQ(Regions.At(1, 1), (qm_outline::SRegion{1, 2}));
	EXPECT_EQ(Regions.At(5, 1), (qm_outline::SRegion{1, 2}));
}

TEST(QmOutlineGradient, EachOfFiveStopsKeepsItsConfiguredColor)
{
	const std::array<unsigned, qm_outline::MAX_COLORS> aColors = {0x00ff80, 0x2bff80, 0x55ff80, 0x80ff80, 0xaaff80};
	qm_outline::CGradient Gradient;
	Gradient.Update(aColors, (int)aColors.size());

	for(int i = 0; i < (int)aColors.size(); ++i)
	{
		SCOPED_TRACE(i);
		const ColorRGBA Expected = color_cast<ColorRGBA>(ColorHSLA(aColors[i]));
		EXPECT_EQ(Gradient.Sample(i / 4.0f), Expected);
	}
}

TEST(QmOutlineGradient, CyanToOrangeKeepsAChromaticMiddle)
{
	const unsigned Cyan = color_cast<ColorHSLA>(ColorRGBA(0x00ffff, false)).Pack(false);
	const unsigned Orange = color_cast<ColorHSLA>(ColorRGBA(0xff8000, false)).Pack(false);
	qm_outline::CGradient Gradient;
	Gradient.Update({Cyan, Orange}, 2);

	const auto Middle = qm_picker_color::FromRgba(Gradient.Sample(0.5f));
	EXPECT_GT(Middle.m_C, 0.1f);
	EXPECT_GT(Middle.m_L, 0.7f);
}

namespace
{
	class COutlineBatchGraphics : public CIconBenchmarkGraphics
	{
	public:
		std::vector<TSolidQuad> m_vQuads;
		std::array<GL_SColor, 4> m_aLastColors{};

		void QuadsDrawSolid(std::span<const TSolidQuad> Quads) override
		{
			m_vQuads.insert(m_vQuads.end(), Quads.begin(), Quads.end());
		}
		void SetColor4(ColorRGBA A, ColorRGBA B, ColorRGBA C, ColorRGBA D) override
		{
			m_aLastColors = {NormalizeColor(A), NormalizeColor(B), NormalizeColor(D), NormalizeColor(C)};
		}
	};
}

TEST(QmOutlineGradient, ImmediateOutlinesKeepRectangleAndSplitGradientInOrder)
{
	COutlineBatchGraphics Graphics;
	CQmSolidQuadBatch<3> Batch;
	const auto Color = IGraphics::NormalizeColor(ColorRGBA(1.f, 0.1f, 0.4f, 0.7f));
	Batch.AddRect(Graphics, IGraphics::CQuadItem(4.5f, -7.f, 12.f, 3.f), Color);

	qm_outline::CGradient Gradient;
	Gradient.Update({0x00ff80, 0x80ff80}, 2);
	const qm_outline::SBrush Brush{&Gradient, 0.f, 16.f};
	qm_outline::VisitGradientQuad(Brush, {vec2(0, 0), vec2(16, 0), vec2(16, 4), vec2(0, 4)}, 0.36f, 0.82f, [&](const auto &aVertices, const auto &Item) {
		Batch.AddFreeform(Graphics, Item, aVertices);
	});
	Batch.Flush(Graphics);
	ASSERT_EQ(Graphics.m_vQuads.size(), static_cast<size_t>(Gradient.Steps()) + 1);
	const auto &Rect = Graphics.m_vQuads[0];
	EXPECT_EQ(Rect[0].m_Pos, vec2(4.5f, -7.f));
	EXPECT_EQ(Rect[1].m_Pos, vec2(16.5f, -7.f));
	EXPECT_EQ(Rect[2].m_Pos, vec2(16.5f, -4.f));
	EXPECT_EQ(Rect[3].m_Pos, vec2(4.5f, -4.f));
	for(const auto &Vertex : Rect)
		EXPECT_EQ(Vertex.m_Color, Color);

	const float Step = 16.f / Gradient.Steps();
	for(size_t i = 1; i < Graphics.m_vQuads.size(); ++i)
	{
		for(const auto &Vertex : Graphics.m_vQuads[i])
		{
			const vec2 P = Vertex.m_Pos;
			EXPECT_TRUE(P.x == (i - 1) * Step || P.x == i * Step);
			EXPECT_TRUE(P.y == 0.f || P.y == 4.f);
			EXPECT_EQ(Vertex.m_Color, IGraphics::NormalizeColor(Brush.At(P.x, P.y == 0.f ? 0.36f : 0.82f)));
		}
	}
	const auto &Last = Graphics.m_vQuads.back();
	EXPECT_EQ(Graphics.m_aLastColors[0], Last[0].m_Color);
	EXPECT_EQ(Graphics.m_aLastColors[1], Last[1].m_Color);
	EXPECT_EQ(Graphics.m_aLastColors[2], Last[3].m_Color);
	EXPECT_EQ(Graphics.m_aLastColors[3], Last[2].m_Color);
}
