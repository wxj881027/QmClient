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

namespace
{
	using namespace qmclient::rank_ghost;
	constexpr vec2 ORIGIN(528, 528);
	enum class ERoute
	{
		EAST,
		WEST,
		SOUTH,
		UP_TURN,
		DOWN_TURN,
	};

	struct SRoute
	{
		struct SPoint
		{
			int m_X;
			int m_Y;
			int m_Tick;
		};
		int m_Start = 57000;
		std::vector<SPoint> m_vPoints;
		CTrackIndex m_Index;
		int Size() const { return static_cast<int>(m_vPoints.size()); }
		const SPoint *Get(int i) const { return &m_vPoints[i]; }
		void Add(int Tick, int X, int Y)
		{
			m_Index.Append(Size(), X, Y, 2);
			m_vPoints.push_back({X, Y, m_Start + Tick});
		}
		void Pass(int Tick, ERoute Route, int Offset = 0, int Step = 8, int Interval = 1)
		{
			for(int d = -128; d <= 128; d += Step)
			{
				int X = d;
				int Y = Offset;
				if(Route == ERoute::WEST)
					X = -d;
				else if(Route == ERoute::SOUTH)
				{
					X = 0;
					Y += d;
				}
				else if((Route == ERoute::UP_TURN || Route == ERoute::DOWN_TURN) && d > 16)
				{
					X = 16;
					Y += (Route == ERoute::UP_TURN ? -1 : 1) * (d - 16);
				}
				Add(Tick + d / Step * Interval, 528 + X, 528 + Y);
			}
		}
	};

	SSeekContext Hint(ERoute Direction, int Tick = 300, int Duration = 400)
	{
		SRoute Source;
		Source.m_Start = 10000;
		Source.Pass(Tick, Direction);
		Source.Add(Duration, 5000, 5000);
		return CaptureSource(Source, Source.m_Index, Source.m_Start, Tick, Duration, ORIGIN, [](int, int, int Cp) { return Cp; }).m_Context;
	}

	int Locate(const SRoute &Target, ERoute Direction, int Tick = 300, int Duration = 400, SSeekStats *pStats = nullptr, int SourceDuration = 400)
	{
		CSeekRegion Region(ORIGIN, 256, 256, [](int, int) { return true; });
		CSeekSearch Search(Region, 2, Duration, Hint(Direction, Tick, SourceDuration), pStats);
		Search.ScanTrack(Target, Target.m_Index, Target.m_Start, 3, true, [](int, int, int Cp) { return Cp; });
		EXPECT_EQ(Search.Best().m_Member, 3);
		return Search.ResolveTick(Target);
	}
}

TEST(QmRankReplaySeek, SameCheckpointReturnFollowsClickedDirection)
{
	SRoute Target;
	Target.Pass(100, ERoute::WEST);
	Target.Pass(300, ERoute::EAST);
	Target.Add(400, 5000, 5000);
	EXPECT_EQ(Locate(Target, ERoute::EAST), 300);
	EXPECT_EQ(Locate(Target, ERoute::WEST), 100);
	EXPECT_EQ(Locate(Target, ERoute::EAST, 100), 300);
}

TEST(QmRankReplaySeek, SameApproachUsesTurnEvenWhenTimeFavorsWrongBranch)
{
	for(ERoute Turn : {ERoute::UP_TURN, ERoute::DOWN_TURN})
	{
		SCOPED_TRACE(static_cast<int>(Turn));
		SRoute Target;
		Target.Pass(100, Turn == ERoute::UP_TURN ? ERoute::DOWN_TURN : ERoute::UP_TURN);
		Target.Pass(300, Turn);
		EXPECT_EQ(Locate(Target, Turn, 100), 300);
	}
}

TEST(QmRankReplaySeek, IdenticalLoopsUseNormalizedTeamTimeButKeepAmbiguousMidpoint)
{
	SRoute Target;
	Target.Pass(200, ERoute::EAST);
	Target.Pass(600, ERoute::EAST);
	Target.Add(800, 5000, 5000);
	EXPECT_EQ(Locate(Target, ERoute::EAST, 300, 800), 600);
	EXPECT_EQ(Locate(Target, ERoute::EAST, 100, 800), 200);
	EXPECT_EQ(Locate(Target, ERoute::EAST, 204, 800), 200);
}

TEST(QmRankReplaySeek, SparseFastCrossingBeatsPerpendicularExactHit)
{
	SRoute Target;
	Target.Pass(100, ERoute::SOUTH);
	Target.Pass(300, ERoute::EAST, 6, 16, 3);
	EXPECT_EQ(Locate(Target, ERoute::EAST, 100), 300);
}

TEST(QmRankReplaySeek, ParallelRouteOutsideSlackAndProgressOnlyOffsetDoNotReplaceBest)
{
	SRoute Target;
	Target.Pass(100, ERoute::WEST);
	Target.Pass(300, ERoute::EAST, 24);
	EXPECT_EQ(Locate(Target, ERoute::EAST), 100);
	SRoute Same;
	Same.Pass(100, ERoute::EAST);
	Same.Pass(300, ERoute::EAST, 14);
	EXPECT_EQ(Locate(Same, ERoute::EAST), 100);
}

TEST(QmRankReplaySeek, DifferentRoutesAlwaysKeepASpatialFallback)
{
	SRoute Target;
	Target.Pass(100, ERoute::WEST);
	EXPECT_EQ(Locate(Target, ERoute::EAST), 100);
	Target.Pass(300, ERoute::SOUTH);
	EXPECT_EQ(Locate(Target, ERoute::EAST), 100);
}

TEST(QmRankReplaySeek, FrozenPlateauIsOneVisitAndTimeMayBreakExactTie)
{
	SRoute Target;
	for(int t = 1; t <= 200; ++t)
		Target.Add(t, 528, 528);
	Target.Pass(300, ERoute::EAST);
	SSeekStats Stats;
	EXPECT_EQ(Locate(Target, ERoute::EAST, 300, 400, &Stats), 300);
	EXPECT_EQ(Stats.m_Visits, 2);
	EXPECT_EQ(Stats.m_Alternatives, 1);
	EXPECT_EQ(Stats.m_Descriptions, 2);
}

TEST(QmRankReplaySeek, SmallReversalRearmsAfterPeakButSlowJitterStaysOneVisit)
{
	SRoute Target;
	for(int i = 0; i < 200; ++i)
		Target.Add(i, 528 + (i / 6) % 12, 528);
	SSeekStats Still;
	EXPECT_EQ(Locate(Target, ERoute::WEST, 300, 400, &Still), 0);
	EXPECT_EQ(Still.m_Visits, 1);
	EXPECT_EQ(Still.m_Descriptions, 0);
	for(int i = 0; i <= 20; ++i)
		Target.Add(200 + i, 528 + i, 528);
	for(int i = 1; i <= 20; ++i)
		Target.Add(220 + i, 548 - i, 528);
	SSeekStats Reversed;
	Locate(Target, ERoute::WEST, 300, 400, &Reversed);
	EXPECT_EQ(Reversed.m_Visits, 2);
	EXPECT_EQ(Reversed.m_Alternatives, 1);
}

TEST(QmRankReplaySeek, MoreThanSixteenLoopsProtectLateAndInteriorProgress)
{
	SRoute Target;
	for(int t = 100; t <= 2200; t += 100)
		Target.Pass(t, ERoute::EAST);
	Target.Add(2400, 5000, 5000);
	SSeekStats Stats;
	EXPECT_EQ(Locate(Target, ERoute::EAST, 1100, 2400, &Stats, 1200), 2200);
	EXPECT_EQ(Stats.m_Visits, 22);
	EXPECT_LE(Stats.m_Alternatives, 16);
	EXPECT_LE(Stats.m_NeighborReads, 17 * 2 * 48);
	EXPECT_EQ(Locate(Target, ERoute::EAST, 850, 2400, nullptr, 1200), 1700);
}

TEST(QmRankReplaySeek, MisleadingLateProgressCannotDisplaceEarlyMatchingDirection)
{
	SRoute Target;
	Target.Pass(100, ERoute::EAST);
	for(int t = 200; t <= 2200; t += 100)
		Target.Pass(t, ERoute::WEST);
	EXPECT_EQ(Locate(Target, ERoute::EAST, 1100, 2400, nullptr, 1200), 100);
}

TEST(QmRankReplaySeek, NameAndGlobalSpatialWinnerAreFixedBeforeRefinement)
{
	SRoute Other;
	Other.Pass(100, ERoute::EAST);
	SRoute Winner;
	Winner.Pass(100, ERoute::WEST);
	Winner.Pass(300, ERoute::EAST);
	CSeekRegion Region(ORIGIN, 256, 256, [](int, int) { return true; });
	for(bool HasName : {false, true})
	{
		SCOPED_TRACE(HasName);
		CSeekSearch Search(Region, 2, 400, Hint(ERoute::EAST));
		const auto Keep = [](int, int, int Cp) { return Cp; };
		if(HasName)
			Search.ScanTrack(Other, Other.m_Index, Other.m_Start, 0, false, Keep);
		Search.ScanTrack(Winner, Winner.m_Index, Winner.m_Start, 4, HasName, Keep);
		Search.ScanTrack(Other, Other.m_Index, Other.m_Start, 5, HasName, Keep);
		ASSERT_EQ(Search.Best().m_Member, 4);
		EXPECT_EQ(Search.ResolveTick(Winner), 300);
		EXPECT_EQ(Search.Best().m_Tick, 100);
	}
}

TEST(QmRankReplaySeek, WrongCheckpointOrNoCheckpointHitKeepsOldChoice)
{
	SRoute Target;
	Target.Pass(100, ERoute::WEST);
	Target.Pass(300, ERoute::EAST, 4);
	CSeekRegion Region(ORIGIN, 256, 256, [](int, int) { return true; });
	for(int Wanted : {2, 9})
	{
		CSeekSearch Search(Region, Wanted, 400, Hint(ERoute::EAST));
		Search.ScanTrack(Target, Target.m_Index, Target.m_Start, 0, true, [](int, int Y, int) { return Y == 528 ? 2 : 3; });
		EXPECT_EQ(Search.ResolveTick(Target), 100);
	}
}

TEST(QmRankReplaySeek, UnknownCheckpointDoesNotReadMapForEveryFrame)
{
	SRoute Target;
	Target.Pass(100, ERoute::WEST);
	Target.Pass(300, ERoute::EAST);
	CSeekRegion Region(ORIGIN, 256, 256, [](int, int) { return true; });
	int Reads = 0;
	for(bool Enhanced : {false, true})
	{
		CSeekSearch Search(Region, -1, 400, Enhanced ? Hint(ERoute::EAST) : SSeekContext{});
		Search.ScanTrack(Target, Target.m_Index, Target.m_Start, 1, true, [&](int, int, int) { return ++Reads; });
		EXPECT_EQ(Search.ResolveTick(Target), Enhanced ? 300 : 100);
	}
	EXPECT_EQ(Reads, 0);
}

TEST(QmRankReplaySeek, UnreachableMatchingDirectionCannotOverrideReachability)
{
	SRoute Target;
	Target.Pass(100, ERoute::WEST);
	Target.Pass(300, ERoute::EAST, 16);
	for(bool BlockOrigin : {false, true})
	{
		CSeekRegion Region(ORIGIN, 256, 256, [=](int, int Y) { return !BlockOrigin && Y != 17; });
		CSeekSearch Search(Region, 2, 400, Hint(ERoute::EAST));
		Search.ScanTrack(Target, Target.m_Index, Target.m_Start, 0, true, [](int, int, int Cp) { return Cp; });
		EXPECT_EQ(Search.ResolveTick(Target), BlockOrigin ? -1 : 100);
	}
}

TEST(QmRankReplaySeek, NoNearbyVisitStillLocatesDistantRouteWithoutRefining)
{
	SRoute Target;
	Target.Pass(100, ERoute::WEST, 128);
	Target.Pass(300, ERoute::EAST, 128);
	SSeekStats Stats;
	EXPECT_EQ(Locate(Target, ERoute::EAST, 300, 400, &Stats), 100);
	EXPECT_EQ(Stats.m_Descriptions, 0);
}

TEST(QmRankReplaySeek, BrokenEdgesDoNotSupplyDirectionOrTimeEvidence)
{
	for(const auto &[Dt, Offset] : {std::pair{1, 256}, {1, 65}, {3, 97}, {11, 16}, {0, 16}, {-1, 16}})
	{
		SCOPED_TRACE(Dt);
		SCOPED_TRACE(Offset);
		SRoute Source;
		Source.Add(100, 528, 528);
		Source.Add(100 + Dt, 528 + Offset, 528);
		const auto Context = CaptureSeekContext(Source, 0, Source.m_Start, 100, 400, ORIGIN);
		EXPECT_FALSE(Context.m_aSides[1][0]);
		EXPECT_FALSE(Context.m_Progress);
	}
}

TEST(QmRankReplaySeek, SparseNinjaSpeedAndUTurnKeepSeparateIncomingAndOutgoingVectors)
{
	SRoute Source;
	Source.Add(97, 448, 528);
	Source.Add(100, 528, 528);
	Source.Add(101, 464, 528);
	const auto Context = CaptureSeekContext(Source, 1, Source.m_Start, 100, 400, ORIGIN);
	ASSERT_TRUE(Context.m_aSides[0][0]);
	ASSERT_TRUE(Context.m_aSides[1][0]);
	EXPECT_EQ(*Context.m_aSides[0][0], vec2(1, 0));
	EXPECT_EQ(*Context.m_aSides[1][0], vec2(-1, 0));
	EXPECT_FALSE(Context.m_aSides[0][2]);
}

TEST(QmRankReplaySeek, SourceOutsideCoverageOrDetachedFromCameraDisablesHint)
{
	SRoute Source;
	Source.Pass(100, ERoute::EAST);
	Source.Pass(300, ERoute::EAST);
	const auto Capture = [&](int Tick, vec2 Pos) {
		return CaptureSource(Source, Source.m_Index, Source.m_Start, Tick, 400, Pos, [](int, int, int Cp) { return Cp; }).m_Context;
	};
	EXPECT_FALSE(Capture(0, {400, 528}).m_Valid);
	EXPECT_FALSE(Capture(200, {656, 528}).m_Valid);
	EXPECT_FALSE(Capture(320, {656, 528}).m_Valid);
	EXPECT_FALSE(Capture(100, {700, 528}).m_Valid);
	EXPECT_FALSE(Capture(100, {std::numeric_limits<float>::quiet_NaN(), 528}).m_Valid);
	EXPECT_TRUE(Capture(100, {520, 528}).m_Valid);
}

TEST(QmRankReplaySeek, StaticTracksWithoutProgressKeepTheFirstSample)
{
	SRoute Target;
	for(int t = 0; t < 200; ++t)
		Target.Add(t, 528, 528);
	const auto Context = CaptureSeekContext(Target, 0, Target.m_Start, 0, 0, ORIGIN);
	ASSERT_FALSE(Context.m_Progress);
	CSeekRegion Region(ORIGIN, 256, 256, [](int, int) { return true; });
	CSeekSearch Search(Region, 2, 200, Context);
	Search.ScanTrack(Target, Target.m_Index, Target.m_Start, 0, true, [](int, int, int Cp) { return Cp; });
	EXPECT_EQ(Search.ResolveTick(Target), 0);
}

TEST(QmRankReplaySeek, ComparisonsNeverExtendTheOldSpatialWindowThroughAnIntermediatePass)
{
	SRoute Target;
	Target.Pass(60, ERoute::WEST);
	Target.Pass(200, ERoute::DOWN_TURN, 12);
	Target.Pass(300, ERoute::EAST, 20);
	EXPECT_EQ(Locate(Target, ERoute::EAST), 200);
}

TEST(QmRankReplaySeek, SparseSourceBetweenSamplesUsesClickTimeAndShortArcInterpolation)
{
	SRoute Source;
	Source.Add(98, 508, 528);
	Source.Add(101, 548, 528);
	Source.Add(105, 600, 528);
	const auto Click = CaptureSource(Source, Source.m_Index, Source.m_Start, 100, 400, ORIGIN, [](int, int, int Cp) { return Cp; });
	ASSERT_TRUE(Click.m_Context.m_Valid);
	EXPECT_EQ(Click.m_Context.m_Progress, 0.25);
	ASSERT_TRUE(Click.m_Context.m_aSides[1][0]);
	EXPECT_EQ(*Click.m_Context.m_aSides[1][0], vec2(1, 0));
	EXPECT_FALSE(Click.m_Context.m_aSides[0][0]);
}

TEST(QmRankReplaySeek, LaterJumpPastTwoReliableScalesKeepsTimeForIdenticalReturns)
{
	SRoute Track;
	Track.Pass(80, ERoute::WEST);
	Track.Pass(120, ERoute::EAST);
	Track.Pass(170, ERoute::WEST);
	for(int d = -16; d <= 15; ++d)
		Track.Add(210 + d, 528 + d * 8, 528);
	for(int t = 226; t < 244; ++t)
		Track.Add(t, 654, 528);
	Track.Add(244, 654, 656);

	const auto Keep = [](int, int, int Cp) { return Cp; };
	const auto Source = CaptureSource(Track, Track.m_Index, Track.m_Start, 210, 592, ORIGIN, Keep);
	CSeekRegion Region(ORIGIN, 256, 256, [](int, int) { return true; });
	CSeekSearch Search(Region, 2, 592, Source.m_Context);
	Search.ScanTrack(Track, Track.m_Index, Track.m_Start, 0, true, Keep);
	EXPECT_EQ(Search.ResolveTick(Track), 210);
}
