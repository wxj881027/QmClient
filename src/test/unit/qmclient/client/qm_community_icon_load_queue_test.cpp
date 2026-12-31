#include <engine/shared/jobs.h>

#include <game/client/components/qmclient/community_icon_scan.h>

#include <gtest/gtest.h>

#include <memory>
#include <new>
#include <stdexcept>
#include <vector>

namespace
{
	using CQueue = qm_community_icons::CLoadQueue<int>;
	bool Enqueue(CQueue &Queue, int Id)
	{
		return Queue.Enqueue([=] { return std::make_shared<int>(Id); });
	}
}

TEST(QmCommunityIconLoadQueue, RegistrationOwnsJobBeforeAnyExternalSubmission)
{
	CQueue Queue;
	auto pJob = std::make_shared<int>(7);
	std::weak_ptr<int> Weak = pJob;
	ASSERT_TRUE(Queue.Enqueue([&] { return pJob; }));
	pJob.reset();
	EXPECT_FALSE(Weak.expired());
	EXPECT_EQ(Queue.Submitted(), 0u);
	int Calls = 0;
	Queue.SubmitPending(4, [&](const auto &pSubmitted) {
		++Calls;
		EXPECT_EQ(Queue.Front(), pSubmitted);
		EXPECT_EQ(Queue.Size(), 1u);
		return true;
	});
	EXPECT_EQ(Calls, 1);
	EXPECT_EQ(Queue.Submitted(), 1u);
	Queue.PopFront();
	EXPECT_TRUE(Weak.expired());
}

TEST(QmCommunityIconLoadQueue, RetainedResultsOccupyAllSlotsUntilConsumed)
{
	CQueue Queue;
	for(int Id = 0; Id < 7; ++Id)
		ASSERT_TRUE(Enqueue(Queue, Id));
	std::vector<int> Submitted;
	const auto Submit = [&](const auto &pJob) { Submitted.push_back(*pJob); return true; };
	Queue.SubmitPending(4, Submit);
	Queue.SubmitPending(4, Submit);
	EXPECT_EQ(Submitted, (std::vector<int>{0, 1, 2, 3}));
	EXPECT_EQ(Queue.Submitted(), 4u);
	Queue.PopFront();
	Queue.SubmitPending(4, Submit);
	EXPECT_EQ(Submitted, (std::vector<int>{0, 1, 2, 3, 4}));
	EXPECT_EQ(Queue.Submitted(), 4u);
}

TEST(QmCommunityIconLoadQueue, ZeroBudgetDoesNotStartQueuedJobs)
{
	CQueue Queue;
	ASSERT_TRUE(Enqueue(Queue, 1));
	int Calls = 0;
	Queue.SubmitPending(0, [&](const auto &) { ++Calls; return true; });
	EXPECT_EQ(Calls, 0);
	EXPECT_EQ(Queue.Submitted(), 0u);
	EXPECT_EQ(Queue.Size(), 1u);
}

TEST(QmCommunityIconLoadQueue, RejectedSubmissionRetainsObserverAndRetriesInOrder)
{
	CQueue Queue;
	ASSERT_TRUE(Enqueue(Queue, 1));
	ASSERT_TRUE(Enqueue(Queue, 2));
	std::vector<int> Attempts;
	Queue.SubmitPending(4, [&](const auto &pJob) { Attempts.push_back(*pJob); return false; });
	EXPECT_EQ(Queue.Submitted(), 0u);
	EXPECT_EQ(Queue.Size(), 2u);
	EXPECT_EQ(Attempts, (std::vector<int>{1}));
	Queue.SubmitPending(4, [&](const auto &pJob) { Attempts.push_back(*pJob); return true; });
	EXPECT_EQ(Attempts, (std::vector<int>{1, 1, 2}));
	EXPECT_EQ(Queue.Submitted(), 2u);
}

TEST(QmCommunityIconLoadQueue, ThrowingSubmissionLeavesJobAvailableForRetry)
{
	CQueue Queue;
	ASSERT_TRUE(Enqueue(Queue, 3));
	Queue.SubmitPending(4, [](const auto &) -> bool { throw std::runtime_error("not accepted"); });
	EXPECT_EQ(Queue.Submitted(), 0u);
	EXPECT_EQ(*Queue.Front(), 3);
	Queue.SubmitPending(4, [](const auto &) { return true; });
	EXPECT_EQ(Queue.Submitted(), 1u);
}

TEST(QmCommunityIconLoadQueue, FactoryFailureOrNullDoesNotDisturbExistingObserver)
{
	CQueue Queue;
	ASSERT_TRUE(Enqueue(Queue, 1));
	EXPECT_FALSE(Queue.Enqueue([]() -> std::shared_ptr<int> { throw std::bad_alloc(); }));
	EXPECT_FALSE(Queue.Enqueue([] { return std::shared_ptr<int>{}; }));
	EXPECT_EQ(Queue.Size(), 1u);
	EXPECT_EQ(*Queue.Front(), 1);
}

TEST(QmCommunityIconLoadQueue, ClearReleasesUnsubmittedJobsAndResetsAdmission)
{
	CQueue Queue;
	ASSERT_TRUE(Enqueue(Queue, 1));
	Queue.PopFront();
	EXPECT_EQ(Queue.Submitted(), 0u);
	ASSERT_TRUE(Enqueue(Queue, 2));
	Queue.SubmitPending(4, [](const auto &) { return true; });
	Queue.Clear();
	EXPECT_TRUE(Queue.Empty());
	EXPECT_EQ(Queue.Submitted(), 0u);
	ASSERT_TRUE(Enqueue(Queue, 3));
	Queue.SubmitPending(1, [](const auto &) { return true; });
	EXPECT_EQ(Queue.Submitted(), 1u);
}

TEST(QmCommunityIconLoadQueue, FullCacheListContinuesBeyondFirstAdmissionBatch)
{
	CQueue Queue;
	for(int Id = 0; Id < 13; ++Id)
		ASSERT_TRUE(Enqueue(Queue, Id));
	std::vector<int> Submitted;
	for(int Id = 0; Id < 13; ++Id)
	{
		Queue.SubmitPending(4, [&](const auto &pJob) { Submitted.push_back(*pJob); return true; });
		ASSERT_FALSE(Queue.Empty());
		ASSERT_GT(Queue.Submitted(), 0u);
		EXPECT_LE(Queue.Submitted(), 4u);
		EXPECT_EQ(*Queue.Front(), Id);
		Queue.PopFront();
	}
	EXPECT_TRUE(Queue.Empty());
	ASSERT_EQ(Submitted.size(), 13u);
	for(int Id = 0; Id < 13; ++Id)
		EXPECT_EQ(Submitted[Id], Id);
}

TEST(QmCommunityIconLoadQueue, CancellationOnlyWithdrawsSubmittedPrefixAndDropsAllObservers)
{
	CQueue Queue;
	for(int Id = 0; Id < 5; ++Id)
		ASSERT_TRUE(Enqueue(Queue, Id));
	Queue.SubmitPending(3, [](const auto &) { return true; });
	Queue.PopFront();
	std::vector<int> Cancelled;
	Queue.CancelSubmitted([&](const auto &pJob) { Cancelled.push_back(*pJob); });
	EXPECT_EQ(Cancelled, (std::vector<int>{1, 2}));
	EXPECT_TRUE(Queue.Empty());
	EXPECT_EQ(Queue.Submitted(), 0u);
	EXPECT_EQ(Queue.SubmittedFront(), nullptr);
}

TEST(QmCommunityIconLoadQueue, StoppedPoolRejectionCannotPublishAndRetriesWithFreshDecode)
{
	class CDecode final : public IJob
	{
		void Run() override {}

	public:
		int m_Id;
		explicit CDecode(int Id) :
			m_Id(Id)
		{
			Abortable(true);
		}
		std::shared_ptr<CDecode> Retry() const { return std::make_shared<CDecode>(m_Id); }
	};

	CJobPool Stopped;
	qm_community_icons::CLoadQueue<CDecode> Queue;
	auto pRejected = std::make_shared<CDecode>(41);
	ASSERT_TRUE(Queue.Enqueue([&] { return pRejected; }));
	ASSERT_TRUE(Queue.Enqueue([] { return std::make_shared<CDecode>(42); }));
	Queue.SubmitDecodes([&](const auto &pJob) { return Stopped.TryAdd(pJob); });
	ASSERT_TRUE(pRejected->Finished());
	EXPECT_EQ(pRejected->State(), IJob::STATE_ABORTED);
	EXPECT_EQ(Queue.SubmittedFront(), nullptr);
	EXPECT_EQ(Queue.Size(), 2u);

	std::vector<int> Attempts;
	Queue.SubmitDecodes([&](const auto &pJob) {
		EXPECT_NE(pJob, pRejected);
		EXPECT_FALSE(pJob->Finished());
		EXPECT_EQ(pJob->State(), IJob::STATE_QUEUED);
		Attempts.push_back(pJob->m_Id);
		return true;
	});
	EXPECT_EQ(Attempts, (std::vector<int>{41, 42}));
	ASSERT_NE(Queue.SubmittedFront(), nullptr);
	EXPECT_EQ(Queue.SubmittedFront()->m_Id, 41);
}
