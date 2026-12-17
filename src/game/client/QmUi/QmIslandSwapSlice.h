#ifndef GAME_CLIENT_QMUI_QMISLANDSWAPSLICE_H
#define GAME_CLIENT_QMUI_QMISLANDSWAPSLICE_H

#include <engine/graphics.h>

#include <game/client/ui_rect.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

struct CTeeRenderInfo;
class CRenderTools;
class ITextRender;

namespace qm_island_swap
{
	inline constexpr float ROLL_SPAN_SECONDS = 9.36f;
	inline constexpr float ROLL_SLICE_DURATION = 0.30f;
	inline constexpr float CLOSE_DURATION_SECONDS = 0.72f;
	inline constexpr int MAX_SLICE_COUNT = 64;

	// 高刷连续墙钟：锚定首次进入 10s 窗口的时刻，日常完全按纳秒墙钟推进以消除 50Hz tick 阶梯抖动；
	// 当服务端暂停、回放拖动或网络跳变导致漂移超过阈值时自动重锚定。
	struct SSwapWallClock
	{
		int m_InstanceId = -1;
		int64_t m_EndGameTick = 0;
		int64_t m_StartWallTick = 0;

		void Reset() { *this = {}; }

		float Advance(int InstanceId, int64_t EndGameTick, int CurGameTick, float IntraGameTick, int TickSpeed, int64_t NowWallTick, int64_t WallFreq)
		{
			if(TickSpeed <= 0 || WallFreq <= 0)
				return 0.0f;
			const double ExactTick = static_cast<double>(CurGameTick) + std::clamp(static_cast<double>(IntraGameTick), 0.0, 1.0);
			const double ServerRemaining = std::clamp((static_cast<double>(EndGameTick) - ExactTick) / static_cast<double>(TickSpeed), 0.0, 10.0);
			const double ServerElapsed = 10.0 - ServerRemaining;
			const int64_t ExpectedStartWall = NowWallTick - static_cast<int64_t>(std::llround(ServerElapsed * static_cast<double>(WallFreq)));
			if(m_InstanceId != InstanceId || m_EndGameTick != EndGameTick || m_StartWallTick == 0 ||
				std::abs(static_cast<double>(ExpectedStartWall - m_StartWallTick)) > 0.25 * static_cast<double>(WallFreq))
			{
				m_InstanceId = InstanceId;
				m_EndGameTick = EndGameTick;
				m_StartWallTick = ExpectedStartWall;
			}
			const double WallElapsed = static_cast<double>(NowWallTick - m_StartWallTick) / static_cast<double>(WallFreq);
			return static_cast<float>(std::clamp(WallElapsed, 0.0, 10.0));
		}
	};

	inline int ComputeSliceCount(float TotalWidth, float Scale)
	{
		return Scale > 0.0f ? static_cast<int>(std::clamp(std::round(TotalWidth / (3.2f * Scale)), 14.0f, static_cast<float>(MAX_SLICE_COUNT))) : 14;
	}

	inline float ComputeSliceRollProgress(int SliceIndex, int SliceCount, float ElapsedSeconds, bool Closing, float CloseProgress, int MotionLevel)
	{
		if(MotionLevel <= 0)
			return Closing ? 0.0f : 1.0f;
		const int Index = Closing ? SliceCount - 1 - SliceIndex : SliceIndex;
		const float Duration = Closing ? 0.18f : ROLL_SLICE_DURATION;
		const float Span = Closing ? 1.15f : ROLL_SPAN_SECONDS;
		const float Start = static_cast<float>(Index) / std::max(1, SliceCount - 1) * (Span - Duration);
		const float Time = Closing ? std::clamp(CloseProgress, 0.0f, 1.0f) * Span : ElapsedSeconds;
		const float T = std::clamp((Time - Start) / Duration, 0.0f, 1.0f);
		const float Tail = 1.0f - T;
		const float Progress = T < 0.5f ? 4.0f * T * T * T : 1.0f - 4.0f * Tail * Tail * Tail;
		return Closing ? 1.0f - Progress : Progress;
	}

	inline float ComputeDockPulse(float ElapsedSeconds, bool Closing, int MotionLevel)
	{
		constexpr float Trigger = ROLL_SPAN_SECONDS - ROLL_SLICE_DURATION + ROLL_SLICE_DURATION * 0.65f;
		return Closing || MotionLevel <= 0 ? 0.0f : std::clamp((ElapsedSeconds - Trigger) / 0.55f, 0.0f, 1.0f);
	}

	struct SSlicePixelSpan
	{
		int m_PxX0 = 0;
		int m_PxX1 = 0;
		int m_PxY0 = 0;
		int m_PxY1 = 0;
		int m_DyPx = 0;
		int m_FullHeightPx = 0;
		float m_HudX0 = 0.0f;
		float m_HudX1 = 0.0f;

		int WidthPx() const { return m_PxX1 - m_PxX0; }
		int HeightPx() const { return m_PxY1 - m_PxY0; }
		float RollProgress() const { return m_FullHeightPx > 0 ? static_cast<float>(m_DyPx) / static_cast<float>(m_FullHeightPx) : 1.0f; }
	};

	struct SMergedSliceSpans
	{
		std::array<SSlicePixelSpan, MAX_SLICE_COUNT> m_aSpans{};
		int m_Count = 0;
	};

	// 直接在主帧缓冲上按整数物理像素生成纵向切片，并将已落定的左/右连续静止区及同像素位移列合并为最少硬件裁剪段。
	inline SMergedSliceSpans BuildMergedSliceSpans(const CUIRect &HeaderRect, const CScreenRect &Screen, int WindowWidth, int WindowHeight, float Scale, float ElapsedSeconds, bool Closing, float CloseProgress, int MotionLevel)
	{
		SMergedSliceSpans Result;
		const float ScreenW = Screen.m_BottomRight.x - Screen.m_TopLeft.x;
		const float ScreenH = Screen.m_BottomRight.y - Screen.m_TopLeft.y;
		if(HeaderRect.w <= 0.0f || HeaderRect.h <= 0.0f || ScreenW <= 0.0001f || ScreenH <= 0.0001f || WindowWidth <= 0 || WindowHeight <= 0)
			return Result;

		const float ScaleX = static_cast<float>(WindowWidth) / ScreenW;
		const float ScaleY = static_cast<float>(WindowHeight) / ScreenH;
		const float InvScaleX = 1.0f / ScaleX;
		const int PxLeft = static_cast<int>(std::round((HeaderRect.x - Screen.m_TopLeft.x) * ScaleX));
		const int PxRight = static_cast<int>(std::round((HeaderRect.x + HeaderRect.w - Screen.m_TopLeft.x) * ScaleX));
		const int PxTop = static_cast<int>(std::floor((HeaderRect.y - Screen.m_TopLeft.y) * ScaleY));
		const int PxBottom = static_cast<int>(std::ceil((HeaderRect.y + HeaderRect.h - Screen.m_TopLeft.y) * ScaleY));
		const int PxWidth = PxRight - PxLeft;
		const int PxHeight = PxBottom - PxTop;
		if(PxWidth <= 0 || PxHeight <= 0)
			return Result;

		const int SliceCount = ComputeSliceCount(HeaderRect.w, Scale);
		const float RadiusPx = 0.5f * static_cast<float>(PxHeight);
		const float MidPxY = 0.5f * static_cast<float>(PxTop + PxBottom);

		for(int i = 0; i < SliceCount; ++i)
		{
			const int SliceX0 = PxLeft + (i * PxWidth) / SliceCount;
			const int SliceX1 = PxLeft + ((i + 1) * PxWidth) / SliceCount;
			if(SliceX1 <= SliceX0)
				continue;

			float P = ComputeSliceRollProgress(i, SliceCount, ElapsedSeconds, false, 0.0f, MotionLevel);
			if(Closing)
				P = std::min(P, ComputeSliceRollProgress(i, SliceCount, ElapsedSeconds, true, CloseProgress, MotionLevel));
			const int DyPx = std::clamp(static_cast<int>(std::round(P * static_cast<float>(PxHeight))), 0, PxHeight);

			int SpanY0 = PxTop;
			int SpanY1 = PxBottom;
			// 运动中的切片若处在胶囊左右半圆端头内，按圆弧弦高收紧上下裁剪，防止滑入滑出的图形刺破圆角。
			if(DyPx > 0 && DyPx < PxHeight)
			{
				const float MidX = 0.5f * static_cast<float>(SliceX0 + SliceX1);
				const float EndInset = std::min(MidX - static_cast<float>(PxLeft), static_cast<float>(PxRight) - MidX);
				if(EndInset < RadiusPx)
				{
					const float Dx = RadiusPx - std::max(0.0f, EndInset);
					const float HalfChord = std::sqrt(std::max(1.0f, RadiusPx * RadiusPx - Dx * Dx));
					SpanY0 = std::max(PxTop, static_cast<int>(std::floor(MidPxY - HalfChord)));
					SpanY1 = std::min(PxBottom, static_cast<int>(std::ceil(MidPxY + HalfChord)));
				}
			}

			if(Result.m_Count > 0)
			{
				SSlicePixelSpan &Prev = Result.m_aSpans[Result.m_Count - 1];
				if(Prev.m_DyPx == DyPx && Prev.m_PxX1 == SliceX0 && Prev.m_PxY0 == SpanY0 && Prev.m_PxY1 == SpanY1)
				{
					Prev.m_PxX1 = SliceX1;
					Prev.m_HudX1 = Screen.m_TopLeft.x + static_cast<float>(SliceX1) * InvScaleX;
					continue;
				}
			}

			SSlicePixelSpan &Span = Result.m_aSpans[Result.m_Count++];
			Span.m_PxX0 = SliceX0;
			Span.m_PxX1 = SliceX1;
			Span.m_PxY0 = SpanY0;
			Span.m_PxY1 = SpanY1;
			Span.m_DyPx = DyPx;
			Span.m_FullHeightPx = PxHeight;
			Span.m_HudX0 = Screen.m_TopLeft.x + static_cast<float>(SliceX0) * InvScaleX;
			Span.m_HudX1 = Screen.m_TopLeft.x + static_cast<float>(SliceX1) * InvScaleX;
		}
		return Result;
	}

	struct SSwapRenderInput
	{
		const char *m_pRequesterName = "";
		const char *m_pTargetName = "";
		const CTeeRenderInfo *m_pRequesterTee = nullptr;
		const CTeeRenderInfo *m_pTargetTee = nullptr;
		IGraphics::CTextureHandle m_HookChainTexture;
		IGraphics::CTextureHandle m_HookHeadTexture;
		float m_ElapsedSeconds = 0.0f;
		bool m_Closing = false;
		float m_CloseProgress = 0.0f;
		double m_ClockSeconds = 0.0;
		float m_Alpha = 1.0f;
		int m_MotionLevel = 2;
	};

	using FDrawHeaderCallback = void (*)(const void *pUser, float Alpha, float ClipHudX0, float ClipHudX1);

	void RenderSliceRoll(IGraphics &Graphics, ITextRender &TextRender, CRenderTools &RenderTools, const CUIRect &HeaderRect, float Scale, const SSwapRenderInput &Input, FDrawHeaderCallback pfnDrawHeader, const void *pHeaderUser);

	template<typename TDrawHeader>
	inline void RenderSliceRoll(IGraphics &Graphics, ITextRender &TextRender, CRenderTools &RenderTools, const CUIRect &HeaderRect, float Scale, const SSwapRenderInput &Input, const TDrawHeader &DrawHeader)
	{
		auto Callback = [](const void *pUser, float Alpha, float ClipHudX0, float ClipHudX1) {
			(*static_cast<const TDrawHeader *>(pUser))(Alpha, ClipHudX0, ClipHudX1);
		};
		RenderSliceRoll(Graphics, TextRender, RenderTools, HeaderRect, Scale, Input, Callback, &DrawHeader);
	}
}

#endif
