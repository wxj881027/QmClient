#ifndef ENGINE_CLIENT_DEFERRED_TARGET_READBACK_H
#define ENGINE_CLIENT_DEFERRED_TARGET_READBACK_H

#include <engine/graphics.h>

// 分帧任务在绘制后排入复制，直到取回、取消或图形重置才释放请求。输出图像始终属于调用方。
class CDeferredTargetReadback
{
	using EState = IGraphics::ERenderTargetReadbackState;
	IGraphics::CRenderTargetReadbackHandle m_Handle;
	uint32_t m_Device = 0;
	unsigned m_Polls = 0;

public:
	CDeferredTargetReadback() = default;
	CDeferredTargetReadback(const CDeferredTargetReadback &) = delete;
	CDeferredTargetReadback &operator=(const CDeferredTargetReadback &) = delete;

	bool Pending() const { return m_Handle.IsValid(); }

	bool Begin(IGraphics &Graphics, IGraphics::CRenderTargetHandle Target, ivec2 Extent = ivec2(0, 0))
	{
		if(Pending())
			return false;
		m_Device = Graphics.GraphicsResourcesResetVersion();
		m_Polls = 0;
		m_Handle = Graphics.QueueRenderTargetReadback(Target, Extent);
		return Pending();
	}

	void Cancel(IGraphics *pGraphics)
	{
		if(Pending() && pGraphics && m_Device == pGraphics->GraphicsResourcesResetVersion())
			pGraphics->CancelRenderTargetReadback(&m_Handle);
		m_Handle.Invalidate();
	}

	// 每帧轮询一次。为需要显式结算的后端保留一帧重叠，之后只排一次结算命令。
	EState Poll(IGraphics &Graphics, CImageInfo &Image)
	{
		if(!Pending())
			return EState::INVALID;
		if(m_Device != Graphics.GraphicsResourcesResetVersion())
		{
			m_Handle.Invalidate();
			return EState::FAILED;
		}
		const auto State = Graphics.PollRenderTargetReadback(m_Handle);
		if(State == EState::PENDING)
		{
			if(m_Polls < 2 && ++m_Polls == 2 && !Graphics.FlushRenderTargetReadback())
			{
				Cancel(&Graphics);
				return EState::FAILED;
			}
			return EState::PENDING;
		}
		if(State == EState::READY && Graphics.ResolveRenderTargetReadback(&m_Handle, Image) && Image.m_pData)
		{
			m_Handle.Invalidate();
			return EState::READY;
		}
		Cancel(&Graphics);
		return EState::FAILED;
	}
};

#endif
