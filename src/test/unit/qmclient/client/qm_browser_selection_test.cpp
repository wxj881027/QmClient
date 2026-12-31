#include <game/client/components/qmclient/browser_row_cache.h>
#include <game/client/components/qmclient/browser_selection.h>

#include <gtest/gtest.h>

#include <limits>
#include <vector>

TEST(BrowserRow, RowReusedAfterSearchLanguageCatalogAndInPlaceChanges)
{
	CQmBrowserRowCache Row;
	CServerBrowserFilter Search;
	CServerInfo Server{};
	str_copy(Server.m_aName, "Room");
	str_copy(Server.m_aMap, "梦 Tower");
	int Builds = 0;
	const auto Refresh = [&](bool Shorten, uint64_t Catalog, uint64_t Language) {
		Row.Update(Server, Shorten, Catalog, Language, Search, [&](auto &Labels) {
			++Builds;
			if(Shorten)
				str_copy(Labels.m_aShortName, "Tower");
		});
	};
	Refresh(false, 1, 1);
	EXPECT_STREQ(Row.Name(), "Room");
	Search.Set("tower");
	Refresh(false, 1, 1);
	EXPECT_TRUE(Row.PrintHighlight(true, [&](const char *pHit, int Bytes) {
		EXPECT_EQ(pHit - Row.Map(), 4);
		EXPECT_EQ(Bytes, 5);
	}));
	Search.Set("\"Tower\"");
	Refresh(false, 1, 1);
	EXPECT_FALSE(Row.PrintHighlight(true, [](const char *, int) {}));
	EXPECT_EQ(Builds, 1);
	Refresh(true, 1, 1);
	EXPECT_TRUE(Row.PrintHighlight(false, [&](const char *pHit, int Bytes) {
		EXPECT_EQ(pHit, Row.Name());
		EXPECT_EQ(Bytes, 5);
	}));
	Refresh(true, 2, 1);
	Refresh(true, 2, 2);
	Server.m_Latency = 120;
	Refresh(true, 2, 2);
	EXPECT_EQ(Builds, 4);
	int Lookups = 0;
	const auto Favorite = [&](const char *pMap) {
		++Lookups;
		return str_comp(pMap, "梦 Tower") == 0;
	};
	EXPECT_TRUE(Row.IsFavorite(1, Favorite));
	EXPECT_TRUE(Row.IsFavorite(1, Favorite));
	EXPECT_TRUE(Row.IsFavorite(2, Favorite));
	EXPECT_EQ(Lookups, 2);
	str_copy(Server.m_aMap, "Other");
	Refresh(true, 2, 2);
	EXPECT_FALSE(Row.IsFavorite(2, Favorite));
	EXPECT_EQ(Lookups, 3);
	str_copy(Server.m_aCommunityId, "axiom");
	Refresh(true, 2, 2);
	str_copy(Server.m_aGameType, "DDNet");
	Refresh(true, 2, 2);
	str_copy(Server.m_aCommunityType, "Gores");
	Refresh(true, 2, 2);
	str_copy(Server.m_aName, "New room");
	Refresh(false, 2, 2);
	EXPECT_STREQ(Row.Name(), "New room");
	EXPECT_EQ(Builds, 9);
	EXPECT_STREQ(Row.Players(1, 2), "1/2");
	EXPECT_STREQ(Row.Players(1, 3), "1/3");
	EXPECT_STREQ(Row.Friends(1), "1");
	EXPECT_STREQ(Row.Friends(2), "2");
	EXPECT_STREQ(Row.QmClients(0), "0");
}

TEST(BrowserRow, VisibleProbesWaitForTheSameIpDeadlineAndWakeOnStateChange)
{
	struct SBrowser
	{
		int m_Requests = 0;
		int m_Regions = 0;
		int64_t RequestServerPing(const NETADDR &)
		{
			++m_Requests;
			return m_Requests == 1 ? 30 : 0;
		}
		bool IsChineseServer(const CServerInfo &Info)
		{
			++m_Regions;
			return Info.m_Location == CServerInfo::LOC_CHINA;
		}
	} Browser;
	CQmBrowserRowCache Row;
	CServerInfo Server{};
	Server.m_Location = CServerInfo::LOC_CHINA;
	Server.m_BrowserRevision = 10;
	EXPECT_FALSE(Row.Visit(Server, Browser, 1, 10, false));
	EXPECT_EQ(Browser.m_Regions, 0);
	EXPECT_TRUE(Row.Visit(Server, Browser, 1, 11, true));
	EXPECT_TRUE(Row.Visit(Server, Browser, 1, 29, true));
	EXPECT_EQ(Browser.m_Requests, 1);
	EXPECT_EQ(Browser.m_Regions, 1);
	EXPECT_TRUE(Row.Visit(Server, Browser, 1, 30, true));
	EXPECT_FALSE(Row.Visit(Server, Browser, 1, 200, false));
	EXPECT_EQ(Browser.m_Requests, 2);
	EXPECT_TRUE(Row.Visit(Server, Browser, 2, 201, true));
	EXPECT_EQ(Browser.m_Requests, 3);
	EXPECT_EQ(Browser.m_Regions, 1);

	Server.m_BrowserRevision = 11;
	Server.m_Location = CServerInfo::LOC_UNKNOWN;
	EXPECT_FALSE(Row.Visit(Server, Browser, 2, 202, true));
	EXPECT_EQ(Browser.m_Requests, 4);
	EXPECT_EQ(Browser.m_Regions, 2);
}

TEST(BrowserRow, RepublishedIdenticalLabelsSurviveIndexReuseButMapChangesDoNot)
{
	CQmBrowserRowCache Row;
	CServerBrowserFilter Search;
	CServerInfo Info{};
	Info.m_BrowserRevision = 1;
	str_copy(Info.m_aMap, "One");
	int Builds = 0;
	const auto Prepare = [&] {
		Row.Update(Info, false, 1, 1, Search, [&](auto &) { ++Builds; });
	};
	Prepare();
	Info.m_Latency = 70;
	Prepare();
	++Info.m_BrowserRevision;
	Prepare();
	EXPECT_EQ(Builds, 1);
	str_copy(Info.m_aMap, "Two");
	++Info.m_BrowserRevision;
	Prepare();
	EXPECT_EQ(Builds, 2);
	EXPECT_STREQ(Row.Map(), "Two");
}

TEST(BrowserRow, ScoreboardSwitchesScoreModeSpectatorsAndSearchWithoutBorrowingPlayers)
{
	CQmBrowserPlayerRow Row;
	CServerBrowserFilter Search;
	Search.Set("xyz");
	CServerInfo::CClient Client{};
	str_copy(Client.m_aName, "xyz");
	str_copy(Client.m_aClan, "abc");
	Client.m_Player = true;
	Client.m_Score = -1;
	Row.Update(Client, CServerInfo::CLIENT_SCORE_KIND_POINTS, Search);
	EXPECT_STREQ(Row.Score(), "-1");
	str_copy(Client.m_aName, "abc");
	str_copy(Client.m_aClan, "XYZ");
	EXPECT_STREQ(Row.Name(), "xyz");
	EXPECT_TRUE(Row.PrintName([](const char *, int) {}));
	Row.Update(Client, CServerInfo::CLIENT_SCORE_KIND_TIME, Search);
	EXPECT_STREQ(Row.Score(), "");
	EXPECT_FALSE(Row.PrintName([](const char *, int) {}));
	EXPECT_TRUE(Row.PrintClan([&](const char *pHit, int Bytes) {
		EXPECT_EQ(pHit, Row.Clan());
		EXPECT_EQ(Bytes, 3);
	}));
	Search.Set("");
	Client.m_Player = false;
	Row.Update(Client, CServerInfo::CLIENT_SCORE_KIND_TIME, Search);
	EXPECT_STREQ(Row.Score(), "SPEC");
	EXPECT_FALSE(Row.PrintClan([](const char *, int) {}));
}

TEST(BrowserSelection, OnlyActiveMapFiltersReadTheSortedRows)
{
	CQmBrowserServerRows Rows;
	CQmBrowserServerRows::SFilter Filter{1, 2, 3, 10000, 0, 0, false, false, false};
	int Reads = 0;
	const auto Classify = [&](int Index) {
		++Reads;
		return CQmBrowserServerRows::SMatch{Index == 2 || Index == 4, false, false};
	};
	EXPECT_TRUE(Rows.Update(Filter, Classify));
	EXPECT_EQ(Rows.size(), 10000U);
	EXPECT_EQ(QmBrowserSelectedSortedIndex(Rows, 9999), 9999);
	++Filter.m_CatalogRevision;
	++Filter.m_FavoriteRevision;
	EXPECT_FALSE(Rows.Update(Filter, Classify));
	EXPECT_EQ(Reads, 0);

	Filter.m_Count = 6;
	Filter.m_FavoriteOnly = true;
	EXPECT_TRUE(Rows.Update(Filter, Classify));
	EXPECT_EQ(Reads, 6);
	ASSERT_EQ(Rows.size(), 2U);
	EXPECT_EQ(QmBrowserSelectedSortedIndex(Rows, 0), 2);
	EXPECT_EQ(QmBrowserSelectedSortedIndex(Rows, 1), 4);
	++Filter.m_CatalogRevision;
	EXPECT_FALSE(Rows.Update(Filter, Classify));
	++Filter.m_FavoriteRevision;
	EXPECT_TRUE(Rows.Update(Filter, Classify));
	EXPECT_EQ(Reads, 12);
	Filter.m_FavoriteOnly = false;
	EXPECT_TRUE(Rows.Update(Filter, Classify));
	EXPECT_EQ(QmBrowserSelectedSortedIndex(Rows, 1), 1);
	EXPECT_EQ(Reads, 12);
}

TEST(BrowserSelection, DifficultyRetryPreservesHiddenMapsAndFirstOfficialServerInOrder)
{
	CQmBrowserServerRows Rows;
	CQmBrowserServerRows::SFilter Filter{1, 1, 0, 5, 4, 0, false, false, false};
	int Reads = 0;
	const auto Classify = [&](int Index) {
		++Reads;
		return CQmBrowserServerRows::SMatch{Index == 3, Index == 1 || Index == 2, Index == 0 || Index == 4};
	};
	std::vector<int> vRequests;
	const auto Request = [&](int Index, bool Ratings, bool Unknown) {
		if(Ratings)
			vRequests.push_back(-Index);
		if(Unknown)
			vRequests.push_back(Index);
	};
	ASSERT_TRUE(Rows.Update(Filter, Classify));
	ASSERT_EQ(Rows.size(), 1U);
	EXPECT_EQ(Rows[0], 3);
	Rows.RequestDue(50, 10, 1, Request);
	EXPECT_EQ(vRequests, (std::vector<int>{0, -1, 4}));
	vRequests.clear();
	EXPECT_FALSE(Rows.Update(Filter, Classify));
	Rows.RequestDue(59, 10, 1, Request);
	EXPECT_TRUE(vRequests.empty());
	Rows.RequestDue(60, 10, 1, Request);
	EXPECT_EQ(vRequests, (std::vector<int>{0, -1, 4}));
	vRequests.clear();
	Rows.RequestDue(61, 10, 2, Request);
	EXPECT_EQ(vRequests, (std::vector<int>{0, -1, 4}));
	EXPECT_EQ(Reads, 5);
	++Filter.m_CatalogRevision;
	EXPECT_TRUE(Rows.Update(Filter, Classify));
	++Filter.m_SortedRevision;
	EXPECT_TRUE(Rows.Update(Filter, Classify));
	Filter.m_StarMask = 0;
	Filter.m_SortDifficulty = true;
	EXPECT_TRUE(Rows.Update(Filter, Classify));
	EXPECT_EQ(Rows.size(), 5U);
	vRequests.clear();
	Rows.RequestDue(61, 10, 2, Request);
	EXPECT_EQ(vRequests, (std::vector<int>{0, -1, 4}));
}

TEST(BrowserSelection, CategoryScanPausesAndCompletesAcrossSameSizeUpdates)
{
	CQmBrowserMapCategoryScan Scan;
	std::vector<int> vSeen;
	const auto Visit = [&](int Index) { vSeen.push_back(Index); };
	Scan.Advance(66, 1, 1.0f, true, Visit);
	ASSERT_EQ(vSeen.size(), 64U);
	Scan.Advance(66, 2, 1.1f, false, Visit);
	EXPECT_EQ(vSeen.size(), 64U);
	Scan.Advance(66, 2, 1.2f, true, Visit);
	ASSERT_EQ(vSeen.size(), 66U);
	EXPECT_EQ(vSeen.back(), 65);
	vSeen.clear();
	Scan.Advance(66, 2, 2.0f, true, Visit);
	EXPECT_TRUE(vSeen.empty());
	Scan.Advance(66, 2, 4.0f, true, Visit);
	Scan.Advance(66, 2, 4.1f, true, Visit);
	ASSERT_EQ(vSeen.size(), 66U);
	EXPECT_EQ(vSeen.front(), 0);
	EXPECT_EQ(vSeen.back(), 65);
	vSeen.clear();
	Scan.Advance(66, 2, 100.0f, true, Visit);
	EXPECT_TRUE(vSeen.empty());
	Scan.Advance(2, 3, 100.0f, true, Visit);
	EXPECT_EQ(vSeen, (std::vector<int>{0, 1}));
}

TEST(BrowserSelection, FavoriteRowsKeepTheirIdentityThroughSortedInsertionAndSameSizeReplacement)
{
	std::set<std::string> Maps{"Beta", "Delta"};
	CQmBrowserFavoriteRows<int> Rows;
	ASSERT_TRUE(Rows.Update(Maps, 1));
	EXPECT_FALSE(Rows.Update(Maps, 1));
	Rows[0].second = 42;
	const int *pBeta = &Rows[0].second;
	Maps.erase("Delta");
	Maps.insert("Alpha");
	ASSERT_TRUE(Rows.Update(Maps, 3));
	EXPECT_EQ(Rows[0].first, "Alpha");
	EXPECT_EQ(Rows[0].second, 0);
	EXPECT_EQ(Rows[1].first, "Beta");
	EXPECT_EQ(&Rows[1].second, pBeta);
	EXPECT_EQ(Rows[1].second, 42);
	EXPECT_FALSE(Rows.Update(Maps, 5));
	Maps.clear();
	EXPECT_TRUE(Rows.Update(Maps, 6));
	const std::set<std::string> Other{"Gamma"};
	ASSERT_TRUE(Rows.Update(Other, 6));
	EXPECT_EQ(Rows[0].first, "Gamma");
}

TEST(BrowserSelection, VisibleRowsPreserveGridBoundariesPartialEndAndExplicitReveal)
{
	const auto Grid = QmBrowserVisibleItems(28, 3, 50.0f, 200.0f, 110.0f);
	EXPECT_EQ(Grid.m_Begin, 9);
	EXPECT_EQ(Grid.m_End, 24);
	const auto Bottom = QmBrowserVisibleItems(28, 3, 50.0f, 397.0f, 100.0f);
	EXPECT_EQ(Bottom.m_Begin, 18);
	EXPECT_EQ(Bottom.m_End, 28);
	const auto Reveal = QmBrowserVisibleItems(1000, 1, 34.0f, 10000.0f, 100.0f, true);
	EXPECT_EQ(Reveal.m_Begin, 0);
	EXPECT_EQ(Reveal.m_End, 1000);
	const auto Shrunk = QmBrowserVisibleItems(2, 1, 34.0f, 10000.0f, 100.0f);
	EXPECT_EQ(Shrunk.m_Begin, 2);
	EXPECT_EQ(Shrunk.m_End, 2);
	const auto Empty = QmBrowserVisibleItems(0, 1, 34.0f, 0.0f, 100.0f);
	EXPECT_EQ(Empty.m_Begin, 0);
	EXPECT_EQ(Empty.m_End, 0);
}

TEST(BrowserSelection, StableAddressReusesFirstHitAndMissUntilRefiltered)
{
	char aAddress[32] = "example:8303";
	CQmBrowserSelection<sizeof(aAddress)> Selection;
	std::vector<int> vVisible = {2, 5, 9};
	int Reads = 0;
	const auto AddressOf = [&](int Id) -> const char * {
		++Reads;
		if(Id == 2)
			return nullptr;
		return Id == 7 ? "new:8303" : "example:8303";
	};
	EXPECT_EQ(Selection.Find(aAddress, vVisible, AddressOf), 1);
	EXPECT_EQ(Selection.Find(aAddress, vVisible, AddressOf), 1);
	EXPECT_EQ(Reads, 2);

	str_copy(aAddress, "new:8303");
	EXPECT_EQ(Selection.Find(aAddress, vVisible, AddressOf), -1);
	EXPECT_EQ(Selection.Find(aAddress, vVisible, AddressOf), -1);
	EXPECT_EQ(Reads, 5);
	vVisible = {7, 9, 2};
	Selection.Invalidate();
	EXPECT_EQ(Selection.Find(aAddress, vVisible, AddressOf), 0);
	vVisible = {9, 2, 7};
	Selection.Invalidate();
	EXPECT_EQ(Selection.Find(aAddress, vVisible, AddressOf), 2);
	vVisible.clear();
	Selection.Invalidate();
	EXPECT_EQ(Selection.Find(aAddress, vVisible, AddressOf), -1);
}

TEST(BrowserSelection, LaterDuplicateRowsStaySelectedAndRefreshWithTheFilter)
{
	char aAddress[32] = "example:8303";
	CQmBrowserSelection<sizeof(aAddress)> Selection;
	std::vector<int> vVisible{0, 1, 2, 3};
	const auto AddressOf = [](int Id) { return Id % 2 == 1 ? "example:8303" : "other:8303"; };
	ASSERT_EQ(Selection.Find(aAddress, vVisible, AddressOf), 1);
	EXPECT_FALSE(Selection.IsSelected(0, AddressOf(0)));
	EXPECT_TRUE(Selection.IsSelected(1, AddressOf(1)));
	EXPECT_TRUE(Selection.IsSelected(3, AddressOf(3)));
	EXPECT_FALSE(Selection.IsSelected(2, AddressOf(2)));

	vVisible = {0, 3, 1, 2};
	Selection.Invalidate();
	ASSERT_EQ(Selection.Find(aAddress, vVisible, AddressOf), 1);
	EXPECT_TRUE(Selection.IsSelected(2, AddressOf(1)));
	EXPECT_FALSE(Selection.IsSelected(3, AddressOf(2)));
	str_copy(aAddress, "other:8303");
	ASSERT_EQ(Selection.Find(aAddress, vVisible, AddressOf), 0);
	EXPECT_TRUE(Selection.IsSelected(3, AddressOf(2)));
	str_copy(aAddress, "missing:8303");
	ASSERT_EQ(Selection.Find(aAddress, vVisible, AddressOf), -1);
	EXPECT_FALSE(Selection.IsSelected(0, AddressOf(0)));
}

TEST(BrowserSelection, ExactAddressChangesAreDetectedEvenWhenTheBufferIsReused)
{
	char aAddress[] = "EXAMPLE";
	CQmBrowserSelection<sizeof(aAddress)> Selection;
	const std::vector<int> vVisible = {4, 8};
	const auto AddressOf = [](int Id) { return Id == 4 ? "example" : "EXAMPLE"; };
	EXPECT_EQ(Selection.Find(aAddress, vVisible, AddressOf), 1);
	str_copy(aAddress, "example");
	EXPECT_EQ(Selection.Find(aAddress, vVisible, AddressOf), 0);
	str_copy(aAddress, "");
	EXPECT_EQ(Selection.Find(aAddress, vVisible, AddressOf), -1);
}

TEST(BrowserSelection, FilteredRowsResolveToTheActualSortedServer)
{
	const std::vector<int> vVisible = {2, 5, 9};
	EXPECT_EQ(QmBrowserSelectedSortedIndex(vVisible, 0), 2);
	EXPECT_EQ(QmBrowserSelectedSortedIndex(vVisible, 1), 5);
	EXPECT_EQ(QmBrowserSelectedSortedIndex(vVisible, 2), 9);
}

TEST(BrowserSelection, UnfilteredRowsKeepTheirSelection)
{
	const std::vector<int> vVisible = {0, 1, 2};
	EXPECT_EQ(QmBrowserSelectedSortedIndex(vVisible, 0), 0);
	EXPECT_EQ(QmBrowserSelectedSortedIndex(vVisible, 2), 2);
}

TEST(BrowserSelection, MissingOrNegativeSelectionDoesNotResolveToAServer)
{
	const std::vector<int> vVisible = {3, 7};
	EXPECT_EQ(QmBrowserSelectedSortedIndex(vVisible, -1), -1);
	EXPECT_EQ(QmBrowserSelectedSortedIndex(vVisible, std::numeric_limits<int>::min()), -1);
	EXPECT_EQ(QmBrowserSelectedSortedIndex({}, 0), -1);
}

TEST(BrowserSelection, ASelectionOutsideTheCurrentVisibleRowsIsRejected)
{
	const std::vector<int> vVisible = {3, 7};
	EXPECT_EQ(QmBrowserSelectedSortedIndex(vVisible, 2), -1);
	EXPECT_EQ(QmBrowserSelectedSortedIndex(vVisible, std::numeric_limits<int>::max()), -1);
}

TEST(BrowserSelection, RefilteringUsesTheNewMappingAndRejectsRemovedRows)
{
	std::vector<int> vVisible = {1, 6};
	EXPECT_EQ(QmBrowserSelectedSortedIndex(vVisible, 1), 6);
	vVisible = {6};
	EXPECT_EQ(QmBrowserSelectedSortedIndex(vVisible, 0), 6);
	EXPECT_EQ(QmBrowserSelectedSortedIndex(vVisible, 1), -1);
	vVisible.clear();
	EXPECT_EQ(QmBrowserSelectedSortedIndex(vVisible, 0), -1);
}

namespace
{
	struct SBrowserOrder
	{
		std::vector<CServerInfo> m_vServers;
		std::vector<int> m_vOrder;

		int NumServers() const { return static_cast<int>(m_vServers.size()); }
		uint64_t m_CountsRevision = 0;
		mutable int m_Reads = 0;
		uint64_t QmClientCountsRevision() const { return m_CountsRevision; }
		const CServerInfo *SortedGet(int Index) const
		{
			++m_Reads;
			return &m_vServers.at(m_vOrder.at(Index));
		}
	};
}

TEST(BrowserSelection, VisibleQmClientsFollowTheFilteredRowsAndIndependentCountUpdates)
{
	SBrowserOrder Browser;
	Browser.m_vServers.resize(3);
	Browser.m_vOrder = {2, 0, 1};
	for(int Index : Browser.m_vOrder)
	{
		Browser.m_vServers[Index].m_ServerIndex = Index;
		Browser.m_vServers[Index].m_QmClientCount = Index + 1;
	}
	CQmBrowserServerRows Rows;
	CQmBrowserServerRows::SFilter Filter{1, 0, 0, 3, 0, 0, false, false, false};
	const auto Classify = [](const CServerInfo &Server) {
		return CQmBrowserServerRows::SMatch{Server.m_ServerIndex != 0, false, false};
	};
	ASSERT_TRUE(Rows.UpdateServers(Filter, Browser, Classify));
	EXPECT_EQ(Browser.m_Reads, 0);
	EXPECT_EQ(Rows.VisibleQmClients(Browser), 6);
	EXPECT_EQ(Rows.VisibleQmClients(Browser), 6);
	EXPECT_EQ(Browser.m_Reads, 3);

	Filter.m_FavoriteOnly = true;
	ASSERT_TRUE(Rows.UpdateServers(Filter, Browser, Classify));
	EXPECT_EQ(Rows.VisibleQmClients(Browser), 5);
	EXPECT_EQ(Browser.m_Reads, 6);
	Browser.m_vServers[0].m_QmClientCount = 17;
	Browser.m_vServers[1].m_QmClientCount = 9;
	++Browser.m_CountsRevision;
	EXPECT_FALSE(Rows.UpdateServers(Filter, Browser, Classify));
	EXPECT_EQ(Rows.VisibleQmClients(Browser), 12);
	EXPECT_EQ(Rows.VisibleQmClients(Browser), 12);
	EXPECT_EQ(Browser.m_Reads, 8);

	Browser.m_vOrder = {1, 2, 0};
	++Filter.m_SortedRevision;
	Filter.m_BoolExcludes = 1;
	ASSERT_TRUE(Rows.UpdateServers(Filter, Browser, Classify, [](const CServerInfo &Server) { return Server.m_ServerIndex != 1; }));
	EXPECT_EQ(Rows.VisibleQmClients(Browser), 3);
	EXPECT_EQ(Browser.m_Reads, 11);
	Filter.m_Count = 0;
	++Filter.m_SortedRevision;
	ASSERT_TRUE(Rows.UpdateServers(Filter, Browser, Classify));
	EXPECT_EQ(Rows.VisibleQmClients(Browser), 0);
}

TEST(BrowserSelection, ExclusionsRecheckCurrentPlayersWithoutReclassifyingMaps)
{
	SBrowserOrder Browser;
	Browser.m_vServers.resize(3);
	Browser.m_vOrder = {0, 1, 2};
	for(int Index : Browser.m_vOrder)
	{
		auto &Server = Browser.m_vServers[Index];
		Server.m_ServerIndex = Index;
		Server.m_BrowserRevision = Index + 1;
		Server.m_NumFilteredPlayers = Index + 1;
	}
	CQmBrowserServerRows Rows;
	CQmBrowserServerRows::SFilter Filter{1, 1, 0, 3, 0, 0, false, false, false};
	Filter.m_StarExcludeMask = 1 << 2;
	int Reads = 0;
	const auto Classify = [&](const CServerInfo &Server) {
		++Reads;
		return CQmBrowserServerRows::SMatch{Server.m_ServerIndex != 1, false, false};
	};
	ASSERT_TRUE(Rows.UpdateServers(Filter, Browser, Classify));
	ASSERT_EQ(Rows.size(), 2U);
	EXPECT_EQ(Rows.VisiblePlayers(6), 4);

	Filter.m_BoolExcludes = 1;
	const auto Visible = [](const CServerInfo &Server) { return Server.m_NumFilteredPlayers < 3; };
	ASSERT_TRUE(Rows.UpdateServers(Filter, Browser, Classify, Visible));
	ASSERT_EQ(Rows.size(), 1U);
	EXPECT_EQ(Rows[0], 0);
	EXPECT_EQ(Rows.VisiblePlayers(6), 1);
	EXPECT_FALSE(Rows.UpdateServers(Filter, Browser, Classify, Visible));
	Browser.m_vServers[2].m_NumFilteredPlayers = 2;
	++Filter.m_SortedRevision;
	ASSERT_TRUE(Rows.UpdateServers(Filter, Browser, Classify, Visible));
	ASSERT_EQ(Rows.size(), 2U);
	EXPECT_EQ(Rows[1], 2);
	EXPECT_EQ(Rows.VisiblePlayers(5), 3);
	EXPECT_EQ(Reads, 3);

	Filter.m_StarExcludeMask = 0;
	Filter.m_BoolExcludes = 0;
	ASSERT_TRUE(Rows.UpdateServers(Filter, Browser, Classify));
	EXPECT_EQ(Rows.size(), 3U);
	EXPECT_EQ(Rows.VisiblePlayers(5), 5);
	EXPECT_EQ(Reads, 3);
}

TEST(BrowserSelection, EmptyDifficultySearchRetriesOnlyOnRevisionOrDeadline)
{
	CQmBrowserServerRows Rows;
	CQmBrowserServerRows::SFilter Filter{1, 1, 0, 0, 0, 0, false, false, false};
	const auto Classify = [](int) { return CQmBrowserServerRows::SMatch{true, true, false}; };
	ASSERT_TRUE(Rows.Update(Filter, Classify));
	EXPECT_FALSE(Rows.ColdScanDue(10, 100, 3));
	Filter.m_SearchDifficulty = true;
	ASSERT_TRUE(Rows.Update(Filter, Classify));
	EXPECT_TRUE(Rows.ColdScanDue(10, 100, 3));
	EXPECT_FALSE(Rows.Update(Filter, Classify));
	EXPECT_FALSE(Rows.ColdScanDue(109, 100, 3));
	EXPECT_TRUE(Rows.ColdScanDue(110, 100, 3));
	EXPECT_TRUE(Rows.ColdScanDue(111, 100, 4));
	EXPECT_FALSE(Rows.ColdScanDue(112, 100, 4));
	Filter.m_Count = 1;
	ASSERT_TRUE(Rows.Update(Filter, Classify));
	EXPECT_FALSE(Rows.ColdScanDue(400, 100, 4));
}

TEST(BrowserSelection, ReorderingReusesMapResultsButMovesHiddenRequestsAndSelection)
{
	SBrowserOrder Browser;
	Browser.m_vServers.resize(4);
	Browser.m_vOrder = {0, 1, 2, 3};
	for(int Index : Browser.m_vOrder)
	{
		auto &Server = Browser.m_vServers[Index];
		Server.m_ServerIndex = Index;
		Server.m_BrowserRevision = Index + 1;
		str_copy(Server.m_aMap, Index % 2 ? "Unknown" : "Known");
		str_copy(Server.m_aCommunityId, Index < 2 ? "ddnet" : "other");
	}
	CQmBrowserServerRows Rows;
	CQmBrowserServerRows::SFilter Filter{1, 1, 0, 4, 4, 0, false, false, false};
	int Reads = 0;
	const auto Classify = [&](const CServerInfo &Server) {
		++Reads;
		const bool Known = str_comp(Server.m_aMap, "Known") == 0;
		return CQmBrowserServerRows::SMatch{Known, str_comp(Server.m_aCommunityId, "ddnet") == 0, !Known};
	};
	std::vector<int> vRatings, vUnknown;
	const auto Request = [&](int Index, bool Ratings, bool Unknown) {
		if(Ratings)
			vRatings.push_back(Index);
		if(Unknown)
			vUnknown.push_back(Index);
	};
	ASSERT_TRUE(Rows.UpdateServers(Filter, Browser, Classify));
	ASSERT_EQ(Rows.size(), 2U);
	EXPECT_EQ(QmBrowserSelectedSortedIndex(Rows, 0), 0);
	Rows.RequestDue(1, 10, 1, Request);
	EXPECT_EQ(vRatings, (std::vector<int>{0}));
	EXPECT_EQ(vUnknown, (std::vector<int>{1, 3}));
	vRatings.clear();
	vUnknown.clear();

	Browser.m_vOrder = {3, 2, 1, 0};
	Browser.m_vServers[0].m_Latency = 23;
	++Filter.m_SortedRevision;
	ASSERT_TRUE(Rows.UpdateServers(Filter, Browser, Classify));
	EXPECT_EQ(Reads, 4);
	ASSERT_EQ(Rows.size(), 2U);
	EXPECT_EQ(QmBrowserSelectedSortedIndex(Rows, 0), 1);
	EXPECT_EQ(QmBrowserSelectedSortedIndex(Rows, 1), 3);
	Rows.RequestDue(2, 10, 1, Request);
	EXPECT_EQ(vRatings, (std::vector<int>{2}));
	EXPECT_EQ(vUnknown, (std::vector<int>{0, 2}));

	Browser.m_vOrder = {3, 0};
	Filter.m_Count = 2;
	++Filter.m_SortedRevision;
	ASSERT_TRUE(Rows.UpdateServers(Filter, Browser, Classify));
	EXPECT_EQ(Reads, 4);
	str_copy(Browser.m_vServers[1].m_aMap, "Known");
	str_copy(Browser.m_vServers[2].m_aCommunityId, "ddnet");
	Browser.m_vServers[1].m_BrowserRevision = 5;
	Browser.m_vServers[2].m_BrowserRevision = 6;
	Browser.m_vOrder = {2, 3, 0, 1};
	Filter.m_Count = 4;
	++Filter.m_SortedRevision;
	ASSERT_TRUE(Rows.UpdateServers(Filter, Browser, Classify));
	EXPECT_EQ(Reads, 6);
	ASSERT_EQ(Rows.size(), 3U);
	EXPECT_EQ(Rows[2], 3);
	vRatings.clear();
	vUnknown.clear();
	Rows.RequestDue(3, 10, 1, Request);
	EXPECT_EQ(vRatings, (std::vector<int>{0}));
	EXPECT_EQ(vUnknown, (std::vector<int>{1}));
}

TEST(BrowserSelection, FiltersInvalidateExcludedServersAndFallbackForUnindexedRows)
{
	SBrowserOrder Browser;
	Browser.m_vServers.resize(2);
	Browser.m_vOrder = {0, 1};
	Browser.m_vServers[0].m_ServerIndex = 0;
	Browser.m_vServers[0].m_BrowserRevision = 1;
	Browser.m_vServers[1].m_ServerIndex = -1;
	CQmBrowserServerRows Rows;
	CQmBrowserServerRows::SFilter Filter{1, 1, 0, 2, 0, 0, true, true, false};
	int Reads = 0;
	bool Favorite = true;
	bool InCategory = true;
	const auto Classify = [&](const CServerInfo &Server) {
		++Reads;
		return CQmBrowserServerRows::SMatch{Favorite && InCategory && Server.m_NumFilteredPlayers == 0, false, false};
	};
	auto &First = Browser.m_vServers[0];
	First.m_NumFilteredPlayers = 2;
	ASSERT_TRUE(Rows.UpdateServers(Filter, Browser, Classify));
	ASSERT_EQ(Rows.size(), 1U);
	EXPECT_EQ(Rows[0], 1);
	++Filter.m_CatalogRevision;
	EXPECT_FALSE(Rows.UpdateServers(Filter, Browser, Classify));
	First.m_NumFilteredPlayers = 1;
	++Filter.m_SortedRevision;
	EXPECT_TRUE(Rows.UpdateServers(Filter, Browser, Classify));
	EXPECT_EQ(Reads, 3);
	First.m_NumFilteredPlayers = 0;
	++Filter.m_SortedRevision;
	EXPECT_TRUE(Rows.UpdateServers(Filter, Browser, Classify));
	EXPECT_EQ(Reads, 5);
	EXPECT_EQ(Rows.size(), 2U);

	Favorite = false;
	++Filter.m_FavoriteRevision;
	EXPECT_TRUE(Rows.UpdateServers(Filter, Browser, Classify));
	EXPECT_EQ(Rows.size(), 0U);
	Favorite = true;
	++Filter.m_FavoriteRevision;
	Filter.m_CategoryMask = 1;
	InCategory = false;
	EXPECT_TRUE(Rows.UpdateServers(Filter, Browser, Classify));
	EXPECT_EQ(Rows.size(), 0U);
	InCategory = true;
	++Filter.m_CatalogRevision;
	EXPECT_TRUE(Rows.UpdateServers(Filter, Browser, Classify));
	EXPECT_EQ(Rows.size(), 2U);
	EXPECT_EQ(Reads, 11);

	// 重新出现时即使原始服务器字段没动，也要看到隐藏期间发布的新目录。
	Browser.m_vOrder = {1};
	Filter.m_Count = 1;
	++Filter.m_SortedRevision;
	++Filter.m_CatalogRevision;
	InCategory = false;
	ASSERT_TRUE(Rows.UpdateServers(Filter, Browser, Classify));
	EXPECT_EQ(Rows.size(), 0U);
	Browser.m_vOrder = {0, 1};
	Filter.m_Count = 2;
	++Filter.m_SortedRevision;
	ASSERT_TRUE(Rows.UpdateServers(Filter, Browser, Classify));
	EXPECT_EQ(Rows.size(), 0U);
	EXPECT_EQ(Reads, 14);
}

TEST(BrowserSelection, UnversionedOrRepublishedRowsAreReclassifiedAfterSourceReplacement)
{
	SBrowserOrder Browser;
	Browser.m_vServers.resize(2);
	Browser.m_vOrder = {0, 1};
	Browser.m_vServers[0].m_ServerIndex = 0;
	Browser.m_vServers[1].m_ServerIndex = 1;
	Browser.m_vServers[1].m_BrowserRevision = 1;
	CQmBrowserServerRows Rows;
	CQmBrowserServerRows::SFilter Filter{1, 1, 0, 2, 4, 0, false, false, false};
	int Reads = 0;
	const auto Classify = [&](const CServerInfo &Server) {
		++Reads;
		return CQmBrowserServerRows::SMatch{!Server.m_aMap[0], false, false};
	};
	ASSERT_TRUE(Rows.UpdateServers(Filter, Browser, Classify));
	EXPECT_EQ(Rows.size(), 2U);
	str_copy(Browser.m_vServers[0].m_aMap, "New");
	++Filter.m_SortedRevision;
	ASSERT_TRUE(Rows.UpdateServers(Filter, Browser, Classify));
	EXPECT_EQ(Reads, 3);
	ASSERT_EQ(Rows.size(), 1U);
	EXPECT_EQ(Rows[0], 1);
	str_copy(Browser.m_vServers[1].m_aMap, "New");
	++Browser.m_vServers[1].m_BrowserRevision;
	++Filter.m_SortedRevision;
	ASSERT_TRUE(Rows.UpdateServers(Filter, Browser, Classify));
	EXPECT_EQ(Rows.size(), 0U);
}

TEST(BrowserRow, PreviewUsesClassicDefaultOnlyForSevenPartClientsWithoutAClassicName)
{
	CServerInfo::CClient Client{};
	EXPECT_EQ(CQmBrowserPlayerRow::Preview(Client).m_pSkin, nullptr);
	str_copy(Client.m_aaSkin7[protocol7::SKINPART_BODY], "standard");
	Client.m_CustomSkinColors = true;
	Client.m_CustomSkinColorBody = 123;
	Client.m_CustomSkinColorFeet = 456;
	const auto Fallback = CQmBrowserPlayerRow::Preview(Client);
	EXPECT_STREQ(Fallback.m_pSkin, "default");
	EXPECT_FALSE(Fallback.m_CustomColors);
	EXPECT_FALSE(Fallback.m_Interactive);
	EXPECT_EQ(Fallback.m_Body, 0);
	EXPECT_EQ(Fallback.m_Feet, 0);

	str_copy(Client.m_aSkin, "bluekitty");
	const auto Classic = CQmBrowserPlayerRow::Preview(Client);
	EXPECT_STREQ(Classic.m_pSkin, "bluekitty");
	EXPECT_TRUE(Classic.m_Interactive);
	EXPECT_TRUE(Classic.m_CustomColors);
	EXPECT_EQ(Classic.m_Body, 123);
	EXPECT_EQ(Classic.m_Feet, 456);
}
