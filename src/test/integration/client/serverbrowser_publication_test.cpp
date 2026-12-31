#include <base/system.h>

#include <engine/shared/network.h>

#include <test/support/serverbrowser_fixture.h>

#include <chrono>

using ServerBrowserPublication = ServerBrowserTests::CServerBrowserFixture;
using ServerBrowserTests::CPublicationLogger;

namespace
{
	struct CLoopbackClient
	{
		CNetClient m_Client{};
		NETADDR m_Address{};

		~CLoopbackClient() { m_Client.Close(); }

		bool Open(int ExcludePort = 0)
		{
			if(net_addr_from_str(&m_Address, "127.0.0.1") != 0)
				return false;
			for(int Attempt = 0; Attempt < 100 && !m_Client.m_Socket; ++Attempt)
			{
				m_Address.port = secure_rand_below(65535 - 1024) + 1024;
				if(m_Address.port != ExcludePort)
					m_Client.Open(m_Address);
			}
			return m_Client.m_Socket != nullptr;
		}

		bool ReadQuery(const NETADDR &Sender)
		{
			if(net_socket_read_wait(m_Client.m_Socket, std::chrono::seconds(1)) != 1)
				return false;
			NETADDR From;
			unsigned char *pData;
			return net_udp_recv(m_Client.m_Socket, &From, &pData) > 0 && From == Sender;
		}
	};
}

TEST_F(ServerBrowserPublication, PartialCopyFailurePreservesVisibleListAndRetriesSameRevision)
{
	const auto Old = Server("Old", 8300, 2);
	Publish({Old});
	const auto *pOld = m_Browser.Get(0);
	const auto FriendRevision = m_Browser.FriendListRevision();
	const auto Fresh = Server("Fresh", 8301);
	m_pHttp->m_FailAt = 1;
	EXPECT_NO_THROW(Publish({Fresh, Server("Second", 8302)}));
	ASSERT_EQ(m_Browser.NumServers(), 1);
	EXPECT_EQ(m_Browser.Get(0), pOld);
	EXPECT_EQ(m_Browser.SortedGet(0), pOld);
	EXPECT_EQ(m_Browser.NumSortedPlayers(), 2);
	ASSERT_NE(m_Browser.Find(Old.m_aAddresses[0]), nullptr);
	EXPECT_EQ(m_Browser.Find(Old.m_aAddresses[0])->m_Info.m_NumClients, 2);
	EXPECT_EQ(m_Browser.Find(Fresh.m_aAddresses[0]), nullptr);
	EXPECT_EQ(m_Browser.FriendListRevision(), FriendRevision);
	EXPECT_EQ(CServerBrowserTestAccess::HttpRevision(m_Browser), 1U);
	EXPECT_TRUE(m_Browser.IsServerlistError());
	m_pHttp->m_FailAt = -1;
	Retry();
	ASSERT_EQ(m_Browser.NumServers(), 2);
	EXPECT_EQ(m_Browser.Find(Old.m_aAddresses[0]), nullptr);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Fresh");
	EXPECT_EQ(CServerBrowserTestAccess::HttpRevision(m_Browser), 2U);
	EXPECT_FALSE(m_Browser.IsServerlistError());
}

TEST_F(ServerBrowserPublication, FailureBeforeFirstVisibleResultCanRecoverWithoutNewHttpRevision)
{
	m_pHttp->m_FailAt = 0;
	EXPECT_NO_THROW(Publish({Server("First", 8301)}));
	EXPECT_EQ(m_Browser.NumServers(), 0);
	EXPECT_EQ(m_Browser.NumSortedServers(), 0);
	EXPECT_EQ(CServerBrowserTestAccess::HttpRevision(m_Browser), 0U);
	m_pHttp->m_FailAt = -1;
	Retry();
	ASSERT_EQ(m_Browser.NumServers(), 1);
	EXPECT_STREQ(m_Browser.Get(0)->m_aName, "First");
}

TEST_F(ServerBrowserPublication, UnknownLatencyFailureRestoresAddressAndRequestChain)
{
	const auto First = Server("First", 8301);
	const auto Second = Server("Second", 8302);
	Publish({First, Second});
	auto *pFirst = m_Browser.Find(First.m_aAddresses[0]);
	auto *pSecond = m_Browser.Find(Second.m_aAddresses[0]);
	m_Browser.QueueRequest(pFirst);
	m_Browser.QueueRequest(pSecond);
	pFirst->m_RequestTime = 41;
	CServerBrowserTestAccess::SetMaxRequests(m_Browser, 3);
	m_pPings->m_Fail = true;
	m_pHttp->m_vServers = {Server("Replacement", 8303)};
	++m_pHttp->m_Revision;
	EXPECT_NO_THROW(m_Browser.Refresh(IServerBrowser::TYPE_INTERNET, true));
	EXPECT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 2);
	ASSERT_EQ(CServerBrowserTestAccess::FirstRequest(m_Browser), pFirst);
	ASSERT_EQ(CServerBrowserTestAccess::LastRequest(m_Browser), pSecond);
	EXPECT_EQ(pFirst->m_pNextReq, pSecond);
	EXPECT_EQ(pSecond->m_pPrevReq, pFirst);
	EXPECT_EQ(pFirst->m_RequestTime, 41);
	EXPECT_EQ(CServerBrowserTestAccess::MaxRequests(m_Browser), 3);
	m_pPings->m_Fail = false;
	Retry();
	EXPECT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 0);
	EXPECT_EQ(CServerBrowserTestAccess::FirstRequest(m_Browser), nullptr);
	EXPECT_EQ(CServerBrowserTestAccess::LastRequest(m_Browser), nullptr);
	EXPECT_EQ(CServerBrowserTestAccess::MaxRequests(m_Browser), 8);
}

TEST_F(ServerBrowserPublication, DuplicateFavoriteRequestLeavesBothRepliesUsable)
{
	Publish({Server("Registered", 8303)});
	const auto First = Server("First favorite", 8301);
	const auto Second = Server("Second favorite", 8302);
	for(const auto *pInfo : {&First, &Second})
	{
		m_pFavorites->Add(pInfo->m_aAddresses, pInfo->m_NumAddresses);
		m_pFavorites->AllowPing(pInfo->m_aAddresses, pInfo->m_NumAddresses, true);
	}
	m_Browser.Refresh(IServerBrowser::TYPE_FAVORITES);
	auto *pFirst = m_Browser.Find(First.m_aAddresses[0]);
	auto *pSecond = m_Browser.Find(Second.m_aAddresses[0]);
	ASSERT_NE(pFirst, nullptr);
	ASSERT_NE(pSecond, nullptr);
	pFirst->m_RequestTime = pSecond->m_RequestTime = time_get();

	m_Browser.QueueRequest(pFirst);
	EXPECT_EQ(m_Browser.LoadingProgression(), 0);
	const auto Reply = [this](const CServerInfo &Info) {
		const NETADDR &Address = Info.m_aAddresses[0];
		const int Token = CServerBrowserTestAccess::GenerateToken(m_Browser, Address);
		m_Browser.OnServerInfoUpdate(Address, CServerBrowserTestAccess::BasicToken(Token), &Info);
	};
	Reply(Second);
	EXPECT_TRUE(m_Browser.IsRefreshing());
	EXPECT_STREQ(m_Browser.Find(Second.m_aAddresses[0])->m_Info.m_aName, "Second favorite");
	Reply(First);
	EXPECT_FALSE(m_Browser.IsRefreshing());
	EXPECT_EQ(m_Browser.LoadingProgression(), 100);
}

TEST_F(ServerBrowserPublication, AnsweredRequestCanBeQueuedForASecondQuery)
{
	Publish({Server("Server", 8301)});
	const NETADDR Addr = m_Browser.Get(0)->m_aAddresses[0];
	auto *pEntry = m_Browser.Find(Addr);
	ASSERT_NE(pEntry, nullptr);
	m_Browser.QueueRequest(pEntry);
	pEntry->m_RequestTime = time_get();
	const auto Info = Server("Server", 8301);
	const int Token = CServerBrowserTestAccess::GenerateToken(m_Browser, Addr);
	m_Browser.OnServerInfoUpdate(Addr, CServerBrowserTestAccess::BasicToken(Token), &Info);
	ASSERT_FALSE(m_Browser.IsRefreshing());
	ASSERT_EQ(pEntry->m_RequestTime, -1);

	m_Browser.QueueRequest(pEntry);
	ASSERT_TRUE(m_Browser.IsRefreshing());
	EXPECT_EQ(pEntry->m_RequestTime, 0);

	m_Browser.OnServerInfoUpdate(Addr, CServerBrowserTestAccess::BasicToken(Token), &Info);
	EXPECT_TRUE(m_Browser.IsRefreshing());
	EXPECT_EQ(m_Browser.LoadingProgression(), 0);
}

TEST_F(ServerBrowserPublication, SortFailureRestoresCommunityCountsOrderAndPendingSort)
{
	ASSERT_NO_FATAL_FAILURE(LoadCommunities());
	Publish({Server("Alpha", 8301, 3), Server("Beta", 8302, 1)});
	m_Browser.RequestResort();
	const auto FriendRevision = m_Browser.FriendListRevision();
	const auto SortedRevision = m_Browser.SortedRowsRevision();
	const auto *pCountry = &m_Browser.Community("a")->Countries()[0];
	m_Friends.m_Calls = 0;
	m_Friends.m_FailAt = 3;
	m_pHttp->m_vServers = {Server("New Beta", 8302, 2), Server("New Gamma", 8303, 4)};
	++m_pHttp->m_Revision;
	EXPECT_NO_THROW(m_Browser.Refresh(IServerBrowser::TYPE_INTERNET, true));
	ASSERT_EQ(m_Browser.Communities().size(), 4U);
	EXPECT_STREQ(m_Browser.Communities()[0].Id(), "a");
	EXPECT_EQ(m_Browser.Community("a")->NumPlayers(), 3);
	EXPECT_EQ(m_Browser.Community("b")->NumPlayers(), 1);
	EXPECT_EQ(m_Browser.Community("c")->NumPlayers(), 0);
	EXPECT_EQ(&m_Browser.Community("a")->Countries()[0], pCountry);
	EXPECT_EQ(m_Browser.NumSortedPlayers(), 4);
	EXPECT_EQ(m_Browser.FriendListRevision(), FriendRevision);
	EXPECT_EQ(m_Browser.SortedRowsRevision(), SortedRevision);
	EXPECT_TRUE(CServerBrowserTestAccess::NeedsResort(m_Browser));
	m_Friends.m_FailAt = 0;
	Retry();
	EXPECT_NE(m_Browser.SortedRowsRevision(), SortedRevision);
	EXPECT_STREQ(m_Browser.Communities()[0].Id(), "c");
	EXPECT_STREQ(m_Browser.Communities()[1].Id(), "b");
	EXPECT_EQ(m_Browser.NumSortedPlayers(), 6);
	EXPECT_FALSE(CServerBrowserTestAccess::NeedsResort(m_Browser));
}

TEST_F(ServerBrowserPublication, CommunityReorderPreservesNestedResourcesAndStableTies)
{
	ASSERT_NO_FATAL_FAILURE(LoadCommunities());
	const auto *pCountryA = &m_Browser.Community("a")->Countries()[0];
	const auto *pTypeC = &m_Browser.Community("c")->Types()[0];
	Publish({Server("Alpha", 8301, 2), Server("Beta", 8302, 1), Server("Gamma", 8303, 3)});
	EXPECT_STREQ(m_Browser.Communities()[0].Id(), "c");
	EXPECT_STREQ(m_Browser.Communities()[1].Id(), "a");
	EXPECT_STREQ(m_Browser.Communities()[2].Id(), "b");
	EXPECT_EQ(&m_Browser.Community("a")->Countries()[0], pCountryA);
	EXPECT_EQ(&m_Browser.Community("c")->Types()[0], pTypeC);
	EXPECT_EQ(m_Browser.Community("a")->HasRank("Map"), CServerInfo::RANK_RANKED);
	EXPECT_STREQ(m_Browser.Community("a")->Name(), "Alpha");
	EXPECT_STREQ(m_Browser.Community("c")->IconUrl(), "https://c.test/icon");
	Publish({Server("Alpha", 8301, 1), Server("Beta", 8302, 1), Server("Gamma", 8303, 1)});
	EXPECT_STREQ(m_Browser.Communities()[0].Id(), "c");
	EXPECT_STREQ(m_Browser.Communities()[1].Id(), "a");
	EXPECT_STREQ(m_Browser.Communities()[2].Id(), "b");
	EXPECT_EQ(&m_Browser.Community("a")->Countries()[0], pCountryA);
}

TEST_F(ServerBrowserPublication, ForcedRefreshRetriesFailedCachedPublicationWhileFetchIsPending)
{
	Publish({Server("Old", 8301)});
	m_pHttp->m_vServers = {Server("Cached", 8302)};
	m_pHttp->m_FailAt = 0;
	EXPECT_NO_THROW(m_Browser.Refresh(IServerBrowser::TYPE_INTERNET, true));
	EXPECT_TRUE(CServerBrowserTestAccess::RefreshPending(m_Browser));
	EXPECT_TRUE(m_pHttp->m_Refreshing);
	EXPECT_STREQ(m_Browser.Get(0)->m_aName, "Old");
	m_pHttp->m_FailAt = -1;
	Retry();
	EXPECT_TRUE(m_pHttp->m_Refreshing);
	ASSERT_EQ(m_Browser.NumServers(), 1);
	EXPECT_STREQ(m_Browser.Get(0)->m_aName, "Cached");
	EXPECT_FALSE(m_Browser.IsServerlistError());
}

TEST_F(ServerBrowserPublication, FailedCategoryChangeKeepsSelectionAndRebuildsFavoriteRequestsOnRetry)
{
	const auto Favorite = Server("Favorite", 8301);
	const auto Missing = Server("Offline favorite", 8303);
	const auto Other = Server("Other", 8302);
	Publish({Favorite, Other});
	auto *pOldRequest = m_Browser.Find(Other.m_aAddresses[0]);
	m_Browser.QueueRequest(pOldRequest);
	m_pFavorites->Add(Favorite.m_aAddresses, 1);
	m_pFavorites->Add(Missing.m_aAddresses, 1);
	m_pFavorites->AllowPing(Missing.m_aAddresses, 1, true);
	m_Friends.m_FailAt = m_Friends.m_Calls + 1;
	EXPECT_NO_THROW(m_Browser.Refresh(IServerBrowser::TYPE_FAVORITES));
	EXPECT_EQ(m_Browser.GetCurrentType(), IServerBrowser::TYPE_FAVORITES);
	EXPECT_EQ(m_Browser.NumServers(), 2);
	EXPECT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 1);
	EXPECT_EQ(CServerBrowserTestAccess::FirstRequest(m_Browser), pOldRequest);
	EXPECT_EQ(m_Browser.Find(Missing.m_aAddresses[0]), nullptr);
	m_Friends.m_FailAt = 0;
	Retry();
	EXPECT_EQ(m_Browser.NumServers(), 2);
	auto *pMissing = m_Browser.Find(Missing.m_aAddresses[0]);
	ASSERT_NE(pMissing, nullptr);
	EXPECT_EQ(CServerBrowserTestAccess::FirstRequest(m_Browser), pMissing);
	EXPECT_EQ(CServerBrowserTestAccess::LastRequest(m_Browser), pMissing);
	EXPECT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 1);
}

TEST_F(ServerBrowserPublication, EmptyPublicationClearsOldListAndConsumesRevision)
{
	Publish({Server("Old", 8301)});
	Publish({});
	EXPECT_EQ(m_Browser.NumServers(), 0);
	EXPECT_EQ(m_Browser.NumSortedServers(), 0);
	EXPECT_EQ(m_Browser.NumSortedPlayers(), 0);
	EXPECT_EQ(CServerBrowserTestAccess::HttpRevision(m_Browser), 2U);
	const auto FriendRevision = m_Browser.FriendListRevision();
	m_Browser.Update();
	EXPECT_EQ(m_Browser.FriendListRevision(), FriendRevision);
}

TEST_F(ServerBrowserPublication, RetryPublishesNewestRevisionAfterIntermediateFailure)
{
	Publish({Server("Old", 8301)});
	m_pHttp->m_FailAt = 0;
	EXPECT_NO_THROW(Publish({Server("Failed candidate", 8302)}));
	EXPECT_EQ(CServerBrowserTestAccess::HttpRevision(m_Browser), 1U);
	m_pHttp->m_FailAt = -1;
	m_Now += time_freq();
	Publish({Server("Newest", 8303)});
	ASSERT_EQ(m_Browser.NumServers(), 1);
	EXPECT_STREQ(m_Browser.Get(0)->m_aName, "Newest");
	EXPECT_EQ(CServerBrowserTestAccess::HttpRevision(m_Browser), 3U);
	EXPECT_FALSE(m_Browser.IsServerlistError());
}

TEST_F(ServerBrowserPublication, RepeatedFailureLogsOnceAndNewFailureAfterRecoveryCanLogAgain)
{
	CPublicationLogger Logger;
	CLogScope Scope(&Logger);
	m_pHttp->m_FailAt = 0;
	EXPECT_NO_THROW(Publish({Server("First", 8301)}));
	EXPECT_NO_THROW(m_Browser.Update());
	EXPECT_EQ(Logger.m_Messages, 1);
	m_pHttp->m_FailAt = -1;
	Retry();
	m_pHttp->m_FailAt = 0;
	EXPECT_NO_THROW(Publish({Server("Second", 8302)}));
	EXPECT_EQ(Logger.m_Messages, 2);
}

TEST_F(ServerBrowserPublication, RetryWaitsOneSecondButManualRefreshCanRecoverImmediately)
{
	m_pHttp->m_FailAt = 0;
	EXPECT_NO_THROW(Publish({Server("Ready", 8301)}));
	m_pHttp->m_FailAt = -1;
	m_Now += time_freq() - 1;
	m_Browser.Update();
	EXPECT_EQ(m_Browser.NumServers(), 0);
	++m_Now;
	m_Browser.Update();
	ASSERT_EQ(m_Browser.NumServers(), 1);
	m_pHttp->m_FailAt = 0;
	EXPECT_NO_THROW(Publish({Server("Manual", 8302)}));
	m_pHttp->m_FailAt = -1;
	m_Browser.Refresh(IServerBrowser::TYPE_INTERNET);
	ASSERT_EQ(m_Browser.NumServers(), 1);
	EXPECT_STREQ(m_Browser.Get(0)->m_aName, "Manual");
	EXPECT_FALSE(m_Browser.IsServerlistError());
}

TEST_F(ServerBrowserPublication, RetainedListSendsQueuedQueriesWhenPublicationFailsAndDuringBackoff)
{
	CLoopbackClient Loopback;
	ASSERT_TRUE(Loopback.Open());
	const NETADDR &Address = Loopback.m_Address;
	CServerBrowserTestAccess::SetNetClient(m_Browser, &Loopback.m_Client);
	g_Config.m_Debug = 0;

	const auto Old = Server("Retained", Address.port);
	Publish({Old});
	auto *pOld = m_Browser.Find(Address);
	ASSERT_NE(pOld, nullptr);
	m_Browser.QueueRequest(pOld);
	m_pHttp->m_FailAt = 0;
	Publish({Server("Replacement", 444)});
	ASSERT_TRUE(m_Browser.IsServerlistError());
	ASSERT_EQ(m_Browser.Find(Address), pOld);
	ASSERT_TRUE(Loopback.ReadQuery(Address));
	const int Token = CServerBrowserTestAccess::GenerateToken(m_Browser, Address);
	m_Browser.OnServerInfoUpdate(Address, CServerBrowserTestAccess::BasicToken(Token), &Old);
	ASSERT_FALSE(m_Browser.IsRefreshing());

	m_Browser.QueueRequest(pOld);
	m_pHttp->m_FailAt = -1;
	m_Now += time_freq() - 1;
	m_Browser.Update();
	ASSERT_EQ(m_Browser.Find(Address), pOld);
	EXPECT_TRUE(Loopback.ReadQuery(Address));
	EXPECT_TRUE(m_Browser.IsServerlistError());
}

TEST_F(ServerBrowserPublication, RetainedListResortsDuringBackoffAndPublishesAtTheRetryDeadline)
{
	Publish({Server("Alpha", 8301), Server("Beta", 8302)});
	ASSERT_EQ(m_Browser.NumSortedServers(), 2);
	m_pHttp->m_FailAt = 0;
	Publish({Server("Replacement", 8303)});
	ASSERT_TRUE(m_Browser.IsServerlistError());

	g_Config.m_BrSortOrder = 1;
	m_pHttp->m_FailAt = -1;
	m_Now += time_freq() - 1;
	m_Browser.Update();
	ASSERT_EQ(m_Browser.NumSortedServers(), 2);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Beta");
	EXPECT_EQ(CServerBrowserTestAccess::HttpRevision(m_Browser), 1U);
	EXPECT_TRUE(m_Browser.IsServerlistError());

	++m_Now;
	m_Browser.Update();
	ASSERT_EQ(m_Browser.NumSortedServers(), 1);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Replacement");
	EXPECT_EQ(CServerBrowserTestAccess::HttpRevision(m_Browser), 2U);
	EXPECT_FALSE(m_Browser.IsServerlistError());
}

TEST_F(ServerBrowserPublication, RemovedFavoriteCommunityFallsBackWhenUpdatingItsCache)
{
	ASSERT_NO_FATAL_FAILURE(LoadCommunities());
	Publish({Server("Alpha", 8301), Server("Beta", 8302)});
	m_Browser.FavoriteCommunitiesFilter().Add("a");
	m_Browser.Refresh(IServerBrowser::TYPE_FAVORITE_COMMUNITY_1);
	m_Browser.CommunityCache().Update(true);
	ASSERT_EQ(m_Browser.NumServers(), 1);
	ASSERT_STREQ(m_Browser.CommunityCache().CountryTypeFilterKey(), "a");

	m_Browser.CountriesFilter().Add(IServerBrowser::COMMUNITY_ALL, "AA");
	m_Browser.FavoriteCommunitiesFilter().Remove("a");
	m_Browser.CommunityCache().Update(false);

	EXPECT_EQ(m_Browser.GetCurrentType(), IServerBrowser::TYPE_INTERNET);
	EXPECT_EQ(m_Browser.NumServers(), 2);
	ASSERT_EQ(m_Browser.NumSortedServers(), 1);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Beta");
	EXPECT_STREQ(m_Browser.CommunityCache().CountryTypeFilterKey(), IServerBrowser::COMMUNITY_ALL);
}

TEST_F(ServerBrowserPublication, FailedFallbackKeepsPreviousListAndRetriesTheSameRevision)
{
	ASSERT_NO_FATAL_FAILURE(LoadCommunities());
	Publish({Server("Alpha", 8301), Server("Beta", 8302)});
	m_Browser.FavoriteCommunitiesFilter().Add("a");
	m_Browser.Refresh(IServerBrowser::TYPE_FAVORITE_COMMUNITY_1);
	m_Browser.CommunityCache().Update(true);
	m_pHttp->m_Refreshing = false;
	m_Browser.Update();
	ASSERT_EQ(m_Browser.NumServers(), 1);
	const auto *pPrevious = m_Browser.Get(0);
	const uint64_t PreviousRevision = CServerBrowserTestAccess::HttpRevision(m_Browser);

	m_Browser.FavoriteCommunitiesFilter().Remove("a");
	m_pHttp->m_FailAt = 1;
	Publish({Server("Alpha", 8301), Server("Beta", 8302)});
	EXPECT_EQ(m_Browser.GetCurrentType(), IServerBrowser::TYPE_FAVORITE_COMMUNITY_1);
	EXPECT_EQ(m_Browser.Get(0), pPrevious);
	EXPECT_STREQ(m_Browser.CommunityCache().CountryTypeFilterKey(), "a");
	EXPECT_EQ(CServerBrowserTestAccess::HttpRevision(m_Browser), PreviousRevision);

	m_pHttp->m_FailAt = -1;
	Retry();
	EXPECT_EQ(m_Browser.GetCurrentType(), IServerBrowser::TYPE_INTERNET);
	EXPECT_EQ(m_Browser.NumServers(), 2);
	EXPECT_EQ(CServerBrowserTestAccess::HttpRevision(m_Browser), m_pHttp->m_Revision);
}

TEST_F(ServerBrowserPublication, FavoriteCommunityCacheKeepsItsIdentityAfterPlayerCountReorder)
{
	ASSERT_NO_FATAL_FAILURE(LoadCommunities());
	m_Browser.FavoriteCommunitiesFilter().Add("c");
	m_Browser.Refresh(IServerBrowser::TYPE_FAVORITE_COMMUNITY_1);
	m_Browser.CommunityCache().Update(true);
	EXPECT_STREQ(m_Browser.CommunityCache().CountryTypeFilterKey(), "c");
	Publish({Server("Gamma", 8303, 2)});
	EXPECT_STREQ(m_Browser.Communities()[0].Id(), "c");
	// 刷新缓存之前，筛选键也不能跟随旧内存槽位变成另一个社区。
	EXPECT_STREQ(m_Browser.CommunityCache().CountryTypeFilterKey(), "c");
	m_Browser.CommunityCache().Update(false);
	const auto &Selected = m_Browser.CommunityCache().SelectedCommunities();
	ASSERT_EQ(Selected.size(), 1U);
	EXPECT_EQ(Selected[0], m_Browser.Community("c"));
	ASSERT_EQ(m_Browser.CommunityCache().SelectableCountries().size(), 1U);
	EXPECT_STREQ(m_Browser.CommunityCache().SelectableCountries()[0]->Name(), "CC");
	ASSERT_EQ(m_Browser.CommunityCache().SelectableTypes().size(), 1U);
	EXPECT_STREQ(m_Browser.CommunityCache().SelectableTypes()[0]->Name(), "RaceC");
}

TEST_F(ServerBrowserPublication, DisplayOrderPreservesSourceRevisionUntilMetadataOrFilterChanges)
{
	const auto First = Server("Alpha", 8301);
	const auto Second = Server("Beta", 8302);
	Publish({First, Second});
	ASSERT_EQ(m_Browser.NumSortedServers(), 2);
	ASSERT_STREQ(m_Browser.SortedGet(0)->m_aName, "Alpha");
	const auto Sorted = m_Browser.SortedRowsRevision();
	const auto Source = m_Browser.SourceRowsRevision();
	const auto Identity = m_Browser.Get(0)->m_BrowserRevision;
	m_Browser.SetSort(IServerBrowser::SORT_NAME, 1);
	Retry();
	ASSERT_STREQ(m_Browser.SortedGet(0)->m_aName, "Beta");
	EXPECT_NE(m_Browser.SortedRowsRevision(), Sorted);
	EXPECT_EQ(m_Browser.SourceRowsRevision(), Source);
	EXPECT_EQ(m_Browser.Get(0)->m_BrowserRevision, Identity);
	g_Config.m_BrFilterPw = 1;
	Retry();
	EXPECT_NE(m_Browser.SourceRowsRevision(), Source);
	EXPECT_EQ(m_Browser.Get(0)->m_BrowserRevision, Identity);
	const auto Filtered = m_Browser.SourceRowsRevision();
	CServerBrowserTestAccess::SetFirstInfo(m_Browser, Server("New", 8301));
	EXPECT_NE(m_Browser.Get(0)->m_BrowserRevision, Identity);
	EXPECT_NE(m_Browser.SourceRowsRevision(), Filtered);
}

TEST_F(ServerBrowserPublication, MeasuredPingObservesLatestValueAndKeepsProtocolAndPortDistinct)
{
	auto Multi = Server("Dual", 8301);
	Multi.m_NumAddresses = 2;
	ASSERT_EQ(net_addr_from_str(&Multi.m_aAddresses[1], "[::1]:8301"), 0);
	const NETADDR Address = Multi.m_aAddresses[0];
	const NETADDR Alias = Multi.m_aAddresses[1];
	const CServerBrowser &View = m_Browser;
	EXPECT_EQ(View.MeasuredPing(Address), -1);
	EXPECT_EQ(View.MeasuredPing(Alias), -1);
	Publish({Multi});
	ASSERT_EQ(View.MeasuredPing(Address), 42);
	EXPECT_EQ(View.MeasuredPing(Alias), 42);
	auto &Info = CServerBrowserTestAccess::FirstEntry(m_Browser).m_Info;
	const auto Revision = Info.m_BrowserRevision;
	EXPECT_NE(Revision, 0U);
	CServerBrowserTestAccess::SetLatency(m_Browser, Address, 0);
	EXPECT_EQ(Info.m_BrowserRevision, Revision);
	EXPECT_EQ(View.MeasuredPing(Address), 0);
	EXPECT_EQ(View.MeasuredPing(Alias), 0);
	Info.m_LatencyIsEstimated = true;
	EXPECT_EQ(View.MeasuredPing(Address), -1);
	Info.m_LatencyIsEstimated = false;
	Info.m_Latency = CServerInfo::LATENCY_UNKNOWN;
	EXPECT_EQ(View.MeasuredPing(Alias), -1);
	Info.m_Latency = -1;
	EXPECT_EQ(View.MeasuredPing(Address), -1);
	Info.m_Latency = 17;
	NETADDR Other = Address;
	Other.type |= NETTYPE_TW7;
	EXPECT_EQ(View.MeasuredPing(Other), -1);
	Other = Address;
	++Other.port;
	EXPECT_EQ(View.MeasuredPing(Other), -1);
	EXPECT_EQ(View.MeasuredPing(Address), 17);
}

TEST_F(ServerBrowserPublication, MeasuredPingTracksReplacedReassignedAndClearedAddresses)
{
	const auto Old = Server("Old", 8301);
	const auto Next = Server("Next", 8302);
	const NETADDR A = Old.m_aAddresses[0];
	const NETADDR B = Next.m_aAddresses[0];
	EXPECT_EQ(m_Browser.MeasuredPing(A), -1);
	CServerBrowserTestAccess::Add(m_Browser, A, Old);
	auto &Entry = CServerBrowserTestAccess::FirstEntry(m_Browser);
	Entry.m_Info.m_Latency = 12;
	const auto Identity = Entry.m_Info.m_BrowserRevision;
	EXPECT_EQ(m_Browser.MeasuredPing(A), 12);
	EXPECT_EQ(m_Browser.MeasuredPing(B), -1);
	CServerBrowserTestAccess::ReplaceFirstAddress(m_Browser, B);
	EXPECT_NE(Entry.m_Info.m_BrowserRevision, Identity);
	EXPECT_EQ(m_Browser.MeasuredPing(B), -1);
	Entry.m_Info.m_Latency = 15;
	EXPECT_EQ(m_Browser.MeasuredPing(A), -1);
	EXPECT_EQ(m_Browser.MeasuredPing(B), 15);

	// 同地址的新实例接管查询。清空后原行号可立即被复用。
	auto Fresh = Next;
	Fresh.m_Latency = 81;
	CServerBrowserTestAccess::Add(m_Browser, B, Fresh);
	EXPECT_EQ(m_Browser.MeasuredPing(B), 81);
	CServerBrowserTestAccess::CleanUp(m_Browser);
	EXPECT_EQ(m_Browser.MeasuredPing(B), -1);
	CServerBrowserTestAccess::Add(m_Browser, A, Old);
	EXPECT_EQ(m_Browser.MeasuredPing(B), -1);
	EXPECT_EQ(m_Browser.MeasuredPing(A), 0);
}

TEST_F(ServerBrowserPublication, MeasuredPingSurvivesRollbackAndPublicationWithReorderedEntries)
{
	const auto First = Server("First", 8301);
	const auto Second = Server("Second", 8302);
	const NETADDR A = First.m_aAddresses[0];
	const NETADDR B = Second.m_aAddresses[0];
	m_pPings->CachePing(A, 17);
	m_pPings->CachePing(B, 63);
	Publish({First, Second});
	ASSERT_EQ(m_Browser.NumServers(), 2);
	const auto Identity = m_Browser.Get(0)->m_BrowserRevision;
	const auto Source = m_Browser.SourceRowsRevision();
	EXPECT_EQ(m_Browser.MeasuredPing(A), 17);
	EXPECT_EQ(m_Browser.MeasuredPing(B), 63);
	m_pHttp->m_FailAt = 1;
	Publish({Second, First});
	ASSERT_TRUE(m_Browser.IsServerlistError());
	EXPECT_EQ(m_Browser.SourceRowsRevision(), Source);
	EXPECT_EQ(m_Browser.Get(0)->m_BrowserRevision, Identity);
	EXPECT_EQ(m_Browser.MeasuredPing(A), 17);
	EXPECT_EQ(m_Browser.MeasuredPing(B), 63);
	m_pHttp->m_FailAt = -1;
	Retry();
	ASSERT_EQ(m_Browser.NumServers(), 2);
	EXPECT_NE(m_Browser.Get(1)->m_BrowserRevision, Identity);
	EXPECT_EQ(m_Browser.MeasuredPing(A), 17);
	EXPECT_EQ(m_Browser.MeasuredPing(B), 63);
}

TEST_F(ServerBrowserPublication, PingProbeDefersSiblingUntilDeadlineAndNotifiesUnsentRelease)
{
	auto First = Server("CHN 1", 8301);
	auto Second = Server("CHN 2", 8302);
	First.m_LatencyIsEstimated = Second.m_LatencyIsEstimated = true;
	const NETADDR A = First.m_aAddresses[0];
	const NETADDR B = Second.m_aAddresses[0];
	CServerBrowserTestAccess::Add(m_Browser, A, First);
	CServerBrowserTestAccess::Add(m_Browser, B, Second);
	const auto Revision = m_Browser.PingRequestRevision();
	EXPECT_EQ(m_Browser.RequestServerPing(A), 0);
	ASSERT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 1);
	const int64_t RetryAt = m_Browser.RequestServerPing(B);
	ASSERT_GT(RetryAt, 0);
	EXPECT_EQ(m_Browser.RequestServerPing(B), RetryAt);
	EXPECT_EQ(m_Browser.PingRequestRevision(), Revision);
	CServerBrowserTestAccess::ReleaseQueuedRequest(m_Browser);
	EXPECT_NE(m_Browser.PingRequestRevision(), Revision);
	EXPECT_EQ(m_Browser.RequestServerPing(A), RetryAt);
	CServerBrowserTestAccess::AgePingRequestWindow(m_Browser, A);
	EXPECT_EQ(m_Browser.RequestServerPing(B), 0);
	ASSERT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 1);
	EXPECT_EQ(CServerBrowserTestAccess::FirstRequest(m_Browser), m_Browser.Find(B));
}

TEST_F(ServerBrowserPublication, PingTargetsTrackPublishedAddressesAndOnlyRequeryMatchingRowsOnce)
{
	auto Multi = Server("Multi", 8301);
	Multi.m_NumAddresses = 2;
	Multi.m_aAddresses[1] = Multi.m_aAddresses[0];
	Multi.m_aAddresses[1].port = 8302;
	const auto Peer = Server("Peer", 8303);
	auto Other = Server("Other", 8304);
	ASSERT_EQ(net_addr_from_str(&Other.m_aAddresses[0], "127.0.0.2:8304"), 0);
	Publish({Multi, Other, Peer});
	ASSERT_EQ(m_Browser.NumServers(), 3);
	m_pPings->CachePing(Other.m_aAddresses[0], 130);
	m_pPings->CachePing(Multi.m_aAddresses[1], 60);
	m_pPings->m_Queries = 0;
	const auto SortedRevision = m_Browser.SortedRowsRevision();
	const auto FriendRevision = m_Browser.FriendListRevision();
	CServerBrowserTestAccess::SetLatency(m_Browser, Peer.m_aAddresses[0], 50);
	EXPECT_EQ(m_Browser.SortedRowsRevision(), SortedRevision);
	EXPECT_NE(m_Browser.FriendListRevision(), FriendRevision);
	EXPECT_EQ(m_pPings->m_Queries, 2);
	EXPECT_EQ(m_Browser.Get(0)->m_Latency, 60);
	EXPECT_EQ(m_Browser.Get(1)->m_Latency, 42);
	EXPECT_EQ(m_Browser.Get(2)->m_Latency, 50);

	m_pHttp->m_FailAt = 1;
	Publish({Other, Multi});
	ASSERT_EQ(m_Browser.NumServers(), 3);
	CServerBrowserTestAccess::SetLatency(m_Browser, Other.m_aAddresses[0], 70);
	EXPECT_EQ(m_Browser.Get(1)->m_Latency, 70);
	m_pHttp->m_FailAt = -1;
	Retry();
	ASSERT_EQ(m_Browser.NumServers(), 2);
	m_pPings->m_Queries = 0;
	CServerBrowserTestAccess::SetLatency(m_Browser, Multi.m_aAddresses[0], 90);
	EXPECT_EQ(m_pPings->m_Queries, 1);
	EXPECT_EQ(m_Browser.Get(0)->m_Latency, 70);
	EXPECT_EQ(m_Browser.Get(1)->m_Latency, 90);
}

TEST_F(ServerBrowserPublication, NoneCommunityDefaultsToLatencyAscendingWithoutChangingGlobalSort)
{
	ASSERT_NO_FATAL_FAILURE(LoadCommunities());
	g_Config.m_BrSort = IServerBrowser::SORT_NUMPLAYERS;
	g_Config.m_BrSortOrder = 2;

	CServerInfo Slow = Server("Slow", 8304, 8);
	CServerInfo Fast = Server("Fast", 8305, 1);
	CServerInfo Middle = Server("Middle", 8306, 4);
	ASSERT_EQ(net_addr_from_str(&Slow.m_aAddresses[0], "127.0.0.2:8304"), 0);
	ASSERT_EQ(net_addr_from_str(&Fast.m_aAddresses[0], "127.0.0.3:8305"), 0);
	ASSERT_EQ(net_addr_from_str(&Middle.m_aAddresses[0], "127.0.0.4:8306"), 0);
	Publish({Slow, Fast, Middle});

	m_Browser.FavoriteCommunitiesFilter().Add(IServerBrowser::COMMUNITY_NONE);
	m_Browser.Refresh(IServerBrowser::TYPE_FAVORITE_COMMUNITY_1);
	ASSERT_EQ(m_Browser.GetCurrentType(), IServerBrowser::TYPE_FAVORITE_COMMUNITY_1);
	ASSERT_EQ(m_Browser.NumServers(), 3);

	CServerBrowserTestAccess::SetLatency(m_Browser, Slow.m_aAddresses[0], 220);
	CServerBrowserTestAccess::SetLatency(m_Browser, Fast.m_aAddresses[0], 35);
	CServerBrowserTestAccess::SetLatency(m_Browser, Middle.m_aAddresses[0], 110);
	CServerBrowserTestAccess::Sort(m_Browser);

	EXPECT_EQ(m_Browser.GetSortColumn(), IServerBrowser::SORT_PING);
	EXPECT_EQ(m_Browser.GetSortOrder(), 0);
	EXPECT_EQ(g_Config.m_BrSort, IServerBrowser::SORT_NUMPLAYERS);
	EXPECT_EQ(g_Config.m_BrSortOrder, 2);
	ASSERT_EQ(m_Browser.NumSortedServers(), 3);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Fast");
	EXPECT_STREQ(m_Browser.SortedGet(1)->m_aName, "Middle");
	EXPECT_STREQ(m_Browser.SortedGet(2)->m_aName, "Slow");

	// None 页签内的手动排序只保存在该页签，不应改写全局偏好。
	m_Browser.SetSort(IServerBrowser::SORT_NUMPLAYERS, 0);
	EXPECT_EQ(m_Browser.GetSortColumn(), IServerBrowser::SORT_NUMPLAYERS);
	EXPECT_EQ(g_Config.m_BrSort, IServerBrowser::SORT_NUMPLAYERS);
	EXPECT_EQ(g_Config.m_BrSortOrder, 2);
	CServerBrowserTestAccess::Sort(m_Browser);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Slow");
	EXPECT_STREQ(m_Browser.SortedGet(1)->m_aName, "Middle");
	EXPECT_STREQ(m_Browser.SortedGet(2)->m_aName, "Fast");

	// 切到其他社区页签后恢复全局排序偏好。
	m_Browser.FavoriteCommunitiesFilter().Clear();
	m_Browser.FavoriteCommunitiesFilter().Add("a");
	m_Browser.Refresh(IServerBrowser::TYPE_FAVORITE_COMMUNITY_1, true);
	EXPECT_EQ(m_Browser.GetSortColumn(), IServerBrowser::SORT_NUMPLAYERS);
	EXPECT_EQ(m_Browser.GetSortOrder(), 2);
}

TEST_F(ServerBrowserPublication, ProbeReplyReleasesRequestWithoutRebuildingNameSortedRows)
{
	const auto Info = Server("Host", 8301);
	Publish({Info});
	const auto Addr = Info.m_aAddresses[0];
	auto *pEntry = m_Browser.Find(Addr);
	ASSERT_NE(pEntry, nullptr);
	ASSERT_TRUE(pEntry->m_RequestIgnoreInfo);
	const auto Rows = m_Browser.SortedRowsRevision();
	ASSERT_TRUE(m_Browser.QueueRequest(pEntry));
	const int Token = CServerBrowserTestAccess::GenerateToken(m_Browser, Addr);
	pEntry->m_RequestTime = time_get();
	m_Browser.OnServerInfoUpdate(Addr, CServerBrowserTestAccess::BasicToken(Token), &Info);

	EXPECT_FALSE(m_Browser.IsRefreshing());
	EXPECT_FALSE(CServerBrowserTestAccess::NeedsResort(m_Browser));
	Retry();
	EXPECT_EQ(m_Browser.SortedRowsRevision(), Rows);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Host");
}

TEST_F(ServerBrowserPublication, ProbeUsesSubmissionAndReceiveTimesWithoutCountingTokenExchange)
{
	constexpr auto Ms = time_freq() / 1000;
	for(const bool Deferred : {false, true})
	{
		auto Info = Server("Timing", Deferred ? 8302 : 8301);
		if(Deferred)
			Info.m_aAddresses[0].type |= NETTYPE_TW7;
		Publish({Info});
		const auto &Addr = Info.m_aAddresses[0];
		auto *pEntry = m_Browser.Find(Addr);
		ASSERT_NE(pEntry, nullptr);
		ASSERT_TRUE(m_Browser.QueueRequest(pEntry));
		pEntry->m_RequestTime = 100 * Ms;
		pEntry->m_RequestSentAt = Deferred ? -1 : 120 * Ms;
		const int Token = CServerBrowserTestAccess::GenerateToken(m_Browser, Addr);
		const SNetConnlessTiming Timing{150 * Ms, Deferred ? 131 * Ms : -1};
		m_Browser.OnServerInfoUpdate(Addr, CServerBrowserTestAccess::BasicToken(Token), &Info, &Timing);
		ASSERT_FALSE(m_Browser.IsRefreshing());
		EXPECT_EQ(m_Browser.MeasuredPing(Addr), Deferred ? 19 : 30);
		EXPECT_EQ(pEntry->m_RequestSentAt, -1);
	}
}

TEST_F(ServerBrowserPublication, ProbeReplyImmediatelyFreesTheOnlySlotForTheNextQuery)
{
	CLoopbackClient First, Second;
	ASSERT_TRUE(First.Open());
	ASSERT_TRUE(Second.Open(First.m_Address.port));
	CServerBrowserTestAccess::SetNetClient(m_Browser, &First.m_Client);
	g_Config.m_Debug = 0;
	const auto Info = Server("First", First.m_Address.port);
	Publish({Info, Server("Second", Second.m_Address.port)});
	auto *pFirst = m_Browser.Find(First.m_Address);
	auto *pSecond = m_Browser.Find(Second.m_Address);
	ASSERT_NE(pFirst, nullptr);
	ASSERT_NE(pSecond, nullptr);
	CServerBrowserTestAccess::SetMaxRequests(m_Browser, 1);
	ASSERT_TRUE(m_Browser.QueueRequest(pFirst));
	ASSERT_TRUE(m_Browser.QueueRequest(pSecond));
	const auto Before = time_get_impl();
	m_Browser.Update();
	EXPECT_GE(pFirst->m_RequestSentAt, Before);
	EXPECT_LE(pFirst->m_RequestSentAt, time_get_impl());
	ASSERT_TRUE(First.ReadQuery(First.m_Address));
	ASSERT_EQ(pSecond->m_RequestTime, 0);
	EXPECT_EQ(pSecond->m_RequestSentAt, -1);

	const int Token = CServerBrowserTestAccess::GenerateToken(m_Browser, First.m_Address);
	m_Browser.OnServerInfoUpdate(First.m_Address, CServerBrowserTestAccess::BasicToken(Token), &Info);
	m_Browser.Update();
	EXPECT_TRUE(Second.ReadQuery(First.m_Address));
	EXPECT_EQ(CServerBrowserTestAccess::NumRequests(m_Browser), 1);
}
