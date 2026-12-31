#include <engine/client/backend/vulkan/vulkan_image_uploads.h>
#include <engine/client/backend/vulkan/vulkan_rendering_lifecycle.h>
#include <engine/client/backend/vulkan/vulkan_timestamp_probe.h>

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

namespace
{
	template<typename THandle>
	THandle Handle(uintptr_t Value)
	{
		if constexpr(std::is_pointer_v<THandle>)
			return reinterpret_cast<THandle>(Value);
		else
			return static_cast<THandle>(Value);
	}
}

TEST(VulkanTimestampProbe, SwitchingOffInputTimingLeavesOnlyIndependentProfiling)
{
	CVulkanTimestampProbe Probe;
	std::vector<const char *> vEnabled;
	EXPECT_EQ(Probe.Configure(true, VK_NULL_HANDLE, VK_NULL_HANDLE, {}, vEnabled, nullptr), nullptr);
	qm_smoothness::SGpuCompletion Slot;
	uint64_t Counter = 100;
	const auto Sample = [&] { return ++Counter; };

	ASSERT_TRUE(Probe.Begin(true, false));
	Probe.Submitting(Sample);
	Probe.Submitting(Sample);
	const auto First = Probe.Submitted({&Slot, 1});
	EXPECT_EQ(First.m_Submit, 101u);
	EXPECT_EQ(Counter, 101u);
	EXPECT_FALSE(Probe.Begin(false, false));
	ASSERT_TRUE(Probe.Begin(false, true));
	Probe.Submitting(Sample);
	const auto Trace = Probe.Submitted({&Slot, 2});
	EXPECT_TRUE(Trace.m_Pending);
	EXPECT_EQ(Trace.m_Submit, 0u);
	EXPECT_EQ(Trace.m_Target.m_pSlot, nullptr);
	EXPECT_EQ(Counter, 101u);

	// 旧帧已经成功提交，关闭后仍交付原始时长，缺少校准时不制造绝对时间。
	Probe.Complete(VK_NULL_HANDLE, First, 100, 240, 140, 1.0, 64);
	EXPECT_EQ(Slot.m_Sequence, 1u);
	EXPECT_EQ(Slot.m_DurationNs, 140u);
	EXPECT_EQ(Slot.m_Start, 0u);
	ASSERT_TRUE(Probe.Begin(true, false));
	Probe.Submitting(Sample);
	EXPECT_EQ(Probe.Submitted({&Slot, 3}).m_Submit, 102u);

	EXPECT_EQ(Probe.Configure(false, VK_NULL_HANDLE, VK_NULL_HANDLE, {}, vEnabled, nullptr), nullptr);
	EXPECT_FALSE(Probe.Begin(true, false));
	EXPECT_TRUE(Probe.Begin(true, true));
	Probe.Submitting(Sample);
	EXPECT_EQ(Counter, 102u);
}

TEST(VulkanTimestampProbe, IdleCollectsOnlySuccessfullySubmittedQueriesBeforeSlotDestruction)
{
	std::vector<CVulkanTimestampProbe::SImageQueries> vImages(4);
	vImages[0].m_RecordingUpload = true;
	vImages[1].m_Frame.m_Pending = true;
	vImages[2].m_RecordingUpload = true;
	vImages[2].UploadSubmitted(37);
	vImages[2].m_Frame.m_Pending = true;
	vImages[3].UploadSubmitted(38);
	std::vector<size_t> vFrames, vUploads;
	const auto Collect = [&](VkResult Result) {
		CVulkanTimestampProbe::CollectIdle(Result, vImages, [&](size_t Image) {
			vFrames.push_back(Image);
			vImages[Image].m_Frame = {}; }, [&](size_t Image) {
			vUploads.push_back(Image);
			EXPECT_EQ(vImages[Image].m_UploadFrame, 37u);
			vImages[Image].m_PendingUpload = false; });
	};
	Collect(VK_ERROR_DEVICE_LOST);
	EXPECT_TRUE(vFrames.empty());
	EXPECT_TRUE(vUploads.empty());
	Collect(VK_SUCCESS);
	Collect(VK_SUCCESS);
	EXPECT_EQ(vFrames, (std::vector<size_t>{1, 2}));
	EXPECT_EQ(vUploads, (std::vector<size_t>{2}));
	EXPECT_TRUE(vImages[0].m_RecordingUpload);
}

TEST(VulkanQueueProgress, LaterFenceCompletesEarlierGraphicsWorkAndRepeatedWaitsStayLocal)
{
	CQmVulkanQueueProgress Progress;
	const auto First = Progress.Submitted();
	const auto Second = Progress.Submitted();
	const auto Third = Progress.Submitted();
	int Calls = 0;
	auto Observe = [&] {
		++Calls;
		return VK_SUCCESS;
	};
	EXPECT_EQ(Progress.Observe(Second, Observe), VK_SUCCESS);
	EXPECT_TRUE(Progress.Complete(First));
	EXPECT_FALSE(Progress.Complete(Third));
	EXPECT_EQ(Progress.Observe(First, Observe), VK_SUCCESS);
	EXPECT_EQ(Progress.Observe(Second, Observe), VK_SUCCESS);
	EXPECT_EQ(Calls, 1);
	EXPECT_EQ(Progress.Observe(Third, Observe), VK_SUCCESS);
	EXPECT_EQ(Calls, 2);
}

TEST(VulkanQueueProgress, ReusedFenceAndFailedObservationsDoNotReleasePendingResources)
{
	CQmVulkanQueueProgress Progress;
	auto Ticket = Progress.Submitted();
	Progress.MarkIdle();
	EXPECT_TRUE(Progress.Complete(Ticket));
	Ticket = Progress.Submitted();
	EXPECT_FALSE(Progress.Complete(Ticket));
	EXPECT_EQ(Progress.Observe(Ticket, [] { return VK_NOT_READY; }), VK_NOT_READY);
	EXPECT_EQ(Progress.Observe(Ticket, [] { return VK_ERROR_DEVICE_LOST; }), VK_ERROR_DEVICE_LOST);
	EXPECT_FALSE(Progress.Complete(Ticket));
	EXPECT_EQ(Progress.Observe(Ticket, [] { return VK_SUCCESS; }), VK_SUCCESS);
	EXPECT_TRUE(Progress.Complete(Ticket));
}

TEST(VulkanQueueProgress, OnlyPendingSubmissionsEnterTheBlockingWait)
{
	CQmVulkanQueueProgress Progress;
	const auto First = Progress.Submitted();
	const auto Second = Progress.Submitted();
	int Polls = 0;
	int Waits = 0;
	VkResult State = VK_SUCCESS;
	VkResult WaitResult = VK_SUCCESS;
	auto Retire = [&](uint64_t Submission) {
		return Progress.Retire(Submission, [&] { ++Polls; return State; }, [&] { ++Waits; return WaitResult; });
	};

	EXPECT_EQ(Retire(Second), VK_SUCCESS);
	EXPECT_EQ(Retire(First), VK_SUCCESS);
	EXPECT_EQ(Polls, 1);
	EXPECT_EQ(Waits, 0);

	const auto Third = Progress.Submitted();
	State = VK_ERROR_DEVICE_LOST;
	EXPECT_EQ(Retire(Third), VK_ERROR_DEVICE_LOST);
	EXPECT_EQ(Waits, 0);
	EXPECT_FALSE(Progress.Complete(Third));
	State = VK_NOT_READY;
	WaitResult = VK_ERROR_DEVICE_LOST;
	EXPECT_EQ(Retire(Third), VK_ERROR_DEVICE_LOST);
	EXPECT_FALSE(Progress.Complete(Third));
	WaitResult = VK_SUCCESS;
	EXPECT_EQ(Retire(Third), VK_SUCCESS);
	EXPECT_EQ(Retire(Third), VK_SUCCESS);
	EXPECT_EQ(Polls, 4);
	EXPECT_EQ(Waits, 2);
}

TEST(VulkanQueueProgress, PausedDrawingDoesNotBorrowTheUploadBufferAgain)
{
	using T = CCommandBuffer;
	EXPECT_FALSE(QmVulkanChangesResources(T::CMD_SWAP));
	EXPECT_FALSE(QmVulkanChangesResources(T::CMD_RENDER));
	EXPECT_FALSE(QmVulkanChangesResources(T::CMD_SIGNAL));
	EXPECT_FALSE(QmVulkanChangesResources(T::CMD_RENDER_TARGET_READBACK_FLUSH));
	EXPECT_TRUE(QmVulkanChangesResources(T::CMD_TEXTURE_UPDATE));
	EXPECT_TRUE(QmVulkanChangesResources(T::CMD_TEXT_TEXTURES_DESTROY));
	EXPECT_TRUE(QmVulkanChangesResources(T::CMD_CREATE_BUFFER_OBJECT));
	EXPECT_TRUE(QmVulkanChangesResources(T::CMD_DELETE_BUFFER_CONTAINER));
	EXPECT_TRUE(QmVulkanChangesResources(T::CMD_INDICES_REQUIRED_NUM_NOTIFY));
	EXPECT_TRUE(QmVulkanChangesResources(T::CMD_CREATE_MESH_3D));
}

TEST(VulkanImageUploads, SharesAtlasRowsWithTileLayersAndRejectsUnalignedMasks)
{
	vulkan_memory::TTileRegions aRegions;
	EXPECT_FALSE(vulkan_memory::TileRegions(aRegions, 0, 48, 64, 1));
	EXPECT_FALSE(vulkan_memory::TileRegions(aRegions, 0, 127, 64, 4));
	EXPECT_FALSE(vulkan_memory::TileRegions(aRegions, 2, 128, 64, 4));
	ASSERT_TRUE(vulkan_memory::TileRegions(aRegions, 256, 128, 64, 4));
	const auto &Tile = aRegions[17];
	EXPECT_EQ(Tile.bufferOffset, 256u + 4 * 512 + 32);
	EXPECT_EQ(Tile.bufferRowLength, 128u);
	EXPECT_EQ(Tile.imageExtent.width, 8u);
	EXPECT_EQ(Tile.imageExtent.height, 4u);
	EXPECT_EQ(Tile.imageSubresource.baseArrayLayer, 17u);
	EXPECT_EQ(Tile.imageSubresource.layerCount, 1u);
	EXPECT_EQ(aRegions.back().bufferOffset + 3 * 512 + 32, 256u + 128 * 64 * 4);
}

TEST(VulkanImageUploads, UpdatesKeepOrderAndRegenerateTheEntireMipChainOnce)
{
	using namespace vulkan_memory;
	CImageUploads Uploads;
	const auto Buffer = Handle<VkBuffer>(7);
	const SImageTarget Atlas{Handle<VkImage>(2), 13, 4, 4, 1};
	const SImageTarget Tiles{Handle<VkImage>(3), 2, 1, 2, 256};
	auto Region = ImageRegion(0, 0, 0, 13, 4, 1);
	auto Append = [&](SImageTarget Target, bool Fresh) {
		Uploads.Append(Target, Fresh, Buffer, {&Region, 1}, [] { FAIL() << "Small batch must fit"; });
	};
	Append(Atlas, true);
	Region = ImageRegion(256, 0, 0, 2, 1, 256);
	Append(Tiles, true);
	Region = ImageRegion(4096, 3, 0, 4, 2, 1);
	Append(Atlas, false);
	Region = {};
	std::vector<VkDeviceSize> vCopies;
	std::vector<uint32_t> vLevels;
	std::vector<size_t> vBarriers;
	auto Barrier = [&](VkPipelineStageFlags, VkPipelineStageFlags To, std::span<const VkImageMemoryBarrier> Barriers) {
		vBarriers.push_back(Barriers.size());
		if(vBarriers.size() == 2)
		{
			EXPECT_EQ(Barriers.front().image, Atlas.m_Image);
			EXPECT_EQ(Barriers.front().oldLayout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
			EXPECT_EQ(Barriers.front().newLayout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
			EXPECT_EQ(Barriers.front().subresourceRange.levelCount, 1u);
		}
		if(To == VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT)
		{
			ASSERT_EQ(Barriers.size(), 4u);
			EXPECT_EQ(Barriers[0].subresourceRange.levelCount, 3u);
			EXPECT_EQ(Barriers[1].subresourceRange.baseMipLevel, 3u);
			EXPECT_EQ(Barriers[2].subresourceRange.layerCount, 256u);
			for(const auto &Item : Barriers)
				EXPECT_EQ(Item.newLayout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		}
	};
	auto Copy = [&](VkBuffer Source, VkImage, std::span<const VkBufferImageCopy> Regions) {
		EXPECT_EQ(Source, Buffer);
		ASSERT_EQ(Regions.size(), 1u);
		vCopies.push_back(Regions.front().bufferOffset);
	};
	auto Blit = [&](VkImage Image, const VkImageBlit &Item) {
		ASSERT_EQ(vCopies.size(), 3u);
		vLevels.push_back(Item.dstSubresource.mipLevel);
		if(Image == Atlas.m_Image && Item.srcSubresource.mipLevel == 0)
		{
			EXPECT_EQ(Item.srcOffsets[1].x, 13);
			EXPECT_EQ(Item.dstOffsets[1].x, 6);
		}
		if(Image == Tiles.m_Image)
			EXPECT_EQ(Item.dstSubresource.layerCount, 256u);
		EXPECT_GE(Item.dstOffsets[1].y, 1);
	};
	Uploads.Flush(Barrier, Copy, Blit);
	Uploads.Flush(Barrier, Copy, Blit);
	EXPECT_EQ(vCopies, (std::vector<VkDeviceSize>{0, 256, 4096}));
	EXPECT_EQ(vLevels, (std::vector<uint32_t>{1, 1, 2, 3}));
	EXPECT_EQ(vBarriers, (std::vector<size_t>{2, 1, 2, 1, 1, 4}));
}

TEST(VulkanImageUploads, FullBatchPublishesBeforeTheNextWriteAndRetainsExistingPixels)
{
	using namespace vulkan_memory;
	CImageUploads Uploads;
	std::vector<VkImage> vCopies;
	auto Drain = [&] {
		Uploads.Flush([](auto, auto, const auto &Barriers) {
			for(const auto &Item : Barriers)
				EXPECT_NE(Item.oldLayout, VK_IMAGE_LAYOUT_UNDEFINED);
		}, [&](VkBuffer, VkImage Target, auto) { vCopies.push_back(Target); },
			[](VkImage, const auto &) { FAIL() << "Single-level images have no blits"; });
	};
	const auto Region = ImageRegion(0, 1, 0, 1, 1, 1);
	for(uintptr_t i = 1; i <= 96; ++i)
		Uploads.Append({Handle<VkImage>(i), 4, 8, 1, 1}, false, Handle<VkBuffer>(42), {&Region, 1}, Drain);
	EXPECT_FALSE(vCopies.empty());
	Drain();
	ASSERT_EQ(vCopies.size(), 96u);
	for(size_t i = 0; i < vCopies.size(); ++i)
		EXPECT_EQ(vCopies[i], Handle<VkImage>(i + 1));
}

TEST(VulkanBufferUploads, AdjacentCopiesMergeAndRewritesStartNewBatch)
{
	vulkan_memory::CBufferUploads Uploads;
	const auto Source = Handle<VkBuffer>(11);
	const auto Target = Handle<VkBuffer>(12);
	int Calls = 0;
	const auto Submit = [&](const auto &Batch) {
		EXPECT_EQ(Batch.m_Source, Source);
		EXPECT_EQ(Batch.m_Target, Target);
		EXPECT_EQ(Batch.m_Access, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT);
		if(Calls++ == 0)
		{
			ASSERT_EQ(Batch.m_Copies.size(), 3u);
			EXPECT_EQ(Batch.m_Copies[0].srcOffset, 16u);
			EXPECT_EQ(Batch.m_Copies[0].dstOffset, 64u);
			EXPECT_EQ(Batch.m_Copies[0].size, 48u);
			EXPECT_EQ(Batch.m_Begin, 0u);
			EXPECT_EQ(Batch.m_End, 112u);
			EXPECT_FALSE(Batch.m_Overwrite);
		}
		else
		{
			ASSERT_EQ(Batch.m_Copies.size(), 1u);
			EXPECT_EQ(Batch.m_Begin, 32u);
			EXPECT_EQ(Batch.m_End, 80u);
			EXPECT_TRUE(Batch.m_Overwrite);
		}
	};
	Uploads.Append(Source, Target, {16, 64, 32}, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT, false, Submit);
	Uploads.Append(Source, Target, {48, 96, 16}, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT, false, Submit);
	Uploads.Append(Source, Target, {64, 0, 16}, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT, false, Submit);
	Uploads.Append(Source, Target, {80, 48, 16}, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT, false, Submit);
	EXPECT_EQ(Calls, 0);
	Uploads.Append(Source, Target, {96, 32, 48}, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT, true, Submit);
	EXPECT_EQ(Calls, 1);
	Uploads.Flush(Submit);
	Uploads.Flush(Submit);
	EXPECT_EQ(Calls, 2);
}

TEST(VulkanBufferUploads, CapacityFillAndIndexTransitionsRetainEveryRegion)
{
	vulkan_memory::CBufferUploads Uploads;
	const auto Source = Handle<VkBuffer>(11);
	const auto Target = Handle<VkBuffer>(12);
	std::vector<size_t> vCounts;
	const auto Submit = [&](const auto &Batch) {
		vCounts.push_back(Batch.m_Copies.size());
		EXPECT_EQ(Batch.m_Source == VK_NULL_HANDLE, vCounts.size() == 3);
		EXPECT_EQ(Batch.m_Access, vCounts.size() == 4 ? VK_ACCESS_INDEX_READ_BIT : VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT);
	};
	for(size_t i = 0; i <= vulkan_memory::CBufferUploads::CAPACITY; ++i)
		Uploads.Append(Source, Target, {i * 8, i * 8, 4}, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT, false, Submit);
	Uploads.Append(VK_NULL_HANDLE, Target, {0, 2048, 512}, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT, false, Submit);
	Uploads.Append(VK_NULL_HANDLE, Target, {0, 2560, 512}, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT, false, Submit);
	Uploads.Append(Source, Handle<VkBuffer>(13), {0, 0, 512}, VK_ACCESS_INDEX_READ_BIT, false, Submit);
	Uploads.Flush(Submit);
	EXPECT_EQ(vCounts, (std::vector<size_t>{vulkan_memory::CBufferUploads::CAPACITY, 1, 1, 1}));
}

TEST(VulkanRenderingPipelines, SwapPassDependencyCoversLoadAfterAttachmentAndTransferReads)
{
	const auto Dependency = QmVulkanSwapPassDependency();
	EXPECT_EQ(Dependency.srcSubpass, VK_SUBPASS_EXTERNAL);
	EXPECT_EQ(Dependency.dstSubpass, 0u);
	EXPECT_EQ(Dependency.dependencyFlags & VK_DEPENDENCY_BY_REGION_BIT, 0u);
	EXPECT_NE(Dependency.dstStageMask & VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0u);
	EXPECT_NE(Dependency.srcStageMask & VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0u);
	EXPECT_NE(Dependency.srcStageMask & VK_PIPELINE_STAGE_TRANSFER_BIT, 0u);
	EXPECT_NE(Dependency.srcAccessMask & VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0u);
	EXPECT_NE(Dependency.srcAccessMask & VK_ACCESS_TRANSFER_READ_BIT, 0u);
	EXPECT_NE(Dependency.dstAccessMask & VK_ACCESS_COLOR_ATTACHMENT_READ_BIT, 0u);
	EXPECT_NE(Dependency.dstAccessMask & VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0u);
}

TEST(VulkanRenderingPipelines, PartialCaptureMirrorsYWithoutMovingTheSampleGrid)
{
	SBackdropRegions Regions;
	ASSERT_TRUE(Regions.Add({0.0f, 0.0f, 0.25f, 0.25f}));
	ASSERT_TRUE(Regions.Add({0.5f, 0.75f, 1.0f, 1.0f}));
	const auto Copy = QmVulkanCaptureBlits({1920, 1080}, {960, 540}, Regions);
	ASSERT_EQ(Copy.m_Count, 2u);
	const auto &First = Copy.m_aBlits[0];
	EXPECT_EQ(First.srcOffsets[0].x, 0);
	EXPECT_EQ(First.srcOffsets[0].y, 808);
	EXPECT_EQ(First.srcOffsets[1].x, 482);
	EXPECT_EQ(First.srcOffsets[1].y, 1080);
	EXPECT_EQ(First.dstOffsets[0].y, 136);
	EXPECT_EQ(First.dstOffsets[1].y, 0);
	const auto &Second = Copy.m_aBlits[1];
	EXPECT_EQ(Second.srcOffsets[0].x, 958);
	EXPECT_EQ(Second.srcOffsets[0].y, 0);
	EXPECT_EQ(Second.srcOffsets[1].y, 272);
	EXPECT_EQ(Second.dstOffsets[0].x, 479);
	EXPECT_EQ(Second.dstOffsets[0].y, 540);
	EXPECT_EQ(Second.dstOffsets[1].x, 960);
	EXPECT_EQ(Second.dstOffsets[1].y, 404);
	EXPECT_EQ(Second.srcSubresource.layerCount, 1u);
	EXPECT_EQ(Second.dstSubresource.aspectMask, (VkImageAspectFlags)VK_IMAGE_ASPECT_COLOR_BIT);
}

TEST(VulkanRenderingPipelines, QuarterResolutionCaptureMapsRegionsByFour)
{
	SBackdropRegions Regions;
	ASSERT_TRUE(Regions.Add({0.25f, 0.5f, 0.5f, 0.75f}));
	const auto Copy = QmVulkanCaptureBlits({3840, 2160}, {960, 540}, Regions);
	ASSERT_EQ(Copy.m_Count, 1u);
	const auto &Blit = Copy.m_aBlits[0];
	EXPECT_EQ(Blit.srcOffsets[0].x, 4 * 239);
	EXPECT_EQ(Blit.srcOffsets[0].y, 4 * (540 - 406));
	EXPECT_EQ(Blit.srcOffsets[1].x, 4 * 481);
	EXPECT_EQ(Blit.srcOffsets[1].y, 4 * (540 - 269));
	EXPECT_EQ(Blit.dstOffsets[0].x, 239);
	EXPECT_EQ(Blit.dstOffsets[0].y, 406);
	EXPECT_EQ(Blit.dstOffsets[1].x, 481);
	EXPECT_EQ(Blit.dstOffsets[1].y, 269);
}

TEST(VulkanRenderingPipelines, PaddedOverlapUsesDisjointWritesOnTheOriginalSampleGrid)
{
	SBackdropRegions Regions;
	ASSERT_TRUE(Regions.Add({0.1f, 0.1f, 0.2f, 0.2f}));
	ASSERT_TRUE(Regions.Add({0.2005f, 0.15f, 0.3f, 0.25f}));
	ASSERT_EQ(Regions.m_Count, 2);
	const auto Overlap = QmVulkanCaptureBlits({1920, 1080}, {960, 540}, Regions);
	ASSERT_GT(Overlap.m_Count, 1u);
	int Pixels = 0;
	for(uint32_t i = 0; i < Overlap.m_Count; ++i)
	{
		const auto &Blit = Overlap.m_aBlits[i];
		const auto &Min = Blit.dstOffsets[0];
		const auto &Max = Blit.dstOffsets[1];
		EXPECT_LT(Min.x, Max.x);
		EXPECT_GT(Min.y, Max.y);
		EXPECT_EQ(Blit.srcOffsets[0].x, Min.x * 2);
		EXPECT_EQ(Blit.srcOffsets[0].y, (540 - Min.y) * 2);
		EXPECT_EQ(Blit.srcOffsets[1].x, Max.x * 2);
		EXPECT_EQ(Blit.srcOffsets[1].y, (540 - Max.y) * 2);
		Pixels += (Max.x - Min.x) * (Min.y - Max.y);
		for(uint32_t j = 0; j < i; ++j)
		{
			const auto &Previous = Overlap.m_aBlits[j];
			EXPECT_TRUE(Min.x >= Previous.dstOffsets[1].x || Max.x <= Previous.dstOffsets[0].x ||
				    Max.y >= Previous.dstOffsets[0].y || Min.y <= Previous.dstOffsets[1].y);
		}
	}
	const auto A = Regions.m_aRects[0].Scissor(960, 540);
	const auto B = Regions.m_aRects[1].Scissor(960, 540);
	EXPECT_EQ(Pixels, (A.m_X1 - A.m_X0) * (A.m_Y1 - A.m_Y0) + (B.m_X1 - B.m_X0) * (B.m_Y1 - B.m_Y0) -
				  (A.m_X1 - B.m_X0) * (A.m_Y1 - B.m_Y0));
}

TEST(VulkanRenderingPipelines, CrossingBarsKeepDisjointAlignedBlitsInsteadOfFullCapture)
{
	SBackdropRegions Regions;
	for(int i = 0; i < 4; ++i)
	{
		const float Start = (16.f + i * 32.f) / 128.f;
		const float End = Start + 4.f / 128.f;
		ASSERT_TRUE(Regions.Add({0.f, Start, 1.f, End}));
		ASSERT_TRUE(Regions.Add({Start, 0.f, End, 1.f}));
	}
	// 3:2 缩放时，双线性留白后的 6 像素色带向偶数网格扩张到 8 个像素。
	const auto Copy = QmVulkanCaptureBlits({192, 192}, {128, 128}, Regions);
	ASSERT_GT(Copy.m_Count, 16u);
	ASSERT_LE(Copy.m_Count, Copy.m_aBlits.size());
	int Pixels = 0;
	for(uint32_t i = 0; i < Copy.m_Count; ++i)
	{
		const auto &Blit = Copy.m_aBlits[i];
		const auto &A = Blit.dstOffsets[0];
		const auto &B = Blit.dstOffsets[1];
		ASSERT_LT(A.x, B.x);
		ASSERT_GT(A.y, B.y);
		EXPECT_EQ(2 * Blit.srcOffsets[0].x, 3 * A.x);
		EXPECT_EQ(2 * Blit.srcOffsets[1].x, 3 * B.x);
		EXPECT_EQ(2 * Blit.srcOffsets[0].y, 3 * (128 - A.y));
		EXPECT_EQ(2 * Blit.srcOffsets[1].y, 3 * (128 - B.y));
		Pixels += (B.x - A.x) * (A.y - B.y);
		for(uint32_t j = 0; j < i; ++j)
		{
			const auto &Previous = Copy.m_aBlits[j];
			EXPECT_TRUE(A.x >= Previous.dstOffsets[1].x || B.x <= Previous.dstOffsets[0].x ||
				    B.y >= Previous.dstOffsets[0].y || A.y <= Previous.dstOffsets[1].y);
		}
	}
	EXPECT_EQ(Pixels, 128 * 128 - 96 * 96);
}

TEST(VulkanRenderingPipelines, CoprimeCaptureDimensionsKeepSingleFullCapture)
{
	SBackdropRegions Panel;
	ASSERT_TRUE(Panel.Add({0.2f, 0.3f, 0.4f, 0.5f}));
	const auto Odd = QmVulkanCaptureBlits({1921, 1081}, {961, 541}, Panel);
	ASSERT_EQ(Odd.m_Count, 1u);
	EXPECT_EQ(Odd.m_aBlits[0].srcOffsets[1].x, 1921);
	EXPECT_EQ(Odd.m_aBlits[0].srcOffsets[1].y, 1081);
	EXPECT_EQ(Odd.m_aBlits[0].dstOffsets[0].y, 541);
	EXPECT_EQ(Odd.m_aBlits[0].dstOffsets[1].x, 961);
}

TEST(VulkanRenderingPipelines, CaptureWaitsForResolvedColorWritesBeforeTransferRead)
{
	const VkImage Image = Handle<VkImage>(9);
	const auto Barrier = QmVulkanResolvedSwapCaptureBarrier(Image, QmVulkanSwapFinalLayout(false));
	EXPECT_EQ(Barrier.image, Image);
	EXPECT_EQ(Barrier.oldLayout, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
	EXPECT_EQ(Barrier.newLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
	EXPECT_EQ(Barrier.srcAccessMask, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
	EXPECT_EQ(Barrier.dstAccessMask, VK_ACCESS_TRANSFER_READ_BIT);
	EXPECT_EQ(Barrier.srcQueueFamilyIndex, VK_QUEUE_FAMILY_IGNORED);
	EXPECT_EQ(Barrier.dstQueueFamilyIndex, VK_QUEUE_FAMILY_IGNORED);
}

TEST(VulkanRenderingPipelines, TargetVariantUsesItsPassAndSingleSamplingWithoutChangingSwapInfo)
{
	VkPipelineMultisampleStateCreateInfo Multisampling{};
	Multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
	Multisampling.rasterizationSamples = VK_SAMPLE_COUNT_4_BIT;
	VkGraphicsPipelineCreateInfo Info{};
	Info.renderPass = Handle<VkRenderPass>(1);
	Info.layout = Handle<VkPipelineLayout>(3);
	Info.pMultisampleState = &Multisampling;
	VkPipeline Pipeline = VK_NULL_HANDLE;
	VkPipeline Target = VK_NULL_HANDLE;
	std::vector<VkRenderPass> vPasses;
	std::vector<VkSampleCountFlagBits> vSamples;
	EXPECT_EQ(CreateQmVulkanGraphicsPipelines(Info, Handle<VkRenderPass>(2), Pipeline, Target,
			  [&](const VkGraphicsPipelineCreateInfo &Created, VkPipeline &Output) {
				  vPasses.push_back(Created.renderPass);
				  vSamples.push_back(Created.pMultisampleState->rasterizationSamples);
				  EXPECT_EQ(Created.layout, Info.layout);
				  Output = Handle<VkPipeline>(vPasses.size());
				  return VK_SUCCESS;
			  }),
		VK_SUCCESS);
	EXPECT_EQ(vPasses, (std::vector<VkRenderPass>{Info.renderPass, Handle<VkRenderPass>(2)}));
	EXPECT_EQ(vSamples, (std::vector<VkSampleCountFlagBits>{VK_SAMPLE_COUNT_4_BIT, VK_SAMPLE_COUNT_1_BIT}));
	EXPECT_EQ(Info.renderPass, Handle<VkRenderPass>(1));
	EXPECT_EQ(Multisampling.rasterizationSamples, VK_SAMPLE_COUNT_4_BIT);
	EXPECT_NE(Pipeline, Target);
}

TEST(VulkanRenderingPipelines, FsaaChangesKeepBlurTargetSingleSampleAndSwapSamplesIntact)
{
	// 生产管线创建接口必须在各种 FSAA 倍数下保留交换链采样，而模糊目标始终单采样。
	for(const auto Samples : {VK_SAMPLE_COUNT_1_BIT, VK_SAMPLE_COUNT_2_BIT, VK_SAMPLE_COUNT_4_BIT, VK_SAMPLE_COUNT_8_BIT})
	{
		SCOPED_TRACE(static_cast<int>(Samples));
		VkPipelineMultisampleStateCreateInfo Multisampling{};
		Multisampling.rasterizationSamples = Samples;
		VkGraphicsPipelineCreateInfo Info{};
		Info.renderPass = Handle<VkRenderPass>(1);
		Info.pMultisampleState = &Multisampling;
		VkPipeline Swap = VK_NULL_HANDLE;
		VkPipeline Target = VK_NULL_HANDLE;
		int Calls = 0;
		ASSERT_EQ(CreateQmVulkanGraphicsPipelines(Info, Handle<VkRenderPass>(2), Swap, Target,
				  [&](const auto &Created, auto &Output) {
					  EXPECT_EQ(Created.pMultisampleState->rasterizationSamples, Calls == 0 ? Samples : VK_SAMPLE_COUNT_1_BIT);
					  Output = Handle<VkPipeline>(++Calls);
					  return VK_SUCCESS;
				  }),
			VK_SUCCESS);
		EXPECT_EQ(Calls, 2);
		EXPECT_EQ(Multisampling.rasterizationSamples, Samples);
		EXPECT_EQ(&SelectQmVulkanPipeline({3, false}, Swap, Target), &Target);
		if(Samples != VK_SAMPLE_COUNT_1_BIT)
			EXPECT_EQ(&SelectQmVulkanPipeline({3, true}, Swap, Target), &Swap);
		EXPECT_EQ(&SelectQmVulkanPipeline({}, Swap, Target), &Swap);
	}
}

TEST(VulkanRenderingPipelines, FilterVariantsFollowOutputAttachmentsAndShareSingleSampleOnFallback)
{
	const auto Select = [](bool Depth, int Samples, bool Available) {
		return SQmVulkanTargetFormat::Select(Samples, Depth, VK_SAMPLE_COUNT_4_BIT,
			VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_D32_SFLOAT, Available, Available);
	};
	std::array<bool, 4> aUsed{};
	for(bool Depth : {false, true})
	{
		for(int Samples : {1, 4})
		{
			const auto Output = Select(Depth, Samples, true);
			ASSERT_LT(Output.PipelineIndex(), aUsed.size());
			EXPECT_FALSE(aUsed[Output.PipelineIndex()]);
			aUsed[Output.PipelineIndex()] = true;
			EXPECT_EQ(Output.HasDepth(), Depth);
			EXPECT_EQ(Output.m_Color, Samples > 1 ? VK_FORMAT_B8G8R8A8_UNORM : VK_FORMAT_R8G8B8A8_UNORM);
			EXPECT_EQ(Select(Depth, Samples, false), Select(Depth, 1, true));
		}
	}
	EXPECT_EQ(Select(false, 1, true).PipelineIndex(), 0u);
}

TEST(VulkanRenderingPipelines, DefaultFailureStopsBeforeCreatingTargetVariant)
{
	VkGraphicsPipelineCreateInfo Info{};
	VkPipeline Pipeline = VK_NULL_HANDLE;
	VkPipeline Target = VK_NULL_HANDLE;
	int Calls = 0;
	EXPECT_EQ(CreateQmVulkanGraphicsPipelines(Info, Handle<VkRenderPass>(2), Pipeline, Target,
			  [&](const auto &, auto &) { ++Calls; return VK_ERROR_OUT_OF_DEVICE_MEMORY; }),
		VK_ERROR_OUT_OF_DEVICE_MEMORY);
	EXPECT_EQ(Calls, 1);
}

TEST(VulkanRenderingPipelines, TargetFailureIsPropagated)
{
	VkPipelineMultisampleStateCreateInfo Multisampling{};
	VkGraphicsPipelineCreateInfo Info{};
	Info.pMultisampleState = &Multisampling;
	VkPipeline Pipeline = VK_NULL_HANDLE;
	VkPipeline Target = VK_NULL_HANDLE;
	int Calls = 0;
	EXPECT_EQ(CreateQmVulkanGraphicsPipelines(Info, Handle<VkRenderPass>(2), Pipeline, Target,
			  [&](const auto &, auto &) { return ++Calls == 1 ? VK_SUCCESS : VK_ERROR_DEVICE_LOST; }),
		VK_ERROR_DEVICE_LOST);
	EXPECT_EQ(Calls, 2);
}

TEST(VulkanRenderingPipelines, DedicatedTargetPipelineIsCreatedOnce)
{
	VkGraphicsPipelineCreateInfo Info{};
	VkPipeline Pipeline = VK_NULL_HANDLE;
	VkPipeline Target = VK_NULL_HANDLE;
	int Calls = 0;
	EXPECT_EQ(CreateQmVulkanGraphicsPipelines(Info, VK_NULL_HANDLE, Pipeline, Target,
			  [&](const auto &, auto &) { ++Calls; return VK_SUCCESS; }),
		VK_SUCCESS);
	EXPECT_EQ(Calls, 1);
}

TEST(VulkanRenderingPipelines, ActiveTargetSelectsTargetVariantAndEndRestoresSwapVariant)
{
	int Swap = 1;
	int Target = 2;
	int NoVariant = 0;
	SQmVulkanTargetPass Pass;
	EXPECT_EQ(&SelectQmVulkanPipeline(Pass, Swap, Target), &Swap);
	Pass = {0, false};
	EXPECT_EQ(&SelectQmVulkanPipeline(Pass, Swap, Target), &Target);
	EXPECT_EQ(&SelectQmVulkanPipeline(Pass, Swap, NoVariant), &Swap);
	Pass = {0, true};
	EXPECT_EQ(&SelectQmVulkanPipeline(Pass, Swap, Target), &Swap);
	Pass = {};
	EXPECT_EQ(&SelectQmVulkanPipeline(Pass, Swap, Target), &Swap);
}

TEST(VulkanRenderingPipelines, OnlyMultisampledColorPassTransitionsResolvedImageAfterEnd)
{
	EXPECT_EQ(SQmVulkanTargetPass::FinalLayout(false, false), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	EXPECT_EQ(SQmVulkanTargetPass::FinalLayout(false, true), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	EXPECT_EQ(SQmVulkanTargetPass::FinalLayout(true, true), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	EXPECT_EQ(SQmVulkanTargetPass::FinalLayout(true, false), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
}

TEST(VulkanRenderingPipelines, IndependentClearsUseTheirOwnRenderAreaAndKeepWindowBackground)
{
	const VkExtent2D Window{800, 600};
	const std::array<float, 4> aSky{0.2f, 0.4f, 0.5f, 0.0f}, aGreen{0.0f, 1.0f, 0.0f, 0.0f};
	auto aWindow = aSky;
	SQmVulkanTargetPass Pass{1, true, {{0, 0}, {1600, 1200}}};
	const auto SameColor = Pass.ClearArea(Window, aWindow, aSky, false);
	EXPECT_EQ(SameColor.extent.width, 1600u);
	EXPECT_EQ(SameColor.extent.height, 1200u);
	Pass = {2, false, {{4, 7}, {120, 85}}};
	const auto Small = Pass.ClearArea(Window, aWindow, aGreen, false);
	EXPECT_EQ(Small.offset.x, 4);
	EXPECT_EQ(Small.offset.y, 7);
	EXPECT_EQ(Small.extent.width, 120u);
	EXPECT_EQ(Small.extent.height, 85u);
	EXPECT_EQ(aWindow, aSky);
	Pass = {};
	EXPECT_EQ(Pass.ClearArea(Window, aWindow, aSky, false).extent.width, 0u);
	EXPECT_EQ(Pass.ClearArea(Window, aWindow, aGreen, true).extent.width, Window.width);
	EXPECT_EQ(aWindow, aSky);
	EXPECT_EQ(Pass.ClearArea(Window, aWindow, aGreen, false).extent.height, Window.height);
	EXPECT_EQ(aWindow, aGreen);
}

TEST(VulkanRenderingPipelines, OptionalFailureCanFallbackButDeviceLossCannot)
{
	EXPECT_FALSE(QmVulkanPipelineFailureIsFatal(VK_ERROR_OUT_OF_HOST_MEMORY, false));
	EXPECT_FALSE(QmVulkanPipelineFailureIsFatal(VK_ERROR_INITIALIZATION_FAILED, false));
	EXPECT_TRUE(QmVulkanPipelineFailureIsFatal(VK_ERROR_OUT_OF_DEVICE_MEMORY, true));
	EXPECT_TRUE(QmVulkanPipelineFailureIsFatal(VK_ERROR_DEVICE_LOST, false));
}

TEST(VulkanRenderingRecovery, AllocationRetriesOnlyAfterIdleAndReclamation)
{
	std::vector<int> vEvents;
	EXPECT_EQ(RetryQmVulkanAllocation(VK_ERROR_OUT_OF_DEVICE_MEMORY, true, [&] { vEvents.push_back(1); return VK_SUCCESS; }, [&] { vEvents.push_back(2); }, [&] { vEvents.push_back(3); return VK_SUCCESS; }), VK_SUCCESS);
	EXPECT_EQ(vEvents, (std::vector<int>{1, 2, 3}));
}

TEST(VulkanRenderingRecovery, WorkerFailureDoesNotWaitReclaimOrRetry)
{
	int Calls = 0;
	EXPECT_EQ(RetryQmVulkanAllocation(VK_ERROR_OUT_OF_HOST_MEMORY, false, [&] { ++Calls; return VK_SUCCESS; }, [&] { ++Calls; }, [&] { ++Calls; return VK_SUCCESS; }), VK_ERROR_OUT_OF_HOST_MEMORY);
	EXPECT_EQ(Calls, 0);
}

TEST(VulkanRenderingRecovery, DeviceLossWhileWaitingStopsBeforeReclamation)
{
	int Calls = 0;
	EXPECT_EQ(RetryQmVulkanAllocation(VK_ERROR_OUT_OF_DEVICE_MEMORY, true, [] { return VK_ERROR_DEVICE_LOST; }, [&] { ++Calls; }, [&] { ++Calls; return VK_SUCCESS; }), VK_ERROR_DEVICE_LOST);
	EXPECT_EQ(Calls, 0);
}

TEST(VulkanRenderingRecovery, RepeatedAllocationFailureDoesNotLoop)
{
	int Retries = 0;
	EXPECT_EQ(RetryQmVulkanAllocation(VK_ERROR_OUT_OF_DEVICE_MEMORY, true, [] { return VK_SUCCESS; }, [] {}, [&] { ++Retries; return VK_ERROR_OUT_OF_DEVICE_MEMORY; }), VK_ERROR_OUT_OF_DEVICE_MEMORY);
	EXPECT_EQ(Retries, 1);
}

TEST(VulkanRenderingRecovery, NonMemoryFailureDoesNotAttemptRecovery)
{
	int Calls = 0;
	EXPECT_EQ(RetryQmVulkanAllocation(VK_ERROR_DEVICE_LOST, true, [&] { ++Calls; return VK_SUCCESS; }, [&] { ++Calls; }, [&] { ++Calls; return VK_SUCCESS; }), VK_ERROR_DEVICE_LOST);
	EXPECT_EQ(Calls, 0);
}

TEST(VulkanRenderingRecovery, ReclamationKeepsCurrentRecordingFrameResources)
{
	std::vector<size_t> vReleased;
	ReclaimQmVulkanCompletedFrames(3, 1, [&](size_t ImageIndex) { vReleased.push_back(ImageIndex); });
	EXPECT_EQ(vReleased, (std::vector<size_t>{0, 2}));
}

TEST(VulkanRenderingRecovery, SingleRecordingFrameCannotBeReclaimed)
{
	int Calls = 0;
	ReclaimQmVulkanCompletedFrames(1, 0, [&](size_t) { ++Calls; });
	EXPECT_EQ(Calls, 0);
}

TEST(VulkanRenderingRecovery, CachedHeapIsRemovedBeforeBackingMemoryIsReleased)
{
	std::vector<std::unique_ptr<int>> vpHeaps;
	vpHeaps.emplace_back(std::make_unique<int>(1));
	vpHeaps.emplace_back(std::make_unique<int>(2));
	vpHeaps.emplace_back(std::make_unique<int>(3));
	const int *pRemovedHeap = vpHeaps[1].get();
	int Releases = 0;

	const auto Next = ReleaseQmVulkanCacheHeap(vpHeaps, vpHeaps.begin() + 1, [&](const int &Heap) {
		++Releases;
		EXPECT_EQ(&Heap, pRemovedHeap);
		EXPECT_EQ(Heap, 2);
		ASSERT_EQ(vpHeaps.size(), 2u);
		EXPECT_EQ(*vpHeaps[0], 1);
		EXPECT_EQ(*vpHeaps[1], 3);
	});

	EXPECT_EQ(Releases, 1);
	ASSERT_EQ(Next, vpHeaps.begin() + 1);
	EXPECT_EQ(**Next, 3);
}

TEST(VulkanRecordingLane, APassConsumesSegmentsAndOnlyAFenceRecyclesThem)
{
	CQmVulkanRecordingLane Lane;
	unsigned Pools = 0, Resets = 0, Buffers = 0, Begins = 0, Destroys = 0;
	const auto Record = [&] {
		return Lane.GetOrBegin([&](VkCommandPool &Pool) {
			Pool = Handle<VkCommandPool>(++Pools);
			return true;
		}, [&](VkCommandPool) {
			++Resets;
			return true;
		}, [&](VkCommandPool, VkCommandBuffer &Buffer) {
			Buffer = Handle<VkCommandBuffer>(++Buffers);
			return true;
		}, [&](VkCommandBuffer) {
			++Begins;
			return true;
		});
	};
	const auto Destroy = [&](VkCommandPool) { ++Destroys; };
	ASSERT_NE(Record(), nullptr);
	const auto First = Lane.Pending();
	ASSERT_EQ(*Record(), First);
	ASSERT_EQ(Lane.Consume(), First);
	EXPECT_EQ(Lane.Pending(), VK_NULL_HANDLE);
	ASSERT_NE(Record(), nullptr);
	const auto Second = Lane.Consume();
	EXPECT_NE(Second, First);
	EXPECT_EQ(Resets, 0u);
	EXPECT_EQ(Begins, 2u);
	Lane.Retire(Destroy);
	EXPECT_EQ(Resets, 0u);
	ASSERT_EQ(*Record(), First);
	EXPECT_EQ(Lane.Consume(), First);
	ASSERT_EQ(*Record(), Second);
	EXPECT_EQ(Lane.Consume(), Second);
	EXPECT_EQ(Resets, 1u);
	EXPECT_EQ(Begins, 4u);
	EXPECT_EQ(Buffers, 2u);
	EXPECT_EQ(Pools, 1u);
	Lane.Retire(Destroy);
	for(int i = 0; i < 128; ++i)
		Lane.Retire(Destroy);
	EXPECT_EQ(Destroys, 1u);
	Lane.Release(Destroy);
	EXPECT_EQ(Destroys, 1u);
}

TEST(VulkanRecordingLane, FailedCreationResetAllocationOrBeginNeverPublishesABuffer)
{
	CQmVulkanRecordingLane Lane;
	int Created = 0, Destroyed = 0;
	const auto Record = [&](int Fail) {
		return Lane.GetOrBegin([&](VkCommandPool &Pool) {
			Pool = Handle<VkCommandPool>(1);
			if(Fail == 1)
				return false;
			++Created;
			return true;
		}, [&](VkCommandPool) { return Fail != 2; }, [&](VkCommandPool, VkCommandBuffer &Buffer) {
			Buffer = Handle<VkCommandBuffer>(2);
			return Fail != 3;
		}, [&](VkCommandBuffer) { return Fail != 4; });
	};
	const auto Destroy = [&](VkCommandPool) { ++Destroyed; };
	for(int Fail : {1, 3, 4, 2})
	{
		EXPECT_EQ(Record(Fail), nullptr);
		EXPECT_EQ(Lane.Pending(), VK_NULL_HANDLE);
		Lane.Retire(Destroy);
	}
	ASSERT_NE(Record(0), nullptr);
	EXPECT_EQ(Lane.Consume(), Handle<VkCommandBuffer>(2));
	Lane.Release(Destroy);
	EXPECT_EQ(Created, 1);
	EXPECT_EQ(Destroyed, 1);
}

TEST(VulkanRenderingRecovery, PartialCommandBufferAllocationFreesOnlyCreatedHandles)
{
	std::vector<VkCommandBuffer> vBuffers{Handle<VkCommandBuffer>(1), VK_NULL_HANDLE, Handle<VkCommandBuffer>(2)};
	std::vector<VkCommandBuffer> vFreed;
	const VkCommandPool Pool = Handle<VkCommandPool>(3);
	FreeQmVulkanCommandBuffers(Pool, vBuffers, [&](VkCommandPool CreatedPool, uint32_t Count, const VkCommandBuffer *pBuffers) {
		EXPECT_EQ(CreatedPool, Pool);
		vFreed.assign(pBuffers, pBuffers + Count);
	});
	EXPECT_EQ(vFreed, (std::vector<VkCommandBuffer>{Handle<VkCommandBuffer>(1), Handle<VkCommandBuffer>(2)}));
	EXPECT_EQ(vBuffers, std::vector<VkCommandBuffer>(3));
	FreeQmVulkanCommandBuffers(Pool, vBuffers, [](VkCommandPool, uint32_t, const VkCommandBuffer *) { ADD_FAILURE(); });
}

TEST(VulkanRenderingRecovery, FailedAllocationBatchDoesNotCallFreeWithZeroHandles)
{
	std::vector<VkCommandBuffer> vBuffers(3, VK_NULL_HANDLE);
	FreeQmVulkanCommandBuffers(Handle<VkCommandPool>(1), vBuffers,
		[](VkCommandPool, uint32_t, const VkCommandBuffer *) { ADD_FAILURE(); });
	EXPECT_EQ(vBuffers, std::vector<VkCommandBuffer>(3));
}

TEST(VulkanRenderingRecovery, SwapFailureDoesNotReinitializeFrameResources)
{
	int Calls = 0;
	EXPECT_EQ(ReinitializeQmVulkanFrameResources(-2, true, [&] { ++Calls; }, [&] { ++Calls; return 0; }), -2);
	EXPECT_EQ(Calls, 0);
}

TEST(VulkanRenderingRecovery, ImageCountChangePropagatesFrameInitializationFailure)
{
	std::vector<int> vEvents;
	EXPECT_EQ(ReinitializeQmVulkanFrameResources(0, true, [&] { vEvents.push_back(1); }, [&] { vEvents.push_back(2); return -3; }), -3);
	EXPECT_EQ(vEvents, (std::vector<int>{1, 2}));
}

TEST(VulkanRenderingRecovery, UnchangedImageCountPreservesFrameResources)
{
	int Calls = 0;
	EXPECT_EQ(ReinitializeQmVulkanFrameResources(0, false, [&] { ++Calls; }, [&] { ++Calls; return -1; }), 0);
	EXPECT_EQ(Calls, 0);
}

namespace
{
	struct STestRenderTarget
	{
		VkImage m_Image = VK_NULL_HANDLE;
		VkFramebuffer m_Framebuffer = VK_NULL_HANDLE;
		uint32_t m_Width = 0, m_Height = 0;
		SQmVulkanTargetFormat m_Attachments;
		int m_RequestedSamples = 1;
		bool m_RequestedDepth = false;
	};

	class VulkanRenderTargetLifetime : public testing::Test
	{
	protected:
		CQmVulkanRenderTargetRetirement<STestRenderTarget, 2> m_Retirement;
		int m_Waits = 0;
		int m_Submits = 0;
		bool m_Success = true;
		std::vector<STestRenderTarget> m_vReleased;

		bool Release(STestRenderTarget &Target, size_t Frame, bool Paused = false, bool Prepared = true)
		{
			return m_Retirement.Release(Target, Frame, Paused, Prepared, [this] { ++m_Waits; return m_Success; }, [this] { ++m_Submits; return m_Success; }, [this](STestRenderTarget &Old) {
				m_vReleased.push_back(std::exchange(Old, {}));
			});
		}

		void Complete(size_t Frame)
		{
			m_Retirement.Reclaim(Frame, [this](STestRenderTarget &Old) {
				m_vReleased.push_back(std::exchange(Old, {}));
			});
		}

		void CompleteAll()
		{
			m_Retirement.ReclaimAfterGraphicsIdle([this](STestRenderTarget &Old) {
				m_vReleased.push_back(std::exchange(Old, {}));
			});
		}
	};
}

TEST_F(VulkanRenderTargetLifetime, PausedRequestRestoresOnceAtFirstWriteWithOriginalSizeAndDepth)
{
	STestRenderTarget Target;
	Target.m_Width = 320;
	Target.m_Height = 180;
	Target.m_RequestedDepth = true;
	const SQmVulkanTargetFormat Format{VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_D32_SFLOAT, VK_SAMPLE_COUNT_4_BIT};
	Target.m_RequestedSamples = 4;
	unsigned Creates = 0;
	const auto Write = [&] {
		return PrepareQmVulkanTargetWrite(Target, 2, Format, [&](auto &Old) { return Release(Old, 0); }, [&](const auto &Request) {
				++Creates;
				EXPECT_EQ(Request.m_TargetId, 2);
				EXPECT_EQ(Request.m_Width, 320);
				EXPECT_EQ(Request.m_Height, 180);
				EXPECT_TRUE(Request.m_WithDepth);
				EXPECT_EQ(Request.m_SampleCount, 4);
				Target = {Handle<VkImage>(1), Handle<VkFramebuffer>(2), 320, 180, Format, 4, true};
				return true; });
	};
	ASSERT_TRUE(Write());
	ASSERT_TRUE(Write());
	EXPECT_EQ(Creates, 1u);
	EXPECT_EQ(m_Waits, 0);
	EXPECT_EQ(m_Submits, 0);
}

TEST_F(VulkanRenderTargetLifetime, ChangedAttachmentRetiresPriorSamplingUntilFrameCompletion)
{
	STestRenderTarget Target{Handle<VkImage>(1), Handle<VkFramebuffer>(2), 320, 180, {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_UNDEFINED, VK_SAMPLE_COUNT_4_BIT}, 4};
	const auto Write = [&](VkSampleCountFlagBits Samples, VkFormat Format, bool Accept) {
		const auto Selected = SQmVulkanTargetFormat::Select(Target.m_RequestedSamples, false, Samples, VK_FORMAT_R8G8B8A8_UNORM, Format, VK_FORMAT_UNDEFINED, true, false);
		return PrepareQmVulkanTargetWrite(Target, 2, Selected, [&](auto &Old) { return Accept && Release(Old, 3); }, [&](const auto &Request) {
				EXPECT_EQ(Request.m_SampleCount, 4);
				Target = {Handle<VkImage>(10 + m_vReleased.size()), Handle<VkFramebuffer>(7), 320, 180, Selected, 4};
				return true; });
	};
	ASSERT_FALSE(Write(VK_SAMPLE_COUNT_4_BIT, VK_FORMAT_R8G8B8A8_UNORM, false));
	EXPECT_EQ(Target.m_Image, Handle<VkImage>(1));
	ASSERT_TRUE(Write(VK_SAMPLE_COUNT_4_BIT, VK_FORMAT_R8G8B8A8_UNORM, true));
	EXPECT_EQ(Target.m_Image, Handle<VkImage>(10));
	Complete(1);
	EXPECT_TRUE(m_vReleased.empty());
	Complete(3);
	ASSERT_EQ(m_vReleased.size(), 1u);
	EXPECT_EQ(m_vReleased[0].m_Image, Handle<VkImage>(1));
	ASSERT_TRUE(Write(VK_SAMPLE_COUNT_1_BIT, VK_FORMAT_R8G8B8A8_UNORM, true));
	EXPECT_EQ(Target.m_Attachments.m_Samples, VK_SAMPLE_COUNT_1_BIT);
	EXPECT_EQ(Target.m_Image, Handle<VkImage>(11));
	EXPECT_TRUE(Write(VK_SAMPLE_COUNT_1_BIT, VK_FORMAT_B8G8R8A8_UNORM, false));
	EXPECT_EQ(m_Submits, 0);
	EXPECT_EQ(m_Waits, 0);
}

TEST_F(VulkanRenderTargetLifetime, ReusesAvailableFormatUntilDepthOrSamplingActuallyChanges)
{
	STestRenderTarget Target;
	Target.m_Width = 800;
	Target.m_Height = 600;
	Target.m_RequestedDepth = true;
	Target.m_RequestedSamples = 4;
	int Creates = 0;
	const auto Write = [&](VkFormat Depth, bool ColorMsaa, bool DepthMsaa) {
		const auto Format = SQmVulkanTargetFormat::Select(Target.m_RequestedSamples, Target.m_RequestedDepth, VK_SAMPLE_COUNT_4_BIT,
			VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM, Depth, ColorMsaa, DepthMsaa);
		return PrepareQmVulkanTargetWrite(Target, 1, Format, [&](auto &Old) { return Release(Old, 0); }, [&](const auto &Request) {
				EXPECT_TRUE(Request.m_WithDepth);
				EXPECT_EQ(Request.m_SampleCount, 4);
				EXPECT_EQ(Target.m_Width, 0u);
				++Creates;
				Target = {Handle<VkImage>(Creates), Handle<VkFramebuffer>(2), 800, 600, Format, Request.m_SampleCount, Request.m_WithDepth};
				return true; });
	};
	ASSERT_TRUE(Write(VK_FORMAT_UNDEFINED, false, false));
	ASSERT_TRUE(Write(VK_FORMAT_UNDEFINED, false, false));
	EXPECT_EQ(Creates, 1);
	EXPECT_FALSE(Target.m_Attachments.HasDepth());
	EXPECT_FALSE(Target.m_Attachments.Multisampled());
	ASSERT_TRUE(Write(VK_FORMAT_D32_SFLOAT, true, false));
	ASSERT_TRUE(Write(VK_FORMAT_D32_SFLOAT, true, false));
	EXPECT_EQ(Creates, 2);
	EXPECT_TRUE(Target.m_Attachments.HasDepth());
	EXPECT_FALSE(Target.m_Attachments.Multisampled());
	Complete(0);
	ASSERT_TRUE(Write(VK_FORMAT_D32_SFLOAT, true, true));
	EXPECT_EQ(Creates, 3);
	EXPECT_TRUE(Target.m_Attachments.Multisampled());
	ASSERT_TRUE(Write(VK_FORMAT_D16_UNORM, true, true));
	EXPECT_EQ(Creates, 4);
	EXPECT_EQ(Target.m_Attachments.m_Depth, VK_FORMAT_D16_UNORM);
	EXPECT_EQ(m_Waits + m_Submits, 0);
}

TEST_F(VulkanRenderTargetLifetime, ATargetDestroyedWhilePausedWaitsForEarlierGpuWork)
{
	STestRenderTarget Target{Handle<VkImage>(1)};
	EXPECT_TRUE(Release(Target, 0, true));
	EXPECT_EQ(m_Waits, 1);
	EXPECT_EQ(m_Submits, 0);
	ASSERT_EQ(m_vReleased.size(), 1u);
	EXPECT_EQ(m_vReleased.front().m_Image, Handle<VkImage>(1));
}

TEST_F(VulkanRenderTargetLifetime, FailedIdleWaitKeepsThePausedTargetOwned)
{
	STestRenderTarget Target{Handle<VkImage>(1)};
	m_Success = false;
	EXPECT_FALSE(Release(Target, 0, true));
	EXPECT_EQ(m_Waits, 1);
	EXPECT_EQ(m_Submits, 0);
	EXPECT_EQ(Target.m_Image, Handle<VkImage>(1));
	Complete(0);
	EXPECT_TRUE(m_vReleased.empty());
}

TEST_F(VulkanRenderTargetLifetime, ReusedSlotKeepsNewHandlesWhileOnlyCompletedFramesAreReleased)
{
	STestRenderTarget Target{Handle<VkImage>(1), Handle<VkFramebuffer>(11)};
	ASSERT_TRUE(Release(Target, 4));
	EXPECT_EQ(Target.m_Image, VK_NULL_HANDLE);
	EXPECT_EQ(Target.m_Framebuffer, VK_NULL_HANDLE);
	Target = {Handle<VkImage>(2), Handle<VkFramebuffer>(12)};
	ASSERT_TRUE(Release(Target, 1));
	Target = {Handle<VkImage>(3), Handle<VkFramebuffer>(13)};
	EXPECT_EQ(m_Waits, 0);
	EXPECT_EQ(m_Submits, 0);
	Complete(0);
	EXPECT_TRUE(m_vReleased.empty());
	Complete(1);
	Complete(1);
	ASSERT_EQ(m_vReleased.size(), 1u);
	EXPECT_EQ(m_vReleased[0].m_Image, Handle<VkImage>(2));
	EXPECT_EQ(m_vReleased[0].m_Framebuffer, Handle<VkFramebuffer>(12));
	Complete(4);
	ASSERT_EQ(m_vReleased.size(), 2u);
	EXPECT_EQ(m_vReleased[1].m_Image, Handle<VkImage>(1));
	EXPECT_EQ(m_vReleased[1].m_Framebuffer, Handle<VkFramebuffer>(11));
	EXPECT_EQ(Target.m_Image, Handle<VkImage>(3));
	EXPECT_EQ(Target.m_Framebuffer, Handle<VkFramebuffer>(13));
}

TEST_F(VulkanRenderTargetLifetime, FullQueueSubmitsBeforeReleasingAndReusesReclaimedCapacity)
{
	STestRenderTarget First{Handle<VkImage>(1)};
	STestRenderTarget Second{Handle<VkImage>(2)};
	STestRenderTarget Third{Handle<VkImage>(3)};
	ASSERT_TRUE(Release(First, 0));
	ASSERT_TRUE(Release(Second, 1));
	m_Success = false;
	EXPECT_FALSE(Release(Third, 1));
	EXPECT_EQ(m_Submits, 1);
	EXPECT_EQ(Third.m_Image, Handle<VkImage>(3));
	EXPECT_TRUE(m_vReleased.empty());
	m_Success = true;
	EXPECT_TRUE(Release(Third, 1));
	EXPECT_EQ(m_Submits, 2);
	ASSERT_EQ(m_vReleased.size(), 3u);
	EXPECT_EQ(m_vReleased[0].m_Image, Handle<VkImage>(1));
	EXPECT_EQ(m_vReleased[1].m_Image, Handle<VkImage>(2));
	EXPECT_EQ(m_vReleased[2].m_Image, Handle<VkImage>(3));
	STestRenderTarget Fourth{Handle<VkImage>(4)};
	STestRenderTarget Fifth{Handle<VkImage>(5)};
	EXPECT_TRUE(Release(Fourth, 1));
	EXPECT_TRUE(Release(Fifth, 1));
	EXPECT_EQ(m_Submits, 2);
	Complete(0);
	EXPECT_EQ(m_vReleased.size(), 3u);
	Complete(1);
	ASSERT_EQ(m_vReleased.size(), 5u);
	EXPECT_EQ(m_vReleased[3].m_Image, Handle<VkImage>(4));
	EXPECT_EQ(m_vReleased[4].m_Image, Handle<VkImage>(5));
}

TEST_F(VulkanRenderTargetLifetime, OnlySuccessfulPausedWaitDrainsEarlierFrames)
{
	STestRenderTarget Prior{Handle<VkImage>(1)};
	STestRenderTarget Current{Handle<VkImage>(2)};
	ASSERT_TRUE(Release(Prior, 2));
	m_Success = false;
	EXPECT_FALSE(Release(Current, 0, true));
	EXPECT_EQ(Current.m_Image, Handle<VkImage>(2));
	EXPECT_TRUE(m_vReleased.empty());
	m_Success = true;
	ASSERT_TRUE(Release(Current, 0, true));
	EXPECT_EQ(m_Waits, 2);
	EXPECT_EQ(m_Submits, 0);
	Complete(2);
	ASSERT_EQ(m_vReleased.size(), 2u);
	EXPECT_EQ(m_vReleased[0].m_Image, Handle<VkImage>(1));
	EXPECT_EQ(m_vReleased[1].m_Image, Handle<VkImage>(2));
}

TEST_F(VulkanRenderTargetLifetime, DeviceIdleBeforeSwapchainReplacementReleasesAllOldSlotsOnlyOnce)
{
	STestRenderTarget First{Handle<VkImage>(1)};
	STestRenderTarget Second{Handle<VkImage>(2)};
	ASSERT_TRUE(Release(First, 1));
	ASSERT_TRUE(Release(Second, 3));
	First = {Handle<VkImage>(3)};
	CompleteAll();
	CompleteAll();
	Complete(3);
	ASSERT_EQ(m_vReleased.size(), 2u);
	EXPECT_EQ(First.m_Image, Handle<VkImage>(3));
	ASSERT_TRUE(Release(First, 0));
	EXPECT_EQ(m_Submits, 0);
	Complete(0);
	ASSERT_EQ(m_vReleased.size(), 3u);
	EXPECT_EQ(m_vReleased[2].m_Image, Handle<VkImage>(3));
}

TEST_F(VulkanRenderTargetLifetime, InterruptedReclaimKeepsOnlyUnreleasedHandlesForShutdown)
{
	STestRenderTarget First{Handle<VkImage>(1), Handle<VkFramebuffer>(11)};
	STestRenderTarget Second{Handle<VkImage>(2), Handle<VkFramebuffer>(12)};
	ASSERT_TRUE(Release(First, 0));
	ASSERT_TRUE(Release(Second, 1));
	EXPECT_THROW(m_Retirement.ReclaimAfterGraphicsIdle([this](STestRenderTarget &Old) {
		if(Old.m_Image == Handle<VkImage>(2))
		{
			Old.m_Framebuffer = VK_NULL_HANDLE;
			throw std::bad_alloc();
		}
		m_vReleased.push_back(std::exchange(Old, {}));
	}), std::bad_alloc);
	ASSERT_EQ(m_vReleased.size(), 1u);
	CompleteAll();
	Complete(1);
	ASSERT_EQ(m_vReleased.size(), 2u);
	EXPECT_EQ(m_vReleased[0].m_Framebuffer, Handle<VkFramebuffer>(11));
	EXPECT_EQ(m_vReleased[1].m_Image, Handle<VkImage>(2));
	EXPECT_EQ(m_vReleased[1].m_Framebuffer, VK_NULL_HANDLE);
}

TEST_F(VulkanRenderTargetLifetime, UnpreparedFrameCannotOwnDeferredResources)
{
	STestRenderTarget Target{Handle<VkImage>(1)};
	EXPECT_TRUE(Release(Target, 1, false, false));
	EXPECT_EQ(m_Submits, 0);
	EXPECT_EQ(m_Waits, 1);
	ASSERT_EQ(m_vReleased.size(), 1u);
	EXPECT_EQ(m_vReleased.front().m_Image, Handle<VkImage>(1));
}

TEST_F(VulkanRenderTargetLifetime, MemoryRecoveryDefersTargetsOwnedByTheRecordingImage)
{
	STestRenderTarget Recording{Handle<VkImage>(1)};
	STestRenderTarget Completed{Handle<VkImage>(2)};
	ASSERT_TRUE(Release(Recording, 0));
	ASSERT_TRUE(Release(Completed, 2));
	ReclaimQmVulkanCompletedFrames(3, 0, [this](size_t Index) { Complete(Index); });
	ASSERT_EQ(m_vReleased.size(), 1u);
	EXPECT_EQ(m_vReleased.front().m_Image, Handle<VkImage>(2));
	Complete(0);
	ASSERT_EQ(m_vReleased.size(), 2u);
	EXPECT_EQ(m_vReleased.back().m_Image, Handle<VkImage>(1));
}

TEST(VulkanRenderingReadback, OffscreenReadbackInvalidatesTheWholeAllocationFromZero)
{
	const VkDeviceMemory Memory = Handle<VkDeviceMemory>(1);
	const VkMappedMemoryRange Range = QmVulkanReadbackMemoryRange(Memory);
	EXPECT_EQ(Range.sType, VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE);
	EXPECT_EQ(Range.memory, Memory);
	EXPECT_EQ(Range.offset, 0u);
	EXPECT_EQ(Range.size, VK_WHOLE_SIZE);
}

TEST(VulkanRenderingReadback, WindowReadbackMakesOnlyTheCopiedBytesVisibleAndRestoresPresentation)
{
	const auto Swap = Handle<VkImage>(1);
	const auto Host = Handle<VkBuffer>(2);
	const auto Copy = SQmVulkanWindowCopy::Plan({1280, 720}, {1280, 720}, std::nullopt);
	ASSERT_TRUE(Copy);
	EXPECT_EQ(Copy->m_Region.imageExtent.width, 1280u);
	EXPECT_EQ(Copy->m_Region.imageExtent.height, 720u);
	EXPECT_EQ(Copy->m_Region.bufferRowLength, 0u);
	EXPECT_EQ(Copy->m_Region.bufferImageHeight, 0u);
	EXPECT_EQ(Copy->m_Bytes, 1280u * 720u * 4u);
	const auto Barriers = QmVulkanWindowCopyBarriers(Swap, QmVulkanSwapFinalLayout(false), Host, Copy->m_Bytes);
	EXPECT_EQ(Barriers.m_Source.image, Swap);
	EXPECT_EQ(Barriers.m_Source.srcAccessMask, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
	EXPECT_EQ(Barriers.m_Source.dstAccessMask, VK_ACCESS_TRANSFER_READ_BIT);
	EXPECT_EQ(Barriers.m_Source.newLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
	EXPECT_EQ(Barriers.m_Host.buffer, Host);
	EXPECT_EQ(Barriers.m_Host.size, Copy->m_Bytes);
	EXPECT_EQ(Barriers.m_Host.srcAccessMask, VK_ACCESS_TRANSFER_WRITE_BIT);
	EXPECT_EQ(Barriers.m_Host.dstAccessMask, VK_ACCESS_HOST_READ_BIT);
	ASSERT_TRUE(Barriers.m_Restore);
	EXPECT_EQ(Barriers.m_Restore->image, Swap);
	EXPECT_EQ(Barriers.m_Restore->oldLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
	EXPECT_EQ(Barriers.m_Restore->newLayout, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
	EXPECT_EQ(Barriers.m_Restore->srcAccessMask, VK_ACCESS_TRANSFER_READ_BIT);
}

TEST(VulkanRenderingReadback, HeadlessSampleReadsOnePixelAndDoesNotTransitionToPresent)
{
	const auto Copy = SQmVulkanWindowCopy::Plan({1920, 1080}, {1920, 1080}, ivec2(1919, 1079));
	ASSERT_TRUE(Copy);
	EXPECT_EQ(Copy->m_Bytes, 4u);
	EXPECT_EQ(Copy->m_Region.imageExtent.width, 1u);
	EXPECT_EQ(Copy->m_Region.imageExtent.height, 1u);
	EXPECT_EQ(Copy->m_Region.imageOffset.x, 1919);
	EXPECT_EQ(Copy->m_Region.imageOffset.y, 1079);
	EXPECT_EQ(Copy->PixelOffset({1919, 1079}), 0u);
	EXPECT_FALSE(Copy->PixelOffset({0, 0}));
	EXPECT_FALSE(Copy->PixelOffset({1920, 1079}));
	const auto Barriers = QmVulkanWindowCopyBarriers(Handle<VkImage>(1), QmVulkanSwapFinalLayout(true), Handle<VkBuffer>(2), Copy->m_Bytes);
	EXPECT_EQ(Barriers.m_Source.oldLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
	EXPECT_EQ(Barriers.m_Source.newLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
	EXPECT_EQ(Barriers.m_Host.size, 4u);
	EXPECT_FALSE(Barriers.m_Restore);
}

TEST(VulkanRenderingReadback, CroppedScreenshotsAndDirectSamplesUseTheSamePhysicalRowStride)
{
	const auto Copy = SQmVulkanWindowCopy::Plan({4, 3}, {2, 2}, std::nullopt);
	ASSERT_TRUE(Copy);
	EXPECT_EQ(Copy->m_Viewport.width, 2u);
	EXPECT_EQ(Copy->m_Viewport.height, 2u);
	EXPECT_EQ(Copy->m_Bytes, 48u);
	EXPECT_EQ(Copy->RowBytes(), 16u);
	EXPECT_EQ(Copy->PixelOffset({1, 1}), 20u);
	EXPECT_EQ(Copy->PixelOffset({3, 2}), 44u);
	EXPECT_FALSE(Copy->PixelOffset({4, 2}));
	EXPECT_FALSE(Copy->PixelOffset({0, -1}));
	EXPECT_FALSE(SQmVulkanWindowCopy::Plan({4, 3}, {4, 4}, std::nullopt));
	EXPECT_FALSE(SQmVulkanWindowCopy::Plan({4, 3}, {4, 3}, ivec2(4, 0)));
	EXPECT_FALSE(SQmVulkanWindowCopy::Plan({4, 3}, {4, 3}, ivec2(-1, 0)));
	EXPECT_FALSE(SQmVulkanWindowCopy::Plan({0, 3}, {}, std::nullopt));
	constexpr uint32_t Max = std::numeric_limits<uint32_t>::max();
	EXPECT_FALSE(SQmVulkanWindowCopy::Plan({Max, Max}, {Max, Max}, std::nullopt));
}

TEST(VulkanSwapPassPlan, UninterruptedFrameClearsAndDiscardsMultisampling)
{
	CQmVulkanSwapPassPlan Plan;
	Plan.Begin(false);
	int Calls = 0;
	EXPECT_TRUE(Plan.Flush(true, false, [&](bool Load, bool Store) {
		++Calls;
		EXPECT_FALSE(Load);
		EXPECT_FALSE(Store);
		return true;
	}));
	EXPECT_TRUE(Plan.Flush(true, false, [&](bool, bool) { ++Calls; return true; }));
	EXPECT_EQ(Calls, 1);
}

TEST(VulkanSwapPassPlan, CapturePreservesSamplesAndFinalOverlayDiscardsThem)
{
	CQmVulkanSwapPassPlan Plan;
	std::vector<std::pair<bool, bool>> vPasses;
	auto Record = [&](bool Load, bool Store) { vPasses.emplace_back(Load, Store); return true; };
	Plan.Begin(false);
	EXPECT_TRUE(Plan.Flush(true, true, Record));
	Plan.Begin(true);
	// 连续离屏模糊只调整目标，不产生交换链绘制或额外 resolve。
	EXPECT_TRUE(Plan.Flush(false, true, Record));
	Plan.Begin(true);
	EXPECT_TRUE(Plan.Flush(false, true, Record));
	Plan.Begin(true);
	EXPECT_TRUE(Plan.Flush(true, false, Record));
	EXPECT_EQ(vPasses, (std::vector<std::pair<bool, bool>>{{false, true}, {true, false}}));
}

TEST(VulkanSwapPassPlan, EmptyFirstFrameStillClearsButEmptyResumeDoesNotResolve)
{
	CQmVulkanSwapPassPlan Plan;
	int Calls = 0;
	auto Record = [&](bool Load, bool Store) { ++Calls; EXPECT_FALSE(Load); EXPECT_FALSE(Store); return true; };
	Plan.Begin(false);
	EXPECT_TRUE(Plan.Flush(false, false, Record));
	Plan.Begin(true);
	EXPECT_TRUE(Plan.Flush(false, false, Record));
	EXPECT_EQ(Calls, 1);
}

TEST(VulkanSwapPassPlan, FailedRecordingPropagatesWithoutConsumingPendingPass)
{
	CQmVulkanSwapPassPlan Plan;
	Plan.Begin(false);
	EXPECT_FALSE(Plan.Flush(true, true, [](bool, bool) { return false; }));
	int Calls = 0;
	EXPECT_TRUE(Plan.Flush(true, true, [&](bool Load, bool Store) { ++Calls; EXPECT_FALSE(Load); EXPECT_TRUE(Store); return true; }));
	EXPECT_EQ(Calls, 1);
	// 新帧不能继承上一帧的 LOAD。
	Plan.Begin(false);
	EXPECT_TRUE(Plan.Flush(true, false, [](bool Load, bool Store) { EXPECT_FALSE(Load); EXPECT_FALSE(Store); return true; }));
}

namespace
{
	class CVulkanBackgroundQuad : public testing::Test
	{
	protected:
		CQmVulkanSwapPassPlan m_Plan;
		CCommandBuffer::SCommand_Render m_Draw;
		std::array<GL_SVertex, 4> m_aVertices{};
		VkClearValue m_Clear{{{0.5f, 0.25f, 0.f, 0.f}}};

		void SetUp() override
		{
			m_Plan.Begin(false);
			m_Draw.m_State.m_ScreenBR = vec2(1920.f, 1080.f);
			m_Draw.m_State.m_BlendMode = EBlendMode::ALPHA;
			m_Draw.m_PrimType = EPrimitiveType::QUADS;
			m_Draw.m_PrimCount = 1;
			m_Draw.m_pVertices = m_aVertices.data();
			m_aVertices[0].m_Pos = vec2(0.f, 0.f);
			m_aVertices[1].m_Pos = vec2(1920.f, 0.f);
			m_aVertices[2].m_Pos = vec2(1920.f, 1080.f);
			m_aVertices[3].m_Pos = vec2(0.f, 1080.f);
			for(auto &Vertex : m_aVertices)
				Vertex.m_Color = GL_SColor(17, 83, 209, 255);
		}

		bool Fold(VkFormat Format = VK_FORMAT_B8G8R8A8_UNORM)
		{
			return m_Plan.TryFoldBackgroundQuad(m_Draw, Format, m_Clear);
		}
	};
}

TEST_F(CVulkanBackgroundQuad, InlinePassFoldsOnlyBeforeDrawingAndOpensOnce)
{
	m_Plan.Begin(false, true);
	ASSERT_TRUE(Fold());
	int Opened = 0;
	const auto Start = [&](bool Load) {
		++Opened;
		EXPECT_FALSE(Load);
	};
	EXPECT_TRUE(m_Plan.TryBeginInline(Start));
	EXPECT_FALSE(Fold());
	EXPECT_TRUE(m_Plan.TryBeginInline(Start));
	EXPECT_EQ(Opened, 1);
	EXPECT_TRUE(m_Plan.EndInline());
	EXPECT_FALSE(m_Plan.EndInline());
	EXPECT_FALSE(m_Plan.TryBeginInline(Start));
	EXPECT_FALSE(Fold());
	EXPECT_EQ(Opened, 1);
}

TEST(VulkanSwapPassPlan, InlineResumeLoadsOnlyWhenThereAreDraws)
{
	CQmVulkanSwapPassPlan Plan;
	int Clears = 0;
	const auto Record = [&](bool Load, bool) {
		EXPECT_FALSE(Load);
		++Clears;
		return true;
	};
	Plan.Begin(false, true);
	EXPECT_FALSE(Plan.EndInline());
	ASSERT_TRUE(Plan.Flush(false, true, Record));
	EXPECT_EQ(Clears, 1);
	Plan.Begin(true, true);
	EXPECT_FALSE(Plan.EndInline());
	ASSERT_TRUE(Plan.Flush(false, true, Record));
	EXPECT_EQ(Clears, 1);
	Plan.Begin(true, true);
	int Loads = 0;
	ASSERT_TRUE(Plan.TryBeginInline([&](bool Load) { Loads += Load; }));
	EXPECT_EQ(Loads, 1);
	EXPECT_FALSE(Plan.Flush(true, false, Record));
	EXPECT_TRUE(Plan.EndInline());
	EXPECT_TRUE(Plan.Flush(true, false, Record));
	EXPECT_EQ(Clears, 1);
}

TEST(VulkanSwapPassPlan, DeferredRecordingDoesNotOpenAnInlinePass)
{
	CQmVulkanSwapPassPlan Plan;
	int Opened = 0;
	Plan.Begin(false);
	EXPECT_FALSE(Plan.TryBeginInline([&](bool) { ++Opened; }));
	EXPECT_FALSE(Plan.EndInline());
	EXPECT_EQ(Opened, 0);
	EXPECT_TRUE(Plan.Flush(true, true, [&](bool Load, bool Store) {
		EXPECT_FALSE(Load);
		EXPECT_TRUE(Store);
		++Opened;
		return true;
	}));
	EXPECT_EQ(Opened, 1);
}

TEST_F(CVulkanBackgroundQuad, OpaqueColorKeepsLogicalRgbaAndStillRecordsEmptyClear)
{
	ASSERT_TRUE(Fold());
	EXPECT_FLOAT_EQ(m_Clear.color.float32[0], 17.f / 255.f);
	EXPECT_FLOAT_EQ(m_Clear.color.float32[1], 83.f / 255.f);
	EXPECT_FLOAT_EQ(m_Clear.color.float32[2], 209.f / 255.f);
	EXPECT_FLOAT_EQ(m_Clear.color.float32[3], 1.f);
	m_Draw.m_State.m_BlendMode = EBlendMode::NONE;
	ASSERT_TRUE(Fold(VK_FORMAT_R8G8B8A8_UNORM));
	bool Recorded = false;
	EXPECT_TRUE(m_Plan.Flush(false, false, [&](bool Load, bool) { Recorded = !Load; return true; }));
	EXPECT_TRUE(Recorded);
	EXPECT_FALSE(Fold());
	m_Plan.Begin(true);
	EXPECT_FALSE(Fold());
}

TEST_F(CVulkanBackgroundQuad, KeepsDrawsThatMayNeedPreviousPixelsOrDifferentColors)
{
	EXPECT_FALSE(Fold(VK_FORMAT_B8G8R8A8_SRGB));
	m_Draw.m_State.m_Texture = 0;
	EXPECT_FALSE(Fold());
	m_Draw.m_State.m_Texture = -1;
	m_Draw.m_State.m_ClipEnable = true;
	EXPECT_FALSE(Fold());
	m_Draw.m_State.m_ClipEnable = false;
	m_Draw.m_State.m_BlendMode = EBlendMode::ADDITIVE;
	EXPECT_FALSE(Fold());
	m_Draw.m_State.m_BlendMode = EBlendMode::ALPHA;
	m_aVertices[3].m_Color.g = 84;
	EXPECT_FALSE(Fold());
	for(auto &Vertex : m_aVertices)
		Vertex.m_Color = GL_SColor(17, 83, 209, 254);
	EXPECT_FALSE(Fold());
	EXPECT_EQ(m_Clear.color.float32[0], 0.5f);
	EXPECT_EQ(m_Clear.color.float32[3], 0.f);
}

TEST_F(CVulkanBackgroundQuad, RequiresOneFullScreenQuadInScreenOrder)
{
	m_Draw.m_PrimType = EPrimitiveType::TRIANGLES;
	EXPECT_FALSE(Fold());
	m_Draw.m_PrimType = EPrimitiveType::QUADS;
	m_Draw.m_PrimCount = 2;
	EXPECT_FALSE(Fold());
	m_Draw.m_PrimCount = 1;
	m_Draw.m_State.m_ScreenTL.x = -1.f;
	EXPECT_FALSE(Fold());
	m_Draw.m_State.m_ScreenTL.x = 0.f;
	std::swap(m_aVertices[2], m_aVertices[3]);
	EXPECT_FALSE(Fold());
	std::swap(m_aVertices[2], m_aVertices[3]);
	m_aVertices[1].m_Pos.x -= 1.f;
	EXPECT_FALSE(Fold());
	m_Draw.m_pVertices = nullptr;
	EXPECT_FALSE(Fold());
	EXPECT_EQ(m_Clear.color.float32[0], 0.5f);
}

TEST(VulkanTargetSampling, ReadOnlyTargetsDoNotInterruptRecording)
{
	constexpr auto Ready = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	EXPECT_EQ(QmVulkanTargetSamplePlan(1, -1, Ready), EQmVulkanTargetSample::READY);
	EXPECT_EQ(QmVulkanTargetSamplePlan(1, 0, Ready), EQmVulkanTargetSample::READY);
	EXPECT_EQ(QmVulkanTargetSamplePlan(1, 1, Ready), EQmVulkanTargetSample::SKIP);
	EXPECT_EQ(QmVulkanTargetSamplePlan(-1, -1, Ready), EQmVulkanTargetSample::SKIP);
}

TEST(VulkanTargetSampling, OnlyTransitionPopulatedImagesOutsideAnOffscreenPass)
{
	EXPECT_EQ(QmVulkanTargetSamplePlan(0, -1, VK_IMAGE_LAYOUT_UNDEFINED), EQmVulkanTargetSample::SKIP);
	EXPECT_EQ(QmVulkanTargetSamplePlan(0, -1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL), EQmVulkanTargetSample::TRANSITION);
	EXPECT_EQ(QmVulkanTargetSamplePlan(0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL), EQmVulkanTargetSample::SKIP);
	EXPECT_EQ(QmVulkanTargetSamplePlan(0, 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL), EQmVulkanTargetSample::SKIP);
}
