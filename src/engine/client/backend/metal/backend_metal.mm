#include "backend_metal.h"
#include "metal_frame_state.h"
#include "metal_gpu_completion.h"
#include "metal_render_target_state.h"
#include "metal_types.h"

#include <base/log.h>
#include <base/str.h>

#include <engine/client/backend/graphics_stream_run.h>
#include <engine/client/backend/material_indices.h>
#include <engine/client/backend/target_readback.h>
#include <engine/client/backend_sdl.h>
#include <engine/client/quad_container_render.h>
#include <engine/gfx/frame_stream.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/shared/config.h>
#if defined(CONF_VIDEORECORDER)
#include <engine/shared/video.h>
#endif
#include <engine/storage.h>

#include <SDL3/SDL_metal.h>

#define pi qmclient_carbon_pi
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#import <CoreGraphics/CoreGraphics.h>
#undef pi
#include <dispatch/dispatch.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace
{
constexpr size_t gs_MetalGpuInfoStringSize = 256;
enum class EMetalBackendState
{
	UNINITIALIZED,
	PRE_INITIALIZED,
	INITIALIZED,
	SHUTDOWN,
};

const char *MetalBackendStateName(EMetalBackendState State)
{
	switch(State)
	{
	case EMetalBackendState::UNINITIALIZED: return "uninitialized";
	case EMetalBackendState::PRE_INITIALIZED: return "pre_initialized";
	case EMetalBackendState::INITIALIZED: return "initialized";
	case EMetalBackendState::SHUTDOWN: return "shutdown";
	}
	return "unknown";
}

class CCommandProcessorFragment_Metal final : public CCommandProcessorFragment_GLBase
{
	static constexpr size_t gs_FrameSlotCount = 3;
	static constexpr size_t gs_StreamIdleBudget = gs_FrameSlotCount * 4 * 1024 * 1024;
	static constexpr size_t gs_TransientBufferPoolByteLimit = 8 * 1024 * 1024;

	struct STextureSlot
	{
		id<MTLTexture> m_Texture = nil;
		id<MTLTexture> m_TextureArray = nil;
		SMetalTextureLayout m_Layout;
		SMetalTextureLayout m_ArrayLayout;
		size_t m_Width = 0;
		size_t m_Height = 0;
		size_t m_ArraySourceWidth = 0;
		size_t m_ArraySourceHeight = 0;
		size_t m_ArrayWidth = 0;
		size_t m_ArrayHeight = 0;
		EMetalTextureFormat m_Format = EMetalTextureFormat::RGBA8;
		bool m_Is2DArray = false;
		bool m_Allocated = false;
	};

	struct SBufferSlot
	{
		id<MTLBuffer> m_Buffer = nil;
		size_t m_DataBytes = 0;
		std::array<uint64_t, gs_FrameSlotCount> m_aLastUsedFrameIds{};
		bool m_Allocated = false;
		bool m_OneTimeUse = false;
	};

	struct STransientBuffer
	{
		id<MTLBuffer> m_Buffer = nil;
		size_t m_DataBytes = 0;
	};

	struct SRetiredBuffer
	{
		STransientBuffer m_Buffer;
		SMetalBufferUsers m_Users;
		bool m_Reusable;
	};

	struct SBufferContainerSlot
	{
		int m_Stride = 0;
		int m_VertBufferBindingIndex = -1;
		std::vector<SBufferContainerInfo::SAttribute> m_vAttributes;
		bool m_Allocated = false;
	};

	struct SRenderTarget
	{
		id<MTLTexture> m_Texture = nil;
		uint32_t m_Width = 0;
		uint32_t m_Height = 0;
		size_t m_DataBytes = 0;
		bool m_Allocated = false;
	};

	struct STargetTransfer
	{
		id<MTLBuffer> m_Buffer = nil;
		const uint8_t *m_pMapped = nullptr;
		size_t m_Capacity = 0;
	};

	// 命令分片交接的是整组附件，GPU 的在途命令、顶点和读回仍由原帧槽保管。
	struct SFrameAttachments
	{
		id<MTLTexture> m_BackbufferTexture = nil;
		id<MTLTexture> m_MultiSampleTexture = nil;
		uint32_t m_BackbufferWidth = 0;
		uint32_t m_BackbufferHeight = 0;
		size_t m_BackbufferDataBytes = 0;
		uint32_t m_MultiSampleTextureWidth = 0;
		uint32_t m_MultiSampleTextureHeight = 0;
		uint32_t m_MultiSampleTextureSampleCount = 0;
		size_t m_MultiSampleTextureDataBytes = 0;
		bool m_BackbufferHasContents = false;

		void ContinueFrom(SFrameAttachments &Previous) { std::swap(*this, Previous); }
	};

	struct SFrameSlot : SFrameAttachments
	{
		id<MTLBuffer> m_VertexBuffer = nil;
		id<MTLCommandBuffer> m_CommandBuffer = nil;
		STargetTransfer m_WindowTransfer;
		uint64_t m_LastWindowCopy = 0;
		CFramePixelRequest m_PixelSample{};
		const uint8_t *m_pPixelBytes = nullptr;
		uint64_t m_FrameId = 0;
	};

	static constexpr size_t gs_LayerBase = 57;
	static constexpr unsigned gs_GridVectors = 512;
	static constexpr size_t gs_SolidBase = gs_LayerBase + 6;
	static constexpr size_t gs_TextOutline = gs_SolidBase + 3;
	static constexpr size_t gs_StreamAlignment = 256;
	static constexpr size_t gs_TextStreamBase = gs_TextOutline + 1;
	static constexpr size_t gs_TextGrid = gs_TextStreamBase + 3;
	using TPipelineStates = std::array<id<MTLRenderPipelineState>, gs_TextGrid + 1>;
	using TSdfPipelineStates = std::array<id<MTLRenderPipelineState>, static_cast<size_t>(EMetalBlendMode::ADDITIVE) + 1>;

	EMetalBackendState m_State = EMetalBackendState::UNINITIALIZED;
	uint64_t m_FrameId = 0;
	SDL_MetalView m_MetalView = nullptr;
	void *m_pLayer = nullptr;
	SDL_Window *m_pWindow = nullptr;
	bool m_VSync = true;
	id<MTLDevice> m_Device = nil;
	id<MTLCommandQueue> m_CommandQueue = nil;
	id<MTLBuffer> m_QuadIndexBuffer = nil;
	id<MTLBuffer> m_MaterialIndexBuffer = nil;
	size_t m_QuadIndexCount = 0;
	id<MTLLibrary> m_ShaderLibrary = nil;
	TPipelineStates m_aPipelineStates{};
	TPipelineStates m_aMultiSamplePipelineStates{};
	TSdfPipelineStates m_aMediaIslandSdfPipelines{};
	TSdfPipelineStates m_aRoundedRectSdfPipelines{};
	TSdfPipelineStates m_aRoundedRectTexturePipelines{};
	TSdfPipelineStates m_aMultiSampleMediaIslandSdfPipelines{};
	TSdfPipelineStates m_aMultiSampleRoundedRectSdfPipelines{};
	TSdfPipelineStates m_aMultiSampleRoundedRectTexturePipelines{};
	TSdfPipelineStates m_aProceduralRingPipelines{};
	TSdfPipelineStates m_aMultiSampleProceduralRingPipelines{};
	TSdfPipelineStates m_aProceduralEntityPipelines{};
	TSdfPipelineStates m_aMultiSampleProceduralEntityPipelines{};
	id<MTLRenderPipelineState> m_GaussianBlurPipeline = nil;
	id<MTLSamplerState> m_RepeatSampler = nil;
	id<MTLSamplerState> m_ClampSampler = nil;
	// 图块数组不依赖自动生成的 mip 级。部分 macOS/Metal 设备在数组纹理
	// 上传与异步 mip 生成交错时会短暂读到未初始化的高 mip 级，低 Zoom 下
	// 表现为整片黑屏，因此使用独立的非 mip sampler。
	id<MTLSamplerState> m_TileRepeatSampler = nil;
	id<MTLSamplerState> m_TileClampSampler = nil;
	std::array<SFrameSlot, gs_FrameSlotCount> m_aFrameSlots{};
	CGraphicsTargetReadbacks<STargetTransfer> m_TargetReadbacks;
	// 归还后与原帧槽解耦。按常见的顶点长度分桶，容量上限覆盖全部槽位。
	std::array<std::vector<STransientBuffer>, 16> m_aTransientBuffers{};
	std::vector<SRetiredBuffer> m_vRetiredBuffers;
	size_t m_TransientBufferPoolBytes = 0;
	CMetalFrameState m_FrameState{gs_FrameSlotCount};
	graphics_memory::CFrameOverlap m_FrameOverlap;
	size_t m_CurrentFrameSlot = 0;
	id<MTLCommandBuffer> m_CurrentCommandBuffer = nil;
	id<MTLRenderCommandEncoder> m_CurrentRenderEncoder = nil;
	id<MTLBlitCommandEncoder> m_CurrentBlitEncoder = nil;
	id<CAMetalDrawable> m_CurrentDrawable = nil;
	MTLScissorRect m_BoundScissorRect{};
	bool m_HasBoundScissorRect = false;
	std::optional<size_t> m_LastPresentedSlot;
	id<MTLCommandBuffer> m_LastPresentedCommandBuffer = nil;
	uint32_t m_LastPresentedReadbackWidth = 0;
	uint32_t m_LastPresentedReadbackHeight = 0;
	size_t m_LastPresentedReadbackRowBytes = 0;
	CMetalGpuCompletion m_GpuCompletion;
	std::atomic<int> m_LastCommandId = -1;
	SBackendCapabilities *m_pCapabilities = nullptr;
	IStorage *m_pStorage = nullptr;
	bool m_CommandBufferCommitted = false;
	bool m_ContinuesOnOverlay = false;
	// 仅命令缓冲区容量切分（非 present）时，下一段才能继续加载当前 backbuffer。
	// present 尝试失败也会保留旧内容用于诊断，但不能把它当作下一逻辑帧的起点。
	bool m_BackbufferContinuationPending = false;
	bool m_RenderEncoderStarted = false;
	bool m_SkipCurrentFrame = false;
	uint32_t m_MultiSamplingCount = 0;
	CMetalRenderTargetState m_RenderTargetState;
	uint32_t m_DrawableWidth = 0;
	uint32_t m_DrawableHeight = 0;
	uint32_t m_ViewportX = 0;
	uint32_t m_ViewportY = 0;
	uint32_t m_ViewportWidth = 0;
	uint32_t m_ViewportHeight = 0;
	struct SStreamPage
	{
		id<MTLBuffer> m_Buffer = nil;
		std::atomic<uint64_t> *m_pUsage = nullptr;
		size_t m_Bytes = 0;

		SStreamPage() = default;
		SStreamPage(const SStreamPage &) = delete;
		SStreamPage &operator=(const SStreamPage &) = delete;
		~SStreamPage()
		{
			ReleaseMetalObject(m_Buffer);
			if(m_pUsage)
				m_pUsage->fetch_sub(m_Bytes, std::memory_order_relaxed);
		}
	};
	// 几何页和上传页按同一命令缓冲交付。两者分开计费，短时的大图上传不挤占常用几何页。
	struct SFrameMemory
	{
		graphics_memory::CFrameStream<SStreamPage> m_Geometry{gs_FrameSlotCount, gs_StreamIdleBudget};
		graphics_memory::CFrameStream<SStreamPage> m_Upload{gs_FrameSlotCount, 8 * 1024 * 1024};

		void Submit(size_t Slot, uint64_t Frame)
		{
			m_Geometry.Submit(Slot, Frame);
			m_Upload.Submit(Slot, Frame);
		}

		void Complete(size_t Slot)
		{
			m_Geometry.Complete(Slot);
			m_Upload.Complete(Slot);
		}

		void DiscardRecording()
		{
			m_Geometry.DiscardRecording();
			m_Upload.DiscardRecording();
		}
	};
	std::optional<SFrameMemory> m_FrameMemory;
	CGraphicsStreamRun m_StreamRun;
	// 两个借用可能来自不同页。页由帧槽保管，新的连续段总是重新绑定。
	__unsafe_unretained id<MTLBuffer> m_StreamVertices = nil;
	__unsafe_unretained id<MTLBuffer> m_StreamUniforms = nil;
	size_t m_StreamVertexOffset = 0;
	size_t m_StreamUniformOffset = 0;
	CGraphicsStreamRun::SProjection m_StreamProjection{};
	size_t m_BufferMemoryBytes = 0;
	std::vector<STextureSlot> m_vTextureSlots;
	std::vector<SBufferSlot> m_vBufferSlots;
	std::vector<SBufferContainerSlot> m_vBufferContainers;
	std::vector<SRenderTarget> m_vRenderTargets;
	// 无 VSync 时最后一次成功 present 的时间，用于按刷新周期节流呈现。
	std::chrono::nanoseconds m_LastPresentTimeNs = std::chrono::nanoseconds::zero();
	// 无 VSync 时的呈现节奏锚点：每次 present 的目标呈现时刻（vsync 序列估计）。
	std::chrono::nanoseconds m_NextPresentTimeNs = std::chrono::nanoseconds::zero();
	// 主显示器实际刷新率（Hz），用于 present 节流；0 表示未知。
	int m_PresentRefreshRateHz = 0;
	bool m_MetalPerfEnabled = false;
	uint32_t m_MetalPerfFrameCount = 0;
	uint64_t m_MetalPerfCommandBufferCount = 0;
	uint64_t m_MetalPerfEstimatedRenderCalls = 0;
	uint64_t m_MetalPerfEncoderCount = 0;
	uint64_t m_MetalPerfRenderEncoderCount = 0;
	uint64_t m_MetalPerfBlitEncoderCount = 0;
	uint64_t m_MetalPerfUploadInterruptCount = 0;
	uint64_t m_MetalPerfClearCount = 0;
	uint64_t m_MetalPerfRenderTargetSwitchCount = 0;
	uint64_t m_MetalPerfFrameSlotWaitCount = 0;
	uint64_t m_MetalPerfDrawableAcquireCount = 0;
	uint64_t m_MetalPerfDrawableUnavailableCount = 0;
	uint64_t m_MetalPerfDrawableAcquireOver16MsCount = 0;
	uint64_t m_MetalPerfDrawableAcquireOver33MsCount = 0;
	uint64_t m_MetalPerfDrawableAcquireOver100MsCount = 0;
	uint64_t m_MetalPerfGpuCompletionWaitCount = 0;
	double m_MetalPerfFrameSlotWaitMs = 0.0;
	double m_MetalPerfDrawableAcquireMs = 0.0;
	double m_MetalPerfDrawableAcquireMaxMs = 0.0;
	double m_MetalPerfGpuCompletionWaitMs = 0.0;
	uint64_t m_MetalPerfUploadBytes = 0;
	uint64_t m_MetalPerfReadbackBytes = 0;
	uint64_t m_MetalPerfTextureCreateCount = 0;
	uint64_t m_MetalPerfTextureCreateBytes = 0;
	uint64_t m_MetalPerfBufferCreateCount = 0;
	uint64_t m_MetalPerfBufferCreateBytes = 0;
	uint64_t m_MetalPerfBufferReuseCount = 0;
	uint64_t m_MetalPerfBufferReuseBytes = 0;
	uint64_t m_MetalPerfTransientPoolReuseCount = 0;
	uint64_t m_MetalPerfTransientPoolReuseBytes = 0;
	double m_MetalPerfCommandProcessingMs = 0.0;
	double m_MetalPerfCommandProcessingMaxMs = 0.0;
	std::chrono::nanoseconds m_MetalPerfFrameStart = std::chrono::nanoseconds::zero();
	// Metal completion handler 不在图形线程执行，GPU timing 单独同步，避免与采样日志竞争。
	std::atomic<uint64_t> m_MetalPerfGeneration{0};
	std::mutex m_MetalPerfGpuTimingMutex;
	uint64_t m_MetalPerfGpuTimingGeneration = 0;
	uint64_t m_MetalPerfGpuExecutionCount = 0;
	uint64_t m_MetalPerfGpuExecutionUnavailableCount = 0;
	double m_MetalPerfGpuExecutionMs = 0.0;
	double m_MetalPerfGpuExecutionMaxMs = 0.0;
	int m_MetalPerfRequestedRenderThreads = 1;
	unsigned int m_RequiredIndicesNum = 0;
	std::atomic<uint64_t> *m_pTextureMemoryUsage = nullptr;
	std::atomic<uint64_t> *m_pBufferMemoryUsage = nullptr;
	std::atomic<uint64_t> *m_pStreamMemoryUsage = nullptr;
	std::atomic<uint64_t> *m_pStagingMemoryUsage = nullptr;
	char *m_pVendorString = nullptr;
	char *m_pVersionString = nullptr;
	char *m_pRendererString = nullptr;
	TTwGraphicsGpuList *m_pGpuList = nullptr;

	void ResetMetalPerfStats()
	{
		m_MetalPerfFrameCount = 0;
		m_MetalPerfCommandBufferCount = 0;
		m_MetalPerfEstimatedRenderCalls = 0;
		m_MetalPerfEncoderCount = 0;
		m_MetalPerfRenderEncoderCount = 0;
		m_MetalPerfBlitEncoderCount = 0;
		m_MetalPerfUploadInterruptCount = 0;
		m_MetalPerfClearCount = 0;
		m_MetalPerfRenderTargetSwitchCount = 0;
		m_MetalPerfFrameSlotWaitCount = 0;
		m_MetalPerfDrawableAcquireCount = 0;
		m_MetalPerfDrawableUnavailableCount = 0;
		m_MetalPerfDrawableAcquireOver16MsCount = 0;
		m_MetalPerfDrawableAcquireOver33MsCount = 0;
		m_MetalPerfDrawableAcquireOver100MsCount = 0;
		m_MetalPerfGpuCompletionWaitCount = 0;
		m_MetalPerfFrameSlotWaitMs = 0.0;
		m_MetalPerfDrawableAcquireMs = 0.0;
		m_MetalPerfDrawableAcquireMaxMs = 0.0;
		m_MetalPerfGpuCompletionWaitMs = 0.0;
		m_MetalPerfUploadBytes = 0;
		m_MetalPerfReadbackBytes = 0;
		m_MetalPerfTextureCreateCount = 0;
		m_MetalPerfTextureCreateBytes = 0;
		m_MetalPerfBufferCreateCount = 0;
		m_MetalPerfBufferCreateBytes = 0;
		m_MetalPerfBufferReuseCount = 0;
		m_MetalPerfBufferReuseBytes = 0;
		m_MetalPerfTransientPoolReuseCount = 0;
		m_MetalPerfTransientPoolReuseBytes = 0;
		m_MetalPerfCommandProcessingMs = 0.0;
		m_MetalPerfCommandProcessingMaxMs = 0.0;
		m_MetalPerfFrameStart = std::chrono::nanoseconds::zero();
	}

	void ClearMetalGpuTimingStats(uint64_t Generation)
	{
		std::lock_guard<std::mutex> Lock(m_MetalPerfGpuTimingMutex);
		m_MetalPerfGpuTimingGeneration = Generation;
		m_MetalPerfGpuExecutionCount = 0;
		m_MetalPerfGpuExecutionUnavailableCount = 0;
		m_MetalPerfGpuExecutionMs = 0.0;
		m_MetalPerfGpuExecutionMaxMs = 0.0;
	}

	void RecordMetalGpuExecutionTiming(id<MTLCommandBuffer> Buffer, uint64_t Generation)
	{
		if(m_MetalPerfGeneration.load(std::memory_order_acquire) != Generation)
			return;
		const CFTimeInterval GpuStartTime = Buffer.GPUStartTime;
		const CFTimeInterval GpuEndTime = Buffer.GPUEndTime;
		std::lock_guard<std::mutex> Lock(m_MetalPerfGpuTimingMutex);
		if(m_MetalPerfGpuTimingGeneration != Generation)
			return;
		if(GpuStartTime <= 0.0 || GpuEndTime < GpuStartTime)
		{
			++m_MetalPerfGpuExecutionUnavailableCount;
			return;
		}
		const double GpuExecutionMs = (GpuEndTime - GpuStartTime) * 1000.0;
		++m_MetalPerfGpuExecutionCount;
		m_MetalPerfGpuExecutionMs += GpuExecutionMs;
		m_MetalPerfGpuExecutionMaxMs = std::max(m_MetalPerfGpuExecutionMaxMs, GpuExecutionMs);
	}

	void TakeMetalGpuTimingStats(uint64_t &ExecutionCount, double &ExecutionMs, double &ExecutionMaxMs, uint64_t &UnavailableCount)
	{
		std::lock_guard<std::mutex> Lock(m_MetalPerfGpuTimingMutex);
		ExecutionCount = m_MetalPerfGpuExecutionCount;
		ExecutionMs = m_MetalPerfGpuExecutionMs;
		ExecutionMaxMs = m_MetalPerfGpuExecutionMaxMs;
		UnavailableCount = m_MetalPerfGpuExecutionUnavailableCount;
		m_MetalPerfGpuExecutionCount = 0;
		m_MetalPerfGpuExecutionUnavailableCount = 0;
		m_MetalPerfGpuExecutionMs = 0.0;
		m_MetalPerfGpuExecutionMaxMs = 0.0;
	}

	void MaybeLogMetalPerfStats()
	{
		if(!m_MetalPerfEnabled || m_MetalPerfFrameCount != 120)
			return;
		uint64_t GpuExecutionCount = 0;
		uint64_t GpuExecutionUnavailableCount = 0;
		double GpuExecutionMs = 0.0;
		double GpuExecutionMaxMs = 0.0;
		TakeMetalGpuTimingStats(GpuExecutionCount, GpuExecutionMs, GpuExecutionMaxMs, GpuExecutionUnavailableCount);
		CAMetalLayer *pLayer = m_pLayer != nullptr ? (__bridge CAMetalLayer *)m_pLayer : nil;
		int DisplaySync = 0;
#if defined(CONF_PLATFORM_MACOS)
		DisplaySync = pLayer != nil && pLayer.displaySyncEnabled ? 1 : 0;
#endif
		const int AllowsNextDrawableTimeout = pLayer != nil && pLayer.allowsNextDrawableTimeout ? 1 : 0;
		const unsigned long MaxDrawables = pLayer != nil ? static_cast<unsigned long>(pLayer.maximumDrawableCount) : 0;
		const int PresentsWithTransaction = pLayer != nil && pLayer.presentsWithTransaction ? 1 : 0;
		dbg_msg("perf/macos_metal", "event=frame_sample sample_frames=%u command_buffers=%llu render_calls=%llu encoders=%llu render_encoders=%llu blit_encoders=%llu upload_interrupts=%llu clears=%llu rt_switches=%llu command_processing_ms_sum=%.3f command_processing_ms_max=%.3f requested_render_threads=%d actual_render_threads=1 frame_slot_wait_count=%llu frame_slot_wait_ms_sum=%.3f drawable_acquire_count=%llu drawable_acquire_ms_sum=%.3f drawable_acquire_ms_max=%.3f drawable_acquire_over_16ms_count=%llu drawable_acquire_over_33ms_count=%llu drawable_acquire_over_100ms_count=%llu drawable_unavailable_count=%llu gpu_completion_wait_count=%llu gpu_completion_wait_ms_sum=%.3f gpu_execution_count=%llu gpu_execution_ms_sum=%.3f gpu_execution_ms_max=%.3f gpu_execution_unavailable_count=%llu upload_bytes=%llu readback_bytes=%llu texture_create_count=%llu texture_create_bytes=%llu buffer_create_count=%llu buffer_create_bytes=%llu buffer_reuse_count=%llu buffer_reuse_bytes=%llu transient_pool_reuse_count=%llu transient_pool_reuse_bytes=%llu display_sync=%d allows_next_drawable_timeout=%d max_drawables=%lu presents_with_transaction=%d",
			m_MetalPerfFrameCount, (unsigned long long)m_MetalPerfCommandBufferCount, (unsigned long long)m_MetalPerfEstimatedRenderCalls, (unsigned long long)m_MetalPerfEncoderCount, (unsigned long long)m_MetalPerfRenderEncoderCount, (unsigned long long)m_MetalPerfBlitEncoderCount, (unsigned long long)m_MetalPerfUploadInterruptCount, (unsigned long long)m_MetalPerfClearCount, (unsigned long long)m_MetalPerfRenderTargetSwitchCount, m_MetalPerfCommandProcessingMs, m_MetalPerfCommandProcessingMaxMs, m_MetalPerfRequestedRenderThreads, (unsigned long long)m_MetalPerfFrameSlotWaitCount, m_MetalPerfFrameSlotWaitMs, (unsigned long long)m_MetalPerfDrawableAcquireCount, m_MetalPerfDrawableAcquireMs, m_MetalPerfDrawableAcquireMaxMs, (unsigned long long)m_MetalPerfDrawableAcquireOver16MsCount, (unsigned long long)m_MetalPerfDrawableAcquireOver33MsCount, (unsigned long long)m_MetalPerfDrawableAcquireOver100MsCount, (unsigned long long)m_MetalPerfDrawableUnavailableCount, (unsigned long long)m_MetalPerfGpuCompletionWaitCount, m_MetalPerfGpuCompletionWaitMs, (unsigned long long)GpuExecutionCount, GpuExecutionMs, GpuExecutionMaxMs, (unsigned long long)GpuExecutionUnavailableCount, (unsigned long long)m_MetalPerfUploadBytes, (unsigned long long)m_MetalPerfReadbackBytes, (unsigned long long)m_MetalPerfTextureCreateCount, (unsigned long long)m_MetalPerfTextureCreateBytes, (unsigned long long)m_MetalPerfBufferCreateCount, (unsigned long long)m_MetalPerfBufferCreateBytes, (unsigned long long)m_MetalPerfBufferReuseCount, (unsigned long long)m_MetalPerfBufferReuseBytes, (unsigned long long)m_MetalPerfTransientPoolReuseCount, (unsigned long long)m_MetalPerfTransientPoolReuseBytes, DisplaySync, AllowsNextDrawableTimeout, MaxDrawables, PresentsWithTransaction);
		ResetMetalPerfStats();
	}

	void SetDevice(id<MTLDevice> Device)
	{
#if !__has_feature(objc_arc)
		[m_Device release];
		m_Device = [Device retain];
#else
		m_Device = Device;
#endif
	}

	void ReleaseDevice()
	{
#if !__has_feature(objc_arc)
		[m_Device release];
#endif
		m_Device = nil;
	}

	static void ReleaseMetalObject(id Object)
	{
#if !__has_feature(objc_arc)
		[Object release];
#else
		(void)Object;
#endif
	}

	static id RetainMetalObject(id Object)
	{
#if !__has_feature(objc_arc)
		return [Object retain];
#else
		return Object;
#endif
	}

	static bool ScissorRectsEqual(const MTLScissorRect &Left, const MTLScissorRect &Right)
	{
		return Left.x == Right.x && Left.y == Right.y && Left.width == Right.width && Left.height == Right.height;
	}

	void ReleaseCommandQueue()
	{
		ReleaseMetalObject(m_CommandQueue);
		m_CommandQueue = nil;
	}

	static size_t PipelineIndex(bool Textured, bool Text, EMetalBlendMode BlendMode)
	{
		return (Text ? 9 : (Textured ? 3 : 0)) + static_cast<size_t>(BlendMode);
	}

	static size_t TilePipelineIndex(bool Textured, bool Border, EMetalBlendMode BlendMode)
	{
		return 18 + (static_cast<size_t>(Border) * 2 + static_cast<size_t>(Textured)) * 3 + static_cast<size_t>(BlendMode);
	}

	static size_t QuadPipelineIndex(bool Textured, bool Grouped, EMetalBlendMode BlendMode)
	{
		return 30 + (static_cast<size_t>(Grouped) * 2 + static_cast<size_t>(Textured)) * 3 + static_cast<size_t>(BlendMode);
	}

	static size_t QuadContainerExPipelineIndex(bool Textured, EMetalBlendMode BlendMode)
	{
		return 42 + static_cast<size_t>(Textured) * 3 + static_cast<size_t>(BlendMode);
	}

	static size_t SpriteMultiplePipelineIndex(bool Textured, EMetalBlendMode BlendMode)
	{
		return 48 + static_cast<size_t>(Textured) * 3 + static_cast<size_t>(BlendMode);
	}

	static size_t TextureArrayPipelineIndex(EMetalBlendMode BlendMode)
	{
		return 54 + static_cast<size_t>(BlendMode);
	}

	static size_t LayerPipelineIndex(bool Grid, EMetalBlendMode BlendMode)
	{
		return gs_LayerBase + (Grid ? 3 : 0) + static_cast<size_t>(BlendMode);
	}

	static bool HasLayerPipelines(const TPipelineStates &States)
	{
		for(size_t i = gs_LayerBase; i < gs_SolidBase; ++i)
			if(States[i] == nil)
				return false;
		return true;
	}

	static bool HasSolidPipelines(const TPipelineStates &States)
	{
		for(size_t i = gs_SolidBase; i < gs_TextOutline; ++i)
			if(States[i] == nil)
				return false;
		return true;
	}

	void PublishTextCapabilities()
	{
		// 单采样离屏目标和窗口都能接受同一份命令时才发布。切换采样数会在前端同步刷新。
		const auto Ready = [this](size_t Slot) {
			return m_aPipelineStates[Slot] != nil && (m_MultiSamplingCount == 0 || m_aMultiSamplePipelineStates[Slot] != nil);
		};
		m_pCapabilities->m_TextOutlines = Ready(gs_TextOutline);
		m_pCapabilities->m_TextStream = Ready(gs_TextStreamBase) && Ready(gs_TextStreamBase + 1) && Ready(gs_TextStreamBase + 2);
		m_pCapabilities->m_TextGridVectors = m_MaterialIndexBuffer != nil && Ready(gs_TextGrid) ? STextGridView::MAX_VECTORS : 0;
	}

	static bool MetalArraySourceDimensions(size_t SourceWidth, size_t SourceHeight, size_t &ArraySourceWidth, size_t &ArraySourceHeight)
	{
		if(SourceWidth == 0 || SourceHeight == 0 || SourceWidth > static_cast<size_t>(std::numeric_limits<int>::max()) || SourceHeight > static_cast<size_t>(std::numeric_limits<int>::max()))
			return false;
		ArraySourceWidth = SourceWidth;
		ArraySourceHeight = SourceHeight;
		if(ArraySourceWidth % 16 == 0 && ArraySourceHeight % 16 == 0)
			return true;
		// 图集必须按 16x16 tile 切片。向上补齐而不是向下取幂，避免
		// 非整除尺寸的尾部 tile 被裁掉后在低 Zoom 时显示为黑块。
		if(SourceWidth > std::numeric_limits<size_t>::max() - 15 || SourceHeight > std::numeric_limits<size_t>::max() - 15)
			return false;
		ArraySourceWidth = ((SourceWidth + 15) / 16) * 16;
		ArraySourceHeight = ((SourceHeight + 15) / 16) * 16;
		if(ArraySourceWidth > static_cast<size_t>(std::numeric_limits<int>::max()) || ArraySourceHeight > static_cast<size_t>(std::numeric_limits<int>::max()))
			return false;
		return ArraySourceWidth % 16 == 0 && ArraySourceHeight % 16 == 0;
	}

	id<MTLRenderPipelineState> CurrentPipeline(size_t Index) const
	{
		const TPipelineStates &Pipelines = m_RenderTargetState.IsActive() || m_MultiSamplingCount == 0 ? m_aPipelineStates : m_aMultiSamplePipelineStates;
		return Index < Pipelines.size() ? Pipelines[Index] : nil;
	}

	uint32_t SupportedMultiSamplingCount(uint32_t RequestedCount) const
	{
		if(m_Device == nil)
			return 0;
		return MetalSelectSampleCount(RequestedCount, [m_Device supportsTextureSampleCount:2], [m_Device supportsTextureSampleCount:4], [m_Device supportsTextureSampleCount:8]);
	}

	static MTLBlendFactor MetalBlendFactor(EMetalBlendFactor Factor)
	{
		switch(Factor)
		{
		case EMetalBlendFactor::ZERO: return MTLBlendFactorZero;
		case EMetalBlendFactor::ONE: return MTLBlendFactorOne;
		case EMetalBlendFactor::SOURCE_ALPHA: return MTLBlendFactorSourceAlpha;
		case EMetalBlendFactor::ONE_MINUS_SOURCE_ALPHA: return MTLBlendFactorOneMinusSourceAlpha;
		}
		return MTLBlendFactorOne;
	}

	// 在渲染线程检查已完成的命令缓冲。先发布颜色，再归还承载该像素的帧内存页。
	static void PollPixelSample(SFrameSlot &Frame, bool Retiring = false)
	{
		if(!Frame.m_PixelSample)
			return;
		const auto Status = Frame.m_CommandBuffer.status;
		if(Status == MTLCommandBufferStatusCompleted && Frame.m_pPixelBytes)
		{
			const auto *pPixel = Frame.m_pPixelBytes;
			Frame.m_PixelSample.Publish(pPixel[2], pPixel[1], pPixel[0]);
		}
		else if(!Retiring && Status != MTLCommandBufferStatusError)
			return;
		Frame.m_PixelSample = {};
		Frame.m_pPixelBytes = nullptr;
	}

	// 只有渲染线程能够写借用图像，完成回调只更新帧状态。先发布，再回收或覆盖命令缓冲。
	bool PublishTargetReadbacks(size_t Slot)
	{
		if(!m_TargetReadbacks.SubmittedFor(Slot))
			return true;
		id<MTLCommandBuffer> Commands = m_aFrameSlots[Slot].m_CommandBuffer;
		const bool Completed = Commands != nil && Commands.status == MTLCommandBufferStatusCompleted;
		return m_TargetReadbacks.Publish(Slot, [Completed](const auto &) { return Completed; });
	}

	void PollFrameReadbacks(size_t Slot, bool Retiring = false)
	{
		auto &Frame = m_aFrameSlots[Slot];
		PollPixelSample(Frame, Retiring);
		if(!m_TargetReadbacks.SubmittedFor(Slot))
			return;
		const auto Status = Frame.m_CommandBuffer.status;
		// 设备错误由原有 GPU 完成回调报告，这里还需结算所有借用者。
		if(Retiring || Status == MTLCommandBufferStatusCompleted || Status == MTLCommandBufferStatusError)
			PublishTargetReadbacks(Slot);
	}

	void ReleaseTargetTransfer(STargetTransfer &Transfer)
	{
		if(Transfer.m_Buffer != nil)
		{
			if(m_pStagingMemoryUsage)
				m_pStagingMemoryUsage->fetch_sub(Transfer.m_Capacity, std::memory_order_relaxed);
			ReleaseMetalObject(Transfer.m_Buffer);
		}
		Transfer = {};
	}

	// 分配受阻时只回收已离开 GPU、没有读回借用的缓存。当前录制和在途版本必须保留，
	// 即使是从帧页申请回调重入这里，也不等待命令队列或改变正在写入的地址。
	bool PurgeIdleMemory()
	{
		bool Released = m_TransientBufferPoolBytes != 0;
		if(Released)
			ReleaseIdleBuffers();
		constexpr uint64_t AllFrames = std::numeric_limits<uint64_t>::max();
		if(m_FrameMemory)
		{
			Released |= m_FrameMemory->m_Upload.Trim(AllFrames, std::numeric_limits<size_t>::max()) != 0;
			Released |= m_FrameMemory->m_Geometry.Trim(AllFrames, std::numeric_limits<size_t>::max()) != 0;
		}
		m_TargetReadbacks.Trim(AllFrames, [&](auto &Transfer) {
			ReleaseTargetTransfer(Transfer);
			Released = true;
		});
		return Released;
	}

	id<MTLBuffer> NewBuffer(size_t Bytes, MTLResourceOptions Options)
	{
		id<MTLBuffer> Buffer = [m_Device newBufferWithLength:Bytes options:Options];
		if(Buffer == nil && PurgeIdleMemory())
			Buffer = [m_Device newBufferWithLength:Bytes options:Options];
		return Buffer;
	}

	id<MTLTexture> NewTexture(MTLTextureDescriptor *pDescriptor)
	{
		id<MTLTexture> Texture = [m_Device newTextureWithDescriptor:pDescriptor];
		if(Texture == nil && PurgeIdleMemory())
			Texture = [m_Device newTextureWithDescriptor:pDescriptor];
		return Texture;
	}

	bool ReserveTargetTransfer(STargetTransfer &Transfer, size_t Bytes)
	{
		if(Transfer.m_Capacity >= Bytes)
			return true;
		ReleaseTargetTransfer(Transfer);
		id<MTLBuffer> Buffer = NewBuffer(Bytes, MTLResourceStorageModeShared);
		if(Buffer == nil || Buffer.contents == nullptr)
		{
			ReleaseMetalObject(Buffer);
			return false;
		}
		Transfer = {Buffer, static_cast<const uint8_t *>(Buffer.contents), Bytes};
		if(m_pStagingMemoryUsage)
			m_pStagingMemoryUsage->fetch_add(Bytes, std::memory_order_relaxed);
		return true;
	}

	// 调用方已核对完成回调提供的帧号。这里不能读取下一代槽位的状态。
	void ReleaseFrameSlotResources(size_t Slot)
	{
		SFrameSlot &Frame = m_aFrameSlots[Slot];
		PollFrameReadbacks(Slot, true);
		if(Slot == m_CurrentFrameSlot)
			m_CurrentCommandBuffer = nil;
		ReleaseMetalObject(Frame.m_CommandBuffer);
		Frame.m_CommandBuffer = nil;
		Frame.m_VertexBuffer = nil;
		if(m_FrameMemory)
			m_FrameMemory->Complete(Slot);
		Frame.m_FrameId = 0;
	}

	using TFinishedFrames = std::array<uint64_t, gs_FrameSlotCount>;

	void ReleaseFinishedFrames(const TFinishedFrames &aFinished)
	{
		// 快照只包含已归还的旧代。帧槽已被提前清理、复用或重建时不会误伤新一代。
		const auto Users = SMetalBufferUsers::Capture(aFinished, m_aFrameSlots);
		if(!Users)
			return;
		for(size_t Slot = 0; Slot < aFinished.size(); ++Slot)
			if(Users.m_Mask & (1u << Slot))
				ReleaseFrameSlotResources(Slot);

		// 同一版本可被多个帧槽读取。每批只走一遍退休列表，最后一个使用者退出后才允许 CPU 覆写。
		for(size_t i = m_vRetiredBuffers.size(); i > 0; --i)
		{
			auto &Retired = m_vRetiredBuffers[i - 1];
			if(!Retired.m_Users.Retire(Users))
				continue;
			ReleaseBufferVersion(Retired.m_Buffer, Retired.m_Reusable);
			if(i != m_vRetiredBuffers.size())
				Retired = std::move(m_vRetiredBuffers.back());
			m_vRetiredBuffers.pop_back();
		}
	}

	std::vector<STransientBuffer> &ReusableBuffers(size_t Bytes)
	{
		return m_aTransientBuffers[(Bytes / 16) % m_aTransientBuffers.size()];
	}

	void ReleaseBufferVersion(const STransientBuffer &Buffer, bool Reusable)
	{
		if(Reusable && Buffer.m_DataBytes <= gs_TransientBufferPoolByteLimit - m_TransientBufferPoolBytes)
		{
			auto &vAvailable = ReusableBuffers(Buffer.m_DataBytes);
			if(vAvailable.size() < 128)
			{
				try
				{
					vAvailable.push_back(Buffer);
					m_TransientBufferPoolBytes += Buffer.m_DataBytes;
					return;
				}
				catch(const std::bad_alloc &)
				{
					// 缓存扩容失败时直接释放，不能使帧回收依赖新的内存分配。
				}
			}
		}
		SubBufferMemory(Buffer.m_DataBytes);
		ReleaseMetalObject(Buffer.m_Buffer);
	}

	void ReleaseIdleBuffers()
	{
		for(auto &vAvailable : m_aTransientBuffers)
		{
			for(const auto &Buffer : vAvailable)
				ReleaseBufferVersion(Buffer, false);
			vAvailable.clear();
		}
		m_TransientBufferPoolBytes = 0;
	}

	void ReleaseTransientBufferPools()
	{
		ReleaseIdleBuffers();
		for(const auto &Retired : m_vRetiredBuffers)
			ReleaseBufferVersion(Retired.m_Buffer, false);
		m_vRetiredBuffers.clear();
	}

	template<size_t Size>
	static void ReleasePipelineStates(std::array<id<MTLRenderPipelineState>, Size> &Pipelines)
	{
		for(id<MTLRenderPipelineState> Pipeline : Pipelines)
			ReleaseMetalObject(Pipeline);
		Pipelines.fill(nil);
	}

	void DestroyMultiSampleTexture(size_t Slot)
	{
		if(Slot >= m_aFrameSlots.size())
			return;
		SFrameSlot &Frame = m_aFrameSlots[Slot];
		if(Frame.m_MultiSampleTexture != nil)
		{
			SubTextureMemory(Frame.m_MultiSampleTextureDataBytes);
			ReleaseMetalObject(Frame.m_MultiSampleTexture);
		}
		Frame.m_MultiSampleTexture = nil;
		Frame.m_MultiSampleTextureWidth = 0;
		Frame.m_MultiSampleTextureHeight = 0;
		Frame.m_MultiSampleTextureSampleCount = 0;
		Frame.m_MultiSampleTextureDataBytes = 0;
	}

	void DestroyAllMultiSampleTextures()
	{
		for(size_t Slot = 0; Slot < m_aFrameSlots.size(); ++Slot)
			DestroyMultiSampleTexture(Slot);
	}

	void DestroyBackbufferTexture(size_t Slot)
	{
		if(Slot >= m_aFrameSlots.size())
			return;
		SFrameSlot &Frame = m_aFrameSlots[Slot];
		if(Frame.m_BackbufferTexture != nil)
		{
			SubTextureMemory(Frame.m_BackbufferDataBytes);
			ReleaseMetalObject(Frame.m_BackbufferTexture);
		}
		Frame.m_BackbufferTexture = nil;
		Frame.m_BackbufferWidth = 0;
		Frame.m_BackbufferHeight = 0;
		Frame.m_BackbufferDataBytes = 0;
		Frame.m_BackbufferHasContents = false;
	}

	bool EnsureBackbufferTexture(uint32_t Width, uint32_t Height)
	{
		SFrameSlot &Frame = m_aFrameSlots[m_CurrentFrameSlot];
		if(Frame.m_BackbufferTexture != nil && Frame.m_BackbufferWidth == Width && Frame.m_BackbufferHeight == Height)
			return true;
		DestroyBackbufferTexture(m_CurrentFrameSlot);
		if(m_Device == nil || Width == 0 || Height == 0)
			return false;
		size_t PixelCount = 0;
		size_t DataBytes = 0;
		if(!MetalCheckedMul(Width, Height, PixelCount) || !MetalCheckedMul(PixelCount, 4, DataBytes))
			return false;
		MTLTextureDescriptor *pDescriptor = [[MTLTextureDescriptor alloc] init];
		pDescriptor.textureType = MTLTextureType2D;
		pDescriptor.pixelFormat = MTLPixelFormatBGRA8Unorm;
		pDescriptor.width = Width;
		pDescriptor.height = Height;
		pDescriptor.mipmapLevelCount = 1;
		pDescriptor.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
		pDescriptor.storageMode = MTLStorageModePrivate;
		Frame.m_BackbufferTexture = NewTexture(pDescriptor);
#if !__has_feature(objc_arc)
		[pDescriptor release];
#endif
		if(Frame.m_BackbufferTexture == nil)
			return false;
		Frame.m_BackbufferWidth = Width;
		Frame.m_BackbufferHeight = Height;
		Frame.m_BackbufferDataBytes = DataBytes;
		AddTextureMemory(DataBytes);
		return true;
	}

	bool HasValidBackbufferContents() const
	{
		const SFrameSlot &Frame = m_aFrameSlots[m_CurrentFrameSlot];
		return Frame.m_BackbufferHasContents && Frame.m_BackbufferTexture != nil && Frame.m_BackbufferWidth == m_ViewportWidth && Frame.m_BackbufferHeight == m_ViewportHeight && m_ViewportWidth > 0 && m_ViewportHeight > 0;
	}

	id<MTLTexture> CurrentBackbufferTexture() const
	{
		return m_aFrameSlots[m_CurrentFrameSlot].m_BackbufferTexture;
	}

	bool CurrentBackbufferHasContents() const
	{
		return m_aFrameSlots[m_CurrentFrameSlot].m_BackbufferHasContents;
	}

	void SetCurrentBackbufferHasContents(bool HasContents)
	{
		m_aFrameSlots[m_CurrentFrameSlot].m_BackbufferHasContents = HasContents;
	}

	bool EnsureMultiSampleTexture(uint32_t Width, uint32_t Height)
	{
		if(m_MultiSamplingCount == 0)
			return false;
		SFrameSlot &Frame = m_aFrameSlots[m_CurrentFrameSlot];
		if(Frame.m_MultiSampleTexture != nil && Frame.m_MultiSampleTextureWidth == Width && Frame.m_MultiSampleTextureHeight == Height && Frame.m_MultiSampleTextureSampleCount == m_MultiSamplingCount)
			return true;
		// MSAA attachment 重建后内容未定义，下一次 render pass 必须清屏。
		SetCurrentBackbufferHasContents(false);
		DestroyMultiSampleTexture(m_CurrentFrameSlot);
		if(m_Device == nil || Width == 0 || Height == 0)
			return false;
		size_t PixelCount = 0;
		size_t DataBytes = 0;
		if(!MetalCheckedMul(Width, Height, PixelCount) || !MetalCheckedMul(PixelCount, 4, DataBytes) || !MetalCheckedMul(DataBytes, m_MultiSamplingCount, DataBytes))
			return false;
		MTLTextureDescriptor *pDescriptor = [[MTLTextureDescriptor alloc] init];
		pDescriptor.textureType = MTLTextureType2DMultisample;
		pDescriptor.pixelFormat = MTLPixelFormatBGRA8Unorm;
		pDescriptor.width = Width;
		pDescriptor.height = Height;
		pDescriptor.sampleCount = m_MultiSamplingCount;
		pDescriptor.mipmapLevelCount = 1;
		pDescriptor.usage = MTLTextureUsageRenderTarget;
		pDescriptor.storageMode = MTLStorageModePrivate;
		Frame.m_MultiSampleTexture = NewTexture(pDescriptor);
#if !__has_feature(objc_arc)
		[pDescriptor release];
#endif
		if(Frame.m_MultiSampleTexture == nil)
			return false;
		Frame.m_MultiSampleTextureWidth = Width;
		Frame.m_MultiSampleTextureHeight = Height;
		Frame.m_MultiSampleTextureSampleCount = m_MultiSamplingCount;
		Frame.m_MultiSampleTextureDataBytes = DataBytes;
		AddTextureMemory(DataBytes);
		return true;
	}

	void ReleaseGpuObjects()
	{
		WaitForGpuIdle();
		m_TargetReadbacks.Reset([this](auto &Transfer) { ReleaseTargetTransfer(Transfer); });
		EndActiveEncoders();
		DestroyAllRenderTargets();
		DestroyAllMultiSampleTextures();
		for(size_t Slot = 0; Slot < m_aFrameSlots.size(); ++Slot)
			DestroyBackbufferTexture(Slot);
		ReleaseMetalObject(m_CurrentDrawable);
		m_CurrentDrawable = nil;
		m_RenderTargetState.Reset();
		ClearLastPresentedReadback();
		for(auto &Frame : m_aFrameSlots)
			ReleaseTargetTransfer(Frame.m_WindowTransfer);
		m_CurrentCommandBuffer = nil;
		m_BackbufferContinuationPending = false;
		ReleasePipelineStates(m_aPipelineStates);
		ReleasePipelineStates(m_aMultiSamplePipelineStates);
		ReleasePipelineStates(m_aMediaIslandSdfPipelines);
		ReleasePipelineStates(m_aRoundedRectSdfPipelines);
		ReleasePipelineStates(m_aRoundedRectTexturePipelines);
		ReleasePipelineStates(m_aMultiSampleMediaIslandSdfPipelines);
		ReleasePipelineStates(m_aMultiSampleRoundedRectSdfPipelines);
		ReleasePipelineStates(m_aMultiSampleRoundedRectTexturePipelines);
		ReleasePipelineStates(m_aProceduralRingPipelines);
		ReleasePipelineStates(m_aMultiSampleProceduralRingPipelines);
		ReleasePipelineStates(m_aProceduralEntityPipelines);
		ReleasePipelineStates(m_aMultiSampleProceduralEntityPipelines);
		ReleaseMetalObject(m_GaussianBlurPipeline);
		ReleaseMetalObject(m_RepeatSampler);
		ReleaseMetalObject(m_ClampSampler);
		ReleaseMetalObject(m_TileRepeatSampler);
		ReleaseMetalObject(m_TileClampSampler);
		ReleaseMetalObject(m_ShaderLibrary);
		ReleaseMetalObject(m_QuadIndexBuffer);
		m_QuadIndexBuffer = nil;
		m_QuadIndexCount = 0;
		if(m_MaterialIndexBuffer != nil)
		{
			ReleaseMetalObject(m_MaterialIndexBuffer);
			m_MaterialIndexBuffer = nil;
			SubBufferMemory(sizeof(SDeviceMaterialIndices));
		}
		m_RepeatSampler = nil;
		m_ClampSampler = nil;
		m_TileRepeatSampler = nil;
		m_TileClampSampler = nil;
		m_ShaderLibrary = nil;
		m_GaussianBlurPipeline = nil;
		for(size_t Slot = 0; Slot < m_aFrameSlots.size(); ++Slot)
		{
			ReleaseMetalObject(m_aFrameSlots[Slot].m_CommandBuffer);
			m_aFrameSlots[Slot] = {};
		}
		m_FrameMemory.reset();
		if(m_BufferMemoryBytes != 0)
		{
			SubBufferMemory(m_BufferMemoryBytes);
			m_BufferMemoryBytes = 0;
		}
		ReleaseCommandQueue();
	}

	void WaitForGpuIdle()
	{
		// 下方逐槽等待，同时覆盖当前刚提交的命令缓冲。
		if(m_CurrentCommandBuffer != nil && !m_CommandBufferCommitted)
			CommitCurrentFrame(false, false);
		for(size_t Slot = 0; Slot < m_aFrameSlots.size(); ++Slot)
		{
			auto &Frame = m_aFrameSlots[Slot];
			if(Frame.m_CommandBuffer != nil)
				[Frame.m_CommandBuffer waitUntilCompleted];
		}
		// 已提交但未 present 的分片可能仍持有旧 layer drawable。
		// resize 或重初始化边界不能继续复用该 drawable。
		ReleaseMetalObject(m_CurrentDrawable);
		m_CurrentDrawable = nil;
		for(SFrameSlot &Frame : m_aFrameSlots)
			Frame.m_BackbufferHasContents = false;
		m_FrameState.DrainFrames();
		TFinishedFrames aFinished;
		for(size_t Slot = 0; Slot < m_aFrameSlots.size(); ++Slot)
			aFinished[Slot] = m_aFrameSlots[Slot].m_FrameId;
		ReleaseFinishedFrames(aFinished);
	}

	bool SetGpuFailureError() noexcept
	{
		return m_GpuCompletion.Publish(m_Error, [](SGfxErrorContainer &Error, const CMetalGpuCompletion::SFailure &Failure) {
			char aMessage[1280];
			str_format(aMessage, sizeof(aMessage), "Metal GPU command buffer failure (stage=completion, frame_id=%llu, command_id=%d, status=%d): %s",
				static_cast<unsigned long long>(Failure.m_FrameId), Failure.m_CommandId, Failure.m_Status,
				Failure.m_aDescription[0] != '\0' ? Failure.m_aDescription : "Metal command buffer failed");
			Error.m_vErrors.emplace_back(SGfxErrorContainer::SError{false, aMessage});
		});
	}

	void AddTextureMemory(size_t Bytes)
	{
		if(m_pTextureMemoryUsage != nullptr)
			m_pTextureMemoryUsage->fetch_add(Bytes, std::memory_order_relaxed);
	}

	void SubTextureMemory(size_t Bytes)
	{
		if(m_pTextureMemoryUsage != nullptr)
			m_pTextureMemoryUsage->fetch_sub(Bytes, std::memory_order_relaxed);
	}

	void AddBufferMemory(size_t Bytes)
	{
		if(m_pBufferMemoryUsage != nullptr)
			m_pBufferMemoryUsage->fetch_add(Bytes, std::memory_order_relaxed);
	}

	void SubBufferMemory(size_t Bytes)
	{
		if(m_pBufferMemoryUsage != nullptr)
			m_pBufferMemoryUsage->fetch_sub(Bytes, std::memory_order_relaxed);
	}

	bool EnsureBufferSlot(int Slot)
	{
		if(Slot < 0)
			return false;
		if(static_cast<size_t>(Slot) >= m_vBufferSlots.size())
			m_vBufferSlots.resize(static_cast<size_t>(Slot) + 1);
		return true;
	}

	void MarkBufferUse(SBufferSlot &Buffer) const
	{
		Buffer.m_aLastUsedFrameIds[m_CurrentFrameSlot] = m_aFrameSlots[m_CurrentFrameSlot].m_FrameId;
	}

	void RetireBuffer(SBufferSlot &Buffer, SMetalBufferUsers Users, bool Reusable)
	{
		const STransientBuffer Previous{Buffer.m_Buffer, Buffer.m_DataBytes};
		if(Users)
			m_vRetiredBuffers.push_back({Previous, Users, Reusable});
		else
			ReleaseBufferVersion(Previous, Reusable);
		Buffer = {};
	}

	void DestroyBuffer(int Slot)
	{
		if(Slot < 0 || static_cast<size_t>(Slot) >= m_vBufferSlots.size())
			return;
		auto &Buffer = m_vBufferSlots[Slot];
		if(Buffer.m_Allocated)
			RetireBuffer(Buffer, SMetalBufferUsers::Capture(Buffer.m_aLastUsedFrameIds, m_aFrameSlots), Buffer.m_OneTimeUse);
	}

	void DestroyAllBuffers()
	{
		for(size_t Slot = 0; Slot < m_vBufferSlots.size(); ++Slot)
			DestroyBuffer(static_cast<int>(Slot));
		m_vBufferSlots.clear();
		ReleaseTransientBufferPools();
	}

	bool EnsureBufferContainerSlot(int Slot)
	{
		if(Slot < 0)
			return false;
		if(static_cast<size_t>(Slot) >= m_vBufferContainers.size())
			m_vBufferContainers.resize(static_cast<size_t>(Slot) + 1);
		return true;
	}

	void DestroyBufferContainer(int Slot, bool DestroyAllBO)
	{
		if(Slot < 0 || static_cast<size_t>(Slot) >= m_vBufferContainers.size())
			return;
		SBufferContainerSlot &Container = m_vBufferContainers[Slot];
		if(!Container.m_Allocated)
			return;
		if(DestroyAllBO && Container.m_VertBufferBindingIndex >= 0)
			DestroyBuffer(Container.m_VertBufferBindingIndex);
		Container = {};
	}

	void DestroyAllBufferContainers()
	{
		for(size_t Slot = 0; Slot < m_vBufferContainers.size(); ++Slot)
			DestroyBufferContainer(static_cast<int>(Slot), false);
		m_vBufferContainers.clear();
		m_RequiredIndicesNum = 0;
	}

	bool UpdateBufferContainer(int Slot, int Stride, int VertBufferBindingIndex, size_t AttributeCount, const SBufferContainerInfo::SAttribute *pAttributes, bool ReplaceExisting)
	{
		if(!EnsureBufferContainerSlot(Slot) || (AttributeCount > 0 && pAttributes == nullptr))
			return false;
		if(Stride < 0)
			return false;
		if(Stride == 0)
		{
			size_t TightStride = 0;
			for(size_t Index = 0; Index < AttributeCount; ++Index)
			{
				const SBufferContainerInfo::SAttribute &Attribute = pAttributes[Index];
				const size_t TypeBytes = MetalVertexDataTypeBytes(Attribute.m_Type);
				const size_t DataTypeCount = Attribute.m_DataTypeCount > 0 ? static_cast<size_t>(Attribute.m_DataTypeCount) : 0;
				if(DataTypeCount == 0 || TypeBytes == 0 || DataTypeCount > std::numeric_limits<size_t>::max() / TypeBytes)
					return false;
				const size_t AttributeBytes = DataTypeCount * TypeBytes;
				const size_t AttributeOffset = reinterpret_cast<uintptr_t>(Attribute.m_pOffset);
				if(AttributeOffset > std::numeric_limits<size_t>::max() - AttributeBytes)
					return false;
				TightStride = std::max(TightStride, AttributeOffset + AttributeBytes);
			}
			if(TightStride == 0 || TightStride > static_cast<size_t>(std::numeric_limits<int>::max()))
				return false;
			Stride = static_cast<int>(TightStride);
		}
		SBufferContainerSlot &Container = m_vBufferContainers[Slot];
		for(size_t Index = 0; Index < AttributeCount; ++Index)
		{
			const SBufferContainerInfo::SAttribute &Attribute = pAttributes[Index];
			if(Attribute.m_DataTypeCount <= 0)
				return false;
			const SMetalVertexAttribute MetalAttribute{static_cast<uint32_t>(Attribute.m_DataTypeCount), Attribute.m_Type, Attribute.m_Normalized, reinterpret_cast<uintptr_t>(Attribute.m_pOffset), Attribute.m_FuncType};
			if(!MetalValidateVertexAttribute(Stride, MetalAttribute))
				return false;
		}
		if(ReplaceExisting && Container.m_Allocated)
			DestroyBufferContainer(Slot, true);
		Container.m_Stride = Stride;
		Container.m_VertBufferBindingIndex = VertBufferBindingIndex;
		Container.m_vAttributes.clear();
		if(AttributeCount > 0)
			Container.m_vAttributes.assign(pAttributes, pAttributes + AttributeCount);
		Container.m_Allocated = true;
		return true;
	}

	bool BeginBlitEncoder(bool Upload)
	{
		if(m_CurrentCommandBuffer == nil || m_CommandBufferCommitted)
			return false;
		if(m_CurrentBlitEncoder != nil)
			return true;
		if(m_CurrentRenderEncoder != nil)
		{
			if(Upload && m_MetalPerfEnabled)
				++m_MetalPerfUploadInterruptCount;
			[m_CurrentRenderEncoder endEncoding];
			ReleaseMetalObject(m_CurrentRenderEncoder);
			m_CurrentRenderEncoder = nil;
			m_RenderEncoderStarted = false;
			m_HasBoundScissorRect = false;
		}
		m_CurrentBlitEncoder = RetainMetalObject([m_CurrentCommandBuffer blitCommandEncoder]);
		if(m_CurrentBlitEncoder == nil)
			return false;
		if(m_MetalPerfEnabled)
		{
			++m_MetalPerfEncoderCount;
			++m_MetalPerfBlitEncoderCount;
		}
		return true;
	}

	void DestroyRenderTarget(int TargetId)
	{
		if(TargetId < 0 || static_cast<size_t>(TargetId) >= m_vRenderTargets.size())
			return;
		if(!m_RenderTargetState.CanDestroy(TargetId))
			return;
		SRenderTarget &Target = m_vRenderTargets[TargetId];
		if(Target.m_Allocated)
		{
			SubTextureMemory(Target.m_DataBytes);
			ReleaseMetalObject(Target.m_Texture);
		}
		Target = {};
	}

	bool CreateRenderTarget(int TargetId, int Width, int Height)
	{
		if(TargetId < 0 || Width <= 0 || Height <= 0 || m_Device == nil || m_State != EMetalBackendState::INITIALIZED)
			return false;
		if(static_cast<size_t>(TargetId) >= m_vRenderTargets.size())
			m_vRenderTargets.resize(static_cast<size_t>(TargetId) + 1);
		if(!m_RenderTargetState.CanDestroy(TargetId))
			return false;
		DestroyRenderTarget(TargetId);
		if(static_cast<size_t>(Width) > std::numeric_limits<size_t>::max() / static_cast<size_t>(Height))
			return false;
		const size_t PixelCount = static_cast<size_t>(Width) * static_cast<size_t>(Height);
		if(PixelCount > std::numeric_limits<size_t>::max() / 4)
			return false;
		MTLTextureDescriptor *pDescriptor = [[MTLTextureDescriptor alloc] init];
		pDescriptor.textureType = MTLTextureType2D;
		pDescriptor.pixelFormat = MTLPixelFormatBGRA8Unorm;
		pDescriptor.width = static_cast<NSUInteger>(Width);
		pDescriptor.height = static_cast<NSUInteger>(Height);
		pDescriptor.mipmapLevelCount = 1;
		pDescriptor.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
		pDescriptor.storageMode = MTLStorageModePrivate;
		id<MTLTexture> Texture = NewTexture(pDescriptor);
#if !__has_feature(objc_arc)
		[pDescriptor release];
#endif
		if(Texture == nil)
			return false;
		SRenderTarget &Target = m_vRenderTargets[TargetId];
		Target.m_Texture = Texture;
		Target.m_Width = static_cast<uint32_t>(Width);
		Target.m_Height = static_cast<uint32_t>(Height);
		Target.m_DataBytes = PixelCount * 4;
		Target.m_Allocated = true;
		if(m_MetalPerfEnabled)
		{
			++m_MetalPerfTextureCreateCount;
			m_MetalPerfTextureCreateBytes += Target.m_DataBytes;
		}
		AddTextureMemory(Target.m_DataBytes);
		return true;
	}

	void DestroyAllRenderTargets()
	{
		if(m_RenderTargetState.IsActive())
		{
			EndActiveEncoders();
			m_RenderTargetState.Reset();
		}
		for(size_t TargetId = 0; TargetId < m_vRenderTargets.size(); ++TargetId)
			DestroyRenderTarget(static_cast<int>(TargetId));
		m_vRenderTargets.clear();
	}

	// 小于该尺寸的持久 buffer 使用 Shared 存储，空闲时可以直接写入，
	// 避免每次更新都结束 render encoder 并插入 blit encoder，消除服务器列表等
	// UI 场景每帧数百次 encoder 打断。Apple Silicon 统一内存下 Shared 读性能接近 Private。
	static constexpr size_t QM_METAL_MAX_SHARED_BUFFER_BYTES = 256 * 1024;

	bool AllocateBufferVersion(SBufferSlot &Buffer, size_t DataBytes, bool OneTimeUse)
	{
		const bool Shared = OneTimeUse || DataBytes <= QM_METAL_MAX_SHARED_BUFFER_BYTES;
		id<MTLBuffer> Storage = nil;
		if(Shared)
		{
			auto &vAvailable = ReusableBuffers(DataBytes);
			for(size_t i = vAvailable.size(); i > 0; --i)
			{
				if(vAvailable[i - 1].m_DataBytes != DataBytes)
					continue;
				Storage = vAvailable[i - 1].m_Buffer;
				if(i != vAvailable.size())
					vAvailable[i - 1] = std::move(vAvailable.back());
				vAvailable.pop_back();
				m_TransientBufferPoolBytes -= DataBytes;
				if(m_MetalPerfEnabled)
				{
					++m_MetalPerfTransientPoolReuseCount;
					m_MetalPerfTransientPoolReuseBytes += DataBytes;
				}
				break;
			}
		}
		if(Storage == nil)
		{
			const MTLResourceOptions Options = Shared ? MTLResourceStorageModeShared : MTLResourceStorageModePrivate;
			Storage = NewBuffer(DataBytes, Options);
			if(Storage == nil)
				return false;
			if(Shared && Storage.contents == nullptr)
			{
				ReleaseMetalObject(Storage);
				return false;
			}
			AddBufferMemory(DataBytes);
			if(m_MetalPerfEnabled)
			{
				++m_MetalPerfBufferCreateCount;
				m_MetalPerfBufferCreateBytes += DataBytes;
			}
		}
		Buffer.m_Buffer = Storage;
		Buffer.m_DataBytes = DataBytes;
		Buffer.m_OneTimeUse = OneTimeUse;
		Buffer.m_Allocated = true;
		return true;
	}

	bool CopyIntoBuffer(SBufferSlot &Buffer, size_t Offset, const void *pData, size_t DataBytes)
	{
		if(Buffer.m_Buffer == nil || m_CurrentCommandBuffer == nil || !MetalValidateBufferRange(Buffer.m_DataBytes, Offset, DataBytes))
			return false;
		if(Buffer.m_Buffer.storageMode == MTLStorageModeShared)
		{
			const uint8_t *pPrevious = nullptr;
			if(const auto Users = SMetalBufferUsers::Capture(Buffer.m_aLastUsedFrameIds, m_aFrameSlots))
			{
				// 已编码的绘制还会读取旧数据。退休列表持有旧版本直到所有关联的帧槽完成。
				const bool OneTimeUse = Buffer.m_OneTimeUse;
				const size_t Capacity = Buffer.m_DataBytes;
				if(DataBytes != Capacity)
					pPrevious = static_cast<const uint8_t *>(Buffer.m_Buffer.contents);
				RetireBuffer(Buffer, Users, true);
				if(!AllocateBufferVersion(Buffer, Capacity, OneTimeUse))
					return false;
			}
			MetalWriteSharedBuffer(static_cast<uint8_t *>(Buffer.m_Buffer.contents), pPrevious, Buffer.m_DataBytes, Offset, pData, DataBytes);
		}
		else
		{
			// 私有缓冲只由同一队列中的 GPU 命令写入。受跟踪的 blit 自然排在旧绘制之后。
			size_t SourceOffset;
			const auto *pPage = ReservePage(true, DataBytes, SourceOffset);
			if(!pPage || !BeginBlitEncoder(true))
				return false;
			auto *pDestination = static_cast<uint8_t *>(pPage->m_Buffer.contents) + SourceOffset;
			if(pData)
				mem_copy(pDestination, pData, DataBytes);
			else
				std::memset(pDestination, 0, DataBytes);
			[m_CurrentBlitEncoder copyFromBuffer:pPage->m_Buffer sourceOffset:SourceOffset toBuffer:Buffer.m_Buffer destinationOffset:Offset size:DataBytes];
			MarkBufferUse(Buffer);
		}
		if(m_MetalPerfEnabled)
			m_MetalPerfUploadBytes += DataBytes;
		return true;
	}

	bool CreateBuffer(int Slot, size_t DataBytes, const void *pData, int Flags)
	{
		const bool OneTimeUse = (Flags & IGraphics::EBufferObjectCreateFlags::BUFFER_OBJECT_CREATE_FLAGS_ONE_TIME_USE_BIT) != 0;
		SMetalBufferLayout Layout;
		if(!MetalBufferLayout(DataBytes, OneTimeUse, Layout) || m_Device == nil || m_CurrentCommandBuffer == nil || !EnsureBufferSlot(Slot))
			return false;
		DestroyBuffer(Slot);
		auto &Buffer = m_vBufferSlots[Slot];
		if(!AllocateBufferVersion(Buffer, Layout.m_DataBytes, Layout.m_OneTimeUse))
			return false;
		if(CopyIntoBuffer(Buffer, 0, pData, DataBytes))
			return true;
		DestroyBuffer(Slot);
		return false;
	}

	bool UpdateBuffer(int Slot, size_t Offset, size_t DataBytes, const void *pData)
	{
		if(Slot < 0 || static_cast<size_t>(Slot) >= m_vBufferSlots.size() || !m_vBufferSlots[Slot].m_Allocated)
			return false;
		return CopyIntoBuffer(m_vBufferSlots[Slot], Offset, pData, DataBytes);
	}

	bool RecreateBuffer(int Slot, size_t DataBytes, const void *pData, int Flags)
	{
		const bool OneTimeUse = (Flags & IGraphics::EBufferObjectCreateFlags::BUFFER_OBJECT_CREATE_FLAGS_ONE_TIME_USE_BIT) != 0;
		if(Slot >= 0 && static_cast<size_t>(Slot) < m_vBufferSlots.size())
		{
			const SBufferSlot &Existing = m_vBufferSlots[Slot];
			if(Existing.m_Allocated && Existing.m_OneTimeUse == OneTimeUse && Existing.m_DataBytes == DataBytes)
			{
				__unsafe_unretained id<MTLBuffer> Previous = Existing.m_Buffer;
				const bool Success = UpdateBuffer(Slot, 0, DataBytes, pData);
				if(Success && m_MetalPerfEnabled && Previous == Existing.m_Buffer)
				{
					++m_MetalPerfBufferReuseCount;
					m_MetalPerfBufferReuseBytes += DataBytes;
				}
				return Success;
			}
		}
		return CreateBuffer(Slot, DataBytes, pData, Flags);
	}

	bool LoadShaderLibrary(const SCommand_Init *pCommand)
	{
		if(pCommand->m_pStorage == nullptr)
			return false;
		constexpr const char *pShaderLibraryPath = "shader/metal/qmclient.metallib";
		void *pShaderData = nullptr;
		unsigned ShaderSize = 0;
		const bool ShaderLibraryRead = pCommand->m_pStorage->ReadFile(pShaderLibraryPath, IStorage::TYPE_ALL, &pShaderData, &ShaderSize);
		if(!ShaderLibraryRead || pShaderData == nullptr || ShaderSize == 0)
		{
			dbg_msg("gfx/metal", "failed to read shader library '%s' from storage type TYPE_ALL (read=%d, bytes=%u)", pShaderLibraryPath, ShaderLibraryRead, ShaderSize);
			free(pShaderData);
			return false;
		}

		dispatch_data_t Data = dispatch_data_create(pShaderData, ShaderSize, dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
			free(pShaderData);
		});
		NSError *pError = nil;
		m_ShaderLibrary = [m_Device newLibraryWithData:Data error:&pError];
#if !__has_feature(objc_arc) || !OS_OBJECT_USE_OBJC
		dispatch_release(Data);
#endif
		if(m_ShaderLibrary == nil && pError != nil)
			dbg_msg("gfx/metal", "failed to load shader library '%s': %s", pShaderLibraryPath, [[pError localizedDescription] UTF8String]);
		return m_ShaderLibrary != nil;
	}

	bool CreateSamplerStates()
	{
		MTLSamplerDescriptor *pDescriptor = [[MTLSamplerDescriptor alloc] init];
		pDescriptor.minFilter = MTLSamplerMinMagFilterLinear;
		pDescriptor.magFilter = MTLSamplerMinMagFilterLinear;
		pDescriptor.mipFilter = MTLSamplerMipFilterLinear;
		pDescriptor.sAddressMode = MTLSamplerAddressModeRepeat;
		pDescriptor.tAddressMode = MTLSamplerAddressModeRepeat;
		m_RepeatSampler = [m_Device newSamplerStateWithDescriptor:pDescriptor];
		pDescriptor.sAddressMode = MTLSamplerAddressModeClampToEdge;
		pDescriptor.tAddressMode = MTLSamplerAddressModeClampToEdge;
		m_ClampSampler = [m_Device newSamplerStateWithDescriptor:pDescriptor];
		// Tile array textures currently upload level 0 only. Do not sample
		// uninitialized array mip levels while zooming out.
		pDescriptor.mipFilter = MTLSamplerMipFilterNotMipmapped;
		pDescriptor.sAddressMode = MTLSamplerAddressModeRepeat;
		pDescriptor.tAddressMode = MTLSamplerAddressModeRepeat;
		m_TileRepeatSampler = [m_Device newSamplerStateWithDescriptor:pDescriptor];
		pDescriptor.sAddressMode = MTLSamplerAddressModeClampToEdge;
		pDescriptor.tAddressMode = MTLSamplerAddressModeClampToEdge;
		m_TileClampSampler = [m_Device newSamplerStateWithDescriptor:pDescriptor];
#if !__has_feature(objc_arc)
		[pDescriptor release];
#endif
		return m_RepeatSampler != nil && m_ClampSampler != nil && m_TileRepeatSampler != nil && m_TileClampSampler != nil;
	}

	bool CreatePipelineStates(uint32_t SampleCount, TPipelineStates &PipelineStates)
	{
		if(SampleCount == 0 || m_Device == nil || m_ShaderLibrary == nil)
			return false;
		TPipelineStates NewPipelineStates{};
		id<MTLFunction> VertexFunction = [m_ShaderLibrary newFunctionWithName:@"qmclient_vertex"];
		id<MTLFunction> ColorFunction = [m_ShaderLibrary newFunctionWithName:@"qmclient_fragment"];
		id<MTLFunction> TexturedFunction = [m_ShaderLibrary newFunctionWithName:@"qmclient_textured_fragment"];
		id<MTLFunction> TextFunction = [m_ShaderLibrary newFunctionWithName:@"qmclient_text_fragment"];
		id<MTLFunction> TexArrayVertex = [m_ShaderLibrary newFunctionWithName:@"qmclient_tex_array_vertex"];
		id<MTLFunction> TexArrayFragment = [m_ShaderLibrary newFunctionWithName:@"qmclient_tex_array_fragment"];
		if(VertexFunction == nil || ColorFunction == nil || TexturedFunction == nil || TextFunction == nil || TexArrayVertex == nil || TexArrayFragment == nil)
		{
			ReleaseMetalObject(VertexFunction);
			ReleaseMetalObject(ColorFunction);
			ReleaseMetalObject(TexturedFunction);
			ReleaseMetalObject(TextFunction);
			ReleaseMetalObject(TexArrayVertex);
			ReleaseMetalObject(TexArrayFragment);
			return false;
		}

		bool Success = true;
		auto CreatePipeline = [this, &Success, SampleCount, &NewPipelineStates](size_t Index, id<MTLFunction> Vertex, id<MTLFunction> Fragment, MTLVertexDescriptor *pDescriptor, bool AlphaOnly = false) {
			const int FirstBlend = AlphaOnly ? static_cast<int>(EMetalBlendMode::ALPHA) : 0;
			const int LastBlend = AlphaOnly ? FirstBlend : static_cast<int>(EMetalBlendMode::ADDITIVE);
			for(int Blend = FirstBlend; Blend <= LastBlend; ++Blend)
			{
				const size_t Slot = Index + static_cast<size_t>(Blend - FirstBlend);
				MTLRenderPipelineDescriptor *pPipeline = [[MTLRenderPipelineDescriptor alloc] init];
				pPipeline.vertexFunction = Vertex;
				pPipeline.fragmentFunction = Fragment;
				pPipeline.vertexDescriptor = pDescriptor;
				pPipeline.rasterSampleCount = SampleCount;
				pPipeline.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
				const SMetalBlendState BlendState = MetalBlendState(static_cast<EMetalBlendMode>(Blend));
				pPipeline.colorAttachments[0].blendingEnabled = BlendState.m_Enabled;
				pPipeline.colorAttachments[0].sourceRGBBlendFactor = MetalBlendFactor(BlendState.m_Source);
				pPipeline.colorAttachments[0].destinationRGBBlendFactor = MetalBlendFactor(BlendState.m_Destination);
				pPipeline.colorAttachments[0].sourceAlphaBlendFactor = MetalBlendFactor(BlendState.m_Source);
				pPipeline.colorAttachments[0].destinationAlphaBlendFactor = MetalBlendFactor(BlendState.m_Destination);
				NSError *pError = nil;
				NewPipelineStates[Slot] = [m_Device newRenderPipelineStateWithDescriptor:pPipeline error:&pError];
				if(NewPipelineStates[Slot] == nil && pError != nil)
					dbg_msg("gfx/metal", "pipeline %zu blend %d failed: %s", Index, Blend, [[pError localizedDescription] UTF8String]);
				Success = Success && NewPipelineStates[Slot] != nil;
#if !__has_feature(objc_arc)
				[pPipeline release];
#endif
			}
		};

		MTLVertexDescriptor *pVertexDescriptor = [[MTLVertexDescriptor alloc] init];
		pVertexDescriptor.attributes[0].format = MTLVertexFormatFloat2;
		pVertexDescriptor.attributes[0].offset = offsetof(GL_SVertex, m_Pos);
		pVertexDescriptor.attributes[0].bufferIndex = 0;
		pVertexDescriptor.attributes[1].format = MTLVertexFormatFloat2;
		pVertexDescriptor.attributes[1].offset = offsetof(GL_SVertex, m_Tex);
		pVertexDescriptor.attributes[1].bufferIndex = 0;
		pVertexDescriptor.attributes[2].format = MTLVertexFormatUChar4Normalized;
		pVertexDescriptor.attributes[2].offset = offsetof(GL_SVertex, m_Color);
		pVertexDescriptor.attributes[2].bufferIndex = 0;
		pVertexDescriptor.layouts[0].stride = sizeof(GL_SVertex);
		pVertexDescriptor.layouts[0].stepFunction = MTLVertexStepFunctionPerVertex;
		for(int Textured = 0; Textured <= 1; ++Textured)
		{
			for(int Text = 0; Text <= 1; ++Text)
			{
				if(Textured == 0 && Text != 0)
					continue;
				CreatePipeline(PipelineIndex(Textured != 0, Text != 0, EMetalBlendMode::NONE), VertexFunction, Text ? TextFunction : (Textured ? TexturedFunction : ColorFunction), pVertexDescriptor);
			}
		}

		MTLVertexDescriptor *pTexArrayDescriptor = [[MTLVertexDescriptor alloc] init];
		pTexArrayDescriptor.attributes[0].format = MTLVertexFormatFloat2;
		pTexArrayDescriptor.attributes[0].offset = offsetof(GL_SVertexTex3DStream, m_Pos);
		pTexArrayDescriptor.attributes[0].bufferIndex = 0;
		pTexArrayDescriptor.attributes[1].format = MTLVertexFormatUChar4Normalized;
		pTexArrayDescriptor.attributes[1].offset = offsetof(GL_SVertexTex3DStream, m_Color);
		pTexArrayDescriptor.attributes[1].bufferIndex = 0;
		pTexArrayDescriptor.attributes[2].format = MTLVertexFormatFloat3;
		pTexArrayDescriptor.attributes[2].offset = offsetof(GL_SVertexTex3DStream, m_Tex);
		pTexArrayDescriptor.attributes[2].bufferIndex = 0;
		pTexArrayDescriptor.layouts[0].stride = sizeof(GL_SVertexTex3DStream);
		pTexArrayDescriptor.layouts[0].stepFunction = MTLVertexStepFunctionPerVertex;
		CreatePipeline(TextureArrayPipelineIndex(EMetalBlendMode::NONE), TexArrayVertex, TexArrayFragment, pTexArrayDescriptor);

		id<MTLFunction> TileVertex = [m_ShaderLibrary newFunctionWithName:@"qmclient_tile_vertex"];
		id<MTLFunction> TileBorderVertex = [m_ShaderLibrary newFunctionWithName:@"qmclient_tile_border_vertex"];
		id<MTLFunction> TilePlainVertex = [m_ShaderLibrary newFunctionWithName:@"qmclient_tile_plain_vertex"];
		id<MTLFunction> TileFragment = [m_ShaderLibrary newFunctionWithName:@"qmclient_tile_fragment"];
		id<MTLFunction> TileTexturedFragment = [m_ShaderLibrary newFunctionWithName:@"qmclient_tile_textured_fragment"];
		id<MTLFunction> TileBorderTexturedFragment = [m_ShaderLibrary newFunctionWithName:@"qmclient_tile_border_textured_fragment"];
		id<MTLFunction> QuadVertexGrouped = [m_ShaderLibrary newFunctionWithName:@"qmclient_quad_vertex_grouped_stream"];
		id<MTLFunction> QuadVertexUngrouped = [m_ShaderLibrary newFunctionWithName:@"qmclient_quad_vertex_ungrouped_stream"];
		id<MTLFunction> QuadPlainVertexGrouped = [m_ShaderLibrary newFunctionWithName:@"qmclient_quad_plain_vertex_grouped_stream"];
		id<MTLFunction> QuadPlainVertexUngrouped = [m_ShaderLibrary newFunctionWithName:@"qmclient_quad_plain_vertex_ungrouped_stream"];
		id<MTLFunction> QuadFragment = [m_ShaderLibrary newFunctionWithName:@"qmclient_quad_fragment"];
		id<MTLFunction> QuadTexturedFragment = [m_ShaderLibrary newFunctionWithName:@"qmclient_quad_textured_fragment"];
		id<MTLFunction> QuadContainerExVertex = [m_ShaderLibrary newFunctionWithName:@"qmclient_quad_container_ex_vertex"];
		id<MTLFunction> QuadContainerExFragment = [m_ShaderLibrary newFunctionWithName:@"qmclient_quad_container_ex_fragment"];
		id<MTLFunction> QuadContainerExTexturedFragment = [m_ShaderLibrary newFunctionWithName:@"qmclient_quad_container_ex_textured_fragment"];
		id<MTLFunction> SpriteMultipleVertex = [m_ShaderLibrary newFunctionWithName:@"qmclient_sprite_multiple_vertex_stream"];
		id<MTLFunction> SpriteMultipleFragment = [m_ShaderLibrary newFunctionWithName:@"qmclient_sprite_multiple_fragment"];
		id<MTLFunction> SpriteMultipleTexturedFragment = [m_ShaderLibrary newFunctionWithName:@"qmclient_sprite_multiple_textured_fragment"];
		if(TileVertex == nil || TileBorderVertex == nil || TilePlainVertex == nil || TileFragment == nil || TileTexturedFragment == nil || TileBorderTexturedFragment == nil || QuadVertexGrouped == nil || QuadVertexUngrouped == nil || QuadPlainVertexGrouped == nil || QuadPlainVertexUngrouped == nil || QuadFragment == nil || QuadTexturedFragment == nil || QuadContainerExVertex == nil || QuadContainerExFragment == nil || QuadContainerExTexturedFragment == nil || SpriteMultipleVertex == nil || SpriteMultipleFragment == nil || SpriteMultipleTexturedFragment == nil)
			Success = false;

		MTLVertexDescriptor *pTileDescriptor = [[MTLVertexDescriptor alloc] init];
		pTileDescriptor.attributes[0].format = MTLVertexFormatFloat2;
		pTileDescriptor.attributes[0].offset = 0;
		pTileDescriptor.attributes[0].bufferIndex = 0;
		pTileDescriptor.attributes[1].format = MTLVertexFormatUChar4;
		pTileDescriptor.attributes[1].offset = sizeof(float) * 2;
		pTileDescriptor.attributes[1].bufferIndex = 0;
		pTileDescriptor.layouts[0].stride = sizeof(float) * 2 + sizeof(uint8_t) * 4;
		pTileDescriptor.layouts[0].stepFunction = MTLVertexStepFunctionPerVertex;
		MTLVertexDescriptor *pTilePlainDescriptor = [[MTLVertexDescriptor alloc] init];
		pTilePlainDescriptor.attributes[0].format = MTLVertexFormatFloat2;
		pTilePlainDescriptor.attributes[0].offset = 0;
		pTilePlainDescriptor.attributes[0].bufferIndex = 0;
		pTilePlainDescriptor.layouts[0].stride = sizeof(float) * 2;
		pTilePlainDescriptor.layouts[0].stepFunction = MTLVertexStepFunctionPerVertex;
		if(TileVertex != nil && TileTexturedFragment != nil)
			CreatePipeline(TilePipelineIndex(true, false, EMetalBlendMode::NONE), TileVertex, TileTexturedFragment, pTileDescriptor);
		if(TilePlainVertex != nil && TileFragment != nil)
			CreatePipeline(TilePipelineIndex(false, false, EMetalBlendMode::NONE), TilePlainVertex, TileFragment, pTilePlainDescriptor);
		if(TileBorderVertex != nil && TileBorderTexturedFragment != nil)
			CreatePipeline(TilePipelineIndex(true, true, EMetalBlendMode::NONE), TileBorderVertex, TileBorderTexturedFragment, pTileDescriptor);
		if(TilePlainVertex != nil && TileFragment != nil)
			CreatePipeline(TilePipelineIndex(false, true, EMetalBlendMode::NONE), TilePlainVertex, TileFragment, pTilePlainDescriptor);

		MTLVertexDescriptor *pQuadDescriptor = [[MTLVertexDescriptor alloc] init];
		pQuadDescriptor.attributes[0].format = MTLVertexFormatFloat4;
		pQuadDescriptor.attributes[0].offset = 0;
		pQuadDescriptor.attributes[0].bufferIndex = 0;
		pQuadDescriptor.attributes[1].format = MTLVertexFormatUChar4Normalized;
		pQuadDescriptor.attributes[1].offset = sizeof(float) * 4;
		pQuadDescriptor.attributes[1].bufferIndex = 0;
		pQuadDescriptor.attributes[2].format = MTLVertexFormatFloat2;
		pQuadDescriptor.attributes[2].offset = sizeof(float) * 4 + sizeof(uint8_t) * 4;
		pQuadDescriptor.attributes[2].bufferIndex = 0;
		pQuadDescriptor.layouts[0].stride = sizeof(float) * 4 + sizeof(uint8_t) * 4 + sizeof(float) * 2;
		pQuadDescriptor.layouts[0].stepFunction = MTLVertexStepFunctionPerVertex;
		MTLVertexDescriptor *pQuadPlainDescriptor = [[MTLVertexDescriptor alloc] init];
		pQuadPlainDescriptor.attributes[0].format = MTLVertexFormatFloat4;
		pQuadPlainDescriptor.attributes[0].offset = 0;
		pQuadPlainDescriptor.attributes[0].bufferIndex = 0;
		pQuadPlainDescriptor.attributes[1].format = MTLVertexFormatUChar4Normalized;
		pQuadPlainDescriptor.attributes[1].offset = sizeof(float) * 4;
		pQuadPlainDescriptor.attributes[1].bufferIndex = 0;
		pQuadPlainDescriptor.layouts[0].stride = sizeof(float) * 4 + sizeof(uint8_t) * 4;
		pQuadPlainDescriptor.layouts[0].stepFunction = MTLVertexStepFunctionPerVertex;
		if(QuadPlainVertexGrouped != nil && QuadFragment != nil)
			CreatePipeline(QuadPipelineIndex(false, true, EMetalBlendMode::NONE), QuadPlainVertexGrouped, QuadFragment, pQuadPlainDescriptor);
		if(QuadPlainVertexUngrouped != nil && QuadFragment != nil)
			CreatePipeline(QuadPipelineIndex(false, false, EMetalBlendMode::NONE), QuadPlainVertexUngrouped, QuadFragment, pQuadPlainDescriptor);
		if(QuadVertexGrouped != nil && QuadTexturedFragment != nil)
			CreatePipeline(QuadPipelineIndex(true, true, EMetalBlendMode::NONE), QuadVertexGrouped, QuadTexturedFragment, pQuadDescriptor);
		if(QuadVertexUngrouped != nil && QuadTexturedFragment != nil)
			CreatePipeline(QuadPipelineIndex(true, false, EMetalBlendMode::NONE), QuadVertexUngrouped, QuadTexturedFragment, pQuadDescriptor);
		if(QuadContainerExVertex != nil && QuadContainerExFragment != nil)
			CreatePipeline(QuadContainerExPipelineIndex(false, EMetalBlendMode::NONE), QuadContainerExVertex, QuadContainerExFragment, pVertexDescriptor);
		if(QuadContainerExVertex != nil && QuadContainerExTexturedFragment != nil)
			CreatePipeline(QuadContainerExPipelineIndex(true, EMetalBlendMode::NONE), QuadContainerExVertex, QuadContainerExTexturedFragment, pVertexDescriptor);
		if(SpriteMultipleVertex != nil && SpriteMultipleFragment != nil)
			CreatePipeline(SpriteMultiplePipelineIndex(false, EMetalBlendMode::NONE), SpriteMultipleVertex, SpriteMultipleFragment, pVertexDescriptor);
		if(SpriteMultipleVertex != nil && SpriteMultipleTexturedFragment != nil)
			CreatePipeline(SpriteMultiplePipelineIndex(true, EMetalBlendMode::NONE), SpriteMultipleVertex, SpriteMultipleTexturedFragment, pVertexDescriptor);

		// 旧版着色器库没有图层入口，保留原来的容器绘制。运行时切换采样数时不能让已发布的能力失效。
		if(Success)
		{
			id<MTLFunction> Layers = [m_ShaderLibrary newFunctionWithName:@"qmclient_layers_vertex"];
			id<MTLFunction> Grid = [m_ShaderLibrary newFunctionWithName:@"qmclient_grid_vertex"];
			id<MTLFunction> Fragment = [m_ShaderLibrary newFunctionWithName:@"qmclient_layers_fragment"];
			if(Layers != nil && Grid != nil && Fragment != nil)
			{
				CreatePipeline(LayerPipelineIndex(false, EMetalBlendMode::NONE), Layers, Fragment, nil);
				CreatePipeline(LayerPipelineIndex(true, EMetalBlendMode::NONE), Grid, Fragment, nil);
			}
			ReleaseMetalObject(Layers);
			ReleaseMetalObject(Grid);
			ReleaseMetalObject(Fragment);
			id<MTLFunction> Solid = [m_ShaderLibrary newFunctionWithName:@"qmclient_solid_vertex"];
			if(Solid != nil)
				CreatePipeline(gs_SolidBase, Solid, ColorFunction, nil);
			ReleaseMetalObject(Solid);

			// 多层描边保留原始透明混合顺序，其他混合模式仍由普通文字管线绘制。
			id<MTLFunction> OutlineVertex = [m_ShaderLibrary newFunctionWithName:@"qmclient_text_outline_vertex"];
			id<MTLFunction> OutlineFragment = [m_ShaderLibrary newFunctionWithName:@"qmclient_text_outline_fragment"];
			if(OutlineVertex != nil && OutlineFragment != nil)
				CreatePipeline(gs_TextOutline, OutlineVertex, OutlineFragment, pVertexDescriptor, true);
			ReleaseMetalObject(OutlineVertex);
			ReleaseMetalObject(OutlineFragment);

			id<MTLFunction> GlyphVertex = [m_ShaderLibrary newFunctionWithName:@"qmclient_text_stream_vertex"];
			if(GlyphVertex != nil)
			{
				using SGlyph = CCommandBuffer::SCommand_RenderText::SGlyph;
				static_assert(sizeof(SGlyph) == 48 && offsetof(SGlyph, m_aColors) == 32);
				MTLVertexDescriptor *pGlyph = [[MTLVertexDescriptor alloc] init];
				pGlyph.attributes[0].format = MTLVertexFormatFloat4;
				pGlyph.attributes[0].offset = offsetof(SGlyph, m_Bounds);
				pGlyph.attributes[0].bufferIndex = 0;
				pGlyph.attributes[1].format = MTLVertexFormatFloat4;
				pGlyph.attributes[1].offset = offsetof(SGlyph, m_Uv);
				pGlyph.attributes[1].bufferIndex = 0;
				for(unsigned i = 0; i < 4; ++i)
				{
					pGlyph.attributes[2 + i].format = MTLVertexFormatUChar4Normalized;
					pGlyph.attributes[2 + i].offset = offsetof(SGlyph, m_aColors) + i * sizeof(uint32_t);
					pGlyph.attributes[2 + i].bufferIndex = 0;
				}
				pGlyph.layouts[0].stride = sizeof(SGlyph);
				pGlyph.layouts[0].stepFunction = MTLVertexStepFunctionPerInstance;
				pGlyph.layouts[0].stepRate = 1;
				CreatePipeline(gs_TextStreamBase, GlyphVertex, TextFunction, pGlyph);
				ReleaseMetalObject(pGlyph);
			}
			ReleaseMetalObject(GlyphVertex);
			id<MTLFunction> TextGrid = [m_ShaderLibrary newFunctionWithName:@"qmclient_text_grid_vertex"];
			if(TextGrid != nil)
				CreatePipeline(gs_TextGrid, TextGrid, TextFunction, nil, true);
			ReleaseMetalObject(TextGrid);
			Success = (m_MaterialIndexBuffer == nil || HasLayerPipelines(NewPipelineStates)) &&
				  (!m_pCapabilities || !m_pCapabilities->m_SolidStream || HasSolidPipelines(NewPipelineStates));
		}
#if !__has_feature(objc_arc)
		[pVertexDescriptor release];
		[pTexArrayDescriptor release];
		[pTileDescriptor release];
		[pTilePlainDescriptor release];
		[pQuadDescriptor release];
		[pQuadPlainDescriptor release];
		[VertexFunction release];
		[ColorFunction release];
		[TexturedFunction release];
		[TextFunction release];
		[TexArrayVertex release];
		[TexArrayFragment release];
		[TileVertex release];
		[TileBorderVertex release];
		[TilePlainVertex release];
		[TileFragment release];
		[TileTexturedFragment release];
		[TileBorderTexturedFragment release];
		[QuadVertexGrouped release];
		[QuadVertexUngrouped release];
		[QuadPlainVertexGrouped release];
		[QuadPlainVertexUngrouped release];
		[QuadFragment release];
		[QuadTexturedFragment release];
		[QuadContainerExVertex release];
		[QuadContainerExFragment release];
		[QuadContainerExTexturedFragment release];
		[SpriteMultipleVertex release];
		[SpriteMultipleFragment release];
		[SpriteMultipleTexturedFragment release];
#endif
		if(Success)
		{
			ReleasePipelineStates(PipelineStates);
			PipelineStates.swap(NewPipelineStates);
		}
		ReleasePipelineStates(NewPipelineStates);
		return Success;
	}

	bool CreateGaussianBlurPipeline()
	{
		if(m_Device == nil || m_ShaderLibrary == nil)
			return false;
		id<MTLFunction> VertexFunction = [m_ShaderLibrary newFunctionWithName:@"qmclient_vertex"];
		id<MTLFunction> FragmentFunction = [m_ShaderLibrary newFunctionWithName:@"qmclient_gaussian_blur_fragment"];
		if(VertexFunction == nil || FragmentFunction == nil)
		{
			ReleaseMetalObject(VertexFunction);
			ReleaseMetalObject(FragmentFunction);
			return false;
		}
		MTLVertexDescriptor *pVertexDescriptor = [[MTLVertexDescriptor alloc] init];
		pVertexDescriptor.attributes[0].format = MTLVertexFormatFloat2;
		pVertexDescriptor.attributes[0].offset = offsetof(GL_SVertex, m_Pos);
		pVertexDescriptor.attributes[0].bufferIndex = 0;
		pVertexDescriptor.attributes[1].format = MTLVertexFormatFloat2;
		pVertexDescriptor.attributes[1].offset = offsetof(GL_SVertex, m_Tex);
		pVertexDescriptor.attributes[1].bufferIndex = 0;
		pVertexDescriptor.attributes[2].format = MTLVertexFormatUChar4Normalized;
		pVertexDescriptor.attributes[2].offset = offsetof(GL_SVertex, m_Color);
		pVertexDescriptor.attributes[2].bufferIndex = 0;
		pVertexDescriptor.layouts[0].stride = sizeof(GL_SVertex);
		pVertexDescriptor.layouts[0].stepFunction = MTLVertexStepFunctionPerVertex;
		MTLRenderPipelineDescriptor *pPipelineDescriptor = [[MTLRenderPipelineDescriptor alloc] init];
		pPipelineDescriptor.vertexFunction = VertexFunction;
		pPipelineDescriptor.fragmentFunction = FragmentFunction;
		pPipelineDescriptor.vertexDescriptor = pVertexDescriptor;
		pPipelineDescriptor.rasterSampleCount = 1;
		pPipelineDescriptor.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
		pPipelineDescriptor.colorAttachments[0].blendingEnabled = NO;
		NSError *pError = nil;
		id<MTLRenderPipelineState> Pipeline = [m_Device newRenderPipelineStateWithDescriptor:pPipelineDescriptor error:&pError];
#if !__has_feature(objc_arc)
		[pPipelineDescriptor release];
		[pVertexDescriptor release];
		[VertexFunction release];
		[FragmentFunction release];
#endif
		if(Pipeline == nil)
			return false;
		ReleaseMetalObject(m_GaussianBlurPipeline);
		m_GaussianBlurPipeline = Pipeline;
		return true;
	}

	bool CreateSdfPipelineStates(uint32_t SampleCount, TSdfPipelineStates &MediaIslandPipelines, TSdfPipelineStates &RoundedRectPipelines, TSdfPipelineStates &TexturePipelines)
	{
		if(SampleCount == 0 || m_Device == nil || m_ShaderLibrary == nil)
			return false;
		TSdfPipelineStates NewMediaIslandPipelines{};
		TSdfPipelineStates NewRoundedRectPipelines{};
		id<MTLFunction> VertexFunction = [m_ShaderLibrary newFunctionWithName:@"qmclient_vertex"];
		id<MTLFunction> MediaIslandFragment = [m_ShaderLibrary newFunctionWithName:@"qmclient_media_island_sdf_fragment"];
		id<MTLFunction> RoundedRectVertex = [m_ShaderLibrary newFunctionWithName:@"qmclient_rounded_rect_sdf_vertex"];
		id<MTLFunction> RoundedRectFragment = [m_ShaderLibrary newFunctionWithName:@"qmclient_rounded_rect_sdf_fragment"];
		if(VertexFunction == nil || MediaIslandFragment == nil || RoundedRectVertex == nil || RoundedRectFragment == nil)
		{
			ReleaseMetalObject(VertexFunction);
			ReleaseMetalObject(RoundedRectVertex);
			ReleaseMetalObject(MediaIslandFragment);
			ReleaseMetalObject(RoundedRectFragment);
			return false;
		}

		MTLVertexDescriptor *pVertexDescriptor = [[MTLVertexDescriptor alloc] init];
		pVertexDescriptor.attributes[0].format = MTLVertexFormatFloat2;
		pVertexDescriptor.attributes[0].offset = offsetof(GL_SVertex, m_Pos);
		pVertexDescriptor.attributes[0].bufferIndex = 0;
		pVertexDescriptor.attributes[1].format = MTLVertexFormatFloat2;
		pVertexDescriptor.attributes[1].offset = offsetof(GL_SVertex, m_Tex);
		pVertexDescriptor.attributes[1].bufferIndex = 0;
		pVertexDescriptor.attributes[2].format = MTLVertexFormatUChar4Normalized;
		pVertexDescriptor.attributes[2].offset = offsetof(GL_SVertex, m_Color);
		pVertexDescriptor.attributes[2].bufferIndex = 0;
		pVertexDescriptor.layouts[0].stride = sizeof(GL_SVertex);
		pVertexDescriptor.layouts[0].stepFunction = MTLVertexStepFunctionPerVertex;

		auto CreatePipelines = [this, SampleCount](id<MTLFunction> Vertex, id<MTLFunction> FragmentFunction, MTLVertexDescriptor *pDescriptor, TSdfPipelineStates &Pipelines, const char *pName) {
			bool Success = true;
			for(int Blend = 0; Blend <= static_cast<int>(EMetalBlendMode::ADDITIVE); ++Blend)
			{
				MTLRenderPipelineDescriptor *pPipeline = [[MTLRenderPipelineDescriptor alloc] init];
				pPipeline.vertexFunction = Vertex;
				pPipeline.fragmentFunction = FragmentFunction;
				pPipeline.vertexDescriptor = pDescriptor;
				pPipeline.rasterSampleCount = SampleCount;
				pPipeline.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
				const SMetalBlendState BlendState = MetalBlendState(static_cast<EMetalBlendMode>(Blend));
				pPipeline.colorAttachments[0].blendingEnabled = BlendState.m_Enabled;
				pPipeline.colorAttachments[0].sourceRGBBlendFactor = MetalBlendFactor(BlendState.m_Source);
				pPipeline.colorAttachments[0].destinationRGBBlendFactor = MetalBlendFactor(BlendState.m_Destination);
				pPipeline.colorAttachments[0].sourceAlphaBlendFactor = MetalBlendFactor(BlendState.m_Source);
				pPipeline.colorAttachments[0].destinationAlphaBlendFactor = MetalBlendFactor(BlendState.m_Destination);
				NSError *pError = nil;
				Pipelines[static_cast<size_t>(Blend)] = [m_Device newRenderPipelineStateWithDescriptor:pPipeline error:&pError];
				if(Pipelines[static_cast<size_t>(Blend)] == nil && pError != nil)
					dbg_msg("gfx/metal", "%s pipeline blend %d failed: %s", pName, Blend, [[pError localizedDescription] UTF8String]);
				Success = Success && Pipelines[static_cast<size_t>(Blend)] != nil;
#if !__has_feature(objc_arc)
				[pPipeline release];
#endif
			}
			return Success;
		};

		const bool Success = CreatePipelines(VertexFunction, MediaIslandFragment, pVertexDescriptor, NewMediaIslandPipelines, "Media Island SDF") &&
				     CreatePipelines(RoundedRectVertex, RoundedRectFragment, nil, NewRoundedRectPipelines, "rounded-rect SDF");
		// 图片和距离场图标是可选变体，老的着色器库仍可以绘制普通圆角和灵动岛。
		TSdfPipelineStates NewTexturePipelines{};
		if(Success)
		{
			id<MTLFunction> TextureFragment = [m_ShaderLibrary newFunctionWithName:@"qmclient_rounded_rect_texture_fragment"];
			if(TextureFragment != nil && !CreatePipelines(RoundedRectVertex, TextureFragment, nil, NewTexturePipelines, "rounded-rect texture"))
				ReleasePipelineStates(NewTexturePipelines);
			ReleaseMetalObject(TextureFragment);
		}
#if !__has_feature(objc_arc)
		[pVertexDescriptor release];
		[VertexFunction release];
		[MediaIslandFragment release];
		[RoundedRectVertex release];
		[RoundedRectFragment release];
#endif
		if(Success)
		{
			ReleasePipelineStates(MediaIslandPipelines);
			ReleasePipelineStates(RoundedRectPipelines);
			MediaIslandPipelines.swap(NewMediaIslandPipelines);
			RoundedRectPipelines.swap(NewRoundedRectPipelines);
			ReleasePipelineStates(TexturePipelines);
			TexturePipelines.swap(NewTexturePipelines);
		}
		ReleasePipelineStates(NewMediaIslandPipelines);
		ReleasePipelineStates(NewRoundedRectPipelines);
		ReleasePipelineStates(NewTexturePipelines);
		return Success;
	}

	bool CreateProceduralRingPipelineStates(uint32_t SampleCount, TSdfPipelineStates &Pipelines)
	{
		if(SampleCount == 0 || m_Device == nil || m_ShaderLibrary == nil)
			return false;
		TSdfPipelineStates NewPipelines{};
		id<MTLFunction> VertexFunction = [m_ShaderLibrary newFunctionWithName:@"qmclient_procedural_ring_vertex"];
		id<MTLFunction> FragmentFunction = [m_ShaderLibrary newFunctionWithName:@"qmclient_procedural_ring_fragment"];
		if(VertexFunction == nil || FragmentFunction == nil)
		{
			ReleaseMetalObject(VertexFunction);
			ReleaseMetalObject(FragmentFunction);
			return false;
		}

		MTLVertexDescriptor *pVertexDescriptor = [[MTLVertexDescriptor alloc] init];
		using SInstance = CCommandBuffer::SCommand_RenderProceduralRing::SInstance;
		pVertexDescriptor.attributes[0].format = MTLVertexFormatFloat4;
		pVertexDescriptor.attributes[0].offset = offsetof(SInstance, m_Pos01);
		pVertexDescriptor.attributes[0].bufferIndex = 0;
		pVertexDescriptor.attributes[1].format = MTLVertexFormatFloat4;
		pVertexDescriptor.attributes[1].offset = offsetof(SInstance, m_Pos23);
		pVertexDescriptor.attributes[1].bufferIndex = 0;
		pVertexDescriptor.attributes[2].format = MTLVertexFormatFloat4;
		pVertexDescriptor.attributes[2].offset = offsetof(SInstance, m_Ring);
		pVertexDescriptor.attributes[2].bufferIndex = 0;
		pVertexDescriptor.attributes[3].format = MTLVertexFormatUChar4Normalized;
		pVertexDescriptor.attributes[3].offset = offsetof(SInstance, m_Color);
		pVertexDescriptor.attributes[3].bufferIndex = 0;
		pVertexDescriptor.layouts[0].stride = sizeof(SInstance);
		pVertexDescriptor.layouts[0].stepFunction = MTLVertexStepFunctionPerInstance;
		pVertexDescriptor.layouts[0].stepRate = 1;

		bool Success = true;
		for(int Blend = 0; Blend <= static_cast<int>(EMetalBlendMode::ADDITIVE); ++Blend)
		{
			MTLRenderPipelineDescriptor *pPipeline = [[MTLRenderPipelineDescriptor alloc] init];
			pPipeline.vertexFunction = VertexFunction;
			pPipeline.fragmentFunction = FragmentFunction;
			pPipeline.vertexDescriptor = pVertexDescriptor;
			pPipeline.rasterSampleCount = SampleCount;
			pPipeline.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
			const SMetalBlendState BlendState = MetalBlendState(static_cast<EMetalBlendMode>(Blend));
			pPipeline.colorAttachments[0].blendingEnabled = BlendState.m_Enabled;
			pPipeline.colorAttachments[0].sourceRGBBlendFactor = MetalBlendFactor(BlendState.m_Source);
			pPipeline.colorAttachments[0].destinationRGBBlendFactor = MetalBlendFactor(BlendState.m_Destination);
			pPipeline.colorAttachments[0].sourceAlphaBlendFactor = MetalBlendFactor(BlendState.m_Source);
			pPipeline.colorAttachments[0].destinationAlphaBlendFactor = MetalBlendFactor(BlendState.m_Destination);
			NSError *pError = nil;
			NewPipelines[static_cast<size_t>(Blend)] = [m_Device newRenderPipelineStateWithDescriptor:pPipeline error:&pError];
			if(NewPipelines[static_cast<size_t>(Blend)] == nil && pError != nil)
				dbg_msg("gfx/metal", "Procedural ring pipeline blend %d failed: %s", Blend, [[pError localizedDescription] UTF8String]);
			Success = Success && NewPipelines[static_cast<size_t>(Blend)] != nil;
#if !__has_feature(objc_arc)
			[pPipeline release];
#endif
		}
#if !__has_feature(objc_arc)
		[pVertexDescriptor release];
		[VertexFunction release];
		[FragmentFunction release];
#endif
		if(Success)
		{
			ReleasePipelineStates(Pipelines);
			Pipelines.swap(NewPipelines);
		}
		ReleasePipelineStates(NewPipelines);
		return Success;
	}

	bool CreateProceduralEntityPipelineStates(uint32_t SampleCount, TSdfPipelineStates &Pipelines)
	{
		if(SampleCount == 0 || m_Device == nil || m_ShaderLibrary == nil)
			return false;
		TSdfPipelineStates NewPipelines{};
		id<MTLFunction> VertexFunction = [m_ShaderLibrary newFunctionWithName:@"qmclient_entity_instances_vertex"];
		id<MTLFunction> FragmentFunction = [m_ShaderLibrary newFunctionWithName:@"qmclient_procedural_entity_fragment"];
		if(VertexFunction == nil || FragmentFunction == nil)
		{
			ReleaseMetalObject(VertexFunction);
			ReleaseMetalObject(FragmentFunction);
			return false;
		}

		MTLVertexDescriptor *pVertexDescriptor = [[MTLVertexDescriptor alloc] init];
		using SInstance = CCommandBuffer::SCommand_RenderProceduralEntityBatch::SInstance;
		pVertexDescriptor.attributes[0].format = MTLVertexFormatFloat4;
		pVertexDescriptor.attributes[0].offset = offsetof(SInstance, m_Min);
		pVertexDescriptor.attributes[0].bufferIndex = 0;
		pVertexDescriptor.attributes[1].format = MTLVertexFormatUChar4Normalized;
		pVertexDescriptor.attributes[1].offset = offsetof(SInstance, m_Material);
		pVertexDescriptor.attributes[1].bufferIndex = 0;
		pVertexDescriptor.layouts[0].stride = sizeof(SInstance);
		pVertexDescriptor.layouts[0].stepFunction = MTLVertexStepFunctionPerInstance;
		pVertexDescriptor.layouts[0].stepRate = 1;

		bool Success = true;
		for(int Blend = 0; Blend <= static_cast<int>(EMetalBlendMode::ADDITIVE); ++Blend)
		{
			MTLRenderPipelineDescriptor *pPipeline = [[MTLRenderPipelineDescriptor alloc] init];
			pPipeline.vertexFunction = VertexFunction;
			pPipeline.fragmentFunction = FragmentFunction;
			pPipeline.vertexDescriptor = pVertexDescriptor;
			pPipeline.rasterSampleCount = SampleCount;
			pPipeline.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
			const SMetalBlendState BlendState = MetalBlendState(static_cast<EMetalBlendMode>(Blend));
			pPipeline.colorAttachments[0].blendingEnabled = BlendState.m_Enabled;
			pPipeline.colorAttachments[0].sourceRGBBlendFactor = MetalBlendFactor(BlendState.m_Source);
			pPipeline.colorAttachments[0].destinationRGBBlendFactor = MetalBlendFactor(BlendState.m_Destination);
			pPipeline.colorAttachments[0].sourceAlphaBlendFactor = MetalBlendFactor(BlendState.m_Source);
			pPipeline.colorAttachments[0].destinationAlphaBlendFactor = MetalBlendFactor(BlendState.m_Destination);
			NSError *pError = nil;
			NewPipelines[static_cast<size_t>(Blend)] = [m_Device newRenderPipelineStateWithDescriptor:pPipeline error:&pError];
			if(NewPipelines[static_cast<size_t>(Blend)] == nil && pError != nil)
				dbg_msg("gfx/metal", "Procedural entity pipeline blend %d failed: %s", Blend, [[pError localizedDescription] UTF8String]);
			Success = Success && NewPipelines[static_cast<size_t>(Blend)] != nil;
#if !__has_feature(objc_arc)
			[pPipeline release];
#endif
		}
#if !__has_feature(objc_arc)
		[pVertexDescriptor release];
		[VertexFunction release];
		[FragmentFunction release];
#endif
		if(Success)
		{
			ReleasePipelineStates(Pipelines);
			Pipelines.swap(NewPipelines);
		}
		ReleasePipelineStates(NewPipelines);
		return Success;
	}

	static bool HasSdfPipelines(const TSdfPipelineStates &Pipelines)
	{
		return std::all_of(Pipelines.begin(), Pipelines.end(), [](id<MTLRenderPipelineState> Pipeline) { return Pipeline != nil; });
	}

	void PublishSdfCapabilities(bool SdfPipelinesAvailable)
	{
		m_pCapabilities->m_MediaIslandSdf = SdfPipelinesAvailable;
		m_pCapabilities->m_RoundedRectSdf = SdfPipelinesAvailable;
		// 离屏目标始终单采样，当前窗口的变体也要同时可用。
		const bool HasTexture = SdfPipelinesAvailable && HasSdfPipelines(m_aRoundedRectTexturePipelines) &&
					(m_MultiSamplingCount == 0 || HasSdfPipelines(m_aMultiSampleRoundedRectTexturePipelines));
		m_pCapabilities->m_RoundedRectSdfTexture.store(HasTexture, std::memory_order_release);
	}

	bool HasSdfSupportForCurrentSampleCount() const
	{
		const TSdfPipelineStates &MediaIslandPipelines = m_RenderTargetState.IsActive() || m_MultiSamplingCount == 0 ? m_aMediaIslandSdfPipelines : m_aMultiSampleMediaIslandSdfPipelines;
		const TSdfPipelineStates &RoundedRectPipelines = m_RenderTargetState.IsActive() || m_MultiSamplingCount == 0 ? m_aRoundedRectSdfPipelines : m_aMultiSampleRoundedRectSdfPipelines;
		return HasSdfPipelines(MediaIslandPipelines) && HasSdfPipelines(RoundedRectPipelines);
	}

	bool HasProceduralRingSupportForCurrentSampleCount() const
	{
		const TSdfPipelineStates &Pipelines = m_RenderTargetState.IsActive() || m_MultiSamplingCount == 0 ? m_aProceduralRingPipelines : m_aMultiSampleProceduralRingPipelines;
		return HasSdfPipelines(Pipelines);
	}

	bool HasProceduralEntitySupportForCurrentSampleCount() const
	{
		const TSdfPipelineStates &Pipelines = m_RenderTargetState.IsActive() || m_MultiSamplingCount == 0 ? m_aProceduralEntityPipelines : m_aMultiSampleProceduralEntityPipelines;
		return HasSdfPipelines(Pipelines);
	}

	bool CreateQuadIndexBuffer(size_t IndexCount)
	{
		if(IndexCount == 0 || IndexCount % 6 != 0 || IndexCount / 6 > (std::numeric_limits<uint32_t>::max() / 4))
			return false;
		size_t IndexBytes = 0;
		if(!MetalCheckedMul(IndexCount, sizeof(uint32_t), IndexBytes))
			return false;
		id<MTLBuffer> NewIndexBuffer = NewBuffer(IndexBytes, MTLResourceStorageModeShared);
		if(NewIndexBuffer == nil || NewIndexBuffer.contents == nullptr ||
			!FillGraphicsQuadIndices({static_cast<uint32_t *>(NewIndexBuffer.contents), IndexCount}))
		{
			ReleaseMetalObject(NewIndexBuffer);
			return false;
		}
		ReleaseMetalObject(m_QuadIndexBuffer);
		m_QuadIndexBuffer = NewIndexBuffer;
		m_QuadIndexCount = IndexCount;
		if(m_BufferMemoryBytes != 0)
			SubBufferMemory(m_BufferMemoryBytes);
		m_BufferMemoryBytes = IndexBytes;
		AddBufferMemory(m_BufferMemoryBytes);
		return true;
	}

	bool EnsureQuadIndexCapacity(size_t RequiredIndexCount)
	{
		if(RequiredIndexCount == 0 || RequiredIndexCount % 6 != 0)
			return false;
		if(RequiredIndexCount <= m_QuadIndexCount)
			return true;
		size_t NewIndexCount = m_QuadIndexCount == 0 ? 6 : m_QuadIndexCount;
		while(NewIndexCount < RequiredIndexCount)
		{
			if(NewIndexCount > std::numeric_limits<size_t>::max() / 2)
			{
				NewIndexCount = RequiredIndexCount;
				break;
			}
			NewIndexCount *= 2;
		}
		NewIndexCount = std::max(NewIndexCount - NewIndexCount % 6, RequiredIndexCount);
		return CreateQuadIndexBuffer(NewIndexCount);
	}

	bool CreateFrameResources()
	{
		m_FrameMemory.emplace();
		if(HasLayerPipelines(m_aPipelineStates) && (m_MultiSamplingCount == 0 || HasLayerPipelines(m_aMultiSamplePipelineStates)))
		{
			const auto &Indices = SDeviceMaterialIndices::Shared();
			m_MaterialIndexBuffer = [m_Device newBufferWithBytes:&Indices length:sizeof(Indices) options:MTLResourceStorageModeShared];
			if(m_MaterialIndexBuffer != nil)
				AddBufferMemory(sizeof(Indices));
		}
		return CreateQuadIndexBuffer(static_cast<size_t>(CCommandBuffer::MAX_VERTICES) / 4 * 6);
	}

	SStreamPage *ReservePage(bool Upload, size_t Bytes, size_t &Offset, graphics_memory::EPageUse Use = graphics_memory::EPageUse::NORMAL)
	{
		if(!m_FrameMemory)
			return nullptr;
		auto &Stream = Upload ? m_FrameMemory->m_Upload : m_FrameMemory->m_Geometry;
		return Stream.Reserve(Bytes, 0, gs_StreamAlignment, Offset, [this, Upload](SStreamPage &Page, size_t Capacity) {
			Page.m_Buffer = NewBuffer(Capacity, MTLResourceStorageModeShared);
			if(Page.m_Buffer == nil || Page.m_Buffer.contents == nullptr)
				return false;
			Page.m_pUsage = Upload ? m_pStagingMemoryUsage : m_pStreamMemoryUsage;
			Page.m_Bytes = Capacity;
			if(Page.m_pUsage)
				Page.m_pUsage->fetch_add(Capacity, std::memory_order_relaxed);
			return true;
		}, Use);
	}

	// 一个绘制包的顶点与常量放在同一页，单独的上传分配不能切换当前顶点绑定。
	bool ReserveFrameBytes(size_t Bytes, size_t &Offset)
	{
		const auto *pPage = ReservePage(false, Bytes, Offset);
		if(!pPage)
			return false;
		m_aFrameSlots[m_CurrentFrameSlot].m_VertexBuffer = pPage->m_Buffer;
		return true;
	}

	bool ReserveDraw(size_t VertexBytes, size_t &VertexOffset, size_t &UniformOffset, size_t ParamBytes = 0, size_t *pParamOffset = nullptr)
	{
		SMetalStreamLayout Layout;
		if(!MetalStreamLayout(VertexBytes, ParamBytes, Layout) || !ReserveFrameBytes(Layout.m_Bytes, VertexOffset))
			return false;
		UniformOffset = VertexOffset + Layout.m_Uniform;
		if(pParamOffset)
			*pParamOffset = VertexOffset + Layout.m_Params;
		return true;
	}

	bool EnsureTextureSlot(int Slot)
	{
		if(Slot < 0 || static_cast<size_t>(Slot) >= CCommandBuffer::MAX_TEXTURES)
			return false;
		if(static_cast<size_t>(Slot) >= m_vTextureSlots.size())
			m_vTextureSlots.resize(static_cast<size_t>(Slot) + 1);
		return true;
	}

	void DestroyTexture(int Slot)
	{
		if(!EnsureTextureSlot(Slot))
			return;
		STextureSlot &Texture = m_vTextureSlots[Slot];
		if(!Texture.m_Allocated)
			return;
		SubTextureMemory(Texture.m_Layout.m_DataBytes);
		SubTextureMemory(Texture.m_ArrayLayout.m_DataBytes);
		ReleaseMetalObject(Texture.m_Texture);
		ReleaseMetalObject(Texture.m_TextureArray);
		Texture = {};
	}

	bool CreateTexture(int Slot, size_t Width, size_t Height, EMetalTextureFormat Format, int Flags, uint8_t *pData)
	{
		if(!EnsureTextureSlot(Slot))
			return false;
		STextureSlot &Texture = m_vTextureSlots[Slot];
		if(Texture.m_Allocated)
			DestroyTexture(Slot);

		const bool Wants2D = (Flags & TextureFlag::NO_2D_TEXTURE) == 0;
		const bool Wants2DArray = (Flags & TextureFlag::TO_2D_ARRAY_TEXTURE) != 0;
		if(!Wants2D && !Wants2DArray)
			return false;
		SMetalTextureLayout Layout{};
		if(Wants2D && !MetalTextureLayout(Width, Height, Format, (Flags & TextureFlag::NO_MIPMAPS) != 0, Layout))
			return false;
		size_t ArraySourceWidth = Width;
		size_t ArraySourceHeight = Height;
		size_t ArrayWidth = 0;
		size_t ArrayHeight = 0;
		SMetalTextureLayout ArrayLayout{};
		// Tile arrays are uploaded as a single level and sampled with the
		// non-mipmapped tile sampler. Keep the descriptor aligned with that
		// contract instead of allocating unused mip levels.
		if(Wants2DArray && (!MetalArraySourceDimensions(Width, Height, ArraySourceWidth, ArraySourceHeight) || !MetalTextureArrayLayout(ArraySourceWidth, ArraySourceHeight, Format, true, ArrayWidth, ArrayHeight, ArrayLayout)))
			return false;
		const size_t LayoutBytes = Wants2D ? Layout.m_DataBytes : 0;
		const size_t ArrayLayoutBytes = Wants2DArray ? ArrayLayout.m_DataBytes : 0;
		if(LayoutBytes > std::numeric_limits<size_t>::max() - ArrayLayoutBytes)
			return false;

		if(m_Device == nil || m_State != EMetalBackendState::INITIALIZED || m_CommandQueue == nil)
			return false;

		const MTLPixelFormat PixelFormat = Format == EMetalTextureFormat::R8 ? MTLPixelFormatR8Unorm : MTLPixelFormatRGBA8Unorm;
		// 统一内存设备上的单级纹理首次上传可直接写入共享存储。
		// 已存在纹理的更新统一在命令队列中提交。
		const bool UseSharedStorage = pData != nullptr && [m_Device hasUnifiedMemory] &&
			(!Wants2D || Layout.m_MipLevels <= 1) && (!Wants2DArray || ArrayLayout.m_MipLevels <= 1);
		id<MTLTexture> pTexture = nil;
		if(Wants2D)
		{
			MTLTextureDescriptor *pDescriptor = [[MTLTextureDescriptor alloc] init];
			pDescriptor.textureType = MTLTextureType2D;
			pDescriptor.pixelFormat = PixelFormat;
			pDescriptor.width = Width;
			pDescriptor.height = Height;
			pDescriptor.mipmapLevelCount = Layout.m_MipLevels;
			pDescriptor.usage = MTLTextureUsageShaderRead;
			pDescriptor.storageMode = UseSharedStorage ? MTLStorageModeShared : MTLStorageModePrivate;
			pTexture = NewTexture(pDescriptor);
	#if !__has_feature(objc_arc)
			[pDescriptor release];
	#endif
			if(pTexture == nil)
				return false;
		}
		id<MTLTexture> pTextureArray = nil;
		if(Wants2DArray)
		{
			MTLTextureDescriptor *pArrayDescriptor = [[MTLTextureDescriptor alloc] init];
			pArrayDescriptor.textureType = MTLTextureType2DArray;
			pArrayDescriptor.pixelFormat = PixelFormat;
			pArrayDescriptor.width = ArrayWidth;
			pArrayDescriptor.height = ArrayHeight;
			pArrayDescriptor.arrayLength = METAL_TEXTURE_ARRAY_LAYERS;
			pArrayDescriptor.mipmapLevelCount = 1;
			pArrayDescriptor.usage = MTLTextureUsageShaderRead;
			pArrayDescriptor.storageMode = UseSharedStorage ? MTLStorageModeShared : MTLStorageModePrivate;
			pTextureArray = NewTexture(pArrayDescriptor);
	#if !__has_feature(objc_arc)
			[pArrayDescriptor release];
	#endif
			if(pTextureArray == nil)
			{
				ReleaseMetalObject(pTexture);
				return false;
			}
		}

		Texture.m_Texture = pTexture;
		Texture.m_TextureArray = pTextureArray;
		Texture.m_Layout = Layout;
		Texture.m_ArrayLayout = ArrayLayout;
		Texture.m_Width = Width;
		Texture.m_Height = Height;
		Texture.m_ArraySourceWidth = ArraySourceWidth;
		Texture.m_ArraySourceHeight = ArraySourceHeight;
		Texture.m_ArrayWidth = ArrayWidth;
		Texture.m_ArrayHeight = ArrayHeight;
		Texture.m_Format = Format;
		Texture.m_Is2DArray = Wants2DArray;
		Texture.m_Allocated = true;
		if(m_MetalPerfEnabled)
		{
			++m_MetalPerfTextureCreateCount;
			m_MetalPerfTextureCreateBytes += LayoutBytes + ArrayLayoutBytes;
		}
		AddTextureMemory(LayoutBytes + ArrayLayoutBytes);

		const bool Uploaded = !pData || UploadTexture(Texture, 0, 0, Width, Height, pData, true);
		if(!Uploaded)
		{
			DestroyTexture(Slot);
			return false;
		}
		return true;
	}

	bool UpdateTexture(int Slot, size_t X, size_t Y, size_t Width, size_t Height, EMetalTextureFormat Format, const uint8_t *pData)
	{
		if(!EnsureTextureSlot(Slot) || !m_vTextureSlots[Slot].m_Allocated || m_CommandQueue == nil)
			return false;
		STextureSlot &Texture = m_vTextureSlots[Slot];
		if(Texture.m_Format != Format || !MetalValidateSubregion(Texture.m_Width, Texture.m_Height, X, Y, Width, Height))
			return false;
		if(Texture.m_Is2DArray && (X != 0 || Y != 0 || Width != Texture.m_Width || Height != Texture.m_Height))
			return false;
		if(pData == nullptr)
			return true;
		return UploadTexture(Texture, X, Y, Width, Height, pData, false);
	}

	static STWGraphicGpu::ETWGraphicsGpuType DeviceType(id<MTLDevice> Device)
		{
			if(str_startswith(Device.name.UTF8String, "Apple"))
				return STWGraphicGpu::ETWGraphicsGpuType::GRAPHICS_GPU_TYPE_INTEGRATED;
	#if defined(CONF_PLATFORM_IOS)
			return STWGraphicGpu::ETWGraphicsGpuType::GRAPHICS_GPU_TYPE_INTEGRATED;
	#else
			return Device.lowPower ? STWGraphicGpu::ETWGraphicsGpuType::GRAPHICS_GPU_TYPE_INTEGRATED : STWGraphicGpu::ETWGraphicsGpuType::GRAPHICS_GPU_TYPE_DISCRETE;
	#endif
		}

	static const char *VendorName(id<MTLDevice> Device)
	{
		const char *pName = Device.name.UTF8String;
		if(str_startswith(pName, "Apple"))
			return "Apple";
		if(str_startswith_nocase(pName, "AMD"))
			return "AMD";
		if(str_startswith_nocase(pName, "Intel"))
			return "Intel";
		if(str_startswith_nocase(pName, "NVIDIA"))
			return "NVIDIA";
		return "Metal";
	}

	void UpdateViewport(int DrawableWidth, int DrawableHeight, int X, int Y, int Width, int Height)
	{
		CAMetalLayer *pLayer = (__bridge CAMetalLayer *)m_pLayer;
		DrawableWidth = std::max(DrawableWidth, 0);
		DrawableHeight = std::max(DrawableHeight, 0);
		X = std::clamp(X, 0, DrawableWidth);
		Y = std::clamp(Y, 0, DrawableHeight);
		Width = std::clamp(Width, 0, DrawableWidth - X);
		Height = std::clamp(Height, 0, DrawableHeight - Y);
		if(m_ViewportWidth != static_cast<uint32_t>(Width) || m_ViewportHeight != static_cast<uint32_t>(Height))
			EndActiveEncoders();
		if(pLayer != nil)
			pLayer.drawableSize = CGSizeMake(DrawableWidth, DrawableHeight);
		m_DrawableWidth = DrawableWidth;
		m_DrawableHeight = DrawableHeight;
		m_ViewportX = X;
		m_ViewportY = Y;
		m_ViewportWidth = Width;
		m_ViewportHeight = Height;
	}

	void ConfigureLayer()
	{
		CAMetalLayer *pLayer = (__bridge CAMetalLayer *)m_pLayer;
		pLayer.pixelFormat = MTLPixelFormatBGRA8Unorm;
		// macOS 限制 maximumDrawableCount 合法范围为 [2, 3]，不能通过增大
		// drawable 池缓解无 VSync 高帧率下的呈现竞争；改用别的策略。
		pLayer.maximumDrawableCount = 3;
		// The private backbuffer is copied into the drawable with a blit encoder,
		// therefore the drawable must remain usable outside a render pass.
		pLayer.framebufferOnly = NO;
		pLayer.presentsWithTransaction = NO;
		// 窗口暂时无法呈现时，允许 nextDrawable 超时，让图形线程继续处理后续命令。
		pLayer.allowsNextDrawableTimeout = YES;
		// displaySyncEnabled 仅在 macOS 上可用；iOS 的 CAMetalLayer 始终由系统
		// 管理显示同步，不能访问该属性，否则 iOS deployment target 会产生不可用 API。
#if defined(CONF_PLATFORM_MACOS)
		pLayer.displaySyncEnabled = m_VSync;
#endif
		// 缓存主显示器刷新率，供无 VSync 的 present 节流使用。
		// 部分模式（如 ProMotion 可变刷新率）可能返回 0，视为未知。
		m_PresentRefreshRateHz = 0;
#if defined(CONF_PLATFORM_MACOS)
		CGDirectDisplayID DisplayId = CGMainDisplayID();
		CGDisplayModeRef Mode = CGDisplayCopyDisplayMode(DisplayId);
		if(Mode != nullptr)
		{
			const int Rate = (int)std::lround(CGDisplayModeGetRefreshRate(Mode));
			CGDisplayModeRelease(Mode);
			if(Rate > 0)
				m_PresentRefreshRateHz = Rate;
		}
#endif
		int DisplaySync = 0;
#if defined(CONF_PLATFORM_MACOS)
		DisplaySync = pLayer.displaySyncEnabled ? 1 : 0;
#endif
		dbg_msg("gfx/metal", "layer configured: vsync=%d display_sync=%d allows_next_drawable_timeout=%d max_drawables=%lu framebuffer_only=%d presents_with_transaction=%d refresh_hz=%d", m_VSync ? 1 : 0, DisplaySync, pLayer.allowsNextDrawableTimeout ? 1 : 0, static_cast<unsigned long>(pLayer.maximumDrawableCount), pLayer.framebufferOnly ? 1 : 0, pLayer.presentsWithTransaction ? 1 : 0, m_PresentRefreshRateHz);
		int Width = 0, Height = 0;
		SDL_GetWindowSizeInPixels(m_pWindow, &Width, &Height);
		UpdateViewport(Width, Height, 0, 0, Width, Height);
	}

	bool VideoCaptureActive() const
	{
#if defined(CONF_VIDEORECORDER)
		const IVideo *pVideo = IVideo::Current();
		return pVideo != nullptr && pVideo->NeedsPresentedImage();
#else
		return false;
#endif
	}

	bool RecordingActive() const
	{
#if defined(CONF_VIDEORECORDER)
		const IVideo *pVideo = IVideo::Current();
		return pVideo != nullptr && pVideo->IsRecording();
#else
		return false;
#endif
	}

	void SelectDevice(const char *pConfiguredGpuName)
	{
		id<MTLDevice> pDefaultDevice = MTLCreateSystemDefaultDevice();
		NSArray<id<MTLDevice>> *pDevices = nil;
#if defined(CONF_PLATFORM_MACOS)
		pDevices = MTLCopyAllDevices();
#else
		// MTLCopyAllDevices 在 iOS 18 才可用；QmClient 支持更低 deployment target，
		// iOS 直接使用系统默认设备，避免触发不可用 API。
		pDevices = pDefaultDevice != nil ? @[pDefaultDevice] : @[];
#endif
		id<MTLDevice> pSelectedDevice = pDefaultDevice;
		const bool IsAuto = pConfiguredGpuName == nullptr || str_comp(pConfiguredGpuName, "auto") == 0;
		bool ExplicitMatch = false;

		if(m_pGpuList != nullptr)
		{
			m_pGpuList->m_vGpus.clear();
			m_pGpuList->m_AutoGpu = {};
			for(id<MTLDevice> pDevice in pDevices)
			{
				STWGraphicGpu::STWGraphicGpuItem Gpu = {};
				str_copy(Gpu.m_aName, pDevice.name.UTF8String);
				Gpu.m_GpuType = DeviceType(pDevice);
				m_pGpuList->m_vGpus.push_back(Gpu);
				if(pDefaultDevice == pDevice)
					m_pGpuList->m_AutoGpu = Gpu;
				if(!IsAuto && str_comp(pDevice.name.UTF8String, pConfiguredGpuName) == 0)
				{
					pSelectedDevice = pDevice;
					ExplicitMatch = true;
				}
			}
		}

		if(!IsAuto && !ExplicitMatch)
			log_warn("gfx/metal", "Configured GPU '%s' was not found; using the system default Metal device.", pConfiguredGpuName);

		SetDevice(pSelectedDevice);
		if(m_Device == nil)
		{
			if(m_pVendorString != nullptr)
				str_copy(m_pVendorString, "Metal", gs_MetalGpuInfoStringSize);
			if(m_pVersionString != nullptr)
				str_copy(m_pVersionString, "Metal native", gs_MetalGpuInfoStringSize);
			if(m_pRendererString != nullptr)
				str_copy(m_pRendererString, "No Metal device", gs_MetalGpuInfoStringSize);
		}
		else
		{
			if(m_pVendorString != nullptr)
				str_copy(m_pVendorString, VendorName(m_Device), gs_MetalGpuInfoStringSize);
			if(m_pVersionString != nullptr)
				str_copy(m_pVersionString, "Metal native", gs_MetalGpuInfoStringSize);
			if(m_pRendererString != nullptr)
				str_copy(m_pRendererString, m_Device.name.UTF8String, gs_MetalGpuInfoStringSize);
			CAMetalLayer *pLayer = (__bridge CAMetalLayer *)m_pLayer;
			if(pLayer != nil)
			{
				pLayer.device = m_Device;
				ConfigureLayer();
			}
		}

	#if defined(CONF_PLATFORM_MACOS) && !__has_feature(objc_arc)
		[pDevices release];
	#endif
	#if !__has_feature(objc_arc)
		[pDefaultDevice release];
	#endif
	}

	bool WaitForPresentedReadback()
	{
		if(!m_LastPresentedSlot || m_LastPresentedCommandBuffer == nil)
			return false;
		if(m_LastPresentedCommandBuffer.status == MTLCommandBufferStatusCompleted)
			return true;
		const auto PresentedReadbackWaitStart = m_MetalPerfEnabled ? time_get_nanoseconds() : std::chrono::nanoseconds::zero();
		[m_LastPresentedCommandBuffer waitUntilCompleted];
		if(m_MetalPerfEnabled)
		{
			++m_MetalPerfGpuCompletionWaitCount;
			m_MetalPerfGpuCompletionWaitMs += std::chrono::duration<double, std::milli>(time_get_nanoseconds() - PresentedReadbackWaitStart).count();
		}
		if(m_LastPresentedCommandBuffer.status == MTLCommandBufferStatusCompleted)
			return true;
		dbg_msg("gfx/metal", "presented readback command buffer incomplete: status=%ld", static_cast<long>(m_LastPresentedCommandBuffer.status));
		return false;
	}

	bool GetPresentedImageData(uint32_t &Width, uint32_t &Height, CImageInfo::EImageFormat &Format, std::vector<uint8_t> &vDstData) override
	{
		if(!WaitForPresentedReadback())
			return false;
		const auto &Transfer = m_aFrameSlots[*m_LastPresentedSlot].m_WindowTransfer;
		if(!readback_image::PackRgba(vDstData, Transfer.m_pMapped, m_LastPresentedReadbackWidth, m_LastPresentedReadbackHeight,
				m_LastPresentedReadbackRowBytes, Transfer.m_Capacity, readback_image::EChannels::BGRA))
			return false;
		// 保留 Metal 窗口捕获原有的紧密长度，复用更大的存储时只缩短可见范围。
		vDstData.resize(static_cast<size_t>(m_LastPresentedReadbackWidth) * m_LastPresentedReadbackHeight * 4);
		Width = m_LastPresentedReadbackWidth;
		Height = m_LastPresentedReadbackHeight;
		Format = CImageInfo::FORMAT_RGBA;
		return true;
	}

	void SetUnsupportedCommandError(const CCommandBuffer::SCommand *pCommand, EGfxErrorType ErrorType = GFX_ERROR_TYPE_RENDER_CMD_FAILED)
	{
		m_Error = {};
		m_Error.m_ErrorType = ErrorType;
		m_Error.m_vErrors.emplace_back(SGfxErrorContainer::SError{
			false,
			"Metal command processor does not implement command " + std::to_string(pCommand->m_Cmd) +
				" (backend_state=" + MetalBackendStateName(m_State) + ", frame_id=" + std::to_string(m_FrameId) + ")"});
	}

	void SetResourceCommandError(const CCommandBuffer::SCommand *pCommand)
	{
		m_Error = {};
		m_Error.m_ErrorType = GFX_ERROR_TYPE_RENDER_CMD_FAILED;
		m_Error.m_vErrors.emplace_back(SGfxErrorContainer::SError{
			false,
			"Metal buffer resource command failed " + std::to_string(pCommand->m_Cmd) +
				" (backend_state=" + MetalBackendStateName(m_State) + ", frame_id=" + std::to_string(m_FrameId) + ")"});
	}

	void SetSwapError()
	{
		m_Error = {};
		m_Error.m_ErrorType = GFX_ERROR_TYPE_SWAP_FAILED;
		m_Error.m_vErrors.emplace_back(SGfxErrorContainer::SError{
			false,
			std::string("Metal drawable presentation failed (backend_state=") + MetalBackendStateName(m_State) + ", frame_id=" + std::to_string(m_FrameId) + ")"});
	}

	void Cmd_PreInit(const SCommand_PreInit *pCommand)
	{
		m_State = EMetalBackendState::UNINITIALIZED;
		m_MetalPerfRequestedRenderThreads = g_Config.m_GfxRenderThreadCount;
		dbg_msg("gfx/metal", "render command implementation: requested_threads=%d processor_threads=1 (current Metal backend has no parallel encoder partition; this is not a driver workaround)", m_MetalPerfRequestedRenderThreads);
		m_pVendorString = pCommand->m_pVendorString;
		m_pVersionString = pCommand->m_pVersionString;
		m_pRendererString = pCommand->m_pRendererString;
		m_pGpuList = pCommand->m_pGpuList;
		m_pWindow = pCommand->m_pWindow;
		m_VSync = pCommand->m_VSync;
		if(m_MetalView != nullptr)
		{
			SDL_Metal_DestroyView(m_MetalView);
			m_MetalView = nullptr;
			m_pLayer = nullptr;
		}
		if(m_pWindow == nullptr)
		{
			// 离屏工具没有 SDL 尺寸事件，首次编码前就需要有效视口。
			if(pCommand->m_Width == 0 || pCommand->m_Height == 0)
			{
				if(pCommand->m_pInitError != nullptr)
					*pCommand->m_pInitError = -1;
				if(pCommand->m_pErrStringPtr != nullptr)
					*pCommand->m_pErrStringPtr = "Offscreen Metal rendering requires a non-empty viewport";
				return;
			}
			UpdateViewport(pCommand->m_Width, pCommand->m_Height, 0, 0, pCommand->m_Width, pCommand->m_Height);
		}
		else
		{
			m_MetalView = SDL_Metal_CreateView(pCommand->m_pWindow);
			m_pLayer = m_MetalView != nullptr ? SDL_Metal_GetLayer(m_MetalView) : nullptr;
			if(m_MetalView == nullptr || m_pLayer == nullptr)
			{
				if(m_MetalView != nullptr)
					SDL_Metal_DestroyView(m_MetalView);
				m_MetalView = nullptr;
				m_pLayer = nullptr;
				if(pCommand->m_pInitError != nullptr)
					*pCommand->m_pInitError = -1;
				if(pCommand->m_pErrStringPtr != nullptr)
					*pCommand->m_pErrStringPtr = "SDL could not create the Metal view or layer";
				return;
			}
		}
		SelectDevice(g_Config.m_GfxGpuName);
		if(m_Device == nil)
		{
			if(pCommand->m_pInitError != nullptr)
				*pCommand->m_pInitError = -1;
			if(pCommand->m_pErrStringPtr != nullptr)
				*pCommand->m_pErrStringPtr = "No Metal device is available";
			return;
		}
		m_State = EMetalBackendState::PRE_INITIALIZED;
	}

	void Cmd_Init(const SCommand_Init *pCommand)
	{
		m_pCapabilities = pCommand->m_pCapabilities;
		m_pStorage = pCommand->m_pStorage;
		if(pCommand->m_pReadPresentedImageDataFunc != nullptr)
			*pCommand->m_pReadPresentedImageDataFunc = [this](uint32_t &Width, uint32_t &Height, CImageInfo::EImageFormat &Format, std::vector<uint8_t> &vDstData) {
				return GetPresentedImageData(Width, Height, Format, vDstData);
			};
		m_pBufferMemoryUsage = pCommand->m_pBufferMemoryUsage;
		m_pStreamMemoryUsage = pCommand->m_pStreamMemoryUsage;
		m_pTextureMemoryUsage = pCommand->m_pTextureMemoryUsage;
		m_pStagingMemoryUsage = pCommand->m_pStagingMemoryUsage;
		if(m_pCapabilities != nullptr)
			m_pCapabilities->Reset();
		if(m_pBufferMemoryUsage != nullptr)
			m_pBufferMemoryUsage->store(0, std::memory_order_relaxed);
		if(m_pStreamMemoryUsage != nullptr)
			m_pStreamMemoryUsage->store(0, std::memory_order_relaxed);
		if(m_pTextureMemoryUsage != nullptr)
			m_pTextureMemoryUsage->store(0, std::memory_order_relaxed);
		if(m_pStagingMemoryUsage != nullptr)
			m_pStagingMemoryUsage->store(0, std::memory_order_relaxed);
		if(pCommand->m_pInitError != nullptr)
			*pCommand->m_pInitError = -1;
		if(pCommand->m_pErrStringPtr != nullptr)
			*pCommand->m_pErrStringPtr = "native Metal initialization failed";

		if(m_State != EMetalBackendState::PRE_INITIALIZED || m_Device == nil || (m_pWindow != nullptr && m_pLayer == nullptr))
		{
			if(pCommand->m_pErrStringPtr != nullptr)
				*pCommand->m_pErrStringPtr = "Metal init requires a pre-initialized device and layer";
			return;
		}

		m_CommandQueue = [m_Device newCommandQueue];
		m_MultiSamplingCount = SupportedMultiSamplingCount(static_cast<uint32_t>(std::max(g_Config.m_GfxFsaaSamples, 0)));
		const char *pFailedStage = nullptr;
		if(m_CommandQueue == nil)
			pFailedStage = "command queue";
		else if(!LoadShaderLibrary(pCommand))
			pFailedStage = "shader library";
		else if(!CreateSamplerStates())
			pFailedStage = "sampler states";
		else if(!CreatePipelineStates(1, m_aPipelineStates))
			pFailedStage = "single-sample pipelines";
		else if(!CreateGaussianBlurPipeline())
			pFailedStage = "Gaussian blur pipeline";
		else if(m_MultiSamplingCount > 0 && !CreatePipelineStates(m_MultiSamplingCount, m_aMultiSamplePipelineStates))
			pFailedStage = "MSAA pipelines";
		else if(!CreateFrameResources())
			pFailedStage = "frame resources";
		if(pFailedStage != nullptr)
		{
			dbg_msg("gfx/metal", "native Metal initialization failed at %s", pFailedStage);
			ReleaseGpuObjects();
			if(m_pCapabilities != nullptr)
				m_pCapabilities->m_ProceduralRing.store(false, std::memory_order_release);
			if(m_pCapabilities != nullptr)
				m_pCapabilities->m_ProceduralEntityBatch.store(false, std::memory_order_release);
			if(pCommand->m_pErrStringPtr != nullptr)
				*pCommand->m_pErrStringPtr = pFailedStage;
			return;
		}
		const bool SingleSampleSdfPipelines = CreateSdfPipelineStates(1, m_aMediaIslandSdfPipelines, m_aRoundedRectSdfPipelines, m_aRoundedRectTexturePipelines);
		bool SdfPipelinesAvailable = SingleSampleSdfPipelines;
		if(SdfPipelinesAvailable && m_MultiSamplingCount > 0)
			SdfPipelinesAvailable = CreateSdfPipelineStates(m_MultiSamplingCount, m_aMultiSampleMediaIslandSdfPipelines, m_aMultiSampleRoundedRectSdfPipelines, m_aMultiSampleRoundedRectTexturePipelines);
		if(!SdfPipelinesAvailable)
		{
			dbg_msg("gfx/metal", "Qm SDF pipelines unavailable; using the existing geometry fallback");
			ReleasePipelineStates(m_aMediaIslandSdfPipelines);
			ReleasePipelineStates(m_aRoundedRectSdfPipelines);
			ReleasePipelineStates(m_aRoundedRectTexturePipelines);
			ReleasePipelineStates(m_aMultiSampleMediaIslandSdfPipelines);
			ReleasePipelineStates(m_aMultiSampleRoundedRectSdfPipelines);
			ReleasePipelineStates(m_aMultiSampleRoundedRectTexturePipelines);
		}
		const bool SingleSampleProceduralRingPipelines = CreateProceduralRingPipelineStates(1, m_aProceduralRingPipelines);
		bool ProceduralRingPipelinesAvailable = SingleSampleProceduralRingPipelines;
		if(ProceduralRingPipelinesAvailable && m_MultiSamplingCount > 0)
			ProceduralRingPipelinesAvailable = CreateProceduralRingPipelineStates(m_MultiSamplingCount, m_aMultiSampleProceduralRingPipelines);
		if(!ProceduralRingPipelinesAvailable)
		{
			dbg_msg("gfx/metal", "Procedural ring pipelines unavailable; using the existing geometry fallback");
			ReleasePipelineStates(m_aProceduralRingPipelines);
			ReleasePipelineStates(m_aMultiSampleProceduralRingPipelines);
		}
		const bool SingleSampleProceduralEntityPipelines = CreateProceduralEntityPipelineStates(1, m_aProceduralEntityPipelines);
		bool ProceduralEntityPipelinesAvailable = SingleSampleProceduralEntityPipelines;
		if(ProceduralEntityPipelinesAvailable && m_MultiSamplingCount > 0)
			ProceduralEntityPipelinesAvailable = CreateProceduralEntityPipelineStates(m_MultiSamplingCount, m_aMultiSampleProceduralEntityPipelines);
		if(!ProceduralEntityPipelinesAvailable)
		{
			dbg_msg("gfx/metal", "Procedural entity pipelines unavailable; using the existing geometry fallback");
			ReleasePipelineStates(m_aProceduralEntityPipelines);
			ReleasePipelineStates(m_aMultiSampleProceduralEntityPipelines);
		}

		m_FrameState.DrainFrames();
		m_CurrentFrameSlot = 0;
		m_FrameId = 0;
		m_GpuCompletion.Reset();
		m_LastCommandId.store(-1, std::memory_order_relaxed);
		m_State = EMetalBackendState::INITIALIZED;
		if(m_pCapabilities != nullptr)
		{
			m_pCapabilities->m_MipMapping = true;
			m_pCapabilities->m_NPOTTextures = true;
			m_pCapabilities->m_2DArrayTextures = true;
			// Metal implements the buffered tile/quad command paths with the same
			// indexed uint32 stream used by the backend handlers below. Publishing
			// these capabilities avoids the immediate fallback during zoom-heavy
			// scenes and keeps CPU command encoding bounded by the buffer container.
			m_pCapabilities->m_TileBuffering = true;
			m_pCapabilities->m_QuadBuffering = true;
			m_pCapabilities->m_ShaderSupport = true;
			m_pCapabilities->m_QuadContainerBuffering = true;
			m_pCapabilities->m_SolidStream = HasSolidPipelines(m_aPipelineStates) && (m_MultiSamplingCount == 0 || HasSolidPipelines(m_aMultiSamplePipelineStates));
			if(m_MaterialIndexBuffer != nil)
			{
				constexpr auto Slots = CCommandBuffer::SCommand_RenderQuadContainerEx::MAX_TEXTURES;
				static_assert(Slots == 7);
				m_pCapabilities->m_SpriteTextureSlots = Slots;
				m_pCapabilities->m_MaterialGridVectors = gs_GridVectors;
				m_pCapabilities->m_MaterialTextureSlots = Slots;
				m_pCapabilities->m_ColoredSprites = true;
			}
			m_pCapabilities->m_TextBuffering = true;
			PublishTextCapabilities();
			m_pCapabilities->m_TrianglesAsQuads = true;
			PublishSdfCapabilities(SdfPipelinesAvailable);
			m_pCapabilities->m_ProceduralRing.store(ProceduralRingPipelinesAvailable, std::memory_order_release);
			m_pCapabilities->m_ProceduralEntityBatch.store(ProceduralEntityPipelinesAvailable, std::memory_order_release);
			m_pCapabilities->m_RenderTargets = true;
			m_pCapabilities->m_ReadbackCompletionSignal = true;
			m_pCapabilities->m_SplitFrame = true;
			m_pCapabilities->m_RenderTargetGaussianBlur = true;
			m_pCapabilities->m_BackbufferCapture = true;
			m_pCapabilities->m_pRenderTargetSupportReason = "supported";
		}
		if(pCommand->m_pInitError != nullptr)
			*pCommand->m_pInitError = 0;
		if(pCommand->m_pErrStringPtr != nullptr)
			*pCommand->m_pErrStringPtr = nullptr;
	}

	void Cmd_Shutdown(const SCommand_Shutdown *pCommand)
	{
		(void)pCommand;
		if(m_pCapabilities != nullptr)
			m_pCapabilities->m_ProceduralRing.store(false, std::memory_order_release);
		if(m_pCapabilities != nullptr)
			m_pCapabilities->m_ProceduralEntityBatch.store(false, std::memory_order_release);
		m_State = EMetalBackendState::SHUTDOWN;
	}

	void Cmd_PostShutdown(const SCommand_PostShutdown *pCommand)
	{
		(void)pCommand;
		WaitForGpuIdle();
		DestroyAllBufferContainers();
		DestroyAllBuffers();
		ReleaseGpuObjects();
		m_FrameState.DrainFrames();
		m_GpuCompletion.Reset();
		m_LastCommandId.store(-1, std::memory_order_relaxed);
		if(m_MetalView != nullptr)
			SDL_Metal_DestroyView(m_MetalView);
		m_MetalView = nullptr;
		m_pLayer = nullptr;
		m_pWindow = nullptr;
		for(size_t Slot = 0; Slot < m_vTextureSlots.size(); ++Slot)
			DestroyTexture(static_cast<int>(Slot));
		m_vTextureSlots.clear();
		ReleaseCommandQueue();
		ReleaseDevice();
		if(m_pCapabilities != nullptr)
			m_pCapabilities->m_ProceduralRing.store(false, std::memory_order_release);
		if(m_pCapabilities != nullptr)
			m_pCapabilities->m_ProceduralEntityBatch.store(false, std::memory_order_release);
		m_State = EMetalBackendState::UNINITIALIZED;
	}

	void ErroneousCleanup() override
	{
		EndActiveEncoders();
		WaitForGpuIdle();
		DestroyAllBufferContainers();
		DestroyAllBuffers();
		ReleaseGpuObjects();
		if(m_pCapabilities != nullptr)
			m_pCapabilities->m_ProceduralRing.store(false, std::memory_order_release);
		if(m_pCapabilities != nullptr)
			m_pCapabilities->m_ProceduralEntityBatch.store(false, std::memory_order_release);
		if(m_MetalView != nullptr)
			SDL_Metal_DestroyView(m_MetalView);
		m_MetalView = nullptr;
		m_pLayer = nullptr;
		m_pWindow = nullptr;
		m_State = EMetalBackendState::SHUTDOWN;
	}

	bool BeginRenderEncoder(const MTLClearColor &ClearColor)
	{
		if(m_RenderEncoderStarted)
			return m_CurrentRenderEncoder != nil;
		const int ActiveTargetId = m_RenderTargetState.ActiveTargetId();
		if(ActiveTargetId >= 0 && static_cast<size_t>(ActiveTargetId) < m_vRenderTargets.size())
		{
			const SRenderTarget &Target = m_vRenderTargets[ActiveTargetId];
			return Target.m_Allocated && BeginRenderEncoderForTexture(Target.m_Texture, Target.m_Width, Target.m_Height, ClearColor, MTLLoadActionLoad, false);
		}
		if(m_CurrentCommandBuffer == nil || m_pLayer == nullptr)
			return false;
		// 屏幕绘制先进入私有 backbuffer，避免每个逻辑帧在首个绘制命令
		// 上获取 CAMetalLayer drawable，从而被合成器的刷新节奏背压。
		if(m_DrawableWidth == 0 || m_DrawableHeight == 0 || m_ViewportWidth == 0 || m_ViewportHeight == 0)
		{
			m_SkipCurrentFrame = true;
			return false;
		}
		if(!EnsureBackbufferTexture(m_ViewportWidth, m_ViewportHeight))
		{
			m_SkipCurrentFrame = true;
			return false;
		}
		if(m_MultiSamplingCount > 0)
		{
			if(!EnsureMultiSampleTexture(m_ViewportWidth, m_ViewportHeight))
				return false;
			return BeginRenderEncoderForTexture(m_aFrameSlots[m_CurrentFrameSlot].m_MultiSampleTexture, m_ViewportWidth, m_ViewportHeight, ClearColor, CurrentBackbufferHasContents() ? MTLLoadActionLoad : MTLLoadActionClear, true, CurrentBackbufferTexture());
		}
		return BeginRenderEncoderForTexture(CurrentBackbufferTexture(), m_ViewportWidth, m_ViewportHeight, ClearColor, CurrentBackbufferHasContents() ? MTLLoadActionLoad : MTLLoadActionClear, true);
	}

	bool BeginRenderEncoderForTexture(id<MTLTexture> Texture, uint32_t Width, uint32_t Height, const MTLClearColor &ClearColor, MTLLoadAction LoadAction, bool Backbuffer, id<MTLTexture> ResolveTexture = nil)
	{
		if(Texture == nil || Width == 0 || Height == 0 || m_CurrentCommandBuffer == nil || (ResolveTexture != nil && Texture.sampleCount <= 1))
			return false;
		if(m_CurrentBlitEncoder != nil)
		{
			[m_CurrentBlitEncoder endEncoding];
			ReleaseMetalObject(m_CurrentBlitEncoder);
			m_CurrentBlitEncoder = nil;
		}
		MTLRenderPassDescriptor *pPass = [MTLRenderPassDescriptor renderPassDescriptor];
		pPass.colorAttachments[0].texture = Texture;
		pPass.colorAttachments[0].loadAction = LoadAction;
		pPass.colorAttachments[0].storeAction = ResolveTexture != nil ? MTLStoreActionStoreAndMultisampleResolve : MTLStoreActionStore;
		pPass.colorAttachments[0].resolveTexture = ResolveTexture;
		pPass.colorAttachments[0].clearColor = ClearColor;
		m_CurrentRenderEncoder = RetainMetalObject([m_CurrentCommandBuffer renderCommandEncoderWithDescriptor:pPass]);
		if(m_CurrentRenderEncoder == nil)
			return false;
		m_CurrentRenderEncoder.label = @"QmClient Metal frame";
		if(m_MetalPerfEnabled)
		{
			++m_MetalPerfEncoderCount;
			++m_MetalPerfRenderEncoderCount;
		}
		[m_CurrentRenderEncoder setViewport:(MTLViewport){0.0, 0.0, static_cast<double>(Width), static_cast<double>(Height), 0.0, 1.0}];
		m_HasBoundScissorRect = false;
		m_RenderEncoderStarted = true;
		if(Backbuffer)
			SetCurrentBackbufferHasContents(true);
		return true;
	}

	struct SUploadSlice
	{
		const SStreamPage *m_pPage = nullptr;
		size_t m_Offset = 0;
		size_t m_Pitch = 0;
	};

	bool UploadTexturePlane(id<MTLTexture> Destination, EMetalTextureFormat Format, bool Array, size_t X, size_t Y, size_t Width, size_t Height, const uint8_t *pData, bool InitialUpload, SUploadSlice &Slice)
	{
		SMetalTextureUpload Layout;
		if(!pData || Destination == nil || !MetalTextureUpload(Width, Height, Format, Array, Layout))
			return false;
		// 新建共享纹理还没有 GPU 使用者。按源图集行距直接读取每一格，无需先拆成 256 张小图。
		if(InitialUpload && Destination.storageMode == MTLStorageModeShared)
		{
			const MTLRegion Region = MTLRegionMake2D(X, Y, Width, Height);
			for(size_t Layer = 0; Layer < Layout.m_Layers; ++Layer)
				[Destination replaceRegion:Region mipmapLevel:0 slice:Layer withBytes:pData + Layout.SourceOffset(Layer) bytesPerRow:Layout.m_SourcePitch bytesPerImage:0];
			if(m_MetalPerfEnabled)
				m_MetalPerfUploadBytes += Layout.m_SourceBytes;
			return true;
		}

		// 同一源图同时创建普通纹理和数组时，若每格起点都对齐，可以直接从第一份上传中分层读取。
		const bool SharedAtlas = Slice.m_pPage && Layout.CanReadAtlas(Slice.m_Pitch);
		if(!SharedAtlas)
		{
			Slice.m_pPage = ReservePage(true, Layout.m_Bytes, Slice.m_Offset,
				InitialUpload ? graphics_memory::EPageUse::NORMAL : graphics_memory::EPageUse::TEXTURE_UPDATE);
			if(!Slice.m_pPage)
				return false;
			Slice.m_Pitch = Layout.m_RowPitch;
			auto *pDestination = static_cast<uint8_t *>(Slice.m_pPage->m_Buffer.contents) + Slice.m_Offset;
			Layout.Write(pDestination, pData);
			if(m_MetalPerfEnabled)
				m_MetalPerfUploadBytes += Layout.m_Bytes;
		}
		if(!BeginBlitEncoder(true))
			return false;
		for(size_t Layer = 0; Layer < Layout.m_Layers; ++Layer)
		{
			const size_t Offset = Slice.m_Offset + (SharedAtlas ? Layout.SourceOffset(Layer) : Layer * Layout.m_LayerBytes);
			[m_CurrentBlitEncoder copyFromBuffer:Slice.m_pPage->m_Buffer sourceOffset:Offset sourceBytesPerRow:Slice.m_Pitch sourceBytesPerImage:0 sourceSize:MTLSizeMake(Width, Height, 1) toTexture:Destination destinationSlice:Layer destinationLevel:0 destinationOrigin:MTLOriginMake(X, Y, 0)];
		}
		return true;
	}

	bool UploadTexture(STextureSlot &Texture, size_t X, size_t Y, size_t Width, size_t Height, const uint8_t *pData, bool InitialUpload)
	{
		SUploadSlice Slice;
		if(Texture.m_Texture != nil && !UploadTexturePlane(Texture.m_Texture, Texture.m_Format, false, X, Y, Width, Height, pData, InitialUpload, Slice))
			return false;
		if(Texture.m_TextureArray != nil)
		{
			CGraphicsUploadData<uint8_t> pResizedArrayData;
			if(Texture.m_ArraySourceWidth != Width || Texture.m_ArraySourceHeight != Height)
			{
				pResizedArrayData.reset(ResizeImage(pData, static_cast<int>(Width), static_cast<int>(Height),
					static_cast<int>(Texture.m_ArraySourceWidth), static_cast<int>(Texture.m_ArraySourceHeight),
					static_cast<int>(MetalTextureBytesPerPixel(Texture.m_Format))));
				pData = pResizedArrayData.get();
				Slice = {};
			}
			if(!UploadTexturePlane(Texture.m_TextureArray, Texture.m_Format, true, 0, 0, Texture.m_ArrayWidth, Texture.m_ArrayHeight, pData, InitialUpload, Slice))
				return false;
		}
		// 数组只使用基础层。普通纹理的 mipmap 与本次上传处于同一条 GPU 命令序列。
		if(Texture.m_Texture != nil && Texture.m_Layout.m_MipLevels > 1)
			[m_CurrentBlitEncoder generateMipmapsForTexture:Texture.m_Texture];
		return true;
	}

	bool DrawStream(const CCommandBuffer::SCommand &Command, const CCommandBuffer::SState &State, id<MTLRenderPipelineState> Pipeline,
		id<MTLTexture> Texture, id<MTLSamplerState> Sampler, const void *pParams = nullptr, size_t ParamBytes = 0, bool Dither = false)
	{
		if(Pipeline == nil || m_CurrentCommandBuffer == nil || !BeginRenderEncoder({0.0, 0.0, 0.0, 1.0}))
			return false;
		// 预留失败后下一条命令必须重新上传，不能复用上一段的页。
		const auto Fail = [this]() {
			m_StreamRun.Discard();
			return false;
		};
		const auto Draw = m_StreamRun.Take<true, sizeof(SMetalTextUniforms), gs_StreamAlignment>(Command);
		if(!Draw.m_Count)
			return Fail();
		const CGraphicsStreamRun::SProjection Projection{State.m_ScreenTL, State.m_ScreenBR, Dither};
		SFrameSlot &Frame = m_aFrameSlots[m_CurrentFrameSlot];
		size_t ParamOffset = 0;
		if(Draw.m_UploadBytes || m_StreamUniforms == nil || !(Projection == m_StreamProjection))
		{
			SMetalUniforms Uniforms{};
			if(!BuildMvp(State, Uniforms.m_MVP))
				return Fail();
			Uniforms.m_Color = {{1.0f, 1.0f, 1.0f, 1.0f}};
			Uniforms.m_Params = {{Dither ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f}};
			size_t VertexOffset, UniformOffset;
			size_t SharedOffset = 0;
			const auto *pShared = Draw.m_CacheKey && m_FrameMemory ? m_FrameMemory->m_Geometry.Reuse(Draw.m_CacheKey, Draw.m_UploadBytes, SharedOffset) : nullptr;
			if(!ReserveDraw(pShared ? 0 : Draw.m_UploadBytes, VertexOffset, UniformOffset, ParamBytes, &ParamOffset))
				return Fail();
			auto *pStream = static_cast<uint8_t *>(Frame.m_VertexBuffer.contents);
			if(pShared)
			{
				m_StreamVertices = pShared->m_Buffer;
				m_StreamVertexOffset = SharedOffset;
			}
			else if(Draw.m_UploadBytes)
			{
				mem_copy(pStream + VertexOffset, Draw.m_pVertices, Draw.m_UploadBytes);
				m_StreamVertices = Frame.m_VertexBuffer;
				m_StreamVertexOffset = VertexOffset;
				if(Draw.m_CacheKey)
					m_FrameMemory->m_Geometry.Remember(Draw.m_CacheKey, Draw.m_UploadBytes, VertexOffset, [&](const SStreamPage &Page) { return Page.m_Buffer == Frame.m_VertexBuffer; });
			}
			mem_copy(pStream + UniformOffset, &Uniforms, sizeof(Uniforms));
			m_StreamUniforms = Frame.m_VertexBuffer;
			m_StreamUniformOffset = UniformOffset;
			m_StreamProjection = Projection;
		}
		else if(ParamBytes && !ReserveFrameBytes(ParamBytes, ParamOffset))
			return Fail();

		[m_CurrentRenderEncoder setRenderPipelineState:Pipeline];
		[m_CurrentRenderEncoder setVertexBuffer:m_StreamVertices offset:m_StreamVertexOffset atIndex:0];
		[m_CurrentRenderEncoder setVertexBuffer:m_StreamUniforms offset:m_StreamUniformOffset atIndex:1];
		if(ParamBytes)
		{
			mem_copy(static_cast<uint8_t *>(Frame.m_VertexBuffer.contents) + ParamOffset, pParams, ParamBytes);
			if(Draw.m_Layout == CGraphicsStreamRun::ELayout::ENTITY)
				[m_CurrentRenderEncoder setVertexBuffer:Frame.m_VertexBuffer offset:ParamOffset atIndex:2];
			[m_CurrentRenderEncoder setFragmentBuffer:Frame.m_VertexBuffer offset:ParamOffset atIndex:1];
		}
		else if(Draw.m_Layout != CGraphicsStreamRun::ELayout::TEX3D && !Draw.Instanced())
			[m_CurrentRenderEncoder setFragmentBuffer:m_StreamUniforms offset:m_StreamUniformOffset atIndex:1];
		if(Texture != nil)
		{
			[m_CurrentRenderEncoder setFragmentTexture:Texture atIndex:0];
			[m_CurrentRenderEncoder setFragmentSamplerState:Sampler atIndex:0];
		}
		SetScissor(State);
		if(Draw.Instanced())
			[m_CurrentRenderEncoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:6 indexType:MTLIndexTypeUInt32 indexBuffer:m_QuadIndexBuffer indexBufferOffset:0 instanceCount:Draw.m_Count baseVertex:0 baseInstance:Draw.m_First];
		else if(Draw.m_Layout == CGraphicsStreamRun::ELayout::SURFACE)
		{
			const auto &Surface = static_cast<const CCommandBuffer::SCommand_RenderTarget_Draw &>(Command);
			const size_t Offset = SDeviceMaterialIndices::SurfaceFirst(Surface.m_Pattern) * sizeof(uint16_t);
			[m_CurrentRenderEncoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:Surface.m_PrimCount * 6 indexType:MTLIndexTypeUInt16 indexBuffer:m_MaterialIndexBuffer indexBufferOffset:Offset instanceCount:1 baseVertex:Draw.m_First baseInstance:0];
		}
		else if(Draw.m_Primitive == EPrimitiveType::QUADS)
			[m_CurrentRenderEncoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:Draw.m_Count / 4 * 6 indexType:MTLIndexTypeUInt32 indexBuffer:m_QuadIndexBuffer indexBufferOffset:0 instanceCount:1 baseVertex:Draw.m_First baseInstance:0];
		else
			[m_CurrentRenderEncoder drawPrimitives:Draw.m_Primitive == EPrimitiveType::LINES ? MTLPrimitiveTypeLine : MTLPrimitiveTypeTriangle vertexStart:Draw.m_First vertexCount:Draw.m_Count];
		return true;
	}

	bool DrawPrimitive(const CCommandBuffer::SCommand_Render &Command)
	{
		static_assert(sizeof(GL_SSolidVertex) == 12 && offsetof(GL_SSolidVertex, m_Color) == 8);
		const auto &State = Command.m_State;
		const bool Textured = State.m_Texture >= 0 && static_cast<size_t>(State.m_Texture) < m_vTextureSlots.size() && m_vTextureSlots[State.m_Texture].m_Allocated;
		const EMetalBlendMode BlendMode = static_cast<EMetalBlendMode>(State.m_BlendMode);
		if(static_cast<size_t>(BlendMode) > static_cast<size_t>(EMetalBlendMode::ADDITIVE) || (Command.m_pSolid && Textured))
			return false;
		auto Pipeline = CurrentPipeline(Command.m_pSolid ? gs_SolidBase + static_cast<size_t>(BlendMode) : PipelineIndex(Textured, false, BlendMode));
		return DrawStream(Command, State, Pipeline, Textured ? m_vTextureSlots[State.m_Texture].m_Texture : nil, State.m_WrapMode == EWrapMode::CLAMP ? m_ClampSampler : m_RepeatSampler);
	}

	template<typename TCommand, typename TParams>
	bool DrawEffect(const TCommand &Command, const TParams &Params, const TSdfPipelineStates &Pipelines, id<MTLTexture> Backdrop = nil)
	{
		const size_t Blend = static_cast<size_t>(Command.m_State.m_BlendMode);
		if(Blend > static_cast<size_t>(EMetalBlendMode::ADDITIVE))
			return false;
		return DrawStream(Command, Command.m_State, Pipelines[Blend], Backdrop, m_ClampSampler, &Params, sizeof(Params));
	}

	bool DrawMediaIslandSdf(const CCommandBuffer::SCommand_RenderMediaIslandSdf &Command)
	{
		const TSdfPipelineStates &Pipelines = m_RenderTargetState.IsActive() || m_MultiSamplingCount == 0 ? m_aMediaIslandSdfPipelines : m_aMultiSampleMediaIslandSdfPipelines;
		IGraphics::SMediaIslandSdfParams Params = Command.m_Params;
		id<MTLTexture> BackdropTexture = nil;
		if(!m_RenderTargetState.IsActive() && Command.m_BackdropTargetId >= 0 && static_cast<size_t>(Command.m_BackdropTargetId) < m_vRenderTargets.size())
		{
			const SRenderTarget &Target = m_vRenderTargets[Command.m_BackdropTargetId];
			if(Target.m_Allocated && Target.m_Texture != nil)
				BackdropTexture = Target.m_Texture;
		}
		if(BackdropTexture == nil)
			Params.m_aData[IGraphics::SMediaIslandSdfParams::DATA_BACKDROP_UV] = vec4();
		return DrawEffect(Command, Params, Pipelines, BackdropTexture);
	}

	bool DrawProceduralRing(const CCommandBuffer::SCommand_RenderProceduralRing &Command)
	{
		const TSdfPipelineStates &Pipelines = m_RenderTargetState.IsActive() || m_MultiSamplingCount == 0 ? m_aProceduralRingPipelines : m_aMultiSampleProceduralRingPipelines;
		const size_t Blend = static_cast<size_t>(Command.m_State.m_BlendMode);
		if(Blend >= Pipelines.size() || !HasSdfPipelines(Pipelines))
			return false;
		return DrawStream(Command, Command.m_State, Pipelines[Blend], nil, nil);
	}

	bool DrawProceduralEntityBatch(const CCommandBuffer::SCommand_RenderProceduralEntityBatch &Command)
	{
		const TSdfPipelineStates &Pipelines = m_RenderTargetState.IsActive() || m_MultiSamplingCount == 0 ? m_aProceduralEntityPipelines : m_aMultiSampleProceduralEntityPipelines;
		if(!HasSdfPipelines(Pipelines))
			return false;
		return DrawEffect(Command, Command.m_Params, Pipelines);
	}

	bool DrawRoundedRectSdf(const CCommandBuffer::SCommand_RenderRoundedRectSdf &Command)
	{
		const bool SingleSample = m_RenderTargetState.IsActive() || m_MultiSamplingCount == 0;
		const TSdfPipelineStates &Pipelines = Command.m_Textured ?
			(SingleSample ? m_aRoundedRectTexturePipelines : m_aMultiSampleRoundedRectTexturePipelines) :
			(SingleSample ? m_aRoundedRectSdfPipelines : m_aMultiSampleRoundedRectSdfPipelines);
		const size_t Blend = static_cast<size_t>(Command.m_State.m_BlendMode);
		id<MTLTexture> Texture = nil;
		if(Command.m_Textured)
		{
			const size_t Slot = static_cast<size_t>(Command.m_State.m_Texture);
			if(Slot >= m_vTextureSlots.size() || !m_vTextureSlots[Slot].m_Allocated || m_vTextureSlots[Slot].m_Texture == nil)
				return true;
			Texture = m_vTextureSlots[Slot].m_Texture;
		}
		if(!Command.Valid() || Blend >= Pipelines.size() || Pipelines[Blend] == nil || m_QuadIndexCount < 6)
			return false;
		SMetalFloat4x4 Mvp{};
		if(!BuildMvp(Command.m_State, Mvp) || !BeginRenderEncoder({0.0, 0.0, 0.0, 1.0}))
			return false;
		size_t Offset = 0;
		if(!AllocateUniformData(Command.m_pInstances, Command.m_Count * sizeof(*Command.m_pInstances), Offset))
			return false;
		id<MTLBuffer> Data = m_aFrameSlots[m_CurrentFrameSlot].m_VertexBuffer;
		[m_CurrentRenderEncoder setRenderPipelineState:Pipelines[Blend]];
		[m_CurrentRenderEncoder setVertexBuffer:Data offset:Offset atIndex:0];
		[m_CurrentRenderEncoder setVertexBytes:&Mvp length:sizeof(Mvp) atIndex:1];
		[m_CurrentRenderEncoder setFragmentBuffer:Data offset:Offset atIndex:1];
		if(Command.m_Textured)
		{
			[m_CurrentRenderEncoder setFragmentTexture:Texture atIndex:0];
			[m_CurrentRenderEncoder setFragmentSamplerState:(Command.m_State.m_WrapMode == EWrapMode::CLAMP ? m_ClampSampler : m_RepeatSampler) atIndex:0];
		}
		SetScissor(Command.m_State);
		[m_CurrentRenderEncoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:6 indexType:MTLIndexTypeUInt32 indexBuffer:m_QuadIndexBuffer indexBufferOffset:0 instanceCount:Command.m_Count];
		return true;
	}

	bool DrawTex3D(const CCommandBuffer::SCommand_RenderTex3D &Command)
	{
		if(Command.m_pVertices == nullptr || Command.m_PrimCount == 0 || Command.m_State.m_Texture < 0 || static_cast<size_t>(Command.m_State.m_Texture) >= m_vTextureSlots.size() || !m_vTextureSlots[Command.m_State.m_Texture].m_Allocated || m_vTextureSlots[Command.m_State.m_Texture].m_TextureArray == nil)
			return false;
		const auto Blend = static_cast<EMetalBlendMode>(Command.m_State.m_BlendMode);
		if(static_cast<size_t>(Blend) > static_cast<size_t>(EMetalBlendMode::ADDITIVE))
			return false;
		return DrawStream(Command, Command.m_State, CurrentPipeline(TextureArrayPipelineIndex(Blend)), m_vTextureSlots[Command.m_State.m_Texture].m_TextureArray,
			Command.m_State.m_WrapMode == EWrapMode::CLAMP ? m_ClampSampler : m_RepeatSampler);
	}

	bool BuildMvp(const CCommandBuffer::SState &State, SMetalFloat4x4 &Mvp) const
	{
		Mvp = {};
		const float Width = State.m_ScreenBR.x - State.m_ScreenTL.x;
		const float Height = State.m_ScreenTL.y - State.m_ScreenBR.y;
		if(Width == 0.0f || Height == 0.0f)
			return false;
		Mvp.m_v[0] = 2.0f / Width;
		Mvp.m_v[5] = 2.0f / Height;
		Mvp.m_v[10] = 1.0f;
		Mvp.m_v[12] = -(State.m_ScreenBR.x + State.m_ScreenTL.x) / Width;
		Mvp.m_v[13] = -(State.m_ScreenTL.y + State.m_ScreenBR.y) / Height;
		Mvp.m_v[15] = 1.0f;
		return true;
	}

	bool AllocateUniformData(const void *pData, size_t DataBytes, size_t &Offset)
	{
		if(pData == nullptr || DataBytes == 0)
			return false;
		SFrameSlot &Frame = m_aFrameSlots[m_CurrentFrameSlot];
		if(!ReserveFrameBytes(DataBytes, Offset))
			return false;
		mem_copy(static_cast<uint8_t *>(Frame.m_VertexBuffer.contents) + Offset, pData, DataBytes);
		return true;
	}

	bool GetContainerDrawResources(int ContainerIndex, size_t RequiredVertexCount, const SBufferContainerSlot *&pContainer, SBufferSlot *&pBuffer)
	{
		if(ContainerIndex < 0 || static_cast<size_t>(ContainerIndex) >= m_vBufferContainers.size())
			return false;
		const SBufferContainerSlot &Container = m_vBufferContainers[ContainerIndex];
		if(!Container.m_Allocated || Container.m_Stride <= 0 || Container.m_VertBufferBindingIndex < 0 || static_cast<size_t>(Container.m_VertBufferBindingIndex) >= m_vBufferSlots.size())
			return false;
		SBufferSlot &Buffer = m_vBufferSlots[Container.m_VertBufferBindingIndex];
		if(!Buffer.m_Allocated || Buffer.m_Buffer == nil || RequiredVertexCount > Buffer.m_DataBytes / static_cast<size_t>(Container.m_Stride))
			return false;
		pContainer = &Container;
		pBuffer = &Buffer;
		return true;
	}

	static bool MatchesContainerAttribute(const SBufferContainerInfo::SAttribute &Attribute, uint32_t DataTypeCount, uint32_t Type, bool Normalized, size_t Offset, uint32_t FuncType)
	{
		return MetalVertexAttributeEquals(SMetalVertexAttribute{static_cast<uint32_t>(Attribute.m_DataTypeCount), Attribute.m_Type, Attribute.m_Normalized, reinterpret_cast<uintptr_t>(Attribute.m_pOffset), Attribute.m_FuncType}, DataTypeCount, Type, Normalized, Offset, FuncType);
	}

	static bool MatchesContainerLayout(const SBufferContainerSlot &Container, bool Textured, bool Quad)
	{
		if(Quad)
		{
			if(Container.m_vAttributes.size() != (Textured ? 3 : 2) || Container.m_Stride != static_cast<int>(Textured ? sizeof(float) * 4 + sizeof(uint8_t) * 4 + sizeof(float) * 2 : sizeof(float) * 4 + sizeof(uint8_t) * 4))
				return false;
			if(!MatchesContainerAttribute(Container.m_vAttributes[0], 4, METAL_GRAPHICS_TYPE_FLOAT, false, 0, 0) || !MatchesContainerAttribute(Container.m_vAttributes[1], 4, METAL_GRAPHICS_TYPE_UNSIGNED_BYTE, true, sizeof(float) * 4, 0))
				return false;
			return !Textured || MatchesContainerAttribute(Container.m_vAttributes[2], 2, METAL_GRAPHICS_TYPE_FLOAT, false, sizeof(float) * 4 + sizeof(uint8_t) * 4, 0);
		}
		if(Container.m_vAttributes.size() != (Textured ? 2 : 1) || Container.m_Stride != static_cast<int>(Textured ? sizeof(float) * 2 + sizeof(uint8_t) * 4 : sizeof(float) * 2))
			return false;
		if(!MatchesContainerAttribute(Container.m_vAttributes[0], 2, METAL_GRAPHICS_TYPE_FLOAT, false, 0, 0))
			return false;
		return !Textured || MatchesContainerAttribute(Container.m_vAttributes[1], 4, METAL_GRAPHICS_TYPE_UNSIGNED_BYTE, false, sizeof(float) * 2, 1);
	}

	static bool MatchesStandardVertexLayout(const SBufferContainerSlot &Container)
	{
		return Container.m_vAttributes.size() == 3 && Container.m_Stride == static_cast<int>(sizeof(GL_SVertex)) &&
			MatchesContainerAttribute(Container.m_vAttributes[0], 2, METAL_GRAPHICS_TYPE_FLOAT, false, offsetof(GL_SVertex, m_Pos), 0) &&
			MatchesContainerAttribute(Container.m_vAttributes[1], 2, METAL_GRAPHICS_TYPE_FLOAT, false, offsetof(GL_SVertex, m_Tex), 0) &&
			MatchesContainerAttribute(Container.m_vAttributes[2], 4, METAL_GRAPHICS_TYPE_UNSIGNED_BYTE, true, offsetof(GL_SVertex, m_Color), 0);
	}

	void SetScissor(const CCommandBuffer::SState &State)
	{
		if(m_CurrentRenderEncoder == nil)
			return;
		uint32_t Width = m_ViewportWidth;
		uint32_t Height = m_ViewportHeight;
		const int ActiveTargetId = m_RenderTargetState.ActiveTargetId();
		if(ActiveTargetId >= 0 && static_cast<size_t>(ActiveTargetId) < m_vRenderTargets.size())
		{
			const SRenderTarget &Target = m_vRenderTargets[ActiveTargetId];
			Width = Target.m_Width;
			Height = Target.m_Height;
		}
		if(!State.m_ClipEnable)
		{
			const MTLScissorRect Rect{0, 0, Width, Height};
			if(!m_HasBoundScissorRect || !ScissorRectsEqual(m_BoundScissorRect, Rect))
			{
				[m_CurrentRenderEncoder setScissorRect:Rect];
				m_BoundScissorRect = Rect;
				m_HasBoundScissorRect = true;
			}
			return;
		}
		const auto ClampCoordinate = [](long long Value, uint32_t Dimension) {
			return std::clamp(Value, 0LL, static_cast<long long>(Dimension));
		};
		const long long ClipLeft = ClampCoordinate(State.m_ClipX, Width);
		const long long ClipRight = ClampCoordinate(static_cast<long long>(State.m_ClipX) + std::max(State.m_ClipW, 0), Width);
		// CGraphics_Threaded::ClipEnable stores the OpenGL-style bottom-left Y
		// coordinate. Metal uses a top-left scissor origin, so convert back to
		// the presented texture coordinate system exactly once here.
		const long long ClipBottom = ClampCoordinate(State.m_ClipY, Height);
		const long long ClipTop = ClampCoordinate(static_cast<long long>(State.m_ClipY) + std::max(State.m_ClipH, 0), Height);
		const MTLScissorRect Rect{
			static_cast<NSUInteger>(ClipLeft),
			static_cast<NSUInteger>(std::max(static_cast<long long>(Height) - ClipTop, 0LL)),
			static_cast<NSUInteger>(std::max(ClipRight - ClipLeft, 0LL)),
			static_cast<NSUInteger>(std::max(ClipTop - ClipBottom, 0LL))};
		if(!m_HasBoundScissorRect || !ScissorRectsEqual(m_BoundScissorRect, Rect))
		{
			[m_CurrentRenderEncoder setScissorRect:Rect];
			m_BoundScissorRect = Rect;
			m_HasBoundScissorRect = true;
		}
	}

	bool PrepareContainerPipeline(const CCommandBuffer::SState &State, size_t Pipeline, SBufferSlot &Buffer, size_t UniformOffset,
		size_t InstanceOffset = 0, id<MTLBuffer> UniformPage = nil)
	{
		id<MTLRenderPipelineState> pPipeline = CurrentPipeline(Pipeline);
		if(static_cast<size_t>(State.m_BlendMode) > static_cast<size_t>(EMetalBlendMode::ADDITIVE) || pPipeline == nil)
			return false;
		[m_CurrentRenderEncoder setRenderPipelineState:pPipeline];
		const auto Stream = m_aFrameSlots[m_CurrentFrameSlot].m_VertexBuffer;
		__unsafe_unretained id<MTLBuffer> aBuffers[] = {Buffer.m_Buffer, UniformPage != nil ? UniformPage : Stream, Stream};
		const NSUInteger aOffsets[] = {0, UniformOffset, InstanceOffset};
		[m_CurrentRenderEncoder setVertexBuffers:aBuffers offsets:aOffsets withRange:NSMakeRange(0, InstanceOffset ? 3 : 2)];
		MarkBufferUse(Buffer);
		SetScissor(State);
		return true;
	}

	// 固定头作为常量绑定，后面紧接实际实例。一次申请保证换页时两个绑定仍引用同一块帧内存。
	template<typename THeader>
	bool PrepareInstancePipeline(const CCommandBuffer::SState &State, size_t Pipeline, SBufferSlot &Buffer, const THeader &Header,
		const void *pInstances, size_t Bytes, bool FragmentHeader)
	{
		static_assert(sizeof(THeader) % 16 == 0);
		size_t Offset;
		if(!pInstances || Bytes <= sizeof(Header) || !ReserveFrameBytes(Bytes, Offset))
			return false;
		const auto Stream = m_aFrameSlots[m_CurrentFrameSlot].m_VertexBuffer;
		auto *pData = static_cast<uint8_t *>(Stream.contents) + Offset;
		mem_copy(pData, &Header, sizeof(Header));
		mem_copy(pData + sizeof(Header), pInstances, Bytes - sizeof(Header));
		if(!PrepareContainerPipeline(State, Pipeline, Buffer, Offset, Offset + sizeof(Header)))
			return false;
		if(FragmentHeader)
			[m_CurrentRenderEncoder setFragmentBuffer:Stream offset:Offset atIndex:1];
		return true;
	}

	static bool DecodeQuadIndexRange(const char *pIndicesOffset, unsigned int DrawCount, size_t &QuadOffset, size_t &QuadCount)
	{
		const size_t OffsetBytes = static_cast<size_t>(reinterpret_cast<uintptr_t>(pIndicesOffset));
		if(OffsetBytes % (6 * sizeof(uint32_t)) != 0 || DrawCount % 6 != 0)
			return false;
		QuadOffset = OffsetBytes / (6 * sizeof(uint32_t));
		QuadCount = DrawCount / 6;
		return true;
	}

	bool DrawTileLayer(const CCommandBuffer::SCommand_RenderTileLayer &Command, bool Border, const vec2 &Offset, const vec2 &Scale)
	{
		if(Command.m_IndicesDrawNum <= 0 || Command.m_pIndicesOffsets == nullptr || Command.m_pDrawCount == nullptr)
			return true;
		const bool Textured = Command.m_State.m_Texture >= 0;
		if(Textured && (static_cast<size_t>(Command.m_State.m_Texture) >= m_vTextureSlots.size() || !m_vTextureSlots[Command.m_State.m_Texture].m_Allocated || m_vTextureSlots[Command.m_State.m_Texture].m_TextureArray == nil))
			return false;
		const SBufferContainerSlot *pContainer = nullptr;
		SBufferSlot *pBuffer = nullptr;
		if(!GetContainerDrawResources(Command.m_BufferContainerIndex, 1, pContainer, pBuffer) || !MatchesContainerLayout(*pContainer, Textured, false))
			return false;
		// 先完成整个 tile 批次的索引范围校验和扩容，再开始编码。
		// 否则批次中途发现容量不足会留下半帧绘制，随后上层看到黑屏/闪烁。
		size_t MaxQuadEnd = 0;
		for(int Index = 0; Index < Command.m_IndicesDrawNum; ++Index)
		{
			size_t QuadOffset = 0;
			size_t QuadCount = 0;
			if(!DecodeQuadIndexRange(Command.m_pIndicesOffsets[Index], Command.m_pDrawCount[Index], QuadOffset, QuadCount) || QuadCount == 0 || QuadOffset > std::numeric_limits<size_t>::max() - QuadCount || QuadOffset > std::numeric_limits<size_t>::max() / 4 || QuadCount > std::numeric_limits<size_t>::max() / 4 || QuadOffset * 4 > pBuffer->m_DataBytes / static_cast<size_t>(pContainer->m_Stride) || QuadCount * 4 > pBuffer->m_DataBytes / static_cast<size_t>(pContainer->m_Stride) - QuadOffset * 4 || QuadOffset + QuadCount > std::numeric_limits<size_t>::max() / 6)
				return false;
			MaxQuadEnd = std::max(MaxQuadEnd, QuadOffset + QuadCount);
		}
		if(MaxQuadEnd == 0 || MaxQuadEnd > std::numeric_limits<size_t>::max() / 6 || !EnsureQuadIndexCapacity(MaxQuadEnd * 6))
			return false;
		SMetalTileUniforms Uniforms;
		if(!BuildMvp(Command.m_State, Uniforms.m_MVP))
			return false;
		Uniforms.m_Color = {{Command.m_Color.r, Command.m_Color.g, Command.m_Color.b, Command.m_Color.a}};
		Uniforms.m_Transform = Border ? SMetalFloat4{{Offset.x, Offset.y, Scale.x, Scale.y}} : SMetalFloat4{{0.0f, 0.0f, 1.0f, 1.0f}};
		size_t UniformOffset = 0;
		if(!AllocateUniformData(&Uniforms, sizeof(Uniforms), UniformOffset))
			return false;
		// 完成所有可能失败的 CPU 校验和流缓冲分配后再开启 encoder，
		// 避免缩放场景中半帧编码失败而被上层提交成黑帧。
		if(!BeginRenderEncoder({0.0, 0.0, 0.0, 1.0}))
			return false;
		if(!PrepareContainerPipeline(Command.m_State, TilePipelineIndex(Textured, Border, static_cast<EMetalBlendMode>(Command.m_State.m_BlendMode)), *pBuffer, UniformOffset))
			return false;
		[m_CurrentRenderEncoder setFragmentBuffer:m_aFrameSlots[m_CurrentFrameSlot].m_VertexBuffer offset:UniformOffset atIndex:1];
		if(Textured)
		{
			[m_CurrentRenderEncoder setFragmentTexture:m_vTextureSlots[Command.m_State.m_Texture].m_TextureArray atIndex:0];
			[m_CurrentRenderEncoder setFragmentSamplerState:Command.m_State.m_WrapMode == EWrapMode::CLAMP ? m_TileClampSampler : m_TileRepeatSampler atIndex:0];
		}
		for(int Index = 0; Index < Command.m_IndicesDrawNum; ++Index)
		{
			size_t QuadOffset = 0;
			size_t QuadCount = 0;
			if(!DecodeQuadIndexRange(Command.m_pIndicesOffsets[Index], Command.m_pDrawCount[Index], QuadOffset, QuadCount) || QuadCount == 0 || QuadOffset > std::numeric_limits<size_t>::max() / 4 || QuadCount > std::numeric_limits<size_t>::max() / 4 || QuadOffset * 4 > pBuffer->m_DataBytes / static_cast<size_t>(pContainer->m_Stride) || QuadCount * 4 > pBuffer->m_DataBytes / static_cast<size_t>(pContainer->m_Stride) - QuadOffset * 4 || QuadOffset > std::numeric_limits<size_t>::max() - QuadCount || QuadOffset + QuadCount > std::numeric_limits<size_t>::max() / 6 || (QuadOffset + QuadCount) * 6 > m_QuadIndexCount)
				return false;
			[m_CurrentRenderEncoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:static_cast<NSUInteger>(QuadCount * 6) indexType:MTLIndexTypeUInt32 indexBuffer:m_QuadIndexBuffer indexBufferOffset:QuadOffset * 6 * sizeof(uint32_t)];
		}
		return true;
	}

	bool DrawBorderTile(const CCommandBuffer::SCommand_RenderBorderTile &Command)
	{
		if(Command.m_DrawNum > std::numeric_limits<unsigned int>::max() / 6)
			return false;
		CCommandBuffer::SCommand_RenderTileLayer Tile;
		unsigned int DrawCount = Command.m_DrawNum * 6;
		Tile.m_State = Command.m_State;
		Tile.m_Color = Command.m_Color;
		Tile.m_pIndicesOffsets = const_cast<char **>(&Command.m_pIndicesOffset);
		Tile.m_pDrawCount = &DrawCount;
		Tile.m_IndicesDrawNum = 1;
		Tile.m_BufferContainerIndex = Command.m_BufferContainerIndex;
		return DrawTileLayer(Tile, true, Command.m_Offset, Command.m_Scale);
	}

	bool DrawQuadLayer(const CCommandBuffer::SCommand_RenderQuadLayer &Command, bool Grouped)
	{
		if(!Command.m_QuadNum)
			return true;
		if(!Command.m_pQuadInfo || Command.m_QuadOffset < 0)
			return false;
		const bool Textured = Command.m_State.m_Texture >= 0;
		if(Textured && (static_cast<size_t>(Command.m_State.m_Texture) >= m_vTextureSlots.size() || !m_vTextureSlots[Command.m_State.m_Texture].m_Allocated))
			return false;
		const size_t QuadOffset = static_cast<size_t>(Command.m_QuadOffset);
		constexpr size_t Limit = std::min<size_t>(std::numeric_limits<uint32_t>::max() / 4, std::numeric_limits<size_t>::max() / (6 * sizeof(uint32_t)));
		if(QuadOffset > Limit || Command.m_QuadNum > Limit - QuadOffset)
			return false;
		const size_t QuadEnd = QuadOffset + Command.m_QuadNum;
		const SBufferContainerSlot *pContainer = nullptr;
		SBufferSlot *pBuffer = nullptr;
		if(!GetContainerDrawResources(Command.m_BufferContainerIndex, QuadEnd * 4, pContainer, pBuffer) ||
			!MatchesContainerLayout(*pContainer, Textured, true) || !EnsureQuadIndexCapacity(QuadEnd * 6))
			return false;
		if(!BeginRenderEncoder({0.0, 0.0, 0.0, 1.0}))
			return false;
		static_assert(sizeof(SQuadRenderInfo) == sizeof(SMetalQuadInfo) && offsetof(SQuadRenderInfo, m_Color) == 0);
		static_assert(offsetof(SQuadRenderInfo, m_Offsets) == offsetof(SMetalQuadInfo, m_OffsetsRotation));
		static_assert(offsetof(SQuadRenderInfo, m_Rotation) == 24);
		SMetalQuadUniforms Uniforms{};
		if(!BuildMvp(Command.m_State, Uniforms.m_MVP))
			return false;
		Uniforms.m_QuadOffset = Command.m_QuadOffset;
		Uniforms.m_Dither = !Textured && Command.m_DitherBand ? 1.0f : 0.0f;
		const size_t Pipeline = QuadPipelineIndex(Textured, Grouped, static_cast<EMetalBlendMode>(Command.m_State.m_BlendMode));
		if(!PrepareInstancePipeline(Command.m_State, Pipeline, *pBuffer, Uniforms, Command.m_pQuadInfo,
			   MetalQuadPacketBytes(Command.m_QuadNum, Grouped), !Textured))
			return false;
		if(Textured)
		{
			[m_CurrentRenderEncoder setFragmentTexture:m_vTextureSlots[Command.m_State.m_Texture].m_Texture atIndex:0];
			[m_CurrentRenderEncoder setFragmentSamplerState:Command.m_State.m_WrapMode == EWrapMode::CLAMP ? m_ClampSampler : m_RepeatSampler atIndex:0];
		}
		[m_CurrentRenderEncoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:Command.m_QuadNum * 6 indexType:MTLIndexTypeUInt32 indexBuffer:m_QuadIndexBuffer indexBufferOffset:QuadOffset * 6 * sizeof(uint32_t)];
		return true;
	}

	bool GetStandardQuadDrawResources(int ContainerIndex, const void *pOffset, unsigned int DrawNum, size_t &QuadOffset, size_t &QuadCount, const SBufferContainerSlot *&pContainer, SBufferSlot *&pBuffer)
	{
		if(!DecodeQuadIndexRange(static_cast<const char *>(pOffset), DrawNum, QuadOffset, QuadCount) || QuadCount == 0 || QuadOffset > std::numeric_limits<size_t>::max() - QuadCount || QuadOffset + QuadCount > std::numeric_limits<size_t>::max() / 4)
			return false;
		const size_t QuadEnd = QuadOffset + QuadCount;
		if(QuadEnd > std::numeric_limits<size_t>::max() / 6 || !EnsureQuadIndexCapacity(QuadEnd * 6))
			return false;
		if(!GetContainerDrawResources(ContainerIndex, QuadEnd * 4, pContainer, pBuffer) || !MatchesStandardVertexLayout(*pContainer))
			return false;
		return true;
	}

	bool DrawQuadContainer(const CCommandBuffer::SCommand_RenderQuadContainer &Command)
	{
		if(Command.m_DrawNum == 0)
			return true;
		const bool Textured = Command.m_State.m_Texture >= 0;
		if(Textured && (static_cast<size_t>(Command.m_State.m_Texture) >= m_vTextureSlots.size() || !m_vTextureSlots[Command.m_State.m_Texture].m_Allocated))
			return false;
		size_t QuadOffset = 0;
		size_t QuadCount = 0;
		const SBufferContainerSlot *pContainer = nullptr;
		SBufferSlot *pBuffer = nullptr;
		if(!GetStandardQuadDrawResources(Command.m_BufferContainerIndex, Command.m_pOffset, Command.m_DrawNum, QuadOffset, QuadCount, pContainer, pBuffer))
			return false;
		if(!BeginRenderEncoder({0.0, 0.0, 0.0, 1.0}))
			return false;
		SMetalUniforms Uniforms{};
		if(!BuildMvp(Command.m_State, Uniforms.m_MVP))
			return false;
		Uniforms.m_Color = {{1.0f, 1.0f, 1.0f, 1.0f}};
		size_t UniformOffset = 0;
		if(!AllocateUniformData(&Uniforms, sizeof(Uniforms), UniformOffset) || !PrepareContainerPipeline(Command.m_State, PipelineIndex(Textured, false, static_cast<EMetalBlendMode>(Command.m_State.m_BlendMode)), *pBuffer, UniformOffset))
			return false;
		if(Textured)
		{
			[m_CurrentRenderEncoder setFragmentTexture:m_vTextureSlots[Command.m_State.m_Texture].m_Texture atIndex:0];
			[m_CurrentRenderEncoder setFragmentSamplerState:Command.m_State.m_WrapMode == EWrapMode::CLAMP ? m_ClampSampler : m_RepeatSampler atIndex:0];
		}
		[m_CurrentRenderEncoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:Command.m_DrawNum indexType:MTLIndexTypeUInt32 indexBuffer:m_QuadIndexBuffer indexBufferOffset:QuadOffset * 6 * sizeof(uint32_t)];
		(void)pContainer;
		(void)QuadCount;
		return true;
	}

	bool DrawTextGrid(const CCommandBuffer::SCommand_RenderText &Command, const SMetalTextUniforms &Uniforms)
	{
		const auto Grid = Command.m_Grid;
		const auto Pipeline = CurrentPipeline(gs_TextGrid);
		if(!Grid.Valid(STextGridView::MAX_VECTORS) || !Command.MayDiscardTransparent() || Pipeline == nil || m_MaterialIndexBuffer == nil)
			return false;
		size_t Offset;
		if(!ReserveFrameBytes(sizeof(Uniforms) + Grid.m_Words.size_bytes(), Offset))
			return false;
		id<MTLBuffer> Data = m_aFrameSlots[m_CurrentFrameSlot].m_VertexBuffer;
		auto *pDst = static_cast<uint8_t *>(Data.contents) + Offset;
		mem_copy(pDst, &Uniforms, sizeof(Uniforms));
		mem_copy(pDst + sizeof(Uniforms), Grid.m_Words.data(), Grid.m_Words.size_bytes());
		const size_t IndexOffset = SDeviceMaterialIndices::TextFirst(Grid) * sizeof(uint16_t);
		[m_CurrentRenderEncoder setRenderPipelineState:Pipeline];
		[m_CurrentRenderEncoder setVertexBuffer:Data offset:Offset + sizeof(Uniforms) atIndex:0];
		[m_CurrentRenderEncoder setVertexBuffer:Data offset:Offset atIndex:1];
		[m_CurrentRenderEncoder setFragmentBuffer:Data offset:Offset atIndex:1];
		SetScissor(Command.m_State);
		[m_CurrentRenderEncoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:Grid.IndexCount() indexType:MTLIndexTypeUInt16 indexBuffer:m_MaterialIndexBuffer indexBufferOffset:IndexOffset instanceCount:Grid.Count()];
		return true;
	}

	bool DrawGlyphStream(const CCommandBuffer::SCommand_RenderText &Command, const SMetalTextUniforms &Uniforms)
	{
		using TCommand = CCommandBuffer::SCommand_RenderText;
		static_assert(sizeof(Uniforms) % 16 == 0);
		const unsigned Count = static_cast<unsigned>(Command.m_DrawNum / 6);
		const bool Packed = Command.m_pGlyphs != nullptr;
		const auto Blend = static_cast<EMetalBlendMode>(Command.m_State.m_BlendMode);
		const auto Pipeline = CurrentPipeline(Packed ? gs_TextStreamBase + static_cast<size_t>(Blend) : PipelineIndex(true, true, Blend));
		const NSUInteger IndexCount = Packed ? 6u : static_cast<NSUInteger>(Command.m_DrawNum);
		if(!Count || Count > (Packed ? TCommand::MAX_GLYPHS : TCommand::MAX_FREEFORM) || Pipeline == nil || m_QuadIndexCount < IndexCount)
			return false;

		// 常量独立对齐，后续批次按原始顶点或字形的步长引用首批数据，跨页时仍然保留顶点页。
		const auto Draw = m_StreamRun.TakeText<sizeof(Uniforms), gs_StreamAlignment>(Command);
		if(Draw.m_Count != (Packed ? Count : Count * 4))
		{
			m_StreamRun.Discard();
			return false;
		}
		const size_t GlyphBytes = Draw.m_UploadBytes;
		size_t Offset = 0;
		if(!ReserveFrameBytes(sizeof(Uniforms) + GlyphBytes, Offset))
		{
			m_StreamRun.Discard();
			return false;
		}
		id<MTLBuffer> Data = m_aFrameSlots[m_CurrentFrameSlot].m_VertexBuffer;
		auto *pDst = static_cast<uint8_t *>(Data.contents) + Offset;
		mem_copy(pDst, &Uniforms, sizeof(Uniforms));
		if(GlyphBytes)
		{
			mem_copy(pDst + sizeof(Uniforms), Draw.m_pVertices, GlyphBytes);
			m_StreamVertices = Data;
			m_StreamVertexOffset = Offset + sizeof(Uniforms);
			// 以文字开头的连续区还没有普通绘制常量，不能沿用上一段的页和投影。
			m_StreamUniforms = nil;
		}

		[m_CurrentRenderEncoder setRenderPipelineState:Pipeline];
		[m_CurrentRenderEncoder setVertexBuffer:m_StreamVertices offset:m_StreamVertexOffset + Draw.m_First * Draw.Stride() atIndex:0];
		[m_CurrentRenderEncoder setVertexBuffer:Data offset:Offset atIndex:1];
		[m_CurrentRenderEncoder setFragmentBuffer:Data offset:Offset atIndex:1];
		SetScissor(Command.m_State);
		[m_CurrentRenderEncoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:IndexCount indexType:MTLIndexTypeUInt32 indexBuffer:m_QuadIndexBuffer indexBufferOffset:0 instanceCount:(Packed ? Count : 1u)];
		return true;
	}

	bool DrawText(const CCommandBuffer::SCommand_RenderText &Command)
	{
		using TCommand = CCommandBuffer::SCommand_RenderText;
		if(Command.m_DrawNum == 0)
			return true;
		if(Command.m_DrawNum < 0 || Command.m_DrawNum % 6 || Command.m_TextureSize <= 0 ||
			static_cast<size_t>(Command.m_State.m_BlendMode) > static_cast<size_t>(EMetalBlendMode::ADDITIVE))
			return false;
		if(static_cast<size_t>(Command.m_TextTextureIndex) >= m_vTextureSlots.size() || static_cast<size_t>(Command.m_TextOutlineTextureIndex) >= m_vTextureSlots.size() ||
			!m_vTextureSlots[Command.m_TextTextureIndex].m_Allocated || !m_vTextureSlots[Command.m_TextOutlineTextureIndex].m_Allocated)
			return false;
		const bool Outlines = Command.m_OutlineCount != 0 || Command.m_pOutlines != nullptr;
		if(Outlines && (Command.Streamed() || !Command.m_pOutlines || Command.m_OutlineCount == 0 || Command.m_OutlineCount > TCommand::MAX_OUTLINES || !Command.MayDiscardTransparent()))
			return false;
		size_t QuadOffset = 0;
		size_t QuadCount = 0;
		const SBufferContainerSlot *pContainer = nullptr;
		SBufferSlot *pBuffer = nullptr;
		if(!Command.Streamed() && !GetStandardQuadDrawResources(Command.m_BufferContainerIndex, nullptr, static_cast<unsigned int>(Command.m_DrawNum), QuadOffset, QuadCount, pContainer, pBuffer))
			return false;
		if(!BeginRenderEncoder({0.0, 0.0, 0.0, 1.0}))
			return false;

		const float TextureSize = static_cast<float>(Command.m_TextureSize);
		const NSUInteger IndexOffset = QuadOffset * 6 * sizeof(uint32_t);
		[m_CurrentRenderEncoder setFragmentTexture:m_vTextureSlots[Command.m_TextOutlineTextureIndex].m_Texture atIndex:1];
		[m_CurrentRenderEncoder setFragmentSamplerState:m_ClampSampler atIndex:0];
		if(Outlines)
		{
			static_assert(sizeof(TCommand::SOutline) == 2 * sizeof(vec4));
			// Metal 着色器通过指针读取实例，允许相邻文字共用最多 8 KiB。正文常量可以切页，描边必须沿用首批页。
			constexpr unsigned LayerLimit = 8192 / sizeof(TCommand::SOutline);
			const auto Draw = m_StreamRun.TakeText(Command, nullptr, LayerLimit);
			if(!Draw.m_Count)
				return false;
			if(Draw.m_UploadBytes)
			{
				if(!AllocateUniformData(Draw.m_pVertices, Draw.m_UploadBytes, m_StreamUniformOffset))
				{
					m_StreamRun.Discard();
					return false;
				}
				m_StreamUniforms = m_aFrameSlots[m_CurrentFrameSlot].m_VertexBuffer;
			}
			if(!PrepareContainerPipeline(Command.m_State, gs_TextOutline, *pBuffer, m_StreamUniformOffset, 0, m_StreamUniforms))
				return false;
			[m_CurrentRenderEncoder setFragmentBytes:&TextureSize length:sizeof(TextureSize) atIndex:1];
			[m_CurrentRenderEncoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:static_cast<NSUInteger>(Command.m_DrawNum) indexType:MTLIndexTypeUInt32 indexBuffer:m_QuadIndexBuffer indexBufferOffset:IndexOffset instanceCount:Draw.m_Count baseVertex:0 baseInstance:Draw.m_First];
			if(!Command.m_BodyAfterOutlines)
				return true;
		}

		[m_CurrentRenderEncoder setFragmentTexture:m_vTextureSlots[Command.m_TextTextureIndex].m_Texture atIndex:0];
		SMetalTextUniforms Uniforms{};
		if(!BuildMvp(Command.m_State, Uniforms.m_MVP))
			return false;
		Uniforms.m_Params = {{TextureSize, Command.MayDiscardTransparent() ? 1.0f : 0.0f, 0.0f, 0.0f}};
		Uniforms.m_Color = {{Command.m_TextColor.r, Command.m_TextColor.g, Command.m_TextColor.b, Command.m_TextColor.a}};
		Uniforms.m_OutlineColor = {{Command.m_TextOutlineColor.r, Command.m_TextOutlineColor.g, Command.m_TextOutlineColor.b, Command.m_TextOutlineColor.a}};
		if(!Command.m_Grid.m_Words.empty())
			return DrawTextGrid(Command, Uniforms);
		if(Command.Streamed())
			return DrawGlyphStream(Command, Uniforms);

		const size_t Pipeline = PipelineIndex(true, true, static_cast<EMetalBlendMode>(Command.m_State.m_BlendMode));
		size_t UniformOffset = 0;
		if(!AllocateUniformData(&Uniforms, sizeof(Uniforms), UniformOffset) || !PrepareContainerPipeline(Command.m_State, Pipeline, *pBuffer, UniformOffset))
			return false;
		[m_CurrentRenderEncoder setFragmentBuffer:m_aFrameSlots[m_CurrentFrameSlot].m_VertexBuffer offset:UniformOffset atIndex:1];
		[m_CurrentRenderEncoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:static_cast<NSUInteger>(Command.m_DrawNum) indexType:MTLIndexTypeUInt32 indexBuffer:m_QuadIndexBuffer indexBufferOffset:IndexOffset];
		return true;
	}

	bool DrawSpriteLayers(const CCommandBuffer::SCommand_RenderQuadContainerEx &Command)
	{
		using TCommand = CCommandBuffer::SCommand_RenderQuadContainerEx;
		static_assert(sizeof(vec4) == 16 && TCommand::SBatch::SLOT_BITS == 4);
		const auto &Batch = *Command.m_pBatch;
		const unsigned N = Batch.m_GridDivisions;
		if(m_MaterialIndexBuffer == nil || !Batch.m_Count || !Batch.m_NumTextures || Batch.m_NumTextures > TCommand::MAX_TEXTURES ||
			(N ? !Batch.ValidGrid(gs_GridVectors) : (!Batch.m_pLayers || Batch.m_Count > TCommand::MAX_LAYERS)) ||
			static_cast<size_t>(Command.m_State.m_BlendMode) > static_cast<size_t>(EMetalBlendMode::ADDITIVE))
			return false;
		const auto Pipeline = CurrentPipeline(LayerPipelineIndex(N != 0, static_cast<EMetalBlendMode>(Command.m_State.m_BlendMode)));
		if(Pipeline == nil)
			return false;
		__unsafe_unretained id<MTLTexture> aTextures[TCommand::MAX_TEXTURES];
		for(unsigned i = 0; i < Batch.m_NumTextures; ++i)
		{
			const int Slot = Batch.m_aTextures[i];
			if(Slot < 0 || static_cast<size_t>(Slot) >= m_vTextureSlots.size() || !m_vTextureSlots[Slot].m_Allocated || m_vTextureSlots[Slot].m_Texture == nil)
				return false;
			aTextures[i] = m_vTextureSlots[Slot].m_Texture;
		}
		for(unsigned i = Batch.m_NumTextures; i < TCommand::MAX_TEXTURES; ++i)
			aTextures[i] = aTextures[0];

		size_t Offset;
		if(!BeginRenderEncoder({0.0, 0.0, 0.0, 1.0}) ||
			!AllocateUniformData(N ? Batch.m_pGridData : Batch.m_pLayers, N ? Batch.GridVectorCount() * sizeof(vec4) : Batch.LayerBytes(), Offset))
			return false;
		SetScissor(Command.m_State);
		[m_CurrentRenderEncoder setRenderPipelineState:Pipeline];
		[m_CurrentRenderEncoder setVertexBuffer:m_aFrameSlots[m_CurrentFrameSlot].m_VertexBuffer offset:Offset atIndex:1];
		[m_CurrentRenderEncoder setFragmentTextures:aTextures withRange:NSMakeRange(0, TCommand::MAX_TEXTURES)];
		[m_CurrentRenderEncoder setFragmentSamplerState:Command.m_State.m_WrapMode == EWrapMode::CLAMP ? m_ClampSampler : m_RepeatSampler atIndex:0];
		const auto IndexType = N ? MTLIndexTypeUInt16 : MTLIndexTypeUInt32;
		const auto IndexBuffer = N ? m_MaterialIndexBuffer : m_QuadIndexBuffer;
		const size_t IndexCount = N ? SMaterialIndices::Count(N) : 6;
		const size_t IndexOffset = N ? SMaterialIndices::First(N) * sizeof(uint16_t) : 0;
		[m_CurrentRenderEncoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:IndexCount indexType:IndexType indexBuffer:IndexBuffer indexBufferOffset:IndexOffset instanceCount:Batch.GridInstanceCount()];
		return true;
	}

	bool DrawQuadContainerEx(const CCommandBuffer::SCommand_RenderQuadContainerEx &Command)
	{
		if(Command.m_pBatch)
			return DrawSpriteLayers(Command);
		if(Command.m_DrawNum == 0)
			return true;
		const bool Textured = Command.m_State.m_Texture >= 0;
		if(Textured && (static_cast<size_t>(Command.m_State.m_Texture) >= m_vTextureSlots.size() || !m_vTextureSlots[Command.m_State.m_Texture].m_Allocated))
			return false;
		size_t QuadOffset = 0;
		size_t QuadCount = 0;
		const SBufferContainerSlot *pContainer = nullptr;
		SBufferSlot *pBuffer = nullptr;
		if(!GetStandardQuadDrawResources(Command.m_BufferContainerIndex, Command.m_pOffset, Command.m_DrawNum, QuadOffset, QuadCount, pContainer, pBuffer))
			return false;
		if(!BeginRenderEncoder({0.0, 0.0, 0.0, 1.0}))
			return false;
		SMetalQuadContainerUniforms Uniforms;
		if(!BuildMvp(Command.m_State, Uniforms.m_MVP))
			return false;
		Uniforms.m_CenterRotation = {{Command.m_Center.x, Command.m_Center.y, Command.m_Rotation, 0.0f}};
		Uniforms.m_VertexColor = {{Command.m_VertexColor.r, Command.m_VertexColor.g, Command.m_VertexColor.b, Command.m_VertexColor.a}};
		size_t UniformOffset = 0;
		if(!AllocateUniformData(&Uniforms, sizeof(Uniforms), UniformOffset) || !PrepareContainerPipeline(Command.m_State, QuadContainerExPipelineIndex(Textured, static_cast<EMetalBlendMode>(Command.m_State.m_BlendMode)), *pBuffer, UniformOffset))
			return false;
		[m_CurrentRenderEncoder setFragmentBuffer:m_aFrameSlots[m_CurrentFrameSlot].m_VertexBuffer offset:UniformOffset atIndex:1];
		if(Textured)
		{
			[m_CurrentRenderEncoder setFragmentTexture:m_vTextureSlots[Command.m_State.m_Texture].m_Texture atIndex:0];
			[m_CurrentRenderEncoder setFragmentSamplerState:Command.m_State.m_WrapMode == EWrapMode::CLAMP ? m_ClampSampler : m_RepeatSampler atIndex:0];
		}
		[m_CurrentRenderEncoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:Command.m_DrawNum indexType:MTLIndexTypeUInt32 indexBuffer:m_QuadIndexBuffer indexBufferOffset:QuadOffset * 6 * sizeof(uint32_t)];
		(void)pContainer;
		(void)QuadCount;
		return true;
	}

	bool DrawQuadContainerAsSpriteMultiple(const CCommandBuffer::SCommand_RenderQuadContainerAsSpriteMultiple &Command)
	{
		if(Command.m_DrawNum == 0 || Command.m_DrawCount == 0)
			return true;
		const bool Colored = Command.m_pColoredSprites != nullptr;
		if(!Colored && !Command.m_pRenderInfo)
			return false;
		const bool Textured = Command.m_State.m_Texture >= 0;
		if(Textured && (static_cast<size_t>(Command.m_State.m_Texture) >= m_vTextureSlots.size() || !m_vTextureSlots[Command.m_State.m_Texture].m_Allocated))
			return false;
		size_t QuadOffset = 0;
		size_t QuadCount = 0;
		const SBufferContainerSlot *pContainer = nullptr;
		SBufferSlot *pBuffer = nullptr;
		if(!GetStandardQuadDrawResources(Command.m_BufferContainerIndex, Command.m_pOffset, Command.m_DrawNum, QuadOffset, QuadCount, pContainer, pBuffer) || QuadCount != 1)
			return false;
		if(!BeginRenderEncoder({0.0, 0.0, 0.0, 1.0}))
			return false;
		static_assert(sizeof(IGraphics::SRenderSpriteInfo) == sizeof(SMetalFloat4));
		static_assert(sizeof(IGraphics::SColoredSprite) == 2 * sizeof(SMetalFloat4));
		static_assert(offsetof(IGraphics::SColoredSprite, m_Color) == sizeof(SMetalFloat4));
		SMetalSpriteMultipleUniforms Uniforms{};
		if(!BuildMvp(Command.m_State, Uniforms.m_MVP))
			return false;
		Uniforms.m_Center = {{Command.m_Center.x, Command.m_Center.y, 0.0f, Colored ? 1.0f : 0.0f}};
		if(Colored)
			Uniforms.m_VertexColor = {{1.0f, 1.0f, 1.0f, 1.0f}};
		else
			Uniforms.m_VertexColor = {{Command.m_VertexColor.r, Command.m_VertexColor.g, Command.m_VertexColor.b, Command.m_VertexColor.a}};
		const auto *pInstances = Colored ? static_cast<const void *>(Command.m_pColoredSprites) : static_cast<const void *>(Command.m_pRenderInfo);
		const size_t Pipeline = SpriteMultiplePipelineIndex(Textured, static_cast<EMetalBlendMode>(Command.m_State.m_BlendMode));
		if(!PrepareInstancePipeline(Command.m_State, Pipeline, *pBuffer, Uniforms, pInstances,
			   MetalSpritePacketBytes(Command.m_DrawCount, Colored), true))
			return false;
		if(Textured)
		{
			[m_CurrentRenderEncoder setFragmentTexture:m_vTextureSlots[Command.m_State.m_Texture].m_Texture atIndex:0];
			[m_CurrentRenderEncoder setFragmentSamplerState:Command.m_State.m_WrapMode == EWrapMode::CLAMP ? m_ClampSampler : m_RepeatSampler atIndex:0];
		}
		[m_CurrentRenderEncoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:Command.m_DrawNum indexType:MTLIndexTypeUInt32 indexBuffer:m_QuadIndexBuffer indexBufferOffset:QuadOffset * 6 * sizeof(uint32_t) instanceCount:Command.m_DrawCount baseVertex:0 baseInstance:0];
		(void)pContainer;
		return true;
	}

	void Cmd_Clear(const CCommandBuffer::SCommand_Clear *pCommand)
	{
		if(m_MetalPerfEnabled)
			++m_MetalPerfClearCount;
		EndActiveEncoders();
		const MTLClearColor ClearColor = MTLClearColorMake(pCommand->m_Color.r, pCommand->m_Color.g, pCommand->m_Color.b, 0.0);
		const int ActiveTargetId = m_RenderTargetState.ActiveTargetId();
		if(ActiveTargetId >= 0 && static_cast<size_t>(ActiveTargetId) < m_vRenderTargets.size())
		{
			const SRenderTarget &Target = m_vRenderTargets[ActiveTargetId];
			if(Target.m_Allocated && BeginRenderEncoderForTexture(Target.m_Texture, Target.m_Width, Target.m_Height, ClearColor, MTLLoadActionClear, false))
				return;
		}
		else
		{
			SetCurrentBackbufferHasContents(false);
			if(BeginRenderEncoder(ClearColor))
				return;
		}
		if(m_CurrentRenderEncoder == nil && !m_SkipCurrentFrame)
			SetUnsupportedCommandError(pCommand);
	}

	void Cmd_Render(const CCommandBuffer::SCommand_Render *pCommand)
	{
		if(!DrawPrimitive(*pCommand) && !m_SkipCurrentFrame)
			SetUnsupportedCommandError(pCommand);
	}

	bool Cmd_RenderTarget_Create(const CCommandBuffer::SCommand_RenderTarget_Create *pCommand)
	{
		if(pCommand->m_TargetId < 0 || pCommand->m_Width <= 0 || pCommand->m_Height <= 0)
			return true;
		return CreateRenderTarget(pCommand->m_TargetId, pCommand->m_Width, pCommand->m_Height);
	}

	bool Cmd_RenderTarget_Destroy(const CCommandBuffer::SCommand_RenderTarget_Destroy *pCommand)
	{
		if(pCommand->m_TargetId < 0 || static_cast<size_t>(pCommand->m_TargetId) >= m_vRenderTargets.size() || !m_RenderTargetState.CanDestroy(pCommand->m_TargetId))
			return true;
		DestroyRenderTarget(pCommand->m_TargetId);
		return true;
	}

	bool Cmd_RenderTarget_Begin(const CCommandBuffer::SCommand_RenderTarget_Begin *pCommand)
	{
		if(m_MetalPerfEnabled)
			++m_MetalPerfRenderTargetSwitchCount;
		if(pCommand->m_TargetId < 0 || static_cast<size_t>(pCommand->m_TargetId) >= m_vRenderTargets.size() || m_RenderTargetState.IsActive())
			return true;
		const SRenderTarget &Target = m_vRenderTargets[pCommand->m_TargetId];
		if(!Target.m_Allocated || Target.m_Texture == nil)
			return true;
		EndActiveEncoders();
		if(!m_RenderTargetState.Begin(pCommand->m_TargetId))
			return true;
		if(BeginRenderEncoderForTexture(Target.m_Texture, Target.m_Width, Target.m_Height, MTLClearColorMake(pCommand->m_ClearColor.r, pCommand->m_ClearColor.g, pCommand->m_ClearColor.b, pCommand->m_ClearColor.a), MTLLoadActionClear, false))
			return true;
		m_RenderTargetState.Reset();
		return false;
	}

	bool Cmd_RenderTarget_End(const CCommandBuffer::SCommand_RenderTarget_End *pCommand)
	{
		(void)pCommand;
		if(m_MetalPerfEnabled)
			++m_MetalPerfRenderTargetSwitchCount;
		const int ActiveTargetId = m_RenderTargetState.ActiveTargetId();
		if(ActiveTargetId < 0 || static_cast<size_t>(ActiveTargetId) >= m_vRenderTargets.size())
			return true;
		EndActiveEncoders();
		m_RenderTargetState.End();
		return true;
	}

	bool Cmd_RenderTarget_Draw(const CCommandBuffer::SCommand_RenderTarget_Draw *pCommand)
	{
		if(pCommand->m_TargetId < 0 || static_cast<size_t>(pCommand->m_TargetId) >= m_vRenderTargets.size() || pCommand->m_pVertices == nullptr || pCommand->m_PrimCount == 0 || !m_RenderTargetState.CanDraw(pCommand->m_TargetId))
			return true;
		const SRenderTarget &Target = m_vRenderTargets[pCommand->m_TargetId];
		const auto Blend = static_cast<EMetalBlendMode>(pCommand->m_State.m_BlendMode);
		if(!Target.m_Allocated || Target.m_Texture == nil || static_cast<size_t>(Blend) > static_cast<size_t>(EMetalBlendMode::ADDITIVE))
			return false;
		return DrawStream(*pCommand, pCommand->m_State, CurrentPipeline(PipelineIndex(true, false, Blend)), Target.m_Texture, m_ClampSampler, nullptr, 0, pCommand->m_DitherBand);
	}

	void DrawBackdropRegions(const SBackdropRegions &Regions, const SRenderTarget &Target)
	{
		const SBackdropScissors Scissors(Regions, ivec2(static_cast<int>(Target.m_Width), static_cast<int>(Target.m_Height)));
		for(int i = 0; i < Scissors.m_Count; ++i)
		{
			const auto &Rect = Scissors.m_aRects[i];
			[m_CurrentRenderEncoder setScissorRect:MTLScissorRect{
				static_cast<NSUInteger>(Rect.m_X0),
				static_cast<NSUInteger>(Rect.m_Y0),
				static_cast<NSUInteger>(Rect.m_X1 - Rect.m_X0),
				static_cast<NSUInteger>(Rect.m_Y1 - Rect.m_Y0)}];
			[m_CurrentRenderEncoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:6 indexType:MTLIndexTypeUInt32 indexBuffer:m_QuadIndexBuffer indexBufferOffset:0];
		}
		m_HasBoundScissorRect = false;
	}

	bool Cmd_RenderTarget_GaussianBlurPass(const CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass *pCommand)
	{
		if(!m_RenderTargetState.IsActive() || m_GaussianBlurPipeline == nil || pCommand->m_SourceTargetId < 0 || pCommand->m_Radius < 1 || pCommand->m_Radius > IGraphics::GAUSSIAN_BLUR_MAX_RADIUS)
			return false;
		const int DestinationTargetId = m_RenderTargetState.ActiveTargetId();
		if(DestinationTargetId < 0 || pCommand->m_SourceTargetId == DestinationTargetId || static_cast<size_t>(pCommand->m_SourceTargetId) >= m_vRenderTargets.size() || static_cast<size_t>(DestinationTargetId) >= m_vRenderTargets.size())
			return false;
		const SRenderTarget &Source = m_vRenderTargets[pCommand->m_SourceTargetId];
		const SRenderTarget &Destination = m_vRenderTargets[DestinationTargetId];
		const bool DualKawase = IGraphics::UsesDualKawasePyramid(pCommand->m_Mode);
		if(!Source.m_Allocated || !Destination.m_Allocated || Source.m_Texture == nil || Destination.m_Texture == nil || Source.m_Width == 0 || Source.m_Height == 0 || Destination.m_Width == 0 || Destination.m_Height == 0 ||
			(!DualKawase && (Source.m_Width != Destination.m_Width || Source.m_Height != Destination.m_Height)) ||
			(DualKawase && (pCommand->m_Upsample ? (Source.m_Width >= Destination.m_Width || Source.m_Height >= Destination.m_Height) : (Source.m_Width <= Destination.m_Width || Source.m_Height <= Destination.m_Height))) || m_CurrentCommandBuffer == nil)
			return false;

		std::array<CCommandBuffer::SVertex, 4> aVertices{};
		// Metal 的 NDC 原点在下方、纹理 v=0 是首行；按目标纹理自身方向取样（不逐 Pass 上下翻转），
		// 与 Vulkan/OpenGL 保持同一采样方向，区域裁剪才能按目标纹理行号直接生效。
		aVertices[0].m_Pos = vec2(-1.0f, -1.0f);
		aVertices[0].m_Tex = vec2(0.0f, 1.0f);
		aVertices[1].m_Pos = vec2(1.0f, -1.0f);
		aVertices[1].m_Tex = vec2(1.0f, 1.0f);
		aVertices[2].m_Pos = vec2(1.0f, 1.0f);
		aVertices[2].m_Tex = vec2(1.0f, 0.0f);
		aVertices[3].m_Pos = vec2(-1.0f, 1.0f);
		aVertices[3].m_Tex = vec2(0.0f, 0.0f);
		for(CCommandBuffer::SVertex &Vertex : aVertices)
			Vertex.m_Color = CCommandBuffer::SColor{255, 255, 255, 255};

		SFrameSlot &Frame = m_aFrameSlots[m_CurrentFrameSlot];
		const size_t VertexBytes = sizeof(aVertices);
		size_t VertexOffset, VertexUniformOffset, FragmentUniformOffset;
		if(!ReserveDraw(VertexBytes, VertexOffset, VertexUniformOffset, sizeof(SMetalGaussianBlurUniforms), &FragmentUniformOffset))
			return false;
		mem_copy(static_cast<uint8_t *>(Frame.m_VertexBuffer.contents) + VertexOffset, aVertices.data(), VertexBytes);
		SMetalUniforms VertexUniforms{};
		VertexUniforms.m_MVP.m_v[0] = 1.0f;
		VertexUniforms.m_MVP.m_v[5] = 1.0f;
		VertexUniforms.m_MVP.m_v[10] = 1.0f;
		VertexUniforms.m_MVP.m_v[15] = 1.0f;
		VertexUniforms.m_Color = {{1.0f, 1.0f, 1.0f, 1.0f}};
		SMetalGaussianBlurUniforms FragmentUniforms{};
		const bool Gaussian = pCommand->m_Mode == IGraphics::EBlurMode::GAUSSIAN;
		FragmentUniforms.m_TexelOffsetRadius = {{Gaussian && !pCommand->m_Horizontal ? 0.0f : 1.0f / static_cast<float>(Source.m_Width), Gaussian && pCommand->m_Horizontal ? 0.0f : 1.0f / static_cast<float>(Source.m_Height), static_cast<float>(pCommand->m_Radius), static_cast<float>(pCommand->m_Mode)}};
		mem_copy(FragmentUniforms.m_Weights0.m_v, pCommand->m_aWeights.data(), sizeof(pCommand->m_aWeights));
		FragmentUniforms.m_Weights2.m_v[3] = static_cast<float>(pCommand->m_Pass);
		mem_copy(static_cast<uint8_t *>(Frame.m_VertexBuffer.contents) + VertexUniformOffset, &VertexUniforms, sizeof(VertexUniforms));
		mem_copy(static_cast<uint8_t *>(Frame.m_VertexBuffer.contents) + FragmentUniformOffset, &FragmentUniforms, sizeof(FragmentUniforms));

		// Begin 已在目标上创建编码器。沿用当前通道，避免清空后立即写回、再重新载入整张纹理。
		if(!BeginRenderEncoder({0.0, 0.0, 0.0, 0.0}))
			return false;
		[m_CurrentRenderEncoder setRenderPipelineState:m_GaussianBlurPipeline];
		[m_CurrentRenderEncoder setVertexBuffer:Frame.m_VertexBuffer offset:VertexOffset atIndex:0];
		[m_CurrentRenderEncoder setVertexBuffer:Frame.m_VertexBuffer offset:VertexUniformOffset atIndex:1];
		[m_CurrentRenderEncoder setFragmentBuffer:Frame.m_VertexBuffer offset:FragmentUniformOffset atIndex:1];
		[m_CurrentRenderEncoder setFragmentTexture:Source.m_Texture atIndex:0];
		[m_CurrentRenderEncoder setFragmentSamplerState:m_ClampSampler atIndex:0];
		DrawBackdropRegions(pCommand->m_Regions, Destination);
		return true;
	}

	bool WaitTargetReadback(CGraphicsTargetReadback &Request)
	{
		if(!Request.Pending())
			return true;
		if(Request.Recording())
		{
			// 同一命令片里的同步请求或第三次读回需要提前结算。只提交 GPU 工作，
			// 屏幕和多采样附件沿用到后续绘制，窗口仍由真正的 Swap 命令呈现。
			return CommitCurrentFrame(false, true);
		}
		const size_t Slot = *Request.SubmittedImage();
		id<MTLCommandBuffer> Commands = m_aFrameSlots[Slot].m_CommandBuffer;
		if(Commands != nil && Commands.status != MTLCommandBufferStatusCompleted && Commands.status != MTLCommandBufferStatusError)
		{
			const auto Start = m_MetalPerfEnabled ? time_get_nanoseconds() : std::chrono::nanoseconds::zero();
			[Commands waitUntilCompleted];
			if(m_MetalPerfEnabled)
			{
				++m_MetalPerfGpuCompletionWaitCount;
				m_MetalPerfGpuCompletionWaitMs += std::chrono::duration<double, std::milli>(time_get_nanoseconds() - Start).count();
			}
		}
		return PublishTargetReadbacks(Slot);
	}

	bool FlushTargetReadbacks()
	{
		return m_TargetReadbacks.Flush([this](auto &Request) { return WaitTargetReadback(Request); });
	}

	bool Cmd_RenderTarget_Readback(const CCommandBuffer::SCommand_RenderTarget_Readback *pCommand)
	{
		const bool Deferred = pCommand->m_pCompletion != nullptr;
		CGraphicsReadbackCompletion Output(pCommand->m_pImage, std::exchange(pCommand->m_pCompletion, nullptr));
		auto &Slot = m_TargetReadbacks.Next();
		if(!WaitTargetReadback(Slot.m_Request))
			return false;
		if(pCommand->m_TargetId < 0 || !pCommand->m_pImage || static_cast<size_t>(pCommand->m_TargetId) >= m_vRenderTargets.size() || m_RenderTargetState.IsActive())
			return true;
		const SRenderTarget &Target = m_vRenderTargets[pCommand->m_TargetId];
		if(!Target.m_Allocated || Target.m_Texture == nil || Target.m_Width == 0 || Target.m_Height == 0)
			return true;
		uint32_t Width, Height;
		if(!pCommand->ResolveExtent(Target.m_Width, Target.m_Height, Width, Height))
			return true;
		size_t RowBytes, Bytes;
		if(!ReadbackLayout(Width, Height, RowBytes, Bytes))
			return false;
		// 上面的等待可能刚提交本段。确实需要继续复制时才重开编码。
		if(!EnsureFrameSlice())
			return false;
		m_TargetReadbacks.ReuseStorage(Slot, Bytes);
		if(!ReserveTargetTransfer(Slot.m_Buffer, Bytes))
			return false;
		if(!EncodeReadback(Target.m_Texture, MTLOriginMake(0, 0, 0), Width, Height, Slot.m_Buffer.m_Buffer, 0, RowBytes))
			return false;
		Slot.m_LastFrame = m_FrameId;
		Slot.m_Request.Record(std::move(Output), Width, Height, true, RowBytes);
		return Deferred || FlushTargetReadbacks();
	}

	bool Cmd_RenderTarget_CaptureBackbuffer(const CCommandBuffer::SCommand_RenderTarget_CaptureBackbuffer *pCommand)
	{
		if(m_RenderTargetState.IsActive() || !HasValidBackbufferContents() || pCommand->m_TargetId < 0 || static_cast<size_t>(pCommand->m_TargetId) >= m_vRenderTargets.size())
			return true;
		const SRenderTarget &Target = m_vRenderTargets[pCommand->m_TargetId];
		if(!Target.m_Allocated || Target.m_Texture == nil || Target.m_Width == 0 || Target.m_Height == 0)
			return true;

		std::array<CCommandBuffer::SVertex, 4> aVertices{};
		aVertices[0].m_Pos = vec2(0.0f, 0.0f);
		// Vulkan 的背板捕获在 blit 里做了 Y 翻转（dst y=H..0），Metal 这里保持
		// 同样的目标方向，后续共用采样代码才能在各后端得到一致的模糊背景。
		aVertices[0].m_Tex = vec2(0.0f, 1.0f);
		aVertices[1].m_Pos = vec2(static_cast<float>(Target.m_Width), 0.0f);
		aVertices[1].m_Tex = vec2(1.0f, 1.0f);
		aVertices[2].m_Pos = vec2(static_cast<float>(Target.m_Width), static_cast<float>(Target.m_Height));
		aVertices[2].m_Tex = vec2(1.0f, 0.0f);
		aVertices[3].m_Pos = vec2(0.0f, static_cast<float>(Target.m_Height));
		aVertices[3].m_Tex = vec2(0.0f, 0.0f);
		for(CCommandBuffer::SVertex &Vertex : aVertices)
			Vertex.m_Color = CCommandBuffer::SColor{255, 255, 255, 255};

		SFrameSlot &Frame = m_aFrameSlots[m_CurrentFrameSlot];
		const size_t VertexBytes = sizeof(aVertices);
		size_t VertexOffset, UniformOffset;
		if(!ReserveDraw(VertexBytes, VertexOffset, UniformOffset))
			return false;
		mem_copy(static_cast<uint8_t *>(Frame.m_VertexBuffer.contents) + VertexOffset, aVertices.data(), VertexBytes);
		SMetalUniforms Uniforms{};
		CCommandBuffer::SState State{};
		State.m_ScreenTL = vec2(0.0f, 0.0f);
		State.m_ScreenBR = vec2(static_cast<float>(Target.m_Width), static_cast<float>(Target.m_Height));
		if(!BuildMvp(State, Uniforms.m_MVP))
			return false;
		Uniforms.m_Color = {{1.0f, 1.0f, 1.0f, 1.0f}};
		mem_copy(static_cast<uint8_t *>(Frame.m_VertexBuffer.contents) + UniformOffset, &Uniforms, sizeof(Uniforms));
		id<MTLRenderPipelineState> Pipeline = m_aPipelineStates[PipelineIndex(true, false, EMetalBlendMode::NONE)];
		if(Pipeline == nil || m_CurrentCommandBuffer == nil)
			return false;
		if(CurrentBackbufferTexture() == nil && !BeginRenderEncoder({0.0, 0.0, 0.0, 1.0}))
			return false;
		EndActiveEncoders();
		if(CurrentBackbufferTexture() == nil || !BeginRenderEncoderForTexture(Target.m_Texture, Target.m_Width, Target.m_Height, MTLClearColorMake(0.0, 0.0, 0.0, 1.0), MTLLoadActionClear, false))
			return false;
		[m_CurrentRenderEncoder setRenderPipelineState:Pipeline];
		[m_CurrentRenderEncoder setVertexBuffer:Frame.m_VertexBuffer offset:VertexOffset atIndex:0];
		[m_CurrentRenderEncoder setVertexBuffer:Frame.m_VertexBuffer offset:UniformOffset atIndex:1];
		[m_CurrentRenderEncoder setFragmentBuffer:Frame.m_VertexBuffer offset:UniformOffset atIndex:1];
		[m_CurrentRenderEncoder setFragmentTexture:CurrentBackbufferTexture() atIndex:0];
		[m_CurrentRenderEncoder setFragmentSamplerState:m_ClampSampler atIndex:0];
		DrawBackdropRegions(pCommand->m_Regions, Target);
		EndActiveEncoders();
		return true;
	}

	void EndActiveEncoders()
	{
		if(m_CurrentRenderEncoder != nil)
		{
			[m_CurrentRenderEncoder endEncoding];
			ReleaseMetalObject(m_CurrentRenderEncoder);
			m_CurrentRenderEncoder = nil;
			m_RenderEncoderStarted = false;
		}
		if(m_CurrentBlitEncoder != nil)
		{
			[m_CurrentBlitEncoder endEncoding];
			ReleaseMetalObject(m_CurrentBlitEncoder);
			m_CurrentBlitEncoder = nil;
		}
	}

	bool ClearOutsideViewport(id<MTLTexture> DrawableTexture)
	{
		if(m_ViewportWidth == m_DrawableWidth && m_ViewportHeight == m_DrawableHeight)
			return true;

		// drawable 的初始像素未定义，先清黑再把私有 backbuffer 贴到视口位置。
		MTLRenderPassDescriptor *pPass = [MTLRenderPassDescriptor renderPassDescriptor];
		pPass.colorAttachments[0].texture = DrawableTexture;
		pPass.colorAttachments[0].loadAction = MTLLoadActionClear;
		pPass.colorAttachments[0].storeAction = MTLStoreActionStore;
		pPass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1);
		id<MTLRenderCommandEncoder> Encoder = [m_CurrentCommandBuffer renderCommandEncoderWithDescriptor:pPass];
		if(Encoder == nil)
			return false;
		[Encoder endEncoding];
		if(m_MetalPerfEnabled)
		{
			++m_MetalPerfEncoderCount;
			++m_MetalPerfRenderEncoderCount;
		}
		return true;
	}

	bool CommitCurrentFrame(bool Present, bool WaitForCompletion)
	{
		if(m_CurrentCommandBuffer == nil || m_CommandBufferCommitted)
			return false;
		EndActiveEncoders();
		const bool BackbufferReady = HasValidBackbufferContents();
		// drawable 池最多 3 个，WindowServer 按显示器刷新率回收。逻辑帧率远高于
		// 刷新率时每帧 present 会耗尽池，nextDrawable 阻塞到下一个刷新周期，形成
		// 周期性锁帧卡顿。无 VSync 时按刷新周期主动节流 present：逻辑帧照常渲染
		// 提交，呈现均匀且不阻塞（录像/截图路径独立，不受节流影响）。
		bool EffectivePresent = Present;
		bool SkippedPresent = false;
		// 刷新率优先级：显式配置 > 显示器实际刷新率 > 不节流。
		// 配置为 0（未设置）时用缓存的实际刷新率，仍无法获取则不节流，
		// 避免 120/144Hz 显示器被错误地限制到 60Hz 呈现。
		const int RefreshRate = g_Config.m_GfxScreenRefreshRate > 0 ? g_Config.m_GfxScreenRefreshRate : m_PresentRefreshRateHz;
		if(EffectivePresent && RefreshRate > 0 && !m_VSync && !RecordingActive())
		{
			const std::chrono::nanoseconds Now = time_get_nanoseconds();
			const std::chrono::nanoseconds PresentInterval = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::duration<double>(1.0 / RefreshRate));
			// 距上次成功 present 不足刷新周期时跳过本帧 present。逻辑帧照常
			// 渲染提交，不被 nextDrawable 阻塞，呈现由 pacing 锚点精确化。
			if(m_LastPresentTimeNs.count() != 0 && Now - m_LastPresentTimeNs < PresentInterval)
			{
				EffectivePresent = false;
				SkippedPresent = true;
			}
		}
		// 最后才申请可呈现的图像。异步队列只约束前一批 GPU 工作，
		// 不等待 WindowServer 释放已经交付的图像。
		const bool PresentationRequested = EffectivePresent && BackbufferReady && m_pLayer != nullptr;
		bool CanPresent = false;
		if(PresentationRequested)
		{
			CAMetalLayer *pLayer = (__bridge CAMetalLayer *)m_pLayer;
			const auto DrawableAcquireStart = m_MetalPerfEnabled ? time_get_nanoseconds() : std::chrono::nanoseconds::zero();
			m_CurrentDrawable = RetainMetalObject([pLayer nextDrawable]);
			if(m_MetalPerfEnabled)
			{
				const double DrawableAcquireMs = std::chrono::duration<double, std::milli>(time_get_nanoseconds() - DrawableAcquireStart).count();
				++m_MetalPerfDrawableAcquireCount;
				m_MetalPerfDrawableAcquireMs += DrawableAcquireMs;
				m_MetalPerfDrawableAcquireMaxMs = std::max(m_MetalPerfDrawableAcquireMaxMs, DrawableAcquireMs);
				m_MetalPerfDrawableAcquireOver16MsCount += DrawableAcquireMs > 16.667;
				m_MetalPerfDrawableAcquireOver33MsCount += DrawableAcquireMs > 33.333;
				m_MetalPerfDrawableAcquireOver100MsCount += DrawableAcquireMs > 100.0;
			}
			id<MTLTexture> DrawableTexture = m_CurrentDrawable.texture;
			// SDL 可能已调整图层尺寸，渲染线程仍在使用上一帧的尺寸。
			if(DrawableTexture == nil || DrawableTexture.width != m_DrawableWidth || DrawableTexture.height != m_DrawableHeight)
			{
				SkippedPresent = true;
				if(m_MetalPerfEnabled)
					++m_MetalPerfDrawableUnavailableCount;
			}
			else if(ClearOutsideViewport(DrawableTexture))
			{
				m_CurrentBlitEncoder = RetainMetalObject([m_CurrentCommandBuffer blitCommandEncoder]);
				if(m_MetalPerfEnabled && m_CurrentBlitEncoder != nil)
					++m_MetalPerfBlitEncoderCount;
				if(m_CurrentBlitEncoder != nil)
				{
					[m_CurrentBlitEncoder copyFromTexture:CurrentBackbufferTexture() sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(m_ViewportWidth, m_ViewportHeight, 1) toTexture:DrawableTexture destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(m_ViewportX, m_ViewportY, 0)];
					[m_CurrentBlitEncoder endEncoding];
					ReleaseMetalObject(m_CurrentBlitEncoder);
					m_CurrentBlitEncoder = nil;
					CanPresent = true;
				}
			}
		}
		const bool FrameFinalized = CanPresent ?
			m_FrameState.FinalizeFrameForPresent(true) == CMetalFrameState::EFinalizeResult::PRESENTED :
			m_FrameState.FinalizeFrameWithoutPresent();
		const bool BackbufferPresented = CanPresent && FrameFinalized;
		const bool PresentationSucceeded = !PresentationRequested || SkippedPresent || BackbufferPresented;
		if(BackbufferPresented)
		{
			m_LastPresentTimeNs = time_get_nanoseconds();
			// iOS 模拟器的 MTLSimCommandBuffer 未实现 afterMinimumDuration 变体，
			// 直接调用会抛 unrecognized selector，这里按能力回退到普通呈现。
			if(!m_VSync && RefreshRate > 0 && [m_CurrentCommandBuffer respondsToSelector:@selector(presentDrawable:afterMinimumDuration:)])
			{
				// present pacing：把呈现时刻锚定到固定节奏序列，使每帧显示间隔
				// 精确等于刷新周期、帧内容年龄恒定，消除快速移动时的速度感波动。
				const std::chrono::nanoseconds PresentInterval = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::duration<double>(1.0 / RefreshRate));
				if(m_NextPresentTimeNs.count() == 0 || m_NextPresentTimeNs < m_LastPresentTimeNs)
					m_NextPresentTimeNs = m_LastPresentTimeNs;
				const double Duration = std::max(0.0, std::chrono::duration<double>(m_NextPresentTimeNs - m_LastPresentTimeNs).count());
				[m_CurrentCommandBuffer presentDrawable:m_CurrentDrawable afterMinimumDuration:Duration];
				m_NextPresentTimeNs += PresentInterval;
			}
			else
			{
				[m_CurrentCommandBuffer presentDrawable:m_CurrentDrawable];
			}
		}
		[m_CurrentCommandBuffer commit];
		m_TargetReadbacks.Submit(m_CurrentFrameSlot);
		m_FrameMemory->Submit(m_CurrentFrameSlot, m_FrameId);
		m_CommandBufferCommitted = true;
		// 只有当前提交确实携带可呈现的 drawable 才推进窗口录像；后续复用同一读回时不再计帧。
		if(BackbufferPresented)
			MarkFramePresented();
		// 只有同一逻辑帧的命令缓冲区分片需要沿用当前 backbuffer。
		// 节流或 drawable 不可用时也结束逻辑帧，下一帧按正常顺序轮转。
		m_BackbufferContinuationPending = CurrentBackbufferHasContents() && !Present;
		// 非 present 提交可能只是同一逻辑帧的 buffer slice；保留 drawable 和
		// backbuffer 内容供下一段继续 load。真正 present 或无 backbuffer 时再释放。
		if(Present || !CurrentBackbufferHasContents())
		{
			ReleaseMetalObject(m_CurrentDrawable);
			m_CurrentDrawable = nil;
		}
		if(BackbufferPresented || SkippedPresent)
			SetCurrentBackbufferHasContents(false);
		if(!WaitForCompletion)
			return PresentationSucceeded;
		const auto GpuCompletionWaitStart = m_MetalPerfEnabled ? time_get_nanoseconds() : std::chrono::nanoseconds::zero();
		[m_CurrentCommandBuffer waitUntilCompleted];
		if(m_MetalPerfEnabled)
		{
			++m_MetalPerfGpuCompletionWaitCount;
			m_MetalPerfGpuCompletionWaitMs += std::chrono::duration<double, std::milli>(time_get_nanoseconds() - GpuCompletionWaitStart).count();
		}
		if(!PublishTargetReadbacks(m_CurrentFrameSlot))
			return false;
		return PresentationSucceeded && m_CurrentCommandBuffer.status == MTLCommandBufferStatusCompleted;
	}

	static bool ReadbackLayout(size_t Width, size_t Height, size_t &RowBytes, size_t &Bytes)
	{
		size_t UnalignedRowBytes;
		if(!Width || !Height || !MetalCheckedMul(Width, 4, UnalignedRowBytes) || UnalignedRowBytes > std::numeric_limits<size_t>::max() - 255)
			return false;
		RowBytes = (UnalignedRowBytes + 255) & ~size_t(255);
		return MetalCheckedMul(RowBytes, Height, Bytes);
	}

	// 离屏、截图和像素读回共用复制编码器。连续读回之间没有绘制时不重开编码器。
	bool EncodeReadback(id<MTLTexture> Texture, MTLOrigin Origin, size_t Width, size_t Height, id<MTLBuffer> Buffer, size_t Offset, size_t RowBytes)
	{
		if(Texture == nil || Buffer == nil || !BeginBlitEncoder(false))
			return false;
		[m_CurrentBlitEncoder copyFromTexture:Texture sourceSlice:0 sourceLevel:0 sourceOrigin:Origin sourceSize:MTLSizeMake(Width, Height, 1) toBuffer:Buffer destinationOffset:Offset destinationBytesPerRow:RowBytes destinationBytesPerImage:RowBytes * Height];
		if(m_MetalPerfEnabled)
			m_MetalPerfReadbackBytes += RowBytes * Height;
		return true;
	}

	bool EncodeDrawableReadback(size_t &RowBytes)
	{
		size_t Bytes;
		if(!HasValidBackbufferContents() || !ReadbackLayout(m_ViewportWidth, m_ViewportHeight, RowBytes, Bytes))
			return false;
		auto &Frame = m_aFrameSlots[m_CurrentFrameSlot];
		// 录制一般逐帧消费同一块共享内存。只有未结算的提交才需要各自的缓冲。
		if(m_LastPresentedSlot && *m_LastPresentedSlot != m_CurrentFrameSlot && Frame.m_WindowTransfer.m_Capacity < Bytes &&
			m_LastPresentedCommandBuffer.status == MTLCommandBufferStatusCompleted)
		{
			auto &Previous = m_aFrameSlots[*m_LastPresentedSlot];
			if(Previous.m_WindowTransfer.m_Capacity >= Bytes)
			{
				if(Previous.m_CommandBuffer == m_LastPresentedCommandBuffer)
					PollPixelSample(Previous, true);
				std::swap(Frame.m_WindowTransfer, Previous.m_WindowTransfer);
				std::swap(Frame.m_LastWindowCopy, Previous.m_LastWindowCopy);
			}
		}
		ClearLastPresentedReadback();
		if(!ReserveTargetTransfer(Frame.m_WindowTransfer, Bytes))
			return false;
		Frame.m_LastWindowCopy = m_FrameId;
		return EncodeReadback(CurrentBackbufferTexture(), MTLOriginMake(0, 0, 0), m_ViewportWidth, m_ViewportHeight, Frame.m_WindowTransfer.m_Buffer, 0, RowBytes);
	}

	void StoreLastPresentedReadback(size_t RowBytes)
	{
		m_LastPresentedSlot = m_CurrentFrameSlot;
		m_LastPresentedCommandBuffer = RetainMetalObject(m_CurrentCommandBuffer);
		m_LastPresentedReadbackWidth = m_ViewportWidth;
		m_LastPresentedReadbackHeight = m_ViewportHeight;
		m_LastPresentedReadbackRowBytes = RowBytes;
	}

	void ClearLastPresentedReadback()
	{
		m_LastPresentedSlot.reset();
		ReleaseMetalObject(m_LastPresentedCommandBuffer);
		m_LastPresentedCommandBuffer = nil;
		m_LastPresentedReadbackWidth = 0;
		m_LastPresentedReadbackHeight = 0;
		m_LastPresentedReadbackRowBytes = 0;
	}

	ERunCommandReturnTypes Cmd_Screenshot(const CCommandBuffer::SCommand_TrySwapAndScreenshot *pCommand)
	{
		if(pCommand->m_pImage == nullptr || pCommand->m_pSwapped == nullptr)
		{
			SetResourceCommandError(pCommand);
			return RUN_COMMAND_COMMAND_ERROR;
		}
		pCommand->m_pImage->Free();
		if(!*pCommand->m_pSwapped)
		{
			size_t RowBytes = 0;
			if(!EncodeDrawableReadback(RowBytes) || !CommitCurrentFrame(true, true))
			{
				SetSwapError();
				return RUN_COMMAND_COMMAND_ERROR;
			}
			*pCommand->m_pSwapped = true;
			StoreLastPresentedReadback(RowBytes);
		}
		else if(!WaitForPresentedReadback())
		{
			SetSwapError();
			return RUN_COMMAND_COMMAND_ERROR;
		}
		const auto &Transfer = m_aFrameSlots[*m_LastPresentedSlot].m_WindowTransfer;
		if(!CompleteGraphicsTargetReadback(*pCommand->m_pImage, Transfer.m_pMapped, m_LastPresentedReadbackWidth, m_LastPresentedReadbackHeight,
			m_LastPresentedReadbackRowBytes, Transfer.m_Capacity, readback_image::EChannels::BGRA, std::malloc))
		{
			SetSwapError();
			return RUN_COMMAND_COMMAND_ERROR;
		}
		return RUN_COMMAND_COMMAND_HANDLED;
	}

	// 准星与编辑器共用同一份 1×1 复制。位置相对于私有 backbuffer，不包含窗口黑边。
	const uint8_t *EncodeBackbufferPixel(ivec2 Position, size_t WindowRowBytes)
	{
		if(m_CurrentCommandBuffer == nil || m_CommandBufferCommitted || !HasValidBackbufferContents() ||
			Position.x < 0 || Position.y < 0 || static_cast<uint32_t>(Position.x) >= m_ViewportWidth || static_cast<uint32_t>(Position.y) >= m_ViewportHeight)
			return nullptr;
		// 录像已经录入本帧的窗口复制时只记下偏移，不能再次采样或读取另一帧。
		if(WindowRowBytes)
			return m_aFrameSlots[m_CurrentFrameSlot].m_WindowTransfer.m_pMapped + static_cast<size_t>(Position.y) * WindowRowBytes + static_cast<size_t>(Position.x) * 4;
		constexpr size_t RowBytes = 256;
		size_t Offset;
		if(!ReserveFrameBytes(RowBytes, Offset))
			return nullptr;
		id<MTLBuffer> Readback = m_aFrameSlots[m_CurrentFrameSlot].m_VertexBuffer;
		if(Readback == nil || Readback.contents == nullptr)
			return nullptr;
		if(!EncodeReadback(CurrentBackbufferTexture(), MTLOriginMake(Position.x, Position.y, 0), 1, 1, Readback, Offset, RowBytes))
			return nullptr;
		return static_cast<const uint8_t *>(Readback.contents) + Offset;
	}

	void QueuePixelSample(const CFramePixelRequest &Request, size_t WindowRowBytes)
	{
		if(!Request.Pending())
			return;
		if(const auto *pPixel = EncodeBackbufferPixel(Request.m_Position, WindowRowBytes))
		{
			auto &Frame = m_aFrameSlots[m_CurrentFrameSlot];
			Frame.m_pPixelBytes = pPixel;
			Frame.m_PixelSample = Request;
		}
	}

	ERunCommandReturnTypes Cmd_ReadPixel(const CCommandBuffer::SCommand_TrySwapAndReadPixel *pCommand)
	{
		if(pCommand->m_pColor == nullptr || pCommand->m_pSwapped == nullptr)
		{
			SetResourceCommandError(pCommand);
			return RUN_COMMAND_COMMAND_ERROR;
		}
		*pCommand->m_pColor = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
		if(!*pCommand->m_pSwapped)
		{
			const int X = pCommand->m_Position.x;
			const int Y = pCommand->m_Position.y;
			if(X < 0 || Y < 0 || static_cast<uint32_t>(X) >= m_ViewportWidth || static_cast<uint32_t>(Y) >= m_ViewportHeight)
				return RUN_COMMAND_COMMAND_HANDLED;
			if(!HasValidBackbufferContents())
				return RUN_COMMAND_COMMAND_HANDLED;
			size_t RowBytes = 0;
			if(!VideoCaptureActive() || !EncodeDrawableReadback(RowBytes))
			{
				ClearLastPresentedReadback();
				RowBytes = 0;
			}
			const auto *pPixel = EncodeBackbufferPixel(pCommand->m_Position, RowBytes);
			if(!pPixel || !CommitCurrentFrame(true, true))
			{
				SetSwapError();
				return RUN_COMMAND_COMMAND_ERROR;
			}
			if(RowBytes)
				StoreLastPresentedReadback(RowBytes);
			*pCommand->m_pColor = ColorRGBA(pPixel[2] / 255.0f, pPixel[1] / 255.0f, pPixel[0] / 255.0f, 1.0f);
			*pCommand->m_pSwapped = true;
			return RUN_COMMAND_COMMAND_HANDLED;
		}
		if(!WaitForPresentedReadback() || pCommand->m_Position.x < 0 || pCommand->m_Position.y < 0 || static_cast<uint32_t>(pCommand->m_Position.x) >= m_LastPresentedReadbackWidth || static_cast<uint32_t>(pCommand->m_Position.y) >= m_LastPresentedReadbackHeight)
			return RUN_COMMAND_COMMAND_HANDLED;
		const uint8_t *pPixel = m_aFrameSlots[*m_LastPresentedSlot].m_WindowTransfer.m_pMapped + static_cast<size_t>(pCommand->m_Position.y) * m_LastPresentedReadbackRowBytes + static_cast<size_t>(pCommand->m_Position.x) * 4;
		*pCommand->m_pColor = ColorRGBA(pPixel[2] / 255.0f, pPixel[1] / 255.0f, pPixel[0] / 255.0f, 1.0f);
		return RUN_COMMAND_COMMAND_HANDLED;
	}

	ERunCommandReturnTypes Cmd_Swap(const CCommandBuffer::SCommand_Swap *pCommand)
	{
		size_t RowBytes = 0;
		if(!VideoCaptureActive() || !EncodeDrawableReadback(RowBytes))
		{
			ClearLastPresentedReadback();
			RowBytes = 0;
		}
		QueuePixelSample(pCommand->m_PixelSample, RowBytes);
		if(!CommitCurrentFrame(true, false))
		{
			SetSwapError();
			return RUN_COMMAND_COMMAND_ERROR;
		}
		if(RowBytes)
			StoreLastPresentedReadback(RowBytes);
		const auto Previous = m_FrameOverlap.Submit(pCommand->m_LimitGpuQueue && !m_VSync && !RecordingActive(),
			m_aFrameSlots, m_CurrentFrameSlot, [](const auto &Frame) { return Frame.m_FrameId; });
		if(Previous)
		{
			ReclaimFrameSlot(*Previous);
			if(SetGpuFailureError())
				return RUN_COMMAND_COMMAND_ERROR;
		}
		return RUN_COMMAND_COMMAND_HANDLED;
	}

	bool Cmd_MultiSampling(const CCommandBuffer::SCommand_MultiSampling *pCommand)
	{
		if(pCommand->m_pRetMultiSamplingCount == nullptr || pCommand->m_pRetOk == nullptr)
			return false;
		const uint32_t RequestedCount = pCommand->m_RequestedMultiSamplingCount;
		uint32_t SupportedCount = SupportedMultiSamplingCount(RequestedCount);
		*pCommand->m_pRetMultiSamplingCount = m_MultiSamplingCount;
		*pCommand->m_pRetOk = false;
		if(m_State != EMetalBackendState::INITIALIZED || m_RenderTargetState.IsActive() || m_CurrentDrawable != nil || m_RenderEncoderStarted || m_CurrentRenderEncoder != nil || m_CurrentBlitEncoder != nil)
		{
			dbg_msg("gfx/metal", "cannot change multisampling: state=%s target=%d drawable=%d render_encoder=%d current_render=%d blit=%d", MetalBackendStateName(m_State), m_RenderTargetState.IsActive() ? 1 : 0, m_CurrentDrawable != nil ? 1 : 0, m_RenderEncoderStarted ? 1 : 0, m_CurrentRenderEncoder != nil ? 1 : 0, m_CurrentBlitEncoder != nil ? 1 : 0);
			return false;
		}
		// 仅剩上一帧 backbuffer 内容时可以安全丢弃；切换采样数会在下一次
		// BeginRenderEncoder 中重新清屏，不能把旧内容误当作当前附件。
		SetCurrentBackbufferHasContents(false);
		if(SupportedCount != RequestedCount)
			log_warn("gfx/metal", "Requested %u FSAA samples, using %u.", RequestedCount, SupportedCount);
		if(SupportedCount == m_MultiSamplingCount)
		{
			*pCommand->m_pRetMultiSamplingCount = SupportedCount;
			*pCommand->m_pRetOk = true;
			return true;
		}
		if(SupportedCount > 0 && !CreatePipelineStates(SupportedCount, m_aMultiSamplePipelineStates))
		{
			// 某些设备虽然报告支持 sample count，但并非所有 Metal pipeline
			// 变体都能以该采样数创建；回退到单采样而不是让整帧命令失败。
			log_warn("gfx/metal", "MSAA pipeline creation failed for %u samples; falling back to single-sample rendering.", SupportedCount);
			ReleasePipelineStates(m_aMultiSamplePipelineStates);
			SupportedCount = 0;
		}
		if(SupportedCount == 0)
			ReleasePipelineStates(m_aMultiSamplePipelineStates);
		if(SupportedCount > 0 && HasSdfPipelines(m_aMediaIslandSdfPipelines) && HasSdfPipelines(m_aRoundedRectSdfPipelines) &&
			!CreateSdfPipelineStates(SupportedCount, m_aMultiSampleMediaIslandSdfPipelines, m_aMultiSampleRoundedRectSdfPipelines, m_aMultiSampleRoundedRectTexturePipelines))
		{
			dbg_msg("gfx/metal", "Qm SDF MSAA pipelines unavailable after FSAA change; using the existing geometry fallback");
			ReleasePipelineStates(m_aMultiSampleMediaIslandSdfPipelines);
			ReleasePipelineStates(m_aMultiSampleRoundedRectSdfPipelines);
			ReleasePipelineStates(m_aMultiSampleRoundedRectTexturePipelines);
		}
		if(SupportedCount > 0 && HasSdfPipelines(m_aProceduralRingPipelines) &&
			!CreateProceduralRingPipelineStates(SupportedCount, m_aMultiSampleProceduralRingPipelines))
		{
			dbg_msg("gfx/metal", "Procedural ring MSAA pipelines unavailable after FSAA change; using the existing geometry fallback");
			ReleasePipelineStates(m_aMultiSampleProceduralRingPipelines);
		}
		if(SupportedCount > 0 && HasSdfPipelines(m_aProceduralEntityPipelines) &&
			!CreateProceduralEntityPipelineStates(SupportedCount, m_aMultiSampleProceduralEntityPipelines))
		{
			dbg_msg("gfx/metal", "Procedural entity MSAA pipelines unavailable after FSAA change; using the existing geometry fallback");
			ReleasePipelineStates(m_aMultiSampleProceduralEntityPipelines);
		}
		if(SupportedCount == 0)
		{
			ReleasePipelineStates(m_aMultiSampleMediaIslandSdfPipelines);
			ReleasePipelineStates(m_aMultiSampleRoundedRectSdfPipelines);
			ReleasePipelineStates(m_aMultiSampleRoundedRectTexturePipelines);
			ReleasePipelineStates(m_aMultiSampleProceduralRingPipelines);
			ReleasePipelineStates(m_aMultiSampleProceduralEntityPipelines);
		}
		// Sample-count changes invalidate every in-flight attachment. Drain first
		// so no completed handler or GPU pass can still reference the old textures.
		WaitForGpuIdle();
		DestroyAllMultiSampleTextures();
		m_MultiSamplingCount = SupportedCount;
		if(m_pCapabilities != nullptr)
		{
			PublishTextCapabilities();
			const bool SdfPipelinesAvailable = HasSdfSupportForCurrentSampleCount();
			PublishSdfCapabilities(SdfPipelinesAvailable);
			m_pCapabilities->m_ProceduralRing.store(HasProceduralRingSupportForCurrentSampleCount(), std::memory_order_release);
			m_pCapabilities->m_ProceduralEntityBatch.store(HasProceduralEntitySupportForCurrentSampleCount(), std::memory_order_release);
		}
		*pCommand->m_pRetMultiSamplingCount = SupportedCount;
		*pCommand->m_pRetOk = true;
		return true;
	}

	void StartCommands(const CCommandBuffer &Buffer) override
	{
		m_ContinuesOnOverlay = Buffer.m_ContinuesOnOverlay;
		m_StreamRun.Begin(Buffer, true);
		const size_t EstimatedRenderCallCount = Buffer.m_RenderCallCount;
		const bool PerfEnabled = g_Config.m_QmMacosGraphicsDiagnostics != 0 || g_Config.m_QmGraphicsTrace != 0;
		if(PerfEnabled != m_MetalPerfEnabled)
		{
			m_MetalPerfEnabled = PerfEnabled;
			ResetMetalPerfStats();
			ClearMetalGpuTimingStats(m_MetalPerfGeneration.fetch_add(1, std::memory_order_acq_rel) + 1);
		}
		if(m_MetalPerfEnabled)
		{
			MaybeLogMetalPerfStats();
			m_MetalPerfFrameStart = time_get_nanoseconds();
			++m_MetalPerfFrameCount;
			m_MetalPerfEstimatedRenderCalls += EstimatedRenderCallCount;
		}
	}

	bool EnsureFrameSlice()
	{
		return (m_CurrentCommandBuffer != nil && !m_CommandBufferCommitted) || BeginFrameSlice();
	}

	void ReclaimFrameSlot(size_t Slot)
	{
		auto &Frame = m_aFrameSlots[Slot];
		if(!Frame.m_FrameId)
			return;
		if(m_FrameState.SlotState(Slot) == CMetalFrameState::ESlotState::IN_FLIGHT)
		{
			if(Frame.m_CommandBuffer == nil)
				return;
			// GPU 状态完成时，回调可能还在发布错误或读取统计。等待回调归还该槽，
			// 不能手动将它标记为完成，让稍后的销毁漏掉仍在执行的回调。
			const auto FrameSlotWaitStart = m_MetalPerfEnabled ? time_get_nanoseconds() : std::chrono::nanoseconds::zero();
			[Frame.m_CommandBuffer waitUntilCompleted];
			if(m_MetalPerfEnabled)
			{
				++m_MetalPerfFrameSlotWaitCount;
				m_MetalPerfFrameSlotWaitMs += std::chrono::duration<double, std::milli>(time_get_nanoseconds() - FrameSlotWaitStart).count();
			}
			if(m_FrameState.SlotState(Slot) == CMetalFrameState::ESlotState::IN_FLIGHT)
				return;
		}
		TFinishedFrames aFinished{};
		aFinished[Slot] = Frame.m_FrameId;
		ReleaseFinishedFrames(aFinished);
	}

	bool BeginFrameSlice()
	{
		// 同一队列按提交顺序读写受跟踪的私有附件。继续绘制时交接纹理所有权，
		// 顶点页仍按帧槽轮转，不为复用上一段的画面等待刚提交的工作。
		const bool ContinueBackbufferFrame = m_CommandBufferCommitted && m_BackbufferContinuationPending && CurrentBackbufferHasContents();
		const size_t Slot = m_FrameId == 0 ? 0 : (m_CurrentFrameSlot + 1) % gs_FrameSlotCount;
		SFrameSlot &Frame = m_aFrameSlots[Slot];
		TFinishedFrames aFinished;
		uint64_t FrameId = m_FrameState.BeginFrame(Slot, aFinished);
		if(!FrameId)
		{
			// 只有候选槽尚未完成时才需要等待；正常路径一次交接所有已完成帧。
			ReclaimFrameSlot(Slot);
			FrameId = m_FrameState.BeginFrame(Slot, aFinished);
			if(!FrameId)
				return false;
		}
		ReleaseFinishedFrames(aFinished);
		EndActiveEncoders();
		if(ContinueBackbufferFrame)
			Frame.ContinueFrom(m_aFrameSlots[m_CurrentFrameSlot]);
		else
			ReleaseMetalObject(m_CurrentDrawable);
		m_CurrentFrameSlot = Slot;
		Frame.m_CommandBuffer = RetainMetalObject([m_CommandQueue commandBuffer]);
		m_CurrentCommandBuffer = Frame.m_CommandBuffer;
		m_CommandBufferCommitted = false;
		m_BackbufferContinuationPending = false;
		// 编码器按命令片重开，活动离屏目标继续沿用，直到收到结束命令。
		m_RenderEncoderStarted = false;
		if(!ContinueBackbufferFrame)
		{
			m_CurrentDrawable = nil;
			Frame.m_BackbufferHasContents = false;
		}
		m_SkipCurrentFrame = false;
		Frame.m_FrameId = FrameId;
		if(m_CurrentCommandBuffer == nil)
		{
			// 没有命令缓冲就不会收到完成回调，不能把该帧槽永久标记为在途。
			m_FrameState.DiscardCurrentFrame();
			return false;
		}
		if(Frame.m_WindowTransfer.m_Capacity && m_LastPresentedSlot != Slot &&
			Frame.m_FrameId > Frame.m_LastWindowCopy && Frame.m_FrameId - Frame.m_LastWindowCopy > 600)
			ReleaseTargetTransfer(Frame.m_WindowTransfer);
		if(Frame.m_FrameId > 600 && (Frame.m_FrameId & 15) == 0)
		{
			m_FrameMemory->m_Upload.Trim(Frame.m_FrameId - 600, 1);
			m_FrameMemory->m_Geometry.Trim(Frame.m_FrameId - 600, 1);
			m_TargetReadbacks.Trim(Frame.m_FrameId, [this](auto &Transfer) { ReleaseTargetTransfer(Transfer); });
		}
		m_FrameId = Frame.m_FrameId;
		if(m_MetalPerfEnabled)
			++m_MetalPerfCommandBufferCount;
		const CMetalFrameState::SFrameCapture Capture{Frame.m_FrameId, Slot};
		const bool RecordGpuTiming = m_MetalPerfEnabled;
		const uint64_t GpuTimingGeneration = m_MetalPerfGeneration.load(std::memory_order_acquire);
		[m_CurrentCommandBuffer addCompletedHandler:^(id<MTLCommandBuffer> Buffer) {
			if(RecordGpuTiming)
				RecordMetalGpuExecutionTiming(Buffer, GpuTimingGeneration);
			const bool Success = Buffer.status == MTLCommandBufferStatusCompleted;
			m_GpuCompletion.CompleteFrame(m_FrameState, Capture, Success, m_LastCommandId.load(std::memory_order_relaxed), static_cast<int>(Buffer.status),
				[Buffer](char *pDescription, size_t DescriptionSize) {
					NSError *pError = Buffer.error;
					if(pError == nil)
					{
						str_copy(pDescription, "Metal command buffer failed", DescriptionSize);
						return;
					}
					const char *pDomain = pError.domain.UTF8String;
					const char *pLocalizedDescription = pError.localizedDescription.UTF8String;
					str_format(pDescription, DescriptionSize, "Metal command buffer failed (domain=%s, code=%lld, description=%s)",
						pDomain != nullptr ? pDomain : "unknown", static_cast<long long>(pError.code),
						pLocalizedDescription != nullptr ? pLocalizedDescription : "unknown");
				});
		}];
		return true;
	}

	void AbortReadbacks() noexcept override
	{
		m_TargetReadbacks.Cancel();
	}

	void AbortCommands(bool Initialization) noexcept override
	{
		(void)Initialization;
		// 后续 POST_SHUTDOWN 不再通过 StartCommands 创建新帧。
		m_State = EMetalBackendState::SHUTDOWN;
		EndActiveEncoders();
		m_RenderTargetState.Reset();
		if(!m_CommandBufferCommitted)
		{
			// 释放未提交的录制，避免 WaitForGpuIdle 再提交残缺帧或等待它完成。
			m_FrameState.DiscardCurrentFrame();
			SFrameSlot &Frame = m_aFrameSlots[m_CurrentFrameSlot];
			Frame.m_VertexBuffer = nil;
			Frame.m_PixelSample = {};
			Frame.m_pPixelBytes = nullptr;
			if(m_FrameMemory)
				m_FrameMemory->DiscardRecording();
			ReleaseMetalObject(Frame.m_CommandBuffer);
			Frame.m_CommandBuffer = nil;
			Frame.m_BackbufferHasContents = false;
			m_CurrentCommandBuffer = nil;
		}
		m_BackbufferContinuationPending = false;
		ReleaseMetalObject(m_CurrentDrawable);
		m_CurrentDrawable = nil;
		m_SkipCurrentFrame = true;
	}

	void EndCommands() override
	{
		// 世界段与帧尾共用编码器和上传页。同步读回、显式交换仍会就地提交。
		if(!m_ContinuesOnOverlay && m_CurrentCommandBuffer != nil && !m_CommandBufferCommitted)
			CommitCurrentFrame(false, false);
		if(m_MetalPerfEnabled && m_MetalPerfFrameStart != std::chrono::nanoseconds::zero())
		{
			const double ProcessingMs = std::chrono::duration<double, std::milli>(time_get_nanoseconds() - m_MetalPerfFrameStart).count();
			m_MetalPerfCommandProcessingMs += ProcessingMs;
			m_MetalPerfCommandProcessingMaxMs = std::max(m_MetalPerfCommandProcessingMaxMs, ProcessingMs);
			m_MetalPerfFrameStart = std::chrono::nanoseconds::zero();
		}
	}

	bool SkipCurrentFrameCommand(int Command) const
	{
		if(!m_SkipCurrentFrame)
			return false;
		switch(Command)
		{
		case CCommandBuffer::CMD_CLEAR:
		case CCommandBuffer::CMD_RENDER:
		case CCommandBuffer::CMD_RENDER_MEDIA_ISLAND_SDF:
		case CCommandBuffer::CMD_RENDER_ROUNDED_RECT_SDF:
		case CCommandBuffer::CMD_RENDER_PROCEDURAL_RING:
		case CCommandBuffer::CMD_RENDER_PROCEDURAL_ENTITY_BATCH:
		case CCommandBuffer::CMD_RENDER_TEX3D:
		case CCommandBuffer::CMD_BEGIN_3D:
		case CCommandBuffer::CMD_DRAW_MESH_3D:
		case CCommandBuffer::CMD_END_3D:
		case CCommandBuffer::CMD_RENDER_TARGET_BEGIN:
		case CCommandBuffer::CMD_RENDER_TARGET_END:
		case CCommandBuffer::CMD_RENDER_TARGET_DRAW:
		case CCommandBuffer::CMD_RENDER_TARGET_GAUSSIAN_BLUR_PASS:
		case CCommandBuffer::CMD_RENDER_TARGET_CAPTURE_BACKBUFFER:
		case CCommandBuffer::CMD_RENDER_TILE_LAYER:
		case CCommandBuffer::CMD_RENDER_BORDER_TILE:
		case CCommandBuffer::CMD_RENDER_QUAD_LAYER:
		case CCommandBuffer::CMD_RENDER_QUAD_LAYER_GROUPED:
		case CCommandBuffer::CMD_RENDER_TEXT:
		case CCommandBuffer::CMD_RENDER_QUAD_CONTAINER:
		case CCommandBuffer::CMD_RENDER_QUAD_CONTAINER_EX:
		case CCommandBuffer::CMD_RENDER_QUAD_CONTAINER_SPRITE_MULTIPLE:
		case CCommandBuffer::CMD_TRY_SWAP_AND_SCREENSHOT:
			return true;
		default:
			return false;
		}
	}

public:
	~CCommandProcessorFragment_Metal() override
	{
		WaitForGpuIdle();
		DestroyAllBufferContainers();
		DestroyAllBuffers();
		ReleaseGpuObjects();
		if(m_MetalView != nullptr)
			SDL_Metal_DestroyView(m_MetalView);
		for(size_t Slot = 0; Slot < m_vTextureSlots.size(); ++Slot)
			DestroyTexture(static_cast<int>(Slot));
		ReleaseCommandQueue();
		ReleaseDevice();
	}

	ERunCommandReturnTypes RunCommand(const CCommandBuffer::SCommand *pBaseCommand) override
	{
		@autoreleasepool
		{
			m_Error = {};
			const bool IsLifecycleCommand = pBaseCommand->m_Cmd == CCommandProcessorFragment_GLBase::CMD_PRE_INIT ||
				pBaseCommand->m_Cmd == CCommandProcessorFragment_GLBase::CMD_INIT ||
				pBaseCommand->m_Cmd == CCommandProcessorFragment_GLBase::CMD_SHUTDOWN ||
				pBaseCommand->m_Cmd == CCommandProcessorFragment_GLBase::CMD_POST_SHUTDOWN;
			if(!IsLifecycleCommand && SetGpuFailureError())
				return RUN_COMMAND_COMMAND_ERROR;
			if(m_State == EMetalBackendState::INITIALIZED && (m_CurrentCommandBuffer == nil || m_CommandBufferCommitted) &&
				CCommandBuffer::RequiresFrame(*pBaseCommand) && !BeginFrameSlice())
			{
				m_TargetReadbacks.Cancel();
				SetResourceCommandError(pBaseCommand);
				return RUN_COMMAND_COMMAND_ERROR;
			}
			if(!IsLifecycleCommand)
				m_LastCommandId.store(pBaseCommand->m_Cmd, std::memory_order_relaxed);
			if(!IsLifecycleCommand && SkipCurrentFrameCommand(pBaseCommand->m_Cmd))
				return RUN_COMMAND_COMMAND_HANDLED;
			switch(pBaseCommand->m_Cmd)
			{
			case CCommandProcessorFragment_SDL::CMD_INIT:
			case CCommandProcessorFragment_SDL::CMD_SHUTDOWN:
				return RUN_COMMAND_COMMAND_UNHANDLED;
			case CCommandProcessorFragment_GLBase::CMD_PRE_INIT:
				Cmd_PreInit(static_cast<const SCommand_PreInit *>(pBaseCommand));
				return RUN_COMMAND_COMMAND_HANDLED;
			case CCommandProcessorFragment_GLBase::CMD_INIT:
				Cmd_Init(static_cast<const SCommand_Init *>(pBaseCommand));
				// 初始化失败通过 SCommand_Init 的输出参数传播，不能污染包装器的粘滞错误，
				// 否则部分初始化清理无法提交后续 shutdown 命令。
				return RUN_COMMAND_COMMAND_HANDLED;
			case CCommandProcessorFragment_GLBase::CMD_SHUTDOWN:
				Cmd_Shutdown(static_cast<const SCommand_Shutdown *>(pBaseCommand));
				return RUN_COMMAND_COMMAND_HANDLED;
			case CCommandProcessorFragment_GLBase::CMD_POST_SHUTDOWN:
				Cmd_PostShutdown(static_cast<const SCommand_PostShutdown *>(pBaseCommand));
				return RUN_COMMAND_COMMAND_HANDLED;
			case CCommandBuffer::CMD_VSYNC:
			{
				const auto *pCommand = static_cast<const CCommandBuffer::SCommand_VSync *>(pBaseCommand);
				m_VSync = pCommand->m_VSync != 0;
				if(m_pLayer != nullptr)
	#if defined(CONF_PLATFORM_MACOS)
					((__bridge CAMetalLayer *)m_pLayer).displaySyncEnabled = m_VSync;
	#endif
				if(m_pLayer != nullptr)
					dbg_msg("gfx/metal", "layer vsync changed: requested=%d", m_VSync ? 1 : 0);
				if(pCommand->m_pRetOk != nullptr)
					*pCommand->m_pRetOk = m_pLayer != nullptr;
				return RUN_COMMAND_COMMAND_HANDLED;
			}
			case CCommandBuffer::CMD_UPDATE_VIEWPORT:
			{
				const auto *pCommand = static_cast<const CCommandBuffer::SCommand_Update_Viewport *>(pBaseCommand);
				UpdateViewport(pCommand->m_DrawableWidth, pCommand->m_DrawableHeight, pCommand->m_X, pCommand->m_Y, pCommand->m_Width, pCommand->m_Height);
				return RUN_COMMAND_COMMAND_HANDLED;
			}
			case CCommandBuffer::CMD_CREATE_BUFFER_OBJECT:
			{
				const auto *pCommand = static_cast<const CCommandBuffer::SCommand_CreateBufferObject *>(pBaseCommand);
				void *pUploadData = pCommand->m_pUploadData;
				auto pOwnedUpload = TakeGraphicsUpload(pCommand->m_pUploadData, pCommand->m_DeletePointer);
				const bool Success = CreateBuffer(pCommand->m_BufferIndex, pCommand->m_DataSize, pUploadData, pCommand->m_Flags);
				if(!Success)
					SetResourceCommandError(pCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_RECREATE_BUFFER_OBJECT:
			{
				const auto *pCommand = static_cast<const CCommandBuffer::SCommand_RecreateBufferObject *>(pBaseCommand);
				void *pUploadData = pCommand->m_pUploadData;
				auto pOwnedUpload = TakeGraphicsUpload(pCommand->m_pUploadData, pCommand->m_DeletePointer);
				const bool Success = RecreateBuffer(pCommand->m_BufferIndex, pCommand->m_DataSize, pUploadData, pCommand->m_Flags);
				if(!Success)
					SetResourceCommandError(pCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_UPDATE_BUFFER_OBJECT:
			{
				const auto *pCommand = static_cast<const CCommandBuffer::SCommand_UpdateBufferObject *>(pBaseCommand);
				void *pUploadData = pCommand->m_pUploadData;
				auto pOwnedUpload = TakeGraphicsUpload(pCommand->m_pUploadData, pCommand->m_DeletePointer);
				const size_t Offset = pCommand->m_Offset;
				const bool Success = UpdateBuffer(pCommand->m_BufferIndex, Offset, pCommand->m_DataSize, pUploadData);
				if(!Success)
					SetResourceCommandError(pCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_DELETE_BUFFER_OBJECT:
				DestroyBuffer(static_cast<const CCommandBuffer::SCommand_DeleteBufferObject *>(pBaseCommand)->m_BufferIndex);
				return RUN_COMMAND_COMMAND_HANDLED;
			case CCommandBuffer::CMD_CREATE_BUFFER_CONTAINER:
			{
				const auto *pCommand = static_cast<const CCommandBuffer::SCommand_CreateBufferContainer *>(pBaseCommand);
				const bool Success = UpdateBufferContainer(pCommand->m_BufferContainerIndex, pCommand->m_Stride, pCommand->m_VertBufferBindingIndex, pCommand->m_AttrCount, pCommand->m_pAttributes, true);
				if(!Success)
					SetResourceCommandError(pCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_UPDATE_BUFFER_CONTAINER:
			{
				const auto *pCommand = static_cast<const CCommandBuffer::SCommand_UpdateBufferContainer *>(pBaseCommand);
				const bool Success = UpdateBufferContainer(pCommand->m_BufferContainerIndex, pCommand->m_Stride, pCommand->m_VertBufferBindingIndex, pCommand->m_AttrCount, pCommand->m_pAttributes, false);
				if(!Success)
					SetResourceCommandError(pCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_DELETE_BUFFER_CONTAINER:
			{
				const auto *pCommand = static_cast<const CCommandBuffer::SCommand_DeleteBufferContainer *>(pBaseCommand);
				DestroyBufferContainer(pCommand->m_BufferContainerIndex, pCommand->m_DestroyAllBO);
				return RUN_COMMAND_COMMAND_HANDLED;
			}
			case CCommandBuffer::CMD_INDICES_REQUIRED_NUM_NOTIFY:
			{
				const unsigned int RequiredIndicesNum = static_cast<const CCommandBuffer::SCommand_IndicesRequiredNumNotify *>(pBaseCommand)->m_RequiredIndicesNum;
				if(!EnsureQuadIndexCapacity(RequiredIndicesNum))
				{
					SetResourceCommandError(pBaseCommand);
					return RUN_COMMAND_COMMAND_ERROR;
				}
				m_RequiredIndicesNum = std::max(m_RequiredIndicesNum, RequiredIndicesNum);
				return RUN_COMMAND_COMMAND_HANDLED;
			}
			case CCommandBuffer::CMD_TEXTURE_CREATE:
			{
				const auto *pCommand = static_cast<const CCommandBuffer::SCommand_Texture_Create *>(pBaseCommand);
				auto Release = TakeGraphicsUploadRelease(pCommand->m_Release);
				auto pData = TakeGraphicsUpload(pCommand->m_pData);
				const bool Success = CreateTexture(pCommand->m_Slot, pCommand->m_Width, pCommand->m_Height, EMetalTextureFormat::RGBA8, pCommand->m_Flags, pData.get());
				if(!Success)
					SetResourceCommandError(pCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_TEXTURE_UPDATE:
			{
				const auto *pCommand = static_cast<const CCommandBuffer::SCommand_Texture_Update *>(pBaseCommand);
				const bool Success = pCommand->ConsumePixels([&](const uint8_t *pPixels) {
					return UpdateTexture(pCommand->m_Slot, pCommand->m_X, pCommand->m_Y, pCommand->m_Width, pCommand->m_Height, EMetalTextureFormat::RGBA8, pPixels);
				});
				if(!Success)
					SetResourceCommandError(pCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_TEXTURE_DESTROY:
				DestroyTexture(static_cast<const CCommandBuffer::SCommand_Texture_Destroy *>(pBaseCommand)->m_Slot);
				return RUN_COMMAND_COMMAND_HANDLED;
			case CCommandBuffer::CMD_TEXT_TEXTURES_CREATE:
			{
				const auto *pCommand = static_cast<const CCommandBuffer::SCommand_TextTextures_Create *>(pBaseCommand);
				auto pTextData = TakeGraphicsUpload(pCommand->m_pTextData);
				auto pOutlineData = TakeGraphicsUpload(pCommand->m_pTextOutlineData);
				const bool TextSuccess = CreateTexture(pCommand->m_Slot, pCommand->m_Width, pCommand->m_Height, EMetalTextureFormat::R8, TextureFlag::NO_MIPMAPS, pTextData.get());
				const bool OutlineSuccess = CreateTexture(pCommand->m_SlotOutline, pCommand->m_Width, pCommand->m_Height, EMetalTextureFormat::R8, TextureFlag::NO_MIPMAPS, pOutlineData.get());
				const bool Success = TextSuccess && OutlineSuccess;
				if(!Success)
				{
					if(TextSuccess)
						DestroyTexture(pCommand->m_Slot);
					if(OutlineSuccess)
						DestroyTexture(pCommand->m_SlotOutline);
				}
				if(!Success)
					SetResourceCommandError(pCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_TEXT_TEXTURE_UPDATE:
			{
				const auto *pCommand = static_cast<const CCommandBuffer::SCommand_TextTexture_Update *>(pBaseCommand);
				auto pData = TakeGraphicsUpload(pCommand->m_pData);
				const bool Success = pCommand->View(pData.get()).Visit([&](const auto &Region, const uint8_t *pPixels) {
					return UpdateTexture(pCommand->m_Slot, Region.m_X, Region.m_Y, Region.m_Width, Region.m_Height, EMetalTextureFormat::R8, pPixels);
				});
				if(!Success)
					SetResourceCommandError(pCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_TEXT_TEXTURES_DESTROY:
			{
				const auto *pCommand = static_cast<const CCommandBuffer::SCommand_TextTextures_Destroy *>(pBaseCommand);
				DestroyTexture(pCommand->m_Slot);
				DestroyTexture(pCommand->m_SlotOutline);
					return RUN_COMMAND_COMMAND_HANDLED;
				}
			case CCommandBuffer::CMD_CLEAR:
				Cmd_Clear(static_cast<const CCommandBuffer::SCommand_Clear *>(pBaseCommand));
				return m_Error.m_ErrorType == GFX_ERROR_TYPE_NONE ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			case CCommandBuffer::CMD_RENDER:
				Cmd_Render(static_cast<const CCommandBuffer::SCommand_Render *>(pBaseCommand));
				return m_Error.m_ErrorType == GFX_ERROR_TYPE_NONE ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			case CCommandBuffer::CMD_RENDER_MEDIA_ISLAND_SDF:
			{
				const bool Success = DrawMediaIslandSdf(*static_cast<const CCommandBuffer::SCommand_RenderMediaIslandSdf *>(pBaseCommand));
				if(!Success)
					SetUnsupportedCommandError(pBaseCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_RENDER_ROUNDED_RECT_SDF:
			{
				const bool Success = DrawRoundedRectSdf(*static_cast<const CCommandBuffer::SCommand_RenderRoundedRectSdf *>(pBaseCommand));
				if(!Success)
					SetUnsupportedCommandError(pBaseCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_RENDER_PROCEDURAL_RING:
			{
				const bool Success = DrawProceduralRing(*static_cast<const CCommandBuffer::SCommand_RenderProceduralRing *>(pBaseCommand));
				if(!Success)
					SetUnsupportedCommandError(pBaseCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_RENDER_PROCEDURAL_ENTITY_BATCH:
			{
				const bool Success = DrawProceduralEntityBatch(*static_cast<const CCommandBuffer::SCommand_RenderProceduralEntityBatch *>(pBaseCommand));
				if(!Success)
					SetUnsupportedCommandError(pBaseCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_RENDER_TEX3D:
			{
				const bool Success = DrawTex3D(*static_cast<const CCommandBuffer::SCommand_RenderTex3D *>(pBaseCommand));
				if(!Success)
					SetUnsupportedCommandError(pBaseCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_CREATE_MESH_3D:
			{
				const auto *pCommand = static_cast<const CCommandBuffer::SCommand_CreateMesh3D *>(pBaseCommand);
				auto pOwnedUpload = TakeGraphicsUpload(pCommand->m_pVertices, pCommand->m_DeletePointer);
				SetUnsupportedCommandError(pBaseCommand);
				return RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_DELETE_MESH_3D:
			case CCommandBuffer::CMD_BEGIN_3D:
			case CCommandBuffer::CMD_DRAW_MESH_3D:
			case CCommandBuffer::CMD_END_3D:
				SetUnsupportedCommandError(pBaseCommand);
				return RUN_COMMAND_COMMAND_ERROR;
			case CCommandBuffer::CMD_RENDER_TARGET_CREATE:
			{
				const bool Success = Cmd_RenderTarget_Create(static_cast<const CCommandBuffer::SCommand_RenderTarget_Create *>(pBaseCommand));
				if(!Success)
					SetResourceCommandError(pBaseCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_RENDER_TARGET_DESTROY:
				Cmd_RenderTarget_Destroy(static_cast<const CCommandBuffer::SCommand_RenderTarget_Destroy *>(pBaseCommand));
				return RUN_COMMAND_COMMAND_HANDLED;
			case CCommandBuffer::CMD_RENDER_TARGET_BEGIN:
			{
				const bool Success = Cmd_RenderTarget_Begin(static_cast<const CCommandBuffer::SCommand_RenderTarget_Begin *>(pBaseCommand));
				if(!Success)
					SetUnsupportedCommandError(pBaseCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_RENDER_TARGET_END:
				Cmd_RenderTarget_End(static_cast<const CCommandBuffer::SCommand_RenderTarget_End *>(pBaseCommand));
				return RUN_COMMAND_COMMAND_HANDLED;
			case CCommandBuffer::CMD_RENDER_TARGET_DRAW:
			{
				const bool Success = Cmd_RenderTarget_Draw(static_cast<const CCommandBuffer::SCommand_RenderTarget_Draw *>(pBaseCommand));
				if(!Success)
					SetUnsupportedCommandError(pBaseCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_RENDER_TARGET_GAUSSIAN_BLUR_PASS:
			{
				const bool Success = Cmd_RenderTarget_GaussianBlurPass(static_cast<const CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass *>(pBaseCommand));
				if(!Success)
					SetUnsupportedCommandError(pBaseCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_RENDER_TARGET_READBACK:
			{
				const bool Success = Cmd_RenderTarget_Readback(static_cast<const CCommandBuffer::SCommand_RenderTarget_Readback *>(pBaseCommand));
				if(!Success)
					SetUnsupportedCommandError(pBaseCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_RENDER_TARGET_READBACK_FLUSH:
				if(FlushTargetReadbacks())
					return RUN_COMMAND_COMMAND_HANDLED;
				SetResourceCommandError(pBaseCommand);
				return RUN_COMMAND_COMMAND_ERROR;
			case CCommandBuffer::CMD_RENDER_TARGET_CAPTURE_BACKBUFFER:
			{
				const bool Success = Cmd_RenderTarget_CaptureBackbuffer(static_cast<const CCommandBuffer::SCommand_RenderTarget_CaptureBackbuffer *>(pBaseCommand));
				if(!Success)
					SetUnsupportedCommandError(pBaseCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_RENDER_TILE_LAYER:
			{
				const bool Success = DrawTileLayer(*static_cast<const CCommandBuffer::SCommand_RenderTileLayer *>(pBaseCommand), false, {}, {});
				if(!Success)
					SetUnsupportedCommandError(pBaseCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_RENDER_BORDER_TILE:
			{
				const bool Success = DrawBorderTile(*static_cast<const CCommandBuffer::SCommand_RenderBorderTile *>(pBaseCommand));
				if(!Success)
					SetUnsupportedCommandError(pBaseCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_RENDER_QUAD_LAYER:
			case CCommandBuffer::CMD_RENDER_QUAD_LAYER_GROUPED:
			{
				const bool Grouped = pBaseCommand->m_Cmd == CCommandBuffer::CMD_RENDER_QUAD_LAYER_GROUPED;
				const bool Success = DrawQuadLayer(*static_cast<const CCommandBuffer::SCommand_RenderQuadLayer *>(pBaseCommand), Grouped);
				if(!Success)
					SetUnsupportedCommandError(pBaseCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_RENDER_TEXT:
			{
				const bool Success = DrawText(*static_cast<const CCommandBuffer::SCommand_RenderText *>(pBaseCommand));
				if(!Success)
					SetUnsupportedCommandError(pBaseCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_RENDER_QUAD_CONTAINER:
			{
				const bool Success = DrawQuadContainer(*static_cast<const CCommandBuffer::SCommand_RenderQuadContainer *>(pBaseCommand));
				if(!Success)
					SetUnsupportedCommandError(pBaseCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_RENDER_QUAD_CONTAINER_EX:
			{
				const bool Success = DrawQuadContainerEx(*static_cast<const CCommandBuffer::SCommand_RenderQuadContainerEx *>(pBaseCommand));
				if(!Success)
					SetUnsupportedCommandError(pBaseCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_RENDER_QUAD_CONTAINER_SPRITE_MULTIPLE:
			{
				const bool Success = DrawQuadContainerAsSpriteMultiple(*static_cast<const CCommandBuffer::SCommand_RenderQuadContainerAsSpriteMultiple *>(pBaseCommand));
				if(!Success)
					SetUnsupportedCommandError(pBaseCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}
			case CCommandBuffer::CMD_SWAP:
				return Cmd_Swap(static_cast<const CCommandBuffer::SCommand_Swap *>(pBaseCommand));
			case CCommandBuffer::CMD_TRY_SWAP_AND_READ_PIXEL:
				return Cmd_ReadPixel(static_cast<const CCommandBuffer::SCommand_TrySwapAndReadPixel *>(pBaseCommand));
			case CCommandBuffer::CMD_TRY_SWAP_AND_SCREENSHOT:
				return Cmd_Screenshot(static_cast<const CCommandBuffer::SCommand_TrySwapAndScreenshot *>(pBaseCommand));
			case CCommandBuffer::CMD_MULTISAMPLING:
			{
				const bool Success = Cmd_MultiSampling(static_cast<const CCommandBuffer::SCommand_MultiSampling *>(pBaseCommand));
				if(!Success)
					SetUnsupportedCommandError(pBaseCommand);
				return Success ? RUN_COMMAND_COMMAND_HANDLED : RUN_COMMAND_COMMAND_ERROR;
			}

			// 这些命令由组合处理器中的 SDL/General fragment 接管。
			case CCommandBuffer::CMD_SIGNAL:
			case CCommandBuffer::CMD_WINDOW_CREATE_NTF:
			case CCommandBuffer::CMD_WINDOW_DESTROY_NTF:
				return RUN_COMMAND_COMMAND_UNHANDLED;

			default:
				SetUnsupportedCommandError(pBaseCommand);
				return RUN_COMMAND_COMMAND_ERROR;
			}
		}
	}
};
} // namespace

CCommandProcessorFragment_GLBase *CreateMetalCommandProcessorFragment()
{
	return new CCommandProcessorFragment_Metal();
}
