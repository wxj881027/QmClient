#ifndef ENGINE_CLIENT_BACKEND_OPENGL_RENDER_TARGET_STATE_H
#define ENGINE_CLIENT_BACKEND_OPENGL_RENDER_TARGET_STATE_H

#include "render_target_create.h"

#include <engine/client/optional_backdrop.h>

#include <algorithm>
#include <array>
#include <cstdint>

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

		const SRect &Rect(int Index) const { return m_aRects[Index]; }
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
			       (Source.x >= Destination.x || Current.m_Width == Source.x) &&
			       (Source.y >= Destination.y || Current.m_Height == Source.y);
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
		bool m_Scale;
		bool m_CopyTexture;
		bool m_CreateResolve;

		SCaptureTransfer(const SWindowState &Window, int Samples, const STarget &Target, const STarget &Resolve, ivec2 Capacity) :
			m_Scale(Window.m_aViewport[2] != Target.m_Width || Window.m_aViewport[3] != Target.m_Height),
			m_CopyTexture(Samples == 0 && (m_Scale || Window.m_ReadFramebuffer == 0)),
			m_CreateResolve(m_Scale && (!Resolve.m_Framebuffer || !Resolve.m_Texture ||
						       Resolve.m_Width != Capacity.x || Resolve.m_Height != Capacity.y))
		{
		}

		bool ChangesTexture() const { return m_CopyTexture || m_CreateResolve; }
		bool ChangesFramebuffers() const { return m_Scale || !m_CopyTexture; }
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
