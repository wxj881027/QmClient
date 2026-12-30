#ifdef BACKEND_NO_SDL

#include "backend_egl.h"

#include "backend/graphics_command_execution.h"
#ifdef CONF_HEADLESS_EGL
#include "backend/opengl/backend_opengl3.h"
#endif
#ifdef CONF_BACKEND_VULKAN
#include "backend/vulkan/backend_vulkan.h"
#elif defined(CONF_BACKEND_METAL)
#include "backend/metal/backend_metal.h"
#endif
#include "graphics_threaded.h"

#include <base/dbg.h>
#include <base/log.h>
#include <base/sphore.h>
#include <base/str.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>

#ifdef CONF_HEADLESS_EGL
#include <GL/glew.h>

// ------------ CCommandProcessorFragment_EGL

void CCommandProcessorFragment_EGL::Cmd_Init(const SCommand_Init *pCommand)
{
	if(!eglBindAPI(EGL_OPENGL_API) || !eglMakeCurrent(pCommand->m_Display, pCommand->m_Surface, pCommand->m_Surface, pCommand->m_Context))
	{
		log_error("gfx/egl", "Failed to bind EGL context on the render thread: 0x%x", eglGetError());
		return;
	}
	m_Display = pCommand->m_Display;
	m_Surface = pCommand->m_Surface;
	*pCommand->m_pContextBound = true;
}

void CCommandProcessorFragment_EGL::Cmd_Shutdown(const SCommand_Shutdown *pCommand)
{
	(void)pCommand;
	if(!eglMakeCurrent(m_Display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT))
	{
		log_error("gfx/egl", "Failed to release EGL context on the render thread: 0x%x", eglGetError());
		eglReleaseThread();
	}
}

void CCommandProcessorFragment_EGL::Cmd_Swap(const CCommandBuffer::SCommand_Swap *pCommand)
{
	(void)pCommand;
	eglSwapBuffers(m_Display, m_Surface);
}

void CCommandProcessorFragment_EGL::Cmd_VSync(const CCommandBuffer::SCommand_VSync *pCommand)
{
	*pCommand->m_pRetOk = eglSwapInterval(m_Display, pCommand->m_VSync) == EGL_TRUE;
}

bool CCommandProcessorFragment_EGL::RunCommand(const CCommandBuffer::SCommand *pBaseCommand)
{
	switch(pBaseCommand->m_Cmd)
	{
	case CCommandProcessorFragment_GLBase::CMD_PRE_INIT:
	case CCommandProcessorFragment_GLBase::CMD_POST_SHUTDOWN:
		break;
	case CCommandBuffer::CMD_SWAP:
		Cmd_Swap(static_cast<const CCommandBuffer::SCommand_Swap *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_VSYNC:
		Cmd_VSync(static_cast<const CCommandBuffer::SCommand_VSync *>(pBaseCommand));
		break;
	case CMD_INIT:
		Cmd_Init(static_cast<const SCommand_Init *>(pBaseCommand));
		break;
	case CMD_SHUTDOWN:
		Cmd_Shutdown(static_cast<const SCommand_Shutdown *>(pBaseCommand));
		break;
	default:
		return false;
	}
	return true;
}

#endif
// ------------ CCommandProcessor_EGL_GL

CCommandProcessor_EGL_GL::CCommandProcessor_EGL_GL(EBackendType BackendType, int GLMajor, int GLMinor, int GLPatch)
{
#ifdef CONF_BACKEND_VULKAN
	if(BackendType == BACKEND_TYPE_VULKAN)
	{
		m_pGLBackend = CreateVulkanCommandProcessorFragment();
		return;
	}
#elif defined(CONF_BACKEND_METAL)
	if(BackendType == BACKEND_TYPE_METAL)
	{
		m_pGLBackend = CreateMetalCommandProcessorFragment();
		return;
	}
#endif
#ifdef CONF_HEADLESS_EGL
	if(BackendType == BACKEND_TYPE_OPENGL)
	{
		if(GLMajor < 2)
			m_pGLBackend = new CCommandProcessorFragment_OpenGL();
		else if(GLMajor == 2)
			m_pGLBackend = new CCommandProcessorFragment_OpenGL2();
		else if(GLMajor == 3 && GLMinor == 0)
			m_pGLBackend = new CCommandProcessorFragment_OpenGL3();
		else if((GLMajor == 3 && GLMinor == 3) || GLMajor >= 4)
			m_pGLBackend = new CCommandProcessorFragment_OpenGL3_3();
		else
			m_pGLBackend = new CCommandProcessorFragment_OpenGL3_3();
		return;
	}
#endif
	dbg_assert_failed("Unsupported headless backend: %d", (int)BackendType);
}

CCommandProcessor_EGL_GL::~CCommandProcessor_EGL_GL()
{
	delete m_pGLBackend;
}

void CCommandProcessor_EGL_GL::RunBuffer(CCommandBuffer *pBuffer) noexcept
{
	const auto Result = RunGraphicsCommandBuffer(*m_pGLBackend, *pBuffer, [this](const CCommandBuffer::SCommand *pCommand) {

#ifdef CONF_HEADLESS_EGL
		if(m_EGL.RunCommand(pCommand))
			return true;
#endif
		return m_General.RunCommand(pCommand);
	});
	if(Result == RUN_COMMAND_COMMAND_ERROR)
		HandleError();
	else if(Result == RUN_COMMAND_COMMAND_WARNING)
		HandleWarning();
}

const SGfxErrorContainer &CCommandProcessor_EGL_GL::GetError() const
{
	return m_Error;
}

void CCommandProcessor_EGL_GL::ErroneousCleanup()
{
	m_pGLBackend->ErroneousCleanup();
}

const SGfxWarningContainer &CCommandProcessor_EGL_GL::GetWarning() const
{
	return m_Warning;
}

void CCommandProcessor_EGL_GL::HandleError() noexcept
{
	m_Error = m_pGLBackend->TakeError();
}

void CCommandProcessor_EGL_GL::HandleWarning() noexcept
{
	m_Warning = m_pGLBackend->TakeWarning();
}

// ------------ CGraphicsBackend_EGL

CGraphicsBackend_EGL::CGraphicsBackend_EGL(TTranslateFunc &&TranslateFunc) :
	CGraphicsBackend_Threaded(std::move(TranslateFunc))
{
}

#ifdef CONF_HEADLESS_EGL
static bool BackendInitGlew(int &GlewMajor, int &GlewMinor, int &GlewPatch)
{
	glewExperimental = GL_TRUE;
#ifdef CONF_GLEW_HAS_CONTEXT_INIT
	const GLenum InitResult = glewContextInit();
	if(InitResult != GLEW_OK)
	{
		log_error("gfx", "Unable to init glew (glewContextInit): %s", glewGetErrorString(InitResult));
		return false;
	}
#else
	const GLenum InitResult = glewInit();
	// There is no GLX display when rendering headlessly through EGL, in which case glewInit
	// has already initialized the context with glewContextInit internally.
	if(InitResult != GLEW_OK && InitResult != GLEW_ERROR_NO_GLX_DISPLAY)
	{
		log_error("gfx", "Unable to init glew (glewInit): %s", glewGetErrorString(InitResult));
		return false;
	}
#endif

#ifdef GLEW_VERSION_4_6
	if(GLEW_VERSION_4_6)
	{
		GlewMajor = 4;
		GlewMinor = 6;
		GlewPatch = 0;
		return true;
	}
#endif
#ifdef GLEW_VERSION_4_5
	if(GLEW_VERSION_4_5)
	{
		GlewMajor = 4;
		GlewMinor = 5;
		GlewPatch = 0;
		return true;
	}
#endif
	if(GLEW_VERSION_4_4)
	{
		GlewMajor = 4;
		GlewMinor = 4;
		GlewPatch = 0;
		return true;
	}
	if(GLEW_VERSION_4_3)
	{
		GlewMajor = 4;
		GlewMinor = 3;
		GlewPatch = 0;
		return true;
	}
	if(GLEW_VERSION_4_2)
	{
		GlewMajor = 4;
		GlewMinor = 2;
		GlewPatch = 0;
		return true;
	}
	if(GLEW_VERSION_4_1)
	{
		GlewMajor = 4;
		GlewMinor = 1;
		GlewPatch = 0;
		return true;
	}
	if(GLEW_VERSION_4_0)
	{
		GlewMajor = 4;
		GlewMinor = 0;
		GlewPatch = 0;
		return true;
	}
	if(GLEW_VERSION_3_3)
	{
		GlewMajor = 3;
		GlewMinor = 3;
		GlewPatch = 0;
		return true;
	}
	if(GLEW_VERSION_3_0)
	{
		GlewMajor = 3;
		GlewMinor = 0;
		GlewPatch = 0;
		return true;
	}
	if(GLEW_VERSION_2_1)
	{
		GlewMajor = 2;
		GlewMinor = 1;
		GlewPatch = 0;
		return true;
	}
	if(GLEW_VERSION_2_0)
	{
		GlewMajor = 2;
		GlewMinor = 0;
		GlewPatch = 0;
		return true;
	}
	if(GLEW_VERSION_1_5)
	{
		GlewMajor = 1;
		GlewMinor = 5;
		GlewPatch = 0;
		return true;
	}
	if(GLEW_VERSION_1_4)
	{
		GlewMajor = 1;
		GlewMinor = 4;
		GlewPatch = 0;
		return true;
	}

	GlewMajor = 1;
	GlewMinor = 1;
	GlewPatch = 0;
	return true;
}

int CGraphicsBackend_EGL::InitOpenGL(int Width, int Height, int Flags, IStorage *pStorage)
{
	(void)Flags;
	m_aErrorString[0] = '\0';

	// Initialize EGL
	m_Display = EGL_NO_DISPLAY;

	// Prefer a surfaceless EGL display when available (works on headless systems).
	// EGL 1.5
#if defined(EGL_VERSION_1_5) && defined(EGL_PLATFORM_SURFACELESS_MESA)
	m_Display = eglGetPlatformDisplay(
		EGL_PLATFORM_SURFACELESS_MESA,
		EGL_DEFAULT_DISPLAY,
		nullptr);
#endif

	// EGL_EXT_platform_base
#if defined(EGL_EXT_platform_base) && defined(EGL_PLATFORM_SURFACELESS_MESA)
	if(m_Display == EGL_NO_DISPLAY)
	{
		auto pfnGetPlatformDisplay =
			(PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");

		if(pfnGetPlatformDisplay)
		{
			m_Display = pfnGetPlatformDisplay(
				EGL_PLATFORM_SURFACELESS_MESA,
				EGL_DEFAULT_DISPLAY,
				nullptr);
		}
	}
#endif

	// Fall back to the default display.
	if(m_Display == EGL_NO_DISPLAY)
		m_Display = eglGetDisplay(EGL_DEFAULT_DISPLAY);

	if(m_Display == EGL_NO_DISPLAY)
	{
		log_error("gfx/egl", "Failed to get EGL display");
		return -1;
	}

	EGLint Major, Minor;
	if(!eglInitialize(m_Display, &Major, &Minor))
	{
		log_error("gfx/egl", "Failed to initialize EGL");
		m_Display = EGL_NO_DISPLAY;
		return -1;
	}
	log_info("gfx/egl", "EGL version: %d.%d", Major, Minor);

	// Choose config
	const EGLint aConfigAttribs[] = {
		EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
		EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
		EGL_RED_SIZE, 8,
		EGL_GREEN_SIZE, 8,
		EGL_BLUE_SIZE, 8,
		EGL_ALPHA_SIZE, 8,
		EGL_DEPTH_SIZE, 24,
		EGL_STENCIL_SIZE, 8,
		EGL_NONE};

	EGLint NumConfigs;
	EGLConfig Config;
	if(!eglChooseConfig(m_Display, aConfigAttribs, &Config, 1, &NumConfigs) || NumConfigs == 0)
	{
		log_error("gfx/egl", "Failed to choose EGL config");
		DestroyEglResources();
		return -1;
	}

	// Create Pbuffer surface
	const EGLint aSurfaceAttribs[] = {
		EGL_WIDTH, Width,
		EGL_HEIGHT, Height,
		EGL_NONE};

	m_Surface = eglCreatePbufferSurface(m_Display, Config, aSurfaceAttribs);
	if(m_Surface == EGL_NO_SURFACE)
	{
		log_error("gfx/egl", "Failed to create EGL Pbuffer surface");
		DestroyEglResources();
		return -1;
	}

	// Create OpenGL context
	if(!eglBindAPI(EGL_OPENGL_API))
	{
		log_error("gfx/egl", "Failed to select the EGL OpenGL API: 0x%x", eglGetError());
		DestroyEglResources();
		return -1;
	}
	// 原生后端使用自动版本（0.0），切回 EGL 时明确要求支持离屏目标的 GL 3.3。
	g_Config.m_GfxGLMajor = 3;
	g_Config.m_GfxGLMinor = 3;
	g_Config.m_GfxGLPatch = 0;
	const EGLint aContextAttribs[] = {
		EGL_CONTEXT_MAJOR_VERSION, g_Config.m_GfxGLMajor,
		EGL_CONTEXT_MINOR_VERSION, g_Config.m_GfxGLMinor,
		EGL_NONE};

	m_Context = eglCreateContext(m_Display, Config, EGL_NO_CONTEXT, aContextAttribs);
	if(m_Context == EGL_NO_CONTEXT)
	{
		log_error("gfx/egl", "Failed to create EGL context (trying without version)");
		// Try without specific version
		const EGLint aFallbackAttribs[] = {EGL_NONE};
		m_Context = eglCreateContext(m_Display, Config, EGL_NO_CONTEXT, aFallbackAttribs);
		if(m_Context == EGL_NO_CONTEXT)
		{
			log_error("gfx/egl", "Failed to create EGL context");
			DestroyEglResources();
			return -1;
		}
	}

	// Make context current on the main thread for GLEW init
	if(!eglMakeCurrent(m_Display, m_Surface, m_Surface, m_Context))
	{
		log_error("gfx/egl", "Failed to make EGL context current");
		DestroyEglResources();
		return -1;
	}

	int GlewMajor = 0, GlewMinor = 0, GlewPatch = 0;
	const bool GlewInitialized = BackendInitGlew(GlewMajor, GlewMinor, GlewPatch);
	// 渲染线程接管前，先确认主线程已解除绑定。
	if(!eglMakeCurrent(m_Display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT))
	{
		log_error("gfx/egl", "Failed to release EGL context on the main thread: 0x%x", eglGetError());
		str_copy(m_aErrorString, "Unable to release the EGL context on the main thread.");
		eglReleaseThread();
		DestroyEglResources();
		return -1;
	}
	if(!GlewInitialized)
	{
		DestroyEglResources();
		return -1;
	}

	return InitProcessor(Width, Height, pStorage, GlewMajor, GlewMinor, GlewPatch);
}

#endif
int CGraphicsBackend_EGL::InitProcessor(int Width, int Height, IStorage *pStorage, int GlewMajor, int GlewMinor, int GlewPatch)
{
	m_pProcessor = PrepareProcessor([&] { return new CCommandProcessor_EGL_GL(m_BackendType, GlewMajor, GlewMinor, GlewPatch); });
	if(m_pProcessor == nullptr)
	{
		DestroyEglResources();
		log_error("gfx", "Failed to prepare graphics processor resources");
		return EGraphicsBackendErrorCodes::GRAPHICS_BACKEND_ERROR_CODE_RESOURCE_INIT_FAILED;
	}
	if(!StartProcessor(m_pProcessor))
	{
		delete m_pProcessor;
		m_pProcessor = nullptr;
		ReleaseLifecycleCommands();
		DestroyEglResources();
		log_error("gfx", "Failed to create graphics thread");
		return EGraphicsBackendErrorCodes::GRAPHICS_BACKEND_ERROR_CODE_THREAD_CREATE_FAILED;
	}

	// EGL Init (makes context current in render thread)
	CCommandBuffer &CmdBuffer = *LifecycleCommands();
	bool ContextBound = m_BackendType != BACKEND_TYPE_OPENGL;
#ifdef CONF_HEADLESS_EGL
	if(!ContextBound)
	{
		CCommandProcessorFragment_EGL::SCommand_Init CmdEGL;
		CmdEGL.m_Display = m_Display;
		CmdEGL.m_Context = m_Context;
		CmdEGL.m_Surface = m_Surface;
		CmdEGL.m_pContextBound = &ContextBound;
		CmdBuffer.AddCommandUnsafe(CmdEGL);
		RunBuffer(&CmdBuffer);
		WaitForIdle();
		CmdBuffer.Reset();
	}

#endif
	const char *pErrorStr = ContextBound ? nullptr : "Unable to bind the EGL context on the render thread.";
	int InitError = (!ContextBound || HasFatalError()) ? -1 : 0;
	// Pre-Init
	if(InitError == 0)
	{
		CCommandProcessorFragment_GLBase::SCommand_PreInit CmdPre;
		CmdPre.m_pWindow = nullptr;
		CmdPre.m_Width = Width;
		CmdPre.m_Height = Height;
		CmdPre.m_pVendorString = m_aVendorString;
		CmdPre.m_pVersionString = m_aVersionString;
		CmdPre.m_pRendererString = m_aRendererString;
		CmdPre.m_pGpuList = &m_GpuList;
		CmdPre.m_pInitError = &InitError;
		CmdPre.m_pErrStringPtr = &pErrorStr;
		CmdBuffer.AddCommandUnsafe(CmdPre);
		RunBufferSingleThreadedUnsafe(&CmdBuffer);
		CmdBuffer.Reset();
	}

	if(InitError == 0)
	{
		CCommandProcessorFragment_GLBase::SCommand_Init CmdGL;
		CmdGL.m_pWindow = nullptr;
		CmdGL.m_Width = Width;
		CmdGL.m_Height = Height;
		m_RenderTargetWrites.Resume();
		CmdGL.m_pRenderTargetWrites = &m_RenderTargetWrites;
		CmdGL.m_pTextureMemoryUsage = &m_TextureMemoryUsage;
		CmdGL.m_pBufferMemoryUsage = &m_BufferMemoryUsage;
		CmdGL.m_pStreamMemoryUsage = &m_StreamMemoryUsage;
		CmdGL.m_pStagingMemoryUsage = &m_StagingMemoryUsage;
		CmdGL.m_pDeviceMemoryBudgetBytes = &m_DeviceMemoryBudgetBytes;
		CmdGL.m_pDeviceMemoryUsageBytes = &m_DeviceMemoryUsageBytes;
		CmdGL.m_pDeviceMemoryBudgetSequence = &m_DeviceMemoryBudgetSequence;
		CmdGL.m_pDeviceMemoryBudgetAvailable = &m_DeviceMemoryBudgetAvailable;
		CmdGL.m_pGpuList = &m_GpuList;
		CmdGL.m_pReadPresentedImageDataFunc = &m_ReadPresentedImageDataFunc;
		CmdGL.m_pStorage = pStorage;
		CmdGL.m_pCapabilities = &m_Capabilities;
		CmdGL.m_pInitError = &InitError;
		CmdGL.m_RequestedMajor = g_Config.m_GfxGLMajor;
		CmdGL.m_RequestedMinor = g_Config.m_GfxGLMinor;
		CmdGL.m_RequestedPatch = g_Config.m_GfxGLPatch;
		CmdGL.m_GlewMajor = GlewMajor;
		CmdGL.m_GlewMinor = GlewMinor;
		CmdGL.m_GlewPatch = GlewPatch;
		CmdGL.m_pErrStringPtr = &pErrorStr;
		CmdGL.m_pVendorString = m_aVendorString;
		CmdGL.m_pVersionString = m_aVersionString;
		CmdGL.m_pRendererString = m_aRendererString;
		CmdGL.m_RequestedBackend = m_BackendType;

		CmdBuffer.AddCommandUnsafe(CmdGL);
		RunBuffer(&CmdBuffer);
		WaitForIdle();
		CmdBuffer.Reset();
	}

	if(InitError != 0)
	{
		if(ContextBound && InitError != -2)
		{
			// shutdown the context, as it might have been initialized
			CCommandProcessorFragment_GLBase::SCommand_Shutdown CmdShutdown;
			CmdBuffer.AddCommandUnsafe(CmdShutdown);
			RunBuffer(&CmdBuffer);
			WaitForIdle();
			CmdBuffer.Reset();
		}
#ifdef CONF_HEADLESS_EGL
		if(ContextBound && m_BackendType == BACKEND_TYPE_OPENGL)
		{
			CCommandProcessorFragment_EGL::SCommand_Shutdown CmdEGL;
			CmdBuffer.AddCommandUnsafe(CmdEGL);
			RunBuffer(&CmdBuffer);
			WaitForIdle();
			CmdBuffer.Reset();
		}
#endif
		CCommandProcessorFragment_GLBase::SCommand_PostShutdown CmdPost;
		CmdBuffer.AddCommandUnsafe(CmdPost);
		RunBufferSingleThreadedUnsafe(&CmdBuffer);
		CmdBuffer.Reset();
		if(pErrorStr != nullptr)
			str_copy(m_aErrorString, pErrorStr);
		m_ReadPresentedImageDataFunc = nullptr;
		StopProcessor();
		delete m_pProcessor;
		m_pProcessor = nullptr;
		ReleaseLifecycleCommands();
		DestroyEglResources();
		return -1;
	}

	// Viewport update
	{
		CCommandBuffer::SCommand_Update_Viewport CmdViewport;
		CmdViewport.m_X = 0;
		CmdViewport.m_Y = 0;
		CmdViewport.m_Width = Width;
		CmdViewport.m_Height = Height;
		CmdViewport.m_DrawableWidth = Width;
		CmdViewport.m_DrawableHeight = Height;
		CmdViewport.m_ByResize = true;
		CmdBuffer.AddCommandUnsafe(CmdViewport);
		RunBuffer(&CmdBuffer);
		WaitForIdle();
		CmdBuffer.Reset();
	}

	if(pErrorStr != nullptr)
	{
		str_copy(m_aErrorString, pErrorStr);
	}

	return 0;
}

int CGraphicsBackend_EGL::Init(const char *pName, int *pScreen, int *pWidth, int *pHeight, int *pRefreshRate, int *pFsaaSamples, int Flags, int *pDesktopWidth, int *pDesktopHeight, int *pCurrentWidth, int *pCurrentHeight, IStorage *pStorage)
{
	(void)pName;
	(void)pScreen;
	(void)pRefreshRate;
	(void)pFsaaSamples;
	(void)pDesktopWidth;
	(void)pDesktopHeight;

	if(*pWidth <= 0 || *pHeight <= 0)
	{
		*pWidth = 640;
		*pHeight = 480;
	}

	*pCurrentWidth = *pWidth;
	*pCurrentHeight = *pHeight;

#if defined(CONF_BACKEND_VULKAN) || defined(CONF_BACKEND_METAL)
#ifdef CONF_BACKEND_VULKAN
	m_BackendType = BACKEND_TYPE_VULKAN;
#else
	m_BackendType = BACKEND_TYPE_METAL;
#endif
	const int Result = InitProcessor(*pWidth, *pHeight, pStorage);
#ifndef CONF_HEADLESS_EGL
	return Result;
#else
	if(Result == 0)
		return 0;
	log_warn("gfx", "Native offscreen initialization failed, trying EGL");
	m_aErrorString[0] = 0;
#endif
#endif
#ifdef CONF_HEADLESS_EGL
	m_BackendType = BACKEND_TYPE_OPENGL;
	return InitOpenGL(*pWidth, *pHeight, Flags, pStorage);
#endif
}

int CGraphicsBackend_EGL::Shutdown()
{
	if(m_pProcessor != nullptr)
	{
		CCommandBuffer &CmdBuffer = *LifecycleCommands();

		CCommandProcessorFragment_GLBase::SCommand_Shutdown CmdGL;
		CmdBuffer.AddCommandUnsafe(CmdGL);
		RunBuffer(&CmdBuffer);
		WaitForIdle();
		CmdBuffer.Reset();

#ifdef CONF_HEADLESS_EGL
		if(m_BackendType == BACKEND_TYPE_OPENGL)
		{
			CCommandProcessorFragment_EGL::SCommand_Shutdown CmdEGL;
			CmdBuffer.AddCommandUnsafe(CmdEGL);
			RunBuffer(&CmdBuffer);
			WaitForIdle();
			CmdBuffer.Reset();
		}
#endif
		CCommandProcessorFragment_GLBase::SCommand_PostShutdown CmdPost;
		CmdBuffer.AddCommandUnsafe(CmdPost);
		RunBufferSingleThreadedUnsafe(&CmdBuffer);
		CmdBuffer.Reset();

		m_ReadPresentedImageDataFunc = nullptr;
		StopProcessor();
		delete m_pProcessor;
		m_pProcessor = nullptr;
	}
	ReleaseLifecycleCommands();
	DestroyEglResources();
	return 0;
}

void CGraphicsBackend_EGL::DestroyEglResources()
{
#ifdef CONF_HEADLESS_EGL
	if(m_Context != EGL_NO_CONTEXT)
	{
		eglDestroyContext(m_Display, m_Context);
		m_Context = EGL_NO_CONTEXT;
	}
	if(m_Surface != EGL_NO_SURFACE)
	{
		eglDestroySurface(m_Display, m_Surface);
		m_Surface = EGL_NO_SURFACE;
	}
	if(m_Display != EGL_NO_DISPLAY)
	{
		eglTerminate(m_Display);
		m_Display = EGL_NO_DISPLAY;
	}
#endif
}

uint64_t CGraphicsBackend_EGL::TextureMemoryUsage() const
{
	return m_TextureMemoryUsage;
}

uint64_t CGraphicsBackend_EGL::BufferMemoryUsage() const
{
	return m_BufferMemoryUsage;
}

uint64_t CGraphicsBackend_EGL::StreamedMemoryUsage() const
{
	return m_StreamMemoryUsage;
}

uint64_t CGraphicsBackend_EGL::StagingMemoryUsage() const
{
	return m_StagingMemoryUsage;
}

const TTwGraphicsGpuList &CGraphicsBackend_EGL::GetGpus() const
{
	return m_GpuList;
}

void CGraphicsBackend_EGL::GetVideoModes(CVideoMode *pModes, int MaxModes, int *pNumModes, float HiDPIScale, int MaxWindowWidth, int MaxWindowHeight, int ScreenId)
{
	(void)pModes;
	(void)MaxModes;
	(void)HiDPIScale;
	(void)MaxWindowWidth;
	(void)MaxWindowHeight;
	(void)ScreenId;
	*pNumModes = 0;
}

bool CGraphicsBackend_EGL::GetCurrentVideoMode(CVideoMode &CurMode, float HiDPIScale, int MaxWindowWidth, int MaxWindowHeight, int ScreenId)
{
	(void)HiDPIScale;
	(void)MaxWindowWidth;
	(void)MaxWindowHeight;
	(void)ScreenId;
	CurMode = CVideoMode{};
	return false;
}

bool CGraphicsBackend_EGL::GetDriverVersion(EGraphicsDriverAgeType DriverAgeType, int &Major, int &Minor, int &Patch, const char *&pName, EBackendType BackendType)
{
	(void)DriverAgeType;
	(void)Major;
	(void)Minor;
	(void)Patch;
	(void)pName;
	(void)BackendType;
	return false;
}

TGLBackendReadPresentedImageData &CGraphicsBackend_EGL::GetReadPresentedImageDataFuncUnsafe()
{
	return m_ReadPresentedImageDataFunc;
}

std::optional<int> CGraphicsBackend_EGL::ShowMessageBox(const IGraphics::CMessageBox &MessageBox)
{
	log_error("gfx/egl", "Unhandled message box: %s: %s", MessageBox.m_pTitle, MessageBox.m_pMessage);
	return std::nullopt;
}

IGraphicsBackend *CreateGraphicsBackend(TTranslateFunc &&TranslateFunc)
{
	return new CGraphicsBackend_EGL(std::move(TranslateFunc));
}

#endif // BACKEND_NO_SDL
