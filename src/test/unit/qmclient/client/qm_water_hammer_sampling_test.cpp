#include <game/client/components/qmclient/practice_rescue.h>
#include <game/client/components/qmclient/water_hammer_indicator_logic.h>

#include <gtest/gtest.h>

#include <array>
#include <initializer_list>
#include <limits>

TEST(QmWaterHammerSampling, InvalidCentersDoNotInvokeCollisionQueries)
{
	const float Nan = std::numeric_limits<float>::quiet_NaN();
	const float Inf = std::numeric_limits<float>::infinity();
	const float DecodedMax = static_cast<float>(std::numeric_limits<int>::max());
	for(vec2 Position : {vec2(Nan, 0), vec2(0, Inf), vec2(-Inf, 0), vec2(DecodedMax, 0), vec2(0, DecodedMax)})
	{
		int Queries = 0;
		EXPECT_FALSE(QmSampleWaterHammerPenaltyArea(Position, [&](vec2) {
			++Queries;
			return true;
		}));
		EXPECT_EQ(Queries, 0);
	}
}

TEST(QmWaterHammerSampling, EmptyAreaQueriesTheCenterThenTheFourOriginalCorners)
{
	std::array<vec2, 5> aPositions{};
	int Queries = 0;
	EXPECT_FALSE(QmSampleWaterHammerPenaltyArea(vec2(100, 200), [&](vec2 Position) {
		if(Queries < 5)
			aPositions[Queries] = Position;
		++Queries;
		return false;
	}));
	ASSERT_EQ(Queries, 5);
	EXPECT_EQ(aPositions[0], vec2(100, 200));
	EXPECT_NEAR(aPositions[1].x, 90.66667f, 0.0001f);
	EXPECT_NEAR(aPositions[1].y, 190.66667f, 0.0001f);
	EXPECT_NEAR(aPositions[2].x, 109.33333f, 0.0001f);
	EXPECT_NEAR(aPositions[2].y, 190.66667f, 0.0001f);
	EXPECT_NEAR(aPositions[3].x, 90.66667f, 0.0001f);
	EXPECT_NEAR(aPositions[3].y, 209.33333f, 0.0001f);
	EXPECT_NEAR(aPositions[4].x, 109.33333f, 0.0001f);
	EXPECT_NEAR(aPositions[4].y, 209.33333f, 0.0001f);
}

TEST(QmWaterHammerSampling, AHitStopsFurtherSampling)
{
	for(int Hit = 1; Hit <= 5; ++Hit)
	{
		int Queries = 0;
		EXPECT_TRUE(QmSampleWaterHammerPenaltyArea(vec2(100, 200), [&](vec2) { return ++Queries == Hit; }));
		EXPECT_EQ(Queries, Hit);
	}
}

TEST(QmWaterHammerSampling, InvalidSampleDoesNotPreventTheNextValidQuery)
{
	int Queries = 0;
	auto Query = [&](vec2) {
		++Queries;
		return true;
	};
	EXPECT_FALSE(QmSampleWaterHammerPenaltyArea(vec2(std::numeric_limits<float>::infinity(), 0), Query));
	EXPECT_TRUE(QmSampleWaterHammerPenaltyArea(vec2(100, 200), Query));
	EXPECT_EQ(Queries, 1);
}

namespace
{
	struct SCountingPenaltyMap
	{
		bool m_Quads = false;
		mutable int m_GameReads = 0;
		mutable int m_FrontReads = 0;
		mutable int m_SwitchReads = 0;
		mutable int m_QuadReads = 0;
		mutable int m_QuadAreas = 0;
		struct SQuadArea
		{
			const SCountingPenaltyMap &m_Map;
			bool HasPenalty(vec2 Position) const
			{
				if(!m_Map.m_Quads)
					return false;
				++m_Map.m_QuadReads;
				return Position.x > 20 && Position.y > 20;
			}
		};
		SQuadArea PrepareQuadPenaltyArea(vec2, float) const
		{
			if(m_Quads)
				++m_QuadAreas;
			return {*this};
		}
		int GetPureMapIndex(vec2 Position) const { return Position.x < 32 ? 0 : 1; }
		int GetTileIndex(int) const
		{
			++m_GameReads;
			return TILE_AIR;
		}
		int GetFrontTileIndex(int) const
		{
			++m_FrontReads;
			return TILE_AIR;
		}
		int GetSwitchType(int) const
		{
			++m_SwitchReads;
			return TILE_AIR;
		}
	};
}

TEST(QmWaterHammerSampling, RepeatedTilesReadEachLayerOnceWithinOneQuery)
{
	SCountingPenaltyMap Map;
	EXPECT_FALSE(QmIsWaterHammerPenaltyArea(Map, vec2(31, 16)));
	EXPECT_EQ(Map.m_GameReads, 2);
	EXPECT_EQ(Map.m_FrontReads, 2);
	EXPECT_EQ(Map.m_SwitchReads, 2);
	EXPECT_EQ(Map.m_QuadReads, 0);
	EXPECT_EQ(Map.m_QuadAreas, 0);
	EXPECT_FALSE(QmIsWaterHammerPenaltyArea(Map, vec2(16, 16)));
	EXPECT_EQ(Map.m_GameReads, 3);
}

TEST(QmWaterHammerSampling, DynamicQuadStillTestsEveryCornerOfOneTile)
{
	SCountingPenaltyMap Map;
	Map.m_Quads = true;
	EXPECT_TRUE(QmIsWaterHammerPenaltyArea(Map, vec2(16, 16)));
	EXPECT_EQ(Map.m_GameReads, 1);
	EXPECT_EQ(Map.m_FrontReads, 1);
	EXPECT_EQ(Map.m_SwitchReads, 1);
	EXPECT_EQ(Map.m_QuadReads, 5);
	EXPECT_EQ(Map.m_QuadAreas, 1);
}

TEST(QmWaterHammerSampling, PracticeReusesLayerReadsWithoutSkippingBoxSamples)
{
	SCountingPenaltyMap Map;
	Map.m_Quads = true;
	const vec2 Center(16, 0);
	QmCollision::CPenaltyArea Area(Map, Center, 14.0f);
	EXPECT_FALSE(QmPracticeBoxTouchesPenaltyVolume(Center, 28.0f, Area));
	EXPECT_EQ(Map.m_GameReads, 1);
	EXPECT_EQ(Map.m_FrontReads, 1);
	EXPECT_EQ(Map.m_SwitchReads, 1);
	EXPECT_EQ(Map.m_QuadReads, 9);
	EXPECT_EQ(Map.m_QuadAreas, 1);
}
