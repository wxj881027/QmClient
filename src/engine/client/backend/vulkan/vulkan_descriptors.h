#ifndef ENGINE_CLIENT_BACKEND_VULKAN_VULKAN_DESCRIPTORS_H
#define ENGINE_CLIENT_BACKEND_VULKAN_VULKAN_DESCRIPTORS_H

#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace vulkan_descriptors
{
	struct SPool
	{
		VkDescriptorPool m_Pool = VK_NULL_HANDLE;
		uint32_t m_Size = 0;
		uint32_t m_CurSize = 0;

		uint32_t Available() const { return m_CurSize < m_Size ? m_Size - m_CurSize : 0; }
	};

	struct SPools
	{
		std::vector<SPool> m_vPools;
		uint32_t m_DefaultAllocSize = 0;
		uint32_t m_DescriptorsPerSet = 1;
		bool m_IsUniformPool = false;
	};

	struct SSet
	{
		VkDescriptorSet m_Descriptor = VK_NULL_HANDLE;
		SPools *m_pPools = nullptr;
		size_t m_PoolIndex = std::numeric_limits<size_t>::max();
	};

	template<typename TDriver>
	[[nodiscard]] VkResult CreatePool(TDriver &Driver, SPools &Pools, uint32_t Capacity)
	{
		if(!Capacity || !Pools.m_DescriptorsPerSet || Capacity > std::numeric_limits<uint32_t>::max() / Pools.m_DescriptorsPerSet)
			return VK_ERROR_INITIALIZATION_FAILED;

		const VkDescriptorPoolSize Size{Pools.m_IsUniformPool ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			Capacity * Pools.m_DescriptorsPerSet};
		VkDescriptorPoolCreateInfo Info{};
		Info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		Info.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
		Info.maxSets = Capacity;
		Info.poolSizeCount = 1;
		Info.pPoolSizes = &Size;

		// 先为记录留位，避免设备创建成功后容器扩容失败，丢失池句柄。
		try
		{
			Pools.m_vPools.emplace_back();
		}
		catch(const std::bad_alloc &)
		{
			return VK_ERROR_OUT_OF_HOST_MEMORY;
		}
		catch(const std::length_error &)
		{
			return VK_ERROR_OUT_OF_HOST_MEMORY;
		}
		auto &Pool = Pools.m_vPools.back();
		Pool.m_Size = Capacity;
		const VkResult Result = Driver.CreatePool(Info, Pool.m_Pool);
		if(Result != VK_SUCCESS)
			Pools.m_vPools.pop_back();
		return Result;
	}

	// 仅枚举已过栅栏或尚未提交的资源。不同的池不能混在同一次释放中。
	// 归还期间不扩容、不缓存句柄。设备拒绝释放时保留占用计数，等池销毁时统一清理。
	template<typename TDriver, typename TEnumerate>
	[[nodiscard]] VkResult Release(TDriver &Driver, TEnumerate Enumerate)
	{
		std::array<VkDescriptorSet, 64> aHandles;
		uint32_t Count = 0;
		SPool *pPool = nullptr;
		VkResult Result = VK_SUCCESS;
		const auto Flush = [&] {
			if(!Count)
				return;
			const VkResult Status = Driver.Free(pPool->m_Pool, std::span(aHandles).first(Count));
			if(Status == VK_SUCCESS)
				pPool->m_CurSize -= Count;
			else if(Result == VK_SUCCESS)
				Result = Status;
			Count = 0;
		};
		Enumerate([&](SSet &Owner) {
			const auto Set = std::exchange(Owner, {});
			if(Set.m_Descriptor == VK_NULL_HANDLE)
				return;
			if(!Set.m_pPools || Set.m_PoolIndex >= Set.m_pPools->m_vPools.size())
			{
				if(Result == VK_SUCCESS)
					Result = VK_ERROR_INITIALIZATION_FAILED;
				return;
			}
			auto &Pool = Set.m_pPools->m_vPools[Set.m_PoolIndex];
			if(pPool != &Pool || Count == aHandles.size())
				Flush();
			if(Pool.m_Pool == VK_NULL_HANDLE || Count >= Pool.m_CurSize)
			{
				if(Result == VK_SUCCESS)
					Result = VK_ERROR_INITIALIZATION_FAILED;
				return;
			}
			pPool = &Pool;
			aHandles[Count++] = Set.m_Descriptor;
		});
		Flush();
		return Result;
	}

	inline bool PoolExhausted(VkResult Result)
	{
#if defined(VK_VERSION_1_1)
		if(Result == VK_ERROR_OUT_OF_POOL_MEMORY)
			return true;
#elif defined(VK_KHR_maintenance1)
		if(Result == VK_ERROR_OUT_OF_POOL_MEMORY_KHR)
			return true;
#endif
		return Result == VK_ERROR_FRAGMENTED_POOL;
	}

	// 此处只申请相同布局的一或两套。每次设备调用必须来自同一池，成功后再登记所有权。
	template<typename TDriver>
	[[nodiscard]] VkResult Allocate(TDriver &Driver, SPools &Pools, VkDescriptorSetLayout Layout, std::span<SSet> Sets)
	{
		if(Sets.empty() || Sets.size() > 2 || Layout == VK_NULL_HANDLE)
			return VK_ERROR_INITIALIZATION_FAILED;
		for(const auto &Set : Sets)
			if(Set.m_Descriptor != VK_NULL_HANDLE || Set.m_pPools != nullptr)
				return VK_ERROR_INITIALIZATION_FAILED;

		const VkDescriptorSetLayout aLayouts[] = {Layout, Layout};
		const auto Try = [&](size_t Index, std::span<SSet> Dest) {
			auto &Pool = Pools.m_vPools[Index];
			VkDescriptorSetAllocateInfo Info{};
			Info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
			Info.descriptorPool = Pool.m_Pool;
			Info.descriptorSetCount = static_cast<uint32_t>(Dest.size());
			Info.pSetLayouts = aLayouts;
			VkDescriptorSet aHandles[2]{};
			const VkResult Result = Driver.Allocate(Info, aHandles);
			if(Result == VK_SUCCESS)
			{
				Pool.m_CurSize += Info.descriptorSetCount;
				for(size_t i = 0; i < Dest.size(); ++i)
					Dest[i] = {aHandles[i], &Pools, Index};
			}
			return Result;
		};

		const auto Existing = [&](std::span<SSet> Dest) {
			for(size_t i = 0; i < Pools.m_vPools.size(); ++i)
			{
				if(Pools.m_vPools[i].Available() < Dest.size())
					continue;
				const VkResult Result = Try(i, Dest);
				if(!PoolExhausted(Result))
					return Result;
			}
			return VK_ERROR_FRAGMENTED_POOL;
		};

		VkResult Result = Existing(Sets);
		if(!PoolExhausted(Result))
			return Result;

		if(Sets.size() == 2)
		{
			// 仅有零散空位或驱动拒绝整对申请时，保留单套分配路径。
			unsigned Spare = 0;
			for(const auto &Pool : Pools.m_vPools)
				if((Spare += std::min<uint32_t>(Pool.Available(), 2)) >= 2)
					break;
			if(Spare >= 2)
			{
				Result = Existing(Sets.first(1));
				if(Result == VK_SUCCESS)
				{
					Result = Existing(Sets.last(1));
					if(Result == VK_SUCCESS)
						return Result;
					const VkResult Rollback = Release(Driver, [&](auto Drop) { Drop(Sets.front()); });
					if(Rollback != VK_SUCCESS)
						return Rollback;
				}
				if(!PoolExhausted(Result))
					return Result;
			}
		}

		// 新池只尝试一次。内存不足或设备丢失不会触发无限扩容。
		Result = CreatePool(Driver, Pools, std::max(Pools.m_DefaultAllocSize, static_cast<uint32_t>(Sets.size())));
		if(Result != VK_SUCCESS)
			return Result;
		Result = Try(Pools.m_vPools.size() - 1, Sets);
		if(Result != VK_SUCCESS)
		{
			Driver.DestroyPool(Pools.m_vPools.back().m_Pool);
			Pools.m_vPools.pop_back();
		}
		return Result;
	}

	template<typename TDriver>
	[[nodiscard]] VkResult CreateImageSets(TDriver &Driver, SPools &Pools, VkDescriptorSetLayout Layout, std::span<SSet> Sets, VkImageView Image, std::span<const VkSampler> Samplers)
	{
		if(Sets.size() != Samplers.size() || Image == VK_NULL_HANDLE)
			return VK_ERROR_INITIALIZATION_FAILED;
		for(const auto Sampler : Samplers)
			if(Sampler == VK_NULL_HANDLE)
				return VK_ERROR_INITIALIZATION_FAILED;
		const VkResult Result = Allocate(Driver, Pools, Layout, Sets);
		if(Result != VK_SUCCESS)
			return Result;

		VkDescriptorImageInfo aImages[2]{};
		VkWriteDescriptorSet aWrites[2]{};
		for(size_t i = 0; i < Sets.size(); ++i)
		{
			aImages[i] = {Samplers[i], Image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
			auto &Write = aWrites[i];
			Write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			Write.dstSet = Sets[i].m_Descriptor;
			Write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			Write.descriptorCount = 1;
			Write.pImageInfo = &aImages[i];
		}
		Driver.Update(std::span(aWrites).first(Sets.size()));
		return VK_SUCCESS;
	}
}

#endif
