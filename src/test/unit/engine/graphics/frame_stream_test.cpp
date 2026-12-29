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
