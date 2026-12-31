#ifndef ENGINE_CLIENT_BACKEND_VULKAN_VULKAN_MULTI_DRAW_H
#define ENGINE_CLIENT_BACKEND_VULKAN_VULKAN_MULTI_DRAW_H

#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

// 只合并同一命令里的索引区间。录制线程各用自己的短表，不借用其他线程的状态或临时内存。
class CVulkanMultiDraw
{
#ifdef VK_EXT_multi_draw
	static constexpr uint32_t BATCH_CAPACITY = 64;
	uint32_t m_Limit = 0;
	PFN_vkCmdDrawMultiIndexedEXT m_pDraw = nullptr;
#endif

public:
	void Configure([[maybe_unused]] uint32_t ApiVersion, [[maybe_unused]] VkInstance Instance,
		[[maybe_unused]] VkPhysicalDevice Gpu, [[maybe_unused]] std::span<const VkExtensionProperties> Available,
		[[maybe_unused]] PFN_vkGetInstanceProcAddr pGetProc)
	{
		*this = {};
#ifdef VK_EXT_multi_draw
		if(ApiVersion < VK_API_VERSION_1_1 || !pGetProc || std::none_of(Available.begin(), Available.end(), [](const auto &Property) {
			   return std::strcmp(Property.extensionName, VK_EXT_MULTI_DRAW_EXTENSION_NAME) == 0;
		   }))
			return;
		const auto pFeatures = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(pGetProc(Instance, "vkGetPhysicalDeviceFeatures2"));
		const auto pProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(pGetProc(Instance, "vkGetPhysicalDeviceProperties2"));
		if(!pFeatures || !pProperties)
			return;

		VkPhysicalDeviceMultiDrawFeaturesEXT Support{};
		Support.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTI_DRAW_FEATURES_EXT;
		VkPhysicalDeviceFeatures2 Features{};
		Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
		Features.pNext = &Support;
		pFeatures(Gpu, &Features);
		if(!Support.multiDraw)
			return;

		VkPhysicalDeviceMultiDrawPropertiesEXT Limits{};
		Limits.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTI_DRAW_PROPERTIES_EXT;
		VkPhysicalDeviceProperties2 Properties{};
		Properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
		Properties.pNext = &Limits;
		pProperties(Gpu, &Properties);
		if(Limits.maxMultiDrawCount >= 2)
			m_Limit = std::min(Limits.maxMultiDrawCount, BATCH_CAPACITY);
#endif
	}

	// 仅在创建调用期间追加扩展和特性节点。失败重试保留原有诊断链及其他扩展次序。
	template<typename TCreate>
	[[nodiscard]] VkResult CreateWithFallback(VkDeviceCreateInfo Info, std::vector<const char *> &vNames, TCreate Create)
	{
		const auto Attempt = [&](const void *pNext) {
			VkDeviceCreateInfo Request = Info;
			Request.pNext = pNext;
			Request.ppEnabledExtensionNames = vNames.data();
			Request.enabledExtensionCount = static_cast<uint32_t>(vNames.size());
			return Create(Request);
		};
#ifdef VK_EXT_multi_draw
		if(m_Limit)
		{
			VkPhysicalDeviceMultiDrawFeaturesEXT Feature{};
			Feature.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTI_DRAW_FEATURES_EXT;
			Feature.pNext = const_cast<void *>(Info.pNext);
			Feature.multiDraw = VK_TRUE;
			vNames.push_back(VK_EXT_MULTI_DRAW_EXTENSION_NAME);
			const VkResult Result = Attempt(&Feature);
			vNames.pop_back();
			if(Result != VK_ERROR_EXTENSION_NOT_PRESENT && Result != VK_ERROR_FEATURE_NOT_PRESENT && Result != VK_ERROR_INITIALIZATION_FAILED)
				return Result;
		}
#endif
		const VkResult Result = Attempt(Info.pNext);
		// 其他可选扩展被驱动拒绝时，调用方还可能换一组扩展重试。
		if(Result == VK_SUCCESS)
			*this = {};
		return Result;
	}

	void Bind([[maybe_unused]] VkDevice Device, [[maybe_unused]] PFN_vkGetDeviceProcAddr pGetProc)
	{
#ifdef VK_EXT_multi_draw
		m_pDraw = m_Limit && pGetProc ? reinterpret_cast<PFN_vkCmdDrawMultiIndexedEXT>(pGetProc(Device, "vkCmdDrawMultiIndexedEXT")) : nullptr;
#endif
	}

	// 设备缓冲容量按 32 位索引个数记录。字节偏移可能超过 4 GiB，先除以步长并校验，再收窄。
	template<typename TDraw>
	[[nodiscard]] bool Record([[maybe_unused]] VkCommandBuffer Buffer, const void *const *ppOffsets, const unsigned *pCounts,
		uint32_t Rows, uint32_t AvailableIndices, int32_t VertexOffset, TDraw DrawSingle) const
	{
		if(!Rows)
			return true;
		if(!ppOffsets || !pCounts)
			return false;
		const auto Read = [&](uint32_t Row, uint32_t &First) {
			const uintptr_t Offset = reinterpret_cast<uintptr_t>(ppOffsets[Row]);
			const uintptr_t Index = Offset / sizeof(uint32_t);
			if(Offset % sizeof(uint32_t) || Index > AvailableIndices || pCounts[Row] > AvailableIndices - Index)
				return false;
			First = static_cast<uint32_t>(Index);
			return true;
		};

		uint32_t Row = 0;
#ifdef VK_EXT_multi_draw
		if(m_pDraw && Rows > 1)
		{
			static_assert(sizeof(VkMultiDrawIndexedInfoEXT) % 4 == 0);
			std::array<VkMultiDrawIndexedInfoEXT, BATCH_CAPACITY> aBatch;
			while(Rows - Row > 1)
			{
				const uint32_t Count = std::min(Rows - Row, m_Limit);
				for(uint32_t i = 0; i < Count; ++i)
				{
					auto &Draw = aBatch[i];
					if(!Read(Row + i, Draw.firstIndex))
						return false;
					Draw.indexCount = pCounts[Row + i];
					Draw.vertexOffset = VertexOffset;
				}
				m_pDraw(Buffer, Count, aBatch.data(), 1, 0, sizeof(VkMultiDrawIndexedInfoEXT), nullptr);
				Row += Count;
			}
		}
#endif
		for(; Row < Rows; ++Row)
		{
			uint32_t First;
			if(!Read(Row, First))
				return false;
			DrawSingle(First, pCounts[Row], VertexOffset);
		}
		return true;
	}
};

#endif
