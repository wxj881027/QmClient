/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef ENGINE_ENGINE_H
#define ENGINE_ENGINE_H

#include "job_policy.h"
#include "kernel.h"

#include <base/thread.h>

#include <memory>
#include <span>
#include <utility>

class CFutureLogger;
class IJob;
class ILogger;

class IEngine : public IInterface
{
	MACRO_INTERFACE("engine")

public:
	virtual void Init() = 0;
	virtual void AddJob(std::shared_ptr<IJob> pJob) = 0;
	// 需要保留失败请求的调用方可区分关池拒绝；旧调用入口保持不变。
	virtual bool TryAddJob(std::shared_ptr<IJob> pJob)
	{
		AddJob(std::move(pJob));
		return true;
	}
	// 接纳连续前缀，调用者保留跟踪引用并按返回值回滚未接纳的条目。
	virtual size_t TryAddJobs(std::span<std::shared_ptr<IJob>> Jobs)
	{
		size_t Accepted = 0;
		try
		{
			for(auto &pJob : Jobs)
			{
				if(!pJob || !TryAddJob(std::move(pJob)))
					break;
				++Accepted;
			}
		}
		catch(...)
		{
			// 保留已入队前缀的所有权，不能让调用者将其重复提交。
		}
		return Accepted;
	}
	virtual bool PromoteJob(IJob &, EJobPriority) { return false; }
	virtual void ShutdownJobs() = 0;
	virtual void SetAdditionalLogger(std::shared_ptr<ILogger> &&pLogger) = 0;
};

// 工作线程初始化失败返回空，不发布尚未就绪的引擎。
extern IEngine *CreateEngine(const char *pAppname, std::shared_ptr<CFutureLogger> pFutureLogger, EJobPoolPolicy Policy = EJobPoolPolicy::THROUGHPUT);
extern IEngine *CreateTestEngine(const char *pAppname, THREAD_CREATE pfnCreate = thread_try_init);

#endif
