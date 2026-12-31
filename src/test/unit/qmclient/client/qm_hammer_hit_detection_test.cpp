#include <game/client/components/menus.h>
#include <game/client/prediction/gameworld.h>
// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <game/client/components/qmclient/hammer_hit_detection.h>
#include <game/teamscore.h>

#include <gtest/gtest.h>

namespace
{
	SQmHammerAttackSample Attack(int ClientId, int AttackTick, vec2 Pos, vec2 Direction, int Team = 1, int Weapon = WEAPON_HAMMER)
	{
		SQmHammerAttackSample Sample;
		Sample.m_ClientId = ClientId;
		Sample.m_AttackTick = AttackTick;
		Sample.m_Weapon = Weapon;
		Sample.m_PrevPos = Pos;
		Sample.m_CurPos = Pos;
		Sample.m_Direction = Direction;
		Sample.m_DDTeam = Team;
		return Sample;
	}

	SQmHammerTargetSample Target(int ClientId, vec2 PrevPos, vec2 CurPos, int Team = 1)
	{
		SQmHammerTargetSample Sample;
		Sample.m_ClientId = ClientId;
		Sample.m_PrevPos = PrevPos;
		Sample.m_CurPos = CurPos;
		Sample.m_DDTeam = Team;
		return Sample;
	}

	SQmHammerHitRecord Hit(int AttackerId, int TargetId, int Tick, int Ordinal, int Connection = 0, bool TargetWoke = false)
	{
		return {AttackerId, TargetId, Tick, Ordinal, vec2((float)Ordinal, 0.0f), Connection, TargetWoke};
	}
}

TEST(QmHammerHitDetection, KeepsAttackerUnknownWhenMultipleHammerCentersArePhysicallyPossible)
{
	const SQmHammerAttackSample aAttacks[] = {
		Attack(1, 100, vec2(0.0f, 0.0f), vec2(1.0f, 0.0f)),
		Attack(2, 100, vec2(30.0f, 0.0f), vec2(-1.0f, 0.0f)),
	};
	const SQmHammerTargetSample aTargets[] = {Target(3, vec2(35.0f, 0.0f), vec2(45.0f, 0.0f))};

	const SQmHammerHitMatch Match = QmMatchHammerHitEvent(vec2(21.0f, 0.0f), 100, aAttacks, 2, aTargets, 1);
	EXPECT_EQ(Match.m_AttackerId, -1);
	EXPECT_EQ(Match.m_TargetId, 3);
}

TEST(QmHammerHitDetection, DuplicateIdsUseTheFirstSampleThatPassesTheMovementTest)
{
	const vec2 Origin(0.f, 0.f), Pos(21.f, 0.f), Far(300.f, 0.f), Aim(1.f, 0.f);
	const int High = MAX_CLIENTS - 1;
	const SQmHammerAttackSample aAttacks[] = {
		Attack(High, 90, Origin, Aim, 1),
		Attack(High, 100, Origin, Aim, 2),
		Attack(High, 100, Origin, Aim, 1),
		Attack(4, 100, Origin, Aim, 1),
	};
	const SQmHammerTargetSample aTargets[] = {
		Target(0, Far, Far, 1),
		Target(0, Pos, Pos, 2),
		Target(0, Pos, Pos, 1),
		Target(High, Pos, Pos, 2),
	};
	const auto Match = QmMatchHammerHitEvent(Pos, 100, aAttacks, 4, aTargets, 4);
	EXPECT_EQ(Match.m_AttackerId, High);
	EXPECT_EQ(Match.m_TargetId, 0);
}

TEST(QmHammerHitDetection, AmbiguousAttackerStillChecksLaterSuperTargets)
{
	const vec2 Origin(0.f, 0.f), Pos(21.f, 0.f), Aim(1.f, 0.f);
	const SQmHammerAttackSample aAttacks[] = {
		Attack(7, 100, Origin, Aim), Attack(1, 100, Origin, Aim)};
	SQmHammerTargetSample aTargets[] = {
		Target(5, Pos, Pos), Target(2, Pos, Pos, 3), Target(4, Pos, Pos)};
	aTargets[2].m_Solo = true;
	const auto Solo = QmMatchHammerHitEvent(Pos, 100, aAttacks, 2, aTargets, 3);
	EXPECT_EQ(Solo.m_AttackerId, -1);
	EXPECT_EQ(Solo.m_TargetId, 5);
	aTargets[2].m_Super = true;
	const auto Super = QmMatchHammerHitEvent(Pos, 100, aAttacks, 2, aTargets, 3);
	EXPECT_EQ(Super.m_AttackerId, -1);
	EXPECT_EQ(Super.m_TargetId, -1);
}

TEST(QmHammerHitDetection, UsesCollisionCompatibilityToResolveTheOnlyPossiblePair)
{
	const SQmHammerAttackSample aAttacks[] = {
		Attack(1, 100, vec2(0.0f, 0.0f), vec2(1.0f, 0.0f), 1),
		Attack(2, 100, vec2(30.0f, 0.0f), vec2(-1.0f, 0.0f), 2),
	};
	const SQmHammerTargetSample TargetSample = Target(3, vec2(35.0f, 0.0f), vec2(45.0f, 0.0f), 1);
	const SQmHammerHitMatch Match = QmMatchHammerHitEvent(vec2(21.0f, 0.0f), 100, aAttacks, 2, &TargetSample, 1);
	EXPECT_EQ(Match.m_AttackerId, 1);
	EXPECT_EQ(Match.m_TargetId, 3);
}

TEST(QmHammerHitDetection, KeepsOnlyCommonIdsWhenPairsAreAmbiguous)
{
	const SQmHammerAttackSample aAttacks[] = {
		Attack(1, 100, vec2(0.0f, 0.0f), vec2(1.0f, 0.0f)),
		Attack(2, 100, vec2(42.0f, 0.0f), vec2(-1.0f, 0.0f)),
	};
	const SQmHammerTargetSample TargetSample = Target(3, vec2(21.0f, 0.0f), vec2(21.0f, 0.0f));

	const SQmHammerHitMatch Match = QmMatchHammerHitEvent(vec2(21.0f, 0.0f), 100, aAttacks, 2, &TargetSample, 1);
	EXPECT_EQ(Match.m_AttackerId, -1);
	EXPECT_EQ(Match.m_TargetId, 3);
}

TEST(QmHammerHitDetection, RejectsStaleNonHammerAndHitDisabledAttacks)
{
	SQmHammerAttackSample Disabled = Attack(3, 100, vec2(0.0f, 0.0f), vec2(1.0f, 0.0f));
	Disabled.m_HammerHitEnabled = false;
	const SQmHammerAttackSample aAttacks[] = {
		// 事件缓冲跨快照后最多晚 3 tick 送达（实机日志证实 Age=2 常见），更旧的拒绝。
		Attack(1, 96, vec2(0.0f, 0.0f), vec2(1.0f, 0.0f)),
		Attack(2, 100, vec2(0.0f, 0.0f), vec2(1.0f, 0.0f), 1, WEAPON_GUN),
		Disabled,
	};
	const SQmHammerTargetSample TargetSample = Target(4, vec2(21.0f, 0.0f), vec2(21.0f, 0.0f));

	const SQmHammerHitMatch Match = QmMatchHammerHitEvent(vec2(21.0f, 0.0f), 100, aAttacks, 3, &TargetSample, 1);
	EXPECT_EQ(Match.m_AttackerId, -1);
}

TEST(QmHammerHitDetection, AcceptsAttackDeliveredAcrossSnapshotBoundaries)
{
	// 快照 tick 落后挥锤 tick 2-3 tick 时攻击者仍可被推断（实机数据：Age=2 常见）。
	const SQmHammerAttackSample aAttacks[] = {
		Attack(1, 97, vec2(0.0f, 0.0f), vec2(1.0f, 0.0f)),
		Attack(2, 98, vec2(0.0f, 0.0f), vec2(1.0f, 0.0f)),
	};
	const SQmHammerTargetSample TargetSample = Target(4, vec2(21.0f, 0.0f), vec2(21.0f, 0.0f));

	const SQmHammerHitMatch Match = QmMatchHammerHitEvent(vec2(21.0f, 0.0f), 100, aAttacks, 2, &TargetSample, 1);
	EXPECT_EQ(Match.m_AttackerId, -1); // 两个候选都合法，归属歧义仍保持保守
	EXPECT_EQ(QmMatchHammerHitEvent(vec2(21.0f, 0.0f), 100, aAttacks, 1, &TargetSample, 1).m_AttackerId, 1);
}

TEST(QmHammerHitDetection, MatchesOneTickOldAttackWithoutTrustingCurrentAim)
{
	SQmHammerAttackSample AttackSample = Attack(1, 99, vec2(0.0f, 0.0f), vec2(-1.0f, 0.0f));
	AttackSample.m_CurPos = vec2(8.0f, 0.0f);
	const SQmHammerTargetSample TargetSample = Target(3, vec2(35.0f, 0.0f), vec2(45.0f, 0.0f));
	const SQmHammerHitMatch Match = QmMatchHammerHitEvent(vec2(21.0f, 0.0f), 100, &AttackSample, 1, &TargetSample, 1);
	EXPECT_EQ(Match.m_AttackerId, 1);
	EXPECT_EQ(Match.m_TargetId, 3);
}

TEST(QmHammerHitDetection, MatchesTargetAcrossNormalSnapshotMovement)
{
	const SQmHammerAttackSample AttackSample = Attack(1, 100, vec2(0.0f, 0.0f), vec2(1.0f, 0.0f));
	const SQmHammerTargetSample aTargets[] = {
		Target(3, vec2(35.0f, 0.0f), vec2(55.0f, 0.0f)),
		Target(4, vec2(21.0f, 80.0f), vec2(21.0f, 90.0f)),
	};

	const SQmHammerHitMatch Match = QmMatchHammerHitEvent(vec2(21.0f, 0.0f), 100, &AttackSample, 1, aTargets, 2);
	EXPECT_EQ(Match.m_TargetId, 3);
}

TEST(QmHammerHitDetection, DoesNotTreatTeleportAsContinuousMovement)
{
	const SQmHammerAttackSample AttackSample = Attack(1, 100, vec2(79.0f, 0.0f), vec2(1.0f, 0.0f));
	const SQmHammerTargetSample TeleportingTarget = Target(3, vec2(0.0f, 0.0f), vec2(200.0f, 0.0f));
	const SQmHammerHitMatch Match = QmMatchHammerHitEvent(vec2(100.0f, 0.0f), 100, &AttackSample, 1, &TeleportingTarget, 1);
	EXPECT_EQ(Match.m_TargetId, -1);
}

TEST(QmHammerHitDetection, EnforcesTeamAndSoloCollisionCompatibility)
{
	const SQmHammerAttackSample AttackSample = Attack(1, 100, vec2(0.0f, 0.0f), vec2(1.0f, 0.0f), 1);
	SQmHammerTargetSample OtherTeam = Target(2, vec2(21.0f, 0.0f), vec2(21.0f, 0.0f), 2);
	SQmHammerTargetSample SameTeam = Target(3, vec2(30.0f, 0.0f), vec2(30.0f, 0.0f), 1);
	const SQmHammerTargetSample aTargets[] = {OtherTeam, SameTeam};

	EXPECT_EQ(QmMatchHammerHitEvent(vec2(21.0f, 0.0f), 100, &AttackSample, 1, aTargets, 2).m_TargetId, 3);
	SameTeam.m_Solo = true;
	EXPECT_EQ(QmMatchHammerHitEvent(vec2(21.0f, 0.0f), 100, &AttackSample, 1, &SameTeam, 1).m_TargetId, -1);
}

TEST(QmHammerHitDetection, SupportsCurrentAndLegacySuperTeams)
{
	EXPECT_TRUE(QmIsHammerSuperTeam(TEAM_SUPER, false));
	EXPECT_FALSE(QmIsHammerSuperTeam(VANILLA_TEAM_SUPER, false));
	EXPECT_TRUE(QmIsHammerSuperTeam(VANILLA_TEAM_SUPER, true));
	EXPECT_FALSE(QmIsHammerSuperTeam(TEAM_SUPER, true));
	EXPECT_TRUE(QmIsHammerSuperTeam(VANILLA_TEAM_SUPER, VANILLA_MAX_CLIENTS + 1));
	EXPECT_TRUE(QmIsHammerSuperTeam(LEGACY_TEAM_SUPER, LEGACY_MAX_CLIENTS + 1));
	EXPECT_TRUE(QmIsHammerSuperTeam(TEAM_SUPER, NUM_DDRACE_TEAMS));
	EXPECT_FALSE(QmIsHammerSuperTeam(TEAM_SUPER, 0));

	SQmHammerAttackSample SuperAttack = Attack(1, 100, vec2(0.0f, 0.0f), vec2(1.0f, 0.0f), TEAM_SUPER);
	SuperAttack.m_Super = true;
	const SQmHammerTargetSample OtherTeam = Target(2, vec2(21.0f, 0.0f), vec2(21.0f, 0.0f), 2);
	EXPECT_EQ(QmMatchHammerHitEvent(vec2(21.0f, 0.0f), 100, &SuperAttack, 1, &OtherTeam, 1).m_TargetId, 2);
}

TEST(QmHammerHitDetection, HammerWakeupRequiresFreezeToOutliveEventTick)
{
	EXPECT_TRUE(QmIsHammerWakeupTransition(-1, 0, 100));
	EXPECT_TRUE(QmIsHammerWakeupTransition(101, 0, 100));
	EXPECT_FALSE(QmIsHammerWakeupTransition(100, 0, 100));
	EXPECT_FALSE(QmIsHammerWakeupTransition(99, 0, 100));
	EXPECT_FALSE(QmIsHammerWakeupTransition(101, 102, 100));
	EXPECT_FALSE(QmIsHammerWakeupTransition(101, 0, -1));
}

TEST(QmHammerHitDetection, KeepsAttackerKnownForOneSwingWithAmbiguousTargets)
{
	const SQmHammerAttackSample AttackSample = Attack(1, 100, vec2(0.0f, 0.0f), vec2(1.0f, 0.0f));
	const SQmHammerTargetSample aTargets[] = {
		Target(2, vec2(20.0f, 0.0f), vec2(20.0f, 0.0f)),
		Target(3, vec2(22.0f, 0.0f), vec2(22.0f, 0.0f)),
	};
	const SQmHammerHitMatch Match = QmMatchHammerHitEvent(vec2(21.0f, 0.0f), 100, &AttackSample, 1, aTargets, 2);
	EXPECT_EQ(Match.m_AttackerId, 1);
	EXPECT_EQ(Match.m_TargetId, -1);
}

TEST(QmHammerHitEffect, KeepsBothSimultaneousMutualHits)
{
	const SQmHammerHitRecord First = Hit(1, 2, 100, 4);
	const SQmHammerHitRecord Second = Hit(2, 1, 100, 5);

	EXPECT_FALSE(QmIsDuplicateHammerHitEffect(First, Second, 0));
}

TEST(QmHammerHitEffect, KeepsBothSimultaneousHitsWhenOwnershipIsAmbiguous)
{
	const SQmHammerHitRecord First = Hit(-1, -1, 100, 4);
	const SQmHammerHitRecord Second = Hit(-1, -1, 100, 5);

	EXPECT_FALSE(QmIsDuplicateHammerHitEffect(First, Second, 0));
}

TEST(QmHammerHitEffect, KeepsDistinctEventsFromTheSameConnection)
{
	const SQmHammerHitRecord First = Hit(1, 2, 100, 4);

	EXPECT_FALSE(QmIsDuplicateHammerHitEffect(First, Hit(1, 2, 100, 5), 0));
	EXPECT_FALSE(QmIsDuplicateHammerHitEffect(First, Hit(1, 2, 102, 5), 20000000));
}

TEST(QmHammerHitEffect, KeepsOppositeHitAfterConnectionSwitch)
{
	const SQmHammerHitRecord First = Hit(1, 2, 100, 4, 0);
	const SQmHammerHitRecord Second = Hit(2, 1, 102, 5, 1);

	EXPECT_FALSE(QmIsDuplicateHammerHitEffect(First, Second, 20000000));
}

TEST(QmHammerHitEffect, KeepsDifferentTargetAfterConnectionSwitch)
{
	const SQmHammerHitRecord First = Hit(1, 2, 100, 4, 0);
	const SQmHammerHitRecord Second = Hit(1, 3, 102, 5, 1);

	EXPECT_FALSE(QmIsDuplicateHammerHitEffect(First, Second, 20000000));
}

TEST(QmHammerHitEffect, RequiresKnownOwnershipOnBothConnections)
{
	const SQmHammerHitRecord First = Hit(1, 2, 100, 4, 0);
	const SQmHammerHitRecord Second = Hit(1, 2, 102, 5, 1);

	EXPECT_FALSE(QmIsDuplicateHammerHitEffect(First, Hit(-1, 2, 102, 5, 1), 20000000));
	EXPECT_FALSE(QmIsDuplicateHammerHitEffect(First, Hit(1, -1, 102, 5, 1), 20000000));
	EXPECT_FALSE(QmIsDuplicateHammerHitEffect(Hit(-1, 2, 100, 4, 0), Second, 20000000));
	EXPECT_FALSE(QmIsDuplicateHammerHitEffect(Hit(1, -1, 100, 4, 0), Second, 20000000));
}

TEST(QmHammerHitEffect, SuppressesKnownHitRedeliveredByOtherConnection)
{
	const SQmHammerHitRecord First = Hit(1, 2, 100, 4, 0);
	const SQmHammerHitRecord Second = Hit(1, 2, 102, 5, 1);

	EXPECT_TRUE(QmIsDuplicateHammerHitEffect(First, Second, 20000000));
	EXPECT_FALSE(QmIsDuplicateHammerHitEffect(SQmHammerHitRecord(), Second, 20000000));
}

TEST(QmHammerHitEffect, RepeatedDeliveryMustStayInsideTimeTickAndPositionWindows)
{
	const SQmHammerHitRecord First = Hit(1, 2, 100, 4, 0);
	SQmHammerHitRecord Second = Hit(1, 2, 103, 5, 1);
	Second.m_Pos = First.m_Pos + vec2(31.0f, 0.0f);

	EXPECT_TRUE(QmIsDuplicateHammerHitEffect(First, Second, 99999999));
	EXPECT_FALSE(QmIsDuplicateHammerHitEffect(First, Second, 100000000));
	EXPECT_FALSE(QmIsDuplicateHammerHitEffect(First, Second, -1));
	Second.m_SnapshotTick = 104;
	EXPECT_FALSE(QmIsDuplicateHammerHitEffect(First, Second, 20000000));
	Second.m_SnapshotTick = 99;
	EXPECT_FALSE(QmIsDuplicateHammerHitEffect(First, Second, 20000000));
	Second.m_SnapshotTick = 102;
	Second.m_Pos = First.m_Pos + vec2(32.0f, 0.0f);
	EXPECT_FALSE(QmIsDuplicateHammerHitEffect(First, Second, 20000000));
}

TEST(QmHammerHitTracker, DeduplicatesRawSnapshotEventIdentity)
{
	CQmHammerHitTracker Tracker;
	Tracker.Reset();
	EXPECT_TRUE(Tracker.Record(Hit(1, 3, 120, 4)));
	EXPECT_FALSE(Tracker.Record(Hit(1, 3, 120, 4)));
	EXPECT_TRUE(Tracker.Record(Hit(1, 4, 120, 5)));
	EXPECT_TRUE(Tracker.FindLatest(1, 3, 120));
	EXPECT_FALSE(Tracker.FindLatest(2, 3, 120));
}

TEST(QmHammerHitTracker, SeparatesObservationConnectionsButAllowsExplicitSharedView)
{
	CQmHammerHitTracker Tracker;
	Tracker.Reset();
	EXPECT_TRUE(Tracker.Record(Hit(1, 3, 200, 1, 0)));
	EXPECT_TRUE(Tracker.Record(Hit(2, 4, 200, 1, 1)));
	EXPECT_TRUE(Tracker.FindLatest(1, 3, 200, nullptr, 0));
	EXPECT_FALSE(Tracker.FindLatest(1, 3, 200, nullptr, 1));
	EXPECT_TRUE(Tracker.FindLatest(1, 3, 200, nullptr, CQmHammerHitTracker::ANY_CONNECTION));
}

TEST(QmHammerHitTracker, ReturnsLatestHitForEveryTargetInOneScan)
{
	CQmHammerHitTracker Tracker;
	Tracker.Reset();
	EXPECT_TRUE(Tracker.Record(Hit(1, 2, 300, 1)));
	EXPECT_TRUE(Tracker.Record(Hit(1, 2, 301, 2)));
	EXPECT_TRUE(Tracker.Record(Hit(1, 3, 301, 3)));
	SQmHammerHitRecord aHits[MAX_CLIENTS];
	const int NumHits = Tracker.FindLatestTargets(1, 300, aHits, MAX_CLIENTS);
	ASSERT_EQ(NumHits, 2);
	EXPECT_EQ(aHits[0].m_TargetId, 2);
	EXPECT_EQ(aHits[0].m_SnapshotTick, 301);
	EXPECT_EQ(aHits[1].m_TargetId, 3);
}

TEST(QmHammerHitTracker, WakeupLookupRequiresExactSnapshotTickAndKeepsAllAttackers)
{
	CQmHammerHitTracker Tracker;
	Tracker.Reset();
	EXPECT_TRUE(Tracker.Record(Hit(1, 3, 400, 1, 0, true)));
	EXPECT_TRUE(Tracker.Record(Hit(2, 3, 400, 2, 0, true)));
	SQmHammerHitRecord aHits[MAX_CLIENTS];
	EXPECT_EQ(Tracker.FindTargetHitsAtTick(3, 399, aHits, MAX_CLIENTS), 0);
	EXPECT_EQ(Tracker.FindTargetHitsAtTick(3, 400, aHits, MAX_CLIENTS), 2);
}

TEST(QmHammerHitTracker, ClassifiesCounterpartAndExternalHits)
{
	SQmHammerHitRecord Record = Hit(11, 10, 500, 1);
	EXPECT_EQ(QmClassifyHammerHitRelation(&Record, 10, 10, 11), EQmHammerHitRelation::COUNTERPART);
	Record.m_AttackerId = 42;
	EXPECT_EQ(QmClassifyHammerHitRelation(&Record, 10, 10, 11), EQmHammerHitRelation::EXTERNAL);
	EXPECT_EQ(QmClassifyHammerHitRelation(&Record, 9, 10, 11), EQmHammerHitRelation::NONE);
}

TEST(QmHammerWakeupDecision, ActiveExternalWakeupTriggersOnlyActiveUiActions)
{
	SQmHammerWakeupDecisionInput Input;
	Input.m_aWasInFreeze[0] = true;
	Input.m_aInFreeze[0] = false;
	Input.m_aExternalHammerWakeup[0] = true;
	Input.m_ActiveConnection = 0;
	Input.m_aSpectating[0] = true;
	Input.m_ChatActive = true;
	Input.m_ShowPopup = true;
	Input.m_AutoUnspec = true;
	Input.m_AutoCloseChat = true;
	const SQmHammerWakeupDecision Decision = QmDecideHammerWakeupActions(Input);
	EXPECT_TRUE(Decision.m_aShowPopup[0]);
	EXPECT_TRUE(Decision.m_aUnspec[0]);
	EXPECT_FALSE(Decision.m_aUnspec[1]);
	EXPECT_TRUE(Decision.m_CloseChat);
	EXPECT_EQ(Decision.m_SwitchToConnection, -1);
}

TEST(QmHammerWakeupDecision, InactiveExternalWakeupSwitchesOnlyAfterBothWereFrozen)
{
	SQmHammerWakeupDecisionInput Input;
	Input.m_aWasInFreeze[0] = true;
	Input.m_aWasInFreeze[1] = true;
	Input.m_aInFreeze[0] = false;
	Input.m_aInFreeze[1] = true;
	Input.m_aExternalHammerWakeup[0] = true;
	Input.m_ActiveConnection = 1;
	Input.m_ChatActive = true;
	Input.m_ShowPopup = true;
	Input.m_AutoSwitch = true;
	Input.m_AutoCloseChat = true;
	const SQmHammerWakeupDecision Decision = QmDecideHammerWakeupActions(Input);
	EXPECT_TRUE(Decision.m_aShowPopup[0]);
	EXPECT_FALSE(Decision.m_CloseChat);
	EXPECT_EQ(Decision.m_SwitchToConnection, 0);

	Input.m_aWasInFreeze[1] = false;
	EXPECT_EQ(QmDecideHammerWakeupActions(Input).m_SwitchToConnection, -1);
}

TEST(QmHammerWakeupDecision, NaturalCounterpartAndSimultaneousUnfreezeDoNotTrigger)
{
	SQmHammerWakeupDecisionInput Input;
	Input.m_aWasInFreeze[0] = true;
	Input.m_aWasInFreeze[1] = true;
	Input.m_aInFreeze[0] = false;
	Input.m_aInFreeze[1] = false;
	Input.m_ActiveConnection = 0;
	Input.m_aSpectating[0] = true;
	Input.m_ChatActive = true;
	Input.m_ShowPopup = true;
	Input.m_AutoUnspec = true;
	Input.m_AutoSwitch = true;
	Input.m_AutoCloseChat = true;
	const SQmHammerWakeupDecision Decision = QmDecideHammerWakeupActions(Input);
	EXPECT_FALSE(Decision.m_aShowPopup[0]);
	EXPECT_FALSE(Decision.m_aUnspec[0]);
	EXPECT_FALSE(Decision.m_CloseChat);
	EXPECT_EQ(Decision.m_SwitchToConnection, -1);
}

TEST(QmHammerWakeupDecision, ExternalFlagWithoutFreezeTransitionDoesNotTrigger)
{
	SQmHammerWakeupDecisionInput Input;
	Input.m_aExternalHammerWakeup[0] = true;
	Input.m_ActiveConnection = 0;
	Input.m_aSpectating[0] = true;
	Input.m_ChatActive = true;
	Input.m_ShowPopup = true;
	Input.m_AutoUnspec = true;
	Input.m_AutoCloseChat = true;
	const SQmHammerWakeupDecision Decision = QmDecideHammerWakeupActions(Input);
	EXPECT_FALSE(Decision.m_aShowPopup[0]);
	EXPECT_FALSE(Decision.m_aUnspec[0]);
	EXPECT_FALSE(Decision.m_CloseChat);
}

TEST(QmHammerWakeupDecision, EitherExternalWakeupUnspecsBothRegardlessOfActiveConnection)
{
	for(int Active = 0; Active < 2; ++Active)
	{
		for(int Woken = 0; Woken < 2; ++Woken)
		{
			SCOPED_TRACE(::testing::Message() << "active=" << Active << " woken=" << Woken);
			SQmHammerWakeupDecisionInput Input;
			Input.m_ActiveConnection = Active;
			Input.m_aWasInFreeze[Woken] = true;
			Input.m_aExternalHammerWakeup[Woken] = true;
			Input.m_aSpectating[0] = true;
			Input.m_aSpectating[1] = true;
			Input.m_AutoUnspecBoth = true;
			Input.m_ChatActive = true;
			Input.m_AutoCloseChat = true;
			const SQmHammerWakeupDecision Decision = QmDecideHammerWakeupActions(Input);
			EXPECT_TRUE(Decision.m_aUnspec[0]);
			EXPECT_TRUE(Decision.m_aUnspec[1]);
			EXPECT_EQ(Decision.m_CloseChat, Active == Woken);
			EXPECT_EQ(Decision.m_SwitchToConnection, -1);
		}
	}
}

TEST(QmHammerWakeupDecision, BothUnspecLeavesPlayingConnectionsUntouched)
{
	for(int Spectating = 0; Spectating < 2; ++Spectating)
	{
		SCOPED_TRACE(Spectating);
		SQmHammerWakeupDecisionInput Input;
		Input.m_aWasInFreeze[0] = true;
		Input.m_aExternalHammerWakeup[0] = true;
		Input.m_aSpectating[Spectating] = true;
		Input.m_AutoUnspecBoth = true;
		const SQmHammerWakeupDecision Decision = QmDecideHammerWakeupActions(Input);
		EXPECT_TRUE(Decision.m_aUnspec[Spectating]);
		EXPECT_FALSE(Decision.m_aUnspec[Spectating ^ 1]);
	}
}

TEST(QmHammerWakeupDecision, BothUnspecIsDisabledByDefault)
{
	SQmHammerWakeupDecisionInput Input;
	Input.m_aWasInFreeze[0] = true;
	Input.m_aExternalHammerWakeup[0] = true;
	Input.m_aSpectating[0] = true;
	Input.m_aSpectating[1] = true;
	const SQmHammerWakeupDecision Decision = QmDecideHammerWakeupActions(Input);
	EXPECT_FALSE(Decision.m_aUnspec[0]);
	EXPECT_FALSE(Decision.m_aUnspec[1]);
}

TEST(QmHammerWakeupDecision, OriginalUnspecStillOnlyHandlesActiveExternalWakeup)
{
	for(int Active = 0; Active < 2; ++Active)
	{
		for(int Woken = 0; Woken < 2; ++Woken)
		{
			SCOPED_TRACE(::testing::Message() << "active=" << Active << " woken=" << Woken);
			SQmHammerWakeupDecisionInput Input;
			Input.m_ActiveConnection = Active;
			Input.m_aWasInFreeze[Woken] = true;
			Input.m_aExternalHammerWakeup[Woken] = true;
			Input.m_aSpectating[0] = true;
			Input.m_aSpectating[1] = true;
			Input.m_AutoUnspec = true;
			const SQmHammerWakeupDecision Decision = QmDecideHammerWakeupActions(Input);
			EXPECT_EQ(Decision.m_aUnspec[Active], Active == Woken);
			EXPECT_FALSE(Decision.m_aUnspec[Active ^ 1]);
		}
	}
}

TEST(QmHammerWakeupDecision, SimultaneousExternalWakeupsMergeBothUnspecOptions)
{
	SQmHammerWakeupDecisionInput Input;
	Input.m_aWasInFreeze[0] = true;
	Input.m_aWasInFreeze[1] = true;
	Input.m_aExternalHammerWakeup[0] = true;
	Input.m_aExternalHammerWakeup[1] = true;
	Input.m_aSpectating[0] = true;
	Input.m_aSpectating[1] = true;
	Input.m_AutoUnspec = true;
	Input.m_AutoUnspecBoth = true;
	const SQmHammerWakeupDecision Decision = QmDecideHammerWakeupActions(Input);
	EXPECT_TRUE(Decision.m_aUnspec[0]);
	EXPECT_TRUE(Decision.m_aUnspec[1]);
}

TEST(QmHammerWakeupDecision, BothUnspecIgnoresUnfreezeWithoutExternalHammer)
{
	SQmHammerWakeupDecisionInput Input;
	Input.m_aWasInFreeze[0] = true;
	Input.m_aWasInFreeze[1] = true;
	Input.m_aSpectating[0] = true;
	Input.m_aSpectating[1] = true;
	Input.m_AutoUnspecBoth = true;
	const SQmHammerWakeupDecision Decision = QmDecideHammerWakeupActions(Input);
	EXPECT_FALSE(Decision.m_aUnspec[0]);
	EXPECT_FALSE(Decision.m_aUnspec[1]);
}

TEST(QmHammerWakeupDecision, BothUnspecRequiresActualFreezeTransition)
{
	for(int Woken = 0; Woken < 2; ++Woken)
	{
		for(int WasFrozen = 0; WasFrozen < 2; ++WasFrozen)
		{
			SCOPED_TRACE(::testing::Message() << "woken=" << Woken << " wasFrozen=" << WasFrozen);
			SQmHammerWakeupDecisionInput Input;
			Input.m_aWasInFreeze[Woken] = WasFrozen != 0;
			Input.m_aInFreeze[Woken] = WasFrozen != 0;
			Input.m_aExternalHammerWakeup[Woken] = true;
			Input.m_aSpectating[0] = true;
			Input.m_aSpectating[1] = true;
			Input.m_AutoUnspecBoth = true;
			const SQmHammerWakeupDecision Decision = QmDecideHammerWakeupActions(Input);
			EXPECT_FALSE(Decision.m_aUnspec[0]);
			EXPECT_FALSE(Decision.m_aUnspec[1]);
		}
	}
}

TEST(QmHammerWakeupActionTracker, SwappingControlDoesNotRepeatUnspecForSameSnapshot)
{
	CQmHammerWakeupActionTracker Tracker;
	SQmHammerWakeupDecisionInput Input;
	Input.m_aWasInFreeze[0] = true;
	Input.m_aWasInFreeze[1] = true;
	Input.m_aInFreeze[0] = true;
	Input.m_aExternalHammerWakeup[1] = true;
	Input.m_aSpectating[0] = true;
	Input.m_aSpectating[1] = true;
	Input.m_AutoUnspec = true;
	Input.m_AutoUnspecBoth = true;
	Input.m_AutoSwitch = true;
	const SQmHammerWakeupDecision First = Tracker.Decide(Input, 100);
	EXPECT_TRUE(First.m_aUnspec[0]);
	EXPECT_TRUE(First.m_aUnspec[1]);
	ASSERT_EQ(First.m_SwitchToConnection, 1);

	Input.m_ActiveConnection = First.m_SwitchToConnection;
	Input.m_ChatActive = true;
	Input.m_AutoCloseChat = true;
	const SQmHammerWakeupDecision Reloaded = Tracker.Decide(Input, 100);
	EXPECT_FALSE(Reloaded.m_aUnspec[0]);
	EXPECT_FALSE(Reloaded.m_aUnspec[1]);
	EXPECT_TRUE(Reloaded.m_CloseChat);
}

TEST(QmHammerWakeupActionTracker, LaterWakeupCanUnspecAgainButOlderSnapshotCannot)
{
	CQmHammerWakeupActionTracker Tracker;
	SQmHammerWakeupDecisionInput Input;
	Input.m_aWasInFreeze[0] = true;
	Input.m_aExternalHammerWakeup[0] = true;
	Input.m_aSpectating[0] = true;
	Input.m_aSpectating[1] = true;
	Input.m_AutoUnspecBoth = true;
	EXPECT_TRUE(Tracker.Decide(Input, 100).m_aUnspec[0]);
	const SQmHammerWakeupDecision Older = Tracker.Decide(Input, 99);
	EXPECT_FALSE(Older.m_aUnspec[0]);
	EXPECT_FALSE(Older.m_aUnspec[1]);
	const SQmHammerWakeupDecision Later = Tracker.Decide(Input, 110);
	EXPECT_TRUE(Later.m_aUnspec[0]);
	EXPECT_TRUE(Later.m_aUnspec[1]);
}

TEST(QmHammerWakeupActionTracker, EachSpectatingConnectionClaimsItsOwnUnspec)
{
	CQmHammerWakeupActionTracker Tracker;
	SQmHammerWakeupDecisionInput Input;
	Input.m_aWasInFreeze[0] = true;
	Input.m_aExternalHammerWakeup[0] = true;
	Input.m_aSpectating[0] = true;
	Input.m_AutoUnspecBoth = true;
	const SQmHammerWakeupDecision First = Tracker.Decide(Input, 100);
	EXPECT_TRUE(First.m_aUnspec[0]);
	EXPECT_FALSE(First.m_aUnspec[1]);
	Input.m_aSpectating[1] = true;
	const SQmHammerWakeupDecision OtherObservation = Tracker.Decide(Input, 100);
	EXPECT_FALSE(OtherObservation.m_aUnspec[0]);
	EXPECT_TRUE(OtherObservation.m_aUnspec[1]);
}

TEST(QmHammerWakeupActionTracker, ResetAllowsSameSnapshotTickInNewSession)
{
	CQmHammerWakeupActionTracker Tracker;
	SQmHammerWakeupDecisionInput Input;
	Input.m_aWasInFreeze[0] = true;
	Input.m_aExternalHammerWakeup[0] = true;
	Input.m_aSpectating[0] = true;
	Input.m_AutoUnspecBoth = true;
	EXPECT_TRUE(Tracker.Decide(Input, 100).m_aUnspec[0]);
	EXPECT_FALSE(Tracker.Decide(Input, 100).m_aUnspec[0]);
	Tracker.Reset();
	EXPECT_TRUE(Tracker.Decide(Input, 100).m_aUnspec[0]);
}

TEST(QmHammerWakeupActionTracker, InvalidTickDoesNotConsumeWakeup)
{
	CQmHammerWakeupActionTracker Tracker;
	SQmHammerWakeupDecisionInput Input;
	Input.m_aWasInFreeze[0] = true;
	Input.m_aExternalHammerWakeup[0] = true;
	Input.m_aSpectating[0] = true;
	Input.m_AutoUnspecBoth = true;
	EXPECT_FALSE(Tracker.Decide(Input, -1).m_aUnspec[0]);
	EXPECT_TRUE(Tracker.Decide(Input, 0).m_aUnspec[0]);
}

TEST(QmNewUiMenuGameplayPredictionContract, HammerHitPredictionMatchingUsesOwnerDistanceAndOneToOneConsumption)
{
	std::vector<CGameWorld::CPredictedEvent> vPredictedEvents;
	CGameWorld::CPredictedEvent Near(NETEVENTTYPE_HAMMERHIT, vec2(100.0f, 100.0f), 3, 100, 4);
	Near.m_Handled = true;
	vPredictedEvents.push_back(Near);
	EXPECT_FALSE(QmCheckPredictedHammerHitHandled(vPredictedEvents, CGameWorld::CPredictedEvent(NETEVENTTYPE_HAMMERHIT, vec2(124.0f, 100.0f), 4, 102, 4)));
	EXPECT_EQ(vPredictedEvents.size(), 1u);
	EXPECT_TRUE(QmCheckPredictedHammerHitHandled(vPredictedEvents, CGameWorld::CPredictedEvent(NETEVENTTYPE_HAMMERHIT, vec2(132.0f, 100.0f), 3, 102, 4)));
	ASSERT_EQ(vPredictedEvents.size(), 1u);
	EXPECT_TRUE(vPredictedEvents.front().m_ServerConfirmed);
	EXPECT_TRUE(QmCheckPredictedHammerHitHandled(vPredictedEvents, CGameWorld::CPredictedEvent(NETEVENTTYPE_HAMMERHIT, vec2(132.0f, 100.0f), 3, 102, 4)));

	CGameWorld::CPredictedEvent First(NETEVENTTYPE_HAMMERHIT, vec2(100.0f, 100.0f), 3, 100, 4);
	CGameWorld::CPredictedEvent Second(NETEVENTTYPE_HAMMERHIT, vec2(130.0f, 100.0f), 3, 100, 5);
	First.m_Handled = true;
	Second.m_Handled = true;
	vPredictedEvents = {First, Second};
	EXPECT_TRUE(QmCheckPredictedHammerHitHandled(vPredictedEvents, CGameWorld::CPredictedEvent(NETEVENTTYPE_HAMMERHIT, vec2(101.0f, 100.0f), 3, 102, 4)));
	EXPECT_EQ(vPredictedEvents.size(), 2u);
	EXPECT_TRUE(QmCheckPredictedHammerHitHandled(vPredictedEvents, CGameWorld::CPredictedEvent(NETEVENTTYPE_HAMMERHIT, vec2(131.0f, 100.0f), 3, 102, 5)));
	EXPECT_EQ(vPredictedEvents.size(), 2u);

	CGameWorld::CPredictedEvent TargetA(NETEVENTTYPE_HAMMERHIT, vec2(200.0f, 100.0f), 3, 200, 4);
	CGameWorld::CPredictedEvent TargetB(NETEVENTTYPE_HAMMERHIT, vec2(202.0f, 100.0f), 3, 200, 5);
	TargetA.m_Handled = true;
	TargetB.m_Handled = true;
	vPredictedEvents = {TargetA, TargetB};
	EXPECT_TRUE(QmCheckPredictedHammerHitHandled(vPredictedEvents, CGameWorld::CPredictedEvent(NETEVENTTYPE_HAMMERHIT, vec2(201.0f, 100.0f), 3, 202, 5)));
	EXPECT_EQ(vPredictedEvents.size(), 2u);
	EXPECT_EQ(vPredictedEvents.front().m_ExtraInfo, 4);
	vPredictedEvents.clear();

	CGameWorld::CPredictedEvent Far(NETEVENTTYPE_HAMMERHIT, vec2(100.0f, 100.0f), 3, 100, 4);
	Far.m_Handled = true;
	vPredictedEvents.push_back(Far);
	EXPECT_FALSE(QmCheckPredictedHammerHitHandled(vPredictedEvents, CGameWorld::CPredictedEvent(NETEVENTTYPE_HAMMERHIT, vec2(133.0f, 100.0f), 3, 102, 4)));
	EXPECT_EQ(vPredictedEvents.size(), 1u);
	EXPECT_FALSE(QmCheckPredictedHammerHitHandled(vPredictedEvents, CGameWorld::CPredictedEvent(NETEVENTTYPE_HAMMERHIT, vec2(100.0f, 100.0f), 3, 100 + SERVER_TICK_SPEED + 1, 4)));
	EXPECT_TRUE(QmCheckPredictedHammerHitHandled(vPredictedEvents, CGameWorld::CPredictedEvent(NETEVENTTYPE_HAMMERHIT, vec2(132.0f, 100.0f), 3, 102, 4)));
	EXPECT_EQ(vPredictedEvents.size(), 1u);

	CGameWorld::CPredictedEvent Future(NETEVENTTYPE_HAMMERHIT, vec2(600.0f, 100.0f), 3, 110, 4);
	Future.m_Handled = true;
	vPredictedEvents.push_back(Future);
	EXPECT_FALSE(QmCheckPredictedHammerHitHandled(vPredictedEvents, CGameWorld::CPredictedEvent(NETEVENTTYPE_HAMMERHIT, vec2(600.0f, 100.0f), 3, 102, 4)));
	EXPECT_EQ(vPredictedEvents.size(), 2u);
	vPredictedEvents.clear();

	vPredictedEvents.clear();
	CGameWorld::CPredictedEvent UnknownOwner(NETEVENTTYPE_HAMMERHIT, vec2(200.0f, 100.0f), 7, 200, 8);
	UnknownOwner.m_Handled = true;
	vPredictedEvents.push_back(UnknownOwner);
	EXPECT_FALSE(QmCheckPredictedHammerHitHandled(vPredictedEvents, CGameWorld::CPredictedEvent(NETEVENTTYPE_HAMMERHIT, vec2(201.0f, 100.0f), -1, 202, 8)));

	CGameWorld::CPredictedEvent AmbiguousA(NETEVENTTYPE_HAMMERHIT, vec2(300.0f, 100.0f), 7, 300, 9);
	CGameWorld::CPredictedEvent AmbiguousB(NETEVENTTYPE_HAMMERHIT, vec2(302.0f, 100.0f), 8, 300, 9);
	AmbiguousA.m_Handled = true;
	AmbiguousB.m_Handled = true;
	vPredictedEvents = {AmbiguousA, AmbiguousB};
	EXPECT_FALSE(QmCheckPredictedHammerHitHandled(vPredictedEvents, CGameWorld::CPredictedEvent(NETEVENTTYPE_HAMMERHIT, vec2(301.0f, 100.0f), -1, 302, 9)));
	EXPECT_EQ(vPredictedEvents.size(), 2u);

	vPredictedEvents.clear();
	CGameWorld::CPredictedEvent Boundary(NETEVENTTYPE_HAMMERHIT, vec2(400.0f, 100.0f), 3, 400, 4);
	Boundary.m_Handled = true;
	vPredictedEvents.push_back(Boundary);
	EXPECT_TRUE(QmCheckPredictedHammerHitHandled(vPredictedEvents, CGameWorld::CPredictedEvent(NETEVENTTYPE_HAMMERHIT, vec2(432.0f, 100.0f), 3, 402, 4)));
	EXPECT_TRUE(QmCheckPredictedHammerHitHandled(vPredictedEvents, CGameWorld::CPredictedEvent(NETEVENTTYPE_HAMMERHIT, vec2(432.0f, 100.0f), 3, 402, 4)));

	CGameWorld::CPredictedEvent Earlier(NETEVENTTYPE_HAMMERHIT, vec2(500.0f, 100.0f), 3, 500, 4);
	CGameWorld::CPredictedEvent Later(NETEVENTTYPE_HAMMERHIT, vec2(520.0f, 100.0f), 3, 516, 4);
	Earlier.m_Handled = true;
	Later.m_Handled = true;
	vPredictedEvents = {Earlier, Later};
	EXPECT_TRUE(QmCheckPredictedHammerHitHandled(vPredictedEvents, CGameWorld::CPredictedEvent(NETEVENTTYPE_HAMMERHIT, vec2(501.0f, 100.0f), 3, 517, 4)));
	EXPECT_EQ(vPredictedEvents.size(), 2u);
	EXPECT_EQ(vPredictedEvents.back().m_Tick, 517);
	vPredictedEvents.clear();
	CGameWorld::CPredictedEvent Single(NETEVENTTYPE_HAMMERHIT, vec2(550.0f, 100.0f), 3, 600, 4);
	Single.m_Handled = true;
	vPredictedEvents.push_back(Single);
	EXPECT_TRUE(QmCheckPredictedHammerHitHandled(vPredictedEvents, CGameWorld::CPredictedEvent(NETEVENTTYPE_HAMMERHIT, vec2(550.0f, 100.0f), 3, 601, 4)));
	EXPECT_FALSE(QmCheckPredictedHammerHitHandled(vPredictedEvents, CGameWorld::CPredictedEvent(NETEVENTTYPE_HAMMERHIT, vec2(550.0f, 100.0f), 3, 603, 4)));
}
