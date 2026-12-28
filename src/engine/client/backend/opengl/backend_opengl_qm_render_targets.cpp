#include "backend_opengl.h"

#include <base/detect.h>

#include <engine/client/backend/screenshot_image.h>
#include <engine/graphics.h>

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

	// render target 会临时改写绘制目标和视口，结束时必须恢复，否则后续 UI 坐标会错位。
	glGetIntegerv(GL_FRAMEBUFFER_BINDING, &m_RenderTargetPreviousFramebuffer);
	glGetIntegerv(GL_VIEWPORT, m_aRenderTargetPreviousViewport);
	glGetFloatv(GL_COLOR_CLEAR_VALUE, m_aRenderTargetPreviousClearColor);
	m_RenderTargetActive = true;
	glBindFramebuffer(GL_FRAMEBUFFER, Target.m_SampleCount > 1 && Target.m_MultisampleFramebuffer != 0 ? Target.m_MultisampleFramebuffer : Target.m_Framebuffer);
	glViewport(0, 0, Target.m_Width, Target.m_Height);
	glDisable(GL_SCISSOR_TEST);
	m_LastClipEnable = false;
	glClearColor(pCommand->m_ClearColor.r, pCommand->m_ClearColor.g, pCommand->m_ClearColor.b, pCommand->m_ClearColor.a);
	if(Target.m_HasDepth)
	{
		glDepthMask(GL_TRUE);
		glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		glDepthMask(GL_FALSE);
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
		glBindFramebuffer(GL_FRAMEBUFFER, m_RenderTargetPreviousFramebuffer);
		glViewport(m_aRenderTargetPreviousViewport[0], m_aRenderTargetPreviousViewport[1], m_aRenderTargetPreviousViewport[2], m_aRenderTargetPreviousViewport[3]);
		m_RenderTargetActive = false;
		glClearColor(m_aRenderTargetPreviousClearColor[0], m_aRenderTargetPreviousClearColor[1], m_aRenderTargetPreviousClearColor[2], m_aRenderTargetPreviousClearColor[3]);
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
	if(Target.m_Texture == 0 || pCommand->m_W <= 0.0f || pCommand->m_H <= 0.0f || pCommand->m_pVertices == nullptr || pCommand->m_PrimCount == 0)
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
	m_PendingReadback.Abort();
	m_ReadbackPboPendingSize = 0;
}

void CCommandProcessorFragment_OpenGL::FinishPendingReadbackPbo()
{
	if(!m_PendingReadback)
		return;
	// 先取走在途所有权；后续失败也必须点亮信号，不能留下悬空等待。
	auto Completion = std::move(m_PendingReadback);
	const TWGLuint PendingPbo = m_aReadbackPbos[m_ReadbackPboFlip ^ 1];
	auto *pImage = Completion.Image();
	const size_t PendingSize = std::exchange(m_ReadbackPboPendingSize, 0);
	if(pImage == nullptr)
		return;
	const size_t Width = pImage->m_Width, Height = pImage->m_Height;
	const auto CopyMapped = [&](uint8_t *pData, size_t DataSize) {
		if(DataSize > PendingSize)
			return false;
		GLint PreviousPixelBuffer = 0;
		glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &PreviousPixelBuffer);
		glBindBuffer(GL_PIXEL_PACK_BUFFER, PendingPbo);
		void *pMapped = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, PendingSize, GL_MAP_READ_BIT);
		bool Copied = false;
		if(pMapped != nullptr)
		{
			mem_copy(pData, pMapped, DataSize);
			Copied = glUnmapBuffer(GL_PIXEL_PACK_BUFFER) == GL_TRUE;
		}
		glBindBuffer(GL_PIXEL_PACK_BUFFER, PreviousPixelBuffer);
		return Copied;
	};
	screenshot_image::CaptureRgba(*pImage, Width, Height, screenshot_image::ERowOrder::BOTTOM_UP,
		CopyMapped, std::malloc, screenshot_image::EAlphaMode::PRESERVE);
}

void CCommandProcessorFragment_OpenGL::Cmd_RenderTarget_Readback(const CCommandBuffer::SCommand_RenderTarget_Readback *pCommand)
{
	CGraphicsReadbackCompletion Completion(pCommand->m_pImage, std::exchange(pCommand->m_pCompletion, nullptr));
	// 新请求即使非法，也要先完成上一笔 PBO，保持在途请求的结算顺序。
	FinishPendingReadbackPbo();
	if(pCommand->m_TargetId < 0 || (size_t)pCommand->m_TargetId >= m_vRenderTargets.size() || pCommand->m_pImage == nullptr)
		return;

	const SOpenGLRenderTarget &Target = m_vRenderTargets[pCommand->m_TargetId];
	if(Target.m_Framebuffer == 0 || Target.m_Width <= 0 || Target.m_Height <= 0)
		return;

	uint32_t Width, Height;
	if(!pCommand->ResolveExtent(Target.m_Width, Target.m_Height, Width, Height))
		return;
	const int w = static_cast<int>(Width);
	const int h = static_cast<int>(Height);
	const int Bottom = Target.m_Height - h;

	// ES 直接链接函数，按后端版本判断；桌面 GL 通过 GLEW 检查运行时入口。
#if defined(BACKEND_AS_OPENGL_ES) && defined(CONF_BACKEND_OPENGL_ES3)
	constexpr bool PboSupported = true;
#elif defined(BACKEND_AS_OPENGL_ES)
	constexpr bool PboSupported = false;
#else
	const bool PboSupported = glMapBufferRange != nullptr;
#endif
	CImageInfo Dimensions;
	Dimensions.m_Width = w;
	Dimensions.m_Height = h;
	Dimensions.m_Format = CImageInfo::FORMAT_RGBA;
	size_t DataSize = 0;
	if(!Dimensions.DataSize(DataSize) || DataSize > static_cast<size_t>(std::numeric_limits<ptrdiff_t>::max()))
		return;
	const bool PboPath = PboSupported && DataSize <= static_cast<size_t>(std::numeric_limits<GLint>::max());
	const auto CaptureSynchronously = [&] {
		// 先校验/分配完整缓冲，失败时不触碰 GL 状态；离屏纹理须保留透明度。
		const auto ReadPixels = [&](uint8_t *pData, size_t) {
			GLint Alignment;
			GLint PreviousFramebuffer;
			GLint PreviousPixelBuffer = 0;
			glGetIntegerv(GL_PACK_ALIGNMENT, &Alignment);
			glGetIntegerv(GL_FRAMEBUFFER_BINDING, &PreviousFramebuffer);
			if(PboSupported)
			{
				glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &PreviousPixelBuffer);
				glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
			}
			glBindFramebuffer(GL_FRAMEBUFFER, Target.m_Framebuffer);
			glPixelStorei(GL_PACK_ALIGNMENT, 1);
			glReadPixels(0, Bottom, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pData);
			glPixelStorei(GL_PACK_ALIGNMENT, Alignment);
			glBindFramebuffer(GL_FRAMEBUFFER, PreviousFramebuffer);
			if(PboSupported)
				glBindBuffer(GL_PIXEL_PACK_BUFFER, PreviousPixelBuffer);
			return true;
		};
		screenshot_image::CaptureRgba(*pCommand->m_pImage, static_cast<size_t>(w), static_cast<size_t>(h),
			screenshot_image::ERowOrder::BOTTOM_UP, ReadPixels, std::malloc, screenshot_image::EAlphaMode::PRESERVE);
	};
	if(!PboPath)
	{
		CaptureSynchronously();
		return;
	}

	// 先结算上一笔在途 DMA（其像素在上一帧排队，此刻早已传完，map 基本不等待），
	// 再把本次读回排进另一个 PBO——DMA 与调用方的下一帧渲染重叠。
	GLint PreviousPixelBuffer = 0;
	glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &PreviousPixelBuffer);
	if(m_aReadbackPbos[0] == 0)
		glGenBuffers(2, m_aReadbackPbos);
	const int PboIndex = m_ReadbackPboFlip;
	const TWGLuint Pbo = m_aReadbackPbos[PboIndex];
	if(Pbo == 0)
	{
		CaptureSynchronously();
		return;
	}
	// 每个 PBO 各自记录容量：两块交替使用且读回尺寸可能变化（静帧与视频混用），
	// 只扩当前这一块，另一块保持自己的容量，避免向小缓冲排队越界 DMA。
	if(DataSize > m_aReadbackPboSizes[PboIndex])
	{
		glBindBuffer(GL_PIXEL_PACK_BUFFER, Pbo);
		glBufferData(GL_PIXEL_PACK_BUFFER, DataSize, nullptr, GL_STREAM_READ);
		GLint AllocatedSize = 0;
		glGetBufferParameteriv(GL_PIXEL_PACK_BUFFER, GL_BUFFER_SIZE, &AllocatedSize);
		if(AllocatedSize < 0 || static_cast<size_t>(AllocatedSize) < DataSize)
		{
			m_aReadbackPboSizes[PboIndex] = AllocatedSize > 0 ? static_cast<size_t>(AllocatedSize) : 0;
			glBindBuffer(GL_PIXEL_PACK_BUFFER, PreviousPixelBuffer);
			CaptureSynchronously();
			return;
		}
		m_aReadbackPboSizes[PboIndex] = DataSize;
	}

	GLint Alignment = 0;
	GLint PreviousFramebuffer = 0;
	glGetIntegerv(GL_PACK_ALIGNMENT, &Alignment);
	glGetIntegerv(GL_FRAMEBUFFER_BINDING, &PreviousFramebuffer);
	glBindFramebuffer(GL_FRAMEBUFFER, Target.m_Framebuffer);
	glBindBuffer(GL_PIXEL_PACK_BUFFER, Pbo);
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	// 目标为 nullptr 时 glReadPixels 只启动 DMA 立即返回；像素由 FinishPendingReadbackPbo 拷出。
	glReadPixels(0, Bottom, w, h, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
	glBindBuffer(GL_PIXEL_PACK_BUFFER, PreviousPixelBuffer);
	glBindFramebuffer(GL_FRAMEBUFFER, PreviousFramebuffer);
	glPixelStorei(GL_PACK_ALIGNMENT, Alignment);

	// 尺寸与格式在排队时就记录（结算时只填像素），主线程据此校验。
	pCommand->m_pImage->m_Width = w;
	pCommand->m_pImage->m_Height = h;
	pCommand->m_pImage->m_Format = CImageInfo::FORMAT_RGBA;
	m_PendingReadback = std::move(Completion);
	m_ReadbackPboPendingSize = DataSize;
	m_ReadbackPboFlip ^= 1;
}

void CCommandProcessorFragment_OpenGL::Cmd_RenderTarget_ReadbackFlush(const CCommandBuffer::SCommand_RenderTarget_ReadbackFlush *pCommand)
{
	(void)pCommand;
	FinishPendingReadbackPbo();
}

#endif
