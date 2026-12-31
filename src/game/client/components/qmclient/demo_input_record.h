#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_DEMO_INPUT_RECORD_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_DEMO_INPUT_RECORD_H

#include <engine/input.h>
#include <engine/keys.h>

#include <array>
#include <cstdint>
#include <span>

// 录像的 HUD、键鼠、手柄消息按同一游戏 tick 连续发送。滚轮按输入帧单独发送。
class CQmDemoInputRecord
{
	int m_LastTick = -1;

public:
	struct SPlan
	{
		bool m_SendState;
		bool m_CheckWheel;
	};

	void Reset() { m_LastTick = -1; }

	SPlan Begin(int Tick, bool Force, bool Recording)
	{
		if(!Force && !Recording)
			return {};
		const bool SendState = Force || Tick != m_LastTick;
		m_LastTick = Tick;
		return {SendState, !Force};
	}

	static_assert(KEY_FIRST == 0 && KEY_LAST % 8 == 0);
	static constexpr int KEY_BYTES = KEY_LAST / 8;
	using TKeyBytes = std::array<unsigned char, KEY_BYTES>;

	static bool KeyPressed(std::span<const unsigned char, KEY_BYTES> Keys, int Key)
	{
		return Key >= KEY_FIRST && Key < KEY_LAST && (Keys[Key >> 3] & (1U << (Key & 7))) != 0;
	}

	static TKeyBytes CaptureKeys(const IInput &Input)
	{
		TKeyBytes aKeys;
		const auto Pack = [&](const auto &Down) {
			for(int Byte = 0; Byte < KEY_BYTES; ++Byte)
			{
				unsigned Bits = 0;
				for(int Bit = 0; Bit < 8; ++Bit)
					Bits |= static_cast<unsigned>(Down(Byte * 8 + Bit)) << Bit;
				aKeys[Byte] = static_cast<unsigned char>(Bits);
			}
		};
		const auto Current = Input.KeyStates().m_Current;
		if(Current.size() >= KEY_LAST)
			Pack([&](int Key) { return Current[Key]; });
		else
			Pack([&](int Key) { return Input.KeyIsPressed(Key); });

		// 原生鼠标独立采样，必须覆盖窗口按键状态，不能将组合键或滚轮也覆盖。
		static_assert(KEY_MOUSE_1 + NUM_MOUSE_BUTTONS <= KEY_LAST);
		for(int Button = 1; Button <= NUM_MOUSE_BUTTONS; ++Button)
		{
			const int Key = KEY_MOUSE_1 + Button - 1;
			const unsigned char Mask = 1U << (Key & 7);
			if(Input.NativeMousePressed(Button))
				aKeys[Key >> 3] |= Mask;
			else
				aKeys[Key >> 3] &= ~Mask;
		}
		return aKeys;
	}

	static uint32_t GamepadButtons(const IInput &Input)
	{
		static_assert(NUM_JOYSTICK_BUTTONS <= 32 && KEY_JOYSTICK_BUTTON_0 + NUM_JOYSTICK_BUTTONS <= KEY_LAST);
		const auto Current = Input.KeyStates().m_Current;
		uint32_t Buttons = 0;
		for(int Button = 0; Button < NUM_JOYSTICK_BUTTONS; ++Button)
		{
			const int Key = KEY_JOYSTICK_BUTTON_0 + Button;
			if(Current.size() >= KEY_LAST ? Current[Key] : Input.KeyIsPressed(Key))
				Buttons |= 1U << Button;
		}
		return Buttons;
	}

	static int WheelMask(const IInput &Input)
	{
		const auto Frame = Input.KeyStates().m_Frame;
		const auto Pressed = [&](int Key) { return Frame.size() >= KEY_LAST ? Frame[Key] : Input.KeyPress(Key); };
		int Mask = 0;
		if(Pressed(KEY_MOUSE_WHEEL_UP))
			Mask |= 1 << 0;
		if(Pressed(KEY_MOUSE_WHEEL_DOWN))
			Mask |= 1 << 1;
		if(Pressed(KEY_MOUSE_WHEEL_LEFT))
			Mask |= 1 << 2;
		if(Pressed(KEY_MOUSE_WHEEL_RIGHT))
			Mask |= 1 << 3;
		return Mask;
	}
};

#endif
