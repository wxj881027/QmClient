#ifndef ENGINE_HTTP_H
#define ENGINE_HTTP_H

#include "completion_signal.h"
#include "kernel.h"

#include <base/dbg.h>
#include <base/hash_ctxt.h>
#include <base/str.h>
#include <base/types.h>

#include <engine/shared/http_range.h>
#include <engine/shared/http_response_buffer_budget.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

typedef struct _json_value json_value;
class IStorage;

enum class EHttpState
{
	ERROR = -1,
	QUEUED,
	RUNNING,
	DONE,
	ABORTED,
};

constexpr bool HttpShouldLogFailure(EHttpState State, bool AbortTriggeredByProgressCallback)
{
	return State == EHttpState::ERROR || (State == EHttpState::ABORTED && !AbortTriggeredByProgressCallback);
}

enum class EHttpDohHost
{
	DDNET,
	AXIOM,
	DDSTATS,
	NUM_HOSTS,
};

std::optional<EHttpDohHost> HttpDohFallbackHost(std::string_view Url);

enum class HTTPLOG
{
	NONE,
	FAILURE,
	ALL,
};

enum class IPRESOLVE
{
	WHATEVER,
	V4,
	V6,
};

class CTimeout
{
public:
	long m_ConnectTimeoutMs;
	long m_TimeoutMs;
	long m_LowSpeedLimit;
	long m_LowSpeedTime;
};

class IHttpRequest
{
	friend class IHttp;

public:
	IHttpRequest(const char *pUrl);
	virtual ~IHttpRequest();
	const char *Url() const { return m_aUrl; }

	void Timeout(CTimeout Timeout) { m_Timeout = Timeout; }
	long RequestTimeoutMs() const { return m_Timeout.m_TimeoutMs; }
	// Skip the download if the local file is newer or as new as the remote file.
	void MaxResponseSize(int64_t MaxResponseSize) { m_MaxResponseSize = MaxResponseSize; }
	// Run前为纯内存响应设置共享容量预算；缓冲或终态已存在时不能改记账归属。
	bool SetResponseBufferBudget(std::shared_ptr<CHttpResponseBufferBudget> pBudget) noexcept;
	// 仅取得正文前缀用于下载测速；达到上限主动结束，不落盘、不作为完整下载。
	void ResponseSample(size_t Bytes);
	void ResultResponseSample(unsigned char **ppResult, size_t *pResultLength) const;
	void ByteRange(int64_t First, int64_t Last);
	std::optional<CHttpByteRange> ResultContentRange() const;
	// 显式空代理表示强制直连；未设置才继承 curl 的环境代理。
	void Proxy(const char *pProxy)
	{
		m_ProxyConfigured = true;
		str_copy(m_aProxy, pProxy != nullptr ? pProxy : "");
	}
	const char *ProxyUrl() const { return m_aProxy; }
	void AllowInsecureProtocol(bool Allow = true) { m_AllowInsecureProtocol = Allow; }
	// 专用 CA 仅用于本次 HTTPS 请求，禁止重定向；后端无法执行时拒绝请求。
	void RequireHttpsWithCa(std::string_view Pem) { m_CustomCa.emplace(Pem); }
	void LogProgress(HTTPLOG LogProgress) { m_LogProgress = LogProgress; }
	void SkipByFileTime(bool SkipByFileTime) { m_SkipByFileTime = SkipByFileTime; }
	void IpResolve(IPRESOLVE IpResolve) { m_IpResolve = IpResolve; }
	void FailOnErrorStatus(bool FailOnErrorStatus) { m_FailOnErrorStatus = FailOnErrorStatus; }
	bool FailOnErrorStatusEnabled() const { return m_FailOnErrorStatus; }
	// 仅容忍吊销分发点缺失或离线，仍拒绝已知吊销证书；只影响 Windows Schannel 后端。
	void RevocationBestEffort(bool RevocationBestEffort = true) { m_RevocationBestEffort = RevocationBestEffort; }
	bool RevocationBestEffortEnabled() const { return m_RevocationBestEffort; }
	// Download to memory only. Get the result via `Result*`.
	void WriteToMemory();
	// Download to filesystem and memory.
	void WriteToFileAndMemory(IStorage *pStorage, const char *pDest, int StorageType);
	// Download to the filesystem only.
	void WriteToFile(IStorage *pStorage, const char *pDest, int StorageType);
	// Don't place the file in the specified location until
	// `OnValidation(true)` has been called.
	void ValidateBeforeOverwrite(bool ValidateBeforeOverwrite) { m_ValidateBeforeOverwrite = ValidateBeforeOverwrite; }
	void ExpectSha256(const SHA256_DIGEST &Sha256) { m_ExpectedSha256 = Sha256; }

	// 仅官方服务器列表允许加密 DNS 恢复，不影响其他 HTTP 请求。
	bool ServerListDnsFallback();
	bool ServerListDnsFallbackEnabled() const { return m_ServerListDnsFallback; }

	void Head();
	void Post(const unsigned char *pData, size_t DataLength);
	void PostForm(const unsigned char *pData, size_t DataLength);
	void PostJson(const char *pJson);

	virtual void Header(const char *pNameColonValue) = 0;
	void HeaderString(const char *pName, const char *pValue);
	void HeaderInt(const char *pName, int Value);

	const char *Dest() const;
	double Current() const { return m_Current.load(std::memory_order_relaxed); }
	double Size() const { return m_Size.load(std::memory_order_relaxed); }
	int Progress() const { return m_Progress.load(std::memory_order_relaxed); }
	EHttpState State() const { return m_State; }

	// 提交前由唯一生产者绑定。结果已可读时才唤醒对应消费者。
	void NotifyOnCompletion(const CCompletionSignal &Signal) { m_CompletionSignal = Signal; }
	bool Done() const
	{
		EHttpState CurrentState = State();
		return CurrentState != EHttpState::QUEUED && CurrentState != EHttpState::RUNNING;
	}
	virtual void Abort() { m_Abort = true; }
	bool IsAbortRequested() const { return m_Abort; }
	void Wait();

	/**
	 * Callback functions for handling progress of an HTTP request.
	 *
	 * @remark These callbacks may be called from a separate HTTP thread.
	 *         Make sure the implementation is thread-safe and **do not stall the thread!**
	 */
	class IProgressCallback
	{
	public:
		virtual ~IProgressCallback() = default;
		virtual void OnProgress() = 0;
		virtual void OnCompletion(EHttpState State) = 0;
	};
	void SetProgressCallback(IProgressCallback *pCallback)
	{
		m_pOwnedProgressCallback.reset();
		m_pProgressCallback = pCallback;
	}
	void SetProgressCallback(std::shared_ptr<IProgressCallback> pCallback)
	{
		m_pOwnedProgressCallback = std::move(pCallback);
		m_pProgressCallback = m_pOwnedProgressCallback.get();
	}

	// If `ValidateBeforeOverwrite` is set, this needs to be called after
	// validating that the downloaded file has the correct format.
	//
	// If called with `true`, it'll place the downloaded file at the final
	// destination, if called with `false`, it'll instead delete the
	// temporary downloaded file.
	void OnValidation(bool Success) noexcept;

	void Result(unsigned char **ppResult, size_t *pResultLength) const;
	json_value *ResultJson() const;
	const SHA256_DIGEST &ResultSha256() const;

	int StatusCode() const;
	// 请求完成后可读取失败响应的状态码；无 HTTP 响应时为零。
	int CompletedStatusCode() const;
	bool CompletedUsedProxy() const
	{
		dbg_assert(Done(), "HTTP request not completed");
		return m_ResultUsedProxy;
	}
	std::optional<int64_t> ResultAgeSeconds() const;
	std::optional<int64_t> ResultLastModified() const;
	std::optional<int64_t> ResultRetryAfterSeconds() const { return m_ResultRetryAfterSeconds; }

protected:
	static const char *const USER_AGENT_STRING;
	enum class REQUEST
	{
		GET,
		HEAD,
		POST,
		POST_FORM,
		POST_JSON,
	};
	static const char *GetRequestType(REQUEST Type);
	void SetPostBody(REQUEST Type, const unsigned char *pData, size_t DataLength);

	// Request
	char m_aUrl[2048] = "";
	char m_aProxy[256] = "";
	bool m_ProxyConfigured = false;
	REQUEST m_Type = REQUEST::GET;
	unsigned char *m_pBody = nullptr;
	size_t m_BodyLength = 0;

	// Settings
	CTimeout m_Timeout = CTimeout{0, 0, 0, 0};
	int64_t m_MaxResponseSize = -1;
	size_t m_ResponseSampleSize = 0;
	std::optional<CHttpByteRange> m_ByteRange;
	std::optional<CHttpByteRange> m_ResultContentRange;
	bool m_ResponseSampleComplete = false;
	HTTPLOG m_LogProgress = HTTPLOG::ALL;
	bool m_SkipByFileTime = true;
	IPRESOLVE m_IpResolve = IPRESOLVE::WHATEVER;
	bool m_FailOnErrorStatus = true;
	bool m_AllowInsecureProtocol = false;
	std::optional<std::string> m_CustomCa;
	bool m_RevocationBestEffort = false;
	bool m_ServerListDnsFallback = false;
	bool m_ValidateBeforeOverwrite = false;
	std::optional<SHA256_DIGEST> m_ExpectedSha256 = std::nullopt;
	int64_t m_IfModifiedSince = -1;

	// Result
	std::optional<SHA256_DIGEST> m_ActualSha256 = std::nullopt;
	SHA256_CTX m_ActualSha256Ctx;
	uint64_t m_ResponseLength = 0;
	bool m_ResponseFailed = false;
	bool m_ProgressCallbackFailed = false;
	int m_StatusCode = 0;
	std::optional<int64_t> m_ResultAge = std::nullopt;
	std::optional<std::chrono::nanoseconds> m_ResultHeadersReceivedAt;
	std::optional<int64_t> m_ResultDate = std::nullopt;
	std::optional<int64_t> m_ResultLastModified = std::nullopt;
	std::optional<int64_t> m_ResultRetryAfterSeconds = std::nullopt;
	bool m_ResultUsedProxy = false;

	bool m_WriteToMemory = true;
	bool m_WriteToFile = false;

	// If `m_WriteToMemory` is true.
	size_t m_BufferSize = 0;
	unsigned char *m_pBuffer = nullptr;
	std::shared_ptr<CHttpResponseBufferBudget> m_pResponseBufferBudget;

	// If `m_WriteToFile` is true.
	IOHANDLE m_File = nullptr;
	char m_aDestAbsoluteTmp[IO_MAX_PATH_LENGTH] = "";
	char m_aDestAbsolute[IO_MAX_PATH_LENGTH] = "";
	char m_aDest[IO_MAX_PATH_LENGTH] = "";

	// Progress
	std::atomic<double> m_Size = 0.0;
	std::atomic<double> m_Current = 0.0;
	std::atomic<int> m_Progress = 0;
	CCompletionSignal m_CompletionSignal;
	std::atomic<EHttpState> m_State = EHttpState::QUEUED;
	std::atomic<bool> m_Abort = false;
	std::atomic<bool> m_AbortTriggeredByProgressCallback = false;
	IProgressCallback *m_pProgressCallback = nullptr;
	std::shared_ptr<IProgressCallback> m_pOwnedProgressCallback;

	std::mutex m_WaitMutex;
	std::condition_variable m_WaitCondition;

	bool ShouldSkipRequest();
	// Abort the request with an error if `BeforeInit()` returns false.
	bool BeforeInit();
	// 返回内存由请求用free接管；分配失败必须返回nullptr，不抛异常。
	virtual void *AllocateRequestBody(size_t Size) noexcept;
	// 扩容失败必须保留旧缓冲；成功返回的内存须兼容 free。
	virtual void *ReallocateResponseBuffer(size_t Size) noexcept;
	// 文件边界：关闭总是消费句柄，读取返回的非空缓冲由请求用 free 接管。
	virtual int CloseResponseFile(IOHANDLE File) noexcept;
	virtual int RenameResponseFile(bool AllowDestinationRemoval);
	virtual int RemoveResponseFile();
	virtual bool ReadResponseFile(void **ppResult, unsigned *pLength);
	void RemoveResponseFileBestEffort() noexcept;

	// Abort the request if `OnData()` returns something other than
	// `DataSize`.
	[[nodiscard]] size_t OnData(const char *pData, size_t DataSize);
	void OnCompletionInternal(EHttpState State);
	// 回调失败也必须发布终态并唤醒等待者，不重复执行已部分完成的消费者。
	void PublishCompletion(EHttpState State);
	bool PublishProgress();
};

std::unique_ptr<IHttpRequest> CreateHttpRequest(const char *pUrl);

inline std::unique_ptr<IHttpRequest> HttpHead(const char *pUrl)
{
	std::unique_ptr<IHttpRequest> pResult = CreateHttpRequest(pUrl);
	pResult->Head();
	return pResult;
}

inline std::unique_ptr<IHttpRequest> HttpGet(const char *pUrl)
{
	return CreateHttpRequest(pUrl);
}

inline std::unique_ptr<IHttpRequest> HttpGetFile(const char *pUrl, IStorage *pStorage, const char *pOutputFile, int StorageType)
{
	std::unique_ptr<IHttpRequest> pResult = HttpGet(pUrl);
	pResult->WriteToFile(pStorage, pOutputFile, StorageType);
	pResult->Timeout(CTimeout{4000, 0, 500, 5});
	return pResult;
}

inline std::unique_ptr<IHttpRequest> HttpGetBoth(const char *pUrl, IStorage *pStorage, const char *pOutputFile, int StorageType)
{
	std::unique_ptr<IHttpRequest> pResult = HttpGet(pUrl);
	pResult->WriteToFileAndMemory(pStorage, pOutputFile, StorageType);
	pResult->Timeout(CTimeout{4000, 0, 500, 5});
	return pResult;
}

inline std::unique_ptr<IHttpRequest> HttpPost(const char *pUrl, const unsigned char *pData, size_t DataLength)
{
	std::unique_ptr<IHttpRequest> pResult = CreateHttpRequest(pUrl);
	pResult->Post(pData, DataLength);
	pResult->Timeout(CTimeout{4000, 15000, 500, 5});
	return pResult;
}

inline std::unique_ptr<IHttpRequest> HttpPostJson(const char *pUrl, const char *pJson)
{
	std::unique_ptr<IHttpRequest> pResult = CreateHttpRequest(pUrl);
	pResult->PostJson(pJson);
	pResult->Timeout(CTimeout{4000, 15000, 500, 5});
	return pResult;
}

void EscapeUrl(char *pBuf, size_t Size, const char *pStr);

template<size_t Size>
void EscapeUrl(char (&aBuf)[Size], const char *pStr)
{
	EscapeUrl(aBuf, Size, pStr);
}

class IHttp : public IInterface
{
	MACRO_INTERFACE("http")

public:
	virtual void Run(std::shared_ptr<IHttpRequest> pRequest) = 0;

	virtual bool HasIpresolveBug() const = 0;
};

class IEngineHttp : public IHttp
{
	MACRO_INTERFACE("enginehttp")

public:
	virtual bool Init(std::chrono::milliseconds ShutdownDelay) = 0;
	void Shutdown() override = 0;
};

IEngineHttp *CreateEngineHttp();

#endif
