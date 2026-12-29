#ifndef ENGINE_CLIENT_INPUT_MOUSE_MOTION_H
#define ENGINE_CLIENT_INPUT_MOUSE_MOTION_H

#include <engine/input.h>

#include <SDL3/SDL_events.h>

#include <span>

// 移动事件只累计两个浮点数。只有实际按下或松开时才保留一个位置，鼠标回报率不影响队列的额外空间。
class CSdlActionMotion
{
	vec2 m_Total = vec2(0, 0);
	bool m_Active = false;
	bool m_HasSample = false;
	SDL_WindowID m_MotionWindow = 0;

public:
	void Begin(bool Enabled)
	{
		m_Total = vec2(0, 0);
		m_Active = Enabled;
		m_HasSample = false;
		m_MotionWindow = 0;
	}

	void Motion(float X, float Y)
	{
		if(m_Active)
			m_Total += vec2(X, Y);
	}

	// 连续移动期间不反复穿透图形后端查询 SDL 窗口。遇到任何其他事件就重新定位，
	// 不跨越可能改变窗口或输入模式的回调，逐包加法和按键时刻的顺序保持不变。
	template<typename TWindow>
	void Motion(const SDL_MouseMotionEvent &Event, TWindow &&Window)
	{
		if(!m_Active)
			return;
		if(!m_MotionWindow)
			m_MotionWindow = Window();
		if(Event.windowID == m_MotionWindow)
			Motion(Event.xrel, Event.yrel);
	}

	void EndMotionRun() { m_MotionWindow = 0; }

	void Attach(IInput::CEvent &Event)
	{
		if(m_Active && (Event.m_Flags & (IInput::FLAG_PRESS | IInput::FLAG_RELEASE)) && !(Event.m_Flags & IInput::FLAG_REPEAT))
		{
			Event.m_MouseAtEvent = m_Total;
			Event.m_HasMouseSample = true;
			m_HasSample = true;
		}
	}

	void Cancel(std::span<IInput::CEvent> Events)
	{
		if(m_HasSample)
			for(auto &Event : Events)
				Event.m_HasMouseSample = false;
		Begin(false);
	}

	void Confirm(vec2 Relative, std::span<IInput::CEvent> Events)
	{
		// 切换焦点、系统过滤移动事件或输入设备不同步时，回退到原有的整帧瞄准。
		if(m_Active && Relative != m_Total)
			Cancel(Events);
	}
};

// 使用整帧位移时可以跳过 SDL 移动事件。逐次瞄准时保留它们和按键的相对顺序。
// 只恢复自己关闭的事件类型，切回绝对模式或失焦时交还原状态。
class CSdlMouseMotionQueue
{
	bool m_Restore = false;

public:
	CSdlMouseMotionQueue() = default;
	CSdlMouseMotionQueue(const CSdlMouseMotionQueue &) = delete;
	CSdlMouseMotionQueue &operator=(const CSdlMouseMotionQueue &) = delete;
	~CSdlMouseMotionQueue() { Restore(); }

	void UseRelativeState()
	{
		if(!m_Restore && SDL_EventEnabled(SDL_EVENT_MOUSE_MOTION))
		{
			SDL_SetEventEnabled(SDL_EVENT_MOUSE_MOTION, false);
			m_Restore = true;
		}
	}

	void Restore()
	{
		if(m_Restore)
		{
			SDL_SetEventEnabled(SDL_EVENT_MOUSE_MOTION, true);
			m_Restore = false;
		}
	}
};

#endif
