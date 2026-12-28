#include <game/client/components/qmclient/input_overlay.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>
#include <test/support/qm_ui_test_input.h>

#include <array>
#include <cmath>
#include <limits>
#include <new>
#include <span>
#include <vector>

namespace
{
	class COverlayGraphics : public CIconBenchmarkGraphics
	{
	public:
		std::array<int, 4> m_aUnloads{};
		std::vector<TSolidQuad> m_vQuads;
		void QuadsDrawSolid(std::span<const TSolidQuad> Quads) override
		{
			m_vQuads.insert(m_vQuads.end(), Quads.begin(), Quads.end());
		}
		CTextureHandle CreateLayoutTexture(int Id) { return CreateTextureHandle(Id); }

		void UnloadTexture(CTextureHandle *pHandle) override
		{
			++m_aUnloads.at(pHandle->Id());
			pHandle->Invalidate();
		}
	};
}

TEST(QmInputOverlayLayoutTexture, FailedReplacementReleasesOnlyTheCandidateTexture)
{
	COverlayGraphics Graphics;
	std::vector<QmInputOverlay::CObsLayoutTexture> vActive;
	vActive.emplace_back().Take(Graphics, Graphics.CreateLayoutTexture(1));
	const auto LoadReplacement = [&] {
		std::vector<QmInputOverlay::CObsLayoutTexture> vCandidate;
		vCandidate.emplace_back().Take(Graphics, Graphics.CreateLayoutTexture(2));
		throw std::bad_alloc();
	};

	EXPECT_THROW(LoadReplacement(), std::bad_alloc);
	EXPECT_EQ(Graphics.m_aUnloads[2], 1);
	EXPECT_EQ(Graphics.m_aUnloads[1], 0);
	EXPECT_EQ(vActive.front().Handle().Id(), 1);

	vActive.clear();
	EXPECT_EQ(Graphics.m_aUnloads[1], 1);
	EXPECT_EQ(Graphics.m_aUnloads[2], 1);
}

TEST(QmInputOverlayLayoutTexture, MovingLayoutKeepsTextureUntilTheNewOwnerIsDestroyed)
{
	COverlayGraphics Graphics;
	std::vector<QmInputOverlay::CObsLayoutTexture> vLayouts;
	vLayouts.emplace_back().Take(Graphics, Graphics.CreateLayoutTexture(1));

	vLayouts.reserve(vLayouts.capacity() + 1);
	EXPECT_EQ(Graphics.m_aUnloads[1], 0);
	EXPECT_EQ(vLayouts.front().Handle().Id(), 1);

	vLayouts.clear();
	EXPECT_EQ(Graphics.m_aUnloads[1], 1);
}

TEST(QmInputOverlayAtlasSampling, RoundedSampleCanReachTheImageEdge)
{
	const auto Rect = QmInputOverlay::ResolveObsAtlasSampleRect(2.6f, 4.4f, 8.0f, 8.0f, 11, 12);
	ASSERT_TRUE(Rect.has_value());
	EXPECT_EQ(Rect->m_X, 3);
	EXPECT_EQ(Rect->m_Y, 4);
	EXPECT_EQ(Rect->m_W, 8);
	EXPECT_EQ(Rect->m_H, 8);
}

TEST(QmInputOverlayAtlasSampling, RejectsBoundsThatCannotFitInTheAtlas)
{
	constexpr int MaxSize = std::numeric_limits<int>::max();
	const float LastWholeColumn = std::nextafter(static_cast<float>(MaxSize), 0.0f);
	EXPECT_FALSE(QmInputOverlay::ResolveObsAtlasSampleRect(LastWholeColumn, 0.0f, 256.0f, 8.0f, MaxSize, 64).has_value());
	EXPECT_FALSE(QmInputOverlay::ResolveObsAtlasSampleRect(0.0f, 60.0f, 8.0f, 8.0f, 64, 64).has_value());
}

TEST(QmInputOverlayAtlasSampling, PressedUvKeepsFractionalMappingAndChecksBottomEdge)
{
	const auto Region = QmInputOverlay::ObsAtlasRegion(2.5f, 1.25f, 3.5f, 6.75f, 8, 16, 8);
	EXPECT_FLOAT_EQ(Region.m_U0, 0.3125f);
	EXPECT_FLOAT_EQ(Region.m_U1, 0.75f);
	EXPECT_FLOAT_EQ(Region.m_V0, 0.078125f);
	EXPECT_FLOAT_EQ(Region.m_V1, 0.5f);
	ASSERT_TRUE(Region.m_HasPressed);
	EXPECT_FLOAT_EQ(Region.m_PressedV0, 0.578125f);
	EXPECT_FLOAT_EQ(Region.m_PressedV1, 1.0f);
	EXPECT_FALSE(QmInputOverlay::ObsAtlasRegion(2.5f, 1.25f, 3.5f, 6.75f, 8, 16, 9).m_HasPressed);
	EXPECT_FALSE(QmInputOverlay::ObsAtlasRegion(2.5f, 1.25f, 3.5f, 6.75f, 8, 16, 0).m_HasPressed);
}

TEST(QmInputOverlayInput, LiveViewBorrowsKeyStatesAndSamplesNativeMouseAtEachRead)
{
	class COverlayInput final : public qm_ui_test::CTestInput
	{
	public:
		std::array<bool, KEY_LAST> m_aHeld{};
		std::array<bool, KEY_LAST> m_aPressed{};
		int m_Mouse = 0;
		mutable int m_Views = 0;

		SKeyStateView KeyStates() const override
		{
			++m_Views;
			return {m_aHeld, m_aPressed};
		}
		bool NativeMousePressed(int Button) const override { return Button == m_Mouse; }
	};
	COverlayInput Input;
	Input.m_aHeld[KEY_LALT] = true;
	Input.m_aPressed[KEY_A] = true;
	const QmInputOverlay::CInputView View(Input);
	EXPECT_TRUE(View.Held(KEY_LALT));
	EXPECT_FALSE(View.Held(KEY_A));
	EXPECT_TRUE(View.Pressed(KEY_A));
	EXPECT_FALSE(View.Pressed(KEY_LALT));
	EXPECT_FALSE(View.Held(KEY_LAST));
	EXPECT_FALSE(View.Pressed(KEY_FIRST - 1));
	EXPECT_FALSE(View.Mouse(2));
	Input.m_Mouse = 2;
	EXPECT_TRUE(View.Mouse(2));
	EXPECT_EQ(Input.m_Views, 1);
}

TEST(QmInputOverlayInput, DemoReplacesWindowAndUsesOriginalNativeButtonOrder)
{
	qm_ui_test::CTestInput Input;
	Input.m_HeldKey = KEY_LSHIFT;
	Input.m_RawPressedKey = KEY_A;
	const QmInputOverlay::CInputView Live(Input);
	EXPECT_TRUE(Live.Held(KEY_LSHIFT));
	EXPECT_TRUE(Live.Pressed(KEY_A));
	unsigned char aRecorded[CQmDemoInputRecord::KEY_BYTES]{};
	aRecorded[36] = 0x10;
	const QmInputOverlay::CInputView Demo(Input, &aRecorded);
	EXPECT_FALSE(Demo.Held(KEY_LSHIFT));
	EXPECT_FALSE(Demo.Pressed(KEY_A));
	EXPECT_TRUE(Demo.Mouse(2));
	EXPECT_FALSE(Demo.Mouse(3));
	EXPECT_FALSE(Demo.Mouse(NUM_MOUSE_BUTTONS + 1));
}

TEST(QmInputOverlayInput, WheelDirectionsExpireIndependentlyAndDemoSequenceIsConsumedOnce)
{
	QmInputOverlay::CWheelDisplay Display;
	Display.Advance(1.0f, 1, 10);
	Display.Advance(1.25f, 8, 11);
	Display.Advance(1.5f, 8, 11);
	EXPECT_TRUE(Display.Visible(1));
	EXPECT_TRUE(Display.Visible(4));
	EXPECT_FALSE(Display.Visible(2));
	Display.Advance(1.625f, 8, 11);
	EXPECT_FALSE(Display.Visible(1));
	EXPECT_TRUE(Display.Visible(0));
	Display.Advance(1.875f, 8, 11);
	EXPECT_FALSE(Display.Visible(0));
	Display.Advance(2.0f, 2);
	Display.Advance(2.125f, 8, 11);
	EXPECT_TRUE(Display.Visible(2));
	EXPECT_TRUE(Display.Visible(4));
}

TEST(QmInputOverlayPreview, ScalesContentToFitAndMapsPositionToFreeSpace)
{
	const auto Shrunk = QmInputOverlay::ResolvePreviewPlacement(200.0f, 100.0f, 25.0f, 75.0f, 10.0f, 20.0f, 100.0f, 100.0f);
	EXPECT_FLOAT_EQ(Shrunk.m_FitScale, 0.5f);
	EXPECT_FLOAT_EQ(Shrunk.m_X, 10.0f);
	EXPECT_FLOAT_EQ(Shrunk.m_Y, 57.5f);

	const auto Positioned = QmInputOverlay::ResolvePreviewPlacement(100.0f, 50.0f, 25.0f, 80.0f, 10.0f, 20.0f, 300.0f, 100.0f);
	EXPECT_FLOAT_EQ(Positioned.m_FitScale, 1.0f);
	EXPECT_FLOAT_EQ(Positioned.m_X, 60.0f);
	EXPECT_FLOAT_EQ(Positioned.m_Y, 60.0f);

	const auto Degenerate = QmInputOverlay::ResolvePreviewPlacement(0.0f, 50.0f, 0.0f, 0.0f, 10.0f, 20.0f, 100.0f, 100.0f);
	EXPECT_FLOAT_EQ(Degenerate.m_FitScale, 1.0f);
	EXPECT_FLOAT_EQ(Degenerate.m_X, 10.0f);
	EXPECT_FLOAT_EQ(Degenerate.m_Y, 20.0f);
}

TEST(QmInputOverlayVectorKeys, SkewedKeyKeepsEachCornerColorAndFillOrder)
{
	COverlayGraphics Graphics;
	CQmSolidQuadBatch<> Batch;
	const std::array<GL_SColor, 4> aBorder = {{{255, 10, 50, 111}, {30, 255, 20, 98}, {10, 20, 200, 70}, {128, 128, 40, 51}}};
	const ColorRGBA Fill(0.2f, 0.8f, 0.4f, 0.3f);
	QmInputOverlay::AppendVectorKey(Graphics, Batch, 10.f, 20.f, 14.f, 8.f, -3.f, 1.f, aBorder, Fill);
	Batch.Flush(Graphics);
	ASSERT_EQ(Graphics.m_vQuads.size(), 5u);
	const vec2 aOutside[] = {{7, 20}, {21, 20}, {24, 28}, {10, 28}};
	const vec2 aInside[] = {{8, 21}, {20, 21}, {23, 27}, {11, 27}};
	for(int i = 0; i < 4; ++i)
	{
		const auto &Edge = Graphics.m_vQuads[i];
		const int Next = (i + 1) % 4;
		EXPECT_EQ(Edge[0].m_Pos, aOutside[i]);
		EXPECT_EQ(Edge[1].m_Pos, aOutside[Next]);
		EXPECT_EQ(Edge[2].m_Pos, aInside[i]);
		EXPECT_EQ(Edge[3].m_Pos, aInside[Next]);
		EXPECT_EQ(Edge[0].m_Color, aBorder[i]);
		EXPECT_EQ(Edge[1].m_Color, aBorder[Next]);
		EXPECT_EQ(Edge[2].m_Color, aBorder[i]);
		EXPECT_EQ(Edge[3].m_Color, aBorder[Next]);
	}
	const auto &Body = Graphics.m_vQuads.back();
	EXPECT_EQ(Body[0].m_Pos, aInside[0]);
	EXPECT_EQ(Body[1].m_Pos, aInside[1]);
	EXPECT_EQ(Body[2].m_Pos, aInside[3]);
	EXPECT_EQ(Body[3].m_Pos, aInside[2]);
	for(const auto &Vertex : Body)
		EXPECT_EQ(Vertex.m_Color, IGraphics::NormalizeColor(Fill));
}

TEST(QmInputOverlayVectorKeys, ClampedBorderAndTransparentFillDoNotChangeFollowingKey)
{
	COverlayGraphics Graphics;
	CQmSolidQuadBatch<> Batch;
	const ColorRGBA Clear(0.f, 0.f, 0.f, 0.f);
	QmInputOverlay::AppendVectorKey(Graphics, Batch, 0.f, 0.f, 10.f, 15.f, 0.f, 20.f, {}, Clear);
	QmInputOverlay::AppendVectorKey(Graphics, Batch, 0.f, 0.f, 10.f, 15.f, 0.f, 0.f, {}, Clear);
	QmInputOverlay::AppendVectorKey(Graphics, Batch, 0.f, 0.f, 0.f, 15.f, 0.f, 3.f, {}, Clear);
	QmInputOverlay::AppendVectorKey(Graphics, Batch, 25.f, 45.f, 10.f, 8.f, 0.f, 0.f, {}, ColorRGBA(1.f, 1.f, 1.f, 1.f));
	Batch.Flush(Graphics);
	ASSERT_EQ(Graphics.m_vQuads.size(), 5u);
	EXPECT_FLOAT_EQ(Graphics.m_vQuads[0][2].m_Pos.x, 4.9f);
	EXPECT_FLOAT_EQ(Graphics.m_vQuads[0][3].m_Pos.x, 5.1f);
	EXPECT_EQ(Graphics.m_vQuads.back()[0].m_Pos, vec2(25, 45));
	EXPECT_EQ(Graphics.m_vQuads.back()[3].m_Pos, vec2(35, 53));
}
