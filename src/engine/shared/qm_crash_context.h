#ifndef ENGINE_SHARED_QM_CRASH_CONTEXT_H
#define ENGINE_SHARED_QM_CRASH_CONTEXT_H

#include <base/detect.h>

#include <atomic>

namespace QmCrashContext
{
	enum class EPhase : unsigned
	{
		STARTUP,
		MAIN_LOOP,
		UPDATE,
		RENDER,
		DEMO_START,
		DEMO_SNAPSHOT,
		DEMO_MESSAGE,
		DEMO_STOP,
		SHUTDOWN,
	};

#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_CRASHDUMP)
	// 只绑定客户端主线程。后台剪辑任务和服务端录制不能覆盖主线程的现场。
	inline thread_local std::atomic<EPhase> *gs_pPhase = nullptr;
	static_assert(std::atomic<EPhase>::is_always_lock_free);
#endif

	class CPhaseScope
	{
#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_CRASHDUMP)
		std::atomic<EPhase> *m_pPhase = gs_pPhase;
		EPhase m_Previous = EPhase::STARTUP;
#endif

	public:
		explicit CPhaseScope(EPhase Phase) noexcept
		{
#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_CRASHDUMP)
			if(m_pPhase)
			{
				m_Previous = m_pPhase->load(std::memory_order_relaxed);
				m_pPhase->store(Phase, std::memory_order_relaxed);
			}
#else
			(void)Phase;
#endif
		}
		CPhaseScope(const CPhaseScope &) = delete;
		CPhaseScope &operator=(const CPhaseScope &) = delete;
		~CPhaseScope()
		{
#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_CRASHDUMP)
			if(m_pPhase)
				m_pPhase->store(m_Previous, std::memory_order_relaxed);
#endif
		}
	};
}

#endif
