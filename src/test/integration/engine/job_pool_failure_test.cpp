#include <engine/client/replay_save.h>
#include <engine/shared/jobs.h>

#include <gtest/gtest.h>
#include <test/support/job_wait.h>

#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <new>
#include <span>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace
{
	class CFunctionJob : public IJob
	{
		std::function<void()> m_Function;
		void Run() override { m_Function(); }

	public:
		explicit CFunctionJob(std::function<void()> Function, bool CanAbort = false, EPriority Priority = EPriority::NORMAL) :
			IJob(Priority), m_Function(std::move(Function)) { Abortable(CanAbort); }

		using IJob::Abortable;
	};

	class JobPoolFailure : public ::testing::Test
	{
	protected:
		CJobPool m_Pool;
		bool m_Started = false;
		void SetUp() override
		{
			m_Started = m_Pool.TryInit(1);
			ASSERT_TRUE(m_Started);
		}
		void TearDown() override
		{
			if(m_Started)
				m_Pool.Shutdown();
		}
	};

	struct SJobGate
	{
		std::promise<void> m_Started;
		std::promise<void> m_Release;
		std::shared_future<void> m_Released = m_Release.get_future().share();
		std::atomic<bool> m_TimedOut{false};

		void Block()
		{
			m_Started.set_value();
			m_TimedOut = m_Released.wait_for(std::chrono::seconds(5)) != std::future_status::ready;
		}

		bool Entered() { return m_Started.get_future().wait_for(std::chrono::seconds(2)) == std::future_status::ready; }
	};
}

TEST_F(JobPoolFailure, InteractiveJobsOvertakeQueuedWorkWithoutStarvingOtherPriorities)
{
	using EPriority = IJob::EPriority;
	auto pGate = std::make_shared<SJobGate>();
	ASSERT_TRUE(m_Pool.TryAdd(std::make_shared<CFunctionJob>([pGate] { pGate->Block(); })));
	ASSERT_TRUE(pGate->Entered());

	// 先填满三个优先级，再放行唯一的线程，使调度顺序不依赖机器速度。
	auto pOrder = std::make_shared<std::vector<int>>();
	const auto Add = [&](int Id, EPriority Priority) {
		return m_Pool.TryAdd(std::make_shared<CFunctionJob>([pOrder, Id] { pOrder->push_back(Id); }, false, Priority));
	};
	for(int i = 0; i < 3; ++i)
		ASSERT_TRUE(Add(200 + i, EPriority::BACKGROUND));
	for(int i = 0; i < 10; ++i)
		ASSERT_TRUE(Add(100 + i, EPriority::NORMAL));
	for(int i = 0; i < 40; ++i)
		ASSERT_TRUE(Add(i, EPriority::INTERACTIVE));
	auto pLast = std::make_shared<CFunctionJob>([] {}, false, EPriority::INTERACTIVE);
	ASSERT_TRUE(m_Pool.TryAdd(pLast));
	pGate->m_Release.set_value();
	ASSERT_TRUE(WaitForJobFinished(*pLast));
	m_Pool.Shutdown();
	m_Started = false;

	EXPECT_FALSE(pGate->m_TimedOut.load());
	ASSERT_EQ(pOrder->size(), 53u);
	EXPECT_EQ(pOrder->front(), 0);
	int Next[] = {0, 100, 200};
	for(size_t Index = 0; Index < pOrder->size(); ++Index)
	{
		const int Id = (*pOrder)[Index];
		ASSERT_GE(Id, 0);
		ASSERT_LT(Id, 300);
		EXPECT_EQ(Id, Next[Id / 100]++);
		if(Index == 4)
			EXPECT_GT(Next[1], 100);
		if(Index == 14)
			EXPECT_GT(Next[2], 200);
	}
	EXPECT_EQ(Next[0], 40);
	EXPECT_EQ(Next[1], 110);
	EXPECT_EQ(Next[2], 203);
}

TEST_F(JobPoolFailure, DuplicateSubmissionAcrossPoolsDoesNotRelinkQueuedOrRunningWork)
{
	CJobPool Other;
	ASSERT_TRUE(Other.TryInit(1));
	auto pGate = std::make_shared<SJobGate>();
	auto pRunning = std::make_shared<CFunctionJob>([pGate] { pGate->Block(); });
	ASSERT_TRUE(m_Pool.TryAdd(pRunning));
	ASSERT_TRUE(pGate->Entered());
	EXPECT_FALSE(Other.TryAdd(pRunning));

	auto pRuns = std::make_shared<std::atomic<int>>(0);
	auto pHead = std::make_shared<CFunctionJob>([pRuns] { ++*pRuns; });
	auto pTail = std::make_shared<CFunctionJob>([pRuns] { ++*pRuns; });
	ASSERT_TRUE(m_Pool.TryAdd(pHead));
	ASSERT_TRUE(m_Pool.TryAdd(pTail));
	EXPECT_FALSE(Other.TryAdd(pHead));
	EXPECT_FALSE(m_Pool.TryAdd(pTail));
	pGate->m_Release.set_value();
	ASSERT_TRUE(WaitForJobFinished(*pTail));
	EXPECT_FALSE(Other.TryAdd(pTail));
	EXPECT_EQ(pHead->State(), IJob::STATE_DONE);
	EXPECT_EQ(pTail->State(), IJob::STATE_DONE);
	EXPECT_EQ(pRuns->load(), 2);
	EXPECT_FALSE(pGate->m_TimedOut.load());
}

TEST_F(JobPoolFailure, BatchAdmissionStopsAtDuplicateAndPreservesUntouchedSuffix)
{
	auto pRuns = std::make_shared<std::atomic<int>>(0);
	auto pFirst = std::make_shared<CFunctionJob>([pRuns] { ++*pRuns; });
	auto pLater = std::make_shared<CFunctionJob>([pRuns] { *pRuns += 10; });
	std::array<std::shared_ptr<IJob>, 3> apBatch{pFirst, pFirst, pLater};
	ASSERT_EQ(m_Pool.TryAddJobs(apBatch), 1u);
	EXPECT_FALSE(apBatch[0]);
	EXPECT_EQ(apBatch[1], pFirst);
	EXPECT_EQ(apBatch[2], pLater);
	ASSERT_TRUE(WaitForJobFinished(*pFirst));
	EXPECT_EQ(pRuns->load(), 1);
	EXPECT_EQ(pLater->State(), IJob::STATE_QUEUED);
	ASSERT_EQ(m_Pool.TryAddJobs(std::span(apBatch).last(1)), 1u);
	ASSERT_TRUE(WaitForJobFinished(*pLater));
	EXPECT_EQ(pRuns->load(), 11);
}

TEST_F(JobPoolFailure, PromotionRelinksQueuedJobsInOrderAndRejectsForeignRunningOrAbortedJobs)
{
	using EPriority = IJob::EPriority;
	auto pGate = std::make_shared<SJobGate>();
	auto pRunning = std::make_shared<CFunctionJob>([pGate] { pGate->Block(); });
	ASSERT_TRUE(m_Pool.TryAdd(pRunning));
	ASSERT_TRUE(pGate->Entered());
	auto pOrder = std::make_shared<std::vector<int>>();
	const auto Make = [&](int Id, EPriority Priority) {
		return std::make_shared<CFunctionJob>([pOrder, Id] { pOrder->push_back(Id); }, true, Priority);
	};
	auto pHead = Make(1, EPriority::BACKGROUND);
	auto pMiddle = Make(2, EPriority::BACKGROUND);
	auto pTail = Make(3, EPriority::BACKGROUND);
	auto pCancelled = Make(4, EPriority::NORMAL);
	auto pLast = Make(5, EPriority::BACKGROUND);
	std::array<std::shared_ptr<IJob>, 5> apBatch{pHead, pMiddle, pTail, pCancelled, Make(0, EPriority::INTERACTIVE)};
	ASSERT_EQ(m_Pool.TryAddJobs(apBatch), apBatch.size());
	CJobPool Other;
	ASSERT_TRUE(Other.TryInit(1));
	EXPECT_FALSE(Other.PromoteJob(*pMiddle, EPriority::INTERACTIVE));
	EXPECT_FALSE(m_Pool.PromoteJob(*pRunning, EPriority::INTERACTIVE));
	ASSERT_TRUE(pCancelled->Abort());
	EXPECT_FALSE(m_Pool.PromoteJob(*pCancelled, EPriority::INTERACTIVE));
	EXPECT_TRUE(m_Pool.PromoteJob(*pMiddle, EPriority::NORMAL));
	EXPECT_TRUE(m_Pool.PromoteJob(*pMiddle, EPriority::INTERACTIVE));
	EXPECT_FALSE(m_Pool.PromoteJob(*pMiddle, EPriority::NORMAL));
	EXPECT_TRUE(m_Pool.PromoteJob(*pTail, EPriority::INTERACTIVE));
	EXPECT_TRUE(m_Pool.PromoteJob(*pHead, EPriority::NORMAL));
	ASSERT_TRUE(m_Pool.TryAdd(pLast));
	pGate->m_Release.set_value();
	ASSERT_TRUE(WaitForJobFinished(*pLast));
	EXPECT_FALSE(pGate->m_TimedOut.load());
	EXPECT_TRUE(pCancelled->Finished());
	EXPECT_FALSE(m_Pool.PromoteJob(*pLast, EPriority::INTERACTIVE));
	m_Pool.Shutdown();
	m_Started = false;
	EXPECT_EQ(*pOrder, (std::vector<int>{0, 2, 3, 1, 5}));
}

TEST_F(JobPoolFailure, StandardExceptionPublishesFailedOnlyAfterStackUnwind)
{
	auto pUnwound = std::make_shared<std::atomic<bool>>(false);
	auto pJob = std::make_shared<CFunctionJob>([pUnwound] {
		struct CScope
		{
			std::atomic<bool> &m_Unwound;
			~CScope() { m_Unwound = true; }
		} Scope{*pUnwound};
		throw std::bad_alloc();
	});
	ASSERT_TRUE(m_Pool.TryAdd(pJob));
	ASSERT_TRUE(WaitForJobFinished(*pJob));
	EXPECT_EQ(pJob->State(), IJob::STATE_FAILED);
	EXPECT_TRUE(pJob->Done());
	EXPECT_TRUE(pUnwound->load());
	EXPECT_FALSE(pJob->IsAbortable());
}

TEST_F(JobPoolFailure, UnknownExceptionDoesNotStopNextQueuedJob)
{
	auto pFailed = std::make_shared<CFunctionJob>([] { throw 7; });
	auto pNextRan = std::make_shared<std::atomic<bool>>(false);
	auto pNext = std::make_shared<CFunctionJob>([pNextRan] { *pNextRan = true; });
	ASSERT_TRUE(m_Pool.TryAdd(pFailed));
	ASSERT_TRUE(m_Pool.TryAdd(pNext));
	ASSERT_TRUE(WaitForJobFinished(*pNext));
	EXPECT_EQ(pFailed->State(), IJob::STATE_FAILED);
	EXPECT_EQ(pNext->State(), IJob::STATE_DONE);
	EXPECT_TRUE(pNextRan->load());
}

TEST_F(JobPoolFailure, SuccessRemainsDoneAndConstructorIsNotFinished)
{
	auto pJob = std::make_shared<CFunctionJob>([] {});
	EXPECT_FALSE(pJob->Done());
	EXPECT_FALSE(pJob->Finished());
	ASSERT_TRUE(m_Pool.TryAdd(pJob));
	ASSERT_TRUE(WaitForJobFinished(*pJob));
	EXPECT_EQ(pJob->State(), IJob::STATE_DONE);
}

TEST_F(JobPoolFailure, CancellationDoesNotClaimWorkerExitBeforeRunUnwinds)
{
	std::promise<void> Started;
	std::promise<void> Release;
	auto Released = Release.get_future().share();
	std::atomic<bool> TimedOut{false};
	auto pJob = std::make_shared<CFunctionJob>([&] {
		Started.set_value();
		TimedOut = Released.wait_for(std::chrono::seconds(5)) != std::future_status::ready;
		throw std::runtime_error("cancelled worker unwound");
	},
		true);
	ASSERT_TRUE(m_Pool.TryAdd(pJob));
	const bool Entered = Started.get_future().wait_for(std::chrono::seconds(2)) == std::future_status::ready;
	EXPECT_TRUE(Entered);
	EXPECT_TRUE(pJob->Abort());
	EXPECT_TRUE(pJob->Done());
	EXPECT_FALSE(pJob->Finished());
	Release.set_value();
	m_Pool.Shutdown();
	m_Started = false;
	EXPECT_FALSE(TimedOut);
	EXPECT_EQ(pJob->State(), IJob::STATE_ABORTED);
	EXPECT_TRUE(pJob->Finished());
}

TEST_F(JobPoolFailure, FailedReplayQueueHeadIsConsumedOnceAndDoesNotBlockNextResult)
{
	auto pFailed = std::make_shared<CFunctionJob>([] { throw std::bad_alloc(); });
	auto pNext = std::make_shared<CFunctionJob>([] {});
	ASSERT_TRUE(m_Pool.TryAdd(pFailed));
	ASSERT_TRUE(m_Pool.TryAdd(pNext));
	ASSERT_TRUE(WaitForJobFinished(*pNext));
	std::deque<std::shared_ptr<CFunctionJob>> Jobs{pFailed, pNext};
	int Failed = 0, Succeeded = 0;
	const auto Notify = [&](const auto &pJob) {
		if(pJob->State() == IJob::STATE_DONE)
			++Succeeded;
		else
			++Failed;
	};
	EXPECT_TRUE(replay_save::ConsumeCompleted(Jobs, Notify));
	EXPECT_TRUE(replay_save::ConsumeCompleted(Jobs, Notify));
	EXPECT_FALSE(replay_save::ConsumeCompleted(Jobs, Notify));
	EXPECT_EQ(Failed, 1);
	EXPECT_EQ(Succeeded, 1);
	EXPECT_TRUE(Jobs.empty());
}

TEST_F(JobPoolFailure, ShutdownDrainsNonAbortableFailureAndPoolCanBeReinitialized)
{
	auto pFailed = std::make_shared<CFunctionJob>([] { throw 7; });
	ASSERT_TRUE(m_Pool.TryAdd(pFailed));
	m_Pool.Shutdown();
	m_Started = false;
	EXPECT_EQ(pFailed->State(), IJob::STATE_FAILED);
	m_Started = m_Pool.TryInit(1);
	ASSERT_TRUE(m_Started);
	auto pNext = std::make_shared<CFunctionJob>([] {});
	ASSERT_TRUE(m_Pool.TryAdd(pNext));
	ASSERT_TRUE(WaitForJobFinished(*pNext));
	EXPECT_EQ(pNext->State(), IJob::STATE_DONE);
}

TEST_F(JobPoolFailure, QueuedCancellationNeverRunsAndFinishesBookkeeping)
{
	auto pGate = std::make_shared<SJobGate>();
	auto pBlocked = std::make_shared<CFunctionJob>([pGate] {
		pGate->m_Started.set_value();
		pGate->m_TimedOut = pGate->m_Released.wait_for(std::chrono::seconds(5)) != std::future_status::ready;
	});
	ASSERT_TRUE(m_Pool.TryAdd(pBlocked));
	const bool Entered = pGate->m_Started.get_future().wait_for(std::chrono::seconds(2)) == std::future_status::ready;
	EXPECT_TRUE(Entered);
	auto pRan = std::make_shared<std::atomic<bool>>(false);
	auto pCancelled = std::make_shared<CFunctionJob>([pRan] { *pRan = true; }, true);
	ASSERT_TRUE(m_Pool.TryAdd(pCancelled));
	EXPECT_TRUE(pCancelled->Abort());
	EXPECT_FALSE(pCancelled->Finished());
	pGate->m_Release.set_value();
	m_Pool.Shutdown();
	m_Started = false;
	EXPECT_FALSE(pGate->m_TimedOut.load());
	EXPECT_FALSE(pRan->load());
	EXPECT_EQ(pCancelled->State(), IJob::STATE_ABORTED);
	EXPECT_TRUE(pCancelled->Finished());
}

TEST_F(JobPoolFailure, ShutdownCancellationAfterQueueScanSkipsRun)
{
	auto pGate = std::make_shared<SJobGate>();
	auto pRunning = std::make_shared<CFunctionJob>([pGate] {
		pGate->m_Started.set_value();
		pGate->m_TimedOut = pGate->m_Released.wait_for(std::chrono::seconds(5)) != std::future_status::ready;
	},
		true);
	ASSERT_TRUE(m_Pool.TryAdd(pRunning));
	ASSERT_EQ(pGate->m_Started.get_future().wait_for(std::chrono::seconds(2)), std::future_status::ready);
	auto pRan = std::make_shared<std::atomic<bool>>(false);
	auto pNext = std::make_shared<CFunctionJob>([pRan] { *pRan = true; });
	ASSERT_TRUE(m_Pool.TryAdd(pNext));

	auto Release = std::async(std::launch::async, [pGate, pRunning, pNext] {
		const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
		while(pRunning->State() != IJob::STATE_ABORTED && std::chrono::steady_clock::now() < Deadline)
			std::this_thread::yield();
		const bool Cancelled = pRunning->State() == IJob::STATE_ABORTED;
		// 关停在取消运行作业之前已扫过队列，下一项由 worker 补发取消。
		if(Cancelled)
			pNext->Abortable(true);
		pGate->m_Release.set_value();
		return Cancelled;
	});
	m_Pool.Shutdown();
	m_Started = false;

	EXPECT_TRUE(Release.get());
	EXPECT_FALSE(pGate->m_TimedOut.load());
	EXPECT_FALSE(pRan->load());
	EXPECT_EQ(pNext->State(), IJob::STATE_ABORTED);
	EXPECT_TRUE(pNext->Finished());
}

TEST_F(JobPoolFailure, RejectedNonAbortablePreparationCanBeRetriedOnReopenedPool)
{
	m_Pool.Shutdown();
	m_Started = false;
	auto pRuns = std::make_shared<std::atomic<int>>(0);
	auto pJob = std::make_shared<CFunctionJob>([pRuns] { ++*pRuns; });
	EXPECT_FALSE(m_Pool.TryAdd(pJob));
	EXPECT_EQ(pJob->State(), IJob::STATE_QUEUED);
	EXPECT_FALSE(pJob->Finished());
	m_Started = m_Pool.TryInit(1);
	ASSERT_TRUE(m_Started);
	ASSERT_TRUE(m_Pool.TryAdd(pJob));
	ASSERT_TRUE(WaitForJobFinished(*pJob));
	EXPECT_EQ(pJob->State(), IJob::STATE_DONE);
	EXPECT_EQ(pRuns->load(), 1);
}

TEST_F(JobPoolFailure, ShutdownAllowsWorkerResubmissionDuringCancellationAndDrainsEachQueue)
{
	class CReleaseWorkerOnAbort final : public CFunctionJob
	{
		std::shared_ptr<SJobGate> m_pGate;
		std::shared_future<void> m_Resubmitted;

	public:
		bool m_Responsive = false;
		CReleaseWorkerOnAbort(std::shared_ptr<SJobGate> pGate, std::shared_future<void> Resubmitted) :
			CFunctionJob([] {}, true, EPriority::INTERACTIVE),
			m_pGate(std::move(pGate)), m_Resubmitted(std::move(Resubmitted)) {}

		bool Abort() override
		{
			m_pGate->m_Release.set_value();
			// 关停回调尚未返回，worker 也必须能再次进入同一任务池并收到拒绝。
			m_Responsive = m_Resubmitted.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
			throw std::runtime_error("abort callback failed after notifying worker");
		}
	};

	auto pGate = std::make_shared<SJobGate>();
	auto pResubmitted = std::make_shared<std::promise<void>>();
	auto pRejected = std::make_shared<CFunctionJob>([] {}, true);
	auto pCancel = std::make_shared<CReleaseWorkerOnAbort>(pGate, pResubmitted->get_future().share());
	auto pWorker = std::make_shared<CFunctionJob>([this, pGate, pRejected, pResubmitted] {
		pGate->Block();
		if(!m_Pool.TryAdd(pRejected))
			pResubmitted->set_value();
	});
	ASSERT_TRUE(m_Pool.TryAdd(pWorker));
	ASSERT_TRUE(pGate->Entered());
	ASSERT_TRUE(m_Pool.TryAdd(pCancel));
	auto pRan = std::make_shared<std::atomic<int>>(0);
	std::vector<std::shared_ptr<CFunctionJob>> vRequired, vAbortable;
	for(auto Priority : {IJob::EPriority::INTERACTIVE, IJob::EPriority::NORMAL, IJob::EPriority::BACKGROUND})
	{
		vAbortable.push_back(std::make_shared<CFunctionJob>([pRan] { *pRan += 100; }, true, Priority));
		vRequired.push_back(std::make_shared<CFunctionJob>([pRan] { ++*pRan; }, false, Priority));
		ASSERT_TRUE(m_Pool.TryAdd(vAbortable.back()));
		ASSERT_TRUE(m_Pool.TryAdd(vRequired.back()));
	}
	m_Pool.Shutdown();
	m_Started = false;
	EXPECT_FALSE(pGate->m_TimedOut.load());
	EXPECT_TRUE(pCancel->m_Responsive);
	EXPECT_EQ(pWorker->State(), IJob::STATE_DONE);
	EXPECT_EQ(pRan->load(), 3);
	vAbortable.push_back(pCancel);
	vAbortable.push_back(pRejected);
	for(const auto &pJob : vAbortable)
	{
		EXPECT_EQ(pJob->State(), IJob::STATE_ABORTED);
		EXPECT_TRUE(pJob->Finished());
	}
	for(const auto &pJob : vRequired)
	{
		EXPECT_EQ(pJob->State(), IJob::STATE_DONE);
		EXPECT_TRUE(pJob->Finished());
	}
}
