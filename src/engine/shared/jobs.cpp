/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "jobs.h"

#include <base/dbg.h>
#include <base/log.h>
#include <base/str.h>
#include <base/thread.h>

#include <algorithm>
#include <exception>
#include <semaphore>
#include <utility>

// 只有显式请求限时等待的作业需要额外对象。完成通知不会在队列锁内争用消费线程的锁。
struct IJob::STimedWait
{
	std::binary_semaphore m_Ready{0};
};

IJob::IJob(EPriority Priority, bool TimedWait) :
	m_pNext(nullptr),
	m_pTimedWait(TimedWait ? std::make_unique<STimedWait>() : nullptr),
	m_Priority(Priority),
	m_State(STATE_QUEUED),
	m_Abortable(false)
{
}

IJob::~IJob() = default;

static void ReportJobException(const char *pError) noexcept
try
{
	log_error("jobs", "Job raised an exception: %s", pError);
}
catch(...)
{
	// 失败诊断不能阻断作业终态发布或后续作业。
}

IJob::EJobState IJob::State() const
{
	return m_State;
}

bool IJob::Done() const
{
	EJobState State = m_State;
	return State != STATE_QUEUED && State != STATE_RUNNING;
}

bool IJob::Finished() const
{
	return m_Completion.load(std::memory_order_acquire) == ECompletion::FINISHED;
}

bool IJob::RegisterWaiter() const
{
	auto Expected = ECompletion::PENDING;
	return m_Completion.compare_exchange_strong(Expected, ECompletion::WAITING, std::memory_order_acquire) || Expected != ECompletion::FINISHED;
}

void IJob::WaitFinished() const
{
	if(RegisterWaiter())
		m_Completion.wait(ECompletion::WAITING, std::memory_order_acquire);
}

bool IJob::WaitFinishedUntil(std::chrono::steady_clock::time_point Deadline) const
{
	if(!m_pTimedWait || Deadline <= std::chrono::steady_clock::now())
		return Finished();
	if(!RegisterWaiter())
		return true;
	while(!Finished())
	{
		if(m_pTimedWait->m_Ready.try_acquire_until(Deadline))
		{
			// 完成状态不可逆。归还信号，让同时进入等待的其他消费者也能立即退出。
			m_pTimedWait->m_Ready.release();
			return true;
		}
		if(std::chrono::steady_clock::now() >= Deadline)
			return Finished();
	}
	return true;
}

void IJob::PublishFinished()
{
	if(m_Completion.exchange(ECompletion::FINISHED, std::memory_order_release) == ECompletion::WAITING)
	{
		m_Completion.notify_all();
		if(m_pTimedWait)
			m_pTimedWait->m_Ready.release();
	}
	m_CompletionSignal.Post();
}

void IJob::WaitForInput()
{
	dbg_assert(IsAbortable(), "Only abortable jobs can wait for input");
	m_Continuation.store(EContinuation::WAIT_INPUT, std::memory_order_release);
}

void IJob::SignalInput()
{
	auto Continuation = m_Continuation.load(std::memory_order_acquire);
	// 交接期间只发布一次，不让提供输入的线程和仍在退出 Run 的线程争队列锁。
	if(Continuation == EContinuation::WAIT_INPUT &&
		m_Continuation.compare_exchange_strong(Continuation, EContinuation::INPUT_READY, std::memory_order_acq_rel))
		return;
	if(Continuation != EContinuation::SUSPENDED)
		return;
	auto pQueues = m_pQueues.lock();
	if(!pQueues)
		return;
	const CLockScope LockScope(pQueues->m_Lock);
	if(pQueues->m_State != SQueues::EState::RUNNING || m_Continuation.load(std::memory_order_relaxed) != EContinuation::SUSPENDED ||
		State() != STATE_QUEUED || !m_Queued.load(std::memory_order_relaxed))
		return;
	m_Continuation.store(EContinuation::NONE, std::memory_order_relaxed);
	pQueues->m_aQueues[static_cast<size_t>(m_Priority)].Push(pQueues->m_Suspended.Unlink(*this));
	pQueues->WakeReady();
}

bool IJob::Abort()
{
	if(!IsAbortable())
		return false;

	// 和接纳方按相反顺序发布、检查两个原子量，确保并发提交和取消至少有一方负责撤队。
	if(m_State.exchange(STATE_ABORTED) == STATE_QUEUED)
		RemoveAbortedJob();
	return true;
}

bool IJob::FinishPreparation()
{
	dbg_assert(IsAbortable(), "Only abortable preparations may be withdrawn");
	// 与 worker 领取任务时的 QUEUED -> RUNNING 竞争。此时任务可能已经出队但尚未进入 Run。
	auto Expected = STATE_QUEUED;
	if(m_State.compare_exchange_strong(Expected, STATE_ABORTED))
	{
		RemoveAbortedJob();
		return false;
	}
	if(Expected == STATE_RUNNING)
		WaitFinished();
	return State() == STATE_DONE;
}

void IJob::RemoveAbortedJob()
{
	if(!m_Queued.load())
		return;
	std::shared_ptr<IJob> pRemoved;
	if(auto pQueues = m_pQueues.lock())
	{
		const CLockScope LockScope(pQueues->m_Lock);
		// 停机时原队列已交给 Shutdown；已领取的作业由 worker 发布 Finished。
		if(pQueues->m_State == SQueues::EState::RUNNING && m_Queued.load(std::memory_order_relaxed))
		{
			auto &Queue = m_Continuation.load(std::memory_order_relaxed) == EContinuation::SUSPENDED ?
					      pQueues->m_Suspended :
					      pQueues->m_aQueues[static_cast<size_t>(m_Priority)];
			pRemoved = Queue.Unlink(*this);
			m_Queued.store(false, std::memory_order_relaxed);
			PublishFinished();
		}
	}
}

void IJob::Abortable(bool Abortable)
{
	m_Abortable = Abortable;
}

bool IJob::IsAbortable() const
{
	return m_Abortable;
}

static bool CancelJob(IJob &Job) noexcept
{
	try
	{
		return Job.Abort();
	}
	catch(...)
	{
		ReportJobException("Job cancellation raised an exception");
		return Job.IJob::Abort();
	}
}

CJobPool::~CJobPool()
{
	Shutdown();
}

size_t IJob::SQueues::InteractiveCount() const
{
	return m_aQueues[static_cast<size_t>(EPriority::INTERACTIVE)].m_Size;
}

size_t IJob::SQueues::RegularCount() const
{
	return m_aQueues[static_cast<size_t>(EPriority::NORMAL)].m_Size + m_aQueues[static_cast<size_t>(EPriority::BACKGROUND)].m_Size;
}

void IJob::SQueues::WakeReady()
{
	if(m_Waiting == m_Notified)
		return;
	// 已发信号但尚未重新取得锁的线程也能领活。重复提交、提级和撤队不应积累唤醒。
	const size_t Ready = InteractiveCount() + std::min(m_FreeRegularSlots, RegularCount());
	const size_t Needed = m_State == EState::DRAINING ? m_Waiting : Ready;
	while(m_Notified < m_Waiting && m_Notified < Needed)
	{
		++m_Notified;
		sphore_signal(&m_Semaphore);
	}
}

void IJob::SQueues::SQueue::Push(std::shared_ptr<IJob> pJob)
{
	IJob *pTail = pJob.get();
	pJob->m_pPrevious = m_pLast;
	if(m_pLast)
		m_pLast->m_pNext = std::move(pJob);
	else
		m_pFirst = std::move(pJob);
	m_pLast = pTail;
	++m_Size;
}

std::shared_ptr<IJob> IJob::SQueues::SQueue::Unlink(IJob &Job)
{
	auto &Link = Job.m_pPrevious ? Job.m_pPrevious->m_pNext : m_pFirst;
	auto pJob = std::move(Link);
	Link = std::move(Job.m_pNext);
	if(Link)
		Link->m_pPrevious = Job.m_pPrevious;
	else
		m_pLast = Job.m_pPrevious;
	Job.m_pPrevious = nullptr;
	--m_Size;
	return pJob;
}

std::shared_ptr<IJob> IJob::SQueues::SQueue::Pop()
{
	if(!m_pFirst)
		return {};
	auto pJob = Unlink(*m_pFirst);
	pJob->m_Queued.store(false, std::memory_order_relaxed);
	return pJob;
}

std::shared_ptr<IJob> CJobPool::NextJob()
{
	auto &Interactive = m_pQueues->m_aQueues[static_cast<size_t>(IJob::EPriority::INTERACTIVE)];
	auto &Normal = m_pQueues->m_aQueues[static_cast<size_t>(IJob::EPriority::NORMAL)];
	auto &Background = m_pQueues->m_aQueues[static_cast<size_t>(IJob::EPriority::BACKGROUND)];
	// 当前没有普通名额时，交互作业仍可运行。关停排空时所有线程都可接手剩余工作。
	if(!m_pQueues->m_FreeRegularSlots && m_pQueues->m_State == EState::RUNNING)
		return Interactive.Pop();

	// 只在能领取低优先级作业且有竞争时累计配额，持续竞争时每 15 次至少取一次后台任务。
	const bool HasLower = Normal.m_pFirst || Background.m_pFirst;
	if(Interactive.m_pFirst && (!HasLower || m_InteractiveBurst < 4))
	{
		m_InteractiveBurst = HasLower ? m_InteractiveBurst + 1 : 0;
		return Interactive.Pop();
	}
	m_InteractiveBurst = 0;
	if(Normal.m_pFirst && (!Background.m_pFirst || m_NormalBurst < 2))
	{
		m_NormalBurst = Background.m_pFirst ? m_NormalBurst + 1 : 0;
		return Normal.Pop();
	}
	m_NormalBurst = 0;
	return Background.Pop();
}

void CJobPool::WorkerThread(void *pUser)
{
	auto &Worker = *static_cast<SWorker *>(pUser);
	Worker.m_pPool->RunLoop(Worker);
}

void CJobPool::FinishRun(std::shared_ptr<IJob> &pJob, bool Failed)
{
	const auto Continuation = pJob->m_Continuation.load(std::memory_order_relaxed);
	const bool Suspended = Continuation != IJob::EContinuation::NONE;
	if(!Failed && Suspended && m_pQueues->m_State == EState::RUNNING && pJob->IsAbortable())
	{
		// 与首次接纳一样，先发布队列身份，再把状态改为可撤回。取消抢先则由当前线程收尾。
		pJob->m_Queued.store(true);
		auto Expected = IJob::STATE_RUNNING;
		if(pJob->m_State.compare_exchange_strong(Expected, IJob::STATE_QUEUED))
		{
			// 生产者可能在检查 Continuation 之后刚好送来输入。只有交接成功才挂起。
			auto Waiting = IJob::EContinuation::WAIT_INPUT;
			if(pJob->m_Continuation.compare_exchange_strong(Waiting, IJob::EContinuation::SUSPENDED, std::memory_order_acq_rel))
				m_pQueues->m_Suspended.Push(std::move(pJob));
			else
			{
				pJob->m_Continuation.store(IJob::EContinuation::NONE, std::memory_order_relaxed);
				m_pQueues->m_aQueues[static_cast<size_t>(pJob->m_Priority)].Push(std::move(pJob));
			}
			return;
		}
		pJob->m_Queued.store(false, std::memory_order_relaxed);
	}
	auto Expected = IJob::STATE_RUNNING;
	const auto FinalState = Failed ? IJob::STATE_FAILED : Suspended ? IJob::STATE_ABORTED :
									  IJob::STATE_DONE;
	if(!pJob->m_State.compare_exchange_strong(Expected, FinalState))
		dbg_assert(Expected == IJob::STATE_ABORTED, "Unexpected job state after execution");
	pJob->PublishFinished();
}

void CJobPool::RunLoop(SWorker &Worker)
{
	std::shared_ptr<IJob> pJob;
	bool Failed = false;
	bool Published = false;
	bool HoldsRegularSlot = false;
	bool Wait = false;
	while(true)
	{
		std::shared_ptr<IJob> pCompleted;
		bool Draining = false;
		{
			const CLockScope LockScope(m_pQueues->m_Lock);
			if(Wait)
			{
				--m_pQueues->m_Waiting;
				--m_pQueues->m_Notified;
			}
			// 取消回调可能等待另一项作业退出。先发布完成，再等待关停方交还队列。
			if(pJob && !Published)
			{
				FinishRun(pJob, Failed);
				Published = pJob != nullptr;
			}
			Wait = m_pQueues->m_State == EState::CANCELLING;
			if(!Wait)
			{
				// 停机回调结束前保持登记和所有权不变，避免读到已析构的作业。
				pCompleted.swap(pJob);
				Published = false;
				Worker.m_pCurrent = nullptr;
				Draining = m_pQueues->m_State == EState::DRAINING;
				if(pCompleted && !Draining)
				{
					// 旧任务析构可能刷盘。释放前不预领交互任务，也不把自己登记为空闲线程。
					// 连续处理普通任务时仍合并归还和领取，省去一次加锁。
					const bool CanChainRegular = (HoldsRegularSlot || m_pQueues->m_FreeRegularSlots) &&
								     m_pQueues->RegularCount() && !m_pQueues->InteractiveCount();
					if(!CanChainRegular)
						continue;
				}

				if(HoldsRegularSlot)
					++m_pQueues->m_FreeRegularSlots;
				pJob = NextJob();
				Worker.m_pCurrent = pJob.get();
				if(!pJob && Draining)
					break;
				HoldsRegularSlot = !Draining && pJob && pJob->m_Priority != EJobPriority::INTERACTIVE;
				if(HoldsRegularSlot)
					--m_pQueues->m_FreeRegularSlots;
				// 原线程可能改领了交互作业，或刚把提前收到输入的作业送回就绪队列。
				if(pJob && !Draining)
					m_pQueues->WakeReady();
				Wait = !pJob;
			}
			if(Wait)
				++m_pQueues->m_Waiting;
		}

		// 析构和用户回调都可能再次提交作业。不要在队列锁内运行它们。
		pCompleted.reset();
		if(Wait)
		{
			sphore_wait(&m_pQueues->m_Semaphore);
			continue;
		}

		Failed = false;
		auto Expected = IJob::STATE_QUEUED;
		if(!pJob->m_State.compare_exchange_strong(Expected, IJob::STATE_RUNNING))
		{
			dbg_assert(Expected == IJob::STATE_ABORTED, "Job state invalid. Job was reused or uninitialized.");
			continue;
		}
		// 排队扫描后才允许取消的作业，在开始前再检查一次。
		if(Draining && CancelJob(*pJob))
		{
			pJob->m_State = IJob::STATE_ABORTED;
			continue;
		}
		try
		{
			if(pJob->State() != IJob::STATE_ABORTED)
				pJob->Run();
		}
		catch(const std::exception &Error)
		{
			Failed = true;
			ReportJobException(Error.what());
		}
		catch(...)
		{
			Failed = true;
			ReportJobException("unknown exception");
		}
	}
}

void CJobPool::Init(int NumThreads)
{
	dbg_assert(TryInit(NumThreads), "Job pool initialization failed");
}

bool CJobPool::TryInit(int NumThreads, THREAD_CREATE pfnCreate, EJobPoolPolicy Policy)
{
	if(NumThreads <= 0 || !pfnCreate)
		return false;
	{
		const CLockScope LockScope(m_pQueues->m_Lock);
		dbg_assert(m_pQueues->m_State == EState::STOPPED, "Job pool already running");
		try
		{
			// 启动前一次性固定槽位，线程入口借用的地址一直有效到 join。
			m_vWorkers.resize(NumThreads);
		}
		catch(...)
		{
			return false;
		}
		if(!sphore_try_init(&m_pQueues->m_Semaphore))
			return false;
		const int Reserved = Policy == EJobPoolPolicy::INTERACTIVE && NumThreads > 1 ? 1 : 0;
		m_pQueues->m_FreeRegularSlots = static_cast<size_t>(NumThreads - Reserved);
		m_pQueues->m_Waiting = 0;
		m_pQueues->m_Notified = 0;
		m_InteractiveBurst = m_NormalBurst = 0;
		m_pQueues->m_State = EState::RUNNING;
		for(int i = 0; i < NumThreads; ++i)
		{
			char aName[16];
			str_format(aName, sizeof(aName), "CJobPool W%d", i);
			auto &Worker = m_vWorkers[i];
			Worker.m_pPool = this;
			try
			{
				Worker.m_pThread = pfnCreate(WorkerThread, &Worker, aName);
			}
			catch(...)
			{
				Worker.m_pThread = nullptr;
			}
			if(!Worker.m_pThread)
			{
				// 新线程尚未取得队列锁。直接进入排空状态，释放锁后它们自行退出。
				m_pQueues->m_State = EState::DRAINING;
				break;
			}
		}
		if(m_pQueues->m_State == EState::RUNNING)
			return true;
	}
	JoinWorkers();
	return false;
}

void CJobPool::JoinWorkers()
{
	for(auto &Worker : m_vWorkers)
		if(Worker.m_pThread)
			thread_wait(Worker.m_pThread);
	const CLockScope LockScope(m_pQueues->m_Lock);
	m_vWorkers.clear();
	sphore_destroy(&m_pQueues->m_Semaphore);
	m_pQueues->m_State = EState::STOPPED;
}

void CJobPool::Shutdown()
{
	decltype(m_pQueues->m_aQueues) Queues;
	SQueue Suspended;
	{
		const CLockScope LockScope(m_pQueues->m_Lock);
		if(m_pQueues->m_State != EState::RUNNING)
			return;
		m_pQueues->m_State = EState::CANCELLING;
		Queues = std::exchange(m_pQueues->m_aQueues, {});
		Suspended = std::exchange(m_pQueues->m_Suspended, {});
	}

	// 先撤回仍在排队的任务，再通知运行中的任务。虚函数和最后一个引用的释放均在锁外。
	while(auto pJob = Suspended.Pop())
	{
		CancelJob(*pJob);
		pJob->m_State = IJob::STATE_ABORTED;
		pJob->PublishFinished();
	}
	for(auto &Queue : Queues)
	{
		SQueue Remaining;
		while(auto pJob = Queue.Pop())
		{
			if(CancelJob(*pJob))
			{
				pJob->m_State = IJob::STATE_ABORTED;
				pJob->PublishFinished();
			}
			else
				Remaining.Push(std::move(pJob));
		}
		Queue = std::move(Remaining);
	}
	for(auto &Worker : m_vWorkers)
		if(Worker.m_pCurrent)
			CancelJob(*Worker.m_pCurrent);

	{
		const CLockScope LockScope(m_pQueues->m_Lock);
		m_pQueues->m_aQueues = std::move(Queues);
		m_pQueues->m_State = EState::DRAINING;
		m_pQueues->WakeReady();
	}
	// 不可取消任务持有引擎资源，必须等到所有线程真正退出。
	JoinWorkers();
}

void CJobPool::Add(std::shared_ptr<IJob> pJob)
{
	(void)TryAdd(std::move(pJob));
}

bool CJobPool::TryAdd(std::shared_ptr<IJob> pJob)
{
	return TryAddJobs(std::span(&pJob, 1)) == 1;
}

size_t CJobPool::TryAddJobs(std::span<std::shared_ptr<IJob>> Jobs)
{
	if(Jobs.empty())
		return 0;
	SQueue Cancelled;
	size_t Accepted = 0;
	{
		const CLockScope LockScope(m_pQueues->m_Lock);
		if(m_pQueues->m_State == EState::RUNNING)
		{
			for(auto &pJob : Jobs)
			{
				if(!pJob || pJob->m_Submitted.test_and_set(std::memory_order_relaxed))
					break;
				if(static_cast<size_t>(pJob->m_Priority) >= m_pQueues->m_aQueues.size())
					pJob->m_Priority = EJobPriority::NORMAL;
				++Accepted;
				pJob->m_pQueues = m_pQueues;
				pJob->m_Queued.store(true);
				if(pJob->State() == IJob::STATE_ABORTED)
				{
					// 提交前或提交中已取消，同样消费该项，但不占用调度配额。
					pJob->m_Queued.store(false, std::memory_order_relaxed);
					pJob->PublishFinished();
					Cancelled.Push(std::move(pJob));
					continue;
				}
				m_pQueues->m_aQueues[static_cast<size_t>(pJob->m_Priority)].Push(std::move(pJob));
			}
			m_pQueues->WakeReady();
			if(!Cancelled.m_pFirst)
				return Accepted;
		}
	}
	if(Accepted)
	{
		// 最后一个所有者可能重新提交作业，逐项在锁外释放，避免递归析构长链。
		while(auto pCancelled = Cancelled.Pop())
			pCancelled.reset();
		return Accepted;
	}
	auto &pJob = Jobs.front();
	if(!pJob || pJob->m_Submitted.test_and_set(std::memory_order_relaxed))
		return 0;
	// 未接纳的不可取消任务保持原始状态，允许在任务池恢复后重试。
	if(CancelJob(*pJob))
	{
		pJob->m_State = IJob::STATE_ABORTED;
		pJob->PublishFinished();
	}
	else
		pJob->m_Submitted.clear(std::memory_order_relaxed);
	return 0;
}

bool CJobPool::PromoteJob(IJob &Job, EJobPriority Priority)
{
	const CLockScope LockScope(m_pQueues->m_Lock);
	if(m_pQueues->m_State != EState::RUNNING || !Job.m_Queued.load() || Job.m_pQueues.lock() != m_pQueues ||
		Job.State() != IJob::STATE_QUEUED || static_cast<size_t>(Priority) >= static_cast<size_t>(Job.m_Priority))
		return false;
	if(Job.m_Continuation.load(std::memory_order_relaxed) == IJob::EContinuation::SUSPENDED)
	{
		Job.m_Priority = Priority;
		return true;
	}
	auto pJob = m_pQueues->m_aQueues[static_cast<size_t>(Job.m_Priority)].Unlink(Job);
	Job.m_Priority = Priority;
	m_pQueues->m_aQueues[static_cast<size_t>(Priority)].Push(std::move(pJob));
	if(Priority == EJobPriority::INTERACTIVE)
		m_pQueues->WakeReady();
	return true;
}
