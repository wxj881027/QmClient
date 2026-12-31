#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_DOWNLOAD_SESSION_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_DOWNLOAD_SESSION_H

#include <base/hash.h>
#include <base/log.h>
#include <base/str.h>

#include <engine/http.h>
#include <engine/shared/jobs.h>
#include <engine/storage.h>

#include <game/client/components/qmclient/skin_source.h>

#include <algorithm>
#include <atomic>
#include <ctime>
#include <functional>
#include <memory>
#include <new>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// 网络等待由主线程轮询，工作线程负责读取、解码和提交已验证的图片。
class IQmSkinDataJob : public IJob
{
public:
	using IJob::IJob;
	virtual bool HasData() const = 0;
	virtual std::optional<time_t> CacheModified() const { return std::nullopt; }
	virtual std::optional<SHA256_DIGEST> CacheDigest() const { return std::nullopt; }
};

// 主线程按缓存路径登记写入。会话取消后，已开始的替换仍持有路径，直到文件操作结束。
class CQmSkinCacheWrites
{
	std::vector<std::weak_ptr<const std::string>> m_vPaths;

public:
	bool HasPending()
	{
		m_vPaths.erase(std::remove_if(m_vPaths.begin(), m_vPaths.end(), [](const auto &Entry) { return Entry.expired(); }), m_vPaths.end());
		return !m_vPaths.empty();
	}

	bool IsBusy(const char *pPath) const
	{
		for(const auto &Entry : m_vPaths)
		{
			if(const auto pActive = Entry.lock(); pActive && str_utf8_comp_nocase(pActive->c_str(), pPath) == 0)
				return true;
		}
		return false;
	}

	std::shared_ptr<const std::string> TryAcquire(const char *pPath)
	{
		if(HasPending() && IsBusy(pPath))
			return nullptr;
		auto pActive = std::make_shared<const std::string>(pPath);
		m_vPaths.emplace_back(pActive);
		return pActive;
	}
};

class CQmSkinDownloadSession
{
public:
	static constexpr size_t MAX_RESPONSE_SIZE = 10 * 1024 * 1024;
	enum class EResult
	{
		WAITING,
		READY,
		DONE,
		ERROR,
		NOT_FOUND,
		// 已交付缓存和 HTTP 200 内容一致。文件提交成功，只更新来源及时间，不再交付纹理。
		UNCHANGED
	};
	using FRequest = std::function<std::shared_ptr<IHttpRequest>(const char *, bool)>;
	using FDecode = std::function<std::shared_ptr<IQmSkinDataJob>(std::shared_ptr<IHttpRequest>, IJob::EPriority)>;
	using FSubmit = std::function<bool(std::shared_ptr<IJob>)>;

	struct SSource
	{
		std::string m_Url;
		ESkinSource m_Source;
	};

	CQmSkinDownloadSession(IHttp &Http, CQmSkinCacheWrites &CacheWrites, std::vector<SSource> vSources,
		std::shared_ptr<IQmSkinDataJob> pCacheJob, FRequest Request, FDecode Decode, FSubmit Submit, std::string CacheUrl = {},
		std::optional<time_t> VerifiedTime = std::nullopt, IStorage *pStorage = nullptr, IJob::EPriority Priority = IJob::EPriority::NORMAL) :
		m_Http(Http), m_CacheWrites(CacheWrites), m_vSources(std::move(vSources)), m_pJob(std::move(pCacheJob)), m_Request(std::move(Request)), m_Decode(std::move(Decode)), m_Submit(std::move(Submit)),
		m_CacheUrl(std::move(CacheUrl)), m_VerifiedTime(VerifiedTime), m_pStorage(pStorage), m_Priority(Priority)
	{
		std::vector<SSource> vFilteredSources;
		for(const SSource &Source : m_vSources)
		{
			if(Source.m_Url.empty())
				continue;
			if(std::any_of(vFilteredSources.begin(), vFilteredSources.end(), [&](const SSource &Existing) { return Existing.m_Url == Source.m_Url; }))
				continue;
			vFilteredSources.push_back(Source);
		}
		m_vSources = std::move(vFilteredSources);
		try
		{
			if(!m_pJob || !m_Submit(m_pJob))
				FailPreparation();
		}
		catch(const std::bad_alloc &)
		{
			FailPreparation();
		}
	}
	~CQmSkinDownloadSession() { Cancel(); }

	EResult Poll(IJob::EPriority Priority = IJob::EPriority::BACKGROUND)
	{
		// 已排队阶段由任务池提权，尚未创建的解码和提交任务继承会话的最高优先级。
		m_Priority = std::min(m_Priority, Priority);
		try
		{
			return Advance();
		}
		catch(const std::bad_alloc &)
		{
			return FailPreparation();
		}
	}

	std::shared_ptr<IQmSkinDataJob> TakeReadyJob() { return std::exchange(m_pReadyJob, nullptr); }
	// 首次交付前可以继续等缓存或下载。已交付的缓存可能只收到 304、相同内容或失败，
	// 已交付的下载也不会再发第二份像素。调用方另有完整上传任务时无需重启会话。
	bool CanContinueWithoutPublishedSkin() const
	{
		return m_pReadyJob || (!m_HasCache && m_Result == EResult::WAITING);
	}
	IJob *PendingJob() const
	{
		if(m_pCommit)
			return m_pCommit.get();
		return m_pJob.get();
	}
	const std::optional<ESkinSource> &DownloadedSource() const { return m_DownloadedSource; }
	const std::string &DownloadedUrl() const { return m_DownloadedUrl; }
	std::optional<time_t> DownloadedModified() const { return m_DownloadedModified; }
	void Cancel()
	{
		CancelCommit();
		if(m_pJob)
			m_pJob->Abort();
		if(m_pReadyJob)
			m_pReadyJob->Abort();
		if(m_pRequest)
		{
			if(m_pRequest->Done())
				ValidateRequest(false);
			else
				m_pRequest->Abort();
		}
		m_pJob.reset();
		m_pReadyJob.reset();
		m_pRequest.reset();
		m_Result = EResult::DONE;
	}

private:
	// 作业只持有本次请求和路径，不访问会话或皮肤容器。
	class CCacheCommitJob final : public IJob
	{
		std::atomic<bool> m_Claimed{false};
		std::shared_ptr<IHttpRequest> m_pRequest;
		std::shared_ptr<const std::string> m_pPath;
		IStorage *m_pStorage;
		std::optional<time_t> m_Modified;
		bool m_Succeeded = false;

		void ValidateOnce(bool Commit)
		{
			// 取消方和工作线程只有一方能处理请求，主线程不等正在执行的文件替换。
			if(m_Claimed.exchange(true))
				return;
			m_pRequest->OnValidation(Commit && State() != STATE_ABORTED);
			m_Succeeded = m_pRequest->State() == EHttpState::DONE;
			// 替换后仍占用路径，取得这次提交的文件时间再允许下一份写入。
			if(Commit && m_Succeeded && m_pStorage)
			{
				time_t Created = 0, Modified = 0;
				if(m_pStorage->RetrieveTimes(m_pPath->c_str(), IStorage::TYPE_SAVE, &Created, &Modified))
					m_Modified = Modified;
			}
			m_pRequest.reset();
			m_pPath.reset();
		}

		void Run() override { ValidateOnce(true); }

	public:
		CCacheCommitJob(std::shared_ptr<IHttpRequest> pRequest, std::shared_ptr<const std::string> pPath, IStorage *pStorage, EPriority Priority) :
			IJob(Priority), m_pRequest(std::move(pRequest)), m_pPath(std::move(pPath)), m_pStorage(pStorage)
		{
			Abortable(true);
		}

		bool Succeeded() const { return State() == STATE_DONE && m_Succeeded; }
		std::optional<time_t> Modified() const { return m_Modified; }

		void Cancel()
		{
			Abort();
			ValidateOnce(false);
		}
	};

	void CancelCommit()
	{
		if(m_pCommit)
		{
			m_pCommit->Cancel();
			m_pCommit.reset();
		}
	}

	EResult SubmitCommit()
	{
		if(!m_pRequest->Dest())
			return Finish(EResult::ERROR);
		auto pPath = m_CacheWrites.TryAcquire(m_pRequest->Dest());
		if(!pPath)
			return EResult::WAITING;
		// 内容相同也要提交响应，沿用下载时间、路径排他和临时文件的清理规则。
		m_pCommit = std::make_shared<CCacheCommitJob>(std::move(m_pRequest), std::move(pPath), m_pStorage, m_Priority);
		m_NeedsValidation = false;
		if(!m_Submit(m_pCommit))
			m_pCommit->Cancel();
		return EResult::WAITING;
	}

	EResult Advance()
	{
		if(m_pReadyJob)
			return EResult::READY;
		if(m_Result != EResult::WAITING)
			return m_Result;
		if(m_pCommit)
		{
			if(!m_pCommit->Done())
				return EResult::WAITING;
			if(!m_pCommit->Succeeded())
				return Finish(EResult::ERROR);
			m_DownloadedModified = m_pCommit->Modified();
			m_pCommit.reset();
			m_DownloadedSource = m_vSources[m_SourceIndex].m_Source;
			m_DownloadedUrl = std::move(m_vSources[m_SourceIndex].m_Url);
			m_pReadyJob = std::move(m_pJob);
			m_Result = EResult::DONE;
			return m_pReadyJob ? EResult::READY : EResult::UNCHANGED;
		}
		if(m_pJob)
		{
			if(!m_pJob->Done())
				return EResult::WAITING;
			if(m_pJob->State() == IJob::STATE_ABORTED)
				return Finish(EResult::ERROR);
			const bool Valid = m_pJob->State() == IJob::STATE_DONE && m_pJob->HasData();
			if(m_CachePhase)
			{
				m_CachePhase = false;
				m_HasCache = Valid;
				if(m_VerifiedTime && (!Valid || *m_VerifiedTime == 0 || m_pJob->CacheModified() != m_VerifiedTime))
					m_CacheUrl.clear();
				if(Valid)
				{
					m_CacheDigest = m_pJob->CacheDigest();
					m_pReadyJob = std::move(m_pJob);
				}
				else
					m_pJob.reset();
				if(m_vSources.empty())
				{
					m_Result = Valid ? EResult::DONE : EResult::NOT_FOUND;
					return Valid ? EResult::READY : m_Result;
				}
				StartRequest(m_CacheUrl != m_vSources.front().m_Url);
				return Valid ? EResult::READY : EResult::WAITING;
			}
			return Valid ? SubmitCommit() : Finish(EResult::ERROR);
		}
		if(m_vSources.empty())
			return Finish(m_HasCache ? EResult::DONE : EResult::NOT_FOUND);
		if(!m_pRequest->Done())
			return EResult::WAITING;
		if(m_pRequest->State() != EHttpState::DONE)
		{
			log_error("skins", "Skin request failed: %s (state %d)", m_pRequest->Url(), (int)m_pRequest->State());
			return Finish(EResult::ERROR);
		}
		const int Status = m_pRequest->StatusCode();
		if(Status == 404 && m_SourceIndex + 1 < m_vSources.size())
		{
			ValidateRequest(false);
			++m_SourceIndex;
			// 不同来源的修改时间不能互相充当条件请求的验证器。
			StartRequest(true);
			return EResult::WAITING;
		}
		if(Status == 304)
		{
			const bool HasMatchingCache = !m_Unconditional && m_HasCache;
			ValidateRequest(HasMatchingCache);
			if(HasMatchingCache)
			{
				m_DownloadedSource = m_vSources[m_SourceIndex].m_Source;
				return Finish(EResult::DONE);
			}
			if(!m_RetriedUnconditional)
			{
				m_RetriedUnconditional = true;
				StartRequest(true);
				return EResult::WAITING;
			}
			return Finish(EResult::ERROR);
		}
		if(Status != 200)
		{
			log_error("skins", "Skin request returned HTTP %d: %s", Status, m_pRequest->Url());
			return Finish(Status == 404 ? EResult::NOT_FOUND : EResult::ERROR);
		}
		// 只复用已通过预处理且已交付的本次缓存。HTTP 层接收正文时已计算摘要，主线程不扫描 PNG。
		if(m_CacheDigest && *m_CacheDigest == m_pRequest->ResultSha256())
			return SubmitCommit();
		m_pJob = m_Decode(m_pRequest, m_Priority);
		if(!m_pJob || !m_Submit(m_pJob))
			return FailPreparation();
		return EResult::WAITING;
	}

	void StartRequest(bool Unconditional)
	{
		m_Unconditional = Unconditional;
		m_pRequest = m_Request(m_vSources[m_SourceIndex].m_Url.c_str(), Unconditional);
		m_pRequest->Timeout(CTimeout{10000, 30000, 8192, 10});
		m_pRequest->MaxResponseSize(MAX_RESPONSE_SIZE);
		m_pRequest->ValidateBeforeOverwrite(true);
		m_pRequest->LogProgress(HTTPLOG::FAILURE);
		m_pRequest->FailOnErrorStatus(false);
		m_NeedsValidation = true;
		m_Http.Run(m_pRequest);
	}
	void ValidateRequest(bool Valid)
	{
		if(m_NeedsValidation && m_pRequest && m_pRequest->State() == EHttpState::DONE)
			m_pRequest->OnValidation(Valid);
		m_NeedsValidation = false;
	}
	EResult FailPreparation()
	{
		// 结束本次远端更新；已备好的缓存仍可交付，未提交作业不能继续等待。
		if(m_pJob)
			m_pJob->Abort();
		if(m_pRequest && !m_pRequest->Done())
			m_pRequest->Abort();
		Finish(EResult::ERROR);
		return m_pReadyJob ? EResult::READY : m_Result;
	}
	EResult Finish(EResult Result)
	{
		CancelCommit();
		ValidateRequest(false);
		m_pRequest.reset();
		m_pJob.reset();
		// 远端失败不能撤销已经交付的有效缓存。
		m_Result = m_HasCache ? EResult::DONE : Result;
		return m_Result;
	}
	IHttp &m_Http;
	CQmSkinCacheWrites &m_CacheWrites;
	std::vector<SSource> m_vSources;
	std::shared_ptr<IQmSkinDataJob> m_pJob;
	std::shared_ptr<IQmSkinDataJob> m_pReadyJob;
	std::shared_ptr<CCacheCommitJob> m_pCommit;
	std::shared_ptr<IHttpRequest> m_pRequest;
	FRequest m_Request;
	FDecode m_Decode;
	FSubmit m_Submit;
	std::string m_CacheUrl;
	std::optional<time_t> m_VerifiedTime;
	IStorage *m_pStorage;
	IJob::EPriority m_Priority;
	std::optional<SHA256_DIGEST> m_CacheDigest;
	std::optional<time_t> m_DownloadedModified;
	std::string m_DownloadedUrl;
	EResult m_Result = EResult::WAITING;
	bool m_CachePhase = true;
	bool m_HasCache = false;
	size_t m_SourceIndex = 0;
	std::optional<ESkinSource> m_DownloadedSource;
	bool m_RetriedUnconditional = false;
	bool m_Unconditional = false;
	bool m_NeedsValidation = false;
};

// 候选会话与轮询登记同时准备成功才交接；工厂内的字符串/包装分配也在边界内。
template<typename TOwners, typename TKey, typename FCreate>
std::unique_ptr<CQmSkinDownloadSession> QmCreateTrackedSkinDownloadSession(TOwners &Owners, TKey Key, FCreate &&Create)
{
	try
	{
		auto pSession = std::forward<FCreate>(Create)();
		if(!pSession)
			return nullptr;
		if(std::find(Owners.begin(), Owners.end(), Key) == Owners.end())
			Owners.emplace_back(Key);
		return pSession;
	}
	catch(const std::bad_alloc &)
	{
		return nullptr;
	}
}

#endif
