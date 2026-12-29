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
		Step.Visit(vBefore, Ahead, [&](const auto &Shot) { return Shot.m_Owner == Owner; }, [&](const auto &Shot) { vResult.push_back(Shot.m_Position); });
		return vResult;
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
