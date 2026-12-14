#ifndef GAME_MAP_QM_OUTLINE_GRADIENT_RENDER_H
#define GAME_MAP_QM_OUTLINE_GRADIENT_RENDER_H

#include <engine/graphics.h>

#include <game/map/qm_outline_gradient.h>

#include <span>

namespace qm_outline
{
	struct SOutlineVertex
	{
		vec2 m_Pos;
		float m_Alpha;
	};

	inline int ClipOutline(std::span<const SOutlineVertex> Input, std::array<SOutlineVertex, 8> &aOutput, float Boundary, bool KeepRight)
	{
		if(Input.empty())
			return 0;
		int Count = 0;
		auto Previous = Input.back();
		for(const auto &Current : Input)
		{
			const float From = Previous.m_Pos.x - Boundary;
			const float To = Current.m_Pos.x - Boundary;
			if((From < 0.0f && To > 0.0f) || (From > 0.0f && To < 0.0f))
			{
				const float T = From / (From - To);
				aOutput[Count++] = {{Boundary, mix(Previous.m_Pos.y, Current.m_Pos.y, T)}, mix(Previous.m_Alpha, Current.m_Alpha, T)};
			}
			if(KeepRight ? To >= 0.0f : To <= 0.0f)
				aOutput[Count++] = Current;
			Previous = Current;
		}
		return Count;
	}

	template<typename TDraw>
	inline void VisitGradientQuad(const SBrush &Brush, const std::array<vec2, 4> &aPoints, float Alpha, float FarAlpha, TDraw &&Draw)
	{
		const auto EmitQuad = [&](const SOutlineVertex &A, const SOutlineVertex &B, const SOutlineVertex &C, const SOutlineVertex &D) {
			const IGraphics::CColorVertex aColors[] = {
				{0, Brush.At(A.m_Pos.x, A.m_Alpha)},
				{1, Brush.At(B.m_Pos.x, B.m_Alpha)},
				{2, Brush.At(D.m_Pos.x, D.m_Alpha)},
				{3, Brush.At(C.m_Pos.x, C.m_Alpha)},
			};
			const IGraphics::CFreeformItem Item(A.m_Pos, B.m_Pos, D.m_Pos, C.m_Pos);
			Draw(aColors, Item);
		};
		const std::array<SOutlineVertex, 4> aInput = {{{aPoints[0], Alpha}, {aPoints[1], Alpha}, {aPoints[2], FarAlpha}, {aPoints[3], FarAlpha}}};
		const float MinX = std::min({aPoints[0].x, aPoints[1].x, aPoints[2].x, aPoints[3].x});
		const float MaxX = std::max({aPoints[0].x, aPoints[1].x, aPoints[2].x, aPoints[3].x});
		const int Steps = Brush.m_pGradient->Steps();
		const float StepWidth = (Brush.m_Right - Brush.m_Left) / Steps;
		const int First = std::clamp((int)std::floor((MinX - Brush.m_Left) / StepWidth) + 1, 0, Steps + 1);
		const float FirstX = Brush.m_Left + First * StepWidth;
		if(First > Steps || FirstX >= MaxX)
		{
			EmitQuad(aInput[0], aInput[1], aInput[2], aInput[3]);
			return;
		}

		// 在采样点切开几何，同一 X 的接缝一定从同一段取色。
		float Left = MinX;
		for(int Sample = First; Left < MaxX; ++Sample)
		{
			const float Right = Sample <= Steps ? std::min(MaxX, Brush.m_Left + Sample * StepWidth) : MaxX;
			if(Right <= Left)
				continue;
			std::array<SOutlineVertex, 8> aLeft;
			std::array<SOutlineVertex, 8> aStrip;
			const int NumLeft = ClipOutline(aInput, aLeft, Left, true);
			const int NumStrip = ClipOutline(std::span(aLeft).first(NumLeft), aStrip, Right, false);
			if(NumStrip == 4)
				EmitQuad(aStrip[0], aStrip[1], aStrip[2], aStrip[3]);
			else
			{
				for(int i = 1; i + 1 < NumStrip; ++i)
					EmitQuad(aStrip[0], aStrip[i], aStrip[i + 1], aStrip[i + 1]);
			}
			Left = Right;
		}
	}

	inline void DrawGradientQuad(IGraphics *pGraphics, const SBrush &Brush, const std::array<vec2, 4> &aPoints, float Alpha, float FarAlpha)
	{
		pGraphics->QuadsSetSubset(0.0f, 0.0f, 1.0f, 1.0f);
		VisitGradientQuad(Brush, aPoints, Alpha, FarAlpha, [&](const auto &aColors, const auto &Item) {
			pGraphics->SetColorVertex(aColors, std::size(aColors));
			pGraphics->QuadsDrawFreeform(&Item, 1);
		});
	}

	inline void DrawGradientRect(IGraphics *pGraphics, const SBrush &Brush, const IGraphics::CQuadItem &Rect, float Alpha)
	{
		const float Right = Rect.m_X + Rect.m_Width;
		const float Bottom = Rect.m_Y + Rect.m_Height;
		DrawGradientQuad(pGraphics, Brush, {vec2(Rect.m_X, Rect.m_Y), vec2(Right, Rect.m_Y), vec2(Right, Bottom), vec2(Rect.m_X, Bottom)}, Alpha, Alpha);
	}
}

#endif
