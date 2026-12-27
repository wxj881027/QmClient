#include <engine/client/backend/vulkan/vulkan_rendering_lifecycle.h>

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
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

	VkMappedMemoryRange FlushRange(uintptr_t Memory, VkDeviceSize Offset, VkDeviceSize Size)
	{
		return {VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, Handle<VkDeviceMemory>(Memory), Offset, Size};
	}
}

TEST(VulkanCommandBufferReset, ReusesStorageOnlyWithKnownAvailableMemory)
{
	constexpr uint64_t MIB = 1024 * 1024;
	constexpr VkCommandBufferResetFlags Release = VK_COMMAND_BUFFER_RESET_RELEASE_RESOURCES_BIT;
	EXPECT_EQ(QmVulkanCommandBufferResetFlags(0, 0), Release);
	EXPECT_EQ(QmVulkanCommandBufferResetFlags(1024 * MIB, 1025 * MIB), Release);
	EXPECT_EQ(QmVulkanCommandBufferResetFlags(1024 * MIB, 768 * MIB), Release);
	EXPECT_EQ(QmVulkanCommandBufferResetFlags(1024 * MIB, 767 * MIB), 0u);
	EXPECT_EQ(QmVulkanCommandBufferResetFlags(8192 * MIB, 7168 * MIB), Release);
	EXPECT_EQ(QmVulkanCommandBufferResetFlags(8192 * MIB, 7000 * MIB), 0u);
}

TEST(VulkanQuadIndexUpload, WritesOnlyTheRequestedMappedRegionWithMatchingTriangleWinding)
{
	const std::array<uint32_t, 12> aExpected{0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
	std::array<uint8_t, sizeof(aExpected) + 2> aMapped{};
	aMapped.fill(0xff);
	ASSERT_TRUE(WriteQmVulkanQuadIndices(aExpected.size(), [&](size_t Size) {
		EXPECT_EQ(Size, sizeof(aExpected));
		return Size == sizeof(aExpected) ? aMapped.data() + 1 : nullptr;
	}));
	EXPECT_EQ(aMapped.front(), 0xff);
	EXPECT_EQ(std::memcmp(aMapped.data() + 1, aExpected.data(), sizeof(aExpected)), 0);
	EXPECT_EQ(aMapped.back(), 0xff);
}

TEST(VulkanQuadIndexUpload, InvalidCountsAreRejectedBeforeAllocating)
{
	int Calls = 0;
	const auto Map = [&](size_t) -> void * { ++Calls; return nullptr; };
	EXPECT_FALSE(WriteQmVulkanQuadIndices(0, Map));
	EXPECT_FALSE(WriteQmVulkanQuadIndices(7, Map));
	constexpr size_t Limit = std::numeric_limits<size_t>::max();
	EXPECT_FALSE(WriteQmVulkanQuadIndices(Limit - Limit % 6, Map));
	if constexpr(sizeof(size_t) > sizeof(uint32_t))
		EXPECT_FALSE(WriteQmVulkanQuadIndices(((uint64_t{1} << 30) + 1) * 6, Map));
	EXPECT_EQ(Calls, 0);
}

TEST(VulkanQuadIndexUpload, FailedMappingStopsWithoutWritingOrRetrying)
{
	int Calls = 0;
	EXPECT_FALSE(WriteQmVulkanQuadIndices(6, [&](size_t) -> void * { ++Calls; return nullptr; }));
	EXPECT_EQ(Calls, 1);
}

TEST(VulkanFlushRanges, OrderedUploadsMergeAdjacentAndContainedRangesButKeepGaps)
{
	std::array aRanges{
		FlushRange(1, 0, 128),
		FlushRange(1, 64, 64),
		FlushRange(1, 128, 64),
		FlushRange(1, 256, 64),
		FlushRange(1, 256, 128)};
	ASSERT_EQ(MergeQmVulkanFlushRanges(aRanges), 2u);
	EXPECT_EQ(aRanges[0].offset, 0u);
	EXPECT_EQ(aRanges[0].size, 192u);
	EXPECT_EQ(aRanges[1].offset, 256u);
	EXPECT_EQ(aRanges[1].size, 128u);
}

TEST(VulkanFlushRanges, InterleavedStagingUploadsRemainSeparateAcrossMemoryBlocks)
{
	std::array aRanges{
		FlushRange(2, 128, 64),
		FlushRange(1, 192, 64),
		FlushRange(2, 64, 128),
		FlushRange(1, 64, 128)};
	ASSERT_EQ(MergeQmVulkanFlushRanges(aRanges), 2u);
	EXPECT_NE(aRanges[0].memory, aRanges[1].memory);
	for(const auto &Range : std::span(aRanges).first(2))
	{
		EXPECT_EQ(Range.sType, VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE);
		EXPECT_EQ(Range.pNext, nullptr);
		EXPECT_EQ(Range.offset, 64u);
		if(Range.memory == Handle<VkDeviceMemory>(1))
			EXPECT_EQ(Range.size, 192u);
		else
		{
			EXPECT_EQ(Range.memory, Handle<VkDeviceMemory>(2));
			EXPECT_EQ(Range.size, 128u);
		}
	}
}

TEST(VulkanFlushRanges, WholeTailKeepsItsEarliestOffsetAndIgnoresEmptyWrites)
{
	std::array aRanges{
		FlushRange(1, 0, 0),
		FlushRange(1, 64, 64),
		FlushRange(1, 128, VK_WHOLE_SIZE),
		FlushRange(1, 256, 64)};
	ASSERT_EQ(MergeQmVulkanFlushRanges(aRanges), 1u);
	EXPECT_EQ(aRanges[0].offset, 64u);
	EXPECT_EQ(aRanges[0].size, VK_WHOLE_SIZE);
	aRanges[0] = FlushRange(2, 512, 64);
	ASSERT_EQ(MergeQmVulkanFlushRanges(std::span(aRanges).first(1)), 1u);
	EXPECT_EQ(aRanges[0].memory, Handle<VkDeviceMemory>(2));
	EXPECT_EQ(aRanges[0].offset, 512u);
	EXPECT_EQ(aRanges[0].size, 64u);
	EXPECT_EQ(MergeQmVulkanFlushRanges({}), 0u);
}

TEST(VulkanRenderingPipelines, SwapPassDependencyCoversLoadAfterAttachmentAndTransferReads)
{
	const auto Dependency = QmVulkanSwapPassDependency();
	EXPECT_EQ(Dependency.srcSubpass, VK_SUBPASS_EXTERNAL);
	EXPECT_EQ(Dependency.dstSubpass, 0u);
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

TEST(VulkanRenderingPipelines, PaddedOverlapAndFractionalScaleKeepSingleFullCapture)
{
	SBackdropRegions Regions;
	ASSERT_TRUE(Regions.Add({0.1f, 0.1f, 0.2f, 0.2f}));
	ASSERT_TRUE(Regions.Add({0.2005f, 0.15f, 0.3f, 0.25f}));
	ASSERT_EQ(Regions.m_Count, 2);
	const auto Overlap = QmVulkanCaptureBlits({1920, 1080}, {960, 540}, Regions);
	ASSERT_EQ(Overlap.m_Count, 1u);
	EXPECT_EQ(Overlap.m_aBlits[0].srcOffsets[0].x, 0);
	EXPECT_EQ(Overlap.m_aBlits[0].dstOffsets[0].y, 540);
	EXPECT_EQ(Overlap.m_aBlits[0].dstOffsets[1].x, 960);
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
	const auto Barrier = QmVulkanResolvedSwapCaptureBarrier(Image);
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
		EXPECT_EQ(&SelectQmVulkanPipeline(true, false, Swap, Target), &Target);
		EXPECT_EQ(&SelectQmVulkanPipeline(false, false, Swap, Target), &Swap);
	}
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
	EXPECT_EQ(&SelectQmVulkanPipeline(false, false, Swap, Target), &Swap);
	EXPECT_EQ(&SelectQmVulkanPipeline(true, false, Swap, Target), &Target);
	EXPECT_EQ(&SelectQmVulkanPipeline(false, false, Swap, Target), &Swap);
	EXPECT_EQ(&SelectQmVulkanPipeline(true, true, Swap, Target), &Swap);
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
	EXPECT_TRUE(vBuffers.empty());
	FreeQmVulkanCommandBuffers(Pool, vBuffers, [](VkCommandPool, uint32_t, const VkCommandBuffer *) { ADD_FAILURE(); });
}

TEST(VulkanRenderingRecovery, FailedAllocationBatchDoesNotCallFreeWithZeroHandles)
{
	std::vector<VkCommandBuffer> vBuffers(3, VK_NULL_HANDLE);
	FreeQmVulkanCommandBuffers(Handle<VkCommandPool>(1), vBuffers,
		[](VkCommandPool, uint32_t, const VkCommandBuffer *) { ADD_FAILURE(); });
	EXPECT_TRUE(vBuffers.empty());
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

TEST(VulkanRenderTargetLifetime, ATargetDestroyedWhilePausedWaitsForEarlierGpuWork)
{
	bool Idle = false;
	bool Destroyed = false;
	EXPECT_TRUE(DestroyQmVulkanRenderTargetAfterUse(true, Handle<VkImage>(1), [&] { Idle = true; return true; }, [] { ADD_FAILURE() << "paused rendering cannot submit a frame"; return false; }, [&] {
			EXPECT_TRUE(Idle);
			Destroyed = true; }));
	EXPECT_TRUE(Destroyed);
}

TEST(VulkanRenderTargetLifetime, FailedIdleWaitKeepsThePausedTargetOwned)
{
	bool Waited = false;
	EXPECT_FALSE(DestroyQmVulkanRenderTargetAfterUse(true, Handle<VkImage>(1), [&] { Waited = true; return false; }, [] { ADD_FAILURE() << "paused rendering cannot submit a frame"; return false; }, [] { ADD_FAILURE() << "the GPU may still reference the target"; }));
	EXPECT_TRUE(Waited);
}

TEST(VulkanRenderTargetLifetime, ActiveFrameSubmitsBeforeDestroyingATarget)
{
	bool Submitted = false;
	bool Destroyed = false;
	EXPECT_TRUE(DestroyQmVulkanRenderTargetAfterUse(false, Handle<VkImage>(1), [] { ADD_FAILURE() << "the current frame must be submitted before waiting"; return false; }, [&] { Submitted = true; return true; }, [&] {
			EXPECT_TRUE(Submitted);
			Destroyed = true; }));
	EXPECT_TRUE(Destroyed);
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

TEST(VulkanRenderingReadback, OffscreenPixelAllocationFailureLeavesTheRequestEmptyAndAllowsRetry)
{
	const std::array<uint8_t, 4> aPixels{1, 2, 3, 4};
	CImageInfo Image;
	int AllocationAttempts = 0;
	EXPECT_TRUE(CompleteQmVulkanRenderTargetReadback(Image, aPixels.data(), 1, 1, aPixels.size(), aPixels.size(), false,
		[&](size_t Bytes) -> void * {
			++AllocationAttempts;
			EXPECT_EQ(Bytes, aPixels.size());
			return nullptr;
		}));
	EXPECT_EQ(AllocationAttempts, 1);
	EXPECT_EQ(Image.m_pData, nullptr);
	EXPECT_EQ(Image.m_Format, CImageInfo::FORMAT_UNDEFINED);
	Image.Free();

	EXPECT_TRUE(CompleteQmVulkanRenderTargetReadback(Image, aPixels.data(), 1, 1, aPixels.size(), aPixels.size(), false, std::malloc));
	if(Image.m_pData != nullptr)
		EXPECT_EQ(std::memcmp(Image.m_pData, aPixels.data(), aPixels.size()), 0);
	EXPECT_NE(Image.m_pData, nullptr);
	Image.Free();
}

TEST(VulkanRenderingReadback, OffscreenBgraReadbackDropsRowPaddingAndPreservesAlpha)
{
	const std::array<uint8_t, 12> aMappedPixels{3, 2, 1, 41, 255, 255, 255, 255, 7, 6, 5, 42};
	const std::array<uint8_t, 8> aExpected{1, 2, 3, 41, 5, 6, 7, 42};
	CImageInfo Image;
	EXPECT_TRUE(CompleteQmVulkanRenderTargetReadback(Image, aMappedPixels.data(), 1, 2, 8, aMappedPixels.size(), true, std::malloc));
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

TEST(VulkanRenderingReadback, SnapshotCopyPublishesOwnedImageAndRestoresSwapForPresentation)
{
	const VkImage Swap = Handle<VkImage>(1);
	const VkImage Snapshot = Handle<VkImage>(2);
	std::vector<VkImageMemoryBarrier> vBarriers;
	std::vector<int> vEvents;
	RecordQmVulkanSnapshotCopy(Swap, Snapshot, {1280, 720}, false, [&](VkPipelineStageFlags SourceStage, VkPipelineStageFlags, const VkImageMemoryBarrier &Barrier) {
			if(vBarriers.empty())
				EXPECT_EQ(SourceStage, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
			vEvents.push_back(1);
			vBarriers.push_back(Barrier); }, [&](VkImage Source, VkImage Destination, const VkImageCopy &Region) {
			vEvents.push_back(2);
			EXPECT_EQ(Source, Swap);
			EXPECT_EQ(Destination, Snapshot);
			EXPECT_EQ(Region.extent.width, 1280u);
			EXPECT_EQ(Region.extent.height, 720u); });
	EXPECT_EQ(vEvents, (std::vector<int>{1, 1, 2, 1, 1}));
	ASSERT_EQ(vBarriers.size(), 4u);
	EXPECT_EQ(vBarriers[0].image, Swap);
	EXPECT_EQ(vBarriers[0].srcAccessMask, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
	EXPECT_EQ(vBarriers[1].oldLayout, VK_IMAGE_LAYOUT_UNDEFINED);
	EXPECT_EQ(vBarriers[2].image, Snapshot);
	EXPECT_EQ(vBarriers[2].newLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
	EXPECT_EQ(vBarriers[2].srcAccessMask, VK_ACCESS_TRANSFER_WRITE_BIT);
	EXPECT_EQ(vBarriers[2].dstAccessMask, VK_ACCESS_TRANSFER_READ_BIT);
	EXPECT_EQ(vBarriers[3].image, Swap);
	EXPECT_EQ(vBarriers[3].newLayout, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
}

TEST(VulkanRenderingReadback, RepeatedCaptureWaitsForPreviousSnapshotReads)
{
	std::vector<VkImageMemoryBarrier> vBarriers;
	RecordQmVulkanSnapshotCopy(Handle<VkImage>(1), Handle<VkImage>(2), {32, 16}, true, [&](VkPipelineStageFlags, VkPipelineStageFlags, const VkImageMemoryBarrier &Barrier) { vBarriers.push_back(Barrier); }, [](VkImage, VkImage, const VkImageCopy &) {});
	ASSERT_EQ(vBarriers.size(), 4u);
	EXPECT_EQ(vBarriers[1].oldLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
	EXPECT_EQ(vBarriers[1].srcAccessMask, VK_ACCESS_TRANSFER_READ_BIT);
	EXPECT_EQ(vBarriers[1].dstAccessMask, VK_ACCESS_TRANSFER_WRITE_BIT);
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
