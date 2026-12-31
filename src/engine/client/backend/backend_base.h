#ifndef ENGINE_CLIENT_BACKEND_BACKEND_BASE_H
#define ENGINE_CLIENT_BACKEND_BACKEND_BASE_H

#include <engine/client/graphics_threaded.h>
#include <engine/graphics.h>

#ifndef BACKEND_NO_SDL
#include <SDL3/SDL_video.h>
#else
struct SDL_Window;
#endif

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct SBackendCapabilities;

enum EDebugGfxModes
{
	DEBUG_GFX_MODE_NONE = 0,
	DEBUG_GFX_MODE_MINIMUM,
	DEBUG_GFX_MODE_AFFECTS_PERFORMANCE,
	DEBUG_GFX_MODE_VERBOSE,
	DEBUG_GFX_MODE_ALL,
};

enum ERunCommandReturnTypes
{
	RUN_COMMAND_COMMAND_HANDLED = 0,
	RUN_COMMAND_COMMAND_UNHANDLED,
	RUN_COMMAND_COMMAND_WARNING,
	RUN_COMMAND_COMMAND_ERROR,
};

enum EGfxErrorType
{
	GFX_ERROR_TYPE_NONE = 0,
	GFX_ERROR_TYPE_INIT,
	GFX_ERROR_TYPE_OUT_OF_MEMORY_IMAGE,
	GFX_ERROR_TYPE_OUT_OF_MEMORY_BUFFER,
	GFX_ERROR_TYPE_OUT_OF_MEMORY_STAGING,
	GFX_ERROR_TYPE_STREAM_BUFFER_LIMIT,
	GFX_ERROR_TYPE_RENDER_RECORDING,
	GFX_ERROR_TYPE_RENDER_CMD_FAILED,
	GFX_ERROR_TYPE_RENDER_SUBMIT_FAILED,
	GFX_ERROR_TYPE_SWAP_FAILED,
	GFX_ERROR_TYPE_UNKNOWN,
};

enum EGfxWarningType
{
	GFX_WARNING_TYPE_NONE = 0,
	GFX_WARNING_TYPE_INIT_FAILED,
	GFX_WARNING_TYPE_INIT_FAILED_MISSING_INTEGRATED_GPU_DRIVER,
	GFX_WARNING_TYPE_INIT_FAILED_NO_DEVICE_WITH_REQUIRED_VERSION,
	GFX_WARNING_LOW_ON_MEMORY,
	GFX_WARNING_MISSING_EXTENSION,
	GFX_WARNING_TYPE_UNKNOWN,
};

struct SGfxErrorContainer
{
	struct SError
	{
		bool m_RequiresTranslation;
		std::string m_Err;

		bool operator==(const SError &Other) const
		{
			return m_RequiresTranslation == Other.m_RequiresTranslation && m_Err == Other.m_Err;
		}
	};
	EGfxErrorType m_ErrorType = EGfxErrorType::GFX_ERROR_TYPE_NONE;
	std::vector<SError> m_vErrors;
};

struct SGfxWarningContainer
{
	EGfxWarningType m_WarningType = EGfxWarningType::GFX_WARNING_TYPE_NONE;
	std::vector<std::string> m_vWarnings;
};

class CCommandProcessorFragment_GLBase
{
	bool m_FramePresented = false;

protected:
	SGfxErrorContainer m_Error;
	SGfxWarningContainer m_Warning;

	static void Texture2DTo3D(uint8_t *pImageBuffer, int ImageWidth, int ImageHeight, size_t PixelSize, int SplitCountWidth, int SplitCountHeight, uint8_t *pTarget3DImageData, int &Target3DImageWidth, int &Target3DImageHeight);

	// 异常后停止借用命令区的工作，丢弃未提交的录制；禁止继续提交残缺帧。
	virtual void AbortCommands(bool Initialization) noexcept {}

	virtual bool GetPresentedImageData(uint32_t &Width, uint32_t &Height, CImageInfo::EImageFormat &Format, std::vector<uint8_t> &vDstData) = 0;

public:
	virtual ~CCommandProcessorFragment_GLBase() = default;
	virtual ERunCommandReturnTypes RunCommand(const CCommandBuffer::SCommand *pBaseCommand) = 0;

	// 按执行批次收集真正提交呈现的窗口帧。截图也可能完成呈现，暂停时的交换命令则可能只上传资源。
	void ResetFramePresentation() noexcept { m_FramePresented = false; }
	void MarkFramePresented() noexcept { m_FramePresented = true; }
	bool FramePresented() const noexcept { return m_FramePresented; }

	virtual void StartCommands(const CCommandBuffer &Buffer) {}
	virtual void EndCommands() {}
	// CPU 消费者结束后取消跨缓冲保留的读回；不能继续等待已跳过的命令。
	virtual void AbortReadbacks() noexcept {}

	const SGfxErrorContainer &GetError() { return m_Error; }
	SGfxErrorContainer TakeError() noexcept
	{
		// 转移已有文本而不再分配；保留后端故障类型，后续命令仍能识别失败。
		SGfxErrorContainer Error;
		Error.m_ErrorType = m_Error.m_ErrorType;
		Error.m_vErrors.swap(m_Error.m_vErrors);
		return Error;
	}
	virtual void ErroneousCleanup() {}

	const SGfxWarningContainer &GetWarning() { return m_Warning; }
	SGfxWarningContainer TakeWarning() noexcept
	{
		SGfxWarningContainer Warning;
		Warning.m_WarningType = m_Warning.m_WarningType;
		Warning.m_vWarnings.swap(m_Warning.m_vWarnings);
		return Warning;
	}

	enum
	{
		CMD_PRE_INIT = CCommandBuffer::CMDGROUP_PLATFORM_GL,
		CMD_INIT,
		CMD_SHUTDOWN,
		CMD_POST_SHUTDOWN,
	};

	struct SCommand_PreInit : public CCommandBuffer::SCommand
	{
		SCommand_PreInit() :
			SCommand(CMD_PRE_INIT) {}

		SDL_Window *m_pWindow;
		uint32_t m_Width;
		uint32_t m_Height;

		char *m_pVendorString;
		char *m_pVersionString;
		char *m_pRendererString;

		TTwGraphicsGpuList *m_pGpuList;
		bool m_VSync = true;

		int *m_pInitError = nullptr;
		const char **m_pErrStringPtr = nullptr;
	};

	struct SCommand_Init : public CCommandBuffer::SCommand
	{
		SCommand_Init() :
			SCommand(CMD_INIT) {}

		SDL_Window *m_pWindow;
		uint32_t m_Width;
		uint32_t m_Height;

		class IStorage *m_pStorage;
		CRenderTargetWriteState *m_pRenderTargetWrites = nullptr;
		std::atomic<uint64_t> *m_pTextureMemoryUsage;
		std::atomic<uint64_t> *m_pBufferMemoryUsage;
		std::atomic<uint64_t> *m_pStreamMemoryUsage;
		std::atomic<uint64_t> *m_pStagingMemoryUsage;
		std::atomic<uint64_t> *m_pDeviceMemoryBudgetBytes;
		std::atomic<uint64_t> *m_pDeviceMemoryUsageBytes;
		std::atomic<uint64_t> *m_pDeviceMemoryBudgetSequence;
		std::atomic<bool> *m_pDeviceMemoryBudgetAvailable;

		TTwGraphicsGpuList *m_pGpuList;

		TGLBackendReadPresentedImageData *m_pReadPresentedImageDataFunc;

		SBackendCapabilities *m_pCapabilities;
		int *m_pInitError = nullptr;

		const char **m_pErrStringPtr = nullptr;

		char *m_pVendorString;
		char *m_pVersionString;
		char *m_pRendererString;

		int m_RequestedMajor;
		int m_RequestedMinor;
		int m_RequestedPatch;

		EBackendType m_RequestedBackend;

		int m_GlewMajor;
		int m_GlewMinor;
		int m_GlewPatch;
	};

	ERunCommandReturnTypes HandleCommandException(const CCommandBuffer::SCommand *pCommand) noexcept
	{
		const bool PreInit = pCommand != nullptr && pCommand->m_Cmd == CMD_PRE_INIT;
		const bool Init = pCommand != nullptr && pCommand->m_Cmd == CMD_INIT;
		AbortCommands(PreInit || Init);
		if(PreInit || Init)
		{
			int *pInitError = PreInit ? static_cast<const SCommand_PreInit *>(pCommand)->m_pInitError : static_cast<const SCommand_Init *>(pCommand)->m_pInitError;
			const char **ppError = PreInit ? static_cast<const SCommand_PreInit *>(pCommand)->m_pErrStringPtr : static_cast<const SCommand_Init *>(pCommand)->m_pErrStringPtr;
			if(pInitError != nullptr)
				*pInitError = -1;
			if(ppError != nullptr)
				*ppError = "Unexpected exception while initializing graphics.";
			// 初始化仍交给已有失败回退；失败码与固定文本不依赖再次分配。
			m_Warning.m_WarningType = GFX_WARNING_TYPE_INIT_FAILED;
			return m_Error.m_ErrorType == GFX_ERROR_TYPE_NONE ? RUN_COMMAND_COMMAND_WARNING : RUN_COMMAND_COMMAND_ERROR;
		}
		if(m_Error.m_ErrorType == GFX_ERROR_TYPE_NONE)
		{
			m_Error.m_ErrorType = GFX_ERROR_TYPE_RENDER_CMD_FAILED;
			try
			{
				m_Error.m_vErrors.push_back({false, "Unexpected exception while executing graphics commands."});
			}
			catch(...)
			{
				// 错误类型已经发布，主线程可使用固定兜底报告。
			}
		}
		return RUN_COMMAND_COMMAND_ERROR;
	}

	struct SCommand_Shutdown : public CCommandBuffer::SCommand
	{
		SCommand_Shutdown() :
			SCommand(CMD_SHUTDOWN) {}
	};

	struct SCommand_PostShutdown : public CCommandBuffer::SCommand
	{
		SCommand_PostShutdown() :
			SCommand(CMD_POST_SHUTDOWN) {}
	};
};

#endif
