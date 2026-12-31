#include <game/client/components/qmclient/dummy_input.h>
#include <game/client/components/qmclient/practice_input_lock.h>
#include <game/gamecore.h>

#include <gtest/gtest.h>

namespace
{
	CNetObj_PlayerInput MakeInput()
	{
		CNetObj_PlayerInput Input = {};
		Input.m_Direction = -1;
		Input.m_Jump = 1;
		Input.m_Hook = 1;
		Input.m_Fire = 1;
		Input.m_WantedWeapon = 3;
		Input.m_TargetX = 10;
		Input.m_TargetY = 20;
		return Input;
	}
}

TEST(QmPracticeInputLock, CapturedServerInputKeepsAimAndHookButReleasesMovement)
{
	CPracticeInputLock Lock;
	ASSERT_TRUE(Lock.Capture(0, MakeInput()));

	CNetObj_PlayerInput Sent = MakeInput();
	Lock.PrepareServerInput(Sent, 0);
	EXPECT_EQ(Sent.m_TargetX, 10);
	EXPECT_EQ(Sent.m_TargetY, 20);
	EXPECT_EQ(Sent.m_Hook, 1);
	EXPECT_EQ(Sent.m_Direction, 0);
	EXPECT_EQ(Sent.m_Jump, 0);
	EXPECT_EQ(Sent.m_Fire, 2); // 按下位(bit0)被改写为释放
	EXPECT_EQ(Sent.m_WantedWeapon, 0);
}

TEST(QmPracticeInputLock, UnlockedSlotSendsNeutralInput)
{
	CPracticeInputLock Lock;
	CNetObj_PlayerInput Sent = MakeInput();
	Sent.m_TargetX = 0;
	Sent.m_TargetY = 0;
	Lock.PrepareServerInput(Sent, 1);
	EXPECT_EQ(Sent.m_Direction, 0);
	EXPECT_EQ(Sent.m_Jump, 0);
	EXPECT_EQ(Sent.m_Hook, 0);
	EXPECT_EQ(Sent.m_Fire, 2);
	EXPECT_EQ(Sent.m_TargetX, 1);
	EXPECT_EQ(Sent.m_TargetY, 0);
}

TEST(QmPracticeInputLock, PendingSendsCoalescePerConnectionAndOnlyExposeLockedInput)
{
	CPracticeInputLock Lock;
	ASSERT_TRUE(Lock.Capture(0, MakeInput()));
	Lock.RequestSend(0);
	Lock.RequestSend(0);

	CNetObj_PlayerInput Packet = {};
	EXPECT_FALSE(Lock.TakeServerInput(1, false, Packet));
	ASSERT_TRUE(Lock.TakeServerInput(0, false, Packet));
	EXPECT_EQ(Packet.m_Direction, 0);
	EXPECT_EQ(Packet.m_Jump, 0);
	EXPECT_EQ(Packet.m_TargetX, 10);
	EXPECT_EQ(Packet.m_Hook, 1);
	EXPECT_FALSE(Lock.TakeServerInput(0, false, Packet));
	ASSERT_TRUE(Lock.TakeServerInput(1, true, Packet));
	EXPECT_EQ(Packet.m_Hook, 0);

	Lock.RequestSend(0);
	Lock.ClearLocks();
	EXPECT_FALSE(Lock.TakeServerInput(0, false, Packet));
}

TEST(QmPracticeInputLock, CapturedWeaponRequestKeepsVisibleWeaponOnServer)
{
	CPracticeInputLock Lock;
	ASSERT_TRUE(Lock.Capture(0, MakeInput(), WEAPON_HAMMER + 1));

	CNetObj_PlayerInput Sent = {};
	Lock.PrepareServerInput(Sent, 0);
	EXPECT_EQ(Sent.m_WantedWeapon, WEAPON_HAMMER + 1);
}

TEST(QmPracticeInputLock, PostPracticeSuppressionCountsDownPerSlot)
{
	CPracticeInputLock Lock;
	ASSERT_TRUE(Lock.Capture(0, MakeInput()));
	ASSERT_TRUE(Lock.Capture(1, MakeInput()));
	Lock.BeginPostPracticeSuppression(2);
	int Tick = 0;

	CNetObj_PlayerInput Sent = MakeInput();
	Lock.Consume(0, Sent, ++Tick);
	EXPECT_EQ(Sent.m_Fire, 2);
	EXPECT_EQ(Sent.m_WantedWeapon, 0);

	Sent = MakeInput();
	Lock.Consume(0, Sent, ++Tick);
	EXPECT_EQ(Sent.m_Fire, 2);

	// 压制窗口用完但仍然按着开火：继续等到真实松开，不能把保持按下当成新的按下。
	Sent = MakeInput();
	Sent.m_Fire = 0;
	Lock.Consume(0, Sent, ++Tick);
	EXPECT_EQ(Sent.m_Fire, 2);

	// 槽位 0 已松开且压制窗口用完，下一 tick 输入必须原样放行。
	Sent = MakeInput();
	Lock.Consume(0, Sent, ++Tick);
	EXPECT_EQ(Sent.m_Fire, 1);
	EXPECT_EQ(Sent.m_WantedWeapon, 3);

	// 另一个槽位仍在按住开火，等待释放期间持续压制。
	Sent = MakeInput();
	Lock.Consume(1, Sent, 1);
	EXPECT_EQ(Sent.m_Fire, 2);
}

TEST(QmPracticeInputLock, ExitWaitsForRealFireReleaseAfterCountdownExpires)
{
	CPracticeInputLock Lock;
	ASSERT_TRUE(Lock.Capture(0, MakeInput()));
	Lock.BeginPostPracticeSuppression(1);
	int Tick = 0;

	// 倒计时只有 1 tick，但开火一直按住：必须持续压制，不能把“保持按下”
	// 变成一次新的开火。计数器 3/5（奇数）同样表示按住。
	for(const int HeldFire : {1, 3, 5})
	{
		CNetObj_PlayerInput Sent = MakeInput();
		Sent.m_Fire = HeldFire;
		Lock.Consume(0, Sent, ++Tick);
		EXPECT_EQ(Sent.m_Fire, 2);
		EXPECT_EQ(Sent.m_WantedWeapon, 0);
	}

	// 松开的那一 tick 仍然改写为已释放，避免释放边沿被吞掉。
	CNetObj_PlayerInput Released = MakeInput();
	Released.m_Fire = 4;
	Lock.Consume(0, Released, ++Tick);
	EXPECT_EQ(Released.m_Fire, 2);
	EXPECT_EQ(Released.m_WantedWeapon, 0);

	// 下一 tick 完全交还真实输入。
	CNetObj_PlayerInput Passed = MakeInput();
	Passed.m_Fire = 7;
	Lock.Consume(0, Passed, ++Tick);
	EXPECT_EQ(Passed.m_Fire, 7);
	EXPECT_EQ(Passed.m_WantedWeapon, 3);
}

TEST(QmPracticeInputLock, ResetClearsLocksAndCountdownButKeepsReleasedFireState)
{
	CPracticeInputLock Lock;
	ASSERT_TRUE(Lock.Capture(0, MakeInput()));
	CNetObj_PlayerInput Dummy = MakeInput();
	Dummy.m_Fire = 3;
	ASSERT_TRUE(Lock.Capture(1, Dummy));
	Lock.Reset();

	EXPECT_FALSE(Lock.HasLockedInput(0));
	CNetObj_PlayerInput Sent = MakeInput();
	Lock.PrepareServerInput(Sent, 0);
	// 锁已清空，走中性输入：移动/钩子被清掉，瞄准方向保留。
	EXPECT_EQ(Sent.m_Direction, 0);
	EXPECT_EQ(Sent.m_Hook, 0);
	EXPECT_EQ(Sent.m_TargetX, 10);

	// 退出压制沿用各自最后发给服务器的开火计数。
	Lock.BeginPostPracticeSuppression(1);
	Sent = MakeInput();
	Lock.Consume(1, Sent, 1);
	EXPECT_EQ(Sent.m_Fire, 4);
}

TEST(QmPracticeInputLock, ExitResumesFromTheLockedFireCounterOfEachConnection)
{
	CPracticeInputLock Lock;
	CNetObj_PlayerInput Main = MakeInput();
	Main.m_Fire = 12;
	CNetObj_PlayerInput Dummy = MakeInput();
	Dummy.m_Fire = INPUT_STATE_MASK;
	ASSERT_TRUE(Lock.Capture(0, Main));
	ASSERT_TRUE(Lock.Capture(1, Dummy));
	ASSERT_TRUE(Lock.TakeServerInput(0, true, Main));
	ASSERT_TRUE(Lock.TakeServerInput(1, true, Dummy));
	EXPECT_EQ(Main.m_Fire, 12);
	EXPECT_EQ(Dummy.m_Fire, 0);

	Lock.Reset();
	Lock.BeginPostPracticeSuppression(2);
	for(int Slot : {1, 0})
	{
		SCOPED_TRACE(Slot);
		const int ServerFire = Slot == 0 ? Main.m_Fire : Dummy.m_Fire;
		EXPECT_EQ(Lock.Released(Slot).m_Fire, ServerFire);
		int Tick = 0;
		for(int PracticeFire : {27, 28})
		{
			CNetObj_PlayerInput Packet = MakeInput();
			Packet.m_Fire = PracticeFire;
			Lock.Consume(Slot, Packet, ++Tick);
			EXPECT_EQ(Packet.m_Fire, ServerFire);
			EXPECT_EQ(Packet.m_Hook, 1);
		}
		CNetObj_PlayerInput Press = MakeInput();
		Press.m_Fire = QmInputCounterAfterEvent(ServerFire, 1);
		Lock.Consume(Slot, Press, ++Tick);
		EXPECT_EQ(Press.m_Fire, ServerFire + 1);
	}
}

TEST(QmPracticeInputLock, InvalidSlotIsIgnored)
{
	CPracticeInputLock Lock;
	EXPECT_FALSE(Lock.Capture(NUM_DUMMIES, MakeInput()));
	CNetObj_PlayerInput Sent = MakeInput();
	Lock.PrepareServerInput(Sent, -1);
	EXPECT_EQ(Sent.m_Direction, -1);
}

TEST(QmPracticeInputLock, LateFireAndScrollNeverReplayOnTheFirstUnblockedPacket)
{
	CPracticeInputLock Lock;
	auto Live = MakeInput();
	Live.m_Fire = 6;
	Live.m_NextWeapon = 62;
	Live.m_PrevWeapon = 38;
	ASSERT_TRUE(Lock.Capture(0, Live));
	Lock.Reset();
	Lock.BeginPostPracticeSuppression(2);
	ASSERT_TRUE(Lock.Consume(0, Live, 41).m_Send);
	Live.m_Fire = 7;
	Live.m_NextWeapon = 0;
	Live.m_PrevWeapon = 40;
	Live.m_WantedWeapon = WEAPON_GRENADE + 1;
	const auto Sample = Lock.Consume(0, Live, 42);
	ASSERT_TRUE(Sample.m_Blocked);
	EXPECT_EQ(Live.m_Fire, 6);
	EXPECT_EQ(Live.m_NextWeapon, 62);
	EXPECT_EQ(Live.m_PrevWeapon, 38);
	EXPECT_EQ(Live.m_WantedWeapon, 0);
	EXPECT_EQ(Live.m_Hook, 1);
	Sample.RestoreHeld(Live);
	ASSERT_EQ(Live.m_Fire, 7);
	const auto StillHeld = Lock.Consume(0, Live, 43);
	ASSERT_TRUE(StillHeld.m_Blocked);
	StillHeld.RestoreHeld(Live);
	Live.m_Fire = QmInputCounterAfterEvent(Live.m_Fire, 0);
	ASSERT_TRUE(Lock.Consume(0, Live, 44).m_Blocked);
	EXPECT_FALSE(Lock.Consume(0, Live, 45).m_Blocked);
	EXPECT_EQ(CountInput(6, Live.m_Fire).m_Presses, 0);
	EXPECT_EQ(CountInput(62, Live.m_NextWeapon).m_Presses, 0);
	EXPECT_EQ(CountInput(38, Live.m_PrevWeapon).m_Presses, 0);
	Live.m_Fire = QmInputCounterAfterEvent(Live.m_Fire, 1);
	EXPECT_FALSE(Lock.Consume(0, Live, 46).m_Blocked);
	EXPECT_EQ(CountInput(6, Live.m_Fire).m_Presses, 1);
}

TEST(QmPracticeInputLock, SameTickRecoveryAndPreviewDoNotConsumeASecondStep)
{
	CPracticeInputLock Lock;
	auto Live = MakeInput();
	Live.m_Fire = 9;
	Live.m_PrevWeapon = 63;
	ASSERT_TRUE(Lock.Capture(1, Live));
	Lock.BeginPostPracticeSuppression(2);
	Live.m_Fire = 12;
	for(int Step = 0; Step < 4; ++Step)
	{
		auto Preview = Live;
		Preview.m_WantedWeapon = 5;
		Lock.Preview(1, Preview);
		EXPECT_EQ(Preview.m_Fire, 10);
		EXPECT_EQ(Preview.m_PrevWeapon, 0);
		EXPECT_EQ(Preview.m_WantedWeapon, 0);
		EXPECT_TRUE(Lock.Consume(1, Live, 17).m_Blocked);
	}
	EXPECT_TRUE(Lock.Consume(1, Live, 18).m_Blocked);
	Live.m_NextWeapon = 2;
	EXPECT_TRUE(Lock.Consume(1, Live, 18).m_Blocked);
	EXPECT_EQ(Live.m_NextWeapon, 0);
	EXPECT_FALSE(Lock.Consume(1, Live, 19).m_Blocked);
}

TEST(QmPracticeInputLock, ReconnectedDummyDoesNotInheritThePreviousHammerOrExitLock)
{
	CPracticeInputLock Lock;
	auto Live = MakeInput();
	ASSERT_TRUE(Lock.Capture(0, Live));
	ASSERT_TRUE(Lock.Capture(1, Live));
	Lock.RequestSend(1);
	Lock.Forget(1);
	EXPECT_FALSE(Lock.TakeServerInput(1, false, Live));
	EXPECT_FALSE(Lock.HasLockedInput(1));
	Lock.Reset();
	Lock.BeginPostPracticeSuppression(2);
	EXPECT_FALSE(Lock.Consume(1, Live, 30).m_Blocked);
	EXPECT_TRUE(Lock.Consume(0, Live, 30).m_Blocked);
}

TEST(QmPracticeInputLock, AutomaticHammerDoesNotWaitForAPhysicalRelease)
{
	CPracticeInputLock Lock;
	auto Physical = MakeInput();
	Physical.m_Fire = 41;
	ASSERT_TRUE(Lock.Capture(1, Physical));
	Lock.BeginPostPracticeSuppression(2);
	for(int Tick = 60; Tick <= 61; ++Tick)
	{
		Physical.m_Fire = 43;
		const auto Sample = Lock.Consume(1, Physical, Tick, false);
		ASSERT_TRUE(Sample.m_Blocked);
		EXPECT_FALSE(Sample.m_KeepHeld);
		EXPECT_EQ(Physical.m_Fire, 42);
	}
	EXPECT_FALSE(Lock.Consume(1, Physical, 62, false).m_Blocked);
	CQmDummyInputOwner Owner;
	Owner.Record(1, Physical);
	for(int i = 0; i <= QM_DUMMY_HAMMER_RESENDS; ++i)
	{
		const auto *pPacket = Owner.SampleHammer(Physical, true, [] { return vec2(5, 12); });
		ASSERT_NE(pPacket, nullptr);
		EXPECT_EQ(pPacket->m_Fire, 43);
	}
}

TEST(QmPracticeInputLock, CatchUpAbsorbsATapOnceAndPreservesTheIndependentServerBaseline)
{
	CPracticeInputLock Lock;
	auto Physical = MakeInput();
	Physical.m_Fire = 19;
	Physical.m_NextWeapon = 61;
	ASSERT_TRUE(Lock.Capture(0, Physical));
	Lock.BeginPracticeSuppression(0, {6, 24, 8}, 2);
	Physical.m_Fire = 8;
	ASSERT_TRUE(Lock.Consume(0, Physical, 105, false, 4).m_Blocked);
	EXPECT_FALSE(Lock.Consume(0, Physical, 106, false).m_Blocked);
	EXPECT_EQ(Physical.m_Fire, 6);
	EXPECT_EQ(Physical.m_NextWeapon, 24);
	EXPECT_EQ(Physical.m_PrevWeapon, 8);
	CNetObj_PlayerInput Actual{};
	ASSERT_TRUE(Lock.TakeServerInput(0, true, Actual));
	EXPECT_EQ(Actual.m_Fire, 20);
	EXPECT_EQ(Actual.m_NextWeapon, 62);
}
