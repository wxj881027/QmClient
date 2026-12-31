// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include <base/sphore.h>
#include <base/thread.h>

#include <engine/shared/host_lookup.h>
#include <engine/shared/jobs.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <chrono>
#include <functional>
#include <future>
#include <stdexcept>
#include <utility>

static const int TEST_NUM_THREADS = 4;

class Jobs : public ::testing::Test
{
protected:
	CJobPool m_Pool;

	void SetUp() override
	{
		m_Pool.Init(TEST_NUM_THREADS);
	}

	void TearDown() override
	{
		m_Pool.Shutdown();
	}

	void Add(std::shared_ptr<IJob> pJob)
	{
		m_Pool.Add(std::move(pJob));
	}
};

class CJob : public IJob
{
	std::function<void()> m_JobFunction;
	void Run() override { m_JobFunction(); }

public:
	using IJob::FinishPreparation;
	using IJob::WaitFinishedUntil;
	CJob(std::function<void()> &&JobFunction, bool TimedWait = false) :
		IJob(EPriority::NORMAL, TimedWait), m_JobFunction(std::move(JobFunction)) {}

	void Abortable(bool Abortable)
	{
		IJob::Abortable(Abortable);
	}
};

TEST_F(Jobs, Constructor)
{
}

TEST_F(Jobs, Simple)
{
	Add(std::make_shared<CJob>([] {}));
}

TEST_F(Jobs, Wait)
{
	SEMAPHORE sphore;
	sphore_init(&sphore);
	Add(std::make_shared<CJob>([&] { sphore_signal(&sphore); }));
	sphore_wait(&sphore);
	sphore_destroy(&sphore);
}

TEST_F(Jobs, PublishesReadyResultsAndExceptionsToOneConsumer)
{
	CCompletionMask Ready;
	auto pResult = std::make_shared<CJob>([] {}, true);
	auto pFailure = std::make_shared<CJob>([] { throw std::runtime_error("failed"); }, true);
	pResult->NotifyOnCompletion(Ready.Bind(1));
	pFailure->NotifyOnCompletion(Ready.Bind(2));
	EXPECT_EQ(Ready.Take(), 0u);
	Add(pResult);
	Add(pFailure);
	const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	ASSERT_TRUE(pResult->WaitFinishedUntil(Deadline));
	ASSERT_TRUE(pFailure->WaitFinishedUntil(Deadline));
	m_Pool.Shutdown();
	EXPECT_EQ(Ready.Take(), 3u);
	EXPECT_EQ(pResult->State(), IJob::STATE_DONE);
	EXPECT_EQ(pFailure->State(), IJob::STATE_FAILED);
	EXPECT_EQ(Ready.Take(), 0u);
}

TEST_F(Jobs, AbortAbortable)
{
	auto pJob = std::make_shared<CJob>([&] {});
	pJob->Abortable(true);
	EXPECT_TRUE(pJob->IsAbortable());
	Add(pJob);
	EXPECT_TRUE(pJob->Abort());
	EXPECT_EQ(pJob->State(), IJob::STATE_ABORTED);
}

TEST(JobsPreparation, WithdrawsQueuedWorkButKeepsTheRunningProducer)
{
	std::promise<void> Started;
	std::promise<void> Release;
	auto Signal = Release.get_future();
	bool Completed = false;
	bool Redundant = false;
	CJobPool Pool;
	Pool.Init(1);
	auto pFirst = std::make_shared<CJob>([&] {
		Started.set_value();
		Completed = Signal.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
	});
	auto pSecond = std::make_shared<CJob>([&] { Redundant = true; });
	pFirst->Abortable(true);
	pSecond->Abortable(true);
	ASSERT_TRUE(Pool.TryAdd(pFirst));
	ASSERT_EQ(Started.get_future().wait_for(std::chrono::seconds(2)), std::future_status::ready);
	ASSERT_TRUE(Pool.TryAdd(pSecond));
	EXPECT_FALSE(pSecond->FinishPreparation());
	EXPECT_TRUE(pSecond->Finished());
	EXPECT_EQ(pSecond->State(), IJob::STATE_ABORTED);
	Release.set_value();
	ASSERT_TRUE(pFirst->FinishPreparation());
	EXPECT_TRUE(Completed);
	Pool.Shutdown();
	EXPECT_FALSE(Redundant);
}

TEST(JobsDeadline, WaitersOnlyObserveCompletionAfterTheRunningCallbackReturns)
{
	using namespace std::chrono_literals;
	using TClock = std::chrono::steady_clock;
	std::promise<void> Started;
	std::promise<void> Release;
	auto Signal = Release.get_future();
	int Value = 0;
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	auto pJob = std::make_shared<CJob>([&] {
		Started.set_value();
		if(Signal.wait_for(5s) == std::future_status::ready)
			Value = 41;
	},
		true);
	pJob->Abortable(true);
	ASSERT_TRUE(Pool.TryAdd(pJob));
	ASSERT_EQ(Started.get_future().wait_for(2s), std::future_status::ready);
	EXPECT_FALSE(pJob->WaitFinishedUntil(TClock::time_point::min()));
	EXPECT_FALSE(pJob->WaitFinishedUntil(TClock::now() + 1ms));
	EXPECT_EQ(pJob->State(), IJob::STATE_RUNNING);
	ASSERT_TRUE(pJob->Abort());
	EXPECT_FALSE(pJob->WaitFinishedUntil(TClock::now() + 1ms));
	const auto Wait = [pJob] { return pJob->WaitFinishedUntil(TClock::now() + 2s); };
	auto First = std::async(std::launch::async, Wait);
	auto Second = std::async(std::launch::async, Wait);
	Release.set_value();
	ASSERT_TRUE(First.get());
	ASSERT_TRUE(Second.get());
	ASSERT_TRUE(pJob->Finished());
	EXPECT_TRUE(pJob->WaitFinishedUntil(TClock::time_point::min()));
	EXPECT_EQ(pJob->State(), IJob::STATE_ABORTED);
	EXPECT_EQ(Value, 41);
}

TEST(JobsDeadline, AQueuedCancellationDoesNotWaitForAnUnrelatedWorker)
{
	using namespace std::chrono_literals;
	using TClock = std::chrono::steady_clock;
	std::promise<void> Started;
	std::promise<void> Release;
	auto Signal = Release.get_future();
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	auto pBlocker = std::make_shared<CJob>([&] {
		Started.set_value();
		(void)Signal.wait_for(5s);
	});
	ASSERT_TRUE(Pool.TryAdd(pBlocker));
	ASSERT_EQ(Started.get_future().wait_for(2s), std::future_status::ready);
	auto pJob = std::make_shared<CJob>([] { ADD_FAILURE() << "cancelled job ran"; }, true);
	pJob->Abortable(true);
	ASSERT_TRUE(Pool.TryAdd(pJob));
	std::promise<void> Waiting;
	auto Wait = std::async(std::launch::async, [&] {
		Waiting.set_value();
		return pJob->WaitFinishedUntil(TClock::now() + 3s);
	});
	ASSERT_EQ(Waiting.get_future().wait_for(1s), std::future_status::ready);
	EXPECT_TRUE(pJob->Abort());
	EXPECT_EQ(Wait.wait_for(1s), std::future_status::ready);
	Release.set_value();
	EXPECT_TRUE(Wait.get());
	EXPECT_EQ(pJob->State(), IJob::STATE_ABORTED);
}

TEST(JobsDeadline, ExceptionsAndRejectedJobsPublishTerminalStates)
{
	using namespace std::chrono_literals;
	CJobPool Pool;
	auto pRejected = std::make_shared<CJob>([] {}, true);
	pRejected->Abortable(true);
	EXPECT_FALSE(Pool.TryAdd(pRejected));
	EXPECT_TRUE(pRejected->WaitFinishedUntil(std::chrono::steady_clock::time_point::min()));
	EXPECT_EQ(pRejected->State(), IJob::STATE_ABORTED);

	ASSERT_TRUE(Pool.TryInit(1));
	auto pFailed = std::make_shared<CJob>([] { throw std::runtime_error("expected failure"); }, true);
	ASSERT_TRUE(Pool.TryAdd(pFailed));
	EXPECT_TRUE(pFailed->WaitFinishedUntil(std::chrono::steady_clock::now() + 2s));
	EXPECT_EQ(pFailed->State(), IJob::STATE_FAILED);
}

TEST_F(Jobs, AbortUnabortable)
{
	auto pJob = std::make_shared<CJob>([&] {});
	pJob->Abortable(false);
	EXPECT_FALSE(pJob->IsAbortable());
	Add(pJob);
	EXPECT_FALSE(pJob->Abort());
	EXPECT_NE(pJob->State(), IJob::STATE_ABORTED);
}

TEST_F(Jobs, LookupHost)
{
	static const char *HOST = "example.com";
	static const int NETTYPE = NETTYPE_ALL;
	auto pJob = std::make_shared<CHostLookup>(HOST, NETTYPE);

	EXPECT_STREQ(pJob->Hostname(), HOST);
	EXPECT_EQ(pJob->Nettype(), NETTYPE);

	Add(pJob);
	while(pJob->State() != IJob::STATE_DONE)
	{
		// yay, busy loop...
		thread_yield();
	}

	EXPECT_STREQ(pJob->Hostname(), HOST);
	EXPECT_EQ(pJob->Nettype(), NETTYPE);
	if(pJob->Result() == 0)
	{
		EXPECT_EQ(pJob->Addr().type & NETTYPE, pJob->Addr().type);
	}
}

TEST_F(Jobs, LookupHostWebsocket)
{
	static const char *HOST = "ws://example.com";
	static const int NETTYPE = NETTYPE_ALL;
	auto pJob = std::make_shared<CHostLookup>(HOST, NETTYPE);

	EXPECT_STREQ(pJob->Hostname(), HOST);
	EXPECT_EQ(pJob->Nettype(), NETTYPE);

	Add(pJob);
	while(pJob->State() != IJob::STATE_DONE)
	{
		// yay, busy loop...
		thread_yield();
	}

	EXPECT_STREQ(pJob->Hostname(), HOST);
	EXPECT_EQ(pJob->Nettype(), NETTYPE);
	if(pJob->Result() == 0)
	{
		EXPECT_EQ(pJob->Addr().type & (NETTYPE_WEBSOCKET_IPV4 | NETTYPE_WEBSOCKET_IPV6), pJob->Addr().type);
	}
}

TEST_F(Jobs, Many)
{
	std::atomic<int> ThreadsRunning(0);
	std::vector<std::shared_ptr<IJob>> vpJobs;
	SEMAPHORE sphore;
	sphore_init(&sphore);
	for(int i = 0; i < TEST_NUM_THREADS; i++)
	{
		std::shared_ptr<IJob> pJob = std::make_shared<CJob>([&] {
			int Prev = ThreadsRunning.fetch_add(1);
			if(Prev == TEST_NUM_THREADS - 1)
			{
				sphore_signal(&sphore);
			}
		});
		EXPECT_EQ(pJob->State(), IJob::STATE_QUEUED);
		vpJobs.push_back(pJob);
	}
	for(auto &pJob : vpJobs)
	{
		Add(pJob);
	}
	sphore_wait(&sphore);
	sphore_destroy(&sphore);
	TearDown();
	for(auto &pJob : vpJobs)
	{
		EXPECT_EQ(pJob->State(), IJob::STATE_DONE);
	}
	SetUp();
}

TEST(JobsShutdown, WaitsPastFormerTimeoutUntilRunningJobReturns)
{
	using namespace std::chrono_literals;
	CJobPool Pool;
	Pool.Init(1);
	std::promise<void> Started;
	std::promise<void> Release;
	auto ReleaseFuture = Release.get_future().share();
	auto pJob = std::make_shared<CJob>([&] {
		Started.set_value();
		ReleaseFuture.wait();
	});
	Pool.Add(pJob);
	const auto StartStatus = Started.get_future().wait_for(2s);
	EXPECT_EQ(StartStatus, std::future_status::ready);
	if(StartStatus != std::future_status::ready)
	{
		Release.set_value();
		Pool.Shutdown();
		return;
	}
	auto Shutdown = std::async(std::launch::async, [&] { Pool.Shutdown(); });
	// 超过原先 detach 的五秒边界，仍须等待持有引擎资源的作业返回。
	EXPECT_EQ(Shutdown.wait_for(5200ms), std::future_status::timeout);
	Release.set_value();
	EXPECT_EQ(Shutdown.wait_for(2s), std::future_status::ready);
	Shutdown.get();
	EXPECT_EQ(pJob->State(), IJob::STATE_DONE);
	// 关闭完整结束后可重新初始化，不能遗留访问上一轮信号量的线程。
	Pool.Init(1);
	auto pNextJob = std::make_shared<CJob>([] {});
	Pool.Add(pNextJob);
	Pool.Shutdown();
	EXPECT_EQ(pNextJob->State(), IJob::STATE_DONE);
}

TEST(JobsShutdown, CancelsRunningAndQueuedJobsBeforeReleasingResources)
{
	using namespace std::chrono_literals;
	CJobPool Pool;
	Pool.Init(1);
	std::promise<void> Started;
	std::promise<void> Release;
	auto ReleaseFuture = Release.get_future().share();
	auto pRunning = std::make_shared<CJob>([&] { Started.set_value(); ReleaseFuture.wait(); });
	pRunning->Abortable(true);
	Pool.Add(pRunning);
	const auto StartStatus = Started.get_future().wait_for(2s);
	EXPECT_EQ(StartStatus, std::future_status::ready);
	if(StartStatus != std::future_status::ready)
	{
		Release.set_value();
		Pool.Shutdown();
		return;
	}
	std::atomic<bool> QueuedRan{false};
	auto pQueued = std::make_shared<CJob>([&] { QueuedRan = true; });
	pQueued->Abortable(true);
	Pool.Add(pQueued);
	auto Shutdown = std::async(std::launch::async, [&] { Pool.Shutdown(); });
	const auto Deadline = std::chrono::steady_clock::now() + 2s;
	while(pRunning->State() != IJob::STATE_ABORTED && std::chrono::steady_clock::now() < Deadline)
		thread_yield();
	EXPECT_EQ(pRunning->State(), IJob::STATE_ABORTED);
	EXPECT_EQ(pQueued->State(), IJob::STATE_ABORTED);
	EXPECT_EQ(Shutdown.wait_for(0s), std::future_status::timeout);
	Release.set_value();
	EXPECT_EQ(Shutdown.wait_for(2s), std::future_status::ready);
	Shutdown.get();
	EXPECT_FALSE(QueuedRan);
	auto pRejected = std::make_shared<CJob>([&] { QueuedRan = true; });
	pRejected->Abortable(true);
	Pool.Add(pRejected);
	EXPECT_EQ(pRejected->State(), IJob::STATE_ABORTED);
	EXPECT_FALSE(QueuedRan);
}
