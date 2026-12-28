#include <engine/shared/config.h>

#include <game/client/pickup_data.h>
#include <game/client/prediction/copy_links.h>
#include <game/client/prediction/entities/pickup.h>
#include <game/client/prediction/entities/practice_light.h>
#include <game/client/prediction/entity.h>
#include <game/collision.h>
#include <game/mapitems.h>

#include <gtest/gtest.h>
#include <test/support/prediction_world.h>

#include <cmath>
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
		CNetObj_Character Data{};
		Data.m_HookedPlayer = -1;
		Data.m_Weapon = WEAPON_HAMMER;
		Data.m_Health = 10;
		for(int Id = 0; Id < Count; ++Id)
		{
			Data.m_X = Id < 2 ? 128 : 512 + 4 * Id;
			Data.m_Y = Id < 2 ? 127 + 2 * Id : 512;
			auto *pChar = new CCharacter(&World, Id, &Data);
			// 保持查询坐标不动，避免引入对实际地图移动和预测输入的依赖。
			pChar->m_PredictedDead = true;
			World.InsertEntity(pChar, true);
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

TEST(PredictionEntityTraversal, ExplosionReusesExactDistanceAndStopsAfterFirstEligibleHit)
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

TEST(PredictionEntityCopy, CopiesDataWithoutCopyingListOrFamilyIdentity)
{
	CPredictionTestWorld World;
	CProbeEntity Source(&World, 7);
	Source.m_Pos = vec2(-2.5f, 100.0f);
	Source.m_ProximityRadius = 3.5f;
	Source.m_Number = 4;
	Source.m_Layer = LAYER_SWITCH;
	Source.m_SnapTicks = 3;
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
	EXPECT_EQ(Copy.m_SnapTicks, 3);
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
