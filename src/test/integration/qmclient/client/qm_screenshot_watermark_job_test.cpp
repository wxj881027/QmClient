#include <base/fs_path.h>
#include <base/system.h>
#include <base/windows.h>

#include <engine/gfx/image_loader.h>
#include <engine/shared/jobs.h>
#include <engine/storage.h>

#include <game/client/components/qmclient/screenshot_manager.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>

#if defined(CONF_FAMILY_WINDOWS)
#include <windows.h>
#endif

namespace
{
	class CQmScreenshotWatermarkJobTest : public ::testing::Test
	{
	protected:
		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage;
		CQmScreenshotManager m_Manager;
		CImageInfo m_Image;
		std::string m_Target;
		void SetUp() override
		{
			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			m_Target = (std::filesystem::absolute(m_Info.StoragePath()) / "export.png").string();
			m_Image.m_Width = 160;
			m_Image.m_Height = 80;
			m_Image.m_Format = CImageInfo::FORMAT_RGBA;
			m_Image.m_pData = static_cast<uint8_t *>(std::calloc(m_Image.DataSize(), 1));
			ASSERT_NE(m_Image.m_pData, nullptr);
			ASSERT_TRUE(CImageLoader::SavePng(m_pStorage->OpenFile("source.png", IOFLAG_WRITE, IStorage::TYPE_SAVE), "source.png", m_Image));
		}
		void TearDown() override { m_Image.Free(); }
		std::string Read(const std::string &Path)
		{
			std::ifstream Input(fs_path_from_utf8(Path), std::ios::binary);
			return {std::istreambuf_iterator<char>(Input), std::istreambuf_iterator<char>()};
		}
		void WriteOldExport() { std::ofstream(fs_path_from_utf8(m_Target), std::ios::binary) << "previous export"; }
		bool Run(const std::shared_ptr<CQmScreenshotWatermarkJob> &pJob)
		{
			CJobPool Pool;
			Pool.Init(1);
			Pool.Add(pJob);
			const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
			while(pJob->State() != IJob::STATE_DONE && std::chrono::steady_clock::now() < Deadline)
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			const bool Done = pJob->State() == IJob::STATE_DONE;
			Pool.Shutdown();
			return Done;
		}
		CQmScreenshotManager::SWatermarkOptions Options(const char *pText)
		{
			CQmScreenshotManager::SWatermarkOptions Result;
			Result.m_ShowTimestamp = false;
			Result.m_ShowMapName = false;
			Result.m_CustomText = pText;
			return Result;
		}
	};
}

TEST_F(CQmScreenshotWatermarkJobTest, EncodingFailurePreservesPreviousExport)
{
	WriteOldExport();
	CImageInfo Invalid;
	EXPECT_FALSE(CQmScreenshotManager::SavePngAtomically(m_Target, Invalid, ""));
	EXPECT_EQ(Read(m_Target), "previous export");
}

TEST_F(CQmScreenshotWatermarkJobTest, SuccessfulReplaceWritesDecodablePixelsAndMetadata)
{
	WriteOldExport();
	ASSERT_TRUE(CQmScreenshotManager::SavePngAtomically(m_Target, m_Image, "metadata"));
	CImageInfo Decoded;
	int Incompatible = 0;
	ASSERT_TRUE(CImageLoader::LoadPng(io_open(m_Target.c_str(), IOFLAG_READ), m_Target.c_str(), Decoded, Incompatible));
	EXPECT_EQ(Decoded.m_Width, m_Image.m_Width);
	EXPECT_EQ(Decoded.m_Height, m_Image.m_Height);
	Decoded.Free();
	std::string Comment;
	ASSERT_TRUE(CImageLoader::ReadPngComment(io_open(m_Target.c_str(), IOFLAG_READ), m_Target.c_str(), Comment));
	EXPECT_EQ(Comment, "metadata");
}

TEST_F(CQmScreenshotWatermarkJobTest, CancelBeforeCommitKeepsOldFileAndUncommittedTemp)
{
	WriteOldExport();
	const std::string Temp = m_Target + ".pending";
	std::ofstream(fs_path_from_utf8(Temp)) << "new export";
	CQmScreenshotExportControl Control;
	Control.Cancel();
	EXPECT_FALSE(Control.Commit(Temp, m_Target));
	EXPECT_EQ(Read(m_Target), "previous export");
	EXPECT_EQ(Read(Temp), "new export");
}

TEST_F(CQmScreenshotWatermarkJobTest, RemovingACandidatePreservesTheTargetAndAllowsTheNextExport)
{
	WriteOldExport();
	const std::string Candidate = m_Target + ".pending";
	std::ofstream(fs_path_from_utf8(Candidate), std::ios::binary) << "candidate";
	ASSERT_EQ(Read(Candidate), "candidate");
	ASSERT_TRUE(CQmScreenshotExportControl::TryRemoveCandidate(Candidate));
	EXPECT_FALSE(m_pStorage->FileExists(Candidate.c_str(), IStorage::TYPE_ABSOLUTE));
	EXPECT_EQ(Read(m_Target), "previous export");
	EXPECT_TRUE(CQmScreenshotExportControl::TryRemoveCandidate(Candidate));
	CQmScreenshotExportControl Control;
	ASSERT_TRUE(CQmScreenshotManager::SavePngAtomically(m_Target, m_Image, "after cleanup", &Control));
	EXPECT_FALSE(Control.Canceled());
	std::string Comment;
	ASSERT_TRUE(CImageLoader::ReadPngComment(io_open(m_Target.c_str(), IOFLAG_READ), m_Target.c_str(), Comment));
	EXPECT_EQ(Comment, "after cleanup");
}

TEST_F(CQmScreenshotWatermarkJobTest, FailedDirectoryCleanupPreservesItsContentsAndTheExport)
{
	WriteOldExport();
	const auto Candidate = fs_path_from_utf8(m_Target + ".directory");
	ASSERT_TRUE(std::filesystem::create_directory(Candidate));
	const auto Child = Candidate / "keep.txt";
	std::ofstream(Child, std::ios::binary) << "keep";
	const auto Utf8 = Candidate.u8string();
	EXPECT_FALSE(CQmScreenshotExportControl::TryRemoveCandidate(std::string(Utf8.begin(), Utf8.end())));
	EXPECT_TRUE(std::filesystem::is_directory(Candidate));
	const auto ChildUtf8 = Child.u8string();
	EXPECT_EQ(Read(std::string(ChildUtf8.begin(), ChildUtf8.end())), "keep");
	EXPECT_EQ(Read(m_Target), "previous export");
}

TEST_F(CQmScreenshotWatermarkJobTest, CancelQueuedJobPreservesPreviousExport)
{
	WriteOldExport();
	auto pJob = m_Manager.CreateWatermarkJob(m_pStorage.get(), "source.png", IStorage::TYPE_SAVE, "export.png", Options("123"));
	ASSERT_NE(pJob, nullptr);
	pJob->Cancel();
	ASSERT_TRUE(Run(pJob));
	EXPECT_TRUE(pJob->Canceled());
	EXPECT_FALSE(pJob->Saved());
	EXPECT_EQ(Read(m_Target), "previous export");
}

TEST_F(CQmScreenshotWatermarkJobTest, RejectsRelativeTargetThatExceedsTheCompletePathLimit)
{
	char aStoragePrefix[IO_MAX_PATH_LENGTH] = {};
	m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, "", aStoragePrefix, sizeof(aStoragePrefix));
	const size_t PrefixLength = str_length(aStoragePrefix);
	constexpr size_t SeparatorAndExtensionLength = sizeof("/.png") - 1;
	ASSERT_GT(PrefixLength, 0u);
	ASSERT_LT(PrefixLength + SeparatorAndExtensionLength, static_cast<size_t>(IO_MAX_PATH_LENGTH));
	const size_t StemLength = IO_MAX_PATH_LENGTH - PrefixLength - SeparatorAndExtensionLength;
	const size_t FolderLength = StemLength / 2;
	const std::string Target = std::string(FolderLength, 'a') + "/" + std::string(StemLength - FolderLength, 'b') + ".png";

	EXPECT_EQ(m_Manager.CreateWatermarkJob(m_pStorage.get(), "source.png", IStorage::TYPE_SAVE, Target.c_str(), Options("")), nullptr);
}

TEST_F(CQmScreenshotWatermarkJobTest, JobKeepsRequestOptionsAndSurvivesOriginalStorageDestruction)
{
	auto RequestOptions = Options("123");
	auto pJob = m_Manager.CreateWatermarkJob(m_pStorage.get(), "source.png", IStorage::TYPE_SAVE, "export.png", RequestOptions);
	ASSERT_NE(pJob, nullptr);
	ASSERT_TRUE(m_Manager.ApplyWatermark(m_pStorage.get(), "source.png", IStorage::TYPE_SAVE, "expected.png", RequestOptions));
	const std::string Expected = Read((std::filesystem::absolute(m_Info.StoragePath()) / "expected.png").string());
	ASSERT_FALSE(Expected.empty());
	RequestOptions.m_CustomText = "456";
	RequestOptions.m_Position = CQmScreenshotManager::EWatermarkPosition::TOP_RIGHT;
	m_pStorage.reset();
	ASSERT_TRUE(Run(pJob));
	EXPECT_TRUE(pJob->Saved());
	EXPECT_EQ(Read(m_Target), Expected);
}

#if defined(CONF_FAMILY_WINDOWS)
TEST_F(CQmScreenshotWatermarkJobTest, ReplacementDeniedByOpenHandlePreservesPreviousExport)
{
	WriteOldExport();
	const auto Wide = windows_utf8_to_wide(m_Target.c_str());
	struct SHandle
	{
		HANDLE m_Handle = INVALID_HANDLE_VALUE;
		~SHandle()
		{
			if(m_Handle != INVALID_HANDLE_VALUE)
				CloseHandle(m_Handle);
		}
	} Handle;
	Handle.m_Handle = CreateFileW(Wide.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	ASSERT_NE(Handle.m_Handle, INVALID_HANDLE_VALUE);
	EXPECT_FALSE(CQmScreenshotManager::SavePngAtomically(m_Target, m_Image, ""));
	EXPECT_EQ(Read(m_Target), "previous export");
	for(const auto &Entry : std::filesystem::directory_iterator(fs_path_from_utf8(m_Target).parent_path()))
		EXPECT_NE(Entry.path().extension(), ".tmp");
}
#endif

TEST_F(CQmScreenshotWatermarkJobTest, EditorPreviewAndExportUseSameLogoPixels)
{
	for(size_t Y = 0; Y < m_Image.m_Height; ++Y)
		for(size_t X = 0; X < m_Image.m_Width; ++X)
			m_Image.SetPixelColor(X, Y, ColorRGBA(1, 0, 0, 0.5f));
	ASSERT_TRUE(CImageLoader::SavePng(m_pStorage->OpenFile("logo.png", IOFLAG_WRITE, IStorage::TYPE_SAVE), "logo.png", m_Image));
	auto Request = Options("");
	Request.m_Editor = true;
	char aLogo[IO_MAX_PATH_LENGTH];
	m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, "logo.png", aLogo, sizeof(aLogo));
	Request.m_LogoPath = aLogo;
	Request.m_LogoLayer.m_Angle = 30;
	Request.m_LogoLayer.m_Tile = true;
	auto pPreview = m_Manager.CreateWatermarkJob(m_pStorage.get(), "source.png", IStorage::TYPE_SAVE, "preview.png", Request, 1200);
	ASSERT_TRUE(pPreview);
	ASSERT_TRUE(Run(pPreview));
	ASSERT_NE(pPreview->Preview(), nullptr);
	EXPECT_FALSE(m_pStorage->FileExists("preview.png", IStorage::TYPE_SAVE));
	auto pExport = m_Manager.CreateWatermarkJob(m_pStorage.get(), "source.png", IStorage::TYPE_SAVE, "export.png", Request);
	ASSERT_TRUE(pExport);
	ASSERT_TRUE(Run(pExport));
	ASSERT_TRUE(pExport->Saved());
	CImageInfo Export;
	int Incompatible = 0;
	ASSERT_TRUE(CImageLoader::LoadPng(m_pStorage->OpenFile("export.png", IOFLAG_READ, IStorage::TYPE_SAVE), "export.png", Export, Incompatible));
	EXPECT_TRUE(pPreview->Preview()->DataEquals(Export));
	Export.Free();
}

TEST_F(CQmScreenshotWatermarkJobTest, EditorPreviewDecodesImageLargerThanThumbnailBudget)
{
	CImageInfo Large;
	Large.m_Width = 8192;
	Large.m_Height = 4097;
	Large.m_Format = CImageInfo::FORMAT_RGBA;
	ASSERT_GT(Large.DataSize(), static_cast<size_t>(QM_SCREENSHOT_IMAGE_MAX_DECODED_BYTES));
	ASSERT_LT(Large.DataSize(), static_cast<size_t>(QM_SCREENSHOT_IMAGE_LARGE_DECODED_BYTES));
	Large.m_pData = static_cast<uint8_t *>(std::calloc(Large.DataSize(), 1));
	ASSERT_NE(Large.m_pData, nullptr);
	std::memset(Large.m_pData, 0xff, Large.DataSize());
	ASSERT_TRUE(CImageLoader::SavePng(m_pStorage->OpenFile("large.png", IOFLAG_WRITE, IStorage::TYPE_SAVE), "large.png", Large));
	Large.Free();

	auto Request = Options("");
	Request.m_Editor = true;
	auto pPreview = m_Manager.CreateWatermarkJob(m_pStorage.get(), "large.png", IStorage::TYPE_SAVE, "preview.png", Request, 40);
	ASSERT_TRUE(pPreview);
	ASSERT_TRUE(Run(pPreview));
	ASSERT_NE(pPreview->Preview(), nullptr);
	EXPECT_EQ(pPreview->Preview()->m_Width, 40u);
	EXPECT_FALSE(m_pStorage->FileExists("preview.png", IStorage::TYPE_SAVE));
}

TEST_F(CQmScreenshotWatermarkJobTest, EditorPreviewUsesBoundedDimensionsAndDoesNotWriteFile)
{
	auto Request = Options("");
	Request.m_Editor = true;
	auto pPreview = m_Manager.CreateWatermarkJob(m_pStorage.get(), "source.png", IStorage::TYPE_SAVE, "preview.png", Request, 40);
	ASSERT_NE(pPreview, nullptr);
	ASSERT_TRUE(Run(pPreview));
	ASSERT_NE(pPreview->Preview(), nullptr);
	EXPECT_EQ(pPreview->Preview()->m_Width, 40u);
	EXPECT_EQ(pPreview->Preview()->m_Height, 20u);
	EXPECT_FALSE(m_pStorage->FileExists("preview.png", IStorage::TYPE_SAVE));
}

TEST_F(CQmScreenshotWatermarkJobTest, EditorShortAndTimestampTextShareFontSize)
{
	auto pCache = CQmScreenshotManager::CreateWatermarkPreviewCache();
	ASSERT_NE(pCache, nullptr);
	auto ShortRequest = Options("dd");
	ShortRequest.m_Editor = true;
	ShortRequest.m_TextLayer.m_Size = 70;
	ShortRequest.m_TextLayer.m_NativeStampSize = true;
	auto pShort = m_Manager.CreateWatermarkJob(m_pStorage.get(), "source.png", IStorage::TYPE_SAVE, "preview.png", ShortRequest, 160, pCache);
	ASSERT_NE(pShort, nullptr);
	ASSERT_TRUE(Run(pShort));
	ASSERT_NE(pShort->Preview(), nullptr);
	// 印章必须裁掉字形下方的整行透明留白；蓝色选框也不能再包住这一行。
	const auto pStamp = pCache->TextStamp("dd", 160, 70);
	ASSERT_NE(pStamp, nullptr);
	const int FontSize = std::max(6, (int)std::lround(160 * 0.70f * 0.08f));
	EXPECT_LT(pStamp->m_Height, (size_t)(FontSize * 2));
	int LastInkRow = -1;
	for(int Y = 0; Y < (int)pStamp->m_Height; ++Y)
		for(int X = 0; X < (int)pStamp->m_Width; ++X)
			if(pStamp->PixelColor(X, Y).a > 0.0f)
				LastInkRow = Y;
	EXPECT_GE(LastInkRow, (int)pStamp->m_Height - 3);

	auto LongRequest = Options("2026-12-21 22:06:45 | dd");
	LongRequest.m_Editor = true;
	LongRequest.m_TextLayer.m_Size = 70;
	LongRequest.m_TextLayer.m_NativeStampSize = true;
	auto pLong = m_Manager.CreateWatermarkJob(m_pStorage.get(), "source.png", IStorage::TYPE_SAVE, "preview.png", LongRequest, 160, pCache);
	ASSERT_NE(pLong, nullptr);
	ASSERT_TRUE(Run(pLong));
	ASSERT_NE(pLong->Preview(), nullptr);

	const auto &ShortBounds = pShort->Bounds()[0];
	const auto &LongBounds = pLong->Bounds()[0];
	// 紧裁后的高度随字符实际字形有 1~2 像素差别，但不能回到按整段文字宽度反推字号的级别。
	EXPECT_LT(std::abs(ShortBounds.m_Height - LongBounds.m_Height), 5.0f);
	EXPECT_LT(ShortBounds.m_Width, LongBounds.m_Width);
	EXPECT_LT(ShortBounds.m_Height, (float)pShort->Preview()->m_Height);
}

TEST_F(CQmScreenshotWatermarkJobTest, GpuBasePreviewReturnsUnwatermarkedBaseThenOnlyRefreshesBounds)
{
	auto pCache = CQmScreenshotManager::CreateWatermarkPreviewCache();
	ASSERT_NE(pCache, nullptr);
	auto Request = Options("dd");
	Request.m_Editor = true;
	Request.m_TextLayer.m_NativeStampSize = true;
	auto pFirst = m_Manager.CreateWatermarkJob(m_pStorage.get(), "source.png", IStorage::TYPE_SAVE, "preview.png", Request, 160, pCache, true, true);
	ASSERT_NE(pFirst, nullptr);
	ASSERT_TRUE(Run(pFirst));
	ASSERT_TRUE(pFirst->Succeeded());
	ASSERT_NE(pFirst->Preview(), nullptr);
	EXPECT_EQ(pFirst->Preview()->m_Width, 160u);
	EXPECT_EQ(pFirst->Preview()->m_Height, 80u);
	// 底图不含水印，水印由编辑器 GPU 叠层绘制；否则首次上传一份合成图再叠一层会重影。
	for(size_t Index = 3; Index < pFirst->Preview()->DataSize(); Index += 4)
		ASSERT_EQ(pFirst->Preview()->m_pData[Index], 0) << "pixel " << (Index - 3) / 4;
	EXPECT_NE(pCache->TextStamp("dd", 160, Request.m_TextLayer.m_Size), nullptr);

	// 破坏源文件，后续任务必须命中底图和字体缓存，且不再返回整张底图给主线程上传。
	IOHANDLE File = m_pStorage->OpenFile("source.png", IOFLAG_WRITE, IStorage::TYPE_SAVE);
	ASSERT_NE(File, nullptr);
	ASSERT_EQ(io_write(File, "not an image", 12), 12);
	io_close(File);
	auto pSecond = m_Manager.CreateWatermarkJob(m_pStorage.get(), "source.png", IStorage::TYPE_SAVE, "preview.png", Request, 160, pCache, true, false);
	ASSERT_NE(pSecond, nullptr);
	ASSERT_TRUE(Run(pSecond));
	EXPECT_TRUE(pSecond->Succeeded());
	EXPECT_EQ(pSecond->Preview(), nullptr);
	EXPECT_GT(pSecond->Bounds()[0].m_Width, 0.0f);
	EXPECT_GT(pSecond->Bounds()[0].m_Height, 0.0f);
}

TEST_F(CQmScreenshotWatermarkJobTest, EditorPreviewCacheReusesDecodedBaseAcrossRequests)
{
	auto pCache = CQmScreenshotManager::CreateWatermarkPreviewCache();
	ASSERT_NE(pCache, nullptr);
	auto Request = Options("");
	Request.m_Editor = true;
	auto pFirst = m_Manager.CreateWatermarkJob(m_pStorage.get(), "source.png", IStorage::TYPE_SAVE, "preview.png", Request, 40, pCache);
	ASSERT_NE(pFirst, nullptr);
	ASSERT_TRUE(Run(pFirst));
	ASSERT_NE(pFirst->Preview(), nullptr);
	EXPECT_EQ(pFirst->Preview()->m_Width, 40u);
	EXPECT_EQ(pFirst->Preview()->m_Height, 20u);

	// 保留原路径但破坏图片内容：再次预览只能命中会话缓存中的底图，不能重新解码源文件。
	IOHANDLE File = m_pStorage->OpenFile("source.png", IOFLAG_WRITE, IStorage::TYPE_SAVE);
	ASSERT_NE(File, nullptr);
	ASSERT_EQ(io_write(File, "not an image", 12), 12);
	io_close(File);

	auto pSecond = m_Manager.CreateWatermarkJob(m_pStorage.get(), "source.png", IStorage::TYPE_SAVE, "preview.png", Request, 40, pCache);
	ASSERT_NE(pSecond, nullptr);
	ASSERT_TRUE(Run(pSecond));
	ASSERT_NE(pSecond->Preview(), nullptr);
	EXPECT_EQ(pSecond->Preview()->m_Width, 40u);
	EXPECT_EQ(pSecond->Preview()->m_Height, 20u);
}

TEST_F(CQmScreenshotWatermarkJobTest, CanceledEditorPreviewDoesNotPublishPixelsOrWriteFile)
{
	auto Request = Options("");
	Request.m_Editor = true;
	auto pPreview = m_Manager.CreateWatermarkJob(m_pStorage.get(), "source.png", IStorage::TYPE_SAVE, "preview.png", Request, 40);
	ASSERT_TRUE(pPreview);
	pPreview->Cancel();
	ASSERT_TRUE(Run(pPreview));
	EXPECT_EQ(pPreview->Preview(), nullptr);
	EXPECT_FALSE(m_pStorage->FileExists("preview.png", IStorage::TYPE_SAVE));
}

TEST_F(CQmScreenshotWatermarkJobTest, CancelAfterFileCommitKeepsSuccessfulResult)
{
	CQmScreenshotExportControl Control;
	ASSERT_TRUE(CQmScreenshotManager::SavePngAtomically(m_Target, m_Image, "", &Control));
	Control.Cancel();
	EXPECT_FALSE(Control.Canceled());
	EXPECT_TRUE(m_pStorage->FileExists("export.png", IStorage::TYPE_SAVE));
}
