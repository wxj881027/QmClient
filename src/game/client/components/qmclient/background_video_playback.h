#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BACKGROUND_VIDEO_PLAYBACK_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BACKGROUND_VIDEO_PLAYBACK_H

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <vector>

// 只在解码端推进。显示时刻取相邻入选帧的时间戳差，缺失或倒退时才按源帧率补齐。
class CBackgroundVideoTimeline
{
	double m_Origin = 0.0;
	double m_SourceTime = -1.0;
	double m_SelectedTime = 0.0;
	double m_Slot = 0.0;
	double m_Delay = 0.0;

public:
	void Restart(double Duration, double SourceInterval)
	{
		// 把尾帧应停留的时间算到下轮首帧，循环时不抢先覆盖尾帧。
		m_Delay = Duration > m_SelectedTime ? Duration - m_SelectedTime : m_SourceTime - m_SelectedTime + SourceInterval;
		m_SourceTime = -1.0;
	}

	bool Select(double Timestamp, double SourceInterval, double DisplayInterval)
	{
		if(m_SourceTime < 0.0)
		{
			m_Origin = Timestamp >= 0.0 ? Timestamp : 0.0;
			m_SourceTime = m_SelectedTime = m_Slot = 0.0;
			return true;
		}

		const double Time = Timestamp - m_Origin;
		m_SourceTime = Time > m_SourceTime ? Time : m_SourceTime + SourceInterval;
		// 只有玩家设置的上限低于源帧率才抽取帧。按累计时刻选取，避免非整数倍帧率逐帧漂移。
		if(DisplayInterval > SourceInterval && m_SourceTime + 0.000001 < m_Slot + DisplayInterval)
			return false;
		m_Slot = DisplayInterval > SourceInterval ? m_Slot + DisplayInterval : m_SourceTime;
		if(m_SourceTime - m_Slot >= DisplayInterval)
			m_Slot = m_SourceTime;
		m_Delay = m_SourceTime - m_SelectedTime;
		m_SelectedTime = m_SourceTime;
		return true;
	}

	double Delay() const { return m_Delay; }
};

// 一条解码线程、一个主线程。槽满时解码端休眠，上传失败时像素仍归槽所有。
// 除已显示帧外只保留下一帧，解码、色彩转换和图形调用都在锁外执行。
class CBackgroundVideoPlayback
{
	std::mutex m_Mutex;
	std::condition_variable m_Wakeup;
	std::atomic<bool> m_Stopped{true};
	bool m_Paused = false;
	bool m_Ready = false;
	double m_FrameInterval = 0.0;
	double m_Delay = 0.0;
	double m_PresentedAt = 0.0;
	double m_PausedAt = 0.0;
	std::vector<uint8_t> m_vNext;

public:
	// 上个线程退出后才能重用。在线切换主题时保留菜单暂停状态。
	void Start(double FrameInterval, double Now = 0.0)
	{
		m_FrameInterval = FrameInterval;
		m_PresentedAt = m_PausedAt = Now;
		m_Stopped = false;
		m_Ready = false;
	}

	void SetPaused(bool Paused, double Now = 0.0)
	{
		{
			const std::lock_guard<std::mutex> Lock(m_Mutex);
			if(m_Paused == Paused)
				return;
			m_Paused = Paused;
			if(Paused)
				m_PausedAt = Now;
			else
				m_PresentedAt += Now - m_PausedAt;
		}
		if(!Paused)
			m_Wakeup.notify_one();
	}

	void SetFrameInterval(double FrameInterval)
	{
		// 只有主线程会改写间隔。配置不变时避免在每次绘制额外加锁。
		if(m_FrameInterval == FrameInterval)
			return;
		const std::lock_guard<std::mutex> Lock(m_Mutex);
		m_FrameInterval = FrameInterval;
	}

	void Stop()
	{
		{
			const std::lock_guard<std::mutex> Lock(m_Mutex);
			m_Stopped = true;
		}
		m_Wakeup.notify_one();
	}

	bool Stopped() const { return m_Stopped.load(std::memory_order_relaxed); }

	void ReleaseAfterJoin()
	{
		m_Ready = false;
		std::vector<uint8_t>().swap(m_vNext);
	}

	bool WaitForDecode(double &FrameInterval)
	{
		std::unique_lock<std::mutex> Lock(m_Mutex);
		m_Wakeup.wait(Lock, [this] { return Stopped() || (!m_Paused && !m_Ready); });
		if(Stopped())
			return false;
		FrameInterval = m_FrameInterval;
		return true;
	}

	// 线程创建失败时由主线程使用同一个槽进行非阻塞回退。
	bool CanDecode()
	{
		const std::lock_guard<std::mutex> Lock(m_Mutex);
		return !Stopped() && !m_Paused && !m_Ready;
	}

	template<typename FDecode>
	bool Prepare(FDecode &&Decode)
	{
		{
			const std::lock_guard<std::mutex> Lock(m_Mutex);
			if(Stopped() || m_Ready)
				return false;
		}
		double Delay = 0.0;
		if(!Decode(m_vNext, Delay))
			return false;
		const std::lock_guard<std::mutex> Lock(m_Mutex);
		if(Stopped())
			return false;
		m_Delay = Delay;
		m_Ready = true;
		return true;
	}

	template<typename FUpload>
	bool Present(double Now, std::vector<uint8_t> &vDisplayed, FUpload &&Upload)
	{
		std::unique_lock<std::mutex> Lock(m_Mutex);
		if(Stopped() || m_Paused || !m_Ready || Now < m_PresentedAt + m_Delay)
			return false;

		// 槽仍标记为已满，解码线程不能覆盖它。只有主线程能消费或切换主题。
		Lock.unlock();
		if(!Upload(m_vNext))
			return false;
		Lock.lock();
		vDisplayed.swap(m_vNext);
		m_Ready = false;
		// 沿用计划时刻消除帧边界的取整误差。长时间不可见后从当前帧续播。
		m_PresentedAt += m_Delay;
		if(Now - m_PresentedAt > std::max(m_Delay, m_FrameInterval))
			m_PresentedAt = Now;
		Lock.unlock();
		m_Wakeup.notify_one();
		return true;
	}
};

#endif
