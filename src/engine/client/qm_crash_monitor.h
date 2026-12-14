#ifndef ENGINE_CLIENT_QM_CRASH_MONITOR_H
#define ENGINE_CLIENT_QM_CRASH_MONITOR_H

#include <base/detect.h>

#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_CRASHDUMP)
#include <atomic>
#include <memory>

namespace QmCrashMonitor
{
	struct SState;

	class CMonitor
	{
		std::shared_ptr<SState> m_pState;

	public:
		CMonitor() = default;
		CMonitor(const CMonitor &) = delete;
		CMonitor &operator=(const CMonitor &) = delete;
		~CMonitor();

		// 只在主线程操作。返回等待进程的 PID，失败返回 0，原有崩溃处理仍可使用。
		unsigned Start(const char *pLogPath) noexcept;
		void RecordHeartbeat(int State, int Tick, unsigned Recorders) noexcept;
		void SetBackend(const char *pBackend) noexcept;
		void SuppressDialog() noexcept;
		// 退出看门狗是分离线程，回调必须独立持有共享页直到退出。
		std::shared_ptr<std::atomic<unsigned>> WatchdogTimeout() const noexcept;
	};

	int Run(const char *pProcessHandle, const char *pMappingHandle) noexcept;
}
#endif

#endif
