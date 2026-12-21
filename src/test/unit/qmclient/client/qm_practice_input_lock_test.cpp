#include <game/client/components/qmclient/practice_input_lock.h>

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
	Lock.PrepareForSend(Sent, 0, true);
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
	Lock.PrepareForSend(Sent, 1, true);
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
	Lock.PrepareForSend(Sent, 0, true);
	EXPECT_EQ(Sent.m_WantedWeapon, WEAPON_HAMMER + 1);
}

TEST(QmPracticeInputLock, PostPracticeSuppressionCountsDownPerSlot)
{
	CPracticeInputLock Lock;
	ASSERT_TRUE(Lock.Capture(0, MakeInput()));
	ASSERT_TRUE(Lock.Capture(1, MakeInput()));
	Lock.BeginPostPracticeSuppression(2);

	CNetObj_PlayerInput Sent = MakeInput();
	Lock.PrepareForSend(Sent, 0, false);
	EXPECT_EQ(Sent.m_Fire, 2);
	EXPECT_EQ(Sent.m_WantedWeapon, 0);

	Sent = MakeInput();
	Lock.PrepareForSend(Sent, 0, false);
	EXPECT_EQ(Sent.m_Fire, 2);

	// 压制窗口用完但仍然按着开火：继续等到真实松开，不能把保持按下当成新的按下。
	Sent = MakeInput();
	Sent.m_Fire = 0;
	Lock.PrepareForSend(Sent, 0, false);
	EXPECT_EQ(Sent.m_Fire, 2);

	// 槽位 0 已松开且压制窗口用完，下一 tick 输入必须原样放行。
	Sent = MakeInput();
	Lock.PrepareForSend(Sent, 0, false);
	EXPECT_EQ(Sent.m_Fire, 1);
	EXPECT_EQ(Sent.m_WantedWeapon, 3);

	// 另一个槽位仍在按住开火，等待释放期间持续压制。
	Sent = MakeInput();
	Lock.PrepareForSend(Sent, 1, false);
	EXPECT_EQ(Sent.m_Fire, 2);
}

TEST(QmPracticeInputLock, ExitWaitsForRealFireReleaseAfterCountdownExpires)
{
	CPracticeInputLock Lock;
	ASSERT_TRUE(Lock.Capture(0, MakeInput()));
	Lock.BeginPostPracticeSuppression(1);

	// 倒计时只有 1 tick，但开火一直按住：必须持续压制，不能把“保持按下”
	// 变成一次新的开火。计数器 3/5（奇数）同样表示按住。
	for(const int HeldFire : {1, 3, 5})
	{
		CNetObj_PlayerInput Sent = MakeInput();
		Sent.m_Fire = HeldFire;
		Lock.PrepareForSend(Sent, 0, false);
		EXPECT_EQ(Sent.m_Fire, 2);
		EXPECT_EQ(Sent.m_WantedWeapon, 0);
	}

	// 松开的那一 tick 仍然改写为已释放，避免释放边沿被吞掉。
	CNetObj_PlayerInput Released = MakeInput();
	Released.m_Fire = 4;
	Lock.PrepareForSend(Released, 0, false);
	EXPECT_EQ(Released.m_Fire, 2);
	EXPECT_EQ(Released.m_WantedWeapon, 0);

	// 下一 tick 完全交还真实输入。
	CNetObj_PlayerInput Passed = MakeInput();
	Passed.m_Fire = 7;
	Lock.PrepareForSend(Passed, 0, false);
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
	Lock.PrepareForSend(Sent, 0, true);
	// 锁已清空，走中性输入：移动/钩子被清掉，瞄准方向保留。
	EXPECT_EQ(Sent.m_Direction, 0);
	EXPECT_EQ(Sent.m_Hook, 0);
	EXPECT_EQ(Sent.m_TargetX, 10);

	// 退出压制沿用各自最后发给服务器的开火计数。
	Lock.BeginPostPracticeSuppression(1);
	Sent = MakeInput();
	Lock.PrepareForSend(Sent, 1, false);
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
		EXPECT_EQ(Lock.ReleasedFireState(Slot), ServerFire);
		for(int PracticeFire : {27, 28})
		{
			CNetObj_PlayerInput Packet = MakeInput();
			Packet.m_Fire = PracticeFire;
			Lock.PrepareForSend(Packet, Slot, false);
			EXPECT_EQ(Packet.m_Fire, ServerFire);
			EXPECT_EQ(Packet.m_Hook, 1);
		}
		CNetObj_PlayerInput Press = MakeInput();
		Press.m_Fire = QmInputCounterAfterEvent(ServerFire, 1);
		Lock.PrepareForSend(Press, Slot, false);
		EXPECT_EQ(Press.m_Fire, ServerFire + 1);
	}
}

TEST(QmPracticeInputLock, InvalidSlotIsIgnored)
{
	CPracticeInputLock Lock;
	EXPECT_FALSE(Lock.Capture(NUM_DUMMIES, MakeInput()));
	CNetObj_PlayerInput Sent = MakeInput();
	Lock.PrepareForSend(Sent, -1, true);
	EXPECT_EQ(Sent.m_Direction, -1);
}
