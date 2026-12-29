#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/client/components/qmclient/practice_tick_shift.h>
#include <game/client/pickup_data.h>
#include <game/client/prediction/entities/dragger.h>
#include <game/client/prediction/entities/plasma.h>
#include <game/client/prediction/entities/practice_light.h>
#include <game/client/prediction/render_frame.h>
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

TEST_F(PracticeGunRebind, RebindingKeepsThePhaseAndMovingStateOfTheRunningBranch)
{
	struct CRangeScope
	{
		int m_Previous = g_Config.m_SvDraggerRange;
		CRangeScope() { g_Config.m_SvDraggerRange = 512; }
		~CRangeScope() { g_Config.m_SvDraggerRange = m_Previous; }
	} Range;
	for(int X : {2, 4, 6, 8})
		m_Map.SetGameTile(X, 2, TILE_CP);
	m_World.m_PracticeGuns.Reset({700, 0});
	m_World.m_PracticeGuns.Add(vec2(80, 80), 0, 2, vec2(0, -4));
	auto *pLight = m_World.SpawnLight(vec2(144, 80), 0.0f, 96, 0, 0);
	pLight->m_CurveLength = 96;
	pLight->m_AngularSpeed = 0.01f;
	CLaserData Dragger{};
	Dragger.m_From = Dragger.m_To = vec2(208, 80);
	Dragger.m_Owner = -1;
	m_World.SpawnDragger(10, Dragger);
	CPickupData Pickup{};
	Pickup.m_Pos = vec2(272, 80);
	Pickup.m_Type = POWERUP_WEAPON;
	Pickup.m_Subtype = WEAPON_SHOTGUN;
	m_World.SpawnPickup(11, Pickup);
	Add(m_World, 0, 400);
	Step(m_World, 105);
	const auto Before = pLight->RenderData(0);
	ASSERT_TRUE(Before.has_value());
	auto *pDragger = static_cast<CDragger *>(m_World.GetEntity(10, CGameWorld::ENTTYPE_DRAGGER));
	ASSERT_NE(pDragger, nullptr);
	ASSERT_TRUE(pDragger->RenderData(0).has_value());
	ASSERT_EQ(pDragger->RenderData(0)->m_Owner, 0);
	Add(m_Candidate, 1, 400);
	m_Candidate.m_GameTick = 202;
	bool Success;
	bool Allocated;
	{
		CPredictionAllocationFailure Failure;
		Success = m_World.AdoptPracticeRebind(m_Candidate, {0, -1}, {1, -1});
		Allocated = Failure.Triggered();
	}
	ASSERT_TRUE(Success);
	EXPECT_FALSE(Allocated);
	auto *pPickup = m_World.GetEntity(11, CGameWorld::ENTTYPE_PICKUP);
	ASSERT_NE(pPickup, nullptr);
	ASSERT_EQ(m_World.GetEntity(10, CGameWorld::ENTTYPE_DRAGGER), pDragger);
	ASSERT_TRUE(pDragger->RenderData(0).has_value());
	EXPECT_EQ(pDragger->RenderData(0)->m_Owner, 1);
	{
		CGameWorld::CEntityIterator Lights(&m_World, CGameWorld::ENTTYPE_LIGHT);
		ASSERT_EQ(Lights.Next(), pLight);
	}
	const auto After = pLight->RenderData(0);
	ASSERT_TRUE(After.has_value());
	EXPECT_EQ(After->m_StartTick, 202);
	EXPECT_EQ(After->m_To, Before->m_To);
	EXPECT_EQ(After->m_From, Before->m_From);
	CPredictionRenderFrame Frame;
	ASSERT_TRUE(m_World.CaptureRenderFrame(Frame));
	ASSERT_EQ(Frame.Pickups().size(), 1u);
	EXPECT_EQ(Frame.Pickups().front().m_Current.m_Y, 76);

	// 离开移动格后仍按旧速度走。重绑后的第七步才移动，不能赶上全局第 203 拍。
	for(int X : {2, 4, 6, 8})
		m_Map.SetGameTile(X, 2, TILE_AIR);
	for(int Tick = 203; Tick <= 209; ++Tick)
	{
		Step(m_World, Tick);
		const float Y = Tick < 209 ? 76.0f : 72.0f;
		EXPECT_EQ(pLight->GetPos(), vec2(144, Y));
		EXPECT_EQ(pDragger->GetPos(), vec2(208, Y));
		EXPECT_EQ(pPickup->GetPos(), vec2(272, Y));
		int Guns = 0;
		m_World.m_PracticeGuns.ForEachVisible(vec2(0, 0), vec2(512, 512), [&](const auto &Gun) {
			EXPECT_EQ(Gun.m_Pos, vec2(80, Y));
			++Guns;
		});
		EXPECT_EQ(Guns, 1);
	}
}

TEST_F(PracticeGunRebind, ResetToAnchorDropsTheOldDraggerLockButKeepsItsPlatform)
{
	Add(m_World, 1, 300);
	CLaserData Dragger{};
	Dragger.m_From = Dragger.m_To = vec2(208, 80);
	Dragger.m_Owner = 1;
	m_World.SpawnDragger(10, Dragger);
	Add(m_Candidate, 2, 300);
	ASSERT_TRUE(m_World.AdoptPracticeRebind(m_Candidate, {1, -1}, {2, -1}, false));
	auto *pDragger = static_cast<CDragger *>(m_World.GetEntity(10, CGameWorld::ENTTYPE_DRAGGER));
	ASSERT_NE(pDragger, nullptr);
	ASSERT_TRUE(pDragger->RenderData(0).has_value());
	EXPECT_EQ(pDragger->RenderData(0)->m_Owner, -1);
	EXPECT_EQ(pDragger->GetPos(), Dragger.m_From);
}

TEST_F(PracticeGunRebind, ADepartingDraggerTargetDoesNotFollowAReusedClientId)
{
	Add(m_World, 1, 300);
	Add(m_World, 2, 380);
	CLaserData Dragger{};
	Dragger.m_From = Dragger.m_To = vec2(208, 80);
	Dragger.m_Owner = 2;
	m_World.SpawnDragger(10, Dragger);
	Add(m_Candidate, 2, 300);
	ASSERT_TRUE(m_World.AdoptPracticeRebind(m_Candidate, {1, 2}, {2, -1}));
	auto *pDragger = static_cast<CDragger *>(m_World.GetEntity(10, CGameWorld::ENTTYPE_DRAGGER));
	ASSERT_NE(pDragger, nullptr);
	ASSERT_TRUE(pDragger->RenderData(0).has_value());
	EXPECT_EQ(pDragger->RenderData(0)->m_Owner, -1);
}

TEST_F(PracticeGunRebind, LightClockOverflowDoesNotPartiallyTransferMovers)
{
	Add(m_World, 1, 300);
	Add(m_Candidate, 2, 300);
	Step(m_World, 100);
	m_World.m_GameTick = std::numeric_limits<int>::max();
	auto *pLate = m_World.SpawnLight(vec2(144, 80), 0.0f, 96, 0, 0);
	m_World.m_GameTick = 100;
	auto *pEarly = m_World.SpawnLight(vec2(208, 80), 0.0f, 96, 0, 0);
	m_Candidate.m_GameTick = 101;
	ASSERT_FALSE(m_World.AdoptPracticeRebind(m_Candidate, {1, -1}, {2, -1}));
	EXPECT_EQ(m_World.GameTick(), 100);
	EXPECT_EQ(m_World.m_PracticeGuns.Size(), 1u);
	EXPECT_EQ(m_Candidate.m_PracticeGuns.Size(), 0u);
	EXPECT_EQ(Shots(m_World).size(), 1u);
	EXPECT_TRUE(Shots(m_Candidate).empty());
	ASSERT_TRUE(pEarly->RenderData(0).has_value());
	ASSERT_TRUE(pLate->RenderData(0).has_value());
	EXPECT_EQ(pEarly->RenderData(0)->m_StartTick, 100);
	EXPECT_EQ(pLate->RenderData(0)->m_StartTick, std::numeric_limits<int>::max());
	m_Candidate.m_GameTick = 100;
	EXPECT_TRUE(m_World.AdoptPracticeRebind(m_Candidate, {1, -1}, {2, -1}));
}
