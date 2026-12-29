#include "backend_opengl.h"

#include <base/detect.h>
#include <base/log.h>
#include <base/system.h>

#include <utility>

#ifndef BACKEND_NO_SDL
#include <engine/client/backend_sdl.h>
#endif
#include <engine/client/backend/render_target_geometry.h>
#include <engine/client/backend/screenshot_image.h>
#include <engine/client/qm_graphics_adapters.h>
#include <engine/graphics.h>

#if defined(BACKEND_AS_OPENGL_ES) || !defined(CONF_BACKEND_OPENGL_ES)

#include <engine/client/backend/glsl_shader_compiler.h>
#include <engine/client/backend/opengl/opengl_sl.h>
#include <engine/client/backend/opengl/opengl_sl_program.h>
#include <engine/client/blocklist_driver.h>
#include <engine/gfx/image_manipulation.h>

#include <algorithm>
#include <limits>

#ifndef BACKEND_AS_OPENGL_ES
#include <GL/glew.h>
#else
#if defined(CONF_PLATFORM_IOS)
#include <OpenGLES/ES3/gl.h>
#include <OpenGLES/ES3/glext.h>
#else
#include <GLES3/gl3.h>
#endif
#define GL_TEXTURE_2D_ARRAY_EXT GL_TEXTURE_2D_ARRAY
// GLES doesn't support GL_QUADS, but the code is also never executed
#define GL_QUADS GL_TRIANGLES
#ifndef CONF_BACKEND_OPENGL_ES3
#include <GLES/gl.h>
#define glOrtho glOrthof
#else
#define BACKEND_GL_MODERN_API 1
#endif
#endif

// ------------ CCommandProcessorFragment_OpenGL
void CCommandProcessorFragment_OpenGL::SetScissor(int X, int Y, int Width, int Height)
{
	const std::array<int, 4> aRect{X, Y, Width, Height};
	if(m_LastClipEnable && m_aLastScissor == aRect)
		return;
	glScissor(X, Y, Width, Height);
	m_aLastScissor = aRect;
}

void CCommandProcessorFragment_OpenGL::SetClipRect(const CCommandBuffer::SState &State)
{
	if(m_RenderTargetActive)
	{
		const auto &Target = m_vRenderTargets[m_ActiveRenderTargetId];
		const auto Clip = render_target_geometry::MapScreenClip(State.m_ClipX, State.m_ClipY, State.m_ClipW, State.m_ClipH,
			m_CanvasWidth, m_CanvasHeight, Target.m_Width, Target.m_Height);
		SetScissor(Clip.m_X, Target.m_Height - Clip.m_Y - Clip.m_H, Clip.m_W, Clip.m_H);
	}
	else
	{
		SetScissor(m_ViewportX + State.m_ClipX, m_ViewportY + State.m_ClipY, State.m_ClipW, State.m_ClipH);
	}
}

void CCommandProcessorFragment_OpenGL::Cmd_Update_Viewport(const CCommandBuffer::SCommand_Update_Viewport *pCommand)
{
	m_ViewportX = pCommand->m_X;
	m_ViewportY = graphics_viewport::OpenGLViewportY(pCommand->m_DrawableHeight, pCommand->m_Y, pCommand->m_Height);
	if(pCommand->m_ByResize)
	{
		m_CanvasWidth = (uint32_t)pCommand->m_Width;
		m_CanvasHeight = (uint32_t)pCommand->m_Height;
		m_HasDisplayCutout = pCommand->m_Width != pCommand->m_DrawableWidth;
	}
	glViewport(m_ViewportX, m_ViewportY, pCommand->m_Width, pCommand->m_Height);
}

size_t CCommandProcessorFragment_OpenGL::GLFormatToPixelSize(int GLFormat)
{
	switch(GLFormat)
	{
	case GL_RGBA: return 4;
	case GL_RGB: return 3;
	case GL_RED: return 1;
	case GL_ALPHA: return 1;
	default: return 4;
	}
}

bool CCommandProcessorFragment_OpenGL::IsTexturedState(const CCommandBuffer::SState &State)
{
	return State.m_Texture >= 0 && State.m_Texture < (int)m_vTextures.size();
}

void CCommandProcessorFragment_OpenGL::SetState(const CCommandBuffer::SState &State, bool Use2DArrayTextures)
{
#ifndef BACKEND_GL_MODERN_API
	// blend
	switch(State.m_BlendMode)
	{
	case EBlendMode::NONE:
		glDisable(GL_BLEND);
		break;
	case EBlendMode::ALPHA:
		glEnable(GL_BLEND);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		break;
	case EBlendMode::ADDITIVE:
		glEnable(GL_BLEND);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE);
		break;
	default:
		dbg_assert_failed("Invalid blend mode: %d", (int)State.m_BlendMode);
	};
	m_LastBlendMode = State.m_BlendMode;

	// clip
	if(State.m_ClipEnable)
	{
		SetClipRect(State);
		if(!m_LastClipEnable)
			glEnable(GL_SCISSOR_TEST);
		m_LastClipEnable = true;
	}
	else if(m_LastClipEnable)
	{
		// Don't disable it always
		glDisable(GL_SCISSOR_TEST);
		m_LastClipEnable = false;
	}

	glDisable(GL_TEXTURE_2D);
	if(!m_HasShaders)
	{
		if(m_Has3DTextures)
			glDisable(GL_TEXTURE_3D);
		if(m_Has2DArrayTextures)
		{
			glDisable(m_2DArrayTarget);
		}
	}

	if(m_HasShaders && IsNewApi())
	{
		glBindSampler(0, 0);
	}

	// texture
	if(IsTexturedState(State))
	{
		if(!Use2DArrayTextures)
		{
			glEnable(GL_TEXTURE_2D);
			glBindTexture(GL_TEXTURE_2D, m_vTextures[State.m_Texture].m_Tex);

			if(m_vTextures[State.m_Texture].m_LastWrapMode != State.m_WrapMode)
			{
				switch(State.m_WrapMode)
				{
				case EWrapMode::REPEAT:
					glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
					glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
					break;
				case EWrapMode::CLAMP:
					glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
					glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
					break;
				default:
					dbg_assert_failed("Invalid wrap mode: %d", (int)State.m_WrapMode);
				};
				m_vTextures[State.m_Texture].m_LastWrapMode = State.m_WrapMode;
			}
		}
		else if(m_Has2DArrayTextures)
		{
			if(!m_HasShaders)
				glEnable(m_2DArrayTarget);
			glBindTexture(m_2DArrayTarget, m_vTextures[State.m_Texture].m_Tex2DArray);
		}
		else if(m_Has3DTextures)
		{
			if(!m_HasShaders)
				glEnable(GL_TEXTURE_3D);
			glBindTexture(GL_TEXTURE_3D, m_vTextures[State.m_Texture].m_Tex2DArray);
		}
		else
		{
			dbg_assert_failed("Should have either 2D, 3D or no texture array support");
		}
	}

	// screen mapping
	glMatrixMode(GL_PROJECTION);
	glLoadIdentity();
	glOrtho(State.m_ScreenTL.x, State.m_ScreenBR.x, State.m_ScreenBR.y, State.m_ScreenTL.y, -10.0f, 10.f);
#endif
}

static bool ParseVersionString(EBackendType BackendType, const char *pStr, int &VersionMajor, int &VersionMinor, int &VersionPatch)
{
	// If the backend is GLES, the version string starts with `OpenGL ES ` or `OpenGL ES-CM ` for older contexts, rest is the same.
	if(BackendType == BACKEND_TYPE_OPENGL_ES)
	{
		const char *pSkippedPrefix = str_startswith(pStr, "OpenGL ES ");
		if(pSkippedPrefix == nullptr)
			pSkippedPrefix = str_startswith(pStr, "OpenGL ES-CM ");
		if(pSkippedPrefix != nullptr)
		{
			pStr = pSkippedPrefix;
		}
	}

	char aCurNumberStr[10];
	size_t CurNumberStrLen = 0;
	size_t TotalNumbersPassed = 0;
	int aNumbers[3] = {0};
	bool LastWasNumber = false;
	bool Error = false;
	while(true)
	{
		if(str_isnum(*pStr))
		{
			if(CurNumberStrLen >= std::size(aCurNumberStr) - 1)
			{
				Error = true;
				break;
			}
			aCurNumberStr[CurNumberStrLen++] = *pStr;
			LastWasNumber = true;
		}
		else if(LastWasNumber && (*pStr == '.' || *pStr == ' ' || *pStr == '\0'))
		{
			aCurNumberStr[CurNumberStrLen] = '\0';
			aNumbers[TotalNumbersPassed] = str_toint(aCurNumberStr);
			CurNumberStrLen = 0;
			TotalNumbersPassed++;
			LastWasNumber = false;
			if(TotalNumbersPassed == std::size(aNumbers) || *pStr != '.')
			{
				break;
			}
		}
		else
		{
			break;
		}
		++pStr;
	}

	if(Error || TotalNumbersPassed == 0)
	{
		// Use the newest supported OpenGL version if the version string could not be parsed.
		// We assume that the format was changed in a future driver that supports all OpenGL
		// capabilities that we use.
		VersionMajor = 3;
		VersionMinor = BackendType == BACKEND_TYPE_OPENGL_ES ? 0 : 3;
		VersionPatch = 0;
		return false;
	}
	else
	{
		VersionMajor = aNumbers[0];
		VersionMinor = aNumbers[1];
		VersionPatch = aNumbers[2];
		return true;
	}
}

#ifndef BACKEND_AS_OPENGL_ES
static LEVEL GetLogSeverity(GLenum Severity)
{
	switch(Severity)
	{
	case GL_DEBUG_SEVERITY_HIGH: return LEVEL_ERROR;
	case GL_DEBUG_SEVERITY_MEDIUM: return LEVEL_WARN;
	case GL_DEBUG_SEVERITY_LOW: return LEVEL_INFO;
	case GL_DEBUG_SEVERITY_NOTIFICATION: return LEVEL_DEBUG;
	default: dbg_assert_failed("Severity invalid: %d", (int)Severity);
	}
}

static const char *GetErrorName(GLenum Type)
{
	switch(Type)
	{
	case GL_DEBUG_TYPE_ERROR: return "ERROR";
	case GL_DEBUG_TYPE_DEPRECATED_BEHAVIOR: return "DEPRECATED BEHAVIOR";
	case GL_DEBUG_TYPE_UNDEFINED_BEHAVIOR: return "UNDEFINED BEHAVIOR";
	case GL_DEBUG_TYPE_PORTABILITY: return "PORTABILITY";
	case GL_DEBUG_TYPE_PERFORMANCE: return "PERFORMANCE";
	case GL_DEBUG_TYPE_OTHER: return "OTHER";
	case GL_DEBUG_TYPE_MARKER: return "MARKER";
	case GL_DEBUG_TYPE_PUSH_GROUP: return "PUSH_GROUP";
	case GL_DEBUG_TYPE_POP_GROUP: return "POP_GROUP";
	default: return "UNKNOWN";
	}
}

static const char *GetSeverityString(GLenum Severity)
{
	switch(Severity)
	{
	// All OpenGL Errors, shader compilation/linking errors, or highly-dangerous undefined behavior
	case GL_DEBUG_SEVERITY_HIGH: return "high";
	// Major performance warnings, shader compilation/linking warnings, or the use of deprecated functionality
	case GL_DEBUG_SEVERITY_MEDIUM: return "medium";
	// Redundant state change performance warning, or unimportant undefined behavior
	case GL_DEBUG_SEVERITY_LOW: return "low";
	// Anything that isn't an error or performance issue.
	case GL_DEBUG_SEVERITY_NOTIFICATION: return "notification";
	default: dbg_assert_failed("Severity invalid: %d", (int)Severity);
	}
}

static void GLAPIENTRY
GfxOpenGLMessageCallback(GLenum Source,
	GLenum Type,
	GLuint Id,
	GLenum Severity,
	GLsizei Length,
	const GLchar *pMsg,
	const void *pUserParam)
{
	log_log(GetLogSeverity(Severity), "gfx/opengl", "[%s] (importance: %s) %s", GetErrorName(Type), GetSeverityString(Severity), pMsg);
}
#endif

CCommandProcessorFragment_OpenGL::CPixelPackScope::CPixelPackScope(const CCommandProcessorFragment_OpenGL &Backend, EPixelSource Source, bool MultipleRows)
{
	if(Backend.m_PixelPackBuffers)
	{
		glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &m_OriginalBuffer);
		m_BoundBuffer = m_OriginalBuffer;
	}
	if(MultipleRows)
	{
		glGetIntegerv(GL_PACK_ALIGNMENT, &m_Alignment);
		if(m_Alignment != 1)
			glPixelStorei(GL_PACK_ALIGNMENT, 1);
	}
#if !defined(BACKEND_AS_OPENGL_ES) || defined(CONF_BACKEND_OPENGL_ES3)
	if(!Backend.m_IsOpenGLES || Backend.m_PixelPackBuffers)
	{
		glGetIntegerv(GL_PACK_SKIP_ROWS, &m_SkipRows);
		glGetIntegerv(GL_PACK_SKIP_PIXELS, &m_SkipPixels);
		if(MultipleRows)
			glGetIntegerv(GL_PACK_ROW_LENGTH, &m_RowLength);
		if(m_SkipRows)
			glPixelStorei(GL_PACK_SKIP_ROWS, 0);
		if(m_SkipPixels)
			glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
		if(m_RowLength)
			glPixelStorei(GL_PACK_ROW_LENGTH, 0);
	}
#endif
#ifndef BACKEND_AS_OPENGL_ES
	if(Source != EPixelSource::ATTACHMENT)
	{
		GLint Current;
		glGetIntegerv(GL_READ_BUFFER, &Current);
		const GLint Desired = Source == EPixelSource::PRESENTED ? GL_FRONT : GL_BACK;
		// 平台自管帧缓冲使用颜色附件，不能切换成窗口前后缓冲。
		if((Current == GL_FRONT || Current == GL_BACK) && Current != Desired)
		{
			m_ReadBuffer = Current;
			glReadBuffer(Desired);
		}
	}
#else
	(void)Source;
#endif
}

void CCommandProcessorFragment_OpenGL::CPixelPackScope::Bind(TWGLuint Buffer)
{
	if(m_BoundBuffer != Buffer)
	{
		glBindBuffer(GL_PIXEL_PACK_BUFFER, Buffer);
		m_BoundBuffer = Buffer;
	}
}

CCommandProcessorFragment_OpenGL::CPixelPackScope::~CPixelPackScope()
{
	Bind(m_OriginalBuffer);
	if(m_Alignment && m_Alignment != 1)
		glPixelStorei(GL_PACK_ALIGNMENT, m_Alignment);
#if !defined(BACKEND_AS_OPENGL_ES) || defined(CONF_BACKEND_OPENGL_ES3)
	if(m_RowLength)
		glPixelStorei(GL_PACK_ROW_LENGTH, m_RowLength);
	if(m_SkipPixels)
		glPixelStorei(GL_PACK_SKIP_PIXELS, m_SkipPixels);
	if(m_SkipRows)
		glPixelStorei(GL_PACK_SKIP_ROWS, m_SkipRows);
#endif
#ifndef BACKEND_AS_OPENGL_ES
	if(m_ReadBuffer)
		glReadBuffer(m_ReadBuffer);
#endif
}

bool CCommandProcessorFragment_OpenGL::GetPresentedImageData(uint32_t &Width, uint32_t &Height, CImageInfo::EImageFormat &Format, std::vector<uint8_t> &vDstData)
{
	if(!m_PixelWindowActive)
		return false;
	const bool Buffered = m_WindowReadbackSize.x > 0;
	Width = Buffered ? static_cast<uint32_t>(m_WindowReadbackSize.x) : m_CanvasWidth;
	Height = Buffered ? static_cast<uint32_t>(m_WindowReadbackSize.y) : m_CanvasHeight;
	Format = CImageInfo::FORMAT_RGBA;
	readback_image::SRgbaLayout Layout;
	if(!readback_image::GetRgbaLayout(Width, Height, static_cast<uint64_t>(Width) * 4, std::numeric_limits<uint64_t>::max(), Layout))
		return false;
	const size_t Scratch = Buffered ? 0 : Layout.m_RowBytes;
	if(Scratch > static_cast<size_t>(std::numeric_limits<ptrdiff_t>::max()) - Layout.m_DataBytes)
		return false;
	try
	{
		vDstData.resize(Layout.m_DataBytes + Scratch);
	}
	catch(...)
	{
		return false;
	}
	if(Buffered)
		return CopyReadbackPbo(m_WindowPbo, vDstData.data(), Layout);

	// 无法使用映射缓冲的旧驱动保留直接读取窗口的路径。
	CPixelPackScope Pack(*this, EPixelSource::PRESENTED, true);
	Pack.Bind(0);
	glReadPixels(m_ViewportX, m_ViewportY, Width, Height, GL_RGBA, GL_UNSIGNED_BYTE, vDstData.data());
	uint8_t *pTempRow = vDstData.data() + Layout.m_DataBytes;
	for(uint32_t Y = 0; Y < Height / 2; ++Y)
	{
		uint8_t *pTop = vDstData.data() + Y * Layout.m_RowBytes;
		uint8_t *pBottom = vDstData.data() + (Height - 1 - Y) * Layout.m_RowBytes;
		mem_copy(pTempRow, pTop, Layout.m_RowBytes);
		mem_copy(pTop, pBottom, Layout.m_RowBytes);
		mem_copy(pBottom, pTempRow, Layout.m_RowBytes);
	}
	vDstData.resize(Layout.m_DataBytes);
	return true;
}

bool CCommandProcessorFragment_OpenGL::FailOpenGLInit(const SCommand_Init *pCommand, const char *pMessage)
{
	*pCommand->m_pInitError = -1;
	*pCommand->m_pErrStringPtr = pMessage;
	log_error("gfx/opengl", "%s", pMessage);
	return false;
}

bool CCommandProcessorFragment_OpenGL::InitOpenGL(const SCommand_Init *pCommand)
{
	m_pBackendCapabilities = pCommand->m_pCapabilities;
	m_pBackendCapabilities->m_ProceduralRing.store(false, std::memory_order_release);
	m_pBackendCapabilities->m_ProceduralEntityBatch.store(false, std::memory_order_release);
	m_pBackendCapabilities->m_Render3D.store(false, std::memory_order_release);
	m_pBackendCapabilities->m_RenderTargetDepth = false;
	m_IsOpenGLES = pCommand->m_RequestedBackend == BACKEND_TYPE_OPENGL_ES;
	m_PixelWindowActive = true;
	m_pReadbackMemoryUsage = pCommand->m_pStagingMemoryUsage;
#ifndef BACKEND_AS_OPENGL_ES
	m_PixelPackBuffers = (GLEW_VERSION_2_1 || GLEW_ARB_pixel_buffer_object) && glBindBuffer != nullptr;
	m_PboMapSupported = m_PixelPackBuffers && (GLEW_VERSION_3_0 || GLEW_ARB_map_buffer_range) &&
			    glGenBuffers && glBufferData && glDeleteBuffers && glGetBufferParameteriv && glMapBufferRange && glUnmapBuffer;
	m_AsyncPixelSamples = m_PboMapSupported && (GLEW_VERSION_3_2 || GLEW_ARB_sync) && glFenceSync && glClientWaitSync && glDeleteSync;
#endif

	const char *pVendorString = (const char *)glGetString(GL_VENDOR);
	const char *pVersionString = (const char *)glGetString(GL_VERSION);
	const char *pRendererString = (const char *)glGetString(GL_RENDERER);
	if(pVendorString == nullptr || pVersionString == nullptr || pRendererString == nullptr)
		return FailOpenGLInit(pCommand, "Could not query the current OpenGL context.");

	log_info("gfx/opengl", "Vendor string: %s", pVendorString);
	log_info("gfx/opengl", "Version string: %s", pVersionString);
	str_copy(pCommand->m_pVendorString, pVendorString, gs_GpuInfoStringSize);
	str_copy(pCommand->m_pVersionString, pVersionString, gs_GpuInfoStringSize);
	str_copy(pCommand->m_pRendererString, pRendererString, gs_GpuInfoStringSize);
	QmPopulateOpenGLGpuList(*pCommand->m_pGpuList, pRendererString, QmReadSystemGraphicsAdapters);
	log_info("gfx/opengl", "GPU selection is system-managed; detected hardware adapters: %zu; renderer: %s", pCommand->m_pGpuList->m_vGpus.size(), pRendererString);

	// 解析版本字符串；能力检查可能降低 m_Context*，所以把真实探测值单独保存。
	const bool ParsedContextVersion = ParseVersionString(pCommand->m_RequestedBackend, pVersionString, pCommand->m_pCapabilities->m_ContextMajor, pCommand->m_pCapabilities->m_ContextMinor, pCommand->m_pCapabilities->m_ContextPatch);
	if(ParsedContextVersion)
	{
		pCommand->m_pCapabilities->m_DetectedContextMajor = pCommand->m_pCapabilities->m_ContextMajor;
		pCommand->m_pCapabilities->m_DetectedContextMinor = pCommand->m_pCapabilities->m_ContextMinor;
		pCommand->m_pCapabilities->m_DetectedContextPatch = pCommand->m_pCapabilities->m_ContextPatch;
	}
	else
	{
		pCommand->m_pCapabilities->m_DetectedContextMajor = 0;
		pCommand->m_pCapabilities->m_DetectedContextMinor = 0;
		pCommand->m_pCapabilities->m_DetectedContextPatch = 0;
	}
#if defined(BACKEND_AS_OPENGL_ES) && defined(CONF_BACKEND_OPENGL_ES3)
	m_PixelPackBuffers = m_PboMapSupported = m_AsyncPixelSamples = pCommand->m_pCapabilities->m_DetectedContextMajor >= 3;
#endif

	*pCommand->m_pInitError = 0;
	pCommand->m_pCapabilities->m_MediaIslandSdf = false;
	pCommand->m_pCapabilities->m_RenderTargetGaussianBlur = false;
	pCommand->m_pCapabilities->m_BackbufferCapture = false;

	int BlocklistMajor = -1, BlocklistMinor = -1, BlocklistPatch = -1;
	bool RequiresWarning = false;
	const char *pErrString = ParseBlocklistDriverVersions(pVendorString, pVersionString, BlocklistMajor, BlocklistMinor, BlocklistPatch, RequiresWarning);
	// if the driver is buggy, and the requested GL version is the default, fallback
	if(pErrString != NULL && pCommand->m_RequestedMajor == 3 && pCommand->m_RequestedMinor == 0 && pCommand->m_RequestedPatch == 0)
	{
		// if not already in the error state, set the GL version
		if(g_Config.m_GfxDriverIsBlocked == 0)
		{
			// fallback to known good GL version
			pCommand->m_pCapabilities->m_ContextMajor = BlocklistMajor;
			pCommand->m_pCapabilities->m_ContextMinor = BlocklistMinor;
			pCommand->m_pCapabilities->m_ContextPatch = BlocklistPatch;

			// set backend error string
			if(RequiresWarning)
				*pCommand->m_pErrStringPtr = pErrString;
			*pCommand->m_pInitError = -2;

			g_Config.m_GfxDriverIsBlocked = 1;
		}
	}
	// if the driver was in a blocked error state, but is not anymore, reset all config variables
	else if(pErrString == NULL && g_Config.m_GfxDriverIsBlocked == 1)
	{
		pCommand->m_pCapabilities->m_ContextMajor = 3;
		pCommand->m_pCapabilities->m_ContextMinor = 0;
		pCommand->m_pCapabilities->m_ContextPatch = 0;

		// tell the caller to reinitialize the context
		*pCommand->m_pInitError = -2;

		g_Config.m_GfxDriverIsBlocked = 0;
	}

	// gfx_gl_major=0 means automatic detection. Use the actual context version
	// for capability selection instead of treating the sentinel as GL 0.0.
	int MajorV = pCommand->m_pCapabilities->m_ContextMajor;

	if(pCommand->m_RequestedBackend == BACKEND_TYPE_OPENGL)
	{
#ifndef BACKEND_AS_OPENGL_ES
		int MinorV = pCommand->m_pCapabilities->m_ContextMinor;
		if(*pCommand->m_pInitError == 0)
		{
			if(MajorV < pCommand->m_RequestedMajor)
			{
				*pCommand->m_pInitError = -2;
			}
			else if(MajorV == pCommand->m_RequestedMajor)
			{
				if(MinorV < pCommand->m_RequestedMinor)
				{
					*pCommand->m_pInitError = -2;
				}
				else if(MinorV == pCommand->m_RequestedMinor)
				{
					int PatchV = pCommand->m_pCapabilities->m_ContextPatch;
					if(PatchV < pCommand->m_RequestedPatch)
					{
						*pCommand->m_pInitError = -2;
					}
				}
			}
		}

		if(*pCommand->m_pInitError == 0)
		{
			if(pCommand->m_RequestedMajor > 0)
			{
				MajorV = pCommand->m_RequestedMajor;
				MinorV = pCommand->m_RequestedMinor;
			}

			pCommand->m_pCapabilities->m_2DArrayTexturesAsExtension = false;
			pCommand->m_pCapabilities->m_NPOTTextures = true;
			pCommand->m_pCapabilities->m_TrianglesAsQuads = false;

			if(MajorV >= 4 || (MajorV == 3 && MinorV == 3))
			{
				pCommand->m_pCapabilities->m_TileBuffering = true;
				pCommand->m_pCapabilities->m_QuadBuffering = true;
				pCommand->m_pCapabilities->m_TextBuffering = true;
				pCommand->m_pCapabilities->m_QuadContainerBuffering = true;
				pCommand->m_pCapabilities->m_ShaderSupport = true;
				pCommand->m_pCapabilities->m_RenderTargets = true;

				pCommand->m_pCapabilities->m_MipMapping = true;
				pCommand->m_pCapabilities->m_3DTextures = true;
				pCommand->m_pCapabilities->m_2DArrayTextures = true;

				pCommand->m_pCapabilities->m_TrianglesAsQuads = true;
			}
			else if(MajorV == 3)
			{
				pCommand->m_pCapabilities->m_MipMapping = true;
				// check for context native 2D array texture size
				pCommand->m_pCapabilities->m_3DTextures = false;
				pCommand->m_pCapabilities->m_2DArrayTextures = false;
				pCommand->m_pCapabilities->m_ShaderSupport = true;
				pCommand->m_pCapabilities->m_RenderTargets = true;

				int TextureLayers = 0;
				glGetIntegerv(GL_MAX_ARRAY_TEXTURE_LAYERS, &TextureLayers);
				if(TextureLayers >= 256)
				{
					pCommand->m_pCapabilities->m_2DArrayTextures = true;
				}

				int Texture3DSize = 0;
				glGetIntegerv(GL_MAX_3D_TEXTURE_SIZE, &Texture3DSize);
				if(Texture3DSize >= 256)
				{
					pCommand->m_pCapabilities->m_3DTextures = true;
				}

				if(!pCommand->m_pCapabilities->m_3DTextures && !pCommand->m_pCapabilities->m_2DArrayTextures)
				{
					*pCommand->m_pInitError = -2;
					pCommand->m_pCapabilities->m_ContextMajor = 1;
					pCommand->m_pCapabilities->m_ContextMinor = 5;
					pCommand->m_pCapabilities->m_ContextPatch = 0;
				}

				pCommand->m_pCapabilities->m_TileBuffering = pCommand->m_pCapabilities->m_2DArrayTextures;
				pCommand->m_pCapabilities->m_QuadBuffering = false;
				pCommand->m_pCapabilities->m_TextBuffering = false;
				pCommand->m_pCapabilities->m_QuadContainerBuffering = false;
			}
			else if(MajorV == 2)
			{
				pCommand->m_pCapabilities->m_MipMapping = true;
				// check for context extension: 2D array texture and its max size
				pCommand->m_pCapabilities->m_3DTextures = false;
				pCommand->m_pCapabilities->m_2DArrayTextures = false;

				pCommand->m_pCapabilities->m_ShaderSupport = false;
				pCommand->m_pCapabilities->m_RenderTargets = true;

				int Texture3DSize = 0;
				glGetIntegerv(GL_MAX_3D_TEXTURE_SIZE, &Texture3DSize);
				if(Texture3DSize >= 256)
				{
					pCommand->m_pCapabilities->m_3DTextures = true;
				}

				pCommand->m_pCapabilities->m_TileBuffering = false;
				pCommand->m_pCapabilities->m_QuadBuffering = false;
				pCommand->m_pCapabilities->m_TextBuffering = false;
				pCommand->m_pCapabilities->m_QuadContainerBuffering = false;

				pCommand->m_pCapabilities->m_NPOTTextures = GLEW_ARB_texture_non_power_of_two || pCommand->m_GlewMajor > 2;

				if(!pCommand->m_pCapabilities->m_NPOTTextures || (!pCommand->m_pCapabilities->m_3DTextures && !pCommand->m_pCapabilities->m_2DArrayTextures))
				{
					*pCommand->m_pInitError = -2;
					pCommand->m_pCapabilities->m_ContextMajor = 1;
					pCommand->m_pCapabilities->m_ContextMinor = 5;
					pCommand->m_pCapabilities->m_ContextPatch = 0;
				}
			}
			else if(MajorV < 2)
			{
				pCommand->m_pCapabilities->m_TileBuffering = false;
				pCommand->m_pCapabilities->m_QuadBuffering = false;
				pCommand->m_pCapabilities->m_TextBuffering = false;
				pCommand->m_pCapabilities->m_QuadContainerBuffering = false;
				pCommand->m_pCapabilities->m_ShaderSupport = false;
				pCommand->m_pCapabilities->m_RenderTargets = false;

				pCommand->m_pCapabilities->m_MipMapping = false;
				pCommand->m_pCapabilities->m_3DTextures = false;
				pCommand->m_pCapabilities->m_2DArrayTextures = false;
				pCommand->m_pCapabilities->m_NPOTTextures = false;
			}
		}
#endif
	}
	else if(pCommand->m_RequestedBackend == BACKEND_TYPE_OPENGL_ES)
	{
		if(MajorV < 3)
		{
			pCommand->m_pCapabilities->m_TileBuffering = false;
			pCommand->m_pCapabilities->m_QuadBuffering = false;
			pCommand->m_pCapabilities->m_TextBuffering = false;
			pCommand->m_pCapabilities->m_QuadContainerBuffering = false;
			pCommand->m_pCapabilities->m_ShaderSupport = false;
			pCommand->m_pCapabilities->m_RenderTargets = false;

			pCommand->m_pCapabilities->m_MipMapping = false;
			pCommand->m_pCapabilities->m_3DTextures = false;
			pCommand->m_pCapabilities->m_2DArrayTextures = false;
			pCommand->m_pCapabilities->m_NPOTTextures = false;

			pCommand->m_pCapabilities->m_TrianglesAsQuads = false;
		}
		else
		{
			pCommand->m_pCapabilities->m_TileBuffering = true;
			pCommand->m_pCapabilities->m_QuadBuffering = true;
			pCommand->m_pCapabilities->m_TextBuffering = true;
			pCommand->m_pCapabilities->m_QuadContainerBuffering = true;
			pCommand->m_pCapabilities->m_ShaderSupport = true;
			pCommand->m_pCapabilities->m_RenderTargets = true;

			pCommand->m_pCapabilities->m_MipMapping = true;
			pCommand->m_pCapabilities->m_3DTextures = true;
			pCommand->m_pCapabilities->m_2DArrayTextures = true;
			pCommand->m_pCapabilities->m_NPOTTextures = true;

			pCommand->m_pCapabilities->m_TrianglesAsQuads = true;
		}
	}

#ifndef BACKEND_AS_OPENGL_ES
	// 兼容上下文可以渲染普通帧而不提供离屏 FBO 入口。
	if(pCommand->m_pCapabilities->m_RenderTargets)
	{
		pCommand->m_pCapabilities->m_RenderTargets = glGenFramebuffers != nullptr && glBindFramebuffer != nullptr &&
							     glFramebufferTexture2D != nullptr && glCheckFramebufferStatus != nullptr && glDeleteFramebuffers != nullptr;
	}
#endif
	pCommand->m_pCapabilities->m_RenderTargetMSAA = pCommand->m_pCapabilities->m_RenderTargets && IsNewApi();
	pCommand->m_pCapabilities->m_RenderTargetDepth = pCommand->m_pCapabilities->m_RenderTargets && IsNewApi();
	// 离屏多采样的上限来自设备（GL_MAX_SAMPLES），与窗口 FSAA 配置无关：
	// 视频导出要在窗口不开 AA 的机器上按 qm_video_fsaa 请求离屏 MSAA。
	if(pCommand->m_pCapabilities->m_RenderTargetMSAA)
	{
		GLint MaxRenderTargetSamples = 0;
		glGetIntegerv(GL_MAX_SAMPLES, &MaxRenderTargetSamples);
		pCommand->m_pCapabilities->m_RenderTargetMaxSamples = std::clamp(MaxRenderTargetSamples, 1, 64);
	}
	// GL 的读回命令（PBO 路径与无 PBO 的同步回退）写完像素后都会点亮完成信号，
	// 视频离屏导出可以此做阻塞结算，让主线程与渲染线程按帧重叠。
	pCommand->m_pCapabilities->m_ReadbackCompletionSignal = pCommand->m_pCapabilities->m_RenderTargets;
#if !defined(CONF_PLATFORM_EMSCRIPTEN)
	// 两段在同一个上下文顺序执行，仅帧尾的交换命令触发呈现。
	pCommand->m_pCapabilities->m_SplitFrame = true;
#endif
	pCommand->m_pCapabilities->m_pRenderTargetSupportReason = pCommand->m_pCapabilities->m_RenderTargets ? "supported" : "opengl_context_without_render_target_support";

	if(*pCommand->m_pInitError != -2)
	{
		glGetIntegerv(GL_MAX_TEXTURE_SIZE, &m_MaxTexSize);
		if(m_MaxTexSize <= 0)
			return FailOpenGLInit(pCommand, "Could not query the OpenGL texture size limit.");
		// 字形和纹理上传允许单字节对齐。
		glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

		// set some default settings
		glEnable(GL_BLEND);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		glDisable(GL_CULL_FACE);
		glDisable(GL_DEPTH_TEST);

#ifndef BACKEND_GL_MODERN_API
		if(!IsNewApi())
		{
			glAlphaFunc(GL_GREATER, 0);
			glEnable(GL_ALPHA_TEST);
		}
#endif

		glDepthMask(0);

#ifndef BACKEND_AS_OPENGL_ES
		if(g_Config.m_DbgGfx != DEBUG_GFX_MODE_NONE)
		{
			if(GLEW_KHR_debug || GLEW_ARB_debug_output)
			{
				// During init, enable debug output
				if(GLEW_KHR_debug)
				{
					glEnable(GL_DEBUG_OUTPUT);
					glDebugMessageCallback((GLDEBUGPROC)GfxOpenGLMessageCallback, 0);
				}
				else if(GLEW_ARB_debug_output)
				{
					glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS_ARB);
					glDebugMessageCallbackARB((GLDEBUGPROC)GfxOpenGLMessageCallback, 0);
				}
				log_info("gfx/opengl", "Enabled OpenGL debug mode");
			}
			else
			{
				log_warn("gfx/opengl", "Requested OpenGL debug mode, but the driver does not support the required extension");
			}
		}
#endif

		*pCommand->m_pReadPresentedImageDataFunc = [this](uint32_t &Width, uint32_t &Height, CImageInfo::EImageFormat &Format, std::vector<uint8_t> &vDstData) {
			return GetPresentedImageData(Width, Height, Format, vDstData);
		};
		return true;
	}
	else
	{
		return false;
	}
}

bool CCommandProcessorFragment_OpenGL::Cmd_Init(const SCommand_Init *pCommand)
{
	if(!InitOpenGL(pCommand))
		return false;

	m_pTextureMemoryUsage = pCommand->m_pTextureMemoryUsage;
	m_pTextureMemoryUsage->store(0, std::memory_order_relaxed);
	m_OpenGLTextureLodBIAS = 0;

	m_Has2DArrayTextures = pCommand->m_pCapabilities->m_2DArrayTextures;
	if(pCommand->m_pCapabilities->m_2DArrayTexturesAsExtension)
	{
		m_Has2DArrayTexturesAsExtension = true;
		m_2DArrayTarget = GL_TEXTURE_2D_ARRAY_EXT;
	}
	else
	{
		m_Has2DArrayTexturesAsExtension = false;
		m_2DArrayTarget = GL_TEXTURE_2D_ARRAY;
	}

	m_Has3DTextures = pCommand->m_pCapabilities->m_3DTextures;
	m_HasMipMaps = pCommand->m_pCapabilities->m_MipMapping;
	m_HasNPOTTextures = pCommand->m_pCapabilities->m_NPOTTextures;

	m_LastBlendMode = EBlendMode::ALPHA;
	m_LastClipEnable = false;

	return true;
}

void CCommandProcessorFragment_OpenGL::UpdateBoundTexture(int Slot, int X, int Y, int Width, int Height, int GLFormat, const uint8_t *pPixels)
{
	CGraphicsUploadData<uint8_t> pResized;

	if(!m_HasNPOTTextures)
	{
		float ResizeW = m_vTextures[Slot].m_ResizeWidth;
		float ResizeH = m_vTextures[Slot].m_ResizeHeight;
		if(ResizeW > 0 && ResizeH > 0)
		{
			int ResizedW = (int)(Width * ResizeW);
			int ResizedH = (int)(Height * ResizeH);

			pResized.reset(ResizeImage(pPixels, Width, Height, ResizedW, ResizedH, GLFormatToPixelSize(GLFormat)));
			if(pResized == nullptr)
				return;

			pPixels = pResized.get();
			Width = ResizedW;
			Height = ResizedH;
		}
	}

	if(m_vTextures[Slot].m_RescaleCount > 0)
	{
		int OldWidth = Width;
		int OldHeight = Height;
		for(int i = 0; i < m_vTextures[Slot].m_RescaleCount; ++i)
		{
			Width >>= 1;
			Height >>= 1;

			X /= 2;
			Y /= 2;
		}

		pResized.reset(ResizeImage(pPixels, OldWidth, OldHeight, Width, Height, GLFormatToPixelSize(GLFormat)));
		if(pResized == nullptr)
			return;
		pPixels = pResized.get();
	}

	glTexSubImage2D(GL_TEXTURE_2D, 0, X, Y, Width, Height, GLFormat, GL_UNSIGNED_BYTE, pPixels);
}

void CCommandProcessorFragment_OpenGL::DestroyTexture(int Slot)
{
	// glDeleteTextures 会解除所有单元上的绑定，新对象可能立即复用同一编号。
	const CTexture &Texture = m_vTextures[Slot];
	if(Texture.m_Tex != 0 || Texture.m_Tex2DArray != 0)
	{
		for(auto &Bound : m_aSampledTextures)
		{
			if(Bound.m_Texture == Texture.m_Tex || Bound.m_Texture == Texture.m_Tex2DArray)
				Bound = {};
		}
	}
	// 能力探测异常时还未绑定计数器；无纹理的部分初始化也允许关闭。
	if(m_pTextureMemoryUsage != nullptr)
		m_pTextureMemoryUsage->store(m_pTextureMemoryUsage->load(std::memory_order_relaxed) - m_vTextures[Slot].m_MemSize, std::memory_order_relaxed);
	m_vTextures[Slot].m_MemSize = 0;

	if(m_vTextures[Slot].m_Tex != 0)
	{
		glDeleteTextures(1, &m_vTextures[Slot].m_Tex);
	}

	if(m_vTextures[Slot].m_Tex2DArray != 0)
	{
		glDeleteTextures(1, &m_vTextures[Slot].m_Tex2DArray);
	}

	if(IsNewApi())
	{
		if(m_vTextures[Slot].m_Sampler != 0)
		{
			glDeleteSamplers(1, &m_vTextures[Slot].m_Sampler);
		}
		if(m_vTextures[Slot].m_Sampler2DArray != 0)
		{
			glDeleteSamplers(1, &m_vTextures[Slot].m_Sampler2DArray);
		}
	}

	m_vTextures[Slot].m_Tex = 0;
	m_vTextures[Slot].m_Sampler = 0;
	m_vTextures[Slot].m_Tex2DArray = 0;
	m_vTextures[Slot].m_Sampler2DArray = 0;
	m_vTextures[Slot].m_LastWrapMode = EWrapMode::REPEAT;
}

void CCommandProcessorFragment_OpenGL::Cmd_Texture_Destroy(const CCommandBuffer::SCommand_Texture_Destroy *pCommand)
{
	DestroyTexture(pCommand->m_Slot);
}

void CCommandProcessorFragment_OpenGL::TextureCreate(int Slot, int Width, int Height, int GLFormat, int GLStoreFormat, int Flags, CGraphicsUploadData<uint8_t> pTexData)
{
#ifndef BACKEND_GL_MODERN_API

	while(Slot >= (int)m_vTextures.size())
		m_vTextures.resize(m_vTextures.size() * 2);

	m_vTextures[Slot].m_ResizeWidth = -1.f;
	m_vTextures[Slot].m_ResizeHeight = -1.f;

	if(!m_HasNPOTTextures)
	{
		int PowerOfTwoWidth = HighestBit(Width);
		int PowerOfTwoHeight = HighestBit(Height);
		if(Width != PowerOfTwoWidth || Height != PowerOfTwoHeight)
		{
			pTexData.reset(ResizeImage(pTexData.get(), Width, Height, PowerOfTwoWidth, PowerOfTwoHeight, GLFormatToPixelSize(GLFormat)));
			if(pTexData == nullptr)
				return;

			m_vTextures[Slot].m_ResizeWidth = (float)PowerOfTwoWidth / (float)Width;
			m_vTextures[Slot].m_ResizeHeight = (float)PowerOfTwoHeight / (float)Height;

			Width = PowerOfTwoWidth;
			Height = PowerOfTwoHeight;
		}
	}

	int RescaleCount = 0;
	if(GLFormat == GL_RGBA)
	{
		int OldWidth = Width;
		int OldHeight = Height;
		bool NeedsResize = false;

		if(Width > m_MaxTexSize || Height > m_MaxTexSize)
		{
			do
			{
				Width >>= 1;
				Height >>= 1;
				++RescaleCount;
			} while(Width > m_MaxTexSize || Height > m_MaxTexSize);
			NeedsResize = true;
		}

		if(NeedsResize)
		{
			pTexData.reset(ResizeImage(pTexData.get(), OldWidth, OldHeight, Width, Height, GLFormatToPixelSize(GLFormat)));
			if(pTexData == nullptr)
				return;
		}
	}
	m_vTextures[Slot].m_Width = Width;
	m_vTextures[Slot].m_Height = Height;
	m_vTextures[Slot].m_RescaleCount = RescaleCount;

	const size_t PixelSize = GLFormatToPixelSize(GLFormat);

	if((Flags & TextureFlag::NO_2D_TEXTURE) == 0)
	{
		glGenTextures(1, &m_vTextures[Slot].m_Tex);
		glBindTexture(GL_TEXTURE_2D, m_vTextures[Slot].m_Tex);
	}

	if(Flags & TextureFlag::NO_MIPMAPS || !m_HasMipMaps)
	{
		if((Flags & TextureFlag::NO_2D_TEXTURE) == 0)
		{
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			glTexImage2D(GL_TEXTURE_2D, 0, GLStoreFormat, Width, Height, 0, GLFormat, GL_UNSIGNED_BYTE, pTexData.get());
		}
	}
	else
	{
		if((Flags & TextureFlag::NO_2D_TEXTURE) == 0)
		{
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, GL_TRUE);

#ifndef BACKEND_AS_OPENGL_ES
			if(m_OpenGLTextureLodBIAS != 0 && !m_IsOpenGLES)
				glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_LOD_BIAS, ((GLfloat)m_OpenGLTextureLodBIAS / 1000.0f));
#endif

			glTexImage2D(GL_TEXTURE_2D, 0, GLStoreFormat, Width, Height, 0, GLFormat, GL_UNSIGNED_BYTE, pTexData.get());
		}

		int Flag2DArrayTexture = TextureFlag::TO_2D_ARRAY_TEXTURE;
		int Flag3DTexture = TextureFlag::TO_3D_TEXTURE;
		if((Flags & (Flag2DArrayTexture | Flag3DTexture)) != 0)
		{
			bool Is3DTexture = (Flags & Flag3DTexture) != 0;

			glGenTextures(1, &m_vTextures[Slot].m_Tex2DArray);

			GLenum Target = GL_TEXTURE_3D;

			if(Is3DTexture)
			{
				Target = GL_TEXTURE_3D;
			}
			else
			{
				Target = m_2DArrayTarget;
			}

			glBindTexture(Target, m_vTextures[Slot].m_Tex2DArray);

			if(IsNewApi())
			{
				glGenSamplers(1, &m_vTextures[Slot].m_Sampler2DArray);
				glBindSampler(0, m_vTextures[Slot].m_Sampler2DArray);
			}

			glTexParameteri(Target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			if(Is3DTexture)
			{
				glTexParameteri(Target, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
				if(IsNewApi())
					glSamplerParameteri(m_vTextures[Slot].m_Sampler2DArray, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			}
			else
			{
				glTexParameteri(Target, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
				glTexParameteri(Target, GL_GENERATE_MIPMAP, GL_TRUE);
				if(IsNewApi())
					glSamplerParameteri(m_vTextures[Slot].m_Sampler2DArray, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
			}

			glTexParameteri(Target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			glTexParameteri(Target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			glTexParameteri(Target, GL_TEXTURE_WRAP_R, GL_MIRRORED_REPEAT);

#ifndef BACKEND_AS_OPENGL_ES
			if(m_OpenGLTextureLodBIAS != 0 && !m_IsOpenGLES)
				glTexParameterf(Target, GL_TEXTURE_LOD_BIAS, ((GLfloat)m_OpenGLTextureLodBIAS / 1000.0f));
#endif

			if(IsNewApi())
			{
				glSamplerParameteri(m_vTextures[Slot].m_Sampler2DArray, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
				glSamplerParameteri(m_vTextures[Slot].m_Sampler2DArray, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
				glSamplerParameteri(m_vTextures[Slot].m_Sampler2DArray, GL_TEXTURE_WRAP_R, GL_MIRRORED_REPEAT);

#ifndef BACKEND_AS_OPENGL_ES
				if(m_OpenGLTextureLodBIAS != 0 && !m_IsOpenGLES)
					glSamplerParameterf(m_vTextures[Slot].m_Sampler2DArray, GL_TEXTURE_LOD_BIAS, ((GLfloat)m_OpenGLTextureLodBIAS / 1000.0f));
#endif

				glBindSampler(0, 0);
			}

			int ConvertWidth = Width;
			int ConvertHeight = Height;

			if(ConvertWidth == 0 || (ConvertWidth % 16) != 0 || ConvertHeight == 0 || (ConvertHeight % 16) != 0)
			{
				int NewWidth = std::max<int>(HighestBit(ConvertWidth), 16);
				int NewHeight = std::max<int>(HighestBit(ConvertHeight), 16);
				CGraphicsUploadData<uint8_t> pNewTexData(ResizeImage(pTexData.get(), ConvertWidth, ConvertHeight, NewWidth, NewHeight, GLFormatToPixelSize(GLFormat)));
				log_debug("gfx/opengl", "3D/2D array texture was resized. Slot=%d Size=(%d, %d) Resized=(%d, %d)", Slot, ConvertWidth, ConvertHeight, NewWidth, NewHeight);

				ConvertWidth = NewWidth;
				ConvertHeight = NewHeight;

				pTexData = std::move(pNewTexData);
				if(pTexData == nullptr)
				{
					return;
				}
			}

			size_t Image3DDataSize = 0;
			if(!TextureBufferSize(ConvertWidth, ConvertHeight, PixelSize, Image3DDataSize))
			{
				return;
			}
			CGraphicsUploadData<uint8_t> pImageData3D(static_cast<uint8_t *>(malloc(Image3DDataSize)));
			if(!pImageData3D)
			{
				return;
			}

			int Image3DWidth, Image3DHeight;

			Texture2DTo3D(pTexData.get(), ConvertWidth, ConvertHeight, PixelSize, 16, 16, pImageData3D.get(), Image3DWidth, Image3DHeight);
			glTexImage3D(Target, 0, GLStoreFormat, Image3DWidth, Image3DHeight, 256, 0, GLFormat, GL_UNSIGNED_BYTE, pImageData3D.get());
		}
	}

	// This is the initial value for the wrap modes
	m_vTextures[Slot].m_LastWrapMode = EWrapMode::REPEAT;

	// calculate memory usage
	m_vTextures[Slot].m_MemSize = (size_t)Width * Height * PixelSize;
	while(Width > 2 && Height > 2)
	{
		Width >>= 1;
		Height >>= 1;
		m_vTextures[Slot].m_MemSize += (size_t)Width * Height * PixelSize;
	}
	m_pTextureMemoryUsage->store(m_pTextureMemoryUsage->load(std::memory_order_relaxed) + m_vTextures[Slot].m_MemSize, std::memory_order_relaxed);
#endif
}

void CCommandProcessorFragment_OpenGL::Cmd_Texture_Create(const CCommandBuffer::SCommand_Texture_Create *pCommand)
{
	auto Release = TakeGraphicsUploadRelease(pCommand->m_Release);
	TextureCreate(pCommand->m_Slot, pCommand->m_Width, pCommand->m_Height, GL_RGBA, GL_RGBA, pCommand->m_Flags, TakeGraphicsUpload(pCommand->m_pData));
}

void CCommandProcessorFragment_OpenGL::Cmd_Texture_Update(const CCommandBuffer::SCommand_Texture_Update *pCommand)
{
	const int Slot = pCommand->m_Slot;
	glBindTexture(GL_TEXTURE_2D, m_vTextures[Slot].m_Tex);
	pCommand->ConsumePixels([&](const uint8_t *pPixels) {
		UpdateBoundTexture(Slot, pCommand->m_X, pCommand->m_Y, pCommand->m_Width, pCommand->m_Height, GL_RGBA, pPixels);
	});
}

void CCommandProcessorFragment_OpenGL::Cmd_TextTexture_Update(const CCommandBuffer::SCommand_TextTexture_Update *pCommand)
{
	auto pData = TakeGraphicsUpload(pCommand->m_pData);
	const int Slot = pCommand->m_Slot;
	glBindTexture(GL_TEXTURE_2D, m_vTextures[Slot].m_Tex);
	pCommand->View(pData.get()).Visit([&](const auto &Region, const uint8_t *pPixels) {
		UpdateBoundTexture(Slot, Region.m_X, Region.m_Y, Region.m_Width, Region.m_Height, GL_ALPHA, pPixels);
		return true;
	});
}

void CCommandProcessorFragment_OpenGL::Cmd_TextTextures_Destroy(const CCommandBuffer::SCommand_TextTextures_Destroy *pCommand)
{
	DestroyTexture(pCommand->m_Slot);
	DestroyTexture(pCommand->m_SlotOutline);
}

void CCommandProcessorFragment_OpenGL::Cmd_TextTextures_Create(const CCommandBuffer::SCommand_TextTextures_Create *pCommand)
{
	auto pTextData = TakeGraphicsUpload(pCommand->m_pTextData);
	auto pOutlineData = TakeGraphicsUpload(pCommand->m_pTextOutlineData);
	TextureCreate(pCommand->m_Slot, pCommand->m_Width, pCommand->m_Height, GL_ALPHA, GL_ALPHA, TextureFlag::NO_MIPMAPS, std::move(pTextData));
	TextureCreate(pCommand->m_SlotOutline, pCommand->m_Width, pCommand->m_Height, GL_ALPHA, GL_ALPHA, TextureFlag::NO_MIPMAPS, std::move(pOutlineData));
}

void CCommandProcessorFragment_OpenGL::Cmd_Clear(const CCommandBuffer::SCommand_Clear *pCommand)
{
	// if clip is still active, force disable it for clearing, enable it again afterwards
	bool ClipWasEnabled = m_LastClipEnable;
	if(ClipWasEnabled)
	{
		glDisable(GL_SCISSOR_TEST);
	}
	if(m_HasDisplayCutout)
	{
		glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
		glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		SetScissor(m_ViewportX, m_ViewportY, m_CanvasWidth, m_CanvasHeight);
		glEnable(GL_SCISSOR_TEST);
	}
	glClearColor(pCommand->m_Color.r, pCommand->m_Color.g, pCommand->m_Color.b, 0.0f);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	if(ClipWasEnabled)
	{
		glEnable(GL_SCISSOR_TEST);
	}
	else if(m_HasDisplayCutout)
	{
		glDisable(GL_SCISSOR_TEST);
	}
}

void CCommandProcessorFragment_OpenGL::Cmd_Render(const CCommandBuffer::SCommand_Render *pCommand)
{
#ifndef BACKEND_GL_MODERN_API
	SetState(pCommand->m_State);

	glVertexPointer(2, GL_FLOAT, sizeof(CCommandBuffer::SVertex), (char *)pCommand->m_pVertices);
	glTexCoordPointer(2, GL_FLOAT, sizeof(CCommandBuffer::SVertex), (char *)pCommand->m_pVertices + sizeof(float) * 2);
	glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(CCommandBuffer::SVertex), (char *)pCommand->m_pVertices + sizeof(float) * 4);
	glEnableClientState(GL_VERTEX_ARRAY);
	glEnableClientState(GL_TEXTURE_COORD_ARRAY);
	glEnableClientState(GL_COLOR_ARRAY);

	switch(pCommand->m_PrimType)
	{
	case EPrimitiveType::QUADS:
#ifndef BACKEND_AS_OPENGL_ES
		glDrawArrays(GL_QUADS, 0, pCommand->m_PrimCount * 4);
#endif
		break;
	case EPrimitiveType::LINES:
		glDrawArrays(GL_LINES, 0, pCommand->m_PrimCount * 2);
		break;
	case EPrimitiveType::TRIANGLES:
		glDrawArrays(GL_TRIANGLES, 0, pCommand->m_PrimCount * 3);
		break;
	default:
		dbg_assert_failed("Invalid primitive type: %d", (int)pCommand->m_PrimType);
	};

	// 防止后续地图缓冲绘制沿用本次的客户端数组指针并越界读取。
	glDisableClientState(GL_VERTEX_ARRAY);
	glDisableClientState(GL_TEXTURE_COORD_ARRAY);
	glDisableClientState(GL_COLOR_ARRAY);
#endif
}

void CCommandProcessorFragment_OpenGL::ReleasePixelSamples()
{
	// 必须在 SDL 解绑前释放。尚未完成的命令由驱动持有资源，不在退出时等待。
	for(auto &Sample : m_aPixelSamples)
	{
		if(Sample.m_pFence)
			glDeleteSync(static_cast<GLsync>(Sample.m_pFence));
		if(Sample.m_Pbo)
			glDeleteBuffers(1, &Sample.m_Pbo);
		Sample = {};
	}
	m_FirstPixelSample = 0;
	m_NumPixelSamples = 0;
}

void CCommandProcessorFragment_OpenGL::PollPixelSamples()
{
	while(m_NumPixelSamples)
	{
		auto &Sample = m_aPixelSamples[m_FirstPixelSample];
		const auto Fence = static_cast<GLsync>(Sample.m_pFence);
		// 代次被复用后旧结果已经没有接收者。后续写入仍由 GL 命令顺序保护。
		const bool Wanted = Sample.m_Request.Pending();
		const GLenum Result = Wanted ? glClientWaitSync(Fence, 0, 0) : GL_ALREADY_SIGNALED;
		if(Result == GL_TIMEOUT_EXPIRED)
			return;

		bool Ready = !Wanted;
		uint8_t aData[4]{};
		if(Wanted && (Result == GL_ALREADY_SIGNALED || Result == GL_CONDITION_SATISFIED))
		{
			GLint PreviousBuffer = 0;
			glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &PreviousBuffer);
			glBindBuffer(GL_PIXEL_PACK_BUFFER, Sample.m_Pbo);
			if(const void *pMapped = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, sizeof(aData), GL_MAP_READ_BIT))
			{
				mem_copy(aData, pMapped, sizeof(aData));
				Ready = glUnmapBuffer(GL_PIXEL_PACK_BUFFER) == GL_TRUE;
			}
			glBindBuffer(GL_PIXEL_PACK_BUFFER, PreviousBuffer);
		}
		if(!Ready)
		{
			// 上帧已经交换，不能用本帧像素冒充。以后请求直接在渲染线程读取。
			m_AsyncPixelSamples = false;
			ReleasePixelSamples();
			return;
		}
		if(Wanted)
			Sample.m_Request.Publish(aData[0], aData[1], aData[2]);
		glDeleteSync(Fence);
		Sample.m_pFence = nullptr;
		Sample.m_Request = {};
		--m_NumPixelSamples;
		m_FirstPixelSample = m_NumPixelSamples ? (m_FirstPixelSample + 1) % m_aPixelSamples.size() : 0;
	}
}

void CCommandProcessorFragment_OpenGL::SampleFramePixel(const CFramePixelRequest &Request)
{
	GLint aViewport[4]{};
	glGetIntegerv(GL_VIEWPORT, aViewport);
	const ivec2 Pos = Request.m_Position;
	if(Pos.x < 0 || Pos.y < 0 || Pos.x >= aViewport[2] || Pos.y >= aViewport[3] || m_RenderTargetActive)
		return;
	const int X = aViewport[0] + Pos.x;
	const int Y = aViewport[1] + aViewport[3] - 1 - Pos.y;

	CPixelPackScope Pack(*this, EPixelSource::BACKBUFFER, false);
	bool Queued = false;
	if(m_AsyncPixelSamples && m_NumPixelSamples < m_aPixelSamples.size())
	{
		// 上一条图形命令遗留的错误不应让本上下文永久关闭异步读取。
		(void)glGetError();
		auto &Sample = m_aPixelSamples[(m_FirstPixelSample + m_NumPixelSamples) % m_aPixelSamples.size()];
		const bool Allocate = !Sample.m_Pbo;
		if(Allocate)
			glGenBuffers(1, &Sample.m_Pbo);
		if(Sample.m_Pbo)
		{
			Pack.Bind(Sample.m_Pbo);
			if(Allocate)
				glBufferData(GL_PIXEL_PACK_BUFFER, 4, nullptr, GL_STREAM_READ);
			if(glGetError() == GL_NO_ERROR)
			{
				glReadPixels(X, Y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
				if(glGetError() == GL_NO_ERROR)
					Sample.m_pFence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
			}
		}
		if(Sample.m_pFence)
		{
			Sample.m_Request = Request;
			++m_NumPixelSamples;
			Queued = true;
		}
		else
		{
			m_AsyncPixelSamples = false;
			if(Sample.m_Pbo)
				glDeleteBuffers(1, &Sample.m_Pbo);
			Sample = {};
		}
	}
	if(!Queued)
	{
		// 没有异步支持、驱动创建失败或所有槽仍在途时，仅读当前请求的单个像素。
		(void)glGetError();
		Pack.Bind(0);
		uint8_t aData[4]{};
		glReadPixels(X, Y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, aData);
		if(glGetError() == GL_NO_ERROR)
			Request.Publish(aData[0], aData[1], aData[2]);
	}
}

void CCommandProcessorFragment_OpenGL::Cmd_ReadPixel(const CCommandBuffer::SCommand_TrySwapAndReadPixel *pCommand)
{
	// get size of viewport
	GLint aViewport[4] = {0, 0, 0, 0};
	glGetIntegerv(GL_VIEWPORT, aViewport);
	const int ViewportX = aViewport[0];
	const int ViewportY = aViewport[1];
	const int ViewportHeight = aViewport[3];

	// 单行 RGBA 不需要查询或更改行间对齐。OpenGL ES 也支持这个读取格式。
	uint8_t aPixelData[4] = {255, 255, 255, 255};
	const ivec2 Position = pCommand->m_Position;
	if(Position.x >= 0 && Position.y >= 0 && Position.x < aViewport[2] && Position.y < ViewportHeight)
	{
		CPixelPackScope Pack(*this, EPixelSource::BACKBUFFER, false);
		Pack.Bind(0);
		glReadPixels(ViewportX + Position.x, ViewportY + ViewportHeight - 1 - Position.y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, aPixelData);
	}

	*pCommand->m_pColor = ColorRGBA(aPixelData[0] / 255.0f, aPixelData[1] / 255.0f, aPixelData[2] / 255.0f, 1.0f);
}

void CCommandProcessorFragment_OpenGL::Cmd_Screenshot(const CCommandBuffer::SCommand_TrySwapAndScreenshot *pCommand)
{
	pCommand->m_pImage->Free();
	GLint aViewport[4] = {0, 0, 0, 0};
	glGetIntegerv(GL_VIEWPORT, aViewport);
	const int Width = aViewport[2];
	const int Height = aViewport[3];
	if(Width <= 0 || Height <= 0)
		return;

	screenshot_image::CaptureRgba(*pCommand->m_pImage, static_cast<size_t>(Width), static_cast<size_t>(Height),
		screenshot_image::ERowOrder::BOTTOM_UP, [&](uint8_t *pData, size_t) {
			CPixelPackScope Pack(*this, EPixelSource::BACKBUFFER, true);
			Pack.Bind(0);
			glReadPixels(aViewport[0], aViewport[1], Width, Height, GL_RGBA, GL_UNSIGNED_BYTE, pData);
			return true;
		});
}

CCommandProcessorFragment_OpenGL::CCommandProcessorFragment_OpenGL()
{
	m_vTextures.resize(CCommandBuffer::MAX_TEXTURES);
	m_HasShaders = false;
}

ERunCommandReturnTypes CCommandProcessorFragment_OpenGL::RunCommand(const CCommandBuffer::SCommand *pBaseCommand)
{
	switch(pBaseCommand->m_Cmd)
	{
	case CCommandProcessorFragment_OpenGL::CMD_INIT:
		Cmd_Init(static_cast<const SCommand_Init *>(pBaseCommand));
		break;
	case CCommandProcessorFragment_OpenGL::CMD_SHUTDOWN:
		ReleaseReadbacks();
		ReleasePixelSamples();
		Cmd_Shutdown(static_cast<const SCommand_Shutdown *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_WINDOW_DESTROY_NTF:
		ReleaseReadbacks();
		ReleasePixelSamples();
		m_PixelWindowActive = false;
		return RUN_COMMAND_COMMAND_UNHANDLED;
	case CCommandBuffer::CMD_WINDOW_CREATE_NTF:
		m_PixelWindowActive = true;
		return RUN_COMMAND_COMMAND_UNHANDLED;
	case CCommandBuffer::CMD_SWAP:
	{
		// 取色属于换帧前的后缓冲，交换和呈现探针仍由 SDL 负责。
		const auto &Request = static_cast<const CCommandBuffer::SCommand_Swap *>(pBaseCommand)->m_PixelSample;
		if(m_PixelWindowActive)
		{
			AdvanceReadbacks();
			if(m_NumPixelSamples)
				PollPixelSamples();
			if(Request.Pending())
				SampleFramePixel(Request);
		}
		return RUN_COMMAND_COMMAND_UNHANDLED;
	}
	case CCommandBuffer::CMD_TEXTURE_CREATE:
		Cmd_Texture_Create(static_cast<const CCommandBuffer::SCommand_Texture_Create *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_TEXTURE_DESTROY:
		Cmd_Texture_Destroy(static_cast<const CCommandBuffer::SCommand_Texture_Destroy *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_TEXTURE_UPDATE:
		Cmd_Texture_Update(static_cast<const CCommandBuffer::SCommand_Texture_Update *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_TEXT_TEXTURES_CREATE:
		Cmd_TextTextures_Create(static_cast<const CCommandBuffer::SCommand_TextTextures_Create *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_TEXT_TEXTURES_DESTROY:
		Cmd_TextTextures_Destroy(static_cast<const CCommandBuffer::SCommand_TextTextures_Destroy *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_TEXT_TEXTURE_UPDATE:
		Cmd_TextTexture_Update(static_cast<const CCommandBuffer::SCommand_TextTexture_Update *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_CLEAR:
		Cmd_Clear(static_cast<const CCommandBuffer::SCommand_Clear *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_RENDER:
		Cmd_Render(static_cast<const CCommandBuffer::SCommand_Render *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_RENDER_MEDIA_ISLAND_SDF:
		Cmd_RenderMediaIslandSdf(static_cast<const CCommandBuffer::SCommand_RenderMediaIslandSdf *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_RENDER_ROUNDED_RECT_SDF:
		Cmd_RenderRoundedRectSdf(static_cast<const CCommandBuffer::SCommand_RenderRoundedRectSdf *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_RENDER_PROCEDURAL_RING:
		Cmd_RenderProceduralRing(static_cast<const CCommandBuffer::SCommand_RenderProceduralRing *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_RENDER_PROCEDURAL_ENTITY_BATCH:
		Cmd_RenderProceduralEntityBatch(static_cast<const CCommandBuffer::SCommand_RenderProceduralEntityBatch *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_CREATE_MESH_3D:
		Cmd_CreateMesh3D(static_cast<const CCommandBuffer::SCommand_CreateMesh3D *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_DELETE_MESH_3D:
		Cmd_DeleteMesh3D(static_cast<const CCommandBuffer::SCommand_DeleteMesh3D *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_BEGIN_3D:
		Cmd_Begin3D(static_cast<const CCommandBuffer::SCommand_Begin3D *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_DRAW_MESH_3D:
		Cmd_DrawMesh3D(static_cast<const CCommandBuffer::SCommand_DrawMesh3D *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_END_3D:
		Cmd_End3D(static_cast<const CCommandBuffer::SCommand_End3D *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_RENDER_TEX3D:
		Cmd_RenderTex3D(static_cast<const CCommandBuffer::SCommand_RenderTex3D *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_RENDER_TARGET_CREATE:
		Cmd_RenderTarget_Create(static_cast<const CCommandBuffer::SCommand_RenderTarget_Create *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_RENDER_TARGET_DESTROY:
		Cmd_RenderTarget_Destroy(static_cast<const CCommandBuffer::SCommand_RenderTarget_Destroy *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_TRACY_GPU_MARKER:
		break; // 诊断标记：OpenGL 后端无对应实现，静默跳过
	case CCommandBuffer::CMD_RENDER_TARGET_BEGIN:
		Cmd_RenderTarget_Begin(static_cast<const CCommandBuffer::SCommand_RenderTarget_Begin *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_RENDER_TARGET_END:
		Cmd_RenderTarget_End(static_cast<const CCommandBuffer::SCommand_RenderTarget_End *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_RENDER_TARGET_DRAW:
		Cmd_RenderTarget_Draw(static_cast<const CCommandBuffer::SCommand_RenderTarget_Draw *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_RENDER_TARGET_CAPTURE_BACKBUFFER:
		Cmd_RenderTarget_CaptureBackbuffer(static_cast<const CCommandBuffer::SCommand_RenderTarget_CaptureBackbuffer *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_RENDER_TARGET_GAUSSIAN_BLUR_PASS:
		Cmd_RenderTarget_GaussianBlurPass(static_cast<const CCommandBuffer::SCommand_RenderTarget_GaussianBlurPass *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_RENDER_TARGET_READBACK:
		Cmd_RenderTarget_Readback(static_cast<const CCommandBuffer::SCommand_RenderTarget_Readback *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_RENDER_TARGET_READBACK_FLUSH:
		Cmd_RenderTarget_ReadbackFlush(static_cast<const CCommandBuffer::SCommand_RenderTarget_ReadbackFlush *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_TRY_SWAP_AND_READ_PIXEL:
		Cmd_ReadPixel(static_cast<const CCommandBuffer::SCommand_TrySwapAndReadPixel *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_TRY_SWAP_AND_SCREENSHOT:
		Cmd_Screenshot(static_cast<const CCommandBuffer::SCommand_TrySwapAndScreenshot *>(pBaseCommand));
		break;
	case CCommandBuffer::CMD_UPDATE_VIEWPORT:
		Cmd_Update_Viewport(static_cast<const CCommandBuffer::SCommand_Update_Viewport *>(pBaseCommand));
		break;

	case CCommandBuffer::CMD_CREATE_BUFFER_OBJECT: Cmd_CreateBufferObject(static_cast<const CCommandBuffer::SCommand_CreateBufferObject *>(pBaseCommand)); break;
	case CCommandBuffer::CMD_UPDATE_BUFFER_OBJECT: Cmd_UpdateBufferObject(static_cast<const CCommandBuffer::SCommand_UpdateBufferObject *>(pBaseCommand)); break;
	case CCommandBuffer::CMD_RECREATE_BUFFER_OBJECT: Cmd_RecreateBufferObject(static_cast<const CCommandBuffer::SCommand_RecreateBufferObject *>(pBaseCommand)); break;
	case CCommandBuffer::CMD_DELETE_BUFFER_OBJECT: Cmd_DeleteBufferObject(static_cast<const CCommandBuffer::SCommand_DeleteBufferObject *>(pBaseCommand)); break;

	case CCommandBuffer::CMD_CREATE_BUFFER_CONTAINER: Cmd_CreateBufferContainer(static_cast<const CCommandBuffer::SCommand_CreateBufferContainer *>(pBaseCommand)); break;
	case CCommandBuffer::CMD_UPDATE_BUFFER_CONTAINER: Cmd_UpdateBufferContainer(static_cast<const CCommandBuffer::SCommand_UpdateBufferContainer *>(pBaseCommand)); break;
	case CCommandBuffer::CMD_DELETE_BUFFER_CONTAINER: Cmd_DeleteBufferContainer(static_cast<const CCommandBuffer::SCommand_DeleteBufferContainer *>(pBaseCommand)); break;
	case CCommandBuffer::CMD_INDICES_REQUIRED_NUM_NOTIFY: Cmd_IndicesRequiredNumNotify(static_cast<const CCommandBuffer::SCommand_IndicesRequiredNumNotify *>(pBaseCommand)); break;

	case CCommandBuffer::CMD_RENDER_TILE_LAYER: Cmd_RenderTileLayer(static_cast<const CCommandBuffer::SCommand_RenderTileLayer *>(pBaseCommand)); break;
	case CCommandBuffer::CMD_RENDER_BORDER_TILE: Cmd_RenderBorderTile(static_cast<const CCommandBuffer::SCommand_RenderBorderTile *>(pBaseCommand)); break;
	case CCommandBuffer::CMD_RENDER_QUAD_LAYER: Cmd_RenderQuadLayer(static_cast<const CCommandBuffer::SCommand_RenderQuadLayer *>(pBaseCommand), false); break;
	case CCommandBuffer::CMD_RENDER_QUAD_LAYER_GROUPED: Cmd_RenderQuadLayer(static_cast<const CCommandBuffer::SCommand_RenderQuadLayer *>(pBaseCommand), true); break;
	case CCommandBuffer::CMD_RENDER_TEXT: Cmd_RenderText(static_cast<const CCommandBuffer::SCommand_RenderText *>(pBaseCommand)); break;
	case CCommandBuffer::CMD_RENDER_QUAD_CONTAINER: Cmd_RenderQuadContainer(static_cast<const CCommandBuffer::SCommand_RenderQuadContainer *>(pBaseCommand)); break;
	case CCommandBuffer::CMD_RENDER_QUAD_CONTAINER_EX: Cmd_RenderQuadContainerEx(static_cast<const CCommandBuffer::SCommand_RenderQuadContainerEx *>(pBaseCommand)); break;
	case CCommandBuffer::CMD_RENDER_QUAD_CONTAINER_SPRITE_MULTIPLE: Cmd_RenderQuadContainerAsSpriteMultiple(static_cast<const CCommandBuffer::SCommand_RenderQuadContainerAsSpriteMultiple *>(pBaseCommand)); break;
	default: return ERunCommandReturnTypes::RUN_COMMAND_COMMAND_UNHANDLED;
	}

	return m_Error.m_ErrorType == GFX_ERROR_TYPE_NONE ? ERunCommandReturnTypes::RUN_COMMAND_COMMAND_HANDLED : ERunCommandReturnTypes::RUN_COMMAND_COMMAND_ERROR;
}

// ------------ CCommandProcessorFragment_OpenGL2

void CCommandProcessorFragment_OpenGL2::UseProgram(CGLSLTWProgram *pProgram)
{
	pProgram->UseProgram();
}

void CCommandProcessorFragment_OpenGL2::SetBlendAndClip(const CCommandBuffer::SState &State)
{
	if(State.m_BlendMode != m_LastBlendMode)
	{
		// 离屏画面回贴需要真正关闭混合；切回普通绘制时同步恢复。
		switch(State.m_BlendMode)
		{
		case EBlendMode::NONE:
			glDisable(GL_BLEND);
			break;
		case EBlendMode::ALPHA:
			glEnable(GL_BLEND);
			glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			break;
		case EBlendMode::ADDITIVE:
			glEnable(GL_BLEND);
			glBlendFunc(GL_SRC_ALPHA, GL_ONE);
			break;
		default:
			dbg_assert_failed("Invalid blend mode: %d", (int)State.m_BlendMode);
		};

		m_LastBlendMode = State.m_BlendMode;
	}

	// clip
	if(State.m_ClipEnable)
	{
		SetClipRect(State);
		if(!m_LastClipEnable)
			glEnable(GL_SCISSOR_TEST);
		m_LastClipEnable = true;
	}
	else if(m_LastClipEnable)
	{
		// Don't disable it always
		glDisable(GL_SCISSOR_TEST);
		m_LastClipEnable = false;
	}
}

void CCommandProcessorFragment_OpenGL2::SelectTextureUnit(unsigned Unit)
{
	if(m_ActiveTextureUnit != Unit)
	{
		glActiveTexture(GL_TEXTURE0 + Unit);
		m_ActiveTextureUnit = Unit;
	}
}

void CCommandProcessorFragment_OpenGL2::BindSampledTexture(unsigned Unit, TWGLuint Target, TWGLuint Texture, TWGLuint Sampler)
{
	auto &Bound = m_aSampledTextures[Unit];
	if(Bound.m_Target != Target || Bound.m_Texture != Texture)
	{
		SelectTextureUnit(Unit);
		glBindTexture(Target, Texture);
	}
	// 同一单元的 2D 和数组纹理共用一个 sampler 绑定。
	if(Bound.m_Target == 0 || Bound.m_Sampler != Sampler)
		glBindSampler(Unit, Sampler);
	Bound = {Target, Texture, Sampler};
}

void CCommandProcessorFragment_OpenGL2::BindTexture2D(CTexture &Texture, EWrapMode WrapMode, unsigned Unit)
{
	const bool Modern = IsNewApi();
	if(Modern)
		BindSampledTexture(Unit, GL_TEXTURE_2D, Texture.m_Tex, Texture.m_Sampler);
	else
	{
		if(!m_HasShaders)
			glEnable(GL_TEXTURE_2D);
		glBindTexture(GL_TEXTURE_2D, Texture.m_Tex);
	}
	if(Texture.m_LastWrapMode == WrapMode)
		return;
	dbg_assert(WrapMode == EWrapMode::REPEAT || WrapMode == EWrapMode::CLAMP, "Invalid wrap mode: %d", (int)WrapMode);
	if(Modern)
	{
		const GLint Wrap = WrapMode == EWrapMode::REPEAT ? GL_REPEAT : GL_CLAMP_TO_EDGE;
		glSamplerParameteri(Texture.m_Sampler, GL_TEXTURE_WRAP_S, Wrap);
		glSamplerParameteri(Texture.m_Sampler, GL_TEXTURE_WRAP_T, Wrap);
	}
	Texture.m_LastWrapMode = WrapMode;
}

void CCommandProcessorFragment_OpenGL2::SetState(const CCommandBuffer::SState &State, CGLSLTWProgram *pProgram, bool Use2DArrayTextures)
{
	SetBlendAndClip(State);

	if(!IsNewApi())
	{
		glDisable(GL_TEXTURE_2D);
		if(!m_HasShaders)
		{
			if(m_Has3DTextures)
				glDisable(GL_TEXTURE_3D);
			if(m_Has2DArrayTextures)
			{
				glDisable(m_2DArrayTarget);
			}
		}
	}

	// texture
	if(IsTexturedState(State))
	{
		int Slot = 0;
		if(!Use2DArrayTextures)
			BindTexture2D(m_vTextures[State.m_Texture], State.m_WrapMode, Slot);
		else
		{
			const auto &Texture = m_vTextures[State.m_Texture];
			const TWGLuint Target = m_Has2DArrayTextures ? m_2DArrayTarget : GL_TEXTURE_3D;
			if(IsNewApi())
				BindSampledTexture(Slot, Target, Texture.m_Tex2DArray, Texture.m_Sampler2DArray);
			else
			{
				if(!m_HasShaders)
					glEnable(Target);
				glBindTexture(Target, Texture.m_Tex2DArray);
			}
		}

		if(pProgram->m_LastTextureSampler != Slot)
		{
			pProgram->SetUniform(pProgram->m_LocTextureSampler, Slot);
			pProgram->m_LastTextureSampler = Slot;
		}
	}

	if(pProgram->m_LastScreenTL != State.m_ScreenTL || pProgram->m_LastScreenBR != State.m_ScreenBR)
	{
		pProgram->m_LastScreenTL = State.m_ScreenTL;
		pProgram->m_LastScreenBR = State.m_ScreenBR;

		// 直接按列存储投影，OpenGL ES 要求 transpose 为 GL_FALSE。
		const float aProjection[] = {
			2.f / (State.m_ScreenBR.x - State.m_ScreenTL.x), 0,
			0, 2.f / (State.m_ScreenTL.y - State.m_ScreenBR.y),
			0, 0,
			-((State.m_ScreenBR.x + State.m_ScreenTL.x) / (State.m_ScreenBR.x - State.m_ScreenTL.x)),
			-((State.m_ScreenTL.y + State.m_ScreenBR.y) / (State.m_ScreenTL.y - State.m_ScreenBR.y)),
		};
		glUniformMatrix4x2fv(pProgram->m_LocPos, 1, GL_FALSE, aProjection);
	}
}

bool CCommandProcessorFragment_OpenGL2::InitTileProgram(CGLSLTileProgram *pProgram, CGLSLCompiler &Compiler, IStorage *pStorage, bool Textured, bool Border)
{
	CGLSL VertexShader;
	CGLSL FragmentShader;
	if(Textured)
	{
		Compiler.AddDefine("TW_TILE_TEXTURED", "");
		if(!m_Has2DArrayTextures)
			Compiler.AddDefine("TW_TILE_3D_TEXTURED", "");
	}
	VertexShader.LoadShader(&Compiler, pStorage, Border ? "shader/tile_border.vert" : "shader/tile.vert", GL_VERTEX_SHADER);
	FragmentShader.LoadShader(&Compiler, pStorage, Border ? "shader/tile_border.frag" : "shader/tile.frag", GL_FRAGMENT_SHADER);
	Compiler.ClearDefines();
	// 单阶段程序在兼容上下文中也可能链接成功，必须先确认两个阶段都已加载。
	if(!AttachProgramStages(*pProgram, VertexShader, FragmentShader))
		return false;
	glBindAttribLocation(pProgram->GetProgramId(), 0, "inVertex");
	if(Textured)
		glBindAttribLocation(pProgram->GetProgramId(), 1, "inVertexTexCoord");
	if(!pProgram->LinkProgram())
		return false;

	pProgram->m_LocPos = pProgram->GetUniformLoc("gPos");
	pProgram->m_LocColor = pProgram->GetUniformLoc("gVertColor");
	if(Border)
	{
		pProgram->m_LocOffset = pProgram->GetUniformLoc("gOffset");
		pProgram->m_LocScale = pProgram->GetUniformLoc("gScale");
	}
	if(Textured)
		pProgram->m_LocTextureSampler = pProgram->GetUniformLoc("gTextureSampler");
	const bool UniformsAvailable = pProgram->m_LocPos >= 0 && pProgram->m_LocColor >= 0 &&
				       (!Border || (pProgram->m_LocOffset >= 0 && pProgram->m_LocScale >= 0)) && (!Textured || pProgram->m_LocTextureSampler >= 0);
	if(!UniformsAvailable)
		log_warn("gfx/opengl/shader", "Tile shader is missing required uniforms (border=%d, textured=%d).", Border, Textured);
	return UniformsAvailable;
}

#ifndef BACKEND_GL_MODERN_API
bool CCommandProcessorFragment_OpenGL2::DoAnalyzeStep(size_t CheckCount, size_t VerticesCount, uint8_t aFakeTexture[], size_t SingleImageSize)
{
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

	int Slot = 0;
	if(m_HasShaders)
	{
		CGLSLTWProgram *pProgram = m_pPrimitive3DProgramTextured;
		UseProgram(pProgram);

		pProgram->SetUniform(pProgram->m_LocTextureSampler, Slot);

		constexpr float aIdentity[] = {1, 0, 0, 1, 0, 0, 0, 0};
		glUniformMatrix4x2fv(pProgram->m_LocPos, 1, GL_FALSE, aIdentity);
	}
	else
	{
		glMatrixMode(GL_PROJECTION);
		glLoadIdentity();
		glOrtho(-1, 1, -1, 1, -10.0f, 10.f);
	}

	glEnableClientState(GL_VERTEX_ARRAY);
	glEnableClientState(GL_COLOR_ARRAY);
	glEnableClientState(GL_TEXTURE_COORD_ARRAY);

	glVertexPointer(2, GL_FLOAT, sizeof(m_aStreamVertices[0]), m_aStreamVertices);
	glColorPointer(4, GL_FLOAT, sizeof(m_aStreamVertices[0]), (uint8_t *)m_aStreamVertices + (ptrdiff_t)(sizeof(vec2)));
	glTexCoordPointer(3, GL_FLOAT, sizeof(m_aStreamVertices[0]), (uint8_t *)m_aStreamVertices + (ptrdiff_t)(sizeof(vec2) + sizeof(vec4)));

	glDrawArrays(GL_QUADS, 0, VerticesCount);

	glDisableClientState(GL_VERTEX_ARRAY);
	glDisableClientState(GL_COLOR_ARRAY);
	glDisableClientState(GL_TEXTURE_COORD_ARRAY);

	if(m_HasShaders)
	{
		glUseProgram(0);
	}

	glFinish();

	GLint aViewport[4] = {0, 0, 0, 0};
	glGetIntegerv(GL_VIEWPORT, aViewport);

	const int ViewportX = aViewport[0];
	const int ViewportY = aViewport[1];
	int w = aViewport[2];
	int h = aViewport[3];
	if(w <= 0 || h <= 0 || CheckCount == 0 || SingleImageSize < 3)
		return false;
	if(CheckCount > std::numeric_limits<size_t>::max() / SingleImageSize)
		return false;

	const size_t Width = (size_t)w;
	const size_t Height = (size_t)h;
	if(Width > std::numeric_limits<size_t>::max() / Height / 3)
		return false;
	const size_t PixelDataSize = Width * Height * 3;
	const size_t FakeTextureDataSize = SingleImageSize * CheckCount;
	if(PixelDataSize < 3 || FakeTextureDataSize < 3)
		return false;
	uint8_t *pPixelData = (uint8_t *)malloc(PixelDataSize);
	if(pPixelData == nullptr)
		return false;

	// fetch the pixels
	GLint Alignment;
	glGetIntegerv(GL_PACK_ALIGNMENT, &Alignment);
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glReadPixels(ViewportX, ViewportY, w, h, GL_RGB, GL_UNSIGNED_BYTE, pPixelData);
	glPixelStorei(GL_PACK_ALIGNMENT, Alignment);

	// now analyse the image data
	bool CheckFailed = false;
	int WidthTile = w / 16;
	int HeightTile = h / 16;
	int StartX = WidthTile / 2;
	int StartY = HeightTile / 2;
	const size_t MaxPixelOffset = PixelDataSize - 3;
	const size_t MaxFakeTextureOffset = FakeTextureDataSize - 3;
	for(size_t d = 0; d < CheckCount; ++d)
	{
		int CurX = (int)d % 16;
		int CurY = (int)d / 16;

		int CheckX = StartX + CurX * WidthTile;
		int CheckY = StartY + CurY * HeightTile;

		const size_t OffsetPixelData = std::min((size_t)CheckY * (size_t)w * 3 + (size_t)CheckX * 3, MaxPixelOffset);
		const size_t OffsetFakeTexture = std::min(SingleImageSize * d, MaxFakeTextureOffset);
		uint8_t *pPixel = pPixelData + OffsetPixelData;
		uint8_t *pPixelTex = aFakeTexture + OffsetFakeTexture;
		for(size_t i = 0; i < 3; ++i)
		{
			if((pPixel[i] < pPixelTex[i] - 25) || (pPixel[i] > pPixelTex[i] + 25))
			{
				CheckFailed = true;
				break;
			}
		}
	}

	free(pPixelData);
	return !CheckFailed;
}

bool CCommandProcessorFragment_OpenGL2::IsTileMapAnalysisSucceeded()
{
	glClearColor(0, 0, 0, 1);

	const auto pFakeTexture = CreateTileProbePixels();
	if(pFakeTexture == nullptr)
		return false;

	// upload the texture
	GLuint FakeTexture = 0;
	glGenTextures(1, &FakeTexture);
	if(FakeTexture == 0)
		return false;

	GLenum Target = GL_TEXTURE_3D;
	if(m_Has2DArrayTextures)
	{
		Target = m_2DArrayTarget;
	}

	glBindTexture(Target, FakeTexture);
	glTexParameteri(Target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	if(!m_Has2DArrayTextures)
	{
		glTexParameteri(Target, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	}
	else
	{
		glTexParameteri(Target, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
		glTexParameteri(Target, GL_GENERATE_MIPMAP, GL_TRUE);
	}

	glTexParameteri(Target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(Target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexParameteri(Target, GL_TEXTURE_WRAP_R, GL_MIRRORED_REPEAT);

	glTexImage3D(Target, 0, GL_RGBA, TILE_PROBE_LAYER_SIDE, TILE_PROBE_LAYER_SIDE, TILE_PROBE_LAYER_COUNT, 0, GL_RGBA, GL_UNSIGNED_BYTE, pFakeTexture.get());

	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDisable(GL_SCISSOR_TEST);

	if(!m_HasShaders)
	{
		glDisable(GL_TEXTURE_2D);
		if(m_Has3DTextures)
			glDisable(GL_TEXTURE_3D);
		if(m_Has2DArrayTextures)
		{
			glDisable(m_2DArrayTarget);
		}

		if(!m_Has2DArrayTextures)
		{
			glEnable(GL_TEXTURE_3D);
			glBindTexture(GL_TEXTURE_3D, FakeTexture);
		}
		else
		{
			glEnable(m_2DArrayTarget);
			glBindTexture(m_2DArrayTarget, FakeTexture);
		}
	}

	static_assert(sizeof(m_aStreamVertices) / sizeof(m_aStreamVertices[0]) >= 256 * 4, "Keep the number of stream vertices >= 256 * 4.");

	size_t VertexCount = 0;
	for(size_t i = 0; i < TILE_PROBE_CHECK_COUNT; ++i)
	{
		float XPos = (float)(i % 16);
		float YPos = (float)(i / 16);

		GL_SVertexTex3D *pVertex = &m_aStreamVertices[VertexCount++];
		GL_SVertexTex3D *pVertexBefore = pVertex;
		pVertex->m_Pos.x = XPos / 16.f;
		pVertex->m_Pos.y = YPos / 16.f;
		pVertex->m_Color.r = 1;
		pVertex->m_Color.g = 1;
		pVertex->m_Color.b = 1;
		pVertex->m_Color.a = 1;
		pVertex->m_Tex.u = 0;
		pVertex->m_Tex.v = 0;

		pVertex = &m_aStreamVertices[VertexCount++];
		pVertex->m_Pos.x = XPos / 16.f + 1.f / 16.f;
		pVertex->m_Pos.y = YPos / 16.f;
		pVertex->m_Color.r = 1;
		pVertex->m_Color.g = 1;
		pVertex->m_Color.b = 1;
		pVertex->m_Color.a = 1;
		pVertex->m_Tex.u = 1;
		pVertex->m_Tex.v = 0;

		pVertex = &m_aStreamVertices[VertexCount++];
		pVertex->m_Pos.x = XPos / 16.f + 1.f / 16.f;
		pVertex->m_Pos.y = YPos / 16.f + 1.f / 16.f;
		pVertex->m_Color.r = 1;
		pVertex->m_Color.g = 1;
		pVertex->m_Color.b = 1;
		pVertex->m_Color.a = 1;
		pVertex->m_Tex.u = 1;
		pVertex->m_Tex.v = 1;

		pVertex = &m_aStreamVertices[VertexCount++];
		pVertex->m_Pos.x = XPos / 16.f;
		pVertex->m_Pos.y = YPos / 16.f + 1.f / 16.f;
		pVertex->m_Color.r = 1;
		pVertex->m_Color.g = 1;
		pVertex->m_Color.b = 1;
		pVertex->m_Color.a = 1;
		pVertex->m_Tex.u = 0;
		pVertex->m_Tex.v = 1;

		for(size_t n = 0; n < 4; ++n)
		{
			pVertexBefore[n].m_Pos.x *= 2;
			pVertexBefore[n].m_Pos.x -= 1;
			pVertexBefore[n].m_Pos.y *= 2;
			pVertexBefore[n].m_Pos.y -= 1;
			if(m_Has2DArrayTextures)
			{
				pVertexBefore[n].m_Tex.w = i;
			}
			else
			{
				pVertexBefore[n].m_Tex.w = (i + 0.5f) / TILE_PROBE_LAYER_COUNT;
			}
		}
	}

	// everything build up, now do the analyze steps
	const bool NoError = DoAnalyzeStep(TILE_PROBE_CHECK_COUNT, VertexCount, pFakeTexture.get(), TILE_PROBE_LAYER_BYTES);

	glDeleteTextures(1, &FakeTexture);

	return NoError;
}

bool CCommandProcessorFragment_OpenGL2::Cmd_Init(const SCommand_Init *pCommand)
{
	if(!CCommandProcessorFragment_OpenGL::Cmd_Init(pCommand))
		return false;

	m_pTileProgram = nullptr;
	m_pTileProgramTextured = nullptr;
	m_pBorderTileProgram = nullptr;
	m_pBorderTileProgramTextured = nullptr;
	m_pPrimitive3DProgram = nullptr;
	m_pPrimitive3DProgramTextured = nullptr;

	m_OpenGLTextureLodBIAS = g_Config.m_GfxGLTextureLODBIAS;

	m_HasShaders = pCommand->m_pCapabilities->m_ShaderSupport;

	bool HasAllFunc = true;
#ifndef BACKEND_AS_OPENGL_ES
	if(m_HasShaders)
	{
		// glGenBuffers 是 GL 1.5 核心函数，在支持的平台上一定是可链接符号，
		// 与指针态的扩展入口不同，对它做空判断恒为真（-Waddress）。
		HasAllFunc &= (glUniformMatrix4x2fv != NULL);
		HasAllFunc &= (glBindBuffer != NULL) && (glBufferData != NULL);
		HasAllFunc &= (glEnableVertexAttribArray != NULL) && (glVertexAttribPointer != NULL) && (glVertexAttribIPointer != NULL);
		HasAllFunc &= (glDisableVertexAttribArray != NULL) && (glDeleteBuffers != NULL);
		HasAllFunc &= (glUseProgram != NULL) && (glTexImage3D != NULL);
		HasAllFunc &= (glBindAttribLocation != NULL) && (glTexImage3D != NULL);
		HasAllFunc &= (glBufferSubData != NULL) && (glGetUniformLocation != NULL);
		HasAllFunc &= (glUniform1i != NULL) && (glUniform1f != NULL);
		HasAllFunc &= (glUniform1ui != NULL) && (glUniform1i != NULL);
		HasAllFunc &= (glUniform1fv != NULL) && (glUniform2fv != NULL);
		HasAllFunc &= (glUniform4fv != NULL) && (glGetAttachedShaders != NULL);
		HasAllFunc &= (glGetProgramInfoLog != NULL) && (glGetProgramiv != NULL);
		HasAllFunc &= (glLinkProgram != NULL) && (glDetachShader != NULL);
		HasAllFunc &= (glAttachShader != NULL) && (glDeleteProgram != NULL);
		HasAllFunc &= (glCreateProgram != NULL) && (glShaderSource != NULL);
		HasAllFunc &= (glCompileShader != NULL) && (glGetShaderiv != NULL);
		HasAllFunc &= (glGetShaderInfoLog != NULL) && (glDeleteShader != NULL);
		HasAllFunc &= (glCreateShader != NULL);
	}
#endif

	bool AnalysisCorrect = true;
	if(HasAllFunc)
	{
		if(m_HasShaders)
		{
			m_pTileProgram = new CGLSLTileProgram;
			m_pTileProgramTextured = new CGLSLTileProgram;
			m_pBorderTileProgram = new CGLSLTileProgram;
			m_pBorderTileProgramTextured = new CGLSLTileProgram;
			m_pPrimitive3DProgram = new CGLSLPrimitiveProgram;
			m_pPrimitive3DProgramTextured = new CGLSLPrimitiveProgram;

			CGLSLCompiler ShaderCompiler(g_Config.m_GfxGLMajor, g_Config.m_GfxGLMinor, g_Config.m_GfxGLPatch, m_IsOpenGLES, m_OpenGLTextureLodBIAS / 1000.0f);
			ShaderCompiler.SetHasTextureArray(pCommand->m_pCapabilities->m_2DArrayTextures);

			if(pCommand->m_pCapabilities->m_2DArrayTextures)
				ShaderCompiler.SetTextureReplaceType(CGLSLCompiler::ETextureReplaceType::TEXTURE_2D_ARRAY);
			else
				ShaderCompiler.SetTextureReplaceType(CGLSLCompiler::ETextureReplaceType::TEXTURE_3D);

			{
				CGLSL PrimitiveVertexShader;
				CGLSL PrimitiveFragmentShader;
				PrimitiveVertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/pipeline.vert", GL_VERTEX_SHADER);
				PrimitiveFragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/pipeline.frag", GL_FRAGMENT_SHADER);

				if(!AttachProgramStages(*m_pPrimitive3DProgram, PrimitiveVertexShader, PrimitiveFragmentShader) || !m_pPrimitive3DProgram->LinkProgram())
					return FailOpenGLInit(pCommand, "Could not initialize the OpenGL tile pipeline shaders.");

				UseProgram(m_pPrimitive3DProgram);

				m_pPrimitive3DProgram->m_LocPos = m_pPrimitive3DProgram->GetUniformLoc("gPos");
			}

			{
				CGLSL PrimitiveVertexShader;
				CGLSL PrimitiveFragmentShader;
				ShaderCompiler.AddDefine("TW_TEXTURED", "");
				if(!pCommand->m_pCapabilities->m_2DArrayTextures)
					ShaderCompiler.AddDefine("TW_3D_TEXTURED", "");
				PrimitiveVertexShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/pipeline.vert", GL_VERTEX_SHADER);
				PrimitiveFragmentShader.LoadShader(&ShaderCompiler, pCommand->m_pStorage, "shader/pipeline.frag", GL_FRAGMENT_SHADER);
				ShaderCompiler.ClearDefines();

				if(!AttachProgramStages(*m_pPrimitive3DProgramTextured, PrimitiveVertexShader, PrimitiveFragmentShader) || !m_pPrimitive3DProgramTextured->LinkProgram())
					return FailOpenGLInit(pCommand, "Could not initialize the textured OpenGL tile pipeline shaders.");

				UseProgram(m_pPrimitive3DProgramTextured);

				m_pPrimitive3DProgramTextured->m_LocPos = m_pPrimitive3DProgramTextured->GetUniformLoc("gPos");
				m_pPrimitive3DProgramTextured->m_LocTextureSampler = m_pPrimitive3DProgramTextured->GetUniformLoc("gTextureSampler");
			}

			const bool TileProgramReady = InitTileProgram(m_pTileProgram, ShaderCompiler, pCommand->m_pStorage, false, false);
			const bool TexturedTileProgramReady = InitTileProgram(m_pTileProgramTextured, ShaderCompiler, pCommand->m_pStorage, true, false);
			const bool BorderProgramReady = InitTileProgram(m_pBorderTileProgram, ShaderCompiler, pCommand->m_pStorage, false, true);
			const bool TexturedBorderProgramReady = InitTileProgram(m_pBorderTileProgramTextured, ShaderCompiler, pCommand->m_pStorage, true, true);
			if(!TileProgramReady || !TexturedTileProgramReady || !BorderProgramReady || !TexturedBorderProgramReady)
			{
				// 地图沿用已有的非缓冲绘制路径。
				pCommand->m_pCapabilities->m_TileBuffering = false;
				log_warn("gfx/opengl", "Tile shader unavailable, using unbuffered tile rendering.");
			}

			glUseProgram(0);
		}

		if(g_Config.m_Gfx3DTextureAnalysisRan == 0 || str_comp(g_Config.m_Gfx3DTextureAnalysisRenderer, pCommand->m_pRendererString) != 0 || str_comp(g_Config.m_Gfx3DTextureAnalysisVersion, pCommand->m_pVersionString) != 0)
		{
			AnalysisCorrect = IsTileMapAnalysisSucceeded();
			if(AnalysisCorrect)
			{
				g_Config.m_Gfx3DTextureAnalysisRan = 1;
				str_copy(g_Config.m_Gfx3DTextureAnalysisRenderer, pCommand->m_pRendererString);
				str_copy(g_Config.m_Gfx3DTextureAnalysisVersion, pCommand->m_pVersionString);
			}
		}
	}

	if(!AnalysisCorrect || !HasAllFunc)
	{
		// 版本回退会跳过独立的 shutdown 命令，GL 资源必须在这里释放。
		CCommandProcessorFragment_OpenGL2::Cmd_Shutdown(nullptr);
		// downgrade to opengl 1.5
		*pCommand->m_pInitError = -2;
		pCommand->m_pCapabilities->m_ContextMajor = 1;
		pCommand->m_pCapabilities->m_ContextMinor = 5;
		pCommand->m_pCapabilities->m_ContextPatch = 0;

		return false;
	}

	return true;
}

void CCommandProcessorFragment_OpenGL2::Cmd_Shutdown(const SCommand_Shutdown *pCommand)
{
	// 初始化可能只创建了部分 program；析构负责删除其实际 GL 句柄。
	if(m_pTileProgram != nullptr || m_pTileProgramTextured != nullptr || m_pBorderTileProgram != nullptr || m_pBorderTileProgramTextured != nullptr || m_pPrimitive3DProgram != nullptr || m_pPrimitive3DProgramTextured != nullptr)
		glUseProgram(0);

	delete std::exchange(m_pTileProgram, nullptr);
	delete std::exchange(m_pTileProgramTextured, nullptr);
	delete std::exchange(m_pBorderTileProgram, nullptr);
	delete std::exchange(m_pBorderTileProgramTextured, nullptr);
	delete std::exchange(m_pPrimitive3DProgram, nullptr);
	delete std::exchange(m_pPrimitive3DProgramTextured, nullptr);

	for(int i = 0; i < (int)m_vTextures.size(); ++i)
	{
		DestroyTexture(i);
	}

	for(size_t Index = 0; Index < m_vBufferObjectIndices.size(); ++Index)
		DeleteBufferObject(static_cast<int>(Index));
	m_vBufferObjectIndices.clear();
	m_vBufferContainers.clear();
}

void CCommandProcessorFragment_OpenGL2::Cmd_RenderTex3D(const CCommandBuffer::SCommand_RenderTex3D *pCommand)
{
	if(m_HasShaders)
	{
		CGLSLPrimitiveProgram *pProgram = NULL;
		if(IsTexturedState(pCommand->m_State))
		{
			pProgram = m_pPrimitive3DProgramTextured;
		}
		else
		{
			pProgram = m_pPrimitive3DProgram;
		}

		UseProgram(pProgram);

		SetState(pCommand->m_State, pProgram, true);
	}
	else
	{
		CCommandProcessorFragment_OpenGL::SetState(pCommand->m_State, true);
	}

	glEnableClientState(GL_VERTEX_ARRAY);
	glEnableClientState(GL_COLOR_ARRAY);
	glEnableClientState(GL_TEXTURE_COORD_ARRAY);

	glVertexPointer(2, GL_FLOAT, sizeof(pCommand->m_pVertices[0]), pCommand->m_pVertices);
	glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(pCommand->m_pVertices[0]), (uint8_t *)pCommand->m_pVertices + (ptrdiff_t)(sizeof(vec2)));
	glTexCoordPointer(3, GL_FLOAT, sizeof(pCommand->m_pVertices[0]), (uint8_t *)pCommand->m_pVertices + (ptrdiff_t)(sizeof(vec2) + sizeof(unsigned char) * 4));

	switch(pCommand->m_PrimType)
	{
	case EPrimitiveType::QUADS:
		glDrawArrays(GL_QUADS, 0, pCommand->m_PrimCount * 4);
		break;
	case EPrimitiveType::TRIANGLES:
		glDrawArrays(GL_TRIANGLES, 0, pCommand->m_PrimCount * 3);
		break;
	default:
		dbg_assert_failed("Invalid primitive type: %d", (int)pCommand->m_PrimType);
	};

	glDisableClientState(GL_VERTEX_ARRAY);
	glDisableClientState(GL_COLOR_ARRAY);
	glDisableClientState(GL_TEXTURE_COORD_ARRAY);

	if(m_HasShaders)
	{
		glUseProgram(0);
	}
}

void CCommandProcessorFragment_OpenGL2::Cmd_CreateBufferObject(const CCommandBuffer::SCommand_CreateBufferObject *pCommand)
{
	void *pUploadData = pCommand->m_pUploadData;
	auto pOwnedUpload = TakeGraphicsUpload(pCommand->m_pUploadData, pCommand->m_DeletePointer);
	const int Index = pCommand->m_BufferIndex;
	COpenGLBufferData Data;
	if(Index < 0 || !Data.Assign(pCommand->m_DataSize, pUploadData))
	{
		BufferObjectError("Failed to prepare CPU buffer storage.");
		return;
	}
	try
	{
		if(static_cast<size_t>(Index) >= m_vBufferObjectIndices.size())
			m_vBufferObjectIndices.resize(static_cast<size_t>(Index) + 1);
	}
	catch(...)
	{
		BufferObjectError("Failed to allocate buffer object slots.");
		return;
	}

	// CPU 副本与槽位就绪后才创建 GPU 对象，失败不覆盖已发布的缓冲。
	GLuint VertBufferId = 0;
	glGenBuffers(1, &VertBufferId);
	if(VertBufferId == 0)
	{
		BufferObjectError("Failed to create an OpenGL buffer object.");
		return;
	}
	glBindBuffer(GL_ARRAY_BUFFER, VertBufferId);
	glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(pCommand->m_DataSize), pUploadData, GL_STATIC_DRAW);
	glBindBuffer(GL_ARRAY_BUFFER, 0);

	SBufferObject &BufferObject = m_vBufferObjectIndices[Index];
	if(BufferObject.m_BufferObjectId != 0)
		glDeleteBuffers(1, &BufferObject.m_BufferObjectId);
	BufferObject.m_BufferObjectId = VertBufferId;
	BufferObject.m_Data = std::move(Data);
}

void CCommandProcessorFragment_OpenGL2::Cmd_RecreateBufferObject(const CCommandBuffer::SCommand_RecreateBufferObject *pCommand)
{
	void *pUploadData = pCommand->m_pUploadData;
	auto pOwnedUpload = TakeGraphicsUpload(pCommand->m_pUploadData, pCommand->m_DeletePointer);
	const int Index = pCommand->m_BufferIndex;
	if(static_cast<size_t>(Index) >= m_vBufferObjectIndices.size() || m_vBufferObjectIndices[Index].m_BufferObjectId == 0)
	{
		BufferObjectError("Cannot recreate an unavailable buffer object.");
		return;
	}
	COpenGLBufferData Data;
	if(!Data.Assign(pCommand->m_DataSize, pUploadData))
	{
		BufferObjectError("Failed to prepare replacement CPU buffer storage.");
		return;
	}
	SBufferObject &BufferObject = m_vBufferObjectIndices[Index];

	glBindBuffer(GL_ARRAY_BUFFER, BufferObject.m_BufferObjectId);
	glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(pCommand->m_DataSize), pUploadData, GL_STATIC_DRAW);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	BufferObject.m_Data = std::move(Data);
}

void CCommandProcessorFragment_OpenGL2::Cmd_UpdateBufferObject(const CCommandBuffer::SCommand_UpdateBufferObject *pCommand)
{
	void *pUploadData = pCommand->m_pUploadData;
	auto pOwnedUpload = TakeGraphicsUpload(pCommand->m_pUploadData, pCommand->m_DeletePointer);
	const int Index = pCommand->m_BufferIndex;
	const size_t Offset = pCommand->m_Offset;
	if(static_cast<size_t>(Index) >= m_vBufferObjectIndices.size() || m_vBufferObjectIndices[Index].m_BufferObjectId == 0 ||
		!m_vBufferObjectIndices[Index].m_Data.Write(Offset, pCommand->m_DataSize, pUploadData))
	{
		BufferObjectError("Invalid buffer object update range or storage.");
		return;
	}
	if(pCommand->m_DataSize == 0)
		return;
	SBufferObject &BufferObject = m_vBufferObjectIndices[Index];

	glBindBuffer(GL_ARRAY_BUFFER, BufferObject.m_BufferObjectId);
	glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)Offset, (GLsizeiptr)(pCommand->m_DataSize), BufferObject.m_Data.Data() + Offset);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void CCommandProcessorFragment_OpenGL2::Cmd_DeleteBufferObject(const CCommandBuffer::SCommand_DeleteBufferObject *pCommand)
{
	DeleteBufferObject(pCommand->m_BufferIndex);
}

void CCommandProcessorFragment_OpenGL2::BufferObjectError(const char *pReason)
{
	if(m_Error.m_ErrorType == GFX_ERROR_TYPE_NONE)
	{
		// 此处可能已经无法分配内存，只记录错误类型并沿现有图形失败路径上报。
		m_Error.m_ErrorType = GFX_ERROR_TYPE_UNKNOWN;
		log_error("gfx/opengl", "%s", pReason);
	}
}

void CCommandProcessorFragment_OpenGL2::DeleteBufferObject(int Index)
{
	if(static_cast<size_t>(Index) >= m_vBufferObjectIndices.size())
		return;
	SBufferObject &BufferObject = m_vBufferObjectIndices[Index];
	if(BufferObject.m_BufferObjectId != 0)
		glDeleteBuffers(1, &BufferObject.m_BufferObjectId);
	BufferObject.m_BufferObjectId = 0;
	BufferObject.m_Data.Reset();
}

void CCommandProcessorFragment_OpenGL2::Cmd_CreateBufferContainer(const CCommandBuffer::SCommand_CreateBufferContainer *pCommand)
{
	const int Index = pCommand->m_BufferContainerIndex;
	// create necessary space
	if((size_t)Index >= m_vBufferContainers.size())
	{
		SBufferContainer Container;
		Container.m_ContainerInfo.m_Stride = 0;
		Container.m_ContainerInfo.m_VertBufferBindingIndex = -1;
		m_vBufferContainers.resize(Index + 1, Container);
	}

	SBufferContainer &BufferContainer = m_vBufferContainers[Index];

	for(size_t i = 0; i < pCommand->m_AttrCount; ++i)
	{
		BufferContainer.m_ContainerInfo.m_vAttributes.push_back(pCommand->m_pAttributes[i]);
	}

	BufferContainer.m_ContainerInfo.m_Stride = pCommand->m_Stride;
	BufferContainer.m_ContainerInfo.m_VertBufferBindingIndex = pCommand->m_VertBufferBindingIndex;
}

void CCommandProcessorFragment_OpenGL2::Cmd_UpdateBufferContainer(const CCommandBuffer::SCommand_UpdateBufferContainer *pCommand)
{
	SBufferContainer &BufferContainer = m_vBufferContainers[pCommand->m_BufferContainerIndex];

	BufferContainer.m_ContainerInfo.m_vAttributes.clear();

	for(size_t i = 0; i < pCommand->m_AttrCount; ++i)
	{
		BufferContainer.m_ContainerInfo.m_vAttributes.push_back(pCommand->m_pAttributes[i]);
	}

	BufferContainer.m_ContainerInfo.m_Stride = pCommand->m_Stride;
	BufferContainer.m_ContainerInfo.m_VertBufferBindingIndex = pCommand->m_VertBufferBindingIndex;
}

void CCommandProcessorFragment_OpenGL2::Cmd_DeleteBufferContainer(const CCommandBuffer::SCommand_DeleteBufferContainer *pCommand)
{
	if(static_cast<size_t>(pCommand->m_BufferContainerIndex) >= m_vBufferContainers.size())
		return;
	SBufferContainer &BufferContainer = m_vBufferContainers[pCommand->m_BufferContainerIndex];

	if(pCommand->m_DestroyAllBO)
		DeleteBufferObject(BufferContainer.m_ContainerInfo.m_VertBufferBindingIndex);

	BufferContainer.m_ContainerInfo.m_vAttributes.clear();
	BufferContainer.m_ContainerInfo.m_VertBufferBindingIndex = -1;
}

void CCommandProcessorFragment_OpenGL2::Cmd_IndicesRequiredNumNotify(const CCommandBuffer::SCommand_IndicesRequiredNumNotify *pCommand)
{
}

void CCommandProcessorFragment_OpenGL2::Cmd_RenderBorderTile(const CCommandBuffer::SCommand_RenderBorderTile *pCommand)
{
	int Index = pCommand->m_BufferContainerIndex;
	// if space not there return
	if((size_t)Index >= m_vBufferContainers.size())
		return;

	SBufferContainer &BufferContainer = m_vBufferContainers[Index];
	const int BufferIndex = BufferContainer.m_ContainerInfo.m_VertBufferBindingIndex;
	if(static_cast<size_t>(BufferIndex) >= m_vBufferObjectIndices.size() ||
		m_vBufferObjectIndices[BufferIndex].m_BufferObjectId == 0 || BufferContainer.m_ContainerInfo.m_vAttributes.empty())
		return;
	SBufferObject &BufferObject = m_vBufferObjectIndices[BufferIndex];

	CGLSLTileProgram *pProgram = NULL;
	if(IsTexturedState(pCommand->m_State))
		pProgram = m_pBorderTileProgramTextured;
	else
		pProgram = m_pBorderTileProgram;
	UseProgram(pProgram);

	SetState(pCommand->m_State, pProgram, true);
	pProgram->SetUniformVec4(pProgram->m_LocColor, 1, (float *)&pCommand->m_Color);

	pProgram->SetUniformVec2(pProgram->m_LocOffset, 1, (float *)&pCommand->m_Offset);
	pProgram->SetUniformVec2(pProgram->m_LocScale, 1, (float *)&pCommand->m_Scale);

	bool IsTextured = BufferContainer.m_ContainerInfo.m_vAttributes.size() == 2;

	glBindBuffer(GL_ARRAY_BUFFER, BufferObject.m_BufferObjectId);

	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 2, GL_FLOAT, false, BufferContainer.m_ContainerInfo.m_Stride, BufferContainer.m_ContainerInfo.m_vAttributes[0].m_pOffset);
	if(IsTextured)
	{
		glEnableVertexAttribArray(1);
		glVertexAttribIPointer(1, 4, GL_UNSIGNED_BYTE, BufferContainer.m_ContainerInfo.m_Stride, BufferContainer.m_ContainerInfo.m_vAttributes[1].m_pOffset);
	}

	size_t RealDrawCount = pCommand->m_DrawNum * 4;
	GLint RealOffset = (GLint)((((size_t)(uintptr_t)(pCommand->m_pIndicesOffset)) / (6 * sizeof(unsigned int))) * 4);
	glDrawArrays(GL_QUADS, RealOffset, RealDrawCount);

	glDisableVertexAttribArray(0);
	if(IsTextured)
		glDisableVertexAttribArray(1);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	glUseProgram(0);
}

void CCommandProcessorFragment_OpenGL2::Cmd_RenderTileLayer(const CCommandBuffer::SCommand_RenderTileLayer *pCommand)
{
	int Index = pCommand->m_BufferContainerIndex;
	// if space not there return
	if((size_t)Index >= m_vBufferContainers.size())
		return;

	SBufferContainer &BufferContainer = m_vBufferContainers[Index];
	const int BufferIndex = BufferContainer.m_ContainerInfo.m_VertBufferBindingIndex;
	if(static_cast<size_t>(BufferIndex) >= m_vBufferObjectIndices.size() ||
		m_vBufferObjectIndices[BufferIndex].m_BufferObjectId == 0 || BufferContainer.m_ContainerInfo.m_vAttributes.empty())
		return;
	SBufferObject &BufferObject = m_vBufferObjectIndices[BufferIndex];

	if(pCommand->m_IndicesDrawNum == 0)
	{
		return; // nothing to draw
	}

	CGLSLTileProgram *pProgram = NULL;
	if(IsTexturedState(pCommand->m_State))
	{
		pProgram = m_pTileProgramTextured;
	}
	else
	{
		pProgram = m_pTileProgram;
	}

	UseProgram(pProgram);

	SetState(pCommand->m_State, pProgram, true);
	pProgram->SetUniformVec4(pProgram->m_LocColor, 1, (float *)&pCommand->m_Color);

	bool IsTextured = BufferContainer.m_ContainerInfo.m_vAttributes.size() == 2;

	glBindBuffer(GL_ARRAY_BUFFER, BufferObject.m_BufferObjectId);

	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 2, GL_FLOAT, false, BufferContainer.m_ContainerInfo.m_Stride, BufferContainer.m_ContainerInfo.m_vAttributes[0].m_pOffset);
	if(IsTextured)
	{
		glEnableVertexAttribArray(1);
		glVertexAttribIPointer(1, 4, GL_UNSIGNED_BYTE, BufferContainer.m_ContainerInfo.m_Stride, BufferContainer.m_ContainerInfo.m_vAttributes[1].m_pOffset);
	}

	for(int i = 0; i < pCommand->m_IndicesDrawNum; ++i)
	{
		size_t RealDrawCount = (pCommand->m_pDrawCount[i] / 6) * 4;
		GLint RealOffset = (GLint)((((size_t)(uintptr_t)(pCommand->m_pIndicesOffsets[i])) / (6 * sizeof(unsigned int))) * 4);
		glDrawArrays(GL_QUADS, RealOffset, RealDrawCount);
	}

	glDisableVertexAttribArray(0);
	if(IsTextured)
		glDisableVertexAttribArray(1);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	glUseProgram(0);
}

#undef BACKEND_GL_MODERN_API

#endif

#endif
