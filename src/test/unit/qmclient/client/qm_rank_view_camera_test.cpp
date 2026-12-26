#include <game/client/components/qmclient/rank_replay_seek.h>
#include <game/client/components/qmclient/rank_view_camera.h>

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

using qmclient::rank_ghost::PanFreeCamera;

TEST(QmRankViewCamera, NormalPanKeepsBothAxisDirections)
{
	vec2 Center(10.0f, 20.0f);
	ASSERT_TRUE(PanFreeCamera(Center, vec2(2.0f, -4.0f), 1000.0f, 100));
	EXPECT_EQ(Center, vec2(30.0f, -20.0f));
}

TEST(QmRankViewCamera, FractionalPanKeepsOriginalFloatResult)
{
	vec2 Center(10.1f, -20.3f);
	const vec2 Delta(0.7f, -0.3f);
	const vec2 Expected = Center + Delta * (1875.0f / 1920.0f);
	ASSERT_TRUE(PanFreeCamera(Center, Delta, 1875.0f, 1920));
	EXPECT_EQ(Center, Expected);
}

TEST(QmRankViewCamera, InfiniteWorldWidthDoesNotPoisonTheZeroDeltaAxis)
{
	vec2 Center(128.0f, 256.0f);
	EXPECT_FALSE(PanFreeCamera(Center, vec2(0.0f, 1.0f), std::numeric_limits<float>::infinity(), 1920));
	EXPECT_EQ(Center, vec2(128.0f, 256.0f));
}

TEST(QmRankViewCamera, InvalidWorldWidthsPreserveTheWholeCenter)
{
	for(float Width : {0.0f, -1.0f, -std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()})
	{
		SCOPED_TRACE(Width);
		vec2 Center(128.0f, 256.0f);
		EXPECT_FALSE(PanFreeCamera(Center, vec2(1.0f, 2.0f), Width, 1920));
		EXPECT_EQ(Center, vec2(128.0f, 256.0f));
	}
}

TEST(QmRankViewCamera, NonFiniteMouseAxisDoesNotPartiallyMoveTheOtherAxis)
{
	for(float Bad : {std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()})
	{
		for(vec2 Delta : {vec2(Bad, 2.0f), vec2(1.0f, Bad)})
		{
			SCOPED_TRACE(Bad);
			vec2 Center(128.0f, 256.0f);
			EXPECT_FALSE(PanFreeCamera(Center, Delta, 1500.0f, 1500));
			EXPECT_EQ(Center, vec2(128.0f, 256.0f));
		}
	}
}

TEST(QmRankViewCamera, FiniteWidthWithOverflowingDeltaPreservesBothAxes)
{
	vec2 Center(128.0f, 256.0f);
	EXPECT_FALSE(PanFreeCamera(Center, vec2(2.0f, 0.5f), std::numeric_limits<float>::max(), 1));
	EXPECT_EQ(Center, vec2(128.0f, 256.0f));
}

TEST(QmRankViewCamera, OverflowingAdditionDoesNotPublishAnOtherwiseValidAxis)
{
	constexpr float Max = std::numeric_limits<float>::max();
	vec2 Center(Max, 256.0f);
	EXPECT_FALSE(PanFreeCamera(Center, vec2(Max, 1.0f), 1500.0f, 1500));
	EXPECT_EQ(Center, vec2(Max, 256.0f));
}

TEST(QmRankViewCamera, ARepresentableLargePanHasNoArtificialCoordinateLimit)
{
	constexpr float Max = std::numeric_limits<float>::max();
	vec2 Center(0.0f, 0.0f);
	ASSERT_TRUE(PanFreeCamera(Center, vec2(0.25f, -0.5f), Max, 1));
	EXPECT_EQ(Center, vec2(Max * 0.25f, -Max * 0.5f));
}

TEST(QmRankViewCamera, NonPositiveWindowWidthKeepsTheExistingOnePixelFallback)
{
	for(int Width : {0, -1})
	{
		SCOPED_TRACE(Width);
		vec2 Center(10.0f, 20.0f);
		ASSERT_TRUE(PanFreeCamera(Center, vec2(1.0f, -2.0f), 100.0f, Width));
		EXPECT_EQ(Center, vec2(110.0f, -180.0f));
	}
}

TEST(QmRankViewCamera, FailedPanDoesNotBlockTheNextValidPan)
{
	vec2 Center(128.0f, 256.0f);
	EXPECT_FALSE(PanFreeCamera(Center, vec2(0.0f, 1.0f), std::numeric_limits<float>::infinity(), 1920));
	ASSERT_TRUE(PanFreeCamera(Center, vec2(3.0f, -4.0f), 1000.0f, 1000));
	EXPECT_EQ(Center, vec2(131.0f, 252.0f));
}

TEST(QmRankViewCamera, AlreadyInvalidCenterIsRejectedWithoutRepairingOtherState)
{
	vec2 Center(std::numeric_limits<float>::quiet_NaN(), 256.0f);
	EXPECT_FALSE(PanFreeCamera(Center, vec2(1.0f, 2.0f), 1000.0f, 1000));
	EXPECT_TRUE(std::isnan(Center.x));
	EXPECT_EQ(Center.y, 256.0f);
}

TEST(QmRankReplaySeek, WallSeparatesAdjacentRoutesAndOutsideMapIsIgnored)
{
	qmclient::rank_ghost::CSeekRegion Region({48, 48}, 8, 8, [](int X, int) { return X != 2; });
	EXPECT_EQ(Region.Steps(48, 48), 0);
	EXPECT_EQ(Region.Steps(48, 144), 3);
	EXPECT_LT(Region.Steps(112, 48), 0);
	EXPECT_LT(Region.Steps(-1, 48), 0);
	EXPECT_LT(Region.Steps(48, 256), 0);
}

TEST(QmRankReplaySeek, CheckpointDisambiguatesRepeatedPassesAndNameOnlyWinsReachableMatches)
{
	using namespace qmclient::rank_ghost;
	CSeekRegion Region({48, 48}, 8, 8, [](int X, int) { return X != 2; });
	SSeekMatch Match;
	Match.Consider(Region, 48, 48, 0, 100, false, 2, 1);
	Match.Consider(Region, 50, 48, 0, 300, false, 2, 2);
	Match.Consider(Region, 112, 48, 1, 400, true, 2, 2);
	EXPECT_EQ(Match.m_Tick, 300);
	EXPECT_EQ(Match.m_Member, 0);
	Match.Consider(Region, 48, 80, 1, 500, true, 2, 2);
	EXPECT_EQ(Match.m_Member, 1);
	EXPECT_EQ(Match.m_Tick, 500);
}

TEST(QmRankReplaySeek, BlockBoundariesSkipDistantSamplesWithoutLosingCheckpoint)
{
	using namespace qmclient::rank_ghost;
	CSeekRegion Region({48, 48}, 500, 500, [](int, int) { return true; });
	CTrackIndex Index;
	for(int i = 0; i < CTrackIndex::BLOCK_SIZE; ++i)
		Index.Append(i, 5000, 5000, 4);
	Index.Append(CTrackIndex::BLOCK_SIZE, 48, 48, 4);
	ASSERT_EQ(Index.Blocks().size(), 2u);
	EXPECT_FALSE(Index.Blocks()[0].Overlaps(Region));
	EXPECT_TRUE(Index.Blocks()[1].Overlaps(Region));
	EXPECT_EQ(Index.Blocks()[1].m_Checkpoint, 4);
}
