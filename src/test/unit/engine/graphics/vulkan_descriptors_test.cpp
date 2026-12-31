#include <engine/client/backend/vulkan/vulkan_descriptors.h>

#include <gtest/gtest.h>

#include <array>
#include <deque>
#include <limits>
#include <type_traits>
#include <vector>

namespace
{
	using namespace vulkan_descriptors;

	template<typename T>
	T FakeHandle(uintptr_t Id)
	{
		if constexpr(std::is_pointer_v<T>)
			return reinterpret_cast<T>(Id);
		else
			return static_cast<T>(Id);
	}

	struct SDriver
	{
		struct SBatch
		{
			VkDescriptorPool m_Pool;
			uint32_t m_Count;
		};
		struct SBinding
		{
			VkDescriptorSet m_Set;
			VkDescriptorImageInfo m_Image;
		};
		std::vector<VkDescriptorPoolSize> m_vSizes;
		std::vector<SBatch> m_vAllocations;
		std::vector<SBatch> m_vReleases;
		std::vector<VkDescriptorPool> m_vDestroyed;
		std::vector<SBinding> m_vBindings;
		std::deque<VkResult> m_AllocationResults;
		VkResult m_CreateResult = VK_SUCCESS;
		VkResult m_ReleaseResult = VK_SUCCESS;
		uintptr_t m_Next = 1;
		int m_Updates = 0;

		VkResult CreatePool(const VkDescriptorPoolCreateInfo &Info, VkDescriptorPool &Pool)
		{
			EXPECT_EQ(Info.flags, VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT);
			EXPECT_EQ(Info.poolSizeCount, 1u);
			m_vSizes.push_back(Info.pPoolSizes[0]);
			if(m_CreateResult == VK_SUCCESS)
				Pool = FakeHandle<VkDescriptorPool>(m_Next++);
			return m_CreateResult;
		}
		void DestroyPool(VkDescriptorPool Pool) { m_vDestroyed.push_back(Pool); }

		VkResult Allocate(const VkDescriptorSetAllocateInfo &Info, VkDescriptorSet *pSets)
		{
			m_vAllocations.push_back({Info.descriptorPool, Info.descriptorSetCount});
			if(!m_AllocationResults.empty())
			{
				const VkResult Result = m_AllocationResults.front();
				m_AllocationResults.pop_front();
				if(Result != VK_SUCCESS)
					return Result;
			}
			for(uint32_t i = 0; i < Info.descriptorSetCount; ++i)
			{
				EXPECT_EQ(Info.pSetLayouts[i], Info.pSetLayouts[0]);
				pSets[i] = FakeHandle<VkDescriptorSet>(m_Next++);
			}
			return VK_SUCCESS;
		}

		void Update(std::span<const VkWriteDescriptorSet> Writes)
		{
			++m_Updates;
			for(const auto &Write : Writes)
			{
				EXPECT_EQ(Write.descriptorType, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
				EXPECT_EQ(Write.descriptorCount, 1u);
				EXPECT_EQ(Write.dstBinding, 0u);
				ASSERT_NE(Write.pImageInfo, nullptr);
				m_vBindings.push_back({Write.dstSet, *Write.pImageInfo});
			}
		}

		VkResult Free(VkDescriptorPool Pool, std::span<const VkDescriptorSet> Sets)
		{
			m_vReleases.push_back({Pool, static_cast<uint32_t>(Sets.size())});
			for(const auto Set : Sets)
				EXPECT_NE(Set, VK_NULL_HANDLE);
			return m_ReleaseResult;
		}
	};

	class VulkanDescriptors : public testing::Test
	{
	protected:
		SDriver m_Driver;
		SPools m_Pools;
		std::array<SSet, 2> m_aSets{};
		const VkDescriptorSetLayout m_Layout = FakeHandle<VkDescriptorSetLayout>(41);
		const VkImageView m_View = FakeHandle<VkImageView>(42);
		const std::array<VkSampler, 2> m_aSamplers = {FakeHandle<VkSampler>(43), FakeHandle<VkSampler>(44)};

		void SetUp() override { m_Pools.m_DefaultAllocSize = 2; }

		VkResult Pair() { return CreateImageSets(m_Driver, m_Pools, m_Layout, m_aSets, m_View, m_aSamplers); }

		VkResult Retire(std::span<SSet> Sets)
		{
			return Release(m_Driver, [&](auto Drop) {
				for(auto &Set : Sets)
					Drop(Set);
			});
		}
	};
}

TEST_F(VulkanDescriptors, PairSharesOneDriverCallAndKeepsSamplerOrder)
{
	ASSERT_EQ(Pair(), VK_SUCCESS);
	ASSERT_EQ(m_Driver.m_vAllocations.size(), 1u);
	EXPECT_EQ(m_Driver.m_vAllocations[0].m_Count, 2u);
	EXPECT_EQ(m_Driver.m_Updates, 1);
	ASSERT_EQ(m_Driver.m_vBindings.size(), 2u);
	EXPECT_NE(m_aSets[0].m_Descriptor, m_aSets[1].m_Descriptor);
	for(size_t i = 0; i < 2; ++i)
	{
		const auto &Binding = m_Driver.m_vBindings[i];
		EXPECT_EQ(Binding.m_Set, m_aSets[i].m_Descriptor);
		EXPECT_EQ(Binding.m_Image.imageView, m_View);
		EXPECT_EQ(Binding.m_Image.imageLayout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		EXPECT_EQ(Binding.m_Image.sampler, m_aSamplers[i]);
	}
	ASSERT_EQ(m_Pools.m_vPools.size(), 1u);
	EXPECT_EQ(m_Pools.m_vPools[0].Available(), 0u);
	EXPECT_EQ(Pair(), VK_ERROR_INITIALIZATION_FAILED);
	EXPECT_EQ(Retire(m_aSets), VK_SUCCESS);
	EXPECT_EQ(Retire(m_aSets), VK_SUCCESS);
	ASSERT_EQ(m_Driver.m_vReleases.size(), 1u);
	EXPECT_EQ(m_Driver.m_vReleases[0].m_Count, 2u);
	EXPECT_EQ(m_Pools.m_vPools[0].Available(), 2u);
}

TEST_F(VulkanDescriptors, SingleClampedImageNeedsOnlyOneSlot)
{
	ASSERT_EQ(CreateImageSets(m_Driver, m_Pools, m_Layout, std::span(m_aSets).first(1), m_View, std::span(m_aSamplers).last(1)), VK_SUCCESS);
	ASSERT_EQ(m_Driver.m_vBindings.size(), 1u);
	EXPECT_EQ(m_Driver.m_vBindings[0].m_Image.sampler, m_aSamplers[1]);
	ASSERT_EQ(m_Pools.m_vPools.size(), 1u);
	EXPECT_EQ(m_Pools.m_vPools[0].Available(), 1u);
}

TEST_F(VulkanDescriptors, SplitPairUsesTwoActualPoolsAndReturnsEachHandleToItsOwner)
{
	std::array<SSet, 3> Existing{};
	for(auto &Set : Existing)
		ASSERT_EQ(Allocate(m_Driver, m_Pools, m_Layout, {&Set, 1}), VK_SUCCESS);
	ASSERT_EQ(Retire(std::span(Existing).first(1)), VK_SUCCESS);
	ASSERT_EQ(Pair(), VK_SUCCESS);
	ASSERT_EQ(m_Pools.m_vPools.size(), 2u);
	EXPECT_EQ(m_aSets[0].m_PoolIndex, 0u);
	EXPECT_EQ(m_aSets[1].m_PoolIndex, 1u);
	EXPECT_EQ(m_Driver.m_Updates, 1);
	m_Driver.m_vReleases.clear();
	ASSERT_EQ(Retire(m_aSets), VK_SUCCESS);
	ASSERT_EQ(m_Driver.m_vReleases.size(), 2u);
	for(size_t i = 0; i < 2; ++i)
	{
		EXPECT_EQ(m_Driver.m_vReleases[i].m_Pool, m_Pools.m_vPools[i].m_Pool);
		EXPECT_EQ(m_Driver.m_vReleases[i].m_Count, 1u);
		EXPECT_EQ(m_Pools.m_vPools[i].m_CurSize, 1u);
	}
}

TEST_F(VulkanDescriptors, FragmentedPoolTriesAnotherWholePairBeforeSplitting)
{
	ASSERT_EQ(CreatePool(m_Driver, m_Pools, 2), VK_SUCCESS);
	ASSERT_EQ(CreatePool(m_Driver, m_Pools, 3), VK_SUCCESS);
	m_Driver.m_AllocationResults = {VK_ERROR_FRAGMENTED_POOL, VK_SUCCESS};
	ASSERT_EQ(Pair(), VK_SUCCESS);
	ASSERT_EQ(m_Driver.m_vAllocations.size(), 2u);
	EXPECT_EQ(m_Driver.m_vAllocations[1].m_Count, 2u);
	EXPECT_EQ(m_Pools.m_vPools[0].m_CurSize, 0u);
	EXPECT_EQ(m_Pools.m_vPools[1].m_CurSize, 2u);
}

TEST_F(VulkanDescriptors, FailedSecondSingleAllocationRollsBackBeforePublishing)
{
	ASSERT_EQ(CreatePool(m_Driver, m_Pools, 2), VK_SUCCESS);
	m_Driver.m_AllocationResults = {VK_ERROR_FRAGMENTED_POOL, VK_SUCCESS, VK_ERROR_OUT_OF_HOST_MEMORY};
	EXPECT_EQ(Pair(), VK_ERROR_OUT_OF_HOST_MEMORY);
	EXPECT_EQ(m_Driver.m_Updates, 0);
	ASSERT_EQ(m_Driver.m_vReleases.size(), 1u);
	EXPECT_EQ(m_Driver.m_vReleases[0].m_Count, 1u);
	EXPECT_EQ(m_aSets[0].m_Descriptor, VK_NULL_HANDLE);
	EXPECT_EQ(m_aSets[1].m_Descriptor, VK_NULL_HANDLE);
	EXPECT_EQ(m_Pools.m_vPools[0].m_CurSize, 0u);
	EXPECT_EQ(Pair(), VK_SUCCESS);
}

TEST_F(VulkanDescriptors, DeviceMemoryFailureDoesNotGrowPoolsOrConsumeSlots)
{
	ASSERT_EQ(CreatePool(m_Driver, m_Pools, 2), VK_SUCCESS);
	m_Driver.m_AllocationResults = {VK_ERROR_OUT_OF_DEVICE_MEMORY};
	EXPECT_EQ(Pair(), VK_ERROR_OUT_OF_DEVICE_MEMORY);
	EXPECT_EQ(m_Driver.m_vAllocations.size(), 1u);
	EXPECT_EQ(m_Driver.m_Updates, 0);
	ASSERT_EQ(m_Pools.m_vPools.size(), 1u);
	EXPECT_EQ(m_Pools.m_vPools[0].Available(), 2u);
}

TEST_F(VulkanDescriptors, NewPoolFailureHasBoundedRetryAndNoLeakedPool)
{
	m_Driver.m_CreateResult = VK_ERROR_OUT_OF_HOST_MEMORY;
	EXPECT_EQ(Pair(), VK_ERROR_OUT_OF_HOST_MEMORY);
	EXPECT_TRUE(m_Pools.m_vPools.empty());
	EXPECT_TRUE(m_Driver.m_vAllocations.empty());
	m_Driver.m_CreateResult = VK_SUCCESS;
	m_Driver.m_AllocationResults = {VK_ERROR_FRAGMENTED_POOL};
	EXPECT_EQ(Pair(), VK_ERROR_FRAGMENTED_POOL);
	EXPECT_TRUE(m_Pools.m_vPools.empty());
	ASSERT_EQ(m_Driver.m_vAllocations.size(), 1u);
	ASSERT_EQ(m_Driver.m_vDestroyed.size(), 1u);
	EXPECT_EQ(m_Driver.m_vDestroyed[0], m_Driver.m_vAllocations[0].m_Pool);
	EXPECT_EQ(Pair(), VK_SUCCESS);
}

TEST_F(VulkanDescriptors, RetiringOneLargeFrameLeavesNewerSubmissionsAllocated)
{
	std::array<SSet, 66> Completed{};
	m_Pools.m_DefaultAllocSize = 68;
	for(auto &Set : Completed)
		ASSERT_EQ(Allocate(m_Driver, m_Pools, m_Layout, {&Set, 1}), VK_SUCCESS);
	ASSERT_EQ(Pair(), VK_SUCCESS);
	ASSERT_EQ(Retire(Completed), VK_SUCCESS);
	ASSERT_EQ(m_Driver.m_vReleases.size(), 2u);
	EXPECT_EQ(m_Driver.m_vReleases[0].m_Count, 64u);
	EXPECT_EQ(m_Driver.m_vReleases[1].m_Count, 2u);
	ASSERT_EQ(m_Pools.m_vPools.size(), 1u);
	EXPECT_EQ(m_Pools.m_vPools[0].m_CurSize, 2u);
	EXPECT_NE(m_aSets[0].m_Descriptor, VK_NULL_HANDLE);
	EXPECT_NE(m_aSets[1].m_Descriptor, VK_NULL_HANDLE);
}

TEST_F(VulkanDescriptors, FailedFreeKeepsTheCapacityReservedUntilDestruction)
{
	ASSERT_EQ(Pair(), VK_SUCCESS);
	m_Driver.m_ReleaseResult = VK_ERROR_OUT_OF_HOST_MEMORY;
	EXPECT_EQ(Retire(m_aSets), VK_ERROR_OUT_OF_HOST_MEMORY);
	EXPECT_EQ(Retire(m_aSets), VK_SUCCESS);
	EXPECT_EQ(m_Driver.m_vReleases.size(), 1u);
	EXPECT_EQ(m_Pools.m_vPools[0].Available(), 0u);
	EXPECT_EQ(Pair(), VK_SUCCESS);
	EXPECT_EQ(m_Pools.m_vPools.size(), 2u);
}

TEST_F(VulkanDescriptors, TextAndUniformPoolSizesRespectEachLayout)
{
	m_Pools.m_DescriptorsPerSet = 2;
	EXPECT_EQ(CreatePool(m_Driver, m_Pools, std::numeric_limits<uint32_t>::max()), VK_ERROR_INITIALIZATION_FAILED);
	ASSERT_EQ(CreatePool(m_Driver, m_Pools, 4), VK_SUCCESS);
	SPools Uniform;
	Uniform.m_IsUniformPool = true;
	ASSERT_EQ(CreatePool(m_Driver, Uniform, 8), VK_SUCCESS);
	ASSERT_EQ(m_Driver.m_vSizes.size(), 2u);
	EXPECT_EQ(m_Driver.m_vSizes[0].type, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
	EXPECT_EQ(m_Driver.m_vSizes[0].descriptorCount, 8u);
	EXPECT_EQ(m_Driver.m_vSizes[1].type, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC);
	EXPECT_EQ(m_Driver.m_vSizes[1].descriptorCount, 8u);
}

#if defined(VK_VERSION_1_1)
TEST_F(VulkanDescriptors, DriverReportedPoolExhaustionFallsBackToIndividualSets)
{
	ASSERT_EQ(CreatePool(m_Driver, m_Pools, 2), VK_SUCCESS);
	m_Driver.m_AllocationResults = {VK_ERROR_OUT_OF_POOL_MEMORY, VK_SUCCESS, VK_SUCCESS};
	ASSERT_EQ(Pair(), VK_SUCCESS);
	ASSERT_EQ(m_Driver.m_vAllocations.size(), 3u);
	EXPECT_EQ(m_Driver.m_vAllocations[1].m_Count, 1u);
	EXPECT_EQ(m_Driver.m_vAllocations[2].m_Count, 1u);
	EXPECT_EQ(m_Driver.m_Updates, 1);
	EXPECT_EQ(m_Pools.m_vPools.size(), 1u);
	EXPECT_EQ(m_Pools.m_vPools[0].m_CurSize, 2u);
}
#endif

TEST_F(VulkanDescriptors, StaleOwnersCannotDecrementTheLivePool)
{
	ASSERT_EQ(Pair(), VK_SUCCESS);
	SSet Stale = m_aSets.front();
	Stale.m_PoolIndex = m_Pools.m_vPools.size();
	EXPECT_EQ(Retire({&Stale, 1}), VK_ERROR_INITIALIZATION_FAILED);
	EXPECT_EQ(Stale.m_Descriptor, VK_NULL_HANDLE);
	EXPECT_TRUE(m_Driver.m_vReleases.empty());
	EXPECT_EQ(m_Pools.m_vPools[0].m_CurSize, 2u);
	EXPECT_EQ(Retire(m_aSets), VK_SUCCESS);
	EXPECT_EQ(m_Pools.m_vPools[0].m_CurSize, 0u);
}
