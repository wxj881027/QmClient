#include <base/mem.h>

#include <engine/shared/datafile.h>
#include <engine/shared/linereader.h>
#include <engine/shared/map.h>

#include <game/gamecore.h>
#include <game/map/map_load_task.h>
#include <game/map/prepared_map.h>
#include <game/mapitems.h>

#include <gtest/gtest.h>
#include <test/support/tracked_allocation_resource.h>
#include <test/test.h>

#include <array>
#include <cstdlib>
#include <limits>
#include <memory>
#include <utility>

namespace
{
	class MapLoadAllocation : public ::testing::Test
	{
	protected:
		enum class ELayout
		{
			STANDARD,
			TILESKIP,
			MIXED,
		};
		enum class ECorruption
		{
			NONE,
			DUPLICATE_LAYERS,
			SHORT_GAME,
			SHORT_DECOR,
			DUPLICATE_TILE_DATA,
			EARLY_SKIP,
			BAD_PADDING,
		};
		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage;
		std::unique_ptr<CMap> m_pMap;
		const void *m_pPreviousGame = nullptr;
		unsigned m_PreviousCrc = 0;

		void Write(const char *pFilename, const char *pTag, ECorruption Corruption = ECorruption::NONE, ELayout Layout = ELayout::STANDARD)
		{
			CDataFileWriter Writer;
			ASSERT_TRUE(Writer.Open(m_pStorage.get(), pFilename));
			ASSERT_EQ(Writer.AddDataString(pTag), 0);
			CMapItemVersion Version{};
			Version.m_Version = 1;
			ASSERT_GE(Writer.AddItem(MAPITEMTYPE_VERSION, 0, sizeof(Version), &Version), 0);
			const auto AddLayer = [&](int Id, const char *pName, bool Game, bool Short) {
				std::array<CTile, 4> aTiles{};
				if(!Game)
					aTiles.fill(CTile{9, 0, 0, 0});
				if(Layout == ELayout::TILESKIP)
				{
					aTiles.back().m_Skip = 255;
					if(Game && Corruption == ECorruption::EARLY_SKIP)
						aTiles.front().m_Skip = 1;
					if(Game && Corruption == ECorruption::BAD_PADDING)
						aTiles.back().m_MustBe0 = 1;
				}
				CMapItemLayerTilemap Layer{};
				Layer.m_Version = Layout == ELayout::TILESKIP ? 4 : 3;
				Layer.m_Layer.m_Type = LAYERTYPE_TILES;
				Layer.m_Width = Layer.m_Height = 2;
				Layer.m_Flags = Game ? TILESLAYERFLAG_GAME : 0;
				Layer.m_Image = -1;
				Layer.m_ColorEnv = -1;
				Layer.m_Color = CColor(255, 255, 255, 255);
				Layer.m_Tele = Layer.m_Speedup = Layer.m_Front = Layer.m_Switch = Layer.m_Tune = -1;
				Layer.m_Data = Writer.AddData(Short ? sizeof(CTile) : sizeof(aTiles), aTiles.data());
				ASSERT_EQ(Layer.m_Data, Id + 1);
				if(!Game && Corruption == ECorruption::DUPLICATE_TILE_DATA)
					Layer.m_Data = 1;
				StrToInts(Layer.m_aName, std::size(Layer.m_aName), pName);
				ASSERT_GE(Writer.AddItem(MAPITEMTYPE_LAYER, Id, sizeof(Layer), &Layer), 0);
			};
			ASSERT_NO_FATAL_FAILURE(AddLayer(0, "Game", true, Corruption == ECorruption::SHORT_GAME));
			ASSERT_NO_FATAL_FAILURE(AddLayer(1, "Decor", false, Corruption == ECorruption::SHORT_DECOR));
			CMapItemGroup Group{};
			Group.m_Version = 3;
			Group.m_ParallaxX = Group.m_ParallaxY = 100;
			Group.m_NumLayers = 2;
			if(Layout == ELayout::MIXED)
			{
				CMapItemLayerQuads Quads{};
				Quads.m_Layer.m_Type = LAYERTYPE_QUADS;
				Quads.m_Data = Writer.AddDataString("quads");
				ASSERT_EQ(Quads.m_Data, 3);
				ASSERT_GE(Writer.AddItem(MAPITEMTYPE_LAYER, Group.m_NumLayers++, sizeof(Quads), &Quads), 0);
				CMapItemLayerSounds Sounds{};
				Sounds.m_Layer.m_Type = LAYERTYPE_SOUNDS;
				Sounds.m_Data = Writer.AddDataString("sounds");
				ASSERT_EQ(Sounds.m_Data, 4);
				ASSERT_GE(Writer.AddItem(MAPITEMTYPE_LAYER, Group.m_NumLayers++, sizeof(Sounds), &Sounds), 0);
			}
			StrToInts(Group.m_aName, std::size(Group.m_aName), "Game");
			ASSERT_GE(Writer.AddItem(MAPITEMTYPE_GROUP, 0, sizeof(Group), &Group), 0);
			if(Corruption == ECorruption::DUPLICATE_LAYERS)
				ASSERT_GE(Writer.AddItem(MAPITEMTYPE_GROUP, 1, sizeof(Group), &Group), 0);
			ASSERT_TRUE(Writer.Finish());
		}
		static void OpenEmptySettings(CLineReader &Lines)
		{
			auto *pEmpty = static_cast<char *>(calloc(1, 1));
			ASSERT_NE(pEmpty, nullptr);
			Lines.OpenBuffer(pEmpty);
		}
		void LoadPrevious()
		{
			ASSERT_TRUE(m_pMap->Load("old.map", IStorage::TYPE_SAVE));
			m_pPreviousGame = m_pMap->GetData(1);
			ASSERT_NE(m_pPreviousGame, nullptr);
			m_PreviousCrc = m_pMap->Crc();
		}
		void ExpectPrevious()
		{
			ASSERT_TRUE(m_pMap->IsLoaded());
			EXPECT_STREQ(m_pMap->GetDataString(0), "old");
			EXPECT_EQ(m_pMap->GetData(1), m_pPreviousGame);
			EXPECT_EQ(m_pMap->Crc(), m_PreviousCrc);
		}
		void SetUp() override
		{
			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			ASSERT_NO_FATAL_FAILURE(Write("old.map", "old"));
			ASSERT_NO_FATAL_FAILURE(Write("new.map", "new"));
			m_pMap = std::make_unique<CMap>(m_pStorage.get());
			ASSERT_NO_FATAL_FAILURE(LoadPrevious());
		}
	};
}

TEST_F(MapLoadAllocation, ExistingVirtualEntryLoadsAndPublishesTheNewMap)
{
	IEngineMap &Interface = *m_pMap;
	ASSERT_TRUE(Interface.Load("new.map", IStorage::TYPE_SAVE));
	EXPECT_TRUE(m_pMap->IsLoaded());
	EXPECT_STREQ(m_pMap->GetDataString(0), "new");
	EXPECT_NE(m_pMap->GetData(1), nullptr);
}

TEST_F(MapLoadAllocation, WrongVersionIsRejectedBeforeLayerPreparationAndLeavesLiveMapIntact)
{
	CTrackedAllocationResource Memory;
	CMap::SLoadOptions Options;
	Options.m_pPreparationMemory = &Memory;
	bool Compared = false;
	SHA256_DIGEST Wanted{};
	unsigned WantedCrc = 0;
	Options.m_AcceptIdentity = [&](const SHA256_DIGEST &Hash, unsigned Crc) {
		Wanted = Hash;
		WantedCrc = Crc;
		Compared = true;
		return false;
	};
	ASSERT_FALSE(m_pMap->Load("new.map", IStorage::TYPE_SAVE, Options));
	ASSERT_TRUE(Compared);
	EXPECT_EQ(Memory.m_Allocations, 0);
	ExpectPrevious();

	Options.m_AcceptIdentity = [&](const SHA256_DIGEST &Hash, unsigned Crc) {
		return sha256_comp(Hash, Wanted) == 0 && Crc == WantedCrc;
	};
	ASSERT_TRUE(m_pMap->Load("new.map", IStorage::TYPE_SAVE, Options));
	EXPECT_GT(Memory.m_Allocations, 0);
	EXPECT_EQ(sha256_comp(m_pMap->Sha256(), Wanted), 0);
	EXPECT_EQ(m_pMap->Crc(), WantedCrc);
	EXPECT_STREQ(m_pMap->GetDataString(0), "new");
}

TEST_F(MapLoadAllocation, CancellationAfterMetadataKeepsThePreviousMapAndReleasesScratch)
{
	CTrackedAllocationResource Memory;
	CMap::SLoadOptions Options;
	Options.m_pPreparationMemory = &Memory;
	Options.m_Cancelled = [&] { return Memory.m_Allocations > 0; };
	EXPECT_FALSE(m_pMap->Load("new.map", IStorage::TYPE_SAVE, Options));
	EXPECT_GT(Memory.m_Allocations, 0);
	EXPECT_EQ(Memory.m_Live, 0);
	ExpectPrevious();
	Options.m_Cancelled = {};
	ASSERT_TRUE(m_pMap->Load("new.map", IStorage::TYPE_SAVE, Options));
	EXPECT_STREQ(m_pMap->GetDataString(0), "new");
}

TEST_F(MapLoadAllocation, SuccessfulPreparationReleasesScratchBeforeReturning)
{
	CTrackedAllocationResource Memory;
	ASSERT_TRUE(m_pMap->Load("new.map", IStorage::TYPE_SAVE, {.m_pPreparationMemory = &Memory}));
	EXPECT_GT(Memory.m_Allocations, 0);
	EXPECT_EQ(Memory.m_Live, 0);
	EXPECT_STREQ(m_pMap->GetDataString(0), "new");
}

TEST_F(MapLoadAllocation, EveryIndexAllocationFailurePreservesThePreviousMapAndCanRetry)
{
	CTrackedAllocationResource Baseline;
	CMap Probe(m_pStorage.get());
	ASSERT_TRUE(Probe.Load("new.map", IStorage::TYPE_SAVE, {.m_pPreparationMemory = &Baseline}));
	ASSERT_GT(Baseline.m_Allocations, 0);
	ASSERT_EQ(Baseline.m_Live, 0);
	Probe.Unload();
	for(int FailAt = 1; FailAt <= Baseline.m_Allocations; ++FailAt)
	{
		SCOPED_TRACE(FailAt);
		ASSERT_NO_FATAL_FAILURE(LoadPrevious());
		CTrackedAllocationResource Memory;
		Memory.m_FailAt = FailAt;
		bool Loaded = true;
		EXPECT_NO_THROW(Loaded = m_pMap->Load("new.map", IStorage::TYPE_SAVE, {.m_pPreparationMemory = &Memory}));
		ASSERT_FALSE(Loaded);
		EXPECT_EQ(Memory.m_Allocations, FailAt);
		EXPECT_EQ(Memory.m_Live, 0);
		ExpectPrevious();
		Memory.m_FailAt = -1;
		ASSERT_TRUE(m_pMap->Load("new.map", IStorage::TYPE_SAVE, {.m_pPreparationMemory = &Memory}));
		EXPECT_EQ(Memory.m_Live, 0);
		EXPECT_STREQ(m_pMap->GetDataString(0), "new");
	}
}

TEST_F(MapLoadAllocation, NullIndexAllocationReturnsFailureWithoutReplacingTheMap)
{
	CTrackedAllocationResource Memory;
	Memory.m_FailAt = 1;
	Memory.m_ReturnNull = true;
	EXPECT_FALSE(m_pMap->Load("new.map", IStorage::TYPE_SAVE, {.m_pPreparationMemory = &Memory}));
	EXPECT_EQ(Memory.m_Live, 0);
	ExpectPrevious();
}

TEST_F(MapLoadAllocation, UnknownPreparationExceptionReturnsFailureAndKeepsTheMap)
{
	CTrackedAllocationResource Memory;
	Memory.m_FailAt = 1;
	Memory.m_ThrowUnknown = true;
	EXPECT_FALSE(m_pMap->Load("new.map", IStorage::TYPE_SAVE, {.m_pPreparationMemory = &Memory}));
	EXPECT_EQ(Memory.m_Live, 0);
	ExpectPrevious();
}

TEST_F(MapLoadAllocation, FailureAfterExplicitUnloadStaysUnloadedAndCanRetry)
{
	m_pMap->Unload();
	CTrackedAllocationResource Memory;
	Memory.m_FailAt = 1;
	EXPECT_FALSE(m_pMap->Load("new.map", IStorage::TYPE_SAVE, {.m_pPreparationMemory = &Memory}));
	EXPECT_FALSE(m_pMap->IsLoaded());
	EXPECT_EQ(m_pMap->File(), nullptr);
	EXPECT_EQ(Memory.m_Live, 0);
	Memory.m_FailAt = -1;
	ASSERT_TRUE(m_pMap->Load("new.map", IStorage::TYPE_SAVE, {.m_pPreparationMemory = &Memory}));
	EXPECT_STREQ(m_pMap->GetDataString(0), "new");
}

TEST_F(MapLoadAllocation, DuplicateLayerReferencesKeepThePreviousMapAndReleaseScratch)
{
	ASSERT_NO_FATAL_FAILURE(Write("duplicate.map", "candidate", ECorruption::DUPLICATE_LAYERS));
	CTrackedAllocationResource Memory;
	EXPECT_FALSE(m_pMap->Load("duplicate.map", IStorage::TYPE_SAVE, {.m_pPreparationMemory = &Memory}));
	EXPECT_EQ(Memory.m_Live, 0);
	ExpectPrevious();
}

TEST_F(MapLoadAllocation, InvalidRequiredGameDataCannotPublishTheCandidate)
{
	ASSERT_NO_FATAL_FAILURE(Write("bad-game.map", "candidate", ECorruption::SHORT_GAME));
	CTrackedAllocationResource Memory;
	EXPECT_FALSE(m_pMap->Load("bad-game.map", IStorage::TYPE_SAVE, {.m_pPreparationMemory = &Memory}));
	EXPECT_EQ(Memory.m_Live, 0);
	ExpectPrevious();
}

TEST_F(MapLoadAllocation, InvalidOptionalTileDataStillFailsLazilyAfterSuccessfulLoad)
{
	ASSERT_NO_FATAL_FAILURE(Write("bad-decor.map", "candidate", ECorruption::SHORT_DECOR));
	CTrackedAllocationResource Memory;
	ASSERT_TRUE(m_pMap->Load("bad-decor.map", IStorage::TYPE_SAVE, {.m_pPreparationMemory = &Memory}));
	EXPECT_EQ(Memory.m_Live, 0);
	EXPECT_EQ(m_pMap->GetData(2), nullptr);
	EXPECT_TRUE(m_pMap->IsLoaded());
	EXPECT_NE(m_pMap->GetData(1), nullptr);
	EXPECT_STREQ(m_pMap->GetDataString(0), "candidate");
}

TEST_F(MapLoadAllocation, TemporaryPreparationDomainIsNotBorrowedByLazyTileProcessing)
{
	{
		CTrackedAllocationResource Memory;
		ASSERT_TRUE(m_pMap->Load("new.map", IStorage::TYPE_SAVE, {.m_pPreparationMemory = &Memory}));
		EXPECT_EQ(Memory.m_Live, 0);
	}
	const auto *pDecor = static_cast<const CTile *>(m_pMap->GetData(2));
	ASSERT_NE(pDecor, nullptr);
	EXPECT_EQ(m_pMap->GetDataSize(2), 4 * sizeof(CTile));
	EXPECT_EQ(pDecor[3].m_Index, 9);
	m_pMap->Unload();
	EXPECT_FALSE(m_pMap->IsLoaded());
}

TEST_F(MapLoadAllocation, TransferredPhysicsKeepsTheOriginalLayerRecordsAndBindsThePermanentMap)
{
	CMap Target(m_pStorage.get());
	CLayers Layers;
	CCollision Collision;
	{
		CPreparedMapPhysics Prepared;
		ASSERT_TRUE(Prepared.Prepare(*m_pMap, [] { return false; }));
		auto *pOriginalGroup = Prepared.Layers().GameGroup();
		auto *pOriginalLayer = Prepared.Layers().GameLayer();
		ASSERT_NE(pOriginalLayer, nullptr);
		EXPECT_FALSE(Prepared.AdoptInto(&Target, Layers, Collision));
		EXPECT_EQ(Layers.Map(), nullptr);
		Target.Adopt(std::move(*m_pMap), Prepared.Layers());
		m_pMap.reset();
		ASSERT_TRUE(Prepared.AdoptInto(&Target, Layers, Collision));
		EXPECT_FALSE(Prepared.AdoptInto(&Target, Layers, Collision));
		EXPECT_EQ(Layers.GameGroup(), pOriginalGroup);
		EXPECT_EQ(Layers.GameLayer(), pOriginalLayer);
	}
	ASSERT_EQ(Layers.Map(), &Target);
	EXPECT_EQ(Layers.GetGroup(0), Layers.GameGroup());
	EXPECT_EQ(static_cast<void *>(Layers.GetLayer(0)), static_cast<void *>(Layers.GameLayer()));
	EXPECT_EQ(Collision.Layers(), &Layers);
	EXPECT_EQ(Collision.GetWidth(), 2);
	EXPECT_EQ(Collision.GetHeight(), 2);
	EXPECT_EQ(Target.GetData(1), m_pPreviousGame);
	EXPECT_EQ(Target.TakeData(1), nullptr);
	Layers.PrepareDesignTileSkips().Finish();
	const auto *pDecor = static_cast<const CTile *>(Target.GetData(2));
	ASSERT_NE(pDecor, nullptr);
	EXPECT_EQ(pDecor[3].m_Index, 9);
}

TEST_F(MapLoadAllocation, CanceledGameLayerWorkCannotBeAdoptedAndCanBePreparedAgain)
{
	CPreparedMapPhysics Prepared;
	CLayers Layers;
	CCollision Collision;
	const auto CancelWhenBound = [&] { return Prepared.Layers().Map() != nullptr; };
	EXPECT_FALSE(Prepared.Prepare(*m_pMap, CancelWhenBound));
	EXPECT_FALSE(Prepared.AdoptInto(m_pMap.get(), Layers, Collision));
	EXPECT_EQ(Layers.Map(), nullptr);
	EXPECT_EQ(Collision.Layers(), nullptr);
	ExpectPrevious();
	ASSERT_TRUE(Prepared.Prepare(*m_pMap, [] { return false; }));
	EXPECT_TRUE(Prepared.AdoptInto(m_pMap.get(), Layers, Collision));
	EXPECT_EQ(Collision.Layers(), &Layers);
	EXPECT_EQ(Layers.Map(), m_pMap.get());
}

TEST_F(MapLoadAllocation, SelfAdoptionAndFailedReplacementKeepPinnedLayerData)
{
	m_pMap->PinLayerData();
	CMap &Alias = *m_pMap;
	m_pMap->Adopt(std::move(Alias));
	ASSERT_NO_FATAL_FAILURE(Write("duplicate-data.map", "candidate", ECorruption::DUPLICATE_TILE_DATA));
	EXPECT_FALSE(m_pMap->Load("duplicate-data.map", IStorage::TYPE_SAVE));
	EXPECT_EQ(m_pMap->TakeData(1), nullptr);
	m_pMap->UnloadData(1);
	ExpectPrevious();

	CMap Target(m_pStorage.get());
	Target.Adopt(std::move(*m_pMap));
	EXPECT_FALSE(m_pMap->IsLoaded());
	EXPECT_EQ(Target.TakeData(1), nullptr);
	EXPECT_EQ(Target.GetData(1), m_pPreviousGame);
	ASSERT_NE(Target.GetData(0), nullptr);
	std::unique_ptr<void, decltype(&free)> pTag(Target.TakeData(0), free);
	ASSERT_NE(pTag, nullptr);
	EXPECT_STREQ(static_cast<const char *>(pTag.get()), "old");
	ASSERT_TRUE(Target.Load("new.map", IStorage::TYPE_SAVE));
	std::unique_ptr<void, decltype(&free)> pGame(Target.TakeData(1), free);
	EXPECT_NE(pGame, nullptr);
}

TEST_F(MapLoadAllocation, ExactTileskipRecordsKeepTheDecodedBufferAndNormalizeLastRun)
{
	class COperations : public CDataFileReader::IOperations
	{
	public:
		void *m_pLastOutput = nullptr;
		void *Allocate(size_t Size) noexcept override
		{
			void *pData = IOperations::Allocate(Size);
			if(Size == 4 * sizeof(CTile))
				m_pLastOutput = pData;
			return pData;
		}
	} Operations;
	ASSERT_NO_FATAL_FAILURE(Write("exact.map", "exact", ECorruption::NONE, ELayout::TILESKIP));
	CMap Map(m_pStorage.get());
	ASSERT_TRUE(Map.Load("exact.map", IStorage::TYPE_SAVE, {.m_pOperations = &Operations}));
	for(int Index : {1, 2})
	{
		const auto *pTiles = static_cast<const CTile *>(Map.GetData(Index));
		ASSERT_NE(pTiles, nullptr);
		EXPECT_EQ(pTiles, Operations.m_pLastOutput);
		EXPECT_EQ(pTiles[3].m_Skip, 0);
		EXPECT_EQ(pTiles[3].m_Index, Index == 1 ? 0 : 9);
		EXPECT_EQ(Map.GetDataSize(Index), 4 * sizeof(CTile));
	}
}

TEST_F(MapLoadAllocation, EqualRecordCountStillRejectsEarlyRunsAndInvalidPadding)
{
	for(ECorruption Corruption : {ECorruption::EARLY_SKIP, ECorruption::BAD_PADDING})
	{
		ASSERT_NO_FATAL_FAILURE(Write("bad-skip.map", "candidate", Corruption, ELayout::TILESKIP));
		EXPECT_FALSE(m_pMap->Load("bad-skip.map", IStorage::TYPE_SAVE));
		ExpectPrevious();
	}
}

TEST_F(MapLoadAllocation, SettingsImportTransfersProcessedDataButCopiesPinnedLayers)
{
	class COperations : public CDataFileWriter::IOperations
	{
	public:
		void *Allocate(size_t Size) noexcept override
		{
			// 只拒绝再次分配处理后的标签，固定图层及压缩缓冲仍可分配。
			return Size == 7 ? nullptr : IOperations::Allocate(Size);
		}
	} Operations;
	m_pMap->GetReader()->AddDataProcessor(0, [](void *pData, size_t, const std::function<bool()> &) -> std::pair<void *, size_t> {
		free(pData);
		void *pNew = malloc(7);
		if(pNew)
			mem_copy(pNew, "longer", 7);
		return {pNew, 7};
	});
	m_pMap->PinLayerData();
	auto *pGame = static_cast<CTile *>(m_pMap->GetData(1));
	ASSERT_NE(pGame, nullptr);
	pGame[0].m_Index = 3;
	CLineReader Lines;
	ASSERT_NO_FATAL_FAILURE(OpenEmptySettings(Lines));
	CDataFileWriter Writer(&Operations);
	ASSERT_EQ(m_pMap->PrepareSettingsImport(Lines, Writer), CMap::ESettingsImport::PREPARED);
	EXPECT_EQ(m_pMap->GetDataSize(0), 4);
	ASSERT_EQ(m_pMap->GetData(1), pGame);
	pGame[0].m_Index = 5;
	m_pMap->Unload();
	ASSERT_TRUE(Writer.Open(m_pStorage.get(), "imported.map"));
	ASSERT_TRUE(Writer.Finish());

	CMap Reloaded(m_pStorage.get());
	ASSERT_TRUE(Reloaded.Load("imported.map", IStorage::TYPE_SAVE));
	EXPECT_STREQ(Reloaded.GetDataString(0), "longer");
	const auto *pSaved = static_cast<const CTile *>(Reloaded.GetData(1));
	ASSERT_NE(pSaved, nullptr);
	EXPECT_EQ(pSaved[0].m_Index, 3);
}

TEST_F(MapLoadAllocation, QuadsAndSoundsStayPinnedWithoutPinningUnrelatedBlocks)
{
	ASSERT_NO_FATAL_FAILURE(Write("mixed.map", "tag", ECorruption::NONE, ELayout::MIXED));
	{
		CTrackedAllocationResource Memory;
		ASSERT_TRUE(m_pMap->Load("mixed.map", IStorage::TYPE_SAVE, {.m_pPreparationMemory = &Memory}));
		EXPECT_EQ(Memory.m_Live, 0);
	}
	EXPECT_TRUE(m_pMap->CanReadCompressedData(3));
	EXPECT_TRUE(m_pMap->CanReadCompressedData(4));
	m_pMap->PinLayerData();
	EXPECT_TRUE(m_pMap->CanReadCompressedData(0));
	for(int Index : {3, 4})
	{
		EXPECT_FALSE(m_pMap->CanReadCompressedData(Index));
		const char *pTag = m_pMap->GetDataString(Index);
		ASSERT_STREQ(pTag, Index == 3 ? "quads" : "sounds");
		EXPECT_EQ(m_pMap->TakeData(Index), nullptr);
		m_pMap->UnloadData(Index);
		EXPECT_EQ(m_pMap->GetData(Index), pTag);
	}
}

TEST_F(MapLoadAllocation, SettingsImportRejectsCachedDataAboveTheMapBudget)
{
	// 仅伪造处理器返回的逻辑长度，不分配或读取超大缓冲。
	m_pMap->GetReader()->AddDataProcessor(0, [](void *pData, size_t, const std::function<bool()> &) {
		return std::make_pair(pData, static_cast<size_t>(std::numeric_limits<int>::max()));
	});
	ASSERT_NE(m_pMap->GetData(0), nullptr);
	ASSERT_EQ(m_pMap->GetData(0), nullptr);
	CLineReader Lines;
	ASSERT_NO_FATAL_FAILURE(OpenEmptySettings(Lines));
	CDataFileWriter Writer;
	EXPECT_EQ(m_pMap->PrepareSettingsImport(Lines, Writer), CMap::ESettingsImport::FAILED);
	EXPECT_FALSE(Writer.Open(m_pStorage.get(), "rejected.map"));
	EXPECT_FALSE(Writer.Finish());
}
