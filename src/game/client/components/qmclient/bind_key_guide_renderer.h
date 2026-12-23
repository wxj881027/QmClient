#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEY_GUIDE_RENDERER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEY_GUIDE_RENDERER_H

#include "bind_key_guide.h"

#include <engine/graphics.h>

#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/UiContext.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/ui.h>

#include <iterator>

namespace qm_bind_studio
{
	inline void DrawKeyGuideLine(CUi &Ui, const SKeyGuide &Guide, float Scale, float Alpha)
	{
		const vec2 Direction = normalize(Guide.m_Dock - Guide.m_Anchor);
		const vec2 Normal(-Direction.y, Direction.x);

		Ui.FlushQuadBatch();
		IGraphics &Graphics = *Ui.Graphics();
		const vec2 Span = Graphics.GetScreen().Size();
		const float Pixel = std::max(Span.x / std::max(1, Graphics.ScreenWidth()), Span.y / std::max(1, Graphics.ScreenHeight()));
		const float Core = std::max(0.44f * Scale, 0.45f * Pixel);
		const float Rim = Core + std::max(0.64f * Scale, Pixel);
		Graphics.TextureClear();
		Graphics.QuadsBegin();
		const auto Band = [&](float From, float To, ColorRGBA Inner, ColorRGBA Outer) {
			// 白芯和两侧辉光共用同一条直线，每条色带从键帽直接画到浮窗。
			const IGraphics::CFreeformItem Quad(
				Guide.m_Anchor + Normal * From, Guide.m_Dock + Normal * From,
				Guide.m_Anchor + Normal * To, Guide.m_Dock + Normal * To);
			const IGraphics::CColorVertex aColors[] = {{0, Inner}, {1, Inner}, {2, Outer}, {3, Outer}};
			Graphics.SetColorVertex(aColors, std::size(aColors));
			Graphics.QuadsDrawFreeform(&Quad, 1);
		};
		// 指示线跟随当前界面强调色，芯部自动取高对比前景色，不再写死蓝白。
		const ColorRGBA Accent = ResolveConfiguredAccentColor();
		const ColorRGBA GuideCore = ResolveUiSurfaceForeground(Accent);
		const auto White = Ui.ScaleControlAlpha(GuideCore.WithAlpha(Alpha));
		const auto Blue = Ui.ScaleControlAlpha(Accent.WithAlpha(0.80f * Alpha));
		const auto Halo = Blue.WithMultipliedAlpha(0.29f);
		Band(-Core, Core, White, White);
		for(const float Side : {-1.0f, 1.0f})
		{
			Band(Side * Core, Side * Rim, White, Blue);
			Band(Side * Rim, Side * (Rim + 1.5f * Scale), Blue, Halo);
			Band(Side * (Rim + 1.5f * Scale), Side * (Rim + 5.5f * Scale), Halo, Halo.WithAlpha(0.0f));
		}
		Graphics.SetColor(ui_token::color::NEUTRAL_WHITE);
		Graphics.QuadsEnd();

		const auto Dot = [&](vec2 Center, float Size) {
			const CUIRect Rect{Center.x - Size, Center.y - Size, Size * 2.0f, Size * 2.0f};
			SRoundedGlowParams Glow;
			Glow.m_Radius = Size;
			Glow.m_Spread = 5.0f * Scale;
			Glow.m_Falloff = 2.0f;
			DrawRoundedSurfaceGlow(&Ui, Rect, Blue, Glow);
			DrawRoundedSurface(&Ui, Rect, White, Blue, Size, Scale);
		};
		Dot(Guide.m_Anchor, 3.0f * Scale);
		Dot(Guide.m_Dock, 2.25f * Scale);
	}

	inline void RenderKeyGuide(CUi &Ui, CUiV2AnimationRuntime &Anim, const SKeyboard2D &Keyboard,
		const SKeyboard2DPointer &Pointer, const CUIRect &TemporaryKey, int Key, float Scale)
	{
		const auto Node = BuildUiAnimNodeKey(MakeUiScopeHash("qm_bind_key_guide"), 1);
		const auto &Fade = ui_token::motion::HOVER_FADE;
		const float Alpha = Ui.RenderOnly() ? Anim.GetValue(Node, EUiAnimProperty::ALPHA) :
						      ResolveUiAnimValue(Anim, Node, EUiAnimProperty::ALPHA, Pointer.Locked() ? 1.0f : 0.0f, Fade.m_DurationSec, Fade.m_Easing);
		if(!Pointer.Locked() || Ui.DrawingSuppressed() || Alpha <= 0.0f || Key == KEY_UNKNOWN)
			return;

		const auto Camera = TemporaryKey.w > 0.0f ? SKeyboard2DCamera(Keyboard.m_Layout, TemporaryKey.Center(), 0.0f) : Pointer.Camera(Keyboard.m_Layout);
		const auto Guide = LayoutKeyGuide(Keyboard.m_Canvas, Keyboard.m_Inspector, Camera,
			TemporaryKey.w > 0.0f ? TemporaryKey : Keyboard.KeyBounds(Key), Scale);
		if(Guide.Visible())
			DrawKeyGuideLine(Ui, Guide, Scale, Alpha);
	}
}

#endif
