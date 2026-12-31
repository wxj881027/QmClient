#include <game/client/prediction/qpi_input.h>
#include <game/gamecore.h>

#include <gtest/gtest.h>

using EMoveKey = CQpiInput::EMoveKey;

TEST(QpiCursorFrame, SwitchBeforeFlickMatchesTwoSeparateFrames)
{
	const auto Clamp = [](vec2 &) {};
	CQpiCursorFrame Frame;
	Frame.Begin(0, vec2(90, 4), vec2(80, 12), 1.5f);
	EXPECT_TRUE(Frame.Owns(0));
	EXPECT_FALSE(Frame.Moved(vec2(0, 0)));
	EXPECT_EQ(Frame.Position(vec2(0, 0), Clamp), vec2(90, 4));
	const vec2 End = Frame.Transfer(1, vec2(-26, 50), vec2(0, 0), Clamp);
	EXPECT_FALSE(Frame.Owns(0));
	EXPECT_TRUE(Frame.Owns(1));
	EXPECT_EQ(Frame.Position(vec2(40, -4), Clamp), vec2(34, 44));
	EXPECT_EQ(End, vec2(94, 68));
	CQpiCursorFrame Split;
	Split.Begin(1, vec2(-26, 50), vec2(40, -4), 1.5f);
	const vec2 Aim = Split.Position(vec2(40, -4), Clamp);
	Split.Begin(1, Aim, vec2(40, 16), 1.5f);
	EXPECT_EQ(Split.Position(vec2(40, 16), Clamp), End);
}

TEST(QpiCursorFrame, ReturningToFirstTeeUsesRawPrefixesEvenWhenTotalMotionIsZero)
{
	const auto Clamp = [](vec2 &Pos) {
		if(Pos.x > 100.0f)
			Pos.x = 100.0f;
	};
	CQpiCursorFrame Frame;
	Frame.Begin(0, vec2(85, 6), vec2(0, 0), 1.0f);
	const vec2 First = Frame.Position(vec2(49, 3), Clamp);
	EXPECT_EQ(First, vec2(100, 9));
	EXPECT_EQ(Frame.Transfer(1, vec2(-10, 2), vec2(49, 3), Clamp), vec2(-59, -1));
	EXPECT_EQ(Frame.Position(vec2(49, 3), Clamp), vec2(-10, 2));
	EXPECT_EQ(Frame.Position(vec2(14, 1), Clamp), vec2(-45, 0));
	EXPECT_EQ(Frame.Transfer(0, First, vec2(14, 1), Clamp), vec2(86, 8));
	EXPECT_TRUE(Frame.Remaining());
	EXPECT_EQ(Frame.Position(vec2(14, 1), Clamp), First);
}

TEST(QpiCursorFrame, TransferAtEndPreservesAbsoluteAimAndCancellationDiscardsOwnership)
{
	int Clamps = 0;
	const auto Clamp = [&](vec2 &) { ++Clamps; };
	CQpiCursorFrame Frame;
	Frame.Begin(1, vec2(0, 0), vec2(-20, 10), 2.0f);
	EXPECT_EQ(Frame.Position(vec2(-20, 10), Clamp), vec2(-40, 20));
	EXPECT_EQ(Frame.Transfer(0, vec2(0, 0), vec2(-20, 10), Clamp), vec2(0, 0));
	EXPECT_FALSE(Frame.Remaining());
	EXPECT_EQ(Clamps, 1);
	Frame.Cancel();
	EXPECT_FALSE(Frame.Owns(0));
	EXPECT_FALSE(Frame.Owns(1));
}

TEST(QpiInput, RenderingNeverConsumesATapOrRewritesCounters)
{
	CQpiInput Input;
	Input.Hook(true, -44, 81);
	Input.Hook(false, 0, 0);
	Input.Jump(true);
	Input.Jump(false);
	Input.Direction(EMoveKey::LEFT, true, false);
	Input.Direction(EMoveKey::LEFT, false, false);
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
	Input.Direction(EMoveKey::RIGHT, true, false);
	Input.Direction(EMoveKey::RIGHT, false, false);
	Input.Direction(EMoveKey::LEFT, true, false);
	CNetObj_PlayerInput Raw{};
	Raw.m_Direction = -1;
	EXPECT_EQ(Input.Preview(Raw, true).m_Direction, -1);
	Input.Direction(EMoveKey::RIGHT, true, true);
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
	Main.Direction(EMoveKey::LEFT, true, false);
	Main.Direction(EMoveKey::LEFT, false, false);
	CNetObj_PlayerInput Out{};
	ASSERT_TRUE(Main.Commit(10, true, true, Out));
	CNetObj_PlayerInput Copy{};
	Copy.m_Fire = 17;
	ASSERT_TRUE(Dummy.CommitDummy(&Out, false, Copy));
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
	EXPECT_FALSE(Dummy.CommitDummy(&Out, true, Copy));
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

TEST(QpiInput, HeldFireReaimsOnlyWhenThePreviewActuallyUsedTheDirection)
{
	CQpiInput Queue;
	CNetObj_PlayerInput Held{};
	Held.m_Fire = 1;
	Held.m_TargetX = 45;
	auto Moved = Held;
	Moved.m_TargetX = -45;
	EXPECT_FALSE(Queue.ShouldReaim(Moved, Held, Held, false));
	EXPECT_TRUE(Queue.ShouldReaim(Moved, Held, Held, true));
	EXPECT_FALSE(Queue.ShouldReaim(Held, Held, Held, true));
}

TEST(QpiInput, HoldingFireAndHookOnlyBorrowsTheLastTargetForAnUnchangedUnsentStep)
{
	CQpiInput Queue;
	CNetObj_PlayerInput Sent{};
	Sent.m_PlayerFlags = PLAYERFLAG_PLAYING;
	Sent.m_Hook = 1;
	Sent.m_Fire = 1;
	Sent.m_TargetX = -80;
	Sent.m_TargetY = 20;
	Queue.Commit(45, true, false, Sent);
	auto Raw = Sent;
	Raw.m_TargetX = 90;
	Raw.m_TargetY = -10;
	const auto Aim = [&](CNetObj_PlayerInput Input, bool Submitted) {
		auto Preview = Queue.Preview(Input, false);
		Queue.AlignHeldAim(Preview, Sent, [&](int Tick) { return Submitted && Tick == 45; });
		return vec2(Preview.m_TargetX, Preview.m_TargetY);
	};
	EXPECT_EQ(Aim(Raw, true), vec2(-80, 20));
	EXPECT_EQ(Aim(Raw, false), vec2(90, -10));
	auto Action = Raw;
	++Action.m_Direction;
	EXPECT_EQ(Aim(Action, true), vec2(90, -10));
	Action = Raw;
	Action.m_Fire += 2;
	EXPECT_EQ(Aim(Action, true), vec2(90, -10));
	Action = Raw;
	Action.m_Hook = 0;
	EXPECT_EQ(Aim(Action, true), vec2(90, -10));
	Action = Raw;
	Action.m_PlayerFlags |= PLAYERFLAG_SCOREBOARD;
	EXPECT_EQ(Aim(Action, true), vec2(90, -10));
	Queue.Commit(46, true, false, Raw);
	EXPECT_EQ(vec2(Raw.m_TargetX, Raw.m_TargetY), vec2(90, -10));
	EXPECT_EQ(Aim(Raw, true), vec2(90, -10));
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

TEST(QpiInput, FireReleasePreservesEachQueuedHookAimAcrossCounterWrap)
{
	CQpiInput Queue;
	Queue.Hook(true, 33, 14);
	Queue.Hook(false, 0, 0);
	Queue.Hook(true, -99, 17);
	Queue.Hook(false, 0, 0);
	CNetObj_PlayerInput Raw{};
	Raw.m_Fire = 0;
	Raw.m_TargetX = -99;
	Raw.m_TargetY = 17;
	const bool UseAim = CQpiInput::CanUseHookAim(true, INPUT_STATE_MASK, Raw.m_Fire);
	ASSERT_TRUE(UseAim);
	EXPECT_EQ(Queue.Preview(Raw, UseAim).m_TargetX, 33);
	auto Out = Raw;
	ASSERT_TRUE(Queue.Commit(501, true, UseAim, Out));
	EXPECT_EQ(Out.m_TargetX, 33);
	EXPECT_EQ(Out.m_Fire, 0);
	Out = Raw;
	ASSERT_TRUE(Queue.Commit(502, true, true, Out));
	EXPECT_EQ(Out.m_Hook, 0);
	Out = Raw;
	ASSERT_TRUE(Queue.Commit(503, true, true, Out));
	EXPECT_EQ(Out.m_TargetX, -99);
	EXPECT_EQ(Out.m_TargetY, 17);
	EXPECT_FALSE(CQpiInput::CanUseHookAim(false, 0, 0));
	EXPECT_FALSE(CQpiInput::CanUseHookAim(true, INPUT_STATE_MASK - 1, 0));
}

TEST(QpiInput, RepeatedCommitKeepsOriginalHookTargetOnReleaseButNotOnNewFire)
{
	CQpiInput Queue;
	CNetObj_PlayerInput Raw{};
	Raw.m_Fire = 1;
	Raw.m_Hook = 1;
	Raw.m_TargetX = 30;
	Queue.Hook(true, 30, 0);
	Queue.Commit(411, true, true, Raw);
	Raw.m_TargetX = 91;
	Raw.m_Fire = 2;
	Queue.Commit(411, true, true, Raw);
	EXPECT_EQ(Raw.m_TargetX, 30);
	EXPECT_EQ(Raw.m_Fire, 2);
	Raw.m_TargetX = -38;
	Raw.m_Fire = 3;
	Queue.Commit(411, true, false, Raw);
	EXPECT_EQ(Raw.m_TargetX, -38);
}

TEST(QpiInput, RepeatedSamplesLockTheNewestFireAimUntilAnotherPressEvenAcrossWrap)
{
	CQpiInput Queue;
	Queue.Hook(true, 35, 16);
	Queue.Hook(false, 0, 0);
	Queue.Hook(true, 70, -6);
	Queue.Hook(false, 0, 0);
	const auto Sample = [&](int Tick, int Fire, int Aim) {
		CNetObj_PlayerInput Input{};
		Input.m_TargetX = Aim;
		Input.m_TargetY = -Aim;
		Input.m_Fire = Fire;
		Queue.Commit(Tick, true, true, Input);
		return Input;
	};

	EXPECT_EQ(Sample(411, INPUT_STATE_MASK - 1, 10).m_TargetX, 35);
	// 同拍完整短按刚好跨过计数器回绕，下一次采样只有鼠标位移。
	EXPECT_EQ(Sample(411, 0, -80).m_TargetX, -80);
	const auto Repeated = Sample(411, 0, 112);
	EXPECT_EQ(Repeated.m_TargetX, -80);
	EXPECT_EQ(Repeated.m_TargetY, 80);
	EXPECT_EQ(Repeated.m_Hook, 1);
	EXPECT_EQ(Repeated.m_Fire, 0);
	EXPECT_EQ(Sample(411, 1, 93).m_TargetX, 93);
	const auto Released = Sample(411, 2, -27);
	EXPECT_EQ(Released.m_TargetX, 93);
	EXPECT_EQ(Released.m_TargetY, -93);
	EXPECT_EQ(Released.m_Fire, 2);
	EXPECT_EQ(Sample(412, 2, 55).m_Hook, 0);
	const auto Next = Sample(413, 2, 99);
	EXPECT_EQ(Next.m_TargetX, 70);
	EXPECT_EQ(Next.m_TargetY, -6);
	EXPECT_EQ(Next.m_Hook, 1);
}

TEST(QpiInput, ReplacingPendingTapRetargetsPreviewOnlyWhenItsEffectiveAngleChanges)
{
	CQpiInput Queue;
	const auto Tap = [&](int X) {
		Queue.Hook(true, X, 77);
		Queue.Hook(false, 0, 0);
	};
	Tap(11);
	Tap(22);
	CNetObj_PlayerInput Raw{}, Last{};
	const auto Before = Queue.Preview(Raw, true);
	Raw.m_TargetX = 45;
	EXPECT_FALSE(Queue.ShouldReaim(Queue.Preview(Raw, true), Before, Last));
	Tap(33);
	const auto After = Queue.Preview(Raw, true);
	EXPECT_FALSE(QmInputActionsChanged(Before, After));
	EXPECT_TRUE(Queue.ShouldReaim(After, Before, Last));
	EXPECT_EQ(After.m_TargetX, 22);
	auto Wire = Raw;
	ASSERT_TRUE(Queue.Commit(412, true, true, Wire));
	EXPECT_EQ(Wire.m_TargetX, After.m_TargetX);
	EXPECT_EQ(Wire.m_TargetY, After.m_TargetY);
}

TEST(QpiInput, OverlappedReversalKeepsOnlyTheNewKeyThatBecameActiveBeforeRelease)
{
	for(const int Initial : {-1, 1})
	{
		CQpiInput Queue;
		CNetObj_PlayerInput Raw{};
		Raw.m_Direction = Initial;
		Queue.Commit(410, true, true, Raw);
		const auto Held = Initial < 0 ? EMoveKey::LEFT : EMoveKey::RIGHT;
		const auto New = Initial < 0 ? EMoveKey::RIGHT : EMoveKey::LEFT;
		Queue.Direction(New, true, true);
		Raw.m_Direction = 0;
		EXPECT_EQ(Queue.Preview(Raw, true).m_Direction, 0);
		Queue.Direction(Held, false, true);
		Queue.Direction(New, false, false);
		for(int i = 0; i < 40; ++i)
			EXPECT_EQ(Queue.Preview(Raw, true).m_Direction, -Initial);
		auto Out = Raw;
		EXPECT_TRUE(Queue.Commit(411, true, true, Out));
		EXPECT_EQ(Out.m_Direction, -Initial);
		Out = Raw;
		EXPECT_TRUE(Queue.Commit(412, true, true, Out));
		EXPECT_EQ(Out.m_Direction, 0);
		EXPECT_FALSE(Queue.Commit(413, true, true, Out));
	}
}

TEST(QpiInput, ReversalAfterEnablingOrResettingUsesTheRealKeyEvenBeforeTheFirstSample)
{
	for(const int Initial : {-1, 1})
	{
		const auto Held = Initial < 0 ? EMoveKey::LEFT : EMoveKey::RIGHT;
		const auto New = Initial < 0 ? EMoveKey::RIGHT : EMoveKey::LEFT;
		for(const bool OldFirst : {false, true})
		{
			CQpiInput Queue;
			CNetObj_PlayerInput Raw{};
			Raw.m_Direction = Initial;
			Queue.Commit(1, false, true, Raw);
			Queue.Direction(New, true, true);
			Raw.m_Direction = 0;
			EXPECT_EQ(Queue.Preview(Raw, true).m_Direction, 0);
			Queue.Direction(OldFirst ? Held : New, false, true);
			Queue.Direction(OldFirst ? New : Held, false, false);
			const int Expected = OldFirst ? -Initial : 0;
			EXPECT_EQ(Queue.Preview(Raw, true).m_Direction, Expected);
			auto Sent = Raw;
			EXPECT_EQ(Queue.Commit(2, true, true, Sent), OldFirst);
			EXPECT_EQ(Sent.m_Direction, Expected);
			Queue.Commit(3, true, true, Raw);
			EXPECT_EQ(Raw.m_Direction, 0);
		}
	}
}

TEST(QpiInput, ReleasingNewKeyFirstOrHoldingBothAcrossATickDoesNotInventMovement)
{
	for(const bool BothAcrossTick : {false, true})
	{
		CQpiInput Queue;
		CNetObj_PlayerInput Raw{};
		Raw.m_Direction = -1;
		Queue.Commit(420, true, true, Raw);
		Queue.Direction(EMoveKey::RIGHT, true, true);
		Raw.m_Direction = 0;
		if(BothAcrossTick)
			Queue.Commit(421, true, true, Raw);
		Queue.Direction(BothAcrossTick ? EMoveKey::LEFT : EMoveKey::RIGHT, false, true);
		Queue.Direction(BothAcrossTick ? EMoveKey::RIGHT : EMoveKey::LEFT, false, false);
		EXPECT_EQ(Queue.Preview(Raw, true).m_Direction, 0);
		EXPECT_FALSE(Queue.Commit(422, true, true, Raw));
		EXPECT_EQ(Raw.m_Direction, 0);
	}
}

TEST(ActionAim, AHookAfterTheHammerKeepsTheHammerDirectionInPreviewAndSubmission)
{
	CActionAim Aim;
	CQpiInput Queue;
	Aim.Press(CActionAim::EAction::FIRE, {80, -25}, false);
	Aim.Press(CActionAim::EAction::HOOK, {-120, 10}, false);
	Queue.Hook(true, -120, 10);
	CNetObj_PlayerInput Input{};
	Input.m_Hook = 1;
	Input.m_Fire = 2;
	const vec2 Live{90, 70};
	const auto Target = Aim.Sample(Live, true, 0, Input.m_Fire);
	Input.m_TargetX = static_cast<int>(Target.x);
	Input.m_TargetY = static_cast<int>(Target.y);
	const bool UseHook = CQpiInput::CanUseHookAim(true, 0, Input.m_Fire);
	const auto Preview = Queue.Preview(Input, UseHook);
	EXPECT_EQ(Preview.m_TargetX, 80);
	EXPECT_EQ(Preview.m_TargetY, -25);
	Queue.Commit(300, true, UseHook, Input);
	EXPECT_EQ(Input.m_TargetX, Preview.m_TargetX);
	EXPECT_EQ(Input.m_TargetY, Preview.m_TargetY);
	EXPECT_EQ(Input.m_Hook, 1);
	EXPECT_EQ(Input.m_Fire, 2);
	EXPECT_EQ(Aim.Sample(Live, false, 0, 2), vec2(-120, 10));
	EXPECT_EQ(Aim.Sample(Live, true, 1, 2), vec2(-120, 10));
	Aim.Reset();
	EXPECT_EQ(Aim.Sample(Live, true, 0, 2), Live);
}

TEST(ActionAim, DeferredCursorAndPressCoordinatesStaySeparateAcrossSlotsAndFrames)
{
	CActionAim Main, Dummy;
	Main.Press(CActionAim::EAction::FIRE, {0, 0}, true);
	Main.Press(CActionAim::EAction::HOOK, {10, -30}, false);
	Dummy.Press(CActionAim::EAction::HOOK, {0, 0}, true);
	Main.Finish({111, -19});
	Dummy.Finish({-7, 2});
	Main.Finish({44, 55});
	EXPECT_EQ(Main.Sample({90, 90}, true, INPUT_STATE_MASK - 1, 0), vec2(111, -19));
	EXPECT_EQ(Main.Sample({90, 90}, true, INPUT_STATE_MASK, 0), vec2(10, -30));
	EXPECT_EQ(Dummy.Sample({90, 90}, true, 0, 0), vec2(-7, 2));
	Main.Press(CActionAim::EAction::FIRE, {0, 0}, false);
	EXPECT_EQ(Main.Sample({90, 90}, true, 0, 1), vec2(0, 0));
	EXPECT_EQ(Main.Sample({90, 90}, false, 0, 1), vec2(90, 90));
}
