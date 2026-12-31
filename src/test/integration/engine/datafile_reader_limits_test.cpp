#include <base/bytes.h>

#include <engine/shared/datafile.h>

#include <gtest/gtest.h>
#include <test/support/datafile_reader_operations.h>
#include <test/support/datafile_wire_fixture.h>
#include <test/test.h>

#include <array>
#include <cstdlib>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

namespace
{
	// 使用 zlib 的无压缩级别，稳定生成略大于输出且跨越多个读取分片的 v4 数据块。
	class CStoredBlockOperations : public CDataFileWriter::IOperations
	{
		bool Compress(void *pOutput, unsigned long &OutputSize, const void *pInput, unsigned long InputSize, int) override
		{
			return IOperations::Compress(pOutput, OutputSize, pInput, InputSize, 0);
		}
	};

	class CShortReadOperations : public CTestDatafileReaderOperations
	{
	public:
		int m_ShortReadAt = -1;

		unsigned Read(IOHANDLE File, void *pData, unsigned Size) noexcept override
		{
			return CTestDatafileReaderOperations::Read(File, pData, Size && m_Reads + 1 == m_ShortReadAt ? Size - 1 : Size);
		}
	};

	class DatafileReaderLimits : public ::testing::Test
	{
	protected:
		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage;
		CShortReadOperations m_Operations;
		std::vector<unsigned char> m_vLarge;
		CDataFileReader m_Reader;
		int m_ProcessorCalls = 0;
		void SetUp() override
		{
			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			CDataFileWriter Writer;
			ASSERT_TRUE(Writer.Open(m_pStorage.get(), "small.map"));
			const std::array<unsigned char, 8> aData{1, 2, 3, 4, 5, 6, 7, 8};
			ASSERT_EQ(Writer.AddData(aData.size(), aData.data()), 0);
			ASSERT_EQ(Writer.AddDataString("safe"), 1);
			ASSERT_TRUE(Writer.Finish());
		}
		void WriteLarge()
		{
			m_vLarge.resize(600 * 1024);
			for(size_t Index = 0; Index < m_vLarge.size(); ++Index)
				m_vLarge[Index] = static_cast<unsigned char>(Index + Index / 251);
			CStoredBlockOperations Operations;
			CDataFileWriter Writer(&Operations);
			ASSERT_TRUE(Writer.Open(m_pStorage.get(), "small.map"));
			ASSERT_EQ(Writer.AddData(m_vLarge.size(), m_vLarge.data()), 0);
			ASSERT_EQ(Writer.AddDataString("safe"), 1);
			ASSERT_TRUE(Writer.Finish());
		}
		bool Open()
		{
			return m_Reader.Open(m_pStorage.get(), "small.map", IStorage::TYPE_SAVE, nullptr, &m_Operations);
		}
		void SetBudget(size_t Budget)
		{
			m_Reader.AddDataProcessor(0, Budget, [this](void *pData, size_t Size, const std::function<bool()> &) {
				++m_ProcessorCalls;
				return std::make_pair(pData, Size);
			});
		}
	};
}

TEST_F(DatafileReaderLimits, NormalOperationsPreserveHashSizeAndLazyPayload)
{
	CDataFileReader Native;
	ASSERT_TRUE(Native.Open(m_pStorage.get(), "small.map", IStorage::TYPE_SAVE));
	ASSERT_TRUE(Open());
	EXPECT_EQ(m_Reader.Size(), Native.Size());
	EXPECT_EQ(m_Reader.Crc(), Native.Crc());
	const int Reads = m_Operations.m_Reads;
	EXPECT_STREQ(m_Reader.GetDataString(1), "safe");
	EXPECT_GT(m_Operations.m_Reads, Reads);
	EXPECT_EQ(m_Operations.m_RejectedAllocations, 0);
}

TEST_F(DatafileReaderLimits, UnrepresentableReportedLengthsRejectBeforeHashingAndCanRetry)
{
	m_Operations.m_OverrideLength = true;
	for(const int64_t Length : std::array<int64_t, 3>{-1, 35, (int64_t)std::numeric_limits<int>::max() + 1})
	{
		SCOPED_TRACE(Length);
		m_Operations.m_Length = Length;
		EXPECT_FALSE(Open());
		EXPECT_FALSE(m_Reader.IsOpen());
		EXPECT_EQ(m_Operations.m_Reads, 0);
		EXPECT_EQ(m_Operations.m_Allocations, 0);
	}
	m_Operations.m_OverrideLength = false;
	ASSERT_TRUE(Open());
	EXPECT_STREQ(m_Reader.GetDataString(1), "safe");
}

TEST_F(DatafileReaderLimits, ActualBytesDetermineIdentityWhenReportedLengthShrinks)
{
	CDataFileReader Native;
	ASSERT_TRUE(Native.Open(m_pStorage.get(), "small.map", IStorage::TYPE_SAVE));
	m_Operations.m_OverrideLength = true;
	m_Operations.m_Length = std::numeric_limits<int>::max();
	ASSERT_TRUE(Open());
	EXPECT_EQ(m_Reader.Size(), Native.Size());
	EXPECT_EQ(m_Reader.Crc(), Native.Crc());
	EXPECT_STREQ(m_Reader.GetDataString(1), "safe");
}

TEST_F(DatafileReaderLimits, ImpossibleReadCountFailsBeforeHashingUnwrittenBytes)
{
	m_Operations.m_InvalidReadCount = true;
	EXPECT_FALSE(Open());
	EXPECT_FALSE(m_Reader.IsOpen());
	EXPECT_EQ(m_Operations.m_Allocations, 0);
	m_Operations.m_InvalidReadCount = false;
	EXPECT_TRUE(Open());
}

TEST_F(DatafileReaderLimits, ShortHeaderReadFailsAndCanReopen)
{
	m_Operations.m_MaxRead = 8;
	EXPECT_FALSE(Open());
	EXPECT_FALSE(m_Reader.IsOpen());
	m_Operations.m_MaxRead = std::numeric_limits<unsigned>::max();
	EXPECT_TRUE(Open());
}

TEST_F(DatafileReaderLimits, OpenDoesNotScanFileIdentityUntilRequested)
{
	CDataFileReader Native;
	ASSERT_TRUE(Native.Open(m_pStorage.get(), "small.map", IStorage::TYPE_SAVE));
	ASSERT_TRUE(Open());
	const int ReadsAfterOpen = m_Operations.m_Reads;
	EXPECT_EQ(m_Reader.Size(), Native.Size());
	// Open 只读头部与元数据，不扫描整文件：取字符串载荷只增加一次数据读取，
	// 不得因为计算身份而把全部字节重新读一遍（巨型映射同步扫描曾卡住编辑器主线程数秒）。
	EXPECT_STREQ(m_Reader.GetDataString(1), "safe");
	EXPECT_EQ(m_Operations.m_Reads, ReadsAfterOpen + 1);
	const unsigned Crc = m_Reader.Crc();
	EXPECT_GT(m_Operations.m_Reads, ReadsAfterOpen + 1);
	// 身份在第一次请求时同时算出 SHA-256 与 CRC，之后重复请求不再读盘。
	const int ReadsAfterIdentity = m_Operations.m_Reads;
	EXPECT_EQ(m_Reader.Crc(), Crc);
	EXPECT_EQ(sha256_comp(m_Reader.Sha256(), Native.Sha256()), 0);
	EXPECT_EQ(Crc, Native.Crc());
	EXPECT_EQ(m_Operations.m_Reads, ReadsAfterIdentity);
}

TEST_F(DatafileReaderLimits, CanceledIdentityScanDoesNotPublishAPrefixOrDisturbLaterReads)
{
	ASSERT_NO_FATAL_FAILURE(WriteLarge());
	ASSERT_TRUE(Open());
	CDataFileReader Native;
	ASSERT_TRUE(Native.Open(m_pStorage.get(), "small.map", IStorage::TYPE_SAVE));
	const int Before = m_Operations.m_Reads;
	EXPECT_FALSE(m_Reader.PrepareIdentity([&] { return m_Operations.m_Reads > Before; }));
	EXPECT_EQ(m_Operations.m_Reads, Before + 1);
	EXPECT_STREQ(m_Reader.GetDataString(1), "safe");
	ASSERT_TRUE(m_Reader.PrepareIdentity([] { return false; }));
	const int Complete = m_Operations.m_Reads;
	EXPECT_EQ(m_Reader.Crc(), Native.Crc());
	EXPECT_EQ(sha256_comp(m_Reader.Sha256(), Native.Sha256()), 0);
	EXPECT_EQ(m_Operations.m_Reads, Complete);
}

TEST_F(DatafileReaderLimits, CanceledInflateRetainsTheProcessorForACompleteRetry)
{
	ASSERT_NO_FATAL_FAILURE(WriteLarge());
	ASSERT_TRUE(Open());
	SetBudget(m_vLarge.size());
	const int Before = m_Operations.m_Reads;
	EXPECT_FALSE(m_Reader.PrepareData(0, [&] { return m_Operations.m_Reads > Before + 1; }));
	EXPECT_EQ(m_Operations.m_Reads, Before + 2);
	EXPECT_EQ(m_ProcessorCalls, 0);
	EXPECT_FALSE(m_Reader.IsDataFailed(0));
	EXPECT_EQ(m_Reader.GetDataSize(0), static_cast<int>(m_vLarge.size()));
	ASSERT_TRUE(m_Reader.PrepareData(0, [] { return false; }));
	ASSERT_NE(m_Reader.GetData(0), nullptr);
	EXPECT_EQ(mem_comp(m_Reader.GetData(0), m_vLarge.data(), m_vLarge.size()), 0);
	EXPECT_EQ(m_ProcessorCalls, 1);
}

TEST_F(DatafileReaderLimits, OneHighlyCompressedInputCanStopBetweenOutputSlices)
{
	m_vLarge.assign(2 * 1024 * 1024, 0);
	// 此用例验证已分配输出的分段中止，保留其他用例的默认分配上限。
	m_Operations.m_MaxAllocation = m_vLarge.size();
	m_vLarge.back() = 173;
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(m_pStorage.get(), "small.map"));
	ASSERT_EQ(Writer.AddData(m_vLarge.size(), m_vLarge.data()), 0);
	ASSERT_TRUE(Writer.Finish());
	ASSERT_TRUE(Open());
	ASSERT_LT(m_Reader.GetStoredDataSize(0), 256 * 1024);
	const int Reads = m_Operations.m_Reads;
	int ChecksWithData = 0;
	EXPECT_FALSE(m_Reader.PrepareData(0, [&] {
		return m_Operations.m_Reads > Reads && ++ChecksWithData >= 2;
	}));
	EXPECT_EQ(m_Operations.m_Reads, Reads + 1);
	EXPECT_EQ(m_Operations.m_RejectedAllocations, 0);
	EXPECT_EQ(ChecksWithData, 2);
	EXPECT_FALSE(m_Reader.IsDataFailed(0));
	ASSERT_TRUE(m_Reader.PrepareData(0, [] { return false; }));
	ASSERT_NE(m_Reader.GetData(0), nullptr);
	EXPECT_EQ(mem_comp(m_Reader.GetData(0), m_vLarge.data(), m_vLarge.size()), 0);
}

TEST_F(DatafileReaderLimits, CancellationDuringProcessingDropsOutputAndKeepsOriginalLength)
{
	ASSERT_TRUE(Open());
	m_Reader.AddDataProcessor(0, [this](void *pData, size_t Size, const std::function<bool()> &Cancelled) {
		++m_ProcessorCalls;
		if(Cancelled && Cancelled())
			return std::make_pair(pData, Size - 1);
		return std::make_pair(pData, Size);
	});
	EXPECT_EQ(m_Reader.PrepareData(0, [this] { return m_ProcessorCalls == 1; }), nullptr);
	EXPECT_FALSE(m_Reader.IsDataFailed(0));
	EXPECT_EQ(m_Reader.GetDataSize(0), 8);
	const auto *pData = static_cast<unsigned char *>(m_Reader.GetData(0));
	ASSERT_NE(pData, nullptr);
	EXPECT_EQ(pData[7], 8);
	EXPECT_EQ(m_ProcessorCalls, 2);
	EXPECT_EQ(m_Reader.GetData(0), pData);
}

TEST_F(DatafileReaderLimits, NestedProcessorCanReadOtherBlocksButCannotSeeItsOwnUnfinishedData)
{
	ASSERT_TRUE(Open());
	m_Reader.AddDataProcessor(0, [this](void *pData, size_t Size, const std::function<bool()> &) {
		++m_ProcessorCalls;
		EXPECT_EQ(m_Reader.GetData(0), nullptr);
		EXPECT_STREQ(m_Reader.GetDataString(1), "safe");
		return std::make_pair(pData, Size);
	});
	ASSERT_NE(m_Reader.GetData(0), nullptr);
	EXPECT_EQ(m_ProcessorCalls, 1);
	EXPECT_FALSE(m_Reader.IsDataFailed(0));
}

TEST_F(DatafileReaderLimits, IdentityScanFailureIsNotCachedAndCanRetry)
{
	CDataFileReader Native;
	ASSERT_TRUE(Native.Open(m_pStorage.get(), "small.map", IStorage::TYPE_SAVE));
	ASSERT_TRUE(Open());
	m_Operations.m_InvalidReadCount = true;
	EXPECT_EQ(m_Reader.Crc(), 0u);
	EXPECT_EQ(sha256_comp(m_Reader.Sha256(), SHA256_DIGEST{}), 0);
	m_Operations.m_InvalidReadCount = false;
	EXPECT_EQ(m_Reader.Crc(), Native.Crc());
	EXPECT_EQ(sha256_comp(m_Reader.Sha256(), Native.Sha256()), 0);
}

TEST_F(DatafileReaderLimits, MoveRetainsExternalOperationsForLazyData)
{
	CDataFileReader Destination;
	{
		CDataFileReader Source;
		ASSERT_TRUE(Source.Open(m_pStorage.get(), "small.map", IStorage::TYPE_SAVE, nullptr, &m_Operations));
		Destination = std::move(Source);
		EXPECT_FALSE(Source.IsOpen());
	}
	const int Reads = m_Operations.m_Reads;
	EXPECT_STREQ(Destination.GetDataString(1), "safe");
	EXPECT_GT(m_Operations.m_Reads, Reads);
}

TEST_F(DatafileReaderLimits, LegacyVersionFourSizeRepairKeepsExistingPayload)
{
	std::array<int, 9> aHeader{};
	ASSERT_NO_FATAL_FAILURE(ReadDatafileFixtureHeader(m_pStorage.get(), "small.map", aHeader));
	ASSERT_EQ(aHeader[1], 4);
	const int SizeTable = aHeader[6] * sizeof(int);
	ASSERT_NO_FATAL_FAILURE(PatchDatafileFixtureWord(m_pStorage.get(), "small.map", 2 * sizeof(int), aHeader[2] - SizeTable));
	ASSERT_NO_FATAL_FAILURE(PatchDatafileFixtureWord(m_pStorage.get(), "small.map", 3 * sizeof(int), aHeader[3] - SizeTable));
	ASSERT_TRUE(Open());
	EXPECT_STREQ(m_Reader.GetDataString(1), "safe");
}

TEST_F(DatafileReaderLimits, InputBeyondBudgetFailsBeforeRawReadsAllocationsOrProcessor)
{
	ASSERT_TRUE(Open());
	SetBudget(7);
	const int Reads = m_Operations.m_Reads;
	EXPECT_EQ(m_Reader.GetData(0), nullptr);
	EXPECT_EQ(m_Operations.m_Reads, Reads);
	EXPECT_EQ(m_Operations.m_Allocations, 0);
	EXPECT_EQ(m_ProcessorCalls, 0);
	EXPECT_STREQ(m_Reader.GetDataString(1), "safe");
}

TEST_F(DatafileReaderLimits, ExactInputBudgetAllowsDataAndCachesProcessedResult)
{
	ASSERT_TRUE(Open());
	SetBudget(8);
	const auto *pBytes = static_cast<const unsigned char *>(m_Reader.GetData(0));
	ASSERT_NE(pBytes, nullptr);
	EXPECT_EQ(pBytes[7], 8);
	EXPECT_EQ(m_Reader.GetDataSize(0), 8);
	EXPECT_EQ(m_Reader.GetData(0), pBytes);
	EXPECT_EQ(m_ProcessorCalls, 1);
}

TEST_F(DatafileReaderLimits, InputBudgetFailureIsStickyAcrossUnload)
{
	ASSERT_TRUE(Open());
	SetBudget(0);
	EXPECT_EQ(m_Reader.GetDataSize(0), 8);
	ASSERT_EQ(m_Reader.GetData(0), nullptr);
	EXPECT_EQ(m_Reader.GetDataSize(0), 0);
	m_Reader.UnloadData(0);
	EXPECT_EQ(m_Reader.GetDataSwapped(0), nullptr);
	EXPECT_EQ(m_Reader.GetDataSize(0), 0);
	EXPECT_EQ(m_Operations.m_Allocations, 0);
	EXPECT_EQ(m_ProcessorCalls, 0);
}

TEST_F(DatafileReaderLimits, ReopenDiscardsTheOldProcessorBudget)
{
	ASSERT_TRUE(Open());
	SetBudget(1);
	ASSERT_EQ(m_Reader.GetData(0), nullptr);
	m_Reader.Close();
	ASSERT_TRUE(Open());
	ASSERT_NE(m_Reader.GetData(0), nullptr);
	EXPECT_EQ(m_Reader.GetDataSize(0), 8);
	EXPECT_EQ(m_ProcessorCalls, 0);
}

TEST_F(DatafileReaderLimits, ExistingProcessorEntryHasNoImplicitInputLimit)
{
	ASSERT_TRUE(Open());
	m_Reader.AddDataProcessor(0, [this](void *pData, size_t Size, const std::function<bool()> &) {
		++m_ProcessorCalls;
		return std::make_pair(pData, Size);
	});
	EXPECT_NE(m_Reader.GetData(0), nullptr);
	EXPECT_EQ(m_ProcessorCalls, 1);
}

TEST_F(DatafileReaderLimits, VersionThreeRawBlocksUseTheirFileLengthForInputBudget)
{
	// v3: 36 字节头、一个 4 字节 offset、8 字节未压缩数据，无 sizes 表。
	std::array<int, 12> aWords{0, 3, 32, 24, 0, 0, 1, 0, 8, 0, 5, 6};
#if defined(CONF_ARCH_ENDIAN_BIG)
	swap_endian(aWords.data(), sizeof(int), aWords.size());
#endif
	mem_copy(aWords.data(), "DATA", 4);
	IOHANDLE File = m_pStorage->OpenFile("raw.map", IOFLAG_WRITE, IStorage::TYPE_SAVE);
	ASSERT_NE(File, nullptr);
	const auto Written = io_write(File, aWords.data(), sizeof(aWords));
	const int Closed = io_close(File);
	ASSERT_EQ(Written, sizeof(aWords));
	ASSERT_EQ(Closed, 0);
	ASSERT_TRUE(m_Reader.Open(m_pStorage.get(), "raw.map", IStorage::TYPE_SAVE, nullptr, &m_Operations));
	SetBudget(7);
	const int Reads = m_Operations.m_Reads;
	EXPECT_EQ(m_Reader.GetDataSize(0), 8);
	EXPECT_EQ(m_Reader.GetData(0), nullptr);
	EXPECT_EQ(m_Reader.GetDataSize(0), 0);
	EXPECT_EQ(m_Operations.m_Reads, Reads);
	EXPECT_EQ(m_Operations.m_Allocations, 0);
	m_Reader.Close();
	ASSERT_TRUE(m_Reader.Open(m_pStorage.get(), "raw.map", IStorage::TYPE_SAVE, nullptr, &m_Operations));
	SetBudget(8);
	EXPECT_NE(m_Reader.GetDataSwapped(0), nullptr);
	EXPECT_EQ(m_Reader.GetDataSize(0), 8);
	EXPECT_EQ(m_ProcessorCalls, 1);
}

TEST_F(DatafileReaderLimits, ContradictoryHeaderFailsBeforeFullFileScan)
{
	std::array<int, 9> aHeader{};
	ASSERT_NO_FATAL_FAILURE(ReadDatafileFixtureHeader(m_pStorage.get(), "small.map", aHeader));
	ASSERT_NO_FATAL_FAILURE(PatchDatafileFixtureWord(m_pStorage.get(), "small.map", 8 * sizeof(int), aHeader[8] + 1));
	EXPECT_FALSE(Open());
	EXPECT_EQ(m_Operations.m_Reads, 1);
	EXPECT_FALSE(m_Reader.IsOpen());
}

TEST_F(DatafileReaderLimits, LargeBlocksFitWithOnlyOneFullOutputAllocationAndBoundedReads)
{
	ASSERT_NO_FATAL_FAILURE(WriteLarge());
	ASSERT_TRUE(Open());
	ASSERT_GT(m_Reader.GetStoredDataSize(0), static_cast<int>(m_vLarge.size()));
	m_Operations.m_MaxRead = 256 * 1024;
	m_Operations.m_MaxAllocation = m_vLarge.size();
	SetBudget(m_vLarge.size());
	const void *pData = m_Reader.GetData(0);
	ASSERT_NE(pData, nullptr);
	EXPECT_EQ(mem_comp(pData, m_vLarge.data(), m_vLarge.size()), 0);
	std::unique_ptr<void, decltype(&free)> pTaken(m_Reader.TakeData(0), free);
	ASSERT_EQ(pTaken.get(), pData);
	EXPECT_EQ(m_Reader.TakeData(0), nullptr);
	EXPECT_EQ(m_Reader.GetDataSize(0), static_cast<int>(m_vLarge.size()));
	const void *pReloaded = m_Reader.GetData(0);
	ASSERT_NE(pReloaded, nullptr);
	EXPECT_NE(pReloaded, pTaken.get());
	EXPECT_EQ(mem_comp(pReloaded, m_vLarge.data(), m_vLarge.size()), 0);
	EXPECT_EQ(m_ProcessorCalls, 2);
	EXPECT_EQ(m_Operations.m_RejectedAllocations, 0);
}

TEST_F(DatafileReaderLimits, NestedIdentityAndLazyReadDoNotRedirectRemainingChunks)
{
	ASSERT_NO_FATAL_FAILURE(WriteLarge());
	ASSERT_TRUE(Open());
	std::vector<unsigned char> vExpected, vConsumed;
	ASSERT_TRUE(m_Reader.ReadCompressedData(0, vExpected));
	int Chunks = 0;
	const bool Read = m_Reader.ReadCompressedDataChunked(0, [&](const unsigned char *pData, size_t Size) {
		vConsumed.insert(vConsumed.end(), pData, pData + Size);
		if(++Chunks == 1)
			(void)m_Reader.Crc();
		else if(Chunks == 2)
			EXPECT_STREQ(m_Reader.GetDataString(1), "safe");
		return true;
	});
	EXPECT_TRUE(Read);
	EXPECT_GE(Chunks, 3);
	EXPECT_EQ(vConsumed, vExpected);
	EXPECT_TRUE(m_Reader.CanReadCompressedData(0));
}

TEST_F(DatafileReaderLimits, RetryDeliversEachChunkOnlyOnceEvenIfCallbackReadsAnotherBlock)
{
	ASSERT_NO_FATAL_FAILURE(WriteLarge());
	ASSERT_TRUE(Open());
	std::vector<unsigned char> vExpected, vConsumed;
	ASSERT_TRUE(m_Reader.ReadCompressedData(0, vExpected));
	m_Operations.m_ShortReadAt = m_Operations.m_Reads + 2;
	int Retries = 0;
	const bool Read = m_Reader.ReadCompressedDataChunked(0, [&](const unsigned char *pData, size_t Size) {
		vConsumed.insert(vConsumed.end(), pData, pData + Size);
		return true;
	}, [&] {
		++Retries;
		return m_Reader.GetDataString(1) != nullptr;
	});
	EXPECT_TRUE(Read);
	EXPECT_EQ(Retries, 1);
	EXPECT_EQ(vConsumed, vExpected);
}

TEST_F(DatafileReaderLimits, MidStreamShortReadNeverPublishesPartialData)
{
	ASSERT_NO_FATAL_FAILURE(WriteLarge());
	ASSERT_TRUE(Open());
	SetBudget(m_vLarge.size());
	m_Operations.m_ShortReadAt = m_Operations.m_Reads + 2;
	EXPECT_EQ(m_Reader.GetData(0), nullptr);
	EXPECT_TRUE(m_Reader.IsDataFailed(0));
	EXPECT_EQ(m_Reader.TakeData(0), nullptr);
	m_Reader.UnloadData(0);
	const int Reads = m_Operations.m_Reads;
	EXPECT_EQ(m_Reader.GetData(0), nullptr);
	EXPECT_EQ(m_Operations.m_Reads, Reads);
	EXPECT_EQ(m_ProcessorCalls, 0);
	EXPECT_STREQ(m_Reader.GetDataString(1), "safe");
}

TEST_F(DatafileReaderLimits, RejectsWrongDecodedLengthAndMissingTrailerButAcceptsPadding)
{
	ASSERT_NO_FATAL_FAILURE(WriteLarge());
	ASSERT_TRUE(Open());
	const int Stored = m_Reader.GetStoredDataSize(0);
	m_Reader.Close();
	// 九个头字段、两个偏移字段，随后为两个解压长度。
	for(int Delta : {-1, 1, 0})
	{
		SCOPED_TRACE(Delta);
		ASSERT_NO_FATAL_FAILURE(PatchDatafileFixtureWord(m_pStorage.get(), "small.map", 11 * sizeof(int), static_cast<int>(m_vLarge.size()) + Delta));
		if(Delta == 0)
			ASSERT_NO_FATAL_FAILURE(PatchDatafileFixtureWord(m_pStorage.get(), "small.map", 10 * sizeof(int), Stored - 1));
		ASSERT_TRUE(Open());
		EXPECT_EQ(m_Reader.GetData(0), nullptr);
		EXPECT_TRUE(m_Reader.IsDataFailed(0));
		m_Reader.Close();
	}
	ASSERT_NO_FATAL_FAILURE(PatchDatafileFixtureWord(m_pStorage.get(), "small.map", 10 * sizeof(int), Stored + 1));
	ASSERT_TRUE(Open());
	const void *pData = m_Reader.GetData(0);
	ASSERT_NE(pData, nullptr);
	EXPECT_EQ(mem_comp(pData, m_vLarge.data(), m_vLarge.size()), 0);
}

TEST_F(DatafileReaderLimits, OutputAllocationFailureReleasesInputAndKeepsOtherBlocksReadable)
{
	ASSERT_NO_FATAL_FAILURE(WriteLarge());
	ASSERT_TRUE(Open());
	m_Operations.m_MaxAllocation = 256 * 1024;
	EXPECT_EQ(m_Reader.GetData(0), nullptr);
	EXPECT_TRUE(m_Reader.IsDataFailed(0));
	EXPECT_EQ(m_Operations.m_RejectedAllocations, 1);
	EXPECT_STREQ(m_Reader.GetDataString(1), "safe");
	m_Reader.Close();
	m_Operations.m_MaxAllocation = m_vLarge.size();
	ASSERT_TRUE(Open());
	EXPECT_NE(m_Reader.GetData(0), nullptr);
}

TEST_F(DatafileReaderLimits, LargeSwappedBlockKeepsItsOwnCopyThroughCompression)
{
	constexpr int Value = 0x12345678;
	std::vector<int> vValues(96 * 1024, Value);
	const size_t Bytes = vValues.size() * sizeof(int);
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(m_pStorage.get(), "swapped.map"));
	ASSERT_EQ(Writer.AddDataSwapped(Bytes, vValues.data()), 0);
	EXPECT_EQ(vValues.front(), Value);
	EXPECT_EQ(vValues.back(), Value);
	vValues.front() = vValues.back() = 0;
	ASSERT_EQ(Writer.AddDataString("next"), 1);
	ASSERT_TRUE(Writer.Finish());

	ASSERT_TRUE(m_Reader.Open(m_pStorage.get(), "swapped.map", IStorage::TYPE_SAVE));
	ASSERT_EQ(m_Reader.GetDataSize(0), static_cast<int>(Bytes));
	const auto *pValues = static_cast<const int *>(m_Reader.GetDataSwapped(0));
	ASSERT_NE(pValues, nullptr);
	EXPECT_EQ(pValues[0], Value);
	EXPECT_EQ(pValues[vValues.size() - 1], Value);
	EXPECT_STREQ(m_Reader.GetDataString(1), "next");
}
