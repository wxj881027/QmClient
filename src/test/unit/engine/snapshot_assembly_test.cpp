#include <engine/client/snapshot_assembly.h>

#include <gtest/gtest.h>

#include <array>

namespace
{
	using client_snapshot::CAssembly;
	using TPart = std::array<unsigned char, MAX_SNAPSHOT_PACKSIZE>;
}

TEST(SnapshotAssembly, InterleavedTicksCompleteInArrivalOrderWithoutWaitingForTheNewest)
{
	CAssembly Assembly;
	TPart A{}, B{};
	A.fill(1);
	B.fill(2);
	const unsigned char aLast[] = {7, 8, 9};
	ASSERT_FALSE(Assembly.Push({12, 9, 25, 2, 0, A}));
	ASSERT_FALSE(Assembly.Push({14, 9, 26, 2, 1, aLast}));
	auto First = Assembly.Push({12, 9, 25, 2, 1, aLast});
	ASSERT_TRUE(First);
	ASSERT_EQ(First->size(), A.size() + sizeof(aLast));
	EXPECT_EQ(First->front(), 1);
	EXPECT_EQ(First->back(), 9);
	Assembly.Publish(12);
	auto Second = Assembly.Push({14, 9, 26, 2, 0, B});
	ASSERT_TRUE(Second);
	EXPECT_EQ(Second->front(), 2);
	EXPECT_EQ(Second->back(), 9);
	Assembly.Publish(14);
	EXPECT_FALSE(Assembly.Push({12, 9, 25, 1, 0, A}));
	EXPECT_FALSE(Assembly.Push({14, 9, 26, 1, 0, B}));
}

TEST(SnapshotAssembly, ACompleteNewerSnapshotNeverWaitsForOldFragments)
{
	CAssembly Assembly;
	TPart Part{};
	const unsigned char aData[] = {19, 21};
	ASSERT_FALSE(Assembly.Push({10, -1, 9, 2, 0, Part}));
	auto Single = Assembly.Push({12, -1, 8, 1, 0, aData});
	ASSERT_TRUE(Single);
	EXPECT_EQ(Single->data(), aData);
	Assembly.Publish(12);
	EXPECT_FALSE(Assembly.Push({10, -1, 9, 2, 1, aData}));
	auto Empty = Assembly.Push({13, 12, 0, 1, 0, {}});
	ASSERT_TRUE(Empty);
	EXPECT_TRUE(Empty->empty());
	Assembly.Publish(13);
	Assembly.Publish(10);
	EXPECT_EQ(Assembly.PublishedTick(), 13);
}

TEST(SnapshotAssembly, FailedValidationDoesNotDiscardThePriorAssemblyOrPublishABadTick)
{
	CAssembly Assembly;
	TPart Part{};
	ASSERT_FALSE(Assembly.Push({21, 20, 1, 2, 0, Part}));
	ASSERT_FALSE(Assembly.Push({22, 20, 2, 2, 0, Part}));
	ASSERT_TRUE(Assembly.Push({22, 20, 2, 2, 1, Part}));
	EXPECT_EQ(Assembly.PublishedTick(), -1);
	ASSERT_TRUE(Assembly.Push({21, 20, 1, 2, 1, Part}));
	Assembly.Publish(21);
	ASSERT_FALSE(Assembly.Push({22, 20, 2, 2, 1, Part}));
	ASSERT_TRUE(Assembly.Push({22, 20, 2, 2, 0, Part}));
}

TEST(SnapshotAssembly, DuplicatesConflictingHeadersAndTruncatedNonfinalPartsCannotOverwriteTheFirstPart)
{
	CAssembly Assembly;
	TPart Original{}, Duplicate{};
	Original.fill(31);
	Duplicate.fill(42);
	const unsigned char aEnd[] = {4};
	EXPECT_FALSE(Assembly.Push({18, 14, 5, 2, 0, aEnd}));
	EXPECT_FALSE(Assembly.Push({18, 14, 5, 2, 0, Original}));
	EXPECT_FALSE(Assembly.Push({18, 14, 5, 2, 0, Duplicate}));
	EXPECT_FALSE(Assembly.Push({18, 14, 6, 2, 1, aEnd}));
	EXPECT_FALSE(Assembly.Push({18, 12, 5, 2, 1, aEnd}));
	EXPECT_FALSE(Assembly.Push({18, 14, 5, 3, 2, aEnd}));
	EXPECT_FALSE(Assembly.Push({18, 14, 5, 2, 1, {}}));
	const auto Result = Assembly.Push({18, 14, 5, 2, 1, aEnd});
	ASSERT_TRUE(Result);
	EXPECT_EQ(Result->front(), 31);
	EXPECT_EQ(Result->back(), 4);
}

TEST(SnapshotAssembly, FullWidthMaskAcceptsTheLastSlotAndRejectsOutOfRangeIndices)
{
	CAssembly Assembly;
	TPart Bytes{};
	const int Count = CSnapshot::MAX_PARTS;
	EXPECT_FALSE(Assembly.Push({2, 1, 1, Count, Count, Bytes}));
	EXPECT_FALSE(Assembly.Push({2, 1, 1, Count + 1, Count, Bytes}));
	EXPECT_FALSE(Assembly.Push({2, 1, 1, Count, -1, Bytes}));
	for(int Index = Count - 1; Index > 0; --Index)
	{
		Bytes.fill((unsigned char)Index);
		EXPECT_FALSE(Assembly.Push({2, 1, 1, Count, Index, Bytes}));
	}
	Bytes.fill(0);
	const auto Result = Assembly.Push({2, 1, 1, Count, 0, Bytes});
	ASSERT_TRUE(Result);
	ASSERT_EQ(Result->size(), Count * Bytes.size());
	for(int Index = 0; Index < Count; ++Index)
		EXPECT_EQ((*Result)[Index * Bytes.size()], Index);
}

TEST(SnapshotAssembly, BoundedWindowEvictsOldestAndMapChangeClearsAllSlots)
{
	CAssembly Assembly;
	TPart Bytes{};
	for(int Tick = 50; Tick <= 50 + CAssembly::WINDOW; ++Tick)
		ASSERT_FALSE(Assembly.Push({Tick, -1, 0, 2, 0, Bytes}));
	EXPECT_FALSE(Assembly.Push({50, -1, 0, 2, 1, Bytes}));
	for(int Tick = 51; Tick <= 50 + CAssembly::WINDOW; ++Tick)
		EXPECT_TRUE(Assembly.Push({Tick, -1, 0, 2, 1, Bytes}));
	Assembly.Publish(54);
	ASSERT_FALSE(Assembly.Push({55, -1, 0, 2, 0, Bytes}));
	Assembly.Reset();
	EXPECT_EQ(Assembly.PublishedTick(), -1);
	EXPECT_FALSE(Assembly.Push({55, -1, 0, 2, 1, Bytes}));
	EXPECT_TRUE(Assembly.Push({1, -1, 0, 1, 0, Bytes}));
}
