#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEYBOARD_2D_KEYCAP_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEYBOARD_2D_KEYCAP_H

#include "bind_keyboard_2d.h"

#include <game/client/QmUi/UiTheme.h>

namespace qm_bind_studio
{
	struct SKeycapStyle
	{
		ColorRGBA m_Face;
		ColorRGBA m_Ink;
		float m_Stroke;

		// 原图的实心版镂空了字形。先用描边版垫出浅色字和外缘，再向内收一圈暗色键面。
		// 鼠标的描边版还标出了对应按钮，放在最上层以保留左右键和滚轮的区别。
		template<typename F>
		void ForEachLayer(const CUIRect &Rect, bool Mouse, F &&Draw) const
		{
			if(m_Stroke > 0.0f && !Mouse)
				Draw(Rect, false, m_Ink);
			if(m_Face.a > 0.0f)
				Draw(Mouse ? Rect : PadRect(Rect, -m_Stroke, -m_Stroke), true, m_Face);
			if(m_Face.a == 0.0f || (m_Stroke > 0.0f && Mouse))
				Draw(Rect, false, m_Ink);
		}
	};

	inline SKeycapStyle ResolveKeycapStyle(int Key, bool Bound, bool Selected, float Press, ColorRGBA Accent, float Side, float Pixel)
	{
		using namespace ui_token::bind_studio;
		const ColorRGBA TextColor = ResolveConfiguredTextColor();
		const ColorRGBA IdleFace = CompositeUiSurface(ResolveConfiguredControlSurface(), ui_token::color::SURFACE_BACKDROP);
		const ColorRGBA IdleInk = ResolveUiSurfaceForeground(IdleFace).WithMultipliedAlpha(0.78f);
		if(Key == KEY_UNKNOWN)
			return {ui_token::color::COLOR_TRANSPARENT, TextColor.WithAlpha(0.34f), 0.0f};
		if(Selected)
			return {Accent, ResolveUiSurfaceForeground(Accent), 0.0f};
		if(Bound)
		{
			const ColorRGBA BoundFace = TextColor;
			return {CompositeUiSurface(Accent.WithAlpha(Press * 0.65f), BoundFace), ResolveUiSurfaceForeground(BoundFace), 0.0f};
		}
		const float Stroke = std::clamp(KEYCAP_IDLE_STROKE_PX * Pixel, Side * 0.009f, Side * 0.03f);
		return {CompositeUiSurface(Accent.WithAlpha(Press * 0.22f), IdleFace), IdleInk, Stroke};
	}

	// Kenney Input Prompts 1.5A（CC0），Keyboard & Mouse Double，图块从左下角编号。
	inline constexpr int KEYCAP_TILE = 128;
	inline constexpr int KEYCAP_COLUMNS = 17;
	inline constexpr int KEYCAP_ROWS = 16;

	template<typename F>
	void ForEachKeycapSlice(const CUIRect &Rect, SKeycapImage Image, bool Solid, F &&Visit)
	{
		const int Tile = Solid ? Image.m_Solid : Image.m_Outline;
		if(Tile < 0 || Rect.w <= 0.0f || Rect.h <= 0.0f)
			return;
		const float W = static_cast<float>(Image.m_Width);
		const float H = static_cast<float>(Image.m_Height);
		const float X = (Tile % KEYCAP_COLUMNS) * KEYCAP_TILE + (KEYCAP_TILE - W) * 0.5f;
		const float Y = (KEYCAP_ROWS - 1 - Tile / KEYCAP_COLUMNS) * KEYCAP_TILE + (KEYCAP_TILE - H) * 0.5f;
		constexpr float AtlasW = KEYCAP_COLUMNS * KEYCAP_TILE;
		constexpr float AtlasH = KEYCAP_ROWS * KEYCAP_TILE;
		const float Scale = std::min(Rect.w / W, Rect.h / H);
		const auto Draw = [&](float Left, float Top, float Right, float Bottom, float U0, float V0, float U1, float V1) {
			// 四边形只在图块外缘延伸进透明区。斜边的覆盖率由纹理过滤给出，
			// 不在实色边界硬裁；切片内部仍严丝合缝，避免长键中间出现接缝。
			constexpr float Guard = 4.0f;
			const float L = U0 == 0.0f ? Guard : 0.0f;
			const float T = V0 == 0.0f ? Guard : 0.0f;
			const float R = U1 == W ? Guard : 0.0f;
			const float B = V1 == H ? Guard : 0.0f;
			const vec4 Bounds(Rect.x + Left - L * Scale, Rect.y + Top - T * Scale, Rect.x + Right + R * Scale, Rect.y + Bottom + B * Scale);
			const vec4 UV((X + U0 - L) / AtlasW, (Y + V0 - T) / AtlasH, (X + U1 + R) / AtlasW, (Y + V1 + B) / AtlasH);
			Visit(Bounds, UV);
		};

		// 长键只延展字形两侧的留白，圆角、描边和中央字符保持等比。
		constexpr float Edge = 12.0f;
		const float EdgeSize = Edge * Scale;
		const float ExtraX = (Rect.w - W * Scale) * 0.5f;
		const float ExtraY = (Rect.h - H * Scale) * 0.5f;
		if(ExtraX > std::max(0.5f, Rect.w * 0.03f))
		{
			const float Start = EdgeSize + ExtraX;
			const float End = Rect.w - Start;
			Draw(0, 0, EdgeSize, Rect.h, 0, 0, Edge, H);
			Draw(EdgeSize, 0, Start, Rect.h, Edge, 0, Edge, H);
			Draw(Start, 0, End, Rect.h, Edge, 0, W - Edge, H);
			Draw(End, 0, Rect.w - EdgeSize, Rect.h, W - Edge, 0, W - Edge, H);
			Draw(Rect.w - EdgeSize, 0, Rect.w, Rect.h, W - Edge, 0, W, H);
		}
		else if(ExtraY > 0.5f)
		{
			const float Start = EdgeSize + ExtraY;
			const float End = Rect.h - Start;
			Draw(0, 0, Rect.w, EdgeSize, 0, 0, W, Edge);
			Draw(0, EdgeSize, Rect.w, Start, 0, Edge, W, Edge);
			Draw(0, Start, Rect.w, End, 0, Edge, W, H - Edge);
			Draw(0, End, Rect.w, Rect.h - EdgeSize, 0, H - Edge, W, H - Edge);
			Draw(0, Rect.h - EdgeSize, Rect.w, Rect.h, 0, H - Edge, W, H);
		}
		else
			Draw(0, 0, Rect.w, Rect.h, 0, 0, W, H);
	}
}

#endif
