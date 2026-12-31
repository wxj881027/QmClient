#ifndef GAME_CLIENT_BACKDROP_GRAPH_H
#define GAME_CLIENT_BACKDROP_GRAPH_H

#include <engine/client/optional_backdrop.h>
#include <engine/gfx/material_filter.h>

#include <algorithm>

// 背板先从交换链或已完成的离屏层捕获画面，再按 UI 的采样比例做 Karis 降采样。
// 外部图像只读，后台滤镜可以复用降采样生成的工作图。
class CBackdropGraph
{
	using TTarget = IGraphics::CRenderTargetHandle;
	material::CFilterTarget m_Capture;
	material::CBlurFilter m_Filter;

	// 附件和已完成的外部画面仍由原所有者管理。捕获、降采样及滤镜按消费者反推所需区域。
	struct SRecording
	{
		IOptionalBackdrop *m_pActive = nullptr;

		void Begin(IOptionalBackdrop *pTracker, ivec2 TemporaryCopy = ivec2(0, 0))
		{
			if(pTracker)
			{
				pTracker->BeginBackdropCommands(TemporaryCopy);
				m_pActive = pTracker;
			}
		}

		~SRecording()
		{
			if(m_pActive)
				m_pActive->EndBackdropCommands();
		}
	};

public:
	// 显式来源沿用预览的三种模式，只有交换链和背景层需要原生分辨率的噪点合成。
	static IGraphics::SGaussianBlurParams Parameters(int Mode, int Levels, bool ExplicitSource)
	{
		const int MaxMode = ExplicitSource ? static_cast<int>(IGraphics::EBlurMode::DUAL) : IGraphics::BLUR_MODE_COUNT - 1;
		const auto EffectiveMode = static_cast<IGraphics::EBlurMode>(std::clamp(Mode, 0, MaxMode));
		return {4, 2.0f, EffectiveMode, std::clamp(Levels, IGraphics::DUAL_KAWASE_PYRAMID_MIN_LEVELS, IGraphics::DUAL_KAWASE_PYRAMID_MAX_LEVELS)};
	}

	bool Allocated() const { return m_Capture.Allocated(); }
	TTarget Output(const IGraphics &Graphics) const { return m_Filter.Output(Graphics); }

	void Release(IGraphics &Graphics)
	{
		m_Capture.Release(&Graphics);
		m_Filter.Release(&Graphics);
	}

	template<typename TFlush>
	bool Execute(IGraphics &Graphics, TTarget Input, ivec2 Capture, ivec2 Source, ivec2 Destination,
		const IGraphics::SGaussianBlurParams &Params, IOptionalBackdrop *pTracker, TFlush &&Flush)
	{
		m_Filter.InvalidateOutput();
		// 重新分配前先查别名，防止把上一轮输出当成新的外部输入后又覆盖或释放它。
		if(Input.IsValid() && (!Graphics.IsRenderTargetHandleAllocated(Input) || m_Capture.Get(Graphics).Id() == Input.Id() || m_Filter.Owns(Graphics, Input)))
			return false;
		const auto Snapshot = m_Capture.Ensure(Graphics, Capture);
		if(!Snapshot.IsValid())
		{
			m_Filter.Release(&Graphics);
			return false;
		}
		SRecording Recording;
		return m_Filter.Execute(Graphics, Source, Destination, material::CBlurFilter::ESource::REUSE, Params, [&](TTarget Target) {
			Flush();
			Graphics.FlushVertices();
			if(Input.IsValid())
			{
				IGraphics::SRenderTargetDrawParams Draw;
				Draw.m_W = static_cast<float>(Capture.x);
				Draw.m_H = static_cast<float>(Capture.y);
				const CScreenRect Projection(0.f, 0.f, Draw.m_W, Draw.m_H);
				// Snapshot 只属于此图。标记完整的复制通道，未采样时可连同后续滤镜一起撤销。
				Recording.Begin(pTracker, Capture);
				// 私有副本使用背景自身的坐标。触发模糊的 HUD 只变换、测量最后回贴的面板。
				struct SRestoreHudCapture
				{
					IGraphics &m_Graphics;
					SGraphicsHudCapture *m_pPrevious;
					~SRestoreHudCapture() { m_Graphics.SetHudCapture(m_pPrevious); }
				};
				const SRestoreHudCapture Restore{Graphics, Graphics.HudCapture()};
				Graphics.SetHudCapture(nullptr);
				if(!material::DrawToTarget(Graphics, Snapshot, Graphics.GetScreen(), Projection, [&] { Graphics.DrawRenderTarget(Input, Draw); }))
					return false;
			}
			else
			{
				Recording.Begin(pTracker);
				if(!Graphics.CaptureBackbufferToRenderTarget(Snapshot))
					return false;
			}
			return Graphics.KarisDownsampleRenderTarget(Snapshot, Target);
		});
	}
};

#endif
