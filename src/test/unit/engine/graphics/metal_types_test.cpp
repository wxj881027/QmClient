#include <engine/client/backend/metal/metal_types.h>
#include <engine/gfx/frame_stream.h>

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <limits>
#include <vector>

TEST(MetalTypes, QuadPacketsKeepOnlyReferencedInstances)
{
	EXPECT_EQ(MetalQuadPacketBytes(0, false), 0u);
	EXPECT_EQ(MetalQuadPacketBytes(0, true), 0u);
	EXPECT_EQ(MetalQuadPacketBytes(1, false), 112u);
	EXPECT_EQ(MetalQuadPacketBytes(257, true), 112u);
	EXPECT_EQ(MetalQuadPacketBytes(257, false), 80u + 257u * 32u);
	EXPECT_EQ(MetalQuadPacketBytes(std::numeric_limits<size_t>::max(), false), 0u);
}

TEST(MetalTypes, SpritePacketsGrowWithActualPoseAndColorCount)
{
	EXPECT_EQ(MetalSpritePacketBytes(0, true), 0u);
	EXPECT_EQ(MetalSpritePacketBytes(1, false), 112u);
	EXPECT_EQ(MetalSpritePacketBytes(1, true), 128u);
	EXPECT_EQ(MetalSpritePacketBytes(257, false), 96u + 257u * 16u);
	EXPECT_EQ(MetalSpritePacketBytes(257, true), 96u + 257u * 32u);
	EXPECT_EQ(MetalSpritePacketBytes(std::numeric_limits<uint32_t>::max(), true), 0u);
	EXPECT_EQ(MetalSpritePacketBytes(std::numeric_limits<size_t>::max(), false), 0u);
}

TEST(MetalTypes, FilterPlaneKeepsTheSameTexelRowsAcrossPasses)
{
	const auto &Plane = gs_MetalFilterPlane;
	const auto &Mvp = Plane.m_Uniforms.m_MVP.m_v;
	const float aExpectedUv[][2] = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
	for(size_t i = 0; i < Plane.m_aVertices.size(); ++i)
	{
		const auto &V = Plane.m_aVertices[i];
		const float X = Mvp[0] * V.m_X + Mvp[4] * V.m_Y + Mvp[12];
		const float Y = Mvp[1] * V.m_X + Mvp[5] * V.m_Y + Mvp[13];
		EXPECT_EQ((X + 1.f) * 0.5f, V.m_U);
		EXPECT_EQ((1.f - Y) * 0.5f, V.m_V);
		EXPECT_EQ(V.m_U, aExpectedUv[i][0]);
		EXPECT_EQ(V.m_V, aExpectedUv[i][1]);
		EXPECT_EQ(V.m_Color, 0xffffffffu);
		EXPECT_EQ(Plane.m_Uniforms.m_Color.m_v[i], 1.f);
	}
	EXPECT_EQ(Mvp[15], 1.f);
	EXPECT_EQ(offsetof(SMetalFilterPlane, m_Uniforms) % 256, 0u);
}

TEST(MetalTypes, FilterPassPreservesTheLastTwoTapsAlongsideThePassNumber)
{
	const std::array<float, 11> Weights = {1.f, 0.9f, 0.8f, 0.7f, 0.6f, 0.5f, 0.4f, 0.3f, 0.2f, 0.1f, 0.01f};
	const auto Data = MetalFilterUniforms(0.f, 1.f / 1081.f, 10, 0, 1, Weights);
	EXPECT_EQ(Data.m_TexelOffsetRadius.m_v[0], 0.f);
	EXPECT_EQ(Data.m_TexelOffsetRadius.m_v[1], 1.f / 1081.f);
	EXPECT_EQ(Data.m_TexelOffsetRadius.m_v[2], 10.f);
	EXPECT_EQ(Data.m_TexelOffsetRadius.m_v[3], 0.f);
	EXPECT_EQ(Data.m_Weights0.m_v[0], 1.f);
	EXPECT_EQ(Data.m_Weights0.m_v[3], 0.7f);
	EXPECT_EQ(Data.m_Weights1.m_v[0], 0.6f);
	EXPECT_EQ(Data.m_Weights1.m_v[3], 0.3f);
	EXPECT_EQ(Data.m_Weights2.m_v[0], 0.2f);
	EXPECT_EQ(Data.m_Weights2.m_v[1], 0.1f);
	EXPECT_EQ(Data.m_Weights2.m_v[2], 0.01f);
	EXPECT_EQ(Data.m_Weights2.m_v[3], 1.f);
}

TEST(MetalTypes, StreamLayoutReservesOneContiguousDrawWithOptionalFragmentData)
{
	SMetalStreamLayout Layout{};
	ASSERT_TRUE(MetalStreamLayout(80, 0, Layout));
	EXPECT_EQ(Layout.m_Uniform, 256u);
	EXPECT_EQ(Layout.m_Bytes, 256 + sizeof(SMetalUniforms));
	ASSERT_TRUE(MetalStreamLayout(512, 33, Layout));
	EXPECT_EQ(Layout.m_Uniform, 512u);
	EXPECT_EQ(Layout.m_Params, 768u);
	EXPECT_EQ(Layout.m_Bytes, 801u);
	ASSERT_TRUE(MetalStreamLayout(4194305, 64, Layout));
	EXPECT_EQ(Layout.m_Bytes, 4194304u + 512 + 64);
	EXPECT_FALSE(MetalStreamLayout(std::numeric_limits<size_t>::max(), 1, Layout));
	EXPECT_FALSE(MetalStreamLayout(4, std::numeric_limits<size_t>::max(), Layout));
	EXPECT_FALSE(MetalStreamLayout(std::numeric_limits<size_t>::max() - 255, 16, Layout));
}

TEST(MetalTypes, UniformsMatchTheMSLBufferLayout)
{
	EXPECT_EQ(alignof(SMetalUniforms), 16U);
	EXPECT_EQ(sizeof(SMetalFloat4x4), 64U);
	EXPECT_EQ(sizeof(SMetalFloat4), 16U);
	EXPECT_EQ(sizeof(SMetalUniforms), 96U);
	EXPECT_EQ(offsetof(SMetalUniforms, m_MVP), 0U);
	EXPECT_EQ(offsetof(SMetalUniforms, m_Color), 64U);
	EXPECT_EQ(offsetof(SMetalUniforms, m_Params), 80U);
	EXPECT_EQ(alignof(SMetalTextUniforms), 16U);
	EXPECT_EQ(sizeof(SMetalTextUniforms), 112U);
	EXPECT_EQ(offsetof(SMetalTextUniforms, m_OutlineColor), 80U);
	EXPECT_EQ(offsetof(SMetalTextUniforms, m_Params), 96U);
	EXPECT_EQ(sizeof(SMetalTileUniforms), 96U);
	EXPECT_EQ(offsetof(SMetalTileUniforms, m_Transform), 80U);
	EXPECT_EQ(sizeof(SMetalQuadUniforms), 80U);
	EXPECT_EQ(offsetof(SMetalQuadUniforms, m_QuadOffset), 64U);
	EXPECT_EQ(offsetof(SMetalQuadUniforms, m_Dither), 68U);
	EXPECT_EQ(sizeof(SMetalQuadInfo), 32U);
	EXPECT_EQ(offsetof(SMetalQuadInfo, m_OffsetsRotation), 16U);
	EXPECT_EQ(sizeof(SMetalQuadContainerUniforms), 96U);
	EXPECT_EQ(offsetof(SMetalQuadContainerUniforms, m_CenterRotation), 64U);
	EXPECT_EQ(offsetof(SMetalQuadContainerUniforms, m_VertexColor), 80U);
	EXPECT_EQ(sizeof(SMetalSpriteMultipleUniforms), 96U);
	EXPECT_EQ(offsetof(SMetalSpriteMultipleUniforms, m_Center), 64U);
	EXPECT_EQ(offsetof(SMetalSpriteMultipleUniforms, m_VertexColor), 80U);
}

TEST(MetalTypes, ComputesRgbaAndTextLayouts)
{
	SMetalTextureLayout Layout;
	ASSERT_TRUE(MetalTextureLayout(3, 5, EMetalTextureFormat::RGBA8, true, Layout));
	EXPECT_EQ(Layout.m_BytesPerPixel, 4U);
	EXPECT_EQ(Layout.m_RowBytes, 12U);
	EXPECT_EQ(Layout.m_DataBytes, 60U);
	EXPECT_EQ(Layout.m_MipLevels, 1U);

	ASSERT_TRUE(MetalTextureLayout(8, 4, EMetalTextureFormat::R8, false, Layout));
	EXPECT_EQ(Layout.m_RowBytes, 8U);
	EXPECT_EQ(Layout.m_DataBytes, 8U * 4U + 4U * 2U + 2U * 1U + 1U * 1U);
	EXPECT_EQ(Layout.m_MipLevels, 4U);

	size_t LayerWidth = 0;
	size_t LayerHeight = 0;
	ASSERT_TRUE(MetalTextureArrayLayout(64, 32, EMetalTextureFormat::RGBA8, true, LayerWidth, LayerHeight, Layout));
	EXPECT_EQ(LayerWidth, 4U);
	EXPECT_EQ(LayerHeight, 2U);
	EXPECT_EQ(Layout.m_DataBytes, 4U * 2U * 4U * METAL_TEXTURE_ARRAY_LAYERS);
}

TEST(MetalTypes, RejectsTextureSizeOverflow)
{
	SMetalTextureLayout Layout;
	EXPECT_FALSE(MetalTextureLayout(std::numeric_limits<size_t>::max(), 2, EMetalTextureFormat::RGBA8, true, Layout));
	EXPECT_EQ(Layout.m_DataBytes, 0U);
	size_t LayerWidth = 0;
	size_t LayerHeight = 0;
	EXPECT_FALSE(MetalTextureArrayLayout(15, 16, EMetalTextureFormat::RGBA8, true, LayerWidth, LayerHeight, Layout));
	EXPECT_EQ(LayerWidth, 0U);
	EXPECT_EQ(LayerHeight, 0U);
}

TEST(MetalTypes, SingleChannelUnmippedTextureAcceptsLargestRepresentableRow)
{
	SMetalTextureLayout Layout;
	const size_t Width = std::numeric_limits<size_t>::max();
	ASSERT_TRUE(MetalTextureLayout(Width, 1, EMetalTextureFormat::R8, true, Layout));
	EXPECT_EQ(Layout.m_RowBytes, Width);
	EXPECT_EQ(Layout.m_DataBytes, Width);
	EXPECT_EQ(Layout.m_MipLevels, 1U);
}

TEST(MetalTypes, MipTotalOverflowClearsPartialLayout)
{
	SMetalTextureLayout Layout{4, 8, 64, 4};
	const size_t Width = std::numeric_limits<size_t>::max() / 2 + 2;
	EXPECT_FALSE(MetalTextureLayout(Width, 1, EMetalTextureFormat::R8, false, Layout));
	EXPECT_EQ(Layout.m_BytesPerPixel, 0U);
	EXPECT_EQ(Layout.m_RowBytes, 0U);
	EXPECT_EQ(Layout.m_DataBytes, 0U);
	EXPECT_EQ(Layout.m_MipLevels, 0U);
}

TEST(MetalBufferUsers, OnlyTheLastMatchingFrameReturnsTheBuffer)
{
	struct SFrame
	{
		uint64_t m_FrameId;
	};
	const std::array<SFrame, 3> aFrames{{{17}, {21}, {12}}};
	auto Users = SMetalBufferUsers::Capture(std::array<uint64_t, 3>{17, 14, 12}, aFrames);
	ASSERT_TRUE(Users);
	EXPECT_FALSE(Users.Retire(1));
	EXPECT_FALSE(Users.Retire(2));
	EXPECT_FALSE(Users.Retire(2));
	EXPECT_TRUE(Users.Retire(0));
	EXPECT_FALSE(Users);
	EXPECT_FALSE(Users.Retire(0));
	EXPECT_FALSE(SMetalBufferUsers::Capture(std::array<uint64_t, 3>{0, 14, 0}, aFrames));
}

TEST(MetalBufferUsers, PartialUpdatesPreserveBothNeighborsAndTheEntireOriginalVersion)
{
	const std::array<uint8_t, 7> aPrevious{1, 2, 3, 4, 5, 6, 7};
	const uint8_t aPatch[] = {8, 9};
	std::array<uint8_t, 7> aNext{};
	MetalWriteSharedBuffer(aNext.data(), aPrevious.data(), aNext.size(), 3, aPatch, sizeof(aPatch));
	EXPECT_EQ(aPrevious, (std::array<uint8_t, 7>{1, 2, 3, 4, 5, 6, 7}));
	EXPECT_EQ(aNext, (std::array<uint8_t, 7>{1, 2, 3, 8, 9, 6, 7}));
	MetalWriteSharedBuffer(aNext.data(), nullptr, aNext.size(), 1, nullptr, 2);
	EXPECT_EQ(aNext, (std::array<uint8_t, 7>{1, 0, 0, 8, 9, 6, 7}));
}

TEST(MetalUpload, AtlasPixelsGoDirectlyToAlignedLayersWithoutOverwritingPadding)
{
	SMetalTextureUpload Upload;
	ASSERT_TRUE(MetalTextureUpload(3, 2, EMetalTextureFormat::R8, true, Upload));
	ASSERT_EQ(Upload.m_SourceBytes, 48u * 32u);
	ASSERT_EQ(Upload.m_SourcePitch, 48u);
	ASSERT_EQ(Upload.m_RowPitch, 256u);
	ASSERT_EQ(Upload.m_LayerBytes, 512u);
	ASSERT_EQ(Upload.m_Bytes, 512u * 256u);
	EXPECT_FALSE(Upload.CanReadAtlas(48));
	std::vector<uint8_t> vSource(Upload.m_SourceBytes), vPage(Upload.m_Bytes + 1, 0x7d);
	for(size_t i = 0; i < vSource.size(); ++i)
		vSource[i] = static_cast<uint8_t>(i % 251);
	Upload.Write(vPage.data(), vSource.data());
	for(size_t Layer = 0; Layer < 256; ++Layer)
		for(size_t Row = 0; Row < 2; ++Row)
		{
			const size_t Source = (Layer / 16 * 2 + Row) * 48 + (Layer % 16) * 3;
			const size_t Destination = Layer * 512 + Row * 256;
			EXPECT_EQ(vPage[Destination], vSource[Source]);
			EXPECT_EQ(vPage[Destination + 2], vSource[Source + 2]);
			EXPECT_EQ(vPage[Destination + 3], 0x7d);
		}
	EXPECT_EQ(vPage.back(), 0x7d);
}

TEST(MetalUpload, AnAlignedAtlasCanServeBothTheImageAndItsLastArrayLayer)
{
	SMetalTextureUpload Image, Array;
	ASSERT_TRUE(MetalTextureUpload(1024, 512, EMetalTextureFormat::RGBA8, false, Image));
	ASSERT_TRUE(MetalTextureUpload(64, 32, EMetalTextureFormat::RGBA8, true, Array));
	ASSERT_TRUE(Array.CanReadAtlas(Image.m_RowPitch));
	EXPECT_FALSE(Image.CanReadAtlas(Image.m_RowPitch));
	EXPECT_FALSE(Array.CanReadAtlas(Image.m_RowPitch + 256));
	EXPECT_EQ(Array.SourceOffset(1), 256u);
	EXPECT_EQ(Array.SourceOffset(16), 32u * 4096u);
	EXPECT_EQ(Array.SourceOffset(255) + 31u * Image.m_RowPitch + Array.m_RowBytes, Image.m_Bytes);
}

TEST(MetalUpload, TightRowsAndInvalidDimensionsHaveNoHiddenStorage)
{
	SMetalTextureUpload Upload;
	ASSERT_TRUE(MetalTextureUpload(64, 2, EMetalTextureFormat::RGBA8, false, Upload));
	EXPECT_EQ(Upload.m_Bytes, 512u);
	std::vector<uint8_t> vSource(512, 0x37), vPage(512, 0);
	Upload.Write(vPage.data(), vSource.data());
	EXPECT_EQ(vSource, vPage);
	EXPECT_FALSE(MetalTextureUpload(0, 16, EMetalTextureFormat::RGBA8, true, Upload));
	EXPECT_EQ(Upload.m_Bytes, 0u);
	EXPECT_FALSE(MetalTextureUpload(std::numeric_limits<size_t>::max(), 1, EMetalTextureFormat::R8, false, Upload));
	EXPECT_FALSE(MetalTextureUpload(1, std::numeric_limits<size_t>::max() / 256, EMetalTextureFormat::R8, true, Upload));
	EXPECT_EQ(Upload.m_Bytes, 0u);
}

TEST(MetalTypes, ArrayTotalOverflowClearsDimensionsAndLayout)
{
	SMetalTextureLayout Layout{4, 8, 64, 4};
	size_t LayerWidth = 123;
	size_t LayerHeight = 456;
	const size_t SourceWidth = std::numeric_limits<size_t>::max() / 16 * 16;
	EXPECT_FALSE(MetalTextureArrayLayout(SourceWidth, 16, EMetalTextureFormat::R8, true, LayerWidth, LayerHeight, Layout));
	EXPECT_EQ(LayerWidth, 0U);
	EXPECT_EQ(LayerHeight, 0U);
	EXPECT_EQ(Layout.m_BytesPerPixel, 0U);
	EXPECT_EQ(Layout.m_RowBytes, 0U);
	EXPECT_EQ(Layout.m_DataBytes, 0U);
	EXPECT_EQ(Layout.m_MipLevels, 0U);
}

TEST(MetalTypes, ValidatesSubregionsWithoutOverflow)
{
	EXPECT_TRUE(MetalValidateSubregion(16, 8, 0, 0, 16, 8));
	EXPECT_TRUE(MetalValidateSubregion(16, 8, 4, 2, 12, 6));
	EXPECT_FALSE(MetalValidateSubregion(16, 8, 5, 0, 12, 8));
	EXPECT_FALSE(MetalValidateSubregion(16, 8, 0, 0, 0, 1));
	EXPECT_FALSE(MetalValidateSubregion(16, 8, std::numeric_limits<size_t>::max(), 0, 1, 1));
}

TEST(MetalTypes, ValidatesBufferLayoutsAndRanges)
{
	SMetalBufferLayout Layout;
	ASSERT_TRUE(MetalBufferLayout(128, false, Layout));
	EXPECT_EQ(Layout.m_DataBytes, 128U);
	EXPECT_FALSE(Layout.m_OneTimeUse);
	ASSERT_TRUE(MetalBufferLayout(64, true, Layout));
	EXPECT_TRUE(Layout.m_OneTimeUse);
	EXPECT_FALSE(MetalBufferLayout(0, false, Layout));

	EXPECT_TRUE(MetalValidateBufferRange(128, 0, 128));
	EXPECT_TRUE(MetalValidateBufferRange(128, 64, 64));
	EXPECT_FALSE(MetalValidateBufferRange(128, 129, 1));
	EXPECT_FALSE(MetalValidateBufferRange(128, 127, 2));
	EXPECT_FALSE(MetalValidateBufferRange(128, 0, 0));
}

TEST(MetalTypes, ValidatesVertexAttributeLayoutAgainstStride)
{
	const SMetalVertexAttribute Position{2, METAL_GRAPHICS_TYPE_FLOAT, false, 0, 0};
	EXPECT_TRUE(MetalValidateVertexAttribute(16, Position));
	const SMetalVertexAttribute Color{4, METAL_GRAPHICS_TYPE_UNSIGNED_BYTE, true, 8, 1};
	EXPECT_TRUE(MetalValidateVertexAttribute(16, Color));
	EXPECT_FALSE(MetalValidateVertexAttribute(16, SMetalVertexAttribute{3, METAL_GRAPHICS_TYPE_FLOAT, false, 8, 0}));
	EXPECT_FALSE(MetalValidateVertexAttribute(16, SMetalVertexAttribute{1, 0, false, 0, 0}));
	EXPECT_FALSE(MetalValidateVertexAttribute(16, SMetalVertexAttribute{1, METAL_GRAPHICS_TYPE_FLOAT, false, 0, 2}));
	EXPECT_TRUE(MetalVertexAttributeEquals(Position, 2, METAL_GRAPHICS_TYPE_FLOAT, false, 0, 0));
	EXPECT_FALSE(MetalVertexAttributeEquals(Position, 2, METAL_GRAPHICS_TYPE_FLOAT, true, 0, 0));
}

TEST(MetalTypes, MapsBlendModesToOpenGLCompatibleFactors)
{
	EXPECT_FALSE(MetalBlendState(EMetalBlendMode::NONE).m_Enabled);
	const SMetalBlendState Alpha = MetalBlendState(EMetalBlendMode::ALPHA);
	EXPECT_TRUE(Alpha.m_Enabled);
	EXPECT_EQ(Alpha.m_Source, EMetalBlendFactor::SOURCE_ALPHA);
	EXPECT_EQ(Alpha.m_Destination, EMetalBlendFactor::ONE_MINUS_SOURCE_ALPHA);
	const SMetalBlendState Additive = MetalBlendState(EMetalBlendMode::ADDITIVE);
	EXPECT_TRUE(Additive.m_Enabled);
	EXPECT_EQ(Additive.m_Destination, EMetalBlendFactor::ONE);
}

TEST(MetalTypes, ChoosesOnlySupportedMultisampleCounts)
{
	EXPECT_EQ(MetalSelectSampleCount(0, true, true, true), 0U);
	EXPECT_EQ(MetalSelectSampleCount(3, true, true, true), 2U);
	EXPECT_EQ(MetalSelectSampleCount(4, true, true, false), 4U);
	EXPECT_EQ(MetalSelectSampleCount(8, true, false, false), 2U);
	EXPECT_EQ(MetalSelectSampleCount(8, false, false, false), 0U);
}

TEST(MetalTypes, GaussianBlurUniformsUseFourAlignedFloat4s)
{
	EXPECT_EQ(sizeof(SMetalGaussianBlurUniforms), 64U);
	EXPECT_EQ(alignof(SMetalGaussianBlurUniforms), 16U);
	EXPECT_EQ(offsetof(SMetalGaussianBlurUniforms, m_TexelOffsetRadius), 0U);
	EXPECT_EQ(offsetof(SMetalGaussianBlurUniforms, m_Weights0), 16U);
}

TEST(MetalTypes, BatchedRetirementIgnoresReusedFrameGenerations)
{
	struct SFrame
	{
		uint64_t m_FrameId;
	};
	const std::array<SFrame, 3> aFrames{{{8}, {9}, {10}}};
	auto Users = SMetalBufferUsers::Capture(std::array<uint64_t, 3>{8, 9, 10}, aFrames);
	const auto Partial = SMetalBufferUsers::Capture(std::array<uint64_t, 3>{8, 6, 10}, aFrames);
	EXPECT_FALSE(Users.Retire(Partial));
	EXPECT_FALSE(Users.Retire(Partial));
	const auto Last = SMetalBufferUsers::Capture(std::array<uint64_t, 3>{0, 9, 0}, aFrames);
	EXPECT_TRUE(Users.Retire(Last));
	EXPECT_FALSE(Users.Retire(Last));
}

TEST(MetalTypes, ConsecutiveDrawsKeepUniformsAndFragmentDataAlignedInsideOnePage)
{
	using TStream = graphics_memory::CFrameStream<int>;
	TStream Stream(1);
	int Pages = 0;
	size_t End = 0;
	for(size_t Vertices : {80, 240, 256, 516})
	{
		for(size_t Params : {0, 64})
		{
			SMetalStreamLayout Layout;
			ASSERT_TRUE(MetalStreamLayout(Vertices, Params, Layout));
			size_t Start = 0;
			const auto *pPage = Stream.Reserve(Layout.m_Bytes, 0, 256, Start, [&](int &Id, size_t) {
				Id = ++Pages;
				return true;
			});
			ASSERT_NE(pPage, nullptr);
			EXPECT_EQ(*pPage, 1);
			EXPECT_GE(Start, End);
			EXPECT_EQ((Start + Layout.m_Uniform) % 256, 0u);
			EXPECT_GE(Layout.m_Uniform, Vertices);
			End = Start + Layout.m_Bytes;
			EXPECT_LE(Start + Layout.m_Uniform + sizeof(SMetalUniforms), End);
			if(Params)
			{
				EXPECT_EQ((Start + Layout.m_Params) % 256, 0u);
				EXPECT_GE(Layout.m_Params, Layout.m_Uniform + sizeof(SMetalUniforms));
				EXPECT_LE(Start + Layout.m_Params + Params, End);
			}
		}
	}
}
