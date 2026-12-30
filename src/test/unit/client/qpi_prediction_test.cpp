#include <game/client/prediction/qpi_clock.h>
#include <game/client/prediction/qpi_frame.h>
#include <game/client/prediction/qpi_motion.h>
#include <game/client/prediction/qpi_samples.h>
#include <game/gamecore.h>

#include <gtest/gtest.h>

#include <limits>
#include <optional>
#include <vector>

TEST(QpiClock, OnlyTheEarliestPredictionAtTheIdenticalTickIsCompared)
{
	CQpiClock Clock;
	Clock.Bind(0, 7, 1000);
	SQpiOutcome Prediction{};
	Prediction.m_X = 80;
	Clock.Record(1004, [&] { return Prediction; });
	Prediction.m_X = 240;
	Clock.Record(1004, [&] { return Prediction; });
	const auto Read = [&](int) { return std::optional{Prediction}; };
	EXPECT_FALSE(Clock.Confirm(1003, Read));
	EXPECT_TRUE(Clock.Confirm(1004, Read));
	EXPECT_FALSE(Clock.Confirm(1004, Read));
	Clock.Publish(1006, 0.0f);
	EXPECT_LT(Clock.Lead(1.0f), 1.0f);
	EXPECT_FALSE(Clock.Confirm(1004 + SERVER_TICK_SPEED * 2, Read));
}

TEST(QpiClock, IdentityAndSnapshotRewindDiscardAllOldEvidence)
{
	CQpiClock Clock;
	const auto Record = [] { return SQpiOutcome{}; };
	const auto Read = [](int) { return std::optional{SQpiOutcome{}}; };
	Clock.Bind(0, 4, 205);
	Clock.Record(210, Record);
	Clock.ObserveArrival(0, 211, -5);
	Clock.Bind(1, 4, 205);
	EXPECT_FALSE(Clock.Confirm(210, Read));
	Clock.Publish(211, 0.0f);
	EXPECT_EQ(Clock.Lead(1.0f), 1.0f);
	Clock.Record(213, Record);
	Clock.Bind(1, 5, 211);
	EXPECT_FALSE(Clock.Confirm(213, Read));
	Clock.Record(214, Record);
	Clock.Bind(1, 5, 200);
	EXPECT_FALSE(Clock.Confirm(214, Read));
}

TEST(QpiClock, CorrectionRecognizesHookTargetAndOnlyUsesKnownFreezeState)
{
	CNetObj_CharacterCore Core{};
	Core.m_HookedPlayer = 3;
	CNetObj_DDNetCharacter Data{};
	Data.m_FreezeEnd = 35;
	const auto A = SQpiOutcome::Read(Core, SQpiFreeze::Snapshot(Data, 25));
	const auto B = SQpiOutcome::Read(Core, SQpiFreeze::Snapshot(Data, 35));
	EXPECT_EQ(A.Difference(SQpiOutcome::Read(Core, {})), 0.0f);
	EXPECT_EQ(A.Difference(B), 1.0f);
	Core.m_HookedPlayer = 6;
	EXPECT_EQ(A.Difference(SQpiOutcome::Read(Core, {})), 1.0f);
}

TEST(QpiClock, MoreRenderFramesAndRepeatedRepliesCannotChangeTheVisualClock)
{
	CQpiClock Fast, Slow;
	for(auto *pClock : {&Fast, &Slow})
	{
		pClock->Bind(0, 1, 96);
		pClock->ObserveArrival(0, 99, 12);
		pClock->ObserveArrival(1, 103, -10);
		pClock->ObserveArrival(0, 99, -8);
		pClock->Publish(100, 0.0f);
		EXPECT_EQ(pClock->Lead(1.0f), 1.0f);
		pClock->ObserveArrival(0, 101, -1);
	}
	for(int Tick = 101; Tick < 200; ++Tick)
	{
		const float Before = Fast.Lead(1.0f);
		Fast.Publish(Tick, 0.0f);
		Slow.Publish(Tick, 0.0f);
		EXPECT_FLOAT_EQ(Fast.Lead(0.0f), Before);
		float Previous = Before;
		for(int Frame = 1; Frame <= 120; ++Frame)
		{
			Fast.Publish(Tick, Tick == 107 ? 1.0f : 0.0f);
			const float Intra = Frame / 120.0f;
			const float Time = Intra + Fast.Lead(Intra);
			EXPECT_GE(Time, Previous);
			Previous = Time;
		}
		Slow.Publish(Tick, Tick == 107 ? 1.0f : 0.0f);
		EXPECT_EQ(Slow.Lead(1.0f), Fast.Lead(1.0f));
		if(Tick == 101)
			EXPECT_LT(Fast.Lead(1.0f), 1.0f);
	}
	EXPECT_GT(Fast.Lead(1.0f), 0.99f);
}

TEST(QpiFrame, TransitiveLinksIncludeReleaseNewContactAndHammerButNotUnrelatedPlayers)
{
	CQpiFrame Frame;
	auto &Interactions = Frame.Begin();
	Interactions.Link(9, 7);
	Interactions.Link(-1, 2);
	Interactions.Link(3, MAX_CLIENTS);
	CQpiFrame::SCharacter Character{};
	Character.m_Core.m_HookedPlayer = -1;
	for(int Id : {1, 2, 6, 7, 9, 12})
		Frame.Track(Id, -1, -1, -1, -1, -1);
	Frame.Track(5, 1, 6, 7, -1, -1);
	EXPECT_FALSE(Frame.Ready(85, 5));
	Frame.Publish(85, 5, true, [&](int Id, auto &Out) {
		Out.m_Core = Character.m_Core;
		if(Id == 5)
			Out.m_Core.m_HookedPlayer = 7;
	});
	EXPECT_TRUE(Frame.Ready(85, 5));
	EXPECT_FALSE(Frame.Ready(86, 5));
	EXPECT_FALSE(Frame.Ready(85, 1));
	for(int Id : {1, 5, 6, 7, 9})
		EXPECT_NE(Frame.Select(Id, false).Linked(), nullptr);
	EXPECT_EQ(Frame.Select(2, false).Linked(), nullptr);
	EXPECT_NE(Frame.Select(2, true).m_pCharacter, nullptr);
	EXPECT_EQ(Frame.Select(18, true).m_pCharacter, nullptr);
	Frame.Begin();
	EXPECT_EQ(Frame.Select(5, true).m_pCharacter, nullptr);
}

TEST(QpiFrame, MaterializesOnlyConnectedActorsAfterTheLastLinkAndNeverReusesAStaleCore)
{
	CQpiFrame Frame;
	const auto Track = [&] {
		for(int Id : {2, 3, 4, 6, 7, 8})
			Frame.Track(Id, -1, -1, -1, -1, -1);
	};
	Frame.BeginRegular(12, 4).Link(4, 6);
	auto &Links = Frame.Begin(12, 4);
	Track();
	Links.Link(7, 8);
	Links.Link(8, 6);
	Links.Link(6, 7);
	Links.Link(7, 8);
	Links.Link(3, 2);
	std::vector<int> vRead;
	const auto Read = [&](int Id, auto &Out) {
		vRead.push_back(Id);
		Out.m_Core.m_X = Id;
	};
	Frame.Publish(12, 4, false, Read);
	EXPECT_EQ(vRead, (std::vector<int>{4, 6, 7, 8}));
	ASSERT_NE(Frame.Select(7, false).Linked(), nullptr);
	EXPECT_EQ(Frame.Select(7, false).Linked()->m_Core.m_X, 7);
	EXPECT_EQ(Frame.Select(3, true).m_pCharacter, nullptr);
	Frame.Reset();
	vRead.clear();
	Frame.Begin(12, 4);
	Track();
	Frame.Publish(12, 4, false, Read);
	EXPECT_EQ(vRead, (std::vector<int>{4}));
	EXPECT_EQ(Frame.Select(7, true).m_pCharacter, nullptr);
	EXPECT_EQ(Frame.Select(6, false).Linked(), nullptr);
}

TEST(QpiFrame, FullChainWithReciprocalHooksAndDuplicateHitsVisitsEachIdOnce)
{
	CCharacterInteractions Links;
	for(int i = 1; i < MAX_CLIENTS; ++i)
	{
		Links.Link(i - 1, i);
		Links.Link(i, i - 1);
	}
	Links.Link(MAX_CLIENTS - 1, 0);
	Links.Link(-1, 0);
	Links.Link(0, MAX_CLIENTS);
	CClientIdSet Seen;
	Links.VisitGroup(MAX_CLIENTS - 1, [&](int Id) {
		EXPECT_FALSE(Seen.contains(Id));
		Seen.insert(Id);
	});
	EXPECT_EQ(Seen, CClientIdSet::All());
	Links.Reset();
	Links.VisitGroup(0, [&](int Id) { EXPECT_EQ(Id, 0); });
	EXPECT_FALSE(Links.Linked(0, 1));
}

TEST(QpiFrame, ResetFromAnEmptyTickForgetsTheFullGroupAndKeepsSingletons)
{
	CCharacterInteractions Regular, Preview;
	const int Last = MAX_CLIENTS - 1;
	for(int Id = 0; Id < Last; ++Id)
		Regular.Link(Last, Id);
	Preview.Reset(&Regular);
	Regular.Reset();
	EXPECT_TRUE(Preview.Linked(0, Last));
	EXPECT_TRUE(Preview.Linked(63, 64));
	EXPECT_FALSE(Regular.Linked(0, Last));
	EXPECT_TRUE(Regular.Linked(0, 0));
	EXPECT_FALSE(Regular.Linked(-1, -1));
	EXPECT_FALSE(Regular.Linked(MAX_CLIENTS, MAX_CLIENTS));

	Preview.Reset(&Regular);
	Preview.Link(Last, Last);
	Preview.Link(Last, -1);
	std::vector<int> vMembers;
	Preview.VisitGroup(Last, [&](int Id) { vMembers.push_back(Id); });
	EXPECT_EQ(vMembers, (std::vector<int>{Last}));
	Preview.Link(63, 64);
	EXPECT_TRUE(Preview.Linked(64, 63));
	EXPECT_FALSE(Preview.Linked(63, Last));
	EXPECT_FALSE(Regular.Linked(63, 64));
}

TEST(QpiFrame, TimeRemainsContinuousWhenSwitchingInterpolationIntervals)
{
	const auto A = CClientSceneTime::SPhase::Sample(0.24f, 0.75f);
	const auto B = CClientSceneTime::SPhase::Sample(0.25f, 0.75f);
	EXPECT_FALSE(A.m_Ahead);
	EXPECT_FLOAT_EQ(A.m_Intra, 0.99f);
	EXPECT_TRUE(B.m_Ahead);
	EXPECT_FLOAT_EQ(B.m_Intra, 0.0f);
}

TEST(QpiFrame, AimUseBelongsToTheLatestPreviewEvenForAnUnlinkedDummy)
{
	CQpiFrame Frame;
	CNetObj_PlayerInput Held{};
	Held.m_Fire = 1;
	auto &Regular = Frame.BeginRegular(52, 3);
	Regular.Link(3, 5);
	Regular.ObserveActionAim(3);
	const auto Publish = [&] {
		for(int Id : {3, 5, 8})
			Frame.Track(Id, -1, -1, -1, -1, -1);
		Frame.Publish(52, 3, false, [](int, CQpiFrame::SCharacter &) {});
	};
	Frame.Begin(52, 3).ObserveActionAim(8);
	EXPECT_FALSE(Frame.UsedHeldAim(52, 3, 8, Held));
	Publish();
	EXPECT_NE(Frame.Select(5, false).m_pCharacter, nullptr);
	EXPECT_EQ(Frame.Select(8, false).m_pCharacter, nullptr);
	EXPECT_TRUE(Frame.UsedHeldAim(52, 3, 8, Held));
	EXPECT_FALSE(Frame.UsedHeldAim(52, 3, 8, {}));
	EXPECT_FALSE(Frame.UsedHeldAim(52, 3, 3, Held));
	EXPECT_FALSE(Frame.UsedHeldAim(53, 3, 8, Held));
	EXPECT_FALSE(Frame.UsedHeldAim(52, 8, 8, Held));

	Frame.Begin(52, 3).ObserveActionAim(3);
	Publish();
	EXPECT_FALSE(Frame.UsedHeldAim(52, 3, 8, Held));
	EXPECT_TRUE(Frame.UsedHeldAim(52, 3, 3, Held));
	Frame.Forget(3);
	EXPECT_FALSE(Frame.UsedHeldAim(52, 3, 3, Held));
	Frame.Begin(52, 3).ObserveActionAim(8);
	Publish();
	Frame.OnSnapshot();
	EXPECT_FALSE(Frame.UsedHeldAim(52, 3, 8, Held));
}

TEST(QpiFrame, ARealHammerHitSurvivesReaimButThePreviousPreviewTargetDoesNot)
{
	CQpiFrame Frame;
	CQpiFrame::SCharacter Character{};
	Character.m_Core.m_HookedPlayer = -1;
	Frame.BeginRegular(601, 3).Link(3, 4);
	const auto Publish = [&](int Tick, int PreviewTarget) {
		Frame.Begin(Tick, 3).Link(4, PreviewTarget);
		for(int Id : {3, 4, 5, 6})
			Frame.Track(Id, -1, -1, -1, -1, -1);
		Frame.Publish(Tick, 3, false, [&](int, auto &Out) { Out.m_Core = Character.m_Core; });
	};
	Publish(601, 5);
	EXPECT_NE(Frame.Select(5, false).Linked(), nullptr);
	Publish(601, 6);
	EXPECT_NE(Frame.Select(4, false).Linked(), nullptr);
	EXPECT_EQ(Frame.Select(5, false).Linked(), nullptr);
	EXPECT_NE(Frame.Select(6, false).Linked(), nullptr);
	Publish(602, 5);
	EXPECT_EQ(Frame.Select(4, false).Linked(), nullptr);
	EXPECT_EQ(Frame.Select(5, false).Linked(), nullptr);
}

TEST(QpiFrame, SnapshotReplacesAnUnconfirmedContactEvenAtTheSameTick)
{
	CQpiFrame Frame;
	const auto Publish = [&] {
		Frame.Begin(30, 1);
		Frame.Track(1, -1, 3, 3, -1, -1);
		for(int Id : {2, 3})
			Frame.Track(Id, -1, -1, -1, -1, -1);
		Frame.Publish(30, 1, false, [](int Id, auto &Out) { Out.m_Core.m_X = Id; });
	};
	Frame.BeginRegular(30, 1).Link(1, 2);
	Publish();
	ASSERT_NE(Frame.Select(2, false).Linked(), nullptr);
	Frame.OnSnapshot();
	EXPECT_FALSE(Frame.Ready(30, 1));
	Publish();
	EXPECT_EQ(Frame.Select(2, false).Linked(), nullptr);
	EXPECT_NE(Frame.Select(3, false).Linked(), nullptr);
}

TEST(QpiFrame, ReleasedPeerKeepsTheDisplayedTimeAtBothBoundariesWithoutRemainingLinked)
{
	CQpiFrame Frame;
	const auto Publish = [&](int Tick, int Target) {
		Frame.Begin(Tick, 3);
		Frame.Track(3, -1, -1, Target, -1, -1);
		Frame.Track(4, -1, -1, -1, -1, -1);
		Frame.Publish(Tick, 3, false, [&](int, auto &Actor) { Actor.m_Core.m_X = Tick; });
	};
	Publish(600, 4);
	EXPECT_FALSE(Frame.Select(4, false).Releasing());
	float Previous = 601.0f;
	for(int Tick = 601; Tick <= 608; ++Tick)
	{
		Frame.Invalidate();
		Publish(Tick, -1);
		ASSERT_TRUE(Frame.Select(4, false).Releasing());
		EXPECT_EQ(Frame.Select(4, false).Linked(), nullptr);
		ASSERT_NE(Frame.Select(4, true).m_pCharacter, nullptr);
		EXPECT_EQ(Frame.Select(4, true).m_pCharacter->m_Core.m_X, Tick);
		for(int Step = 0; Step <= 40; ++Step)
		{
			const auto Phase = Frame.Select(4, false).Phase(Step / 40.0f, 1.0f);
			const float Current = Phase.Elapsed(Tick, 0);
			if(Step == 0)
				EXPECT_FLOAT_EQ(Current, Previous);
			else
				EXPECT_GT(Current, Previous);
			Previous = Current;
		}
	}
	EXPECT_FLOAT_EQ(Previous, 608.0f);
	Publish(609, -1);
	EXPECT_FALSE(Frame.Select(4, false).Releasing());
	EXPECT_EQ(Frame.Select(4, true).m_pCharacter, nullptr);
}

TEST(QpiFrame, SwitchingFromHookedDummyToReleaseKeepsTheDisplayedTickUntilControlSwaps)
{
	CQpiFrame Frame;
	constexpr int Main = 42;
	constexpr int Dummy = 17;
	const auto Publish = [&](int Tick, int Controlled, int Target) {
		Frame.Begin(Tick, Controlled);
		Frame.Track(Main, -1, -1, Target, -1, -1);
		Frame.Track(Dummy, -1, -1, -1, -1, -1);
		Frame.Publish(Tick, Controlled, false, [&](int, auto &Out) { Out.m_Core.m_X = Tick; });
	};
	Publish(600, Main, Dummy);
	const auto Linked = Frame.Select(Dummy, false);
	ASSERT_NE(Linked.Linked(), nullptr);
	const float Boundary = Linked.Phase(1.0f, 0.75f).Elapsed(600, 0);

	Publish(601, Main, -1);
	const auto Released = Frame.Select(Dummy, false);
	ASSERT_TRUE(Released.Releasing());
	ASSERT_NE(Released.m_pCharacter, nullptr);
	EXPECT_EQ(Released.Linked(), nullptr);
	EXPECT_EQ(Released.m_pCharacter->m_Core.m_X, 601);
	EXPECT_FLOAT_EQ(Released.Phase(0.0f, 0.75f).Elapsed(601, 0), Boundary);
	EXPECT_TRUE(Released.Phase(0.5f, 0.75f).m_Ahead);
	EXPECT_FALSE(Frame.Select(Main, false).Releasing());

	Publish(601, Dummy, -1);
	const auto Current = Frame.Select(Dummy, false);
	EXPECT_NE(Current.Linked(), nullptr);
	EXPECT_FALSE(Current.Releasing());
	EXPECT_EQ(Frame.Select(Main, false).m_pCharacter, nullptr);
	EXPECT_EQ(Frame.Select(-1, false).m_pCharacter, nullptr);
	EXPECT_EQ(Frame.Select(MAX_CLIENTS, true).m_pCharacter, nullptr);
}

TEST(QpiFlight, LocalPairKeepsTheSameTimeBetweenPullsAndAcrossSameTickReaim)
{
	CQpiFrame Frame;
	constexpr int Main = 3;
	constexpr int Partner = MAX_CLIENTS - 1;
	const auto Publish = [&](int Tick, bool Pull) {
		Frame.Begin(Tick, Main, Partner);
		Frame.Track(Main, -1, -1, Pull ? Partner : -1, -1, -1);
		Frame.Track(Partner, -1, -1, -1, -1, -1);
		Frame.Track(7, -1, -1, -1, -1, -1);
		Frame.Publish(Tick, Main, false, [&](int Id, auto &Out) { Out.m_Core.m_X = 10 * Tick + Id; });
	};
	float Previous = 0;
	for(int Tick = 100; Tick <= 150; ++Tick)
	{
		// 多次松开、重瞄，间隔既有不足八拍的也有超过八拍的。
		const bool Pull = Tick % 5 == 0 && (Tick < 110 || Tick > 130);
		Publish(Tick, !Pull);
		Publish(Tick, Pull);
		const auto A = Frame.Select(Main, false);
		const auto B = Frame.Select(Partner, false);
		ASSERT_NE(B.m_pCharacter, nullptr);
		EXPECT_EQ(B.m_pCharacter->m_Core.m_X, 10 * Tick + Partner);
		EXPECT_EQ(B.Linked() != nullptr, Pull);
		EXPECT_FALSE(B.Releasing());
		EXPECT_EQ(Frame.Select(7, false).m_pCharacter, nullptr);
		for(int Step = 0; Step <= 40; ++Step)
		{
			const float Intra = Step / 40.0f;
			const float Current = B.Phase(Intra, 0.75f).Elapsed(Tick, 0);
			EXPECT_FLOAT_EQ(Current, A.Phase(Intra, 0.75f).Elapsed(Tick, 0));
			if(Step == 0 && Tick > 100)
				EXPECT_FLOAT_EQ(Current, Previous);
			if(Step)
				EXPECT_GT(Current, Previous);
			Previous = Current;
		}
	}
}

TEST(QpiFlight, LatePullReplacesOnlyTheUnseenPartOfBothPaths)
{
	CQpiFrame Frame;
	constexpr int Main = 1;
	constexpr int Partner = 0;
	const auto Publish = [&](int Tick, bool Pull) {
		Frame.Begin(Tick, Main, Partner);
		Frame.Track(Main, -1, -1, Pull ? Partner : -1, -1, -1);
		Frame.Track(Partner, -1, -1, -1, -1, -1);
		Frame.Publish(Tick, Main, false, [&](int Id, auto &Out) {
			Out.m_Core.m_X = Id == Main ? 84 : 112;
			Out.m_Core.m_Y = Id == Main ? (Pull ? 88 : 96) : (Pull ? 102 : 106);
		},
			nullptr, -1, {}, {true, true});
	};
	const auto Draw = [&](int Id, float Progress) {
		CNetObj_CharacterCore From{};
		From.m_X = Id == Main ? 80 : 108;
		From.m_Y = Id == Main ? 100 : 112;
		const auto &To = Frame.Select(Id, false).m_pCharacter->m_Core;
		const auto Raw = mix(vec2(From.m_X, From.m_Y), vec2(To.m_X, To.m_Y), Progress);
		return Frame.FlightSample(Id, {Progress, true}, Raw, From, To).m_Position;
	};
	Publish(120, false);
	const auto Before = Draw(Main, 0.75f);
	const auto BeforePartner = Draw(Partner, 0.75f);
	ASSERT_EQ(Before, vec2(83, 97));
	ASSERT_EQ(BeforePartner, vec2(111, 107.5f));
	Frame.OnSnapshot();
	Publish(120, true);
	EXPECT_EQ(Draw(Main, 0.75f), Before);
	EXPECT_EQ(Draw(Partner, 0.75f), BeforePartner);
	EXPECT_EQ(Draw(Main, 0.875f), vec2(83.5f, 92.5f));
	EXPECT_EQ(Draw(Partner, 0.875f), vec2(111.5f, 104.75f));
	// 同拍又松开，接续自真正画过的位置。没有新输入的重复绘制不多走一步。
	Publish(120, false);
	EXPECT_EQ(Draw(Main, 0.875f), vec2(83.5f, 92.5f));
	EXPECT_EQ(Draw(Main, 0.875f), vec2(83.5f, 92.5f));
	EXPECT_EQ(Draw(Partner, 0.875f), vec2(111.5f, 104.75f));
	EXPECT_EQ(Draw(Main, 1.0f), vec2(84, 96));
	EXPECT_EQ(Draw(Partner, 1.0f), vec2(112, 106));
}

TEST(QpiFlight, PartialPreviewFinishesOnTheMatchingRegularSegmentWithoutCarryingAnOffset)
{
	CQpiFlightMotion Motion;
	CNetObj_CharacterCore Start{};
	CNetObj_CharacterCore End{};
	End.m_Y = -4;
	Motion.Publish(100, 2, 3, true, {true, true});
	ASSERT_EQ(Motion.Sample(2, true, 0.5f, vec2(0, -2), Start, End).m_Position, vec2(0, -2));
	End.m_Y = -12;
	Motion.Publish(100, 2, 3, true, {true, true});
	ASSERT_EQ(Motion.Sample(2, true, 0.75f, vec2(0, -9), Start, End).m_Position, vec2(0, -7));
	// 下一段将碰到墙，上一段必须走完。下一段的起点直接使用常规坐标。
	Motion.Publish(101, 2, 3, false, {true, false});
	EXPECT_EQ(Motion.Sample(2, false, 0.75f, vec2(0, -9), Start, End).m_Position, vec2(0, -7));
	EXPECT_EQ(Motion.Sample(2, false, 0.875f, vec2(0, -10.5f), Start, End).m_Position, vec2(0, -9.5f));
	EXPECT_EQ(Motion.Sample(2, false, 1.0f, vec2(0, -12), Start, End).m_Position, vec2(0, -12));
	EXPECT_EQ(Motion.Sample(2, true, 0.0f, vec2(0, -12), End, Start).m_Position, vec2(0, -12));
}

TEST(QpiFlight, CorrectionsRewindsUnsafeMotionAndUnrelatedPlayersAlwaysTakeTheActualPath)
{
	const auto Draw = [](int Tick, int Partner, int Id, bool Contact, CQpiFlightMotion::SStep Step, float Progress, int ToY) {
		CQpiFlightMotion Motion;
		CNetObj_CharacterCore From{};
		CNetObj_CharacterCore To{};
		To.m_Y = 4;
		Motion.Publish(10, 0, 1, Contact, {true, true});
		Motion.Sample(Id, true, 0.5f, vec2(0, 2), From, To);
		Motion.Publish(Tick, 0, Partner, Contact, Step);
		To.m_Y = ToY;
		const vec2 Raw(0, ToY * Progress);
		EXPECT_EQ(Motion.Sample(Id, true, Progress, Raw, From, To).m_Position, Raw);
	};
	Draw(10, 1, 0, true, {true, false}, 0.5f, 12);
	Draw(10, 1, 0, true, {false, true}, 0.5f, 12);
	Draw(10, 1, 0, true, {true, true}, 0.25f, 12);
	Draw(10, 1, 0, true, {true, true}, 0.5f, 100);
	Draw(10, 2, 0, true, {true, true}, 0.5f, 12);
	Draw(10, 1, 3, true, {true, true}, 0.5f, 12);
	Draw(10, 1, 0, false, {true, true}, 0.5f, 12);
	Draw(12, 1, 0, true, {true, true}, 0.5f, 12);
}

TEST(QpiFlight, VelocityFollowsRetargetsUntilThePhysicalEndpoint)
{
	CQpiFlightMotion Motion;
	CNetObj_CharacterCore From{}, To{};
	From.m_VelY = 512;
	To.m_Y = -4;
	Motion.Publish(32, 0, 3, true, {true, true});
	const auto Draw = [&](float Intra) { return Motion.Sample(0, true, Intra, vec2(0, To.m_Y * Intra), From, To); };
	ASSERT_FALSE(Draw(0.5f).m_Velocity);

	To.m_Y = -12;
	To.m_VelX = 2048;
	To.m_VelY = -512;
	Motion.Publish(32, 0, 3, true, {true, true});
	const auto Kept = Draw(0.5f);
	ASSERT_TRUE(Kept.m_Velocity);
	EXPECT_EQ(*Kept.m_Velocity, vec2(0, 1));
	const auto Half = Draw(0.75f);
	ASSERT_TRUE(Half.m_Velocity);
	EXPECT_EQ(*Half.m_Velocity, vec2(4, -0.5f));

	// 同拍再改一次牵引力，位置可能量化到同一格，速度仍必须接续。
	To.m_VelX = 0;
	Motion.Publish(32, 0, 3, true, {true, true});
	const auto Replaced = Draw(0.75f);
	EXPECT_EQ(Replaced.m_Velocity, Half.m_Velocity);
	EXPECT_EQ(Replaced.m_Position, Half.m_Position);
	const auto Late = Draw(0.875f);
	ASSERT_TRUE(Late.m_Velocity);
	EXPECT_EQ(*Late.m_Velocity, vec2(2, -1.25f));
	EXPECT_FALSE(Draw(1.0f).m_Velocity);
}

TEST(QpiFlight, CorrectingEitherRegularOriginDropsBothTrajectories)
{
	const auto Check = [](CQpiFlightMotion::SStep Corrected) {
		CQpiFlightMotion Motion;
		CNetObj_CharacterCore From{}, To{};
		To.m_Y = 4;
		Motion.Publish(80, 0, 1, true, {true, true});
		for(int Id : {0, 1})
			Motion.Sample(Id, true, 0.5f, vec2(0, 2), From, To);

		Motion.Publish(80, 0, 1, true, Corrected);
		To.m_Y = 12;
		for(int Id : {0, 1})
		{
			const auto Sample = Motion.Sample(Id, true, 0.5f, vec2(0, 6), From, To);
			EXPECT_EQ(Sample.m_Position, vec2(0, 6));
			EXPECT_FALSE(Sample.m_Velocity);
		}
	};
	CQpiFlightMotion::SStep Local{true, true};
	Local.m_Local.m_Velocity.y = 1;
	Check(Local);
	CQpiFlightMotion::SStep Partner{true, true};
	Partner.m_Partner.m_Target = 0;
	Check(Partner);
	Partner = {true, true};
	Partner.m_Partner.m_TuneZone = 2;
	Check(Partner);
}

TEST(QpiFlight, CorrectedCommitOrRewindCannotFinishAPreviousAnchor)
{
	const auto Draw = [](bool Free, float Intra, int EndY) {
		CQpiFlightMotion Motion;
		CNetObj_CharacterCore From{}, To{};
		To.m_Y = -4;
		Motion.Publish(17, 5, 1, true, {true, true});
		Motion.Sample(5, true, 0.5f, vec2(0, -2), From, To);
		To.m_Y = -12;
		Motion.Publish(17, 5, 1, true, {true, true});
		EXPECT_EQ(Motion.Sample(5, true, 0.75f, vec2(0, -9), From, To).m_Position, vec2(0, -7));
		To.m_Y = EndY;
		Motion.Publish(18, 5, 1, false, {Free, Free});
		const vec2 Raw(0, EndY * Intra);
		const auto Result = Motion.Sample(5, false, Intra, Raw, From, To);
		EXPECT_EQ(Result.m_Position, Raw);
		EXPECT_FALSE(Result.m_Velocity);
	};
	Draw(true, 0.8f, -9);
	Draw(true, 0.7f, -12);
	Draw(false, 0.8f, -12);
}

TEST(QpiFlight, PartnerGroupFollowsPresentationWithoutInventingAHitOrKeepingAnOldSlot)
{
	CQpiFrame Frame;
	constexpr int Main = 7;
	constexpr int Partner = 1;
	const auto Publish = [&](int Tick, int PartnerId, int Hooked) {
		Frame.Begin(Tick, Main, PartnerId);
		Frame.Track(Main, -1, -1, -1, -1, -1);
		Frame.Track(Partner, -1, -1, Hooked, -1, -1);
		Frame.Track(3, -1, -1, -1, -1, -1);
		Frame.Publish(Tick, Main, false, [](int, auto &) {});
	};
	Publish(200, Partner, 3);
	ASSERT_NE(Frame.Select(3, false).m_pCharacter, nullptr);
	EXPECT_EQ(Frame.Select(3, false).Linked(), nullptr);
	EXPECT_EQ(Frame.Select(Partner, false).Linked(), nullptr);
	Publish(201, Partner, -1);
	EXPECT_TRUE(Frame.Select(3, false).Releasing());
	EXPECT_FALSE(Frame.Select(Partner, false).Releasing());
	Frame.Forget(Partner);
	Publish(201, -1, -1);
	EXPECT_EQ(Frame.Select(Partner, false).m_pCharacter, nullptr);
	Frame.Reset();
	Publish(202, -1, -1);
	EXPECT_EQ(Frame.Select(3, false).m_pCharacter, nullptr);
}

TEST(QpiFrame, LongLivedHookAndRescueReleaseAtTheirOwnLastTicksAcrossAReplay)
{
	CQpiFrame Frame;
	const auto Publish = [&](int Tick, bool Hook, bool Rescue) {
		Frame.Begin(Tick, 0);
		const int Target = Hook ? 63 : -1;
		const int Rescuer = Rescue ? 64 : -1;
		Frame.Track(0, Target, Target, Target, Rescuer, Rescuer);
		for(int Id : {63, 64})
			Frame.Track(Id, -1, -1, -1, -1, -1);
		Frame.Publish(Tick, 0, false, [](int, auto &) {});
	};
	Publish(100, true, true);
	Publish(101, true, true);
	Publish(104, true, true);
	Publish(104, false, true);
	ASSERT_TRUE(Frame.Select(63, false).Releasing());
	EXPECT_FALSE(Frame.Select(64, false).Releasing());
	EXPECT_FLOAT_EQ(Frame.Select(63, false).Phase(0.0f, 1.0f).m_Intra, 0.75f);
	Publish(104, true, true);
	Publish(104, false, true);
	Publish(105, false, false);
	ASSERT_TRUE(Frame.Select(63, false).Releasing());
	ASSERT_TRUE(Frame.Select(64, false).Releasing());
	EXPECT_FLOAT_EQ(Frame.Select(63, false).Phase(0.0f, 1.0f).m_Intra, 0.625f);
	EXPECT_TRUE(Frame.Select(64, false).Phase(0.0f, 1.0f).m_Ahead);
	Publish(109, false, false);
	ASSERT_TRUE(Frame.Select(63, false).Releasing());
	ASSERT_TRUE(Frame.Select(64, false).Releasing());
	EXPECT_FLOAT_EQ(Frame.Select(63, false).Phase(0.0f, 1.0f).m_Intra, 0.125f);
	EXPECT_FLOAT_EQ(Frame.Select(64, false).Phase(0.0f, 1.0f).m_Intra, 0.5f);
	Publish(110, false, false);
	EXPECT_EQ(Frame.Select(63, true).m_pCharacter, nullptr);
	EXPECT_TRUE(Frame.Select(64, false).Releasing());
	Publish(113, false, false);
	EXPECT_EQ(Frame.Select(64, true).m_pCharacter, nullptr);
}

TEST(QpiFrame, APartnerRemovedDuringReaimCannotReappearOnThePriorGroupClock)
{
	CQpiFrame Frame;
	const auto Publish = [&](int Tick, int LocalId, int Target, bool Present, bool All) {
		Frame.Begin(Tick, LocalId);
		Frame.Track(0, -1, -1, Target, -1, -1);
		if(Present)
			Frame.Track(64, -1, -1, -1, -1, -1);
		Frame.Publish(Tick, LocalId, All, [](int, auto &) {});
	};
	Publish(200, 0, 64, true, false);
	Publish(201, 0, 64, true, false);
	Frame.Forget(64);
	Publish(201, 0, -1, true, false);
	EXPECT_EQ(Frame.Select(64, true).m_pCharacter, nullptr);
	Publish(202, 0, 64, true, false);
	Publish(203, 0, -1, false, false);
	Publish(203, 0, -1, true, false);
	EXPECT_FALSE(Frame.Select(64, false).Releasing());
	EXPECT_EQ(Frame.Select(64, true).m_pCharacter, nullptr);

	Publish(204, 0, 64, true, false);
	Publish(205, 0, -1, true, true);
	EXPECT_NE(Frame.Select(64, true).m_pCharacter, nullptr);
	EXPECT_EQ(Frame.Select(64, false).Linked(), nullptr);
	EXPECT_FALSE(Frame.Select(64, false).Releasing());
	Publish(205, 0, -1, true, false);
	EXPECT_EQ(Frame.Select(64, true).m_pCharacter, nullptr);
	Publish(206, 0, 64, true, false);
	Publish(207, 64, -1, true, false);
	EXPECT_FALSE(Frame.Select(0, false).Releasing());
	EXPECT_EQ(Frame.Select(0, true).m_pCharacter, nullptr);
	EXPECT_NE(Frame.Select(64, false).Linked(), nullptr);
}

TEST(QpiFrame, ReaimReleaseReconnectAndSlotReuseDoNotCarryStalePreviewTargets)
{
	CQpiFrame Frame;
	const auto Publish = [&](int Tick, int Target) {
		Frame.Begin(Tick, 3);
		for(int Id : {3, 4, 5})
			Frame.Track(Id, -1, -1, Id == 3 ? Target : -1, -1, -1);
		Frame.Publish(Tick, 3, false, [](int, auto &) {});
	};
	Publish(6, 4);
	Publish(6, 5);
	Publish(7, -1);
	EXPECT_FALSE(Frame.Select(4, false).Releasing());
	ASSERT_TRUE(Frame.Select(5, false).Releasing());
	const auto Before = Frame.Select(5, false).Phase(0.5f, 0.75f);
	Publish(7, 5);
	EXPECT_FALSE(Frame.Select(5, false).Releasing());
	ASSERT_NE(Frame.Select(5, false).Linked(), nullptr);
	Publish(7, -1);
	ASSERT_TRUE(Frame.Select(5, false).Releasing());
	EXPECT_FLOAT_EQ(Frame.Select(5, false).Phase(0.5f, 0.75f).m_Intra, Before.m_Intra);
	Frame.Forget(5);
	Publish(8, -1);
	EXPECT_FALSE(Frame.Select(5, false).Releasing());
	EXPECT_EQ(Frame.Select(5, true).m_pCharacter, nullptr);
	Publish(9, 5);
	Publish(4, -1);
	EXPECT_FALSE(Frame.Select(5, false).Releasing());
	Publish(5, 5);
	Publish(40, -1);
	EXPECT_FALSE(Frame.Select(5, false).Releasing());
}

TEST(QpiClock, LargeMapCoordinatesKeepSingleUnitCorrections)
{
	SQpiOutcome A{};
	A.m_X = 2147483600;
	auto B = A;
	--B.m_X;
	EXPECT_FLOAT_EQ(A.Difference(B), 1.0f / 14.0f);
}

TEST(QpiFreeze, ComparesReleaseAtTheCorrectTickAndIgnoresMissingAreaFlags)
{
	CNetObj_DDNetCharacter Data{};
	Data.m_FreezeEnd = 210;
	const auto Early = SQpiFreeze::Snapshot(Data, 60);
	const auto Almost = SQpiFreeze::Snapshot(Data, 208);
	EXPECT_LT(Early.Difference(SQpiFreeze::Snapshot(Data, 61)), 0.01f);
	EXPECT_EQ(Almost.Difference(SQpiFreeze::Snapshot(Data, 207)), 1.0f);
	EXPECT_EQ(Almost.Difference(SQpiFreeze::Snapshot(Data, 210)), 1.0f);
	Data.m_Flags = CHARACTERFLAG_IN_FREEZE;
	EXPECT_GT(Almost.Difference(SQpiFreeze::Snapshot(Data, 208)), 0.0f);
	Data.m_FreezeStart = -1;
	EXPECT_EQ(Almost.Difference(SQpiFreeze::Snapshot(Data, 208)), 0.0f);
	Data.m_Flags = CHARACTERFLAG_MOVEMENTS_DISABLED;
	EXPECT_EQ(Almost.Difference(SQpiFreeze::Snapshot(Data, 208)), 1.0f);
	Data.m_Flags = 0;
	Data.m_FreezeEnd = -1;
	EXPECT_EQ(Almost.Difference(SQpiFreeze::Snapshot(Data, 208)), 1.0f);
}

TEST(QpiClock, HammerWakeupCorrectionUsesOnlyTheFirstRecordedInteraction)
{
	CQpiClock Clock;
	Clock.Bind(0, 7, 100);
	SQpiOutcome Awake{};
	Awake.m_Freeze = SQpiFreeze::Snapshot({}, 105);
	ASSERT_TRUE(Clock.Record(105, [&] { return Awake; }));
	Clock.RecordPeer(105, 13, Awake);
	EXPECT_FALSE(Clock.Record(105, [] {
		ADD_FAILURE() << "unexpected recapture";
		return SQpiOutcome{};
	}));
	int Reads = 0;
	EXPECT_TRUE(Clock.Confirm(105, [&](int Id) {
		++Reads;
		EXPECT_TRUE(Id == 7 || Id == 13);
		auto Actual = Awake;
		if(Id == 13)
			Actual.m_Freeze.m_Remaining = 5;
		return std::optional{Actual};
	}));
	EXPECT_EQ(Reads, 2);
	Clock.Publish(108, 0.0f);
	EXPECT_LT(Clock.Lead(1.0f), 1.0f);
}

TEST(QpiClock, ReusedOrMissingPeerSlotsDoNotAffectLaterCorrections)
{
	CQpiClock Clock;
	Clock.Bind(1, 0, 100);
	ASSERT_TRUE(Clock.Record(104, [] { return SQpiOutcome{}; }));
	Clock.RecordPeer(104, 3, {});
	Clock.RecordPeer(104, 5, {});
	Clock.Forget(3);
	int Reads = 0;
	ASSERT_TRUE(Clock.Confirm(104, [&](int Id) -> std::optional<SQpiOutcome> {
		++Reads;
		EXPECT_NE(Id, 3);
		if(Id == 5)
			return std::nullopt;
		return SQpiOutcome{};
	}));
	EXPECT_EQ(Reads, 2);
	Clock.Publish(106, 0.0f);
	EXPECT_EQ(Clock.Lead(1.0f), 1.0f);
}

TEST(QpiClock, AReusedIdInvalidatesEveryOlderPeerWithoutHidingItsNewLife)
{
	CQpiClock Clock;
	Clock.Bind(0, 7, 200);
	const auto Predict = [&](int Tick) {
		ASSERT_TRUE(Clock.Record(Tick, [] { return SQpiOutcome{}; }));
		for(int Id : {63, 64, MAX_CLIENTS - 1})
			Clock.RecordPeer(Tick, Id, {});
	};
	ASSERT_NO_FATAL_FAILURE(Predict(201));
	ASSERT_NO_FATAL_FAILURE(Predict(202));
	Clock.Forget(64);
	Clock.Forget(-1);
	Clock.Forget(MAX_CLIENTS);
	ASSERT_NO_FATAL_FAILURE(Predict(203));

	for(int Tick = 201; Tick <= 203; ++Tick)
	{
		std::vector<int> vReads;
		ASSERT_TRUE(Clock.Confirm(Tick, [&](int Id) {
			vReads.push_back(Id);
			return std::optional{SQpiOutcome{}};
		}));
		if(Tick < 203)
			EXPECT_EQ(vReads, (std::vector<int>{7, 63, MAX_CLIENTS - 1}));
		else
			EXPECT_EQ(vReads, (std::vector<int>{7, 63, 64, MAX_CLIENTS - 1}));
	}
}

TEST(QpiClock, WrappingAPlayerGenerationDoesNotRestoreAnOldCorrection)
{
	CQpiClock Clock;
	Clock.Bind(1, 4, 200);
	ASSERT_TRUE(Clock.Record(205, [] { return SQpiOutcome{}; }));
	Clock.RecordPeer(205, MAX_CLIENTS - 1, {});
	Clock.RecordPeer(205, 6, {});
	for(unsigned i = 0; i <= std::numeric_limits<uint16_t>::max(); ++i)
		Clock.Forget(MAX_CLIENTS - 1);
	std::vector<int> vReads;
	EXPECT_TRUE(Clock.Confirm(205, [&](int Id) {
		vReads.push_back(Id);
		return std::optional{SQpiOutcome{}};
	}));
	EXPECT_EQ(vReads, (std::vector<int>{4, 6}));
}

TEST(QpiClock, SameTickViewSwapReplacesTheOldRangeAndClearsFreezeAndTimingRisk)
{
	CQpiClock Clock;
	Clock.Bind(0, 3, 80);
	ASSERT_TRUE(Clock.Record(85, [] { return SQpiOutcome{}; }));
	Clock.RecordPeer(85, 5, {});
	Clock.RecordPeer(85, 6, {});
	Clock.ObserveArrival(0, 84, -1);
	Clock.Publish(85, 1.0f, Clock.BeginAdvance(), 2.0f);
	ASSERT_LT(Clock.PresentationOffset(1.0f), 0.0f);
	ASSERT_TRUE(Clock.Bind(1, 5, 80));
	EXPECT_FLOAT_EQ(Clock.PresentationOffset(1.0f), 1.0f);

	Clock.RecordPeer(85, 7, {});
	ASSERT_TRUE(Clock.Record(85, [] { return SQpiOutcome{}; }));
	Clock.RecordPeer(85, 8, {});
	std::vector<int> vReads;
	ASSERT_TRUE(Clock.Confirm(85, [&](int Id) {
		vReads.push_back(Id);
		return std::optional{SQpiOutcome{}};
	}));
	EXPECT_EQ(vReads, (std::vector<int>{5, 8}));
	Clock.Publish(86, 0.0f);
	EXPECT_FLOAT_EQ(Clock.Lead(1.0f), 1.0f);
}

TEST(QpiClock, PeerHistoryEvictionNeverSubstitutesSamplesFromAnotherTick)
{
	CQpiClock Clock;
	Clock.Bind(0, 0, 120);
	for(int Tick = 121; Tick < 141; ++Tick)
	{
		ASSERT_TRUE(Clock.Record(Tick, [] { return SQpiOutcome{}; }));
		for(int Id = 1; Id < MAX_CLIENTS; ++Id)
		{
			SQpiOutcome Other{};
			Other.m_X = Tick;
			Clock.RecordPeer(Tick, Id, Other);
		}
	}
	int Reads = 0;
	const auto Read = [&](int Id) {
		++Reads;
		SQpiOutcome Other{};
		if(Id)
			Other.m_X = 140;
		return std::optional{Other};
	};
	EXPECT_TRUE(Clock.Confirm(121, Read));
	EXPECT_EQ(Reads, 1);
	Reads = 0;
	EXPECT_TRUE(Clock.Confirm(140, Read));
	EXPECT_EQ(Reads, MAX_CLIENTS);
	Clock.Publish(142, 0.0f);
	EXPECT_EQ(Clock.Lead(1.0f), 1.0f);
}

TEST(QpiClock, StableSamplesRecoverAtTheSameRateWithSparseRepliesAndSnapshots)
{
	CQpiClock Frequent, Sparse;
	for(auto *pClock : {&Frequent, &Sparse})
	{
		pClock->Bind(0, 1, 100);
		pClock->ObserveArrival(0, 102, -2);
		ASSERT_TRUE(pClock->Record(102, [] { return SQpiOutcome{}; }));
		ASSERT_TRUE(pClock->Confirm(102, [](int) {
			SQpiOutcome Moved{};
			Moved.m_X = 14;
			return std::optional{Moved};
		}));
		pClock->Publish(102, 0.0f);
	}
	for(int Tick = 103; Tick < 190; ++Tick)
	{
		for(auto *pClock : {&Frequent, &Sparse})
		{
			if(pClock == &Frequent || Tick % 8 == 0)
			{
				pClock->ObserveArrival(0, Tick, 8);
				ASSERT_TRUE(pClock->Record(Tick, [] { return SQpiOutcome{}; }));
				ASSERT_TRUE(pClock->Confirm(Tick, [](int) { return std::optional{SQpiOutcome{}}; }));
			}
			pClock->Publish(Tick, 0.0f);
		}
		EXPECT_NEAR(Frequent.Lead(1.0f), Sparse.Lead(1.0f), 0.00001f);
	}
	EXPECT_GT(Sparse.Lead(1.0f), 0.98f);
}

TEST(QpiFrame, RescueLinksLastUntilCorrectionButOnlyTheDisplayedIntervalCanRevealTheWeapon)
{
	CQpiFrame Frame;
	CQpiFrame::SCharacter Target{};
	Target.m_Core.m_HookedPlayer = -1;
	Target.m_Rescuer = 5;
	const auto Publish = [&] {
		Frame.Begin(141, 5);
		Frame.Track(7, -1, -1, -1, Target.m_PreviousRescuer, Target.m_Rescuer);
		Frame.Publish(141, 5, true, [&](int, auto &Out) { Out.m_Core = Target.m_Core; });
		return Frame.Select(7, false).Linked();
	};
	auto *pLinked = Publish();
	ASSERT_NE(pLinked, nullptr);
	EXPECT_FALSE(pLinked->Rescued(false));
	EXPECT_TRUE(pLinked->Rescued(true));

	Target.m_PreviousRescuer = 5;
	Target.m_Rescuer = -1;
	pLinked = Publish();
	ASSERT_NE(pLinked, nullptr);
	EXPECT_TRUE(pLinked->Rescued(false));
	EXPECT_FALSE(pLinked->Rescued(true));
	Target.m_PreviousRescuer = -1;
	EXPECT_EQ(Publish(), nullptr);
	ASSERT_NE(Frame.Select(7, true).m_pCharacter, nullptr);
	EXPECT_FALSE(Frame.Select(7, true).m_pCharacter->Rescued(false));
}

TEST(QpiClock, DiscardedHookPreviewCannotChangeTheNextTick)
{
	CQpiClock Reaim, Single;
	for(auto *pClock : {&Reaim, &Single})
	{
		pClock->Bind(0, 1, 98);
		EXPECT_TRUE(pClock->NeedsPreviewBranch(100));
		pClock->Publish(100, 0.0f);
		EXPECT_FALSE(pClock->NeedsPreviewBranch(100));
	}
	// 首钩先对准近墙，发出前又移向空处。另一份时钟只见到最终朝向。
	const auto Lag = [](float) { return 0.0f; };
	for(float Difference : {1.0f, 0.0f})
	{
		CQpiClock::CReplay Replay;
		Replay.RecordPreview(Difference);
		Replay.Publish(Reaim, 100, 0.0f, {}, 0, 0, Lag);
		EXPECT_FLOAT_EQ(Reaim.Lead(1.0f), Single.Lead(1.0f));
	}
	EXPECT_TRUE(Reaim.NeedsPreviewBranch(101));
	for(int Tick = 101; Tick <= 108; ++Tick)
	{
		Reaim.Publish(Tick, 0.0f);
		Single.Publish(Tick, 0.0f);
		EXPECT_FLOAT_EQ(Reaim.Lead(0.0f), Single.Lead(0.0f));
		EXPECT_FLOAT_EQ(Reaim.Lead(1.0f), Single.Lead(1.0f));
	}
}

TEST(QpiClock, PreviewAffectsOnlyFirstPublicationAndKeepsCommittedRisk)
{
	CQpiClock Preview, Committed;
	const auto Lag = [](float) { return 0.0f; };
	for(auto *pClock : {&Preview, &Committed})
	{
		pClock->Bind(0, 1, 98);
		CQpiClock::CReplay First;
		First.RecordPreview(1.0f);
		First.Publish(*pClock, 100, 0.0f, {}, 0, 0, Lag);
	}
	const float End = Preview.Lead(1.0f);
	ASSERT_LT(End, 1.0f);
	// 同拍补到的常规结果必须保留，之后没有新动作也不能清掉它。
	Committed.Publish(100, 1.0f);
	for(auto *pClock : {&Preview, &Committed})
	{
		pClock->Publish(100, 0.0f);
		EXPECT_FLOAT_EQ(pClock->Lead(1.0f), End);
		pClock->Publish(101, 0.0f);
		EXPECT_FLOAT_EQ(pClock->Lead(0.0f), End);
	}
	EXPECT_GT(Preview.Lead(1.0f), Committed.Lead(1.0f));
}

TEST(QpiClock, CatchUpDoesNotApplyTheFinalPreviewToMissingIntervals)
{
	CQpiClock Every, Grouped;
	for(auto *pClock : {&Every, &Grouped})
	{
		pClock->Bind(0, 1, 98);
		pClock->Publish(100, 0.0f);
		pClock->ObserveArrival(0, 101, 3);
	}
	const auto Lag = [](float) { return 0.0f; };
	Every.Publish(101, 0.0f);
	Every.Publish(102, 0.5f);
	Every.Publish(103, 0.0f);
	CQpiClock::CReplay Last;
	Last.RecordPreview(1.0f);
	Last.Publish(Every, 104, 0.0f, {}, 0, 0, Lag);
	CQpiClock::CReplay Replay;
	Replay.Record(102, 0.5f, {});
	Replay.RecordPreview(1.0f);
	Replay.Publish(Grouped, 104, 0.0f, {}, 0, 0, Lag);
	for(float Intra : {0.0f, 0.5f, 1.0f})
		EXPECT_FLOAT_EQ(Every.Lead(Intra), Grouped.Lead(Intra));
	EXPECT_TRUE(Grouped.Bind(0, 1, 99, 100));
	EXPECT_TRUE(Grouped.NeedsPreviewBranch(100));
	Grouped.Publish(100, 0.0f);
	EXPECT_FLOAT_EQ(Grouped.Lead(1.0f), 1.0f);
}

TEST(QpiClock, CatchUpAppliesShortHookRiskAtTheOriginalTickAndCommitsOnlyAfterSuccess)
{
	CQpiClock Timely, Delayed;
	for(auto *pClock : {&Timely, &Delayed})
	{
		pClock->Bind(0, 1, 400);
		EXPECT_EQ(pClock->FirstProbeTick(405), 405);
		pClock->Publish(405, 0.0f);
	}
	const float Original = Delayed.Lead(1.0f);
	EXPECT_EQ(Delayed.FirstProbeTick(405), 405);
	EXPECT_EQ(Delayed.FirstProbeTick(410), 406);
	auto Pending = Delayed.BeginAdvance();
	for(int Tick = 406; Tick < 410; ++Tick)
	{
		const float Risk = Tick == 407 ? 1.0f : 0.0f;
		Timely.Publish(Tick, Risk);
		Delayed.Advance(Pending, Tick, Risk);
		EXPECT_EQ(Delayed.Lead(1.0f), Original);
	}
	EXPECT_EQ(Delayed.FirstProbeTick(410), 406);
	Timely.Publish(410, 0.0f);
	Delayed.Publish(410, 0.0f, Pending);
	EXPECT_LT(Timely.Lead(1.0f), Original);
	for(float Phase : {0.0f, 0.25f, 0.75f, 1.0f})
		EXPECT_FLOAT_EQ(Delayed.Lead(Phase), Timely.Lead(Phase));
	EXPECT_EQ(Delayed.FirstProbeTick(412), 411);
	EXPECT_EQ(Delayed.FirstProbeTick(410 + SERVER_TICK_SPEED * 3), 410 + SERVER_TICK_SPEED * 3);
}

TEST(QpiClock, SnapshotSkippingIdleInputsKeepsLeadRecoveryIndependentOfRenderCadence)
{
	CQpiClock Sparse, Timely;
	for(auto *pClock : {&Sparse, &Timely})
	{
		pClock->Bind(0, 1, 20);
		pClock->ObserveArrival(0, 22, -2);
		pClock->Publish(22, 1.0f);
	}
	for(int Tick = 23; Tick <= 40; ++Tick)
		Timely.Publish(Tick, 0.0f);
	Sparse.Publish(40, 0.0f);
	EXPECT_FLOAT_EQ(Sparse.Lead(0.0f), Timely.Lead(0.0f));
	EXPECT_FLOAT_EQ(Sparse.Lead(1.0f), Timely.Lead(1.0f));
	const float BeforeCorrection = Sparse.Lead(0.5f);
	Sparse.Publish(38, 1.0f);
	EXPECT_FLOAT_EQ(Sparse.Lead(0.5f), BeforeCorrection);
	Sparse.Bind(1, 2, 34);
	EXPECT_EQ(Sparse.FirstProbeTick(39), 39);
}

TEST(QpiSamples, ComparesTheFirstRegularAndAheadEndpointsOfTheSameTickOnce)
{
	CQpiSamples Samples;
	Samples.Bind(0, 7, 100);
	SQpiOutcome Prediction{};
	Prediction.m_Freeze.m_Known = true;
	Prediction.m_X = 3;
	Prediction.m_Y = 4;
	Prediction.m_HookedPlayer = 12;
	ASSERT_TRUE(Samples.Record(103, true, 14, [&] { return Prediction; }));
	Prediction.m_X = 0;
	Prediction.m_Y = 0;
	Prediction.m_HookedPlayer = -1;
	Prediction.m_Freeze.m_Remaining = 1;
	ASSERT_TRUE(Samples.Record(103, false, 32, [&] { return Prediction; }));
	EXPECT_FALSE(Samples.Record(103, true, 33, [&] {
		ADD_FAILURE() << "A later prediction cannot replace the original";
		return Prediction;
	}));
	SQpiOutcome Actual = Prediction;
	Actual.m_Freeze.m_Remaining = 0;
	int Seen = 0;
	auto Check = [&](uint64_t Frame, bool Ahead, CQpiSamples::SResult Result) {
		EXPECT_EQ(Frame, Ahead ? 14u : 32u);
		EXPECT_EQ(Result.m_Distance, Ahead ? 5.0f : 0.0f);
		EXPECT_EQ(Result.m_HookError, Ahead ? 1 : 0);
		EXPECT_EQ(Result.m_FreezeError, Ahead ? 0 : 1);
		++Seen;
	};
	Samples.Confirm(0, 7, 102, Actual, Check);
	EXPECT_EQ(Seen, 0);
	Samples.Confirm(0, 7, 103, Actual, Check);
	Samples.Confirm(0, 7, 103, Actual, Check);
	EXPECT_EQ(Seen, 2);
	EXPECT_FALSE(Samples.Record(103, false, 56, [&] { return Actual; }));
}

TEST(QpiSamples, RealChangesKeepTheFirstAndLastVisibleOutcomesOfOneInputTick)
{
	CQpiSamples Samples;
	Samples.Bind(0, 3, 100);
	int Reads = 0;
	CNetObj_PlayerInput Input{};
	SQpiOutcome Prediction{};
	Prediction.m_X = 5;
	const auto Read = [&] {
		++Reads;
		return Prediction;
	};
	ASSERT_TRUE(Samples.RecordPreview(102, 22, 9, Input, Read));
	EXPECT_FALSE(Samples.RecordPreview(102, 23, 9, Input, Read));
	EXPECT_EQ(Reads, 1);
	Input.m_Hook = 1;
	Prediction.m_HookState = HOOK_FLYING;
	EXPECT_FALSE(Samples.RecordPreview(102, 24, 10, Input, Read));
	Input.m_Hook = 0;
	Prediction.m_HookState = HOOK_IDLE;
	Prediction.m_X = 1;
	EXPECT_FALSE(Samples.RecordPreview(102, 25, 11, Input, Read));
	int Seen = 0;
	Samples.Confirm(0, 3, 102, Prediction, [&](uint64_t Frame, bool Ahead, const CQpiSamples::SResult &Result) {
		++Seen;
		EXPECT_TRUE(Ahead);
		EXPECT_EQ(Frame, 22u);
		EXPECT_EQ(Result.m_Distance, 4.0f);
		EXPECT_EQ(Result.m_LastPreview.m_Distance, 0.0f);
		EXPECT_EQ(Result.m_LastPreview.m_HookError, 0);
		EXPECT_EQ(Result.m_ActionChanged, 1);
	});
	EXPECT_EQ(Seen, 1);
	EXPECT_FALSE(Samples.RecordPreview(102, 26, 12, Input, Read));
	EXPECT_EQ(Reads, 3);
}

TEST(QpiSamples, CorrectedSimulationWithoutANewActionIsIndependentOfPreviousLife)
{
	CQpiSamples Samples;
	Samples.Bind(0, 3, 200);
	CNetObj_PlayerInput Input{};
	SQpiOutcome Prediction{};
	auto Read = [&] { return Prediction; };
	ASSERT_TRUE(Samples.RecordPreview(204, 42, 1, Input, Read));
	Input.m_Direction = -1;
	EXPECT_FALSE(Samples.RecordPreview(204, 43, 2, Input, Read));
	Samples.Reset();
	Samples.Bind(0, 3, 201);
	ASSERT_TRUE(Samples.RecordPreview(204, 45, 2, Input, Read));
	Input.m_TargetX = 3;
	Prediction.m_X = 20;
	EXPECT_FALSE(Samples.RecordPreview(204, 46, 3, Input, Read));
	int Seen = 0;
	Samples.Confirm(0, 3, 204, {}, [&](uint64_t Frame, bool, const CQpiSamples::SResult &Result) {
		++Seen;
		EXPECT_EQ(Frame, 45u);
		EXPECT_EQ(Result.m_Distance, 0.0f);
		EXPECT_EQ(Result.m_LastPreview.m_Distance, 20.0f);
		EXPECT_EQ(Result.m_ActionChanged, 0);
	});
	EXPECT_EQ(Seen, 1);
}

TEST(QpiSamples, NewLifeDummyRewindAndOldSlotsNeverCrossMatch)
{
	CQpiSamples Samples;
	const auto Read = [] { return SQpiOutcome{}; };
	const auto Unexpected = [](uint64_t, bool, CQpiSamples::SResult) { ADD_FAILURE(); };
	Samples.Bind(0, 4, 100);
	ASSERT_TRUE(Samples.Record(102, false, 5, Read));
	Samples.Confirm(1, 4, 102, Read(), Unexpected);
	ASSERT_TRUE(Samples.Record(105, false, 6, Read));
	Samples.Confirm(1, 8, 105, Read(), Unexpected);
	ASSERT_TRUE(Samples.Record(107, false, 7, Read));
	Samples.Bind(1, 8, 80);
	Samples.Confirm(1, 8, 107, Read(), Unexpected);
	ASSERT_TRUE(Samples.Record(108, true, 8, Read));
	Samples.Reset();
	Samples.Confirm(1, 8, 108, Read(), Unexpected);
	EXPECT_FALSE(Samples.Record(108 + SERVER_TICK_SPEED * 2, false, 10, Read));
}

TEST(QpiSamples, MissingServerFreezeFlagsRemainUnknown)
{
	CQpiSamples Samples;
	Samples.Bind(0, 1, 20);
	SQpiOutcome Predicted{};
	Predicted.m_Freeze.m_Known = true;
	Predicted.m_Freeze.m_Remaining = 5;
	ASSERT_TRUE(Samples.Record(21, false, 1, [&] { return Predicted; }));
	bool Confirmed = false;
	Samples.Confirm(0, 1, 21, {}, [&](uint64_t, bool, CQpiSamples::SResult Result) {
		Confirmed = true;
		EXPECT_EQ(Result.m_FreezeError, -1);
	});
	EXPECT_TRUE(Confirmed);
}

TEST(QpiClock, DisconnectingAnUnidentifiedActiveDummyDiscardsItsTimeline)
{
	CQpiClock Clock;
	Clock.Bind(1, 3, 200);
	ASSERT_TRUE(Clock.Record(204, [] { return SQpiOutcome{}; }));
	Clock.ObserveArrival(1, 204, -10);
	Clock.Publish(204, 0.0f);
	ASSERT_LT(Clock.Lead(1.0f), 1.0f);
	Clock.Disconnect(1, -1);
	Clock.Bind(1, 3, 202);
	EXPECT_FALSE(Clock.Confirm(204, [](int) { return std::optional{SQpiOutcome{}}; }));
	Clock.Publish(205, 0.0f);
	EXPECT_FLOAT_EQ(Clock.Lead(1.0f), 1.0f);
}

TEST(QpiClock, DisconnectingInactiveDummyRetainsLocalAndOtherPeerEvidence)
{
	CQpiClock Clock;
	Clock.Bind(0, 3, 200);
	ASSERT_TRUE(Clock.Record(204, [] { return SQpiOutcome{}; }));
	Clock.RecordPeer(204, 5, {});
	Clock.RecordPeer(204, 7, {});
	Clock.Disconnect(1, 5);
	int Reads = 0;
	EXPECT_TRUE(Clock.Confirm(204, [&](int Id) {
		++Reads;
		EXPECT_TRUE(Id == 3 || Id == 7);
		return std::optional{SQpiOutcome{}};
	}));
	EXPECT_EQ(Reads, 2);
}

TEST(QpiClock, RewoundPredictionRestartsEvenIfSnapshotMovesForward)
{
	CQpiClock Clock;
	const auto Read = [](int) { return std::optional{SQpiOutcome{}}; };
	Clock.Bind(0, 7, 210);
	ASSERT_TRUE(Clock.Record(216, [] { return SQpiOutcome{}; }));
	Clock.ObserveArrival(0, 222, -5);
	Clock.Publish(222, 0.0f);
	EXPECT_FALSE(Clock.Bind(0, 7, 211, 222));
	ASSERT_LT(Clock.Lead(1.0f), 1.0f);
	EXPECT_TRUE(Clock.Bind(0, 7, 212, 215));
	EXPECT_FLOAT_EQ(Clock.Lead(1.0f), 1.0f);
	EXPECT_FALSE(Clock.Confirm(216, Read));
	Clock.ObserveArrival(0, 217, -5);
	Clock.Publish(217, 0.0f);
	EXPECT_LT(Clock.Lead(1.0f), 1.0f);
}

TEST(QpiClock, ReliableCorrectionsKeepReversalsAndRepeatedHooksAtConstantSpeed)
{
	CQpiClock Clock;
	Clock.Bind(0, 2, 100);
	for(int Tick = 101; Tick <= 180; ++Tick)
	{
		SQpiOutcome Expected{};
		Expected.m_VelX = (Tick % 2 ? 1 : -1) * 2560;
		Expected.m_HookState = Tick % 2 ? HOOK_FLYING : HOOK_IDLE;
		ASSERT_TRUE(Clock.Record(Tick, [&] { return Expected; }));
		ASSERT_TRUE(Clock.Confirm(Tick, [&](int) { return std::optional{Expected}; }));
		Clock.ObserveArrival(0, Tick, 9);
		Clock.Publish(Tick, 1.0f);
		for(float Fraction : {0.0f, 0.2f, 0.75f, 1.0f})
			EXPECT_FLOAT_EQ(Clock.Lead(Fraction), 1.0f);
	}
	Clock.ObserveArrival(0, 181, -2);
	Clock.Publish(181, 1.0f);
	EXPECT_LT(Clock.Lead(1.0f), 1.0f);
	EXPECT_GE(Clock.Lead(1.0f), 0.9375f);
}

TEST(QpiClock, ConfirmedTrajectoryDoesNotJumpWhenSnapshotArrivesExactlyAtTheRenderedTick)
{
	CQpiClock Clock;
	Clock.Bind(0, 1, 308);
	Clock.Publish(310, 0.0f);
	auto Position = [&](int Tick, float Fraction) {
		const auto Phase = CClientSceneTime::SPhase::Sample(Fraction, Clock.Lead(Fraction));
		return 10.0f * Phase.Elapsed(Tick, 308);
	};
	const float Before = Position(310, .84f);
	EXPECT_FALSE(Clock.Bind(0, 1, 310, 310));
	Clock.Publish(310, 1.0f);
	const float After = Position(310, .86f);
	EXPECT_NEAR(After - Before, .2f, 0.00001f);
	const float Boundary = Position(310, 1.0f);
	Clock.Publish(311, 0.0f);
	EXPECT_FLOAT_EQ(Boundary, Position(311, 0.0f));
}

TEST(QpiClock, ConfirmedActionsSkipOnlyPhysicallyIrrelevantDelayedBranches)
{
	CQpiClock Full;
	Full.Bind(0, 1, 100);
	EXPECT_TRUE(Full.NeedsBranch(101));
	ASSERT_TRUE(Full.Record(101, [] { return SQpiOutcome{}; }));
	ASSERT_TRUE(Full.Confirm(101, [](int) { return std::optional{SQpiOutcome{}}; }));
	EXPECT_TRUE(Full.NeedsBranch(102));
	Full.ObserveArrival(0, 101, 10);
	EXPECT_FALSE(Full.NeedsBranch(102));
	EXPECT_TRUE(Full.NeedsBranch(101 + SERVER_TICK_SPEED / 2));
	// 最后一拍仍有可靠回报。已发动作需要留历史，尚未发出的准星不用提前模拟回报过期。
	EXPECT_FALSE(Full.NeedsPreviewBranch(101 + SERVER_TICK_SPEED / 2));
	EXPECT_TRUE(Full.NeedsPreviewBranch(102 + SERVER_TICK_SPEED / 2));
	auto Filtered = Full;
	for(int Tick = 102; Tick <= 200; ++Tick)
	{
		if(Tick == 104 || Tick == 141)
		{
			Full.ObserveArrival(0, Tick, 1);
			Filtered.ObserveArrival(0, Tick, 1);
			EXPECT_TRUE(Filtered.NeedsBranch(Tick));
		}
		const float Difference = Tick % 3 == 0 ? 0.8f : 1.0f;
		Full.Publish(Tick, Difference);
		Filtered.Publish(Tick, Filtered.NeedsBranch(Tick) ? Difference : 0.0f);
		for(float Intra : {0.0f, 0.25f, 1.0f})
			EXPECT_FLOAT_EQ(Full.Lead(Intra), Filtered.Lead(Intra));
	}
}

TEST(QpiClock, LastReliableActionCannotResurfaceWhenFeedbackExpires)
{
	CQpiClock Clock;
	Clock.Bind(0, 1, 70);
	ASSERT_TRUE(Clock.Record(71, [] { return SQpiOutcome{}; }));
	ASSERT_TRUE(Clock.Confirm(71, [](int) { return std::optional{SQpiOutcome{}}; }));
	Clock.ObserveArrival(0, 71, 8);
	int Tick = 72;
	ASSERT_FALSE(Clock.NeedsBranch(Tick));
	while(Tick < 100 && !Clock.NeedsBranch(Tick))
		++Tick;
	ASSERT_LT(Tick, 100);
	Clock.Publish(Tick - 1, 1.0f);
	for(; Tick < 120; ++Tick)
	{
		Clock.Publish(Tick, 0.0f);
		EXPECT_FLOAT_EQ(Clock.Lead(1.0f), 1.0f);
	}
}

TEST(QpiFreezeClock, CrossingFromAheadToHistoryDoesNotMoveTheCameraBackOneTick)
{
	CQpiClock Clock;
	Clock.Bind(0, 1, 94);
	Clock.Publish(100, 0.0f);
	float Last = Clock.PresentationOffset(1.0f);
	ASSERT_FLOAT_EQ(Last, 1.0f);
	for(int Tick = 101; Tick <= 116; ++Tick)
	{
		Clock.Publish(Tick, 0.0f, Clock.BeginAdvance(), 2.0f);
		EXPECT_FLOAT_EQ(Clock.PresentationOffset(0.0f), Last);
		for(int Frame = 1; Frame <= 64; ++Frame)
		{
			const float Phase = Frame / 64.0f;
			const float Current = Phase + Clock.PresentationOffset(Phase);
			EXPECT_GE(Current, Last);
			Last = Current;
		}
		Last = Clock.PresentationOffset(1.0f);
	}
	EXPECT_FLOAT_EQ(Last, -2.0f);
	EXPECT_FLOAT_EQ(Clock.Lead(1.0f), 1.0f);
}

TEST(QpiFreezeClock, ReaimsAndGroupedTicksDoNotCompoundTheFreezeDelay)
{
	CQpiClock Every, Grouped;
	for(auto *pClock : {&Every, &Grouped})
	{
		pClock->Bind(0, 1, 50);
		pClock->Publish(55, 0.0f);
		pClock->Publish(56, 0.0f, pClock->BeginAdvance(), 3.0f);
	}
	for(int Tick = 57; Tick <= 64; ++Tick)
		Every.Publish(Tick, 0.0f, Every.BeginAdvance(), 3.0f);
	for(int Repeat = 0; Repeat < 40; ++Repeat)
		Grouped.Publish(64, 0.0f, Grouped.BeginAdvance(), 3.0f);
	for(float Phase : {0.0f, 0.3f, 0.5f, 1.0f})
		EXPECT_FLOAT_EQ(Every.PresentationOffset(Phase), Grouped.PresentationOffset(Phase));
}

TEST(QpiFreezeClock, EnteringFreezeInsideACatchUpAdvancesEachObservedIntervalExactlyOnce)
{
	CQpiClock Every, Grouped;
	for(auto *pClock : {&Every, &Grouped})
	{
		pClock->Bind(0, 1, 50);
		pClock->Publish(55, 0.0f);
	}
	const auto Lag = [](float Amount) { return 2.0f * (1.0f - Amount); };
	CQpiClock::CReplay Replay;
	Replay.Record(56, 0.0f, {44, 1});
	Replay.Record(57, 0.0f, {43, 2});
	EXPECT_FLOAT_EQ(Grouped.PresentationOffset(1.0f), 1.0f);
	Replay.Publish(Grouped, 58, 0.0f, {42, 3}, 0, 10, Lag);
	Every.Publish(56, 0.0f, Every.BeginAdvance(), 0.2f);
	Every.Publish(57, 0.0f, Every.BeginAdvance(), 0.4f);
	Every.Publish(58, 0.0f, Every.BeginAdvance(), 0.6f);
	EXPECT_FLOAT_EQ(Grouped.PresentationOffset(0.0f), 0.5f);
	EXPECT_FLOAT_EQ(Grouped.PresentationOffset(1.0f), 0.25f);
	for(float Phase : {0.0f, 0.25f, 0.75f, 1.0f})
		EXPECT_FLOAT_EQ(Grouped.PresentationOffset(Phase), Every.PresentationOffset(Phase));

	CQpiClock::CReplay Reaim;
	Reaim.Publish(Grouped, 58, 0.0f, {42, 3}, 0, 10, Lag);
	EXPECT_FLOAT_EQ(Grouped.PresentationOffset(1.0f), 0.25f);
}

TEST(QpiFreezeClock, SharedThawProjectionKeepsTheFirstAliveStepAndReleasesWithoutDelay)
{
	CQpiClock Every, Grouped;
	for(auto *pClock : {&Every, &Grouped})
	{
		pClock->Bind(0, 1, 50);
		pClock->Publish(55, 0.0f, pClock->BeginAdvance(), 1.0f);
	}
	CQpiClock::CReplay Replay;
	Replay.Record(56, 0.0f, {6, 5});
	Replay.Record(57, 0.0f, {5, 5});
	// 末拍外推已恢复 3，前两拍的外推终点依次还没解冻、刚恢复操作。
	Replay.Publish(Grouped, 58, 0.0f, {4, 4}, 3, 5, [](float Amount) { return 1.0f - Amount; });
	Every.Publish(56, 0.0f, Every.BeginAdvance(), 1.0f);
	Every.Publish(57, 0.0f, Every.BeginAdvance(), 0.6f);
	Every.Publish(58, 0.0f, Every.BeginAdvance(), 0.2f);
	for(float Phase : {0.0f, 0.5f, 1.0f})
		EXPECT_FLOAT_EQ(Grouped.PresentationOffset(Phase), Every.PresentationOffset(Phase));
	CQpiClock::CReplay Thaw;
	Thaw.Record(59, 0.0f, {3, 3});
	Thaw.Publish(Grouped, 60, 0.0f, {}, 0, 5, [](float Amount) { return 1.0f - Amount; });
	EXPECT_FLOAT_EQ(Grouped.PresentationOffset(0.0f), 0.0f);
	EXPECT_FLOAT_EQ(Grouped.PresentationOffset(1.0f), Grouped.Lead(1.0f));
}

TEST(QpiFreezeClock, AbortedReplayAndMissingSamplesCannotStartAFictitiousFreeze)
{
	CQpiClock Clock;
	Clock.Bind(0, 1, 50);
	Clock.Publish(55, 0.0f);
	auto Pending = Clock.BeginAdvance();
	Clock.Advance(Pending, 56, 0.5f, 2.0f);
	Clock.Advance(Pending, 57, 1.0f, 3.0f);
	EXPECT_FLOAT_EQ(Clock.PresentationOffset(1.0f), 1.0f);
	CQpiClock::CReplay Newer;
	int Reads = 0;
	Newer.Record(58, 0.0f, {});
	Newer.Publish(Clock, 59, 0.0f, {11, 1}, 0, 5, [&](float Amount) {
		++Reads;
		return 1.0f - Amount;
	});
	EXPECT_EQ(Reads, 1);
	EXPECT_FLOAT_EQ(Clock.PresentationOffset(0.0f), 1.0f);
	EXPECT_FLOAT_EQ(Clock.PresentationOffset(1.0f), 0.75f);
	Clock.Publish(57, 1.0f, Pending, 3.0f);
	EXPECT_FLOAT_EQ(Clock.PresentationOffset(1.0f), 0.75f);
}

TEST(QpiFreezeClock, ThawReleasesTheActualInputImmediatelyAndSwitchingViewDropsTheRamp)
{
	CQpiClock Clock;
	Clock.Bind(0, 5, 80);
	Clock.Publish(82, 0.0f, Clock.BeginAdvance(), 2.0f);
	EXPECT_FLOAT_EQ(Clock.PresentationOffset(0.0f), -2.0f);
	Clock.Publish(83, 0.0f);
	EXPECT_FLOAT_EQ(Clock.PresentationOffset(0.0f), 0.0f);
	EXPECT_GT(Clock.PresentationOffset(0.1f), 0.0f);
	EXPECT_FLOAT_EQ(Clock.PresentationOffset(1.0f), Clock.Lead(1.0f));
	Clock.Publish(84, 0.0f, Clock.BeginAdvance(), 2.0f);
	EXPECT_FLOAT_EQ(Clock.PresentationOffset(0.0f), 1.0f);
	Clock.Bind(1, 2, 81);
	Clock.Publish(85, 0.0f);
	EXPECT_FLOAT_EQ(Clock.PresentationOffset(0.0f), 1.0f);
}

namespace
{
	CNetObj_CharacterCore Slide(int X, int Direction)
	{
		CNetObj_CharacterCore Core{};
		Core.m_X = X;
		Core.m_VelX = X * 256;
		Core.m_HookedPlayer = -1;
		Core.m_HookState = HOOK_IDLE;
		Core.m_Direction = Direction;
		return Core;
	}
} // namespace

TEST(QpiMotion, LateBrakeUsesOnlyTheRemainingIntervalAtEitherRenderRate)
{
	for(int Sign : {-1, 1})
	{
		const auto Start = Slide(0, Sign);
		const auto Run = Slide(Sign * 10, Sign);
		const auto Stop = Slide(Sign * 5, 0);
		CQpiMotion Sparse;
		Sparse.Publish(81, 2, Start, Run);
		EXPECT_FLOAT_EQ(Sparse.Sample(0.75f, Sign * 7.5f), Sign * 7.5f);
		Sparse.Publish(81, 2, Start, Stop);
		EXPECT_FLOAT_EQ(Sparse.Sample(0.75f, Sign * 3.75f), Sign * 7.5f);
		CQpiMotion Dense = Sparse;
		for(int i = 1; i <= 100; ++i)
		{
			const float Phase = 0.75f + i / 1024.0f;
			Dense.Publish(81, 2, Start, Stop);
			Dense.Sample(Phase, Sign * 5.0f * Phase);
		}
		EXPECT_FLOAT_EQ(Sparse.Sample(0.875f, Sign * 4.375f), Sign * 6.25f);
		EXPECT_FLOAT_EQ(Dense.Sample(0.875f, Sign * 4.375f), Sign * 6.25f);
		EXPECT_FLOAT_EQ(Dense.Sample(1.0f, Sign * 5.0f), Sign * 5.0f);
		auto Next = Slide(Sign * 7, 0);
		Next.m_VelX = Sign * 2 * 256;
		Sparse.Publish(82, 2, Stop, Next);
		EXPECT_FLOAT_EQ(Sparse.Sample(0.25f, Sign * 5.5f), Sign * 5.5f);
	}
}

TEST(QpiMotion, EqualHeightWithoutAFloorOrWithANewVerticalOriginCannotInheritABrake)
{
	const auto Start = Slide(0, 1);
	auto Residue = Start;
	Residue.m_VelY = 128;
	const auto Run = Slide(10, 1);
	const auto Stop = Slide(5, 0);
	CQpiMotion Motion;
	Motion.Publish(30, 1, Residue, Run);
	Motion.Sample(0.75f, 7.5f);
	Motion.Publish(30, 1, Residue, Stop);
	EXPECT_FLOAT_EQ(Motion.Sample(0.75f, 3.75f), 3.75f);
	Motion.Reset();
	Motion.Publish(30, 1, Residue, Run);
	Motion.Sample(0.75f, 7.5f);
	Motion.Publish(30, 1, Start, Stop);
	EXPECT_FLOAT_EQ(Motion.Sample(0.75f, 3.75f), 3.75f);
}

TEST(QpiFrame, ABrakeFollowsTheSameSegmentAcrossTheAdaptiveClockBoundary)
{
	for(int Sign : {-1, 1})
	{
		CQpiClock Clock;
		Clock.Bind(0, 2, 95);
		Clock.ObserveArrival(0, 100, 0);
		Clock.Publish(100, 0.0f);
		const float Boundary = Clock.PresentationOffset(1.0f);
		ASSERT_GT(Boundary, 0.0f);
		ASSERT_LT(Boundary, 1.0f);
		const auto Start = Slide(0, Sign);
		const auto Run = Slide(10 * Sign, Sign);
		const auto Stop = Slide(5 * Sign, 0);
		auto Next = Slide(8 * Sign, 0);
		Next.m_VelX = 3 * Sign * 256;
		CQpiFrame Frame;
		auto Publish = [&](int Tick, const auto &From, const auto &To) {
			CCharacterCore Source{};
			Source.Reset();
			Source.Read(&From);
			Source.m_ActiveWeapon = WEAPON_HAMMER;
			Frame.Begin();
			Frame.Track(2, -1, -1, -1, -1, -1);
			Frame.Publish(Tick, 2, false, [&](int, auto &Out) {
				Out.m_Core = To;
				Out.m_Weapon = WEAPON_HAMMER; }, &Source, 0);
		};
		const auto Press = CClientSceneTime::SPhase::Sample(0.75f, Clock.PresentationOffset(0.75f));
		ASSERT_TRUE(Press.m_Ahead);
		Publish(100, Start, Run);
		const float Last = Frame.LocalX(Press.m_Intra, Run.m_X * Press.m_Intra, Boundary);
		Publish(100, Start, Stop);
		EXPECT_FLOAT_EQ(Frame.LocalX(Press.m_Intra, Stop.m_X * Press.m_Intra, Boundary), Last);
		const float End = Frame.LocalX(Boundary, Stop.m_X * Boundary, Boundary);
		ASSERT_NE(End, Stop.m_X * Boundary);
		Clock.Publish(101, 0.0f);
		const auto Resume = CClientSceneTime::SPhase::Sample(0.0f, Clock.PresentationOffset(0.0f));
		ASSERT_FALSE(Resume.m_Ahead);
		ASSERT_FLOAT_EQ(Resume.m_Intra, Boundary);
		Publish(101, Stop, Next);
		EXPECT_FLOAT_EQ(Frame.RegularX(Resume.m_Intra, Stop.m_X * Resume.m_Intra, Start, Stop, Resume.m_Intra), End);
		// 同拍重新发布未改变两个物理端点，不能反复消耗剩余路程。
		Publish(101, Stop, Next);
		const float Mid = (Boundary + 1.0f) * 0.5f;
		EXPECT_FLOAT_EQ(Frame.RegularX(Mid, Stop.m_X * Mid, Start, Stop, Boundary), (End + Stop.m_X) * 0.5f);
		EXPECT_FLOAT_EQ(Frame.LocalX(0.0f, Stop.m_X, Clock.PresentationOffset(1.0f)), Stop.m_X);
		EXPECT_FLOAT_EQ(Frame.RegularX(Mid, Stop.m_X * Mid, Start, Stop, Boundary), Stop.m_X * Mid);
	}
}

TEST(QpiMotion, APartialSegmentIsDiscardedByCorrectionsHooksRewindOrControlChanges)
{
	const auto Start = Slide(0, 1);
	const auto Stop = Slide(5, 0);
	auto Next = Slide(8, 0);
	Next.m_VelX = 3 * 256;
	CQpiMotion Brake;
	Brake.Publish(17, 4, Start, Slide(10, 1));
	Brake.Sample(0.625f, 6.25f, 0.75f);
	Brake.Publish(17, 4, Start, Stop);
	const float Last = Brake.Sample(0.75f, 3.75f, 0.75f);
	ASSERT_NE(Last, 3.75f);
	auto Resume = [&](const auto &Future, int Tick = 18, int Owner = 4) {
		auto Motion = Brake;
		Motion.Publish(Tick, Owner, Stop, Future);
		return Motion;
	};
	auto Sample = [&](CQpiMotion Motion) {
		return Motion.SampleRegular(0.75f, 3.75f, Start, Stop, 0.75f);
	};
	EXPECT_FLOAT_EQ(Sample(Resume(Next)), Last);
	auto Rest = Stop;
	Rest.m_VelX = 0;
	EXPECT_FLOAT_EQ(Sample(Resume(Rest)), Last);
	EXPECT_FLOAT_EQ(Sample(Resume(Next, 19)), 3.75f);
	EXPECT_FLOAT_EQ(Sample(Resume(Next, 18, 3)), 3.75f);
	auto Hook = Next;
	Hook.m_HookState = HOOK_FLYING;
	EXPECT_FLOAT_EQ(Sample(Resume(Hook)), 3.75f);
	auto Step = Next;
	Step.m_Y += 1;
	EXPECT_FLOAT_EQ(Sample(Resume(Step)), 3.75f);
	auto Corrected = Start;
	Corrected.m_VelX += 1;
	auto Motion = Resume(Next);
	EXPECT_FLOAT_EQ(Motion.SampleRegular(0.75f, 3.75f, Corrected, Stop, 0.75f), 3.75f);
	EXPECT_FLOAT_EQ(Sample(Motion), 3.75f);
	Corrected = Stop;
	Corrected.m_X -= 1;
	EXPECT_FLOAT_EQ(Resume(Next).SampleRegular(0.75f, 3.0f, Start, Corrected, 0.75f), 3.0f);
	EXPECT_FLOAT_EQ(Resume(Next).SampleRegular(0.8f, 4.0f, Start, Stop, 0.8f), 4.0f);
	EXPECT_FLOAT_EQ(Resume(Next).SampleRegular(0.7f, 3.5f, Start, Stop, 0.75f), 3.5f);
	Motion = Resume(Next);
	Motion.Reset();
	EXPECT_FLOAT_EQ(Sample(Motion), 3.75f);
}

TEST(QpiMotion, ReversalKeepsSlidingButPressAndRealDirectionChangeRespondImmediately)
{
	const auto Start = Slide(0, 1);
	CQpiMotion Motion;
	Motion.Publish(30, 1, Start, Slide(10, 1));
	Motion.Sample(0.25f, 2.5f);
	Motion.Publish(30, 1, Start, Slide(8, -1));
	EXPECT_FLOAT_EQ(Motion.Sample(0.625f, 5.0f), 5.25f);
	Motion.Publish(30, 1, Start, Slide(10, 1));
	EXPECT_FLOAT_EQ(Motion.Sample(0.75f, 7.5f), 7.5f);
	Motion.Publish(30, 1, Start, Slide(-2, -1));
	EXPECT_FLOAT_EQ(Motion.Sample(0.875f, -1.75f), -1.75f);
}

TEST(QpiMotion, OverlapBetweenOpposingKeysKeepsTheLastDisplayedPosition)
{
	for(const int Sign : {-1, 1})
	{
		const auto Start = Slide(0, Sign);
		const auto Reverse = Slide(8 * Sign, -Sign);
		CQpiMotion Combined;
		Combined.Publish(31, 1, Start, Slide(10 * Sign, Sign));
		Combined.Sample(0.75f, 7.5f * Sign);
		CQpiMotion Split = Combined;
		Split.Publish(31, 1, Start, Slide(5 * Sign, 0));
		EXPECT_FLOAT_EQ(Split.Sample(0.75f, 3.75f * Sign), 7.5f * Sign);
		Split.Publish(31, 1, Start, Reverse);
		Combined.Publish(31, 1, Start, Reverse);
		for(float Phase : {0.75f, 0.8f, 0.975f})
		{
			const float Raw = 8 * Phase * Sign;
			EXPECT_FLOAT_EQ(Combined.Sample(Phase, Raw), Split.Sample(Phase, Raw));
		}
		Split.Publish(31, 1, Start, Slide(10 * Sign, Sign));
		EXPECT_FLOAT_EQ(Split.Sample(0.98f, 9.8f * Sign), 9.8f * Sign);
	}
}

TEST(QpiMotion, ContinuedBrakingReanchorsButAnUnrelatedPhysicalChangeDoesNot)
{
	const auto Start = Slide(0, 1);
	CQpiMotion Motion;
	Motion.Publish(52, 1, Start, Slide(10, 1));
	Motion.Sample(0.75f, 7.5f);
	Motion.Publish(52, 1, Start, Slide(5, 0));
	const float Last = Motion.Sample(0.76f, 3.8f);
	Motion.Publish(52, 1, Start, Slide(8, -1));
	EXPECT_FLOAT_EQ(Motion.Sample(0.76f, 6.08f), Last);
	Motion.Publish(52, 1, Start, Slide(7, -1));
	EXPECT_FLOAT_EQ(Motion.Sample(0.8f, 5.6f), 5.6f);
}

TEST(QpiMotion, PhysicalCorrectionsSlotChangesAndBackwardsTimeCancelTheAnchor)
{
	const auto Start = Slide(0, 1);
	const auto Stop = Slide(5, 0);
	CQpiMotion Run;
	Run.Publish(15, 2, Start, Slide(10, 1));
	Run.Sample(0.75f, 7.5f);
	auto Check = [&](const auto &From, const auto &To, int Id = 2) {
		CQpiMotion Motion = Run;
		Motion.Publish(15, Id, From, To);
		EXPECT_FLOAT_EQ(Motion.Sample(0.8f, 4.0f), 4.0f);
	};
	Check(Start, Stop, 3);
	auto Changed = Start;
	Changed.m_VelX = 1;
	Check(Changed, Stop);
	Changed = Stop;
	Changed.m_HookState = HOOK_FLYING;
	Check(Start, Changed);
	Changed = Stop;
	Changed.m_VelX = 0;
	Check(Start, Changed);
	Changed = Stop;
	Changed.m_Y = 1;
	Check(Start, Changed);
	Check(Start, Slide(100, 0));
	Run.Publish(15, 2, Start, Stop);
	EXPECT_FLOAT_EQ(Run.Sample(0.5f, 2.5f), 2.5f);
}

TEST(QpiFrame, LocalBrakingNeverPullsAPartnerOrShiftsFreezeOrTuneBoundaries)
{
	CCharacterCore Start{};
	Start.Reset();
	Start.m_ActiveWeapon = WEAPON_HAMMER;
	CQpiFrame Frame;
	auto Publish = [&](int End, bool Linked, bool Frozen, int Zone) {
		Frame.Begin();
		Frame.Track(2, -1, -1, -1, -1, -1);
		if(Linked)
			Frame.Track(3, 2, 2, 2, -1, -1);
		Frame.Publish(41, 2, true, [&](int, auto &Out) {
			Out.m_Core = Slide(End, End == 10 ? 1 : 0);
			Out.m_TuneZone = Zone;
			Out.m_Frozen = Frozen;
			Out.m_Weapon = WEAPON_HAMMER; }, &Start, 0);
	};
	auto Begin = [&] {
		Frame.Reset();
		Publish(10, false, false, 0);
		EXPECT_FLOAT_EQ(Frame.LocalX(0.75f, 7.5f), 7.5f);
	};
	Begin();
	Publish(5, false, false, 0);
	EXPECT_FLOAT_EQ(Frame.LocalX(0.875f, 4.375f), 6.25f);
	ASSERT_NE(Frame.Select(2, true).Linked(), nullptr);
	EXPECT_EQ(Frame.Select(2, true).Linked()->m_Core.m_X, 5);
	Frame.Forget(2);
	EXPECT_FLOAT_EQ(Frame.LocalX(0.9f, 4.5f), 4.5f);
	Begin();
	Publish(5, true, false, 0);
	EXPECT_FLOAT_EQ(Frame.LocalX(0.875f, 4.375f), 4.375f);
	Begin();
	Publish(5, false, true, 0);
	EXPECT_FLOAT_EQ(Frame.LocalX(0.875f, 4.375f), 4.375f);
	Begin();
	Publish(5, false, false, 1);
	EXPECT_FLOAT_EQ(Frame.LocalX(0.875f, 4.375f), 4.375f);
}
