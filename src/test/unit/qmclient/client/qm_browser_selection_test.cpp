#include <game/client/components/qmclient/browser_selection.h>

#include <gtest/gtest.h>

#include <limits>
#include <vector>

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
