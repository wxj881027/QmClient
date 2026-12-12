#include "bind_keyboard_layouts.h"

#include <engine/keys.h>
#include <engine/shared/localization.h>

#include <initializer_list>

namespace qm_bind_studio
{
	namespace
	{
		constexpr const char *s_apFunctionKeys[] = {"F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12"};

		struct SRowKey
		{
			const char *m_pLabel;
			int m_DdnetKey;
			float m_Width = 1.0f;
		};

		void AppendRow(std::vector<SKeyDef> &vKeys, float Y, std::initializer_list<SRowKey> Row)
		{
			float X = 0.0f;
			for(const auto &Key : Row)
			{
				vKeys.push_back({Key.m_pLabel, Key.m_DdnetKey, X, Y, Key.m_Width});
				X += Key.m_Width;
			}
		}

		void AppendMainAlphas(std::vector<SKeyDef> &vKeys, float RowOffsetY)
		{
			const float R1 = RowOffsetY;
			const float R2 = RowOffsetY + 1.0f;
			const float R3 = RowOffsetY + 2.0f;
			const float R4 = RowOffsetY + 3.0f;

			AppendRow(vKeys, R1, {
						     {"`", KEY_GRAVE},
						     {"1", KEY_1},
						     {"2", KEY_2},
						     {"3", KEY_3},
						     {"4", KEY_4},
						     {"5", KEY_5},
						     {"6", KEY_6},
						     {"7", KEY_7},
						     {"8", KEY_8},
						     {"9", KEY_9},
						     {"0", KEY_0},
						     {"-", KEY_MINUS},
						     {"=", KEY_EQUALS},
						     {"BKSP", KEY_BACKSPACE, 2.0f},
					     });

			AppendRow(vKeys, R2, {
						     {"TAB", KEY_TAB, 1.5f},
						     {"Q", KEY_Q},
						     {"W", KEY_W},
						     {"E", KEY_E},
						     {"R", KEY_R},
						     {"T", KEY_T},
						     {"Y", KEY_Y},
						     {"U", KEY_U},
						     {"I", KEY_I},
						     {"O", KEY_O},
						     {"P", KEY_P},
						     {"[", KEY_LEFTBRACKET},
						     {"]", KEY_RIGHTBRACKET},
						     {"\\", KEY_BACKSLASH, 1.5f},
					     });

			AppendRow(vKeys, R3, {
						     {"CAPS", KEY_CAPSLOCK, 1.75f},
						     {"A", KEY_A},
						     {"S", KEY_S},
						     {"D", KEY_D},
						     {"F", KEY_F},
						     {"G", KEY_G},
						     {"H", KEY_H},
						     {"J", KEY_J},
						     {"K", KEY_K},
						     {"L", KEY_L},
						     {";", KEY_SEMICOLON},
						     {"'", KEY_APOSTROPHE},
						     {"ENTER", KEY_RETURN, 2.25f},
					     });

			AppendRow(vKeys, R4, {
						     {"SHIFT", KEY_LSHIFT, 2.25f},
						     {"Z", KEY_Z},
						     {"X", KEY_X},
						     {"C", KEY_C},
						     {"V", KEY_V},
						     {"B", KEY_B},
						     {"N", KEY_N},
						     {"M", KEY_M},
						     {",", KEY_COMMA},
						     {".", KEY_PERIOD},
						     {"/", KEY_SLASH},
					     });
		}

		void AppendNumpadCluster(std::vector<SKeyDef> &vKeys, float OffsetX, float OffsetY)
		{
			vKeys.push_back({"NUM", KEY_NUMLOCKCLEAR, OffsetX, OffsetY});
			vKeys.push_back({"/", KEY_KP_DIVIDE, OffsetX + 1.0f, OffsetY});
			vKeys.push_back({"*", KEY_KP_MULTIPLY, OffsetX + 2.0f, OffsetY});
			vKeys.push_back({"-", KEY_KP_MINUS, OffsetX + 3.0f, OffsetY});

			vKeys.push_back({"7", KEY_KP_7, OffsetX, OffsetY + 1.0f});
			vKeys.push_back({"8", KEY_KP_8, OffsetX + 1.0f, OffsetY + 1.0f});
			vKeys.push_back({"9", KEY_KP_9, OffsetX + 2.0f, OffsetY + 1.0f});
			vKeys.push_back({"+", KEY_KP_PLUS, OffsetX + 3.0f, OffsetY + 1.0f, 1.0f, 2.0f});

			vKeys.push_back({"4", KEY_KP_4, OffsetX, OffsetY + 2.0f});
			vKeys.push_back({"5", KEY_KP_5, OffsetX + 1.0f, OffsetY + 2.0f});
			vKeys.push_back({"6", KEY_KP_6, OffsetX + 2.0f, OffsetY + 2.0f});

			vKeys.push_back({"1", KEY_KP_1, OffsetX, OffsetY + 3.0f});
			vKeys.push_back({"2", KEY_KP_2, OffsetX + 1.0f, OffsetY + 3.0f});
			vKeys.push_back({"3", KEY_KP_3, OffsetX + 2.0f, OffsetY + 3.0f});
			vKeys.push_back({"ENT", KEY_KP_ENTER, OffsetX + 3.0f, OffsetY + 3.0f, 1.0f, 2.0f});

			vKeys.push_back({"0", KEY_KP_0, OffsetX, OffsetY + 4.0f, 2.0f});
			vKeys.push_back({".", KEY_KP_PERIOD, OffsetX + 2.0f, OffsetY + 4.0f});
		}

		SKeyboardModelSpec BuildCompact60Spec()
		{
			SKeyboardModelSpec Spec;
			Spec.m_pShortLabel = Localizable("60%");
			AppendMainAlphas(Spec.m_vKeys, 0.0f);
			if(!Spec.m_vKeys.empty())
			{
				Spec.m_vKeys[0].m_pLabel = "ESC";
				Spec.m_vKeys[0].m_DdnetKey = KEY_ESCAPE;
			}
			Spec.m_vKeys.push_back({"SHIFT", KEY_RSHIFT, 12.25f, 3.0f, 2.75f});
			AppendRow(Spec.m_vKeys, 4.0f, {
							      {"CTRL", KEY_LCTRL, 1.25f},
							      {"WIN", KEY_LGUI, 1.25f},
							      {"ALT", KEY_LALT, 1.25f},
							      {"SPACE", KEY_SPACE, 6.25f},
							      {"ALT", KEY_RALT, 1.25f},
							      {"FN", KEY_UNKNOWN, 1.25f},
							      {"CTRL", KEY_RCTRL, 2.5f},
						      });
			return Spec;
		}

		SKeyboardModelSpec BuildPro75Spec()
		{
			SKeyboardModelSpec Spec;
			Spec.m_pShortLabel = Localizable("75%");

			Spec.m_vKeys.push_back({"ESC", KEY_ESCAPE, 0.0f, 0.0f});
			for(int i = 1; i <= 12; ++i)
			{
				const float Gap = i <= 4 ? 0.25f : (i <= 8 ? 0.5f : 0.75f);
				Spec.m_vKeys.push_back({s_apFunctionKeys[i - 1], KEY_F1 + (i - 1), static_cast<float>(i) + Gap, 0.0f});
			}
			Spec.m_vKeys.push_back({"DEL", KEY_DELETE, 14.0f, 0.0f});
			AppendMainAlphas(Spec.m_vKeys, 1.25f);
			Spec.m_vKeys.push_back({"SHIFT", KEY_RSHIFT, 12.25f, 4.25f, 1.75f});
			Spec.m_vKeys.push_back({"\xE2\x86\x91", KEY_UP, 14.0f, 4.25f});
			Spec.m_vKeys.push_back({"END", KEY_END, 15.25f, 4.25f});

			Spec.m_vKeys.push_back({"HOME", KEY_HOME, 15.25f, 1.25f});
			Spec.m_vKeys.push_back({"PGUP", KEY_PAGEUP, 15.25f, 2.25f});
			Spec.m_vKeys.push_back({"PGDN", KEY_PAGEDOWN, 15.25f, 3.25f});

			AppendRow(Spec.m_vKeys, 5.25f, {
							       {"CTRL", KEY_LCTRL, 1.25f},
							       {"WIN", KEY_LGUI, 1.25f},
							       {"ALT", KEY_LALT, 1.25f},
							       {"SPACE", KEY_SPACE, 6.25f},
							       {"ALT", KEY_RALT},
							       {"FN", KEY_UNKNOWN},
							       {"CTRL", KEY_RCTRL},
						       });
			Spec.m_vKeys.push_back({"\xE2\x86\x90", KEY_LEFT, 13.0f, 5.25f});
			Spec.m_vKeys.push_back({"\xE2\x86\x93", KEY_DOWN, 14.0f, 5.25f});
			Spec.m_vKeys.push_back({"\xE2\x86\x92", KEY_RIGHT, 15.0f, 5.25f});
			return Spec;
		}

		SKeyboardModelSpec BuildTkl80Spec()
		{
			SKeyboardModelSpec Spec;
			Spec.m_pShortLabel = Localizable("80%");

			Spec.m_vKeys.push_back({"ESC", KEY_ESCAPE, 0.0f, 0.0f});
			for(int i = 1; i <= 12; ++i)
			{
				const float BaseOffset = i <= 4 ? 1.0f : (i <= 8 ? 1.5f : 2.0f);
				Spec.m_vKeys.push_back({s_apFunctionKeys[i - 1], KEY_F1 + (i - 1), BaseOffset + static_cast<float>(i), 0.0f});
			}
			Spec.m_vKeys.push_back({"PRT", KEY_PRINTSCREEN, 15.5f, 0.0f});
			Spec.m_vKeys.push_back({"SCR", KEY_SCROLLLOCK, 16.5f, 0.0f});
			Spec.m_vKeys.push_back({"PAU", KEY_PAUSE, 17.5f, 0.0f});

			AppendMainAlphas(Spec.m_vKeys, 1.35f);
			Spec.m_vKeys.push_back({"SHIFT", KEY_RSHIFT, 12.25f, 4.35f, 2.75f});

			AppendRow(Spec.m_vKeys, 5.35f, {
							       {"CTRL", KEY_LCTRL, 1.25f},
							       {"WIN", KEY_LGUI, 1.25f},
							       {"ALT", KEY_LALT, 1.25f},
							       {"SPACE", KEY_SPACE, 6.25f},
							       {"ALT", KEY_RALT, 1.25f},
							       {"FN", KEY_UNKNOWN, 1.25f},
							       {"CTRL", KEY_RCTRL, 2.5f},
						       });

			Spec.m_vKeys.push_back({"INS", KEY_INSERT, 15.5f, 1.35f});
			Spec.m_vKeys.push_back({"HOME", KEY_HOME, 16.5f, 1.35f});
			Spec.m_vKeys.push_back({"PGUP", KEY_PAGEUP, 17.5f, 1.35f});
			Spec.m_vKeys.push_back({"DEL", KEY_DELETE, 15.5f, 2.35f});
			Spec.m_vKeys.push_back({"END", KEY_END, 16.5f, 2.35f});
			Spec.m_vKeys.push_back({"PGDN", KEY_PAGEDOWN, 17.5f, 2.35f});

			Spec.m_vKeys.push_back({"\xE2\x86\x91", KEY_UP, 16.5f, 4.35f});
			Spec.m_vKeys.push_back({"\xE2\x86\x90", KEY_LEFT, 15.5f, 5.35f});
			Spec.m_vKeys.push_back({"\xE2\x86\x93", KEY_DOWN, 16.5f, 5.35f});
			Spec.m_vKeys.push_back({"\xE2\x86\x92", KEY_RIGHT, 17.5f, 5.35f});
			return Spec;
		}

		SKeyboardModelSpec BuildFull104Spec()
		{
			SKeyboardModelSpec Spec = BuildTkl80Spec();
			Spec.m_pShortLabel = Localizable("100%");
			AppendNumpadCluster(Spec.m_vKeys, 19.0f, 1.35f);
			return Spec;
		}

		SKeyboardModelSpec BuildNumpad21Spec()
		{
			SKeyboardModelSpec Spec;
			Spec.m_pShortLabel = Localizable("Numpad");

			Spec.m_vKeys.push_back({"ESC", KEY_ESCAPE, 0.0f, 0.0f});
			Spec.m_vKeys.push_back({"TAB", KEY_TAB, 1.0f, 0.0f});
			Spec.m_vKeys.push_back({"BKSP", KEY_BACKSPACE, 2.0f, 0.0f});
			AppendNumpadCluster(Spec.m_vKeys, 0.0f, 1.2f);
			return Spec;
		}

		SKeyboardModelSpec BuildKeypadLeftSpec()
		{
			SKeyboardModelSpec Spec;
			Spec.m_pShortLabel = Localizable("Keypad");

			Spec.m_vKeys = {
				{"ESC", KEY_ESCAPE, 0.0f, 0.0f},
				{"F1", KEY_F1, 1.25f, 0.0f},
				{"F2", KEY_F2, 2.25f, 0.0f},
				{"F3", KEY_F3, 3.25f, 0.0f},
				{"F4", KEY_F4, 4.25f, 0.0f},
				{"F5", KEY_F5, 5.25f, 0.0f},

				{"`", KEY_GRAVE, 0.0f, 1.2f},
				{"1", KEY_1, 1.0f, 1.2f},
				{"2", KEY_2, 2.0f, 1.2f},
				{"3", KEY_3, 3.0f, 1.2f},
				{"4", KEY_4, 4.0f, 1.2f},
				{"5", KEY_5, 5.0f, 1.2f, 1.25f},

				{"TAB", KEY_TAB, 0.0f, 2.2f, 1.25f},
				{"Q", KEY_Q, 1.25f, 2.2f},
				{"W", KEY_W, 2.25f, 2.2f},
				{"E", KEY_E, 3.25f, 2.2f},
				{"R", KEY_R, 4.25f, 2.2f},
				{"T", KEY_T, 5.25f, 2.2f},

				{"CAPS", KEY_CAPSLOCK, 0.0f, 3.2f, 1.25f},
				{"A", KEY_A, 1.25f, 3.2f},
				{"S", KEY_S, 2.25f, 3.2f},
				{"D", KEY_D, 3.25f, 3.2f},
				{"F", KEY_F, 4.25f, 3.2f},
				{"G", KEY_G, 5.25f, 3.2f},

				{"SHIFT", KEY_LSHIFT, 0.0f, 4.2f, 1.5f},
				{"Z", KEY_Z, 1.5f, 4.2f},
				{"X", KEY_X, 2.5f, 4.2f},
				{"C", KEY_C, 3.5f, 4.2f},
				{"V", KEY_V, 4.5f, 4.2f},
				{"B", KEY_B, 5.5f, 4.2f, 0.75f},

				{"CTRL", KEY_LCTRL, 0.0f, 5.2f, 1.5f},
				{"ALT", KEY_LALT, 1.5f, 5.2f, 1.5f},
				{"SPACE", KEY_SPACE, 3.25f, 5.2f, 3.0f},
			};
			return Spec;
		}
	}

	SKeyboardModelSpec BuildKeyboardModelSpec(EKeyboardModelId Id)
	{
		switch(Id)
		{
		case EKeyboardModelId::COMPACT_60: return BuildCompact60Spec();
		case EKeyboardModelId::PRO_75: return BuildPro75Spec();
		case EKeyboardModelId::TKL_80: return BuildTkl80Spec();
		case EKeyboardModelId::FULL_104: return BuildFull104Spec();
		case EKeyboardModelId::NUMPAD_21: return BuildNumpad21Spec();
		case EKeyboardModelId::KEYPAD_LEFT: return BuildKeypadLeftSpec();
		default: return BuildPro75Spec();
		}
	}
}
