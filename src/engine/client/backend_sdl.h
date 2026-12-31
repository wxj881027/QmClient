#ifndef ENGINE_CLIENT_BACKEND_SDL_H
#define ENGINE_CLIENT_BACKEND_SDL_H

#include <base/dbg.h>
#include <base/detect.h>
#include <base/thread.h>

#include <engine/client/backend/backend_base.h>
#include <engine/client/graphics_threaded.h>
#include <engine/graphics.h>

#ifndef BACKEND_NO_SDL
#include <SDL3/SDL_video.h>
#else
struct SDL_Window;
typedef struct SDL_GLContextState *SDL_GLContext;
typedef uint32_t SDL_DisplayID;
#endif

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

#if defined(CONF_PLATFORM_MACOS) || defined(CONF_PLATFORM_IOS)
#include <objc/message.h>
#include <objc/runtime.h>

class CAutoreleasePool
{
private:
	id m_Pool;

public:
	CAutoreleasePool()
	{
		Class NSAutoreleasePoolClass = (Class)objc_getClass("NSAutoreleasePool");
		m_Pool = class_createInstance(NSAutoreleasePoolClass, 0);
		SEL selector = sel_registerName("init");
		((id (*)(id, SEL))objc_msgSend)(m_Pool, selector);
	}

	~CAutoreleasePool()
	{
		SEL selector = sel_registerName("drain");
		((id (*)(id, SEL))objc_msgSend)(m_Pool, selector);
	}
};
#endif

// basic threaded backend, abstract, missing init and shutdown functions
class CGraphicsBackend_Threaded : public IGraphicsBackend
{
private:
	TTranslateFunc m_TranslateFunc;
	std::string m_FatalError;
	bool m_FatalErrorTextUnavailable = false;
	SGfxWarningContainer m_Warning;
	std::atomic_bool m_SubmissionStopped = false;
	std::optional<CCommandBuffer> m_LifecycleCommands;

public:
	// constructed on the main thread, the rest of the functions is run on the render thread
	class ICommandProcessor
	{
	public:
		virtual ~ICommandProcessor() = default;
		virtual void RunBuffer(CCommandBuffer *pBuffer) = 0;

		virtual const SGfxErrorContainer &GetError() const = 0;
		virtual void ClearError() = 0;
		virtual void ErroneousCleanup() = 0;
		// 清除已记录的致命错误。默认什么都不做，只有能安全重置错误状态的后端
		// 才需要覆写它。@see CGraphicsBackend_Threaded::TakeFatalError
		virtual void ClearFatalError() {}

		virtual const SGfxWarningContainer &GetWarning() const = 0;
	};

	CGraphicsBackend_Threaded(TTranslateFunc &&TranslateFunc);

	void RunBuffer(CCommandBuffer *pBuffer) override;
	bool TryQueueFrameEnd(CCommandBuffer *pWorld, CCommandBuffer *pEnd) override;
	void RunBufferSingleThreadedUnsafe(CCommandBuffer *pBuffer) override;
	bool IsIdle() const override;
	void WaitForIdle() override;

	void ProcessError(const SGfxErrorContainer &Error) noexcept;

protected:
	// 主线程先准备初始化和关闭共用的缓冲，再创建处理器；返回指针由派生后端持有。
	template<typename TCreate>
	auto PrepareProcessor(TCreate &&Create) noexcept -> std::invoke_result_t<TCreate &>
	{
		using TResult = std::invoke_result_t<TCreate &>;
		static_assert(std::is_pointer_v<TResult> && std::is_base_of_v<ICommandProcessor, std::remove_pointer_t<TResult>>);
		if(m_LifecycleCommands || !m_Shutdown)
			return nullptr;
		try
		{
			m_LifecycleCommands.emplace(1024, 512);
			auto *pProcessor = Create();
			if(pProcessor != nullptr)
				return pProcessor;
		}
		catch(...)
		{
		}
		m_LifecycleCommands.reset();
		return nullptr;
	}

	CCommandBuffer *LifecycleCommands() noexcept { return m_LifecycleCommands ? &*m_LifecycleCommands : nullptr; }
	void ReleaseLifecycleCommands() noexcept
	{
		dbg_assert(m_Shutdown, "Lifecycle commands are still borrowed by the processor.");
		m_LifecycleCommands.reset();
	}

	bool StartProcessor(ICommandProcessor *pProcessor, THREAD_CREATE pfnCreate = thread_try_init);
	void StopProcessor();
	void ResetSubmissionStopForCleanup()
	{
		m_SubmissionStopped.store(false, std::memory_order_relaxed);
	}

	bool HasWarning() const
	{
		return m_Warning.m_WarningType != GFX_WARNING_TYPE_NONE;
	}

private:
	ICommandProcessor *m_pProcessor;
	std::atomic_bool m_Shutdown;
#if !defined(CONF_PLATFORM_EMSCRIPTEN)
	void WaitForIdleLocked(std::unique_lock<std::mutex> &Lock);
	std::mutex m_BufferSwapMutex;
	// 提交只唤醒图形线程。归还缓冲只唤醒确实在等待完成的调用方。
	std::condition_variable m_WorkReady;
	std::condition_variable m_BufferReturned;
	unsigned m_IdleWaiters = 0;
	CCommandBuffer *m_pBuffer;
	CCommandBuffer *m_pFrameEnd = nullptr;
	bool m_Started = false;
	std::atomic_bool m_BufferInProcess;
	void *m_pThread = nullptr;
	static void ThreadFunc(void *pUser);
#endif

public:
	const char *GetFatalError() const override;
	// 非破坏性查询：图形后端是否已记录致命错误。运行时错误会停止后续提交，
	// 由主循环消费并进入恢复流程；初始化错误仍由 ProcessError 直接报告。
	bool HasFatalError() const override;
	// 主线程非阻塞轮询；命令仍在执行时返回 false，完成后再消费故障。
	// 保存诊断并停止提交后清除待消费标记；GetFatalError 保留第一份故障。
	// 返回 true 表示刚刚消费掉一个致命错误。
	// 收尾流程仍可能向后端提交清理命令，停止标志保证这些提交不会再次执行。
	bool TakeFatalError() override;
	bool GetWarning(std::vector<std::string> &WarningStrings) override;
};

// takes care of implementation independent operations
class CCommandProcessorFragment_General
{
	void Cmd_Signal(const CCommandBuffer::SCommand_Signal *pCommand);

public:
	bool RunCommand(const CCommandBuffer::SCommand *pBaseCommand);
};

struct SBackendCapabilities
{
	bool m_TileBuffering = false;
	bool m_QuadBuffering = false;
	bool m_TextBuffering = false;
	bool m_QuadContainerBuffering = false;
	unsigned m_SpriteTextureSlots = 0;
	unsigned m_MaterialGridVectors = 0;
	unsigned m_MaterialTextureSlots = 1;
	bool m_ColoredSprites = false;
	bool m_TextOutlines = false;
	bool m_SolidStream = false;
	bool m_MaskTextures = false;
	bool m_TextStream = false;
	unsigned m_TextGridVectors = 0;

	bool m_MipMapping = false;
	bool m_NPOTTextures = false;
	bool m_3DTextures = false;
	bool m_2DArrayTextures = false;
	bool m_2DArrayTexturesAsExtension = false;
	bool m_ShaderSupport = false;
	std::atomic<bool> m_MediaIslandSdf{false};
	std::atomic<bool> m_RoundedRectSdf{false};
	// 圆角容器采样纹理的能力由后端发布。
	std::atomic<bool> m_RoundedRectSdfTexture{false};
	std::atomic<bool> m_ProceduralRing{false};
	std::atomic<bool> m_ProceduralEntityBatch{false};
	std::atomic<bool> m_Render3D{false};
	bool m_RenderTargets = false;
	bool m_RenderTargetDepth = false;
	bool m_RenderTargetGaussianBlur = false;
	bool m_BackbufferCapture = false;
	bool m_RenderTargetMSAA = false;
	// 离屏渲染目标真正可用的最大采样数（来自设备上限，与窗口 FSAA 配置无关）。
	// 视频导出在窗口不开 AA 的机器上也要能请求离屏多采样；1 表示只支持单采样目标。
	int m_RenderTargetMaxSamples = 1;
	// 读回命令是否保证点亮完成信号（GL 的 PBO 与同步回退都点亮；无信号后端
	// 只能整体空闲定序）。视频离屏导出据此选择阻塞结算或逐帧等待。
	bool m_ReadbackCompletionSignal = false;
	bool m_RenderTargetExternalPassRequiresSingleSample = false;
	bool m_SplitFrame = false;
	const char *m_pRenderTargetSupportReason = "not_initialized";

	// use quads as much as possible, even if the user config says otherwise
	bool m_TrianglesAsQuads = false;

	int m_ContextMajor = 0;
	int m_ContextMinor = 0;
	int m_ContextPatch = 0;

	// 只保存从 GL_VERSION/GLES_VERSION 解析出的真实上下文版本。
	// m_Context* 可能因兼容性降级而变化，不能用于展示实际驱动版本。
	int m_DetectedContextMajor = 0;
	int m_DetectedContextMinor = 0;
	int m_DetectedContextPatch = 0;

	void Reset()
	{
		m_TileBuffering = false;
		m_QuadBuffering = false;
		m_TextBuffering = false;
		m_QuadContainerBuffering = false;
		m_SpriteTextureSlots = 0;
		m_MaterialGridVectors = 0;
		m_MaterialTextureSlots = 1;
		m_ColoredSprites = false;
		m_TextOutlines = false;
		m_SolidStream = false;
		m_MaskTextures = false;
		m_TextStream = false;
		m_TextGridVectors = 0;
		m_MipMapping = false;
		m_NPOTTextures = false;
		m_3DTextures = false;
		m_2DArrayTextures = false;
		m_2DArrayTexturesAsExtension = false;
		m_ShaderSupport = false;
		m_MediaIslandSdf.store(false, std::memory_order_release);
		m_RoundedRectSdf.store(false, std::memory_order_release);
		m_RoundedRectSdfTexture.store(false, std::memory_order_release);
		m_ProceduralRing.store(false, std::memory_order_relaxed);
		m_ProceduralEntityBatch.store(false, std::memory_order_relaxed);
		m_Render3D.store(false, std::memory_order_release);
		m_RenderTargets = false;
		m_RenderTargetDepth = false;
		m_RenderTargetGaussianBlur = false;
		m_BackbufferCapture = false;
		m_RenderTargetMSAA = false;
		m_RenderTargetMaxSamples = 1;
		m_ReadbackCompletionSignal = false;
		m_RenderTargetExternalPassRequiresSingleSample = false;
		m_SplitFrame = false;
		m_pRenderTargetSupportReason = "not_initialized";
		m_TrianglesAsQuads = false;
		m_ContextMajor = 0;
		m_ContextMinor = 0;
		m_ContextPatch = 0;
		m_DetectedContextMajor = 0;
		m_DetectedContextMinor = 0;
		m_DetectedContextPatch = 0;
	}
};

// takes care of sdl related commands
class CCommandProcessorFragment_SDL
{
	// SDL stuff
	SDL_Window *m_pWindow = nullptr;
	SDL_GLContext m_GLContext = nullptr;

public:
	enum
	{
		CMD_INIT = CCommandBuffer::CMDGROUP_PLATFORM_SDL,
		CMD_SHUTDOWN,
	};

	struct SCommand_Init : public CCommandBuffer::SCommand
	{
		SCommand_Init() :
			SCommand(CMD_INIT) {}
		SDL_Window *m_pWindow;
		SDL_GLContext m_GLContext;
		bool *m_pContextBound = nullptr;
	};

	struct SCommand_Shutdown : public CCommandBuffer::SCommand
	{
		SCommand_Shutdown() :
			SCommand(CMD_SHUTDOWN) {}
	};

private:
	void Cmd_Init(const SCommand_Init *pCommand);
	void Cmd_Shutdown(const SCommand_Shutdown *pCommand);
	void Cmd_Swap(const CCommandBuffer::SCommand_Swap *pCommand, CCommandProcessorFragment_GLBase &Backend);
	void Cmd_VSync(const CCommandBuffer::SCommand_VSync *pCommand);
	void Cmd_WindowCreateNtf(const CCommandBuffer::SCommand_WindowCreateNtf *pCommand);
	void Cmd_WindowDestroyNtf(const CCommandBuffer::SCommand_WindowDestroyNtf *pCommand);

public:
	CCommandProcessorFragment_SDL();

	bool RunCommand(const CCommandBuffer::SCommand *pBaseCommand, CCommandProcessorFragment_GLBase &Backend);
};

// command processor implementation, uses the fragments to combine into one processor
class CCommandProcessor_SDL_GL : public CGraphicsBackend_Threaded::ICommandProcessor
{
	CCommandProcessorFragment_GLBase *m_pGLBackend;
	CCommandProcessorFragment_SDL m_SDL;
	CCommandProcessorFragment_General m_General;

	EBackendType m_BackendType;

	SGfxErrorContainer m_Error;
	SGfxWarningContainer m_Warning;

public:
	CCommandProcessor_SDL_GL(EBackendType BackendType, int GLMajor, int GLMinor, int GLPatch);
	~CCommandProcessor_SDL_GL() override;
	void RunBuffer(CCommandBuffer *pBuffer) noexcept override;

	const SGfxErrorContainer &GetError() const override;
	void ClearError() override { m_Error = {}; }
	void ErroneousCleanup() override;
	// 清除已记录的致命错误。只允许在「已经决定不再信任本帧图形输出」时调用，
	// 目的是让随后的收尾流程（Shutdown 仍会提交清理命令）不再重复触发断言。
	void ClearFatalError() override;

	const SGfxWarningContainer &GetWarning() const override;

	void HandleError() noexcept;
	void HandleWarning() noexcept;
};

static constexpr size_t gs_GpuInfoStringSize = 256;

// graphics backend implemented with SDL and the graphics library @see EBackendType
class CGraphicsBackend_SDL_GL : public CGraphicsBackend_Threaded
{
	SDL_Window *m_pWindow = nullptr;
	SDL_GLContext m_GLContext = nullptr;
	ICommandProcessor *m_pProcessor = nullptr;
	std::atomic<uint64_t> m_TextureMemoryUsage{0};
	std::atomic<uint64_t> m_BufferMemoryUsage{0};
	std::atomic<uint64_t> m_StreamMemoryUsage{0};
	std::atomic<uint64_t> m_StagingMemoryUsage{0};
	std::atomic<uint64_t> m_DeviceMemoryBudgetBytes{0};
	std::atomic<uint64_t> m_DeviceMemoryUsageBytes{0};
	std::atomic<uint64_t> m_DeviceMemoryBudgetSequence{0};
	std::atomic<bool> m_DeviceMemoryBudgetAvailable{false};

	TTwGraphicsGpuList m_GpuList;

	TGLBackendReadPresentedImageData m_ReadPresentedImageDataFunc;

	SBackendCapabilities m_Capabilities;

	char m_aVendorString[gs_GpuInfoStringSize] = {};
	char m_aVersionString[gs_GpuInfoStringSize] = {};
	char m_aRendererString[gs_GpuInfoStringSize] = {};

	EBackendType m_BackendType = BACKEND_TYPE_AUTO;
	EBackendType m_BackendOverride = BACKEND_TYPE_AUTO;

	char m_aErrorString[256];

	EBackendType DetectBackend() const;
	static void ClampDriverVersion(EBackendType BackendType);

	static SDL_DisplayID DisplayIdFromIndex(int Index);
	static int IndexFromDisplayId(SDL_DisplayID DisplayId);
	bool SetExclusiveFullscreenMode(int Index, int Width, int Height, int RefreshRate);

public:
	CGraphicsBackend_SDL_GL(TTranslateFunc &&TranslateFunc);
	void SetBackendOverride(EBackendType BackendType) override { m_BackendOverride = BackendType; }
	int Init(const char *pName, int *pScreen, int *pWidth, int *pHeight, int *pRefreshRate, int *pFsaaSamples, int Flags, int *pDesktopWidth, int *pDesktopHeight, int *pCurrentWidth, int *pCurrentHeight, class IStorage *pStorage) override;
	int Shutdown() override;

	uint64_t TextureMemoryUsage() const override;
	uint64_t BufferMemoryUsage() const override;
	uint64_t StreamedMemoryUsage() const override;
	uint64_t StagingMemoryUsage() const override;
	bool GetDeviceMemoryBudget(IGraphics::SDeviceMemoryBudget &Budget) const override;

	const TTwGraphicsGpuList &GetGpus() const override;

	int GetNumScreens() const override;
	const char *GetScreenName(int Index) const override;

	void GetVideoModes(CVideoMode *pModes, int MaxModes, int *pNumModes, float HiDPIScale, int MaxWindowWidth, int MaxWindowHeight, int Index) override;
	bool GetCurrentVideoMode(CVideoMode &CurMode, float HiDPIScale, int MaxWindowWidth, int MaxWindowHeight, int Index) override;

	void Minimize() override;
	void HideWindow() override;
	void ShowWindow() override;
	void SetWindowParams(int FullscreenMode, bool IsBorderless) override;
	bool SetWindowScreen(int Index, bool MoveToCenter, ivec2 *pDesktopSize) override;
	bool UpdateDisplayMode(int Index, ivec2 *pDesktopSize) override;
	int GetWindowScreen() override;
	uint32_t GetWindowId() const override;
	int WindowActive() override;
	int WindowOpen() override;
	void SetWindowGrab(bool Grab) override;
	bool ResizeWindow(int w, int h, int RefreshRate) override;
	void GetViewportSize(int &w, int &h) override;
	void GetDisplayCutoutInsets(int &Left, int &Right) override;
	void NotifyWindow() override;
	bool IsScreenKeyboardShown() override;

	void WindowDestroyNtf(uint32_t WindowId) override;
	void WindowCreateNtf(uint32_t WindowId) override;

	bool GetDriverVersion(EGraphicsDriverAgeType DriverAgeType, int &Major, int &Minor, int &Patch, const char *&pName, EBackendType BackendType) override;
	bool GetDetectedContextVersion(int &Major, int &Minor, int &Patch, const char *&pName) override;
	bool IsConfigModernAPI() override
	{
		if(g_Config.m_GfxGLMajor == 0 && m_Capabilities.m_DetectedContextMajor > 0)
		{
			if(m_BackendType == BACKEND_TYPE_OPENGL)
				return (m_Capabilities.m_DetectedContextMajor == 3 && m_Capabilities.m_DetectedContextMinor >= 3) || m_Capabilities.m_DetectedContextMajor >= 4;
			if(m_BackendType == BACKEND_TYPE_OPENGL_ES)
				return m_Capabilities.m_DetectedContextMajor >= 3;
		}
		return IsModernAPI(m_BackendType);
	}
	bool HasMediaIslandSdf() override { return m_Capabilities.m_MediaIslandSdf.load(std::memory_order_acquire); }
	bool HasRoundedRectSdf() override { return m_Capabilities.m_RoundedRectSdf.load(std::memory_order_acquire); }
	bool HasRoundedRectSdfTexture() override { return m_Capabilities.m_RoundedRectSdfTexture.load(std::memory_order_acquire); }
	bool HasProceduralRing() override { return m_Capabilities.m_ProceduralRing.load(std::memory_order_acquire); }
	bool HasProceduralEntityBatch() override { return m_Capabilities.m_ProceduralEntityBatch.load(std::memory_order_acquire); }
	bool HasRender3D() override { return m_Capabilities.m_Render3D.load(std::memory_order_acquire); }
	bool HasRenderTargetDepth() override { return m_Capabilities.m_RenderTargetDepth; }
	bool UseTrianglesAsQuad() override { return m_Capabilities.m_TrianglesAsQuads; }
	bool SupportsSplitFrame() const override { return m_Capabilities.m_SplitFrame; }
	bool HasTileBuffering() override { return m_Capabilities.m_TileBuffering; }
	bool HasQuadBuffering() override { return m_Capabilities.m_QuadBuffering; }
	bool HasTextBuffering() override { return m_Capabilities.m_TextBuffering; }
	bool HasQuadContainerBuffering() override { return m_Capabilities.m_QuadContainerBuffering; }
	unsigned MaterialGridVectors() const override { return m_Capabilities.m_MaterialGridVectors; }
	unsigned MaterialTextureSlots() const override { return m_Capabilities.m_MaterialTextureSlots; }
	unsigned SpriteTextureSlots() const override { return m_Capabilities.m_SpriteTextureSlots; }
	bool HasColoredSprites() const override { return m_Capabilities.m_ColoredSprites; }
	bool HasTextOutlines() const override { return m_Capabilities.m_TextOutlines; }
	bool HasMaskTextures() const override { return m_Capabilities.m_MaskTextures; }
	bool HasSolidStream() const override { return m_Capabilities.m_SolidStream; }
	bool HasTextStream() const override { return m_Capabilities.m_TextStream; }
	unsigned TextGridVectors() const override { return m_Capabilities.m_TextGridVectors; }
	bool HasRenderTargets() override { return m_Capabilities.m_RenderTargets; }
	bool HasRenderTargetGaussianBlur() override { return m_Capabilities.m_RenderTargetGaussianBlur; }
	bool HasBackbufferCapture() override { return m_Capabilities.m_BackbufferCapture; }
	bool HasRenderTargetMSAA() override { return m_Capabilities.m_RenderTargetMSAA; }
	int RenderTargetMaxSamples() override { return m_Capabilities.m_RenderTargetMaxSamples; }
	bool ReadbackCompletionSignal() const override { return m_Capabilities.m_ReadbackCompletionSignal; }
	bool RenderTargetExternalPassRequiresSingleSample() override { return m_Capabilities.m_RenderTargetExternalPassRequiresSingleSample; }
	const char *RenderTargetSupportReason() override { return m_Capabilities.m_RenderTargets ? "supported" : m_Capabilities.m_pRenderTargetSupportReason; }
	bool Uses2DTextureArrays() override { return m_Capabilities.m_2DArrayTextures; }
	bool HasTextureArraysSupport() const override { return m_Capabilities.m_2DArrayTextures || m_Capabilities.m_3DTextures; }

	const char *GetErrorString() override
	{
		if(m_aErrorString[0] != '\0')
			return m_aErrorString;

		return nullptr;
	}

	const char *GetVendorString() override
	{
		return m_aVendorString;
	}

	const char *GetVersionString() override
	{
		return m_aVersionString;
	}

	const char *GetRendererString() override
	{
		return m_aRendererString;
	}

	EBackendType GetBackendType() const override { return m_BackendType; }

	TGLBackendReadPresentedImageData &GetReadPresentedImageDataFuncUnsafe() override;

	std::optional<int> ShowMessageBox(const IGraphics::CMessageBox &MessageBox) override;

	static bool IsModernAPI(EBackendType BackendType);
};

#endif // ENGINE_CLIENT_BACKEND_SDL_H
