#include <base/mem.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/image.h>
#include <engine/shared/datafile.h>
#include <engine/storage.h>

#include <game/client/components/qmclient/browser_map_preview_loader.h>
#include <game/client/components/qmclient/preview_image_framing.h>
#include <game/client/components/qmclient/theme_icon_load_job.h>
#include <game/client/components/qmclient/theme_map_preview.h>

#include <gtest/gtest.h>
#include <test/support/job_wait.h>
#include <test/test.h>

#include <array>
#include <cstdlib>
#include <memory>

namespace
{
	bool DecodePreview(const void *pData, unsigned Size, const char *pPath, CImageInfo &Image)
	{
#if defined(CONF_WEBP)
		return CImageLoader::LoadWebP(pData, Size, pPath, Image);
#else
		return CImageLoader::LoadPng(pData, Size, pPath, Image);
#endif
	}

	class ThemeMapPreviewCache : public ::testing::Test
	{
	protected:
		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage;

		void SetUp() override
		{
			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			ASSERT_TRUE(m_pStorage->CreateFolder("themes", IStorage::TYPE_SAVE));
		}
		void WriteMap(const char *pName)
		{
			char aPath[IO_MAX_PATH_LENGTH];
			str_format(aPath, sizeof(aPath), "themes/%s", pName);
			IOHANDLE File = m_pStorage->OpenFile(aPath, IOFLAG_WRITE, IStorage::TYPE_SAVE);
			ASSERT_NE(File, nullptr);
			const char aData[] = "DATA";
			EXPECT_EQ(io_write(File, aData, sizeof(aData) - 1), (int)(sizeof(aData) - 1));
			EXPECT_EQ(io_close(File), 0);
		}
		std::string BuildCachePath(const char *pMapPath)
		{
			char aPath[IO_MAX_PATH_LENGTH];
			EXPECT_TRUE(QmBuildThemeMapPreviewCachePath(m_pStorage.get(), pMapPath, aPath, sizeof(aPath)));
			return aPath;
		}
	};
}

TEST_F(ThemeMapPreviewCache, PathLivesInThemePreviewCacheAndIsDeterministic)
{
	WriteMap("map.map");
	const std::string First = BuildCachePath("themes/map.map");
	EXPECT_TRUE(str_startswith(First.c_str(), "qmclient/cache/themes/previews/"));
	EXPECT_TRUE(str_endswith_nocase(First.c_str(), QmMapPreviewCacheExtension()));
	EXPECT_EQ(First, BuildCachePath("themes/map.map"));
}

TEST_F(ThemeMapPreviewCache, DifferentMapsDoNotShareCacheFile)
{
	WriteMap("first.map");
	WriteMap("second.map");
	EXPECT_NE(BuildCachePath("themes/first.map"), BuildCachePath("themes/second.map"));
}

TEST_F(ThemeMapPreviewCache, MapHeaderGuardRespectsOptionalByteBudget)
{
	WriteMap("map.map");
	EXPECT_TRUE(QmPreviewMapFileHasDataHeader(m_pStorage.get(), "themes/map.map"));
	EXPECT_FALSE(QmPreviewMapFileHasDataHeader(m_pStorage.get(), "themes/map.map", 3));
}

TEST_F(ThemeMapPreviewCache, HugeQuadImageDownsamplesWithinTextureLimit)
{
	int Width = 0;
	int Height = 0;
	ASSERT_TRUE(QmPreviewImageDownsampleSize(24000, 16000, Width, Height));
	EXPECT_EQ(Width, QM_PREVIEW_EMBEDDED_IMAGE_MAX_DIMENSION);
	EXPECT_LE(Height, QM_PREVIEW_EMBEDDED_IMAGE_MAX_DIMENSION);
	EXPECT_NEAR((double)Width / Height, 24000.0 / 16000.0, 0.01);
	EXPECT_FALSE(QmPreviewImageDownsampleSize(1920, 1080, Width, Height));
}

TEST(PreviewImageFraming, RendersAtSourceAspectAndCenterCropsToSlot)
{
	int Width = 0;
	int Height = 0;
	PreviewImageFraming::ResolveCoverRenderSize(320, 160, Width, Height);
	EXPECT_EQ(Width, 320);
	EXPECT_EQ(Height, 180);
	PreviewImageFraming::ResolveCoverRenderSize(320, 240, Width, Height);
	EXPECT_GT(Width, 320);
	EXPECT_EQ(Height, 240);

	CImageInfo Image;
	Image.m_Width = 320;
	Image.m_Height = 180;
	Image.m_Format = CImageInfo::FORMAT_RGBA;
	Image.m_pData = static_cast<uint8_t *>(malloc(Image.m_Width * Image.m_Height * 4));
	ASSERT_NE(Image.m_pData, nullptr);
	for(size_t y = 0; y < Image.m_Height; ++y)
		for(size_t x = 0; x < Image.m_Width; ++x)
		{
			uint8_t *pPixel = Image.m_pData + (y * Image.m_Width + x) * 4;
			pPixel[0] = static_cast<uint8_t>(x);
			pPixel[1] = static_cast<uint8_t>(y);
			pPixel[2] = 11;
			pPixel[3] = 255;
		}
	ASSERT_TRUE(PreviewImageFraming::CropCenterCover(Image, 320, 160));
	EXPECT_EQ(Image.m_Width, 320u);
	EXPECT_EQ(Image.m_Height, 160u);
	EXPECT_EQ(Image.m_pData[1], 10);
	EXPECT_EQ(Image.m_pData[159 * 320 * 4 + 1], 169);
	Image.Free();
}

TEST_F(ThemeMapPreviewCache, StreamingDownsampleDecodesOversizedEmbeddedImage)
{
	constexpr int SrcWidth = QM_PREVIEW_EMBEDDED_IMAGE_MAX_DIMENSION + 1;
	constexpr int SrcHeight = 2;
	std::vector<uint8_t> vPixels(static_cast<size_t>(SrcWidth) * SrcHeight * 4);
	for(int y = 0; y < SrcHeight; ++y)
	{
		for(int x = 0; x < SrcWidth; ++x)
		{
			uint8_t *pPixel = &vPixels[(static_cast<size_t>(y) * SrcWidth + x) * 4];
			pPixel[0] = static_cast<uint8_t>(x);
			pPixel[1] = static_cast<uint8_t>(y);
			pPixel[2] = 77;
			pPixel[3] = 255;
		}
	}
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(m_pStorage.get(), "themes/oversized.map"));
	const int Index = Writer.AddData(vPixels.size(), vPixels.data());
	ASSERT_TRUE(Writer.Finish());

	CDataFileReader Reader;
	ASSERT_TRUE(Reader.Open(m_pStorage.get(), "themes/oversized.map", IStorage::TYPE_SAVE));
	CImageInfo Image;
	ASSERT_TRUE(QmPreviewLoadEmbeddedImageDownsampled(Reader, Index, SrcWidth, SrcHeight, SrcWidth - 1, SrcHeight, Image, nullptr));
	ASSERT_NE(Image.m_pData, nullptr);
	EXPECT_EQ(Image.m_Width, static_cast<size_t>(SrcWidth - 1));
	EXPECT_EQ(Image.m_Height, static_cast<size_t>(SrcHeight));
	for(const int DstX : {0, 1, 2048, SrcWidth - 2})
	{
		const int SrcX = (DstX * SrcWidth + SrcWidth / 2) / (SrcWidth - 1);
		const uint8_t *pPixel = &Image.m_pData[(static_cast<size_t>(1) * (SrcWidth - 1) + DstX) * 4];
		EXPECT_EQ(pPixel[0], static_cast<uint8_t>(SrcX));
		EXPECT_EQ(pPixel[1], 1);
		EXPECT_EQ(pPixel[2], 77);
		EXPECT_EQ(pPixel[3], 255);
	}
	Image.Free();
}

TEST_F(ThemeMapPreviewCache, SaveCreatesPreviewDirectoryAndImageFile)
{
	WriteMap("map.map");
	const std::string CachePath = BuildCachePath("themes/map.map");
	std::array<uint8_t, 4> aPixel{12, 34, 56, 255};
	CImageInfo Image;
	Image.m_Width = Image.m_Height = 1;
	Image.m_Format = CImageInfo::FORMAT_RGBA;
	Image.m_pData = aPixel.data();
	ASSERT_TRUE(QmSaveThemeMapPreviewImage(m_pStorage.get(), CachePath.c_str(), Image));
	void *pData = nullptr;
	unsigned Size = 0;
	ASSERT_TRUE(m_pStorage->ReadFile(CachePath.c_str(), IStorage::TYPE_SAVE, &pData, &Size));
	free(pData);
	EXPECT_GT(Size, 0u);
}

TEST_F(ThemeMapPreviewCache, MissingAndCorruptCacheBothReturnRenderRequestWithoutPublishingPixels)
{
	WriteMap("pending.map");
	const auto Cache = BuildCachePath("themes/pending.map");
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	for(bool Corrupt : {false, true})
	{
		if(Corrupt)
		{
			ASSERT_TRUE(qm_storage::EnsureFolder(m_pStorage.get(), qm_storage::CACHE_THEME_PREVIEWS_DIR));
			auto File = m_pStorage->OpenFile(Cache.c_str(), IOFLAG_WRITE, IStorage::TYPE_SAVE);
			ASSERT_NE(File, nullptr);
			EXPECT_EQ(io_write(File, "bad", 3), 3);
			EXPECT_EQ(io_close(File), 0);
		}
		auto pRead = std::make_shared<CQmThemeIconLoadJob>("pending", "themes/no-such-cover.png", m_pStorage.get(), DecodePreview, "themes/pending.map");
		ASSERT_TRUE(Pool.TryAdd(pRead));
		ASSERT_TRUE(WaitForJobFinished(*pRead));
		auto Result = pRead->TakeResult();
		EXPECT_FALSE(Result.m_Success);
		EXPECT_EQ(Result.m_Image.m_pData, nullptr);
		ASSERT_NE(Result.m_pPreview, nullptr);
		EXPECT_EQ(Result.m_pPreview->m_Source, "themes/pending.map");
		EXPECT_EQ(Result.m_pPreview->m_CachePath, Cache);
	}
}

TEST_F(ThemeMapPreviewCache, EntitySaveHasIndependentPixelsAndNeverReplacesTheThemeCover)
{
	WriteMap("shared.map");
	const auto ThemePath = BuildCachePath("themes/shared.map");
	const std::string EntityPath = std::string(QM_ENTITY_BG_PREVIEW_DIR) + "/shared" + QmMapPreviewCacheExtension();
	COwnedImage Image;
	ASSERT_TRUE(Image.AllocateRgba(1, 1));
	const uint8_t aPixel[] = {25, 68, 154, 255};
	mem_copy(Image.Image().m_pData, aPixel, sizeof(aPixel));
	auto pJob = std::make_shared<CQmEntityBgMapPreviewSaveJob>(*m_pStorage, EntityPath, Image.Image());
	ASSERT_TRUE(pJob->HasImage());
	Image.Image().Free();

	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	ASSERT_TRUE(Pool.TryAdd(pJob));
	ASSERT_TRUE(WaitForJobFinished(*pJob));
	EXPECT_EQ(pJob->State(), IJob::STATE_DONE);
	EXPECT_FALSE(m_pStorage->FileExists(ThemePath.c_str(), IStorage::TYPE_SAVE));
	void *pData = nullptr;
	unsigned Size = 0;
	ASSERT_TRUE(m_pStorage->ReadFile(EntityPath.c_str(), IStorage::TYPE_SAVE, &pData, &Size));
	COwnedImage Loaded;
	const bool Decoded = DecodePreview(pData, Size, EntityPath.c_str(), Loaded.Image());
	free(pData);
	ASSERT_TRUE(Decoded);
	EXPECT_EQ(Loaded.Image().m_Width, 1u);
	EXPECT_EQ(Loaded.Image().m_Height, 1u);
	ASSERT_EQ(Loaded.Image().m_Format, CImageInfo::FORMAT_RGBA);
	EXPECT_EQ(Loaded.Image().m_pData[3], 255);
}

TEST_F(ThemeMapPreviewCache, RejectedEntitySaveLeavesOriginalImageAvailableForUpload)
{
	const std::string Path = std::string(QM_ENTITY_BG_PREVIEW_DIR) + "/cancelled" + QmMapPreviewCacheExtension();
	COwnedImage Image;
	ASSERT_TRUE(Image.AllocateRgba(2, 2));
	mem_zero(Image.Image().m_pData, Image.Image().DataSize());
	const auto *pOriginal = Image.Image().m_pData;
	auto pJob = std::make_shared<CQmEntityBgMapPreviewSaveJob>(*m_pStorage, Path, Image.Image());
	CJobPool ClosedPool;
	EXPECT_FALSE(ClosedPool.TryAdd(pJob));
	EXPECT_TRUE(pJob->Finished());
	EXPECT_EQ(pJob->State(), IJob::STATE_ABORTED);
	EXPECT_FALSE(m_pStorage->FileExists(Path.c_str(), IStorage::TYPE_SAVE));
	EXPECT_EQ(Image.Image().m_pData, pOriginal);
}

TEST_F(ThemeMapPreviewCache, BackgroundSaveSurvivesPixelReuseAndNextRequestUsesCache)
{
	WriteMap("saved.map");
	const auto Cache = BuildCachePath("themes/saved.map");
	std::array<uint8_t, 4> aPixel{12, 34, 56, 255};
	CImageInfo Image;
	Image.m_Width = Image.m_Height = 1;
	Image.m_Format = CImageInfo::FORMAT_RGBA;
	Image.m_pData = aPixel.data();
	auto pSave = std::make_shared<CQmThemeMapPreviewSaveJob>(*m_pStorage, Cache, Image);
	ASSERT_TRUE(pSave->HasImage());
	aPixel.fill(0);
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	ASSERT_TRUE(Pool.TryAdd(pSave));
	ASSERT_TRUE(WaitForJobFinished(*pSave));
	auto pRead = std::make_shared<CQmThemeIconLoadJob>("saved", "themes/no-such-cover.png", m_pStorage.get(), DecodePreview, "themes/saved.map");
	ASSERT_TRUE(Pool.TryAdd(pRead));
	ASSERT_TRUE(WaitForJobFinished(*pRead));
	auto Result = pRead->TakeResult();
	ASSERT_TRUE(Result.m_Success);
	EXPECT_EQ(Result.m_pPreview, nullptr);
	ASSERT_NE(Result.m_Image.m_pData, nullptr);
	EXPECT_EQ(Result.m_Image.m_pData[3], 255);
}
