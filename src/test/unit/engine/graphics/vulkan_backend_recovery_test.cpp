#include <engine/client/backend/vulkan/vulkan_rendering_lifecycle.h>

#include <gtest/gtest.h>
#include <vulkan/vulkan_core.h>

#include <algorithm>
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

TEST(VulkanStreamMemory, PacksVertexAndUniformWritesWithoutOverlappingTheDynamicDescriptor)
{
	vulkan_memory::SStreamCursor Cursor{1024};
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

TEST(VulkanStreamMemory, FlushesOnlyTheNewPortionAfterAnIntermediateSubmit)
{
	using TStream = vulkan_memory::CFrameStream<int>;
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

TEST(VulkanStreamMemory, RetiresOnlyCompletedPagesAndReleasesEachAllocationOnce)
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
	using TStream = vulkan_memory::CFrameStream<STrackedPage>;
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

TEST(VulkanStreamMemory, FailedAllocationDoesNotConsumeTheRecordingOrPinAnOversizePage)
{
	using TStream = vulkan_memory::CFrameStream<int>;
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
