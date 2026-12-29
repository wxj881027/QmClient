#include <game/client/prediction/qpi_input.h>
#include <game/gamecore.h>

#include <gtest/gtest.h>

TEST(QpiInput, RenderingNeverConsumesATapOrRewritesCounters)
{
	CQpiInput Input;
	Input.Hook(true, -44, 81);
	Input.Hook(false, 0, 0);
	Input.Jump(true);
	Input.Jump(false);
	Input.Direction(true, true, false);
	Input.Direction(false, false, false);
	CNetObj_PlayerInput Raw{};
	Raw.m_TargetY = -500;
	Raw.m_Fire = 18;
	Raw.m_NextWeapon = 6;
	for(int i = 0; i < 200; ++i)
	{
		const auto Sample = Input.Preview(Raw, true);
		EXPECT_EQ(Sample.m_Direction, -1);
		EXPECT_EQ(Sample.m_Hook, 1);
		EXPECT_EQ(Sample.m_Jump, 1);
		EXPECT_EQ(Sample.m_TargetX, -44);
		EXPECT_EQ(Sample.m_TargetY, 81);
		EXPECT_EQ(Sample.m_Fire, 18);
		EXPECT_EQ(Sample.m_NextWeapon, 6);
	}
	auto Out = Raw;
	EXPECT_TRUE(Input.Commit(412, true, true, Out));
	EXPECT_EQ(Out.m_Hook, 1);
	EXPECT_EQ(Out.m_Jump, 1);
	EXPECT_EQ(Out.m_Direction, -1);
	EXPECT_EQ(Input.Preview(Raw, true).m_Hook, 0);
	Out = Raw;
	EXPECT_TRUE(Input.Commit(412, true, true, Out));
	EXPECT_EQ(Out.m_Hook, 1);
	Out = Raw;
	EXPECT_TRUE(Input.Commit(413, true, true, Out));
	EXPECT_EQ(Out.m_Hook, 0);
	EXPECT_EQ(Out.m_Jump, 0);
	EXPECT_EQ(Out.m_Direction, 0);
	EXPECT_FALSE(Input.Commit(414, true, true, Out));
}

TEST(QpiInput, DistinctHooksRetainTheirOwnAimWhileLiveAimCanStillMove)
{
	CQpiInput Input;
	for(int x : {35, -23})
	{
		Input.Hook(true, x, 2);
		Input.Hook(false, 0, 0);
	}
	CNetObj_PlayerInput Raw{};
	Raw.m_TargetX = 177;
	EXPECT_EQ(Input.Preview(Raw, false).m_TargetX, 177);
	for(int i = 0; i < 4; ++i)
	{
		auto Out = Raw;
		EXPECT_TRUE(Input.Commit(123 + i, true, true, Out));
		EXPECT_EQ(Out.m_Hook, 1 - (i & 1));
		EXPECT_EQ(Out.m_TargetX, (i & 1) ? 177 : (i == 0 ? 35 : -23));
	}
	EXPECT_FALSE(Input.Commit(127, true, true, Raw));
}

TEST(QpiInput, OppositePressWinsAndOpposingHeldKeysCancel)
{
	CQpiInput Input;
	Input.Direction(true, false, true);
	Input.Direction(false, false, false);
	Input.Direction(true, true, false);
	CNetObj_PlayerInput Raw{};
	Raw.m_Direction = -1;
	EXPECT_EQ(Input.Preview(Raw, true).m_Direction, -1);
	Input.Direction(true, true, true);
	Raw.m_Direction = 0;
	EXPECT_EQ(Input.Preview(Raw, true).m_Direction, 0);
}

TEST(QpiInput, DisabledOrResetRestoresRealStateAndForgetsUnsentEdges)
{
	CQpiInput Input;
	CNetObj_PlayerInput Out{};
	Input.Hook(true, 10, 0);
	Input.Hook(false, 0, 0);
	EXPECT_TRUE(Input.Commit(7, true, true, Out));
	Input.Jump(true);
	Input.Jump(false);
	Input.Cancel();
	Out = {};
	EXPECT_TRUE(Input.Commit(8, false, true, Out));
	EXPECT_EQ(Out.m_Hook, 0);
	EXPECT_FALSE(Input.Commit(9, true, true, Out));
	EXPECT_EQ(Out.m_Jump, 0);
	Input.Jump(true);
	Input.Jump(false);
	EXPECT_FALSE(Input.Commit(2, true, true, Out));
	EXPECT_EQ(Out.m_Jump, 0);
}

TEST(QpiInput, OverflowKeepsTheNewestTwoPairsAndNeverLeavesHookHeld)
{
	CQpiInput Input;
	for(int x = 1; x <= 100; ++x)
	{
		Input.Hook(true, x, 2);
		Input.Hook(false, 0, 0);
	}
	for(int Tick = 0; Tick < 6; ++Tick)
	{
		CNetObj_PlayerInput Out{};
		EXPECT_EQ(Input.Commit(Tick, true, true, Out), Tick < 4);
		EXPECT_EQ(Out.m_Hook, Tick == 0 || Tick == 2);
		if(Out.m_Hook)
			EXPECT_EQ(Out.m_TargetX, 99 + Tick / 2);
	}
}

TEST(QpiInput, CopyOnlyChangesTheOutgoingPacketAndRestoresBothConnections)
{
	CQpiInput Main;
	CQpiInput Dummy;
	Main.Hook(true, 18, -37);
	Main.Hook(false, 0, 0);
	Main.Jump(true);
	Main.Jump(false);
	Main.Direction(true, true, false);
	Main.Direction(false, false, false);
	CNetObj_PlayerInput Out{};
	ASSERT_TRUE(Main.Commit(10, true, true, Out));
	CNetObj_PlayerInput Copy{};
	Copy.m_Fire = 17;
	ASSERT_TRUE(Dummy.CommitDummy(&Main, false, Copy));
	EXPECT_EQ(Copy.m_Hook, 1);
	EXPECT_EQ(Copy.m_Jump, 1);
	EXPECT_EQ(Copy.m_Direction, -1);
	EXPECT_EQ(Copy.m_Fire, 17);

	// 短按之后立刻换人，角色交换，复制也已停用。两个连接都必须发出松开。
	Main.Cancel();
	Out = {};
	Copy = {};
	EXPECT_TRUE(Main.CommitDummy(nullptr, false, Out));
	EXPECT_TRUE(Dummy.Commit(11, true, true, Copy));
	EXPECT_FALSE(Main.CommitDummy(nullptr, false, Out));
	EXPECT_FALSE(Dummy.Commit(12, true, true, Copy));
}

TEST(QpiInput, DedicatedDummyButtonsHavePriorityOverMirroredTaps)
{
	CQpiInput Main;
	CQpiInput Dummy;
	CNetObj_PlayerInput Out{};
	Main.Hook(true, 10, 4);
	Main.Hook(false, 0, 0);
	Main.Jump(true);
	Main.Jump(false);
	ASSERT_TRUE(Main.Commit(11, true, true, Out));
	CNetObj_PlayerInput Copy{};
	EXPECT_FALSE(Dummy.CommitDummy(&Main, true, Copy));
	EXPECT_EQ(Copy.m_Hook, 0);
	EXPECT_EQ(Copy.m_Jump, 0);
}

TEST(QpiInput, RehookCanAimAgainWhileThePhysicalButtonStaysDown)
{
	CQpiInput Input;
	CNetObj_PlayerInput Raw{};
	Raw.m_Hook = 1;
	Input.Hook(true, 0, 0);
	Input.Hook(false, 0, 0);
	Input.Hook(true, 0, 0);
	auto Out = Raw;
	Input.Commit(81, true, false, Out);
	ASSERT_TRUE(Input.HookHeld(true));
	Out = Raw;
	ASSERT_TRUE(Input.Commit(82, true, false, Out));
	EXPECT_FALSE(Input.HookHeld(true));
	EXPECT_EQ(Input.Preview(Raw, false).m_Hook, 1);
	EXPECT_TRUE(Input.Commit(83, true, false, Raw));
	EXPECT_TRUE(Input.HookHeld(true));
	Input.Cancel();
	EXPECT_FALSE(Input.Sampling());
}

TEST(QpiInput, PendingShotsAndFirstHooksReaimUntilSent)
{
	CQpiInput Queue;
	CNetObj_PlayerInput Last{};
	Last.m_TargetX = 40;
	Last.m_Fire = INPUT_STATE_MASK - 1;
	auto Current = Last;
	++Current.m_TargetY;
	EXPECT_FALSE(Queue.ShouldReaim(Current, Last, Last));
	Current.m_Fire = 0;
	EXPECT_TRUE(Queue.ShouldReaim(Current, Last, Last));
	EXPECT_FALSE(Queue.ShouldReaim(Current, Current, Last));
	Last.m_Fire = INPUT_STATE_MASK;
	EXPECT_FALSE(Queue.ShouldReaim(Current, Last, Last));
	Current.m_Hook = 1;
	EXPECT_TRUE(Queue.ShouldReaim(Current, Last, Last));
	Queue.Commit(20, true, false, Current);
	EXPECT_FALSE(Queue.ShouldReaim(Current, Last, Last));
}

TEST(QpiInput, FireEdgeMatchesTheProtocolAcrossEveryCounterPair)
{
	for(int Before = 0; Before <= INPUT_STATE_MASK; ++Before)
		for(int After = 0; After <= INPUT_STATE_MASK; ++After)
			EXPECT_EQ(QmInputHasPress(Before, After), CountInput(Before, After).m_Presses != 0);
}

TEST(QpiInput, OnlyActionFieldsInvalidateAnIdlePreview)
{
	CNetObj_PlayerInput Before{}, After{};
	After.m_PlayerFlags = PLAYERFLAG_SCOREBOARD;
	After.m_TargetX = 123;
	After.m_TargetY = -52;
	EXPECT_FALSE(QmInputActionsChanged(After, Before));
	for(auto Field : {&CNetObj_PlayerInput::m_Direction, &CNetObj_PlayerInput::m_Hook, &CNetObj_PlayerInput::m_Jump,
		    &CNetObj_PlayerInput::m_Fire, &CNetObj_PlayerInput::m_WantedWeapon, &CNetObj_PlayerInput::m_NextWeapon,
		    &CNetObj_PlayerInput::m_PrevWeapon})
	{
		After.*Field = 1;
		EXPECT_TRUE(QmInputActionsChanged(After, Before));
		After.*Field = 0;
	}
}
