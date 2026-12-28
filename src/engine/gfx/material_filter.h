#ifndef ENGINE_GFX_MATERIAL_FILTER_H
#define ENGINE_GFX_MATERIAL_FILTER_H

#include <engine/graphics.h>

#include <array>

namespace material
{
	// 离屏目标的编号只在当前设备代次内有效。设备重建后同一编号可能已分给别的材质。
	class CFilterTarget
	{
		IGraphics::CRenderTargetHandle m_Target;
		ivec2 m_Size{0, 0};
		int m_Samples = 0;
		bool m_BlurIntermediate = false;
		uint32_t m_Version = 0;

	public:
		CFilterTarget() = default;
		CFilterTarget(const CFilterTarget &) = delete;
		CFilterTarget &operator=(const CFilterTarget &) = delete;

		IGraphics::CRenderTargetHandle Get(const IGraphics &Graphics) const
		{
			if(m_Version != Graphics.GraphicsResourcesResetVersion() || !Graphics.IsRenderTargetHandleAllocated(m_Target))
				return {};
			return m_Target;
		}

		ivec2 Extent() const { return m_Size; }
		bool Allocated() const { return m_Target.IsValid(); }

		void Release(IGraphics *pGraphics)
		{
			if(pGraphics && Get(*pGraphics).IsValid())
				pGraphics->DestroyRenderTarget(&m_Target);
			m_Target.Invalidate();
			m_Size = ivec2(0, 0);
			m_Samples = 0;
		}

		IGraphics::CRenderTargetHandle Ensure(IGraphics &Graphics, ivec2 Size, int Samples = 1, bool BlurIntermediate = false)
		{
			if(Size.x <= 0 || Size.y <= 0 || Samples <= 0 || (BlurIntermediate && Samples != 1))
				return {};
			if(Size == m_Size && Samples == m_Samples && BlurIntermediate == m_BlurIntermediate && Get(Graphics).IsValid())
				return m_Target;
			Release(&Graphics);
			m_Version = Graphics.GraphicsResourcesResetVersion();
			m_BlurIntermediate = BlurIntermediate;
			if(BlurIntermediate)
				m_Target = Graphics.CreateBlurIntermediate(Size.x, Size.y);
			else
				m_Target = Samples == 1 ? Graphics.CreateRenderTarget(Size.x, Size.y) : Graphics.CreateRenderTarget(Size.x, Size.y, Samples);
			if(m_Target.IsValid())
			{
				m_Size = Size;
				m_Samples = Samples;
			}
			return m_Target;
		}
	};

	// 只有 Begin 成功才接管投影。输入绘制异常时也要结束离屏通道并恢复原屏幕。
	class CFilterPass
	{
		IGraphics &m_Graphics;
		CScreenRect m_Screen;
		uint32_t m_Version;
		bool m_Active;

	public:
		CFilterPass(IGraphics &Graphics, IGraphics::CRenderTargetHandle Target, ColorRGBA ClearColor) :
			CFilterPass(Graphics, Target, ClearColor, Graphics.GetScreen())
		{
		}
		CFilterPass(IGraphics &Graphics, IGraphics::CRenderTargetHandle Target, ColorRGBA ClearColor, const CScreenRect &Screen) :
			m_Graphics(Graphics),
			m_Screen(Screen),
			m_Version(Graphics.GraphicsResourcesResetVersion()),
			m_Active(Target.IsValid() && Graphics.BeginRenderTarget(Target, ClearColor))
		{
		}
		CFilterPass(const CFilterPass &) = delete;
		CFilterPass &operator=(const CFilterPass &) = delete;
		~CFilterPass() { End(); }

		bool Active() const { return m_Active; }
		bool End()
		{
			if(!m_Active)
				return false;
			m_Active = false;
			if(m_Graphics.GraphicsResourcesResetVersion() != m_Version)
				return false;
			m_Graphics.EndRenderTarget();
			m_Graphics.MapScreen(m_Screen);
			return true;
		}
	};

	template<typename TDraw>
	bool DrawToTarget(IGraphics &Graphics, IGraphics::CRenderTargetHandle Target, const CScreenRect &Screen, const CScreenRect &Projection, TDraw &&Draw)
	{
		CFilterPass Pass(Graphics, Target, ColorRGBA(0.f, 0.f, 0.f, 0.f), Screen);
		if(!Pass.Active())
			return false;
		Graphics.MapScreen(Projection);
		Draw();
		return Pass.End();
	}

	class CBlurFilter
	{
		using TTarget = IGraphics::CRenderTargetHandle;
		static constexpr int MAX_LEVELS = IGraphics::DUAL_KAWASE_PYRAMID_MAX_LEVELS;
		CFilterTarget m_Source;
		std::array<CFilterTarget, MAX_LEVELS> m_aLevels;
		CFilterTarget m_SeparateOutput;
		bool m_Ready = false;

	public:
		enum class ESource
		{
			REUSE,
			PRESERVE,
		};

		void Release(IGraphics *pGraphics)
		{
			m_Ready = false;
			m_Source.Release(pGraphics);
			for(auto &Level : m_aLevels)
				Level.Release(pGraphics);
			m_SeparateOutput.Release(pGraphics);
		}

		bool Owns(const IGraphics &Graphics, TTarget Target) const
		{
			if(!Target.IsValid())
				return false;
			if(m_Source.Get(Graphics).Id() == Target.Id() || m_SeparateOutput.Get(Graphics).Id() == Target.Id())
				return true;
			for(const auto &Level : m_aLevels)
				if(Level.Get(Graphics).Id() == Target.Id())
					return true;
			return false;
		}

		ivec2 SourceSize() const { return m_Source.Extent(); }
		void InvalidateOutput() { m_Ready = false; }
		TTarget Output(const IGraphics &Graphics) const
		{
			if(!m_Ready)
				return {};
			return m_SeparateOutput.Allocated() ? m_SeparateOutput.Get(Graphics) : m_Source.Get(Graphics);
		}

		// 先备齐所有必需附件，再写入源图。首遍只写临时层，最后一遍才能复用已读完的源图。
		// 仍需采样清晰层时显式保留它。传给填充回调的源图始终由本实例所有。
		template<typename TFill>
		bool Execute(IGraphics &Graphics, ivec2 Source, ivec2 Destination, ESource Usage,
			const IGraphics::SGaussianBlurParams &Params, TFill &&Fill)
		{
			m_Ready = false;
			const bool Pyramid = IGraphics::UsesDualKawasePyramid(Params.m_Mode);
			const int Count = Pyramid ? Params.m_Levels : 1;
			if(Count <= 0 || Count > MAX_LEVELS || Source.x <= 0 || Source.y <= 0 || Destination.x <= 0 || Destination.y <= 0)
				return false;

			for(int Level = Count; Level < MAX_LEVELS; ++Level)
				if(m_aLevels[Level].Allocated())
					m_aLevels[Level].Release(&Graphics);
			const bool Separate = Usage == ESource::PRESERVE || Source != Destination;
			if(!Separate && m_SeparateOutput.Allocated())
				m_SeparateOutput.Release(&Graphics);
			const auto Input = m_Source.Ensure(Graphics, Source);
			bool Prepared = Input.IsValid();
			std::array<TTarget, MAX_LEVELS> aTargets{};
			for(int Level = 0; Prepared && Level < Count; ++Level)
			{
				const ivec2 Size = Pyramid ? ivec2(IGraphics::DualKawasePyramidDimension(Source.x, Level), IGraphics::DualKawasePyramidDimension(Source.y, Level)) : Source;
				aTargets[Level] = m_aLevels[Level].Ensure(Graphics, Size, 1, true);
				Prepared = aTargets[Level].IsValid();
			}
			const auto Result = Prepared && Separate ? m_SeparateOutput.Ensure(Graphics, Destination) : Input;
			if(!Prepared || !Result.IsValid())
			{
				// 部分分配失败时归还已占的槽，下一次相同尺寸也允许重新尝试。
				Release(&Graphics);
				return false;
			}
			if(!Fill(Input) || !m_Source.Get(Graphics).IsValid())
				return false;
			m_Ready = Graphics.GaussianBlurRenderTarget(Input, aTargets, Result, Params) && m_Source.Get(Graphics).IsValid();
			return m_Ready;
		}
	};
}

#endif
