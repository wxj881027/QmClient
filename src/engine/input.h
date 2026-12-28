/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef ENGINE_INPUT_H
#define ENGINE_INPUT_H

#include "kernel.h"

#include <base/types.h>
#include <base/vmath.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

class IInput : public IInterface
{
	MACRO_INTERFACE("input")
public:
	class CEvent
	{
	public:
		int m_Flags;
		int m_Key;
		uint32_t m_InputCount;
		char m_aText[32]; // 长文本由平台层按完整 UTF-8 字符拆成多个事件。
		// 动作发生前的帧内相对位移。只用于还原按下时的瞄准，不再施加到实际鼠标。
		vec2 m_MouseBeforePress = vec2(0.0f, 0.0f);
		bool m_HasMouseSample = false;
	};

	enum
	{
		FLAG_PRESS = 1 << 0,
		FLAG_RELEASE = 1 << 1,
		FLAG_TEXT = 1 << 2,
		/**
		 * Combined with @link FLAG_PRESS @endlink for key press events that
		 * are being repeated when a key is held down.
		 */
		FLAG_REPEAT = 1 << 3,
	};
	enum ECursorType
	{
		CURSOR_NONE,
		CURSOR_MOUSE,
		CURSOR_JOYSTICK,
	};

	// events
	virtual void ConsumeEvents(std::function<void(const CEvent &Event)> Consumer) const = 0;
	/**
	 * Clears the events and @link KeyPress @endlink state for this frame. Must be called at the end of each frame.
	 */
	virtual void Clear() = 0;

	/**
	 * @return Rolling average of the time in seconds between
	 * calls of the Update function.
	 */
	virtual float GetUpdateTime() const = 0;

	// keys
	virtual bool ModifierIsPressed() const = 0;
	virtual bool ShiftIsPressed() const = 0;
	virtual bool AltIsPressed() const = 0;
	/**
	 * Returns whether the given key is currently pressed down. This directly represents the state of pressed keys
	 * based on all handled input events.
	 *
	 * This function should be used to trigger behavior continuously while a specific key is held down, e.g. for
	 * showing a list of all keys that are currently being pressed.
	 *
	 * @param Key The key code (see `keys.h`).
	 *
	 * @return `true` if key is currently pressed down, `false` otherwise.
	 */
	virtual bool KeyIsPressed(int Key) const = 0;
	// 与 KeyIsPressed、KeyPress 同一份窗口输入。只在当前主线程读取期间借用，不跨 Update/Clear。
	// 不提供连续存储的后端返回空视图，调用方沿用逐键查询。
	struct SKeyStateView
	{
		std::span<const bool> m_Current;
		std::span<const bool> m_Frame;
	};
	virtual SKeyStateView KeyStates() const { return {}; }
	// 不受窗口焦点影响的显示查询。未提供平台级状态时退化到窗口输入。
	virtual bool GlobalKeyIsPressed(int Key) const { return KeyIsPressed(Key); }
	/**
	 * Returns whether the given key was pressed down during input updates for current frame. This state is
	 * cleared at the end of each frame by calling the @link Clear @endlink function.
	 *
	 * This function should be used to trigger behavior only once per key press event per frame, e.g. for menu
	 * hotkeys that should activate behavior once per key press.
	 *
	 * @param Key The key code (see `keys.h`).
	 *
	 * @return `true` if key was pressed down during input updates for the current frame, `false` otherwise.
	 */
	virtual bool KeyPress(int Key) const = 0;
	virtual const char *KeyName(int Key) const = 0;
	virtual int FindKeyByName(const char *pKeyName) const = 0;

	// joystick
	class IJoystick
	{
	public:
		virtual ~IJoystick() = default;
		virtual int GetIndex() const = 0;
		virtual const char *GetName() const = 0;
		virtual int GetNumAxes() const = 0;
		virtual int GetNumButtons() const = 0;
		virtual int GetNumBalls() const = 0;
		virtual int GetNumHats() const = 0;
		virtual float GetAxisValue(int Axis) = 0;
		virtual void GetHatValue(int Hat, int (&aHatKeys)[2]) = 0;
		virtual bool Relative(float *pX, float *pY) = 0;
		virtual bool Absolute(float *pX, float *pY) = 0;
	};
	virtual size_t NumJoysticks() const = 0;
	virtual IJoystick *GetJoystick(size_t Index) = 0;
	virtual IJoystick *GetActiveJoystick() = 0;
	virtual void SetActiveJoystick(size_t Index) = 0;
	virtual bool GamepadButtonIsPressed(int Button) const { return false; }
	virtual float GamepadAxisValue(int Axis) const { return 0.0f; }
	virtual int GamepadPlayerIndex() const { return 0; }

	// mouse
	virtual vec2 NativeMousePos() const = 0;
	virtual bool NativeMousePressed(int Index) const = 0;
	virtual vec2 GlobalMousePos() const { return NativeMousePos(); }
	virtual bool GlobalMousePressed(int Index) const { return NativeMousePressed(Index); }
	virtual vec2 GlobalMouseDelta() const { return vec2(0.0f, 0.0f); }
	virtual bool HasGlobalInput() const { return false; }
	virtual void MouseModeRelative() = 0;
	virtual void MouseModeAbsolute() = 0;
	virtual bool MouseRelative(float *pX, float *pY) = 0;

	// touch
	/**
	 * Represents a unique finger for a current touch event. If there are multiple touch input devices, they
	 * are handled transparently like different fingers. The concrete values of the member variables of this
	 * class are arbitrary based on the touch device driver and should only be used to uniquely identify touch
	 * fingers. Note that once a finger has been released, the same finger value may also be reused again.
	 */
	class CTouchFinger
	{
		friend class CInput;

		uint64_t m_DeviceId;
		uint64_t m_FingerId;

	public:
		bool operator==(const CTouchFinger &Other) const { return m_DeviceId == Other.m_DeviceId && m_FingerId == Other.m_FingerId; }
		bool operator!=(const CTouchFinger &Other) const { return !(*this == Other); }
	};
	/**
	 * Represents the state of a particular touch finger currently being pressed down on a touch device.
	 */
	class CTouchFingerState
	{
	public:
		/**
		 * The unique finger which this state is associated with.
		 */
		CTouchFinger m_Finger;
		/**
		 * The current position of the finger. The x- and y-components of the position are normalized to the
		 * range `0.0f`-`1.0f` representing the absolute position of the finger on the current touch device.
		 */
		vec2 m_Position;
		/**
		 * The current delta of the finger. The x- and y-components of the delta are normalized to the
		 * range `-1.0f`-`1.0f` representing the absolute delta of the finger on the current touch device.
		 *
		 * @remark This is reset to zero at the end of each frame.
		 */
		vec2 m_Delta;
		/**
		 * The time when this finger was first pressed down.
		 */
		std::chrono::nanoseconds m_PressTime;
	};
	/**
	 * Returns a vector of the states of all touch fingers currently being pressed down on touch devices.
	 * Note that this only contains fingers which are pressed down, i.e. released fingers are never stored.
	 * The order of the fingers in this vector is based on the order in which the fingers where pressed.
	 *
	 * @return vector of all touch finger states
	 */
	virtual const std::vector<CTouchFingerState> &TouchFingerStates() const = 0;
	/**
	 * Must be called after the touch finger states have been used during the client update to ensure that
	 * touch deltas are only accumulated until the next update. If the touch states are only used during
	 * rendering, i.e. for user interfaces, then this is called automatically by calling @link Clear @endlink.
	 */
	virtual void ClearTouchDeltas() = 0;

	// clipboard
	virtual std::string GetClipboardText() = 0;
	virtual void SetClipboardText(const char *pText) = 0;

	// text editing
	// 输入法显示模式在初始化时确定，配置修改随客户端重启生效。
	virtual bool UsesNativeImeUi() const { return false; }
	virtual void StartTextInput() = 0;
	virtual void StopTextInput() = 0;
	virtual void EnsureScreenKeyboardShown() = 0;
	virtual const char *GetComposition() const = 0;
	virtual bool HasComposition() const = 0;
	virtual int GetCompositionCursor() const = 0;
	virtual int GetCompositionLength() const = 0;
	virtual const char *GetCandidate(int Index) const = 0;
	virtual int GetCandidateCount() const = 0;
	virtual int GetCandidateSelectedIndex() const = 0;
	virtual int GetCandidatePageStart() const = 0;
	virtual int GetCandidatePageSize() const = 0;
	virtual int GetCandidateTotalCount() const = 0;
	virtual int GetCandidatePageIndex() const { return GetCandidatePageSize() > 0 ? GetCandidatePageStart() / GetCandidatePageSize() : 0; }
	virtual int GetCandidatePageCount() const
	{
		const int PageSize = GetCandidatePageSize();
		const int Total = GetCandidateTotalCount();
		return PageSize > 0 && Total > 0 ? 1 + (Total - 1) / PageSize : 0;
	}
	virtual void SetCompositionWindowPosition(float X, float Y, float H) = 0;

	virtual bool GetDropFile(char *aBuf, int Len) = 0;

	ECursorType CursorRelative(float *pX, float *pY)
	{
		if(MouseRelative(pX, pY))
			return CURSOR_MOUSE;
		IJoystick *pJoystick = GetActiveJoystick();
		if(pJoystick && pJoystick->Relative(pX, pY))
			return CURSOR_JOYSTICK;
		return CURSOR_NONE;
	}
};

class IEngineInput : public IInput
{
	MACRO_INTERFACE("engineinput")
public:
	virtual void Init() = 0;
	void Shutdown() override = 0;
	virtual int Update() = 0;
};

extern IEngineInput *CreateEngineInput();

#endif
