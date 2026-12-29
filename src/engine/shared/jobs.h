/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef ENGINE_SHARED_JOBS_H
#define ENGINE_SHARED_JOBS_H

#include <base/lock.h>
#include <base/sphore.h>
#include <base/thread.h>

#include <engine/completion_signal.h>
#include <engine/job_policy.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <memory>
#include <span>
#include <vector>

class CJobPool;

/**
 * A job which runs in a worker thread of a job pool.
 *
 * @see CJobPool
 */
class IJob
{
	friend class CJobPool;

public:
	using EPriority = EJobPriority;

	/**
	 * The state of a job in the job pool.
	 */
	enum EJobState
	{
		/**
		 * 尚未执行、已入队或正在等待下一批输入。
		 */
		STATE_QUEUED = 0,

		/**
		 * Job is currently running on a worker thread.
		 */
		STATE_RUNNING,

		/**
		 * Job was completed successfully.
		 */
		STATE_DONE,

		/**
		 * Job was aborted. Note the job may or may not still be running while
		 * in this state.
		 *
		 * @see IsAbortable
		 */
		STATE_ABORTED,

		// Run 已异常退出，输出可能不完整；不会再由 worker 修改。
		STATE_FAILED,
	};

private:
	CCompletionSignal m_CompletionSignal;
	std::shared_ptr<IJob> m_pNext;
	IJob *m_pPrevious = nullptr;
	// 首次接纳时写入一次，m_Queued 发布后才可读取。作业不持有池或队列的生命周期。
	struct SQueues;
	std::weak_ptr<SQueues> m_pQueues;
	struct STimedWait;
	std::unique_ptr<STimedWait> m_pTimedWait;
	EPriority m_Priority;
	std::atomic<EJobState> m_State;
	std::atomic<bool> m_Queued{false};
	std::atomic_flag m_Submitted = ATOMIC_FLAG_INIT;
	std::atomic<bool> m_Abortable;
	enum class ECompletion : unsigned char
	{
		PENDING,
		WAITING,
		FINISHED,
	};
	mutable std::atomic<ECompletion> m_Completion{ECompletion::PENDING};
	bool RegisterWaiter() const;
	void PublishFinished();
	void RemoveAbortedJob();

	// 一次提交可分多次执行。只有显式等待外部数据的作业会进入等待队列。
	enum class EContinuation : unsigned char
	{
		NONE,
		WAIT_INPUT, // Run 正在交还执行权，生产者可以直接交付信号。
		INPUT_READY,
		SUSPENDED, // 已交给等待队列，修改链表需要持有队列锁。
	};
	std::atomic<EContinuation> m_Continuation{EContinuation::NONE};

protected:
	/**
	 * Performs tasks in a worker thread.
	 */
	virtual void Run() = 0;

	// 仅限可取消任务。通常在输入锁下确认没有数据，登记等待后立即从 Run 返回。
	// 生产者在同一把锁下追加数据，再调用 SignalInput。单生产者也可等登记后的发布标记再发信号。
	// 信号早于 Run 返回也不会丢失。
	void WaitForInput();
	void SignalInput();

	// 仅限无外部依赖、不会挂起、允许取消的一次性 CPU 准备任务，由消费线程调用。
	// 未开始时原子撤队，调用方自行计算。已开始时只接收这份结果，不再重复计算。
	bool FinishPreparation();

	// 仅对构造时启用限时等待的作业有效。超时不会撤队、取消或改变任务状态。
	// 与 WaitFinished 一样，只能由任务池外的消费线程调用。
	bool WaitFinishedUntil(std::chrono::steady_clock::time_point Deadline) const;

	/**
	 * Sets whether this job can be aborted.
	 *
	 * @remark Has no effect if the job has already been aborted.
	 *
	 * @see IsAbortable
	 */
	void Abortable(bool Abortable);

public:
	explicit IJob(EPriority Priority = EPriority::NORMAL, bool TimedWait = false);
	virtual ~IJob();

	IJob(const IJob &Other) = delete;
	IJob &operator=(const IJob &Other) = delete;

	/**
	 * Returns the state of the job.
	 *
	 * @remark STATE_DONE / STATE_FAILED 发布后 worker 不再修改业务输出。
	 * STATE_FAILED 不证明业务成功；STATE_ABORTED 可能仍在运行。
	 * 具体任务若有独立的同步发布入口，其他访问遵循该入口的合同。
	 *
	 * @return State of the job.
	 */
	EJobState State() const;

	/**
	 * 返回作业是否处于成功、失败或取消终态。
	 *
	 * @return `true` if the job is done, `false` otherwise.
	 *
	 * @remark 取消作业可能仍在运行；Finished 另行确认 Run 已结束或已撤回。
	 * 基于通用状态判断业务成功时只接受 STATE_DONE。
	 */
	bool Done() const;

	// Run 已返回或已确认不再入队执行；单独的取消状态不能证明这一点。
	// 通用状态只以 STATE_DONE 判断成功；独立同步发布入口遵循其自身合同。
	bool Finished() const;

	// 提交前由唯一生产者绑定。结果已可读时才唤醒对应消费者。
	void NotifyOnCompletion(const CCompletionSignal &Signal) { m_CompletionSignal = Signal; }

	// 仅用于已接纳作业的资源回收。不能在同一任务池内阻塞等待依赖。
	void WaitFinished() const;

	/**
	 * Aborts the job, if it can be aborted.
	 *
	 * @return `true` if abort was accepted, `false` otherwise.
	 *
	 * @remark May be overridden to delegate abort to other jobs. Note that this
	 * function may be called from any thread and should be thread-safe.
	 */
	virtual bool Abort();

	/**
	 * Returns whether the job can be aborted. Jobs that are abortable may have
	 * their state set to `STATE_ABORTED` at any point if the job was aborted.
	 * The job state should be checked periodically in the `Run` function and the
	 * job should terminate at the earliest, safe opportunity when aborted.
	 * Scheduled jobs which are not abortable are guaranteed to fully complete
	 * before the job pool is shut down.
	 *
	 * @return `true` if the job can be aborted, `false` otherwise.
	 */
	bool IsAbortable() const;
};

// 取消方只在撤队期间临时持有队列与锁，任务池销毁或重启均不需要反向访问池对象。
struct IJob::SQueues
{
	struct SQueue
	{
		std::shared_ptr<IJob> m_pFirst;
		IJob *m_pLast = nullptr; // 队首拥有整条链，队尾只借用最后一项。
		size_t m_Size = 0;

		void Push(std::shared_ptr<IJob> pJob);
		std::shared_ptr<IJob> Unlink(IJob &Job);
		std::shared_ptr<IJob> Pop();
	};

	enum class EState
	{
		STOPPED,
		RUNNING,
		CANCELLING,
		DRAINING,
	};

	CLock m_Lock;
	EState m_State GUARDED_BY(m_Lock) = EState::STOPPED;
	std::array<SQueue, 3> m_aQueues GUARDED_BY(m_Lock);
	SQueue m_Suspended GUARDED_BY(m_Lock);
	SEMAPHORE m_Semaphore;
	// 任意线程均可领取交互作业。只有普通和后台作业需要占用下列名额。
	size_t m_FreeRegularSlots GUARDED_BY(m_Lock) = 0;
	// 等待总数包含已收到信号但还没重新取得队列锁的线程。
	size_t m_Waiting GUARDED_BY(m_Lock) = 0;
	size_t m_Notified GUARDED_BY(m_Lock) = 0;
	size_t InteractiveCount() const REQUIRES(m_Lock);
	size_t RegularCount() const REQUIRES(m_Lock);
	void WakeReady() REQUIRES(m_Lock);
};

/**
 * A job pool which runs jobs in one or more worker threads.
 *
 * @see IJob
 */
class CJobPool
{
	using SQueues = IJob::SQueues;
	using SQueue = SQueues::SQueue;
	using EState = SQueues::EState;

	struct SWorker
	{
		CJobPool *m_pPool = nullptr;
		void *m_pThread = nullptr;
		// 所有权在 RunLoop 栈内。只在队列锁下更新，关停取消阶段保持指针和所有权不变。
		IJob *m_pCurrent = nullptr;
	};

	const std::shared_ptr<SQueues> m_pQueues = std::make_shared<SQueues>();
	std::vector<SWorker> m_vWorkers;
	unsigned m_InteractiveBurst GUARDED_BY(m_pQueues->m_Lock) = 0;
	unsigned m_NormalBurst GUARDED_BY(m_pQueues->m_Lock) = 0;

	std::shared_ptr<IJob> NextJob() REQUIRES(m_pQueues->m_Lock);
	void FinishRun(std::shared_ptr<IJob> &pJob, bool Failed) REQUIRES(m_pQueues->m_Lock);
	static void WorkerThread(void *pUser);
	void RunLoop(SWorker &Worker) REQUIRES(!m_pQueues->m_Lock);
	void JoinWorkers() REQUIRES(!m_pQueues->m_Lock);

public:
	CJobPool() = default;
	CJobPool(const CJobPool &) = delete;
	CJobPool &operator=(const CJobPool &) = delete;
	~CJobPool();

	/**
	 * Initializes the job pool with the given number of worker threads.
	 *
	 * @param NumThreads The number of worker threads.
	 *
	 * @remark Must be called on the main thread.
	 */
	void Init(int NumThreads) REQUIRES(!m_pQueues->m_Lock);

	// 失败时回收已启动线程并恢复关闭状态；可在主线程重新尝试。
	bool TryInit(int NumThreads, THREAD_CREATE pfnCreate = thread_try_init, EJobPoolPolicy Policy = EJobPoolPolicy::THROUGHPUT) REQUIRES(!m_pQueues->m_Lock);

	/**
	 * Shuts down the job pool. Aborts all abortable jobs. Then waits for all
	 * worker threads to complete all remaining queued jobs and terminate.
	 *
	 * @remark Must be called on the main thread.
	 */
	void Shutdown() REQUIRES(!m_pQueues->m_Lock);

	/**
	 * Adds a job to the queue of the job pool.
	 *
	 * @param pJob The job to enqueue.
	 *
	 * @remark If the job pool is already shutting down, no additional jobs
	 * will be enqueue anymore. Abortable jobs will immediately be aborted.
	 */
	void Add(std::shared_ptr<IJob> pJob) REQUIRES(!m_pQueues->m_Lock);
	bool TryAdd(std::shared_ptr<IJob> pJob) REQUIRES(!m_pQueues->m_Lock);
	// 顺序接纳并移走一个前缀，返回接纳数量。拒绝首项后的作业仍由提交方持有。
	size_t TryAddJobs(std::span<std::shared_ptr<IJob>> Jobs) REQUIRES(!m_pQueues->m_Lock);
	// 已经领取、撤回或属于其他池的作业不再动队列。
	bool PromoteJob(IJob &Job, EJobPriority Priority) REQUIRES(!m_pQueues->m_Lock);
};
#endif
