#include <game/client/components/qmclient/qm_hook_coll_geometry.h>
#include <game/client/components/qmclient/qm_hook_coll_spatial_index.h>

#include <gtest/gtest.h>

#include <array>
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

TEST(QmHookCollTraces, SecondViewReusesWorldSegmentsAfterOtherPlayersAndWideGeometry)
{
	CQmHookCollTraces Traces;
	SQmHookCollLineScratch Scratch;
	CQmHookCollTraces::EHit Contact;
	const CQmHookCollTraces::SInput Input{1, vec2(5, 10), vec2(1, 0), 380.f, 80.f, 250, false};
	int Built = 0;
	const auto Prepare = [&](int Id) {
		return Scratch.TryPrepare([&] {
			return Traces.Resolve(7, Id, Input, Scratch, Contact, [&] {
				++Built;
				Contact = Id == 2 ? CQmHookCollTraces::EHit::PLAYER : CQmHookCollTraces::EHit::HOOKABLE;
				Scratch.m_vLineSegments.emplace_back(47, 10, 80 + Id, 10);
				Scratch.m_vLineSegments.emplace_back(5, 10, 47, 10);
				Scratch.m_TipLine.emplace(80 + Id, 10, 96, 10);
				return true;
			});
		});
	};
	ASSERT_TRUE(Prepare(2));
	Scratch.PrepareQuads(vec2(0, 1), 2.f, false);
	EXPECT_TRUE(Scratch.m_vLineSegments.empty());
	EXPECT_FALSE(Scratch.m_TipQuad);
	for(int Id = 3; Id < MAX_CLIENTS; ++Id)
		ASSERT_TRUE(Prepare(Id));
	const int FirstViewBuilds = Built;
	ASSERT_TRUE(Prepare(2));
	EXPECT_EQ(Built, FirstViewBuilds);
	EXPECT_EQ(Contact, CQmHookCollTraces::EHit::PLAYER);
	ASSERT_EQ(Scratch.m_vLineSegments.size(), 2u);
	EXPECT_EQ(Scratch.m_vLineSegments[0].m_X1, 82.f);
	EXPECT_EQ(Scratch.m_vLineSegments[1].m_X0, 5.f);
	ASSERT_TRUE(Scratch.m_TipLine);
	EXPECT_EQ(Scratch.m_TipLine->m_X0, 82.f);
	Scratch.PrepareQuads(vec2(0, 1), 4.f, true);
	ASSERT_TRUE(Scratch.m_TipQuad);
	EXPECT_EQ(Scratch.m_TipQuad->m_Y0, 6.f);
}

TEST(QmHookCollTraces, ChangesInAimTuningTeamTeleportAndSceneCannotReuseOldIntersections)
{
	CQmHookCollTraces Traces;
	SQmHookCollLineScratch Scratch;
	CQmHookCollTraces::SInput Input{1, vec2(5, 10), vec2(1, 0), 380.f, 80.f, 250, false};
	CQmHookCollTraces::EHit Contact;
	int Built = 0;
	const auto Prepare = [&](uint64_t Frame) {
		return Scratch.TryPrepare([&] {
			return Traces.Resolve(Frame, 0, Input, Scratch, Contact, [&] {
				Scratch.m_vLineSegments.emplace_back(1, 1, ++Built, 1);
				return true;
			});
		});
	};
	ASSERT_TRUE(Prepare(5));
	ASSERT_TRUE(Prepare(5));
	EXPECT_EQ(Built, 1);
	Input.m_Direction.y = 0.001f;
	ASSERT_TRUE(Prepare(5));
	Input.m_Position.y = 10.001f;
	ASSERT_TRUE(Prepare(5));
	Input.m_FireSpeed = 81.f;
	ASSERT_TRUE(Prepare(5));
	Input.m_Length = 381.f;
	ASSERT_TRUE(Prepare(5));
	++Input.m_TeamRevision;
	ASSERT_TRUE(Prepare(5));
	Input.m_OldTeleport = true;
	ASSERT_TRUE(Prepare(5));
	++Input.m_MaxTicks;
	ASSERT_TRUE(Prepare(5));
	EXPECT_EQ(Built, 8);
	ASSERT_TRUE(Prepare(6));
	Traces.Reset();
	ASSERT_TRUE(Prepare(6));
	ASSERT_TRUE(Prepare(0));
	ASSERT_TRUE(Prepare(0));
	ASSERT_TRUE(Prepare(6));
	EXPECT_EQ(Built, 13);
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
