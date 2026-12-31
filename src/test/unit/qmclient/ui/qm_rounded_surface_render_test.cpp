#include <engine/shared/config.h>

#include <game/client/QmUi/QmColorGradient.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/components/qmclient/screenshot_viewer_viewport.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>

#include <array>
#include <cmath>
#include <utility>
#include <vector>

namespace
{

	// 只记录图形设备边界，以三角形覆盖和颜色混合观察生产绘制结果。
	class CSurfaceGraphics : public CIconBenchmarkGraphics
	{
		struct STriangle
		{
			std::array<vec2, 3> m_aPoints;
			std::array<ColorRGBA, 3> m_aColors;
		};
		struct SRect
		{
			CUIRect m_Rect;
			ColorRGBA m_Color;
			int m_Corners;
			float m_Radius;
		};
		std::array<ColorRGBA, 4> m_aColors{};
		std::vector<STriangle> m_vTriangles;
		std::vector<SRect> m_vRects;

		static float Cross(vec2 A, vec2 B) { return A.x * B.y - A.y * B.x; }

	public:
		bool m_HasSdf = false;
		bool m_HasSdfTexture = false;
		int m_AntialiasDraws = 0;
		std::vector<SRoundedRectSdfParams> m_vSdf;

		bool HasRoundedRectSdf() override { return m_HasSdf; }
		bool HasRoundedRectSdfTexture() override { return m_HasSdfTexture; }
		void RenderRoundedRectSdf(const SRoundedRectSdfParams &Params) override { m_vSdf.push_back(Params); }
		// 外缘羽化由设备实现；内部颜色探针不模拟 GPU 抗锯齿。
		void DrawRoundedRectAntialias(float X, float Y, float W, float H, float Radius, int Corners, const ColorRGBA &Color) override { ++m_AntialiasDraws; }
		void QuadsBegin() override { SetColor(ColorRGBA(1, 1, 1, 1)); }
		void SetColor(ColorRGBA Color) override { m_aColors.fill(Color); }
		void SetColor(float R, float G, float B, float A) override { SetColor(ColorRGBA(R, G, B, A)); }
		void SetColorVertex(const CColorVertex *pArray, size_t Num) override
		{
			for(size_t i = 0; i < Num; ++i)
				m_aColors.at(pArray[i].m_Index) = ColorRGBA(pArray[i].m_R, pArray[i].m_G, pArray[i].m_B, pArray[i].m_A);
		}
		void QuadsDrawFreeform(const CFreeformItem *pArray, int Num) override
		{
			for(int i = 0; i < Num; ++i)
			{
				const CFreeformItem &Quad = pArray[i];
				const std::array<vec2, 4> aPoints = {vec2(Quad.m_X0, Quad.m_Y0), vec2(Quad.m_X1, Quad.m_Y1), vec2(Quad.m_X2, Quad.m_Y2), vec2(Quad.m_X3, Quad.m_Y3)};
				m_vTriangles.push_back({{aPoints[0], aPoints[1], aPoints[3]}, {m_aColors[0], m_aColors[1], m_aColors[3]}});
				m_vTriangles.push_back({{aPoints[0], aPoints[3], aPoints[2]}, {m_aColors[0], m_aColors[3], m_aColors[2]}});
			}
		}
		void DrawRect(float X, float Y, float W, float H, ColorRGBA Color, int Corners, float Rounding) override
		{
			m_vRects.push_back({{X, Y, W, H}, Color, Corners, Rounding});
		}

		ColorRGBA Sample(vec2 Point) const
		{
			ColorRGBA Result(0, 0, 0, 0);
			const auto Blend = [&](ColorRGBA Color) {
				Result.r = Color.r * Color.a + Result.r * (1.0f - Color.a);
				Result.g = Color.g * Color.a + Result.g * (1.0f - Color.a);
				Result.b = Color.b * Color.a + Result.b * (1.0f - Color.a);
				Result.a = Color.a + Result.a * (1.0f - Color.a);
			};
			for(const SRect &Draw : m_vRects)
			{
				if(!Draw.m_Rect.Inside(Point))
					continue;
				const vec2 Local = Point - Draw.m_Rect.TopLeft();
				const bool Right = Local.x > Draw.m_Rect.w * 0.5f;
				const bool Bottom = Local.y > Draw.m_Rect.h * 0.5f;
				const int Corner = Bottom ? (Right ? CORNER_BR : CORNER_BL) : (Right ? CORNER_TR : CORNER_TL);
				const float Radius = Draw.m_Corners & Corner ? Draw.m_Radius : 0.0f;
				const vec2 Distance(std::max(0.0f, Radius - std::min(Local.x, Draw.m_Rect.w - Local.x)),
					std::max(0.0f, Radius - std::min(Local.y, Draw.m_Rect.h - Local.y)));
				if(dot(Distance, Distance) <= Radius * Radius)
					Blend(Draw.m_Color);
			}
			for(const STriangle &Triangle : m_vTriangles)
			{
				const vec2 A = Triangle.m_aPoints[0], B = Triangle.m_aPoints[1], C = Triangle.m_aPoints[2];
				const float Area = Cross(B - A, C - A);
				if(std::abs(Area) < 0.000001f)
					continue;
				const float U = Cross(B - Point, C - Point) / Area;
				const float V = Cross(C - Point, A - Point) / Area;
				const float W = 1.0f - U - V;
				if(U < 0.0f || V < 0.0f || W < 0.0f)
					continue;
				const auto &aColors = Triangle.m_aColors;
				Blend(ColorRGBA(aColors[0].r * U + aColors[1].r * V + aColors[2].r * W,
					aColors[0].g * U + aColors[1].g * V + aColors[2].g * W,
					aColors[0].b * U + aColors[1].b * V + aColors[2].b * W,
					aColors[0].a * U + aColors[1].a * V + aColors[2].a * W));
			}
			if(Result.a > 0.0f)
			{
				Result.r /= Result.a;
				Result.g /= Result.a;
				Result.b /= Result.a;
			}
			return Result;
		}
	};

	class CQmRoundedSurfaceRender : public ::testing::Test
	{
		CConfig m_PreviousConfig = g_Config;

	protected:
		CSurfaceGraphics m_Graphics;
		const CUIRect m_Rect{0, 0, 30, 20};
		SRoundedSurfaceParams m_Params;

		void SetUp() override
		{
			g_Config.m_QmUiCornerCurve = ROUNDED_CORNER_CURVE_CLASSIC;
			g_Config.m_QmUiCornerSmoothing = 0;
			m_Params.m_Radius = 4.0f;
			m_Params.m_BorderWidth = 1.0f;
			m_Params.m_PixelSize = 1.0f;
		}
		void TearDown() override { g_Config = m_PreviousConfig; }

		static void ExpectColor(ColorRGBA Actual, ColorRGBA Expected)
		{
			EXPECT_NEAR(Actual.r, Expected.r, 0.00001f);
			EXPECT_NEAR(Actual.g, Expected.g, 0.00001f);
			EXPECT_NEAR(Actual.b, Expected.b, 0.00001f);
			EXPECT_NEAR(Actual.a, Expected.a, 0.00001f);
		}
	};

}

TEST_F(CQmRoundedSurfaceRender, TransparentFillLeavesInteriorUnpainted)
{
	ASSERT_TRUE(DrawRoundedSurface(&m_Graphics, m_Rect, ColorRGBA(1, 0, 0, 0), ColorRGBA(0, 0, 1, 0.7f), m_Params));
	ExpectColor(m_Graphics.Sample(vec2(10.37f, 6.23f)), ColorRGBA(0, 0, 0, 0));
	ExpectColor(m_Graphics.Sample(vec2(10.37f, 0.43f)), ColorRGBA(0, 0, 1, 0.7f));
}

TEST_F(CQmRoundedSurfaceRender, TranslucentFillDoesNotBlendWithBorderUnderneath)
{
	const ColorRGBA Fill(1, 0, 0, 0.25f);
	for(const ColorRGBA Border : {ColorRGBA(1, 1, 1, 0.08f), ColorRGBA(0, 0, 0, 0.7f), ColorRGBA(0, 0, 1, 1), ColorRGBA(0, 0, 0, 0)})
	{
		CSurfaceGraphics Graphics;
		ASSERT_TRUE(DrawRoundedSurface(&Graphics, m_Rect, Fill, Border, m_Params));
		ExpectColor(Graphics.Sample(vec2(10.37f, 6.23f)), Fill);
	}
}

TEST_F(CQmRoundedSurfaceRender, BorderCoversEdgesForEachCornerMask)
{
	const ColorRGBA Fill(1, 0, 0, 0.25f), Border(0, 0, 1, 0.7f);
	// 半径是形状的唯一来源：非零半径 + CORNER_NONE 按四角全圆处理，方块请把半径给 0。
	// 因此这一轮只枚举真正带角掩码的组合，零掩码由几何单测单独钉住。
	for(int Corners = IGraphics::CORNER_TL; Corners <= IGraphics::CORNER_ALL; ++Corners)
	{
		SCOPED_TRACE(::testing::Message() << "corners=" << Corners);
		CSurfaceGraphics Graphics;
		m_Params.m_Corners = Corners;
		ASSERT_TRUE(DrawRoundedSurface(&Graphics, m_Rect, Fill, Border, m_Params));
		ExpectColor(Graphics.Sample(vec2(10.37f, 6.23f)), Fill);
		ExpectColor(Graphics.Sample(vec2(1.43f, 9.13f)), Fill);
		ExpectColor(Graphics.Sample(vec2(10.37f, 0.43f)), Border);
		ExpectColor(Graphics.Sample(vec2(29.57f, 9.13f)), Border);
		ExpectColor(Graphics.Sample(vec2(10.37f, 19.57f)), Border);
		ExpectColor(Graphics.Sample(vec2(0.43f, 9.13f)), Border);
		for(const auto &Corner : std::array<std::pair<int, vec2>, 4>{{{IGraphics::CORNER_TL, vec2(0, 0)}, {IGraphics::CORNER_TR, vec2(30, 0)}, {IGraphics::CORNER_BR, vec2(30, 20)}, {IGraphics::CORNER_BL, vec2(0, 20)}}})
		{
			// 半径是形状的唯一来源：给了非零半径时 CORNER_NONE 也会被解析成四角全圆，
			// 所以期望值要按解析后的掩码算，不能再拿调用点传进来的原始掩码。
			const int EffectiveCorners = ResolveRoundedSurfaceCorners(m_Params.m_Radius, Corners);
			const vec2 Direction(Corner.second.x > 0 ? -1.0f : 1.0f, Corner.second.y > 0 ? -1.0f : 1.0f);
			const vec2 Point = Corner.second + Direction * (EffectiveCorners & Corner.first ? vec2(1.6f, 1.5f) : vec2(0.43f, 1.17f));
			ExpectColor(Graphics.Sample(Point), Border);
			const vec2 Outside = Corner.second + Direction * (EffectiveCorners & Corner.first ? vec2(0.31f, 0.27f) : vec2(0.43f, 1.4f));
			ExpectColor(Graphics.Sample(Outside), EffectiveCorners & Corner.first ? ColorRGBA(0, 0, 0, 0) : Border);
		}
	}
}

TEST_F(CQmRoundedSurfaceRender, BorderWiderThanRadiusKeepsInnerSquareClear)
{
	m_Params.m_Radius = 1.0f;
	m_Params.m_BorderWidth = 3.0f;
	const ColorRGBA Fill(1, 0, 0, 0.25f), Border(0, 0, 1, 0.7f);
	ASSERT_TRUE(DrawRoundedSurface(&m_Graphics, m_Rect, Fill, Border, m_Params));
	ExpectColor(m_Graphics.Sample(vec2(3.13f, 3.27f)), Fill);
	ExpectColor(m_Graphics.Sample(vec2(2.73f, 3.27f)), Border);
}

TEST_F(CQmRoundedSurfaceRender, PixelScalePreservesSeparateFillAndBorderRegions)
{
	const ColorRGBA Fill(1, 0, 0, 0.25f), Border(0, 0, 1, 0.7f);
	for(float PixelSize : {0.5f, 1.0f, 2.0f})
	{
		SCOPED_TRACE(PixelSize);
		CSurfaceGraphics Graphics;
		m_Params.m_PixelSize = PixelSize;
		m_Params.m_Radius = 4.0f * PixelSize;
		m_Params.m_BorderWidth = PixelSize;
		ASSERT_TRUE(DrawRoundedSurface(&Graphics, CUIRect{0, 0, 30 * PixelSize, 20 * PixelSize}, Fill, Border, m_Params));
		ExpectColor(Graphics.Sample(vec2(10.37f, 6.23f) * PixelSize), Fill);
		ExpectColor(Graphics.Sample(vec2(10.37f, 0.43f) * PixelSize), Border);
		ExpectColor(Graphics.Sample(vec2(1.6f, 1.5f) * PixelSize), Border);
	}
}

TEST_F(CQmRoundedSurfaceRender, BorderConsumingSmallInteriorPaintsOnlyBorder)
{
	m_Params.m_Radius = 8.0f;
	m_Params.m_BorderWidth = 9.0f;
	const ColorRGBA Border(0, 0, 1, 0.7f);
	ASSERT_TRUE(DrawRoundedSurface(&m_Graphics, CUIRect{0, 0, 6, 4}, ColorRGBA(1, 0, 0, 0.25f), Border, m_Params));
	ExpectColor(m_Graphics.Sample(vec2(3.13f, 2.27f)), Border);
}

TEST_F(CQmRoundedSurfaceRender, ZeroBorderKeepsFillAcrossSurface)
{
	m_Params.m_BorderWidth = 0.0f;
	const ColorRGBA Fill(1, 0, 0, 0.25f);
	ASSERT_TRUE(DrawRoundedSurface(&m_Graphics, m_Rect, Fill, ColorRGBA(0, 0, 1, 1), m_Params));
	ExpectColor(m_Graphics.Sample(vec2(10.37f, 6.23f)), Fill);
	ExpectColor(m_Graphics.Sample(vec2(10.37f, 0.43f)), Fill);
}

TEST_F(CQmRoundedSurfaceRender, GradientFallbackRendersEveryCornerCurve)
{
	const CUIRect Rect{0, 0, 100, 100};
	SQmColorGradient Gradient;
	Gradient.m_NumColors = 2;
	Gradient.m_aColors[0] = Gradient.m_aColors[1] = ColorRGBA(1, 0, 0, 1);
	SRoundedSurfaceParams Params;
	Params.m_Radius = 20.0f;
	Params.m_PixelSize = 1.0f;
	g_Config.m_QmUiCornerSmoothing = 100;
	g_Config.m_QmUiCornerSmoothingSquircle = 100;
	g_Config.m_QmUiCornerSmoothingConic = 100;
	g_Config.m_QmUiCornerSmoothingApple = 100;
	for(int Curve = ROUNDED_CORNER_CURVE_CLASSIC; Curve <= ROUNDED_CORNER_CURVE_APPLE; ++Curve)
	{
		SCOPED_TRACE(Curve);
		CSurfaceGraphics Graphics;
		g_Config.m_QmUiCornerCurve = Curve;
		ASSERT_TRUE(DrawRoundedGradientSurface(&Graphics, Rect, Gradient, 1.0f, ColorRGBA(0, 0, 0, 0), Params));
		const ColorRGBA Center = Graphics.Sample(Rect.Center());
		EXPECT_GT(Center.r, 0.99f);
		EXPECT_GT(Center.a, 0.99f);
	}
}

TEST_F(CQmRoundedSurfaceRender, CenteredFeatherKeepsBoundaryCoverageHalf)
{
	m_Params.m_BorderWidth = 0.0f;
	m_Params.m_PixelSize = 1.0f;
	m_Params.m_AlignToPixel = false;
	ASSERT_TRUE(DrawRoundedSurface(&m_Graphics, m_Rect, ColorRGBA(1, 0, 0, 1), ColorRGBA(), m_Params));
	// 边界在 x=30：0.75px 居中过渡带外缘 30.375、内缘 29.625，边界覆盖率 50%。
	// 避开三角形对角共享边，避免测试光栅器把边界点重复计入相邻三角形。
	ExpectColor(m_Graphics.Sample(vec2(30.0f, 9.0f)), ColorRGBA(1, 0, 0, 0.5f));
	EXPECT_NEAR(m_Graphics.Sample(vec2(30.25f, 9.0f)).a, 1.0f / 6.0f, 0.001f);
	EXPECT_NEAR(m_Graphics.Sample(vec2(29.75f, 9.0f)).a, 5.0f / 6.0f, 0.001f);
	ExpectColor(m_Graphics.Sample(vec2(30.5f, 9.0f)), ColorRGBA(0, 0, 0, 0));
}

TEST_F(CQmRoundedSurfaceRender, GradientFallbackFeatherFollowsEdgeColorAndOpacity)
{
	SQmColorGradient Gradient;
	Gradient.m_NumColors = 2;
	Gradient.m_aColors[0] = ColorRGBA(1, 0, 0, 1);
	Gradient.m_aColors[1] = ColorRGBA(0, 0, 1, 0.5f);
	m_Params.m_BorderWidth = 0.0f;

	ASSERT_TRUE(DrawRoundedGradientSurface(&m_Graphics, m_Rect, Gradient, 0.25f, ColorRGBA(), m_Params));
	// 居中羽化下边界本身拿 50% 覆盖率：左边界首色 1*0.25*0.5，右边界末色 0.5*0.25*0.5。
	ExpectColor(m_Graphics.Sample(vec2(0.0f, 9.0f)), ColorRGBA(1, 0, 0, 0.125f));
	ExpectColor(m_Graphics.Sample(vec2(30.0f, 9.0f)), ColorRGBA(0, 0, 1, 0.0625f));
	ExpectColor(m_Graphics.Sample(vec2(-0.5f, 9.0f)), ColorRGBA(0, 0, 0, 0));
	ExpectColor(m_Graphics.Sample(vec2(30.5f, 9.0f)), ColorRGBA(0, 0, 0, 0));
}

TEST_F(CQmRoundedSurfaceRender, GradientFillAndBothFeatherEdgesKeepTheirVerticalColor)
{
	SQmColorGradient Gradient;
	Gradient.m_NumColors = 2;
	Gradient.m_Direction = vec2(0, 1);
	Gradient.m_aColors[0] = ColorRGBA(1, 0, 0, 0.5f);
	Gradient.m_aColors[1] = ColorRGBA(0, 0, 1, 0.5f);
	m_Params.m_BorderWidth = 0.0f;
	ASSERT_TRUE(DrawRoundedGradientSurface(&m_Graphics, m_Rect, Gradient, 0.5f, ColorRGBA(), m_Params));
	ExpectColor(m_Graphics.Sample(vec2(9.2f, 5.0f)), ColorRGBA(0.75f, 0, 0.25f, 0.25f));
	ExpectColor(m_Graphics.Sample(vec2(0.0f, 5.0f)), ColorRGBA(0.75f, 0, 0.25f, 0.125f));
	ExpectColor(m_Graphics.Sample(vec2(30.0f, 15.0f)), ColorRGBA(0.25f, 0, 0.75f, 0.125f));
}

TEST_F(CQmRoundedSurfaceRender, GradientCoveredByWideBorderKeepsBorderAndFeatherColor)
{
	SQmColorGradient Gradient;
	Gradient.m_NumColors = 2;
	Gradient.m_aColors[0] = ColorRGBA(1, 0, 0, 1);
	Gradient.m_aColors[1] = ColorRGBA(0, 1, 0, 1);
	const ColorRGBA Border(0, 0, 1, 0.7f);
	m_Params.m_BorderWidth = 20.0f;
	ASSERT_TRUE(DrawRoundedGradientSurface(&m_Graphics, m_Rect, Gradient, 0.5f, Border, m_Params));
	ExpectColor(m_Graphics.Sample(vec2(10.37f, 6.23f)), Border);
	ExpectColor(m_Graphics.Sample(vec2(0.0f, 9.0f)), Border.WithAlpha(0.35f));
}

TEST_F(CQmRoundedSurfaceRender, SdfReceivesIndependentFillAndBorderAlpha)
{
	m_Graphics.m_HasSdf = true;
	m_Params.m_Corners = IGraphics::CORNER_R;
	ASSERT_TRUE(DrawRoundedSurface(&m_Graphics, m_Rect, ColorRGBA(1, 0, 0, 0.25f), ColorRGBA(0, 0, 1, 0.7f), m_Params));
	ASSERT_EQ(m_Graphics.m_vSdf.size(), 1u);
	const auto &Sdf = m_Graphics.m_vSdf[0];
	EXPECT_EQ(Sdf.m_FillColor, vec4(1, 0, 0, 0.25f));
	EXPECT_EQ(Sdf.m_BorderColor, vec4(0, 0, 1, 0.7f));
	EXPECT_EQ(Sdf.m_CornerRadii, vec4(0, 4, 4, 0));
	EXPECT_FLOAT_EQ(Sdf.m_Params.x, 1.0f);
}

TEST_F(CQmRoundedSurfaceRender, SdfGlowIsBorderOnlyAndBandExpandsOutsideTheShell)
{
	m_Graphics.m_HasSdf = true;
	SRoundedGlowParams Glow;
	Glow.m_Radius = m_Params.m_Radius;
	Glow.m_Spread = 6.0f;
	Glow.m_Falloff = 2.4f;
	Glow.m_PixelSize = 1.0f;
	ASSERT_TRUE(DrawRoundedSurfaceGlow(&m_Graphics, m_Rect, ColorRGBA(0.4f, 0.75f, 0.95f, 0.3f), Glow));
	ASSERT_EQ(m_Graphics.m_vSdf.size(), 1u);
	const auto &Sdf = m_Graphics.m_vSdf[0];
	// 只描边：填充整体丢弃，光晕不会把外壳内部染上一层色。
	EXPECT_EQ(Sdf.m_FillColor, vec4(0.0f, 0.0f, 0.0f, 0.0f));
	EXPECT_FLOAT_EQ(Sdf.m_GradientParams2.y, 1.0f);
	EXPECT_FLOAT_EQ(Sdf.m_GradientParams2.z, 2.4f);
	EXPECT_EQ(Sdf.m_BorderColor, vec4(0.4f, 0.75f, 0.95f, 0.3f));
	// 环带整段落在外壳之外：SDF 矩形按 Spread 外扩、带宽同为 Spread，
	// 距离场零等值线正好回到外壳边缘，所以最亮处贴着外壳、向外淡出。
	// m_Rect 是 (x, y, 宽, 高) 的 vec4，取分量时按位置读，别用 h/w 这类别名。
	EXPECT_FLOAT_EQ(Sdf.m_Rect.x, m_Rect.x - 6.0f);
	EXPECT_FLOAT_EQ(Sdf.m_Rect.y, m_Rect.y - 6.0f);
	EXPECT_FLOAT_EQ(Sdf.m_Rect.z, m_Rect.w + 12.0f);
	EXPECT_FLOAT_EQ(Sdf.m_Rect.w, m_Rect.h + 12.0f);
	EXPECT_FLOAT_EQ(Sdf.m_Params.x, 6.0f);
	EXPECT_FLOAT_EQ(Sdf.m_TextureParams1.w, 6.0f);
}

TEST_F(CQmRoundedSurfaceRender, SdfGlowKeepsSubpixelBand)
{
	m_Graphics.m_HasSdf = true;
	SRoundedGlowParams Glow;
	Glow.m_Radius = 10.0f;
	Glow.m_Spread = 2.0f;
	Glow.m_PixelSize = 5.0f;
	ASSERT_TRUE(DrawRoundedSurfaceGlow(&m_Graphics, m_Rect, ColorRGBA(1, 1, 1, 0.3f), Glow));
	ASSERT_EQ(m_Graphics.m_vSdf.size(), 1u);
	const auto &Sdf = m_Graphics.m_vSdf[0];
	EXPECT_FLOAT_EQ(Sdf.m_Params.x, 2.0f);
	EXPECT_FLOAT_EQ(Sdf.m_Params.y, 5.0f);
	EXPECT_FLOAT_EQ(Sdf.m_TextureParams1.w, 2.0f);
}

TEST_F(CQmRoundedSurfaceRender, SdfGlowKeepsFullBandAroundNarrowShell)
{
	m_Graphics.m_HasSdf = true;
	SRoundedGlowParams Glow;
	Glow.m_Radius = 2.0f;
	Glow.m_Spread = 4.0f;
	Glow.m_PixelSize = 1.0f;
	ASSERT_TRUE(DrawRoundedSurfaceGlow(&m_Graphics, {0, 0, 4, 20}, ColorRGBA(1, 1, 1, 0.3f), Glow));
	ASSERT_EQ(m_Graphics.m_vSdf.size(), 1u);
	const auto &Sdf = m_Graphics.m_vSdf[0];
	EXPECT_FLOAT_EQ(Sdf.m_Rect.z, 12.0f);
	EXPECT_FLOAT_EQ(Sdf.m_Params.x, 4.0f);
}

TEST_F(CQmRoundedSurfaceRender, GlowWithoutSdfFallsBackToOutwardFadingRings)
{
	m_Graphics.m_HasSdf = false;
	SRoundedGlowParams Glow;
	Glow.m_Radius = m_Params.m_Radius;
	Glow.m_Spread = 6.0f;
	Glow.m_Falloff = 2.4f;
	Glow.m_PixelSize = 1.0f;
	ASSERT_TRUE(DrawRoundedSurfaceGlow(&m_Graphics, m_Rect, ColorRGBA(1.0f, 1.0f, 1.0f, 0.30f), Glow));
	// 回退路径没有带宽内的连续羽化，只能用几道逐层变淡的窄环近似向外扩散；
	// 这里按离开外壳边缘的距离采样，验证「越远越淡」这个光晕语义仍然成立。
	const float NearAlpha = m_Graphics.Sample(vec2(15.0f, -1.5f)).a;
	const float MidAlpha = m_Graphics.Sample(vec2(15.0f, -3.5f)).a;
	const float FarAlpha = m_Graphics.Sample(vec2(15.0f, -5.5f)).a;
	EXPECT_GT(NearAlpha, MidAlpha);
	EXPECT_GT(MidAlpha, FarAlpha);
	EXPECT_GT(FarAlpha, 0.0f);
	// 铺开宽度之外不留残余光圈，外壳内部也不被染色。
	EXPECT_FLOAT_EQ(m_Graphics.Sample(vec2(15.0f, -7.5f)).a, 0.0f);
	EXPECT_FLOAT_EQ(m_Graphics.Sample(vec2(15.0f, 10.0f)).a, 0.0f);
}

// 圆角容器放图：图片作为 SDF 填充被采样，UV 换算必须是「卡片像素 → 图片 UV」，
// 否则放大/平移后图片会错位，四角仍会露出方角。
TEST_F(CQmRoundedSurfaceRender, RoundedImageMapsCardPixelsToImageUV)
{
	const float CardW = 200.0f;
	const float CardH = 100.0f;
	vec4 Params0, Params1;
	// 图片正好铺满卡片：卡片左上角取样 UV 0，右下角取样 UV 1。
	const vec2 Scale(1.0f / CardW, 1.0f / CardH);
	ResolveRoundedImageUV(CardW, CardH, Scale, vec2(0.0f, 0.0f), Params0, Params1);
	// 着色器 Point 以矩形中心为原点：左上角是 (-CardW/2, -CardH/2)。
	const auto SampleUV = [&](const vec2 &Point) {
		return vec2(Point.x * Params0.y + Params0.w, Point.y * Params0.z + Params1.x);
	};
	EXPECT_FLOAT_EQ(Params0.x, 1.0f);
	// UV 是「卡片像素 × 缩放 + 偏移」算出来的，端点会有 1e-7 量级的乘加误差；
	// 拿 EXPECT_FLOAT_EQ 比 0 在 arm64 上必然误报，这里按 UV 精度比。
	EXPECT_NEAR(SampleUV(vec2(-CardW * 0.5f, -CardH * 0.5f)).x, 0.0f, 1e-6f);
	EXPECT_NEAR(SampleUV(vec2(-CardW * 0.5f, -CardH * 0.5f)).y, 0.0f, 1e-6f);
	EXPECT_NEAR(SampleUV(vec2(CardW * 0.5f, CardH * 0.5f)).x, 1.0f, 1e-6f);
	EXPECT_NEAR(SampleUV(vec2(CardW * 0.5f, CardH * 0.5f)).y, 1.0f, 1e-6f);

	// 放大到 2 倍宽度并左移半个图片宽：卡片中心转到图片中心，验证锚点换算。
	const vec2 ZoomScale(2.0f / CardW, 2.0f / CardH);
	const vec2 ZoomOffset(-0.5f, -0.5f);
	ResolveRoundedImageUV(CardW, CardH, ZoomScale, ZoomOffset, Params0, Params1);
	// 卡片中心 → 图片中心：缩放锚点必须保持在图片中央，否则放大时会"跳"。
	EXPECT_FLOAT_EQ(SampleUV(vec2(0.0f, 0.0f)).x, 0.5f);
	EXPECT_FLOAT_EQ(SampleUV(vec2(0.0f, 0.0f)).y, 0.5f);
	// 放大后卡片四角已经落在图片之外（UV 超出 [0,1]）：着色器据此判为透明，
	// 配合圆角覆盖度把方角裁掉——这正是修复前后观感的分界。
	EXPECT_LT(SampleUV(vec2(-CardW * 0.5f, -CardH * 0.5f)).x, 0.0f);
	EXPECT_GT(SampleUV(vec2(CardW * 0.5f, CardH * 0.5f)).x, 1.0f);
	// 左右对称：左侧越界量应等于右侧越界量，否则图片会左右偏移。
	EXPECT_FLOAT_EQ(SampleUV(vec2(-CardW * 0.5f, 0.0f)).x, 1.0f - SampleUV(vec2(CardW * 0.5f, 0.0f)).x);
}

TEST_F(CQmRoundedSurfaceRender, RoundedImageRequiresTextureCapability)
{
	m_Graphics.m_HasSdf = true;
	m_Graphics.m_HasSdfTexture = false;
	m_Params.m_BorderWidth = 0.0f;
	SRoundedImageParams Image;
	SRoundedSurfaceParams Params;
	Params.m_Radius = 8.0f;
	Params.m_PixelSize = 1.0f;
	// 设备不支持纹理圆角时必须明确返回 false，让调用方回退到普通四边形。
	EXPECT_FALSE(DrawRoundedImage(&m_Graphics, m_Rect, Image, ColorRGBA(), Params));
	EXPECT_TRUE(m_Graphics.m_vSdf.empty());
}

TEST_F(CQmRoundedSurfaceRender, TranslucentGradientDoesNotHaveBorderBehindInterior)
{
	for(bool HasSdf : {false, true})
	{
		CSurfaceGraphics Graphics;
		Graphics.m_HasSdf = HasSdf;
		SQmColorGradient Gradient;
		Gradient.m_NumColors = 2;
		Gradient.m_aColors[0] = ColorRGBA(1, 0, 0, 0.4f);
		Gradient.m_aColors[1] = ColorRGBA(0, 1, 0, 0.4f);
		ASSERT_TRUE(DrawRoundedGradientSurface(&Graphics, m_Rect, Gradient, 0.5f, ColorRGBA(0, 0, 1, 0.7f), m_Params));
		const vec2 Point(10.37f, 6.23f);
		if(HasSdf)
		{
			ASSERT_EQ(Graphics.m_vSdf.size(), 1u);
			const auto &Sdf = Graphics.m_vSdf[0];
			EXPECT_FLOAT_EQ(Sdf.m_GradientParams2.x, 1.0f);
			EXPECT_FLOAT_EQ(Sdf.m_GradientParams0.w, Gradient.m_Range);
			EXPECT_FLOAT_EQ(Sdf.m_GradientParams1.w, 2.0f);
			EXPECT_EQ(Sdf.m_aGradientColors[0], vec4(1, 0, 0, 0.2f));
			EXPECT_EQ(Sdf.m_aGradientColors[1], vec4(0, 1, 0, 0.2f));
			EXPECT_FLOAT_EQ(Sdf.m_BorderColor.a, 0.7f);
		}
		else
		{
			ExpectColor(Graphics.Sample(Point), Gradient.Sample((Point - vec2(1, 1)) / vec2(28, 18)).WithMultipliedAlpha(0.5f));
		}
	}
}

// 看图窗口的圆角靠「父容器裁剪子图片」实现：按行补背景色。
// 内缩量必须是单调递减到 0（否则圆角会出现台阶或缺口），
// 且首行内缩接近半径本身、末行内缩为 0——这两条错了肉眼会看到缺角。
TEST(QmScreenshotViewerRoundedCorners, InsetFallsFromRadiusToZeroAcrossTheCorner)
{
	constexpr float R = 14.0f;
	// 第一行几乎要切掉整个半径（圆弧最外侧）。
	EXPECT_NEAR(qm_screenshot_viewer::RoundedCornerInset(R, 0.0f), R, 0.01f);
	// 走到半径处圆角结束，不再内缩。
	EXPECT_FLOAT_EQ(qm_screenshot_viewer::RoundedCornerInset(R, R), 0.0f);
	EXPECT_FLOAT_EQ(qm_screenshot_viewer::RoundedCornerInset(R, R + 5.0f), 0.0f);
	// 中间必须单调递减，且始终在 [0, R] 内。
	float Previous = qm_screenshot_viewer::RoundedCornerInset(R, 0.0f);
	for(float Row = 0.0f; Row <= R; Row += 0.5f)
	{
		const float Inset = qm_screenshot_viewer::RoundedCornerInset(R, Row);
		EXPECT_LE(Inset, Previous + 0.001f) << "row " << Row;
		EXPECT_GE(Inset, 0.0f);
		EXPECT_LE(Inset, R);
		Previous = Inset;
	}
}

TEST(QmScreenshotViewerRoundedCorners, ZeroRadiusNeverCutsAnything)
{
	// 半径为 0（或非法）时必须完全不裁剪，否则小窗口会被吃掉一条边。
	EXPECT_FLOAT_EQ(qm_screenshot_viewer::RoundedCornerInset(0.0f, 0.0f), 0.0f);
	EXPECT_FLOAT_EQ(qm_screenshot_viewer::RoundedCornerInset(-5.0f, 0.0f), 0.0f);
}

TEST(QmRoundedSurfaceRender, AnimatedSurfaceKeepsSubpixelMotionInBothBackends)
{
	for(const bool Sdf : {false, true})
	{
		SCOPED_TRACE(Sdf);
		CSurfaceGraphics Graphics;
		Graphics.m_HasSdf = Sdf;
		SRoundedSurfaceParams Params;
		Params.m_Radius = 4.0f;
		Params.m_PixelSize = 1.0f;
		Params.m_AlignToPixel = false;
		const ColorRGBA Fill(1, 1, 1, 1);
		DrawRoundedSurface(&Graphics, {0.1f, 0.1f, 30.2f, 20.2f}, Fill, ColorRGBA(), Params);
		if(Sdf)
		{
			ASSERT_EQ(Graphics.m_vSdf.size(), 1u);
			EXPECT_FLOAT_EQ(Graphics.m_vSdf[0].m_Rect.x, 0.1f);
			EXPECT_FLOAT_EQ(Graphics.m_vSdf[0].m_Rect.z, 30.2f);
		}
		else
		{
			// 几何回退的圆角过渡带与 SDF 同口径：以边界为中心、宽 0.75 物理像素。
			// 右直边在 30.3，采样点 30.55 位于外侧 0.25px，覆盖率约 0.17。
			EXPECT_NEAR(Graphics.Sample(vec2(30.55f, 10)).a, 1.0f - (0.25f + 0.375f) / 0.75f, 0.001f);
			EXPECT_EQ(Graphics.m_AntialiasDraws, 0);
		}
	}
}

TEST_F(CQmRoundedSurfaceRender, SubpixelFallbackKeepsTranslucentFillSeparateFromBorder)
{
	m_Params.m_AlignToPixel = false;
	const ColorRGBA Fill(0.2f, 0.4f, 0.6f, 0.3f);
	const ColorRGBA Border(0.9f, 0.1f, 0.2f, 0.6f);
	DrawRoundedSurface(&m_Graphics, {0.1f, 0.1f, 30.2f, 20.2f}, Fill, Border, m_Params);
	ExpectColor(m_Graphics.Sample(vec2(8, 9)), Fill);
	ExpectColor(m_Graphics.Sample(vec2(29.5f, 9)), Border);
}
