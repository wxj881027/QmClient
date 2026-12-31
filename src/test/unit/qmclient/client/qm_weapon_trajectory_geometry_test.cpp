#include <game/client/components/qmclient/weapon_trajectory_geometry.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>

#include <array>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <new>
#include <span>
#include <vector>

TEST(QmWeaponTrajectoryGeometry, ViewsReuseOneCompletedPathUntilAimSceneOrStyleChanges)
{
	SQmWeaponTrajectoryScratch Scratch;
	SQmWeaponTrajectoryScratch::SRequest Key{18, 3, 4, 2, {3, 7}, {1, 0}, 1.0, true, 2, {0.2f, 1.f, 0.1f, 0.5f}};
	int Calls = 0;
	const auto Prepare = [&](vec2 &Landing, bool &Hit) {
		++Calls;
		Landing = Key.m_Position + Key.m_Direction * 12.f;
		Hit = Calls == 1;
		Scratch.m_vPoints.push_back(Landing);
		return true;
	};
	ASSERT_TRUE(Scratch.PrepareFrame(Key, Prepare));
	ASSERT_TRUE(Scratch.PrepareFrame(Key, Prepare));
	EXPECT_EQ(Calls, 1);
	EXPECT_TRUE(Scratch.m_HasValidHit);
	EXPECT_EQ(Scratch.m_LandingPos, vec2(15, 7));
	Key.m_Direction = vec2(0, 1);
	ASSERT_TRUE(Scratch.PrepareFrame(Key, Prepare));
	EXPECT_EQ(Calls, 2);
	EXPECT_FALSE(Scratch.m_HasValidHit);
	ASSERT_EQ(Scratch.m_vPoints.size(), 1u);
	EXPECT_EQ(Scratch.m_vPoints[0], vec2(3, 19));
	++Key.m_Frame;
	ASSERT_TRUE(Scratch.PrepareFrame(Key, Prepare));
	++Key.m_TeamRevision;
	ASSERT_TRUE(Scratch.PrepareFrame(Key, Prepare));
	Key.m_QuadTime += 0.5;
	ASSERT_TRUE(Scratch.PrepareFrame(Key, Prepare));
	Key.m_Color.a = 0.25f;
	ASSERT_TRUE(Scratch.PrepareFrame(Key, Prepare));
	++Key.m_Width;
	ASSERT_TRUE(Scratch.PrepareFrame(Key, Prepare));
	EXPECT_EQ(Calls, 7);
	Scratch.Reset();
	ASSERT_TRUE(Scratch.PrepareFrame(Key, Prepare));
	EXPECT_EQ(Calls, 8);
}

TEST(QmWeaponTrajectoryGeometry, FailedRebuildDoesNotPublishLandingOrReuseThePreviousPath)
{
	SQmWeaponTrajectoryScratch Scratch;
	SQmWeaponTrajectoryScratch::SRequest Key{18, 3, 4, 2, {3, 7}, {1, 0}, 1.0, true, 2, {0.2f, 1.f, 0.1f, 0.5f}};
	int Calls = 0;
	const auto Prepare = [&](vec2 &Landing, bool &Hit) {
		++Calls;
		Landing = Key.m_Position;
		Hit = true;
		Scratch.m_vPoints.push_back(Landing);
		if(Calls == 2)
			throw std::bad_alloc();
		return true;
	};
	ASSERT_TRUE(Scratch.PrepareFrame(Key, Prepare));
	++Key.m_ClientId;
	ASSERT_FALSE(Scratch.PrepareFrame(Key, Prepare));
	EXPECT_FALSE(Scratch.m_HasValidHit);
	EXPECT_EQ(Scratch.m_LandingPos, vec2(0, 0));
	EXPECT_TRUE(Scratch.m_vPoints.empty());
	--Key.m_ClientId;
	ASSERT_TRUE(Scratch.PrepareFrame(Key, Prepare));
	EXPECT_EQ(Calls, 3);
	ASSERT_EQ(Scratch.m_vPoints.size(), 1u);
}

TEST(QmWeaponTrajectoryGeometry, NextSuccessfulPreparationReplacesThePreviousDisplayMode)
{
	SQmWeaponTrajectoryScratch Scratch;
	ASSERT_TRUE(Scratch.TryPrepare([&] {
		Scratch.m_vPoints.emplace_back(1, 2);
		return true;
	}));
	ASSERT_TRUE(Scratch.TryPrepare([&] {
		Scratch.m_vLineSegments.emplace_back(vec2(0, 0), vec2(10, 0));
		return Scratch.PrepareQuads(2, ColorRGBA(1.f, 0.2f, 0.3f, 0.7f));
	}));
	EXPECT_TRUE(Scratch.m_vPoints.empty());
	EXPECT_EQ(Scratch.m_vLineSegments.size(), 1u);
	EXPECT_EQ(Scratch.m_vLineQuadSegments.size(), 1u);
	ASSERT_TRUE(Scratch.TryPrepare([&] {
		Scratch.m_vPoints.emplace_back(3, 4);
		return true;
	}));
	EXPECT_EQ(Scratch.m_vPoints.front(), vec2(3, 4));
	EXPECT_TRUE(Scratch.m_vLineSegments.empty());
	EXPECT_TRUE(Scratch.m_vLineQuadSegments.empty());
}

TEST(QmWeaponTrajectoryGeometry, RejectedPreparationClearsEveryPartialResult)
{
	SQmWeaponTrajectoryScratch Scratch;
	EXPECT_FALSE(Scratch.TryPrepare([&] {
		Scratch.m_vPoints.emplace_back(1, 2);
		Scratch.m_vLineSegments.emplace_back(vec2(0, 0), vec2(10, 0));
		Scratch.PrepareQuads(2, ColorRGBA(1.f, 0.2f, 0.3f, 0.7f));
		return false;
	}));
	EXPECT_TRUE(Scratch.m_vPoints.empty());
	EXPECT_TRUE(Scratch.m_vLineSegments.empty());
	EXPECT_TRUE(Scratch.m_vLineQuadSegments.empty());
}

TEST(QmWeaponTrajectoryGeometry, ExceptionClearsResultsRetainsCapacityAndAllowsRetry)
{
	SQmWeaponTrajectoryScratch Scratch;
	Scratch.m_vPoints.reserve(8);
	const auto Capacity = Scratch.m_vPoints.capacity();
	EXPECT_FALSE(Scratch.TryPrepare([&]() -> bool {
		Scratch.m_vPoints.emplace_back(1, 2);
		throw std::bad_alloc();
	}));
	EXPECT_TRUE(Scratch.m_vPoints.empty());
	EXPECT_EQ(Scratch.m_vPoints.capacity(), Capacity);
	ASSERT_TRUE(Scratch.TryPrepare([&] {
		Scratch.m_vPoints.emplace_back(3, 4);
		return true;
	}));
	EXPECT_EQ(Scratch.m_vPoints.front(), vec2(3, 4));
}

TEST(QmWeaponTrajectoryGeometry, WideLinesKeepCornerOrderAndSkipZeroLengthSegments)
{
	SQmWeaponTrajectoryScratch Scratch;
	ASSERT_TRUE(Scratch.TryPrepare([&] {
		Scratch.m_vLineSegments.emplace_back(vec2(0, 0), vec2(10, 0));
		Scratch.m_vLineSegments.emplace_back(vec2(5, 5), vec2(5, 5));
		Scratch.m_vLineSegments.emplace_back(vec2(10, 0), vec2(10, 10));
		return Scratch.PrepareQuads(2, ColorRGBA(1.f, 0.2f, 0.3f, 0.7f));
	}));
	ASSERT_EQ(Scratch.m_vLineQuadSegments.size(), 2u);
	const auto &Horizontal = Scratch.m_vLineQuadSegments[0];
	EXPECT_EQ(Horizontal[0].m_Pos, vec2(10, -2));
	EXPECT_EQ(Horizontal[1].m_Pos, vec2(10, 2));
	EXPECT_EQ(Horizontal[2].m_Pos, vec2(0, 2));
	EXPECT_EQ(Horizontal[3].m_Pos, vec2(0, -2));
	const auto &Vertical = Scratch.m_vLineQuadSegments[1];
	EXPECT_EQ(Vertical[0].m_Pos, vec2(12, 10));
	EXPECT_EQ(Vertical[1].m_Pos, vec2(8, 10));
	EXPECT_EQ(Vertical[2].m_Pos, vec2(8, 0));
	EXPECT_EQ(Vertical[3].m_Pos, vec2(12, 0));
	for(const auto &Quad : Scratch.m_vLineQuadSegments)
		for(const auto &Vertex : Quad)
			EXPECT_EQ(Vertex.m_Color, IGraphics::NormalizeColor(ColorRGBA(1.f, 0.2f, 0.3f, 0.7f)));
}

TEST(QmWeaponTrajectoryGeometry, NonFiniteSegmentRejectsPreviouslyPreparedQuads)
{
	SQmWeaponTrajectoryScratch Scratch;
	EXPECT_FALSE(Scratch.TryPrepare([&] {
		Scratch.m_vLineSegments.emplace_back(vec2(0, 0), vec2(10, 0));
		Scratch.m_vLineSegments.emplace_back(vec2(10, 0), vec2(std::numeric_limits<float>::infinity(), 0));
		return Scratch.PrepareQuads(2, ColorRGBA(1.f, 0.2f, 0.3f, 0.7f));
	}));
	EXPECT_TRUE(Scratch.m_vLineSegments.empty());
	EXPECT_TRUE(Scratch.m_vLineQuadSegments.empty());
}

TEST(QmWeaponTrajectoryGeometry, NegativeBounceCountsDoNotBecomeUnsignedCapacities)
{
	for(float Bounces : {-1000.0f, -2.0f, -1.5f, -1.0f, 0.0f, 1.25f})
	{
		SQmWeaponTrajectoryScratch Scratch;
		ASSERT_TRUE(Scratch.TryPrepare([&] { return Scratch.ReserveBounces(Bounces); }));
		if(Bounces <= -1.5f)
			EXPECT_EQ(Scratch.m_vLineSegments.capacity(), 0u);
		if(Bounces == -1.0f)
			EXPECT_GE(Scratch.m_vLineSegments.capacity(), 1u);
		if(Bounces == 1.25f)
			EXPECT_GE(Scratch.m_vLineSegments.capacity(), 3u);
	}
}

TEST(QmWeaponTrajectoryGeometry, InvalidCapacityHintRejectsThePreparationWithoutPublishingPoints)
{
	for(float Bounces : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), std::numeric_limits<float>::max()})
	{
		SQmWeaponTrajectoryScratch Scratch;
		EXPECT_FALSE(Scratch.TryPrepare([&] {
			Scratch.m_vPoints.emplace_back(1, 2);
			return Scratch.ReserveBounces(Bounces);
		}));
		EXPECT_TRUE(Scratch.m_vPoints.empty());
		EXPECT_TRUE(Scratch.m_vLineSegments.empty());
	}
}

TEST(QmWeaponTrajectoryGeometry, BoxProbeChecksTheActualFloatCornersBeforeIntegerRounding)
{
	EXPECT_TRUE(QmWeaponTrajectoryCanTestBox(vec2(128, 256)));
	EXPECT_TRUE(QmWeaponTrajectoryCanTestBox(vec2(-1000, -1000)));
	EXPECT_TRUE(QmWeaponTrajectoryCanTestBox(vec2(static_cast<float>(std::numeric_limits<int>::min()), 0)));
	EXPECT_FALSE(QmWeaponTrajectoryCanTestBox(vec2(static_cast<float>(std::numeric_limits<int>::max()), 0)));
	EXPECT_FALSE(QmWeaponTrajectoryCanTestBox(vec2(0, std::numeric_limits<float>::quiet_NaN())));
	EXPECT_FALSE(QmWeaponTrajectoryCanTestBox(vec2(std::numeric_limits<float>::infinity(), 0)));
}

namespace
{
	class CTrajectoryDotsGraphics : public CIconBenchmarkGraphics
	{
	public:
		std::vector<TSolidQuad> m_vQuads;
		void QuadsDrawSolid(std::span<const TSolidQuad> Quads) override
		{
			m_vQuads.insert(m_vQuads.end(), Quads.begin(), Quads.end());
		}
	};
}

TEST(QmWeaponTrajectoryGeometry, DotsKeepTwelveSegmentsFadeAndMinimumSize)
{
	CTrajectoryDotsGraphics Graphics;
	const std::array<vec2, 4> aPoints = {{{11.f, 15.f}, {20.f, 1.f}, {20.f, 1.f}, {80.f, -4.f}}};
	const ColorRGBA Color(0.1f, 0.61f, 0.86f, 1.f);
	QmDrawWeaponTrajectoryDots(Graphics, aPoints, Color, 0.75f, 2.f);
	// 末点完全淡出，重合的两个点依然独立绘制。
	ASSERT_EQ(Graphics.m_vQuads.size(), 18u);
	const auto &First = Graphics.m_vQuads.front();
	EXPECT_EQ(First[0].m_Pos, aPoints[0]);
	EXPECT_EQ(First[1].m_Pos, vec2(16.5f, 15.f));
	EXPECT_NEAR(First[2].m_Pos.x, 11.f + 5.5f * std::sqrt(3.f) / 2.f, 0.00001f);
	EXPECT_NEAR(First[2].m_Pos.y, 17.75f, 0.00001f);
	EXPECT_EQ(First[3].m_Pos, Graphics.m_vQuads[1][1].m_Pos);
	EXPECT_EQ(Graphics.m_vQuads[12][1].m_Pos, vec2(22.f, 1.f));
	for(size_t i = 0; i < Graphics.m_vQuads.size(); ++i)
	{
		const auto &Quad = Graphics.m_vQuads[i];
		EXPECT_EQ(Quad[0].m_Pos, aPoints[i / 6]);
		const auto Alpha = i < 6 ? 0.75f : i < 12 ? 0.75f * (1.f - 1.f / 3.f) : 0.75f * (1.f - 2.f / 3.f);
		for(const auto &Vertex : Quad)
			EXPECT_EQ(Vertex.m_Color, IGraphics::NormalizeColor(Color.WithAlpha(Alpha)));
	}
}

TEST(QmWeaponTrajectoryGeometry, DotStreamCompletesTheLastPartialBlockAndCanDrawOnePointAgain)
{
	CTrajectoryDotsGraphics Graphics;
	std::array<vec2, 180> aPoints{};
	for(size_t i = 0; i < aPoints.size(); ++i)
		aPoints[i] = vec2(i * 4.f, 17.f);
	const ColorRGBA Color(1.f, 1.f, 1.f, 1.f);
	QmDrawWeaponTrajectoryDots(Graphics, aPoints, Color, 1.f, 1.f);
	ASSERT_EQ(Graphics.m_vQuads.size(), 179u * 6);
	EXPECT_EQ(Graphics.m_vQuads.back()[0].m_Pos, aPoints[178]);
	Graphics.m_vQuads.clear();
	QmDrawWeaponTrajectoryDots(Graphics, {}, Color, 1.f, 1.f);
	EXPECT_TRUE(Graphics.m_vQuads.empty());
	QmDrawWeaponTrajectoryDots(Graphics, std::span(aPoints).first(1), Color, 1.f, 1.f);
	ASSERT_EQ(Graphics.m_vQuads.size(), 6u);
	EXPECT_EQ(Graphics.m_vQuads[0][0].m_Color.a, 255);
}
