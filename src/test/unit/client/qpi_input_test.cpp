#include <game/client/prediction/qpi_input.h>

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
