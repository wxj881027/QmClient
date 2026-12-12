#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEYBOARD_2D_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEYBOARD_2D_H

#include "bind_studio_layout.h"
#include "keyboard3d/model.h"

#include <engine/keys.h>

#include <array>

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

	struct SKeyboard2D
	{
		static constexpr std::array<int, 7> s_aMouseKeys = {KEY_MOUSE_1, KEY_MOUSE_3, KEY_MOUSE_2, KEY_MOUSE_WHEEL_UP, KEY_MOUSE_WHEEL_DOWN, KEY_MOUSE_4, KEY_MOUSE_5};
		const qm_keyboard3d::SKeyboardModelSpec &m_Model;
		SKeyboardLayout2D m_Layout;

		SKeyboard2D(const qm_keyboard3d::SKeyboardModelSpec &Model, const CUIRect &Canvas) :
			m_Model(Model)
		{
			vec2 Grid(0.0f, 0.0f);
			for(const auto &Key : Model.m_vKeys)
			{
				Grid.x = std::max(Grid.x, Key.m_X + Key.m_W);
				Grid.y = std::max(Grid.y, Key.m_Y + Key.m_H);
			}
			m_Layout = LayoutKeyboard2D(Canvas, Grid, static_cast<int>(s_aMouseKeys.size()));
		}

		template<typename F>
		void ForEachKey(F &&Visit) const
		{
			if(m_Layout.m_Pitch <= 0.0f)
				return;
			for(const auto &Key : m_Model.m_vKeys)
				Visit(Key.m_DdnetKey, m_Layout.KeyRect(Key.m_X, Key.m_Y, Key.m_W, Key.m_H), Key.m_Label.c_str());
			for(size_t i = 0; i < s_aMouseKeys.size(); ++i)
				Visit(s_aMouseKeys[i], m_Layout.MouseRect(static_cast<int>(i)), nullptr);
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
		EFocus m_Focus = EFocus::FOLLOW;

		bool Locked() const { return m_Focus != EFocus::FOLLOW; }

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
					m_Focus = EFocus::LOCKED;
					return {Hovered, true};
				}
				return {};
			}
			if(m_Focus == EFocus::LOCKED || Phase == EPhase::DRAG || Hovered == KEY_UNKNOWN)
				return {};
			m_Focus = EFocus::FOLLOW;
			return {Hovered, false};
		}
	};
}

#endif
