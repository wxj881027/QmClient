#include <game/client/QmUi/QmDitherBanding.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>

namespace
{
	// 4K（3840x2160）单列采样，考察 winter_night 菜单视角下可见的暗部天空渐变切片。
	constexpr int ScreenWidth = 3840;
	constexpr int ScreenHeight = 2160;
	constexpr int SampleColumn = ScreenWidth / 4;

	// winter_night 天空渐变顶点色：上 (2,20,31) -> 下 (8,76,118)。
	constexpr float GradientStart[3] = {2.0f / 255.0f, 20.0f / 255.0f, 31.0f / 255.0f};
	constexpr float GradientEnd[3] = {8.0f / 255.0f, 76.0f / 255.0f, 118.0f / 255.0f};
	// 菜单相机 zoom 0.7 下屏幕只露出整条渐变的约 5%。
	constexpr float SliceBegin = 0.20f;
	constexpr float SliceEnd = 0.25f;

	struct SSimulatedColumn
	{
		std::array<std::array<uint8_t, ScreenHeight>, 3> m_aChannels{};
		std::array<std::array<float, ScreenHeight>, 3> m_aTheory{};
	};

	float GradientChannel(int Channel, int Row)
	{
		const float RowT = static_cast<float>(Row) / static_cast<float>(ScreenHeight - 1);
		const float T = SliceBegin + (SliceEnd - SliceBegin) * RowT;
		return GradientStart[Channel] + (GradientEnd[Channel] - GradientStart[Channel]) * T;
	}

	SSimulatedColumn Simulate(bool DitherEnabled)
	{
		SSimulatedColumn Column;
		const float PixelX = static_cast<float>(SampleColumn) + 0.5f;
		for(int Row = 0; Row < ScreenHeight; ++Row)
		{
			const float PixelY = static_cast<float>(Row) + 0.5f;
			const float Dither = qm_dither::Offset(PixelX, PixelY, DitherEnabled);
			for(int Channel = 0; Channel < 3; ++Channel)
			{
				const float Theory = GradientChannel(Channel, Row);
				Column.m_aTheory[Channel][Row] = Theory;
				Column.m_aChannels[Channel][Row] = qm_dither::QuantizeUnorm8(std::clamp(Theory + Dither, 0.0f, 1.0f));
			}
		}
		return Column;
	}

	int MaxRunLength(const std::array<uint8_t, ScreenHeight> &Channel)
	{
		int Best = 1;
		int Run = 1;
		for(int Row = 1; Row < ScreenHeight; ++Row)
		{
			Run = Channel[Row] == Channel[Row - 1] ? Run + 1 : 1;
			Best = std::max(Best, Run);
		}
		return Best;
	}

	// 32 行滑动平均与理论浮点渐变直线的最大误差，单位为 8-bit 的 1 LSB。
	float MaxSlidingMeanError(const std::array<uint8_t, ScreenHeight> &Quantized, const std::array<float, ScreenHeight> &Theory)
	{
		constexpr int Window = 32;
		double QuantizedSum = 0.0;
		double TheorySum = 0.0;
		double MaxError = 0.0;
		for(int Row = 0; Row < ScreenHeight; ++Row)
		{
			QuantizedSum += static_cast<double>(Quantized[Row]);
			TheorySum += static_cast<double>(Theory[Row]) * 255.0;
			if(Row >= Window)
			{
				QuantizedSum -= static_cast<double>(Quantized[Row - Window]);
				TheorySum -= static_cast<double>(Theory[Row - Window]) * 255.0;
			}
			if(Row >= Window - 1)
				MaxError = std::max(MaxError, std::abs((QuantizedSum - TheorySum) / static_cast<double>(Window)));
		}
		return static_cast<float>(MaxError);
	}

}

TEST(QmDitherBanding, IgnShrinksSingleColumnMaxRunLengthOnDarkGradient)
{
	const SSimulatedColumn Off = Simulate(false);
	const SSimulatedColumn On = Simulate(true);

	const int OffGreen = MaxRunLength(Off.m_aChannels[1]);
	const int OffBlue = MaxRunLength(Off.m_aChannels[2]);
	const int OnGreen = MaxRunLength(On.m_aChannels[1]);
	const int OnBlue = MaxRunLength(On.m_aChannels[2]);
	std::printf("[dither] max run-length (rows) G: off=%d on=%d; B: off=%d on=%d\n", OffGreen, OnGreen, OffBlue, OnBlue);

	// 未开启抖动：暗部渐变只有数级台阶，单列连续等值段长达数百像素。
	EXPECT_GE(OffGreen, 100);
	EXPECT_GE(OffBlue, 100);
	// 开启 IGN 抖动后大幅缩短（尾部渐变段仍受四舍五入概率趋零限制，不能降到纯随机噪声以下）。
	EXPECT_LE(OnGreen * 4, OffGreen);
	EXPECT_LE(OnBlue * 4, OffBlue);
}

TEST(QmDitherBanding, SlidingMeanTracksTheoreticalFloatGradientWithinQuarterLsb)
{
	const SSimulatedColumn Off = Simulate(false);
	const SSimulatedColumn On = Simulate(true);

	const float OffGreen = MaxSlidingMeanError(Off.m_aChannels[1], Off.m_aTheory[1]);
	const float OnGreen = MaxSlidingMeanError(On.m_aChannels[1], On.m_aTheory[1]);
	const float OffBlue = MaxSlidingMeanError(Off.m_aChannels[2], Off.m_aTheory[2]);
	const float OnBlue = MaxSlidingMeanError(On.m_aChannels[2], On.m_aTheory[2]);
	std::printf("[dither] max 32-row sliding mean error (LSB) G: off=%.4f on=%.4f; B: off=%.4f on=%.4f\n", OffGreen, OnGreen, OffBlue, OnBlue);

	EXPECT_LT(OnGreen, 0.25f);
	EXPECT_LT(OnBlue, 0.25f);
	EXPECT_LT(OnGreen, OffGreen);
	EXPECT_LT(OnBlue, OffBlue);
}

TEST(QmDitherBanding, ExactIntegerColorsQuantizeWithoutNoise)
{
	// 落在 8-bit 整数色上的纯色（如 20/255）叠加 (-0.495,+0.495) LSB 抖动并四舍五入回 8-bit 后必须保持原值。
	for(const int Exact : {0, 1, 20, 127, 254, 255})
	{
		const float Base = static_cast<float>(Exact) / 255.0f;
		for(int Y = 0; Y < 64; ++Y)
		{
			for(int X = 0; X < 64; ++X)
			{
				const float Dither = qm_dither::Offset(static_cast<float>(X) + 0.5f, static_cast<float>(Y) + 0.5f, true);
				const uint8_t Quantized = qm_dither::QuantizeUnorm8(std::clamp(Base + Dither, 0.0f, 1.0f));
				ASSERT_EQ(Quantized, Exact) << "x=" << X << " y=" << Y << " exact=" << Exact;
			}
		}
	}
}

TEST(QmDitherBanding, BlurCompositeDitherSkipsNoiseMode)
{
	EXPECT_TRUE(qm_dither::BlurCompositeDitherEnabled(true, static_cast<int>(IGraphics::EBlurMode::DUAL)));
	EXPECT_TRUE(qm_dither::BlurCompositeDitherEnabled(true, static_cast<int>(IGraphics::EBlurMode::GAUSSIAN)));
	EXPECT_FALSE(qm_dither::BlurCompositeDitherEnabled(false, static_cast<int>(IGraphics::EBlurMode::DUAL)));
	EXPECT_FALSE(qm_dither::BlurCompositeDitherEnabled(true, static_cast<int>(IGraphics::EBlurMode::NOISE)));
}

TEST(QmDitherBanding, QuadDitherChangesOutputOnlyForUntexturedQuads)
{
	const ColorRGBA Base{0.5f, 0.5f, 0.5f, 0.8f};
	float PixelX = 0.5f;
	float PixelY = 0.5f;
	for(; PixelX < 64.0f && qm_dither::Offset(PixelX, PixelY, true) == 0.0f; PixelX += 1.0f)
	{
	}
	ASSERT_NE(qm_dither::Offset(PixelX, PixelY, true), 0.0f);

	EXPECT_EQ(qm_dither::QuadDitherBand(true, false), 1.0f);
	EXPECT_EQ(qm_dither::QuadDitherBand(true, true), 0.0f);
	EXPECT_EQ(qm_dither::QuadDitherBand(false, false), 0.0f);

	const ColorRGBA Off = qm_dither::ApplyQuadDither(Base, PixelX, PixelY, false, false);
	EXPECT_FLOAT_EQ(Off.r, Base.r);
	EXPECT_FLOAT_EQ(Off.a, Base.a);
	const ColorRGBA On = qm_dither::ApplyQuadDither(Base, PixelX, PixelY, true, false);
	EXPECT_NE(On.r, Base.r);
	EXPECT_FLOAT_EQ(On.a, Base.a);
	// 带贴图 Quad 的输出与关闭抖动时完全一致。
	const ColorRGBA Textured = qm_dither::ApplyQuadDither(Base, PixelX, PixelY, true, true);
	EXPECT_FLOAT_EQ(Textured.r, Base.r);
	EXPECT_FLOAT_EQ(Textured.g, Base.g);
	EXPECT_FLOAT_EQ(Textured.b, Base.b);
	EXPECT_FLOAT_EQ(Textured.a, Base.a);
}

TEST(QmDitherBanding, BlurDitherOnlyAppliesToFinalCompositePass)
{
	const int Dual = static_cast<int>(IGraphics::EBlurMode::DUAL);
	const int Gaussian = static_cast<int>(IGraphics::EBlurMode::GAUSSIAN);
	const int Noise = static_cast<int>(IGraphics::EBlurMode::NOISE);
	EXPECT_FALSE(qm_dither::BlurPassDitherEnabled(false, true, Dual));
	EXPECT_FALSE(qm_dither::BlurPassDitherEnabled(false, true, Gaussian));
	EXPECT_FALSE(qm_dither::BlurPassDitherEnabled(false, true, Noise));
	EXPECT_TRUE(qm_dither::BlurPassDitherEnabled(true, true, Dual));
	EXPECT_TRUE(qm_dither::BlurPassDitherEnabled(true, true, Gaussian));
	EXPECT_FALSE(qm_dither::BlurPassDitherEnabled(true, true, Noise));
	EXPECT_FALSE(qm_dither::BlurPassDitherEnabled(true, false, Dual));
}
