#include <engine/client/map_download_file.h>
#include <engine/client/map_download_writer.h>

#include <gtest/gtest.h>
#include <test/support/job_wait.h>
#include <test/test.h>

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <new>
#include <string>
#include <vector>

namespace
{
	class CWriteBarrier final : public IJob
	{
		void Run() override {}

	public:
		CWriteBarrier() : IJob(EPriority::INTERACTIVE) {}
	};

	class CBusyMapWorker final : public IJob
	{
		void Run() override
		{
			m_Started.set_value();
			m_TimedOut = m_Release.get_future().wait_for(std::chrono::seconds(10)) != std::future_status::ready;
		}

	public:
		std::promise<void> m_Started;
		std::promise<void> m_Release;
		bool m_TimedOut = false;
	};

	// 同一优先级且只有一个空闲线程时，屏障完成意味着之前的写入已归还执行权。
	bool DrainWrites(CJobPool &Pool)
	{
		auto pBarrier = std::make_shared<CWriteBarrier>();
		return Pool.TryAdd(pBarrier) && WaitForJobFinished(*pBarrier);
	}

	class CObservedMapFileOperations : public CMapDownloadFileOperations
	{
	public:
		bool m_FailOpen = false;
		bool m_FailFirstOpen = false;
		bool m_ThrowOpen = false;
		bool m_ShortWrite = false;
		bool m_ThrowWrite = false;
		bool m_Error = false;
		bool m_ThrowError = false;
		bool m_FailClose = false;
		int m_Opens = 0;
		int m_Closes = 0;
		const CMapDownloadFile *m_pOwner = nullptr;
		bool m_CloseObservedDetachedOwner = false;

		IOHANDLE Open(IStorage &Storage, const char *pFilename, int Flags) override
		{
			++m_Opens;
			if(m_ThrowOpen)
				throw std::bad_alloc();
			if(m_FailOpen || (m_FailFirstOpen && m_Opens == 1))
				return nullptr;
			return CMapDownloadFileOperations::Open(Storage, pFilename, Flags);
		}
		unsigned Write(IOHANDLE File, const void *pData, unsigned Size) override
		{
			if(m_ThrowWrite)
				throw std::bad_alloc();
			return io_write(File, pData, m_ShortWrite ? Size - 1 : Size);
		}
		int Error(IOHANDLE File) override
		{
			if(m_ThrowError)
				throw std::bad_alloc();
			return m_Error ? 1 : io_error(File);
		}
		int Close(IOHANDLE File) noexcept override
		{
			++m_Closes;
			m_CloseObservedDetachedOwner = m_pOwner && !*m_pOwner;
			const int Result = io_close(File);
			return m_FailClose ? 1 : Result;
		}
	};

	class CBlockedMapWrite final : public CObservedMapFileOperations
	{
	public:
		std::promise<void> m_Started;
		std::promise<void> m_Release;
		std::atomic<bool> m_TimedOut{false};
		std::atomic<int> m_CloseCount{0};

		unsigned Write(IOHANDLE File, const void *pData, unsigned Size) override
		{
			m_Started.set_value();
			m_TimedOut = m_Release.get_future().wait_for(std::chrono::seconds(5)) != std::future_status::ready;
			return CObservedMapFileOperations::Write(File, pData, Size);
		}

		int Close(IOHANDLE File) noexcept override
		{
			++m_CloseCount;
			return CObservedMapFileOperations::Close(File);
		}
	};

	class CMapDownloadFileTest : public testing::Test
	{
	protected:
		CTestInfo m_TestInfo;
		std::unique_ptr<IStorage> m_pStorage = m_TestInfo.CreateTestStorage();
		CObservedMapFileOperations m_Operations;
		CMapDownloadFile m_File{&m_Operations};
		static constexpr const char *CANDIDATE = "candidate.map";
		static constexpr const char *TARGET = "target.map";
		void SetUp() override
		{
			ASSERT_NE(m_pStorage, nullptr);
			m_Operations.m_pOwner = &m_File;
		}
		void WriteOldTarget()
		{
			IOHANDLE File = m_pStorage->OpenFile(TARGET, IOFLAG_WRITE, IStorage::TYPE_SAVE);
			ASSERT_NE(File, nullptr);
			EXPECT_EQ(io_write(File, "old", 3), 3U);
			EXPECT_EQ(io_close(File), 0);
		}
		std::string ReadFile(const char *pName)
		{
			IOHANDLE File = m_pStorage->OpenFile(pName, IOFLAG_READ, IStorage::TYPE_SAVE);
			if(!File)
				return "missing";
			char aBytes[32] = {};
			const unsigned Size = io_read(File, aBytes, sizeof(aBytes));
			EXPECT_EQ(io_close(File), 0);
			return std::string(aBytes, Size);
		}
	};
}

TEST_F(CMapDownloadFileTest, IdleDownloadReleasesSoleWorkerWithoutClosingOrReopeningFile)
{
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	auto pJob = std::make_shared<CMapDownloadWriteJob>(m_pStorage.get(), 12, &m_Operations);
	ASSERT_TRUE(Pool.TryAdd(pJob));
	ASSERT_TRUE(DrainWrites(Pool));
	EXPECT_FALSE(pJob->Finished());
	const unsigned char aFirst[] = {'m', 'a'};
	ASSERT_TRUE(pJob->Append(aFirst, sizeof(aFirst)));
	ASSERT_TRUE(DrainWrites(Pool));
	EXPECT_EQ(m_Operations.m_Opens, 1);
	EXPECT_EQ(m_Operations.m_Closes, 0);
	EXPECT_TRUE(pJob->Accepting());

	const unsigned char aSecond[] = {'p'};
	ASSERT_TRUE(pJob->Append(aSecond, sizeof(aSecond)));
	pJob->Complete();
	EXPECT_FALSE(pJob->Accepting());
	EXPECT_FALSE(pJob->Append(aFirst, sizeof(aFirst)));
	ASSERT_TRUE(WaitForJobFinished(*pJob));
	EXPECT_EQ(pJob->State(), IJob::STATE_DONE);
	EXPECT_EQ(pJob->Error(), map_download::ESaveError::NONE);
	EXPECT_EQ(m_Operations.m_Opens, 1);
	EXPECT_EQ(m_Operations.m_Closes, 1);
	const std::string Path = pJob->Path();
	pJob->KeepFile();
	Pool.Shutdown();
	pJob.reset();
	EXPECT_EQ(ReadFile(Path.c_str()), "map");
}

TEST_F(CMapDownloadFileTest, DownloadAndResumedChunksUseTheInteractiveSlotWhileRegularWorkIsBlocked)
{
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(2, thread_try_init, EJobPoolPolicy::INTERACTIVE));
	auto pBusy = std::make_shared<CBusyMapWorker>();
	ASSERT_TRUE(Pool.TryAdd(pBusy));
	ASSERT_EQ(pBusy->m_Started.get_future().wait_for(std::chrono::seconds(2)), std::future_status::ready);

	auto pDownload = std::make_shared<CMapDownloadWriteJob>(m_pStorage.get(), 17, &m_Operations);
	const std::vector<unsigned char> vChunk(512 * 1024, 42);
	ASSERT_TRUE(pDownload->Append(vChunk.data(), static_cast<unsigned>(vChunk.size())));
	ASSERT_TRUE(pDownload->Backlogged());
	ASSERT_TRUE(Pool.TryAdd(pDownload));
	ASSERT_TRUE(DrainWrites(Pool));
	ASSERT_FALSE(pDownload->Backlogged());
	EXPECT_FALSE(pDownload->Finished());
	EXPECT_EQ(m_Operations.m_Opens, 1);
	EXPECT_EQ(m_Operations.m_Closes, 0);

	ASSERT_TRUE(pDownload->Append(vChunk.data(), static_cast<unsigned>(vChunk.size())));
	ASSERT_TRUE(DrainWrites(Pool));
	EXPECT_FALSE(pDownload->Backlogged());
	pDownload->Complete();
	ASSERT_TRUE(WaitForJobFinished(*pDownload));
	EXPECT_EQ(pDownload->State(), IJob::STATE_DONE);
	EXPECT_EQ(pDownload->Error(), map_download::ESaveError::NONE);
	EXPECT_EQ(m_Operations.m_Opens, 1);
	EXPECT_EQ(m_Operations.m_Closes, 1);
	EXPECT_FALSE(pBusy->Finished());
	pBusy->m_Release.set_value();
	ASSERT_TRUE(WaitForJobFinished(*pBusy));
	EXPECT_FALSE(pBusy->m_TimedOut);
	Pool.Shutdown();
}

TEST_F(CMapDownloadFileTest, BacklogClearsAfterDrainAndShutdownClosesPendingDownload)
{
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	auto pJob = std::make_shared<CMapDownloadWriteJob>(m_pStorage.get(), 13, &m_Operations);
	const std::vector<unsigned char> vChunk(512 * 1024, 42);
	ASSERT_TRUE(pJob->Append(vChunk.data(), static_cast<unsigned>(vChunk.size())));
	EXPECT_TRUE(pJob->Backlogged());
	ASSERT_TRUE(Pool.TryAdd(pJob));
	ASSERT_TRUE(DrainWrites(Pool));
	EXPECT_FALSE(pJob->Backlogged());
	EXPECT_FALSE(pJob->Finished());
	EXPECT_EQ(m_Operations.m_Closes, 0);
	Pool.Shutdown();
	EXPECT_TRUE(pJob->Finished());
	EXPECT_EQ(pJob->State(), IJob::STATE_ABORTED);
	EXPECT_FALSE(pJob->Accepting());
	EXPECT_EQ(m_Operations.m_Closes, 1);
	const std::string Path = pJob->Path();
	ASSERT_FALSE(Path.empty());
	pJob.reset();
	EXPECT_FALSE(m_pStorage->FileExists(Path.c_str(), IStorage::TYPE_SAVE));
	EXPECT_EQ(m_Operations.m_Closes, 1);
}

TEST_F(CMapDownloadFileTest, DisconnectDuringWriteKeepsHandleUntilWorkerReturns)
{
	CBlockedMapWrite Operations;
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	auto pJob = std::make_shared<CMapDownloadWriteJob>(m_pStorage.get(), 15, &Operations);
	const unsigned char aChunk[] = {'a', 'b'};
	ASSERT_TRUE(pJob->Append(aChunk, sizeof(aChunk)));
	ASSERT_TRUE(Pool.TryAdd(pJob));
	const bool Writing = Operations.m_Started.get_future().wait_for(std::chrono::seconds(2)) == std::future_status::ready;
	EXPECT_TRUE(Writing);
	pJob->Cancel();
	EXPECT_EQ(pJob->State(), IJob::STATE_ABORTED);
	EXPECT_FALSE(pJob->Finished());
	EXPECT_FALSE(pJob->Accepting());
	EXPECT_EQ(Operations.m_CloseCount.load(), 0);
	Operations.m_Release.set_value();
	ASSERT_TRUE(WaitForJobFinished(*pJob));
	EXPECT_FALSE(Operations.m_TimedOut.load());
	EXPECT_EQ(Operations.m_CloseCount.load(), 1);
	Pool.Shutdown();
	const std::string Path = pJob->Path();
	pJob.reset();
	EXPECT_FALSE(m_pStorage->FileExists(Path.c_str(), IStorage::TYPE_SAVE));
}

TEST_F(CMapDownloadFileTest, DisconnectWhileWaitingClosesAndDiscardsOnlyItsOwnFile)
{
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	auto pJob = std::make_shared<CMapDownloadWriteJob>(m_pStorage.get(), 16, &m_Operations);
	ASSERT_TRUE(Pool.TryAdd(pJob));
	ASSERT_TRUE(DrainWrites(Pool));
	pJob->Cancel();
	EXPECT_FALSE(pJob->Accepting());
	ASSERT_TRUE(WaitForJobFinished(*pJob));
	EXPECT_EQ(pJob->State(), IJob::STATE_ABORTED);
	EXPECT_EQ(m_Operations.m_Closes, 1);
	Pool.Shutdown();
	const std::string Path = pJob->Path();
	ASSERT_FALSE(Path.empty());
	pJob.reset();
	EXPECT_FALSE(m_pStorage->FileExists(Path.c_str(), IStorage::TYPE_SAVE));
}

TEST_F(CMapDownloadFileTest, ResumedDownloadPublishesWriteAndCloseErrors)
{
	CJobPool Pool;
	ASSERT_TRUE(Pool.TryInit(1));
	const unsigned char aChunk[] = {'a', 'b'};
	for(const bool ShortWrite : {true, false})
	{
		m_Operations.m_ShortWrite = ShortWrite;
		m_Operations.m_FailClose = true;
		auto pJob = std::make_shared<CMapDownloadWriteJob>(m_pStorage.get(), 14, &m_Operations);
		ASSERT_TRUE(Pool.TryAdd(pJob));
		ASSERT_TRUE(DrainWrites(Pool));
		ASSERT_TRUE(pJob->Append(aChunk, sizeof(aChunk)));
		if(!ShortWrite)
			pJob->Complete();
		ASSERT_TRUE(WaitForJobFinished(*pJob));
		EXPECT_EQ(pJob->State(), IJob::STATE_DONE);
		EXPECT_EQ(pJob->Error(), ShortWrite ? map_download::ESaveError::WRITE : map_download::ESaveError::CLOSE);
		EXPECT_FALSE(pJob->Accepting());
	}
	EXPECT_EQ(m_Operations.m_Opens, 2);
	EXPECT_EQ(m_Operations.m_Closes, 2);
}

TEST_F(CMapDownloadFileTest, CompleteWriteClosesAndRetainsAllBytes)
{
	ASSERT_TRUE(m_File.Open(*m_pStorage, CANDIDATE));
	ASSERT_TRUE(m_File.Write("map-data", 8));
	EXPECT_TRUE(m_File.Close());
	EXPECT_FALSE(m_File);
	EXPECT_EQ(ReadFile(CANDIDATE), "map-data");
	EXPECT_EQ(m_Operations.m_Closes, 1);
}

TEST_F(CMapDownloadFileTest, ServerDownloadRecreatesMissingDirectoryAndPublishesMap)
{
	ASSERT_FALSE(m_pStorage->FolderExists("downloadedmaps", IStorage::TYPE_SAVE));
	char aPath[IO_MAX_PATH_LENGTH];
	ASSERT_TRUE(m_File.OpenTemporary(*m_pStorage, 1, aPath));
	ASSERT_TRUE(m_File.Write("map-data", 8));
	ASSERT_TRUE(m_File.Close());
	const char *pTarget = "downloadedmaps/Map Name_12345678.map";
	ASSERT_TRUE(map_download::Publish(*m_pStorage, aPath, pTarget));
	EXPECT_EQ(ReadFile(pTarget), "map-data");
	EXPECT_FALSE(m_pStorage->FileExists(aPath, IStorage::TYPE_SAVE));
}

TEST_F(CMapDownloadFileTest, ReusedDownloadSerialPreservesExistingTemporaryFile)
{
	char aOldPath[IO_MAX_PATH_LENGTH];
	ASSERT_TRUE(m_File.OpenTemporary(*m_pStorage, 1, aOldPath));
	ASSERT_TRUE(m_File.Write("other", 5));
	ASSERT_TRUE(m_File.Close());
	char aPath[IO_MAX_PATH_LENGTH];
	ASSERT_TRUE(m_File.OpenTemporary(*m_pStorage, 1, aPath));
	EXPECT_STRNE(aPath, aOldPath);
	ASSERT_TRUE(m_File.Write("new", 3));
	ASSERT_TRUE(m_File.Close());
	EXPECT_EQ(ReadFile(aOldPath), "other");
	EXPECT_EQ(ReadFile(aPath), "new");
}

TEST_F(CMapDownloadFileTest, BlockedDirectoryIsReportedWithoutRemovingTheBlockingFile)
{
	IOHANDLE Blocker = m_pStorage->OpenFile("downloadedmaps", IOFLAG_WRITE, IStorage::TYPE_SAVE);
	ASSERT_NE(Blocker, nullptr);
	EXPECT_EQ(io_write(Blocker, "keep", 4), 4U);
	ASSERT_EQ(io_close(Blocker), 0);
	char aPath[IO_MAX_PATH_LENGTH];
	EXPECT_FALSE(m_File.OpenTemporary(*m_pStorage, 1, aPath));
	EXPECT_EQ(m_File.Error(), map_download::ESaveError::DIRECTORY);
	EXPECT_EQ(m_Operations.m_Opens, 0);
	EXPECT_EQ(ReadFile("downloadedmaps"), "keep");
}

TEST_F(CMapDownloadFileTest, TransientOpenFailureWithoutAFileRecoversDuringTheSameTransfer)
{
	m_Operations.m_FailFirstOpen = true;
	char aPath[IO_MAX_PATH_LENGTH];
	ASSERT_TRUE(m_File.OpenTemporary(*m_pStorage, 1, aPath));
	ASSERT_TRUE(m_File.Write("recovered", 9));
	ASSERT_TRUE(m_File.Close());
	EXPECT_EQ(ReadFile(aPath), "recovered");
	EXPECT_EQ(m_File.Error(), map_download::ESaveError::NONE);
}

TEST_F(CMapDownloadFileTest, FailedTemporaryOpenCanRetryWithoutAnExistingFile)
{
	char aPath[IO_MAX_PATH_LENGTH];
	m_Operations.m_FailOpen = true;
	EXPECT_FALSE(m_File.OpenTemporary(*m_pStorage, 1, aPath));
	EXPECT_EQ(m_File.Error(), map_download::ESaveError::OPEN);
	EXPECT_EQ(m_Operations.m_Opens, 2);
	EXPECT_FALSE(m_pStorage->FileExists(aPath, IStorage::TYPE_SAVE));
	m_Operations.m_FailOpen = false;
	ASSERT_TRUE(m_File.OpenTemporary(*m_pStorage, 2, aPath));
	EXPECT_TRUE(m_File.Close());
	EXPECT_EQ(m_File.Error(), map_download::ESaveError::NONE);
}

TEST_F(CMapDownloadFileTest, FailedOpenDoesNotOwnOrCloseAHandle)
{
	m_Operations.m_FailOpen = true;
	EXPECT_FALSE(m_File.Open(*m_pStorage, CANDIDATE));
	EXPECT_FALSE(m_File);
	EXPECT_TRUE(m_File.Close());
	EXPECT_EQ(m_Operations.m_Closes, 0);
}

TEST_F(CMapDownloadFileTest, OpenExceptionReturnsFailureAndAllowsRetry)
{
	m_Operations.m_ThrowOpen = true;
	EXPECT_FALSE(m_File.Open(*m_pStorage, CANDIDATE));
	EXPECT_FALSE(m_File);
	m_Operations.m_ThrowOpen = false;
	ASSERT_TRUE(m_File.Open(*m_pStorage, CANDIDATE));
	EXPECT_TRUE(m_File.Close());
	EXPECT_EQ(m_Operations.m_Opens, 2);
	EXPECT_EQ(m_Operations.m_Closes, 1);
}

TEST_F(CMapDownloadFileTest, ShortWriteReportsFailureAndClosesOnlyOnce)
{
	ASSERT_TRUE(m_File.Open(*m_pStorage, CANDIDATE));
	m_Operations.m_ShortWrite = true;
	EXPECT_FALSE(m_File.Write("data", 4));
	EXPECT_FALSE(m_File.Write("tail", 4));
	EXPECT_FALSE(m_File.Close());
	EXPECT_EQ(m_File.Error(), map_download::ESaveError::WRITE);
	EXPECT_TRUE(m_File.Close());
	EXPECT_EQ(m_Operations.m_Closes, 1);
	EXPECT_EQ(ReadFile(CANDIDATE), "dat");
}

TEST_F(CMapDownloadFileTest, WriteExceptionStillAllowsCleanupAndRetry)
{
	ASSERT_TRUE(m_File.Open(*m_pStorage, CANDIDATE));
	m_Operations.m_ThrowWrite = true;
	EXPECT_FALSE(m_File.Write("data", 4));
	EXPECT_FALSE(m_File.Close());
	m_Operations.m_ThrowWrite = false;
	ASSERT_TRUE(m_File.Open(*m_pStorage, CANDIDATE));
	EXPECT_TRUE(m_File.Write("retry", 5));
	EXPECT_TRUE(m_File.Close());
	EXPECT_EQ(ReadFile(CANDIDATE), "retry");
	EXPECT_EQ(m_Operations.m_Closes, 2);
}

TEST_F(CMapDownloadFileTest, StickyErrorRejectsWriteAndCloseSuccess)
{
	ASSERT_TRUE(m_File.Open(*m_pStorage, CANDIDATE));
	m_Operations.m_Error = true;
	EXPECT_FALSE(m_File.Write("data", 4));
	EXPECT_FALSE(m_File.Close());
	EXPECT_FALSE(m_File);
	EXPECT_TRUE(m_File.Close());
	EXPECT_EQ(m_Operations.m_Closes, 1);
}

TEST_F(CMapDownloadFileTest, CloseFailureConsumesOwnershipBeforeCallback)
{
	ASSERT_TRUE(m_File.Open(*m_pStorage, CANDIDATE));
	m_Operations.m_FailClose = true;
	EXPECT_FALSE(m_File.Close());
	EXPECT_EQ(m_File.Error(), map_download::ESaveError::CLOSE);
	EXPECT_FALSE(m_File);
	EXPECT_TRUE(m_Operations.m_CloseObservedDetachedOwner);
	EXPECT_TRUE(m_File.Close());
	EXPECT_EQ(m_Operations.m_Closes, 1);
}

TEST_F(CMapDownloadFileTest, ErrorExceptionStillClosesTheOwnedHandle)
{
	ASSERT_TRUE(m_File.Open(*m_pStorage, CANDIDATE));
	m_Operations.m_ThrowError = true;
	EXPECT_FALSE(m_File.Close());
	EXPECT_FALSE(m_File);
	EXPECT_EQ(m_Operations.m_Closes, 1);
}

TEST_F(CMapDownloadFileTest, DestructorClosesAnUnfinishedFile)
{
	CObservedMapFileOperations Operations;
	{
		CMapDownloadFile File(&Operations);
		ASSERT_TRUE(File.Open(*m_pStorage, CANDIDATE));
		ASSERT_TRUE(File.Write("partial", 7));
	}
	EXPECT_EQ(Operations.m_Closes, 1);
	EXPECT_EQ(ReadFile(CANDIDATE), "partial");
}

TEST_F(CMapDownloadFileTest, RepeatedOpenPreservesTheCurrentFile)
{
	ASSERT_TRUE(m_File.Open(*m_pStorage, CANDIDATE));
	ASSERT_TRUE(m_File.Write("kept", 4));
	EXPECT_FALSE(m_File.Open(*m_pStorage, CANDIDATE));
	EXPECT_EQ(m_Operations.m_Opens, 1);
	EXPECT_TRUE(m_File.Close());
	EXPECT_EQ(ReadFile(CANDIDATE), "kept");
}

TEST_F(CMapDownloadFileTest, PublishReplacesAnExistingTargetAfterSuccessfulClose)
{
	ASSERT_NO_FATAL_FAILURE(WriteOldTarget());
	ASSERT_TRUE(m_File.Open(*m_pStorage, CANDIDATE));
	ASSERT_TRUE(m_File.Write("new", 3));
	ASSERT_TRUE(m_File.Close());
	EXPECT_TRUE(map_download::Publish(*m_pStorage, CANDIDATE, TARGET));
	EXPECT_EQ(ReadFile(TARGET), "new");
	EXPECT_FALSE(m_pStorage->FileExists(CANDIDATE, IStorage::TYPE_SAVE));
}

TEST_F(CMapDownloadFileTest, PublishMissingCandidatePreservesExistingTarget)
{
	ASSERT_NO_FATAL_FAILURE(WriteOldTarget());
	EXPECT_FALSE(map_download::Publish(*m_pStorage, "missing.map", TARGET));
	EXPECT_EQ(ReadFile(TARGET), "old");
}

TEST_F(CMapDownloadFileTest, PublishAlsoWorksWithoutAnExistingTarget)
{
	ASSERT_TRUE(m_File.Open(*m_pStorage, CANDIDATE));
	ASSERT_TRUE(m_File.Write("new", 3));
	ASSERT_TRUE(m_File.Close());
	EXPECT_TRUE(map_download::Publish(*m_pStorage, CANDIDATE, TARGET));
	EXPECT_EQ(ReadFile(TARGET), "new");
}
