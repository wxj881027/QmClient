#include <game/client/components/qmclient/ghost_manual.h>
#include <game/client/components/qmclient/online_replay_player.h>
#include <game/client/components/qmclient/rank_replay_seek.h>

#include <gtest/gtest.h>

#include <array>
#include <initializer_list>
#include <limits>

namespace
{
	using namespace qmclient::rank_ghost;
	constexpr vec2 ORIGIN(528, 528);

	// 用几格独立的主层、前景 CP 和起点作为地图输入。
	struct SMap
	{
		int GetWidth() const { return 256; }
		int GetHeight() const { return 256; }
		bool GameLayer() const { return true; }
		int IsTimeCheckpoint(int Index) const { return Index % 256 == 155 ? 2 : -1; }
		int IsFrontTimeCheckpoint(int Index) const { return Index % 256 == 20 ? 3 : -1; }
		int GetTileIndex(int Index) const { return Index % 256 == 21 ? TILE_START : TILE_AIR; }
		int GetFrontTileIndex(int Index) const { return Index % 256 == 22 ? TILE_START : TILE_AIR; }
	};

	int MapCheckpoint(int X, int Y, int Previous)
	{
		return CheckpointAt(SMap{}, X, Y, Previous);
	}

	int KeepCheckpoint(int, int, int Previous)
	{
		return Previous;
	}

	struct SRouteTrack
	{
		struct SPoint
		{
			int m_Tick;
			int m_X;
			int m_Y;
		};
		qm_ghost_path::CChunkedPath<SPoint> m_Path{31};
		int m_StartTick = 57000;
		CTrackIndex m_Index;
		void Add(int Tick, int X, int Y = 528, int Previous = 2)
		{
			m_Index.Append(m_Path.Size(), X, Y, Previous);
			ASSERT_TRUE(m_Path.Add({m_StartTick + Tick, X, Y}));
		}
		void Pass(int Center, int Direction)
		{
			for(int d = -16; d <= 16; ++d)
				Add(Center + d, 528 + 8 * Direction * d);
		}
		SSeekSource Capture(int Tick, int Duration) const
		{
			return CaptureSource(m_Path, m_Index, m_StartTick, Tick, Duration, ORIGIN, KeepCheckpoint);
		}
	};

	SSeekContext East(int Tick = 300, int Duration = 400)
	{
		SRouteTrack Source;
		Source.m_StartTick = 10000;
		Source.Pass(Tick, 1);
		return Source.Capture(Tick, Duration).m_Context;
	}

	CSeekRegion OpenRegion()
	{
		return CSeekRegion(ORIGIN, 256, 256, [](int, int) { return true; });
	}

	struct SFrame
	{
		int m_Tick;
		int m_AttackTick;
	};
	struct STrack
	{
		qm_ghost_path::CChunkedPath<SFrame> m_Path;
		int m_StartTick = 0;
	};
	class QmGhostManualPath : public ::testing::Test
	{
	protected:
		std::array<STrack, 2> m_aTracks;
		qm_ghost_manual::CPlan<2> m_Plan;
		void Fill(int Slot, int Start, std::initializer_list<int> Ticks)
		{
			m_aTracks[Slot].m_StartTick = Start;
			for(int Tick : Ticks)
				ASSERT_TRUE(m_aTracks[Slot].m_Path.Add({Tick}));
			ASSERT_TRUE(qm_ghost_timeline::Prepare(m_aTracks[Slot].m_Path, true, m_aTracks[Slot].m_StartTick));
		}
		bool Prepare(int First)
		{
			return m_Plan.Prepare({0, 1}, [this](int Slot) { return &m_aTracks[Slot]; }, First);
		}
	};
}

TEST_F(QmGhostManualPath, SparsePrimaryStepsWithinTheLongestMemberTimeline)
{
	ASSERT_NO_FATAL_FAILURE(Fill(0, 100, {100, 110, 130}));
	ASSERT_NO_FATAL_FAILURE(Fill(1, 200, {200, 260}));
	ASSERT_TRUE(Prepare(1000));
	COnlineReplayClock Clock;
	Clock.Start(5.0, m_Plan.m_Range.Duration(), 50);
	Clock.Seek(10, 5.0);
	Clock.SetPlaying(false, 5.0);
	const int Next = OnlineReplayAdjacentTick(m_Plan.m_vSampleTicks, Clock.Tick(5.0), IDemoPlayer::TICK_NEXT);
	EXPECT_EQ(Next, 30);
	EXPECT_EQ(m_Plan.m_Range.ToAbsolute(Next), 1030);
	Clock.Seek(m_Plan.m_Range.ToRelative(1060), 5.0);
	EXPECT_EQ(Clock.Tick(5.0), 60);
}

TEST_F(QmGhostManualPath, PrerollAdjacentSampleClampsToSourceStartWithoutRebasingMarkers)
{
	ASSERT_NO_FATAL_FAILURE(Fill(0, 100, {90, 100, 120}));
	ASSERT_TRUE(Prepare(500));
	const int Previous = OnlineReplayAdjacentTick(m_Plan.m_vSampleTicks, 0, IDemoPlayer::TICK_PREVIOUS);
	EXPECT_EQ(Previous, -10);
	EXPECT_EQ(m_Plan.m_Range.ToAbsolute(Previous), 500);
	EXPECT_EQ(m_Plan.m_Range.ToRelative(510), 10);
}

TEST_F(QmGhostManualPath, TwoRealSparseRecordsCanReachTheLargestAbsoluteTick)
{
	const int Duration = std::numeric_limits<int>::max() - 100;
	ASSERT_NO_FATAL_FAILURE(Fill(0, 0, {0, Duration}));
	ASSERT_TRUE(Prepare(100));
	COnlineReplayClock Clock;
	Clock.Start(0.0, m_Plan.m_Range.Duration(), 50);
	Clock.Seek(m_Plan.m_Range.ToRelative(std::numeric_limits<int>::max()), 0.0);
	EXPECT_EQ(Clock.Tick(0.0), Duration);
	EXPECT_EQ(m_Plan.m_Range.ToAbsolute(Clock.Tick(0.0)), std::numeric_limits<int>::max());
}

TEST_F(QmGhostManualPath, UnrepresentableMetadataDoesNotReplaceThePreviousRealTrackPlan)
{
	ASSERT_NO_FATAL_FAILURE(Fill(0, 0, {0, 10}));
	ASSERT_TRUE(Prepare(100));
	const int *pOldSamples = m_Plan.m_vSampleTicks.data();
	ASSERT_NO_FATAL_FAILURE(Fill(1, 0, {0, std::numeric_limits<int>::max()}));
	EXPECT_FALSE(Prepare(1));
	EXPECT_EQ(m_Plan.m_vSampleTicks.data(), pOldSamples);
	EXPECT_EQ(m_Plan.m_Range.First(), 100);
	EXPECT_EQ(m_Plan.m_Range.Last(), 110);
	EXPECT_EQ(m_aTracks[1].m_Path.Get(1)->m_Tick, std::numeric_limits<int>::max());
}

TEST_F(QmGhostManualPath, ClickSnapshotOutlivesUnloadedTrackAndUsesEachTeamsLongestDuration)
{
	const auto Region = OpenRegion();
	for(bool Playing : {false, true})
	{
		SCOPED_TRACE(Playing);
		SSeekSource Source;
		{
			SRouteTrack A;
			A.m_StartTick = 10000;
			A.Pass(300, 1);
			SRouteTrack Teammate;
			Teammate.Add(400, 5000);
			qm_ghost_manual::CPlan<2> Plan;
			ASSERT_TRUE(Plan.Prepare({0, 1}, [&](int Slot) { return Slot ? &Teammate : &A; }, 1000));
			COnlineReplayClock Clock;
			Clock.Start(0, Plan.m_Range.Duration(), 50);
			Clock.SetSpeed(2, 0);
			Clock.Seek(300, 0);
			Clock.SetPlaying(Playing, 0);
			Source = A.Capture(Clock.Tick(0), Plan.m_Range.Duration());
			EXPECT_EQ(Clock.Tick(1), Playing ? 400 : 300);
			EXPECT_FALSE(A.Capture(350, Plan.m_Range.Duration()).m_Context.m_Valid);
		}
		ASSERT_EQ(Source.m_Context.m_Progress, 0.75);
		SRouteTrack B;
		B.Pass(200, 1);
		B.Pass(600, 1);
		SRouteTrack Longer;
		Longer.Add(800, 5000);
		qm_ghost_manual::CPlan<2> Plan;
		ASSERT_TRUE(Plan.Prepare({0, 1}, [&](int Slot) { return Slot ? &B : &Longer; }, 7000));
		CSeekSearch Search(Region, Source.m_Checkpoint, Plan.m_Range.Duration(), Source.m_Context);
		Search.ScanTrack(B.m_Path, B.m_Index, B.m_StartTick, 1, true, KeepCheckpoint);
		EXPECT_EQ(Search.Best().m_Member, 1);
		EXPECT_EQ(Search.ResolveTick(B.m_Path), 600);
	}
}

TEST_F(QmGhostManualPath, RepeatedReturnAcrossBlockBoundaryKeepsOneVisitAndBothSides)
{
	const auto Region = OpenRegion();
	for(int Frame : {127, 128})
	{
		SCOPED_TRACE(Frame);
		SRouteTrack Target;
		Target.Pass(100, -1);
		while(Target.m_Path.Size() < Frame - 16)
			Target.Add(100 + Target.m_Path.Size(), 5000);
		Target.Pass(300, 1);
		ASSERT_EQ(Target.m_Path.Get(Frame)->m_Tick, 57300);
		SSeekStats Stats;
		CSeekSearch Search(Region, 2, 400, East(100), &Stats);
		Search.ScanTrack(Target.m_Path, Target.m_Index, Target.m_StartTick, 0, true, KeepCheckpoint);
		EXPECT_EQ(Search.ResolveTick(Target.m_Path), 300);
		EXPECT_EQ(Stats.m_Visits, 2);
		EXPECT_EQ(Stats.m_Alternatives, 1);
		EXPECT_EQ(Stats.m_NeighborReads, 64);
	}
}

TEST_F(QmGhostManualPath, BlockEntryPrecedesCurrentFrameFrontCheckpointAndStartReset)
{
	const auto Region = OpenRegion();
	for(const auto &[Tile, Expected] : {std::pair{16, 2}, {20, 3}, {21, -1}, {22, -1}})
	{
		SCOPED_TRACE(Tile);
		SRouteTrack Target;
		for(int i = 0; i < 127; ++i)
			Target.Add(i, 5000, 5000, -1);
		Target.Add(127, 155 * 32, 5000, -1);
		const auto Before = CaptureSource(Target.m_Path, Target.m_Index, Target.m_StartTick, 127, 400, std::nullopt, MapCheckpoint);
		ASSERT_EQ(Before.m_Checkpoint, 2);
		EXPECT_FALSE(Before.m_Context.m_Valid);
		Target.Add(128, Tile * 32 + 16, 528, Before.m_Checkpoint);
		Target.Add(129, 528);
		Target.Add(130, 155 * 32);
		Target.Add(131, 536);
		const auto At = CaptureSource(Target.m_Path, Target.m_Index, Target.m_StartTick, 128, 400, std::nullopt, MapCheckpoint);
		EXPECT_EQ(At.m_Checkpoint, Expected);
		SSeekStats Stats;
		CSeekSearch Search(Region, 2, 400, East(), &Stats);
		Search.ScanTrack(Target.m_Path, Target.m_Index, Target.m_StartTick, 0, true, MapCheckpoint);
		EXPECT_EQ(Search.ResolveTick(Target.m_Path), Expected == 2 ? 128 : 131);
		EXPECT_EQ(Stats.m_Expanded, 1);
	}
}

TEST_F(QmGhostManualPath, SameTickAdvancesCheckpointButOnlyLastPositionCanBeSought)
{
	const auto Region = OpenRegion();
	SRouteTrack Target;
	Target.Add(100, 528);
	Target.Add(100, 20 * 32);
	Target.Add(100, 550);
	Target.Pass(300, 1);
	const auto Source = CaptureSource(Target.m_Path, Target.m_Index, Target.m_StartTick, 100, 400, vec2(550, 528), MapCheckpoint);
	EXPECT_EQ(Source.m_Checkpoint, 3);
	EXPECT_FALSE(Source.m_Context.m_aSides[0][0]);
	ASSERT_EQ(qm_ghost_manual::SeekIndex(Target.m_Path, 57100), 2);
	CSeekSearch Search(Region, -1, 400, East());
	Search.ScanTrack(Target.m_Path, Target.m_Index, Target.m_StartTick, 0, true, MapCheckpoint);
	EXPECT_EQ(Search.ResolveTick(Target.m_Path), 100);

	SRouteTrack Duplicate;
	Duplicate.Pass(100, -1);
	Duplicate.Add(299, 520);
	Duplicate.Add(300, 528);
	Duplicate.Add(300, 900);
	Duplicate.Add(301, 536);
	CSeekSearch Other(Region, 2, 400, East());
	Other.ScanTrack(Duplicate.m_Path, Duplicate.m_Index, Duplicate.m_StartTick, 0, true, KeepCheckpoint);
	EXPECT_EQ(Other.ResolveTick(Duplicate.m_Path), 100);
}

TEST_F(QmGhostManualPath, EmptySingleFrameAndNegativePrerollDoNotInventMotionOrProgress)
{
	const auto Region = OpenRegion();
	SRouteTrack Target;
	EXPECT_FALSE(Target.Capture(0, 400).m_Context.m_Valid);
	CSeekSearch Empty(Region, 2, 400, East());
	Empty.ScanTrack(Target.m_Path, Target.m_Index, Target.m_StartTick, 0, true, KeepCheckpoint);
	EXPECT_EQ(Empty.ResolveTick(Target.m_Path), -1);
	Target.Add(-1, 528);
	EXPECT_FALSE(Target.Capture(0, 400).m_Context.m_Valid);
	Target.Pass(300, 1);
	CSeekSearch Search(Region, 2, 400, East());
	Search.ScanTrack(Target.m_Path, Target.m_Index, Target.m_StartTick, 0, true, KeepCheckpoint);
	EXPECT_EQ(Search.ResolveTick(Target.m_Path), 0);
	SRouteTrack Single;
	Single.Add(0, 528);
	EXPECT_FALSE(Single.Capture(0, 0).m_Context.m_Progress);
	EXPECT_FALSE(Single.Capture(0, 400).m_Context.m_Progress);
	EXPECT_FALSE(Single.Capture(1, 400).m_Context.m_Valid);
}

TEST_F(QmGhostManualPath, ExtremeCoordinatesAndTicksDoNotBridgeDiscontinuity)
{
	const int Min = std::numeric_limits<int>::min();
	const int Max = std::numeric_limits<int>::max();
	SRouteTrack Target;
	Target.m_StartTick = 0;
	Target.Add(Min, Min, Max);
	Target.Add(0, 528);
	Target.Add(Max, 528);
	const auto Source = Target.Capture(0, Max);
	EXPECT_FALSE(Source.m_Context.m_Progress);
	EXPECT_FALSE(Source.m_Context.m_aSides[0][0]);
	EXPECT_FALSE(Source.m_Context.m_aSides[1][0]);
	const auto Region = OpenRegion();
	CSeekSearch Search(Region, 2, Max, East());
	Search.ScanTrack(Target.m_Path, Target.m_Index, Target.m_StartTick, 0, true, KeepCheckpoint);
	EXPECT_EQ(Search.ResolveTick(Target.m_Path), 0);
	Target.m_StartTick = Max;
	EXPECT_FALSE(Target.Capture(Max, Max).m_Context.m_Valid);
}

TEST_F(QmGhostManualPath, IndexSkipsOneThousandBlocksAndOnlyDescribesTwoRepresentatives)
{
	SRouteTrack Target;
	for(int i = 0; i < 128000; ++i)
		Target.Add(i, 5000, 5000);
	Target.Pass(129000, -1);
	Target.Pass(150000, 1);
	const auto Region = OpenRegion();
	SSeekStats Stats;
	CSeekSearch Search(Region, 2, 160000, East(), &Stats);
	Search.ScanTrack(Target.m_Path, Target.m_Index, Target.m_StartTick, 0, true, KeepCheckpoint);
	EXPECT_EQ(Search.ResolveTick(Target.m_Path), 150000);
	EXPECT_EQ(Stats.m_Blocks, 1001);
	EXPECT_EQ(Stats.m_Expanded, 1);
	EXPECT_EQ(Stats.m_Frames, 66);
	EXPECT_EQ(Stats.m_Visits, 2);
	EXPECT_EQ(Stats.m_Alternatives, 1);
	EXPECT_EQ(Stats.m_Descriptions, 2);
	EXPECT_EQ(Stats.m_SeekChecks, 2);
	EXPECT_EQ(Stats.m_NeighborReads, 64);
}

TEST_F(QmGhostManualPath, IndexedAndUnfilteredScansAgreeAcrossDeterministicLayouts)
{
	const auto Region = OpenRegion();
	for(int Seed = 0; Seed < 12; ++Seed)
	{
		SCOPED_TRACE(Seed);
		SRouteTrack Target;
		for(int t = 0; t < 4096; ++t)
		{
			const int Phase = (t + Seed * 17) % 421;
			if(Phase < 33)
				Target.Add(t, 528 + (Phase - 16) * ((t / 421 + Seed) % 2 ? 8 : -8), 528 + t / 842);
			else
				Target.Add(t, 5000, 5000);
		}
		for(bool Enhanced : {false, true})
		{
			SCOPED_TRACE(Enhanced);
			const auto Context = Enhanced ? East() : SSeekContext{};
			CSeekSearch Indexed(Region, 2, 4096, Context);
			CSeekSearch Full(Region, 2, 4096, Context);
			Indexed.ScanTrack(Target.m_Path, Target.m_Index, Target.m_StartTick, 1, true, KeepCheckpoint);
			Full.ScanTrack(Target.m_Path, Target.m_Index, Target.m_StartTick, 1, true, KeepCheckpoint, false);
			EXPECT_EQ(Indexed.Best().m_Score, Full.Best().m_Score);
			EXPECT_EQ(Indexed.Best().m_Member, Full.Best().m_Member);
			EXPECT_EQ(Indexed.Best().m_Tick, Full.Best().m_Tick);
			EXPECT_EQ(Indexed.ResolveTick(Target.m_Path), Full.ResolveTick(Target.m_Path));
			if(!Enhanced)
				EXPECT_EQ(Indexed.ResolveTick(Target.m_Path), Indexed.Best().m_Tick);
		}
	}
}

TEST_F(QmGhostManualPath, SwitchBackUsesOnlyTheNewClickAndAllowsRetryAfterMissingTarget)
{
	SRouteTrack A;
	A.m_StartTick = 10000;
	A.Pass(100, -1);
	A.Pass(300, 1);
	SRouteTrack B;
	B.Pass(100, 1);
	B.Pass(300, -1);
	const auto Region = OpenRegion();
	const auto Switch = [&](const SRouteTrack &From, int Click, const SRouteTrack &To) {
		const auto Snapshot = From.Capture(Click, 400);
		CSeekSearch Search(Region, Snapshot.m_Checkpoint, 400, Snapshot.m_Context);
		Search.ScanTrack(To.m_Path, To.m_Index, To.m_StartTick, 0, true, KeepCheckpoint);
		return Search.ResolveTick(To.m_Path);
	};
	EXPECT_EQ(Switch(A, 300, B), 100);
	EXPECT_EQ(Switch(B, 100, A), 300);
	EXPECT_EQ(Switch(A, 300, SRouteTrack{}), -1);
	EXPECT_EQ(Switch(A, 100, B), 300);
	EXPECT_EQ(Switch(B, 300, A), 100);
}
