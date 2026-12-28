#if defined(CONF_BACKEND_VULKAN) || defined(CONF_TEST_VULKAN_LIFECYCLE)

#include <vulkan/vulkan_core.h>

#include <functional>
#include <optional>

namespace vulkan_swapchain
{
	VkResult Replace(VkDevice Device, VkSwapchainCreateInfoKHR Info, VkSwapchainKHR &SwapChain, PFN_vkCreateSwapchainKHR pfnCreate, PFN_vkDestroySwapchainKHR pfnDestroy)
	{
		Info.oldSwapchain = SwapChain;
		VkSwapchainKHR NewSwapChain = VK_NULL_HANDLE;
		const VkResult Result = pfnCreate(Device, &Info, nullptr, &NewSwapChain);
		// 即使新交换链创建失败，传给驱动的旧交换链也已退役。
		if(SwapChain != VK_NULL_HANDLE)
			pfnDestroy(Device, SwapChain, nullptr);
		SwapChain = Result == VK_SUCCESS ? NewSwapChain : VK_NULL_HANDLE;
		return Result;
	}

	int Rebuild(const std::function<int()> &Build, const std::function<void()> &Rollback, const std::function<bool()> &RefreshSurface, bool &RecoveredWithNewSurface)
	{
		RecoveredWithNewSurface = false;
		int Result = Build();
		if(Result == 0)
			return Result;

		Rollback();
		if(!RefreshSurface())
			return Result;

		Result = Build();
		if(Result != 0)
			Rollback();
		else
			RecoveredWithNewSurface = true;
		return Result;
	}

	bool ContainsPixel(VkExtent2D Extent, VkOffset2D Position)
	{
		return Position.x >= 0 && Position.y >= 0 &&
		       static_cast<uint32_t>(Position.x) < Extent.width && static_cast<uint32_t>(Position.y) < Extent.height;
	}

	VkSampleCountFlagBits SelectSampleCount(VkSampleCountFlags Supported, uint32_t Requested)
	{
		for(uint32_t Samples = VK_SAMPLE_COUNT_64_BIT; Samples > VK_SAMPLE_COUNT_1_BIT; Samples >>= 1)
		{
			if(Samples <= Requested && (Supported & Samples) != 0)
				return static_cast<VkSampleCountFlagBits>(Samples);
		}
		return VK_SAMPLE_COUNT_1_BIT;
	}
}

#endif

#if defined(CONF_BACKEND_VULKAN)

#include <base/dbg.h>
#include <base/log.h>
#include <base/math.h>
#include <base/system.h>

#include <engine/client/backend/backend_base.h>
#include <engine/client/backend/readback_image.h>
#include <engine/client/backend/render_target_geometry.h>
#include <engine/client/backend/screenshot_image.h>
#include <engine/client/backend/material_indices.h>
#include <engine/client/backend/vulkan/backend_vulkan.h>
#include <engine/client/backend/vulkan/backend_vulkan_qm_ext.h>
#include <engine/client/backend/vulkan/vulkan_diagnostics.h>
#include <engine/client/backend/vulkan/vulkan_pipeline_cache.h>
#include <engine/client/backend/vulkan/vulkan_pipeline_library.h>
#include <engine/client/backend/vulkan/vulkan_recording_batch.h>
#include <engine/client/backend/vulkan/vulkan_render_workers.h>
#include <engine/client/backend/vulkan/vulkan_rendering_lifecycle.h>
#include <engine/client/backend/vulkan/vulkan_result.h>
#include <engine/client/backend_sdl.h>
#include <engine/client/graphics_threaded.h>
#include <engine/client/qm_tracy.h>
#include <engine/client/qm_tracy_gpu.h>
#include <engine/client/quad_container_render.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/shared/localization.h>
#include <engine/storage.h>

#if defined(CONF_VIDEORECORDER)
#include <engine/shared/video.h>
#endif

#include <game/client/components/qmclient/smoothness_probe.h>

#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>
#include <SDL3/SDL_vulkan.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

// 工作线程分配失败时不能等待主线程或回收共享缓存；交给帧错误处理停止提交。
static thread_local bool s_ThreadIsRenderWorker = false;

#ifndef VK_API_VERSION_MAJOR
#define VK_API_VERSION_MAJOR VK_VERSION_MAJOR
#define VK_API_VERSION_MINOR VK_VERSION_MINOR
#define VK_API_VERSION_PATCH VK_VERSION_PATCH
#endif

// 旧版 Vulkan 头文件可能没有 1.4 宏，补一个与官方编码一致的定义
#ifndef VK_API_VERSION_1_4
#ifdef VK_MAKE_API_VERSION
#define VK_API_VERSION_1_4 VK_MAKE_API_VERSION(0, 1, 4, 0)
#else
#define VK_API_VERSION_1_4 VK_MAKE_VERSION(1, 4, 0)
#endif
#endif

using namespace std::chrono_literals;

class CCommandProcessorFragment_Vulkan : public CCommandProcessorFragment_GLBase
{
	enum EMemoryBlockUsage
	{
		MEMORY_BLOCK_USAGE_TEXTURE = 0,
		MEMORY_BLOCK_USAGE_BUFFER,
		MEMORY_BLOCK_USAGE_STREAM,
		MEMORY_BLOCK_USAGE_STAGING,

		// whenever dummy is used, make sure to deallocate all memory
		MEMORY_BLOCK_USAGE_DUMMY,
	};

	[[nodiscard]] bool IsVerbose()
	{
		return g_Config.m_DbgGfx == DEBUG_GFX_MODE_VERBOSE || g_Config.m_DbgGfx == DEBUG_GFX_MODE_ALL;
	}

	[[nodiscard]] bool FrameProfilingEnabled()
	{
#if defined(CONF_PLATFORM_MACOS)
		return IsVerbose() || g_Config.m_QmMacosGraphicsDiagnostics != 0 || g_Config.m_QmGraphicsTrace != 0;
#else
		return IsVerbose() || g_Config.m_QmGraphicsTrace != 0;
#endif
	}

	static const char *MemoryUsageName(EMemoryBlockUsage MemUsage)
	{
		switch(MemUsage)
		{
		case MEMORY_BLOCK_USAGE_TEXTURE:
			return "texture";
		case MEMORY_BLOCK_USAGE_BUFFER:
			return "buffer";
		case MEMORY_BLOCK_USAGE_STREAM:
			return "stream";
		case MEMORY_BLOCK_USAGE_STAGING:
			return "staging buffer";
		default:
			dbg_assert_failed("Invalid MemUsage: %d", (int)MemUsage);
		}
	}

	void VerboseAllocatedMemory(VkDeviceSize Size, size_t FrameImageIndex, EMemoryBlockUsage MemUsage) const
	{
		log_debug("gfx/vulkan", "Allocated chunk of memory with size %" PRIzu " for frame %" PRIzu " (%s).",
			(size_t)Size, (size_t)m_CurImageIndex, MemoryUsageName(MemUsage));
	}

	void VerboseDeallocatedMemory(VkDeviceSize Size, size_t FrameImageIndex, EMemoryBlockUsage MemUsage) const
	{
		log_debug("gfx/vulkan", "Deallocated chunk of memory with size %" PRIzu " for frame %" PRIzu " (%s).",
			(size_t)Size, (size_t)m_CurImageIndex, MemoryUsageName(MemUsage));
	}

	/************************
	 * STRUCT DEFINITIONS
	 ************************/

	static constexpr size_t STAGING_BUFFER_CACHE_ID = 0;
	static constexpr size_t STAGING_BUFFER_IMAGE_CACHE_ID = 1;
	static constexpr size_t VERTEX_BUFFER_CACHE_ID = 2;
	static constexpr size_t IMAGE_BUFFER_CACHE_ID = 3;
	static constexpr uint32_t FRAME_TIMESTAMP_QUERY_COUNT = 2;
	static constexpr uint32_t TIMESTAMP_QUERIES_PER_IMAGE = 2 * FRAME_TIMESTAMP_QUERY_COUNT;

	struct SDeviceMemoryBlock
	{
		VkDeviceMemory m_Mem = VK_NULL_HANDLE;
		VkDeviceSize m_Size = 0;
		EMemoryBlockUsage m_UsageType;
		VkMemoryPropertyFlags m_Properties = 0;
	};

	struct SDeviceDescriptorPools;

	struct SDeviceDescriptorSet
	{
		VkDescriptorSet m_Descriptor = VK_NULL_HANDLE;
		SDeviceDescriptorPools *m_pPools = nullptr;
		size_t m_PoolIndex = std::numeric_limits<size_t>::max();
	};

	// 描述符归资源所有，动态偏移只属于这一次绘制。不能把偏移写回并发复用的描述符。
	struct SDescriptorBinding
	{
		static constexpr uint32_t STATIC_OFFSET = std::numeric_limits<uint32_t>::max();
		VkDescriptorSet m_Descriptor = VK_NULL_HANDLE;
		uint32_t m_Offset = STATIC_OFFSET;

		bool operator==(const SDescriptorBinding &) const = default;
	};

	struct SDeviceDescriptorPool
	{
		VkDescriptorPool m_Pool;
		VkDeviceSize m_Size = 0;
		VkDeviceSize m_CurSize = 0;
	};

	struct SDeviceDescriptorPools
	{
		std::vector<SDeviceDescriptorPool> m_vPools;
		VkDeviceSize m_DefaultAllocSize = 0;
		uint32_t m_DescriptorsPerSet = 1;
		bool m_IsUniformPool = false;
	};

	// some mix of queue and binary tree
	struct SMemoryHeap
	{
		struct SMemoryHeapElement;
		struct SMemoryHeapQueueElement
		{
			size_t m_AllocationSize;
			// only useful information for the heap
			size_t m_OffsetInHeap;
			// useful for the user of this element
			size_t m_OffsetToAlign;
			SMemoryHeapElement *m_pElementInHeap;
			[[nodiscard]] bool operator>(const SMemoryHeapQueueElement &Other) const { return m_AllocationSize > Other.m_AllocationSize; }
			// respects alignment requirements
			constexpr bool CanFitAllocation(size_t AllocSize, size_t AllocAlignment) const
			{
				size_t ExtraSizeAlign = m_OffsetInHeap % AllocAlignment;
				if(ExtraSizeAlign != 0)
					ExtraSizeAlign = AllocAlignment - ExtraSizeAlign;
				size_t RealAllocSize = AllocSize + ExtraSizeAlign;
				return m_AllocationSize >= RealAllocSize;
			}
		};

		typedef std::multiset<SMemoryHeapQueueElement, std::greater<>> TMemoryHeapQueue;

		struct SMemoryHeapElement
		{
			size_t m_AllocationSize;
			size_t m_Offset;
			SMemoryHeapElement *m_pParent;
			std::unique_ptr<SMemoryHeapElement> m_pLeft;
			std::unique_ptr<SMemoryHeapElement> m_pRight;

			bool m_InUse;
			TMemoryHeapQueue::iterator m_InQueue;
		};

		SMemoryHeapElement m_Root;
		TMemoryHeapQueue m_Elements;

		void Init(size_t Size, size_t Offset)
		{
			m_Root.m_AllocationSize = Size;
			m_Root.m_Offset = Offset;
			m_Root.m_pParent = nullptr;
			m_Root.m_InUse = false;

			SMemoryHeapQueueElement QueueEl;
			QueueEl.m_AllocationSize = Size;
			QueueEl.m_OffsetInHeap = Offset;
			QueueEl.m_OffsetToAlign = Offset;
			QueueEl.m_pElementInHeap = &m_Root;
			m_Root.m_InQueue = m_Elements.insert(QueueEl);
		}

		[[nodiscard]] bool Allocate(size_t AllocSize, size_t AllocAlignment, SMemoryHeapQueueElement &AllocatedMemory)
		{
			if(m_Elements.empty())
			{
				return false;
			}
			else
			{
				// check if there is enough space in this instance
				if(!m_Elements.begin()->CanFitAllocation(AllocSize, AllocAlignment))
				{
					return false;
				}
				else
				{
					// see SMemoryHeapQueueElement::operator>
					SMemoryHeapQueueElement FindAllocSize;
					FindAllocSize.m_AllocationSize = AllocSize;
					// find upper bound for a allocation size
					auto Upper = m_Elements.upper_bound(FindAllocSize);
					// then find the first entry that respects alignment, this is a linear search!
					auto FoundEl = m_Elements.rend();
					for(auto AllocIterator = std::make_reverse_iterator(Upper); AllocIterator != m_Elements.rend(); ++AllocIterator)
					{
						if(AllocIterator->CanFitAllocation(AllocSize, AllocAlignment))
						{
							FoundEl = AllocIterator;
							break;
						}
					}

					auto TopEl = *FoundEl;
					m_Elements.erase(TopEl.m_pElementInHeap->m_InQueue);

					TopEl.m_pElementInHeap->m_InUse = true;

					// calculate the real alloc size + alignment offset
					size_t ExtraSizeAlign = TopEl.m_OffsetInHeap % AllocAlignment;
					if(ExtraSizeAlign != 0)
						ExtraSizeAlign = AllocAlignment - ExtraSizeAlign;
					size_t RealAllocSize = AllocSize + ExtraSizeAlign;

					// the heap element gets children
					TopEl.m_pElementInHeap->m_pLeft = std::make_unique<SMemoryHeapElement>();
					TopEl.m_pElementInHeap->m_pLeft->m_AllocationSize = RealAllocSize;
					TopEl.m_pElementInHeap->m_pLeft->m_Offset = TopEl.m_OffsetInHeap;
					TopEl.m_pElementInHeap->m_pLeft->m_pParent = TopEl.m_pElementInHeap;
					TopEl.m_pElementInHeap->m_pLeft->m_InUse = true;

					if(RealAllocSize < TopEl.m_AllocationSize)
					{
						SMemoryHeapQueueElement RemainingEl;
						RemainingEl.m_OffsetInHeap = TopEl.m_OffsetInHeap + RealAllocSize;
						RemainingEl.m_AllocationSize = TopEl.m_AllocationSize - RealAllocSize;

						TopEl.m_pElementInHeap->m_pRight = std::make_unique<SMemoryHeapElement>();
						TopEl.m_pElementInHeap->m_pRight->m_AllocationSize = RemainingEl.m_AllocationSize;
						TopEl.m_pElementInHeap->m_pRight->m_Offset = RemainingEl.m_OffsetInHeap;
						TopEl.m_pElementInHeap->m_pRight->m_pParent = TopEl.m_pElementInHeap;
						TopEl.m_pElementInHeap->m_pRight->m_InUse = false;

						RemainingEl.m_pElementInHeap = TopEl.m_pElementInHeap->m_pRight.get();
						RemainingEl.m_pElementInHeap->m_InQueue = m_Elements.insert(RemainingEl);
					}

					AllocatedMemory.m_pElementInHeap = TopEl.m_pElementInHeap->m_pLeft.get();
					AllocatedMemory.m_AllocationSize = RealAllocSize;
					AllocatedMemory.m_OffsetInHeap = TopEl.m_OffsetInHeap;
					AllocatedMemory.m_OffsetToAlign = TopEl.m_OffsetInHeap + ExtraSizeAlign;
					return true;
				}
			}
		}

		void Free(const SMemoryHeapQueueElement &AllocatedMemory)
		{
			bool ContinueFree = true;
			SMemoryHeapQueueElement ThisEl = AllocatedMemory;
			while(ContinueFree)
			{
				// first check if the other block is in use, if not merge them again
				SMemoryHeapElement *pThisHeapObj = ThisEl.m_pElementInHeap;
				SMemoryHeapElement *pThisParent = pThisHeapObj->m_pParent;
				pThisHeapObj->m_InUse = false;
				SMemoryHeapElement *pOtherHeapObj = nullptr;
				if(pThisParent != nullptr && pThisHeapObj == pThisParent->m_pLeft.get())
					pOtherHeapObj = pThisHeapObj->m_pParent->m_pRight.get();
				else if(pThisParent != nullptr)
					pOtherHeapObj = pThisHeapObj->m_pParent->m_pLeft.get();

				if((pThisParent != nullptr && pOtherHeapObj == nullptr) || (pOtherHeapObj != nullptr && !pOtherHeapObj->m_InUse))
				{
					// merge them
					if(pOtherHeapObj != nullptr)
					{
						m_Elements.erase(pOtherHeapObj->m_InQueue);
						pOtherHeapObj->m_InUse = false;
					}

					SMemoryHeapQueueElement ParentEl;
					ParentEl.m_OffsetInHeap = pThisParent->m_Offset;
					ParentEl.m_AllocationSize = pThisParent->m_AllocationSize;
					ParentEl.m_pElementInHeap = pThisParent;

					pThisParent->m_pLeft = nullptr;
					pThisParent->m_pRight = nullptr;

					ThisEl = ParentEl;
				}
				else
				{
					// else just put this back into queue
					ThisEl.m_pElementInHeap->m_InQueue = m_Elements.insert(ThisEl);
					ContinueFree = false;
				}
			}
		}

		[[nodiscard]] bool IsUnused() const
		{
			return !m_Root.m_InUse;
		}
	};

	template<size_t Id>
	struct SMemoryBlock
	{
		SMemoryHeap::SMemoryHeapQueueElement m_HeapData;

		VkDeviceSize m_UsedSize;

		// optional
		VkBuffer m_Buffer;

		SDeviceMemoryBlock m_BufferMem;
		void *m_pMappedBuffer;

		bool m_IsCached;
		SMemoryHeap *m_pHeap;
	};

	template<size_t Id>
	struct SMemoryImageBlock : public SMemoryBlock<Id>
	{
		uint32_t m_ImageMemoryBits;
	};

	template<size_t Id>
	struct SMemoryBlockCache
	{
		struct SMemoryCacheHeap
		{
			SMemoryHeap m_Heap;
			VkBuffer m_Buffer = VK_NULL_HANDLE;
			SDeviceMemoryBlock m_BufferMem{};
			void *m_pMappedBuffer = nullptr;
		};
		std::vector<std::unique_ptr<SMemoryCacheHeap>> m_vpMemoryHeaps;
		std::vector<std::vector<SMemoryBlock<Id>>> m_vvFrameDelayedCachedBufferCleanup;

		bool m_CanShrink = false;

		void Init(size_t SwapChainImageCount)
		{
			m_vvFrameDelayedCachedBufferCleanup.resize(SwapChainImageCount);
		}

		void DestroyFrameData()
		{
			for(size_t i = 0; i < m_vvFrameDelayedCachedBufferCleanup.size(); ++i)
				Cleanup(i);
			m_vvFrameDelayedCachedBufferCleanup.clear();
		}

		static void ReleaseBackingMemory(VkDevice Device, const SMemoryCacheHeap &Heap)
		{
			if(Heap.m_pMappedBuffer != nullptr)
				vkUnmapMemory(Device, Heap.m_BufferMem.m_Mem);
			if(Heap.m_Buffer != VK_NULL_HANDLE)
				vkDestroyBuffer(Device, Heap.m_Buffer, nullptr);
			vkFreeMemory(Device, Heap.m_BufferMem.m_Mem, nullptr);
		}

		void Destroy(VkDevice &Device)
		{
			while(!m_vpMemoryHeaps.empty())
				ReleaseQmVulkanCacheHeap(m_vpMemoryHeaps, m_vpMemoryHeaps.begin(), [Device](const SMemoryCacheHeap &Heap) { ReleaseBackingMemory(Device, Heap); });
			m_vvFrameDelayedCachedBufferCleanup.clear();
		}

		void ReturnCompletedBlock(SMemoryBlock<Id> &Block)
		{
			Block.m_UsedSize = 0;
			Block.m_pHeap->Free(Block.m_HeapData);
			m_CanShrink = true;
		}

		void Cleanup(size_t ImgIndex)
		{
			if(ImgIndex >= m_vvFrameDelayedCachedBufferCleanup.size())
				return;
			for(auto &MemBlock : m_vvFrameDelayedCachedBufferCleanup[ImgIndex])
				ReturnCompletedBlock(MemBlock);
			m_vvFrameDelayedCachedBufferCleanup[ImgIndex].clear();
		}

		void FreeMemBlock(SMemoryBlock<Id> &Block, size_t ImgIndex)
		{
			m_vvFrameDelayedCachedBufferCleanup[ImgIndex].push_back(Block);
		}

		// returns the total free'd memory
		size_t Shrink(VkDevice &Device)
		{
			if(!std::exchange(m_CanShrink, false))
				return 0;

			size_t FreedMemory = 0;
			for(auto Heap = m_vpMemoryHeaps.begin(); Heap != m_vpMemoryHeaps.end() && m_vpMemoryHeaps.size() > 1;)
			{
				if(!(*Heap)->m_Heap.IsUnused())
				{
					++Heap;
					continue;
				}

				FreedMemory += (*Heap)->m_BufferMem.m_Size;
				Heap = ReleaseQmVulkanCacheHeap(m_vpMemoryHeaps, Heap, [Device](const SMemoryCacheHeap &Entry) { ReleaseBackingMemory(Device, Entry); });
			}
			return FreedMemory;
		}
	};

	struct CTexture
	{
		VkImage m_Img = VK_NULL_HANDLE;
		SMemoryImageBlock<IMAGE_BUFFER_CACHE_ID> m_ImgMem;
		VkImageView m_ImgView = VK_NULL_HANDLE;
		VkSampler m_aSamplers[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};

		VkImage m_Img3D = VK_NULL_HANDLE;
		SMemoryImageBlock<IMAGE_BUFFER_CACHE_ID> m_Img3DMem;
		VkImageView m_Img3DView = VK_NULL_HANDLE;
		VkSampler m_Sampler3D = VK_NULL_HANDLE;

		uint32_t m_Width = 0;
		uint32_t m_Height = 0;
		uint32_t m_RescaleCount = 0;

		uint32_t m_MipMapCount = 1;

		std::array<SDeviceDescriptorSet, 2> m_aVKStandardTexturedDescrSets;
		SDeviceDescriptorSet m_VKStandard3DTexturedDescrSet;
		SDeviceDescriptorSet m_VKTextDescrSet;
	};

	struct SRenderTarget
	{
		// 多采样目标：m_Image 是 MSAA 颜色附件，resolve 到 m_ResolveImage；
		// m_ImageView 始终是可供采样/回读的单采样视图，因此调用方无需区分目标类型。
		VkImage m_Image = VK_NULL_HANDLE;
		SMemoryImageBlock<IMAGE_BUFFER_CACHE_ID> m_ImageMem;
		VkImageView m_ImageView = VK_NULL_HANDLE;
		VkImageView m_AttachmentImageView = VK_NULL_HANDLE;
		VkImage m_ResolveImage = VK_NULL_HANDLE;
		SMemoryImageBlock<IMAGE_BUFFER_CACHE_ID> m_ResolveImageMem;
		VkFramebuffer m_Framebuffer = VK_NULL_HANDLE;
		VkFormat m_Format = VK_FORMAT_UNDEFINED;
		VkImageLayout m_Layout = VK_IMAGE_LAYOUT_UNDEFINED;
		VkImageLayout m_MSAALayout = VK_IMAGE_LAYOUT_UNDEFINED;
		uint32_t m_Width = 0;
		uint32_t m_Height = 0;
		uint32_t m_SampleCount = 1;
		VkImage m_DepthImage = VK_NULL_HANDLE;
		SMemoryImageBlock<IMAGE_BUFFER_CACHE_ID> m_DepthImageMem;
		VkImageView m_DepthImageView = VK_NULL_HANDLE;
		bool m_HasDepth = false;
		std::array<SDeviceDescriptorSet, 2> m_aVKStandardTexturedDescrSets;
	};

	struct SBufferObject
	{
		SMemoryBlock<VERTEX_BUFFER_CACHE_ID> m_Mem;
	};

	struct SBufferObjectFrame
	{
		SBufferObject m_BufferObject;

		// since stream buffers can be used the cur buffer should always be used for rendering
		bool m_IsStreamedBuffer = false;
		VkBuffer m_CurBuffer = VK_NULL_HANDLE;
		size_t m_CurBufferOffset = 0;
	};

	struct SBufferContainer
	{
		int m_BufferObjectIndex = -1;
	};

	struct SStreamAllocation
	{
		CCommandProcessorFragment_Vulkan *m_pOwner = nullptr;
		VkDevice m_Device = VK_NULL_HANDLE;
		VkBuffer m_Buffer = VK_NULL_HANDLE;
		SDeviceMemoryBlock m_BufferMem{};
		uint8_t *m_pMappedBufferData = nullptr;
		std::array<SDeviceDescriptorSet, 2> m_aUniformSets{};

		SStreamAllocation() = default;
		SStreamAllocation(const SStreamAllocation &) = delete;
		SStreamAllocation &operator=(const SStreamAllocation &) = delete;

		~SStreamAllocation()
		{
			if(!m_pOwner || m_Device == VK_NULL_HANDLE || m_Device != m_pOwner->m_VKDevice)
				return;
			for(auto &Set : m_aUniformSets)
				m_pOwner->FreeDescriptorSetFromPool(Set);
			if(m_pMappedBufferData)
				vkUnmapMemory(m_pOwner->m_VKDevice, m_BufferMem.m_Mem);
			m_pOwner->CleanBufferPair(m_pOwner->m_CurImageIndex, m_Buffer, m_BufferMem);
		}
	};
	using TFrameStream = vulkan_memory::CFrameStream<SStreamAllocation>;

	enum EVulkanBackendAddressModes
	{
		VULKAN_BACKEND_ADDRESS_MODE_REPEAT = 0,
		VULKAN_BACKEND_ADDRESS_MODE_CLAMP_EDGES,

		VULKAN_BACKEND_ADDRESS_MODE_COUNT,
	};

	enum EVulkanBackendBlendModes
	{
		VULKAN_BACKEND_BLEND_MODE_ALPHA = 0,
		VULKAN_BACKEND_BLEND_MODE_NONE,
		VULKAN_BACKEND_BLEND_MODE_ADDITATIVE,

		VULKAN_BACKEND_BLEND_MODE_COUNT,
	};

	enum EVulkanBackendClipModes
	{
		VULKAN_BACKEND_CLIP_MODE_NONE = 0,
		VULKAN_BACKEND_CLIP_MODE_DYNAMIC_SCISSOR_AND_VIEWPORT,

		VULKAN_BACKEND_CLIP_MODE_COUNT,
	};

	enum EVulkanBackendTextureModes
	{
		VULKAN_BACKEND_TEXTURE_MODE_NOT_TEXTURED = 0,
		VULKAN_BACKEND_TEXTURE_MODE_TEXTURED,

		VULKAN_BACKEND_TEXTURE_MODE_COUNT,
	};

	struct SPipelineContainer
	{
		// 3 blend modes - 2 viewport & scissor modes - 2 texture modes
		std::array<std::array<std::array<VkPipelineLayout, VULKAN_BACKEND_TEXTURE_MODE_COUNT>, VULKAN_BACKEND_CLIP_MODE_COUNT>, VULKAN_BACKEND_BLEND_MODE_COUNT> m_aaaPipelineLayouts{};
		std::array<std::array<std::array<VkPipeline, VULKAN_BACKEND_TEXTURE_MODE_COUNT>, VULKAN_BACKEND_CLIP_MODE_COUNT>, VULKAN_BACKEND_BLEND_MODE_COUNT> m_aaaPipelines{};
		decltype(m_aaaPipelines) m_aaaRenderTargetPipelines{};
		bool m_RenderTargetOnly = false;

		void Destroy(VkDevice &Device)
		{
			for(auto &aaPipes : m_aaaRenderTargetPipelines)
				for(auto &aPipes : aaPipes)
					for(auto &Pipeline : aPipes)
					{
						if(Pipeline != VK_NULL_HANDLE)
							vkDestroyPipeline(Device, Pipeline, nullptr);
						Pipeline = VK_NULL_HANDLE;
					}
			m_RenderTargetOnly = false;
			// 布局由设备统一拥有，管线只借用。
			m_aaaPipelineLayouts = {};
			for(auto &aaPipe : m_aaaPipelines)
			{
				for(auto &aPipe : aaPipe)
				{
					for(auto &Pipe : aPipe)
					{
						if(Pipe != VK_NULL_HANDLE)
							vkDestroyPipeline(Device, Pipe, nullptr);
						Pipe = VK_NULL_HANDLE;
					}
				}
			}
		}
	};

	/*******************************
	 * UNIFORM PUSH CONSTANT LAYOUTS
	 ********************************/

	struct SUniformGPos
	{
		float m_aPos[4 * 2];
		// 8-bit 输出前静态 IGN 抖动开关：只有 UI 模糊最终全分辨率合成传 1，其余标准管线绘制传 0。
		float m_Dither;
	};

	void PushDrawBytes(size_t Thread, VkCommandBuffer CommandBuffer, VkPipelineLayout Layout, VkShaderStageFlags Stages, uint32_t Offset, uint32_t Size, const void *pData)
	{
		if(m_vDrawCommandStates[Thread].m_Push.Update(Layout, Stages, Offset, Size, pData))
			vkCmdPushConstants(CommandBuffer, Layout, Stages, Offset, Size, pData);
	}

	template<uint32_t Offset = 0, typename T>
	void PushDrawConstants(size_t Thread, VkCommandBuffer CommandBuffer, VkPipelineLayout Layout, VkShaderStageFlags Stages, const T &Data)
	{
		static_assert(Offset % 4 == 0 && sizeof(T) % 4 == 0 && Offset + sizeof(T) <= 128);
		PushDrawBytes(Thread, CommandBuffer, Layout, Stages, Offset, sizeof(T), &Data);
	}

	void PushGPosConstants(size_t RenderThreadIndex, VkCommandBuffer CommandBuffer, VkPipelineLayout PipeLayout, VkShaderStageFlags Stages, const float *pPos, float Dither)
	{
		SUniformGPos Push{};
		mem_copy(Push.m_aPos, pPos, sizeof(Push.m_aPos));
		Push.m_Dither = Dither;
		PushDrawConstants(RenderThreadIndex, CommandBuffer, PipeLayout, Stages, Push);
	}

	// 投影占 32 字节，其余 96 字节放六个精确的矩形边界，适配 Vulkan 的最低推送常量容量。
	static constexpr uint8_t MAX_ROUNDED_INSTANCES = 6;
	struct SUniformSdfRect
	{
		std::array<float, 8> m_aPos;
		vec4 m_Bounds;
	};
	static_assert(offsetof(SUniformSdfRect, m_Bounds) == 32 && sizeof(SUniformSdfRect) == 48);
	static_assert(32 + MAX_ROUNDED_INSTANCES * sizeof(vec4) == 128);

	struct SUniformGaussianBlur
	{
		vec2 m_TexelOffset;
		int32_t m_Radius;
		int32_t m_Mode;
		std::array<float, IGraphics::GAUSSIAN_BLUR_MAX_RADIUS + 1> m_aWeights;
		int32_t m_Pass;
	};
	static_assert(sizeof(SUniformGaussianBlur) == 64);

	struct SUniformGTextPos
	{
		float m_aPos[4 * 2];
		float m_TextureSize;
	};

	typedef vec3 SUniformTextGFragmentOffset;

	struct SUniformTextGFragmentConstants
	{
		ColorRGBA m_TextColor;
		ColorRGBA m_TextOutlineColor;
	};

	struct SUniformTextFragment
	{
		SUniformTextGFragmentConstants m_Constants;
	};

	struct SUniformTileGPos
	{
		float m_aPos[4 * 2];
	};

	struct SUniformTileGPosBorder : public SUniformTileGPos
	{
		vec2 m_Offset;
		vec2 m_Scale;
	};

	typedef ColorRGBA SUniformTileGVertColor;

	struct SUniformTileGVertColorAlign
	{
		float m_aPad[(64 - 48) / 4];
	};

	struct SUniformPrimExGPosRotationless
	{
		float m_aPos[4 * 2];
	};

	struct SUniformPrimExGPos : public SUniformPrimExGPosRotationless
	{
		vec2 m_Center;
		float m_Rotation;
	};

	typedef ColorRGBA SUniformPrimExGVertColor;

	struct SUniformPrimExGVertColorAlign
	{
		float m_aPad[(48 - 44) / 4];
	};

	struct SUniformSpriteMultiGPos
	{
		float m_aPos[4 * 2];
		vec2 m_Center;
	};

	typedef ColorRGBA SUniformSpriteMultiGVertColor;

	struct SUniformSpriteMultiGVertColorAlign
	{
		float m_aPad[(48 - 40) / 4];
	};

	struct SUniformSpriteMultiPushGPosBase
	{
		float m_aPos[4 * 2];
		vec2 m_Center;
		vec2 m_Padding;
	};

	struct SUniformSpriteMultiPushGPos : public SUniformSpriteMultiPushGPosBase
	{
		vec4 m_aPSR[1];
	};

	typedef ColorRGBA SUniformSpriteMultiPushGVertColor;

	using SSpriteBatch = CCommandBuffer::SCommand_RenderQuadContainerAsSpriteMultiple;
	using SColoredSprite = SSpriteBatch::SColoredSprite;
	static constexpr uint32_t MAX_PUSHED_COLORED_SPRITES = 2;
	static constexpr uint32_t COLORED_PUSH_SIZE = sizeof(SUniformSpriteMultiPushGPosBase) + MAX_PUSHED_COLORED_SPRITES * sizeof(SColoredSprite);
	static_assert(sizeof(SColoredSprite) == 32 && offsetof(SColoredSprite, m_Color) == 16);
	static_assert(sizeof(SUniformSpriteMultiPushGPosBase) == 48 && COLORED_PUSH_SIZE <= 128);
	static_assert(SSpriteBatch::MAX_COLORED_SPRITES * sizeof(SColoredSprite) == 512 * sizeof(IGraphics::SRenderSpriteInfo));

	struct SUniformQuadGPosBase
	{
		float m_aPos[4 * 2];
		int32_t m_QuadOffset;
	};

	struct SUniformQuadPushGBufferObject
	{
		ColorRGBA m_VertColor;
		vec2 m_Offset;
		float m_Rotation;
		float m_Padding;
	};

	struct SUniformQuadGroupedGPos
	{
		float m_aPos[4 * 2];
		SUniformQuadPushGBufferObject m_BOPush;
		// 无贴图纯顶点色 Quad（主题天空渐变等）写入 8-bit 帧缓冲前的静态 IGN 抖动开关。
		float m_Dither;
	};

	struct SUniformQuadGPos
	{
		float m_aPos[4 * 2];
		int32_t m_QuadOffset;
		float m_Dither;
	};

	enum ESupportedSamplerTypes
	{
		SUPPORTED_SAMPLER_TYPE_REPEAT = 0,
		SUPPORTED_SAMPLER_TYPE_CLAMP_TO_EDGE,
		SUPPORTED_SAMPLER_TYPE_2D_TEXTURE_ARRAY,

		SUPPORTED_SAMPLER_TYPE_COUNT,
	};

	struct SSwapImgViewportExtent
	{
		VkExtent2D m_SwapImageViewport;
		bool m_HasForcedViewport = false;
		VkExtent2D m_ForcedViewport;

		// the viewport of the resulting presented image on the screen
		// if there is a forced viewport the resulting image is smaller
		// than the full swap image size
		VkExtent2D GetPresentedImageViewport() const
		{
			uint32_t ViewportWidth = m_SwapImageViewport.width;
			uint32_t ViewportHeight = m_SwapImageViewport.height;
			if(m_HasForcedViewport)
			{
				ViewportWidth = m_ForcedViewport.width;
				ViewportHeight = m_ForcedViewport.height;
			}

			return {ViewportWidth, ViewportHeight};
		}
	};

	struct SSwapChainMultiSampleImage
	{
		VkImage m_Image = VK_NULL_HANDLE;
		SMemoryImageBlock<IMAGE_BUFFER_CACHE_ID> m_ImgMem;
		VkImageView m_ImgView = VK_NULL_HANDLE;
	};

	/************************
	 * MEMBER VARIABLES
	 ************************/

	CQmVulkanPipelineLibrary m_PipelineLibrary;

	SMemoryBlockCache<STAGING_BUFFER_CACHE_ID> m_StagingBufferCache;
	SMemoryBlockCache<STAGING_BUFFER_IMAGE_CACHE_ID> m_StagingBufferCacheImage;
	SMemoryBlockCache<VERTEX_BUFFER_CACHE_ID> m_VertexBufferCache;
	std::map<uint32_t, SMemoryBlockCache<IMAGE_BUFFER_CACHE_ID>> m_ImageBufferCaches;

	std::vector<VkMappedMemoryRange> m_vNonFlushedStagingBufferRange;

	std::vector<CTexture> m_vTextures;
	std::vector<SRenderTarget> m_vRenderTargets;
	CQmVulkanRenderTargetRetirement<SRenderTarget, 32> m_RetiredRenderTargets;

	std::atomic<uint64_t> *m_pTextureMemoryUsage;
	std::atomic<uint64_t> *m_pBufferMemoryUsage;
	std::atomic<uint64_t> *m_pStreamMemoryUsage;
	std::atomic<uint64_t> *m_pStagingMemoryUsage;
	std::atomic<uint64_t> *m_pDeviceMemoryBudgetBytes = nullptr;
	std::atomic<uint64_t> *m_pDeviceMemoryUsageBytes = nullptr;
	std::atomic<uint64_t> *m_pDeviceMemoryBudgetSequence = nullptr;
	std::atomic<bool> *m_pDeviceMemoryBudgetAvailable = nullptr;
	int64_t m_DeviceMemoryBudgetLastUpdateNs = 0;
	bool m_DeviceMemoryBudgetExtensionEnabled = false;

	TTwGraphicsGpuList *m_pGpuList;

	int m_GlobalTextureLodBIAS;
	uint32_t m_MultiSamplingCount = 1;

	uint32_t m_NextMultiSamplingCount = std::numeric_limits<uint32_t>::max();

	bool m_RecreateSwapChain = false;
	bool m_SwapchainCreated = false;
	bool m_VulkanInitializationComplete = false;
	bool m_RenderingPaused = false;
	bool m_RetryAcquireNextFrame = false;
	bool m_FramePrepared = false;
	bool m_HasDynamicViewport = false;
	bool m_ForceSingleThreadedRender = false;
	SBackendCapabilities *m_pBackendCapabilities = nullptr;
	VkOffset2D m_DynamicViewportOffset;
	VkExtent2D m_DynamicViewportSize;

	bool m_AllowsLinearBlitting = false;
	bool m_OptimalSwapChainImageBlitting = false;
	bool m_OptimalSwapChainImageLinearBlitting = false;
	bool m_OptimalRGBAImageBlitting = false;
	bool m_MaskTextures = false;
	bool m_LinearRGBAImageBlitting = false;

	// 固定缓冲前缀供流式面片和小容器共用，尾部只放材质索引。
	struct SInitialIndices
	{
		std::array<uint32_t, (size_t)CCommandBuffer::MAX_VERTICES / 4 * 6> m_aQuads;
		SMaterialIndices m_Material;
	};
	VkBuffer m_IndexBuffer = VK_NULL_HANDLE;
	SDeviceMemoryBlock m_IndexBufferMemory;

	VkBuffer m_RenderIndexBuffer = VK_NULL_HANDLE;
	SDeviceMemoryBlock m_RenderIndexBufferMemory;
	size_t m_RenderIndexCount = 0;

	// 扩容前只借用固定缓冲。两个拥有者从不保存同一份设备资源。
	VkBuffer RenderIndexBuffer() const
	{
		return m_RenderIndexBuffer != VK_NULL_HANDLE ? m_RenderIndexBuffer : m_IndexBuffer;
	}

	VkDeviceSize m_NonCoherentMemAlignment;
	VkDeviceSize m_OptimalImageCopyMemAlignment;
	uint32_t m_MaxTextureSize;
	uint32_t m_MaxSamplerAnisotropy;
	bool m_SamplerAnisotropyEnabled = false;
	VkSampleCountFlags m_MaxMultiSample;

	uint32_t m_MinUniformAlign = 1;

	struct SReadbackBuffer
	{
		VkBuffer m_Buffer = VK_NULL_HANDLE;
		SDeviceMemoryBlock m_Memory{};
		const uint8_t *m_pMapped = nullptr;
		size_t m_Capacity = 0;
	};
	SReadbackBuffer m_TargetTransfer;
	CQmVulkanTargetReadback m_TargetReadback;
	uint64_t m_TargetReadbackFrame = 0;

	// 一张交换链图像独占一个按需创建的单像素缓冲。帧槽的提交栅栏也就是读回完成信号。
	struct SPixelTransfer : SReadbackBuffer
	{
		CFramePixelRequest m_Request;
		bool m_Bgra = false;
	};
	std::vector<uint8_t> m_vScreenshotHelper;

	SDeviceMemoryBlock m_GetPresentedImgDataHelperMem;
	VkCommandBuffer m_ReadbackCommandBuffer = VK_NULL_HANDLE;
	VkImage m_GetPresentedImgDataHelperImage = VK_NULL_HANDLE;
	uint8_t *m_pGetPresentedImgDataHelperMappedMemory = nullptr;
	VkDeviceSize m_GetPresentedImgDataHelperMappedLayoutOffset = 0;
	VkDeviceSize m_GetPresentedImgDataHelperMappedLayoutPitch = 0;
	VkDeviceSize m_GetPresentedImgDataHelperMappedLayoutSize = 0;
	uint32_t m_GetPresentedImgDataHelperWidth = 0;
	uint32_t m_GetPresentedImgDataHelperHeight = 0;
	VkFence m_GetPresentedImgDataHelperFence = VK_NULL_HANDLE;
	VkImage m_PresentedSnapshotImage = VK_NULL_HANDLE;
	SMemoryImageBlock<IMAGE_BUFFER_CACHE_ID> m_PresentedSnapshotMemory;
	VkExtent2D m_PresentedSnapshotExtent{};
	VkFormat m_PresentedSnapshotFormat = VK_FORMAT_UNDEFINED;
	bool m_PresentedSnapshotInitialized = false;
	bool m_PresentedSnapshotValid = false;

	std::array<VkSampler, SUPPORTED_SAMPLER_TYPE_COUNT> m_aSamplers{};

	class IStorage *m_pStorage = nullptr;
	CQmVulkanPipelineCache m_PipelineCache;

	struct SDelayedBufferCleanupItem
	{
		VkBuffer m_Buffer;
		SDeviceMemoryBlock m_Mem;
		void *m_pMappedData = nullptr;
	};

	struct SFrameProfileStats
	{
		uint64_t m_CommandCount = 0;
		uint64_t m_EstimatedRenderCallCount = 0;
		uint64_t m_RenderCommands = 0;
		uint64_t m_CommandPrepares = 0;
		uint64_t m_MainCommandRecords = 0;
		uint64_t m_ThreadCommandRecords = 0;
		uint64_t m_DrawCalls = 0;
		uint64_t m_PipelineBinds = 0;
		uint64_t m_PipelineBindSkips = 0;
		uint64_t m_VertexBufferBinds = 0;
		uint64_t m_VertexBufferBindSkips = 0;
		uint64_t m_IndexBufferBinds = 0;
		uint64_t m_IndexBufferBindSkips = 0;
		uint64_t m_DynamicStateSets = 0;
		uint64_t m_DynamicStateSetSkips = 0;
		uint64_t m_DescriptorBinds = 0;
		uint64_t m_DescriptorBindSkips = 0;
		uint64_t m_DescriptorPoolAllocations = 0;
		uint64_t m_DescriptorAllocations = 0;
		uint64_t m_DescriptorUpdates = 0;
		uint64_t m_StreamUploads = 0;
		uint64_t m_StreamUploadBytes = 0;
		uint64_t m_StreamBufferAllocations = 0;
		uint64_t m_StreamBufferAllocationBytes = 0;
		uint64_t m_StagingUploads = 0;
		uint64_t m_StagingUploadBytes = 0;
		uint64_t m_StagingBufferAllocations = 0;
		uint64_t m_StagingBufferAllocationBytes = 0;
		uint64_t m_FlushCalls = 0;
		uint64_t m_FlushRanges = 0;
		uint64_t m_InvalidateCalls = 0;
		uint64_t m_InvalidateRanges = 0;
		uint64_t m_ReadbackRequests = 0;
		uint64_t m_ReadbackBytes = 0;
		uint64_t m_BarrierCalls = 0;
		uint64_t m_Barriers = 0;
		uint64_t m_QueueSubmits = 0;
		uint64_t m_QueueSubmitCommandBuffers = 0;
		uint64_t m_FenceWaits = 0;
		uint64_t m_QueueWaits = 0;
		uint64_t m_DeviceWaits = 0;
		uint64_t m_TextRenderPrepares = 0;
		uint64_t m_TextRenderInvalidContainer = 0;
		uint64_t m_TextRenderInvalidBufferObject = 0;
		uint64_t m_TextRenderMissingBuffer = 0;
		uint64_t m_TextRenderInvalidTexture = 0;
		uint64_t m_TextRenderMissingDescriptor = 0;
		uint64_t m_TextRenderZeroDraw = 0;
		std::chrono::nanoseconds m_CPUFrameTime = 0ns;
		std::chrono::nanoseconds m_GPUFrameTime = 0ns;
		std::chrono::nanoseconds m_CPUCommandPrepareTime = 0ns;
		std::chrono::nanoseconds m_CPUMainCommandRecordTime = 0ns;
		std::chrono::nanoseconds m_CPUThreadCommandRecordTime = 0ns;
		std::chrono::nanoseconds m_CPUFenceWaitTime = 0ns;
		std::chrono::nanoseconds m_CPUAcquireTime = 0ns;
		std::chrono::nanoseconds m_CPUPresentTime = 0ns;
		std::chrono::nanoseconds m_CPUQueueSubmitTime = 0ns;
		std::chrono::nanoseconds m_CPUQueueWaitTime = 0ns;
		std::chrono::nanoseconds m_CPUDeviceWaitTime = 0ns;
		std::chrono::nanoseconds m_CPUInvalidateTime = 0ns;
		bool m_HasGPUFrameTime = false;

		void Add(const SFrameProfileStats &Other)
		{
			m_CommandCount += Other.m_CommandCount;
			m_EstimatedRenderCallCount += Other.m_EstimatedRenderCallCount;
			m_RenderCommands += Other.m_RenderCommands;
			m_CommandPrepares += Other.m_CommandPrepares;
			m_MainCommandRecords += Other.m_MainCommandRecords;
			m_ThreadCommandRecords += Other.m_ThreadCommandRecords;
			m_DrawCalls += Other.m_DrawCalls;
			m_PipelineBinds += Other.m_PipelineBinds;
			m_PipelineBindSkips += Other.m_PipelineBindSkips;
			m_VertexBufferBinds += Other.m_VertexBufferBinds;
			m_VertexBufferBindSkips += Other.m_VertexBufferBindSkips;
			m_IndexBufferBinds += Other.m_IndexBufferBinds;
			m_IndexBufferBindSkips += Other.m_IndexBufferBindSkips;
			m_DynamicStateSets += Other.m_DynamicStateSets;
			m_DynamicStateSetSkips += Other.m_DynamicStateSetSkips;
			m_DescriptorBinds += Other.m_DescriptorBinds;
			m_DescriptorBindSkips += Other.m_DescriptorBindSkips;
			m_DescriptorPoolAllocations += Other.m_DescriptorPoolAllocations;
			m_DescriptorAllocations += Other.m_DescriptorAllocations;
			m_DescriptorUpdates += Other.m_DescriptorUpdates;
			m_StreamUploads += Other.m_StreamUploads;
			m_StreamUploadBytes += Other.m_StreamUploadBytes;
			m_StreamBufferAllocations += Other.m_StreamBufferAllocations;
			m_StreamBufferAllocationBytes += Other.m_StreamBufferAllocationBytes;
			m_StagingUploads += Other.m_StagingUploads;
			m_StagingUploadBytes += Other.m_StagingUploadBytes;
			m_StagingBufferAllocations += Other.m_StagingBufferAllocations;
			m_StagingBufferAllocationBytes += Other.m_StagingBufferAllocationBytes;
			m_FlushCalls += Other.m_FlushCalls;
			m_FlushRanges += Other.m_FlushRanges;
			m_InvalidateCalls += Other.m_InvalidateCalls;
			m_InvalidateRanges += Other.m_InvalidateRanges;
			m_ReadbackRequests += Other.m_ReadbackRequests;
			m_ReadbackBytes += Other.m_ReadbackBytes;
			m_BarrierCalls += Other.m_BarrierCalls;
			m_Barriers += Other.m_Barriers;
			m_QueueSubmits += Other.m_QueueSubmits;
			m_QueueSubmitCommandBuffers += Other.m_QueueSubmitCommandBuffers;
			m_FenceWaits += Other.m_FenceWaits;
			m_QueueWaits += Other.m_QueueWaits;
			m_DeviceWaits += Other.m_DeviceWaits;
			m_TextRenderPrepares += Other.m_TextRenderPrepares;
			m_TextRenderInvalidContainer += Other.m_TextRenderInvalidContainer;
			m_TextRenderInvalidBufferObject += Other.m_TextRenderInvalidBufferObject;
			m_TextRenderMissingBuffer += Other.m_TextRenderMissingBuffer;
			m_TextRenderInvalidTexture += Other.m_TextRenderInvalidTexture;
			m_TextRenderMissingDescriptor += Other.m_TextRenderMissingDescriptor;
			m_TextRenderZeroDraw += Other.m_TextRenderZeroDraw;
			m_CPUFrameTime += Other.m_CPUFrameTime;
			m_CPUCommandPrepareTime += Other.m_CPUCommandPrepareTime;
			m_CPUMainCommandRecordTime += Other.m_CPUMainCommandRecordTime;
			m_CPUThreadCommandRecordTime += Other.m_CPUThreadCommandRecordTime;
			m_CPUQueueWaitTime += Other.m_CPUQueueWaitTime;
			m_CPUDeviceWaitTime += Other.m_CPUDeviceWaitTime;
			m_CPUInvalidateTime += Other.m_CPUInvalidateTime;
			if(Other.m_HasGPUFrameTime)
			{
				m_GPUFrameTime = Other.m_GPUFrameTime;
				m_HasGPUFrameTime = true;
			}
			m_CPUFenceWaitTime += Other.m_CPUFenceWaitTime;
			m_CPUAcquireTime += Other.m_CPUAcquireTime;
			m_CPUPresentTime += Other.m_CPUPresentTime;
			m_CPUQueueSubmitTime += Other.m_CPUQueueSubmitTime;
		}
	};

	// 各线程只写自己当前命令缓冲的状态，避免相邻线程频繁改写同一缓存行。
	struct alignas(64) SDrawCommandState
	{
		VkPipeline m_Pipeline = VK_NULL_HANDLE;
		VkBuffer m_VertexBuffer = VK_NULL_HANDLE;
		VkDeviceSize m_VertexBufferOffset = std::numeric_limits<VkDeviceSize>::max();
		VkBuffer m_IndexBuffer = VK_NULL_HANDLE;
		VkDeviceSize m_IndexBufferOffset = std::numeric_limits<VkDeviceSize>::max();
		VkIndexType m_IndexBufferType = VK_INDEX_TYPE_MAX_ENUM;
		std::array<VkDescriptorSet, 1 + CCommandBuffer::SCommand_RenderQuadContainerEx::MAX_TEXTURES> m_aDescriptorSets{};
		uint32_t m_SetCount = 0;
		uint32_t m_DynamicOffset = SDescriptorBinding::STATIC_OFFSET;
		VkPipelineLayout m_DescriptorLayout = VK_NULL_HANDLE;
		CQmVulkanPushState m_Push;
		bool m_HasDynamicViewportScissor = false;
		VkViewport m_Viewport = {};
		VkRect2D m_Scissor = {};
	};

	SFrameProfileStats m_FrameProfileStats;
	std::vector<SFrameProfileStats> m_vThreadFrameProfileStats;
	std::vector<SDrawCommandState> m_vDrawCommandStates;
	std::chrono::nanoseconds m_FrameProfileStartTime = 0ns;
	uint64_t m_LastFrameProfileLogFrame = 0;
	VkQueryPool m_FrameTimestampQueryPool = VK_NULL_HANDLE;
#if defined(QMCLIENT_TRACY_ENABLED)
	// Tracy GPU 上下文（per-pass GPU 时间）：仅构建开启且启动时 qm_tracy 开启才创建，
	// 创建失败保持空，下面的 QM_GPU_ZONE 全部空转。中途开关配置不中途创建/销毁（避免池生命周期竞态）。
	tracy::VkCtx *m_pTracyVkCtx = nullptr;
	tracy::VkCtxScope *m_pTracyGpuFrameScope = nullptr;
	tracy::VkCtxScope *m_pTracyGpuRtScope = nullptr;
	tracy::VkCtxScope *m_pTracyGpuMemScope = nullptr;
#endif
	std::vector<bool> m_vFrameTimestampQueriesPending;
	struct SMemoryTimestampQuery
	{
		bool m_Recording = false;
		bool m_Pending = false;
		uint64_t m_Frame = 0;
	};
	std::vector<SMemoryTimestampQuery> m_vMemoryTimestampQueries;
	float m_FrameTimestampPeriod = 0.0f;
	uint32_t m_FrameTimestampValidBits = 0;
	bool m_FrameTimestampQueriesSupported = false;
	bool m_FrameTimestampQueryRecorded = false;
	bool m_FrameProfilingActive = false;
	uint32_t m_RequestedApiVersion = VK_API_VERSION_1_1;
	uint32_t m_EffectiveApiVersion = VK_API_VERSION_1_1;
	VkPresentModeKHR m_PresentMode = VK_PRESENT_MODE_FIFO_KHR;
	int m_LastVulkanPresentModeConfig = -1;
	VkResult m_LastVulkanInstanceCreateResult = VK_SUCCESS;
	bool m_RequiredVulkanVersionUnavailable = false;

	size_t m_ThreadCount = 1;
	static constexpr size_t MAIN_THREAD_INDEX = 0;
	size_t m_CurCommandInPipe = 0;
	size_t m_CommandsInPipe = 0;
	size_t m_RenderCallsInPipe = 0;
	CQmVulkanRenderScheduler m_RenderScheduler;

	CVulkanRenderWorkers m_RenderWorkers;

private:
	std::vector<VkImageView> m_vSwapChainImageViewList;
	std::vector<SSwapChainMultiSampleImage> m_vSwapChainMultiSamplingImages;
	std::vector<VkFramebuffer> m_vFramebufferList;
	struct SWorkerRecording
	{
		VkCommandBuffer m_CommandBuffer = VK_NULL_HANDLE;
		bool m_Used = false;
	};

	// 交换链图像的提交栅栏同时保护主命令、上传、分段 secondary 和延迟销毁对象。
	// 上传在前，绘制在后，可以直接把整个数组或仅绘制部分交给图形队列。
	struct SFrameResources
	{
		std::array<VkCommandBuffer, 2> m_aPrimary{};
		std::vector<SWorkerRecording> m_vWorkers;
		std::vector<VkCommandBuffer> m_vSwapSegments;
		size_t m_NextSegment = 0;
		VkCommandBuffer m_RecordingSegment = VK_NULL_HANDLE;
		bool m_RecordingUpload = false;
		vulkan_memory::CBufferUploads m_BufferUploads;

		VkSemaphore m_PresentReady = VK_NULL_HANDLE;
		VkSemaphore m_BusyAcquire = VK_NULL_HANDLE;
		VkFence m_SubmitFence = VK_NULL_HANDLE;
		SPixelTransfer m_Pixel;
		VkFence m_UploadFence = VK_NULL_HANDLE;
		uint64_t m_InFlightFrame = 0;

		std::vector<SDelayedBufferCleanupItem> m_vDelayedBuffers;
		std::vector<CTexture> m_vDelayedTextures;

		VkCommandBuffer &Upload() { return m_aPrimary[0]; }
		VkCommandBuffer &Draw() { return m_aPrimary[1]; }
	};
	std::vector<SFrameResources> m_vFrames;
	SFrameResources &CurrentFrame() { return m_vFrames[m_CurImageIndex]; }
	std::vector<VkCommandBuffer> m_vHelperThreadDrawCommandBuffers;
	VkSemaphore m_AcquireImageSemaphore = VK_NULL_HANDLE;
	CQmVulkanSwapPassPlan m_SwapPassPlan;
	VkClearValue m_SwapPassClearColor{};

	uint64_t m_CurFrame = 0;
	uint64_t m_ProfileClientFrame = 0;
	qm_smoothness::SPresent *m_pProbe = nullptr;
	bool m_CaptureBackbufferProbeDone = false;

	std::vector<SBufferObjectFrame> m_vBufferObjects;

	std::vector<SBufferContainer> m_vBufferContainers;

	VkInstance m_VKInstance = VK_NULL_HANDLE;
	VkPhysicalDevice m_VKGPU;
	uint32_t m_VKGraphicsQueueIndex = std::numeric_limits<uint32_t>::max();
	VkDevice m_VKDevice = VK_NULL_HANDLE;
	VkQueue m_VKGraphicsQueue = VK_NULL_HANDLE;
	VkQueue m_VKPresentQueue = VK_NULL_HANDLE;
	// 工具没有窗口和呈现队列，用帧槽的 fence 保护自有图像。
	bool m_Headless = false;
	std::vector<SMemoryImageBlock<IMAGE_BUFFER_CACHE_ID>> m_vOffscreenMemory;
	VkSurfaceKHR m_VKPresentSurface = VK_NULL_HANDLE;
	SSwapImgViewportExtent m_VKSwapImgAndViewportExtent;

#ifdef VK_EXT_debug_utils
	VkDebugUtilsMessengerEXT m_DebugMessenger = VK_NULL_HANDLE;
#endif

#ifdef VK_EXT_device_fault
	// 可选的 VK_EXT_device_fault 支持：驱动暴露该扩展时启用，
	// 这样 VK_ERROR_DEVICE_LOST 之后可以打印详细的故障信息
	// （出错的 GPU 地址及访问类型、厂商故障码）。
	bool m_DeviceFaultAvailable = false;
	PFN_vkGetDeviceFaultInfoEXT m_pfnGetDeviceFaultInfoEXT = nullptr;
#endif

	VkDescriptorSetLayout m_StandardTexturedDescriptorSetLayout = VK_NULL_HANDLE;
	VkDescriptorSetLayout m_Standard3DTexturedDescriptorSetLayout = VK_NULL_HANDLE;

	VkDescriptorSetLayout m_TextDescriptorSetLayout = VK_NULL_HANDLE;

	VkDescriptorSetLayout m_SpriteMultiUniformDescriptorSetLayout = VK_NULL_HANDLE;
	VkDescriptorSetLayout m_QuadUniformDescriptorSetLayout = VK_NULL_HANDLE;

	SPipelineContainer m_StandardPipeline;
	SPipelineContainer m_SolidPipeline;
	SPipelineContainer m_SolidLinePipeline;
	bool m_SolidStream = false;
	SPipelineContainer m_StandardLinePipeline;
	SPipelineContainer m_Standard3DPipeline;
	SPipelineContainer m_TextPipeline;
	SPipelineContainer m_TextOutlinePipeline;
	SPipelineContainer m_TextStreamPipeline;
	SPipelineContainer m_TilePipeline;
	SPipelineContainer m_TileBorderPipeline;
	SPipelineContainer m_PrimExPipeline;
	SPipelineContainer m_PrimExRotationlessPipeline;
	SPipelineContainer m_SpriteMultiPipeline;
	SPipelineContainer m_SpriteMultiPushPipeline;
	SPipelineContainer m_SpriteMultiColoredPipeline;
	SPipelineContainer m_SpriteMultiColoredPushPipeline;
	SPipelineContainer m_SpriteLayersPipeline;
	SPipelineContainer m_MaterialGridPipeline;
	static constexpr unsigned MATERIAL_GRID_VECTORS = 512;
	bool m_MaterialGridEnabled = false;
	using TSpriteCommand = CCommandBuffer::SCommand_RenderQuadContainerEx;
	using TSpriteSets = std::array<VkDescriptorSet, 1 + TSpriteCommand::MAX_TEXTURES>;
	unsigned m_SpriteTextureSlots = 0;
	TSpriteSets m_MainSpriteSets{};
	SPipelineContainer m_QuadPipeline;
	SPipelineContainer m_QuadGroupedPipeline;

	// ==== QmVulkan 扩展（可关闭）：SDF / 解析环图 / GaussianBlur 自定义管线 ====
	// 关闭时不创建、不暴露能力；Core 原生管线保持独立可跑。
	SPipelineContainer m_MediaIslandSdfPipeline;
	SPipelineContainer m_RoundedRectSdfPipeline;
	// 圆角容器放图专用变体：片段着色器额外采样一张图片。
	SPipelineContainer m_RoundedRectSdfTexturePipeline;
	SPipelineContainer m_ProceduralRingPipeline;
	bool m_ProceduralRingPipelineValid = false;
	bool m_ProceduralRingPipelineRequired = false;
	SPipelineContainer m_ProceduralEntityBatchPipeline;
	bool m_ProceduralEntityBatchPipelineValid = false;
	bool m_ProceduralEntityBatchPipelineRequired = false;
	SPipelineContainer m_GaussianBlurPipeline;
	bool m_GaussianBlurPipelineValid = false;
	struct SMesh3DVk
	{
		SMemoryBlock<VERTEX_BUFFER_CACHE_ID> m_Mem;
		VkBuffer m_Buffer = VK_NULL_HANDLE;
		VkDeviceSize m_Offset = 0;
		uint32_t m_VertexCount = 0;
		bool m_Valid = false;
	};
	struct SUniformRender3DPush
	{
		float m_aModel[16];
		float m_PressScale;
		int32_t m_UseAtlas;
		int32_t m_Pad0;
		int32_t m_Pad1;
	};
	struct SUniformRender3DView
	{
		float m_aViewProj[16];
		float m_aCameraPosExposure[4];
		float m_aLightDirKeyBrightness[4];
		float m_aLightColorHoverKey[4];
		float m_aSkyColorSelectedKey[4];
		float m_aGroundColorPad[4];
		float m_aKeyPress[32][4];
		float m_aKeyColor[128][4];
	};
	// 3D 管线矩阵：[是否 MSAA][是否背面剔除][深度模式: 0=无深度RT, 1=深度RT关闭测试, 2=深度RT读写, 3=深度RT只读不写]
	std::array<std::array<std::array<SPipelineContainer, 4>, 2>, 2> m_aaaRender3DPipelines;
	bool m_Render3DPipelinesValid = false;
	bool m_In3DPass = false;
	SUniformRender3DView m_Active3DViewUniform{};
	SDescriptorBinding m_Active3DViewDescriptorSet{};
	CCommandBuffer::SState m_Active3DState{};
	float m_Active3DPressScale = 1.0f;
	int m_Active3DAtlasTexture = -1;
	std::vector<SMesh3DVk> m_vMeshes3D;
	CTexture m_Render3DFallbackTexture;
	bool m_QmMediaIslandSdfPipelineValid = false;
	bool m_QmRoundedRectSdfPipelineValid = false;
	bool m_QmRoundedRectSdfTexturePipelineValid = false;
	bool m_QmEnhancedSessionDisabled = false;
	qm_vulkan_ext::EDisableReason m_QmEnhancedDisableReason = qm_vulkan_ext::EDisableReason::NONE;
	qm_vulkan_ext::CDeferredDeviceLoss m_QmDeferredDeviceLoss;

	[[nodiscard]] qm_vulkan_ext::EEnhancedMode QmEnhancedMode() const;

	[[nodiscard]] bool QmEnhancedShouldLoad() const;

	void QmEnhancedMarkDisabled(const qm_vulkan_ext::EDisableReason Reason) noexcept;
	void ApplyDeferredQmDeviceLoss() noexcept;

	void SyncProceduralRingCapability();
	void SyncProceduralEntityBatchCapability();

	std::vector<VkCommandPool> m_vCommandPools;

	VkRenderPass m_VKRenderPass = VK_NULL_HANDLE;
	VkRenderPass m_VKRenderPassLoad = VK_NULL_HANDLE;
	VkRenderPass m_VKRenderPassDiscard = VK_NULL_HANDLE;
	VkRenderPass m_VKRenderPassLoadDiscard = VK_NULL_HANDLE;
	VkRenderPass m_VKRenderTargetRenderPass = VK_NULL_HANDLE;
	VkRenderPass m_VKRenderTargetMsaaRenderPass = VK_NULL_HANDLE;
	VkRenderPass m_VKRenderTargetDepthRenderPass = VK_NULL_HANDLE;
	VkRenderPass m_VKRenderTargetDepthMsaaRenderPass = VK_NULL_HANDLE;
	VkFormat m_VKDepthFormat = VK_FORMAT_UNDEFINED;

	VkSurfaceFormatKHR m_VKSurfFormat;

	SDeviceDescriptorPools m_StandardTextureDescrPool;
	SDeviceDescriptorPools m_TextTextureDescrPool;

	std::vector<SDeviceDescriptorPools> m_vUniformBufferDescrPools;

	VkSwapchainKHR m_VKSwapChain = VK_NULL_HANDLE;
	std::vector<VkImage> m_vSwapChainImages;
	uint32_t m_SwapChainImageCount = 0;
	PFN_vkCreateSwapchainKHR m_pfnCreateSwapchainKHR = nullptr;
	PFN_vkDestroySwapchainKHR m_pfnDestroySwapchainKHR = nullptr;
	PFN_vkGetSwapchainImagesKHR m_pfnGetSwapchainImagesKHR = nullptr;
	PFN_vkAcquireNextImageKHR m_pfnAcquireNextImageKHR = nullptr;
	PFN_vkQueuePresentKHR m_pfnQueuePresentKHR = nullptr;

	bool m_SwapRenderPassActive = false;
	bool m_RenderTargetActive = false;
	bool m_AcquireSemaphoreConsumed = false;
	int m_ActiveRenderTargetId = -1;
	// 渲染目标渲染通道进行中收到的销毁请求，延迟到 Cmd_RenderTarget_End 后统一处理（目标 id + 当时的 image 句柄，防止重建复用后误销毁）
	std::vector<std::pair<size_t, VkImage>> m_vPendingRenderTargetDestroy;
	bool m_SavedHasDynamicViewport = false;
	VkOffset2D m_SavedDynamicViewportOffset{};
	VkExtent2D m_SavedDynamicViewportSize{};

	std::vector<TFrameStream> m_vFrameStreams;
	std::vector<VkMappedMemoryRange> m_vStreamWrites;

	uint32_t m_CurImageIndex = 0;

	uint32_t m_CanvasWidth;
	uint32_t m_CanvasHeight;

	SDL_Window *m_pWindow;

	std::array<float, 4> m_aClearColor = {0, 0, 0, 0};

	struct SRenderCommandExecuteBuffer
	{
		VkBuffer m_Buffer = VK_NULL_HANDLE;
		size_t m_BufferOff = 0;
		VkDescriptorSet m_TextureDescriptor = VK_NULL_HANDLE;
		VkBuffer m_IndexBuffer = VK_NULL_HANDLE;
		size_t m_EstimatedRenderCallCount = 0;
		uint32_t m_ThreadIndex = 0;
		bool m_ClearColorInRenderThread = false;
		bool m_SkipRender = false;
		bool m_HasDynamicState = false;
		uint8_t m_InstanceCount = 1;
		uint32_t m_SpriteSetIndex = 0;
		VkViewport m_Viewport{};
		VkRect2D m_Scissor{};
	};

	// 主线程直接调用具体命令。只有交给录制线程的绘制才保留借用和录制入口。
	struct SQueuedDraw : SRenderCommandExecuteBuffer
	{
		const CCommandBuffer::SCommand *m_pCommand;
		bool (*m_pRecord)(CCommandProcessorFragment_Vulkan &, SQueuedDraw &);
	};

	struct alignas(64) SWorkerBatch
	{
		std::vector<SQueuedDraw> m_vDraws;
		std::vector<TSpriteSets> m_vSpriteSets;
		bool m_Started = false;
	};

	const CCommandBuffer::SCommand_RenderRoundedRectSdf *m_pRoundedRun = nullptr;
	uint8_t m_RoundedRunLength = 0;

	std::vector<SWorkerBatch> m_vWorkerBatches;
	size_t m_UsedWorkerCount = 0;

protected:
	/************************
	 * ERROR MANAGEMENT
	 ************************/
	std::mutex m_ErrWarnMutex;

	std::atomic<bool> m_HasError{false};
	bool m_CanAssert = false;
	VkResult m_LastPipelineCreateResult = VK_SUCCESS;

	/**
	 * After an error occurred, the rendering stop as soon as possible
	 * Always stop the current code execution after a call to this function (e.g. return false)
	 */
	void SetError(EGfxErrorType ErrType, const char *pErr, const char *pErrStrExtra = nullptr) noexcept
	{
		std::unique_lock<std::mutex> Lock(m_ErrWarnMutex);
		vulkan_diagnostics::PublishError(m_Error, m_Warning, m_HasError, m_CanAssert, ErrType, [&](bool FirstError) {
			SGfxErrorContainer::SError Err = {false, pErr};
			if(std::find(m_Error.m_vErrors.begin(), m_Error.m_vErrors.end(), Err) == m_Error.m_vErrors.end())
				m_Error.m_vErrors.emplace_back(Err);
			if(pErrStrExtra != nullptr)
			{
				SGfxErrorContainer::SError ErrExtra = {false, pErrStrExtra};
				if(std::find(m_Error.m_vErrors.begin(), m_Error.m_vErrors.end(), ErrExtra) == m_Error.m_vErrors.end())
					m_Error.m_vErrors.emplace_back(ErrExtra);
			}
			if(m_CanAssert)
			{
				if(pErrStrExtra != nullptr)
					log_error("gfx/vulkan", "%s: %s", pErr, pErrStrExtra);
				else
					log_error("gfx/vulkan", "%s", pErr);
				if(FirstError)
				{
					char aContext[192];
					str_format(aContext, sizeof(aContext), "Vulkan frame context: image=%u/%u recording_lanes=%zu", m_CurImageIndex, m_SwapChainImageCount, m_ThreadCount);
					m_Error.m_vErrors.emplace_back(SGfxErrorContainer::SError{false, aContext});
				}
			}
			else
			{
				// 初始化失败仍作为警告交给后端回退，当前诊断锁下直接收集文本。
				log_warn("gfx/vulkan", "%s", pErr);
				if(std::find(m_Warning.m_vWarnings.begin(), m_Warning.m_vWarnings.end(), pErr) == m_Warning.m_vWarnings.end())
					m_Warning.m_vWarnings.emplace_back(pErr);
			}
		});
	}

	void SetWarningPreMsg(const char *pWarningPre) noexcept
	{
		std::unique_lock<std::mutex> Lock(m_ErrWarnMutex);
		try
		{
			if(std::find(m_Warning.m_vWarnings.begin(), m_Warning.m_vWarnings.end(), pWarningPre) == m_Warning.m_vWarnings.end())
				m_Warning.m_vWarnings.emplace(m_Warning.m_vWarnings.begin(), pWarningPre);
		}
		catch(...)
		{
			// 前缀分配失败不影响已经发布的初始化警告。
		}
	}

	void SetWarning(EGfxWarningType WarningType, const char *pWarning) noexcept
	{
		std::unique_lock<std::mutex> Lock(m_ErrWarnMutex);
		vulkan_diagnostics::PublishWarning(m_Warning, WarningType, [&] {
			log_warn("gfx/vulkan", "%s", pWarning);
			if(std::find(m_Warning.m_vWarnings.begin(), m_Warning.m_vWarnings.end(), pWarning) == m_Warning.m_vWarnings.end())
				m_Warning.m_vWarnings.emplace_back(pWarning);
		});
	}

	void ResetInitializationDiagnostics()
	{
		std::unique_lock<std::mutex> Lock(m_ErrWarnMutex);
		m_Error = {};
		m_Warning = {};
		m_HasError = false;
	}

#ifdef VK_EXT_device_fault
	static const char *DeviceFaultAddressTypeName(VkDeviceFaultAddressTypeEXT Type)
	{
		switch(Type)
		{
		case VK_DEVICE_FAULT_ADDRESS_TYPE_NONE_EXT: return "none";
		case VK_DEVICE_FAULT_ADDRESS_TYPE_READ_INVALID_EXT: return "read_invalid";
		case VK_DEVICE_FAULT_ADDRESS_TYPE_WRITE_INVALID_EXT: return "write_invalid";
		case VK_DEVICE_FAULT_ADDRESS_TYPE_EXECUTE_INVALID_EXT: return "execute_invalid";
		case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_UNKNOWN_EXT: return "instruction_pointer_unknown";
		case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_INVALID_EXT: return "instruction_pointer_invalid";
		case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_FAULT_EXT: return "instruction_pointer_fault";
		default: return "unknown";
		}
	}

	// 查询并记录 VK_EXT_device_fault 信息。可以无条件调用：
	// 设备创建时没有启用该扩展时它什么都不做。
	void LogDeviceFaultInfo()
	{
		if(!m_DeviceFaultAvailable || m_pfnGetDeviceFaultInfoEXT == nullptr)
			return;

		VkDeviceFaultCountsEXT FaultCounts = {};
		FaultCounts.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT;
		if(m_pfnGetDeviceFaultInfoEXT(m_VKDevice, &FaultCounts, nullptr) != VK_SUCCESS)
			return;

		std::vector<VkDeviceFaultAddressInfoEXT> vAddressInfos(FaultCounts.addressInfoCount);
		std::vector<VkDeviceFaultVendorInfoEXT> vVendorInfos(FaultCounts.vendorInfoCount);

		VkDeviceFaultInfoEXT FaultInfo = {};
		FaultInfo.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT;
		FaultInfo.pAddressInfos = vAddressInfos.data();
		FaultInfo.pVendorInfos = vVendorInfos.data();
		// 这里不索取（可能很大的）厂商二进制崩溃转储，
		// pVendorBinaryData 保持为空，因此传给驱动的尺寸必须为 0。
		FaultCounts.vendorBinarySize = 0;
		if(m_pfnGetDeviceFaultInfoEXT(m_VKDevice, &FaultCounts, &FaultInfo) != VK_SUCCESS)
			return;

		log_error("gfx/vulkan", "Device fault info (VK_EXT_device_fault): %s", FaultInfo.description);
		for(uint32_t i = 0; i < FaultCounts.addressInfoCount; ++i)
		{
			const VkDeviceFaultAddressInfoEXT &Info = vAddressInfos[i];
			log_error("gfx/vulkan", "  address fault: type=%s reportedAddress=0x%" PRIx64 " precision=0x%" PRIx64,
				DeviceFaultAddressTypeName(Info.addressType), (uint64_t)Info.reportedAddress, (uint64_t)Info.addressPrecision);
		}
		for(uint32_t i = 0; i < FaultCounts.vendorInfoCount; ++i)
		{
			const VkDeviceFaultVendorInfoEXT &Info = vVendorInfos[i];
			log_error("gfx/vulkan", "  vendor fault: %s code=0x%" PRIx64 " data=0x%" PRIx64,
				Info.description, (uint64_t)Info.vendorFaultCode, (uint64_t)Info.vendorFaultData);
		}
	}
#endif

	const char *CheckVulkanCriticalError(VkResult CallResult) noexcept
	{
		return vulkan_diagnostics::DescribeResult(CallResult, IsVerbose(), m_RecreateSwapChain, [this](const char *pWarning) { SetWarning(EGfxWarningType::GFX_WARNING_MISSING_EXTENSION, pWarning); }, [this] {
#ifdef VK_EXT_device_fault
			LogDeviceFaultInfo();
#else
			log_error("gfx/vulkan", "无法获取详细故障信息：编译时缺少 VK_EXT_device_fault 支持（Vulkan 头文件过旧）。");
#endif
		});
	}

	[[nodiscard]] bool CheckVulkanResult(VkResult Result, EGfxErrorType ErrorType, const char *pOperation)
	{
		if(Result == VK_SUCCESS)
			return true;
		const char *pDetail = CheckVulkanCriticalError(Result);
		char aResult[64];
		str_format(aResult, sizeof(aResult), "VkResult %d", (int)Result);
		SetError(ErrorType, pOperation, pDetail != nullptr ? pDetail : aResult);
		return false;
	}

	bool HasSwapChainResources() const
	{
		return m_SwapchainCreated || !m_vOffscreenMemory.empty() || m_VKSwapChain != VK_NULL_HANDLE || m_VKRenderPass != VK_NULL_HANDLE;
	}

	void CleanupVulkanResources()
	{
		if(m_VKDevice == VK_NULL_HANDLE)
			return;

		DestroyIndexBuffer(m_IndexBuffer, m_IndexBufferMemory);
		DestroyIndexBuffer(m_RenderIndexBuffer, m_RenderIndexBufferMemory);
		m_RenderIndexCount = 0;
		if(m_VulkanInitializationComplete)
			CleanupVulkan<true>();
		else
		{
			DestroySyncObjects();
			DestroyFrameTimestampQueries();
			if(HasSwapChainResources())
				CleanupVulkanSwapChain(true, true);
			m_TargetReadback.Reset();
			DestroyReadbackBuffer(m_TargetTransfer, m_CurImageIndex);
			m_vFrameStreams.clear();
			DestroyTextureSamplers();
			DestroyDescriptorPools();
			DestroyCommandPool();
			m_vHelperThreadDrawCommandBuffers.clear();
			m_vFrames.clear();
			DestroyUniformDescriptorSetLayouts();
			DestroyTextDescriptorSetLayout();
			DestroyDescriptorSetLayouts();
		}
		SyncProceduralRingCapability();
		m_pBackendCapabilities = nullptr;
		m_FramePrepared = false;
	}

	void ErroneousCleanup() override
	{
		m_HasError.store(true, std::memory_order_release);
		m_RenderWorkers.Stop();
		CleanupVulkanSDL();
	}

	/************************
	 * COMMAND CALLBACKS
	 ************************/

	int InitQmPipelines();
	void CleanupQmPipelines();
	void CleanupQmRenderTargets();
	[[nodiscard]] bool CreateRender3DGraphicsPipelines();
	[[nodiscard]] bool EnsureRender3DFallbackTexture();
	[[nodiscard]] bool Cmd_CreateMesh3D(const CCommandBuffer::SCommand_CreateMesh3D *pCommand);
	[[nodiscard]] bool Cmd_DeleteMesh3D(const CCommandBuffer::SCommand_DeleteMesh3D *pCommand);
	[[nodiscard]] bool Cmd_Begin3D(const CCommandBuffer::SCommand_Begin3D *pCommand);
	[[nodiscard]] bool Cmd_DrawMesh3D(const CCommandBuffer::SCommand_DrawMesh3D *pCommand);
	[[nodiscard]] bool Cmd_End3D(const CCommandBuffer::SCommand_End3D *pCommand);

	/*****************************
	 * VIDEO AND SCREENSHOT HELPER
	 ******************************/

	void DestroyPresentedSnapshot()
	{
		if(m_PresentedSnapshotImage != VK_NULL_HANDLE)
		{
			vkDestroyImage(m_VKDevice, m_PresentedSnapshotImage, nullptr);
			FreeImageMemBlock(m_PresentedSnapshotMemory);
		}
		m_PresentedSnapshotImage = VK_NULL_HANDLE;
		m_PresentedSnapshotMemory = {};
		m_PresentedSnapshotExtent = {};
		m_PresentedSnapshotFormat = VK_FORMAT_UNDEFINED;
		m_PresentedSnapshotInitialized = false;
		m_PresentedSnapshotValid = false;
	}

	void DestroyReadbackBuffer(SReadbackBuffer &Buffer, size_t Image)
	{
		if(Buffer.m_pMapped)
			vkUnmapMemory(m_VKDevice, Buffer.m_Memory.m_Mem);
		if(Buffer.m_Buffer != VK_NULL_HANDLE)
			CleanBufferPair(Image, Buffer.m_Buffer, Buffer.m_Memory);
		Buffer = {};
	}

	[[nodiscard]] bool ReserveReadbackBuffer(SReadbackBuffer &Buffer, size_t Bytes)
	{
		if(Buffer.m_Capacity >= Bytes)
			return true;
		DestroyReadbackBuffer(Buffer, m_CurImageIndex);
		if(!CreateBuffer(Bytes, MEMORY_BLOCK_USAGE_STAGING, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
			   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, Buffer.m_Buffer, Buffer.m_Memory))
			return false;
		void *pMapped = nullptr;
		if(!CheckVulkanResult(vkMapMemory(m_VKDevice, Buffer.m_Memory.m_Mem, 0, VK_WHOLE_SIZE, 0, &pMapped), GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Mapping readback buffer failed."))
		{
			DestroyReadbackBuffer(Buffer, m_CurImageIndex);
			return false;
		}
		Buffer.m_pMapped = static_cast<const uint8_t *>(pMapped);
		Buffer.m_Capacity = Bytes;
		return true;
	}

	static VkBufferMemoryBarrier HostReadBarrier(VkBuffer Buffer, VkDeviceSize Bytes)
	{
		VkBufferMemoryBarrier Host{};
		Host.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
		Host.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		Host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		Host.buffer = Buffer;
		Host.size = Bytes;
		Host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		Host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
		return Host;
	}

	[[nodiscard]] bool PublishTargetReadback(size_t Image)
	{
		return m_TargetReadback.Complete(Image, m_TargetTransfer.m_pMapped, m_TargetTransfer.m_Capacity, [this] {
			return CheckVulkanResult(InvalidateReadbackMemory(m_TargetTransfer.m_Memory), GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Invalidating render target readback failed.");
		});
	}

	[[nodiscard]] bool FlushTargetReadback()
	{
		if(!m_TargetReadback.Pending())
			return true;
		if(m_TargetReadback.Recording())
		{
			// 同步调用方可能在下一次交换前就需要结果。正常异步路径不在这里切断绘制。
			if(m_RenderingPaused || m_RenderTargetActive || !m_SwapRenderPassActive)
			{
				// 在另一离屏通道内不能结束交换链。只报告此笔失败，不中断当前通道或释放在用缓冲。
				m_TargetReadback.Cancel();
				return true;
			}
			if(SubmitCurrentCommandsAndRestartSwapPass())
				return true;
			m_TargetReadback.Cancel();
			return false;
		}
		const size_t Image = *m_TargetReadback.SubmittedImage();
		if(!CheckVulkanResult(WaitForFences(1, &m_vFrames[Image].m_SubmitFence, VK_TRUE, std::numeric_limits<uint64_t>::max()),
			   GFX_ERROR_TYPE_RENDER_SUBMIT_FAILED, "Waiting for render target readback failed."))
		{
			m_TargetReadback.Cancel();
			return false;
		}
		return PublishTargetReadback(Image);
	}

	[[nodiscard]] bool RecordPixelReadback(VkCommandBuffer CommandBuffer, ivec2 Position)
	{
		auto &Pixel = CurrentFrame().m_Pixel;
		dbg_assert(!Pixel.m_Request, "Readback slot still in flight");
		Pixel.m_Bgra = m_VKSurfFormat.format == VK_FORMAT_B8G8R8A8_UNORM;
		if(!ReserveReadbackBuffer(Pixel, 4))
			return false;

		// 录像副本已经可读。普通取色直接从本帧已解析的交换链图像复制一个像素。
		const VkImage Source = m_PresentedSnapshotValid ? m_PresentedSnapshotImage : m_vSwapChainImages[m_CurImageIndex];
		const VkImageLayout FinalLayout = QmVulkanSwapFinalLayout(m_Headless);
		auto Barrier = QmVulkanResolvedSwapCaptureBarrier(Source, FinalLayout);
		if(!m_PresentedSnapshotValid)
		{
			RecordBarrier(0, 0, 1);
			vkCmdPipelineBarrier(CommandBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
				0, 0, nullptr, 0, nullptr, 1, &Barrier);
		}
		VkBufferImageCopy Region{};
		Region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
		Region.imageOffset = {Position.x, Position.y, 0};
		Region.imageExtent = {1, 1, 1};
		vkCmdCopyImageToBuffer(CommandBuffer, Source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, Pixel.m_Buffer, 1, &Region);

		const auto Host = HostReadBarrier(Pixel.m_Buffer, 4);
		const bool Restore = !m_PresentedSnapshotValid && FinalLayout != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
		Barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
		Barrier.newLayout = FinalLayout;
		Barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		Barrier.dstAccessMask = 0;
		RecordBarrier(0, 1, Restore ? 1 : 0);
		vkCmdPipelineBarrier(CommandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
			0, 0, nullptr, 1, &Host, Restore ? 1 : 0, Restore ? &Barrier : nullptr);
		m_FrameProfileStats.m_ReadbackRequests++;
		m_FrameProfileStats.m_ReadbackBytes += 4;
		return true;
	}

	[[nodiscard]] bool PublishFramePixel(SPixelTransfer &Pixel)
	{
		if(!Pixel.m_Request)
			return true;
		if(!CheckVulkanResult(InvalidateReadbackMemory(Pixel.m_Memory), GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Invalidating frame pixel failed."))
			return false;
		Pixel.m_Request.Publish(Pixel.m_pMapped[Pixel.m_Bgra ? 2 : 0], Pixel.m_pMapped[1], Pixel.m_pMapped[Pixel.m_Bgra ? 0 : 2]);
		Pixel.m_Request = {};
		return true;
	}

	[[nodiscard]] bool FinishPixelReadback(ColorRGBA &Color)
	{
		auto &Pixel = CurrentFrame().m_Pixel;
		// 调用方在本帧结束就需要结果。等原绘制栅栏，不额外提交命令，也不改成取上一帧的颜色。
		if(!CheckVulkanResult(WaitForFences(1, &CurrentFrame().m_SubmitFence, VK_TRUE, std::numeric_limits<uint64_t>::max()), GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Waiting for pixel readback failed.") ||
			!CheckVulkanResult(InvalidateReadbackMemory(Pixel.m_Memory), GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Invalidating pixel readback failed."))
			return false;
		const bool Bgra = Pixel.m_Bgra;
		Color = ColorRGBA(Pixel.m_pMapped[Bgra ? 2 : 0] / 255.0f, Pixel.m_pMapped[1] / 255.0f, Pixel.m_pMapped[Bgra ? 0 : 2] / 255.0f, 1.0f);
		return true;
	}

	[[nodiscard]] bool RecordPresentedSnapshot(VkCommandBuffer CommandBuffer)
	{
		const VkExtent2D Extent = m_VKSwapImgAndViewportExtent.m_SwapImageViewport;
		if(m_PresentedSnapshotImage == VK_NULL_HANDLE || m_PresentedSnapshotExtent.width != Extent.width || m_PresentedSnapshotExtent.height != Extent.height || m_PresentedSnapshotFormat != m_VKSurfFormat.format)
		{
			// 尺寸变化时先等旧副本的 GPU 使用结束；不等待当前尚未提交的录制帧。
			if(!CheckVulkanResult(DeviceWaitIdle(), GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Waiting for snapshot resize failed."))
				return false;
			DestroyPresentedSnapshot();
			if(!CreateImage(Extent.width, Extent.height, 1, 1, m_VKSurfFormat.format, VK_IMAGE_TILING_OPTIMAL,
				   m_PresentedSnapshotImage, m_PresentedSnapshotMemory, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_SAMPLE_COUNT_1_BIT))
			{
				if(!m_HasError)
					SetError(GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Creating presented snapshot failed.");
				return false;
			}
			m_PresentedSnapshotExtent = Extent;
			m_PresentedSnapshotFormat = m_VKSurfFormat.format;
		}
		RecordQmVulkanSnapshotCopy(m_vSwapChainImages[m_CurImageIndex], QmVulkanSwapFinalLayout(m_Headless), m_PresentedSnapshotImage, Extent, m_PresentedSnapshotInitialized, [this, CommandBuffer](VkPipelineStageFlags SourceStage, VkPipelineStageFlags DestinationStage, const VkImageMemoryBarrier &Barrier) {
				RecordBarrier(0, 0, 1);
				vkCmdPipelineBarrier(CommandBuffer, SourceStage, DestinationStage, 0, 0, nullptr, 0, nullptr, 1, &Barrier); }, [CommandBuffer](VkImage Source, VkImage Destination, const VkImageCopy &Region) { vkCmdCopyImage(CommandBuffer, Source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, Destination, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &Region); });
		m_PresentedSnapshotInitialized = true;
		m_PresentedSnapshotValid = true;
		return true;
	}

	[[nodiscard]] bool BeginReadbackCommandBuffer()
	{
		// 已呈现画面的截图使用独立命令缓冲，避免重置在途帧的上传和绘制命令。
		if(m_ReadbackCommandBuffer == VK_NULL_HANDLE)
		{
			VkCommandBufferAllocateInfo Info{};
			Info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
			Info.commandPool = m_vCommandPools[0];
			Info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
			Info.commandBufferCount = 1;
			if(!CheckVulkanResult(vkAllocateCommandBuffers(m_VKDevice, &Info, &m_ReadbackCommandBuffer), GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Allocating readback command buffer failed."))
				return false;
		}
		if(!CheckVulkanResult(vkResetCommandBuffer(m_ReadbackCommandBuffer, 0), GFX_ERROR_TYPE_RENDER_RECORDING, "Resetting readback command buffer failed."))
			return false;
		VkCommandBufferBeginInfo Info{};
		Info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		Info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		return CheckVulkanResult(vkBeginCommandBuffer(m_ReadbackCommandBuffer, &Info), GFX_ERROR_TYPE_RENDER_RECORDING, "Beginning readback command buffer failed.");
	}

	[[nodiscard]] bool PreparePresentedImageDataImage(uint8_t *&pResImageData, uint32_t Width, uint32_t Height, bool NeedsFence)
	{
		bool NeedsNewImg = Width != m_GetPresentedImgDataHelperWidth || Height != m_GetPresentedImgDataHelperHeight;
		if(m_GetPresentedImgDataHelperImage == VK_NULL_HANDLE || NeedsNewImg)
		{
			if(m_GetPresentedImgDataHelperImage != VK_NULL_HANDLE)
			{
				DeletePresentedImageDataImage();
			}
			m_GetPresentedImgDataHelperWidth = Width;
			m_GetPresentedImgDataHelperHeight = Height;

			VkImageCreateInfo ImageInfo{};
			ImageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
			ImageInfo.imageType = VK_IMAGE_TYPE_2D;
			ImageInfo.extent.width = Width;
			ImageInfo.extent.height = Height;
			ImageInfo.extent.depth = 1;
			ImageInfo.mipLevels = 1;
			ImageInfo.arrayLayers = 1;
			ImageInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
			ImageInfo.tiling = VK_IMAGE_TILING_LINEAR;
			ImageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			ImageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
			ImageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
			ImageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

			if(!CheckVulkanResult(vkCreateImage(m_VKDevice, &ImageInfo, nullptr, &m_GetPresentedImgDataHelperImage), GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Creating readback image failed."))
				return false;
			// Create memory to back up the image
			VkMemoryRequirements MemRequirements;
			vkGetImageMemoryRequirements(m_VKDevice, m_GetPresentedImgDataHelperImage, &MemRequirements);
			const auto MemoryType = FindMemoryType(MemRequirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
			if(!MemoryType)
			{
				DeletePresentedImageDataImage();
				return false;
			}

			VkMemoryAllocateInfo MemAllocInfo{};
			MemAllocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
			MemAllocInfo.allocationSize = MemRequirements.size;
			MemAllocInfo.memoryTypeIndex = MemoryType->m_Index;

			m_GetPresentedImgDataHelperMem.m_Properties = MemoryType->m_Properties;
			if(!CheckVulkanResult(vkAllocateMemory(m_VKDevice, &MemAllocInfo, nullptr, &m_GetPresentedImgDataHelperMem.m_Mem), GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Allocating readback memory failed.") ||
				!CheckVulkanResult(vkBindImageMemory(m_VKDevice, m_GetPresentedImgDataHelperImage, m_GetPresentedImgDataHelperMem.m_Mem, 0), GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Binding readback memory failed."))
			{
				DeletePresentedImageDataImage();
				return false;
			}

			VkImageSubresource SubResource{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0};
			VkSubresourceLayout SubResourceLayout;
			vkGetImageSubresourceLayout(m_VKDevice, m_GetPresentedImgDataHelperImage, &SubResource, &SubResourceLayout);

			readback_image::SRgbaLayout Layout;
			if(SubResourceLayout.offset > MemRequirements.size || SubResourceLayout.size > MemRequirements.size - SubResourceLayout.offset ||
				!readback_image::GetRgbaLayout(Width, Height, SubResourceLayout.rowPitch, SubResourceLayout.size, Layout) ||
				SubResourceLayout.offset > static_cast<uint64_t>(std::numeric_limits<ptrdiff_t>::max()) - Layout.m_SourceBytes)
			{
				DeletePresentedImageDataImage();
				return false;
			}

			if(!CheckVulkanResult(vkMapMemory(m_VKDevice, m_GetPresentedImgDataHelperMem.m_Mem, 0, VK_WHOLE_SIZE, 0, (void **)&m_pGetPresentedImgDataHelperMappedMemory), GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Mapping readback memory failed."))
			{
				DeletePresentedImageDataImage();
				return false;
			}
			m_GetPresentedImgDataHelperMappedLayoutOffset = SubResourceLayout.offset;
			m_GetPresentedImgDataHelperMappedLayoutPitch = SubResourceLayout.rowPitch;
			m_GetPresentedImgDataHelperMappedLayoutSize = SubResourceLayout.size;
			m_pGetPresentedImgDataHelperMappedMemory += m_GetPresentedImgDataHelperMappedLayoutOffset;
		}
		if(NeedsFence && m_GetPresentedImgDataHelperFence == VK_NULL_HANDLE)
		{
			VkFenceCreateInfo FenceInfo{};
			FenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
			FenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
			if(!CheckVulkanResult(vkCreateFence(m_VKDevice, &FenceInfo, nullptr, &m_GetPresentedImgDataHelperFence), GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Creating readback fence failed."))
			{
				DeletePresentedImageDataImage();
				return false;
			}
		}
		pResImageData = m_pGetPresentedImgDataHelperMappedMemory;
		return true;
	}

	void DeletePresentedImageDataImage()
	{
		if(m_GetPresentedImgDataHelperImage != VK_NULL_HANDLE)
		{
			vkDestroyFence(m_VKDevice, m_GetPresentedImgDataHelperFence, nullptr);

			m_GetPresentedImgDataHelperFence = VK_NULL_HANDLE;

			vkDestroyImage(m_VKDevice, m_GetPresentedImgDataHelperImage, nullptr);
			if(m_pGetPresentedImgDataHelperMappedMemory != nullptr)
				vkUnmapMemory(m_VKDevice, m_GetPresentedImgDataHelperMem.m_Mem);
			if(m_GetPresentedImgDataHelperMem.m_Mem != VK_NULL_HANDLE)
				vkFreeMemory(m_VKDevice, m_GetPresentedImgDataHelperMem.m_Mem, nullptr);

			m_GetPresentedImgDataHelperImage = VK_NULL_HANDLE;
			m_GetPresentedImgDataHelperMem = {};
			m_pGetPresentedImgDataHelperMappedMemory = nullptr;
			m_GetPresentedImgDataHelperMappedLayoutOffset = 0;
			m_GetPresentedImgDataHelperMappedLayoutPitch = 0;
			m_GetPresentedImgDataHelperMappedLayoutSize = 0;

			m_GetPresentedImgDataHelperWidth = 0;
			m_GetPresentedImgDataHelperHeight = 0;
		}
	}

	[[nodiscard]] bool GetPresentedImageDataImpl(uint32_t &Width, uint32_t &Height, CImageInfo::EImageFormat &Format, std::vector<uint8_t> &vDstData, bool ResetAlpha, std::optional<ivec2> PixelOffset)
	{
		bool IsB8G8R8A8 = m_VKSurfFormat.format == VK_FORMAT_B8G8R8A8_UNORM;
		bool UsesRGBALikeFormat = m_VKSurfFormat.format == VK_FORMAT_R8G8B8A8_UNORM || IsB8G8R8A8;
		if(UsesRGBALikeFormat && m_PresentedSnapshotValid && m_PresentedSnapshotImage != VK_NULL_HANDLE)
		{
			auto Viewport = m_VKSwapImgAndViewportExtent.GetPresentedImageViewport();
			VkOffset3D SrcOffset;
			if(PixelOffset.has_value())
			{
				// 窗口尺寸可能已改变，取色坐标仍需落在实际提交的图像内。
				if(!vulkan_swapchain::ContainsPixel(m_PresentedSnapshotExtent, {PixelOffset->x, PixelOffset->y}))
					return false;
				SrcOffset.x = PixelOffset->x;
				SrcOffset.y = PixelOffset->y;
				Width = 1;
				Height = 1;
			}
			else
			{
				SrcOffset.x = 0;
				SrcOffset.y = 0;
				Width = Viewport.width;
				Height = Viewport.height;
			}
			SrcOffset.z = 0;
			Format = CImageInfo::FORMAT_RGBA;

			readback_image::SRgbaLayout PackedLayout;
			if(!readback_image::GetRgbaLayout(Width, Height, static_cast<uint64_t>(Width) * 4, std::numeric_limits<uint64_t>::max(), PackedLayout))
				return false;

			if(!BeginReadbackCommandBuffer())
				return false;
			VkCommandBuffer &CommandBuffer = m_ReadbackCommandBuffer;
			uint8_t *pResImageData;
			if(!PreparePresentedImageDataImage(pResImageData, Width, Height, true))
				return false;

			const VkImage SnapshotImage = m_PresentedSnapshotImage;

			if(!ImageBarrier(CommandBuffer, m_GetPresentedImgDataHelperImage, 0, 1, 0, 1, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL))
				return false;

			// If source and destination support blit we'll blit as this also does automatic format conversion (e.g. from BGR to RGB)
			if(m_OptimalSwapChainImageBlitting && m_LinearRGBAImageBlitting)
			{
				VkOffset3D BlitSize;
				BlitSize.x = Width;
				BlitSize.y = Height;
				BlitSize.z = 1;

				VkImageBlit ImageBlitRegion{};
				ImageBlitRegion.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
				ImageBlitRegion.srcSubresource.layerCount = 1;
				ImageBlitRegion.srcOffsets[0] = SrcOffset;
				ImageBlitRegion.srcOffsets[1] = {SrcOffset.x + BlitSize.x, SrcOffset.y + BlitSize.y, SrcOffset.z + BlitSize.z};
				ImageBlitRegion.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
				ImageBlitRegion.dstSubresource.layerCount = 1;
				ImageBlitRegion.dstOffsets[1] = BlitSize;

				// Issue the blit command
				vkCmdBlitImage(CommandBuffer, SnapshotImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
					m_GetPresentedImgDataHelperImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
					1, &ImageBlitRegion, VK_FILTER_NEAREST);

				// transformed to RGBA
				IsB8G8R8A8 = false;
			}
			else
			{
				// Otherwise use image copy (requires us to manually flip components)
				VkImageCopy ImageCopyRegion{};
				ImageCopyRegion.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
				ImageCopyRegion.srcSubresource.layerCount = 1;
				ImageCopyRegion.srcOffset = SrcOffset;
				ImageCopyRegion.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
				ImageCopyRegion.dstSubresource.layerCount = 1;
				ImageCopyRegion.extent.width = Width;
				ImageCopyRegion.extent.height = Height;
				ImageCopyRegion.extent.depth = 1;

				// Issue the copy command
				vkCmdCopyImage(CommandBuffer, SnapshotImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
					m_GetPresentedImgDataHelperImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
					1, &ImageCopyRegion);
			}

			if(!ImageBarrier(CommandBuffer, m_GetPresentedImgDataHelperImage, 0, 1, 0, 1, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL))
				return false;

			VkResult EndCommandBufferResult = vkEndCommandBuffer(CommandBuffer);
			if(EndCommandBufferResult != VK_SUCCESS)
			{
				const char *pErr = CheckVulkanCriticalError(EndCommandBufferResult);
				if(pErr != nullptr)
					SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Ending presented image data command buffer failed: %s.", pErr);
				else
					SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Ending presented image data command buffer failed.");
				return false;
			}

			VkSubmitInfo SubmitInfo{};
			SubmitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
			SubmitInfo.commandBufferCount = 1;
			SubmitInfo.pCommandBuffers = &CommandBuffer;

			VkResult ResetFenceResult = vkResetFences(m_VKDevice, 1, &m_GetPresentedImgDataHelperFence);
			if(ResetFenceResult != VK_SUCCESS)
			{
				const char *pErr = CheckVulkanCriticalError(ResetFenceResult);
				if(pErr != nullptr)
					SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Resetting presented image data fence failed: %s.", pErr);
				else
					SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Resetting presented image data fence failed.");
				return false;
			}

			VkResult QueueSubmitResult = QueueSubmit(m_VKGraphicsQueue, 1, &SubmitInfo, m_GetPresentedImgDataHelperFence);
			if(QueueSubmitResult != VK_SUCCESS)
			{
				const char *pErr = CheckVulkanCriticalError(QueueSubmitResult);
				if(pErr != nullptr)
					SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_SUBMIT_FAILED, "Submitting presented image data command buffer failed: %s.", pErr);
				else
					SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_SUBMIT_FAILED, "Submitting presented image data command buffer failed.");
				return false;
			}
			VkResult WaitForFencesResult = WaitForFences(1, &m_GetPresentedImgDataHelperFence, VK_TRUE, std::numeric_limits<uint64_t>::max());
			if(WaitForFencesResult != VK_SUCCESS)
			{
				const char *pErr = CheckVulkanCriticalError(WaitForFencesResult);
				if(pErr != nullptr)
					SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Waiting for presented image data fence failed: %s.", pErr);
				else
					SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Waiting for presented image data fence failed.");
				return false;
			}

			const VkResult InvalidateResult = InvalidateReadbackMemory(m_GetPresentedImgDataHelperMem);
			if(InvalidateResult != VK_SUCCESS)
			{
				const char *pErr = CheckVulkanCriticalError(InvalidateResult);
				if(pErr != nullptr)
					SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Invalidating presented image data failed: %s.", pErr);
				else
					SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Invalidating presented image data failed.");
				return false;
			}

			m_FrameProfileStats.m_ReadbackRequests++;
			m_FrameProfileStats.m_ReadbackBytes += static_cast<uint64_t>(Height) * m_GetPresentedImgDataHelperMappedLayoutPitch;
			return readback_image::PackRgba(vDstData, pResImageData, Width, Height,
				m_GetPresentedImgDataHelperMappedLayoutPitch, m_GetPresentedImgDataHelperMappedLayoutSize, IsB8G8R8A8, ResetAlpha);
		}
		else
		{
			if(!UsesRGBALikeFormat)
			{
				dbg_msg("vulkan", "swap chain image was not in a RGBA like format.");
			}
			else
			{
				dbg_msg("vulkan", "swap chain image was not ready to be copied.");
			}
			return false;
		}
	}

	[[nodiscard]] bool GetPresentedImageData(uint32_t &Width, uint32_t &Height, CImageInfo::EImageFormat &Format, std::vector<uint8_t> &vDstData) override
	{
		return GetPresentedImageDataImpl(Width, Height, Format, vDstData, false, {});
	}

	/************************
	 * MEMORY MANAGEMENT
	 ************************/

	[[nodiscard]] bool AllocateVulkanMemory(const VkMemoryAllocateInfo *pAllocateInfo, VkDeviceMemory *pMemory)
	{
		VkResult Res = vkAllocateMemory(m_VKDevice, pAllocateInfo, nullptr, pMemory);
		if(Res != VK_SUCCESS)
		{
			dbg_msg("vulkan", "vulkan memory allocation failed, trying to recover.");
			// 当前录制帧的延迟资源仍可能被未提交命令引用，恢复时不能推进帧或清理它。
			// 多线程录制期间共享缓存仍在使用，只允许单线程主渲染路径尝试回收。
			bool RecoveryWaitFailed = false;
			Res = RetryQmVulkanAllocation(Res, !s_ThreadIsRenderWorker && m_ThreadCount == 1, [&] {
					const VkResult Result = DeviceWaitIdle();
					RecoveryWaitFailed = Result != VK_SUCCESS;
					return Result; }, [this] {
					ReclaimQmVulkanCompletedFrames(m_vFrames.size(), m_CurImageIndex,
						[this](size_t ImageIndex) {
							ClearFrameData(ImageIndex);
							RecycleFrameStreams(ImageIndex);
						});
					for(auto &Stream : m_vFrameStreams)
						Stream.Trim(std::numeric_limits<uint64_t>::max(), std::numeric_limits<size_t>::max());
					ShrinkUnusedCaches(); }, [&] { return vkAllocateMemory(m_VKDevice, pAllocateInfo, nullptr, pMemory); });
			if(Res != VK_SUCCESS)
			{
				if(Res == VK_ERROR_DEVICE_LOST)
					m_QmDeferredDeviceLoss.Report();
				(void)CheckVulkanResult(Res, GFX_ERROR_TYPE_OUT_OF_MEMORY_BUFFER, RecoveryWaitFailed ? "Waiting for device idle during memory recovery failed." : "vkAllocateMemory failed.");
				char aAllocation[192];
				str_format(aAllocation, sizeof(aAllocation), "vkAllocateMemory request: bytes=%" PRIu64 " memory_type=%u recording_worker=%d", (uint64_t)pAllocateInfo->allocationSize, pAllocateInfo->memoryTypeIndex, s_ThreadIsRenderWorker ? 1 : 0);
				SetError(GFX_ERROR_TYPE_OUT_OF_MEMORY_BUFFER, aAllocation);
				return false;
			}
		}
		return true;
	}

	[[nodiscard]] bool GetBufferImpl(VkDeviceSize RequiredSize, EMemoryBlockUsage MemUsage, VkBuffer &Buffer, SDeviceMemoryBlock &BufferMemory, VkBufferUsageFlags BufferUsage, VkMemoryPropertyFlags BufferProperties)
	{
		return CreateBuffer(RequiredSize, MemUsage, BufferUsage, BufferProperties, Buffer, BufferMemory);
	}

	template<size_t Id,
		int64_t MemoryBlockSize, size_t BlockCount,
		bool RequiresMapping>
	[[nodiscard]] bool GetBufferBlockImpl(SMemoryBlock<Id> &RetBlock, SMemoryBlockCache<Id> &MemoryCache, VkBufferUsageFlags BufferUsage, VkMemoryPropertyFlags BufferProperties, const void *pBufferData, VkDeviceSize RequiredSize, VkDeviceSize TargetAlignment)
	{
		bool Res = true;

		auto &&CreateCacheBlock = [&]() -> bool {
			SMemoryHeap::SMemoryHeapQueueElement AllocatedMem;
			typename SMemoryBlockCache<Id>::SMemoryCacheHeap *pCacheHeap = nullptr;
			auto &Heaps = MemoryCache.m_vpMemoryHeaps;
			for(const auto &pHeap : Heaps)
			{
				if(pHeap->m_Heap.Allocate(RequiredSize, TargetAlignment, AllocatedMem))
				{
					pCacheHeap = pHeap.get();
					break;
				}
			}
			if(pCacheHeap == nullptr)
			{
				auto pNewHeap = std::make_unique<typename SMemoryBlockCache<Id>::SMemoryCacheHeap>();
				pNewHeap->m_Heap.Init(MemoryBlockSize * BlockCount, 0);
				if(!pNewHeap->m_Heap.Allocate(RequiredSize, TargetAlignment, AllocatedMem))
				{
					SetError(RequiresMapping ? GFX_ERROR_TYPE_OUT_OF_MEMORY_STAGING : GFX_ERROR_TYPE_OUT_OF_MEMORY_BUFFER, "Heap allocation failed directly after creating fresh heap.");
					return false;
				}

				// Vulkan 分配失败时可能回收已有堆。新堆准备好后才加入缓存。
				Heaps.reserve(Heaps.size() + 1);
				if(!GetBufferImpl(MemoryBlockSize * BlockCount, RequiresMapping ? MEMORY_BLOCK_USAGE_STAGING : MEMORY_BLOCK_USAGE_BUFFER, pNewHeap->m_Buffer, pNewHeap->m_BufferMem, BufferUsage, BufferProperties))
					return false;
				if(RequiresMapping)
				{
					if(vkMapMemory(m_VKDevice, pNewHeap->m_BufferMem.m_Mem, 0, VK_WHOLE_SIZE, 0, &pNewHeap->m_pMappedBuffer) != VK_SUCCESS)
					{
						SetError(GFX_ERROR_TYPE_OUT_OF_MEMORY_STAGING, "Failed to map buffer block memory.");
						CleanBufferPair(m_CurImageIndex, pNewHeap->m_Buffer, pNewHeap->m_BufferMem);
						return false;
					}
					m_FrameProfileStats.m_StagingBufferAllocations++;
					m_FrameProfileStats.m_StagingBufferAllocationBytes += pNewHeap->m_BufferMem.m_Size;
				}

				pCacheHeap = pNewHeap.get();
				Heaps.emplace_back(std::move(pNewHeap));
			}

			RetBlock.m_Buffer = pCacheHeap->m_Buffer;
			RetBlock.m_BufferMem = pCacheHeap->m_BufferMem;
			if(RequiresMapping)
				RetBlock.m_pMappedBuffer = ((uint8_t *)pCacheHeap->m_pMappedBuffer) + AllocatedMem.m_OffsetToAlign;
			else
				RetBlock.m_pMappedBuffer = nullptr;
			RetBlock.m_IsCached = true;
			RetBlock.m_pHeap = &pCacheHeap->m_Heap;
			RetBlock.m_HeapData = AllocatedMem;
			RetBlock.m_UsedSize = RequiredSize;

			if(RequiresMapping && pBufferData != nullptr)
				mem_copy(RetBlock.m_pMappedBuffer, pBufferData, RequiredSize);

			return true;
		};

		if(RequiredSize < (VkDeviceSize)MemoryBlockSize)
		{
			Res = CreateCacheBlock();
		}
		else
		{
			VkBuffer TmpBuffer;
			SDeviceMemoryBlock TmpBufferMemory;
			if(!GetBufferImpl(RequiredSize, RequiresMapping ? MEMORY_BLOCK_USAGE_STAGING : MEMORY_BLOCK_USAGE_BUFFER, TmpBuffer, TmpBufferMemory, BufferUsage, BufferProperties))
				return false;
			void *pMapData = nullptr;
			if(RequiresMapping)
			{
				if(vkMapMemory(m_VKDevice, TmpBufferMemory.m_Mem, 0, VK_WHOLE_SIZE, 0, &pMapData) != VK_SUCCESS)
				{
					CleanBufferPair(m_CurImageIndex, TmpBuffer, TmpBufferMemory);
					return false;
				}
				m_FrameProfileStats.m_StagingBufferAllocations++;
				m_FrameProfileStats.m_StagingBufferAllocationBytes += TmpBufferMemory.m_Size;
				if(pBufferData != nullptr)
					mem_copy(pMapData, pBufferData, static_cast<size_t>(RequiredSize));
			}

			RetBlock.m_Buffer = TmpBuffer;
			RetBlock.m_BufferMem = TmpBufferMemory;
			RetBlock.m_pMappedBuffer = pMapData;
			RetBlock.m_pHeap = nullptr;
			RetBlock.m_IsCached = false;
			RetBlock.m_HeapData.m_OffsetToAlign = 0;
			RetBlock.m_HeapData.m_AllocationSize = RequiredSize;
			RetBlock.m_UsedSize = RequiredSize;
		}

		return Res;
	}

	[[nodiscard]] bool GetStagingBuffer(SMemoryBlock<STAGING_BUFFER_CACHE_ID> &ResBlock, const void *pBufferData, VkDeviceSize RequiredSize)
	{
		return GetBufferBlockImpl<STAGING_BUFFER_CACHE_ID, 8 * 1024 * 1024, 3, true>(ResBlock, m_StagingBufferCache, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, pBufferData, RequiredSize, std::max<VkDeviceSize>(m_NonCoherentMemAlignment, 16));
	}

	[[nodiscard]] bool GetStagingBufferImage(SMemoryBlock<STAGING_BUFFER_IMAGE_CACHE_ID> &ResBlock, const void *pBufferData, VkDeviceSize RequiredSize)
	{
		return GetBufferBlockImpl<STAGING_BUFFER_IMAGE_CACHE_ID, 8 * 1024 * 1024, 3, true>(ResBlock, m_StagingBufferCacheImage, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, pBufferData, RequiredSize, std::max<VkDeviceSize>(m_OptimalImageCopyMemAlignment, std::max<VkDeviceSize>(m_NonCoherentMemAlignment, 16)));
	}

	template<size_t Id>
	void PrepareStagingMemRange(SMemoryBlock<Id> &Block)
	{
		const auto &Memory = Block.m_BufferMem;
		// m_AllocationSize 含起始对齐填充，实际写入从对齐后的地址开始。
		const auto Range = vulkan_memory::WriteRange(Memory.m_Mem, Memory.m_Properties, Memory.m_Size, Block.m_HeapData.m_OffsetToAlign, Block.m_UsedSize, m_NonCoherentMemAlignment);
		if(Range)
			m_vNonFlushedStagingBufferRange.push_back(*Range);
		m_FrameProfileStats.m_StagingUploads++;
		m_FrameProfileStats.m_StagingUploadBytes += Block.m_UsedSize;
	}

	void UploadAndFreeStagingMemBlock(SMemoryBlock<STAGING_BUFFER_CACHE_ID> &Block)
	{
		PrepareStagingMemRange(Block);
		if(!Block.m_IsCached)
		{
			CurrentFrame().m_vDelayedBuffers.push_back({Block.m_Buffer, Block.m_BufferMem, Block.m_pMappedBuffer});
		}
		else
		{
			m_StagingBufferCache.FreeMemBlock(Block, m_CurImageIndex);
		}
	}

	void UploadAndFreeStagingImageMemBlock(SMemoryBlock<STAGING_BUFFER_IMAGE_CACHE_ID> &Block)
	{
		PrepareStagingMemRange(Block);
		if(!Block.m_IsCached)
		{
			CurrentFrame().m_vDelayedBuffers.push_back({Block.m_Buffer, Block.m_BufferMem, Block.m_pMappedBuffer});
		}
		else
		{
			m_StagingBufferCacheImage.FreeMemBlock(Block, m_CurImageIndex);
		}
	}

	[[nodiscard]] bool GetVertexBuffer(SMemoryBlock<VERTEX_BUFFER_CACHE_ID> &ResBlock, VkDeviceSize RequiredSize)
	{
		return GetBufferBlockImpl<VERTEX_BUFFER_CACHE_ID, 8 * 1024 * 1024, 3, false>(ResBlock, m_VertexBufferCache, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, nullptr, RequiredSize, 16);
	}

	void FreeVertexMemBlock(SMemoryBlock<VERTEX_BUFFER_CACHE_ID> &Block)
	{
		if(!Block.m_IsCached)
		{
			CurrentFrame().m_vDelayedBuffers.push_back({Block.m_Buffer, Block.m_BufferMem, nullptr});
		}
		else
		{
			m_VertexBufferCache.FreeMemBlock(Block, m_CurImageIndex);
		}
	}

	static size_t ImageMipLevelCount(size_t Width, size_t Height, size_t Depth)
	{
		return std::floor(std::log2(std::max(Width, std::max(Height, Depth)))) + 1;
	}

	static size_t ImageMipLevelCount(const VkExtent3D &ImgExtent)
	{
		return ImageMipLevelCount(ImgExtent.width, ImgExtent.height, ImgExtent.depth);
	}

	// good approximation of 1024x1024 image with mipmaps
	static constexpr int64_t IMAGE_SIZE_1024X1024_APPROXIMATION = (1024 * 1024 * 4) * 2;

	[[nodiscard]] bool GetImageMemoryImpl(VkDeviceSize RequiredSize, uint32_t RequiredMemoryTypeBits, SDeviceMemoryBlock &BufferMemory, VkMemoryPropertyFlags BufferProperties)
	{
		const auto MemoryType = FindMemoryType(RequiredMemoryTypeBits, BufferProperties);
		if(!MemoryType)
		{
			SetError(GFX_ERROR_TYPE_OUT_OF_MEMORY_IMAGE, "No compatible memory type for the image.");
			return false;
		}

		VkMemoryAllocateInfo MemAllocInfo{};
		MemAllocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		MemAllocInfo.allocationSize = RequiredSize;
		MemAllocInfo.memoryTypeIndex = MemoryType->m_Index;

		if(!AllocateVulkanMemory(&MemAllocInfo, &BufferMemory.m_Mem))
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_OUT_OF_MEMORY_IMAGE, "Allocation for image memory failed.");
			return false;
		}

		BufferMemory.m_Size = RequiredSize;
		BufferMemory.m_UsageType = MEMORY_BLOCK_USAGE_TEXTURE;
		BufferMemory.m_Properties = MemoryType->m_Properties;
		m_pTextureMemoryUsage->fetch_add(RequiredSize, std::memory_order_relaxed);
		if(IsVerbose())
			VerboseAllocatedMemory(RequiredSize, m_CurImageIndex, MEMORY_BLOCK_USAGE_TEXTURE);
		return true;
	}

	template<size_t Id,
		int64_t MemoryBlockSize, size_t BlockCount>
	[[nodiscard]] bool GetImageMemoryBlockImpl(SMemoryImageBlock<Id> &RetBlock, SMemoryBlockCache<Id> &MemoryCache, VkMemoryPropertyFlags BufferProperties, VkDeviceSize RequiredSize, VkDeviceSize RequiredAlignment, uint32_t RequiredMemoryTypeBits)
	{
		auto &&CreateCacheBlock = [&]() -> bool {
			SMemoryHeap::SMemoryHeapQueueElement AllocatedMem;
			typename SMemoryBlockCache<Id>::SMemoryCacheHeap *pCacheHeap = nullptr;
			auto &Heaps = MemoryCache.m_vpMemoryHeaps;
			for(const auto &pHeap : Heaps)
			{
				if(pHeap->m_Heap.Allocate(RequiredSize, RequiredAlignment, AllocatedMem))
				{
					pCacheHeap = pHeap.get();
					break;
				}
			}
			if(pCacheHeap == nullptr)
			{
				auto pNewHeap = std::make_unique<typename SMemoryBlockCache<Id>::SMemoryCacheHeap>();
				pNewHeap->m_Heap.Init(MemoryBlockSize * BlockCount, 0);
				if(!pNewHeap->m_Heap.Allocate(RequiredSize, RequiredAlignment, AllocatedMem))
				{
					SetError(GFX_ERROR_TYPE_OUT_OF_MEMORY_IMAGE, "Heap allocation failed directly after creating fresh heap for image.");
					return false;
				}

				Heaps.reserve(Heaps.size() + 1);
				if(!GetImageMemoryImpl(MemoryBlockSize * BlockCount, RequiredMemoryTypeBits, pNewHeap->m_BufferMem, BufferProperties))
					return false;

				pCacheHeap = pNewHeap.get();
				Heaps.emplace_back(std::move(pNewHeap));
			}

			RetBlock.m_Buffer = VK_NULL_HANDLE;
			RetBlock.m_BufferMem = pCacheHeap->m_BufferMem;
			RetBlock.m_pMappedBuffer = nullptr;
			RetBlock.m_IsCached = true;
			RetBlock.m_pHeap = &pCacheHeap->m_Heap;
			RetBlock.m_HeapData = AllocatedMem;
			RetBlock.m_UsedSize = RequiredSize;

			return true;
		};

		if(RequiredSize < (VkDeviceSize)MemoryBlockSize)
		{
			if(!CreateCacheBlock())
				return false;
		}
		else
		{
			SDeviceMemoryBlock TmpBufferMemory;
			if(!GetImageMemoryImpl(RequiredSize, RequiredMemoryTypeBits, TmpBufferMemory, BufferProperties))
				return false;

			RetBlock.m_Buffer = VK_NULL_HANDLE;
			RetBlock.m_BufferMem = TmpBufferMemory;
			RetBlock.m_pMappedBuffer = nullptr;
			RetBlock.m_IsCached = false;
			RetBlock.m_pHeap = nullptr;
			RetBlock.m_HeapData.m_OffsetToAlign = 0;
			RetBlock.m_HeapData.m_AllocationSize = RequiredSize;
			RetBlock.m_UsedSize = RequiredSize;
		}

		RetBlock.m_ImageMemoryBits = RequiredMemoryTypeBits;

		return true;
	}

	[[nodiscard]] bool GetImageMemory(SMemoryImageBlock<IMAGE_BUFFER_CACHE_ID> &RetBlock, VkDeviceSize RequiredSize, VkDeviceSize RequiredAlignment, uint32_t RequiredMemoryTypeBits)
	{
		auto [BufferCacheIterator, Inserted] = m_ImageBufferCaches.try_emplace(RequiredMemoryTypeBits);
		if(Inserted)
		{
			// 重建交换链期间，延迟释放仍由上一组帧资源接管。
			const size_t FrameCount = m_VulkanInitializationComplete ? m_vFrames.size() : m_SwapChainImageCount;
			BufferCacheIterator->second.Init(FrameCount);
		}
		return GetImageMemoryBlockImpl<IMAGE_BUFFER_CACHE_ID, IMAGE_SIZE_1024X1024_APPROXIMATION, 2>(RetBlock, BufferCacheIterator->second, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, RequiredSize, RequiredAlignment, RequiredMemoryTypeBits);
	}

	void FreeImageMemBlock(SMemoryImageBlock<IMAGE_BUFFER_CACHE_ID> &Block)
	{
		if(!m_VulkanInitializationComplete)
		{
			if(!Block.m_IsCached && Block.m_BufferMem.m_Mem != VK_NULL_HANDLE)
			{
				vkFreeMemory(m_VKDevice, Block.m_BufferMem.m_Mem, nullptr);
				m_pTextureMemoryUsage->fetch_sub(Block.m_BufferMem.m_Size, std::memory_order_relaxed);
			}
			Block = {};
			return;
		}

		if(!Block.m_IsCached)
		{
			CurrentFrame().m_vDelayedBuffers.push_back({Block.m_Buffer, Block.m_BufferMem, nullptr});
		}
		else
		{
			m_ImageBufferCaches[Block.m_ImageMemoryBits].FreeMemBlock(Block, m_CurImageIndex);
		}
	}

	void UploadFrameStreams()
	{
		m_vStreamWrites.clear();
		for(auto &Stream : m_vFrameStreams)
		{
			Stream.FlushWrites([this](const SStreamAllocation &Page, size_t Offset, size_t Bytes) {
				const auto &Memory = Page.m_BufferMem;
				if(auto Range = vulkan_memory::WriteRange(Memory.m_Mem, Memory.m_Properties, Memory.m_Size, Offset, Bytes, m_NonCoherentMemAlignment))
					m_vStreamWrites.push_back(*Range);
			});
		}
		// 每页独占分配，页内两段已按地址排列，按非一致性粒度取整后再合并。
		if(!m_vStreamWrites.empty())
			FlushMergedMappedMemoryRanges(m_vStreamWrites, true);
		UploadStagingBuffers();
	}

	void RecycleFrameStreams(size_t Image)
	{
		for(auto &Stream : m_vFrameStreams)
			Stream.Complete(Image);
	}

	void CleanBufferPair(size_t ImageIndex, VkBuffer &Buffer, SDeviceMemoryBlock &BufferMem)
	{
		bool IsBuffer = Buffer != VK_NULL_HANDLE;
		if(IsBuffer)
		{
			vkDestroyBuffer(m_VKDevice, Buffer, nullptr);

			Buffer = VK_NULL_HANDLE;
		}
		if(BufferMem.m_Mem != VK_NULL_HANDLE)
		{
			vkFreeMemory(m_VKDevice, BufferMem.m_Mem, nullptr);
			if(BufferMem.m_UsageType == MEMORY_BLOCK_USAGE_BUFFER)
				m_pBufferMemoryUsage->fetch_sub(BufferMem.m_Size, std::memory_order_relaxed);
			else if(BufferMem.m_UsageType == MEMORY_BLOCK_USAGE_TEXTURE)
				m_pTextureMemoryUsage->fetch_sub(BufferMem.m_Size, std::memory_order_relaxed);
			else if(BufferMem.m_UsageType == MEMORY_BLOCK_USAGE_STREAM)
				m_pStreamMemoryUsage->fetch_sub(BufferMem.m_Size, std::memory_order_relaxed);
			else if(BufferMem.m_UsageType == MEMORY_BLOCK_USAGE_STAGING)
				m_pStagingMemoryUsage->fetch_sub(BufferMem.m_Size, std::memory_order_relaxed);

			if(IsVerbose())
			{
				VerboseDeallocatedMemory(BufferMem.m_Size, ImageIndex, BufferMem.m_UsageType);
			}

			BufferMem.m_Mem = VK_NULL_HANDLE;
		}
	}

	// 只用于从未提交的创建失败对象、已等到图形栅栏的对象和最终清理。
	// 立即归还对应分配，不把已完成的旧帧资源挂到当前录制帧，也不清空该帧的其他延迟队列。
	void DestroyCompletedImage(VkImage &Image, SMemoryImageBlock<IMAGE_BUFFER_CACHE_ID> &Block, size_t FrameImageIndex)
	{
		if(Image == VK_NULL_HANDLE)
			return;
		vkDestroyImage(m_VKDevice, std::exchange(Image, {}), nullptr);
		if(!Block.m_IsCached)
			CleanBufferPair(FrameImageIndex, Block.m_Buffer, Block.m_BufferMem);
		else if(m_VulkanInitializationComplete)
			m_ImageBufferCaches.at(Block.m_ImageMemoryBits).ReturnCompletedBlock(Block);
		Block = {};
	}

	void DestroyTexture(CTexture &Texture, size_t FrameImageIndex)
	{
		FreeDescriptorSetFromPool(Texture.m_VKTextDescrSet);
		DestroyTexturedStandardDescriptorSets(Texture, 0);
		DestroyTexturedStandardDescriptorSets(Texture, 1);
		DestroyTextured3DStandardDescriptorSets(Texture);

		if(Texture.m_ImgView != VK_NULL_HANDLE)
			vkDestroyImageView(m_VKDevice, std::exchange(Texture.m_ImgView, {}), nullptr);
		if(Texture.m_Img3DView != VK_NULL_HANDLE)
			vkDestroyImageView(m_VKDevice, std::exchange(Texture.m_Img3DView, {}), nullptr);
		DestroyCompletedImage(Texture.m_Img, Texture.m_ImgMem, FrameImageIndex);
		DestroyCompletedImage(Texture.m_Img3D, Texture.m_Img3DMem, FrameImageIndex);
	}

	void ReclaimRenderTargetsAfterGraphicsIdle()
	{
		m_RetiredRenderTargets.ReclaimAfterGraphicsIdle([this](SRenderTarget &Target) { DestroyRenderTarget(Target); });
	}

	void ClearDelayedBuffers(size_t FrameImageIndex)
	{
		for(auto &BufferPair : m_vFrames[FrameImageIndex].m_vDelayedBuffers)
		{
			if(BufferPair.m_pMappedData != nullptr)
			{
				vkUnmapMemory(m_VKDevice, BufferPair.m_Mem.m_Mem);
			}
			CleanBufferPair(FrameImageIndex, BufferPair.m_Buffer, BufferPair.m_Mem);
		}
		m_vFrames[FrameImageIndex].m_vDelayedBuffers.clear();
	}

	void ClearFrameData(size_t FrameImageIndex, bool ReuseAllocations = true)
	{
		if(FrameImageIndex >= m_vFrames.size())
			return;
		m_vFrames[FrameImageIndex].m_NextSegment = 0;
		if(ReuseAllocations)
			UploadStagingBuffers();
		// 旧帧的栅栏不覆盖其他帧，更不覆盖仍然在录制的命令。
		m_RetiredRenderTargets.Reclaim(FrameImageIndex, [this, FrameImageIndex](SRenderTarget &Target) {
			DestroyRenderTarget(Target, FrameImageIndex);
		});
		ClearDelayedBuffers(FrameImageIndex);

		// clear pending textures, that require deletion
		for(auto &Texture : m_vFrames[FrameImageIndex].m_vDelayedTextures)
		{
			DestroyTexture(Texture, FrameImageIndex);
		}
		m_vFrames[FrameImageIndex].m_vDelayedTextures.clear();

		if(!ReuseAllocations)
			return;
		m_StagingBufferCache.Cleanup(FrameImageIndex);
		m_StagingBufferCacheImage.Cleanup(FrameImageIndex);
		m_VertexBufferCache.Cleanup(FrameImageIndex);
		for(auto &ImageBufferCache : m_ImageBufferCaches)
			ImageBufferCache.second.Cleanup(FrameImageIndex);
	}

	void ShrinkUnusedCaches()
	{
		size_t FreedMemory = 0;
		FreedMemory += m_StagingBufferCache.Shrink(m_VKDevice);
		FreedMemory += m_StagingBufferCacheImage.Shrink(m_VKDevice);
		if(FreedMemory > 0)
		{
			m_pStagingMemoryUsage->store(m_pStagingMemoryUsage->load(std::memory_order_relaxed) - FreedMemory, std::memory_order_relaxed);
			if(IsVerbose())
			{
				dbg_msg("vulkan", "deallocated chunks of memory with size: %" PRIzu " from all frames (staging buffer)", FreedMemory);
			}
		}
		FreedMemory = 0;
		FreedMemory += m_VertexBufferCache.Shrink(m_VKDevice);
		if(FreedMemory > 0)
		{
			m_pBufferMemoryUsage->store(m_pBufferMemoryUsage->load(std::memory_order_relaxed) - FreedMemory, std::memory_order_relaxed);
			if(IsVerbose())
			{
				dbg_msg("vulkan", "deallocated chunks of memory with size: %" PRIzu " from all frames (buffer)", FreedMemory);
			}
		}
		FreedMemory = 0;
		for(auto &ImageBufferCache : m_ImageBufferCaches)
			FreedMemory += ImageBufferCache.second.Shrink(m_VKDevice);
		if(FreedMemory > 0)
		{
			m_pTextureMemoryUsage->store(m_pTextureMemoryUsage->load(std::memory_order_relaxed) - FreedMemory, std::memory_order_relaxed);
			if(IsVerbose())
			{
				dbg_msg("vulkan", "deallocated chunks of memory with size: %" PRIzu " from all frames (texture)", FreedMemory);
			}
		}
	}

	void BufferBarrier(VkCommandBuffer Cmd, VkPipelineStageFlags Source, VkPipelineStageFlags Target, const VkBufferMemoryBarrier &Barrier)
	{
		RecordBarrier(0, 1, 0);
		vkCmdPipelineBarrier(Cmd, Source, Target, 0, 0, nullptr, 1, &Barrier, 0, nullptr);
	}

	void RecordBufferUploads(const vulkan_memory::CBufferUploads::SBatch &Batch)
	{
		const auto Cmd = CurrentFrame().Upload();
		const VkDeviceSize Size = Batch.m_End - Batch.m_Begin;
		// 新块只来自尚未使用或已过栅栏的内存。原地更新还需要等待之前的绘制与传输。
		if(Batch.m_Overwrite)
			BufferBarrier(Cmd, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
				vulkan_memory::TransferBarrier(Batch.m_Target, Batch.m_Begin, Size, Batch.m_Access | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT));
		if(Batch.m_Source == VK_NULL_HANDLE)
		{
			for(const auto &Copy : Batch.m_Copies)
				vkCmdFillBuffer(Cmd, Batch.m_Target, Copy.dstOffset, Copy.size, 0);
		}
		else
			vkCmdCopyBuffer(Cmd, Batch.m_Source, Batch.m_Target, static_cast<uint32_t>(Batch.m_Copies.size()), Batch.m_Copies.data());
		BufferBarrier(Cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
			vulkan_memory::TransferBarrier(Batch.m_Target, Batch.m_Begin, Size, VK_ACCESS_TRANSFER_WRITE_BIT, Batch.m_Access));
	}

	void FlushBufferUploads()
	{
		CurrentFrame().m_BufferUploads.Flush([&](const auto &Batch) { RecordBufferUploads(Batch); });
	}

	template<typename F = std::nullptr_t>
	[[nodiscard]] bool QueueBufferUpload(VkBuffer Target, VkDeviceSize Offset, const void *pData, VkDeviceSize Size, VkAccessFlags Access, bool Overwrite, F Populate = nullptr)
	{
		if(!Size)
			return true;
		VkCommandBuffer *pCommands;
		if(!GetMemoryCommandBuffer(pCommands))
			return false;
		VkBuffer Source = VK_NULL_HANDLE;
		VkBufferCopy Copy{0, Offset, Size};
		// 空白缓冲优先由设备清零。非整字范围只写用户申请的字节。
		constexpr bool Generated = !std::is_same_v<F, std::nullptr_t>;
		if(Generated || pData || (Offset & 3) || (Size & 3))
		{
			SMemoryBlock<STAGING_BUFFER_CACHE_ID> Staging;
			if(!GetStagingBuffer(Staging, pData, Size))
				return false;
			if constexpr(Generated)
			{
				if(!Populate(Staging.m_pMappedBuffer))
				{
					UploadAndFreeStagingMemBlock(Staging);
					return false;
				}
			}
			else if(!pData)
				mem_zero(Staging.m_pMappedBuffer, Size);
			Source = Staging.m_Buffer;
			Copy.srcOffset = Staging.m_HeapData.m_OffsetToAlign;
			UploadAndFreeStagingMemBlock(Staging);
		}
		CurrentFrame().m_BufferUploads.Append(Source, Target, Copy, Access, Overwrite,
			[&](const auto &Batch) { RecordBufferUploads(Batch); });
		return true;
	}

	/************************
	 * SWAPPING MECHANISM
	 ************************/

	void StartRenderThread(size_t ThreadIndex)
	{
		auto &Batch = m_vWorkerBatches[ThreadIndex];
		if(Batch.m_Started || Batch.m_vDraws.empty())
			return;
		auto &Thread = m_RenderWorkers[ThreadIndex];
		{
			std::unique_lock<std::mutex> Lock(Thread.m_Mutex);
			Batch.m_Started = true;
			Thread.m_IsRendering = true;
		}
		Thread.m_Cond.notify_one();
	}

	void FinishRenderThreads()
	{
		// 之前的段已经交给工作线程。尾段尚未发布，直接用它自己的池和次级缓冲录制，
		// 与前段并行，提交时仍按原编号拼接。不能访问已经交接的队列。
		if(m_UsedWorkerCount)
		{
			const size_t Tail = m_UsedWorkerCount - 1;
			auto &Batch = m_vWorkerBatches[Tail];
			if(!Batch.m_Started)
			{
				if(m_HasError)
					Batch.m_vDraws.clear();
				else
					RecordWorkerSegment(Tail, nullptr);
			}
		}
		for(size_t i = 0; i < m_UsedWorkerCount; ++i)
		{
			auto &Batch = m_vWorkerBatches[i];
			if(!Batch.m_Started)
			{
				Batch.m_vSpriteSets.clear();
				continue;
			}
			auto &Thread = m_RenderWorkers[i];
			std::unique_lock<std::mutex> Lock(Thread.m_Mutex);
			Thread.m_Cond.wait(Lock, [&Thread] { return !Thread.m_IsRendering; });
			Batch.m_Started = false;
			Batch.m_vSpriteSets.clear();
		}
		m_RenderScheduler.SealWorkers(m_UsedWorkerCount);
		m_UsedWorkerCount = 0;
		ApplyDeferredQmDeviceLoss();
	}

	[[nodiscard]] bool EndUploadCommands()
	{
		auto &Frame = CurrentFrame();
		FlushBufferUploads();
		EndMemoryTimestampQuery(Frame.Upload());
#if defined(QMCLIENT_TRACY_ENABLED)
		delete m_pTracyGpuMemScope;
		m_pTracyGpuMemScope = nullptr;
		if(!m_FramePrepared && m_pTracyVkCtx != nullptr && qm_tracy::Enabled())
			m_pTracyVkCtx->Collect(Frame.Upload());
#endif
		if(!CheckVulkanResult(vkEndCommandBuffer(Frame.Upload()), GFX_ERROR_TYPE_RENDER_RECORDING, "Ending memory command buffer failed."))
			return false;
		Frame.m_RecordingUpload = false;
		return true;
	}

	[[nodiscard]] bool ExecuteMemoryCommandBuffer()
	{
		auto &Frame = CurrentFrame();
		if(!Frame.m_RecordingUpload)
			return true;
		if(!EndUploadCommands())
			return false;
		VkSubmitInfo SubmitInfo{};
		SubmitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
		SubmitInfo.commandBufferCount = 1;
		SubmitInfo.pCommandBuffers = &Frame.Upload();
		return CheckVulkanResult(vkResetFences(m_VKDevice, 1, &Frame.m_UploadFence), GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Resetting memory command buffer fence failed.") &&
			CheckVulkanResult(QueueSubmit(m_VKGraphicsQueue, 1, &SubmitInfo, Frame.m_UploadFence), GFX_ERROR_TYPE_RENDER_SUBMIT_FAILED, "Submitting memory command buffer failed.") &&
			CheckVulkanResult(WaitForFences(1, &Frame.m_UploadFence, VK_TRUE, std::numeric_limits<uint64_t>::max()), GFX_ERROR_TYPE_RENDER_SUBMIT_FAILED, "Waiting for memory command buffer failed.");
	}

	// 同一张交换链图像可能有多段录制。首段消费 acquire 信号，只有最后一段发出呈现信号。
	[[nodiscard]] bool SubmitGraphicsCommands(bool FinalSegment)
	{
		auto &Frame = CurrentFrame();
		if(!CheckVulkanResult(vkEndCommandBuffer(Frame.Draw()), GFX_ERROR_TYPE_RENDER_RECORDING, "vkEndCommandBuffer (frame) failed."))
			return false;
		const bool Upload = Frame.m_RecordingUpload;
		if(Upload && !EndUploadCommands())
			return false;
		VkSubmitInfo SubmitInfo{};
		SubmitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
		SubmitInfo.commandBufferCount = Upload ? 2u : 1u;
		SubmitInfo.pCommandBuffers = Upload ? Frame.m_aPrimary.data() : &Frame.Draw();
		const VkPipelineStageFlags WaitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		if(!m_AcquireSemaphoreConsumed)
		{
			SubmitInfo.waitSemaphoreCount = 1;
			SubmitInfo.pWaitSemaphores = &m_AcquireImageSemaphore;
			SubmitInfo.pWaitDstStageMask = &WaitStage;
		}
		if(FinalSegment && !m_Headless)
		{
			SubmitInfo.signalSemaphoreCount = 1;
			SubmitInfo.pSignalSemaphores = &Frame.m_PresentReady;
		}
		if(!CheckVulkanResult(vkResetFences(m_VKDevice, 1, &Frame.m_SubmitFence), GFX_ERROR_TYPE_RENDER_SUBMIT_FAILED, "Resetting graphics queue submit fence failed."))
			return false;
		const auto Result = QueueSubmit(m_VKGraphicsQueue, 1, &SubmitInfo, Frame.m_SubmitFence);
		if(Result != VK_SUCCESS)
		{
			dbg_msg("vulkan", "frame submit failed: result=%d image=%u/%u command_buffers=%u wait_semaphores=%u signal_semaphores=%u render_commands=%" PRIu64 " render_calls=%" PRIu64 " command_count=%" PRIu64,
				(int)Result, m_CurImageIndex, m_SwapChainImageCount, SubmitInfo.commandBufferCount, SubmitInfo.waitSemaphoreCount, SubmitInfo.signalSemaphoreCount,
				m_FrameProfileStats.m_RenderCommands, m_FrameProfileStats.m_EstimatedRenderCallCount, m_FrameProfileStats.m_CommandCount);
			if(Result == VK_ERROR_DEVICE_LOST)
				m_QmDeferredDeviceLoss.Report();
			return CheckVulkanResult(Result, GFX_ERROR_TYPE_RENDER_SUBMIT_FAILED, "vkQueueSubmit (frame) failed.");
		}
		m_AcquireSemaphoreConsumed = true;
		m_TargetReadback.Submit(m_CurImageIndex);
		if(FinalSegment)
		{
			Frame.m_InFlightFrame = m_CurFrame;
			for(auto &Stream : m_vFrameStreams)
				Stream.Submit(m_CurImageIndex, m_CurFrame);
			MarkFrameTimestampQueryPending(m_CurImageIndex);
		}
		return true;
	}

	[[nodiscard]] bool ExecutePendingRenderThreadCommandBuffers(VkCommandBuffer CommandBuffer)
	{
		auto &Frame = CurrentFrame();
		uint32_t Count = 0;
		for(auto &Worker : Frame.m_vWorkers)
		{
			if(Worker.m_Used)
			{
				m_vHelperThreadDrawCommandBuffers[Count++] = Worker.m_CommandBuffer;
				Worker.m_Used = false;
			}
		}
		// 调度器保证工作线程只录制前缀，主线程的绘制段始终在最后执行。
		if(Frame.m_RecordingSegment != VK_NULL_HANDLE)
		{
			if(!CheckVulkanResult(vkEndCommandBuffer(Frame.m_RecordingSegment), GFX_ERROR_TYPE_RENDER_RECORDING, "vkEndCommandBuffer (swap segment) failed."))
				return false;
			m_vHelperThreadDrawCommandBuffers[Count++] = Frame.m_RecordingSegment;
			Frame.m_RecordingSegment = VK_NULL_HANDLE;
		}
		if(Count)
			vkCmdExecuteCommands(CommandBuffer, Count, m_vHelperThreadDrawCommandBuffers.data());
		return true;
	}

	[[nodiscard]] VkRenderPassBeginInfo SwapPassBeginInfo(bool Load, bool Store) const;
	void BeginSwapRenderPass(VkRenderPass RenderPass);
	[[nodiscard]] bool FlushSwapRenderPass(bool PreserveMultisampling);

	[[nodiscard]] bool EndSwapRenderPassForExternalWork();

	[[nodiscard]] bool SubmitCurrentCommandsAndRestartSwapPass();
	[[nodiscard]] bool SubmitRecordedCommandsAndRestartSwapPass();

	void ClearFrameMemoryUsage()
	{
		ClearFrameData(m_CurImageIndex);
		ShrinkUnusedCaches();
	}

	[[nodiscard]] bool WaitFrame(const CCommandBuffer::SCommand_TrySwapAndReadPixel *pPixel = nullptr, CFramePixelRequest Sample = {}, bool CaptureSnapshot = false, bool *pPresented = nullptr)
	{
		FinishRenderThreads();
		// 工作线程失败时 secondary 缓冲可能仍在录制，不能执行或提交本帧。
		if(m_HasError)
			return false;
		m_RenderScheduler.NewFrame();

		UploadFrameStreams();
		if(m_HasError)
			return false;

		auto &CommandBuffer = GetMainGraphicCommandBuffer();

		if(!FlushSwapRenderPass(false))
			return false;
		m_SwapRenderPassActive = false;
#if defined(QMCLIENT_TRACY_ENABLED)
		delete m_pTracyGpuFrameScope;
		m_pTracyGpuFrameScope = nullptr;
#endif
		EndFrameTimestampQuery(CommandBuffer);

#if defined(CONF_VIDEORECORDER)
		// 指针只读一次；此处处于 RunBuffer 处理中（m_pBuffer 非空），主线程的
		// CVideo::Stop() 被 WaitForIdle 阻塞，录像对象在本帧内不会销毁。
		const IVideo *pVideo = IVideo::Current();
		// 窗口销毁只排空当前录制，不向录像提交新的游戏帧。
		CaptureSnapshot = CaptureSnapshot || (pPresented && pVideo && pVideo->IsRecording());
#endif
		const bool Rgba = m_VKSurfFormat.format == VK_FORMAT_B8G8R8A8_UNORM || m_VKSurfFormat.format == VK_FORMAT_R8G8B8A8_UNORM;
		CaptureSnapshot = CaptureSnapshot && Rgba;
		const ivec2 Position = pPixel ? pPixel->m_Position : Sample.m_Position;
		const bool CapturePixel = (pPixel || Sample) && Rgba && vulkan_swapchain::ContainsPixel(m_VKSwapImgAndViewportExtent.m_SwapImageViewport,
			{Position.x, Position.y});
		m_PresentedSnapshotValid = false;
		// 必须在 Present 释放交换链图像之前复制，读回阶段只访问自有副本。
		if(CaptureSnapshot && !RecordPresentedSnapshot(CommandBuffer))
			return false;
		if(CapturePixel && !RecordPixelReadback(CommandBuffer, Position))
			return false;

#if defined(QMCLIENT_TRACY_ENABLED)
		// GPU 区结果回收：Collect 会把查询池重置录进缓冲，必须在 End 之前调用。
		if(m_pTracyVkCtx != nullptr && qm_tracy::Enabled())
			m_pTracyVkCtx->Collect(CommandBuffer);
#endif
		if(!SubmitGraphicsCommands(true))
			return false;
		// 提交成功才交给帧槽。异步取色不另行提交或等待，编辑器同步取色仍可在本帧读取。
		if(CapturePixel && !pPixel)
			CurrentFrame().m_Pixel.m_Request = Sample;
		if(m_Headless)
			return !CapturePixel || !pPixel || FinishPixelReadback(*pPixel->m_pColor);

		std::swap(CurrentFrame().m_BusyAcquire, m_AcquireImageSemaphore);

		VkPresentInfoKHR PresentInfo{};
		PresentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;

		PresentInfo.waitSemaphoreCount = 1;
		PresentInfo.pWaitSemaphores = &CurrentFrame().m_PresentReady;

		std::array<VkSwapchainKHR, 1> aSwapChains = {m_VKSwapChain};
		PresentInfo.swapchainCount = aSwapChains.size();
		PresentInfo.pSwapchains = aSwapChains.data();

		PresentInfo.pImageIndices = &m_CurImageIndex;

		// 黑帧探测：呈现时没有任何绘制调用的帧在屏幕上只会显示清屏色，
		// 玩家看到的就是“闪黑”。用 trace 开关暴露这类帧的命令构成，
		// 用于定位加载界面背景闪烁的来源。
		if(g_Config.m_QmGraphicsTrace >= 1 && m_FrameProfileStats.m_EstimatedRenderCallCount == 0)
		{
			dbg_msg("vulkan", "black frame candidate: presented image=%u/%u render_commands=%" PRIu64 " command_count=%" PRIu64 " swap_pass_active=%d render_target_active=%d rendering_paused=%d",
				m_CurImageIndex, m_SwapChainImageCount, m_FrameProfileStats.m_RenderCommands, m_FrameProfileStats.m_CommandCount,
				m_SwapRenderPassActive ? 1 : 0, m_RenderTargetActive ? 1 : 0, m_RenderingPaused ? 1 : 0);
		}

		QM_TRACY_ZONE("VkPresent");
		auto PresentStart = m_FrameProfilingActive ? time_get_nanoseconds() : std::chrono::nanoseconds::zero();
		if(m_pProbe)
			m_pProbe->m_BeginCounter = SDL_GetPerformanceCounter();
		VkResult QueuePresentRes = m_pfnQueuePresentKHR(m_VKPresentQueue, &PresentInfo);
		const bool Presented = QueuePresentRes == VK_SUCCESS || QueuePresentRes == VK_SUBOPTIMAL_KHR;
		if(pPresented)
			*pPresented = Presented;
		if(m_pProbe)
			m_pProbe->Finish(SDL_GetPerformanceCounter(), Presented);
		if(m_FrameProfilingActive)
			m_FrameProfileStats.m_CPUPresentTime += time_get_nanoseconds() - PresentStart;
		// VK_SUBOPTIMAL_KHR 表示本次呈现成功但交换链已过时，交给
		// CheckVulkanCriticalError 排队在下一帧重建。
		if(QueuePresentRes != VK_SUCCESS)
		{
			const char *pCritErrorMsg = CheckVulkanCriticalError(QueuePresentRes);
			if(pCritErrorMsg != nullptr)
			{
				SetError(EGfxErrorType::GFX_ERROR_TYPE_SWAP_FAILED, "vkQueuePresentKHR failed.", pCritErrorMsg);
				return false;
			}
		}

		if(CapturePixel && pPixel && !FinishPixelReadback(*pPixel->m_pColor))
			return false;
		if(m_FrameProfilingActive)
		{
			m_FrameProfileStats.m_CPUFrameTime = time_get_nanoseconds() - m_FrameProfileStartTime;
			LogFrameProfileStats();
		}

		return true;
	}

	[[nodiscard]] bool PrepareFrame()
	{
		m_ForceSingleThreadedRender = false;
#if defined(QMCLIENT_TRACY_ENABLED)
		// 诊断测量期间强制单线程录制：命令流标记区依赖录制顺序，线程池复用会跨线程错配区栈。
		// 只影响录制调度（GPU 执行的工作量不变），且仅在 Tracy GPU 上下文存在时生效。
		// qm_tracy_force_single_thread=0 时不强制，用于核验多线程拆分本身的开销。
		if(m_pTracyVkCtx != nullptr && g_Config.m_QmTracyForceSingleThread != 0)
			m_ForceSingleThreadedRender = true;
#endif
		m_FrameProfilingActive = FrameProfilingEnabled();
		ResetFrameProfileData();

		if(m_LastVulkanPresentModeConfig != g_Config.m_GfxVulkanPresentMode)
			m_RecreateSwapChain = true;

		if(m_RecreateSwapChain)
		{
			m_RecreateSwapChain = false;
			if(IsVerbose())
			{
				dbg_msg("vulkan", "recreating swap chain requested by user (prepare frame).");
			}
			if(RecreateSwapChain() != 0)
				return false;
		}

		uint32_t ImageIndex = 0;
		auto Acquire = [this, &ImageIndex] {
			if(m_Headless)
			{
				ImageIndex = m_CurFrame % m_SwapChainImageCount;
				return VK_SUCCESS;
			}
			const auto Start = m_FrameProfilingActive ? time_get_nanoseconds() : std::chrono::nanoseconds::zero();
			const VkResult Result = m_pfnAcquireNextImageKHR(m_VKDevice, m_VKSwapChain, std::numeric_limits<uint64_t>::max(), m_AcquireImageSemaphore, VK_NULL_HANDLE, &ImageIndex);
			if(m_FrameProfilingActive)
				m_FrameProfileStats.m_CPUAcquireTime += time_get_nanoseconds() - Start;
			return Result;
		};

		VkResult AcqResult = Acquire();
		if(AcqResult == VK_ERROR_OUT_OF_DATE_KHR)
		{
			if(IsVerbose())
				dbg_msg("vulkan", "recreating swap chain requested by acquire next image (prepare frame).");
			if(RecreateSwapChain() != 0)
				return false;
			AcqResult = Acquire();
			if(AcqResult == VK_ERROR_OUT_OF_DATE_KHR)
			{
				// 窗口可能还在改变尺寸。本帧只处理上传，下一帧再取图像。
				m_RecreateSwapChain = true;
				m_RenderingPaused = true;
				m_RetryAcquireNextFrame = true;
				return true;
			}
		}

		if(AcqResult == VK_SUBOPTIMAL_KHR)
			(void)CheckVulkanCriticalError(AcqResult);
		else if(AcqResult == VK_ERROR_SURFACE_LOST_KHR)
		{
			(void)CheckVulkanCriticalError(AcqResult);
			// 暂停期间的上传会复用当前帧的命令缓冲和暂存区。
			if(!CheckVulkanResult(DeviceWaitIdle(), GFX_ERROR_TYPE_SWAP_FAILED, "Waiting for device idle after losing the window surface failed."))
				return false;
			ReclaimRenderTargetsAfterGraphicsIdle();
			m_RenderingPaused = true;
			return true;
		}
		else if(!CheckVulkanResult(AcqResult, GFX_ERROR_TYPE_SWAP_FAILED, "vkAcquireNextImageKHR failed."))
			return false;
		m_CurImageIndex = ImageIndex;
		m_AcquireSemaphoreConsumed = m_Headless;

		auto &Frame = CurrentFrame();
		if(Frame.m_InFlightFrame != 0)
		{
			if(!CheckVulkanResult(WaitForFences(1, &Frame.m_SubmitFence, VK_TRUE, std::numeric_limits<uint64_t>::max()), GFX_ERROR_TYPE_RENDER_SUBMIT_FAILED, "vkWaitForFences (swapchain image) failed."))
				return false;
			Frame.m_InFlightFrame = 0;
			RecycleFrameStreams(m_CurImageIndex);
		}
		if(!PublishFramePixel(Frame.m_Pixel) || !PublishTargetReadback(m_CurImageIndex))
			return false;
		ReadFrameTimestampQuery(m_CurImageIndex);
		ReadMemoryTimestampQuery(m_CurImageIndex);

		++m_CurFrame;
		// 部分窗口系统会长时间不归还某一张图像。只轮询尚有提交的槽位，完成后立即回收。
		for(size_t FrameImageIndex = 0; FrameImageIndex < m_vFrames.size(); ++FrameImageIndex)
		{
			auto &IdleFrame = m_vFrames[FrameImageIndex];
			const bool Reclaim = IdleFrame.m_InFlightFrame != 0 && m_CurFrame - IdleFrame.m_InFlightFrame > m_SwapChainImageCount;
			if(Reclaim || IdleFrame.m_Pixel.m_Request || m_TargetReadback.SubmittedFor(FrameImageIndex))
			{
				const VkResult UnusedFrameFenceStatus = vkGetFenceStatus(m_VKDevice, m_vFrames[FrameImageIndex].m_SubmitFence);
				if(UnusedFrameFenceStatus == VK_NOT_READY)
					continue;
				if(UnusedFrameFenceStatus != VK_SUCCESS)
				{
					const char *pCritErrorMsg = CheckVulkanCriticalError(UnusedFrameFenceStatus);
					if(pCritErrorMsg != nullptr)
						SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_SUBMIT_FAILED, "Checking unused frame fence failed.", pCritErrorMsg);
					else
						SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_SUBMIT_FAILED, "Checking unused frame fence failed.");
					return false;
				}
				if(!PublishFramePixel(IdleFrame.m_Pixel) || !PublishTargetReadback(FrameImageIndex))
					return false;
				if(!Reclaim)
					continue;
				ReadFrameTimestampQuery(FrameImageIndex);
				ReadMemoryTimestampQuery(FrameImageIndex);
				ClearFrameData(FrameImageIndex);
				RecycleFrameStreams(FrameImageIndex);
				IdleFrame.m_InFlightFrame = 0;
			}
		}

		// 短时爆发结束后逐步释放未复用的页，避免集中销毁产生新的帧时间尖峰。
		if(m_CurFrame > 600 && (m_CurFrame & 15) == 0)
		{
			if(m_TargetTransfer.m_Buffer && !m_TargetReadback.Pending() && m_CurFrame - m_TargetReadbackFrame > 600)
				DestroyReadbackBuffer(m_TargetTransfer, m_CurImageIndex);
			for(auto &Stream : m_vFrameStreams)
				if(Stream.Trim(m_CurFrame - 600, 1))
					break;
		}

		// clear frame's memory data
		ClearFrameMemoryUsage();

		// clear frame
		if(!CheckVulkanResult(vkResetCommandBuffer(GetMainGraphicCommandBuffer(), 0), GFX_ERROR_TYPE_RENDER_RECORDING, "vkResetCommandBuffer failed."))
			return false;

		auto &CommandBuffer = GetMainGraphicCommandBuffer();
		VkCommandBufferBeginInfo BeginInfo{};
		BeginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		BeginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

		if(!CheckVulkanResult(vkBeginCommandBuffer(CommandBuffer, &BeginInfo), GFX_ERROR_TYPE_RENDER_RECORDING, "vkBeginCommandBuffer (frame) failed."))
			return false;
		BeginFrameTimestampQuery(CommandBuffer);
#if defined(QMCLIENT_TRACY_ENABLED)
		// 整帧 GPU 区：与 BeginFrameTimestampQuery 同起点，Execute 侧配对结束。
		if(m_pTracyVkCtx != nullptr && qm_tracy::Enabled() && m_pTracyGpuFrameScope == nullptr)
		{
			static constexpr tracy::SourceLocationData s_GpuFrameLoc{"GpuFrame", "", __FILE__, __LINE__, 0};
			m_pTracyGpuFrameScope = new tracy::VkCtxScope(m_pTracyVkCtx, &s_GpuFrameLoc, CommandBuffer, true);
		}
#endif

		BeginSwapRenderPass(m_VKRenderPass);
		for(size_t RenderThreadIndex = 1; RenderThreadIndex < m_vDrawCommandStates.size(); ++RenderThreadIndex)
			ResetDrawCommandState(RenderThreadIndex);

		m_FramePrepared = true;
		return true;
	}

	void UploadStagingBuffers()
	{
		if(!m_vNonFlushedStagingBufferRange.empty())
		{
			FlushMergedMappedMemoryRanges(m_vNonFlushedStagingBufferRange, false);

			m_vNonFlushedStagingBufferRange.clear();
		}
	}

	[[nodiscard]] bool PureMemoryFrame()
	{
		// 提交传输命令前，先把非一致性 staging 内存中的写入刷给 GPU。
		UploadStagingBuffers();
		if(m_HasError || !ExecuteMemoryCommandBuffer())
			return false;

		// 暂停期间没有图形提交，只归还未提交的临时页，上一帧的图像可能仍在途。
		for(auto &Stream : m_vFrameStreams)
			Stream.DiscardRecording();
		ClearFrameMemoryUsage();

		return true;
	}

	[[nodiscard]] bool NextFrame(const CCommandBuffer::SCommand_TrySwapAndReadPixel *pPixel = nullptr, CFramePixelRequest Sample = {}, bool Screenshot = false)
	{
		if(!m_RenderingPaused)
		{
			bool Presented = false;
			if(!WaitFrame(pPixel, Sample, Screenshot, &Presented))
				return false;
			if(Presented)
				MarkFramePresented();
			// 下一帧的 swapchain 获取与 fence 等待延后到下一份命令缓冲
			// 真正开始录制时执行，避免在交换命令尾部阻塞图形线程，
			// 让主线程可以先把下一帧命令缓冲交进来。
			m_FramePrepared = false;
		}
		// else only execute the memory command buffer
		else
		{
			if(!PureMemoryFrame())
				return false;
			if(std::exchange(m_RetryAcquireNextFrame, false))
				m_RenderingPaused = false;
		}

		return true;
	}

	/************************
	 * TEXTURES
	 ************************/

	size_t VulkanFormatToPixelSize(VkFormat Format)
	{
		if(Format == VK_FORMAT_R8G8B8_UNORM)
			return 3;
		else if(Format == VK_FORMAT_R8G8B8A8_UNORM)
			return 4;
		else if(Format == VK_FORMAT_R8_UNORM)
			return 1;
		else if(Format == VK_FORMAT_R8G8_UNORM)
			return 2;
		return 4;
	}

	[[nodiscard]] bool TextureDataSize(size_t Width, size_t Height, size_t Depth, size_t PixelSize, size_t &DataSize) const
	{
		if(Width == 0 || Height == 0 || Depth == 0 || PixelSize == 0)
		{
			DataSize = 0;
			return false;
		}
		if(Width > std::numeric_limits<size_t>::max() / Height)
		{
			DataSize = 0;
			return false;
		}
		const size_t PlaneSize = Width * Height;
		if(PlaneSize > std::numeric_limits<size_t>::max() / Depth)
		{
			DataSize = 0;
			return false;
		}
		const size_t PixelCount = PlaneSize * Depth;
		if(PixelCount > std::numeric_limits<size_t>::max() / PixelSize)
		{
			DataSize = 0;
			return false;
		}
		DataSize = PixelCount * PixelSize;
		return true;
	}

	[[nodiscard]] bool UpdateTexture(size_t TextureSlot, VkFormat Format, const uint8_t *pData, int64_t XOff, int64_t YOff, size_t Width, size_t Height)
	{
		size_t ImageSize = 0;
		if(!TextureDataSize(Width, Height, 1, VulkanFormatToPixelSize(Format), ImageSize))
			return false;
		SMemoryBlock<STAGING_BUFFER_IMAGE_CACHE_ID> StagingBuffer;
		CGraphicsUploadData<uint8_t> pResized;

		auto &Tex = m_vTextures[TextureSlot];

		if(Tex.m_RescaleCount > 0)
		{
			const size_t OldWidth = Width;
			const size_t OldHeight = Height;
			for(uint32_t i = 0; i < Tex.m_RescaleCount; ++i)
			{
				Width >>= 1;
				Height >>= 1;

				XOff /= 2;
				YOff /= 2;
			}

			pResized.reset(ResizeImage(pData, OldWidth, OldHeight, Width, Height, VulkanFormatToPixelSize(Format)));
			pData = pResized.get();
			if(pData == nullptr)
				return false;
		}

		if(!TextureDataSize(Width, Height, 1, VulkanFormatToPixelSize(Format), ImageSize) ||
			!GetStagingBufferImage(StagingBuffer, pData, ImageSize))
			return false;

		bool Success = ImageBarrier(Tex.m_Img, 0, Tex.m_MipMapCount, 0, 1, Format, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) &&
			       CopyBufferToImage(StagingBuffer.m_Buffer, StagingBuffer.m_HeapData.m_OffsetToAlign, Tex.m_Img, XOff, YOff, Width, Height, 1);

		if(Success && Tex.m_MipMapCount > 1)
		{
			Success = BuildMipmaps(Tex.m_Img, Format, Width, Height, 1, Tex.m_MipMapCount);
		}
		else if(Success)
		{
			Success = ImageBarrier(Tex.m_Img, 0, 1, 0, 1, Format, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		}

		UploadAndFreeStagingImageMemBlock(StagingBuffer);
		return Success;
	}

	[[nodiscard]] bool CreateTextureCMD(
		int Slot,
		int Width,
		int Height,
		VkFormat Format,
		VkFormat StoreFormat,
		int Flags,
		CGraphicsUploadData<uint8_t> &pData)
	{
		size_t ImageIndex = (size_t)Slot;
		const size_t PixelSize = VulkanFormatToPixelSize(Format);

		while(ImageIndex >= m_vTextures.size())
		{
			m_vTextures.resize((m_vTextures.size() * 2) + 1);
		}

		// resample if needed
		uint32_t RescaleCount = 0;
		if((size_t)Width > m_MaxTextureSize || (size_t)Height > m_MaxTextureSize)
		{
			const size_t OldWidth = Width;
			const size_t OldHeight = Height;
			do
			{
				Width >>= 1;
				Height >>= 1;
				++RescaleCount;
			} while((size_t)Width > m_MaxTextureSize || (size_t)Height > m_MaxTextureSize);

			pData.reset(ResizeImage(pData.get(), OldWidth, OldHeight, Width, Height, PixelSize));
			if(pData == nullptr)
				return false;
		}

		bool Requires2DTexture = (Flags & TextureFlag::NO_2D_TEXTURE) == 0;
		bool Requires2DTextureArray = (Flags & TextureFlag::TO_2D_ARRAY_TEXTURE) != 0;
		bool RequiresMipMaps = (Flags & TextureFlag::NO_MIPMAPS) == 0;
		size_t MipMapLevelCount = 1;
		if(RequiresMipMaps)
		{
			VkExtent3D ImgSize{(uint32_t)Width, (uint32_t)Height, 1};
			MipMapLevelCount = ImageMipLevelCount(ImgSize);
			if(!m_OptimalRGBAImageBlitting)
				MipMapLevelCount = 1;
		}

		CTexture &Texture = m_vTextures[ImageIndex];

		Texture.m_Width = Width;
		Texture.m_Height = Height;
		Texture.m_RescaleCount = RescaleCount;
		Texture.m_MipMapCount = MipMapLevelCount;

		if(Requires2DTexture)
		{
			if(!CreateTextureImage(Texture.m_Img, Texture.m_ImgMem, pData.get(), Format, Width, Height, PixelSize, MipMapLevelCount, false))
				return false;
			Texture.m_ImgView = CreateImageView(Texture.m_Img, Format, VK_IMAGE_VIEW_TYPE_2D, 1, MipMapLevelCount, VK_IMAGE_ASPECT_COLOR_BIT,
				(Flags & (TextureFlag::ALPHA_MASK | TextureFlag::GRAY_ALPHA_MASK)) != 0);
			if(Texture.m_ImgView == VK_NULL_HANDLE)
			{
				SetError(GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Creating the texture image view failed.");
				return false;
			}
			VkSampler ImgSampler = GetTextureSampler(SUPPORTED_SAMPLER_TYPE_REPEAT);
			Texture.m_aSamplers[0] = ImgSampler;
			ImgSampler = GetTextureSampler(SUPPORTED_SAMPLER_TYPE_CLAMP_TO_EDGE);
			Texture.m_aSamplers[1] = ImgSampler;

			if(!CreateNewTexturedStandardDescriptorSets(ImageIndex, 0))
				return false;
			if(!CreateNewTexturedStandardDescriptorSets(ImageIndex, 1))
				return false;
		}

		if(Requires2DTextureArray)
		{
			int ConvertWidth = Width;
			int ConvertHeight = Height;

			if(ConvertWidth == 0 || (ConvertWidth % 16) != 0 || ConvertHeight == 0 || (ConvertHeight % 16) != 0)
			{
				dbg_msg("vulkan", "3D/2D array texture was resized");
				int NewWidth = std::max<int>(HighestBit(ConvertWidth), 16);
				int NewHeight = std::max<int>(HighestBit(ConvertHeight), 16);
				CGraphicsUploadData<uint8_t> pNewTexData(ResizeImage(pData.get(), ConvertWidth, ConvertHeight, NewWidth, NewHeight, PixelSize));

				ConvertWidth = NewWidth;
				ConvertHeight = NewHeight;

				pData = std::move(pNewTexData);
				if(pData == nullptr)
					return false;
			}

			const size_t ImageDepth2DArray = (size_t)16 * 16;
			VkExtent3D ImgSize{(uint32_t)(ConvertWidth / 16), (uint32_t)(ConvertHeight / 16), 1};
			if(RequiresMipMaps)
			{
				MipMapLevelCount = ImageMipLevelCount(ImgSize);
				if(!m_OptimalRGBAImageBlitting)
					MipMapLevelCount = 1;
			}

			if(!CreateTextureImage(Texture.m_Img3D, Texture.m_Img3DMem, pData.get(), Format, ConvertWidth, ConvertHeight, PixelSize, MipMapLevelCount, true))
			{
				return false;
			}
			Texture.m_Img3DView = CreateTextureImageView(Texture.m_Img3D, Format, VK_IMAGE_VIEW_TYPE_2D_ARRAY, ImageDepth2DArray, MipMapLevelCount);
			if(Texture.m_Img3DView == VK_NULL_HANDLE)
			{
				SetError(GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Creating the array texture image view failed.");
				return false;
			}
			VkSampler ImgSampler = GetTextureSampler(SUPPORTED_SAMPLER_TYPE_2D_TEXTURE_ARRAY);
			Texture.m_Sampler3D = ImgSampler;

			if(!CreateNew3DTexturedStandardDescriptorSets(ImageIndex))
			{
				return false;
			}
		}
		return true;
	}

	[[nodiscard]] bool BuildMipmaps(VkImage Image, VkFormat ImageFormat, size_t Width, size_t Height, size_t Depth, size_t MipMapLevelCount)
	{
		VkCommandBuffer *pMemCommandBuffer;
		if(!GetMemoryCommandBuffer(pMemCommandBuffer))
			return false;
		auto &MemCommandBuffer = *pMemCommandBuffer;

		VkImageMemoryBarrier Barrier{};
		Barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		Barrier.image = Image;
		Barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		Barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		Barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		Barrier.subresourceRange.levelCount = 1;
		Barrier.subresourceRange.baseArrayLayer = 0;
		Barrier.subresourceRange.layerCount = Depth;

		int32_t TmpMipWidth = (int32_t)Width;
		int32_t TmpMipHeight = (int32_t)Height;

		for(size_t i = 1; i < MipMapLevelCount; ++i)
		{
			Barrier.subresourceRange.baseMipLevel = i - 1;
			Barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			Barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			Barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			Barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

			RecordBarrier(0, 0, 1);
			vkCmdPipelineBarrier(MemCommandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &Barrier);

			VkImageBlit Blit{};
			Blit.srcOffsets[0] = {0, 0, 0};
			Blit.srcOffsets[1] = {TmpMipWidth, TmpMipHeight, 1};
			Blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			Blit.srcSubresource.mipLevel = i - 1;
			Blit.srcSubresource.baseArrayLayer = 0;
			Blit.srcSubresource.layerCount = Depth;
			Blit.dstOffsets[0] = {0, 0, 0};
			Blit.dstOffsets[1] = {TmpMipWidth > 1 ? TmpMipWidth / 2 : 1, TmpMipHeight > 1 ? TmpMipHeight / 2 : 1, 1};
			Blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			Blit.dstSubresource.mipLevel = i;
			Blit.dstSubresource.baseArrayLayer = 0;
			Blit.dstSubresource.layerCount = Depth;

			vkCmdBlitImage(MemCommandBuffer,
				Image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				Image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				1, &Blit,
				m_AllowsLinearBlitting ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);

			Barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			Barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			Barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			Barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

			RecordBarrier(0, 0, 1);
			vkCmdPipelineBarrier(MemCommandBuffer,
				VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
				0, nullptr,
				0, nullptr,
				1, &Barrier);

			if(TmpMipWidth > 1)
				TmpMipWidth /= 2;
			if(TmpMipHeight > 1)
				TmpMipHeight /= 2;
		}

		Barrier.subresourceRange.baseMipLevel = MipMapLevelCount - 1;
		Barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		Barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		Barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		Barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

		RecordBarrier(0, 0, 1);
		vkCmdPipelineBarrier(MemCommandBuffer,
			VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
			0, nullptr,
			0, nullptr,
			1, &Barrier);

		return true;
	}

	[[nodiscard]] bool CreateTextureImage(VkImage &NewImage, SMemoryImageBlock<IMAGE_BUFFER_CACHE_ID> &NewImgMem, uint8_t *pData, VkFormat Format, int SourceWidth, int SourceHeight, size_t PixelSize, size_t MipMapLevelCount, bool TileArray)
	{
		size_t ImageSize;
		if(!TextureDataSize(SourceWidth, SourceHeight, 1, PixelSize, ImageSize))
			return false;

		SMemoryBlock<STAGING_BUFFER_IMAGE_CACHE_ID> StagingBuffer;
		if(!GetStagingBufferImage(StagingBuffer, TileArray ? nullptr : pData, ImageSize))
			return false;
		int Width = SourceWidth;
		int Height = SourceHeight;
		const size_t Depth = TileArray ? 16 * 16 : 1;
		if(TileArray)
			Texture2DTo3D(pData, SourceWidth, SourceHeight, PixelSize, 16, 16, static_cast<uint8_t *>(StagingBuffer.m_pMappedBuffer), Width, Height);
		UploadAndFreeStagingImageMemBlock(StagingBuffer);

		VkFormat ImgFormat = Format;

		if(!CreateImage(Width, Height, Depth, MipMapLevelCount, ImgFormat, VK_IMAGE_TILING_OPTIMAL, NewImage, NewImgMem))
			return false;

		if(!ImageBarrier(NewImage, 0, MipMapLevelCount, 0, Depth, ImgFormat, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL))
			return false;
		if(!CopyBufferToImage(StagingBuffer.m_Buffer, StagingBuffer.m_HeapData.m_OffsetToAlign, NewImage, 0, 0, static_cast<uint32_t>(Width), static_cast<uint32_t>(Height), Depth))
			return false;

		if(MipMapLevelCount > 1)
		{
			if(!BuildMipmaps(NewImage, ImgFormat, Width, Height, Depth, MipMapLevelCount))
				return false;
		}
		else
		{
			if(!ImageBarrier(NewImage, 0, 1, 0, Depth, ImgFormat, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL))
				return false;
		}

		return true;
	}

	VkImageView CreateTextureImageView(VkImage TexImage, VkFormat ImgFormat, VkImageViewType ViewType, size_t Depth, size_t MipMapLevelCount)
	{
		return CreateImageView(TexImage, ImgFormat, ViewType, Depth, MipMapLevelCount);
	}

	[[nodiscard]] bool CreateTextureSamplersImpl(VkSampler &CreatedSampler, VkSamplerAddressMode AddrModeU, VkSamplerAddressMode AddrModeV, VkSamplerAddressMode AddrModeW)
	{
		VkSamplerCreateInfo SamplerInfo{};
		SamplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
		SamplerInfo.magFilter = VK_FILTER_LINEAR;
		SamplerInfo.minFilter = VK_FILTER_LINEAR;
		SamplerInfo.addressModeU = AddrModeU;
		SamplerInfo.addressModeV = AddrModeV;
		SamplerInfo.addressModeW = AddrModeW;
		SamplerInfo.anisotropyEnable = m_SamplerAnisotropyEnabled ? VK_TRUE : VK_FALSE;
		SamplerInfo.maxAnisotropy = m_SamplerAnisotropyEnabled ? std::min(16.0f, static_cast<float>(m_MaxSamplerAnisotropy)) : 1.0f;
		SamplerInfo.borderColor = VK_BORDER_COLOR_INT_OPAQUE_BLACK;
		SamplerInfo.unnormalizedCoordinates = VK_FALSE;
		SamplerInfo.compareEnable = VK_FALSE;
		SamplerInfo.compareOp = VK_COMPARE_OP_ALWAYS;
		SamplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
		SamplerInfo.mipLodBias = (m_GlobalTextureLodBIAS / 1000.0f);
		SamplerInfo.minLod = -1000;
		SamplerInfo.maxLod = 1000;

		if(vkCreateSampler(m_VKDevice, &SamplerInfo, nullptr, &CreatedSampler) != VK_SUCCESS)
		{
			dbg_msg("vulkan", "failed to create texture sampler!");
			return false;
		}
		return true;
	}

	[[nodiscard]] bool CreateTextureSamplers()
	{
		bool Ret = true;
		Ret &= CreateTextureSamplersImpl(m_aSamplers[SUPPORTED_SAMPLER_TYPE_REPEAT], VkSamplerAddressMode::VK_SAMPLER_ADDRESS_MODE_REPEAT, VkSamplerAddressMode::VK_SAMPLER_ADDRESS_MODE_REPEAT, VkSamplerAddressMode::VK_SAMPLER_ADDRESS_MODE_REPEAT);
		Ret &= CreateTextureSamplersImpl(m_aSamplers[SUPPORTED_SAMPLER_TYPE_CLAMP_TO_EDGE], VkSamplerAddressMode::VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VkSamplerAddressMode::VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VkSamplerAddressMode::VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
		Ret &= CreateTextureSamplersImpl(m_aSamplers[SUPPORTED_SAMPLER_TYPE_2D_TEXTURE_ARRAY], VkSamplerAddressMode::VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VkSamplerAddressMode::VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VkSamplerAddressMode::VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT);
		return Ret;
	}

	void DestroyTextureSamplers()
	{
		for(auto &Sampler : m_aSamplers)
		{
			if(Sampler != VK_NULL_HANDLE)
				vkDestroySampler(m_VKDevice, Sampler, nullptr);
			Sampler = VK_NULL_HANDLE;
		}
	}

	VkSampler GetTextureSampler(ESupportedSamplerTypes SamplerType)
	{
		return m_aSamplers[SamplerType];
	}

	VkImageView CreateImageView(VkImage Image, VkFormat Format, VkImageViewType ViewType, size_t Depth, size_t MipMapLevelCount, VkImageAspectFlags AspectMask = VK_IMAGE_ASPECT_COLOR_BIT, bool Mask = false)
	{
		VkImageViewCreateInfo ViewCreateInfo{};
		ViewCreateInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		ViewCreateInfo.image = Image;
		ViewCreateInfo.viewType = ViewType;
		ViewCreateInfo.format = Format;
		if(Mask)
		{
			const bool Shaded = Format == VK_FORMAT_R8G8_UNORM;
			const auto Gray = Shaded ? VK_COMPONENT_SWIZZLE_R : VK_COMPONENT_SWIZZLE_ONE;
			ViewCreateInfo.components = {Gray, Gray, Gray, Shaded ? VK_COMPONENT_SWIZZLE_G : VK_COMPONENT_SWIZZLE_R};
		}
		ViewCreateInfo.subresourceRange.aspectMask = AspectMask;
		ViewCreateInfo.subresourceRange.baseMipLevel = 0;
		ViewCreateInfo.subresourceRange.levelCount = MipMapLevelCount;
		ViewCreateInfo.subresourceRange.baseArrayLayer = 0;
		ViewCreateInfo.subresourceRange.layerCount = Depth;

		VkImageView ImageView;
		if(vkCreateImageView(m_VKDevice, &ViewCreateInfo, nullptr, &ImageView) != VK_SUCCESS)
		{
			return VK_NULL_HANDLE;
		}

		return ImageView;
	}

	[[nodiscard]] bool CreateImage(uint32_t Width, uint32_t Height, uint32_t Depth, size_t MipMapLevelCount, VkFormat Format, VkImageTiling Tiling, VkImage &Image, SMemoryImageBlock<IMAGE_BUFFER_CACHE_ID> &ImageMemory, VkImageUsageFlags ImageUsage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VkSampleCountFlagBits SampleCount = VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM)
	{
		VkImageCreateInfo ImageInfo{};
		ImageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		ImageInfo.imageType = VK_IMAGE_TYPE_2D;
		ImageInfo.extent.width = Width;
		ImageInfo.extent.height = Height;
		ImageInfo.extent.depth = 1;
		ImageInfo.mipLevels = MipMapLevelCount;
		ImageInfo.arrayLayers = Depth;
		ImageInfo.format = Format;
		ImageInfo.tiling = Tiling;
		ImageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		ImageInfo.usage = ImageUsage;
		ImageInfo.samples = SampleCount == VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM ? ((ImageUsage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) == 0 ? VK_SAMPLE_COUNT_1_BIT : GetSampleCount()) : SampleCount;
		ImageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

		if(vkCreateImage(m_VKDevice, &ImageInfo, nullptr, &Image) != VK_SUCCESS)
		{
			dbg_msg("vulkan", "failed to create image!");
			Image = VK_NULL_HANDLE;
			return false;
		}

		VkMemoryRequirements MemRequirements;
		vkGetImageMemoryRequirements(m_VKDevice, Image, &MemRequirements);

		if(!GetImageMemory(ImageMemory, MemRequirements.size, MemRequirements.alignment, MemRequirements.memoryTypeBits))
		{
			vkDestroyImage(m_VKDevice, Image, nullptr);
			Image = VK_NULL_HANDLE;
			return false;
		}

		if(vkBindImageMemory(m_VKDevice, Image, ImageMemory.m_BufferMem.m_Mem, ImageMemory.m_HeapData.m_OffsetToAlign) != VK_SUCCESS)
		{
			FreeImageMemBlock(ImageMemory);
			vkDestroyImage(m_VKDevice, Image, nullptr);
			Image = VK_NULL_HANDLE;
			ImageMemory = {};
			return false;
		}

		return true;
	}

	[[nodiscard]] bool ImageBarrier(VkCommandBuffer CommandBuffer, const VkImage &Image, size_t MipMapBase, size_t MipMapCount, size_t LayerBase, size_t LayerCount, VkFormat Format, VkImageLayout OldLayout, VkImageLayout NewLayout)
	{
		VkImageMemoryBarrier Barrier{};
		Barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		Barrier.oldLayout = OldLayout;
		Barrier.newLayout = NewLayout;
		Barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		Barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		Barrier.image = Image;
		Barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		Barrier.subresourceRange.baseMipLevel = MipMapBase;
		Barrier.subresourceRange.levelCount = MipMapCount;
		Barrier.subresourceRange.baseArrayLayer = LayerBase;
		Barrier.subresourceRange.layerCount = LayerCount;

		VkPipelineStageFlags SourceStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
		VkPipelineStageFlags DestinationStage = VK_PIPELINE_STAGE_TRANSFER_BIT;

		if(OldLayout == VK_IMAGE_LAYOUT_UNDEFINED && NewLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
		{
			Barrier.srcAccessMask = 0;
			Barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

			SourceStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
			DestinationStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
		}
		else if(OldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && NewLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
		{
			Barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			Barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

			SourceStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
			DestinationStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
		}
		else if(OldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && NewLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
		{
			Barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
			Barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

			SourceStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
			DestinationStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
		}
		else if(OldLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL && NewLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR)
		{
			Barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			Barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;

			SourceStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
			DestinationStage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
		}
		else if(OldLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR && NewLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
		{
			Barrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT;
			Barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

			SourceStage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
			DestinationStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
		}
		else if(OldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && NewLayout == VK_IMAGE_LAYOUT_GENERAL)
		{
			// 读回图每次都被完全覆盖，提交 fence 完成后由 CPU 读取。
			Barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			Barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;

			SourceStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
			DestinationStage = VK_PIPELINE_STAGE_HOST_BIT;
		}
		else if(OldLayout == VK_IMAGE_LAYOUT_UNDEFINED && NewLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
		{
			Barrier.srcAccessMask = 0;
			Barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

			SourceStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
			DestinationStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		}
		else if(OldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && NewLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
		{
			Barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
			Barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

			SourceStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
			DestinationStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		}
		else if(OldLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL && NewLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
		{
			Barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
			Barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

			SourceStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
			DestinationStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
		}
		else if(OldLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL && NewLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
		{
			Barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
			Barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

			SourceStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
			DestinationStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
		}
		else if(OldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && NewLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
		{
			// 目标可能刚由离屏 pass 写出、交换链捕获复制，或被后续合成采样。
			Barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
			Barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

			SourceStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
			DestinationStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
		}
		else if(OldLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL && NewLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
		{
			Barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			Barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

			SourceStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
			DestinationStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
		}
		else
		{
			dbg_msg("vulkan", "unsupported layout transition!");
		}

		RecordBarrier(0, 0, 1);
		vkCmdPipelineBarrier(
			CommandBuffer,
			SourceStage, DestinationStage,
			0,
			0, nullptr,
			0, nullptr,
			1, &Barrier);

		return true;
	}

	[[nodiscard]] bool ImageBarrier(const VkImage &Image, size_t MipMapBase, size_t MipMapCount, size_t LayerBase, size_t LayerCount, VkFormat Format, VkImageLayout OldLayout, VkImageLayout NewLayout)
	{
		VkCommandBuffer *pMemCommandBuffer;
		if(!GetMemoryCommandBuffer(pMemCommandBuffer))
			return false;
		return ImageBarrier(*pMemCommandBuffer, Image, MipMapBase, MipMapCount, LayerBase, LayerCount, Format, OldLayout, NewLayout);
	}

	[[nodiscard]] bool CopyBufferToImage(VkBuffer Buffer, VkDeviceSize BufferOffset, VkImage Image, int32_t X, int32_t Y, uint32_t Width, uint32_t Height, size_t Depth)
	{
		VkCommandBuffer *pCommandBuffer;
		if(!GetMemoryCommandBuffer(pCommandBuffer))
			return false;
		auto &CommandBuffer = *pCommandBuffer;

		VkBufferImageCopy Region{};
		Region.bufferOffset = BufferOffset;
		Region.bufferRowLength = 0;
		Region.bufferImageHeight = 0;
		Region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		Region.imageSubresource.mipLevel = 0;
		Region.imageSubresource.baseArrayLayer = 0;
		Region.imageSubresource.layerCount = Depth;
		Region.imageOffset = {X, Y, 0};
		Region.imageExtent = {
			Width,
			Height,
			1};

		vkCmdCopyBufferToImage(CommandBuffer, Buffer, Image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &Region);

		return true;
	}

	/************************
	 * BUFFERS
	 ************************/

	[[nodiscard]] bool CreateBufferObject(size_t BufferIndex, const void *pUploadData, VkDeviceSize BufferDataSize, bool IsOneFrameBuffer)
	{
		while(BufferIndex >= m_vBufferObjects.size())
		{
			m_vBufferObjects.resize((m_vBufferObjects.size() * 2) + 1);
		}
		auto &BufferObject = m_vBufferObjects[BufferIndex];

		VkBuffer VertexBuffer;
		size_t BufferOffset = 0;
		if(!IsOneFrameBuffer)
		{
			SMemoryBlock<VERTEX_BUFFER_CACHE_ID> Mem;
			if(!GetVertexBuffer(Mem, BufferDataSize))
				return false;
			VertexBuffer = Mem.m_Buffer;
			BufferOffset = Mem.m_HeapData.m_OffsetToAlign;
			if(!QueueBufferUpload(VertexBuffer, BufferOffset, pUploadData, BufferDataSize, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT, false))
			{
				FreeVertexMemBlock(Mem);
				return false;
			}
			BufferObject.m_BufferObject.m_Mem = Mem;
		}
		else
		{
			const auto *pBlock = ReserveStream(MAIN_THREAD_INDEX, 0, BufferDataSize, BufferOffset);
			if(!pBlock)
				return false;
			VertexBuffer = pBlock->m_Buffer;
			if(pUploadData)
				mem_copy(pBlock->m_pMappedBufferData + BufferOffset, pUploadData, BufferDataSize);
			else
				mem_zero(pBlock->m_pMappedBufferData + BufferOffset, BufferDataSize);
		}
		BufferObject.m_IsStreamedBuffer = IsOneFrameBuffer;
		BufferObject.m_CurBuffer = VertexBuffer;
		BufferObject.m_CurBufferOffset = BufferOffset;

		return true;
	}

	void DeleteBufferObject(size_t BufferIndex)
	{
		auto &BufferObject = m_vBufferObjects[BufferIndex];
		if(!BufferObject.m_IsStreamedBuffer)
		{
			FreeVertexMemBlock(BufferObject.m_BufferObject.m_Mem);
		}
		BufferObject = {};
	}


	/************************
	 * RENDER STATES
	 ************************/

	void GetStateMatrix(const CCommandBuffer::SState &State, std::array<float, (size_t)4 * 2> &Matrix)
	{
		const vec4 Transform = State.ScreenTransform();
		Matrix = {Transform.x, 0, 0, Transform.y, 0, 0, Transform.z, Transform.w};
	}

	[[nodiscard]] bool GetIsTextured(const CCommandBuffer::SState &State)
	{
		return State.m_Texture != -1;
	}

	size_t GetAddressModeIndex(const CCommandBuffer::SState &State)
	{
		switch(State.m_WrapMode)
		{
		case EWrapMode::REPEAT:
			return VULKAN_BACKEND_ADDRESS_MODE_REPEAT;
		case EWrapMode::CLAMP:
			return VULKAN_BACKEND_ADDRESS_MODE_CLAMP_EDGES;
		default:
			dbg_assert_failed("Invalid wrap mode: %d", (int)State.m_WrapMode);
		};
	}

	size_t GetBlendModeIndex(const CCommandBuffer::SState &State)
	{
		switch(State.m_BlendMode)
		{
		case EBlendMode::NONE:
			return VULKAN_BACKEND_BLEND_MODE_NONE;
		case EBlendMode::ALPHA:
			return VULKAN_BACKEND_BLEND_MODE_ALPHA;
		case EBlendMode::ADDITIVE:
			return VULKAN_BACKEND_BLEND_MODE_ADDITATIVE;
		default:
			dbg_assert_failed("Invalid blend mode: %d", (int)State.m_BlendMode);
		};
	}

	size_t GetDynamicModeIndexFromState(const CCommandBuffer::SState &State) const
	{
		return (State.m_ClipEnable || m_HasDynamicViewport || m_VKSwapImgAndViewportExtent.m_HasForcedViewport) ? VULKAN_BACKEND_CLIP_MODE_DYNAMIC_SCISSOR_AND_VIEWPORT : VULKAN_BACKEND_CLIP_MODE_NONE;
	}

	size_t GetDynamicModeIndexFromExecBuffer(const SRenderCommandExecuteBuffer &ExecBuffer)
	{
		return (ExecBuffer.m_HasDynamicState) ? VULKAN_BACKEND_CLIP_MODE_DYNAMIC_SCISSOR_AND_VIEWPORT : VULKAN_BACKEND_CLIP_MODE_NONE;
	}

	VkPipeline &GetPipeline(SPipelineContainer &Container, bool IsTextured, size_t BlendModeIndex, size_t DynamicIndex)
	{
		return SelectQmVulkanPipeline(m_RenderTargetActive, Container.m_RenderTargetOnly,
			Container.m_aaaPipelines[BlendModeIndex][DynamicIndex][(size_t)IsTextured],
			Container.m_aaaRenderTargetPipelines[BlendModeIndex][DynamicIndex][(size_t)IsTextured]);
	}

	VkPipelineLayout &GetPipeLayout(SPipelineContainer &Container, bool IsTextured, size_t BlendModeIndex, size_t DynamicIndex)
	{
		return Container.m_aaaPipelineLayouts[BlendModeIndex][DynamicIndex][(size_t)IsTextured];
	}

	VkPipelineLayout &GetStandardPipeLayout(bool IsLineGeometry, bool IsTextured, size_t BlendModeIndex, size_t DynamicIndex)
	{
		if(IsLineGeometry)
			return GetPipeLayout(m_StandardLinePipeline, IsTextured, BlendModeIndex, DynamicIndex);
		else
			return GetPipeLayout(m_StandardPipeline, IsTextured, BlendModeIndex, DynamicIndex);
	}

	VkPipeline &GetStandardPipe(bool IsLineGeometry, bool IsTextured, size_t BlendModeIndex, size_t DynamicIndex)
	{
		if(IsLineGeometry)
			return GetPipeline(m_StandardLinePipeline, IsTextured, BlendModeIndex, DynamicIndex);
		else
			return GetPipeline(m_StandardPipeline, IsTextured, BlendModeIndex, DynamicIndex);
	}

	VkPipelineLayout &GetTileLayerPipeLayout(bool IsBorder, bool IsTextured, size_t BlendModeIndex, size_t DynamicIndex)
	{
		if(!IsBorder)
			return GetPipeLayout(m_TilePipeline, IsTextured, BlendModeIndex, DynamicIndex);
		else
			return GetPipeLayout(m_TileBorderPipeline, IsTextured, BlendModeIndex, DynamicIndex);
	}

	VkPipeline &GetTileLayerPipe(bool IsBorder, bool IsTextured, size_t BlendModeIndex, size_t DynamicIndex)
	{
		if(!IsBorder)
			return GetPipeline(m_TilePipeline, IsTextured, BlendModeIndex, DynamicIndex);
		else
			return GetPipeline(m_TileBorderPipeline, IsTextured, BlendModeIndex, DynamicIndex);
	}

	void GetStateIndices(const SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SState &State, bool &IsTextured, size_t &BlendModeIndex, size_t &DynamicIndex, size_t &AddressModeIndex)
	{
		IsTextured = GetIsTextured(State);
		AddressModeIndex = GetAddressModeIndex(State);
		BlendModeIndex = GetBlendModeIndex(State);
		DynamicIndex = GetDynamicModeIndexFromExecBuffer(ExecBuffer);
	}

	void ExecBufferFillDynamicStates(const CCommandBuffer::SState &State, SRenderCommandExecuteBuffer &ExecBuffer)
	{
		// Workaround for a bug in molten-vk: https://github.com/KhronosGroup/MoltenVK/issues/2304
#ifdef CONF_PLATFORM_MACOS
		auto HasDynamicState = true;
#else
		size_t DynamicStateIndex = GetDynamicModeIndexFromState(State);
		auto HasDynamicState = DynamicStateIndex == VULKAN_BACKEND_CLIP_MODE_DYNAMIC_SCISSOR_AND_VIEWPORT;
#endif

		if(HasDynamicState)
		{
			VkViewport Viewport;
			if(m_HasDynamicViewport)
			{
				Viewport.x = (float)m_DynamicViewportOffset.x;
				Viewport.y = (float)m_DynamicViewportOffset.y;
				Viewport.width = (float)m_DynamicViewportSize.width;
				Viewport.height = (float)m_DynamicViewportSize.height;
				Viewport.minDepth = 0.0f;
				Viewport.maxDepth = 1.0f;
			}
			// else check if there is a forced viewport
			else if(m_VKSwapImgAndViewportExtent.m_HasForcedViewport)
			{
				Viewport.x = 0.0f;
				Viewport.y = 0.0f;
				Viewport.width = (float)m_VKSwapImgAndViewportExtent.m_ForcedViewport.width;
				Viewport.height = (float)m_VKSwapImgAndViewportExtent.m_ForcedViewport.height;
				Viewport.minDepth = 0.0f;
				Viewport.maxDepth = 1.0f;
			}
			else
			{
				Viewport.x = 0.0f;
				Viewport.y = 0.0f;
				Viewport.width = (float)m_VKSwapImgAndViewportExtent.m_SwapImageViewport.width;
				Viewport.height = (float)m_VKSwapImgAndViewportExtent.m_SwapImageViewport.height;
				Viewport.minDepth = 0.0f;
				Viewport.maxDepth = 1.0f;
			}

			VkRect2D Scissor;
			// convert from OGL to vulkan clip

			// the scissor always assumes the presented viewport, because the front-end keeps the calculation
			// for the forced viewport in sync
			auto ScissorViewport = m_VKSwapImgAndViewportExtent.GetPresentedImageViewport();
			if(m_RenderTargetActive)
			{
				const auto &Target = m_vRenderTargets[m_ActiveRenderTargetId];
				const auto Clip = State.m_ClipEnable ? render_target_geometry::MapScreenClip(State.m_ClipX, State.m_ClipY, State.m_ClipW, State.m_ClipH,
									       ScissorViewport.width, ScissorViewport.height, Target.m_Width, Target.m_Height) :
								       render_target_geometry::SClipRect{0, 0, (int)Target.m_Width, (int)Target.m_Height};
				Scissor.offset = {Clip.m_X, Clip.m_Y};
				Scissor.extent = {(uint32_t)Clip.m_W, (uint32_t)Clip.m_H};
			}
			else
			{
				if(State.m_ClipEnable)
				{
					int32_t ScissorY = (int32_t)ScissorViewport.height - ((int32_t)State.m_ClipY + (int32_t)State.m_ClipH);
					uint32_t ScissorH = (int32_t)State.m_ClipH;
					Scissor.offset = {(int32_t)State.m_ClipX, ScissorY};
					Scissor.extent = {(uint32_t)State.m_ClipW, ScissorH};
				}
				else
				{
					Scissor.offset = {0, 0};
					Scissor.extent = {ScissorViewport.width, ScissorViewport.height};
				}

				// if there is a dynamic viewport make sure the scissor data is scaled down to that
				if(m_HasDynamicViewport)
				{
					if(ScissorViewport.width > 0 && ScissorViewport.height > 0)
					{
						Scissor.offset.x = (int32_t)(((float)Scissor.offset.x / (float)ScissorViewport.width) * (float)m_DynamicViewportSize.width) + m_DynamicViewportOffset.x;
						Scissor.offset.y = (int32_t)(((float)Scissor.offset.y / (float)ScissorViewport.height) * (float)m_DynamicViewportSize.height) + m_DynamicViewportOffset.y;
						Scissor.extent.width = (uint32_t)(((float)Scissor.extent.width / (float)ScissorViewport.width) * (float)m_DynamicViewportSize.width);
						Scissor.extent.height = (uint32_t)(((float)Scissor.extent.height / (float)ScissorViewport.height) * (float)m_DynamicViewportSize.height);
					}
					else
					{
						Scissor.offset = m_DynamicViewportOffset;
						Scissor.extent = m_DynamicViewportSize;
					}
				}
			}

			Viewport.x = std::clamp(Viewport.x, 0.0f, std::numeric_limits<decltype(Viewport.x)>::max());
			Viewport.y = std::clamp(Viewport.y, 0.0f, std::numeric_limits<decltype(Viewport.y)>::max());

			Scissor.offset.x = std::clamp(Scissor.offset.x, 0, std::numeric_limits<decltype(Scissor.offset.x)>::max());
			Scissor.offset.y = std::clamp(Scissor.offset.y, 0, std::numeric_limits<decltype(Scissor.offset.y)>::max());

			ExecBuffer.m_HasDynamicState = true;
			ExecBuffer.m_Viewport = Viewport;
			ExecBuffer.m_Scissor = Scissor;
		}
		else
		{
			ExecBuffer.m_HasDynamicState = false;
		}
	}

	static bool ViewportsEqual(const VkViewport &Left, const VkViewport &Right)
	{
		return Left.x == Right.x &&
		       Left.y == Right.y &&
		       Left.width == Right.width &&
		       Left.height == Right.height &&
		       Left.minDepth == Right.minDepth &&
		       Left.maxDepth == Right.maxDepth;
	}

	static bool ScissorsEqual(const VkRect2D &Left, const VkRect2D &Right)
	{
		return Left.offset.x == Right.offset.x &&
		       Left.offset.y == Right.offset.y &&
		       Left.extent.width == Right.extent.width &&
		       Left.extent.height == Right.extent.height;
	}

	void BindPipeline(size_t RenderThreadIndex, VkCommandBuffer CommandBuffer, const SRenderCommandExecuteBuffer &ExecBuffer, VkPipeline BindingPipe)
	{
		auto &Stats = DrawProfileStats(RenderThreadIndex);
		auto &State = m_vDrawCommandStates[RenderThreadIndex];
		if(State.m_Pipeline != BindingPipe)
		{
			vkCmdBindPipeline(CommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, BindingPipe);
			State.m_Pipeline = BindingPipe;
			++Stats.m_PipelineBinds;
		}
		else
			++Stats.m_PipelineBindSkips;

		if(!ExecBuffer.m_HasDynamicState)
		{
			// 静态管线会使此前写入的动态视口和裁剪框失效。
			State.m_HasDynamicViewportScissor = false;
			return;
		}
		const bool SetViewport = !State.m_HasDynamicViewportScissor || !ViewportsEqual(State.m_Viewport, ExecBuffer.m_Viewport);
		const bool SetScissor = !State.m_HasDynamicViewportScissor || !ScissorsEqual(State.m_Scissor, ExecBuffer.m_Scissor);
		if(SetViewport)
		{
			vkCmdSetViewport(CommandBuffer, 0, 1, &ExecBuffer.m_Viewport);
			State.m_Viewport = ExecBuffer.m_Viewport;
		}
		if(SetScissor)
		{
			vkCmdSetScissor(CommandBuffer, 0, 1, &ExecBuffer.m_Scissor);
			State.m_Scissor = ExecBuffer.m_Scissor;
		}
		State.m_HasDynamicViewportScissor = true;
		if(SetViewport || SetScissor)
			++Stats.m_DynamicStateSets;
		else
			++Stats.m_DynamicStateSetSkips;
	}

	/**************************
	 * RENDERING IMPLEMENTATION
	 ***************************/

	void RenderTileLayer_FillExecuteBuffer(SRenderCommandExecuteBuffer &ExecBuffer, size_t DrawCalls, const CCommandBuffer::SState &State, size_t BufferContainerIndex)
	{
		size_t BufferObjectIndex = (size_t)m_vBufferContainers[BufferContainerIndex].m_BufferObjectIndex;
		const auto &BufferObject = m_vBufferObjects[BufferObjectIndex];

		ExecBuffer.m_Buffer = BufferObject.m_CurBuffer;
		ExecBuffer.m_BufferOff = BufferObject.m_CurBufferOffset;

		bool IsTextured = GetIsTextured(State);
		if(IsTextured)
		{
			ExecBuffer.m_TextureDescriptor = m_vTextures[State.m_Texture].m_VKStandard3DTexturedDescrSet.m_Descriptor;
		}

		ExecBuffer.m_IndexBuffer = RenderIndexBuffer();

		ExecBuffer.m_EstimatedRenderCallCount = DrawCalls;

		ExecBufferFillDynamicStates(State, ExecBuffer);
	}

	[[nodiscard]] bool RenderTileLayer(SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SState &State, bool IsBorder, const GL_SColorf &Color, const vec2 &Scale, const vec2 &Off, size_t IndicesDrawNum, char *const *pIndicesOffsets, const unsigned int *pDrawCount)
	{
		std::array<float, (size_t)4 * 2> m;
		GetStateMatrix(State, m);

		bool IsTextured;
		size_t BlendModeIndex;
		size_t DynamicIndex;
		size_t AddressModeIndex;
		GetStateIndices(ExecBuffer, State, IsTextured, BlendModeIndex, DynamicIndex, AddressModeIndex);
		auto &PipeLayout = GetTileLayerPipeLayout(IsBorder, IsTextured, BlendModeIndex, DynamicIndex);
		auto &PipeLine = GetTileLayerPipe(IsBorder, IsTextured, BlendModeIndex, DynamicIndex);

		VkCommandBuffer *pCommandBuffer;
		if(!GetGraphicCommandBuffer(pCommandBuffer, ExecBuffer.m_ThreadIndex))
			return false;
		auto &CommandBuffer = *pCommandBuffer;

		BindPipeline(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer, PipeLine);

		BindVertexBuffer(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer.m_Buffer, (VkDeviceSize)ExecBuffer.m_BufferOff);

		if(IsTextured)
		{
			BindDescriptors(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, {ExecBuffer.m_TextureDescriptor});
		}

		SUniformTileGPosBorder VertexPushConstants;
		SUniformTileGVertColor FragPushConstants;

		mem_copy(VertexPushConstants.m_aPos, m.data(), m.size() * sizeof(float));
		FragPushConstants = Color;

		if(IsBorder)
		{
			VertexPushConstants.m_Scale = Scale;
			VertexPushConstants.m_Offset = Off;
			PushDrawConstants(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_VERTEX_BIT, VertexPushConstants);
		}
		else
			PushDrawConstants(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_VERTEX_BIT, static_cast<const SUniformTileGPos &>(VertexPushConstants));
		PushDrawConstants<sizeof(SUniformTileGPosBorder) + sizeof(SUniformTileGVertColorAlign)>(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_FRAGMENT_BIT, FragPushConstants);

		size_t DrawCount = IndicesDrawNum;
		BindIndexBuffer(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer.m_IndexBuffer, 0, VK_INDEX_TYPE_UINT32);
		for(size_t i = 0; i < DrawCount;)
		{
			ptrdiff_t IndexOffsetBytes = (ptrdiff_t)pIndicesOffsets[i];
			unsigned int MergedDrawCount = pDrawCount[i];
			size_t MergeIndex = i + 1;
			while(MergeIndex < DrawCount)
			{
				const ptrdiff_t NextIndexOffsetBytes = (ptrdiff_t)pIndicesOffsets[MergeIndex];
				const ptrdiff_t CurrentEndOffsetBytes = IndexOffsetBytes + (ptrdiff_t)MergedDrawCount * sizeof(uint32_t);
				if(NextIndexOffsetBytes != CurrentEndOffsetBytes)
					break;
				if(std::numeric_limits<unsigned int>::max() - MergedDrawCount < pDrawCount[MergeIndex])
					break;
				MergedDrawCount += pDrawCount[MergeIndex];
				++MergeIndex;
			}

			VkDeviceSize IndexOffset = (VkDeviceSize)(IndexOffsetBytes / sizeof(uint32_t));
			DrawIndexed(ExecBuffer.m_ThreadIndex, CommandBuffer, static_cast<uint32_t>(MergedDrawCount), 1, IndexOffset, 0, 0);
			i = MergeIndex;
		}

		return true;
	}

	template<typename TName, bool Is3DTextured>
	[[nodiscard]] bool RenderStandard(SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SState &State, EPrimitiveType PrimType, const TName *pVertices, int PrimitiveCount)
	{
		std::array<float, (size_t)4 * 2> m;
		GetStateMatrix(State, m);

		bool IsLineGeometry = PrimType == EPrimitiveType::LINES;

		bool IsTextured;
		size_t BlendModeIndex;
		size_t DynamicIndex;
		size_t AddressModeIndex;
		GetStateIndices(ExecBuffer, State, IsTextured, BlendModeIndex, DynamicIndex, AddressModeIndex);
		auto &Container = Is3DTextured ? m_Standard3DPipeline : std::is_same_v<TName, GL_SSolidVertex> ? (IsLineGeometry ? m_SolidLinePipeline : m_SolidPipeline) :
						IsLineGeometry ? m_StandardLinePipeline : m_StandardPipeline;
		auto &PipeLayout = GetPipeLayout(Container, IsTextured, BlendModeIndex, DynamicIndex);
		auto &PipeLine = GetPipeline(Container, IsTextured, BlendModeIndex, DynamicIndex);

		VkCommandBuffer *pCommandBuffer;
		if(!GetGraphicCommandBuffer(pCommandBuffer, ExecBuffer.m_ThreadIndex))
			return false;
		auto &CommandBuffer = *pCommandBuffer;

		BindPipeline(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer, PipeLine);

		size_t VertPerPrim = 2;
		bool IsIndexed = false;
		if(PrimType == EPrimitiveType::QUADS)
		{
			VertPerPrim = 4;
			IsIndexed = true;
		}
		else if(PrimType == EPrimitiveType::TRIANGLES)
		{
			VertPerPrim = 3;
		}

		VkBuffer VKBuffer;

		size_t BufferOff = 0;
		if(!CreateStreamVertexBuffer(ExecBuffer.m_ThreadIndex, VKBuffer, BufferOff, pVertices, VertPerPrim * sizeof(TName) * PrimitiveCount))
			return false;

		const int32_t FirstVertex = BindStreamVertices<TName>(ExecBuffer.m_ThreadIndex, CommandBuffer, VKBuffer, BufferOff);

		if(IsIndexed)
			BindIndexBuffer(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer.m_IndexBuffer, 0, VK_INDEX_TYPE_UINT32);

		if(IsTextured)
		{
			BindDescriptors(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, {ExecBuffer.m_TextureDescriptor});
		}

		PushGPosConstants(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, m.data(), 0.0f);

		if(IsIndexed)
			DrawIndexed(ExecBuffer.m_ThreadIndex, CommandBuffer, static_cast<uint32_t>(PrimitiveCount * 6), 1, 0, FirstVertex, 0);
		else
			Draw(ExecBuffer.m_ThreadIndex, CommandBuffer, static_cast<uint32_t>(PrimitiveCount * VertPerPrim), 1, static_cast<uint32_t>(FirstVertex), 0);

		return true;
	}

public:
	CCommandProcessorFragment_Vulkan()
	{
		m_vTextures.reserve(CCommandBuffer::MAX_TEXTURES);
	}

	~CCommandProcessorFragment_Vulkan() override
	{
		// 工作线程借用后端的队列与 GPU 状态，必须在这些成员析构前结束。
		m_RenderWorkers.Stop();
	}

	/************************
	 * VULKAN SETUP CODE
	 ************************/

	[[nodiscard]] bool GetVulkanExtensions(std::vector<std::string> &vVKExtensions)
	{
		uint32_t ExtCount;
		const char *const *ppExtensionList = SDL_Vulkan_GetInstanceExtensions(&ExtCount);
		if(!ppExtensionList)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Could not get instance extensions from SDL.");
			return false;
		}

		vVKExtensions.reserve(ExtCount + 1);
		for(uint32_t i = 0; i < ExtCount; i++)
		{
			vVKExtensions.emplace_back(ppExtensionList[i]);
		}

#ifdef VK_KHR_portability_enumeration
		// 这个扩展是 macOS/iOS 上 MoltenVK 需要的，Android 的 Adreno/Mali 驱动并不提供。
		// 无条件追加会让 vkCreateInstance 返回 VK_ERROR_EXTENSION_NOT_PRESENT，
		// 整条 Vulkan 路径直接初始化失败（手机上表现为无法初始化 Vulkan）。
		// 这里只在实际支持时才请求。
		bool PortabilityEnumerationSupported = false;
		uint32_t AvailableCount = 0;
		if(vkEnumerateInstanceExtensionProperties(nullptr, &AvailableCount, nullptr) == VK_SUCCESS && AvailableCount > 0)
		{
			std::vector<VkExtensionProperties> vAvailable(AvailableCount);
			if(vkEnumerateInstanceExtensionProperties(nullptr, &AvailableCount, vAvailable.data()) == VK_SUCCESS)
			{
				PortabilityEnumerationSupported = std::any_of(vAvailable.begin(), vAvailable.end(), [](const VkExtensionProperties &Props) {
					return str_comp(Props.extensionName, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME) == 0;
				});
			}
		}
		if(PortabilityEnumerationSupported)
			vVKExtensions.emplace_back(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
#endif

		return true;
	}

	std::set<std::string> OurVKLayers()
	{
		std::set<std::string> OurLayers;

		if(g_Config.m_DbgGfx == DEBUG_GFX_MODE_MINIMUM || g_Config.m_DbgGfx == DEBUG_GFX_MODE_ALL)
		{
			OurLayers.emplace("VK_LAYER_KHRONOS_validation");
			// deprecated, but VK_LAYER_KHRONOS_validation was released after vulkan 1.1
			OurLayers.emplace("VK_LAYER_LUNARG_standard_validation");
		}

		return OurLayers;
	}

	std::set<std::string> OurDeviceExtensions()
	{
		std::set<std::string> OurExt;
		if(!m_Headless)
			OurExt.emplace(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
		return OurExt;
	}

	// 可选设备扩展：设备不支持时静默跳过，绝不导致初始化失败。
	std::set<std::string> OurOptionalDeviceExtensions()
	{
		std::set<std::string> OurExt;
		OurExt.emplace(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
#ifdef VK_EXT_device_fault
		// 仅用于诊断：设备丢失后打印详细的 GPU 故障信息。
		OurExt.emplace(VK_EXT_DEVICE_FAULT_EXTENSION_NAME);
#endif
		return OurExt;
	}

	[[nodiscard]] bool ResolveRequestedVulkanApiVersion()
	{
		uint32_t LoaderApiVersion = VK_API_VERSION_1_0;
		auto pfnGetInstanceProcAddr = m_Headless ? &vkGetInstanceProcAddr : reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
		if(pfnGetInstanceProcAddr == nullptr)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Could not resolve vkGetInstanceProcAddr from SDL.");
			return false;
		}
		auto pfnEnumerateInstanceVersion = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(pfnGetInstanceProcAddr(nullptr, "vkEnumerateInstanceVersion"));
		if(pfnEnumerateInstanceVersion != nullptr)
		{
			const VkResult Res = pfnEnumerateInstanceVersion(&LoaderApiVersion);
			if(Res != VK_SUCCESS)
			{
				SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Could not query the Vulkan loader version.", CheckVulkanCriticalError(Res));
				return false;
			}
		}

		const SVulkanVersion LoaderVersion = {
			(int)VK_API_VERSION_MAJOR(LoaderApiVersion),
			(int)VK_API_VERSION_MINOR(LoaderApiVersion),
			(int)VK_API_VERSION_PATCH(LoaderApiVersion)};
		if(!IsVulkanVersionAtLeast(LoaderVersion, gs_BackendVulkanMinimumVersion))
		{
			char aBuf[256];
			str_format(aBuf, sizeof(aBuf), "Vulkan %d.%d or newer is required, but the installed Vulkan loader only supports %d.%d.%d.", gs_BackendVulkanMinimumVersion.m_Major, gs_BackendVulkanMinimumVersion.m_Minor, LoaderVersion.m_Major, LoaderVersion.m_Minor, LoaderVersion.m_Patch);
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, aBuf);
			return false;
		}

		if(g_Config.m_QmVulkanApiVersion != 11 && g_Config.m_QmVulkanApiVersion != 13 && g_Config.m_QmVulkanApiVersion != 14)
		{
			log_warn("gfx/vulkan", "Unsupported Vulkan API selection %d; falling back to automatic Vulkan version selection.", g_Config.m_QmVulkanApiVersion);
			g_Config.m_QmVulkanApiVersion = 14;
		}

		SVulkanVersion RequestedVersion = ResolveConfiguredVulkanApiVersion(g_Config.m_QmVulkanApiVersion);
		if(!IsVulkanVersionAtLeast(LoaderVersion, RequestedVersion))
		{
			const SVulkanVersion ResolvedVersion = ResolveVulkanVersionForLoader(RequestedVersion, LoaderVersion);
			log_warn("gfx/vulkan", "Vulkan API %d.%d was selected, but the installed loader only supports %d.%d.%d; using Vulkan %d.%d.", RequestedVersion.m_Major, RequestedVersion.m_Minor, LoaderVersion.m_Major, LoaderVersion.m_Minor, LoaderVersion.m_Patch, ResolvedVersion.m_Major, ResolvedVersion.m_Minor);
			RequestedVersion = ResolvedVersion;
		}
		m_RequestedApiVersion = VK_MAKE_API_VERSION(0, RequestedVersion.m_Major, RequestedVersion.m_Minor, RequestedVersion.m_Patch);
		log_info("gfx/vulkan", "requesting Vulkan API %d.%d.%d, loader supports %d.%d.%d", RequestedVersion.m_Major, RequestedVersion.m_Minor, RequestedVersion.m_Patch, LoaderVersion.m_Major, LoaderVersion.m_Minor, LoaderVersion.m_Patch);
		return true;
	}

	void DestroyVulkanInstance()
	{
		if(m_VKInstance == VK_NULL_HANDLE)
			return;
		if(g_Config.m_DbgGfx == DEBUG_GFX_MODE_MINIMUM || g_Config.m_DbgGfx == DEBUG_GFX_MODE_ALL)
			UnregisterDebugCallback();
		vkDestroyInstance(m_VKInstance, nullptr);
		m_VKInstance = VK_NULL_HANDLE;
	}

	std::vector<VkImageUsageFlags> OurImageUsages()
	{
		std::vector<VkImageUsageFlags> vImgUsages;

		vImgUsages.emplace_back(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
		vImgUsages.emplace_back(VK_IMAGE_USAGE_TRANSFER_SRC_BIT);

		return vImgUsages;
	}

	[[nodiscard]] bool GetVulkanLayers(std::vector<std::string> &vVKLayers)
	{
		uint32_t LayerCount = 0;
		VkResult Res = vkEnumerateInstanceLayerProperties(&LayerCount, NULL);
		if(Res != VK_SUCCESS)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Could not get vulkan layers.");
			return false;
		}

		std::vector<VkLayerProperties> vVKInstanceLayers(LayerCount);
		Res = vkEnumerateInstanceLayerProperties(&LayerCount, vVKInstanceLayers.data());
		if(Res != VK_SUCCESS)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Could not get vulkan layers.");
			return false;
		}

		std::set<std::string> ReqLayerNames = OurVKLayers();
		vVKLayers.clear();
		for(const auto &LayerName : vVKInstanceLayers)
		{
			if(ReqLayerNames.contains(std::string(LayerName.layerName)))
			{
				vVKLayers.emplace_back(LayerName.layerName);
			}
		}

		return true;
	}

	bool IsGpuDenied(uint32_t Vendor, uint32_t DriverVersion, uint32_t ApiMajor, uint32_t ApiMinor, uint32_t ApiPatch)
	{
#ifdef CONF_FAMILY_WINDOWS
		// AMD
		if(0x1002 == Vendor)
		{
			auto Major = (DriverVersion >> 22);
			auto Minor = (DriverVersion >> 12) & 0x3ff;
			auto Patch = DriverVersion & 0xfff;

			return Major == 2 && Minor == 0 && Patch > 137 && Patch < 220 && ((ApiMajor <= 1 && ApiMinor < 3) || (ApiMajor <= 1 && ApiMinor == 3 && ApiPatch < 206));
		}
#endif
		return false;
	}

	[[nodiscard]] bool CreateVulkanInstance(const std::vector<std::string> &vVKLayers, const std::vector<std::string> &vVKExtensions, bool TryDebugExtensions)
	{
		std::vector<const char *> vLayersCStr;
		vLayersCStr.reserve(vVKLayers.size());
		for(const auto &Layer : vVKLayers)
			vLayersCStr.emplace_back(Layer.c_str());

		std::vector<const char *> vExtCStr;
		vExtCStr.reserve(vVKExtensions.size() + 1);
		for(const auto &Ext : vVKExtensions)
			vExtCStr.emplace_back(Ext.c_str());

#ifdef VK_EXT_debug_utils
		if(TryDebugExtensions && (g_Config.m_DbgGfx == DEBUG_GFX_MODE_MINIMUM || g_Config.m_DbgGfx == DEBUG_GFX_MODE_ALL))
		{
			// debug message support
			vExtCStr.emplace_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
		}
#endif

		VkApplicationInfo VKAppInfo = {};
		VKAppInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
		VKAppInfo.pNext = NULL;
		VKAppInfo.pApplicationName = "DDNet";
		VKAppInfo.applicationVersion = 1;
		VKAppInfo.pEngineName = "DDNet-Vulkan";
		VKAppInfo.engineVersion = 1;
		VKAppInfo.apiVersion = m_RequestedApiVersion;

		void *pExt = nullptr;
#if defined(VK_EXT_validation_features) && VK_EXT_VALIDATION_FEATURES_SPEC_VERSION >= 5
		VkValidationFeaturesEXT Features = {};
		std::array<VkValidationFeatureEnableEXT, 2> aEnables = {VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT, VK_VALIDATION_FEATURE_ENABLE_BEST_PRACTICES_EXT};
		if(TryDebugExtensions && (g_Config.m_DbgGfx == DEBUG_GFX_MODE_AFFECTS_PERFORMANCE || g_Config.m_DbgGfx == DEBUG_GFX_MODE_ALL))
		{
			Features.sType = VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT;
			Features.enabledValidationFeatureCount = aEnables.size();
			Features.pEnabledValidationFeatures = aEnables.data();

			pExt = &Features;
		}
#endif

		VkInstanceCreateInfo VKInstanceInfo = {};
		VKInstanceInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
		VKInstanceInfo.pNext = pExt;
		VKInstanceInfo.flags = 0;
#ifdef VK_KHR_portability_enumeration
		VKInstanceInfo.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
#endif
		VKInstanceInfo.pApplicationInfo = &VKAppInfo;
		VKInstanceInfo.enabledExtensionCount = static_cast<uint32_t>(vExtCStr.size());
		VKInstanceInfo.ppEnabledExtensionNames = vExtCStr.data();
		VKInstanceInfo.enabledLayerCount = static_cast<uint32_t>(vLayersCStr.size());
		VKInstanceInfo.ppEnabledLayerNames = vLayersCStr.data();

		bool TryAgain = false;

		VkInstance CreatedInstance = VK_NULL_HANDLE;
		VkResult Res = vkCreateInstance(&VKInstanceInfo, NULL, &CreatedInstance);
		m_LastVulkanInstanceCreateResult = Res;
		const char *pCritErrorMsg = CheckVulkanCriticalError(Res);
		if(pCritErrorMsg != nullptr)
		{
			if(m_RequestedApiVersion == VK_API_VERSION_1_4 && Res == VK_ERROR_INCOMPATIBLE_DRIVER)
			{
				log_warn("gfx/vulkan", "The Vulkan driver rejected the requested Vulkan 1.4 instance; Vulkan 1.1 will be tried instead.");
			}
			else
			{
				SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Creating instance failed.", pCritErrorMsg);
			}
			return false;
		}
		else if(Res == VK_ERROR_LAYER_NOT_PRESENT || Res == VK_ERROR_EXTENSION_NOT_PRESENT)
			TryAgain = true;

		if(TryAgain && TryDebugExtensions)
			return CreateVulkanInstance(vVKLayers, vVKExtensions, false);

		if(Res != VK_SUCCESS)
		{
			if(pCritErrorMsg == nullptr)
				SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Creating instance failed.");
			return false;
		}

		m_VKInstance = CreatedInstance;
		return true;
	}

	STWGraphicGpu::ETWGraphicsGpuType VKGPUTypeToGraphicsGpuType(VkPhysicalDeviceType VKGPUType)
	{
		if(VKGPUType == VkPhysicalDeviceType::VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
			return STWGraphicGpu::ETWGraphicsGpuType::GRAPHICS_GPU_TYPE_DISCRETE;
		else if(VKGPUType == VkPhysicalDeviceType::VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU)
			return STWGraphicGpu::ETWGraphicsGpuType::GRAPHICS_GPU_TYPE_INTEGRATED;
		else if(VKGPUType == VkPhysicalDeviceType::VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU)
			return STWGraphicGpu::ETWGraphicsGpuType::GRAPHICS_GPU_TYPE_VIRTUAL;
		else if(VKGPUType == VkPhysicalDeviceType::VK_PHYSICAL_DEVICE_TYPE_CPU)
			return STWGraphicGpu::ETWGraphicsGpuType::GRAPHICS_GPU_TYPE_CPU;

		return STWGraphicGpu::ETWGraphicsGpuType::GRAPHICS_GPU_TYPE_CPU;
	}

	// from: https://github.com/SaschaWillems/vulkan.gpuinfo.org/blob/5c3986798afc39d736b825bf8a5fbf92b8d9ed49/includes/functions.php#L364
	const char *GetDriverVersion(char (&aBuff)[256], uint32_t DriverVersion, uint32_t VendorId)
	{
		// NVIDIA
		if(VendorId == 4318)
		{
			str_format(aBuff, std::size(aBuff), "%d.%d.%d.%d",
				(DriverVersion >> 22) & 0x3ff,
				(DriverVersion >> 14) & 0x0ff,
				(DriverVersion >> 6) & 0x0ff,
				(DriverVersion) & 0x003f);
		}
#ifdef CONF_FAMILY_WINDOWS
		// windows only
		else if(VendorId == 0x8086)
		{
			str_format(aBuff, std::size(aBuff),
				"%d.%d",
				(DriverVersion >> 14),
				(DriverVersion) & 0x3fff);
		}
#endif
		else
		{
			// Use Vulkan version conventions if vendor mapping is not available
			str_format(aBuff, std::size(aBuff),
				"%d.%d.%d",
				(DriverVersion >> 22),
				(DriverVersion >> 12) & 0x3ff,
				DriverVersion & 0xfff);
		}

		return aBuff;
	}

	[[nodiscard]] bool SelectGpu(char *pRendererName, char *pVendorName, char *pVersionName)
	{
		m_RequiredVulkanVersionUnavailable = false;
		const SVulkanVersion RequiredVersion = {
			(int)VK_API_VERSION_MAJOR(m_RequestedApiVersion),
			(int)VK_API_VERSION_MINOR(m_RequestedApiVersion),
			(int)VK_API_VERSION_PATCH(m_RequestedApiVersion)};
		uint32_t DevicesCount = 0;
		auto Res = vkEnumeratePhysicalDevices(m_VKInstance, &DevicesCount, nullptr);
		if(Res != VK_SUCCESS)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, CheckVulkanCriticalError(Res));
			return false;
		}
		if(DevicesCount == 0)
		{
			m_RequiredVulkanVersionUnavailable = true;
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "No vulkan compatible devices found.");
			return false;
		}

		std::vector<VkPhysicalDevice> vDeviceList(DevicesCount);
		Res = vkEnumeratePhysicalDevices(m_VKInstance, &DevicesCount, vDeviceList.data());
		if(Res != VK_SUCCESS && Res != VK_INCOMPLETE)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, CheckVulkanCriticalError(Res));
			return false;
		}
		if(DevicesCount == 0)
		{
			m_RequiredVulkanVersionUnavailable = true;
			SetWarning(EGfxWarningType::GFX_WARNING_TYPE_INIT_FAILED_MISSING_INTEGRATED_GPU_DRIVER, "No vulkan compatible devices found.");
			return false;
		}
		// make sure to use the correct amount of devices available
		// the amount of physical devices can be smaller than the amount of devices reported
		// see vkEnumeratePhysicalDevices for details
		vDeviceList.resize(DevicesCount);

		size_t Index = 0;
		std::vector<VkPhysicalDeviceProperties> vDevicePropList(vDeviceList.size());
		m_pGpuList->m_vGpus.reserve(vDeviceList.size());

		const size_t InvalidDeviceIndex = std::numeric_limits<size_t>::max();
		size_t FoundDeviceIndex = InvalidDeviceIndex;
		size_t FirstCompatibleDeviceIndex = InvalidDeviceIndex;

		STWGraphicGpu::ETWGraphicsGpuType AutoGpuType = STWGraphicGpu::ETWGraphicsGpuType::GRAPHICS_GPU_TYPE_INVALID;

		bool IsAutoGpu = str_comp(g_Config.m_GfxGpuName, "auto") == 0;
		bool HasRequiredVersionDevice = false;

		bool UserSelectedGpuChosen = false;
		for(auto &CurDevice : vDeviceList)
		{
			vkGetPhysicalDeviceProperties(CurDevice, &(vDevicePropList[Index]));

			auto &DeviceProp = vDevicePropList[Index];

			STWGraphicGpu::ETWGraphicsGpuType GPUType = VKGPUTypeToGraphicsGpuType(DeviceProp.deviceType);

			int DevApiMajor = (int)VK_API_VERSION_MAJOR(DeviceProp.apiVersion);
			int DevApiMinor = (int)VK_API_VERSION_MINOR(DeviceProp.apiVersion);
			int DevApiPatch = (int)VK_API_VERSION_PATCH(DeviceProp.apiVersion);

			auto IsDenied = CCommandProcessorFragment_Vulkan::IsGpuDenied(DeviceProp.vendorID, DeviceProp.driverVersion, DevApiMajor, DevApiMinor, DevApiPatch);
			const SVulkanVersion DeviceVersion = {DevApiMajor, DevApiMinor, DevApiPatch};
			if(IsVulkanVersionAtLeast(DeviceVersion, RequiredVersion))
			{
				HasRequiredVersionDevice = true;
			}
			if(IsVulkanVersionAtLeast(DeviceVersion, RequiredVersion) && !IsDenied)
			{
				if(FirstCompatibleDeviceIndex == InvalidDeviceIndex)
					FirstCompatibleDeviceIndex = Index;

				STWGraphicGpu::STWGraphicGpuItem NewGpu;
				str_copy(NewGpu.m_aName, DeviceProp.deviceName);
				NewGpu.m_GpuType = GPUType;
				m_pGpuList->m_vGpus.push_back(NewGpu);

				// We always decide what the 'auto' GPU would be, even if user is forcing a GPU by name in config
				// Reminder: A worse GPU enumeration has a higher value than a better GPU enumeration, thus the '>'
				if(AutoGpuType > STWGraphicGpu::ETWGraphicsGpuType::GRAPHICS_GPU_TYPE_INTEGRATED)
				{
					str_copy(m_pGpuList->m_AutoGpu.m_aName, DeviceProp.deviceName);
					m_pGpuList->m_AutoGpu.m_GpuType = GPUType;

					AutoGpuType = GPUType;

					if(IsAutoGpu)
						FoundDeviceIndex = Index;
				}
				// We only select the first GPU that matches, because it comes first in the enumeration array, it's preferred by the system
				// Reminder: We can't break the cycle here if the name matches because we need to choose the best GPU for 'auto' mode
				if(!IsAutoGpu && !UserSelectedGpuChosen && str_comp(DeviceProp.deviceName, g_Config.m_GfxGpuName) == 0)
				{
					FoundDeviceIndex = Index;
					UserSelectedGpuChosen = true;
				}
			}
			Index++;
		}

		if(m_pGpuList->m_vGpus.empty())
		{
			m_RequiredVulkanVersionUnavailable = !HasRequiredVersionDevice;
			char aBuf[256];
			if(m_RequiredVulkanVersionUnavailable)
			{
				str_format(aBuf, sizeof(aBuf), "No device supporting the required Vulkan %d.%d API was found.", RequiredVersion.m_Major, RequiredVersion.m_Minor);
				SetWarning(EGfxWarningType::GFX_WARNING_TYPE_INIT_FAILED_NO_DEVICE_WITH_REQUIRED_VERSION, aBuf);
			}
			else
			{
				SetWarning(EGfxWarningType::GFX_WARNING_TYPE_INIT_FAILED_MISSING_INTEGRATED_GPU_DRIVER, "No vulkan compatible devices found.");
			}
			return false;
		}
		if(FoundDeviceIndex == InvalidDeviceIndex)
		{
			dbg_msg("vulkan", "configured graphics card is unavailable for the selected Vulkan version, using the automatic GPU instead.");
			FoundDeviceIndex = FirstCompatibleDeviceIndex;
		}

		{
			auto &DeviceProp = vDevicePropList[FoundDeviceIndex];

			int DevApiMajor = (int)VK_API_VERSION_MAJOR(DeviceProp.apiVersion);
			int DevApiMinor = (int)VK_API_VERSION_MINOR(DeviceProp.apiVersion);
			int DevApiPatch = (int)VK_API_VERSION_PATCH(DeviceProp.apiVersion);
			const SVulkanVersion DeviceVersion = ClampVulkanVersionToSupportedRange({DevApiMajor, DevApiMinor, DevApiPatch});
			const SVulkanVersion InstanceVersion = {
				(int)VK_API_VERSION_MAJOR(m_RequestedApiVersion),
				(int)VK_API_VERSION_MINOR(m_RequestedApiVersion),
				(int)VK_API_VERSION_PATCH(m_RequestedApiVersion)};
			const SVulkanVersion EffectiveVersion = MinVulkanVersion(InstanceVersion, DeviceVersion);
			m_EffectiveApiVersion = VK_MAKE_API_VERSION(0, EffectiveVersion.m_Major, EffectiveVersion.m_Minor, EffectiveVersion.m_Patch);

			str_copy(pRendererName, DeviceProp.deviceName, gs_GpuInfoStringSize);
			const char *pVendorNameStr = NULL;
			switch(DeviceProp.vendorID)
			{
			case 0x1002:
				pVendorNameStr = "AMD";
				break;
			case 0x1010:
				pVendorNameStr = "ImgTec";
				break;
			case 0x106B:
				pVendorNameStr = "Apple";
				break;
			case 0x10DE:
				pVendorNameStr = "NVIDIA";
				break;
			case 0x13B5:
				pVendorNameStr = "ARM";
				break;
			case 0x5143:
				pVendorNameStr = "Qualcomm";
				break;
			case 0x8086:
				pVendorNameStr = "INTEL";
				break;
			case 0x10005:
				pVendorNameStr = "Mesa";
				break;
			default:
				dbg_msg("vulkan", "unknown gpu vendor %u", DeviceProp.vendorID);
				pVendorNameStr = "unknown";
				break;
			}

			char aBuff[256];
			str_copy(pVendorName, pVendorNameStr, gs_GpuInfoStringSize);
			const char *pDriverVersion = GetDriverVersion(aBuff, DeviceProp.driverVersion, DeviceProp.vendorID);
			str_format(pVersionName, gs_GpuInfoStringSize, "Vulkan %d.%d.%d (driver: %s)", DevApiMajor, DevApiMinor, DevApiPatch, pDriverVersion);
			if(g_Config.m_QmGraphicsTrace != 0)
				dbg_msg("perf/graphics/vulkan", "event=device vendor=%s vendor_id=%u device=%s driver=%s api=%d.%d.%d", pVendorNameStr, DeviceProp.vendorID, DeviceProp.deviceName, pDriverVersion, DevApiMajor, DevApiMinor, DevApiPatch);
			log_info("gfx/vulkan", "effective Vulkan API %d.%d.%d (instance %u.%u.%u, device %d.%d.%d)", EffectiveVersion.m_Major, EffectiveVersion.m_Minor, EffectiveVersion.m_Patch, VK_API_VERSION_MAJOR(m_RequestedApiVersion), VK_API_VERSION_MINOR(m_RequestedApiVersion), VK_API_VERSION_PATCH(m_RequestedApiVersion), DevApiMajor, DevApiMinor, DevApiPatch);

			// get important device limits
			m_NonCoherentMemAlignment = DeviceProp.limits.nonCoherentAtomSize;
			m_OptimalImageCopyMemAlignment = DeviceProp.limits.optimalBufferCopyOffsetAlignment;
			m_MaxTextureSize = DeviceProp.limits.maxImageDimension2D;
			// 保留一组动态统一缓冲，其余各组可直接绑定已有纹理，不创建组合描述符。
			const auto &Limits = DeviceProp.limits;
			const auto MaxSamplers = std::min({Limits.maxBoundDescriptorSets - 1, Limits.maxPerStageDescriptorSamplers,
				Limits.maxPerStageDescriptorSampledImages, Limits.maxDescriptorSetSamplers, Limits.maxDescriptorSetSampledImages});
			m_SpriteTextureSlots = MaxSamplers >= 7 ? 7 : MaxSamplers >= 5 ? 5 : 3;
			m_MaxSamplerAnisotropy = DeviceProp.limits.maxSamplerAnisotropy;

			m_MinUniformAlign = DeviceProp.limits.minUniformBufferOffsetAlignment;
			m_MaxMultiSample = DeviceProp.limits.framebufferColorSampleCounts;
			m_FrameTimestampPeriod = DeviceProp.limits.timestampPeriod;
			m_FrameTimestampQueriesSupported = DeviceProp.limits.timestampComputeAndGraphics == VK_TRUE && m_FrameTimestampPeriod > 0.0f;

			if(IsVerbose())
			{
				dbg_msg("vulkan", "device prop: non-coherent align: %" PRIzu ", optimal image copy align: %" PRIzu ", max texture size: %u, max sampler anisotropy: %u", (size_t)m_NonCoherentMemAlignment, (size_t)m_OptimalImageCopyMemAlignment, m_MaxTextureSize, m_MaxSamplerAnisotropy);
				dbg_msg("vulkan", "device prop: min uniform align: %u, multi sample: %u, timestamp period: %.3f", m_MinUniformAlign, (uint32_t)m_MaxMultiSample, m_FrameTimestampPeriod);
			}
		}

		VkPhysicalDevice CurDevice = vDeviceList[FoundDeviceIndex];

		uint32_t FamQueueCount = 0;
		vkGetPhysicalDeviceQueueFamilyProperties(CurDevice, &FamQueueCount, nullptr);
		if(FamQueueCount == 0)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "No vulkan queue family properties found.");
			return false;
		}

		std::vector<VkQueueFamilyProperties> vQueuePropList(FamQueueCount);
		vkGetPhysicalDeviceQueueFamilyProperties(CurDevice, &FamQueueCount, vQueuePropList.data());

		uint32_t QueueNodeIndex = std::numeric_limits<uint32_t>::max();
		for(uint32_t i = 0; i < FamQueueCount; i++)
		{
			if(vQueuePropList[i].queueCount > 0 && (vQueuePropList[i].queueFlags & VK_QUEUE_GRAPHICS_BIT))
			{
				QueueNodeIndex = i;
			}
			/*if(vQueuePropList[i].queueCount > 0 && (vQueuePropList[i].queueFlags & VK_QUEUE_COMPUTE_BIT))
			{
				QueueNodeIndex = i;
			}*/
		}

		if(QueueNodeIndex == std::numeric_limits<uint32_t>::max())
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "No vulkan queue found that matches the requirements: graphics queue.");
			return false;
		}
		m_FrameTimestampValidBits = vQueuePropList[QueueNodeIndex].timestampValidBits;
		m_FrameTimestampQueriesSupported = m_FrameTimestampQueriesSupported && m_FrameTimestampValidBits > 0;

		m_VKGPU = CurDevice;
		m_VKGraphicsQueueIndex = QueueNodeIndex;
		return true;
	}

	[[nodiscard]] bool CreateLogicalDevice(const std::vector<std::string> &vVKLayers)
	{
		m_DeviceMemoryBudgetExtensionEnabled = false;
		std::vector<const char *> vLayerCNames;
		vLayerCNames.reserve(vVKLayers.size());
		for(const auto &Layer : vVKLayers)
			vLayerCNames.emplace_back(Layer.c_str());

		uint32_t DevPropCount = 0;
		if(vkEnumerateDeviceExtensionProperties(m_VKGPU, NULL, &DevPropCount, NULL) != VK_SUCCESS)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Querying logical device extension properties failed.");
			return false;
		}

		std::vector<VkExtensionProperties> vDevPropList(DevPropCount);
		if(vkEnumerateDeviceExtensionProperties(m_VKGPU, NULL, &DevPropCount, vDevPropList.data()) != VK_SUCCESS)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Querying logical device extension properties failed.");
			return false;
		}

		std::vector<const char *> vDevPropCNames;
		// 可移植设备可能不支持图像通道重映射，保留完整 RGBA 上传。
		m_MaskTextures = std::none_of(vDevPropList.begin(), vDevPropList.end(), [](const auto &Extension) {
			return str_comp(Extension.extensionName, "VK_KHR_portability_subset") == 0;
		});
		for(const auto Format : {VK_FORMAT_R8_UNORM, VK_FORMAT_R8G8_UNORM})
		{
			VkFormatProperties Properties{};
			vkGetPhysicalDeviceFormatProperties(m_VKGPU, Format, &Properties);
			constexpr VkFormatFeatureFlags Required = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
								  VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
			m_MaskTextures &= (Properties.optimalTilingFeatures & Required) == Required;
		}
		std::set<std::string> OurDevExt = OurDeviceExtensions();
		std::set<std::string> FoundDevExt;

		for(const auto &CurExtProp : vDevPropList)
		{
			if(OurDevExt.contains(std::string(CurExtProp.extensionName)))
			{
				vDevPropCNames.emplace_back(CurExtProp.extensionName);
				FoundDevExt.emplace(CurExtProp.extensionName);
			}
		}
		for(const auto &ReqExt : OurDevExt)
		{
			if(!FoundDevExt.contains(ReqExt))
			{
				char aBuf[256];
				str_format(aBuf, sizeof(aBuf), "Missing required Vulkan device extension: %s", ReqExt.c_str());
				SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, aBuf);
				return false;
			}
		}

		// 可选扩展：只有设备真正暴露时才启用，缺失不影响初始化。
		const std::set<std::string> OurOptDevExt = OurOptionalDeviceExtensions();
		for(const auto &CurExtProp : vDevPropList)
		{
			if(OurOptDevExt.contains(std::string(CurExtProp.extensionName)))
			{
				vDevPropCNames.emplace_back(CurExtProp.extensionName);
				if(str_comp(CurExtProp.extensionName, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME) == 0)
					m_DeviceMemoryBudgetExtensionEnabled = true;
			}
		}

#ifdef VK_EXT_device_fault
		bool DeviceFaultRequested = false;
		for(const char *pDevExt : vDevPropCNames)
		{
			if(str_comp(pDevExt, VK_EXT_DEVICE_FAULT_EXTENSION_NAME) == 0)
			{
				DeviceFaultRequested = true;
				break;
			}
		}

		VkPhysicalDeviceFaultFeaturesEXT FaultFeatures = {};
		FaultFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT;
		if(DeviceFaultRequested)
		{
			auto pfnGetPhysicalDeviceFeatures2 = (PFN_vkGetPhysicalDeviceFeatures2)vkGetInstanceProcAddr(m_VKInstance, "vkGetPhysicalDeviceFeatures2");
			if(pfnGetPhysicalDeviceFeatures2 != nullptr)
			{
				// 必须显式启用该扩展的核心 deviceFault 特性。
				VkPhysicalDeviceFeatures2 PhysFeatures2 = {};
				PhysFeatures2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
				PhysFeatures2.pNext = &FaultFeatures;
				pfnGetPhysicalDeviceFeatures2(m_VKGPU, &PhysFeatures2);
			}
		}
#endif

		VkDeviceQueueCreateInfo VKQueueCreateInfo;
		VKQueueCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
		VKQueueCreateInfo.queueFamilyIndex = m_VKGraphicsQueueIndex;
		VKQueueCreateInfo.queueCount = 1;
		float QueuePrio = 1.0f;
		VKQueueCreateInfo.pQueuePriorities = &QueuePrio;
		VKQueueCreateInfo.pNext = NULL;
		VKQueueCreateInfo.flags = 0;

		VkPhysicalDeviceFeatures SupportedFeatures{};
		vkGetPhysicalDeviceFeatures(m_VKGPU, &SupportedFeatures);
		VkPhysicalDeviceFeatures EnabledFeatures{};
		m_SamplerAnisotropyEnabled = (SupportedFeatures.samplerAnisotropy == VK_TRUE && m_MaxSamplerAnisotropy > 1);
		if(m_SamplerAnisotropyEnabled)
			EnabledFeatures.samplerAnisotropy = VK_TRUE;

		VkDeviceCreateInfo VKCreateInfo;
		VKCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
		VKCreateInfo.queueCreateInfoCount = 1;
		VKCreateInfo.pQueueCreateInfos = &VKQueueCreateInfo;
		VKCreateInfo.ppEnabledLayerNames = vLayerCNames.data();
		VKCreateInfo.enabledLayerCount = static_cast<uint32_t>(vLayerCNames.size());
		VKCreateInfo.ppEnabledExtensionNames = vDevPropCNames.data();
		VKCreateInfo.enabledExtensionCount = static_cast<uint32_t>(vDevPropCNames.size());
		VKCreateInfo.pNext = NULL;
		VKCreateInfo.pEnabledFeatures = &EnabledFeatures;
		VKCreateInfo.flags = 0;

#ifdef VK_EXT_device_fault
		if(DeviceFaultRequested && FaultFeatures.deviceFault)
		{
			FaultFeatures.pNext = nullptr;
			// 我们不会读取厂商二进制崩溃转储，因此不启用其生成。
			FaultFeatures.deviceFaultVendorBinary = VK_FALSE;
			VKCreateInfo.pNext = &FaultFeatures;
		}
#endif

		if(vkCreateDevice(m_VKGPU, &VKCreateInfo, nullptr, &m_VKDevice) != VK_SUCCESS)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Logical device could not be created.");
			return false;
		}

#ifdef VK_EXT_device_fault
		if(DeviceFaultRequested && FaultFeatures.deviceFault)
		{
			m_pfnGetDeviceFaultInfoEXT = (PFN_vkGetDeviceFaultInfoEXT)vkGetDeviceProcAddr(m_VKDevice, "vkGetDeviceFaultInfoEXT");
			m_DeviceFaultAvailable = m_pfnGetDeviceFaultInfoEXT != nullptr;
			if(m_DeviceFaultAvailable)
				dbg_msg("vulkan", "VK_EXT_device_fault enabled; detailed fault info will be logged on device loss.");
		}
#endif

		if(m_Headless)
			return true;
		m_pfnCreateSwapchainKHR = reinterpret_cast<PFN_vkCreateSwapchainKHR>(vkGetDeviceProcAddr(m_VKDevice, "vkCreateSwapchainKHR"));
		m_pfnDestroySwapchainKHR = reinterpret_cast<PFN_vkDestroySwapchainKHR>(vkGetDeviceProcAddr(m_VKDevice, "vkDestroySwapchainKHR"));
		m_pfnGetSwapchainImagesKHR = reinterpret_cast<PFN_vkGetSwapchainImagesKHR>(vkGetDeviceProcAddr(m_VKDevice, "vkGetSwapchainImagesKHR"));
		m_pfnAcquireNextImageKHR = reinterpret_cast<PFN_vkAcquireNextImageKHR>(vkGetDeviceProcAddr(m_VKDevice, "vkAcquireNextImageKHR"));
		m_pfnQueuePresentKHR = reinterpret_cast<PFN_vkQueuePresentKHR>(vkGetDeviceProcAddr(m_VKDevice, "vkQueuePresentKHR"));
		if(m_pfnCreateSwapchainKHR == nullptr || m_pfnDestroySwapchainKHR == nullptr || m_pfnGetSwapchainImagesKHR == nullptr || m_pfnAcquireNextImageKHR == nullptr || m_pfnQueuePresentKHR == nullptr)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Failed to resolve Vulkan swapchain function pointers. Try gfx_backend OpenGL.");
			return false;
		}

		return true;
	}

	[[nodiscard]] bool CreateSurface(SDL_Window *pWindow)
	{
		// 安卓的 ANativeWindow 是异步挂到窗口上的：应用刚启动、刚回到前台，或刚
		// 重建 Activity 时 SDL 还拿不到有效窗口，这里一失败就直接判致命错误会让
		// 整个客户端弹「Graphics Error」退出。短暂重试几次把这个抖动吃掉。
		// 冷启动时窗口表面可能要等到应用真正可见才就绪（锁屏、后台启动、动画期间），
		// 最多等 ~3 秒；这段时间足够覆盖系统把 ANativeWindow 挂上来的抖动。
		constexpr int MAX_SURFACE_ATTEMPTS = 60;
		bool Created = false;
		for(int Attempt = 0; Attempt < MAX_SURFACE_ATTEMPTS && !Created; ++Attempt)
		{
			Created = SDL_Vulkan_CreateSurface(pWindow, m_VKInstance, nullptr, &m_VKPresentSurface);
			if(!Created)
			{
				dbg_msg("vulkan", "creating vulkan surface failed (attempt %d): %s", Attempt + 1, SDL_GetError());
				if(Attempt + 1 < MAX_SURFACE_ATTEMPTS)
					SDL_Delay(50);
			}
		}
		if(!Created)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Creating a vulkan surface for the SDL window failed.");
			return false;
		}

		VkBool32 IsSupported = false;
		vkGetPhysicalDeviceSurfaceSupportKHR(m_VKGPU, m_VKGraphicsQueueIndex, m_VKPresentSurface, &IsSupported);
		if(!IsSupported)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "The device surface does not support presenting the framebuffer to a screen. (maybe the wrong GPU was selected?)");
			return false;
		}

		return true;
	}

	void DestroySurface()
	{
		if(m_VKInstance != VK_NULL_HANDLE && m_VKPresentSurface != VK_NULL_HANDLE)
		{
			vkDestroySurfaceKHR(m_VKInstance, m_VKPresentSurface, nullptr);
		}
		m_VKPresentSurface = VK_NULL_HANDLE;
	}

	[[nodiscard]] bool GetPresentationMode(VkPresentModeKHR &VKIOMode)
	{
		uint32_t PresentModeCount = 0;
		if(vkGetPhysicalDeviceSurfacePresentModesKHR(m_VKGPU, m_VKPresentSurface, &PresentModeCount, NULL) != VK_SUCCESS)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "The device surface presentation modes could not be fetched.");
			return false;
		}

		std::vector<VkPresentModeKHR> vPresentModeList(PresentModeCount);
		if(vkGetPhysicalDeviceSurfacePresentModesKHR(m_VKGPU, m_VKPresentSurface, &PresentModeCount, vPresentModeList.data()) != VK_SUCCESS)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "The device surface presentation modes could not be fetched.");
			return false;
		}

		const int RequestedMode = g_Config.m_GfxVulkanPresentMode;
		std::array<VkPresentModeKHR, 2> aPreferredModes;
		size_t PreferredModeCount = 0;
		if(RequestedMode == 1)
			aPreferredModes[PreferredModeCount++] = VK_PRESENT_MODE_IMMEDIATE_KHR;
		else if(RequestedMode == 2)
			aPreferredModes[PreferredModeCount++] = VK_PRESENT_MODE_MAILBOX_KHR;
		else if(RequestedMode == 3)
			aPreferredModes[PreferredModeCount++] = VK_PRESENT_MODE_FIFO_KHR;
		else if(g_Config.m_GfxVsync)
		{
			aPreferredModes = {
				VK_PRESENT_MODE_FIFO_KHR,
				VK_PRESENT_MODE_FIFO_RELAXED_KHR};
			PreferredModeCount = aPreferredModes.size();
		}
		else
#if defined(CONF_PLATFORM_MACOS)
			// MoltenVK 通常不提供 MAILBOX；FIFO 会让 vsync=0 的输入轮询
			// 被压到刷新率，表现为“输入慢一拍”。没有 MAILBOX 时退回 IMMEDIATE。
			aPreferredModes = {
				VK_PRESENT_MODE_MAILBOX_KHR,
				VK_PRESENT_MODE_IMMEDIATE_KHR};
#else
			aPreferredModes = {
				VK_PRESENT_MODE_IMMEDIATE_KHR,
				VK_PRESENT_MODE_MAILBOX_KHR};
#endif
		if(PreferredModeCount == 0)
			PreferredModeCount = aPreferredModes.size();
		for(size_t PreferredModeIndex = 0; PreferredModeIndex < PreferredModeCount; PreferredModeIndex++)
		{
			const VkPresentModeKHR PreferredMode = aPreferredModes[PreferredModeIndex];
			for(const VkPresentModeKHR AvailableMode : vPresentModeList)
			{
				if(AvailableMode == PreferredMode)
				{
					VKIOMode = PreferredMode;
					return true;
				}
			}
		}

		if(RequestedMode != 0)
		{
			for(const VkPresentModeKHR AvailableMode : vPresentModeList)
			{
				if(AvailableMode == VK_PRESENT_MODE_FIFO_KHR)
				{
					log_warn("gfx/vulkan", "Requested presentation mode %d is unavailable. Falling back to FIFO.", RequestedMode);
					VKIOMode = VK_PRESENT_MODE_FIFO_KHR;
					return true;
				}
			}
		}

		if(PresentModeCount == 0)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "The device surface reported no usable presentation mode.");
			return false;
		}

		log_warn("gfx/vulkan", "Requested presentation modes were not available. Using the surface default.");
		VKIOMode = vPresentModeList[0];

		return true;
	}

	[[nodiscard]] bool GetSurfaceProperties(VkSurfaceCapabilitiesKHR &VKSurfCapabilities)
	{
		if(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_VKGPU, m_VKPresentSurface, &VKSurfCapabilities) != VK_SUCCESS)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "The device surface capabilities could not be fetched.");
			return false;
		}
		return true;
	}

	uint32_t GetNumberOfSwapImages(const VkSurfaceCapabilitiesKHR &VKCapabilities)
	{
		uint32_t ImgNumber = VKCapabilities.minImageCount + 1;
		if(IsVerbose())
		{
			dbg_msg("vulkan", "minimal swap image count %u", VKCapabilities.minImageCount);
		}
		return (VKCapabilities.maxImageCount > 0 && ImgNumber > VKCapabilities.maxImageCount) ? VKCapabilities.maxImageCount : ImgNumber;
	}

	SSwapImgViewportExtent GetSwapImageSize(const VkSurfaceCapabilitiesKHR &VKCapabilities)
	{
		VkExtent2D RetSize = {m_CanvasWidth, m_CanvasHeight};

		if(VKCapabilities.currentExtent.width == std::numeric_limits<uint32_t>::max())
		{
			RetSize.width = std::clamp<uint32_t>(RetSize.width, VKCapabilities.minImageExtent.width, VKCapabilities.maxImageExtent.width);
			RetSize.height = std::clamp<uint32_t>(RetSize.height, VKCapabilities.minImageExtent.height, VKCapabilities.maxImageExtent.height);
		}
		else
		{
			RetSize = VKCapabilities.currentExtent;
		}

		VkExtent2D AutoViewportExtent = RetSize;
		bool UsesForcedViewport = false;
		// keep this in sync with graphics_threaded AdjustViewport's check
		if(AutoViewportExtent.height > 4 * AutoViewportExtent.width / 5 && g_GraphicsForcedAspect)
		{
			AutoViewportExtent.height = 4 * AutoViewportExtent.width / 5;
			UsesForcedViewport = true;
		}

		SSwapImgViewportExtent Ext;
		Ext.m_SwapImageViewport = RetSize;
		Ext.m_ForcedViewport = AutoViewportExtent;
		Ext.m_HasForcedViewport = UsesForcedViewport;

		return Ext;
	}

	[[nodiscard]] bool GetImageUsage(const VkSurfaceCapabilitiesKHR &VKCapabilities, VkImageUsageFlags &VKOutUsage)
	{
		std::vector<VkImageUsageFlags> vOurImgUsages = OurImageUsages();
		if(vOurImgUsages.empty())
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Framebuffer image attachment types not supported.");
			return false;
		}

		VKOutUsage = vOurImgUsages[0];

		for(const auto &ImgUsage : vOurImgUsages)
		{
			VkImageUsageFlags ImgUsageFlags = ImgUsage & VKCapabilities.supportedUsageFlags;
			if(ImgUsageFlags != ImgUsage)
			{
				SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Framebuffer image attachment types not supported.");
				return false;
			}

			VKOutUsage = (VKOutUsage | ImgUsage);
		}

		return true;
	}

	VkSurfaceTransformFlagBitsKHR GetTransform(const VkSurfaceCapabilitiesKHR &VKCapabilities)
	{
		if(VKCapabilities.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
			return VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
		return VKCapabilities.currentTransform;
	}

	[[nodiscard]] bool GetFormat()
	{
		uint32_t SurfFormats = 0;
		VkResult Res = vkGetPhysicalDeviceSurfaceFormatsKHR(m_VKGPU, m_VKPresentSurface, &SurfFormats, nullptr);
		if(Res != VK_SUCCESS && Res != VK_INCOMPLETE)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "The device surface format fetching failed.");
			return false;
		}

		std::vector<VkSurfaceFormatKHR> vSurfFormatList(SurfFormats);
		Res = vkGetPhysicalDeviceSurfaceFormatsKHR(m_VKGPU, m_VKPresentSurface, &SurfFormats, vSurfFormatList.data());
		if(Res != VK_SUCCESS && Res != VK_INCOMPLETE)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "The device surface format fetching failed.");
			return false;
		}

		if(Res == VK_INCOMPLETE)
		{
			dbg_msg("vulkan", "warning: not all surface formats are requestable with your current settings.");
		}

		if(vSurfFormatList.size() == 1 && vSurfFormatList[0].format == VK_FORMAT_UNDEFINED)
		{
			m_VKSurfFormat.format = VK_FORMAT_B8G8R8A8_UNORM;
			m_VKSurfFormat.colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
			dbg_msg("vulkan", "warning: surface format was undefined. This can potentially cause bugs.");
			return true;
		}

		for(const auto &FindFormat : vSurfFormatList)
		{
			if(FindFormat.format == VK_FORMAT_B8G8R8A8_UNORM && FindFormat.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
			{
				m_VKSurfFormat = FindFormat;
				return true;
			}
			else if(FindFormat.format == VK_FORMAT_R8G8B8A8_UNORM && FindFormat.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
			{
				m_VKSurfFormat = FindFormat;
				return true;
			}
		}

		dbg_msg("vulkan", "warning: surface format was not RGBA(or variants of it). This can potentially cause weird looking images(too bright etc.).");
		m_VKSurfFormat = vSurfFormatList[0];
		return true;
	}

	[[nodiscard]] bool CreateSwapChain()
	{
		// 设备或函数指针已失效（窗口销毁后设备被清理、又走到重建 swapchain）时直接失败，
		// 交给上层报图形错误：继续调用驱动会拿空句柄进 vkGetSwapchainImagesKHR 段错误。
		if(m_VKDevice == VK_NULL_HANDLE || m_pfnCreateSwapchainKHR == nullptr || m_pfnDestroySwapchainKHR == nullptr || m_VKPresentSurface == VK_NULL_HANDLE)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Creating the swap chain failed, the Vulkan device or surface is gone.");
			return false;
		}
		VkSurfaceCapabilitiesKHR VKSurfCap;
		if(!GetSurfaceProperties(VKSurfCap))
			return false;

		VkPresentModeKHR PresentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
		if(!GetPresentationMode(PresentMode))
			return false;
		m_PresentMode = PresentMode;

		uint32_t SwapImgCount = GetNumberOfSwapImages(VKSurfCap);

#if defined(CONF_PLATFORM_MACOS)
		if(g_Config.m_QmMacosGraphicsDiagnostics != 0)
		{
			dbg_msg("perf/autodiag_vulkan", "swapchain present: vsync=%d mode=%d images=%u refresh=%d screen_refresh=%d", g_Config.m_GfxVsync, (int)PresentMode, SwapImgCount, g_Config.m_GfxRefreshRate, g_Config.m_GfxScreenRefreshRate);
		}
#endif

		m_VKSwapImgAndViewportExtent = GetSwapImageSize(VKSurfCap);

		VkImageUsageFlags UsageFlags;
		if(!GetImageUsage(VKSurfCap, UsageFlags))
			return false;

		VkSurfaceTransformFlagBitsKHR TransformFlagBits = GetTransform(VKSurfCap);

		if(!GetFormat())
			return false;

		VkSwapchainCreateInfoKHR SwapInfo{};
		SwapInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
		SwapInfo.pNext = nullptr;
		SwapInfo.flags = 0;
		SwapInfo.surface = m_VKPresentSurface;
		SwapInfo.minImageCount = SwapImgCount;
		SwapInfo.imageFormat = m_VKSurfFormat.format;
		SwapInfo.imageColorSpace = m_VKSurfFormat.colorSpace;
		SwapInfo.imageExtent = m_VKSwapImgAndViewportExtent.m_SwapImageViewport;
		SwapInfo.imageArrayLayers = 1;
		SwapInfo.imageUsage = UsageFlags;
		SwapInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
		SwapInfo.queueFamilyIndexCount = 0;
		SwapInfo.pQueueFamilyIndices = nullptr;
		SwapInfo.preTransform = TransformFlagBits;
		SwapInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
		SwapInfo.presentMode = PresentMode;
		SwapInfo.clipped = true;
		const VkResult SwapchainCreateRes = vulkan_swapchain::Replace(m_VKDevice, SwapInfo, m_VKSwapChain, m_pfnCreateSwapchainKHR, m_pfnDestroySwapchainKHR);
		const char *pCritErrorMsg = CheckVulkanCriticalError(SwapchainCreateRes);
		if(pCritErrorMsg != nullptr)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Creating the swap chain failed.", pCritErrorMsg);
			return false;
		}
		else if(SwapchainCreateRes == VK_ERROR_NATIVE_WINDOW_IN_USE_KHR)
			return false;
		else if(SwapchainCreateRes != VK_SUCCESS)
		{
			// 非致命但也没成功（例如窗口正在重建时的 VK_ERROR_INITIALIZATION_FAILED）：
			// 句柄仍是空的，继续取图像同样会崩，这里按失败返回。
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Creating the swap chain failed.");
			return false;
		}
		m_LastVulkanPresentModeConfig = g_Config.m_GfxVulkanPresentMode;
		dbg_msg("vulkan", "swapchain present: requested_mode=%d vsync=%d present_mode=%d images=%u physical=%ux%u", g_Config.m_GfxVulkanPresentMode, g_Config.m_GfxVsync, (int)PresentMode, SwapImgCount, m_VKSwapImgAndViewportExtent.m_SwapImageViewport.width, m_VKSwapImgAndViewportExtent.m_SwapImageViewport.height);

		return true;
	}

	void DestroySwapChain(bool ForceDestroy)
	{
		if(ForceDestroy && m_VKSwapChain != VK_NULL_HANDLE && m_pfnDestroySwapchainKHR != nullptr)
		{
			m_pfnDestroySwapchainKHR(m_VKDevice, m_VKSwapChain, nullptr);
		}
		if(ForceDestroy)
			m_VKSwapChain = VK_NULL_HANDLE;
	}

	[[nodiscard]] bool GetSwapChainImageHandles()
	{
		if(m_VKDevice == VK_NULL_HANDLE || m_VKSwapChain == VK_NULL_HANDLE || m_pfnGetSwapchainImagesKHR == nullptr)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Could not get swap chain images, the swap chain is gone.");
			return false;
		}
		uint32_t ImgCount = 0;
		if(m_pfnGetSwapchainImagesKHR(m_VKDevice, m_VKSwapChain, &ImgCount, nullptr) != VK_SUCCESS)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Could not get swap chain images.");
			return false;
		}

		m_SwapChainImageCount = ImgCount;

		m_vSwapChainImages.resize(ImgCount);
		if(m_pfnGetSwapchainImagesKHR(m_VKDevice, m_VKSwapChain, &ImgCount, m_vSwapChainImages.data()) != VK_SUCCESS)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Could not get swap chain images.");
			return false;
		}

		return true;
	}

	void ClearSwapChainImageHandles()
	{
		m_vSwapChainImages.clear();
	}

	void GetDeviceQueue()
	{
		vkGetDeviceQueue(m_VKDevice, m_VKGraphicsQueueIndex, 0, &m_VKGraphicsQueue);
		vkGetDeviceQueue(m_VKDevice, m_VKGraphicsQueueIndex, 0, &m_VKPresentQueue);
	}

#ifdef VK_EXT_debug_utils
	static VKAPI_ATTR VkBool32 VKAPI_CALL VKDebugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT MessageSeverity, VkDebugUtilsMessageTypeFlagsEXT MessageType, const VkDebugUtilsMessengerCallbackDataEXT *pCallbackData, void *pUserData)
	{
		if((MessageSeverity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0)
		{
			dbg_msg("vulkan_debug", "validation error: %s", pCallbackData->pMessage);
		}
		else
		{
			dbg_msg("vulkan_debug", "%s", pCallbackData->pMessage);
		}

		return VK_FALSE;
	}

	VkResult CreateDebugUtilsMessengerEXT(const VkDebugUtilsMessengerCreateInfoEXT *pCreateInfo, const VkAllocationCallbacks *pAllocator, VkDebugUtilsMessengerEXT *pDebugMessenger)
	{
		auto pfnVulkanCreateDebugUtilsFunction = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(m_VKInstance, "vkCreateDebugUtilsMessengerEXT");
		if(pfnVulkanCreateDebugUtilsFunction != nullptr)
		{
			return pfnVulkanCreateDebugUtilsFunction(m_VKInstance, pCreateInfo, pAllocator, pDebugMessenger);
		}
		else
		{
			return VK_ERROR_EXTENSION_NOT_PRESENT;
		}
	}

	void DestroyDebugUtilsMessengerEXT(VkDebugUtilsMessengerEXT &DebugMessenger)
	{
		auto pfnVulkanDestroyDebugUtilsFunction = (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(m_VKInstance, "vkDestroyDebugUtilsMessengerEXT");
		if(pfnVulkanDestroyDebugUtilsFunction != nullptr)
		{
			pfnVulkanDestroyDebugUtilsFunction(m_VKInstance, DebugMessenger, nullptr);
		}
	}
#endif

	void SetupDebugCallback()
	{
#ifdef VK_EXT_debug_utils
		VkDebugUtilsMessengerCreateInfoEXT CreateInfo = {};
		CreateInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
		CreateInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
		CreateInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT; // | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT <- too annoying
		CreateInfo.pfnUserCallback = VKDebugCallback;

		if(CreateDebugUtilsMessengerEXT(&CreateInfo, nullptr, &m_DebugMessenger) != VK_SUCCESS)
		{
			m_DebugMessenger = VK_NULL_HANDLE;
			dbg_msg("vulkan", "didn't find vulkan debug layer.");
		}
		else
		{
			dbg_msg("vulkan", "enabled vulkan debug context.");
		}
#endif
	}

	void UnregisterDebugCallback()
	{
#ifdef VK_EXT_debug_utils
		if(m_DebugMessenger != VK_NULL_HANDLE)
		{
			DestroyDebugUtilsMessengerEXT(m_DebugMessenger);
			m_DebugMessenger = VK_NULL_HANDLE;
		}
#endif
	}

	[[nodiscard]] bool CreateImageViews()
	{
		m_vSwapChainImageViewList.resize(m_SwapChainImageCount);

		for(size_t i = 0; i < m_SwapChainImageCount; i++)
		{
			VkImageViewCreateInfo CreateInfo{};
			CreateInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
			CreateInfo.image = m_vSwapChainImages[i];
			CreateInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
			CreateInfo.format = m_VKSurfFormat.format;
			CreateInfo.components.r = VK_COMPONENT_SWIZZLE_IDENTITY;
			CreateInfo.components.g = VK_COMPONENT_SWIZZLE_IDENTITY;
			CreateInfo.components.b = VK_COMPONENT_SWIZZLE_IDENTITY;
			CreateInfo.components.a = VK_COMPONENT_SWIZZLE_IDENTITY;
			CreateInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			CreateInfo.subresourceRange.baseMipLevel = 0;
			CreateInfo.subresourceRange.levelCount = 1;
			CreateInfo.subresourceRange.baseArrayLayer = 0;
			CreateInfo.subresourceRange.layerCount = 1;

			if(vkCreateImageView(m_VKDevice, &CreateInfo, nullptr, &m_vSwapChainImageViewList[i]) != VK_SUCCESS)
			{
				SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Could not create image views for the swap chain framebuffers.");
				return false;
			}
		}

		return true;
	}

	void DestroyImageViews()
	{
		for(auto &ImageView : m_vSwapChainImageViewList)
		{
			vkDestroyImageView(m_VKDevice, ImageView, nullptr);
		}

		m_vSwapChainImageViewList.clear();
	}

	[[nodiscard]] bool CreateMultiSamplerImageAttachments()
	{
		m_vSwapChainMultiSamplingImages.resize(m_SwapChainImageCount);
		if(HasMultiSampling())
		{
			for(size_t i = 0; i < m_SwapChainImageCount; ++i)
			{
				if(!CreateImage(m_VKSwapImgAndViewportExtent.m_SwapImageViewport.width, m_VKSwapImgAndViewportExtent.m_SwapImageViewport.height, 1, 1, m_VKSurfFormat.format, VK_IMAGE_TILING_OPTIMAL, m_vSwapChainMultiSamplingImages[i].m_Image, m_vSwapChainMultiSamplingImages[i].m_ImgMem, VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))
					return false;
				m_vSwapChainMultiSamplingImages[i].m_ImgView = CreateImageView(m_vSwapChainMultiSamplingImages[i].m_Image, m_VKSurfFormat.format, VK_IMAGE_VIEW_TYPE_2D, 1, 1);
				if(m_vSwapChainMultiSamplingImages[i].m_ImgView == VK_NULL_HANDLE)
				{
					SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Creating the multisample image view failed.");
					return false;
				}
			}
		}

		return true;
	}

	void DestroyMultiSamplerImageAttachments()
	{
		if(HasMultiSampling())
		{
			for(auto &MultiSampleImage : m_vSwapChainMultiSamplingImages)
			{
				if(MultiSampleImage.m_ImgView != VK_NULL_HANDLE)
					vkDestroyImageView(m_VKDevice, MultiSampleImage.m_ImgView, nullptr);
				if(MultiSampleImage.m_Image != VK_NULL_HANDLE)
					vkDestroyImage(m_VKDevice, MultiSampleImage.m_Image, nullptr);
				FreeImageMemBlock(MultiSampleImage.m_ImgMem);
				MultiSampleImage = {};
			}
		}
		m_vSwapChainMultiSamplingImages.clear();
	}

	[[nodiscard]] VkFormat RenderTargetReadbackFormat() const;
	[[nodiscard]] VkFormat SelectDepthFormat() const;
	[[nodiscard]] bool SupportsRenderTargetDepth() const;
	[[nodiscard]] bool CreateRenderTargetDepthRenderPass(VkRenderPass &RenderPass, bool Multisampled, VkFormat ColorFormat, VkFormat DepthFormat);

	[[nodiscard]] bool CreateRenderPass(VkRenderPass &RenderPass, bool ClearAttachments, bool LoadAttachments = false, VkImageLayout FinalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VkImageLayout InitialLayout = VK_IMAGE_LAYOUT_UNDEFINED, bool ForceSingleSample = false, VkFormat AttachmentFormat = VK_FORMAT_UNDEFINED, bool PreserveMultisampling = true)
	{
		if(AttachmentFormat == VK_FORMAT_UNDEFINED)
			AttachmentFormat = m_VKSurfFormat.format;

		bool HasMultiSamplingTargets = HasMultiSampling() && !ForceSingleSample;
		VkAttachmentDescription MultiSamplingColorAttachment{};
		MultiSamplingColorAttachment.format = AttachmentFormat;
		MultiSamplingColorAttachment.samples = HasMultiSamplingTargets ? GetSampleCount() : VK_SAMPLE_COUNT_1_BIT;
		MultiSamplingColorAttachment.loadOp = LoadAttachments ? VK_ATTACHMENT_LOAD_OP_LOAD : (ClearAttachments ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_DONT_CARE);
		MultiSamplingColorAttachment.storeOp = HasMultiSamplingTargets && PreserveMultisampling ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
		MultiSamplingColorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		MultiSamplingColorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		MultiSamplingColorAttachment.initialLayout = HasMultiSamplingTargets && LoadAttachments ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : InitialLayout;
		MultiSamplingColorAttachment.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

		VkAttachmentDescription ColorAttachment{};
		ColorAttachment.format = AttachmentFormat;
		ColorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
		ColorAttachment.loadOp = LoadAttachments && !HasMultiSamplingTargets ? VK_ATTACHMENT_LOAD_OP_LOAD : (ClearAttachments && !HasMultiSamplingTargets ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_DONT_CARE);
		ColorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		ColorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		ColorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		ColorAttachment.initialLayout = InitialLayout;
		ColorAttachment.finalLayout = FinalLayout;

		VkAttachmentReference MultiSamplingColorAttachmentRef{};
		MultiSamplingColorAttachmentRef.attachment = 0;
		MultiSamplingColorAttachmentRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

		VkAttachmentReference ColorAttachmentRef{};
		ColorAttachmentRef.attachment = HasMultiSamplingTargets ? 1 : 0;
		ColorAttachmentRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

		VkSubpassDescription Subpass{};
		Subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		Subpass.colorAttachmentCount = 1;
		Subpass.pColorAttachments = HasMultiSamplingTargets ? &MultiSamplingColorAttachmentRef : &ColorAttachmentRef;
		Subpass.pResolveAttachments = HasMultiSamplingTargets ? &ColorAttachmentRef : nullptr;

		std::array<VkAttachmentDescription, 2> aAttachments;
		aAttachments[0] = MultiSamplingColorAttachment;
		aAttachments[1] = ColorAttachment;

		std::array<VkSubpassDependency, 2> aDependencies{};
		aDependencies[0] = QmVulkanSwapPassDependency();
		aDependencies[1].srcSubpass = 0;
		aDependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
		aDependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		aDependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		aDependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
		aDependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

		VkRenderPassCreateInfo CreateRenderPassInfo{};
		CreateRenderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
		CreateRenderPassInfo.attachmentCount = HasMultiSamplingTargets ? 2 : 1;
		CreateRenderPassInfo.pAttachments = HasMultiSamplingTargets ? aAttachments.data() : aAttachments.data() + 1;
		CreateRenderPassInfo.subpassCount = 1;
		CreateRenderPassInfo.pSubpasses = &Subpass;
		CreateRenderPassInfo.dependencyCount = FinalLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ? 2 : 1;
		CreateRenderPassInfo.pDependencies = aDependencies.data();

		if(vkCreateRenderPass(m_VKDevice, &CreateRenderPassInfo, nullptr, &RenderPass) != VK_SUCCESS)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Creating the render pass failed.");
			return false;
		}

		return true;
	}

	void DestroyRenderPass()
	{
		if(m_VKRenderPass != VK_NULL_HANDLE)
			vkDestroyRenderPass(m_VKDevice, m_VKRenderPass, nullptr);
		if(m_VKRenderPassLoad != VK_NULL_HANDLE)
			vkDestroyRenderPass(m_VKDevice, m_VKRenderPassLoad, nullptr);
		if(m_VKRenderPassDiscard != VK_NULL_HANDLE)
			vkDestroyRenderPass(m_VKDevice, m_VKRenderPassDiscard, nullptr);
		if(m_VKRenderPassLoadDiscard != VK_NULL_HANDLE)
			vkDestroyRenderPass(m_VKDevice, m_VKRenderPassLoadDiscard, nullptr);
		m_VKRenderPassDiscard = VK_NULL_HANDLE;
		m_VKRenderPassLoadDiscard = VK_NULL_HANDLE;
		if(m_VKRenderTargetRenderPass != VK_NULL_HANDLE)
			vkDestroyRenderPass(m_VKDevice, m_VKRenderTargetRenderPass, nullptr);
		if(m_VKRenderTargetMsaaRenderPass != VK_NULL_HANDLE)
			vkDestroyRenderPass(m_VKDevice, m_VKRenderTargetMsaaRenderPass, nullptr);
		if(m_VKRenderTargetDepthRenderPass != VK_NULL_HANDLE)
			vkDestroyRenderPass(m_VKDevice, m_VKRenderTargetDepthRenderPass, nullptr);
		if(m_VKRenderTargetDepthMsaaRenderPass != VK_NULL_HANDLE)
			vkDestroyRenderPass(m_VKDevice, m_VKRenderTargetDepthMsaaRenderPass, nullptr);
		m_VKRenderPass = VK_NULL_HANDLE;
		m_VKRenderPassLoad = VK_NULL_HANDLE;
		m_VKRenderTargetRenderPass = VK_NULL_HANDLE;
		m_VKRenderTargetMsaaRenderPass = VK_NULL_HANDLE;
		m_VKRenderTargetDepthRenderPass = VK_NULL_HANDLE;
		m_VKRenderTargetDepthMsaaRenderPass = VK_NULL_HANDLE;
		m_VKDepthFormat = VK_FORMAT_UNDEFINED;
	}

	[[nodiscard]] bool CreateFramebuffers()
	{
		m_vFramebufferList.resize(m_SwapChainImageCount);

		for(size_t i = 0; i < m_SwapChainImageCount; i++)
		{
			std::array<VkImageView, 2> aAttachments = {
				m_vSwapChainMultiSamplingImages[i].m_ImgView,
				m_vSwapChainImageViewList[i]};

			bool HasMultiSamplingTargets = HasMultiSampling();

			VkFramebufferCreateInfo FramebufferInfo{};
			FramebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
			FramebufferInfo.renderPass = m_VKRenderPass;
			FramebufferInfo.attachmentCount = HasMultiSamplingTargets ? aAttachments.size() : aAttachments.size() - 1;
			FramebufferInfo.pAttachments = HasMultiSamplingTargets ? aAttachments.data() : aAttachments.data() + 1;
			FramebufferInfo.width = m_VKSwapImgAndViewportExtent.m_SwapImageViewport.width;
			FramebufferInfo.height = m_VKSwapImgAndViewportExtent.m_SwapImageViewport.height;
			FramebufferInfo.layers = 1;

			if(vkCreateFramebuffer(m_VKDevice, &FramebufferInfo, nullptr, &m_vFramebufferList[i]) != VK_SUCCESS)
			{
				SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Creating the framebuffers failed.");
				return false;
			}
		}

		return true;
	}

	void DestroyFramebuffers()
	{
		for(auto &FrameBuffer : m_vFramebufferList)
		{
			vkDestroyFramebuffer(m_VKDevice, FrameBuffer, nullptr);
		}

		m_vFramebufferList.clear();
	}

	[[nodiscard]] bool CreateDescriptorSetLayouts()
	{
		VkDescriptorSetLayoutBinding SamplerLayoutBinding{};
		SamplerLayoutBinding.binding = 0;
		SamplerLayoutBinding.descriptorCount = 1;
		SamplerLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		SamplerLayoutBinding.pImmutableSamplers = nullptr;
		SamplerLayoutBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

		std::array<VkDescriptorSetLayoutBinding, 1> aBindings = {SamplerLayoutBinding};
		VkDescriptorSetLayoutCreateInfo LayoutInfo{};
		LayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		LayoutInfo.bindingCount = aBindings.size();
		LayoutInfo.pBindings = aBindings.data();

		if(vkCreateDescriptorSetLayout(m_VKDevice, &LayoutInfo, nullptr, &m_StandardTexturedDescriptorSetLayout) != VK_SUCCESS)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Creating descriptor layout failed.");
			return false;
		}

		if(vkCreateDescriptorSetLayout(m_VKDevice, &LayoutInfo, nullptr, &m_Standard3DTexturedDescriptorSetLayout) != VK_SUCCESS)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Creating descriptor layout failed.");
			return false;
		}
		return true;
	}

	void DestroyDescriptorSetLayouts()
	{
		if(m_StandardTexturedDescriptorSetLayout != VK_NULL_HANDLE)
			vkDestroyDescriptorSetLayout(m_VKDevice, m_StandardTexturedDescriptorSetLayout, nullptr);
		if(m_Standard3DTexturedDescriptorSetLayout != VK_NULL_HANDLE)
			vkDestroyDescriptorSetLayout(m_VKDevice, m_Standard3DTexturedDescriptorSetLayout, nullptr);
		m_StandardTexturedDescriptorSetLayout = VK_NULL_HANDLE;
		m_Standard3DTexturedDescriptorSetLayout = VK_NULL_HANDLE;
	}

	[[nodiscard]] bool ShaderStage(const char *pFilename, VkShaderStageFlagBits Stage, VkPipelineShaderStageCreateInfo &Info, bool ReportError)
	{
		Info = {};
		Info.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		Info.stage = Stage;
		Info.pName = "main";
		return m_PipelineLibrary.Shader(pFilename, Info.module, [&](VkShaderModule &Module) {
			void *pBinary = nullptr;
			unsigned FileSize = 0;
			const bool Loaded = m_pStorage->ReadFile(pFilename, IStorage::TYPE_ALL, &pBinary, &FileSize);
			std::unique_ptr<void, decltype(&std::free)> pOwned(pBinary, std::free);
			if(!Loaded || !pBinary || !FileSize || FileSize % sizeof(uint32_t))
			{
				m_LastPipelineCreateResult = VK_ERROR_INITIALIZATION_FAILED;
				if(ReportError)
					SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "A shader file could not load correctly.", pFilename);
				return false;
			}
			VkShaderModuleCreateInfo CreateInfo{};
			CreateInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
			CreateInfo.codeSize = FileSize;
			CreateInfo.pCode = static_cast<const uint32_t *>(pBinary);
			const auto Result = vkCreateShaderModule(m_VKDevice, &CreateInfo, nullptr, &Module);
			if(Result != VK_SUCCESS)
			{
				m_LastPipelineCreateResult = Result;
				if(QmVulkanPipelineFailureIsFatal(Result, ReportError))
					(void)CheckVulkanResult(Result, EGfxErrorType::GFX_ERROR_TYPE_INIT, "Shader module was not created.");
			}
			return Result == VK_SUCCESS;
		});
	}

	bool GetStandardPipelineInfo(VkPipelineInputAssemblyStateCreateInfo &InputAssembly,
		VkViewport &Viewport,
		VkRect2D &Scissor,
		VkPipelineViewportStateCreateInfo &ViewportState,
		VkPipelineRasterizationStateCreateInfo &Rasterizer,
		VkPipelineMultisampleStateCreateInfo &Multisampling,
		VkPipelineColorBlendAttachmentState &ColorBlendAttachment,
		VkPipelineColorBlendStateCreateInfo &ColorBlending) const
	{
		InputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
		InputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
		InputAssembly.primitiveRestartEnable = VK_FALSE;

		Viewport.x = 0.0f;
		Viewport.y = 0.0f;
		Viewport.width = (float)m_VKSwapImgAndViewportExtent.m_SwapImageViewport.width;
		Viewport.height = (float)m_VKSwapImgAndViewportExtent.m_SwapImageViewport.height;
		Viewport.minDepth = 0.0f;
		Viewport.maxDepth = 1.0f;

		Scissor.offset = {0, 0};
		Scissor.extent = m_VKSwapImgAndViewportExtent.m_SwapImageViewport;

		ViewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
		ViewportState.viewportCount = 1;
		ViewportState.pViewports = &Viewport;
		ViewportState.scissorCount = 1;
		ViewportState.pScissors = &Scissor;

		Rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
		Rasterizer.depthClampEnable = VK_FALSE;
		Rasterizer.rasterizerDiscardEnable = VK_FALSE;
		Rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
		Rasterizer.lineWidth = 1.0f;
		Rasterizer.cullMode = VK_CULL_MODE_NONE;
		Rasterizer.frontFace = VK_FRONT_FACE_CLOCKWISE;
		Rasterizer.depthBiasEnable = VK_FALSE;

		Multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
		Multisampling.sampleShadingEnable = VK_FALSE;
		Multisampling.rasterizationSamples = GetSampleCount();

		ColorBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
		ColorBlendAttachment.blendEnable = VK_TRUE;

		ColorBlendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
		ColorBlendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		ColorBlendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
		ColorBlendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
		ColorBlendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		ColorBlendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;

		ColorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
		ColorBlending.logicOpEnable = VK_FALSE;
		ColorBlending.logicOp = VK_LOGIC_OP_COPY;
		ColorBlending.attachmentCount = 1;
		ColorBlending.pAttachments = &ColorBlendAttachment;
		ColorBlending.blendConstants[0] = 0.0f;
		ColorBlending.blendConstants[1] = 0.0f;
		ColorBlending.blendConstants[2] = 0.0f;
		ColorBlending.blendConstants[3] = 0.0f;

		return true;
	}

	template<bool ForceRequireDescriptors, size_t ArraySize, size_t DescrArraySize, size_t PushArraySize>
	[[nodiscard]] bool CreateGraphicsPipeline(const char *pVertName, const char *pFragName, SPipelineContainer &PipeContainer, uint32_t Stride, std::array<VkVertexInputAttributeDescription, ArraySize> &aInputAttr,
		std::array<VkDescriptorSetLayout, DescrArraySize> &aSetLayouts, std::array<VkPushConstantRange, PushArraySize> &aPushConstants, EVulkanBackendTextureModes TexMode,
		EVulkanBackendBlendModes BlendMode, EVulkanBackendClipModes DynamicMode, bool IsLinePrim = false, VkRenderPass RenderPass = VK_NULL_HANDLE,
		VkSampleCountFlagBits SampleCount = VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, bool EnableBlending = true, bool ReportError = true,
		const VkPipelineDepthStencilStateCreateInfo *pDepthStencil = nullptr, VkCullModeFlags CullMode = VK_CULL_MODE_NONE, VkFrontFace FrontFace = VK_FRONT_FACE_CLOCKWISE)
	{
		VkPipelineShaderStageCreateInfo aShaderStages[2];
		if(!ShaderStage(pVertName, VK_SHADER_STAGE_VERTEX_BIT, aShaderStages[0], ReportError) ||
			!ShaderStage(pFragName, VK_SHADER_STAGE_FRAGMENT_BIT, aShaderStages[1], ReportError))
			return false;

		bool HasSampler = TexMode == VULKAN_BACKEND_TEXTURE_MODE_TEXTURED;

		VkPipelineVertexInputStateCreateInfo VertexInputInfo{};
		VertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
		VkVertexInputBindingDescription BindingDescription{};
		BindingDescription.binding = 0;
		BindingDescription.stride = Stride;
		BindingDescription.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

		VertexInputInfo.vertexBindingDescriptionCount = aInputAttr.empty() ? 0u : 1u;
		VertexInputInfo.vertexAttributeDescriptionCount = aInputAttr.size();
		VertexInputInfo.pVertexBindingDescriptions = aInputAttr.empty() ? nullptr : &BindingDescription;
		VertexInputInfo.pVertexAttributeDescriptions = aInputAttr.empty() ? nullptr : aInputAttr.data();

		VkPipelineInputAssemblyStateCreateInfo InputAssembly{};
		VkViewport Viewport{};
		VkRect2D Scissor{};
		VkPipelineViewportStateCreateInfo ViewportState{};
		VkPipelineRasterizationStateCreateInfo Rasterizer{};
		VkPipelineMultisampleStateCreateInfo Multisampling{};
		VkPipelineColorBlendAttachmentState ColorBlendAttachment{};
		VkPipelineColorBlendStateCreateInfo ColorBlending{};

		GetStandardPipelineInfo(InputAssembly, Viewport, Scissor, ViewportState, Rasterizer, Multisampling, ColorBlendAttachment, ColorBlending);
		InputAssembly.topology = IsLinePrim ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
		Rasterizer.cullMode = CullMode;
		Rasterizer.frontFace = FrontFace;
		if(SampleCount != VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM)
			Multisampling.rasterizationSamples = SampleCount;
		if(!EnableBlending || BlendMode == VULKAN_BACKEND_BLEND_MODE_NONE)
			ColorBlendAttachment.blendEnable = VK_FALSE;
		if(BlendMode == VULKAN_BACKEND_BLEND_MODE_ADDITATIVE)
		{
			ColorBlendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
			ColorBlendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
			ColorBlendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
			ColorBlendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
		}

		VkPipelineLayout &PipeLayout = GetPipeLayout(PipeContainer, HasSampler, size_t(BlendMode), size_t(DynamicMode));
		VkPipeline &Pipeline = PipeContainer.m_aaaPipelines[BlendMode][DynamicMode][(size_t)HasSampler];
		VkPipeline &TargetPipeline = PipeContainer.m_aaaRenderTargetPipelines[BlendMode][DynamicMode][(size_t)HasSampler];
		PipeContainer.m_RenderTargetOnly = RenderPass == m_VKRenderTargetRenderPass || RenderPass == m_VKRenderTargetDepthRenderPass || RenderPass == m_VKRenderTargetDepthMsaaRenderPass;

		const auto Sets = std::span<const VkDescriptorSetLayout>(aSetLayouts).first(HasSampler || ForceRequireDescriptors ? aSetLayouts.size() : 0);
		const auto LayoutResult = m_PipelineLibrary.Layout(Sets, aPushConstants, PipeLayout, [&](const auto &Info, auto &Layout) {
			return vkCreatePipelineLayout(m_VKDevice, &Info, nullptr, &Layout);
		});
		if(LayoutResult != VK_SUCCESS)
		{
			m_LastPipelineCreateResult = LayoutResult;
			if(QmVulkanPipelineFailureIsFatal(LayoutResult, ReportError))
				(void)CheckVulkanResult(LayoutResult, EGfxErrorType::GFX_ERROR_TYPE_INIT, "Creating pipeline layout failed.");
			return false;
		}

		VkGraphicsPipelineCreateInfo PipelineInfo{};
		PipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
		PipelineInfo.stageCount = 2;
		PipelineInfo.pStages = aShaderStages;
		PipelineInfo.pVertexInputState = &VertexInputInfo;
		PipelineInfo.pInputAssemblyState = &InputAssembly;
		PipelineInfo.pViewportState = &ViewportState;
		PipelineInfo.pRasterizationState = &Rasterizer;
		PipelineInfo.pMultisampleState = &Multisampling;
		PipelineInfo.pDepthStencilState = pDepthStencil;
		PipelineInfo.pColorBlendState = &ColorBlending;
		PipelineInfo.layout = PipeLayout;
		PipelineInfo.renderPass = RenderPass != VK_NULL_HANDLE ? RenderPass : m_VKRenderPass;
		PipelineInfo.subpass = 0;
		PipelineInfo.basePipelineHandle = VK_NULL_HANDLE;

		std::array<VkDynamicState, 2> aDynamicStates = {
			VK_DYNAMIC_STATE_VIEWPORT,
			VK_DYNAMIC_STATE_SCISSOR,
		};

		VkPipelineDynamicStateCreateInfo DynamicStateCreate{};
		DynamicStateCreate.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
		DynamicStateCreate.dynamicStateCount = aDynamicStates.size();
		DynamicStateCreate.pDynamicStates = aDynamicStates.data();

		if(DynamicMode == VULKAN_BACKEND_CLIP_MODE_DYNAMIC_SCISSOR_AND_VIEWPORT)
		{
			PipelineInfo.pDynamicState = &DynamicStateCreate;
		}

		const VkResult PipelineResult = CreateQmVulkanGraphicsPipelines(PipelineInfo,
			RenderPass == VK_NULL_HANDLE ? m_VKRenderTargetRenderPass : VK_NULL_HANDLE, Pipeline, TargetPipeline,
			[this](const VkGraphicsPipelineCreateInfo &Info, VkPipeline &Output) {
				return vkCreateGraphicsPipelines(m_VKDevice, m_PipelineCache.Handle(), 1, &Info, nullptr, &Output);
			});
		if(PipelineResult != VK_SUCCESS)
		{
			m_LastPipelineCreateResult = PipelineResult;
			if(QmVulkanPipelineFailureIsFatal(PipelineResult, ReportError))
				(void)CheckVulkanResult(PipelineResult, EGfxErrorType::GFX_ERROR_TYPE_INIT, "Creating the graphic pipeline failed.");
			return false;
		}

		return true;
	}

	[[nodiscard]] bool CreateStandardGraphicsPipelineImpl(const char *pVertName, const char *pFragName, SPipelineContainer &PipeContainer, EVulkanBackendTextureModes TexMode, EVulkanBackendBlendModes BlendMode, EVulkanBackendClipModes DynamicMode, bool IsLinePrim)
	{
		std::array<VkVertexInputAttributeDescription, 3> aAttributeDescriptions = {};

		aAttributeDescriptions[0] = {0, 0, VK_FORMAT_R32G32_SFLOAT, 0};
		aAttributeDescriptions[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT, sizeof(float) * 2};
		aAttributeDescriptions[2] = {2, 0, VK_FORMAT_R8G8B8A8_UNORM, sizeof(float) * (2 + 2)};

		std::array<VkDescriptorSetLayout, 1> aSetLayouts = {m_StandardTexturedDescriptorSetLayout};

		std::array<VkPushConstantRange, 1> aPushConstants{};
		aPushConstants[0] = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(SUniformGPos)};

		return CreateGraphicsPipeline<false>(pVertName, pFragName, PipeContainer, sizeof(float) * (2 + 2) + sizeof(uint8_t) * 4, aAttributeDescriptions, aSetLayouts, aPushConstants, TexMode, BlendMode, DynamicMode, IsLinePrim);
	}

	[[nodiscard]] bool CreateStandardGraphicsPipeline(const char *pVertName, const char *pFragName, bool HasSampler, bool IsLinePipe)
	{
		bool Ret = true;

		EVulkanBackendTextureModes TexMode = HasSampler ? VULKAN_BACKEND_TEXTURE_MODE_TEXTURED : VULKAN_BACKEND_TEXTURE_MODE_NOT_TEXTURED;

		for(size_t i = 0; i < VULKAN_BACKEND_BLEND_MODE_COUNT; ++i)
		{
			for(size_t j = 0; j < VULKAN_BACKEND_CLIP_MODE_COUNT; ++j)
			{
				Ret &= CreateStandardGraphicsPipelineImpl(pVertName, pFragName, IsLinePipe ? m_StandardLinePipeline : m_StandardPipeline, TexMode, EVulkanBackendBlendModes(i), EVulkanBackendClipModes(j), IsLinePipe);
			}
		}

		return Ret;
	}

	[[nodiscard]] bool CreateSolidPipeline()
	{
		// 无贴图的片元程序不访问 UV。复用已有着色器，顶点程序的 UV 绑定到同一位置属性。
		if(m_VulkanInitializationComplete && !m_SolidStream)
			return true;
		std::array<VkVertexInputAttributeDescription, 3> aAttributes{};
		aAttributes[0] = {0, 0, VK_FORMAT_R32G32_SFLOAT, 0};
		aAttributes[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT, 0};
		aAttributes[2] = {2, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(GL_SSolidVertex, m_Color)};
		std::array<VkDescriptorSetLayout, 1> aLayouts = {m_StandardTexturedDescriptorSetLayout};
		std::array<VkPushConstantRange, 1> aRanges{};
		aRanges[0] = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(SUniformGPos)};
		for(size_t i = 0; i < VULKAN_BACKEND_BLEND_MODE_COUNT; ++i)
		{
			for(size_t j = 0; j < VULKAN_BACKEND_CLIP_MODE_COUNT; ++j)
			{
				const auto Create = [&](SPipelineContainer &Container, bool Lines) {
					return CreateGraphicsPipeline<false>("shader/vulkan/prim.vert.spv", "shader/vulkan/prim.frag.spv", Container,
						sizeof(GL_SSolidVertex), aAttributes, aLayouts, aRanges, VULKAN_BACKEND_TEXTURE_MODE_NOT_TEXTURED,
						EVulkanBackendBlendModes(i), EVulkanBackendClipModes(j), Lines, VK_NULL_HANDLE,
						VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, true, m_VulkanInitializationComplete);
				};
				if(Create(m_SolidPipeline, false) && Create(m_SolidLinePipeline, true))
					continue;
				// 首次初始化允许回退。重建时，已经排队的顶点必须仍能按原布局解释。
				if(m_VulkanInitializationComplete || m_HasError || m_LastPipelineCreateResult == VK_ERROR_DEVICE_LOST)
					return false;
				m_SolidPipeline.Destroy(m_VKDevice);
				m_SolidLinePipeline.Destroy(m_VKDevice);
				m_SolidStream = false;
				return true;
			}
		}
		m_SolidStream = true;
		return true;
	}

	[[nodiscard]] bool CreateStandard3DGraphicsPipelineImpl(const char *pVertName, const char *pFragName, SPipelineContainer &PipeContainer, EVulkanBackendTextureModes TexMode, EVulkanBackendBlendModes BlendMode, EVulkanBackendClipModes DynamicMode)
	{
		std::array<VkVertexInputAttributeDescription, 3> aAttributeDescriptions = {};

		aAttributeDescriptions[0] = {0, 0, VK_FORMAT_R32G32_SFLOAT, 0};
		aAttributeDescriptions[1] = {1, 0, VK_FORMAT_R8G8B8A8_UNORM, sizeof(float) * 2};
		aAttributeDescriptions[2] = {2, 0, VK_FORMAT_R32G32B32_SFLOAT, sizeof(float) * 2 + sizeof(uint8_t) * 4};

		std::array<VkDescriptorSetLayout, 1> aSetLayouts = {m_Standard3DTexturedDescriptorSetLayout};

		std::array<VkPushConstantRange, 1> aPushConstants{};
		aPushConstants[0] = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(SUniformGPos)};

		return CreateGraphicsPipeline<false>(pVertName, pFragName, PipeContainer, sizeof(float) * 2 + sizeof(uint8_t) * 4 + sizeof(float) * 3, aAttributeDescriptions, aSetLayouts, aPushConstants, TexMode, BlendMode, DynamicMode);
	}

	[[nodiscard]] bool CreateStandard3DGraphicsPipeline(const char *pVertName, const char *pFragName, bool HasSampler)
	{
		bool Ret = true;

		EVulkanBackendTextureModes TexMode = HasSampler ? VULKAN_BACKEND_TEXTURE_MODE_TEXTURED : VULKAN_BACKEND_TEXTURE_MODE_NOT_TEXTURED;

		for(size_t i = 0; i < VULKAN_BACKEND_BLEND_MODE_COUNT; ++i)
		{
			for(size_t j = 0; j < VULKAN_BACKEND_CLIP_MODE_COUNT; ++j)
			{
				Ret &= CreateStandard3DGraphicsPipelineImpl(pVertName, pFragName, m_Standard3DPipeline, TexMode, EVulkanBackendBlendModes(i), EVulkanBackendClipModes(j));
			}
		}

		return Ret;
	}

	[[nodiscard]] bool CreateTextDescriptorSetLayout()
	{
		VkDescriptorSetLayoutBinding SamplerLayoutBinding{};
		SamplerLayoutBinding.binding = 0;
		SamplerLayoutBinding.descriptorCount = 1;
		SamplerLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		SamplerLayoutBinding.pImmutableSamplers = nullptr;
		SamplerLayoutBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

		auto SamplerLayoutBinding2 = SamplerLayoutBinding;
		SamplerLayoutBinding2.binding = 1;

		std::array<VkDescriptorSetLayoutBinding, 2> aBindings = {SamplerLayoutBinding, SamplerLayoutBinding2};
		VkDescriptorSetLayoutCreateInfo LayoutInfo{};
		LayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		LayoutInfo.bindingCount = aBindings.size();
		LayoutInfo.pBindings = aBindings.data();

		if(vkCreateDescriptorSetLayout(m_VKDevice, &LayoutInfo, nullptr, &m_TextDescriptorSetLayout) != VK_SUCCESS)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Creating descriptor layout failed.");
			return false;
		}

		return true;
	}

	void DestroyTextDescriptorSetLayout()
	{
		if(m_TextDescriptorSetLayout != VK_NULL_HANDLE)
			vkDestroyDescriptorSetLayout(m_VKDevice, m_TextDescriptorSetLayout, nullptr);
		m_TextDescriptorSetLayout = VK_NULL_HANDLE;
	}

	[[nodiscard]] bool CreateTextGraphicsPipeline(const char *pVertName, const char *pFragName)
	{
		constexpr uint32_t Stride = sizeof(float) * 4 + sizeof(uint8_t) * 4;
		std::array<VkVertexInputAttributeDescription, 3> aAttributeDescriptions = {};
		aAttributeDescriptions[0] = {0, 0, VK_FORMAT_R32G32_SFLOAT, 0};
		aAttributeDescriptions[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT, sizeof(float) * 2};
		aAttributeDescriptions[2] = {2, 0, VK_FORMAT_R8G8B8A8_UNORM, sizeof(float) * (2 + 2)};

		std::array<VkDescriptorSetLayout, 1> aSetLayouts = {m_TextDescriptorSetLayout};
		std::array<VkPushConstantRange, 2> aPushConstants{};
		aPushConstants[0] = {VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(SUniformGTextPos)};
		aPushConstants[1] = {VK_SHADER_STAGE_FRAGMENT_BIT, sizeof(SUniformGTextPos) + sizeof(SUniformTextGFragmentOffset), sizeof(SUniformTextGFragmentConstants)};

		std::array<VkVertexInputAttributeDescription, 0> aStreamAttributes{};
		std::array<VkDescriptorSetLayout, 2> aOutlineLayouts = {m_TextDescriptorSetLayout, m_SpriteMultiUniformDescriptorSetLayout};
		std::array<VkPushConstantRange, 1> aOutlineRanges = {{{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(float)}}};

		bool Ret = true;
		constexpr auto TexMode = VULKAN_BACKEND_TEXTURE_MODE_TEXTURED;
		for(size_t i = 0; i < VULKAN_BACKEND_BLEND_MODE_COUNT; ++i)
		{
			for(size_t j = 0; j < VULKAN_BACKEND_CLIP_MODE_COUNT; ++j)
			{
				const auto BlendMode = EVulkanBackendBlendModes(i);
				const auto DynamicMode = EVulkanBackendClipModes(j);
				Ret &= CreateGraphicsPipeline<false>(pVertName, pFragName, m_TextPipeline, Stride,
					aAttributeDescriptions, aSetLayouts, aPushConstants, TexMode, BlendMode, DynamicMode);
				Ret &= CreateGraphicsPipeline<false>("shader/vulkan/text_stream.vert.spv", pFragName, m_TextStreamPipeline, 0,
					aStreamAttributes, aOutlineLayouts, aPushConstants, TexMode, BlendMode, DynamicMode);
				Ret &= CreateGraphicsPipeline<false>("shader/vulkan/text_outline.vert.spv", "shader/vulkan/text_outline.frag.spv", m_TextOutlinePipeline, Stride,
					aAttributeDescriptions, aOutlineLayouts, aOutlineRanges, TexMode, BlendMode, DynamicMode);
			}
		}

		return Ret;
	}

	template<bool HasSampler>
	[[nodiscard]] bool CreateTileGraphicsPipelineImpl(const char *pVertName, const char *pFragName, bool IsBorder, SPipelineContainer &PipeContainer, EVulkanBackendTextureModes TexMode, EVulkanBackendBlendModes BlendMode, EVulkanBackendClipModes DynamicMode)
	{
		std::array<VkVertexInputAttributeDescription, HasSampler ? 2 : 1> aAttributeDescriptions = {};
		aAttributeDescriptions[0] = {0, 0, VK_FORMAT_R32G32_SFLOAT, 0};
		if(HasSampler)
			aAttributeDescriptions[1] = {1, 0, VK_FORMAT_R8G8B8A8_UINT, sizeof(float) * 2};

		std::array<VkDescriptorSetLayout, 1> aSetLayouts;
		aSetLayouts[0] = m_Standard3DTexturedDescriptorSetLayout;

		uint32_t VertPushConstantSize = sizeof(SUniformTileGPos);
		if(IsBorder)
			VertPushConstantSize = sizeof(SUniformTileGPosBorder);

		uint32_t FragPushConstantSize = sizeof(SUniformTileGVertColor);

		std::array<VkPushConstantRange, 2> aPushConstants{};
		aPushConstants[0] = {VK_SHADER_STAGE_VERTEX_BIT, 0, VertPushConstantSize};
		aPushConstants[1] = {VK_SHADER_STAGE_FRAGMENT_BIT, sizeof(SUniformTileGPosBorder) + sizeof(SUniformTileGVertColorAlign), FragPushConstantSize};

		return CreateGraphicsPipeline<false>(pVertName, pFragName, PipeContainer, HasSampler ? (sizeof(float) * 2 + sizeof(uint8_t) * 4) : (sizeof(float) * 2), aAttributeDescriptions, aSetLayouts, aPushConstants, TexMode, BlendMode, DynamicMode);
	}

	template<bool HasSampler>
	[[nodiscard]] bool CreateTileGraphicsPipeline(const char *pVertName, const char *pFragName, bool IsBorder)
	{
		bool Ret = true;

		EVulkanBackendTextureModes TexMode = HasSampler ? VULKAN_BACKEND_TEXTURE_MODE_TEXTURED : VULKAN_BACKEND_TEXTURE_MODE_NOT_TEXTURED;

		for(size_t i = 0; i < VULKAN_BACKEND_BLEND_MODE_COUNT; ++i)
		{
			for(size_t j = 0; j < VULKAN_BACKEND_CLIP_MODE_COUNT; ++j)
			{
				Ret &= CreateTileGraphicsPipelineImpl<HasSampler>(pVertName, pFragName, IsBorder, !IsBorder ? m_TilePipeline : m_TileBorderPipeline, TexMode, EVulkanBackendBlendModes(i), EVulkanBackendClipModes(j));
			}
		}

		return Ret;
	}

	[[nodiscard]] bool CreatePrimExGraphicsPipelineImpl(const char *pVertName, const char *pFragName, bool Rotationless, SPipelineContainer &PipeContainer, EVulkanBackendTextureModes TexMode, EVulkanBackendBlendModes BlendMode, EVulkanBackendClipModes DynamicMode)
	{
		std::array<VkVertexInputAttributeDescription, 3> aAttributeDescriptions = {};
		aAttributeDescriptions[0] = {0, 0, VK_FORMAT_R32G32_SFLOAT, 0};
		aAttributeDescriptions[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT, sizeof(float) * 2};
		aAttributeDescriptions[2] = {2, 0, VK_FORMAT_R8G8B8A8_UNORM, sizeof(float) * (2 + 2)};

		std::array<VkDescriptorSetLayout, 1> aSetLayouts;
		aSetLayouts[0] = m_StandardTexturedDescriptorSetLayout;
		uint32_t VertPushConstantSize = sizeof(SUniformPrimExGPos);
		if(Rotationless)
			VertPushConstantSize = sizeof(SUniformPrimExGPosRotationless);

		uint32_t FragPushConstantSize = sizeof(SUniformPrimExGVertColor);

		std::array<VkPushConstantRange, 2> aPushConstants{};
		aPushConstants[0] = {VK_SHADER_STAGE_VERTEX_BIT, 0, VertPushConstantSize};
		aPushConstants[1] = {VK_SHADER_STAGE_FRAGMENT_BIT, sizeof(SUniformPrimExGPos) + sizeof(SUniformPrimExGVertColorAlign), FragPushConstantSize};

		return CreateGraphicsPipeline<false>(pVertName, pFragName, PipeContainer, sizeof(float) * (2 + 2) + sizeof(uint8_t) * 4, aAttributeDescriptions, aSetLayouts, aPushConstants, TexMode, BlendMode, DynamicMode);
	}

	[[nodiscard]] bool CreatePrimExGraphicsPipeline(const char *pVertName, const char *pFragName, bool HasSampler, bool Rotationless)
	{
		bool Ret = true;

		EVulkanBackendTextureModes TexMode = HasSampler ? VULKAN_BACKEND_TEXTURE_MODE_TEXTURED : VULKAN_BACKEND_TEXTURE_MODE_NOT_TEXTURED;

		for(size_t i = 0; i < VULKAN_BACKEND_BLEND_MODE_COUNT; ++i)
		{
			for(size_t j = 0; j < VULKAN_BACKEND_CLIP_MODE_COUNT; ++j)
			{
				Ret &= CreatePrimExGraphicsPipelineImpl(pVertName, pFragName, Rotationless, Rotationless ? m_PrimExRotationlessPipeline : m_PrimExPipeline, TexMode, EVulkanBackendBlendModes(i), EVulkanBackendClipModes(j));
			}
		}

		return Ret;
	}

	[[nodiscard]] bool CreateUniformDescriptorSetLayout(VkDescriptorSetLayout &SetLayout, VkShaderStageFlags StageFlags)
	{
		VkDescriptorSetLayoutBinding SamplerLayoutBinding{};
		SamplerLayoutBinding.binding = 1;
		SamplerLayoutBinding.descriptorCount = 1;
		SamplerLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
		SamplerLayoutBinding.pImmutableSamplers = nullptr;
		SamplerLayoutBinding.stageFlags = StageFlags;

		std::array<VkDescriptorSetLayoutBinding, 1> aBindings = {SamplerLayoutBinding};
		VkDescriptorSetLayoutCreateInfo LayoutInfo{};
		LayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		LayoutInfo.bindingCount = aBindings.size();
		LayoutInfo.pBindings = aBindings.data();

		if(vkCreateDescriptorSetLayout(m_VKDevice, &LayoutInfo, nullptr, &SetLayout) != VK_SUCCESS)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Creating descriptor layout failed.");
			return false;
		}
		return true;
	}

	[[nodiscard]] bool CreateSpriteMultiUniformDescriptorSetLayout()
	{
		return CreateUniformDescriptorSetLayout(m_SpriteMultiUniformDescriptorSetLayout, VK_SHADER_STAGE_VERTEX_BIT);
	}

	[[nodiscard]] bool CreateQuadUniformDescriptorSetLayout()
	{
		return CreateUniformDescriptorSetLayout(m_QuadUniformDescriptorSetLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
	}

	void DestroyUniformDescriptorSetLayouts()
	{
		if(m_QuadUniformDescriptorSetLayout != VK_NULL_HANDLE)
			vkDestroyDescriptorSetLayout(m_VKDevice, m_QuadUniformDescriptorSetLayout, nullptr);
		if(m_SpriteMultiUniformDescriptorSetLayout != VK_NULL_HANDLE)
			vkDestroyDescriptorSetLayout(m_VKDevice, m_SpriteMultiUniformDescriptorSetLayout, nullptr);
		m_QuadUniformDescriptorSetLayout = VK_NULL_HANDLE;
		m_SpriteMultiUniformDescriptorSetLayout = VK_NULL_HANDLE;
	}

	// 着色器仍可寻址整个原始 8 KiB 数组。多个实例批次顺序打包进同一块，
	// 通过动态偏移选择各自的数据，不为每次 draw 单独分配描述符或整片数组。
	static constexpr size_t UNIFORM_RANGE = 512 * sizeof(IGraphics::SRenderSpriteInfo);
	static_assert(UNIFORM_RANGE <= TFrameStream::PAGE_SIZE && TFrameStream::PAGE_SIZE < SDescriptorBinding::STATIC_OFFSET);

	[[nodiscard]] bool CreateUniformDescriptorSet(size_t RenderThreadIndex, VkDescriptorSetLayout Layout, SDeviceDescriptorSet &Set, VkBuffer Buffer)
	{
		VkDescriptorSetAllocateInfo Allocation{};
		Allocation.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		Allocation.descriptorSetCount = 1;
		Allocation.pSetLayouts = &Layout;
		auto &Stats = DrawProfileStats(RenderThreadIndex);
		if(!GetDescriptorPoolForAlloc(Allocation.descriptorPool, m_vUniformBufferDescrPools[RenderThreadIndex], &Set, 1, &Stats))
			return false;
		if(vkAllocateDescriptorSets(m_VKDevice, &Allocation, &Set.m_Descriptor) != VK_SUCCESS)
		{
			Set.m_Descriptor = VK_NULL_HANDLE;
			FreeDescriptorSetFromPool(Set);
			return false;
		}
		++Stats.m_DescriptorAllocations;

		const VkDescriptorBufferInfo Info{Buffer, 0, UNIFORM_RANGE};
		VkWriteDescriptorSet Write{};
		Write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		Write.dstSet = Set.m_Descriptor;
		Write.dstBinding = 1;
		Write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
		Write.descriptorCount = 1;
		Write.pBufferInfo = &Info;
		vkUpdateDescriptorSets(m_VKDevice, 1, &Write, 0, nullptr);
		++Stats.m_DescriptorUpdates;
		return true;
	}

	template<size_t Slots>
	[[nodiscard]] bool CreateSpriteBatchPipeline(SPipelineContainer &Pipeline, const char *pVertex, const char *pFragment, bool Required)
	{
		static_assert(Slots == 3 || Slots == 5 || Slots == 7);
		static_assert(Slots <= TSpriteCommand::MAX_TEXTURES);
		std::array<VkDescriptorSetLayout, 1 + Slots> aLayouts;
		aLayouts.fill(m_StandardTexturedDescriptorSetLayout);
		aLayouts[0] = m_SpriteMultiUniformDescriptorSetLayout;
		std::array<VkVertexInputAttributeDescription, 0> aAttributes{};
		std::array<VkPushConstantRange, 0> aRanges{};
		for(size_t i = 0; i < VULKAN_BACKEND_BLEND_MODE_COUNT; ++i)
		{
			for(size_t j = 0; j < VULKAN_BACKEND_CLIP_MODE_COUNT; ++j)
			{
				if(!CreateGraphicsPipeline<true>(pVertex, pFragment, Pipeline, 0,
					   aAttributes, aLayouts, aRanges, VULKAN_BACKEND_TEXTURE_MODE_TEXTURED, EVulkanBackendBlendModes(i), EVulkanBackendClipModes(j),
					   false, VK_NULL_HANDLE, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, true, Required))
					return false;
			}
		}
		return true;
	}

	template<size_t Slots>
	[[nodiscard]] bool CreateSpriteLayersPipeline()
	{
		const char *pFragment = Slots == 7 ? "shader/vulkan/spritelayers_seven.frag.spv" :
					Slots == 5 ? "shader/vulkan/spritelayers_wide.frag.spv" : "shader/vulkan/spritelayers.frag.spv";
		if(!CreateSpriteBatchPipeline<Slots>(m_SpriteLayersPipeline, "shader/vulkan/spritelayers.vert.spv", pFragment, true))
			return false;

		// 仅初始化时可退回 CPU 展开。重建交换链时，队列中可能已有按已发布能力编码的网格。
		if(m_VulkanInitializationComplete && !m_MaterialGridEnabled)
			return true;
		const char *pGridFragment = Slots == 7 ? "shader/vulkan/materialgrid_seven.frag.spv" :
					    Slots == 5 ? "shader/vulkan/materialgrid_wide.frag.spv" : "shader/vulkan/materialgrid.frag.spv";
		const bool Created = CreateSpriteBatchPipeline<Slots>(m_MaterialGridPipeline,
			"shader/vulkan/materialgrid.vert.spv", pGridFragment,
			m_VulkanInitializationComplete);
		if(m_VulkanInitializationComplete)
			return Created;
		m_MaterialGridEnabled = Created;
		if(!Created)
		{
			m_MaterialGridPipeline.Destroy(m_VKDevice);
			if(m_HasError || m_LastPipelineCreateResult == VK_ERROR_DEVICE_LOST)
				return false;
			log_warn("gfx/vulkan", "Material grid pipeline unavailable, using streamed vertices.");
		}
		return true;
	}

	[[nodiscard]] bool CreateSpriteMultiGraphicsPipeline(const char *pVertName, const char *pFragName)
	{
		constexpr uint32_t Stride = sizeof(float) * 4 + sizeof(uint8_t) * 4;
		std::array<VkVertexInputAttributeDescription, 3> aAttributeDescriptions = {};
		aAttributeDescriptions[0] = {0, 0, VK_FORMAT_R32G32_SFLOAT, 0};
		aAttributeDescriptions[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT, sizeof(float) * 2};
		aAttributeDescriptions[2] = {2, 0, VK_FORMAT_R8G8B8A8_UNORM, sizeof(float) * (2 + 2)};

		std::array<VkDescriptorSetLayout, 2> aSetLayouts = {m_StandardTexturedDescriptorSetLayout, m_SpriteMultiUniformDescriptorSetLayout};
		std::array<VkPushConstantRange, 2> aPushConstants{};
		aPushConstants[0] = {VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(SUniformSpriteMultiGPos)};
		aPushConstants[1] = {VK_SHADER_STAGE_FRAGMENT_BIT, sizeof(SUniformSpriteMultiGPos) + sizeof(SUniformSpriteMultiGVertColorAlign), sizeof(SUniformSpriteMultiGVertColor)};

		std::array<VkPushConstantRange, 1> aColoredRanges = {{{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(SUniformSpriteMultiGPos)}}};

		bool Ret = true;
		constexpr auto TexMode = VULKAN_BACKEND_TEXTURE_MODE_TEXTURED;
		for(size_t i = 0; i < VULKAN_BACKEND_BLEND_MODE_COUNT; ++i)
		{
			for(size_t j = 0; j < VULKAN_BACKEND_CLIP_MODE_COUNT; ++j)
			{
				const auto BlendMode = EVulkanBackendBlendModes(i);
				const auto DynamicMode = EVulkanBackendClipModes(j);
				Ret &= CreateGraphicsPipeline<false>(pVertName, pFragName, m_SpriteMultiPipeline, Stride,
					aAttributeDescriptions, aSetLayouts, aPushConstants, TexMode, BlendMode, DynamicMode);
				Ret &= CreateGraphicsPipeline<false>("shader/vulkan/spritemulti_colored.vert.spv", "shader/vulkan/spritemulti_colored.frag.spv", m_SpriteMultiColoredPipeline, Stride,
					aAttributeDescriptions, aSetLayouts, aColoredRanges, TexMode, BlendMode, DynamicMode);
			}
		}

		return Ret;
	}

	[[nodiscard]] bool CreateSpriteMultiPushGraphicsPipeline(const char *pVertName, const char *pFragName)
	{
		constexpr uint32_t Stride = sizeof(float) * 4 + sizeof(uint8_t) * 4;
		std::array<VkVertexInputAttributeDescription, 3> aAttributeDescriptions = {};
		aAttributeDescriptions[0] = {0, 0, VK_FORMAT_R32G32_SFLOAT, 0};
		aAttributeDescriptions[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT, sizeof(float) * 2};
		aAttributeDescriptions[2] = {2, 0, VK_FORMAT_R8G8B8A8_UNORM, sizeof(float) * (2 + 2)};

		std::array<VkDescriptorSetLayout, 1> aSetLayouts = {m_StandardTexturedDescriptorSetLayout};
		std::array<VkPushConstantRange, 2> aPushConstants{};
		aPushConstants[0] = {VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(SUniformSpriteMultiPushGPos)};
		aPushConstants[1] = {VK_SHADER_STAGE_FRAGMENT_BIT, sizeof(SUniformSpriteMultiPushGPos), sizeof(SUniformSpriteMultiPushGVertColor)};

		std::array<VkPushConstantRange, 1> aColoredRanges = {{{VK_SHADER_STAGE_VERTEX_BIT, 0, COLORED_PUSH_SIZE}}};

		bool Ret = true;
		constexpr auto TexMode = VULKAN_BACKEND_TEXTURE_MODE_TEXTURED;
		for(size_t i = 0; i < VULKAN_BACKEND_BLEND_MODE_COUNT; ++i)
		{
			for(size_t j = 0; j < VULKAN_BACKEND_CLIP_MODE_COUNT; ++j)
			{
				const auto BlendMode = EVulkanBackendBlendModes(i);
				const auto DynamicMode = EVulkanBackendClipModes(j);
				Ret &= CreateGraphicsPipeline<false>(pVertName, pFragName, m_SpriteMultiPushPipeline, Stride,
					aAttributeDescriptions, aSetLayouts, aPushConstants, TexMode, BlendMode, DynamicMode);
				Ret &= CreateGraphicsPipeline<false>("shader/vulkan/spritemulti_colored_push.vert.spv", "shader/vulkan/spritemulti_colored.frag.spv", m_SpriteMultiColoredPushPipeline, Stride,
					aAttributeDescriptions, aSetLayouts, aColoredRanges, TexMode, BlendMode, DynamicMode);
			}
		}

		return Ret;
	}

	template<bool IsTextured>
	[[nodiscard]] bool CreateQuadGraphicsPipelineImpl(const char *pVertName, const char *pFragName, SPipelineContainer &PipeContainer, EVulkanBackendTextureModes TexMode, EVulkanBackendBlendModes BlendMode, EVulkanBackendClipModes DynamicMode)
	{
		std::array<VkVertexInputAttributeDescription, IsTextured ? 3 : 2> aAttributeDescriptions = {};
		aAttributeDescriptions[0] = {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0};
		aAttributeDescriptions[1] = {1, 0, VK_FORMAT_R8G8B8A8_UNORM, sizeof(float) * 4};
		if(IsTextured)
			aAttributeDescriptions[2] = {2, 0, VK_FORMAT_R32G32_SFLOAT, sizeof(float) * 4 + sizeof(uint8_t) * 4};

		std::array<VkDescriptorSetLayout, IsTextured ? 2 : 1> aSetLayouts;
		if(IsTextured)
		{
			aSetLayouts[0] = m_StandardTexturedDescriptorSetLayout;
			aSetLayouts[1] = m_QuadUniformDescriptorSetLayout;
		}
		else
		{
			aSetLayouts[0] = m_QuadUniformDescriptorSetLayout;
		}

		uint32_t PushConstantSize = sizeof(SUniformQuadGPos);

		std::array<VkPushConstantRange, 1> aPushConstants{};
		aPushConstants[0] = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, PushConstantSize};

		return CreateGraphicsPipeline<true>(pVertName, pFragName, PipeContainer, sizeof(float) * 4 + sizeof(uint8_t) * 4 + (IsTextured ? (sizeof(float) * 2) : 0), aAttributeDescriptions, aSetLayouts, aPushConstants, TexMode, BlendMode, DynamicMode);
	}

	template<bool HasSampler>
	[[nodiscard]] bool CreateQuadGraphicsPipeline(const char *pVertName, const char *pFragName)
	{
		bool Ret = true;

		EVulkanBackendTextureModes TexMode = HasSampler ? VULKAN_BACKEND_TEXTURE_MODE_TEXTURED : VULKAN_BACKEND_TEXTURE_MODE_NOT_TEXTURED;

		for(size_t i = 0; i < VULKAN_BACKEND_BLEND_MODE_COUNT; ++i)
		{
			for(size_t j = 0; j < VULKAN_BACKEND_CLIP_MODE_COUNT; ++j)
			{
				Ret &= CreateQuadGraphicsPipelineImpl<HasSampler>(pVertName, pFragName, m_QuadPipeline, TexMode, EVulkanBackendBlendModes(i), EVulkanBackendClipModes(j));
			}
		}

		return Ret;
	}

	[[nodiscard]] bool CreateMediaIslandSdfGraphicsPipeline(const char *pVertName, const char *pFragName);

	[[nodiscard]] bool CreateRoundedRectSdfGraphicsPipeline(const char *pVertName, const char *pFragName);
	[[nodiscard]] bool CreateRoundedRectSdfTextureGraphicsPipeline(const char *pVertName, const char *pFragName);

	[[nodiscard]] bool CreateProceduralRingGraphicsPipeline(const char *pVertName, const char *pFragName);
	[[nodiscard]] bool CreateProceduralEntityBatchGraphicsPipeline(const char *pVertName, const char *pFragName);

	[[nodiscard]] bool CreateGaussianBlurGraphicsPipeline(const char *pVertName, const char *pFragName);

	template<bool IsTextured>
	[[nodiscard]] bool CreateQuadGroupedGraphicsPipelineImpl(const char *pVertName, const char *pFragName, SPipelineContainer &PipeContainer, EVulkanBackendTextureModes TexMode, EVulkanBackendBlendModes BlendMode, EVulkanBackendClipModes DynamicMode)
	{
		std::array<VkVertexInputAttributeDescription, IsTextured ? 3 : 2> aAttributeDescriptions = {};
		aAttributeDescriptions[0] = {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0};
		aAttributeDescriptions[1] = {1, 0, VK_FORMAT_R8G8B8A8_UNORM, sizeof(float) * 4};
		if(IsTextured)
			aAttributeDescriptions[2] = {2, 0, VK_FORMAT_R32G32_SFLOAT, sizeof(float) * 4 + sizeof(uint8_t) * 4};

		std::array<VkDescriptorSetLayout, 1> aSetLayouts;
		aSetLayouts[0] = m_StandardTexturedDescriptorSetLayout;

		uint32_t PushConstantSize = sizeof(SUniformQuadGroupedGPos);

		std::array<VkPushConstantRange, 1> aPushConstants{};
		aPushConstants[0] = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, PushConstantSize};

		return CreateGraphicsPipeline<false>(pVertName, pFragName, PipeContainer, sizeof(float) * 4 + sizeof(uint8_t) * 4 + (IsTextured ? (sizeof(float) * 2) : 0), aAttributeDescriptions, aSetLayouts, aPushConstants, TexMode, BlendMode, DynamicMode);
	}

	template<bool HasSampler>
	[[nodiscard]] bool CreateQuadGroupedGraphicsPipeline(const char *pVertName, const char *pFragName)
	{
		bool Ret = true;

		EVulkanBackendTextureModes TexMode = HasSampler ? VULKAN_BACKEND_TEXTURE_MODE_TEXTURED : VULKAN_BACKEND_TEXTURE_MODE_NOT_TEXTURED;

		for(size_t i = 0; i < VULKAN_BACKEND_BLEND_MODE_COUNT; ++i)
		{
			for(size_t j = 0; j < VULKAN_BACKEND_CLIP_MODE_COUNT; ++j)
			{
				Ret &= CreateQuadGroupedGraphicsPipelineImpl<HasSampler>(pVertName, pFragName, m_QuadGroupedPipeline, TexMode, EVulkanBackendBlendModes(i), EVulkanBackendClipModes(j));
			}
		}

		return Ret;
	}

	[[nodiscard]] bool CreateCommandPool()
	{
		VkCommandPoolCreateInfo CreatePoolInfo{};
		CreatePoolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
		CreatePoolInfo.queueFamilyIndex = m_VKGraphicsQueueIndex;
		CreatePoolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;

		m_vCommandPools.resize(m_ThreadCount);
		for(size_t i = 0; i < m_ThreadCount; ++i)
		{
			if(vkCreateCommandPool(m_VKDevice, &CreatePoolInfo, nullptr, &m_vCommandPools[i]) != VK_SUCCESS)
			{
				SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Creating the command pool failed.");
				return false;
			}
		}
		return true;
	}

	void DestroyCommandPool()
	{
#if defined(QMCLIENT_TRACY_ENABLED)
		if(m_pTracyVkCtx != nullptr)
		{
			tracy::DestroyVkContext(m_pTracyVkCtx);
			m_pTracyVkCtx = nullptr;
		}
#endif
		for(auto &CommandPool : m_vCommandPools)
		{
			if(CommandPool != VK_NULL_HANDLE)
				vkDestroyCommandPool(m_VKDevice, CommandPool, nullptr);
		}
		m_vCommandPools.clear();
		m_ReadbackCommandBuffer = VK_NULL_HANDLE;
	}

	[[nodiscard]] bool CreateCommandBuffers()
	{
		m_vHelperThreadDrawCommandBuffers.resize(m_ThreadCount);
		VkCommandBufferAllocateInfo Info{};
		Info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
		Info.commandPool = m_vCommandPools[0];
		Info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		Info.commandBufferCount = 2;
		for(auto &Frame : m_vFrames)
		{
			Frame.m_vWorkers.resize(m_ThreadCount - 1);
			if(!CheckVulkanResult(vkAllocateCommandBuffers(m_VKDevice, &Info, Frame.m_aPrimary.data()), GFX_ERROR_TYPE_INIT, "Allocating frame command buffers failed."))
				return false;
		}
		if(m_ThreadCount > 1)
		{
			// 主线程的 secondary 由交换链分段按需申请，只给真实的录制线程预分配。
			std::vector<VkCommandBuffer> vBuffers(m_vFrames.size());
			Info.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
			Info.commandBufferCount = static_cast<uint32_t>(vBuffers.size());
			for(size_t Thread = 1; Thread < m_ThreadCount; ++Thread)
			{
				Info.commandPool = m_vCommandPools[Thread];
				if(!CheckVulkanResult(vkAllocateCommandBuffers(m_VKDevice, &Info, vBuffers.data()), GFX_ERROR_TYPE_INIT, "Allocating worker command buffers failed."))
					return false;
				for(size_t i = 0; i < m_vFrames.size(); ++i)
					m_vFrames[i].m_vWorkers[Thread - 1].m_CommandBuffer = vBuffers[i];
			}
		}
		return true;
	}

	void DestroyCommandBuffer()
	{
		// 部分初始化失败也沿用工作线程、交换链分段、上传、主绘制的释放次序。
		for(size_t Pool = 1; Pool < m_vCommandPools.size(); ++Pool)
		{
			if(m_vCommandPools[Pool] == VK_NULL_HANDLE)
				continue;
			for(const auto &Frame : m_vFrames)
			{
				if(Pool <= Frame.m_vWorkers.size() && Frame.m_vWorkers[Pool - 1].m_CommandBuffer != VK_NULL_HANDLE)
					vkFreeCommandBuffers(m_VKDevice, m_vCommandPools[Pool], 1, &Frame.m_vWorkers[Pool - 1].m_CommandBuffer);
			}
		}
		if(!m_vCommandPools.empty() && m_vCommandPools[0] != VK_NULL_HANDLE)
		{
			for(auto &Frame : m_vFrames)
				FreeQmVulkanCommandBuffers(m_vCommandPools[0], Frame.m_vSwapSegments, [this](VkCommandPool Pool, uint32_t Count, const VkCommandBuffer *pBuffers) {
					vkFreeCommandBuffers(m_VKDevice, Pool, Count, pBuffers);
				});
			for(auto &Frame : m_vFrames)
			{
				if(Frame.Upload() != VK_NULL_HANDLE)
					vkFreeCommandBuffers(m_VKDevice, m_vCommandPools[0], 1, &Frame.Upload());
			}
			for(auto &Frame : m_vFrames)
			{
				if(Frame.Draw() != VK_NULL_HANDLE)
					vkFreeCommandBuffers(m_VKDevice, m_vCommandPools[0], 1, &Frame.Draw());
			}
		}
		m_vFrames.clear();
		m_vHelperThreadDrawCommandBuffers.clear();
	}

	void CreateFrameTimestampQueries()
	{
		m_vFrameTimestampQueriesPending.clear();
		m_vMemoryTimestampQueries.clear();
		if(!m_FrameTimestampQueriesSupported)
			return;

		VkQueryPoolCreateInfo QueryPoolInfo{};
		QueryPoolInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
		QueryPoolInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
		QueryPoolInfo.queryCount = m_SwapChainImageCount * TIMESTAMP_QUERIES_PER_IMAGE;

		if(vkCreateQueryPool(m_VKDevice, &QueryPoolInfo, nullptr, &m_FrameTimestampQueryPool) != VK_SUCCESS)
		{
			m_FrameTimestampQueriesSupported = false;
			m_FrameTimestampQueryPool = VK_NULL_HANDLE;
			if(IsVerbose())
			{
				dbg_msg("vulkan", "frame timestamp query pool creation failed; gpu frame time profiling disabled.");
			}
			return;
		}

		m_vFrameTimestampQueriesPending.resize(m_SwapChainImageCount, false);
		m_vMemoryTimestampQueries.resize(m_SwapChainImageCount);
	}

	void DestroyFrameTimestampQueries()
	{
		if(m_FrameTimestampQueryPool != VK_NULL_HANDLE)
		{
			vkDestroyQueryPool(m_VKDevice, m_FrameTimestampQueryPool, nullptr);
			m_FrameTimestampQueryPool = VK_NULL_HANDLE;
		}
		m_vFrameTimestampQueriesPending.clear();
		m_vMemoryTimestampQueries.clear();
	}

	[[nodiscard]] bool CreateSyncObjects()
	{
		VkSemaphoreCreateInfo CreateSemaphoreInfo{};
		CreateSemaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

		VkFenceCreateInfo FenceInfo{};
		FenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
		FenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;

		if(vkCreateSemaphore(m_VKDevice, &CreateSemaphoreInfo, nullptr, &m_AcquireImageSemaphore) != VK_SUCCESS)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Creating acquire next image semaphore failed.");
			return false;
		}
		for(auto &Frame : m_vFrames)
		{
			if(vkCreateSemaphore(m_VKDevice, &CreateSemaphoreInfo, nullptr, &Frame.m_PresentReady) != VK_SUCCESS ||
				vkCreateSemaphore(m_VKDevice, &CreateSemaphoreInfo, nullptr, &Frame.m_BusyAcquire) != VK_SUCCESS ||
				vkCreateFence(m_VKDevice, &FenceInfo, nullptr, &Frame.m_SubmitFence) != VK_SUCCESS ||
				vkCreateFence(m_VKDevice, &FenceInfo, nullptr, &Frame.m_UploadFence) != VK_SUCCESS)
			{
				SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Creating swap chain sync objects(fences, semaphores) failed.");
				return false;
			}
		}

		return true;
	}

	void DestroySyncObjects()
	{
		for(auto &Frame : m_vFrames)
		{
			if(Frame.m_BusyAcquire != VK_NULL_HANDLE)
				vkDestroySemaphore(m_VKDevice, std::exchange(Frame.m_BusyAcquire, VkSemaphore{}), nullptr);
			if(Frame.m_PresentReady != VK_NULL_HANDLE)
				vkDestroySemaphore(m_VKDevice, std::exchange(Frame.m_PresentReady, VkSemaphore{}), nullptr);
			if(Frame.m_SubmitFence != VK_NULL_HANDLE)
				vkDestroyFence(m_VKDevice, std::exchange(Frame.m_SubmitFence, VkFence{}), nullptr);
			if(Frame.m_UploadFence != VK_NULL_HANDLE)
				vkDestroyFence(m_VKDevice, std::exchange(Frame.m_UploadFence, VkFence{}), nullptr);
		}
		if(m_AcquireImageSemaphore != VK_NULL_HANDLE)
			vkDestroySemaphore(m_VKDevice, m_AcquireImageSemaphore, nullptr);
		m_AcquireImageSemaphore = VK_NULL_HANDLE;
	}

	/*************
	 * SWAP CHAIN
	 **************/

	void CleanupVulkanSwapChain(bool ForceSwapChainDestruct, bool InitializationFailure = false)
	{
		m_StandardPipeline.Destroy(m_VKDevice);
		m_SolidPipeline.Destroy(m_VKDevice);
		m_SolidLinePipeline.Destroy(m_VKDevice);
		m_StandardLinePipeline.Destroy(m_VKDevice);
		m_Standard3DPipeline.Destroy(m_VKDevice);
		m_TextPipeline.Destroy(m_VKDevice);
		m_TextOutlinePipeline.Destroy(m_VKDevice);
		m_TextStreamPipeline.Destroy(m_VKDevice);
		m_TilePipeline.Destroy(m_VKDevice);
		m_TileBorderPipeline.Destroy(m_VKDevice);
		m_PrimExPipeline.Destroy(m_VKDevice);
		m_PrimExRotationlessPipeline.Destroy(m_VKDevice);
		m_SpriteMultiPipeline.Destroy(m_VKDevice);
		m_SpriteMultiPushPipeline.Destroy(m_VKDevice);
		m_SpriteMultiColoredPipeline.Destroy(m_VKDevice);
		m_SpriteMultiColoredPushPipeline.Destroy(m_VKDevice);
		m_SpriteLayersPipeline.Destroy(m_VKDevice);
		m_MaterialGridPipeline.Destroy(m_VKDevice);
		m_QuadPipeline.Destroy(m_VKDevice);
		m_QuadGroupedPipeline.Destroy(m_VKDevice);
		CleanupQmPipelines();

		DestroyFramebuffers();

		DestroyRenderPass();

		DestroyMultiSamplerImageAttachments();

		DestroyImageViews();
		for(size_t i = 0; i < m_vOffscreenMemory.size(); ++i)
		{
			if(m_vSwapChainImages[i] != VK_NULL_HANDLE)
			{
				vkDestroyImage(m_VKDevice, m_vSwapChainImages[i], nullptr);
				FreeImageMemBlock(m_vOffscreenMemory[i]);
			}
		}
		m_vOffscreenMemory.clear();
		ClearSwapChainImageHandles();

		// 离屏图像和多采样附件共享分配器，最后一个图像释放后才能销毁缓存。
		if(InitializationFailure)
		{
			for(auto &ImageBufferCache : m_ImageBufferCaches)
				ImageBufferCache.second.Destroy(m_VKDevice);
			m_ImageBufferCaches.clear();
		}
		DestroySwapChain(ForceSwapChainDestruct);

		m_SwapchainCreated = false;
	}

	template<bool IsLastCleanup>
	void CleanupVulkan()
	{
		if(IsLastCleanup)
		{
			// 设备已空闲或丢失。可直接释放独立分配，帧槽和缓存的空闲链无需重建。
			m_VulkanInitializationComplete = false;
			m_vNonFlushedStagingBufferRange.clear();
			if(HasSwapChainResources())
				CleanupVulkanSwapChain(true);

			// clean all images, buffers, buffer containers
			for(auto &Texture : m_vTextures)
			{
				if(Texture.m_VKTextDescrSet.m_Descriptor != VK_NULL_HANDLE && IsVerbose())
				{
					dbg_msg("vulkan", "text textures not cleared over cmd.");
				}
				DestroyTexture(Texture, m_CurImageIndex);
			}
			CleanupQmRenderTargets();
			DestroyTexture(m_Render3DFallbackTexture, m_CurImageIndex);
			m_Render3DFallbackTexture = {};
			for(auto &Mesh : m_vMeshes3D)
			{
				// 帧槽重建中途失败时，旧队列可能已经清空。缓存堆稍后整体销毁。
				if(Mesh.m_Valid && !Mesh.m_Mem.m_IsCached)
					CleanBufferPair(m_CurImageIndex, Mesh.m_Mem.m_Buffer, Mesh.m_Mem.m_BufferMem);
				Mesh = {};
			}
			m_vMeshes3D.clear();
			m_In3DPass = false;
			DestroyPresentedSnapshot();

			for(auto &BufferObject : m_vBufferObjects)
			{
				auto &Block = BufferObject.m_BufferObject.m_Mem;
				if(!BufferObject.m_IsStreamedBuffer && !Block.m_IsCached)
					CleanBufferPair(m_CurImageIndex, Block.m_Buffer, Block.m_BufferMem);
			}

			m_vTextures.clear();
			m_vBufferObjects.clear();
			m_vBufferContainers.clear();
		}

		m_vThreadFrameProfileStats.clear();
		m_vDrawCommandStates.clear();
		DestroyFrameTimestampQueries();

		m_TargetReadback.Reset();
		DestroyReadbackBuffer(m_TargetTransfer, m_CurImageIndex);
		m_vFrameStreams.clear();
		m_vStreamWrites.clear();

		for(size_t i = 0; i < m_vFrames.size(); ++i)
		{
			DestroyReadbackBuffer(m_vFrames[i].m_Pixel, i);
			m_vFrames[i].m_Pixel.m_Request = {};
			ClearFrameData(i, !IsLastCleanup);
		}

		if(IsLastCleanup)
		{
			m_StagingBufferCache.Destroy(m_VKDevice);
			m_StagingBufferCacheImage.Destroy(m_VKDevice);
			m_VertexBufferCache.Destroy(m_VKDevice);
			for(auto &ImageBufferCache : m_ImageBufferCaches)
				ImageBufferCache.second.Destroy(m_VKDevice);

			m_ImageBufferCaches.clear();

			DestroyTextureSamplers();
			DestroyDescriptorPools();

			DeletePresentedImageDataImage();
		}
		else
		{
			m_StagingBufferCache.DestroyFrameData();
			m_StagingBufferCacheImage.DestroyFrameData();
			m_VertexBufferCache.DestroyFrameData();
			for(auto &ImageBufferCache : m_ImageBufferCaches)
				ImageBufferCache.second.DestroyFrameData();
		}

		DestroySyncObjects();
		DestroyCommandBuffer();

		if(IsLastCleanup)
		{
			DestroyCommandPool();
		}

		if(IsLastCleanup)
		{
			DestroyUniformDescriptorSetLayouts();
			DestroyTextDescriptorSetLayout();
			DestroyDescriptorSetLayouts();
		}
	}

	void CleanupVulkanSDL()
	{
		if(m_VKDevice != VK_NULL_HANDLE)
		{
			const VkResult Idle = DeviceWaitIdle();
			// 普通 Shutdown 可能因渲染错误被跳过，销毁设备前仍要释放子资源。
			if(Idle == VK_SUCCESS || Idle == VK_ERROR_DEVICE_LOST)
				CleanupVulkanResources();
			DestroySwapChain(true);
		}

		DestroySurface();
		if(m_VKDevice != VK_NULL_HANDLE)
		{
			m_PipelineLibrary.Clear(
				[&](VkPipelineLayout Layout) { vkDestroyPipelineLayout(m_VKDevice, Layout, nullptr); },
				[&](VkShaderModule Module) { vkDestroyShaderModule(m_VKDevice, Module, nullptr); });
			m_PipelineCache.Close(m_VKDevice, vkDestroyPipelineCache);
			vkDestroyDevice(m_VKDevice, nullptr);
			m_VKDevice = VK_NULL_HANDLE;
		}
		// 等待设备失败时可能跳过常规子资源清理。此时只能解除 CPU 借用，不向已销毁的设备发调用。
		m_TargetReadback.Reset();
		m_TargetTransfer = {};
		m_vFrameStreams.clear();
		m_vStreamWrites.clear();

		m_pfnCreateSwapchainKHR = nullptr;
		m_pfnDestroySwapchainKHR = nullptr;
		m_pfnGetSwapchainImagesKHR = nullptr;
		m_pfnAcquireNextImageKHR = nullptr;
		m_pfnQueuePresentKHR = nullptr;

		UnregisterDebugCallback();
		if(m_VKInstance != VK_NULL_HANDLE)
		{
			vkDestroyInstance(m_VKInstance, nullptr);
			m_VKInstance = VK_NULL_HANDLE;
		}

		m_VKGPU = VK_NULL_HANDLE;
		m_VKGraphicsQueueIndex = std::numeric_limits<uint32_t>::max();
		m_VKGraphicsQueue = VK_NULL_HANDLE;
		m_VKPresentQueue = VK_NULL_HANDLE;
	}

	int RecreateSwapChain()
	{
		if(m_Headless)
			return 0;
		const int64_t QmRecreateStart = time_get();
		m_PresentedSnapshotValid = false;
		VkResult WaitIdleResult = DeviceWaitIdle();
		if(WaitIdleResult != VK_SUCCESS)
		{
			// 与 QueueSubmit 路径一致：录制线程空闲后按 AUTO 策略禁用增强管线；
			// 配置持久化与自动重启由客户端收口（CClient::HandleQmGraphicsFatalError）完成。
			if(WaitIdleResult == VK_ERROR_DEVICE_LOST)
				m_QmDeferredDeviceLoss.Report();
			const char *pCritErrorMsg = CheckVulkanCriticalError(WaitIdleResult);
			if(pCritErrorMsg != nullptr)
				SetError(EGfxErrorType::GFX_ERROR_TYPE_SWAP_FAILED, "Waiting for device idle before recreating swap chain failed.", pCritErrorMsg);
			else
				SetError(EGfxErrorType::GFX_ERROR_TYPE_SWAP_FAILED, "Waiting for device idle before recreating swap chain failed.");
			return -1;
		}

		if(IsVerbose())
		{
			dbg_msg("vulkan", "recreating swap chain.");
		}

		// 已在帧边界等到设备空闲。即使交换链图像数不变，也要在申请新附件前归还旧目标。
		if(auto PendingImage = m_TargetReadback.SubmittedImage(); PendingImage && !PublishTargetReadback(*PendingImage))
			return -1;
		ReclaimRenderTargetsAfterGraphicsIdle();
		const uint32_t OldSwapChainImageCount = m_SwapChainImageCount;

		if(m_SwapchainCreated)
			CleanupVulkanSwapChain(false);

		// set new multi sampling if it was requested
		if(m_NextMultiSamplingCount != std::numeric_limits<uint32_t>::max())
		{
			m_MultiSamplingCount = m_NextMultiSamplingCount;
			m_NextMultiSamplingCount = std::numeric_limits<uint32_t>::max();
		}

		// 安卓切后台回来：ANativeWindow 换了，旧 Surface 已经失效（VK_ERROR_SURFACE_LOST_KHR），
		// 先回收失败的交换链和附件，再按当前窗口重建表面并重试一次。
		bool RecoveredWithNewSurface = false;
		int Ret = vulkan_swapchain::Rebuild(
			[this] { return InitVulkanSwapChain(); },
			[this] { CleanupVulkanSwapChain(true); },
			[this] {
				if(m_pWindow == nullptr || m_VKInstance == VK_NULL_HANDLE || m_VKDevice == VK_NULL_HANDLE)
					return false;
				DestroySurface();
				return CreateSurface(m_pWindow);
			},
			RecoveredWithNewSurface);
		if(RecoveredWithNewSurface)
		{
			ResetInitializationDiagnostics();
			dbg_msg("vulkan", "swap chain recreated on a fresh surface, rendering resumed.");
		}

		Ret = ReinitializeQmVulkanFrameResources(Ret, OldSwapChainImageCount != m_SwapChainImageCount, [this] { CleanupVulkan<false>(); }, [this] {
				// 下一次获取图像前，清理路径也可能需要访问新数组中的帧槽。
				m_CurImageIndex = 0;
				return InitVulkan<false>(); });
		if(Ret != 0)
		{
			m_FramePrepared = false;
			if(!m_HasError)
				SetError(GFX_ERROR_TYPE_INIT, "Recreating Vulkan frame resources failed.");
		}

		if(Ret != 0 && IsVerbose())
		{
			dbg_msg("vulkan", "recreating swap chain failed.");
		}

		dbg_msg("gfx/qm", "swapchain_recreate elapsed=%.2fms", (time_get() - QmRecreateStart) * 1000.0 / time_freq());
		return Ret;
	}

	int InitVulkanSDL(SDL_Window *pWindow, uint32_t CanvasWidth, uint32_t CanvasHeight, char *pRendererString, char *pVendorString, char *pVersionString)
	{
		std::vector<std::string> vVKExtensions;
		std::vector<std::string> vVKLayers;

		m_Headless = pWindow == nullptr;
		m_CanvasWidth = CanvasWidth;
		m_CanvasHeight = CanvasHeight;

		if(!ResolveRequestedVulkanApiVersion())
			return -1;

		if(!m_Headless && !GetVulkanExtensions(vVKExtensions))
			return -1;

		if(!GetVulkanLayers(vVKLayers))
			return -1;

		const auto CreateConfiguredVulkanInstance = [&]() {
			if(!CreateVulkanInstance(vVKLayers, vVKExtensions, true))
				return false;

			if(g_Config.m_DbgGfx == DEBUG_GFX_MODE_MINIMUM || g_Config.m_DbgGfx == DEBUG_GFX_MODE_ALL)
			{
				SetupDebugCallback();

				for(auto &VKLayer : vVKLayers)
				{
					dbg_msg("vulkan", "Validation layer: %s", VKLayer.c_str());
				}
			}
			return true;
		};

		const SVulkanVersion aVersionChain[] = {{1, 4, 0}, {1, 3, 0}, {1, 1, 0}};
		const int FirstVersion = VK_API_VERSION_MINOR(m_RequestedApiVersion) >= 4 ? 0 : (VK_API_VERSION_MINOR(m_RequestedApiVersion) >= 3 ? 1 : 2);
		bool VulkanReady = false;
		for(int VersionIndex = FirstVersion; VersionIndex < (int)std::size(aVersionChain); ++VersionIndex)
		{
			const SVulkanVersion Version = aVersionChain[VersionIndex];
			if(VersionIndex != FirstVersion)
			{
				log_warn("gfx/vulkan", "Falling back to Vulkan %d.%d.", Version.m_Major, Version.m_Minor);
				g_Config.m_QmVulkanApiVersion = Version.m_Minor == 3 ? 13 : 11;
				DestroyVulkanInstance();
				m_RequestedApiVersion = VK_MAKE_API_VERSION(0, Version.m_Major, Version.m_Minor, Version.m_Patch);
				m_EffectiveApiVersion = m_RequestedApiVersion;
				m_RequiredVulkanVersionUnavailable = false;
				ResetInitializationDiagnostics();
				*m_pGpuList = {};
			}
			if(!CreateConfiguredVulkanInstance())
			{
				DestroyVulkanInstance();
				continue;
			}
			if(SelectGpu(pRendererString, pVendorString, pVersionString))
			{
				if(CreateLogicalDevice(vVKLayers))
				{
					VulkanReady = true;
					break;
				}
				CleanupVulkanSDL();
			}
			DestroyVulkanInstance();
		}
		if(!VulkanReady)
			return -1;

		GetDeviceQueue();

		if(!m_Headless && !CreateSurface(pWindow))
			return -1;

		return 0;
	}

	/************************
	 * MEMORY MANAGEMENT
	 ************************/

	std::optional<vulkan_memory::SMemoryType> FindMemoryType(uint32_t TypeFilter, VkMemoryPropertyFlags Properties)
	{
		VkPhysicalDeviceMemoryProperties MemProperties;
		vkGetPhysicalDeviceMemoryProperties(m_VKGPU, &MemProperties);
		return vulkan_memory::FindType(MemProperties, TypeFilter, Properties);
	}

	void UpdateDeviceMemoryBudget(bool Force = false)
	{
		if(m_pDeviceMemoryBudgetSequence == nullptr || m_pDeviceMemoryBudgetBytes == nullptr ||
			m_pDeviceMemoryUsageBytes == nullptr || m_pDeviceMemoryBudgetAvailable == nullptr)
			return;

		const int64_t Now = time_get_nanoseconds().count();
		const int64_t UpdateIntervalNs = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::seconds(1)).count();
		if(!Force && Now - m_DeviceMemoryBudgetLastUpdateNs < UpdateIntervalNs)
			return;
		m_DeviceMemoryBudgetLastUpdateNs = Now;
		if(!m_DeviceMemoryBudgetExtensionEnabled)
			return;

		auto pfnGetMemoryProperties2 = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties2>(
			vkGetInstanceProcAddr(m_VKInstance, "vkGetPhysicalDeviceMemoryProperties2"));
		if(pfnGetMemoryProperties2 == nullptr)
			pfnGetMemoryProperties2 = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties2>(
				vkGetInstanceProcAddr(m_VKInstance, "vkGetPhysicalDeviceMemoryProperties2KHR"));
		if(pfnGetMemoryProperties2 == nullptr)
			return;

		VkPhysicalDeviceMemoryBudgetPropertiesEXT BudgetProperties{};
		BudgetProperties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT;
		VkPhysicalDeviceMemoryProperties2 Properties{};
		Properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2;
		Properties.pNext = &BudgetProperties;
		pfnGetMemoryProperties2(m_VKGPU, &Properties);

		bool aDeviceLocalHeap[VK_MAX_MEMORY_HEAPS] = {};
		for(uint32_t TypeIndex = 0; TypeIndex < Properties.memoryProperties.memoryTypeCount; ++TypeIndex)
		{
			const VkMemoryType &Type = Properties.memoryProperties.memoryTypes[TypeIndex];
			if((Type.propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0)
				aDeviceLocalHeap[Type.heapIndex] = true;
		}

		uint64_t BudgetBytes = 0;
		uint64_t UsageBytes = 0;
		for(uint32_t HeapIndex = 0; HeapIndex < Properties.memoryProperties.memoryHeapCount; ++HeapIndex)
		{
			if(!aDeviceLocalHeap[HeapIndex])
				continue;
			const uint64_t HeapBudget = BudgetProperties.heapBudget[HeapIndex];
			const uint64_t HeapUsage = BudgetProperties.heapUsage[HeapIndex];
			BudgetBytes = HeapBudget > std::numeric_limits<uint64_t>::max() - BudgetBytes ?
					      std::numeric_limits<uint64_t>::max() :
					      BudgetBytes + HeapBudget;
			UsageBytes = HeapUsage > std::numeric_limits<uint64_t>::max() - UsageBytes ?
					     std::numeric_limits<uint64_t>::max() :
					     UsageBytes + HeapUsage;
		}

		m_pDeviceMemoryBudgetSequence->fetch_add(1, std::memory_order_seq_cst);
		m_pDeviceMemoryBudgetBytes->store(BudgetBytes, std::memory_order_seq_cst);
		m_pDeviceMemoryUsageBytes->store(UsageBytes, std::memory_order_seq_cst);
		m_pDeviceMemoryBudgetAvailable->store(BudgetBytes > 0, std::memory_order_seq_cst);
		m_pDeviceMemoryBudgetSequence->fetch_add(1, std::memory_order_seq_cst);
	}

	[[nodiscard]] bool CreateBuffer(VkDeviceSize BufferSize, EMemoryBlockUsage MemUsage, VkBufferUsageFlags BufferUsage, VkMemoryPropertyFlags MemoryProperties, VkBuffer &VKBuffer, SDeviceMemoryBlock &VKBufferMemory)
	{
		VkBufferCreateInfo BufferInfo{};
		BufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		BufferInfo.size = BufferSize;
		BufferInfo.usage = BufferUsage;
		BufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

		VkBuffer Buffer = VK_NULL_HANDLE;
		if(!CheckVulkanResult(vkCreateBuffer(m_VKDevice, &BufferInfo, nullptr, &Buffer), GFX_ERROR_TYPE_OUT_OF_MEMORY_BUFFER, "vkCreateBuffer failed."))
			return false;

		struct SPendingBuffer
		{
			VkDevice m_Device;
			VkBuffer m_Buffer;
			VkDeviceMemory m_Memory = VK_NULL_HANDLE;

			~SPendingBuffer()
			{
				if(m_Buffer != VK_NULL_HANDLE)
					vkDestroyBuffer(m_Device, m_Buffer, nullptr);
				if(m_Memory != VK_NULL_HANDLE)
					vkFreeMemory(m_Device, m_Memory, nullptr);
			}
		} Pending{m_VKDevice, Buffer};

		VkMemoryRequirements MemRequirements;
		vkGetBufferMemoryRequirements(m_VKDevice, Buffer, &MemRequirements);
		const auto MemoryType = FindMemoryType(MemRequirements.memoryTypeBits, MemoryProperties);
		if(!MemoryType)
		{
			SetError(GFX_ERROR_TYPE_OUT_OF_MEMORY_BUFFER, "No compatible memory type for the buffer.");
			return false;
		}

		VkMemoryAllocateInfo MemAllocInfo{};
		MemAllocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		MemAllocInfo.allocationSize = MemRequirements.size;
		MemAllocInfo.memoryTypeIndex = MemoryType->m_Index;

		VkDeviceMemory Memory = VK_NULL_HANDLE;
		if(!AllocateVulkanMemory(&MemAllocInfo, &Memory))
		{
			SetError(GFX_ERROR_TYPE_OUT_OF_MEMORY_BUFFER, "Allocation for buffer object failed.");
			return false;
		}
		Pending.m_Memory = Memory;

		if(!CheckVulkanResult(vkBindBufferMemory(m_VKDevice, Buffer, Memory, 0), GFX_ERROR_TYPE_OUT_OF_MEMORY_BUFFER, "vkBindBufferMemory failed."))
			return false;

		VKBuffer = std::exchange(Pending.m_Buffer, VkBuffer{});
		VKBufferMemory = {std::exchange(Pending.m_Memory, VkDeviceMemory{}), MemRequirements.size, MemUsage, MemoryType->m_Properties};
		if(MemUsage == MEMORY_BLOCK_USAGE_BUFFER)
			m_pBufferMemoryUsage->fetch_add(MemRequirements.size, std::memory_order_relaxed);
		else if(MemUsage == MEMORY_BLOCK_USAGE_STAGING)
			m_pStagingMemoryUsage->fetch_add(MemRequirements.size, std::memory_order_relaxed);
		else if(MemUsage == MEMORY_BLOCK_USAGE_STREAM)
			m_pStreamMemoryUsage->fetch_add(MemRequirements.size, std::memory_order_relaxed);

		if(IsVerbose())
			VerboseAllocatedMemory(MemRequirements.size, m_CurImageIndex, MemUsage);
		return true;
	}

	[[nodiscard]] bool AllocateDescriptorPool(SDeviceDescriptorPools &DescriptorPools, size_t AllocPoolSize, SFrameProfileStats *pProfileStats = nullptr)
	{
		SDeviceDescriptorPool NewPool;
		NewPool.m_Size = AllocPoolSize;

		VkDescriptorPoolSize PoolSize{};
		if(DescriptorPools.m_IsUniformPool)
			PoolSize.type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
		else
			PoolSize.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		PoolSize.descriptorCount = AllocPoolSize * DescriptorPools.m_DescriptorsPerSet;

		VkDescriptorPoolCreateInfo PoolInfo{};
		PoolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		PoolInfo.poolSizeCount = 1;
		PoolInfo.pPoolSizes = &PoolSize;
		PoolInfo.maxSets = AllocPoolSize;
		PoolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;

		if(vkCreateDescriptorPool(m_VKDevice, &PoolInfo, nullptr, &NewPool.m_Pool) != VK_SUCCESS)
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_INIT, "Creating the descriptor pool failed.");
			return false;
		}

		DescriptorPools.m_vPools.push_back(NewPool);
		if(pProfileStats != nullptr)
			pProfileStats->m_DescriptorPoolAllocations++;

		return true;
	}

	[[nodiscard]] bool CreateDescriptorPools()
	{
		m_StandardTextureDescrPool.m_IsUniformPool = false;
		m_StandardTextureDescrPool.m_DefaultAllocSize = 1024;
		m_TextTextureDescrPool.m_IsUniformPool = false;
		m_TextTextureDescrPool.m_DefaultAllocSize = 8;
		m_TextTextureDescrPool.m_DescriptorsPerSet = 2;

		m_vUniformBufferDescrPools.resize(m_ThreadCount);
		for(auto &UniformBufferDescrPool : m_vUniformBufferDescrPools)
		{
			UniformBufferDescrPool.m_IsUniformPool = true;
			UniformBufferDescrPool.m_DefaultAllocSize = 64;
		}

		if(!AllocateDescriptorPool(m_StandardTextureDescrPool, CCommandBuffer::MAX_TEXTURES))
			return false;
		if(!AllocateDescriptorPool(m_TextTextureDescrPool, 8))
			return false;

		for(auto &UniformBufferDescrPool : m_vUniformBufferDescrPools)
		{
			if(!AllocateDescriptorPool(UniformBufferDescrPool, 64))
				return false;
		}

		return true;
	}

	void DestroyDescriptorPools()
	{
		const auto DestroyDescriptorPoolList = [this](SDeviceDescriptorPools &DescriptorPools) {
			for(auto &DescrPool : DescriptorPools.m_vPools)
			{
				if(DescrPool.m_Pool != VK_NULL_HANDLE)
					vkDestroyDescriptorPool(m_VKDevice, DescrPool.m_Pool, nullptr);
				DescrPool = {};
			}
			DescriptorPools.m_vPools.clear();
		};

		DestroyDescriptorPoolList(m_StandardTextureDescrPool);
		DestroyDescriptorPoolList(m_TextTextureDescrPool);
		for(auto &UniformBufferDescrPool : m_vUniformBufferDescrPools)
			DestroyDescriptorPoolList(UniformBufferDescrPool);
		m_vUniformBufferDescrPools.clear();
	}

	[[nodiscard]] bool GetDescriptorPoolForAlloc(VkDescriptorPool &RetDescr, SDeviceDescriptorPools &DescriptorPools, SDeviceDescriptorSet *pSets, size_t AllocNum, SFrameProfileStats *pProfileStats)
	{
		size_t CurAllocNum = AllocNum;
		size_t CurAllocOffset = 0;
		RetDescr = VK_NULL_HANDLE;

		while(CurAllocNum > 0)
		{
			size_t AllocatedInThisRun = 0;

			bool Found = false;
			size_t DescriptorPoolIndex = std::numeric_limits<size_t>::max();
			for(size_t i = 0; i < DescriptorPools.m_vPools.size(); ++i)
			{
				auto &Pool = DescriptorPools.m_vPools[i];
				if(Pool.m_CurSize + CurAllocNum < Pool.m_Size)
				{
					AllocatedInThisRun = CurAllocNum;
					Pool.m_CurSize += CurAllocNum;
					Found = true;
					if(RetDescr == VK_NULL_HANDLE)
						RetDescr = Pool.m_Pool;
					DescriptorPoolIndex = i;
					break;
				}
				else
				{
					size_t RemainingPoolCount = Pool.m_Size - Pool.m_CurSize;
					if(RemainingPoolCount > 0)
					{
						AllocatedInThisRun = RemainingPoolCount;
						Pool.m_CurSize += RemainingPoolCount;
						Found = true;
						if(RetDescr == VK_NULL_HANDLE)
							RetDescr = Pool.m_Pool;
						DescriptorPoolIndex = i;
						break;
					}
				}
			}

			if(!Found)
			{
				DescriptorPoolIndex = DescriptorPools.m_vPools.size();

				if(!AllocateDescriptorPool(DescriptorPools, DescriptorPools.m_DefaultAllocSize, pProfileStats))
					return false;

				AllocatedInThisRun = std::min((size_t)DescriptorPools.m_DefaultAllocSize, CurAllocNum);

				auto &Pool = DescriptorPools.m_vPools.back();
				Pool.m_CurSize += AllocatedInThisRun;
				if(RetDescr == VK_NULL_HANDLE)
					RetDescr = Pool.m_Pool;
			}

			for(size_t i = CurAllocOffset; i < CurAllocOffset + AllocatedInThisRun; ++i)
			{
				pSets[i].m_pPools = &DescriptorPools;
				pSets[i].m_PoolIndex = DescriptorPoolIndex;
			}
			CurAllocOffset += AllocatedInThisRun;
			CurAllocNum -= AllocatedInThisRun;
		}

		return true;
	}

	void FreeDescriptorSetFromPool(SDeviceDescriptorSet &DescrSet)
	{
		if(DescrSet.m_PoolIndex != std::numeric_limits<size_t>::max() && DescrSet.m_pPools != nullptr)
		{
			if(DescrSet.m_PoolIndex >= DescrSet.m_pPools->m_vPools.size())
			{
				log_warn("vulkan", "descriptor set references stale pool index %" PRIzu " (pool count %" PRIzu "), skipping explicit descriptor free", DescrSet.m_PoolIndex, DescrSet.m_pPools->m_vPools.size());
				DescrSet = {};
				return;
			}
			auto &Pool = DescrSet.m_pPools->m_vPools[DescrSet.m_PoolIndex];
			if(DescrSet.m_Descriptor != VK_NULL_HANDLE)
				vkFreeDescriptorSets(m_VKDevice, Pool.m_Pool, 1, &DescrSet.m_Descriptor);
			if(Pool.m_CurSize == 0)
			{
				log_warn("vulkan", "descriptor pool accounting underflow prevented while freeing descriptor set");
				DescrSet = {};
				return;
			}
			Pool.m_CurSize -= 1;
		}
		DescrSet = {};
	}

	[[nodiscard]] bool CreateNewTexturedStandardDescriptorSets(size_t TextureSlot, size_t DescrIndex)
	{
		auto &Texture = m_vTextures[TextureSlot];

		auto &DescrSet = Texture.m_aVKStandardTexturedDescrSets[DescrIndex];

		VkDescriptorSetAllocateInfo DesAllocInfo{};
		DesAllocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		if(!GetDescriptorPoolForAlloc(DesAllocInfo.descriptorPool, m_StandardTextureDescrPool, &DescrSet, 1, &m_FrameProfileStats))
			return false;
		DesAllocInfo.descriptorSetCount = 1;
		DesAllocInfo.pSetLayouts = &m_StandardTexturedDescriptorSetLayout;

		if(vkAllocateDescriptorSets(m_VKDevice, &DesAllocInfo, &DescrSet.m_Descriptor) != VK_SUCCESS)
		{
			FreeDescriptorSetFromPool(DescrSet);
			return false;
		}
		m_FrameProfileStats.m_DescriptorAllocations++;

		VkDescriptorImageInfo ImageInfo{};
		ImageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		ImageInfo.imageView = Texture.m_ImgView;
		ImageInfo.sampler = Texture.m_aSamplers[DescrIndex];

		std::array<VkWriteDescriptorSet, 1> aDescriptorWrites{};

		aDescriptorWrites[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		aDescriptorWrites[0].dstSet = DescrSet.m_Descriptor;
		aDescriptorWrites[0].dstBinding = 0;
		aDescriptorWrites[0].dstArrayElement = 0;
		aDescriptorWrites[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		aDescriptorWrites[0].descriptorCount = 1;
		aDescriptorWrites[0].pImageInfo = &ImageInfo;

		vkUpdateDescriptorSets(m_VKDevice, static_cast<uint32_t>(aDescriptorWrites.size()), aDescriptorWrites.data(), 0, nullptr);
		m_FrameProfileStats.m_DescriptorUpdates += aDescriptorWrites.size();

		return true;
	}

	void DestroyTexturedStandardDescriptorSets(CTexture &Texture, size_t DescrIndex)
	{
		auto &DescrSet = Texture.m_aVKStandardTexturedDescrSets[DescrIndex];
		FreeDescriptorSetFromPool(DescrSet);
	}

	[[nodiscard]] bool CreateRenderTargetDescriptorSet(SRenderTarget &Target, size_t DescrIndex);

	void DestroyRenderTarget(SRenderTarget &Target) { DestroyRenderTarget(Target, m_CurImageIndex); }
	void DestroyRenderTarget(SRenderTarget &Target, size_t FrameImageIndex);

	[[nodiscard]] bool CreateNew3DTexturedStandardDescriptorSets(size_t TextureSlot)
	{
		auto &Texture = m_vTextures[TextureSlot];

		auto &DescrSet = Texture.m_VKStandard3DTexturedDescrSet;

		VkDescriptorSetAllocateInfo DesAllocInfo{};
		DesAllocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		if(!GetDescriptorPoolForAlloc(DesAllocInfo.descriptorPool, m_StandardTextureDescrPool, &DescrSet, 1, &m_FrameProfileStats))
			return false;
		DesAllocInfo.descriptorSetCount = 1;
		DesAllocInfo.pSetLayouts = &m_Standard3DTexturedDescriptorSetLayout;

		if(vkAllocateDescriptorSets(m_VKDevice, &DesAllocInfo, &DescrSet.m_Descriptor) != VK_SUCCESS)
		{
			FreeDescriptorSetFromPool(DescrSet);
			return false;
		}
		m_FrameProfileStats.m_DescriptorAllocations++;

		VkDescriptorImageInfo ImageInfo{};
		ImageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		ImageInfo.imageView = Texture.m_Img3DView;
		ImageInfo.sampler = Texture.m_Sampler3D;

		std::array<VkWriteDescriptorSet, 1> aDescriptorWrites{};

		aDescriptorWrites[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		aDescriptorWrites[0].dstSet = DescrSet.m_Descriptor;
		aDescriptorWrites[0].dstBinding = 0;
		aDescriptorWrites[0].dstArrayElement = 0;
		aDescriptorWrites[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		aDescriptorWrites[0].descriptorCount = 1;
		aDescriptorWrites[0].pImageInfo = &ImageInfo;

		vkUpdateDescriptorSets(m_VKDevice, static_cast<uint32_t>(aDescriptorWrites.size()), aDescriptorWrites.data(), 0, nullptr);
		m_FrameProfileStats.m_DescriptorUpdates += aDescriptorWrites.size();

		return true;
	}

	void DestroyTextured3DStandardDescriptorSets(CTexture &Texture)
	{
		auto &DescrSet = Texture.m_VKStandard3DTexturedDescrSet;
		FreeDescriptorSetFromPool(DescrSet);
	}

	[[nodiscard]] bool CreateTextDescriptorSet(CTexture &TextureText, const CTexture &TextureTextOutline)
	{
		auto &DescrSetText = TextureText.m_VKTextDescrSet;

		VkDescriptorSetAllocateInfo DesAllocInfo{};
		DesAllocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		if(!GetDescriptorPoolForAlloc(DesAllocInfo.descriptorPool, m_TextTextureDescrPool, &DescrSetText, 1, &m_FrameProfileStats))
			return false;
		DesAllocInfo.descriptorSetCount = 1;
		DesAllocInfo.pSetLayouts = &m_TextDescriptorSetLayout;

		if(vkAllocateDescriptorSets(m_VKDevice, &DesAllocInfo, &DescrSetText.m_Descriptor) != VK_SUCCESS)
		{
			FreeDescriptorSetFromPool(DescrSetText);
			return false;
		}
		m_FrameProfileStats.m_DescriptorAllocations++;

		std::array<VkDescriptorImageInfo, 2> aImageInfo{};
		aImageInfo[0].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		aImageInfo[0].imageView = TextureText.m_ImgView;
		aImageInfo[0].sampler = TextureText.m_aSamplers[0];
		aImageInfo[1].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		aImageInfo[1].imageView = TextureTextOutline.m_ImgView;
		aImageInfo[1].sampler = TextureTextOutline.m_aSamplers[0];

		std::array<VkWriteDescriptorSet, 2> aDescriptorWrites{};

		aDescriptorWrites[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		aDescriptorWrites[0].dstSet = DescrSetText.m_Descriptor;
		aDescriptorWrites[0].dstBinding = 0;
		aDescriptorWrites[0].dstArrayElement = 0;
		aDescriptorWrites[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		aDescriptorWrites[0].descriptorCount = 1;
		aDescriptorWrites[0].pImageInfo = aImageInfo.data();
		aDescriptorWrites[1] = aDescriptorWrites[0];
		aDescriptorWrites[1].dstBinding = 1;
		aDescriptorWrites[1].pImageInfo = &aImageInfo[1];

		vkUpdateDescriptorSets(m_VKDevice, static_cast<uint32_t>(aDescriptorWrites.size()), aDescriptorWrites.data(), 0, nullptr);
		m_FrameProfileStats.m_DescriptorUpdates += aDescriptorWrites.size();

		return true;
	}

	[[nodiscard]] bool HasMultiSampling() const
	{
		return GetSampleCount() != VK_SAMPLE_COUNT_1_BIT;
	}

	[[nodiscard]] bool SupportsRenderTargetReadback() const;

	[[nodiscard]] bool SupportsRenderTargetGaussianBlur() const;

	[[nodiscard]] bool SupportsBackbufferCapture() const;

	[[nodiscard]] const char *RenderTargetReadbackSupportReason() const;

	VkSampleCountFlagBits GetSampleCount() const
	{
		return vulkan_swapchain::SelectSampleCount(m_MaxMultiSample, m_MultiSamplingCount);
	}

	int InitVulkanSwapChain()
	{
		if(m_Headless)
		{
			m_VKSurfFormat = {VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
			VkSurfaceCapabilitiesKHR Canvas{};
			Canvas.currentExtent = {m_CanvasWidth, m_CanvasHeight};
			m_VKSwapImgAndViewportExtent = GetSwapImageSize(Canvas);
			m_SwapChainImageCount = 2;
			m_vSwapChainImages.resize(m_SwapChainImageCount);
			m_vOffscreenMemory.resize(m_SwapChainImageCount);
			for(uint32_t i = 0; i < m_SwapChainImageCount; ++i)
			{
				if(!CreateImage(m_CanvasWidth, m_CanvasHeight, 1, 1, m_VKSurfFormat.format, VK_IMAGE_TILING_OPTIMAL, m_vSwapChainImages[i], m_vOffscreenMemory[i], VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_SAMPLE_COUNT_1_BIT))
					return -1;
			}
		}
		else if(!CreateSwapChain() || !GetSwapChainImageHandles())
			return -1;

		if(!CreateImageViews())
			return -1;

		if(!CreateMultiSamplerImageAttachments())
		{
			return -1;
		}

		const VkImageLayout FinalLayout = QmVulkanSwapFinalLayout(m_Headless);
		if(!CreateRenderPass(m_VKRenderPass, true, false, FinalLayout))
			return -1;
		if(!CreateRenderPass(m_VKRenderPassLoad, false, true, FinalLayout, FinalLayout))
			return -1;
		if(!CreateRenderPass(m_VKRenderPassDiscard, true, false, FinalLayout, VK_IMAGE_LAYOUT_UNDEFINED, false, VK_FORMAT_UNDEFINED, false))
			return -1;
		if(!CreateRenderPass(m_VKRenderPassLoadDiscard, false, true, FinalLayout, FinalLayout, false, VK_FORMAT_UNDEFINED, false))
			return -1;
		if(!CreateRenderPass(m_VKRenderTargetRenderPass, true, false, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, true, RenderTargetReadbackFormat()))
			return -1;
		// 背景层使用与交换链同采样数的离屏目标：世界渲染进 MSAA 附件，render pass
		// 结束时 resolve 到单采样图像，模糊/合成只读取该图像，文字随后直接写交换链。
		if(HasMultiSampling() && !CreateRenderPass(m_VKRenderTargetMsaaRenderPass, true, false, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, false, m_VKSurfFormat.format, false))
			return -1;
		m_VKDepthFormat = SelectDepthFormat();
		if(m_VKDepthFormat != VK_FORMAT_UNDEFINED)
		{
			if(!CreateRenderTargetDepthRenderPass(m_VKRenderTargetDepthRenderPass, false, RenderTargetReadbackFormat(), m_VKDepthFormat))
				return -1;
			if(HasMultiSampling() && !CreateRenderTargetDepthRenderPass(m_VKRenderTargetDepthMsaaRenderPass, true, m_VKSurfFormat.format, m_VKDepthFormat))
				return -1;
		}
		if(m_pBackendCapabilities != nullptr)
		{
			m_pBackendCapabilities->m_RenderTargetMSAA = m_VKRenderTargetMsaaRenderPass != VK_NULL_HANDLE;
			m_pBackendCapabilities->m_RenderTargetDepth = SupportsRenderTargetDepth();
			// Vulkan 的离屏 MSAA 通道目前与交换链同采样数（通道只在窗口开 FSAA 时创建），
			// 因此离屏目标上限 = 当前交换链采样数；窗口不开 FSAA 时离屏多采样不可用。
			m_pBackendCapabilities->m_RenderTargetMaxSamples = m_VKRenderTargetMsaaRenderPass != VK_NULL_HANDLE ? (int)GetSampleCount() : 1;
		}

		if(!CreateFramebuffers())
			return -1;

		log_info("vulkan", "swapchain fsaa requested=%u selected=%u multisample=%d", (uint32_t)g_Config.m_GfxFsaaSamples, (uint32_t)GetSampleCount(), HasMultiSampling() ? 1 : 0);

		if(!CreateSolidPipeline())
			return -1;

		if(!CreateStandardGraphicsPipeline("shader/vulkan/prim.vert.spv", "shader/vulkan/prim.frag.spv", false, false))
			return -1;

		if(!CreateStandardGraphicsPipeline("shader/vulkan/prim_textured.vert.spv", "shader/vulkan/prim_textured.frag.spv", true, false))
			return -1;

		if(!CreateStandardGraphicsPipeline("shader/vulkan/prim.vert.spv", "shader/vulkan/prim.frag.spv", false, true))
			return -1;

		if(!CreateStandardGraphicsPipeline("shader/vulkan/prim_textured.vert.spv", "shader/vulkan/prim_textured.frag.spv", true, true))
			return -1;

		if(!CreateStandard3DGraphicsPipeline("shader/vulkan/prim3d.vert.spv", "shader/vulkan/prim3d.frag.spv", false))
			return -1;

		if(!CreateStandard3DGraphicsPipeline("shader/vulkan/prim3d_textured.vert.spv", "shader/vulkan/prim3d_textured.frag.spv", true))
			return -1;

		if(!CreateTextGraphicsPipeline("shader/vulkan/text.vert.spv", "shader/vulkan/text.frag.spv"))
			return -1;

		if(!CreateTileGraphicsPipeline<false>("shader/vulkan/tile.vert.spv", "shader/vulkan/tile.frag.spv", false))
			return -1;

		if(!CreateTileGraphicsPipeline<true>("shader/vulkan/tile_textured.vert.spv", "shader/vulkan/tile_textured.frag.spv", false))
			return -1;

		if(!CreateTileGraphicsPipeline<false>("shader/vulkan/tile_border.vert.spv", "shader/vulkan/tile_border.frag.spv", true))
			return -1;

		if(!CreateTileGraphicsPipeline<true>("shader/vulkan/tile_border_textured.vert.spv", "shader/vulkan/tile_border_textured.frag.spv", true))
			return -1;

		if(!CreatePrimExGraphicsPipeline("shader/vulkan/primex_rotationless.vert.spv", "shader/vulkan/primex_rotationless.frag.spv", false, true))
			return -1;

		if(!CreatePrimExGraphicsPipeline("shader/vulkan/primex_tex_rotationless.vert.spv", "shader/vulkan/primex_tex_rotationless.frag.spv", true, true))
			return -1;

		if(!CreatePrimExGraphicsPipeline("shader/vulkan/primex.vert.spv", "shader/vulkan/primex.frag.spv", false, false))
			return -1;

		if(!CreatePrimExGraphicsPipeline("shader/vulkan/primex_tex.vert.spv", "shader/vulkan/primex_tex.frag.spv", true, false))
			return -1;

		const bool LayersReady = m_SpriteTextureSlots == 7 ? CreateSpriteLayersPipeline<7>() :
					 m_SpriteTextureSlots == 5 ? CreateSpriteLayersPipeline<5>() : CreateSpriteLayersPipeline<3>();
		if(!LayersReady)
			return -1;
		if(!CreateSpriteMultiGraphicsPipeline("shader/vulkan/spritemulti.vert.spv", "shader/vulkan/spritemulti.frag.spv"))
			return -1;

		if(!CreateSpriteMultiPushGraphicsPipeline("shader/vulkan/spritemulti_push.vert.spv", "shader/vulkan/spritemulti_push.frag.spv"))
			return -1;

		if(!CreateQuadGraphicsPipeline<false>("shader/vulkan/quad.vert.spv", "shader/vulkan/quad.frag.spv"))
			return -1;

		if(InitQmPipelines() != 0)
			return -1;

		if(!CreateQuadGraphicsPipeline<true>("shader/vulkan/quad_textured.vert.spv", "shader/vulkan/quad_textured.frag.spv"))
			return -1;

		if(!CreateQuadGroupedGraphicsPipeline<false>("shader/vulkan/quad_grouped.vert.spv", "shader/vulkan/quad_grouped.frag.spv"))
			return -1;

		if(!CreateQuadGroupedGraphicsPipeline<true>("shader/vulkan/quad_grouped_textured.vert.spv", "shader/vulkan/quad_grouped_textured.frag.spv"))
			return -1;

		m_SwapchainCreated = true;
		return 0;
	}

	template<bool IsFirstInitialization>
	int InitVulkan()
	{
		if(IsFirstInitialization)
		{
			if(!CreateDescriptorSetLayouts())
				return -1;

			if(!CreateTextDescriptorSetLayout())
				return -1;

			if(!CreateSpriteMultiUniformDescriptorSetLayout())
				return -1;

			if(!CreateQuadUniformDescriptorSetLayout())
				return -1;

			if(InitVulkanSwapChain() != 0)
				return -1;
		}

		if(IsFirstInitialization)
		{
			if(!CreateCommandPool())
				return -1;
		}

		m_vFrameStreams.reserve(m_ThreadCount);
		for(size_t i = 0; i < m_ThreadCount; ++i)
			m_vFrameStreams.emplace_back(m_SwapChainImageCount);

		m_vThreadFrameProfileStats.resize(m_ThreadCount);
		m_vDrawCommandStates.resize(m_ThreadCount);

		m_vFrames.resize(m_SwapChainImageCount);
		m_StagingBufferCache.Init(m_SwapChainImageCount);
		m_StagingBufferCacheImage.Init(m_SwapChainImageCount);
		m_VertexBufferCache.Init(m_SwapChainImageCount);
		for(auto &ImageBufferCache : m_ImageBufferCaches)
			ImageBufferCache.second.Init(m_SwapChainImageCount);

		if(!CreateCommandBuffers())
			return -1;

#if defined(QMCLIENT_TRACY_ENABLED)
		// Tracy GPU 上下文：借池 0 的一次性缓冲完成查询池重置提交（构造内自带 submit+wait）。
		// 失败不阻断启动，仅 GPU 区整体空转（CPU 区不受影响）。
		if(m_pTracyVkCtx == nullptr && qm_tracy::Enabled())
		{
			VkCommandBuffer Scratch = VK_NULL_HANDLE;
			VkCommandBufferAllocateInfo ScratchInfo{};
			ScratchInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
			ScratchInfo.commandPool = m_vCommandPools[0];
			ScratchInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
			ScratchInfo.commandBufferCount = 1;
			if(vkAllocateCommandBuffers(m_VKDevice, &ScratchInfo, &Scratch) == VK_SUCCESS)
			{
				m_pTracyVkCtx = tracy::CreateVkContext(m_VKInstance, m_VKGPU, m_VKDevice, m_VKGraphicsQueue, Scratch, vkGetInstanceProcAddr, vkGetDeviceProcAddr, false);
				vkFreeCommandBuffers(m_VKDevice, m_vCommandPools[0], 1, &Scratch);
			}
		}
#endif

		if(!CreateSyncObjects())
			return -1;

		CreateFrameTimestampQueries();

		if(IsFirstInitialization)
		{
			if(!CreateDescriptorPools())
				return -1;

			if(!CreateTextureSamplers())
				return -1;
		}

		if(IsFirstInitialization)
		{
			// check if image format supports linear blitting
			VkFormatProperties FormatProperties;
			vkGetPhysicalDeviceFormatProperties(m_VKGPU, VK_FORMAT_R8G8B8A8_UNORM, &FormatProperties);
			if((FormatProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0)
			{
				m_AllowsLinearBlitting = true;
			}
			if((FormatProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT) != 0 && (FormatProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT) != 0)
			{
				m_OptimalRGBAImageBlitting = true;
			}
			// check if image format supports blitting to linear tiled images
			if((FormatProperties.linearTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT) != 0)
			{
				m_LinearRGBAImageBlitting = true;
			}

			vkGetPhysicalDeviceFormatProperties(m_VKGPU, m_VKSurfFormat.format, &FormatProperties);
			if((FormatProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT) != 0)
			{
				m_OptimalSwapChainImageBlitting = true;
			}
			if((FormatProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0)
			{
				m_OptimalSwapChainImageLinearBlitting = true;
			}
		}

		if(IsFirstInitialization)
			m_VulkanInitializationComplete = true;

		return 0;
	}

	[[nodiscard]] bool GetMemoryCommandBuffer(VkCommandBuffer *&pMemCommandBuffer)
	{
		auto &MemCommandBuffer = CurrentFrame().Upload();
		if(!CurrentFrame().m_RecordingUpload)
		{
			CurrentFrame().m_RecordingUpload = true;

			if(!CheckVulkanResult(vkResetCommandBuffer(MemCommandBuffer, 0), GFX_ERROR_TYPE_RENDER_RECORDING, "vkResetCommandBuffer failed."))
				return false;

			VkCommandBufferBeginInfo BeginInfo{};
			BeginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
			BeginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
			if(!CheckVulkanResult(vkBeginCommandBuffer(MemCommandBuffer, &BeginInfo), GFX_ERROR_TYPE_RENDER_RECORDING, "vkBeginCommandBuffer (memory) failed."))
				return false;
			BeginMemoryTimestampQuery(MemCommandBuffer);
#if defined(QMCLIENT_TRACY_ENABLED)
			if(m_pTracyVkCtx != nullptr && qm_tracy::Enabled() && m_pTracyGpuMemScope == nullptr)
			{
				static constexpr tracy::SourceLocationData s_GpuMemLoc{"GpuMemoryUpload", "", __FILE__, __LINE__, 0};
				m_pTracyGpuMemScope = new tracy::VkCtxScope(m_pTracyVkCtx, &s_GpuMemLoc, MemCommandBuffer, true);
			}
#endif
		}
		pMemCommandBuffer = &MemCommandBuffer;
		return true;
	}

	[[nodiscard]] bool GetGraphicCommandBuffer(VkCommandBuffer *&pDrawCommandBuffer, size_t RenderThreadIndex)
	{
		if(m_RenderTargetActive)
		{
			pDrawCommandBuffer = &CurrentFrame().Draw();
			return true;
		}
		if(RenderThreadIndex == 0)
		{
			if(m_SwapRenderPassActive && m_SwapPassPlan.TryBeginInline([&](bool Load) {
				   const auto Info = SwapPassBeginInfo(Load, true);
				   vkCmdBeginRenderPass(GetMainGraphicCommandBuffer(), &Info, VK_SUBPASS_CONTENTS_INLINE);
			   }))
			{
				pDrawCommandBuffer = &GetMainGraphicCommandBuffer();
				return true;
			}
			if(CurrentFrame().m_RecordingSegment == VK_NULL_HANDLE)
			{
				auto &vBuffers = CurrentFrame().m_vSwapSegments;
				auto &Cursor = CurrentFrame().m_NextSegment;
				if(Cursor == vBuffers.size())
				{
					VkCommandBuffer Buffer = VK_NULL_HANDLE;
					VkCommandBufferAllocateInfo AllocInfo{};
					AllocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
					AllocInfo.commandPool = m_vCommandPools[0];
					AllocInfo.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
					AllocInfo.commandBufferCount = 1;
					if(!CheckVulkanResult(vkAllocateCommandBuffers(m_VKDevice, &AllocInfo, &Buffer), GFX_ERROR_TYPE_RENDER_RECORDING, "Allocating swap segment failed."))
						return false;
					vBuffers.push_back(Buffer);
				}
				CurrentFrame().m_RecordingSegment = vBuffers[Cursor++];
				if(!CheckVulkanResult(vkResetCommandBuffer(CurrentFrame().m_RecordingSegment, 0), GFX_ERROR_TYPE_RENDER_RECORDING, "Resetting swap segment failed."))
					return false;
				VkCommandBufferInheritanceInfo Inheritance{};
				Inheritance.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO;
				Inheritance.renderPass = m_VKRenderPass;
				Inheritance.framebuffer = m_vFramebufferList[m_CurImageIndex];
				VkCommandBufferBeginInfo BeginInfo{};
				BeginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
				BeginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT | VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
				BeginInfo.pInheritanceInfo = &Inheritance;
				if(!CheckVulkanResult(vkBeginCommandBuffer(CurrentFrame().m_RecordingSegment, &BeginInfo), GFX_ERROR_TYPE_RENDER_RECORDING, "Beginning swap segment failed."))
					return false;
			}
			pDrawCommandBuffer = &CurrentFrame().m_RecordingSegment;
			return true;
		}
		else
		{
			auto &DrawCommandBuffer = CurrentFrame().m_vWorkers[RenderThreadIndex - 1].m_CommandBuffer;
			if(!CurrentFrame().m_vWorkers[RenderThreadIndex - 1].m_Used)
			{
				CurrentFrame().m_vWorkers[RenderThreadIndex - 1].m_Used = true;

				if(!CheckVulkanResult(vkResetCommandBuffer(DrawCommandBuffer, 0), GFX_ERROR_TYPE_RENDER_RECORDING, "vkResetCommandBuffer failed."))
					return false;

				VkCommandBufferBeginInfo BeginInfo{};
				BeginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
				BeginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT | VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;

				VkCommandBufferInheritanceInfo InheritanceInfo{};
				InheritanceInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO;
				InheritanceInfo.framebuffer = m_vFramebufferList[m_CurImageIndex];
				InheritanceInfo.occlusionQueryEnable = VK_FALSE;
				InheritanceInfo.renderPass = m_VKRenderPass;
				InheritanceInfo.subpass = 0;

				BeginInfo.pInheritanceInfo = &InheritanceInfo;

				if(!CheckVulkanResult(vkBeginCommandBuffer(DrawCommandBuffer, &BeginInfo), GFX_ERROR_TYPE_RENDER_RECORDING, "vkBeginCommandBuffer (secondary) failed."))
					return false;
			}
			pDrawCommandBuffer = &DrawCommandBuffer;
			return true;
		}
	}

	VkCommandBuffer &GetMainGraphicCommandBuffer()
	{
		return CurrentFrame().Draw();
	}

	/************************
	 * STREAM BUFFERS SETUP
	 ************************/

	[[nodiscard]] SStreamAllocation *ReserveStream(size_t RenderThreadIndex, size_t UniformRange, size_t DataSize, size_t &Offset)
	{
		constexpr size_t MaxUpload = sizeof(GL_SVertexTex3DStream) * CCommandBuffer::MAX_VERTICES * 2;
		static_assert(MaxUpload < SDescriptorBinding::STATIC_OFFSET);
		if(DataSize == 0 || DataSize > (UniformRange ? UniformRange : MaxUpload))
		{
			SetError(EGfxErrorType::GFX_ERROR_TYPE_STREAM_BUFFER_LIMIT, "Invalid Vulkan stream upload size.");
			return nullptr;
		}

		auto &Stats = DrawProfileStats(RenderThreadIndex);
		auto *pPage = m_vFrameStreams[RenderThreadIndex].Reserve(DataSize, UniformRange, std::max<uint32_t>(m_MinUniformAlign, 16), Offset,
			[&](SStreamAllocation &Page, size_t Capacity) {
				constexpr VkBufferUsageFlags Usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
				if(!CreateBuffer(Capacity, MEMORY_BLOCK_USAGE_STREAM, Usage, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, Page.m_Buffer, Page.m_BufferMem))
					return false;
				Page.m_pOwner = this;
				Page.m_Device = m_VKDevice;
				void *pMapped = nullptr;
				if(!CheckVulkanResult(vkMapMemory(m_VKDevice, Page.m_BufferMem.m_Mem, 0, VK_WHOLE_SIZE, 0, &pMapped),
					   EGfxErrorType::GFX_ERROR_TYPE_STREAM_BUFFER_LIMIT, "Mapping Vulkan frame stream failed."))
					return false;
				Page.m_pMappedBufferData = static_cast<uint8_t *>(pMapped);
				++Stats.m_StreamBufferAllocations;
				Stats.m_StreamBufferAllocationBytes += Page.m_BufferMem.m_Size;
				return true;
			});
		if(pPage)
		{
			++Stats.m_StreamUploads;
			Stats.m_StreamUploadBytes += DataSize;
		}
		return pPage;
	}

	[[nodiscard]] bool CreateStreamVertexBuffer(size_t RenderThreadIndex, VkBuffer &Buffer, size_t &Offset, const void *pData, size_t DataSize)
	{
		if(!pData)
			return false;
		const auto *pBlock = ReserveStream(RenderThreadIndex, 0, DataSize, Offset);
		if(!pBlock)
			return false;
		mem_copy(pBlock->m_pMappedBufferData + Offset, pData, DataSize);
		Buffer = pBlock->m_Buffer;
		return true;
	}

	// 返回的写入区由录制线程独占。多实例参数可以从相邻命令直接写入，无需额外拼接缓冲。
	[[nodiscard]] uint8_t *ReserveUniformBuffer(size_t RenderThreadIndex, bool SharedStages, SDescriptorBinding &Binding, size_t DataSize)
	{
		size_t Offset;
		auto *pBlock = ReserveStream(RenderThreadIndex, UNIFORM_RANGE, DataSize, Offset);
		if(!pBlock)
			return nullptr;

		auto &Set = pBlock->m_aUniformSets[SharedStages ? 1 : 0];
		const auto Layout = SharedStages ? m_QuadUniformDescriptorSetLayout : m_SpriteMultiUniformDescriptorSetLayout;
		if(Set.m_Descriptor == VK_NULL_HANDLE && !CreateUniformDescriptorSet(RenderThreadIndex, Layout, Set, pBlock->m_Buffer))
			return nullptr;
		Binding = {Set.m_Descriptor, static_cast<uint32_t>(Offset)};
		return pBlock->m_pMappedBufferData + Offset;
	}

	[[nodiscard]] bool GetUniformBufferObject(size_t RenderThreadIndex, bool SharedStages, SDescriptorBinding &Binding, const void *pData, size_t DataSize)
	{
		if(!pData)
			return false;
		auto *pMapped = ReserveUniformBuffer(RenderThreadIndex, SharedStages, Binding, DataSize);
		if(!pMapped)
			return false;
		mem_copy(pMapped, pData, DataSize);
		return true;
	}

	template<typename F>
	[[nodiscard]] bool CreateIndexBuffer(size_t DataSize, VkBuffer &Buffer, SDeviceMemoryBlock &Memory, F Populate)
	{
		VkBuffer Replacement = VK_NULL_HANDLE;
		SDeviceMemoryBlock Allocation{};
		try
		{
			// 先为暂存块和可能被替换的旧缓冲预留回收记录。录入复制后不再分配主机内存。
			auto &Delayed = CurrentFrame().m_vDelayedBuffers;
			Delayed.reserve(Delayed.size() + 2);
			auto &Cached = m_StagingBufferCache.m_vvFrameDelayedCachedBufferCleanup[m_CurImageIndex];
			Cached.reserve(Cached.size() + 1);
			m_vNonFlushedStagingBufferRange.reserve(m_vNonFlushedStagingBufferRange.size() + 1);
			if(!CreateBuffer(DataSize, MEMORY_BLOCK_USAGE_BUFFER, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, Replacement, Allocation))
				return false;
			if(!QueueBufferUpload(Replacement, 0, nullptr, DataSize, VK_ACCESS_INDEX_READ_BIT, false, Populate))
			{
				CleanBufferPair(m_CurImageIndex, Replacement, Allocation);
				return false;
			}
			// 同一帧中更早的录制任务可能仍引用旧索引。首次扩容时缓冲为空，固定前缀仍归流式绘制所有。
			if(Buffer != VK_NULL_HANDLE)
				Delayed.push_back({Buffer, Memory});
		}
		catch(const std::bad_alloc &)
		{
			CleanBufferPair(m_CurImageIndex, Replacement, Allocation);
			SetError(GFX_ERROR_TYPE_OUT_OF_MEMORY_BUFFER, "Could not prepare the Vulkan quad index buffer.");
			return false;
		}

		Buffer = Replacement;
		Memory = Allocation;
		return true;
	}

	void DestroyIndexBuffer(VkBuffer &Buffer, SDeviceMemoryBlock &Memory)
	{
		CleanBufferPair(0, Buffer, Memory);
	}

	SFrameProfileStats &DrawProfileStats(size_t RenderThreadIndex)
	{
		if(RenderThreadIndex < m_vThreadFrameProfileStats.size())
			return m_vThreadFrameProfileStats[RenderThreadIndex];
		return m_FrameProfileStats;
	}

	void ResetDrawCommandState(size_t RenderThreadIndex) noexcept
	{
		if(RenderThreadIndex < m_vDrawCommandStates.size())
			m_vDrawCommandStates[RenderThreadIndex] = {};
	}

	void ResetFrameProfileData()
	{
		if(m_FrameProfilingActive)
		{
			m_FrameProfileStats = {};
			for(auto &ThreadStats : m_vThreadFrameProfileStats)
				ThreadStats = {};
			m_FrameProfileStartTime = time_get_nanoseconds();
		}
		m_FrameTimestampQueryRecorded = false;
	}

	SFrameProfileStats CurrentFrameProfileStats() const
	{
		SFrameProfileStats Stats = m_FrameProfileStats;
		for(const auto &ThreadStats : m_vThreadFrameProfileStats)
			Stats.Add(ThreadStats);
		return Stats;
	}

	void LogFrameProfileStats()
	{
		if(!FrameProfilingEnabled())
			return;
		SFrameProfileStats Stats = CurrentFrameProfileStats();
		const bool PeriodicSummary = m_CurFrame - m_LastFrameProfileLogFrame >= 120;
		constexpr auto CLIENT_FRAME_BUDGET = std::chrono::microseconds(3125);
		constexpr auto BACKEND_SLOW_FRAME_THRESHOLD = CLIENT_FRAME_BUDGET * 4 / 5;
		const bool SlowFrame = g_Config.m_QmGraphicsTrace >= 2 && Stats.m_CPUFrameTime >= BACKEND_SLOW_FRAME_THRESHOLD;
		const bool TraceAllFrames = g_Config.m_QmGraphicsTrace >= 3;
		if(!TraceAllFrames && !PeriodicSummary && !SlowFrame)
			return;

		if(PeriodicSummary)
			m_LastFrameProfileLogFrame = m_CurFrame;
		const char *pProfileLogSystem = g_Config.m_QmMacosGraphicsDiagnostics != 0 ? "perf/autodiag_vulkan" : "perf/graphics/vulkan";
		const char *pProfileKind = PeriodicSummary ? "summary" : (SlowFrame ? "slow_frame" : "frame");
		dbg_msg(pProfileLogSystem,
			"profile kind=%s trace=%d frame=%" PRIu64 " client_frame=%" PRIu64 " api=%u.%u.%u present_mode=%d swap_images=%u cmds=%" PRIu64 " render_cmds=%" PRIu64 " prepare=%" PRIu64 " main_record=%" PRIu64 " thread_record=%" PRIu64 " estimated_draws=%" PRIu64 " draws=%" PRIu64 " "
			"pipeline=%" PRIu64 "/%" PRIu64 " vb=%" PRIu64 "/%" PRIu64 " ib=%" PRIu64 "/%" PRIu64 " dynamic=%" PRIu64 "/%" PRIu64 " descriptors=%" PRIu64 "/%" PRIu64 " "
			"desc_pool=%" PRIu64 " desc_alloc=%" PRIu64 " desc_update=%" PRIu64 " stream=%" PRIu64 "(%" PRIu64 " KiB) stream_alloc=%" PRIu64 "(%" PRIu64 " KiB) staging=%" PRIu64 "(%" PRIu64 " KiB) staging_alloc=%" PRIu64 "(%" PRIu64 " KiB) "
			"flush=%" PRIu64 "/%" PRIu64 " invalidate=%" PRIu64 "/%" PRIu64 " readback=%" PRIu64 "(%" PRIu64 " KiB) "
			"barriers=%" PRIu64 "/%" PRIu64 " submits=%" PRIu64 "/%" PRIu64 " waits=%" PRIu64 " queue_waits=%" PRIu64 " device_waits=%" PRIu64 " "
			"text_prepare=%" PRIu64 " text_bad_container=%" PRIu64 " text_bad_buffer_object=%" PRIu64 " text_missing_buffer=%" PRIu64 " text_bad_texture=%" PRIu64 " text_missing_descriptor=%" PRIu64 " text_zero_draw=%" PRIu64 " "
			"cpu=%" PRId64 "us gpu_last=%" PRId64 "us gpu_valid=%d prepare=%" PRId64 "us main_record=%" PRId64 "us thread_record=%" PRId64 "us acquire=%" PRId64 "us fence_wait=%" PRId64 "us submit=%" PRId64 "us present=%" PRId64 "us queue_wait=%" PRId64 "us device_wait=%" PRId64 "us invalidate=%" PRId64 "us",
			pProfileKind, g_Config.m_QmGraphicsTrace, m_CurFrame, m_ProfileClientFrame,
			VK_API_VERSION_MAJOR(m_EffectiveApiVersion), VK_API_VERSION_MINOR(m_EffectiveApiVersion), VK_API_VERSION_PATCH(m_EffectiveApiVersion), (int)m_PresentMode, m_SwapChainImageCount,
			Stats.m_CommandCount, Stats.m_RenderCommands,
			Stats.m_CommandPrepares, Stats.m_MainCommandRecords, Stats.m_ThreadCommandRecords,
			Stats.m_EstimatedRenderCallCount, Stats.m_DrawCalls,
			Stats.m_PipelineBinds, Stats.m_PipelineBindSkips,
			Stats.m_VertexBufferBinds, Stats.m_VertexBufferBindSkips,
			Stats.m_IndexBufferBinds, Stats.m_IndexBufferBindSkips,
			Stats.m_DynamicStateSets, Stats.m_DynamicStateSetSkips,
			Stats.m_DescriptorBinds, Stats.m_DescriptorBindSkips,
			Stats.m_DescriptorPoolAllocations,
			Stats.m_DescriptorAllocations, Stats.m_DescriptorUpdates,
			Stats.m_StreamUploads, Stats.m_StreamUploadBytes / 1024,
			Stats.m_StreamBufferAllocations, Stats.m_StreamBufferAllocationBytes / 1024,
			Stats.m_StagingUploads, Stats.m_StagingUploadBytes / 1024,
			Stats.m_StagingBufferAllocations, Stats.m_StagingBufferAllocationBytes / 1024,
			Stats.m_FlushCalls, Stats.m_FlushRanges,
			Stats.m_InvalidateCalls, Stats.m_InvalidateRanges,
			Stats.m_ReadbackRequests, Stats.m_ReadbackBytes / 1024,
			Stats.m_BarrierCalls, Stats.m_Barriers,
			Stats.m_QueueSubmits, Stats.m_QueueSubmitCommandBuffers,
			Stats.m_FenceWaits, Stats.m_QueueWaits, Stats.m_DeviceWaits,
			Stats.m_TextRenderPrepares, Stats.m_TextRenderInvalidContainer, Stats.m_TextRenderInvalidBufferObject, Stats.m_TextRenderMissingBuffer, Stats.m_TextRenderInvalidTexture, Stats.m_TextRenderMissingDescriptor, Stats.m_TextRenderZeroDraw,
			Stats.m_CPUFrameTime.count() / 1000,
			Stats.m_HasGPUFrameTime ? Stats.m_GPUFrameTime.count() / 1000 : 0,
			Stats.m_HasGPUFrameTime ? 1 : 0,
			Stats.m_CPUCommandPrepareTime.count() / 1000,
			Stats.m_CPUMainCommandRecordTime.count() / 1000,
			Stats.m_CPUThreadCommandRecordTime.count() / 1000,
			Stats.m_CPUAcquireTime.count() / 1000,
			Stats.m_CPUFenceWaitTime.count() / 1000,
			Stats.m_CPUQueueSubmitTime.count() / 1000,
			Stats.m_CPUPresentTime.count() / 1000,
			Stats.m_CPUQueueWaitTime.count() / 1000,
			Stats.m_CPUDeviceWaitTime.count() / 1000,
			Stats.m_CPUInvalidateTime.count() / 1000);
	}

	uint32_t FrameTimestampQueryOffset(size_t ImageIndex) const
	{
		return static_cast<uint32_t>(ImageIndex * TIMESTAMP_QUERIES_PER_IMAGE);
	}

	void BeginMemoryTimestampQuery(VkCommandBuffer CommandBuffer)
	{
		if(g_Config.m_QmGraphicsTrace < 3 || m_CurImageIndex >= m_vMemoryTimestampQueries.size())
			return;
		auto &Query = m_vMemoryTimestampQueries[m_CurImageIndex];
		if(Query.m_Pending)
			return;
		const uint32_t Offset = FrameTimestampQueryOffset(m_CurImageIndex) + FRAME_TIMESTAMP_QUERY_COUNT;
		vkCmdResetQueryPool(CommandBuffer, m_FrameTimestampQueryPool, Offset, FRAME_TIMESTAMP_QUERY_COUNT);
		vkCmdWriteTimestamp(CommandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, m_FrameTimestampQueryPool, Offset);
		Query.m_Recording = true;
	}

	void EndMemoryTimestampQuery(VkCommandBuffer CommandBuffer)
	{
		if(m_CurImageIndex >= m_vMemoryTimestampQueries.size())
			return;
		auto &Query = m_vMemoryTimestampQueries[m_CurImageIndex];
		if(!Query.m_Recording)
			return;
		const uint32_t Offset = FrameTimestampQueryOffset(m_CurImageIndex) + FRAME_TIMESTAMP_QUERY_COUNT;
		vkCmdWriteTimestamp(CommandBuffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, m_FrameTimestampQueryPool, Offset + 1);
		Query = {false, true, m_CurFrame};
	}

	void ReadMemoryTimestampQuery(size_t ImageIndex)
	{
		if(ImageIndex >= m_vMemoryTimestampQueries.size())
			return;
		auto &Query = m_vMemoryTimestampQueries[ImageIndex];
		if(!Query.m_Pending)
			return;
		std::array<uint64_t, FRAME_TIMESTAMP_QUERY_COUNT> aTimestamps{};
		const uint32_t Offset = FrameTimestampQueryOffset(ImageIndex) + FRAME_TIMESTAMP_QUERY_COUNT;
		if(vkGetQueryPoolResults(m_VKDevice, m_FrameTimestampQueryPool, Offset, aTimestamps.size(), sizeof(aTimestamps), aTimestamps.data(), sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS)
			return;
		const uint64_t Delta = TimestampDelta(aTimestamps[0], aTimestamps[1]);
		dbg_msg("perf/graphics/vulkan", "event=gpu_transfer_batch backend_frame=%" PRIu64 " gpu_transfer_ms=%.6f", Query.m_Frame, (double)Delta * (double)m_FrameTimestampPeriod / 1e6);
		Query = {};
	}

	uint64_t TimestampDelta(uint64_t Start, uint64_t End) const
	{
		const uint64_t Delta = End - Start;
		return m_FrameTimestampValidBits < 64 ? Delta & ((uint64_t{1} << m_FrameTimestampValidBits) - 1) : Delta;
	}

	void ReadFrameTimestampQuery(size_t ImageIndex)
	{
		if(!m_FrameTimestampQueriesSupported || m_FrameTimestampQueryPool == VK_NULL_HANDLE || ImageIndex >= m_vFrameTimestampQueriesPending.size() || !m_vFrameTimestampQueriesPending[ImageIndex])
			return;

		std::array<uint64_t, FRAME_TIMESTAMP_QUERY_COUNT> aTimestamps{};
		const VkResult Result = vkGetQueryPoolResults(m_VKDevice, m_FrameTimestampQueryPool, FrameTimestampQueryOffset(ImageIndex), FRAME_TIMESTAMP_QUERY_COUNT, sizeof(aTimestamps), aTimestamps.data(), sizeof(uint64_t), VK_QUERY_RESULT_64_BIT);
		if(Result != VK_SUCCESS)
			return;

		m_vFrameTimestampQueriesPending[ImageIndex] = false;

		const uint64_t Delta = TimestampDelta(aTimestamps[0], aTimestamps[1]);
		m_FrameProfileStats.m_GPUFrameTime = std::chrono::nanoseconds(static_cast<int64_t>((double)Delta * (double)m_FrameTimestampPeriod));
		m_FrameProfileStats.m_HasGPUFrameTime = true;
	}

	void BeginFrameTimestampQuery(VkCommandBuffer CommandBuffer)
	{
		if(!FrameProfilingEnabled() || !m_FrameTimestampQueriesSupported || m_FrameTimestampQueryPool == VK_NULL_HANDLE)
			return;

		const uint32_t QueryOffset = FrameTimestampQueryOffset(m_CurImageIndex);
		vkCmdResetQueryPool(CommandBuffer, m_FrameTimestampQueryPool, QueryOffset, FRAME_TIMESTAMP_QUERY_COUNT);
		vkCmdWriteTimestamp(CommandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, m_FrameTimestampQueryPool, QueryOffset);
		m_FrameTimestampQueryRecorded = true;
	}

	void EndFrameTimestampQuery(VkCommandBuffer CommandBuffer)
	{
		if(!m_FrameTimestampQueryRecorded || !m_FrameTimestampQueriesSupported || m_FrameTimestampQueryPool == VK_NULL_HANDLE)
			return;

		vkCmdWriteTimestamp(CommandBuffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, m_FrameTimestampQueryPool, FrameTimestampQueryOffset(m_CurImageIndex) + 1);
	}

	void MarkFrameTimestampQueryPending(size_t ImageIndex)
	{
		if(m_FrameTimestampQueryRecorded && m_FrameTimestampQueriesSupported && ImageIndex < m_vFrameTimestampQueriesPending.size())
			m_vFrameTimestampQueriesPending[ImageIndex] = true;
	}

	void BindVertexBuffer(size_t RenderThreadIndex, VkCommandBuffer CommandBuffer, VkBuffer Buffer, VkDeviceSize Offset)
	{
		auto &Stats = DrawProfileStats(RenderThreadIndex);
		if(RenderThreadIndex < m_vDrawCommandStates.size())
		{
			auto &State = m_vDrawCommandStates[RenderThreadIndex];
			if(State.m_VertexBuffer == Buffer && State.m_VertexBufferOffset == Offset)
			{
				Stats.m_VertexBufferBindSkips++;
				return;
			}
			State.m_VertexBuffer = Buffer;
			State.m_VertexBufferOffset = Offset;
		}

		std::array<VkBuffer, 1> aVertexBuffers = {Buffer};
		std::array<VkDeviceSize, 1> aOffsets = {Offset};
		vkCmdBindVertexBuffers(CommandBuffer, 0, 1, aVertexBuffers.data(), aOffsets.data());
		Stats.m_VertexBufferBinds++;
	}

	// 不同顶点格式共用流缓冲。仅把步长余数放进绑定，完整顶点位移交给 draw，
	// 相邻同格式提交不再为每一段重绑。依赖 gl_VertexIndex 的地图网格不走这条路径。
	template<typename TVertex>
	int32_t BindStreamVertices(size_t RenderThreadIndex, VkCommandBuffer CommandBuffer, VkBuffer Buffer, size_t Offset)
	{
		BindVertexBuffer(RenderThreadIndex, CommandBuffer, Buffer, Offset % sizeof(TVertex));
		return static_cast<int32_t>(Offset / sizeof(TVertex));
	}

	void BindIndexBuffer(size_t RenderThreadIndex, VkCommandBuffer CommandBuffer, VkBuffer Buffer, VkDeviceSize Offset, VkIndexType IndexType)
	{
		auto &Stats = DrawProfileStats(RenderThreadIndex);
		if(RenderThreadIndex < m_vDrawCommandStates.size())
		{
			auto &State = m_vDrawCommandStates[RenderThreadIndex];
			if(State.m_IndexBuffer == Buffer && State.m_IndexBufferOffset == Offset && State.m_IndexBufferType == IndexType)
			{
				Stats.m_IndexBufferBindSkips++;
				return;
			}
			State.m_IndexBuffer = Buffer;
			State.m_IndexBufferOffset = Offset;
			State.m_IndexBufferType = IndexType;
		}

		vkCmdBindIndexBuffer(CommandBuffer, Buffer, Offset, IndexType);
		Stats.m_IndexBufferBinds++;
	}

	// 每种布局至多一个动态 UBO。普通贴图、文字和多贴图实例共用同一命令缓冲内的绑定记录。
	// 从首个变化到最后一个变化连续提交，前后未变的纹理槽位保留原绑定。
	void BindSetRange(size_t Thread, VkCommandBuffer CommandBuffer, VkPipelineLayout Layout, const VkDescriptorSet *pSets,
		uint32_t Count, uint32_t DynamicSlot, uint32_t Offset)
	{
		auto &State = m_vDrawCommandStates[Thread];
		auto &Stats = DrawProfileStats(Thread);
		dbg_assert(Count && Count <= State.m_aDescriptorSets.size(), "Invalid descriptor range");
		uint32_t First = 0;
		uint32_t End = Count;
		if(State.m_DescriptorLayout == Layout && State.m_SetCount == Count)
		{
			const auto Unchanged = [&](uint32_t Slot) {
				return State.m_aDescriptorSets[Slot] == pSets[Slot] && (Slot != DynamicSlot || State.m_DynamicOffset == Offset);
			};
			while(First < End && Unchanged(First))
				++First;
			while(End > First && Unchanged(End - 1))
				--End;
			Stats.m_DescriptorBindSkips += Count - (End - First);
			if(First == End)
				return;
		}
		State.m_DescriptorLayout = Layout;
		State.m_SetCount = Count;
		State.m_DynamicOffset = Offset;
		std::copy(pSets + First, pSets + End, State.m_aDescriptorSets.begin() + First);
		const bool Dynamic = Offset != SDescriptorBinding::STATIC_OFFSET && First <= DynamicSlot && DynamicSlot < End;
		vkCmdBindDescriptorSets(CommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, Layout, First, End - First, pSets + First,
			Dynamic ? 1u : 0u, Dynamic ? &Offset : nullptr);
		++Stats.m_DescriptorBinds;
	}

	void BindDescriptors(size_t Thread, VkCommandBuffer CommandBuffer, VkPipelineLayout Layout, SDescriptorBinding First, const SDescriptorBinding *pUniform = nullptr)
	{
		const VkDescriptorSet aSets[] = {First.m_Descriptor, pUniform ? pUniform->m_Descriptor : VK_NULL_HANDLE};
		BindSetRange(Thread, CommandBuffer, Layout, aSets, pUniform ? 2u : 1u, pUniform ? 1u : 0u, pUniform ? pUniform->m_Offset : First.m_Offset);
	}

	void BindTextureAndUniform(size_t RenderThreadIndex, VkCommandBuffer CommandBuffer, VkPipelineLayout PipeLayout, VkDescriptorSet Texture, const SDescriptorBinding &Uniform)
	{
		BindDescriptors(RenderThreadIndex, CommandBuffer, PipeLayout, {Texture}, &Uniform);
	}

	void DrawIndexed(size_t RenderThreadIndex, VkCommandBuffer CommandBuffer, uint32_t IndexCount, uint32_t InstanceCount, VkDeviceSize FirstIndex, int32_t VertexOffset, uint32_t FirstInstance)
	{
		DrawProfileStats(RenderThreadIndex).m_DrawCalls++;
		vkCmdDrawIndexed(CommandBuffer, IndexCount, InstanceCount, static_cast<uint32_t>(FirstIndex), VertexOffset, FirstInstance);
	}

	void Draw(size_t RenderThreadIndex, VkCommandBuffer CommandBuffer, uint32_t VertexCount, uint32_t InstanceCount, uint32_t FirstVertex, uint32_t FirstInstance)
	{
		DrawProfileStats(RenderThreadIndex).m_DrawCalls++;
		vkCmdDraw(CommandBuffer, VertexCount, InstanceCount, FirstVertex, FirstInstance);
	}

	void RecordBarrier(uint32_t MemoryBarrierCount, uint32_t BufferBarrierCount, uint32_t ImageBarrierCount)
	{
		m_FrameProfileStats.m_BarrierCalls++;
		m_FrameProfileStats.m_Barriers += MemoryBarrierCount + BufferBarrierCount + ImageBarrierCount;
	}

	void FlushMergedMappedMemoryRanges(std::span<VkMappedMemoryRange> Ranges, bool Ordered)
	{
		const size_t Count = vulkan_memory::MergeRanges(Ranges, Ordered);
		m_FrameProfileStats.m_FlushCalls++;
		m_FrameProfileStats.m_FlushRanges += Count;
		const VkResult Result = vkFlushMappedMemoryRanges(m_VKDevice, static_cast<uint32_t>(Count), Ranges.data());
		(void)CheckVulkanResult(Result, GFX_ERROR_TYPE_RENDER_CMD_FAILED, "vkFlushMappedMemoryRanges failed.");
	}

	VkResult InvalidateReadbackMemory(const SDeviceMemoryBlock &Memory)
	{
		if(vulkan_memory::IsHostCoherent(Memory.m_Properties))
			return VK_SUCCESS;
		const auto Range = QmVulkanReadbackMemoryRange(Memory.m_Mem);
		const auto StartTime = m_FrameProfilingActive ? time_get_nanoseconds() : 0ns;
		const VkResult Result = vkInvalidateMappedMemoryRanges(m_VKDevice, 1, &Range);
		if(m_FrameProfilingActive)
			m_FrameProfileStats.m_CPUInvalidateTime += time_get_nanoseconds() - StartTime;
		m_FrameProfileStats.m_InvalidateCalls++;
		m_FrameProfileStats.m_InvalidateRanges++;
		return Result;
	}

	VkResult QueueSubmit(VkQueue Queue, uint32_t SubmitCount, const VkSubmitInfo *pSubmits, VkFence Fence)
	{
		const auto StartTime = m_FrameProfilingActive ? time_get_nanoseconds() : 0ns;
		VkResult Result = vkQueueSubmit(Queue, SubmitCount, pSubmits, Fence);
		if(m_FrameProfilingActive)
			m_FrameProfileStats.m_CPUQueueSubmitTime += time_get_nanoseconds() - StartTime;
		m_FrameProfileStats.m_QueueSubmits += SubmitCount;
		for(uint32_t SubmitIndex = 0; SubmitIndex < SubmitCount; ++SubmitIndex)
			m_FrameProfileStats.m_QueueSubmitCommandBuffers += pSubmits[SubmitIndex].commandBufferCount;
		return Result;
	}

	VkResult WaitForFences(uint32_t FenceCount, const VkFence *pFences, VkBool32 WaitAll, uint64_t Timeout)
	{
		const auto StartTime = m_FrameProfilingActive ? time_get_nanoseconds() : 0ns;
		VkResult Result = vkWaitForFences(m_VKDevice, FenceCount, pFences, WaitAll, Timeout);
		if(m_FrameProfilingActive)
			m_FrameProfileStats.m_CPUFenceWaitTime += time_get_nanoseconds() - StartTime;
		m_FrameProfileStats.m_FenceWaits += FenceCount;
		return Result;
	}

	VkResult QueueWaitIdle(VkQueue Queue)
	{
		const auto StartTime = m_FrameProfilingActive ? time_get_nanoseconds() : 0ns;
		VkResult Result = vkQueueWaitIdle(Queue);
		if(m_FrameProfilingActive)
			m_FrameProfileStats.m_CPUQueueWaitTime += time_get_nanoseconds() - StartTime;
		m_FrameProfileStats.m_QueueWaits++;
		return Result;
	}

	VkResult DeviceWaitIdle()
	{
		// 设备已被销毁时不能再进驱动，按设备丢失处理，让上层走重建/报错路径。
		if(m_VKDevice == VK_NULL_HANDLE)
			return VK_ERROR_DEVICE_LOST;
		const auto StartTime = m_FrameProfilingActive ? time_get_nanoseconds() : 0ns;
		VkResult Result = vkDeviceWaitIdle(m_VKDevice);
		if(m_FrameProfilingActive)
			m_FrameProfileStats.m_CPUDeviceWaitTime += time_get_nanoseconds() - StartTime;
		m_FrameProfileStats.m_DeviceWaits++;
		return Result;
	}

	/************************
	 * COMMAND IMPLEMENTATION
	 ************************/
	template<typename TName>
	[[nodiscard]] static bool IsInCommandRange(TName CMD, TName Min, TName Max)
	{
		return CMD >= Min && CMD < Max;
	}

	[[nodiscard]] ERunCommandReturnTypes FinishMainCommand(const CCommandBuffer::SCommand *pCommand, bool Success, std::chrono::nanoseconds StartTime)
	{
		if(m_FrameProfilingActive)
			m_FrameProfileStats.m_CPUMainCommandRecordTime += time_get_nanoseconds() - StartTime;
		++m_FrameProfileStats.m_MainCommandRecords;
		if(!Success)
		{
			if(!m_HasError)
			{
				char aError[128];
				str_format(aError, sizeof(aError), "Vulkan command %d failed without API details (recording thread 0).", (int)pCommand->m_Cmd);
				SetError(GFX_ERROR_TYPE_RENDER_CMD_FAILED, aError);
			}
			return RUN_COMMAND_COMMAND_ERROR;
		}
		// 窗口生命周期仍交由 SDL 继续处理。
		return pCommand->m_Cmd == CCommandBuffer::CMD_WINDOW_CREATE_NTF || pCommand->m_Cmd == CCommandBuffer::CMD_WINDOW_DESTROY_NTF ?
			RUN_COMMAND_COMMAND_UNHANDLED : RUN_COMMAND_COMMAND_HANDLED;
	}

	template<typename TCommand, auto Prepare, auto Record>
	[[nodiscard]] ERunCommandReturnTypes DispatchDraw(const CCommandBuffer::SCommand *pBase, uint8_t InstanceCount = 1)
	{
		const auto *pCommand = static_cast<const TCommand *>(pBase);
		m_FrameProfileStats.m_RenderCommands += InstanceCount;
		const size_t Thread = m_RenderScheduler.ThreadIndex(m_ForceSingleThreadedRender);
		const bool Queue = Thread != 0 && !m_RenderingPaused;
		SRenderCommandExecuteBuffer Local;
		auto &Buffer = Queue ?
			static_cast<SRenderCommandExecuteBuffer &>(m_vWorkerBatches[Thread - 1].m_vDraws.emplace_back()) : Local;
		Buffer.m_ThreadIndex = static_cast<uint32_t>(Thread);
		Buffer.m_InstanceCount = InstanceCount;
		const auto PrepareStart = m_FrameProfilingActive ? time_get_nanoseconds() : 0ns;
		if constexpr(!std::is_same_v<decltype(Prepare), std::nullptr_t>)
			(this->*Prepare)(Buffer, pCommand);
		if(m_FrameProfilingActive)
			m_FrameProfileStats.m_CPUCommandPrepareTime += time_get_nanoseconds() - PrepareStart;
		++m_FrameProfileStats.m_CommandPrepares;
		m_RenderScheduler.RecordDrawCalls(Buffer.m_EstimatedRenderCallCount);

		if(m_RenderingPaused)
			return RUN_COMMAND_COMMAND_HANDLED;
		if(!Queue)
		{
			const auto Start = m_FrameProfilingActive ? time_get_nanoseconds() : 0ns;
			return FinishMainCommand(pBase, (this->*Record)(pCommand, Buffer), Start);
		}

		auto &Draw = static_cast<SQueuedDraw &>(Buffer);
		Draw.m_pCommand = pCommand;
		Draw.m_pRecord = [](CCommandProcessorFragment_Vulkan &Backend, SQueuedDraw &Job) {
			return (Backend.*Record)(static_cast<const TCommand *>(Job.m_pCommand), Job);
		};
		// 工作段只沿线程编号递增，上一段交接后生产者不再访问其 vector。
		if(m_UsedWorkerCount != Thread)
		{
			if(m_UsedWorkerCount)
				StartRenderThread(m_UsedWorkerCount - 1);
			m_UsedWorkerCount = Thread;
		}
		return RUN_COMMAND_COMMAND_HANDLED;
	}

	[[nodiscard]] bool ExecuteImmediate(const CCommandBuffer::SCommand *pCommand)
	{
		using TCmd = CCommandBuffer;
		switch(pCommand->m_Cmd)
		{
		case TCmd::CMD_TEXTURE_CREATE:
			return Cmd_Texture_Create(static_cast<const TCmd::SCommand_Texture_Create *>(pCommand));
		case TCmd::CMD_TEXTURE_DESTROY:
			return Cmd_Texture_Destroy(static_cast<const TCmd::SCommand_Texture_Destroy *>(pCommand));
		case TCmd::CMD_TEXTURE_UPDATE:
			return Cmd_Texture_Update(static_cast<const TCmd::SCommand_Texture_Update *>(pCommand));
		case TCmd::CMD_TEXT_TEXTURES_CREATE:
			return Cmd_TextTextures_Create(static_cast<const TCmd::SCommand_TextTextures_Create *>(pCommand));
		case TCmd::CMD_TEXT_TEXTURES_DESTROY:
			return Cmd_TextTextures_Destroy(static_cast<const TCmd::SCommand_TextTextures_Destroy *>(pCommand));
		case TCmd::CMD_TEXT_TEXTURE_UPDATE:
			return Cmd_TextTexture_Update(static_cast<const TCmd::SCommand_TextTexture_Update *>(pCommand));
		case TCmd::CMD_CREATE_BUFFER_OBJECT:
			return Cmd_CreateBufferObject(static_cast<const TCmd::SCommand_CreateBufferObject *>(pCommand));
		case TCmd::CMD_RECREATE_BUFFER_OBJECT:
			return Cmd_RecreateBufferObject(static_cast<const TCmd::SCommand_RecreateBufferObject *>(pCommand));
		case TCmd::CMD_UPDATE_BUFFER_OBJECT:
			return Cmd_UpdateBufferObject(static_cast<const TCmd::SCommand_UpdateBufferObject *>(pCommand));
		case TCmd::CMD_COPY_BUFFER_OBJECT:
			return Cmd_CopyBufferObject(static_cast<const TCmd::SCommand_CopyBufferObject *>(pCommand));
		case TCmd::CMD_DELETE_BUFFER_OBJECT:
			return Cmd_DeleteBufferObject(static_cast<const TCmd::SCommand_DeleteBufferObject *>(pCommand));
		case TCmd::CMD_CREATE_BUFFER_CONTAINER:
			return Cmd_CreateBufferContainer(static_cast<const TCmd::SCommand_CreateBufferContainer *>(pCommand));
		case TCmd::CMD_DELETE_BUFFER_CONTAINER:
			return Cmd_DeleteBufferContainer(static_cast<const TCmd::SCommand_DeleteBufferContainer *>(pCommand));
		case TCmd::CMD_UPDATE_BUFFER_CONTAINER:
			return Cmd_UpdateBufferContainer(static_cast<const TCmd::SCommand_UpdateBufferContainer *>(pCommand));
		case TCmd::CMD_INDICES_REQUIRED_NUM_NOTIFY:
			return Cmd_IndicesRequiredNumNotify(static_cast<const TCmd::SCommand_IndicesRequiredNumNotify *>(pCommand));
		case TCmd::CMD_SWAP:
			return Cmd_Swap(static_cast<const TCmd::SCommand_Swap *>(pCommand));
		case TCmd::CMD_VSYNC:
			return Cmd_VSync(static_cast<const TCmd::SCommand_VSync *>(pCommand));
		case TCmd::CMD_MULTISAMPLING:
			return Cmd_MultiSampling(static_cast<const TCmd::SCommand_MultiSampling *>(pCommand));
		case TCmd::CMD_TRY_SWAP_AND_READ_PIXEL:
			return Cmd_ReadPixel(static_cast<const TCmd::SCommand_TrySwapAndReadPixel *>(pCommand));
		case TCmd::CMD_TRY_SWAP_AND_SCREENSHOT:
			return Cmd_Screenshot(static_cast<const TCmd::SCommand_TrySwapAndScreenshot *>(pCommand));
		case TCmd::CMD_UPDATE_VIEWPORT:
			return Cmd_Update_Viewport(static_cast<const TCmd::SCommand_Update_Viewport *>(pCommand));
		case TCmd::CMD_WINDOW_CREATE_NTF:
			return Cmd_WindowCreateNtf(static_cast<const TCmd::SCommand_WindowCreateNtf *>(pCommand));
		case TCmd::CMD_WINDOW_DESTROY_NTF:
			return Cmd_WindowDestroyNtf(static_cast<const TCmd::SCommand_WindowDestroyNtf *>(pCommand));
		case TCmd::CMD_CREATE_MESH_3D:
			return Cmd_CreateMesh3D(static_cast<const TCmd::SCommand_CreateMesh3D *>(pCommand));
		case TCmd::CMD_DELETE_MESH_3D:
			return Cmd_DeleteMesh3D(static_cast<const TCmd::SCommand_DeleteMesh3D *>(pCommand));
		case TCmd::CMD_BEGIN_3D:
			return Cmd_Begin3D(static_cast<const TCmd::SCommand_Begin3D *>(pCommand));
		case TCmd::CMD_DRAW_MESH_3D:
			return Cmd_DrawMesh3D(static_cast<const TCmd::SCommand_DrawMesh3D *>(pCommand));
		case TCmd::CMD_END_3D:
			return Cmd_End3D(static_cast<const TCmd::SCommand_End3D *>(pCommand));
		case TCmd::CMD_RENDER_TARGET_CREATE:
			return Cmd_RenderTarget_Create(static_cast<const TCmd::SCommand_RenderTarget_Create *>(pCommand));
		case TCmd::CMD_RENDER_TARGET_DESTROY:
			return Cmd_RenderTarget_Destroy(static_cast<const TCmd::SCommand_RenderTarget_Destroy *>(pCommand));
		case TCmd::CMD_RENDER_TARGET_BEGIN:
			return Cmd_RenderTarget_Begin(static_cast<const TCmd::SCommand_RenderTarget_Begin *>(pCommand));
		case TCmd::CMD_RENDER_TARGET_END:
			return Cmd_RenderTarget_End(static_cast<const TCmd::SCommand_RenderTarget_End *>(pCommand));
		case TCmd::CMD_RENDER_TARGET_DRAW:
			return Cmd_RenderTarget_Draw(static_cast<const TCmd::SCommand_RenderTarget_Draw *>(pCommand));
		case TCmd::CMD_RENDER_TARGET_CAPTURE_BACKBUFFER:
			return Cmd_RenderTarget_CaptureBackbuffer(static_cast<const TCmd::SCommand_RenderTarget_CaptureBackbuffer *>(pCommand));
		case TCmd::CMD_RENDER_TARGET_GAUSSIAN_BLUR_PASS:
			return Cmd_RenderTarget_GaussianBlurPass(static_cast<const TCmd::SCommand_RenderTarget_GaussianBlurPass *>(pCommand));
		case TCmd::CMD_RENDER_TARGET_READBACK:
			return Cmd_RenderTarget_Readback(static_cast<const TCmd::SCommand_RenderTarget_Readback *>(pCommand));
		case TCmd::CMD_RENDER_TARGET_READBACK_FLUSH:
			return FlushTargetReadback();
		default:
			// 其他后端专用命令在 Vulkan 中没有工作。
			return true;
		}
	}

	[[nodiscard]] ERunCommandReturnTypes DispatchGraphicsCommand(const CCommandBuffer::SCommand *pCommand)
	{
		using TCmd = CCommandBuffer;
		using TVulkan = CCommandProcessorFragment_Vulkan;
		switch(pCommand->m_Cmd)
		{
		case TCmd::CMD_CLEAR:
			return DispatchDraw<TCmd::SCommand_Clear, &TVulkan::Cmd_Clear_FillExecuteBuffer, &TVulkan::Cmd_Clear>(pCommand);
		case TCmd::CMD_RENDER:
			return DispatchDraw<TCmd::SCommand_Render, &TVulkan::Cmd_Render_FillExecuteBuffer, &TVulkan::Cmd_Render>(pCommand);
		case TCmd::CMD_RENDER_TEX3D:
			return DispatchDraw<TCmd::SCommand_RenderTex3D, &TVulkan::Cmd_RenderTex3D_FillExecuteBuffer, &TVulkan::Cmd_RenderTex3D>(pCommand);
		case TCmd::CMD_RENDER_TILE_LAYER:
			return DispatchDraw<TCmd::SCommand_RenderTileLayer, &TVulkan::Cmd_RenderTileLayer_FillExecuteBuffer, &TVulkan::Cmd_RenderTileLayer>(pCommand);
		case TCmd::CMD_RENDER_BORDER_TILE:
			return DispatchDraw<TCmd::SCommand_RenderBorderTile, &TVulkan::Cmd_RenderBorderTile_FillExecuteBuffer, &TVulkan::Cmd_RenderBorderTile>(pCommand);
		case TCmd::CMD_RENDER_QUAD_LAYER:
		case TCmd::CMD_RENDER_QUAD_LAYER_GROUPED:
			return DispatchDraw<TCmd::SCommand_RenderQuadLayer, &TVulkan::Cmd_RenderQuadLayer_FillExecuteBuffer, &TVulkan::Cmd_RenderQuadLayer>(pCommand);
		case TCmd::CMD_RENDER_TEXT:
			return DispatchDraw<TCmd::SCommand_RenderText, &TVulkan::Cmd_RenderText_FillExecuteBuffer, &TVulkan::Cmd_RenderText>(pCommand);
		case TCmd::CMD_RENDER_QUAD_CONTAINER:
			return DispatchDraw<TCmd::SCommand_RenderQuadContainer, &TVulkan::Cmd_RenderQuadContainer_FillExecuteBuffer, &TVulkan::Cmd_RenderQuadContainer>(pCommand);
		case TCmd::CMD_RENDER_QUAD_CONTAINER_EX:
			return DispatchDraw<TCmd::SCommand_RenderQuadContainerEx, &TVulkan::Cmd_RenderQuadContainerEx_FillExecuteBuffer, &TVulkan::Cmd_RenderQuadContainerEx>(pCommand);
		case TCmd::CMD_RENDER_QUAD_CONTAINER_SPRITE_MULTIPLE:
			return DispatchDraw<TCmd::SCommand_RenderQuadContainerAsSpriteMultiple, &TVulkan::Cmd_RenderQuadContainerAsSpriteMultiple_FillExecuteBuffer, &TVulkan::Cmd_RenderQuadContainerAsSpriteMultiple>(pCommand);
		case TCmd::CMD_RENDER_MEDIA_ISLAND_SDF:
			return DispatchDraw<TCmd::SCommand_RenderMediaIslandSdf, &TVulkan::Cmd_RenderMediaIslandSdf_FillExecuteBuffer, &TVulkan::Cmd_RenderMediaIslandSdf>(pCommand);
		case TCmd::CMD_RENDER_ROUNDED_RECT_SDF:
		{
			// 只延迟到同一条命令链上连续同状态片段的末端。任意其他绘制、标记、
			// 图层边界、纹理或裁剪变化都必须在提交本段之后处理。
			const auto *pRect = static_cast<const TCmd::SCommand_RenderRoundedRectSdf *>(pCommand);
			if(m_RoundedRunLength == 0)
				m_pRoundedRun = pRect;
			++m_RoundedRunLength;
			if(m_RoundedRunLength < MAX_ROUNDED_INSTANCES && pRect->m_pNext && pRect->m_pNext->m_Cmd == TCmd::CMD_RENDER_ROUNDED_RECT_SDF)
			{
				const auto *pNext = static_cast<const TCmd::SCommand_RenderRoundedRectSdf *>(pRect->m_pNext);
				if(pRect->m_State.SameRenderState(pNext->m_State) &&
					(pRect->m_Params.m_TextureParams0.x > 0.5f) == (pNext->m_Params.m_TextureParams0.x > 0.5f))
					return RUN_COMMAND_COMMAND_HANDLED;
			}
			const auto *pFirst = std::exchange(m_pRoundedRun, nullptr);
			const auto Count = std::exchange(m_RoundedRunLength, uint8_t{0});
			return DispatchDraw<TCmd::SCommand_RenderRoundedRectSdf, &TVulkan::Cmd_RenderRoundedRectSdf_FillExecuteBuffer, &TVulkan::Cmd_RenderRoundedRectSdf>(pFirst, Count);
		}
		case TCmd::CMD_RENDER_PROCEDURAL_RING:
			return DispatchDraw<TCmd::SCommand_RenderProceduralRing, &TVulkan::Cmd_RenderProceduralRing_FillExecuteBuffer, &TVulkan::Cmd_RenderProceduralRing>(pCommand);
		case TCmd::CMD_RENDER_PROCEDURAL_ENTITY_BATCH:
			return DispatchDraw<TCmd::SCommand_RenderProceduralEntityBatch, &TVulkan::Cmd_RenderProceduralEntityBatch_FillExecuteBuffer, &TVulkan::Cmd_RenderProceduralEntityBatch>(pCommand);
		case TCmd::CMD_TRACY_GPU_MARKER:
			return DispatchDraw<TCmd::SCommand_TracyGpuMarker, nullptr, &TVulkan::Cmd_TracyGpuMarker>(pCommand);
		default:
			const auto Start = m_FrameProfilingActive ? time_get_nanoseconds() : 0ns;
			return FinishMainCommand(pCommand, ExecuteImmediate(pCommand), Start);
		}
	}

	[[nodiscard]] ERunCommandReturnTypes RunCommand(const CCommandBuffer::SCommand *pBaseCommand) override
	{
		// 图形故障后仍须执行 POST_SHUTDOWN：它会 join 渲染工作线程。
		// 否则处理器析构时，仍可 join 的 std::thread 会触发 std::terminate。
		const bool PostShutdown = pBaseCommand->m_Cmd == CCommandProcessorFragment_GLBase::CMD_POST_SHUTDOWN;
		const bool LifecycleCommand = PostShutdown || pBaseCommand->m_Cmd == CCommandProcessorFragment_GLBase::CMD_SHUTDOWN ||
					      pBaseCommand->m_Cmd == CCommandBuffer::CMD_WINDOW_DESTROY_NTF || pBaseCommand->m_Cmd == CCommandBuffer::CMD_WINDOW_CREATE_NTF;
		if(m_HasError && !PostShutdown)
		{
			// ignore all further commands
			return ERunCommandReturnTypes::RUN_COMMAND_COMMAND_ERROR;
		}

		// 结算已提交的离屏读回不需要获取下一张窗口图像，最小化窗口时也要能排空。
		if(pBaseCommand->m_Cmd == CCommandBuffer::CMD_RENDER_TARGET_READBACK_FLUSH && !m_FramePrepared)
			return FlushTargetReadback() ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;

		if(!LifecycleCommand && m_VulkanInitializationComplete && !m_RenderingPaused && !m_FramePrepared)
		{
			// StartCommands 已经把本命令缓冲的统计计入当前帧；
			// PrepareFrame 会重置帧画像，这里在成功准备后补回，避免丢计数。
			const size_t CommandCount = m_CommandsInPipe;
			const size_t EstimatedRenderCallCount = m_RenderCallsInPipe;
			if(!PrepareFrame())
				return ERunCommandReturnTypes::RUN_COMMAND_COMMAND_ERROR;
			if(m_FrameProfilingActive)
			{
				m_FrameProfileStats.m_CommandCount += CommandCount;
				m_FrameProfileStats.m_EstimatedRenderCallCount += EstimatedRenderCallCount;
			}
		}

		if(++m_CurCommandInPipe == m_CommandsInPipe)
			m_RenderScheduler.UseMainThread();
		if(IsInCommandRange<decltype(pBaseCommand->m_Cmd)>(pBaseCommand->m_Cmd, CCommandBuffer::CMD_FIRST, CCommandBuffer::CMD_COUNT))
			return DispatchGraphicsCommand(pBaseCommand);

		switch(pBaseCommand->m_Cmd)
		{
		case CCommandProcessorFragment_GLBase::CMD_INIT:
			if(!Cmd_Init(static_cast<const SCommand_Init *>(pBaseCommand)))
			{
				SetWarningPreMsg("Could not initialize Vulkan: ");
				return RUN_COMMAND_COMMAND_WARNING;
			}
			break;
		case CCommandProcessorFragment_GLBase::CMD_SHUTDOWN:
			if(!Cmd_Shutdown(static_cast<const SCommand_Shutdown *>(pBaseCommand)))
			{
				SetWarningPreMsg("Could not shutdown Vulkan: ");
				return RUN_COMMAND_COMMAND_WARNING;
			}
			break;

		case CCommandProcessorFragment_GLBase::CMD_PRE_INIT:
			if(!Cmd_PreInit(static_cast<const CCommandProcessorFragment_GLBase::SCommand_PreInit *>(pBaseCommand)))
			{
				SetWarningPreMsg("Could not initialize Vulkan: ");
				return RUN_COMMAND_COMMAND_WARNING;
			}
			break;
		case CCommandProcessorFragment_GLBase::CMD_POST_SHUTDOWN:
			if(!Cmd_PostShutdown(static_cast<const CCommandProcessorFragment_GLBase::SCommand_PostShutdown *>(pBaseCommand)))
			{
				SetWarningPreMsg("Could not shutdown Vulkan: ");
				return RUN_COMMAND_COMMAND_WARNING;
			}
			break;
		default:
			return ERunCommandReturnTypes::RUN_COMMAND_COMMAND_UNHANDLED;
		}

		return ERunCommandReturnTypes::RUN_COMMAND_COMMAND_HANDLED;
	}

	[[nodiscard]] bool Cmd_Init(const SCommand_Init *pCommand)
	{
		*pCommand->m_pInitError = -2;
		m_pBackendCapabilities = pCommand->m_pCapabilities;
		pCommand->m_pCapabilities->m_MediaIslandSdf = false;
		pCommand->m_pCapabilities->m_RoundedRectSdf = false;
		pCommand->m_pCapabilities->m_ProceduralRing.store(false, std::memory_order_release);
		pCommand->m_pCapabilities->m_ProceduralEntityBatch.store(false, std::memory_order_release);
		pCommand->m_pCapabilities->m_Render3D.store(false, std::memory_order_release);
		pCommand->m_pCapabilities->m_RenderTargetDepth = false;
		pCommand->m_pCapabilities->m_RenderTargetGaussianBlur = false;
		pCommand->m_pCapabilities->m_BackbufferCapture = false;
		pCommand->m_pCapabilities->m_RenderTargetMSAA = false;
		// 交换链通道结束时已 resolve，捕获读取单采样交换链；离屏管线也独立使用单采样。
		pCommand->m_pCapabilities->m_RenderTargetExternalPassRequiresSingleSample = false;
		pCommand->m_pCapabilities->m_TileBuffering = true;
		pCommand->m_pCapabilities->m_QuadBuffering = true;
		pCommand->m_pCapabilities->m_TextBuffering = true;
		pCommand->m_pCapabilities->m_QuadContainerBuffering = true;
		pCommand->m_pCapabilities->m_ShaderSupport = true;
		m_MultiSamplingCount = (g_Config.m_GfxFsaaSamples & 0xFFFFFFFE); // ignore the uneven bit, only even multi sampling works
		pCommand->m_pCapabilities->m_RenderTargets = false;

		pCommand->m_pCapabilities->m_MipMapping = true;
		pCommand->m_pCapabilities->m_3DTextures = false;
		pCommand->m_pCapabilities->m_2DArrayTextures = true;
		pCommand->m_pCapabilities->m_NPOTTextures = true;

		pCommand->m_pCapabilities->m_ContextMajor = (int)VK_API_VERSION_MAJOR(m_EffectiveApiVersion);
		pCommand->m_pCapabilities->m_ContextMinor = (int)VK_API_VERSION_MINOR(m_EffectiveApiVersion);
		pCommand->m_pCapabilities->m_ContextPatch = (int)VK_API_VERSION_PATCH(m_EffectiveApiVersion);
		pCommand->m_pCapabilities->m_DetectedContextMajor = 0;
		pCommand->m_pCapabilities->m_DetectedContextMinor = 0;
		pCommand->m_pCapabilities->m_DetectedContextPatch = 0;

		pCommand->m_pCapabilities->m_TrianglesAsQuads = true;

		m_GlobalTextureLodBIAS = g_Config.m_GfxGLTextureLODBIAS;
		m_pTextureMemoryUsage = pCommand->m_pTextureMemoryUsage;
		m_pBufferMemoryUsage = pCommand->m_pBufferMemoryUsage;
		m_pStreamMemoryUsage = pCommand->m_pStreamMemoryUsage;
		m_pStagingMemoryUsage = pCommand->m_pStagingMemoryUsage;
		m_pDeviceMemoryBudgetBytes = pCommand->m_pDeviceMemoryBudgetBytes;
		m_pDeviceMemoryUsageBytes = pCommand->m_pDeviceMemoryUsageBytes;
		m_pDeviceMemoryBudgetSequence = pCommand->m_pDeviceMemoryBudgetSequence;
		m_pDeviceMemoryBudgetAvailable = pCommand->m_pDeviceMemoryBudgetAvailable;

		*pCommand->m_pReadPresentedImageDataFunc = [this](uint32_t &Width, uint32_t &Height, CImageInfo::EImageFormat &Format, std::vector<uint8_t> &vDstData) {
			return GetPresentedImageData(Width, Height, Format, vDstData);
		};

		m_pWindow = pCommand->m_pWindow;

		if(m_VKInstance == VK_NULL_HANDLE)
			return false;

		m_pStorage = pCommand->m_pStorage;
		if(m_pStorage && m_VKDevice != VK_NULL_HANDLE)
		{
			VkPhysicalDeviceProperties Properties;
			vkGetPhysicalDeviceProperties(m_VKGPU, &Properties);
			const auto Result = m_PipelineCache.Open(*m_pStorage, m_VKDevice, Properties, vkCreatePipelineCache);
			if(Result == VK_ERROR_DEVICE_LOST)
				return CheckVulkanResult(Result, GFX_ERROR_TYPE_INIT, "Device lost during pipeline cache creation.");
		}
		if(InitVulkan<true>() != 0)
			return false;
		m_DeviceMemoryBudgetLastUpdateNs = 0;
		UpdateDeviceMemoryBudget(true);
		pCommand->m_pCapabilities->m_ContextMajor = (int)VK_API_VERSION_MAJOR(m_EffectiveApiVersion);
		pCommand->m_pCapabilities->m_ContextMinor = (int)VK_API_VERSION_MINOR(m_EffectiveApiVersion);
		pCommand->m_pCapabilities->m_ContextPatch = (int)VK_API_VERSION_PATCH(m_EffectiveApiVersion);
		pCommand->m_pCapabilities->m_DetectedContextMajor = pCommand->m_pCapabilities->m_ContextMajor;
		pCommand->m_pCapabilities->m_DetectedContextMinor = pCommand->m_pCapabilities->m_ContextMinor;
		pCommand->m_pCapabilities->m_DetectedContextPatch = pCommand->m_pCapabilities->m_ContextPatch;
		// QmVulkan 扩展能力仅在对应管线真实可用时暴露；关闭扩展时保持纯净化。
		pCommand->m_pCapabilities->m_MediaIslandSdf.store(m_QmMediaIslandSdfPipelineValid, std::memory_order_release);
		pCommand->m_pCapabilities->m_RoundedRectSdf.store(m_QmRoundedRectSdfPipelineValid, std::memory_order_release);
		SyncProceduralRingCapability();
		pCommand->m_pCapabilities->m_SpriteTextureSlots = m_SpriteTextureSlots;
		pCommand->m_pCapabilities->m_SolidStream = m_SolidStream;
		pCommand->m_pCapabilities->m_MaskTextures = m_MaskTextures;
		pCommand->m_pCapabilities->m_MaterialGridVectors = m_MaterialGridEnabled ? MATERIAL_GRID_VECTORS : 0;
		pCommand->m_pCapabilities->m_MaterialTextureSlots = m_MaterialGridEnabled ? m_SpriteTextureSlots : 1;
		pCommand->m_pCapabilities->m_ColoredSprites = true;
		pCommand->m_pCapabilities->m_TextOutlines = true;
		pCommand->m_pCapabilities->m_TextStream = true;
		pCommand->m_pCapabilities->m_RenderTargets = SupportsRenderTargetReadback();
		pCommand->m_pCapabilities->m_ReadbackCompletionSignal = SupportsRenderTargetReadback();
		pCommand->m_pCapabilities->m_RenderTargetDepth = SupportsRenderTargetDepth();
		pCommand->m_pCapabilities->m_Render3D.store(m_Render3DPipelinesValid && SupportsRenderTargetDepth(), std::memory_order_release);
		pCommand->m_pCapabilities->m_RenderTargetGaussianBlur = SupportsRenderTargetGaussianBlur();
		pCommand->m_pCapabilities->m_BackbufferCapture = SupportsBackbufferCapture();
		pCommand->m_pCapabilities->m_pRenderTargetSupportReason = RenderTargetReadbackSupportReason();

		if(!PrepareFrame() || m_HasError)
			return false;
		if(!m_FramePrepared)
		{
			SetError(GFX_ERROR_TYPE_INIT, "The first Vulkan frame could not be prepared.");
			return false;
		}

		// 直接在已对齐的暂存块里构造材质表和普通索引，沿用上传范围刷新及帧栅栏回收。
		const auto Populate = [](void *pDestination) {
			static_assert(std::is_trivially_destructible_v<SInitialIndices>);
			auto *pIndices = ::new(pDestination) SInitialIndices;
			return FillGraphicsQuadIndices(pIndices->m_aQuads);
		};
		if(!CreateIndexBuffer(sizeof(SInitialIndices), m_IndexBuffer, m_IndexBufferMemory, Populate))
			return false;
		m_RenderIndexCount = CCommandBuffer::MAX_VERTICES / 4 * 6;

		m_CanAssert = true;
		// 世界段和界面段在同一帧内按编号顺序执行。段尾只封存录制，不提交额外的在途帧。
		pCommand->m_pCapabilities->m_SplitFrame = true;
		*pCommand->m_pInitError = 0;

		return true;
	}

	[[nodiscard]] bool Cmd_Shutdown(const SCommand_Shutdown *pCommand)
	{
		if(m_VKDevice == VK_NULL_HANDLE)
			return true;
		VkResult WaitIdleResult = DeviceWaitIdle();
		if(WaitIdleResult != VK_SUCCESS)
		{
			const char *pCritErrorMsg = CheckVulkanCriticalError(WaitIdleResult);
			if(pCritErrorMsg != nullptr)
				SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Waiting for device idle during shutdown failed.", pCritErrorMsg);
			else
				SetError(EGfxErrorType::GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Waiting for device idle during shutdown failed.");
			return false;
		}

		// 只在正常退出时落盘。交换链重建和帧内提交均不触发驱动导出与磁盘写入。
		if(!m_HasError && m_VulkanInitializationComplete && m_pStorage && m_PipelineCache.Handle())
		{
			VkPhysicalDeviceProperties Properties;
			vkGetPhysicalDeviceProperties(m_VKGPU, &Properties);
			m_PipelineCache.Save(*m_pStorage, m_VKDevice, Properties, vkGetPipelineCacheData);
		}
		CleanupVulkanResources();
		return true;
	}

	void DeferTextureDestruction(size_t Slot)
	{
		auto &Texture = m_vTextures[Slot];
		CurrentFrame().m_vDelayedTextures.push_back(Texture);
		Texture = {};
	}

	[[nodiscard]] bool Cmd_Texture_Destroy(const CCommandBuffer::SCommand_Texture_Destroy *pCommand)
	{
		DeferTextureDestruction(pCommand->m_Slot);
		return true;
	}

	[[nodiscard]] bool Cmd_Texture_Create(const CCommandBuffer::SCommand_Texture_Create *pCommand)
	{
		int Slot = pCommand->m_Slot;
		int Width = pCommand->m_Width;
		int Height = pCommand->m_Height;
		int Flags = pCommand->m_Flags;
		auto Release = TakeGraphicsUploadRelease(pCommand->m_Release);
		auto pData = TakeGraphicsUpload(pCommand->m_pData);

		const VkFormat Format = Flags & TextureFlag::ALPHA_MASK ? VK_FORMAT_R8_UNORM :
					Flags & TextureFlag::GRAY_ALPHA_MASK ? VK_FORMAT_R8G8_UNORM : VK_FORMAT_R8G8B8A8_UNORM;
		return CreateTextureCMD(Slot, Width, Height, Format, Format, Flags, pData);
	}

	[[nodiscard]] bool Cmd_Texture_Update(const CCommandBuffer::SCommand_Texture_Update *pCommand)
	{
		size_t IndexTex = pCommand->m_Slot;
		auto pData = TakeGraphicsUpload(pCommand->m_pData);

		return UpdateTexture(IndexTex, VK_FORMAT_R8G8B8A8_UNORM, pData.get(), pCommand->m_X, pCommand->m_Y, pCommand->m_Width, pCommand->m_Height);
	}

	[[nodiscard]] bool Cmd_RenderTarget_Create(const CCommandBuffer::SCommand_RenderTarget_Create *pCommand);

	[[nodiscard]] bool Cmd_RenderTarget_Destroy(const CCommandBuffer::SCommand_RenderTarget_Destroy *pCommand);

	[[nodiscard]] bool Cmd_RenderTarget_Begin(const CCommandBuffer::SCommand_RenderTarget_Begin *pCommand);
	[[nodiscard]] bool Cmd_TracyGpuMarker(const CCommandBuffer::SCommand_TracyGpuMarker *pCommand, SRenderCommandExecuteBuffer &ExecBuffer);

	[[nodiscard]] bool Cmd_RenderTarget_End(const CCommandBuffer::SCommand_RenderTarget_End *pCommand);

	[[nodiscard]] bool Cmd_RenderTarget_Readback(const CCommandBuffer::SCommand_RenderTarget_Readback *pCommand);

	[[nodiscard]] bool Cmd_RenderTarget_Draw(const CCommandBuffer::SCommand_RenderTarget_Draw *pCommand);

	[[nodiscard]] bool Cmd_RenderTarget_CaptureBackbuffer(const CCommandBuffer::SCommand_RenderTarget_CaptureBackbuffer *pCommand);

	[[nodiscard]] bool Cmd_RenderTarget_GaussianBlurPass(const CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass *pCommand);

	[[nodiscard]] bool Cmd_TextTextures_Create(const CCommandBuffer::SCommand_TextTextures_Create *pCommand)
	{
		int Slot = pCommand->m_Slot;
		int SlotOutline = pCommand->m_SlotOutline;
		int Width = pCommand->m_Width;
		int Height = pCommand->m_Height;

		auto pTmpData = TakeGraphicsUpload(pCommand->m_pTextData);
		auto pTmpData2 = TakeGraphicsUpload(pCommand->m_pTextOutlineData);

		if(!CreateTextureCMD(Slot, Width, Height, VK_FORMAT_R8_UNORM, VK_FORMAT_R8_UNORM, TextureFlag::NO_MIPMAPS, pTmpData))
		{
			DeferTextureDestruction(Slot);
			return false;
		}

		// 上传命令可能已经引用图像，创建失败也要等当前帧结束再释放纹理及其描述符。
		if(!CreateTextureCMD(SlotOutline, Width, Height, VK_FORMAT_R8_UNORM, VK_FORMAT_R8_UNORM, TextureFlag::NO_MIPMAPS, pTmpData2) ||
			!CreateTextDescriptorSet(m_vTextures[Slot], m_vTextures[SlotOutline]) ||
			!CreateTextDescriptorSet(m_vTextures[SlotOutline], m_vTextures[SlotOutline]))
		{
			DeferTextureDestruction(Slot);
			DeferTextureDestruction(SlotOutline);
			return false;
		}
		return true;
	}

	[[nodiscard]] bool Cmd_TextTextures_Destroy(const CCommandBuffer::SCommand_TextTextures_Destroy *pCommand)
	{
		DeferTextureDestruction(pCommand->m_Slot);
		DeferTextureDestruction(pCommand->m_SlotOutline);
		return true;
	}

	[[nodiscard]] bool Cmd_TextTexture_Update(const CCommandBuffer::SCommand_TextTexture_Update *pCommand)
	{
		const size_t Slot = pCommand->m_Slot;
		auto pData = TakeGraphicsUpload(pCommand->m_pData);
		if(!pData || Slot >= m_vTextures.size() || pCommand->m_Count == 0 || pCommand->m_Count > CTextTextureUpload::MAX_REGIONS)
			return false;
		auto &Texture = m_vTextures[Slot];
		const auto Upload = pCommand->View(pData.get());
		if(Texture.m_RescaleCount || Texture.m_MipMapCount != 1 || Upload.m_Regions.size() == 1)
		{
			return Upload.Visit([&](const auto &Region, const uint8_t *pPixels) {
				return UpdateTexture(Slot, VK_FORMAT_R8_UNORM, pPixels, Region.m_X, Region.m_Y, Region.m_Width, Region.m_Height);
			});
		}

		// 分散的字形共用一块暂存内存，整张图集只需进入和离开一次传输状态。
		SMemoryBlock<STAGING_BUFFER_IMAGE_CACHE_ID> Staging;
		if(!GetStagingBufferImage(Staging, Upload.m_pPixels, Upload.m_Bytes))
			return false;
		VkCommandBuffer *pCommands;
		bool Success = GetMemoryCommandBuffer(pCommands) &&
			       ImageBarrier(Texture.m_Img, 0, 1, 0, 1, VK_FORMAT_R8_UNORM, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
		if(Success)
		{
			VkBufferImageCopy aCopies[CTextTextureUpload::MAX_REGIONS];
			uint32_t Count = 0;
			VkDeviceSize Offset = Staging.m_HeapData.m_OffsetToAlign;
			for(const auto &Region : Upload.m_Regions)
			{
				auto &Copy = aCopies[Count++];
				Copy = {};
				Copy.bufferOffset = Offset;
				Copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
				Copy.imageOffset = {Region.m_X, Region.m_Y, 0};
				Copy.imageExtent = {static_cast<uint32_t>(Region.m_Width), static_cast<uint32_t>(Region.m_Height), 1};
				Offset += Region.AlignedSize();
			}
			vkCmdCopyBufferToImage(*pCommands, Staging.m_Buffer, Texture.m_Img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, Count, aCopies);
			Success = ImageBarrier(Texture.m_Img, 0, 1, 0, 1, VK_FORMAT_R8_UNORM, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		}
		UploadAndFreeStagingImageMemBlock(Staging);
		return Success;
	}

	void Cmd_Clear_FillExecuteBuffer(SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand_Clear *pCommand)
	{
		if(!pCommand->m_ForceClear)
		{
			bool ColorChanged = m_aClearColor[0] != pCommand->m_Color.r || m_aClearColor[1] != pCommand->m_Color.g ||
					    m_aClearColor[2] != pCommand->m_Color.b || m_aClearColor[3] != pCommand->m_Color.a;
			m_aClearColor[0] = pCommand->m_Color.r;
			m_aClearColor[1] = pCommand->m_Color.g;
			m_aClearColor[2] = pCommand->m_Color.b;
			m_aClearColor[3] = pCommand->m_Color.a;
			if(ColorChanged)
				ExecBuffer.m_ClearColorInRenderThread = true;
		}
		else
		{
			ExecBuffer.m_ClearColorInRenderThread = true;
		}
		ExecBuffer.m_EstimatedRenderCallCount = 0;
	}

	[[nodiscard]] bool Cmd_Clear(const CCommandBuffer::SCommand_Clear *pCommand, const SRenderCommandExecuteBuffer &ExecBuffer)
	{
		if(ExecBuffer.m_ClearColorInRenderThread)
		{
			std::array<VkClearAttachment, 1> aAttachments = {VkClearAttachment{VK_IMAGE_ASPECT_COLOR_BIT, 0, VkClearValue{VkClearColorValue{{pCommand->m_Color.r, pCommand->m_Color.g, pCommand->m_Color.b, pCommand->m_Color.a}}}}};
			std::array<VkClearRect, 1> aClearRects = {VkClearRect{{{0, 0}, m_VKSwapImgAndViewportExtent.m_SwapImageViewport}, 0, 1}};

			VkCommandBuffer *pCommandBuffer;
			if(!GetGraphicCommandBuffer(pCommandBuffer, ExecBuffer.m_ThreadIndex))
				return false;
			auto &CommandBuffer = *pCommandBuffer;
			vkCmdClearAttachments(CommandBuffer, aAttachments.size(), aAttachments.data(), aClearRects.size(), aClearRects.data());
		}

		return true;
	}

	void Cmd_Render_FillExecuteBuffer(SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand_Render *pCommand)
	{
		bool IsTextured = GetIsTextured(pCommand->m_State);
		if(IsTextured)
		{
			size_t AddressModeIndex = GetAddressModeIndex(pCommand->m_State);
			ExecBuffer.m_TextureDescriptor = m_vTextures[pCommand->m_State.m_Texture].m_aVKStandardTexturedDescrSets[AddressModeIndex].m_Descriptor;
		}

		ExecBuffer.m_IndexBuffer = m_IndexBuffer;

		ExecBuffer.m_EstimatedRenderCallCount = 1;

		ExecBufferFillDynamicStates(pCommand->m_State, ExecBuffer);
	}

	[[nodiscard]] bool Cmd_Render(const CCommandBuffer::SCommand_Render *pCommand, SRenderCommandExecuteBuffer &ExecBuffer)
	{
		if(pCommand->m_pSolid)
			return RenderStandard<GL_SSolidVertex, false>(ExecBuffer, pCommand->m_State, pCommand->m_PrimType, pCommand->m_pSolid, pCommand->m_PrimCount);

		// 次级缓冲尚未取出，且主缓冲还没开始绘制时，才能折叠本段的底色。
		if(m_ThreadCount == 1 && CurrentFrame().m_RecordingSegment == VK_NULL_HANDLE && m_SwapRenderPassActive &&
			!m_RenderTargetActive && !ExecBuffer.m_HasDynamicState && !HasMultiSampling() &&
			m_SwapPassPlan.TryFoldBackgroundQuad(*pCommand, m_VKSurfFormat.format, m_SwapPassClearColor))
			return true;
		return RenderStandard<CCommandBuffer::SVertex, false>(ExecBuffer, pCommand->m_State, pCommand->m_PrimType, pCommand->m_pVertices, pCommand->m_PrimCount);
	}

	void Cmd_RenderMediaIslandSdf_FillExecuteBuffer(SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand_RenderMediaIslandSdf *pCommand);

	void Cmd_RenderRoundedRectSdf_FillExecuteBuffer(SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand_RenderRoundedRectSdf *pCommand);

	void Cmd_RenderProceduralRing_FillExecuteBuffer(SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand_RenderProceduralRing *pCommand);
	void Cmd_RenderProceduralEntityBatch_FillExecuteBuffer(SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand_RenderProceduralEntityBatch *pCommand);

	[[nodiscard]] bool Cmd_RenderMediaIslandSdf(const CCommandBuffer::SCommand_RenderMediaIslandSdf *pCommand, SRenderCommandExecuteBuffer &ExecBuffer);

	[[nodiscard]] bool Cmd_RenderRoundedRectSdf(const CCommandBuffer::SCommand_RenderRoundedRectSdf *pCommand, SRenderCommandExecuteBuffer &ExecBuffer);

	[[nodiscard]] bool Cmd_RenderProceduralRing(const CCommandBuffer::SCommand_RenderProceduralRing *pCommand, SRenderCommandExecuteBuffer &ExecBuffer);
	[[nodiscard]] bool Cmd_RenderProceduralEntityBatch(const CCommandBuffer::SCommand_RenderProceduralEntityBatch *pCommand, SRenderCommandExecuteBuffer &ExecBuffer);

	[[nodiscard]] bool Cmd_ReadPixel(const CCommandBuffer::SCommand_TrySwapAndReadPixel *pCommand)
	{
		*pCommand->m_pColor = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
		if(!*pCommand->m_pSwapped)
		{
			if(!NextFrame(pCommand))
				return false;
			*pCommand->m_pSwapped = true;
			return true;
		}

		// 同一帧已截图并呈现。只能读取截图副本，不能再次访问已交还的交换链图像。
		if(m_RenderingPaused)
			return true;
		uint32_t Width, Height;
		CImageInfo::EImageFormat Format;
		std::vector<uint8_t> vPixel;
		if(GetPresentedImageDataImpl(Width, Height, Format, vPixel, false, pCommand->m_Position))
			*pCommand->m_pColor = ColorRGBA(vPixel[0] / 255.0f, vPixel[1] / 255.0f, vPixel[2] / 255.0f, 1.0f);
		return true;
	}

	[[nodiscard]] bool Cmd_Screenshot(const CCommandBuffer::SCommand_TrySwapAndScreenshot *pCommand)
	{
		pCommand->m_pImage->Free();
		// 暂停时本帧只提交上传，不能把录像仍可读取的上一帧副本作为新截图。
		// 下一帧重试获取交换链图像的路径会在 NextFrame 内解除暂停。
		const bool Paused = m_RenderingPaused;
		if(!*pCommand->m_pSwapped && !NextFrame(nullptr, {}, true))
			return false;
		*pCommand->m_pSwapped = true;
		if(Paused)
			return true;

		uint32_t Width = 0;
		uint32_t Height = 0;
		CImageInfo::EImageFormat Format = CImageInfo::FORMAT_UNDEFINED;
		if(GetPresentedImageDataImpl(Width, Height, Format, m_vScreenshotHelper, false, {}) && Format == CImageInfo::FORMAT_RGBA)
		{
			screenshot_image::CaptureRgba(*pCommand->m_pImage, Width, Height, screenshot_image::ERowOrder::TOP_DOWN,
				[&](uint8_t *pData, size_t DataBytes) {
					if(m_vScreenshotHelper.size() < DataBytes)
						return false;
					mem_copy(pData, m_vScreenshotHelper.data(), DataBytes);
					return true;
				});
		}

		return true;
	}

	void Cmd_RenderTex3D_FillExecuteBuffer(SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand_RenderTex3D *pCommand)
	{
		bool IsTextured = GetIsTextured(pCommand->m_State);
		if(IsTextured)
		{
			ExecBuffer.m_TextureDescriptor = m_vTextures[pCommand->m_State.m_Texture].m_VKStandard3DTexturedDescrSet.m_Descriptor;
		}

		ExecBuffer.m_IndexBuffer = m_IndexBuffer;

		ExecBuffer.m_EstimatedRenderCallCount = 1;

		ExecBufferFillDynamicStates(pCommand->m_State, ExecBuffer);
	}

	[[nodiscard]] bool Cmd_RenderTex3D(const CCommandBuffer::SCommand_RenderTex3D *pCommand, SRenderCommandExecuteBuffer &ExecBuffer)
	{
		return RenderStandard<CCommandBuffer::SVertexTex3DStream, true>(ExecBuffer, pCommand->m_State, pCommand->m_PrimType, pCommand->m_pVertices, pCommand->m_PrimCount);
	}

	[[nodiscard]] bool Cmd_Update_Viewport(const CCommandBuffer::SCommand_Update_Viewport *pCommand)
	{
		if(pCommand->m_ByResize)
		{
			if(IsVerbose())
			{
				dbg_msg("vulkan", "got resize event.");
			}
			// 尺寸没变就不要整链重建：启动时窗口尺寸会被重复下发一次，
			// 每次白白丢掉 30ms 左右的交换链重建。
			const uint32_t NewWidth = (uint32_t)pCommand->m_Width;
			const uint32_t NewHeight = (uint32_t)pCommand->m_Height;
			if(m_CanvasWidth != NewWidth || m_CanvasHeight != NewHeight)
			{
				m_CanvasWidth = NewWidth;
				m_CanvasHeight = NewHeight;
#ifndef CONF_PLATFORM_MACOS
				m_RecreateSwapChain = true;
#endif
			}
		}
		else
		{
			auto Viewport = m_VKSwapImgAndViewportExtent.GetPresentedImageViewport();
			if(pCommand->m_X != 0 || pCommand->m_Y != 0 || (uint32_t)pCommand->m_Width != Viewport.width || (uint32_t)pCommand->m_Height != Viewport.height)
			{
				if(!m_ForceSingleThreadedRender)
					FinishRenderThreads();
				m_ForceSingleThreadedRender = true;
				m_HasDynamicViewport = true;

				// viewport 与 Vulkan 都以 drawable 左上角为原点。
				const int32_t ViewportWidth = std::max<int32_t>(1, pCommand->m_Width);
				const int32_t ViewportHeight = std::max<int32_t>(1, pCommand->m_Height);
				m_DynamicViewportOffset = {(int32_t)pCommand->m_X, (int32_t)pCommand->m_Y};
				m_DynamicViewportSize = {(uint32_t)ViewportWidth, (uint32_t)ViewportHeight};
			}
			else
			{
				m_HasDynamicViewport = false;
			}
		}

		return true;
	}

	[[nodiscard]] bool Cmd_VSync(const CCommandBuffer::SCommand_VSync *pCommand)
	{
		if(IsVerbose())
		{
			dbg_msg("vulkan", "queueing swap chain recreation because vsync was changed");
		}
		m_RecreateSwapChain = true;
		*pCommand->m_pRetOk = true;

		return true;
	}

	[[nodiscard]] bool Cmd_MultiSampling(const CCommandBuffer::SCommand_MultiSampling *pCommand)
	{
		if(IsVerbose())
		{
			dbg_msg("vulkan", "queueing swap chain recreation because multi sampling was changed");
		}
		const auto Selected = vulkan_swapchain::SelectSampleCount(m_MaxMultiSample, pCommand->m_RequestedMultiSamplingCount);
		const uint32_t MSCount = Selected == VK_SAMPLE_COUNT_1_BIT ? 0 : static_cast<uint32_t>(Selected);
		// 采样数没变就跳过重建，避免重复应用同一档 FSAA 时多建一次交换链。
		if(MSCount != m_MultiSamplingCount || m_NextMultiSamplingCount != std::numeric_limits<uint32_t>::max())
		{
			m_RecreateSwapChain = true;
			m_NextMultiSamplingCount = MSCount;
		}

		*pCommand->m_pRetMultiSamplingCount = MSCount;
		*pCommand->m_pRetOk = true;

		return true;
	}

	[[nodiscard]] bool Cmd_Swap(const CCommandBuffer::SCommand_Swap *pCommand)
	{
		m_ProfileClientFrame = pCommand->m_ClientFrame;
		m_pProbe = pCommand->m_pProbe;
		const bool Result = NextFrame(nullptr, pCommand->m_PixelSample);
		m_pProbe = nullptr;
		if(Result)
			UpdateDeviceMemoryBudget();
		m_ProfileClientFrame = 0;
		return Result;
	}

	[[nodiscard]] bool Cmd_CreateBufferObject(const CCommandBuffer::SCommand_CreateBufferObject *pCommand)
	{
		void *pUploadData = pCommand->m_pUploadData;
		auto pOwnedUpload = TakeGraphicsUpload(pCommand->m_pUploadData, pCommand->m_DeletePointer);
		bool IsOneFrameBuffer = (pCommand->m_Flags & IGraphics::EBufferObjectCreateFlags::BUFFER_OBJECT_CREATE_FLAGS_ONE_TIME_USE_BIT) != 0;
		if(!CreateBufferObject((size_t)pCommand->m_BufferIndex, pUploadData, (VkDeviceSize)pCommand->m_DataSize, IsOneFrameBuffer))
			return false;
		return true;
	}

	[[nodiscard]] bool Cmd_UpdateBufferObject(const CCommandBuffer::SCommand_UpdateBufferObject *pCommand)
	{
		size_t BufferIndex = (size_t)pCommand->m_BufferIndex;
		VkDeviceSize Offset = (VkDeviceSize)((intptr_t)pCommand->m_pOffset);
		void *pUploadData = pCommand->m_pUploadData;
		auto pOwnedUpload = TakeGraphicsUpload(pCommand->m_pUploadData, pCommand->m_DeletePointer);
		VkDeviceSize DataSize = (VkDeviceSize)pCommand->m_DataSize;

		const auto &MemBlock = m_vBufferObjects[BufferIndex].m_BufferObject.m_Mem;
		return QueueBufferUpload(MemBlock.m_Buffer, Offset + MemBlock.m_HeapData.m_OffsetToAlign, pUploadData, DataSize, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT, true);
	}

	[[nodiscard]] bool Cmd_RecreateBufferObject(const CCommandBuffer::SCommand_RecreateBufferObject *pCommand)
	{
		void *pUploadData = pCommand->m_pUploadData;
		auto pOwnedUpload = TakeGraphicsUpload(pCommand->m_pUploadData, pCommand->m_DeletePointer);
		DeleteBufferObject((size_t)pCommand->m_BufferIndex);
		bool IsOneFrameBuffer = (pCommand->m_Flags & IGraphics::EBufferObjectCreateFlags::BUFFER_OBJECT_CREATE_FLAGS_ONE_TIME_USE_BIT) != 0;
		return CreateBufferObject((size_t)pCommand->m_BufferIndex, pUploadData, (VkDeviceSize)pCommand->m_DataSize, IsOneFrameBuffer);
	}

	[[nodiscard]] bool Cmd_CopyBufferObject(const CCommandBuffer::SCommand_CopyBufferObject *pCommand)
	{
		size_t ReadBufferIndex = (size_t)pCommand->m_ReadBufferIndex;
		size_t WriteBufferIndex = (size_t)pCommand->m_WriteBufferIndex;
		auto &ReadMemBlock = m_vBufferObjects[ReadBufferIndex].m_BufferObject.m_Mem;
		auto &WriteMemBlock = m_vBufferObjects[WriteBufferIndex].m_BufferObject.m_Mem;
		VkBuffer ReadBuffer = ReadMemBlock.m_Buffer;
		VkBuffer WriteBuffer = WriteMemBlock.m_Buffer;

		VkDeviceSize DataSize = (VkDeviceSize)pCommand->m_CopySize;
		VkDeviceSize ReadOffset = (VkDeviceSize)pCommand->m_ReadOffset + ReadMemBlock.m_HeapData.m_OffsetToAlign;
		VkDeviceSize WriteOffset = (VkDeviceSize)pCommand->m_WriteOffset + WriteMemBlock.m_HeapData.m_OffsetToAlign;

		if(!DataSize)
			return true;
		VkCommandBuffer *pCommands;
		if(!GetMemoryCommandBuffer(pCommands))
			return false;
		// 源可能来自刚排入本帧的写入。设备间复制要同步传输读和写，不能只同步顶点读取。
		FlushBufferUploads();
		const VkBufferMemoryBarrier aBefore[] = {
			vulkan_memory::TransferBarrier(ReadBuffer, ReadOffset, DataSize, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT),
			vulkan_memory::TransferBarrier(WriteBuffer, WriteOffset, DataSize,
				VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT)};
		RecordBarrier(0, std::size(aBefore), 0);
		vkCmdPipelineBarrier(*pCommands, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
			0, 0, nullptr, std::size(aBefore), aBefore, 0, nullptr);
		const VkBufferCopy Copy{ReadOffset, WriteOffset, DataSize};
		vkCmdCopyBuffer(*pCommands, ReadBuffer, WriteBuffer, 1, &Copy);
		BufferBarrier(*pCommands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
			vulkan_memory::TransferBarrier(WriteBuffer, WriteOffset, DataSize, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT));

		return true;
	}

	[[nodiscard]] bool Cmd_DeleteBufferObject(const CCommandBuffer::SCommand_DeleteBufferObject *pCommand)
	{
		size_t BufferIndex = (size_t)pCommand->m_BufferIndex;
		DeleteBufferObject(BufferIndex);

		return true;
	}

	[[nodiscard]] bool Cmd_CreateBufferContainer(const CCommandBuffer::SCommand_CreateBufferContainer *pCommand)
	{
		size_t ContainerIndex = (size_t)pCommand->m_BufferContainerIndex;
		while(ContainerIndex >= m_vBufferContainers.size())
			m_vBufferContainers.resize((m_vBufferContainers.size() * 2) + 1);

		m_vBufferContainers[ContainerIndex].m_BufferObjectIndex = pCommand->m_VertBufferBindingIndex;

		return true;
	}

	[[nodiscard]] bool Cmd_UpdateBufferContainer(const CCommandBuffer::SCommand_UpdateBufferContainer *pCommand)
	{
		size_t ContainerIndex = (size_t)pCommand->m_BufferContainerIndex;
		m_vBufferContainers[ContainerIndex].m_BufferObjectIndex = pCommand->m_VertBufferBindingIndex;

		return true;
	}

	[[nodiscard]] bool Cmd_DeleteBufferContainer(const CCommandBuffer::SCommand_DeleteBufferContainer *pCommand)
	{
		size_t ContainerIndex = (size_t)pCommand->m_BufferContainerIndex;
		bool DeleteAllBO = pCommand->m_DestroyAllBO;
		if(DeleteAllBO)
		{
			size_t BufferIndex = (size_t)m_vBufferContainers[ContainerIndex].m_BufferObjectIndex;
			DeleteBufferObject(BufferIndex);
		}

		return true;
	}

	[[nodiscard]] bool Cmd_IndicesRequiredNumNotify(const CCommandBuffer::SCommand_IndicesRequiredNumNotify *pCommand)
	{
		const size_t Count = pCommand->m_RequiredIndicesNum;
		if(Count <= m_RenderIndexCount)
			return true;
		if(!GraphicsQuadIndexRangeValid(Count))
		{
			SetError(GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Invalid Vulkan quad index count.");
			return false;
		}
		const auto Populate = [Count](void *pDestination) {
			return FillGraphicsQuadIndices({static_cast<uint32_t *>(pDestination), Count});
		};
		if(!CreateIndexBuffer(Count * sizeof(uint32_t), m_RenderIndexBuffer, m_RenderIndexBufferMemory, Populate))
			return false;
		m_RenderIndexCount = Count;
		return true;
	}

	void Cmd_RenderTileLayer_FillExecuteBuffer(SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand_RenderTileLayer *pCommand)
	{
		RenderTileLayer_FillExecuteBuffer(ExecBuffer, pCommand->m_IndicesDrawNum, pCommand->m_State, pCommand->m_BufferContainerIndex);
	}

	[[nodiscard]] bool Cmd_RenderTileLayer(const CCommandBuffer::SCommand_RenderTileLayer *pCommand, SRenderCommandExecuteBuffer &ExecBuffer)
	{
		vec2 Scale{};
		vec2 Off{};
		return RenderTileLayer(ExecBuffer, pCommand->m_State, false, pCommand->m_Color, Scale, Off, (size_t)pCommand->m_IndicesDrawNum, pCommand->m_pIndicesOffsets, pCommand->m_pDrawCount);
	}

	void Cmd_RenderBorderTile_FillExecuteBuffer(SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand_RenderBorderTile *pCommand)
	{
		RenderTileLayer_FillExecuteBuffer(ExecBuffer, 1, pCommand->m_State, pCommand->m_BufferContainerIndex);
	}

	[[nodiscard]] bool Cmd_RenderBorderTile(const CCommandBuffer::SCommand_RenderBorderTile *pCommand, SRenderCommandExecuteBuffer &ExecBuffer)
	{
		vec2 Scale = pCommand->m_Scale;
		vec2 Off = pCommand->m_Offset;
		unsigned int DrawNum = pCommand->m_DrawNum * 6;
		return RenderTileLayer(ExecBuffer, pCommand->m_State, true, pCommand->m_Color, Scale, Off, 1, &pCommand->m_pIndicesOffset, &DrawNum);
	}

	void Cmd_RenderQuadLayer_FillExecuteBuffer(SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand_RenderQuadLayer *pCommand)
	{
		size_t BufferContainerIndex = (size_t)pCommand->m_BufferContainerIndex;
		size_t BufferObjectIndex = (size_t)m_vBufferContainers[BufferContainerIndex].m_BufferObjectIndex;
		const auto &BufferObject = m_vBufferObjects[BufferObjectIndex];

		ExecBuffer.m_Buffer = BufferObject.m_CurBuffer;
		ExecBuffer.m_BufferOff = BufferObject.m_CurBufferOffset;

		bool IsTextured = GetIsTextured(pCommand->m_State);
		if(IsTextured)
		{
			size_t AddressModeIndex = GetAddressModeIndex(pCommand->m_State);
			ExecBuffer.m_TextureDescriptor = m_vTextures[pCommand->m_State.m_Texture].m_aVKStandardTexturedDescrSets[AddressModeIndex].m_Descriptor;
		}

		ExecBuffer.m_IndexBuffer = RenderIndexBuffer();

		ExecBuffer.m_EstimatedRenderCallCount = pCommand->m_Cmd == CCommandBuffer::CMD_RENDER_QUAD_LAYER_GROUPED ? 1 : ((pCommand->m_QuadNum - 1) / gs_GraphicsMaxQuadsRenderCount) + 1;

		ExecBufferFillDynamicStates(pCommand->m_State, ExecBuffer);
	}

	[[nodiscard]] bool Cmd_RenderQuadLayer(const CCommandBuffer::SCommand_RenderQuadLayer *pCommand, SRenderCommandExecuteBuffer &ExecBuffer)
	{
		std::array<float, (size_t)4 * 2> m;
		GetStateMatrix(pCommand->m_State, m);

		const bool CanBeGrouped = pCommand->m_Cmd == CCommandBuffer::CMD_RENDER_QUAD_LAYER_GROUPED || pCommand->m_QuadNum == 1;

		bool IsTextured;
		size_t BlendModeIndex;
		size_t DynamicIndex;
		size_t AddressModeIndex;
		GetStateIndices(ExecBuffer, pCommand->m_State, IsTextured, BlendModeIndex, DynamicIndex, AddressModeIndex);
		auto &PipeLayout = GetPipeLayout(CanBeGrouped ? m_QuadGroupedPipeline : m_QuadPipeline, IsTextured, BlendModeIndex, DynamicIndex);
		auto &PipeLine = GetPipeline(CanBeGrouped ? m_QuadGroupedPipeline : m_QuadPipeline, IsTextured, BlendModeIndex, DynamicIndex);

		VkCommandBuffer *pCommandBuffer;
		if(!GetGraphicCommandBuffer(pCommandBuffer, ExecBuffer.m_ThreadIndex))
			return false;
		auto &CommandBuffer = *pCommandBuffer;

		BindPipeline(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer, PipeLine);

		BindVertexBuffer(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer.m_Buffer, (VkDeviceSize)ExecBuffer.m_BufferOff);

		BindIndexBuffer(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer.m_IndexBuffer, 0, VK_INDEX_TYPE_UINT32);

		if(IsTextured && CanBeGrouped)
			BindDescriptors(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, {ExecBuffer.m_TextureDescriptor});

		uint32_t DrawCount = (uint32_t)pCommand->m_QuadNum;

		if(CanBeGrouped)
		{
			SUniformQuadGroupedGPos PushConstantVertex;
			mem_copy(&PushConstantVertex.m_BOPush, &pCommand->m_pQuadInfo[0], sizeof(PushConstantVertex.m_BOPush));

			mem_copy(PushConstantVertex.m_aPos, m.data(), sizeof(PushConstantVertex.m_aPos));
			PushConstantVertex.m_Dither = pCommand->m_DitherBand ? 1.0f : 0.0f;
			PushDrawConstants(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, PushConstantVertex);

			VkDeviceSize IndexOffset = (VkDeviceSize)((ptrdiff_t)(pCommand->m_QuadOffset) * 6);
			DrawIndexed(ExecBuffer.m_ThreadIndex, CommandBuffer, static_cast<uint32_t>(DrawCount * 6), 1, IndexOffset, 0, 0);
		}
		else
		{
			SUniformQuadGPos PushConstantVertex{};
			mem_copy(PushConstantVertex.m_aPos, m.data(), sizeof(PushConstantVertex.m_aPos));
			PushConstantVertex.m_QuadOffset = pCommand->m_QuadOffset;
			PushConstantVertex.m_Dither = pCommand->m_DitherBand ? 1.0f : 0.0f;

			PushDrawConstants(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, PushConstantVertex);

			size_t RenderOffset = 0;
			while(DrawCount > 0)
			{
				uint32_t RealDrawCount = (DrawCount > gs_GraphicsMaxQuadsRenderCount ? gs_GraphicsMaxQuadsRenderCount : DrawCount);
				VkDeviceSize IndexOffset = (VkDeviceSize)((ptrdiff_t)(pCommand->m_QuadOffset + RenderOffset) * 6);

				// create uniform buffer
				SDescriptorBinding UniDescrSet;
				if(!GetUniformBufferObject(ExecBuffer.m_ThreadIndex, true, UniDescrSet, (const float *)(pCommand->m_pQuadInfo + RenderOffset), RealDrawCount * sizeof(SQuadRenderInfo)))
					return false;

				if(IsTextured)
					BindTextureAndUniform(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, ExecBuffer.m_TextureDescriptor, UniDescrSet);
				else
					BindDescriptors(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, UniDescrSet);
				if(RenderOffset > 0)
				{
					int32_t QuadOffset = pCommand->m_QuadOffset + RenderOffset;
					PushDrawConstants<offsetof(SUniformQuadGPos, m_QuadOffset)>(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, QuadOffset);
				}

				DrawIndexed(ExecBuffer.m_ThreadIndex, CommandBuffer, static_cast<uint32_t>(RealDrawCount * 6), 1, IndexOffset, 0, 0);
				RenderOffset += RealDrawCount;
				DrawCount -= RealDrawCount;
			}
		}

		return true;
	}

	void Cmd_RenderText_FillExecuteBuffer(SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand_RenderText *pCommand)
	{
		// Command preparation always runs on the main thread. Do not write a helper
		// thread's profile state here while it can record the previous command batch.
		auto &Stats = m_FrameProfileStats;
		const bool RecordProfile = m_FrameProfilingActive;
		if(RecordProfile)
			Stats.m_TextRenderPrepares++;
		ExecBuffer.m_SkipRender = false;
		ExecBuffer.m_EstimatedRenderCallCount = 0;

		if(pCommand->m_DrawNum <= 0)
		{
			if(RecordProfile)
				Stats.m_TextRenderZeroDraw++;
			ExecBuffer.m_SkipRender = true;
			return;
		}
		if(RenderIndexBuffer() == VK_NULL_HANDLE)
		{
			if(RecordProfile)
				Stats.m_TextRenderMissingBuffer++;
			ExecBuffer.m_SkipRender = true;
			return;
		}
		if(!pCommand->m_pGlyphs)
		{
			if(pCommand->m_BufferContainerIndex < 0 || (size_t)pCommand->m_BufferContainerIndex >= m_vBufferContainers.size())
			{
				if(RecordProfile)
					Stats.m_TextRenderInvalidContainer++;
				ExecBuffer.m_SkipRender = true;
				return;
			}

			const size_t BufferContainerIndex = (size_t)pCommand->m_BufferContainerIndex;
			const int BufferObjectIndex = m_vBufferContainers[BufferContainerIndex].m_BufferObjectIndex;
			if(BufferObjectIndex < 0 || (size_t)BufferObjectIndex >= m_vBufferObjects.size())
			{
				if(RecordProfile)
					Stats.m_TextRenderInvalidBufferObject++;
				ExecBuffer.m_SkipRender = true;
				return;
			}

			const auto &BufferObject = m_vBufferObjects[BufferObjectIndex];
			if(BufferObject.m_CurBuffer == VK_NULL_HANDLE)
			{
				if(RecordProfile)
					Stats.m_TextRenderMissingBuffer++;
				ExecBuffer.m_SkipRender = true;
				return;
			}
			ExecBuffer.m_Buffer = BufferObject.m_CurBuffer;
			ExecBuffer.m_BufferOff = BufferObject.m_CurBufferOffset;
		}
		if(pCommand->m_TextTextureIndex < 0 || (size_t)pCommand->m_TextTextureIndex >= m_vTextures.size())
		{
			if(RecordProfile)
				Stats.m_TextRenderInvalidTexture++;
			ExecBuffer.m_SkipRender = true;
			return;
		}
		if(m_vTextures[pCommand->m_TextTextureIndex].m_VKTextDescrSet.m_Descriptor == VK_NULL_HANDLE)
		{
			if(RecordProfile)
				Stats.m_TextRenderMissingDescriptor++;
			ExecBuffer.m_SkipRender = true;
			return;
		}

		ExecBuffer.m_TextureDescriptor = m_vTextures[pCommand->m_TextTextureIndex].m_VKTextDescrSet.m_Descriptor;

		ExecBuffer.m_IndexBuffer = RenderIndexBuffer();

		ExecBuffer.m_EstimatedRenderCallCount = 1;

		ExecBufferFillDynamicStates(pCommand->m_State, ExecBuffer);
	}

	[[nodiscard]] bool Cmd_RenderText(const CCommandBuffer::SCommand_RenderText *pCommand, SRenderCommandExecuteBuffer &ExecBuffer)
	{
		if(ExecBuffer.m_SkipRender)
			return true;
		std::array<float, (size_t)4 * 2> m;
		GetStateMatrix(pCommand->m_State, m);

		bool IsTextured;
		size_t BlendModeIndex;
		size_t DynamicIndex;
		size_t AddressModeIndex;
		GetStateIndices(ExecBuffer, pCommand->m_State, IsTextured, BlendModeIndex, DynamicIndex, AddressModeIndex);
		IsTextured = true; // text is always textured
		auto &Container = pCommand->m_pGlyphs ? m_TextStreamPipeline : (pCommand->m_OutlineCount ? m_TextOutlinePipeline : m_TextPipeline);
		auto &PipeLayout = GetPipeLayout(Container, IsTextured, BlendModeIndex, DynamicIndex);
		auto &PipeLine = GetPipeline(Container, IsTextured, BlendModeIndex, DynamicIndex);

		VkCommandBuffer *pCommandBuffer;
		if(!GetGraphicCommandBuffer(pCommandBuffer, ExecBuffer.m_ThreadIndex))
			return false;
		auto &CommandBuffer = *pCommandBuffer;

		BindPipeline(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer, PipeLine);

		if(!pCommand->m_pGlyphs)
			BindVertexBuffer(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer.m_Buffer, (VkDeviceSize)ExecBuffer.m_BufferOff);

		BindIndexBuffer(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer.m_IndexBuffer, 0, VK_INDEX_TYPE_UINT32);

		if(pCommand->m_OutlineCount)
		{
			using SText = CCommandBuffer::SCommand_RenderText;
			static_assert(sizeof(SText::SOutline) == 32 && offsetof(SText::SOutline, m_Color) == 16);
			static_assert(SText::MAX_OUTLINES * sizeof(SText::SOutline) <= 512 * sizeof(IGraphics::SRenderSpriteInfo));
			SDescriptorBinding Uniform;
			if(!GetUniformBufferObject(ExecBuffer.m_ThreadIndex, false, Uniform, pCommand->m_pOutlines, pCommand->m_OutlineCount * sizeof(SText::SOutline)))
				return false;
			BindTextureAndUniform(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, ExecBuffer.m_TextureDescriptor, Uniform);
			const float TextureSize = static_cast<float>(pCommand->m_TextureSize);
			PushDrawConstants(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_VERTEX_BIT, TextureSize);
			DrawIndexed(ExecBuffer.m_ThreadIndex, CommandBuffer, static_cast<uint32_t>(pCommand->m_DrawNum), pCommand->m_OutlineCount, 0, 0, 0);
			return true;
		}

		if(pCommand->m_pGlyphs)
		{
			using SText = CCommandBuffer::SCommand_RenderText;
			static_assert(sizeof(SText::SGlyph) == 48 && SText::MAX_GLYPHS * sizeof(SText::SGlyph) <= UNIFORM_RANGE);
			SDescriptorBinding Uniform;
			if(!GetUniformBufferObject(ExecBuffer.m_ThreadIndex, false, Uniform, pCommand->m_pGlyphs, (pCommand->m_DrawNum / 6) * sizeof(SText::SGlyph)))
				return false;
			BindTextureAndUniform(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, ExecBuffer.m_TextureDescriptor, Uniform);
		}
		else
			BindDescriptors(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, {ExecBuffer.m_TextureDescriptor});
		SUniformGTextPos PosTexSizeConstant;
		mem_copy(PosTexSizeConstant.m_aPos, m.data(), m.size() * sizeof(float));
		PosTexSizeConstant.m_TextureSize = pCommand->m_TextureSize;

		PushDrawConstants(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_VERTEX_BIT, PosTexSizeConstant);

		SUniformTextFragment FragmentConstants;

		FragmentConstants.m_Constants.m_TextColor = pCommand->m_TextColor;
		FragmentConstants.m_Constants.m_TextOutlineColor = pCommand->m_TextOutlineColor;
		PushDrawConstants<sizeof(SUniformGTextPos) + sizeof(SUniformTextGFragmentOffset)>(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_FRAGMENT_BIT, FragmentConstants);

		DrawIndexed(ExecBuffer.m_ThreadIndex, CommandBuffer, static_cast<uint32_t>(pCommand->m_DrawNum), 1, 0, 0, 0);

		return true;
	}

	void BufferContainer_FillExecuteBuffer(SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SState &State, size_t BufferContainerIndex, size_t DrawCalls)
	{
		size_t BufferObjectIndex = (size_t)m_vBufferContainers[BufferContainerIndex].m_BufferObjectIndex;
		const auto &BufferObject = m_vBufferObjects[BufferObjectIndex];

		ExecBuffer.m_Buffer = BufferObject.m_CurBuffer;
		ExecBuffer.m_BufferOff = BufferObject.m_CurBufferOffset;

		bool IsTextured = GetIsTextured(State);
		if(IsTextured)
		{
			size_t AddressModeIndex = GetAddressModeIndex(State);
			ExecBuffer.m_TextureDescriptor = m_vTextures[State.m_Texture].m_aVKStandardTexturedDescrSets[AddressModeIndex].m_Descriptor;
		}

		ExecBuffer.m_IndexBuffer = RenderIndexBuffer();

		ExecBuffer.m_EstimatedRenderCallCount = DrawCalls;

		ExecBufferFillDynamicStates(State, ExecBuffer);
	}

	void Cmd_RenderQuadContainer_FillExecuteBuffer(SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand_RenderQuadContainer *pCommand)
	{
		BufferContainer_FillExecuteBuffer(ExecBuffer, pCommand->m_State, (size_t)pCommand->m_BufferContainerIndex, 1);
	}

	[[nodiscard]] bool Cmd_RenderQuadContainer(const CCommandBuffer::SCommand_RenderQuadContainer *pCommand, SRenderCommandExecuteBuffer &ExecBuffer)
	{
		std::array<float, (size_t)4 * 2> m;
		GetStateMatrix(pCommand->m_State, m);

		bool IsTextured;
		size_t BlendModeIndex;
		size_t DynamicIndex;
		size_t AddressModeIndex;
		GetStateIndices(ExecBuffer, pCommand->m_State, IsTextured, BlendModeIndex, DynamicIndex, AddressModeIndex);
		auto &PipeLayout = GetStandardPipeLayout(false, IsTextured, BlendModeIndex, DynamicIndex);
		auto &PipeLine = GetStandardPipe(false, IsTextured, BlendModeIndex, DynamicIndex);

		VkCommandBuffer *pCommandBuffer;
		if(!GetGraphicCommandBuffer(pCommandBuffer, ExecBuffer.m_ThreadIndex))
			return false;
		auto &CommandBuffer = *pCommandBuffer;

		BindPipeline(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer, PipeLine);

		BindVertexBuffer(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer.m_Buffer, (VkDeviceSize)ExecBuffer.m_BufferOff);

		BindIndexBuffer(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer.m_IndexBuffer, 0, VK_INDEX_TYPE_UINT32);

		if(IsTextured)
		{
			BindDescriptors(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, {ExecBuffer.m_TextureDescriptor});
		}

		PushGPosConstants(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, m.data(), 0.0f);

		DrawIndexed(ExecBuffer.m_ThreadIndex, CommandBuffer, static_cast<uint32_t>(pCommand->m_DrawNum), 1, GraphicsQuadFirstIndex(pCommand->m_pOffset), 0, 0);

		return true;
	}

	void Cmd_RenderQuadContainerEx_FillExecuteBuffer(SRenderCommandExecuteBuffer &ExecBuffer, const TSpriteCommand *pCommand)
	{
		const auto *pBatch = pCommand->m_pBatch;
		if(!pBatch)
		{
			BufferContainer_FillExecuteBuffer(ExecBuffer, pCommand->m_State, (size_t)pCommand->m_BufferContainerIndex, 1);
			return;
		}

		// 只在分派线程访问纹理表，录制线程使用本段已解析的句柄，避免纹理表扩容竞争。
		ExecBuffer.m_IndexBuffer = pBatch->m_GridDivisions ? m_IndexBuffer : RenderIndexBuffer();
		ExecBuffer.m_EstimatedRenderCallCount = 1;
		if(m_RenderingPaused)
			return;
		ExecBufferFillDynamicStates(pCommand->m_State, ExecBuffer);
		const size_t Mode = GetAddressModeIndex(pCommand->m_State);
		if(!pBatch->m_NumTextures || pBatch->m_NumTextures > m_SpriteTextureSlots)
			return;
		auto *pSets = &m_MainSpriteSets;
		if(ExecBuffer.m_ThreadIndex)
		{
			auto &vSets = m_vWorkerBatches[ExecBuffer.m_ThreadIndex - 1].m_vSpriteSets;
			ExecBuffer.m_SpriteSetIndex = static_cast<uint32_t>(vSets.size());
			pSets = &vSets.emplace_back();
		}
		for(unsigned i = 0; i < pBatch->m_NumTextures; ++i)
			(*pSets)[1 + i] = m_vTextures[pBatch->m_aTextures[i]].m_aVKStandardTexturedDescrSets[Mode].m_Descriptor;
		// 着色器静态引用的槽位都必须绑定有效描述符。
		for(unsigned i = pBatch->m_NumTextures; i < m_SpriteTextureSlots; ++i)
			(*pSets)[1 + i] = (*pSets)[1];
	}

	[[nodiscard]] bool RenderSpriteLayers(const TSpriteCommand &Command, const SRenderCommandExecuteBuffer &ExecBuffer)
	{
		const auto &Batch = *Command.m_pBatch;
		const size_t Thread = ExecBuffer.m_ThreadIndex;
		static_assert(TSpriteCommand::MAX_LAYERS * 4 * sizeof(vec4) <= UNIFORM_RANGE && TSpriteCommand::SBatch::SLOT_BITS == 4);
		static_assert(sizeof(vec4) == 16 && MATERIAL_GRID_VECTORS * sizeof(vec4) <= UNIFORM_RANGE);
		constexpr unsigned MaxDivisions = IGraphics::SMaterialGrid::MAX_DIVISIONS;
		static_assert(4 * MaxDivisions * MaxDivisions <= CCommandBuffer::MAX_VERTICES);
		const unsigned N = Batch.m_GridDivisions;
		if(!Batch.m_NumTextures || Batch.m_NumTextures > m_SpriteTextureSlots)
			return true;
		SDescriptorBinding Uniform;
		if(N)
		{
			if(!m_MaterialGridEnabled || !Batch.ValidGrid(MATERIAL_GRID_VECTORS))
				return true;
			const unsigned Vectors = Batch.GridVectorCount();
			if(!GetUniformBufferObject(Thread, false, Uniform, Batch.m_pGridData, Vectors * sizeof(vec4)))
				return false;
		}
		else if(!GetUniformBufferObject(Thread, false, Uniform, Batch.m_pLayers, Batch.LayerBytes()))
			return false;

		bool Textured;
		size_t Blend, Dynamic, Address;
		GetStateIndices(ExecBuffer, Command.m_State, Textured, Blend, Dynamic, Address);
		auto &Container = N ? m_MaterialGridPipeline : m_SpriteLayersPipeline;
		auto &Layout = GetPipeLayout(Container, Textured, Blend, Dynamic);
		auto &Pipeline = GetPipeline(Container, Textured, Blend, Dynamic);
		VkCommandBuffer *pBuffer;
		if(!GetGraphicCommandBuffer(pBuffer, Thread))
			return false;
		BindPipeline(Thread, *pBuffer, ExecBuffer, Pipeline);
		BindIndexBuffer(Thread, *pBuffer, ExecBuffer.m_IndexBuffer, N ? offsetof(SInitialIndices, m_Material) : 0,
			N ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
		auto &Sets = Thread ? m_vWorkerBatches[Thread - 1].m_vSpriteSets[ExecBuffer.m_SpriteSetIndex] : m_MainSpriteSets;
		Sets[0] = Uniform.m_Descriptor;
		BindSetRange(Thread, *pBuffer, Layout, Sets.data(), m_SpriteTextureSlots + 1, 0, Uniform.m_Offset);
		DrawIndexed(Thread, *pBuffer, N ? SMaterialIndices::Count(N) : 6, Batch.GridInstanceCount(), N ? SMaterialIndices::First(N) : 0, 0, 0);
		return true;
	}

	[[nodiscard]] bool Cmd_RenderQuadContainerEx(const TSpriteCommand *pCommand, SRenderCommandExecuteBuffer &ExecBuffer)
	{
		if(pCommand->m_pBatch)
			return RenderSpriteLayers(*pCommand, ExecBuffer);
		std::array<float, (size_t)4 * 2> m;
		GetStateMatrix(pCommand->m_State, m);

		bool IsRotationless = !(pCommand->m_Rotation != 0);
		bool IsTextured;
		size_t BlendModeIndex;
		size_t DynamicIndex;
		size_t AddressModeIndex;
		GetStateIndices(ExecBuffer, pCommand->m_State, IsTextured, BlendModeIndex, DynamicIndex, AddressModeIndex);
		auto &PipeLayout = GetPipeLayout(IsRotationless ? m_PrimExRotationlessPipeline : m_PrimExPipeline, IsTextured, BlendModeIndex, DynamicIndex);
		auto &PipeLine = GetPipeline(IsRotationless ? m_PrimExRotationlessPipeline : m_PrimExPipeline, IsTextured, BlendModeIndex, DynamicIndex);

		VkCommandBuffer *pCommandBuffer;
		if(!GetGraphicCommandBuffer(pCommandBuffer, ExecBuffer.m_ThreadIndex))
			return false;
		auto &CommandBuffer = *pCommandBuffer;

		BindPipeline(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer, PipeLine);

		BindVertexBuffer(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer.m_Buffer, (VkDeviceSize)ExecBuffer.m_BufferOff);

		BindIndexBuffer(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer.m_IndexBuffer, 0, VK_INDEX_TYPE_UINT32);

		if(IsTextured)
		{
			BindDescriptors(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, {ExecBuffer.m_TextureDescriptor});
		}

		SUniformPrimExGVertColor PushConstantColor;
		SUniformPrimExGPos PushConstantVertex;
		uint32_t VertexPushConstantSize = sizeof(PushConstantVertex);

		PushConstantColor = pCommand->m_VertexColor;
		mem_copy(PushConstantVertex.m_aPos, m.data(), sizeof(PushConstantVertex.m_aPos));

		if(!IsRotationless)
		{
			PushConstantVertex.m_Rotation = pCommand->m_Rotation;
			PushConstantVertex.m_Center = {pCommand->m_Center.x, pCommand->m_Center.y};
		}
		else
		{
			VertexPushConstantSize = sizeof(SUniformPrimExGPosRotationless);
		}

		PushDrawBytes(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, VertexPushConstantSize, &PushConstantVertex);
		PushDrawConstants<sizeof(SUniformPrimExGPos) + sizeof(SUniformPrimExGVertColorAlign)>(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_FRAGMENT_BIT, PushConstantColor);

		DrawIndexed(ExecBuffer.m_ThreadIndex, CommandBuffer, static_cast<uint32_t>(pCommand->m_DrawNum), 1, GraphicsQuadFirstIndex(pCommand->m_pOffset), 0, 0);

		return true;
	}

	void Cmd_RenderQuadContainerAsSpriteMultiple_FillExecuteBuffer(SRenderCommandExecuteBuffer &ExecBuffer, const CCommandBuffer::SCommand_RenderQuadContainerAsSpriteMultiple *pCommand)
	{
		BufferContainer_FillExecuteBuffer(ExecBuffer, pCommand->m_State, (size_t)pCommand->m_BufferContainerIndex, ((pCommand->m_DrawCount - 1) / gs_GraphicsMaxParticlesRenderCount) + 1);
	}

	[[nodiscard]] bool Cmd_RenderQuadContainerAsSpriteMultiple(const CCommandBuffer::SCommand_RenderQuadContainerAsSpriteMultiple *pCommand, SRenderCommandExecuteBuffer &ExecBuffer)
	{
		std::array<float, (size_t)4 * 2> m;
		GetStateMatrix(pCommand->m_State, m);

		const bool Colored = pCommand->m_pColoredSprites != nullptr;
		const bool CanBePushed = pCommand->m_DrawCount <= (Colored ? MAX_PUSHED_COLORED_SPRITES : 1u);

		bool IsTextured;
		size_t BlendModeIndex;
		size_t DynamicIndex;
		size_t AddressModeIndex;
		GetStateIndices(ExecBuffer, pCommand->m_State, IsTextured, BlendModeIndex, DynamicIndex, AddressModeIndex);
		auto &Container = Colored ?
			(CanBePushed ? m_SpriteMultiColoredPushPipeline : m_SpriteMultiColoredPipeline) :
			(CanBePushed ? m_SpriteMultiPushPipeline : m_SpriteMultiPipeline);
		auto &PipeLayout = GetPipeLayout(Container, IsTextured, BlendModeIndex, DynamicIndex);
		auto &PipeLine = GetPipeline(Container, IsTextured, BlendModeIndex, DynamicIndex);

		VkCommandBuffer *pCommandBuffer;
		if(!GetGraphicCommandBuffer(pCommandBuffer, ExecBuffer.m_ThreadIndex))
			return false;
		auto &CommandBuffer = *pCommandBuffer;

		BindPipeline(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer, PipeLine);

		BindVertexBuffer(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer.m_Buffer, (VkDeviceSize)ExecBuffer.m_BufferOff);

		BindIndexBuffer(ExecBuffer.m_ThreadIndex, CommandBuffer, ExecBuffer.m_IndexBuffer, 0, VK_INDEX_TYPE_UINT32);

		if(CanBePushed)
			BindDescriptors(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, {ExecBuffer.m_TextureDescriptor});

		if(Colored)
		{
			// 两粒只推常量，避免为短批次占用整片统一缓冲；较长批次复用原有流式分配和描述符。
			SUniformSpriteMultiGPos Position;
			mem_copy(Position.m_aPos, m.data(), sizeof(Position.m_aPos));
			Position.m_Center = pCommand->m_Center;
			PushDrawConstants(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_VERTEX_BIT, Position);
			const uint32_t Size = pCommand->m_DrawCount * static_cast<uint32_t>(sizeof(SColoredSprite));
			if(CanBePushed)
			{
				PushDrawBytes(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_VERTEX_BIT, sizeof(SUniformSpriteMultiPushGPosBase), Size, pCommand->m_pColoredSprites);
			}
			else
			{
				SDescriptorBinding Uniform;
				if(!GetUniformBufferObject(ExecBuffer.m_ThreadIndex, false, Uniform, pCommand->m_pColoredSprites, Size))
					return false;
				BindTextureAndUniform(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, ExecBuffer.m_TextureDescriptor, Uniform);
			}
			DrawIndexed(ExecBuffer.m_ThreadIndex, CommandBuffer, pCommand->m_DrawNum, pCommand->m_DrawCount, GraphicsQuadFirstIndex(pCommand->m_pOffset), 0, 0);
			return true;
		}

		if(CanBePushed)
		{
			SUniformSpriteMultiPushGVertColor PushConstantColor;
			SUniformSpriteMultiPushGPos PushConstantVertex{};

			PushConstantColor = pCommand->m_VertexColor;

			mem_copy(PushConstantVertex.m_aPos, m.data(), sizeof(PushConstantVertex.m_aPos));
			PushConstantVertex.m_Center = pCommand->m_Center;

			for(size_t i = 0; i < pCommand->m_DrawCount; ++i)
				PushConstantVertex.m_aPSR[i] = vec4(pCommand->m_pRenderInfo[i].m_Pos.x, pCommand->m_pRenderInfo[i].m_Pos.y, pCommand->m_pRenderInfo[i].m_Scale, pCommand->m_pRenderInfo[i].m_Rotation);

			PushDrawBytes(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, static_cast<uint32_t>(sizeof(SUniformSpriteMultiPushGPosBase) + sizeof(vec4) * pCommand->m_DrawCount), &PushConstantVertex);
			PushDrawConstants<sizeof(SUniformSpriteMultiPushGPos)>(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_FRAGMENT_BIT, PushConstantColor);
		}
		else
		{
			SUniformSpriteMultiGVertColor PushConstantColor;
			SUniformSpriteMultiGPos PushConstantVertex;

			PushConstantColor = pCommand->m_VertexColor;

			mem_copy(PushConstantVertex.m_aPos, m.data(), sizeof(PushConstantVertex.m_aPos));
			PushConstantVertex.m_Center = pCommand->m_Center;

			PushDrawConstants(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_VERTEX_BIT, PushConstantVertex);
			PushDrawConstants<sizeof(SUniformSpriteMultiGPos) + sizeof(SUniformSpriteMultiGVertColorAlign)>(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, VK_SHADER_STAGE_FRAGMENT_BIT, PushConstantColor);
		}

		const int RSPCount = 512;
		int DrawCount = pCommand->m_DrawCount;
		size_t RenderOffset = 0;

		while(DrawCount > 0)
		{
			int UniformCount = (DrawCount > RSPCount ? RSPCount : DrawCount);

			if(!CanBePushed)
			{
				// create uniform buffer
				SDescriptorBinding UniDescrSet;
				if(!GetUniformBufferObject(ExecBuffer.m_ThreadIndex, false, UniDescrSet, (const float *)(pCommand->m_pRenderInfo + RenderOffset), UniformCount * sizeof(IGraphics::SRenderSpriteInfo)))
					return false;

				BindTextureAndUniform(ExecBuffer.m_ThreadIndex, CommandBuffer, PipeLayout, ExecBuffer.m_TextureDescriptor, UniDescrSet);
			}

			DrawIndexed(ExecBuffer.m_ThreadIndex, CommandBuffer, static_cast<uint32_t>(pCommand->m_DrawNum), UniformCount, GraphicsQuadFirstIndex(pCommand->m_pOffset), 0, 0);

			RenderOffset += RSPCount;
			DrawCount -= RSPCount;
		}

		return true;
	}

	[[nodiscard]] bool Cmd_WindowCreateNtf(const CCommandBuffer::SCommand_WindowCreateNtf *pCommand)
	{
		log_debug("vulkan", "creating new surface.");
		m_pWindow = pCommand->m_pWindow;
		if(m_RenderingPaused)
		{
#ifdef CONF_PLATFORM_ANDROID
			// Surface 丢失可先于窗口最小化通知到达。恢复时旧交换链仍可能存在。
			if(m_VKSwapChain != VK_NULL_HANDLE)
			{
				if(!CheckVulkanResult(DeviceWaitIdle(), GFX_ERROR_TYPE_SWAP_FAILED, "Waiting for device idle before replacing the window surface failed."))
					return false;
				CleanupVulkanSwapChain(true);
			}
			DestroySurface();
			if(!CreateSurface(m_pWindow))
				return false;
#endif
			m_RetryAcquireNextFrame = false;
			m_RenderingPaused = false;
			if(!PureMemoryFrame())
				return false;
			// 恢复通知仍同步重建交换链及其能力。下一条绘制、截图或交换命令按需获取图像，
			// 避免阻塞窗口事件，以及恢复后立即最小化时提交一张没有绘制的空帧。
			m_RecreateSwapChain = false;
			if(RecreateSwapChain() != 0)
				return false;
		}

		return true;
	}

	[[nodiscard]] bool Cmd_WindowDestroyNtf(const CCommandBuffer::SCommand_WindowDestroyNtf *pCommand)
	{
		log_debug("vulkan", "surface got destroyed.");
		const bool RetryAcquire = std::exchange(m_RetryAcquireNextFrame, false);
		if(!m_RenderingPaused || RetryAcquire)
		{
			if(m_FramePrepared && !WaitFrame())
				return false;
			m_RenderingPaused = true;
			m_FramePrepared = false;
			VkResult WaitIdleResult = DeviceWaitIdle();
			if(WaitIdleResult != VK_SUCCESS)
			{
				const char *pCritErrorMsg = CheckVulkanCriticalError(WaitIdleResult);
				if(pCritErrorMsg != nullptr)
					SetError(EGfxErrorType::GFX_ERROR_TYPE_SWAP_FAILED, "Waiting for device idle before destroying window surface failed.", pCritErrorMsg);
				else
					SetError(EGfxErrorType::GFX_ERROR_TYPE_SWAP_FAILED, "Waiting for device idle before destroying window surface failed.");
				return false;
			}
			if(auto PendingImage = m_TargetReadback.SubmittedImage(); PendingImage && !PublishTargetReadback(*PendingImage))
				return false;
			ReclaimRenderTargetsAfterGraphicsIdle();
			CleanupVulkanSwapChain(true);
		}

		return true;
	}

	[[nodiscard]] bool Cmd_PreInit(const CCommandProcessorFragment_GLBase::SCommand_PreInit *pCommand)
	{
		// PRE_INIT 的警告本身不会阻止 SDL 外层继续 CMD_INIT，必须同步失败码。
		*pCommand->m_pInitError = -2;
		m_pGpuList = pCommand->m_pGpuList;
		// 后端重建时丢弃旧的 OpenGL 信息列表，恢复 Vulkan 的实际可选设备清单。
		*m_pGpuList = {};
		if(InitVulkanSDL(pCommand->m_pWindow, pCommand->m_Width, pCommand->m_Height, pCommand->m_pRendererString, pCommand->m_pVendorString, pCommand->m_pVersionString) != 0)
		{
			CleanupVulkanSDL();
			return false;
		}

		try
		{
			m_ThreadCount = g_Config.m_GfxRenderThreadCount;
			if(m_ThreadCount <= 1)
				m_ThreadCount = 1;
			else
			{
				m_ThreadCount = std::clamp<decltype(m_ThreadCount)>(m_ThreadCount, 3, std::max<decltype(m_ThreadCount)>(3, std::thread::hardware_concurrency()));
			}
			if(pCommand->m_pVendorString != nullptr && str_find_nocase(pCommand->m_pVendorString, "AMD") != nullptr && m_ThreadCount > 1)
			{
				dbg_msg("vulkan", "forcing single-threaded rendering on AMD to avoid driver crashes with dynamic viewport usage");
				m_ThreadCount = 1;
			}
			if(pCommand->m_pVendorString != nullptr && str_find_nocase(pCommand->m_pVendorString, "Apple") != nullptr && m_ThreadCount > 1)
			{
				// MoltenVK/Metal 对 secondary command buffer 的编码开销较高，
				// 界面命令量大的场景下三线程录制反而更容易造成帧时间抖动。
				dbg_msg("vulkan", "forcing single-threaded rendering on Apple/MoltenVK to avoid secondary command buffer overhead");
				m_ThreadCount = 1;
			}

			// start threads
			dbg_assert(m_ThreadCount != 2, "Expected one recording lane or at least three lanes.");
			if(m_ThreadCount > 1)
			{
				m_vWorkerBatches.resize(m_ThreadCount - 1);
				for(auto &Batch : m_vWorkerBatches)
					Batch.m_vDraws.reserve(256);
			}

			if(m_ThreadCount == 1 || m_RenderWorkers.Start(CQmVulkanRenderScheduler::BackgroundThreadCount(m_ThreadCount), [this](size_t Index) { RunThread(Index); }))
			{
				*pCommand->m_pInitError = 0;
				return true;
			}
		}
		catch(...)
		{
			// 队列或工作线程状态分配失败，统一交给初始化回退。
		}
		m_RenderWorkers.Stop();
		m_vWorkerBatches.clear();
		m_UsedWorkerCount = 0;
		m_ThreadCount = 1;
		SetWarning(GFX_WARNING_TYPE_INIT_FAILED, "Failed to initialize Vulkan render workers.");
		return false;
	}

	[[nodiscard]] bool Cmd_PostShutdown(const CCommandProcessorFragment_GLBase::SCommand_PostShutdown *pCommand)
	{
		m_RenderWorkers.Stop();
		ApplyDeferredQmDeviceLoss();
		m_vWorkerBatches.clear();
		m_UsedWorkerCount = 0;

		m_ThreadCount = 1;

		CleanupVulkanSDL();

		return true;
	}

	void AbortCommands(bool Initialization) noexcept override
	{
		// 在诊断锁下保留第一份故障，再阻止录制继续；未启动的队列不会被补执行。
		if(!Initialization)
			SetError(GFX_ERROR_TYPE_RENDER_CMD_FAILED, "Unexpected exception while executing Vulkan commands.");
		m_HasError.store(true, std::memory_order_release);
		m_RenderWorkers.Stop();
		ApplyDeferredQmDeviceLoss();
		m_vWorkerBatches.clear();
		m_UsedWorkerCount = 0;
		m_ThreadCount = 1;
		m_pRoundedRun = nullptr;
		m_RoundedRunLength = 0;
		m_CommandsInPipe = 0;
		m_RenderCallsInPipe = 0;
		// CMD_INIT 的收尾异常也必须由 POST_SHUTDOWN 清理初始化资源。
		if(Initialization)
			m_CanAssert = false;
	}

	void StartCommands(size_t CommandCount, size_t EstimatedRenderCallCount) override
	{
		m_pRoundedRun = nullptr;
		m_RoundedRunLength = 0;
		m_CommandsInPipe = CommandCount;
		m_RenderCallsInPipe = EstimatedRenderCallCount;
		m_CurCommandInPipe = 0;
		m_RenderScheduler.StartCommands(m_ThreadCount, EstimatedRenderCallCount);
		m_FrameProfileStats.m_CommandCount += CommandCount;
		m_FrameProfileStats.m_EstimatedRenderCallCount += EstimatedRenderCallCount;
	}

	void AbortReadbacks() noexcept override
	{
		m_TargetReadback.Cancel();
	}

	void EndCommands() override
	{
		FinishRenderThreads();
		m_pRoundedRun = nullptr;
		m_RoundedRunLength = 0;
		m_CommandsInPipe = 0;
		m_RenderCallsInPipe = 0;
	}

	/****************
	 * RENDER THREADS
	 *****************/

	void RecordWorkerSegment(size_t Index, const SVulkanWorkerCompletion *pCompletion) noexcept
	{
		const size_t Lane = Index + 1;
		const auto Record = [&](SQueuedDraw &NextCmd) {
			const auto Start = m_FrameProfilingActive ? time_get_nanoseconds() : 0ns;
			const bool Success = NextCmd.m_pRecord(*this, NextCmd);
			if(!Success && !m_HasError)
			{
				char aError[128];
				str_format(aError, sizeof(aError), "Vulkan command %d failed without API details (recording lane %zu).", (int)NextCmd.m_pCommand->m_Cmd, Lane);
				SetError(GFX_ERROR_TYPE_RENDER_CMD_FAILED, aError);
			}
			auto &Stats = m_vThreadFrameProfileStats[Lane];
			if(m_FrameProfilingActive)
			{
				if(pCompletion)
					Stats.m_CPUThreadCommandRecordTime += time_get_nanoseconds() - Start;
				else
					Stats.m_CPUMainCommandRecordTime += time_get_nanoseconds() - Start;
			}
			if(pCompletion)
				++Stats.m_ThreadCommandRecords;
			else
				++Stats.m_MainCommandRecords;
			return Success;
		};
		const auto Finish = [&] {
			auto &Worker = CurrentFrame().m_vWorkers[Index];
			if(!Worker.m_Used)
				return true;
			const VkResult Result = vkEndCommandBuffer(Worker.m_CommandBuffer);
			if(Result != VK_SUCCESS)
			{
				SetError(GFX_ERROR_TYPE_RENDER_RECORDING, "Thread draw command buffer cannot be ended anymore.", CheckVulkanCriticalError(Result));
				return false;
			}
			ResetDrawCommandState(Lane);
			return true;
		};
		const auto Abort = [&](bool Exception) noexcept {
			if(Exception)
				SetError(GFX_ERROR_TYPE_RENDER_RECORDING, "Unexpected exception while recording Vulkan worker commands.");
			// 不提交未完成的次级缓冲，也不重放借用的绘制命令。
			CurrentFrame().m_vWorkers[Index].m_Used = false;
			ResetDrawCommandState(Lane);
		};
		RunVulkanRecordingBatch(m_vWorkerBatches[Index].m_vDraws, m_HasError, Record, Finish, Abort, pCompletion);
	}

	void RunThread(size_t ThreadIndex)
	{
		s_ThreadIsRenderWorker = true;
		auto &Thread = m_RenderWorkers[ThreadIndex];
		const SVulkanWorkerCompletion Completion{Thread.m_IsRendering, Thread.m_Cond};
		std::unique_lock<std::mutex> Lock(Thread.m_Mutex);
		while(!Thread.m_Finished)
		{
			Thread.m_Cond.wait(Lock, [&] { return Thread.m_IsRendering || Thread.m_Finished; });
			if(Thread.m_Finished)
			{
				Thread.m_IsRendering = false;
				Thread.m_Cond.notify_all();
				break;
			}
			RecordWorkerSegment(ThreadIndex, &Completion);
		}
	}
};

#include "backend_vulkan_qm_pipelines_impl.h"
#include "backend_vulkan_qm_render_targets_impl.h"

CCommandProcessorFragment_GLBase *CreateVulkanCommandProcessorFragment()
{
	return new CCommandProcessorFragment_Vulkan();
}

#endif
