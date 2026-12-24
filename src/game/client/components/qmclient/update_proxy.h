#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_UPDATE_PROXY_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_UPDATE_PROXY_H

#include <engine/shared/jobs.h>

#include <atomic>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace qm_update
{
	std::string SelectSystemProxy(std::string_view ProxyList);
	bool ProxyBypassed(std::string_view Host, std::string_view BypassList);
	bool HasEnvironmentProxy();

	// 只读取设置与解析 PAC，不持有客户端/HTTP 指针；调用方放弃作业后不接收迟到结果。
	class CSystemProxyJob : public IJob
	{
		std::string m_Url;
		std::string m_Proxy;
		bool m_HasDecision = false;
		std::atomic<bool> m_HasFallback{false};
		std::atomic<bool> m_HasAutoConfig{false};
		mutable std::mutex m_FallbackMutex;
		std::string m_FallbackProxy;
		void Run() override;

	public:
		explicit CSystemProxyJob(std::string Url) : m_Url(std::move(Url)) {}
		const std::string &Proxy() const { return m_Proxy; }
		bool HasDecision() const { return m_HasDecision; }
		// 手动代理先作为超时回退发布；自动检测/PAC 完成后再覆盖最终结果。
		bool HasFallback() const { return m_HasFallback.load(std::memory_order_acquire); }
		bool HasAutoConfig() const { return m_HasAutoConfig.load(std::memory_order_acquire); }
		std::string FallbackProxy() const
		{
			std::lock_guard<std::mutex> Lock(m_FallbackMutex);
			return m_FallbackProxy;
		}
	};
}
#endif
