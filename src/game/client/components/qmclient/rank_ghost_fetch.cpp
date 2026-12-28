/* Copyright © 2026 BestProject Team */
// Rank 1 回放的拉取阶段：清单请求、demo 下载与下载后校验。
// 与集合查询、缓存加载、查看模式分开，网络与文件校验只在这里维护。

#include "rank_ghost_fetch.h"

#include "rank_demo_cache.h"
#include "rank_demo_manifest.h"
#include "rank_ghost.h"

#include <base/hash.h>
#include <base/log.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/engine.h>
#include <engine/http_response_validation.h>
#include <engine/shared/config.h>
#include <engine/shared/demo_output.h>
#include <engine/shared/jobs.h>
#include <engine/shared/qm_rank_ghost.h>
#include <engine/storage.h>

#include <game/client/QmUi/QmToast.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using qmclient::rank_demo::FindBrowserDownloadedDemo;
using rank_ghost_fetch::ValidateOrUnpackDemo;

namespace
{
	constexpr size_t MAX_MANIFEST_BYTES = 16 * 1024 * 1024;
	constexpr size_t MAX_MANIFEST_META_BYTES = 256;
	constexpr const char *USER_AGENT = "QmClient (https://github.com/wxj881027/QmClient)";
	constexpr const char *MANIFEST_META_PREFIX = "QMWM1";

	bool ParseManifestMeta(const unsigned char *pData, size_t Size, int64_t &LastModified, SHA256_DIGEST &Sha256)
	try
	{
		if(pData == nullptr || Size == 0 || Size > MAX_MANIFEST_META_BYTES)
			return false;
		const std::string Text(reinterpret_cast<const char *>(pData), Size);
		char aPrefix[16] = "";
		long long ParsedLastModified = -1;
		char aHash[SHA256_MAXSTRSIZE] = "";
		if(std::sscanf(Text.c_str(), "%15s %lld %64s", aPrefix, &ParsedLastModified, aHash) != 3)
			return false;
		if(str_comp(aPrefix, MANIFEST_META_PREFIX) != 0 || ParsedLastModified < 0)
			return false;
		if(sha256_from_str(&Sha256, aHash) != 0)
			return false;
		LastModified = static_cast<int64_t>(ParsedLastModified);
		return true;
	}
	catch(...)
	{
		return false;
	}
} // namespace

// 清单响应可能超过 3MB（1 万条记录），解析放到后台任务；主线程只接收完整结果并决定发布缓存。
class CQmRankManifestParseJob final : public IJob
{
	std::shared_ptr<IHttpRequest> m_pRequest;
	std::vector<qmclient::rank_demo::SEntry> m_vEntries;
	bool m_Parsed = false;

	void Run() override
	{
		unsigned char *pData = nullptr;
		size_t DataSize = 0;
		if(m_pRequest)
			m_pRequest->Result(&pData, &DataSize);
		try
		{
			m_Parsed = qmclient::rank_demo::ParseManifest(pData, DataSize, m_vEntries);
		}
		catch(...)
		{
			m_Parsed = false;
			m_vEntries.clear();
		}
	}

public:
	explicit CQmRankManifestParseJob(std::shared_ptr<IHttpRequest> pRequest) :
		m_pRequest(std::move(pRequest))
	{
		Abortable(true);
	}

	bool Parsed() const { return m_Parsed; }
	std::vector<qmclient::rank_demo::SEntry> TakeEntries() { return std::move(m_vEntries); }
	std::shared_ptr<IHttpRequest> TakeRequest() { return std::move(m_pRequest); }
};

// 磁盘缓存（watchable.jsonl + 元数据）在后台读取和解析，命中后立即可查；
// 元数据里的 sha256 必须与正文一致，否则 Last-Modified 不被信任，回退到完整 GET。
class CQmRankManifestLoadJob final : public IJob
{
	char m_aPath[IO_MAX_PATH_LENGTH] = "";
	char m_aMetaPath[IO_MAX_PATH_LENGTH] = "";
	std::vector<qmclient::rank_demo::SEntry> m_vEntries;
	bool m_Parsed = false;
	SHA256_DIGEST m_Sha256{};
	bool m_HasSha256 = false;
	int64_t m_RemoteLastModified = 0;
	bool m_HasRemoteLastModified = false;

	static bool ReadWholeFile(const char *pPath, size_t MaxBytes, std::vector<unsigned char> &Out)
	{
		if(pPath == nullptr || pPath[0] == '\0')
			return false;
		std::unique_ptr<void, decltype(&io_close)> pFile(io_open(pPath, IOFLAG_READ), io_close);
		if(!pFile)
			return false;
		const int64_t Length = io_length(pFile.get());
		if(Length <= 0 || Length > static_cast<int64_t>(MaxBytes))
			return false;
		Out.resize(static_cast<size_t>(Length));
		return io_read(pFile.get(), Out.data(), Out.size()) == Out.size();
	}

	void Run() override
	{
		if(State() == STATE_ABORTED)
			return;
		std::vector<unsigned char> Data;
		if(!ReadWholeFile(m_aPath, MAX_MANIFEST_BYTES, Data))
			return;
		try
		{
			if(!qmclient::rank_demo::ParseManifest(Data.data(), Data.size(), m_vEntries))
			{
				m_vEntries.clear();
				return;
			}
		}
		catch(...)
		{
			m_vEntries.clear();
			return;
		}
		m_Sha256 = sha256(Data.data(), Data.size());
		m_HasSha256 = true;
		m_Parsed = true;

		std::vector<unsigned char> Meta;
		if(!ReadWholeFile(m_aMetaPath, MAX_MANIFEST_META_BYTES, Meta))
			return;
		int64_t LastModified = 0;
		SHA256_DIGEST MetaSha256{};
		if(!ParseManifestMeta(Meta.data(), Meta.size(), LastModified, MetaSha256))
			return;
		if(MetaSha256 == m_Sha256 && LastModified > 0)
		{
			m_RemoteLastModified = LastModified;
			m_HasRemoteLastModified = true;
		}
	}

public:
	CQmRankManifestLoadJob(const char *pPath, const char *pMetaPath)
	{
		Abortable(true);
		str_copy(m_aPath, pPath);
		str_copy(m_aMetaPath, pMetaPath);
	}

	bool Parsed() const { return m_Parsed; }
	bool HasSha256() const { return m_HasSha256; }
	SHA256_DIGEST Sha256() const { return m_Sha256; }
	int64_t RemoteLastModified() const { return m_RemoteLastModified; }
	bool HasRemoteLastModified() const { return m_HasRemoteLastModified; }
	std::vector<qmclient::rank_demo::SEntry> TakeEntries() { return std::move(m_vEntries); }
};

// 下载文件的解压/时间线校验可能读几十 MB 并同步扫描 demo；放到后台任务，
// 主线程只做最终重命名。任务被取消时由析构清理尚未接管的临时候选文件。
class CQmRankDemoValidateJob final : public IJob
{
	IStorage *m_pStorage;
	char m_aPath[IO_MAX_PATH_LENGTH] = "";
	bool m_Valid = false;
	bool m_Cleanup = true;

	void Run() override
	{
		if(State() == STATE_ABORTED)
			return;
		try
		{
			m_Valid = rank_ghost_fetch::ValidateOrUnpackDemo(m_pStorage, m_aPath);
		}
		catch(...)
		{
			m_Valid = false;
		}
	}

public:
	CQmRankDemoValidateJob(IStorage *pStorage, const char *pPath) :
		m_pStorage(pStorage)
	{
		Abortable(true);
		str_copy(m_aPath, pPath);
	}

	~CQmRankDemoValidateJob() override
	{
		if(m_Cleanup && m_aPath[0] != '\0')
		{
			try
			{
				m_pStorage->RemoveFile(m_aPath, IStorage::TYPE_SAVE);
			}
			catch(...)
			{
			}
		}
	}

	bool Valid() const { return m_Valid; }
	std::string TakeCandidate()
	{
		m_Cleanup = false;
		return m_aPath;
	}
};

namespace
{
	constexpr size_t MAX_DEMO_BYTES = 128 * 1024 * 1024;
	constexpr size_t MAX_UNPACKED_DEMO_BYTES = 256 * 1024 * 1024;

	template<typename TWrite, typename TValidate>
	bool WriteRankCache(IStorage &Storage, const char *pPath, const TWrite &Write, const TValidate &Validate)
	try
	{
		demo_output::CTransaction Transaction;
		if(!Transaction.Prepare(Storage, pPath))
			return false;
		std::unique_ptr<void, decltype(&io_close)> pFile(io_open(Transaction.Filename(), IOFLAG_WRITE), io_close);
		if(!pFile)
			return false;
		const bool Written = Write(pFile.get()) && io_flush(pFile.get()) == 0 && io_error(pFile.get()) == 0;
		const bool Closed = io_close(pFile.release()) == 0;
		return Written && Closed && Validate(Transaction.Filename()) && Transaction.Publish();
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
	catch(const std::length_error &)
	{
		return false;
	}
	catch(const std::filesystem::filesystem_error &)
	{
		return false;
	}

	// 流式复制浏览器里的回放，保留源文件；失败时上层继续走下载。
	bool CopyStorageFile(IStorage *pStorage, const char *pFrom, const char *pTo)
	try
	{
		if(str_comp(pFrom, pTo) == 0)
			return false;
		std::string From;
		if(!demo_output::Resolve(*pStorage, pFrom, From))
			return false;
		std::unique_ptr<void, decltype(&io_close)> pInput(io_open_read_regular_checked(From.c_str(), nullptr), io_close);
		if(!pInput)
			return false;
		const int64_t Length = io_length(pInput.get());
		if(Length <= 0 || Length > static_cast<int64_t>(MAX_UNPACKED_DEMO_BYTES))
			return false;

		constexpr unsigned BUFFER_SIZE = 4 * 1024 * 1024;
		const std::unique_ptr<unsigned char[]> pBuffer(new(std::nothrow) unsigned char[BUFFER_SIZE]);
		if(!pBuffer)
			return false;
		return WriteRankCache(*pStorage, pTo, [&](IOHANDLE Output) {
			for(int64_t Remaining = Length; Remaining > 0;)
			{
				const auto Bytes = static_cast<unsigned>(std::min<int64_t>(Remaining, BUFFER_SIZE));
				if(io_read(pInput.get(), pBuffer.get(), Bytes) != Bytes || io_write(Output, pBuffer.get(), Bytes) != Bytes)
					return false;
				Remaining -= Bytes;
			}
			unsigned char Extra;
			if(io_read(pInput.get(), &Extra, 1) != 0 || io_error(pInput.get()) != 0)
				return false;
			return io_close(pInput.release()) == 0; }, [](const char *) { return true; });
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
	catch(const std::length_error &)
	{
		return false;
	}
	catch(const std::filesystem::filesystem_error &)
	{
		return false;
	}

	// 记录远端 Last-Modified 与正文 sha256；写入失败只影响下次校验收敛，缓存正文仍可复用。
	bool WriteManifestMeta(IStorage &Storage, int64_t LastModified, const SHA256_DIGEST &Sha256)
	{
		char aHash[SHA256_MAXSTRSIZE];
		sha256_str(Sha256, aHash, sizeof(aHash));
		char aLine[160];
		const int Length = str_format(aLine, sizeof(aLine), "%s %lld %s\n",
			MANIFEST_META_PREFIX, static_cast<long long>(LastModified), aHash);
		if(Length <= 0 || static_cast<size_t>(Length) >= sizeof(aLine))
			return false;
		return WriteRankCache(Storage, qm_storage::WATCHABLE_MANIFEST_META_FILE, [&](IOHANDLE Output) {
			return io_write(Output, aLine, Length) == Length;
		}, [](const char *) { return true; });
	}

} // namespace

bool rank_ghost_fetch::ValidateOrUnpackDemo(IStorage *pStorage, const char *pStoragePath)
try
{
	std::string Absolute;
	if(!demo_output::Resolve(*pStorage, pStoragePath, Absolute))
		return false;
	char aError[256];
	if(qm_rank_demo_validate_or_unpack(Absolute.c_str(), aError, sizeof(aError)))
		return true;
	log_debug("rank_ghost", "demo validation failed: %s", aError);
	return false;
}
catch(...)
{
	return false;
}

void CRankGhost::StartManifestRefresh(bool PreferHead)
{
	if(Http() == nullptr)
	{
		m_ManifestFailed = true;
		m_ManifestFailedAt = time_get();
		if(m_ManifestLoaded)
			log_error("rank_ghost", "HTTP is not available; reusing cached manifest");
		else
			Fail(Localize("HTTP is not available"), Localize("Rank ghost: HTTP is not available"));
		return;
	}

	if(PreferHead && m_ManifestLoaded && m_ManifestHasRemoteLastModified)
	{
		m_pManifestHeadRequest = HttpHead(MANIFEST_URL);
		m_pManifestHeadRequest->Timeout(CTimeout{5000, 15000, 200, 3});
		m_pManifestHeadRequest->LogProgress(HTTPLOG::FAILURE);
		m_pManifestHeadRequest->FailOnErrorStatus(false);
		m_pManifestHeadRequest->HeaderString("User-Agent", USER_AGENT);
		Http()->Run(m_pManifestHeadRequest);
		log_info("rank_ghost", "checking manifest last-modified");
		return;
	}
	StartManifestGet();
}

void CRankGhost::StartManifestGet()
{
	if(Http() == nullptr)
	{
		m_ManifestFailed = true;
		m_ManifestFailedAt = time_get();
		if(m_ManifestLoaded)
			log_error("rank_ghost", "HTTP is not available; reusing cached manifest");
		else
			Fail(Localize("HTTP is not available"), Localize("Rank ghost: HTTP is not available"));
		return;
	}

	// 直接写入磁盘缓存，但 ValidateBeforeOverwrite 保证解析成功前不会覆盖旧缓存。
	m_pManifestRequest = HttpGetBoth(MANIFEST_URL, Storage(), qm_storage::WATCHABLE_MANIFEST_CACHE_FILE, IStorage::TYPE_SAVE);
	m_pManifestRequest->SkipByFileTime(false);
	m_pManifestRequest->ValidateBeforeOverwrite(true);
	m_pManifestRequest->MaxResponseSize(MAX_MANIFEST_BYTES);
	m_pManifestRequest->Timeout(CTimeout{5000, 30000, 100, 5});
	m_pManifestRequest->LogProgress(HTTPLOG::FAILURE);
	m_pManifestRequest->FailOnErrorStatus(false);
	m_pManifestRequest->HeaderString("User-Agent", USER_AGENT);
	Http()->Run(m_pManifestRequest);
	log_info("rank_ghost", "downloading manifest from '%s'", MANIFEST_URL);
	if(!m_ManifestLoaded)
		Echo(Localize("Rank ghost: fetching the replay list ..."));
}

bool CRankGhost::StartManifestCacheLoad()
{
	if(Storage() == nullptr)
		return false;
	if(!Storage()->FileExists(qm_storage::WATCHABLE_MANIFEST_CACHE_FILE, IStorage::TYPE_SAVE))
		return false;

	char aPath[IO_MAX_PATH_LENGTH];
	char aMetaPath[IO_MAX_PATH_LENGTH];
	Storage()->GetCompletePath(IStorage::TYPE_SAVE, qm_storage::WATCHABLE_MANIFEST_CACHE_FILE, aPath, sizeof(aPath));
	Storage()->GetCompletePath(IStorage::TYPE_SAVE, qm_storage::WATCHABLE_MANIFEST_META_FILE, aMetaPath, sizeof(aMetaPath));
	if(aPath[0] == '\0')
		return false;

	try
	{
		auto pJob = std::make_shared<CQmRankManifestLoadJob>(aPath, aMetaPath);
		if(!Engine()->TryAddJob(pJob))
			return false;
		m_pManifestLoadJob = pJob;
		log_info("rank_ghost", "loading manifest from disk cache");
		return true;
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
}

void CRankGhost::CancelManifestIO()
{
	if(m_pManifestLoadJob)
	{
		m_pManifestLoadJob->Abort();
		m_pManifestLoadJob.reset();
	}
	if(m_pManifestHeadRequest)
	{
		m_pManifestHeadRequest->Abort();
		m_pManifestHeadRequest.reset();
	}
	if(m_pManifestRequest)
	{
		m_pManifestRequest->Abort();
		m_pManifestRequest.reset();
	}
	if(m_pManifestParseJob)
	{
		m_pManifestParseJob->Abort();
		m_pManifestParseJob.reset();
	}
}

bool CRankGhost::ManifestIOInProgress() const
{
	return m_pManifestLoadJob != nullptr || m_pManifestHeadRequest != nullptr ||
	       m_pManifestRequest != nullptr || m_pManifestParseJob != nullptr;
}

void CRankGhost::UpdateManifest()
{
	if(m_pManifestLoadJob)
	{
		if(!m_pManifestLoadJob->Finished())
			return;
		auto pJob = std::static_pointer_cast<CQmRankManifestLoadJob>(m_pManifestLoadJob);
		m_pManifestLoadJob.reset();
		if(pJob->State() != IJob::STATE_DONE || !pJob->Parsed())
		{
			// 缓存损坏/读盘失败不阻塞页面：下一次 EnsureManifest 会走完整 GET。
			log_info("rank_ghost", "manifest disk cache unreadable; falling back to network");
			return;
		}
		m_vEntries = pJob->TakeEntries();
		m_ManifestLoaded = true;
		m_ManifestFailed = false;
		m_ManifestFailedAt = 0;
		// 磁盘缓存只负责立即可查，下一次 EnsureManifest 立即在后台做 HEAD/GET 校验。
		m_ManifestLoadedAt = 0;
		m_ManifestSha256 = pJob->Sha256();
		m_ManifestHasSha256 = pJob->HasSha256();
		m_ManifestRemoteLastModified = pJob->RemoteLastModified();
		m_ManifestHasRemoteLastModified = pJob->HasRemoteLastModified();
		EnsureFolders(Storage());
		qmclient::rank_ghost::CleanupLegacyGhosts(*Storage(), LEGACY_GHOST_DIR);
		log_info("rank_ghost", "manifest loaded from disk cache: %d entries (last-modified=%lld)",
			(int)m_vEntries.size(), (long long)m_ManifestRemoteLastModified);
		return;
	}

	if(m_pManifestHeadRequest)
	{
		if(!m_pManifestHeadRequest->Done())
			return;
		auto pRequest = std::move(m_pManifestHeadRequest);
		if(pRequest->State() != EHttpState::DONE)
		{
			m_ManifestFailed = true;
			m_ManifestFailedAt = time_get();
			log_info("rank_ghost", "manifest check failed; reusing cached manifest");
			return;
		}
		const int Status = pRequest->StatusCode();
		if(Status == 405 || Status == 501)
		{
			log_info("rank_ghost", "manifest HEAD not supported (status %d); falling back to GET", Status);
			StartManifestGet();
			return;
		}
		if(Status != 200)
		{
			m_ManifestFailed = true;
			m_ManifestFailedAt = time_get();
			log_info("rank_ghost", "manifest check failed (status %d); reusing cached manifest", Status);
			return;
		}
		const auto RemoteLastModified = pRequest->ResultLastModified();
		if(m_ManifestHasRemoteLastModified && RemoteLastModified && *RemoteLastModified == m_ManifestRemoteLastModified)
		{
			m_ManifestLoadedAt = time_get();
			m_ManifestFailed = false;
			m_ManifestFailedAt = 0;
			log_info("rank_ghost", "manifest unchanged (last-modified=%lld), reusing disk cache",
				(long long)m_ManifestRemoteLastModified);
			return;
		}
		log_info("rank_ghost", "manifest changed (last-modified %lld -> %lld), downloading",
			(long long)m_ManifestRemoteLastModified,
			(long long)RemoteLastModified.value_or(0));
		StartManifestGet();
		return;
	}

	if(m_pManifestParseJob)
	{
		if(!m_pManifestParseJob->Finished())
			return;
		auto pJob = std::static_pointer_cast<CQmRankManifestParseJob>(m_pManifestParseJob);
		m_pManifestParseJob.reset();
		std::shared_ptr<IHttpRequest> pRequest = pJob->TakeRequest();
		std::vector<SEntry> vEntries = pJob->TakeEntries();
		if(pJob->State() != IJob::STATE_DONE || !pJob->Parsed() || !pRequest)
		{
			// 未 Commit 的请求析构时会删除临时文件，旧磁盘缓存保持不变。
			m_ManifestFailed = true;
			m_ManifestFailedAt = time_get();
			log_error("rank_ghost", "manifest parse failed; %s", m_ManifestLoaded ? "reusing cached manifest" : "no cache available");
			if(!m_ManifestLoaded)
				Fail(Localize("The replay list is empty or malformed"), Localize("Rank ghost: the replay list is empty or malformed"));
			return;
		}

		const SHA256_DIGEST Sha256 = pRequest->ResultSha256();
		const auto RemoteLastModified = pRequest->ResultLastModified();
		CHttpResponseValidation Validation(*pRequest);
		const bool Committed = Validation.Commit();
		if(!Committed)
			log_error("rank_ghost", "failed to publish manifest disk cache");
		pRequest.reset();

		m_vEntries = std::move(vEntries);
		m_ManifestLoaded = true;
		m_ManifestFailed = false;
		m_ManifestFailedAt = 0;
		m_ManifestLoadedAt = time_get();
		m_ManifestSha256 = Sha256;
		m_ManifestHasSha256 = true;
		m_ManifestRemoteLastModified = RemoteLastModified.value_or(0);
		m_ManifestHasRemoteLastModified = m_ManifestRemoteLastModified > 0;
		if(Committed)
		{
			if(!WriteManifestMeta(*Storage(), m_ManifestRemoteLastModified, m_ManifestSha256))
				log_error("rank_ghost", "failed to write manifest cache metadata");
		}
		EnsureFolders(Storage());
		qmclient::rank_ghost::CleanupLegacyGhosts(*Storage(), LEGACY_GHOST_DIR);
		log_info("rank_ghost", "manifest updated: %d entries (last-modified=%lld)",
			(int)m_vEntries.size(), (long long)m_ManifestRemoteLastModified);
		return;
	}

	if(!m_pManifestRequest)
		return;
	if(!m_pManifestRequest->Done())
		return;

	auto pRequest = std::move(m_pManifestRequest);
	const bool Ok = pRequest->State() == EHttpState::DONE && pRequest->StatusCode() == 200;
	unsigned char *pResult = nullptr;
	size_t ResultLength = 0;
	if(Ok)
		pRequest->Result(&pResult, &ResultLength);
	if(!Ok || pResult == nullptr || ResultLength == 0)
	{
		m_ManifestFailed = true;
		m_ManifestFailedAt = time_get();
		log_error("rank_ghost", "failed to fetch manifest; %s", m_ManifestLoaded ? "reusing cached manifest" : "no cache available");
		if(!m_ManifestLoaded)
			Fail(Localize("Failed to fetch the replay list"), Localize("Rank ghost: failed to fetch the replay list"));
		return;
	}

	const SHA256_DIGEST Sha256 = pRequest->ResultSha256();
	if(m_ManifestLoaded && m_ManifestHasSha256 && Sha256 == m_ManifestSha256)
	{
		// 正文 sha256 一致：无需重新解析，提交临时文件更新缓存与远端校验信息。
		const auto RemoteLastModified = pRequest->ResultLastModified();
		CHttpResponseValidation Validation(*pRequest);
		const bool Committed = Validation.Commit();
		if(!Committed)
			log_error("rank_ghost", "failed to publish manifest disk cache");
		pRequest.reset();

		m_ManifestLoadedAt = time_get();
		m_ManifestFailed = false;
		m_ManifestFailedAt = 0;
		m_ManifestRemoteLastModified = RemoteLastModified.value_or(0);
		m_ManifestHasRemoteLastModified = m_ManifestRemoteLastModified > 0;
		if(!WriteManifestMeta(*Storage(), m_ManifestRemoteLastModified, m_ManifestSha256))
			log_error("rank_ghost", "failed to write manifest cache metadata");
		log_info("rank_ghost", "manifest content unchanged (sha256 match), reusing cached entries");
		return;
	}

	std::shared_ptr<CQmRankManifestParseJob> pJob;
	try
	{
		pJob = std::make_shared<CQmRankManifestParseJob>(std::move(pRequest));
	}
	catch(const std::bad_alloc &)
	{
		m_ManifestFailed = true;
		m_ManifestFailedAt = time_get();
		if(!m_ManifestLoaded)
			Fail(Localize("The replay list is empty or malformed"), Localize("Rank ghost: the replay list is empty or malformed"));
		return;
	}
	if(!Engine()->TryAddJob(pJob))
	{
		m_ManifestFailed = true;
		m_ManifestFailedAt = time_get();
		if(!m_ManifestLoaded)
			Fail(Localize("The replay list is empty or malformed"), Localize("Rank ghost: the replay list is empty or malformed"));
		return;
	}
	m_pManifestParseJob = pJob;
}

void CRankGhost::StartDemoFetch()
{
	if(Http() == nullptr)
	{
		Fail(Localize("HTTP is not available"), Localize("Rank ghost: HTTP is not available"));
		return;
	}
	static std::atomic<uint64_t> s_NextCandidate{0};
	char aCandidate[IO_MAX_PATH_LENGTH];
	const int CandidateLength = std::snprintf(aCandidate, sizeof(aCandidate), "%s/.r%x-%llx",
		DEMO_CACHE_DIR, static_cast<unsigned>(pid()), static_cast<unsigned long long>(s_NextCandidate.fetch_add(1, std::memory_order_relaxed)));
	if(CandidateLength < 0 || static_cast<size_t>(CandidateLength) >= sizeof(aCandidate))
	{
		Fail(Localize("Failed to download the rank 1 demo"), Localize("Rank ghost: failed to download the replay"));
		return;
	}

	// QmClient：demo 浏览器目录已有同一场次回放时复用，避免重复下载。
	// 无论下载还是影子转换都复制到自己的缓存路径，页面状态才有可观察的文件。
	char aBrowserDemo[IO_MAX_PATH_LENGTH];
	if(FindBrowserDownloadedDemo(Storage(), g_Config, m_ActiveEntry, aBrowserDemo, sizeof(aBrowserDemo)))
	{
		if(CopyStorageFile(Storage(), aBrowserDemo, aCandidate))
		{
			log_info("rank_ghost", "reusing demo downloaded by demo browser: '%s'", aBrowserDemo);
			FinishDemoFetch(aCandidate);
			return;
		}
		log_info("rank_ghost", "failed to reuse demo '%s', falling back to download", aBrowserDemo);
	}

	char aUrl[1024];
	str_format(aUrl, sizeof(aUrl), "%s/%s", DEMO_URL_PREFIX, m_ActiveEntry.m_Demo.c_str());

	std::string AbsoluteCandidate;
	if(!demo_output::Resolve(*Storage(), aCandidate, AbsoluteCandidate) ||
		AbsoluteCandidate.size() + 16 >= IO_MAX_PATH_LENGTH)
	{
		Fail(Localize("Failed to download the rank 1 demo"), Localize("Rank ghost: failed to download the replay"));
		return;
	}
	m_pDemoRequest = HttpGetFile(aUrl, Storage(), aCandidate, IStorage::TYPE_SAVE);
	m_pDemoRequest->SkipByFileTime(false);
	m_pDemoRequest->ValidateBeforeOverwrite(true);
	m_pDemoRequest->MaxResponseSize(MAX_DEMO_BYTES);
	m_pDemoRequest->Timeout(CTimeout{5000, 120000, 200, 10});
	m_pDemoRequest->LogProgress(HTTPLOG::FAILURE);
	m_pDemoRequest->FailOnErrorStatus(false);
	m_pDemoRequest->HeaderString("User-Agent", USER_AGENT);
	Http()->Run(m_pDemoRequest);

	m_Stage = EStage::FETCH_DEMO;
	log_info("rank_ghost", "downloading demo from '%s'", aUrl);
	if(m_PendingMode == EPendingMode::DEMO_ONLY)
		qm_ui::Toast(EQmToastKind::INFO, Localize("Downloading rank 1 demo"));
	else
		Echo(Localize("Rank ghost: downloading the replay ..."));
}

bool CRankGhost::BeginDemoDownloadValidate(SDemoDownloadTask &Task, const char *pCandidate)
{
	if(pCandidate == nullptr || pCandidate[0] == '\0')
		return false;
	try
	{
		auto pJob = std::make_shared<CQmRankDemoValidateJob>(Storage(), pCandidate);
		if(!Engine()->TryAddJob(pJob))
			return false;
		Task.m_pRequest.reset();
		Task.m_pValidateJob = pJob;
		str_copy(Task.m_aCandidatePath, pCandidate);
		Task.m_Phase = SDemoDownloadTask::EPhase::VALIDATING;
		return true;
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
}

bool CRankGhost::StartDemoDownloadTask(SDemoDownloadTask &Task)
{
	if(Http() == nullptr)
	{
		const char *pMessage = Localize("Rank ghost: HTTP is not available");
		Echo(pMessage);
		qm_ui::Toast(EQmToastKind::FAILED, pMessage);
		return false;
	}

	const qmclient::rank_demo::SEntry *pEntry = nullptr;
	for(const qmclient::rank_demo::SEntry &Entry : m_vEntries)
	{
		if(Entry.m_Demo == Task.m_Demo)
		{
			pEntry = &Entry;
			break;
		}
	}
	if(pEntry == nullptr)
	{
		const char *pMessage = Localize("No rank 1 replay was found for this map");
		Echo(pMessage);
		qm_ui::Toast(EQmToastKind::FAILED, pMessage);
		return false;
	}

	static std::atomic<uint64_t> s_NextCandidate{0};
	char aCandidate[IO_MAX_PATH_LENGTH];
	const int CandidateLength = std::snprintf(aCandidate, sizeof(aCandidate), "%s/.r%x-%llx",
		DEMO_CACHE_DIR, static_cast<unsigned>(pid()), static_cast<unsigned long long>(s_NextCandidate.fetch_add(1, std::memory_order_relaxed)));
	if(CandidateLength < 0 || static_cast<size_t>(CandidateLength) >= sizeof(aCandidate))
	{
		const char *pMessage = Localize("Failed to download the rank 1 demo");
		Echo(pMessage);
		qm_ui::Toast(EQmToastKind::FAILED, pMessage);
		return false;
	}

	char aBrowserDemo[IO_MAX_PATH_LENGTH];
	if(FindBrowserDownloadedDemo(Storage(), g_Config, *pEntry, aBrowserDemo, sizeof(aBrowserDemo)) &&
		CopyStorageFile(Storage(), aBrowserDemo, aCandidate))
	{
		log_info("rank_ghost", "reusing demo downloaded by demo browser: '%s'", aBrowserDemo);
		if(BeginDemoDownloadValidate(Task, aCandidate))
			return true;
		Storage()->RemoveFile(aCandidate, IStorage::TYPE_SAVE);
		log_info("rank_ghost", "failed to reuse demo '%s', falling back to download", aBrowserDemo);
	}

	char aUrl[1024];
	str_format(aUrl, sizeof(aUrl), "%s/%s", DEMO_URL_PREFIX, pEntry->m_Demo.c_str());
	std::string AbsoluteCandidate;
	if(!demo_output::Resolve(*Storage(), aCandidate, AbsoluteCandidate) ||
		AbsoluteCandidate.size() + 16 >= IO_MAX_PATH_LENGTH)
	{
		const char *pMessage = Localize("Failed to download the rank 1 demo");
		Echo(pMessage);
		qm_ui::Toast(EQmToastKind::FAILED, pMessage);
		return false;
	}

	Task.m_pRequest = HttpGetFile(aUrl, Storage(), aCandidate, IStorage::TYPE_SAVE);
	if(!Task.m_pRequest)
	{
		const char *pMessage = Localize("Failed to download the rank 1 demo");
		Echo(pMessage);
		qm_ui::Toast(EQmToastKind::FAILED, pMessage);
		return false;
	}
	Task.m_pRequest->SkipByFileTime(false);
	Task.m_pRequest->ValidateBeforeOverwrite(true);
	Task.m_pRequest->MaxResponseSize(MAX_DEMO_BYTES);
	Task.m_pRequest->Timeout(CTimeout{5000, 120000, 200, 10});
	Task.m_pRequest->LogProgress(HTTPLOG::FAILURE);
	Task.m_pRequest->FailOnErrorStatus(false);
	Task.m_pRequest->HeaderString("User-Agent", USER_AGENT);
	Http()->Run(Task.m_pRequest);
	str_copy(Task.m_aCandidatePath, aCandidate);
	Task.m_Phase = SDemoDownloadTask::EPhase::DOWNLOADING;
	log_info("rank_ghost", "downloading demo from '%s' (parallel)", aUrl);
	return true;
}

void CRankGhost::UpdateDemoDownloads()
{
	if(m_vDemoDownloads.empty())
		return;

	// 清单尚未就绪：等待清单请求完成后再批量启动所有并行下载。
	// 若下载请求是在主任务（本地导入/转换）占用期间登记的，主任务结束后这里补拉清单。
	if(!m_ManifestLoaded)
	{
		if(!m_ManifestFailed && !ManifestIOInProgress() && !m_StartPending)
			EnsureManifest();
		if(m_ManifestFailed && !ManifestIOInProgress())
		{
			for(SDemoDownloadTask &Task : m_vDemoDownloads)
			{
				if(Task.m_Phase != SDemoDownloadTask::EPhase::ENTRY)
					continue;
				const char *pMessage = Localize("Failed to fetch the replay list");
				Echo(pMessage);
				qm_ui::Toast(EQmToastKind::FAILED, pMessage);
			}
			CancelDemoDownloads();
		}
		return;
	}

	size_t Index = 0;
	while(Index < m_vDemoDownloads.size())
	{
		SDemoDownloadTask &Task = m_vDemoDownloads[Index];
		bool Remove = false;
		switch(Task.m_Phase)
		{
		case SDemoDownloadTask::EPhase::ENTRY:
		{
			const qmclient::rank_demo::SEntry *pEntry = nullptr;
			for(const qmclient::rank_demo::SEntry &Entry : m_vEntries)
			{
				if(Entry.m_Demo == Task.m_Demo)
				{
					pEntry = &Entry;
					break;
				}
			}
			if(pEntry == nullptr)
			{
				const char *pMessage = Localize("No rank 1 replay was found for this map");
				Echo(pMessage);
				qm_ui::Toast(EQmToastKind::FAILED, pMessage);
				Remove = true;
				break;
			}
			char aGhostPath[IO_MAX_PATH_LENGTH];
			BuildEntryCachePaths(*pEntry, Task.m_aDemoStoragePath, sizeof(Task.m_aDemoStoragePath), aGhostPath, sizeof(aGhostPath));
			if(Storage()->FileExists(Task.m_aDemoStoragePath, IStorage::TYPE_SAVE))
			{
				if(ValidateOrUnpackDemo(Storage(), Task.m_aDemoStoragePath))
				{
					char aBuf[IO_MAX_PATH_LENGTH + 128];
					str_format(aBuf, sizeof(aBuf), Localize("Rank 1 demo already cached under 'Rank 1 replays': %s"), Task.m_aDemoStoragePath);
					Echo(aBuf);
					qm_ui::Toast(EQmToastKind::SUCCESS, aBuf);
					Remove = true;
					break;
				}
				log_info("rank_ghost", "cached demo is not a valid demo, re-downloading: '%s'", Task.m_aDemoStoragePath);
			}
			int Active = 0;
			for(const SDemoDownloadTask &Other : m_vDemoDownloads)
				if(Other.m_Phase != SDemoDownloadTask::EPhase::ENTRY)
					++Active;
			if(Active >= MAX_CONCURRENT_DEMO_DOWNLOADS)
				break;
			if(!StartDemoDownloadTask(Task))
			{
				Remove = true;
				break;
			}
			break;
		}
		case SDemoDownloadTask::EPhase::DOWNLOADING:
		{
			if(!Task.m_pRequest || !Task.m_pRequest->Done())
				break;
			const auto pRequest = std::move(Task.m_pRequest);
			if(pRequest->State() != EHttpState::DONE)
			{
				Storage()->RemoveFile(Task.m_aCandidatePath, IStorage::TYPE_SAVE);
				const char *pMessage = Localize("Rank ghost: failed to download the replay");
				Echo(pMessage);
				qm_ui::Toast(EQmToastKind::FAILED, pMessage);
				Remove = true;
				break;
			}
			CHttpResponseValidation Validation(*pRequest);
			if(pRequest->StatusCode() != 200 || !Validation.Commit())
			{
				Storage()->RemoveFile(Task.m_aCandidatePath, IStorage::TYPE_SAVE);
				const char *pMessage = Localize("Rank ghost: failed to download the replay");
				Echo(pMessage);
				qm_ui::Toast(EQmToastKind::FAILED, pMessage);
				Remove = true;
				break;
			}
			if(!BeginDemoDownloadValidate(Task, pRequest->Dest()))
			{
				Storage()->RemoveFile(pRequest->Dest(), IStorage::TYPE_SAVE);
				const char *pMessage = Localize("Rank ghost: failed to download the replay");
				Echo(pMessage);
				qm_ui::Toast(EQmToastKind::FAILED, pMessage);
				Remove = true;
			}
			break;
		}
		case SDemoDownloadTask::EPhase::VALIDATING:
		{
			if(!Task.m_pValidateJob || !Task.m_pValidateJob->Finished())
				break;
			auto pJob = std::static_pointer_cast<CQmRankDemoValidateJob>(Task.m_pValidateJob);
			Task.m_pValidateJob.reset();
			const std::string Candidate = pJob->TakeCandidate();
			const bool Valid = pJob->State() == IJob::STATE_DONE && pJob->Valid();
			if(!Valid || !Storage()->RenameFile(Candidate.c_str(), Task.m_aDemoStoragePath, IStorage::TYPE_SAVE, false))
			{
				try
				{
					Storage()->RemoveFile(Candidate.c_str(), IStorage::TYPE_SAVE);
				}
				catch(...)
				{
				}
				const char *pMessage = Valid ? Localize("Failed to download the rank 1 demo") : Localize("The downloaded file is not a valid demo");
				Echo(pMessage);
				qm_ui::Toast(EQmToastKind::FAILED, pMessage);
				Remove = true;
				break;
			}
			char aBuf[IO_MAX_PATH_LENGTH + 128];
			str_format(aBuf, sizeof(aBuf), Localize("Rank 1 demo downloaded to '%s'"), Task.m_aDemoStoragePath);
			Echo(aBuf);
			qm_ui::Toast(EQmToastKind::SUCCESS, aBuf);
			log_info("rank_ghost", "demo cached: '%s'", Task.m_aDemoStoragePath);
			Remove = true;
			break;
		}
		}
		if(Remove)
			m_vDemoDownloads.erase(m_vDemoDownloads.begin() + static_cast<std::ptrdiff_t>(Index));
		else
			++Index;
	}
}

void CRankGhost::CancelDemoDownloads()
{
	for(SDemoDownloadTask &Task : m_vDemoDownloads)
	{
		if(Task.m_pRequest)
		{
			Task.m_pRequest->Abort();
			Task.m_pRequest.reset();
		}
		if(Task.m_pValidateJob)
		{
			Task.m_pValidateJob->Abort();
			Task.m_pValidateJob.reset();
		}
		if(Task.m_aCandidatePath[0] != '\0')
			Storage()->RemoveFile(Task.m_aCandidatePath, IStorage::TYPE_SAVE);
	}
	m_vDemoDownloads.clear();
}

void CRankGhost::UpdateDemoStage()
{
	if(!m_pDemoRequest || !m_pDemoRequest->Done())
		return;

	const auto pRequest = std::move(m_pDemoRequest);
	if(pRequest->State() != EHttpState::DONE)
	{
		Fail(Localize("Failed to download the rank 1 demo"), Localize("Rank ghost: failed to download the replay"));
		return;
	}
	CHttpResponseValidation Validation(*pRequest);
	if(pRequest->StatusCode() != 200 || !Validation.Commit())
	{
		Fail(Localize("Failed to download the rank 1 demo"), Localize("Rank ghost: failed to download the replay"));
		return;
	}

	FinishDemoFetch(pRequest->Dest());
}

// demo 下载（或本地复用）后的公共收尾：提交后台校验
void CRankGhost::FinishDemoFetch(const char *pCandidate)
{
	if(!pCandidate || pCandidate[0] == '\0')
	{
		Fail(Localize("The downloaded file is not a valid demo"), Localize("Rank ghost: the downloaded replay is not a valid demo"));
		return;
	}
	std::shared_ptr<CQmRankDemoValidateJob> pJob;
	try
	{
		pJob = std::make_shared<CQmRankDemoValidateJob>(Storage(), pCandidate);
	}
	catch(const std::bad_alloc &)
	{
		try
		{
			Storage()->RemoveFile(pCandidate, IStorage::TYPE_SAVE);
		}
		catch(...)
		{
		}
		Fail(Localize("The downloaded file is not a valid demo"), Localize("Rank ghost: the downloaded replay is not a valid demo"));
		return;
	}
	if(!Engine()->TryAddJob(pJob))
	{
		pJob.reset();
		Fail(Localize("Failed to download the rank 1 demo"), Localize("Rank ghost: failed to download the replay"));
		return;
	}
	m_pDemoValidateJob = pJob;
	m_Stage = EStage::DEMO_VALIDATING;
}

void CRankGhost::UpdateDemoValidateStage()
{
	if(!m_pDemoValidateJob)
	{
		m_Stage = EStage::IDLE;
		return;
	}
	if(!m_pDemoValidateJob->Finished())
		return;
	auto pJob = std::static_pointer_cast<CQmRankDemoValidateJob>(m_pDemoValidateJob);
	m_pDemoValidateJob.reset();
	const std::string Candidate = pJob->TakeCandidate();
	const bool Valid = pJob->State() == IJob::STATE_DONE && pJob->Valid();
	if(!Valid || !Storage()->RenameFile(Candidate.c_str(), m_aDemoStoragePath, IStorage::TYPE_SAVE, false))
	{
		try
		{
			Storage()->RemoveFile(Candidate.c_str(), IStorage::TYPE_SAVE);
		}
		catch(...)
		{
		}
		if(!Valid)
			Fail(Localize("The downloaded file is not a valid demo"), Localize("Rank ghost: the downloaded replay is not a valid demo"));
		else
			Fail(Localize("Failed to download the rank 1 demo"), Localize("Rank ghost: failed to download the replay"));
		return;
	}

	// 仅下载请求到此结束（Rank 1 页面的“下载回放”），不解析成影子
	if(m_PendingMode == EPendingMode::DEMO_ONLY)
	{
		m_Stage = EStage::IDLE;
		ClearPendingRequest();
		char aBuf[IO_MAX_PATH_LENGTH + 64];
		str_format(aBuf, sizeof(aBuf), Localize("Rank 1 demo downloaded to '%s'"), m_aDemoStoragePath);
		Echo(aBuf);
		qm_ui::Toast(EQmToastKind::SUCCESS, aBuf);
		log_info("rank_ghost", "demo cached: '%s'", m_aDemoStoragePath);
		return;
	}

	StartParse();
}
