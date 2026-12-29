#include <generated/protocol.h>

#include <game/client/components/qmclient/practice_tick_shift.h>
#include <game/client/prediction/entities/plasma.h>
#include <game/collision.h>
#include <game/layers.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>
#include <test/support/prediction_collision_map.h>
#include <test/support/prediction_world.h>

#include <limits>
#include <vector>

namespace
{
	class PracticeGunRebind : public testing::Test
	{
	protected:
		CPredictionCollisionMap m_Map;
		CLayers m_Layers;
		CCollision m_Collision;
		CTuningParams m_Tuning;
		CPredictionTestWorld m_World;
		CPredictionTestWorld m_Candidate;

		void SetUp() override
		{
			m_Layers.Init(&m_Map, false);
			m_Collision.Init(&m_Layers);
			m_Tuning.m_Gravity = 0.0f;
			m_World.Init(&m_Collision, &m_Tuning, nullptr);
			m_Candidate.Init(&m_Collision, &m_Tuning, nullptr);
			m_World.m_PracticeGuns.Reset({700, 5});
			m_World.m_PracticeGuns.Add(vec2(80, 80), 0, 2);
		}

		static void Add(CGameWorld &World, int Id, int X, bool Solo = true)
		{
			CNetObj_Character Input{};
			Input.m_HookedPlayer = -1;
			Input.m_Weapon = WEAPON_HAMMER;
			Input.m_X = X;
			Input.m_Y = 80;
			World.NetCharAdd(Id, &Input, nullptr, 0, true, true);
			ASSERT_NE(World.GetCharacterById(Id), nullptr);
			World.Teams()->Team(Id, 0);
			World.GetCharacterById(Id)->SetSolo(Solo);
		}

		static void Step(CGameWorld &World, int Tick)
		{
			World.m_GameTick = Tick;
			World.Tick();
		}

		static std::vector<CLaserData> Shots(CGameWorld &World)
		{
			std::vector<CLaserData> vShots;
			CGameWorld::CEntityIterator It(&World, CGameWorld::ENTTYPE_PLASMA);
			while(auto *pEntity = It.Next())
				vShots.push_back(static_cast<CPlasma *>(pEntity)->RenderData());
			return vShots;
		}
	};
}

TEST_F(PracticeGunRebind, SwapPreservesTrajectoryOrderAndRelativeCooldownWithoutAllocating)
{
	Add(m_World, 0, 300);
	Add(m_World, 1, 420);
	Step(m_World, 100);
	Step(m_World, 101);
	CPredictionTestWorld Reference;
	ASSERT_TRUE(Reference.CopyWorldClean(&m_World));
	ASSERT_EQ(Shots(m_World).size(), 2u);
	Add(m_Candidate, 1, 300);
	Add(m_Candidate, 0, 420);
	m_Candidate.m_GameTick = 301;
	bool Adopted;
	bool Allocated;
	{
		CPredictionAllocationFailure Fail;
		Adopted = m_World.AdoptPracticeRebind(m_Candidate, {0, 1}, {1, 0});
		Allocated = Fail.Triggered();
	}
	ASSERT_TRUE(Adopted);
	EXPECT_FALSE(Allocated);

	Step(Reference, 102);
	Step(m_World, 302);
	const auto vReference = Shots(Reference);
	const auto vMoved = Shots(m_World);
	ASSERT_EQ(vMoved.size(), 2u);
	ASSERT_EQ(vMoved.size(), vReference.size());
	for(size_t i = 0; i < vMoved.size(); ++i)
	{
		EXPECT_EQ(vMoved[i].m_StartTick, 300);
		EXPECT_EQ(vMoved[i].m_Owner, 1 - vReference[i].m_Owner);
		EXPECT_EQ(vMoved[i].m_From, vReference[i].m_From);
	}
	Step(m_World, 309);
	EXPECT_EQ(Shots(m_World).size(), 2u);
	Step(m_World, 310);
	EXPECT_EQ(Shots(m_World).size(), 4u);
}

TEST_F(PracticeGunRebind, DetachDropsOnlyDepartingShotsAndPreventsSoloCooldownLeakingToReusedId)
{
	Add(m_World, 2, 300);
	Add(m_World, 5, 420);
	Step(m_World, 100);
	ASSERT_EQ(Shots(m_World).size(), 2u);
	Add(m_Candidate, 8, 300);
	ASSERT_TRUE(m_World.AdoptPracticeRebind(m_Candidate, {2, 5}, {8, -1}));
	const auto vSingle = Shots(m_World);
	ASSERT_EQ(vSingle.size(), 1u);
	EXPECT_EQ(vSingle.front().m_Owner, 8);

	Add(m_Candidate, 8, 300);
	Add(m_Candidate, 5, 420);
	ASSERT_TRUE(m_World.AdoptPracticeRebind(m_Candidate, {8, -1}, {8, 5}));
	Step(m_World, 101);
	const auto vAttached = Shots(m_World);
	ASSERT_EQ(vAttached.size(), 2u);
	EXPECT_EQ(vAttached[0].m_Owner, 5);
	EXPECT_EQ(vAttached[0].m_StartTick, 101);
	EXPECT_EQ(vAttached[1].m_Owner, 8);
	EXPECT_EQ(vAttached[1].m_StartTick, 100);
}

TEST_F(PracticeGunRebind, FailedPreparationAndMissingParticipantLeaveLiveBranchUsable)
{
	Add(m_World, 1, 300);
	Step(m_World, 100);
	Add(m_Candidate, 3, 300);
	CPredictionTestWorld Prepared;
	bool Copied;
	{
		CPredictionAllocationFailure Fail;
		Copied = Prepared.CopyWorldClean(&m_Candidate);
	}
	EXPECT_FALSE(Copied);
	EXPECT_FALSE(m_World.AdoptPracticeRebind(m_Candidate, {1, -1}, {3, 4}));
	EXPECT_NE(m_World.GetCharacterById(1), nullptr);
	EXPECT_NE(m_Candidate.GetCharacterById(3), nullptr);
	Step(m_World, 101);
	const auto vShots = Shots(m_World);
	ASSERT_EQ(vShots.size(), 1u);
	EXPECT_EQ(vShots[0].m_Owner, 1);
	EXPECT_EQ(vShots[0].m_From, vec2(81, 80));

	m_Candidate.m_GameTick = 101;
	ASSERT_TRUE(m_World.AdoptPracticeRebind(m_Candidate, {1, -1}, {3, -1}));
	Step(m_World, 102);
	const auto vRetried = Shots(m_World);
	ASSERT_EQ(vRetried.size(), 1u);
	EXPECT_EQ(vRetried[0].m_Owner, 3);
}

TEST_F(PracticeGunRebind, DetachedParticipantCannotConsumeTheRunningBranch)
{
	Add(m_World, 0, 300);
	Step(m_World, 100);
	Add(m_Candidate, 2, 300);
	Add(m_Candidate, 3, 380);
	auto *pDummy = m_Candidate.GetCharacterById(3);
	ASSERT_NE(pDummy, nullptr);
	m_Candidate.RemoveEntity(pDummy);
	EXPECT_EQ(m_Candidate.GetCharacterById(3), pDummy);
	EXPECT_FALSE(m_World.AdoptPracticeRebind(m_Candidate, {0, -1}, {2, 3}));
	m_Candidate.InsertEntity(pDummy);
	EXPECT_EQ(m_World.m_PracticeGuns.Size(), 1u);
	EXPECT_EQ(m_Candidate.m_PracticeGuns.Size(), 0u);
	const auto vShots = Shots(m_World);
	ASSERT_EQ(vShots.size(), 1u);
	EXPECT_EQ(vShots[0].m_Owner, 0);
	ASSERT_TRUE(m_World.AdoptPracticeRebind(m_Candidate, {0, -1}, {2, 3}));
	EXPECT_EQ(m_World.GetCharacterById(3), pDummy);
	const auto vMoved = Shots(m_World);
	ASSERT_EQ(vMoved.size(), 1u);
	EXPECT_EQ(vMoved[0].m_Owner, 2);
}

TEST_F(PracticeGunRebind, OverflowInLaterProjectileRejectsEntireTransfer)
{
	Add(m_World, 0, 300);
	Add(m_Candidate, 1, 300);
	CLaserData Data{};
	Data.m_From = Data.m_To = vec2(80, 80);
	Data.m_Owner = 0;
	Data.m_StartTick = 110;
	m_World.SpawnPlasma(10, Data);
	Step(m_World, 100);
	ASSERT_EQ(Shots(m_World).size(), 2u);
	m_Candidate.m_GameTick = std::numeric_limits<int>::max();
	EXPECT_FALSE(m_World.AdoptPracticeRebind(m_Candidate, {0, -1}, {1, -1}));
	const auto vUnchanged = Shots(m_World);
	ASSERT_EQ(vUnchanged.size(), 2u);
	EXPECT_EQ(vUnchanged[0].m_Owner, 0);
	EXPECT_EQ(vUnchanged[0].m_StartTick, 100);
	EXPECT_EQ(vUnchanged[1].m_StartTick, 110);
	EXPECT_EQ(m_World.GameTick(), 100);
	Step(m_World, 110);
	EXPECT_EQ(Shots(m_World).size(), 3u);
}

TEST_F(PracticeGunRebind, ResetToAnchorDropsShotsAndPreservesTeamCooldown)
{
	Add(m_World, 1, 300, false);
	Step(m_World, 100);
	Add(m_Candidate, 2, 300, false);
	ASSERT_TRUE(m_World.AdoptPracticeRebind(m_Candidate, {1, -1}, {2, -1}, false));
	EXPECT_TRUE(Shots(m_World).empty());
	Step(m_World, 109);
	EXPECT_TRUE(Shots(m_World).empty());
	Step(m_World, 110);
	EXPECT_EQ(Shots(m_World).size(), 1u);
}

TEST_F(PracticeGunRebind, PausePreservesRemainingTicksToMoverStep)
{
	m_World.m_PracticeGuns.Reset({700, 50});
	m_World.m_PracticeGuns.Add(vec2(80, 80), 0, 2, vec2(4, 0));
	Add(m_World, 0, 300);
	Step(m_World, 104);
	ASSERT_TRUE(QmPractice::TryShiftTicks(m_World, 1, {}));
	Step(m_World, 106);
	const auto vShots = Shots(m_World);
	ASSERT_EQ(vShots.size(), 2u);
	EXPECT_EQ(vShots[0].m_From, vec2(84, 80));
	EXPECT_EQ(vShots[1].m_From, vec2(81, 80));
}
