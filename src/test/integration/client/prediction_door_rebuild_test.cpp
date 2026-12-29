#include <generated/protocol.h>

#include <game/client/laser_data.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/entities/door.h>
#include <game/collision.h>
#include <game/layers.h>

#include <gtest/gtest.h>
#include <test/support/prediction_allocation_failure.h>
#include <test/support/prediction_collision_map.h>
#include <test/support/prediction_world.h>

#include <initializer_list>
#include <new>
#include <utility>

namespace
{
	class PredictionDoorRebuild : public ::testing::Test
	{
	protected:
		CPredictionCollisionMap m_Map;
		CLayers m_Layers;
		CCollision m_Collision;
		CPredictionTestWorld m_World;

		void SetUp() override
		{
			m_Layers.Init(&m_Map, false);
			m_Collision.Init(&m_Layers);
			ASSERT_EQ(m_Collision.GetWidth(), 16);
			ASSERT_EQ(m_Collision.GetHeight(), 16);
			m_World.Init(&m_Collision, m_World.TuningList(), nullptr);
			m_World.EditSwitchers().resize(4);
		}

		static CLaserData DoorData(vec2 Pos, vec2 To, int Number)
		{
			CLaserData Data{};
			Data.m_From = To;
			Data.m_To = Pos;
			Data.m_Type = LASERTYPE_DOOR;
			Data.m_ExtraInfo = true;
			Data.m_Predict = true;
			Data.m_SwitchNumber = Number;
			return Data;
		}

		CDoor *AddDoor(int Id, vec2 Pos, vec2 To, int Number)
		{
			const auto Data = DoorData(Pos, To, Number);
			auto *pDoor = new CDoor(&m_World, Id, &Data);
			m_World.InsertEntity(pDoor);
			return pDoor;
		}

		CDoorTile Tile(int X, int Y = 0)
		{
			CDoorTile Tile{};
			m_Collision.GetDoorTile(Y * 16 + X, &Tile);
			return Tile;
		}

		void ExpectMainList(std::initializer_list<CDoor *> Expected)
		{
			CEntity *pActual = CGameWorld::CEntityIterator(&m_World, CGameWorld::ENTTYPE_DOOR).Next();
			CEntity *pPrevious = nullptr;
			for(CDoor *pExpected : Expected)
			{
				ASSERT_EQ(pActual, pExpected);
				EXPECT_EQ(pActual->PreviousEntity(), pPrevious);
				pPrevious = pActual;
				pActual = pActual->NextEntity();
			}
			EXPECT_EQ(pActual, nullptr);
		}
	};
}

TEST_F(PredictionDoorRebuild, EmptyInternalDoorPhasesDoNotSkipCustomDoorCallbacks)
{
	class CObserverDoor final : public CDoor
	{
	public:
		int m_MainCalls = 0;
		int m_DeferredCalls = 0;
		CObserverDoor(CGameWorld &World, const CLaserData &Data) :
			CDoor(&World, 2, &Data) {}
		void Tick() override { ++m_MainCalls; }
		void TickDeferred() override { ++m_DeferredCalls; }
	};
	CLaserData Data{};
	Data.m_Type = LASERTYPE_DOOR;
	Data.m_From = vec2(144, 16);
	Data.m_To = vec2(16, 16);
	m_World.SpawnDoor(1, Data, true);
	auto *pStored = m_World.GetEntity(1, CGameWorld::ENTTYPE_DOOR);
	ASSERT_NE(pStored, nullptr);
	m_World.Tick();
	EXPECT_EQ(pStored->SnapTicks(), 0);
	{
		CObserverDoor Observer(m_World, Data);
		m_World.InsertEntity(&Observer, true);
		m_World.Tick();
		EXPECT_EQ(Observer.m_MainCalls, 1);
		EXPECT_EQ(Observer.m_DeferredCalls, 1);
		EXPECT_EQ(Observer.SnapTicks(), 0);
		EXPECT_EQ(pStored->SnapTicks(), 1);
	}
	m_World.Tick();
	EXPECT_EQ(pStored->SnapTicks(), 2);
}

TEST_F(PredictionDoorRebuild, MapIndexOrderControlsOverlapWithoutChangingEntityList)
{
	auto *pEarlier = AddDoor(1, vec2(16, 16), vec2(112, 16), 1);
	auto *pLater = AddDoor(2, vec2(48, 16), vec2(144, 16), 2);
	m_World.ResetDoorCollision();
	EXPECT_EQ(Tile(0).m_Number, 1);
	EXPECT_EQ(Tile(2).m_Number, 2);
	EXPECT_EQ(Tile(4).m_Number, 2);
	EXPECT_EQ(Tile(2).m_Index, TILE_STOPA);
	ExpectMainList({pLater, pEarlier});
}

TEST_F(PredictionDoorRebuild, MapIndexOrderIsIndependentOfInsertionOrder)
{
	auto *pLater = AddDoor(2, vec2(48, 16), vec2(144, 16), 2);
	auto *pEarlier = AddDoor(1, vec2(16, 16), vec2(112, 16), 1);
	m_World.ResetDoorCollision();
	EXPECT_EQ(Tile(2).m_Number, 2);
	ExpectMainList({pEarlier, pLater});
}

TEST_F(PredictionDoorRebuild, EqualSortKeysRetainOriginalListOrder)
{
	auto *pFirst = AddDoor(1, vec2(16, 16), vec2(112, 16), 1);
	auto *pSecond = AddDoor(2, vec2(16, 16), vec2(112, 16), 2);
	m_World.ResetDoorCollision();
	EXPECT_EQ(Tile(1).m_Number, 1);
	ExpectMainList({pSecond, pFirst});
}

TEST_F(PredictionDoorRebuild, ReversedEqualKeysRetainReversedListOrder)
{
	auto *pSecond = AddDoor(2, vec2(16, 16), vec2(112, 16), 2);
	auto *pFirst = AddDoor(1, vec2(16, 16), vec2(112, 16), 1);
	m_World.ResetDoorCollision();
	EXPECT_EQ(Tile(1).m_Number, 2);
	ExpectMainList({pFirst, pSecond});
}

TEST_F(PredictionDoorRebuild, SwitchDoorOverlaysPermanentDoorWithSameMapIndex)
{
	AddDoor(2, vec2(16, 16), vec2(112, 16), 0);
	AddDoor(1, vec2(16, 16), vec2(112, 16), 1);
	m_World.ResetDoorCollision();
	EXPECT_EQ(Tile(1).m_Number, 1);
}

TEST_F(PredictionDoorRebuild, RemovingOldDoorRebuildsRemainingOverlappingCollision)
{
	AddDoor(1, vec2(16, 16), vec2(112, 16), 1);
	auto *pRemaining = AddDoor(2, vec2(48, 16), vec2(144, 16), 2);
	m_World.ResetDoorCollision();
	m_World.NetObjBegin(CTeamsCore{}, 0);
	pRemaining->Keep();
	EXPECT_TRUE(m_World.NetObjEnd());
	EXPECT_EQ(Tile(0).m_Index, 0);
	EXPECT_EQ(Tile(2).m_Number, 2);
	ExpectMainList({pRemaining});
}

TEST_F(PredictionDoorRebuild, RepeatedRebuildsKeepStableOrderAndCoverage)
{
	auto *pFirst = AddDoor(1, vec2(16, 16), vec2(112, 16), 1);
	auto *pSecond = AddDoor(2, vec2(16, 16), vec2(112, 16), 2);
	auto *pThird = AddDoor(3, vec2(48, 16), vec2(144, 16), 3);
	for(int Repeat = 0; Repeat < 3; ++Repeat)
	{
		const auto Revision = m_Collision.PredictionRevision();
		m_World.ResetDoorCollision();
		if(Repeat > 0)
			EXPECT_EQ(m_Collision.PredictionRevision(), Revision);
		EXPECT_EQ(Tile(0).m_Number, 1);
		EXPECT_EQ(Tile(2).m_Number, 3);
		ExpectMainList({pThird, pSecond, pFirst});
	}
}

TEST_F(PredictionDoorRebuild, ReusedOrderRewritesSharedCollisionAndRespondsToMovedOrigins)
{
	auto *pMoved = AddDoor(1, vec2(16, 16), vec2(112, 16), 1);
	auto *pOther = AddDoor(2, vec2(48, 16), vec2(144, 16), 2);
	m_World.ResetDoorCollision();
	ASSERT_EQ(Tile(2).m_Number, 2);
	m_Collision.SetDoorCollisionAt(80, 16, TILE_AIR, 0, 0);
	ASSERT_EQ(Tile(2).m_Index, TILE_AIR);
	m_World.ResetDoorCollision();
	EXPECT_EQ(Tile(2).m_Index, TILE_STOPA);
	EXPECT_EQ(Tile(2).m_Number, 2);

	CLaserData Moved{};
	Moved.m_To = vec2(80, 16);
	Moved.m_From = vec2(176, 16);
	pMoved->Read(&Moved);
	m_World.ResetDoorCollision();
	EXPECT_EQ(Tile(0).m_Index, TILE_AIR);
	EXPECT_EQ(Tile(1).m_Number, 2);
	EXPECT_EQ(Tile(2).m_Number, 1);
	EXPECT_EQ(Tile(3).m_Number, 1);
	ExpectMainList({pOther, pMoved});
}

TEST_F(PredictionDoorRebuild, ShorteningAndDisablingDoorRestoresOverlappedCells)
{
	auto *pLong = AddDoor(1, vec2(16, 16), vec2(208, 16), 1);
	AddDoor(2, vec2(48, 16), vec2(112, 16), 2);
	m_World.ResetDoorCollision();
	ASSERT_EQ(Tile(5).m_Number, 1);

	CLaserData Data{};
	Data.m_To = vec2(16, 16);
	Data.m_From = vec2(48, 16);
	pLong->Read(&Data);
	m_World.ResetDoorCollision();
	EXPECT_EQ(Tile(0).m_Number, 1);
	EXPECT_EQ(Tile(1).m_Number, 2);
	EXPECT_EQ(Tile(3).m_Number, 2);
	EXPECT_EQ(Tile(5).m_Index, TILE_AIR);

	Data.m_From = Data.m_To;
	pLong->Read(&Data);
	m_World.ResetDoorCollision();
	EXPECT_EQ(Tile(0).m_Index, TILE_AIR);
	EXPECT_EQ(Tile(1).m_Number, 2);
}

TEST_F(PredictionDoorRebuild, MovedWallClipsPreviousFootprintAndRemovalPreservesForeignWrites)
{
	auto *pDoor = AddDoor(1, vec2(16, 16), vec2(208, 16), 1);
	m_World.ResetDoorCollision();
	ASSERT_EQ(Tile(5).m_Number, 1);
	m_Collision.SetCollisionAt(80, 16, TILE_SOLID);
	m_World.ResetDoorCollision();
	EXPECT_EQ(Tile(1).m_Number, 1);
	EXPECT_EQ(Tile(2).m_Index, TILE_AIR);
	EXPECT_EQ(Tile(5).m_Index, TILE_AIR);

	// 挡墙移走后，清理范围不能穿过上次登记的终点，也不能删除别人改写的编号。
	m_Collision.SetCollisionAt(80, 16, TILE_AIR);
	m_Collision.SetDoorCollisionAt(48, 16, TILE_STOPA, 0, 3);
	m_Collision.SetDoorCollisionAt(176, 16, TILE_STOPA, 0, 1);
	pDoor->Destroy();
	EXPECT_EQ(Tile(0).m_Index, TILE_AIR);
	EXPECT_EQ(Tile(1).m_Number, 3);
	EXPECT_EQ(Tile(5).m_Number, 1);
}

TEST_F(PredictionDoorRebuild, EmptyWorldWithdrawsOnlyThePublishedLayerAndOldCopiesCannotEraseIt)
{
	AddDoor(1, vec2(16, 16), vec2(112, 16), 1);
	AddDoor(2, vec2(48, 16), vec2(144, 16), 2);
	m_Collision.SetDoorCollisionAt(400, 16, TILE_STOPA, 0, 3);
	m_World.ResetDoorCollision();
	CPredictionTestWorld Copy;
	ASSERT_TRUE(Copy.CopyWorldClean(&m_World));
	Copy.ResetDoorCollision();
	m_World.Clear();
	ASSERT_EQ(Tile(0).m_Number, 1);
	ASSERT_EQ(Tile(2).m_Number, 2);

	m_World.ResetDoorCollision();
	EXPECT_EQ(Tile(0).m_Index, TILE_AIR);
	EXPECT_EQ(Tile(2).m_Index, TILE_AIR);
	EXPECT_EQ(Tile(12).m_Number, 3);
	const auto Revision = m_Collision.PredictionRevision();
	m_World.ResetDoorCollision();
	EXPECT_EQ(m_Collision.PredictionRevision(), Revision);
	Copy.ResetDoorCollision();
	EXPECT_EQ(Tile(0).m_Number, 1);
	EXPECT_EQ(Tile(2).m_Number, 2);
}

TEST_F(PredictionDoorRebuild, ReloadAtSameAddressDetachesBothWorldsBeforeMapAdoption)
{
	AddDoor(1, vec2(16, 16), vec2(112, 16), 1);
	m_World.ResetDoorCollision();
	CCollision Prepared;
	Prepared.Init(&m_Layers);
	CPredictionTestWorld Temporary;
	Temporary.Init(&Prepared, Temporary.TuningList(), nullptr);
	CLaserData Data{};
	Data.m_To = vec2(176, 16);
	Data.m_From = vec2(272, 16);
	Data.m_SwitchNumber = 2;
	Temporary.SpawnDoor(2, Data, false);
	Temporary.ResetDoorCollision();

	m_Collision.AdoptPrepared(std::move(Prepared), &m_Layers);
	EXPECT_EQ(Tile(0).m_Index, TILE_AIR);
	EXPECT_EQ(Tile(6).m_Index, TILE_AIR);
	m_Collision.SetDoorCollisionAt(16, 16, TILE_STOPA, 0, 1);
	m_Collision.SetDoorCollisionAt(208, 16, TILE_STOPA, 0, 2);
	m_World.Clear();
	Temporary.Clear();
	EXPECT_EQ(Tile(0).m_Number, 1);
	EXPECT_EQ(Tile(6).m_Number, 2);
}

TEST_F(PredictionDoorRebuild, ReinsertedEqualKeyUsesCurrentOrderAfterWorldTransfer)
{
	auto *pFirst = AddDoor(1, vec2(16, 16), vec2(112, 16), 1);
	auto *pSecond = AddDoor(2, vec2(16, 16), vec2(112, 16), 2);
	m_World.ResetDoorCollision();
	ASSERT_EQ(Tile(1).m_Number, 1);

	CPredictionTestWorld Candidate;
	Candidate.AdoptCleanWorld(m_World);
	m_World.ResetDoorCollision();
	Candidate.ResetDoorCollision();
	EXPECT_EQ(Tile(1).m_Number, 1);
	Candidate.RemoveEntity(pFirst);
	Candidate.InsertEntity(pFirst);
	Candidate.ResetDoorCollision();
	EXPECT_EQ(Tile(1).m_Number, 2);
	pSecond->Destroy();
	Candidate.ResetDoorCollision();
	EXPECT_EQ(Tile(1).m_Number, 1);
	m_World.AdoptCleanWorld(Candidate);
	ExpectMainList({pFirst});
}

TEST_F(PredictionDoorRebuild, EqualWorldsHandOffOverlappingLinesWithoutRepublishingCells)
{
	m_World.SpawnDoor(1, DoorData(vec2(16, 16), vec2(112, 16), 1), false);
	m_World.SpawnDoor(2, DoorData(vec2(48, 16), vec2(144, 16), 2), false);
	m_World.ResetDoorCollision();
	const auto Revision = m_Collision.PredictionRevision();
	CPredictionTestWorld Practice;
	ASSERT_TRUE(Practice.CopyWorldClean(&m_World));

	bool Allocated;
	{
		CPredictionAllocationFailure Failure;
		for(int Pass = 0; Pass < 4; ++Pass)
		{
			Practice.ResetDoorCollision();
			m_World.ResetDoorCollision();
		}
		Allocated = Failure.Triggered();
	}
	EXPECT_FALSE(Allocated);
	EXPECT_EQ(m_Collision.PredictionRevision(), Revision);
	Practice.Clear();
	EXPECT_EQ(Tile(0).m_Number, 1);
	EXPECT_EQ(Tile(2).m_Number, 2);
	EXPECT_EQ(m_Collision.PredictionRevision(), Revision);
	m_World.Clear();
	EXPECT_EQ(Tile(0).m_Index, TILE_AIR);
	EXPECT_EQ(Tile(2).m_Index, TILE_AIR);
}

TEST_F(PredictionDoorRebuild, HandoffRespectsReorderedEqualKeysInsideAnUnchangedPrefix)
{
	m_World.SpawnDoor(1, DoorData(vec2(16, 16), vec2(112, 16), 1), false);
	m_World.SpawnDoor(2, DoorData(vec2(80, 16), vec2(176, 16), 2), false);
	m_World.SpawnDoor(3, DoorData(vec2(80, 16), vec2(176, 16), 3), false);
	m_World.ResetDoorCollision();
	ASSERT_EQ(Tile(3).m_Number, 2);
	const auto Revision = m_Collision.PredictionRevision();

	CPredictionTestWorld Practice;
	ASSERT_TRUE(Practice.CopyWorldClean(&m_World));
	auto *pSecond = Practice.GetEntity(2, CGameWorld::ENTTYPE_DOOR);
	ASSERT_NE(pSecond, nullptr);
	Practice.RemoveEntity(pSecond);
	Practice.InsertEntity(pSecond);
	Practice.ResetDoorCollision();
	EXPECT_EQ(Tile(0).m_Number, 1);
	EXPECT_EQ(Tile(3).m_Number, 3);
	EXPECT_NE(m_Collision.PredictionRevision(), Revision);
	m_World.ResetDoorCollision();
	Practice.Clear();
	EXPECT_EQ(Tile(0).m_Number, 1);
	EXPECT_EQ(Tile(3).m_Number, 2);
}

TEST_F(PredictionDoorRebuild, ThreeWorldsWithDifferentDoorCountsOnlyReleaseTheirOwnRegistration)
{
	const auto Shared = DoorData(vec2(16, 16), vec2(112, 16), 1);
	m_World.SpawnDoor(1, Shared, false);
	m_World.SpawnDoor(2, DoorData(vec2(48, 16), vec2(144, 16), 2), false);
	m_World.ResetDoorCollision();
	CPredictionTestWorld Full, Partial;
	ASSERT_TRUE(Full.CopyWorldClean(&m_World));
	Partial.Init(&m_Collision, Partial.TuningList(), nullptr);
	Partial.SpawnDoor(9, Shared, false);
	Full.ResetDoorCollision();
	Partial.ResetDoorCollision();
	Full.Clear();
	EXPECT_EQ(Tile(0).m_Number, 1);
	EXPECT_EQ(Tile(2).m_Number, 1);
	EXPECT_EQ(Tile(4).m_Index, TILE_AIR);
	m_World.ResetDoorCollision();
	Partial.Clear();
	EXPECT_EQ(Tile(0).m_Number, 1);
	EXPECT_EQ(Tile(2).m_Number, 2);
	EXPECT_EQ(Tile(4).m_Number, 2);
}

TEST_F(PredictionDoorRebuild, PracticeStepKeepsOverlappingGeometryWhileSwitchesAndTimeAdvance)
{
	m_World.SpawnDoor(1, DoorData(vec2(16, 16), vec2(112, 16), 1), false);
	m_World.SpawnDoor(2, DoorData(vec2(48, 16), vec2(144, 16), 2), false);
	m_World.EditSwitchers()[1].m_aStatus[TEAM_FLOCK] = true;
	m_World.ResetDoorCollision();
	auto *pDoor = static_cast<CDoor *>(m_World.GetEntity(1, CGameWorld::ENTTYPE_DOOR));
	ASSERT_NE(pDoor, nullptr);
	ASSERT_EQ(pDoor->RenderData(TEAM_FLOCK).m_From, vec2(112, 16));
	const auto Revision = m_Collision.PredictionRevision();
	CPredictionTestWorld Stepped;
	ASSERT_TRUE(Stepped.CopyWorldClean(&m_World));
	Stepped.EditSwitchers()[1].m_aStatus[TEAM_FLOCK] = false;
	Stepped.m_GameTick++;
	Stepped.Tick();

	bool Committed, Allocated;
	{
		CPredictionAllocationFailure Failure;
		Committed = m_World.CommitPracticeStep(Stepped, SERVER_TICK_SPEED);
		Allocated = Failure.Triggered();
	}
	ASSERT_TRUE(Committed);
	EXPECT_FALSE(Allocated);
	EXPECT_EQ(m_World.GameTick(), Stepped.GameTick());
	EXPECT_EQ(m_Collision.PredictionRevision(), Revision);
	ASSERT_EQ(m_World.GetEntity(1, CGameWorld::ENTTYPE_DOOR), pDoor);
	EXPECT_EQ(pDoor->SnapTicks(), Stepped.GetEntity(1, CGameWorld::ENTTYPE_DOOR)->SnapTicks());
	EXPECT_EQ(pDoor->RenderData(TEAM_FLOCK).m_From, vec2(16, 16));
	EXPECT_EQ(Tile(0).m_Number, 1);
	EXPECT_EQ(Tile(2).m_Number, 2);
	Stepped.Clear();
	EXPECT_EQ(Tile(2).m_Number, 2);
}

TEST_F(PredictionDoorRebuild, PracticeStepReordersMovesAndRetiresOnlyOldDoorCoverage)
{
	m_World.SpawnDoor(1, DoorData(vec2(16, 16), vec2(112, 16), 1), false);
	m_World.SpawnDoor(2, DoorData(vec2(48, 16), vec2(144, 16), 2), false);
	m_World.ResetDoorCollision();
	CPredictionTestWorld Stepped;
	ASSERT_TRUE(Stepped.CopyWorldClean(&m_World));
	const auto Moved = DoorData(vec2(80, 16), vec2(176, 16), 1);
	static_cast<CDoor *>(Stepped.GetEntity(1, CGameWorld::ENTTYPE_DOOR))->Read(&Moved);
	ASSERT_TRUE(m_World.CommitPracticeStep(Stepped, SERVER_TICK_SPEED));
	EXPECT_EQ(Tile(0).m_Index, TILE_AIR);
	EXPECT_EQ(Tile(1).m_Number, 2);
	EXPECT_EQ(Tile(2).m_Number, 1);
	EXPECT_EQ(Tile(5).m_Number, 1);

	Stepped.GetEntity(2, CGameWorld::ENTTYPE_DOOR)->Destroy();
	ASSERT_TRUE(m_World.CommitPracticeStep(Stepped, SERVER_TICK_SPEED));
	EXPECT_EQ(Tile(1).m_Index, TILE_AIR);
	EXPECT_EQ(Tile(2).m_Number, 1);
	Stepped.SpawnDoor(3, DoorData(vec2(144, 16), vec2(240, 16), 3), false);
	ASSERT_TRUE(m_World.CommitPracticeStep(Stepped, SERVER_TICK_SPEED));
	EXPECT_EQ(Tile(2).m_Number, 1);
	EXPECT_EQ(Tile(5).m_Number, 3);
	EXPECT_EQ(Tile(7).m_Number, 3);
	Stepped.Clear();
	ASSERT_TRUE(m_World.CommitPracticeStep(Stepped, SERVER_TICK_SPEED));
	EXPECT_EQ(Tile(2).m_Index, TILE_AIR);
	EXPECT_EQ(Tile(5).m_Index, TILE_AIR);
	EXPECT_EQ(Tile(7).m_Index, TILE_AIR);
}

TEST_F(PredictionDoorRebuild, OrdinaryCopyWithdrawsItsOwnDoorAndLeavesThePublishingWorldIntact)
{
	m_World.SpawnDoor(1, DoorData(vec2(16, 16), vec2(112, 16), 1), false);
	m_World.ResetDoorCollision();
	CPredictionTestWorld Other;
	ASSERT_TRUE(Other.CopyWorldClean(&m_World));
	ASSERT_TRUE(m_World.CopyWorldClean(&Other));
	EXPECT_EQ(Tile(1).m_Index, TILE_AIR);
	Other.ResetDoorCollision();
	ASSERT_EQ(Tile(1).m_Number, 1);
	ASSERT_TRUE(m_World.CopyWorldClean(&Other));
	EXPECT_EQ(Tile(1).m_Number, 1);
	ASSERT_TRUE(m_World.CommitPracticeStep(Other, SERVER_TICK_SPEED));
	Other.Clear();
	EXPECT_EQ(Tile(1).m_Number, 1);
}

TEST_F(PredictionDoorRebuild, DoorTransferAndPracticeMapChangeWithdrawEachOldRegistration)
{
	CCollision OtherCollision;
	OtherCollision.Init(&m_Layers);
	CPredictionTestWorld Other;
	Other.Init(&OtherCollision, Other.TuningList(), nullptr);
	m_World.SpawnDoor(1, DoorData(vec2(16, 16), vec2(112, 16), 1), false);
	m_World.ResetDoorCollision();
	CEntity *pDoor = m_World.GetEntity(1, CGameWorld::ENTTYPE_DOOR);
	ASSERT_NE(pDoor, nullptr);
	m_World.RemoveEntity(pDoor);
	Other.InsertEntity(pDoor);
	EXPECT_EQ(Tile(1).m_Index, TILE_AIR);
	Other.ResetDoorCollision();
	CDoorTile OtherTile{};
	OtherCollision.GetDoorTile(1, &OtherTile);
	ASSERT_EQ(OtherTile.m_Number, 1);

	Other.Init(&m_Collision, Other.TuningList(), nullptr);
	OtherCollision.GetDoorTile(1, &OtherTile);
	EXPECT_EQ(OtherTile.m_Index, TILE_AIR);
	Other.ResetDoorCollision();
	ASSERT_EQ(Tile(1).m_Number, 1);

	CPredictionTestWorld Stepped;
	Stepped.Init(&OtherCollision, Stepped.TuningList(), nullptr);
	Stepped.SpawnDoor(1, DoorData(vec2(16, 16), vec2(112, 16), 1), false);
	ASSERT_TRUE(Other.CommitPracticeStep(Stepped, SERVER_TICK_SPEED));
	EXPECT_EQ(Tile(1).m_Index, TILE_AIR);
	OtherCollision.GetDoorTile(1, &OtherTile);
	EXPECT_EQ(OtherTile.m_Number, 1);
}

TEST_F(PredictionDoorRebuild, FailedPracticeCommitPreservesPreviousDoorLayerAndCanRetry)
{
	m_World.SpawnDoor(1, DoorData(vec2(16, 16), vec2(112, 16), 1), false);
	m_World.ResetDoorCollision();
	const auto Revision = m_Collision.PredictionRevision();
	const int OriginalTick = m_World.GameTick();
	CPredictionTestWorld Stepped;
	ASSERT_TRUE(Stepped.CopyWorldClean(&m_World));
	++Stepped.m_GameTick;
	Stepped.EditSwitchers().resize(256);
	const auto Moved = DoorData(vec2(176, 16), vec2(272, 16), 1);
	static_cast<CDoor *>(Stepped.GetEntity(1, CGameWorld::ENTTYPE_DOOR))->Read(&Moved);

	bool Committed, Allocated;
	{
		CPredictionAllocationFailure Failure;
		Committed = m_World.CommitPracticeStep(Stepped, SERVER_TICK_SPEED);
		Allocated = Failure.Triggered();
	}
	ASSERT_TRUE(Allocated);
	ASSERT_FALSE(Committed);
	EXPECT_EQ(m_World.GameTick(), OriginalTick);
	EXPECT_EQ(m_Collision.PredictionRevision(), Revision);
	EXPECT_EQ(Tile(0).m_Number, 1);
	EXPECT_EQ(Tile(7).m_Index, TILE_AIR);
	ASSERT_TRUE(m_World.CommitPracticeStep(Stepped, SERVER_TICK_SPEED));
	EXPECT_EQ(Tile(0).m_Index, TILE_AIR);
	EXPECT_EQ(Tile(7).m_Number, 1);
}

TEST_F(PredictionDoorRebuild, ReplacingRegisteredCopiesClearsOnlyTheirOwnCollision)
{
	AddDoor(1, vec2(16, 16), vec2(112, 16), 1);
	AddDoor(2, vec2(48, 16), vec2(144, 16), 2);
	CPredictionTestWorld Copy;
	ASSERT_TRUE(Copy.CopyWorldClean(&m_World));
	Copy.ResetDoorCollision();
	ASSERT_EQ(Tile(2).m_Number, 2);

	// 来源只拥有几何数据。它的清空不应改写副本登记的碰撞。
	m_World.Clear();
	ASSERT_EQ(Tile(2).m_Number, 2);
	AddDoor(3, vec2(240, 16), vec2(336, 16), 1);
	AddDoor(4, vec2(272, 16), vec2(368, 16), 2);
	ASSERT_TRUE(Copy.CopyWorldClean(&m_World));
	EXPECT_EQ(Tile(2).m_Index, TILE_AIR);
	EXPECT_EQ(Tile(9).m_Index, TILE_AIR);
	Copy.ResetDoorCollision();
	EXPECT_EQ(Tile(9).m_Number, 2);

	// 基类指针直接销毁与世界替换都必须先解除排序链接并注销碰撞。
	auto *pDoor = Copy.GetEntity(4, CGameWorld::ENTTYPE_DOOR);
	ASSERT_NE(pDoor, nullptr);
	delete pDoor;
	EXPECT_EQ(Tile(11).m_Index, TILE_AIR);
	Copy.ResetDoorCollision();
	EXPECT_EQ(Tile(9).m_Number, 1);
}

TEST_F(PredictionDoorRebuild, CopyKeepsGeometryDataWithoutCopyingListIdentity)
{
	auto *pSource = AddDoor(1, vec2(16, 16), vec2(112, 16), 1);
	m_World.ResetDoorCollision();
	{
		CDoor Copy(*pSource);
		CLaserData Data{};
		Data.m_From = vec2(112, 16);
		Data.m_To = vec2(16, 16);
		Data.m_SwitchNumber = 1;
		EXPECT_TRUE(pSource->Match(Data));
		EXPECT_TRUE(Copy.Match(Data));
		EXPECT_EQ(Copy.GetPos(), pSource->GetPos());
		EXPECT_EQ(Copy.NextEntity(), nullptr);
		EXPECT_EQ(Copy.PreviousEntity(), nullptr);
		EXPECT_EQ(Copy.m_pParent, nullptr);
		EXPECT_EQ(Copy.m_pChild, nullptr);
	}
	EXPECT_EQ(Tile(1).m_Number, 1);
	m_World.ResetDoorCollision();
	ExpectMainList({pSource});
}

TEST_F(PredictionDoorRebuild, PreparedRebuildDoesNotAllocateOrThrow)
{
	AddDoor(1, vec2(16, 16), vec2(112, 16), 1);
	AddDoor(2, vec2(48, 16), vec2(144, 16), 2);
	bool Threw = false, Allocated;
	{
		CPredictionAllocationFailure Failure;
		try
		{
			m_World.ResetDoorCollision();
		}
		catch(...)
		{
			Threw = true;
		}
		Allocated = Failure.Triggered();
	}
	EXPECT_FALSE(Threw);
	EXPECT_FALSE(Allocated);
	EXPECT_EQ(Tile(2).m_Number, 2);
}

TEST_F(PredictionDoorRebuild, SnapshotFinalizationRebuildsWithoutAllocating)
{
	auto *pDoor = AddDoor(1, vec2(16, 16), vec2(112, 16), 1);
	m_World.NetObjBegin(CTeamsCore{}, 0);
	pDoor->Keep();
	bool Threw = false, Allocated, Rebuilt = false;
	{
		CPredictionAllocationFailure Failure;
		try
		{
			Rebuilt = m_World.NetObjEnd();
		}
		catch(...)
		{
			Threw = true;
		}
		Allocated = Failure.Triggered();
	}
	EXPECT_FALSE(Threw);
	EXPECT_FALSE(Allocated);
	EXPECT_TRUE(Rebuilt);
	EXPECT_EQ(Tile(1).m_Number, 1);
}

TEST_F(PredictionDoorRebuild, EmptyAndLargePreparedListsDoNotIntroduceCapacityOrAllocationLimits)
{
	for(const int Count : {0, 1, 1024, 1025})
	{
		SCOPED_TRACE(Count);
		for(int Id = 0; Id < Count; ++Id)
			AddDoor(Id, vec2(16, 16), vec2(17, 16), 1);
		bool Threw = false, Allocated;
		{
			CPredictionAllocationFailure Failure;
			try
			{
				m_World.ResetDoorCollision();
			}
			catch(...)
			{
				Threw = true;
			}
			Allocated = Failure.Triggered();
		}
		EXPECT_FALSE(Threw);
		EXPECT_FALSE(Allocated);
		m_World.Clear();
	}
}

TEST_F(PredictionDoorRebuild, InvalidOriginDoesNotBlockRebuildingValidDoor)
{
	auto *pValid = AddDoor(1, vec2(16, 16), vec2(112, 16), 1);
	auto *pInvalid = AddDoor(2, vec2(2147483648.0f, 0), vec2(0, 0), 2);
	m_World.ResetDoorCollision();
	EXPECT_EQ(Tile(1).m_Number, 1);
	ExpectMainList({pInvalid, pValid});
}

TEST_F(PredictionDoorRebuild, ConfiguredMapLengthRestoresShortenedDoorFootprint)
{
	m_Map.SetGameTile(0, 0, ENTITY_OFFSET + ENTITY_DOOR);
	m_Map.SetGameTile(1, 0, ENTITY_OFFSET + ENTITY_LASER_LONG);
	AddDoor(1, vec2(16, 16), vec2(48, 16), 1);
	m_World.ResetDoorCollision();
	EXPECT_EQ(Tile(7).m_Number, 1);
	EXPECT_EQ(Tile(7).m_Index, TILE_STOPA);
}

TEST_F(PredictionDoorRebuild, SolidTileStopsWritingAndRemovalClearsOnlyDoorFootprint)
{
	m_Map.SetGameTile(2, 0, TILE_SOLID);
	AddDoor(1, vec2(16, 16), vec2(144, 16), 1);
	m_World.ResetDoorCollision();
	ASSERT_EQ(Tile(1).m_Index, TILE_STOPA);
	EXPECT_EQ(Tile(2).m_Index, 0);
	EXPECT_EQ(Tile(3).m_Index, 0);
	m_World.NetObjBegin(CTeamsCore{}, 0);
	EXPECT_TRUE(m_World.NetObjEnd());
	EXPECT_EQ(Tile(1).m_Index, 0);
	EXPECT_EQ(m_Collision.GetTile(64, 16), TILE_SOLID);
}

TEST_F(PredictionDoorRebuild, SnapshotEntityAllocationFailureClearsPublishedCollisionAndAllowsRetry)
{
	AddDoor(1, vec2(16, 16), vec2(112, 16), 1);
	m_World.ResetDoorCollision();
	ASSERT_EQ(Tile(1).m_Index, TILE_STOPA);

	m_World.m_WorldConfig.m_PredictTiles = true;
	CNetObj_DDNetLaser Door{};
	Door.m_FromX = 112;
	Door.m_FromY = Door.m_ToX = Door.m_ToY = 16;
	Door.m_Type = LASERTYPE_DOOR;
	Door.m_Owner = -1;
	Door.m_SwitchNumber = 1;
	m_World.NetObjBegin(CTeamsCore{}, 0);
	m_World.NetObjAdd(1, NETOBJTYPE_DDNETLASER, &Door, nullptr);

	bool Triggered;
	std::size_t Attempts;
	bool Rebuilt;
	{
		CPredictionAllocationFailure Failure;
		m_World.NetObjAdd(2, NETOBJTYPE_DDNETLASER, &Door, nullptr);
		m_World.NetObjAdd(3, NETOBJTYPE_DDNETLASER, &Door, nullptr);
		Rebuilt = m_World.NetObjEnd();
		Triggered = Failure.Triggered();
		Attempts = Failure.Attempts();
	}
	EXPECT_TRUE(Triggered);
	EXPECT_EQ(Attempts, 1u);
	EXPECT_FALSE(Rebuilt);
	EXPECT_EQ(CGameWorld::CEntityIterator(&m_World, CGameWorld::ENTTYPE_DOOR).Next(), nullptr);
	EXPECT_EQ(Tile(1).m_Index, 0);

	m_World.NetObjBegin(CTeamsCore{}, 0);
	m_World.NetObjAdd(2, NETOBJTYPE_DDNETLASER, &Door, nullptr);
	ASSERT_TRUE(m_World.NetObjEnd());
	EXPECT_NE(m_World.GetEntity(2, CGameWorld::ENTTYPE_DOOR), nullptr);
	EXPECT_EQ(Tile(1).m_Index, TILE_STOPA);
}

TEST_F(PredictionDoorRebuild, CharacterTilePredictionIgnoresDoorMissingFromWorldSwitchTable)
{
	m_World.m_WorldConfig.m_PredictDDRace = true;
	CNetObj_Character Character{};
	Character.m_X = Character.m_Y = 16;
	Character.m_HookedPlayer = -1;
	Character.m_Weapon = WEAPON_HAMMER;
	m_World.NetObjBegin(CTeamsCore{}, 0);
	m_World.NetCharAdd(0, &Character, nullptr, 0, true);
	ASSERT_TRUE(m_World.NetObjEnd());
	auto *pChar = m_World.GetCharacterById(0);
	ASSERT_NE(pChar, nullptr);
	AddDoor(1, vec2(48, 16), vec2(112, 16), 3);
	m_World.ResetDoorCollision();
	ASSERT_EQ(Tile(1).m_Index, TILE_STOPA);
	m_World.EditSwitchers()[3].m_aStatus[TEAM_FLOCK] = true;

	// 核心远离门，测的是角色通过 m_Pos 查询图块移动限制的路径。
	CCharacterCore Core = pChar->GetCore();
	Core.m_Pos = vec2(384, 384);
	pChar->SetCore(Core);
	pChar->Tick();
	pChar->SetVelocity(vec2(2, 0));
	EXPECT_EQ(pChar->Core()->m_Vel.x, 0.0f);

	m_World.EditSwitchers().resize(2);
	pChar->m_PrevPos = pChar->m_Pos;
	pChar->Tick();
	pChar->SetVelocity(vec2(2, 0));
	EXPECT_EQ(pChar->Core()->m_Vel.x, 2.0f);
}

TEST_F(PredictionDoorRebuild, SnapshotCharacterAllocationFailureClearsBothCharacterIndexes)
{
	CNetObj_Character Character{};
	Character.m_HookedPlayer = -1;
	Character.m_Weapon = WEAPON_HAMMER;
	CTeamsCore Teams;
	Teams.Team(0, TEAM_FLOCK);
	Teams.Team(1, TEAM_FLOCK);
	m_World.NetObjBegin(Teams, 0);
	m_World.NetCharAdd(0, &Character, nullptr, 0, true);
	ASSERT_TRUE(m_World.NetObjEnd());
	ASSERT_NE(m_World.GetCharacterById(0), nullptr);
	ASSERT_NE(m_World.m_Core.m_apCharacters[0], nullptr);

	m_World.NetObjBegin(Teams, 0);
	m_World.NetCharAdd(0, &Character, nullptr, 0, true);
	bool Triggered;
	{
		CPredictionAllocationFailure Failure;
		m_World.NetCharAdd(1, &Character, nullptr, 0, false);
		Triggered = Failure.Triggered();
	}
	EXPECT_TRUE(Triggered);
	EXPECT_FALSE(m_World.NetObjEnd());
	EXPECT_EQ(m_World.GetCharacterById(0), nullptr);
	EXPECT_EQ(m_World.m_Core.m_apCharacters[0], nullptr);
	EXPECT_EQ(m_World.GetCharacterById(1), nullptr);
	EXPECT_EQ(m_World.m_Core.m_apCharacters[1], nullptr);
}

TEST_F(PredictionDoorRebuild, DoorAllocationFailureClearsCollisionAndAllowsRetry)
{
	m_Map.SetGameTile(0, 0, TILE_SOLID);
	bool Threw = false;
	bool Triggered;
	{
		CPredictionAllocationFailure Failure;
		try
		{
			m_Collision.Init(&m_Layers);
		}
		catch(const std::bad_alloc &)
		{
			Threw = true;
		}
		Triggered = Failure.Triggered();
	}

	ASSERT_TRUE(Triggered);
	ASSERT_TRUE(Threw);
	EXPECT_EQ(m_Collision.Layers(), nullptr);
	EXPECT_EQ(m_Collision.GameLayer(), nullptr);
	EXPECT_EQ(m_Collision.SwitchLayer(), nullptr);
	EXPECT_EQ(m_Collision.GetWidth(), 0);
	EXPECT_EQ(m_Collision.GetHeight(), 0);

	m_Collision.Init(&m_Layers);
	EXPECT_EQ(m_Collision.GetTile(16, 16), TILE_SOLID);
	m_Collision.SetDoorCollisionAt(48, 16, TILE_STOPA, 0, 3);
	EXPECT_EQ(Tile(1).m_Index, TILE_STOPA);
}

TEST(CollisionDoorLayer, NegativeSwitchDataSizeKeepsDoorGeometryFallback)
{
	class CInvalidSwitchSizeMap : public CPredictionCollisionMap
	{
		int GetDataSize(int Index) const override
		{
			return Index == 1 ? -1 : CPredictionCollisionMap::GetDataSize(Index);
		}
	};

	CInvalidSwitchSizeMap Map;
	Map.SetGameTile(0, 0, TILE_SOLID);
	CLayers Layers;
	Layers.Init(&Map, false);
	CCollision Collision;
	Collision.Init(&Layers);

	EXPECT_EQ(Collision.GetTile(16, 16), TILE_SOLID);
	EXPECT_EQ(Collision.SwitchLayer(), nullptr);
	Collision.SetDoorCollisionAt(48, 16, TILE_STOPA, 0, 0);
	CDoorTile Door{};
	Collision.GetDoorTile(1, &Door);
	EXPECT_EQ(Door.m_Index, TILE_STOPA);
}
