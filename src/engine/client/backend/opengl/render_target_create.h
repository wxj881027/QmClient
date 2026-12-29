#ifndef ENGINE_CLIENT_BACKEND_OPENGL_RENDER_TARGET_CREATE_H
#define ENGINE_CLIENT_BACKEND_OPENGL_RENDER_TARGET_CREATE_H

#include <engine/client/graphics_defines.h>

#include <cstddef>
#include <vector>

namespace opengl_render_target
{
	struct STarget
	{
		TWGLuint m_Framebuffer = 0;
		TWGLuint m_Texture = 0;
		int m_Width = 0;
		int m_Height = 0;
		TWGLuint m_MultisampleFramebuffer = 0;
		TWGLuint m_MultisampleRenderbuffer = 0;
		int m_SampleCount = 1;
		TWGLuint m_DepthRenderbuffer = 0;
		TWGLuint m_MultisampleDepthRenderbuffer = 0;
		bool m_HasDepth = false;

		bool CanDiscardForFilter() const { return m_SampleCount == 1 && !m_HasDepth; }

		bool CanFilterInto(const STarget &Destination) const
		{
			return m_Texture != 0 && Destination.m_Texture != 0 && m_Texture != Destination.m_Texture && Destination.m_Framebuffer != 0;
		}
	};

	struct SBindings
	{
		TWGLuint m_DrawFramebuffer = 0;
		TWGLuint m_ReadFramebuffer = 0;
		TWGLuint m_Texture = 0;
		TWGLuint m_Renderbuffer = 0;
	};

	// 只替换设备边界；操作不得抛异常，创建返回 0 表示未取得资源。
	class IOperations
	{
	public:
		virtual ~IOperations() = default;
		virtual SBindings GetBindings() noexcept = 0;
		virtual TWGLuint CreateTexture(int Width, int Height) noexcept = 0;
		virtual TWGLuint CreateFramebuffer(TWGLuint Texture) noexcept = 0;
		virtual TWGLuint CreateDepthRenderbuffer(int Width, int Height) noexcept
		{
			(void)Width;
			(void)Height;
			return 0;
		}
		virtual bool IsFramebufferComplete() noexcept = 0;
		virtual bool CreateMultisample(STarget &Target, int Samples) noexcept = 0;
		virtual void DeleteRenderbuffer(TWGLuint Renderbuffer) noexcept = 0;
		virtual void RestoreBindings(const SBindings &Bindings) noexcept = 0;
		virtual void DeleteFramebuffer(TWGLuint Framebuffer) noexcept = 0;
		virtual void DeleteTexture(TWGLuint Texture) noexcept = 0;
	};

	template<typename TAllocator>
	bool Create(std::vector<STarget, TAllocator> &vTargets, int Id, int Width, int Height, IOperations &Operations, int Samples = 1, bool WithDepth = false) noexcept
	{
		if(Id < 0 || Width <= 0 || Height <= 0)
			return false;
		const size_t OldSize = vTargets.size();
		const size_t Index = static_cast<size_t>(Id);
		try
		{
			if(Index >= OldSize)
				vTargets.resize(Index + 1);
		}
		catch(...)
		{
			return false;
		}

		const STarget Previous = vTargets[Index];
		const SBindings Saved = Operations.GetBindings();
		// 不能替换仍在绘制或读取的同一目标，避免删除当前 pass 所依赖的 FBO。
		if((Previous.m_Framebuffer != 0 && (Saved.m_DrawFramebuffer == Previous.m_Framebuffer || Saved.m_ReadFramebuffer == Previous.m_Framebuffer)) ||
			(Previous.m_MultisampleFramebuffer != 0 && (Saved.m_DrawFramebuffer == Previous.m_MultisampleFramebuffer || Saved.m_ReadFramebuffer == Previous.m_MultisampleFramebuffer)))
			return false;

		STarget Candidate;
		const auto Fail = [&]() noexcept {
			Operations.RestoreBindings(Saved);
			if(Candidate.m_Framebuffer != 0)
				Operations.DeleteFramebuffer(Candidate.m_Framebuffer);
			if(Candidate.m_DepthRenderbuffer != 0)
				Operations.DeleteRenderbuffer(Candidate.m_DepthRenderbuffer);
			if(Candidate.m_Texture != 0)
				Operations.DeleteTexture(Candidate.m_Texture);
			// 新增项都是空的标量状态；失败只恢复 size，保留可复用容量。
			if(vTargets.size() > OldSize)
				vTargets.resize(OldSize);
			return false;
		};
		Candidate.m_Texture = Operations.CreateTexture(Width, Height);
		if(Candidate.m_Texture == 0)
			return Fail();
		Candidate.m_Framebuffer = Operations.CreateFramebuffer(Candidate.m_Texture);
		if(Candidate.m_Framebuffer == 0)
			return Fail();
		if(WithDepth)
		{
			Candidate.m_DepthRenderbuffer = Operations.CreateDepthRenderbuffer(Width, Height);
			if(Candidate.m_DepthRenderbuffer == 0)
				return Fail();
		}
		if(!Operations.IsFramebufferComplete())
			return Fail();

		Candidate.m_Width = Width;
		Candidate.m_Height = Height;
		Candidate.m_HasDepth = WithDepth;
		// 多采样附件失败时保留已完成的单采样目标，沿主分支既有回退。
		if(Samples > 1)
		{
			if(Operations.CreateMultisample(Candidate, Samples))
				Candidate.m_SampleCount = Samples;
			else
			{
				if(Candidate.m_MultisampleFramebuffer != 0)
					Operations.DeleteFramebuffer(Candidate.m_MultisampleFramebuffer);
				if(Candidate.m_MultisampleRenderbuffer != 0)
					Operations.DeleteRenderbuffer(Candidate.m_MultisampleRenderbuffer);
				if(Candidate.m_MultisampleDepthRenderbuffer != 0)
					Operations.DeleteRenderbuffer(Candidate.m_MultisampleDepthRenderbuffer);
				Candidate.m_MultisampleFramebuffer = Candidate.m_MultisampleRenderbuffer = Candidate.m_MultisampleDepthRenderbuffer = 0;
			}
		}
		SBindings Restored = Saved;
		// 已绑定的旧纹理被同一逻辑目标替换后，绑定新纹理，不能恢复随后要删除的 ID。
		if(Previous.m_Texture != 0 && Saved.m_Texture == Previous.m_Texture)
			Restored.m_Texture = Candidate.m_Texture;
		if(Previous.m_MultisampleRenderbuffer != 0 && Saved.m_Renderbuffer == Previous.m_MultisampleRenderbuffer)
			Restored.m_Renderbuffer = Candidate.m_MultisampleRenderbuffer;
		if(Previous.m_DepthRenderbuffer != 0 && Saved.m_Renderbuffer == Previous.m_DepthRenderbuffer)
			Restored.m_Renderbuffer = Candidate.m_DepthRenderbuffer;
		if(Previous.m_MultisampleDepthRenderbuffer != 0 && Saved.m_Renderbuffer == Previous.m_MultisampleDepthRenderbuffer)
			Restored.m_Renderbuffer = Candidate.m_MultisampleDepthRenderbuffer;
		Operations.RestoreBindings(Restored);
		vTargets[Index] = Candidate;
		if(Previous.m_MultisampleFramebuffer != 0)
			Operations.DeleteFramebuffer(Previous.m_MultisampleFramebuffer);
		if(Previous.m_MultisampleRenderbuffer != 0)
			Operations.DeleteRenderbuffer(Previous.m_MultisampleRenderbuffer);
		if(Previous.m_MultisampleDepthRenderbuffer != 0)
			Operations.DeleteRenderbuffer(Previous.m_MultisampleDepthRenderbuffer);
		if(Previous.m_Framebuffer != 0)
			Operations.DeleteFramebuffer(Previous.m_Framebuffer);
		if(Previous.m_DepthRenderbuffer != 0)
			Operations.DeleteRenderbuffer(Previous.m_DepthRenderbuffer);
		if(Previous.m_Texture != 0)
			Operations.DeleteTexture(Previous.m_Texture);
		return true;
	}

	template<typename TDisableScissor, typename TBlit>
	void ResolveMultisample(const STarget &Target, bool ClipEnabled, TDisableScissor DisableScissor, TBlit Blit) noexcept
	{
		if(Target.m_SampleCount <= 1 || Target.m_MultisampleFramebuffer == 0)
			return;
		// 上一次绘制的裁剪区仍然会限制 blit。合成与读回都需要整张目标纹理。
		if(ClipEnabled)
			DisableScissor();
		Blit(Target.m_MultisampleFramebuffer, Target.m_Framebuffer, Target.m_Width, Target.m_Height);
	}
}

#endif
