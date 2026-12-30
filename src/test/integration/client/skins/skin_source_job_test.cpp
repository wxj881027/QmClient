#include <base/hash.h>

#include <engine/gfx/image_loader.h>
#include <engine/http.h>
#include <engine/storage.h>

#include <game/client/components/qmclient/skin_catalog_job.h>
#include <game/client/components/qmclient/skin_pixel_prepare.h>
#include <game/client/components/qmclient/skin_source_job.h>
#include <game/client/components/skins.h>

#include <gtest/gtest.h>
#include <test/support/icon_benchmark_graphics.h>
#include <test/support/job_wait.h>
#include <test/test.h>

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace
{
	// 只替换 HTTP 传输；校验后的磁盘替换使用 IHttpRequest 的生产实现。
	class CTestSkinRequest : public IHttpRequest
	{
	public:
		explicit CTestSkinRequest(IStorage *pStorage) :
			IHttpRequest("https://skins.test/test%20skin.png")
		{
			WriteToFileAndMemory(pStorage, "downloadedskins/test skin.png", IStorage::TYPE_SAVE);
			ValidateBeforeOverwrite(true);
			m_State = EHttpState::RUNNING;
		}
		void Header(const char *) override {}
		void Finish(const std::vector<uint8_t> &vBody, int Status = 200)
		{
			m_StatusCode = Status;
			m_ResponseLength = vBody.size();
			m_pBuffer = static_cast<unsigned char *>(malloc(vBody.size() + 1));
			if(!vBody.empty())
				mem_copy(m_pBuffer, vBody.data(), vBody.size());
			m_BufferSize = vBody.size() + 1;
			m_ActualSha256 = sha256(m_pBuffer, vBody.size());
			IOHANDLE File = io_open(m_aDestAbsoluteTmp, IOFLAG_WRITE);
			ASSERT_NE(File, nullptr);
			if(!vBody.empty())
				io_write(File, vBody.data(), vBody.size());
			io_close(File);
			m_State = EHttpState::DONE;
		}
	};

	class CTestSkinHttp : public IHttp
	{
	public:
		std::vector<std::shared_ptr<CTestSkinRequest>> m_vRequests;
		void Run(std::shared_ptr<IHttpRequest> pRequest) override
		{
			m_vRequests.push_back(std::static_pointer_cast<CTestSkinRequest>(pRequest));
		}
		bool HasIpresolveBug() const override { return false; }
	};

	// 有界双向 barrier 固定“预处理已完成、返回前取消”的交错，无任意 sleep。
	class CPrepareBarrier
	{
		std::mutex m_Mutex;
		std::condition_variable m_Condition;
		bool m_Entered = false;
		bool m_Released = false;

	public:
		bool Enter()
		{
			std::unique_lock Lock(m_Mutex);
			m_Entered = true;
			m_Condition.notify_all();
			return m_Condition.wait_for(Lock, std::chrono::seconds(5), [this] { return m_Released; });
		}
		bool WaitUntilEntered()
		{
			std::unique_lock Lock(m_Mutex);
			return m_Condition.wait_for(Lock, std::chrono::seconds(5), [this] { return m_Entered; });
		}
		void Release()
		{
			std::lock_guard Lock(m_Mutex);
			m_Released = true;
			m_Condition.notify_all();
		}
	};
	class CTestCatalogRequest final : public CTestSkinRequest
	{
	public:
		using CTestSkinRequest::CTestSkinRequest;
		CPrepareBarrier *m_pRenameBarrier = nullptr;
		bool m_FailRename = false;

		void MarkConditional() { m_IfModifiedSince = 1; }

	protected:
		int RenameResponseFile(bool AllowDestinationRemoval) override
		{
			if(m_FailRename || (m_pRenameBarrier && !m_pRenameBarrier->Enter()))
				return -1;
			return IHttpRequest::RenameResponseFile(AllowDestinationRemoval);
		}
	};

	thread_local CPrepareBarrier *s_pPrepareBarrier = nullptr;

	// 预处理边界调用真实精灵提取，HasData 必须对应预备纹理而非只有解码像素。
	bool PrepareTestSkin(const char *pName, SQmSkinSourceData &Data, const IJob *pJob)
	{
		if(Data.m_Info.m_Width != 64 || Data.m_Info.m_Height != 32)
			return false;
		if(!pJob || !CSkins::PrepareSkinData(pName, Data, pJob))
			return false;
		return s_pPrepareBarrier == nullptr || s_pPrepareBarrier->Enter();
	}

	std::optional<uint8_t> PreparedRed(const CQmSkinSourceJob &Job)
	{
		if(!Job.HasData() || !Job.m_Data.m_pPreparedTextures->Available(0, 0))
			return std::nullopt;
		return Job.m_Data.m_pPreparedTextures->Image(0, 0).m_pData[0];
	}

	class CTestSkinJob : public CQmSkinDownloadJob
	{
		CPrepareBarrier *m_pBarrier;

	public:
		CTestSkinJob(IStorage *pStorage, std::shared_ptr<IHttpRequest> pResponse = nullptr, CPrepareBarrier *pBarrier = nullptr, TPrepare Prepare = PrepareTestSkin, EPriority Priority = EPriority::NORMAL) :
			CQmSkinDownloadJob(pStorage, "test skin", Prepare, std::move(pResponse), Priority),
			m_pBarrier(pBarrier) {}
		void Run() override
		{
			s_pPrepareBarrier = m_pBarrier;
			CQmSkinDownloadJob::Run();
			s_pPrepareBarrier = nullptr;
		}
	};
}

class SkinSourceJob : public ::testing::Test
{
protected:
	using EResult = CQmSkinDownloadSession::EResult;
	CTestInfo m_Info;
	std::unique_ptr<IStorage> m_pStorage;
	CTestSkinHttp m_Http;
	CQmSkinCacheWrites m_CacheWrites;
	CPrepareBarrier m_Barrier;
	CJobPool m_Pool;
	bool m_PoolRunning = false;
	std::shared_ptr<CTestSkinJob> m_pDecodedJob;

	void SetUp() override
	{
		m_pStorage = m_Info.CreateTestStorage();
		ASSERT_NE(m_pStorage, nullptr);
		ASSERT_TRUE(m_pStorage->CreateFolder("downloadedskins", IStorage::TYPE_SAVE));
		m_Pool.Init(1);
		m_PoolRunning = true;
	}
	void StopPool()
	{
		m_Barrier.Release();
		if(m_PoolRunning)
		{
			m_Pool.Shutdown();
			m_PoolRunning = false;
		}
	}
	void TearDown() override { StopPool(); }

	std::shared_ptr<CTestSkinRequest> Response(const std::vector<uint8_t> &vBody, int Status = 200)
	{
		auto pRequest = std::make_shared<CTestSkinRequest>(m_pStorage.get());
		pRequest->Finish(vBody, Status);
		return pRequest;
	}
	std::unique_ptr<CQmSkinDownloadSession> Session(CPrepareBarrier *pBarrier = nullptr)
	{
		auto Decode = [this, pBarrier](std::shared_ptr<IHttpRequest> pResponse, IJob::EPriority Priority) {
			m_pDecodedJob = std::make_shared<CTestSkinJob>(m_pStorage.get(), std::move(pResponse), pBarrier, PrepareTestSkin, Priority);
			return m_pDecodedJob;
		};
		return std::make_unique<CQmSkinDownloadSession>(m_Http, m_CacheWrites,
			std::vector<CQmSkinDownloadSession::SSource>{{"https://skins.test/test%20skin.png", ESkinSource::OFFICIAL}},
			std::make_shared<CTestSkinJob>(m_pStorage.get()),
			[this](const char *, bool) { return std::make_shared<CTestSkinRequest>(m_pStorage.get()); },
			std::move(Decode), [this](std::shared_ptr<IJob> pJob) { return m_Pool.TryAdd(std::move(pJob)); },
			std::string{}, std::nullopt, m_pStorage.get());
	}
	bool PollUntil(CQmSkinDownloadSession &Session, EResult Expected)
	{
		const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		do
		{
			if(Session.Poll() == Expected)
				return true;
			std::this_thread::yield();
		} while(std::chrono::steady_clock::now() < Deadline);
		return false;
	}
	bool WaitForRequest(CQmSkinDownloadSession &Session)
	{
		const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		while(m_Http.m_vRequests.empty() && std::chrono::steady_clock::now() < Deadline)
		{
			Session.Poll();
			std::this_thread::yield();
		}
		return !m_Http.m_vRequests.empty();
	}

	std::vector<uint8_t> Png(uint8_t Red = 23, size_t Width = 64)
	{
		CImageInfo Image;
		Image.m_Width = Width;
		Image.m_Height = 32;
		Image.m_Format = CImageInfo::FORMAT_RGBA;
		Image.m_pData = static_cast<uint8_t *>(calloc(Image.DataSize(), 1));
		Image.m_pData[0] = Red;
		Image.m_pData[3] = 255;
		CByteBufferWriter Writer;
		EXPECT_TRUE(CImageLoader::SavePng(Writer, Image));
		Image.Free();
		return {Writer.Data(), Writer.Data() + Writer.Size()};
	}

	void WriteCache(const std::vector<uint8_t> &vData)
	{
		IOHANDLE File = m_pStorage->OpenFile("downloadedskins/test skin.png", IOFLAG_WRITE, IStorage::TYPE_SAVE);
		ASSERT_NE(File, nullptr);
		io_write(File, vData.data(), vData.size());
		io_close(File);
	}

	uint8_t CacheRed()
	{
		void *pData = nullptr;
		unsigned Size = 0;
		EXPECT_TRUE(m_pStorage->ReadFile("downloadedskins/test skin.png", IStorage::TYPE_SAVE, &pData, &Size));
		CImageInfo Image;
		EXPECT_TRUE(CImageLoader::LoadPng(pData, Size, "test cache", Image));
		free(pData);
		const uint8_t Red = Image.m_pData != nullptr ? Image.m_pData[0] : 0;
		Image.Free();
		return Red;
	}
};

class SkinCatalogJob : public SkinSourceJob
{
protected:
	const qm_skin_catalog::SSource m_Source{"https://skins.test/catalog", "downloadedskins/test skin.png", qm_skin_catalog::EFormat::DDNET_JSON};

	std::shared_ptr<CTestCatalogRequest> Catalog(const std::string &Body, int Status = 200)
	{
		auto pRequest = std::make_shared<CTestCatalogRequest>(m_pStorage.get());
		if(Status == 304)
			pRequest->MarkConditional();
		pRequest->Finish(std::vector<uint8_t>(Body.begin(), Body.end()), Status);
		return pRequest;
	}

	std::shared_ptr<qm_skin_catalog::CLoadJob> Start(const std::shared_ptr<CTestCatalogRequest> &pRequest, const qm_skin_catalog::SSnapshot &Previous = {})
	{
		auto pJob = std::make_shared<qm_skin_catalog::CLoadJob>(m_Source, pRequest, Previous, m_CacheWrites.TryAcquire(m_Source.m_CachePath.c_str()));
		EXPECT_TRUE(m_Pool.TryAdd(pJob));
		return pJob;
	}

	static constexpr auto VALID = R"({"skins":[{"name":"cat","type":"normal","date":"2025-01-02","creator":"Alice"}]})";
};

TEST_F(SkinCatalogJob, FreshIdenticalAndNotModifiedRepliesShareOnlyValidatedEntries)
{
	auto pFirst = Start(Catalog(VALID));
	ASSERT_TRUE(WaitForJobFinished(*pFirst));
	ASSERT_TRUE(pFirst->Success());
	const auto First = pFirst->TakeSnapshot();
	ASSERT_EQ(First.m_pEntries->size(), 1u);
	EXPECT_EQ(First.m_pEntries->begin()->second.m_Name, "cat");
	for(const int Status : {200, 304})
	{
		auto pJob = Start(Catalog(Status == 304 ? "" : VALID, Status), First);
		ASSERT_TRUE(WaitForJobFinished(*pJob));
		ASSERT_TRUE(pJob->Success());
		EXPECT_EQ(pJob->TakeSnapshot().m_pEntries, First.m_pEntries);
	}
	qm_skin_catalog::SSnapshot Disk;
	ASSERT_TRUE(qm_skin_catalog::CLoadJob::ReadCache(*m_pStorage, m_Source, Disk));
	EXPECT_EQ(Disk.m_ContentHash, First.m_ContentHash);
}

TEST_F(SkinCatalogJob, RejectedRepliesAndRenameFailuresPreservePreviousCache)
{
	auto pFirst = Start(Catalog(VALID));
	ASSERT_TRUE(WaitForJobFinished(*pFirst));
	ASSERT_TRUE(pFirst->Success());
	const auto Previous = pFirst->TakeSnapshot();
	auto pFailedRename = Catalog(VALID);
	pFailedRename->m_FailRename = true;
	auto pCanceled = Catalog(VALID);
	pCanceled->Abort();
	for(const auto &pRequest : {Catalog("invalid"), Catalog(VALID, 404), pFailedRename, pCanceled})
	{
		auto pJob = Start(pRequest, Previous);
		ASSERT_TRUE(WaitForJobFinished(*pJob));
		EXPECT_FALSE(pJob->Success());
		EXPECT_EQ(pRequest->State(), EHttpState::ERROR);
		EXPECT_FALSE(m_CacheWrites.HasPending());
		qm_skin_catalog::SSnapshot Disk;
		ASSERT_TRUE(qm_skin_catalog::CLoadJob::ReadCache(*m_pStorage, m_Source, Disk));
		EXPECT_EQ(Disk.m_ContentHash, Previous.m_ContentHash);
	}
}

TEST_F(SkinCatalogJob, NotModifiedNeedsAValidatedSnapshot)
{
	auto pJob = Start(Catalog("", 304));
	ASSERT_TRUE(WaitForJobFinished(*pJob));
	EXPECT_FALSE(pJob->Success());
	EXPECT_FALSE(m_CacheWrites.HasPending());
}

TEST_F(SkinCatalogJob, RefreshCannotOvertakeACacheReplaceAlreadyInProgress)
{
	auto pRequest = Catalog(VALID);
	pRequest->m_pRenameBarrier = &m_Barrier;
	auto pJob = Start(pRequest);
	ASSERT_TRUE(m_Barrier.WaitUntilEntered());
	EXPECT_TRUE(pJob->Abort());
	EXPECT_FALSE(m_CacheWrites.TryAcquire(m_Source.m_CachePath.c_str()));
	m_Barrier.Release();
	ASSERT_TRUE(WaitForJobFinished(*pJob));
	EXPECT_FALSE(pJob->Success());
	EXPECT_FALSE(m_CacheWrites.HasPending());
	const char *pNewer = R"({"skins":[{"name":"dog","type":"normal","date":"2025-01-02","creator":"Bob"}]})";
	auto pReplacement = Start(Catalog(pNewer));
	ASSERT_TRUE(WaitForJobFinished(*pReplacement));
	ASSERT_TRUE(pReplacement->Success());
	qm_skin_catalog::SSnapshot Disk;
	ASSERT_TRUE(qm_skin_catalog::CLoadJob::ReadCache(*m_pStorage, m_Source, Disk));
	EXPECT_EQ(Disk.m_pEntries->begin()->second.m_Name, "dog");
}

TEST_F(SkinSourceJob, ValidCachePublishesPreparedTextures)
{
	WriteCache(Png());
	CTestSkinJob Job(m_pStorage.get());
	Job.Run();
	ASSERT_TRUE(Job.HasData());
	EXPECT_EQ(Job.m_Data.m_Info.m_pData, nullptr);
	EXPECT_EQ(PreparedRed(Job), 23);
	EXPECT_TRUE(Job.m_Data.m_pPreparedTextures->Available(0, 0));
	EXPECT_EQ(Job.m_Data.m_SourceWidth, 64u);
	EXPECT_EQ(Job.m_Data.m_SourceHeight, 32u);
}

TEST_F(SkinSourceJob, PreparationReplacesPreviousMetricsAndProducesBothTextureVariants)
{
	SQmSkinSourceData Data;
	const auto vPng = Png(67);
	ASSERT_TRUE(CImageLoader::LoadPng(vPng.data(), vPng.size(), "metrics", Data.m_Info));
	Data.m_Metrics.m_Body.m_Width = 70;
	Data.m_Metrics.m_Body.m_MaxWidth = 80;
	Data.m_Metrics.m_Body.m_OffsetX = -1;
	Data.m_Metrics.m_Feet.m_Height = 60;
	Data.m_Metrics.m_Feet.m_OffsetY = -1;
	Data.m_Metrics.m_Hand.m_Diameter = 1.f;
	ASSERT_TRUE(CSkins::PrepareSkinData("metrics", Data));
	EXPECT_EQ((int)Data.m_Metrics.m_Body.m_Width, 1);
	EXPECT_EQ((int)Data.m_Metrics.m_Body.m_MaxWidth, 24);
	EXPECT_EQ((int)Data.m_Metrics.m_Body.m_OffsetX, 0);
	EXPECT_EQ((int)Data.m_Metrics.m_Feet.m_Height, 1);
	EXPECT_EQ((int)Data.m_Metrics.m_Feet.m_OffsetY, 0);
	EXPECT_EQ(Data.m_Metrics.m_Hand.m_Diameter, 0.f);
	ASSERT_NE(Data.m_pPreparedTextures, nullptr);
	for(size_t Variant = 0; Variant < 2; ++Variant)
		for(size_t Index = 0; Index < 12; ++Index)
			ASSERT_TRUE(Data.m_pPreparedTextures->Available(Variant, Index));
	const auto &Original = Data.m_pPreparedTextures->Image(0, 0);
	const auto &Colorable = Data.m_pPreparedTextures->Image(1, 0);
	EXPECT_EQ(Original.m_pData[0], 67);
	EXPECT_EQ(Original.m_pData[1], 0);
	EXPECT_EQ(Original.m_pData[3], 255);
	EXPECT_EQ(Colorable.m_pData[0], 192);
	EXPECT_EQ(Colorable.m_pData[1], 192);
	EXPECT_EQ(Colorable.m_pData[2], 192);
	EXPECT_EQ(Colorable.m_pData[3], 255);
	EXPECT_EQ(Data.m_Info.m_pData, nullptr);
	EXPECT_EQ(Data.m_InfoGrayscale.m_pData, nullptr);
}

namespace
{
	class CSkinTextureGraphics final : public CIconBenchmarkGraphics
	{
	public:
		std::vector<int> m_vReleases;
		int m_Fallbacks = 0;
		int m_FailAt = -1;
		bool m_Refuse = false;
		int m_OwnedAttempts = 0;
		bool TryLoadTextureRawMoveOwned(CImageInfo &Image, int Flags, const char *pName, SGraphicsUploadRelease &Release, CTextureHandle &Texture) override
		{
			++m_OwnedAttempts;
			return !m_Refuse && CIconBenchmarkGraphics::TryLoadTextureRawMoveOwned(Image, Flags, pName, Release, Texture);
		}

		CTextureHandle LoadTextureRawMove(CImageInfo &Image, int Flags, const char *pName) override
		{
			if(m_FailAt == static_cast<int>(m_Uploads))
			{
				Image.Free();
				return {};
			}
			return CIconBenchmarkGraphics::LoadTextureRawMove(Image, Flags, pName);
		}
		CTextureHandle LoadSpriteTexture(const CImageInfo &Source, const std::optional<CImageInfo> &, const CDataSprite *) override
		{
			EXPECT_NE(Source.m_pData, nullptr);
			++m_Fallbacks;
			return CreateTextureHandle(m_NextId++);
		}
		void UnloadTexture(CTextureHandle *pTexture) override
		{
			EXPECT_TRUE(pTexture->IsValid());
			m_vReleases.push_back(pTexture->Id());
			pTexture->Invalidate();
		}
	};

	class CSkinTexturePlanTest : public ::testing::Test
	{
	protected:
		CDataSpriteset m_Set{};
		std::array<CDataSprite, SPRITE_TEE_EYE_SURPRISE + 1> m_aSprites{};
		std::array<unsigned char, 24 * 2 * 4> m_aOriginal{};
		std::array<unsigned char, 24 * 2 * 4> m_aColorable{};
		CImageInfo m_Original;
		CImageInfo m_Colorable;
		CSkinTextureGraphics m_Graphics;
		CSkin m_Skin{"test"};

		void SetUp() override
		{
			m_Set.m_Gridx = 12;
			m_Set.m_Gridy = 1;
			for(int i = 0; i < 12; ++i)
			{
				auto &Sprite = m_aSprites[CQmPreparedSkinTextures::SpriteId(i)];
				Sprite.m_pSet = &m_Set;
				Sprite.m_pName = "prepared";
				Sprite.m_X = i;
				Sprite.m_W = Sprite.m_H = 1;
			}
			for(auto *pImage : {&m_Original, &m_Colorable})
			{
				pImage->m_Width = 24;
				pImage->m_Height = 2;
				pImage->m_Format = CImageInfo::FORMAT_RGBA;
			}
			m_Original.m_pData = m_aOriginal.data();
			m_Colorable.m_pData = m_aColorable.data();
		}
	};

	TEST_F(CSkinTexturePlanTest, OnlyByteIdenticalSpritesShareIncludingTransparentRgb)
	{
		// 中心采样相同，非中心透明像素的 RGB 和不同变体的 alpha 都必须保留。
		m_aOriginal[2 * 4] = 67;
		m_aOriginal[4 * 4] = 67;
		m_aColorable[(24 + 10) * 4 + 3] = 32;
		auto pPrepared = QmPrepareSkinTextures(m_Original, m_Colorable, m_aSprites.data());
		ASSERT_EQ(pPrepared->UploadCount(), 3);
		EXPECT_EQ(&pPrepared->Image(0, 0), &pPrepared->Image(1, 0));
		EXPECT_EQ(&pPrepared->Image(0, 1), &pPrepared->Image(0, 2));
		EXPECT_EQ(pPrepared->Image(0, 2).m_pData[0], 67);
		EXPECT_EQ(pPrepared->Image(1, 5).m_pData[2 * 4 + 3], 32);

		size_t Slot = 0;
		for(int Remaining = 3; Remaining > 0; --Remaining)
		{
			EXPECT_EQ(pPrepared->UploadCount(Slot), Remaining);
			size_t Bytes = 0;
			ASSERT_TRUE(pPrepared->UploadNext(m_Graphics, m_Skin, Slot, m_Original, m_Colorable, m_aSprites.data(), &Bytes));
			EXPECT_EQ(Bytes, 16u);
		}
		EXPECT_EQ(Slot, CSkin::NUM_TEXTURE_SLOTS);
		EXPECT_FALSE(pPrepared->UploadNext(m_Graphics, m_Skin, Slot, m_Original, m_Colorable, m_aSprites.data()));
		EXPECT_EQ(m_Graphics.m_Uploads, 3u);
		EXPECT_EQ(m_Graphics.m_UploadBytes, 48u);
		EXPECT_EQ(m_Skin.m_OriginalSkin.m_Body.Id(), m_Skin.m_ColorableSkin.m_Body.Id());
		EXPECT_NE(m_Skin.m_OriginalSkin.m_Body.Id(), m_Skin.m_OriginalSkin.m_BodyOutline.Id());
		EXPECT_EQ(m_Skin.m_OriginalSkin.m_Feet.Id(), m_Skin.m_OriginalSkin.m_BodyOutline.Id());
		EXPECT_NE(m_Skin.m_OriginalSkin.m_HandsOutline.Id(), m_Skin.m_ColorableSkin.m_HandsOutline.Id());
		for(const auto &Eye : m_Skin.m_ColorableSkin.m_aEyes)
			EXPECT_EQ(Eye.Id(), m_Skin.m_OriginalSkin.m_Body.Id());
		pPrepared.reset();
		m_Skin.UnloadTextures(&m_Graphics);
		m_Skin.UnloadTextures(&m_Graphics);
		EXPECT_EQ(m_Graphics.m_vReleases, (std::vector<int>{1, 2, 3}));
		EXPECT_FALSE(m_Skin.m_ColorableSkin.m_aEyes[5].IsValid());
	}

	TEST_F(CSkinTexturePlanTest, ConsumedFailureReleasesPartialOwnerAndAllowsReplacement)
	{
		m_aColorable[0] = 22;
		auto pPrepared = QmPrepareSkinTextures(m_Original, m_Colorable, m_aSprites.data());
		m_Graphics.m_FailAt = 1;
		size_t Slot = 0;
		ASSERT_TRUE(pPrepared->UploadNext(m_Graphics, m_Skin, Slot, m_Original, m_Colorable, m_aSprites.data()));
		EXPECT_EQ(Slot, CSkin::SPRITES_PER_VARIANT);
		EXPECT_TRUE(m_Skin.m_OriginalSkin.m_aEyes[5].IsValid());
		EXPECT_FALSE(pPrepared->UploadNext(m_Graphics, m_Skin, Slot, m_Original, m_Colorable, m_aSprites.data()));
		m_Skin.UnloadTextures(&m_Graphics);
		EXPECT_EQ(m_Graphics.m_vReleases, (std::vector<int>{1}));
		EXPECT_FALSE(m_Skin.m_OriginalSkin.m_aEyes[5].IsValid());

		m_Graphics.m_FailAt = -1;
		m_aOriginal[2 * 4] = 77;
		pPrepared = QmPrepareSkinTextures(m_Original, m_Colorable, m_aSprites.data());
		Slot = 0;
		for(int i = 0; i < pPrepared->UploadCount(); ++i)
			ASSERT_TRUE(pPrepared->UploadNext(m_Graphics, m_Skin, Slot, m_Original, m_Colorable, m_aSprites.data()));
		ASSERT_EQ(Slot, CSkin::NUM_TEXTURE_SLOTS);
		m_Skin.UnloadTextures(&m_Graphics);
		EXPECT_EQ(m_Graphics.m_vReleases, (std::vector<int>{1, 2, 3, 4}));
	}

	TEST_F(CSkinTexturePlanTest, RejectedOwnedUploadResumesTheSameSlotWithoutRepeatingItsAliases)
	{
		m_aColorable[0] = 81;
		auto Prepared = QmPrepareSkinTextures(m_Original, m_Colorable, m_aSprites.data());
		size_t Slot = 0;
		const auto Next = [&] {
			return Prepared->UploadNext(m_Graphics, m_Skin, Slot, m_Original, m_Colorable, m_aSprites.data(), nullptr, true);
		};
		ASSERT_TRUE(Next());
		ASSERT_EQ(Slot, CSkin::SPRITES_PER_VARIANT);
		const int Original = m_Skin.m_OriginalSkin.m_Body.Id();
		const auto *pPixels = Prepared->Image(1, 0).m_pData;
		ASSERT_NE(pPixels, nullptr);
		m_Graphics.m_Refuse = true;
		EXPECT_FALSE(Next());
		EXPECT_TRUE(Prepared->Deferred());
		EXPECT_EQ(Prepared->Image(1, 0).m_pData, pPixels);
		EXPECT_EQ(Slot, CSkin::SPRITES_PER_VARIANT);
		m_Graphics.m_Refuse = false;
		ASSERT_TRUE(Next());
		EXPECT_FALSE(Prepared->Deferred());
		EXPECT_EQ(Slot, CSkin::NUM_TEXTURE_SLOTS);
		EXPECT_EQ(m_Skin.m_OriginalSkin.m_Body.Id(), Original);
		EXPECT_EQ(m_Graphics.m_Uploads, 2u);
		m_Skin.UnloadTextures(&m_Graphics);
		EXPECT_EQ(m_Graphics.m_vReleases, (std::vector<int>{1, 2}));
	}

	TEST_F(CSkinTexturePlanTest, BackendWithoutOwnershipTransferFallsBackOncePerSkin)
	{
		m_aColorable[0] = 91;
		auto Prepared = QmPrepareSkinTextures(m_Original, m_Colorable, m_aSprites.data());
		size_t Slot = 0;
		m_Graphics.m_Refuse = true;
		for(int Attempt = 0; Attempt < 4; ++Attempt)
			EXPECT_EQ(Prepared->UploadNext(m_Graphics, m_Skin, Slot, m_Original, m_Colorable, m_aSprites.data(), nullptr, true), Attempt >= 2);
		EXPECT_EQ(m_Graphics.m_OwnedAttempts, 3);
		EXPECT_EQ(m_Graphics.m_Uploads, 2u);
		EXPECT_EQ(Slot, CSkin::NUM_TEXTURE_SLOTS);
		EXPECT_FALSE(Prepared->Deferred());
		m_Skin.UnloadTextures(&m_Graphics);
	}

	TEST_F(CSkinTexturePlanTest, PartialAvatarReuseMatchesIndependentSamplingForEveryChannel)
	{
		m_aColorable[0] = 120;
		m_aColorable[3] = 128;
		m_aColorable[4 * 2 + 1] = m_aOriginal[4 * 2 + 1] = 51;
		m_aColorable[4 * 2 + 3] = m_aOriginal[4 * 2 + 3] = 200;
		auto Prepared = QmPrepareSkinTextures(m_Original, m_Colorable, m_aSprites.data());
		ASSERT_FALSE(Prepared->VariantsShare(0));
		ASSERT_TRUE(Prepared->VariantsShare(1));
		const auto Original = QmPrepareSkinChatAvatar(m_Original, m_aSprites.data());
		const auto Mixed = QmPrepareSkinChatAvatar(m_Colorable, m_aSprites.data(), Prepared.get(), Original.get());
		const auto Independent = QmPrepareSkinChatAvatar(m_Colorable, m_aSprites.data());
		for(const auto Index : {QmChatAvatar::BODY, QmChatAvatar::BODY_OUTLINE, QmChatAvatar::FEET, QmChatAvatar::FEET_OUTLINE, QmChatAvatar::EYES})
			EXPECT_EQ(Mixed->m_aSprites[Index].m_vRgba, Independent->m_aSprites[Index].m_vRgba);
		EXPECT_NE(Mixed->m_aSprites[QmChatAvatar::BODY].m_vRgba, Original->m_aSprites[QmChatAvatar::BODY].m_vRgba);
	}

	TEST_F(CSkinTexturePlanTest, MissingSpritesAlwaysUseTheOriginalFallbackForEachVariant)
	{
		m_aSprites[SPRITE_TEE_EYE_SURPRISE].m_X = 12;
		auto pPrepared = QmPrepareSkinTextures(m_Original, m_Colorable, m_aSprites.data());
		ASSERT_EQ(pPrepared->UploadCount(), 3);
		size_t Slot = 0;
		for(int i = 0; i < pPrepared->UploadCount(); ++i)
			ASSERT_TRUE(pPrepared->UploadNext(m_Graphics, m_Skin, Slot, m_Original, m_Colorable, m_aSprites.data()));
		EXPECT_EQ(Slot, CSkin::NUM_TEXTURE_SLOTS);
		EXPECT_EQ(m_Graphics.m_Fallbacks, 2);
		EXPECT_EQ(m_Graphics.m_Uploads, 1u);
		m_Skin.UnloadTextures(&m_Graphics);
		EXPECT_EQ(m_Graphics.m_vReleases, (std::vector<int>{1, 2, 3}));
	}
} // namespace

TEST_F(SkinSourceJob, CompletedDecodeRetainsTheUploadCursorUntilPublicationOrDiscard)
{
	WriteCache(Png(67));
	for(bool Complete : {false, true})
	{
		auto pJob = std::make_shared<CTestSkinJob>(m_pStorage.get());
		ASSERT_TRUE(m_Pool.TryAdd(pJob));
		ASSERT_TRUE(WaitForJobFinished(*pJob));
		ASSERT_TRUE(pJob->HasData());
		CSkinTextureGraphics Graphics;
		CSkin Skin("test");
		const int Uploads = pJob->m_Data.m_pPreparedTextures->UploadCount();
		ASSERT_GT(Uploads, 1);
		ASSERT_LT(Uploads, CSkin::NUM_TEXTURE_SLOTS);
		const int Accepted = Complete ? Uploads : 1;
		for(int i = 0; i < Accepted; ++i)
		{
			const size_t Previous = pJob->m_Data.m_UploadSlot;
			ASSERT_TRUE(pJob->m_Data.UploadNext(Graphics, Skin));
			EXPECT_GT(pJob->m_Data.m_UploadSlot, Previous);
			EXPECT_EQ(pJob->m_Data.m_pPreparedTextures->UploadCount(pJob->m_Data.m_UploadSlot), Uploads - i - 1);
		}
		EXPECT_EQ(pJob->m_Data.m_UploadSlot == CSkin::NUM_TEXTURE_SLOTS, Complete);
		pJob.reset();
		EXPECT_TRUE(Skin.m_OriginalSkin.m_Body.IsValid());
		Skin.UnloadTextures(&Graphics);
		EXPECT_EQ(Graphics.m_vReleases.size(), static_cast<size_t>(Accepted));
	}
}

TEST_F(SkinSourceJob, ColorableAvatarSharesOnlyUnchangedSources)
{
	for(const uint8_t Red : {0, 67})
	{
		SQmSkinSourceData Data;
		const auto vPng = Png(Red);
		ASSERT_TRUE(CImageLoader::LoadPng(vPng.data(), vPng.size(), "avatar", Data.m_Info));
		ASSERT_TRUE(CSkins::PrepareSkinData("avatar", Data));
		ASSERT_NE(Data.m_PreparedVisuals.m_pOriginalAvatar, nullptr);
		ASSERT_NE(Data.m_PreparedVisuals.m_pColorableAvatar, nullptr);
		EXPECT_EQ(Data.m_PreparedVisuals.m_pOriginalAvatar == Data.m_PreparedVisuals.m_pColorableAvatar, Red == 0);
	}
}

TEST_F(SkinSourceJob, CancelledPreparationLeavesInputAndDoesNotExtractNextVariant)
{
	SQmSkinSourceData Data;
	const auto vPng = Png(67);
	ASSERT_TRUE(CImageLoader::LoadPng(vPng.data(), vPng.size(), "cancel", Data.m_Info));
	const auto *pOriginal = Data.m_Info.m_pData;
	CTestSkinJob Job(m_pStorage.get());
	CQmPreparedSkinTextures Textures;
	ASSERT_TRUE(Textures.PrepareVariant(0, Data.m_Info, g_pData->m_aSprites, &Job));
	ASSERT_TRUE(Job.Abort());
	EXPECT_FALSE(Textures.PrepareVariant(1, Data.m_Info, g_pData->m_aSprites, &Job));
	EXPECT_TRUE(Textures.Available(0, 0));
	EXPECT_FALSE(Textures.Available(1, 0));
	EXPECT_FALSE(CSkins::PrepareSkinData("cancel", Data, &Job));
	EXPECT_EQ(Data.m_pPreparedTextures, nullptr);
	EXPECT_EQ(Data.m_Info.m_pData, pOriginal);
}

TEST_F(SkinSourceJob, LocalCacheLargerThanHttpLimitStillLoadsWithoutAComparisonDigest)
{
	auto Bytes = Png(31);
	Bytes.resize(CQmSkinDownloadSession::MAX_RESPONSE_SIZE + 1, 0);
	WriteCache(Bytes);
	CTestSkinJob Job(m_pStorage.get());
	Job.Run();
	ASSERT_TRUE(Job.HasData());
	EXPECT_EQ(PreparedRed(Job), 31);
	EXPECT_FALSE(Job.CacheDigest().has_value());
}

TEST_F(SkinSourceJob, MissingCacheProducesNoData)
{
	CTestSkinJob Job(m_pStorage.get());
	Job.Run();
	EXPECT_FALSE(Job.HasData());
	EXPECT_EQ(Job.m_Data.m_Info.m_pData, nullptr);
}

TEST_F(SkinSourceJob, CorruptCacheProducesNoData)
{
	WriteCache({'b', 'a', 'd'});
	CTestSkinJob Job(m_pStorage.get());
	Job.Run();
	EXPECT_FALSE(Job.HasData());
	EXPECT_EQ(Job.m_Data.m_Info.m_pData, nullptr);
}

TEST_F(SkinSourceJob, CacheRejectedByPreparationProducesNoData)
{
	WriteCache(Png(23, 32));
	CTestSkinJob Job(m_pStorage.get());
	Job.Run();
	EXPECT_FALSE(Job.HasData());
	EXPECT_FALSE(Job.CacheDigest().has_value());
	EXPECT_EQ(Job.m_Data.m_Info.m_pData, nullptr);
}

TEST_F(SkinSourceJob, LoadedCacheCarriesFileTimestampUntilUpload)
{
	WriteCache(Png(23));
	time_t Created = 0, Modified = 0;
	ASSERT_TRUE(m_pStorage->RetrieveTimes("downloadedskins/test skin.png", IStorage::TYPE_SAVE, &Created, &Modified));
	CTestSkinJob Job(m_pStorage.get());
	Job.Run();
	WriteCache(Png(45));
	ASSERT_TRUE(Job.HasData());
	ASSERT_TRUE(Job.m_Data.m_LastModified.has_value());
	EXPECT_EQ(Job.m_Data.m_LastModified.value(), Modified);
	EXPECT_EQ(Job.m_Data.m_Info.m_pData, nullptr);
	EXPECT_EQ(PreparedRed(Job), 23);
	EXPECT_EQ(CacheRed(), 45);
}

TEST_F(SkinSourceJob, SourceTimestampSupportsAllStoragePathsAndClearsMissingFiles)
{
	WriteCache(Png());
	time_t Created = 0, Modified = 0;
	ASSERT_TRUE(m_pStorage->RetrieveTimes("downloadedskins/test skin.png", IStorage::TYPE_SAVE, &Created, &Modified));
	SQmSkinSourceData Data;
	Data.ReadLastModified(m_pStorage.get(), "downloadedskins/test skin.png", IStorage::TYPE_ALL);
	ASSERT_TRUE(Data.m_LastModified.has_value());
	EXPECT_EQ(Data.m_LastModified.value(), Modified);
	Data.ReadLastModified(m_pStorage.get(), "downloadedskins/missing.png", IStorage::TYPE_ALL);
	EXPECT_FALSE(Data.m_LastModified.has_value());
}

TEST_F(SkinSourceJob, CompletedResponseDecodesWithoutReplacingCache)
{
	WriteCache(Png(23));
	auto pResponse = Response(Png(45));
	CTestSkinJob Job(m_pStorage.get(), pResponse);
	Job.Run();
	ASSERT_TRUE(Job.HasData());
	EXPECT_EQ(PreparedRed(Job), 45);
	EXPECT_EQ(pResponse->State(), EHttpState::DONE);
	EXPECT_FALSE(Job.m_Data.m_LastModified.has_value());
	EXPECT_EQ(CacheRed(), 23);
	pResponse->OnValidation(false);
}

TEST_F(SkinSourceJob, ResponseBufferRemainsAliveAfterCallerReleasesRequest)
{
	auto pResponse = Response(Png(67));
	std::weak_ptr<IHttpRequest> WeakResponse = pResponse;
	{
		CTestSkinJob Job(m_pStorage.get(), pResponse);
		pResponse->OnValidation(false);
		pResponse.reset();
		EXPECT_FALSE(WeakResponse.expired());
		Job.Run();
		ASSERT_TRUE(Job.HasData());
		EXPECT_EQ(PreparedRed(Job), 67);
		EXPECT_TRUE(WeakResponse.expired());
	}
}

TEST_F(SkinSourceJob, RunningResponseDoesNotWaitOrReadCache)
{
	WriteCache(Png());
	auto pResponse = std::make_shared<CTestSkinRequest>(m_pStorage.get());
	CTestSkinJob Job(m_pStorage.get(), pResponse);
	Job.Run();
	EXPECT_FALSE(Job.HasData());
	EXPECT_EQ(pResponse->State(), EHttpState::RUNNING);
	EXPECT_FALSE(pResponse->IsAbortRequested());
}

TEST_F(SkinSourceJob, NonSuccessfulResponseDoesNotDecodeOrReadCache)
{
	WriteCache(Png());
	auto pResponse = Response(Png(45), 404);
	CTestSkinJob Job(m_pStorage.get(), pResponse);
	Job.Run();
	EXPECT_FALSE(Job.HasData());
	EXPECT_EQ(Job.m_Data.m_Info.m_pData, nullptr);
	EXPECT_EQ(CacheRed(), 23);
	pResponse->OnValidation(false);
}

TEST_F(SkinSourceJob, EmptyResponseProducesNoData)
{
	auto pResponse = Response({});
	CTestSkinJob Job(m_pStorage.get(), pResponse);
	Job.Run();
	EXPECT_FALSE(Job.HasData());
	pResponse->OnValidation(false);
}

TEST_F(SkinSourceJob, CancelledCacheJobDoesNotReadPixels)
{
	WriteCache(Png());
	CTestSkinJob Job(m_pStorage.get());
	ASSERT_TRUE(Job.Abort());
	Job.Run();
	EXPECT_FALSE(Job.HasData());
	EXPECT_EQ(Job.m_Data.m_Info.m_pData, nullptr);
}

TEST_F(SkinSourceJob, CancelledResponseJobLeavesValidationToSession)
{
	WriteCache(Png());
	auto pResponse = Response(Png(45));
	CTestSkinJob Job(m_pStorage.get(), pResponse);
	ASSERT_TRUE(Job.Abort());
	Job.Run();
	EXPECT_FALSE(Job.HasData());
	EXPECT_EQ(pResponse->State(), EHttpState::DONE);
	EXPECT_FALSE(pResponse->IsAbortRequested());
	EXPECT_EQ(CacheRed(), 23);
	pResponse->OnValidation(false);
}

TEST_F(SkinSourceJob, GraphicsResetAfterCacheUploadReopensPixelsWithoutWaitingForHttp)
{
	WriteCache(Png(67));
	auto pSession = Session();
	EXPECT_TRUE(pSession->CanContinueWithoutPublishedSkin());
	ASSERT_TRUE(PollUntil(*pSession, EResult::READY));
	EXPECT_TRUE(pSession->CanContinueWithoutPublishedSkin());
	ASSERT_EQ(m_Http.m_vRequests.size(), 1u);
	// 模拟首次上传完成，设备重建后容器已无可复用的 CPU 像素。
	ASSERT_NE(pSession->TakeReadyJob(), nullptr);
	ASSERT_EQ(pSession->Poll(), EResult::WAITING);
	ASSERT_FALSE(pSession->CanContinueWithoutPublishedSkin());
	pSession.reset();
	EXPECT_TRUE(m_Http.m_vRequests[0]->IsAbortRequested());
	EXPECT_EQ(CacheRed(), 67);

	auto pReload = Session();
	ASSERT_TRUE(PollUntil(*pReload, EResult::READY));
	auto pReady = std::static_pointer_cast<CQmSkinSourceJob>(pReload->TakeReadyJob());
	ASSERT_NE(pReady, nullptr);
	ASSERT_TRUE(pReady->HasData());
	EXPECT_EQ(PreparedRed(*pReady), 67);
	ASSERT_EQ(m_Http.m_vRequests.size(), 2u);
	EXPECT_FALSE(m_Http.m_vRequests[1]->Done());
}

TEST_F(SkinSourceJob, SessionDownloadsWhenRealCacheJobHasNoData)
{
	auto pSession = Session();
	ASSERT_TRUE(WaitForRequest(*pSession));
	EXPECT_TRUE(pSession->CanContinueWithoutPublishedSkin());
	m_Http.m_vRequests[0]->Finish(Png(45));
	ASSERT_TRUE(PollUntil(*pSession, EResult::READY));
	EXPECT_TRUE(pSession->CanContinueWithoutPublishedSkin());
	auto pReady = std::static_pointer_cast<CQmSkinSourceJob>(pSession->TakeReadyJob());
	ASSERT_NE(pReady, nullptr);
	EXPECT_FALSE(pSession->CanContinueWithoutPublishedSkin());
	ASSERT_TRUE(pReady->HasData());
	EXPECT_EQ(PreparedRed(*pReady), 45);
	EXPECT_EQ(CacheRed(), 45);
	EXPECT_EQ(pSession->Poll(), EResult::DONE);
}

TEST_F(SkinSourceJob, SessionReplacesCacheOnlyAfterRealResponsePreparation)
{
	WriteCache(Png(23));
	auto pSession = Session(&m_Barrier);
	ASSERT_TRUE(PollUntil(*pSession, EResult::READY));
	auto pCache = std::static_pointer_cast<CQmSkinSourceJob>(pSession->TakeReadyJob());
	ASSERT_NE(pCache, nullptr);
	EXPECT_EQ(PreparedRed(*pCache), 23);
	m_Http.m_vRequests[0]->Finish(Png(111));
	EXPECT_EQ(pSession->Poll(), EResult::WAITING);
	ASSERT_TRUE(m_Barrier.WaitUntilEntered());
	EXPECT_EQ(CacheRed(), 23);
	m_Barrier.Release();
	ASSERT_TRUE(PollUntil(*pSession, EResult::READY));
	auto pReady = std::static_pointer_cast<CQmSkinSourceJob>(pSession->TakeReadyJob());
	ASSERT_NE(pReady, nullptr);
	EXPECT_EQ(PreparedRed(*pReady), 111);
	EXPECT_EQ(CacheRed(), 111);
	EXPECT_EQ(PreparedRed(*pCache), 23);
}

TEST_F(SkinSourceJob, IdenticalResponseCommitsFileWithoutPreparingAnotherUpload)
{
	const auto vPng = Png(67);
	WriteCache(vPng);
	auto pSession = Session();
	ASSERT_TRUE(PollUntil(*pSession, EResult::READY));
	auto pCache = pSession->TakeReadyJob();
	ASSERT_NE(pCache, nullptr);
	ASSERT_TRUE(pCache->HasData());
	ASSERT_EQ(m_Http.m_vRequests.size(), 1u);

	auto pLock = m_CacheWrites.TryAcquire("downloadedskins/test skin.png");
	ASSERT_NE(pLock, nullptr);
	m_Http.m_vRequests[0]->Finish(vPng);
	EXPECT_EQ(pSession->Poll(), EResult::WAITING);
	EXPECT_EQ(pSession->Poll(), EResult::WAITING);
	EXPECT_EQ(m_pDecodedJob, nullptr);
	EXPECT_FALSE(pSession->DownloadedSource().has_value());
	EXPECT_EQ(pSession->TakeReadyJob(), nullptr);
	WriteCache(Png(12));
	pLock.reset();

	ASSERT_TRUE(PollUntil(*pSession, EResult::UNCHANGED));
	EXPECT_FALSE(pSession->CanContinueWithoutPublishedSkin());
	EXPECT_EQ(m_pDecodedJob, nullptr);
	EXPECT_EQ(pSession->TakeReadyJob(), nullptr);
	EXPECT_EQ(pSession->DownloadedSource(), ESkinSource::OFFICIAL);
	EXPECT_EQ(pSession->DownloadedUrl(), "https://skins.test/test%20skin.png");
	time_t Created = 0, Modified = 0;
	ASSERT_TRUE(m_pStorage->RetrieveTimes("downloadedskins/test skin.png", IStorage::TYPE_SAVE, &Created, &Modified));
	EXPECT_EQ(pSession->DownloadedModified(), Modified);
	EXPECT_EQ(CacheRed(), 67);
	EXPECT_EQ(m_Http.m_vRequests[0]->State(), EHttpState::DONE);
	EXPECT_FALSE(m_CacheWrites.HasPending());
	EXPECT_EQ(pSession->Poll(), EResult::DONE);
}

TEST_F(SkinSourceJob, SamePngRejectedByCachePreparationStillRequiresResponseValidation)
{
	const auto vPng = Png(67, 32);
	WriteCache(vPng);
	auto pSession = Session();
	ASSERT_TRUE(WaitForRequest(*pSession));
	m_Http.m_vRequests[0]->Finish(vPng);
	ASSERT_TRUE(PollUntil(*pSession, EResult::ERROR));
	ASSERT_NE(m_pDecodedJob, nullptr);
	EXPECT_FALSE(m_pDecodedJob->HasData());
	EXPECT_EQ(m_Http.m_vRequests[0]->State(), EHttpState::ERROR);
	EXPECT_FALSE(pSession->DownloadedSource().has_value());
	EXPECT_EQ(pSession->TakeReadyJob(), nullptr);
}

TEST_F(SkinSourceJob, CancellingIdenticalResponseWaitingForPathDoesNotReplaceNewerFile)
{
	const auto vPng = Png(67);
	WriteCache(vPng);
	auto pSession = Session();
	ASSERT_TRUE(PollUntil(*pSession, EResult::READY));
	ASSERT_NE(pSession->TakeReadyJob(), nullptr);
	auto pLock = m_CacheWrites.TryAcquire("downloadedskins/test skin.png");
	ASSERT_NE(pLock, nullptr);
	WriteCache(Png(91));
	m_Http.m_vRequests[0]->Finish(vPng);
	EXPECT_EQ(pSession->Poll(), EResult::WAITING);
	pSession->Cancel();
	pLock.reset();
	EXPECT_EQ(pSession->Poll(), EResult::DONE);
	EXPECT_EQ(m_pDecodedJob, nullptr);
	EXPECT_EQ(CacheRed(), 91);
	EXPECT_EQ(m_Http.m_vRequests[0]->State(), EHttpState::ERROR);
	EXPECT_FALSE(pSession->DownloadedSource().has_value());
	EXPECT_FALSE(m_CacheWrites.HasPending());
}

TEST_F(SkinSourceJob, InvalidResponsePreservesPublishedCache)
{
	WriteCache(Png(23));
	auto pSession = Session();
	ASSERT_TRUE(PollUntil(*pSession, EResult::READY));
	auto pCache = pSession->TakeReadyJob();
	m_Http.m_vRequests[0]->Finish({'b', 'a', 'd'});
	ASSERT_TRUE(PollUntil(*pSession, EResult::DONE));
	EXPECT_TRUE(pCache->HasData());
	EXPECT_FALSE(m_pDecodedJob->HasData());
	EXPECT_EQ(m_pDecodedJob->m_Data.m_Info.m_pData, nullptr);
	EXPECT_EQ(CacheRed(), 23);
	EXPECT_EQ(m_Http.m_vRequests[0]->State(), EHttpState::ERROR);
	EXPECT_EQ(pSession->TakeReadyJob(), nullptr);
}

TEST_F(SkinSourceJob, PreparationFailureDoesNotPromoteDownloadedImage)
{
	WriteCache(Png(23));
	auto pSession = Session();
	ASSERT_TRUE(PollUntil(*pSession, EResult::READY));
	pSession->TakeReadyJob();
	m_Http.m_vRequests[0]->Finish(Png(45, 32));
	ASSERT_TRUE(PollUntil(*pSession, EResult::DONE));
	EXPECT_FALSE(m_pDecodedJob->HasData());
	EXPECT_EQ(m_pDecodedJob->m_Data.m_Info.m_pData, nullptr);
	EXPECT_EQ(CacheRed(), 23);
	EXPECT_EQ(pSession->TakeReadyJob(), nullptr);
}

TEST_F(SkinSourceJob, CancelDuringPreparationRejectsResponseAndNeverDeliversPixels)
{
	WriteCache(Png(23));
	auto pSession = Session(&m_Barrier);
	ASSERT_TRUE(PollUntil(*pSession, EResult::READY));
	auto pCache = pSession->TakeReadyJob();
	m_Http.m_vRequests[0]->Finish(Png(45));
	EXPECT_EQ(pSession->Poll(), EResult::WAITING);
	ASSERT_TRUE(m_Barrier.WaitUntilEntered());
	pSession->Cancel();
	// Cancel 调用真实 OnValidation(false)，请求状态变化时 CPU job 仍停在 prepare 内。
	EXPECT_EQ(m_Http.m_vRequests[0]->State(), EHttpState::ERROR);
	EXPECT_EQ(m_pDecodedJob->State(), IJob::STATE_ABORTED);
	StopPool();
	EXPECT_FALSE(m_pDecodedJob->HasData());
	EXPECT_EQ(m_pDecodedJob->m_Data.m_Info.m_pData, nullptr);
	EXPECT_TRUE(pCache->HasData());
	EXPECT_EQ(CacheRed(), 23);
	EXPECT_EQ(pSession->Poll(), EResult::DONE);
	EXPECT_EQ(pSession->TakeReadyJob(), nullptr);
	pSession->Cancel();
}

TEST_F(SkinSourceJob, DecodedPixelsWithoutPreparedTexturesAreNotReady)
{
	WriteCache(Png());
	CTestSkinJob Job(m_pStorage.get(), nullptr, nullptr,
		[](const char *, SQmSkinSourceData &, const IJob *) { return true; });
	Job.Run();
	ASSERT_NE(Job.m_Data.m_Info.m_pData, nullptr);
	EXPECT_FALSE(Job.HasData());
}

TEST_F(SkinSourceJob, CancelDuringCachePreparationDoesNotPublishPixels)
{
	WriteCache(Png());
	auto pJob = std::make_shared<CTestSkinJob>(m_pStorage.get(), nullptr, &m_Barrier);
	m_Pool.Add(pJob);
	ASSERT_TRUE(m_Barrier.WaitUntilEntered());
	EXPECT_TRUE(pJob->Abort());
	StopPool();
	EXPECT_FALSE(pJob->HasData());
	EXPECT_FALSE(pJob->CacheDigest().has_value());
	EXPECT_EQ(pJob->m_Data.m_Info.m_pData, nullptr);
	EXPECT_EQ(CacheRed(), 23);
}

TEST_F(SkinSourceJob, CacheWithoutRemoteComparisonStreamsTheSamePixelsAndTimestamp)
{
	WriteCache(Png(76));
	auto pLocal = std::make_shared<CQmSkinDownloadJob>(m_pStorage.get(), "test skin", PrepareTestSkin, nullptr, IJob::EPriority::NORMAL, false);
	ASSERT_TRUE(m_Pool.TryAdd(pLocal));
	ASSERT_TRUE(WaitForJobDone(*pLocal));
	ASSERT_TRUE(pLocal->HasData());
	EXPECT_FALSE(pLocal->CacheDigest().has_value());
	EXPECT_EQ(PreparedRed(*pLocal), 76);
	CTestSkinJob Compared(m_pStorage.get());
	Compared.Run();
	ASSERT_TRUE(Compared.HasData());
	EXPECT_TRUE(Compared.CacheDigest().has_value());
	EXPECT_EQ(Compared.CacheModified(), pLocal->CacheModified());
	for(size_t Variant = 0; Variant < 2; ++Variant)
		for(size_t Index = 0; Index < CSkin::SPRITES_PER_VARIANT; ++Index)
			EXPECT_TRUE(Compared.m_Data.m_pPreparedTextures->Image(Variant, Index).DataEquals(pLocal->m_Data.m_pPreparedTextures->Image(Variant, Index)));
}

TEST_F(SkinSourceJob, CombinedSkinPreparationUsesOriginalBloodAndLowestTiedBrightness)
{
	COwnedImage Source;
	ASSERT_TRUE(Source.AllocateRgba(64, 32));
	std::memset(Source.Image().m_pData, 0, Source.Image().DataSize());
	constexpr std::array<uint8_t, 16> aBody{255, 0, 0, 255, 0, 255, 0, 129, 0, 255, 0, 128, 0, 0, 255, 0};
	std::memcpy(Source.Image().m_pData, aBody.data(), aBody.size());
	SQmSkinSourceData Data;
	Data.m_Info = std::move(Source.Image());
	ASSERT_TRUE(CSkins::PrepareSkinData("body", Data));
	ASSERT_NE(Data.m_pPreparedTextures, nullptr);
	const auto &Original = Data.m_pPreparedTextures->Image(0, 0);
	const auto &Colorable = Data.m_pPreparedTextures->Image(1, 0);
	ASSERT_NE(Original.m_pData, nullptr);
	ASSERT_NE(Colorable.m_pData, nullptr);
	EXPECT_EQ(std::memcmp(Original.m_pData, aBody.data(), aBody.size()), 0);
	constexpr std::array<uint8_t, 16> aExpected{192, 192, 192, 255, 232, 232, 232, 129, 232, 232, 232, 128, 64, 64, 64, 0};
	EXPECT_EQ(std::memcmp(Colorable.m_pData, aExpected.data(), aExpected.size()), 0);
	EXPECT_FLOAT_EQ(Data.m_BloodColor.r, 0.70710678f);
	EXPECT_FLOAT_EQ(Data.m_BloodColor.g, 0.70710678f);
	EXPECT_FLOAT_EQ(Data.m_BloodColor.b, 0.0f);
}

TEST_F(SkinSourceJob, CancelledPixelWorkCannotPublishASecondImageOrTouchTheInput)
{
	CTestSkinJob Job(m_pStorage.get());
	ASSERT_TRUE(Job.Abort());
	std::array<uint8_t, 4> aPixels{255, 0, 0, 255};
	CImageInfo Source;
	Source.m_Width = Source.m_Height = 1;
	Source.m_Format = CImageInfo::FORMAT_RGBA;
	Source.m_pData = aPixels.data();
	COwnedImage Grayscale;
	ColorRGBA Blood(0, 0, 1);
	EXPECT_FALSE(QmSkinPixels::PreparePart(Source, Grayscale.Image(), Blood, &Job));
	EXPECT_EQ(Grayscale.Image().m_pData, nullptr);
	EXPECT_FALSE(QmSkinPixels::PrepareSkin(Source, 1, 1, Blood, &Job));
	EXPECT_EQ(aPixels[0], 255);
	EXPECT_EQ(aPixels[1], 0);
	EXPECT_EQ(aPixels[2], 0);
	EXPECT_FLOAT_EQ(Blood.b, 1.0f);
}
