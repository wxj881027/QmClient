#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEYBOARD_2D_RENDERER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEYBOARD_2D_RENDERER_H

#include "bind_editor.h"
#include "bind_keyboard_2d.h"
#include "bind_keyboard_2d_blur.h"
#include "bind_keyboard_2d_keycap.h"

#include <base/str.h>

#include <engine/gfx/image_manipulation.h>
#include <engine/graphics.h>
#include <engine/input.h>
#include <engine/storage.h>

#include <game/client/QmUi/QmAnimResolve.h>
#include <game/client/QmUi/UiContext.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTextRenderState.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/components/binds.h>
#include <game/client/ui.h>

namespace qm_bind_studio
{
	class CKeyboard2DRenderer
	{
		IGraphics::CTextureHandle m_Atlas;
		CKeyboard2DBlur m_Blur;
		uint32_t m_GraphicsVersion = 0;
		bool m_LoadAttempted = false;

		static IGraphics::CTextureHandle LoadAtlas(IGraphics &Graphics)
		{
			constexpr const char *pPath = "qmclient/ui/bind_keycaps.png";
			struct SImage
			{
				CImageInfo m_Image;
				~SImage() { m_Image.Free(); }
			} Decoded;
			CImageInfo &Image = Decoded.m_Image;
			if(!Graphics.LoadPng(Image, pPath, IStorage::TYPE_ALL) || !Image.m_pData ||
				Image.m_Width != KEYCAP_COLUMNS * KEYCAP_TILE || Image.m_Height != KEYCAP_ROWS * KEYCAP_TILE)
				return {};
			ConvertToRgba(Image);
			if(Image.m_Format != CImageInfo::FORMAT_RGBA)
				return {};

			// 原图的透明像素带有底色。只清掉隐藏的颜色，保留字形的半透明边缘和鼠标上的彩色标记。
			for(size_t i = 0; i < Image.m_Width * Image.m_Height; ++i)
			{
				auto *pPixel = Image.m_pData + i * 4;
				if(pPixel[3] == 0)
					pPixel[0] = pPixel[1] = pPixel[2] = 255;
			}
			return Graphics.LoadTextureRawMove(Image, 0, pPath);
		}

		static void DrawKeycap(IGraphics &Graphics, const SKeyboard2DCamera &Camera, const CUIRect &Rect, SKeycapImage Image, bool Solid, float Height)
		{
			ForEachKeycapSlice(Rect, Image, Solid, [&](vec4 Bounds, vec4 UV) {
				if(!Camera.Active())
				{
					Graphics.QuadsSetSubset(UV.x, UV.y, UV.z, UV.w);
					const IGraphics::CQuadItem Quad(Bounds.x, Bounds.y, Bounds.z - Bounds.x, Bounds.w - Bounds.y);
					Graphics.QuadsDrawTL(&Quad, 1);
					return;
				}
				// 自由四边形依次接收左上、右上、左下、右下，UV 也按同样的顺序提交。
				Graphics.QuadsSetSubsetFree(UV.x, UV.y, UV.z, UV.y, UV.x, UV.w, UV.z, UV.w);
				const IGraphics::CFreeformItem Quad(
					Camera.Project(vec2(Bounds.x, Bounds.y), Height),
					Camera.Project(vec2(Bounds.z, Bounds.y), Height),
					Camera.Project(vec2(Bounds.x, Bounds.w), Height),
					Camera.Project(vec2(Bounds.z, Bounds.w), Height));
				Graphics.QuadsDrawFreeform(&Quad, 1);
			});
		}

		// 复用全局圆角轮廓。底板、边框和键面共用一台相机，长键的四角也随透视收缩。
		static void DrawSurface(CUi &Ui, const SKeyboard2DCamera &Camera, const CUIRect &Rect, float Pixel, float Height, ColorRGBA Fill, ColorRGBA Border, float Radius, float BorderWidth = 0.0f)
		{
			if(!Camera.Active())
			{
				DrawRoundedSurface(&Ui, Rect, Fill, Border, Radius, BorderWidth);
				return;
			}
			IGraphics &Graphics = *Ui.Graphics();
			const int Curve = g_Config.m_QmUiCornerCurve;
			const float Smoothing = QmEffectiveCornerSmoothing();
			const float Seam = QmEffectiveCapsuleSeam();
			const auto Outline = [&](float Inset) {
				SRoundedSurfacePlan Plan;
				Plan.m_Rect = PadRect(Rect, -Inset, -Inset);
				Plan.m_Radius = Radius;
				Plan.m_CornerRadiusOffset = -Inset;
				auto aPoints = ResolveRoundedSurfaceOutline(Plan, IGraphics::CORNER_ALL, Curve, Smoothing, Seam);
				for(vec2 &Point : aPoints)
					Point = Camera.Project(Point, Height);
				return aPoints;
			};
			// 沿投影前的同心轮廓建立覆盖率渐变。内外两侧各跨一个屏幕像素，
			// 透明选中框的内沿沿用描边色，只降低透明度，避免出现黑边。
			const auto Band = [&](const auto &aOuter, const auto &aInner, ColorRGBA Outside, ColorRGBA Inside) {
				std::array<IGraphics::CFreeformItem, ROUNDED_SURFACE_OUTLINE_POINTS> aRing;
				for(size_t i = 0; i < aRing.size(); ++i)
				{
					const size_t Next = (i + 1) % aRing.size();
					aRing[i] = IGraphics::CFreeformItem(aOuter[i], aOuter[Next], aInner[i], aInner[Next]);
				}
				const IGraphics::CColorVertex aColors[] = {{0, Outside}, {1, Outside}, {2, Inside}, {3, Inside}};
				Graphics.SetColorVertex(aColors, std::size(aColors));
				Graphics.QuadsDrawFreeform(aRing.data(), static_cast<int>(aRing.size()));
			};
			const bool HasBorder = Border.a > 0.0f && BorderWidth > 0.0f;
			const ColorRGBA Edge = HasBorder ? Border : Fill;
			const float Feather = std::min(Pixel * 0.55f, std::min(Rect.w, Rect.h) * 0.1f);
			Graphics.TextureClear();
			Graphics.QuadsBegin();
			auto aInner = Outline(Feather);
			Band(Outline(-Feather), aInner, Edge.WithAlpha(0.0f), Edge);
			if(HasBorder)
			{
				const float Width = std::max(BorderWidth, 2.0f * Feather);
				if(Width > 2.0f * Feather)
				{
					const auto aCore = Outline(Width - Feather);
					Band(aInner, aCore, Border, Border);
					aInner = aCore;
				}
				const auto aFill = Outline(Width + Feather);
				Band(aInner, aFill, Border, Fill.a > 0.0f ? Fill : Border.WithAlpha(0.0f));
				aInner = aFill;
			}
			if(Fill.a > 0.0f)
			{
				const vec2 Center = Camera.Project(Rect.Center(), Height);
				std::array<IGraphics::CFreeformItem, ROUNDED_SURFACE_OUTLINE_POINTS> aFan;
				for(size_t i = 0; i < aFan.size(); ++i)
					aFan[i] = IGraphics::CFreeformItem(aInner[i], aInner[(i + 1) % aInner.size()], Center, Center);
				Graphics.SetColor(Fill);
				Graphics.QuadsDrawFreeform(aFan.data(), static_cast<int>(aFan.size()));
			}
			Graphics.SetColor(ui_token::color::NEUTRAL_WHITE);
			Graphics.QuadsEnd();
		}

		static void DrawPlate(CUi &Ui, const SKeyboard2DCamera &Camera, const CUIRect &Bounds, float Pitch, float Pixel)
		{
			const CUIRect Plate = PadRect(Bounds, Pitch * 0.38f, Pitch * 0.38f);
			const float Radius = Pitch * 0.48f;
			CUIRect Shadow = Plate;
			Shadow.y += Pitch * 0.09f;
			DrawSurface(Ui, Camera, Shadow, Pixel, -Pitch * 0.20f, Ui.ScaleControlAlpha(ui_token::color::NEUTRAL_BLACK.WithAlpha(0.24f)), ui_token::color::COLOR_TRANSPARENT, Radius);
			const ColorRGBA PlateFill = CompositeUiSurface(ResolveConfiguredInterfaceSurface(1.0f, ui_token::panel::SURFACE_COLOR_SCALE), ui_token::color::SURFACE_BACKDROP);
			DrawSurface(Ui, Camera, Plate, Pixel, -Pitch * 0.13f, Ui.ScaleControlAlpha(PlateFill),
				Ui.ScaleControlAlpha(ResolveUiStaticBorder(ui_token::color::BORDER_SUBTLE)), Radius, ResolveUiStaticBorderWidth(ui_token::bind_studio::BORDER_WIDTH));
		}

		static void DrawFallback(CUi &Ui, const SKeyboard2DCamera &Camera, const CBinds &Binds, int Key, const char *pLabel, const CUIRect &Rect, const SKeycapStyle &Style, float Pixel)
		{
			char aName[64];
			std::string DisplayName;
			if(!pLabel)
			{
				Binds.GetKeyBindName(Key, KeyModifier::NONE, aName, sizeof(aName));
				DisplayName = qm_bind_editor::FormatStandardBindKeyName(Key, KeyModifier::NONE, aName);
				pLabel = DisplayName.c_str();
			}
			const float Side = std::min(Rect.w, Rect.h);
			const float Width = Style.m_Face.a == 0.0f ? Side * 0.05f : Style.m_Stroke;
			DrawSurface(Ui, Camera, Rect, Pixel, 0.0f, Ui.ScaleControlAlpha(Style.m_Face), Ui.ScaleControlAlpha(Style.m_Ink), Side * 0.14f, Width);
			const CUIRect Label = Camera.Bounds(Rect);
			CUiScopedTextRenderState TextState(*Ui.TextRender());
			Ui.TextRender()->TextColor(Ui.ScaleControlAlpha(Style.m_Ink));
			Ui.TextRender()->TextOutlineColor(ui_token::color::COLOR_TRANSPARENT);
			Ui.DoLabel(&Label, pLabel, std::min(Side * Camera.m_Zoom * 0.42f, Label.w * 1.1f / std::max(1, str_length(pLabel))), TEXTALIGN_MC);
		}

		void DrawTemporaryKey(CUi &Ui, const CBinds &Binds, const SKeyboardLayout2D &Layout, int Key, const CUIRect &Rect, ColorRGBA Accent, float Pixel) const
		{
			const SKeyboard2DCamera Flat(Layout, Rect.Center(), 0.0f);
			const float Side = std::min(Rect.w, Rect.h);
			const auto Image = KeycapImage(Key);
			if(!m_Atlas.IsValid() || Image.m_Solid < 0)
			{
				DrawFallback(Ui, Flat, Binds, Key, nullptr, Rect, ResolveKeycapStyle(Key, false, true, 0.0f, Accent, Side, Pixel), Pixel);
				return;
			}
			Ui.FlushQuadBatch();
			IGraphics &Graphics = *Ui.Graphics();
			Graphics.TextureSet(m_Atlas);
			Graphics.QuadsBegin();
			Graphics.SetColor(Ui.ScaleControlAlpha(Accent));
			DrawKeycap(Graphics, Flat, Rect, Image, true, 0.0f);
			Graphics.SetColor(ui_token::color::NEUTRAL_WHITE);
			Graphics.QuadsEnd();
		}

		void DrawScene(CUi &Ui, const SKeyboard2D &Keyboard, const SKeyboard2DCamera &Camera, const SKeyboard2DFocus &Focus, float Pixel, float FallbackSigma,
			const CBinds &Binds, int ModifierMask, int Selected, ColorRGBA Accent, const std::array<float, KEY_LAST> &aPress) const
		{
			IGraphics &Graphics = *Ui.Graphics();
			const float Pitch = Keyboard.m_Layout.m_Pitch;
			DrawPlate(Ui, Camera, Keyboard.m_Layout.m_Board, Pitch, Pixel);
			DrawPlate(Ui, Camera, Keyboard.m_Layout.m_Mouse, Pitch, Pixel);
			Ui.FlushQuadBatch();
			if(m_Atlas.IsValid())
			{
				Graphics.TextureSet(m_Atlas);
				Graphics.QuadsBegin();
			}
			Keyboard.ForEachKey([&](int Key, CUIRect Rect, const char *pLabel) {
				const bool Enabled = Key != KEY_UNKNOWN;
				const bool Bound = Enabled && Binds.Get(Key, ModifierMask)[0] != '\0';
				const bool Chosen = Enabled && Key == Selected;
				const float Press = std::clamp(aPress[Key], 0.0f, 1.0f);
				const float Side = std::min(Rect.w, Rect.h);

				// 只移动键面，按下时收起下沿。命中框和选中框保持原位。
				const auto Style = ResolveKeycapStyle(Key, Bound, Chosen, Press, Accent, Side, Pixel);
				const auto Image = KeycapImage(Key);
				const float Depth = Side * 0.055f;
				const CUIRect Base{Rect.x, Rect.y + Depth, Rect.w, Rect.h - Depth};
				Rect.y += Depth * Press;
				Rect.h -= Depth;
				Rect.Margin(Side * 0.03f * Press, &Rect);
				if(!m_Atlas.IsValid())
				{
					DrawFallback(Ui, Camera, Binds, Key, pLabel, Rect, Style, Pixel);
					return;
				}
				if(Image.m_Solid < 0)
					return;
				if(Enabled && Key < KEY_MOUSE_1)
				{
					Graphics.SetColor(Ui.ScaleControlAlpha(ui_token::color::NEUTRAL_BLACK.WithAlpha(0.38f)));
					DrawKeycap(Graphics, Camera, Base, Image, true, -Side * 0.10f);
				}
				const float Height = -Side * 0.10f * Press;
				const float Defocus = FallbackSigma > 0.0f ? Focus.BlurAt(Camera.Project(Rect.Center())) : 0.0f;
				Style.ForEachLayer(Rect, Key >= KEY_MOUSE_1, [&](const CUIRect &Layer, bool Solid, ColorRGBA Tint) {
					const auto Color = Ui.ScaleControlAlpha(Tint);
					if(Defocus > 0.0f)
					{
						// 已在离屏绘制或后端不支持离屏模糊时，只给焦外键帽加多点采样。
						static constexpr vec2 s_aTaps[] = {
							{1.0f, 0.0f}, {-1.0f, 0.0f}, {-0.5f, 0.866f}, {0.5f, -0.866f}, {0.5f, 0.866f}, {-0.5f, -0.866f}};
						Graphics.SetColor(Color.WithMultipliedAlpha(0.22f));
						for(const vec2 Tap : s_aTaps)
						{
							const vec2 Offset = Tap * (Defocus * FallbackSigma / Camera.m_Zoom);
							DrawKeycap(Graphics, Camera, {Layer.x + Offset.x, Layer.y + Offset.y, Layer.w, Layer.h}, Image, Solid, Height);
						}
					}
					Graphics.SetColor(Color.WithMultipliedAlpha(1.0f - Defocus * 0.78f));
					DrawKeycap(Graphics, Camera, Layer, Image, Solid, Height);
				});
			});
			if(m_Atlas.IsValid())
			{
				Graphics.SetColor(ui_token::color::NEUTRAL_WHITE);
				Graphics.QuadsEnd();
				Graphics.TextureClear();
			}
			if(Focus.m_OutlineAlpha > 0.0f)
				DrawSurface(Ui, Camera, Focus.m_Outline, Pixel, 0.0f, ui_token::color::COLOR_TRANSPARENT, Ui.ScaleControlAlpha(Accent.WithMultipliedAlpha(Focus.m_OutlineAlpha)),
					Pitch * 0.17f, std::max(ui_token::bind_studio::BORDER_WIDTH, Pitch * 0.043f));
		}

	public:
		SKeyboard2DPointer m_Pointer;

		void Release(IGraphics *pGraphics)
		{
			m_Blur.Release(pGraphics);
			if(pGraphics && m_Atlas.IsValid() && m_GraphicsVersion == pGraphics->GraphicsResourcesResetVersion())
				pGraphics->UnloadTexture(&m_Atlas);
			m_Atlas.Invalidate();
			m_LoadAttempted = false;
			m_Pointer = {};
		}

		void Render(CUi &Ui, CUiV2AnimationRuntime &Anim, const SKeyboard2D &Keyboard, const CBinds &Binds, int ModifierMask, int Selected, int Hovered, const CUIRect &TemporaryKey)
		{
			if(Ui.DrawingSuppressed())
				return;
			IGraphics &Graphics = *Ui.Graphics();
			if(!m_LoadAttempted || m_GraphicsVersion != Graphics.GraphicsResourcesResetVersion())
			{
				m_GraphicsVersion = Graphics.GraphicsResourcesResetVersion();
				m_LoadAttempted = true;
				m_Atlas = LoadAtlas(Graphics);
				if(m_Atlas.IsNullTexture())
					m_Atlas.Invalidate();
			}
			const float Pitch = Keyboard.m_Layout.m_Pitch;
			if(Pitch <= 0.0f)
				return;
			const CUIRect KeyRect = Selected == KEY_UNKNOWN ? CUIRect{} : Keyboard.KeyBounds(Selected);
			const CUIRect Moving = m_Pointer.m_Motion.FocusRect(Anim, Keyboard.m_Layout, KeyRect, Ui.RenderOnly());

			// 字形是图集里的镂空区域。极暗的主题色先提亮，保留色相与字形对比。
			const auto Theme = Ui.QmControlTheme().m_Accent.WithAlpha(1.0f);
			const auto Accent = CompositeUiSurface(ui_token::color::NEUTRAL_WHITE.WithAlpha(std::clamp(0.48f - UiSurfaceLuminance(Theme), 0.0f, 0.48f)), Theme);
			const auto Scope = MakeUiScopeHash("qm_bind_studio_2d_key");
			// 动画可能创建新轨道，先完成状态更新，再统一提交图集绘制。
			std::array<float, KEY_LAST> aPress{};
			Keyboard.ForEachKey([&](int Key, const CUIRect &, const char *) {
				if(Key == KEY_UNKNOWN)
					return;
				const bool Pressed = (Key == m_Pointer.m_Pressed && Key == Hovered) ||
						     (Key < KEY_MOUSE_1 && (Ui.Input()->KeyIsPressed(Key) || Ui.Input()->KeyPress(Key)));
				const auto Node = BuildUiAnimNodeKey(Scope, static_cast<uint64_t>(Key));
				const auto &Transition = ui_token::motion::PRESS_SCALE;
				aPress[Key] = Ui.RenderOnly() ? Anim.GetValue(Node, EUiAnimProperty::SCALE) :
								ResolveUiAnimValue(Anim, Node, EUiAnimProperty::SCALE, Pressed ? 1.0f : 0.0f, Transition.m_DurationSec, Transition.m_Easing);
			});

			const auto Camera = m_Pointer.Camera(Keyboard.m_Layout);
			const SKeyboard2DFocus Focus(Camera, KeyRect, Moving, Pitch);
			const float Sigma = Camera.Active() && KeyRect.w > 0.0f ? Pitch * Camera.m_Zoom * m_Pointer.m_Motion.Progress() * 0.065f : 0.0f;
			// 必须在切换离屏目标之前取得最终屏幕的像素尺寸。
			const vec2 Span = Graphics.GetScreen().Size();
			const float Pixel = std::max(Span.x / std::max(Graphics.ScreenWidth(), 1), Span.y / std::max(Graphics.ScreenHeight(), 1)) / Camera.m_Zoom;
			Ui.ClipEnable(&Keyboard.m_Canvas);
			const auto Draw = [&](float FallbackSigma) {
				DrawScene(Ui, Keyboard, Camera, Focus, Pixel, FallbackSigma, Binds, ModifierMask, Selected, Accent, aPress);
			};
			if(Sigma <= 0.0f || !m_Atlas.IsValid() || !m_Blur.Render(Graphics, Keyboard.m_Canvas, Focus, Sigma, [&] { Draw(0.0f); }))
				Draw(Sigma);
			if(TemporaryKey.w > 0.0f)
				DrawTemporaryKey(Ui, Binds, Keyboard.m_Layout, Selected, TemporaryKey, Accent, Pixel * Camera.m_Zoom);
			Ui.ClipDisable();
		}
	};
}

#endif
