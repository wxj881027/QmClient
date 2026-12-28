#include <game/client/prediction/qpi_clock.h>
#include <game/client/prediction/qpi_frame.h>

#include <gtest/gtest.h>

TEST(QpiClock, OnlyTheEarliestPredictionAtTheIdenticalTickIsCompared)
{
	CQpiClock Clock;
	Clock.Bind(0, 7, 1000);
	SQpiOutcome Prediction{};
	Prediction.m_X = 80;
	Clock.Record(1004, Prediction);
	Prediction.m_X = 240;
	Clock.Record(1004, Prediction);
	EXPECT_FALSE(Clock.Confirm(1003, Prediction, true));
	EXPECT_TRUE(Clock.Confirm(1004, Prediction, true));
	EXPECT_FALSE(Clock.Confirm(1004, Prediction, true));
	Clock.Publish(1006, 0.0f);
	EXPECT_LT(Clock.Lead(1.0f), 1.0f);
	EXPECT_FALSE(Clock.Confirm(1004 + SERVER_TICK_SPEED * 2, Prediction, true));
}

TEST(QpiClock, IdentityAndSnapshotRewindDiscardAllOldEvidence)
{
	CQpiClock Clock;
	Clock.Bind(0, 4, 205);
	Clock.Record(210, {});
	Clock.ObserveArrival(0, 211, -5);
	Clock.Bind(1, 4, 205);
	EXPECT_FALSE(Clock.Confirm(210, {}, true));
	Clock.Publish(211, 0.0f);
	EXPECT_EQ(Clock.Lead(1.0f), 1.0f);
	Clock.Record(213, {});
	Clock.Bind(1, 5, 211);
	EXPECT_FALSE(Clock.Confirm(213, {}, true));
	Clock.Record(214, {});
	Clock.Bind(1, 5, 200);
	EXPECT_FALSE(Clock.Confirm(214, {}, true));
}

TEST(QpiClock, CorrectionRecognizesHookTargetAndOnlyUsesKnownFreezeState)
{
	CNetObj_CharacterCore Core{};
	Core.m_HookedPlayer = 3;
	const auto A = SQpiOutcome::Read(Core, true, false);
	const auto B = SQpiOutcome::Read(Core, false, false);
	EXPECT_EQ(A.Difference(B, false), 0.0f);
	EXPECT_EQ(A.Difference(B, true), 1.0f);
	Core.m_HookedPlayer = 6;
	EXPECT_EQ(A.Difference(SQpiOutcome::Read(Core, true, false), false), 1.0f);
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
		Frame.Capture(Id, -1, -1, Character);
	Character.m_Core.m_HookedPlayer = 7;
	Frame.Capture(5, 1, 6, Character);
	EXPECT_FALSE(Frame.Ready(85, 5));
	Frame.Publish(85, 5);
	EXPECT_TRUE(Frame.Ready(85, 5));
	EXPECT_FALSE(Frame.Ready(86, 5));
	EXPECT_FALSE(Frame.Ready(85, 1));
	for(int Id : {1, 5, 6, 7, 9})
		EXPECT_NE(Frame.Find(Id, false), nullptr);
	EXPECT_EQ(Frame.Find(2, false), nullptr);
	EXPECT_NE(Frame.Find(2, true), nullptr);
	EXPECT_EQ(Frame.Find(18, true), nullptr);
	Frame.Begin();
	EXPECT_EQ(Frame.Find(5, true), nullptr);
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

TEST(QpiFrame, ARealHammerHitSurvivesReaimButThePreviousPreviewTargetDoesNot)
{
	CQpiFrame Frame;
	CQpiFrame::SCharacter Character{};
	Character.m_Core.m_HookedPlayer = -1;
	Frame.BeginRegular(601, 3).Link(3, 4);
	const auto Publish = [&](int Tick, int PreviewTarget) {
		Frame.Begin(Tick, 3).Link(4, PreviewTarget);
		for(int Id : {3, 4, 5, 6})
			Frame.Capture(Id, -1, -1, Character);
		Frame.Publish(Tick, 3);
	};
	Publish(601, 5);
	EXPECT_NE(Frame.Find(5, false), nullptr);
	Publish(601, 6);
	EXPECT_NE(Frame.Find(4, false), nullptr);
	EXPECT_EQ(Frame.Find(5, false), nullptr);
	EXPECT_NE(Frame.Find(6, false), nullptr);
	Publish(602, 5);
	EXPECT_EQ(Frame.Find(4, false), nullptr);
	EXPECT_EQ(Frame.Find(5, false), nullptr);
}

TEST(QpiClock, LargeMapCoordinatesKeepSingleUnitCorrections)
{
	SQpiOutcome A{};
	A.m_X = 2147483600;
	auto B = A;
	--B.m_X;
	EXPECT_FLOAT_EQ(A.Difference(B, false), 1.0f / 14.0f);
}
