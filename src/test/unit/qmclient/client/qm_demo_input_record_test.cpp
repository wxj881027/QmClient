#include <game/client/components/qmclient/demo_input_record.h>

#include <test/support/qm_ui_test_input.h>

#include <gtest/gtest.h>

#include <array>
#include <vector>

namespace
{
	class CRecordingInput final : public qm_ui_test::CTestInput
	{
	public:
		std::array<bool, KEY_LAST> m_aCurrent{};
		std::array<bool, KEY_LAST> m_aFrame{};
		std::array<bool, NUM_MOUSE_BUTTONS + 1> m_aMouse{};
		size_t m_CurrentLength = KEY_LAST;
		size_t m_FrameLength = KEY_LAST;
		mutable int m_CurrentCalls = 0;
		mutable int m_FrameCalls = 0;
		mutable std::vector<int> m_vNativeCalls;

		SKeyStateView KeyStates() const override
		{
			return {{m_aCurrent.data(), m_CurrentLength}, {m_aFrame.data(), m_FrameLength}};
		}
		bool KeyIsPressed(int Key) const override
		{
			++m_CurrentCalls;
			return m_aCurrent.at(Key);
		}
		bool KeyPress(int Key) const override
		{
			++m_FrameCalls;
			return m_aFrame.at(Key);
		}
		bool NativeMousePressed(int Button) const override
		{
			m_vNativeCalls.push_back(Button);
			return m_aMouse.at(Button);
		}
		bool GlobalKeyIsPressed(int Key) const override { return Key == KEY_LCTRL; }
	};

	TEST(QmDemoInputRecord, SharedTickGateKeepsWheelEventsAndForcedStateIndependent)
	{
		CQmDemoInputRecord Record;
		const auto Idle = Record.Begin(42, false, false);
		EXPECT_FALSE(Idle.m_SendState);
		EXPECT_FALSE(Idle.m_CheckWheel);
		const auto First = Record.Begin(42, false, true);
		EXPECT_TRUE(First.m_SendState);
		EXPECT_TRUE(First.m_CheckWheel);
		const auto Repeated = Record.Begin(42, false, true);
		EXPECT_FALSE(Repeated.m_SendState);
		EXPECT_TRUE(Repeated.m_CheckWheel);
		const auto Forced = Record.Begin(42, true, false);
		EXPECT_TRUE(Forced.m_SendState);
		EXPECT_FALSE(Forced.m_CheckWheel);
		EXPECT_FALSE(Record.Begin(42, false, true).m_SendState);
		EXPECT_TRUE(Record.Begin(43, false, true).m_SendState);
		EXPECT_TRUE(Record.Begin(42, false, true).m_SendState);
		Record.Reset();
		EXPECT_TRUE(Record.Begin(42, false, true).m_SendState);
	}

	TEST(QmDemoInputRecord, WindowKeysRetainWireLayoutAndNativeMouseOverrides)
	{
		CRecordingInput Input;
		Input.m_aCurrent[KEY_FIRST] = Input.m_aCurrent[KEY_LAST - 1] = true;
		Input.m_aCurrent[KEY_LCTRL] = Input.m_aCurrent[KEY_RSHIFT] = true;
		Input.m_aCurrent[KEY_MOUSE_1] = Input.m_aCurrent[KEY_MOUSE_WHEEL_LEFT] = true;
		Input.m_aCurrent[KEY_JOYSTICK_BUTTON_0] = Input.m_aCurrent[KEY_JOYSTICK_BUTTON_23] = true;
		Input.m_aMouse[2] = Input.m_aMouse[9] = true;
		Input.m_aFrame[KEY_MOUSE_WHEEL_UP] = Input.m_aFrame[KEY_MOUSE_WHEEL_RIGHT] = true;

		const auto aKeys = CQmDemoInputRecord::CaptureKeys(Input);
		ASSERT_EQ(aKeys.size(), 64u);
		EXPECT_EQ(aKeys.front(), 0x01);
		EXPECT_EQ(aKeys.back(), 0x80);
		EXPECT_EQ(aKeys[28], 0x21);
		EXPECT_EQ(aKeys[36], 0x10);
		EXPECT_EQ(aKeys[37], 0x48);
		EXPECT_EQ(aKeys[38], 0x01);
		EXPECT_EQ(aKeys[40], 0x80);
		EXPECT_FALSE(CQmDemoInputRecord::KeyPressed(aKeys, KEY_FIRST - 1));
		EXPECT_TRUE(CQmDemoInputRecord::KeyPressed(aKeys, KEY_FIRST));
		EXPECT_TRUE(CQmDemoInputRecord::KeyPressed(aKeys, KEY_LAST - 1));
		EXPECT_FALSE(CQmDemoInputRecord::KeyPressed(aKeys, KEY_LAST));
		EXPECT_FALSE(CQmDemoInputRecord::KeyPressed(aKeys, KEY_MOUSE_1));
		EXPECT_TRUE(CQmDemoInputRecord::KeyPressed(aKeys, KEY_MOUSE_9));
		EXPECT_EQ(CQmDemoInputRecord::GamepadButtons(Input), 0x800001u);
		EXPECT_EQ(CQmDemoInputRecord::WheelMask(Input), 9);
		EXPECT_EQ(Input.m_CurrentCalls, 0);
		EXPECT_EQ(Input.m_FrameCalls, 0);
		EXPECT_EQ(Input.m_vNativeCalls, (std::vector<int>{1, 2, 3, 4, 5, 6, 7, 8, 9}));
	}

	TEST(QmDemoInputRecord, MissingOrShortViewsFallBackIndependently)
	{
		CRecordingInput Input;
		Input.m_aCurrent[KEY_LAST - 1] = Input.m_aCurrent[KEY_JOYSTICK_BUTTON_0] = true;
		Input.m_aFrame[KEY_MOUSE_WHEEL_LEFT] = true;
		Input.m_aMouse[4] = true;
		const auto aKeys = CQmDemoInputRecord::CaptureKeys(Input);
		Input.m_CurrentLength = KEY_LAST - 1;
		EXPECT_EQ(CQmDemoInputRecord::CaptureKeys(Input), aKeys);
		EXPECT_EQ(CQmDemoInputRecord::GamepadButtons(Input), 1u);
		EXPECT_EQ(CQmDemoInputRecord::WheelMask(Input), 4);
		EXPECT_EQ(Input.m_CurrentCalls, KEY_LAST + NUM_JOYSTICK_BUTTONS);
		EXPECT_EQ(Input.m_FrameCalls, 0);

		Input.m_CurrentLength = KEY_LAST;
		Input.m_FrameLength = KEY_LAST - 1;
		EXPECT_EQ(CQmDemoInputRecord::WheelMask(Input), 4);
		EXPECT_EQ(Input.m_FrameCalls, 4);
		EXPECT_EQ(CQmDemoInputRecord::CaptureKeys(Input), aKeys);
		EXPECT_EQ(Input.m_CurrentCalls, KEY_LAST + NUM_JOYSTICK_BUTTONS);

		qm_ui_test::CTestInput Fallback;
		Fallback.m_HeldKey = KEY_LSHIFT;
		Fallback.m_RawPressedKey = KEY_MOUSE_WHEEL_DOWN;
		EXPECT_TRUE(CQmDemoInputRecord::KeyPressed(CQmDemoInputRecord::CaptureKeys(Fallback), KEY_LSHIFT));
		EXPECT_EQ(CQmDemoInputRecord::WheelMask(Fallback), 2);
	}

	TEST(QmDemoInputRecord, FocusLossClearsWindowKeysWithoutLosingFramePresses)
	{
		CRecordingInput Input;
		Input.m_aCurrent[KEY_LCTRL] = true;
		Input.m_Modifier = true;
		Input.m_aFrame[KEY_MOUSE_WHEEL_DOWN] = true;
		EXPECT_TRUE(CQmDemoInputRecord::KeyPressed(CQmDemoInputRecord::CaptureKeys(Input), KEY_LCTRL));

		Input.m_aCurrent.fill(false);
		EXPECT_TRUE(Input.GlobalKeyIsPressed(KEY_LCTRL));
		EXPECT_TRUE(Input.ModifierIsPressed());
		EXPECT_EQ(CQmDemoInputRecord::CaptureKeys(Input), CQmDemoInputRecord::TKeyBytes{});
		EXPECT_EQ(CQmDemoInputRecord::WheelMask(Input), 2);
		Input.m_aFrame.fill(false);
		EXPECT_EQ(CQmDemoInputRecord::WheelMask(Input), 0);
	}
}
