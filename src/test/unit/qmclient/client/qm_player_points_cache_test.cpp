#include <game/client/components/qmclient/player_points_state.h>

#include <gtest/gtest.h>

TEST(QmPlayerPointsCache, ActiveRequestAndExactNameSurviveLoadingOtherPlayers)
{
	CQmPlayerPointsCache Cache;
	const std::string Name = "测试A";
	Cache.Load(Name, 42);
	const auto Token = Cache.BeginRequest(Name);
	for(int i = 0; i < 2048; ++i)
		Cache.Load(Name + std::to_string(i), i);

	const std::string Extended = Name + "7";
	const std::string_view Prefix(Extended.data(), Name.size());
	EXPECT_FALSE(Cache.ShouldQuery(Prefix, 1000, 1000));
	EXPECT_EQ(Cache.Get(Prefix).m_Points, 42);
	EXPECT_EQ(Cache.Get(Extended).m_Points, 7);
	EXPECT_EQ(Cache.Get("测试a").m_Status, EPointsStatus::NOT_REQUESTED);
	EXPECT_TRUE(Cache.CompleteSuccess(Name, Token, 51, 1000));
	EXPECT_EQ(Cache.Get(Prefix).m_Points, 51);
	EXPECT_EQ(Cache.Get(Extended).m_Points, 7);
}

TEST(QmPlayerPointsCache, PersistedPointsStayVisibleDuringInitialRefresh)
{
	CQmPlayerPointsCache Cache;
	Cache.Load("player", 42);
	EXPECT_TRUE(Cache.ShouldQuery("player", 1000, 1000));
	Cache.BeginRequest("player");
	EXPECT_EQ(Cache.Get("player").m_Status, EPointsStatus::READY);
	EXPECT_EQ(Cache.Get("player").m_Points, 42);
	EXPECT_FALSE(Cache.ShouldQuery("player", 1001, 1000));
}

TEST(QmPlayerPointsCache, NewServerRefreshesFreshPointsWithoutHidingThem)
{
	CQmPlayerPointsCache Cache;
	const auto Token = Cache.BeginRequest("player");
	ASSERT_TRUE(Cache.CompleteSuccess("player", Token, 42, 1000));
	EXPECT_FALSE(Cache.ShouldQuery("player", 1001, 1000));
	Cache.BeginServerSession();
	EXPECT_TRUE(Cache.ShouldQuery("player", 1001, 1000));
	Cache.BeginRequest("player");
	EXPECT_EQ(Cache.Get("player").m_Status, EPointsStatus::READY);
	EXPECT_EQ(Cache.Get("player").m_Points, 42);
}

TEST(QmPlayerPointsCache, FailedRefreshKeepsLastSuccessAndRetriesAfterBackoff)
{
	CQmPlayerPointsCache Cache;
	Cache.Load("player", 42);
	const auto Failed = Cache.BeginRequest("player");
	ASSERT_TRUE(Cache.CompleteFailure("player", Failed, 1000));
	EXPECT_EQ(Cache.Get("player").m_Status, EPointsStatus::READY);
	EXPECT_EQ(Cache.Get("player").m_Points, 42);
	EXPECT_FALSE(Cache.ShouldQuery("player", 30999, 1000));
	EXPECT_TRUE(Cache.ShouldQuery("player", 31000, 1000));
	const auto Retry = Cache.BeginRequest("player");
	ASSERT_TRUE(Cache.CompleteSuccess("player", Retry, 53, 31000));
	EXPECT_EQ(Cache.Get("player").m_Points, 53);
	EXPECT_FALSE(Cache.ShouldQuery("player", 31001, 1000));
}

TEST(QmPlayerPointsCache, NewServerClearsPreviousFailureBackoff)
{
	CQmPlayerPointsCache Cache;
	const auto Token = Cache.BeginRequest("player");
	ASSERT_TRUE(Cache.CompleteFailure("player", Token, 1000));
	EXPECT_EQ(Cache.Get("player").m_Status, EPointsStatus::FAILED);
	EXPECT_FALSE(Cache.ShouldQuery("player", 1001, 1000));
	Cache.BeginServerSession();
	EXPECT_TRUE(Cache.ShouldQuery("player", 1001, 1000));
}

TEST(QmPlayerPointsCache, PreviousServerCompletionCannotOverwriteNewRequest)
{
	CQmPlayerPointsCache Cache;
	Cache.Load("player", 42);
	const auto Old = Cache.BeginRequest("player");
	Cache.BeginServerSession();
	const auto Current = Cache.BeginRequest("player");
	EXPECT_FALSE(Cache.CompleteSuccess("player", Old, 99, 1000));
	EXPECT_FALSE(Cache.CompleteFailure("player", Old, 1001));
	EXPECT_EQ(Cache.Get("player").m_Points, 42);
	EXPECT_FALSE(Cache.ShouldQuery("player", 1002, 1000));
	ASSERT_TRUE(Cache.CompleteSuccess("player", Current, 53, 1002));
	EXPECT_EQ(Cache.Get("player").m_Points, 53);
}

TEST(QmPlayerPointsCache, CancelledInitialRequestCanRestartWithoutBackoff)
{
	CQmPlayerPointsCache Cache;
	const auto Old = Cache.BeginRequest("player");
	EXPECT_EQ(Cache.Get("player").m_Status, EPointsStatus::FETCHING);
	Cache.CancelPendingRequests();
	EXPECT_EQ(Cache.Get("player").m_Status, EPointsStatus::NOT_REQUESTED);
	EXPECT_TRUE(Cache.ShouldQuery("player", 1000, 1000));
	const auto Current = Cache.BeginRequest("player");
	EXPECT_FALSE(Cache.CompleteSuccess("player", Old, 99, 1001));
	EXPECT_TRUE(Cache.CompleteSuccess("player", Current, 53, 1002));
}

TEST(QmPlayerPointsCache, CompletedRequestCannotPublishTwice)
{
	CQmPlayerPointsCache Cache;
	const auto Token = Cache.BeginRequest("player");
	ASSERT_TRUE(Cache.CompleteSuccess("player", Token, 42, 1000));
	EXPECT_FALSE(Cache.CompleteSuccess("player", Token, 99, 1001));
	EXPECT_FALSE(Cache.CompleteFailure("player", Token, 1001));
	EXPECT_EQ(Cache.Get("player").m_Points, 42);
}

TEST(QmPlayerPointsCache, RefreshStartsAtCacheExpiry)
{
	CQmPlayerPointsCache Cache;
	const auto Token = Cache.BeginRequest("player");
	ASSERT_TRUE(Cache.CompleteSuccess("player", Token, 42, 1000));
	EXPECT_FALSE(Cache.ShouldQuery("player", 7200999, 1000));
	EXPECT_TRUE(Cache.ShouldQuery("player", 7201000, 1000));
}

TEST(QmPlayerPointsCache, BorrowedNameViewUsesItsLengthWithoutRequiringATerminator)
{
	CQmPlayerPointsCache Cache;
	Cache.Load("player", 42);
	const char aName[] = {'p', 'l', 'a', 'y', 'e', 'r', 'x'};
	EXPECT_EQ(Cache.Get(std::string_view(aName, 6)).m_Points, 42);
	EXPECT_EQ(Cache.Get(std::string_view(aName, 7)).m_Status, EPointsStatus::NOT_REQUESTED);
}

TEST(QmPlayerPointsCache, BorrowedNameViewSharesFreshnessWithTheOwnedEntry)
{
	CQmPlayerPointsCache Cache;
	const auto Token = Cache.BeginRequest("player");
	ASSERT_TRUE(Cache.CompleteSuccess("player", Token, 42, 1000));
	const std::string NameWithSuffix = "player/ignored";
	const std::string_view Name(NameWithSuffix.data(), 6);
	EXPECT_FALSE(Cache.ShouldQuery(Name, 1001, 1000));
	EXPECT_TRUE(Cache.ShouldQuery(Name, 7201000, 1000));
}

TEST(QmPlayerPointsCache, MissingBorrowedNameLookupDoesNotCreateAnEntryOrSuppressQuery)
{
	CQmPlayerPointsCache Cache;
	const char aName[] = {'n', 'e', 'w'};
	const std::string_view Name(aName, sizeof(aName));
	EXPECT_EQ(Cache.Get(Name).m_Status, EPointsStatus::NOT_REQUESTED);
	EXPECT_TRUE(Cache.ShouldQuery(Name, 1000, 1000));
	EXPECT_EQ(Cache.Get(Name).m_Status, EPointsStatus::NOT_REQUESTED);
}

TEST(QmPlayerPointsCache, PersistedPointsDoNotPretendToContainPlaytime)
{
	CQmPlayerPointsCache Cache;
	Cache.Load("player", 42);
	EXPECT_EQ(Cache.GetPlaytime("player").m_Status, EPointsStatus::NOT_REQUESTED);
	const auto Token = Cache.BeginRequest("player");
	EXPECT_EQ(Cache.Get("player").m_Status, EPointsStatus::READY);
	EXPECT_EQ(Cache.GetPlaytime("player").m_Status, EPointsStatus::FETCHING);
	ASSERT_TRUE(Cache.CompleteSuccess("player", Token, 53, 1000, 123));
	EXPECT_EQ(Cache.Get("player").m_Points, 53);
	EXPECT_EQ(Cache.GetPlaytime("player").m_Status, EPointsStatus::READY);
	EXPECT_EQ(Cache.GetPlaytime("player").m_Hours, 123);
	EXPECT_FALSE(Cache.ShouldQuery("player", 1001, 1000));
}

TEST(QmPlayerPointsCache, MissingActivityDoesNotFailAvailablePoints)
{
	CQmPlayerPointsCache Cache;
	const auto Token = Cache.BeginRequest("player");
	ASSERT_TRUE(Cache.CompleteSuccess("player", Token, 42, 1000, -1));
	EXPECT_EQ(Cache.Get("player").m_Status, EPointsStatus::READY);
	EXPECT_EQ(Cache.Get("player").m_Points, 42);
	EXPECT_EQ(Cache.GetPlaytime("player").m_Status, EPointsStatus::FAILED);
}

TEST(QmPlayerPointsCache, ZeroPlaytimeIsAvailable)
{
	CQmPlayerPointsCache Cache;
	const auto Token = Cache.BeginRequest("player");
	ASSERT_TRUE(Cache.CompleteSuccess("player", Token, 0, 1000, 0));
	EXPECT_EQ(Cache.GetPlaytime("player").m_Status, EPointsStatus::READY);
	EXPECT_EQ(Cache.GetPlaytime("player").m_Hours, 0);
}

TEST(QmPlayerPointsCache, FailedRefreshKeepsPlaytimeUntilAReplacementArrives)
{
	CQmPlayerPointsCache Cache;
	const auto First = Cache.BeginRequest("player");
	ASSERT_TRUE(Cache.CompleteSuccess("player", First, 42, 1000, 123));
	Cache.BeginServerSession();
	const auto Refresh = Cache.BeginRequest("player");
	EXPECT_EQ(Cache.GetPlaytime("player").m_Status, EPointsStatus::READY);
	ASSERT_TRUE(Cache.CompleteFailure("player", Refresh, 2000));
	EXPECT_EQ(Cache.GetPlaytime("player").m_Status, EPointsStatus::READY);
	EXPECT_EQ(Cache.GetPlaytime("player").m_Hours, 123);
	EXPECT_FALSE(Cache.ShouldQuery("player", 31999, 1000));
	EXPECT_TRUE(Cache.ShouldQuery("player", 32000, 1000));
	const auto Retry = Cache.BeginRequest("player");
	ASSERT_TRUE(Cache.CompleteSuccess("player", Retry, 53, 32000, 130));
	EXPECT_EQ(Cache.GetPlaytime("player").m_Hours, 130);
}

TEST(QmPlayerPointsCache, PreviousServerCannotOverwritePlaytime)
{
	CQmPlayerPointsCache Cache;
	const auto Previous = Cache.BeginRequest("player");
	Cache.BeginServerSession();
	const auto Current = Cache.BeginRequest("player");
	EXPECT_FALSE(Cache.CompleteSuccess("player", Previous, 42, 1000, 999));
	EXPECT_FALSE(Cache.CompleteFailure("player", Previous, 1001));
	EXPECT_EQ(Cache.GetPlaytime("player").m_Status, EPointsStatus::FETCHING);
	ASSERT_TRUE(Cache.CompleteSuccess("player", Current, 53, 1002, 123));
	EXPECT_FALSE(Cache.CompleteSuccess("player", Current, 53, 1003, 999));
	EXPECT_EQ(Cache.GetPlaytime("player").m_Hours, 123);
}

TEST(QmPlayerPointsCache, CancelledPlaytimeRequestCanRestart)
{
	CQmPlayerPointsCache Cache;
	const auto Cancelled = Cache.BeginRequest("player");
	Cache.CancelPendingRequests();
	EXPECT_EQ(Cache.GetPlaytime("player").m_Status, EPointsStatus::NOT_REQUESTED);
	const auto Retry = Cache.BeginRequest("player");
	EXPECT_FALSE(Cache.CompleteSuccess("player", Cancelled, 42, 1000, 999));
	ASSERT_TRUE(Cache.CompleteSuccess("player", Retry, 53, 1001, 123));
	EXPECT_EQ(Cache.GetPlaytime("player").m_Hours, 123);
}

TEST(QmPlayerPointsCache, RosterWakesAtFirstExpiryWithoutPollingPendingRequests)
{
	CQmPlayerPointsCache Cache;
	const auto Good = Cache.BeginRequest("good");
	const auto Failed = Cache.BeginRequest("failed");
	Cache.BeginRequest("pending");
	ASSERT_TRUE(Cache.CompleteSuccess("good", Good, 123, 1000));
	ASSERT_TRUE(Cache.CompleteFailure("failed", Failed, 2000));
	int64_t Wake = 10000000;
	EXPECT_FALSE(Cache.ShouldQuery("pending", 3000, 1000, &Wake));
	EXPECT_EQ(Wake, 10000000);
	EXPECT_FALSE(Cache.ShouldQuery("good", 3000, 1000, &Wake));
	EXPECT_EQ(Wake, 7201000);
	EXPECT_FALSE(Cache.ShouldQuery("failed", 3000, 1000, &Wake));
	EXPECT_EQ(Wake, 32000);
	EXPECT_FALSE(Cache.ShouldQuery("good", 31000, 1000, &Wake));
	EXPECT_EQ(Wake, 32000);
	EXPECT_TRUE(Cache.ShouldQuery("failed", Wake, 1000));
}
