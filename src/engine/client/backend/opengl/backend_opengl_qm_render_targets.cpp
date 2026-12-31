#include "backend_opengl.h"

#include <base/detect.h>

#include <engine/client/backend/screenshot_image.h>
#include <engine/graphics.h>
#if defined(CONF_VIDEORECORDER) && !defined(BACKEND_NO_SDL)
#include <engine/shared/video.h>
#endif

#if defined(BACKEND_AS_OPENGL_ES) || !defined(CONF_BACKEND_OPENGL_ES)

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

void CCommandProcessorFragment_OpenGL::Cmd_RenderTarget_Create(const CCommandBuffer::SCommand_RenderTarget_Create *pCommand)
{
	if(m_RenderTargetActive && m_ActiveRenderTargetId == pCommand->m_TargetId)
		return;

	class COperations final : public opengl_render_target::IOperations
	{
		bool m_SeparateBindings;

	public:
		GLenum m_Status = 0;
		bool m_FramebufferChecked = false;
		bool m_MultisampleFailed = false;
		GLenum m_MultisampleStatus = 0;
		explicit COperations(bool SeparateBindings) :
			m_SeparateBindings(SeparateBindings) {}
		opengl_render_target::SBindings GetBindings() noexcept override
		{
			GLint Draw = 0, Read = 0, Texture = 0, Renderbuffer = 0;
			if(m_SeparateBindings)
			{
				glGetIntegerv(GL_RENDERBUFFER_BINDING, &Renderbuffer);
				glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &Draw);
				glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &Read);
			}
			else
			{
				glGetIntegerv(GL_FRAMEBUFFER_BINDING, &Draw);
				Read = Draw;
			}
			glGetIntegerv(GL_TEXTURE_BINDING_2D, &Texture);
			return {static_cast<TWGLuint>(Draw), static_cast<TWGLuint>(Read), static_cast<TWGLuint>(Texture), static_cast<TWGLuint>(Renderbuffer)};
		}
		TWGLuint CreateTexture(int Width, int Height) noexcept override
		{
			TWGLuint Texture = 0;
			glGenTextures(1, &Texture);
			if(Texture == 0)
				return 0;
			glBindTexture(GL_TEXTURE_2D, Texture);
#if defined(BACKEND_AS_OPENGL_ES)
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, Width, Height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
#else
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, Width, Height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
#endif
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			return Texture;
		}
		TWGLuint CreateFramebuffer(TWGLuint Texture) noexcept override
		{
			TWGLuint Framebuffer = 0;
			glGenFramebuffers(1, &Framebuffer);
			if(Framebuffer == 0)
				return 0;
			glBindFramebuffer(GL_FRAMEBUFFER, Framebuffer);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, Texture, 0);
			return Framebuffer;
		}
		TWGLuint CreateDepthRenderbuffer(int Width, int Height) noexcept override
		{
			if(!m_SeparateBindings)
				return 0;
			TWGLuint Renderbuffer = 0;
			glGenRenderbuffers(1, &Renderbuffer);
			if(Renderbuffer == 0)
				return 0;
			glBindRenderbuffer(GL_RENDERBUFFER, Renderbuffer);
#if defined(BACKEND_AS_OPENGL_ES) && !defined(CONF_BACKEND_OPENGL_ES3)
			glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, Width, Height);
#else
			glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, Width, Height);
#endif
			glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, Renderbuffer);
			return Renderbuffer;
		}
		bool IsFramebufferComplete() noexcept override
		{
			m_FramebufferChecked = true;
			m_Status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
			return m_Status == GL_FRAMEBUFFER_COMPLETE;
		}
		void RestoreBindings(const opengl_render_target::SBindings &Bindings) noexcept override
		{
			if(m_SeparateBindings)
			{
				glBindRenderbuffer(GL_RENDERBUFFER, Bindings.m_Renderbuffer);
				glBindFramebuffer(GL_DRAW_FRAMEBUFFER, Bindings.m_DrawFramebuffer);
				glBindFramebuffer(GL_READ_FRAMEBUFFER, Bindings.m_ReadFramebuffer);
			}
			else
				glBindFramebuffer(GL_FRAMEBUFFER, Bindings.m_DrawFramebuffer);
			glBindTexture(GL_TEXTURE_2D, Bindings.m_Texture);
		}
		bool CreateMultisample(opengl_render_target::STarget &Target, int Samples) noexcept override
		{
			m_MultisampleFailed = true;
			if(!m_SeparateBindings)
				return false;
			glGenFramebuffers(1, &Target.m_MultisampleFramebuffer);
			glGenRenderbuffers(1, &Target.m_MultisampleRenderbuffer);
			if(Target.m_MultisampleFramebuffer == 0 || Target.m_MultisampleRenderbuffer == 0)
				return false;
			glBindRenderbuffer(GL_RENDERBUFFER, Target.m_MultisampleRenderbuffer);
			glRenderbufferStorageMultisample(GL_RENDERBUFFER, Samples, GL_RGBA8, Target.m_Width, Target.m_Height);
			glBindFramebuffer(GL_FRAMEBUFFER, Target.m_MultisampleFramebuffer);
			glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, Target.m_MultisampleRenderbuffer);
			if(Target.m_HasDepth)
			{
				glGenRenderbuffers(1, &Target.m_MultisampleDepthRenderbuffer);
				if(Target.m_MultisampleDepthRenderbuffer == 0)
					return false;
				glBindRenderbuffer(GL_RENDERBUFFER, Target.m_MultisampleDepthRenderbuffer);
#if defined(BACKEND_AS_OPENGL_ES) && !defined(CONF_BACKEND_OPENGL_ES3)
				glRenderbufferStorageMultisample(GL_RENDERBUFFER, Samples, GL_DEPTH_COMPONENT16, Target.m_Width, Target.m_Height);
#else
				glRenderbufferStorageMultisample(GL_RENDERBUFFER, Samples, GL_DEPTH_COMPONENT24, Target.m_Width, Target.m_Height);
#endif
				glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, Target.m_MultisampleDepthRenderbuffer);
			}
			m_MultisampleStatus = glCheckFramebufferStatus(GL_FRAMEBUFFER);
			m_MultisampleFailed = m_MultisampleStatus != GL_FRAMEBUFFER_COMPLETE;
			return !m_MultisampleFailed;
		}
		void DeleteRenderbuffer(TWGLuint Renderbuffer) noexcept override { glDeleteRenderbuffers(1, &Renderbuffer); }
		void DeleteFramebuffer(TWGLuint Framebuffer) noexcept override { glDeleteFramebuffers(1, &Framebuffer); }
		void DeleteTexture(TWGLuint Texture) noexcept override { glDeleteTextures(1, &Texture); }
	};

	// 创建可能替换同一目标的旧附件，导致 0 号单元缓存的 GL 对象名失效。
	m_aSampledTextures[0] = {};
	COperations Operations(IsNewApi());
	if(!opengl_render_target::Create(m_vRenderTargets, pCommand->m_TargetId, pCommand->m_Width, pCommand->m_Height, Operations, pCommand->m_SampleCount, pCommand->m_WithDepth) &&
		Operations.m_FramebufferChecked && Operations.m_Status != GL_FRAMEBUFFER_COMPLETE)
		dbg_msg("opengl", "render target %d incomplete: 0x%x", pCommand->m_TargetId, Operations.m_Status);
	if(Operations.m_MultisampleFailed)
		dbg_msg("opengl", "multisample render target %d incomplete: 0x%x; falling back to single sample", pCommand->m_TargetId, Operations.m_MultisampleStatus);
}

void CCommandProcessorFragment_OpenGL::Cmd_RenderTarget_Destroy(const CCommandBuffer::SCommand_RenderTarget_Destroy *pCommand)
{
	if(pCommand->m_TargetId < 0 || (size_t)pCommand->m_TargetId >= m_vRenderTargets.size())
		return;
	SOpenGLRenderTarget &Target = m_vRenderTargets[pCommand->m_TargetId];
	if(Target.m_MultisampleFramebuffer != 0)
		glDeleteFramebuffers(1, &Target.m_MultisampleFramebuffer);
	if(Target.m_MultisampleRenderbuffer != 0)
		glDeleteRenderbuffers(1, &Target.m_MultisampleRenderbuffer);
	if(Target.m_MultisampleDepthRenderbuffer != 0)
		glDeleteRenderbuffers(1, &Target.m_MultisampleDepthRenderbuffer);
	if(Target.m_Framebuffer != 0)
		glDeleteFramebuffers(1, &Target.m_Framebuffer);
	if(Target.m_DepthRenderbuffer != 0)
		glDeleteRenderbuffers(1, &Target.m_DepthRenderbuffer);
	if(Target.m_Texture != 0)
	{
		if(m_aSampledTextures[0].m_Texture == Target.m_Texture)
			m_aSampledTextures[0] = {};
		glDeleteTextures(1, &Target.m_Texture);
	}
	Target = SOpenGLRenderTarget{};
}

void CCommandProcessorFragment_OpenGL::DestroyBackbufferCaptureResolveTarget()
{
	if(m_BackbufferResolve.m_Framebuffer != 0)
		glDeleteFramebuffers(1, &m_BackbufferResolve.m_Framebuffer);
	if(m_BackbufferResolve.m_Texture != 0)
	{
		glDeleteTextures(1, &m_BackbufferResolve.m_Texture);
		if(m_pTextureMemoryUsage)
			m_pTextureMemoryUsage->fetch_sub(static_cast<uint64_t>(m_BackbufferResolve.m_Width) * m_BackbufferResolve.m_Height * 4, std::memory_order_relaxed);
	}
	m_BackbufferResolve = {};
}

opengl_render_target::SWindowState CCommandProcessorFragment_OpenGL::ReadWindowState()
{
	opengl_render_target::SWindowState Window;
	glGetIntegerv(GL_FRAMEBUFFER_BINDING, &Window.m_DrawFramebuffer);
	if(IsNewApi())
		glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &Window.m_ReadFramebuffer);
	else
		Window.m_ReadFramebuffer = Window.m_DrawFramebuffer;
	glGetIntegerv(GL_VIEWPORT, Window.m_aViewport.data());
	return Window;
}

void CCommandProcessorFragment_OpenGL::RestoreFramebuffers(const opengl_render_target::SWindowState &Window)
{
	if(Window.m_ReadFramebuffer == Window.m_DrawFramebuffer)
		glBindFramebuffer(GL_FRAMEBUFFER, Window.m_DrawFramebuffer);
	else
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, Window.m_ReadFramebuffer);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, Window.m_DrawFramebuffer);
	}
}

void CCommandProcessorFragment_OpenGL::Cmd_RenderTarget_Begin(const CCommandBuffer::SCommand_RenderTarget_Begin *pCommand)
{
	if(pCommand->m_TargetId < 0)
		return;
	if(m_ActiveRenderTargetId >= 0)
	{
		dbg_msg("opengl", "nested render target begin ignored");
		return;
	}

	m_ActiveRenderTargetId = pCommand->m_TargetId;
	const auto TargetId = static_cast<size_t>(pCommand->m_TargetId);
	if(TargetId >= m_vRenderTargets.size() || m_vRenderTargets[TargetId].m_Framebuffer == 0)
	{
		// 前端已排队后续离屏绘制。保留 Begin/End 配对，屏蔽这段命令对当前帧缓冲的颜色写入。
		glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
		return;
	}
	const SOpenGLRenderTarget &Target = m_vRenderTargets[TargetId];

	m_OffscreenState.Begin([this] { return ReadWindowState(); });
	m_RenderTargetActive = true;
	m_TargetClipSpace = pCommand->m_ClipSpace;
	glBindFramebuffer(GL_FRAMEBUFFER, Target.m_SampleCount > 1 && Target.m_MultisampleFramebuffer != 0 ? Target.m_MultisampleFramebuffer : Target.m_Framebuffer);
	glViewport(0, 0, Target.m_Width, Target.m_Height);
	glDisable(GL_SCISSOR_TEST);
	m_LastClipEnable = false;
	if(m_GaussianBlurProgramValid && CCommandBuffer::CanOverwriteWithFilter(*pCommand, m_vRenderTargets))
		return;
	m_OffscreenState.BeforeClear([](float *pColor) { glGetFloatv(GL_COLOR_CLEAR_VALUE, pColor); });
	glClearColor(pCommand->m_ClearColor.r, pCommand->m_ClearColor.g, pCommand->m_ClearColor.b, pCommand->m_ClearColor.a);
	if(Target.m_HasDepth)
	{
		glDepthMask(GL_TRUE);
		glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		glDepthMask(GL_FALSE);
	}
	else if(Target.m_SampleCount == 1 && pCommand->HasFilterArea(Target.m_Width, Target.m_Height))
	{
		const auto &Rect = pCommand->m_FilterArea;
		glEnable(GL_SCISSOR_TEST);
		SetScissor(Rect.m_X0, Rect.m_Y0, Rect.m_X1 - Rect.m_X0, Rect.m_Y1 - Rect.m_Y0);
		glClear(GL_COLOR_BUFFER_BIT);
		glDisable(GL_SCISSOR_TEST);
	}
	else
	{
		glClear(GL_COLOR_BUFFER_BIT);
	}
}

void CCommandProcessorFragment_OpenGL::Cmd_RenderTarget_End(const CCommandBuffer::SCommand_RenderTarget_End *pCommand)
{
	if(m_ActiveRenderTargetId < 0)
		return;
	if(m_RenderTargetActive)
	{
		const auto TargetId = static_cast<size_t>(m_ActiveRenderTargetId);
		if(TargetId < m_vRenderTargets.size())
		{
			opengl_render_target::ResolveMultisample(
				m_vRenderTargets[TargetId], m_LastClipEnable, [] { glDisable(GL_SCISSOR_TEST); },
				[](TWGLuint ReadFramebuffer, TWGLuint DrawFramebuffer, int Width, int Height) {
					glBindFramebuffer(GL_READ_FRAMEBUFFER, ReadFramebuffer);
					glBindFramebuffer(GL_DRAW_FRAMEBUFFER, DrawFramebuffer);
					glBlitFramebuffer(0, 0, Width, Height, 0, 0, Width, Height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
				});
		}
		if(CCommandBuffer::ContinuesOffscreen(*pCommand, m_vRenderTargets, [](const SOpenGLRenderTarget &Next) { return Next.m_Framebuffer != 0; }))
		{
			m_RenderTargetActive = false;
			m_ActiveRenderTargetId = -1;
			return;
		}
		m_OffscreenState.End(
			[](const opengl_render_target::SWindowState &Window) {
				RestoreFramebuffers(Window);
				const auto &Viewport = Window.m_aViewport;
				glViewport(Viewport[0], Viewport[1], Viewport[2], Viewport[3]);
			},
			[](const std::array<float, 4> &Color) { glClearColor(Color[0], Color[1], Color[2], Color[3]); });
		m_RenderTargetActive = false;
	}
	else
	{
		// OpenGL 后端的普通绘制使用默认的四通道颜色写入。
		glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	}
	if(pCommand->m_State.m_ClipEnable)
	{
		SetClipRect(pCommand->m_State);
		glEnable(GL_SCISSOR_TEST);
	}
	else
		glDisable(GL_SCISSOR_TEST);
	m_LastClipEnable = pCommand->m_State.m_ClipEnable;
	m_ActiveRenderTargetId = -1;
}

void CCommandProcessorFragment_OpenGL::Cmd_RenderTarget_Draw(const CCommandBuffer::SCommand_RenderTarget_Draw *pCommand)
{
	if(pCommand->m_TargetId < 0 || (size_t)pCommand->m_TargetId >= m_vRenderTargets.size())
		return;
	const SOpenGLRenderTarget &Target = m_vRenderTargets[pCommand->m_TargetId];
	if(Target.m_Texture == 0 || pCommand->m_pVertices == nullptr || pCommand->m_PrimCount == 0)
		return;

	SetState(pCommand->m_State);
	// Render-target textures are allocated without mipmaps. Clear any sampler
	// inherited from the previous draw before sampling the target.
	if(IsNewApi())
	{
		glActiveTexture(GL_TEXTURE0);
		glBindSampler(0, 0);
	}

	glEnable(GL_TEXTURE_2D);
	glBindTexture(GL_TEXTURE_2D, Target.m_Texture);

#ifndef BACKEND_GL_MODERN_API
	glVertexPointer(2, GL_FLOAT, sizeof(CCommandBuffer::SVertex), (char *)pCommand->m_pVertices);
	glTexCoordPointer(2, GL_FLOAT, sizeof(CCommandBuffer::SVertex), (char *)pCommand->m_pVertices + sizeof(float) * 2);
	glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(CCommandBuffer::SVertex), (char *)pCommand->m_pVertices + sizeof(float) * 4);
	glEnableClientState(GL_VERTEX_ARRAY);
	glEnableClientState(GL_TEXTURE_COORD_ARRAY);
	glEnableClientState(GL_COLOR_ARRAY);
	glDrawArrays(GL_QUADS, 0, pCommand->m_PrimCount * 4);

	// 离屏纹理回绘也必须清理数组状态，不能泄漏给后续地图绘制。
	glDisableClientState(GL_VERTEX_ARRAY);
	glDisableClientState(GL_TEXTURE_COORD_ARRAY);
	glDisableClientState(GL_COLOR_ARRAY);
#endif
}

void CCommandProcessorFragment_OpenGL::AbortReadbacks() noexcept
{
	// 这里可能已经没有 GL 上下文，先解除 CPU 借用；驱动对象在窗口解绑前统一回收。
	m_TargetReadbacks.Cancel();
}

bool CCommandProcessorFragment_OpenGL::ReserveReadbackPbo(SReadbackPbo &Buffer, size_t Bytes, CPixelPackScope &Pack)
{
	if(!m_PboMapSupported || !Bytes || Bytes > static_cast<size_t>(std::numeric_limits<GLint>::max()))
		return false;
	if(!Buffer.m_Pbo)
		glGenBuffers(1, &Buffer.m_Pbo);
	if(!Buffer.m_Pbo)
		return false;
	Pack.Bind(Buffer.m_Pbo);
	if(Buffer.m_Capacity >= Bytes)
		return true;
	glBufferData(GL_PIXEL_PACK_BUFFER, Bytes, nullptr, GL_STREAM_READ);
	GLint Allocated = 0;
	glGetBufferParameteriv(GL_PIXEL_PACK_BUFFER, GL_BUFFER_SIZE, &Allocated);
	const size_t Capacity = Allocated > 0 ? static_cast<size_t>(Allocated) : 0;
	if(m_pReadbackMemoryUsage)
	{
		if(Capacity >= Buffer.m_Capacity)
			m_pReadbackMemoryUsage->fetch_add(Capacity - Buffer.m_Capacity, std::memory_order_relaxed);
		else
			m_pReadbackMemoryUsage->fetch_sub(Buffer.m_Capacity - Capacity, std::memory_order_relaxed);
	}
	Buffer.m_Capacity = Capacity;
	return Capacity >= Bytes;
}

void CCommandProcessorFragment_OpenGL::ReleaseReadbackPbo(SReadbackPbo &Buffer)
{
	if(Buffer.m_pFence)
		glDeleteSync(static_cast<GLsync>(Buffer.m_pFence));
	if(Buffer.m_Pbo)
		glDeleteBuffers(1, &Buffer.m_Pbo);
	if(m_pReadbackMemoryUsage && Buffer.m_Capacity)
		m_pReadbackMemoryUsage->fetch_sub(Buffer.m_Capacity, std::memory_order_relaxed);
	Buffer = {};
}

bool CCommandProcessorFragment_OpenGL::CopyReadbackPbo(const SReadbackPbo &Buffer, uint8_t *pDestination, const readback_image::SRgbaLayout &Layout)
{
	if(!Buffer.m_Pbo || Layout.m_SourceBytes > Buffer.m_Capacity)
		return false;
	GLint Previous = 0;
	glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &Previous);
	glBindBuffer(GL_PIXEL_PACK_BUFFER, Buffer.m_Pbo);
	bool Copied = false;
	if(const auto *pMapped = static_cast<const uint8_t *>(glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, Layout.m_SourceBytes, GL_MAP_READ_BIT)))
	{
		// 从映射顺序读取，直接写入输出倒序行，无需整图拷贝后再逐行互换。
		readback_image::CopyRgbaRows(pDestination, pMapped, Layout, readback_image::EChannels::RGBA, screenshot_image::ERowOrder::BOTTOM_UP);
		Copied = glUnmapBuffer(GL_PIXEL_PACK_BUFFER) == GL_TRUE;
	}
	glBindBuffer(GL_PIXEL_PACK_BUFFER, Previous);
	return Copied;
}

void CCommandProcessorFragment_OpenGL::FinishReadbackPbo(TTargetReadbacks::SSlot &Slot, bool Wait)
{
	if(!Slot.m_Request.Pending())
		return;
	auto &Buffer = Slot.m_Buffer;
	if(Buffer.m_pFence)
	{
		auto *const pFence = static_cast<GLsync>(Buffer.m_pFence);
		// 正常换帧只轮询。显式结算或复用槽位时才允许映射等待尚未结束的传输。
		if(!Wait)
		{
			const GLenum Result = glClientWaitSync(pFence, 0, 0);
			if(Result != GL_ALREADY_SIGNALED && Result != GL_CONDITION_SATISFIED)
				return;
		}
		glDeleteSync(pFence);
		Buffer.m_pFence = nullptr;
	}
	else if(!Wait)
		return;
	Slot.m_Request.Resolve([&](CImageInfo &Image, uint32_t Width, uint32_t Height, uint64_t RowPitch) {
		readback_image::SRgbaLayout Layout;
		if(!readback_image::GetRgbaLayout(Width, Height, RowPitch, Buffer.m_Capacity, Layout))
			return false;
		return screenshot_image::CaptureRgba(Image, Width, Height, screenshot_image::ERowOrder::TOP_DOWN, [&](uint8_t *pPixels, size_t) { return CopyReadbackPbo(Buffer, pPixels, Layout); }, std::malloc, screenshot_image::EAlphaMode::PRESERVE);
	});
}

void CCommandProcessorFragment_OpenGL::ReleaseReadbacks()
{
	if(m_PixelWindowActive)
		m_TargetReadbacks.ForPending([this](auto &Slot) { FinishReadbackPbo(Slot, true); });
	m_TargetReadbacks.Reset([this](auto &Buffer) { ReleaseReadbackPbo(Buffer); });
	ReleaseReadbackPbo(m_WindowPbo);
	m_WindowReadbackSize = {};
}

void CCommandProcessorFragment_OpenGL::AdvanceReadbacks()
{
	++m_ResourceFrame;
	m_TargetReadbacks.ForPending([this](auto &Slot) { FinishReadbackPbo(Slot, false); });
	if((m_ResourceFrame & 15) == 0)
	{
		m_TargetReadbacks.Trim(m_ResourceFrame, [this](auto &Buffer) { ReleaseReadbackPbo(Buffer); });
		if(m_WindowPbo.m_Pbo && m_ResourceFrame - m_LastWindowReadback > 600)
			ReleaseReadbackPbo(m_WindowPbo);
		if(m_BackbufferResolve.m_Texture && m_ResolveBudget.Idle(m_ResourceFrame))
			DestroyBackbufferCaptureResolveTarget();
	}
	m_WindowReadbackSize = {};
#if defined(CONF_VIDEORECORDER) && !defined(BACKEND_NO_SDL)
	// 窗口录像在 SDL 交换前从后缓冲发出复制，交换结束后再映射，避免重新读取前缓冲。
	const auto *pVideo = IVideo::Current();
	if(!pVideo || !pVideo->NeedsPresentedImage() || !m_PboMapSupported || m_RenderTargetActive)
		return;
	readback_image::SRgbaLayout Layout;
	if(!readback_image::GetRgbaLayout(m_CanvasWidth, m_CanvasHeight, static_cast<uint64_t>(m_CanvasWidth) * 4,
		   std::numeric_limits<uint64_t>::max(), Layout))
		return;
	CPixelPackScope Pack(*this, EPixelSource::BACKBUFFER, true);
	if(!ReserveReadbackPbo(m_WindowPbo, Layout.m_DataBytes, Pack))
		return;
	(void)glGetError();
	glReadPixels(m_ViewportX, m_ViewportY, m_CanvasWidth, m_CanvasHeight, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
	if(glGetError() == GL_NO_ERROR)
	{
		m_LastWindowReadback = m_ResourceFrame;
		m_WindowReadbackSize = ivec2(static_cast<int>(m_CanvasWidth), static_cast<int>(m_CanvasHeight));
	}
#endif
}

void CCommandProcessorFragment_OpenGL::Cmd_RenderTarget_Readback(const CCommandBuffer::SCommand_RenderTarget_Readback *pCommand)
{
	const bool Deferred = pCommand->m_pCompletion != nullptr;
	CGraphicsReadbackCompletion Completion(pCommand->m_pImage, std::exchange(pCommand->m_pCompletion, nullptr));
	auto &Slot = m_TargetReadbacks.Next();
	FinishReadbackPbo(Slot, true);
	if(!m_PixelWindowActive || pCommand->m_TargetId < 0 || static_cast<size_t>(pCommand->m_TargetId) >= m_vRenderTargets.size() || !pCommand->m_pImage)
		return;
	const auto &Target = m_vRenderTargets[pCommand->m_TargetId];
	if(!Target.m_Framebuffer || Target.m_Width <= 0 || Target.m_Height <= 0)
		return;
	uint32_t Width, Height;
	if(!pCommand->ResolveExtent(Target.m_Width, Target.m_Height, Width, Height))
		return;
	readback_image::SRgbaLayout Layout;
	if(!readback_image::GetRgbaLayout(Width, Height, static_cast<uint64_t>(Width) * 4, std::numeric_limits<uint64_t>::max(), Layout))
		return;

	// 新接口只切换读帧缓冲，避免破坏已有的独立绘制绑定。
	const GLenum Binding = IsNewApi() ? GL_READ_FRAMEBUFFER : GL_FRAMEBUFFER;
	GLint PreviousFramebuffer = 0;
	glGetIntegerv(IsNewApi() ? GL_READ_FRAMEBUFFER_BINDING : GL_FRAMEBUFFER_BINDING, &PreviousFramebuffer);
	glBindFramebuffer(Binding, Target.m_Framebuffer);
	CPixelPackScope Pack(*this, EPixelSource::ATTACHMENT, true);
	const auto Read = [&](void *pPixels) {
		(void)glGetError();
		glReadPixels(0, Target.m_Height - static_cast<int>(Height), Width, Height, GL_RGBA, GL_UNSIGNED_BYTE, pPixels);
		return glGetError() == GL_NO_ERROR;
	};
	m_TargetReadbacks.ReuseStorage(Slot, Layout.m_DataBytes);
	if(Deferred && ReserveReadbackPbo(Slot.m_Buffer, Layout.m_DataBytes, Pack) && Read(nullptr))
	{
		if(m_AsyncPixelSamples)
			Slot.m_Buffer.m_pFence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
		Slot.m_LastFrame = m_ResourceFrame;
		Slot.m_Request.Record(std::move(Completion), Width, Height, false, Layout.m_RowPitch);
	}
	else
	{
		Pack.Bind(0);
		screenshot_image::CaptureRgba(*pCommand->m_pImage, Width, Height, screenshot_image::ERowOrder::BOTTOM_UP, [&](uint8_t *pPixels, size_t) { return Read(pPixels); }, std::malloc, screenshot_image::EAlphaMode::PRESERVE);
	}
	glBindFramebuffer(Binding, PreviousFramebuffer);
}

void CCommandProcessorFragment_OpenGL::Cmd_RenderTarget_ReadbackFlush(const CCommandBuffer::SCommand_RenderTarget_ReadbackFlush *pCommand)
{
	(void)pCommand;
	m_TargetReadbacks.ForPending([this](auto &Slot) { FinishReadbackPbo(Slot, true); });
}

#endif
