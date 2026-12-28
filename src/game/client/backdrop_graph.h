#ifndef GAME_CLIENT_BACKDROP_GRAPH_H
#define GAME_CLIENT_BACKDROP_GRAPH_H

#include <engine/graphics.h>

#include <array>

// 输入为交换链或一个已完成的离屏目标。捕获、降采样、模糊和最终采样按序依赖。
// 图只保留各层实际需要的附件，复用维度未变的层，不持有外部输入的所有权。
class CBackdropGraph
{
	using TTarget = IGraphics::CRenderTargetHandle;
	static constexpr int MAX_LEVELS = IGraphics::DUAL_KAWASE_PYRAMID_MAX_LEVELS;

	struct SAttachment
	{
		TTarget m_Target;
		ivec2 m_Size{0, 0};

		void Release(IGraphics &Graphics)
		{
			if(m_Target.IsValid())
				Graphics.DestroyRenderTarget(&m_Target);
			m_Target.Invalidate();
			m_Size = ivec2(0, 0);
		}

		bool Ensure(IGraphics &Graphics, ivec2 Size)
		{
			if(m_Target.IsValid() && Size == m_Size)
				return true;
			Release(Graphics);
			m_Target = Graphics.CreateRenderTarget(Size.x, Size.y);
			m_Size = Size;
			return m_Target.IsValid();
		}
	};

	SAttachment m_Capture;
	SAttachment m_Source;
	std::array<SAttachment, MAX_LEVELS> m_aLevels;
	SAttachment m_SeparateOutput;

public:
	CBackdropGraph() = default;
	CBackdropGraph(const CBackdropGraph &) = delete;
	CBackdropGraph &operator=(const CBackdropGraph &) = delete;

	bool Allocated() const { return m_Capture.m_Target.IsValid(); }
	TTarget Output() const { return m_SeparateOutput.m_Target.IsValid() ? m_SeparateOutput.m_Target : m_Source.m_Target; }

	void Release(IGraphics &Graphics)
	{
		m_Capture.Release(Graphics);
		m_Source.Release(Graphics);
		for(auto &Attachment : m_aLevels)
			Attachment.Release(Graphics);
		m_SeparateOutput.Release(Graphics);
	}

	bool Prepare(IGraphics &Graphics, ivec2 Capture, ivec2 Source, ivec2 Destination, const IGraphics::SGaussianBlurParams &Params)
	{
		const bool Pyramid = IGraphics::UsesDualKawasePyramid(Params.m_Mode);
		const int Count = Pyramid ? Params.m_Levels : 1;
		if(Count <= 0 || Count > MAX_LEVELS || Capture.x <= 0 || Capture.y <= 0 || Source.x <= 0 || Source.y <= 0 || Destination.x <= 0 || Destination.y <= 0)
			return false;

		for(int Level = Count; Level < MAX_LEVELS; ++Level)
			m_aLevels[Level].Release(Graphics);
		// 第一层读取源图后，后续通道只读前一层。最后一层可以重新写入等尺寸的源图。
		// 同一通道仍始终读写不同附件，原生分辨率的噪点合成单独保留输出。
		if(Source == Destination)
			m_SeparateOutput.Release(Graphics);
		bool Ready = m_Capture.Ensure(Graphics, Capture) && m_Source.Ensure(Graphics, Source);
		for(int Level = 0; Ready && Level < Count; ++Level)
		{
			const ivec2 Size = Pyramid ? ivec2(IGraphics::DualKawasePyramidDimension(Source.x, Level), IGraphics::DualKawasePyramidDimension(Source.y, Level)) : Source;
			Ready = m_aLevels[Level].Ensure(Graphics, Size);
		}
		if(Ready && Source != Destination)
			Ready = m_SeparateOutput.Ensure(Graphics, Destination);
		if(!Ready)
			Release(Graphics);
		return Ready;
	}

	bool Execute(IGraphics &Graphics, TTarget Input, const IGraphics::SGaussianBlurParams &Params) const
	{
		Graphics.FlushVertices();
		if(Input.IsValid())
		{
			const auto Screen = Graphics.GetScreen();
			if(!Graphics.BeginRenderTarget(m_Capture.m_Target, ColorRGBA(0.f, 0.f, 0.f, 0.f)))
				return false;
			IGraphics::SRenderTargetDrawParams Draw;
			Draw.m_W = static_cast<float>(m_Capture.m_Size.x);
			Draw.m_H = static_cast<float>(m_Capture.m_Size.y);
			Graphics.MapScreen(0.f, 0.f, Draw.m_W, Draw.m_H);
			Graphics.DrawRenderTarget(Input, Draw);
			Graphics.EndRenderTarget();
			Graphics.MapScreen(Screen);
		}
		else if(!Graphics.CaptureBackbufferToRenderTarget(m_Capture.m_Target))
			return false;

		if(!Graphics.KarisDownsampleRenderTarget(m_Capture.m_Target, m_Source.m_Target))
			return false;
		std::array<TTarget, MAX_LEVELS> aTargets;
		for(int Level = 0; Level < MAX_LEVELS; ++Level)
			aTargets[Level] = m_aLevels[Level].m_Target;
		return Graphics.GaussianBlurRenderTarget(m_Source.m_Target, aTargets, Output(), Params);
	}
};

#endif
