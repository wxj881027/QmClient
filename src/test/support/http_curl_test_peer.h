#ifndef TEST_SUPPORT_HTTP_CURL_TEST_PEER_H
#define TEST_SUPPORT_HTTP_CURL_TEST_PEER_H

#include <base/time.h>

#include <engine/shared/http_curl.h>

#include <cstdlib>
#include <optional>
#include <string>

class CScopedHttpEnvironmentVariable
{
	const char *m_pName;
	std::optional<std::string> m_Original;

public:
	explicit CScopedHttpEnvironmentVariable(const char *pName) :
		m_pName(pName)
	{
		if(const char *pValue = std::getenv(pName))
			m_Original = pValue;
	}
	~CScopedHttpEnvironmentVariable() { Set(m_Original ? m_Original->c_str() : nullptr); }
	CScopedHttpEnvironmentVariable(const CScopedHttpEnvironmentVariable &) = delete;
	CScopedHttpEnvironmentVariable &operator=(const CScopedHttpEnvironmentVariable &) = delete;

	int Set(const char *pValue)
	{
#if defined(CONF_FAMILY_WINDOWS)
		return _putenv_s(m_pName, pValue ? pValue : "");
#else
		return pValue ? setenv(m_pName, pValue, 1) : unsetenv(m_pName);
#endif
	}
};

// 仅提供真实后端回调的输入入口，不复写响应处理或完成状态逻辑。
class CHttpRequestCurlTestPeer
{
public:
	static bool Prepare(CHttpRequestCurl &Request, CURL *pHandle)
	{
		Request.m_aErr[0] = '\0';
		if(!Request.ConfigureHandle(pHandle))
			return false;
		Request.m_State = EHttpState::RUNNING;
		return true;
	}
	static void HeadersReceivedAgo(CHttpRequestCurl &Request, int Seconds) { Request.m_ResultHeadersReceivedAt = time_get_nanoseconds() - std::chrono::seconds(Seconds); }
	static bool ShouldRetryWithDoh(const CHttpRequestCurl &Request, CURL *pHandle, CURLcode Code)
	{
		return Request.ShouldRetryWithDoh(pHandle, Code);
	}
	static CURLSH *DnsShare(CHttpRequestCurl &Request) { return Request.m_pDnsShare; }
	static const curl_slist *DnsBootstrap(CHttpRequestCurl &Request) { return Request.m_pDnsBootstrap; }
	static const curl_slist *RequestHeaders(CHttpRequestCurl &Request) { return Request.m_pRequestHeaders; }
	static size_t HeaderCallback(CHttpRequestCurl &Request, char *pData, size_t Length)
	{
		return CHttpRequestCurl::HeaderCallback(pData, 1, Length, &Request);
	}
	static size_t Header(CHttpRequestCurl &Request, std::string Text)
	{
		return Request.OnHeader(Text.data(), Text.size());
	}
	static size_t Body(CHttpRequestCurl &Request, std::string Text)
	{
		return CHttpRequestCurl::WriteCallback(Text.data(), 1, Text.size(), &Request);
	}
	static size_t BodySize(CHttpRequestCurl &Request, char *pData, size_t Size, size_t Number)
	{
		return CHttpRequestCurl::WriteCallback(pData, Size, Number, &Request);
	}
	static int Progress(CHttpRequestCurl &Request, double Total, double Current)
	{
		return CHttpRequestCurl::ProgressCallback(&Request, Total, Current, 0, 0);
	}
	static void Complete(CHttpRequestCurl &Request, CURL *pHandle = nullptr, CURLcode Code = CURLE_OK)
	{
		Request.m_aErr[0] = '\0';
		Request.OnCompletionInternal(pHandle, Code);
	}
	static void CompleteResponse(CHttpRequestCurl &Request, int Status)
	{
		Request.m_StatusCode = Status;
		Complete(Request);
	}
};

#endif
