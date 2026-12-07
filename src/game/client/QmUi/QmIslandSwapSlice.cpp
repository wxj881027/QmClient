#include "QmIslandSwapSlice.h"

#include "QmPieMenuRender.h"
#include "UiTextRenderState.h"
#include "UiTokens.h"

#include <game/client/render.h>

namespace
{
	bool OverlapsHudSpan(float ItemX0, float ItemX1, float ClipX0, float ClipX1, float Margin)
	{
		return ItemX1 + Margin >= ClipX0 && ItemX0 - Margin <= ClipX1;
	}

	struct SScopedMainBufferSliceState
	{
		IGraphics &m_Graphics;
		CScreenRect m_SavedScreen;
		bool m_Clipped = false;

		SScopedMainBufferSliceState(IGraphics &Graphics, const CScreenRect &SavedScreen) :
			m_Graphics(Graphics), m_SavedScreen(SavedScreen)
		{
		}

		void SetClipAndOffset(int PxX, int PxY, int PxW, int PxH, float OffsetY)
		{
			m_Graphics.ClipEnable(PxX, PxY, PxW, PxH);
			m_Clipped = true;
			m_Graphics.MapScreen(
				m_SavedScreen.m_TopLeft.x,
				m_SavedScreen.m_TopLeft.y - OffsetY,
				m_SavedScreen.m_BottomRight.x,
				m_SavedScreen.m_BottomRight.y - OffsetY);
		}

		~SScopedMainBufferSliceState()
		{
			m_Graphics.MapScreen(m_SavedScreen);
			if(m_Clipped)
				m_Graphics.ClipDisable();
		}
	};

	// 优先直接采用玩家当前游戏资源目录（assets/game 或 data/game.png）加载的 m_SpriteHookChain 与 m_SpriteHookHead，
	// 严格按 DDNet 原生 24x16（3:2）等比步进从矛头向左逐节拼接并精确裁剪左端，仅在贴图无效时回退程序化链环。
	void DrawHook(IGraphics &Graphics, const qm_island_swap::SSwapRenderInput &Input, float Start, float End, float Y, float HookH, float Scale, float Alpha, float ClipX0, float ClipX1)
	{
		using namespace ui_token::island_swap;
		const float Margin = 3.0f * Scale;
		if(!OverlapsHudSpan(Start, End, ClipX0, ClipX1, Margin))
			return;
		const float HeadW = HookH * 1.5f;
		if(End - Start < HeadW || HookH <= 0.0f)
			return;

		if(Input.m_HookChainTexture.IsValid() && !Input.m_HookChainTexture.IsNullTexture() &&
			Input.m_HookHeadTexture.IsValid() && !Input.m_HookHeadTexture.IsNullTexture())
		{
			const float TopY = Y - HookH * 0.5f;
			const float ChainRight = End - HeadW;
			if(ChainRight > Start)
			{
				Graphics.TextureSet(Input.m_HookChainTexture);
				Graphics.QuadsBegin();
				Graphics.SetColor(ui_token::color::NEUTRAL_WHITE.WithAlpha(Alpha));
				const int Segments = std::max(0, (int)std::ceil((ChainRight - Start - 0.01f) / HeadW));
				for(int Segment = 0; Segment < Segments; ++Segment)
				{
					const float SegRight = ChainRight - Segment * HeadW;
					const float SegLeft = SegRight - HeadW;
					const float ClampedLeft = std::max(Start, SegLeft);
					if(!OverlapsHudSpan(ClampedLeft, SegRight, ClipX0, ClipX1, Margin))
						continue;
					const float U0 = (ClampedLeft - SegLeft) / HeadW;
					Graphics.QuadsSetSubset(U0, 0.0f, 1.0f, 1.0f);
					const IGraphics::CQuadItem ChainQuad(ClampedLeft, TopY, SegRight - ClampedLeft, HookH);
					Graphics.QuadsDrawTL(&ChainQuad, 1);
				}
				Graphics.QuadsSetSubset(0.0f, 0.0f, 1.0f, 1.0f);
				Graphics.QuadsEnd();
			}

			if(OverlapsHudSpan(End - HeadW, End, ClipX0, ClipX1, Margin))
			{
				Graphics.TextureSet(Input.m_HookHeadTexture);
				Graphics.QuadsBegin();
				Graphics.SetColor(ui_token::color::NEUTRAL_WHITE.WithAlpha(Alpha));
				Graphics.QuadsSetSubset(0.0f, 0.0f, 1.0f, 1.0f);
				const IGraphics::CQuadItem HeadQuad(End - HeadW, TopY, HeadW, HookH);
				Graphics.QuadsDrawTL(&HeadQuad, 1);
				Graphics.QuadsEnd();
			}
			return;
		}

		const float ChainSpan = std::max(HookH * 0.9f, End - Start - HeadW * 0.78f);
		const int LinkCount = std::clamp(static_cast<int>(std::round(ChainSpan / (HookH * 1.28f))), 2, 18);
		const float LinkPitch = ChainSpan / static_cast<float>(LinkCount);
		const float OutlinePad = std::max(0.32f * Scale, HookH * 0.08f);
		const float LinkW = LinkPitch * 0.86f;
		const float LinkH = HookH * 0.72f;
		const float HoleW = std::max(OutlinePad * 1.5f, LinkW * 0.44f);
		const float HoleH = std::max(OutlinePad * 1.2f, LinkH * 0.34f);

		const float Pulse = qm_island_swap::ComputeDockPulse(Input.m_ElapsedSeconds, Input.m_Closing, Input.m_MotionLevel);
		const float TensionAmp = (Input.m_MotionLevel >= 2 && !Input.m_Closing && Pulse <= 0.0f) ? (0.28f * Scale) : 0.0f;
		const auto LinkCenterY = [&](float NormalizedT) -> float {
			if(TensionAmp <= 0.0f)
				return Y;
			const float Envelope = std::sin(NormalizedT * pi);
			const float Wave = std::sin(static_cast<float>(Input.m_ClockSeconds * 8.5 - NormalizedT * 7.0));
			return Y + Wave * Envelope * TensionAmp;
		};

		const ColorRGBA InkColor = FALLBACK_CHAIN_INK.WithAlpha(Alpha);
		const ColorRGBA SteelColor = FALLBACK_CHAIN_STEEL.WithAlpha(Alpha);
		const ColorRGBA HighlightColor = FALLBACK_CHAIN_HIGHLIGHT.WithAlpha(Alpha);
		const ColorRGBA RimShineColor = FALLBACK_CHAIN_HIGHLIGHT.WithAlpha(0.55f * Alpha);
		const ColorRGBA HoleColor = FALLBACK_HOLE_BG.WithAlpha(Alpha);

		// 1. 椭圆正面链环（外描边 -> 钢体 -> 顶部高光 -> 镂空内孔）
		for(int i = 0; i < LinkCount; ++i)
		{
			const float LinkX = Start + (static_cast<float>(i) + 0.07f) * LinkPitch;
			if(!OverlapsHudSpan(LinkX, LinkX + LinkW, ClipX0, ClipX1, Margin))
				continue;
			const float T = (static_cast<float>(i) + 0.5f) / static_cast<float>(LinkCount);
			const float Cy = LinkCenterY(T);
			Graphics.DrawRect(LinkX - OutlinePad, Cy - LinkH * 0.5f - OutlinePad, LinkW + OutlinePad * 2.0f, LinkH + OutlinePad * 2.0f,
				InkColor, IGraphics::CORNER_ALL, (LinkH + OutlinePad * 2.0f) * 0.5f);
			Graphics.DrawRect(LinkX, Cy - LinkH * 0.5f, LinkW, LinkH,
				SteelColor, IGraphics::CORNER_ALL, LinkH * 0.5f);
			Graphics.DrawRect(LinkX + LinkW * 0.14f, Cy - LinkH * 0.42f, LinkW * 0.72f, LinkH * 0.22f,
				RimShineColor, IGraphics::CORNER_ALL, LinkH * 0.11f);
			Graphics.DrawRect(LinkX + (LinkW - HoleW) * 0.5f, Cy - HoleH * 0.5f, HoleW, HoleH,
				HoleColor, IGraphics::CORNER_ALL, HoleH * 0.5f);
		}

		// 2. 咬合横销（侧立链节把相邻正面链环内孔扣紧，最后一节扣入矛头尾环）
		const float PinW = LinkPitch * 0.46f;
		const float PinH = HookH * 0.24f;
		for(int i = 0; i < LinkCount; ++i)
		{
			const float PinCenterX = Start + (static_cast<float>(i) + 1.0f) * LinkPitch;
			const float PinX = PinCenterX - PinW * 0.5f;
			if(!OverlapsHudSpan(PinX, PinX + PinW, ClipX0, ClipX1, Margin))
				continue;
			const float T = std::min(1.0f, (static_cast<float>(i) + 1.0f) / static_cast<float>(LinkCount));
			const float Cy = LinkCenterY(T);
			Graphics.DrawRect(PinX - OutlinePad * 0.8f, Cy - PinH * 0.5f - OutlinePad * 0.8f, PinW + OutlinePad * 1.6f, PinH + OutlinePad * 1.6f,
				InkColor, IGraphics::CORNER_ALL, (PinH + OutlinePad * 1.6f) * 0.5f);
			Graphics.DrawRect(PinX, Cy - PinH * 0.5f, PinW, PinH,
				HighlightColor, IGraphics::CORNER_ALL, PinH * 0.5f);
		}

		// 3. DDNet 菱形倒刺矛头（上下双斜面金属切光 + 尾环栓孔）
		const float TipX = End;
		const float BarbX = End - HeadW * 0.80f;
		const float NotchX = End - HeadW * 0.60f;
		const float CollarX = End - HeadW;
		if(OverlapsHudSpan(CollarX, TipX, ClipX0, ClipX1, Margin))
		{
			const float HalfBarbH = HookH * 0.56f;
			const float CollarD = HookH * 0.52f;
			Graphics.DrawRect(CollarX - OutlinePad, Y - CollarD * 0.5f - OutlinePad, CollarD + OutlinePad * 2.0f, CollarD + OutlinePad * 2.0f,
				InkColor, IGraphics::CORNER_ALL, (CollarD + OutlinePad * 2.0f) * 0.5f);
			Graphics.DrawRect(CollarX, Y - CollarD * 0.5f, CollarD, CollarD,
				SteelColor, IGraphics::CORNER_ALL, CollarD * 0.5f);

			Graphics.TextureClear();
			Graphics.QuadsBegin();
			Graphics.SetColor(InkColor);
			const IGraphics::CFreeformItem SpearOutlineTop(
				NotchX - OutlinePad * 1.2f, Y,
				BarbX - OutlinePad * 0.8f, Y - HalfBarbH - OutlinePad * 1.1f,
				TipX + OutlinePad * 1.3f, Y,
				TipX + OutlinePad * 1.3f, Y);
			const IGraphics::CFreeformItem SpearOutlineBot(
				NotchX - OutlinePad * 1.2f, Y,
				TipX + OutlinePad * 1.3f, Y,
				BarbX - OutlinePad * 0.8f, Y + HalfBarbH + OutlinePad * 1.1f,
				TipX + OutlinePad * 1.3f, Y);
			Graphics.QuadsDrawFreeform(&SpearOutlineTop, 1);
			Graphics.QuadsDrawFreeform(&SpearOutlineBot, 1);

			// 上斜面亮钢受光面、下斜面暗钢背光面，形成立体棱线
			Graphics.SetColor(HighlightColor);
			const IGraphics::CFreeformItem BladeTop(
				NotchX, Y,
				BarbX, Y - HalfBarbH,
				TipX, Y,
				TipX, Y);
			Graphics.QuadsDrawFreeform(&BladeTop, 1);

			Graphics.SetColor(SteelColor);
			const IGraphics::CFreeformItem BladeBot(
				NotchX, Y,
				TipX, Y,
				BarbX, Y + HalfBarbH,
				TipX, Y);
			Graphics.QuadsDrawFreeform(&BladeBot, 1);
			Graphics.QuadsEnd();

			const float EyeD = std::max(OutlinePad * 1.2f, CollarD * 0.38f);
			Graphics.DrawRect(CollarX + (CollarD - EyeD) * 0.5f, Y - EyeD * 0.5f, EyeD, EyeD,
				HoleColor, IGraphics::CORNER_ALL, EyeD * 0.5f);
		}
	}

	void DrawSwap(IGraphics &Graphics, ITextRender &TextRender, CRenderTools &RenderTools, const CUIRect &Rect, float Scale, const qm_island_swap::SSwapRenderInput &Input, float Alpha, float ClipX0, float ClipX1)
	{
		const CUiScopedTextRenderState TextState(TextRender);
		const float Margin = 4.0f * Scale;
		const float Size = 11.4f * Scale;
		const float Y = Rect.y + Rect.h * 0.5f;
		const float Left = Rect.x + 3.2f * Scale + Size * 0.5f;
		const float Right = Rect.x + Rect.w - (Left - Rect.x);
		const auto DrawTee = [&](const CTeeRenderInfo *pInfo, float X, float Direction) {
			if(pInfo && OverlapsHudSpan(X - Size * 0.65f, X + Size * 0.65f, ClipX0, ClipX1, Margin))
			{
				CTeeRenderInfo Info = *pInfo;
				Info.m_Size = Size;
				RenderTools.RenderIdleTeeAtCenter(&Info, vec2(X, Y), EMOTE_NORMAL, vec2(Direction, 0.0f), Alpha);
			}
		};
		DrawTee(Input.m_pRequesterTee, Left, 1.0f);
		DrawTee(Input.m_pTargetTee, Right, -1.0f);

		const float Font = 4.6f * Scale;
		const float Gap = 1.6f * Scale;
		const float Start = Left + Size * 0.5f + Gap;
		const float End = Right - Size * 0.5f - Gap;
		const float MinHookReserve = 18.0f * Scale;
		const float MaxName = std::max(0.0f, (End - Start - MinHookReserve - Gap * 2.0f) * 0.42f);
		const float LeftName = std::min(MaxName, TextRender.TextWidth(Font, Input.m_pRequesterName));
		const float RightName = Rect.w >= 88.0f * Scale ? std::min(MaxName, TextRender.TextWidth(Font, Input.m_pTargetName)) : 0.0f;
		const auto DrawName = [&](const char *pName, float X, float Width, ColorRGBA Color) {
			if(Width <= 0.0f || !pName || pName[0] == '\0' || !OverlapsHudSpan(X, X + Width, ClipX0, ClipX1, Margin))
				return;
			CTextCursor Cursor;
			Cursor.SetPosition(vec2(X, Y - Font * 0.5f - 0.35f * Scale));
			Cursor.m_FontSize = Font;
			Cursor.m_LineWidth = Width + 0.5f;
			Cursor.m_Flags = TEXTFLAG_RENDER | TEXTFLAG_ELLIPSIS_AT_END;
			TextRender.TextColor(Color.WithMultipliedAlpha(Alpha));
			TextRender.TextEx(&Cursor, pName);
		};
		DrawName(Input.m_pRequesterName, Start, LeftName, ui_token::island_swap::REQUESTER_NAME);
		if(RightName > 0.0f)
			DrawName(Input.m_pTargetName, End - RightName, RightName, ui_token::island_swap::TARGET_NAME);

		const float HookStart = Start + (LeftName > 0.0f ? LeftName + Gap : 0.0f);
		const float HookEnd = End - (RightName > 0.0f ? RightName + Gap : 0.0f);
		DrawHook(Graphics, Input, HookStart, HookEnd, Y, std::min(6.8f * Scale, Rect.h * 0.46f), Scale, Alpha, ClipX0, ClipX1);

		const float Pulse = qm_island_swap::ComputeDockPulse(Input.m_ElapsedSeconds, Input.m_Closing, Input.m_MotionLevel);
		if(Pulse > 0.0f && Pulse < 1.0f)
		{
			const float R = Size * (0.48f + 0.22f * Pulse);
			if(OverlapsHudSpan(Right - R, Right + R, ClipX0, ClipX1, Margin))
			{
				qm_pie_menu_ui::DrawSector(&Graphics, vec2(Right, Y), R - 0.7f * Scale, R, 0.0f, 360.0f, 360.0f,
					ui_token::island_swap::DOCK_PULSE_RING.WithMultipliedAlpha((1.0f - Pulse) * Alpha));
			}
		}
	}
}

void qm_island_swap::RenderSliceRoll(IGraphics &Graphics, ITextRender &TextRender, CRenderTools &RenderTools, const CUIRect &HeaderRect, float Scale, const SSwapRenderInput &Input, FDrawHeaderCallback pfnDrawHeader, const void *pHeaderUser)
{
	const float Alpha = std::clamp(Input.m_Alpha, 0.0f, 1.0f);
	if(Alpha <= 0.001f || HeaderRect.w <= 0.0f || HeaderRect.h <= 0.0f)
		return;

	// 开启本帧文本容器绘制缓存：合并静止区与 1~2 条活动切片共享完全相同的字形像素缩放与顶点缓冲，
	// 帧间与切片间 100% 命中 GPU 容器，零容器重建、零离屏 FBO、零二次线性重采样模糊。
	const ITextRender::CScopedDrawCache ScopedTextCache(TextRender);

	const CScreenRect SavedScreen = Graphics.GetScreen();
	const SMergedSliceSpans Merged = BuildMergedSliceSpans(
		HeaderRect, SavedScreen, Graphics.ScreenWidth(), Graphics.ScreenHeight(),
		Scale, Input.m_ElapsedSeconds, Input.m_Closing, Input.m_CloseProgress, Input.m_MotionLevel);

	if(Merged.m_Count <= 0)
	{
		DrawSwap(Graphics, TextRender, RenderTools, HeaderRect, Scale, Input, Alpha, HeaderRect.x, HeaderRect.x + HeaderRect.w);
		return;
	}

	const float ScreenH = SavedScreen.m_BottomRight.y - SavedScreen.m_TopLeft.y;
	const float PixelToHudY = Graphics.ScreenHeight() > 0 ? ScreenH / static_cast<float>(Graphics.ScreenHeight()) : 0.0f;
	SScopedMainBufferSliceState SliceScope(Graphics, SavedScreen);

	for(int i = 0; i < Merged.m_Count; ++i)
	{
		const SSlicePixelSpan &Span = Merged.m_aSpans[i];
		if(Span.WidthPx() <= 0 || Span.HeightPx() <= 0)
			continue;

		if(Span.m_DyPx <= 0)
		{
			if(pfnDrawHeader)
			{
				SliceScope.SetClipAndOffset(Span.m_PxX0, Span.m_PxY0, Span.WidthPx(), Span.HeightPx(), 0.0f);
				pfnDrawHeader(pHeaderUser, Alpha, Span.m_HudX0, Span.m_HudX1);
			}
		}
		else if(Span.m_DyPx >= Span.m_FullHeightPx)
		{
			SliceScope.SetClipAndOffset(Span.m_PxX0, Span.m_PxY0, Span.WidthPx(), Span.HeightPx(), 0.0f);
			DrawSwap(Graphics, TextRender, RenderTools, HeaderRect, Scale, Input, Alpha, Span.m_HudX0, Span.m_HudX1);
		}
		else
		{
			const float P = Span.RollProgress();
			if(pfnDrawHeader)
			{
				const float HeaderOffsetY = static_cast<float>(Span.m_DyPx) * PixelToHudY;
				SliceScope.SetClipAndOffset(Span.m_PxX0, Span.m_PxY0, Span.WidthPx(), Span.HeightPx(), HeaderOffsetY);
				pfnDrawHeader(pHeaderUser, Alpha, Span.m_HudX0, Span.m_HudX1);
				// 滚筒下翻背光暗影：只叠一层极轻半透明遮罩，不改文字自身颜色以保持文本 GPU 容器 100% 缓存命中。
				Graphics.DrawRect(Span.m_HudX0, HeaderRect.y, Span.m_HudX1 - Span.m_HudX0, HeaderRect.h,
					ui_token::island_swap::FALLBACK_HOLE_BG.WithAlpha(0.32f * P * Alpha), 0, 0.0f);
			}
			const float SwapOffsetY = static_cast<float>(Span.m_DyPx - Span.m_FullHeightPx) * PixelToHudY;
			SliceScope.SetClipAndOffset(Span.m_PxX0, Span.m_PxY0, Span.WidthPx(), Span.HeightPx(), SwapOffsetY);
			DrawSwap(Graphics, TextRender, RenderTools, HeaderRect, Scale, Input, Alpha, Span.m_HudX0, Span.m_HudX1);
		}
	}
}
