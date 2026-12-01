#include "QmIslandIdleEasterEgg.h"

#include <engine/graphics.h>

namespace
{
	float Ramp(float Time, float Start, float End)
	{
		const float T = std::clamp((Time - Start) / (End - Start), 0.0f, 1.0f);
		return T * T * (3.0f - 2.0f * T);
	}

	// 线段和椭圆都写入当前未贴图四边形批次，沿用 HUD 的坐标映射。
	void Ellipse(IGraphics &Graphics, vec2 Center, vec2 Radii, ColorRGBA Color)
	{
		Graphics.SetColor(Color);
		for(int i = 0; i < 16; i += 2)
		{
			const auto Point = [&](int Index) { return Center + direction(Index * pi / 8.0f) * Radii; };
			const IGraphics::CFreeformItem Arc(Center, Point(i), Point(i + 2), Point(i + 1));
			Graphics.QuadsDrawFreeform(&Arc, 1);
		}
	}

	void Stroke(IGraphics &Graphics, vec2 Start, vec2 End, float Width, ColorRGBA Color)
	{
		const vec2 Delta = End - Start;
		const float Length = length(Delta);
		if(Length < 0.001f)
			return;
		const vec2 Normal = vec2(-Delta.y, Delta.x) * (0.5f * Width / Length);
		Graphics.SetColor(Color);
		const IGraphics::CFreeformItem Quad(Start - Normal, End - Normal, Start + Normal, End + Normal);
		Graphics.QuadsDrawFreeform(&Quad, 1);
	}

	void DrawDrip(IGraphics &Graphics, const CUIRect &Shell, float T, float Extension, ColorRGBA Background)
	{
		using namespace ui_token::island_idle;
		const vec2 Root(Shell.x + Shell.w * 0.5f, Shell.y + Shell.h - 0.2f);
		const float Grow = Ramp(T, 0.0f, 1.1f);
		const float FreeFall = std::clamp((T - 1.35f) / 2.25f, 0.0f, 1.0f);
		const float Radius = Shell.h * DRIP_RADIUS_RATIO * Grow;
		const float Offset = (0.42f * Grow + DRIP_TRAVEL_RATIO * FreeFall * FreeFall) * Shell.h * Extension;
		const float Fade = 1.0f - Ramp(T, 2.45f, 3.6f);
		const float Snap = Ramp(T, 1.1f, 1.35f);
		const float BridgeLength = Offset * (1.0f - Snap);
		const auto Ink = Background.WithMultipliedAlpha(Fade);
		if(BridgeLength > 0.0f)
		{
			vec2 Prev = Root;
			float PrevRadius = Radius * 1.6f;
			Graphics.SetColor(Ink);
			for(int i = 1; i <= 10; ++i)
			{
				const float U = i / 10.0f;
				const vec2 Next = Root + vec2(0.0f, U * BridgeLength);
				const float R = Radius * ((1.0f - U) * (1.0f - U) * 1.6f + U * U * 0.85f) * (1.0f - Snap * U);
				const IGraphics::CFreeformItem Band(Prev - vec2(PrevRadius, 0), Prev + vec2(PrevRadius, 0),
					Next - vec2(R, 0), Next + vec2(R, 0));
				Graphics.QuadsDrawFreeform(&Band, 1);
				Prev = Next;
				PrevRadius = R;
			}
		}
		const float Stretch = 1.0f + 0.45f * (Snap + FreeFall);
		Ellipse(Graphics, Root + vec2(0, Offset), vec2(Radius / std::sqrt(Stretch), Radius * Stretch), Ink);
	}

	void DrawSleep(IGraphics &Graphics, const CUIRect &Shell, float T, float Extension, float Alpha)
	{
		using namespace ui_token::island_idle;
		for(int i = 0; i < 3; ++i)
		{
			const float Age = (T - i * 1.05f) / 3.4f;
			if(Age <= 0.0f || Age >= 1.0f)
				continue;
			const float Opacity = Alpha * Ramp(Age, 0.0f, 0.16f) * (1.0f - Ramp(Age, 0.62f, 1.0f));
			const float R = Shell.h * (0.08f + 0.025f * i) * (1.0f + Age * 0.4f);
			vec2 Center = vec2(Shell.x + Shell.w - Shell.h * 0.5f, Shell.y + R) +
				      vec2(0.48f * Age + 0.09f * std::sin(Age * 5.0f), -0.96f * Age) * (Shell.h * Extension);
			// 贴在屏幕顶边时把向上的剩余行程转向右侧。
			const float Top = Graphics.GetScreen().m_TopLeft.y + R;
			if(Center.y < Top)
			{
				Center.x += Top - Center.y;
				Center.y = Top;
			}
			Ellipse(Graphics, Center, vec2(R, R), BUBBLE.WithMultipliedAlpha(Opacity));
			const auto Ink = SLEEP_INK.WithMultipliedAlpha(Opacity);
			const vec2 TL = Center - vec2(0.39f, 0.44f) * R, BR = Center + vec2(0.39f, 0.44f) * R;
			const vec2 TR(BR.x, TL.y), BL(TL.x, BR.y);
			Stroke(Graphics, TL, TR, R * 0.19f, Ink);
			Stroke(Graphics, TR, BL, R * 0.19f, Ink);
			Stroke(Graphics, BL, BR, R * 0.19f, Ink);
		}
	}
}

void CQmIslandIdleEasterEgg::RenderOverlay(IGraphics &Graphics, const CUIRect &Shell, ColorRGBA Background, float Alpha) const
{
	if(m_Kind == EKind::NONE || Shell.h <= 0.0f || Shell.w <= 0.0f || Alpha <= 0.0f)
		return;
	Graphics.TextureClear();
	Graphics.QuadsBegin();
	const float Opacity = RecoveryAlpha() * Alpha;
	switch(m_Kind)
	{
	case EKind::LIQUID_DRIP: DrawDrip(Graphics, Shell, m_Elapsed, m_Extension, Background.WithMultipliedAlpha(Opacity)); break;
	case EKind::DOZE_ZZZ: DrawSleep(Graphics, Shell, m_Elapsed, m_Extension, Opacity); break;
	case EKind::NONE: break;
	}
	Graphics.QuadsEnd();
}
