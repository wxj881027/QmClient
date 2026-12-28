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
