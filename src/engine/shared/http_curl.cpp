#include "http_curl.h"
#if !defined(CONF_PLATFORM_EMSCRIPTEN)

#include <base/dbg.h>
#include <base/log.h>
#include <base/str.h>
#include <base/thread.h>
#include <base/time.h>

#include <engine/shared/config.h>
#include <engine/shared/http_url.h>
#include <engine/storage.h>

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>

#if defined(CONF_FAMILY_WINDOWS)
#include <winsock2.h>

#include <ws2tcpip.h>
#else
#include <arpa/inet.h>

#include <csignal>
#endif

#include <curl/curl.h>

static constexpr size_t HTTP_MAX_CONCURRENT_REQUESTS = 16;
// 与更新包 8 段并发匹配；同一主机的连接仍受此上限约束。
static constexpr size_t HTTP_MAX_CONCURRENT_REQUESTS_PER_HOST = 8;
static constexpr auto HTTP_DOH_MEMORY_DURATION = std::chrono::seconds(120);
static constexpr char HTTP_DOH_HOST[] = "dns.alidns.com";

static const char *EnvironmentProxy(bool Https)
{
	for(const char *pName : {Https ? "https_proxy" : "http_proxy", Https ? "HTTPS_PROXY" : "", "all_proxy", "ALL_PROXY"})
	{
		const char *pValue = *pName ? std::getenv(pName) : nullptr;
		if(pValue && *pValue)
			return pValue;
	}
	return nullptr;
}

static const char *NoProxyList()
{
	const char *pNoProxy = std::getenv("no_proxy");
	return pNoProxy && *pNoProxy ? pNoProxy : std::getenv("NO_PROXY");
}

static int CurlDebug(CURL *pHandle, curl_infotype Type, char *pData, size_t DataSize, void *pUser)
{
	char TypeChar;
	switch(Type)
	{
	case CURLINFO_TEXT:
		TypeChar = '*';
		break;
	case CURLINFO_HEADER_OUT:
		TypeChar = '<';
		break;
	case CURLINFO_HEADER_IN:
		TypeChar = '>';
		break;
	default:
		return 0;
	}
	while(const char *pLineEnd = (const char *)memchr(pData, '\n', DataSize))
	{
		int LineLength = pLineEnd - pData;
		log_debug("curl", "%c %.*s", TypeChar, LineLength, pData);
		pData += LineLength + 1;
		DataSize -= LineLength + 1;
	}
	return 0;
}

CHttpRequestCurl::CHttpRequestCurl(const char *pUrl) :
	IHttpRequest(pUrl),
	m_DohHost(HttpDohFallbackHost(m_aUrl))
{
}

CHttpRequestCurl::~CHttpRequestCurl()
{
	dbg_assert(m_File == nullptr, "HTTP request file was not closed");
	curl_slist_free_all(m_pRequestHeaders);
	CleanupDoh();
}

void CHttpRequestCurl::CleanupDoh()
{
	// easy handle 及其 DoH 子请求释放后，才可销毁它们引用的引导地址和 DNS 缓存。
	curl_slist_free_all(m_pDnsBootstrap);
	m_pDnsBootstrap = nullptr;
	if(m_pDnsShare)
	{
		curl_share_cleanup(m_pDnsShare);
		m_pDnsShare = nullptr;
	}
}

void CHttpRequestCurl::Header(const char *pNameColonValue)
{
	if(m_RequestHeadersFailed)
		return;
	auto *pHeaders = AppendRequestHeader(m_pRequestHeaders, pNameColonValue);
	if(pHeaders)
		m_pRequestHeaders = pHeaders;
	else
		m_RequestHeadersFailed = true;
}

curl_slist *CHttpRequestCurl::AppendRequestHeader(curl_slist *pHeaders, const char *pHeader) noexcept
{
	return curl_slist_append(pHeaders, pHeader);
}

bool CHttpRequestCurl::ConfigureHandle(CURL *pHandle)
{
	// 首次解析失败时尚未收到响应，重试继续使用已准备的文件和请求头。
	if(m_RequestHeadersFailed || (m_DohMode != EDohMode::RETRY && !BeforeInit()))
	{
		return false;
	}

	if(g_Config.m_DbgHttp && !m_CustomCa)
	{
		curl_easy_setopt(pHandle, CURLOPT_VERBOSE, 1L);
		curl_easy_setopt(pHandle, CURLOPT_DEBUGFUNCTION, CurlDebug);
	}
	long Protocols = CURLPROTO_HTTPS;
	if(!m_CustomCa && (m_AllowInsecureProtocol || g_Config.m_HttpAllowInsecure))
	{
		Protocols |= CURLPROTO_HTTP;
	}

	curl_easy_setopt(pHandle, CURLOPT_ERRORBUFFER, m_aErr);

	curl_easy_setopt(pHandle, CURLOPT_CONNECTTIMEOUT_MS, m_Timeout.m_ConnectTimeoutMs);
	curl_easy_setopt(pHandle, CURLOPT_TIMEOUT_MS, m_Timeout.m_TimeoutMs);
	curl_easy_setopt(pHandle, CURLOPT_LOW_SPEED_LIMIT, m_Timeout.m_LowSpeedLimit);
	curl_easy_setopt(pHandle, CURLOPT_LOW_SPEED_TIME, m_Timeout.m_LowSpeedTime);
	// 范围长度只约束最终正文，不能让中间重定向的 Content-Length 提前终止请求。
	if(m_MaxResponseSize >= 0 && !m_ByteRange)
	{
		curl_easy_setopt(pHandle, CURLOPT_MAXFILESIZE_LARGE, (curl_off_t)m_MaxResponseSize);
	}
	if(m_IfModifiedSince >= 0)
	{
		curl_easy_setopt(pHandle, CURLOPT_TIMEVALUE_LARGE, (curl_off_t)m_IfModifiedSince);
		curl_easy_setopt(pHandle, CURLOPT_TIMECONDITION, CURL_TIMECOND_IFMODSINCE);
	}

	// ‘CURLOPT_PROTOCOLS’ is deprecated: since 7.85.0. Use CURLOPT_PROTOCOLS_STR
	// Wait until all platforms have 7.85.0
#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
	curl_easy_setopt(pHandle, CURLOPT_PROTOCOLS, Protocols);
#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
	if(m_CustomCa)
	{
#if LIBCURL_VERSION_NUM >= 0x074d00
		// 独立连接避免复用其他请求的 TLS 会话和信任设置。
		curl_blob Ca{m_CustomCa->data(), m_CustomCa->size(), CURL_BLOB_COPY};
		if(!str_startswith(m_aUrl, "https://") || m_CustomCa->empty() ||
			curl_easy_setopt(pHandle, CURLOPT_FOLLOWLOCATION, 0L) != CURLE_OK ||
			curl_easy_setopt(pHandle, CURLOPT_SSL_VERIFYPEER, 1L) != CURLE_OK ||
			curl_easy_setopt(pHandle, CURLOPT_SSL_VERIFYHOST, 2L) != CURLE_OK ||
			curl_easy_setopt(pHandle, CURLOPT_FRESH_CONNECT, 1L) != CURLE_OK ||
			curl_easy_setopt(pHandle, CURLOPT_FORBID_REUSE, 1L) != CURLE_OK ||
			curl_easy_setopt(pHandle, CURLOPT_SSL_SESSIONID_CACHE, 0L) != CURLE_OK ||
			curl_easy_setopt(pHandle, CURLOPT_CAINFO_BLOB, &Ca) != CURLE_OK)
		{
			log_error("http", "Cannot enforce HTTPS with a request-specific CA and no redirects");
			return false;
		}
#else
		log_error("http", "Request-specific CA requires libcurl 7.77 or later");
		return false;
#endif
	}
	else
		curl_easy_setopt(pHandle, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(pHandle, CURLOPT_MAXREDIRS, 4L);
	if(m_FailOnErrorStatus)
	{
		curl_easy_setopt(pHandle, CURLOPT_FAILONERROR, 1L);
	}
	const bool AutomaticDoh = m_DohMode != EDohMode::SYSTEM;
	if(m_RevocationBestEffort || AutomaticDoh)
	{
		// 吊销分发点缺失或离线时尽力校验，保留 Schannel 对已知吊销证书的拒绝。
		const CURLcode Result = curl_easy_setopt(pHandle, CURLOPT_SSL_OPTIONS, static_cast<long>(CURLSSLOPT_REVOKE_BEST_EFFORT));
		if(AutomaticDoh && Result != CURLE_OK)
			return false;
	}
	if(m_ServerListDnsFallback || AutomaticDoh)
	{
		// 独立 DNS 缓存防止 multi 复用普通解析的错误地址；连接同样不能复用。
		m_pDnsShare = curl_share_init();
		if(!m_pDnsShare || curl_share_setopt(m_pDnsShare, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS) != CURLSHE_OK)
			return false;
		m_pDnsBootstrap = curl_slist_append(nullptr, "dns.alidns.com:443:223.5.5.5,223.6.6.6");
		if(!m_pDnsBootstrap)
			return false;
		if(curl_easy_setopt(pHandle, CURLOPT_SHARE, m_pDnsShare) != CURLE_OK ||
			curl_easy_setopt(pHandle, CURLOPT_DOH_URL, "https://dns.alidns.com/dns-query") != CURLE_OK ||
			curl_easy_setopt(pHandle, CURLOPT_RESOLVE, m_pDnsBootstrap) != CURLE_OK)
			return false;
		const CURLcode DohVerifyPeer = curl_easy_setopt(pHandle, CURLOPT_DOH_SSL_VERIFYPEER, 1L);
		const CURLcode DohVerifyHost = curl_easy_setopt(pHandle, CURLOPT_DOH_SSL_VERIFYHOST, 2L);
		// 旧版 curl 可能没有 DoH 证书选项，原有服务器列表恢复仍可使用 curl 默认值。
		if(curl_easy_setopt(pHandle, CURLOPT_SSL_VERIFYPEER, 1L) != CURLE_OK ||
			curl_easy_setopt(pHandle, CURLOPT_SSL_VERIFYHOST, 2L) != CURLE_OK ||
			curl_easy_setopt(pHandle, CURLOPT_FRESH_CONNECT, 1L) != CURLE_OK ||
			curl_easy_setopt(pHandle, CURLOPT_FORBID_REUSE, 1L) != CURLE_OK ||
			curl_easy_setopt(pHandle, CURLOPT_FOLLOWLOCATION, 0L) != CURLE_OK ||
			(AutomaticDoh && (DohVerifyPeer != CURLE_OK || DohVerifyHost != CURLE_OK)))
			return false;
	}
	curl_easy_setopt(pHandle, CURLOPT_URL, m_aUrl);
	if(m_ProxyConfigured)
		curl_easy_setopt(pHandle, CURLOPT_PROXY, m_aProxy);
	else
	{
		// 连接代理失败时 USED_PROXY 仍可能为零，保留所选环境路由用于官方直连回退。
		// 不设置 CURLOPT_PROXY，继续由 curl 原生处理 NO_PROXY、认证及代理优先级。
		if(const char *pProxy = EnvironmentProxy(str_startswith_nocase(m_aUrl, "https:") != nullptr))
			str_copy(m_aProxy, pProxy);
	}
	curl_easy_setopt(pHandle, CURLOPT_NOSIGNAL, 1L);
	if(!m_CustomCa)
		curl_easy_setopt(pHandle, CURLOPT_USERAGENT, USER_AGENT_STRING);
	curl_easy_setopt(pHandle, CURLOPT_ACCEPT_ENCODING, ""); // Use any compression algorithm supported by libcurl.
	if(m_ByteRange)
		curl_easy_setopt(pHandle, CURLOPT_ACCEPT_ENCODING, "identity");

	curl_easy_setopt(pHandle, CURLOPT_HEADERDATA, this);
	curl_easy_setopt(pHandle, CURLOPT_HEADERFUNCTION, HeaderCallback);
	curl_easy_setopt(pHandle, CURLOPT_WRITEDATA, this);
	curl_easy_setopt(pHandle, CURLOPT_WRITEFUNCTION, WriteCallback);
	curl_easy_setopt(pHandle, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(pHandle, CURLOPT_PROGRESSDATA, this);
	// ‘CURLOPT_PROGRESSFUNCTION’ is deprecated: since 7.32.0. Use CURLOPT_XFERINFOFUNCTION
	// See problems with curl_off_t type in header file in https://github.com/ddnet/ddnet/pull/6185/
#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
	curl_easy_setopt(pHandle, CURLOPT_PROGRESSFUNCTION, ProgressCallback);
#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
	curl_easy_setopt(pHandle, CURLOPT_IPRESOLVE, m_IpResolve == IPRESOLVE::V4 ? CURL_IPRESOLVE_V4 : (m_IpResolve == IPRESOLVE::V6 ? CURL_IPRESOLVE_V6 : CURL_IPRESOLVE_WHATEVER));
	if(g_Config.m_Bindaddr[0] != '\0')
	{
		curl_easy_setopt(pHandle, CURLOPT_INTERFACE, g_Config.m_Bindaddr);
	}

	if(curl_version_info(CURLVERSION_NOW)->version_num < 0x074400)
	{
		// Causes crashes, see https://github.com/ddnet/ddnet/issues/4342.
		// No longer a problem in curl 7.68 and above, and 0x44 = 68.
		curl_easy_setopt(pHandle, CURLOPT_FORBID_REUSE, 1L);
	}

#if defined(CONF_PLATFORM_HARMONYOS)
	if(!m_CustomCa)
		curl_easy_setopt(pHandle, CURLOPT_CAINFO, "data/cacert.pem");
#elif defined(CONF_PLATFORM_ANDROID)
	if(!m_CustomCa)
		curl_easy_setopt(pHandle, CURLOPT_CAPATH, "/system/etc/security/cacerts");
#endif

	switch(m_Type)
	{
	case REQUEST::GET:
		break;
	case REQUEST::HEAD:
		curl_easy_setopt(pHandle, CURLOPT_NOBODY, 1L);
		break;
	case REQUEST::POST:
	case REQUEST::POST_FORM:
	case REQUEST::POST_JSON:
		if(m_DohMode != EDohMode::RETRY)
			Header(m_Type == REQUEST::POST_JSON ? "Content-Type: application/json" : "Content-Type:");
		curl_easy_setopt(pHandle, CURLOPT_POSTFIELDS, m_pBody);
		curl_easy_setopt(pHandle, CURLOPT_POSTFIELDSIZE, m_BodyLength);
		break;
	}

	// Content-Type 也可能在准备期间追加失败，不能发送缺少请求头的候选。
	if(m_RequestHeadersFailed)
		return false;
	curl_easy_setopt(pHandle, CURLOPT_HTTPHEADER, m_pRequestHeaders);

	return true;
}

std::optional<int64_t> CHttpRequestCurl::ParseRetryAfter(std::string_view Value, int64_t Now)
{
	const auto First = Value.find_first_not_of(" \t\r\n");
	if(First == std::string_view::npos)
		return std::nullopt;
	Value = Value.substr(First, Value.find_last_not_of(" \t\r\n") - First + 1);
	if((Value.front() >= '0' && Value.front() <= '9') || Value.front() == '-')
	{
		int64_t Seconds;
		const auto Result = std::from_chars(Value.data(), Value.data() + Value.size(), Seconds);
		if(Result.ec != std::errc() || Result.ptr != Value.data() + Value.size() || Seconds < 0)
			return std::nullopt;
		return Seconds;
	}
	const std::string Text(Value);
	const int64_t Date = curl_getdate(Text.c_str(), nullptr);
	return Date < 0 ? std::nullopt : std::optional<int64_t>(std::max<int64_t>(0, Date - Now));
}

bool CHttpRequestCurl::ProxyBypassed(std::string_view Host, std::string_view List)
{
	if(Host.empty() || List.empty())
		return false;
	// curl 仅把整个列表恰好为星号视为通配，不支持列表内的星号项。
	if(List == "*")
		return true;
	if(Host.front() == '[' && Host.back() == ']')
		Host = Host.substr(1, Host.size() - 2);
	if(Host.empty() || Host.find('\0') != std::string_view::npos)
		return false;
	unsigned char aHost[16] = {};
	const std::string HostText(Host);
	const int Family = inet_pton(AF_INET, HostText.c_str(), aHost) == 1  ? AF_INET :
			   inet_pton(AF_INET6, HostText.c_str(), aHost) == 1 ? AF_INET6 :
									       AF_UNSPEC;
	if(Family == AF_UNSPEC && Host.back() == '.')
		Host.remove_suffix(1);
	while(!List.empty())
	{
		const auto Start = List.find_first_not_of(", \t");
		if(Start == std::string_view::npos)
			break;
		List.remove_prefix(Start);
		const auto End = List.find_first_of(", \t");
		const auto Token = List.substr(0, End);
		List.remove_prefix(End == std::string_view::npos ? List.size() : End);
		if(Family != AF_UNSPEC)
		{
			const auto Slash = Token.find('/');
			int Bits = Family == AF_INET ? 32 : 128;
			if(Slash != std::string_view::npos)
			{
				const auto Prefix = Token.substr(Slash + 1);
				const auto Parsed = std::from_chars(Prefix.data(), Prefix.data() + Prefix.size(), Bits);
				if(Parsed.ec != std::errc() || Parsed.ptr != Prefix.data() + Prefix.size() || Bits < 0 || Bits > (Family == AF_INET ? 32 : 128))
					continue;
			}
			unsigned char aNetwork[16] = {};
			const std::string Network(Token.substr(0, Slash));
			if(Network.find('\0') != std::string::npos || inet_pton(Family, Network.c_str(), aNetwork) != 1)
				continue;
			bool Match = true;
			for(int Bit = 0; Bit < Bits; ++Bit)
			{
				if(((aHost[Bit / 8] ^ aNetwork[Bit / 8]) & (0x80 >> (Bit % 8))) != 0)
				{
					Match = false;
					break;
				}
			}
			if(Match)
				return true;
		}
		else
		{
			auto Domain = Token;
			if(!Domain.empty() && Domain.back() == '.')
				Domain.remove_suffix(1);
			if(!Domain.empty() && Domain.front() == '.')
				Domain.remove_prefix(1);
			if(Domain.empty() || Domain.size() > Host.size())
				continue;
			const auto Offset = Host.size() - Domain.size();
			if(Offset != 0 && Host[Offset - 1] != '.')
				continue;
			bool Match = true;
			for(size_t Index = 0; Index < Domain.size(); ++Index)
			{
				const auto Lower = [](char Character) { return Character >= 'A' && Character <= 'Z' ? Character + ('a' - 'A') : Character; };
				if(Lower(Host[Offset + Index]) != Lower(Domain[Index]))
				{
					Match = false;
					break;
				}
			}
			if(Match)
				return true;
		}
	}
	return false;
}

bool CHttpRequestCurl::ProxyBypassEvidence(std::string_view Host, std::string_view List, unsigned int RuntimeVersion)
{
	if(List == "*")
		return ProxyBypassed(Host, List);
	while(!List.empty())
	{
		const auto Start = List.find_first_not_of(", \t");
		if(Start == std::string_view::npos)
			break;
		List.remove_prefix(Start);
		const auto End = List.find_first_of(", \t");
		const auto Token = List.substr(0, End);
		List.remove_prefix(End == std::string_view::npos ? List.size() : End);
		if(Token == "*")
			continue;
		const auto Slash = Token.find('/');
		if(Slash != std::string_view::npos)
		{
			int Bits = -1;
			const auto Prefix = Token.substr(Slash + 1);
			const auto Parsed = std::from_chars(Prefix.data(), Prefix.data() + Prefix.size(), Bits);
			if(Parsed.ec != std::errc() || Parsed.ptr != Prefix.data() + Prefix.size())
				continue;
			// CIDR 在 curl 7.86 才支持；零位前缀和 8.8 的 IPv6 剩余位缺陷只降级证据。
			if(RuntimeVersion < 0x075600 || Bits == 0 || (RuntimeVersion == 0x080800 && Token.substr(0, Slash).find(':') != std::string_view::npos && Bits % 8 != 0))
				continue;
		}
		if(ProxyBypassed(Host, Token))
			return true;
	}
	return false;
}

bool CHttpRequestCurl::ProxyFallbackBypassed(int StatusCode, std::optional<bool> UsedProxy, bool BypassEvidence)
{
	// 最终 HTTP 响应的实测结果优先；中间 3xx 不能证明下一连接使用了代理。
	const bool FinalResponse = StatusCode >= 200 && (StatusCode < 300 || StatusCode >= 400);
	return BypassEvidence && (!FinalResponse || !UsedProxy.has_value() || !*UsedProxy);
}

bool CHttpRequestCurl::CanUseDoh() const noexcept
try
{
	if(m_ServerListDnsFallback || (m_ProxyConfigured && m_aProxy[0] != '\0'))
		return false;
	if(!EnvironmentProxy(true))
		return true;

	// DoH 子请求独立读取环境代理；目标与解析器都需要直连证据。
	const char *pNoProxy = NoProxyList();
	const auto *pVersion = curl_version_info(CURLVERSION_NOW);
	return pNoProxy && pVersion &&
	       ProxyBypassEvidence(HTTP_DOH_HOST, pNoProxy, pVersion->version_num) &&
	       (m_ProxyConfigured || ProxyBypassEvidence(m_HostKey, pNoProxy, pVersion->version_num));
}
catch(...)
{
	return false;
}

bool CHttpRequestCurl::ShouldRetryWithDoh(CURL *pHandle, CURLcode Code) const
{
	if(Code != CURLE_COULDNT_RESOLVE_HOST || !m_DohHost || m_DohMode != EDohMode::SYSTEM ||
		IsAbortRequested() || m_StatusCode != 0 || m_ResponseLength != 0)
		return false;

	// 只恢复原始 URL 的解析失败；已经发送过的请求不能重放。
	long RedirectCount = 0;
	if(curl_easy_getinfo(pHandle, CURLINFO_REDIRECT_COUNT, &RedirectCount) != CURLE_OK || RedirectCount != 0)
		return false;
#if LIBCURL_VERSION_NUM >= 0x080700
	long UsedProxy = 0;
	if(curl_easy_getinfo(pHandle, CURLINFO_USED_PROXY, &UsedProxy) == CURLE_OK && UsedProxy != 0)
		return false;
#endif
	return CanUseDoh();
}

size_t CHttpRequestCurl::OnHeader(char *pHeader, size_t HeaderSize) noexcept
try
{
	// `pHeader` is NOT null-terminated.
	// `pHeader` has a trailing newline.

	if(HeaderSize <= 1 || (HeaderSize == 2 && pHeader[0] == '\r' && pHeader[1] == '\n'))
	{
		m_ResponseHeadersEnded = true;
		m_ResultHeadersReceivedAt = time_get_nanoseconds();
		return HeaderSize;
	}
	// 每个 HTTP 响应块重新开始；重定向、CONNECT 与 1xx 的 Age 不得泄漏到最终结果。
	if(HeaderSize >= 5 && std::string_view(pHeader, HeaderSize).starts_with("HTTP/"))
	{
		m_ResponseHeadersEnded = false;
		m_ResultAge = {};
		m_ResultHeadersReceivedAt = {};
		m_ResultDate = {};
		m_ResultLastModified = {};
		m_ResultRetryAfterSeconds = {};
		m_ResultContentRange = {};
		const std::string_view Line(pHeader, HeaderSize);
		const auto Space = Line.find(' ');
		if(Space != std::string_view::npos)
			std::from_chars(Line.data() + Space + 1, Line.data() + Line.size(), m_StatusCode);
	}
	if(HeaderSize >= 4 && str_startswith_nocase(pHeader, "Age:"))
	{
		std::string_view Value(pHeader + 4, HeaderSize - 4);
		while(!Value.empty() && (Value.front() == ' ' || Value.front() == '\t'))
			Value.remove_prefix(1);
		while(!Value.empty() && (Value.back() == ' ' || Value.back() == '\t' || Value.back() == '\r' || Value.back() == '\n'))
			Value.remove_suffix(1);
		int64_t Age = 0;
		const auto Parsed = std::from_chars(Value.data(), Value.data() + Value.size(), Age);
		// 超出整数范围的合法 delta-seconds 仍表示已知超龄，不能降成未知的新数据。
		if(Parsed.ec == std::errc::result_out_of_range && !Value.empty() && std::all_of(Value.begin(), Value.end(), [](char Character) { return Character >= '0' && Character <= '9'; }))
			m_ResultAge = std::numeric_limits<int64_t>::max();
		if(!Value.empty() && Value.front() >= '0' && Value.front() <= '9' && Parsed.ec == std::errc{} && Parsed.ptr == Value.data() + Value.size())
			m_ResultAge = std::max(m_ResultAge.value_or(0), Age);
	}
	static const char CONTENT_RANGE[] = "Content-Range:";
	if(HeaderSize >= sizeof(CONTENT_RANGE) - 1 && str_startswith_nocase(pHeader, CONTENT_RANGE))
		m_ResultContentRange = ParseHttpContentRange(std::string_view(pHeader + sizeof(CONTENT_RANGE) - 1, HeaderSize - sizeof(CONTENT_RANGE) + 1));

	static const char DATE[] = "Date: ";
	static const char LAST_MODIFIED[] = "Last-Modified: ";

	// Trailing newline and null termination evens out.
	if(HeaderSize - 1 >= sizeof(DATE) - 1 && str_startswith_nocase(pHeader, DATE))
	{
		char aValue[128];
		str_truncate(aValue, sizeof(aValue), pHeader + (sizeof(DATE) - 1), HeaderSize - (sizeof(DATE) - 1) - 1);
		int64_t Value = curl_getdate(aValue, nullptr);
		if(Value != -1)
		{
			m_ResultDate = Value;
		}
	}
	if(HeaderSize - 1 >= sizeof(LAST_MODIFIED) - 1 && str_startswith_nocase(pHeader, LAST_MODIFIED))
	{
		char aValue[128];
		str_truncate(aValue, sizeof(aValue), pHeader + (sizeof(LAST_MODIFIED) - 1), HeaderSize - (sizeof(LAST_MODIFIED) - 1) - 1);
		int64_t Value = curl_getdate(aValue, nullptr);
		if(Value != -1)
		{
			m_ResultLastModified = Value;
		}
	}

	// 429 的等待窗口同时支持秒数和 HTTP 日期；只在请求完成后跨线程读取。
	static const char RETRY_AFTER[] = "Retry-After: ";
	if(HeaderSize > sizeof(RETRY_AFTER) && str_startswith_nocase(pHeader, RETRY_AFTER))
	{
		char aValue[128];
		str_truncate(aValue, sizeof(aValue), pHeader + sizeof(RETRY_AFTER) - 1, HeaderSize - sizeof(RETRY_AFTER));
		m_ResultRetryAfterSeconds = ParseRetryAfter(aValue, time_timestamp());
	}
	return HeaderSize;
}
catch(...)
{
	// 日期形式的 Retry-After 需要准备字符串，异常不能离开原生回调。
	m_ResponseFailed = true;
	return 0;
}

void CHttpRequestCurl::OnCompletionInternal(CURL *pHandle, CURLcode Code)
{
	bool MetadataFailed = false;
	try
	{
		if(pHandle)
		{
			long StatusCode = 0;
			curl_easy_getinfo(pHandle, CURLINFO_RESPONSE_CODE, &StatusCode);
			m_StatusCode = StatusCode;
			std::optional<bool> UsedProxyResult;
#if LIBCURL_VERSION_NUM >= 0x080700
			long UsedProxy = 0;
			if(curl_easy_getinfo(pHandle, CURLINFO_USED_PROXY, &UsedProxy) == CURLE_OK)
			{
				UsedProxyResult = UsedProxy != 0;
				m_ResultUsedProxy = *UsedProxyResult;
			}
#endif
			// 没有 HTTP 状态也可能已按 NO_PROXY 直连，必须检查重定向后的最终主机。
			char *pEffectiveUrl = nullptr;
			if(curl_easy_getinfo(pHandle, CURLINFO_EFFECTIVE_URL, &pEffectiveUrl) == CURLE_OK && pEffectiveUrl)
			{
				const std::string Host = HttpUrlHost(pEffectiveUrl);
				if(!Host.empty())
				{
					const char *pNoProxy = NoProxyList();
					// 实测最终连接优先，早期失败才使用与运行库兼容的旁路证据。
					const auto *pVersion = curl_version_info(CURLVERSION_NOW);
					const bool FinalProxyKnown = UsedProxyResult.has_value() && m_StatusCode >= 200 && (m_StatusCode < 300 || m_StatusCode >= 400);
					const bool BypassEvidence = pNoProxy && (FinalProxyKnown ? ProxyBypassed(Host, pNoProxy) :
												   pVersion && ProxyBypassEvidence(Host, pNoProxy, pVersion->version_num));
					if(ProxyFallbackBypassed(m_StatusCode, UsedProxyResult, BypassEvidence))
					{
						m_aProxy[0] = '\0';
						m_ResultUsedProxy = false;
					}
				}
			}
		}
	}
	catch(...)
	{
		MetadataFailed = true;
	}

	// 取消可能与成功或错误消息同时到达，用户取消优先于结果发布。
	if(IsAbortRequested())
	{
		Code = CURLE_ABORTED_BY_CALLBACK;
		m_AbortTriggeredByProgressCallback = true;
	}
	EHttpState State;
	// 前缀采样主动中止正文回调是成功；用户取消、状态错误与普通下载仍按原错误处理。
	const bool SampleComplete = Code == CURLE_WRITE_ERROR && m_ResponseSampleComplete && !IsAbortRequested() && m_StatusCode == 200;
	if(Code != CURLE_OK && !SampleComplete)
	{
		State = Code == CURLE_ABORTED_BY_CALLBACK && (IsAbortRequested() || !m_ProgressCallbackFailed) ? EHttpState::ABORTED : EHttpState::ERROR;
		const bool IsShutdownAbort = State == EHttpState::ABORTED && str_comp(m_aErr, "Shutting down") == 0;
		if(!IsShutdownAbort && (g_Config.m_DbgHttp || (m_LogProgress >= HTTPLOG::FAILURE && HttpShouldLogFailure(State, m_AbortTriggeredByProgressCallback.load()))))
		{
			if(m_CustomCa)
				log_error("http", "HTTPS request with custom CA failed (%u): %s", Code, curl_easy_strerror(Code));
			else
				log_error("http", "%s failed. libcurl error (%u): %s", m_aUrl, Code, m_aErr[0] != '\0' ? m_aErr : curl_easy_strerror(Code));
		}
	}
	else
	{
		if(g_Config.m_DbgHttp || m_LogProgress >= HTTPLOG::ALL)
		{
			log_info("http", "task done: %s", m_aUrl);
		}
		State = EHttpState::DONE;
	}
	if(State == EHttpState::DONE && m_ByteRange &&
		(m_StatusCode != 206 || !m_ResultContentRange ||
			m_ResultContentRange->m_First != m_ByteRange->m_First || m_ResultContentRange->m_Last != m_ByteRange->m_Last ||
			m_ResponseLength != static_cast<uint64_t>(m_ByteRange->Length())))
		State = EHttpState::ERROR;

	if(MetadataFailed && State != EHttpState::ABORTED)
		State = EHttpState::ERROR;

	IHttpRequest::OnCompletionInternal(State);
}

size_t CHttpRequestCurl::HeaderCallback(char *pData, size_t Size, size_t Number, void *pUser)
{
	dbg_assert(Size == 1, "invalid size parameter passed to header callback");
	return ((CHttpRequestCurl *)pUser)->OnHeader(pData, Number);
}

size_t CHttpRequestCurl::WriteCallback(char *pData, size_t Size, size_t Number, void *pUser)
{
	auto *pRequest = static_cast<CHttpRequestCurl *>(pUser);
	if(Size != 0 && Number > std::numeric_limits<size_t>::max() / Size)
	{
		pRequest->m_ResponseFailed = true;
		return 0;
	}
	// 中间重定向正文不属于分段；终态 3xx 仍由完成检查拒绝。
	if(pRequest->m_ByteRange && pRequest->m_StatusCode >= 300 && pRequest->m_StatusCode < 400)
		return Size * Number;
	// 服务器忽略 Range 时不接受整包正文，更不能把 200 响应追加到分段文件。
	if(pRequest->m_ByteRange && (pRequest->m_StatusCode != 206 || !pRequest->m_ResultContentRange ||
					    pRequest->m_ResultContentRange->m_First != pRequest->m_ByteRange->m_First ||
					    pRequest->m_ResultContentRange->m_Last != pRequest->m_ByteRange->m_Last))
		return 0;
	return pRequest->OnData(pData, Size * Number);
}

int CHttpRequestCurl::ProgressCallback(void *pUser, double DlTotal, double DlCurr, double UlTotal, double UlCurr)
{
	CHttpRequestCurl *pTask = (CHttpRequestCurl *)pUser;
	pTask->m_Current.store(DlCurr, std::memory_order_relaxed);
	pTask->m_Size.store(DlTotal, std::memory_order_relaxed);
	pTask->m_Progress.store(DlTotal == 0.0 ? 0 : (100 * DlCurr) / DlTotal, std::memory_order_relaxed);
	if(!pTask->PublishProgress())
		return -1;
	if(pTask->m_Abort)
	{
		pTask->m_AbortTriggeredByProgressCallback = true;
		return -1;
	}
	return 0;
}

std::unique_ptr<IHttpRequest> CreateHttpRequest(const char *pUrl)
{
	return std::make_unique<CHttpRequestCurl>(pUrl);
}

void EscapeUrl(char *pBuf, size_t Size, const char *pStr)
{
	if(Size == 0)
		return;
	const auto Encode = [](unsigned char Byte, char (&aEncoded)[3]) -> size_t {
		if((Byte >= 'a' && Byte <= 'z') || (Byte >= 'A' && Byte <= 'Z') ||
			(Byte >= '0' && Byte <= '9') || Byte == '-' || Byte == '.' || Byte == '_' || Byte == '~')
		{
			aEncoded[0] = static_cast<char>(Byte);
			return 1;
		}
		static constexpr char HEX[] = "0123456789ABCDEF";
		aEncoded[0] = '%';
		aEncoded[1] = HEX[Byte >> 4];
		aEncoded[2] = HEX[Byte & 15];
		return 3;
	};

	size_t InputLength = 0;
	size_t OutputLength = 0;
	size_t LastLength = 0;
	char aEncoded[3];
	while(pStr[InputLength] != '\0' && OutputLength < Size - 1)
	{
		LastLength = std::min(Encode(static_cast<unsigned char>(pStr[InputLength]), aEncoded), Size - 1 - OutputLength);
		OutputLength += LastLength;
		++InputLength;
	}
	// 先搬入实际需要的源字节，再反向展开，保留原接口的重叠缓冲和截断前缀行为。
	std::memmove(pBuf, pStr, InputLength);
	size_t Output = OutputLength;
	bool Last = true;
	while(InputLength > 0)
	{
		const size_t EncodedLength = Encode(static_cast<unsigned char>(pBuf[--InputLength]), aEncoded);
		const size_t Length = Last ? LastLength : EncodedLength;
		Last = false;
		Output -= Length;
		std::memcpy(pBuf + Output, aEncoded, Length);
	}
	pBuf[OutputLength] = '\0';
}

bool CHttpCurl::Init(std::chrono::milliseconds ShutdownDelay)
{
	std::unique_lock Lock(m_Lock);
	if(m_pThread)
		return m_State == RUNNING && !m_Shutdown;
	m_ShutdownDelay = ShutdownDelay;

#if !defined(CONF_FAMILY_WINDOWS)
	// As a multithreaded application we have to tell curl to not install signal
	// handlers and instead ignore SIGPIPE from OpenSSL ourselves.
	signal(SIGPIPE, SIG_IGN);
#endif
	m_State = UNINITIALIZED;
	m_pThread = m_pfnCreate(CHttpCurl::ThreadMain, this, "http");
	if(!m_pThread)
	{
		m_State = ERROR;
		m_ConditionVariableInit.notify_all();
		return false;
	}
	m_ConditionVariableInit.wait(Lock, [this]() { return m_State != CHttpCurl::UNINITIALIZED; });
	if(m_State != CHttpCurl::RUNNING)
	{
		return false;
	}

	return true;
}

void CHttpCurl::Shutdown()
{
	std::unique_lock Lock(m_Lock);
	if(m_Shutdown || m_State != CHttpCurl::RUNNING)
		return;

	m_Shutdown = true;
	curl_multi_wakeup(m_pMultiH);
}

CHttpCurl::~CHttpCurl()
{
	if(!m_pThread)
		return;

	Shutdown();
	thread_wait(m_pThread);
}

void CHttpCurl::Run(std::shared_ptr<IHttpRequest> pRequest)
{
	auto pRequestImpl = std::static_pointer_cast<CHttpRequestCurl>(pRequest);
	bool ShuttingDown;
	bool QueueFailed = false;
	{
		std::unique_lock Lock(m_Lock);
		m_ConditionVariableInit.wait(Lock, [this]() { return m_Shutdown || m_State != CHttpCurl::UNINITIALIZED; });
		if(pRequestImpl->m_Submitted)
			return;
		pRequestImpl->m_Submitted = true;
		ShuttingDown = m_Shutdown || m_State == CHttpCurl::ERROR;
		if(!ShuttingDown)
		{
			try
			{
				m_PendingRequests.emplace_back(pRequestImpl);
				curl_multi_wakeup(m_pMultiH);
			}
			catch(...)
			{
				QueueFailed = true;
			}
		}
	}
	// 拒绝回调可以提交其他请求，不能持有队列锁。
	if(ShuttingDown)
	{
		str_copy(pRequestImpl->m_aErr, "Shutting down");
		pRequestImpl->OnCompletionInternal(nullptr, CURLE_ABORTED_BY_CALLBACK);
	}
	else if(QueueFailed)
	{
		str_copy(pRequestImpl->m_aErr, "Failed to queue request");
		pRequestImpl->OnCompletionInternal(nullptr, CURLE_FAILED_INIT);
	}
}

bool CHttpCurl::HasIpresolveBug() const
{
	// curl < 7.77.0 doesn't use CURLOPT_IPRESOLVE correctly wrt.
	// connection caches.
	return curl_version_info(CURLVERSION_NOW)->version_num < 0x074d00;
}

void CHttpCurl::ThreadMain(void *pUser)
{
	static_cast<CHttpCurl *>(pUser)->RunLoop();
}

size_t CHttpCurl::RunningForHost(std::string_view Host) const
{
	// 活动表最多16项；完成/取消不再为主机计数重新分配字符串或节点。
	return std::count_if(m_RunningRequests.begin(), m_RunningRequests.end(), [Host](const auto &Entry) {
		return Entry.second->m_HostKey == Host;
	});
}

void CHttpCurl::CompleteRunningRequest(CURL *pHandle, CURLcode Code, CClock::time_point Now)
{
	auto RequestIt = m_RunningRequests.find(pHandle);
	dbg_assert(RequestIt != m_RunningRequests.end(), "Running handle not added to map");
	auto pRequest = std::move(RequestIt->second);
	m_RunningRequests.erase(RequestIt);
	curl_multi_remove_handle(m_pMultiH, pHandle);

	const bool Retry = !m_Shutdown && pRequest->ShouldRetryWithDoh(pHandle, Code);
	if(!Retry)
		pRequest->OnCompletionInternal(pHandle, Code);
	m_pfnEasyCleanup(pHandle);
	pRequest->CleanupDoh();

	if(!Retry)
	{
		if(pRequest->m_DohMode == CHttpRequestCurl::EDohMode::RETRY && pRequest->State() == EHttpState::DONE)
			m_aDohUntil[static_cast<size_t>(*pRequest->m_DohHost)] = Now + HTTP_DOH_MEMORY_DURATION;
		return;
	}

	pRequest->m_DohMode = CHttpRequestCurl::EDohMode::RETRY;
	pRequest->m_aErr[0] = '\0';
	if(g_Config.m_DbgHttp)
		log_debug("http", "%s host resolution failed, retrying with DNS over HTTPS", pRequest->m_HostKey.c_str());
	const EPrepareResult Result = PrepareRequest(pRequest, Now);
	if(Result == EPrepareResult::RUNNING)
		return;
	if(Result == EPrepareResult::SYSTEM_ERROR)
	{
		std::unique_lock Lock(m_Lock);
		m_State = CHttpCurl::ERROR;
	}
	pRequest->OnCompletionInternal(nullptr, Result == EPrepareResult::ABORTED ? CURLE_ABORTED_BY_CALLBACK : CURLE_FAILED_INIT);
}

void CHttpCurl::CancelAbortedRequests()
{
	for(auto It = m_RunningRequests.begin(); It != m_RunningRequests.end();)
	{
		const auto Current = It++;
		if(Current->second->IsAbortRequested())
			CompleteRunningRequest(Current->first, CURLE_ABORTED_BY_CALLBACK);
	}
}

CHttpCurl::EPrepareResult CHttpCurl::PrepareRequest(const std::shared_ptr<CHttpRequestCurl> &pRequest, CClock::time_point Now)
{
	CURL *pHandle = nullptr;
	bool Tracked = false;
	bool Added = false;
	EPrepareResult Result = EPrepareResult::LOCAL_ERROR;
	try
	{
		if(pRequest->IsAbortRequested())
		{
			pRequest->m_AbortTriggeredByProgressCallback = true;
			return EPrepareResult::ABORTED;
		}
		if(g_Config.m_DbgHttp)
			log_debug("http", "task: %s %s", CHttpRequestCurl::GetRequestType(pRequest->m_Type), pRequest->m_aUrl);
		// 重试接替刚移除的同主机句柄，沿用本次请求的调度槽位。
		if(pRequest->m_DohMode != CHttpRequestCurl::EDohMode::RETRY)
		{
			if(pRequest->ShouldSkipRequest())
				return EPrepareResult::CACHED;

			pRequest->m_HostKey = HttpUrlHost(pRequest->m_aUrl);
			if(m_RunningRequests.size() >= HTTP_MAX_CONCURRENT_REQUESTS ||
				(!pRequest->m_HostKey.empty() && RunningForHost(pRequest->m_HostKey) >= HTTP_MAX_CONCURRENT_REQUESTS_PER_HOST))
				return EPrepareResult::DEFERRED;

			if(pRequest->m_DohHost)
			{
				const auto &DohUntil = m_aDohUntil[static_cast<size_t>(*pRequest->m_DohHost)];
				if(DohUntil && Now < *DohUntil && pRequest->CanUseDoh())
					pRequest->m_DohMode = CHttpRequestCurl::EDohMode::REMEMBERED;
			}
		}

		pHandle = m_pfnEasyInit();
		if(!pHandle)
		{
			str_copy(pRequest->m_aErr, "curl_easy_init failed");
			return EPrepareResult::LOCAL_ERROR;
		}
		// 先登记再打开文件和移交multi；后续准备异常仍有稳定的请求owner。
		m_RunningRequests.emplace(pHandle, pRequest);
		Tracked = true;
		if(!pRequest->ConfigureHandle(pHandle))
		{
			str_copy(pRequest->m_aErr, "Failed to initialize request");
			Result = EPrepareResult::LOCAL_ERROR;
		}
		else
		{
			std::unique_lock WaitLock(pRequest->m_WaitMutex);
			if(curl_multi_add_handle(m_pMultiH, pHandle) == CURLM_OK)
			{
				Added = true;
				pRequest->m_State = EHttpState::RUNNING;
				return EPrepareResult::RUNNING;
			}
			log_error("http", "curl_multi_add_handle failed");
			Result = EPrepareResult::SYSTEM_ERROR;
		}
	}
	catch(...)
	{
		str_copy(pRequest->m_aErr, "Failed to prepare request");
	}
	if(Added)
		curl_multi_remove_handle(m_pMultiH, pHandle);
	if(Tracked)
		m_RunningRequests.erase(pHandle);
	if(pHandle)
	{
		m_pfnEasyCleanup(pHandle);
		pRequest->CleanupDoh();
	}
	return Result;
}

bool CHttpCurl::ProcessPendingRequests(CClock::time_point Now)
{
	dbg_assert(m_WorkRequests.empty() && m_DeferredRequests.empty(), "HTTP batch was not consumed");
	{
		std::unique_lock Lock(m_Lock);
		m_WorkRequests.splice(m_WorkRequests.end(), m_PendingRequests);
	}
	while(!m_WorkRequests.empty())
	{
		auto pRequest = m_WorkRequests.front();
		const EPrepareResult Result = PrepareRequest(pRequest, Now);
		if(Result == EPrepareResult::DEFERRED)
		{
			m_DeferredRequests.splice(m_DeferredRequests.end(), m_WorkRequests, m_WorkRequests.begin());
			continue;
		}
		if(Result == EPrepareResult::SYSTEM_ERROR)
		{
			std::unique_lock Lock(m_Lock);
			m_State = CHttpCurl::ERROR;
			return false;
		}
		m_WorkRequests.pop_front();
		// 消费者不位于准备catch中，失败不会重放完成动作。
		if(Result == EPrepareResult::CACHED)
			pRequest->PublishCompletion(EHttpState::DONE);
		else if(Result != EPrepareResult::RUNNING)
			pRequest->OnCompletionInternal(nullptr, Result == EPrepareResult::ABORTED ? CURLE_ABORTED_BY_CALLBACK : CURLE_FAILED_INIT);
	}
	if(!m_DeferredRequests.empty())
	{
		std::unique_lock Lock(m_Lock);
		// 迁移已有节点，保留旧候选优先，不为回队或错误收尾申请内存。
		m_PendingRequests.splice(m_PendingRequests.begin(), m_DeferredRequests);
	}
	return true;
}

void CHttpCurl::DrainRequests()
{
	{
		std::unique_lock Lock(m_Lock);
		m_Shutdown = true;
		m_WorkRequests.splice(m_WorkRequests.begin(), m_PendingRequests);
		m_WorkRequests.splice(m_WorkRequests.end(), m_DeferredRequests);
	}
	while(!m_WorkRequests.empty())
	{
		auto pRequest = m_WorkRequests.front();
		m_WorkRequests.pop_front();
		str_copy(pRequest->m_aErr, "Shutting down");
		pRequest->OnCompletionInternal(nullptr, CURLE_ABORTED_BY_CALLBACK);
	}
	while(!m_RunningRequests.empty())
	{
		auto It = m_RunningRequests.begin();
		str_copy(It->second->m_aErr, "Shutting down");
		CompleteRunningRequest(It->first, CURLE_ABORTED_BY_CALLBACK);
	}
}

void CHttpCurl::RunLoop()
{
	std::unique_lock Lock(m_Lock);
	if(curl_global_init(CURL_GLOBAL_DEFAULT))
	{
		log_error("http", "curl_global_init failed");
		m_State = CHttpCurl::ERROR;
		m_ConditionVariableInit.notify_all();
		return;
	}

	m_pMultiH = m_pfnMultiInit();
	if(!m_pMultiH)
	{
		m_pfnGlobalCleanup();
		log_error("http", "curl_multi_init failed");
		m_State = CHttpCurl::ERROR;
		m_ConditionVariableInit.notify_all();
		return;
	}

	// print curl version
	{
		curl_version_info_data *pVersion = curl_version_info(CURLVERSION_NOW);
		log_info("http", "libcurl version %s (compiled = " LIBCURL_VERSION ")", pVersion->version);
	}

	m_State = CHttpCurl::RUNNING;
	m_ConditionVariableInit.notify_all();
	Lock.unlock();
	m_NextTimeout = std::numeric_limits<int>::max();

	while(m_State == CHttpCurl::RUNNING)
	{
		int Events = 0;
		const CURLMcode PollCode = m_pfnMultiPoll(m_pMultiH, nullptr, 0, m_RunningRequests.empty() ? m_NextTimeout : std::min(m_NextTimeout, 100), &Events);

		// We may have been woken up for a shutdown
		if(m_Shutdown)
		{
			if(m_RunningRequests.empty() && m_PendingRequests.empty())
				break;

			auto Now = std::chrono::steady_clock::now();
			if(!m_ShutdownTime.has_value())
			{
				m_ShutdownTime = Now + m_ShutdownDelay;
				m_NextTimeout = m_ShutdownDelay.count();
			}
			else if(m_ShutdownTime < Now)
			{
				break;
			}
		}

		if(PollCode != CURLM_OK)
		{
			Lock.lock();
			log_error("http", "curl_multi_poll failed: %s", curl_multi_strerror(PollCode));
			m_State = CHttpCurl::ERROR;
			break;
		}

		const CURLMcode PerformCode = curl_multi_perform(m_pMultiH, &Events);
		if(PerformCode != CURLM_OK)
		{
			Lock.lock();
			log_error("http", "curl_multi_perform failed: %s", curl_multi_strerror(PerformCode));
			m_State = CHttpCurl::ERROR;
			break;
		}

		struct CURLMsg *pMsg;
		while(m_State == CHttpCurl::RUNNING && (pMsg = curl_multi_info_read(m_pMultiH, &Events)))
		{
			if(pMsg->msg == CURLMSG_DONE)
			{
				CompleteRunningRequest(pMsg->easy_handle, pMsg->data.result);
			}
		}

		if(m_State != CHttpCurl::RUNNING)
			break;

		// 连接建立期间也主动释放取消请求，不依赖 curl 进度回调。
		CancelAbortedRequests();

		if(!ProcessPendingRequests())
			break;
	}

	if(Lock.owns_lock())
		Lock.unlock();
	// 运行失败会停止传输，已登记的句柄仍需随请求收尾逐个释放。
	DrainRequests();
	m_pfnMultiCleanup(m_pMultiH);
	m_pMultiH = nullptr;
	m_pfnGlobalCleanup();
}

IEngineHttp *CreateEngineHttp()
{
	return new CHttpCurl;
}

#endif // !CONF_PLATFORM_EMSCRIPTEN
