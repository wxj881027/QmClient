#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEY_GUIDE_RENDERER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEY_GUIDE_RENDERER_H

#include "bind_key_guide.h"

#include <engine/graphics.h>

#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/UiContext.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTextRenderState.h>
#include <game/client/components/tooltips.h>
#include <game/client/ui.h>

#include <array>
#include <iterator>

namespace qm_bind_studio
{
	inline void DrawKeyGuideLine(CUi &Ui, const SKeyGuide &Guide, float Scale, float Alpha)
	{
		using namespace ui_token::bind_studio;
		const vec2 First = Guide.m_Bend - Guide.m_Anchor;
		const vec2 Last = Guide.m_Dock - Guide.m_Bend;
		const float Radius = std::min({6.0f * Scale, length(First) * 0.45f, length(Last) * 0.45f});
		if(Radius <= 0.0f)
			return;
		const vec2 Entry = Guide.m_Bend - normalize(First) * Radius;
		const vec2 Exit = Guide.m_Bend + normalize(Last) * Radius;
		// 折角用短二次曲线过渡。相邻的色带共用顶点，避免半透明辉光在接缝处叠亮。
		constexpr size_t Steps = 6;
		std::array<vec2, Steps + 3> aPoints;
		aPoints.front() = Guide.m_Anchor;
		aPoints.back() = Guide.m_Dock;
		for(size_t i = 0; i <= Steps; ++i)
		{
			const float T = static_cast<float>(i) / Steps;
			aPoints[i + 1] = Entry * ((1.0f - T) * (1.0f - T)) + Guide.m_Bend * (2.0f * T * (1.0f - T)) + Exit * (T * T);
		}
		std::array<vec2, Steps + 3> aNormals;
		for(size_t i = 0; i < aPoints.size(); ++i)
		{
			const vec2 Before = i == 0 ? First : aPoints[i] - aPoints[i - 1];
			const vec2 After = i + 1 == aPoints.size() ? Last : aPoints[i + 1] - aPoints[i];
			const vec2 Direction = normalize(normalize(Before) + normalize(After));
			aNormals[i] = vec2(-Direction.y, Direction.x);
		}

		Ui.FlushQuadBatch();
		IGraphics &Graphics = *Ui.Graphics();
		const vec2 Span = Graphics.GetScreen().Size();
		const float Pixel = std::max(Span.x / std::max(1, Graphics.ScreenWidth()), Span.y / std::max(1, Graphics.ScreenHeight()));
		const float Core = std::max(0.44f * Scale, 0.45f * Pixel);
		const float Rim = Core + std::max(0.64f * Scale, Pixel);
		Graphics.TextureClear();
		Graphics.QuadsBegin();
		const auto Band = [&](float From, float To, ColorRGBA Inner, ColorRGBA Outer) {
			std::array<IGraphics::CFreeformItem, Steps + 2> aBand;
			for(size_t i = 0; i < aBand.size(); ++i)
			{
				aBand[i] = IGraphics::CFreeformItem(
					aPoints[i] + aNormals[i] * From, aPoints[i + 1] + aNormals[i + 1] * From,
					aPoints[i] + aNormals[i] * To, aPoints[i + 1] + aNormals[i + 1] * To);
			}
			const IGraphics::CColorVertex aColors[] = {{0, Inner}, {1, Inner}, {2, Outer}, {3, Outer}};
			Graphics.SetColorVertex(aColors, std::size(aColors));
			Graphics.QuadsDrawFreeform(aBand.data(), static_cast<int>(aBand.size()));
		};
		const auto White = Ui.ScaleControlAlpha(GUIDE_CORE.WithAlpha(Alpha));
		const auto Blue = Ui.ScaleControlAlpha(GUIDE_GLOW.WithAlpha(0.80f * Alpha));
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

	inline void RenderKeyGuide(CUi &Ui, CUiV2AnimationRuntime &Anim, CTooltips &Tooltips, const SKeyboard2D &Keyboard,
		const SKeyboard2DPointer &Pointer, const CUIRect &TemporaryKey, int Key, const char *pText, float Scale)
	{
		using namespace ui_token::bind_studio;
		const auto Node = BuildUiAnimNodeKey(MakeUiScopeHash("qm_bind_key_guide"), 1);
		const auto &Fade = ui_token::motion::HOVER_FADE;
		const float Alpha = Ui.RenderOnly() ? Anim.GetValue(Node, EUiAnimProperty::ALPHA) :
						      ResolveUiAnimValue(Anim, Node, EUiAnimProperty::ALPHA, Pointer.Locked() ? 1.0f : 0.0f, Fade.m_DurationSec, Fade.m_Easing);
		if(!Pointer.Locked() || Ui.DrawingSuppressed() || Alpha <= 0.0f || Key == KEY_UNKNOWN)
			return;

		const float FontSize = GUIDE_TEXT_HEIGHT * Scale;
		const float TextWidth = Ui.TextRender()->TextWidth(FontSize, pText);
		const auto Camera = TemporaryKey.w > 0.0f ? SKeyboard2DCamera(Keyboard.m_Layout, TemporaryKey.Center(), 0.0f) : Pointer.Camera(Keyboard.m_Layout);
		const auto Guide = LayoutKeyGuide(Keyboard.m_Canvas, Keyboard.m_Inspector, Camera,
			TemporaryKey.w > 0.0f ? TemporaryKey : Keyboard.KeyBounds(Key), TextWidth, Scale);
		if(!Guide.Visible())
			return;

		DrawKeyGuideLine(Ui, Guide, Scale, Alpha);
		DrawRoundedSurface(&Ui, Guide.m_Label, GUIDE_LABEL.WithAlpha(GUIDE_LABEL.a * Alpha),
			GUIDE_GLOW.WithAlpha(0.70f * Alpha), Guide.m_Label.h * 0.36f, BORDER_WIDTH);
		SLabelProperties Props;
		Props.m_MaxWidth = Guide.m_Label.w - 2.0f * GUIDE_LABEL_PADDING * Scale;
		Props.m_EllipsisAtEnd = true;
		Props.m_MinimumFontSize = FontSize;
		CUiScopedTextRenderState TextState(*Ui.TextRender());
		Ui.TextRender()->TextColor(Ui.ScaleControlAlpha(GUIDE_CORE.WithAlpha(Alpha)));
		Ui.TextRender()->TextOutlineColor(ui_token::color::COLOR_TRANSPARENT);
		Ui.DoLabel(&Guide.m_Label, pText, FontSize, TEXTALIGN_MC, Props);
		if(TextWidth > Props.m_MaxWidth && !Ui.RenderOnly())
		{
			static char s_GuideTooltip;
			Tooltips.DoToolTipForRect(&s_GuideTooltip, &Guide.m_Label, pText);
			Tooltips.SetFadeTime(&s_GuideTooltip, TOOLTIP_DELAY_SECONDS);
		}
	}
}

#endif
