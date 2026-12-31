#include <game/client/client_scene.h>
#include <game/client/components/qmclient/qm_hook_coll_candidates.h>
#include <game/client/components/qmclient/qm_hook_coll_intersection.h>
#include <game/client/components/qmclient/qm_hook_coll_spatial_index.h>
#include <game/teamscore.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <limits>
#include <new>
#include <vector>

namespace
{

	constexpr float HOOK_RADIUS = 30.0f;

	struct SHookTarget
	{
		bool m_Super = false;
		bool m_Solo = false;
		bool m_HookHitDisabled = false;
	};

	struct SMeasuredTargets
	{
		std::array<SHookTarget, MAX_CLIENTS> m_aTargets{};
		mutable int m_Reads = 0;
		int m_FailAt = -1;

		const SHookTarget &operator[](int Id) const
		{
			++m_Reads;
			if(m_FailAt == Id)
				throw std::bad_alloc();
			return m_aTargets[Id];
		}
	};

	std::vector<int> AllowedOf(std::initializer_list<int> Ids)
	{
		std::vector<int> vAllowed(Ids);
		return vAllowed;
	}

} // namespace

TEST(QmHookCollIntersection, PicksTheCandidateNearestToTheSegmentStart)
{
	std::vector<vec2> vPositions(4);
	vPositions[1] = vec2(100.0f, 0.0f);
	vPositions[2] = vec2(50.0f, 0.0f);
	vPositions[3] = vec2(150.0f, 0.0f);
	const auto PositionOf = [&](int Id) { return vPositions[Id]; };

	vec2 Hit;
	// 三个目标都压在线段上，取离起点最近的 2 号。
	EXPECT_EQ(QmIntersectHookCollTargets(vec2(0.0f, 0.0f), vec2(200.0f, 0.0f), Hit, AllowedOf({1, 2, 3}), PositionOf, HOOK_RADIUS), 2);
	EXPECT_FLOAT_EQ(Hit.x, 50.0f);
	EXPECT_FLOAT_EQ(Hit.y, 0.0f);

	// 命中位置是目标到线段的最近点，而不是目标自身。
	vPositions[2] = vec2(50.0f, 10.0f);
	EXPECT_EQ(QmIntersectHookCollTargets(vec2(0.0f, 0.0f), vec2(200.0f, 0.0f), Hit, AllowedOf({1, 2, 3}), PositionOf, HOOK_RADIUS), 2);
	EXPECT_FLOAT_EQ(Hit.x, 50.0f);
	EXPECT_FLOAT_EQ(Hit.y, 0.0f);
}

TEST(QmHookCollIntersection, EqualDistanceKeepsTheEarlierCandidate)
{
	std::vector<vec2> vPositions(4);
	vPositions[1] = vec2(40.0f, 5.0f);
	vPositions[2] = vec2(40.0f, -5.0f);
	const auto PositionOf = [&](int Id) { return vPositions[Id]; };

	vec2 Hit;
	// 与起点距离相同：保留名单里先出现的编号，不因遍历顺序或坐标细微差别换人。
	EXPECT_EQ(QmIntersectHookCollTargets(vec2(0.0f, 0.0f), vec2(200.0f, 0.0f), Hit, AllowedOf({1, 2}), PositionOf, HOOK_RADIUS), 1);
	EXPECT_EQ(QmIntersectHookCollTargets(vec2(0.0f, 0.0f), vec2(200.0f, 0.0f), Hit, AllowedOf({2, 1}), PositionOf, HOOK_RADIUS), 2);
}

TEST(QmHookCollIntersection, MissLeavesTheOutputsUntouched)
{
	std::vector<vec2> vPositions(2);
	vPositions[1] = vec2(100.0f, 500.0f);
	const auto PositionOf = [&](int Id) { return vPositions[Id]; };

	vec2 Hit(7.0f, 8.0f);
	vec2 PlayerPosition(9.0f, 10.0f);
	EXPECT_EQ(QmIntersectHookCollTargets(vec2(0.0f, 0.0f), vec2(200.0f, 0.0f), Hit, AllowedOf({1}), PositionOf, HOOK_RADIUS, &PlayerPosition), -1);
	EXPECT_FLOAT_EQ(Hit.x, 7.0f);
	EXPECT_FLOAT_EQ(Hit.y, 8.0f);
	EXPECT_FLOAT_EQ(PlayerPosition.x, 9.0f);
	EXPECT_FLOAT_EQ(PlayerPosition.y, 10.0f);

	// 空名单同样不命中。
	EXPECT_EQ(QmIntersectHookCollTargets(vec2(0.0f, 0.0f), vec2(200.0f, 0.0f), Hit, std::vector<int>{}, PositionOf, HOOK_RADIUS), -1);
}

TEST(QmHookCollIntersection, DegenerateSegmentNeverHits)
{
	std::vector<vec2> vPositions(2);
	vPositions[1] = vec2(0.0f, 0.0f);
	const auto PositionOf = [&](int Id) { return vPositions[Id]; };

	vec2 Hit;
	// 零长度线段没有方向，与 closest_point_on_line 的既有语义一致：判定为不命中。
	EXPECT_EQ(QmIntersectHookCollTargets(vec2(10.0f, 10.0f), vec2(10.0f, 10.0f), Hit, AllowedOf({1}), PositionOf, HOOK_RADIUS), -1);
}

TEST(QmHookCollIntersection, TargetsBeyondTheEndpointsAreStillReachableWithinRadius)
{
	std::vector<vec2> vPositions(3);
	// 落在线段延长线上、超出终点但在半径内：必须命中，粗筛不能把它滤掉。
	vPositions[1] = vec2(215.0f, 0.0f);
	// 起点外侧同理。
	vPositions[2] = vec2(-15.0f, 0.0f);
	const auto PositionOf = [&](int Id) { return vPositions[Id]; };

	vec2 Hit;
	EXPECT_EQ(QmIntersectHookCollTargets(vec2(0.0f, 0.0f), vec2(200.0f, 0.0f), Hit, AllowedOf({1}), PositionOf, HOOK_RADIUS), 1);
	EXPECT_FLOAT_EQ(Hit.x, 200.0f);
	EXPECT_FLOAT_EQ(Hit.y, 0.0f);
	EXPECT_EQ(QmIntersectHookCollTargets(vec2(0.0f, 0.0f), vec2(200.0f, 0.0f), Hit, AllowedOf({2}), PositionOf, HOOK_RADIUS), 2);
	EXPECT_FLOAT_EQ(Hit.x, 0.0f);
	EXPECT_FLOAT_EQ(Hit.y, 0.0f);
}

TEST(QmHookCollSpatialIndex, NarrowedCandidatesKeepTheSameHit)
{
	// 索引只允许缩小几何候选，不能改变命中者：与直接用完整名单的结果必须一致。
	const vec2 SegmentStart(0.0f, 0.0f);
	const vec2 SegmentEnd(600.0f, 0.0f);
	const SQmHookCollSegment Segment(SegmentStart, SegmentEnd, HOOK_RADIUS);

	std::vector<vec2> vPositions(MAX_CLIENTS);
	std::vector<int> vAllowed;
	for(int Id = 0; Id < MAX_CLIENTS; ++Id)
	{
		// 铺开成两簇，确保索引需要做两轴二分而不是「全包住」早退。
		const float X = (Id % 2 == 0) ? (float)(Id * 3) : 500.0f + (float)Id;
		vPositions[Id] = vec2(X, (float)((Id % 7) - 3));
		if(Id != 0 && Id % 3 != 0)
			vAllowed.push_back(Id);
	}
	const auto PositionOf = [&](int Id) { return vPositions[Id]; };
	const auto Valid = [](int) { return true; };

	vec2 ExpectedHit;
	const int Expected = QmIntersectHookCollTargets(Segment, ExpectedHit, vAllowed, PositionOf, HOOK_RADIUS);

	CQmHookCollSpatialIndex Index;
	vec2 ActualHit;
	int Actual = -1;
	// 前几次查询走直接粗筛路径，累计足够多次后切换为排序 + 二分路径，两次都要一致。
	for(int Query = 0; Query < 40; ++Query)
	{
		const auto &vNearby = Index.GetCandidates(Segment, vAllowed, PositionOf, Valid);
		for(const int Id : vNearby)
			ASSERT_TRUE(Id != 0 && Id % 3 != 0);
		Actual = QmIntersectHookCollTargets(Segment, ActualHit, vNearby, PositionOf, HOOK_RADIUS);
		EXPECT_EQ(Actual, Expected) << "Query=" << Query;
	}
	if(Expected != -1)
	{
		EXPECT_FLOAT_EQ(ActualHit.x, ExpectedHit.x);
		EXPECT_FLOAT_EQ(ActualHit.y, ExpectedHit.y);
	}
}

TEST(QmHookCollSpatialIndex, ResetDropsTheCachedIndexAndResamplesPositions)
{
	// 短线段 + 铺开的玩家：索引必须真的收窄，而不是走「全包住」早退。
	const SQmHookCollSegment Segment(vec2(0.0f, 0.0f), vec2(20.0f, 0.0f), HOOK_RADIUS);
	std::vector<vec2> vPositions(MAX_CLIENTS);
	std::vector<int> vAllowed;
	for(int Id = 0; Id < MAX_CLIENTS; ++Id)
	{
		vPositions[Id] = vec2((float)(Id * 40), (float)(Id % 5));
		vAllowed.push_back(Id);
	}
	const auto PositionOf = [&](int Id) { return vPositions[Id]; };
	const auto Valid = [](int) { return true; };

	CQmHookCollSpatialIndex Index;
	// 累计足够多次查询后才会建立排序索引（见 GetCandidates 的摊销门槛）。
	for(int Query = 0; Query < 40; ++Query)
		Index.GetCandidates(Segment, vAllowed, PositionOf, Valid);
	EXPECT_LT(Index.GetCandidates(Segment, vAllowed, PositionOf, Valid).size(), vAllowed.size());

	// 位置整体搬走：Reset 之后必须按新位置重新采样，不能继续用旧索引。
	for(int Id = 0; Id < MAX_CLIENTS; ++Id)
		vPositions[Id] = vec2(100000.0f + (float)Id, 100000.0f);
	Index.Reset();
	for(int Query = 0; Query < 40; ++Query)
		Index.GetCandidates(Segment, vAllowed, PositionOf, Valid);
	EXPECT_TRUE(Index.GetCandidates(Segment, vAllowed, PositionOf, Valid).empty());
}

TEST(QmHookCollCandidates, SameTeamScansTargetsOnceAndKeepsOwnersOutOfTheOrderedList)
{
	CQmHookCollCandidates Cache;
	CClientScene::CIds Ids;
	CTeamsCore Teams;
	SMeasuredTargets Targets;
	constexpr int Players = 111;
	int Preparations = 0;
	const auto Prepare = [&](uint64_t) {
		++Preparations;
		for(int Id = 0; Id < Players; ++Id)
		{
			Teams.Team(Id, 3);
			Ids.Add(Id);
		}
		return uint64_t{1};
	};
	Cache.Reset();
	EXPECT_EQ(Preparations, 0);
	for(int Own = 0; Own < Players; ++Own)
	{
		const auto &vAllowed = Cache.GetShared(Own, Ids, Prepare, Targets, Teams, Targets);
		ASSERT_EQ(vAllowed.size(), Players - 1u);
		EXPECT_TRUE(std::is_sorted(vAllowed.begin(), vAllowed.end()));
		EXPECT_EQ(std::adjacent_find(vAllowed.begin(), vAllowed.end()), vAllowed.end());
		EXPECT_FALSE(std::binary_search(vAllowed.begin(), vAllowed.end(), Own));
		EXPECT_LT(vAllowed.back(), Players);
		const int Reads = Targets.m_Reads;
		for(int Segment = 0; Segment < 5; ++Segment)
			EXPECT_EQ(&Cache.GetShared(Own, Ids, Prepare, Targets, Teams, Targets), &vAllowed);
		EXPECT_EQ(Targets.m_Reads, Reads);
	}
	EXPECT_EQ(Preparations, 1);
	EXPECT_LE(Targets.m_Reads, MAX_CLIENTS + Players);
	const auto &vAgain = Cache.GetShared(0, Ids, Prepare, Targets, Teams, Targets);
	ASSERT_FALSE(vAgain.empty());
	EXPECT_EQ(vAgain.front(), 1);
}

TEST(QmHookCollCandidates, DynamicSuperTeamDoesNotBypassSoloOrHookRestrictions)
{
	CQmHookCollCandidates Cache;
	CClientScene::CIds Ids;
	CTeamsCore Teams;
	std::array<SHookTarget, MAX_CLIENTS> aTargets{};
	for(int Id = 0; Id <= 8; ++Id)
	{
		if(Id < 7)
			Ids.Add(Id);
		Teams.Team(Id, 1);
	}
	Teams.Team(2, 2);
	aTargets[4].m_Super = true;
	aTargets[4].m_Solo = true;
	aTargets[4].m_HookHitDisabled = true;
	aTargets[5].m_Solo = true;
	aTargets[6].m_HookHitDisabled = true;
	aTargets[7].m_Super = true;
	const int aCounts[] = {VANILLA_MAX_CLIENTS + 1, 49, LEGACY_MAX_CLIENTS + 1, NUM_DDRACE_TEAMS, 0};
	for(const int Count : aCounts)
	{
		SCOPED_TRACE(Count);
		Cache.Reset();
		Teams.m_NumDDRaceTeams = Count;
		Teams.Team(3, Teams.TeamSuper());
		const auto Allowed = [&](int Own) -> const std::vector<int> & {
			return Cache.GetShared(Own, Ids, [](uint64_t) { return uint64_t{0}; }, aTargets, Teams, aTargets);
		};
		EXPECT_EQ(Allowed(0), AllowedOf({1, 3, 4, 6}));
		EXPECT_EQ(Allowed(1), AllowedOf({0, 3, 4, 6}));
		EXPECT_EQ(Allowed(2), AllowedOf({3, 4}));
		EXPECT_EQ(Allowed(3), AllowedOf({0, 1, 2, 4, 6}));
		EXPECT_EQ(Allowed(4), AllowedOf({0, 1, 2, 3, 5, 6}));
		EXPECT_EQ(Allowed(5), AllowedOf({4}));
		EXPECT_EQ(Allowed(6), AllowedOf({4}));
		EXPECT_EQ(Allowed(7), AllowedOf({0, 1, 2, 3, 4, 5, 6}));
		EXPECT_EQ(Allowed(8), AllowedOf({0, 1, 3, 4, 6}));
	}
}

TEST(QmHookCollCandidates, ResetAndInterruptedPreparationDiscardUnfinishedLists)
{
	CQmHookCollCandidates Cache;
	CClientScene::CIds Ids;
	CTeamsCore Teams;
	SMeasuredTargets Targets;
	for(int Id = 0; Id < 5; ++Id)
	{
		Teams.Team(Id, 0);
		Ids.Add(Id);
	}
	const auto Allowed = [&](int Own) -> const std::vector<int> & {
		return Cache.GetShared(Own, Ids, [](uint64_t) { return uint64_t{0}; }, Targets, Teams, Targets);
	};
	EXPECT_EQ(Allowed(0), AllowedOf({1, 2, 3, 4}));
	Cache.Reset();
	Cache.Reset();
	EXPECT_TRUE(Cache.GetShared(0, Ids, [&](uint64_t) { Cache.Reset(); return uint64_t{0}; }, Targets, Teams, Targets).empty());
	EXPECT_THROW(Cache.GetShared(0, Ids, [](uint64_t) -> uint64_t { throw std::bad_alloc(); }, Targets, Teams, Targets), std::bad_alloc);
	Ids.Remove(2);
	Targets.m_FailAt = 3;
	EXPECT_THROW(Allowed(0), std::bad_alloc);
	Targets.m_FailAt = -1;
	EXPECT_EQ(Allowed(1), AllowedOf({0, 3, 4}));
	EXPECT_EQ(Allowed(0), AllowedOf({1, 3, 4}));
	Cache.Reset();
	Targets.m_aTargets[0].m_Solo = true;
	EXPECT_TRUE(Allowed(0).empty());
}

TEST(QmHookCollCandidates, DirectAndIndexedQueriesKeepTheSameFiniteHitAndTieOrder)
{
	CQmHookCollCandidates Cache;
	CClientScene::CIds Ids;
	CTeamsCore Teams;
	std::array<SHookTarget, MAX_CLIENTS> aTargets{};
	std::array<vec2, MAX_CLIENTS> aPositions;
	for(int Id = 0; Id < MAX_CLIENTS; ++Id)
	{
		Teams.Team(Id, 0);
		Ids.Add(Id);
		aPositions[Id] = vec2(5000.0f + (float)Id, 5000.0f);
	}
	aPositions[0] = vec2(0, 0);
	aPositions[1] = vec2(std::numeric_limits<float>::quiet_NaN(), 0);
	aPositions[2] = vec2(40, 5);
	aPositions[3] = vec2(40, -5);
	CQmHookCollSpatialIndex Index;
	const SQmHookCollSegment Segment(vec2(0, 0), vec2(100, 0), HOOK_RADIUS);
	const auto PositionOf = [&](int Id) { return aPositions[Id]; };
	Cache.GetShared(2, Ids, [](uint64_t) { return uint64_t{0}; }, aTargets, Teams, aTargets);
	const auto &vAllowed = Cache.GetShared(0, Ids, [](uint64_t) { return uint64_t{0}; }, aTargets, Teams, aTargets);
	for(int Query = 0; Query < 16; ++Query)
	{
		const auto &vNearby = Index.GetCandidates(Segment, vAllowed, PositionOf, [](int) { return true; });
		if(Query == 0)
			EXPECT_EQ(&vNearby, &vAllowed);
		if(Query == 15)
			EXPECT_EQ(vNearby, AllowedOf({2, 3}));
		vec2 Hit, PlayerPosition;
		ASSERT_EQ(QmIntersectHookCollTargets(Segment, Hit, vNearby, PositionOf, HOOK_RADIUS, &PlayerPosition), 2);
		EXPECT_EQ(Hit, vec2(40, 0));
		EXPECT_EQ(PlayerPosition, aPositions[2]);
	}
}

TEST(QmHookCollCandidates, NewPositionsKeepEligibilityUntilTheTeamRevisionChanges)
{
	CQmHookCollCandidates Cache;
	CClientScene::CIds Ids;
	CTeamsCore Teams;
	SMeasuredTargets Targets;
	std::array<SHookTarget, MAX_CLIENTS> aClients{};
	for(int Id : {0, 1, 2})
	{
		Ids.Add(Id);
		Teams.Team(Id, 0);
	}
	Teams.Team(7, 0);
	uint64_t Revision = 1;
	int Samples = 0;
	const auto Query = [&](int Owner) -> const std::vector<int> & {
		return Cache.GetShared(Owner, Ids, [&](uint64_t) {
			++Samples;
			return Revision; }, Targets, Teams, aClients);
	};
	EXPECT_EQ(Query(0), AllowedOf({1, 2}));
	const int Reads = Targets.m_Reads;
	Cache.Reset();
	EXPECT_EQ(Query(0), AllowedOf({1, 2}));
	EXPECT_EQ(Samples, 2);
	EXPECT_EQ(Targets.m_Reads, Reads);
	Teams.Team(1, 2);
	aClients[7].m_HookHitDisabled = true;
	++Revision;
	Cache.Reset();
	EXPECT_EQ(Query(0), AllowedOf({2}));
	EXPECT_TRUE(Query(7).empty());
	EXPECT_TRUE(Query(-1).empty());
	EXPECT_TRUE(Query(MAX_CLIENTS).empty());
}
