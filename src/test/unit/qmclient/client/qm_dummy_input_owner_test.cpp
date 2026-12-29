#include <game/client/components/qmclient/dummy_input.h>
#include <game/gamecore.h>

#include <gtest/gtest.h>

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
