#include <gtest/gtest.h>
#include <qm/music/qm_qqmusic_lyric_request.h>

#include <exception>
#include <future>
#include <initializer_list>
#include <memory>
#include <new>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>

namespace
{
	using QmMusicHook::QQMusic::CLyricRequest;
	using QmMusicHook::QQMusic::SLyricFetchResult;
	using TLyricFuture = std::future<SLyricFetchResult>;

	TLyricFuture Ready(SLyricFetchResult Result)
	{
		std::promise<SLyricFetchResult> Promise;
		Promise.set_value(std::move(Result));
		return Promise.get_future();
	}

	TLyricFuture Failed(const std::exception_ptr &Error)
	{
		std::promise<SLyricFetchResult> Promise;
		Promise.set_exception(Error);
		return Promise.get_future();
	}
}

TEST(QmQQMusicLyricRequest, AcceptedWorkerResourceFailureUsesExistingBackoffAndAttemptLimit)
{
	for(const auto &Error : {std::make_exception_ptr(std::bad_alloc()), std::make_exception_ptr(std::length_error("lyric result"))})
	{
		CLyricRequest Request;
		Request.Reset(100);
		int Starts = 0;
		const auto Start = [&] {
			++Starts;
			return Failed(Error);
		};

		Request.Update(100, true, Start);
		EXPECT_EQ(Starts, 1);
		Request.Update(200, true, Start);
		EXPECT_TRUE(Request.Loading());
		Request.Update(2199, true, Start);
		EXPECT_EQ(Starts, 1);

		Request.Update(2200, true, Start);
		EXPECT_EQ(Starts, 2);
		Request.Update(2300, true, Start);
		Request.Update(6299, true, Start);
		EXPECT_EQ(Starts, 2);

		Request.Update(6300, true, Start);
		EXPECT_EQ(Starts, 3);
		EXPECT_TRUE(Request.Loading());
		Request.Update(6400, true, Start);
		EXPECT_FALSE(Request.Loading());
		EXPECT_TRUE(Request.Exhausted());
		EXPECT_TRUE(Request.Lyrics().m_Content.empty());

		Request.Update(20000, true, Start);
		EXPECT_EQ(Starts, 3);
	}
}

TEST(QmQQMusicLyricRequest, RejectedLaunchDoesNotConsumeTheAttemptBudget)
{
	for(const auto &Error : {std::make_exception_ptr(std::bad_alloc()),
		    std::make_exception_ptr(std::length_error("lyric launch")),
		    std::make_exception_ptr(std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again)))})
	{
		CLyricRequest Request;
		Request.Reset(100);
		int Starts = 0;
		const auto Start = [&]() -> TLyricFuture {
			if(++Starts <= 3)
				std::rethrow_exception(Error);
			if(Starts == 4)
				return Ready({});
			return Ready({true, {"lrc", "[00:01.00]accepted", {}}});
		};

		int ExpectedStarts = 0;
		for(int Now : {100, 1100, 3100, 7100})
		{
			SCOPED_TRACE(Now);
			Request.Update(Now - 1, true, Start);
			EXPECT_EQ(Starts, ExpectedStarts);
			Request.Update(Now, true, Start);
			++ExpectedStarts;
			EXPECT_EQ(Starts, ExpectedStarts);
			EXPECT_TRUE(Request.Loading());
			EXPECT_FALSE(Request.WaitingToRetry());
			EXPECT_FALSE(Request.Exhausted());
		}
		Request.Update(7300, true, Start);
		Request.Update(9299, true, Start);
		EXPECT_EQ(Starts, 4);
		EXPECT_TRUE(Request.Loading());
		Request.Update(9300, true, Start);
		EXPECT_EQ(Starts, 5);
		Request.Update(9500, true, Start);
		EXPECT_FALSE(Request.Loading());
		EXPECT_FALSE(Request.WaitingToRetry());
		EXPECT_EQ(Request.Lyrics().m_Content, "[00:01.00]accepted");
	}
}

TEST(QmQQMusicLyricRequest, InvalidFutureIsNotAnAcceptedRequest)
{
	CLyricRequest Request;
	Request.Reset(100);
	int Starts = 0;
	const auto Start = [&]() -> TLyricFuture {
		++Starts;
		return {};
	};
	int ExpectedStarts = 0;
	for(int Now : {100, 1100, 3100, 7100, 15100, 31100, 61100, 91100})
	{
		SCOPED_TRACE(Now);
		Request.Update(Now - 1, true, Start);
		EXPECT_EQ(Starts, ExpectedStarts);
		Request.Update(Now, true, Start);
		++ExpectedStarts;
		EXPECT_EQ(Starts, ExpectedStarts);
		Request.Update(Now, true, Start);
		EXPECT_EQ(Starts, ExpectedStarts);
		EXPECT_TRUE(Request.Loading());
		EXPECT_FALSE(Request.WaitingToRetry());
		EXPECT_FALSE(Request.Exhausted());
	}
}

TEST(QmQQMusicLyricRequest, RejectedLaunchesAreThrottledAtCollectorCadence)
{
	const std::vector<int> vExpected{0, 1000, 3000, 7000, 15000, 31000};
	for(bool Throw : {false, true})
	{
		SCOPED_TRACE(Throw);
		CLyricRequest Request;
		std::vector<int> vStarts;
		for(int Now = 0; Now < 60000; Now += 200)
		{
			Request.Update(Now, true, [&]() -> TLyricFuture {
				vStarts.push_back(Now);
				if(Throw)
					throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
				return {};
			});
		}
		EXPECT_EQ(vStarts.size(), vExpected.size());
		EXPECT_EQ(vStarts, vExpected);
		EXPECT_TRUE(Request.Loading());
		EXPECT_FALSE(Request.WaitingToRetry());
		EXPECT_FALSE(Request.Exhausted());
	}
}

TEST(QmQQMusicLyricRequest, AcceptedLaunchResetsOnlyTheLaunchBackoff)
{
	CLyricRequest Request;
	int Starts = 0;
	const auto Start = [&]() -> TLyricFuture {
		++Starts;
		if(Starts == 1 || Starts == 3)
			return {};
		return Ready({});
	};
	Request.Update(0, true, Start);
	Request.Update(1000, true, Start);
	Request.Update(1200, true, Start);
	Request.Update(3199, true, Start);
	EXPECT_EQ(Starts, 2);
	Request.Update(3200, true, Start);
	Request.Update(4199, true, Start);
	EXPECT_EQ(Starts, 3);
	Request.Update(4200, true, Start);
	EXPECT_EQ(Starts, 4);
	Request.Update(4400, true, Start);
	Request.Update(8399, true, Start);
	EXPECT_EQ(Starts, 4);
	EXPECT_TRUE(Request.Loading());
	Request.Update(8400, true, Start);
	EXPECT_EQ(Starts, 5);
	EXPECT_FALSE(Request.Exhausted());
	Request.Update(8600, true, Start);
	EXPECT_TRUE(Request.Exhausted());
}

TEST(QmQQMusicLyricRequest, RejectedSlowRetryPreservesTheDiagnosticUntilAccepted)
{
	for(bool Empty : {false, true})
	{
		SCOPED_TRACE(Empty);
		CLyricRequest Request;
		int Starts = 0;
		const int Accepted = Empty ? 1 : 3;
		const auto Start = [&]() -> TLyricFuture {
			if(++Starts <= Accepted)
				return Ready({Empty, {}});
			if(Starts == Accepted + 1)
				return {};
			return Ready({true, {"lrc", "[00:01.00]recovered", {}}});
		};
		Request.Update(0, true, Start);
		Request.Update(100, true, Start);
		if(!Empty)
		{
			for(int Now : {2100, 2200, 6200, 6300})
				Request.Update(Now, true, Start);
		}
		const int RetryAt = Empty ? 30100 : 36300;
		Request.Update(RetryAt - 1, true, Start);
		EXPECT_EQ(Starts, Accepted);
		for(int Now : {RetryAt, RetryAt + 999})
		{
			Request.Update(Now, true, Start);
			EXPECT_EQ(Starts, Accepted + 1);
			EXPECT_TRUE(Request.WaitingToRetry());
			EXPECT_EQ(Request.Exhausted(), !Empty);
			EXPECT_FALSE(Request.Loading());
		}
		Request.Update(RetryAt + 1000, true, Start);
		EXPECT_EQ(Starts, Accepted + 2);
		EXPECT_FALSE(Request.WaitingToRetry());
		EXPECT_TRUE(Request.Loading());
		Request.Update(RetryAt + 1200, true, Start);
		EXPECT_EQ(Request.Lyrics().m_Content, "[00:01.00]recovered");
		Request.Update(1000000, true, Start);
		EXPECT_EQ(Starts, Accepted + 2);
	}
}

TEST(QmQQMusicLyricRequest, ChangedSongResetsLaunchDeadlineAndInterval)
{
	CLyricRequest Request;
	int Starts = 0;
	const auto Start = [&] {
		++Starts;
		return TLyricFuture{};
	};
	Request.Update(0, true, Start);
	Request.Update(1000, true, Start);
	Request.Reset(1100);
	Request.Update(1100, false, Start);
	EXPECT_EQ(Starts, 2);
	Request.Update(1200, true, Start);
	Request.Update(2199, true, Start);
	EXPECT_EQ(Starts, 3);
	Request.Update(2200, true, Start);
	EXPECT_EQ(Starts, 4);
	Request.Update(60000, true, Start);
	Request.Update(63999, true, Start);
	EXPECT_EQ(Starts, 5);
	Request.Update(64000, true, Start);
	EXPECT_EQ(Starts, 6);
}

TEST(QmQQMusicLyricRequest, StaleExceptionIsReleasedWithoutAnIdentity)
{
	CLyricRequest Request;
	auto pMarker = std::make_shared<int>(0);
	const std::weak_ptr<int> Marker = pMarker;
	Request.Update(0, true, [&] { return Failed(std::make_exception_ptr(pMarker)); });
	pMarker.reset();
	Request.Reset(100);
	ASSERT_FALSE(Marker.expired());
	Request.Update(200, false, [] {
		ADD_FAILURE() << "unexpected launch";
		return TLyricFuture{};
	});
	EXPECT_TRUE(Marker.expired());
}

TEST(QmQQMusicLyricRequest, UnexpectedLaunchErrorsPropagate)
{
	CLyricRequest Request;
	EXPECT_THROW(Request.Update(0, true, []() -> TLyricFuture {
		throw std::system_error(std::make_error_code(std::errc::permission_denied));
	}),
		std::system_error);
	EXPECT_THROW(Request.Update(0, true, []() -> TLyricFuture {
		throw std::logic_error("unexpected launch error");
	}),
		std::logic_error);
}

TEST(QmQQMusicLyricRequest, ChangedSongReclaimsOldCompletionWithoutApplyingIt)
{
	for(bool OldFails : {false, true})
	{
		SCOPED_TRACE(OldFails);
		CLyricRequest Request;
		std::promise<SLyricFetchResult> Old;
		Request.Reset(100);
		Request.Update(100, true, [&] { return Old.get_future(); });

		Request.Reset(200);
		int Starts = 0;
		const auto Start = [&] {
			++Starts;
			return Ready({true, {"lrc", "[00:01.00]new", "[00:01.00]translation"}});
		};
		Request.Update(200, true, Start);
		EXPECT_EQ(Starts, 0);
		Request.Reset(250);
		Request.Update(250, true, Start);
		EXPECT_EQ(Starts, 0);

		if(OldFails)
			Old.set_exception(std::make_exception_ptr(std::logic_error("stale lyric result")));
		else
			Old.set_value({true, {"lrc", "[00:01.00]old", {}}});
		Request.Update(300, true, Start);
		EXPECT_EQ(Starts, 1);
		EXPECT_TRUE(Request.Lyrics().m_Content.empty());

		Request.Update(400, true, Start);
		EXPECT_EQ(Starts, 1);
		EXPECT_EQ(Request.Lyrics().m_Content, "[00:01.00]new");
		EXPECT_EQ(Request.Lyrics().m_Translation, "[00:01.00]translation");
	}
}

TEST(QmQQMusicLyricRequest, EmptyResponseWaitsBeforeRetryingTheSameSong)
{
	CLyricRequest Request;
	Request.Reset(100);
	int Starts = 0;
	const auto Start = [&] {
		if(++Starts == 1)
			return Ready({true, {}});
		return Ready({true, {"lrc", "[00:02.00]recovered", {}}});
	};
	Request.Update(100, true, Start);
	Request.Update(200, true, Start);
	Request.Update(20000, true, Start);
	EXPECT_EQ(Starts, 1);
	EXPECT_FALSE(Request.Loading());
	EXPECT_FALSE(Request.Exhausted());
	EXPECT_TRUE(Request.Lyrics().m_Content.empty());
	EXPECT_TRUE(Request.WaitingToRetry());
	Request.Update(30199, true, Start);
	EXPECT_EQ(Starts, 1);
	Request.Update(30200, true, Start);
	Request.Update(30400, true, Start);
	EXPECT_EQ(Starts, 2);
	EXPECT_EQ(Request.Lyrics().m_Content, "[00:02.00]recovered");
	EXPECT_FALSE(Request.WaitingToRetry());
}

TEST(QmQQMusicLyricRequest, RepeatedFailuresUseSlowRetriesUntilPlaybackRecovers)
{
	CLyricRequest Request;
	int Starts = 0;
	const auto Start = [&] {
		if(++Starts < 5)
			return Ready({});
		return Ready({true, {"lrc", "[00:01.00]back", {}}});
	};
	for(int Now : {0, 100, 2100, 2200, 6200, 6300, 36299})
		Request.Update(Now, true, Start);
	EXPECT_EQ(Starts, 3);
	EXPECT_TRUE(Request.WaitingToRetry());
	Request.Update(36300, false, Start);
	EXPECT_EQ(Starts, 3);
	Request.Update(36400, true, Start);
	Request.Update(36500, true, Start);
	Request.Update(66499, true, Start);
	EXPECT_EQ(Starts, 4);
	Request.Update(66500, true, Start);
	Request.Update(66600, true, Start);
	EXPECT_EQ(Starts, 5);
	EXPECT_EQ(Request.Lyrics().m_Content, "[00:01.00]back");
}
