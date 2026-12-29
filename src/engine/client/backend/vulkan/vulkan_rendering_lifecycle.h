#ifndef ENGINE_CLIENT_BACKEND_VULKAN_VULKAN_RENDERING_LIFECYCLE_H
#define ENGINE_CLIENT_BACKEND_VULKAN_VULKAN_RENDERING_LIFECYCLE_H

#include <engine/client/backend/readback_image.h>
#include <engine/client/backend/render_target_geometry.h>
#include <engine/client/graphics_threaded.h>

#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <utility>
#include <vector>

// 只跟踪同一个图形队列上成功的提交。vkQueueSubmit 的栅栏覆盖此前的命令和信号，
// 故一次成功的等待或轮询可同时结算较早的提交。窗口获取和呈现仍各自遵守原有同步。
class CQmVulkanQueueProgress
{
	uint64_t m_Submitted = 0;
	uint64_t m_Completed = 0;

public:
	[[nodiscard]] uint64_t Submitted() { return ++m_Submitted; }
	[[nodiscard]] bool Complete(uint64_t Submission) const { return Submission <= m_Completed; }
	void MarkIdle() { m_Completed = m_Submitted; }

	// 在呈现或取得图像之后，目标帧常常已完成。只对尚未完成的提交进阻塞等待，
	// 同一队列更晚的提交已确认时连驱动查询也跳过。
	template<typename TPoll, typename TWait>
	[[nodiscard]] VkResult Retire(uint64_t Submission, TPoll &&Poll, TWait &&Wait)
	{
		return Observe(Submission, [&] {
			const VkResult State = Poll();
			return State == VK_NOT_READY ? Wait() : State;
		});
	}

	template<typename TObserve>
	[[nodiscard]] VkResult Observe(uint64_t Submission, TObserve &&ObserveFence)
	{
		if(Complete(Submission))
			return VK_SUCCESS;
		const VkResult Result = ObserveFence();
		if(Result == VK_SUCCESS)
			m_Completed = Submission;
		return Result;
	}
};

// 暂停期间仍需按序执行资源变更。仅这些命令会复用上传页或修改等待销毁的资源。
inline bool QmVulkanChangesResources(unsigned Command)
{
	using T = CCommandBuffer;
	switch(Command)
	{
	case T::CMD_TEXTURE_CREATE:
	case T::CMD_TEXTURE_UPDATE:
	case T::CMD_TEXTURE_DESTROY:
	case T::CMD_TEXT_TEXTURES_CREATE:
	case T::CMD_TEXT_TEXTURE_UPDATE:
	case T::CMD_TEXT_TEXTURES_DESTROY:
	case T::CMD_CREATE_BUFFER_OBJECT:
	case T::CMD_RECREATE_BUFFER_OBJECT:
	case T::CMD_UPDATE_BUFFER_OBJECT:
	case T::CMD_DELETE_BUFFER_OBJECT:
	case T::CMD_CREATE_BUFFER_CONTAINER:
	case T::CMD_UPDATE_BUFFER_CONTAINER:
	case T::CMD_DELETE_BUFFER_CONTAINER:
	case T::CMD_INDICES_REQUIRED_NUM_NOTIFY:
	case T::CMD_RENDER_TARGET_CREATE:
	case T::CMD_RENDER_TARGET_DESTROY:
	case T::CMD_CREATE_MESH_3D:
	case T::CMD_DELETE_MESH_3D:
		return true;
	default:
		return false;
	}
}

enum class EQmVulkanTargetSample
{
	SKIP,
	READY,
	TRANSITION,
};

// 只读附件可以像普通贴图一样交给录制线程。正在写入的附件不能同时采样，
// 离屏通道内部也不能为了切换另一张图的布局而结束窗口通道。
inline EQmVulkanTargetSample QmVulkanTargetSamplePlan(int Target, int ActiveTarget, VkImageLayout Layout)
{
	if(Target < 0 || Target == ActiveTarget)
		return EQmVulkanTargetSample::SKIP;
	if(Layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
		return EQmVulkanTargetSample::READY;
	if(ActiveTarget >= 0 || Layout == VK_IMAGE_LAYOUT_UNDEFINED)
		return EQmVulkanTargetSample::SKIP;
	return EQmVulkanTargetSample::TRANSITION;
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

// 每张交换链图像只拥有自己的解析结果。外部依赖覆盖同一队列中先前提交的全屏
// 颜色输出与解析，新帧先 CLEAR；只有同一帧内的续绘才 LOAD 共享附件。
template<typename TCreate, typename TDestroy>
[[nodiscard]] VkResult CreateQmVulkanSwapFramebuffers(VkRenderPass Pass, VkExtent2D Size, VkImageView SharedSamples,
	std::span<const VkImageView> Outputs, std::vector<VkFramebuffer> &vFramebuffers, TCreate &&Create, TDestroy &&Destroy)
{
	if(Outputs.empty() || !vFramebuffers.empty())
		return VK_ERROR_INITIALIZATION_FAILED;
	try
	{
		vFramebuffers.reserve(Outputs.size());
	}
	catch(const std::bad_alloc &)
	{
		return VK_ERROR_OUT_OF_HOST_MEMORY;
	}

	std::array<VkImageView, 2> aViews{SharedSamples, VK_NULL_HANDLE};
	VkFramebufferCreateInfo Info{};
	Info.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
	Info.renderPass = Pass;
	Info.width = Size.width;
	Info.height = Size.height;
	Info.layers = 1;
	Info.attachmentCount = SharedSamples == VK_NULL_HANDLE ? 1u : 2u;
	Info.pAttachments = SharedSamples == VK_NULL_HANDLE ? &aViews[1] : aViews.data();
	for(const VkImageView Output : Outputs)
	{
		aViews[1] = Output;
		VkFramebuffer Framebuffer = VK_NULL_HANDLE;
		const VkResult Result = Create(Info, Framebuffer);
		if(Result != VK_SUCCESS)
		{
			// 失败时驱动输出未定义，不把它交给销毁路径。重建重试前归还所有成功项。
			for(const VkFramebuffer Previous : vFramebuffers)
				Destroy(Previous);
			vFramebuffers.clear();
			return Result;
		}
		vFramebuffers.push_back(Framebuffer);
	}
	return VK_SUCCESS;
}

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

// 逻辑请求的尺寸、采样数和深度需求可跨窗口存活。物理附件只与当前可用通道匹配。
struct SQmVulkanTargetFormat
{
	VkFormat m_Color = VK_FORMAT_UNDEFINED;
	VkFormat m_Depth = VK_FORMAT_UNDEFINED;
	VkSampleCountFlagBits m_Samples = VK_SAMPLE_COUNT_1_BIT;

	bool HasDepth() const { return m_Depth != VK_FORMAT_UNDEFINED; }
	bool Multisampled() const { return m_Samples != VK_SAMPLE_COUNT_1_BIT; }
	// 同一轮交换链只有一套格式和多采样数。通道重建时一并释放所有变体。
	size_t PipelineIndex() const { return (HasDepth() ? 2u : 0u) + (Multisampled() ? 1u : 0u); }
	bool operator==(const SQmVulkanTargetFormat &) const = default;

	static SQmVulkanTargetFormat Select(int RequestedSamples, bool RequestedDepth, VkSampleCountFlagBits Samples,
		VkFormat Readback, VkFormat Surface, VkFormat Depth, bool ColorMsaaAvailable, bool DepthMsaaAvailable)
	{
		const bool WithDepth = RequestedDepth && Depth != VK_FORMAT_UNDEFINED;
		const bool Msaa = RequestedSamples > 1 && Samples != VK_SAMPLE_COUNT_1_BIT &&
				  (WithDepth ? DepthMsaaAvailable : ColorMsaaAvailable);
		return {Msaa ? Surface : Readback, WithDepth ? Depth : VK_FORMAT_UNDEFINED, Msaa ? Samples : VK_SAMPLE_COUNT_1_BIT};
	}
};

// 换链后保留上一幅可采样的图，直到调用方真正要覆盖它。暂停期间尚无附件的请求也从此处恢复。
template<typename TTarget, typename TRetire, typename TCreate>
bool PrepareQmVulkanTargetWrite(TTarget &Target, int Id, SQmVulkanTargetFormat Format, TRetire Retire, TCreate Create)
{
	if(Target.m_Width == 0 || Target.m_Height == 0)
		return false;
	if(Target.m_Framebuffer != VK_NULL_HANDLE && Target.m_Attachments == Format)
		return true;

	// 退休会清空槽位。先取出创建参数，不保存驱动对象地址。
	CCommandBuffer::SCommand_RenderTarget_Create Request;
	Request.m_TargetId = Id;
	Request.m_Width = static_cast<int>(Target.m_Width);
	Request.m_Height = static_cast<int>(Target.m_Height);
	Request.m_SampleCount = Target.m_RequestedSamples;
	Request.m_WithDepth = Target.m_RequestedDepth;
	return Retire(Target) && Create(Request);
}

// 目标表可以扩容、回收和复用编号。记录通道真正使用的裁剪空间和附件，普通绘制不用再查目标表。
struct SQmVulkanTargetPass
{
	int m_Id = -1;
	bool m_Multisampled = false;
	VkRect2D m_Area{};
	render_target_geometry::SClipSpace m_ClipSpace{};

	explicit operator bool() const { return m_Id >= 0; }

	// 多采样颜色通道复用窗口管线，需要完全一致的子通道依赖。只在通道结束后转换 resolve 图。
	// 单采样和带深度的专用通道在各自的 render pass 内完成布局转换。
	static VkImageLayout FinalLayout(bool Multisampled, bool Depth)
	{
		return Multisampled && !Depth ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	}

	VkRect2D ClearArea(VkExtent2D Window, std::array<float, 4> &aWindowColor, std::array<float, 4> aColor, bool Force) const
	{
		// 每次离屏 Begin 都会重新加载附件。同色也不能复用窗口的清屏结果或改变下一帧窗口底色。
		if(*this)
			return m_Area;
		if(!Force)
		{
			if(aWindowColor == aColor)
				return {};
			aWindowColor = aColor;
		}
		return {{0, 0}, Window};
	}
};

template<typename TPipeline>
TPipeline &SelectQmVulkanPipeline(const SQmVulkanTargetPass &Pass, TPipeline &SwapPipeline, TPipeline &TargetPipeline)
{
	// 普通管线的第二个槽位只供单采样目标使用。专用管线直接放在第一个槽位。
	return Pass && !Pass.m_Multisampled && TargetPipeline != TPipeline{} ? TargetPipeline : SwapPipeline;
}

template<typename TCreate>
VkResult CreateQmVulkanGraphicsPipelines(const VkGraphicsPipelineCreateInfo &Info, VkRenderPass TargetPass, VkPipeline &Pipeline, VkPipeline &TargetPipeline, TCreate &&Create)
{
	VkResult Result = Create(Info, Pipeline);
	if(Result != VK_SUCCESS || TargetPass == VK_NULL_HANDLE)
		return Result;
	// 第二个槽位复用布局和 shader，单采样附件不能继承交换链的 MSAA。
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

// 每个交换链图像的每个录制线程独占一个池。切换离屏目标只消费当前段，
// 已写入主命令缓冲的段在提交栅栏完成前不能被重置。
class CQmVulkanRecordingLane
{
	VkCommandPool m_Pool = VK_NULL_HANDLE;
	std::vector<VkCommandBuffer> m_vBuffers;
	VkCommandBuffer m_Pending = VK_NULL_HANDLE;
	size_t m_Next = 0;
	bool m_NeedsReset = false;
	unsigned m_UnderusedFrames = 0;

public:
	VkCommandBuffer Pending() const { return m_Pending; }
	VkCommandBuffer Consume() { return std::exchange(m_Pending, VkCommandBuffer{}); }

	template<typename TCreate, typename TReset, typename TAllocate, typename TBegin>
	[[nodiscard]] VkCommandBuffer *GetOrBegin(TCreate &&Create, TReset &&Reset, TAllocate &&Allocate, TBegin &&Begin)
	{
		if(m_Pending != VK_NULL_HANDLE)
			return &m_Pending;

		if(m_Pool == VK_NULL_HANDLE)
		{
			VkCommandPool Pool = VK_NULL_HANDLE;
			if(!Create(Pool))
				return nullptr;
			m_Pool = Pool;
		}
		// 整池重置只发生在实际再次录制时。休眠线程和空白帧不调用驱动。
		if(m_NeedsReset)
		{
			if(!Reset(m_Pool))
				return nullptr;
			m_NeedsReset = false;
		}
		if(m_Next == m_vBuffers.size())
		{
			// 先保证句柄有落点，避免分配容器失败后遗留单个设备对象。
			m_vBuffers.emplace_back();
			if(!Allocate(m_Pool, m_vBuffers.back()))
			{
				m_vBuffers.pop_back();
				return nullptr;
			}
		}
		const auto Buffer = m_vBuffers[m_Next++];
		if(!Begin(Buffer))
			return nullptr;
		m_Pending = Buffer;
		return &m_Pending;
	}

	template<typename TDestroy>
	void Release(TDestroy &&Destroy)
	{
		if(m_Pool != VK_NULL_HANDLE)
			Destroy(std::exchange(m_Pool, VkCommandPool{}));
		m_vBuffers.clear();
		m_NeedsReset = false;
		m_UnderusedFrames = 0;
		m_Pending = VK_NULL_HANDLE;
		m_Next = 0;
	}

	template<typename TDestroy>
	void Retire(TDestroy &&Destroy)
	{
		if(m_Pool == VK_NULL_HANDLE)
			return;
		// 大量离屏段造成的峰值不常驻。按同一交换链槽位的回收次数计，避免频繁伸缩。
		if(m_Next == 0 || (m_vBuffers.size() > 8 && m_Next < m_vBuffers.size() / 4))
		{
			if(++m_UnderusedFrames >= 120)
			{
				Release(Destroy);
				return;
			}
		}
		else
			m_UnderusedFrames = 0;
		m_NeedsReset |= m_Next != 0;
		m_Next = 0;
		m_Pending = VK_NULL_HANDLE;
	}
};

template<typename TFree>
void FreeQmVulkanCommandBuffers(VkCommandPool Pool, std::span<VkCommandBuffer> Buffers, TFree &&Free)
{
	const auto End = std::remove(Buffers.begin(), Buffers.end(), VkCommandBuffer{});
	if(Pool != VK_NULL_HANDLE && End != Buffers.begin())
		Free(Pool, static_cast<uint32_t>(End - Buffers.begin()), Buffers.data());
	std::fill(Buffers.begin(), Buffers.end(), VkCommandBuffer{});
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

struct SQmVulkanCaptureBlits
{
	std::array<VkImageBlit, SBackdropScissors::MAX_RECTS> m_aBlits{};
	uint32_t m_Count = 0;
};

inline SQmVulkanCaptureBlits QmVulkanCaptureBlits(VkExtent2D Source, VkExtent2D Target, const SBackdropRegions &Regions)
{
	const int Height = static_cast<int>(Source.height);
	const SBackdropCapture Plan(Regions, ivec2(static_cast<int>(Source.width), Height),
		ivec2(static_cast<int>(Target.width), static_cast<int>(Target.height)));
	SQmVulkanCaptureBlits Result;
	for(int i = 0; i < Plan.m_Target.m_Count; ++i)
	{
		const auto From = Plan.SourceRect(i);
		const auto &To = Plan.m_Target.m_aRects[i];
		auto &Blit = Result.m_aBlits[i];
		Blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
		Blit.dstSubresource = Blit.srcSubresource;
		// 目标坐标沿纹理向下，源图反向裁剪，保留完整背板的纵向翻转和采样中心。
		Blit.srcOffsets[0] = {From.m_X0, Height - From.m_Y1, 0};
		Blit.srcOffsets[1] = {From.m_X1, Height - From.m_Y0, 1};
		Blit.dstOffsets[0] = {To.m_X0, To.m_Y1, 0};
		Blit.dstOffsets[1] = {To.m_X1, To.m_Y0, 1};
	}
	Result.m_Count = static_cast<uint32_t>(Plan.m_Target.m_Count);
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

inline VkBufferMemoryBarrier QmVulkanHostReadBarrier(VkBuffer Buffer, VkDeviceSize Bytes)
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

// 窗口录像与截图只输出可见视口，吸管仍以交换链物理坐标取样。
// 同帧共用映射时保留实际行距，避免强制视口使第二行开始的颜色错位。
struct SQmVulkanWindowCopy
{
	VkBufferImageCopy m_Region{};
	VkExtent2D m_Viewport{};
	size_t m_Bytes = 0;

	static std::optional<SQmVulkanWindowCopy> Plan(VkExtent2D Source, VkExtent2D Viewport, std::optional<ivec2> Pixel)
	{
		if(!Source.width || !Source.height)
			return std::nullopt;
		SQmVulkanWindowCopy Result;
		if(Pixel)
		{
			if(Pixel->x < 0 || Pixel->y < 0 || static_cast<uint32_t>(Pixel->x) >= Source.width || static_cast<uint32_t>(Pixel->y) >= Source.height)
				return std::nullopt;
			Result.m_Region.imageOffset = {Pixel->x, Pixel->y, 0};
			Source = Viewport = {1, 1};
		}
		else if(!Viewport.width || !Viewport.height || Viewport.width > Source.width || Viewport.height > Source.height)
			return std::nullopt;
		readback_image::SRgbaLayout Layout;
		if(!readback_image::GetRgbaLayout(Source.width, Source.height, static_cast<uint64_t>(Source.width) * 4, std::numeric_limits<uint64_t>::max(), Layout))
			return std::nullopt;
		Result.m_Region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
		Result.m_Region.imageExtent = {Source.width, Source.height, 1};
		Result.m_Viewport = Viewport;
		Result.m_Bytes = Layout.m_DataBytes;
		return Result;
	}

	size_t RowBytes() const { return static_cast<size_t>(m_Region.imageExtent.width) * 4; }

	std::optional<size_t> PixelOffset(ivec2 Position) const
	{
		const auto &Origin = m_Region.imageOffset;
		if(Position.x < Origin.x || Position.y < Origin.y)
			return std::nullopt;
		const size_t X = Position.x - Origin.x, Y = Position.y - Origin.y;
		if(X >= m_Region.imageExtent.width || Y >= m_Region.imageExtent.height)
			return std::nullopt;
		return Y * RowBytes() + X * 4;
	}
};

struct SQmVulkanWindowCopyBarriers
{
	VkImageMemoryBarrier m_Source;
	VkBufferMemoryBarrier m_Host;
	std::optional<VkImageMemoryBarrier> m_Restore;
};

inline SQmVulkanWindowCopyBarriers QmVulkanWindowCopyBarriers(VkImage SwapImage, VkImageLayout FinalLayout, VkBuffer Buffer, VkDeviceSize Bytes)
{
	SQmVulkanWindowCopyBarriers Result{QmVulkanResolvedSwapCaptureBarrier(SwapImage, FinalLayout), QmVulkanHostReadBarrier(Buffer, Bytes), std::nullopt};
	// 无窗口的源图像已处于可读布局，不能切换到仅用于呈现的布局。
	if(FinalLayout != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
	{
		auto &Restore = Result.m_Restore.emplace(Result.m_Source);
		Restore.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
		Restore.newLayout = FinalLayout;
		Restore.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		Restore.dstAccessMask = 0;
	}
	return Result;
}

#endif
