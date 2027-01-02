#include <game/client/client_scene.h>
#include <game/client/components/qmclient/prediction_smoothing_samples.h>
#include <game/client/prediction/player_motion.h>

#include <gtest/gtest.h>

#include <vector>

TEST(QmPredictionSmoothing, CapturesOnlyRemoteSurvivorsInOriginalOrderBeforePrediction)
{
	const int Last = MAX_CLIENTS - 1;
	CClientIdSet Characters, LastActive;
	for(int Id : {0, 1, 3, Last})
		Characters.insert(Id);
	for(int Id : {0, 2, 3, Last})
		LastActive.insert(Id);

	std::vector<int> vReads;
	vec2 Offset(1.5f, -0.25f);
	SQmPredictionSmoothingSample aSamples[MAX_CLIENTS];
	const auto Samples = QmCapturePredictionSmoothing(Characters, LastActive, 3, [&](int Id) {
		vReads.push_back(Id);
		return Offset + vec2(Id, Id); }, aSamples);

	Offset = vec2(99, 99);
	EXPECT_EQ(vReads, (std::vector<int>{0, Last}));
	ASSERT_EQ(Samples.size(), 2u);
	EXPECT_EQ(Samples[0].m_ClientId, 0);
	EXPECT_EQ(Samples[0].m_BeforeRender, vec2(1.5f, -0.25f));
	EXPECT_EQ(Samples[1].m_ClientId, Last);
	EXPECT_EQ(Samples[1].m_BeforeRender, vec2(Last + 1.5f, Last - 0.25f));
}

TEST(QmPredictionSmoothing, ReusedStorageDoesNotExposePreviousPlayers)
{
	auto Characters = CClientIdSet::All();
	const auto LastActive = CClientIdSet::All();
	SQmPredictionSmoothingSample aSamples[MAX_CLIENTS];
	const auto PositionOf = [](int Id) { return vec2(Id, -Id); };
	const auto Full = QmCapturePredictionSmoothing(Characters, LastActive, 0, PositionOf, aSamples);
	ASSERT_EQ(Full.size(), MAX_CLIENTS - 1u);
	EXPECT_EQ(Full.front().m_ClientId, 1);
	EXPECT_EQ(Full.back().m_ClientId, MAX_CLIENTS - 1);

	Characters.clear();
	const auto Empty = QmCapturePredictionSmoothing(Characters, LastActive, 0, PositionOf, aSamples);
	EXPECT_TRUE(Empty.empty());
}

TEST(QmPredictionSmoothing, LocalSwapAndNewSlotsOnlyCompareExistingPeers)
{
	CClientScene::CIds Previous, Current;
	for(int Id : {0, 63, 64, MAX_CLIENTS - 1})
		Previous.Add(Id);
	for(int Id : {0, 1, 63, 64})
		Current.Add(Id);
	CPlayerMotion Motion;
	Motion.Publish(Previous, true, [](int Id) { return vec2(Id, 1); });

	const auto Ordinary = QmSmoothingPeers(Current.Members(), Motion.Active(), 0);
	EXPECT_TRUE(Ordinary.contains(64));
	const auto Main = QmSmoothingPeers(Current.Members(), Motion.Active(), 0, 64);
	const auto Dummy = QmSmoothingPeers(Current.Members(), Motion.Active(), 64, 0);
	EXPECT_EQ(Main, Dummy);
	ASSERT_FALSE(Main.empty());
	EXPECT_TRUE(Main.contains(63));
	EXPECT_FALSE(Main.contains(0));
	EXPECT_FALSE(Main.contains(64));
	EXPECT_FALSE(Main.contains(1));
	EXPECT_FALSE(Main.contains(MAX_CLIENTS - 1));

	// 其他队伍的角色可见，但对照世界没有对应角色。重新瞄准不会让新加入者提前参与比较。
	auto Readers = Main;
	CClientIdSet Registered;
	Registered.insert(0);
	Registered.insert(64);
	Readers &= Registered;
	EXPECT_TRUE(Readers.empty());
	Motion.Publish(Current, false, [](int Id) { return vec2(Id, 2); });
	EXPECT_EQ(QmSmoothingPeers(Current.Members(), Motion.Active(), 0, 64), Main);
	Motion.Reset(63);
	EXPECT_TRUE(QmSmoothingPeers(Current.Members(), Motion.Active(), 0, 64).empty());
	Motion.Publish(Current, true, [](int Id) { return vec2(Id, 3); });
	EXPECT_TRUE(QmSmoothingPeers(Current.Members(), Motion.Active(), 0, 64).contains(1));
}

TEST(QmPredictionSmoothing, MotionCrossesRingBoundaryAndCountsStationarySamples)
{
	CPositionTrack Track;
	Track.Reset(vec2(0, 0));
	Track.Record(197, vec2(0, 0));
	Track.Record(198, vec2(3, 0));
	Track.Record(199, vec2(3, 0));
	Track.Record(200, vec2(3, 4));
	Track.Record(202, vec2(-5, 10));
	CPositionTrack::SMotion Motion;
	ASSERT_TRUE(Track.Motion(200, 202, Motion));
	EXPECT_EQ(Motion.m_Distance, 7.0f);
	EXPECT_FLOAT_EQ(Motion.m_Direction.x, 0.6f);
	EXPECT_FLOAT_EQ(Motion.m_Direction.y, 0.8f);
	EXPECT_FLOAT_EQ(Motion.m_Variance, (0.8f + 1.0f + 0.4f) / 3.0f);
	EXPECT_EQ(Motion.m_Min, vec2(-5, 0));
	EXPECT_EQ(Motion.m_Max, vec2(3, 10));
}

TEST(QmPredictionSmoothing, OverwriteAndResetNeverJoinDifferentTicks)
{
	CPositionTrack Track;
	Track.Reset(vec2(5, 5));
	CPositionTrack::SMotion Motion;
	EXPECT_FALSE(Track.Motion(0, 1, Motion));
	Track.Record(1, vec2(10, 5));
	ASSERT_TRUE(Track.Motion(1, 1, Motion));
	Track.Record(200, vec2(10, 15));
	EXPECT_FALSE(Track.Motion(1, 1, Motion));
	EXPECT_FALSE(Track.Motion(200, 201, Motion));
	Track.Reset(vec2(7, 7));
	EXPECT_EQ(Track.At(-1).m_Pos, vec2(7, 7));
	EXPECT_EQ(Track.At(1).m_Tick, 0);
}

TEST(QmPredictionSmoothing, InterpolationRejectsStaleRingSlotEvenInsidePredictionWindow)
{
	CPositionTrack Track;
	const vec2 Fallback(4, 6);
	Track.Record(1, vec2(0, 0));
	Track.Record(200, vec2(7, 10));
	EXPECT_EQ(QmSampleTrack(Track, 201, 0.5f, 200, 202, Fallback), Fallback);
	// 即使回退坐标碰巧等于历史插值，也不能把丢失端点的请求时刻记作真实时刻。
	EXPECT_FALSE(QmTrackPosition(Track, 201, 0.5f, 200, 202));
	Track.Record(201, vec2(9, 12));
	EXPECT_EQ(QmSampleTrack(Track, 201, 0.5f, 200, 202, Fallback), vec2(8, 11));
	EXPECT_EQ(QmTrackPosition(Track, 201, 0.5f, 200, 202), vec2(8, 11));
	EXPECT_EQ(QmSampleTrack(Track, 201, 0.5f, 201, 202, Fallback), Fallback);
	EXPECT_EQ(QmSampleTrack(Track, 201, 0.5f, 200, 200, Fallback), Fallback);
}

TEST(PlayerMotion, SharedIntervalFollowsTheViewClockAcrossTwoTickSnapshots)
{
	const auto At = [](float Elapsed) {
		return CPlayerMotion::SComparison::Sample(101, Elapsed, 105, 50, 30, 150, false, true);
	};
	EXPECT_EQ(At(0.0f).m_Start, 102);
	EXPECT_EQ(At(0.98f).m_Start, 102);
	EXPECT_EQ(At(1.0f).m_Start, 103);
	EXPECT_EQ(At(2.8f).m_Start, 104);
	EXPECT_EQ(At(6.4f).m_Start, 105);
	EXPECT_EQ(At(2.8f).m_Start, 104);
}

TEST(PlayerMotion, FirstPredictionStartsAtThePublishedPositionAndSlotReuseClearsIt)
{
	CPlayerMotion Motion;
	CClientScene::CIds Active;
	Active.Add(0);
	Active.Add(5);
	Motion.Publish(Active, true, [](int Id) { return vec2(Id * 20.0f, 10.0f); });
	Motion.Record(5, 8, {70, 10});
	Motion.Record(5, 9, {80, 10});
	Motion.Record(5, 10, {90, 10});
	Motion.Record(5, 11, {100, 10});
	Motion.Record(5, 12, {110, 10});
	const auto Time = CPlayerMotion::SComparison::Sample(9, 0.7f, 12, 50, 0, 150, true, true);
	Motion.BeginComparison();
	Motion.Compare(5, Time, {110, 10}, {60, 10});
	ASSERT_TRUE(Motion.Filtered(5));
	EXPECT_EQ(Motion.Position(5, 0.0f), vec2(100, 10));
	EXPECT_EQ(Motion.Position(5, 1.0f), vec2(110, 10));
	Motion.Reset(5, {7, 3});
	EXPECT_FALSE(Motion.Filtered(5));
	EXPECT_FALSE(Motion.Active().contains(5));
	EXPECT_EQ(Motion.Position(5, 0.0f), vec2(7, 3));
	EXPECT_EQ(Motion.Track(5).At(10).m_Tick, 0);
}

TEST(PlayerMotion, ReaimDoesNotAdvanceReferenceOrApplyTheSameSnapshotTwice)
{
	CPlayerMotion Motion;
	CClientScene::CIds Actors;
	Actors.Add(3);
	int Samples = 0;
	Motion.Publish(Actors, true, [&](int) { ++Samples; return vec2(90, 15); });
	Motion.Publish(Actors, false, [&](int) { ++Samples; return vec2(100, 15); });
	EXPECT_EQ(Samples, 1);
	ASSERT_TRUE(Motion.NeedsCorrection(1));
	const int64_t Now = 2000000000;
	const auto Correction = CPlayerMotion::SCorrection::Sample(Now, 100);
	Motion.Correct(3, Correction, {100, 15}, {90, 15}, {99, 15}, {90, 15}, {99, 15});
	Motion.FinishCorrection(1);
	EXPECT_FALSE(Motion.NeedsCorrection(1));
	EXPECT_TRUE(Motion.NeedsCorrection(2));
	EXPECT_FLOAT_EQ(Motion.AxisProgress(3, 0, Now), 0.0f);
	EXPECT_FLOAT_EQ(Motion.AxisProgress(3, 0, Now + Correction.m_Duration), 1.0f);
	Motion.Reset(3);
	EXPECT_FLOAT_EQ(Motion.AxisProgress(3, 0, Now), 1.0f);
	Motion.Correct(3, CPlayerMotion::SCorrection::Sample(Now, 0), {0, 0}, {0, 0}, {0, 0}, {0, 0}, {0, 0});
	EXPECT_FLOAT_EQ(Motion.AxisProgress(3, 0, Now), 1.0f);
}

namespace
{
	struct SMotionCore
	{
		vec2 m_Pos;
		int m_Hook;
		void Write(CNetObj_CharacterCore *pOut) const
		{
			pOut->m_X = static_cast<int>(m_Pos.x);
			pOut->m_HookX = m_Hook;
		}
	};
}

TEST(PlayerMotion, ReappearingCharacterNeverJoinsOldPredictedPositionsOrHooksToItsFirstSnapshot)
{
	CPlayerMotion Motion;
	Motion.EnablePoseHistory(true);
	CClientIdSet Present;
	Present.insert(63);
	Present.insert(64);
	CClientScene::CIds Both;
	Both.Add(63);
	Both.Add(64);
	Motion.Publish(Both, true, [](int Id) { return vec2(Id, 8); });
	for(int Tick : {99, 100, 101, 102})
		for(int Id : Both)
			Motion.RecordCore(Id, Tick, SMotionCore{vec2(Id, 8), 100 + Id});
	ASSERT_TRUE(Motion.Pose(64, 101, 0.5f, 99, 102));

	Motion.BeginAppearance(64);
	EXPECT_FALSE(Motion.Active().contains(64));
	EXPECT_TRUE(Motion.Active().contains(63));
	EXPECT_FALSE(Motion.Pose(64, 101, 0.5f, 99, 102));
	const SMotionCore Spawn{vec2(180, 260), 300};
	int Reads = 0;
	const auto Read = [&](int Id) {
		EXPECT_EQ(Id, 64);
		++Reads;
		return &Spawn;
	};
	Present.erase(64);
	Motion.AcceptAppearances(Present, 100, Read);
	EXPECT_EQ(Reads, 0);

	// 更新快照前旧世界仍会推进，甚至可能在相同 tick 留下完整的旧端点。
	Motion.RecordCore(64, 101, SMotionCore{vec2(12, 10), 44});
	Present.insert(64);
	Motion.AcceptAppearances(Present, 101, Read);
	EXPECT_EQ(Reads, 1);
	EXPECT_FALSE(Motion.Pose(64, 101, 0.5f, 99, 102));
	EXPECT_FALSE(Motion.Pose(64, 102, 0.5f, 99, 102));
	EXPECT_EQ(Motion.Track(64).At(101).m_Pos, Spawn.m_Pos);
	EXPECT_EQ(Motion.Track(64).At(102).m_Tick, 0);
	EXPECT_TRUE(Motion.Pose(63, 101, 0.5f, 99, 102));

	Motion.RecordCore(64, 102, SMotionCore{vec2(182, 268), 303});
	Motion.AcceptAppearances(Present, 102, Read);
	EXPECT_EQ(Reads, 1);
	const auto Pair = Motion.Pose(64, 102, 0.25f, 99, 102);
	ASSERT_TRUE(Pair);
	EXPECT_EQ(Pair.m_pPrev->m_HookX, 300);
	EXPECT_EQ(Pair.m_pCur->m_HookX, 303);
	EXPECT_EQ(QmSampleTrack(Motion.Track(64), 102, 0.25f, 99, 102, vec2(0, 0)), vec2(180.5f, 262));
}

TEST(PlayerMotion, FullResetCancelsPendingAppearanceAndUnpredictedPeerCannotKeepOldMotion)
{
	CPlayerMotion Motion;
	CClientIdSet Present;
	for(int Id : {1, 2})
	{
		Present.insert(Id);
		Motion.Record(Id, 110, vec2(Id, 1));
		Motion.BeginAppearance(Id);
	}
	Motion.Reset(1, vec2(80, 8));
	Motion.Record(1, 110, vec2(88, 8));
	std::vector<int> vReads;
	Motion.AcceptAppearances(Present, 110, [&](int Id) -> const SMotionCore * {
		vReads.push_back(Id);
		return nullptr;
	});
	EXPECT_EQ(vReads, (std::vector<int>{2}));
	EXPECT_EQ(Motion.Track(1).At(110).m_Pos, vec2(88, 8));
	EXPECT_EQ(Motion.Track(2).At(110).m_Tick, 0);
}

TEST(PlayerMotion, ContactHistoryStoresOnlySelectedPeersAndClearsSamplesWhenRejoining)
{
	CPlayerMotion Motion;
	const auto Record = [&](int Id, int Tick) {
		Motion.RecordCore(Id, Tick, SMotionCore{vec2(Tick, Id), Tick + 40});
	};
	CClientIdSet Returning;
	Returning.insert(7);
	Motion.EnablePoseHistory(false, &Returning);
	for(int Id : {6, 7})
	{
		Record(Id, 90);
		Record(Id, 91);
		EXPECT_EQ(Motion.Track(Id).At(91).m_Pos, vec2(91, Id));
	}
	EXPECT_FALSE(Motion.Pose(6, 91, .5f, 90, 95));
	EXPECT_TRUE(Motion.Pose(7, 91, .5f, 90, 95));
	Returning.insert(6);
	Motion.EnablePoseHistory(false, &Returning);
	Record(6, 92);
	EXPECT_FALSE(Motion.Pose(6, 92, .5f, 90, 95));
	EXPECT_TRUE(Motion.Pose(7, 91, .5f, 90, 95));
	Returning.clear();
	Motion.EnablePoseHistory(false, &Returning);
	EXPECT_FALSE(Motion.Pose(7, 91, .5f, 90, 95));
	Motion.EnablePoseHistory(true);
	Record(7, 92);
	EXPECT_FALSE(Motion.Pose(7, 92, .5f, 90, 95));
	Record(7, 93);
	EXPECT_TRUE(Motion.Pose(7, 93, .5f, 90, 95));
}

TEST(PlayerMotion, PoseHistoryRetainsTheWholeFreezeWindowAndRejectsStaleOrMissingEndpoints)
{
	CPlayerMotion Motion;
	const auto Record = [&](int Tick) { Motion.RecordCore(7, Tick, SMotionCore{vec2(Tick, 0), Tick + 40}); };
	Record(99);
	Record(100);
	EXPECT_FALSE(Motion.Pose(7, 100, 0.2f, 90, 120));
	Motion.EnablePoseHistory(true);
	Record(100);
	EXPECT_FALSE(Motion.Pose(7, 100, 0.2f, 90, 120));
	Record(99);
	for(int Tick = 101; Tick <= 121; ++Tick)
		Record(Tick);
	const auto Old = Motion.Pose(7, 100, 0.2f, 99, 120);
	ASSERT_TRUE(Old);
	EXPECT_EQ(Old.m_pPrev->m_HookX, 139);
	EXPECT_EQ(Old.m_pCur->m_HookX, 140);
	EXPECT_FLOAT_EQ(Old.m_Intra, 0.2f);
	EXPECT_FALSE(Motion.Pose(7, 100, 0.2f, 100, 120));
	EXPECT_FALSE(Motion.Pose(7, 121, 0.2f, 99, 120));
	EXPECT_FALSE(Motion.Pose(8, 100, 0.2f, 99, 120));
	Record(122);
	EXPECT_FALSE(Motion.Pose(7, 100, 0.2f, 99, 122));
	Motion.RecordCore(7, 121, SMotionCore{vec2(999, 0), 2345});
	const auto Corrected = Motion.Pose(7, 122, 0.4f, 100, 122);
	ASSERT_TRUE(Corrected);
	EXPECT_EQ(Corrected.m_pPrev->m_HookX, 2345);
	EXPECT_EQ(Motion.Track(7).At(121).m_Pos, vec2(999, 0));
	Motion.Reset(7);
	EXPECT_FALSE(Motion.Pose(7, 122, 0.4f, 100, 122));
	Record(121);
	Record(122);
	Motion.EnablePoseHistory(false);
	Motion.EnablePoseHistory(true);
	EXPECT_FALSE(Motion.Pose(7, 122, 0.4f, 100, 122));
}
