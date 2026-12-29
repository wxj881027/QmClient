#include <game/client/components/players.h>
#include <game/client/components/qmclient/collision_hitbox_logic.h>
#include <game/gamecore.h>
#include <game/map/qm_moving_tiles.h>

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

TEST(CollisionHitboxLogic, FlyingHookFollowsTheInterpolatedSnapshots)
{
	CNetObj_Character Prev{};
	Prev.m_HookX = 180;
	Prev.m_HookY = 220;
	CNetObj_Character Cur = Prev;
	Cur.m_HookState = HOOK_FLYING;
	Cur.m_HookedPlayer = -1;
	Cur.m_HookX = 100;
	Cur.m_HookY = 60;

	const auto HookPosition = QmRenderedHookPosition(Prev, Cur, 0.25f, [](int) -> std::optional<vec2> {
		ADD_FAILURE() << "A flying hook has no target player";
		return std::nullopt;
	});
	ASSERT_TRUE(HookPosition);
	EXPECT_EQ(*HookPosition, vec2(160.0f, 180.0f));
}

TEST(CollisionHitboxLogic, GrabbedPlayerSuppliesTheRenderedHookPosition)
{
	CNetObj_Character Prev{};
	CNetObj_Character Cur = Prev;
	Cur.m_HookState = HOOK_GRABBED;
	Cur.m_HookedPlayer = 4;
	Cur.m_HookX = 10;
	Cur.m_HookY = 20;

	const auto HookPosition = QmRenderedHookPosition(Prev, Cur, 0.5f, [](int ClientId) -> std::optional<vec2> {
		EXPECT_EQ(ClientId, 4);
		return vec2(300.0f, 240.0f);
	});
	ASSERT_TRUE(HookPosition);
	EXPECT_EQ(*HookPosition, vec2(300.0f, 240.0f));
}

TEST(CollisionHitboxLogic, MissingHookTargetFallsBackToSnapshotHookPoint)
{
	CNetObj_Character Prev{};
	CNetObj_Character Cur = Prev;
	Cur.m_HookState = HOOK_GRABBED;
	Cur.m_HookedPlayer = 4;
	Cur.m_HookX = 10;
	Cur.m_HookY = 20;

	const auto HookPosition = QmRenderedHookPosition(Prev, Cur, 0.5f, [](int) { return std::nullopt; });
	ASSERT_TRUE(HookPosition);
	EXPECT_EQ(*HookPosition, vec2(10.0f, 20.0f));
}

TEST(CollisionHitboxLogic, RetractedHookClearsThePreviousMarker)
{
	CNetObj_Character Prev{};
	Prev.m_HookState = HOOK_FLYING;
	Prev.m_HookX = 180;
	Prev.m_HookY = 220;
	CNetObj_Character Cur = Prev;
	Cur.m_HookState = HOOK_RETRACTED;
	Cur.m_HookedPlayer = -1;

	EXPECT_FALSE(QmRenderedHookPosition(Prev, Cur, 0.5f, [](int) { return std::nullopt; }));
}

TEST(CollisionHitboxLogic, CapsuleOutlineHandlesDegenerateAndAxisAlignedLasers)
{
	const auto Circle = BuildHitboxCapsuleOutline({10.0f, 20.0f}, {10.0f, 20.0f}, 5.0f, 4);
	ASSERT_EQ(Circle.size(), 8u);
	for(const auto &Line : Circle)
	{
		EXPECT_NEAR(distance(Line.m_From, vec2(10.0f, 20.0f)), 5.0f, 0.0001f);
		EXPECT_NEAR(distance(Line.m_To, vec2(10.0f, 20.0f)), 5.0f, 0.0001f);
	}

	const auto Horizontal = BuildHitboxCapsuleOutline({0.0f, 0.0f}, {10.0f, 0.0f}, 2.0f, 4);
	ASSERT_EQ(Horizontal.size(), 10u);
	EXPECT_NEAR(Horizontal[0].m_From.y, 2.0f, 0.0001f);
	EXPECT_NEAR(Horizontal[0].m_To.y, 2.0f, 0.0001f);
	EXPECT_NEAR(Horizontal[1].m_From.y, -2.0f, 0.0001f);
	EXPECT_NEAR(Horizontal[1].m_To.y, -2.0f, 0.0001f);

	const auto Vertical = BuildHitboxCapsuleOutline({0.0f, 0.0f}, {0.0f, 10.0f}, 2.0f, 4);
	ASSERT_EQ(Vertical.size(), 10u);
	EXPECT_NEAR(Vertical[0].m_From.x, -2.0f, 0.0001f);
	EXPECT_NEAR(Vertical[0].m_To.x, -2.0f, 0.0001f);
	EXPECT_TRUE(BuildHitboxCapsuleOutline({0.0f, 0.0f}, {1.0f, 1.0f}, 0.0f).empty());
	const float MaxFloat = std::numeric_limits<float>::max();
	EXPECT_TRUE(BuildHitboxCapsuleOutline({-MaxFloat, 0.0f}, {MaxFloat, 0.0f}, 2.0f).empty());
}

TEST(CollisionHitboxLogic, CapsuleEmitOverloadProducesTheSameOutlineAsTheVectorOverload)
{
	// 渲染热路径改用直接输出重载（栈上定长缓冲），两者必须逐点一致，
	// 否则渲染结果会与既有行为发生偏移。
	const vec2 Cases[][2] = {
		{{10.0f, 20.0f}, {10.0f, 20.0f}}, // 退化为圆
		{{0.0f, 0.0f}, {10.0f, 0.0f}}, // 水平
		{{0.0f, 0.0f}, {0.0f, 10.0f}}, // 垂直
		{{-3.0f, 5.0f}, {7.0f, -11.0f}}, // 斜向
	};
	for(const auto &Case : Cases)
	{
		for(const int ArcSegments : {2, 3, 4, 16, 64})
		{
			const auto Expected = BuildHitboxCapsuleOutline(Case[0], Case[1], 2.5f, ArcSegments);
			std::vector<SCollisionHitboxLine> Emitted;
			BuildHitboxCapsuleOutline(Case[0], Case[1], 2.5f, ArcSegments, [&](vec2 From, vec2 To) {
				Emitted.push_back({From, To});
			});
			ASSERT_EQ(Emitted.size(), Expected.size()) << "ArcSegments=" << ArcSegments;
			for(size_t Index = 0; Index < Emitted.size(); ++Index)
			{
				EXPECT_EQ(Emitted[Index].m_From.x, Expected[Index].m_From.x) << "ArcSegments=" << ArcSegments << " Index=" << Index;
				EXPECT_EQ(Emitted[Index].m_From.y, Expected[Index].m_From.y) << "ArcSegments=" << ArcSegments << " Index=" << Index;
				EXPECT_EQ(Emitted[Index].m_To.x, Expected[Index].m_To.x) << "ArcSegments=" << ArcSegments << " Index=" << Index;
				EXPECT_EQ(Emitted[Index].m_To.y, Expected[Index].m_To.y) << "ArcSegments=" << ArcSegments << " Index=" << Index;
			}
		}
	}

	// 被拒绝的输入不能输出任何线段；合法输入不能超过栈上定长缓冲的容量。
	std::vector<SCollisionHitboxLine> Rejected;
	BuildHitboxCapsuleOutline({0.0f, 0.0f}, {1.0f, 1.0f}, 0.0f, 16, [&](vec2 From, vec2 To) { Rejected.push_back({From, To}); });
	EXPECT_TRUE(Rejected.empty());
	std::vector<SCollisionHitboxLine> Overflowed;
	const float MaxFloat = std::numeric_limits<float>::max();
	BuildHitboxCapsuleOutline({-MaxFloat, 0.0f}, {MaxFloat, 0.0f}, 2.0f, 16, [&](vec2 From, vec2 To) { Overflowed.push_back({From, To}); });
	EXPECT_TRUE(Overflowed.empty());
	std::vector<SCollisionHitboxLine> MaxSegments;
	BuildHitboxCapsuleOutline({0.0f, 0.0f}, {10.0f, 0.0f}, 2.0f, 4096, [&](vec2 From, vec2 To) { MaxSegments.push_back({From, To}); });
	EXPECT_LE(MaxSegments.size(), (size_t)COLLISION_HITBOX_CAPSULE_MAX_LINES);
}

TEST(CollisionHitboxLogic, FeatheredCapsuleJoinsBothRailsToTheArcs)
{
	constexpr int ArcSegments = 8;
	std::vector<SCollisionHitboxLine> vOuterEdges;
	BuildHitboxCapsuleEdges({10.0f, 12.0f}, {70.0f, -5.0f}, 6.0f, ArcSegments, [&](vec2 From, vec2 To, vec2 FromNormal, vec2 ToNormal) {
		vOuterEdges.push_back({From + FromNormal, To + ToNormal});
	});

	ASSERT_EQ(vOuterEdges.size(), 2u + 2u * ArcSegments);
	EXPECT_EQ(vOuterEdges[0].m_To, vOuterEdges[2].m_From);
	EXPECT_EQ(vOuterEdges[1].m_From, vOuterEdges[1 + ArcSegments].m_To);
	EXPECT_EQ(vOuterEdges[1].m_To, vOuterEdges[2 + ArcSegments].m_From);
	EXPECT_EQ(vOuterEdges[0].m_From, vOuterEdges.back().m_To);
}

TEST(CollisionHitboxLogic, CircleKeepsChordErrorBelowAQuarterPixelAsItGrowsOnScreen)
{
	CQmHitboxCircleDirections Directions;
	for(const float RadiusPixels : {8.0f, 32.0f, 100.0f, 200.0f})
	{
		const int Segments = QmHitboxCircleSegments(RadiusPixels);
		const vec2 *pDirections = Directions.Get(Segments);
		const vec2 Midpoint = (pDirections[0] + pDirections[1]) * (RadiusPixels * 0.5f);
		EXPECT_LE(RadiusPixels - length(Midpoint), 0.25f) << "RadiusPixels=" << RadiusPixels;
	}
	EXPECT_LT(QmHitboxCircleSegments(8.0f), QmHitboxCircleSegments(100.0f));
	EXPECT_EQ(QmHitboxCircleSegments(10000.0f), CQmHitboxCircleDirections::MAX_SEGMENTS);
}

TEST(CollisionHitboxLogic, CachedCircleDirectionsKeepIncreasingAnglesPerSegmentCount)
{
	CQmHitboxCircleDirections Directions;
	for(const int Segments : {CQmHitboxCircleDirections::MIN_SEGMENTS, 32, CQmHitboxCircleDirections::MAX_SEGMENTS})
	{
		const vec2 *pFirst = Directions.Get(Segments);
		const vec2 *pSecond = Directions.Get(Segments);
		// 同一档位重复取用必须命中缓存，返回同一块表。
		EXPECT_EQ(pFirst, pSecond);
		// 起点固定为角度 0，末端保留原角度运算的浮点值（不吸附回起点）。
		EXPECT_FLOAT_EQ(pFirst[0].x, 1.0f);
		EXPECT_FLOAT_EQ(pFirst[0].y, 0.0f);
		const float Step = 2.0f * pi / Segments;
		for(int Index = 0; Index <= Segments; ++Index)
		{
			EXPECT_FLOAT_EQ(pFirst[Index].x, std::cos(Step * Index));
			EXPECT_FLOAT_EQ(pFirst[Index].y, std::sin(Step * Index));
			EXPECT_NEAR(length(pFirst[Index]), 1.0f, 0.0001f);
		}
	}
	// 不同档位各自独立，不互相覆盖。
	const vec2 *pSmall = Directions.Get(CQmHitboxCircleDirections::MIN_SEGMENTS);
	const vec2 *pLarge = Directions.Get(CQmHitboxCircleDirections::MAX_SEGMENTS);
	EXPECT_NE(pSmall, pLarge);
	EXPECT_NEAR(length(pSmall[CQmHitboxCircleDirections::MIN_SEGMENTS]), 1.0f, 0.0001f);
	EXPECT_NEAR(length(pLarge[CQmHitboxCircleDirections::MAX_SEGMENTS]), 1.0f, 0.0001f);
}

TEST(MovingTileGeometry, QuadRotationAndOffsetMatchSharedBuilder)
{
	const vec2 aSource[5] = {
		vec2(0.0f, 0.0f),
		vec2(64.0f, 0.0f),
		vec2(0.0f, 64.0f),
		vec2(64.0f, 64.0f),
		vec2(32.0f, 32.0f)};
	const ColorRGBA PositionEval(10.0f, -4.0f, 90.0f, 0.0f);
	vec2 aPoints[4];
	QmBuildMovingTileQuad(aSource, 0.0f, PositionEval, aPoints);
	// 90° 绕中心后 TL(0,0) 到 (64,0)，再加偏移 (10,-4)。
	EXPECT_NEAR(aPoints[0].x, 74.0f, 0.001f);
	EXPECT_NEAR(aPoints[0].y, -4.0f, 0.001f);
	EXPECT_NEAR(aPoints[3].x, 10.0f, 0.001f);
	EXPECT_NEAR(aPoints[3].y, 60.0f, 0.001f);
}

TEST(MovingTileGeometry, PointInQuadKeepsCoincidentAndConcaveSafety)
{
	const std::array<vec2, 4> Square = {vec2(0.0f, 0.0f), vec2(64.0f, 0.0f), vec2(0.0f, 64.0f), vec2(64.0f, 64.0f)};
	EXPECT_TRUE(QmPointInMovingTileQuad(Square, vec2(32.0f, 32.0f)));
	EXPECT_FALSE(QmPointInMovingTileQuad(Square, vec2(100.0f, 32.0f)));
	const std::array<vec2, 4> Degenerate = {vec2(8.0f, 8.0f), vec2(8.0f, 8.0f), vec2(8.0f, 8.0f), vec2(8.0f, 8.0f)};
	EXPECT_FALSE(QmPointInMovingTileQuad(Degenerate, vec2(8.0f, 8.0f)));
}

TEST(MovingTileGeometry, PointInQuadKeepsEdgesAndCornersInside)
{
	const std::array<vec2, 4> Square = {vec2(0.0f, 0.0f), vec2(64.0f, 0.0f), vec2(0.0f, 64.0f), vec2(64.0f, 64.0f)};
	for(const vec2 OnBoundary : {vec2(0.0f, 0.0f), vec2(64.0f, 0.0f), vec2(0.0f, 64.0f), vec2(64.0f, 64.0f), vec2(32.0f, 0.0f), vec2(64.0f, 32.0f), vec2(32.0f, 64.0f), vec2(0.0f, 32.0f)})
		EXPECT_TRUE(QmPointInMovingTileQuad(Square, OnBoundary)) << OnBoundary.x << "," << OnBoundary.y;
	for(const vec2 Outside : {vec2(32.0f, -0.01f), vec2(64.01f, 32.0f), vec2(32.0f, 64.01f), vec2(-0.01f, 32.0f)})
		EXPECT_FALSE(QmPointInMovingTileQuad(Square, Outside)) << Outside.x << "," << Outside.y;
}

TEST(MovingTileGeometry, PointInQuadRejectsConcaveNotchAndZeroAreaShapes)
{
	// 角点顺序与 CQuad 一致：TL、TR、BL、BR；周长顺序为 TL→TR→BR→BL。
	const std::array<vec2, 4> Concave = {vec2(0.0f, 0.0f), vec2(64.0f, 0.0f), vec2(0.0f, 64.0f), vec2(16.0f, 16.0f)};
	EXPECT_TRUE(QmPointInMovingTileQuad(Concave, vec2(10.0f, 10.0f)));
	EXPECT_FALSE(QmPointInMovingTileQuad(Concave, vec2(40.0f, 20.0f)));
	EXPECT_FALSE(QmPointInMovingTileQuad(Concave, vec2(40.0f, 10.0f)));

	// 重复角点产生零长度边时必须跳过该边，仍按三角形区域判定。
	const std::array<vec2, 4> DuplicateEdge = {vec2(0.0f, 0.0f), vec2(64.0f, 0.0f), vec2(0.0f, 64.0f), vec2(64.0f, 0.0f)};
	EXPECT_TRUE(QmPointInMovingTileQuad(DuplicateEdge, vec2(16.0f, 16.0f)));
	EXPECT_FALSE(QmPointInMovingTileQuad(DuplicateEdge, vec2(50.0f, 50.0f)));

	// 全部共线没有面积，不能把线段上的点当成在四边形内。
	const std::array<vec2, 4> Collinear = {vec2(0.0f, 0.0f), vec2(0.0f, 1.0f), vec2(0.0f, 2.0f), vec2(0.0f, 3.0f)};
	EXPECT_FALSE(QmPointInMovingTileQuad(Collinear, vec2(0.0f, 2.0f)));
}

TEST(MovingTileGeometry, QuadRotationCombinesBaseAndEnvelopeAnglesWithOffset)
{
	// 非正方形后绕中心旋转 90 度，角点顺序保持 TL、TR、BL、BR。
	const vec2 aSource[5] = {vec2(0.0f, 0.0f), vec2(64.0f, 0.0f), vec2(0.0f, 32.0f), vec2(64.0f, 32.0f), vec2(32.0f, 16.0f)};
	vec2 aRotated[4];
	QmBuildMovingTileQuad(aSource, pi * 0.5f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f), aRotated);
	const vec2 aExpected[4] = {vec2(48.0f, -16.0f), vec2(48.0f, 48.0f), vec2(16.0f, -16.0f), vec2(16.0f, 48.0f)};
	for(int Index = 0; Index < 4; ++Index)
	{
		EXPECT_NEAR(aRotated[Index].x, aExpected[Index].x, 0.001f);
		EXPECT_NEAR(aRotated[Index].y, aExpected[Index].y, 0.001f);
	}
	// envelope 的 90 度与 base 90 度等价，再叠加位置偏移。
	vec2 aEnvelope[4];
	QmBuildMovingTileQuad(aSource, 0.0f, ColorRGBA(5.0f, -3.0f, 90.0f, 0.0f), aEnvelope);
	for(int Index = 0; Index < 4; ++Index)
	{
		EXPECT_NEAR(aEnvelope[Index].x, aExpected[Index].x + 5.0f, 0.001f);
		EXPECT_NEAR(aEnvelope[Index].y, aExpected[Index].y - 3.0f, 0.001f);
	}
}
