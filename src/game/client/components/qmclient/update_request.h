#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_UPDATE_REQUEST_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_UPDATE_REQUEST_H

#include "update_sources.h"

#include <base/fs.h>

#include <engine/http.h>

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>

namespace qm_update
{
	// 取消意图必须保留；文件转换或删除失败不能从析构/HTTP完成回调继续抛出。
	inline void RemoveCancelledPackageFile(const std::string &Path) noexcept
	{
		try
		{
			fs_remove(Path.c_str());
		}
		catch(...)
		{
		}
	}

	// 请求和批次共同持有清理状态，异步完成不借用客户端或批次对象。
	class CPackageFileCleanup : public IHttpRequest::IProgressCallback
	{
		std::string m_Path;
		std::atomic<bool> m_Cancelled = false;

	public:
		explicit CPackageFileCleanup(std::string Path) :
			m_Path(std::move(Path)) {}
		void OnProgress() override {}
		void OnCompletion(EHttpState) override
		{
			if(m_Cancelled)
				RemoveCancelledPackageFile(m_Path);
		}
		void Cancel() noexcept
		{
			m_Cancelled = true;
			// 回调发生在关闭/重命名之后；两边都尝试，覆盖完成状态发布前的取消竞态。
			RemoveCancelledPackageFile(m_Path);
		}
	};

	// 代理作业尚未移交的请求也必须走 HTTP 的取消完成路径，不能永远停在 QUEUED。
	inline bool CompleteAbortedUpdateRequest(IHttp &Http, const std::shared_ptr<IHttpRequest> &Request)
	{
		if(!Request->IsAbortRequested())
			return false;
		if(!Request->Done())
			Http.Run(Request);
		return true;
	}

	// 429 没有有效 Retry-After 时仍需冷却，防止用户连续重查密集请求官方源。
	inline double SourceRetryDelay(const IHttpRequest *pRequest)
	{
		if(!pRequest || !pRequest->Done())
			return 0;
		const double RetryAfter = static_cast<double>(pRequest->ResultRetryAfterSeconds().value_or(0));
		return pRequest->CompletedStatusCode() == 429 ? std::max(300.0, RetryAfter) : RetryAfter;
	}

	// 官方显式代理和直连共用批准 URL；最多一次路由回退，不能绕过限流窗口。
	template<size_t N>
	bool CanRetryOfficialDirect(const CSource *Source, bool AlreadyRetried, const std::shared_ptr<IHttpRequest> (&Requests)[N])
	{
		if(!Source || !Source->m_Prefix.empty() || AlreadyRetried)
			return false;
		bool UsedProxy = false;
		for(const auto &Request : Requests)
		{
			if(!Request)
				continue;
			if(!Request->Done() || Request->CompletedStatusCode() == 429 || Request->ResultRetryAfterSeconds().value_or(0) > 0)
				return false;
			UsedProxy |= Request->CompletedUsedProxy() || Request->ProxyUrl()[0] != '\0';
		}
		return UsedProxy;
	}

	// 工厂只负责启动请求；验证器调用真实解析或签名验证，不在状态机中复制格式逻辑。
	class CUpdateRequest
	{
	public:
		enum class EState
		{
			IDLE,
			RUNNING,
			SUCCEEDED,
			FAILED,
			CANCELLED
		};
		using TFactory = std::function<std::shared_ptr<IHttpRequest>(const std::string &)>;
		using TValidator = std::function<bool(const IHttpRequest &)>;

	private:
		CSourceRegistry *m_pSources = nullptr;
		CSourceAttempt m_Attempt;
		CProgressDeadline m_Deadline;
		std::shared_ptr<IHttpRequest> m_pRequest;
		TFactory m_Factory;
		TFactory m_DirectOfficialFactory;
		bool m_DirectOfficialRetried = false;
		TValidator m_Validator;
		std::string m_OfficialUrl;
		EState m_State = EState::IDLE;
		bool m_RejectedContent = false;
		bool m_LocalError = false;

		static void AbortRequest(const std::shared_ptr<IHttpRequest> &Request) noexcept
		{
			try
			{
				if(Request && !Request->Done() && !Request->IsAbortRequested())
					Request->Abort();
			}
			catch(...)
			{
				// 外部取消失败不能让析构抛出；owner 已经发布终态，不再处理晚到结果。
			}
		}
		void FailLocally() noexcept
		{
			m_LocalError = true;
			m_State = EState::FAILED;
			const auto Request = m_pRequest;
			AbortRequest(Request);
		}

		void Start(double Now)
		{
			m_Deadline.Begin(Now);
			const std::string Url = SourceUrl(*m_Attempt.Current(), m_OfficialUrl);
			if(Url.empty())
			{
				FailLocally();
				return;
			}
			m_pRequest = m_Factory(Url);
			if(!m_pRequest)
				FailLocally();
		}

	public:
		~CUpdateRequest() { Cancel(); }
		void Begin(CSourceRegistry &Sources, const std::string &OfficialUrl, EResource Resource, double Now, TFactory Factory, TValidator Validator, TFactory DirectOfficialFactory = {})
		try
		{
			Cancel();
			m_RejectedContent = false;
			m_LocalError = false;
			m_DirectOfficialRetried = false;
			m_DirectOfficialFactory = std::move(DirectOfficialFactory);
			m_pSources = &Sources;
			m_OfficialUrl = OfficialUrl;
			m_Factory = std::move(Factory);
			m_Validator = std::move(Validator);
			m_Attempt.Begin(Sources.Candidates(OfficialUrl, Resource, Now));
			m_State = m_Attempt.Current() ? EState::RUNNING : EState::FAILED;
			if(m_State == EState::RUNNING)
				Start(Now);
		}
		catch(...)
		{
			FailLocally();
		}
		EState Poll(double Now)
		try
		{
			if(m_State != EState::RUNNING)
				return m_State;
			if(m_pRequest && !m_pRequest->Done())
			{
				if(m_Deadline.Expired(Now, m_pRequest->Current()))
					m_pRequest->Abort();
				return m_State;
			}
			if(m_pRequest && m_pRequest->State() == EHttpState::DONE && m_pRequest->StatusCode() == 200 && m_Validator(*m_pRequest))
			{
				m_pSources->Succeeded(*m_Attempt.Current());
				m_State = EState::SUCCEEDED;
			}
			else
			{
				m_RejectedContent |= m_pRequest && m_pRequest->State() == EHttpState::DONE && m_pRequest->StatusCode() == 200;
				const std::shared_ptr<IHttpRequest> apRequests[] = {m_pRequest};
				if(m_DirectOfficialFactory && CanRetryOfficialDirect(m_Attempt.Current(), m_DirectOfficialRetried, apRequests))
				{
					m_DirectOfficialRetried = true;
					m_Deadline.Begin(Now);
					m_pRequest = m_DirectOfficialFactory(m_OfficialUrl);
					if(!m_pRequest)
						FailLocally();
					return m_State;
				}
				m_pSources->Failed(*m_Attempt.Current(), Now, SourceRetryDelay(m_pRequest.get()));
				if(m_Attempt.Next())
					Start(Now);
				else
					m_State = EState::FAILED;
			}
			return m_State;
		}
		catch(...)
		{
			// 本地创建/验证/发布失败不降级健康来源，也不反复解析同一响应。
			FailLocally();
			return m_State;
		}
		void Cancel() noexcept
		{
			m_State = EState::CANCELLED;
			m_Attempt.Cancel();
			auto Request = std::move(m_pRequest);
			AbortRequest(Request);
		}
		EState State() const { return m_State; }
		const std::shared_ptr<IHttpRequest> &Request() const { return m_pRequest; }
		const CSource *Source() const { return m_Attempt.Current(); }
		bool RejectedContent() const { return m_RejectedContent; }
		bool LocalError() const { return m_LocalError; }
		// 系统代理解析有独立预算，移交 HTTP 时才开始传输截止时间。
		void BeginTransfer(double Now)
		{
			if(m_State == EState::RUNNING)
				m_Deadline.Begin(Now);
		}
	};
	// 失败换源时旧请求虽已完成但指针仍在；允许完成批次重启，禁止运行中重入。
	template<size_t N>
	bool CanStartDownloadBatch(bool SurveyRunning, bool Retry, const std::shared_ptr<IHttpRequest> (&Requests)[N])
	{
		if(SurveyRunning)
			return false;
		for(const auto &Request : Requests)
			if(Request && (!Retry || !Request->Done()))
				return false;
		return true;
	}

	// 四个附件属于同一下载批次；准备期间先保存请求，再交给可能失败的外部启动边界。
	// 仅由客户端主线程操作，完成回调只访问独立的 CPackageFileCleanup。
	class CDownloadTasks
	{
	public:
		enum EFile : size_t
		{
			PACKAGE,
			PACKAGE_SIGNATURE,
			MANIFEST,
			MANIFEST_SIGNATURE,
			NUM_FILES,
		};

	private:
		std::shared_ptr<IHttpRequest> m_apRequests[NUM_FILES];
		std::shared_ptr<CPackageFileCleanup> m_apCleanup[NUM_FILES];

	public:
		CDownloadTasks() = default;
		CDownloadTasks(const CDownloadTasks &) = delete;
		CDownloadTasks &operator=(const CDownloadTasks &) = delete;
		~CDownloadTasks() { Reset(); }
		const std::shared_ptr<IHttpRequest> &Get(EFile File) const { return m_apRequests[File]; }
		bool Any() const
		{
			for(const auto &Request : m_apRequests)
				if(Request)
					return true;
			return false;
		}
		bool AllDone() const
		{
			for(const auto &Request : m_apRequests)
				if(!Request || !Request->Done())
					return false;
			return true;
		}
		bool CanStart(bool SurveyRunning, bool Retry) const
		{
			return CanStartDownloadBatch(SurveyRunning, Retry, m_apRequests);
		}
		void Reset(bool DiscardCompleted = false) noexcept
		{
			size_t Index = 0;
			for(auto &Request : m_apRequests)
			{
				auto &Cleanup = m_apCleanup[Index];
				if(Cleanup && (DiscardCompleted || !Request || Request->State() != EHttpState::DONE))
					Cleanup->Cancel();
				try
				{
					if(Request && !Request->Done())
						Request->Abort();
				}
				catch(...)
				{
					// 单项取消失败不阻止其余附件释放，独立清理状态仍标记为已取消。
				}
				Request.reset();
				Cleanup.reset();
				++Index;
			}
		}
		template<typename FPrepare>
		bool TryStart(FPrepare &&Prepare)
		{
			if(Any())
				return false;
			try
			{
				for(size_t Index = 0; Index < NUM_FILES; ++Index)
				{
					Prepare(static_cast<EFile>(Index), m_apRequests[Index], m_apCleanup[Index]);
					if(!m_apRequests[Index])
					{
						Reset(true);
						return false;
					}
				}
				return true;
			}
			catch(...)
			{
				Reset(true);
				return false;
			}
		}
	};

	// 所有附件共用批次失败和进度监控，包含索引零的完整包。
	template<size_t N>
	void PollDownloadBatch(const std::shared_ptr<IHttpRequest> (&Requests)[N], CProgressDeadline (&Deadlines)[N], double Now)
	{
		bool Failed = false;
		for(const auto &Request : Requests)
			Failed |= Request && Request->Done() && (Request->State() != EHttpState::DONE || Request->StatusCode() != 200);
		for(size_t Index = 0; Index < N; ++Index)
		{
			if(!Requests[Index] || Requests[Index]->Done())
				continue;
			// 附件仍在 HTTP 队列中时没有真正开始传输，不能把排队时间算作首字节超时。
			if(Requests[Index]->State() == EHttpState::QUEUED)
			{
				Deadlines[Index].Reset();
				continue;
			}
			if(Failed || Deadlines[Index].Expired(Now, Requests[Index]->Current()))
				Requests[Index]->Abort();
		}
	}
}
#endif
