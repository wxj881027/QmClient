// 请抬头享受阳光｜日子很好 我很我---------致咩子
#ifndef ENGINE_SHARED_QM_JOIN_WATCHDOG_H
#define ENGINE_SHARED_QM_JOIN_WATCHDOG_H

#include <algorithm>
#include <cstdint>

enum class EQmJoinWatchdogAction
{
	NONE,
	RETRY,
	ABORT,
};

// 进服看门狗只盯 STATE_LOADING + INITIAL：UDP 握手已完成，但客户端还没收到
// 服务端 NETMSG_MAP_CHANGE。地图真正开始加载后不在这里计时，避免误伤大地图。
class CQmJoinWatchdog
{
public:
	void Reset()
	{
		m_Retries = 0;
		m_WaitingSince = 0;
		m_HasWaitingSince = false;
	}

	void OnOnline() { Reset(); }

	EQmJoinWatchdogAction Update(bool LoadingInitial, int64_t Now, int64_t Frequency, bool Enabled, int TimeoutMs, int MaxRetries)
	{
		if(!Enabled || !LoadingInitial)
		{
			m_WaitingSince = 0;
			m_HasWaitingSince = false;
			return EQmJoinWatchdogAction::NONE;
		}

		if(!m_HasWaitingSince)
		{
			m_WaitingSince = Now;
			m_HasWaitingSince = true;
			return EQmJoinWatchdogAction::NONE;
		}

		const int64_t SafeFrequency = std::max<int64_t>(Frequency, 1);
		const int64_t TimeoutTicks = std::max<int64_t>(TimeoutMs, 0) * SafeFrequency / 1000;
		if(Now - m_WaitingSince < TimeoutTicks)
			return EQmJoinWatchdogAction::NONE;

		if(m_Retries >= std::max(MaxRetries, 0))
			return EQmJoinWatchdogAction::ABORT;

		++m_Retries;
		m_WaitingSince = Now;
		return EQmJoinWatchdogAction::RETRY;
	}

	int Retries() const { return m_Retries; }

private:
	int m_Retries = 0;
	int64_t m_WaitingSince = 0;
	bool m_HasWaitingSince = false;
};

#endif // ENGINE_SHARED_QM_JOIN_WATCHDOG_H
