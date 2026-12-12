#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEYBOARD_2D_RENDERER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEYBOARD_2D_RENDERER_H

#include "bind_keyboard_2d.h"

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
		uint32_t m_GraphicsVersion = 0;
		bool m_LoadAttempted = false;

		// Kenney Input Prompts 1.5A（CC0），Keyboard & Mouse Double。索引按原图集从左下开始数。
		static void DrawKeycap(IGraphics &Graphics, const CUIRect &Rect, SKeycapImage Image, bool Solid)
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
				Graphics.QuadsSetSubset((X + U0) / (Columns * Side), (Y + V0) / (Rows * Side), (X + U1) / (Columns * Side), (Y + V1) / (Rows * Side));
				const IGraphics::CQuadItem Quad(Rect.x + Left, Rect.y + Top, Right - Left, Bottom - Top);
				Graphics.QuadsDrawTL(&Quad, 1);
			};

			// 长键只延展字形两侧的留白，圆角、描边和中央字符保持等比。
			constexpr float Edge = 12.0f;
			const float Scale = std::min(Rect.w / W, Rect.h / H);
			const float EdgeSize = Edge * Scale;
			const float ExtraX = (Rect.w - W * Scale) * 0.5f;
			const float ExtraY = (Rect.h - H * Scale) * 0.5f;
			if(ExtraX > 0.5f)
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

		static void DrawPlate(CUi &Ui, const CUIRect &Bounds, float Pitch)
		{
			const CUIRect Plate = PadRect(Bounds, Pitch * 0.38f, Pitch * 0.38f);
			const float Radius = Pitch * 0.48f;
			CUIRect Shadow = Plate;
			Shadow.y += Pitch * 0.09f;
			DrawRoundedSurface(&Ui, Shadow, Ui.ScaleControlAlpha(ui_token::color::NEUTRAL_BLACK.WithAlpha(0.24f)), ui_token::color::COLOR_TRANSPARENT, Radius);
			DrawRoundedSurface(&Ui, Plate, Ui.ScaleControlAlpha(ui_token::bind_studio::PLATE_2D),
				Ui.ScaleControlAlpha(ui_token::bind_studio::BORDER_GLASS), Radius, ui_token::bind_studio::BORDER_WIDTH);
		}

		static void DrawFallback(CUi &Ui, const CBinds &Binds, int Key, const char *pLabel, const CUIRect &Rect, ColorRGBA Color, bool Solid)
		{
			char aName[64];
			if(!pLabel)
			{
				Binds.GetKeyBindName(Key, KeyModifier::NONE, aName, sizeof(aName));
				pLabel = aName;
			}
			const float Side = std::min(Rect.w, Rect.h);
			const ColorRGBA Fill = Solid ? Color : ui_token::color::COLOR_TRANSPARENT;
			DrawRoundedSurface(&Ui, Rect, Fill, Color, Side * 0.14f, Side * 0.05f);
			CUiScopedTextRenderState TextState(*Ui.TextRender());
			Ui.TextRender()->TextColor(Solid ? ResolveUiSurfaceForeground(Fill) : Color);
			Ui.TextRender()->TextOutlineColor(ui_token::color::COLOR_TRANSPARENT);
			Ui.DoLabel(&Rect, pLabel, std::min(Side * 0.42f, Rect.w * 1.1f / std::max(1, str_length(pLabel))), TEXTALIGN_MC);
		}

	public:
		SKeyboard2DPointer m_Pointer;

		void Release(IGraphics *pGraphics)
		{
			if(pGraphics && m_Atlas.IsValid() && m_GraphicsVersion == pGraphics->GraphicsResourcesResetVersion())
				pGraphics->UnloadTexture(&m_Atlas);
			m_Atlas.Invalidate();
			m_LoadAttempted = false;
			m_Pointer = {};
		}

		void Render(CUi &Ui, CUiV2AnimationRuntime &Anim, const SKeyboard2D &Keyboard, const CBinds &Binds, int ModifierMask, int Selected, int Hovered)
		{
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
			DrawPlate(Ui, Keyboard.m_Layout.m_Board, Pitch);
			DrawPlate(Ui, Keyboard.m_Layout.m_Mouse, Pitch);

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
				aPress[Key] = ResolveUiAnimValue(Anim, Node, EUiAnimProperty::SCALE, Pressed ? 1.0f : 0.0f, Transition.m_DurationSec, Transition.m_Easing);
			});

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
							DrawKeycap(Graphics, Base, Image, true);
						}
						Graphics.SetColor(Color);
						DrawKeycap(Graphics, Rect, Image, Enabled);
					}
				}
				else
					DrawFallback(Ui, Binds, Key, pLabel, Rect, Color, Enabled);
			});
			if(m_Atlas.IsValid())
			{
				Graphics.SetColor(ui_token::color::NEUTRAL_WHITE);
				Graphics.QuadsEnd();
				Graphics.TextureClear();
			}
			if(Selection.w > 0.0f)
				DrawRoundedSurface(&Ui, Selection, ui_token::color::COLOR_TRANSPARENT, Ui.ScaleControlAlpha(Accent),
					Pitch * 0.17f, std::max(ui_token::bind_studio::BORDER_WIDTH, Pitch * 0.043f));
		}
	};
}

#endif
