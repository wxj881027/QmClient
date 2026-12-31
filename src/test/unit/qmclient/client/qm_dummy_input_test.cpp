#include <game/client/components/qmclient/dummy_input.h>
#include <game/client/components/qmclient/input_state.h>
#include <game/client/prediction/pre_input_history.h>
#include <game/client/prediction/prediction_prefix.h>
#include <game/client/prediction/qpi_input.h>

#include <gtest/gtest.h>

#include <memory>
#include <vector>

// 分身输入闭环：按键事件 -> 开火计数器、切分身 -> 输入交接、
// 自动上锤 -> 每 tick 的发送决定。这里按一次真实按键序列和一段
// 连续 SnapInput 回放生产判定，断言服务器最终看到的开火边沿。

namespace
{
	// 一次 SnapInput 实际发给服务器的内容；NONE 表示本 tick 不发分身输入。
	struct SDummyHammerSnap
	{
		int m_Index = 0;
		EDummyHammerSnapAction m_Action = EDummyHammerSnapAction::NONE;
		int m_FireSent = -1;
	};

	std::vector<SDummyHammerSnap> SimulateDummyHammerSnaps(int SnapCount)
	{
		std::vector<SDummyHammerSnap> vSnaps;
		unsigned int DummyFire = 0;
		int DummyHammerResends = 0;
		int HammerFire = 0;
		for(int i = 0; i < SnapCount; i++)
		{
			const SDummyHammerSnapDecision Decision = QmResolveDummyHammerSnap(DummyFire, DummyHammerResends);
			DummyFire = Decision.m_DummyFire;
			DummyHammerResends = Decision.m_DummyHammerResends;

			SDummyHammerSnap Snap;
			Snap.m_Index = i;
			Snap.m_Action = Decision.m_Action;
			if(Decision.m_Action == EDummyHammerSnapAction::REFRESH)
			{
				HammerFire = QmPressedFireState(HammerFire);
				Snap.m_FireSent = HammerFire;
			}
			else if(Decision.m_Action == EDummyHammerSnapAction::RESEND)
			{
				Snap.m_FireSent = HammerFire;
			}
			vSnaps.push_back(Snap);
		}
		return vSnaps;
	}
}

TEST(QmInputCounter, PressAndReleaseEventsToggleTheCounterOnce)
{
	// 一次按下、一次松开：计数器 0 -> 1 -> 2，服务器看到一次按下边沿。
	int Fire = 0;
	Fire = QmInputCounterAfterEvent(Fire, 1);
	EXPECT_EQ(Fire, 1);
	Fire = QmInputCounterAfterEvent(Fire, 0);
	EXPECT_EQ(Fire, 2);
}

TEST(QmInputCounter, HeldKeyRepeatEventsDoNotToggleAgain)
{
	// 按住键产生的重复按下事件不能再次加一，否则服务器会把一次按住
	// 识别成连续点击。
	int Fire = 1;
	EXPECT_EQ(QmInputCounterAfterEvent(Fire, 1), 1);
	EXPECT_EQ(QmInputCounterAfterEvent(1, 1), 1);
	EXPECT_EQ(QmInputCounterAfterEvent(2, 0), 2);
}

TEST(QmInputCounter, RepeatingTheSameBindProducesOnePulsePerRelease)
{
	// 「按 e -> 按 r -> 再按一次 r」这类连续两次绑定触发：
	// 两次触发之间必须有一次松开，计数器才会产生第二个按下边沿。
	int Fire = 0;
	Fire = QmInputCounterAfterEvent(Fire, 1); // 第一次按下
	EXPECT_EQ(Fire, 1);
	Fire = QmInputCounterAfterEvent(Fire, 0); // 松开
	Fire = QmInputCounterAfterEvent(Fire, 1); // 第二次按下
	EXPECT_EQ(Fire, 3);
	EXPECT_EQ(Fire & 1, 1);

	// 没有松开就再次按下，服务器仍认为按键一直按住。
	EXPECT_EQ(QmInputCounterAfterEvent(3, 1), 3);
}

TEST(QmInputCounter, CounterWrapsInsideTheInputStateMask)
{
	EXPECT_EQ(QmInputCounterAfterEvent(63, 0), 0);
	EXPECT_EQ(QmInputCounterAfterEvent(62, 1), 63);
	EXPECT_EQ(QmInputCounterAfterEvent(63, 1), 63);
	for(int State = 0; State <= INPUT_STATE_MASK; State++)
	{
		const int Next = QmInputCounterAfterEvent(State, 1);
		EXPECT_EQ(Next & 1, 1) << "state " << State;
		EXPECT_GE(Next, 0);
		EXPECT_LE(Next, INPUT_STATE_MASK);
	}
}

TEST(QmInputCounter, ConsoleArgumentComparisonKeepsOriginalSemantics)
{
	// 控制台参数不是 0/1 时沿用原实现的直接比较：与最低位不同就递增。
	EXPECT_EQ(QmInputCounterAfterEvent(2, 2), 3);
	EXPECT_EQ(QmInputCounterAfterEvent(3, 2), 4);
}

TEST(QmFireState, PressedStateIsAlwaysOddAndChanges)
{
	for(int Fire = 0; Fire <= INPUT_STATE_MASK; Fire++)
	{
		const int Pressed = QmPressedFireState(Fire);
		EXPECT_EQ(Pressed & 1, 1) << "fire " << Fire;
		EXPECT_NE(Pressed, Fire) << "fire " << Fire;
	}
}

TEST(QmFireState, ReleasedStateIsEvenAndOnlyChangesWhileHeld)
{
	for(int Fire = 0; Fire <= INPUT_STATE_MASK; Fire++)
	{
		const int Released = QmReleasedFireState(Fire);
		EXPECT_EQ(Released & 1, 0) << "fire " << Fire;
		if((Fire & 1) == 0)
			EXPECT_EQ(Released, Fire) << "fire " << Fire;
		else
			EXPECT_EQ(Released, Fire + 1) << "fire " << Fire;
	}
}

TEST(QpiMotionSample, OnlyTheNextNewTickCarriesTheCurrentState)
{
	CQmDummyInputOwner Owner;
	CNetObj_PlayerInput Packet{};
	Packet.m_Direction = -1;
	Owner.Record(0, Packet, 400);
	EXPECT_FALSE(Owner.NeedMotionSample(0, 400, Packet));
	Owner.Record(0, Packet, 400);
	Packet.m_TargetX = 75;
	EXPECT_TRUE(Owner.NeedMotionSample(0, 401, Packet));
	Owner.Record(0, Packet, 401);
	EXPECT_EQ(Owner.Sampled(0).m_TargetX, 75);
	EXPECT_FALSE(Owner.NeedMotionSample(0, 402, Packet));
	Packet.m_Direction = 0;
	Owner.Record(0, Packet, 403);
	Packet.m_Direction = 1;
	Owner.Record(0, Packet, 404);
	EXPECT_EQ(Owner.Sampled(0).m_Direction, 1);
	EXPECT_TRUE(Owner.NeedMotionSample(0, 405, Packet));
	Owner.Record(0, Packet, 405);
	EXPECT_FALSE(Owner.NeedMotionSample(0, 406, Packet));
}

TEST(QpiMotionSample, ReleasingEachButtonSurvivesTheFirstLostDummyPacketWithoutHoldingItLonger)
{
	for(auto Button : {&CNetObj_PlayerInput::m_Direction, &CNetObj_PlayerInput::m_Hook, &CNetObj_PlayerInput::m_Jump})
	{
		CQmDummyInputOwner Owner;
		CNetObj_PlayerInput Packet{};
		Packet.*Button = 1;
		ASSERT_TRUE(Owner.CommitDummy(Packet, false, 409));
		Packet.*Button = 0;
		ASSERT_TRUE(Owner.CommitDummy(Packet, false, 410));
		EXPECT_FALSE(Owner.CommitDummy(Packet, false, 410));
		EXPECT_FALSE(Owner.NeedMotionSample(0, 411, Packet));
		Packet.m_TargetY = 123;
		ASSERT_TRUE(Owner.CommitDummy(Packet, false, 411));
		EXPECT_EQ(Owner.Sampled(1).*Button, 0);
		EXPECT_EQ(Owner.Sampled(1).m_TargetY, 123);
		EXPECT_FALSE(Owner.CommitDummy(Packet, false, 412));
	}
}

TEST(QpiMotionSample, NoExtraFireOrSampleAcrossResetDisabledModeAndClockRewind)
{
	CQmDummyInputOwner Owner;
	CNetObj_PlayerInput Packet{};
	Packet.m_Jump = 1;
	Owner.Record(0, Packet, 220);
	EXPECT_FALSE(Owner.NeedMotionSample(0, 0, Packet));
	EXPECT_FALSE(Owner.NeedMotionSample(0, 110, Packet));
	Packet.m_Fire = 1;
	EXPECT_FALSE(Owner.NeedMotionSample(0, 221, Packet));
	Owner.Record(0, Packet, 221);
	Packet.m_Fire = 2;
	EXPECT_FALSE(Owner.NeedMotionSample(0, 222, Packet));
	Packet.m_Hook = 1;
	Owner.Record(0, Packet, 222);
	Owner.CancelMotion(0);
	EXPECT_FALSE(Owner.NeedMotionSample(0, 223, Packet));
	Owner.Record(0, {}, 225);
	Owner.Rebase(0, {});
	EXPECT_FALSE(Owner.NeedMotionSample(0, 226, Packet));
	Owner.Record(1, Packet);
	EXPECT_FALSE(Owner.NeedMotionSample(1, 229, Packet));
}

TEST(QmDummySwap, ResetSlotFollowsTheConfiguredMode)
{
	EXPECT_EQ(QmDummyResetSlot(0, 0), -1);
	EXPECT_EQ(QmDummyResetSlot(0, 1), -1);
	// 模式 1 重置即将变为分身的槽位，模式 2 重置即将受控的槽位。
	EXPECT_EQ(QmDummyResetSlot(1, 0), 1);
	EXPECT_EQ(QmDummyResetSlot(1, 1), 0);
	EXPECT_EQ(QmDummyResetSlot(2, 0), 0);
	EXPECT_EQ(QmDummyResetSlot(2, 1), 1);
}

TEST(QmDummySwap, HeldFireMovesToTheNewlyControlledTee)
{
	CQmDummyInputOwner Owner;
	CNetObj_PlayerInput aInput[2]{}, aLast[2]{};
	aInput[1].m_Fire = 5;
	aInput[0].m_Direction = 1;
	aInput[0].m_Jump = 1;
	aInput[0].m_TargetX = 30;
	Owner.Handoff(1, 0, aInput, aLast, [](int) {});
	const auto &ActiveInput = aInput[Owner.Slot()];
	const auto &DummyInput = aInput[!Owner.Slot()];

	// 新受控连接沿用按下状态，切换瞬间不会松手；后续松开只产生一个边沿。
	EXPECT_EQ(ActiveInput.m_Fire, 5);
	EXPECT_EQ(QmInputCounterAfterEvent(ActiveInput.m_Fire, 0), 6);
	EXPECT_EQ(QmInputCounterAfterEvent(6, 0), 6);
	// 新分身沿用刚被切出去那条连接的历史输入。
	EXPECT_EQ(DummyInput.m_Direction, 1);
	EXPECT_EQ(DummyInput.m_Jump, 1);
	EXPECT_EQ(DummyInput.m_TargetX, 30);
}

TEST(QmDummySwap, ReleasedFireDoesNotTriggerOnSwitch)
{
	CQmDummyInputOwner Owner;
	CNetObj_PlayerInput aInput[2]{}, aLast[2]{};
	aInput[1].m_Fire = 4;
	aLast[1].m_Fire = 3;
	Owner.Handoff(1, 0, aInput, aLast, [](int) {});
	const auto &ActiveInput = aInput[Owner.Slot()];
	EXPECT_EQ(aLast[1].m_Fire, 4);
	EXPECT_EQ(ActiveInput.m_Fire, 4);
	EXPECT_EQ(ActiveInput.m_Fire & 1, 0);
}

TEST(QmDummySwap, FirstTapSurvivesLateViewNotificationAndCopiesOnlyItsOwnEdges)
{
	CQmDummyInputOwner Owner;
	CNetObj_PlayerInput aInput[2]{};
	CNetObj_PlayerInput aLast[2]{};
	aInput[0].m_Fire = 10;
	aInput[1].m_Fire = 62;
	aLast[1].m_Fire = 3;
	CQpiDummyActions Actions;
	const SDummyInputRoute Copy{true, false, 0, 0, 0};
	const SDummyInputRoute Hook{true, true, 0, 0, 1};
	const auto Switch = [&]() {
		Owner.Handoff(1, 0, aInput, aLast, [&](int Reset) {
			EXPECT_EQ(Reset, -1);
			Actions.Cancel();
		});
	};

	Switch();
	EXPECT_EQ(aLast[1].m_Fire, 62);
	aInput[1].m_Fire = QmInputCounterAfterEvent(aInput[1].m_Fire, 1);
	aInput[1].m_Fire = QmInputCounterAfterEvent(aInput[1].m_Fire, 0);
	Actions.Record(Copy, Hook, -15, 32);
	Actions.Record(Hook, Copy, 0, 0);
	Switch();
	EXPECT_EQ(aInput[1].m_Fire, 0);
	EXPECT_EQ(aLast[1].m_Fire, 62);
	EXPECT_EQ(Copy.Preview(aInput[0], aInput[1], aLast[1]).m_Fire, 12);
	EXPECT_EQ(Actions.Commit(50, Copy).m_Hook, 1);
	EXPECT_EQ(Actions.Commit(51, Copy).m_Hook, 0);
}

TEST(QmDummySwap, ResetRunsBeforeTheFirstKeyAndOnlyOnRealHandoffs)
{
	for(int Mode : {1, 2})
	{
		CQmDummyInputOwner Owner;
		Owner.Reset(1);
		CNetObj_PlayerInput aInput[2]{};
		CNetObj_PlayerInput aLast[2]{};
		aInput[0].m_Hook = 1;
		aInput[1].m_Hook = 1;
		aInput[0].m_Fire = 63;
		int Count = 0;
		const auto Reset = [&](int Slot) {
			++Count;
			aInput[Slot].m_Hook = 0;
		};
		Owner.Handoff(0, Mode, aInput, aLast, Reset);
		EXPECT_EQ(Owner.Slot(), 0);
		EXPECT_EQ(aInput[!Owner.Slot()].m_Hook, Mode == 1 ? 0 : 1);
		EXPECT_EQ(aInput[0].m_Hook, Mode == 2 ? 0 : 1);
		aInput[0].m_Hook = 1;
		aInput[0].m_Fire = QmInputCounterAfterEvent(aInput[0].m_Fire, 0);
		Owner.Handoff(0, Mode, aInput, aLast, Reset);
		EXPECT_EQ(aInput[0].m_Hook, 1);
		EXPECT_EQ(aInput[0].m_Fire, 0);
		EXPECT_EQ(Count, 1);
		Owner.Handoff(1, Mode, aInput, aLast, Reset);
		EXPECT_EQ(Count, 2);
		EXPECT_EQ(Owner.Slot(), 1);
		EXPECT_EQ(aInput[!Owner.Slot()].m_Fire, 0);
	}
}

TEST(DummyInputRoute, WeaponAndFireCountersWrapSeparatelyOnEachConnection)
{
	const SDummyInputRoute Copy{true, false, 0, 0, 0};
	CNetObj_PlayerInput Last{};
	Last.m_Fire = 63;
	Last.m_NextWeapon = 62;
	Last.m_PrevWeapon = 2;
	CNetObj_PlayerInput Current{};
	Current.m_PrevWeapon = 4;
	CNetObj_PlayerInput Other{};
	Other.m_Fire = 13;
	Other.m_NextWeapon = 2;
	Other.m_PrevWeapon = 62;
	const auto Preview = Copy.Preview(Other, Current, Last);
	EXPECT_EQ(Preview.m_Fire, 14);
	EXPECT_EQ(Preview.m_NextWeapon, 4);
	EXPECT_EQ(Preview.m_PrevWeapon, 0);
}

TEST(QmDummyHammer, RefreshAndResendCadenceCoversThirtySnaps)
{
	const std::vector<SDummyHammerSnap> vSnaps = SimulateDummyHammerSnaps(30);
	ASSERT_EQ(vSnaps.size(), 30u);

	for(const SDummyHammerSnap &Snap : vSnaps)
	{
		const bool Refresh = Snap.m_Index == 0 || Snap.m_Index == QM_DUMMY_HAMMER_INTERVAL;
		const bool Resend = Snap.m_Index == 1 || Snap.m_Index == 2 ||
				    Snap.m_Index == QM_DUMMY_HAMMER_INTERVAL + 1 ||
				    Snap.m_Index == QM_DUMMY_HAMMER_INTERVAL + 2;
		if(Refresh)
			EXPECT_EQ(Snap.m_Action, EDummyHammerSnapAction::REFRESH) << "snap " << Snap.m_Index;
		else if(Resend)
			EXPECT_EQ(Snap.m_Action, EDummyHammerSnapAction::RESEND) << "snap " << Snap.m_Index;
		else
			EXPECT_EQ(Snap.m_Action, EDummyHammerSnapAction::NONE) << "snap " << Snap.m_Index;
	}
}

TEST(QmDummyHammer, EveryRefreshSendsANewHeldFireState)
{
	const std::vector<SDummyHammerSnap> vSnaps = SimulateDummyHammerSnaps(26);
	const SDummyHammerSnap &First = vSnaps[0];
	const SDummyHammerSnap &Second = vSnaps[QM_DUMMY_HAMMER_INTERVAL];
	ASSERT_EQ(First.m_Action, EDummyHammerSnapAction::REFRESH);
	ASSERT_EQ(Second.m_Action, EDummyHammerSnapAction::REFRESH);
	EXPECT_EQ(First.m_FireSent & 1, 1);
	EXPECT_EQ(Second.m_FireSent & 1, 1);
	EXPECT_NE(First.m_FireSent, Second.m_FireSent);
}

TEST(QmDummyHammer, ResendsRepeatTheLastRefreshWithoutToggling)
{
	const std::vector<SDummyHammerSnap> vSnaps = SimulateDummyHammerSnaps(26);
	ASSERT_GE(vSnaps.size(), 3u);
	const int RefreshFire = vSnaps[0].m_FireSent;
	ASSERT_EQ(vSnaps[1].m_Action, EDummyHammerSnapAction::RESEND);
	ASSERT_EQ(vSnaps[2].m_Action, EDummyHammerSnapAction::RESEND);
	EXPECT_EQ(vSnaps[1].m_FireSent, RefreshFire);
	EXPECT_EQ(vSnaps[2].m_FireSent, RefreshFire);
	for(int i = 3; i < QM_DUMMY_HAMMER_INTERVAL; i++)
		EXPECT_EQ(vSnaps[i].m_FireSent, -1) << "snap " << i;
}

TEST(QmDummyHammer, DisablingHammerReleasesTheLastFireState)
{
	// 关闭自动上锤后的第一包把分身开火改写为松开，避免退出 HDF 时多挥一锤。
	EXPECT_EQ(QmReleasedFireState(5), 6);
	EXPECT_EQ(QmReleasedFireState(6), 6);
	EXPECT_EQ(QmReleasedFireState(0), 0);
}

namespace
{
	struct SPrefixInputs
	{
		int m_Tick;
		CNetObj_PlayerInput m_Input{};
		const CNetObj_PlayerInput *Get(int Tick) const { return Tick == m_Tick ? &m_Input : nullptr; }
	};
}

TEST(PredictionPrefix, ComparesMainAndDummyValuesAndMissingTicksBeforeContinuing)
{
	CPredictionPrefix Prefix;
	CPredictionPrefix::SContext Context{};
	Context.m_FirstTick = 12;
	Context.m_PredictDummy = true;
	SPrefixInputs Main{12}, Dummy{13};
	Main.m_Input.m_Direction = 1;
	Dummy.m_Input.m_Fire = 17;
	Prefix.Record(0, Main.Get(12), Dummy.Get(12));
	Prefix.Record(1, Main.Get(13), Dummy.Get(13));
	Prefix.Publish(Context, 13, Prefix.Revision(), true);
	EXPECT_TRUE(Prefix.HasSmoothingCopy());
	EXPECT_TRUE(Prefix.CanResume(Context, 13, 13, Main, &Dummy));
	EXPECT_TRUE(Prefix.CanResume(Context, 13, 14, Main, &Dummy));
	EXPECT_FALSE(Prefix.CanResume(Context, 13, 12, Main, &Dummy));
	EXPECT_FALSE(Prefix.CanResume(Context, 12, 14, Main, &Dummy));

	// 即使输入环还在原址，修正过的开火计数和曾经缺失的输入都必须重算。
	Dummy.m_Input.m_Fire++;
	EXPECT_FALSE(Prefix.CanResume(Context, 13, 14, Main, &Dummy));
	Dummy.m_Input.m_Fire--;
	Main.m_Tick = 13;
	EXPECT_FALSE(Prefix.CanResume(Context, 13, 14, Main, &Dummy));
	Main.m_Tick = 12;
	Main.m_Input.m_TargetY++;
	EXPECT_FALSE(Prefix.CanResume(Context, 13, 14, Main, &Dummy));
}

TEST(PredictionPrefix, RoleFreezeAndInterruptedPublicationCannotShareAReplay)
{
	CPredictionPrefix Prefix;
	CPredictionPrefix::SContext Context{};
	Context.m_FirstTick = 100;
	Context.m_FreezeBoundary = 99;
	SPrefixInputs Main{100};
	Prefix.Record(0, Main.Get(100), nullptr);
	Prefix.Publish(Context, 100, Prefix.Revision(), false);
	ASSERT_TRUE(Prefix.CanResume<SPrefixInputs>(Context, 100, 101, Main, nullptr));
	auto Changed = Context;
	Changed.m_Swapping = !Context.m_Swapping;
	EXPECT_FALSE(Prefix.CanResume<SPrefixInputs>(Changed, 100, 101, Main, nullptr));
	Changed = Context;
	Changed.m_FreezeBoundary++;
	EXPECT_FALSE(Prefix.CanResume<SPrefixInputs>(Changed, 100, 101, Main, nullptr));
	Changed = Context;
	Changed.m_QpiActive = true;
	EXPECT_FALSE(Prefix.CanResume<SPrefixInputs>(Changed, 100, 101, Main, nullptr));
	Prefix.Publish(Changed, 100, Prefix.Revision(), false);
	ASSERT_TRUE(Prefix.CanResume<SPrefixInputs>(Changed, 100, 101, Main, nullptr));
	Changed.m_QpiShots = true;
	EXPECT_FALSE(Prefix.CanResume<SPrefixInputs>(Changed, 100, 101, Main, nullptr));
	const uint64_t OldRevision = Prefix.Revision();
	Prefix.Invalidate();
	Prefix.Publish(Context, 100, OldRevision, true);
	EXPECT_FALSE(Prefix.HasSmoothingCopy());
	EXPECT_FALSE(Prefix.CanResume<SPrefixInputs>(Context, 100, 101, Main, nullptr));
}

TEST(PredictionPrefix, VisualInputIncludesEffectiveDummyOrderAndCannotInvalidateEarlierRealTicks)
{
	CPredictionPrefix Prefix;
	CPredictionPrefix::SContext Context{};
	Context.m_FirstTick = 15;
	Context.m_FastTicks = 2;
	Context.m_ClAntiPingPreInput = 1;
	SPrefixInputs Main{15}, Dummy{15};
	Prefix.Record(0, &Main.m_Input, &Dummy.m_Input);
	auto Fast = Main.m_Input;
	auto Other = Dummy.m_Input;
	Fast.m_TargetX = 40;
	Other.m_Fire = 3;
	Prefix.Record(1, &Fast, &Other, true);
	Prefix.Record(2, &Fast, &Other, false);
	Prefix.Publish(Context, 15, Prefix.Revision(), false, true);
	ASSERT_TRUE(Prefix.HasFastInput());
	EXPECT_TRUE(Prefix.InputsMatch(1, &Fast, &Other, true));
	EXPECT_FALSE(Prefix.InputsMatch(1, &Fast, &Other, false));
	EXPECT_TRUE(Prefix.InputsMatch(2, &Fast, &Other, false));
	++Other.m_Fire;
	EXPECT_FALSE(Prefix.InputsMatch(1, &Fast, &Other, true));
	--Other.m_Fire;
	++Fast.m_TargetX;
	EXPECT_FALSE(Prefix.InputsMatch(2, &Fast, &Other, false));
	Prefix.OnPreInput({18, -1});
	EXPECT_TRUE(Prefix.HasFastInput());
	Prefix.OnPreInput({17, -1});
	EXPECT_FALSE(Prefix.HasFastInput());
	EXPECT_TRUE(Prefix.CanResume(Context, 15, 15, Main, &Dummy));
	Prefix.Publish(Context, 15, Prefix.Revision(), false, true);
	Prefix.OnPreInput({216, 16});
	EXPECT_FALSE(Prefix.HasFastInput());
	EXPECT_TRUE(Prefix.CanResume(Context, 15, 15, Main, &Dummy));
	Prefix.OnPreInput({15, -1});
	EXPECT_FALSE(Prefix.CanResume(Context, 15, 15, Main, &Dummy));
}

TEST(PredictionPrefix, LatePeerInputWakesOnlyTheCurrentPhysicsOrPreviewInterval)
{
	using SChange = CPredictionPrefix::SPreInputChange;
	EXPECT_TRUE((SChange{311, -1}.AffectsPreview(310, 310, 1)));
	EXPECT_TRUE((SChange{310, -1}.AffectsPreview(308, 310, 1)));
	EXPECT_TRUE((SChange{511, 311}.AffectsPreview(308, 310, 1)));
	EXPECT_FALSE((SChange{310, -1}.AffectsPreview(310, 310, 1)));
	EXPECT_FALSE((SChange{312, -1}.AffectsPreview(308, 310, 1)));
	EXPECT_FALSE((SChange{311, -1}.AffectsPreview(308, 310, 0)));
	EXPECT_FALSE((SChange{311, 310}.AffectsPreview(310, 309, 1)));
}

TEST(PredictionPrefix, FuturePreInputOnlyInvalidatesIfItReplacesAPublishedOwnerTick)
{
	auto pHistory = std::make_unique<CQmPreInputHistory>();
	CNetMsg_Sv_PreInput Msg{};
	Msg.m_IntendedTick = 12;
	Msg.m_Owner = 64;
	ASSERT_TRUE(pHistory->Store(Msg));

	CPredictionPrefix Prefix;
	CPredictionPrefix::SContext Context{};
	Context.m_FirstTick = 12;
	Context.m_ClAntiPingPreInput = 1;
	SPrefixInputs Main{12};
	Prefix.Record(0, Main.Get(12), nullptr);
	Prefix.Publish(Context, 12, Prefix.Revision(), false);
	int ReplacedTick = -1;
	Msg.m_IntendedTick = 212;
	Msg.m_Owner = 63;
	ASSERT_TRUE(pHistory->Store(Msg, &ReplacedTick));
	EXPECT_EQ(ReplacedTick, -1);
	Prefix.OnPreInput({Msg.m_IntendedTick, ReplacedTick});
	EXPECT_TRUE(Prefix.CanResume<SPrefixInputs>(Context, 12, 13, Main, nullptr));
	Msg.m_Owner = 64;
	ASSERT_TRUE(pHistory->Store(Msg, &ReplacedTick));
	EXPECT_EQ(ReplacedTick, 12);
	Prefix.OnPreInput({Msg.m_IntendedTick, ReplacedTick});
	EXPECT_FALSE(Prefix.CanResume<SPrefixInputs>(Context, 12, 13, Main, nullptr));

	Prefix.Publish(Context, 12, Prefix.Revision(), false);
	Prefix.OnPreInput({12, 212});
	EXPECT_FALSE(Prefix.CanResume<SPrefixInputs>(Context, 12, 13, Main, nullptr));
}

TEST(QmPreInputHistory, ReplaysBothInputPhasesInClientOrderWithLastValuePerOwner)
{
	auto pHistory = std::make_unique<CQmPreInputHistory>();
	CNetMsg_Sv_PreInput Msg{};
	Msg.m_IntendedTick = 317;
	for(int Id : {MAX_CLIENTS - 1, 64, 0, 63, 64})
	{
		Msg.m_Owner = Id;
		++Msg.m_Fire;
		ASSERT_TRUE(pHistory->Store(Msg));
	}

	for(int Pass = 0; Pass < 2; ++Pass)
	{
		std::vector<int> vOwners;
		pHistory->ForEach(317, [&](int Id, const CNetObj_PlayerInput &Input) {
			vOwners.push_back(Id);
			if(Id == 64)
				EXPECT_EQ(Input.m_Fire, 5);
		});
		EXPECT_EQ(vOwners, (std::vector<int>{0, 63, 64, MAX_CLIENTS - 1}));
	}
}

TEST(QmPreInputHistory, WrapOnlyReplacesTheSendingPlayersSlot)
{
	auto pHistory = std::make_unique<CQmPreInputHistory>();
	CNetMsg_Sv_PreInput Msg{};
	Msg.m_IntendedTick = 12;
	Msg.m_Owner = 1;
	ASSERT_TRUE(pHistory->Store(Msg));
	Msg.m_Owner = 2;
	ASSERT_TRUE(pHistory->Store(Msg));
	Msg.m_IntendedTick = 212;
	ASSERT_TRUE(pHistory->Store(Msg));
	// 另一位玩家延迟到达的旧圈消息仍可用于重算，不能遮住较新的 tick。
	Msg.m_IntendedTick = 12;
	Msg.m_Owner = 3;
	ASSERT_TRUE(pHistory->Store(Msg));

	std::vector<int> vOwners;
	const auto Record = [&](int Id, const CNetObj_PlayerInput &) { vOwners.push_back(Id); };
	pHistory->ForEach(12, Record);
	EXPECT_EQ(vOwners, (std::vector<int>{1, 3}));
	vOwners.clear();
	pHistory->ForEach(212, Record);
	EXPECT_EQ(vOwners, (std::vector<int>{2}));
	vOwners.clear();
	pHistory->ForEach(412, Record);
	EXPECT_TRUE(vOwners.empty());
}

TEST(QmPreInputHistory, PlayerDepartureAndConnectionResetDiscardStaleRecords)
{
	auto pHistory = std::make_unique<CQmPreInputHistory>();
	CNetMsg_Sv_PreInput Msg{};
	for(int Tick : {0, 199})
	{
		Msg.m_IntendedTick = Tick;
		Msg.m_Owner = 66;
		ASSERT_TRUE(pHistory->Store(Msg));
		Msg.m_Owner = 2;
		ASSERT_TRUE(pHistory->Store(Msg));
	}
	pHistory->ResetClient(66);
	for(int Tick : {0, 199})
	{
		std::vector<int> vOwners;
		pHistory->ForEach(Tick, [&](int Id, const CNetObj_PlayerInput &) { vOwners.push_back(Id); });
		EXPECT_EQ(vOwners, (std::vector<int>{2}));
	}
	pHistory->Reset();
	for(int Tick : {0, 199})
		pHistory->ForEach(Tick, [](int, const CNetObj_PlayerInput &) { ADD_FAILURE(); });
}

TEST(QmPreInputHistory, InvalidTickOrOwnerCannotPublishAnInput)
{
	auto pHistory = std::make_unique<CQmPreInputHistory>();
	CNetMsg_Sv_PreInput Msg{};
	Msg.m_IntendedTick = 5;
	Msg.m_Owner = -1;
	EXPECT_FALSE(pHistory->Store(Msg));
	Msg.m_Owner = MAX_CLIENTS;
	EXPECT_FALSE(pHistory->Store(Msg));
	Msg.m_Owner = 0;
	Msg.m_IntendedTick = -1;
	EXPECT_FALSE(pHistory->Store(Msg));
	pHistory->ForEach(-1, [](int, const CNetObj_PlayerInput &) { ADD_FAILURE(); });
	pHistory->ForEach(5, [](int, const CNetObj_PlayerInput &) { ADD_FAILURE(); });
}

TEST(QmPreInputHistory, BothPhasesReadAllSimulationFieldsAndZeroPlayerFlags)
{
	auto pHistory = std::make_unique<CQmPreInputHistory>();
	CNetMsg_Sv_PreInput Msg{};
	Msg.m_Owner = 71;
	Msg.m_IntendedTick = 210;
	Msg.m_Direction = -1;
	Msg.m_TargetX = -218;
	Msg.m_TargetY = 13;
	Msg.m_Jump = 1;
	Msg.m_Fire = 31;
	Msg.m_Hook = 1;
	Msg.m_WantedWeapon = 3;
	Msg.m_NextWeapon = 4;
	Msg.m_PrevWeapon = 5;
	ASSERT_TRUE(pHistory->Store(Msg));
	Msg = {};

	int Calls = 0;
	for(int Phase = 0; Phase < 2; ++Phase)
		pHistory->ForEach(210, [&](int Id, const CNetObj_PlayerInput &Input) {
			EXPECT_EQ(Id, 71);
			EXPECT_EQ(Input.m_Direction, -1);
			EXPECT_EQ(Input.m_TargetX, -218);
			EXPECT_EQ(Input.m_TargetY, 13);
			EXPECT_EQ(Input.m_Jump, 1);
			EXPECT_EQ(Input.m_Fire, 31);
			EXPECT_EQ(Input.m_Hook, 1);
			EXPECT_EQ(Input.m_PlayerFlags, 0);
			EXPECT_EQ(Input.m_WantedWeapon, 3);
			EXPECT_EQ(Input.m_NextWeapon, 4);
			EXPECT_EQ(Input.m_PrevWeapon, 5);
			++Calls;
		});
	EXPECT_EQ(Calls, 2);
}

TEST(QmPreInputHistory, LateOverwriteRemovesOnlyItsOwnerFromTheNewestTick)
{
	auto pHistory = std::make_unique<CQmPreInputHistory>();
	CNetMsg_Sv_PreInput Msg{};
	Msg.m_IntendedTick = 402;
	for(int Id : {1, 64, 65})
	{
		Msg.m_Owner = Id;
		ASSERT_TRUE(pHistory->Store(Msg));
	}

	int ReplacedTick = -1;
	Msg.m_Owner = 64;
	Msg.m_IntendedTick = 2;
	ASSERT_TRUE(pHistory->Store(Msg, &ReplacedTick));
	EXPECT_EQ(ReplacedTick, 402);
	std::vector<int> vOwners;
	const auto Record = [&](int Id, const CNetObj_PlayerInput &) { vOwners.push_back(Id); };
	pHistory->ForEach(402, Record);
	EXPECT_EQ(vOwners, (std::vector<int>{1, 65}));
	vOwners.clear();
	pHistory->ForEach(202, Record);
	EXPECT_TRUE(vOwners.empty());
	pHistory->ForEach(2, Record);
	EXPECT_EQ(vOwners, (std::vector<int>{64}));

	Msg.m_IntendedTick = 402;
	ASSERT_TRUE(pHistory->Store(Msg, &ReplacedTick));
	EXPECT_EQ(ReplacedTick, 2);
	vOwners.clear();
	pHistory->ForEach(402, Record);
	EXPECT_EQ(vOwners, (std::vector<int>{1, 64, 65}));
}

TEST(PredictionPrefix, OnlyAnUnchangedPairOfPublishedRingsCanSkipHistoryReads)
{
	struct SCountingRange
	{
		mutable int m_Reads = 0;
		CNetObj_PlayerInput m_Value{};
		const CNetObj_PlayerInput *Get(int) const
		{
			++m_Reads;
			return &m_Value;
		}
	};
	CPredictionPrefix Prefix;
	CPredictionPrefix::SContext Context{};
	Context.m_FirstTick = 80;
	Context.m_PredictDummy = true;
	SCountingRange Main, Dummy;
	for(int i = 0; i < 12; ++i)
		Prefix.Record(i, &Main.m_Value, &Dummy.m_Value);
	Prefix.Publish(Context, 91, Prefix.Revision(), false, false, {14, 88});
	EXPECT_TRUE(Prefix.CanResume(Context, 91, 92, Main, &Dummy, {14, 88}));
	EXPECT_EQ(Main.m_Reads, 0);
	EXPECT_EQ(Dummy.m_Reads, 0);
	EXPECT_TRUE(Prefix.CanResume(Context, 91, 92, Main, &Dummy, {15, 88}));
	EXPECT_EQ(Main.m_Reads, 12);
	EXPECT_EQ(Dummy.m_Reads, 12);
	Dummy.m_Value.m_Hook = 1;
	EXPECT_FALSE(Prefix.CanResume(Context, 91, 92, Main, &Dummy, {14, 89}));
	EXPECT_FALSE(Prefix.CanResume(Context, 91, 92, Main, &Dummy, {14, 0}));
	Prefix.Invalidate();
	EXPECT_FALSE(Prefix.CanResume(Context, 91, 92, Main, &Dummy, {14, 88}));
}

TEST(QmPreInputHistory, EmptyGroupsReleasePagesWithoutDisturbingOtherPlayers)
{
	CQmPreInputHistory History;
	EXPECT_EQ(History.ResidentBytes(), 0u);
	CNetMsg_Sv_PreInput Msg{};
	Msg.m_Owner = 2;
	Msg.m_IntendedTick = 120;
	ASSERT_TRUE(History.Store(Msg));
	const auto First = History.ResidentBytes();
	EXPECT_GT(First, 0u);
	Msg.m_Owner = 3;
	Msg.m_IntendedTick = 121;
	ASSERT_TRUE(History.Store(Msg));
	EXPECT_EQ(History.ResidentBytes(), First);
	Msg.m_Owner = MAX_CLIENTS - 1;
	ASSERT_TRUE(History.Store(Msg));
	EXPECT_GT(History.ResidentBytes(), First);
	History.ResetClient(3);
	History.ResetClient(2);
	EXPECT_EQ(History.ResidentBytes(), First);
	std::vector<int> vPlayers;
	History.ForEach(121, [&](int Id, const auto &) { vPlayers.push_back(Id); });
	EXPECT_EQ(vPlayers, (std::vector<int>{MAX_CLIENTS - 1}));
	History.Reset();
	EXPECT_EQ(History.ResidentBytes(), 0u);
}

TEST(QmPreInputHistory, RetransmissionKeepsPublishedInputsButAimAndTimingCorrectionsInvalidateThem)
{
	CQmPreInputHistory History;
	CNetMsg_Sv_PreInput Msg{};
	Msg.m_Owner = 64;
	Msg.m_TargetX = -1;
	Msg.m_IntendedTick = 48;
	int Replaced = 0;
	bool Changed = false;
	ASSERT_TRUE(History.Store(Msg, &Replaced, &Changed));
	ASSERT_TRUE(Changed);
	EXPECT_EQ(Replaced, -1);
	const auto Version = History.Revision();
	ASSERT_TRUE(History.Store(Msg, &Replaced, &Changed));
	EXPECT_FALSE(Changed);
	EXPECT_EQ(Replaced, 48);
	EXPECT_EQ(History.Revision(), Version);
	Msg.m_TargetX = 1;
	ASSERT_TRUE(History.Store(Msg, &Replaced, &Changed));
	EXPECT_TRUE(Changed);
	EXPECT_NE(History.Revision(), Version);
	Msg.m_IntendedTick += 200;
	ASSERT_TRUE(History.Store(Msg, &Replaced, &Changed));
	EXPECT_TRUE(Changed);
	EXPECT_EQ(Replaced, 48);
	History.ResetClient(64);
	ASSERT_TRUE(History.Store(Msg, &Replaced, &Changed));
	EXPECT_TRUE(Changed);
	EXPECT_EQ(Replaced, -1);
}

TEST(PredictionPrefix, SnapshotAnchorNeverTreatsAnUnsentPreviewAsCommittedInput)
{
	CPredictionPrefix Prefix;
	CPredictionPrefix::SContext Context{};
	Context.m_FirstTick = 311;
	Context.m_ClAntiPingPreInput = 1;
	Context.m_QpiActive = true;
	Context.m_FastTicks = 1;
	SPrefixInputs Live{311};
	Live.m_Input.m_Direction = 1;
	Prefix.Record(0, Live.Get(311), nullptr);
	Prefix.Publish(Context, 310, Prefix.Revision(), false, true);
	ASSERT_TRUE(Prefix.HasFastInput());
	ASSERT_TRUE(Prefix.CanResume<SPrefixInputs>(Context, 310, 310, Live, nullptr));
	Live.m_Input.m_Direction = -1;
	EXPECT_FALSE(Prefix.InputsMatch(0, Live.Get(311), nullptr));
	EXPECT_TRUE(Prefix.CanResume<SPrefixInputs>(Context, 310, 311, Live, nullptr));
	Prefix.OnPreInput({311, -1});
	EXPECT_FALSE(Prefix.HasFastInput());
	Prefix.Invalidate();
	EXPECT_FALSE(Prefix.CanResume<SPrefixInputs>(Context, 310, 310, Live, nullptr));
	Prefix.Publish(Context, 309, Prefix.Revision(), false, true);
	EXPECT_FALSE(Prefix.HasFastInput());
	Context.m_QpiActive = false;
	Prefix.Publish(Context, 310, Prefix.Revision(), false, true);
	EXPECT_FALSE(Prefix.HasFastInput());
}

TEST(DummyInputRoute, ABufferedTapProducesSamePreviewAndPacketWithoutChangingHeldState)
{
	const SDummyInputRoute Route{true, false, 0, 0, 0};
	CQpiInput Local, Other;
	Local.Hook(true, 35, -21);
	Local.Hook(false, 0, 0);
	Local.Jump(true);
	Local.Jump(false);
	Local.Direction(CQpiInput::EMoveKey::RIGHT, true, false);
	Local.Direction(CQpiInput::EMoveKey::RIGHT, false, false);
	CNetObj_PlayerInput Physical{}, Last{}, Dummy{};
	Physical.m_NextWeapon = 3;
	Physical.m_WantedWeapon = 2;
	Physical.m_Fire = 8;
	Last.m_Fire = 6;
	Last.m_NextWeapon = 1;
	Dummy.m_Fire = 12;
	Dummy.m_NextWeapon = 4;
	const auto Preview = Route.Preview(Dummy, Local.Preview(Physical, true), Last);
	EXPECT_EQ(Preview.m_Fire, 14);
	EXPECT_EQ(Preview.m_NextWeapon, 5); // 主号 1→3 的首个松开在分身上已完成。
	EXPECT_EQ(Preview.m_WantedWeapon, 2);
	EXPECT_EQ(Preview.m_Direction, 1);
	EXPECT_EQ(Preview.m_Jump, 1);
	EXPECT_EQ(Preview.m_Hook, 1);
	EXPECT_EQ(Preview.m_TargetX, 35);
	EXPECT_EQ(Preview.m_TargetY, -21);
	EXPECT_EQ(Dummy.m_Fire, 12);

	auto Output = Physical;
	ASSERT_TRUE(Local.Commit(201, true, true, Output));
	EXPECT_FALSE(Route.Apply(Dummy, Physical, Output, Last));
	EXPECT_EQ(Dummy.m_Direction, 0);
	EXPECT_EQ(Dummy.m_Hook, 0);
	EXPECT_EQ(Dummy.m_Jump, 0);
	auto Packet = Dummy;
	EXPECT_TRUE(Other.CommitDummy(&Output, false, Packet));
	EXPECT_FALSE(QmInputActionsChanged(Packet, Preview));
	EXPECT_EQ(Packet.m_TargetX, Preview.m_TargetX);
	EXPECT_EQ(Packet.m_TargetY, Preview.m_TargetY);
	EXPECT_EQ(Packet.m_PlayerFlags, Preview.m_PlayerFlags);

	Output = Physical;
	ASSERT_TRUE(Local.Commit(202, true, true, Output));
	EXPECT_FALSE(Route.Apply(Dummy, Physical, Output, Physical));
	Packet = Dummy;
	EXPECT_TRUE(Other.CommitDummy(&Output, false, Packet));
	EXPECT_EQ(Packet.m_Fire, 14);
	EXPECT_EQ(Packet.m_NextWeapon, 5);
	EXPECT_EQ(Packet.m_Hook, 0);
	EXPECT_EQ(Packet.m_Jump, 0);
	EXPECT_EQ(Packet.m_Direction, 0);
}

TEST(DummyInputRoute, CopyKeepsTheLastSameTickShotAimDuringReleaseAndDoesNotRepeatTheHook)
{
	const SDummyInputRoute Route{true, false, 0, 0, 0};
	CQpiInput Local, Other;
	Local.Hook(true, 80, 17);
	Local.Hook(false, 0, 0);
	CNetObj_PlayerInput Last{}, Dummy{};
	Dummy.m_Fire = 6;
	const auto Send = [&](int Tick, int Fire, int X) {
		CNetObj_PlayerInput Physical{};
		Physical.m_Fire = Fire;
		Physical.m_TargetX = X;
		Physical.m_TargetY = 92;
		auto Main = Physical;
		Local.Commit(Tick, true, true, Main);
		EXPECT_FALSE(Route.Apply(Dummy, Physical, Main, Last));
		auto Packet = Dummy;
		Other.CommitDummy(&Main, false, Packet);
		EXPECT_EQ(Packet.m_TargetX, Main.m_TargetX);
		EXPECT_EQ(Packet.m_TargetY, Main.m_TargetY);
		EXPECT_EQ(Packet.m_Hook, Main.m_Hook);
		Last = Physical;
		return Packet;
	};
	EXPECT_EQ(Send(311, 0, 10).m_TargetX, 80);
	EXPECT_EQ(Send(311, 1, -55).m_Fire, 7);
	const auto Released = Send(311, 2, 120);
	EXPECT_EQ(Released.m_TargetX, -55);
	EXPECT_EQ(Released.m_Fire, 8);
	EXPECT_EQ(Released.m_Hook, 1);
	const auto Next = Send(312, 2, 31);
	EXPECT_EQ(Next.m_Hook, 0);
	EXPECT_EQ(Next.m_TargetX, 31);
	EXPECT_EQ(Next.m_Fire, 8);
}

TEST(DummyInputRoute, DedicatedButtonsApplyOnceToTheNextSampleIncludingTheLastRelease)
{
	SDummyInputRoute Route{true, true, 0, 1, 1};
	CNetObj_PlayerInput Local{}, Last{}, Dummy{};
	Local.m_Jump = 1;
	Local.m_TargetY = -99;
	Local.m_Fire = 7;
	const auto Preview = Route.Preview(Dummy, Local, Last);
	EXPECT_EQ(Preview.m_TargetY, -99);
	EXPECT_EQ(Preview.m_Hook, 1);
	EXPECT_EQ(Preview.m_Jump, 0);
	EXPECT_EQ(Preview.m_Fire, 1);
	EXPECT_TRUE(Route.Apply(Dummy, Local, Local, Last));
	EXPECT_FALSE(QmInputActionsChanged(Dummy, Preview));
	EXPECT_FALSE(Route.Apply(Dummy, Local, Local, Local));
	Route.m_Hook = 0;
	Route.m_Fire = 0;
	const auto Released = Route.Preview(Dummy, Local, Local);
	EXPECT_EQ(Released.m_Fire, 2);
	EXPECT_EQ(Released.m_Hook, 0);
	EXPECT_TRUE(Route.Apply(Dummy, Local, Local, Local));
	EXPECT_FALSE(Route.Apply(Dummy, Local, Local, Local));
	EXPECT_FALSE(QmInputActionsChanged(Dummy, Released));
}

TEST(QpiDummyActions, OnlyTheDummyIsFreeAndAnIndependentPressCanUseItsTickImmediately)
{
	CQpiDummyActions Actions;
	CQmDummyButtons Buttons;
	const SDummyInputRoute Copy{true, false, 0, 0, 0};
	const SDummyInputRoute Down{true, true, 0, 1, 1};
	Actions.Record(Copy, Down, -13, 47);
	Actions.Record(Down, Copy, 0, 0);
	CNetObj_PlayerInput Sent{}, Dummy{};
	Sent.m_Direction = -1;
	Sent.m_Fire = 19;
	Sent.m_NextWeapon = 12;
	Sent.m_TargetX = 76;
	Dummy.m_Fire = 18;
	Dummy.m_NextWeapon = 2;
	const auto Link = Actions.Sample(33, 0, Copy, Sent, Sent, Dummy, Buttons).m_Link;
	EXPECT_TRUE(Link.m_Copy);
	EXPECT_TRUE(Link.m_OwnButtons);
	EXPECT_EQ(Dummy.m_Direction, -1);
	EXPECT_EQ(Dummy.m_Fire, 19);
	EXPECT_EQ(Dummy.m_NextWeapon, 2);
	EXPECT_EQ(Dummy.m_Hook, 1);
	EXPECT_EQ(Dummy.m_TargetX, -13);
	EXPECT_EQ(Dummy.m_TargetY, 47);
	EXPECT_TRUE(Buttons.TakeSend());
}

TEST(QpiDummyActions, DeferredCopyKeepsCounterDeltasAndCancellationDropsTheOldOwner)
{
	CQpiDummyActions Actions;
	CQmDummyButtons Buttons;
	const SDummyInputRoute Copy{true, false, 0, 0, 0};
	CNetObj_PlayerInput Last{}, Physical{}, Packet{}, Dummy{};
	Last.m_Fire = INPUT_STATE_MASK - 1;
	Last.m_NextWeapon = INPUT_STATE_MASK - 1;
	Packet.m_Fire = 1;
	Packet.m_NextWeapon = 0;
	Packet.m_TargetX = 53;
	Physical = Packet;
	Actions.Prepare(80, Copy, {1, Physical, Packet, Last});
	Actions.Prepare(81, Copy, {1, Physical, Packet, Packet});
	ASSERT_TRUE(Actions.Prepared(81, 1));
	ASSERT_FALSE(Actions.Prepared(81, 0));
	Actions.Sample(81, 1, Copy, {}, {}, Dummy, Buttons);
	EXPECT_EQ(Dummy.m_Fire, 3);
	EXPECT_EQ(Dummy.m_NextWeapon, 2);
	EXPECT_EQ(Dummy.m_TargetX, 53);
	EXPECT_FALSE(Actions.Prepared(81, 1));
	Actions.Prepare(82, Copy, {1, Physical, Packet, Last});
	Actions.Cancel();
	EXPECT_FALSE(Actions.Prepared(82, 1));
	Actions.Sample(82, 0, Copy, {}, {}, Dummy, Buttons);
	EXPECT_EQ(Dummy.m_Fire, 3);
	EXPECT_EQ(Dummy.m_NextWeapon, 2);
	EXPECT_EQ(Dummy.m_TargetX, 0);
}

TEST(QpiDummyActions, DeferredTapIsPreviewedAndSampledOnceWithoutChangingHeldButtons)
{
	CQpiDummyActions Actions;
	CQpiInput Other;
	CQmDummyButtons Buttons;
	const SDummyInputRoute Copy{true, false, 0, 0, 0};
	CNetObj_PlayerInput Held{}, Tap{}, Dummy{};
	Held.m_TargetX = 110;
	Tap.m_TargetX = -70;
	Tap.m_TargetY = 38;
	Tap.m_Hook = Tap.m_Jump = 1;
	Tap.m_Direction = -1;
	Actions.Prepare(40, Copy, {0, Held, Tap, Held});
	for(int i = 0; i < 3; ++i)
	{
		const auto Preview = Actions.PreviewCopy(40, Copy, {0, Held, Held, Held}, Dummy, Buttons).m_Output;
		EXPECT_EQ(Preview.m_Hook, 1);
		EXPECT_EQ(Preview.m_Jump, 1);
		EXPECT_EQ(Preview.m_Direction, -1);
		EXPECT_EQ(Preview.m_TargetX, -70);
		EXPECT_EQ(Preview.m_TargetY, 38);
	}
	Actions.Prepare(41, Copy, {0, Held, Held, Held});
	const auto Sample = Actions.Sample(41, 0, Copy, Held, Held, Dummy, Buttons);
	auto Packet = Dummy;
	ASSERT_TRUE(Sample.m_Link.m_Copy);
	EXPECT_TRUE(Other.CommitDummy(&Sample.m_Source, Sample.m_Link.m_OwnButtons, Packet));
	EXPECT_EQ(Packet.m_Hook, 1);
	EXPECT_EQ(Packet.m_Jump, 1);
	EXPECT_EQ(Packet.m_Direction, -1);
	EXPECT_EQ(Packet.m_TargetX, -70);
	EXPECT_EQ(Packet.m_TargetY, 38);
	EXPECT_EQ(Dummy.m_Hook, 0);
	EXPECT_EQ(Dummy.m_Jump, 0);
	EXPECT_EQ(Dummy.m_Direction, 0);
	Actions.Prepare(42, Copy, {0, Held, Held, Held});
	const auto Released = Actions.Sample(42, 0, Copy, Held, Held, Dummy, Buttons);
	Packet = Dummy;
	EXPECT_TRUE(Other.CommitDummy(&Released.m_Source, false, Packet));
	EXPECT_EQ(Packet.m_Hook, 0);
	EXPECT_EQ(Packet.m_Jump, 0);
	EXPECT_EQ(Packet.m_Direction, 0);
	EXPECT_EQ(Packet.m_TargetX, 110);
}

TEST(QpiDummyActions, DeferredCopyGivesPriorityToCurrentShotAndDirectionAndExpiresAfterAGap)
{
	CQpiDummyActions Actions;
	CQmDummyButtons Buttons;
	const SDummyInputRoute Copy{true, false, 0, 0, 0};
	CNetObj_PlayerInput Held{}, Tap{}, New{}, Dummy{};
	Tap.m_Hook = 1;
	Tap.m_Direction = -1;
	Tap.m_Fire = 2;
	Tap.m_TargetX = -300;
	Actions.Prepare(60, Copy, {0, Held, Tap, {}});
	Held.m_Fire = Tap.m_Fire;
	New.m_Direction = 1;
	New.m_Fire = 3;
	New.m_TargetX = 200;
	const auto Preview = Actions.PreviewCopy(60, Copy, {0, New, New, Held}, Dummy, Buttons).m_Output;
	EXPECT_EQ(Preview.m_Fire, 3);
	EXPECT_EQ(Preview.m_Direction, 1);
	EXPECT_EQ(Preview.m_TargetX, 200);
	Actions.Prepare(61, Copy, {0, New, New, Held});
	const auto Sample = Actions.Sample(61, 0, Copy, New, New, Dummy, Buttons);
	EXPECT_EQ(Sample.m_Source.m_Direction, 1);
	EXPECT_EQ(Dummy.m_TargetX, 200);
	EXPECT_EQ(Dummy.m_Fire, 3);

	Actions.Prepare(62, Copy, {0, Held, Tap, {}});
	Actions.Prepare(64, Copy, {0, Held, Held, Held});
	const auto AfterGap = Actions.Sample(64, 0, Copy, Held, Held, Dummy, Buttons);
	EXPECT_EQ(AfterGap.m_Source.m_Hook, 0);
	EXPECT_EQ(AfterGap.m_Source.m_Direction, 0);
	EXPECT_EQ(Dummy.m_Fire, 3);
}

TEST(QpiDummyActions, CompleteHookTapKeepsItsAimUntilThePhysicalConnectionIsSampled)
{
	CQpiDummyActions Actions;
	CQmDummyButtons Buttons;
	CNetObj_PlayerInput Dummy{}, Main{};
	Main.m_TargetX = 800;
	const SDummyInputRoute Off{true, false, 0, 0, 0};
	const SDummyInputRoute Held{true, true, 0, 0, 1};
	Actions.Record(Off, Held, -340, 27);
	Actions.Record(Held, Off, 200, 30);
	for(int i = 0; i < 4; ++i)
	{
		const auto Preview = Actions.Preview(Off).Preview(Dummy, Main, {}, Buttons);
		EXPECT_EQ(Preview.m_Hook, 1);
		EXPECT_EQ(Preview.m_TargetX, -340);
		EXPECT_EQ(Preview.m_TargetY, 27);
	}
	ASSERT_TRUE(Actions.Commit(31, Off).Apply(Dummy, Main, Main, {}, &Buttons));
	EXPECT_TRUE(Buttons.TakeSend());
	EXPECT_EQ(Dummy.m_Hook, 1);
	EXPECT_EQ(Dummy.m_TargetX, -340);
	EXPECT_EQ(Actions.Commit(31, Off).m_Hook, 1);
	EXPECT_TRUE(Actions.Pending());
	EXPECT_EQ(Actions.Preview(Off).Preview(Dummy, Main, {}, Buttons).m_Hook, 0);
	EXPECT_TRUE(Actions.Commit(32, Off).Apply(Dummy, Main, Main, {}, &Buttons));
	EXPECT_FALSE(Actions.Pending());
	EXPECT_EQ(Dummy.m_Hook, 0);
	EXPECT_TRUE(Buttons.TakeSend());
	EXPECT_FALSE(Buttons.Held());
}

TEST(QpiDummyActions, IndependentTapKeepsItsOwnTimingDuringDelayedCopiedMovement)
{
	CQpiDummyActions Actions;
	CQmDummyButtons Buttons;
	const SDummyInputRoute Copy{true, false, 0, 0, 0};
	const SDummyInputRoute Press{true, true, 0, 1, 1};
	Actions.Record(Copy, Press, -340, 27);
	Actions.Record(Press, Copy, 0, 0);
	CNetObj_PlayerInput Previous{}, Main{}, Last{};
	Previous.m_Direction = -1;
	Previous.m_Fire = 62;
	Main.m_Direction = 1;
	Main.m_TargetX = 452;
	Main.m_Jump = 1;
	const auto Preview = Actions.Preview(Copy);
	const auto Link = Preview.Link(Buttons);
	EXPECT_NE(Link, Copy.Link(Buttons));
	EXPECT_TRUE(Link.m_Copy);
	EXPECT_TRUE(Link.m_OwnButtons);
	auto Actual = Previous;
	const auto Committed = Actions.Commit(34, Copy);
	EXPECT_EQ(Committed.Link(Buttons), Link);
	ASSERT_TRUE(Committed.Apply(Actual, Main, Main, Last, &Buttons));
	const auto Held = SDummyInputRoute::DelayedCopy(Link, Previous, Actual, &Last);
	EXPECT_EQ(Held.m_Direction, -1);
	EXPECT_EQ(Held.m_Hook, 1);
	EXPECT_EQ(Held.m_Fire, 63);
	EXPECT_EQ(Held.m_Jump, 0);
	EXPECT_EQ(Held.m_TargetX, -340);
	EXPECT_EQ(Held.m_TargetY, 27);

	const auto Restore = Actions.Commit(35, Copy);
	const auto Release = Restore.Link(Buttons);
	EXPECT_TRUE(Release.m_ReleaseHook);
	EXPECT_TRUE(Release.m_ReleaseFire);
	EXPECT_FALSE(Release.m_ReleaseJump);
	Previous = Actual;
	Main.m_Direction = -1;
	Main.m_Fire = 1;
	ASSERT_TRUE(Restore.Apply(Actual, Main, Main, Last, &Buttons));
	const auto Delayed = SDummyInputRoute::DelayedCopy(Release, Previous, Actual, &Last);
	EXPECT_EQ(Delayed.m_Direction, 1);
	EXPECT_EQ(Delayed.m_Hook, 0);
	EXPECT_EQ(Delayed.m_Fire, 0);
	EXPECT_EQ(Actual.m_Fire, 1);
	EXPECT_EQ(Actual.m_Jump, 1);
	EXPECT_EQ(Delayed.m_Jump, 0);
	EXPECT_EQ(Restore.Link(Buttons), Copy.Link());
}

TEST(QpiDummyActions, EndingIndependentControlCanResumeAnAlreadyHeldMainHook)
{
	CQmDummyButtons Buttons;
	CNetObj_PlayerInput Previous{}, Main{}, Current{};
	ASSERT_TRUE(Buttons.Apply(Previous, 1, 0, 1));
	Main.m_Hook = 1;
	const SDummyInputRoute Copy{true, false, 0, 0, 0};
	const auto Link = Copy.Link(Buttons);
	const auto Held = SDummyInputRoute::DelayedCopy(Link, Previous, Current, &Main);
	EXPECT_EQ(Held.m_Hook, 1);
	EXPECT_EQ(Held.m_Jump, 0);
	const auto NoPriorMain = SDummyInputRoute::DelayedCopy(Link, Previous, Current, nullptr);
	EXPECT_EQ(NoPriorMain.m_Hook, 0);
	EXPECT_EQ(NoPriorMain.m_Jump, 0);
}

TEST(PredictionPrefix, MatchingButtonValuesCannotReuseAPreviewWithDifferentOwners)
{
	CPredictionPrefix Prefix;
	CNetObj_PlayerInput Main{}, Dummy{};
	Main.m_Hook = Dummy.m_Hook = 1;
	const SDummyInputRoute Copy{true, false, 0, 0, 0};
	const SDummyInputRoute Own{true, true, 0, 0, 1};
	Prefix.Record(0, &Main, &Dummy);
	Prefix.Record(1, &Main, &Dummy, true, Own.Link());
	EXPECT_TRUE(Prefix.InputsMatch(0, &Main, &Dummy));
	EXPECT_TRUE(Prefix.InputsMatch(1, &Main, &Dummy, true, Own.Link()));
	EXPECT_FALSE(Prefix.InputsMatch(1, &Main, &Dummy, true, Copy.Link()));
	EXPECT_FALSE(Prefix.InputsMatch(1, &Main, &Dummy, true));
}

TEST(QpiDummyActions, SimultaneousJumpAndFireShareOneTickAndLeaveHammerOnlyOnce)
{
	CQpiDummyActions Actions;
	CQmDummyButtons Buttons;
	CNetObj_PlayerInput Dummy{};
	Buttons.LeaveHammer(Dummy, INPUT_STATE_MASK);
	EXPECT_EQ(Dummy.m_Fire, 0);
	const SDummyInputRoute Off{};
	const SDummyInputRoute Press{false, true, 1, 1, 0};
	Actions.Record(Off, Press, 0, 0);
	Actions.Record(Press, Off, 0, 0);
	EXPECT_TRUE(Actions.Commit(50, Off).Apply(Dummy, {}, {}, {}, &Buttons));
	EXPECT_EQ(Dummy.m_Jump, 1);
	EXPECT_EQ(Dummy.m_Fire, 1);
	EXPECT_TRUE(Buttons.TakeSend());
	EXPECT_FALSE(Actions.Commit(50, Off).Apply(Dummy, {}, {}, {}, &Buttons));
	EXPECT_EQ(Dummy.m_Fire, 1);
	EXPECT_TRUE(Actions.Commit(51, Off).Apply(Dummy, {}, {}, {}, &Buttons));
	EXPECT_EQ(Dummy.m_Jump, 0);
	EXPECT_EQ(Dummy.m_Fire, 2);
	EXPECT_TRUE(Buttons.TakeSend());
}

TEST(QpiDummyActions, RapidRehookKeepsTheReleaseAndCanBeCancelledOnSwap)
{
	CQpiDummyActions Actions;
	const SDummyInputRoute Off{};
	const SDummyInputRoute Hook{false, true, 0, 0, 1};
	Actions.Record(Off, Hook, 0, 0);
	Actions.Record(Hook, Off, 0, 0);
	Actions.Record(Off, Hook, 0, 0);
	EXPECT_EQ(Actions.Commit(101, Hook).m_Hook, 1);
	EXPECT_EQ(Actions.Commit(102, Hook).m_Hook, 0);
	EXPECT_EQ(Actions.Preview(Hook).m_Hook, 1);
	Actions.Cancel();
	EXPECT_FALSE(Actions.Pending());
	EXPECT_EQ(Actions.Commit(102, Off).m_Hook, 0);
}

TEST(DummyInputRoute, ReleasingTheControlAndItsLastButtonTogetherStillSendsNeutralInput)
{
	const SDummyInputRoute Held{false, true, 1, 1, 1};
	const SDummyInputRoute Off{};
	CQmDummyButtons Buttons;
	CNetObj_PlayerInput Dummy{};
	Dummy.m_Fire = 16;
	const auto Preview = Held.Preview(Dummy, {}, {}, Buttons);
	EXPECT_EQ(Preview.m_Fire, 17);
	EXPECT_FALSE(Buttons.Held());
	EXPECT_FALSE(Buttons.TakeSend());
	EXPECT_TRUE(Held.Apply(Dummy, {}, {}, {}, &Buttons));
	EXPECT_TRUE(Buttons.Held());
	EXPECT_TRUE(Buttons.TakeSend());
	EXPECT_FALSE(Buttons.TakeSend());
	EXPECT_FALSE(Held.Apply(Dummy, {}, {}, {}, &Buttons));
	EXPECT_FALSE(Buttons.TakeSend());

	for(int Frame = 0; Frame < 5; ++Frame)
	{
		const auto Released = Off.Preview(Dummy, {}, {}, Buttons);
		EXPECT_EQ(Released.m_Fire, 18);
		EXPECT_EQ(Released.m_Hook, 0);
		EXPECT_EQ(Released.m_Jump, 0);
	}
	EXPECT_TRUE(Buttons.Held());
	EXPECT_FALSE(Buttons.TakeSend());
	EXPECT_TRUE(Off.Apply(Dummy, {}, {}, {}, &Buttons));
	EXPECT_FALSE(Buttons.Held());
	EXPECT_EQ(Dummy.m_Fire, 18);
	EXPECT_EQ(Dummy.m_Hook, 0);
	EXPECT_EQ(Dummy.m_Jump, 0);
	EXPECT_TRUE(Buttons.TakeSend());
	EXPECT_FALSE(Buttons.TakeSend());
}

TEST(DummyInputRoute, IndependentFireKeepsCountingThroughReleaseAndWrap)
{
	SDummyInputRoute Route{false, true, 0, 1, 0};
	CQmDummyButtons Buttons;
	CNetObj_PlayerInput Dummy{};
	Dummy.m_Fire = INPUT_STATE_MASK - 3;
	for(int Step = 1; Step <= 5; ++Step)
	{
		Route.m_Fire = Step & 1;
		const int Before = Dummy.m_Fire;
		const auto Preview = Route.Preview(Dummy, {}, {}, Buttons);
		EXPECT_TRUE(Route.Apply(Dummy, {}, {}, {}, &Buttons));
		EXPECT_EQ(Dummy.m_Fire, Preview.m_Fire);
		EXPECT_EQ(Dummy.m_Fire, (Before + 1) & INPUT_STATE_MASK);
		EXPECT_EQ(QmInputHasPress(Before, Dummy.m_Fire), Route.m_Fire != 0);
		EXPECT_TRUE(Buttons.TakeSend());
	}
}

TEST(DummyInputRoute, SwitchingToCopyReleasesOwnedFireBeforeApplyingTheNewShot)
{
	const SDummyInputRoute Held{false, true, 0, 1, 1};
	const SDummyInputRoute Copy{true, false, 0, 0, 0};
	CQmDummyButtons Buttons;
	CNetObj_PlayerInput Dummy{}, Main{}, Last{};
	Dummy.m_Fire = 8;
	ASSERT_TRUE(Held.Apply(Dummy, {}, {}, {}, &Buttons));
	ASSERT_TRUE(Buttons.TakeSend());
	Main.m_Fire = 1;
	Main.m_TargetX = 49;
	const auto Preview = Copy.Preview(Dummy, Main, Last, Buttons);
	EXPECT_EQ(Preview.m_Fire, 11);
	EXPECT_EQ(Preview.m_Hook, 0);
	(void)Copy.Apply(Dummy, Main, Main, Last, &Buttons);
	EXPECT_EQ(Dummy.m_Fire, 11);
	EXPECT_EQ(Dummy.m_TargetX, 49);
	EXPECT_FALSE(Buttons.Held());
	EXPECT_TRUE(Buttons.TakeSend());
	Buttons.Release(Dummy);
	EXPECT_EQ(Dummy.m_Fire, 11);
	EXPECT_FALSE(Buttons.TakeSend());
}

TEST(DummyInputRoute, OnlyIndependentButtonsAreReleasedOnMenuOrSlotHandoff)
{
	const SDummyInputRoute Held{false, true, 1, 1, 1};
	CQmDummyButtons Buttons;
	CNetObj_PlayerInput Dummy{};
	Dummy.m_Hook = 1;
	Dummy.m_TargetX = 45;
	Dummy.m_Fire = 28;
	Dummy.m_Direction = -1;
	ASSERT_TRUE(Held.Apply(Dummy, {}, {}, {}, &Buttons));
	ASSERT_TRUE(Buttons.TakeSend());
	Buttons.Release(Dummy);
	Buttons.Release(Dummy);
	EXPECT_EQ(Dummy.m_Hook, 1);
	EXPECT_EQ(Dummy.m_Jump, 0);
	EXPECT_EQ(Dummy.m_Direction, -1);
	EXPECT_EQ(Dummy.m_TargetX, 45);
	EXPECT_EQ(Dummy.m_Fire, 30);
	CQmDummyInputOwner Owner;
	CNetObj_PlayerInput aInput[2] = {{}, Dummy};
	CNetObj_PlayerInput aLast[2]{};
	Owner.Handoff(1, 0, aInput, aLast, [](int) {});
	EXPECT_EQ(aInput[Owner.Slot()].m_Fire, 30);
	EXPECT_TRUE(Buttons.TakeSend());
	EXPECT_FALSE(Buttons.TakeSend());
}

TEST(DummyInputRoute, ADeliberatelyHeldHookOutlivesControlUntilTheKeyIsReleased)
{
	SDummyInputRoute Route{false, true, 0, 0, 1};
	CQmDummyButtons Buttons;
	CNetObj_PlayerInput Dummy{};
	ASSERT_TRUE(Route.Apply(Dummy, {}, {}, {}, &Buttons));
	ASSERT_TRUE(Buttons.TakeSend());
	Route.m_Control = false;
	(void)Route.Apply(Dummy, {}, {}, {}, &Buttons);
	EXPECT_EQ(Dummy.m_Hook, 1);
	EXPECT_TRUE(Buttons.Held());
	EXPECT_FALSE(Buttons.TakeSend());
	Route.m_Hook = 0;
	(void)Route.Apply(Dummy, {}, {}, {}, &Buttons);
	EXPECT_EQ(Dummy.m_Hook, 0);
	EXPECT_FALSE(Buttons.Held());
	EXPECT_TRUE(Buttons.TakeSend());
}

TEST(DummyInputRoute, CopiedAimTracksAnIndependentActionOnlyUntilItsFirstSample)
{
	SDummyInputRoute Route{true, true, 0, 0, 1};
	CNetObj_PlayerInput Dummy{}, Main{};
	Main.m_TargetX = 5;
	const auto First = Route.Preview(Dummy, Main, Main);
	Main.m_TargetX = -80;
	const auto Next = Route.Preview(Dummy, Main, Main);
	EXPECT_TRUE(Route.NeedsReplay(Next, First, Dummy));
	EXPECT_FALSE(Route.NeedsReplay(Next, Next, Dummy));
	EXPECT_TRUE(Route.Apply(Dummy, Main, Main, Main));
	EXPECT_FALSE(Route.NeedsReplay(Next, First, Dummy));
	Route.m_Fire = 1;
	Main.m_TargetX = 11;
	const auto Shot = Route.Preview(Dummy, Main, Main);
	Main.m_TargetY = -33;
	const auto Aimed = Route.Preview(Dummy, Main, Main);
	EXPECT_TRUE(Route.NeedsReplay(Aimed, Shot, Dummy));
	EXPECT_TRUE(Route.Apply(Dummy, Main, Main, Main));
	EXPECT_FALSE(Route.NeedsReplay(Aimed, Shot, Dummy));
}

TEST(DummyInputRoute, HeldFireUsesDummyAimDependencyWithBothCopyModes)
{
	for(bool Independent : {false, true})
	{
		SDummyInputRoute Route{true, Independent, 0, 1, 0};
		CNetObj_PlayerInput Dummy{}, Main{};
		Dummy.m_Fire = 1;
		Main.m_TargetX = 80;
		const auto First = Route.Preview(Dummy, Main, Main);
		Main.m_TargetX = -80;
		const auto Next = Route.Preview(Dummy, Main, Main);
		ASSERT_EQ(Next.m_Fire, Dummy.m_Fire);
		EXPECT_FALSE(Route.NeedsReplay(Next, First, Dummy, false));
		EXPECT_TRUE(Route.NeedsReplay(Next, First, Dummy, true));
		EXPECT_FALSE(Route.NeedsReplay(Next, Next, Dummy, true));
		Route.m_Copy = false;
		EXPECT_FALSE(Route.NeedsReplay(Next, First, Dummy, true));
	}
}

TEST(DummyInputRoute, IndependentControlLeavesDirectionAndWeaponCountersUntouched)
{
	const SDummyInputRoute Route{false, true, 1, 0, 0};
	CNetObj_PlayerInput Local{}, Dummy{};
	Dummy.m_Direction = -1;
	Dummy.m_TargetX = 98;
	Dummy.m_PrevWeapon = 9;
	Dummy.m_Fire = 11;
	Local.m_Direction = 1;
	Local.m_TargetX = -33;
	Local.m_PrevWeapon = 12;
	EXPECT_TRUE(Route.Apply(Dummy, Local, Local, {}));
	EXPECT_EQ(Dummy.m_Direction, -1);
	EXPECT_EQ(Dummy.m_TargetX, 98);
	EXPECT_EQ(Dummy.m_PrevWeapon, 9);
	EXPECT_EQ(Dummy.m_Jump, 1);
	EXPECT_EQ(Dummy.m_Fire, 12);
}

TEST(DummyInputRoute, DelayedMirroredMotionKeepsTheIndependentHammerAndHookOnOneSampledAim)
{
	const SDummyInputRoute Route{true, true, 1, 11, 1};
	CNetObj_PlayerInput Previous{}, Main{}, Last{};
	Previous.m_Direction = -1;
	Previous.m_TargetX = 44;
	Previous.m_TargetY = 5;
	Previous.m_WantedWeapon = 2;
	Previous.m_NextWeapon = 10;
	Previous.m_PrevWeapon = 4;
	Previous.m_Fire = 10;
	Previous.m_PlayerFlags = PLAYERFLAG_CHATTING;
	Main.m_Direction = 1;
	Main.m_TargetX = -127;
	Main.m_TargetY = 63;
	Main.m_WantedWeapon = 3;
	Main.m_NextWeapon = 2;
	Main.m_PrevWeapon = 2;
	const auto Actual = Route.Preview(Previous, Main, Last);
	const auto Held = Route.DelayedCopyWithIndependentButtons(Previous, Actual);
	EXPECT_EQ(Held.m_Direction, -1);
	EXPECT_EQ(Held.m_WantedWeapon, 2);
	EXPECT_EQ(Held.m_NextWeapon, 10);
	EXPECT_EQ(Held.m_PrevWeapon, 4);
	EXPECT_EQ(Held.m_Jump, 1);
	EXPECT_EQ(Held.m_Hook, 1);
	EXPECT_EQ(Held.m_Fire, 11);
	EXPECT_EQ(Held.m_TargetX, Actual.m_TargetX);
	EXPECT_EQ(Held.m_TargetY, Actual.m_TargetY);
	EXPECT_EQ(Held.m_PlayerFlags, Actual.m_PlayerFlags);
	EXPECT_EQ(Previous.m_Fire, 10);
	EXPECT_EQ(Actual.m_Direction, 1);
	EXPECT_EQ(Actual.m_NextWeapon, 12);
}

TEST(DummyInputRoute, DelayedCopyUsesCurrentAimForWrappedFireTapsAndHeldAutofire)
{
	CNetObj_PlayerInput Previous{}, Current{};
	Previous.m_TargetX = -50;
	Current.m_TargetX = 80;
	Current.m_TargetY = 32;
	Previous.m_Fire = INPUT_STATE_MASK - 1;
	Current.m_Fire = 0;
	const auto Tap = SDummyInputRoute::DelayedCopyWithIndependentButtons(Previous, Current);
	EXPECT_EQ(Tap.m_Fire, 0);
	EXPECT_EQ(Tap.m_TargetX, 80);
	EXPECT_EQ(Tap.m_TargetY, 32);
	Previous.m_Fire = Current.m_Fire = 5;
	const auto Autofire = SDummyInputRoute::DelayedCopyWithIndependentButtons(Previous, Current);
	EXPECT_EQ(Autofire.m_Fire, 5);
	EXPECT_EQ(Autofire.m_TargetX, 80);
	EXPECT_EQ(Autofire.m_TargetY, 32);
}

TEST(DummyInputRoute, DelayedCopyRetainsIndependentReleasesWithoutInventingAnotherShot)
{
	CNetObj_PlayerInput Previous{}, Current{};
	Previous.m_TargetX = -21;
	Previous.m_Fire = INPUT_STATE_MASK;
	Previous.m_Hook = 1;
	Current.m_TargetX = 33;
	Current.m_Jump = 1;
	const auto Held = SDummyInputRoute::DelayedCopyWithIndependentButtons(Previous, Current);
	EXPECT_EQ(Held.m_Hook, 0);
	EXPECT_EQ(Held.m_Fire, 0);
	EXPECT_EQ(Held.m_Jump, 1);
	EXPECT_FALSE(QmInputHasPress(Previous.m_Fire, Held.m_Fire));
	EXPECT_EQ(Held.m_TargetX, -21);
}

TEST(DummyInputRoute, NonPrecisionPreviewKeepsPacketButtonsAndOtherWeaponCounters)
{
	const SDummyInputRoute Route{true, true, 0, 0, 0};
	CNetObj_PlayerInput Main{}, Other{}, Sent{};
	Main.m_Direction = 1;
	Main.m_TargetX = 96;
	Main.m_Jump = 1;
	Other.m_Fire = 5;
	Other.m_WantedWeapon = 4;
	Other.m_NextWeapon = 10;
	Sent.m_Fire = 9;
	Sent.m_Hook = 1;
	const auto Out = Route.FastPreview(Main, Other, &Sent);
	EXPECT_EQ(Out.m_Direction, 1);
	EXPECT_EQ(Out.m_TargetX, 96);
	EXPECT_EQ(Out.m_Jump, 0);
	EXPECT_EQ(Out.m_Hook, 1);
	EXPECT_EQ(Out.m_Fire, 9);
	EXPECT_EQ(Out.m_WantedWeapon, 4);
	EXPECT_EQ(Out.m_NextWeapon, 10);
	const auto Empty = Route.FastPreview(Main, Other, nullptr);
	EXPECT_EQ(Empty.m_Fire, 0);
	EXPECT_EQ(Empty.m_Hook, 0);
}
