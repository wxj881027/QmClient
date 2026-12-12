#include <engine/client/graphics_threaded.h>

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <limits>

TEST(GraphicsRenderTargetGaussianBlur, KernelIsNormalizedAndMonotonic)
{
	IGraphics::SGaussianBlurParams Params;
	Params.m_Radius = 4;
	Params.m_Sigma = 2.0f;
	std::array<float, IGraphics::GAUSSIAN_BLUR_MAX_RADIUS + 1> aWeights{};
	ASSERT_TRUE(IGraphics::CalculateGaussianBlurKernel(Params, aWeights));

	float Sum = aWeights[0];
	for(int Offset = 1; Offset <= Params.m_Radius; ++Offset)
	{
		EXPECT_GT(aWeights[Offset], 0.0f);
		EXPECT_LT(aWeights[Offset], aWeights[Offset - 1]);
		Sum += 2.0f * aWeights[Offset];
	}
	EXPECT_NEAR(Sum, 1.0f, 0.00001f);
	EXPECT_NEAR(aWeights[1] / aWeights[0], std::exp(-1.0f / (2.0f * Params.m_Sigma * Params.m_Sigma)), 0.00001f);
	for(int Offset = Params.m_Radius + 1; Offset <= IGraphics::GAUSSIAN_BLUR_MAX_RADIUS; ++Offset)
		EXPECT_FLOAT_EQ(aWeights[Offset], 0.0f);
}

TEST(GraphicsRenderTargetGaussianBlur, KernelRejectsInvalidParameters)
{
	std::array<float, IGraphics::GAUSSIAN_BLUR_MAX_RADIUS + 1> aWeights{};
	IGraphics::SGaussianBlurParams Params;

	Params.m_Radius = 0;
	EXPECT_FALSE(IGraphics::CalculateGaussianBlurKernel(Params, aWeights));
	Params.m_Radius = IGraphics::GAUSSIAN_BLUR_MAX_RADIUS + 1;
	EXPECT_FALSE(IGraphics::CalculateGaussianBlurKernel(Params, aWeights));
	Params.m_Radius = 4;
	Params.m_Sigma = 0.0f;
	EXPECT_FALSE(IGraphics::CalculateGaussianBlurKernel(Params, aWeights));
	Params.m_Sigma = std::numeric_limits<float>::infinity();
	EXPECT_FALSE(IGraphics::CalculateGaussianBlurKernel(Params, aWeights));
	Params.m_Sigma = std::numeric_limits<float>::quiet_NaN();
	EXPECT_FALSE(IGraphics::CalculateGaussianBlurKernel(Params, aWeights));
}

TEST(GraphicsRenderTargetGaussianBlur, BlurModePyramidPolicyCoversDualAndNoise)
{
	using EBlurMode = IGraphics::EBlurMode;
	EXPECT_FALSE(IGraphics::UsesDualKawasePyramid(EBlurMode::GAUSSIAN));
	EXPECT_FALSE(IGraphics::UsesDualKawasePyramid(EBlurMode::KAWASE));
	EXPECT_TRUE(IGraphics::UsesDualKawasePyramid(EBlurMode::DUAL));
	EXPECT_TRUE(IGraphics::UsesDualKawasePyramid(EBlurMode::NOISE));
	EXPECT_EQ(IGraphics::BLUR_MODE_COUNT, 4);
}

TEST(GraphicsRenderTargetGaussianBlur, HalfResolutionKawasePreservesScreenSpaceSpread)
{
	// 半纹素处的线性采样对相邻两点等权。各次对称采样的单轴方差可以相加。
	float Variance = 0.0f;
	for(const int Offset : IGraphics::KAWASE_OFFSETS)
	{
		const float NearPixels = 2.0f * Offset;
		const float FarPixels = 2.0f * (Offset + 1);
		Variance += (NearPixels * NearPixels + FarPixels * FarPixels) * 0.5f;
	}
	EXPECT_FLOAT_EQ(std::sqrt(Variance), 12.0f);
}

TEST(GraphicsRenderTargetGaussianBlur, DualKawasePyramidHalvesEachLevel)
{
	EXPECT_EQ(IGraphics::DualKawasePyramidDimension(1920, 0), 960);
	EXPECT_EQ(IGraphics::DualKawasePyramidDimension(1920, 1), 480);
	EXPECT_EQ(IGraphics::DualKawasePyramidDimension(1920, 2), 240);
	EXPECT_EQ(IGraphics::DualKawasePyramidDimension(721, 0), 361);
	EXPECT_EQ(IGraphics::DualKawasePyramidDimension(721, 1), 181);
	EXPECT_EQ(IGraphics::DualKawasePyramidDimension(721, 2), 91);
	EXPECT_EQ(IGraphics::DualKawasePyramidDimension(0, 0), 0);
	EXPECT_EQ(IGraphics::DualKawasePyramidDimension(1920, -1), 0);
}

TEST(GraphicsRenderTargetGaussianBlur, DualKawasePyramidRoundsMaximumDimensionWithoutOverflow)
{
	constexpr int MaxDimension = std::numeric_limits<int>::max();
	constexpr int HalfDimension = IGraphics::DualKawasePyramidDimension(MaxDimension, 0);
	EXPECT_EQ(HalfDimension, MaxDimension / 2 + 1);
}

TEST(GraphicsRenderTargetGaussianBlur, DualKawasePyramidStaysAtOnePixelForDeeperLevels)
{
	constexpr int Dimension = IGraphics::DualKawasePyramidDimension(1920, std::numeric_limits<int>::max());
	EXPECT_EQ(Dimension, 1);
}

TEST(GraphicsRenderTarget, ReadbackHandleStartsInvalid)
{
	IGraphics::CRenderTargetReadbackHandle Handle;
	EXPECT_FALSE(Handle.IsValid());
	EXPECT_EQ(Handle.Id(), -1);
	EXPECT_EQ(Handle.Generation(), 0u);
}

TEST(GraphicsRenderTarget, CommandConstructorsSelectTheirDispatcherOpcodes)
{
	// opcode 是后端分派入口，验证生产构造函数，避免测试自行赋值后再读取。
	EXPECT_EQ(CCommandBuffer::SCommand_RenderTarget_Create().m_Cmd, CCommandBuffer::CMD_RENDER_TARGET_CREATE);
	EXPECT_EQ(CCommandBuffer::SCommand_RenderTarget_Draw().m_Cmd, CCommandBuffer::CMD_RENDER_TARGET_DRAW);
	EXPECT_EQ(CCommandBuffer::SCommand_RenderTarget_CaptureBackbuffer().m_Cmd, CCommandBuffer::CMD_RENDER_TARGET_CAPTURE_BACKBUFFER);
	EXPECT_EQ(CCommandBuffer::SCommand_RenderTarget_Readback().m_Cmd, CCommandBuffer::CMD_RENDER_TARGET_READBACK);
	EXPECT_EQ(CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass().m_Cmd, CCommandBuffer::CMD_RENDER_TARGET_GAUSSIAN_BLUR_PASS);
}

TEST(GraphicsRenderTarget, OpenGlPreviewSamplesTheTopAtVOne)
{
	for(const auto Backend : {BACKEND_TYPE_OPENGL, BACKEND_TYPE_OPENGL_ES})
	{
		SCOPED_TRACE(Backend);
		IGraphics::SRenderTargetDrawParams Params;
		Params.SetNativeTextureCoordinates(Backend);
		EXPECT_FLOAT_EQ(Params.m_U0, 0.0f);
		EXPECT_FLOAT_EQ(Params.m_U1, 1.0f);
		EXPECT_FLOAT_EQ(Params.m_V0, 1.0f);
		EXPECT_FLOAT_EQ(Params.m_V1, 0.0f);
	}
}

TEST(GraphicsRenderTarget, VulkanAndMetalPreviewSampleTheTopAtVZero)
{
	for(const auto Backend : {BACKEND_TYPE_VULKAN, BACKEND_TYPE_METAL})
	{
		SCOPED_TRACE(Backend);
		IGraphics::SRenderTargetDrawParams Params;
		Params.SetNativeTextureCoordinates(Backend);
		EXPECT_FLOAT_EQ(Params.m_U0, 0.0f);
		EXPECT_FLOAT_EQ(Params.m_U1, 1.0f);
		EXPECT_FLOAT_EQ(Params.m_V0, 0.0f);
		EXPECT_FLOAT_EQ(Params.m_V1, 1.0f);
	}
}

TEST(GraphicsRenderTarget, NativeCoordinatesPreserveCustomRangeAndOnlyFlipV)
{
	IGraphics::SRenderTargetDrawParams TopLeft;
	TopLeft.SetTextureCoordinates(0.2f, 0.1f, 0.8f, 0.4f);
	TopLeft.SetNativeTextureCoordinates(BACKEND_TYPE_VULKAN);
	EXPECT_FLOAT_EQ(TopLeft.m_U0, 0.2f);
	EXPECT_FLOAT_EQ(TopLeft.m_U1, 0.8f);
	EXPECT_FLOAT_EQ(TopLeft.m_V0, 0.1f);
	EXPECT_FLOAT_EQ(TopLeft.m_V1, 0.4f);

	IGraphics::SRenderTargetDrawParams BottomLeft;
	BottomLeft.SetTextureCoordinates(0.2f, 0.1f, 0.8f, 0.4f);
	BottomLeft.SetNativeTextureCoordinates(BACKEND_TYPE_OPENGL);
	EXPECT_FLOAT_EQ(BottomLeft.m_U0, 0.2f);
	EXPECT_FLOAT_EQ(BottomLeft.m_U1, 0.8f);
	EXPECT_FLOAT_EQ(BottomLeft.m_V0, 0.6f);
	EXPECT_FLOAT_EQ(BottomLeft.m_V1, 0.9f);
	// 同一组参数重复请求原生方向必须幂等；切回左上原点后端也要从原始裁切重新派生。
	BottomLeft.SetNativeTextureCoordinates(BACKEND_TYPE_OPENGL);
	EXPECT_FLOAT_EQ(BottomLeft.m_V0, 0.6f);
	EXPECT_FLOAT_EQ(BottomLeft.m_V1, 0.9f);
	BottomLeft.SetNativeTextureCoordinates(BACKEND_TYPE_VULKAN);
	EXPECT_FLOAT_EQ(BottomLeft.m_V0, 0.1f);
	EXPECT_FLOAT_EQ(BottomLeft.m_V1, 0.4f);
}
