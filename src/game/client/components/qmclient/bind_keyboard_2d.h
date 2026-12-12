#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEYBOARD_2D_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEYBOARD_2D_H

#include "bind_keyboard_2d_motion.h"
#include "bind_keyboard_layouts.h"
#include "bind_studio_layout.h"

#include <engine/input.h>
#include <engine/keys.h>

#include <array>
#include <cmath>

namespace qm_bind_studio
{
	// 键帽与鼠标共用图集，实心和描边版在部分键位上并不相邻。
	struct SKeycapImage
	{
		int m_Solid;
		int m_Outline;
		int m_Width = 96;
		int m_Height = 96;
	};

	inline SKeycapImage KeycapImage(int Key)
	{
		constexpr int aLetters[] = {21, 54, 70, 86, 90, 102, 130, 132, 136, 140, 142, 144, 146, 150, 158, 163, 179, 185, 189, 207, 217, 221, 223, 227, 229, 231};
		constexpr int aFunctions[] = {104, 112, 114, 116, 118, 120, 122, 124, 126, 106, 108, 110};
		if(Key >= KEY_A && Key <= KEY_Z)
			return {aLetters[Key - KEY_A], aLetters[Key - KEY_A] + 1};
		if(Key >= KEY_F1 && Key <= KEY_F12)
			return {aFunctions[Key - KEY_F1], aFunctions[Key - KEY_F1] + 1};
		if(Key >= KEY_KP_1 && Key <= KEY_KP_0)
			Key = KEY_1 + (Key - KEY_KP_1);
		if(Key >= KEY_1 && Key <= KEY_0)
		{
			const int Digit = Key == KEY_0 ? 0 : Key - KEY_1 + 1;
			return {1 + Digit * 2, 2 + Digit * 2};
		}
		switch(Key)
		{
		case KEY_UNKNOWN: return {128, 129}; // Fn 仅展示
		case KEY_ESCAPE: return {98, 99};
		case KEY_GRAVE: return {215, 216};
		case KEY_MINUS:
		case KEY_KP_MINUS: return {148, 149};
		case KEY_EQUALS: return {96, 97};
		case KEY_BACKSPACE: return {57, 60, 96, 64};
		case KEY_TAB: return {209, 214, 96, 72};
		case KEY_LEFTBRACKET: return {68, 69};
		case KEY_RIGHTBRACKET: return {62, 63};
		case KEY_BACKSLASH: return {199, 200};
		case KEY_CAPSLOCK: return {72, 75, 96, 72};
		case KEY_SEMICOLON: return {193, 194};
		case KEY_APOSTROPHE: return {27, 28};
		case KEY_RETURN:
		case KEY_KP_ENTER: return {154, 155};
		case KEY_LSHIFT:
		case KEY_RSHIFT: return {195, 198, 96, 64};
		case KEY_COMMA: return {80, 81};
		case KEY_PERIOD:
		case KEY_KP_PERIOD: return {173, 174};
		case KEY_SLASH:
		case KEY_KP_DIVIDE: return {201, 202};
		case KEY_LCTRL:
		case KEY_RCTRL: return {84, 85, 96, 72};
		case KEY_LALT:
		case KEY_RALT: return {23, 24, 96, 72};
		case KEY_LGUI:
		case KEY_RGUI: return {225, 226};
		case KEY_SPACE: return {203, 206, 96, 56};
		case KEY_PRINTSCREEN: return {177, 178};
		case KEY_SCROLLLOCK: return {191, 192};
		case KEY_PAUSE: return {169, 172};
		case KEY_INSERT: return {138, 139};
		case KEY_HOME: return {134, 135};
		case KEY_PAGEUP: return {167, 168};
		case KEY_DELETE: return {88, 89};
		case KEY_END: return {92, 93};
		case KEY_PAGEDOWN: return {165, 166};
		case KEY_UP: return {35, 36};
		case KEY_DOWN: return {29, 30};
		case KEY_LEFT: return {31, 32};
		case KEY_RIGHT: return {33, 34};
		case KEY_NUMLOCKCLEAR: return {152, 153};
		case KEY_KP_MULTIPLY: return {52, 53};
		case KEY_KP_PLUS: return {156, 157, 68, 96};
		case KEY_MOUSE_1: return {235, 236};
		case KEY_MOUSE_2: return {239, 240};
		case KEY_MOUSE_3: return {241, 244};
		case KEY_MOUSE_4: return {250, 251};
		case KEY_MOUSE_5: return {252, 253};
		case KEY_MOUSE_WHEEL_UP: return {245, 246, 110, 110};
		case KEY_MOUSE_WHEEL_DOWN: return {242, 243, 110, 110};
		default: return {-1, -1};
		}
	}

	// 以指针在键面上的落点为光轴，先转动键盘，再绕横轴倾斜。键面在 Z=0，
	// 底板和键帽下沿位于它后面。投影和反向拾取使用相同的焦距与角度。
	struct SKeyboard2DCamera
	{
		vec2 m_Pivot{};
		float m_Zoom = 1.0f;
		float m_RollSin = 0.0f;
		float m_RollCos = 1.0f;
		float m_PitchSin = 0.0f;
		float m_PitchCos = 1.0f;
		float m_InvDistance = 0.0f;

		SKeyboard2DCamera(const SKeyboardLayout2D &Layout, vec2 Pivot, float Progress) :
			m_Pivot(Pivot)
		{
			using namespace ui_token::bind_studio;
			const float Amount = std::clamp(Progress, 0.0f, 1.0f);
			if(Amount == 0.0f || Layout.m_Pitch <= 0.0f)
				return;
			m_Zoom = 1.0f + (FOCUS_ZOOM_2D - 1.0f) * Amount;
			m_RollSin = std::sin(FOCUS_ROLL_2D * Amount);
			m_RollCos = std::cos(FOCUS_ROLL_2D * Amount);
			m_PitchSin = std::sin(FOCUS_PITCH_2D * Amount);
			m_PitchCos = std::cos(FOCUS_PITCH_2D * Amount);
			m_InvDistance = Amount / std::max(Layout.m_Board.w * 1.2f, Layout.m_Pitch * 15.0f);
		}

		bool Active() const { return m_InvDistance > 0.0f; }

		vec2 Project(vec2 Point, float Height = 0.0f) const
		{
			if(!Active())
				return Point;
			const vec2 Delta = Point - m_Pivot;
			const float X = Delta.x * m_RollCos - Delta.y * m_RollSin;
			const float Y = Delta.x * m_RollSin + Delta.y * m_RollCos;
			const float Depth = Y * m_PitchSin + Height * m_PitchCos;
			return m_Pivot + vec2(X, Y * m_PitchCos - Height * m_PitchSin) * (m_Zoom / std::max(0.1f, 1.0f - Depth * m_InvDistance));
		}

		vec2 Unproject(vec2 Screen) const
		{
			if(!Active())
				return Screen;
			const vec2 Delta = Screen - m_Pivot;
			const float Divisor = std::max(0.1f, m_Zoom * m_PitchCos + Delta.y * m_PitchSin * m_InvDistance);
			const float X = Delta.x * m_PitchCos / Divisor;
			const float Y = Delta.y / Divisor;
			return m_Pivot + vec2(X * m_RollCos + Y * m_RollSin, Y * m_RollCos - X * m_RollSin);
		}

		CUIRect Bounds(const CUIRect &Rect) const
		{
			const vec2 A = Project(Rect.TopLeft());
			const vec2 B = Project(vec2(Rect.x + Rect.w, Rect.y));
			const vec2 C = Project(vec2(Rect.x, Rect.y + Rect.h));
			const vec2 D = Project(Rect.TopLeft() + Rect.Size());
			const float Left = std::min({A.x, B.x, C.x, D.x});
			const float Top = std::min({A.y, B.y, C.y, D.y});
			return {Left, Top, std::max({A.x, B.x, C.x, D.x}) - Left, std::max({A.y, B.y, C.y, D.y}) - Top};
		}
	};

	struct SKeyboard2DFocus
	{
		CUIRect m_Clear{};
		CUIRect m_Outline{};
		float m_OutlineAlpha = 0.0f;
		float m_Feather = 0.0f;

		SKeyboard2DFocus(const SKeyboard2DCamera &Camera, const CUIRect &Key, const CUIRect &Moving, float Pitch)
		{
			const float Margin = Pitch * ui_token::bind_studio::FOCUS_CLEAR_2D;
			if(Margin <= 0.0f || Key.w <= 0.0f)
				return;

			// 清晰区随焦点收拢。新键和相邻一圈始终清晰，跨区时最多向后多留一圈。
			const float Left = std::clamp(Moving.x, Key.x - Margin, Key.x);
			const float Top = std::clamp(Moving.y, Key.y - Margin, Key.y);
			const float Right = std::clamp(Moving.x + Moving.w, Key.x + Key.w, Key.x + Key.w + Margin);
			const float Bottom = std::clamp(Moving.y + Moving.h, Key.y + Key.h, Key.y + Key.h + Margin);
			m_Clear = Camera.Bounds(PadRect({Left, Top, Right - Left, Bottom - Top}, Margin, Margin));
			m_Feather = Pitch * Camera.m_Zoom * ui_token::bind_studio::FOCUS_FEATHER_2D;

			// 大幅移向另一排或鼠标时，先淡去远处的描边，避免横穿无关的键帽。
			const float Pad = std::min(Moving.w, Moving.h) * 0.054f;
			m_Outline = PadRect(Moving, Pad, Pad);
			const float Distance = length(Moving.Center() - Key.Center());
			m_OutlineAlpha = std::max(0.0f, 1.0f - Distance / (2.0f * Margin));
		}

		CUIRect Outer() const { return PadRect(m_Clear, m_Feather, m_Feather); }

		float BlurAt(vec2 Point) const
		{
			const float Dx = std::max(0.0f, std::abs(Point.x - m_Clear.Center().x) - m_Clear.w * 0.5f);
			const float Dy = std::max(0.0f, std::abs(Point.y - m_Clear.Center().y) - m_Clear.h * 0.5f);
			return std::min(1.0f, length(vec2(Dx, Dy)) / std::max(0.001f, m_Feather));
		}
	};

	struct SKeyboard2D
	{
		static constexpr std::array<int, 7> s_aMouseKeys = {KEY_MOUSE_1, KEY_MOUSE_3, KEY_MOUSE_2, KEY_MOUSE_WHEEL_UP, KEY_MOUSE_WHEEL_DOWN, KEY_MOUSE_4, KEY_MOUSE_5};
		const SKeyboardModelSpec &m_Model;
		CUIRect m_Canvas;
		CUIRect m_Inspector;
		SKeyboardLayout2D m_Layout;

		SKeyboard2D(const SKeyboardModelSpec &Model, const SWorkspaceLayout2D &Workspace) :
			m_Model(Model),
			m_Canvas(Workspace.m_Canvas),
			m_Inspector(Workspace.m_Inspector)
		{
			vec2 Grid(0.0f, 0.0f);
			for(const auto &Key : Model.m_vKeys)
			{
				Grid.x = std::max(Grid.x, Key.m_X + Key.m_W);
				Grid.y = std::max(Grid.y, Key.m_Y + Key.m_H);
			}
			m_Layout = LayoutKeyboard2D(Workspace.m_KeyboardArea, Grid, static_cast<int>(s_aMouseKeys.size()));
		}

		bool InInspector(vec2 Mouse) const { return PointInRect(m_Inspector, Mouse.x, Mouse.y); }

		template<typename F>
		void ForEachKey(F &&Visit) const
		{
			if(m_Layout.m_Pitch <= 0.0f)
				return;
			for(const auto &Key : m_Model.m_vKeys)
				Visit(Key.m_DdnetKey, m_Layout.KeyRect(Key.m_X, Key.m_Y, Key.m_W, Key.m_H), Key.m_pLabel);
			for(size_t i = 0; i < s_aMouseKeys.size(); ++i)
				Visit(s_aMouseKeys[i], m_Layout.MouseRect(static_cast<int>(i)), nullptr);
		}

		CUIRect KeyBounds(int DdnetKey) const
		{
			CUIRect Result{};
			ForEachKey([&](int Key, const CUIRect &Rect, const char *) {
				if(Key == DdnetKey)
					Result = Rect;
			});
			return Result;
		}

		// 配列外的实体键单独画在空白处，不写入布局，也不会成为原键盘的悬停命中区。
		CUIRect TemporaryKey(int Key, bool Locked, float Scale) const
		{
			if(!Locked || Key <= KEY_UNKNOWN || Key >= KEY_MOUSE_1 || Scale <= 0.0f ||
				m_Layout.m_Pitch <= 0.0f || KeyBounds(Key).w > 0.0f)
				return {};

			const float Gap = ui_token::bind_studio::PANEL_GAP * Scale;
			const auto FreeAreas = [&](const CUIRect &Rect) {
				const auto Block = PadRect(Rect, m_Layout.m_Pitch * 0.5f, m_Layout.m_Pitch * 0.5f);
				const float Right = Block.x + Block.w;
				const float Bottom = Block.y + Block.h;
				return std::array<CUIRect, 4>{{
					{m_Canvas.x, m_Canvas.y, Block.x - m_Canvas.x, m_Canvas.h},
					{Right, m_Canvas.y, m_Canvas.x + m_Canvas.w - Right, m_Canvas.h},
					{m_Canvas.x, m_Canvas.y, m_Canvas.w, Block.y - m_Canvas.y},
					{m_Canvas.x, Bottom, m_Canvas.w, m_Canvas.y + m_Canvas.h - Bottom},
				}};
			};
			// 先取面板两侧空间，给水平连线留位置。镜头拉回全景时临时键保持原位。
			const auto Sides = FreeAreas(m_Inspector);
			const auto Board = FreeAreas(m_Layout.m_Board);
			const auto Mouse = FreeAreas(m_Layout.m_Mouse);
			const auto Image = KeycapImage(Key);
			const float Ratio = Image.m_Solid < 0 ? 1.8f : static_cast<float>(Image.m_Width) / Image.m_Height;
			CUIRect Result{};
			float Best = 0.0f;
			for(const auto &Side : {Sides[0], Sides[1]})
			{
				for(const auto &A : Board)
				{
					for(const auto &B : Mouse)
					{
						const auto Area = Side.Intersection(A).Intersection(B);
						const float Space = std::min((Area.w - 2.0f * Gap) / Ratio, Area.h - 2.0f * Gap);
						if(Space <= Best)
							continue;
						Best = Space;
						const float H = std::min(Space, ui_token::bind_studio::TEMPORARY_KEY_SIZE * Scale);
						const float W = H * Ratio;
						Result = {Area.Center().x - W * 0.5f, Area.Center().y - H * 0.5f, W, H};
					}
				}
			}
			return Result;
		}

		int KeyAt(float X, float Y) const
		{
			int Hit = KEY_UNKNOWN;
			ForEachKey([&](int Key, const CUIRect &Rect, const char *) {
				if(PointInRect(Rect, X, Y))
					Hit = Key;
			});
			return Hit;
		}
	};

	struct SKeyboard2DPointer
	{
		enum class EPhase
		{
			HOVER,
			PRESS,
			DRAG,
			RELEASE,
			BLOCKED,
		};

		struct SResult
		{
			int m_Focus = KEY_UNKNOWN;
			bool m_Clicked = false;
		};

		enum class EFocus
		{
			FOLLOW,
			LOCKED,
			RETURN_FROM_INSPECTOR,
		};

		int m_Pressed = KEY_UNKNOWN;
		int m_CameraKey = KEY_UNKNOWN;
		int m_PendingModifier = KEY_UNKNOWN;
		EFocus m_Focus = EFocus::FOLLOW;
		// 用键距保存光轴，锁定时改变窗口大小仍然对准同一键面位置。
		vec2 m_TargetPivotGrid{};
		vec2 m_LastMouseGrid{};
		bool m_CloseUp = false;
		CKeyboard2DMotion m_Motion;

		bool Locked() const { return m_Focus != EFocus::FOLLOW; }

		// 修饰键单独敲击时选中它，参与组合键时只选主键。快捷键和编辑器输入会取消待选键。
		bool AcceptKey(const IInput::CEvent &Event, bool IsModifier, bool Blocked)
		{
			if(Blocked)
			{
				m_PendingModifier = KEY_UNKNOWN;
				return false;
			}
			if(Event.m_Flags & IInput::FLAG_REPEAT)
				return false;
			if(Event.m_Flags & IInput::FLAG_PRESS)
			{
				m_PendingModifier = IsModifier ? Event.m_Key : KEY_UNKNOWN;
				return !IsModifier && Event.m_Key > KEY_UNKNOWN && Event.m_Key < KEY_MOUSE_1;
			}
			if((Event.m_Flags & IInput::FLAG_RELEASE) && IsModifier && Event.m_Key == m_PendingModifier)
			{
				m_PendingModifier = KEY_UNKNOWN;
				return true;
			}
			return false;
		}

		// 实体键可能落在当前特写外。点击键帽时则保留鼠标下的投影位置。
		void LockKey(int Key)
		{
			m_Pressed = KEY_UNKNOWN;
			m_CameraKey = Key;
			m_Focus = EFocus::LOCKED;
		}

		SKeyboard2DCamera Camera(const SKeyboardLayout2D &Layout) const
		{
			return {Layout, Layout.m_Board.TopLeft() + m_Motion.PivotGrid() * Layout.m_Pitch, m_Motion.Progress()};
		}

		int Track(CUiV2AnimationRuntime &Anim, const SKeyboard2D &Keyboard, vec2 Mouse, EPhase Phase)
		{
			const auto &Layout = Keyboard.m_Layout;
			const auto OverPlate = [&](vec2 Point) {
				return PointInRect(Layout.m_Board, Point.x, Point.y) || PointInRect(Layout.m_Mouse, Point.x, Point.y);
			};
			const bool InCanvas = PointInRect(Keyboard.m_Canvas, Mouse.x, Mouse.y) && Layout.m_Pitch > 0.0f;
			const bool Pressed = Phase == EPhase::PRESS || Phase == EPhase::DRAG || Phase == EPhase::RELEASE;
			const bool InInspector = Keyboard.InInspector(Mouse);
			const bool Blocked = Phase == EPhase::BLOCKED || !InCanvas || InInspector;
			if(m_CameraKey != KEY_UNKNOWN || Blocked)
			{
				if(m_CameraKey != KEY_UNKNOWN)
				{
					const CUIRect Target = Keyboard.KeyBounds(m_CameraKey);
					m_CloseUp = Target.w > 0.0f && Layout.m_Pitch > 0.0f;
					if(m_CloseUp)
						m_TargetPivotGrid = (Target.Center() - Layout.m_Board.TopLeft()) / Layout.m_Pitch;
				}
				else
				{
					if(!Locked() && (InInspector || !OverPlate(Mouse)))
						m_CloseUp = false;
					m_TargetPivotGrid = m_Motion.PivotGrid();
				}
				m_Motion.UpdateCamera(Anim, m_TargetPivotGrid, m_CloseUp, Pressed && !Blocked);
				if(Blocked)
					return KEY_UNKNOWN;
				m_LastMouseGrid = (Mouse - Layout.m_Board.TopLeft()) / Layout.m_Pitch;
				const vec2 Point = Camera(Layout).Unproject(Mouse);
				return Keyboard.KeyAt(Point.x, Point.y);
			}

			const vec2 Grid = (Mouse - Layout.m_Board.TopLeft()) / Layout.m_Pitch;
			const float Travel = length(Grid - m_LastMouseGrid);
			m_LastMouseGrid = Grid;
			const bool CanFollow = !Locked() && m_Pressed == KEY_UNKNOWN && (Phase == EPhase::HOVER || Phase == EPhase::PRESS);
			if(CanFollow && !m_CloseUp && Keyboard.KeyAt(Mouse.x, Mouse.y) != KEY_UNKNOWN)
			{
				m_TargetPivotGrid = Grid;
				m_CloseUp = true;
			}
			else if(!CanFollow || Pressed)
				m_TargetPivotGrid = m_Motion.PivotGrid();
			else if(m_CloseUp && Travel > 0.0f)
			{
				// 相邻键只换焦点。超过一圈才更新平移目标，实际镜头由动效轨道连续接管。
				const vec2 Delta = Grid - m_TargetPivotGrid;
				const float Distance = length(Delta);
				const float Radius = Camera(Layout).m_Zoom * ui_token::bind_studio::FOCUS_CLEAR_2D;
				if(Distance > Radius)
					m_TargetPivotGrid += Delta * (std::min(Distance - Radius, Travel) / Distance);
			}

			// 先确定本帧镜头再反投影。右栏立即跟随指针下的键，不等待景深过渡。
			m_Motion.UpdateCamera(Anim, m_TargetPivotGrid, m_CloseUp, Pressed);
			const vec2 Point = Camera(Layout).Unproject(Mouse);
			const int Hit = Keyboard.KeyAt(Point.x, Point.y);
			if(CanFollow && Hit == KEY_UNKNOWN && !OverPlate(Point) && !OverPlate(Mouse))
				m_CloseUp = false;
			return Hit;
		}

		// 进入右栏后仍显示锁，回到键帽上再恢复跟随。只在原键上松手才算点击。
		SResult Update(int Hovered, bool InInspector, EPhase Phase)
		{
			if(Phase == EPhase::BLOCKED)
			{
				m_Pressed = KEY_UNKNOWN;
				return {};
			}
			if(InInspector)
			{
				if(Locked())
					m_Focus = EFocus::RETURN_FROM_INSPECTOR;
				m_Pressed = KEY_UNKNOWN;
				return {};
			}
			if(Phase == EPhase::HOVER)
				m_Pressed = KEY_UNKNOWN;
			else if(Phase == EPhase::PRESS)
				m_Pressed = Hovered;
			if(Phase == EPhase::RELEASE)
			{
				const bool Clicked = Hovered != KEY_UNKNOWN && Hovered == m_Pressed;
				m_Pressed = KEY_UNKNOWN;
				if(Clicked)
				{
					m_CameraKey = KEY_UNKNOWN;
					m_Focus = EFocus::LOCKED;
					return {Hovered, true};
				}
				return {};
			}
			if(m_Focus == EFocus::LOCKED || Phase == EPhase::DRAG || Hovered == KEY_UNKNOWN)
				return {};
			m_Focus = EFocus::FOLLOW;
			m_CameraKey = KEY_UNKNOWN;
			return {Hovered, false};
		}
	};
}

#endif
