#include <engine/client/backend/target_readback.h>
#include <engine/client/graphics_readback_completion.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>

#include <array>
#include <cstdlib>
#include <cstring>

namespace
{
	class CGraphicsReadbackCompletionTest : public testing::Test
	{
	protected:
		CSemaphore m_FirstSignal, m_SecondSignal;
		CImageInfo m_FirstImage, m_SecondImage;
		void SetUp() override
		{
			m_FirstImage.m_pData = static_cast<uint8_t *>(std::malloc(4));
			m_SecondImage.m_pData = static_cast<uint8_t *>(std::malloc(4));
			ASSERT_NE(m_FirstImage.m_pData, nullptr);
			ASSERT_NE(m_SecondImage.m_pData, nullptr);
			m_FirstImage.m_pData[0] = 31;
			m_SecondImage.m_pData[0] = 42;
		}
		void TearDown() override
		{
			m_FirstImage.Free();
			m_SecondImage.Free();
		}
	};
}

TEST_F(CGraphicsReadbackCompletionTest, ScopeCompletionSignalsOnceAndKeepsPixelsWithTheCaller)
{
	{
		CGraphicsReadbackCompletion Completion(&m_FirstImage, &m_FirstSignal);
		EXPECT_TRUE(Completion);
		EXPECT_EQ(m_FirstSignal.GetApproximateValue(), 0);
	}
	EXPECT_EQ(m_FirstSignal.GetApproximateValue(), 1);
	ASSERT_NE(m_FirstImage.m_pData, nullptr);
	EXPECT_EQ(m_FirstImage.m_pData[0], 31);
}

TEST_F(CGraphicsReadbackCompletionTest, MovingTheOwnerDoesNotPublishBeforeTheNewOwnerCompletes)
{
	{
		CGraphicsReadbackCompletion First(&m_FirstImage, &m_FirstSignal);
		CGraphicsReadbackCompletion Second(std::move(First));
		EXPECT_FALSE(First);
		First.Complete();
		EXPECT_EQ(m_FirstSignal.GetApproximateValue(), 0);
		EXPECT_EQ(Second.Image(), &m_FirstImage);
	}
	EXPECT_EQ(m_FirstSignal.GetApproximateValue(), 1);
}

TEST_F(CGraphicsReadbackCompletionTest, ReplacingAnOwnerAbortsItsOldOutputBeforeTakingTheNewOne)
{
	{
		CGraphicsReadbackCompletion First(&m_FirstImage, &m_FirstSignal);
		CGraphicsReadbackCompletion Second(&m_SecondImage, &m_SecondSignal);
		First = std::move(Second);
		EXPECT_FALSE(Second);
		EXPECT_EQ(m_FirstSignal.GetApproximateValue(), 1);
		EXPECT_EQ(m_FirstImage.m_pData, nullptr);
		EXPECT_EQ(m_SecondSignal.GetApproximateValue(), 0);
	}
	EXPECT_EQ(m_FirstSignal.GetApproximateValue(), 1);
	EXPECT_EQ(m_SecondSignal.GetApproximateValue(), 1);
	EXPECT_NE(m_SecondImage.m_pData, nullptr);
}

TEST_F(CGraphicsReadbackCompletionTest, RepeatedAbortPublishesOneFailureAndReleasesPartialPixels)
{
	{
		CGraphicsReadbackCompletion Completion(&m_FirstImage, &m_FirstSignal);
		Completion.Abort();
		Completion.Abort();
		Completion.Complete();
		EXPECT_FALSE(Completion);
	}
	EXPECT_EQ(m_FirstSignal.GetApproximateValue(), 1);
	EXPECT_EQ(m_FirstImage.m_pData, nullptr);
}

TEST_F(CGraphicsReadbackCompletionTest, CompletionWithoutASemaphorePreservesTheBorrowedImage)
{
	{
		CGraphicsReadbackCompletion Completion(&m_FirstImage, nullptr);
		EXPECT_TRUE(Completion);
		Completion.Complete();
		Completion.Abort();
		EXPECT_FALSE(Completion);
	}
	EXPECT_NE(m_FirstImage.m_pData, nullptr);
}

TEST_F(CGraphicsReadbackCompletionTest, ShutdownOwnershipTransferAndAbortDoNotNeedCppAllocation)
{
	bool Triggered;
	{
		CPredictionAllocationFailure Fault(0);
		CGraphicsReadbackCompletion First(&m_FirstImage, &m_FirstSignal);
		CGraphicsReadbackCompletion Second(std::move(First));
		Second.Abort();
		Triggered = Fault.Triggered();
	}
	EXPECT_FALSE(Triggered);
	EXPECT_EQ(m_FirstSignal.GetApproximateValue(), 1);
	EXPECT_EQ(m_FirstImage.m_pData, nullptr);
}

TEST(GraphicsTargetReadback, PublishesOnlyAfterTheFrameContainingTheTransferCompletes)
{
	CSemaphore Done;
	COwnedImage Image;
	CGraphicsTargetReadback Request;
	Request.Record({&Image.Image(), &Done}, 2, 1, true, 8);
	EXPECT_TRUE(Request.Recording());
	const uint8_t aPixels[] = {11, 21, 31, 41, 10, 20, 30, 40};
	int Invalidations = 0;
	const auto Complete = [&](size_t Index) {
		return Request.Complete(Index, aPixels, sizeof(aPixels), [&] { ++Invalidations; return true; });
	};
	ASSERT_TRUE(Complete(0));
	EXPECT_FALSE(Done.TryWait());
	Request.Submit(0);
	Request.Submit(1);
	ASSERT_TRUE(Complete(1));
	EXPECT_EQ(Invalidations, 0);
	EXPECT_EQ(Image.Image().m_pData, nullptr);
	EXPECT_FALSE(Done.TryWait());
	ASSERT_TRUE(Complete(0));
	EXPECT_TRUE(Done.TryWait());
	ASSERT_NE(Image.Image().m_pData, nullptr);
	const uint8_t aExpected[] = {31, 21, 11, 41, 30, 20, 10, 40};
	EXPECT_EQ(std::memcmp(Image.Image().m_pData, aExpected, sizeof(aExpected)), 0);
	EXPECT_FALSE(Request.Pending());
	EXPECT_TRUE(Complete(0));
	EXPECT_FALSE(Done.TryWait());
	EXPECT_EQ(Invalidations, 1);
}

TEST(GraphicsTargetReadback, CancelReleasesOutputButKeepsTheBufferUntilGpuCompletion)
{
	CSemaphore Done;
	COwnedImage Image;
	CGraphicsTargetReadback Request;
	Request.Record({&Image.Image(), &Done}, 1, 1, false, 4);
	Request.Cancel();
	EXPECT_TRUE(Done.TryWait());
	EXPECT_TRUE(Request.Recording());
	Request.Submit(2);
	ASSERT_TRUE(Image.AllocateRgba(1, 1));
	Image.Image().m_pData[0] = 17;
	EXPECT_TRUE(Request.Complete(2, nullptr, 0, [] { return false; }));
	EXPECT_FALSE(Request.Pending());
	EXPECT_FALSE(Done.TryWait());
	ASSERT_NE(Image.Image().m_pData, nullptr);
	EXPECT_EQ(Image.Image().m_pData[0], 17);
}

TEST(GraphicsTargetReadback, InvalidMappingAndTeardownSettleTheBorrowExactlyOnce)
{
	CSemaphore Done;
	COwnedImage Image;
	CGraphicsTargetReadback Request;
	const uint8_t aPixel[] = {7, 1, 2, 3};
	Request.Record({&Image.Image(), &Done}, 1, 1, false, 4);
	Request.Submit(1);
	EXPECT_FALSE(Request.Complete(1, aPixel, sizeof(aPixel), [] { return false; }));
	EXPECT_TRUE(Done.TryWait());
	EXPECT_FALSE(Request.Pending());
	EXPECT_EQ(Image.Image().m_pData, nullptr);
	Request.Record({&Image.Image(), &Done}, 1, 1, false, 4);
	Request.Submit(2);
	Request.Reset();
	Request.Reset();
	EXPECT_TRUE(Done.TryWait());
	EXPECT_FALSE(Done.TryWait());
	EXPECT_FALSE(Request.SubmittedImage());
	EXPECT_FALSE(Request.Pending());
}

TEST(GraphicsTargetReadback, OffscreenPixelAllocationFailureLeavesTheRequestEmptyAndAllowsRetry)
{
	const std::array<uint8_t, 4> aPixels{1, 2, 3, 4};
	CImageInfo Image;
	int AllocationAttempts = 0;
	EXPECT_TRUE(CompleteGraphicsTargetReadback(Image, aPixels.data(), 1, 1, aPixels.size(), aPixels.size(), readback_image::EChannels::RGBA,
		[&](size_t Bytes) -> void * {
			++AllocationAttempts;
			EXPECT_EQ(Bytes, aPixels.size());
			return nullptr;
		}));
	EXPECT_EQ(AllocationAttempts, 1);
	EXPECT_EQ(Image.m_pData, nullptr);
	EXPECT_EQ(Image.m_Format, CImageInfo::FORMAT_UNDEFINED);
	Image.Free();

	EXPECT_TRUE(CompleteGraphicsTargetReadback(Image, aPixels.data(), 1, 1, aPixels.size(), aPixels.size(), readback_image::EChannels::RGBA, std::malloc));
	if(Image.m_pData != nullptr)
		EXPECT_EQ(std::memcmp(Image.m_pData, aPixels.data(), aPixels.size()), 0);
	EXPECT_NE(Image.m_pData, nullptr);
	Image.Free();
}

TEST(GraphicsTargetReadback, OffscreenBgraReadbackDropsRowPaddingAndPreservesAlpha)
{
	const std::array<uint8_t, 12> aMappedPixels{3, 2, 1, 41, 255, 255, 255, 255, 7, 6, 5, 42};
	const std::array<uint8_t, 8> aExpected{1, 2, 3, 41, 5, 6, 7, 42};
	CImageInfo Image;
	EXPECT_TRUE(CompleteGraphicsTargetReadback(Image, aMappedPixels.data(), 1, 2, 8, aMappedPixels.size(), readback_image::EChannels::BGRA, std::malloc));
	EXPECT_EQ(Image.m_Width, 1u);
	EXPECT_EQ(Image.m_Height, 2u);
	EXPECT_EQ(Image.m_Format, CImageInfo::FORMAT_RGBA);
	EXPECT_NE(Image.m_pData, nullptr);

	size_t DataBytes = 0;
	EXPECT_TRUE(Image.DataSize(DataBytes));
	EXPECT_EQ(DataBytes, aExpected.size());
	if(Image.m_pData != nullptr && DataBytes == aExpected.size())
		EXPECT_EQ(std::memcmp(Image.m_pData, aExpected.data(), aExpected.size()), 0);
	Image.Free();
}

namespace
{
	struct STestTargetStorage
	{
		const uint8_t *m_pMapped = nullptr;
		size_t m_Capacity = 0;
	};
}

TEST(GraphicsTargetReadback, OneSubmissionPublishesBothRequestsEvenWhenAMappingFails)
{
	CSemaphore First, Second;
	COwnedImage Empty, Ready;
	const uint8_t aPaddedBgra[] = {3, 2, 1, 4, 92, 92, 92, 92, 7, 6, 5, 8};
	CGraphicsTargetReadbacks<STestTargetStorage> Transfers;
	auto &Invalid = Transfers.Next();
	Invalid.m_Request.Record({&Empty.Image(), &First}, 1, 1, false, 4);
	auto &Valid = Transfers.Next();
	Valid.m_Buffer = {aPaddedBgra, sizeof(aPaddedBgra)};
	Valid.m_Request.Record({&Ready.Image(), &Second}, 1, 2, true, 8);
	Transfers.Submit(0);
	EXPECT_TRUE(Transfers.SubmittedFor(0));
	EXPECT_FALSE(Transfers.Publish(0, [](const auto &) { return true; }));
	EXPECT_FALSE(Transfers.SubmittedFor(0));
	EXPECT_TRUE(First.TryWait());
	EXPECT_EQ(Empty.Image().m_pData, nullptr);
	ASSERT_TRUE(Second.TryWait());
	const uint8_t aExpected[] = {1, 2, 3, 4, 5, 6, 7, 8};
	ASSERT_NE(Ready.Image().m_pData, nullptr);
	EXPECT_EQ(std::memcmp(Ready.Image().m_pData, aExpected, sizeof(aExpected)), 0);
	EXPECT_TRUE(Transfers.Publish(0, [](const auto &) { return false; }));
	EXPECT_FALSE(First.TryWait());
	EXPECT_FALSE(Second.TryWait());
}

TEST(GraphicsTargetReadback, FailedFlushCancelsBothBorrowersButRetainsSubmittedStorageUntilItsFence)
{
	CSemaphore First, Second;
	COwnedImage Image1, Image2;
	const uint8_t aPixel[] = {7, 1, 2, 3};
	CGraphicsTargetReadbacks<STestTargetStorage> Transfers;
	auto &Submitted = Transfers.Next();
	Submitted.m_Buffer = {aPixel, sizeof(aPixel)};
	Submitted.m_Request.Record({&Image1.Image(), &First}, 1, 1, false, 4);
	Transfers.Submit(1);
	auto &Recording = Transfers.Next();
	Recording.m_Buffer = {aPixel, sizeof(aPixel)};
	Recording.m_Request.Record({&Image2.Image(), &Second}, 1, 1, false, 4);
	EXPECT_FALSE(Transfers.Flush([](const auto &) { return false; }));
	EXPECT_TRUE(First.TryWait());
	EXPECT_TRUE(Second.TryWait());
	EXPECT_TRUE(Transfers.SubmittedFor(1));
	EXPECT_TRUE(Recording.m_Request.Recording());
	int Released = 0;
	const auto Release = [&](auto &Buffer) {
		if(Buffer.m_Capacity)
			++Released;
		Buffer = {};
	};
	Transfers.Trim(5000, Release);
	EXPECT_EQ(Released, 0);
	Transfers.Submit(2);
	EXPECT_TRUE(Transfers.Publish(1, [](const auto &) { return false; }));
	Transfers.Trim(5001, Release);
	EXPECT_EQ(Released, 1);
	EXPECT_TRUE(Transfers.SubmittedFor(2));
	Transfers.Reset(Release);
	EXPECT_EQ(Released, 2);
	EXPECT_FALSE(Transfers.SubmittedFor(2));
	EXPECT_FALSE(First.TryWait());
	EXPECT_FALSE(Second.TryWait());
}

TEST(GraphicsTargetReadback, FailedUnmapDoesNotExposeAPartialImageOrSignalBeforeReturning)
{
	CSemaphore Done;
	COwnedImage Image;
	CGraphicsTargetReadback Request;
	Request.Record({&Image.Image(), &Done}, 2, 3, false, 8);
	EXPECT_FALSE(Request.Resolve([&](CImageInfo &Output, uint32_t Width, uint32_t Height, uint64_t RowBytes) {
		EXPECT_EQ(&Output, &Image.Image());
		EXPECT_EQ(Width, 2u);
		EXPECT_EQ(Height, 3u);
		EXPECT_EQ(RowBytes, 8u);
		EXPECT_TRUE(Image.AllocateRgba(Width, Height));
		EXPECT_FALSE(Done.TryWait());
		return false;
	}));
	EXPECT_TRUE(Done.TryWait());
	EXPECT_EQ(Image.Image().m_pData, nullptr);
	EXPECT_FALSE(Request.Pending());
	Request.Cancel();
	EXPECT_FALSE(Done.TryWait());
}

TEST(GraphicsTargetReadback, ReusesCompletedStorageWithoutStealingAnInFlightTransferOrRefreshingItsAge)
{
	CSemaphore Done;
	COwnedImage Image;
	const uint8_t aPixels[8] = {1, 2, 3, 4, 5, 6, 7, 8};
	CGraphicsTargetReadbacks<STestTargetStorage> Transfers;
	auto &First = Transfers.Next();
	First.m_Buffer = {aPixels, sizeof(aPixels)};
	First.m_LastFrame = 15;
	First.m_Request.Record({&Image.Image(), &Done}, 2, 1, false, 8);
	Transfers.Submit(3);
	auto &Second = Transfers.Next();
	Transfers.ReuseStorage(Second, 4);
	EXPECT_EQ(Second.m_Buffer.m_Capacity, 0u);
	ASSERT_TRUE(Transfers.Publish(3, [](const auto &) { return true; }));
	ASSERT_TRUE(Done.TryWait());
	Transfers.ReuseStorage(Second, 4);
	EXPECT_EQ(First.m_Buffer.m_Capacity, 0u);
	EXPECT_EQ(Second.m_Buffer.m_pMapped, &aPixels[0]);
	int Released = 0;
	const auto Release = [&](auto &Buffer) {
		++Released;
		Buffer = {};
	};
	Transfers.Trim(615, Release);
	EXPECT_EQ(Released, 0);
	Transfers.Trim(616, Release);
	EXPECT_EQ(Released, 1);
	EXPECT_EQ(Second.m_Buffer.m_Capacity, 0u);
}

TEST(FramePixelSamples, PublishesOnceWithoutExposingPendingData)
{
	CFramePixelSamples Samples;
	ColorRGBA Color(0, 0, 0, 0);
	const auto Sample = Samples.Request(ivec2(11, 17));
	EXPECT_EQ(Sample.m_Position, ivec2(11, 17));
	EXPECT_FALSE(Samples.Read(0, Color));
	EXPECT_FALSE(Samples.Read(Sample.m_Ticket, Color));
	EXPECT_EQ(Color.a, 0.f);
	EXPECT_TRUE(Sample.Pending());
	Sample.Publish(0, 128, 255);
	EXPECT_FALSE(Sample.Pending());
	Sample.Publish(255, 0, 0);
	ASSERT_TRUE(Samples.Read(Sample.m_Ticket, Color));
	EXPECT_FLOAT_EQ(Color.r, 0.f);
	EXPECT_FLOAT_EQ(Color.g, 128 / 255.f);
	EXPECT_FLOAT_EQ(Color.b, 1.f);
	EXPECT_FLOAT_EQ(Color.a, 1.f);
}

TEST(FramePixelSamples, LateFramesCannotOverwriteReusedSlotsOrSurviveReset)
{
	CFramePixelSamples Samples;
	ColorRGBA Color;
	const auto Old = Samples.Request({});
	auto Latest = Old;
	for(size_t i = 0; i < CFramePixelSamples::SLOT_COUNT; ++i)
		Latest = Samples.Request({});
	EXPECT_FALSE(Old.Pending());
	EXPECT_TRUE(Latest.Pending());
	Old.Publish(255, 0, 0);
	EXPECT_FALSE(Samples.Read(Old.m_Ticket, Color));
	EXPECT_FALSE(Samples.Read(Latest.m_Ticket, Color));
	Latest.Publish(0, 0, 0);
	ASSERT_TRUE(Samples.Read(Latest.m_Ticket, Color));
	EXPECT_FLOAT_EQ(Color.r, 0.f);
	const auto Pending = Samples.Request({});
	Samples.Reset();
	EXPECT_FALSE(Pending.Pending());
	Pending.Publish(255, 255, 255);
	EXPECT_FALSE(Samples.Read(Latest.m_Ticket, Color));
	EXPECT_FALSE(Samples.Read(Pending.m_Ticket, Color));
	EXPECT_NE(Samples.Request({}).m_Ticket, Old.m_Ticket);
}
