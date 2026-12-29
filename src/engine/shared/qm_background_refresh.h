// 请抬头享受阳光｜日子很好 我很我---------致咩子
#ifndef ENGINE_SHARED_QM_BACKGROUND_REFRESH_H
#define ENGINE_SHARED_QM_BACKGROUND_REFRESH_H

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <ratio>

// 后台（窗口失焦）主循环节拍。跟随显示器与自定义值分开存：
// 自定义模式沿用 DDNet 的 cl_refresh_rate_inactive（0 = 不限）；
// 跟随显示器每帧读 gfx_screen_refresh_rate，切换显示器或刷新率后无需改配置。
enum class EQmBackgroundRefreshMode
{
	FOLLOW_DISPLAY = 0,
	CUSTOM = 1,
	UNLIMITED = 2,
};

inline constexpr int QM_BACKGROUND_REFRESH_MIN_RATE = 10;
inline constexpr int QM_BACKGROUND_REFRESH_MAX_RATE = 1000;
// 显示器刷新率缺失（0）或超出合理范围时，退回 DDNet 原先的 120 Hz 后台默认值。
inline constexpr int QM_BACKGROUND_REFRESH_FALLBACK_RATE = 120;

inline EQmBackgroundRefreshMode QmBackgroundRefreshModeFromConfig(int Value)
{
	if(Value == static_cast<int>(EQmBackgroundRefreshMode::CUSTOM))
		return EQmBackgroundRefreshMode::CUSTOM;
	if(Value == static_cast<int>(EQmBackgroundRefreshMode::UNLIMITED))
		return EQmBackgroundRefreshMode::UNLIMITED;
	return EQmBackgroundRefreshMode::FOLLOW_DISPLAY;
}

// 返回后台节拍（Hz），0 表示不限。
// 后台只允许降低节拍：前台 cl_refresh_rate 更小时沿用前台值，避免失焦后反而跑得更快。
inline int QmResolveBackgroundRefreshRate(EQmBackgroundRefreshMode Mode, int CustomRate, int DisplayRate, int ActiveRate)
{
	int Rate;
	switch(Mode)
	{
	case EQmBackgroundRefreshMode::UNLIMITED:
		Rate = 0;
		break;
	case EQmBackgroundRefreshMode::CUSTOM:
		Rate = std::clamp(CustomRate, 0, 10000);
		break;
	case EQmBackgroundRefreshMode::FOLLOW_DISPLAY:
	default:
		Rate = DisplayRate >= QM_BACKGROUND_REFRESH_MIN_RATE && DisplayRate <= QM_BACKGROUND_REFRESH_MAX_RATE ? DisplayRate : QM_BACKGROUND_REFRESH_FALLBACK_RATE;
		break;
	}
	if(Rate > 0 && ActiveRate > 0)
		Rate = std::min(Rate, ActiveRate);
	return Rate;
}

// Windows 主循环每次只等待一次。计时器到期或等待超时都返回主循环，只有调用失败才回退。
template<typename FTryWait, typename FSleep>
void QmWaitForWindowsIdle(std::chrono::nanoseconds Delay, FTryWait TryWait, FSleep SleepFor)
{
	if(Delay <= std::chrono::nanoseconds::zero())
		return;

	// 最低非零刷新率为 1 Hz。先限制异常的远期截止时间，再转换到 Windows 的相对时间单位。
	using TTimerTick = std::chrono::duration<int64_t, std::ratio<1, 10000000>>;
	constexpr std::chrono::nanoseconds MaxDelay = std::chrono::seconds(1);
	Delay = std::min(Delay, MaxDelay);
	const int64_t DueTime = -std::chrono::ceil<TTimerTick>(Delay).count();
	const auto TimeoutMs = static_cast<uint32_t>(std::chrono::ceil<std::chrono::milliseconds>(Delay).count());
	if(!TryWait(DueTime, TimeoutMs))
		SleepFor(TimeoutMs);
}

// 窗口通知提前唤醒后若仍在后台，短帧直接等到截止点，长帧只暂时屏蔽重复通知。
// 无消息时始终等待原截止点，避免为监听焦点切换而周期性唤醒主循环。
class CQmWindowsIdle
{
	using TTime = std::chrono::nanoseconds;
	TTime m_Interrupted = TTime::min();

public:
	enum class EWake
	{
		ELAPSED,
		WINDOW,
		FAILED,
	};

	template<typename TWait, typename TSleep>
	void Wait(TTime Delay, TTime Deadline, bool Inactive, TWait TryWait, TSleep SleepFor)
	{
		if(!Inactive)
			m_Interrupted = TTime::min();
		const bool SuppressWindow = Inactive && Deadline == m_Interrupted;
		constexpr TTime MaxSuppression = std::chrono::milliseconds(32);
		if(SuppressWindow && Delay > MaxSuppression)
		{
			// 一次无关消息不能让后续激活或退出等完整个 1 Hz 后台帧。
			Delay = MaxSuppression;
			m_Interrupted = TTime::min();
		}
		QmWaitForWindowsIdle(Delay, [&](int64_t DueTime, uint32_t TimeoutMs) {
			const auto Result = TryWait(DueTime, TimeoutMs, Inactive && !SuppressWindow);
			if(Result == EWake::WINDOW)
				m_Interrupted = Deadline;
			return Result != EWake::FAILED; }, SleepFor);
	}
};

#endif // ENGINE_SHARED_QM_BACKGROUND_REFRESH_H
