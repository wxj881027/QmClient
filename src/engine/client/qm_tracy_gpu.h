#ifndef ENGINE_CLIENT_QM_TRACY_GPU_H
#define ENGINE_CLIENT_QM_TRACY_GPU_H

// Vulkan GPU 区 shim：本头只在 Vulkan 后端 TU 内包含（通用头不引入 Vulkan 类型）。
// 未启用构建时全部宏为空转；启用时 CGpuZoneScope 转发 Tracy 的 VkCtxScope，
// 上下文为空或运行时 qm_tracy 关闭时为空转（连查询都不写）。

#if defined(QMCLIENT_TRACY_ENABLED) && defined(CONF_BACKEND_VULKAN)
#ifndef TRACY_VK_USE_SYMBOL_TABLE
#define TRACY_VK_USE_SYMBOL_TABLE 1
#endif
#include "qm_tracy.h"

#include <vulkan/vulkan_core.h>

#include <tracy/TracyVulkan.hpp>

namespace qm_tracy
{
	struct CGpuZoneScope
	{
		tracy::VkCtxScope *m_pScope = nullptr;
		CGpuZoneScope(tracy::VkCtx *pCtx, VkCommandBuffer Cmd, const tracy::SourceLocationData *pLoc)
		{
			if(pCtx != nullptr && Enabled())
				m_pScope = new tracy::VkCtxScope(pCtx, pLoc, Cmd, true);
		}
		~CGpuZoneScope()
		{
			delete m_pScope;
		}
		CGpuZoneScope(const CGpuZoneScope &) = delete;
		CGpuZoneScope &operator=(const CGpuZoneScope &) = delete;
	};
} // namespace qm_tracy

#define QM_TRACY_GPU_ZONE(VAR, CTX, CMD, NAME) \
	static constexpr ::tracy::SourceLocationData _qm_gsl_##__LINE__{NAME, "", __FILE__, __LINE__, 0}; \
	::qm_tracy::CGpuZoneScope VAR { CTX, CMD, &_qm_gsl_##__LINE__ }
#else
#define QM_TRACY_GPU_ZONE(VAR, CTX, CMD, NAME) ((void)0)
#endif

#endif // ENGINE_CLIENT_QM_TRACY_GPU_H
