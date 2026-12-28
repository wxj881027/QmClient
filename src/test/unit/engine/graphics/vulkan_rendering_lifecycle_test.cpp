#include <engine/client/backend/vulkan/vulkan_image_uploads.h>
#include <engine/client/backend/vulkan/vulkan_rendering_lifecycle.h>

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

TEST(VulkanRenderingReadback, PublishesOnlyAfterTheFrameContainingTheTransferCompletes)
{
	CSemaphore Done;
	COwnedImage Image;
	CQmVulkanTargetReadback Request;
	Request.Record({&Image.Image(), &Done}, 2, 1, true);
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

TEST(VulkanRenderingReadback, CancelReleasesOutputButKeepsTheBufferUntilGpuCompletion)
{
	CSemaphore Done;
	COwnedImage Image;
	CQmVulkanTargetReadback Request;
	Request.Record({&Image.Image(), &Done}, 1, 1, false);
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

TEST(VulkanRenderingReadback, InvalidMappingAndTeardownSettleTheBorrowExactlyOnce)
{
	CSemaphore Done;
	COwnedImage Image;
	CQmVulkanTargetReadback Request;
	const uint8_t aPixel[] = {7, 1, 2, 3};
	Request.Record({&Image.Image(), &Done}, 1, 1, false);
	Request.Submit(1);
	EXPECT_FALSE(Request.Complete(1, aPixel, sizeof(aPixel), [] { return false; }));
	EXPECT_TRUE(Done.TryWait());
	EXPECT_FALSE(Request.Pending());
	EXPECT_EQ(Image.Image().m_pData, nullptr);
	Request.Record({&Image.Image(), &Done}, 1, 1, false);
	Request.Submit(2);
	Request.Reset();
	Request.Reset();
	EXPECT_TRUE(Done.TryWait());
	EXPECT_FALSE(Done.TryWait());
	EXPECT_FALSE(Request.SubmittedImage());
	EXPECT_FALSE(Request.Pending());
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
	RecordQmVulkanSnapshotCopy(Swap, QmVulkanSwapFinalLayout(false), Snapshot, {1280, 720}, false, [&](VkPipelineStageFlags SourceStage, VkPipelineStageFlags, const VkImageMemoryBarrier &Barrier) {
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

TEST(VulkanRenderingReadback, HeadlessSnapshotKeepsSourceReadableWithoutPresenting)
{
	const VkImage Source = Handle<VkImage>(1);
	const VkImage Snapshot = Handle<VkImage>(2);
	std::vector<VkImageMemoryBarrier> vBarriers;
	int Copies = 0;
	auto RecordBarrier = [&](VkPipelineStageFlags SourceStage, VkPipelineStageFlags DestinationStage, const VkImageMemoryBarrier &Barrier) {
		EXPECT_NE(Barrier.oldLayout, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
		EXPECT_NE(Barrier.newLayout, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
		EXPECT_EQ(DestinationStage, VK_PIPELINE_STAGE_TRANSFER_BIT);
		if(Barrier.image == Source)
		{
			EXPECT_EQ(Copies, 0);
			EXPECT_EQ(SourceStage, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
			EXPECT_EQ(Barrier.oldLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
			EXPECT_EQ(Barrier.newLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
			EXPECT_EQ(Barrier.srcAccessMask, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
			EXPECT_EQ(Barrier.dstAccessMask, VK_ACCESS_TRANSFER_READ_BIT);
		}
		vBarriers.push_back(Barrier);
	};
	auto RecordCopy = [&](VkImage From, VkImage To, const VkImageCopy &) {
		EXPECT_EQ(vBarriers.size(), 2u);
		EXPECT_EQ(From, Source);
		EXPECT_EQ(To, Snapshot);
		++Copies;
	};
	RecordQmVulkanSnapshotCopy(Source, QmVulkanSwapFinalLayout(true), Snapshot, {32, 16}, true, RecordBarrier, RecordCopy);
	EXPECT_EQ(Copies, 1);
	ASSERT_EQ(vBarriers.size(), 3u);
	EXPECT_EQ(vBarriers[0].image, Source);
	EXPECT_EQ(vBarriers[1].image, Snapshot);
	EXPECT_EQ(vBarriers[1].srcAccessMask, VK_ACCESS_TRANSFER_READ_BIT);
	EXPECT_EQ(vBarriers[2].image, Snapshot);
	EXPECT_EQ(vBarriers[2].newLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
	EXPECT_EQ(vBarriers[2].dstAccessMask, VK_ACCESS_TRANSFER_READ_BIT);
}

TEST(VulkanRenderingReadback, RepeatedCaptureWaitsForPreviousSnapshotReads)
{
	std::vector<VkImageMemoryBarrier> vBarriers;
	RecordQmVulkanSnapshotCopy(Handle<VkImage>(1), QmVulkanSwapFinalLayout(false), Handle<VkImage>(2), {32, 16}, true, [&](VkPipelineStageFlags, VkPipelineStageFlags, const VkImageMemoryBarrier &Barrier) { vBarriers.push_back(Barrier); }, [](VkImage, VkImage, const VkImageCopy &) {});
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
