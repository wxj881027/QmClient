#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/client/components/qmclient/input_state.h>
#include <game/client/pickup_data.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/entities/laser.h>
#include <game/client/prediction/entities/pickup.h>
#include <game/client/prediction/entities/projectile.h>
#include <game/client/prediction/input_step.h>
#include <game/client/prediction/qpi_branch.h>
#include <game/client/prediction/render_frame.h>
#include <game/collision.h>
#include <game/layers.h>
#include <game/mapitems.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>
#include <test/support/prediction_collision_map.h>
#include <test/support/prediction_world.h>

#include <memory>
#include <vector>

namespace
{
	CPickup *AddPickup(CGameWorld &World, int Id, vec2 Pos = vec2(10, 20), int Flags = 0)
	{
		CPickupData Data{};
		Data.m_Pos = Pos;
		Data.m_Type = POWERUP_HEALTH;
		Data.m_Flags = Flags;
		auto *pPickup = new CPickup(&World, Id, &Data);
		World.InsertEntity(pPickup, true);
		return pPickup;
	}
}

TEST(PredictionWorldCopy, NativeCopyKeepsEntityOrderDataAndReciprocalLinks)
{
	CPredictionTestWorld Source, Copy;
	const auto *pFirst = AddPickup(Source, 1, vec2(100, 200), PICKUPFLAG_NO_PREDICT);
	AddPickup(Source, 2, vec2(-30, 50));
	Source.m_GameTick = 123;
	ASSERT_TRUE(Copy.CopyWorld(&Source));
	auto *pCopy = static_cast<CPickup *>(CGameWorld::CEntityIterator(&Copy, CGameWorld::ENTTYPE_PICKUP).Next());
	ASSERT_NE(pCopy, nullptr);
	EXPECT_NE(pCopy, pFirst);
	EXPECT_EQ(pCopy->GetId(), 1);
	EXPECT_EQ(pCopy->m_Pos, vec2(100, 200));
	EXPECT_EQ(pCopy->Flags(), PICKUPFLAG_NO_PREDICT);
	ASSERT_NE(pCopy->NextEntity(), nullptr);
	EXPECT_EQ(pCopy->NextEntity()->GetId(), 2);
	EXPECT_EQ(pCopy->m_pParent, pFirst);
	EXPECT_EQ(pFirst->m_pChild, pCopy);
	EXPECT_EQ(pCopy->m_pChild, nullptr);
	EXPECT_EQ(Copy.m_pParent, &Source);
	EXPECT_EQ(Source.m_pChild, &Copy);
	EXPECT_TRUE(Copy.m_IsValidCopy);
	EXPECT_EQ(Copy.m_GameTick, 123);
}

TEST(PredictionWorldCopy, ReplacingNativeChildThenDestroyingOldCopyKeepsCurrentLinks)
{
	CPredictionTestWorld Source, Current;
	auto Old = std::make_unique<CPredictionTestWorld>();
	auto *pSource = AddPickup(Source, 1);
	ASSERT_TRUE(Old->CopyWorld(&Source));
	auto *pOld = CGameWorld::CEntityIterator(Old.get(), CGameWorld::ENTTYPE_PICKUP).Next();
	ASSERT_NE(pOld, nullptr);
	ASSERT_TRUE(Current.CopyWorld(&Source));
	auto *pCurrent = CGameWorld::CEntityIterator(&Current, CGameWorld::ENTTYPE_PICKUP).Next();
	ASSERT_NE(pCurrent, nullptr);
	EXPECT_EQ(Old->m_pParent, nullptr);
	EXPECT_FALSE(Old->m_IsValidCopy);
	EXPECT_EQ(pOld->m_pParent, nullptr);
	Old.reset();
	EXPECT_EQ(Source.m_pChild, &Current);
	EXPECT_EQ(Current.m_pParent, &Source);
	EXPECT_EQ(pSource->m_pChild, pCurrent);
	EXPECT_EQ(pCurrent->m_pParent, pSource);
}

TEST(PredictionWorldCopy, ReparentedNativeWorldSurvivesOldParentDestruction)
{
	CPredictionTestWorld NewParent, Copy;
	auto OldParent = std::make_unique<CPredictionTestWorld>();
	AddPickup(*OldParent, 1);
	auto *pNew = AddPickup(NewParent, 2);
	ASSERT_TRUE(Copy.CopyWorld(OldParent.get()));
	ASSERT_TRUE(Copy.CopyWorld(&NewParent));
	EXPECT_EQ(OldParent->m_pChild, nullptr);
	OldParent.reset();
	auto *pCopy = CGameWorld::CEntityIterator(&Copy, CGameWorld::ENTTYPE_PICKUP).Next();
	ASSERT_NE(pCopy, nullptr);
	EXPECT_EQ(Copy.m_pParent, &NewParent);
	EXPECT_EQ(NewParent.m_pChild, &Copy);
	EXPECT_EQ(pCopy->GetId(), 2);
	EXPECT_EQ(pCopy->m_pParent, pNew);
	EXPECT_EQ(pNew->m_pChild, pCopy);
}

TEST(PredictionWorldCopy, CleanCopyDetachesFormerParentsAndChildren)
{
	CPredictionTestWorld Source, Destination, Child, Independent;
	auto *pSource = AddPickup(Source, 1);
	AddPickup(Independent, 2);
	ASSERT_TRUE(Destination.CopyWorld(&Source));
	ASSERT_TRUE(Child.CopyWorld(&Destination));
	auto *pChild = CGameWorld::CEntityIterator(&Child, CGameWorld::ENTTYPE_PICKUP).Next();
	ASSERT_NE(pChild, nullptr);
	ASSERT_TRUE(Destination.CopyWorldClean(&Independent));
	auto *pDestination = CGameWorld::CEntityIterator(&Destination, CGameWorld::ENTTYPE_PICKUP).Next();
	ASSERT_NE(pDestination, nullptr);
	EXPECT_EQ(Destination.m_pParent, nullptr);
	EXPECT_EQ(Destination.m_pChild, nullptr);
	EXPECT_FALSE(Destination.m_IsValidCopy);
	EXPECT_EQ(Source.m_pChild, nullptr);
	EXPECT_EQ(pSource->m_pChild, nullptr);
	EXPECT_EQ(Child.m_pParent, nullptr);
	EXPECT_FALSE(Child.m_IsValidCopy);
	EXPECT_EQ(pChild->m_pParent, nullptr);
	EXPECT_EQ(pDestination->GetId(), 2);
	EXPECT_EQ(pDestination->m_pParent, nullptr);
	EXPECT_EQ(pDestination->m_pChild, nullptr);
	EXPECT_EQ(Independent.m_pChild, nullptr);
}

TEST(PredictionWorldCopy, ReplacingSourceCopyDoesNotInheritOrBreakOldCopiesChild)
{
	CPredictionTestWorld Source, OldCopy, GrandChild, Replacement;
	AddPickup(Source, 1);
	ASSERT_TRUE(OldCopy.CopyWorld(&Source));
	ASSERT_TRUE(GrandChild.CopyWorld(&OldCopy));
	auto *pOld = CGameWorld::CEntityIterator(&OldCopy, CGameWorld::ENTTYPE_PICKUP).Next();
	auto *pGrandChild = CGameWorld::CEntityIterator(&GrandChild, CGameWorld::ENTTYPE_PICKUP).Next();
	ASSERT_NE(pOld, nullptr);
	ASSERT_NE(pGrandChild, nullptr);
	ASSERT_TRUE(Replacement.CopyWorld(&Source));
	auto *pReplacement = CGameWorld::CEntityIterator(&Replacement, CGameWorld::ENTTYPE_PICKUP).Next();
	ASSERT_NE(pReplacement, nullptr);
	EXPECT_EQ(pReplacement->m_pChild, nullptr);
	EXPECT_EQ(pOld->m_pParent, nullptr);
	EXPECT_EQ(pOld->m_pChild, pGrandChild);
	EXPECT_EQ(pGrandChild->m_pParent, pOld);
	EXPECT_EQ(GrandChild.m_pParent, &OldCopy);
}

TEST(PredictionWorldCopy, DestroyingNativeParentClearsEntityAndWorldBorrowedReferences)
{
	CPredictionTestWorld Copy;
	auto Source = std::make_unique<CPredictionTestWorld>();
	AddPickup(*Source, 1);
	ASSERT_TRUE(Copy.CopyWorld(Source.get()));
	auto *pCopy = CGameWorld::CEntityIterator(&Copy, CGameWorld::ENTTYPE_PICKUP).Next();
	ASSERT_NE(pCopy, nullptr);
	Source.reset();
	EXPECT_EQ(Copy.m_pParent, nullptr);
	EXPECT_FALSE(Copy.m_IsValidCopy);
	EXPECT_EQ(pCopy->m_pParent, nullptr);
	Copy.Clear();
	EXPECT_EQ(CGameWorld::CEntityIterator(&Copy, CGameWorld::ENTTYPE_PICKUP).Next(), nullptr);
}

TEST(PredictionWorldCopy, RemovingCurrentCopyEntityKeepsOriginalDestroyTickPropagation)
{
	CPredictionTestWorld Source, Copy;
	auto *pSource = AddPickup(Source, 1);
	ASSERT_TRUE(Copy.CopyWorld(&Source));
	auto *pCopy = CGameWorld::CEntityIterator(&Copy, CGameWorld::ENTTYPE_PICKUP).Next();
	ASSERT_NE(pCopy, nullptr);
	Copy.m_GameTick = 150;
	delete pCopy;
	EXPECT_EQ(pSource->DestroyTick(), 150);
	EXPECT_EQ(pSource->m_pChild, nullptr);
	EXPECT_EQ(CGameWorld::CEntityIterator(&Copy, CGameWorld::ENTTYPE_PICKUP).Next(), nullptr);
}

TEST(PredictionWorldCopy, CleanCopyRemovalDoesNotPropagateDestroyTick)
{
	CPredictionTestWorld Source, Copy;
	auto *pSource = AddPickup(Source, 1);
	ASSERT_TRUE(Copy.CopyWorldClean(&Source));
	auto *pCopy = CGameWorld::CEntityIterator(&Copy, CGameWorld::ENTTYPE_PICKUP).Next();
	ASSERT_NE(pCopy, nullptr);
	Copy.m_GameTick = 150;
	delete pCopy;
	EXPECT_EQ(pSource->DestroyTick(), -1);
	EXPECT_EQ(pSource->m_pChild, nullptr);
}

TEST(PredictionWorldCopy, FastInputRemovalUpdatesSnapshotWithoutChangingRegularOrPreviousItems)
{
	CPredictionCollisionMap Map;
	Map.SetGameTile(0, 0, TILE_CP);
	CLayers Layers;
	Layers.Init(&Map, false);
	CCollision Collision;
	Collision.Init(&Layers);
	CPredictionTestWorld Snapshot, Regular, FastInput;
	CPredictionRenderFrame Previous;
	Snapshot.Init(&Collision, Snapshot.TuningList(), nullptr);
	Snapshot.m_GameTick = 98;
	auto *pSnapshot = AddPickup(Snapshot, 41);
	pSnapshot->Tick();
	ASSERT_TRUE(pSnapshot->InDDNetTile());
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(Snapshot));
	Regular.m_GameTick = 104;
	ASSERT_TRUE(FastInput.ForkFastInput(Regular));
	ASSERT_TRUE(FastInput.CaptureRenderFrame(Previous));
	auto *pRegular = Regular.GetEntity(41, CGameWorld::ENTTYPE_PICKUP);
	auto *pFast = FastInput.GetEntity(41, CGameWorld::ENTTYPE_PICKUP);
	ASSERT_NE(pRegular, nullptr);
	ASSERT_NE(pFast, nullptr);
	ASSERT_EQ(Previous.Pickups().size(), 1u);
	EXPECT_EQ(Previous.Pickups()[0].m_Current.m_Y, 16);
	EXPECT_EQ(pFast->m_pChild, nullptr);

	FastInput.m_GameTick = 105;
	pFast->Destroy();
	EXPECT_EQ(pSnapshot->DestroyTick(), 105);
	EXPECT_EQ(pRegular->DestroyTick(), -1);
	EXPECT_EQ(Previous.Pickups()[0].m_Current.m_Y, 16);
	EXPECT_EQ(Previous.GameTick(), 104);
	EXPECT_EQ(Regular.GameTick(), 104);
	pSnapshot->SetLastRenderTick(100);
	ASSERT_TRUE(Regular.TryResumePrediction(Snapshot, SERVER_TICK_SPEED));
	EXPECT_EQ(pRegular->DestroyTick(), 105);
	EXPECT_EQ(pRegular->LastRenderTick(), 100);
}

TEST(PredictionWorldCopy, RenderTimesPropagateOnResumeOnlyAndDiscardChildSideEdits)
{
	CPredictionTestWorld Snapshot, Regular, Child;
	auto *pSource = AddPickup(Snapshot, 10);
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(Snapshot));
	ASSERT_TRUE(Child.CopyWorldKeepingEvents(Regular));
	auto *pRegular = Regular.GetEntity(10, CGameWorld::ENTTYPE_PICKUP);
	auto *pChild = Child.GetEntity(10, CGameWorld::ENTTYPE_PICKUP);
	ASSERT_NE(pRegular, nullptr);
	ASSERT_NE(pChild, nullptr);
	pSource->SetLastRenderTick(95);
	pSource->SetLastRenderTick(96);
	EXPECT_EQ(pRegular->LastRenderTick(), -1);
	ASSERT_TRUE(Regular.TryResumePrediction(Snapshot, SERVER_TICK_SPEED));
	EXPECT_EQ(pRegular->LastRenderTick(), 96);
	EXPECT_EQ(pChild->LastRenderTick(), -1);
	ASSERT_TRUE(Child.TryResumePrediction(Regular, SERVER_TICK_SPEED));
	EXPECT_EQ(pChild->LastRenderTick(), 96);

	pRegular->SetDestroyTick(112);
	pRegular->SetLastRenderTick(99);
	ASSERT_TRUE(Regular.TryResumePrediction(Snapshot, SERVER_TICK_SPEED));
	EXPECT_EQ(pRegular->DestroyTick(), -1);
	EXPECT_EQ(pRegular->LastRenderTick(), 96);
	ASSERT_TRUE(Regular.TryResumePrediction(Snapshot, SERVER_TICK_SPEED));
	EXPECT_EQ(pRegular->LastRenderTick(), 96);
}

TEST(PredictionWorldCopy, ResumeDoesNotAssignSourceTimesToReusedSlots)
{
	CPredictionTestWorld Snapshot, Regular;
	auto *pSource = AddPickup(Snapshot, 7);
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(Snapshot));
	auto *pOld = Regular.GetEntity(7, CGameWorld::ENTTYPE_PICKUP);
	ASSERT_NE(pOld, nullptr);
	const void *pSlot = pOld;
	pSource->SetLastRenderTick(89);
	pOld->Destroy();
	CPickupData Data{};
	Data.m_Pos = vec2(120, 40);
	Data.m_Type = POWERUP_HEALTH;
	Regular.SpawnPickup(7, Data);
	auto *pNew = Regular.GetEntity(7, CGameWorld::ENTTYPE_PICKUP);
	ASSERT_NE(pNew, nullptr);
	ASSERT_EQ(static_cast<const void *>(pNew), pSlot);
	ASSERT_EQ(pNew->m_pParent, nullptr);
	ASSERT_TRUE(Regular.TryResumePrediction(Snapshot, SERVER_TICK_SPEED));
	EXPECT_EQ(pNew->LastRenderTick(), -1);
	EXPECT_EQ(pNew->DestroyTick(), -1);
}

TEST(PredictionWorldCopy, ReplacingSnapshotIdCancelsResumeAndSeversOldForkWriteback)
{
	CPredictionTestWorld Snapshot, Regular, FastInput;
	auto *pOriginal = AddPickup(Snapshot, 5);
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(Snapshot));
	ASSERT_TRUE(FastInput.ForkFastInput(Regular));
	ASSERT_TRUE(Regular.CanResumePrediction(Snapshot, SERVER_TICK_SPEED));
	pOriginal->Destroy();
	EXPECT_FALSE(Regular.CanResumePrediction(Snapshot, SERVER_TICK_SPEED));
	auto *pReplacement = AddPickup(Snapshot, 5, vec2(80, 50));
	EXPECT_FALSE(Regular.TryResumePrediction(Snapshot, SERVER_TICK_SPEED));

	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(Snapshot));
	auto *pOld = FastInput.GetEntity(5, CGameWorld::ENTTYPE_PICKUP);
	ASSERT_NE(pOld, nullptr);
	EXPECT_EQ(pOld->m_pParent, nullptr);
	FastInput.m_GameTick = 106;
	pOld->Destroy();
	EXPECT_EQ(pReplacement->DestroyTick(), -1);
	ASSERT_NE(pReplacement->m_pChild, nullptr);
	EXPECT_EQ(pReplacement->m_pChild->m_Pos, vec2(80, 50));
}

TEST(PredictionWorldCopy, ResumeRejectsUnplayedExpiredOrNewlyGeneratedEvents)
{
	CPredictionTestWorld Snapshot, Regular;
	Snapshot.m_WorldConfig.m_PredictEvents = true;
	Regular.m_PredictedEvents.Append({NETEVENTTYPE_SOUNDWORLD, vec2(4, 8), 0, Snapshot.GameTick(), SOUND_GUN_FIRE});
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(Snapshot));
	EXPECT_FALSE(Regular.TryResumePrediction(Snapshot, SERVER_TICK_SPEED));
	ASSERT_EQ(Regular.m_PredictedEvents.Entries().size(), 1u);
	Regular.m_PredictedEvents.Process(Regular.m_PredictedEvents.Entries().front().m_Tick, SERVER_TICK_SPEED, [](const auto &) { return true; });
	Regular.m_GameTick = Snapshot.GameTick() + 3 * SERVER_TICK_SPEED;
	ASSERT_TRUE(Regular.TryResumePrediction(Snapshot, SERVER_TICK_SPEED));
	ASSERT_EQ(Snapshot.m_PredictedEvents.Entries().size(), 1u);
	EXPECT_TRUE(Snapshot.m_PredictedEvents.Entries().front().m_Handled);
	Regular.m_GameTick++;
	EXPECT_FALSE(Regular.CanResumePrediction(Snapshot, SERVER_TICK_SPEED));

	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(Snapshot));
	ASSERT_TRUE(Regular.CanResumePrediction(Snapshot, SERVER_TICK_SPEED));
	Regular.CreatePredictedEvent({NETEVENTTYPE_SOUNDWORLD, vec2(4, 8), 0, Snapshot.GameTick(), SOUND_GUN_FIRE});
	EXPECT_FALSE(Regular.CanResumePrediction(Snapshot, SERVER_TICK_SPEED));
}

TEST(PredictionWorldCopy, SnapshotClockOrWorldRulesChangingForcesFullReplay)
{
	CPredictionTestWorld Snapshot, Regular;
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(Snapshot));
	ASSERT_TRUE(Regular.CanResumePrediction(Snapshot, SERVER_TICK_SPEED));
	Snapshot.m_WorldConfig.m_PredictWeapons = true;
	EXPECT_FALSE(Regular.TryResumePrediction(Snapshot, SERVER_TICK_SPEED));
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(Snapshot));
	ASSERT_TRUE(Regular.CanResumePrediction(Snapshot, SERVER_TICK_SPEED));
	Snapshot.m_GameTick++;
	EXPECT_FALSE(Regular.TryResumePrediction(Snapshot, SERVER_TICK_SPEED));
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(Snapshot));
	Snapshot.Clear();
	EXPECT_FALSE(Regular.TryResumePrediction(Snapshot, SERVER_TICK_SPEED));
}

TEST(PredictionWorldCopy, NullAndSelfCopyRemainNoOps)
{
	CPredictionTestWorld World;
	auto *pEntity = AddPickup(World, 1);
	ASSERT_TRUE(World.CopyWorld(&World));
	ASSERT_TRUE(World.CopyWorldClean(&World));
	ASSERT_TRUE(World.CopyWorld(nullptr));
	ASSERT_TRUE(World.CopyWorldClean(nullptr));
	EXPECT_EQ(CGameWorld::CEntityIterator(&World, CGameWorld::ENTTYPE_PICKUP).Next(), pEntity);
	EXPECT_EQ(pEntity->GetId(), 1);
	EXPECT_EQ(World.m_GameTick, 100);
	EXPECT_EQ(World.m_pParent, nullptr);
	EXPECT_EQ(World.m_pChild, nullptr);
}

TEST(PredictionWorldCopy, RegularPredictionProcessesEventsWithoutAllocatingAnUnusedCopy)
{
	CPredictionTestWorld Predicted, Regular;
	Regular.m_GameTick = 80;
	AddPickup(Predicted, 3);
	int HandledTick = -1;
	bool Success;
	bool Allocated;
	{
		CPredictionAllocationFailure Failure;
		Success = QmFinishRegularPredictionTick(Predicted, Regular, Predicted.GameTick(), [&](int Tick) { HandledTick = Tick; }, false);
		Allocated = Failure.Triggered();
	}
	EXPECT_TRUE(Success);
	EXPECT_FALSE(Allocated);
	EXPECT_EQ(HandledTick, Predicted.GameTick());
	EXPECT_EQ(Regular.GameTick(), 80);
	EXPECT_EQ(CGameWorld::CEntityIterator(&Regular, CGameWorld::ENTTYPE_PICKUP).Next(), nullptr);
}

TEST(PredictionWorldCopy, FastInputRepredictionPlaysEachHammerSwingAndHitOnce)
{
	CPredictionTestWorld Predicted, FastInput;
	Predicted.m_WorldConfig.m_PredictEvents = true;
	const int SwingTick = Predicted.GameTick();
	const vec2 AttackerPos(64, 32);
	const vec2 HitPos(88, 32);
	const std::vector<int> vSwingEvents{NETEVENTTYPE_SOUNDWORLD, NETEVENTTYPE_HAMMERHIT};
	auto Swing = [&] {
		Predicted.CreatePredictedEvent({NETEVENTTYPE_SOUNDWORLD, AttackerPos, 2, Predicted.GameTick(), SOUND_HAMMER_FIRE});
		Predicted.CreatePredictedHammerHitEvent(HitPos, 2, 3);
	};
	std::vector<int> vPlayed;
	auto PlayEvents = [&](int Tick) {
		Predicted.m_PredictedEvents.Process(Tick, SERVER_TICK_SPEED, [&](const CGameWorld::CPredictedEvent &Event) {
			vPlayed.push_back(Event.m_EventId);
			return true;
		});
	};

	Swing();
	ASSERT_TRUE(QmFinishRegularPredictionTick(Predicted, FastInput, SwingTick, PlayEvents));
	ASSERT_EQ(vPlayed, vSwingEvents);
	vPlayed.clear();
	FastInput.m_GameTick++;
	ASSERT_TRUE(QmFinishRegularPredictionTick(FastInput, FastInput, SwingTick, PlayEvents));
	FastInput.m_PredictedEvents.Clear();
	ASSERT_EQ(Predicted.GameTick(), SwingTick);

	Swing();
	ASSERT_TRUE(QmFinishRegularPredictionTick(Predicted, FastInput, SwingTick, PlayEvents));
	EXPECT_TRUE(vPlayed.empty());

	// 同一位置的下一次挥锤仍要触发挥锤声和命中特效。
	Predicted.m_GameTick += SERVER_TICK_SPEED;
	Swing();
	ASSERT_TRUE(QmFinishRegularPredictionTick(Predicted, FastInput, Predicted.GameTick(), PlayEvents));
	EXPECT_EQ(vPlayed, vSwingEvents);
}

namespace
{
	class PredictedHammerPlayback : public ::testing::Test
	{
		const int m_OldSound = g_Config.m_SndEnable;

	protected:
		CPredictionTestWorld m_World;
		int m_Swings = 0;
		int m_Hits = 0;

		void SetUp() override
		{
			g_Config.m_SndEnable = 1;
			m_World.m_WorldConfig.m_PredictEvents = true;
		}

		void TearDown() override { g_Config.m_SndEnable = m_OldSound; }

		void Swing(int Tick, int Fire, int Attacker = 2, int Target = 3, float X = 64.0f)
		{
			m_World.m_GameTick = Tick;
			m_World.CreatePredictedSound(vec2(X, 32), SOUND_HAMMER_FIRE, Attacker, Fire);
			m_World.CreatePredictedHammerHitEvent(vec2(X + 22, 32), Attacker, Target, Fire);
		}

		void Play()
		{
			m_World.m_PredictedEvents.Process(m_World.GameTick(), SERVER_TICK_SPEED, [&](const CGameWorld::CPredictedEvent &Event) {
				if(Event.m_EventId == NETEVENTTYPE_SOUNDWORLD)
					++m_Swings;
				if(Event.m_EventId == NETEVENTTYPE_HAMMERHIT)
					++m_Hits;
				return true;
			});
		}

		bool ConfirmSwing(int Tick)
		{
			return m_World.CheckPredictedEventHandled({NETEVENTTYPE_SOUNDWORLD, vec2(64, 32), -1, Tick, SOUND_HAMMER_FIRE});
		}
	};
}

TEST_F(PredictedHammerPlayback, CorrectedTickAndPositionKeepOneSwingAndOneHitAcrossWorldRestore)
{
	Swing(100, 1);
	Play();
	CPredictionTestWorld Saved;
	ASSERT_TRUE(Saved.CopyWorldClean(&m_World));
	ASSERT_TRUE(m_World.CopyWorld(&Saved));
	Swing(101, 1, 2, 3, 70);
	Play();
	Swing(99, 1);
	Play();
	EXPECT_EQ(m_Swings, 1);
	EXPECT_EQ(m_Hits, 1);
}

TEST_F(PredictedHammerPlayback, NewPressAndOtherTargetsOrAttackersKeepTheirOwnFeedback)
{
	Swing(100, 1);
	Swing(100, 1, 2, 4);
	Swing(100, 1, 5, 3);
	Play();
	EXPECT_EQ(m_Swings, 2);
	EXPECT_EQ(m_Hits, 3);
	Swing(101, 3);
	Play();
	EXPECT_EQ(m_Swings, 3);
	EXPECT_EQ(m_Hits, 4);
	Swing(120, 3);
	Play();
	EXPECT_EQ(m_Swings, 4);
	EXPECT_EQ(m_Hits, 5);
}

TEST_F(PredictedHammerPlayback, DirectInputAndReplayWithReleaseInSamePacketPlayOnceAcrossCounterWrap)
{
	m_World.m_WorldConfig.m_PredictWeapons = true;
	m_World.m_WorldConfig.m_InfiniteAmmo = true;
	CNetObj_Character Character{};
	Character.m_Weapon = WEAPON_HAMMER;
	Character.m_HookedPlayer = -1;
	Character.m_X = 64;
	Character.m_Y = 64;
	auto *pAttacker = new CCharacter(&m_World, 0, &Character);
	m_World.InsertEntity(pAttacker);
	Character.m_X += 36;
	m_World.InsertEntity(new CCharacter(&m_World, 1, &Character));

	CNetObj_PlayerInput Input{};
	Input.m_TargetX = 1;
	Input.m_Fire = INPUT_STATE_MASK - 1;
	pAttacker->SetInput(&Input);
	pAttacker->OnDirectInput(&Input);
	CPredictionTestWorld Before;
	ASSERT_TRUE(Before.CopyWorldClean(&m_World));
	Input.m_Fire = INPUT_STATE_MASK;
	pAttacker->OnDirectInput(&Input);
	Play();
	ASSERT_EQ(m_Swings, 1);
	ASSERT_EQ(m_Hits, 1);

	Before.m_PredictedEvents.CopyFrom(m_World.m_PredictedEvents);
	ASSERT_TRUE(m_World.CopyWorld(&Before));
	++m_World.m_GameTick;
	Input.m_Fire = 0;
	pAttacker = m_World.GetCharacterById(0);
	ASSERT_NE(pAttacker, nullptr);
	pAttacker->OnDirectInput(&Input);
	Play();
	EXPECT_EQ(m_Swings, 1);
	EXPECT_EQ(m_Hits, 1);
}

TEST_F(PredictedHammerPlayback, TwoNearbySwingsCanConfirmTwoAnonymousHits)
{
	Swing(100, 1);
	Swing(100, 1, 5, 3);
	Play();
	ASSERT_TRUE(ConfirmSwing(102));
	ASSERT_TRUE(ConfirmSwing(102));
	EXPECT_TRUE(m_World.CheckPredictedHammerHitHandledLoose(-1, vec2(86, 32), 102));
	EXPECT_TRUE(m_World.CheckPredictedHammerHitHandledLoose(-1, vec2(86, 32), 102));
	EXPECT_FALSE(m_World.CheckPredictedHammerHitHandledLoose(-1, vec2(86, 32), 102));
}

TEST_F(PredictedHammerPlayback, UnknownAttackerNeedsMatchingSwingInThisSnapshotAndConsumesOnlyOneHit)
{
	Swing(100, 1);
	Play();
	const vec2 Pos(89, 32);
	EXPECT_FALSE(m_World.CheckPredictedHammerHitHandledLoose(-1, Pos, 102));
	ASSERT_TRUE(ConfirmSwing(102));
	EXPECT_FALSE(m_World.CheckPredictedHammerHitHandledLoose(-1, Pos, 103));
	EXPECT_FALSE(m_World.CheckPredictedHammerHitHandledLoose(-1, vec2(200, 32), 102));
	EXPECT_FALSE(m_World.CheckPredictedHammerHitHandledLoose(4, Pos, 102));
	EXPECT_FALSE(m_World.CheckPredictedHammerHitHandledLoose(-1, Pos, 102, nullptr, 4));
	EXPECT_TRUE(m_World.CheckPredictedHammerHitHandledLoose(-1, Pos, 102));
	EXPECT_FALSE(m_World.CheckPredictedHammerHitHandledLoose(-1, Pos, 102));
	Swing(101, 1, 2, 3, 67);
	Play();
	EXPECT_EQ(m_Swings, 1);
	EXPECT_EQ(m_Hits, 1);
}

TEST_F(PredictedHammerPlayback, EarlierServerTickRecognizesOnlyAlreadyPlayedNearbyPrediction)
{
	Swing(101, 1);
	EXPECT_FALSE(ConfirmSwing(100));
	Play();
	EXPECT_FALSE(ConfirmSwing(90));
	ASSERT_TRUE(ConfirmSwing(100));
	EXPECT_TRUE(m_World.CheckPredictedHammerHitHandledLoose(-1, vec2(86, 32), 100));
}

TEST_F(PredictedHammerPlayback, LooseConfirmationBeforePlaybackDelegatesOnceToSnapshot)
{
	Swing(100, 1);
	bool Unplayed = false;
	ASSERT_TRUE(m_World.CheckPredictedHammerHitHandledLoose(2, vec2(88, 32), 102, &Unplayed));
	EXPECT_TRUE(Unplayed);
	Play();
	EXPECT_EQ(m_Hits, 0);
	EXPECT_EQ(m_Swings, 1);
}

TEST(PredictionWorldCopy, SnapshotAfterFastInputForkRecognizesPlayedGunfire)
{
	CPredictionTestWorld Predicted, FastInput;
	Predicted.m_WorldConfig.m_PredictEvents = true;
	const int FireTick = Predicted.GameTick();
	const vec2 Pos(64, 32);
	Predicted.CreatePredictedEvent({NETEVENTTYPE_SOUNDWORLD, Pos, 2, FireTick, SOUND_GUN_FIRE});
	int Played = 0;
	ASSERT_TRUE(QmFinishRegularPredictionTick(Predicted, FastInput, FireTick, [&](int Tick) {
		Predicted.m_PredictedEvents.Process(Tick, SERVER_TICK_SPEED, [&](const CGameWorld::CPredictedEvent &) {
			++Played;
			return true;
		});
	}));
	ASSERT_EQ(Played, 1);
	FastInput.m_GameTick++;
	FastInput.m_PredictedEvents.Clear();

	bool NeedsSnapshotPlayback = true;
	ASSERT_TRUE(Predicted.CheckPredictedEventHandled({NETEVENTTYPE_SOUNDWORLD, Pos, -1, FireTick + 1, SOUND_GUN_FIRE}, &NeedsSnapshotPlayback));
	EXPECT_FALSE(NeedsSnapshotPlayback);
}

namespace
{
	CNetObj_Character CharacterInput()
	{
		CNetObj_Character Input{};
		Input.m_HookedPlayer = -1;
		Input.m_Weapon = WEAPON_HAMMER;
		Input.m_Emote = EMOTE_NORMAL;
		Input.m_Health = 10;
		return Input;
	}
}

namespace
{
	class PredictionAuxiliaryWorld : public testing::Test
	{
	protected:
		CPredictionCollisionMap m_Map;
		CLayers m_Layers;
		CCollision m_Collision;
		CPredictionTestWorld m_Regular;
		CPredictionTestWorld m_Aux;
		CCharacter *m_pLocal = nullptr;
		const int m_Debug = g_Config.m_Debug;
		const int m_EventDebug = g_Config.m_DbgPredictEvents;
		const int m_Delay = g_Config.m_QmUnfreezeLagDelayTicks;

		void SetUp() override
		{
			g_Config.m_Debug = 0;
			g_Config.m_DbgPredictEvents = 0;
			g_Config.m_QmUnfreezeLagDelayTicks = 8;
			m_Layers.Init(&m_Map, false);
			m_Collision.Init(&m_Layers);
			m_Regular.Init(&m_Collision, m_Regular.TuningList(), nullptr);
			m_Aux.m_GameTick = 0;
			m_Regular.TuningList()->m_Gravity = 0.0f;
			m_Regular.m_WorldConfig.m_PredictEvents = true;
			auto Input = CharacterInput();
			Input.m_X = Input.m_Y = 80;
			m_pLocal = new CCharacter(&m_Regular, 0, &Input);
			m_Regular.InsertEntity(m_pLocal);
			m_Regular.CreatePredictedEvent({NETEVENTTYPE_SOUNDWORLD, vec2(80, 80), 0, m_Regular.GameTick(), SOUND_GUN_FIRE});
		}
		void TearDown() override
		{
			g_Config.m_Debug = m_Debug;
			g_Config.m_DbgPredictEvents = m_EventDebug;
			g_Config.m_QmUnfreezeLagDelayTicks = m_Delay;
		}
	};
}

TEST_F(PredictionAuxiliaryWorld, NonpositiveFreezeBoundDoesNotAllocateOrKeepStaleCorrection)
{
	m_pLocal->m_FreezeTime = 5;
	m_pLocal->m_FreezeAccumulation = 0;
	bool Prepared, Allocated;
	{
		CPredictionAllocationFailure Fail;
		Prepared = m_Aux.PredictFreezeCorrection(m_Regular, 0, 8, false);
		Allocated = Fail.Triggered();
	}
	EXPECT_TRUE(Prepared);
	EXPECT_FALSE(Allocated);
	EXPECT_EQ(m_Aux.GetCharacterById(0), nullptr);
	m_pLocal->m_FreezeAccumulation = 4;
	ASSERT_TRUE(m_Aux.PredictFreezeCorrection(m_Regular, 0, 8, false));
	ASSERT_NE(m_Aux.GetCharacterById(0), nullptr);
	m_pLocal->m_FreezeTime = 0;
	ASSERT_TRUE(m_Aux.PredictFreezeCorrection(m_Regular, 0, 8, false));
	EXPECT_EQ(m_Aux.GetCharacterById(0), nullptr);
	ASSERT_TRUE(m_Aux.PredictFreezeCorrection(m_Regular, 0, 8, true));
	EXPECT_EQ(m_Aux.GameTick(), m_Regular.GameTick() + 8);
}

TEST_F(PredictionAuxiliaryWorld, UnfreezeFinishesAccumulationWithoutReplayingVisibleEffects)
{
	m_pLocal->m_FreezeTime = 3;
	m_pLocal->m_FreezeAccumulation = 3;
	m_pLocal->m_AliveAccumulation = 0;
	ASSERT_TRUE(m_Aux.PredictFreezeCorrection(m_Regular, 0, 8, false));
	ASSERT_NE(m_Aux.GetCharacterById(0), nullptr);
	// 前两步冻结，第三步解冻后首次累计为 2，其余五步只累计。
	EXPECT_EQ(m_Aux.GameTick(), m_Regular.GameTick() + 3);
	EXPECT_EQ(m_Aux.GetCharacterById(0)->m_AliveAccumulation, 7);
	EXPECT_EQ(m_pLocal->m_AliveAccumulation, 0);
	EXPECT_EQ(m_pLocal->m_FreezeTime, 3);
	EXPECT_TRUE(m_Aux.m_PredictedEvents.Entries().empty());
	m_Aux.CreatePredictedHammerHitEvent(vec2(80, 80), 0, 1);
	EXPECT_TRUE(m_Aux.m_PredictedEvents.Entries().empty());
	ASSERT_EQ(m_Regular.m_PredictedEvents.Entries().size(), 1u);
	EXPECT_FALSE(m_Regular.m_PredictedEvents.Entries().front().m_Handled);
	EXPECT_TRUE(m_Regular.m_WorldConfig.m_PredictEvents);
}

TEST_F(PredictionAuxiliaryWorld, SmoothingSuppressesEventHistoryAndPracticeStillReceivesIt)
{
	ASSERT_TRUE(m_Aux.CopyWorldForSimulation(m_Regular));
	m_Aux.CreatePredictedHammerHitEvent(vec2(80, 80), 0, 1);
	EXPECT_TRUE(m_Aux.m_PredictedEvents.Entries().empty());
	ASSERT_TRUE(m_Aux.CopyWorldClean(&m_Regular));
	ASSERT_EQ(m_Aux.m_PredictedEvents.Entries().size(), 1u);
	EXPECT_TRUE(m_Aux.m_WorldConfig.m_PredictEvents);
	EXPECT_FALSE(m_Aux.m_PredictedEvents.Entries().front().m_Handled);
}

TEST_F(PredictionAuxiliaryWorld, FastInputRequiresOriginalSourceEndTickAndUnchangedSwitches)
{
	ASSERT_TRUE(m_Aux.ForkFastInput(m_Regular));
	const int Tick = m_Regular.GameTick() + 1;
	m_Aux.m_GameTick = Tick;
	m_Aux.Tick();
	EXPECT_TRUE(m_Aux.m_PredictedEvents.Entries().empty());
	EXPECT_EQ(m_Aux.FastInputReuse(m_Regular, Tick), CGameWorld::EPredictionReuse::COMPLETE);
	EXPECT_EQ(m_Aux.FastInputReuse(m_Regular, Tick + 1), CGameWorld::EPredictionReuse::NONE);
	EXPECT_FALSE(m_Aux.CanResumePrediction(m_Regular, SERVER_TICK_SPEED));
	ASSERT_NE(m_Aux.GetCharacterById(0), nullptr);
	m_Aux.GetCharacterById(0)->Destroy();
	EXPECT_EQ(m_Aux.FastInputReuse(m_Regular, Tick), CGameWorld::EPredictionReuse::NONE);
	ASSERT_TRUE(m_Aux.ForkFastInput(m_Regular));
	m_Aux.m_GameTick = Tick;
	m_Aux.Tick();
	ASSERT_EQ(m_Aux.FastInputReuse(m_Regular, Tick), CGameWorld::EPredictionReuse::COMPLETE);
	m_Regular.EditSwitchers().resize(1);
	EXPECT_EQ(m_Aux.FastInputReuse(m_Regular, Tick), CGameWorld::EPredictionReuse::NONE);
	ASSERT_TRUE(m_Aux.ForkFastInput(m_Regular));
	m_Aux.m_GameTick = Tick;
	m_Aux.Tick();
	ASSERT_EQ(m_Aux.FastInputReuse(m_Regular, Tick), CGameWorld::EPredictionReuse::COMPLETE);
	m_pLocal->Destroy();
	EXPECT_EQ(m_Aux.FastInputReuse(m_Regular, Tick), CGameWorld::EPredictionReuse::NONE);
}

TEST(PredictionRenderFrame, RegularPositionAndFreezeStayIndependentOfFastInputCore)
{
	CCharacterCore Core;
	Core.Reset();
	Core.m_Pos = vec2(64.25f, 29.5f);
	Core.m_FreezeEnd = -1;
	Core.m_LiveFrozen = true;
	const auto Regular = SRegularPrediction::Capture(Core);
	Core.Reset();
	EXPECT_EQ(Regular.m_Pos, vec2(64.25f, 29.5f));
	EXPECT_EQ(Regular.m_FreezeEnd, -1);
	EXPECT_TRUE(Regular.m_LiveFrozen);
}

TEST(PredictionWorldCharacters, OnlineInterpolationOmitsSimulationStateAndPracticeKeepsActors)
{
	CPredictionTestWorld Source, Current, ExistingChild;
	CPredictionRenderFrame Previous;
	auto Input = CharacterInput();
	Input.m_X = 60;
	Source.InsertEntity(new CCharacter(&Source, 4, &Input));
	AddPickup(Source, 3, vec2(20, 12));
	Source.EditSwitchers().resize(3);
	Source.m_PredictedEvents.Append({NETEVENTTYPE_SOUNDWORLD, vec2(4, 8), 0, Source.GameTick(), SOUND_GUN_FIRE});
	ASSERT_TRUE(ExistingChild.CopyWorld(&Source));
	ASSERT_TRUE(Source.CaptureRenderFrame(Previous));
	EXPECT_EQ(Previous.FindPreviousCharacter(4), nullptr);
	EXPECT_TRUE(Previous.Pickups().empty());
	EXPECT_EQ(Source.m_pChild, &ExistingChild);

	ASSERT_TRUE(Source.PublishPracticeFrame(Previous, &Current));
	EXPECT_EQ(Source.m_pChild, &ExistingChild);
	ASSERT_NE(Previous.FindPreviousCharacter(4), nullptr);
	EXPECT_NE(&Previous.FindPreviousCharacter(4)->m_Pos, &Source.GetCharacterById(4)->Core()->m_Pos);
	EXPECT_EQ(Previous.FindPreviousCharacter(4)->m_Pos, vec2(60, 0));
	EditCharacterCore(Source.GetCharacterById(4), [](CCharacterCore &Core) { Core.m_Pos.x = 90; });
	EXPECT_EQ(Previous.FindPreviousCharacter(4)->m_Pos, vec2(60, 0));
	EXPECT_NE(Current.GetCharacterById(4), nullptr);
	EXPECT_NE(Current.GetEntity(3, CGameWorld::ENTTYPE_PICKUP), nullptr);
	EXPECT_EQ(Current.m_PredictedEvents.Entries().size(), 1u);
	EXPECT_EQ(Current.Switchers().size(), 3u);
	ASSERT_TRUE(Source.CaptureRenderFrame(Previous));
	EXPECT_EQ(Previous.FindPreviousCharacter(4), nullptr);
}

TEST(PredictionRenderFrame, MissingPredictionAfterDummySwapDiscardsPreviousViewOnlyOnce)
{
	CPredictionTestWorld World;
	CPredictionRenderFrame Frame;
	CProjectileData Shot{};
	Shot.m_StartTick = 99;
	Shot.m_StartPos = vec2(64, 96);
	Shot.m_StartVel = vec2(1, 0);
	Shot.m_Type = WEAPON_GRENADE;
	World.InsertEntity(new CProjectile(&World, 17, &Shot));
	ASSERT_TRUE(World.CaptureRenderFrame(Frame));
	ASSERT_EQ(Frame.Projectiles().size(), 1u);
	Frame.BeginViewChange();
	EXPECT_TRUE(Frame.DiscardUnpublishedView(false));
	EXPECT_TRUE(Frame.Projectiles().empty());
	EXPECT_EQ(Frame.GameTick(), 0);
	EXPECT_FALSE(Frame.DiscardUnpublishedView(false));
	EXPECT_NE(World.GetEntity(17, CGameWorld::ENTTYPE_PROJECTILE), nullptr);
}

TEST(PredictionRenderFrame, SameTickSwapRequiresCompletedPredictionAndLeavesPracticeInControl)
{
	CPredictionTestWorld World;
	CPredictionRenderFrame Frame;
	auto Input = CharacterInput();
	World.InsertEntity(new CCharacter(&World, 4, &Input));
	ASSERT_TRUE(World.CaptureRenderFrame(Frame));
	Frame.BeginViewChange();
	ASSERT_TRUE(World.CaptureRenderFrame(Frame));
	// 单独保存上一 tick 后，后续模拟仍可能失败。
	ASSERT_TRUE(Frame.DiscardUnpublishedView(false));

	Frame.BeginViewChange();
	ASSERT_TRUE(World.CaptureRenderFrame(Frame));
	Frame.ConfirmView();
	EXPECT_FALSE(Frame.DiscardUnpublishedView(false));
	EXPECT_EQ(Frame.GameTick(), World.GameTick());

	Frame.BeginViewChange();
	ASSERT_TRUE(World.PublishPracticeFrame(Frame, nullptr));
	EXPECT_FALSE(Frame.DiscardUnpublishedView(true));
	EXPECT_FALSE(Frame.DiscardUnpublishedView(false));
	EXPECT_NE(Frame.FindPreviousCharacter(4), nullptr);
}

TEST(PredictionRenderFrame, PracticeUsesFirstLinkedCharacterAndKeepsTheSimulationIndex)
{
	CPredictionTestWorld World;
	CPredictionRenderFrame Frame;
	auto Input = CharacterInput();
	Input.m_X = 56;
	World.InsertEntity(new CCharacter(&World, 4, &Input), true);
	Input.m_X = 88;
	auto *pRegistered = new CCharacter(&World, 4, &Input);
	World.InsertEntity(pRegistered, true);
	ASSERT_EQ(World.GetCharacterById(4), pRegistered);
	ASSERT_TRUE(World.PublishPracticeFrame(Frame, &World));
	ASSERT_NE(Frame.FindPreviousCharacter(4), nullptr);
	EXPECT_EQ(Frame.FindPreviousCharacter(4)->m_Pos, vec2(56, 0));
	EXPECT_EQ(Frame.FindPreviousCharacter(-1), nullptr);
	EXPECT_EQ(Frame.FindPreviousCharacter(MAX_CLIENTS), nullptr);
	EXPECT_EQ(World.GetCharacterById(4), pRegistered);
	World.Clear();
	EXPECT_EQ(Frame.FindPreviousCharacter(4)->m_Pos, vec2(56, 0));
}

TEST(PredictionWorldCharacters, CopyRegistersFirstDuplicateAndSnapshotRegistersLast)
{
	CPredictionTestWorld Source, Copy;
	auto Input = CharacterInput();
	Input.m_X = 48;
	Source.InsertEntity(new CCharacter(&Source, 5, &Input), true);
	Input.m_X = 120;
	Source.InsertEntity(new CCharacter(&Source, 5, &Input), true);
	ASSERT_TRUE(Copy.CopyWorld(&Source));
	ASSERT_NE(Copy.GetCharacterById(5), nullptr);
	EXPECT_EQ(Copy.GetCharacterById(5)->m_Pos, vec2(48, 0));
	EXPECT_EQ(Copy.m_Core.m_apCharacters[5], Copy.GetCharacterById(5)->Core());
	EXPECT_TRUE(Copy.CharacterIds().contains(5));

	Copy.NetObjBegin(CTeamsCore{}, 0);
	{
		CGameWorld::CEntityIterator Iterator(&Copy, CGameWorld::ENTTYPE_CHARACTER);
		while(CEntity *pEntity = Iterator.Next())
			pEntity->Keep();
	}
	ASSERT_TRUE(Copy.NetObjEnd());
	ASSERT_NE(Copy.GetCharacterById(5), nullptr);
	EXPECT_EQ(Copy.GetCharacterById(5)->m_Pos, vec2(120, 0));
	EXPECT_EQ(Copy.m_Core.m_apCharacters[5], Copy.GetCharacterById(5)->Core());
	EXPECT_TRUE(Copy.CharacterIds().contains(5));
	ASSERT_NE(Copy.GetEntity(5, CGameWorld::ENTTYPE_CHARACTER), nullptr);
	EXPECT_EQ(Copy.GetEntity(5, CGameWorld::ENTTYPE_CHARACTER)->m_Pos, vec2(48, 0));
}

TEST(PredictionRenderFrame, MovingPickupKeepsEarliestSameIdEvenWhenThatPickupIsStatic)
{
	CPredictionCollisionMap Map;
	Map.SetGameTile(1, 0, TILE_CP);
	CLayers Layers;
	Layers.Init(&Map, false);
	CCollision Collision;
	Collision.Init(&Layers);
	for(const int Count : {0, 32})
	{
		CPredictionTestWorld World;
		World.Init(&Collision, World.TuningList(), nullptr);
		World.m_GameTick = 98;
		auto *pFirst = AddPickup(World, 41, vec2(120.75f, 27.25f));
		for(int Id = 0; Id < Count; ++Id)
			AddPickup(World, Id, vec2(320, 128));
		auto *pMoving = AddPickup(World, 41, vec2(48.75f, 16.5f), PICKUPFLAG_ROTATE);
		pMoving->m_Layer = LAYER_SWITCH;
		pMoving->m_Number = 7;
		World.Tick();
		ASSERT_FALSE(pFirst->InDDNetTile());
		ASSERT_TRUE(pMoving->InDDNetTile());

		CPredictionRenderFrame Frame;
		ASSERT_TRUE(World.CaptureRenderFrame(Frame));
		ASSERT_EQ(Frame.Pickups().size(), 1u);
		const auto &Item = Frame.Pickups().front();
		EXPECT_EQ(Item.m_Previous.m_X, 120);
		EXPECT_EQ(Item.m_Previous.m_Y, 27);
		EXPECT_EQ(Item.m_Current.m_X, 48);
		EXPECT_EQ(Item.m_Current.m_Y, 12);
		EXPECT_EQ(Item.m_SwitchNumber, 7);
		EXPECT_EQ(Item.m_Flags, PICKUPFLAG_ROTATE);

		pFirst->m_Pos.x = 2147483648.0f;
		ASSERT_TRUE(World.CaptureRenderFrame(Frame));
		EXPECT_TRUE(Frame.Pickups().empty());
		pFirst->Destroy();
		ASSERT_TRUE(World.CaptureRenderFrame(Frame));
		ASSERT_EQ(Frame.Pickups().size(), 1u);
		EXPECT_EQ(Frame.Pickups().front().m_Previous.m_X, 48);
	}
}

TEST(PredictionRenderFrame, FailedGrowthKeepsOldValuesAndRetryPublishesInSourceOrder)
{
	CPredictionTestWorld Source;
	CPredictionRenderFrame Frame;
	CProjectileData Shot{};
	Shot.m_StartTick = 99;
	Shot.m_StartPos = vec2(64, 96);
	Shot.m_StartVel = vec2(1, 0);
	Shot.m_Type = WEAPON_GRENADE;
	Shot.m_ExtraInfo = true;
	Shot.m_Owner = 3;
	Shot.m_Explosive = true;
	Shot.m_SwitchNumber = 8;
	Source.InsertEntity(new CProjectile(&Source, 17, &Shot));
	ASSERT_TRUE(Source.CaptureRenderFrame(Frame));
	ASSERT_EQ(Frame.Projectiles().size(), 1u);
	const auto *pInitial = Frame.Projectiles().data();
	Source.m_GameTick = 101;
	Source.InsertEntity(new CProjectile(&Source, 15, &Shot));
	CLaserData Beam{};
	Beam.m_StartTick = 101;
	Beam.m_From = vec2(24, 48);
	Beam.m_To = vec2(200, 80);
	Beam.m_Type = LASERTYPE_RIFLE;
	Source.InsertEntity(new CLaser(&Source, 6, &Beam));

	bool Result, Triggered;
	{
		CPredictionAllocationFailure Failure(1);
		Result = Source.CaptureRenderFrame(Frame);
		Triggered = Failure.Triggered();
	}
	ASSERT_TRUE(Triggered);
	EXPECT_FALSE(Result);
	EXPECT_EQ(Frame.GameTick(), 100);
	ASSERT_EQ(Frame.Projectiles().size(), 1u);
	EXPECT_EQ(Frame.Projectiles().data(), pInitial);
	EXPECT_EQ(Frame.Projectiles()[0].m_Id, 17);
	EXPECT_TRUE(Frame.Lasers().empty());

	ASSERT_TRUE(Source.CaptureRenderFrame(Frame));
	{
		CPredictionAllocationFailure Failure;
		Result = Source.CaptureRenderFrame(Frame);
		Triggered = Failure.Triggered();
	}
	EXPECT_TRUE(Result);
	EXPECT_FALSE(Triggered);
	Source.Clear();
	EXPECT_EQ(Frame.GameTick(), 101);
	ASSERT_EQ(Frame.Projectiles().size(), 2u);
	EXPECT_EQ(Frame.Projectiles()[0].m_Id, 15);
	EXPECT_EQ(Frame.Projectiles()[1].m_Id, 17);
	EXPECT_EQ(Frame.Projectiles()[1].m_Data.m_Owner, 3);
	EXPECT_EQ(Frame.Projectiles()[1].m_Data.m_SwitchNumber, 8);
	EXPECT_TRUE(Frame.Projectiles()[1].m_Data.m_Explosive);
	ASSERT_EQ(Frame.Lasers().size(), 1u);
	EXPECT_EQ(Frame.Lasers()[0].m_From, Beam.m_From);
	EXPECT_EQ(Frame.Lasers()[0].m_To, Beam.m_To);
	Frame.Clear();
	EXPECT_EQ(Frame.GameTick(), 0);
	EXPECT_TRUE(Frame.Projectiles().empty());
	EXPECT_TRUE(Frame.Lasers().empty());
}

TEST(PredictionWorldCharacters, ReusedCopiesNotifyOnlyTheirOwnInterferenceTargets)
{
	CPredictionTestWorld Source, Copy;
	auto Input = CharacterInput();
	auto *pLocal = new CCharacter(&Source, 0, &Input);
	Source.InsertEntity(pLocal);
	pLocal->m_IsLocal = true;
	Input.m_X = 20;
	auto *pTarget = new CCharacter(&Source, 1, &Input);
	Source.InsertEntity(pTarget);
	Source.Teams()->Team(0, TEAM_FLOCK);
	Source.Teams()->Team(1, TEAM_FLOCK);
	for(int Iteration = 0; Iteration < 3; ++Iteration)
	{
		ASSERT_TRUE(Copy.CopyWorld(&Source));
		auto *pCopyTarget = Copy.GetCharacterById(1);
		ASSERT_NE(pCopyTarget, nullptr);
		ASSERT_FALSE(pCopyTarget->IsInterfering());
		ASSERT_NE(Copy.m_Core.m_apCharacters[0], nullptr);
		Copy.m_Core.m_apCharacters[0]->TickDeferred();
		EXPECT_TRUE(pCopyTarget->IsInterfering());
		EXPECT_FALSE(pTarget->IsInterfering());
	}
}

TEST(PredictionWorldCharacters, StrongWeakRanksPreserveTiesAndInactiveOrderAcrossReorders)
{
	CPredictionTestWorld Source, World;
	auto Input = CharacterInput();
	const auto Add = [&](int Id, int Rank) {
		CNetObj_DDNetCharacter Extended{};
		Extended.m_Flags = CHARACTERFLAG_WEAPON_HAMMER;
		Extended.m_StrongWeakId = Rank;
		Source.InsertEntity(new CCharacter(&Source, Id, &Input, &Extended));
	};
	Add(64, 63);
	Add(0, MAX_CLIENTS - 1);
	Add(1, 63);
	Add(7, 0);
	Add(2, 64);

	CCharOrder Order;
	Order.GiveStrong(7);
	Order.GiveWeak(0);
	Order.GiveStrong(64);
	Order.GiveWeak(3);
	for(int Pass = 0; Pass < 2; ++Pass)
	{
		ASSERT_TRUE(World.CopyWorld(&Source));
		World.m_GameTick = 200 + Pass;
		World.RefreshStrongWeakOrder(Order);
		// 1 和 64 共用一个强弱编号。1 沿用未提升时的相对顺序。
		EXPECT_EQ(Order.m_Ids[0], 0);
		EXPECT_EQ(Order.m_Ids[1], 2);
		EXPECT_EQ(Order.m_Ids[2], 64);
		EXPECT_EQ(Order.m_Ids[3], 7);
		EXPECT_EQ(Order.m_Ids[4], 1);
		EXPECT_EQ(Order.m_Ids[5], 4);
		EXPECT_EQ(Order.m_Ids.back(), 3);
		World.ReorderCharacters(Order);
		CGameWorld::CEntityIterator Iterator(&World, CGameWorld::ENTTYPE_CHARACTER);
		for(const int Id : {1, 7, 64, 2, 0})
		{
			EXPECT_EQ(Iterator.Next(), World.GetCharacterById(Id));
			EXPECT_EQ(Source.GetCharacterById(Id)->m_pChild, nullptr);
			EXPECT_EQ(Source.GetCharacterById(Id)->DestroyTick(), 200 + Pass);
		}
		EXPECT_EQ(Iterator.Next(), nullptr);
	}
}

TEST(PredictionWorldCharacters, FullRankPermutationNeedsNoAllocationAndIncludesBoundaryIds)
{
	CPredictionTestWorld World;
	auto Input = CharacterInput();
	for(int Id = 0; Id < MAX_CLIENTS; ++Id)
	{
		CNetObj_DDNetCharacter Extended{};
		Extended.m_Flags = CHARACTERFLAG_WEAPON_HAMMER;
		Extended.m_StrongWeakId = Id;
		World.InsertEntity(new CCharacter(&World, Id, &Input, &Extended));
	}

	CCharOrder Order;
	ASSERT_NO_THROW({
		CPredictionAllocationFailure Failure;
		World.RefreshStrongWeakOrder(Order);
		World.ReorderCharacters(Order);
	});
	CGameWorld::CEntityIterator Iterator(&World, CGameWorld::ENTTYPE_CHARACTER);
	for(int Id = 0; Id < MAX_CLIENTS; ++Id)
	{
		EXPECT_EQ(Order.m_Ids[Id], MAX_CLIENTS - 1 - Id);
		EXPECT_EQ(Iterator.Next(), World.GetCharacterById(Id));
	}
	EXPECT_EQ(Iterator.Next(), nullptr);
}

TEST(PredictionWorldCharacters, UnregisteredCharacterCopyDestructionKeepsCanonicalCharacter)
{
	CPredictionTestWorld World;
	auto Input = CharacterInput();
	auto *pSource = new CCharacter(&World, 0, &Input);
	World.InsertEntity(pSource);
	{
		CCharacter Copy(*pSource);
		EXPECT_EQ(Copy.NextEntity(), nullptr);
		EXPECT_EQ(Copy.PreviousEntity(), nullptr);
	}
	EXPECT_EQ(World.GetCharacterById(0), pSource);
	EXPECT_EQ(World.m_Core.m_apCharacters[0], pSource->Core());
	EXPECT_EQ(CGameWorld::CEntityIterator(&World, CGameWorld::ENTTYPE_CHARACTER).Next(), pSource);
}

TEST(PredictionWorldCharacters, MatchingPositionCannotChangeRegisteredCharacterSoloOrHookLinks)
{
	CPredictionTestWorld World;
	auto Input = CharacterInput();
	auto *pSource = new CCharacter(&World, 0, &Input);
	World.InsertEntity(pSource);
	auto *pOther = new CCharacter(&World, 1, &Input);
	World.InsertEntity(pOther);
	pSource->SetSolo(true);

	Input.m_HookedPlayer = 1;
	Input.m_HookState = HOOK_GRABBED;
	Input.m_X = 32;
	EXPECT_EQ(World.FindMatch(0, NETOBJTYPE_CHARACTER, &Input), pSource);
	Input.m_X = 33;
	EXPECT_EQ(World.FindMatch(0, NETOBJTYPE_CHARACTER, &Input), nullptr);
	EXPECT_EQ(World.GetCharacterById(0), pSource);
	EXPECT_EQ(World.m_Core.m_apCharacters[0], pSource->Core());
	EXPECT_TRUE(World.Teams()->GetSolo(0));
	EXPECT_EQ(pSource->Core()->HookedPlayer(), -1);
	EXPECT_TRUE(pOther->Core()->m_AttachedPlayers.empty());
}

TEST(PredictionWorldCharacters, RemovingOldSameIdCharacterKeepsReplacementRegistered)
{
	CPredictionTestWorld World;
	auto Input = CharacterInput();
	auto *pOld = new CCharacter(&World, 0, &Input);
	World.InsertEntity(pOld);
	auto *pCurrent = new CCharacter(&World, 0, &Input);
	World.InsertEntity(pCurrent);
	delete pOld;
	EXPECT_EQ(World.GetCharacterById(0), pCurrent);
	EXPECT_EQ(World.m_Core.m_apCharacters[0], pCurrent->Core());
	EXPECT_EQ(CGameWorld::CEntityIterator(&World, CGameWorld::ENTTYPE_CHARACTER).Next(), pCurrent);
}

TEST(PredictionWorldCharacters, HookBacklinkRetargetsWithoutAllocatingAndAllowsAnotherLaunch)
{
	CCollision Collision;
	CPredictionTestWorld World;
	World.Init(&Collision, World.TuningList(), nullptr);
	World.Teams()->Team(0, TEAM_FLOCK);
	World.Teams()->Team(1, TEAM_FLOCK);
	World.Teams()->Team(2, TEAM_FLOCK);

	auto Idle = CharacterInput();
	auto *pHooker = new CCharacter(&World, 0, &Idle);
	World.InsertEntity(pHooker);
	auto Target = CharacterInput();
	Target.m_X = 112;
	auto *pFarTarget = new CCharacter(&World, 1, &Target);
	World.InsertEntity(pFarTarget);
	Target.m_X = 80;
	auto *pNearTarget = new CCharacter(&World, 2, &Target);
	World.InsertEntity(pNearTarget);

	auto &Hooker = *World.m_Core.m_apCharacters[0];
	Hooker.m_Input = {};
	Hooker.m_Input.m_TargetX = 1;
	Hooker.m_Input.m_Hook = 1;
	bool Triggered;
	{
		CPredictionAllocationFailure Failure;
		Hooker.Tick(true);
		Triggered = Failure.Triggered();
	}

	EXPECT_FALSE(Triggered);
	EXPECT_EQ(Hooker.m_HookState, HOOK_GRABBED);
	EXPECT_EQ(Hooker.HookedPlayer(), 2);
	EXPECT_NE(Hooker.m_TriggeredEvents & COREEVENT_HOOK_ATTACH_PLAYER, 0);
	EXPECT_TRUE(pFarTarget->Core()->m_AttachedPlayers.empty());
	EXPECT_TRUE(pNearTarget->Core()->m_AttachedPlayers.contains(0));

	Hooker.m_Input.m_Hook = 0;
	Hooker.Tick(true);
	EXPECT_EQ(Hooker.HookedPlayer(), -1);
	EXPECT_TRUE(pNearTarget->Core()->m_AttachedPlayers.empty());
	Hooker.m_Input.m_Hook = 1;
	Hooker.Tick(true);

	EXPECT_EQ(Hooker.m_HookState, HOOK_GRABBED);
	EXPECT_EQ(Hooker.HookedPlayer(), 2);
	EXPECT_TRUE(pFarTarget->Core()->m_AttachedPlayers.empty());
	EXPECT_TRUE(pNearTarget->Core()->m_AttachedPlayers.contains(0));
}

TEST(PredictionWorldCharacters, RemovingCurrentCharacterClearsBothIndexes)
{
	CPredictionTestWorld World;
	auto Input = CharacterInput();
	auto *pCurrent = new CCharacter(&World, 0, &Input);
	World.InsertEntity(pCurrent);
	delete pCurrent;
	EXPECT_EQ(World.GetCharacterById(0), nullptr);
	EXPECT_EQ(World.m_Core.m_apCharacters[0], nullptr);
	EXPECT_EQ(CGameWorld::CEntityIterator(&World, CGameWorld::ENTTYPE_CHARACTER).Next(), nullptr);
}

TEST(PredictionWorldCharacters, MissingHookTargetRetainsItsAgeUntilTheHookIsReleased)
{
	CPredictionTestWorld World;
	auto Idle = CharacterInput();
	auto Hooked = Idle;
	Hooked.m_HookState = HOOK_GRABBED;
	Hooked.m_HookedPlayer = 1;
	Hooked.m_HookX = 314;
	Hooked.m_HookY = 92;
	auto *pTarget = new CCharacter(&World, 1, &Idle);
	World.InsertEntity(pTarget);
	auto *pHooker = new CCharacter(&World, 0, &Hooked);
	World.InsertEntity(pHooker);
	pTarget->SetSnapTicks(8);

	World.NetObjBegin(CTeamsCore{}, 0);
	pHooker->Keep();
	ASSERT_TRUE(World.NetObjEnd());
	ASSERT_EQ(World.GetCharacterById(1), pTarget);
	EXPECT_EQ(pTarget->Core()->m_Pos, vec2(314, 92));
	EXPECT_EQ(pTarget->SnapTicks(), 8);

	World.NetObjBegin(CTeamsCore{}, 0);
	pHooker->Read(&Idle, nullptr, true);
	pHooker->Keep();
	ASSERT_TRUE(World.NetObjEnd());
	EXPECT_EQ(World.GetCharacterById(1), nullptr);
	EXPECT_EQ(World.GetCharacterById(0), pHooker);
}

TEST(PredictionWorldCharacters, CoreSnapshotAppliesHookChangeOnlyOnWriteBack)
{
	CCollision Collision;
	CPredictionTestWorld World;
	World.Init(&Collision, World.TuningList(), nullptr);
	auto Idle = CharacterInput();
	auto Hooked = Idle;
	Hooked.m_HookState = HOOK_GRABBED;
	Hooked.m_HookedPlayer = 1;
	auto *pHooked = new CCharacter(&World, 1, &Idle);
	World.InsertEntity(pHooked);
	auto *pHooker = new CCharacter(&World, 0, &Hooked);
	World.InsertEntity(pHooker);
	ASSERT_TRUE(pHooked->Core()->m_AttachedPlayers.contains(0));

	CCharacterCore Core = pHooker->GetCore();
	Core.Read(&Idle);
	EXPECT_EQ(Core.HookedPlayer(), -1);
	EXPECT_TRUE(pHooked->Core()->m_AttachedPlayers.contains(0));

	pHooker->SetCore(Core);
	EXPECT_EQ(pHooker->Core()->HookedPlayer(), -1);
	EXPECT_FALSE(pHooked->Core()->m_AttachedPlayers.contains(0));

	pHooker->Read(&Hooked, nullptr, true);
	EXPECT_TRUE(pHooked->Core()->m_AttachedPlayers.contains(0));
}

TEST_F(PredictionAuxiliaryWorld, QpiDelayProbeHasNoPublishedEventsAndDoesNotOwnTheRegularWorld)
{
	CQpiBranch Branch;
	const int Tick = m_Regular.GameTick() + 1;
	CNetObj_PlayerInput Held{};
	Held.m_TargetX = 100;
	int DirectCalls = 0;
	int PredictionCalls = 0;
	const auto Observe = [&](int Step, bool Direct, CGameWorld &World) {
		EXPECT_EQ(Step, Tick);
		EXPECT_NE(&World, &m_Regular);
		EXPECT_EQ(World.GameTick(), Direct ? Tick - 1 : Tick);
		EXPECT_FALSE(World.m_WorldConfig.m_PredictEvents);
		EXPECT_TRUE(World.m_PredictedEvents.Entries().empty());
		if(Direct)
			++DirectCalls;
		else
			++PredictionCalls;
	};
	ASSERT_TRUE(Branch.Simulate(m_Regular, Tick, 0, -1, {&Held, nullptr, false}, false, Observe));
	ASSERT_TRUE(Branch.Simulate(m_Regular, Tick, 0, -1, {&Held, nullptr, false}, true, Observe));
	EXPECT_EQ(DirectCalls, 1);
	EXPECT_EQ(PredictionCalls, 1);
	Branch.Invalidate();
	ASSERT_TRUE(Branch.Simulate(m_Regular, Tick, 0, -1, {&Held, nullptr, false}, true, Observe));
	EXPECT_EQ(DirectCalls, 2);
	EXPECT_EQ(PredictionCalls, 2);
	EXPECT_EQ(m_Regular.GameTick(), Tick - 1);
	EXPECT_EQ(m_Regular.GetCharacterById(0), m_pLocal);
	ASSERT_EQ(m_Regular.m_PredictedEvents.Entries().size(), 1u);
	EXPECT_TRUE(m_Regular.m_WorldConfig.m_PredictEvents);

	auto Now = Held;
	Now.m_Direction = 1;
	ASSERT_TRUE(QmInputActionsChanged(Now, Held));
	SPredictionInputs{&Now, nullptr, false}.Apply(m_Regular, Tick, *m_pLocal, nullptr, [](int, bool, CGameWorld &) {});
	m_Regular.Tick();
	EXPECT_GT(Branch.Difference(m_Regular, 0), 0.0f);
}

TEST_F(PredictionAuxiliaryWorld, QpiDelayProbeAgreesUntilActualUnfreezeOrHookTargetDiverges)
{
	CQpiBranch Branch;
	const int Tick = m_Regular.GameTick() + 1;
	CNetObj_PlayerInput Held{};
	Held.m_TargetX = 64;
	const auto PreInputs = [](int, bool, CGameWorld &) {};
	ASSERT_TRUE(Branch.Simulate(m_Regular, Tick, 0, -1, {&Held, nullptr, false}, false, PreInputs));
	SPredictionInputs{&Held, nullptr, false}.Apply(m_Regular, Tick, *m_pLocal, nullptr, PreInputs);
	m_Regular.Tick();
	EXPECT_EQ(Branch.Difference(m_Regular, 0), 0.0f);
	m_pLocal->m_FreezeTime = 5;
	EXPECT_EQ(Branch.Difference(m_Regular, 0), 1.0f);
	m_pLocal->m_FreezeTime = 0;
	EditCharacterCore(m_pLocal, [](CCharacterCore &Core) { Core.m_HookState = HOOK_GRABBED; });
	EXPECT_EQ(Branch.Difference(m_Regular, 0), 1.0f);
}

TEST_F(PredictionAuxiliaryWorld, QpiDelayProbeCanFailWithoutDiscardingNormalPrediction)
{
	CQpiBranch Branch;
	CNetObj_PlayerInput Input{};
	const auto PreInputs = [](int, bool, CGameWorld &) {};
	const int Tick = m_Regular.GameTick() + 1;
	bool Copied;
	{
		CPredictionAllocationFailure Fail;
		Copied = Branch.Simulate(m_Regular, Tick, 0, -1, {&Input, nullptr, false}, false, PreInputs);
	}
	EXPECT_FALSE(Copied);
	EXPECT_EQ(m_Regular.GameTick(), Tick - 1);
	EXPECT_EQ(m_Regular.GetCharacterById(0), m_pLocal);
	EXPECT_TRUE(Branch.Simulate(m_Regular, Tick, 0, -1, {&Input, nullptr, false}, false, PreInputs));
}

TEST_F(PredictionAuxiliaryWorld, HookFlightComparesTheSameFlightAgeOnlyOncePerCommittedTick)
{
	CQpiBranch Branch;
	CNetObj_PlayerInput Held{};
	Held.m_TargetX = 100;
	auto Hook = Held;
	Hook.m_Hook = 1;
	const int Tick = m_Regular.GameTick() + 1;
	const auto PreInputs = [](int, bool, CGameWorld &) {};
	ASSERT_TRUE(Branch.Simulate(m_Regular, Tick, 0, -1, {&Held, nullptr, false}, false, PreInputs));
	const SPredictionInputs Launch{&Hook, nullptr, false};
	Launch.Apply(m_Regular, Tick, *m_pLocal, nullptr, PreInputs);
	m_Regular.Tick();
	ASSERT_EQ(m_pLocal->Core()->m_HookState, HOOK_FLYING);
	Branch.ObserveHook(m_Regular, 0, -1, &Hook, true);
	ASSERT_TRUE(Branch.TrackingHook());
	const vec2 Pos = m_pLocal->Core()->m_HookPos;
	int DirectCalls = 0;
	const auto Observe = [&](int Step, bool Direct, CGameWorld &World) {
		EXPECT_EQ(Step, Tick + 1);
		EXPECT_NE(&World, &m_Regular);
		EXPECT_FALSE(World.m_WorldConfig.m_PredictEvents);
		if(Direct)
			++DirectCalls;
	};
	for(int i = 0; i < 40; ++i)
		EXPECT_FLOAT_EQ(Branch.AdvanceHook(m_Regular, Tick + 1, 0, -1, Launch, Observe), 0.0f);
	EXPECT_EQ(DirectCalls, 1);
	EXPECT_EQ(m_pLocal->Core()->m_HookPos, Pos);
	EXPECT_EQ(m_Regular.GameTick(), Tick);
	Launch.Apply(m_Regular, Tick + 1, *m_pLocal, nullptr, PreInputs);
	m_Regular.Tick();
	Branch.ObserveHook(m_Regular, 0, -1, &Hook, false);
	EXPECT_TRUE(Branch.TrackingHook());
	Branch.ObserveHook(m_Regular, 0, -1, &Held, false);
	EXPECT_FALSE(Branch.TrackingHook());
}

TEST_F(PredictionAuxiliaryWorld, UnconfirmedHookFollowsTheSecondPullAndStopsOnAuthoritativeFeedback)
{
	auto Remote = CharacterInput();
	Remote.m_X = 144;
	Remote.m_Y = 80;
	m_Regular.InsertEntity(new CCharacter(&m_Regular, 1, &Remote));
	CQpiBranch Branch;
	CNetObj_PlayerInput Held{};
	Held.m_TargetX = 100;
	auto Hook = Held;
	Hook.m_Hook = 1;
	const auto PreInputs = [](int, bool, CGameWorld &) {};
	const int Start = m_Regular.GameTick() + 1;
	ASSERT_TRUE(Branch.Simulate(m_Regular, Start, 0, -1, {&Held, nullptr, false}, false, PreInputs));
	const SPredictionInputs Action{&Hook, nullptr, false};
	for(int Tick = Start; Tick < Start + 3; ++Tick)
	{
		if(Tick > Start)
			EXPECT_LT(Branch.AdvanceHook(m_Regular, Tick, 0, -1, Action, PreInputs), 1.0f);
		Action.Apply(m_Regular, Tick, *m_pLocal, nullptr, PreInputs);
		m_Regular.Tick();
		ASSERT_EQ(m_pLocal->Core()->HookedPlayer(), 1);
		Branch.ObserveHook(m_Regular, 0, -1, &Hook, Tick == Start);
		ASSERT_TRUE(Branch.TrackingHook());
	}
	Branch.ConfirmThrough(Start - 1);
	EXPECT_TRUE(Branch.TrackingHook());
	Branch.ConfirmThrough(Start);
	EXPECT_FALSE(Branch.TrackingHook());
	EXPECT_EQ(m_pLocal->Core()->HookedPlayer(), 1);
	EXPECT_EQ(m_Regular.GameTick(), Start + 2);
}

TEST_F(PredictionAuxiliaryWorld, CorrectedRegularPositionDiscardsTheOldFlightBeforeApplyingMoreInput)
{
	CQpiBranch Branch;
	CNetObj_PlayerInput Held{};
	Held.m_TargetX = 100;
	auto Hook = Held;
	Hook.m_Hook = 1;
	const auto PreInputs = [](int, bool, CGameWorld &) {};
	const int Tick = m_Regular.GameTick() + 1;
	ASSERT_TRUE(Branch.Simulate(m_Regular, Tick, 0, -1, {&Held, nullptr, false}, false, PreInputs));
	const SPredictionInputs Launch{&Hook, nullptr, false};
	Launch.Apply(m_Regular, Tick, *m_pLocal, nullptr, PreInputs);
	m_Regular.Tick();
	Branch.ObserveHook(m_Regular, 0, -1, &Hook, true);
	ASSERT_TRUE(Branch.TrackingHook());
	EditCharacterCore(m_pLocal, [](CCharacterCore &Core) { Core.m_Pos.x += 2.0f; });
	int Calls = 0;
	EXPECT_EQ(Branch.AdvanceHook(m_Regular, Tick + 1, 0, -1, Launch, [&](int, bool, CGameWorld &) { ++Calls; }), 0.0f);
	EXPECT_EQ(Calls, 0);
	EXPECT_FALSE(Branch.TrackingHook());
}

TEST_F(PredictionAuxiliaryWorld, OneTickOfNormalMotionDuringHookFlightDoesNotCountAsDivergence)
{
	EditCharacterCore(m_pLocal, [](CCharacterCore &Core) { Core.m_Vel = vec2(16.0f, 0.0f); });
	CQpiBranch Branch;
	CNetObj_PlayerInput Held{};
	Held.m_TargetX = 100;
	auto Hook = Held;
	Hook.m_Hook = 1;
	const int Tick = m_Regular.GameTick() + 1;
	const auto PreInputs = [](int, bool, CGameWorld &) {};
	ASSERT_TRUE(Branch.Simulate(m_Regular, Tick, 0, -1, {&Held, nullptr, false}, false, PreInputs));
	const SPredictionInputs Launch{&Hook, nullptr, false};
	Launch.Apply(m_Regular, Tick, *m_pLocal, nullptr, PreInputs);
	m_Regular.Tick();
	ASSERT_EQ(m_pLocal->Core()->m_HookState, HOOK_FLYING);
	ASSERT_GT(m_pLocal->Core()->m_Pos.x, 80.0f);
	Branch.ObserveHook(m_Regular, 0, -1, &Hook, true);
	EXPECT_FLOAT_EQ(Branch.AdvanceHook(m_Regular, Tick + 1, 0, -1, Launch, PreInputs), 0.0f);
	EXPECT_TRUE(Branch.TrackingHook());
}

TEST_F(PredictionAuxiliaryWorld, SameTickProbeDetectsActorsOnlyPresentInTheDelayedWorld)
{
	auto Remote = CharacterInput();
	Remote.m_X = 144;
	Remote.m_Y = 80;
	auto *pOther = new CCharacter(&m_Regular, 1, &Remote);
	m_Regular.InsertEntity(pOther);
	CQpiBranch Branch;
	CNetObj_PlayerInput Held{};
	Held.m_TargetX = 100;
	const int Tick = m_Regular.GameTick() + 1;
	const auto PreInputs = [](int, bool, CGameWorld &) {};
	const SPredictionInputs Input{&Held, nullptr, false};
	ASSERT_TRUE(Branch.Simulate(m_Regular, Tick, 0, -1, Input, false, PreInputs));
	Input.Apply(m_Regular, Tick, *m_pLocal, nullptr, PreInputs);
	m_Regular.Tick();
	ASSERT_EQ(Branch.Difference(m_Regular, 0), 0.0f);
	pOther->Destroy();
	EXPECT_EQ(Branch.Difference(m_Regular, 0), 1.0f);
}

TEST_F(PredictionAuxiliaryWorld, RescueFollowsItsOwnWorldAndIsClearedOnRefreezeOrNetworkCorrection)
{
	m_Regular.m_WorldConfig.m_PredictFreeze = true;
	ASSERT_TRUE(m_pLocal->Freeze(3));
	ASSERT_TRUE(m_Aux.CopyWorldForSimulation(m_Regular));
	auto *pBranch = m_Aux.GetCharacterById(0);
	ASSERT_NE(pBranch, nullptr);
	ASSERT_TRUE(pBranch->Unfreeze(2));
	EXPECT_EQ(pBranch->Rescuer(), 2);
	EXPECT_EQ(m_pLocal->Rescuer(), -1);
	EXPECT_GT(m_pLocal->m_FreezeTime, 0);
	EXPECT_FALSE(pBranch->Unfreeze(3));
	EXPECT_EQ(pBranch->Rescuer(), 2);
	ASSERT_TRUE(pBranch->Freeze(3));
	EXPECT_EQ(pBranch->Rescuer(), -1);

	ASSERT_TRUE(m_pLocal->Unfreeze(4));
	ASSERT_TRUE(m_Aux.CopyWorldForSimulation(m_Regular));
	ASSERT_NE(m_Aux.GetCharacterById(0), nullptr);
	EXPECT_EQ(m_Aux.GetCharacterById(0)->Rescuer(), 4);
	auto Correction = CharacterInput();
	m_pLocal->Read(&Correction, nullptr, true);
	EXPECT_EQ(m_pLocal->Rescuer(), -1);
}

TEST_F(PredictionAuxiliaryWorld, DeepFreezeAndSelfUnfreezeNeverPublishAPeerRescue)
{
	m_pLocal->m_FreezeTime = 5;
	EditCharacterCore(m_pLocal, [](CCharacterCore &Core) { Core.m_DeepFrozen = true; });
	ASSERT_TRUE(m_pLocal->Unfreeze(4));
	EXPECT_EQ(m_pLocal->Rescuer(), -1);
	EXPECT_EQ(m_pLocal->Core()->m_FreezeEnd, -1);
	EditCharacterCore(m_pLocal, [](CCharacterCore &Core) { Core.m_DeepFrozen = false; });
	m_pLocal->m_FreezeTime = 5;
	ASSERT_TRUE(m_pLocal->Unfreeze(0));
	EXPECT_EQ(m_pLocal->Rescuer(), -1);
}

TEST(PredictionWorldCopy, ChangedParentHistoryIsRestoredEvenIfNeitherWorldChangesItsEventCount)
{
	CPredictionTestWorld Snapshot, Regular;
	CGameWorld::CPredictedEvent Event(NETEVENTTYPE_EXPLOSION, vec2(24, 16), 7, Snapshot.GameTick());
	Event.m_Handled = true;
	ASSERT_TRUE(Regular.m_PredictedEvents.Append(Event));
	ASSERT_TRUE(Regular.CopyWorldKeepingEvents(Snapshot));
	ASSERT_TRUE(Regular.TryResumePrediction(Snapshot, SERVER_TICK_SPEED));
	Snapshot.m_PredictedEvents.Clear();
	Event.m_Id = 8;
	ASSERT_TRUE(Snapshot.m_PredictedEvents.Append(Event));
	ASSERT_TRUE(Regular.TryResumePrediction(Snapshot, SERVER_TICK_SPEED));
	ASSERT_EQ(Snapshot.m_PredictedEvents.Entries().size(), 1u);
	EXPECT_EQ(Snapshot.m_PredictedEvents.Entries().front().m_Id, 7);

	ASSERT_TRUE(Regular.CheckPredictedEventHandled({NETEVENTTYPE_EXPLOSION, vec2(28, 16), -1, Snapshot.GameTick() + 1}));
	ASSERT_TRUE(Regular.TryResumePrediction(Snapshot, SERVER_TICK_SPEED));
	EXPECT_EQ(Snapshot.m_PredictedEvents.Entries().front().m_Tick, Snapshot.GameTick() + 1);
	EXPECT_TRUE(Snapshot.m_PredictedEvents.Entries().front().m_ServerConfirmed);
}

TEST(PredictionWorldCopy, CreationFindsOldReplayedSoundsAfterOutOfOrderArrival)
{
	CPredictionTestWorld World;
	World.m_WorldConfig.m_PredictEvents = true;
	for(int i = 0; i < 40; ++i)
	{
		World.m_GameTick = 90 + i;
		World.CreatePredictedEvent({NETEVENTTYPE_SOUNDWORLD, vec2(0, 0), 5, World.GameTick(), 4});
	}
	World.CreatePredictedEvent({NETEVENTTYPE_SOUNDWORLD, vec2(1, 8), 7, 93, 4});
	World.CreatePredictedEvent({NETEVENTTYPE_SOUNDWORLD, vec2(21, 8), 7, 93, 4});
	World.CreatePredictedEvent({NETEVENTTYPE_SOUNDWORLD, vec2(17, 8), 5, 114, 4});
	const auto &Events = World.m_PredictedEvents.Entries();
	ASSERT_EQ(Events.size(), 41u);
	EXPECT_EQ(Events.back().m_Pos, vec2(21, 8));
	EXPECT_EQ(Events[24].m_Pos, vec2(17, 8));
}
