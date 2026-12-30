// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include <game/client/components/qmclient/monitoring/fps_curve.h>

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace
{
	using namespace qm_fps_curve;

	float CubicY(const SBezier &Segment, float T)
	{
		const float U = 1.0f - T;
		return U * U * U * Segment.m_Y0 +
		       3.0f * U * U * T * Segment.m_C1Y +
		       3.0f * U * T * T * Segment.m_C2Y +
		       T * T * T * Segment.m_Y1;
	}

	std::array<uint8_t, 4> PixelAt(const std::vector<uint8_t> &vPixels, int X, int Y)
	{
		const size_t Offset = (static_cast<size_t>(Y) * WIDTH + X) * 4;
		return {vPixels[Offset], vPixels[Offset + 1], vPixels[Offset + 2], vPixels[Offset + 3]};
	}
}

TEST(QmFpsCurve, SplitsUnknownSamplesAndMapsEndpoints)
{
	const float Invalid = std::numeric_limits<float>::quiet_NaN();
	const std::vector<SSample> vSamples = {
		{0.0, 0.0f},
		{10.0, 100.0f},
		{20.0, Invalid},
		{30.0, 50.0f},
		{40.0, 50.0f},
	};
	const auto vRuns = BuildRuns(vSamples.data(), vSamples.size());
	ASSERT_EQ(vRuns.size(), 2u);
	ASSERT_EQ(vRuns[0].m_vSegments.size(), 1u);

	const SBezier &First = vRuns[0].m_vSegments[0];
	EXPECT_NEAR(First.m_X0, XForTime(0.0, 0.0), 1e-4f);
	EXPECT_NEAR(First.m_Y0, YForValue(0.0f), 1e-4f);
	EXPECT_NEAR(First.m_X1, XForTime(10.0, 0.0), 1e-4f);
	EXPECT_NEAR(First.m_Y1, YForValue(100.0f), 1e-4f);
	EXPECT_FLOAT_EQ(YForValue(0.0f), 260.0f);
	EXPECT_FLOAT_EQ(YForValue(100.0f), 0.75f);

	const SBezier &Second = vRuns[1].m_vSegments[0];
	EXPECT_NEAR(Second.m_X0, XForTime(30.0, 0.0), 1e-4f);
	EXPECT_NEAR(Second.m_Y0, YForValue(50.0f), 1e-4f);
	EXPECT_GT(Second.m_X0, First.m_X1);
}

TEST(QmFpsCurve, OppositeNeighborSlopesUseZeroTangentAndDoNotOvershoot)
{
	const std::vector<SSample> vSamples = {
		{0.0, 0.0f},
		{10.0, 100.0f},
		{20.0, 0.0f},
	};
	const auto vRuns = BuildRuns(vSamples.data(), vSamples.size());
	ASSERT_EQ(vRuns.size(), 1u);
	ASSERT_EQ(vRuns[0].m_vSegments.size(), 2u);

	const SBezier &Rising = vRuns[0].m_vSegments[0];
	const SBezier &Falling = vRuns[0].m_vSegments[1];
	const float Top = YForValue(100.0f);
	EXPECT_NEAR(Rising.m_Y1, Top, 1e-4f);
	EXPECT_NEAR(Rising.m_C2Y, Top, 1e-4f);
	EXPECT_NEAR(Falling.m_C1Y, Top, 1e-4f);

	for(const SBezier *pSegment : {&Rising, &Falling})
	{
		for(int Step = 0; Step <= 32; ++Step)
		{
			const float Y = CubicY(*pSegment, Step / 32.0f);
			EXPECT_GE(Y, Top - 1e-3f);
			EXPECT_LE(Y, YForValue(0.0f) + 1e-3f);
		}
	}
}

TEST(QmFpsCurve, SameSignNeighborSlopesUseWeightedHarmonicTangent)
{
	const std::vector<SSample> vSamples = {
		{0.0, 20.0f},
		{10.0, 40.0f},
		{30.0, 90.0f},
	};
	const auto vRuns = BuildRuns(vSamples.data(), vSamples.size());
	ASSERT_EQ(vRuns.size(), 1u);
	ASSERT_EQ(vRuns[0].m_vSegments.size(), 2u);

	const float X0 = XForTime(0.0, 0.0);
	const float X1 = XForTime(10.0, 0.0);
	const float X2 = XForTime(30.0, 0.0);
	const float Y0 = YForValue(20.0f);
	const float Y1 = YForValue(40.0f);
	const float Y2 = YForValue(90.0f);
	const float S1 = (Y1 - Y0) / (X1 - X0);
	const float S2 = (Y2 - Y1) / (X2 - X1);
	const float H1 = X1 - X0;
	const float H2 = X2 - X1;
	const float L = 2.0f * H2 + H1;
	const float R = H2 + 2.0f * H1;
	const float Tangent = (L + R) / (L / S1 + R / S2);

	EXPECT_NEAR(vRuns[0].m_vSegments[0].m_C2Y, Y1 - Tangent * (X1 - X0) / 3.0f, 0.01f);
	EXPECT_NEAR(vRuns[0].m_vSegments[1].m_C1Y, Y1 + Tangent * (X2 - X1) / 3.0f, 0.01f);
}

TEST(QmFpsCurve, ExpandsScaleForHighFpsInsteadOfSaturatingAtTop)
{
	const std::vector<SSample> vSamples = {
		{0.0, 500.0f},
		{10.0, 800.0f},
	};
	EXPECT_FLOAT_EQ(ChooseValueMax(vSamples.data(), vSamples.size()), 1000.0f);
	const std::vector<SSample> vLow = {
		{0.0, 60.0f},
		{10.0, 100.0f},
	};
	EXPECT_FLOAT_EQ(ChooseValueMax(vLow.data(), vLow.size()), 100.0f);
	const std::vector<SSample> vMid = {
		{0.0, 101.0f},
		{10.0, 150.0f},
	};
	EXPECT_FLOAT_EQ(ChooseValueMax(vMid.data(), vMid.size()), 200.0f);

	const auto vRuns = BuildRuns(vSamples.data(), vSamples.size(), 0.0, 1000.0f);
	ASSERT_EQ(vRuns.size(), 1u);
	ASSERT_EQ(vRuns[0].m_vSegments.size(), 1u);
	const SBezier &Segment = vRuns[0].m_vSegments[0];
	EXPECT_NEAR(Segment.m_Y0, YForValue(500.0f, 1000.0f), 1e-4f);
	EXPECT_NEAR(Segment.m_Y1, YForValue(800.0f, 1000.0f), 1e-4f);
	EXPECT_GT(Segment.m_Y0, 100.0f);
	EXPECT_GT(Segment.m_Y1, 30.0f);
}

TEST(QmFpsCurve, RenderMaskBreaksCurveAndUsesTransparentBackground)
{
	const float Invalid = std::numeric_limits<float>::quiet_NaN();
	std::array<SSample, 61> aSamples;
	for(int Second = 0; Second <= 60; ++Second)
		aSamples[Second] = {static_cast<double>(Second), Second >= 26 && Second <= 34 ? Invalid : 90.0f};

	std::vector<uint8_t> vPixels(static_cast<size_t>(WIDTH) * HEIGHT * 4);
	RenderMask(vPixels.data(), aSamples.data(), aSamples.size(), 0.0, SCanvas{});

	// 空档中段（x=300）没有任何连线或填充，蒙版保持透明。
	const auto GapPixel = PixelAt(vPixels, 300, 40);
	EXPECT_EQ(GapPixel[0], 255);
	EXPECT_EQ(GapPixel[1], 255);
	EXPECT_EQ(GapPixel[2], 255);
	EXPECT_EQ(GapPixel[3], 0);

	// 曲线下方（x=200，y=60）使用逐行面积透明度。
	const auto FilledPixel = PixelAt(vPixels, 200, 60);
	EXPECT_EQ(FilledPixel[0], 255);
	EXPECT_EQ(FilledPixel[1], 255);
	EXPECT_EQ(FilledPixel[2], 255);
	EXPECT_EQ(FilledPixel[3], static_cast<uint8_t>(std::lround(AreaRowAlpha(60) * 255.0f)));
}

TEST(QmFpsCurve, CompactPanelCanvasKeepsAspectAndNonZeroCurve)
{
	const SCanvas Canvas{720, 96, 4.5f, BASE_ALPHA};
	const std::vector<SSample> vSamples = {
		{0.0, 500.0f},
		{30.0, 800.0f},
		{60.0, 600.0f},
	};
	std::vector<uint8_t> vPixels(static_cast<size_t>(Canvas.m_Width) * Canvas.m_Height * 4);
	RenderMask(vPixels.data(), vSamples.data(), vSamples.size(), 0.0, Canvas);

	int OpaquePixels = 0;
	for(size_t i = 3; i < vPixels.size(); i += 4)
	{
		if(vPixels[i] > 0)
			++OpaquePixels;
	}
	EXPECT_GT(OpaquePixels, 0);
	const auto TopLeft = PixelAt(vPixels, 0, 0);
	EXPECT_EQ(TopLeft[3], 0);
}
