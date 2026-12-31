#ifndef ENGINE_CLIENT_BACKEND_OPENGL_RENDER_TARGET_STATE_H
#define ENGINE_CLIENT_BACKEND_OPENGL_RENDER_TARGET_STATE_H

#include "render_target_create.h"

#include <engine/client/optional_backdrop.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>

namespace opengl_render_target
{
	struct SWindowState
	{
		TWGLint m_ReadFramebuffer = 0;
		TWGLint m_DrawFramebuffer = 0;
		std::array<TWGLint, 4> m_aViewport{};
	};

	// 解析图只存需要复制的像素。按轴去掉所有面板都不使用的空行和空列。
	// 原图中有交叠投影的矩形沿该轴获得相同的平移，分离的投影最多贴边。
	// 每个矩形的长宽、缩放比与最终回贴坐标保持不变。
	class CResolveLayout
	{
		using SRect = SBackdropCapture::SRect;
		std::array<SRect, SBackdropScissors::MAX_RECTS> m_aRects;

		template<int SRect::*pStart, int SRect::*pEnd>
		int CompactAxis(int Count)
		{
			std::array<int, SBackdropScissors::MAX_RECTS> aOrder;
			for(int i = 0; i < Count; ++i)
				aOrder[i] = i;
			std::sort(aOrder.begin(), aOrder.begin() + Count, [this](int A, int B) {
				return m_aRects[A].*pStart < m_aRects[B].*pStart;
			});
			int Removed = 0;
			int PreviousEnd = 0;
			for(int i = 0; i < Count; ++i)
			{
				auto &Rect = m_aRects[aOrder[i]];
				Removed += std::max(0, Rect.*pStart - PreviousEnd);
				PreviousEnd = std::max(PreviousEnd, Rect.*pEnd);
				Rect.*pStart -= Removed;
				Rect.*pEnd -= Removed;
			}
			return PreviousEnd - Removed;
		}

	public:
		ivec2 Pack(const SBackdropCapture &Plan)
		{
			const int Count = Plan.m_Target.m_Count;
			if(Count == 1)
			{
				const auto Rect = Plan.SourceRect(0);
				m_aRects[0] = {0, 0, Rect.m_X1 - Rect.m_X0, Rect.m_Y1 - Rect.m_Y0};
				return ivec2(m_aRects[0].m_X1, m_aRects[0].m_Y1);
			}
			for(int i = 0; i < Count; ++i)
				m_aRects[i] = Plan.SourceRect(i);
			const int Width = CompactAxis<&SRect::m_X0, &SRect::m_X1>(Count);
			const int Height = CompactAxis<&SRect::m_Y0, &SRect::m_Y1>(Count);
			return ivec2(Width, Height);
		}

		// GLES 解析多采样附件时要求两个矩形的四个坐标完全相同。
		// 保留视口原点与面板间距，仍然只分配到本次涉及的最右列和最上行。
		ivec2 PlaceAtSource(const SBackdropCapture &Plan, ivec2 Origin)
		{
			ivec2 Required(0, 0);
			for(int i = 0; i < Plan.m_Target.m_Count; ++i)
			{
				const auto Rect = Plan.SourceRect(i);
				auto &To = m_aRects[i];
				To = {Origin.x + Rect.m_X0, Origin.y + Rect.m_Y0, Origin.x + Rect.m_X1, Origin.y + Rect.m_Y1};
				Required.x = std::max(Required.x, To.m_X1);
				Required.y = std::max(Required.y, To.m_Y1);
			}
			return Required;
		}

		const SRect &Rect(int Index) const { return m_aRects[Index]; }

		template<typename TBlit>
		void Blit(int Index, const SRect &To, TBlit Draw) const
		{
			const auto &From = Rect(Index);
			const int Width = From.m_X1 - From.m_X0, Height = From.m_Y1 - From.m_Y0;
			const int OutputWidth = To.m_X1 - To.m_X0, OutputHeight = To.m_Y1 - To.m_Y0;
			Draw(From, To, Width != OutputWidth || Height != OutputHeight);

			// 放大轴始终覆盖完整视口。正偏移使首个纹素不再位于附件边界，
			// 逐列或逐行重贴采样中心落在首个纹素中心之前的像素，另一轴保留原有插值。
			const auto Border = [](int Origin, int Source, int Output) {
				return Origin > 0 && Output > Source ? static_cast<int>((int64_t(Output) + Source - 1) / (int64_t(Source) * 2)) : 0;
			};
			const int Left = Border(From.m_X0, Width, OutputWidth);
			const int Bottom = Border(From.m_Y0, Height, OutputHeight);
			for(int x = To.m_X0; x < To.m_X0 + Left; ++x)
				Draw(SRect{From.m_X0, From.m_Y0, From.m_X0 + 1, From.m_Y1}, SRect{x, To.m_Y0, x + 1, To.m_Y1}, Height != OutputHeight);
			for(int y = To.m_Y0; y < To.m_Y0 + Bottom; ++y)
				Draw(SRect{From.m_X0, From.m_Y0, From.m_X1, From.m_Y0 + 1}, SRect{To.m_X0, y, To.m_X1, y + 1}, Width != OutputWidth);
			if(Left && Bottom)
				Draw(SRect{From.m_X0, From.m_Y0, From.m_X0 + 1, From.m_Y0 + 1}, SRect{To.m_X0, To.m_Y0, To.m_X0 + Left, To.m_Y0 + Bottom}, false);
		}
	};

	class CResolveBudget
	{
		uint64_t m_LastUse = 0;
		uint64_t m_WindowStart = 0;
		ivec2 m_Peak = ivec2(0, 0);

		static int Grow(int Required, int Current, int Full)
		{
			if(!Current)
				return Required;
			if(Current >= Required)
				return std::min(Current, Full);
			// 动画或逐行增加的聊天区不要每帧重建附件。增长始终以原始窗口尺寸为上限。
			const int Extra = std::min(Full - Current, std::max(64, Current / 2));
			return std::max(Required, Current + Extra);
		}

	public:
		static constexpr uint64_t KEEP_FRAMES = 600;

		bool Idle(uint64_t Frame) const { return Frame - m_LastUse > KEEP_FRAMES; }

		// 放大时两端会取到相邻纹素，该轴必须仍然以原图边界作钳位。
		static bool Fits(const STarget &Current, ivec2 Required, ivec2 Source, ivec2 Destination)
		{
			return Current.m_Texture && Current.m_Framebuffer && Current.m_Width >= Required.x && Current.m_Height >= Required.y &&
			       (Source.x >= Destination.x || Current.m_Width == Required.x) &&
			       (Source.y >= Destination.y || Current.m_Height == Required.y);
		}

		enum class EChange
		{
			CREATED,
			REUSED,
			UNAVAILABLE,
		};

		template<typename TCreate>
		static EChange Replace(const STarget &Current, ivec2 Required, ivec2 Capacity, ivec2 Source, ivec2 Destination, TCreate Create)
		{
			if(Create(Capacity))
				return EChange::CREATED;
			// 收缩失败时继续使用旧附件。扩容失败时再尝试不含余量的精确尺寸。
			if(Fits(Current, Required, Source, Destination))
				return EChange::REUSED;
			if(Required != Capacity && Create(Required))
				return EChange::CREATED;
			return EChange::UNAVAILABLE;
		}

		ivec2 Select(uint64_t Frame, const STarget &Current, ivec2 Required, ivec2 Source)
		{
			m_LastUse = Frame;
			const ivec2 Existing = Current.m_Texture && Current.m_Framebuffer ? ivec2(Current.m_Width, Current.m_Height) : ivec2(0, 0);
			const ivec2 Next(Grow(Required.x, Existing.x, Source.x), Grow(Required.y, Existing.y, Source.y));
			if(Next != Existing)
			{
				m_WindowStart = Frame;
				m_Peak = Required;
				return Next;
			}
			m_Peak.x = std::max(m_Peak.x, Required.x);
			m_Peak.y = std::max(m_Peak.y, Required.y);
			if(Frame - m_WindowStart >= KEEP_FRAMES)
			{
				// 收缩只按整个观察期的峰值判断。多个方向轮流出现时不来回换图。
				const ivec2 Peak = m_Peak;
				m_WindowStart = Frame;
				m_Peak = Required;
				const uint64_t CurrentArea = static_cast<uint64_t>(Existing.x) * Existing.y;
				if(CurrentArea >= 512 * 512 && static_cast<uint64_t>(Peak.x) * Peak.y <= CurrentArea / 2)
					return Peak;
			}
			return Existing;
		}
	};

	// 部分驱动从默认窗口直接 blit 会读到上一帧。无多采样时保留纹理复制，
	// 缩放仍分两步，避免把多采样解析和缩放交给同一条 blit 指令。
	struct SCaptureTransfer
	{
		enum class EResolve
		{
			DIRECT,
			PACKED,
			ABSOLUTE,
		};

		static EResolve SelectMode(const SWindowState &Window, int Samples, const STarget &Target, bool OpenGLES)
		{
			const auto &View = Window.m_aViewport;
			const bool Absolute = OpenGLES && Samples > 0;
			if(View[2] == Target.m_Width && View[3] == Target.m_Height && (!Absolute || (!View[0] && !View[1])))
				return EResolve::DIRECT;
			return Absolute ? EResolve::ABSOLUTE : EResolve::PACKED;
		}

		static bool ValidViewport(ivec2 Origin, ivec2 Size)
		{
			return Size.x > 0 && Size.y > 0 && Origin.x > -Size.x && Origin.y > -Size.y &&
			       Origin.x <= std::numeric_limits<int>::max() - Size.x && Origin.y <= std::numeric_limits<int>::max() - Size.y;
		}

		bool m_Intermediate;
		bool m_CopyTexture;
		bool m_CreateResolve;

		SCaptureTransfer(const SWindowState &Window, int Samples, EResolve Mode, const STarget &Resolve, ivec2 Capacity) :
			m_Intermediate(Mode != EResolve::DIRECT),
			m_CopyTexture(Samples == 0 && (m_Intermediate || Window.m_ReadFramebuffer == 0)),
			m_CreateResolve(m_Intermediate && (!Resolve.m_Framebuffer || !Resolve.m_Texture ||
								  Resolve.m_Width != Capacity.x || Resolve.m_Height != Capacity.y))
		{
		}

		bool ChangesTexture() const { return m_CopyTexture || m_CreateResolve; }
		bool ChangesFramebuffers() const { return m_Intermediate || !m_CopyTexture; }
	};

	// 从抓取窗口或第一层离屏绘制到最后一次回贴之前，共用一份窗口状态。
	// 纯覆盖滤镜不会修改清空色，遇到第一条实际清空命令时才需要保存它。
	class COffscreenState
	{
		SWindowState m_Window;
		std::array<float, 4> m_aClearColor{};
		bool m_Active = false;
		bool m_SavedClearColor = false;

	public:
		template<typename TQuery>
		void Begin(TQuery Query)
		{
			if(m_Active)
				return;
			m_Window = Query();
			m_Active = true;
		}

		template<typename TQuery>
		void BeforeClear(TQuery Query)
		{
			if(!m_Active || m_SavedClearColor)
				return;
			Query(m_aClearColor.data());
			m_SavedClearColor = true;
		}

		template<typename TWindow, typename TClear>
		void End(TWindow RestoreWindow, TClear RestoreClear)
		{
			if(!m_Active)
				return;
			RestoreWindow(m_Window);
			if(m_SavedClearColor)
				RestoreClear(m_aClearColor);
			m_Active = false;
			m_SavedClearColor = false;
		}
	};
}

#endif
