#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_DOWNLOAD_SESSION_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_DOWNLOAD_SESSION_H

#include <base/lock.h>
#include <base/log.h>

#include <engine/http.h>
#include <engine/shared/jobs.h>

#include <game/client/components/qmclient/skin_source.h>

#include <algorithm>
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
	virtual bool HasData() const = 0;
};

class CQmSkinDownloadSession
{
public:
	enum class EResult
	{
		WAITING,
		READY,
		DONE,
		ERROR,
		NOT_FOUND
	};
	using FRequest = std::function<std::shared_ptr<IHttpRequest>(const char *, bool)>;
	using FDecode = std::function<std::shared_ptr<IQmSkinDataJob>(std::shared_ptr<IHttpRequest>)>;
	using FSubmit = std::function<void(std::shared_ptr<IJob>)>;

	struct SSource
	{
		std::string m_Url;
		ESkinSource m_Source;
	};

	CQmSkinDownloadSession(IHttp &Http, std::vector<SSource> vSources,
		std::shared_ptr<IQmSkinDataJob> pCacheJob, FRequest Request, FDecode Decode, FSubmit Submit, const std::string &CacheUrl = {}) :
		m_Http(Http), m_vSources(std::move(vSources)), m_pJob(std::move(pCacheJob)), m_Request(std::move(Request)), m_Decode(std::move(Decode)), m_Submit(std::move(Submit)), m_CacheUrl(CacheUrl)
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
			m_Submit(m_pJob);
		}
		catch(const std::bad_alloc &)
		{
			FailAllocation();
		}
	}
	~CQmSkinDownloadSession() { Cancel(); }

	EResult Poll()
	{
		try
		{
			return Advance();
		}
		catch(const std::bad_alloc &)
		{
			return FailAllocation();
		}
	}

	std::shared_ptr<IQmSkinDataJob> TakeReadyJob() { return std::exchange(m_pReadyJob, nullptr); }
	const std::optional<ESkinSource> &DownloadedSource() const { return m_DownloadedSource; }
	const std::string &DownloadedUrl() const { return m_DownloadedUrl; }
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
	// 文件替换可能被系统阻塞数毫秒。作业只持有这次请求，不访问会话或皮肤容器。
	class CCacheCommitJob final : public IJob
	{
		CLock m_Lock;
		std::shared_ptr<IHttpRequest> m_pRequest GUARDED_BY(m_Lock);
		bool m_Succeeded = false;

		void Run() override REQUIRES(!m_Lock)
		{
			const CLockScope Lock(m_Lock);
			if(!m_pRequest || State() == STATE_ABORTED)
				return;
			m_pRequest->OnValidation(true);
			m_Succeeded = m_pRequest->State() == EHttpState::DONE;
			m_pRequest.reset();
		}

	public:
		explicit CCacheCommitJob(std::shared_ptr<IHttpRequest> pRequest) :
			m_pRequest(std::move(pRequest))
		{
			Abortable(true);
		}

		bool Succeeded() const { return State() == STATE_DONE && m_Succeeded; }

		void Cancel() REQUIRES(!m_Lock)
		{
			Abort();
			// 仅取消时与已经开始的替换同步，避免旧会话晚于新会话写回同一路径。
			const CLockScope Lock(m_Lock);
			if(m_pRequest)
			{
				m_pRequest->OnValidation(false);
				m_pRequest.reset();
			}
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
			m_pCommit.reset();
			m_DownloadedSource = m_vSources[m_SourceIndex].m_Source;
			m_DownloadedUrl = std::move(m_vSources[m_SourceIndex].m_Url);
			m_pReadyJob = std::move(m_pJob);
			m_Result = EResult::DONE;
			return EResult::READY;
		}
		if(m_pJob)
		{
			if(!m_pJob->Done())
				return EResult::WAITING;
			const bool Valid = m_pJob->State() == IJob::STATE_DONE && m_pJob->HasData();
			if(m_CachePhase)
			{
				m_CachePhase = false;
				m_HasCache = Valid;
				if(Valid)
					m_pReadyJob = std::move(m_pJob);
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
			if(!Valid)
				return Finish(EResult::ERROR);
			// 确认解码结果仍属于当前会话后，才将请求的唯一验证责任交给作业。
			m_pCommit = std::make_shared<CCacheCommitJob>(std::move(m_pRequest));
			m_NeedsValidation = false;
			m_Submit(m_pCommit);
			return EResult::WAITING;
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
		m_pJob = m_Decode(m_pRequest);
		m_Submit(m_pJob);
		return EResult::WAITING;
	}

	void StartRequest(bool Unconditional)
	{
		m_Unconditional = Unconditional;
		m_pRequest = m_Request(m_vSources[m_SourceIndex].m_Url.c_str(), Unconditional);
		m_pRequest->Timeout(CTimeout{10000, 30000, 8192, 10});
		m_pRequest->MaxResponseSize(10 * 1024 * 1024);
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
	EResult FailAllocation()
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
	std::vector<SSource> m_vSources;
	std::shared_ptr<IQmSkinDataJob> m_pJob;
	std::shared_ptr<IQmSkinDataJob> m_pReadyJob;
	std::shared_ptr<CCacheCommitJob> m_pCommit;
	std::shared_ptr<IHttpRequest> m_pRequest;
	FRequest m_Request;
	FDecode m_Decode;
	FSubmit m_Submit;
	std::string m_CacheUrl;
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
template<typename TNames, typename FCreate>
std::unique_ptr<CQmSkinDownloadSession> QmCreateTrackedSkinDownloadSession(TNames &Names, const char *pName, FCreate &&Create)
{
	try
	{
		auto pSession = std::forward<FCreate>(Create)();
		if(!pSession)
			return nullptr;
		if(std::find(Names.begin(), Names.end(), pName) == Names.end())
			Names.emplace_back(pName);
		return pSession;
	}
	catch(const std::bad_alloc &)
	{
		return nullptr;
	}
}

#endif
