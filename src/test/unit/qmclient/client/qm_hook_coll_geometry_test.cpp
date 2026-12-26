#include <game/client/components/qmclient/qm_hook_coll_geometry.h>
#include <game/client/components/qmclient/qm_hook_coll_spatial_index.h>

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <limits>
#include <new>

namespace
{
	void ExpectEmpty(const SQmHookCollLineScratch &Scratch)
	{
		EXPECT_TRUE(Scratch.m_vLineSegments.empty());
		EXPECT_TRUE(Scratch.m_vLineQuadSegments.empty());
		EXPECT_FALSE(Scratch.m_TipLine);
		EXPECT_FALSE(Scratch.m_TipQuad);
	}
}

TEST(HookChain, ExactLengthExcludesThePlayerCenter)
{
	const CScreenRect Screen(-100, -100, 200, 200);
	std::array<IGraphics::SRenderSpriteInfo, 4> aLinks;
	SQmHookChain Chain{{0, 0}, {1, 0}, 24, 3.0f};
	EXPECT_EQ(Chain.WriteVisible(Screen, aLinks), 0);
	Chain.m_Length = 48.0f;
	ASSERT_EQ(Chain.WriteVisible(Screen, aLinks), 1);
	EXPECT_EQ(aLinks[0].m_Pos, vec2(24, 0));
	Chain.m_Length = std::nextafter(48.0f, 49.0f);
	ASSERT_EQ(Chain.WriteVisible(Screen, aLinks), 2);
	EXPECT_EQ(aLinks[1].m_Pos, vec2(48, 0));
	EXPECT_FLOAT_EQ(aLinks[1].m_Rotation, 3.0f);
	EXPECT_FLOAT_EQ(aLinks[1].m_Scale, 1.0f);
}

TEST(HookChain, BothEndpointsOutsideKeepOriginalSpacingAndRotatedEdgeLinks)
{
	const CScreenRect Screen(0, 0, 64, 64);
	std::array<IGraphics::SRenderSpriteInfo, 16> aLinks;
	const SQmHookChain Right{{-1000, 32}, {1, 0}, 2000, 0};
	ASSERT_EQ(Right.WriteVisible(Screen, aLinks), 5);
	EXPECT_EQ(aLinks[0].m_Pos, vec2(-16, 32));
	EXPECT_EQ(aLinks[4].m_Pos, vec2(80, 32));
	const SQmHookChain Up{{32, 1064}, {0, -1}, 2000, -1.0f};
	ASSERT_EQ(Up.WriteVisible(Screen, aLinks), 5);
	EXPECT_EQ(aLinks[0].m_Pos, vec2(32, 80));
	EXPECT_EQ(aLinks[4].m_Pos, vec2(32, -16));
}

TEST(HookChain, DiagonalMissAndParallelOutsideDoNotPublishInstances)
{
	const CScreenRect Screen(0, 0, 64, 64);
	std::array<IGraphics::SRenderSpriteInfo, 16> aLinks;
	const SQmHookChain Diagonal{{-200, 0}, normalize(vec2(1, 1)), 480, 0};
	const SQmHookChain Parallel{{81, 120}, {0, -1}, 300, 0};
	EXPECT_EQ(Diagonal.WriteVisible(Screen, aLinks), 0);
	EXPECT_EQ(Parallel.WriteVisible(Screen, aLinks), 0);
}

TEST(HookChain, ClipBeforeWritingAndKeepTheWorldLimit)
{
	const SQmHookChain Chain{{0, 0}, {1, 0}, 40000, 0};
	std::array<IGraphics::SRenderSpriteInfo, 2> aLinks;
	ASSERT_EQ(Chain.WriteVisible(CScreenRect(24000, -10, 500, 20), aLinks), 2);
	EXPECT_EQ(aLinks[0].m_Pos, vec2(24000, 0));
	EXPECT_EQ(aLinks[1].m_Pos, vec2(24024, 0));
	ASSERT_EQ(Chain.WriteVisible(CScreenRect(24576, -10, 500, 20), aLinks), 1);
	EXPECT_EQ(aLinks[0].m_Pos, vec2(24576, 0));
	EXPECT_EQ(Chain.WriteVisible(CScreenRect(25000, -10, 500, 20), aLinks), 0);
}

TEST(QmHookCollColor, AutomaticInversionKeepsOpaqueMainLineVisible)
{
	const ColorRGBA MainLine(0.25f, 0.5f, 0.75f, 1.0f);
	const ColorRGBA Pressed = QmInvertHookCollColor(MainLine).WithMultipliedAlpha(0.5f);
	EXPECT_FLOAT_EQ(Pressed.r, 0.75f);
	EXPECT_FLOAT_EQ(Pressed.g, 0.5f);
	EXPECT_FLOAT_EQ(Pressed.b, 0.25f);
	EXPECT_FLOAT_EQ(Pressed.a, 0.5f);
}

TEST(QmHookCollColor, InversionPreservesTranslucentLineOpacity)
{
	const ColorRGBA MainLine(0.25f, 0.5f, 0.75f, 0.25f);
	EXPECT_FLOAT_EQ(QmInvertHookCollColor(MainLine).a, 0.25f);
}

TEST(QmHookCollGeometryPreparation, ThinPreparationDropsPreviousWideGeometry)
{
	SQmHookCollLineScratch Scratch;
	Scratch.AppendQuad({vec2(1, 2), vec2(5, 2)}, vec2(0, 1), 1);
	Scratch.m_TipLine = IGraphics::CLineItem(vec2(8, 0), vec2(9, 0));
	Scratch.m_TipQuad = Scratch.m_vLineQuadSegments.front();
	ASSERT_TRUE(Scratch.TryPrepare([&] {
		Scratch.m_vLineSegments.emplace_back(vec2(10, 20), vec2(30, 20));
		return true;
	}));
	ASSERT_EQ(Scratch.m_vLineSegments.size(), 1u);
	EXPECT_FLOAT_EQ(Scratch.m_vLineSegments.front().m_X0, 10);
	EXPECT_TRUE(Scratch.m_vLineQuadSegments.empty());
	EXPECT_FALSE(Scratch.m_TipLine);
	EXPECT_FALSE(Scratch.m_TipQuad);
}

TEST(QmHookCollGeometryPreparation, DeclinedPreparationDropsEveryPartialResult)
{
	SQmHookCollLineScratch Scratch;
	EXPECT_FALSE(Scratch.TryPrepare([&] {
		Scratch.m_vLineSegments.emplace_back(vec2(1, 2), vec2(5, 2));
		Scratch.m_TipLine = IGraphics::CLineItem(vec2(8, 0), vec2(9, 0));
		Scratch.PrepareQuads(vec2(0, 1), 1, true);
		return false;
	}));
	ExpectEmpty(Scratch);
}

TEST(QmHookCollGeometryPreparation, ExceptionDropsPartialResultAndNextAttemptCanSucceed)
{
	SQmHookCollLineScratch Scratch;
	EXPECT_FALSE(Scratch.TryPrepare([&]() -> bool {
		Scratch.m_vLineSegments.emplace_back(vec2(1, 2), vec2(5, 2));
		Scratch.m_TipLine = IGraphics::CLineItem(vec2(8, 0), vec2(9, 0));
		throw std::bad_alloc();
	}));
	ExpectEmpty(Scratch);
	ASSERT_TRUE(Scratch.TryPrepare([&] {
		Scratch.m_vLineSegments.emplace_back(vec2(20, 30), vec2(40, 30));
		return true;
	}));
	ASSERT_EQ(Scratch.m_vLineSegments.size(), 1u);
	EXPECT_FLOAT_EQ(Scratch.m_vLineSegments.front().m_X0, 20);
	EXPECT_FALSE(Scratch.m_TipLine);
}

TEST(QmHookCollGeometryPreparation, WideGeometryKeepsMainOrderAndSeparateTip)
{
	SQmHookCollLineScratch Scratch;
	ASSERT_TRUE(Scratch.TryPrepare([&] {
		Scratch.m_vLineSegments.emplace_back(vec2(1, 2), vec2(5, 2));
		Scratch.m_vLineSegments.emplace_back(vec2(20, 3), vec2(24, 3));
		Scratch.m_TipLine = IGraphics::CLineItem(vec2(8, 0), vec2(9, 0));
		Scratch.PrepareQuads(vec2(0, 1), 1, true);
		return true;
	}));
	EXPECT_TRUE(Scratch.m_vLineSegments.empty());
	ASSERT_EQ(Scratch.m_vLineQuadSegments.size(), 2u);
	EXPECT_FLOAT_EQ(Scratch.m_vLineQuadSegments[0].m_X0, 5);
	EXPECT_FLOAT_EQ(Scratch.m_vLineQuadSegments[0].m_Y0, 1);
	EXPECT_FLOAT_EQ(Scratch.m_vLineQuadSegments[1].m_X0, 24);
	ASSERT_TRUE(Scratch.m_TipQuad);
	EXPECT_FLOAT_EQ(Scratch.m_TipQuad->m_X0, 9);
	EXPECT_FLOAT_EQ(Scratch.m_TipQuad->m_Y0, -1);
}

TEST(QmHookCollGeometryPreparation, HiddenTipDoesNotEnterWideDrawData)
{
	SQmHookCollLineScratch Scratch;
	ASSERT_TRUE(Scratch.TryPrepare([&] {
		Scratch.m_vLineSegments.emplace_back(vec2(1, 2), vec2(5, 2));
		Scratch.m_TipLine = IGraphics::CLineItem(vec2(8, 0), vec2(9, 0));
		Scratch.PrepareQuads(vec2(0, 1), 1, false);
		return true;
	}));
	ASSERT_EQ(Scratch.m_vLineQuadSegments.size(), 1u);
	EXPECT_TRUE(Scratch.m_TipLine);
	EXPECT_FALSE(Scratch.m_TipQuad);
}

TEST(QmHookCollGeometryPreparation, ResetClearsVisibleGeometryAndRetainsReusableCapacity)
{
	SQmHookCollLineScratch Scratch;
	Scratch.m_vLineSegments.reserve(2);
	Scratch.AppendQuad({vec2(1, 2), vec2(5, 2)}, vec2(0, 1), 1);
	Scratch.m_TipLine = IGraphics::CLineItem(vec2(8, 0), vec2(9, 0));
	Scratch.m_TipQuad = Scratch.m_vLineQuadSegments.front();
	const auto LineCapacity = Scratch.m_vLineSegments.capacity();
	const auto QuadCapacity = Scratch.m_vLineQuadSegments.capacity();
	Scratch.Reset();
	ExpectEmpty(Scratch);
	EXPECT_EQ(Scratch.m_vLineSegments.capacity(), LineCapacity);
	EXPECT_EQ(Scratch.m_vLineQuadSegments.capacity(), QuadCapacity);
}

TEST(QmHookCollGeometryPreparation, SpatialIndexExcludesNonfiniteCoordinatesBeforeSorting)
{
	std::array<vec2, MAX_CLIENTS> aPositions;
	std::vector<int> vAllowed;
	for(int Id = 0; Id < MAX_CLIENTS; ++Id)
	{
		aPositions[Id] = vec2(Id * 100.0f, 0);
		vAllowed.push_back(Id);
	}
	const float Nan = std::numeric_limits<float>::quiet_NaN();
	const float Inf = std::numeric_limits<float>::infinity();
	aPositions[0] = vec2(Nan, 0);
	aPositions[1] = vec2(0, Nan);
	aPositions[2] = vec2(Inf, 0);
	aPositions[3] = vec2(0, -Inf);
	aPositions[4] = vec2(40, 0);
	CQmHookCollSpatialIndex Index;
	const SQmHookCollSegment Segment(vec2(0, 0), vec2(80, 0), 30);
	const auto PositionOf = [&](int Id) { return aPositions[Id]; };
	for(int Query = 0; Query < 40; ++Query)
		Index.GetCandidates(Segment, vAllowed, PositionOf, [](int) { return true; });
	const auto &vNearby = Index.GetCandidates(Segment, vAllowed, PositionOf, [](int) { return true; });
	EXPECT_EQ(vNearby, (std::vector<int>{4}));
}

TEST(QmHookCollGeometryPreparation, NextFrameCanRestorePreviouslyNonfiniteTarget)
{
	std::array<vec2, MAX_CLIENTS> aPositions;
	std::vector<int> vAllowed;
	for(int Id = 0; Id < MAX_CLIENTS; ++Id)
	{
		aPositions[Id] = vec2(1000 + Id * 100.0f, 0);
		vAllowed.push_back(Id);
	}
	aPositions[0] = vec2(std::numeric_limits<float>::quiet_NaN(), 0);
	CQmHookCollSpatialIndex Index;
	const SQmHookCollSegment Segment(vec2(0, 0), vec2(80, 0), 30);
	const auto PositionOf = [&](int Id) { return aPositions[Id]; };
	for(int Query = 0; Query < 40; ++Query)
		Index.GetCandidates(Segment, vAllowed, PositionOf, [](int) { return true; });
	EXPECT_TRUE(Index.GetCandidates(Segment, vAllowed, PositionOf, [](int) { return true; }).empty());
	aPositions[0] = vec2(40, 0);
	Index.Reset();
	for(int Query = 0; Query < 40; ++Query)
		Index.GetCandidates(Segment, vAllowed, PositionOf, [](int) { return true; });
	EXPECT_EQ(Index.GetCandidates(Segment, vAllowed, PositionOf, [](int) { return true; }), (std::vector<int>{0}));
}
