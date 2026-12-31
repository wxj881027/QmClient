#include <engine/gfx/frame_stream.h>

#include <gtest/gtest.h>

#include <vector>

TEST(GraphicsFrameOverlap, RetiresOnlyThePriorSubmissionAndNeverWaitsForTheOneJustIssued)
{
	graphics_memory::CFrameOverlap Frames;
	std::vector<uint64_t> vSlots{0, 0, 1};
	const auto Pending = [](uint64_t Ticket) { return Ticket; };
	EXPECT_FALSE(Frames.Submit(true, vSlots, 2, Pending));
	vSlots[0] = 2;
	EXPECT_EQ(Frames.Submit(true, vSlots, 0, Pending), 2u);
	vSlots[0] = 0;
	vSlots[1] = 3;
	EXPECT_FALSE(Frames.Submit(true, vSlots, 1, Pending));
	vSlots[1] = 4;
	EXPECT_FALSE(Frames.Submit(true, vSlots, 1, Pending));
	vSlots[2] = 5;
	EXPECT_EQ(Frames.Submit(true, vSlots, 2, Pending), 1u);
}

TEST(GraphicsFrameOverlap, ChangingPacingOrRebuildingTheSwapChainForgetsObsoleteTickets)
{
	graphics_memory::CFrameOverlap Frames;
	std::vector<uint64_t> vSlots{0, 0, 1};
	const auto Pending = [](uint64_t Ticket) { return Ticket; };
	EXPECT_FALSE(Frames.Submit(true, vSlots, 2, Pending));
	vSlots.resize(2);
	vSlots[1] = 2;
	EXPECT_FALSE(Frames.Submit(true, vSlots, 1, Pending));
	vSlots[1] = 3;
	vSlots[0] = 4;
	EXPECT_FALSE(Frames.Submit(true, vSlots, 0, Pending));
	vSlots[1] = 5;
	EXPECT_FALSE(Frames.Submit(false, vSlots, 1, Pending));
	vSlots[0] = 6;
	EXPECT_FALSE(Frames.Submit(true, vSlots, 0, Pending));
	vSlots[1] = 7;
	EXPECT_EQ(Frames.Submit(true, vSlots, 1, Pending), 0u);
}

TEST(GraphicsFrameStream, PacksVertexAndUniformWritesWithoutOverlappingTheDynamicDescriptor)
{
	graphics_memory::SStreamCursor Cursor{1024};
	EXPECT_EQ(Cursor.Reserve(11, 0, 4), 0u);
	EXPECT_EQ(Cursor.Reserve(16, 256, 64), 768u);
	EXPECT_EQ(Cursor.Reserve(16, 0, 4), 12u);
	EXPECT_EQ(Cursor.Reserve(89, 256, 64), 640u);
	EXPECT_FALSE(Cursor.Reserve(613, 0, 4));
	EXPECT_FALSE(Cursor.Reserve(257, 256, 64));
	EXPECT_FALSE(Cursor.Reserve(8, 256, 0));
	EXPECT_FALSE(Cursor.Reserve(8, 256, 6));
	EXPECT_EQ(Cursor.Reserve(612, 0, 4), 28u);
	EXPECT_FALSE(Cursor.Reserve(1, 256, 64));
	EXPECT_EQ(Cursor.m_VertexEnd, Cursor.m_UniformBegin);
}

TEST(GraphicsFrameStream, MixedTransfersAlignIndependentlyAndFlushOncePerPage)
{
	using TStream = graphics_memory::CFrameStream<int>;
	TStream Stream(2);
	size_t Offset;
	int Allocations = 0;
	const auto Allocate = [&](int &Id, size_t) {
		Id = ++Allocations;
		return true;
	};
	auto *pVertices = Stream.Reserve(73, 0, 16, Offset, Allocate);
	ASSERT_NE(pVertices, nullptr);
	EXPECT_EQ(Offset, 0u);
	EXPECT_EQ(Stream.Reserve(4, 0, 256, Offset, Allocate), pVertices);
	EXPECT_EQ(Offset, 256u);
	EXPECT_EQ(Stream.Reserve(12, 0, 24, Offset, Allocate), nullptr);
	EXPECT_EQ(Stream.Reserve(12, 0, 16, Offset, Allocate), pVertices);
	EXPECT_EQ(Offset, 272u);
	std::vector<size_t> vWrites;
	Stream.FlushWrites([&](int, size_t Start, size_t Bytes) { vWrites.insert(vWrites.end(), {Start, Bytes}); });
	EXPECT_EQ(vWrites, (std::vector<size_t>{0, 284}));
	EXPECT_EQ(Allocations, 1);
}

TEST(GraphicsFrameStream, IdleBudgetNeverReclaimsAnInFlightPageOrLimitsLargeTransfers)
{
	using TStream = graphics_memory::CFrameStream<int>;
	constexpr size_t Page = TStream::PAGE_SIZE;
	TStream Stream(2, Page);
	int Allocations = 0;
	const auto Reserve = [&](size_t Bytes) {
		size_t Offset;
		return Stream.Reserve(Bytes, 0, 16, Offset, [&](int &Id, size_t) {
			Id = ++Allocations;
			return true;
		});
	};
	auto *pFirst = Reserve(Page);
	ASSERT_NE(pFirst, nullptr);
	Stream.Submit(0, 5);
	ASSERT_NE(Reserve(2 * Page), nullptr);
	ASSERT_NE(Reserve(Page), nullptr);
	Stream.Submit(1, 6);
	Stream.Complete(0);
	Stream.Complete(1);
	EXPECT_EQ(Reserve(Page), pFirst);
	EXPECT_EQ(Allocations, 3);
	Stream.DiscardRecording();
	EXPECT_EQ(Stream.Trim(10, 100), 1u);
	ASSERT_NE(Reserve(Page), nullptr);
	Stream.DiscardRecording();
	EXPECT_EQ(Stream.Trim(10, 100), 1u);
}

TEST(GraphicsFrameStream, FlushesOnlyTheNewPortionAfterAnIntermediateSubmit)
{
	using TStream = graphics_memory::CFrameStream<int>;
	TStream Stream(2);
	constexpr size_t End = TStream::PAGE_SIZE;
	size_t Offset = 0;
	const auto Allocate = [](int &Id, size_t) {
		Id = 7;
		return true;
	};
	std::vector<size_t> vRanges;
	const auto Record = [&](int Id, size_t Start, size_t Bytes) {
		EXPECT_EQ(Id, 7);
		vRanges.insert(vRanges.end(), {Start, Bytes});
	};

	auto *pFirst = Stream.Reserve(16, 256, 64, Offset, Allocate);
	ASSERT_NE(pFirst, nullptr);
	ASSERT_EQ(Stream.Reserve(12, 0, 4, Offset, Allocate), pFirst);
	Stream.FlushWrites(Record);
	EXPECT_EQ(vRanges, (std::vector<size_t>{0, 12, End - 256, 16}));
	vRanges.clear();
	Stream.FlushWrites(Record);
	EXPECT_TRUE(vRanges.empty());

	ASSERT_EQ(Stream.Reserve(32, 0, 4, Offset, Allocate), pFirst);
	ASSERT_EQ(Stream.Reserve(48, 256, 64, Offset, Allocate), pFirst);
	Stream.FlushWrites(Record);
	EXPECT_EQ(vRanges, (std::vector<size_t>{12, 32, End - 320, 64}));
	vRanges.clear();
	ASSERT_NE(Stream.Reserve(End, 0, 4, Offset, Allocate), nullptr);
	Stream.FlushWrites(Record);
	EXPECT_EQ(vRanges, (std::vector<size_t>{0, End}));
}

TEST(GraphicsFrameStream, RetiresOnlyCompletedPagesAndReleasesEachAllocationOnce)
{
	struct STrackedPage
	{
		std::vector<int> *m_pReleased = nullptr;
		int m_Id = 0;
		~STrackedPage()
		{
			if(m_pReleased)
				m_pReleased->push_back(m_Id);
		}
	};
	using TStream = graphics_memory::CFrameStream<STrackedPage>;
	std::vector<int> vReleased;
	int Count = 0;
	const auto Allocate = [&](STrackedPage &Page, size_t) {
		Page.m_pReleased = &vReleased;
		Page.m_Id = ++Count;
		return true;
	};
	{
		size_t Offset = 0;
		TStream Stream(3);
		const auto Reserve = [&] { return Stream.Reserve(16, 256, 64, Offset, Allocate); };
		auto *pFirst = Reserve();
		ASSERT_NE(pFirst, nullptr);
		Stream.Submit(0, 1);
		auto *pSecond = Reserve();
		ASSERT_NE(pSecond, nullptr);
		EXPECT_NE(pFirst, pSecond);
		Stream.Submit(1, 2);
		Stream.Complete(2);
		EXPECT_EQ(Stream.Trim(100, 1), 0u);
		Stream.Complete(0);
		Stream.Complete(0);
		EXPECT_EQ(Reserve(), pFirst);
		Stream.Submit(2, 3);
		Stream.Complete(1);
		EXPECT_EQ(Stream.Trim(2, 1), 0u);
		EXPECT_EQ(Stream.Trim(3, 1), 1u);
		EXPECT_EQ(vReleased, (std::vector<int>{2}));
		ASSERT_NE(Reserve(), nullptr);
		Stream.DiscardRecording();
		EXPECT_EQ(Stream.Trim(100, 1), 1u);
		EXPECT_EQ(vReleased, (std::vector<int>{2, 3}));
	}
	EXPECT_EQ(vReleased, (std::vector<int>{2, 3, 1}));
}

TEST(GraphicsFrameStream, FailedAllocationDoesNotConsumeTheRecordingOrPinAnOversizePage)
{
	using TStream = graphics_memory::CFrameStream<int>;
	TStream Stream(1);
	size_t Offset = 0;
	std::vector<size_t> vSizes;
	const auto Allocate = [&](int &, size_t Size) {
		vSizes.push_back(Size);
		return vSizes.size() != 2;
	};
	ASSERT_NE(Stream.Reserve(TStream::PAGE_SIZE, 0, 4, Offset, Allocate), nullptr);
	EXPECT_EQ(Stream.Reserve(4, 0, 4, Offset, Allocate), nullptr);
	ASSERT_NE(Stream.Reserve(TStream::PAGE_SIZE * 2, 0, 4, Offset, Allocate), nullptr);
	Stream.Submit(0, 1);
	Stream.Complete(0);
	ASSERT_NE(Stream.Reserve(32, 0, 4, Offset, Allocate), nullptr);
	EXPECT_EQ(Offset, 0u);
	EXPECT_EQ(vSizes, (std::vector<size_t>{TStream::PAGE_SIZE, TStream::PAGE_SIZE, TStream::PAGE_SIZE * 2}));
	EXPECT_EQ(Stream.Trim(2, 1), 1u);
}

TEST(GraphicsFrameStream, AFullLargeUploadDoesNotWasteTheSpaceInEarlierPages)
{
	using TStream = graphics_memory::CFrameStream<int>;
	TStream Stream(2);
	constexpr size_t Page = TStream::PAGE_SIZE;
	int Allocations = 0;
	size_t Offset = 0;
	const auto Allocate = [&](int &Id, size_t) {
		Id = ++Allocations;
		return true;
	};
	auto *pFirst = Stream.Reserve(33, 0, 16, Offset, Allocate);
	ASSERT_NE(pFirst, nullptr);
	ASSERT_NE(Stream.Reserve(2 * Page, 0, 16, Offset, Allocate), nullptr);
	ASSERT_NE(Stream.Reserve(Page, 0, 16, Offset, Allocate), nullptr);
	std::vector<size_t> vRanges;
	const auto Write = [&](int Id, size_t Start, size_t Bytes) {
		vRanges.insert(vRanges.end(), {static_cast<size_t>(Id), Start, Bytes});
	};
	Stream.FlushWrites(Write);
	EXPECT_EQ(vRanges, (std::vector<size_t>{1, 0, 33, 2, 0, 2 * Page, 3, 0, Page}));
	vRanges.clear();
	ASSERT_EQ(Stream.Reserve(8, 0, 16, Offset, Allocate), pFirst);
	EXPECT_EQ(Offset, 48u);
	ASSERT_EQ(Stream.Reserve(64, 256, 16, Offset, Allocate), pFirst);
	EXPECT_EQ(Offset, Page - 256);
	Stream.FlushWrites(Write);
	EXPECT_EQ(vRanges, (std::vector<size_t>{1, 33, 23, 1, Page - 256, 64}));
	EXPECT_EQ(Allocations, 3);
	Stream.Submit(0, 20);
	EXPECT_NE(Stream.Reserve(8, 0, 16, Offset, Allocate), pFirst);
	Stream.Complete(0);
	Stream.DiscardRecording();
	EXPECT_EQ(Stream.Trim(21, 100), 4u);
}

TEST(GraphicsFrameStream, MixedSizeRetirementKeepsPageClassesAndAgesIndependent)
{
	using TStream = graphics_memory::CFrameStream<int>;
	TStream Stream(3);
	constexpr size_t Page = TStream::PAGE_SIZE;
	size_t Offset;
	int Count = 0;
	const auto Reserve = [&](size_t Bytes) {
		return Stream.Reserve(Bytes, 0, 4, Offset, [&](int &Id, size_t) {
			Id = ++Count;
			return true;
		});
	};
	auto *pLarge = Reserve(Page * 2);
	ASSERT_NE(pLarge, nullptr);
	ASSERT_NE(Reserve(Page), nullptr);
	Stream.Submit(0, 5);
	auto *pRegular = Reserve(Page);
	ASSERT_NE(pRegular, nullptr);
	auto *pLargest = Reserve(3 * Page);
	ASSERT_NE(pLargest, nullptr);
	Stream.Submit(1, 9);
	Stream.Complete(0);
	Stream.Complete(1);
	EXPECT_EQ(Reserve(Page), pRegular);
	EXPECT_EQ(Reserve(2 * Page), pLarge);
	Stream.Submit(2, 12);
	EXPECT_EQ(Stream.Trim(9, 2), 1u);
	EXPECT_EQ(Reserve(3 * Page), pLargest);
	Stream.DiscardRecording();
	Stream.Complete(2);
	EXPECT_EQ(Reserve(Page), pRegular);
	EXPECT_EQ(Reserve(2 * Page), pLarge);
	EXPECT_EQ(Count, 4);
	Stream.DiscardRecording();
	EXPECT_EQ(Stream.Trim(10, 10), 1u);
	EXPECT_EQ(Stream.Trim(13, 10), 2u);
}

TEST(GraphicsFrameStream, RepeatingOversizedUpdatesKeepOnlyOneCompletedPage)
{
	using TStream = graphics_memory::CFrameStream<int>;
	using graphics_memory::EPageUse;
	TStream Stream(3, TStream::PAGE_SIZE);
	int Allocations = 0;
	const auto Reserve = [&](size_t Bytes, EPageUse Use) {
		size_t Offset;
		return Stream.Reserve(Bytes, 0, 16, Offset, [&](int &Id, size_t) {
			Id = ++Allocations;
			return true;
		}, Use);
	};
	constexpr size_t FrameBytes = 3840 * 2160 * 4;
	ASSERT_NE(Reserve(FrameBytes, EPageUse::NORMAL), nullptr);
	Stream.Submit(0, 1);
	Stream.Complete(0);
	ASSERT_NE(Reserve(FrameBytes, EPageUse::TEXTURE_UPDATE), nullptr);
	Stream.Submit(1, 2);
	auto *pNext = Reserve(FrameBytes, EPageUse::TEXTURE_UPDATE);
	ASSERT_NE(pNext, nullptr);
	EXPECT_EQ(Allocations, 3);
	Stream.Submit(2, 3);
	Stream.Complete(2);
	Stream.Complete(1);
	EXPECT_EQ(Reserve(FrameBytes, EPageUse::TEXTURE_UPDATE), pNext);
	EXPECT_EQ(Allocations, 3);
	Stream.Submit(0, 4);
	EXPECT_EQ(Stream.Trim(100, 10), 0u);
	Stream.Complete(0);
	EXPECT_EQ(Stream.Trim(4, 10), 0u);
	EXPECT_EQ(Stream.Trim(5, 10), 1u);
	ASSERT_NE(Reserve(64 * 1024 * 1024, EPageUse::TEXTURE_UPDATE), nullptr);
	Stream.Submit(1, 5);
	Stream.Complete(1);
	EXPECT_EQ(Stream.Trim(100, 10), 0u);
}

TEST(GraphicsFrameStream, PressureInsideAllocationKeepsRecordingAndSubmittedStorage)
{
	using TStream = graphics_memory::CFrameStream<int>;
	using graphics_memory::EPageUse;
	TStream Stream(2, TStream::PAGE_SIZE);
	int Allocations = 0;
	const auto Allocate = [&](int &Id, size_t) {
		Id = ++Allocations;
		return true;
	};
	size_t Offset;
	ASSERT_NE(Stream.Reserve(TStream::PAGE_SIZE, 0, 16, Offset, Allocate), nullptr);
	ASSERT_NE(Stream.Reserve(4 * TStream::PAGE_SIZE, 0, 16, Offset, Allocate, EPageUse::TEXTURE_UPDATE), nullptr);
	Stream.Submit(0, 1);
	auto *pSubmitted = Stream.Reserve(TStream::PAGE_SIZE, 0, 16, Offset, Allocate);
	ASSERT_NE(pSubmitted, nullptr);
	Stream.Submit(1, 2);
	auto *pRecording = Stream.Reserve(TStream::PAGE_SIZE, 0, 16, Offset, Allocate);
	ASSERT_NE(pRecording, nullptr);
	Stream.Complete(0);
	const auto Retry = [&](int &Id, size_t Size) {
		EXPECT_EQ(Stream.Trim(100, 8), 2u);
		return Allocate(Id, Size);
	};
	ASSERT_NE(Stream.Reserve(2 * TStream::PAGE_SIZE, 0, 16, Offset, Retry), nullptr);
	EXPECT_EQ(*pSubmitted, 3);
	EXPECT_EQ(*pRecording, 4);
	Stream.Complete(1);
	EXPECT_EQ(Stream.Reserve(TStream::PAGE_SIZE, 0, 16, Offset, Allocate), pSubmitted);
	Stream.DiscardRecording();
	EXPECT_EQ(Stream.Trim(100, 8), 1u);
}

TEST(GraphicsFrameStream, SharedSliceWaitsForEveryReaderAndNeverFlushesAgain)
{
	using TStream = graphics_memory::CFrameStream<int>;
	TStream Stream(3);
	int Allocations = 0;
	const auto Allocate = [&](int &Id, size_t) {
		Id = ++Allocations;
		return true;
	};
	size_t Offset = 0;
	auto *pPage = Stream.Reserve(9, 0, 16, Offset, Allocate);
	ASSERT_NE(pPage, nullptr);
	ASSERT_EQ(Stream.Reserve(80, 0, 16, Offset, Allocate), pPage);
	ASSERT_EQ(Offset, 16u);
	Stream.Remember(7, 80, Offset, [pPage](const int &Page) { return &Page == pPage; });
	ASSERT_EQ(Stream.Reserve(20, 0, 4, Offset, Allocate), pPage);
	Stream.Remember(8, 20, Offset, [pPage](const int &Page) { return &Page == pPage; });
	EXPECT_EQ(Stream.Reuse(7, 80, Offset), pPage);
	EXPECT_EQ(Offset, 16u);
	EXPECT_EQ(Stream.Reuse(8, 80, Offset), nullptr);
	int Writes = 0;
	const auto Flush = [&](int, size_t Start, size_t Bytes) {
		++Writes;
		EXPECT_EQ(Start, 0u);
		EXPECT_EQ(Bytes, 116u);
	};
	Stream.FlushWrites(Flush);
	Stream.Submit(0, 1);
	EXPECT_EQ(Stream.Reuse(8, 20, Offset), pPage);
	EXPECT_EQ(Offset, 96u);
	Stream.FlushWrites(Flush);
	Stream.Submit(1, 2);
	EXPECT_EQ(Stream.Reuse(7, 80, Offset), pPage);
	Stream.Submit(2, 3);
	EXPECT_EQ(Writes, 1);
	EXPECT_EQ(Allocations, 1);
	Stream.Complete(1);
	Stream.Complete(0);
	EXPECT_EQ(Stream.Trim(10, 8), 0u);
	EXPECT_NE(Stream.Reserve(128, 0, 4, Offset, Allocate), pPage);
	Stream.Complete(2);
	EXPECT_EQ(Stream.Trim(3, 8), 0u);
	EXPECT_EQ(Stream.Trim(4, 8), 1u);
	EXPECT_EQ(Stream.Reuse(7, 80, Offset), nullptr);
	EXPECT_EQ(Stream.Reuse(8, 20, Offset), nullptr);
}

TEST(GraphicsFrameStream, DiscardRemovesOnlyUnpublishedViewsAndPendingReads)
{
	using TStream = graphics_memory::CFrameStream<int>;
	TStream Stream(2);
	const auto Allocate = [](int &, size_t) { return true; };
	size_t Offset = 0;
	auto *pOld = Stream.Reserve(20, 0, 4, Offset, Allocate);
	ASSERT_NE(pOld, nullptr);
	Stream.Remember(1, 20, Offset, [](const int &) { return true; });
	Stream.Submit(0, 1);

	auto *pNew = Stream.Reserve(40, 0, 4, Offset, Allocate);
	ASSERT_NE(pNew, nullptr);
	Stream.Remember(2, 40, Offset, [](const int &) { return true; });
	EXPECT_EQ(Stream.Reuse(1, 20, Offset), pOld);
	Stream.DiscardRecording();
	EXPECT_EQ(Stream.Reuse(2, 40, Offset), nullptr);
	EXPECT_EQ(Stream.Trim(100, 8), 1u);
	EXPECT_EQ(Stream.Reuse(1, 20, Offset), pOld);
	Stream.Complete(0);
	EXPECT_EQ(Stream.Trim(100, 8), 0u);
	Stream.DiscardRecording();
	EXPECT_EQ(Stream.Trim(100, 8), 1u);
}

TEST(GraphicsFrameStream, SharedCapacityFallsBackUntilThePreviousOwnerCompletes)
{
	using TStream = graphics_memory::CFrameStream<int>;
	TStream Stream(3, TStream::PAGE_SIZE);
	const auto Allocate = [](int &, size_t) { return true; };
	size_t Offset = 0;
	const auto Keep = [&](uint64_t Key) {
		auto *pPage = Stream.Reserve(20, 0, 4, Offset, Allocate);
		EXPECT_NE(pPage, nullptr);
		Stream.Remember(Key, 20, Offset, [](const int &) { return true; });
		return pPage;
	};
	Keep(1);
	Stream.Submit(0, 1);
	Keep(2);
	EXPECT_EQ(Stream.Reuse(2, 20, Offset), nullptr);
	Stream.Submit(1, 2);
	Stream.Complete(0);
	auto *pCurrent = Keep(3);
	EXPECT_EQ(Stream.Reuse(1, 20, Offset), nullptr);
	EXPECT_EQ(Stream.Reuse(3, 20, Offset), pCurrent);
	Stream.Submit(2, 3);
	Stream.Complete(1);
	Stream.Complete(2);
	EXPECT_EQ(Stream.Trim(4, 8), 1u);
}

TEST(GraphicsFrameStream, SharingNeverPublishesOutOfRangeDataOrTruncatesTheReaderMask)
{
	using TStream = graphics_memory::CFrameStream<int>;
	const auto Allocate = [](int &, size_t) { return true; };
	for(size_t Slots : {64u, 65u})
	{
		TStream Stream(Slots);
		size_t Offset = 0;
		auto *pPage = Stream.Reserve(20, 0, 4, Offset, Allocate);
		ASSERT_NE(pPage, nullptr);
		Stream.Remember(11, 21, 0, [](const int &) { return true; });
		Stream.Remember(12, 1, static_cast<size_t>(-1), [](const int &) { return true; });
		Stream.Remember(13, 20, 0, [](const int &) { return false; });
		Stream.Remember(14, 20, 0, [](const int &) { return true; });
		Stream.Submit(Slots - 1, 7);
		EXPECT_EQ(Stream.Reuse(11, 21, Offset), nullptr);
		EXPECT_EQ(Stream.Reuse(12, 1, Offset), nullptr);
		EXPECT_EQ(Stream.Reuse(13, 20, Offset), nullptr);
		EXPECT_EQ(Stream.Reuse(14, 20, Offset), Slots == 64 ? pPage : nullptr);
		Stream.DiscardRecording();
		EXPECT_EQ(Stream.Trim(8, 8), 0u);
		Stream.Complete(Slots - 1);
		EXPECT_EQ(Stream.Trim(8, 8), 1u);
	}
}
