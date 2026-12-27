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
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <span>
#include <utility>
#include <vector>

// 与客户端显存预算预留量一致。预算未知或余量不足时保持原来的释放策略。
inline VkCommandBufferResetFlags QmVulkanCommandBufferResetFlags(uint64_t BudgetBytes, uint64_t UsageBytes)
{
	constexpr uint64_t MINIMUM_RESERVE_BYTES = 256ULL * 1024 * 1024;
	const uint64_t ReserveBytes = std::max(BudgetBytes / 8, MINIMUM_RESERVE_BYTES);
	if(UsageBytes >= BudgetBytes || BudgetBytes - UsageBytes <= ReserveBytes)
		return VK_COMMAND_BUFFER_RESET_RELEASE_RESOURCES_BIT;
	return 0;
}

// 索引数量来自图形命令，先检查字节数和顶点编号，再向映射区直接写入两个三角形。
template<typename TMap>
bool WriteQmVulkanQuadIndices(size_t IndexCount, TMap &&Map)
{
	constexpr uint64_t MAX_QUADS = uint64_t{std::numeric_limits<uint32_t>::max()} / 4 + 1;
	if(IndexCount == 0 || IndexCount % 6 != 0 || IndexCount > std::numeric_limits<size_t>::max() / sizeof(uint32_t) ||
		IndexCount / 6 > MAX_QUADS)
		return false;
	auto *pOutput = static_cast<uint8_t *>(Map(IndexCount * sizeof(uint32_t)));
	if(!pOutput)
		return false;

	for(size_t i = 0; i < IndexCount; i += 6)
	{
		const auto Base = static_cast<uint32_t>(i / 6 * 4);
		const uint32_t aQuad[] = {Base, Base + 1, Base + 2, Base, Base + 2, Base + 3};
		std::memcpy(pOutput + i * sizeof(uint32_t), aQuad, sizeof(aQuad));
	}
	return true;
}

// 上传区间在本次 flush 之后会被清空或重写，可以把合并结果直接放回前缀。
// 同一块流式内存内的槽位按偏移递增，只有乱序的批次需要排序。
inline size_t MergeQmVulkanFlushRanges(std::span<VkMappedMemoryRange> Ranges)
{
	if(Ranges.size() <= 1)
		return !Ranges.empty() && Ranges.front().size != 0 ? 1 : 0;

	const auto Less = [](const VkMappedMemoryRange &Left, const VkMappedMemoryRange &Right) {
		if(Left.memory != Right.memory)
			return std::less<VkDeviceMemory>{}(Left.memory, Right.memory);
		if(Left.offset != Right.offset)
			return Left.offset < Right.offset;
		return Left.size < Right.size;
	};
	if(!std::is_sorted(Ranges.begin(), Ranges.end(), Less))
		std::sort(Ranges.begin(), Ranges.end(), Less);

	size_t Count = 0;
	for(size_t i = 0; i < Ranges.size(); ++i)
	{
		const auto &Range = Ranges[i];
		if(Range.size == 0)
			continue;
		if(Count != 0 && Ranges[Count - 1].memory == Range.memory)
		{
			auto &Last = Ranges[Count - 1];
			if(Last.size == VK_WHOLE_SIZE || Range.size == VK_WHOLE_SIZE)
			{
				Last.size = VK_WHOLE_SIZE;
				continue;
			}
			const VkDeviceSize End = Last.offset + Last.size;
			if(Range.offset <= End)
			{
				Last.size = std::max(End, Range.offset + Range.size) - Last.offset;
				continue;
			}
		}
		if(Count != i)
			Ranges[Count] = Range;
		++Count;
	}
	return Count;
}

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

template<typename TWaitIdle, typename TSubmit, typename TDestroy>
bool DestroyQmVulkanRenderTargetAfterUse(bool RenderingPaused, VkImage Image, TWaitIdle &&WaitIdle, TSubmit &&Submit, TDestroy &&Destroy)
{
	if(Image != VK_NULL_HANDLE && !(RenderingPaused ? WaitIdle() : Submit()))
		return false;
	Destroy();
	return true;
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
			for(size_t Y = 0; Y < Height; ++Y)
				std::memcpy(pPixels + Y * Layout.m_RowBytes, pSource + Y * Layout.m_RowPitch, Layout.m_RowBytes);
			if(SwapRedBlue)
				for(size_t Offset = 0; Offset < DataBytes; Offset += 4)
					std::swap(pPixels[Offset], pPixels[Offset + 2]);
			return true; }, std::forward<TAllocate>(Allocate), screenshot_image::EAlphaMode::PRESERVE);
	// GPU 已完成。CPU 像素分配失败时留空，由读回队列报告本次请求失败。
	return true;
}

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
	for(int i = 0; i < Regions.m_Count; ++i)
	{
		const auto Rect = Regions.m_aRects[i].Scissor(Width, Height);
		for(int j = 0; j < i; ++j)
		{
			// 双线性边缘可能让原本分离的区域相交，不能向重叠的目标区域写入。
			const auto Other = Regions.m_aRects[j].Scissor(Width, Height);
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
	Result.m_Count = (uint32_t)Regions.m_Count;
	return Result;
}

inline VkImageMemoryBarrier QmVulkanResolvedSwapCaptureBarrier(VkImage SwapImage)
{
	VkImageMemoryBarrier Source{};
	Source.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	Source.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	Source.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	Source.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
	Source.image = SwapImage;
	Source.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
	Source.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	Source.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
	Source.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
	return Source;
}

template<typename TBarrier, typename TCopy>
void RecordQmVulkanSnapshotCopy(VkImage SwapImage, VkImage Snapshot, VkExtent2D Extent, bool SnapshotInitialized, TBarrier &&Barrier, TCopy &&Copy)
{
	VkImageMemoryBarrier Source = QmVulkanResolvedSwapCaptureBarrier(SwapImage);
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
	Source.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	Source.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
	Source.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
	Source.dstAccessMask = 0;
	Barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, Source);
}

#endif
