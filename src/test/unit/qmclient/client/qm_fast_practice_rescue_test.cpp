#include <game/client/components/qmclient/practice_rescue.h>

#include <gtest/gtest.h>

TEST(QmPracticeRescue, GroundedAndNotFrozenAllowsSavingARescuePoint)
{
	EXPECT_TRUE(QmPracticeCanSetRescuePoint(false, false, true, false));
}

TEST(QmPracticeRescue, FreezeZoneBlocksSavingARescuePoint)
{
	EXPECT_FALSE(QmPracticeCanSetRescuePoint(true, false, true, false));
}

TEST(QmPracticeRescue, DeepFreezeBlocksSavingARescuePoint)
{
	EXPECT_FALSE(QmPracticeCanSetRescuePoint(false, true, true, false));
}

TEST(QmPracticeRescue, AirborneTeeCannotSaveARescuePoint)
{
	EXPECT_FALSE(QmPracticeCanSetRescuePoint(false, false, false, false));
}

TEST(QmPracticeRescue, FreezePickupRangeBlocksSavingARescuePoint)
{
	EXPECT_FALSE(QmPracticeCanSetRescuePoint(false, false, true, true));
}

TEST(QmPracticeRescue, FrozenOutsideFreezeTileStillBlocksRescueRefresh)
{
	// 水里/冻结后落到普通地面：m_IsInFreeze 可能已经为 false，但只要冻结计时
	// 还在，就不能把救援点覆盖到水里，否则 /r 只会原地解冻。
	EXPECT_TRUE(QmPracticeIsFrozenForRescue(50, false, false, 0));
	EXPECT_FALSE(QmPracticeCanRefreshRescuePoint(true, false, false, true, false));
}

TEST(QmPracticeRescue, NonFrozenSafeGroundKeepsRefreshingTheRescuePoint)
{
	EXPECT_FALSE(QmPracticeIsFrozenForRescue(0, false, false, 0));
	EXPECT_TRUE(QmPracticeCanRefreshRescuePoint(false, false, false, true, false));
}

TEST(QmPracticeRescue, DeepLiveAndFreezeEndStatesAllBlockRescueRefresh)
{
	EXPECT_TRUE(QmPracticeIsFrozenForRescue(0, true, false, 0));
	EXPECT_TRUE(QmPracticeIsFrozenForRescue(0, false, true, 0));
	EXPECT_TRUE(QmPracticeIsFrozenForRescue(0, false, false, -1));
	EXPECT_FALSE(QmPracticeCanRefreshRescuePoint(true, false, true, true, false));
	EXPECT_FALSE(QmPracticeCanRefreshRescuePoint(true, false, false, true, false));
}

TEST(QmPracticeRescue, FirstSafeGroundSeedsTheRescuePoint)
{
	const SQmPracticeRescueRefreshPlan Plan = QmPlanPracticeRescueRefresh(true, false, false);
	EXPECT_TRUE(Plan.m_CaptureGround);
	EXPECT_TRUE(Plan.m_SeedRescue);
	EXPECT_FALSE(Plan.m_PromoteGround);
}

TEST(QmPracticeRescue, StandingOnANewPlatformDoesNotOverwriteTheRescuePoint)
{
	// 已经站在新平台上：只更新待定点，不覆盖 /r 的“上一个平台”。
	const SQmPracticeRescueRefreshPlan Plan = QmPlanPracticeRescueRefresh(true, true, true);
	EXPECT_TRUE(Plan.m_CaptureGround);
	EXPECT_FALSE(Plan.m_SeedRescue);
	EXPECT_FALSE(Plan.m_PromoteGround);
}

TEST(QmPracticeRescue, LeavingGroundPromotesThePreviousPlatform)
{
	const SQmPracticeRescueRefreshPlan JumpOff = QmPlanPracticeRescueRefresh(false, true, true);
	EXPECT_FALSE(JumpOff.m_CaptureGround);
	EXPECT_FALSE(JumpOff.m_SeedRescue);
	EXPECT_TRUE(JumpOff.m_PromoteGround);

	const SQmPracticeRescueRefreshPlan AlreadyAirborne = QmPlanPracticeRescueRefresh(false, false, true);
	EXPECT_FALSE(AlreadyAirborne.m_PromoteGround);
}

TEST(QmPracticeRescue, CollisionBoxCatchesWaterThatOnlyTouchesTheBody)
{
	// 水面只在中心上方：只看中心会漏掉，碰撞盒上沿必须命中水体。
	auto IsWaterAboveCenter = [](vec2 Pos) { return Pos.y <= -5.0f; };
	EXPECT_FALSE(IsWaterAboveCenter(vec2(0.0f, 0.0f)));
	EXPECT_TRUE(QmPracticeBoxTouchesPenaltyVolume(vec2(0.0f, 0.0f), 28.0f, IsWaterAboveCenter));
	EXPECT_FALSE(QmPracticeBoxTouchesPenaltyVolume(vec2(0.0f, 100.0f), 28.0f, IsWaterAboveCenter));
}

TEST(QmPracticeRescue, AutoModeTeleportsToTheSavedPoint)
{
	const SQmPracticeRescueDecision Decision = QmEvaluatePracticeRescue(false, false, true, false);
	EXPECT_FALSE(Decision.m_SavePoint);
	EXPECT_TRUE(Decision.m_Teleport);
}

TEST(QmPracticeRescue, AutoModeDoesNothingWithoutASavedPoint)
{
	const SQmPracticeRescueDecision Decision = QmEvaluatePracticeRescue(false, false, false, false);
	EXPECT_FALSE(Decision.m_SavePoint);
	EXPECT_FALSE(Decision.m_Teleport);
}

TEST(QmPracticeRescue, AutoModeDoesNotTeleportWhileSuperOrInvincible)
{
	const SQmPracticeRescueDecision Decision = QmEvaluatePracticeRescue(false, false, true, true);
	EXPECT_FALSE(Decision.m_SavePoint);
	EXPECT_FALSE(Decision.m_Teleport);
}

TEST(QmPracticeRescue, ManualModeSavesInPlaceInsteadOfTeleporting)
{
	const SQmPracticeRescueDecision Decision = QmEvaluatePracticeRescue(true, true, true, false);
	EXPECT_TRUE(Decision.m_SavePoint);
	EXPECT_FALSE(Decision.m_Teleport);
}

TEST(QmPracticeRescue, ManualModeStillSavesWhileTeleportIsBlocked)
{
	const SQmPracticeRescueDecision Decision = QmEvaluatePracticeRescue(true, true, true, true);
	EXPECT_TRUE(Decision.m_SavePoint);
	EXPECT_FALSE(Decision.m_Teleport);
}

TEST(QmPracticeRescue, ManualModeTeleportsWhenItCannotSetAndAPointExists)
{
	const SQmPracticeRescueDecision Decision = QmEvaluatePracticeRescue(true, false, true, false);
	EXPECT_FALSE(Decision.m_SavePoint);
	EXPECT_TRUE(Decision.m_Teleport);
}

TEST(QmPracticeRescue, ManualModeDoesNothingWhenItCannotSetAndHasNoPoint)
{
	const SQmPracticeRescueDecision Decision = QmEvaluatePracticeRescue(true, false, false, false);
	EXPECT_FALSE(Decision.m_SavePoint);
	EXPECT_FALSE(Decision.m_Teleport);
}

TEST(QmPracticeRescue, ManualModeDoesNotTeleportWhileSuperOrInvincible)
{
	const SQmPracticeRescueDecision Decision = QmEvaluatePracticeRescue(true, false, true, true);
	EXPECT_FALSE(Decision.m_SavePoint);
	EXPECT_FALSE(Decision.m_Teleport);
}

TEST(QmPracticeRescue, CoreSnapshotRestoresTheSavedTeeState)
{
	CCharacterCore Source{};
	Source.m_Pos = vec2(320.0f, 640.0f);
	Source.m_ActiveWeapon = WEAPON_LASER;
	Source.m_aWeapons[WEAPON_LASER].m_Got = true;
	Source.m_aWeapons[WEAPON_LASER].m_Ammocost = 12;
	Source.m_aWeapons[WEAPON_LASER].m_AmmoRegenStart = 7;
	Source.m_Jumps = 3;
	Source.m_Jumped = 1;
	Source.m_JumpedTotal = 2;
	Source.m_Jetpack = true;
	Source.m_EndlessHook = true;
	Source.m_DeepFrozen = true;
	Source.m_LiveFrozen = true;
	Source.m_HammerHitDisabled = true;
	Source.m_HasTelegunGun = true;

	SQmPracticeSavedTee Tee;
	QmCapturePracticeRescueCore(Source, 1000, Tee);

	CCharacterCore Target{};
	QmApplyPracticeRescueCore(Target, 1000, Tee);

	EXPECT_EQ(Target.m_Pos, Source.m_Pos);
	EXPECT_EQ(Target.m_ActiveWeapon, WEAPON_LASER);
	EXPECT_TRUE(Target.m_aWeapons[WEAPON_LASER].m_Got);
	EXPECT_EQ(Target.m_aWeapons[WEAPON_LASER].m_Ammocost, 12);
	EXPECT_EQ(Target.m_aWeapons[WEAPON_LASER].m_AmmoRegenStart, 7);
	EXPECT_EQ(Target.m_aWeapons[WEAPON_LASER].m_Ammo, -1);
	EXPECT_EQ(Target.m_Jumps, 3);
	EXPECT_EQ(Target.m_Jumped, 1);
	EXPECT_EQ(Target.m_JumpedTotal, 2);
	EXPECT_TRUE(Target.m_Jetpack);
	EXPECT_TRUE(Target.m_EndlessHook);
	EXPECT_TRUE(Target.m_DeepFrozen);
	EXPECT_TRUE(Target.m_LiveFrozen);
	EXPECT_TRUE(Target.m_HammerHitDisabled);
	EXPECT_TRUE(Target.m_HasTelegunGun);
}

TEST(QmPracticeRescue, RestoringDropsWeaponsPickedUpAfterTheSnapshot)
{
	CCharacterCore Source{};
	Source.m_ActiveWeapon = WEAPON_HAMMER;
	Source.m_aWeapons[WEAPON_HAMMER].m_Got = true;

	SQmPracticeSavedTee Tee;
	QmCapturePracticeRescueCore(Source, 1000, Tee);

	CCharacterCore Target{};
	Target.m_ActiveWeapon = WEAPON_LASER;
	Target.m_aWeapons[WEAPON_LASER].m_Got = true;
	QmApplyPracticeRescueCore(Target, 1000, Tee);

	EXPECT_TRUE(Target.m_aWeapons[WEAPON_HAMMER].m_Got);
	EXPECT_FALSE(Target.m_aWeapons[WEAPON_LASER].m_Got);
	EXPECT_EQ(Target.m_ActiveWeapon, WEAPON_HAMMER);
}

TEST(QmPracticeRescue, RestoringClearsVelocityHookAndPendingEvents)
{
	CCharacterCore Source{};
	Source.m_Pos = vec2(10.0f, 20.0f);

	SQmPracticeSavedTee Tee;
	QmCapturePracticeRescueCore(Source, 100, Tee);

	CCharacterCore Target{};
	Target.m_Vel = vec2(9.0f, 9.0f);
	Target.m_HookState = HOOK_GRABBED;
	Target.m_NewHook = true;
	Target.m_TriggeredEvents = COREEVENT_HOOK_ATTACH_PLAYER;
	QmApplyPracticeRescueCore(Target, 100, Tee);

	EXPECT_EQ(Target.m_Vel, vec2(0.0f, 0.0f));
	EXPECT_EQ(Target.m_HookState, HOOK_IDLE);
	EXPECT_FALSE(Target.m_NewHook);
	EXPECT_EQ(Target.HookedPlayer(), -1);
	EXPECT_TRUE(Target.m_AttachedPlayers.empty());
	EXPECT_EQ(Target.m_TriggeredEvents, 0);
}

TEST(QmPracticeRescue, NinjaActivationKeepsItsRemainingDuration)
{
	CCharacterCore Source{};
	Source.m_Ninja.m_ActivationTick = 900;
	Source.m_Ninja.m_CurrentMoveTime = 12;

	SQmPracticeSavedTee Tee;
	QmCapturePracticeRescueCore(Source, 1000, Tee);

	CCharacterCore Target{};
	QmApplyPracticeRescueCore(Target, 1050, Tee);

	// 保存时还剩 100 tick，50 tick 之后再使用仍然剩 100 tick。
	EXPECT_EQ(Target.m_Ninja.m_ActivationTick, 950);
	EXPECT_EQ(Target.m_Ninja.m_CurrentMoveTime, 12);
}

TEST(QmPracticeRescue, FreezeStartKeepsItsRemainingDuration)
{
	CCharacterCore Source{};
	Source.m_FreezeStart = 960;

	SQmPracticeSavedTee Tee;
	QmCapturePracticeRescueCore(Source, 1000, Tee);

	CCharacterCore Target{};
	QmApplyPracticeRescueCore(Target, 1020, Tee);

	EXPECT_EQ(Target.m_FreezeStart, 980);
}

TEST(QmPracticeRescue, RestoringClearsTheStaleDeepFreezeRenderState)
{
	// 救援点只能在家园以外的安全状态下保存，所以恢复后必须回到"未冻结"。
	// FreezeEnd 是渲染层判断冻结皮肤的依据（-1 = 深冻），服务端不保存它，
	// 恢复时必须现算，否则 /deep 后 /r 会留下"能动却画成冻结"的状态。
	CCharacterCore Source{};
	Source.m_Pos = vec2(10.0f, 20.0f);

	SQmPracticeSavedTee Tee;
	QmCapturePracticeRescueCore(Source, 100, Tee);

	CCharacterCore Target{};
	Target.m_DeepFrozen = true;
	Target.m_FreezeStart = 90;
	Target.m_FreezeEnd = -1;
	QmApplyPracticeRescueCore(Target, 200, Tee);

	EXPECT_FALSE(Target.m_DeepFrozen);
	EXPECT_EQ(Target.m_FreezeStart, 0);
	EXPECT_EQ(Target.m_FreezeEnd, 0);
}

TEST(QmPracticeRescue, RestoringUsesTheRemainingFreezeDurationForFreezeEnd)
{
	SQmPracticeSavedTee Tee;
	Tee.m_Valid = true;
	Tee.m_FreezeTime = 60;

	CCharacterCore Target{};
	Target.m_FreezeEnd = 0;
	QmApplyPracticeRescueCore(Target, 200, Tee);

	EXPECT_EQ(Target.m_FreezeEnd, 260);
}

TEST(QmDuoPracticeRescue, FiresOnlyAfterMoreThanOneHundredSharedFrozenTicks)
{
	CQmDuoPracticeRescue Rescue;
	EXPECT_FALSE(Rescue.Observe(50, false));
	EXPECT_FALSE(Rescue.Observe(200, true));
	EXPECT_FALSE(Rescue.Observe(300, true));
	EXPECT_TRUE(Rescue.Observe(301, true));
	EXPECT_FALSE(Rescue.Observe(301, true));
	EXPECT_FALSE(Rescue.Observe(600, true));
	EXPECT_FALSE(Rescue.Observe(601, false));
	EXPECT_FALSE(Rescue.Observe(602, true));
	EXPECT_TRUE(Rescue.Observe(704, true));
}

TEST(QmDuoPracticeRescue, InterruptionOrNewPracticeSessionDiscardsElapsedTicks)
{
	CQmDuoPracticeRescue Rescue;
	EXPECT_FALSE(Rescue.Observe(1, true));
	EXPECT_FALSE(Rescue.Observe(100, false));
	EXPECT_FALSE(Rescue.Observe(102, true));
	EXPECT_FALSE(Rescue.Observe(200, true));
	Rescue.Reset();
	EXPECT_FALSE(Rescue.Observe(204, true));
	EXPECT_FALSE(Rescue.Observe(304, true));
	EXPECT_TRUE(Rescue.Observe(305, true));
}

TEST(QmDuoPracticeRescue, TemporaryIneligibilityBreaksTimingButDoesNotRearm)
{
	CQmDuoPracticeRescue Rescue;
	EXPECT_FALSE(Rescue.Observe(10, true));
	Rescue.Suspend();
	EXPECT_FALSE(Rescue.Observe(120, true));
	EXPECT_TRUE(Rescue.Observe(221, true));
	Rescue.Suspend();
	EXPECT_FALSE(Rescue.Observe(400, true));
	EXPECT_FALSE(Rescue.Observe(501, true));
	EXPECT_FALSE(Rescue.Observe(502, false));
	EXPECT_FALSE(Rescue.Observe(503, true));
	EXPECT_TRUE(Rescue.Observe(604, true));
}

TEST(QmDuoPracticeRescue, ClockRollbackCannotCarryElapsedTimeOrRepeatRescue)
{
	CQmDuoPracticeRescue Rescue;
	EXPECT_FALSE(Rescue.Observe(100, true));
	EXPECT_FALSE(Rescue.Observe(160, true));
	EXPECT_FALSE(Rescue.Observe(140, true));
	EXPECT_FALSE(Rescue.Observe(201, true));
	EXPECT_TRUE(Rescue.Observe(241, true));
	EXPECT_FALSE(Rescue.Observe(210, true));
	EXPECT_FALSE(Rescue.Observe(400, true));
}

TEST(QmDuoPracticeRescue, RequiresExactlyTheTwoLocalPlayersInOneTeam)
{
	CTeamsCore Teams;
	CNetObj_PlayerInfo Player{};
	const CNetObj_PlayerInfo *apPlayers[MAX_CLIENTS]{};
	apPlayers[1] = apPlayers[2] = &Player;
	Teams.Team(1, 3);
	Teams.Team(2, TEAM_FLOCK);
	EXPECT_FALSE(QmIsDuoPracticeTeam(Teams, apPlayers, 1, -1));
	EXPECT_FALSE(QmIsDuoPracticeTeam(Teams, apPlayers, 1, 1));
	EXPECT_FALSE(QmIsDuoPracticeTeam(Teams, apPlayers, 1, 2));
	Teams.Team(2, 3);
	EXPECT_TRUE(QmIsDuoPracticeTeam(Teams, apPlayers, 1, 2));
	apPlayers[4] = &Player;
	Teams.Team(4, 3);
	EXPECT_FALSE(QmIsDuoPracticeTeam(Teams, apPlayers, 1, 2));
	Teams.Team(4, 4);
	EXPECT_TRUE(QmIsDuoPracticeTeam(Teams, apPlayers, 1, 2));
	apPlayers[2] = nullptr;
	EXPECT_FALSE(QmIsDuoPracticeTeam(Teams, apPlayers, 1, 2));
}

TEST(QmDuoPracticeRescue, DisabledFeaturePausesTimingAndKeepsTriggerUntilThaw)
{
	CQmDuoPracticeRescue Rescue;
	EXPECT_FALSE(Rescue.Observe(10, true));
	EXPECT_TRUE(Rescue.Observe(111, true));
	// 已触发后关闭开关：暂停计时并保留已触发标记，重新开启仍不重复触发。
	EXPECT_FALSE(Rescue.Observe(120, true, false));
	EXPECT_FALSE(Rescue.Observe(500, true, false));
	EXPECT_FALSE(Rescue.Observe(600, true, true));
	EXPECT_FALSE(Rescue.Observe(800, true, true));
	// 真正观察到解冻才解除防重复限制。
	EXPECT_FALSE(Rescue.Observe(801, false, true));
	EXPECT_FALSE(Rescue.Observe(802, true, true));
	EXPECT_TRUE(Rescue.Observe(903, true, true));
}

TEST(QmDuoPracticeRescue, DisabledFeaturePreservesElapsedFrozenTicks)
{
	CQmDuoPracticeRescue Rescue;
	EXPECT_FALSE(Rescue.Observe(10, true));
	EXPECT_FALSE(Rescue.Observe(60, true));
	// 关闭期间经过的 tick 不计入连续冻结时长。
	EXPECT_FALSE(Rescue.Observe(200, true, false));
	EXPECT_FALSE(Rescue.Observe(400, true, false));
	EXPECT_FALSE(Rescue.Observe(500, true, true));
	EXPECT_FALSE(Rescue.Observe(550, true, true));
	EXPECT_TRUE(Rescue.Observe(551, true, true));
}

TEST(QmDuoPracticeRescue, SharedHelperCountsSpectateTicksAndPausesOnMissingParticipants)
{
	CQmDuoPracticeRescue Rescue;
	for(int Tick = 1; Tick <= 90; ++Tick)
		EXPECT_FALSE(QmObserveDuoPracticeRescue(Rescue, Tick, true, true, true, true));
	// 旁观分支世界继续推进的 tick 与操控期共用同一条连续冻结计时。
	EXPECT_FALSE(QmObserveDuoPracticeRescue(Rescue, 101, true, true, true, true));
	EXPECT_TRUE(QmObserveDuoPracticeRescue(Rescue, 102, true, true, true, true));
	EXPECT_FALSE(QmObserveDuoPracticeRescue(Rescue, 103, true, true, true, true));
	// 角色暂时缺失只暂停，不等同于解冻。
	EXPECT_FALSE(QmObserveDuoPracticeRescue(Rescue, 150, true, false, false, false));
	EXPECT_FALSE(QmObserveDuoPracticeRescue(Rescue, 200, true, true, true, true));
	// 旁观期间解冻会清除已触发标记。
	EXPECT_FALSE(QmObserveDuoPracticeRescue(Rescue, 201, true, true, false, true));
	EXPECT_FALSE(QmObserveDuoPracticeRescue(Rescue, 202, true, true, true, true));
	EXPECT_TRUE(QmObserveDuoPracticeRescue(Rescue, 303, true, true, true, true));
}

TEST(QmDuoPracticeRescue, ServerNeedsPracticeFlagAndActualFreeze)
{
	CNetObj_DDNetCharacter Character{};
	Character.m_FreezeEnd = 120;
	EXPECT_FALSE(QmIsFrozenPracticeTee(Character));
	Character.m_Flags = CHARACTERFLAG_PRACTICE_MODE;
	EXPECT_TRUE(QmIsFrozenPracticeTee(Character));
	Character.m_FreezeEnd = -1;
	EXPECT_TRUE(QmIsFrozenPracticeTee(Character));
	Character.m_FreezeEnd = 0;
	Character.m_Flags |= CHARACTERFLAG_IN_FREEZE;
	EXPECT_FALSE(QmIsFrozenPracticeTee(Character));
	Character.m_Flags |= CHARACTERFLAG_MOVEMENTS_DISABLED;
	EXPECT_TRUE(QmIsFrozenPracticeTee(Character));
}
