#include <base/math.h>
#include <base/mem.h>

#include <engine/engine.h>
#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/shared/datafile.h>
#include <engine/storage.h>

#include <game/client/components/mapimages.h>
#include <game/client/components/qmclient/background_map_load_job.h>
#include <game/client/components/qmclient/map_image_decode_job.h>
#include <game/client/components/qmclient/map_preview_tiles.h>
#include <game/gamecore.h>

#include <gtest/gtest.h>
#include <test/support/datafile_reader_operations.h>
#include <test/support/icon_benchmark_graphics.h>
#include <test/support/job_wait.h>
#include <test/test.h>

#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <new>
#include <stdexcept>
#include <utility>
#include <vector>

namespace
{
	class MapImageStream : public ::testing::Test
	{
	protected:
		class CReads final : public CTestDatafileReaderOperations
		{
		public:
			IJob *m_pAbort = nullptr;
			bool m_Corrupt = false;
			int m_ShortReadAt = 0;

			unsigned Read(IOHANDLE File, void *pData, unsigned Size) noexcept override
			{
				if(m_Reads + 1 == m_ShortReadAt && Size > 0)
					--Size;
				const unsigned Bytes = CTestDatafileReaderOperations::Read(File, pData, Size);
				if(m_pAbort)
					m_pAbort->Abort();
				if(m_Corrupt && Bytes > 0)
					static_cast<uint8_t *>(pData)[Bytes - 1] ^= 1;
				return Bytes;
			}
		};

		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage;
		CReads m_Operations;
		std::shared_ptr<CDataFileReader> m_pReader = std::make_shared<CDataFileReader>();
		std::vector<uint8_t> m_vPixels;

		void Prepare(int Width, int Height, size_t Extra = 0)
		{
			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			m_vPixels.resize(static_cast<size_t>(Width) * Height * 4 + Extra);
			uint32_t Seed = 0x8d16e4a9u;
			for(auto &Byte : m_vPixels)
			{
				Seed = Seed * 1664525u + 1013904223u;
				Byte = static_cast<uint8_t>(Seed >> 24);
			}
			CDataFileWriter Writer;
			ASSERT_TRUE(Writer.Open(m_pStorage.get(), "stream.map"));
			ASSERT_EQ(Writer.AddData(m_vPixels.size(), m_vPixels.data()), 0);
			ASSERT_TRUE(Writer.Finish());
			ASSERT_TRUE(m_pReader->Open(m_pStorage.get(), "stream.map", IStorage::TYPE_SAVE, nullptr, &m_Operations));
		}

		void Configure(CMapImageDecodeJob &Job, int Width, int Height, int Limit)
		{
			Job.m_pEmbeddedMap = m_pReader;
			Job.m_MapDataIndex = 0;
			Job.m_Image.m_Width = Width;
			Job.m_Image.m_Height = Height;
			Job.m_Image.m_Format = CImageInfo::FORMAT_RGBA;
			Job.m_MaxDimension = Limit;
		}
	};
} // namespace

namespace
{
	class CAtlasEngine final : public IEngine
	{
	public:
		size_t m_Limit = 3;
		std::vector<std::shared_ptr<IJob>> m_vJobs;
		void Init() override {}
		void AddJob(std::shared_ptr<IJob> pJob) override { (void)TryAddJob(std::move(pJob)); }
		bool TryAddJob(std::shared_ptr<IJob> pJob) override
		{
			if(m_vJobs.size() >= m_Limit)
				return false;
			m_vJobs.push_back(std::move(pJob));
			return true;
		}
		void ShutdownJobs() override {}
		void SetAdditionalLogger(std::shared_ptr<ILogger> &&) override {}
	};

	struct CAtlasImage : public CImageInfo
	{
		~CAtlasImage() { Free(); }
	};

	std::shared_ptr<CImageInfo> AtlasSource(size_t Width = 32, size_t Height = 48, bool Prepare = true)
	{
		auto pImage = std::make_shared<CAtlasImage>();
		pImage->m_Width = Width;
		pImage->m_Height = Height;
		pImage->m_Format = CImageInfo::FORMAT_RGBA;
		const size_t Size = Width * Height * 4;
		pImage->m_pData = static_cast<uint8_t *>(std::calloc(1, Size));
		if(pImage->m_pData && Size <= 32 * 48 * 4)
			for(size_t Index = 0; Index < Size; ++Index)
				pImage->m_pData[Index] = static_cast<uint8_t>(Index * 13 + 7);
		if(pImage->m_pData && Prepare)
			CEntityAtlasQueue::PrepareSource(*pImage);
		return pImage;
	}

	void ExpectSameAtlas(const CImageInfo &Source, const CImageInfo &Result, int Step, const CEntityAtlasQueue::SStyle &Style)
	{
		CAtlasImage Direct;
		ASSERT_TRUE(CEntityAtlasQueue::Build(Source, Direct, Step, Style));
		ASSERT_EQ(Result.m_Width, Direct.m_Width);
		ASSERT_EQ(Result.m_Height, Direct.m_Height);
		ASSERT_EQ(Result.m_Format, Direct.m_Format);
		ASSERT_NE(Result.m_pData, nullptr);
		size_t Bytes = 0;
		ASSERT_TRUE(Direct.DataSize(Bytes));
		EXPECT_EQ(mem_comp(Result.m_pData, Direct.m_pData, Bytes), 0);
	}
}

TEST(HookPreviewTiles, RejectedSecondUploadResumesWithoutReplacingTheFirstOrBorrowingAtlasPixels)
{
	COwnedImage Source;
	ASSERT_TRUE(Source.Allocate(16, 16, CImageInfo::FORMAT_RGB));
	auto &Image = Source.Image();
	mem_zero(Image.m_pData, Image.DataSize());
	Image.m_pData[TILE_NOHOOK * 3] = 61;
	Image.m_pData[TILE_SOLID * 3] = 93;
	Image.m_pData[TILE_FREEZE * 3] = 121;
	CMapImageDecodeJob Job(nullptr, "preview", false);
	CQmHookPreviewTiles Tiles;
	ASSERT_TRUE(Tiles.Extract(Image, Job));
	Image.Free();

	class CRecorder final : public CIconBenchmarkGraphics
	{
	public:
		std::vector<uint8_t> m_vPixels;
		bool m_Reject = true;
		bool TryLoadTextureRawMoveOwned(CImageInfo &Tile, int Flags, const char *pName, SGraphicsUploadRelease &Release, CTextureHandle &Texture) override
		{
			if(m_vPixels.size() == 1 && m_Reject)
				return false;
			EXPECT_EQ(Tile.m_Width, 1u);
			EXPECT_EQ(Tile.m_Height, 1u);
			EXPECT_EQ(Tile.m_Format, CImageInfo::FORMAT_RGBA);
			EXPECT_EQ(Tile.m_pData[3], 255);
			EXPECT_EQ(Flags, 0);
			m_vPixels.push_back(Tile.m_pData[0]);
			return CIconBenchmarkGraphics::TryLoadTextureRawMoveOwned(Tile, Flags, pName, Release, Texture);
		}
		CTextureHandle LoadTextureRaw(const CImageInfo &, int, const char *) override { return {}; }
	} Graphics;
	IGraphics::CTextureHandle aTextures[3];
	EXPECT_EQ(Tiles.Upload(Graphics, "preview", aTextures), EQmMapPreviewUpload::RETRY);
	const int First = aTextures[0].Id();
	EXPECT_TRUE(aTextures[0].IsValid());
	EXPECT_FALSE(aTextures[1].IsValid());
	EXPECT_FALSE(aTextures[2].IsValid());
	Graphics.m_Reject = false;
	ASSERT_EQ(Tiles.Upload(Graphics, "preview", aTextures), EQmMapPreviewUpload::COMPLETE);
	EXPECT_EQ(aTextures[0].Id(), First);
	EXPECT_EQ(Tiles.Upload(Graphics, "preview", aTextures), EQmMapPreviewUpload::COMPLETE);
	EXPECT_EQ(Graphics.m_Uploads, 3u);
	ASSERT_EQ(Graphics.m_vPixels.size(), 3u);
	EXPECT_EQ(Graphics.m_vPixels[CQmHookPreviewTiles::Slot(TILE_NOHOOK)], 61);
	EXPECT_EQ(Graphics.m_vPixels[CQmHookPreviewTiles::Slot(TILE_SOLID)], 93);
	EXPECT_EQ(Graphics.m_vPixels[CQmHookPreviewTiles::Slot(TILE_FREEZE)], 121);
	EXPECT_EQ(CQmHookPreviewTiles::Slot(TILE_AIR), -1);
}

TEST(HookPreviewTiles, CancelledExtractionDoesNotConsumeTheSource)
{
	auto pAtlas = AtlasSource();
	ASSERT_NE(pAtlas->m_pData, nullptr);
	auto *pPixels = pAtlas->m_pData;
	CMapImageDecodeJob Job(nullptr, "preview", false);
	ASSERT_TRUE(Job.Abort());
	CQmHookPreviewTiles Tiles;
	EXPECT_FALSE(Tiles.Extract(*pAtlas, Job));
	EXPECT_EQ(pAtlas->m_pData, pPixels);
	CMapImageDecodeJob Replacement(nullptr, "preview", false);
	EXPECT_TRUE(Tiles.Extract(*pAtlas, Replacement));
}

TEST(EntityAtlasQueue, DecodePreparesNativePngAndTransparentSelectionBeforePublication)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	auto pExpected = AtlasSource(32, 48, false);
	ASSERT_NE(pExpected->m_pData, nullptr);
	IOHANDLE File = pStorage->OpenFile("atlas.png", IOFLAG_WRITE, IStorage::TYPE_SAVE);
	ASSERT_NE(File, nullptr);
	ASSERT_TRUE(CImageLoader::SavePng(File, "atlas.png", *pExpected));

	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	const CEntityAtlasQueue::SStyle Style{MAP_IMAGE_MOD_TYPE_DDNET, true, ColorRGBA(1.f, 0.f, 0.f, 0.5f)};
	auto pMoving = std::make_shared<CEntityAtlasQueue::SMovingTiles>(Style);
	auto pEmpty = std::make_shared<CEntityAtlasQueue::SMovingTiles>(Style);
	auto pRegular = CEntityAtlasQueue::CreateDecodeJob(pStorage.get(), "atlas.png", false, pMoving);
	auto pBlank = CEntityAtlasQueue::CreateDecodeJob(pStorage.get(), "atlas.png", true, pEmpty);
	ASSERT_TRUE(Pool.TryAdd(pRegular));
	ASSERT_TRUE(Pool.TryAdd(pBlank));
	ASSERT_TRUE(WaitForJobFinished(*pRegular));
	ASSERT_TRUE(WaitForJobFinished(*pBlank));
	ASSERT_TRUE(pRegular->m_NativeRgbaPng);
	ASSERT_NE(pRegular->m_Image.m_pData, nullptr);
	ASSERT_NE(pBlank->m_Image.m_pData, nullptr);
	size_t Size = 0;
	ASSERT_TRUE(pExpected->DataSize(Size));
	size_t RegularSize = 0;
	size_t BlankSize = 0;
	ASSERT_TRUE(pRegular->m_Image.DataSize(RegularSize));
	ASSERT_TRUE(pBlank->m_Image.DataSize(BlankSize));
	ASSERT_EQ(Size, RegularSize);
	ASSERT_EQ(Size, BlankSize);

	// 移动调校砖保留原始颜色，独立于静态调色图集。透明皮肤不能带出原图。
	const auto &Tune = pMoving->m_aTiles[TILE_TUNE].Image();
	const auto &BlankTune = pEmpty->m_aTiles[TILE_TUNE].Image();
	ASSERT_NE(Tune.m_pData, nullptr);
	ASSERT_NE(BlankTune.m_pData, nullptr);
	ASSERT_EQ(Tune.m_Width, 2u);
	ASSERT_EQ(Tune.m_Height, 3u);
	const size_t TuneX = (TILE_TUNE % 16) * Tune.m_Width;
	const size_t TuneY = (TILE_TUNE / 16) * Tune.m_Height;
	for(size_t Y = 0; Y < Tune.m_Height; ++Y)
	{
		const auto *pRow = pExpected->m_pData + ((TuneY + Y) * pExpected->m_Width + TuneX) * 4;
		EXPECT_EQ(mem_comp(Tune.m_pData + Y * Tune.m_Width * 4, pRow, Tune.m_Width * 4), 0);
		for(size_t X = 0; X < Tune.m_Width; ++X)
			EXPECT_EQ(BlankTune.PixelColor(X, Y).a, 0.f);
	}
	const auto &Freeze = pMoving->m_aTiles[TILE_FREEZE].Image();
	ASSERT_NE(Freeze.m_pData, nullptr);
	const auto Tinted = Freeze.PixelColor(0, 0);
	EXPECT_GT(Tinted.r, 0.f);
	EXPECT_EQ(Tinted.g, 0.f);
	EXPECT_EQ(Tinted.b, 0.f);
	EXPECT_GT(Tinted.a, 0.f);
	EXPECT_LE(Tinted.a, 0.5f);
	CEntityAtlasQueue::PrepareSource(*pExpected);
	EXPECT_EQ(mem_comp(pRegular->m_Image.m_pData, pExpected->m_pData, Size), 0);
	ClearImageToTransparent(*pExpected);
	EXPECT_EQ(mem_comp(pBlank->m_Image.m_pData, pExpected->m_pData, Size), 0);
}

TEST(EntityAtlasQueue, TuneColorsUseOriginalPerPixelHueAndKeepTransparentEdges)
{
	// 对照整格逐像素着色，检查非方形格、重复灰阶以及不同透明度。
	auto pSource = AtlasSource();
	ASSERT_NE(pSource->m_pData, nullptr);
	CAtlasImage Tune;
	ASSERT_TRUE(CEntityAtlasQueue::Build(*pSource, Tune, CEntityAtlasQueue::TUNE_COLORS, {}));
	ASSERT_EQ(Tune.m_Width, pSource->m_Width);
	ASSERT_EQ(Tune.m_Height, pSource->m_Height);
	const size_t W = pSource->m_Width / 16;
	const size_t H = pSource->m_Height / 16;
	auto pReference = AtlasSource();
	for(int Tile : {1, 2, 16, 101, 255})
	{
		SCOPED_TRACE(Tile);
		const size_t X = (Tile % 16) * W;
		const size_t Y = (Tile / 16) * H;
		pReference->CopyRectFrom(*pSource, TILE_TUNE % 16 * W, TILE_TUNE / 16 * H, W, H, X, Y);
		ColorizeWithHueRect(*pReference, std::fmod((Tile - 1) * normalized_golden_angle, 1.f), 0.75f, X, Y, W, H);
		for(size_t Row = 0; Row < H; ++Row)
		{
			const size_t Start = ((Y + Row) * Tune.m_Width + X) * 4;
			EXPECT_EQ(mem_comp(Tune.m_pData + Start, pReference->m_pData + Start, W * 4), 0);
		}
	}
}

TEST(EntityAtlasQueue, ImmediateRequestKeepsLaterCompletedLayerAndUsesPreparedPixelsInOrder)
{
	using EResult = CEntityAtlasQueue::EResult;
	CAtlasEngine Engine;
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	CEntityAtlasQueue Queue;
	const CEntityAtlasQueue::SStyle Style{MAP_IMAGE_MOD_TYPE_DDNET, true, ColorRGBA(0.5f, 0.6f, 0.9f, 0.75f)};
	ASSERT_TRUE(Queue.Begin(AtlasSource(), Style));
	ASSERT_TRUE(Queue.Prefetch(Engine, true));
	ASSERT_EQ(Engine.m_vJobs.size(), 2u);
	ASSERT_TRUE(Pool.TryAdd(Engine.m_vJobs[1]));
	ASSERT_TRUE(WaitForJobFinished(*Engine.m_vJobs[1]));

	CAtlasImage First;
	EXPECT_EQ(Queue.Take(First, false), EResult::PENDING);
	EXPECT_EQ(Queue.Next(), 0);
	ASSERT_EQ(Queue.Take(First, true), EResult::READY);
	EXPECT_EQ(Engine.m_vJobs[0]->State(), IJob::STATE_ABORTED);
	EXPECT_EQ(Engine.m_vJobs[1]->State(), IJob::STATE_DONE);
	ASSERT_NO_FATAL_FAILURE(ExpectSameAtlas(*Queue.Source(), First, 0, Style));

	ASSERT_TRUE(Queue.Prefetch(Engine, true));
	ASSERT_EQ(Engine.m_vJobs.size(), 3u);
	CAtlasImage Second;
	ASSERT_EQ(Queue.Take(Second, false), EResult::READY);
	ASSERT_NO_FATAL_FAILURE(ExpectSameAtlas(*Queue.Source(), Second, 1, Style));
	ASSERT_TRUE(Pool.TryAdd(Engine.m_vJobs[2]));
	ASSERT_TRUE(WaitForJobFinished(*Engine.m_vJobs[2]));
	CAtlasImage Tune;
	ASSERT_EQ(Queue.Take(Tune, false), EResult::READY);
	ASSERT_NO_FATAL_FAILURE(ExpectSameAtlas(*Queue.Source(), Tune, CEntityAtlasQueue::TUNE_COLORS, Style));
	EXPECT_EQ(Queue.Next(), CEntityAtlasQueue::TUNE_COLORS + 1);
}

TEST(EntityAtlasQueue, PartialAdmissionRefillsMissingLayerAndReplacementCancelsOnlyOutstandingWork)
{
	const CEntityAtlasQueue::SStyle Style{MAP_IMAGE_MOD_TYPE_VANILLA, false, ColorRGBA(1, 1, 1, 1)};
	CAtlasEngine Engine;
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	Engine.m_Limit = 1;
	CEntityAtlasQueue Queue;
	auto pSource = AtlasSource();
	const std::weak_ptr<CImageInfo> Weak = pSource;
	ASSERT_TRUE(Queue.Begin(std::move(pSource), Style));
	ASSERT_TRUE(Queue.Prefetch(Engine, true));
	ASSERT_EQ(Engine.m_vJobs.size(), 1u);
	ASSERT_TRUE(Pool.TryAdd(Engine.m_vJobs[0]));
	ASSERT_TRUE(WaitForJobFinished(*Engine.m_vJobs[0]));
	CAtlasImage Output;
	ASSERT_EQ(Queue.Take(Output, false), CEntityAtlasQueue::EResult::READY);

	Engine.m_Limit = 3;
	ASSERT_TRUE(Queue.Prefetch(Engine, true));
	ASSERT_EQ(Engine.m_vJobs.size(), 3u);
	ASSERT_TRUE(Queue.Begin(AtlasSource(16, 16), Style));
	EXPECT_EQ(Queue.Next(), 0);
	EXPECT_EQ(Engine.m_vJobs[0]->State(), IJob::STATE_DONE);
	EXPECT_EQ(Engine.m_vJobs[1]->State(), IJob::STATE_ABORTED);
	EXPECT_EQ(Engine.m_vJobs[2]->State(), IJob::STATE_ABORTED);
	EXPECT_FALSE(Weak.expired());
	Pool.Shutdown();
	Engine.m_vJobs.clear();
	EXPECT_TRUE(Weak.expired());
	CAtlasImage Replacement;
	ASSERT_EQ(Queue.Take(Replacement, true), CEntityAtlasQueue::EResult::READY);
	EXPECT_EQ(Replacement.m_Width, 16u);
}

TEST(EntityAtlasQueue, LargeSourceKeepsOnlyOneBuildInFlightAndSkipsUnneededTuneMap)
{
	CAtlasEngine Engine;
	CEntityAtlasQueue Queue;
	const CEntityAtlasQueue::SStyle Style{MAP_IMAGE_MOD_TYPE_DDRACE, true, ColorRGBA(1, 1, 1, 1)};
	ASSERT_TRUE(Queue.Begin(AtlasSource(2048, 1040), Style));
	ASSERT_TRUE(Queue.Prefetch(Engine, true));
	ASSERT_TRUE(Queue.Prefetch(Engine, true));
	ASSERT_EQ(Engine.m_vJobs.size(), 1u);
	Queue.Reset();
	EXPECT_EQ(Engine.m_vJobs[0]->State(), IJob::STATE_ABORTED);

	ASSERT_TRUE(Queue.Begin(AtlasSource(), Style));
	ASSERT_TRUE(Queue.Prefetch(Engine, false));
	ASSERT_EQ(Engine.m_vJobs.size(), 3u);
	Engine.m_Limit = 4;
	CAtlasImage Layer;
	ASSERT_EQ(Queue.Take(Layer, true), CEntityAtlasQueue::EResult::READY);
	ASSERT_TRUE(Queue.Prefetch(Engine, false));
	EXPECT_EQ(Engine.m_vJobs.size(), 3u);
}

TEST(EntityAtlasQueue, InvalidSourceAndRejectedBatchDoNotLeaveAJobToWaitFor)
{
	CAtlasEngine Engine;
	Engine.m_Limit = 0;
	CEntityAtlasQueue Queue;
	const CEntityAtlasQueue::SStyle Style{MAP_IMAGE_MOD_TYPE_RACE, true, ColorRGBA(1, 1, 1, 1)};
	EXPECT_FALSE(Queue.Begin(AtlasSource(15, 16), Style));
	EXPECT_FALSE(Queue.Source());
	ASSERT_TRUE(Queue.Begin(AtlasSource(), Style));
	EXPECT_FALSE(Queue.Prefetch(Engine, true));
	CAtlasImage First;
	EXPECT_EQ(Queue.Take(First, false), CEntityAtlasQueue::EResult::FAILED);
	EXPECT_EQ(Queue.Take(First, true), CEntityAtlasQueue::EResult::READY);
	EXPECT_TRUE(Engine.m_vJobs.empty());
}

TEST(MapImageRequests, EntityBackgroundSkipsOnlyForegroundResourcesAndMenuKeepsFullDesign)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(pStorage.get(), "usage.map"));
	CMapItemVersion Version{};
	Version.m_Version = 1;
	Writer.AddItem(MAPITEMTYPE_VERSION, 0, sizeof(Version), &Version);
	int ForegroundName = -1;
	for(int i = 0; i < 2; ++i)
	{
		CMapItemImage Image{};
		Image.m_Version = 1;
		Image.m_External = 1;
		Image.m_ImageName = Writer.AddDataString(i ? "foreground" : "shared");
		if(i == 1)
			ForegroundName = Image.m_ImageName;
		Writer.AddItem(MAPITEMTYPE_IMAGE, i, sizeof(Image), &Image);
	}
	CMapItemLayerQuads Quads{};
	Quads.m_Layer.m_Type = LAYERTYPE_QUADS;
	Quads.m_Version = 2;
	Quads.m_NumQuads = 1;
	CQuad Quad{};
	Quads.m_Data = Writer.AddDataSwapped(sizeof(Quad), &Quad);
	const int BackgroundData = Quads.m_Data;
	Writer.AddItem(MAPITEMTYPE_LAYER, 0, sizeof(Quads), &Quads);
	const std::array<CTile, 4> aTiles{};
	CMapItemLayerTilemap Tiles{};
	Tiles.m_Layer.m_Type = LAYERTYPE_TILES;
	Tiles.m_Version = 4;
	Tiles.m_Width = Tiles.m_Height = 2;
	Tiles.m_Image = Tiles.m_ColorEnv = -1;
	Tiles.m_Color = CColor(255, 255, 255, 255);
	Tiles.m_Flags = TILESLAYERFLAG_GAME;
	StrToInts(Tiles.m_aName, std::size(Tiles.m_aName), "Game");
	Tiles.m_Data = Writer.AddData(sizeof(aTiles), aTiles.data());
	Tiles.m_Tele = Tiles.m_Speedup = Tiles.m_Front = Tiles.m_Switch = Tiles.m_Tune = -1;
	Writer.AddItem(MAPITEMTYPE_LAYER, 1, sizeof(Tiles), &Tiles);
	Tiles.m_Flags = 0;
	StrToInts(Tiles.m_aName, std::size(Tiles.m_aName), "Foreground");
	Tiles.m_Image = 0;
	Tiles.m_Data = Writer.AddData(sizeof(aTiles), aTiles.data());
	Writer.AddItem(MAPITEMTYPE_LAYER, 2, sizeof(Tiles), &Tiles);
	Quads.m_Image = 1;
	Quads.m_Data = Writer.AddDataSwapped(sizeof(Quad), &Quad);
	Writer.AddItem(MAPITEMTYPE_LAYER, 3, sizeof(Quads), &Quads);
	CMapItemGroup Group{};
	Group.m_Version = 3;
	Group.m_NumLayers = 4;
	Group.m_ParallaxX = Group.m_ParallaxY = 100;
	Writer.AddItem(MAPITEMTYPE_GROUP, 0, sizeof(Group), &Group);
	ASSERT_TRUE(Writer.Finish());

	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	for(const bool BackgroundOnly : {true, false})
	{
		auto pJob = std::make_shared<CBackgroundMapLoadJob>(pStorage.get(), "usage.map", BackgroundOnly);
		ASSERT_TRUE(Pool.TryAdd(pJob));
		ASSERT_TRUE(WaitForJobFinished(*pJob));
		ASSERT_EQ(pJob->State(), IJob::STATE_DONE);
		ASSERT_TRUE(pJob->Succeeded());
		const auto Usage = pJob->ImageUsage();
		CMap Adopted(pStorage.get());
		CLayers Layers;
		pJob->AdoptInto(Adopted, Layers);
		pJob.reset();
		ASSERT_EQ(Layers.Map(), &Adopted);
		ASSERT_EQ(Layers.NumGroups(), 1);
		ASSERT_EQ(Layers.NumLayers(), 4);
		EXPECT_EQ(Layers.GameGroup(), Layers.GetGroup(0));
		EXPECT_EQ(static_cast<void *>(Layers.GameLayer()), static_cast<void *>(Layers.GetLayer(1)));
		ASSERT_EQ(Usage.m_Count, 2);
		EXPECT_EQ(Usage.m_aFlags[0], SMapImageUsage::TILE | SMapImageUsage::QUAD);
		EXPECT_EQ(Usage.m_aFlags[1], BackgroundOnly ? 0 : SMapImageUsage::QUAD);
		std::vector<unsigned char> vCompressed;
		EXPECT_FALSE(Adopted.ReadCompressedData(BackgroundData, vCompressed));
		EXPECT_EQ(Adopted.ReadCompressedData(Quads.m_Data, vCompressed), BackgroundOnly);
		EXPECT_EQ(Adopted.ReadCompressedData(ForegroundName, vCompressed), BackgroundOnly);
		EXPECT_FALSE(Adopted.CanReadCompressedData(Quads.m_Data));
		ASSERT_NE(Adopted.GetDataSwapped(BackgroundData), nullptr);
		EXPECT_EQ(Adopted.TakeData(BackgroundData), nullptr);
	}
}

TEST(MapImageRequests, ExactExternalPathRespectsProtocolSuffixCaseAndTextureFlags)
{
	CMapImageRequests Requests;
	CMapItemImage_v2 Item{};
	Item.m_External = 1;
	EXPECT_EQ(Requests.Previous(0, Item, "mapres/grass_main.png", 1, 0), -1);
	EXPECT_EQ(Requests.Previous(1, Item, "mapres/Grass_main.png", 1, 0), -1);
	EXPECT_EQ(Requests.Previous(2, Item, "mapres/grass_main_0.7.png", 1, 0), -1);
	EXPECT_EQ(Requests.Previous(3, Item, "mapres/grass_main.png", 0, 0), -1);
	EXPECT_EQ(Requests.Previous(4, Item, "mapres/grass_main.png", 1, 2048), -1);
	Item.m_ImageName = 23;
	EXPECT_EQ(Requests.Previous(5, Item, "mapres/grass_main.png", 1, 0), 0);
	EXPECT_EQ(Requests.Previous(6, Item, "mapres/grass_main.png", 1, 0), 5);
}

TEST(MapImageRequests, EmbeddedBlocksOnlyShareAnIdenticalPixelLayoutWithinOneMap)
{
	CMapImageRequests Requests;
	CMapItemImage_v2 Item{};
	Item.m_Width = 64;
	Item.m_Height = 32;
	Item.m_ImageData = 12;
	EXPECT_EQ(Requests.Previous(0, Item, "first", 0, 4096), -1);
	EXPECT_EQ(Requests.Previous(1, Item, "renamed", 0, 4096), 0);
	std::swap(Item.m_Width, Item.m_Height);
	EXPECT_EQ(Requests.Previous(2, Item, "first", 0, 4096), -1);
	Item.m_ImageData = 13;
	EXPECT_EQ(Requests.Previous(3, Item, "first", 0, 4096), -1);
	EXPECT_EQ(Requests.Previous(4, Item, "first", 0, 2048), -1);
	CMapImageRequests NewMap;
	EXPECT_EQ(NewMap.Previous(0, Item, "first", 0, 4096), -1);
}

TEST(MapImageRequests, FailedOwnerCanRetryAndAliasesReleaseEachTextureOnlyOnce)
{
	class CTextureGraphics final : public CIconBenchmarkGraphics
	{
	public:
		std::vector<uint32_t> m_vReleases;
		CTextureHandle Texture(int Id, uint32_t Generation) { return CreateTextureHandle(Id, Generation); }
		void UnloadTexture(CTextureHandle *pTexture) override
		{
			m_vReleases.push_back(pTexture->Generation());
			pTexture->Invalidate();
		}
	} Graphics;
	CMapImageTextures Textures;
	EXPECT_FALSE(Textures.Reuse(1, 0));
	Textures[0] = Graphics.Texture(0, 1);
	EXPECT_FALSE(Textures.Reuse(1, 0));
	Textures[1] = Graphics.Texture(12, 2);
	ASSERT_TRUE(Textures.Reuse(2, 1));
	ASSERT_TRUE(Textures.Reuse(3, 2));
	EXPECT_EQ(Textures[3].Id(), 12);
	EXPECT_EQ(Textures[3].Generation(), 2u);
	Textures.Unload(Graphics, 4);
	Textures.Unload(Graphics, 4);
	EXPECT_EQ(Graphics.m_vReleases, std::vector<uint32_t>{2});
	for(int i = 0; i < 4; ++i)
		EXPECT_FALSE(Textures[i].IsValid());
	Textures[2] = Graphics.Texture(12, 3);
	Textures.Unload(Graphics, 3);
	EXPECT_EQ(Graphics.m_vReleases, (std::vector<uint32_t>{2, 3}));
}

TEST_F(MapImageStream, RejectedDispatchStartsFreshInlineAndPreservesReaderState)
{
	ASSERT_NO_FATAL_FAILURE(Prepare(32, 8));
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	Pool.Shutdown();
	std::shared_ptr<CMapImageDecodeJob> pRejected;
	CMapImagePrefetch Queue;
	auto Result = StartMapImageDecodeOrInline(
		[&] {
			auto pJob = std::make_shared<CMapImageDecodeJob>(m_pStorage.get(), "retry", false);
			Configure(*pJob, 32, 8, 0);
			return pJob;
		},
		[&](const auto &pJob) {
			pRejected = pJob;
			return Pool.TryAdd(pJob);
		});
	ASSERT_NE(pRejected, nullptr);
	ASSERT_TRUE(pRejected->Finished());
	EXPECT_EQ(pRejected->State(), IJob::STATE_ABORTED);
	ASSERT_NE(Result.m_pJob, nullptr);
	ASSERT_NE(Result.m_pJob, pRejected);
	EXPECT_TRUE(Result.m_pJob->CanPublish());
	ASSERT_NE(Result.m_pJob->m_Image.m_pData, nullptr);
	EXPECT_EQ(mem_comp(Result.m_pJob->m_Image.m_pData, m_vPixels.data(), m_vPixels.size()), 0);
	Queue.Push({Result.m_pJob, 7, 0, static_cast<int>(m_vPixels.size()), false});
	EXPECT_TRUE(Queue.Pending(7));
	EXPECT_FALSE(Queue.PopReady(true).m_pJob);
	EXPECT_TRUE(Queue.Pending(7));
	EXPECT_EQ(Queue.PopReady().m_pJob, Result.m_pJob);
	EXPECT_FALSE(Queue.Pending(7));
}

TEST_F(MapImageStream, DemoDeadlineLeavesQueueIntactUntilPublicationAndCancellationDropsPixels)
{
	ASSERT_NO_FATAL_FAILURE(Prepare(32, 8));
	auto pFirst = std::make_shared<CMapImageDecodeJob>(m_pStorage.get(), "demo", false, IJob::EPriority::INTERACTIVE, true);
	Configure(*pFirst, 32, 8, 0);
	CMapImagePrefetch Queue;
	Queue.Push({pFirst, 1});
	Queue.WaitForDemoSlice(std::chrono::steady_clock::time_point::min());
	EXPECT_TRUE(Queue.Pending(1));
	EXPECT_FALSE(Queue.PopReady().m_pJob);
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	ASSERT_TRUE(Pool.TryAdd(pFirst));
	Queue.WaitForDemoSlice(std::chrono::steady_clock::now() + std::chrono::milliseconds(2));
	ASSERT_TRUE(WaitForJobFinished(*pFirst));
	ASSERT_TRUE(pFirst->CanPublish());
	EXPECT_FALSE(Queue.PopReady(true).m_pJob);
	ASSERT_EQ(Queue.PopReady().m_pJob, pFirst);
	ASSERT_NE(pFirst->m_Image.m_pData, nullptr);
	EXPECT_EQ(mem_comp(pFirst->m_Image.m_pData, m_vPixels.data(), m_vPixels.size()), 0);

	auto pCancelled = std::make_shared<CMapImageDecodeJob>(m_pStorage.get(), "cancel", false, IJob::EPriority::INTERACTIVE, true);
	Configure(*pCancelled, 32, 8, 0);
	m_Operations.m_pAbort = pCancelled.get();
	ASSERT_TRUE(Pool.TryAdd(pCancelled));
	Queue.Push({pCancelled, 2});
	Queue.WaitForDemoSlice(std::chrono::steady_clock::now() + std::chrono::milliseconds(2));
	ASSERT_TRUE(WaitForJobFinished(*pCancelled));
	m_Operations.m_pAbort = nullptr;
	EXPECT_EQ(pCancelled->State(), IJob::STATE_ABORTED);
	EXPECT_FALSE(pCancelled->CanPublish());
	EXPECT_EQ(pCancelled->m_Image.m_pData, nullptr);
	EXPECT_EQ(Queue.PopReady().m_pJob, pCancelled);
	EXPECT_TRUE(Queue.Empty());
}

TEST_F(MapImageStream, DemoImageThatFailsAfterDecodingNeverPublishesItsPixels)
{
	class CFailAfterDecode final : public CMapImageDecodeJob
	{
	public:
		using CMapImageDecodeJob::CMapImageDecodeJob;
		void Run() override
		{
			CMapImageDecodeJob::Run();
			throw std::runtime_error("post-decode preparation failed");
		}
	};
	ASSERT_NO_FATAL_FAILURE(Prepare(32, 8));
	auto pJob = std::make_shared<CFailAfterDecode>(m_pStorage.get(), "demo", false, IJob::EPriority::INTERACTIVE, true);
	Configure(*pJob, 32, 8, 0);
	CMapImagePrefetch Queue;
	Queue.Push({pJob, 2});
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	ASSERT_TRUE(Pool.TryAdd(pJob));
	const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
	while(!pJob->Ready() && std::chrono::steady_clock::now() < Deadline)
		Queue.WaitForDemoSlice(Deadline);
	ASSERT_TRUE(pJob->Finished());
	EXPECT_EQ(pJob->State(), IJob::STATE_FAILED);
	EXPECT_FALSE(pJob->CanPublish());
	EXPECT_NE(pJob->m_Image.m_pData, nullptr);
	EXPECT_EQ(Queue.PopReady().m_pJob, pJob);
	EXPECT_TRUE(Queue.Empty());
}

TEST(MapImageDecode, UploadSliceAcceptsMultipleSmallImagesAndNeverStarvesOversizedImages)
{
	CMapImagePrefetch Queue;
	const auto Add = [&](int Index, size_t Width, size_t Height) {
		auto pJob = std::make_shared<CMapImageDecodeJob>(nullptr, "ready", false);
		COwnedImage Image;
		ASSERT_TRUE(Image.AllocateRgba(Width, Height));
		pJob->m_Image = std::move(Image.Image());
		pJob->DecodeInline();
		Queue.Push({std::move(pJob), Index});
	};
	ASSERT_NO_FATAL_FAILURE(Add(1, 2, 2));
	ASSERT_NO_FATAL_FAILURE(Add(2, 2, 2));
	EXPECT_EQ(Queue.PopReady().m_Index, 1);
	EXPECT_EQ(Queue.PopReady().m_Index, 2);
	ASSERT_NO_FATAL_FAILURE(Add(3, 2048, 1025));
	EXPECT_FALSE(Queue.PopReady().m_pJob);
	EXPECT_TRUE(Queue.Pending(3));
	Queue.BeginSlice();
	EXPECT_EQ(Queue.PopReady().m_Index, 3);
	ASSERT_NO_FATAL_FAILURE(Add(4, 2, 2));
	EXPECT_FALSE(Queue.PopReady().m_pJob);
	Queue.BeginSlice();
	EXPECT_EQ(Queue.PopReady().m_Index, 4);
	EXPECT_TRUE(Queue.Empty());
}

TEST_F(MapImageStream, PrefetchKeepsUploadOrderAndReusesOnlyFinishedReaders)
{
	ASSERT_NO_FATAL_FAILURE(Prepare(64, 32));
	CMapImagePrefetch Queue;
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	const auto PrepareJob = [&](int Index, int Limit) {
		auto pJob = std::make_shared<CMapImageDecodeJob>(m_pStorage.get(), "embedded", false);
		Configure(*pJob, 64, 32, Limit);
		pJob->m_MapPath = "stream.map";
		pJob->m_pEmbeddedMap = Queue.NextReader();
		Queue.Push({pJob, Index, Index * 7, static_cast<int>(m_vPixels.size()), true});
		return pJob;
	};
	ASSERT_TRUE(Queue.Prepare(static_cast<int>(m_vPixels.size())));
	const auto pFirst = PrepareJob(3, 0);
	ASSERT_TRUE(Queue.Prepare(static_cast<int>(m_vPixels.size())));
	const auto pSecond = PrepareJob(5, 16);
	ASSERT_NE(pFirst->m_pEmbeddedMap, pSecond->m_pEmbeddedMap);
	ASSERT_TRUE(Queue.Full());
	EXPECT_FALSE(Queue.Prepare(4));

	// 后一张先完成，不能抢走前一张的纹理槽，也不能复用仍在等待的读取器。
	ASSERT_TRUE(Pool.TryAdd(pSecond));
	ASSERT_TRUE(WaitForJobFinished(*pSecond));
	EXPECT_FALSE(Queue.PopReady().m_pJob);
	ASSERT_TRUE(Pool.TryAdd(pFirst));
	ASSERT_TRUE(WaitForJobFinished(*pFirst));
	const auto First = Queue.PopReady();
	ASSERT_EQ(First.m_pJob, pFirst);
	EXPECT_EQ(First.m_Index, 3);
	EXPECT_EQ(First.m_LoadFlags, 21);
	EXPECT_TRUE(First.m_Trace);
	ASSERT_NE(pFirst->m_Image.m_pData, nullptr);
	EXPECT_EQ(mem_comp(pFirst->m_Image.m_pData, m_vPixels.data(), m_vPixels.size()), 0);
	ASSERT_TRUE(Queue.Prepare(32));
	const auto pThird = PrepareJob(7, 4);
	EXPECT_EQ(pThird->m_pEmbeddedMap, pFirst->m_pEmbeddedMap);
	ASSERT_TRUE(Pool.TryAdd(pThird));
	ASSERT_TRUE(WaitForJobFinished(*pThird));
	ASSERT_EQ(Queue.PopReady().m_pJob, pSecond);
	EXPECT_EQ(pSecond->m_Image.m_Width, 16u);
	ASSERT_EQ(Queue.PopReady().m_pJob, pThird);
	EXPECT_EQ(pThird->m_Image.m_Width, 4u);
	EXPECT_TRUE(Queue.Empty());
	EXPECT_FALSE(Queue.PopReady().m_pJob);
	EXPECT_EQ(mem_comp(pFirst->m_Image.m_pData, m_vPixels.data(), m_vPixels.size()), 0);
	Pool.Shutdown();
}

TEST(MapImageDecode, PrefetchSerializesUnknownAndLargeImagesAndCancelsEverySlot)
{
	auto pFirst = std::make_shared<CMapImageDecodeJob>(nullptr, "first", false);
	auto pSecond = std::make_shared<CMapImageDecodeJob>(nullptr, "second", false);
	constexpr int Limit = 8 * 1024 * 1024;
	{
		CMapImagePrefetch Queue;
		ASSERT_TRUE(Queue.Prepare(Limit));
		pFirst->m_pEmbeddedMap = Queue.NextReader();
		Queue.Push({pFirst, 1, 0, Limit, false});
		EXPECT_FALSE(Queue.Prepare(0));
		EXPECT_FALSE(Queue.Prepare(Limit + 1));
		ASSERT_TRUE(Queue.Prepare(Limit));
		pSecond->m_pEmbeddedMap = Queue.NextReader();
		Queue.Push({pSecond, 2, 0, Limit, false});
	}
	EXPECT_EQ(pFirst->State(), IJob::STATE_ABORTED);
	EXPECT_EQ(pSecond->State(), IJob::STATE_ABORTED);
	for(int Size : {0, Limit + 1})
	{
		CMapImagePrefetch Queue;
		ASSERT_TRUE(Queue.Prepare(Size));
		auto pJob = std::make_shared<CMapImageDecodeJob>(nullptr, "large", false);
		Queue.Push({pJob, 0, 0, Size, false});
		EXPECT_FALSE(Queue.Prepare(16));
	}
}

TEST_F(MapImageStream, MultiChunkInputScalesExactlyWithoutWholeBlockReads)
{
	constexpr int Width = 1030;
	constexpr int Height = 515;
	ASSERT_NO_FATAL_FAILURE(Prepare(Width, Height, 9));
	ASSERT_GT(m_pReader->GetStoredDataSize(0), 256 * 1024);
	m_Operations.m_MaxRead = 256 * 1024;
	m_Operations.m_MaxAllocation = 256 * 1024;
	CMapImageDecodeJob Job(m_pStorage.get(), "stream", false);
	Configure(Job, Width, Height, 512);
	Job.Run();
	ASSERT_NE(Job.m_Image.m_pData, nullptr);
	ASSERT_EQ(Job.m_Image.m_Width, 512u);
	ASSERT_EQ(Job.m_Image.m_Height, 256u);
	std::unique_ptr<uint8_t, decltype(&std::free)> pExpected(ResizeImage(m_vPixels.data(), Width, Height, 512, 256, 4), &std::free);
	ASSERT_NE(pExpected, nullptr);
	EXPECT_EQ(mem_comp(Job.m_Image.m_pData, pExpected.get(), Job.m_Image.DataSize()), 0);
	EXPECT_EQ(m_Operations.m_RejectedAllocations, 0);
}

TEST_F(MapImageStream, OversizedSourceRowRetainsTheSingleOutputRow)
{
	constexpr int Width = 131072;
	ASSERT_NO_FATAL_FAILURE(Prepare(Width, 1));
	CMapImageDecodeJob Job(m_pStorage.get(), "wide", false);
	Configure(Job, Width, 1, 513);
	Job.Run();
	ASSERT_NE(Job.m_Image.m_pData, nullptr);
	ASSERT_EQ(Job.m_Image.DataSize(), 513u * 4);
	std::unique_ptr<uint8_t, decltype(&std::free)> pExpected(ResizeImage(m_vPixels.data(), Width, 1, 513, 1, 4), &std::free);
	ASSERT_NE(pExpected, nullptr);
	EXPECT_EQ(mem_comp(Job.m_Image.m_pData, pExpected.get(), Job.m_Image.DataSize()), 0);
}

TEST_F(MapImageStream, UnscaledMultiChunkPixelsAreReleasedToTheJobWithoutPadding)
{
	ASSERT_NO_FATAL_FAILURE(Prepare(1024, 256, 3));
	m_Operations.m_MaxRead = 256 * 1024;
	CMapImageDecodeJob Job(m_pStorage.get(), "tile", false);
	Configure(Job, 1024, 256, 0);
	Job.Run();
	ASSERT_NE(Job.m_Image.m_pData, nullptr);
	ASSERT_EQ(Job.m_Image.DataSize(), 1024u * 256 * 4);
	EXPECT_EQ(mem_comp(Job.m_Image.m_pData, m_vPixels.data(), Job.m_Image.DataSize()), 0);
}

TEST_F(MapImageStream, TransientShortReadResumesAtTheFailedChunk)
{
	ASSERT_NO_FATAL_FAILURE(Prepare(1024, 128));
	ASSERT_GT(m_pReader->GetStoredDataSize(0), 256 * 1024);
	m_Operations.m_ShortReadAt = m_Operations.m_Reads + 2;
	m_Operations.m_MaxAllocation = 256 * 1024;
	CMapImageDecodeJob Job(m_pStorage.get(), "short", false);
	Configure(Job, 1024, 128, 0);
	Job.Run();
	ASSERT_NE(Job.m_Image.m_pData, nullptr);
	EXPECT_EQ(mem_comp(Job.m_Image.m_pData, m_vPixels.data(), m_vPixels.size()), 0);
	EXPECT_EQ(m_Operations.m_RejectedAllocations, 0);
}

TEST_F(MapImageStream, PermanentShortReadStopsAfterOneRetry)
{
	ASSERT_NO_FATAL_FAILURE(Prepare(64, 32));
	m_Operations.m_MaxRead = 1;
	const int Reads = m_Operations.m_Reads;
	CMapImageDecodeJob Job(m_pStorage.get(), "short", false);
	Configure(Job, 64, 32, 16);
	Job.Run();
	EXPECT_EQ(Job.m_Image.m_pData, nullptr);
	EXPECT_EQ(m_Operations.m_Reads - Reads, 2);
}

TEST_F(MapImageStream, CancellingShortReadSkipsRetry)
{
	ASSERT_NO_FATAL_FAILURE(Prepare(64, 32));
	m_Operations.m_MaxRead = 1;
	const int Reads = m_Operations.m_Reads;
	CMapImageDecodeJob Job(m_pStorage.get(), "abort", false);
	Configure(Job, 64, 32, 16);
	m_Operations.m_pAbort = &Job;
	Job.Run();
	EXPECT_EQ(Job.State(), IJob::STATE_ABORTED);
	EXPECT_EQ(Job.m_Image.m_pData, nullptr);
	EXPECT_EQ(m_Operations.m_Reads - Reads, 1);
}

TEST_F(MapImageStream, ShortenedProcessorOutputCannotPublishOriginalDimensions)
{
	ASSERT_NO_FATAL_FAILURE(Prepare(2, 1));
	m_pReader->AddDataProcessor(0, [](void *pData, size_t, const std::function<bool()> &) {
		return std::make_pair(pData, size_t{4});
	});
	CMapImageDecodeJob Job(m_pStorage.get(), "processed", false);
	Configure(Job, 2, 1, 1);
	Job.Run();
	EXPECT_EQ(Job.m_Image.m_pData, nullptr);
}

TEST_F(MapImageStream, PreloadedBlockUsesTheReadersCurrentPixels)
{
	ASSERT_NO_FATAL_FAILURE(Prepare(2, 1));
	auto *pPixels = static_cast<uint8_t *>(m_pReader->GetData(0));
	ASSERT_NE(pPixels, nullptr);
	pPixels[0] ^= 1;
	const uint8_t First = pPixels[0];
	CMapImageDecodeJob Job(m_pStorage.get(), "preloaded", false);
	Configure(Job, 2, 1, 0);
	Job.Run();
	ASSERT_NE(Job.m_Image.m_pData, nullptr);
	EXPECT_EQ(Job.m_Image.m_pData, pPixels);
	EXPECT_EQ(Job.m_Image.m_pData[0], First);
	EXPECT_EQ(m_pReader->TakeData(0), nullptr);
	const auto *pReloaded = static_cast<const uint8_t *>(m_pReader->GetData(0));
	ASSERT_NE(pReloaded, nullptr);
	EXPECT_NE(pReloaded, Job.m_Image.m_pData);
	EXPECT_EQ(pReloaded[0], m_vPixels[0]);
	EXPECT_EQ(Job.m_Image.m_pData[0], First);
}

TEST_F(MapImageStream, TransferReappliesProcessorOnNextReadAndKeepsDeclaredSize)
{
	ASSERT_NO_FATAL_FAILURE(Prepare(2, 1));
	int Calls = 0;
	m_pReader->AddDataProcessor(0, [&Calls](void *pData, size_t, const std::function<bool()> &) {
		*static_cast<uint8_t *>(pData) = static_cast<uint8_t>(++Calls);
		return std::make_pair(pData, size_t{4});
	});
	auto *pFirst = static_cast<uint8_t *>(m_pReader->GetData(0));
	ASSERT_NE(pFirst, nullptr);
	EXPECT_EQ(m_pReader->GetDataSize(0), 4);
	CMapImageDecodeJob Job(m_pStorage.get(), "processed", false);
	Configure(Job, 1, 1, 0);
	Job.Run();
	ASSERT_EQ(Job.m_Image.m_pData, pFirst);
	EXPECT_EQ(m_pReader->GetDataSize(0), 8);
	auto *pNext = static_cast<uint8_t *>(m_pReader->GetData(0));
	ASSERT_NE(pNext, nullptr);
	EXPECT_EQ(Calls, 2);
	EXPECT_EQ(pNext[0], 2);
	EXPECT_EQ(Job.m_Image.m_pData[0], 1);
}

TEST_F(MapImageStream, CancelDuringReadDoesNotPublishAndAllowsReuse)
{
	ASSERT_NO_FATAL_FAILURE(Prepare(64, 32));
	CMapImageDecodeJob Job(m_pStorage.get(), "cancel", false);
	Configure(Job, 64, 32, 16);
	m_Operations.m_pAbort = &Job;
	Job.Run();
	EXPECT_EQ(Job.State(), IJob::STATE_ABORTED);
	EXPECT_EQ(Job.m_Image.m_pData, nullptr);
	m_Operations.m_pAbort = nullptr;
	CMapImageDecodeJob Retry(m_pStorage.get(), "retry", false);
	Configure(Retry, 64, 32, 16);
	Retry.Run();
	EXPECT_NE(Retry.m_Image.m_pData, nullptr);
}

TEST_F(MapImageStream, ChecksumErrorRejectsPixelsWithoutWholeBlockRetry)
{
	ASSERT_NO_FATAL_FAILURE(Prepare(64, 32));
	m_Operations.m_Corrupt = true;
	const int Allocations = m_Operations.m_Allocations;
	CMapImageDecodeJob Job(m_pStorage.get(), "corrupt", false);
	Configure(Job, 64, 32, 16);
	Job.Run();
	EXPECT_EQ(Job.m_Image.m_pData, nullptr);
	EXPECT_EQ(m_Operations.m_Allocations, Allocations);
}

TEST(MapImageDecode, EmbeddedPixelsOutliveTheWorkerReader)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	const std::array<unsigned char, 8> aPixels = {10, 20, 30, 255, 1, 2, 3, 0};
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(pStorage.get(), "images.map"));
	const int Index = Writer.AddData(aPixels.size(), aPixels.data());
	Writer.Finish();

	CMapImageDecodeJob Job(pStorage.get(), "map image", false);
	Job.m_pEmbeddedMap = std::make_shared<CDataFileReader>();
	Job.m_MapPath = "images.map";
	Job.m_MapDataIndex = Index;
	Job.m_Image.m_Width = 2;
	Job.m_Image.m_Height = 1;
	Job.m_Image.m_Format = CImageInfo::FORMAT_RGBA;
	Job.Run();
	Job.m_pEmbeddedMap.reset();
	ASSERT_NE(Job.m_Image.m_pData, nullptr);
	EXPECT_EQ(mem_comp(Job.m_Image.m_pData, aPixels.data(), aPixels.size()), 0);
}

TEST(MapImageDecode, MaxDimensionScalesEmbeddedImageInWorker)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	std::array<unsigned char, 8 * 4 * 4> aPixels{};
	for(size_t i = 0; i < aPixels.size(); i += 4)
	{
		aPixels[i] = (unsigned char)i;
		aPixels[i + 3] = 255;
	}
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(pStorage.get(), "scaled.map"));
	const int Index = Writer.AddData(aPixels.size(), aPixels.data());
	Writer.Finish();

	CMapImageDecodeJob Job(pStorage.get(), "map image", false);
	Job.m_pEmbeddedMap = std::make_shared<CDataFileReader>();
	Job.m_MapPath = "scaled.map";
	Job.m_MapDataIndex = Index;
	Job.m_Image.m_Width = 8;
	Job.m_Image.m_Height = 4;
	Job.m_Image.m_Format = CImageInfo::FORMAT_RGBA;
	Job.m_MaxDimension = 4;
	Job.Run();
	ASSERT_NE(Job.m_Image.m_pData, nullptr);
	EXPECT_EQ(Job.m_Image.m_Width, 4);
	EXPECT_EQ(Job.m_Image.m_Height, 2);
	EXPECT_EQ(Job.m_Image.DataSize(), 4 * 2 * 4);
}

TEST(MapImageDecode, ProcessedMapBlocksUseTheMapReader)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(pStorage.get(), "processed.map"));
	const unsigned char Pixel = 1;
	const int Index = Writer.AddData(sizeof(Pixel), &Pixel);
	Writer.Finish();

	CDataFileReader Reader;
	ASSERT_TRUE(Reader.Open(pStorage.get(), "processed.map", IStorage::TYPE_SAVE));
	Reader.AddDataProcessor(Index, [](void *pData, size_t Size, const std::function<bool()> &) {
		*static_cast<unsigned char *>(pData) = 2;
		return std::make_pair(pData, Size);
	});
	std::vector<unsigned char> vCompressed;
	EXPECT_FALSE(Reader.ReadCompressedData(Index, vCompressed));
	const auto *pPixel = static_cast<unsigned char *>(Reader.GetData(Index));
	ASSERT_NE(pPixel, nullptr);
	EXPECT_EQ(*pPixel, 2);
}

TEST(MapImageDecode, QuadOnlyTextureDimensionIsCappedAt4096)
{
	// 未配置时巨型 quad 背景也必须有上限；调用方配置只能收紧不能放宽。
	EXPECT_EQ(MapImageQuadMaxDimension(0), 4096);
	EXPECT_EQ(MapImageQuadMaxDimension(-1), 4096);
	EXPECT_EQ(MapImageQuadMaxDimension(2048), 2048);
	EXPECT_EQ(MapImageQuadMaxDimension(8192), 4096);
}

TEST(MapImageDecode, EmbeddedBlockWithProcessorFallsBackToProcessedPixels)
{
	// 数据块存在处理器时，原始压缩字节不能直接解压（那会绕过处理器语义），
	// 解码任务必须回退到 GetData 路径并使用处理器变换后的像素。
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	const std::array<unsigned char, 4> aPixels = {10, 20, 30, 255};
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(pStorage.get(), "processed-image.map"));
	const int Index = Writer.AddData(aPixels.size(), aPixels.data());
	Writer.Finish();

	auto pReader = std::make_shared<CDataFileReader>();
	ASSERT_TRUE(pReader->Open(pStorage.get(), "processed-image.map", IStorage::TYPE_SAVE));
	pReader->AddDataProcessor(Index, [](void *pData, size_t, const std::function<bool()> &) {
		*static_cast<unsigned char *>(pData) = 2;
		return std::make_pair(pData, size_t{4});
	});
	std::vector<unsigned char> vCompressed;
	EXPECT_FALSE(pReader->ReadCompressedData(Index, vCompressed));

	CMapImageDecodeJob Job(pStorage.get(), "map image", false);
	Job.m_pEmbeddedMap = pReader;
	Job.m_MapDataIndex = Index;
	Job.m_Image.m_Width = 1;
	Job.m_Image.m_Height = 1;
	Job.m_Image.m_Format = CImageInfo::FORMAT_RGBA;
	Job.Run();
	ASSERT_NE(Job.m_Image.m_pData, nullptr);
	EXPECT_EQ(Job.m_Image.m_pData[0], 2);
}

TEST(MapImageDecode, TruncatedEmbeddedPixelsProduceNoUploadableImage)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(pStorage.get(), "short-image.map"));
	const std::array<unsigned char, 3> aPixels = {1, 2, 3};
	const int Index = Writer.AddData(aPixels.size(), aPixels.data());
	Writer.Finish();

	CMapImageDecodeJob Job(pStorage.get(), "map image", false);
	Job.m_pEmbeddedMap = std::make_shared<CDataFileReader>();
	Job.m_MapPath = "short-image.map";
	Job.m_MapDataIndex = Index;
	Job.m_Image.m_Width = 1;
	Job.m_Image.m_Height = 1;
	Job.m_Image.m_Format = CImageInfo::FORMAT_RGBA;
	Job.Run();
	EXPECT_EQ(Job.m_Image.m_pData, nullptr);
}

TEST(MapImageDecode, ExternalRgbPngIsReadyForAMoveOnlyRgbaUpload)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	std::array<uint8_t, 3> aPixel = {20, 30, 40};
	CImageInfo Image;
	Image.m_Width = Image.m_Height = 1;
	Image.m_Format = CImageInfo::FORMAT_RGB;
	Image.m_pData = aPixel.data();
	IOHANDLE File = pStorage->OpenFile("rgb.png", IOFLAG_WRITE, IStorage::TYPE_SAVE);
	ASSERT_NE(File, nullptr);
	ASSERT_TRUE(CImageLoader::SavePng(File, "rgb.png", Image));

	CMapImageDecodeJob Job(pStorage.get(), "rgb.png", false);
	Job.Run();
	EXPECT_FALSE(Job.m_NativeRgbaPng);
	ASSERT_EQ(Job.m_Image.m_Format, CImageInfo::FORMAT_RGBA);
	ASSERT_NE(Job.m_Image.m_pData, nullptr);
	EXPECT_EQ(mem_comp(Job.m_Image.m_pData, aPixel.data(), aPixel.size()), 0);
	EXPECT_EQ(Job.m_Image.m_pData[3], 255);
}

#if defined(CONF_WEBP)
TEST(MapImageDecode, ExternalWebpWithPngSuffixIsNotReusableAsNativePng)
{
	CTestInfo Info;
	auto pStorage = Info.CreateTestStorage();
	ASSERT_NE(pStorage, nullptr);
	std::array<uint8_t, 8> aPixels = {20, 30, 40, 150, 105, 20, 15, 255};
	CImageInfo Source;
	Source.m_Width = 2;
	Source.m_Height = 1;
	Source.m_Format = CImageInfo::FORMAT_RGBA;
	Source.m_pData = aPixels.data();
	ASSERT_TRUE(CImageLoader::SaveWebP(pStorage->OpenFile("alias.png", IOFLAG_WRITE, IStorage::TYPE_SAVE), "alias.png", Source));

	CMapImageDecodeJob Job(pStorage.get(), "alias.png", false);
	Job.Run();
	EXPECT_FALSE(Job.m_NativeRgbaPng);
	EXPECT_EQ(Job.m_PngliteIncompatible, 0);
	ASSERT_NE(Job.m_Image.m_pData, nullptr);
	EXPECT_TRUE(Job.m_Image.DataEquals(Source));
	COwnedImage Preview;
	int Incompatible = -1;
	EXPECT_FALSE(CImageLoader::LoadPngRaw(pStorage->OpenFile("alias.png", IOFLAG_READ, IStorage::TYPE_SAVE), "alias.png", Preview.Image(), Incompatible, {}));
	EXPECT_EQ(Preview.Image().m_pData, nullptr);
	EXPECT_TRUE(pStorage->RemoveFile("alias.png", IStorage::TYPE_SAVE));
}
#endif

TEST(MapImageDecode, EmptyPreparationDoesNotSubmitAJob)
{
	const auto Start = TryStartMapImageDecode(
		[] { return std::shared_ptr<CMapImageDecodeJob>{}; },
		[](const auto &) {
			ADD_FAILURE() << "An empty preparation should not enter the queue";
			return false;
		});
	EXPECT_EQ(Start.m_Result, SMapImageDecodeStart::EResult::NO_JOB);
	EXPECT_FALSE(Start.m_pJob);
}

TEST(MapImageDecode, AllocationFailureBeforeSubmissionLeavesNoJobToWaitFor)
{
	const auto Start = TryStartMapImageDecode(
		[]() -> std::shared_ptr<CMapImageDecodeJob> { throw std::bad_alloc(); },
		[](const auto &) {
			ADD_FAILURE() << "No job should be submitted when preparation fails";
			return false;
		});
	EXPECT_EQ(Start.m_Result, SMapImageDecodeStart::EResult::RESOURCE_FAILED);
	EXPECT_FALSE(Start.m_pJob);
}

TEST(MapImageDecode, ClosedPoolRejectsAndReleasesDecodeJob)
{
	CJobPool Pool;
	std::weak_ptr<CMapImageDecodeJob> pCandidate;
	const auto Start = TryStartMapImageDecode(
		[&] {
			auto pJob = std::make_shared<CMapImageDecodeJob>(nullptr, "map image", false);
			pCandidate = pJob;
			return pJob;
		},
		[&](const auto &pJob) { return Pool.TryAdd(pJob); });
	EXPECT_EQ(Start.m_Result, SMapImageDecodeStart::EResult::REJECTED);
	EXPECT_FALSE(Start.m_pJob);
	EXPECT_TRUE(pCandidate.expired());
}

TEST(MapImageDecode, SubmissionCapacityFailureReleasesDecodeJob)
{
	std::weak_ptr<CMapImageDecodeJob> pCandidate;
	const auto Start = TryStartMapImageDecode(
		[&] {
			auto pJob = std::make_shared<CMapImageDecodeJob>(nullptr, "map image", false);
			pCandidate = pJob;
			return pJob;
		},
		[](const auto &) -> bool { throw std::length_error("decode queue"); });
	EXPECT_EQ(Start.m_Result, SMapImageDecodeStart::EResult::RESOURCE_FAILED);
	EXPECT_FALSE(Start.m_pJob);
	EXPECT_TRUE(pCandidate.expired());
}

TEST(MapImageDecode, AcceptedJobIsReturnedToTheCaller)
{
	std::shared_ptr<CMapImageDecodeJob> pAccepted;
	const auto Start = TryStartMapImageDecode(
		[] { return std::make_shared<CMapImageDecodeJob>(nullptr, "map image", false); },
		[&](const auto &pJob) {
			pAccepted = pJob;
			return true;
		});
	EXPECT_EQ(Start.m_Result, SMapImageDecodeStart::EResult::STARTED);
	ASSERT_TRUE(Start.m_pJob);
	EXPECT_EQ(Start.m_pJob, pAccepted);
}
