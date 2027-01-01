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
