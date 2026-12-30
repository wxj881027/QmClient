#include <game/client/components/qmclient/dummy_input.h>
#include <game/gamecore.h>

#include <gtest/gtest.h>

#include <algorithm>

namespace
{
	class QmDummyInputOwner : public testing::Test
	{
	protected:
		CQmDummyInputOwner m_Owner;
		CNetObj_PlayerInput m_aPhysical[2]{};
		CNetObj_PlayerInput m_aLast[2]{};
		int m_Aims = 0;

		const CNetObj_PlayerInput *Hammer(vec2 Direction, bool Restore = true)
		{
			return m_Owner.SampleHammer(m_aPhysical[!m_Owner.Slot()], Restore, [&] {
				++m_Aims;
				return Direction;
			});
		}

		void Switch(int Slot)
		{
			m_Owner.Handoff(Slot, 0, m_aPhysical, m_aLast, [](int) {});
		}
	};
}

TEST_F(QmDummyInputOwner, FlightPreviewNeverConsumesAnActionOrItsResendWindow)
{
	for(int Slot : {0, 1})
	{
		m_Owner.Reset(Slot);
		CQmDummyInputOwner Control;
		Control.Reset(Slot);
		CNetObj_PlayerInput Physical{};
		Physical.m_WantedWeapon = WEAPON_LASER + 1;
		m_aPhysical[!Slot] = Physical;
		for(int Tick = 0; Tick < 3 * QM_DUMMY_HAMMER_INTERVAL; ++Tick)
		{
			const auto Before = m_Owner.Sampled(!Slot);
			const vec2 Direction(1.0f + Tick, -1.0f - Tick);
			CNetObj_PlayerInput Preview{};
			EXPECT_FALSE(m_Owner.PreviewHammer(Slot, Direction, Preview));
			for(int Frame = 0; Frame <= Tick % 40; ++Frame)
				ASSERT_TRUE(m_Owner.PreviewHammer(!Slot, Direction, Preview));
			EXPECT_EQ(m_Owner.Sampled(!Slot).m_Fire, Before.m_Fire);
			EXPECT_EQ(m_aPhysical[!Slot].m_WantedWeapon, Physical.m_WantedWeapon);
			const auto *pReal = Hammer(Direction, false);
			const auto *pExpected = Control.SampleHammer(Physical, false, [=] { return Direction; });
			EXPECT_EQ(pReal != nullptr, pExpected != nullptr);
			EXPECT_FALSE(QmInputActionsChanged(Preview, Control.Sampled(!Slot)));
			EXPECT_EQ(Preview.m_TargetX, Control.Sampled(!Slot).m_TargetX);
			EXPECT_EQ(Preview.m_TargetY, Control.Sampled(!Slot).m_TargetY);
			EXPECT_EQ(m_Owner.Sampled(!Slot).m_Fire, Control.Sampled(!Slot).m_Fire);
			EXPECT_EQ(m_aPhysical[!Slot].m_WantedWeapon, Physical.m_WantedWeapon);
		}
	}
}

TEST_F(QmDummyInputOwner, FlightExitPreviewsRestoredKeysBeforeThePendingSample)
{
	auto &Physical = m_aPhysical[1];
	Physical.m_Direction = -1;
	Physical.m_Hook = 1;
	Physical.m_TargetX = -31;
	m_Owner.Record(1, Physical);
	ASSERT_NE(Hammer(vec2(3, 40)), nullptr);
	m_Owner.LeaveHammer(m_aPhysical, m_aLast);
	auto &Buttons = m_Owner.Buttons(1);
	ASSERT_FALSE(Buttons.Held());
	CQpiDummyActions Actions;
	const auto &Main = m_aPhysical[0];
	CNetObj_PlayerInput Preview{};
	for(int Frame = 0; Frame < 40; ++Frame)
	{
		ASSERT_TRUE(Buttons.NeedsPreview());
		Preview = Actions.PreviewCopy(60, {}, {0, Main, Main, Main}, Physical, Buttons).m_Output;
		EXPECT_EQ(Preview.m_Direction, -1);
		EXPECT_EQ(Preview.m_Hook, 1);
		EXPECT_FALSE(Preview.m_Fire & 1);
		EXPECT_EQ(Preview.m_TargetX, -31);
	}
	Actions.Sample(61, 0, {}, Main, Main, Physical, Buttons);
	ASSERT_TRUE(m_Owner.CommitDummy(Physical, false, 61));
	EXPECT_FALSE(Buttons.NeedsPreview());
	EXPECT_FALSE(QmInputActionsChanged(Preview, m_Owner.Sampled(1)));
	EXPECT_EQ(Preview.m_TargetX, m_Owner.Sampled(1).m_TargetX);
}

TEST_F(QmDummyInputOwner, FlightCopyUsesTheSubmittedMainWithoutReplayingNewActions)
{
	for(bool Independent : {false, true})
	{
		CQpiDummyActions Actions;
		CQpiInput DummyInput;
		CQmDummyButtons Buttons;
		SDummyInputRoute Route{true, Independent, 0, 0, 0};
		CNetObj_PlayerInput Sent{};
		Sent.m_Direction = -1;
		Sent.m_Hook = 1;
		Sent.m_TargetY = -50;
		CNetObj_PlayerInput Live = Sent;
		Live.m_Direction = 1;
		Live.m_Hook = 0;
		Live.m_Fire = 1;
		Live.m_NextWeapon = 2;
		Live.m_TargetY = 50;
		CNetObj_PlayerInput Physical{};
		Physical.m_Fire = 12;
		if(Independent)
		{
			auto Press = Route;
			Press.m_Jump = 1;
			Actions.Record(Route, Press, 0, 0);
			Actions.Record(Press, Route, 0, 0);
		}
		CNetObj_PlayerInput Preview{};
		for(int Frame = 0; Frame < 40; ++Frame)
		{
			const auto Next = Actions.PreviewCopy(30, Route, {0, Live, Live, Sent}, Physical, Buttons, &Sent);
			Preview = Next.m_Output;
			EXPECT_EQ(Preview.m_Direction, -1);
			EXPECT_EQ(Preview.m_Fire, 12);
			EXPECT_EQ(Preview.m_NextWeapon, 0);
			EXPECT_EQ(Preview.m_Hook, Independent ? 0 : 1);
			EXPECT_EQ(Preview.m_Jump, Independent ? 1 : 0);
			EXPECT_EQ(Actions.Pending(), Independent);
		}
		const auto Sample = Actions.Sample(31, 0, Route, Sent, Live, Physical, Buttons);
		ASSERT_TRUE(Sample.m_Link.m_Copy);
		DummyInput.CommitDummy(&Sample.m_Source, Sample.m_Link.m_OwnButtons, Physical);
		EXPECT_FALSE(QmInputActionsChanged(Preview, Physical));
		EXPECT_EQ(Preview.m_TargetY, Physical.m_TargetY);
	}
}

TEST_F(QmDummyInputOwner, FirstHammerUsesOnlyTheReceivingConnectionsCounters)
{
	auto &Input = m_aPhysical[1];
	Input.m_Fire = INPUT_STATE_MASK;
	Input.m_NextWeapon = 21;
	Input.m_PrevWeapon = 32;
	Input.m_WantedWeapon = WEAPON_LASER + 1;
	Input.m_Direction = 1;
	Input.m_Hook = 1;
	m_Owner.Record(1, Input);
	EXPECT_EQ(m_Owner.Hammer(1), nullptr);
	auto *pShot = Hammer(vec2(17.4f, -36.1f));
	ASSERT_NE(pShot, nullptr);
	EXPECT_EQ(pShot->m_Fire, 1);
	EXPECT_EQ(CountInput(Input.m_Fire, pShot->m_Fire).m_Presses, 1);
	EXPECT_EQ(pShot->m_NextWeapon, 22);
	EXPECT_EQ(pShot->m_PrevWeapon, 32);
	EXPECT_EQ(pShot->m_TargetX, 17);
	EXPECT_EQ(pShot->m_TargetY, -36);
	EXPECT_EQ(pShot->m_Hook, 0);
	EXPECT_EQ(pShot->m_Direction, 0);
	EXPECT_EQ(pShot->m_WantedWeapon, WEAPON_HAMMER + 1);
	EXPECT_EQ(Input.m_WantedWeapon, WEAPON_LASER + 1);
	EXPECT_EQ(m_Owner.Hammer(1), pShot);
	EXPECT_EQ(m_Owner.Hammer(0), nullptr);
	m_Owner.LeaveHammer(m_aPhysical, m_aLast);
	EXPECT_EQ(Input.m_Fire, 2);
	EXPECT_EQ(Input.m_Direction, 1);
	EXPECT_EQ(Input.m_Hook, 1);
	EXPECT_EQ(m_aLast[1].m_NextWeapon, 22);
	EXPECT_EQ(m_aLast[1].m_PrevWeapon, 32);
	EXPECT_EQ(m_Owner.Hammer(1), nullptr);
}

TEST_F(QmDummyInputOwner, SwitchingMidResendNeverReplaysTheOtherTeesShot)
{
	for(int Sent = 0; Sent <= QM_DUMMY_HAMMER_RESENDS; ++Sent)
	{
		SCOPED_TRACE(Sent);
		m_Owner.Reset(0);
		m_aPhysical[0].m_Fire = 34;
		m_aPhysical[1].m_Fire = 8;
		m_Owner.Record(0, m_aPhysical[0]);
		m_Owner.Record(1, m_aPhysical[1]);
		for(int i = 0; i <= Sent; ++i)
		{
			const auto *pShot = Hammer(vec2(i == 0 ? -24.0f : 18.0f, 8));
			ASSERT_NE(pShot, nullptr);
			EXPECT_EQ(pShot->m_Fire, 9);
			EXPECT_EQ(pShot->m_TargetX, -24);
		}
		Switch(1);
		EXPECT_EQ(m_Owner.Hammer(0), nullptr);
		EXPECT_EQ(m_Owner.Hammer(1), nullptr);
		EXPECT_EQ(m_aPhysical[1].m_Fire, 10);
		EXPECT_EQ(m_aLast[1].m_Fire, 10);
		EXPECT_TRUE(m_Owner.Buttons(1).TakeSend());
		const auto *pNew = Hammer(vec2(40, -8), false);
		ASSERT_NE(pNew, nullptr);
		EXPECT_EQ(pNew->m_Fire, 35);
		EXPECT_EQ(pNew->m_TargetX, 40);
		EXPECT_EQ(m_aPhysical[0].m_WantedWeapon, WEAPON_HAMMER + 1);
		Switch(1);
		EXPECT_EQ(m_Owner.Hammer(0), pNew);
	}
}

TEST_F(QmDummyInputOwner, RepeatedPacketsDoNotAdvanceFireOrResampleAim)
{
	for(int Step = 0; Step <= QM_DUMMY_HAMMER_INTERVAL; ++Step)
	{
		SCOPED_TRACE(Step);
		const auto *pShot = Hammer(vec2(Step, -1));
		if(Step > QM_DUMMY_HAMMER_RESENDS && Step < QM_DUMMY_HAMMER_INTERVAL)
		{
			EXPECT_EQ(pShot, nullptr);
			continue;
		}
		ASSERT_NE(pShot, nullptr);
		const bool First = Step < QM_DUMMY_HAMMER_INTERVAL;
		EXPECT_EQ(pShot->m_TargetX, First ? 0 : Step);
		EXPECT_EQ(pShot->m_Fire, First ? 1 : 3);
	}
	EXPECT_EQ(m_Aims, 2);
}

TEST_F(QmDummyInputOwner, IdleReleasesAreSampledExactlyOnce)
{
	ASSERT_NE(Hammer(vec2(-12, 20)), nullptr);
	m_Owner.LeaveHammer(m_aPhysical, m_aLast);
	ASSERT_TRUE(m_Owner.CommitDummy(m_aPhysical[1], false));
	EXPECT_EQ(m_Owner.Sampled(1).m_Fire, 2);
	EXPECT_FALSE(m_Owner.CommitDummy(m_aPhysical[1], false));
	m_aPhysical[1].m_Hook = 1;
	ASSERT_TRUE(m_Owner.CommitDummy(m_aPhysical[1], false));
	m_aPhysical[1].m_Hook = 0;
	ASSERT_TRUE(m_Owner.CommitDummy(m_aPhysical[1], false));
	EXPECT_FALSE(m_Owner.CommitDummy(m_aPhysical[1], false));
	EXPECT_TRUE(m_Owner.CommitDummy(m_aPhysical[1], true));
}

TEST_F(QmDummyInputOwner, IndependentFireAfterHammerHasOneNewPressAtAnyCounter)
{
	for(int Old = 0; Old <= INPUT_STATE_MASK; ++Old)
	{
		SCOPED_TRACE(Old);
		m_aPhysical[1].m_Fire = Old;
		m_Owner.Rebase(1, m_aPhysical[1]);
		const auto *pHammer = Hammer(vec2(10, -4));
		ASSERT_NE(pHammer, nullptr);
		const int Previous = pHammer->m_Fire;
		m_Owner.LeaveHammer(m_aPhysical, m_aLast);
		const SDummyInputRoute Route{false, true, 0, 1, 0};
		auto Direct = m_aPhysical[1];
		ASSERT_TRUE(Route.Apply(Direct, {}, {}, {}));
		ASSERT_TRUE(Route.Apply(m_aPhysical[1], {}, {}, {}, &m_Owner.Buttons(1)));
		EXPECT_EQ(Direct.m_Fire, m_aPhysical[1].m_Fire);
		EXPECT_EQ(CountInput(Previous, Direct.m_Fire).m_Presses, 1);
		EXPECT_EQ(Direct.m_Fire & 1, 1);
	}
}

TEST_F(QmDummyInputOwner, MirroredScrollIsNotCopiedBackAfterSwitch)
{
	const SDummyInputRoute Route{true, false, 0, 0, 0};
	m_aPhysical[0].m_NextWeapon = 2;
	m_aPhysical[0].m_PrevWeapon = 4;
	m_aPhysical[1].m_NextWeapon = 62;
	m_aPhysical[1].m_PrevWeapon = 12;
	(void)Route.Apply(m_aPhysical[1], m_aPhysical[0], m_aPhysical[0], m_aLast[0]);
	ASSERT_TRUE(m_Owner.CommitDummy(m_aPhysical[1], false));
	Switch(1);
	EXPECT_EQ(m_aLast[1].m_NextWeapon, 0);
	EXPECT_EQ(m_aLast[1].m_PrevWeapon, 16);
	auto Copy = Route.Preview(m_aPhysical[0], m_aPhysical[1], m_aLast[1]);
	EXPECT_EQ(Copy.m_NextWeapon, 2);
	EXPECT_EQ(Copy.m_PrevWeapon, 4);
	m_aPhysical[1].m_NextWeapon = 2;
	Copy = Route.Preview(m_aPhysical[0], m_aPhysical[1], m_aLast[1]);
	EXPECT_EQ(Copy.m_NextWeapon, 4);
}

TEST_F(QmDummyInputOwner, DroppingOneConnectionKeepsTheOthersReleasedCounter)
{
	m_Owner.Reset(1);
	m_aPhysical[0].m_Fire = 36;
	m_Owner.Record(0, m_aPhysical[0]);
	ASSERT_NE(Hammer(vec2(15, -20)), nullptr);
	Switch(0);
	m_Owner.Rebase(1, {});
	EXPECT_EQ(m_aPhysical[0].m_Fire, 38);
	EXPECT_TRUE(m_Owner.Buttons(0).TakeSend());
	EXPECT_EQ(m_Owner.Hammer(0), nullptr);
	EXPECT_EQ(m_Owner.Hammer(1), nullptr);
	const auto *pNew = Hammer(vec2(-31, 7));
	ASSERT_NE(pNew, nullptr);
	EXPECT_EQ(pNew->m_Fire, 1);
	EXPECT_EQ(pNew->m_TargetX, -31);
}

TEST_F(QmDummyInputOwner, EnablingCopyDuringAHeldKeyDoesNotTurnItsReleaseIntoAPress)
{
	const SDummyInputRoute Copy{true, false, 0, 0, 0};
	m_aLast[0].m_Fire = INPUT_STATE_MASK;
	m_aLast[0].m_NextWeapon = 5;
	m_aLast[0].m_PrevWeapon = 23;
	m_aPhysical[0] = m_aLast[0];
	auto &Other = m_aPhysical[1];
	Other.m_Fire = 18;
	Other.m_NextWeapon = 2;
	Other.m_PrevWeapon = 62;
	m_Owner.Record(1, Other);

	const auto Held = Copy.Preview(Other, m_aPhysical[0], m_aLast[0]);
	EXPECT_FALSE(QmInputActionsChanged(Held, Other));
	m_aPhysical[0].m_Fire = 0;
	m_aPhysical[0].m_NextWeapon = 6;
	m_aPhysical[0].m_PrevWeapon = 24;
	const auto Released = Copy.Preview(Other, m_aPhysical[0], m_aLast[0]);
	EXPECT_FALSE(QmInputActionsChanged(Released, Other));
	(void)Copy.Apply(Other, m_aPhysical[0], m_aPhysical[0], m_aLast[0]);
	EXPECT_FALSE(m_Owner.CommitDummy(Other, false));
	EXPECT_FALSE(QmInputActionsChanged(Released, Other));
}

TEST_F(QmDummyInputOwner, HeldReceiverReleasesOnceBeforeACopiedPressAndKeepsSameTickTaps)
{
	const SDummyInputRoute Copy{true, false, 0, 0, 0};
	auto &Other = m_aPhysical[1];
	Other.m_Fire = 63;
	Other.m_NextWeapon = 1;
	Other.m_PrevWeapon = 59;
	m_Owner.Record(1, Other);
	auto &Main = m_aPhysical[0];
	Main.m_Fire = 3; // 按下、松开、再按下。
	Main.m_NextWeapon = 1;
	Main.m_PrevWeapon = 2;
	const auto Preview = Copy.Preview(Other, Main, m_aLast[0]);
	const auto Repeated = Copy.Preview(Other, Main, m_aLast[0]);
	EXPECT_FALSE(QmInputActionsChanged(Preview, Repeated));
	EXPECT_EQ(Other.m_Fire, 63);
	EXPECT_EQ(m_Owner.Sampled(1).m_Fire, 63);
	EXPECT_EQ(Preview.m_Fire, 3);
	EXPECT_EQ(CountInput(Other.m_Fire, Preview.m_Fire).m_Presses, 2);
	EXPECT_EQ(CountInput(Other.m_Fire, Preview.m_Fire).m_Releases, 2);
	EXPECT_EQ(Preview.m_NextWeapon, 3);
	EXPECT_EQ(Preview.m_PrevWeapon, 62);
	(void)Copy.Apply(Other, Main, Main, m_aLast[0]);
	ASSERT_TRUE(m_Owner.CommitDummy(Other, false));
	EXPECT_FALSE(QmInputActionsChanged(Preview, m_Owner.Sampled(1)));

	m_aLast[0] = Main;
	(void)Copy.Apply(Other, Main, Main, m_aLast[0]);
	EXPECT_FALSE(m_Owner.CommitDummy(Other, false));
	Main.m_Fire = 4;
	Main.m_NextWeapon = 2;
	(void)Copy.Apply(Other, Main, Main, m_aLast[0]);
	ASSERT_TRUE(m_Owner.CommitDummy(Other, false));
	EXPECT_EQ(Other.m_Fire, 4);
	EXPECT_EQ(Other.m_NextWeapon, 4);
	EXPECT_EQ(Other.m_PrevWeapon, 62);
}

TEST_F(QmDummyInputOwner, RestoredHammerDoesNotCopyTheReleaseOfAnEarlierMainPress)
{
	m_aPhysical[0].m_Fire = m_aLast[0].m_Fire = 63;
	m_aPhysical[1].m_Fire = 62;
	m_Owner.Record(1, m_aPhysical[1]);
	ASSERT_NE(Hammer(vec2(19, -6)), nullptr);
	EXPECT_EQ(m_Owner.Sampled(1).m_Fire, 63);
	m_Owner.LeaveHammer(m_aPhysical, m_aLast);
	const SDummyInputRoute Copy{true, false, 0, 0, 0};
	m_aPhysical[0].m_Fire = 0;
	auto &Other = m_aPhysical[1];
	(void)Copy.Apply(Other, m_aPhysical[0], m_aPhysical[0], m_aLast[0]);
	ASSERT_TRUE(m_Owner.CommitDummy(Other, false));
	EXPECT_EQ(m_Owner.Sampled(1).m_Fire, 0);
	EXPECT_EQ(CountInput(63, Other.m_Fire).m_Presses, 0);
	EXPECT_FALSE(m_Owner.CommitDummy(Other, false));
}

TEST(QmInputCounter, CopiedEdgesPreserveRepresentablePressesAndFinalState)
{
	for(int Receiver : {0, 1, 62, 63})
	{
		for(int Previous = 0; Previous <= INPUT_STATE_MASK; ++Previous)
		{
			for(int Current = 0; Current <= INPUT_STATE_MASK; ++Current)
			{
				const int Copied = QmCopyInputCounter(Receiver, Current, Previous);
				ASSERT_GE(Copied, 0);
				ASSERT_LE(Copied, INPUT_STATE_MASK);
				if(Current == Previous)
				{
					ASSERT_EQ(Copied, Receiver);
					continue;
				}
				ASSERT_EQ(Copied & 1, Current & 1);
				const auto Source = CountInput(Previous, Current);
				const auto Target = CountInput(Receiver, Copied);
				const int Capacity = ((Receiver & 1) || !(Current & 1)) ? 31 : 32;
				ASSERT_EQ(Target.m_Presses, std::min(Source.m_Presses, Capacity));
			}
		}
	}
}
