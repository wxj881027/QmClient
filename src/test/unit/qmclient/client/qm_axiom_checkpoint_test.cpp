#include <game/collision.h>

#include <gtest/gtest.h>

#include <limits>
#include <vector>

TEST(QmAxiomCheckpoint, FindsHighestMapExitBelowOutOfRangeCheckpoint)
{
	CTelePositionIndex Exits;
	Exits.Add(254, vec2(100, 200));
	Exits.Add(1, vec2(10, 20));
	Exits.Add(254, vec2(300, 400));
	const auto *pvOuts = Exits.AtOrBefore(std::numeric_limits<int>::max());
	ASSERT_NE(pvOuts, nullptr);
	EXPECT_EQ(*pvOuts, (std::vector<vec2>{vec2(100, 200), vec2(300, 400)}));
	EXPECT_EQ(pvOuts, &Exits.At(253));
	EXPECT_EQ(Exits.AtOrBefore(253), &Exits.At(0));
}

TEST(QmAxiomCheckpoint, NonpositiveCheckpointDoesNotReadAnyOuts)
{
	CTelePositionIndex Exits;
	Exits.Add(1, vec2(10, 20));
	for(int Checkpoint : {std::numeric_limits<int>::min(), -1, 0})
		EXPECT_EQ(Exits.AtOrBefore(Checkpoint), nullptr);
}

TEST(QmAxiomCheckpoint, SparseExitLookupKeepsWordBoundariesAndRemovesOldEntriesOnReset)
{
	CTelePositionIndex Exits;
	Exits.Add(255, vec2(255, 1));
	Exits.Add(65, vec2(65, 1));
	Exits.Add(64, vec2(64, 1));
	EXPECT_EQ(Exits.AtOrBefore(63), nullptr);
	EXPECT_EQ(Exits.AtOrBefore(64), &Exits.At(63));
	EXPECT_EQ(Exits.AtOrBefore(65), &Exits.At(64));
	EXPECT_EQ(Exits.AtOrBefore(254), &Exits.At(64));
	EXPECT_EQ(Exits.AtOrBefore(255), &Exits.At(254));
	Exits.Clear();
	EXPECT_TRUE(Exits.Empty());
	EXPECT_EQ(Exits.AtOrBefore(255), nullptr);
	EXPECT_TRUE(Exits.At(254).empty());
}

TEST(QmAxiomCheckpoint, AllNumbersFitAndMissingNumbersNeverCreateEntries)
{
	CTelePositionIndex Exits;
	for(int Index : {-1, 0, 254, 255, std::numeric_limits<int>::max()})
		EXPECT_TRUE(Exits.At(Index).empty());
	Exits.Add(0, vec2(1, 1));
	Exits.Add(256, vec2(2, 2));
	EXPECT_TRUE(Exits.Empty());
	for(int Number = 255; Number > 0; --Number)
		Exits.Add(Number, vec2(Number, 0));
	for(int Number = 1; Number <= 255; ++Number)
	{
		const auto &vPositions = Exits.At(Number - 1);
		ASSERT_EQ(vPositions.size(), 1u);
		EXPECT_EQ(vPositions.front(), vec2(Number, 0));
		EXPECT_EQ(Exits.AtOrBefore(Number), &vPositions);
	}
}
