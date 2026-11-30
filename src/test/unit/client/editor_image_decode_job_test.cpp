#include <game/editor/mapitems/image_decode_job.h>

#include <engine/shared/datafile.h>
#include <engine/storage.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <array>
#include <cstdint>
#include <utility>
#include <vector>

#include <zlib.h>

TEST(EditorImageDecodeJob, ScalesLargeImageAndKeepsFullPixels)
{
	constexpr int Width = 8;
	constexpr int Height = 4;
	std::array<uint8_t, Width * Height * 4> aPixels{};
	for(size_t i = 0; i < aPixels.size(); i += 4)
	{
		aPixels[i] = static_cast<uint8_t>(i);
		aPixels[i + 3] = 255;
	}

	uLongf CompressedSize = compressBound(aPixels.size());
	std::vector<unsigned char> vCompressed(CompressedSize);
	ASSERT_EQ(compress2(vCompressed.data(), &CompressedSize, aPixels.data(), aPixels.size(), Z_BEST_SPEED), Z_OK);
	vCompressed.resize(CompressedSize);

	CEditorImageDecodeJob Job(std::move(vCompressed), Width, Height, 4);
	Job.Run();

	ASSERT_FALSE(Job.m_Failed);
	ASSERT_NE(Job.m_FullImage.m_pData, nullptr);
	EXPECT_EQ(Job.m_FullImage.m_Width, Width);
	EXPECT_EQ(Job.m_FullImage.m_Height, Height);
	EXPECT_EQ(Job.m_FullImage.m_pData[0], aPixels[0]);

	ASSERT_NE(Job.m_TextureImage.m_pData, nullptr);
	EXPECT_EQ(Job.m_TextureImage.m_Width, 4);
	EXPECT_EQ(Job.m_TextureImage.m_Height, 2);
}

TEST(EditorImageDecodeJob, InvalidCompressedDataProducesNoImage)
{
	CEditorImageDecodeJob Job(std::vector<unsigned char>{1, 2, 3}, 8, 4, 4);
	Job.Run();
	EXPECT_TRUE(Job.m_Failed);
	EXPECT_EQ(Job.m_FullImage.m_pData, nullptr);
}

TEST(EditorImageDecodeJob, ReadsCompressedMapDataFromStorage)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);

	constexpr int Width = 8;
	constexpr int Height = 4;
	std::array<uint8_t, Width * Height * 4> aPixels{};
	aPixels[0] = 7;
	aPixels[3] = 255;
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(pStorage.get(), "decode_job.map"));
	const int DataIndex = Writer.AddData(aPixels.size(), aPixels.data());
	Writer.Finish();

	CEditorImageDecodeJob Job(pStorage.get(), "decode_job.map", IStorage::TYPE_SAVE, DataIndex, Width, Height, 4);
	Job.Run();

	ASSERT_FALSE(Job.m_Failed);
	ASSERT_NE(Job.m_FullImage.m_pData, nullptr);
	EXPECT_EQ(Job.m_FullImage.m_pData[0], aPixels[0]);
	ASSERT_NE(Job.m_TextureImage.m_pData, nullptr);
	EXPECT_EQ(Job.m_TextureImage.m_Width, 4);
	EXPECT_EQ(Job.m_TextureImage.m_Height, 2);
}
