#include <game/client/components/qmclient/impact_sources.h>
#include <game/teamscore.h>

#include <gtest/gtest.h>

TEST(QmImpactSources, CurrentAndPreviousCharactersRemainAvailableAcrossHammerEvents)
{
	CQmHammerSources Sources;
	CNetObj_Character Before{};
	Before.m_Weapon = WEAPON_HAMMER;
	CNetObj_Character After{};
	After.m_Weapon = WEAPON_GUN;
	After.m_AttackTick = 100;
	CNetObj_Character Target{};
	Target.m_X = 32;
	Sources.Add(3, &After, &Before, 0, 1, NUM_DDRACE_TEAMS);
	Sources.Add(7, nullptr, &Target, 0, 1, NUM_DDRACE_TEAMS);
	Target.m_X = 300;
	const auto First = Sources.Match(vec2(21, 0), 100);
	EXPECT_EQ(First.m_AttackerId, 3);
	EXPECT_EQ(First.m_TargetId, 7);
	EXPECT_EQ(Sources.Match(vec2(300, 0), 100).m_TargetId, -1);
	EXPECT_EQ(Sources.Match(vec2(21, 0), 101).m_TargetId, 7);
	EXPECT_EQ(Sources.Match(vec2(21, 0), 104).m_AttackerId, -1);
}

TEST(QmImpactSources, HammerOwnershipUsesNegotiatedTeamsSoloAndWeaponFlags)
{
	const auto Match = [](int NumTeams, int Flags) {
		CQmHammerSources Sources;
		CNetObj_Character Hammer{};
		Hammer.m_Weapon = WEAPON_HAMMER;
		Hammer.m_AttackTick = 8;
		CNetObj_Character Target{};
		Target.m_Weapon = WEAPON_GUN;
		Target.m_X = 32;
		Sources.Add(1, &Hammer, nullptr, Flags, VANILLA_MAX_CLIENTS, NumTeams);
		Sources.Add(2, &Target, nullptr, CHARACTERFLAG_SOLO, 3, NumTeams);
		return Sources.Match(vec2(20, 0), 8);
	};
	EXPECT_EQ(Match(VANILLA_MAX_CLIENTS + 1, 0).m_AttackerId, 1);
	EXPECT_EQ(Match(NUM_DDRACE_TEAMS, 0).m_AttackerId, -1);
	EXPECT_EQ(Match(NUM_DDRACE_TEAMS, CHARACTERFLAG_SUPER).m_TargetId, 2);
	EXPECT_EQ(Match(VANILLA_MAX_CLIENTS + 1, CHARACTERFLAG_HAMMER_HIT_DISABLED).m_TargetId, -1);
}

TEST(QmImpactSources, ExplosionEvidenceIsGatheredOnceAndAmbiguityStaysLocalToTheImpact)
{
	CQmExplosionSources Sources;
	int Calls = 0;
	const auto Gather = [&](CQmExplosionSources &Batch) {
		++Calls;
		Batch.Add(3, {0, 0}, {400, 0});
		Batch.Add(3, {40, 0}, {50, 0});
		Batch.Add(5, {400, 0}, {400, 0});
		Batch.Add(MAX_CLIENTS, {0, 0}, {400, 0});
	};
	EXPECT_EQ(Sources.OwnerAt({20, 0}, Gather), 3);
	EXPECT_EQ(Sources.OwnerAt({200, 96}, Gather), 3);
	EXPECT_EQ(Sources.OwnerAt({200, 97}, Gather), -1);
	EXPECT_EQ(Sources.OwnerAt({400, 0}, Gather), -1);
	EXPECT_EQ(Calls, 1);
	Sources.Reset();
	EXPECT_EQ(Sources.OwnerAt({20, 0}, [](auto &) {}), -1);
	EXPECT_EQ(Sources.OwnerAt({20, 0}, Gather), -1);
	EXPECT_EQ(Calls, 1);
}

TEST(QmImpactSources, FullOpacitySkipsInferenceAndUnknownOwnersRetainVisibility)
{
	int Queries = 0;
	auto Owner = [&] { ++Queries; return 5; };
	auto OtherTeam = [](int Id) { return Id == 5; };
	EXPECT_FLOAT_EQ(QmImpactAlpha(100, Owner, OtherTeam), 1.f);
	EXPECT_EQ(Queries, 0);
	EXPECT_FLOAT_EQ(QmImpactAlpha(15, Owner, OtherTeam), 0.15f);
	EXPECT_EQ(Queries, 1);
	EXPECT_FLOAT_EQ(QmImpactAlpha(15, [] { return -1; }, OtherTeam), 1.f);
	EXPECT_FLOAT_EQ(QmImpactAlpha(15, [] { return 3; }, OtherTeam), 1.f);
}
