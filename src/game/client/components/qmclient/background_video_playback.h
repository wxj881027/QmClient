#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BACKGROUND_VIDEO_PLAYBACK_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BACKGROUND_VIDEO_PLAYBACK_H

#include <engine/graphics.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <utility>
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

// 独立于播放器生命周期。解码端持有一份引用，每条借用像素的图形命令持有一份。
// 归还只访问本帧的存储，切换主题或关闭菜单时不需要等待图形线程。
class CBackgroundVideoFrame
{
	struct SStorage
	{
		std::vector<uint8_t> m_vPixels;
		std::atomic_uint m_Users{1};

		static void Release(void *pContext) noexcept
		{
			auto *pStorage = static_cast<SStorage *>(pContext);
			if(pStorage->m_Users.fetch_sub(1, std::memory_order_acq_rel) == 1)
				delete pStorage;
		}
	};
	struct SRelease
	{
		void operator()(SStorage *pStorage) const noexcept { SStorage::Release(pStorage); }
	};
	std::unique_ptr<SStorage, SRelease> m_pStorage;

public:
	std::span<const uint8_t> Pixels() const
	{
		if(!m_pStorage)
			return {};
		return m_pStorage->m_vPixels;
	}

	// 只有刚从显示端换回来的槽会重新解码，不会再有新的读者。
	bool Writable() const { return !m_pStorage || m_pStorage->m_Users.load(std::memory_order_acquire) == 1; }

	std::vector<uint8_t> &ForDecode()
	{
		if(!m_pStorage || !Writable())
			m_pStorage.reset(new SStorage);
		return m_pStorage->m_vPixels;
	}

	template<typename TSubmit>
	bool Upload(TSubmit &&Submit)
	{
		if(Pixels().empty())
			return false;
		struct SLoan
		{
			SGraphicsUploadRelease m_Release;
			~SLoan()
			{
				if(m_Release.m_pfnRelease)
					m_Release.m_pfnRelease(m_Release.m_pContext);
			}
		};
		// 提交失败、同步回退或异常都在这里归还；异步接管后凭据已被清空。
		m_pStorage->m_Users.fetch_add(1, std::memory_order_relaxed);
		SLoan Loan{{m_pStorage.get(), SStorage::Release}};
		// 仅同步兼容入口需要可写指针，异步命令只保留 const 像素视图。
		return Submit(std::span<uint8_t>(m_pStorage->m_vPixels), Loan.m_Release);
	}
};

// 一条解码线程、一个主线程。槽满时解码端休眠，上传失败时像素仍归槽所有。
// 始终只预解码下一帧，解码、色彩转换和图形调用都在锁外执行。
class CBackgroundVideoPlayback
{
	std::mutex m_Mutex;
	std::condition_variable m_Wakeup;
	std::atomic<bool> m_Stopped{true};
	// 暂停和显示时间由主线程推进。解码端写好下一帧和间隔后一起发布。
	bool m_Paused = false;
	std::atomic<bool> m_Ready{false};
	double m_FrameInterval = 0.0;
	double m_Delay = 0.0;
	double m_PresentedAt = 0.0;
	double m_PausedAt = 0.0;
	CBackgroundVideoFrame m_Next;
	CBackgroundVideoFrame m_Spare;

public:
	// 上个线程退出后才能重用。在线切换主题时保留菜单暂停状态。
	void Start(double FrameInterval, double Now = 0.0)
	{
		m_FrameInterval = FrameInterval;
		m_PresentedAt = m_PausedAt = Now;
		m_Stopped = false;
		m_Ready.store(false, std::memory_order_relaxed);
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
		m_Ready.store(false, std::memory_order_relaxed);
		m_Next = {};
		m_Spare = {};
	}

	bool WaitForDecode(double &FrameInterval)
	{
		std::unique_lock<std::mutex> Lock(m_Mutex);
		m_Wakeup.wait(Lock, [this] { return Stopped() || (!m_Paused && !m_Ready.load(std::memory_order_relaxed)); });
		if(Stopped())
			return false;
		FrameInterval = m_FrameInterval;
		return true;
	}

	// 线程创建失败时由主线程使用同一个槽进行非阻塞回退。
	bool CanDecode() const
	{
		return !Stopped() && !m_Paused && !m_Ready.load(std::memory_order_acquire);
	}

	template<typename FDecode>
	bool Prepare(FDecode &&Decode)
	{
		{
			const std::lock_guard<std::mutex> Lock(m_Mutex);
			if(Stopped() || m_Ready.load(std::memory_order_relaxed))
				return false;
		}
		double Delay = 0.0;
		// 已交给图形线程的旧画面可能仍在读取。优先轮转备用像素，避免原地覆盖。
		if(!m_Next.Writable() && m_Spare.Writable())
			std::swap(m_Next, m_Spare);
		if(!Decode(m_Next.ForDecode(), Delay))
			return false;
		const std::lock_guard<std::mutex> Lock(m_Mutex);
		if(Stopped())
			return false;
		m_Delay = Delay;
		m_Ready.store(true, std::memory_order_release);
		return true;
	}

	template<typename FUpload>
	bool Present(double Now, CBackgroundVideoFrame &Displayed, FUpload &&Upload)
	{
		// 屏幕可能比视频快几十倍。尚未到显示时刻时只查看发布标记和时间，
		// 不进入解码线程的互斥区。标记清零前解码线程不会再次修改 m_Delay 和 m_Next。
		if(m_Paused || !m_Ready.load(std::memory_order_acquire) || Stopped() || Now < m_PresentedAt + m_Delay)
			return false;
		if(!Upload(m_Next))
			return false;

		std::swap(Displayed, m_Next);
		// 沿用计划时刻消除帧边界的取整误差。长时间不可见后从当前帧续播。
		m_PresentedAt += m_Delay;
		if(Now - m_PresentedAt > std::max(m_Delay, m_FrameInterval))
			m_PresentedAt = Now;
		{
			// 和条件变量的检查持有同一把锁，避免漏掉从满槽到空槽的唤醒。
			const std::lock_guard<std::mutex> Lock(m_Mutex);
			m_Ready.store(false, std::memory_order_relaxed);
		}
		m_Wakeup.notify_one();
		return true;
	}
};

#endif
