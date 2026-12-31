#include <game/client/components/assets_editor_images.h>
#include <game/client/components/menus.h>

#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <limits>
#include <string>

namespace
{
	CImageInfo ComposeOnePixel()
	{
		uint8_t aPixel[4] = {10, 20, 30, 255};
		CImageInfo Source;
		Source.m_Width = 1;
		Source.m_Height = 1;
		Source.m_Format = CImageInfo::FORMAT_RGBA;
		Source.m_pData = aPixel;
		return Source.DeepCopy();
	}
}

TEST(QmAssetsEditorExportComposition, RejectsAndFreesTheImageWhenAnEditedSlotWasSkipped)
{
	CImageInfo Image = ComposeOnePixel();
	ASSERT_NE(Image.m_pData, nullptr);

	EXPECT_FALSE(qmclient::assets_editor::KeepCompleteExportImage(Image, 1));
	EXPECT_EQ(Image.m_pData, nullptr);
	Image.Free();
}

TEST(QmAssetsEditorExportComposition, LeavesCompleteImageAvailableForExport)
{
	CImageInfo Image = ComposeOnePixel();
	ASSERT_NE(Image.m_pData, nullptr);
	const uint8_t *pPixels = Image.m_pData;

	EXPECT_TRUE(qmclient::assets_editor::KeepCompleteExportImage(Image, 0));
	EXPECT_EQ(Image.m_pData, pPixels);
	Image.Free();
}

namespace
{
	struct SPreviewGraphics
	{
		struct STexture
		{
			bool m_Valid;
			bool IsValid() const { return m_Valid; }
		};
		int m_Decodes = 0;
		int m_RawUploads = 0;
		int m_MoveUploads = 0;
		int m_Fallbacks = 0;
		bool m_Decode = true;
		bool m_Upload = true;

		bool LoadPng(CImageInfo &Image, const char *, int)
		{
			++m_Decodes;
			if(!m_Decode)
				return false;
			Image = ComposeOnePixel();
			return Image.m_pData != nullptr;
		}
		STexture LoadTextureRaw(const CImageInfo &Image, int, const char *)
		{
			++m_RawUploads;
			EXPECT_EQ(Image.m_pData[1], 20);
			return {m_Upload};
		}
		STexture LoadTextureRawMove(CImageInfo &Image, int, const char *)
		{
			++m_MoveUploads;
			EXPECT_EQ(Image.m_pData[1], 20);
			Image.Free();
			return {m_Upload};
		}
		STexture LoadTexture(const char *, int)
		{
			++m_Fallbacks;
			return {true};
		}
	};
}

TEST(QmAssetsEditorExportComposition, PreviewAndCompositionShareOneAlignedMainImageDecode)
{
	using namespace qmclient::assets_editor;
	SPreviewGraphics Graphics;
	CImageCache Cache;
	int Width = 0, Height = 0;
	ASSERT_TRUE(LoadDonorPreview(Graphics, "main.png", "main", Width, Height, &Cache, 1, 1).IsValid());
	EXPECT_EQ(Graphics.m_Decodes, 1);
	EXPECT_EQ(Graphics.m_RawUploads, 1);
	EXPECT_EQ(Graphics.m_MoveUploads, 0);
	EXPECT_EQ(Graphics.m_Fallbacks, 0);
	EXPECT_EQ(Width, 1);
	EXPECT_EQ(Height, 1);
	const auto *pMain = Cache.Find("main");
	ASSERT_NE(pMain, nullptr);
	EXPECT_EQ(pMain->m_pData[1], 20);
}

TEST(QmAssetsEditorExportComposition, UnalignedOrPreviewOnlyDonorsMoveWithoutCaching)
{
	using namespace qmclient::assets_editor;
	SPreviewGraphics Graphics;
	CImageCache Cache;
	int Width = 0, Height = 0;
	EXPECT_TRUE(LoadDonorPreview(Graphics, "a.png", "a", Width, Height, &Cache, 2, 1).IsValid());
	EXPECT_TRUE(LoadDonorPreview(Graphics, "b.png", "b", Width, Height, nullptr, 1, 1).IsValid());
	EXPECT_EQ(Graphics.m_Decodes, 2);
	EXPECT_EQ(Graphics.m_RawUploads, 0);
	EXPECT_EQ(Graphics.m_MoveUploads, 2);
	EXPECT_EQ(Graphics.m_Fallbacks, 0);
	EXPECT_EQ(Cache.Find("a"), nullptr);
	EXPECT_EQ(Width, 1);
	EXPECT_EQ(Height, 1);
}

TEST(QmAssetsEditorExportComposition, PreviewFallbackKeepsFailedPixelsOutOfTheCache)
{
	using namespace qmclient::assets_editor;
	SPreviewGraphics Graphics;
	CImageCache Cache;
	int Width = 0, Height = 0;
	Graphics.m_Decode = false;
	EXPECT_TRUE(LoadDonorPreview(Graphics, "a.png", "a", Width, Height, &Cache, 1, 1).IsValid());
	EXPECT_EQ(Width, 0);
	EXPECT_EQ(Height, 0);
	Graphics.m_Decode = true;
	Graphics.m_Upload = false;
	EXPECT_TRUE(LoadDonorPreview(Graphics, "a.png", "a", Width, Height, &Cache, 1, 1).IsValid());
	EXPECT_EQ(Graphics.m_Fallbacks, 2);
	EXPECT_EQ(Width, 1);
	EXPECT_EQ(Height, 1);
	EXPECT_EQ(Cache.Find("a"), nullptr);
}

TEST(QmAssetsEditorExportComposition, InsertingDonorsPreservesTheBorrowedOriginalUntilReload)
{
	using namespace qmclient::assets_editor;
	CImageCache Cache;
	const CImageInfo *pBase = Cache.Store("base", COwnedImage(ComposeOnePixel()));
	ASSERT_NE(pBase, nullptr);
	COwnedImage Output(pBase->DeepCopy());
	ASSERT_NE(Output.Image().m_pData, nullptr);
	Output.Image().m_pData[0] = 109;
	for(int i = 0; i < 100; ++i)
		ASSERT_NE(Cache.Store(std::to_string(i).c_str(), COwnedImage(ComposeOnePixel())), nullptr);
	ASSERT_EQ(Cache.Find("base"), pBase);
	EXPECT_EQ(Cache.Find("Base"), nullptr);
	EXPECT_EQ(Cache.Store("base", COwnedImage(Output.Image().DeepCopy())), pBase);
	EXPECT_EQ(pBase->m_pData[0], 10);
	ASSERT_TRUE(CopyRectScaledNearest(Output.Image(), *pBase, 0, 0, 1, 1, 0, 0, 1, 1));
	EXPECT_EQ(Output.Image().m_pData[0], 10);
	Cache.Clear();
	EXPECT_EQ(Cache.Find("base"), nullptr);
	EXPECT_EQ(Cache.Find("99"), nullptr);
}

TEST(QmAssetsEditorExportComposition, NearestSamplingKeepsIntegerBoundariesAndAtlasStride)
{
	using namespace qmclient::assets_editor;
	COwnedImage Src, Dst;
	ASSERT_TRUE(Src.AllocateRgba(7, 3));
	ASSERT_TRUE(Dst.AllocateRgba(9, 4));
	for(size_t i = 0; i < Src.Image().DataSize(); ++i)
		Src.Image().m_pData[i] = static_cast<uint8_t>(i);
	std::memset(Dst.Image().m_pData, 255, Dst.Image().DataSize());
	ASSERT_TRUE(CopyRectScaledNearest(Dst.Image(), Src.Image(), 1, 1, 7, 2, 1, 0, 5, 3));
	constexpr std::array<size_t, 7> aColumns{1, 1, 2, 3, 3, 4, 5};
	for(size_t Y = 0; Y < 2; ++Y)
	{
		for(size_t X = 0; X < aColumns.size(); ++X)
		{
			const auto *pExpected = Src.Image().m_pData + 4 * (Y * 7 + aColumns[X]);
			EXPECT_EQ(std::memcmp(Dst.Image().m_pData + 4 * ((1 + Y) * 9 + 1 + X), pExpected, 4), 0);
		}
	}
	EXPECT_EQ(Dst.Image().m_pData[4 * 9], 255);
	EXPECT_EQ(Dst.Image().m_pData[4 * 17], 255);
	EXPECT_FALSE(CopyRectScaledNearest(Dst.Image(), Src.Image(), 0, 0, 1, 1, std::numeric_limits<int>::max(), 0, 1, 1));
	EXPECT_FALSE(CopyRectScaledNearest(Dst.Image(), Src.Image(), 0, 0, 1, 1, 0, 0, 1, 0));
}
