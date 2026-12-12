#include "qm_tracy.h"

#include <engine/shared/config.h>

#if defined(QMCLIENT_TRACY_ENABLED)
#include <tracy/Tracy.hpp>
#endif

namespace qm_tracy
{
	bool Enabled()
	{
#if defined(QMCLIENT_TRACY_ENABLED)
		return g_Config.m_QmTracy != 0;
#else
		return false;
#endif
	}

	void MarkFrame()
	{
#if defined(QMCLIENT_TRACY_ENABLED)
		if(Enabled())
			tracy::Profiler::SendFrameMark(nullptr);
#endif
	}
} // namespace qm_tracy
