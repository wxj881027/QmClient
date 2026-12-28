#ifndef ENGINE_CLIENT_BACKEND_VULKAN_VULKAN_RENDERING_LIFECYCLE_H
#define ENGINE_CLIENT_BACKEND_VULKAN_VULKAN_RENDERING_LIFECYCLE_H

#include <engine/client/backend/readback_image.h>
#include <engine/client/backend/screenshot_image.h>
#include <engine/client/graphics_threaded.h>

#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

class CQmVulkanSwapPassPlan
{
	enum class EState
	{
		IDLE,
		DEFERRED,
		INLINE_PENDING,
		INLINE_ACTIVE,
	};

	EState m_State = EState::IDLE;
	bool m_Load = false;

public:
	void Begin(bool Load, bool Inline = false)
	{
		m_State = Inline ? EState::INLINE_PENDING : EState::DEFERRED;
		m_Load = Load;
	}

	// 首次实际绘制才开启通道，保留合并帧首底色和跳过空 LOAD 段的机会。
	template<typename TBegin>
	bool TryBeginInline(TBegin &&Open)
	{
		if(m_State == EState::INLINE_PENDING)
		{
			Open(m_Load);
			m_State = EState::INLINE_ACTIVE;
		}
		return m_State == EState::INLINE_ACTIVE;
	}

	[[nodiscard]] bool EndInline()
	{
		if(m_State != EState::INLINE_ACTIVE)
			return false;
		m_State = EState::IDLE;
		return true;
	}

	// 只替换尚未开始的 CLEAR 段的底色。恢复 LOAD 段时必须保留捕获前的内容。
	[[nodiscard]] bool TryFoldBackgroundQuad(const CCommandBuffer::SCommand_Render &Draw, VkFormat Format, VkClearValue &Clear) const
	{
		if(m_State == EState::IDLE || m_State == EState::INLINE_ACTIVE || m_Load || (Format != VK_FORMAT_B8G8R8A8_UNORM && Format != VK_FORMAT_R8G8B8A8_UNORM))
			return false;
		const auto &State = Draw.m_State;
		if(Draw.m_PrimType != EPrimitiveType::QUADS || Draw.m_PrimCount != 1 || !Draw.m_pVertices ||
			State.m_Texture != -1 || State.m_ClipEnable || (State.m_BlendMode != EBlendMode::NONE && State.m_BlendMode != EBlendMode::ALPHA))
			return false;

		// 要求和 GetStateMatrix 一样的投影能把两条远边送到裁剪边界。
		const auto FullExtent = [](float Size) { return Size >= 1.f && (2.f / Size) * Size == 2.f; };
		const vec2 Size = State.m_ScreenBR;
		const auto *pVertices = Draw.m_pVertices;
		if(State.m_ScreenTL != vec2(0.f, 0.f) || !FullExtent(Size.x) || !FullExtent(Size.y) ||
			pVertices[0].m_Pos != State.m_ScreenTL || pVertices[1].m_Pos != vec2(Size.x, 0.f) ||
			pVertices[2].m_Pos != Size || pVertices[3].m_Pos != vec2(0.f, Size.y))
			return false;

		const auto Color = pVertices[0].m_Color;
		if(Color.a != 255 || pVertices[1].m_Color != Color || pVertices[2].m_Color != Color || pVertices[3].m_Color != Color)
			return false;
		Clear = {{{Color.r / 255.f, Color.g / 255.f, Color.b / 255.f, 1.f}}};
		return true;
	}

	template<typename TRecord>
	bool Flush(bool HasDraws, bool PreserveMultisampling, TRecord &&Record)
	{
		if(m_State == EState::IDLE)
			return true;
		if(m_State == EState::INLINE_ACTIVE)
			return false;
		// 首段即使没有绘制也必须 CLEAR；后续空 LOAD 段不触碰交换链。
		if((!m_Load || HasDraws) && !Record(m_Load, PreserveMultisampling))
			return false;
		m_State = EState::IDLE;
		return true;
	}
};

// CLEAR/LOAD 共用此依赖；依赖差异也会破坏 render pass 兼容性。
inline VkSubpassDependency QmVulkanSwapPassDependency()
{
	VkSubpassDependency Dependency{};
	Dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
	Dependency.dstSubpass = 0;
	Dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
	Dependency.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
	Dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	Dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
	return Dependency;
}

inline bool QmVulkanPipelineFailureIsFatal(VkResult Result, bool Required)
{
	return Required || Result == VK_ERROR_DEVICE_LOST;
}

template<typename TPipeline>
TPipeline &SelectQmVulkanPipeline(bool TargetActive, bool TargetOnly, TPipeline &SwapPipeline, TPipeline &TargetPipeline)
{
	// 专用于离屏的模糊管线已经放在主槽位；普通管线必须选择离屏变体。
	return TargetActive && !TargetOnly ? TargetPipeline : SwapPipeline;
}

template<typename TCreate>
VkResult CreateQmVulkanGraphicsPipelines(const VkGraphicsPipelineCreateInfo &Info, VkRenderPass TargetPass, VkPipeline &Pipeline, VkPipeline &TargetPipeline, TCreate &&Create)
{
	VkResult Result = Create(Info, Pipeline);
	if(Result != VK_SUCCESS || TargetPass == VK_NULL_HANDLE)
		return Result;
	// 布局和 shader 共用，离屏附件始终单采样，不能继承交换链的 MSAA。
	VkPipelineMultisampleStateCreateInfo TargetMultisampling = *Info.pMultisampleState;
	TargetMultisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
	VkGraphicsPipelineCreateInfo TargetInfo = Info;
	TargetInfo.renderPass = TargetPass;
	TargetInfo.pMultisampleState = &TargetMultisampling;
	return Create(TargetInfo, TargetPipeline);
}

template<typename TWait, typename TReclaim, typename TAllocate>
VkResult RetryQmVulkanAllocation(VkResult Result, bool CanRecover, TWait &&Wait, TReclaim &&Reclaim, TAllocate &&Allocate)
{
	if(!CanRecover || (Result != VK_ERROR_OUT_OF_HOST_MEMORY && Result != VK_ERROR_OUT_OF_DEVICE_MEMORY))
		return Result;
	Result = Wait();
	if(Result != VK_SUCCESS)
		return Result;
	Reclaim();
	return Allocate();
}

template<typename TCleanup, typename TInit>
int ReinitializeQmVulkanFrameResources(int SwapResult, bool ImageCountChanged, TCleanup &&Cleanup, TInit &&Init)
{
	if(SwapResult != 0 || !ImageCountChanged)
		return SwapResult;
	Cleanup();
	return Init();
}

template<typename TRelease>
void ReclaimQmVulkanCompletedFrames(size_t FrameCount, size_t RecordingImageIndex, TRelease &&Release)
{
	for(size_t ImageIndex = 0; ImageIndex < FrameCount; ++ImageIndex)
		if(ImageIndex != RecordingImageIndex)
			Release(ImageIndex);
}

template<typename THeap, typename TRelease>
auto ReleaseQmVulkanCacheHeap(std::vector<std::unique_ptr<THeap>> &vpHeaps, typename std::vector<std::unique_ptr<THeap>>::iterator Entry, TRelease &&Release)
{
	// 从分配列表摘除后才释放 Vulkan 资源，释放期间仍由局部指针持有堆元数据。
	auto pHeap = std::move(*Entry);
	const auto Next = vpHeaps.erase(Entry);
	Release(*pHeap);
	return Next;
}

template<typename TFree>
void FreeQmVulkanCommandBuffers(VkCommandPool Pool, std::vector<VkCommandBuffer> &Buffers, TFree &&Free)
{
	Buffers.erase(std::remove(Buffers.begin(), Buffers.end(), VkCommandBuffer{}), Buffers.end());
	if(Pool != VK_NULL_HANDLE && !Buffers.empty())
		Free(Pool, static_cast<uint32_t>(Buffers.size()), Buffers.data());
	Buffers.clear();
}

// 销毁命令到达后槽位可以立刻复用，旧的整组句柄由最后使用它的图形队列栅栏保护。
// 只在图形线程进出此队列。固定容量用完时沿用同步提交路径，不在回收时扩容。
template<typename TTarget, size_t Capacity>
class CQmVulkanRenderTargetRetirement
{
	struct SEntry
	{
		std::optional<size_t> m_FrameIndex;
		TTarget m_Target{};
	};

	std::array<SEntry, Capacity> m_aEntries{};
	size_t m_Count = 0;

	template<typename TDestroy>
	void ReclaimMatching(std::optional<size_t> FrameIndex, TDestroy &&Destroy)
	{
		if(m_Count == 0)
			return;
		for(auto &Entry : m_aEntries)
		{
			if(!Entry.m_FrameIndex || (FrameIndex && Entry.m_FrameIndex != FrameIndex))
				continue;
			Destroy(Entry.m_Target);
			Entry.m_FrameIndex.reset();
			--m_Count;
		}
	}

public:
	// 通道中途只允许转移所有权，绝不提交或等待。满队列由调用方延后到合法边界回收。
	[[nodiscard]] bool TryRetire(TTarget &Target, size_t FrameIndex)
	{
		if(Target.m_Image == VK_NULL_HANDLE || m_Count >= Capacity)
			return false;
		for(auto &Entry : m_aEntries)
		{
			if(Entry.m_FrameIndex)
				continue;
			Entry.m_Target = std::exchange(Target, {});
			Entry.m_FrameIndex = FrameIndex;
			++m_Count;
			return true;
		}
		return false;
	}

	template<typename TWaitIdle, typename TSubmit, typename TDestroy>
	[[nodiscard]] bool Release(TTarget &Target, size_t FrameIndex, bool RenderingPaused, bool FramePrepared, TWaitIdle &&WaitIdle, TSubmit &&Submit, TDestroy &&Destroy)
	{
		if(Target.m_Image != VK_NULL_HANDLE)
		{
			const bool CanSubmit = !RenderingPaused && FramePrepared;
			if(CanSubmit && TryRetire(Target, FrameIndex))
				return true;

			if(!(CanSubmit ? Submit() : WaitIdle()))
				return false;

			// 当前段已经提交并等到栅栏，或帧外设备已经空闲。此前所有目标都由同一图形队列使用。
			// 一次回收腾出整批槽位，避免队满后同一帧中的每次销毁都再提交一次。
			ReclaimAfterGraphicsIdle(Destroy);
		}

		Destroy(Target);
		return true;
	}

	template<typename TDestroy>
	void Reclaim(size_t FrameIndex, TDestroy &&Destroy)
	{
		ReclaimMatching(FrameIndex, Destroy);
	}

	// 仅限所有引用旧目标的命令均已提交并完成时调用。录制中途的内存恢复只能按帧回收。
	template<typename TDestroy>
	void ReclaimAfterGraphicsIdle(TDestroy &&Destroy)
	{
		ReclaimMatching(std::nullopt, Destroy);
	}
};

namespace vulkan_memory
{
	// 上传内存由当前图像的提交栅栏保护。只合并同一对缓冲区的独立写入，
	// 已有数据被覆盖时必须在新批次开始前显式同步。
	class CBufferUploads
	{
	public:
		static constexpr uint32_t CAPACITY = 64;
		struct SBatch
		{
			VkBuffer m_Source;
			VkBuffer m_Target;
			VkDeviceSize m_Begin;
			VkDeviceSize m_End;
			VkAccessFlags m_Access;
			bool m_Overwrite;
			std::span<const VkBufferCopy> m_Copies;
		};

	private:
		std::array<VkBufferCopy, CAPACITY> m_aCopies{};
		uint32_t m_Count = 0;
		VkBuffer m_Source = VK_NULL_HANDLE;
		VkBuffer m_Target = VK_NULL_HANDLE;
		VkDeviceSize m_Begin = 0;
		VkDeviceSize m_End = 0;
		VkAccessFlags m_Access = 0;
		bool m_Overwrite = false;

		bool Overlaps(const VkBufferCopy &Copy) const
		{
			if(Copy.dstOffset >= m_End || Copy.dstOffset + Copy.size <= m_Begin)
				return false;
			for(uint32_t i = 0; i < m_Count; ++i)
			{
				const auto &Prior = m_aCopies[i];
				if(Copy.dstOffset < Prior.dstOffset + Prior.size && Prior.dstOffset < Copy.dstOffset + Copy.size)
					return true;
			}
			return false;
		}

	public:
		template<typename F>
		void Flush(F &&Submit)
		{
			if(m_Count)
			{
				Submit(SBatch{m_Source, m_Target, m_Begin, m_End, m_Access, m_Overwrite, {m_aCopies.data(), m_Count}});
				m_Count = 0;
			}
		}

		template<typename F>
		void Append(VkBuffer Source, VkBuffer Target, VkBufferCopy Copy, VkAccessFlags Access, bool Overwrite, F &&Submit)
		{
			if(m_Count && (Source != m_Source || Target != m_Target || Access != m_Access || Overlaps(Copy)))
				Flush(Submit);
			if(m_Count)
			{
				auto &Last = m_aCopies[m_Count - 1];
				if((Source == VK_NULL_HANDLE || Last.srcOffset + Last.size == Copy.srcOffset) && Last.dstOffset + Last.size == Copy.dstOffset)
				{
					Last.size += Copy.size;
					m_End = std::max(m_End, Copy.dstOffset + Copy.size);
					m_Overwrite |= Overwrite;
					return;
				}
				if(m_Count == CAPACITY)
					Flush(Submit);
			}
			if(!m_Count)
			{
				m_Source = Source;
				m_Target = Target;
				m_Access = Access;
				m_Overwrite = false;
				m_Begin = m_End = Copy.dstOffset;
			}
			m_Overwrite |= Overwrite;
			m_Begin = std::min(m_Begin, Copy.dstOffset);
			m_End = std::max(m_End, Copy.dstOffset + Copy.size);
			m_aCopies[m_Count++] = Copy;
		}
	};

	inline VkBufferMemoryBarrier TransferBarrier(VkBuffer Buffer, VkDeviceSize Offset, VkDeviceSize Size, VkAccessFlags Before, VkAccessFlags After)
	{
		VkBufferMemoryBarrier Barrier{};
		Barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
		Barrier.srcAccessMask = Before;
		Barrier.dstAccessMask = After;
		Barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		Barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		Barrier.buffer = Buffer;
		Barrier.offset = Offset;
		Barrier.size = Size;
		return Barrier;
	}

	// 同一页由两端向中间写入。顶点保持连续，常量偏移单独对齐，动态描述符始终能覆盖完整声明范围。
	struct SStreamCursor
	{
		size_t m_Capacity;
		size_t m_VertexEnd = 0;
		size_t m_UniformBegin = m_Capacity;
		size_t m_UniformEnd = 0;
		size_t m_VertexFlushed = 0;
		size_t m_UniformFlushed = m_Capacity;

		std::optional<size_t> Reserve(size_t Bytes, size_t UniformRange, size_t Alignment)
		{
			if(Bytes == 0 || Bytes > m_UniformBegin - m_VertexEnd)
				return std::nullopt;
			if(UniformRange == 0)
			{
				const size_t Start = (m_VertexEnd + 3) & ~size_t{3};
				if(Start > m_UniformBegin - Bytes)
					return std::nullopt;
				m_VertexEnd = Start + Bytes;
				return Start;
			}
			if(Bytes > UniformRange || UniformRange > m_Capacity || !Alignment || (Alignment & (Alignment - 1)))
				return std::nullopt;
			const size_t Start = std::min(m_UniformBegin - Bytes, m_Capacity - UniformRange) & ~(Alignment - 1);
			if(Start < m_VertexEnd)
				return std::nullopt;
			m_UniformBegin = Start;
			if(!m_UniformEnd)
				m_UniformEnd = Start + Bytes;
			return Start;
		}
	};

	// 每个录制线程独占一组映射页。提交后只有对应图像的栅栏完成才可归还给其他帧。
	template<typename TAllocation>
	class CFrameStream
	{
		struct SPage
		{
			TAllocation m_Allocation;
			SStreamCursor m_Cursor;
			uint64_t m_LastFrame = 0;

			explicit SPage(size_t Capacity) :
				m_Cursor{Capacity} {}
		};
		using TPages = std::vector<std::unique_ptr<SPage>>;
		std::vector<TPages> m_vSubmitted;
		TPages m_vRecording;
		TPages m_vIdle;
		size_t m_Count = 0;
		size_t m_FirstDirty = 0;

		void Recycle(TPages &vPages)
		{
			for(auto &pPage : vPages)
				m_vIdle.push_back(std::move(pPage));
			vPages.clear();
		}

	public:
		static constexpr size_t PAGE_SIZE = 256 * 1024;
		explicit CFrameStream(size_t ImageCount) :
			m_vSubmitted(ImageCount) {}
		CFrameStream(CFrameStream &&) noexcept = default;
		CFrameStream(const CFrameStream &) = delete;

		template<typename TAllocate>
		TAllocation *Reserve(size_t Bytes, size_t Range, size_t Alignment, size_t &Offset, TAllocate &&Allocate)
		{
			if(!m_vRecording.empty())
			{
				auto &Page = *m_vRecording.back();
				if(auto Start = Page.m_Cursor.Reserve(Bytes, Range, Alignment))
				{
					Offset = *Start;
					return &Page.m_Allocation;
				}
			}
			// 按标准页的整数倍分档。大小浮动的几何不反复分配，小请求不会长期占用大页。
			if(!Bytes || Bytes > static_cast<size_t>(-1) - (PAGE_SIZE - 1))
				return nullptr;
			const size_t Capacity = (Bytes + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
			SStreamCursor Cursor{Capacity};
			const auto Start = Cursor.Reserve(Bytes, Range, Alignment);
			if(!Start)
				return nullptr;
			std::unique_ptr<SPage> pPage;
			for(size_t i = m_vIdle.size(); i != 0; --i)
			{
				const size_t Size = m_vIdle[i - 1]->m_Cursor.m_Capacity;
				if(Size == Capacity)
				{
					std::swap(m_vIdle[i - 1], m_vIdle.back());
					pPage = std::move(m_vIdle.back());
					m_vIdle.pop_back();
					break;
				}
			}
			if(!pPage)
			{
				if(m_Count == m_vIdle.capacity())
					m_vIdle.reserve(std::max<size_t>(4, m_Count * 2));
				pPage = std::make_unique<SPage>(Capacity);
				if(!Allocate(pPage->m_Allocation, Capacity))
					return nullptr;
				++m_Count;
			}
			pPage->m_Cursor = Cursor;
			Offset = *Start;
			m_vRecording.push_back(std::move(pPage));
			return &m_vRecording.back()->m_Allocation;
		}

		template<typename TWrite>
		void FlushWrites(TWrite &&Write)
		{
			// 截图和读像素可能在一帧内提交多次。先前上传的单帧几何仍可被后续命令引用。
			for(size_t i = m_FirstDirty; i < m_vRecording.size(); ++i)
			{
				auto &Page = *m_vRecording[i];
				auto &Cursor = Page.m_Cursor;
				if(Cursor.m_VertexEnd > Cursor.m_VertexFlushed)
				{
					Write(Page.m_Allocation, Cursor.m_VertexFlushed, Cursor.m_VertexEnd - Cursor.m_VertexFlushed);
					Cursor.m_VertexFlushed = Cursor.m_VertexEnd;
				}
				if(Cursor.m_UniformBegin < Cursor.m_UniformFlushed)
				{
					Write(Page.m_Allocation, Cursor.m_UniformBegin, std::min(Cursor.m_UniformEnd, Cursor.m_UniformFlushed) - Cursor.m_UniformBegin);
					Cursor.m_UniformFlushed = Cursor.m_UniformBegin;
				}
			}
			if(!m_vRecording.empty())
				m_FirstDirty = m_vRecording.size() - 1;
		}

		void Submit(size_t Image, uint64_t Frame)
		{
			for(auto &pPage : m_vRecording)
				pPage->m_LastFrame = Frame;
			m_vRecording.swap(m_vSubmitted[Image]);
			m_FirstDirty = 0;
		}

		void Complete(size_t Image) { Recycle(m_vSubmitted[Image]); }
		void DiscardRecording()
		{
			Recycle(m_vRecording);
			m_FirstDirty = 0;
		}

		// 常规回收分摊到多帧，分配失败时允许立即释放所有空闲页。
		size_t Trim(uint64_t Before, size_t Limit)
		{
			size_t Released = 0;
			for(size_t i = m_vIdle.size(); i && Released < Limit; --i)
			{
				if(m_vIdle[i - 1]->m_LastFrame >= Before)
					continue;
				std::swap(m_vIdle[i - 1], m_vIdle.back());
				m_vIdle.pop_back();
				--m_Count;
				++Released;
			}
			return Released;
		}
	};

	struct SMemoryType
	{
		uint32_t m_Index;
		VkMemoryPropertyFlags m_Properties;
	};

	inline std::optional<SMemoryType> FindType(const VkPhysicalDeviceMemoryProperties &Memory, uint32_t TypeBits, VkMemoryPropertyFlags Properties)
	{
		// HOST_CACHED 只是偏好。是否需要刷新取决于实际分配的内存类型。
		const VkMemoryPropertyFlags Required = Properties & ~static_cast<VkMemoryPropertyFlags>(VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
		std::optional<SMemoryType> Fallback;
		for(uint32_t i = 0; i < Memory.memoryTypeCount; ++i)
		{
			const auto Flags = Memory.memoryTypes[i].propertyFlags;
			if((TypeBits & (uint32_t{1} << i)) == 0 || (Flags & Required) != Required)
				continue;
			if((Flags & Properties) == Properties)
				return SMemoryType{i, Flags};
			if(!Fallback)
				Fallback = SMemoryType{i, Flags};
		}
		return Fallback;
	}

	inline bool IsHostCoherent(VkMemoryPropertyFlags Properties)
	{
		return (Properties & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
	}

	inline std::optional<VkMappedMemoryRange> WriteRange(VkDeviceMemory Memory, VkMemoryPropertyFlags Properties, VkDeviceSize AllocationSize, VkDeviceSize Offset, VkDeviceSize Bytes, VkDeviceSize AtomSize)
	{
		if(IsHostCoherent(Properties) || Bytes == 0)
			return std::nullopt;

		// 传入的是整块映射中的实际写入区间。nonCoherentAtomSize 是二的幂。
		const VkDeviceSize Mask = AtomSize - 1;
		const VkDeviceSize End = Offset + Bytes;
		const VkDeviceSize Padding = (AtomSize - (End & Mask)) & Mask;
		VkMappedMemoryRange Range{};
		Range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
		Range.memory = Memory;
		Range.offset = Offset & ~Mask;
		Range.size = Padding > AllocationSize - End ? VK_WHOLE_SIZE : End + Padding - Range.offset;
		return Range;
	}

	// 流式缓冲按分配块连续追加，每块内的偏移递增。暂存堆会复用空洞，需要先排序。
	inline size_t MergeRanges(std::span<VkMappedMemoryRange> Ranges, bool Ordered)
	{
		if(Ranges.size() <= 1)
			return Ranges.size();
		if(!Ordered)
		{
			std::sort(Ranges.begin(), Ranges.end(), [](const VkMappedMemoryRange &Left, const VkMappedMemoryRange &Right) {
				if(Left.memory != Right.memory)
					return std::less<VkDeviceMemory>{}(Left.memory, Right.memory);
				return Left.offset < Right.offset;
			});
		}

		size_t Count = 1;
		for(size_t i = 1; i < Ranges.size(); ++i)
		{
			const auto &Range = Ranges[i];
			auto &Last = Ranges[Count - 1];
			if(Last.memory != Range.memory || (Last.size != VK_WHOLE_SIZE && Range.offset > Last.offset + Last.size))
			{
				Ranges[Count++] = Range;
				continue;
			}
			if(Range.size == VK_WHOLE_SIZE)
				Last.size = VK_WHOLE_SIZE;
			else if(Last.size != VK_WHOLE_SIZE)
				Last.size = std::max(Last.size, Range.offset + Range.size - Last.offset);
		}
		return Count;
	}
}

inline VkMappedMemoryRange QmVulkanReadbackMemoryRange(VkDeviceMemory Memory)
{
	// 整块读回内存从零开始映射，图像子资源的偏移不一定满足 nonCoherentAtomSize。
	VkMappedMemoryRange Range{};
	Range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
	Range.memory = Memory;
	Range.size = VK_WHOLE_SIZE;
	return Range;
}

template<typename TAllocate>
bool CompleteQmVulkanRenderTargetReadback(CImageInfo &Image, const uint8_t *pSource, uint32_t Width, uint32_t Height,
	VkDeviceSize RowPitch, VkDeviceSize AvailableBytes, bool SwapRedBlue, TAllocate &&Allocate)
{
	readback_image::SRgbaLayout Layout;
	if(pSource == nullptr || !readback_image::GetRgbaLayout(Width, Height, RowPitch, AvailableBytes, Layout))
		return false;

	screenshot_image::CaptureRgba(Image, Width, Height, screenshot_image::ERowOrder::TOP_DOWN, [&](uint8_t *pPixels, size_t DataBytes) {
			if(Layout.m_RowPitch == Layout.m_RowBytes)
				std::memcpy(pPixels, pSource, DataBytes);
			else
				for(size_t Y = 0; Y < Height; ++Y)
					std::memcpy(pPixels + Y * Layout.m_RowBytes, pSource + Y * Layout.m_RowPitch, Layout.m_RowBytes);
			if(SwapRedBlue)
				for(size_t Offset = 0; Offset < DataBytes; Offset += 4)
					std::swap(pPixels[Offset], pPixels[Offset + 2]);
			return true; }, std::forward<TAllocate>(Allocate), screenshot_image::EAlphaMode::PRESERVE);
	// GPU 已完成。CPU 像素分配失败时留空，由读回队列报告本次请求失败。
	return true;
}

// 读回命令、提交和取回像素可以分别落在不同的命令缓冲。只有关联的提交完成才能写入借用图像。
class CQmVulkanTargetReadback
{
	CGraphicsReadbackCompletion m_Output;
	bool m_Pending = false;
	std::optional<size_t> m_Image;
	uint32_t m_Width = 0;
	uint32_t m_Height = 0;
	bool m_Bgra = false;

public:
	bool Pending() const { return m_Pending; }
	bool Recording() const { return Pending() && !m_Image; }
	bool SubmittedFor(size_t Image) const { return m_Image == Image; }
	std::optional<size_t> SubmittedImage() const { return m_Image; }

	void Record(CGraphicsReadbackCompletion &&Output, uint32_t Width, uint32_t Height, bool Bgra)
	{
		dbg_assert(!Pending(), "Render target readback still pending");
		m_Output = std::move(Output);
		m_Pending = true;
		m_Width = Width;
		m_Height = Height;
		m_Bgra = Bgra;
	}

	void Submit(size_t Image)
	{
		if(Recording())
			m_Image = Image;
	}

	// 取消只解除 CPU 借用，已录制的 GPU 写入仍受原提交保护。
	void Cancel() noexcept { m_Output.Abort(); }

	void Reset() noexcept
	{
		Cancel();
		m_Pending = false;
		m_Image.reset();
	}

	template<typename TInvalidate>
	[[nodiscard]] bool Complete(size_t Image, const uint8_t *pPixels, VkDeviceSize Capacity, TInvalidate &&Invalidate)
	{
		if(!SubmittedFor(Image))
			return true;
		m_Image.reset();
		m_Pending = false;
		auto Output = std::move(m_Output);
		if(!Output)
			return true;
		if(!Invalidate() || !Output.Image() ||
			!CompleteQmVulkanRenderTargetReadback(*Output.Image(), pPixels, m_Width, m_Height, static_cast<VkDeviceSize>(m_Width) * 4, Capacity, m_Bgra, std::malloc))
		{
			Output.Abort();
			return false;
		}
		return true;
	}
};

struct SQmVulkanBackdropScissors
{
	using SRect = SBackdropRegion::SScissor;
	std::array<SRect, SBackdropRegions::MAX_REGIONS> m_aRects{};
	int m_Count = 0;

	// 向外扩展一圈以覆盖双线性取样后，原先分离的面板可能落到同一行/列。
	// 仅合并并集恰好为矩形的情况，保留非矩形交叠时捕获整图的保守路径。
	SQmVulkanBackdropScissors(const SBackdropRegions &Regions, int Width, int Height)
	{
		for(int i = 0; i < Regions.m_Count; ++i)
		{
			auto Rect = Regions.m_aRects[i].Scissor(Width, Height);
			for(int j = 0; j < m_Count;)
			{
				const auto &Other = m_aRects[j];
				const bool SameRow = Other.m_Y0 == Rect.m_Y0 && Other.m_Y1 == Rect.m_Y1;
				const bool SameColumn = Other.m_X0 == Rect.m_X0 && Other.m_X1 == Rect.m_X1;
				const auto Contains = [](const SRect &Outer, const SRect &Inner) {
					return Outer.m_X0 <= Inner.m_X0 && Outer.m_Y0 <= Inner.m_Y0 && Outer.m_X1 >= Inner.m_X1 && Outer.m_Y1 >= Inner.m_Y1;
				};
				if((SameRow && Rect.m_X0 <= Other.m_X1 && Rect.m_X1 >= Other.m_X0) ||
					(SameColumn && Rect.m_Y0 <= Other.m_Y1 && Rect.m_Y1 >= Other.m_Y0) ||
					Contains(Other, Rect) || Contains(Rect, Other))
				{
					Rect = {std::min(Rect.m_X0, Other.m_X0), std::min(Rect.m_Y0, Other.m_Y0),
						std::max(Rect.m_X1, Other.m_X1), std::max(Rect.m_Y1, Other.m_Y1)};
					for(int k = j + 1; k < m_Count; ++k)
						m_aRects[k - 1] = m_aRects[k];
					--m_Count;
					j = 0;
				}
				else
					++j;
			}
			m_aRects[m_Count++] = Rect;
		}
	}
};

struct SQmVulkanCaptureBlits
{
	std::array<VkImageBlit, SBackdropRegions::MAX_REGIONS> m_aBlits{};
	uint32_t m_Count = 1;
};

inline SQmVulkanCaptureBlits QmVulkanCaptureBlits(VkExtent2D Source, VkExtent2D Target, const SBackdropRegions &Regions)
{
	const int32_t Width = (int32_t)Target.width;
	const int32_t Height = (int32_t)Target.height;
	VkImageBlit Full{};
	Full.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
	Full.dstSubresource = Full.srcSubresource;
	Full.srcOffsets[1] = {(int32_t)Source.width, (int32_t)Source.height, 1};
	Full.dstOffsets[0] = {0, Height, 0};
	Full.dstOffsets[1] = {Width, 0, 1};

	SQmVulkanCaptureBlits Result;
	Result.m_aBlits[0] = Full;
	// 只在整倍数缩小时切分（半分辨率、四分之一等），保持与整图完全相同的采样中心和纵向翻转。
	const int32_t ScaleX = Width > 0 ? (int32_t)Source.width / Width : 0;
	const int32_t ScaleY = Height > 0 ? (int32_t)Source.height / Height : 0;
	if(Regions.m_Count == 0 || ScaleX < 2 || ScaleY < 2 || (uint32_t)(ScaleX * Width) != Source.width || (uint32_t)(ScaleY * Height) != Source.height)
		return Result;
	const SQmVulkanBackdropScissors Scissors(Regions, Width, Height);
	for(int i = 0; i < Scissors.m_Count; ++i)
	{
		const auto Rect = Scissors.m_aRects[i];
		for(int j = 0; j < i; ++j)
		{
			// 双线性边缘可能让原本分离的区域相交，不能向重叠的目标区域写入。
			const auto Other = Scissors.m_aRects[j];
			if(Rect.m_X0 < Other.m_X1 && Rect.m_X1 > Other.m_X0 && Rect.m_Y0 < Other.m_Y1 && Rect.m_Y1 > Other.m_Y0)
			{
				Result.m_aBlits[0] = Full;
				return Result;
			}
		}
		auto &Blit = Result.m_aBlits[i];
		Blit = Full;
		Blit.srcOffsets[0] = {ScaleX * Rect.m_X0, ScaleY * (Height - Rect.m_Y1), 0};
		Blit.srcOffsets[1] = {ScaleX * Rect.m_X1, ScaleY * (Height - Rect.m_Y0), 1};
		Blit.dstOffsets[0] = {Rect.m_X0, Rect.m_Y1, 0};
		Blit.dstOffsets[1] = {Rect.m_X1, Rect.m_Y0, 1};
	}
	Result.m_Count = (uint32_t)Scissors.m_Count;
	return Result;
}

inline constexpr VkImageLayout QmVulkanSwapFinalLayout(bool Headless)
{
	return Headless ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
}

inline VkImageMemoryBarrier QmVulkanResolvedSwapCaptureBarrier(VkImage SwapImage, VkImageLayout FinalLayout)
{
	VkImageMemoryBarrier Source{};
	Source.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	Source.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	Source.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	Source.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
	Source.image = SwapImage;
	Source.oldLayout = FinalLayout;
	Source.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	Source.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
	Source.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
	return Source;
}

template<typename TBarrier, typename TCopy>
void RecordQmVulkanSnapshotCopy(VkImage SwapImage, VkImageLayout FinalLayout, VkImage Snapshot, VkExtent2D Extent, bool SnapshotInitialized, TBarrier &&Barrier, TCopy &&Copy)
{
	VkImageMemoryBarrier Source = QmVulkanResolvedSwapCaptureBarrier(SwapImage, FinalLayout);
	Barrier(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, Source);

	VkImageMemoryBarrier Destination = Source;
	Destination.image = Snapshot;
	Destination.oldLayout = SnapshotInitialized ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
	Destination.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	Destination.srcAccessMask = SnapshotInitialized ? VK_ACCESS_TRANSFER_READ_BIT : 0;
	Destination.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	Barrier(SnapshotInitialized ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, Destination);

	VkImageCopy Region{};
	Region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
	Region.dstSubresource = Region.srcSubresource;
	Region.extent = {Extent.width, Extent.height, 1};
	Copy(SwapImage, Snapshot, Region);

	Destination.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	Destination.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	Destination.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	Destination.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
	Barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, Destination);
	// 无窗口帧的源图像已处于可读布局，不能切换到仅用于呈现的布局。
	if(FinalLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
		return;
	Source.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	Source.newLayout = FinalLayout;
	Source.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
	Source.dstAccessMask = 0;
	Barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, Source);
}

#endif
