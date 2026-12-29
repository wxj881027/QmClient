#include <game/client/components/qmclient/weapon_animation.h>

#include <gtest/gtest.h>

TEST(QmWeaponReloadAnimation, UsesFlipOnlyForShotgunGrenadeAndLaser)
{
	EXPECT_FALSE(QmWeaponUsesReloadFlip(WEAPON_HAMMER));
	EXPECT_FALSE(QmWeaponUsesReloadFlip(WEAPON_GUN));
	EXPECT_TRUE(QmWeaponUsesReloadFlip(WEAPON_SHOTGUN));
	EXPECT_TRUE(QmWeaponUsesReloadFlip(WEAPON_GRENADE));
	EXPECT_TRUE(QmWeaponUsesReloadFlip(WEAPON_LASER));
	EXPECT_FALSE(QmWeaponUsesReloadFlip(WEAPON_NINJA));
}

TEST(QmWeaponReloadAnimation, RequiresReloadBelowOneAndAHalfTimesDefault)
{
	EXPECT_TRUE(QmWeaponReloadRotation(0.02f, 0.749f, 0.5f, 50, false).m_Active);
	EXPECT_FALSE(QmWeaponReloadRotation(0.02f, 0.75f, 0.5f, 50, false).m_Active);
	EXPECT_FALSE(QmWeaponReloadRotation(0.02f, 0.751f, 0.5f, 50, false).m_Active);
}

TEST(QmWeaponReloadAnimation, FollowsAnticipationFlipCatchAndSettleKeyframes)
{
	constexpr float DegreesToRadians = pi / 180.0f;
	EXPECT_NEAR(QmWeaponFlipAngle(0.0f, false), 0.0f, 0.00001f);
	EXPECT_NEAR(QmWeaponFlipAngle(0.10f, false), -8.0f * DegreesToRadians, 0.00001f);
	EXPECT_NEAR(QmWeaponFlipAngle(0.35f, false), 120.0f * DegreesToRadians, 0.00001f);
	EXPECT_NEAR(QmWeaponFlipAngle(0.60f, false), 240.0f * DegreesToRadians, 0.00001f);
	EXPECT_NEAR(QmWeaponFlipAngle(0.78f, false), 370.0f * DegreesToRadians, 0.00001f);
	EXPECT_NEAR(QmWeaponFlipAngle(0.90f, false), 355.0f * DegreesToRadians, 0.00001f);
	EXPECT_NEAR(QmWeaponFlipAngle(1.0f, false), 360.0f * DegreesToRadians, 0.00001f);

	const float AnticipationMidpoint = QmWeaponFlipAngle(0.05f, false);
	EXPECT_LT(AnticipationMidpoint, 0.0f);
	EXPECT_GT(AnticipationMidpoint, -8.0f * DegreesToRadians);
}

TEST(QmWeaponReloadAnimation, MirrorsTheFlipForLeftFacingWeapons)
{
	EXPECT_FLOAT_EQ(QmWeaponFlipAngle(0.35f, true), -QmWeaponFlipAngle(0.35f, false));
}

TEST(QmWeaponReloadAnimation, EndsAtTheTickQuantizedReloadBoundary)
{
	const SQmWeaponReloadRotation Start = QmWeaponReloadRotation(0.0f, 0.5f, 0.5f, 50, false);
	const SQmWeaponReloadRotation Flip = QmWeaponReloadRotation(0.175f, 0.5f, 0.5f, 50, false);
	const SQmWeaponReloadRotation End = QmWeaponReloadRotation(0.5f, 0.5f, 0.5f, 50, false);

	ASSERT_TRUE(Start.m_Active);
	EXPECT_FLOAT_EQ(Start.m_Angle, 0.0f);
	ASSERT_TRUE(Flip.m_Active);
	EXPECT_NEAR(Flip.m_Angle, 120.0f * pi / 180.0f, 0.00001f);
	EXPECT_FALSE(End.m_Active);
	EXPECT_FLOAT_EQ(End.m_Angle, 0.0f);
}

TEST(QmWeaponReloadAnimation, RequiresAtLeastPointTwoSecondsAndTenTicks)
{
	EXPECT_FALSE(QmWeaponReloadAnimationEligible(0.02f, 0.5f, 50));
	EXPECT_FALSE(QmWeaponReloadAnimationEligible(0.08f, 0.5f, 50));
	EXPECT_FALSE(QmWeaponReloadAnimationEligible(0.199f, 0.5f, 50));
	EXPECT_FALSE(QmWeaponReloadAnimationEligible(0.2f, 0.5f, 40));
	EXPECT_TRUE(QmWeaponReloadAnimationEligible(0.2f, 0.5f, 50));
}

TEST(QmWeaponReloadAnimation, ConfiguredProbabilityUsesOneDecisionPerAttack)
{
	EXPECT_FALSE(QmWeaponReloadAnimationSelected(0, 0.0f));
	EXPECT_TRUE(QmWeaponReloadAnimationSelected(100, 1.0f));
	EXPECT_TRUE(QmWeaponReloadAnimationSelected(25, 0.249f));
	EXPECT_FALSE(QmWeaponReloadAnimationSelected(25, 0.25f));

	SQmWeaponAnimationState State;
	EXPECT_TRUE(State.Observe({WEAPON_LASER, 90, 100, 2.0, false, true, true}));
	State.m_PlayReload = true;
	State.m_FacingLeft = true;
	State.m_AttackTuneZone = 3;
	EXPECT_FALSE(State.Observe({WEAPON_LASER, 100, 99, 2.01, false, true, true}));
	EXPECT_FALSE(State.Observe({WEAPON_LASER, 100, 101, 2.02, false, true, true}));
	EXPECT_FLOAT_EQ(State.ReloadElapsed(-0.02f, 50), 0.0f);
	EXPECT_TRUE(State.m_PlayReload);
	EXPECT_TRUE(State.m_FacingLeft);
	EXPECT_EQ(State.m_AttackTuneZone, 3);
	EXPECT_TRUE(State.Observe({WEAPON_LASER, 101, 110, 2.2, false, true, true}));
}

TEST(QmWeaponReloadAnimation, ChangingWeaponsClearsThePreviousReload)
{
	SQmWeaponAnimationState State;
	ASSERT_TRUE(State.Observe({WEAPON_SHOTGUN, 95, 100, 10.0, false, false, true}));
	State.m_PlayReload = true;
	EXPECT_FALSE(State.Observe({WEAPON_HAMMER, 100, 100, 10.1, false, false, true}));
	EXPECT_FALSE(State.Observe({WEAPON_SHOTGUN, 100, 100, 10.2, false, false, true}));
	EXPECT_FALSE(State.m_PlayReload);
	EXPECT_EQ(State.m_AttackWeapon, -1);
}

TEST(QmWeaponSwitchAnimation, InitialWeaponDoesNotStartAnAnimation)
{
	SQmWeaponAnimationState State;
	EXPECT_FALSE(State.Observe({WEAPON_HAMMER, 0, 0, 0.0, false, false, true}));
	EXPECT_FLOAT_EQ(State.SwitchProgress(0.6f), 1.0f);
}

TEST(QmWeaponSwitchAnimation, FiringCancelsLongSwitchEvenWithoutReload)
{
	for(int Weapon : {WEAPON_GUN, WEAPON_HAMMER, WEAPON_SHOTGUN})
	{
		SQmWeaponAnimationState State;
		ASSERT_FALSE(State.Observe({WEAPON_GRENADE, 70, 70, 0.0, false, false, true}));
		ASSERT_FALSE(State.Observe({Weapon, 70, 70, 0.1, false, false, true}));
		EXPECT_FLOAT_EQ(State.SwitchProgress(0.6f), 0.0f);
		EXPECT_TRUE(State.Observe({Weapon, 70, 95, 0.5, false, false, true}));
		EXPECT_FLOAT_EQ(State.SwitchProgress(0.6f), 1.0f);
		EXPECT_FALSE(State.Observe({Weapon, 95, 95, 0.55, false, false, true}));
		EXPECT_FLOAT_EQ(State.SwitchProgress(0.6f), 1.0f);
	}
}

TEST(QmWeaponSwitchAnimation, PausingFreezesSwitchAndDoesNotObserveTickPausedAsFire)
{
	SQmWeaponAnimationState State;
	ASSERT_FALSE(State.Observe({WEAPON_GUN, 70, 70, 1.0, false, false, true}));
	ASSERT_FALSE(State.Observe({WEAPON_LASER, 70, 70, 1.1, false, false, true}));
	ASSERT_FALSE(State.Observe({WEAPON_LASER, 70, 70, 1.2, false, false, true}));
	EXPECT_FALSE(State.Observe({WEAPON_LASER, 70, 71, 1.3, true, false, true}));
	EXPECT_FALSE(State.Observe({WEAPON_LASER, 71, 121, 2.3, true, false, true}));
	EXPECT_NEAR(State.SwitchProgress(0.5f), 0.2f, 0.0001f);
	EXPECT_FALSE(State.Observe({WEAPON_LASER, 121, 121, 2.4, false, false, true}));
	EXPECT_FALSE(State.Observe({WEAPON_LASER, 121, 121, 2.5, false, false, true}));
	EXPECT_NEAR(State.SwitchProgress(0.5f), 0.4f, 0.0001f);
}

TEST(QmWeaponSwitchAnimation, DisallowedGoresSwitchAndRewindClearTheOldAnimation)
{
	SQmWeaponAnimationState State;
	State.Observe({WEAPON_GUN, 0, 0, 1.0, false, false, true});
	State.Observe({WEAPON_LASER, 0, 0, 1.1, false, false, true});
	ASSERT_LT(State.SwitchProgress(0.6f), 1.0f);
	State.Observe({WEAPON_HAMMER, 0, 0, 1.2, false, false, false});
	EXPECT_FLOAT_EQ(State.SwitchProgress(0.6f), 1.0f);
	State.Observe({WEAPON_LASER, 0, 0, 1.3, false, false, false});
	EXPECT_FLOAT_EQ(State.SwitchProgress(0.6f), 1.0f);
	State.Observe({WEAPON_SHOTGUN, 0, 0, 1.4, false, false, true});
	ASSERT_LT(State.SwitchProgress(0.6f), 1.0f);
	State.Observe({WEAPON_SHOTGUN, 0, 0, 0.0, false, false, true});
	EXPECT_FLOAT_EQ(State.SwitchProgress(0.6f), 1.0f);
}

TEST(QmWeaponViews, BothViewsReuseOneAnimationAndChooseTheirOwnFacing)
{
	CQmWeaponAnimation Animation;
	int Observations = 0;
	auto Advance = [&](SQmWeaponAnimationState &State) {
		++Observations;
		State.Observe({WEAPON_HAMMER, 10, 11, 0.7, false, false, true});
		return SQmWeaponPhase{4.5f, -0.2f};
	};

	const auto Body = Animation.Sample(14, WEAPON_HAMMER, 11, Advance);
	const auto Shadow = Animation.Sample(14, WEAPON_HAMMER, 11, Advance);
	EXPECT_EQ(Observations, 1);
	EXPECT_EQ(Body.Offset(vec2(1, 0)), vec2(4.5f, 0));
	EXPECT_EQ(Shadow.Offset(vec2(-1, 0)), vec2(-4.5f, 0));
	EXPECT_EQ(Body.m_Angle, Shadow.m_Angle);
	Animation.Sample(15, WEAPON_HAMMER, 11, Advance);
	EXPECT_EQ(Observations, 2);
}

TEST(QmWeaponViews, SameFrameCorrectionAndNewOwnerInvalidateTheSample)
{
	CQmWeaponAnimation Animation;
	int Observations = 0;
	auto Sample = [&](int Weapon, int Tick) {
		return Animation.Sample(5, Weapon, Tick, [&](SQmWeaponAnimationState &State) {
			++Observations;
			const bool Fired = State.Observe({Weapon, 10, Tick, 1.5, false, false, true});
			return SQmWeaponPhase{0.0f, Fired ? 1.0f : 0.0f};
		});
	};
	EXPECT_EQ(Sample(WEAPON_GUN, 11).m_Angle, 1.0f);
	EXPECT_EQ(Sample(WEAPON_GUN, 11).m_Angle, 1.0f);
	EXPECT_EQ(Sample(WEAPON_GUN, 12).m_Angle, 1.0f);
	EXPECT_EQ(Sample(WEAPON_NINJA, 12).m_Angle, 0.0f);
	EXPECT_EQ(Observations, 3);
	Animation = {};
	EXPECT_EQ(Sample(WEAPON_NINJA, 12).m_Angle, 1.0f);
	EXPECT_EQ(Observations, 4);
}

TEST(QmWeaponViews, MuzzleChoiceIsSharedByViewsAndIndependentBetweenPlayersAndReplaySlots)
{
	CQmMuzzleFrame Player, Replay;
	int Calls = 0;
	auto Choose = [&](int Count) { return ++Calls % Count; };
	EXPECT_EQ(Player.Sample(1, WEAPON_GUN, 70, 3, false, Choose), 1);
	EXPECT_EQ(Replay.Sample(1, WEAPON_GUN, 70, 3, false, Choose), 2);
	EXPECT_EQ(Player.Sample(1, WEAPON_GUN, 70, 3, false, Choose), 1);
	EXPECT_EQ(Player.Sample(2, WEAPON_GUN, 70, 3, true, Choose), 1);
	EXPECT_EQ(Replay.Sample(2, WEAPON_GUN, 70, 3, true, Choose), 2);
	EXPECT_EQ(Calls, 2);
	EXPECT_EQ(Player.Sample(3, WEAPON_GUN, 70, 3, false, Choose), 0);
	EXPECT_EQ(Calls, 3);
}

TEST(QmWeaponViews, PausedSeekWeaponAndTextureChangesCannotReuseAnInvalidMuzzle)
{
	CQmMuzzleFrame Muzzle;
	int Calls = 0;
	auto Choose = [&](int Count) {
		++Calls;
		return Count - 1;
	};
	EXPECT_EQ(Muzzle.Sample(1, WEAPON_NINJA, 40, 3, true, Choose), 2);
	EXPECT_EQ(Muzzle.Sample(1, WEAPON_NINJA, 40, 1, true, Choose), 0);
	EXPECT_EQ(Muzzle.Sample(1, WEAPON_GUN, 40, 4, true, Choose), 3);
	EXPECT_EQ(Muzzle.Sample(1, WEAPON_GUN, 30, 2, true, Choose), 1);
	EXPECT_EQ(Muzzle.Sample(2, WEAPON_GUN, 30, 0, false, Choose), -1);
	EXPECT_EQ(Calls, 4);
}

TEST(QmWeaponViews, ServerPauseKeepsTheSelectedSpriteWhileTheAttackTickIsShifted)
{
	CQmMuzzleFrame Muzzle;
	int Calls = 0;
	auto Choose = [&](int Count) { return ++Calls % Count; };
	EXPECT_EQ(Muzzle.Sample(3, WEAPON_GUN, 13, 3, false, Choose), 1);
	EXPECT_EQ(Muzzle.Sample(4, WEAPON_GUN, std::nullopt, 3, true, Choose), 1);
	EXPECT_EQ(Muzzle.Sample(5, WEAPON_GUN, std::nullopt, 3, true, Choose), 1);
	EXPECT_EQ(Muzzle.Sample(6, WEAPON_GUN, 15, 3, false, Choose), 2);
	EXPECT_EQ(Calls, 2);
}
