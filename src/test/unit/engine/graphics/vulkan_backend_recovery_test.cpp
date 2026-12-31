#include <engine/client/backend/vulkan/vulkan_rendering_lifecycle.h>

#include <gtest/gtest.h>
#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <type_traits>
#include <vector>

namespace vulkan_swapchain
{
	VkResult Replace(VkDevice Device, VkSwapchainCreateInfoKHR Info, VkSwapchainKHR &SwapChain, PFN_vkCreateSwapchainKHR pfnCreate, PFN_vkDestroySwapchainKHR pfnDestroy);
	int Rebuild(const std::function<int()> &Build, const std::function<void()> &Rollback, const std::function<bool()> &RefreshSurface, bool &RecoveredWithNewSurface);
	bool ContainsPixel(VkExtent2D Extent, VkOffset2D Position);
	VkSampleCountFlagBits SelectSampleCount(VkSampleCountFlags Supported, uint32_t Requested);
}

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

	struct SSwapChainDriver
	{
		VkSwapchainKHR m_ExpectedOld = Handle<VkSwapchainKHR>(1);
		VkSwapchainKHR m_New = Handle<VkSwapchainKHR>(2);
		VkResult m_Result = VK_SUCCESS;
		bool m_CreateCalled = false;
		std::vector<VkSwapchainKHR> m_vDestroyed;

		static VKAPI_ATTR VkResult VKAPI_CALL Create(VkDevice Device, const VkSwapchainCreateInfoKHR *pInfo, const VkAllocationCallbacks *, VkSwapchainKHR *pNew)
		{
			auto &Driver = *reinterpret_cast<SSwapChainDriver *>(Device);
			EXPECT_EQ(pInfo->oldSwapchain, Driver.m_ExpectedOld);
			EXPECT_TRUE(Driver.m_vDestroyed.empty());
			Driver.m_CreateCalled = true;
			if(Driver.m_Result == VK_SUCCESS)
				*pNew = Driver.m_New;
			return Driver.m_Result;
		}

		static VKAPI_ATTR void VKAPI_CALL Destroy(VkDevice Device, VkSwapchainKHR SwapChain, const VkAllocationCallbacks *)
		{
			auto &Driver = *reinterpret_cast<SSwapChainDriver *>(Device);
			EXPECT_TRUE(Driver.m_CreateCalled);
			Driver.m_vDestroyed.push_back(SwapChain);
		}

		VkResult Replace(VkSwapchainKHR &SwapChain)
		{
			VkSwapchainCreateInfoKHR Info{};
			Info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
			return vulkan_swapchain::Replace(reinterpret_cast<VkDevice>(this), Info, SwapChain, Create, Destroy);
		}
	};
}

TEST(VulkanSwapFramebuffers, SharesOnlyTheMultisampleAttachmentAcrossThreeOutputs)
{
	const auto Pass = Handle<VkRenderPass>(23);
	const auto Samples = Handle<VkImageView>(99);
	const std::array aImages{Handle<VkImageView>(1), Handle<VkImageView>(2), Handle<VkImageView>(3)};
	std::vector<VkFramebuffer> vFrames;
	size_t Calls = 0;
	const VkResult Result = CreateQmVulkanSwapFramebuffers(Pass, {3840, 2160}, Samples, aImages, vFrames,
		[&](const VkFramebufferCreateInfo &Info, VkFramebuffer &Frame) {
			EXPECT_EQ(Info.renderPass, Pass);
			EXPECT_EQ(Info.width, 3840u);
			EXPECT_EQ(Info.height, 2160u);
			EXPECT_EQ(Info.layers, 1u);
			EXPECT_EQ(Info.attachmentCount, 2u);
			if(Info.attachmentCount != 2 || Calls >= aImages.size())
				return VK_ERROR_INITIALIZATION_FAILED;
			EXPECT_EQ(Info.pAttachments[0], Samples);
			EXPECT_EQ(Info.pAttachments[1], aImages[Calls]);
			Frame = Handle<VkFramebuffer>(10 + Calls++);
			return VK_SUCCESS;
		},
		[](VkFramebuffer) { ADD_FAILURE(); });
	ASSERT_EQ(Result, VK_SUCCESS);
	ASSERT_EQ(vFrames.size(), aImages.size());
	EXPECT_EQ(vFrames[0], Handle<VkFramebuffer>(10));
	EXPECT_EQ(vFrames[1], Handle<VkFramebuffer>(11));
	EXPECT_EQ(vFrames[2], Handle<VkFramebuffer>(12));
}

TEST(VulkanSwapFramebuffers, FailedMultisampleCreationRollsBackOnlyValidFramesBeforeSingleSampleRetry)
{
	const std::array aImages{Handle<VkImageView>(1), Handle<VkImageView>(2)};
	std::vector<VkFramebuffer> vFrames;
	std::vector<VkFramebuffer> vDestroyed;
	const auto Release = [&](VkFramebuffer Frame) { vDestroyed.push_back(Frame); };
	const VkResult Failure = CreateQmVulkanSwapFramebuffers(Handle<VkRenderPass>(6), {800, 600}, Handle<VkImageView>(3), aImages, vFrames,
		[](const VkFramebufferCreateInfo &Info, VkFramebuffer &Frame) {
			if(Info.attachmentCount != 2)
				return VK_ERROR_INITIALIZATION_FAILED;
			if(Info.pAttachments[1] == Handle<VkImageView>(2))
			{
				Frame = Handle<VkFramebuffer>(99);
				return VK_ERROR_OUT_OF_DEVICE_MEMORY;
			}
			Frame = Handle<VkFramebuffer>(10);
			return VK_SUCCESS;
		},
		Release);
	EXPECT_EQ(Failure, VK_ERROR_OUT_OF_DEVICE_MEMORY);
	EXPECT_TRUE(vFrames.empty());
	EXPECT_EQ(vDestroyed, std::vector<VkFramebuffer>{Handle<VkFramebuffer>(10)});

	const VkResult Retry = CreateQmVulkanSwapFramebuffers(Handle<VkRenderPass>(7), {640, 480}, VK_NULL_HANDLE, aImages, vFrames,
		[&](const VkFramebufferCreateInfo &Info, VkFramebuffer &Frame) {
			EXPECT_EQ(Info.renderPass, Handle<VkRenderPass>(7));
			EXPECT_EQ(Info.width, 640u);
			EXPECT_EQ(Info.height, 480u);
			EXPECT_EQ(Info.attachmentCount, 1u);
			if(vFrames.size() >= aImages.size())
				return VK_ERROR_INITIALIZATION_FAILED;
			EXPECT_EQ(Info.pAttachments[0], aImages[vFrames.size()]);
			Frame = Handle<VkFramebuffer>(20 + vFrames.size());
			return VK_SUCCESS;
		},
		Release);
	EXPECT_EQ(Retry, VK_SUCCESS);
	EXPECT_EQ(vFrames.size(), 2u);
	EXPECT_EQ(vDestroyed.size(), 1u);
}

TEST(VulkanSwapChainRecovery, SuccessfulReplacementReleasesRetiredSwapChainAndPublishesNewHandle)
{
	SSwapChainDriver Driver;
	VkSwapchainKHR SwapChain = Driver.m_ExpectedOld;
	EXPECT_EQ(Driver.Replace(SwapChain), VK_SUCCESS);
	EXPECT_EQ(SwapChain, Driver.m_New);
	EXPECT_EQ(Driver.m_vDestroyed, std::vector<VkSwapchainKHR>{Driver.m_ExpectedOld});
}

TEST(VulkanSwapChainRecovery, FailedReplacementStillReleasesRetiredSwapChain)
{
	SSwapChainDriver Driver;
	Driver.m_Result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
	VkSwapchainKHR SwapChain = Driver.m_ExpectedOld;
	EXPECT_EQ(Driver.Replace(SwapChain), VK_ERROR_OUT_OF_DEVICE_MEMORY);
	EXPECT_EQ(SwapChain, VK_NULL_HANDLE);
	EXPECT_EQ(Driver.m_vDestroyed, std::vector<VkSwapchainKHR>{Driver.m_ExpectedOld});
}

TEST(VulkanSwapChainRecovery, FirstBuildWithoutPreviousSwapChainDoesNotDestroyAHandle)
{
	SSwapChainDriver Driver;
	Driver.m_ExpectedOld = VK_NULL_HANDLE;
	VkSwapchainKHR SwapChain = VK_NULL_HANDLE;
	EXPECT_EQ(Driver.Replace(SwapChain), VK_SUCCESS);
	EXPECT_EQ(SwapChain, Driver.m_New);
	EXPECT_TRUE(Driver.m_vDestroyed.empty());
}

TEST(VulkanSwapChainRecovery, PartialBuildIsRolledBackBeforeReplacingSurface)
{
	int Builds = 0;
	int Rollbacks = 0;
	bool ResourcesLive = false;
	bool RecoveredWithNewSurface = false;
	const int Result = vulkan_swapchain::Rebuild(
		[&] {
			EXPECT_FALSE(ResourcesLive);
			ResourcesLive = true;
			return ++Builds == 1 ? -1 : 0;
		},
		[&] {
			EXPECT_TRUE(ResourcesLive);
			ResourcesLive = false;
			++Rollbacks;
		},
		[&] {
			EXPECT_FALSE(ResourcesLive);
			return true;
		},
		RecoveredWithNewSurface);
	EXPECT_EQ(Result, 0);
	EXPECT_EQ(Builds, 2);
	EXPECT_EQ(Rollbacks, 1);
	EXPECT_TRUE(ResourcesLive);
	EXPECT_TRUE(RecoveredWithNewSurface);
}

TEST(VulkanSwapChainRecovery, FailedSecondBuildAlsoRollsBackItsResources)
{
	int Builds = 0;
	int Rollbacks = 0;
	bool RecoveredWithNewSurface = true;
	const int Result = vulkan_swapchain::Rebuild(
		[&] { return ++Builds == 1 ? -1 : -2; },
		[&] { ++Rollbacks; },
		[] { return true; },
		RecoveredWithNewSurface);
	EXPECT_EQ(Result, -2);
	EXPECT_EQ(Builds, 2);
	EXPECT_EQ(Rollbacks, 2);
	EXPECT_FALSE(RecoveredWithNewSurface);
}

TEST(VulkanSwapChainRecovery, FailedSurfaceRefreshKeepsFirstErrorWithoutRetryingBuild)
{
	int Builds = 0;
	int Rollbacks = 0;
	bool RecoveredWithNewSurface = true;
	const int Result = vulkan_swapchain::Rebuild(
		[&] {
			++Builds;
			return -1;
		},
		[&] { ++Rollbacks; },
		[] { return false; },
		RecoveredWithNewSurface);
	EXPECT_EQ(Result, -1);
	EXPECT_EQ(Builds, 1);
	EXPECT_EQ(Rollbacks, 1);
	EXPECT_FALSE(RecoveredWithNewSurface);
}

TEST(VulkanSwapChainRecovery, SuccessfulFirstBuildKeepsItsResourcesAndSurface)
{
	bool RecoveredWithNewSurface = true;
	const int Result = vulkan_swapchain::Rebuild(
		[] { return 0; },
		[] { ADD_FAILURE() << "Successful build must retain its resources."; },
		[] {
			ADD_FAILURE() << "Successful build must retain the original surface.";
			return false;
		},
		RecoveredWithNewSurface);
	EXPECT_EQ(Result, 0);
	EXPECT_FALSE(RecoveredWithNewSurface);
}

TEST(VulkanMemoryType, PrefersCompatibleHostCachedMemory)
{
	VkPhysicalDeviceMemoryProperties Memory{};
	Memory.memoryTypeCount = 2;
	Memory.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	Memory.memoryTypes[1].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;

	const auto Selected = vulkan_memory::FindType(Memory, 0b11, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
	ASSERT_TRUE(Selected);
	EXPECT_EQ(Selected->m_Index, 1u);
	EXPECT_EQ(Selected->m_Properties, Memory.memoryTypes[1].propertyFlags);
}

TEST(VulkanMemoryType, UsesCompatibleUncachedHostMemoryWhenCachedTypeIsUnavailable)
{
	VkPhysicalDeviceMemoryProperties Memory{};
	Memory.memoryTypeCount = 3;
	Memory.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
	Memory.memoryTypes[1].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	Memory.memoryTypes[2].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;

	const auto Selected = vulkan_memory::FindType(Memory, 0b011, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
	ASSERT_TRUE(Selected);
	EXPECT_EQ(Selected->m_Index, 1u);
	EXPECT_EQ(Selected->m_Properties, Memory.memoryTypes[1].propertyFlags);
}

TEST(VulkanMemoryType, RejectsAllocationWhenSupportedTypesLackRequiredProperties)
{
	VkPhysicalDeviceMemoryProperties Memory{};
	Memory.memoryTypeCount = 2;
	Memory.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	Memory.memoryTypes[1].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;

	EXPECT_FALSE(vulkan_memory::FindType(Memory, 0b10, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT));
}

TEST(VulkanMappedMemory, SelectedCoherentCachedMemoryNeedsNoHostCacheOperations)
{
	VkPhysicalDeviceMemoryProperties Memory{};
	Memory.memoryTypeCount = 1;
	Memory.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	const auto Selected = vulkan_memory::FindType(Memory, 1, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
	ASSERT_TRUE(Selected);
	EXPECT_TRUE(vulkan_memory::IsHostCoherent(Selected->m_Properties));
	EXPECT_FALSE(vulkan_memory::WriteRange(Handle<VkDeviceMemory>(1), Selected->m_Properties, 1024, 0, 24, 64));
}

TEST(VulkanMappedMemory, CachedNonCoherentWritesCoverOnlyTouchedAtoms)
{
	const auto Memory = Handle<VkDeviceMemory>(1);
	constexpr VkMemoryPropertyFlags Flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
	const auto Range = vulkan_memory::WriteRange(Memory, Flags, 1024, 127, 4, 64);
	ASSERT_TRUE(Range);
	EXPECT_EQ(Range->sType, VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE);
	EXPECT_EQ(Range->pNext, nullptr);
	EXPECT_EQ(Range->memory, Memory);
	EXPECT_EQ(Range->offset, 64u);
	EXPECT_EQ(Range->size, 128u);

	const auto Aligned = vulkan_memory::WriteRange(Memory, Flags, 1024, 128, 64, 64);
	ASSERT_TRUE(Aligned);
	EXPECT_EQ(Aligned->offset, 128u);
	EXPECT_EQ(Aligned->size, 64u);
	EXPECT_FALSE(vulkan_memory::WriteRange(Memory, Flags, 1024, 128, 0, 64));
}

TEST(VulkanMappedMemory, FinalPartialAtomEndsAtAllocationBoundary)
{
	const auto Range = vulkan_memory::WriteRange(Handle<VkDeviceMemory>(1), VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, 900, 896, 4, 64);
	ASSERT_TRUE(Range);
	EXPECT_EQ(Range->offset, 896u);
	EXPECT_EQ(Range->size, VK_WHOLE_SIZE);
}

TEST(VulkanMappedMemory, UnorderedStagingMergesOverlapsAndPreservesGapsBeforeWholeTail)
{
	const auto Memory = Handle<VkDeviceMemory>(1);
	VkMappedMemoryRange aRanges[] = {
		{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, Memory, 896, VK_WHOLE_SIZE},
		{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, Memory, 128, 64},
		{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, Memory, 0, 128},
		{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, Memory, 64, 64},
	};
	ASSERT_EQ(vulkan_memory::MergeRanges(aRanges, false), 2u);
	EXPECT_EQ(aRanges[0].offset, 0u);
	EXPECT_EQ(aRanges[0].size, 192u);
	EXPECT_EQ(aRanges[1].offset, 896u);
	EXPECT_EQ(aRanges[1].size, VK_WHOLE_SIZE);
}

TEST(VulkanMappedMemory, StreamRangesRetainBufferOrderAndNeverMergeAllocations)
{
	const auto First = Handle<VkDeviceMemory>(2);
	const auto Second = Handle<VkDeviceMemory>(1);
	VkMappedMemoryRange aRanges[] = {
		{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, First, 0, 64},
		{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, First, 64, 64},
		{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, Second, 0, 64},
	};
	ASSERT_EQ(vulkan_memory::MergeRanges(aRanges, true), 2u);
	EXPECT_EQ(aRanges[0].memory, First);
	EXPECT_EQ(aRanges[0].size, 128u);
	EXPECT_EQ(aRanges[1].memory, Second);
	EXPECT_EQ(aRanges[1].size, 64u);
}

TEST(VulkanSwapChainReadback, UsesSubmittedImageExtentAfterWindowGrows)
{
	const VkExtent2D SnapshotExtent{800, 600};
	EXPECT_TRUE(vulkan_swapchain::ContainsPixel(SnapshotExtent, {799, 599}));
	EXPECT_FALSE(vulkan_swapchain::ContainsPixel(SnapshotExtent, {800, 599}));
	EXPECT_FALSE(vulkan_swapchain::ContainsPixel(SnapshotExtent, {799, 600}));
	EXPECT_FALSE(vulkan_swapchain::ContainsPixel(SnapshotExtent, {-1, 0}));
	EXPECT_FALSE(vulkan_swapchain::ContainsPixel(SnapshotExtent, {0, -1}));
}

TEST(VulkanSwapChainMultisampling, SelectsOnlySupportedSamplesAtOrBelowRequest)
{
	const VkSampleCountFlags Supported = VK_SAMPLE_COUNT_1_BIT | VK_SAMPLE_COUNT_4_BIT | VK_SAMPLE_COUNT_16_BIT;
	EXPECT_EQ(vulkan_swapchain::SelectSampleCount(Supported, 2), VK_SAMPLE_COUNT_1_BIT);
	EXPECT_EQ(vulkan_swapchain::SelectSampleCount(Supported, 8), VK_SAMPLE_COUNT_4_BIT);
	EXPECT_EQ(vulkan_swapchain::SelectSampleCount(Supported, 16), VK_SAMPLE_COUNT_16_BIT);
}
