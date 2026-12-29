#include <game/client/components/background.h>
#include <game/client/components/qmclient/background_image_load_job.h>

#include <gtest/gtest.h>

#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

namespace
{
	enum class EResource
	{
		RENDERER,
		IMAGES,
		LAYERS,
		MAP,
	};

	struct SMapResource
	{
		EResource m_Resource;
		std::vector<EResource> &m_vReleased;
		bool m_FailUnloadOnce = false;
		bool m_Released = false;

		void UnloadMap() { Unload(); }

		void Unload()
		{
			if(m_FailUnloadOnce)
			{
				m_FailUnloadOnce = false;
				throw std::bad_alloc();
			}
			if(!m_Released)
			{
				m_vReleased.push_back(m_Resource);
				m_Released = true;
			}
		}
	};

	struct SBackgroundResources
	{
		std::vector<EResource> m_vReleased;
		SMapResource m_Renderer{EResource::RENDERER, m_vReleased};
		SMapResource m_Images{EResource::IMAGES, m_vReleased};
		SMapResource m_Layers{EResource::LAYERS, m_vReleased};
		SMapResource m_Map{EResource::MAP, m_vReleased};

		bool Release()
		{
			return EntityBackgroundMap::ReleaseResources(m_Renderer, m_Images, m_Layers, m_Map);
		}
	};

	TEST(EntityBackgroundLoad, VideoExtensionsFollowFfmpegAvailability)
	{
#if defined(CONF_VIDEORECORDER)
		EXPECT_TRUE(IsBackgroundVideoExtension("clip.mp4"));
		EXPECT_STREQ(FindBackgroundFileExtension("clip.webm"), ".webm");
#else
		// 关闭 FFmpeg 的构建（如 Android/iOS）不得把视频列成可选背景。
		EXPECT_FALSE(IsBackgroundVideoExtension("clip.mp4"));
		EXPECT_EQ(FindBackgroundFileExtension("clip.webm"), nullptr);
#endif
		EXPECT_TRUE(IsBackgroundImageExtension("clip.png"));
	}

	TEST(EntityBackgroundLoad, SmallBackgroundImageStaysSync)
	{
		EXPECT_FALSE(BackgroundImageShouldLoadAsync(0));
		EXPECT_FALSE(BackgroundImageShouldLoadAsync(BACKGROUND_IMAGE_ASYNC_MIN_BYTES));
		EXPECT_TRUE(BackgroundImageShouldLoadAsync(BACKGROUND_IMAGE_ASYNC_MIN_BYTES + 1));
	}

	TEST(EntityBackgroundLoad, CompressedPngWithLargePixelExtentUsesWorker)
	{
		EXPECT_FALSE(BackgroundImageShouldLoadAsync(1024, 1920, 1080));
		EXPECT_TRUE(BackgroundImageShouldLoadAsync(1024, 4096, 4096));
		EXPECT_TRUE(BackgroundImageShouldLoadAsync(1024, 1, MAX_BACKGROUND_IMAGE_DIMENSION + 1));
		EXPECT_TRUE(BackgroundImageShouldLoadAsync(1024, UINT32_MAX, UINT32_MAX));
	}

	TEST(EntityBackgroundLoad, RowDecodeMatchesWholeImageBicubicIncludingBandBoundaries)
	{
		constexpr int Width = 2049;
		constexpr int Height = 537;
		constexpr int NewWidth = 517;
		constexpr int NewHeight = 135;
		std::vector<uint8_t> vPixels(Width * Height * 4);
		for(size_t i = 0; i < vPixels.size(); ++i)
			vPixels[i] = static_cast<uint8_t>((i * 17) ^ (i >> 8));
		int NextRow = 0;
		int Reads = 0;
		const auto Read = [&](int Y, int Count, int Stride, uint8_t *pRows) {
			EXPECT_EQ(Y, NextRow);
			EXPECT_EQ(Stride, Width * 4);
			if(Y != NextRow || Count <= 0 || Y + Count > Height || Stride != Width * 4)
				return false;
			std::memcpy(pRows, vPixels.data() + Y * Stride, Count * Stride);
			NextRow += Count;
			++Reads;
			return true;
		};
		const std::unique_ptr<uint8_t, decltype(&free)> pStreamed(ResizeBackgroundRgbaRows(Width, Height, NewWidth, NewHeight, Read), free);
		ASSERT_NE(pStreamed, nullptr);
		EXPECT_GT(Reads, 1);
		EXPECT_EQ(NextRow, Height);
		const std::unique_ptr<uint8_t, decltype(&free)> pFull(ResizeImage(vPixels.data(), Width, Height, NewWidth, NewHeight, 4), free);
		ASSERT_NE(pFull, nullptr);
		EXPECT_EQ(std::memcmp(pStreamed.get(), pFull.get(), NewWidth * NewHeight * 4), 0);
	}

	TEST(EntityBackgroundLoad, CancelledRowDecodeDoesNotPublishPartialPixels)
	{
		int Reads = 0;
		const auto Read = [&](int, int Count, int Stride, uint8_t *pRows) {
			if(++Reads == 2)
				return false;
			std::memset(pRows, 0x7f, Count * Stride);
			return true;
		};
		const std::unique_ptr<uint8_t, decltype(&free)> pImage(ResizeBackgroundRgbaRows(4096, 1024, 256, 64, Read), free);
		EXPECT_EQ(Reads, 2);
		EXPECT_EQ(pImage, nullptr);
	}

	TEST(EntityBackgroundLoad, PendingStepKeepsItsSeparateResult)
	{
		EXPECT_EQ(EntityBackgroundMap::TryLoadStep([] { return false; }), EntityBackgroundMap::ELoadResult::NOT_READY);
		EXPECT_EQ(EntityBackgroundMap::TryLoadStep([] { return true; }), EntityBackgroundMap::ELoadResult::READY);
	}

	TEST(EntityBackgroundLoad, KnownPreparationExceptionsReportFailure)
	{
		EXPECT_EQ(EntityBackgroundMap::TryLoadStep([]() -> bool { throw std::bad_alloc(); }), EntityBackgroundMap::ELoadResult::FAILED);
		EXPECT_EQ(EntityBackgroundMap::TryLoadStep([]() -> bool { throw std::length_error("test size"); }), EntityBackgroundMap::ELoadResult::FAILED);
	}

	TEST(EntityBackgroundLoad, ReleasesPrivateMapAfterAllBorrowers)
	{
		SBackgroundResources Background;
		EXPECT_TRUE(Background.Release());
		const std::vector<EResource> vExpected{EResource::RENDERER, EResource::IMAGES, EResource::LAYERS, EResource::MAP};
		EXPECT_EQ(Background.m_vReleased, vExpected);
	}

	TEST(EntityBackgroundLoad, RendererCleanupFailureLeavesAllPrivateResourcesForRetry)
	{
		SBackgroundResources Background;
		Background.m_Renderer.m_FailUnloadOnce = true;
		EXPECT_FALSE(Background.Release());
		EXPECT_TRUE(Background.m_vReleased.empty());
		ASSERT_TRUE(Background.Release());
		const std::vector<EResource> vExpected{EResource::RENDERER, EResource::IMAGES, EResource::LAYERS, EResource::MAP};
		EXPECT_EQ(Background.m_vReleased, vExpected);
	}

	TEST(EntityBackgroundLoad, TextureCleanupFailureLeavesPrivateLayerAndMapBorrowingIntact)
	{
		SBackgroundResources Background;
		Background.m_Images.m_FailUnloadOnce = true;
		EXPECT_FALSE(Background.Release());
		EXPECT_EQ(Background.m_vReleased, std::vector<EResource>{EResource::RENDERER});
		ASSERT_TRUE(Background.Release());
		const std::vector<EResource> vExpected{EResource::RENDERER, EResource::IMAGES, EResource::LAYERS, EResource::MAP};
		EXPECT_EQ(Background.m_vReleased, vExpected);
	}

} // namespace
