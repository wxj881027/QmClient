#ifndef ENGINE_CLIENT_INPUT_MOUSE_MOTION_H
#define ENGINE_CLIENT_INPUT_MOUSE_MOTION_H

#include <SDL3/SDL_events.h>

// 相对模式下只读取 SDL 累计位移，主客户端不消费逐条移动事件。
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
