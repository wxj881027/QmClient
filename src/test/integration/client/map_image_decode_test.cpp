#include <base/mem.h>

#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/shared/datafile.h>
#include <engine/storage.h>

#include <game/client/components/mapimages.h>
#include <game/client/components/qmclient/map_image_decode_job.h>

#include <gtest/gtest.h>
#include <test/support/datafile_reader_operations.h>
#include <test/support/job_wait.h>
#include <test/test.h>

#include <array>
#include <cstdlib>
#include <memory>
#include <new>
#include <stdexcept>
#include <vector>

namespace
{
	class MapImageStream : public ::testing::Test
	{
	protected:
		class CReads final : public CTestDatafileReaderOperations
		{
		public:
			IJob *m_pAbort = nullptr;
			bool m_Corrupt = false;
			int m_ShortReadAt = 0;

			unsigned Read(IOHANDLE File, void *pData, unsigned Size) noexcept override
			{
				if(m_Reads + 1 == m_ShortReadAt && Size > 0)
					--Size;
				const unsigned Bytes = CTestDatafileReaderOperations::Read(File, pData, Size);
				if(m_pAbort)
					m_pAbort->Abort();
				if(m_Corrupt && Bytes > 0)
					static_cast<uint8_t *>(pData)[Bytes - 1] ^= 1;
				return Bytes;
			}
		};

		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage;
		CReads m_Operations;
		std::shared_ptr<CDataFileReader> m_pReader = std::make_shared<CDataFileReader>();
		std::vector<uint8_t> m_vPixels;

		void Prepare(int Width, int Height, size_t Extra = 0)
		{
			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			m_vPixels.resize(static_cast<size_t>(Width) * Height * 4 + Extra);
			uint32_t Seed = 0x8d16e4a9u;
			for(auto &Byte : m_vPixels)
			{
				Seed = Seed * 1664525u + 1013904223u;
				Byte = static_cast<uint8_t>(Seed >> 24);
			}
			CDataFileWriter Writer;
			ASSERT_TRUE(Writer.Open(m_pStorage.get(), "stream.map"));
			ASSERT_EQ(Writer.AddData(m_vPixels.size(), m_vPixels.data()), 0);
			ASSERT_TRUE(Writer.Finish());
			ASSERT_TRUE(m_pReader->Open(m_pStorage.get(), "stream.map", IStorage::TYPE_SAVE, nullptr, &m_Operations));
		}

		void Configure(CMapImageDecodeJob &Job, int Width, int Height, int Limit)
		{
			Job.m_pEmbeddedMap = m_pReader;
			Job.m_MapDataIndex = 0;
			Job.m_Image.m_Width = Width;
			Job.m_Image.m_Height = Height;
			Job.m_Image.m_Format = CImageInfo::FORMAT_RGBA;
			Job.m_MaxDimension = Limit;
		}
	};
} // namespace

TEST_F(MapImageStream, PrefetchKeepsUploadOrderAndReusesOnlyFinishedReaders)
{
	ASSERT_NO_FATAL_FAILURE(Prepare(64, 32));
	CMapImagePrefetch Queue;
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	const auto PrepareJob = [&](int Index, int Limit) {
		auto pJob = std::make_shared<CMapImageDecodeJob>(m_pStorage.get(), "embedded", false);
		Configure(*pJob, 64, 32, Limit);
		pJob->m_MapPath = "stream.map";
		pJob->m_pEmbeddedMap = Queue.NextReader();
		Queue.Push({pJob, Index, Index * 7, static_cast<int>(m_vPixels.size()), true});
		return pJob;
	};
	ASSERT_TRUE(Queue.Prepare(static_cast<int>(m_vPixels.size())));
	const auto pFirst = PrepareJob(3, 0);
	ASSERT_TRUE(Queue.Prepare(static_cast<int>(m_vPixels.size())));
	const auto pSecond = PrepareJob(5, 16);
	ASSERT_NE(pFirst->m_pEmbeddedMap, pSecond->m_pEmbeddedMap);
	ASSERT_TRUE(Queue.Full());
	EXPECT_FALSE(Queue.Prepare(4));

	// 后一张先完成，不能抢走前一张的纹理槽，也不能复用仍在等待的读取器。
	ASSERT_TRUE(Pool.TryAdd(pSecond));
	ASSERT_TRUE(WaitForJobFinished(*pSecond));
	EXPECT_FALSE(Queue.PopReady().m_pJob);
	ASSERT_TRUE(Pool.TryAdd(pFirst));
	ASSERT_TRUE(WaitForJobFinished(*pFirst));
	const auto First = Queue.PopReady();
	ASSERT_EQ(First.m_pJob, pFirst);
	EXPECT_EQ(First.m_Index, 3);
	EXPECT_EQ(First.m_LoadFlags, 21);
	EXPECT_TRUE(First.m_Trace);
	ASSERT_NE(pFirst->m_Image.m_pData, nullptr);
	EXPECT_EQ(mem_comp(pFirst->m_Image.m_pData, m_vPixels.data(), m_vPixels.size()), 0);
	ASSERT_TRUE(Queue.Prepare(32));
	const auto pThird = PrepareJob(7, 4);
	EXPECT_EQ(pThird->m_pEmbeddedMap, pFirst->m_pEmbeddedMap);
	ASSERT_TRUE(Pool.TryAdd(pThird));
	ASSERT_TRUE(WaitForJobFinished(*pThird));
	ASSERT_EQ(Queue.PopReady().m_pJob, pSecond);
	EXPECT_EQ(pSecond->m_Image.m_Width, 16u);
	ASSERT_EQ(Queue.PopReady().m_pJob, pThird);
	EXPECT_EQ(pThird->m_Image.m_Width, 4u);
	EXPECT_TRUE(Queue.Empty());
	EXPECT_FALSE(Queue.PopReady().m_pJob);
	EXPECT_EQ(mem_comp(pFirst->m_Image.m_pData, m_vPixels.data(), m_vPixels.size()), 0);
	Pool.Shutdown();
}

TEST(MapImageDecode, PrefetchSerializesUnknownAndLargeImagesAndCancelsEverySlot)
{
	auto pFirst = std::make_shared<CMapImageDecodeJob>(nullptr, "first", false);
	auto pSecond = std::make_shared<CMapImageDecodeJob>(nullptr, "second", false);
	constexpr int Limit = 8 * 1024 * 1024;
	{
		CMapImagePrefetch Queue;
		ASSERT_TRUE(Queue.Prepare(Limit));
		pFirst->m_pEmbeddedMap = Queue.NextReader();
		Queue.Push({pFirst, 1, 0, Limit, false});
		EXPECT_FALSE(Queue.Prepare(0));
		EXPECT_FALSE(Queue.Prepare(Limit + 1));
		ASSERT_TRUE(Queue.Prepare(Limit));
		pSecond->m_pEmbeddedMap = Queue.NextReader();
		Queue.Push({pSecond, 2, 0, Limit, false});
	}
	EXPECT_EQ(pFirst->State(), IJob::STATE_ABORTED);
	EXPECT_EQ(pSecond->State(), IJob::STATE_ABORTED);
	for(int Size : {0, Limit + 1})
	{
		CMapImagePrefetch Queue;
		ASSERT_TRUE(Queue.Prepare(Size));
		auto pJob = std::make_shared<CMapImageDecodeJob>(nullptr, "large", false);
		Queue.Push({pJob, 0, 0, Size, false});
		EXPECT_FALSE(Queue.Prepare(16));
	}
}

TEST_F(MapImageStream, MultiChunkInputScalesExactlyWithoutWholeBlockReads)
{
	constexpr int Width = 1030;
	constexpr int Height = 515;
	ASSERT_NO_FATAL_FAILURE(Prepare(Width, Height, 9));
	ASSERT_GT(m_pReader->GetStoredDataSize(0), 256 * 1024);
	m_Operations.m_MaxRead = 256 * 1024;
	m_Operations.m_MaxAllocation = 256 * 1024;
	CMapImageDecodeJob Job(m_pStorage.get(), "stream", false);
	Configure(Job, Width, Height, 512);
	Job.Run();
	ASSERT_NE(Job.m_Image.m_pData, nullptr);
	ASSERT_EQ(Job.m_Image.m_Width, 512u);
	ASSERT_EQ(Job.m_Image.m_Height, 256u);
	std::unique_ptr<uint8_t, decltype(&std::free)> pExpected(ResizeImage(m_vPixels.data(), Width, Height, 512, 256, 4), &std::free);
	ASSERT_NE(pExpected, nullptr);
	EXPECT_EQ(mem_comp(Job.m_Image.m_pData, pExpected.get(), Job.m_Image.DataSize()), 0);
	EXPECT_EQ(m_Operations.m_RejectedAllocations, 0);
}

TEST_F(MapImageStream, OversizedSourceRowRetainsTheSingleOutputRow)
{
	constexpr int Width = 131072;
	ASSERT_NO_FATAL_FAILURE(Prepare(Width, 1));
	CMapImageDecodeJob Job(m_pStorage.get(), "wide", false);
	Configure(Job, Width, 1, 513);
	Job.Run();
	ASSERT_NE(Job.m_Image.m_pData, nullptr);
	ASSERT_EQ(Job.m_Image.DataSize(), 513u * 4);
	std::unique_ptr<uint8_t, decltype(&std::free)> pExpected(ResizeImage(m_vPixels.data(), Width, 1, 513, 1, 4), &std::free);
	ASSERT_NE(pExpected, nullptr);
	EXPECT_EQ(mem_comp(Job.m_Image.m_pData, pExpected.get(), Job.m_Image.DataSize()), 0);
}

TEST_F(MapImageStream, UnscaledMultiChunkPixelsAreReleasedToTheJobWithoutPadding)
{
	ASSERT_NO_FATAL_FAILURE(Prepare(1024, 256, 3));
	m_Operations.m_MaxRead = 256 * 1024;
	CMapImageDecodeJob Job(m_pStorage.get(), "tile", false);
	Configure(Job, 1024, 256, 0);
	Job.Run();
	ASSERT_NE(Job.m_Image.m_pData, nullptr);
	ASSERT_EQ(Job.m_Image.DataSize(), 1024u * 256 * 4);
	EXPECT_EQ(mem_comp(Job.m_Image.m_pData, m_vPixels.data(), Job.m_Image.DataSize()), 0);
}

TEST_F(MapImageStream, TransientShortReadResumesAtTheFailedChunk)
{
	ASSERT_NO_FATAL_FAILURE(Prepare(1024, 128));
	ASSERT_GT(m_pReader->GetStoredDataSize(0), 256 * 1024);
	m_Operations.m_ShortReadAt = m_Operations.m_Reads + 2;
	m_Operations.m_MaxAllocation = 256 * 1024;
	CMapImageDecodeJob Job(m_pStorage.get(), "short", false);
	Configure(Job, 1024, 128, 0);
	Job.Run();
	ASSERT_NE(Job.m_Image.m_pData, nullptr);
	EXPECT_EQ(mem_comp(Job.m_Image.m_pData, m_vPixels.data(), m_vPixels.size()), 0);
	EXPECT_EQ(m_Operations.m_RejectedAllocations, 0);
}

TEST_F(MapImageStream, PermanentShortReadStopsAfterOneRetry)
{
	ASSERT_NO_FATAL_FAILURE(Prepare(64, 32));
	m_Operations.m_MaxRead = 1;
	const int Reads = m_Operations.m_Reads;
	CMapImageDecodeJob Job(m_pStorage.get(), "short", false);
	Configure(Job, 64, 32, 16);
	Job.Run();
	EXPECT_EQ(Job.m_Image.m_pData, nullptr);
	EXPECT_EQ(m_Operations.m_Reads - Reads, 2);
}

TEST_F(MapImageStream, CancellingShortReadSkipsRetry)
{
	ASSERT_NO_FATAL_FAILURE(Prepare(64, 32));
	m_Operations.m_MaxRead = 1;
	const int Reads = m_Operations.m_Reads;
	CMapImageDecodeJob Job(m_pStorage.get(), "abort", false);
	Configure(Job, 64, 32, 16);
	m_Operations.m_pAbort = &Job;
	Job.Run();
	EXPECT_EQ(Job.State(), IJob::STATE_ABORTED);
	EXPECT_EQ(Job.m_Image.m_pData, nullptr);
	EXPECT_EQ(m_Operations.m_Reads - Reads, 1);
}

TEST_F(MapImageStream, ShortenedProcessorOutputCannotPublishOriginalDimensions)
{
	ASSERT_NO_FATAL_FAILURE(Prepare(2, 1));
	m_pReader->AddDataProcessor(0, [](void *pData, size_t) {
		return std::make_pair(pData, size_t{4});
	});
	CMapImageDecodeJob Job(m_pStorage.get(), "processed", false);
	Configure(Job, 2, 1, 1);
	Job.Run();
	EXPECT_EQ(Job.m_Image.m_pData, nullptr);
}

TEST_F(MapImageStream, PreloadedBlockUsesTheReadersCurrentPixels)
{
	ASSERT_NO_FATAL_FAILURE(Prepare(2, 1));
	auto *pPixels = static_cast<uint8_t *>(m_pReader->GetData(0));
	ASSERT_NE(pPixels, nullptr);
	pPixels[0] ^= 1;
	const uint8_t First = pPixels[0];
	CMapImageDecodeJob Job(m_pStorage.get(), "preloaded", false);
	Configure(Job, 2, 1, 0);
	Job.Run();
	ASSERT_NE(Job.m_Image.m_pData, nullptr);
	EXPECT_EQ(Job.m_Image.m_pData[0], First);
}

TEST_F(MapImageStream, CancelDuringReadDoesNotPublishAndAllowsReuse)
{
	ASSERT_NO_FATAL_FAILURE(Prepare(64, 32));
	CMapImageDecodeJob Job(m_pStorage.get(), "cancel", false);
	Configure(Job, 64, 32, 16);
	m_Operations.m_pAbort = &Job;
	Job.Run();
	EXPECT_EQ(Job.State(), IJob::STATE_ABORTED);
	EXPECT_EQ(Job.m_Image.m_pData, nullptr);
	m_Operations.m_pAbort = nullptr;
	CMapImageDecodeJob Retry(m_pStorage.get(), "retry", false);
	Configure(Retry, 64, 32, 16);
	Retry.Run();
	EXPECT_NE(Retry.m_Image.m_pData, nullptr);
}

TEST_F(MapImageStream, ChecksumErrorRejectsPixelsWithoutWholeBlockRetry)
{
	ASSERT_NO_FATAL_FAILURE(Prepare(64, 32));
	m_Operations.m_Corrupt = true;
	const int Allocations = m_Operations.m_Allocations;
	CMapImageDecodeJob Job(m_pStorage.get(), "corrupt", false);
	Configure(Job, 64, 32, 16);
	Job.Run();
	EXPECT_EQ(Job.m_Image.m_pData, nullptr);
	EXPECT_EQ(m_Operations.m_Allocations, Allocations);
}

TEST(MapImageDecode, EmbeddedPixelsOutliveTheWorkerReader)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	const std::array<unsigned char, 8> aPixels = {10, 20, 30, 255, 1, 2, 3, 0};
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(pStorage.get(), "images.map"));
	const int Index = Writer.AddData(aPixels.size(), aPixels.data());
	Writer.Finish();

	CMapImageDecodeJob Job(pStorage.get(), "map image", false);
	Job.m_pEmbeddedMap = std::make_shared<CDataFileReader>();
	Job.m_MapPath = "images.map";
	Job.m_MapDataIndex = Index;
	Job.m_Image.m_Width = 2;
	Job.m_Image.m_Height = 1;
	Job.m_Image.m_Format = CImageInfo::FORMAT_RGBA;
	Job.Run();
	Job.m_pEmbeddedMap.reset();
	ASSERT_NE(Job.m_Image.m_pData, nullptr);
	EXPECT_EQ(mem_comp(Job.m_Image.m_pData, aPixels.data(), aPixels.size()), 0);
}

TEST(MapImageDecode, MaxDimensionScalesEmbeddedImageInWorker)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	std::array<unsigned char, 8 * 4 * 4> aPixels{};
	for(size_t i = 0; i < aPixels.size(); i += 4)
	{
		aPixels[i] = (unsigned char)i;
		aPixels[i + 3] = 255;
	}
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(pStorage.get(), "scaled.map"));
	const int Index = Writer.AddData(aPixels.size(), aPixels.data());
	Writer.Finish();

	CMapImageDecodeJob Job(pStorage.get(), "map image", false);
	Job.m_pEmbeddedMap = std::make_shared<CDataFileReader>();
	Job.m_MapPath = "scaled.map";
	Job.m_MapDataIndex = Index;
	Job.m_Image.m_Width = 8;
	Job.m_Image.m_Height = 4;
	Job.m_Image.m_Format = CImageInfo::FORMAT_RGBA;
	Job.m_MaxDimension = 4;
	Job.Run();
	ASSERT_NE(Job.m_Image.m_pData, nullptr);
	EXPECT_EQ(Job.m_Image.m_Width, 4);
	EXPECT_EQ(Job.m_Image.m_Height, 2);
	EXPECT_EQ(Job.m_Image.DataSize(), 4 * 2 * 4);
}

TEST(MapImageDecode, ProcessedMapBlocksUseTheMapReader)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(pStorage.get(), "processed.map"));
	const unsigned char Pixel = 1;
	const int Index = Writer.AddData(sizeof(Pixel), &Pixel);
	Writer.Finish();

	CDataFileReader Reader;
	ASSERT_TRUE(Reader.Open(pStorage.get(), "processed.map", IStorage::TYPE_SAVE));
	Reader.AddDataProcessor(Index, [](void *pData, size_t Size) {
		*static_cast<unsigned char *>(pData) = 2;
		return std::make_pair(pData, Size);
	});
	std::vector<unsigned char> vCompressed;
	EXPECT_FALSE(Reader.ReadCompressedData(Index, vCompressed));
	const auto *pPixel = static_cast<unsigned char *>(Reader.GetData(Index));
	ASSERT_NE(pPixel, nullptr);
	EXPECT_EQ(*pPixel, 2);
}

TEST(MapImageDecode, QuadOnlyTextureDimensionIsCappedAt4096)
{
	// 未配置时巨型 quad 背景也必须有上限；调用方配置只能收紧不能放宽。
	EXPECT_EQ(MapImageQuadMaxDimension(0), 4096);
	EXPECT_EQ(MapImageQuadMaxDimension(-1), 4096);
	EXPECT_EQ(MapImageQuadMaxDimension(2048), 2048);
	EXPECT_EQ(MapImageQuadMaxDimension(8192), 4096);
}

TEST(MapImageDecode, EmbeddedBlockWithProcessorFallsBackToProcessedPixels)
{
	// 数据块存在处理器时，原始压缩字节不能直接解压（那会绕过处理器语义），
	// 解码任务必须回退到 GetData 路径并使用处理器变换后的像素。
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	const std::array<unsigned char, 4> aPixels = {10, 20, 30, 255};
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(pStorage.get(), "processed-image.map"));
	const int Index = Writer.AddData(aPixels.size(), aPixels.data());
	Writer.Finish();

	auto pReader = std::make_shared<CDataFileReader>();
	ASSERT_TRUE(pReader->Open(pStorage.get(), "processed-image.map", IStorage::TYPE_SAVE));
	pReader->AddDataProcessor(Index, [](void *pData, size_t) {
		*static_cast<unsigned char *>(pData) = 2;
		return std::make_pair(pData, size_t{4});
	});
	std::vector<unsigned char> vCompressed;
	EXPECT_FALSE(pReader->ReadCompressedData(Index, vCompressed));

	CMapImageDecodeJob Job(pStorage.get(), "map image", false);
	Job.m_pEmbeddedMap = pReader;
	Job.m_MapDataIndex = Index;
	Job.m_Image.m_Width = 1;
	Job.m_Image.m_Height = 1;
	Job.m_Image.m_Format = CImageInfo::FORMAT_RGBA;
	Job.Run();
	ASSERT_NE(Job.m_Image.m_pData, nullptr);
	EXPECT_EQ(Job.m_Image.m_pData[0], 2);
}

TEST(MapImageDecode, TruncatedEmbeddedPixelsProduceNoUploadableImage)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(pStorage.get(), "short-image.map"));
	const std::array<unsigned char, 3> aPixels = {1, 2, 3};
	const int Index = Writer.AddData(aPixels.size(), aPixels.data());
	Writer.Finish();

	CMapImageDecodeJob Job(pStorage.get(), "map image", false);
	Job.m_pEmbeddedMap = std::make_shared<CDataFileReader>();
	Job.m_MapPath = "short-image.map";
	Job.m_MapDataIndex = Index;
	Job.m_Image.m_Width = 1;
	Job.m_Image.m_Height = 1;
	Job.m_Image.m_Format = CImageInfo::FORMAT_RGBA;
	Job.Run();
	EXPECT_EQ(Job.m_Image.m_pData, nullptr);
}

TEST(MapImageDecode, ExternalRgbPngIsReadyForAMoveOnlyRgbaUpload)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	std::array<uint8_t, 3> aPixel = {20, 30, 40};
	CImageInfo Image;
	Image.m_Width = Image.m_Height = 1;
	Image.m_Format = CImageInfo::FORMAT_RGB;
	Image.m_pData = aPixel.data();
	IOHANDLE File = pStorage->OpenFile("rgb.png", IOFLAG_WRITE, IStorage::TYPE_SAVE);
	ASSERT_NE(File, nullptr);
	ASSERT_TRUE(CImageLoader::SavePng(File, "rgb.png", Image));

	CMapImageDecodeJob Job(pStorage.get(), "rgb.png", false);
	Job.Run();
	ASSERT_EQ(Job.m_Image.m_Format, CImageInfo::FORMAT_RGBA);
	ASSERT_NE(Job.m_Image.m_pData, nullptr);
	EXPECT_EQ(mem_comp(Job.m_Image.m_pData, aPixel.data(), aPixel.size()), 0);
	EXPECT_EQ(Job.m_Image.m_pData[3], 255);
}

TEST(MapImageDecode, EmptyPreparationDoesNotSubmitAJob)
{
	const auto Start = TryStartMapImageDecode(
		[] { return std::shared_ptr<CMapImageDecodeJob>{}; },
		[](const auto &) {
			ADD_FAILURE() << "An empty preparation should not enter the queue";
			return false;
		});
	EXPECT_EQ(Start.m_Result, SMapImageDecodeStart::EResult::NO_JOB);
	EXPECT_FALSE(Start.m_pJob);
}

TEST(MapImageDecode, AllocationFailureBeforeSubmissionLeavesNoJobToWaitFor)
{
	const auto Start = TryStartMapImageDecode(
		[]() -> std::shared_ptr<CMapImageDecodeJob> { throw std::bad_alloc(); },
		[](const auto &) {
			ADD_FAILURE() << "No job should be submitted when preparation fails";
			return false;
		});
	EXPECT_EQ(Start.m_Result, SMapImageDecodeStart::EResult::RESOURCE_FAILED);
	EXPECT_FALSE(Start.m_pJob);
}

TEST(MapImageDecode, ClosedPoolRejectsAndReleasesDecodeJob)
{
	CJobPool Pool;
	std::weak_ptr<CMapImageDecodeJob> pCandidate;
	const auto Start = TryStartMapImageDecode(
		[&] {
			auto pJob = std::make_shared<CMapImageDecodeJob>(nullptr, "map image", false);
			pCandidate = pJob;
			return pJob;
		},
		[&](const auto &pJob) { return Pool.TryAdd(pJob); });
	EXPECT_EQ(Start.m_Result, SMapImageDecodeStart::EResult::REJECTED);
	EXPECT_FALSE(Start.m_pJob);
	EXPECT_TRUE(pCandidate.expired());
}

TEST(MapImageDecode, SubmissionCapacityFailureReleasesDecodeJob)
{
	std::weak_ptr<CMapImageDecodeJob> pCandidate;
	const auto Start = TryStartMapImageDecode(
		[&] {
			auto pJob = std::make_shared<CMapImageDecodeJob>(nullptr, "map image", false);
			pCandidate = pJob;
			return pJob;
		},
		[](const auto &) -> bool { throw std::length_error("decode queue"); });
	EXPECT_EQ(Start.m_Result, SMapImageDecodeStart::EResult::RESOURCE_FAILED);
	EXPECT_FALSE(Start.m_pJob);
	EXPECT_TRUE(pCandidate.expired());
}

TEST(MapImageDecode, AcceptedJobIsReturnedToTheCaller)
{
	std::shared_ptr<CMapImageDecodeJob> pAccepted;
	const auto Start = TryStartMapImageDecode(
		[] { return std::make_shared<CMapImageDecodeJob>(nullptr, "map image", false); },
		[&](const auto &pJob) {
			pAccepted = pJob;
			return true;
		});
	EXPECT_EQ(Start.m_Result, SMapImageDecodeStart::EResult::STARTED);
	ASSERT_TRUE(Start.m_pJob);
	EXPECT_EQ(Start.m_pJob, pAccepted);
}
