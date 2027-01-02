#include <game/client/prediction/qpi_clock.h>
#include <game/client/prediction/qpi_frame.h>
#include <game/gamecore.h>

#include <gtest/gtest.h>

#include <optional>

TEST(QpiInteraction, RemoteReversalsCannotDelayAnAccurateLocalPull)
{
	CQpiClock Clock;
	Clock.Bind(0, 7, 100);
	SQpiOutcome Local{}, Peer{};
	Local.m_HookState = HOOK_GRABBED;
	Local.m_HookedPlayer = 13;
	Peer.m_HookedPlayer = -1;
	for(int Tick = 101; Tick <= 130; ++Tick)
	{
		Local.m_X += 3;
		Local.m_VelX += 64;
		Peer.m_X -= 7;
		Peer.m_VelX = -7 * 256;
		ASSERT_TRUE(Clock.Record(Tick, [&] { return Local; }));
		Clock.RecordPeer(Tick, 13, Peer);
		Clock.ObserveArrival(0, Tick, 10);
		auto Reversed = Peer;
		Reversed.m_X += 10;
		Reversed.m_VelX = 3 * 256;
		ASSERT_TRUE(Clock.Confirm(Tick, [&](int Id) { return std::optional{Id == 7 ? Local : Reversed}; }));
		Clock.Publish(Tick, 1.0f);
		EXPECT_FLOAT_EQ(Clock.Lead(1.0f), 1.0f);
	}
}

TEST(QpiInteraction, AnIncomingHookOrLocalImpulseStillChangesTheClock)
{
	for(bool Incoming : {false, true})
	{
		CQpiClock Clock;
		Clock.Bind(0, 7, 100);
		SQpiOutcome Before{};
		Before.m_HookedPlayer = -1;
		ASSERT_TRUE(Clock.Record(105, [&] { return Before; }));
		Clock.RecordPeer(105, 13, Before);
		Clock.ObserveArrival(0, 105, 12);
		ASSERT_TRUE(Clock.Confirm(105, [&](int Id) {
			auto Actual = Before;
			if(Incoming && Id == 13)
			{
				Actual.m_HookState = HOOK_GRABBED;
				Actual.m_HookedPlayer = 7;
			}
			if(!Incoming && Id == 7)
				Actual.m_VelY = -8 * 256;
			return std::optional{Actual};
		}));
		Clock.Publish(106, 0.0f);
		EXPECT_LT(Clock.Lead(1.0f), 1.0f);
	}
}

TEST(QpiInteraction, AnIsolatedContactRecoversButRepeatedErrorsAndLatePacketsStayVisible)
{
	CQpiClock Brief, Repeated, Late, Target;
	for(auto *pClock : {&Brief, &Repeated, &Late, &Target})
	{
		pClock->Bind(0, 7, 100);
		SQpiOutcome Expected{};
		Expected.m_HookedPlayer = 13;
		Expected.m_HookState = HOOK_GRABBED;
		for(int Tick = 101; Tick <= 120; ++Tick)
		{
			ASSERT_TRUE(pClock->Record(Tick, [&] { return Expected; }));
			pClock->RecordPeer(Tick, 13, {});
			pClock->ObserveArrival(0, Tick, pClock == &Late ? -1 : 10);
			auto Actual = Expected;
			if(Tick == 101 || pClock == &Repeated)
				Actual.m_VelY = 8 * 256;
			if(Tick == 101 && pClock == &Target)
				Actual.m_HookedPlayer = 4;
			ASSERT_TRUE(pClock->Confirm(Tick, [&](int Id) { return std::optional{Id == 7 ? Actual : SQpiOutcome{}}; }));
			pClock->Publish(Tick, 0.0f);
			if(Tick == 101)
				EXPECT_LT(pClock->Lead(1.0f), 1.0f);
		}
	}
	EXPECT_FLOAT_EQ(Brief.Lead(1.0f), 1.0f);
	for(const auto *pClock : {&Repeated, &Late, &Target})
		EXPECT_LT(pClock->Lead(1.0f), Brief.Lead(1.0f));
}

TEST(QpiInteraction, ALongerUnobservedIntervalKeepsRealImpulseRiskForLonger)
{
	const auto LeadAfterPull = [](int Horizon) {
		CQpiClock Clock;
		Clock.Bind(0, 0, 100);
		SQpiOutcome Expected{};
		Expected.m_HookedPlayer = 1;
		Clock.Record(101, [&] { return Expected; });
		Clock.RecordPeer(101, 1, {});
		Clock.Publish(101 + Horizon, 0.0f);
		Clock.Confirm(101, [&](int Id) {
			auto Actual = Id == 0 ? Expected : SQpiOutcome{};
			if(Id == 0)
				Actual.m_VelX = 6 * 256;
			return std::optional{Actual};
		});
		Clock.Publish(111 + Horizon, 0.0f);
		return Clock.Lead(1.0f);
	};
	EXPECT_LT(LeadAfterPull(8), LeadAfterPull(2));
}

namespace
{
	void PublishPull(CQpiFrame &Frame, int Tick, int Target)
	{
		Frame.Begin(Tick, 1);
		Frame.Track(1, -1, -1, Target, -1, -1);
		for(int Id : {2, 3})
			Frame.Track(Id, -1, -1, -1, -1, -1);
		Frame.Publish(Tick, 1, false, [](int Id, auto &Out) { Out.m_Core.m_X = Id; });
	}
}

TEST(QpiInteraction, RepeatedPullsKeepTheSamePhaseAcrossTheGapWithoutInventingContact)
{
	CQpiFrame Frame;
	PublishPull(Frame, 100, 2);
	PublishPull(Frame, 101, -1);
	PublishPull(Frame, 103, 2);
	for(int Tick = 104; Tick < 114; ++Tick)
	{
		PublishPull(Frame, Tick, 3);
		const auto Peer = Frame.Select(2, false);
		ASSERT_NE(Peer.m_pCharacter, nullptr);
		EXPECT_EQ(Peer.Linked(), nullptr);
		EXPECT_FLOAT_EQ(Peer.Phase(0.7f, 0.65f).Elapsed(Tick, Tick), Frame.Select(1, false).Phase(0.7f, 0.65f).Elapsed(Tick, Tick));
	}
	PublishPull(Frame, 114, 2);
	ASSERT_NE(Frame.Select(2, false).Linked(), nullptr);
	EXPECT_TRUE(Frame.Select(3, false).Releasing());
	float Previous = 115.0f;
	for(int Tick = 115; Tick < 145; ++Tick)
	{
		PublishPull(Frame, Tick, -1);
		const auto Peer = Frame.Select(2, false);
		if(!Peer.m_pCharacter)
			break;
		EXPECT_FLOAT_EQ(Peer.Phase(0.0f, 1.0f).Elapsed(Tick, 0), Previous);
		const float Next = Peer.Phase(1.0f, 1.0f).Elapsed(Tick, 0);
		EXPECT_GT(Next, Previous);
		Previous = Next;
	}
	EXPECT_EQ(Frame.Select(2, false).m_pCharacter, nullptr);
}

namespace
{
	void PublishPair(CQpiFrame &Frame, int Tick, bool Outgoing, bool Incoming, bool Preview)
	{
		Frame.Begin(Tick, 1);
		// 让对方先登记，验证互勾由两个常规端点共同决定，不依赖世界里的角色顺序。
		Frame.Track(2, -1, Incoming ? 1 : -1, Preview ? 1 : -1, -1, -1);
		Frame.Track(1, -1, Outgoing ? 2 : -1, Preview ? 2 : -1, -1, -1);
		Frame.Publish(Tick, 1, false, [](int, auto &) {});
	}
}

TEST(QpiInteraction, AContinuousMutualHookCanResumeAfterSeparatingWithoutHidingTheRelease)
{
	CQpiFrame Frame;
	PublishPair(Frame, 100, true, false, false);
	PublishPair(Frame, 101, true, true, false);
	PublishPair(Frame, 102, false, true, false);
	for(int Tick = 103; Tick <= 113; ++Tick)
	{
		PublishPair(Frame, Tick, false, false, false);
		const auto Peer = Frame.Select(2, false);
		ASSERT_NE(Peer.m_pCharacter, nullptr);
		EXPECT_EQ(Peer.Linked(), nullptr);
		EXPECT_EQ(Peer.m_pCharacter->m_Rescuer, -1);
		EXPECT_FLOAT_EQ(Peer.Phase(0.4f, 0.8f).Elapsed(Tick, Tick), Frame.Select(1, false).Phase(0.4f, 0.8f).Elapsed(Tick, Tick));
	}
	PublishPair(Frame, 114, true, false, false);
	EXPECT_NE(Frame.Select(2, false).Linked(), nullptr);
	for(int Tick = 115; Tick < 151; ++Tick)
		PublishPair(Frame, Tick, false, false, false);
	EXPECT_EQ(Frame.Select(2, false).m_pCharacter, nullptr);
}

TEST(QpiInteraction, RehookUsesOnlyTheUnconfirmedTicksAtSeparationAndKeepsAStableExpiry)
{
	const auto Publish = [](CQpiFrame &Frame, int Tick, bool Together, int Depth) {
		Frame.Begin(Tick, 1);
		Frame.Track(1, -1, Together ? 2 : -1, -1, -1, -1);
		Frame.Track(2, -1, Together ? 1 : -1, -1, -1, -1);
		Frame.Publish(Tick, 1, false, [](int, auto &) {}, nullptr, -1, {}, {}, Depth);
	};
	for(int Depth : {0, 3, 8, 100})
	{
		CQpiFrame Frame;
		Publish(Frame, 100, true, 1);
		Publish(Frame, 100, true, Depth);
		const int Expected = 101 + SERVER_TICK_SPEED / 4 + std::min(Depth, SERVER_TICK_SPEED / 5);
		for(int Tick = 101; Tick < Expected; ++Tick)
		{
			Publish(Frame, Tick, false, 0);
			Publish(Frame, Tick, false, 8);
			const auto Peer = Frame.Select(2, false);
			EXPECT_EQ(Peer.Linked(), nullptr);
			ASSERT_NE(Peer.m_pCharacter, nullptr);
			EXPECT_FALSE(Peer.Releasing());
		}
		Publish(Frame, Expected, false, 8);
		ASSERT_TRUE(Frame.Select(2, false).Releasing());
		for(int Tick = Expected + 1; Tick < Expected + 12; ++Tick)
			Publish(Frame, Tick, false, 9);
		EXPECT_EQ(Frame.Select(2, false).m_pCharacter, nullptr);
	}
}

TEST(QpiInteraction, ADiscardedMutualHookCannotKeepAOneWayPullInTheGroup)
{
	enum class EDiscard
	{
		REPLAY,
		FORGET,
		RESET,
		PREVIEW,
	};
	for(const auto Cause : {EDiscard::REPLAY, EDiscard::FORGET, EDiscard::RESET, EDiscard::PREVIEW})
	{
		CQpiFrame Frame;
		if(Cause == EDiscard::REPLAY)
			PublishPair(Frame, 100, true, true, true);
		if(Cause == EDiscard::FORGET || Cause == EDiscard::RESET)
		{
			PublishPair(Frame, 99, true, true, false);
			if(Cause == EDiscard::FORGET)
				Frame.Forget(2);
			else
				Frame.Reset();
		}
		PublishPair(Frame, 100, true, false, Cause == EDiscard::PREVIEW);
		for(int Tick = 101; Tick <= 109; ++Tick)
			PublishPair(Frame, Tick, false, false, false);
		EXPECT_EQ(Frame.Select(2, false).m_pCharacter, nullptr);
	}
}

TEST(QpiInteraction, PreviewOnlyRetargetAndReusedIdsCannotExtendTheNextRelease)
{
	CQpiFrame Frame;
	PublishPull(Frame, 100, 2);
	PublishPull(Frame, 101, -1);
	PublishPull(Frame, 102, 2);
	PublishPull(Frame, 102, 3);
	PublishPull(Frame, 109, -1);
	EXPECT_EQ(Frame.Select(2, false).m_pCharacter, nullptr);
	PublishPull(Frame, 110, 3);
	PublishPull(Frame, 111, -1);
	Frame.Forget(3);
	PublishPull(Frame, 112, 3);
	PublishPull(Frame, 113, -1);
	EXPECT_TRUE(Frame.Select(3, false).Releasing());
	PublishPull(Frame, 121, -1);
	EXPECT_EQ(Frame.Select(3, false).m_pCharacter, nullptr);
}

namespace
{
	struct SApproachingPair
	{
		CQpiFrame m_Frame;
		CCharacterCore m_Local{};
		CCharacterCore m_Other{};

		SApproachingPair()
		{
			m_Local.Reset();
			m_Other.Reset();
			m_Other.m_Pos = vec2(250, 0);
		}

		CQpiFrame::SView Publish(int Tick, float Step, bool Hooked = false, float LocalStep = 0.f, bool Contact = false)
		{
			return PublishSteps(Tick, vec2(LocalStep, 0), vec2(-Step, 0), Hooked, Contact);
		}

		CQpiFrame::SView PublishSteps(int Tick, vec2 LocalStep, vec2 OtherStep, bool Hooked = false, bool Contact = false)
		{
			auto &Interactions = m_Frame.Begin(Tick, 1);
			if(Contact)
				Interactions.Link(1, 2);
			m_Frame.Track(1, -1, -1, Hooked ? 2 : -1, -1, -1);
			m_Frame.Track(2, -1, -1, -1, -1, -1);
			m_Frame.Approach(2, m_Local, m_Local.m_Pos - LocalStep, m_Other, m_Other.m_Pos - OtherStep);
			m_Frame.Publish(Tick, 1, false, [](int Id, auto &Out) { Out.m_Core.m_X = Id; });
			return m_Frame.Select(2, false);
		}
	};
}

TEST(QpiInteraction, ClosingOnAMovingTargetAlignsBeforeContactWithoutCreatingOne)
{
	SApproachingPair Pair;
	float Previous = 99.f;
	for(int Tick = 100; Tick < 110; ++Tick)
	{
		const auto View = Pair.Publish(Tick, 10.f);
		ASSERT_NE(View.m_pCharacter, nullptr);
		EXPECT_EQ(View.Linked(), nullptr);
		EXPECT_FALSE(View.Releasing());
		EXPECT_FLOAT_EQ(View.Phase(0.f, 1.f).Elapsed(Tick, 0), Previous);
		const float Next = View.Phase(1.f, 1.f).Elapsed(Tick, 0);
		EXPECT_GT(Next, Previous);
		EXPECT_LE(Next - Previous, 1.125f);
		Previous = Next;
	}
	const auto Contact = Pair.Publish(110, 10.f, true);
	ASSERT_NE(Contact.Linked(), nullptr);
	EXPECT_FLOAT_EQ(Contact.Phase(0.f, 1.f).Elapsed(110, 0), Previous);
	// 预先对齐不能算成一次挂钩，第一次松开后没有重挂的额外保持时间。
	EXPECT_TRUE(Pair.Publish(111, -5.f).Releasing());
	EXPECT_EQ(Pair.Publish(119, -5.f).m_pCharacter, nullptr);
}

TEST(QpiInteraction, MovingApartReturnsToRegularTimeAndReplayingOneTickNeverAdvancesTwice)
{
	SApproachingPair Pair;
	for(int Tick = 90; Tick < 93; ++Tick)
		Pair.Publish(Tick, 4.f);
	const auto Before = Pair.Publish(93, 5.f).Phase(0.75f, 0.8f);
	Pair.Publish(93, 5.f, true);
	Pair.Publish(93, -5.f);
	const auto Again = Pair.Publish(93, 5.f).Phase(0.75f, 0.8f);
	EXPECT_EQ(Before.m_Ahead, Again.m_Ahead);
	EXPECT_FLOAT_EQ(Before.m_Intra, Again.m_Intra);
	float Previous = Pair.Publish(93, 5.f).Phase(1.f, 1.f).Elapsed(93, 0);
	for(int Tick = 94; Tick < 98; ++Tick)
	{
		const auto View = Pair.Publish(Tick, -5.f);
		ASSERT_NE(View.m_pCharacter, nullptr);
		EXPECT_FLOAT_EQ(View.Phase(0.f, 1.f).Elapsed(Tick, 0), Previous);
		Previous = View.Phase(1.f, 1.f).Elapsed(Tick, 0);
	}
	EXPECT_FLOAT_EQ(Previous, 97.f);
	EXPECT_EQ(Pair.Publish(98, -5.f).m_pCharacter, nullptr);
}

TEST(QpiInteraction, ANewDirectionCannotRewindAnAlreadyPublishedApproach)
{
	SApproachingPair Pair;
	for(int Tick = 90; Tick < 93; ++Tick)
		Pair.Publish(Tick, 4.f);
	const auto Before = Pair.Publish(93, 5.f);
	const auto At = [](const auto &View, float Intra) {
		return View.Phase(Intra, 1.f).Elapsed(93, 93);
	};
	const float Shown = At(Before, 0.7f);
	const auto Replay = Pair.Publish(93, -5.f);
	EXPECT_GE(At(Replay, 0.75f), Shown);
	EXPECT_FLOAT_EQ(At(Replay, 1.f), At(Before, 1.f));
	const auto Leave = Pair.Publish(94, -5.f);
	EXPECT_FLOAT_EQ(Leave.Phase(0.f, 1.f).Elapsed(94, 93), At(Before, 1.f));
	EXPECT_LT(Leave.Phase(1.f, 1.f).Elapsed(94, 93), At(Before, 1.f) + 1.f);

	// 时间边界固定，不影响同一拍里真正挂住、撤销误判和重新挂住。
	EXPECT_NE(Pair.Publish(94, 0.f, true).Linked(), nullptr);
	EXPECT_EQ(Pair.Publish(94, -5.f).Linked(), nullptr);
	EXPECT_NE(Pair.Publish(94, 0.f, true).Linked(), nullptr);
}

TEST(QpiInteraction, MatchingSpeedAfterClosingDoesNotReopenAGapBeforeTheHook)
{
	SApproachingPair Pair;
	for(int Tick = 100; Tick < 110; ++Tick)
		Pair.Publish(Tick, 10.f);
	for(int Tick = 110; Tick < 126; ++Tick)
	{
		const auto View = Pair.Publish(Tick, -10.f, false, 10.f);
		ASSERT_NE(View.m_pCharacter, nullptr);
		EXPECT_EQ(View.Linked(), nullptr);
		for(const float Intra : {0.f, 0.5f, 1.f})
			EXPECT_FLOAT_EQ(View.Phase(Intra, 0.75f).Elapsed(Tick, 0), Tick - 1 + Intra + 0.75f);
	}
	EXPECT_NE(Pair.Publish(126, -10.f, true, 10.f).Linked(), nullptr);
}

TEST(QpiInteraction, ApproachNeedsContinuousMovementWithinHookReachAndAnEligiblePair)
{
	SApproachingPair Pair;
	EXPECT_EQ(Pair.Publish(90, 0.f).m_pCharacter, nullptr);
	EXPECT_EQ(Pair.Publish(91, -2.f).m_pCharacter, nullptr);
	EXPECT_EQ(Pair.Publish(92, 150.f).m_pCharacter, nullptr);
	Pair.m_Other.m_Solo = true;
	EXPECT_EQ(Pair.Publish(93, 4.f).m_pCharacter, nullptr);
	Pair.m_Other.m_Solo = false;
	Pair.m_Local.m_Tuning.m_HookLength = 100.f;
	Pair.m_Other.m_Tuning.m_HookLength = 100.f;
	EXPECT_EQ(Pair.Publish(94, 4.f).m_pCharacter, nullptr);
	Pair.m_Local.m_Tuning.m_HookLength = 380.f;
	Pair.m_Local.m_HookHitDisabled = true;
	EXPECT_EQ(Pair.Publish(95, 4.f).m_pCharacter, nullptr);
	Pair.m_Local.m_HookHitDisabled = false;
	EXPECT_NE(Pair.Publish(96, 4.f).m_pCharacter, nullptr);
	Pair.m_Frame.Forget(2);
	EXPECT_EQ(Pair.Publish(97, -4.f).m_pCharacter, nullptr);
	Pair.Publish(98, 5.f);
	EXPECT_EQ(Pair.Publish(80, -5.f).m_pCharacter, nullptr);
	Pair.Publish(81, 5.f);
	Pair.m_Frame.Reset();
	EXPECT_EQ(Pair.Publish(82, -5.f).m_pCharacter, nullptr);
}

TEST(QpiInteraction, AJumpCanIncreaseTheGapBeforeADiagonalHookFromEitherView)
{
	for(bool LocalJumps : {false, true})
	{
		SApproachingPair Pair;
		auto &Jumper = LocalJumps ? Pair.m_Local : Pair.m_Other;
		float Previous = 99.f;
		for(int Tick = 100; Tick < 108; ++Tick)
		{
			const vec2 Step(0.f, -13.f + (Tick - 100) / 2.f);
			Jumper.m_Pos += Step;
			Jumper.m_Vel = Step;
			const auto Show = [&] { return Pair.PublishSteps(Tick, LocalJumps ? Step : vec2{}, LocalJumps ? vec2{} : Step); };
			const auto View = Show();
			ASSERT_NE(View.m_pCharacter, nullptr);
			EXPECT_EQ(View.Linked(), nullptr);
			EXPECT_FLOAT_EQ(View.Phase(0.f, 1.f).Elapsed(Tick, 0), Previous);
			Previous = View.Phase(1.f, 1.f).Elapsed(Tick, 0);
			EXPECT_FLOAT_EQ(Show().Phase(1.f, 1.f).Elapsed(Tick, 0), Previous);
		}
		EXPECT_FLOAT_EQ(Previous, 108.f);
		const auto Hook = Pair.Publish(108, 0.f, true);
		EXPECT_NE(Hook.Linked(), nullptr);
		EXPECT_FLOAT_EQ(Hook.Phase(0.f, 1.f).Elapsed(108, 0), Previous);
	}
}

TEST(QpiInteraction, VerticalAlignmentNeedsRealAscentAndHookReach)
{
	SApproachingPair Pair;
	Pair.m_Other.m_Pos = vec2(200.f, -80.f);
	const auto Show = [&](int Tick, float Step) {
		return Pair.PublishSteps(Tick, vec2{}, vec2(0.f, Step)).m_pCharacter;
	};
	EXPECT_EQ(Show(100, -10.f), nullptr);
	Pair.m_Other.m_Vel.y = -10.f;
	EXPECT_EQ(Show(101, 0.f), nullptr);
	EXPECT_EQ(Show(102, -150.f), nullptr);
	Pair.m_Other.m_Solo = true;
	EXPECT_EQ(Show(103, -10.f), nullptr);
	Pair.m_Other.m_Solo = false;
	Pair.m_Other.m_Pos.x = 460.f;
	EXPECT_EQ(Show(104, -10.f), nullptr);
	Pair.m_Other.m_Pos.x = 200.f;
	EXPECT_NE(Show(105, -10.f), nullptr);
}

TEST(QpiInteraction, ReleasingAPullWhileStillClosingKeepsTimeUntilImpactWithoutLinking)
{
	SApproachingPair Pair;
	Pair.m_Other.m_Pos = vec2(134.f, -70.f);
	ASSERT_NE(Pair.Publish(45, 0.f, true).Linked(), nullptr);
	float Previous = 45.75f;
	int Tick = 45;
	for(int LocalStep : {9, 7, 5, 3, 1})
	{
		const vec2 From(float(LocalStep), 0.f);
		const vec2 To(-14.f, 13.f);
		Pair.m_Local.m_Pos += From;
		Pair.m_Other.m_Pos += To;
		const auto View = Pair.PublishSteps(++Tick, From, To);
		ASSERT_NE(View.m_pCharacter, nullptr);
		EXPECT_EQ(View.Linked(), nullptr);
		EXPECT_FLOAT_EQ(View.Phase(0.f, .75f).Elapsed(Tick, 0), Previous);
		Previous = View.Phase(1.f, .75f).Elapsed(Tick, 0);
		EXPECT_FLOAT_EQ(Previous, Tick + .75f);
	}
	const auto Impact = Pair.Publish(++Tick, 10.f, false, -1.f, true);
	ASSERT_NE(Impact.Linked(), nullptr);
	EXPECT_FLOAT_EQ(Impact.Phase(0.f, .75f).Elapsed(Tick, 0), Previous);
	EXPECT_TRUE(Pair.Publish(++Tick, -2.f).Releasing());
	EXPECT_EQ(Pair.Publish(Tick + 8, -3.f).m_pCharacter, nullptr);
}

TEST(QpiInteraction, PushingThroughAReboundKeepsTheSampleClockButDoesNotInventAnotherContact)
{
	SApproachingPair Pair;
	Pair.m_Local.m_Direction = 1;
	Pair.m_Other.m_Direction = -1;
	Pair.m_Other.m_Pos.x = 28;
	ASSERT_NE(Pair.Publish(40, 2.f, false, 2.f, true).Linked(), nullptr);
	int Tick = 40;
	float Previous = 40.75f;
	// 从实际的迎面对撞中取间距。双方仍迎面按住，碰撞已经将速度反向。
	for(int Gap : {40, 48, 52, 52, 48, 40, 28})
	{
		const float Step = (Pair.m_Other.m_Pos.x - Gap) / 2.f;
		Pair.m_Other.m_Pos.x = Gap;
		const auto View = Pair.Publish(++Tick, Step, false, Step);
		ASSERT_NE(View.m_pCharacter, nullptr);
		EXPECT_EQ(View.Linked(), nullptr);
		EXPECT_FLOAT_EQ(View.Phase(0.f, 0.75f).Elapsed(Tick, 0), Previous);
		Previous = View.Phase(1.f, 0.75f).Elapsed(Tick, 0);
		EXPECT_FLOAT_EQ(Previous, Tick + 0.75f);
	}
	const auto Rebound = Pair.Publish(++Tick, 0.f, false, 0.f, true);
	EXPECT_NE(Rebound.Linked(), nullptr);
	EXPECT_FLOAT_EQ(Rebound.Phase(0.f, 0.75f).Elapsed(Tick, 0), Previous);
}

TEST(QpiInteraction, CloseDirectionsAloneCannotKeepOrRecreateAContact)
{
	SApproachingPair Pair;
	Pair.m_Local.m_Direction = 1;
	Pair.m_Other.m_Direction = -1;
	Pair.m_Other.m_Pos.x = 50;
	EXPECT_EQ(Pair.Publish(40, -4.f).m_pCharacter, nullptr);
	Pair.Publish(41, 0.f, false, 0.f, true);
	Pair.Publish(42, -4.f);
	// 同拍重演已看见两边松开，后续不能保留早先的接近意图。
	Pair.m_Local.m_Direction = Pair.m_Other.m_Direction = 0;
	EXPECT_TRUE(Pair.Publish(42, -4.f).Releasing());
	EXPECT_EQ(Pair.Publish(50, -4.f).m_pCharacter, nullptr);
	Pair.m_Local.m_Direction = 1;
	Pair.Publish(60, 0.f, false, 0.f, true);
	Pair.m_Other.m_CollisionDisabled = true;
	EXPECT_TRUE(Pair.Publish(61, -2.f).Releasing());
	Pair.m_Other.m_CollisionDisabled = false;
	Pair.Publish(70, 0.f, false, 0.f, true);
	Pair.m_Frame.Forget(2);
	EXPECT_EQ(Pair.Publish(71, -3.f).m_pCharacter, nullptr);
}

TEST(QpiInteraction, AnInteractionOnlyPeerKeepsTheClockThroughTheGapAndReturnsAlongItsHistory)
{
	SApproachingPair Pair;
	const auto Publish = [&](int Tick, bool Hook = false, bool Interfering = false) {
		const auto View = Pair.Publish(Tick, -1.f, Hook);
		Pair.m_Frame.UpdateReturns(true, [&](int Id) { return Interfering && Id == 2; });
		return View;
	};
	EXPECT_EQ(Publish(10).m_pCharacter, nullptr);
	EXPECT_TRUE(Pair.m_Frame.Returning().empty());
	ASSERT_NE(Publish(11, true).Linked(), nullptr);
	for(int Tick = 12; Tick <= 19; ++Tick)
	{
		EXPECT_EQ(Publish(Tick).Linked(), nullptr);
		EXPECT_TRUE(Pair.m_Frame.KeepPrediction(2));
		EXPECT_FALSE(Pair.m_Frame.KeepPrediction(1));
	}
	// 干扰标记晚于提前量结束时，交接只能从最后一对仍在使用的预测端点开始。
	EXPECT_EQ(Publish(20, false, true).m_pCharacter, nullptr);
	EXPECT_FALSE(Pair.m_Frame.KeepPrediction(2));
	float Previous = 20.f;
	for(int Tick = 21; Tick < 26; ++Tick)
	{
		EXPECT_EQ(Publish(Tick).m_pCharacter, nullptr);
		EXPECT_FALSE(Pair.m_Frame.KeepPrediction(2));
		const auto Start = Pair.m_Frame.ReturnLag(2, 0.f, 5.f);
		const auto End = Pair.m_Frame.ReturnLag(2, 1.f, 5.f);
		ASSERT_TRUE(Start);
		ASSERT_TRUE(End);
		EXPECT_FLOAT_EQ(Tick - 1 - *Start, Previous);
		EXPECT_GT(Tick - *End, Previous);
		EXPECT_LT(Tick - *End, Previous + 1.f);
		Previous = Tick - *End;
		Publish(Tick);
		EXPECT_EQ(Pair.m_Frame.ReturnLag(2, 1.f, 5.f), End);
	}
	EXPECT_FALSE(Pair.m_Frame.ReturnLag(2, 1.f, 1.5f));
	Pair.m_Frame.EndReturn(2);
	EXPECT_FALSE(Pair.m_Frame.ReturnLag(2, 1.f, 6.f));
}

TEST(QpiInteraction, ANewContactInterruptsTheReturnAndARehookNeverCountsAsAFreshSwitch)
{
	SApproachingPair Pair;
	const auto Publish = [&](int Tick, bool Hook = false) {
		const auto View = Pair.Publish(Tick, -1.f, Hook);
		Pair.m_Frame.UpdateReturns(true, [](int) { return false; });
		return View;
	};
	Publish(10, true);
	Publish(11);
	Publish(12, true);
	// 反复接触后的保持期中 ReleaseAge 仍为负值，不能提前切换到快照。
	const auto Held = Publish(13);
	EXPECT_FALSE(Held.Releasing());
	EXPECT_TRUE(Pair.m_Frame.KeepPrediction(2));
	for(int Tick = 14; Tick <= 33; ++Tick)
		Publish(Tick);
	EXPECT_TRUE(Pair.m_Frame.ReturnLag(2, .5f, 8.f));
	const auto Contact = Publish(33, true);
	ASSERT_NE(Contact.Linked(), nullptr);
	EXPECT_FLOAT_EQ(Contact.Phase(.5f, 1.f).Elapsed(33, 0), 33.5f);
	Publish(34);
	EXPECT_TRUE(Pair.m_Frame.KeepPrediction(2));
	Pair.m_Frame.Forget(2);
	EXPECT_FALSE(Pair.m_Frame.KeepPrediction(2));
	EXPECT_TRUE(Pair.m_Frame.Returning().empty());
}

TEST(QpiInteraction, AReturnCannotBeStartedBySpeculationOrSurviveADiscontinuity)
{
	SApproachingPair Pair;
	const auto Publish = [&](int Tick, bool Hook = false, bool Enabled = true) {
		Pair.Publish(Tick, -1.f, Hook);
		Pair.m_Frame.UpdateReturns(Enabled, [](int) { return false; });
	};
	Publish(20, true);
	Publish(20);
	Publish(21);
	EXPECT_TRUE(Pair.m_Frame.Returning().empty());
	Publish(22, true);
	for(int Tick = 23; Tick <= 31; ++Tick)
		Publish(Tick);
	EXPECT_TRUE(Pair.m_Frame.ReturnLag(2, 0.5f, 2.f));
	EXPECT_FALSE(Pair.m_Frame.ReturnLag(2, 0.5f, 30.f));
	Publish(32, false, false);
	EXPECT_TRUE(Pair.m_Frame.Returning().empty());
	Publish(33, true);
	Publish(34);
	Publish(29);
	EXPECT_TRUE(Pair.m_Frame.Returning().empty());
	Publish(30, true);
	Publish(31);
	Publish(50);
	EXPECT_TRUE(Pair.m_Frame.Returning().empty());
	Publish(51, true);
	Publish(52);
	Pair.m_Frame.Reset();
	EXPECT_TRUE(Pair.m_Frame.Returning().empty());
}

TEST(QpiInteraction, SidesteppingAnAlreadyShownHookInFullPlayerPredictionKeepsItsClock)
{
	for(bool Drawn : {false, true})
	{
		SApproachingPair Pair;
		auto &Frame = Pair.m_Frame;
		const auto Show = [&](int Tick, bool Hit, bool Jump) {
			Pair.m_Other.m_Vel.y = Jump ? -9.f : 0.f;
			const auto Result = Pair.PublishSteps(Tick, vec2(0, 0), vec2(0, Pair.m_Other.m_Vel.y), Hit);
			Frame.UpdateReturns(false, [](int) { return false; }, true);
			return Result;
		};
		Show(59, false, false);
		const auto Contact = Show(60, true, false);
		ASSERT_TRUE(Contact.Linked());
		const float Before = Contact.Phase(.25f, 1.f).Elapsed(60, 0);
		if(Drawn)
			Frame.OnContactShown(2);
		// 收到乙起跳的预告后，取消尚未发生的命中。已显示的乙不能退回尚未对齐的常规区间。
		Frame.OnSnapshot();
		const auto Revised = Show(60, false, true);
		EXPECT_FALSE(Revised.Linked());
		EXPECT_TRUE(Frame.Returning().empty());
		const float After = Revised.Phase(.4f, 1.f).Elapsed(60, 0);
		if(!Drawn)
		{
			EXPECT_LT(After, Before);
			continue;
		}
		ASSERT_TRUE(Revised.m_pCharacter);
		EXPECT_NEAR(After - Before, .15f, .00001f);
		EXPECT_FALSE(Frame.KeepPrediction(2));
		const auto Again = Show(60, false, false);
		EXPECT_FALSE(Again.Linked());
		EXPECT_FLOAT_EQ(Again.Phase(.4f, 1.f).Elapsed(60, 0), After);
		float Last = Again.Phase(1.f, 1.f).Elapsed(60, 0);
		for(int Tick = 61; Tick < 69; ++Tick)
		{
			const auto Release = Show(Tick, false, false);
			ASSERT_TRUE(Release.Releasing());
			EXPECT_FLOAT_EQ(Release.Phase(0.f, 1.f).Elapsed(Tick, 0), Last);
			const float Next = Release.Phase(1.f, 1.f).Elapsed(Tick, 0);
			EXPECT_GT(Next, Last);
			EXPECT_LT(Next - Last, 1.f);
			Last = Next;
		}
		EXPECT_EQ(Show(69, false, false).m_pCharacter, nullptr);
		EXPECT_FLOAT_EQ(Last, 68.f);
	}
}

TEST(QpiInteraction, ReplayingAContactAlreadyOnScreenDoesNotSendThePeerBackToTheSnapshot)
{
	SApproachingPair Pair;
	auto &Frame = Pair.m_Frame;
	const auto Show = [&](int Tick, bool Touching) {
		const auto View = Pair.Publish(Tick, -1.f, false, 0.f, Touching);
		Frame.UpdateReturns(true, [](int) { return false; });
		return View;
	};
	Show(33, false);
	const auto First = Show(34, true);
	ASSERT_TRUE(First.Linked());
	const float Before = First.Phase(.03f, 1.f).Elapsed(34, 0);
	Frame.OnContactShown(2);
	Frame.OnContactShown(2);
	Show(34, true);
	Frame.OnSnapshot();
	// 同一拍迟到的起跳排除了碰撞。新位置按真实重演结果绘制，但不能把采样时刻退回数拍前。
	Show(34, false);
	const auto Revised = Show(34, false);
	EXPECT_FALSE(Revised.Linked());
	EXPECT_TRUE(Frame.KeepPrediction(2));
	ASSERT_TRUE(Revised.m_pCharacter);
	const float After = Revised.Phase(.87f, 1.f).Elapsed(34, 0);
	EXPECT_NEAR(After - Before, .84f, .00001f);
	for(int Tick = 35; Tick <= 42; ++Tick)
	{
		const auto Next = Show(Tick, false);
		EXPECT_TRUE(Frame.KeepPrediction(2));
		EXPECT_FALSE(Next.Linked());
		EXPECT_TRUE(Next.Releasing());
	}
	Show(43, false);
	EXPECT_FALSE(Frame.KeepPrediction(2));
	EXPECT_TRUE(Frame.ReturnLag(2, .5f, 8.f));
}

TEST(QpiInteraction, ForgettingAnAlreadyDrawnContactCancelsItsPendingReturn)
{
	for(bool Enabled : {true, false})
	{
		SApproachingPair Pair;
		auto &Frame = Pair.m_Frame;
		Pair.Publish(34, -1.f, true);
		Frame.UpdateReturns(Enabled, [](int) { return false; });
		Frame.OnContactShown(2);
		if(Enabled)
			Frame.Forget(2);
		Pair.Publish(34, -1.f, false);
		Frame.UpdateReturns(true, [](int) { return false; });
		EXPECT_FALSE(Frame.KeepPrediction(2));
		EXPECT_TRUE(Frame.Returning().empty());
	}
}

TEST(QpiInteraction, CancellingAHookWithoutShowingItsTargetDoesNotStartAReturn)
{
	SApproachingPair Pair;
	auto &Frame = Pair.m_Frame;
	Pair.Publish(120, -1.f, true);
	Frame.UpdateReturns(true, [](int) { return false; });
	Frame.OnContactShown(1);
	Frame.OnContactShown(3);
	Frame.Invalidate();
	Frame.OnContactShown(2);
	Pair.Publish(120, -1.f);
	Frame.UpdateReturns(true, [](int) { return false; });
	EXPECT_TRUE(Frame.Returning().empty());
	EXPECT_FALSE(Frame.KeepPrediction(2));
}

TEST(QpiInteraction, APassiveFrozenTeeKeepsRegularPredictionAndThawRestoresThePreview)
{
	CQpiClock Clock;
	Clock.Bind(0, 7, 50);
	Clock.Publish(55, 0.f);
	const auto Display = [&](int Tick, int Remaining, bool Waiting) {
		CQpiClock::CReplay Replay;
		Replay.Publish(Clock, Tick, 0.f, {Remaining, 0}, 0, 0, [](float) { return 3.f; }, Waiting ? CQpiClock::RescueLag(95.f, Remaining) : std::nullopt);
	};
	float End = Clock.PresentationOffset(1.f);
	for(int Tick = 56; Tick <= 61; ++Tick)
	{
		Display(Tick, 25, true);
		EXPECT_FLOAT_EQ(Clock.PresentationOffset(0.f), End);
		End = Clock.PresentationOffset(1.f);
		EXPECT_GE(End, 0.f);
		EXPECT_FLOAT_EQ(Clock.Lead(0.5f), 1.f);
		Display(Tick, 25, true);
		EXPECT_FLOAT_EQ(Clock.PresentationOffset(1.f), End);
	}
	EXPECT_FLOAT_EQ(End, 0.f);
	// 同拍收到锤醒，立即恢复可操作区间，不等下一份快照。
	Display(61, 0, false);
	EXPECT_FLOAT_EQ(Clock.PresentationOffset(1.f), 1.f);
	Display(62, 0, true);
	EXPECT_FLOAT_EQ(Clock.PresentationOffset(0.f), 1.f);
	Display(63, 25, false);
	EXPECT_FLOAT_EQ(Clock.PresentationOffset(1.f), 1.f);
}

TEST(QpiInteraction, WaitingForARescuerCannotChangeTheConfiguredFreezeDelay)
{
	CQpiClock Clock;
	Clock.Bind(0, 7, 50);
	CQpiClock::CReplay Replay;
	Replay.Publish(Clock, 55, 0.f, {40, 5}, 0, 10, [](float Amount) { return 4.f * (1.f - Amount); }, CQpiClock::RescueLag(300.f, 40));
	EXPECT_FLOAT_EQ(Clock.PresentationOffset(0.f), -2.f);
	EXPECT_FLOAT_EQ(Clock.PresentationOffset(1.f), -2.f);
}

TEST(QpiInteraction, ALongRemoteWaitUsesBoundedPhysicalHistoryAndNeverDelaysTheFirstPlayableTick)
{
	EXPECT_FALSE(CQpiClock::RescueLag(40.f, 80));
	EXPECT_FALSE(CQpiClock::RescueLag(300.f, 2));
	EXPECT_EQ(CQpiClock::RescueLag(80.f, 80), 0.f);
	EXPECT_EQ(CQpiClock::RescueLag(180.f, 80), 4.f);
	EXPECT_EQ(CQpiClock::RescueLag(360.f, 80), 4.f);
	EXPECT_EQ(CQpiClock::RescueLag(360.f, 6), 1.f);
	CQpiClock Clock;
	Clock.Bind(0, 1, 10);
	Clock.Publish(15, 0.f);
	auto Last = Clock.PresentationOffset(1.f);
	for(int Tick = 16; Tick <= 35; ++Tick)
	{
		CQpiClock::CReplay Replay;
		Replay.Publish(Clock, Tick, 0.f, {40, 0}, 0, 0, [](float) { return 0.f; }, CQpiClock::RescueLag(180.f, 40));
		EXPECT_FLOAT_EQ(Clock.PresentationOffset(0.f), Last);
		const auto Next = Clock.PresentationOffset(1.f);
		EXPECT_GE(Next + 1.f, Last + 0.75f);
		Last = Next;
	}
	EXPECT_FLOAT_EQ(Last, -4.f);
	Clock.Publish(35, 0.f);
	EXPECT_GE(Clock.PresentationOffset(0.f), 0.f);
	EXPECT_FLOAT_EQ(Clock.PresentationOffset(1.f), 1.f);
}

TEST(QpiInteraction, WaitingWithoutInputDoesNotSkipTheWakeOrTheFollowingRelease)
{
	CQpiClock Clock;
	Clock.Bind(0, 1, 10);
	Clock.Publish(15, 0.f);
	const auto Display = [&](int Tick, bool Frozen) {
		CQpiClock::CReplay Replay;
		Replay.Publish(Clock, Tick, 0.f, {Frozen ? 60 : 0, 0}, 0, 0, [](float) { return 0.f; }, CQpiClock::RescueLag(200.f, Frozen ? 60 : 0), true);
	};
	for(int Tick = 16; Tick <= 40; ++Tick)
		Display(Tick, true);
	const float Before = Clock.PresentationOffset(0.f);
	ASSERT_LT(Before, -1.f);
	Display(40, false);
	EXPECT_EQ(Clock.PresentationOffset(0.f), Before);
	float End = Clock.PresentationOffset(1.f);
	EXPECT_LE(End, Before + 0.25f);
	for(int Tick = 41; Tick <= 62; ++Tick)
	{
		Display(Tick, false);
		EXPECT_FLOAT_EQ(Clock.PresentationOffset(0.f), End);
		const float Next = Clock.PresentationOffset(1.f);
		EXPECT_GE(Next, End);
		EXPECT_LE(Next, End + 0.25f);
		Display(Tick, false);
		EXPECT_EQ(Clock.PresentationOffset(1.f), Next);
		End = Next;
	}
	EXPECT_FLOAT_EQ(End, 1.f);
}

TEST(QpiInteraction, ARealInputImmediatelyEndsPassiveCatchUpEvenOnTheSameTick)
{
	CQpiClock Clock;
	Clock.Bind(0, 1, 10);
	const auto Replay = [&](int Tick, bool Waiting, bool Idle) {
		CQpiClock::CReplay History;
		History.Publish(Clock, Tick, 0.f, {Waiting ? 60 : 0, 0}, 0, 0, [](float) { return 0.f; }, CQpiClock::RescueLag(190.f, Waiting ? 60 : 0), Idle);
	};
	Replay(15, true, true);
	EXPECT_GE(Clock.PresentationOffset(0.f), 0.f);
	for(int Tick = 16; Tick < 40; ++Tick)
		Replay(Tick, true, true);
	Replay(40, false, true);
	ASSERT_TRUE(Clock.WaitingForRescue());
	EXPECT_LT(Clock.PresentationOffset(1.f), 0.f);
	Replay(40, false, false);
	EXPECT_FALSE(Clock.WaitingForRescue());
	EXPECT_EQ(Clock.PresentationOffset(0.f), Clock.Lead(0.f));
	EXPECT_EQ(Clock.PresentationOffset(1.f), Clock.Lead(1.f));
	Replay(40, false, true);
	EXPECT_GE(Clock.PresentationOffset(0.f), 0.f);
	EXPECT_EQ(Clock.PresentationOffset(1.f), Clock.Lead(1.f));
}

namespace
{
	enum class EPairEvidence
	{
		FIRST,
		REPLAY,
		DIVERGED,
		REPLACED,
		REUSED,
		REVERSED,
		LATE,
		STALE,
		OTHER_CONNECTION,
		MULTIPLE,
		FREEZE,
		MISSING,
	};

	float ConfirmPull(EPairEvidence Evidence, bool Incoming, bool Known = false)
	{
		CQpiClock Clock;
		Clock.Bind(0, 1, 100);
		SQpiOutcome First{};
		First.m_Freeze.m_Known = true;
		First.m_HookedPlayer = Incoming ? -1 : 2;
		First.m_HookState = Incoming ? HOOK_IDLE : HOOK_GRABBED;
		SQpiOutcome Peer{};
		Peer.m_HookedPlayer = Incoming ? 1 : -1;
		CClientIdSet Attached;
		if(Incoming)
			Attached.insert(2);

		for(int Tick = 101; Tick < 115; ++Tick)
		{
			Clock.Publish(Tick + 4, 0.f);
			Clock.Record(Tick, [&] { return First; });
			if(!Incoming || Known)
				Clock.RecordPeer(Tick, 2, Peer);
			auto Server = First;
			Server.m_X += 10;
			Server.m_VelY = 6 * 256;
			if(Evidence == EPairEvidence::REPLACED)
				Server.m_HookedPlayer = 3;
			if(Evidence == EPairEvidence::FREEZE)
				Server.m_Freeze.m_Remaining = 12;
			const auto Replay = [&](const SQpiOutcome &Local) {
				Clock.ReplayPull(Tick, Local.m_HookedPlayer, Attached, [&] { return Local; });
			};
			if(Evidence != EPairEvidence::FIRST)
				Replay(Server);
			if(Evidence == EPairEvidence::DIVERGED)
				Replay(First);
			if(Evidence == EPairEvidence::MULTIPLE)
			{
				auto Others = Attached;
				Others.insert(3);
				Clock.ReplayPull(Tick, Server.m_HookedPlayer, Others, [&] { return Server; });
			}
			if(Evidence == EPairEvidence::REUSED)
				Clock.Forget(2);
			auto Other = Peer;
			if(Evidence == EPairEvidence::REVERSED)
				Other.m_HookedPlayer = Incoming ? -1 : 1;
			const int Feedback = Evidence == EPairEvidence::STALE ? Tick - SERVER_TICK_SPEED : Tick;
			Clock.ObserveArrival(Evidence == EPairEvidence::OTHER_CONNECTION ? 1 : 0, Feedback, Evidence == EPairEvidence::LATE ? -1 : 8);
			Clock.Confirm(Tick, [&](int Id) -> std::optional<SQpiOutcome> {
				if(Evidence == EPairEvidence::MISSING && Id != 1)
					return std::nullopt;
				return Id == 1 ? Server : Other;
			});
		}
		return Clock.Lead(1.f);
	}
}

TEST(QpiInteraction, OnlyConfirmedRepeatPredictionsCanRecoverPullResponse)
{
	for(bool Incoming : {false, true})
	{
		const float Original = ConfirmPull(EPairEvidence::FIRST, Incoming);
		const float Resolved = ConfirmPull(EPairEvidence::REPLAY, Incoming);
		EXPECT_GT(Resolved, Original);
		EXPECT_LT(Resolved, 1.f);
		EXPECT_EQ(Original, ConfirmPull(EPairEvidence::DIVERGED, Incoming));
		for(auto Kind : {EPairEvidence::REPLACED, EPairEvidence::REVERSED, EPairEvidence::REUSED, EPairEvidence::LATE})
			EXPECT_LT(ConfirmPull(Kind, Incoming), Resolved);
	}
}

TEST(QpiInteraction, LosingPairEvidenceOrTimelyLocalFeedbackRestoresFullCorrection)
{
	for(bool Incoming : {false, true})
	{
		const float Original = ConfirmPull(EPairEvidence::FIRST, Incoming, true);
		for(auto Kind : {EPairEvidence::MULTIPLE, EPairEvidence::STALE, EPairEvidence::OTHER_CONNECTION})
			EXPECT_EQ(ConfirmPull(Kind, Incoming, true), Original);
		for(auto Kind : {EPairEvidence::MISSING, EPairEvidence::FREEZE})
			EXPECT_LE(ConfirmPull(Kind, Incoming, true), Original);
	}
}

TEST(QpiInteraction, PassiveWaitUsesOnlyFreshInputFromTheCurrentHookOwner)
{
	CQpiClock Clock;
	Clock.Bind(0, 1, 60);
	CClientIdSet Attached;
	// 没有钩住本地时，附近其他人的延迟不能挪动空闲时刻。
	Clock.ObserveRescueInput(2, 70, 76, 0.5f);
	EXPECT_EQ(Clock.PullLag(80, 200.f, 80, Attached), CQpiClock::RescueLag(200.f, 80));
	Attached.insert(2);
	const auto Wait = Clock.PullLag(80, 200.f, 80, Attached);
	ASSERT_TRUE(Wait);
	EXPECT_GT(*Wait, 4.f);
	EXPECT_LT(*Wait, 6.f);
	Clock.ObserveRescueInput(2, 69, 76, 0.1f);
	EXPECT_EQ(Clock.PullLag(80, 200.f, 80, Attached), Wait);
	EXPECT_NE(Clock.PullLag(180, 200.f, 80, Attached), Wait);
	Clock.Forget(2);
	const auto WithoutPreInput = Clock.PullLag(80, 200.f, 80, Attached);
	EXPECT_NE(WithoutPreInput, Wait);
	Clock.ObserveRescueInput(3, 75, 76, 0.2f);
	EXPECT_EQ(Clock.PullLag(80, 200.f, 80, Attached), WithoutPreInput);
	Clock.ObserveRescueInput(2, 78, 79, 0.2f);
	EXPECT_LT(*Clock.PullLag(80, 200.f, 80, Attached), 1.f);
	Clock.Bind(1, 3, 70);
	EXPECT_EQ(Clock.PullLag(80, 200.f, 80, Attached), WithoutPreInput);
}

TEST(QpiInteraction, NearbyWallHooksCannotReplaceTheInputOfTheActualRescuer)
{
	CQpiClock Clock;
	Clock.Bind(0, 1, 60);
	CClientIdSet Attached;
	Attached.insert(2);
	const auto Wait = [&] { return Clock.PullLag(80, 200.f, 80, Attached); };
	const auto Unknown = Wait();
	Clock.ObserveRescueInput(2, 70, 74, .5f);
	const auto Hook = Wait();
	ASSERT_NE(Hook, Unknown);
	// 同队第三人只勾墙。他的拍号和到达次序都不能改变施救者的余量。
	Clock.ObserveRescueInput(3, 76, 83, .25f);
	EXPECT_EQ(Wait(), Hook);
	Clock.ObserveRescueInput(2, 74, 77, .25f);
	const auto Updated = Wait();
	EXPECT_NE(Updated, Hook);
	EXPECT_NE(Updated, Unknown);
	Attached.insert(3);
	EXPECT_GE(Wait(), Updated);
	Clock.Forget(3);
	EXPECT_EQ(Wait(), Updated);
	Clock.Forget(2);
	EXPECT_EQ(Wait(), Unknown);
}

TEST(QpiInteraction, PacketsOutsideTheCurrentViewCannotPrimeTheNextRescue)
{
	CQpiClock Clock;
	CClientIdSet Attached;
	Attached.insert(2);
	const auto Wait = [&] { return Clock.PullLag(80, 200.f, 80, Attached); };
	const auto Without = Wait();
	Clock.ObserveRescueInput(2, 78, 80, .5f);
	Clock.Bind(0, 1, 60);
	EXPECT_EQ(Wait(), Without);
	Clock.ObserveRescueInput(2, 78, 80, .5f);
	EXPECT_NE(Wait(), Without);
	Clock.Forget(1);
	Clock.ObserveRescueInput(2, 79, 80, .5f);
	Clock.Bind(0, 1, 69);
	EXPECT_EQ(Wait(), Without);
}

TEST(QpiInteraction, LeavingRescueRangeDiscardsOnlyThatPlayersArrivalHistory)
{
	CQpiClock Clock;
	Clock.Bind(0, 1, 60);
	CClientIdSet Owners;
	Owners.insert(2);
	Owners.insert(3);
	const auto Wait = [&] { return Clock.PullLag(80, 200.f, 80, Owners); };
	const auto Without = Wait();
	Clock.ObserveRescueInput(2, 77, 78, .25f);
	const auto Near = Wait();
	ASSERT_NE(Near, Without);
	Clock.ObserveRescueInput(3, 74, 79, .25f);
	EXPECT_GT(Wait(), Near);
	CClientIdSet Nearby;
	Nearby.insert(2);
	Clock.RetainRescueInputs(Nearby);
	EXPECT_EQ(Wait(), Near);
	Clock.RetainRescueInputs({});
	EXPECT_EQ(Wait(), Without);
}

TEST(QpiInteraction, ADelayedHelperCannotExhaustTheHistoryOrDelayNaturalThaw)
{
	CQpiClock Clock;
	Clock.Bind(0, 1, 60);
	CClientIdSet Attached;
	Attached.insert(2);
	Clock.ObserveRescueInput(2, 70, 88, 0.75f);
	EXPECT_FALSE(Clock.PullLag(90, 50.f, 50, Attached));
	EXPECT_FALSE(Clock.PullLag(90, 400.f, 2, Attached));
	EXPECT_LE(*Clock.PullLag(90, 400.f, 6, Attached), 1.f);
	EXPECT_LE(*Clock.PullLag(90, 400.f, 60, Attached), 8.f);
	EXPECT_LE(*Clock.PullLag(90, 120.f, 60, Attached), 5.f);
}

namespace
{
	// 本机在 104 拍被同组队友锤醒。直接输入阶段发动的攻击记在前一拍。
	void PublishRescueSwing(CQpiFrame &Frame, int Snapshot, int Rescuer, int Attack = 103, int Weapon = WEAPON_HAMMER, bool Enabled = true, int Predicted = 110)
	{
		Frame.Begin(Predicted, 1);
		Frame.Track(1, -1, -1, -1, Rescuer, 2);
		Frame.Track(2, 1, 1, 1, -1, -1);
		Frame.Publish(Predicted, 1, false, [&](int, auto &Out) {
			Out.m_AttackTick = Attack;
			Out.m_Weapon = Weapon;
		});
		Frame.ObserveRescueSwing(Snapshot, Enabled);
	}
}

TEST(QpiInteraction, ARescueSwingFollowsTheReplayedPoseAndDoesNotRestartAtConfirmation)
{
	CQpiFrame Frame;
	PublishRescueSwing(Frame, 102, 2);
	EXPECT_FALSE(Frame.SwingTicks(1, 102, 90, 104, .5f));
	EXPECT_FALSE(Frame.SwingTicks(2, 102, 90, 103, .9f));
	EXPECT_EQ(Frame.SwingTicks(2, 102, 90, 104, .5f), .5f);
	EXPECT_EQ(Frame.SwingTicks(2, 102, 90, 105, .25f), 1.25f);
	// 同拍重演和快照确认不重置时钟。服务器另一次攻击不能继承这个动作。
	PublishRescueSwing(Frame, 102, 2);
	EXPECT_EQ(Frame.SwingTicks(2, 102, 90, 105, .25f), 1.25f);
	Frame.OnSnapshot();
	EXPECT_FALSE(Frame.SwingTicks(2, 104, 103, 105, .5f));
	PublishRescueSwing(Frame, 104, -1);
	EXPECT_EQ(Frame.SwingTicks(2, 104, 103, 105, .5f), 1.5f);
	EXPECT_FALSE(Frame.SwingTicks(2, 104, 101, 105, .5f));
	EXPECT_FALSE(Frame.SwingTicks(2, 108, 107, 108, .5f));
	Frame.Forget(2);
	EXPECT_FALSE(Frame.SwingTicks(2, 104, 103, 105, .5f));
}

TEST(QpiInteraction, AnUnconfirmedRescueSwingCannotOutliveItsEvidence)
{
	CQpiFrame Frame;
	const auto Active = [&] { return Frame.SwingTicks(2, 102, 70, 104, .5f).has_value(); };
	// 仅预览世界中出现施救者、临时重瞄后没再打中、或者别的武器都不能提前展示挥锤。
	PublishRescueSwing(Frame, 102, -1);
	EXPECT_FALSE(Active());
	PublishRescueSwing(Frame, 102, 2);
	ASSERT_TRUE(Active());
	PublishRescueSwing(Frame, 102, -1);
	EXPECT_FALSE(Active());
	PublishRescueSwing(Frame, 102, 2, 103, WEAPON_GUN);
	EXPECT_FALSE(Active());
	PublishRescueSwing(Frame, 102, 2, 110);
	EXPECT_FALSE(Active());
	PublishRescueSwing(Frame, 102, 2, 90);
	EXPECT_FALSE(Active());
	PublishRescueSwing(Frame, 102, 2);
	Frame.Forget(1);
	EXPECT_FALSE(Active());
	PublishRescueSwing(Frame, 102, 2);
	PublishRescueSwing(Frame, 104, -1, 103, WEAPON_HAMMER, false);
	EXPECT_FALSE(Frame.SwingTicks(2, 104, 103, 105, .7f));
	PublishRescueSwing(Frame, 102, 2);
	Frame.Reset();
	EXPECT_FALSE(Active());
}
