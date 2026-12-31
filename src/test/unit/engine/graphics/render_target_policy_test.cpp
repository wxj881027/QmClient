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

TEST(GraphicsRenderTargetGaussianBlur, DualKawasePyramidUsesHalfAndQuarterResolution)
{
	EXPECT_EQ(IGraphics::DualKawasePyramidDimension(1920, 0), 960);
	EXPECT_EQ(IGraphics::DualKawasePyramidDimension(1920, 1), 480);
	EXPECT_EQ(IGraphics::DualKawasePyramidDimension(721, 0), 361);
	EXPECT_EQ(IGraphics::DualKawasePyramidDimension(721, 1), 181);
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

TEST(BackdropScissors, PaddedUnionCoversEachRequestedPixelExactlyOnce)
{
	SBackdropRegions Regions;
	ASSERT_TRUE(Regions.Add({0.0f, 0.0f, 0.24f, 0.17f}));
	ASSERT_TRUE(Regions.Add({0.06f, 0.18f, 0.50f, 0.51f}));
	ASSERT_TRUE(Regions.Add({0.51f, 0.25f, 0.73f, 0.73f}));
	ASSERT_TRUE(Regions.Add({0.74f, 0.50f, 1.0f, 1.0f}));
	ASSERT_EQ(Regions.m_Count, 4);
	const ivec2 Size(101, 75);
	const SBackdropScissors Result(Regions, Size);
	for(int Y = 0; Y < Size.y; ++Y)
		for(int X = 0; X < Size.x; ++X)
		{
			const auto Covers = [X, Y](const auto &Rect) { return X >= Rect.m_X0 && X < Rect.m_X1 && Y >= Rect.m_Y0 && Y < Rect.m_Y1; };
			bool Needed = false;
			for(int i = 0; i < Regions.m_Count; ++i)
				Needed |= Covers(Regions.m_aRects[i].Scissor(Size.x, Size.y));
			int Writes = 0;
			for(int i = 0; i < Result.m_Count; ++i)
				Writes += Covers(Result.m_aRects[i]);
			ASSERT_EQ(Writes, static_cast<int>(Needed)) << X << ", " << Y;
		}
}

TEST(BackdropScissors, CrossingStripsNeverFillTheEmptyCorners)
{
	SBackdropRegions Regions;
	ASSERT_TRUE(Regions.Add({0.f, 0.4375f, 1.f, 0.5625f}));
	ASSERT_TRUE(Regions.Add({0.4375f, 0.f, 0.5625f, 1.f}));
	ASSERT_EQ(Regions.m_Count, 2);
	const SBackdropScissors Result(Regions, ivec2(128, 128));
	ASSERT_EQ(Result.m_Count, 3);
	int Pixels = 0;
	for(int i = 0; i < Result.m_Count; ++i)
	{
		const auto &Rect = Result.m_aRects[i];
		Pixels += (Rect.m_X1 - Rect.m_X0) * (Rect.m_Y1 - Rect.m_Y0);
	}
	// 两条各宽 16 的色带，两侧各保留一个纹素。交叉处 18x18 只处理一次。
	EXPECT_EQ(Pixels, 2 * 18 * 128 - 18 * 18);
}

TEST(BackdropScissors, DenseCrossingsKeepEveryPixelDisjointBeyondSixteenPieces)
{
	constexpr int Side = 128;
	SBackdropRegions Regions;
	for(int i = 0; i < 4; ++i)
	{
		const float Start = (16.f + i * 32.f) / Side;
		const float End = Start + 4.f / Side;
		ASSERT_TRUE(Regions.Add({0.f, Start, 1.f, End}));
		ASSERT_TRUE(Regions.Add({Start, 0.f, End, 1.f}));
	}
	ASSERT_EQ(Regions.m_Count, 8);
	const SBackdropScissors Result(Regions, ivec2(Side, Side));
	ASSERT_GT(Result.m_Count, 16);
	ASSERT_LE(Result.m_Count, SBackdropScissors::MAX_RECTS);
	std::array<unsigned char, Side * Side> aWrites{};
	for(int i = 0; i < Result.m_Count; ++i)
	{
		const auto &Rect = Result.m_aRects[i];
		ASSERT_GE(Rect.m_X0, 0);
		ASSERT_GE(Rect.m_Y0, 0);
		ASSERT_LE(Rect.m_X1, Side);
		ASSERT_LE(Rect.m_Y1, Side);
		for(int Y = Rect.m_Y0; Y < Rect.m_Y1; ++Y)
			for(int X = Rect.m_X0; X < Rect.m_X1; ++X)
				++aWrites[Y * Side + X];
	}
	const auto InStrip = [](int Pixel) { return Pixel % 32 >= 15 && Pixel % 32 < 21; };
	for(int Y = 0; Y < Side; ++Y)
		for(int X = 0; X < Side; ++X)
			ASSERT_EQ(aWrites[Y * Side + X], static_cast<int>(InStrip(X) || InStrip(Y))) << X << ", " << Y;
}

TEST(BackdropScissors, AlmostCoincidentPanelsStillCollapseToOneDraw)
{
	SBackdropRegions Regions;
	ASSERT_TRUE(Regions.Add({0.125f, 0.125f, 0.75f, 0.75f}));
	ASSERT_TRUE(Regions.Add({0.15625f, 0.15625f, 0.78125f, 0.78125f}));
	ASSERT_EQ(Regions.m_Count, 1);
	const SBackdropScissors Result(Regions, ivec2(128, 128));
	ASSERT_EQ(Result.m_Count, 1);
	EXPECT_EQ(Result.m_aRects[0].m_X0, 15);
	EXPECT_EQ(Result.m_aRects[0].m_Y0, 15);
	EXPECT_EQ(Result.m_aRects[0].m_X1, 101);
	EXPECT_EQ(Result.m_aRects[0].m_Y1, 101);
}

TEST(BackdropCapture, FractionalRatioKeepsAlignedPixelCentersEvenWhenOnlyOneAxisCanBeClipped)
{
	SBackdropRegions Panel;
	ASSERT_TRUE(Panel.Add({0.125f, 0.25f, 0.25f, 0.50f}));
	const SBackdropCapture Plan(Panel, ivec2(1920, 1081), ivec2(1280, 541));
	ASSERT_EQ(Plan.m_Target.m_Count, 1);
	const auto &To = Plan.m_Target.m_aRects[0];
	EXPECT_EQ(To.m_X0, 158);
	EXPECT_EQ(To.m_X1, 322);
	EXPECT_EQ(To.m_Y0, 0);
	EXPECT_EQ(To.m_Y1, 541);
	const auto From = Plan.SourceRect(0);
	EXPECT_EQ(From.m_X0, 237);
	EXPECT_EQ(From.m_X1, 483);
	EXPECT_EQ(From.m_Y0, 0);
	EXPECT_EQ(From.m_Y1, 1081);
}

TEST(BackdropCapture, InactiveSourceOrDestinationProducesNoCopy)
{
	SBackdropRegions Regions;
	ASSERT_TRUE(Regions.Add({0.125f, 0.25f, 0.25f, 0.50f}));
	const ivec2 Size(640, 360);
	EXPECT_EQ(SBackdropCapture(Regions, ivec2(0, 360), Size).m_Target.m_Count, 0);
	EXPECT_EQ(SBackdropCapture(Regions, Size, ivec2(640, 0)).m_Target.m_Count, 0);
}

TEST(BackdropCapture, FullAndUpscaledSourcesNeverLoseBoundaryTexels)
{
	SBackdropRegions Regions;
	const ivec2 Source(640, 360);
	const ivec2 Target(1280, 720);
	for(int Pass = 0; Pass < 2; ++Pass)
	{
		if(Pass)
			ASSERT_TRUE(Regions.Add({0.125f, 0.25f, 0.25f, 0.50f}));
		const SBackdropCapture Plan(Regions, Source, Target);
		ASSERT_EQ(Plan.m_Target.m_Count, 1);
		const auto From = Plan.SourceRect(0);
		EXPECT_EQ(From.m_X0, 0);
		EXPECT_EQ(From.m_Y0, 0);
		EXPECT_EQ(From.m_X1, Source.x);
		EXPECT_EQ(From.m_Y1, Source.y);
		EXPECT_EQ(Plan.m_Target.m_aRects[0].m_X1, Target.x);
		EXPECT_EQ(Plan.m_Target.m_aRects[0].m_Y1, Target.y);
	}
}

TEST(GraphicsRenderTarget, OnlyAnImmediatelyAvailableAttachmentExtendsTheCurrentOffscreenChain)
{
	CCommandBuffer::SCommand_RenderTarget_End End;
	CCommandBuffer::SCommand_RenderTarget_Begin Begin;
	CCommandBuffer::SCommand_RenderTarget_Destroy Release;
	const std::array<int, 2> aTargets{0, 7};
	const auto Continues = [&] {
		return CCommandBuffer::ContinuesOffscreen(End, aTargets, [](int Target) { return Target != 0; });
	};
	EXPECT_FALSE(Continues());
	End.m_pNext = &Begin;
	EXPECT_FALSE(Continues());
	Begin.m_TargetId = 0;
	EXPECT_FALSE(Continues());
	Begin.m_TargetId = 2;
	EXPECT_FALSE(Continues());
	Begin.m_TargetId = 1;
	EXPECT_TRUE(Continues());
	End.m_pNext = &Release;
	Release.m_pNext = &Begin;
	EXPECT_FALSE(Continues());
}
