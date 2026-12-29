#include "update_proxy.h"

#include <base/detect.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <memory>

#if defined(CONF_FAMILY_WINDOWS)
#include <base/windows.h>

#include <windows.h>

#include <winhttp.h>
#endif

namespace qm_update
{
	namespace
	{
		std::string Lower(std::string_view Value)
		{
			std::string Result(Value);
			for(auto &Character : Result)
				Character = static_cast<char>(std::tolower(static_cast<unsigned char>(Character)));
			return Result;
		}
		std::string_view Trim(std::string_view Value)
		{
			const auto Start = Value.find_first_not_of(" \t");
			if(Start == std::string_view::npos)
				return {};
			return Value.substr(Start, Value.find_last_not_of(" \t") - Start + 1);
		}
		bool Glob(std::string_view Host, std::string_view Pattern)
		{
			size_t HostIndex = 0, PatternIndex = 0, Star = std::string_view::npos, Retry = 0;
			while(HostIndex < Host.size())
			{
				if(PatternIndex < Pattern.size() && (Pattern[PatternIndex] == '?' || Pattern[PatternIndex] == Host[HostIndex]))
				{
					++HostIndex;
					++PatternIndex;
				}
				else if(PatternIndex < Pattern.size() && Pattern[PatternIndex] == '*')
				{
					Star = PatternIndex++;
					Retry = HostIndex;
				}
				else if(Star != std::string_view::npos)
				{
					PatternIndex = Star + 1;
					HostIndex = ++Retry;
				}
				else
					return false;
			}
			while(PatternIndex < Pattern.size() && Pattern[PatternIndex] == '*')
				++PatternIndex;
			return PatternIndex == Pattern.size();
		}
	}

	std::string SelectSystemProxy(std::string_view ProxyList)
	{
		std::string Generic, Https, Socks;
		while(!ProxyList.empty())
		{
			const auto End = ProxyList.find(';');
			const auto Entry = Trim(ProxyList.substr(0, End));
			const auto Equals = Entry.find('=');
			if(Equals == std::string_view::npos)
				Generic = std::string(Entry);
			else
			{
				const auto Scheme = Lower(Trim(Entry.substr(0, Equals)));
				if(Scheme == "https")
					Https = std::string(Trim(Entry.substr(Equals + 1)));
				if(Scheme == "socks")
					Socks = std::string(Trim(Entry.substr(Equals + 1)));
			}
			if(End == std::string_view::npos)
				break;
			ProxyList.remove_prefix(End + 1);
		}
		std::string Result = !Https.empty() ? Https : !Generic.empty() ? Generic :
										 Socks;
		if(Result.empty() || Result.find_first_of("@\r\n\t #?") != std::string::npos)
			return {};
		if(Result.find("://") == std::string::npos)
			Result = (Https.empty() && Generic.empty() ? "socks5h://" : "http://") + Result;
		if(Result.compare(0, 7, "http://") != 0 && Result.compare(0, 8, "https://") != 0 && Result.compare(0, 10, "socks5h://") != 0 && Result.compare(0, 9, "socks5://") != 0)
			return {};
		return Result.size() < 256 ? Result : std::string();
	}

	bool ProxyBypassed(std::string_view Host, std::string_view BypassList)
	{
		const auto NormalHost = Lower(Host);
		while(!BypassList.empty())
		{
			const auto End = BypassList.find(';');
			const auto Pattern = Lower(Trim(BypassList.substr(0, End)));
			if((Pattern == "<local>" && NormalHost.find('.') == std::string::npos) || (!Pattern.empty() && Glob(NormalHost, Pattern)))
				return true;
			if(End == std::string_view::npos)
				break;
			BypassList.remove_prefix(End + 1);
		}
		return false;
	}

	bool HasEnvironmentProxy()
	{
		for(const char *pName : {"https_proxy", "HTTPS_PROXY", "all_proxy", "ALL_PROXY"})
		{
			const char *pValue = std::getenv(pName);
			if(pValue && *pValue)
				return true;
		}
		return false;
	}

	void CSystemProxyJob::Run()
	try
	{
#if defined(CONF_FAMILY_WINDOWS)
		WINHTTP_CURRENT_USER_IE_PROXY_CONFIG Config{};
		const bool LoadedConfig = WinHttpGetIEProxyConfigForCurrentUser(&Config) != FALSE;
		auto Free = [](wchar_t *pValue) noexcept { if(pValue) GlobalFree(pValue); };
		// SDK 缓冲取得后立即接管，后续转码和字符串分配抛异常也会释放。
		const std::unique_ptr<wchar_t, decltype(Free)> ConfigProxy(Config.lpszProxy, Free);
		const std::unique_ptr<wchar_t, decltype(Free)> ConfigBypass(Config.lpszProxyBypass, Free);
		const std::unique_ptr<wchar_t, decltype(Free)> AutoConfigUrl(Config.lpszAutoConfigUrl, Free);
		if(!LoadedConfig)
			return;
		const auto Read = [](const wchar_t *pText) { return pText ? windows_wide_to_utf8(pText).value_or("") : std::string(); };
		const auto HostStart = m_Url.find("://") + 3;
		const auto Host = m_Url.substr(HostStart, m_Url.find('/', HostStart) - HostStart);
		m_Proxy = ProxyBypassed(Host, Read(ConfigBypass.get())) ? "" : SelectSystemProxy(Read(ConfigProxy.get()));
		m_HasDecision = ConfigProxy != nullptr;
		m_HasAutoConfig.store(AutoConfigUrl != nullptr, std::memory_order_release);
		if(ConfigProxy != nullptr)
		{
			{
				std::lock_guard<std::mutex> Lock(m_FallbackMutex);
				m_FallbackProxy = m_Proxy;
			}
			m_HasFallback.store(true, std::memory_order_release);
		}
		// 自动配置/自动检测仍优先于手动代理；解析过慢时由主线程回退到已发布的手动代理。
		if(AutoConfigUrl || Config.fAutoDetect)
		{
			const std::unique_ptr<void, decltype(&WinHttpCloseHandle)> Session(WinHttpOpen(L"QmClient update", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0), WinHttpCloseHandle);
			if(Session)
			{
				WinHttpSetTimeouts(Session.get(), 3000, 3000, 3000, 3000);
				WINHTTP_AUTOPROXY_OPTIONS Options{};
				Options.fAutoLogonIfChallenged = FALSE;
				if(AutoConfigUrl)
				{
					Options.dwFlags |= WINHTTP_AUTOPROXY_CONFIG_URL;
					Options.lpszAutoConfigUrl = AutoConfigUrl.get();
				}
				if(Config.fAutoDetect)
				{
					Options.dwFlags |= WINHTTP_AUTOPROXY_AUTO_DETECT;
					Options.dwAutoDetectFlags = WINHTTP_AUTO_DETECT_TYPE_DNS_A;
				}
				WINHTTP_PROXY_INFO Info{};
				const auto WideUrl = windows_utf8_to_wide(m_Url.c_str());
				const bool Resolved = WinHttpGetProxyForUrl(Session.get(), WideUrl.c_str(), &Options, &Info) != FALSE;
				const std::unique_ptr<wchar_t, decltype(Free)> ResolvedProxy(Info.lpszProxy, Free);
				const std::unique_ptr<wchar_t, decltype(Free)> ResolvedBypass(Info.lpszProxyBypass, Free);
				if(Resolved)
				{
					m_Proxy = Info.dwAccessType == WINHTTP_ACCESS_TYPE_NO_PROXY || ProxyBypassed(Host, Read(ResolvedBypass.get())) ? "" : SelectSystemProxy(Read(ResolvedProxy.get()));
					m_HasDecision = true;
				}
			}
		}
#endif
	}
	catch(...)
	{
		// 查询失败沿既有回退保留此前完整决定；未取得决定时由消费者自行回退。
	}
}
