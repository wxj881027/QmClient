#include <engine/shared/config.h>

#include <game/client/pickup_data.h>
#include <game/client/prediction/copy_links.h>
#include <game/client/prediction/entities/pickup.h>
#include <game/client/prediction/entities/practice_light.h>
#include <game/client/prediction/entity.h>
#include <game/client/prediction/render_frame.h>
#include <game/collision.h>
#include <game/layers.h>
#include <game/mapitems.h>

#include <gtest/gtest.h>
#include <test/support/prediction_collision_map.h>
#include <test/support/prediction_world.h>

#include <cmath>
#include <limits>
#include <memory>
#include <new>
#include <utility>
#include <vector>

namespace
{
	class CProbeEntity : public CEntity
	{
	public:
		CProbeEntity(CGameWorld *pWorld, int Id) :
			CEntity(pWorld, CGameWorld::ENTTYPE_FLAG, vec2(10, 20), 5)
		{
			m_Id = Id;
			m_Number = 0;
			m_Layer = LAYER_GAME;
		}
		using CEntity::IsMarkedForDestroy;
		using CEntity::MarkForDestroy;
		int ObjectType() const { return m_ObjType; }
	};

	struct CFailingMember
	{
		CFailingMember() = default;
		CFailingMember(const CFailingMember &) { throw std::bad_alloc(); }
	};

	class CFailingEntity : public CProbeEntity
	{
		CFailingMember m_Member;

	public:
		CFailingEntity(CGameWorld *pWorld, int Id) :
			CProbeEntity(pWorld, Id) {}
	};
}

TEST(PredictionEntityTraversal, NestedRemovalAdvancesBothIterators)
{
	CPredictionTestWorld World;
	CProbeEntity First(&World, 1), Middle(&World, 2), Last(&World, 3);
	World.InsertEntity(&Last);
	World.InsertEntity(&Middle);
	World.InsertEntity(&First);
	CGameWorld::CEntityIterator Outer(&World, CGameWorld::ENTTYPE_FLAG);
	Outer.AllowEntityRemoval();
	ASSERT_EQ(Outer.Next(), &First);
	{
		CGameWorld::CEntityIterator Inner(&World, CGameWorld::ENTTYPE_FLAG);
		Inner.AllowEntityRemoval();
		ASSERT_EQ(Inner.Next(), &First);
		World.RemoveEntity(&Middle);
		EXPECT_EQ(Inner.Next(), &Last);
		EXPECT_EQ(Inner.Next(), nullptr);
	}
	World.RemoveEntity(&First);
	EXPECT_EQ(Outer.Next(), &Last);
	EXPECT_EQ(Outer.Next(), nullptr);
}

namespace
{
	// 只记录非角色 Tick 阶段的生产查询结果。前面的拾取物已经完成同一轮角色查找。
	class CAreaQueryProbe : public CProbeEntity
	{
	public:
		explicit CAreaQueryProbe(CGameWorld *pWorld) :
			CProbeEntity(pWorld, 99)
		{
			pWorld->InsertEntity(this);
		}

		CCharacter *m_pRemove = nullptr;
		vec2 m_Center = vec2(128, 128);
		vec2 m_From = vec2(96, 128);
		vec2 m_To = vec2(192, 128);
		CEntity *m_apHits[MAX_CLIENTS]{};
		int m_Count = 0;
		CCharacter *m_pLineHit = nullptr;
		vec2 m_Contact{};

		void Tick() override
		{
			if(m_pRemove)
			{
				m_pRemove->Destroy();
				m_pRemove = nullptr;
			}
			m_Count = GameWorld()->FindEntities(m_Center, 8.0f, m_apHits, MAX_CLIENTS, CGameWorld::ENTTYPE_CHARACTER);
			m_pLineHit = GameWorld()->IntersectCharacter(m_From, m_To, 0.0f, m_Contact);
		}
	};

	void PopulateAreaQueryWorld(CPredictionTestWorld &World, int Count, int PickupCount = 8)
	{
		// 查询需要存活且不移动的角色，保留测试设定的亚像素边界和冻结时间。
		class CStationaryCharacter final : public CCharacter
		{
		public:
			using CCharacter::CCharacter;
			void PreTick() override {}
			void Tick() override {}
			void TickDeferred() override {}
		};

		CNetObj_Character Data{};
		Data.m_HookedPlayer = -1;
		Data.m_Weapon = WEAPON_HAMMER;
		Data.m_Health = 10;
		for(int Id = 0; Id < Count; ++Id)
		{
			Data.m_X = Id < 2 ? 128 : 512 + 4 * Id;
			Data.m_Y = Id < 2 ? 127 + 2 * Id : 512;
			World.InsertEntity(new CStationaryCharacter(&World, Id, &Data), true);
		}
		CPickupData Pickup{};
		Pickup.m_Type = POWERUP_WEAPON;
		Pickup.m_Subtype = WEAPON_GRENADE;
		Pickup.m_Pos = vec2(9000, 9000);
		for(int Id = 0; Id < PickupCount; ++Id)
			World.InsertEntity(new CPickup(&World, Id, &Pickup));
	}
}

TEST(PredictionEntityTraversal, SnapshotRestartReplacesIncompleteKeepsWithoutRevivingOldEntities)
{
	CPredictionTestWorld World;
	auto *pFirst = new CProbeEntity(&World, 1);
	auto *pSecond = new CProbeEntity(&World, 2);
	World.InsertEntity(pFirst);
	World.InsertEntity(pSecond);
	World.NetObjBegin(CTeamsCore{}, 0);
	pFirst->Keep();
	pFirst->Keep();
	World.NetObjBegin(CTeamsCore{}, 0);
	EXPECT_TRUE(pFirst->IsMarkedForDestroy());
	EXPECT_TRUE(pSecond->IsMarkedForDestroy());
	World.NetObjBegin(CTeamsCore{}, 0);
	pSecond->Keep();
	auto *pNew = new CProbeEntity(&World, 3);
	World.InsertEntity(pNew);
	ASSERT_TRUE(World.NetObjEnd());
	EXPECT_EQ(World.GetEntity(1, CGameWorld::ENTTYPE_FLAG), nullptr);
	EXPECT_EQ(World.GetEntity(2, CGameWorld::ENTTYPE_FLAG), pSecond);
	EXPECT_EQ(World.GetEntity(3, CGameWorld::ENTTYPE_FLAG), pNew);

	pSecond->MarkForDestroy();
	pSecond->MarkForDestroy();
	pSecond->Keep();
	pNew->MarkForDestroy();
	World.Tick();
	EXPECT_EQ(World.GetEntity(2, CGameWorld::ENTTYPE_FLAG), pSecond);
	EXPECT_EQ(World.GetEntity(3, CGameWorld::ENTTYPE_FLAG), nullptr);
}

TEST(PredictionEntityTraversal, DetachedMarkersRemainIndependentAcrossWorlds)
{
	CPredictionTestWorld Source, Target;
	auto *pMoved = new CProbeEntity(&Source, 9);
	Source.InsertEntity(pMoved);
	Source.NetObjBegin(CTeamsCore{}, 0);
	Source.RemoveEntity(pMoved);
	EXPECT_TRUE(pMoved->IsMarkedForDestroy());
	ASSERT_TRUE(Source.NetObjEnd());

	auto *pCopy = new CProbeEntity(*pMoved);
	pCopy->Keep();
	Target.InsertEntity(pMoved);
	Target.InsertEntity(pCopy, true);
	Target.Tick();
	EXPECT_EQ(Target.GetEntity(9, CGameWorld::ENTTYPE_FLAG), pCopy);
	EXPECT_EQ(pCopy->PreviousEntity(), nullptr);
	EXPECT_EQ(pCopy->NextEntity(), nullptr);
}

TEST(PredictionEntityTraversal, DestructionStillFollowsTheChainWhenACallbackMarksALaterEntity)
{
	class CObserver : public CProbeEntity
	{
		std::vector<int> &m_vRemoved;

	public:
		CProbeEntity *m_pMarkNext = nullptr;
		CObserver(CGameWorld *pWorld, int Id, std::vector<int> &vRemoved) :
			CProbeEntity(pWorld, Id), m_vRemoved(vRemoved) {}
		void Destroy() override
		{
			m_vRemoved.push_back(GetId());
			if(m_pMarkNext)
				m_pMarkNext->MarkForDestroy();
			CEntity::Destroy();
		}
	};

	std::vector<int> vRemoved;
	CPredictionTestWorld World;
	auto *pFirst = new CObserver(&World, 6, vRemoved);
	auto *pMiddle = new CObserver(&World, 2, vRemoved);
	auto *pLast = new CObserver(&World, 4, vRemoved);
	World.InsertEntity(pFirst, true);
	World.InsertEntity(pMiddle, true);
	World.InsertEntity(pLast, true);
	pLast->MarkForDestroy();
	pFirst->MarkForDestroy();
	pFirst->m_pMarkNext = pMiddle;
	World.Tick();
	EXPECT_EQ(vRemoved, (std::vector<int>{6, 2, 4}));
	EXPECT_EQ(CGameWorld::CEntityIterator(&World, CGameWorld::ENTTYPE_FLAG).Next(), nullptr);
}

TEST(PredictionEntityCopy, PendingSnapshotKeepsSurviveCloneAndHandoffWithoutMutatingTheSource)
{
	CPredictionTestWorld Source, Copy, Adopted;
	PopulateAreaQueryWorld(Source, 0, 3);
	Source.NetObjBegin(CTeamsCore{}, 0);
	Source.GetEntity(1, CGameWorld::ENTTYPE_PICKUP)->Keep();
	ASSERT_TRUE(Copy.CopyWorldClean(&Source));
	Adopted.AdoptCleanWorld(Copy);
	ASSERT_TRUE(Adopted.NetObjEnd());
	EXPECT_EQ(Adopted.GetEntity(0, CGameWorld::ENTTYPE_PICKUP), nullptr);
	EXPECT_NE(Adopted.GetEntity(1, CGameWorld::ENTTYPE_PICKUP), nullptr);
	EXPECT_EQ(Adopted.GetEntity(2, CGameWorld::ENTTYPE_PICKUP), nullptr);
	ASSERT_NE(Source.GetEntity(2, CGameWorld::ENTTYPE_PICKUP), nullptr);
	Source.GetEntity(2, CGameWorld::ENTTYPE_PICKUP)->Keep();
	ASSERT_TRUE(Source.NetObjEnd());
	EXPECT_EQ(Source.GetEntity(0, CGameWorld::ENTTYPE_PICKUP), nullptr);
	EXPECT_NE(Source.GetEntity(1, CGameWorld::ENTTYPE_PICKUP), nullptr);
	EXPECT_NE(Source.GetEntity(2, CGameWorld::ENTTYPE_PICKUP), nullptr);
}

TEST(PredictionEntityTraversal, ItemPhasePreservesStrictRadiusCrossWordOrderAndLineTies)
{
	for(int Count : {4, 72})
	{
		CPredictionTestWorld World;
		PopulateAreaQueryWorld(World, Count);
		CAreaQueryProbe Probe(&World);
		auto *pBoundary = World.GetCharacterById(2);
		auto *pNext = World.GetCharacterById(Count - 1);
		pBoundary->m_Pos = vec2(164, 128);
		pNext->m_Pos = vec2(std::nextafter(164.0f, 0.0f), 128);
		if(Count > 4)
			World.GetCharacterById(64)->m_Pos = vec2(4224, 128);

		World.Tick();
		ASSERT_EQ(Probe.m_Count, 3);
		EXPECT_EQ(Probe.m_apHits[0], World.GetCharacterById(0));
		EXPECT_EQ(Probe.m_apHits[1], World.GetCharacterById(1));
		EXPECT_EQ(Probe.m_apHits[2], pNext);
		EXPECT_EQ(Probe.m_pLineHit, World.GetCharacterById(0));
		EXPECT_EQ(Probe.m_Contact, vec2(128, 128));

		Probe.m_pRemove = World.GetCharacterById(0);
		World.Tick();
		ASSERT_EQ(Probe.m_Count, 2);
		EXPECT_EQ(Probe.m_apHits[0], World.GetCharacterById(1));
		EXPECT_EQ(Probe.m_apHits[1], pNext);
		EXPECT_EQ(Probe.m_pLineHit, World.GetCharacterById(1));
	}
}

TEST(PredictionEntityTraversal, EachItemPhaseUsesCurrentPositionsAndHandlesWideNegativeSweeps)
{
	CPredictionTestWorld World;
	PopulateAreaQueryWorld(World, 72);
	CAreaQueryProbe Probe(&World);
	World.Tick();
	ASSERT_EQ(Probe.m_Count, 2);
	auto *pMoved = World.GetCharacterById(68);
	pMoved->m_Pos = vec2(-128, -129);
	Probe.m_Center = vec2(-128, -128);
	Probe.m_From = vec2(-140, -128);
	Probe.m_To = vec2(-100, -128);
	World.Tick();
	ASSERT_EQ(Probe.m_Count, 1);
	EXPECT_EQ(Probe.m_apHits[0], pMoved);
	EXPECT_EQ(Probe.m_pLineHit, pMoved);
	Probe.m_From.x = -5000;
	Probe.m_To.x = 5000;
	World.Tick();
	EXPECT_EQ(Probe.m_pLineHit, pMoved);
}

TEST(PredictionEntityCopy, DisposingOfPredictionDoesNotPublishFalseEntityDeaths)
{
	CPredictionTestWorld Snapshot, Regular;
	CPickupData Data{};
	Data.m_Pos = vec2(64, 32);
	Data.m_Type = POWERUP_HEALTH;
	Snapshot.SpawnPickup(17, Data);
	auto *pSource = Snapshot.GetEntity(17, CGameWorld::ENTTYPE_PICKUP);
	ASSERT_NE(pSource, nullptr);
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(Snapshot));
	{
		CPredictionTestWorld Fast;
		ASSERT_TRUE(Fast.ForkFastInput(Regular));
		Fast.m_GameTick = 103;
	}
	EXPECT_EQ(Regular.m_pChild, nullptr);
	EXPECT_EQ(pSource->DestroyTick(), -1);
	Regular.m_GameTick = 102;
	Regular.Clear();
	EXPECT_EQ(Snapshot.m_pChild, nullptr);
	EXPECT_EQ(Regular.m_pParent, nullptr);
	EXPECT_EQ(pSource->m_pChild, nullptr);
	EXPECT_EQ(pSource->DestroyTick(), -1);
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(Snapshot));
	Regular.m_GameTick = 104;
	Regular.GetEntity(17, CGameWorld::ENTTYPE_PICKUP)->Destroy();
	EXPECT_EQ(pSource->DestroyTick(), 104);
}

TEST(PredictionEntityCopy, HandoffDetachesOldWorldFamilyAndStopsBorrowingIterators)
{
	CPredictionTestWorld Source, Candidate, Child, Adopted;
	CPickupData Data{};
	Data.m_Type = POWERUP_HEALTH;
	Data.m_Pos = vec2(20, 20);
	Source.SpawnPickup(6, Data);
	ASSERT_TRUE(Candidate.CopyWorldKeepingEvents(Source));
	ASSERT_TRUE(Child.CopyWorldKeepingEvents(Candidate));
	auto *pSource = Source.GetEntity(6, CGameWorld::ENTTYPE_PICKUP);
	auto *pChild = Child.GetEntity(6, CGameWorld::ENTTYPE_PICKUP);
	auto *pMoved = Candidate.GetEntity(6, CGameWorld::ENTTYPE_PICKUP);
	ASSERT_NE(pSource, nullptr);
	ASSERT_NE(pChild, nullptr);
	ASSERT_NE(pMoved, nullptr);
	CGameWorld::CEntityIterator It(&Candidate, CGameWorld::ENTTYPE_PICKUP);
	It.AllowEntityRemoval();
	Adopted.AdoptCleanWorld(Candidate);
	EXPECT_EQ(It.Next(), nullptr);
	EXPECT_EQ(Candidate.m_pParent, nullptr);
	EXPECT_EQ(Candidate.m_pChild, nullptr);
	EXPECT_EQ(Source.m_pChild, nullptr);
	EXPECT_EQ(Child.m_pParent, nullptr);
	EXPECT_FALSE(Child.CanResumePrediction(Candidate, SERVER_TICK_SPEED));
	EXPECT_EQ(pSource->m_pChild, nullptr);
	EXPECT_EQ(pChild->m_pParent, nullptr);
	ASSERT_EQ(Adopted.GetEntity(6, CGameWorld::ENTTYPE_PICKUP), pMoved);
	EXPECT_EQ(pMoved->m_pParent, nullptr);
	EXPECT_EQ(pMoved->m_pChild, nullptr);
	Child.m_GameTick = 111;
	pChild->Destroy();
	EXPECT_EQ(pMoved->DestroyTick(), -1);
	EXPECT_EQ(pSource->DestroyTick(), -1);
}

TEST(PredictionEntityCopy, PartialSnapshotOrChangedLocalIdentityForcesRegularAndFastReplay)
{
	CPredictionTestWorld Source, Regular, Fast;
	Source.NetObjBegin(CTeamsCore{}, 0);
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(Source));
	ASSERT_FALSE(Regular.CanResumePrediction(Source, SERVER_TICK_SPEED));
	ASSERT_TRUE(Fast.ForkFastInput(Regular));
	Fast.m_GameTick = Regular.GameTick() + 1;
	EXPECT_EQ(Fast.FastInputReuse(Regular, Fast.GameTick()), CGameWorld::EPredictionReuse::NONE);
	ASSERT_TRUE(Source.NetObjEnd());
	EXPECT_FALSE(Regular.CanResumePrediction(Source, SERVER_TICK_SPEED));
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(Source));
	ASSERT_TRUE(Fast.ForkFastInput(Regular));
	Fast.m_GameTick = Regular.GameTick() + 1;
	ASSERT_TRUE(Regular.CanResumePrediction(Source, SERVER_TICK_SPEED));
	ASSERT_EQ(Fast.FastInputReuse(Regular, Fast.GameTick()), CGameWorld::EPredictionReuse::COMPLETE);
	Regular.m_LocalClientId = 1;
	EXPECT_FALSE(Regular.TryResumePrediction(Source, SERVER_TICK_SPEED));
	EXPECT_EQ(Fast.FastInputReuse(Regular, Fast.GameTick()), CGameWorld::EPredictionReuse::NONE);
}

TEST(PredictionEntityCopy, FirstSnapshotKeepsLocalAndDummyInteractionsInTheirOwnFork)
{
	CPredictionTestWorld Source, Regular, Fast;
	CNetObj_Character Data{};
	Data.m_Weapon = WEAPON_HAMMER;
	Data.m_HookedPlayer = -1;
	Source.NetObjBegin(CTeamsCore{}, 0);
	for(int Id = 0; Id < 4; ++Id)
		Source.NetCharAdd(Id, &Data, nullptr, Id, Id < 2, true);
	ASSERT_TRUE(Source.NetObjEnd());
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(Source));
	ASSERT_TRUE(Fast.ForkFastInput(Regular));

	for(int Id = 0; Id < 2; ++Id)
	{
		auto *pLocal = Fast.GetCharacterById(Id);
		auto *pOther = Fast.GetCharacterById(Id + 2);
		ASSERT_NE(pLocal, nullptr);
		ASSERT_NE(pOther, nullptr);
		EXPECT_TRUE(pLocal->m_IsLocal);
		EXPECT_FALSE(pOther->m_IsLocal);
		pLocal->AntiPingInterference(Id + 2);
		EXPECT_TRUE(pOther->IsInterfering());
		EXPECT_FALSE(Regular.GetCharacterById(Id + 2)->IsInterfering());
		EXPECT_FALSE(Source.GetCharacterById(Id + 2)->IsInterfering());
	}
}

TEST(PredictionEntityCopy, LateHookTargetAndDisappearingHookerStayLocalToEachWorld)
{
	CPredictionTestWorld Source, Fork;
	CNetObj_Character Idle{};
	Idle.m_Weapon = WEAPON_HAMMER;
	Idle.m_HookedPlayer = -1;
	auto Hook = Idle;
	Hook.m_HookState = HOOK_GRABBED;
	Hook.m_HookedPlayer = MAX_CLIENTS - 1;

	Source.NetObjBegin(CTeamsCore{}, 0);
	Source.NetCharAdd(0, &Hook, nullptr, 0, true, true);
	Source.NetCharAdd(MAX_CLIENTS - 1, &Idle, nullptr, 0, false, true);
	ASSERT_TRUE(Source.NetObjEnd());
	auto *pTarget = Source.GetCharacterById(MAX_CLIENTS - 1);
	ASSERT_NE(pTarget, nullptr);
	ASSERT_TRUE(pTarget->Core()->m_AttachedPlayers.contains(0));
	ASSERT_TRUE(Fork.CopyWorldKeepingEvents(Source));
	auto *pForkTarget = Fork.GetCharacterById(MAX_CLIENTS - 1);
	ASSERT_NE(pForkTarget, nullptr);
	ASSERT_TRUE(pForkTarget->Core()->m_AttachedPlayers.contains(0));

	Source.NetObjBegin(CTeamsCore{}, 0);
	Source.NetCharAdd(MAX_CLIENTS - 1, &Idle, nullptr, 0, false, true);
	ASSERT_TRUE(Source.NetObjEnd());
	ASSERT_EQ(Source.GetCharacterById(0), nullptr);
	ASSERT_EQ(Source.GetCharacterById(MAX_CLIENTS - 1), pTarget);
	EXPECT_TRUE(pTarget->Core()->m_AttachedPlayers.empty());
	EXPECT_TRUE(pForkTarget->Core()->m_AttachedPlayers.contains(0));
	EXPECT_FALSE(Fork.CanResumePrediction(Source, Source.GameTickSpeed()));
}

TEST(PredictionEntityCopy, PartialSnapshotCarriesTeamFilterAndDeferredHookAcrossHandoff)
{
	CPredictionTestWorld Source, Copy, Adopted;
	CTeamsCore Teams;
	Teams.Team(0, TEAM_FLOCK);
	Teams.Team(6, 1);
	Teams.Team(7, 1);
	CNetObj_Character Data{};
	Data.m_Weapon = WEAPON_HAMMER;
	Data.m_HookState = HOOK_GRABBED;
	Data.m_HookedPlayer = 7;
	Source.NetObjBegin(Teams, 6);
	Source.NetCharAdd(6, &Data, nullptr, 0, true);
	ASSERT_TRUE(Copy.CopyWorldClean(&Source));
	Adopted.AdoptCleanWorld(Copy);
	Data.m_HookState = HOOK_IDLE;
	Data.m_HookedPlayer = -1;
	Adopted.NetCharAdd(0, &Data, nullptr, 0, false);
	Adopted.NetCharAdd(7, &Data, nullptr, 0, false);
	ASSERT_TRUE(Adopted.NetObjEnd());
	EXPECT_EQ(Adopted.GetCharacterById(0), nullptr);
	ASSERT_NE(Adopted.GetCharacterById(7), nullptr);
	EXPECT_TRUE(Adopted.GetCharacterById(7)->Core()->m_AttachedPlayers.contains(6));
	EXPECT_EQ(Source.GetCharacterById(7), nullptr);
	ASSERT_TRUE(Source.NetObjEnd());
}

TEST(PredictionEntityCopy, PracticeParticipantsCanFillAMissingHookTargetOutsideSnapshots)
{
	CPredictionTestWorld World;
	CNetObj_Character Data{};
	Data.m_Weapon = WEAPON_HAMMER;
	Data.m_HookedPlayer = 1;
	Data.m_HookState = HOOK_GRABBED;
	World.NetCharAdd(0, &Data, nullptr, 0, true, true);
	Data.m_HookState = HOOK_IDLE;
	Data.m_HookedPlayer = -1;
	World.NetCharAdd(1, &Data, nullptr, 0, true, true);
	ASSERT_NE(World.GetCharacterById(1), nullptr);
	EXPECT_TRUE(World.GetCharacterById(1)->Core()->m_AttachedPlayers.contains(0));
}

TEST(PredictionEntityCopy, HandoffDoesNotAdoptAnIndividuallyDetachedTarget)
{
	CPredictionTestWorld Candidate, Adopted;
	CNetObj_Character Input{};
	Input.m_Weapon = WEAPON_HAMMER;
	Input.m_HookedPlayer = 1;
	Input.m_HookState = HOOK_GRABBED;
	Candidate.NetCharAdd(0, &Input, nullptr, 0, true, true);
	Input.m_HookedPlayer = -1;
	Input.m_HookState = HOOK_IDLE;
	Candidate.NetCharAdd(1, &Input, nullptr, 0, false, true);
	auto *pHooker = Candidate.GetCharacterById(0);
	ASSERT_NE(pHooker, nullptr);
	std::unique_ptr<CCharacter> pDetached(Candidate.GetCharacterById(1));
	ASSERT_NE(pDetached, nullptr);
	Candidate.RemoveEntity(pDetached.get());
	EXPECT_EQ(Candidate.GetCharacterById(1), pDetached.get());
	EXPECT_EQ(Candidate.GetEntity(1, CGameWorld::ENTTYPE_CHARACTER), nullptr);
	Adopted.AdoptCleanWorld(Candidate);
	EXPECT_EQ(Adopted.GetCharacterById(0), pHooker);
	EXPECT_EQ(Adopted.GetCharacterById(1), nullptr);
	EXPECT_EQ(Adopted.m_Core.m_apCharacters[1], nullptr);
	EXPECT_FALSE(Adopted.CharacterIds().contains(1));
	EXPECT_EQ(Candidate.GetCharacterById(0), nullptr);
	EXPECT_EQ(Candidate.GetCharacterById(1), pDetached.get());
	EXPECT_EQ(Candidate.m_Core.m_apCharacters[1], pDetached->Core());
	EXPECT_EQ(Candidate.GetEntity(1, CGameWorld::ENTTYPE_CHARACTER), nullptr);
	EXPECT_TRUE(pDetached->Core()->m_AttachedPlayers.empty());
	EXPECT_EQ(pHooker->Core()->HookedPlayer(), 1);
	Adopted.NetCharAdd(1, &Input, nullptr, 0, false, true);
	auto *pNew = Adopted.GetCharacterById(1);
	ASSERT_NE(pNew, nullptr);
	ASSERT_NE(pNew, pDetached.get());
	EXPECT_TRUE(pNew->Core()->m_AttachedPlayers.contains(0));
	pDetached.reset();
	EXPECT_TRUE(Candidate.CharacterIds().empty());
	EXPECT_EQ(Candidate.m_Core.m_apCharacters[1], nullptr);
	EXPECT_EQ(Adopted.GetCharacterById(1), pNew);
	EXPECT_TRUE(pNew->Core()->m_AttachedPlayers.contains(0));
}

TEST(PredictionEntityCopy, ReinsertedHookerReleasesTheOldTargetAndBindsOnlyTheNewWorld)
{
	CPredictionTestWorld Source, Destination;
	CNetObj_Character Input{};
	Input.m_Weapon = WEAPON_HAMMER;
	Input.m_HookedPlayer = -1;
	Source.NetCharAdd(1, &Input, nullptr, 0, false, true);
	Destination.NetCharAdd(1, &Input, nullptr, 0, false, true);
	Input.m_HookedPlayer = 1;
	Input.m_HookState = HOOK_GRABBED;
	Source.NetCharAdd(0, &Input, nullptr, 0, true, true);
	auto *pHooker = Source.GetCharacterById(0);
	ASSERT_NE(pHooker, nullptr);
	ASSERT_TRUE(Source.GetCharacterById(1)->Core()->m_AttachedPlayers.contains(0));
	Source.RemoveEntity(pHooker);
	Destination.InsertEntity(pHooker);
	EXPECT_EQ(Source.GetCharacterById(0), nullptr);
	EXPECT_EQ(Source.m_Core.m_apCharacters[0], nullptr);
	EXPECT_FALSE(Source.CharacterIds().contains(0));
	EXPECT_TRUE(Source.GetCharacterById(1)->Core()->m_AttachedPlayers.empty());
	EXPECT_EQ(Destination.GetCharacterById(0), pHooker);
	EXPECT_EQ(Destination.m_Core.m_apCharacters[0], pHooker->Core());
	EXPECT_TRUE(Destination.GetCharacterById(1)->Core()->m_AttachedPlayers.contains(0));
	pHooker->Destroy();
	EXPECT_EQ(Destination.GetCharacterById(0), nullptr);
	EXPECT_TRUE(Destination.GetCharacterById(1)->Core()->m_AttachedPlayers.empty());
	EXPECT_EQ(Source.GetCharacterById(0), nullptr);
}

TEST(PredictionEntityCopy, MovingTargetRebindsOnlyLiveHookersAfterSameIdReappears)
{
	CPredictionTestWorld Source, Destination;
	CNetObj_Character Input{};
	Input.m_Weapon = WEAPON_HAMMER;
	Input.m_HookedPlayer = 1;
	Input.m_HookState = HOOK_GRABBED;
	Source.NetCharAdd(0, &Input, nullptr, 0, true, true);
	Source.NetCharAdd(2, &Input, nullptr, 0, false, true);
	Destination.NetCharAdd(3, &Input, nullptr, 0, true, true);
	Input.m_HookedPlayer = -1;
	Input.m_HookState = HOOK_IDLE;
	Source.NetCharAdd(1, &Input, nullptr, 0, false, true);
	auto *pTarget = Source.GetCharacterById(1);
	ASSERT_NE(pTarget, nullptr);
	ASSERT_TRUE(pTarget->Core()->m_AttachedPlayers.contains(0));
	ASSERT_TRUE(pTarget->Core()->m_AttachedPlayers.contains(2));
	Source.RemoveEntity(pTarget);
	Destination.InsertEntity(pTarget);
	ASSERT_EQ(Source.GetCharacterById(1), nullptr);
	EXPECT_TRUE(pTarget->Core()->m_AttachedPlayers.contains(3));
	EXPECT_FALSE(pTarget->Core()->m_AttachedPlayers.contains(0));
	EXPECT_FALSE(pTarget->Core()->m_AttachedPlayers.contains(2));
	Source.GetCharacterById(2)->ReleaseHook();
	Source.NetCharAdd(1, &Input, nullptr, 0, false, true);
	auto *pReplacement = Source.GetCharacterById(1);
	ASSERT_NE(pReplacement, nullptr);
	EXPECT_TRUE(pReplacement->Core()->m_AttachedPlayers.contains(0));
	EXPECT_FALSE(pReplacement->Core()->m_AttachedPlayers.contains(2));
	EXPECT_FALSE(pReplacement->Core()->m_AttachedPlayers.contains(3));
	EXPECT_TRUE(pTarget->Core()->m_AttachedPlayers.contains(3));
}

TEST(PredictionEntityCopy, InvalidSnapshotIdsCannotEnterTeamOrCharacterTables)
{
	CPredictionTestWorld World;
	CNetObj_Character Data{};
	Data.m_Weapon = WEAPON_HAMMER;
	Data.m_HookedPlayer = -1;
	World.NetObjBegin(CTeamsCore{}, -1);
	EXPECT_TRUE(World.IsLocalTeam(-1));
	EXPECT_FALSE(World.IsLocalTeam(0));
	World.NetCharAdd(0, &Data, nullptr, 0, false);
	World.NetCharAdd(-1, &Data, nullptr, 0, true, true);
	World.NetCharAdd(MAX_CLIENTS, &Data, nullptr, 0, true, true);
	ASSERT_TRUE(World.NetObjEnd());
	EXPECT_TRUE(World.CharacterIds().empty());
	EXPECT_EQ(CGameWorld::CEntityIterator(&World, CGameWorld::ENTTYPE_CHARACTER).Next(), nullptr);
	World.NetObjBegin(CTeamsCore{}, 0);
	EXPECT_FALSE(World.IsLocalTeam(-2));
	EXPECT_FALSE(World.IsLocalTeam(MAX_CLIENTS));
	ASSERT_TRUE(World.NetObjEnd());
}

TEST(PredictionEntityCopy, ReplacedSnapshotDoesNotPublishAbandonedHook)
{
	CPredictionTestWorld World;
	CNetObj_Character Data{};
	Data.m_Weapon = WEAPON_HAMMER;
	Data.m_HookedPlayer = 1;
	Data.m_HookState = HOOK_GRABBED;
	World.NetObjBegin(CTeamsCore{}, 0);
	World.NetCharAdd(0, &Data, nullptr, 0, true, true);
	World.NetObjBegin(CTeamsCore{}, 0);
	Data.m_HookState = HOOK_IDLE;
	Data.m_HookedPlayer = -1;
	World.NetCharAdd(0, &Data, nullptr, 0, true, true);
	World.NetCharAdd(1, &Data, nullptr, 0, false, true);
	ASSERT_TRUE(World.NetObjEnd());
	ASSERT_NE(World.GetCharacterById(1), nullptr);
	EXPECT_TRUE(World.GetCharacterById(1)->Core()->m_AttachedPlayers.empty());
}

TEST(PredictionEntityTraversal, CharacterIdsTrackOnlyRegisteredObjectsAcrossRemovalAndHandoff)
{
	CPredictionTestWorld World, Copy, Adopted;
	CNetObj_Character Data{};
	Data.m_Weapon = WEAPON_HAMMER;
	Data.m_HookedPlayer = -1;
	const auto Add = [&](int Id) {
		auto *pChar = new CCharacter(&World, Id, &Data);
		World.InsertEntity(pChar);
		return pChar;
	};
	const auto Ids = [](const CGameWorld &Source) {
		std::vector<int> vIds;
		for(const int Id : Source.CharacterIds())
			vIds.push_back(Id);
		return vIds;
	};
	auto *pOld = Add(2);
	Add(MAX_CLIENTS - 1);
	Add(67);
	auto *pCurrent = Add(2);
	pOld->Destroy();
	EXPECT_EQ(World.GetCharacterById(2), pCurrent);
	std::vector<int> vVisited;
	for(const int Id : World.CharacterIds())
	{
		vVisited.push_back(Id);
		if(Id == 2)
		{
			World.GetCharacterById(67)->Destroy();
			Add(3);
		}
	}
	EXPECT_EQ(vVisited, (std::vector<int>{2, 67, MAX_CLIENTS - 1}));
	EXPECT_EQ(Ids(World), (std::vector<int>{2, 3, MAX_CLIENTS - 1}));
	ASSERT_TRUE(Copy.CopyWorldClean(&World));
	EXPECT_EQ(Ids(Copy), Ids(World));
	Adopted.AdoptCleanWorld(Copy);
	EXPECT_TRUE(Copy.CharacterIds().empty());
	EXPECT_EQ(Ids(Adopted), Ids(World));
	Adopted.NetObjBegin(CTeamsCore{}, 0);
	Adopted.GetCharacterById(3)->Keep();
	ASSERT_TRUE(Adopted.NetObjEnd());
	EXPECT_EQ(Ids(Adopted), (std::vector<int>{3}));
	World.RemoveEntity(pCurrent);
	EXPECT_TRUE(World.CharacterIds().contains(2));
	pCurrent->Destroy();
	EXPECT_FALSE(World.CharacterIds().contains(2));
	World.Clear();
	EXPECT_TRUE(World.CharacterIds().empty());
}

TEST(PredictionEntityTraversal, PracticeLightFreezesEveryEnabledHitWithStrictBoundary)
{
	struct CFreezeDelay
	{
		int m_Previous = g_Config.m_SvFreezeDelay;
		CFreezeDelay() { g_Config.m_SvFreezeDelay = 3; }
		~CFreezeDelay() { g_Config.m_SvFreezeDelay = m_Previous; }
	} Delay;
	for(const int Count : {4, 72})
	{
		CCollision Collision;
		CPredictionTestWorld World;
		World.Init(&Collision, World.TuningList(), nullptr);
		World.m_WorldConfig.m_PredictFreeze = 1;
		PopulateAreaQueryWorld(World, Count, 0);
		World.EditSwitchers().resize(2);
		World.EditSwitchers()[1].m_aStatus[0] = true;
		World.Teams()->Team(1, 1);
		World.Teams()->Team(Count - 1, 0);
		World.GetCharacterById(2)->m_Pos = vec2(156, 128);
		World.GetCharacterById(Count - 1)->m_Pos = vec2(std::nextafter(156.0f, 0.0f), 128);
		for(int i = 0; i < 8; ++i)
		{
			auto *pLight = new CPracticeLight(&World, vec2(128, 64), 0.0f, 128, LAYER_SWITCH, 1);
			pLight->m_CurveLength = 128;
			pLight->RefreshGeometry();
		}
		World.Tick();
		EXPECT_EQ(World.GetCharacterById(0)->m_FreezeTime, 3 * SERVER_TICK_SPEED);
		EXPECT_EQ(World.GetCharacterById(1)->m_FreezeTime, 0);
		EXPECT_EQ(World.GetCharacterById(2)->m_FreezeTime, 0);
		EXPECT_EQ(World.GetCharacterById(Count - 1)->m_FreezeTime, 3 * SERVER_TICK_SPEED);
	}
}

TEST(PredictionEntityTraversal, ExplosionReusesExactDistanceAndStopsAfterFirstEligibleHitPerTeam)
{
	CPredictionTestWorld World;
	PopulateAreaQueryWorld(World, 3, 0);
	auto *pFirst = World.GetCharacterById(0);
	auto *pSecond = World.GetCharacterById(1);
	pFirst->m_Pos = vec2(3, 4);
	pSecond->m_Pos = vec2(0, 0);
	CGameWorld::SCharacterHit aHits[MAX_CLIENTS];
	const auto Hits = World.FindCharacters(vec2(0, 0), 135.0f, aHits);
	ASSERT_EQ(Hits.size(), 2u);
	EXPECT_EQ(Hits[0].m_pCharacter, pFirst);
	EXPECT_EQ(Hits[0].m_Distance, 5.0f);
	EXPECT_EQ(Hits[1].m_pCharacter, pSecond);
	EXPECT_EQ(Hits[1].m_Distance, 0.0f);
	const float Strength = World.GlobalTuning()->m_ExplosionStrength;
	World.CreateExplosion(vec2(0, 0), -1, WEAPON_GRENADE, true, -1, CClientMask().set());
	EXPECT_EQ(pFirst->Core()->m_Vel, normalize(vec2(3, 4)) * Strength * 2);
	EXPECT_EQ(pSecond->Core()->m_Vel, vec2(0, 0));
	World.Teams()->Team(1, 1);
	World.CreateExplosion(vec2(0, 0), -1, WEAPON_GRENADE, true, 1, CClientMask().set());
	EXPECT_EQ(pSecond->Core()->m_Vel, vec2(0, Strength * 2));
}

TEST(PredictionEntityCopy, MovingPickupHistorySurvivesDetachCopyAndIndependentActivation)
{
	CPredictionCollisionMap Map;
	Map.SetGameTile(0, 0, TILE_CP);
	CLayers Layers;
	Layers.Init(&Map, false);
	CCollision Collision;
	Collision.Init(&Layers);
	CPredictionTestWorld Source, Copy, Adopted;
	Source.Init(&Collision, Source.TuningList(), nullptr);
	Source.m_GameTick = 98;
	CPredictionRenderFrame Frame;
	CPickupData Data{};
	Data.m_Type = POWERUP_HEALTH;
	Data.m_Pos = vec2(10, 20);
	Source.SpawnPickup(1, Data);
	Data.m_Pos = vec2(90, 90);
	Source.SpawnPickup(2, Data);
	ASSERT_TRUE(Source.CaptureRenderFrame(Frame));
	ASSERT_TRUE(Frame.Pickups().empty());

	ASSERT_TRUE(Copy.CopyWorldClean(&Source));
	auto *pMoving = static_cast<CPickup *>(Copy.GetEntity(1, CGameWorld::ENTTYPE_PICKUP));
	ASSERT_NE(pMoving, nullptr);
	pMoving->Tick();
	pMoving->Tick();
	ASSERT_TRUE(Copy.CaptureRenderFrame(Frame));
	ASSERT_EQ(Frame.Pickups().size(), 1u);
	EXPECT_EQ(Frame.Pickups()[0].m_Current.m_Y, 12);
	ASSERT_TRUE(Source.CaptureRenderFrame(Frame));
	EXPECT_TRUE(Frame.Pickups().empty());

	Copy.RemoveEntity(pMoving);
	Source.InsertEntity(pMoving);
	ASSERT_TRUE(Copy.CaptureRenderFrame(Frame));
	EXPECT_TRUE(Frame.Pickups().empty());
	ASSERT_TRUE(Source.CaptureRenderFrame(Frame));
	ASSERT_EQ(Frame.Pickups().size(), 1u);
	EXPECT_EQ(Frame.Pickups()[0].m_Current.m_Y, 12);

	ASSERT_TRUE(Copy.CopyWorldClean(&Source));
	Adopted.AdoptCleanWorld(Copy);
	ASSERT_TRUE(Adopted.CaptureRenderFrame(Frame));
	ASSERT_EQ(Frame.Pickups().size(), 1u);
	EXPECT_EQ(Frame.Pickups()[0].m_Current.m_Y, 12);
	ASSERT_TRUE(Copy.CaptureRenderFrame(Frame));
	EXPECT_TRUE(Frame.Pickups().empty());
	Adopted.GetEntity(1, CGameWorld::ENTTYPE_PICKUP)->Destroy();
	ASSERT_TRUE(Adopted.CaptureRenderFrame(Frame));
	EXPECT_TRUE(Frame.Pickups().empty());
}

TEST(PredictionEntityCopy, MatchingPickupRefreshesSwitchAndFlagsWithoutLosingMover)
{
	CPredictionCollisionMap Map;
	Map.SetGameTile(0, 0, TILE_CP);
	CLayers Layers;
	Layers.Init(&Map, false);
	CCollision Collision;
	Collision.Init(&Layers);
	CPredictionTestWorld World;
	World.Init(&Collision, World.TuningList(), nullptr);
	World.m_GameTick = 98;
	World.m_WorldConfig.m_PredictWeapons = true;
	World.InitSwitchers(2);
	World.ApplySwitchState(1, TEAM_FLOCK, false, 0);
	World.ApplySwitchState(2, TEAM_FLOCK, true, 0);
	CTeamsCore Teams;
	Teams.Team(0, TEAM_FLOCK);
	CNetObj_Character Input{};
	Input.m_Weapon = WEAPON_HAMMER;
	Input.m_HookedPlayer = -1;
	Input.m_X = 10;
	Input.m_Y = 20;
	CPickupData Data{};
	Data.m_Pos = vec2(10, 20);
	Data.m_Type = POWERUP_WEAPON;
	Data.m_Subtype = WEAPON_GRENADE;
	Data.m_SwitchNumber = 1;
	World.NetObjBegin(Teams, 0);
	World.NetCharAdd(0, &Input, nullptr, 0, true);
	World.NetObjAdd(1, Data);
	ASSERT_TRUE(World.NetObjEnd());
	auto *pPickup = static_cast<CPickup *>(World.GetEntity(1, CGameWorld::ENTTYPE_PICKUP));
	ASSERT_NE(pPickup, nullptr);
	ASSERT_NE(World.GetCharacterById(0), nullptr);
	pPickup->Tick();
	ASSERT_TRUE(pPickup->InDDNetTile());
	EXPECT_FALSE(World.GetCharacterById(0)->GetWeaponGot(WEAPON_GRENADE));

	World.m_GameTick = 99;
	Data.m_Pos = pPickup->m_Pos;
	Data.m_SwitchNumber = 2;
	Data.m_Flags = PICKUPFLAG_XFLIP | PICKUPFLAG_ROTATE;
	World.NetObjBegin(Teams, 0);
	World.NetCharAdd(0, &Input, nullptr, 0, true);
	World.NetObjAdd(1, Data);
	ASSERT_TRUE(World.NetObjEnd());
	ASSERT_EQ(World.GetEntity(1, CGameWorld::ENTTYPE_PICKUP), pPickup);
	pPickup->Tick();
	EXPECT_TRUE(World.GetCharacterById(0)->GetWeaponGot(WEAPON_GRENADE));
	CPredictionRenderFrame Frame;
	ASSERT_TRUE(World.CaptureRenderFrame(Frame));
	ASSERT_EQ(Frame.Pickups().size(), 1u);
	EXPECT_EQ(Frame.Pickups()[0].m_SwitchNumber, 2);
	EXPECT_EQ(Frame.Pickups()[0].m_Flags, Data.m_Flags);
}

TEST(PredictionEntityTraversal, ArmorRespectsSnapshotSuperTeamBeforeExtendedFlagsArrive)
{
	CPredictionTestWorld World;
	PopulateAreaQueryWorld(World, 2, 0);
	World.m_WorldConfig.m_IsDDRace = true;
	World.m_WorldConfig.m_PredictDDRace = true;
	World.Teams()->Team(0, TEAM_FLOCK);
	World.Teams()->Team(1, World.Teams()->TeamSuper());
	for(int Id = 0; Id < 2; ++Id)
		World.GetCharacterById(Id)->SetWeaponGot(WEAPON_GRENADE, true);
	CPickupData Data{};
	Data.m_Type = POWERUP_ARMOR;
	Data.m_Pos = vec2(128, 128);
	CPickup Pickup(&World, 5, &Data);
	Pickup.Tick();
	EXPECT_FALSE(World.GetCharacterById(0)->GetWeaponGot(WEAPON_GRENADE));
	EXPECT_TRUE(World.GetCharacterById(1)->GetWeaponGot(WEAPON_GRENADE));
}

TEST(PredictionEntityTraversal, SpecificArmorRemovesOnlyItsWeaponForEligiblePlayers)
{
	for(const auto &[Powerup, Weapon] : {std::pair{POWERUP_ARMOR_SHOTGUN, WEAPON_SHOTGUN},
		    std::pair{POWERUP_ARMOR_GRENADE, WEAPON_GRENADE},
		    std::pair{POWERUP_ARMOR_LASER, WEAPON_LASER}})
	{
		CPredictionTestWorld World;
		PopulateAreaQueryWorld(World, 2, 0);
		World.m_WorldConfig.m_IsDDRace = true;
		World.EditSwitchers().resize(2);
		World.EditSwitchers()[1].m_aStatus[0] = true;
		World.Teams()->Team(1, 1);
		for(int Id = 0; Id < 2; ++Id)
		{
			auto *pChar = World.GetCharacterById(Id);
			pChar->SetWeaponGot(Weapon, true);
			pChar->SetWeaponGot(WEAPON_GUN, true);
			pChar->SetActiveWeapon(Weapon);
		}
		CPickupData Data{};
		Data.m_Type = Powerup;
		Data.m_Pos = vec2(128, 128);
		Data.m_SwitchNumber = 1;
		CPickup Pickup(&World, 5, &Data);
		Pickup.Tick();
		EXPECT_TRUE(World.GetCharacterById(0)->GetWeaponGot(Weapon));
		World.m_WorldConfig.m_PredictDDRace = true;
		Pickup.Tick();
		EXPECT_FALSE(World.GetCharacterById(0)->GetWeaponGot(Weapon));
		EXPECT_TRUE(World.GetCharacterById(0)->GetWeaponGot(WEAPON_GUN));
		EXPECT_EQ(World.GetCharacterById(0)->GetActiveWeapon(), WEAPON_HAMMER);
		EXPECT_TRUE(World.GetCharacterById(1)->GetWeaponGot(Weapon));
		EXPECT_EQ(World.GetCharacterById(1)->GetActiveWeapon(), Weapon);
	}
}

TEST(PredictionEntityTraversal, PickupBatchKeepsStrictRangeAndWeaponOrderForSmallAndIndexedGroups)
{
	for(int Players : {1, 2, 18})
	{
		CPredictionTestWorld World;
		PopulateAreaQueryWorld(World, Players, 0);
		World.m_WorldConfig.m_IsDDRace = true;
		World.m_WorldConfig.m_PredictDDRace = true;
		World.EditSwitchers().resize(2);
		World.EditSwitchers()[1].m_aStatus[0] = true;
		World.EditSwitchers()[1].m_aStatus[1] = false;
		World.Teams()->Team(0, 0);
		World.Teams()->Team(1, 1);
		World.GetCharacterById(0)->m_Pos = vec2(80, 128);
		if(Players > 1)
			World.GetCharacterById(1)->m_Pos = vec2(81, 128);

		CPickupData Data{};
		Data.m_Pos = vec2(80, 128);
		Data.m_Type = POWERUP_WEAPON;
		Data.m_Subtype = WEAPON_GRENADE;
		World.SpawnPickup(1, Data);
		Data.m_Type = POWERUP_ARMOR_GRENADE;
		Data.m_SwitchNumber = 1;
		World.SpawnPickup(2, Data);
		Data.m_Type = POWERUP_WEAPON;
		Data.m_Subtype = WEAPON_LASER;
		Data.m_SwitchNumber = 0;
		Data.m_Pos = vec2(128, 128);
		World.SpawnPickup(3, Data);
		Data.m_Pos = vec2(4096, 4096);
		for(int Id = 4; Id <= 12; ++Id)
			World.SpawnPickup(Id, Data);
		World.Tick();
		EXPECT_FALSE(World.GetCharacterById(0)->GetWeaponGot(WEAPON_GRENADE));
		EXPECT_FALSE(World.GetCharacterById(0)->GetWeaponGot(WEAPON_LASER));
		if(Players > 1)
		{
			EXPECT_TRUE(World.GetCharacterById(1)->GetWeaponGot(WEAPON_GRENADE));
			EXPECT_TRUE(World.GetCharacterById(1)->GetWeaponGot(WEAPON_LASER));
		}
		if(Players > 2)
			EXPECT_FALSE(World.GetCharacterById(2)->GetWeaponGot(WEAPON_LASER));
	}
}

TEST(PredictionEntityTraversal, PickupBatchAdvancesMoversWhileNoCharactersArePresent)
{
	CPredictionCollisionMap Map;
	Map.SetGameTile(2, 2, TILE_CP);
	CLayers Layers;
	Layers.Init(&Map, false);
	CCollision Collision;
	Collision.Init(&Layers);
	CPredictionTestWorld World;
	World.Init(&Collision, World.TuningList(), nullptr);
	CPickupData Data{};
	Data.m_Type = POWERUP_WEAPON;
	Data.m_Subtype = WEAPON_GRENADE;
	Data.m_Pos = vec2(80, 80);
	World.SpawnPickup(1, Data);
	auto *pPickup = World.GetEntity(1, CGameWorld::ENTTYPE_PICKUP);
	ASSERT_NE(pPickup, nullptr);
	World.m_GameTick = 104;
	World.Tick();
	EXPECT_EQ(pPickup->m_Pos, vec2(80, 80));
	World.m_GameTick = 105;
	World.Tick();
	EXPECT_EQ(pPickup->m_Pos, vec2(80, 76));
	PopulateAreaQueryWorld(World, 1, 0);
	World.GetCharacterById(0)->m_Pos = vec2(80, 29);
	World.m_GameTick = 106;
	World.Tick();
	EXPECT_EQ(pPickup->m_Pos, vec2(80, 76));
	EXPECT_EQ(pPickup->SnapTicks(), 2);
	EXPECT_TRUE(World.GetCharacterById(0)->GetWeaponGot(WEAPON_GRENADE));
}

TEST(PredictionEntityTraversal, ExternalPickupKeepsItsPlaceBetweenTwoInternalItems)
{
	class CObserver final : public CPickup
	{
	public:
		bool m_HadWeapon = false;
		CObserver(CGameWorld &World, CPickupData &Data) :
			CPickup(&World, 2, &Data) {}
		void Tick() override
		{
			auto *pPlayer = GameWorld()->GetCharacterById(0);
			m_HadWeapon = pPlayer->GetWeaponGot(WEAPON_GRENADE);
			pPlayer->m_Pos = vec2(320, 320);
		}
	};
	CPredictionTestWorld World;
	PopulateAreaQueryWorld(World, 1, 0);
	World.m_WorldConfig.m_IsDDRace = true;
	World.m_WorldConfig.m_PredictDDRace = true;
	CPickupData Data{};
	Data.m_Type = POWERUP_WEAPON;
	Data.m_Subtype = WEAPON_GRENADE;
	Data.m_Pos = vec2(128, 128);
	World.SpawnPickup(1, Data);
	CObserver Observer(World, Data);
	World.InsertEntity(&Observer, true);
	Data.m_Type = POWERUP_ARMOR_GRENADE;
	World.SpawnPickup(3, Data);
	World.Tick();
	EXPECT_TRUE(Observer.m_HadWeapon);
	EXPECT_TRUE(World.GetCharacterById(0)->GetWeaponGot(WEAPON_GRENADE));
	EXPECT_EQ(Observer.SnapTicks(), 0);
}

TEST(PredictionEntityTraversal, SnapshotAgeFollowsCompletedPhasesAcrossCopyKeepAndAdoption)
{
	CPredictionCollisionMap Map;
	CLayers Layers;
	Layers.Init(&Map, false);
	CCollision Collision;
	Collision.Init(&Layers);
	CPredictionTestWorld Source, Fork, Adopted;
	Source.Init(&Collision, Source.TuningList(), nullptr);
	CPickupData Data{};
	Data.m_Pos = vec2(112, 80);
	Data.m_Type = POWERUP_HEALTH;
	for(int Id = 0; Id < 20; ++Id)
		Source.SpawnPickup(Id, Data);
	auto *pFirst = Source.GetEntity(0, CGameWorld::ENTTYPE_PICKUP);
	ASSERT_NE(pFirst, nullptr);
	EXPECT_EQ(pFirst->SnapTicks(), -1);
	Source.Tick();
	Source.Tick();
	EXPECT_EQ(pFirst->SnapTicks(), 1);
	Source.m_GameTick = 20000;
	EXPECT_EQ(pFirst->SnapTicks(), 1);
	ASSERT_TRUE(Fork.CopyWorldClean(&Source));
	Fork.Tick();
	EXPECT_EQ(Fork.GetEntity(0, CGameWorld::ENTTYPE_PICKUP)->SnapTicks(), 2);
	EXPECT_EQ(pFirst->SnapTicks(), 1);
	pFirst->Keep();
	Source.Tick();
	ASSERT_TRUE(Fork.CopyWorldClean(&Source));
	EXPECT_EQ(Fork.GetEntity(0, CGameWorld::ENTTYPE_PICKUP)->SnapTicks(), 1);
	EXPECT_EQ(Fork.GetEntity(1, CGameWorld::ENTTYPE_PICKUP)->SnapTicks(), 2);
	Fork.Tick();
	Adopted.AdoptCleanWorld(Fork);
	EXPECT_EQ(Adopted.GetEntity(0, CGameWorld::ENTTYPE_PICKUP)->SnapTicks(), 2);
	EXPECT_EQ(Adopted.GetEntity(1, CGameWorld::ENTTYPE_PICKUP)->SnapTicks(), 3);
	Adopted.NetObjBegin(CTeamsCore{}, 0);
	Adopted.GetEntity(1, CGameWorld::ENTTYPE_PICKUP)->Keep();
	ASSERT_TRUE(Adopted.NetObjEnd());
	EXPECT_EQ(Adopted.GetEntity(0, CGameWorld::ENTTYPE_PICKUP), nullptr);
	EXPECT_EQ(Adopted.GetEntity(1, CGameWorld::ENTTYPE_PICKUP)->SnapTicks(), 0);
	EXPECT_EQ(pFirst->SnapTicks(), 1);
}

TEST(PredictionEntityTraversal, AgeTravelsWithDetachedEntityAndNeverWrapsAtTheLimit)
{
	CPredictionTestWorld Source, Target;
	CPickupData Data{};
	Data.m_Type = POWERUP_HEALTH;
	Data.m_Pos = vec2(100, 120);
	Source.SpawnPickup(1, Data);
	Target.SpawnPickup(2, Data);
	Source.Tick();
	for(int i = 0; i < 5; ++i)
		Target.Tick();
	auto *pMoved = Source.GetEntity(1, CGameWorld::ENTTYPE_PICKUP);
	auto *pOld = Target.GetEntity(2, CGameWorld::ENTTYPE_PICKUP);
	ASSERT_NE(pMoved, nullptr);
	ASSERT_NE(pOld, nullptr);
	Source.RemoveEntity(pMoved);
	Source.Tick();
	EXPECT_EQ(pMoved->SnapTicks(), 0);
	Target.InsertEntity(pMoved);
	EXPECT_EQ(pMoved->SnapTicks(), 0);
	EXPECT_EQ(pOld->SnapTicks(), 4);
	Source.SpawnPickup(3, Data);
	EXPECT_EQ(Source.GetEntity(3, CGameWorld::ENTTYPE_PICKUP)->SnapTicks(), -1);
	pOld->SetSnapTicks(std::numeric_limits<int>::max() - 1);
	Target.Tick();
	Target.Tick();
	EXPECT_EQ(pMoved->SnapTicks(), 2);
	EXPECT_EQ(pOld->SnapTicks(), std::numeric_limits<int>::max());
	Target.RemoveEntity(pOld);
	EXPECT_EQ(pOld->SnapTicks(), std::numeric_limits<int>::max());
	Target.InsertEntity(pOld, true);
	pOld->Keep();
	EXPECT_EQ(pOld->SnapTicks(), 0);
}

TEST(PredictionEntityTraversal, MixedPickupCallbacksObserveOrderAndCanLeaveDuringDeferredTick)
{
	class CObserver final : public CPickup
	{
		CEntity &m_Other;

	public:
		std::vector<int> m_vSeen;
		CObserver(CGameWorld &World, const CPickupData &Data, CEntity &Other) :
			CPickup(&World, 8, &Data), m_Other(Other) {}
		void TickDeferred() override
		{
			m_vSeen.push_back(m_Other.SnapTicks());
			m_vSeen.push_back(SnapTicks());
			GameWorld()->RemoveEntity(this);
		}
	};
	CPredictionTestWorld World;
	CPickupData Data{};
	Data.m_Type = POWERUP_HEALTH;
	Data.m_Pos = vec2(100, 120);
	World.SpawnPickup(1, Data);
	World.Tick();
	auto *pFirst = World.GetEntity(1, CGameWorld::ENTTYPE_PICKUP);
	ASSERT_NE(pFirst, nullptr);
	CObserver Observer(World, Data, *pFirst);
	World.InsertEntity(&Observer, true);
	World.Tick();
	EXPECT_EQ(Observer.SnapTicks(), 0);
	EXPECT_EQ(Observer.m_vSeen, (std::vector<int>{1, -1}));
	World.Tick();
	World.InsertEntity(&Observer);
	World.Tick();
	EXPECT_EQ(Observer.m_vSeen, (std::vector<int>{1, -1, 2, 0}));
	EXPECT_EQ(Observer.SnapTicks(), 1);
	EXPECT_EQ(pFirst->SnapTicks(), 3);
}

TEST(PredictionEntityTraversal, SpawnDuringDeferredCallbackStartsAfterTheEarlierTypeFinished)
{
	class CSpawner final : public CProbeEntity
	{
		CPickupData m_Data{};

	public:
		explicit CSpawner(CGameWorld &World) :
			CProbeEntity(&World, 7)
		{
			m_Data.m_Type = POWERUP_HEALTH;
			m_Data.m_Pos = vec2(100, 120);
		}
		void Tick() override { GameWorld()->SpawnPickup(1, m_Data); }
		void TickDeferred() override
		{
			GameWorld()->SpawnPickup(2, m_Data);
			Destroy();
		}
	};
	CPredictionTestWorld World;
	World.InsertEntity(new CSpawner(World));
	World.Tick();
	auto *pEarly = World.GetEntity(1, CGameWorld::ENTTYPE_PICKUP);
	auto *pLate = World.GetEntity(2, CGameWorld::ENTTYPE_PICKUP);
	ASSERT_NE(pEarly, nullptr);
	ASSERT_NE(pLate, nullptr);
	EXPECT_EQ(World.GetEntity(7, CGameWorld::ENTTYPE_FLAG), nullptr);
	EXPECT_EQ(pEarly->SnapTicks(), 0);
	EXPECT_EQ(pLate->SnapTicks(), -1);
	World.Tick();
	EXPECT_EQ(pEarly->SnapTicks(), 1);
	EXPECT_EQ(pLate->SnapTicks(), 0);
}

TEST(PredictionEntityCopy, CopiesDataWithoutCopyingListOrFamilyIdentity)
{
	CPredictionTestWorld World;
	CProbeEntity Source(&World, 7);
	Source.m_Pos = vec2(-2.5f, 100.0f);
	Source.m_ProximityRadius = 3.5f;
	Source.m_Number = 4;
	Source.m_Layer = LAYER_SWITCH;
	Source.SetSnapTicks(3);
	Source.SetDestroyTick(50);
	Source.SetLastRenderTick(60);
	Source.MarkForDestroy();
	CProbeEntity Copy(Source);
	EXPECT_EQ(Copy.GameWorld(), &World);
	EXPECT_EQ(Copy.ObjectType(), Source.ObjectType());
	EXPECT_EQ(Copy.GetId(), 7);
	EXPECT_EQ(Copy.m_Pos, Source.m_Pos);
	EXPECT_EQ(Copy.m_ProximityRadius, 3.5f);
	EXPECT_EQ(Copy.m_Number, 4);
	EXPECT_EQ(Copy.m_Layer, LAYER_SWITCH);
	EXPECT_EQ(Copy.SnapTicks(), 3);
	EXPECT_EQ(Copy.DestroyTick(), 50);
	EXPECT_EQ(Copy.LastRenderTick(), 60);
	EXPECT_TRUE(Copy.IsMarkedForDestroy());
	EXPECT_EQ(Copy.NextEntity(), nullptr);
	EXPECT_EQ(Copy.PreviousEntity(), nullptr);
	EXPECT_EQ(Copy.m_pParent, nullptr);
	EXPECT_EQ(Copy.m_pChild, nullptr);
}

TEST(PredictionEntityCopy, DestroyingUnregisteredHeadCopyKeepsSourceAndNeighborLinked)
{
	CPredictionTestWorld World;
	CProbeEntity Source(&World, 1), Neighbor(&World, 2);
	World.InsertEntity(&Source);
	World.InsertEntity(&Neighbor, true);
	{
		CProbeEntity Copy(Source);
		EXPECT_EQ(Copy.NextEntity(), nullptr);
	}
	EXPECT_EQ(CGameWorld::CEntityIterator(&World, CGameWorld::ENTTYPE_FLAG).Next(), &Source);
	EXPECT_EQ(Source.NextEntity(), &Neighbor);
	EXPECT_EQ(Neighbor.PreviousEntity(), &Source);
}

TEST(PredictionEntityCopy, DestroyingUnregisteredMiddleCopyKeepsBothSourceNeighbors)
{
	CPredictionTestWorld World;
	CProbeEntity Before(&World, 1), Source(&World, 2), After(&World, 3);
	World.InsertEntity(&Before);
	World.InsertEntity(&Source, true);
	World.InsertEntity(&After, true);
	{
		CProbeEntity Copy(Source);
	}
	EXPECT_EQ(Before.NextEntity(), &Source);
	EXPECT_EQ(Source.PreviousEntity(), &Before);
	EXPECT_EQ(Source.NextEntity(), &After);
	EXPECT_EQ(After.PreviousEntity(), &Source);
}

TEST(PredictionEntityCopy, DerivedMemberCopyFailureDoesNotUnlinkSource)
{
	CPredictionTestWorld World;
	CFailingEntity Source(&World, 1);
	CProbeEntity Neighbor(&World, 2);
	World.InsertEntity(&Source);
	World.InsertEntity(&Neighbor, true);
	EXPECT_THROW({ CFailingEntity Copy(Source); }, std::bad_alloc);
	EXPECT_EQ(CGameWorld::CEntityIterator(&World, CGameWorld::ENTTYPE_FLAG).Next(), &Source);
	EXPECT_EQ(Source.NextEntity(), &Neighbor);
	EXPECT_EQ(Neighbor.PreviousEntity(), &Source);
	EXPECT_EQ(Source.GetId(), 1);
}

TEST(PredictionEntityCopy, CopyDestructionDoesNotDetachSourcesFamily)
{
	CPredictionTestWorld World;
	CProbeEntity Parent(&World, 1), Child(&World, 2), Source(&World, 3);
	World.InsertEntity(&Parent);
	World.InsertEntity(&Child, true);
	World.InsertEntity(&Source, true);
	QmCopyLinks::Attach(static_cast<CEntity &>(Parent), static_cast<CEntity &>(Source));
	QmCopyLinks::Attach(static_cast<CEntity &>(Source), static_cast<CEntity &>(Child));
	{
		CProbeEntity Copy(Source);
		EXPECT_EQ(Copy.m_pParent, nullptr);
		EXPECT_EQ(Copy.m_pChild, nullptr);
	}
	EXPECT_EQ(Parent.m_pChild, &Source);
	EXPECT_EQ(Source.m_pParent, &Parent);
	EXPECT_EQ(Source.m_pChild, &Child);
	EXPECT_EQ(Child.m_pParent, &Source);
}

TEST(PredictionEntityCopy, CopyCanBeRegisteredInAnotherWorldWithoutChangingSource)
{
	CPredictionTestWorld SourceWorld, CopyWorld;
	CProbeEntity Source(&SourceWorld, 1), Neighbor(&SourceWorld, 2);
	SourceWorld.InsertEntity(&Source);
	SourceWorld.InsertEntity(&Neighbor, true);
	{
		CProbeEntity Copy(Source);
		CopyWorld.InsertEntity(&Copy);
		EXPECT_EQ(Copy.GameWorld(), &CopyWorld);
		EXPECT_EQ(CGameWorld::CEntityIterator(&CopyWorld, CGameWorld::ENTTYPE_FLAG).Next(), &Copy);
		EXPECT_EQ(Source.NextEntity(), &Neighbor);
	}
	EXPECT_EQ(CGameWorld::CEntityIterator(&CopyWorld, CGameWorld::ENTTYPE_FLAG).Next(), nullptr);
	EXPECT_EQ(CGameWorld::CEntityIterator(&SourceWorld, CGameWorld::ENTTYPE_FLAG).Next(), &Source);
	EXPECT_EQ(Neighbor.PreviousEntity(), &Source);
}
