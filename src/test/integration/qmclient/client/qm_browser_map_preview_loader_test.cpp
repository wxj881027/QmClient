#include <base/mem.h>

#include <engine/shared/datafile.h>

#include <game/client/components/qmclient/browser_map_preview_loader.h>
#include <game/client/components/qmclient/map_preview_upload.h>
#include <game/gamecore.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>
#include <test/support/job_wait.h>
#include <test/test.h>

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <utility>
#include <vector>

class QmBrowserMapPreviewLoader : public ::testing::Test
{
protected:
	CTestInfo m_Info;
	std::unique_ptr<IStorage> m_pStorage;

	void SetUp() override
	{
		m_pStorage = m_Info.CreateTestStorage();
		ASSERT_NE(m_pStorage, nullptr);
		ASSERT_TRUE(m_pStorage->CreateFolder("maps", IStorage::TYPE_SAVE));
		ASSERT_TRUE(m_pStorage->CreateFolder("downloadedmaps", IStorage::TYPE_SAVE));
	}
	void CopyMap(const char *pTarget)
	{
		void *pData = nullptr;
		unsigned Size = 0;
		ASSERT_TRUE(m_pStorage->ReadFile("maps/dm1.map", IStorage::TYPE_ALL, &pData, &Size));
		ASSERT_GT(Size, 0u);
		IOHANDLE File = m_pStorage->OpenFile(pTarget, IOFLAG_WRITE, IStorage::TYPE_SAVE);
		ASSERT_NE(File, nullptr);
		EXPECT_EQ(io_write(File, pData, Size), Size);
		free(pData);
		EXPECT_EQ(io_close(File), 0);
	}
	void Run(const std::shared_ptr<CQmBrowserMapPreviewLoadJob> &pJob, IJob::EJobState Expected = IJob::STATE_DONE)
	{
		CJobPool Pool;
		ASSERT_TRUE(Pool.TryInit(1));
		ASSERT_TRUE(Pool.TryAdd(pJob));
		ASSERT_TRUE(WaitForJobFinished(*pJob));
		ASSERT_EQ(pJob->State(), Expected);
		Pool.Shutdown();
	}
	static bool UnexpectedReuse(int Index, int Source)
	{
		ADD_FAILURE() << "unexpected preview alias " << Index << " -> " << Source;
		return false;
	}
	// 保留有效游戏层，仅改变预览要读取的可选条目尺寸。
	void WritePreviewMap(const CMapItemImage_v2 &Image, size_t ImageSize, int TileImage = 0, std::optional<size_t> QuadSize = std::nullopt,
		int QuadImage = -1, std::span<const uint8_t> Pixels = {}, std::span<const uint8_t> Second = {}, int Aliases = 0, int ExtraImages = 0)
	{
		CDataFileWriter Writer;
		ASSERT_TRUE(Writer.Open(m_pStorage.get(), "maps/preview.map"));
		CMapItemVersion Version{};
		Version.m_Version = 1;
		Writer.AddItem(MAPITEMTYPE_VERSION, 0, sizeof(Version), &Version);

		CMapItemImage_v2 ImageItem = Image;
		ImageItem.m_ImageName = Writer.AddDataString("embedded");
		const std::array<uint8_t, 4> aPixel{73, 2, 3, 255};
		if(Pixels.empty())
			Pixels = aPixel;
		ImageItem.m_ImageData = Writer.AddData(Pixels.size(), Pixels.data());
		Writer.AddItem(MAPITEMTYPE_IMAGE, 0, ImageSize, &ImageItem);
		for(int i = 1; i <= Aliases + ExtraImages; ++i)
		{
			if(i > Aliases)
			{
				const std::array<uint8_t, 4> aExtra{static_cast<uint8_t>(73 + i), 2, 3, 255};
				ImageItem.m_ImageData = Writer.AddData(aExtra.size(), aExtra.data());
			}
			ImageItem.m_ImageName = Writer.AddDataString(ImageItem.m_External ? "embedded" : "renamed");
			Writer.AddItem(MAPITEMTYPE_IMAGE, i, ImageSize, &ImageItem);
		}
		if(!Second.empty())
		{
			ImageItem.m_ImageName = Writer.AddDataString("second");
			ImageItem.m_ImageData = Writer.AddData(Second.size(), Second.data());
			Writer.AddItem(MAPITEMTYPE_IMAGE, 1, ImageSize, &ImageItem);
		}

		std::array<CTile, 4> aTiles{};
		CMapItemLayerTilemap Tilemap{};
		Tilemap.m_Layer.m_Type = LAYERTYPE_TILES;
		Tilemap.m_Version = 4;
		Tilemap.m_Width = 2;
		Tilemap.m_Height = 2;
		Tilemap.m_Flags = TILESLAYERFLAG_GAME;
		Tilemap.m_Color = CColor(255, 255, 255, 255);
		Tilemap.m_ColorEnv = -1;
		Tilemap.m_Image = TileImage;
		Tilemap.m_Data = Writer.AddData(sizeof(aTiles), aTiles.data());
		Tilemap.m_Tele = Tilemap.m_Speedup = Tilemap.m_Front = Tilemap.m_Switch = Tilemap.m_Tune = -1;
		StrToInts(Tilemap.m_aName, std::size(Tilemap.m_aName), "Game");
		Writer.AddItem(MAPITEMTYPE_LAYER, 0, sizeof(Tilemap), &Tilemap);
		if(QuadSize)
		{
			CQuad Quad{};
			CMapItemLayerQuads Quads{};
			Quads.m_Layer.m_Type = LAYERTYPE_QUADS;
			Quads.m_Version = 1;
			Quads.m_NumQuads = 1;
			Quads.m_Data = Writer.AddDataSwapped(sizeof(Quad), &Quad);
			for(int i = 0; i <= Aliases + ExtraImages; ++i)
			{
				Quads.m_Image = i == 0 ? QuadImage : i;
				Writer.AddItem(MAPITEMTYPE_LAYER, i + 1, *QuadSize, &Quads);
			}
		}
		CMapItemGroup Group{};
		Group.m_Version = 3;
		Group.m_ParallaxX = Group.m_ParallaxY = 100;
		Group.m_NumLayers = QuadSize ? 2 + Aliases + ExtraImages : 1;
		Writer.AddItem(MAPITEMTYPE_GROUP, 0, sizeof(Group), &Group);
		Writer.Finish();
	}
	void WriteExternalQuadPreview(bool TileAlsoUsesImage, int Aliases = 0)
	{
		ASSERT_TRUE(m_pStorage->CreateFolder("mapres", IStorage::TYPE_SAVE));
		std::array<uint8_t, 8 * 4 * 3> aPixels{};
		for(size_t i = 0; i < aPixels.size(); i += 3)
		{
			aPixels[i] = 24;
			aPixels[i + 1] = 67;
			aPixels[i + 2] = 211;
		}
		CImageInfo Image;
		Image.m_Format = CImageInfo::FORMAT_RGB;
		Image.m_Width = 8;
		Image.m_Height = 4;
		Image.m_pData = aPixels.data();
		IOHANDLE File = m_pStorage->OpenFile("mapres/embedded.png", IOFLAG_WRITE, IStorage::TYPE_SAVE);
		ASSERT_NE(File, nullptr);
		ASSERT_TRUE(CImageLoader::SavePng(File, "embedded", Image));
		auto Item = EmbeddedImage(2);
		Item.m_External = 1;
		Item.m_Width = 8;
		Item.m_Height = 4;
		WritePreviewMap(Item, sizeof(Item), TileAlsoUsesImage ? 0 : -1, sizeof(CMapItemLayerQuads), 0, {}, {}, Aliases);
	}
	static CMapItemImage_v2 EmbeddedImage(int Version)
	{
		CMapItemImage_v2 Image{};
		Image.m_Version = Version;
		Image.m_Width = Image.m_Height = 1;
		Image.m_MustBe1 = 1;
		return Image;
	}
	// 用同一单线程池的后继任务确认解码器已经交还工作线程，再观察下一批像素。
	static void WaitForDecoderYield(CJobPool &Pool)
	{
		class CMarker final : public IJob
		{
			void Run() override {}
		};
		auto pMarker = std::make_shared<CMarker>();
		ASSERT_TRUE(Pool.TryAdd(pMarker));
		ASSERT_TRUE(WaitForJobFinished(*pMarker));
	}

	void WriteTwoImages()
	{
		const auto Item = EmbeddedImage(2);
		const std::array<uint8_t, 4> aSecond{198, 5, 0, 255};
		WritePreviewMap(Item, sizeof(Item), 0, sizeof(CMapItemLayerQuads), 1, {}, aSecond);
	}
};

TEST_F(QmBrowserMapPreviewLoader, UploadCanRetryWhileNextBatchUsesTheSameMap)
{
	ASSERT_NO_FATAL_FAILURE(WriteTwoImages());
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	pJob->BatchImages(4);
	ASSERT_NO_FATAL_FAILURE(Run(pJob));
	ASSERT_TRUE(pJob->m_Success);
	ASSERT_EQ(pJob->m_vImages.size(), 2u);
	auto *pFirst = pJob->m_vImages[0].m_pData;
	ASSERT_NE(pFirst, nullptr);
	ASSERT_EQ(pJob->m_vImages[1].m_pData, nullptr);

	using EResult = CQmPreviewImageQueue::EResult;
	CQmPreviewImageQueue Queue;
	std::shared_ptr<IJob> pNext;
	const auto Submit = [&](const std::shared_ptr<IJob> &pBatch) {
		EXPECT_FALSE(pNext);
		pNext = pBatch;
		return true;
	};
	std::vector<int> vUploads;
	bool Retry = true;
	const auto Upload = [&](int Index, CImageInfo &Image, int Usage) {
		vUploads.push_back(Index);
		EXPECT_EQ(Usage, Index == 0 ? 1 : 2);
		EXPECT_EQ(Image.m_pData[0], Index == 0 ? 73 : 198);
		if(Retry)
			return EQmMapPreviewUpload::RETRY;
		Image.Free();
		return EQmMapPreviewUpload::COMPLETE;
	};
	const auto Advance = [&] { return Queue.Advance(pJob, IJob::EPriority::INTERACTIVE, Submit, Upload, UnexpectedReuse); };
	ASSERT_EQ(Advance(), EResult::PENDING);
	ASSERT_NE(pNext, nullptr);
	EXPECT_EQ(pJob->m_vImages[0].m_pData, pFirst);
	Retry = false;
	ASSERT_EQ(Advance(), EResult::PENDING);
	EXPECT_EQ(pJob->m_vImages[0].m_pData, nullptr);
	EXPECT_EQ(pJob->m_vImages[1].m_pData, nullptr);

	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	ASSERT_TRUE(Pool.TryAdd(pNext));
	ASSERT_TRUE(WaitForJobFinished(*pNext));
	EXPECT_EQ(Advance(), EResult::COMPLETE);
	EXPECT_EQ(Advance(), EResult::COMPLETE);
	EXPECT_EQ(vUploads, (std::vector<int>{0, 0, 1}));
	EXPECT_EQ(pJob->m_vImages[1].m_pData, nullptr);
}

TEST_F(QmBrowserMapPreviewLoader, OneReaderStreamsSeveralBatchesAndYieldsWhileTheUploadRetries)
{
	const auto Item = EmbeddedImage(2);
	ASSERT_NO_FATAL_FAILURE(WritePreviewMap(Item, sizeof(Item), -1, sizeof(CMapItemLayerQuads), 0, {}, {}, 0, 3));
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	pJob->BatchImages(4);
	ASSERT_NO_FATAL_FAILURE(Run(pJob));
	ASSERT_TRUE(pJob->m_Success);
	ASSERT_EQ(pJob->m_vImages.size(), 4u);
	using EResult = CQmPreviewImageQueue::EResult;
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	CQmPreviewImageQueue Queue;
	std::shared_ptr<IJob> pReader;
	std::vector<int> vColors;
	bool Retry = true;
	const auto Advance = [&](CQmPreviewImageQueue &Current) {
		return Current.Advance(pJob, IJob::EPriority::NORMAL, [&](const auto &pBatch) {
				EXPECT_FALSE(pReader);
				pReader = pBatch;
				return Pool.TryAdd(pReader); }, [&](int Index, CImageInfo &Image, int) {
				EXPECT_EQ(Index, static_cast<int>(vColors.size()));
				if(Retry)
					return EQmMapPreviewUpload::RETRY;
				vColors.push_back(Image.m_pData[0]);
				Image.Free();
				return EQmMapPreviewUpload::COMPLETE; }, UnexpectedReuse);
	};
	ASSERT_EQ(Advance(Queue), EResult::PENDING);
	ASSERT_NE(pReader, nullptr);
	ASSERT_NO_FATAL_FAILURE(WaitForDecoderYield(Pool));
	ASSERT_FALSE(pReader->Finished());
	EXPECT_EQ(pReader->State(), IJob::STATE_QUEUED);
	EXPECT_NE(pJob->m_vImages[1].m_pData, nullptr);
	EXPECT_EQ(pJob->m_vImages[2].m_pData, nullptr);

	CQmPreviewImageQueue Moved(std::move(Queue));
	Retry = false;
	auto Result = EResult::PENDING;
	for(int Step = 0; Step < 8 && Result == EResult::PENDING; ++Step)
	{
		Result = Advance(Moved);
		ASSERT_NO_FATAL_FAILURE(WaitForDecoderYield(Pool));
	}
	ASSERT_EQ(Result, EResult::COMPLETE);
	EXPECT_TRUE(pReader->Finished());
	EXPECT_EQ(pReader->State(), IJob::STATE_DONE);
	EXPECT_EQ(Advance(Moved), EResult::COMPLETE);
	EXPECT_EQ(vColors, (std::vector<int>{73, 74, 75, 76}));
}

TEST_F(QmBrowserMapPreviewLoader, DestroyingAStalledOversizedPreviewWithdrawsTheSuspendedReader)
{
	const auto Item = EmbeddedImage(2);
	ASSERT_NO_FATAL_FAILURE(WritePreviewMap(Item, sizeof(Item), -1, sizeof(CMapItemLayerQuads), 0, {}, {}, 0, 2));
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	pJob->BatchImages(3);
	ASSERT_NO_FATAL_FAILURE(Run(pJob));
	ASSERT_TRUE(pJob->m_Success);
	ASSERT_EQ(pJob->m_vImages.size(), 3u);
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	std::shared_ptr<IJob> pReader;
	using EResult = CQmPreviewImageQueue::EResult;
	const auto Advance = [&](CQmPreviewImageQueue &Queue) {
		return Queue.Advance(pJob, IJob::EPriority::NORMAL, [&](const auto &pBatch) {
				EXPECT_FALSE(pReader);
				pReader = pBatch;
				return Pool.TryAdd(pReader); }, [](int Index, CImageInfo &Image, int) {
				if(Index == 1)
					return EQmMapPreviewUpload::RETRY;
				Image.Free();
				return EQmMapPreviewUpload::COMPLETE; }, UnexpectedReuse);
	};
	{
		CQmPreviewImageQueue Queue;
		ASSERT_EQ(Advance(Queue), EResult::PENDING);
		ASSERT_NE(pReader, nullptr);
		ASSERT_NO_FATAL_FAILURE(WaitForDecoderYield(Pool));
		EXPECT_EQ(Advance(Queue), EResult::PENDING);
		ASSERT_NO_FATAL_FAILURE(WaitForDecoderYield(Pool));
		EXPECT_FALSE(pReader->Finished());
		EXPECT_NE(pJob->m_vImages[1].m_pData, nullptr);
		EXPECT_EQ(pJob->m_vImages[2].m_pData, nullptr);
	}
	EXPECT_TRUE(pReader->Finished());
	EXPECT_EQ(pReader->State(), IJob::STATE_ABORTED);
	CQmPreviewImageQueue Other;
	EXPECT_EQ(Advance(Other), EResult::UNAVAILABLE);
}

TEST_F(QmBrowserMapPreviewLoader, SwitchingSourcesDuringUploadDoesNotAdvanceTheReplacementOrReenter)
{
	ASSERT_NO_FATAL_FAILURE(WriteTwoImages());
	auto pFirst = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	auto pSecond = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	pFirst->BatchImages(4);
	ASSERT_NO_FATAL_FAILURE(Run(pFirst));
	ASSERT_NO_FATAL_FAILURE(Run(pSecond));
	CQmPreviewImageQueue Queue;
	using EResult = CQmPreviewImageQueue::EResult;
	std::shared_ptr<IJob> pOldReader;
	auto pCurrent = pFirst;
	std::vector<int> vIndices;
	const auto Advance = [&] {
		return Queue.Advance(pCurrent, IJob::EPriority::NORMAL, [](const auto &) { return false; }, [&](int Index, CImageInfo &Image, int) {
				vIndices.push_back(Index);
				Image.Free();
				return EQmMapPreviewUpload::COMPLETE; }, UnexpectedReuse);
	};
	const auto Result = Queue.Advance(pCurrent, IJob::EPriority::NORMAL, [&](const auto &pBatch) {
			pOldReader = pBatch;
			return true; }, [&](int, CImageInfo &Image, int) {
			EXPECT_EQ(Advance(), EResult::PENDING);
			Image.Free();
			pCurrent = pSecond;
			return EQmMapPreviewUpload::COMPLETE; }, UnexpectedReuse);
	ASSERT_EQ(Result, EResult::PENDING);
	ASSERT_NE(pOldReader, nullptr);
	EXPECT_EQ(pOldReader->State(), IJob::STATE_ABORTED);
	EXPECT_TRUE(vIndices.empty());
	auto Replacement = Advance();
	if(Replacement == EResult::PENDING)
		Replacement = Advance();
	EXPECT_EQ(Replacement, EResult::COMPLETE);
	EXPECT_EQ(vIndices, (std::vector<int>{0, 1}));
}

TEST_F(QmBrowserMapPreviewLoader, DesignTilesExpandOnWorkerOnlyForTheRequestedPreviewPass)
{
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(m_pStorage.get(), "maps/preview.map"));
	CMapItemVersion Version{};
	Version.m_Version = 1;
	Writer.AddItem(MAPITEMTYPE_VERSION, 0, sizeof(Version), &Version);
	std::array<int, 3> aBlocks{};
	for(int i = 0; i < 3; ++i)
	{
		CMapItemLayerTilemap Tilemap{};
		Tilemap.m_Layer.m_Type = LAYERTYPE_TILES;
		Tilemap.m_Version = 4;
		Tilemap.m_Width = Tilemap.m_Height = 2;
		Tilemap.m_Flags = i == 1 ? TILESLAYERFLAG_GAME : 0;
		StrToInts(Tilemap.m_aName, std::size(Tilemap.m_aName), i == 1 ? "Game" : (i == 0 ? "Back" : "Front"));
		Tilemap.m_Color = CColor(255, 255, 255, 255);
		Tilemap.m_ColorEnv = -1;
		Tilemap.m_Image = -1;
		Tilemap.m_Tele = Tilemap.m_Speedup = Tilemap.m_Front = Tilemap.m_Switch = Tilemap.m_Tune = -1;
		const CTile Packed{static_cast<unsigned char>(i + 1), 0, 3, 0};
		aBlocks[i] = Tilemap.m_Data = Writer.AddData(sizeof(Packed), &Packed);
		Writer.AddItem(MAPITEMTYPE_LAYER, i, sizeof(Tilemap), &Tilemap);
	}
	CMapItemGroup Group{};
	Group.m_Version = 3;
	Group.m_ParallaxX = Group.m_ParallaxY = 100;
	Group.m_NumLayers = 3;
	Writer.AddItem(MAPITEMTYPE_GROUP, 0, sizeof(Group), &Group);
	Writer.Finish();

	for(bool BackgroundOnly : {true, false})
	{
		auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false, BackgroundOnly);
		ASSERT_NO_FATAL_FAILURE(Run(pJob));
		ASSERT_TRUE(pJob->m_Success);
		for(int i = 0; i < 3; ++i)
		{
			// GetDataSize 不会触发解压，保留一条记录表示前景未被背景缩略图读入。
			const int Records = BackgroundOnly && i == 2 ? 1 : 4;
			EXPECT_EQ(pJob->m_pMap->GetDataSize(aBlocks[i]), Records * static_cast<int>(sizeof(CTile)));
			const auto *pTiles = static_cast<const CTile *>(pJob->m_pMap->GetData(aBlocks[i]));
			ASSERT_NE(pTiles, nullptr);
			ASSERT_EQ(pJob->m_pMap->GetDataSize(aBlocks[i]), 4 * static_cast<int>(sizeof(CTile)));
			EXPECT_EQ(pTiles[3].m_Index, i + 1);
		}
	}
}

TEST_F(QmBrowserMapPreviewLoader, CrossBatchAliasesSurviveUploadRetryAndOnlyReleaseTheirOwner)
{
	const auto Item = EmbeddedImage(2);
	ASSERT_NO_FATAL_FAILURE(WritePreviewMap(Item, sizeof(Item), -1, sizeof(CMapItemLayerQuads), 0, {}, {}, 2));
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	pJob->BatchImages(4);
	ASSERT_NO_FATAL_FAILURE(Run(pJob));
	ASSERT_TRUE(pJob->m_Success);
	ASSERT_EQ(pJob->m_vImages.size(), 3u);
	class CPreviewGraphics final : public CIconBenchmarkGraphics
	{
	public:
		int m_Releases = 0;
		void UnloadTexture(CTextureHandle *pTexture) override
		{
			++m_Releases;
			pTexture->Invalidate();
		}
	} Graphics;
	CMapImageTextures Textures;
	CQmPreviewImageQueue Queue;
	std::shared_ptr<IJob> pNext;
	bool Retry = true;
	const auto Advance = [&] {
		return Queue.Advance(pJob, IJob::EPriority::NORMAL,
			[&](const auto &pBatch) {
				EXPECT_FALSE(pNext);
				pNext = pBatch;
				return true;
			},
			[&](int Index, CImageInfo &Image, int Usage) {
				EXPECT_EQ(Index, 0);
				if(Retry)
					return EQmMapPreviewUpload::RETRY;
				return QmUploadMapPreviewImage(Graphics, Image, Usage, "preview", Textures[Index]);
			},
			[&](int Index, int Source) {
				EXPECT_EQ(Source, 0);
				return Textures.Reuse(Index, Source);
			});
	};
	using EResult = CQmPreviewImageQueue::EResult;
	ASSERT_EQ(Advance(), EResult::PENDING);
	ASSERT_NE(pNext, nullptr);
	EXPECT_FALSE(Textures[1].IsValid());
	Retry = false;
	ASSERT_EQ(Advance(), EResult::PENDING);
	ASSERT_EQ(pJob->m_vImages[0].m_pData, nullptr);
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	ASSERT_TRUE(Pool.TryAdd(pNext));
	ASSERT_TRUE(WaitForJobFinished(*pNext));
	EXPECT_EQ(pJob->m_vImages[1].m_pData, nullptr);
	EXPECT_EQ(pJob->m_vImages[2].m_pData, nullptr);
	ASSERT_EQ(Advance(), EResult::COMPLETE);
	EXPECT_EQ(Advance(), EResult::COMPLETE);
	ASSERT_TRUE(Textures[0].IsValid());
	EXPECT_EQ(Textures[1].Id(), Textures[0].Id());
	EXPECT_EQ(Textures[2].Id(), Textures[0].Id());
	EXPECT_EQ(Graphics.m_Uploads, 1u);
	Textures.Unload(Graphics, 3);
	EXPECT_EQ(Graphics.m_Releases, 1);
}

TEST_F(QmBrowserMapPreviewLoader, ExternalAliasesRequireAnUploadedTextureAndSeparateStandalonePixels)
{
	ASSERT_NO_FATAL_FAILURE(WriteExternalQuadPreview(false, 1));
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	pJob->BatchImages();
	ASSERT_NO_FATAL_FAILURE(Run(pJob));
	ASSERT_TRUE(pJob->m_Success);
	ASSERT_EQ(pJob->m_vImages.size(), 2u);
	ASSERT_NE(pJob->m_vImages[0].m_pData, nullptr);
	EXPECT_EQ(pJob->m_vImages[1].m_pData, nullptr);
	CMapImageTextures Textures;
	CQmPreviewImageQueue Queue;
	const auto Result = Queue.Advance(pJob, IJob::EPriority::NORMAL, [](const auto &) { return false; },
		[](int, CImageInfo &Image, int) {
			Image.Free();
			return EQmMapPreviewUpload::COMPLETE;
		},
		[&](int Index, int Source) { return Textures.Reuse(Index, Source); });
	EXPECT_EQ(Result, CQmPreviewImageQueue::EResult::DISCARDED);

	auto pStandalone = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	ASSERT_NO_FATAL_FAILURE(Run(pStandalone));
	ASSERT_TRUE(pStandalone->m_Success);
	ASSERT_EQ(pStandalone->m_vImages.size(), 2u);
	ASSERT_NE(pStandalone->m_vImages[0].m_pData, nullptr);
	ASSERT_NE(pStandalone->m_vImages[1].m_pData, nullptr);
	EXPECT_NE(pStandalone->m_vImages[0].m_pData, pStandalone->m_vImages[1].m_pData);
}

TEST_F(QmBrowserMapPreviewLoader, SharedPixelsWithDifferentTileAndQuadUsageKeepIndependentUploads)
{
	const auto Item = EmbeddedImage(2);
	ASSERT_NO_FATAL_FAILURE(WritePreviewMap(Item, sizeof(Item), 0, sizeof(CMapItemLayerQuads), -1, {}, {}, 1));
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	pJob->BatchImages();
	ASSERT_NO_FATAL_FAILURE(Run(pJob));
	ASSERT_TRUE(pJob->m_Success);
	ASSERT_EQ(pJob->m_vImages.size(), 2u);
	EXPECT_EQ(pJob->m_Usage.m_aFlags[0], SMapImageUsage::TILE);
	EXPECT_EQ(pJob->m_Usage.m_aFlags[1], SMapImageUsage::QUAD);
	ASSERT_NE(pJob->m_vImages[0].m_pData, nullptr);
	ASSERT_NE(pJob->m_vImages[1].m_pData, nullptr);
	EXPECT_NE(pJob->m_vImages[0].m_pData, pJob->m_vImages[1].m_pData);
}

TEST_F(QmBrowserMapPreviewLoader, CancellingQueuedBatchRetainsTheReaderUntilWorkerRelease)
{
	ASSERT_NO_FATAL_FAILURE(WriteTwoImages());
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	pJob->BatchImages(4);
	ASSERT_NO_FATAL_FAILURE(Run(pJob));
	std::weak_ptr<CQmBrowserMapPreviewLoadJob> pOwner = pJob;
	std::shared_ptr<IJob> pNext;
	CQmPreviewImageQueue Queue;
	const auto Result = Queue.Advance(pJob, IJob::EPriority::NORMAL,
		[&](const auto &pBatch) {
			pNext = pBatch;
			return true;
		},
		[](int, CImageInfo &, int) { return EQmMapPreviewUpload::RETRY; }, UnexpectedReuse);
	ASSERT_EQ(Result, CQmPreviewImageQueue::EResult::PENDING);
	ASSERT_NE(pNext, nullptr);
	Queue.Cancel();
	EXPECT_EQ(pNext->State(), IJob::STATE_ABORTED);
	pJob.reset();
	EXPECT_FALSE(pOwner.expired());
	pNext.reset();
	EXPECT_TRUE(pOwner.expired());
}

TEST_F(QmBrowserMapPreviewLoader, SmallMapsDecodeInOneSubmissionAndFailedAdmissionNeverConsumesPixels)
{
	ASSERT_NO_FATAL_FAILURE(WriteTwoImages());
	for(size_t Budget : {4u, 8u})
	{
		auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
		pJob->BatchImages(Budget);
		ASSERT_NO_FATAL_FAILURE(Run(pJob));
		CQmPreviewImageQueue Queue;
		using EResult = CQmPreviewImageQueue::EResult;
		int Uploads = 0;
		const auto Advance = [&] {
			return Queue.Advance(pJob, IJob::EPriority::NORMAL,
				[](const auto &) { return false; },
				[&](int Index, CImageInfo &Image, int) {
					EXPECT_EQ(Index, Uploads++);
					Image.Free();
					return EQmMapPreviewUpload::COMPLETE;
				},
				UnexpectedReuse);
		};
		auto Result = Advance();
		if(Budget == 4)
		{
			EXPECT_EQ(Result, EResult::UNAVAILABLE);
			EXPECT_EQ(Uploads, 0);
			EXPECT_NE(pJob->m_vImages[0].m_pData, nullptr);
		}
		else
		{
			if(Result == EResult::PENDING)
				Result = Advance();
			EXPECT_EQ(Result, EResult::COMPLETE);
			EXPECT_EQ(Uploads, 2);
		}
	}
}

TEST_F(QmBrowserMapPreviewLoader, SplitExternalImageKeepsTheResolvedPathWithoutReopeningItsNameBlock)
{
	ASSERT_NO_FATAL_FAILURE(WriteExternalQuadPreview(false));
	std::array<uint8_t, 4> aPixel{193, 15, 4, 255};
	CImageInfo Image;
	Image.m_Width = 1;
	Image.m_Height = 1;
	Image.m_Format = CImageInfo::FORMAT_RGBA;
	Image.m_pData = aPixel.data();
	IOHANDLE File = m_pStorage->OpenFile("mapres/second.png", IOFLAG_WRITE, IStorage::TYPE_SAVE);
	ASSERT_NE(File, nullptr);
	ASSERT_TRUE(CImageLoader::SavePng(File, "second", Image));
	auto Item = EmbeddedImage(2);
	Item.m_External = 1;
	ASSERT_NO_FATAL_FAILURE(WritePreviewMap(Item, sizeof(Item), 0, sizeof(CMapItemLayerQuads), 1, {}, aPixel));

	int NameReads = 0;
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	pJob->BatchImages(4096);
	ASSERT_NO_FATAL_FAILURE(Run(pJob));
	ASSERT_TRUE(pJob->m_Success);
	ASSERT_EQ(pJob->m_vImages.size(), 2u);
	ASSERT_NE(pJob->m_vImages[0].m_pData, nullptr);
	ASSERT_EQ(pJob->m_vImages[1].m_pData, nullptr);
	const auto Second = MapRenderItems::ReadImage(*pJob->m_pMap, pJob->m_Usage.m_Start + 1);
	ASSERT_TRUE(Second);
	pJob->m_pMap->GetReader()->AddDataProcessor(Second->m_ImageName, [&](void *pData, size_t Size, const std::function<bool()> &) {
		++NameReads;
		return std::make_pair(pData, Size);
	});

	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	CQmPreviewImageQueue Queue;
	std::vector<int> vColors;
	const auto Advance = [&] {
		return Queue.Advance(pJob, IJob::EPriority::NORMAL, [&](const auto &pBatch) { return Pool.TryAdd(pBatch); }, [&](int, CImageInfo &Source, int) {
				vColors.push_back(Source.m_pData[0]);
				Source.Free();
				return EQmMapPreviewUpload::COMPLETE; }, UnexpectedReuse);
	};
	auto Result = Advance();
	ASSERT_NO_FATAL_FAILURE(WaitForDecoderYield(Pool));
	if(Result == CQmPreviewImageQueue::EResult::PENDING)
		Result = Advance();
	ASSERT_EQ(Result, CQmPreviewImageQueue::EResult::COMPLETE);
	EXPECT_EQ(NameReads, 0);
	EXPECT_EQ(vColors, (std::vector<int>{24, 193}));
}

TEST_F(QmBrowserMapPreviewLoader, FilePreviewNeverFallsBackToThePlayableMapWithTheSameName)
{
	ASSERT_NO_FATAL_FAILURE(CopyMap("maps/preview.map"));
	auto pMissing = CQmBrowserMapPreviewLoadJob::ForFile(m_pStorage.get(), "themes/preview.map", false, -1, 4096);
	ASSERT_NO_FATAL_FAILURE(Run(pMissing));
	EXPECT_FALSE(pMissing->m_Success);
	EXPECT_EQ(pMissing->m_pMap, nullptr);

	auto pTooLarge = CQmBrowserMapPreviewLoadJob::ForFile(m_pStorage.get(), "maps/preview.map", true, 4, 4096);
	ASSERT_NO_FATAL_FAILURE(Run(pTooLarge));
	EXPECT_FALSE(pTooLarge->m_Success);
	EXPECT_EQ(pTooLarge->m_pMap, nullptr);

	auto pNamed = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "themes/preview.map", false);
	ASSERT_NO_FATAL_FAILURE(Run(pNamed));
	EXPECT_TRUE(pNamed->m_Success);
	auto pExact = CQmBrowserMapPreviewLoadJob::ForFile(m_pStorage.get(), "maps/preview.map", false, -1, 4096);
	ASSERT_NO_FATAL_FAILURE(Run(pExact));
	EXPECT_TRUE(pExact->m_Success);
	ASSERT_NE(pExact->m_pMap, nullptr);
	EXPECT_NE(pNamed->m_pMap, pExact->m_pMap);
}

TEST_F(QmBrowserMapPreviewLoader, NextImageStartsANewBatchWhenItWouldExceedTheRemainingBytes)
{
	ASSERT_NO_FATAL_FAILURE(WriteTwoImages());
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	pJob->BatchImages(6);
	ASSERT_NO_FATAL_FAILURE(Run(pJob));
	ASSERT_TRUE(pJob->m_Success);
	ASSERT_NE(pJob->m_vImages[0].m_pData, nullptr);
	ASSERT_EQ(pJob->m_vImages[1].m_pData, nullptr);
	CQmPreviewImageQueue Queue;
	std::shared_ptr<IJob> pNext;
	std::vector<uint8_t> vColors;
	const auto Advance = [&] {
		return Queue.Advance(pJob, IJob::EPriority::NORMAL, [&](const auto &pBatch) {
				pNext = pBatch;
				return true; }, [&](int, CImageInfo &Image, int) {
				vColors.push_back(Image.m_pData[0]);
				Image.Free();
				return EQmMapPreviewUpload::COMPLETE; }, UnexpectedReuse);
	};
	ASSERT_EQ(Advance(), CQmPreviewImageQueue::EResult::PENDING);
	ASSERT_NE(pNext, nullptr);
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	ASSERT_TRUE(Pool.TryAdd(pNext));
	ASSERT_TRUE(WaitForJobFinished(*pNext));
	EXPECT_EQ(Advance(), CQmPreviewImageQueue::EResult::COMPLETE);
	EXPECT_EQ(vColors, (std::vector<uint8_t>{73, 198}));
}

TEST_F(QmBrowserMapPreviewLoader, OversizedUploadMustReleaseItsPixelsBeforeMoreDecodingStarts)
{
	ASSERT_NO_FATAL_FAILURE(WriteTwoImages());
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	pJob->BatchImages(3);
	ASSERT_NO_FATAL_FAILURE(Run(pJob));
	ASSERT_TRUE(pJob->m_Success);
	CQmPreviewImageQueue Queue;
	std::shared_ptr<IJob> pNext;
	bool Retry = true;
	const auto Advance = [&] {
		return Queue.Advance(pJob, IJob::EPriority::NORMAL, [&](const auto &pBatch) {
				EXPECT_EQ(pJob->m_vImages[0].m_pData, nullptr);
				pNext = pBatch;
				return true; }, [&](int, CImageInfo &Image, int) {
				if(Retry)
					return EQmMapPreviewUpload::RETRY;
				Image.Free();
				return EQmMapPreviewUpload::COMPLETE; }, UnexpectedReuse);
	};
	EXPECT_EQ(Advance(), CQmPreviewImageQueue::EResult::PENDING);
	EXPECT_EQ(pNext, nullptr);
	EXPECT_NE(pJob->m_vImages[0].m_pData, nullptr);
	Retry = false;
	EXPECT_EQ(Advance(), CQmPreviewImageQueue::EResult::PENDING);
	ASSERT_NE(pNext, nullptr);
	Queue.Cancel();
	EXPECT_EQ(pNext->State(), IJob::STATE_ABORTED);
}

TEST_F(QmBrowserMapPreviewLoader, MultiplePreviewsShareAnUploadAllowanceAndResumeOnTheNextFrame)
{
	const auto Item = EmbeddedImage(2);
	ASSERT_NO_FATAL_FAILURE(WritePreviewMap(Item, sizeof(Item)));
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	ASSERT_NO_FATAL_FAILURE(Run(pJob));
	ASSERT_TRUE(pJob->m_Success);
	CGpuUploadLimiter UploadsForFrame;
	CQmPreviewImageQueue Queue;
	int Uploads = 0;
	const auto Advance = [&]() {
		return Queue.Advance(pJob, IJob::EPriority::INTERACTIVE, [](const auto &) { return false; }, [&](int, CImageInfo &Image, int) {
				++Uploads;
				Image.Free();
				return EQmMapPreviewUpload::COMPLETE; }, UnexpectedReuse, &UploadsForFrame);
	};
	UploadsForFrame.OnFrameStart();
	ASSERT_TRUE(UploadsForFrame.TryPreview(9 * 1024 * 1024));
	EXPECT_EQ(Advance(), CQmPreviewImageQueue::EResult::PENDING);
	EXPECT_EQ(Uploads, 0);
	EXPECT_NE(pJob->m_vImages[0].m_pData, nullptr);
	UploadsForFrame.OnFrameStart();
	EXPECT_EQ(Advance(), CQmPreviewImageQueue::EResult::COMPLETE);
	EXPECT_EQ(Uploads, 1);
	EXPECT_EQ(UploadsForFrame.UploadsThisFrame(), 1);
}

TEST_F(QmBrowserMapPreviewLoader, WorkerPublishesIndependentMapLayersWithoutGraphics)
{
	CopyMap("maps/preview.map");
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	Run(pJob);
	ASSERT_TRUE(pJob->m_Success);
	ASSERT_NE(pJob->m_pLayers->GameLayer(), nullptr);
	EXPECT_GT(pJob->m_pLayers->GameLayer()->m_Width, 0);
	EXPECT_EQ(pJob->m_pLayers->Map(), pJob->m_pMap.get());
	EXPECT_TRUE(pJob->m_Start.has_value());
	EXPECT_EQ(pJob->m_vImages.size(), static_cast<size_t>(pJob->m_Usage.m_Count));
	EXPECT_TRUE(std::any_of(pJob->m_vImages.begin(), pJob->m_vImages.end(), [](const CImageInfo &Image) { return Image.m_pData != nullptr; }));
}

TEST_F(QmBrowserMapPreviewLoader, ExplicitCurrentPathTakesPriorityOverNamedMap)
{
	CopyMap("downloadedmaps/current_12345678.map");
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "missing-name", "downloadedmaps/current_12345678.map", false);
	Run(pJob);
	ASSERT_TRUE(pJob->m_Success);
	EXPECT_NE(pJob->m_pLayers->GameLayer(), nullptr);
}

TEST_F(QmBrowserMapPreviewLoader, MissingMapCanBeRetriedAfterDownload)
{
	auto pMissing = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	Run(pMissing);
	EXPECT_FALSE(pMissing->m_Success);
	CopyMap("downloadedmaps/preview_12345678.map");
	auto pRetry = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	Run(pRetry);
	EXPECT_TRUE(pRetry->m_Success);
}

TEST_F(QmBrowserMapPreviewLoader, CancelledCacheEntryDoesNotPublishMap)
{
	CopyMap("maps/preview.map");
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	ASSERT_TRUE(pJob->Abort());
	Run(pJob, IJob::STATE_ABORTED);
	EXPECT_FALSE(pJob->m_Success);
	EXPECT_EQ(pJob->m_pLayers, nullptr);
}

TEST_F(QmBrowserMapPreviewLoader, CancellingDuringInflateStopsPublicationAndAllowsAFreshRead)
{
	class CCancelRead : public CDataFileReader::IOperations
	{
	public:
		IJob *m_pJob = nullptr;
		unsigned Read(IOHANDLE File, void *pData, unsigned Size) noexcept override
		{
			const auto Bytes = IOperations::Read(File, pData, Size);
			if(m_pJob)
				m_pJob->Abort();
			return Bytes;
		}
	} Operations;
	constexpr int Width = 4097;
	std::vector<uint8_t> vPixels(Width * 2 * 4, 87);
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(m_pStorage.get(), "maps/large.map"));
	const int Index = Writer.AddData(vPixels.size(), vPixels.data());
	ASSERT_GE(Index, 0);
	ASSERT_TRUE(Writer.Finish());
	CDataFileReader Reader;
	ASSERT_TRUE(Reader.Open(m_pStorage.get(), "maps/large.map", IStorage::TYPE_SAVE, nullptr, &Operations));
	CQmBrowserMapPreviewLoadJob Cancelled(m_pStorage.get(), "large", "", false);
	Operations.m_pJob = &Cancelled;
	CImageInfo Image;
	EXPECT_FALSE(QmPreviewLoadEmbeddedImageDownsampled(Reader, Index, Width, 2, Width - 1, 2, Image, &Cancelled));
	EXPECT_EQ(Cancelled.State(), IJob::STATE_ABORTED);
	EXPECT_EQ(Image.m_pData, nullptr);
	Operations.m_pJob = nullptr;
	CQmBrowserMapPreviewLoadJob Retry(m_pStorage.get(), "large", "", false);
	ASSERT_TRUE(QmPreviewLoadEmbeddedImageDownsampled(Reader, Index, Width, 2, Width - 1, 2, Image, &Retry));
	ASSERT_NE(Image.m_pData, nullptr);
	EXPECT_EQ(Image.m_pData[0], 87);
	Image.Free();
}

TEST_F(QmBrowserMapPreviewLoader, ProcessorCannotExposeLessDataThanThePreviewCopies)
{
	CDataFileWriter Writer;
	ASSERT_TRUE(Writer.Open(m_pStorage.get(), "maps/processed.map"));
	const std::array<uint8_t, 8> aPixels{0, 1, 2, 255, 3, 4, 5, 255};
	const int Index = Writer.AddData(aPixels.size(), aPixels.data());
	ASSERT_GE(Index, 0);
	ASSERT_TRUE(Writer.Finish());
	CMap Map(m_pStorage.get());
	auto &Reader = *Map.GetReader();
	ASSERT_TRUE(Reader.Open(m_pStorage.get(), "maps/processed.map", IStorage::TYPE_SAVE));
	Reader.AddDataProcessor(Index, [](void *pData, size_t, const std::function<bool()> &) {
		return std::make_pair(pData, size_t{4});
	});
	CQmBrowserMapPreviewLoadJob Job(m_pStorage.get(), "processed", "", false);
	CImageInfo Image;
	Image.m_Width = 2;
	Image.m_Height = 1;
	Image.m_Format = CImageInfo::FORMAT_RGBA;
	for(const int Limit : {0, 1})
	{
		ASSERT_EQ(Map.GetDataSize(Index), 8);
		EXPECT_FALSE(MapImageStream::ReadEmbedded(Map, Reader, Index, Job, Image, Limit, QM_PREVIEW_EMBEDDED_IMAGE_STREAM_LIMIT));
		EXPECT_EQ(Image.m_pData, nullptr);
		EXPECT_EQ(Image.m_Width, 2u);
	}
	Image.Free();
}

TEST_F(QmBrowserMapPreviewLoader, EmbeddedQuadUsesTheSameBicubicPixelsAsDecodedImages)
{
	auto Item = EmbeddedImage(2);
	Item.m_Width = 41;
	Item.m_Height = 19;
	std::vector<uint8_t> vPixels(Item.m_Width * Item.m_Height * 4);
	for(size_t i = 0; i < vPixels.size(); ++i)
		vPixels[i] = static_cast<uint8_t>((i * 97) ^ (i >> 4));
	ASSERT_NO_FATAL_FAILURE(WritePreviewMap(Item, sizeof(Item), -1, sizeof(CMapItemLayerQuads), 0, vPixels));
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false, false, -1, 17);
	Run(pJob);
	ASSERT_TRUE(pJob->m_Success);
	ASSERT_EQ(pJob->m_vImages.size(), 1u);
	const auto &Image = pJob->m_vImages[0];
	ASSERT_NE(Image.m_pData, nullptr);
	ASSERT_EQ(Image.m_Width, 17u);
	ASSERT_EQ(Image.m_Height, 7u);
	std::unique_ptr<uint8_t, decltype(&free)> pExpected(ResizeImage(vPixels.data(), 41, 19, 17, 7, 4), free);
	ASSERT_NE(pExpected, nullptr);
	EXPECT_EQ(mem_comp(Image.m_pData, pExpected.get(), 17 * 7 * 4), 0);
}

TEST_F(QmBrowserMapPreviewLoader, OnlyRequestedQuadPreviewIsScaledBeforeUpload)
{
	ASSERT_NO_FATAL_FAILURE(WriteExternalQuadPreview(false));
	for(const int Limit : {0, 4})
	{
		auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false, false, -1, Limit);
		Run(pJob);
		ASSERT_TRUE(pJob->m_Success);
		ASSERT_EQ(pJob->m_vImages.size(), 1u);
		const auto &Image = pJob->m_vImages[0];
		ASSERT_NE(Image.m_pData, nullptr);
		EXPECT_EQ(Image.m_Width, Limit ? 4u : 8u);
		EXPECT_EQ(Image.m_Height, Limit ? 2u : 4u);
		ASSERT_EQ(Image.m_Format, CImageInfo::FORMAT_RGBA);
		const uint8_t aPixel[] = {24, 67, 211, 255};
		EXPECT_EQ(mem_comp(Image.m_pData, aPixel, sizeof(aPixel)), 0);
	}
}

TEST_F(QmBrowserMapPreviewLoader, SharedTileAtlasKeepsItsOriginalDimensions)
{
	ASSERT_NO_FATAL_FAILURE(WriteExternalQuadPreview(true));
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false, false, -1, 4);
	Run(pJob);
	ASSERT_TRUE(pJob->m_Success);
	ASSERT_EQ(pJob->m_vImages.size(), 1u);
	const auto &Image = pJob->m_vImages[0];
	ASSERT_NE(Image.m_pData, nullptr);
	EXPECT_EQ(Image.m_Width, 8u);
	EXPECT_EQ(Image.m_Height, 4u);
}

TEST_F(QmBrowserMapPreviewLoader, PoolShutdownDiscardsQueuedPreviewWithoutOpeningTheMap)
{
	class CKeepPreviewQueued : public IJob
	{
		const IJob &m_Preview;
		void Run() override { (void)WaitForJobFinished(m_Preview); }

	public:
		explicit CKeepPreviewQueued(const IJob &Preview) :
			m_Preview(Preview) {}
	};

	CopyMap("maps/preview.map");
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	ASSERT_TRUE(Pool.TryAdd(std::make_shared<CKeepPreviewQueued>(*pJob)));
	ASSERT_TRUE(Pool.TryAdd(pJob));
	Pool.Shutdown();
	EXPECT_TRUE(pJob->Finished());
	EXPECT_EQ(pJob->State(), IJob::STATE_ABORTED);
	EXPECT_FALSE(pJob->m_Success);
	EXPECT_EQ(pJob->m_pMap, nullptr);
}

TEST_F(QmBrowserMapPreviewLoader, PrefixCollisionDoesNotLoadAnotherMap)
{
	CopyMap("downloadedmaps/previewExtra_12345678.map");
	CopyMap("downloadedmaps/preview_training_12345678.map");
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	Run(pJob);
	EXPECT_FALSE(pJob->m_Success);
}

TEST_F(QmBrowserMapPreviewLoader, InvalidMapDoesNotPublishLayers)
{
	IOHANDLE File = m_pStorage->OpenFile("maps/broken.map", IOFLAG_WRITE, IStorage::TYPE_SAVE);
	ASSERT_NE(File, nullptr);
	io_write(File, "invalid", 7);
	io_close(File);
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "broken", "", false);
	Run(pJob);
	EXPECT_FALSE(pJob->m_Success);
	EXPECT_EQ(pJob->m_pLayers, nullptr);
}

TEST_F(QmBrowserMapPreviewLoader, VersionOneImageWithoutExtensionStillDecodesPixels)
{
	WritePreviewMap(EmbeddedImage(1), sizeof(CMapItemImage_v1));
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	Run(pJob);
	ASSERT_TRUE(pJob->m_Success);
	ASSERT_EQ(pJob->m_vImages.size(), 1u);
	ASSERT_NE(pJob->m_vImages[0].m_pData, nullptr);
	EXPECT_EQ(pJob->m_vImages[0].m_pData[0], 73);
}

TEST_F(QmBrowserMapPreviewLoader, VersionTwoImageWithExtensionStillDecodesPixels)
{
	WritePreviewMap(EmbeddedImage(2), sizeof(CMapItemImage_v2));
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	Run(pJob);
	ASSERT_TRUE(pJob->m_Success);
	ASSERT_NE(pJob->m_vImages[0].m_pData, nullptr);
	EXPECT_EQ(pJob->m_vImages[0].m_pData[0], 73);
}

TEST_F(QmBrowserMapPreviewLoader, TruncatedImageItemStopsPreviewPublication)
{
	WritePreviewMap(EmbeddedImage(1), sizeof(CMapItemImage_v1) - sizeof(int));
	CMap Map(m_pStorage.get());
	ASSERT_TRUE(Map.Load("maps/preview.map", IStorage::TYPE_SAVE));
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	Run(pJob);
	EXPECT_FALSE(pJob->m_Success);
	ASSERT_EQ(pJob->m_vImages.size(), 1u);
	EXPECT_EQ(pJob->m_vImages[0].m_pData, nullptr);
}

TEST_F(QmBrowserMapPreviewLoader, VersionTwoImageMissingExtensionDoesNotBecomeSuccessfulPreview)
{
	WritePreviewMap(EmbeddedImage(2), sizeof(CMapItemImage_v1));
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	Run(pJob);
	EXPECT_FALSE(pJob->m_Success);
}

TEST_F(QmBrowserMapPreviewLoader, TruncatedQuadHeaderStopsBeforeDataAndImageFields)
{
	WritePreviewMap(EmbeddedImage(1), sizeof(CMapItemImage_v1), 0, sizeof(CMapItemLayer));
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	Run(pJob);
	EXPECT_FALSE(pJob->m_Success);
}

TEST_F(QmBrowserMapPreviewLoader, LegacyQuadWithoutNameKeepsItsPreview)
{
	WritePreviewMap(EmbeddedImage(1), sizeof(CMapItemImage_v1), 0, offsetof(CMapItemLayerQuads, m_aName));
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	Run(pJob);
	EXPECT_TRUE(pJob->m_Success);
}

TEST_F(QmBrowserMapPreviewLoader, UnusedTruncatedImageKeepsUntexturedPreviewAvailable)
{
	WritePreviewMap(EmbeddedImage(1), sizeof(int), -1);
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	Run(pJob);
	ASSERT_TRUE(pJob->m_Success);
	EXPECT_EQ(pJob->m_Usage.m_aFlags[0], 0);
	EXPECT_EQ(pJob->m_vImages[0].m_pData, nullptr);
}

TEST_F(QmBrowserMapPreviewLoader, UnsupportedCompleteImageTypeKeepsExistingMissingTextureFallback)
{
	auto Image = EmbeddedImage(2);
	Image.m_MustBe1 = 0;
	WritePreviewMap(Image, sizeof(Image));
	auto pJob = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	Run(pJob);
	ASSERT_TRUE(pJob->m_Success);
	EXPECT_EQ(pJob->m_vImages[0].m_pData, nullptr);
}

TEST_F(QmBrowserMapPreviewLoader, CorrectedFileCanBeLoadedAfterTruncatedImageFailure)
{
	WritePreviewMap(EmbeddedImage(2), sizeof(CMapItemImage_v1));
	auto pFailed = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	Run(pFailed);
	ASSERT_FALSE(pFailed->m_Success);
	pFailed.reset();
	WritePreviewMap(EmbeddedImage(2), sizeof(CMapItemImage_v2));
	auto pRetry = std::make_shared<CQmBrowserMapPreviewLoadJob>(m_pStorage.get(), "preview", "", false);
	Run(pRetry);
	EXPECT_TRUE(pRetry->m_Success);
}
