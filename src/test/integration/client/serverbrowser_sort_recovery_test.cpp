#include <test/support/serverbrowser_fixture.h>

using ServerBrowserSortRecovery = ServerBrowserTests::CServerBrowserFixture;
using ServerBrowserTests::CPublicationLogger;

TEST(ServerBrowserFilter, HighlightPreservesTokenPriorityQuotedCaseAndUtf8ByteRange)
{
	CServerBrowserFilter Filter;
	char aQuery[128] = "  世界 ; \"Alpha\" ; alpha  ";
	ASSERT_TRUE(Filter.Set(aQuery));
	EXPECT_FALSE(Filter.Set(aQuery));
	const char *pText = "Alpha 世界!";
	const auto Match = Filter.Highlight(pText);
	EXPECT_EQ(Match.m_pBegin, pText + 6);
	EXPECT_EQ(Match.m_Bytes, 6);
	EXPECT_TRUE(Filter.Matches("ALPHA"));
	str_copy(aQuery, " \"Alpha\" ");
	ASSERT_TRUE(Filter.Set(aQuery));
	EXPECT_TRUE(Filter.Matches("Alpha"));
	EXPECT_FALSE(Filter.Matches("ALPHA"));
	EXPECT_FALSE(Filter.Matches("Alpha!"));
	EXPECT_EQ(Filter.Highlight("Alpha").m_Bytes, 5);
	EXPECT_EQ(Filter.Highlight("Alpha!").m_pBegin, nullptr);
	ASSERT_TRUE(Filter.Set("\""));
	EXPECT_TRUE(Filter.Matches(""));
	EXPECT_EQ(Filter.Highlight("a\"b").m_Bytes, 1);
	ASSERT_TRUE(Filter.Set("\"\""));
	EXPECT_TRUE(Filter.Matches(""));
	EXPECT_EQ(Filter.Highlight("").m_pBegin, nullptr);
	ASSERT_TRUE(Filter.Set(" ; ; "));
	EXPECT_TRUE(Filter.Active());
	EXPECT_FALSE(Filter.Matches("anything"));
}

TEST(ServerBrowserFilter, RefreshingExternalMatchesUpdatesBothFiltersWithoutRetokenizing)
{
	CServerBrowserFilterCache Cache;
	CServerInfo Info{};
	int Searches = 0;
	int Exclusions = 0;
	bool IsSolo = true;
	const auto Search = [&](const CServerInfo *pInfo, const char *pToken, bool Exact) {
		EXPECT_EQ(pInfo, &Info);
		EXPECT_TRUE(Exact);
		EXPECT_STREQ(pToken, "solo");
		++Searches;
		return IsSolo ? IServerBrowser::QUICK_DIFFICULTY : 0;
	};
	const auto Exclude = [&](const CServerInfo *, const char *pToken, bool Exact) {
		EXPECT_FALSE(Exact);
		EXPECT_STREQ(pToken, "hard");
		return ++Exclusions > 1;
	};
	Cache.Prepare(1, "", "", false);
	EXPECT_FALSE(Cache.InvalidateQuickMatches());
	Cache.Prepare(1, "\"solo\"", "hard", false);
	EXPECT_TRUE(Cache.Matches(0, Info, Search, Exclude));
	EXPECT_TRUE(Cache.Matches(0, Info, Search, Exclude));
	EXPECT_EQ(Searches, 1);
	EXPECT_EQ(Exclusions, 1);
	EXPECT_TRUE(Cache.InvalidateQuickMatches());
	EXPECT_FALSE(Cache.Matches(0, Info, Search, Exclude));
	EXPECT_EQ(Searches, 2);
	EXPECT_EQ(Exclusions, 2);
	IsSolo = false;
	EXPECT_TRUE(Cache.InvalidateQuickMatches());
	EXPECT_FALSE(Cache.Matches(0, Info, Search, Exclude));
	EXPECT_EQ(Info.m_QuickSearchHit, 0);
	EXPECT_EQ(Exclusions, 2);
}

TEST_F(ServerBrowserSortRecovery, ResortedSearchRefreshesAllHitKindsAndReplacedRows)
{
	auto First = Server("Alpha", 8301);
	str_copy(First.m_aMap, "Town");
	str_copy(First.m_vClients[0].m_aClan, "Guild");
	str_copy(g_Config.m_BrFilterString, "town; ALPHA; \"Guild\"");
	Publish({First, Server("Other", 8302)});
	ASSERT_EQ(m_Browser.NumSortedServers(), 1);
	const int AllHits = IServerBrowser::QUICK_SERVERNAME | IServerBrowser::QUICK_MAPNAME | IServerBrowser::QUICK_PLAYER;
	EXPECT_EQ(m_Browser.SortedGet(0)->m_QuickSearchHit, AllHits);
	g_Config.m_BrSort = IServerBrowser::SORT_PING;
	m_Browser.Update();
	ASSERT_EQ(m_Browser.NumSortedServers(), 1);
	EXPECT_EQ(m_Browser.SortedGet(0)->m_QuickSearchHit, AllHits);

	CServerBrowserTestAccess::SetFirstInfo(m_Browser, Server("New", 8301));
	m_Browser.RequestResort();
	m_Browser.Update();
	EXPECT_EQ(m_Browser.NumSortedServers(), 0);
	Publish({Server("New", 8301), Server("Alpha", 8302)});
	ASSERT_EQ(m_Browser.NumSortedServers(), 1);
	EXPECT_EQ(m_Browser.SortedGet(0)->m_QuickSearchHit, IServerBrowser::QUICK_SERVERNAME);
	str_copy(g_Config.m_BrExcludeString, "ddrace");
	m_Browser.RequestResort();
	m_Browser.Update();
	EXPECT_EQ(m_Browser.NumSortedServers(), 0);
	str_copy(g_Config.m_BrExcludeString, "\"ddrace\"");
	str_copy(g_Config.m_BrFilterString, "new");
	m_Browser.RequestResort();
	m_Browser.Update();
	ASSERT_EQ(m_Browser.NumSortedServers(), 1);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "New");
}

TEST_F(ServerBrowserSortRecovery, FailedHttpReplacementDiscardsSearchRowsBeforeResortingThePreviousList)
{
	str_copy(g_Config.m_BrFilterString, "alpha");
	Publish({Server("Alpha", 8301), Server("Other", 8302)});
	ASSERT_EQ(m_Browser.NumSortedServers(), 1);
	const auto Revision = CServerBrowserTestAccess::HttpRevision(m_Browser);
	m_Friends.m_Calls = 0;
	m_Friends.m_FailAt = 2;
	Publish({Server("Other", 8301), Server("New Alpha", 8302)});
	ASSERT_EQ(CServerBrowserTestAccess::HttpRevision(m_Browser), Revision);
	m_Friends.m_FailAt = 0;
	m_Browser.RequestResort();
	m_Browser.Update();
	ASSERT_EQ(m_Browser.NumSortedServers(), 1);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Alpha");
	Retry();
	ASSERT_EQ(m_Browser.NumSortedServers(), 1);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "New Alpha");
}

TEST_F(ServerBrowserSortRecovery, ConnectingAndSpectatorTogglesRecountWithoutChangingServerOrder)
{
	auto First = Server("Alpha", 8301, 3);
	First.m_NumPlayers = 2;
	First.m_vClients[1].m_Player = false;
	for(auto &Player : First.m_vClients)
		str_copy(Player.m_aName, "(connecting)");
	str_copy(First.m_vClients[2].m_aClan, "Guild");
	auto Second = Server("Beta", 8302);
	str_copy(Second.m_vClients[0].m_aName, "(connecting)");
	str_copy(g_Config.m_BrFilterString, "connecting");
	Publish({First, Second});
	EXPECT_EQ(m_Browser.NumSortedServers(), 2);
	EXPECT_EQ(m_Browser.NumSortedPlayers(), 4);
	g_Config.m_BrFilterConnectingPlayers = 1;
	m_Browser.Update();
	ASSERT_EQ(m_Browser.NumSortedServers(), 1);
	EXPECT_EQ(m_Browser.NumSortedPlayers(), 1);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Alpha");
	g_Config.m_BrFilterSpectators = 1;
	m_Browser.Update();
	EXPECT_EQ(m_Browser.NumSortedPlayers(), 1);
	g_Config.m_BrFilterConnectingPlayers = 0;
	m_Browser.Update();
	ASSERT_EQ(m_Browser.NumSortedServers(), 2);
	EXPECT_EQ(m_Browser.NumSortedPlayers(), 3);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Alpha");
}

TEST_F(ServerBrowserSortRecovery, NumericColumnsKeepPublicationOrderForTiesInBothDirections)
{
	constexpr int Count = CServerInfo::LATENCY_UNKNOWN + 2;
	std::vector<CServerInfo> vServers;
	vServers.reserve(Count);
	for(int i = 0; i < Count; ++i)
		vServers.push_back(Server("Host", 8301 + i, i % 4));
	Publish(std::move(vServers));
	ASSERT_EQ(m_Browser.NumSortedServers(), Count);
	for(int i = 0; i < Count; ++i)
	{
		CServerInfo &Info = CServerBrowserTestAccess::Entry(m_Browser, i).m_Info;
		Info.m_Latency = i % 3 == 0 ? CServerInfo::LATENCY_UNKNOWN : i % 11;
		Info.m_QmClientCount = i % 5;
	}
	const auto CheckOrder = [&](int Column, int Order, int CServerInfo::*pField, bool LargerFirst) {
		m_Browser.SetSort(Column, Order);
		m_Browser.Update();
		ASSERT_EQ(m_Browser.NumSortedServers(), Count);
		for(int i = 1; i < Count; ++i)
		{
			const auto *pLeft = m_Browser.SortedGet(i - 1);
			const auto *pRight = m_Browser.SortedGet(i);
			if(pLeft->*pField == pRight->*pField)
				ASSERT_LT(pLeft->m_ServerIndex, pRight->m_ServerIndex);
			else if(LargerFirst)
				ASSERT_GT(pLeft->*pField, pRight->*pField);
			else
				ASSERT_LT(pLeft->*pField, pRight->*pField);
		}
	};
	for(int Order : {0, 1})
	{
		CheckOrder(IServerBrowser::SORT_PING, Order, &CServerInfo::m_Latency, Order == 1);
		CheckOrder(IServerBrowser::SORT_NUMPLAYERS, Order, &CServerInfo::m_NumFilteredPlayers, Order == 0);
		CheckOrder(IServerBrowser::SORT_QM_CLIENTS, Order, &CServerInfo::m_QmClientCount, Order == 0);
	}
	// 外部客户端计数可能超出常规人数范围，既不能截断，也不能把特殊值移到末尾。
	CServerBrowserTestAccess::Entry(m_Browser, 17).m_Info.m_QmClientCount = Count;
	CheckOrder(IServerBrowser::SORT_QM_CLIENTS, 0, &CServerInfo::m_QmClientCount, true);
	EXPECT_EQ(m_Browser.SortedGet(0)->m_ServerIndex, 17);
}

TEST_F(ServerBrowserSortRecovery, DifficultyLooksUpEachMatchingServerOnceAndRefreshesKeysOnResort)
{
	int Calls = 0;
	int AlphaPoints = 30;
	CServerBrowserTestAccess::SetDifficultySortKeyFunction(m_Browser, [&](const CServerInfo *pInfo) {
		++Calls;
		EXPECT_STRNE(pInfo->m_aName, "Excluded");
		return SQmMapDifficultySortKey{2, str_comp(pInfo->m_aName, "Alpha") == 0 ? AlphaPoints : 10};
	});
	str_copy(g_Config.m_BrExcludeString, "Excluded");
	g_Config.m_BrSort = IServerBrowser::SORT_DIFFICULTY;
	Publish({Server("Alpha", 8301), Server("Excluded", 8302), Server("Gamma", 8303), Server("Beta", 8304)});
	ASSERT_EQ(m_Browser.NumSortedServers(), 3);
	EXPECT_EQ(Calls, 3);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Gamma");
	EXPECT_STREQ(m_Browser.SortedGet(1)->m_aName, "Beta");
	EXPECT_STREQ(m_Browser.SortedGet(2)->m_aName, "Alpha");

	AlphaPoints = 0;
	m_Browser.RequestResort();
	m_Browser.Update();
	EXPECT_EQ(Calls, 6);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Alpha");
	EXPECT_STREQ(m_Browser.SortedGet(1)->m_aName, "Gamma");
	EXPECT_STREQ(m_Browser.SortedGet(2)->m_aName, "Beta");
}

TEST_F(ServerBrowserSortRecovery, FailedDifficultyLookupPreservesOrderAndRetryReadsNewKeys)
{
	Publish({Server("Alpha", 8301), Server("Beta", 8302), Server("Gamma", 8303)});
	const auto Revision = m_Browser.FriendListRevision();
	const auto *pFirst = m_Browser.SortedGet(0);
	bool Fail = true;
	CServerBrowserTestAccess::SetDifficultySortKeyFunction(m_Browser, [&](const CServerInfo *pInfo) {
		if(Fail && pInfo->m_aName[0] == 'B')
			throw std::bad_alloc();
		return SQmMapDifficultySortKey{2, !Fail && pInfo->m_aName[0] == 'A' ? 20 : 10};
	});
	g_Config.m_BrSort = IServerBrowser::SORT_DIFFICULTY;
	m_Browser.RequestResort();
	EXPECT_NO_THROW(m_Browser.Update());
	EXPECT_TRUE(m_Browser.IsServerlistError());
	EXPECT_EQ(m_Browser.FriendListRevision(), Revision);
	EXPECT_EQ(m_Browser.SortedGet(0), pFirst);
	EXPECT_STREQ(m_Browser.SortedGet(1)->m_aName, "Beta");
	EXPECT_STREQ(m_Browser.SortedGet(2)->m_aName, "Gamma");

	Fail = false;
	Retry();
	EXPECT_FALSE(m_Browser.IsServerlistError());
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Beta");
	EXPECT_STREQ(m_Browser.SortedGet(1)->m_aName, "Gamma");
	EXPECT_STREQ(m_Browser.SortedGet(2)->m_aName, "Alpha");
}

TEST_F(ServerBrowserSortRecovery, FailedResortKeepsVisibleOrderAndPlayerCountsUntilRetry)
{
	auto Alpha = Server("Alpha", 8301, 2);
	Alpha.m_NumPlayers = 1;
	Alpha.m_vClients[1].m_Player = false;
	Publish({Alpha, Server("Beta", 8302, 2)});
	const auto *pFirst = m_Browser.SortedGet(0);
	const auto Revision = m_Browser.FriendListRevision();
	m_Friends.AddFriend("Player0", "");
	m_Friends.m_Calls = 0;
	m_Friends.m_FailAt = 3;
	g_Config.m_BrFilterSpectators = 1;
	g_Config.m_BrSortOrder = 1;
	m_Browser.RequestResort();
	EXPECT_NO_THROW(m_Browser.Update());
	EXPECT_EQ(m_Browser.SortedGet(0), pFirst);
	EXPECT_EQ(m_Browser.NumSortedPlayers(), 4);
	EXPECT_EQ(m_Browser.Get(0)->m_NumFilteredPlayers, 2);
	EXPECT_EQ(m_Browser.FriendListRevision(), Revision);
	EXPECT_EQ(CServerBrowserTestAccess::HttpRevision(m_Browser), 1U);
	EXPECT_TRUE(m_Browser.IsServerlistError());
	EXPECT_TRUE(CServerBrowserTestAccess::NeedsResort(m_Browser));
	m_Friends.m_FailAt = 0;
	Retry();
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Beta");
	EXPECT_EQ(m_Browser.NumSortedPlayers(), 3);
	EXPECT_EQ(m_Browser.Get(0)->m_NumFilteredPlayers, 1);
	EXPECT_FALSE(m_Browser.IsServerlistError());
	EXPECT_FALSE(CServerBrowserTestAccess::NeedsResort(m_Browser));
}

TEST_F(ServerBrowserSortRecovery, PartialFriendUpdateRestoresCompletedAndIncompleteCaches)
{
	const auto Alpha = Server("Alpha", 8301, 2);
	const auto Beta = Server("Beta", 8302, 2);
	Publish({Alpha, Beta});
	auto *pAlpha = m_Browser.Find(Alpha.m_aAddresses[0]);
	auto *pBeta = m_Browser.Find(Beta.m_aAddresses[0]);
	const auto OldFriendsRevision = pAlpha->m_FriendStateRevision;
	m_Friends.AddFriend("Player0", "");
	m_Friends.AddFriend("Player1", "");
	m_Friends.m_Calls = 0;
	m_Friends.m_FailAt = 4;
	m_Browser.RequestResort();
	EXPECT_NO_THROW(m_Browser.Update());
	for(const auto *pEntry : {pAlpha, pBeta})
	{
		EXPECT_EQ(pEntry->m_Info.m_FriendState, IFriends::FRIEND_NO);
		EXPECT_EQ(pEntry->m_Info.m_FriendNum, 0);
		EXPECT_EQ(pEntry->m_FriendStateRevision, OldFriendsRevision);
		EXPECT_TRUE(pEntry->m_FriendStateValid);
		for(const auto &Client : pEntry->m_Info.m_vClients)
			EXPECT_EQ(Client.m_FriendState, IFriends::FRIEND_NO);
	}
	m_Friends.m_FailAt = 0;
	Retry();
	EXPECT_EQ(m_Friends.m_Calls, 8);
	for(const auto *pEntry : {pAlpha, pBeta})
	{
		EXPECT_EQ(pEntry->m_Info.m_FriendNum, 2);
		EXPECT_EQ(pEntry->m_FriendStateRevision, m_Friends.Revision());
	}
}

TEST_F(ServerBrowserSortRecovery, FailedSearchRestoresHighlightsAndFavoritesThenUsesLatestSelection)
{
	const auto Alpha = Server("Alpha", 8301, 2);
	const auto Beta = Server("Beta", 8302, 2);
	Publish({Alpha, Beta});
	const auto OldAllowPing = m_Browser.Get(0)->m_FavoriteAllowPing;
	m_pFavorites->Add(Alpha.m_aAddresses, 1);
	m_pFavorites->AllowPing(Alpha.m_aAddresses, 1, true);
	m_Friends.AddFriend("Player0", "");
	m_Friends.m_Calls = 0;
	m_Friends.m_FailAt = 3;
	str_copy(g_Config.m_BrFilterString, "Player0");
	m_Browser.RequestResort();
	EXPECT_NO_THROW(m_Browser.Update());
	EXPECT_EQ(m_Browser.NumSortedServers(), 2);
	EXPECT_EQ(m_Browser.Get(0)->m_QuickSearchHit, 0);
	EXPECT_EQ(m_Browser.Get(0)->m_Favorite, TRISTATE::NONE);
	EXPECT_EQ(m_Browser.Get(0)->m_FavoriteAllowPing, OldAllowPing);
	str_copy(g_Config.m_BrFilterString, "Beta");
	m_pFavorites->Remove(Alpha.m_aAddresses, 1);
	m_pFavorites->Add(Beta.m_aAddresses, 1);
	m_Friends.m_FailAt = 0;
	Retry();
	ASSERT_EQ(m_Browser.NumSortedServers(), 1);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Beta");
	EXPECT_EQ(m_Browser.SortedGet(0)->m_QuickSearchHit, IServerBrowser::QUICK_SERVERNAME);
	EXPECT_NE(m_Browser.SortedGet(0)->m_Favorite, TRISTATE::NONE);
}

TEST_F(ServerBrowserSortRecovery, FailedResortRetriesTheSameFavoriteRevisionAndLaterPingChanges)
{
	const auto ServerInfo = Server("Alpha", 8301);
	Publish({ServerInfo});
	m_pFavorites->Add(ServerInfo.m_aAddresses, 1);
	m_Friends.AddFriend("Player0", "");
	m_Friends.m_Calls = 0;
	m_Friends.m_FailAt = 1;
	m_Browser.RequestResort();
	m_Browser.Update();
	ASSERT_TRUE(m_Browser.IsServerlistError());
	EXPECT_EQ(m_Browser.Get(0)->m_Favorite, TRISTATE::NONE);
	m_Friends.m_FailAt = 0;
	Retry();
	ASSERT_FALSE(m_Browser.IsServerlistError());
	EXPECT_EQ(m_Browser.Get(0)->m_Favorite, TRISTATE::ALL);
	EXPECT_EQ(m_Browser.Get(0)->m_FavoriteAllowPing, TRISTATE::NONE);
	m_pFavorites->AllowPing(ServerInfo.m_aAddresses, 1, true);
	m_Browser.RequestResort();
	m_Browser.Update();
	EXPECT_EQ(m_Browser.Get(0)->m_FavoriteAllowPing, TRISTATE::ALL);
}

TEST_F(ServerBrowserSortRecovery, FailedClanModeChangeRestoresFriendCacheValidity)
{
	m_Friends.AddFriend("Player0", "OldClan");
	auto Alpha = Server("Alpha", 8301);
	str_copy(Alpha.m_vClients[0].m_aClan, "NewClan");
	const auto Beta = Server("Beta", 8302);
	Publish({Alpha, Beta});
	g_Config.m_ClFriendsIgnoreClan = 1;
	m_Friends.m_Calls = 0;
	m_Friends.m_FailAt = 2;
	m_Browser.RequestResort();
	EXPECT_NO_THROW(m_Browser.Update());
	EXPECT_FALSE(m_Browser.Find(Alpha.m_aAddresses[0])->m_FriendStateIgnoreClan);
	EXPECT_EQ(m_Browser.Get(0)->m_FriendNum, 0);
	m_Friends.m_FailAt = 0;
	Retry();
	EXPECT_EQ(m_Friends.m_Calls, 4);
	EXPECT_TRUE(m_Browser.Find(Alpha.m_aAddresses[0])->m_FriendStateIgnoreClan);
	EXPECT_EQ(m_Browser.Get(0)->m_FriendNum, 1);
}

TEST_F(ServerBrowserSortRecovery, FailedHashChangeRemainsRetryableAfterTheOptionIsRestored)
{
	Publish({Server("Alpha", 8301)});
	ASSERT_FALSE(CServerBrowserTestAccess::NeedsResort(m_Browser));
	m_Friends.AddFriend("Player0", "");
	m_Friends.m_Calls = 0;
	m_Friends.m_FailAt = 1;
	g_Config.m_BrSortOrder = 1;
	EXPECT_NO_THROW(m_Browser.Update());
	g_Config.m_BrSortOrder = 0;
	m_Friends.m_FailAt = 0;
	Retry();
	EXPECT_EQ(m_Friends.m_Calls, 2);
	EXPECT_EQ(m_Browser.Get(0)->m_FriendNum, 1);
	EXPECT_FALSE(m_Browser.IsServerlistError());
}

TEST_F(ServerBrowserSortRecovery, RetryCooldownDoesNotQueryFriendsEveryFrame)
{
	Publish({Server("Alpha", 8301)});
	m_Friends.AddFriend("Player0", "");
	m_Friends.m_Calls = 0;
	m_Friends.m_FailAt = 1;
	m_Browser.RequestResort();
	EXPECT_NO_THROW(m_Browser.Update());
	m_Friends.m_FailAt = 0;
	m_Now += time_freq() - 1;
	m_Browser.Update();
	EXPECT_EQ(m_Friends.m_Calls, 1);
	EXPECT_EQ(m_Browser.Get(0)->m_FriendNum, 0);
	++m_Now;
	m_Browser.Update();
	EXPECT_EQ(m_Friends.m_Calls, 2);
	EXPECT_EQ(m_Browser.Get(0)->m_FriendNum, 1);
}

TEST_F(ServerBrowserSortRecovery, ManualRefreshRecoversBeforeTheSortRetryDeadline)
{
	Publish({Server("Alpha", 8301)});
	m_Friends.AddFriend("Player0", "");
	m_Friends.m_Calls = 0;
	m_Friends.m_FailAt = 1;
	m_Browser.RequestResort();
	EXPECT_NO_THROW(m_Browser.Update());
	m_Friends.m_FailAt = 0;
	m_Browser.Refresh(IServerBrowser::TYPE_INTERNET);
	EXPECT_EQ(m_Now, 100);
	EXPECT_EQ(m_Browser.Get(0)->m_FriendNum, 1);
	EXPECT_TRUE(m_pHttp->m_Refreshing);
	EXPECT_FALSE(m_Browser.IsServerlistError());
}

TEST_F(ServerBrowserSortRecovery, NewHttpPublicationClearsSortFailureAndReusesScratchForNewEntries)
{
	Publish({Server("Old", 8301)});
	m_Friends.AddFriend("Player0", "");
	m_Friends.m_Calls = 0;
	m_Friends.m_FailAt = 1;
	m_Browser.RequestResort();
	EXPECT_NO_THROW(m_Browser.Update());
	m_Friends.m_FailAt = 0;
	Publish({Server("New A", 8302), Server("New B", 8303)});
	ASSERT_EQ(m_Browser.NumSortedServers(), 2);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "New A");
	EXPECT_FALSE(m_Browser.IsServerlistError());
	g_Config.m_BrSortOrder = 1;
	m_Browser.Update();
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "New B");
	const auto Revision = m_Browser.FriendListRevision();
	Retry();
	EXPECT_EQ(m_Browser.FriendListRevision(), Revision);
}

TEST_F(ServerBrowserSortRecovery, RepeatedFailuresLogOnceAndCanReportAgainAfterRecovery)
{
	CPublicationLogger Logger;
	CLogScope Scope(&Logger);
	Publish({Server("Alpha", 8301)});
	m_Friends.AddFriend("Player0", "");
	m_Friends.m_Calls = 0;
	m_Friends.m_FailAt = 1;
	m_Browser.RequestResort();
	EXPECT_NO_THROW(m_Browser.Update());
	EXPECT_EQ(Logger.m_Messages, 1);
	m_Friends.m_FailAt = 2;
	EXPECT_NO_THROW(Retry());
	EXPECT_EQ(Logger.m_Messages, 1);
	m_Friends.m_FailAt = 0;
	Retry();
	m_Friends.RemoveFriend("Player0", "");
	m_Friends.m_FailAt = m_Friends.m_Calls + 1;
	m_Browser.RequestResort();
	EXPECT_NO_THROW(m_Browser.Update());
	EXPECT_EQ(Logger.m_Messages, 2);
}

TEST_F(ServerBrowserSortRecovery, SuccessfulResortReusesValidFriendResults)
{
	Publish({Server("Alpha", 8301, 2)});
	const int Queries = m_Friends.m_Calls;
	str_copy(g_Config.m_BrFilterString, "Player0");
	m_Browser.RequestResort();
	m_Browser.Update();
	EXPECT_EQ(m_Friends.m_Calls, Queries);
	EXPECT_EQ(m_Browser.NumSortedServers(), 1);
	EXPECT_EQ(m_Browser.Get(0)->m_QuickSearchHit, IServerBrowser::QUICK_PLAYER);
}

TEST_F(ServerBrowserSortRecovery, CommunitySelectionTracksExclusionsAndPlayerCountReordering)
{
	ASSERT_NO_FATAL_FAILURE(LoadCommunities());
	Publish({Server("Alpha", 8301, 3), Server("Beta", 8302)});
	const auto All = m_Browser.CurrentCommunitiesHash();
	m_Browser.CommunitiesFilter().Add("a");
	EXPECT_NE(m_Browser.CurrentCommunitiesHash(), All);
	m_Browser.CommunityCache().Update(false);
	ASSERT_FALSE(m_Browser.CommunityCache().SelectedCommunities().empty());
	EXPECT_STREQ(m_Browser.CommunityCache().SelectedCommunities().front()->Id(), "b");
	m_Browser.CommunitiesFilter().Remove("a");
	EXPECT_EQ(m_Browser.CurrentCommunitiesHash(), All);
	m_Browser.CommunitiesFilter().Add("b");
	EXPECT_NE(m_Browser.CurrentCommunitiesHash(), All);
	m_Browser.CommunitiesFilter().Clear();
	EXPECT_EQ(m_Browser.CurrentCommunitiesHash(), All);

	Publish({Server("Alpha", 8301), Server("Beta", 8302, 3)});
	EXPECT_NE(m_Browser.CurrentCommunitiesHash(), All);
	m_Browser.CommunityCache().Update(false);
	ASSERT_FALSE(m_Browser.CommunityCache().SelectedCommunities().empty());
	EXPECT_STREQ(m_Browser.CommunityCache().SelectedCommunities().front()->Id(), "b");
}

TEST_F(ServerBrowserSortRecovery, FailedResortRestoresCommunityCountsAndResourceIdentity)
{
	ASSERT_NO_FATAL_FAILURE(LoadCommunities());
	Publish({Server("Alpha", 8301, 3), Server("Beta", 8302)});
	const auto *pCountry = &m_Browser.Community("a")->Countries()[0];
	m_Friends.AddFriend("Player0", "");
	m_Friends.m_Calls = 0;
	m_Friends.m_FailAt = 4;
	m_Browser.RequestResort();
	EXPECT_NO_THROW(m_Browser.Update());
	EXPECT_EQ(m_Browser.Community("a")->NumPlayers(), 3);
	EXPECT_EQ(m_Browser.Community("b")->NumPlayers(), 1);
	EXPECT_STREQ(m_Browser.Communities()[0].Id(), "a");
	EXPECT_EQ(&m_Browser.Community("a")->Countries()[0], pCountry);
	m_Friends.m_FailAt = 0;
	Retry();
	EXPECT_FALSE(m_Browser.IsServerlistError());
	EXPECT_EQ(m_Browser.NumSortedPlayers(), 4);
}

TEST_F(ServerBrowserSortRecovery, UnknownFriendExceptionLeavesThePublishedStateUsable)
{
	Publish({Server("Alpha", 8301)});
	const auto *pEntry = m_Browser.Get(0);
	m_Friends.AddFriend("Player0", "");
	m_Friends.m_Calls = 0;
	m_Friends.m_FailAt = 1;
	m_Friends.m_UnknownFailure = true;
	m_Browser.RequestResort();
	EXPECT_NO_THROW(m_Browser.Update());
	EXPECT_EQ(m_Browser.Get(0), pEntry);
	EXPECT_EQ(m_Browser.SortedGet(0), pEntry);
	EXPECT_EQ(m_Browser.NumSortedPlayers(), 1);
	m_Friends.m_FailAt = 0;
	Retry();
	EXPECT_FALSE(m_Browser.IsServerlistError());
}

TEST_F(ServerBrowserSortRecovery, PingBatchesKeepHiddenRowsOutAndReturnTiesToPublicationOrder)
{
	g_Config.m_BrSort = IServerBrowser::SORT_PING;
	str_copy(g_Config.m_BrFilterString, "Visible");
	std::vector<CServerInfo> vServers;
	for(int Index = 0; Index < 9; ++Index)
		vServers.push_back(Server(Index == 8 ? "Hidden" : "Visible", 8301 + Index));
	Publish(std::move(vServers));
	ASSERT_EQ(m_Browser.NumSortedServers(), 8);
	const auto Ping = [&](int Index, int Value) {
		m_Browser.SetCurrentServerPing(m_Browser.Get(Index)->m_aAddresses[0], Value);
	};

	Ping(8, 1);
	EXPECT_FALSE(CServerBrowserTestAccess::NeedsResort(m_Browser));
	EXPECT_EQ(m_Browser.Get(8)->m_Latency, 1);
	for(int Order : {0, 1})
	{
		m_Browser.SetSort(IServerBrowser::SORT_PING, Order);
		m_Browser.Update();
		Ping(6, 125);
		Ping(6, 10);
		Ping(3, 10);
		Retry();
		ASSERT_EQ(m_Browser.NumSortedServers(), 8);
		EXPECT_EQ(m_Browser.SortedGet(Order ? 6 : 0)->m_ServerIndex, 3);
		EXPECT_EQ(m_Browser.SortedGet(Order ? 7 : 1)->m_ServerIndex, 6);

		const auto Rows = m_Browser.SortedRowsRevision();
		Ping(6, 11);
		Ping(3, 11);
		Retry();
		EXPECT_EQ(m_Browser.SortedRowsRevision(), Rows);
		Ping(6, 42);
		Ping(3, 42);
		Retry();
		ASSERT_EQ(m_Browser.NumSortedServers(), 8);
		for(int Index = 0; Index < 8; ++Index)
			EXPECT_EQ(m_Browser.SortedGet(Index)->m_ServerIndex, Index);
	}
}

TEST_F(ServerBrowserSortRecovery, IncrementalPingOrderMatchesCompleteSortForFavoritesAndPlayerCounts)
{
	std::vector<CServerInfo> vServers;
	for(int Index = 0; Index < 12; ++Index)
		vServers.push_back(Server("Host", 8301 + Index, Index % 4));
	m_pFavorites->Add(vServers[2].m_aAddresses, 1);
	m_pFavorites->Add(vServers[6].m_aAddresses, 1);
	Publish(std::move(vServers));
	ASSERT_EQ(m_Browser.NumSortedServers(), 12);
	const auto Check = [&](int Column, int Order) {
		m_Browser.SetSort(Column, Order);
		m_Browser.Update();
		m_Browser.SetCurrentServerPing(m_Browser.Get(6)->m_aAddresses[0], 215);
		m_Browser.SetCurrentServerPing(m_Browser.Get(7)->m_aAddresses[0], 102);
		m_Browser.SetCurrentServerPing(m_Browser.Get(8)->m_aAddresses[0], 8);
		EXPECT_TRUE(CServerBrowserTestAccess::NeedsResort(m_Browser));
		Retry();

		std::vector<int> vOrder;
		for(int Index = 0; Index < m_Browser.NumSortedServers(); ++Index)
			vOrder.push_back(m_Browser.SortedGet(Index)->m_ServerIndex);
		CServerBrowserTestAccess::Sort(m_Browser);
		ASSERT_EQ(vOrder.size(), 12U);
		ASSERT_EQ(m_Browser.NumSortedServers(), 12);
		for(int Index = 0; Index < 12; ++Index)
			EXPECT_EQ(m_Browser.SortedGet(Index)->m_ServerIndex, vOrder[Index]);
		for(int Index : {6, 7, 8})
			m_Browser.SetCurrentServerPing(m_Browser.Get(Index)->m_aAddresses[0], 42);
		Retry();
	};
	Check(IServerBrowser::SORT_NUMPLAYERS, 2);
	Check(IServerBrowser::SORT_PING, 2);
	Check(IServerBrowser::SORT_FAVORITES, 0);
	Check(IServerBrowser::SORT_FAVORITES, 1);
}

TEST_F(ServerBrowserSortRecovery, ClientCountSnapshotsOnlyReorderAffectedPrimaryAddresses)
{
	g_Config.m_BrSort = IServerBrowser::SORT_QM_CLIENTS;
	auto Multi = Server("Multi", 8304);
	Multi.m_NumAddresses = 2;
	Multi.m_aAddresses[1] = Multi.m_aAddresses[0];
	Multi.m_aAddresses[1].port = 8310;
	Multi.m_aAddresses[0].type |= NETTYPE_TW7;
	Publish({Server("A", 8301), Server("B", 8302), Server("C", 8303), Multi});
	ASSERT_EQ(m_Browser.NumSortedServers(), 4);
	ASSERT_TRUE(m_Browser.SetQmClientServerCounts({{"127.0.0.1:8310", 4}}));
	EXPECT_FALSE(CServerBrowserTestAccess::NeedsResort(m_Browser));
	ASSERT_TRUE(m_Browser.SetQmClientServerCounts({{"127.0.0.1:8304", 3}, {"127.0.0.1:8310", 4}}));
	Retry();
	EXPECT_EQ(m_Browser.SortedGet(0)->m_QmClientCount, 3);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Multi");
	ASSERT_TRUE(m_Browser.SetQmClientServerCounts({{"127.0.0.1:8304", 3}}));
	EXPECT_FALSE(CServerBrowserTestAccess::NeedsResort(m_Browser));
	ASSERT_TRUE(m_Browser.SetQmClientServerCounts({}));
	Retry();
	for(int Index = 0; Index < 4; ++Index)
		EXPECT_EQ(m_Browser.SortedGet(Index)->m_ServerIndex, Index);
}

TEST_F(ServerBrowserSortRecovery, CountryAndTypeExclusionsInvalidateSortingWithoutChangingTheSortColumn)
{
	ASSERT_NO_FATAL_FAILURE(LoadCommunities());
	Publish({Server("Alpha", 8301, 3), Server("Beta", 8302, 2), Server("Gamma", 8303)});
	m_Browser.CommunityCache().Update(true);
	ASSERT_EQ(m_Browser.NumSortedPlayers(), 6);
	m_Browser.CountriesFilter().Add("AA");
	m_Browser.RequestResort();
	m_Browser.Update();
	EXPECT_EQ(m_Browser.NumSortedPlayers(), 3);
	m_Browser.TypesFilter().Add("RaceB");
	m_Browser.RequestResort();
	m_Browser.Update();
	ASSERT_EQ(m_Browser.NumSortedServers(), 1);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Gamma");
	m_Browser.CountriesFilter().Clear();
	m_Browser.SetSort(IServerBrowser::SORT_PING, 1);
	m_Browser.Update();
	ASSERT_EQ(m_Browser.NumSortedServers(), 2);
	EXPECT_EQ(m_Browser.NumSortedPlayers(), 4);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Alpha");
}

TEST_F(ServerBrowserSortRecovery, LargeFriendListPreservesPlayerPriorityAndTracksClanModeAndRemoval)
{
	for(int Index = 0; Index < 40; ++Index)
	{
		char aName[MAX_NAME_LENGTH];
		str_format(aName, sizeof(aName), "Other%d", Index);
		m_Friends.AddFriend(aName, "Other");
	}
	m_Friends.AddFriend("", "Club");
	m_Friends.AddFriend("Player0", "Club");
	m_Friends.AddFriend("Player2", "Old");
	auto Alpha = Server("Alpha", 8301, 3);
	str_copy(Alpha.m_vClients[0].m_aClan, "Club");
	str_copy(Alpha.m_vClients[1].m_aClan, "Club");
	str_copy(Alpha.m_vClients[2].m_aClan, "New");
	g_Config.m_BrFilterFriends = 1;
	Publish({Alpha});
	ASSERT_EQ(m_Browser.NumSortedServers(), 1);
	const auto *pInfo = m_Browser.Get(0);
	ASSERT_EQ(pInfo->m_vClients.size(), 3U);
	EXPECT_EQ(pInfo->m_FriendNum, 2);
	EXPECT_EQ(pInfo->m_vClients[0].m_FriendState, IFriends::FRIEND_PLAYER);
	EXPECT_EQ(pInfo->m_vClients[1].m_FriendState, IFriends::FRIEND_CLAN);
	EXPECT_EQ(pInfo->m_vClients[2].m_FriendState, IFriends::FRIEND_NO);

	g_Config.m_ClFriendsIgnoreClan = 1;
	m_Browser.RequestResort();
	m_Browser.Update();
	EXPECT_EQ(pInfo->m_FriendNum, 3);
	EXPECT_EQ(pInfo->m_vClients[2].m_FriendState, IFriends::FRIEND_PLAYER);
	m_Friends.RemoveFriend("Player0", "Club");
	m_Friends.RemoveFriend("Player2", "Old");
	m_Browser.RequestResort();
	m_Browser.Update();
	EXPECT_EQ(pInfo->m_FriendState, IFriends::FRIEND_CLAN);
	EXPECT_EQ(pInfo->m_FriendNum, 2);
	m_Friends.RemoveFriend("", "Club");
	m_Browser.RequestResort();
	m_Browser.Update();
	EXPECT_EQ(pInfo->m_FriendNum, 0);
	EXPECT_EQ(m_Browser.NumSortedServers(), 0);
}

TEST_F(ServerBrowserSortRecovery, PreviouslyHiddenRowsUseLatestSearchExclusionAndConnectingMode)
{
	auto Alpha = Server("Alpha", 8301);
	auto Beta = Server("Beta", 8302);
	Alpha.m_vClients[0].m_Country = 1;
	Beta.m_vClients[0].m_Country = 2;
	str_copy(Beta.m_vClients[0].m_aName, "(connecting)");
	str_copy(g_Config.m_BrFilterString, "map");
	str_copy(g_Config.m_BrExcludeString, "Beta");
	Publish({Alpha, Beta});
	ASSERT_EQ(m_Browser.NumSortedServers(), 1);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Alpha");

	g_Config.m_BrFilterCountry = 1;
	g_Config.m_BrFilterCountryIndex = 1;
	str_copy(g_Config.m_BrFilterString, "(connecting)");
	str_copy(g_Config.m_BrExcludeString, "Alpha");
	m_Browser.RequestResort();
	m_Browser.Update();
	EXPECT_EQ(m_Browser.NumSortedServers(), 0);
	g_Config.m_BrFilterCountryIndex = 2;
	m_Browser.RequestResort();
	m_Browser.Update();
	ASSERT_EQ(m_Browser.NumSortedServers(), 1);
	EXPECT_STREQ(m_Browser.SortedGet(0)->m_aName, "Beta");
	EXPECT_EQ(m_Browser.SortedGet(0)->m_QuickSearchHit, IServerBrowser::QUICK_PLAYER);

	g_Config.m_BrFilterConnectingPlayers = 1;
	m_Browser.Update();
	EXPECT_EQ(m_Browser.NumSortedServers(), 0);
	g_Config.m_BrFilterConnectingPlayers = 0;
	m_Browser.Update();
	ASSERT_EQ(m_Browser.NumSortedServers(), 1);
	EXPECT_EQ(m_Browser.NumSortedPlayers(), 1);
}
