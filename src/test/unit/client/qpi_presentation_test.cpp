#include <game/client/prediction/qpi_frame.h>
#include <game/client/prediction/qpi_motion.h>
#include <game/gamecore.h>

#include <gtest/gtest.h>

TEST(QpiFrame, ReleasedPeerKeepsTheDisplayedTimeAtBothBoundariesWithoutRemainingLinked)
{
	CQpiFrame Frame;
	const auto Publish = [&](int Tick, int Target) {
		Frame.Begin(Tick, 3);
		Frame.Track(3, -1, -1, Target, -1, -1);
		Frame.Track(4, -1, -1, -1, -1, -1);
		Frame.Publish(Tick, 3, false, [&](int, auto &Actor) { Actor.m_Core.m_X = Tick; });
	};
	Publish(600, 4);
	EXPECT_FALSE(Frame.Select(4, false).Releasing());
	float Previous = 601.0f;
	for(int Tick = 601; Tick <= 608; ++Tick)
	{
		Frame.Invalidate();
		Publish(Tick, -1);
		ASSERT_TRUE(Frame.Select(4, false).Releasing());
		EXPECT_EQ(Frame.Select(4, false).Linked(), nullptr);
		ASSERT_NE(Frame.Select(4, true).m_pCharacter, nullptr);
		EXPECT_EQ(Frame.Select(4, true).m_pCharacter->m_Core.m_X, Tick);
		for(int Step = 0; Step <= 40; ++Step)
		{
			const auto Phase = Frame.Select(4, false).Phase(Step / 40.0f, 1.0f);
			const float Current = Phase.Elapsed(Tick, 0);
			if(Step == 0)
				EXPECT_FLOAT_EQ(Current, Previous);
			else
				EXPECT_GT(Current, Previous);
			Previous = Current;
		}
	}
	EXPECT_FLOAT_EQ(Previous, 608.0f);
	Publish(609, -1);
	EXPECT_FALSE(Frame.Select(4, false).Releasing());
	EXPECT_EQ(Frame.Select(4, true).m_pCharacter, nullptr);
}

TEST(QpiFrame, SwitchingFromHookedDummyToReleaseKeepsTheDisplayedTickUntilControlSwaps)
{
	CQpiFrame Frame;
	constexpr int Main = 42;
	constexpr int Dummy = 17;
	const auto Publish = [&](int Tick, int Controlled, int Target) {
		Frame.Begin(Tick, Controlled);
		Frame.Track(Main, -1, -1, Target, -1, -1);
		Frame.Track(Dummy, -1, -1, -1, -1, -1);
		Frame.Publish(Tick, Controlled, false, [&](int, auto &Out) { Out.m_Core.m_X = Tick; });
	};
	Publish(600, Main, Dummy);
	const auto Linked = Frame.Select(Dummy, false);
	ASSERT_NE(Linked.Linked(), nullptr);
	const float Boundary = Linked.Phase(1.0f, 0.75f).Elapsed(600, 0);

	Publish(601, Main, -1);
	const auto Released = Frame.Select(Dummy, false);
	ASSERT_TRUE(Released.Releasing());
	ASSERT_NE(Released.m_pCharacter, nullptr);
	EXPECT_EQ(Released.Linked(), nullptr);
	EXPECT_EQ(Released.m_pCharacter->m_Core.m_X, 601);
	EXPECT_FLOAT_EQ(Released.Phase(0.0f, 0.75f).Elapsed(601, 0), Boundary);
	EXPECT_TRUE(Released.Phase(0.5f, 0.75f).m_Ahead);
	EXPECT_FALSE(Frame.Select(Main, false).Releasing());

	Publish(601, Dummy, -1);
	const auto Current = Frame.Select(Dummy, false);
	EXPECT_NE(Current.Linked(), nullptr);
	EXPECT_FALSE(Current.Releasing());
	EXPECT_EQ(Frame.Select(Main, false).m_pCharacter, nullptr);
	EXPECT_EQ(Frame.Select(-1, false).m_pCharacter, nullptr);
	EXPECT_EQ(Frame.Select(MAX_CLIENTS, true).m_pCharacter, nullptr);
}

TEST(QpiFlight, LocalPairKeepsTheSameTimeBetweenPullsAndAcrossSameTickReaim)
{
	CQpiFrame Frame;
	constexpr int Main = 3;
	constexpr int Partner = MAX_CLIENTS - 1;
	const auto Publish = [&](int Tick, bool Pull) {
		Frame.Begin(Tick, Main, Partner);
		Frame.Track(Main, -1, -1, Pull ? Partner : -1, -1, -1);
		Frame.Track(Partner, -1, -1, -1, -1, -1);
		Frame.Track(7, -1, -1, -1, -1, -1);
		Frame.Publish(Tick, Main, false, [&](int Id, auto &Out) { Out.m_Core.m_X = 10 * Tick + Id; });
	};
	float Previous = 0;
	for(int Tick = 100; Tick <= 150; ++Tick)
	{
		// 多次松开、重瞄，间隔既有不足八拍的也有超过八拍的。
		const bool Pull = Tick % 5 == 0 && (Tick < 110 || Tick > 130);
		Publish(Tick, !Pull);
		Publish(Tick, Pull);
		const auto A = Frame.Select(Main, false);
		const auto B = Frame.Select(Partner, false);
		ASSERT_NE(B.m_pCharacter, nullptr);
		EXPECT_EQ(B.m_pCharacter->m_Core.m_X, 10 * Tick + Partner);
		EXPECT_EQ(B.Linked() != nullptr, Pull);
		EXPECT_FALSE(B.Releasing());
		EXPECT_EQ(Frame.Select(7, false).m_pCharacter, nullptr);
		for(int Step = 0; Step <= 40; ++Step)
		{
			const float Intra = Step / 40.0f;
			const float Current = B.Phase(Intra, 0.75f).Elapsed(Tick, 0);
			EXPECT_FLOAT_EQ(Current, A.Phase(Intra, 0.75f).Elapsed(Tick, 0));
			if(Step == 0 && Tick > 100)
				EXPECT_FLOAT_EQ(Current, Previous);
			if(Step)
				EXPECT_GT(Current, Previous);
			Previous = Current;
		}
	}
}

TEST(QpiFlight, LatePullReplacesOnlyTheUnseenPartOfBothPaths)
{
	CQpiFrame Frame;
	constexpr int Main = 1;
	constexpr int Partner = 0;
	const auto Publish = [&](int Tick, bool Pull) {
		Frame.Begin(Tick, Main, Partner);
		Frame.Track(Main, -1, -1, Pull ? Partner : -1, -1, -1);
		Frame.Track(Partner, -1, -1, -1, -1, -1);
		Frame.Publish(Tick, Main, false, [&](int Id, auto &Out) {
			Out.m_Core.m_X = Id == Main ? 84 : 112;
			Out.m_Core.m_Y = Id == Main ? (Pull ? 88 : 96) : (Pull ? 102 : 106);
		},
			nullptr, -1, {}, {true, true});
	};
	const auto Draw = [&](int Id, float Progress) {
		CNetObj_CharacterCore From{};
		From.m_X = Id == Main ? 80 : 108;
		From.m_Y = Id == Main ? 100 : 112;
		const auto &To = Frame.Select(Id, false).m_pCharacter->m_Core;
		const auto Raw = mix(vec2(From.m_X, From.m_Y), vec2(To.m_X, To.m_Y), Progress);
		return Frame.FlightSample(Id, {Progress, true}, Raw, From, To).m_Position;
	};
	Publish(120, false);
	const auto Before = Draw(Main, 0.75f);
	const auto BeforePartner = Draw(Partner, 0.75f);
	ASSERT_EQ(Before, vec2(83, 97));
	ASSERT_EQ(BeforePartner, vec2(111, 107.5f));
	Frame.OnSnapshot();
	Publish(120, true);
	EXPECT_EQ(Draw(Main, 0.75f), Before);
	EXPECT_EQ(Draw(Partner, 0.75f), BeforePartner);
	EXPECT_EQ(Draw(Main, 0.875f), vec2(83.5f, 92.5f));
	EXPECT_EQ(Draw(Partner, 0.875f), vec2(111.5f, 104.75f));
	// 同拍又松开，接续自真正画过的位置。没有新输入的重复绘制不多走一步。
	Publish(120, false);
	EXPECT_EQ(Draw(Main, 0.875f), vec2(83.5f, 92.5f));
	EXPECT_EQ(Draw(Main, 0.875f), vec2(83.5f, 92.5f));
	EXPECT_EQ(Draw(Partner, 0.875f), vec2(111.5f, 104.75f));
	EXPECT_EQ(Draw(Main, 1.0f), vec2(84, 96));
	EXPECT_EQ(Draw(Partner, 1.0f), vec2(112, 106));
}

TEST(QpiFlight, PartialPreviewFinishesOnTheMatchingRegularSegmentWithoutCarryingAnOffset)
{
	CQpiFlightMotion Motion;
	CNetObj_CharacterCore Start{};
	CNetObj_CharacterCore End{};
	End.m_Y = -4;
	Motion.Publish(100, 2, 3, true, {true, true});
	ASSERT_EQ(Motion.Sample(2, true, 0.5f, vec2(0, -2), Start, End).m_Position, vec2(0, -2));
	End.m_Y = -12;
	Motion.Publish(100, 2, 3, true, {true, true});
	ASSERT_EQ(Motion.Sample(2, true, 0.75f, vec2(0, -9), Start, End).m_Position, vec2(0, -7));
	// 下一段将碰到墙，上一段必须走完。下一段的起点直接使用常规坐标。
	Motion.Publish(101, 2, 3, false, {true, false});
	EXPECT_EQ(Motion.Sample(2, false, 0.75f, vec2(0, -9), Start, End).m_Position, vec2(0, -7));
	EXPECT_EQ(Motion.Sample(2, false, 0.875f, vec2(0, -10.5f), Start, End).m_Position, vec2(0, -9.5f));
	EXPECT_EQ(Motion.Sample(2, false, 1.0f, vec2(0, -12), Start, End).m_Position, vec2(0, -12));
	EXPECT_EQ(Motion.Sample(2, true, 0.0f, vec2(0, -12), End, Start).m_Position, vec2(0, -12));
}

TEST(QpiFlight, CorrectionsRewindsUnsafeMotionAndUnrelatedPlayersAlwaysTakeTheActualPath)
{
	const auto Draw = [](int Tick, int Partner, int Id, bool Contact, CQpiFlightMotion::SStep Step, float Progress, int ToY) {
		CQpiFlightMotion Motion;
		CNetObj_CharacterCore From{};
		CNetObj_CharacterCore To{};
		To.m_Y = 4;
		Motion.Publish(10, 0, 1, Contact, {true, true});
		Motion.Sample(Id, true, 0.5f, vec2(0, 2), From, To);
		Motion.Publish(Tick, 0, Partner, Contact, Step);
		To.m_Y = ToY;
		const vec2 Raw(0, ToY * Progress);
		EXPECT_EQ(Motion.Sample(Id, true, Progress, Raw, From, To).m_Position, Raw);
	};
	Draw(10, 1, 0, true, {true, false}, 0.5f, 12);
	Draw(10, 1, 0, true, {false, true}, 0.5f, 12);
	Draw(10, 1, 0, true, {true, true}, 0.25f, 12);
	Draw(10, 1, 0, true, {true, true}, 0.5f, 100);
	Draw(10, 2, 0, true, {true, true}, 0.5f, 12);
	Draw(10, 1, 3, true, {true, true}, 0.5f, 12);
	Draw(10, 1, 0, false, {true, true}, 0.5f, 12);
	Draw(12, 1, 0, true, {true, true}, 0.5f, 12);
}

TEST(QpiFlight, VelocityFollowsRetargetsUntilThePhysicalEndpoint)
{
	CQpiFlightMotion Motion;
	CNetObj_CharacterCore From{}, To{};
	From.m_VelY = 512;
	To.m_Y = -4;
	Motion.Publish(32, 0, 3, true, {true, true});
	const auto Draw = [&](float Intra) { return Motion.Sample(0, true, Intra, vec2(0, To.m_Y * Intra), From, To); };
	ASSERT_FALSE(Draw(0.5f).m_Velocity);

	To.m_Y = -12;
	To.m_VelX = 2048;
	To.m_VelY = -512;
	Motion.Publish(32, 0, 3, true, {true, true});
	const auto Kept = Draw(0.5f);
	ASSERT_TRUE(Kept.m_Velocity);
	EXPECT_EQ(*Kept.m_Velocity, vec2(0, 1));
	const auto Half = Draw(0.75f);
	ASSERT_TRUE(Half.m_Velocity);
	EXPECT_EQ(*Half.m_Velocity, vec2(4, -0.5f));

	// 同拍再改一次牵引力，位置可能量化到同一格，速度仍必须接续。
	To.m_VelX = 0;
	Motion.Publish(32, 0, 3, true, {true, true});
	const auto Replaced = Draw(0.75f);
	EXPECT_EQ(Replaced.m_Velocity, Half.m_Velocity);
	EXPECT_EQ(Replaced.m_Position, Half.m_Position);
	const auto Late = Draw(0.875f);
	ASSERT_TRUE(Late.m_Velocity);
	EXPECT_EQ(*Late.m_Velocity, vec2(2, -1.25f));
	EXPECT_FALSE(Draw(1.0f).m_Velocity);
}

TEST(QpiFlight, CorrectingEitherRegularOriginDropsBothTrajectories)
{
	const auto Check = [](CQpiFlightMotion::SStep Corrected) {
		CQpiFlightMotion Motion;
		CNetObj_CharacterCore From{}, To{};
		To.m_Y = 4;
		Motion.Publish(80, 0, 1, true, {true, true});
		for(int Id : {0, 1})
			Motion.Sample(Id, true, 0.5f, vec2(0, 2), From, To);

		Motion.Publish(80, 0, 1, true, Corrected);
		To.m_Y = 12;
		for(int Id : {0, 1})
		{
			const auto Sample = Motion.Sample(Id, true, 0.5f, vec2(0, 6), From, To);
			EXPECT_EQ(Sample.m_Position, vec2(0, 6));
			EXPECT_FALSE(Sample.m_Velocity);
		}
	};
	CQpiFlightMotion::SStep Local{true, true};
	Local.m_Local.m_Velocity.y = 1;
	Check(Local);
	CQpiFlightMotion::SStep Partner{true, true};
	Partner.m_Partner.m_Target = 0;
	Check(Partner);
	Partner = {true, true};
	Partner.m_Partner.m_TuneZone = 2;
	Check(Partner);
}

TEST(QpiFlight, CorrectedCommitOrRewindCannotFinishAPreviousAnchor)
{
	const auto Draw = [](bool Free, float Intra, int EndY) {
		CQpiFlightMotion Motion;
		CNetObj_CharacterCore From{}, To{};
		To.m_Y = -4;
		Motion.Publish(17, 5, 1, true, {true, true});
		Motion.Sample(5, true, 0.5f, vec2(0, -2), From, To);
		To.m_Y = -12;
		Motion.Publish(17, 5, 1, true, {true, true});
		EXPECT_EQ(Motion.Sample(5, true, 0.75f, vec2(0, -9), From, To).m_Position, vec2(0, -7));
		To.m_Y = EndY;
		Motion.Publish(18, 5, 1, false, {Free, Free});
		const vec2 Raw(0, EndY * Intra);
		const auto Result = Motion.Sample(5, false, Intra, Raw, From, To);
		EXPECT_EQ(Result.m_Position, Raw);
		EXPECT_FALSE(Result.m_Velocity);
	};
	Draw(true, 0.8f, -9);
	Draw(true, 0.7f, -12);
	Draw(false, 0.8f, -12);
}

TEST(QpiFlight, PartnerGroupFollowsPresentationWithoutInventingAHitOrKeepingAnOldSlot)
{
	CQpiFrame Frame;
	constexpr int Main = 7;
	constexpr int Partner = 1;
	const auto Publish = [&](int Tick, int PartnerId, int Hooked) {
		Frame.Begin(Tick, Main, PartnerId);
		Frame.Track(Main, -1, -1, -1, -1, -1);
		Frame.Track(Partner, -1, -1, Hooked, -1, -1);
		Frame.Track(3, -1, -1, -1, -1, -1);
		Frame.Publish(Tick, Main, false, [](int, auto &) {});
	};
	Publish(200, Partner, 3);
	ASSERT_NE(Frame.Select(3, false).m_pCharacter, nullptr);
	EXPECT_EQ(Frame.Select(3, false).Linked(), nullptr);
	EXPECT_EQ(Frame.Select(Partner, false).Linked(), nullptr);
	Publish(201, Partner, -1);
	EXPECT_TRUE(Frame.Select(3, false).Releasing());
	EXPECT_FALSE(Frame.Select(Partner, false).Releasing());
	Frame.Forget(Partner);
	Publish(201, -1, -1);
	EXPECT_EQ(Frame.Select(Partner, false).m_pCharacter, nullptr);
	Frame.Reset();
	Publish(202, -1, -1);
	EXPECT_EQ(Frame.Select(3, false).m_pCharacter, nullptr);
}

TEST(QpiFrame, LongLivedHookAndRescueReleaseAtTheirOwnLastTicksAcrossAReplay)
{
	CQpiFrame Frame;
	const auto Publish = [&](int Tick, bool Hook, bool Rescue) {
		Frame.Begin(Tick, 0);
		const int Target = Hook ? 63 : -1;
		const int Rescuer = Rescue ? 64 : -1;
		Frame.Track(0, Target, Target, Target, Rescuer, Rescuer);
		for(int Id : {63, 64})
			Frame.Track(Id, -1, -1, -1, -1, -1);
		Frame.Publish(Tick, 0, false, [](int, auto &) {});
	};
	Publish(100, true, true);
	Publish(101, true, true);
	Publish(104, true, true);
	Publish(104, false, true);
	ASSERT_TRUE(Frame.Select(63, false).Releasing());
	EXPECT_FALSE(Frame.Select(64, false).Releasing());
	EXPECT_FLOAT_EQ(Frame.Select(63, false).Phase(0.0f, 1.0f).m_Intra, 0.75f);
	Publish(104, true, true);
	Publish(104, false, true);
	Publish(105, false, false);
	ASSERT_TRUE(Frame.Select(63, false).Releasing());
	ASSERT_TRUE(Frame.Select(64, false).Releasing());
	EXPECT_FLOAT_EQ(Frame.Select(63, false).Phase(0.0f, 1.0f).m_Intra, 0.625f);
	EXPECT_TRUE(Frame.Select(64, false).Phase(0.0f, 1.0f).m_Ahead);
	Publish(109, false, false);
	ASSERT_TRUE(Frame.Select(63, false).Releasing());
	ASSERT_TRUE(Frame.Select(64, false).Releasing());
	EXPECT_FLOAT_EQ(Frame.Select(63, false).Phase(0.0f, 1.0f).m_Intra, 0.125f);
	EXPECT_FLOAT_EQ(Frame.Select(64, false).Phase(0.0f, 1.0f).m_Intra, 0.5f);
	Publish(110, false, false);
	EXPECT_EQ(Frame.Select(63, true).m_pCharacter, nullptr);
	EXPECT_TRUE(Frame.Select(64, false).Releasing());
	Publish(113, false, false);
	EXPECT_EQ(Frame.Select(64, true).m_pCharacter, nullptr);
}

TEST(QpiFrame, APartnerRemovedDuringReaimCannotReappearOnThePriorGroupClock)
{
	CQpiFrame Frame;
	const auto Publish = [&](int Tick, int LocalId, int Target, bool Present, bool All) {
		Frame.Begin(Tick, LocalId);
		Frame.Track(0, -1, -1, Target, -1, -1);
		if(Present)
			Frame.Track(64, -1, -1, -1, -1, -1);
		Frame.Publish(Tick, LocalId, All, [](int, auto &) {});
	};
	Publish(200, 0, 64, true, false);
	Publish(201, 0, 64, true, false);
	Frame.Forget(64);
	Publish(201, 0, -1, true, false);
	EXPECT_EQ(Frame.Select(64, true).m_pCharacter, nullptr);
	Publish(202, 0, 64, true, false);
	Publish(203, 0, -1, false, false);
	Publish(203, 0, -1, true, false);
	EXPECT_FALSE(Frame.Select(64, false).Releasing());
	EXPECT_EQ(Frame.Select(64, true).m_pCharacter, nullptr);

	Publish(204, 0, 64, true, false);
	Publish(205, 0, -1, true, true);
	EXPECT_NE(Frame.Select(64, true).m_pCharacter, nullptr);
	EXPECT_EQ(Frame.Select(64, false).Linked(), nullptr);
	EXPECT_FALSE(Frame.Select(64, false).Releasing());
	Publish(205, 0, -1, true, false);
	EXPECT_EQ(Frame.Select(64, true).m_pCharacter, nullptr);
	Publish(206, 0, 64, true, false);
	Publish(207, 64, -1, true, false);
	EXPECT_FALSE(Frame.Select(0, false).Releasing());
	EXPECT_EQ(Frame.Select(0, true).m_pCharacter, nullptr);
	EXPECT_NE(Frame.Select(64, false).Linked(), nullptr);
}

TEST(QpiInputPublication, HeldHookRetargetIsSentOnlyForThePublishedInputTickAndOwner)
{
	CQpiFrame Frame;
	CNetObj_PlayerInput Sent{};
	Sent.m_Hook = 1;
	Sent.m_TargetX = 100;
	auto Turn = Sent;
	Turn.m_TargetX = -100;
	const auto Publish = [&](bool Hook) {
		auto &Contacts = Frame.Begin(170, 3);
		if(Hook)
			Contacts.ObserveHookAim(3);
		else
			Contacts.ObserveWeaponAim(3);
		Frame.Track(3, -1, -1, -1, -1, -1);
		Frame.Publish(170, 3, false, [](int, auto &) {});
	};
	Publish(false);
	EXPECT_FALSE(Frame.NeedsHookAim(171, 3, Sent, Turn));
	Publish(true);
	EXPECT_TRUE(Frame.NeedsHookAim(171, 3, Sent, Turn));
	EXPECT_FALSE(Frame.NeedsHookAim(171, 3, Turn, Turn));
	EXPECT_FALSE(Frame.NeedsHookAim(170, 3, Sent, Turn));
	EXPECT_FALSE(Frame.NeedsHookAim(172, 3, Sent, Turn));
	EXPECT_FALSE(Frame.NeedsHookAim(171, 4, Sent, Turn));

	// 到达快照先使展示失效。随后同一轮的发送仍能读取上一拍的依赖。
	Frame.OnSnapshot();
	EXPECT_FALSE(Frame.Ready(170, 3));
	EXPECT_TRUE(Frame.NeedsHookAim(171, 3, Sent, Turn));
	Frame.Forget(3);
	EXPECT_FALSE(Frame.NeedsHookAim(171, 3, Sent, Turn));
	Publish(true);
	Frame.Begin(170, 3);
	EXPECT_FALSE(Frame.NeedsHookAim(171, 3, Sent, Turn));
	Publish(true);
	Publish(false);
	EXPECT_FALSE(Frame.NeedsHookAim(171, 3, Sent, Turn));
	Publish(true);
	Frame.Reset();
	EXPECT_FALSE(Frame.NeedsHookAim(171, 3, Sent, Turn));
}

TEST(QpiInputPublication, HeldHookDoesNotAddWeaponOrSpectatorInputs)
{
	CQpiFrame Frame;
	Frame.Begin(12, 1).ObserveHookAim(1);
	Frame.Track(1, -1, -1, -1, -1, -1);
	Frame.Publish(12, 1, false, [](int, auto &) {});
	CNetObj_PlayerInput Sent{};
	Sent.m_Hook = 1;
	Sent.m_TargetY = 160;
	auto Turn = Sent;
	Turn.m_TargetY = -160;
	EXPECT_TRUE(Frame.NeedsHookAim(13, 1, Sent, Turn));
	Turn.m_Hook = 0;
	EXPECT_FALSE(Frame.NeedsHookAim(13, 1, Sent, Turn));
	Turn.m_Hook = 1;
	Turn.m_PlayerFlags = PLAYERFLAG_SPEC_CAM;
	EXPECT_FALSE(Frame.NeedsHookAim(13, 1, Sent, Turn));
	Turn.m_PlayerFlags = PLAYERFLAG_PLAYING;
	Sent.m_Fire = Turn.m_Fire = 1;
	EXPECT_FALSE(Frame.NeedsHookAim(13, 1, Sent, Turn));
	Turn.m_Fire = 2;
	EXPECT_FALSE(Frame.NeedsHookAim(13, 1, Sent, Turn));
	Sent.m_Fire = 2;
	EXPECT_TRUE(Frame.NeedsHookAim(13, 1, Sent, Turn));
}

TEST(QpiFlight, APreviewedPartnerSwingUsesItsOwnUnroundedAimAcrossTheCenterLine)
{
	CQpiFrame Frame;
	CNetObj_PlayerInput Input{};
	Input.m_Fire = 1;
	Input.m_WantedWeapon = WEAPON_HAMMER + 1;
	Input.m_TargetY = -320;
	CNetObj_Character Draw{};
	Draw.m_AttackTick = 80;
	Draw.m_Weapon = WEAPON_HAMMER;
	const auto Publish = [&](int X, bool Predict, int Attack = 80) {
		Input.m_TargetX = X;
		Frame.Begin(80, 4, 7, Predict ? &Input : nullptr);
		Frame.Track(4, -1, -1, 7, -1, -1);
		Frame.Track(7, -1, -1, -1, -1, -1);
		Frame.Publish(80, 4, false, [&](int, auto &Character) {
			Character.m_AttackTick = Attack;
			Character.m_Weapon = WEAPON_HAMMER;
		});
	};
	Publish(-1, true);
	Input.m_TargetX = 123;
	EXPECT_EQ(Frame.HammerAim(7, Draw), vec2(-1, -320));
	EXPECT_FALSE(Frame.HammerAim(4, Draw));
	EXPECT_FALSE(Frame.HammerAim(6, Draw));
	Publish(1, true);
	EXPECT_EQ(Frame.HammerAim(7, Draw), vec2(1, -320));
	--Draw.m_AttackTick;
	EXPECT_FALSE(Frame.HammerAim(7, Draw));
	++Draw.m_AttackTick;
	Publish(-1, true, 78);
	EXPECT_FALSE(Frame.HammerAim(7, Draw));
	Publish(-1, false);
	EXPECT_FALSE(Frame.HammerAim(7, Draw));
	Publish(1, true);
	Frame.Forget(7);
	EXPECT_FALSE(Frame.HammerAim(7, Draw));
	Publish(-1, true);
	Frame.OnSnapshot();
	EXPECT_FALSE(Frame.HammerAim(7, Draw));
	Input.m_TargetY = 0;
	Publish(0, true);
	EXPECT_EQ(Frame.HammerAim(7, Draw), vec2(0, -1));
	EXPECT_EQ(Frame.HammerAim(7, Draw), CQpiFrame::HammerTarget(Input));
	EXPECT_EQ(Input.m_TargetY, 0);
	Publish(1, true);
	EXPECT_EQ(Frame.HammerAim(7, Draw), vec2(1, 0));
	Draw.m_Weapon = WEAPON_GUN;
	EXPECT_FALSE(Frame.HammerAim(7, Draw));
}
