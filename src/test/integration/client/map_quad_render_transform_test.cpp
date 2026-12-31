#include <engine/shared/map.h>
#include <engine/storage.h>

#include <game/map/render_layer.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>
#include <test/test.h>

#include <array>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

namespace
{
	class CQuadTransformGraphics : public CIconBenchmarkGraphics
	{
	public:
		size_t m_BufferedQuads = 0;
		std::optional<CFreeformItem> m_ImmediateQuad;

		bool IsQuadBufferingEnabled() override { return true; }
		void RenderQuadLayer(int BufferContainerIndex, SQuadRenderInfo *pQuadInfo, size_t QuadNum, int QuadOffset, bool Grouped) override
		{
			m_BufferedQuads += QuadNum;
		}
		void TrianglesBegin() override {}
		void TrianglesEnd() override {}
		void QuadsSetSubsetFree(float, float, float, float, float, float, float, float, int) override {}
		void QuadsDrawFreeform(const CFreeformItem *pItems, int Num) override
		{
			ASSERT_EQ(Num, 1);
			m_ImmediateQuad = pItems[0];
		}
	};

	class CQuadBatchGraphics : public CQuadTransformGraphics
	{
		float m_U = 0.0f;
		std::array<ColorRGBA, 4> m_aColors{};

	public:
		struct SDraw
		{
			CFreeformItem m_Item;
			float m_U;
			std::array<ColorRGBA, 4> m_aColors;
		};

		float m_Left = 0.0f;
		int m_Batches = 0;
		std::vector<SDraw> m_vDraws;
		void GetScreen(float *pX0, float *pY0, float *pX1, float *pY1) const override
		{
			*pX0 = m_Left;
			*pY0 = 0;
			*pX1 = m_Left + 1920;
			*pY1 = 1080;
		}
		void QuadsSetSubsetFree(float U, float, float, float, float, float, float, float, int) override { m_U = U; }
		void SetColor4(ColorRGBA TL, ColorRGBA TR, ColorRGBA BL, ColorRGBA BR) override { m_aColors = {TL, TR, BL, BR}; }
		void QuadsDrawFreeform(const CFreeformItem *pItems, int Num) override
		{
			++m_Batches;
			for(int i = 0; i < Num; ++i)
				m_vDraws.push_back({pItems[i], m_U, m_aColors});
		}
	};

	CQuad MakeImmediateQuad(int X, int Y, int Width, int Height)
	{
		CQuad Quad{};
		Quad.m_aPoints[0] = {i2fx(X), i2fx(Y)};
		Quad.m_aPoints[1] = {i2fx(X + Width), i2fx(Y)};
		Quad.m_aPoints[2] = {i2fx(X), i2fx(Y + Height)};
		Quad.m_aPoints[3] = {i2fx(X + Width), i2fx(Y + Height)};
		for(auto &Color : Quad.m_aColors)
			Color = CColor(64, 128, 255, 128);
		return Quad;
	}

	enum class EChangingOffset
	{
		COLOR,
		POSITION,
	};

	class MapQuadBufferedOffsetIntegration : public ::testing::TestWithParam<EChangingOffset>
	{
	};

	class CQuadTransformEnvelope : public IEnvelopeEval
	{
	public:
		float m_RotationDegrees = 0.0f;
		mutable std::vector<std::pair<int, int>> m_vRequests;

		void EnvelopeEval(int TimeOffsetMillis, int EnvelopeIndex, ColorRGBA &Result, size_t Channels) const override
		{
			m_vRequests.emplace_back(EnvelopeIndex, TimeOffsetMillis);
			if(Channels == 3)
				Result.b = m_RotationDegrees;
		}
	};
}

TEST_P(MapQuadBufferedOffsetIntegration, DistinctIntegerOffsetsReachTheEnvelopeEvaluator)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(pStorage.get(), "quad-envelope-offsets.map"));

	constexpr int FirstOffset = 1 << 24;
	std::array<CQuad, 2> aQuads{};
	for(auto &Quad : aQuads)
	{
		Quad.m_ColorEnv = 0;
		Quad.m_PosEnv = 1;
		Quad.m_ColorEnvOffset = Quad.m_PosEnvOffset = FirstOffset;
	}
	if(GetParam() == EChangingOffset::COLOR)
		++aQuads[1].m_ColorEnvOffset;
	else
		++aQuads[1].m_PosEnvOffset;
	CMapItemLayerQuads Item{};
	Item.m_Image = -1;
	Item.m_NumQuads = static_cast<int>(aQuads.size());
	Item.m_Data = Writer.AddDataSwapped(sizeof(aQuads), aQuads.data());
	ASSERT_GE(Item.m_Data, 0);
	ASSERT_TRUE(Writer.Finish());

	CMap Map;
	ASSERT_TRUE(Map.GetReader()->Open(pStorage.get(), "quad-envelope-offsets.map", IStorage::TYPE_SAVE));
	CQuadTransformEnvelope Envelope;
	auto pEnvelopeManager = std::make_shared<CEnvelopeManager>(&Envelope, &Map);
	CQuadTransformGraphics Graphics;
	CRenderLayerQuads Layer(0, 0, 0, &Item);
	Layer.OnInit(&Graphics, nullptr, nullptr, pEnvelopeManager, &Map, nullptr, true);
	ASSERT_TRUE(Layer.IsValid());
	Layer.Prepare().Finish();
	CRenderLayerParams Params{};
	Params.m_RenderType = RENDERTYPE_FULL_DESIGN;
	EXPECT_TRUE(Layer.DoRender(Params));
	Layer.Render(Params);
	Layer.Unload();

	EXPECT_EQ(Graphics.m_BufferedQuads, aQuads.size());
	const std::vector<std::pair<int, int>> vExpected = {
		{0, FirstOffset}, {1, FirstOffset},
		{0, aQuads[1].m_ColorEnvOffset}, {1, aQuads[1].m_PosEnvOffset}};
	EXPECT_EQ(Envelope.m_vRequests, vExpected);
}

INSTANTIATE_TEST_SUITE_P(EnvelopeKinds, MapQuadBufferedOffsetIntegration,
	::testing::Values(EChangingOffset::COLOR, EChangingOffset::POSITION),
	[](const ::testing::TestParamInfo<EChangingOffset> &Info) {
		return Info.param == EChangingOffset::COLOR ? "Color" : "Position";
	});

TEST(MapQuadRenderTransformIntegration, ImmediateRotationKeepsCoordinatesOutsideTheFixedPointRange)
{
	CQuadTransformGraphics Graphics;
	CRenderMap Renderer;
	Renderer.Init(&Graphics, nullptr);
	CQuadTransformEnvelope Envelope;
	Envelope.m_RotationDegrees = 90.0f;
	CQuad Quad{};
	Quad.m_PosEnv = 0;
	Quad.m_ColorEnv = -1;
	Quad.m_aPoints[0] = {-i2fx(1500000), 0};
	Quad.m_aPoints[4] = {i2fx(1500000), 0};

	Renderer.ForceRenderQuads(&Quad, 1, &Envelope, 1.0f);

	ASSERT_TRUE(Graphics.m_ImmediateQuad.has_value());
	EXPECT_FLOAT_EQ(Graphics.m_ImmediateQuad->m_Y0, -3000000.0f);
}

TEST(MapQuadRenderTransformIntegration, ImmediateRotationPreservesNormalFixedPointTruncation)
{
	CQuadTransformGraphics Graphics;
	CRenderMap Renderer;
	Renderer.Init(&Graphics, nullptr);
	CQuadTransformEnvelope Envelope;
	Envelope.m_RotationDegrees = 30.0f;
	CQuad Quad{};
	Quad.m_PosEnv = 0;
	Quad.m_ColorEnv = -1;
	Quad.m_aPoints[0] = {3, 0};

	Renderer.ForceRenderQuads(&Quad, 1, &Envelope, 1.0f);

	ASSERT_TRUE(Graphics.m_ImmediateQuad.has_value());
	EXPECT_FLOAT_EQ(Graphics.m_ImmediateQuad->m_X0, fx2f(2));
	EXPECT_FLOAT_EQ(Graphics.m_ImmediateQuad->m_Y0, fx2f(1));
}

TEST(MapQuadRenderTransformIntegration, ImmediateRotationSkipsNonFiniteEnvelopeResults)
{
	CQuadTransformGraphics Graphics;
	CRenderMap Renderer;
	Renderer.Init(&Graphics, nullptr);
	CQuadTransformEnvelope Envelope;
	Envelope.m_RotationDegrees = std::numeric_limits<float>::quiet_NaN();
	CQuad Quad{};

	Renderer.ForceRenderQuads(&Quad, 1, &Envelope, 1.0f);

	EXPECT_FALSE(Graphics.m_ImmediateQuad.has_value());
}

TEST(MapQuadRenderTransformIntegration, ConsecutiveQuadsPreserveSubsetCornerColorsAndEnvelopeAlpha)
{
	class COpacityEnvelope final : public IEnvelopeEval
	{
	public:
		void EnvelopeEval(int Offset, int Index, ColorRGBA &Result, size_t Channels) const override
		{
			if(Channels == 4 && Index == 1)
				Result.a = 0.25f;
		}
	};
	CQuadBatchGraphics Graphics;
	CRenderMap Renderer;
	Renderer.Init(&Graphics, nullptr);
	COpacityEnvelope Envelope;
	std::array<CQuad, 70> aQuads;
	for(int i = 0; i < static_cast<int>(aQuads.size()); ++i)
	{
		CQuad &Quad = aQuads[i];
		Quad = MakeImmediateQuad(i * 5, 10, 12, 12);
		if(i >= 67)
			Quad.m_aTexcoords[0].x = i2fx(1);
		if(i >= 68)
			Quad.m_aColors[3].r = 255;
		if(i == 69)
			Quad.m_ColorEnv = 1;
	}
	Renderer.ForceRenderQuads(aQuads.data(), static_cast<int>(aQuads.size()), &Envelope, 0.5f);
	ASSERT_EQ(Graphics.m_vDraws.size(), aQuads.size());
	EXPECT_LT(Graphics.m_Batches, 10);
	for(size_t i = 0; i < aQuads.size(); ++i)
	{
		const auto &Draw = Graphics.m_vDraws[i];
		EXPECT_FLOAT_EQ(Draw.m_Item.m_X0, i * 5.0f);
		EXPECT_FLOAT_EQ(Draw.m_U, i >= 67 ? 1.0f : 0.0f);
		EXPECT_FLOAT_EQ(Draw.m_aColors[2].r, i >= 68 ? 1.0f : 64.0f / 255.0f);
		EXPECT_FLOAT_EQ(Draw.m_aColors[3].r, 64.0f / 255.0f);
		EXPECT_FLOAT_EQ(Draw.m_aColors[0].a, i == 69 ? 16.0f / 255.0f : 64.0f / 255.0f);
	}
}

TEST(MapQuadRenderTransformIntegration, VisibilityUsesCurrentScreenAndTransformedCornersWithoutSkippingEnvelopeSamples)
{
	class CMovingEnvelope final : public IEnvelopeEval
	{
	public:
		mutable std::vector<int> m_vRequests;
		void EnvelopeEval(int Offset, int Index, ColorRGBA &Result, size_t Channels) const override
		{
			m_vRequests.push_back(Offset);
			if(Channels == 3)
				Result.r = static_cast<float>(Offset);
		}
	};
	CQuadBatchGraphics Graphics;
	CRenderMap Renderer;
	Renderer.Init(&Graphics, nullptr);
	CMovingEnvelope Envelope;
	std::array<CQuad, 4> aQuads = {
		MakeImmediateQuad(5000, 10, 10, 10),
		MakeImmediateQuad(5200, 50, 10, 10),
		MakeImmediateQuad(0, 80, 10, 10),
		MakeImmediateQuad(-20, -20, 1960, 1120)};
	aQuads[0].m_PosEnvOffset = -4990;
	aQuads[2].m_PosEnvOffset = 7000;
	auto Draw = [&] {
		Graphics.m_vDraws.clear();
		Envelope.m_vRequests.clear();
		Renderer.ForceRenderQuads(aQuads.data(), static_cast<int>(aQuads.size()), &Envelope, 1.0f);
		EXPECT_EQ(Envelope.m_vRequests, (std::vector<int>{0, -4990, 0, 0, 0, 7000, 0, 0}));
	};
	Draw();
	ASSERT_EQ(Graphics.m_vDraws.size(), 2U);
	EXPECT_FLOAT_EQ(Graphics.m_vDraws[0].m_Item.m_X0, 10.0f);
	// 四个顶点全在视口外，但整个视口都被覆盖。
	EXPECT_FLOAT_EQ(Graphics.m_vDraws[1].m_Item.m_X0, -20.0f);
	Graphics.m_Left = 5000;
	Draw();
	ASSERT_EQ(Graphics.m_vDraws.size(), 1U);
	EXPECT_FLOAT_EQ(Graphics.m_vDraws.front().m_Item.m_X0, 5200.0f);
}
