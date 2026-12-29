#include <base/io.h>

#include <engine/gfx/image_loader.h>
#include <engine/storage.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <array>
#include <cstdlib>
#include <functional>
#include <memory>
#include <vector>

namespace
{
	class CObservedImageFile : public CImageFileOperations
	{
	public:
		bool m_ShortWrite = false;
		bool m_FailClose = false;
		int m_Writes = 0;
		int m_Closes = 0;
		unsigned m_Written = 0;
		int m_NativeCloseResult = -1;

		unsigned Write(IOHANDLE File, const void *pData, unsigned Size) noexcept override
		{
			++m_Writes;
			m_Written = CImageFileOperations::Write(File, pData, m_ShortWrite && Size > 0 ? Size - 1 : Size);
			return m_Written;
		}
		int Close(IOHANDLE File) noexcept override
		{
			++m_Closes;
			m_NativeCloseResult = CImageFileOperations::Close(File);
			// 真实句柄始终正常回收，只在边界注入最终关闭错误，不破坏 CRT 状态。
			return m_FailClose ? 1 : m_NativeCloseResult;
		}
	};

	class ImageFileSave : public ::testing::TestWithParam<bool>
	{
	protected:
		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage;
		std::array<uint8_t, 4> m_aPixels{12, 34, 56, 255};
		CImageInfo m_Image;
		CObservedImageFile m_Operations;
		void SetUp() override
		{
			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			m_Image.m_Width = m_Image.m_Height = 1;
			m_Image.m_Format = CImageInfo::FORMAT_RGBA;
			m_Image.m_pData = m_aPixels.data();
		}
		bool Save(IOHANDLE File)
		{
			return GetParam() ? CImageLoader::SaveWebP(File, "image.webp", m_Image, m_Operations) :
					    CImageLoader::SavePng(File, "image.png", m_Image, nullptr, m_Operations);
		}
		IOHANDLE Open() { return m_pStorage->OpenFile("image", IOFLAG_WRITE, IStorage::TYPE_SAVE); }
	};
}

TEST_P(ImageFileSave, SuccessfulWriteAndCloseProduceTheOriginalPixels)
{
	IOHANDLE File = Open();
	ASSERT_NE(File, nullptr);
	ASSERT_TRUE(Save(File));
	EXPECT_EQ(m_Operations.m_Writes, 1);
	EXPECT_EQ(m_Operations.m_Closes, 1);
	EXPECT_EQ(m_Operations.m_NativeCloseResult, 0);
	void *pBytes = nullptr;
	unsigned Size = 0;
	ASSERT_TRUE(m_pStorage->ReadFile("image", IStorage::TYPE_SAVE, &pBytes, &Size));
	std::unique_ptr<void, decltype(&std::free)> Bytes(pBytes, std::free);
	CImageInfo Decoded;
	const bool Loaded = GetParam() ? CImageLoader::LoadWebP(pBytes, Size, "image", Decoded) : CImageLoader::LoadPng(pBytes, Size, "image", Decoded);
	std::unique_ptr<void, decltype(&std::free)> Pixels(Decoded.m_pData, std::free);
	ASSERT_TRUE(Loaded);
	ASSERT_NE(Decoded.m_pData, nullptr);
	ASSERT_EQ(Decoded.m_Width, 1u);
	ASSERT_EQ(Decoded.m_Height, 1u);
	ASSERT_EQ(Decoded.m_Format, CImageInfo::FORMAT_RGBA);
	EXPECT_EQ(mem_comp(Decoded.m_pData, m_aPixels.data(), m_aPixels.size()), 0);
}

TEST_P(ImageFileSave, CloseFailureIsReportedEvenAfterAFullWrite)
{
	IOHANDLE File = Open();
	ASSERT_NE(File, nullptr);
	m_Operations.m_FailClose = true;
	EXPECT_FALSE(Save(File));
	EXPECT_EQ(m_Operations.m_Writes, 1);
	EXPECT_GT(m_Operations.m_Written, 0u);
	EXPECT_EQ(m_Operations.m_NativeCloseResult, 0);
	EXPECT_EQ(m_Operations.m_Closes, 1);
}

TEST_P(ImageFileSave, ShortWriteStillClosesTheFileAndReportsFailure)
{
	IOHANDLE File = Open();
	ASSERT_NE(File, nullptr);
	m_Operations.m_ShortWrite = true;
	EXPECT_FALSE(Save(File));
	EXPECT_EQ(m_Operations.m_Writes, 1);
	EXPECT_EQ(m_Operations.m_Closes, 1);
	EXPECT_EQ(m_Operations.m_NativeCloseResult, 0);
}

TEST_P(ImageFileSave, InvalidImageClosesTheFileWithoutWriting)
{
	IOHANDLE File = Open();
	ASSERT_NE(File, nullptr);
	m_Image.m_Width = 0;
	EXPECT_FALSE(Save(File));
	EXPECT_EQ(m_Operations.m_Writes, 0);
	EXPECT_EQ(m_Operations.m_Closes, 1);
	EXPECT_EQ(m_Operations.m_NativeCloseResult, 0);
}

TEST_P(ImageFileSave, MissingFileDoesNotReachWriteOrClose)
{
	EXPECT_FALSE(Save(nullptr));
	EXPECT_EQ(m_Operations.m_Writes, 0);
	EXPECT_EQ(m_Operations.m_Closes, 0);
}

INSTANTIATE_TEST_SUITE_P(Png, ImageFileSave, ::testing::Values(false));
#if defined(CONF_WEBP)
INSTANTIATE_TEST_SUITE_P(Webp, ImageFileSave, ::testing::Values(true));

TEST(ImageFileRead, MultiblockWebPMatchesMemoryAndDoesNotPublishTruncatedOrCancelledImages)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	CImageInfo Source;
	Source.m_Width = 257;
	Source.m_Height = 193;
	Source.m_Format = CImageInfo::FORMAT_RGBA;
	std::vector<uint8_t> vPixels(Source.DataSize());
	uint32_t Value = 41;
	for(auto &Byte : vPixels)
	{
		Value = Value * 1664525u + 1013904223u;
		Byte = static_cast<uint8_t>(Value >> 24);
	}
	Source.m_pData = vPixels.data();
	CByteBufferWriter WebP;
	ASSERT_TRUE(CImageLoader::SaveWebP(WebP, Source));
	ASSERT_GT(WebP.Size(), 128u * 1024u);
	COwnedImage Memory;
	CByteBufferReader Reader(WebP.Data(), WebP.Size());
	ASSERT_TRUE(CImageLoader::LoadWebP(Reader, "memory", Memory.Image()));
	EXPECT_FALSE(Reader.Error());
	EXPECT_TRUE(Reader.Take(1).empty());
	EXPECT_TRUE(Reader.Error());

	const auto Write = [&](unsigned Size) {
		IOHANDLE File = pStorage->OpenFile("stream.webp", IOFLAG_WRITE, IStorage::TYPE_SAVE);
		ASSERT_NE(File, nullptr);
		EXPECT_EQ(io_write(File, WebP.Data(), Size), Size);
		ASSERT_EQ(io_close(File), 0);
	};
	const auto Open = [&] { return pStorage->OpenFile("stream.webp", IOFLAG_READ, IStorage::TYPE_SAVE); };
	COwnedImage Result;
	Write(static_cast<unsigned>(WebP.Size() / 2));
	EXPECT_FALSE(CImageLoader::LoadWebP(Open(), "stream.webp", Result.Image()));
	EXPECT_EQ(Result.Image().m_pData, nullptr);
	Write(static_cast<unsigned>(WebP.Size()));
	IOHANDLE File = Open();
	ASSERT_NE(File, nullptr);
	bool Native = true;
	int Incompatible = -1;
	const auto Stop = [&] { return io_tell(File) > 4096; };
	EXPECT_FALSE(CImageLoader::LoadTextureFile(File, "stream.webp", Result.Image(), Incompatible, Native, Stop));
	EXPECT_EQ(Result.Image().m_pData, nullptr);
	EXPECT_FALSE(Native);
	ASSERT_TRUE(CImageLoader::LoadTextureFile(Open(), "stream.webp", Result.Image(), Incompatible, Native, {}));
	EXPECT_FALSE(Native);
	EXPECT_EQ(Incompatible, 0);
	EXPECT_TRUE(Result.Image().DataEquals(Memory.Image()));
	COwnedImage Direct;
	ASSERT_TRUE(CImageLoader::LoadWebP(Open(), "stream.webp", Direct.Image()));
	EXPECT_TRUE(Direct.Image().DataEquals(Memory.Image()));
	EXPECT_TRUE(pStorage->RemoveFile("stream.webp", IStorage::TYPE_SAVE));
}
#endif

TEST(ImageFileRead, TruncatedFileReleasesResourcesAndReplacementDecodesAllRows)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	CImageInfo Source;
	Source.m_Width = 257;
	Source.m_Height = 513;
	Source.m_Format = CImageInfo::FORMAT_RGBA;
	std::vector<uint8_t> vPixels(Source.DataSize());
	uint32_t Value = 1;
	for(auto &Byte : vPixels)
	{
		Value = Value * 1664525u + 1013904223u;
		Byte = static_cast<uint8_t>(Value >> 24);
	}
	Source.m_pData = vPixels.data();
	CByteBufferWriter Png;
	ASSERT_TRUE(CImageLoader::SavePng(Png, Source));
	const auto Load = [&](CImageInfo &Output, int &Incompatible) {
		return CImageLoader::LoadPng(pStorage->OpenFile("image.png", IOFLAG_READ, IStorage::TYPE_SAVE), "image.png", Output, Incompatible);
	};

	IOHANDLE File = pStorage->OpenFile("image.png", IOFLAG_WRITE, IStorage::TYPE_SAVE);
	ASSERT_NE(File, nullptr);
	const unsigned PartialSize = static_cast<unsigned>(Png.Size() / 2);
	EXPECT_EQ(io_write(File, Png.Data(), PartialSize), PartialSize);
	ASSERT_EQ(io_close(File), 0);
	CImageInfo Result;
	int Incompatible = -1;
	EXPECT_FALSE(Load(Result, Incompatible));
	EXPECT_EQ(Result.m_pData, nullptr);
	EXPECT_EQ(Incompatible, -1);
	ASSERT_TRUE(pStorage->RemoveFile("image.png", IStorage::TYPE_SAVE));

	File = pStorage->OpenFile("image.png", IOFLAG_WRITE, IStorage::TYPE_SAVE);
	ASSERT_NE(File, nullptr);
	EXPECT_EQ(io_write(File, Png.Data(), static_cast<unsigned>(Png.Size())), Png.Size());
	ASSERT_EQ(io_close(File), 0);
	ASSERT_TRUE(Load(Result, Incompatible));
	EXPECT_EQ(Incompatible, 0);
	EXPECT_TRUE(Result.DataEquals(Source));
	Result.Free();
	EXPECT_TRUE(pStorage->RemoveFile("image.png", IStorage::TYPE_SAVE));
}

TEST(ImageFileRead, CancelledTextureDiscardsPartialPixelsAndCanBeReloaded)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	CImageInfo Source;
	Source.m_Width = 33;
	Source.m_Height = 513;
	Source.m_Format = CImageInfo::FORMAT_RGBA;
	std::vector<uint8_t> vPixels(Source.DataSize(), 191);
	Source.m_pData = vPixels.data();
	ASSERT_TRUE(CImageLoader::SavePng(pStorage->OpenFile("cancel.png", IOFLAG_WRITE, IStorage::TYPE_SAVE), "cancel.png", Source));

	COwnedImage Result;
	int Incompatible = -1;
	bool Native = true;
	bool CancelledDuringPixels = false;
	const auto Load = [&](const std::function<bool()> &Cancelled) {
		IOHANDLE File = pStorage->OpenFile("cancel.png", IOFLAG_READ, IStorage::TYPE_SAVE);
		return CImageLoader::LoadTextureFile(File, "cancel.png", Result.Image(), Incompatible, Native, Cancelled);
	};
	EXPECT_FALSE(Load([&] {
		CancelledDuringPixels = Result.Image().m_pData != nullptr;
		return CancelledDuringPixels;
	}));
	EXPECT_TRUE(CancelledDuringPixels);
	EXPECT_EQ(Result.Image().m_pData, nullptr);
	EXPECT_EQ(Incompatible, -1);
	EXPECT_FALSE(Native);
	ASSERT_TRUE(Load([] { return false; }));
	EXPECT_TRUE(Native);
	EXPECT_EQ(Incompatible, 0);
	EXPECT_TRUE(Result.Image().DataEquals(Source));
	EXPECT_TRUE(pStorage->RemoveFile("cancel.png", IStorage::TYPE_SAVE));
}

TEST(ImageFileRead, GrayscaleRemainsAvailableToRawReadersOnly)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	uint8_t Pixel = 127;
	CImageInfo Source;
	Source.m_Width = Source.m_Height = 1;
	Source.m_Format = CImageInfo::FORMAT_R;
	Source.m_pData = &Pixel;
	ASSERT_TRUE(CImageLoader::SavePng(pStorage->OpenFile("gray.png", IOFLAG_WRITE, IStorage::TYPE_SAVE), "gray.png", Source));
	CImageInfo Result;
	int Incompatible = -1;
	EXPECT_FALSE(CImageLoader::LoadPng(pStorage->OpenFile("gray.png", IOFLAG_READ, IStorage::TYPE_SAVE), "gray.png", Result, Incompatible));
	EXPECT_EQ(Result.m_pData, nullptr);
	EXPECT_EQ(Incompatible, 0);
	bool Native = true;
	EXPECT_FALSE(CImageLoader::LoadTextureFile(pStorage->OpenFile("gray.png", IOFLAG_READ, IStorage::TYPE_SAVE), "gray.png", Result, Incompatible, Native, {}));
	EXPECT_FALSE(Native);
	EXPECT_EQ(Result.m_pData, nullptr);
	COwnedImage Raw;
	ASSERT_TRUE(CImageLoader::LoadPngRaw(pStorage->OpenFile("gray.png", IOFLAG_READ, IStorage::TYPE_SAVE), "gray.png", Raw.Image(), Incompatible, {}));
	EXPECT_TRUE(Raw.Image().DataEquals(Source));
	EXPECT_TRUE(pStorage->RemoveFile("gray.png", IStorage::TYPE_SAVE));
}
