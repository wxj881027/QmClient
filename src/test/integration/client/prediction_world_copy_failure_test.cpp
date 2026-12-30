#include <engine/shared/config.h>

#include <game/client/laser_data.h>
#include <game/client/pickup_data.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/entities/pickup.h>
#include <game/client/prediction/entities/plasma.h>
#include <game/client/prediction/input_step.h>
#include <game/client/prediction/render_frame.h>
#include <game/collision.h>
#include <game/layers.h>
#include <game/mapitems.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>
#include <test/support/prediction_collision_map.h>
#include <test/support/prediction_world.h>

namespace
{
	CPickup *AddPickup(CGameWorld &World, int Id)
	{
		CPickupData Data{};
		Data.m_Pos = vec2(10, 20);
		Data.m_Type = POWERUP_HEALTH;
		auto *pPickup = new CPickup(&World, Id, &Data);
		World.InsertEntity(pPickup, true);
		return pPickup;
	}

	CCharacter *AddCharacter(CGameWorld &World, int Id)
	{
		CNetObj_Character Input{};
		Input.m_HookedPlayer = -1;
		Input.m_Weapon = WEAPON_HAMMER;
		Input.m_Emote = EMOTE_NORMAL;
		auto *pCharacter = new CCharacter(&World, Id, &Input);
		World.InsertEntity(pCharacter);
		return pCharacter;
	}

	struct CScenario
	{
		CPredictionTestWorld Source, SourceOldCopy, OldParent, Destination, DestinationChild;
		CPickup *m_pSource = nullptr;
		CPickup *m_pSecondSource = nullptr;
		CEntity *m_pSourceOldCopy = nullptr;
		CEntity *m_pDestination = nullptr;
		CEntity *m_pDestinationChild = nullptr;
		CCharacter *m_apCharacters[2]{};

		bool Prepare()
		{
			m_pSource = AddPickup(Source, 1);
			m_pSecondSource = AddPickup(Source, 2);
			m_apCharacters[0] = AddCharacter(Source, 0);
			m_apCharacters[1] = AddCharacter(Source, 1);
			Source.m_GameTick = 200;
			Source.EditSwitchers().resize(2);
			Source.EditSwitchers()[1].m_aStatus[0] = true;
			Source.m_PredictedEvents.Append({NETEVENTTYPE_SOUNDWORLD, vec2(10, 20), 11, 200, 3});
			AddPickup(OldParent, 91);
			OldParent.m_PredictedEvents.Append({NETEVENTTYPE_EXPLOSION, vec2(30, 40), 91, 100});
			OldParent.m_PredictedEvents.Process(OldParent.m_PredictedEvents.Entries().front().m_Tick, SERVER_TICK_SPEED, [](const auto &) { return true; });
			if(!SourceOldCopy.CopyWorld(&Source) || !Destination.CopyWorld(&OldParent) || !DestinationChild.CopyWorld(&Destination))
				return false;
			m_pSourceOldCopy = CGameWorld::CEntityIterator(&SourceOldCopy, CGameWorld::ENTTYPE_PICKUP).Next();
			m_pDestination = CGameWorld::CEntityIterator(&Destination, CGameWorld::ENTTYPE_PICKUP).Next();
			m_pDestinationChild = CGameWorld::CEntityIterator(&DestinationChild, CGameWorld::ENTTYPE_PICKUP).Next();
			return m_pSourceOldCopy && m_pDestination && m_pDestinationChild;
		}

		void ExpectUnchanged()
		{
			EXPECT_EQ(Source.m_pChild, &SourceOldCopy);
			EXPECT_EQ(SourceOldCopy.m_pParent, &Source);
			EXPECT_TRUE(SourceOldCopy.m_IsValidCopy);
			EXPECT_EQ(m_pSource->m_pChild, m_pSourceOldCopy);
			EXPECT_EQ(m_pSourceOldCopy->m_pParent, m_pSource);
			ASSERT_NE(m_pSecondSource->m_pChild, nullptr);
			EXPECT_EQ(m_pSecondSource->m_pChild->m_pParent, m_pSecondSource);
			EXPECT_EQ(OldParent.m_pChild, &Destination);
			EXPECT_EQ(Destination.m_pParent, &OldParent);
			EXPECT_EQ(Destination.m_pChild, &DestinationChild);
			EXPECT_EQ(DestinationChild.m_pParent, &Destination);
			EXPECT_TRUE(Destination.m_IsValidCopy);
			EXPECT_TRUE(DestinationChild.m_IsValidCopy);
			EXPECT_EQ(CGameWorld::CEntityIterator(&Destination, CGameWorld::ENTTYPE_PICKUP).Next(), m_pDestination);
			EXPECT_EQ(m_pDestination->m_pChild, m_pDestinationChild);
			EXPECT_EQ(m_pDestinationChild->m_pParent, m_pDestination);
			EXPECT_EQ(Destination.m_GameTick, 100);
			ASSERT_EQ(Destination.m_PredictedEvents.Entries().size(), 1u);
			EXPECT_EQ(Destination.m_PredictedEvents.Entries()[0].m_Id, 91);
			EXPECT_TRUE(Destination.m_PredictedEvents.Entries()[0].m_Handled);
			for(int Id = 0; Id < 2; Id++)
			{
				EXPECT_EQ(Source.GetCharacterById(Id), m_apCharacters[Id]);
				EXPECT_EQ(Source.m_Core.m_apCharacters[Id], m_apCharacters[Id]->Core());
				EXPECT_EQ(m_apCharacters[Id]->GameWorld(), &Source);
				EXPECT_EQ(Destination.GetCharacterById(Id), nullptr);
			}
		}
	};

	bool FailCopy(CGameWorld &Destination, CGameWorld &Source, std::size_t BeforeFailure, bool Clean = false)
	{
		bool Result;
		bool Triggered;
		{
			CPredictionAllocationFailure Failure(BeforeFailure);
			Result = Clean ? Destination.CopyWorldClean(&Source) : Destination.CopyWorld(&Source);
			Triggered = Failure.Triggered();
		}
		EXPECT_TRUE(Triggered);
		return Result;
	}
}

TEST(PredictionWorldCopyFailure, SwitcherAllocationFailurePreservesBothWorldsAndExistingCopies)
{
	CScenario State;
	ASSERT_TRUE(State.Prepare());
	EXPECT_FALSE(FailCopy(State.Destination, State.Source, 0));
	State.ExpectUnchanged();
	ASSERT_EQ(State.Source.Switchers().size(), 2u);
	EXPECT_TRUE(State.Source.Switchers()[1].m_aStatus[0]);
}

TEST(PredictionWorldCopyFailure, EventAllocationFailurePreservesOldHistoryAndLinks)
{
	CScenario State;
	ASSERT_TRUE(State.Prepare());
	State.Source.EditSwitchers().clear();
	// 目的世界已有一条事件，增至两条以实际触发准备阶段扩容。
	State.Source.m_PredictedEvents.Append({NETEVENTTYPE_EXPLOSION, vec2(24, 16), 12, 201});
	EXPECT_FALSE(FailCopy(State.Destination, State.Source, 0));
	State.ExpectUnchanged();
	ASSERT_EQ(State.Source.m_PredictedEvents.Entries().size(), 2u);
	EXPECT_EQ(State.Source.m_PredictedEvents.Entries()[0].m_Id, 11);
}

TEST(PredictionWorldCopyFailure, FirstEntityAllocationFailureIsReportedWithoutNullWrite)
{
	CScenario State;
	ASSERT_TRUE(State.Prepare());
	State.Source.EditSwitchers().clear();
	State.Source.m_PredictedEvents.Clear();
	EXPECT_FALSE(FailCopy(State.Destination, State.Source, 0));
	State.ExpectUnchanged();
}

TEST(PredictionWorldCopyFailure, LaterEntityFailureReclaimsCandidateWithoutDetachingSourceCopy)
{
	CScenario State;
	ASSERT_TRUE(State.Prepare());
	State.Source.EditSwitchers().clear();
	State.Source.m_PredictedEvents.Clear();
	EXPECT_FALSE(FailCopy(State.Destination, State.Source, 1));
	State.ExpectUnchanged();
}

TEST(PredictionWorldCopyFailure, CleanCopyFailurePreservesDestinationParentAndChild)
{
	CScenario State;
	ASSERT_TRUE(State.Prepare());
	State.Source.EditSwitchers().clear();
	State.Source.m_PredictedEvents.Clear();
	EXPECT_FALSE(FailCopy(State.Destination, State.Source, 1, true));
	State.ExpectUnchanged();
}

TEST(PredictionWorldCopyFailure, ASubsequentCopyCanCommitAfterFailedPreparation)
{
	CScenario State;
	ASSERT_TRUE(State.Prepare());
	EXPECT_FALSE(FailCopy(State.Destination, State.Source, 0));
	State.ExpectUnchanged();
	ASSERT_TRUE(State.Destination.CopyWorld(&State.Source));
	auto *pNew = CGameWorld::CEntityIterator(&State.Destination, CGameWorld::ENTTYPE_PICKUP).Next();
	ASSERT_NE(pNew, nullptr);
	EXPECT_EQ(pNew->GetId(), 1);
	EXPECT_EQ(pNew->m_pParent, State.m_pSource);
	EXPECT_EQ(State.m_pSource->m_pChild, pNew);
	EXPECT_EQ(State.SourceOldCopy.m_pParent, nullptr);
	EXPECT_FALSE(State.SourceOldCopy.m_IsValidCopy);
	EXPECT_EQ(State.OldParent.m_pChild, nullptr);
	EXPECT_EQ(State.DestinationChild.m_pParent, nullptr);
	EXPECT_FALSE(State.DestinationChild.m_IsValidCopy);
	EXPECT_EQ(State.Destination.m_GameTick, 200);
}

TEST(PredictionWorldCopyFailure, EveryPreparationAllocationCanFailWithoutPublishingPartialState)
{
	int Failures = 0;
	bool Completed = false;
	for(std::size_t BeforeFailure = 0; BeforeFailure < 64; BeforeFailure++)
	{
		SCOPED_TRACE(BeforeFailure);
		CScenario State;
		ASSERT_TRUE(State.Prepare());
		// 目的世界已经持有一个可复用拾取物槽和一条事件。扩大来源以覆盖这两类新增分配。
		AddPickup(State.Source, 3);
		State.Source.m_PredictedEvents.Append({NETEVENTTYPE_EXPLOSION, vec2(24, 16), 12, 201});
		bool Result;
		bool Triggered;
		{
			CPredictionAllocationFailure Failure(BeforeFailure);
			Result = State.Destination.CopyWorld(&State.Source);
			Triggered = Failure.Triggered();
		}
		if(!Triggered)
		{
			EXPECT_TRUE(Result);
			Completed = true;
			break;
		}
		++Failures;
		EXPECT_FALSE(Result);
		State.ExpectUnchanged();
	}
	EXPECT_TRUE(Completed);
	EXPECT_GE(Failures, 6);
}

TEST(PredictionWorldCopyFailure, CleanCopyKeepsEventHistoryAndSwitchersWithoutParentLinks)
{
	CScenario State;
	ASSERT_TRUE(State.Prepare());
	ASSERT_TRUE(State.Destination.CopyWorldClean(&State.Source));
	ASSERT_EQ(State.Destination.m_PredictedEvents.Entries().size(), 1u);
	EXPECT_EQ(State.Destination.m_PredictedEvents.Entries()[0].m_Id, 11);
	EXPECT_EQ(State.Destination.m_PredictedEvents.Entries()[0].m_ExtraInfo, 3);
	EXPECT_FALSE(State.Destination.m_PredictedEvents.Entries()[0].m_Handled);
	ASSERT_EQ(State.Destination.Switchers().size(), 2u);
	EXPECT_TRUE(State.Destination.Switchers()[1].m_aStatus[0]);
	EXPECT_EQ(State.Destination.m_pParent, nullptr);
	EXPECT_EQ(State.Source.m_pChild, &State.SourceOldCopy);
	EXPECT_EQ(State.Source.GetCharacterById(0), State.m_apCharacters[0]);
	ASSERT_NE(State.Destination.GetCharacterById(0), nullptr);
	EXPECT_EQ(State.Destination.GetCharacterById(0)->GameWorld(), &State.Destination);
	EXPECT_EQ(State.Destination.m_Core.m_apCharacters[0], State.Destination.GetCharacterById(0)->Core());
}

TEST(PredictionWorldCopyFailure, EqualSizeReplacementReusesStorageAndDetachesOldFamily)
{
	CPredictionTestWorld First, Second, Destination, Child;
	auto *pFirst = AddPickup(First, 1);
	auto *pSecond = AddPickup(Second, 2);
	AddCharacter(First, 3);
	AddCharacter(Second, 4);
	First.EditSwitchers().resize(2);
	Second.EditSwitchers().resize(2);
	Second.EditSwitchers()[1].m_aStatus[0] = true;
	First.m_PredictedEvents.Append({NETEVENTTYPE_SOUNDWORLD, vec2(10, 20), 1, 100, 3});
	Second.m_PredictedEvents.Append({NETEVENTTYPE_EXPLOSION, vec2(30, 40), 2, 200});
	ASSERT_TRUE(Destination.CopyWorld(&First));
	ASSERT_TRUE(Child.CopyWorld(&Destination));
	auto *pChild = Child.GetEntity(1, CGameWorld::ENTTYPE_PICKUP);
	ASSERT_NE(pChild, nullptr);
	const void *pStorage = Destination.GetEntity(1, CGameWorld::ENTTYPE_PICKUP);
	ASSERT_NE(pStorage, nullptr);
	bool Result, Triggered;
	{
		CPredictionAllocationFailure Failure;
		Result = Destination.CopyWorld(&Second);
		Triggered = Failure.Triggered();
	}
	ASSERT_TRUE(Result);
	EXPECT_FALSE(Triggered);
	auto *pCurrent = Destination.GetEntity(2, CGameWorld::ENTTYPE_PICKUP);
	ASSERT_NE(pCurrent, nullptr);
	EXPECT_EQ(static_cast<const void *>(pCurrent), pStorage);
	EXPECT_EQ(pChild->m_pParent, nullptr);
	EXPECT_EQ(pFirst->m_pChild, nullptr);
	EXPECT_EQ(pFirst->DestroyTick(), -1);
	EXPECT_EQ(pSecond->m_pChild, pCurrent);
	EXPECT_EQ(pCurrent->m_pParent, pSecond);
	EXPECT_EQ(Destination.GetEntity(1, CGameWorld::ENTTYPE_PICKUP), nullptr);
	EXPECT_EQ(Destination.GetCharacterById(3), nullptr);
	EXPECT_NE(Destination.GetCharacterById(4), nullptr);
	ASSERT_EQ(Destination.Switchers().size(), 2u);
	EXPECT_TRUE(Destination.Switchers()[1].m_aStatus[0]);
	ASSERT_EQ(Destination.m_PredictedEvents.Entries().size(), 1u);
	EXPECT_EQ(Destination.m_PredictedEvents.Entries().front().m_Id, 2);
}

TEST(PredictionWorldCopyFailure, ExtraPredictionReservesOnlyTheRequestedCharacter)
{
	CPredictionTestWorld Source, Extra;
	for(int Id = 0; Id < 32; ++Id)
		AddCharacter(Source, Id);
	bool Result, Triggered;
	{
		CPredictionAllocationFailure Failure(1);
		Result = Extra.CopyWorldCleanForClient(Source, 21);
		Triggered = Failure.Triggered();
	}
	ASSERT_TRUE(Result);
	EXPECT_FALSE(Triggered);
	ASSERT_NE(Extra.GetCharacterById(21), nullptr);
	EXPECT_EQ(Extra.GetCharacterById(21)->NextEntity(), nullptr);
	EXPECT_EQ(Extra.GetCharacterById(0), nullptr);
	EXPECT_EQ(Extra.GetCharacterById(31), nullptr);
	EXPECT_NE(Source.GetCharacterById(31), nullptr);
}

TEST(PredictionWorldCopyFailure, FilteredRestoreKeepsOnlyLocalHookOwnershipAndRebindsMissingTargets)
{
	CPredictionTestWorld Source, Extra, Child;
	auto *pFirst = AddCharacter(Source, 1);
	auto *pMain = AddCharacter(Source, 2);
	auto *pThird = AddCharacter(Source, 3);
	EditCharacterCore(pFirst, [](CCharacterCore &Core) { Core.SetHookedPlayer(2); });
	EditCharacterCore(pMain, [](CCharacterCore &Core) { Core.SetHookedPlayer(3); });
	EditCharacterCore(pThird, [](CCharacterCore &Core) { Core.SetHookedPlayer(1); });
	ASSERT_TRUE(pMain->Core()->m_AttachedPlayers.contains(1));
	ASSERT_TRUE(pThird->Core()->m_AttachedPlayers.contains(2));
	ASSERT_TRUE(Extra.CopyWorldCleanForClient(Source, 1));
	auto *pSlot = Extra.GetCharacterById(1);
	ASSERT_NE(pSlot, nullptr);
	EXPECT_TRUE(pSlot->Core()->m_AttachedPlayers.empty());
	ASSERT_TRUE(Child.CopyWorld(&Extra));

	bool Copied, Allocated;
	{
		CPredictionAllocationFailure Failure;
		Copied = Extra.CopyWorldCleanForClient(Source, 2);
		Allocated = Failure.Triggered();
	}
	ASSERT_TRUE(Copied);
	EXPECT_FALSE(Allocated);
	ASSERT_EQ(Extra.GetCharacterById(2), pSlot);
	EXPECT_EQ(Extra.GetCharacterById(1), nullptr);
	EXPECT_EQ(Extra.m_Core.m_apCharacters[1], nullptr);
	EXPECT_EQ(Extra.m_Core.m_apCharacters[2], pSlot->Core());
	EXPECT_EQ(Child.GetCharacterById(1)->m_pParent, nullptr);
	EXPECT_EQ(pSlot->m_pChild, nullptr);
	EXPECT_EQ(pSlot->NextEntity(), nullptr);
	EXPECT_TRUE(pSlot->Core()->m_AttachedPlayers.empty());
	EXPECT_EQ(pSlot->Core()->HookedPlayer(), 3);
	auto *pTarget = AddCharacter(Extra, 3);
	EXPECT_TRUE(pTarget->Core()->m_AttachedPlayers.contains(2));
	pSlot->ReleaseHook();
	EXPECT_TRUE(pTarget->Core()->m_AttachedPlayers.empty());
	EXPECT_TRUE(pMain->Core()->m_AttachedPlayers.contains(1));
	EXPECT_TRUE(pThird->Core()->m_AttachedPlayers.contains(2));
}

TEST(PredictionWorldCopyFailure, FilteredRestoreUsesOnlyTheSelectedCharactersSnapshotMark)
{
	CPredictionTestWorld Source, Extra;
	CNetObj_Character Data{};
	Data.m_HookedPlayer = -1;
	Data.m_Weapon = WEAPON_HAMMER;
	for(int Id = 0; Id < 12; ++Id)
		Source.NetCharAdd(Id, &Data, nullptr, 0, false, true);
	ASSERT_TRUE(Extra.CopyWorldClean(&Source));
	auto *pFirst = Extra.GetCharacterById(11);
	ASSERT_NE(pFirst, nullptr);
	Source.NetObjBegin(CTeamsCore{}, 3);
	Source.GetCharacterById(3)->Keep();
	ASSERT_TRUE(Extra.CopyWorldCleanForClient(Source, 3));
	ASSERT_TRUE(Extra.NetObjEnd());
	ASSERT_EQ(Extra.GetCharacterById(3), pFirst);
	EXPECT_EQ(Extra.GetCharacterById(3)->NextEntity(), nullptr);
	EXPECT_EQ(Extra.GetCharacterById(11), nullptr);
	EXPECT_EQ(Extra.m_Core.m_apCharacters[11], nullptr);

	ASSERT_TRUE(Extra.CopyWorldCleanForClient(Source, 6));
	ASSERT_NE(Extra.GetCharacterById(6), nullptr);
	ASSERT_TRUE(Extra.NetObjEnd());
	EXPECT_EQ(Extra.GetCharacterById(6), nullptr);
	EXPECT_TRUE(Extra.CharacterIds().empty());
	EXPECT_NE(Source.GetCharacterById(6), nullptr);
	ASSERT_TRUE(Source.NetObjEnd());
	ASSERT_TRUE(Extra.CopyWorldCleanForClient(Source, 3));
	EXPECT_NE(Extra.GetCharacterById(3), nullptr);
	ASSERT_TRUE(Extra.CopyWorldCleanForClient(Source, -1));
	EXPECT_TRUE(Extra.CharacterIds().empty());
}

TEST(PredictionWorldCopyFailure, DestroyedSlotsAreReusableAfterParentAndChildLinksHaveBeenCleared)
{
	CPredictionTestWorld Source, Destination, Child;
	auto *pOriginal = AddPickup(Source, 3);
	AddCharacter(Source, 9);
	ASSERT_TRUE(Destination.CopyWorld(&Source));
	ASSERT_TRUE(Child.CopyWorld(&Destination));
	auto *pPickup = Destination.GetEntity(3, CGameWorld::ENTTYPE_PICKUP);
	auto *pCharacter = Destination.GetCharacterById(9);
	ASSERT_NE(pPickup, nullptr);
	ASSERT_NE(pCharacter, nullptr);
	const void *pPickupStorage = pPickup;
	const void *pCharacterStorage = pCharacter;
	Destination.m_GameTick = 123;
	pPickup->Destroy();
	pCharacter->Destroy();
	EXPECT_EQ(pOriginal->DestroyTick(), 123);
	EXPECT_EQ(pOriginal->m_pChild, nullptr);
	EXPECT_EQ(Destination.GetCharacterById(9), nullptr);
	EXPECT_EQ(Destination.m_Core.m_apCharacters[9], nullptr);
	ASSERT_NE(Child.GetCharacterById(9), nullptr);
	EXPECT_EQ(Child.GetCharacterById(9)->m_pParent, nullptr);
	bool Result, Allocated;
	{
		CPredictionAllocationFailure Failure;
		Result = Destination.CopyWorld(&Source);
		Allocated = Failure.Triggered();
	}
	ASSERT_TRUE(Result);
	EXPECT_FALSE(Allocated);
	EXPECT_EQ(static_cast<const void *>(Destination.GetEntity(3, CGameWorld::ENTTYPE_PICKUP)), pPickupStorage);
	ASSERT_NE(Destination.GetCharacterById(9), nullptr);
	EXPECT_EQ(static_cast<const void *>(Destination.GetCharacterById(9)), pCharacterStorage);
	EXPECT_EQ(Destination.m_Core.m_apCharacters[9], Destination.GetCharacterById(9)->Core());
	EXPECT_EQ(Child.GetCharacterById(9)->m_pParent, nullptr);
	EXPECT_EQ(pOriginal->m_pChild, Destination.GetEntity(3, CGameWorld::ENTTYPE_PICKUP));
}

TEST(PredictionWorldCopyFailure, FailedEventSyncLeavesRenderTimesPendingForRetry)
{
	CPredictionTestWorld Snapshot, Regular;
	auto *pSource = AddPickup(Snapshot, 8);
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(Snapshot));
	auto *pCopy = Regular.GetEntity(8, CGameWorld::ENTTYPE_PICKUP);
	ASSERT_NE(pCopy, nullptr);
	pSource->SetLastRenderTick(97);
	Regular.m_PredictedEvents.Append({NETEVENTTYPE_EXPLOSION, vec2(24, 16), 12, Regular.GameTick()});
	Regular.m_PredictedEvents.Process(Regular.m_PredictedEvents.Entries().front().m_Tick, SERVER_TICK_SPEED, [](const auto &) { return true; });
	bool Result, Failed;
	{
		CPredictionAllocationFailure Failure;
		Result = Regular.TryResumePrediction(Snapshot, SERVER_TICK_SPEED);
		Failed = Failure.Triggered();
	}
	ASSERT_TRUE(Failed);
	EXPECT_FALSE(Result);
	EXPECT_EQ(pCopy->LastRenderTick(), -1);
	ASSERT_TRUE(Regular.TryResumePrediction(Snapshot, SERVER_TICK_SPEED));
	EXPECT_EQ(pCopy->LastRenderTick(), 97);
}

TEST(PredictionWorldCopyFailure, MissingTypeCannotConsumeSpareSnapshotSlotsAndClearReleasesThem)
{
	CPredictionTestWorld World, ActorSource, PickupSource;
	AddCharacter(ActorSource, 4);
	AddPickup(PickupSource, 12);
	World.m_WorldConfig.m_PredictWeapons = true;
	CPickupData Data{};
	Data.m_Pos = vec2(14, 33);
	Data.m_Type = POWERUP_HEALTH;
	World.NetObjBegin(CTeamsCore{}, 0);
	World.NetObjAdd(11, Data);
	ASSERT_TRUE(World.NetObjEnd());
	auto *pPrevious = World.GetEntity(11, CGameWorld::ENTTYPE_PICKUP);
	ASSERT_NE(pPrevious, nullptr);
	const void *pStorage = pPrevious;
	pPrevious->SetLastRenderTick(333);
	World.NetObjBegin(CTeamsCore{}, 0);
	ASSERT_TRUE(World.NetObjEnd());
	EXPECT_EQ(World.GetEntity(11, CGameWorld::ENTTYPE_PICKUP), nullptr);
	EXPECT_FALSE(FailCopy(World, ActorSource, 0));
	World.NetObjBegin(CTeamsCore{}, 0);
	bool Allocated;
	{
		CPredictionAllocationFailure Failure;
		World.NetObjAdd(12, Data);
		Allocated = Failure.Triggered();
	}
	EXPECT_FALSE(Allocated);
	ASSERT_TRUE(World.NetObjEnd());
	auto *pCurrent = World.GetEntity(12, CGameWorld::ENTTYPE_PICKUP);
	ASSERT_NE(pCurrent, nullptr);
	EXPECT_EQ(static_cast<const void *>(pCurrent), pStorage);
	EXPECT_EQ(pCurrent->LastRenderTick(), -1);
	pCurrent->Destroy();
	World.Clear();
	EXPECT_FALSE(FailCopy(World, PickupSource, 0));
}

TEST(PredictionWorldCopyFailure, PartialGrowthDoesNotBorrowSpareStorageBeforeCommit)
{
	CPredictionTestWorld Small, Large, Destination;
	AddPickup(Small, 4);
	for(int Id = 0; Id < 3; ++Id)
		AddPickup(Large, Id);
	ASSERT_TRUE(Destination.CopyWorldClean(&Small));
	auto *pCurrent = Destination.GetEntity(4, CGameWorld::ENTTYPE_PICKUP);
	ASSERT_NE(pCurrent, nullptr);
	pCurrent->Destroy();
	EXPECT_FALSE(FailCopy(Destination, Large, 1));
	EXPECT_EQ(Destination.GetEntity(0, CGameWorld::ENTTYPE_PICKUP), nullptr);
	bool Result, Allocated;
	{
		CPredictionAllocationFailure Failure;
		Result = Destination.CopyWorldClean(&Small);
		Allocated = Failure.Triggered();
	}
	EXPECT_TRUE(Result);
	EXPECT_FALSE(Allocated);
	EXPECT_NE(Destination.GetEntity(4, CGameWorld::ENTTYPE_PICKUP), nullptr);
}

TEST(PredictionWorldCopyFailure, DuplicateClientFilterOnlyReservesEntitiesThatSurviveTheOldRemovalOrder)
{
	CPredictionTestWorld Source, Extra;
	AddCharacter(Source, 1)->m_Pos = vec2(11, 0);
	AddCharacter(Source, 1)->m_Pos = vec2(22, 0);
	AddCharacter(Source, 2);
	bool Result, AllocatedExtra;
	{
		CPredictionAllocationFailure Failure(2);
		Result = Extra.CopyWorldCleanForClient(Source, 2);
		AllocatedExtra = Failure.Triggered();
	}
	ASSERT_TRUE(Result);
	EXPECT_FALSE(AllocatedExtra);
	ASSERT_NE(Extra.GetCharacterById(2), nullptr);
	EXPECT_EQ(Extra.GetCharacterById(1), nullptr);
	auto *pDuplicate = Extra.GetEntity(1, CGameWorld::ENTTYPE_CHARACTER);
	ASSERT_NE(pDuplicate, nullptr);
	EXPECT_EQ(pDuplicate->m_Pos, vec2(11, 0));
}

TEST(PredictionWorldCopyFailure, EqualBatchesKeepSlotOrderAndRebindHooksTeamsAndSnapshotLinks)
{
	CPredictionTestWorld First, Second, Current, Child;
	constexpr int Count = 20;
	for(int Id = 0; Id < Count; ++Id)
	{
		AddPickup(First, Id);
		AddPickup(Second, 512 + Id)->m_Pos.x = 40.0f + Id;
		AddCharacter(First, Id);
		AddCharacter(Second, Count + Id);
	}
	ASSERT_TRUE(Current.CopyWorld(&First));
	ASSERT_TRUE(Child.CopyWorldKeepingEvents(Current));
	const void *apPreviousPickups[Count];
	const void *apPreviousCharacters[Count];
	for(int Id = 0; Id < Count; ++Id)
	{
		apPreviousPickups[Id] = Current.GetEntity(Id, CGameWorld::ENTTYPE_PICKUP);
		apPreviousCharacters[Id] = Current.GetCharacterById(Id);
	}
	EditCharacterCore(Second.GetCharacterById(Count), [](CCharacterCore &Core) { Core.SetHookedPlayer(Count + 1); });
	Second.Teams()->Team(Count + 1, 3);
	Second.GetCharacterById(Count + 2)->SetSolo(true);
	bool Success, Allocated;
	{
		CPredictionAllocationFailure Failure;
		Success = Current.CopyWorldKeepingEvents(Second);
		Allocated = Failure.Triggered();
	}
	ASSERT_TRUE(Success);
	EXPECT_FALSE(Allocated);
	EXPECT_EQ(First.m_pChild, nullptr);
	EXPECT_EQ(Child.m_pParent, nullptr);
	EXPECT_EQ(Second.m_pChild, &Current);
	for(int Id = 0; Id < Count; ++Id)
	{
		auto *pNew = Current.GetEntity(512 + Id, CGameWorld::ENTTYPE_PICKUP);
		ASSERT_NE(pNew, nullptr);
		EXPECT_EQ(static_cast<const void *>(pNew), apPreviousPickups[Id]);
		auto *pNewCharacter = Current.GetCharacterById(Count + Id);
		ASSERT_NE(pNewCharacter, nullptr);
		EXPECT_EQ(static_cast<const void *>(pNewCharacter), apPreviousCharacters[Id]);
		EXPECT_EQ(Current.m_Core.m_apCharacters[Count + Id], pNewCharacter->Core());
		EXPECT_EQ(Current.GetEntity(Id, CGameWorld::ENTTYPE_PICKUP), nullptr);
		EXPECT_EQ(Current.GetCharacterById(Id), nullptr);
		EXPECT_EQ(Current.m_Core.m_apCharacters[Id], nullptr);
		EXPECT_EQ(pNew->m_Pos.x, 40.0f + Id);
		ASSERT_NE(pNew->m_pParent, nullptr);
		EXPECT_EQ(pNew->m_pParent, Second.GetEntity(512 + Id, CGameWorld::ENTTYPE_PICKUP));
		EXPECT_EQ(pNew->m_pParent->m_pChild, pNew);
		EXPECT_EQ(First.GetEntity(Id, CGameWorld::ENTTYPE_PICKUP)->m_pChild, nullptr);
		EXPECT_EQ(Child.GetEntity(Id, CGameWorld::ENTTYPE_PICKUP)->m_pParent, nullptr);
	}
	EXPECT_EQ(Current.GetCharacterById(Count + 1)->Team(), 3);
	EXPECT_TRUE(Current.Teams()->GetSolo(Count + 2));
	Current.GetCharacterById(Count + 2)->SetSolo(false);
	EXPECT_TRUE(Second.Teams()->GetSolo(Count + 2));
	EXPECT_TRUE(Current.GetCharacterById(Count + 1)->Core()->m_AttachedPlayers.contains(Count));
	Current.GetCharacterById(Count)->ReleaseHook();
	EXPECT_FALSE(Current.GetCharacterById(Count + 1)->Core()->m_AttachedPlayers.contains(Count));
	EXPECT_TRUE(Second.GetCharacterById(Count + 1)->Core()->m_AttachedPlayers.contains(Count));
}

TEST(PredictionWorldCopyFailure, RegularSamplesStayPublishedUntilTheForkIsComplete)
{
	CPredictionTestWorld Source, Preview;
	CPlayerPredictions Predictions;
	constexpr int Last = MAX_CLIENTS - 1;
	auto *pFirst = AddCharacter(Source, 0);
	auto *pLast = AddCharacter(Source, Last);
	Source.m_GameTick = 100;
	EditCharacterCore(pFirst, [](CCharacterCore &Core) { Core.m_Pos = vec2(110, 220); });
	EditCharacterCore(pLast, [](CCharacterCore &Core) {
		Core.m_Pos = vec2(330, 440);
		Core.m_FreezeEnd = 140;
	});
	const auto Collect = [&](CPlayerPredictions::CRegularBatch &Batch) {
		Source.VisitCharacters([&](int Id, const CCharacter &Actor) { Batch.Capture(Id, *Actor.Core()); });
	};
	{
		CPlayerPredictions::CRegularBatch Unfinished(Predictions);
		Collect(Unfinished);
		bool Forked, Failed;
		{
			CPredictionAllocationFailure Failure;
			Forked = QmFinishRegularPredictionTick(Source, Preview, 100, [](int) {});
			Failed = Failure.Triggered();
		}
		ASSERT_TRUE(Failed);
		ASSERT_FALSE(Forked);
	}
	EXPECT_EQ(Predictions.Regular(0).m_Pos, vec2(0, 0));
	EXPECT_EQ(Predictions.Regular(Last).m_FreezeEnd, 0);

	CPlayerPredictions::CRegularBatch Retry(Predictions);
	Collect(Retry);
	ASSERT_TRUE(QmFinishRegularPredictionTick(Source, Preview, 100, [](int) {}));
	Retry.Publish();
	EXPECT_EQ(Predictions.Regular(0).m_Pos, vec2(110, 220));
	EXPECT_EQ(Predictions.Regular(Last).m_FreezeEnd, 140);

	// 后续稀疏批次只切换写入过的槽位，重复写同一角色以最后一次为准。
	CCharacterCore Next{};
	Next.m_Pos = vec2(445, 10);
	Retry.Capture(Last, Next);
	Next.m_Pos.x = 456;
	Retry.Capture(Last, Next);
	EXPECT_EQ(Predictions.Regular(Last).m_Pos, vec2(330, 440));
	Retry.Publish();
	Retry.Publish();
	EXPECT_EQ(Predictions.Regular(Last).m_Pos, vec2(456, 10));
	EXPECT_EQ(Predictions.Regular(Last).m_FreezeEnd, 0);
	EXPECT_EQ(Predictions.Regular(0).m_Pos, vec2(110, 220));
}

TEST(PredictionWorldCopyFailure, ReaimRestoresBothActorsAndDetachesAnAbandonedPreview)
{
	CPredictionTestWorld Snapshot, Regular, Fast, Abandoned;
	auto *pMain = AddCharacter(Snapshot, 0);
	AddCharacter(Snapshot, 1);
	pMain->m_FreezeTime = 43;
	pMain->SetWeaponAmmo(WEAPON_GUN, 6);
	pMain->SetLastRenderTick(91);
	EditCharacterCore(pMain, [](CCharacterCore &Core) { Core.SetHookedPlayer(1); });
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(Snapshot));
	ASSERT_TRUE(Fast.ForkFastInput(Regular));
	auto *pOld = Fast.GetCharacterById(0);
	ASSERT_NE(pOld, nullptr);
	ASSERT_TRUE(pOld->Unfreeze(1));
	ASSERT_EQ(pOld->Rescuer(), 1);
	pOld->ReleaseHook();
	pOld->SetWeaponAmmo(WEAPON_GUN, 0);
	pOld->SetLastRenderTick(150);
	pOld->SetPredictedDead(true);
	pOld->SetSolo(true);
	ASSERT_TRUE(Abandoned.CopyWorld(&Fast));
	EXPECT_EQ(Abandoned.GetAliveCharacterById(0), nullptr);
	EXPECT_EQ(Abandoned.m_Core.m_apCharacters[0], nullptr);
	EXPECT_EQ(Fast.GetAliveCharacterById(0), nullptr);

	bool Copied, Allocated;
	{
		CPredictionAllocationFailure Failure;
		Copied = Fast.ForkFastInput(Regular);
		Allocated = Failure.Triggered();
	}
	ASSERT_TRUE(Copied);
	EXPECT_FALSE(Allocated);
	auto *pRestored = Fast.GetCharacterById(0);
	ASSERT_NE(pRestored, nullptr);
	EXPECT_EQ(pRestored, pOld);
	EXPECT_EQ(pRestored->Rescuer(), -1);
	EXPECT_EQ(pRestored->m_FreezeTime, 43);
	EXPECT_FALSE(pRestored->IsPredictedDead());
	EXPECT_EQ(Fast.GetAliveCharacterById(0), pRestored);
	EXPECT_EQ(Fast.m_Core.m_apCharacters[0], pRestored->Core());
	EXPECT_EQ(Abandoned.GetAliveCharacterById(0), nullptr);
	EXPECT_FALSE(Fast.Teams()->GetSolo(0));
	EXPECT_EQ(pRestored->GetWeaponAmmo(WEAPON_GUN), 6);
	EXPECT_EQ(pRestored->LastRenderTick(), 91);
	EXPECT_EQ(pRestored->m_pParent, Regular.GetCharacterById(0));
	EXPECT_EQ(pRestored->m_pChild, nullptr);
	EXPECT_EQ(Abandoned.GetCharacterById(0)->m_pParent, nullptr);
	EXPECT_TRUE(Fast.GetCharacterById(1)->Core()->m_AttachedPlayers.contains(0));
	pRestored->ReleaseHook();
	EXPECT_FALSE(Fast.GetCharacterById(1)->Core()->m_AttachedPlayers.contains(0));
	EXPECT_TRUE(Regular.GetCharacterById(1)->Core()->m_AttachedPlayers.contains(0));
	Abandoned.GetCharacterById(0)->Destroy();
	EXPECT_EQ(pRestored->DestroyTick(), -1);
	EXPECT_EQ(pMain->DestroyTick(), -1);
}

TEST(PredictionWorldCopyFailure, SameIdsInOppositeOrdersKeepSourcePhysicsAndQueryOrder)
{
	CPredictionTestWorld First, Second, Current;
	constexpr int Count = 72;
	CNetObj_Character Data{};
	Data.m_HookedPlayer = -1;
	Data.m_Weapon = WEAPON_HAMMER;
	for(int Id = 0; Id < Count; ++Id)
	{
		First.NetCharAdd(Id, &Data, nullptr, 0, false, true);
		Second.NetCharAdd(Count - Id - 1, &Data, nullptr, 0, false, true);
	}
	ASSERT_TRUE(Current.CopyWorldKeepingEvents(First));
	CEntity *apHits[Count];
	ASSERT_EQ(Current.FindEntities(vec2(0, 0), 1, apHits, Count, CGameWorld::ENTTYPE_CHARACTER), Count);
	ASSERT_EQ(apHits[0]->GetId(), Count - 1);
	Second.Teams()->Team(65, 2);
	EditCharacterCore(Second.GetCharacterById(2), [](CCharacterCore &Core) { Core.SetHookedPlayer(65); });
	ASSERT_TRUE(Current.CopyWorldKeepingEvents(Second));
	ASSERT_EQ(Current.FindEntities(vec2(0, 0), 1, apHits, Count, CGameWorld::ENTTYPE_CHARACTER), Count);
	for(int Id = 0; Id < Count; ++Id)
	{
		auto *pCopy = Current.GetCharacterById(Id);
		ASSERT_NE(pCopy, nullptr);
		EXPECT_EQ(pCopy->GetCid(), Id);
		EXPECT_EQ(apHits[Id], pCopy);
		EXPECT_EQ(Current.m_Core.m_apCharacters[Id], pCopy->Core());
		EXPECT_EQ(pCopy->m_pParent, Second.GetCharacterById(Id));
		EXPECT_EQ(First.GetCharacterById(Id)->m_pChild, nullptr);
	}
	EXPECT_EQ(Current.GetCharacterById(65)->Team(), 2);
	Current.GetCharacterById(2)->ReleaseHook();
	EXPECT_FALSE(Current.GetCharacterById(65)->Core()->m_AttachedPlayers.contains(2));
	EXPECT_TRUE(Second.GetCharacterById(65)->Core()->m_AttachedPlayers.contains(2));
}

TEST(PredictionWorldCopyFailure, RepeatedSimulationRestoresMixedLookupAndPlasmaState)
{
	CPredictionTestWorld Source, Simulated;
	AddCharacter(Source, 0);
	CLaserData Shot{};
	Shot.m_From = vec2(80, 64);
	Shot.m_Owner = 0;
	Shot.m_Subtype = 3;
	Shot.m_StartTick = 100;
	CPickupData Pickup{};
	Pickup.m_Type = POWERUP_HEALTH;
	Pickup.m_Pos = vec2(144, 96);
	for(int Id = 0; Id < 20; ++Id)
	{
		Source.SpawnPickup(Id, Pickup);
		Source.SpawnPlasma(Id, Shot);
	}
	ASSERT_TRUE(Simulated.CopyWorldForSimulation(Source));
	auto *pPickup = Simulated.GetEntity(10, CGameWorld::ENTTYPE_PICKUP);
	auto *pPlasma = static_cast<CPlasma *>(Simulated.GetEntity(10, CGameWorld::ENTTYPE_PLASMA));
	ASSERT_NE(pPickup, nullptr);
	ASSERT_NE(pPlasma, nullptr);
	pPickup->m_ProximityRadius = 160.0f;
	pPickup->SetDestroyTick(101);
	pPlasma->Reset();
	Shot.m_Subtype = 0;
	Shot.m_StartTick = 143;
	Shot.m_From = vec2(368, 192);
	pPlasma->Read(&Shot);

	ASSERT_TRUE(Simulated.CopyWorldForSimulation(Source));
	ASSERT_EQ(Simulated.GetEntity(10, CGameWorld::ENTTYPE_PICKUP), pPickup);
	ASSERT_EQ(Simulated.GetEntity(10, CGameWorld::ENTTYPE_PLASMA), pPlasma);
	EXPECT_EQ(pPickup->GetProximityRadius(), Source.GetEntity(10, CGameWorld::ENTTYPE_PICKUP)->GetProximityRadius());
	EXPECT_EQ(pPickup->DestroyTick(), -1);
	EXPECT_EQ(pPlasma->RenderData().m_From, vec2(80, 64));
	EXPECT_EQ(pPlasma->RenderData().m_Subtype, 3);
	EXPECT_EQ(pPlasma->RenderData().m_StartTick, 100);
	ASSERT_TRUE(Simulated.NetObjEnd());
	EXPECT_EQ(Simulated.GetEntity(10, CGameWorld::ENTTYPE_PLASMA), pPlasma);
	pPickup->Destroy();
	EXPECT_EQ(Simulated.GetEntity(10, CGameWorld::ENTTYPE_PICKUP), nullptr);
	EXPECT_EQ(Simulated.GetEntity(10, CGameWorld::ENTTYPE_PLASMA), pPlasma);
	EXPECT_NE(Source.GetEntity(10, CGameWorld::ENTTYPE_PICKUP), nullptr);
}

TEST(PredictionWorldCopyFailure, ShrinkingPastHookOwnersThenGrowingRebindsAllCharacterLookups)
{
	CPredictionTestWorld Full, Reduced, Expanded, Current, Previous;
	CNetObj_Character Data{};
	Data.m_HookedPlayer = -1;
	Data.m_Weapon = WEAPON_HAMMER;
	for(int Id = 0; Id < 18; ++Id)
	{
		Full.NetCharAdd(Id, &Data, nullptr, 0, false, true);
		if(Id < 7)
			Reduced.NetCharAdd(Id, &Data, nullptr, 0, false, true);
		if(Id < 13)
			Expanded.NetCharAdd(Id, &Data, nullptr, 0, false, true);
	}
	EditCharacterCore(Reduced.GetCharacterById(0), [](CCharacterCore &Core) { Core.SetHookedPlayer(1); });
	ASSERT_TRUE(Current.CopyWorld(&Full));
	ASSERT_TRUE(Previous.CopyWorld(&Current));
	auto *pFirst = Current.GetCharacterById(17);
	ASSERT_NE(pFirst, nullptr);
	ASSERT_TRUE(Current.CopyWorld(&Reduced));
	EXPECT_EQ(Current.GetCharacterById(6), pFirst);
	EXPECT_EQ(Current.GetCharacterById(17), nullptr);
	EXPECT_EQ(Current.m_Core.m_apCharacters[17], nullptr);
	EXPECT_EQ(Previous.GetCharacterById(0)->m_pParent, nullptr);
	EXPECT_EQ(Full.GetCharacterById(0)->m_pChild, nullptr);
	ASSERT_NE(Current.GetCharacterById(1), nullptr);
	EXPECT_TRUE(Current.GetCharacterById(1)->Core()->m_AttachedPlayers.contains(0));
	Current.GetCharacterById(0)->ReleaseHook();
	EXPECT_TRUE(Reduced.GetCharacterById(1)->Core()->m_AttachedPlayers.contains(0));

	// 回到批量查询阈值以上。原先被裁掉的角色槽足够使用，不应再分配。
	bool Copied, Allocated;
	{
		CPredictionAllocationFailure Failure;
		Copied = Current.CopyWorld(&Expanded);
		Allocated = Failure.Triggered();
	}
	ASSERT_TRUE(Copied);
	EXPECT_FALSE(Allocated);
	CEntity *apHits[13];
	ASSERT_EQ(Current.FindEntities(vec2(0, 0), 1, apHits, 13, CGameWorld::ENTTYPE_CHARACTER), 13);
	for(int Id = 0; Id < 13; ++Id)
	{
		auto *pActor = Current.GetCharacterById(Id);
		ASSERT_NE(pActor, nullptr);
		EXPECT_EQ(apHits[12 - Id], pActor);
		EXPECT_EQ(Current.m_Core.m_apCharacters[Id], pActor->Core());
		EXPECT_EQ(pActor->m_pParent, Expanded.GetCharacterById(Id));
	}
	EXPECT_EQ(Current.GetCharacterById(12), pFirst);
	EXPECT_FALSE(Current.GetCharacterById(1)->Core()->m_AttachedPlayers.contains(0));
}

TEST(PredictionWorldCopyFailure, GrowingAnIndexedChainPreservesAgeAndSnapshotMarksAcrossTheJoin)
{
	CPredictionCollisionMap Map;
	CLayers Layers;
	Layers.Init(&Map, false);
	CCollision Collision;
	Collision.Init(&Layers);
	CPredictionTestWorld Full, Reduced, Expanded, Current;
	Expanded.Init(&Collision, Expanded.TuningList(), nullptr);
	CPickupData Data{};
	Data.m_Type = POWERUP_HEALTH;
	Data.m_Pos = vec2(80, 48);
	for(int Id = 0; Id < 24; ++Id)
	{
		Full.SpawnPickup(Id, Data);
		if(Id < 18)
		{
			Reduced.SpawnPickup(Id, Data);
			Expanded.SpawnPickup(Id, Data);
		}
	}
	// 在非平台移动的 tick 推进年龄，再加入尚未经历过延迟阶段的尾段。
	Expanded.m_GameTick = 100;
	Expanded.Tick();
	Expanded.Tick();
	for(int Id = 18; Id < 24; ++Id)
		Expanded.SpawnPickup(Id, Data);
	Expanded.NetObjBegin(CTeamsCore{}, 0);
	for(int Id = 0; Id < 24; ++Id)
		if(Id != 17 && Id != 18)
			Expanded.GetEntity(Id, CGameWorld::ENTTYPE_PICKUP)->Keep();

	ASSERT_TRUE(Current.CopyWorld(&Full));
	auto *pFirst = Current.GetEntity(0, CGameWorld::ENTTYPE_PICKUP);
	ASSERT_TRUE(Current.CopyWorld(&Reduced));
	EXPECT_EQ(Current.GetEntity(0, CGameWorld::ENTTYPE_PICKUP), pFirst);
	EXPECT_EQ(Current.GetEntity(18, CGameWorld::ENTTYPE_PICKUP), nullptr);
	ASSERT_TRUE(Current.CopyWorld(&Expanded));
	EXPECT_EQ(Current.GetEntity(0, CGameWorld::ENTTYPE_PICKUP), pFirst);
	for(int Id = 0; Id < 24; ++Id)
	{
		auto *pCopy = Current.GetEntity(Id, CGameWorld::ENTTYPE_PICKUP);
		ASSERT_NE(pCopy, nullptr);
		EXPECT_EQ(pCopy->m_pParent, Expanded.GetEntity(Id, CGameWorld::ENTTYPE_PICKUP));
		EXPECT_EQ(pCopy->SnapTicks(), pCopy->m_pParent->SnapTicks());
	}
	EXPECT_EQ(Current.GetEntity(17, CGameWorld::ENTTYPE_PICKUP)->SnapTicks(), 1);
	EXPECT_EQ(Current.GetEntity(18, CGameWorld::ENTTYPE_PICKUP)->SnapTicks(), -1);
	ASSERT_TRUE(Current.NetObjEnd());
	EXPECT_EQ(Current.GetEntity(17, CGameWorld::ENTTYPE_PICKUP), nullptr);
	EXPECT_EQ(Current.GetEntity(18, CGameWorld::ENTTYPE_PICKUP), nullptr);
	EXPECT_NE(Current.GetEntity(16, CGameWorld::ENTTYPE_PICKUP), nullptr);
	EXPECT_NE(Current.GetEntity(19, CGameWorld::ENTTYPE_PICKUP), nullptr);
	EXPECT_NE(Expanded.GetEntity(18, CGameWorld::ENTTYPE_PICKUP), nullptr);
}

TEST(PredictionWorldCopyFailure, ReorderedSourceDoesNotUnlinkNewCopiesOrInheritOldSnapshotMarks)
{
	CPredictionTestWorld Source, Current;
	for(int Id = 0; Id < 24; ++Id)
		AddPickup(Source, Id);
	ASSERT_TRUE(Current.CopyWorld(&Source));
	Current.NetObjBegin(CTeamsCore{}, 0);
	Current.GetEntity(4, CGameWorld::ENTTYPE_PICKUP)->Keep();
	auto *pFirst = Source.GetEntity(0, CGameWorld::ENTTYPE_PICKUP);
	Source.RemoveEntity(pFirst);
	Source.InsertEntity(pFirst, true);
	Source.NetObjBegin(CTeamsCore{}, 0);
	for(int Id = 0; Id < 24; ++Id)
		if(Id != 4)
			Source.GetEntity(Id, CGameWorld::ENTTYPE_PICKUP)->Keep();
	ASSERT_TRUE(Current.CopyWorld(&Source));
	{
		CGameWorld::CEntityIterator It(&Current, CGameWorld::ENTTYPE_PICKUP);
		for(int Offset = 0; Offset < 24; ++Offset)
		{
			auto *pNew = It.Next();
			ASSERT_NE(pNew, nullptr);
			EXPECT_EQ(pNew->GetId(), (Offset + 1) % 24);
			ASSERT_NE(pNew->m_pParent, nullptr);
			EXPECT_EQ(pNew->m_pParent->m_pChild, pNew);
		}
		EXPECT_EQ(It.Next(), nullptr);
	}
	ASSERT_TRUE(Current.NetObjEnd());
	EXPECT_EQ(Current.GetEntity(4, CGameWorld::ENTTYPE_PICKUP), nullptr);
	EXPECT_NE(Current.GetEntity(5, CGameWorld::ENTTYPE_PICKUP), nullptr);
	ASSERT_NE(Source.GetEntity(4, CGameWorld::ENTTYPE_PICKUP), nullptr);
	ASSERT_TRUE(Source.NetObjEnd());
	EXPECT_EQ(Source.GetEntity(4, CGameWorld::ENTTYPE_PICKUP), nullptr);
}

TEST(PredictionWorldCopyFailure, ReverseCopyFromChildKeepsDuplicateOrderAndRebindsEverySlot)
{
	CPredictionTestWorld Original, Current, Child;
	for(int Id = 0; Id < 16; ++Id)
		AddCharacter(Original, Id)->m_Pos = vec2(Id, 0);
	ASSERT_TRUE(Current.CopyWorld(&Original));
	ASSERT_TRUE(Child.CopyWorld(&Current));
	Child.GetCharacterById(0)->Destroy();
	AddCharacter(Child, 1)->m_Pos = vec2(9, 2);
	ASSERT_TRUE(Current.CopyWorld(&Child));
	EXPECT_EQ(Original.m_pChild, nullptr);
	EXPECT_EQ(Child.m_pParent, nullptr);
	EXPECT_EQ(Child.m_pChild, &Current);
	EXPECT_EQ(Current.m_pParent, &Child);
	EXPECT_EQ(Current.m_pChild, nullptr);
	EXPECT_EQ(Current.GetCharacterById(0), nullptr);
	ASSERT_NE(Current.GetCharacterById(1), nullptr);
	EXPECT_EQ(Current.GetCharacterById(1)->m_Pos, vec2(9, 2));
	{
		CGameWorld::CEntityIterator It(&Current, CGameWorld::ENTTYPE_CHARACTER);
		CGameWorld::CEntityIterator Parent(&Child, CGameWorld::ENTTYPE_CHARACTER);
		for(int Index = 0; Index < 16; ++Index)
		{
			auto *pNew = It.Next();
			auto *pOrigin = Parent.Next();
			ASSERT_NE(pNew, nullptr);
			ASSERT_NE(pOrigin, nullptr);
			EXPECT_EQ(pNew->m_pParent, pOrigin);
			EXPECT_EQ(pOrigin->m_pChild, pNew);
			EXPECT_EQ(pOrigin->m_pParent, nullptr);
			EXPECT_EQ(pNew->m_pChild, nullptr);
		}
	}
	// 快照结束后编号表采用最后登记者，按链查询仍取第一个同编号角色。
	ASSERT_TRUE(Current.NetObjEnd());
	ASSERT_NE(Current.GetCharacterById(1), nullptr);
	EXPECT_EQ(Current.GetCharacterById(1)->m_Pos, vec2(1, 0));
	auto *pFirst = Current.GetEntity(1, CGameWorld::ENTTYPE_CHARACTER);
	ASSERT_NE(pFirst, nullptr);
	EXPECT_EQ(pFirst->m_Pos, vec2(9, 2));
}

TEST(PredictionWorldCopyFailure, PendingBatchIsUntouchedWhenLaterAllocationOrFrameCaptureFails)
{
	CPredictionTestWorld Source, Previous, Current;
	for(int Id = 0; Id < 16; ++Id)
	{
		AddPickup(Source, 100 + Id);
		AddPickup(Previous, Id);
		AddCharacter(Source, Id);
	}
	ASSERT_TRUE(Current.CopyWorld(&Previous));
	auto *pOriginal = Current.GetEntity(3, CGameWorld::ENTTYPE_PICKUP);
	ASSERT_NE(pOriginal, nullptr);
	bool Success, Triggered;
	{
		CPredictionAllocationFailure Failure;
		Success = Current.CopyWorld(&Source);
		Triggered = Failure.Triggered();
	}
	ASSERT_TRUE(Triggered);
	ASSERT_FALSE(Success);
	EXPECT_EQ(Current.GetEntity(3, CGameWorld::ENTTYPE_PICKUP), pOriginal);
	EXPECT_EQ(Previous.GetEntity(3, CGameWorld::ENTTYPE_PICKUP)->m_pChild, pOriginal);
	EXPECT_EQ(Current.GetCharacterById(0), nullptr);
	ASSERT_TRUE(Current.CopyWorld(&Source));
	CPredictionRenderFrame Frame;
	auto *pRetained = Current.GetCharacterById(2);
	ASSERT_NE(pRetained, nullptr);
	{
		CPredictionAllocationFailure Failure;
		Success = Source.PublishPracticeFrame(Frame, &Current);
		Triggered = Failure.Triggered();
	}
	ASSERT_TRUE(Triggered);
	ASSERT_FALSE(Success);
	EXPECT_EQ(Current.GetCharacterById(2), pRetained);
	EXPECT_EQ(pRetained->m_pParent, Source.GetCharacterById(2));
	EXPECT_EQ(Frame.FindPreviousCharacter(2), nullptr);
	ASSERT_TRUE(Source.PublishPracticeFrame(Frame, &Current));
	ASSERT_NE(Frame.FindPreviousCharacter(2), nullptr);
	EXPECT_EQ(Current.GetCharacterById(2)->m_pParent, nullptr);
}

TEST(PredictionWorldCopyFailure, ExternalDestructorCannotLeaveARebuiltLookupPointingAtRetiredObjects)
{
	class CObserver final : public CEntity
	{
		bool &m_Found;

	public:
		CObserver(CGameWorld *pWorld, int Type, bool &Found) :
			CEntity(pWorld, Type), m_Found(Found) {}
		~CObserver() override
		{
			m_Found = GameWorld()->GetEntity(0, CGameWorld::ENTTYPE_PICKUP) != nullptr;
		}
	};
	bool Before = false;
	bool After = true;
	CPredictionTestWorld Source, Replacement, Current;
	for(int Id = 0; Id < 24; ++Id)
	{
		AddPickup(Source, Id);
		AddPickup(Replacement, 100 + Id);
	}
	ASSERT_TRUE(Current.CopyWorldClean(&Source));
	Current.InsertEntity(new CObserver(&Current, CGameWorld::ENTTYPE_GUN, Before));
	Current.InsertEntity(new CObserver(&Current, CGameWorld::ENTTYPE_FLAG, After));
	ASSERT_TRUE(Current.CopyWorldClean(&Replacement));
	EXPECT_TRUE(Before);
	EXPECT_FALSE(After);
	for(int Id = 0; Id < 24; ++Id)
	{
		EXPECT_EQ(Current.GetEntity(Id, CGameWorld::ENTTYPE_PICKUP), nullptr);
		EXPECT_NE(Current.GetEntity(100 + Id, CGameWorld::ENTTYPE_PICKUP), nullptr);
	}
}

TEST(PredictionWorldCopyFailure, ReadOnlyNestedIteratorRejectsReplacementBeforePublication)
{
	CPredictionTestWorld Source, Current;
	for(int Id = 0; Id < 16; ++Id)
		AddPickup(Source, Id);
	ASSERT_TRUE(Current.CopyWorld(&Source));
	CGameWorld::CEntityIterator Outer(&Current, CGameWorld::ENTTYPE_PICKUP);
	Outer.AllowEntityRemoval();
	ASSERT_NE(Outer.Next(), nullptr);
	{
		CGameWorld::CEntityIterator Inner(&Current, CGameWorld::ENTTYPE_PICKUP);
		EXPECT_FALSE(Current.CopyWorldClean(&Source));
		EXPECT_EQ(Source.m_pChild, &Current);
		EXPECT_EQ(Inner.Next(), Current.GetEntity(0, CGameWorld::ENTTYPE_PICKUP));
	}
	EXPECT_EQ(Outer.Next(), Current.GetEntity(1, CGameWorld::ENTTYPE_PICKUP));
	ASSERT_TRUE(Current.CopyWorldClean(&Source));
	EXPECT_EQ(Outer.Next(), nullptr);
	EXPECT_EQ(Source.m_pChild, nullptr);
}

TEST(PredictionWorldCopyFailure, LiveIteratorDoesNotResumeInTheRebuiltListAtTheSameAddress)
{
	CPredictionTestWorld Source, Destination;
	for(int Id = 0; Id < 20; ++Id)
		AddCharacter(Source, Id);
	ASSERT_TRUE(Destination.CopyWorldClean(&Source));
	CGameWorld::CEntityIterator Iterator(&Destination, CGameWorld::ENTTYPE_CHARACTER);
	Iterator.AllowEntityRemoval();
	ASSERT_NE(Iterator.Next(), nullptr);
	ASSERT_TRUE(Destination.CopyWorld(&Source));
	EXPECT_EQ(Iterator.Next(), nullptr);
	CEntity *apHits[MAX_CLIENTS];
	ASSERT_EQ(Destination.FindEntities(vec2(0, 0), 1.f, apHits, MAX_CLIENTS, CGameWorld::ENTTYPE_CHARACTER), 20);
	for(int Index = 0; Index < 20; ++Index)
		EXPECT_EQ(apHits[Index], Destination.GetCharacterById(19 - Index));
}

TEST(PredictionWorldCopyFailure, QuietFrameDoesNotDiscardCapacityForTheNextEventBurst)
{
	CPredictionTestWorld Source, Destination;
	for(int Id = 0; Id < 8; ++Id)
		Source.m_PredictedEvents.Append({NETEVENTTYPE_SOUNDWORLD, vec2(10, 20), Id, 101, 3});
	ASSERT_TRUE(Destination.CopyWorld(&Source));
	Source.m_PredictedEvents.Clear();
	ASSERT_TRUE(Destination.CopyWorld(&Source));
	EXPECT_TRUE(Destination.m_PredictedEvents.Entries().empty());
	for(int Id = 0; Id < 8; ++Id)
		Source.m_PredictedEvents.Append({NETEVENTTYPE_SOUNDWORLD, vec2(30, 40), Id, 103, 4});
	bool Result, Allocated;
	{
		CPredictionAllocationFailure Failure;
		Result = Destination.CopyWorld(&Source);
		Allocated = Failure.Triggered();
	}
	ASSERT_TRUE(Result);
	EXPECT_FALSE(Allocated);
	ASSERT_EQ(Destination.m_PredictedEvents.Entries().size(), 8u);
	EXPECT_EQ(Destination.m_PredictedEvents.Entries().back().m_Id, 7);
	EXPECT_EQ(Destination.m_PredictedEvents.Entries().back().m_Tick, 103);
}

TEST(PredictionWorldCopyFailure, LargePickupCopiesGrowInBatchesWithoutChangingTheListOrder)
{
	CPredictionTestWorld Source, Destination;
	for(int Id = 0; Id < 96; ++Id)
		AddPickup(Source, Id);
	bool Success, Exhausted;
	{
		CPredictionAllocationFailure Limit(12);
		Success = Destination.CopyWorldClean(&Source);
		Exhausted = Limit.Triggered();
	}
	ASSERT_TRUE(Success);
	EXPECT_FALSE(Exhausted);
	CGameWorld::CEntityIterator Iterator(&Destination, CGameWorld::ENTTYPE_PICKUP);
	for(int Id = 0; Id < 96; ++Id)
	{
		const auto *pEntity = Iterator.Next();
		ASSERT_NE(pEntity, nullptr);
		EXPECT_EQ(pEntity->GetId(), Id);
	}
	EXPECT_EQ(Iterator.Next(), nullptr);
}

TEST(PredictionWorldCopyFailure, RetiringTheFirstSlotDoesNotReleaseTheRestOfAnAdoptedPage)
{
	CPredictionTestWorld Source, Destination;
	for(int Id = 0; Id < 32; ++Id)
		AddPickup(Source, Id);
	{
		CPredictionTestWorld Candidate;
		ASSERT_TRUE(Candidate.CopyWorldClean(&Source));
		auto *pFirst = Candidate.GetEntity(0, CGameWorld::ENTTYPE_PICKUP);
		auto *pSecond = Candidate.GetEntity(1, CGameWorld::ENTTYPE_PICKUP);
		ASSERT_NE(pFirst, nullptr);
		ASSERT_NE(pSecond, nullptr);
		delete pFirst;
		pSecond->Destroy();
		Destination.AdoptCleanWorld(Candidate);
		EXPECT_EQ(Candidate.GetEntity(2, CGameWorld::ENTTYPE_PICKUP), nullptr);
	}
	EXPECT_EQ(Destination.GetEntity(0, CGameWorld::ENTTYPE_PICKUP), nullptr);
	EXPECT_EQ(Destination.GetEntity(1, CGameWorld::ENTTYPE_PICKUP), nullptr);
	for(int Id = 2; Id < 32; ++Id)
	{
		auto *pSurvivor = Destination.GetEntity(Id, CGameWorld::ENTTYPE_PICKUP);
		ASSERT_NE(pSurvivor, nullptr);
		EXPECT_EQ(pSurvivor->GameWorld(), &Destination);
		EXPECT_EQ(pSurvivor->GetPos(), vec2(10, 20));
	}
	ASSERT_TRUE(Destination.CopyWorldClean(&Source));
	EXPECT_NE(Destination.GetEntity(0, CGameWorld::ENTTYPE_PICKUP), nullptr);
	EXPECT_NE(Destination.GetEntity(1, CGameWorld::ENTTYPE_PICKUP), nullptr);
}

TEST(PredictionWorldCopyFailure, FailedPageGrowthKeepsOldEntitiesAndCanBeRetried)
{
	CPredictionTestWorld Source, Old, Destination;
	auto *pOld = AddPickup(Old, 123);
	ASSERT_TRUE(Destination.CopyWorld(&Old));
	for(int Id = 0; Id < 96; ++Id)
		AddPickup(Source, Id);
	const auto *pLinked = pOld->m_pChild;
	ASSERT_NE(pLinked, nullptr);
	EXPECT_FALSE(FailCopy(Destination, Source, 1));
	EXPECT_EQ(Destination.GetEntity(123, CGameWorld::ENTTYPE_PICKUP), pLinked);
	EXPECT_EQ(pOld->m_pChild, pLinked);
	EXPECT_EQ(pLinked->m_pParent, pOld);
	ASSERT_TRUE(Destination.CopyWorld(&Source));
	EXPECT_EQ(pOld->m_pChild, nullptr);
	ASSERT_NE(Source.GetEntity(95, CGameWorld::ENTTYPE_PICKUP), nullptr);
	EXPECT_EQ(Source.GetEntity(95, CGameWorld::ENTTYPE_PICKUP)->m_pChild, Destination.GetEntity(95, CGameWorld::ENTTYPE_PICKUP));
}

TEST(PredictionWorldCopyFailure, SelfAndNullCopyNeedNoAllocation)
{
	CPredictionTestWorld World;
	auto *pOriginal = AddPickup(World, 1);
	bool Self, CleanSelf, Null, CleanNull, Triggered;
	{
		CPredictionAllocationFailure Failure;
		Self = World.CopyWorld(&World);
		CleanSelf = World.CopyWorldClean(&World);
		Null = World.CopyWorld(nullptr);
		CleanNull = World.CopyWorldClean(nullptr);
		Triggered = Failure.Triggered();
	}
	EXPECT_TRUE(Self && CleanSelf && Null && CleanNull);
	EXPECT_FALSE(Triggered);
	EXPECT_EQ(CGameWorld::CEntityIterator(&World, CGameWorld::ENTTYPE_PICKUP).Next(), pOriginal);
}

namespace
{
	class PredictionSmoothingBaseline : public testing::Test
	{
	protected:
		const int m_Debug = g_Config.m_Debug;
		const int m_DebugEvents = g_Config.m_DbgPredictEvents;
		CPrng m_Random;
		CPredictionTestWorld m_Regular;
		CPredictionTestWorld m_Baseline;

		void AddPlayer(int Id)
		{
			CNetObj_Character Input{};
			Input.m_HookedPlayer = -1;
			Input.m_Weapon = WEAPON_HAMMER;
			m_Regular.NetCharAdd(Id, &Input, nullptr, 0, Id == 0, true);
			ASSERT_NE(m_Regular.GetCharacterById(Id), nullptr);
		}

		void SetUp() override
		{
			g_Config.m_Debug = 0;
			g_Config.m_DbgPredictEvents = 0;
			AddPlayer(0);
		}

		void TearDown() override
		{
			g_Config.m_Debug = m_Debug;
			g_Config.m_DbgPredictEvents = m_DebugEvents;
		}
	};
}

TEST_F(PredictionSmoothingBaseline, LastPeerLeavesAndRejoinsWithTheSameHookTargetId)
{
	ASSERT_NO_FATAL_FAILURE(AddPlayer(MAX_CLIENTS - 1));
	EditCharacterCore(m_Regular.GetCharacterById(0), [](CCharacterCore &Core) { Core.SetHookedPlayer(MAX_CLIENTS - 1); });
	m_Regular.InitSwitchers(2);
	AddPickup(m_Regular, 10);
	ASSERT_TRUE(m_Baseline.RefreshSmoothingBaseline(m_Regular, false));
	ASSERT_NE(m_Baseline.GetCharacterById(MAX_CLIENTS - 1), nullptr);
	ASSERT_NE(m_Baseline.GetEntity(10, CGameWorld::ENTTYPE_PICKUP), nullptr);

	m_Regular.GetCharacterById(MAX_CLIENTS - 1)->Destroy();
	++m_Regular.m_GameTick;
	// 扩大开关表，若仍在尝试准备无人使用的副本，就会触发分配失败。
	m_Regular.InitSwitchers(32);
	bool Ready, Allocated;
	{
		CPredictionAllocationFailure Fail;
		Ready = m_Baseline.RefreshSmoothingBaseline(m_Regular, false);
		Allocated = Fail.Triggered();
	}
	EXPECT_FALSE(Ready);
	EXPECT_FALSE(Allocated);
	EXPECT_EQ(m_Baseline.GameTick(), 0);
	EXPECT_TRUE(m_Baseline.CharacterIds().empty());
	EXPECT_TRUE(m_Baseline.Switchers().empty());
	EXPECT_EQ(m_Baseline.GetEntity(10, CGameWorld::ENTTYPE_PICKUP), nullptr);
	EXPECT_EQ(m_Regular.GetCharacterById(0)->Core()->HookedPlayer(), MAX_CLIENTS - 1);

	ASSERT_NO_FATAL_FAILURE(AddPlayer(MAX_CLIENTS - 1));
	++m_Regular.m_GameTick;
	ASSERT_TRUE(m_Baseline.RefreshSmoothingBaseline(m_Regular, false));
	ASSERT_NE(m_Baseline.GetCharacterById(MAX_CLIENTS - 1), nullptr);
	EXPECT_TRUE(m_Baseline.GetCharacterById(MAX_CLIENTS - 1)->Core()->m_AttachedPlayers.contains(0));
	EXPECT_EQ(m_Baseline.GameTick(), m_Regular.GameTick());
	EXPECT_EQ(m_Baseline.Switchers().size(), m_Regular.Switchers().size());
}

TEST_F(PredictionSmoothingBaseline, PracticeRandomStreamsAndDiagnosticsKeepTheSinglePlayerCopy)
{
	EXPECT_FALSE(m_Baseline.RefreshSmoothingBaseline(m_Regular, false));
	EXPECT_TRUE(m_Baseline.RefreshSmoothingBaseline(m_Regular, true));
	m_Baseline.m_Core.m_pPrng = &m_Random;
	EXPECT_TRUE(m_Baseline.RefreshSmoothingBaseline(m_Regular, false));
	m_Baseline.m_Core.m_pPrng = nullptr;
	m_Regular.m_Core.m_pPrng = &m_Random;
	EXPECT_TRUE(m_Baseline.RefreshSmoothingBaseline(m_Regular, false));
	m_Regular.m_Core.m_pPrng = nullptr;
	g_Config.m_Debug = 1;
	EXPECT_TRUE(m_Baseline.RefreshSmoothingBaseline(m_Regular, false));
	g_Config.m_Debug = 0;
	g_Config.m_DbgPredictEvents = 1;
	EXPECT_TRUE(m_Baseline.RefreshSmoothingBaseline(m_Regular, false));
	g_Config.m_DbgPredictEvents = 0;
	EXPECT_FALSE(m_Baseline.RefreshSmoothingBaseline(m_Regular, false));
	EXPECT_EQ(m_Baseline.GetCharacterById(0), nullptr);
}

TEST_F(PredictionSmoothingBaseline, FailedGrowthRevokesTheOldReferenceAndLeavesRegularPredictionIntact)
{
	ASSERT_NO_FATAL_FAILURE(AddPlayer(64));
	ASSERT_TRUE(m_Baseline.RefreshSmoothingBaseline(m_Regular, false));
	m_Regular.InitSwitchers(12);
	++m_Regular.m_GameTick;
	bool Ready, Failed;
	{
		CPredictionAllocationFailure Fail;
		Ready = m_Baseline.RefreshSmoothingBaseline(m_Regular, false);
		Failed = Fail.Triggered();
	}
	ASSERT_TRUE(Failed);
	EXPECT_FALSE(Ready);
	EXPECT_EQ(m_Baseline.GameTick(), 0);
	EXPECT_TRUE(m_Baseline.CharacterIds().empty());
	EXPECT_NE(m_Regular.GetCharacterById(64), nullptr);
	ASSERT_TRUE(m_Baseline.RefreshSmoothingBaseline(m_Regular, false));
	EXPECT_EQ(m_Baseline.GameTick(), m_Regular.GameTick());
	EXPECT_EQ(m_Baseline.Switchers().size(), 13u);
}

TEST_F(PredictionSmoothingBaseline, DiscardUnlinksBeforeDestroyingAndRetainsPlayedEventsOnlyOnRequest)
{
	m_Regular.InitSwitchers(3);
	m_Regular.m_PredictedEvents.Append({NETEVENTTYPE_EXPLOSION, vec2(0, 0), 7, 100});
	ASSERT_TRUE(m_Baseline.CopyWorld(&m_Regular));
	m_Baseline.m_GameTick = 102;
	m_Baseline.DiscardPrediction(true);
	EXPECT_EQ(m_Regular.GetCharacterById(0)->DestroyTick(), -1);
	EXPECT_EQ(m_Regular.m_pChild, nullptr);
	EXPECT_TRUE(m_Baseline.CharacterIds().empty());
	EXPECT_TRUE(m_Baseline.Switchers().empty());
	ASSERT_EQ(m_Baseline.m_PredictedEvents.Entries().size(), 1u);
	EXPECT_EQ(m_Baseline.m_PredictedEvents.Entries()[0].m_Id, 7);
	m_Baseline.DiscardPrediction();
	EXPECT_TRUE(m_Baseline.m_PredictedEvents.Entries().empty());
	EXPECT_EQ(m_Regular.m_PredictedEvents.Entries().size(), 1u);
}
