#include <engine/client/graphics_threaded.h>

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <vector>

TEST(GraphicsCommandBufferAllocation, OversizedRequestCannotWrapIntoSmallAllocation)
{
	CCommandBuffer Buffer(128, 64);
	EXPECT_EQ(Buffer.AllocData(std::numeric_limits<size_t>::max()), nullptr);
	if constexpr(sizeof(size_t) > sizeof(unsigned))
	{
		const size_t TruncatedToSmall = static_cast<size_t>(std::numeric_limits<unsigned>::max()) + size_t{2};
		EXPECT_EQ(Buffer.AllocData(TruncatedToSmall), nullptr);
	}
	EXPECT_NE(Buffer.AllocData(64), nullptr);
}

TEST(GraphicsCommandBufferAllocation, FailedAllocationLeavesRemainingCapacityAvailable)
{
	constexpr size_t Alignment = alignof(std::max_align_t);
	CCommandBuffer Buffer(128, 4 * Alignment);
	ASSERT_NE(Buffer.AllocData(Alignment), nullptr);
	EXPECT_EQ(Buffer.AllocData(std::numeric_limits<size_t>::max()), nullptr);
	EXPECT_NE(Buffer.AllocData(3 * Alignment), nullptr);
	EXPECT_EQ(Buffer.AllocData(1), nullptr);
}

TEST(GraphicsCommandBufferAllocation, AlignmentPaddingCountsTowardCapacity)
{
	CCommandBuffer Buffer(128, 2 * alignof(std::max_align_t));
	ASSERT_NE(Buffer.AllocData(1), nullptr);
	void *pAligned = Buffer.AllocData(alignof(std::max_align_t));
	ASSERT_NE(pAligned, nullptr);
	EXPECT_EQ(reinterpret_cast<uintptr_t>(pAligned) % alignof(std::max_align_t), 0u);
	EXPECT_EQ(Buffer.AllocData(1), nullptr);
}

TEST(GraphicsCommandBufferAllocation, ResetMakesFullCapacityAvailableAgain)
{
	CCommandBuffer Buffer(128, 64);
	void *pFirst = Buffer.AllocData(64);
	ASSERT_NE(pFirst, nullptr);
	Buffer.Reset();
	EXPECT_EQ(Buffer.AllocData(64), pFirst);
}

TEST(GraphicsTileRangeAllocation, TwoVisibleRangesOwnTheirOffsetsWithoutDataSpace)
{
	using T = CCommandBuffer::SCommand_RenderTileLayer;
	CCommandBuffer Buffer(2 * sizeof(T), 0);
	T Command(true);
	Command.m_State = {};
	Command.m_Offset = {8.f, 12.f};
	Command.m_Scale = {2.f, 1.f};
	constexpr uintptr_t Last = sizeof(uintptr_t) > 4 ? static_cast<uintptr_t>(7'200'000'000ULL) : 72u;
	char *apOffsets[] = {nullptr, reinterpret_cast<char *>(Last), reinterpret_cast<char *>(120u)};
	unsigned aCounts[] = {6, 18, 30};
	EXPECT_EQ(Buffer.TryRecordTileRanges(Command, nullptr, aCounts, 3), 0u);
	EXPECT_EQ(Buffer.TryRecordTileRanges(Command, apOffsets, nullptr, 3), 0u);
	EXPECT_EQ(Buffer.TryRecordTileRanges(Command, apOffsets, aCounts, 0), 0u);
	ASSERT_EQ(Buffer.TryRecordTileRanges(Command, apOffsets, aCounts, 3), 2u);
	Command.m_Scale = {4.f, 1.f};
	ASSERT_EQ(Buffer.TryRecordTileRanges(Command, apOffsets + 2, aCounts + 2, 1), 1u);
	apOffsets[1] = nullptr;
	aCounts[0] = 0;
	EXPECT_EQ(Buffer.m_DataBuffer.DataUsed(), 0u);
	EXPECT_EQ(Buffer.m_CommandCount, 2u);
	EXPECT_EQ(Buffer.m_RenderCallCount, 3u);
	const auto *pFirst = static_cast<const T *>(Buffer.Head());
	ASSERT_NE(pFirst, nullptr);
	EXPECT_EQ(pFirst->m_Cmd, CCommandBuffer::CMD_RENDER_BORDER_TILE);
	EXPECT_TRUE(pFirst->Repeated());
	EXPECT_EQ(pFirst->m_Scale, vec2(2.f, 1.f));
	EXPECT_EQ(pFirst->m_Offset, vec2(8.f, 12.f));
	ASSERT_EQ(pFirst->m_IndicesDrawNum, 2u);
	const auto Ranges = pFirst->Ranges();
	EXPECT_EQ(Ranges.m_ppOffsets[0], nullptr);
	EXPECT_EQ(reinterpret_cast<uintptr_t>(Ranges.m_ppOffsets[1]), Last);
	EXPECT_EQ(Ranges.m_pCounts[0], 6u);
	EXPECT_EQ(Ranges.m_pCounts[1], 18u);
	const auto *pLast = static_cast<const T *>(pFirst->m_pNext);
	ASSERT_NE(pLast, nullptr);
	ASSERT_EQ(pLast->m_IndicesDrawNum, 1u);
	EXPECT_EQ(pLast->Ranges().m_pCounts[0], 30u);
	EXPECT_EQ(pLast->m_Scale, vec2(4.f, 1.f));
}

TEST(GraphicsTileRangeAllocation, OversizedLayerRetainsEachRangeAcrossCommandBuffers)
{
	using T = CCommandBuffer::SCommand_RenderTileLayer;
	constexpr size_t Rows = CMD_BUFFER_DATA_BUFFER_SIZE / (sizeof(const void *) + sizeof(unsigned));
	std::vector<char *> vpOffsets(Rows + 3);
	std::vector<unsigned> vCounts(Rows + 3, 6u);
	for(size_t i = 0; i < vpOffsets.size(); ++i)
		vpOffsets[i] = reinterpret_cast<char *>(i * 48);
	vCounts[Rows - 1] = 12;
	vCounts[Rows] = 18;
	T Command;
	Command.m_State = {};
	CCommandBuffer First(2 * sizeof(T), CMD_BUFFER_DATA_BUFFER_SIZE);
	CCommandBuffer Second(sizeof(T), CMD_BUFFER_DATA_BUFFER_SIZE);
	ASSERT_EQ(First.TryRecordTileRanges(Command, vpOffsets.data(), vCounts.data(), vpOffsets.size()), Rows);
	EXPECT_EQ(First.TryRecordTileRanges(Command, vpOffsets.data() + Rows, vCounts.data() + Rows, 3), 0u);
	EXPECT_EQ(First.m_CommandCount, 1u);
	EXPECT_EQ(First.m_RenderCallCount, Rows);
	ASSERT_EQ(Second.TryRecordTileRanges(Command, vpOffsets.data() + Rows, vCounts.data() + Rows, 3), 3u);
	vpOffsets[Rows] = nullptr;
	vCounts[Rows - 1] = vCounts[Rows] = 0;
	const auto *pFirst = static_cast<const T *>(First.Head());
	ASSERT_NE(pFirst, nullptr);
	EXPECT_FALSE(pFirst->Repeated());
	EXPECT_EQ(pFirst->m_Cmd, CCommandBuffer::CMD_RENDER_TILE_LAYER);
	ASSERT_EQ(pFirst->m_IndicesDrawNum, Rows);
	EXPECT_EQ(pFirst->Ranges().m_pCounts[Rows - 1], 12u);
	EXPECT_EQ(reinterpret_cast<uintptr_t>(pFirst->Ranges().m_ppOffsets[Rows - 1]), (Rows - 1) * 48);
	const auto *pSecond = static_cast<const T *>(Second.Head());
	ASSERT_NE(pSecond, nullptr);
	ASSERT_EQ(pSecond->m_IndicesDrawNum, 3u);
	EXPECT_EQ(pSecond->Ranges().m_pCounts[0], 18u);
	EXPECT_EQ(reinterpret_cast<uintptr_t>(pSecond->Ranges().m_ppOffsets[0]), Rows * 48);
	EXPECT_EQ(reinterpret_cast<uintptr_t>(pSecond->Ranges().m_ppOffsets[2]), (Rows + 2) * 48);
}

TEST(GraphicsTileRangeAllocation, FullCommandStreamDoesNotConsumeRowSpaceOrPublishAPartialBatch)
{
	using T = CCommandBuffer::SCommand_RenderTileLayer;
	CCommandBuffer Buffer(sizeof(T), 4096);
	T Command(true);
	Command.m_State = {};
	char *apOffsets[] = {nullptr, reinterpret_cast<char *>(48u), reinterpret_cast<char *>(96u)};
	const unsigned aCounts[] = {6, 12, 6};
	ASSERT_EQ(Buffer.TryRecordTileRanges(Command, apOffsets, aCounts, 1), 1u);
	EXPECT_EQ(Buffer.TryRecordTileRanges(Command, apOffsets, aCounts, 3), 0u);
	EXPECT_EQ(Buffer.m_DataBuffer.DataUsed(), 0u);
	EXPECT_EQ(Buffer.m_CommandCount, 1u);
	EXPECT_EQ(Buffer.m_RenderCallCount, 1u);
	Buffer.Reset();
	ASSERT_EQ(Buffer.TryRecordTileRanges(Command, apOffsets, aCounts, 3), 3u);
	const auto *pLayer = static_cast<const T *>(Buffer.Head());
	ASSERT_NE(pLayer, nullptr);
	EXPECT_TRUE(pLayer->Repeated());
	EXPECT_EQ(pLayer->m_Offset, vec2(0.f, 0.f));
	EXPECT_EQ(pLayer->m_Scale, vec2(1.f, 1.f));
	EXPECT_EQ(pLayer->Ranges().m_pCounts[1], 12u);
}
