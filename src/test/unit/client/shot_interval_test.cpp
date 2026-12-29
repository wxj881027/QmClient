#include <game/client/prediction/shot_interval.h>

#include <gtest/gtest.h>

namespace
{
	struct SValue
	{
		int m_Owner;
		int m_Position;
		bool operator==(const SValue &) const = default;
	};

	std::vector<int> Read(const CShotInterval<SValue> &Step, const std::vector<SValue> &vBefore, bool Ahead, int Owner)
	{
		std::vector<int> vResult;
		const auto Select = [&](const SValue &Shot) {
			return Shot.m_Owner == Owner ? (Ahead ? EShotPhase::AHEAD : EShotPhase::REGULAR) : EShotPhase::BASE;
		};
		Step.Visit(vBefore, Ahead, Select, [&](const auto &Shot) { vResult.push_back(Shot.m_Position); });
		return vResult;
	}

	TEST(ShotInterval, ReleasedPlayerAndCurrentHookUseDistinctDirectAndBounceIntervals)
	{
		const std::vector<SValue> vBefore{{1, 10}, {2, 20}, {3, 30}, {2, 40}, {1, 50}};
		CShotInterval<SValue> Step;
		int Owner = 0;
		ASSERT_TRUE(Step.Direct(false, vBefore.size(), vBefore.size() + 3, [&] { return SValue{++Owner, 100 + Owner}; }));
		ASSERT_TRUE(Step.Append(vBefore, -1, {1, 101}));
		ASSERT_TRUE(Step.Append(vBefore, -1, {2, 102}));
		ASSERT_TRUE(Step.Append(vBefore, 0, {1, 11}));
		ASSERT_TRUE(Step.Append(vBefore, 1, {2, 21}));
		Step.Finish(vBefore.size());
		Owner = 0;
		ASSERT_TRUE(Step.Direct(true, vBefore.size(), 7, [&] { return SValue{++Owner, 200 + Owner}; }));
		std::vector<int> vVisible;
		const auto Select = [](const SValue &Shot) {
			return Shot.m_Owner == 1 ? EShotPhase::AHEAD : Shot.m_Owner == 2 ? EShotPhase::REGULAR :
											   EShotPhase::BASE;
		};
		Step.Visit(vBefore, true, Select, [&](const SValue &Shot) { vVisible.push_back(Shot.m_Position); });
		EXPECT_EQ(vVisible, (std::vector<int>{201, 102, 101, 11, 20, 30, 40}));
	}

	TEST(ShotInterval, AppliesBirthBounceAndDestructionOnlyToSelectedOwnersInListOrder)
	{
		const std::vector<SValue> vBefore{{2, 10}, {1, 20}, {1, 30}, {2, 40}, {2, 50}, {1, 60}};
		CShotInterval<SValue> Step;
		ASSERT_TRUE(Step.Append(vBefore, -1, {1, 5}));
		ASSERT_TRUE(Step.Append(vBefore, -1, {2, 6}));
		ASSERT_TRUE(Step.Append(vBefore, 0, {2, 11}));
		ASSERT_TRUE(Step.Append(vBefore, 2, {1, 33}));
		ASSERT_TRUE(Step.Append(vBefore, 4, {2, 50}));
		Step.Finish(vBefore.size());
		EXPECT_EQ(Read(Step, vBefore, false, 1), (std::vector<int>{10, 20, 30, 40, 50, 60}));
		EXPECT_EQ(Read(Step, vBefore, true, 1), (std::vector<int>{5, 10, 33, 40, 50}));
		EXPECT_EQ(Read(Step, vBefore, true, 2), (std::vector<int>{6, 11, 20, 30, 50, 60}));
	}

	TEST(ShotInterval, ConsecutiveGapsKeepUnselectedOwnersInOriginalOrderAcrossBounceAndBirth)
	{
		const std::vector<SValue> vBefore{{1, 10}, {2, 20}, {1, 30}, {2, 40}, {1, 50}, {2, 60}, {1, 70}, {2, 80}, {1, 90}};
		CShotInterval<SValue> Step;
		ASSERT_TRUE(Step.Append(vBefore, 2, {1, 30}));
		ASSERT_TRUE(Step.Append(vBefore, 5, {2, 61}));
		ASSERT_TRUE(Step.Append(vBefore, -1, {1, 66}));
		ASSERT_TRUE(Step.Append(vBefore, 6, {1, 70}));
		Step.Finish(vBefore.size());
		EXPECT_EQ(Read(Step, vBefore, true, 1), (std::vector<int>{20, 30, 40, 60, 66, 70, 80}));
		EXPECT_EQ(Read(Step, vBefore, true, 2), (std::vector<int>{10, 30, 50, 61, 70, 90}));
		EXPECT_EQ(Read(Step, vBefore, false, 2), (std::vector<int>{10, 20, 30, 40, 50, 60, 70, 80, 90}));
	}

	TEST(ShotInterval, FinishedTailCannotBeReusedAndClearDoesNotHideNextBase)
	{
		const std::vector<SValue> vBefore{{1, 10}, {2, 20}, {1, 30}};
		CShotInterval<SValue> Step;
		Step.Finish(vBefore.size());
		Step.Finish(vBefore.size());
		EXPECT_FALSE(Step.Append(vBefore, 2, {1, 31}));
		EXPECT_EQ(Read(Step, vBefore, true, 1), (std::vector<int>{20}));
		EXPECT_EQ(Read(Step, vBefore, true, 2), (std::vector<int>{10, 30}));
		Step.Clear();
		EXPECT_EQ(Read(Step, vBefore, true, 1), (std::vector<int>{10, 20, 30}));
		ASSERT_TRUE(Step.Append(vBefore, 0, {1, 11}));
		Step.Finish(vBefore.size());
		EXPECT_EQ(Read(Step, vBefore, true, 1), (std::vector<int>{11, 20}));
	}

	TEST(ShotInterval, DirectInputHeadCanBeReplacedOrReleasedInTheSameTick)
	{
		const std::vector<SValue> vBefore{{2, 9}};
		CShotInterval<SValue> Step;
		int Position = 0;
		const auto Next = [&] { return SValue{2, ++Position}; };
		ASSERT_TRUE(Step.Direct(false, vBefore.size(), 3, Next));
		ASSERT_TRUE(Step.Append(vBefore, -1, {2, 2}));
		ASSERT_TRUE(Step.Append(vBefore, 0, {2, 9}));
		Step.Finish(vBefore.size());
		ASSERT_TRUE(Step.Direct(true, vBefore.size(), 3, Next));
		EXPECT_EQ(Read(Step, vBefore, false, 2), (std::vector<int>{1, 2, 9}));
		EXPECT_EQ(Read(Step, vBefore, true, 2), (std::vector<int>{3, 2, 9}));
		ASSERT_TRUE(Step.Direct(true, vBefore.size(), 3, Next));
		EXPECT_EQ(Read(Step, vBefore, true, 2), (std::vector<int>{4, 2, 9}));
		ASSERT_TRUE(Step.Direct(true, vBefore.size(), 2, Next));
		EXPECT_EQ(Read(Step, vBefore, true, 2), (std::vector<int>{2, 9}));
		EXPECT_EQ(Read(Step, vBefore, true, 4), (std::vector<int>{9}));
		Step.Clear();
		EXPECT_EQ(Read(Step, vBefore, false, 2), (std::vector<int>{9}));
	}

	TEST(ShotInterval, RejectsReusedSlotsAndUnexpectedDirectRemovals)
	{
		const std::vector<SValue> vBefore{{1, 10}, {1, 20}};
		CShotInterval<SValue> Step;
		EXPECT_FALSE(Step.Direct(false, vBefore.size(), 1, [] { return SValue{}; }));
		EXPECT_FALSE(Step.Append(vBefore, 2, {1, 0}));
		EXPECT_TRUE(Step.Append(vBefore, 1, {1, 30}));
		EXPECT_FALSE(Step.Append(vBefore, 1, {1, 30}));
		EXPECT_FALSE(Step.Append(vBefore, 0, {1, 10}));
	}
}
