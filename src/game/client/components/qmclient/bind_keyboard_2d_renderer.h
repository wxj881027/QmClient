#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEYBOARD_2D_RENDERER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEYBOARD_2D_RENDERER_H

#include "bind_keyboard_2d.h"
#include "bind_keyboard_2d_blur.h"

#include <base/str.h>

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

		// Kenney Input Prompts 1.5A（CC0），Keyboard & Mouse Double。索引按原图集从左下开始数。
		static void DrawKeycap(IGraphics &Graphics, const SKeyboard2DCamera &Camera, const CUIRect &Rect, SKeycapImage Image, bool Solid, float Height)
		{
			const int Tile = Solid ? Image.m_Solid : Image.m_Outline;
			constexpr int Columns = 17;
			constexpr int Rows = 16;
			constexpr int Side = 128;
			const float W = static_cast<float>(Image.m_Width);
			const float H = static_cast<float>(Image.m_Height);
			const float X = (Tile % Columns) * Side + (Side - W) * 0.5f;
			const float Y = (Rows - 1 - Tile / Columns) * Side + (Side - H) * 0.5f;
			const auto Draw = [&](float Left, float Top, float Right, float Bottom, float U0, float V0, float U1, float V1) {
				const float L = (X + U0) / (Columns * Side);
				const float R = (X + U1) / (Columns * Side);
				const float T = (Y + V0) / (Rows * Side);
				const float B = (Y + V1) / (Rows * Side);
				if(!Camera.Active())
				{
					Graphics.QuadsSetSubset(L, T, R, B);
					const IGraphics::CQuadItem Quad(Rect.x + Left, Rect.y + Top, Right - Left, Bottom - Top);
					Graphics.QuadsDrawTL(&Quad, 1);
					return;
				}
				// 自由四边形依次接收左上、右上、左下、右下，UV 也要按同样的顺序提交。
				Graphics.QuadsSetSubsetFree(L, T, R, T, L, B, R, B);
				const IGraphics::CFreeformItem Quad(
					Camera.Project(vec2(Rect.x + Left, Rect.y + Top), Height),
					Camera.Project(vec2(Rect.x + Right, Rect.y + Top), Height),
					Camera.Project(vec2(Rect.x + Left, Rect.y + Bottom), Height),
					Camera.Project(vec2(Rect.x + Right, Rect.y + Bottom), Height));
				Graphics.QuadsDrawFreeform(&Quad, 1);
			};

			// 长键只延展字形两侧的留白，圆角、描边和中央字符保持等比。
			constexpr float Edge = 12.0f;
			const float Scale = std::min(Rect.w / W, Rect.h / H);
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

		// 复用全局圆角轮廓。底板、边框和键面共用一台相机，长键的四角也随透视收缩。
		static void DrawSurface(CUi &Ui, const SKeyboard2DCamera &Camera, const CUIRect &Rect, float Height, ColorRGBA Fill, ColorRGBA Border, float Radius, float BorderWidth = 0.0f)
		{
			if(!Camera.Active())
			{
				DrawRoundedSurface(&Ui, Rect, Fill, Border, Radius, BorderWidth);
				return;
			}
			IGraphics &Graphics = *Ui.Graphics();
			SRoundedSurfacePlan Plan;
			Plan.m_Rect = Rect;
			Plan.m_Radius = Radius;
			Plan.m_BorderWidth = BorderWidth;
			const int Curve = g_Config.m_QmUiCornerCurve;
			const float Smoothing = QmEffectiveCornerSmoothing();
			const float Seam = QmEffectiveCapsuleSeam();
			Graphics.TextureClear();
			Graphics.QuadsBegin();
			if(Fill.a > 0.0f)
			{
				const auto aPoints = ResolveRoundedSurfaceOutline(Plan, IGraphics::CORNER_ALL, Curve, Smoothing, Seam);
				const vec2 Center = Camera.Project(Rect.Center(), Height);
				std::array<IGraphics::CFreeformItem, ROUNDED_SURFACE_OUTLINE_POINTS> aFan;
				vec2 Previous = Camera.Project(aPoints.back(), Height);
				for(size_t i = 0; i < aPoints.size(); ++i)
				{
					const vec2 Point = Camera.Project(aPoints[i], Height);
					aFan[i] = IGraphics::CFreeformItem(Previous, Point, Center, Center);
					Previous = Point;
				}
				Graphics.SetColor(Fill);
				Graphics.QuadsDrawFreeform(aFan.data(), static_cast<int>(aFan.size()));
			}
			if(Border.a > 0.0f && BorderWidth > 0.0f)
			{
				auto aRing = ResolveRoundedSurfaceBorderMesh(Plan, IGraphics::CORNER_ALL, Curve, Smoothing, Seam);
				for(auto &Quad : aRing)
					Quad = IGraphics::CFreeformItem(
						Camera.Project(vec2(Quad.m_X0, Quad.m_Y0), Height), Camera.Project(vec2(Quad.m_X1, Quad.m_Y1), Height),
						Camera.Project(vec2(Quad.m_X2, Quad.m_Y2), Height), Camera.Project(vec2(Quad.m_X3, Quad.m_Y3), Height));
				Graphics.SetColor(Border);
				Graphics.QuadsDrawFreeform(aRing.data(), static_cast<int>(aRing.size()));
			}
			Graphics.SetColor(ui_token::color::NEUTRAL_WHITE);
			Graphics.QuadsEnd();
		}

		static void DrawPlate(CUi &Ui, const SKeyboard2DCamera &Camera, const CUIRect &Bounds, float Pitch)
		{
			const CUIRect Plate = PadRect(Bounds, Pitch * 0.38f, Pitch * 0.38f);
			const float Radius = Pitch * 0.48f;
			CUIRect Shadow = Plate;
			Shadow.y += Pitch * 0.09f;
			DrawSurface(Ui, Camera, Shadow, -Pitch * 0.20f, Ui.ScaleControlAlpha(ui_token::color::NEUTRAL_BLACK.WithAlpha(0.24f)), ui_token::color::COLOR_TRANSPARENT, Radius);
			DrawSurface(Ui, Camera, Plate, -Pitch * 0.13f, Ui.ScaleControlAlpha(ui_token::bind_studio::PLATE_2D),
				Ui.ScaleControlAlpha(ui_token::bind_studio::BORDER_GLASS), Radius, ui_token::bind_studio::BORDER_WIDTH);
		}

		static void DrawFallback(CUi &Ui, const SKeyboard2DCamera &Camera, const CBinds &Binds, int Key, const char *pLabel, const CUIRect &Rect, ColorRGBA Color, bool Solid)
		{
			char aName[64];
			if(!pLabel)
			{
				Binds.GetKeyBindName(Key, KeyModifier::NONE, aName, sizeof(aName));
				pLabel = aName;
			}
			const float Side = std::min(Rect.w, Rect.h);
			const ColorRGBA Fill = Solid ? Color : ui_token::color::COLOR_TRANSPARENT;
			DrawSurface(Ui, Camera, Rect, 0.0f, Fill, Color, Side * 0.14f, Side * 0.05f);
			const CUIRect Label = Camera.Bounds(Rect);
			CUiScopedTextRenderState TextState(*Ui.TextRender());
			Ui.TextRender()->TextColor(Solid ? ResolveUiSurfaceForeground(Fill) : Color);
			Ui.TextRender()->TextOutlineColor(ui_token::color::COLOR_TRANSPARENT);
			Ui.DoLabel(&Label, pLabel, std::min(Side * Camera.m_Zoom * 0.42f, Label.w * 1.1f / std::max(1, str_length(pLabel))), TEXTALIGN_MC);
		}

		void DrawScene(CUi &Ui, const SKeyboard2D &Keyboard, const SKeyboard2DCamera &Camera, const SKeyboard2DFocus &Focus, float FallbackSigma,
			const CBinds &Binds, int ModifierMask, int Selected, ColorRGBA Accent, const std::array<float, KEY_LAST> &aPress) const
		{
			IGraphics &Graphics = *Ui.Graphics();
			const float Pitch = Keyboard.m_Layout.m_Pitch;
			DrawPlate(Ui, Camera, Keyboard.m_Layout.m_Board, Pitch);
			DrawPlate(Ui, Camera, Keyboard.m_Layout.m_Mouse, Pitch);
			Ui.FlushQuadBatch();
			CUIRect Selection{};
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
				if(Chosen)
					Selection = PadRect(Rect, Side * 0.054f, Side * 0.054f);

				// 只移动键面，按下时收起下沿。命中框和选中框保持原位。
				const auto Idle = Bound ? ui_token::bind_studio::KEYCAP_BOUND : ui_token::bind_studio::KEYCAP_IDLE;
				const auto Face = Chosen ? Accent : CompositeUiSurface(Accent.WithAlpha(Press * 0.65f), Idle);
				const ColorRGBA Color = Ui.ScaleControlAlpha(Face.WithAlpha(Enabled ? 1.0f : 0.34f));
				const auto Image = KeycapImage(Key);
				const float Depth = Side * 0.055f;
				const CUIRect Base{Rect.x, Rect.y + Depth, Rect.w, Rect.h - Depth};
				Rect.y += Depth * Press;
				Rect.h -= Depth;
				Rect.Margin(Side * 0.03f * Press, &Rect);
				if(m_Atlas.IsValid())
				{
					if(Image.m_Solid >= 0)
					{
						if(Enabled && Key < KEY_MOUSE_1)
						{
							Graphics.SetColor(Ui.ScaleControlAlpha(ui_token::color::NEUTRAL_BLACK.WithAlpha(0.38f)));
							DrawKeycap(Graphics, Camera, Base, Image, true, -Side * 0.10f);
						}
						const float Height = -Side * 0.10f * Press;
						const float Defocus = FallbackSigma > 0.0f ? Focus.BlurAt(Camera.Project(Rect.Center())) : 0.0f;
						if(Defocus > 0.0f)
						{
							// 后端不支持离屏模糊或当前已在离屏绘制时，直接对远处的键帽做多点取样。
							static constexpr vec2 s_aTaps[] = {
								{1.0f, 0.0f}, {-1.0f, 0.0f}, {-0.5f, 0.866f}, {0.5f, -0.866f}, {0.5f, 0.866f}, {-0.5f, -0.866f}};
							Graphics.SetColor(Color.WithMultipliedAlpha(0.22f));
							for(const vec2 Tap : s_aTaps)
							{
								const vec2 Offset = Tap * (Defocus * FallbackSigma / Camera.m_Zoom);
								DrawKeycap(Graphics, Camera, {Rect.x + Offset.x, Rect.y + Offset.y, Rect.w, Rect.h}, Image, Enabled, Height);
							}
						}
						Graphics.SetColor(Color.WithMultipliedAlpha(1.0f - Defocus * 0.78f));
						DrawKeycap(Graphics, Camera, Rect, Image, Enabled, Height);
					}
				}
				else
					DrawFallback(Ui, Camera, Binds, Key, pLabel, Rect, Color, Enabled);
			});
			if(m_Atlas.IsValid())
			{
				Graphics.SetColor(ui_token::color::NEUTRAL_WHITE);
				Graphics.QuadsEnd();
				Graphics.TextureClear();
			}
			if(Selection.w > 0.0f)
				DrawSurface(Ui, Camera, Selection, 0.0f, ui_token::color::COLOR_TRANSPARENT, Ui.ScaleControlAlpha(Accent),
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

		void Render(CUi &Ui, CUiV2AnimationRuntime &Anim, const SKeyboard2D &Keyboard, const CBinds &Binds, int ModifierMask, int Selected, int Hovered)
		{
			if(Ui.DrawingSuppressed())
				return;
			IGraphics &Graphics = *Ui.Graphics();
			if(!m_LoadAttempted || m_GraphicsVersion != Graphics.GraphicsResourcesResetVersion())
			{
				m_GraphicsVersion = Graphics.GraphicsResourcesResetVersion();
				m_LoadAttempted = true;
				m_Atlas = Graphics.LoadTexture("qmclient/ui/bind_keycaps.png", IStorage::TYPE_ALL);
				if(m_Atlas.IsNullTexture())
					m_Atlas.Invalidate();
			}
			const float Pitch = Keyboard.m_Layout.m_Pitch;
			if(Pitch <= 0.0f)
				return;
			const CUIRect KeyRect = Keyboard.KeyBounds(Selected);
			if(!Ui.RenderOnly())
			{
				const auto Node = BuildUiAnimNodeKey(MakeUiScopeHash("qm_bind_2d_camera"), 1);
				if(m_Pointer.m_Progress < 0.0f)
					Anim.SetValue(Node, EUiAnimProperty::SCALE, 0.0f);
				const auto &Transition = ui_token::bind_studio::FOCUS_TRANSITION_2D;
				const float Target = m_Pointer.m_CloseUp && KeyRect.w > 0.0f ? 1.0f : 0.0f;
				m_Pointer.m_Progress = ResolveUiAnimValue(Anim, Node, EUiAnimProperty::SCALE, Target, Transition.m_DurationSec, Transition.m_Easing);
			}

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
			const SKeyboard2DFocus Focus(Camera, KeyRect, Pitch);
			const float Sigma = Camera.Active() ? Pitch * Camera.m_Zoom * m_Pointer.m_Progress * 0.065f : 0.0f;
			Ui.ClipEnable(&Keyboard.m_Canvas);
			const auto Draw = [&](float FallbackSigma) {
				DrawScene(Ui, Keyboard, Camera, Focus, FallbackSigma, Binds, ModifierMask, Selected, Accent, aPress);
			};
			if(Sigma <= 0.0f || !m_Atlas.IsValid() || !m_Blur.Render(Graphics, Keyboard.m_Canvas, Focus, Sigma, [&] { Draw(0.0f); }))
				Draw(Sigma);
			Ui.ClipDisable();
		}
	};
}

#endif
