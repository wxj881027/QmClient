#ifndef ENGINE_CLIENT_BACKEND_EGL_H
#define ENGINE_CLIENT_BACKEND_EGL_H

#ifdef BACKEND_NO_SDL

#include <engine/client/backend/backend_base.h>
#include <engine/client/backend_sdl.h>
#include <engine/client/graphics_threaded.h>
#include <engine/graphics.h>

#ifdef CONF_HEADLESS_EGL
#include <EGL/egl.h>
#include <EGL/eglext.h>

#endif
#include <atomic>
#include <cstdint>

#ifdef CONF_HEADLESS_EGL
class CCommandProcessorFragment_EGL
{
	EGLDisplay m_Display = nullptr;
	EGLSurface m_Surface = nullptr;

public:
	enum
	{
		CMD_INIT = CCommandBuffer::CMDGROUP_PLATFORM_SDL + 100,
		CMD_SHUTDOWN,
	};

	struct SCommand_Init : public CCommandBuffer::SCommand
	{
		SCommand_Init() :
			SCommand(CMD_INIT) {}
		EGLDisplay m_Display;
		EGLContext m_Context;
		EGLSurface m_Surface;
		bool *m_pContextBound;
	};

	struct SCommand_Shutdown : public CCommandBuffer::SCommand
	{
		SCommand_Shutdown() :
			SCommand(CMD_SHUTDOWN) {}
	};

	CCommandProcessorFragment_EGL() = default;

	bool RunCommand(const CCommandBuffer::SCommand *pBaseCommand);

private:
	void Cmd_Init(const SCommand_Init *pCommand);
	void Cmd_Shutdown(const SCommand_Shutdown *pCommand);
	void Cmd_Swap(const CCommandBuffer::SCommand_Swap *pCommand);
	void Cmd_VSync(const CCommandBuffer::SCommand_VSync *pCommand);
};

#endif
class CCommandProcessor_EGL_GL : public CGraphicsBackend_Threaded::ICommandProcessor
{
	CCommandProcessorFragment_GLBase *m_pGLBackend;
#ifdef CONF_HEADLESS_EGL
	CCommandProcessorFragment_EGL m_EGL;
#endif
	CCommandProcessorFragment_General m_General;

	SGfxErrorContainer m_Error;
	SGfxWarningContainer m_Warning;

public:
	CCommandProcessor_EGL_GL(EBackendType BackendType, int GLMajor, int GLMinor, int GLPatch);
	~CCommandProcessor_EGL_GL() override;
	void RunBuffer(CCommandBuffer *pBuffer) noexcept override;

	const SGfxErrorContainer &GetError() const override;
	void ClearError() override { m_Error = {}; }
	void ErroneousCleanup() override;
	const SGfxWarningContainer &GetWarning() const override;

	void HandleError() noexcept;
	void HandleWarning() noexcept;
};

class CGraphicsBackend_EGL : public CGraphicsBackend_Threaded
{
#ifdef CONF_HEADLESS_EGL
	EGLDisplay m_Display{nullptr};
	EGLContext m_Context{nullptr};
	EGLSurface m_Surface{nullptr};

#endif
	ICommandProcessor *m_pProcessor{nullptr};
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

	char m_aVendorString[256]{};
	char m_aVersionString[256]{};
	char m_aRendererString[256]{};
	char m_aErrorString[256]{};

	EBackendType m_BackendType = BACKEND_TYPE_OPENGL;
	int InitProcessor(int Width, int Height, IStorage *pStorage, int GlewMajor = 0, int GlewMinor = 0, int GlewPatch = 0);
	int InitOpenGL(int Width, int Height, int Flags, class IStorage *pStorage);
	void DestroyEglResources();

public:
	CGraphicsBackend_EGL(TTranslateFunc &&TranslateFunc);
	int Init(const char *pName, int *pScreen, int *pWidth, int *pHeight, int *pRefreshRate, int *pFsaaSamples, int Flags, int *pDesktopWidth, int *pDesktopHeight, int *pCurrentWidth, int *pCurrentHeight, class IStorage *pStorage) override;
	int Shutdown() override;

	uint64_t TextureMemoryUsage() const override;
	uint64_t BufferMemoryUsage() const override;
	uint64_t StreamedMemoryUsage() const override;
	uint64_t StagingMemoryUsage() const override;

	const TTwGraphicsGpuList &GetGpus() const override;
	int GetNumScreens() const override { return 1; }
	const char *GetScreenName(int Screen) const override { return "Offscreen"; }

	void GetVideoModes(CVideoMode *pModes, int MaxModes, int *pNumModes, float HiDPIScale, int MaxWindowWidth, int MaxWindowHeight, int ScreenId) override;
	bool GetCurrentVideoMode(CVideoMode &CurMode, float HiDPIScale, int MaxWindowWidth, int MaxWindowHeight, int ScreenId) override;

	void Minimize() override {}
	void HideWindow() override {}
	void ShowWindow() override {}
	void SetWindowParams(int FullscreenMode, bool IsBorderless) override {}
	bool SetWindowScreen(int Index, bool MoveToCenter, ivec2 *pDesktopSize) override { return false; }
	bool UpdateDisplayMode(int Index, ivec2 *pDesktopSize) override { return false; }
	uint32_t GetWindowId() const override { return 0; }
	int GetWindowScreen() override { return 0; }
	int WindowActive() override { return 1; }
	int WindowOpen() override { return 1; }
	void SetWindowGrab(bool Grab) override {}
	bool ResizeWindow(int w, int h, int RefreshRate) override { return false; }
	void GetViewportSize(int &w, int &h) override
	{
		w = 0;
		h = 0;
	}
	void GetDisplayCutoutInsets(int &Left, int &Right) override
	{
		Left = 0;
		Right = 0;
	}
	void NotifyWindow() override {}
	bool IsScreenKeyboardShown() override { return false; }
	void WindowDestroyNtf(uint32_t WindowId) override {}
	void WindowCreateNtf(uint32_t WindowId) override {}

	bool GetDriverVersion(EGraphicsDriverAgeType DriverAgeType, int &Major, int &Minor, int &Patch, const char *&pName, EBackendType BackendType) override;
	bool IsConfigModernAPI() override { return true; }
	bool UseTrianglesAsQuad() override { return m_Capabilities.m_TrianglesAsQuads; }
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
	EBackendType GetBackendType() const override { return m_BackendType; }

	const char *GetErrorString() override { return m_aErrorString[0] ? m_aErrorString : nullptr; }
	const char *GetVendorString() override { return m_aVendorString; }
	const char *GetVersionString() override { return m_aVersionString; }
	const char *GetRendererString() override { return m_aRendererString; }

	TGLBackendReadPresentedImageData &GetReadPresentedImageDataFuncUnsafe() override;

	std::optional<int> ShowMessageBox(const IGraphics::CMessageBox &MessageBox) override;
};

#endif // BACKEND_NO_SDL

#endif
