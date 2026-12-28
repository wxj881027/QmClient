#include <game/client/components/qmclient/browser_selection.h>

#include <gtest/gtest.h>

#include <limits>
#include <vector>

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
