#include <base/bytes.h>
#include <base/fs_path.h>

#include <engine/shared/demo.h>
#include <engine/storage.h>

#include <game/client/components/qmclient/race_demo_storage.h>

#include <gtest/gtest.h>
#include <test/support/job_wait.h>
#include <test/test.h>

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

using namespace std::chrono_literals;
using qm_race_demo::CFinalizer;

namespace
{
	using EAttempt = CFinalizer::EAttempt;

	class CExpiryEngine final : public IEngine
	{
	public:
		std::shared_ptr<IJob> m_pJob;
		bool m_Reject = false;
		bool m_ThrowAfterEnqueue = false;

		void Init() override {}
		void AddJob(std::shared_ptr<IJob> pJob) override { m_pJob = std::move(pJob); }
		bool TryAddJob(std::shared_ptr<IJob> pJob) override
		{
			if(m_Reject)
				return false;
			AddJob(std::move(pJob));
			if(m_ThrowAfterEnqueue)
				throw std::bad_alloc();
			return true;
		}
		void ShutdownJobs() override { m_pJob.reset(); }
		void SetAdditionalLogger(std::shared_ptr<ILogger> &&pLogger) override {}

		void RunQueued()
		{
			ASSERT_NE(m_pJob, nullptr);
			CJobPool Pool;
			ASSERT_TRUE(Pool.TryInit(1));
			ASSERT_TRUE(Pool.TryAdd(m_pJob));
			EXPECT_TRUE(WaitForJobFinished(*m_pJob));
			Pool.Shutdown();
			EXPECT_EQ(m_pJob->State(), IJob::STATE_DONE);
		}
	};

	class CObservedStorage : public qm_race_demo::CStorageOperations
	{
	public:
		enum class EFailure
		{
			NONE,
			SCAN_FALSE,
			SCAN_PARTIAL_FALSE,
			SCAN_ALLOCATION,
			SCAN_UNKNOWN,
			OBSERVE_ALLOCATION,
			DESTINATION_ALLOCATION,
			RENAME_FALSE,
			RENAME_ALLOCATION,
			REMOVE_FALSE,
			REMOVE_UNKNOWN,
		};

		EFailure m_Failure = EFailure::NONE;
		std::string m_FailurePath;
		int m_Scans = 0;
		int m_Renames = 0;
		int m_Removes = 0;
		int m_Observed = 0;
		std::function<void()> m_AfterAvailable;
		std::function<void()> m_BeforeRename;
		std::function<void(const char *)> m_BeforeRemove;

		explicit CObservedStorage(IStorage &Storage) :
			CStorageOperations(Storage) {}

		template<typename TVisitor>
		bool Enumerate(const char *pDirectory, int Type, const TVisitor &Visitor)
		{
			++m_Scans;
			if(m_Failure == EFailure::SCAN_FALSE)
				return false;
			return CStorageOperations::Enumerate(pDirectory, Type, [&](const char *pName, bool IsDirectory) {
				const bool Continue = Visitor(pName, IsDirectory);
				if(!Continue || pName != m_FailurePath)
					return Continue;
				if(m_Failure == EFailure::SCAN_PARTIAL_FALSE)
					return false;
				if(m_Failure == EFailure::SCAN_ALLOCATION)
					throw std::bad_alloc();
				if(m_Failure == EFailure::SCAN_UNKNOWN)
					throw 7;
				return true;
			});
		}

		bool DestinationAvailable(const char *pPath, int Type)
		{
			if(m_Failure == EFailure::DESTINATION_ALLOCATION)
				throw std::bad_alloc();
			const bool Available = CStorageOperations::DestinationAvailable(pPath, Type);
			if(Available && m_AfterAvailable)
				m_AfterAvailable();
			return Available;
		}

		bool Rename(const char *pSource, const char *pDestination, int Type)
		{
			++m_Renames;
			if(m_BeforeRename)
				m_BeforeRename();
			if(m_Failure == EFailure::RENAME_FALSE)
				return false;
			if(m_Failure == EFailure::RENAME_ALLOCATION)
				throw std::bad_alloc();
			return CStorageOperations::Rename(pSource, pDestination, Type);
		}

		std::optional<SOldRecord> ObserveRecord(std::string Path)
		{
			++m_Observed;
			if(m_Failure == EFailure::OBSERVE_ALLOCATION)
				throw std::bad_alloc();
			return CStorageOperations::ObserveRecord(std::move(Path));
		}

		bool AllowRemove(const char *pPath)
		{
			++m_Removes;
			if(m_BeforeRemove)
				m_BeforeRemove(pPath);
			if(pPath == m_FailurePath)
			{
				if(m_Failure == EFailure::REMOVE_FALSE)
					return false;
				if(m_Failure == EFailure::REMOVE_UNKNOWN)
					throw 7;
			}
			return true;
		}

		bool Remove(const char *pPath, int Type)
		{
			return AllowRemove(pPath) && CStorageOperations::Remove(pPath, Type);
		}

		bool RemoveRecord(const SOldRecord &Record)
		{
			return AllowRemove(Record.m_Path.c_str()) && CStorageOperations::RemoveRecord(Record);
		}
	};

	class QmRaceDemoStorageIntegration : public ::testing::Test
	{
	protected:
		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage = m_Info.CreateTestStorage();
		CDemoRecorder m_Recorder{nullptr, true};
		CFinalizer m_Finalizer;
		CExpiryEngine m_Engine;
		std::optional<CObservedStorage> m_Operations;
		int m_StopCalls = 0;
		int m_ProgressCalls = 0;
		bool m_StopCompletes = true;
		bool m_RecordingValid = true;
		bool m_StopThrows = false;
		bool m_NotifyThrows = false;
		std::vector<bool> m_Notifications;
		std::function<void()> m_OnProgress;
		std::function<void(bool)> m_OnNotify;
		static constexpr const char *SOURCE = "race/map_tmp_9.demo";
		static constexpr const char *DESTINATION = "race/map_10.000.demo";
		static constexpr const char *OLD = "race/map_20.000.demo";

		void SetUp() override
		{
			ASSERT_NE(m_pStorage, nullptr);
			m_Operations.emplace(*m_pStorage);
		}

		void Write(const char *pPath, const char *pText)
		{
			ASSERT_TRUE(qmclient::media_paths::PrepareWrite(m_pStorage.get(), pPath));
			IOHANDLE File = m_pStorage->OpenFile(pPath, IOFLAG_WRITE, IStorage::TYPE_SAVE_OR_ABSOLUTE);
			ASSERT_NE(File, nullptr);
			EXPECT_EQ(io_write(File, pText, str_length(pText)), static_cast<unsigned>(str_length(pText)));
			EXPECT_EQ(io_close(File), 0);
		}

		std::string Read(const char *pPath)
		{
			IOHANDLE File = m_pStorage->OpenFile(pPath, IOFLAG_READ, IStorage::TYPE_SAVE_OR_ABSOLUTE);
			EXPECT_NE(File, nullptr);
			if(!File)
				return {};
			const int64_t Length = io_length(File);
			std::string Text(Length > 0 ? static_cast<size_t>(Length) : 0, '\0');
			EXPECT_EQ(io_read(File, Text.data(), Text.size()), Text.size());
			EXPECT_EQ(io_close(File), 0);
			return Text;
		}

		bool Exists(const char *pPath)
		{
			return m_pStorage->FileExists(pPath, IStorage::TYPE_SAVE_OR_ABSOLUTE);
		}

		void Prepare()
		{
			Write(SOURCE, "new10");
			Write(OLD, "old20");
			ASSERT_TRUE(m_Finalizer.Queue(SOURCE, "map", "", false, 10000));
		}

		std::string Absolute(const char *pPath)
		{
			const auto Path = (std::filesystem::absolute(fs_path_from_utf8(m_Info.StoragePath())) / fs_path_from_utf8(pPath)).generic_u8string();
			return std::string(reinterpret_cast<const char *>(Path.data()), Path.size());
		}

		CFinalizer::EOutcome Attempt(std::chrono::nanoseconds Now = 0ns, EAttempt Reason = EAttempt::NORMAL, IDemoRecorder *pExpiringRecorder = nullptr)
		{
			return m_Finalizer.Try(Now, *m_Operations, [this]() -> CFinalizer::CStopResult {
					++m_StopCalls;
					if(m_StopThrows)
						throw std::bad_alloc();
					if(!m_StopCompletes)
						return {false, m_RecordingValid};
					if(m_Recorder.IsRecording())
						EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), 0);
					return {!m_Recorder.IsRecording(), m_RecordingValid && !m_Recorder.HasWriteError()}; }, [this]() {
					++m_ProgressCalls;
					if(m_OnProgress)
						m_OnProgress(); }, [this](bool AfterCommit) {
					m_Notifications.push_back(AfterCommit);
					if(m_NotifyThrows)
						throw 7;
					if(m_OnNotify)
						m_OnNotify(AfterCommit); }, Reason, &m_Engine, pExpiringRecorder);
		}

		void TearDown() override
		{
			// 断言提前退出时，避免录像器析构断言掩盖测试的原始失败。
			if(HasFailure() && m_Recorder.IsRecording())
				m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE);
		}

		void BeginBlockedExpiry()
		{
			ASSERT_NO_FATAL_FAILURE(BeginRealRecording(-1, true));
			m_Recorder.RecordTickMarker(100, true);
			m_Recorder.RecordTickMarker(150, true);
			ASSERT_TRUE(m_Recorder.AddDemoMarker(150));
			// 占满同目录的临时目录名，使接管失败但仍能核对原句柄，避免依赖系统锁的差异。
			const std::string Prefix = std::string(SOURCE) + ".saving";
			for(int i = 0; i < 64; ++i)
			{
				const auto Directory = i == 0 ? Prefix : Prefix + "." + std::to_string(i);
				ASSERT_TRUE(m_pStorage->CreateFolder(Directory.c_str(), IStorage::TYPE_SAVE));
			}
			ASSERT_EQ(Attempt(0ns, EAttempt::EXPIRED_PREPARATION, &m_Recorder), CFinalizer::EOutcome::DEFERRED);
			ASSERT_NO_FATAL_FAILURE(m_Engine.RunQueued());
			ASSERT_TRUE(Exists(SOURCE));
			ASSERT_FALSE(m_Recorder.IsRecording());
		}

		void UnblockExpiry()
		{
			ASSERT_TRUE(m_pStorage->RemoveFolder((std::string(SOURCE) + ".saving").c_str(), IStorage::TYPE_SAVE));
		}

		void BeginRealRecording(int Time = 10000, bool Reserve = false)
		{
			const auto Path = m_Finalizer.TemporaryPath("race", "map", 9);
			ASSERT_FALSE(Path.empty());
			ASSERT_TRUE(m_Operations->DestinationAvailable(Path.c_str(), IStorage::TYPE_SAVE));
			ASSERT_TRUE(qmclient::media_paths::PrepareWrite(m_pStorage.get(), Path));
			if(Reserve)
				ASSERT_TRUE(m_Finalizer.ReserveCapture(m_Recorder, Path.c_str()));
			unsigned char MapData = 0;
			ASSERT_EQ(m_Recorder.Start(m_pStorage.get(), Path.c_str(), "test", "map", SHA256_DIGEST{}, 0, "client", 0, &MapData, nullptr, nullptr, nullptr), 0);
			ASSERT_TRUE(m_Recorder.IsRecording());
			ASSERT_TRUE(m_Finalizer.Queue(Path.c_str(), "map", "", false, Time));
		}
	};

	class QmRaceDemoExpiryIntegration : public QmRaceDemoStorageIntegration
	{
	protected:
		void BeginRealRecording(int Time = 10000)
		{
			QmRaceDemoStorageIntegration::BeginRealRecording(Time, true);
		}
	};
}

TEST_F(QmRaceDemoStorageIntegration, NewBestIsPublishedBeforeAnyOldRecordIsRemoved)
{
	Prepare();
	Write("race/map_30.000.demo", "old30");
	m_Operations->m_BeforeRename = [&]() {
		EXPECT_TRUE(Exists(SOURCE));
		EXPECT_TRUE(Exists(OLD));
		EXPECT_TRUE(Exists("race/map_30.000.demo"));
	};
	m_Operations->m_BeforeRemove = [&](const char *) {
		EXPECT_TRUE(Exists(DESTINATION));
		EXPECT_FALSE(Exists(SOURCE));
	};
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::SAVED);
	EXPECT_EQ(Read(DESTINATION), "new10");
	EXPECT_FALSE(Exists(OLD));
	EXPECT_FALSE(Exists("race/map_30.000.demo"));
	EXPECT_TRUE(m_Finalizer.CanStartCapture());
}

TEST_F(QmRaceDemoStorageIntegration, ClosedInvalidRecordingKeepsCaptureAndPreviousBest)
{
	Prepare();
	m_RecordingValid = false;
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::RETRY);
	EXPECT_EQ(Read(SOURCE), "new10");
	EXPECT_EQ(Read(OLD), "old20");
	EXPECT_FALSE(Exists(DESTINATION));
	EXPECT_EQ(m_Operations->m_Scans, 0);
	EXPECT_EQ(m_Operations->m_Renames, 0);
	EXPECT_EQ(m_Operations->m_Removes, 0);
	EXPECT_TRUE(m_Finalizer.Pending());
}

TEST_F(QmRaceDemoStorageIntegration, LaterHealthyStopCannotClearThisCapturesFailure)
{
	Prepare();
	m_RecordingValid = false;
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::RETRY);
	m_RecordingValid = true;
	EXPECT_EQ(Attempt(1s), CFinalizer::EOutcome::RETRY);
	EXPECT_EQ(Attempt(2s, EAttempt::SHUTDOWN), CFinalizer::EOutcome::RETRY);
	EXPECT_EQ(Read(SOURCE), "new10");
	EXPECT_EQ(Read(OLD), "old20");
	EXPECT_EQ(m_Operations->m_Scans, 0);
	EXPECT_EQ(m_Notifications, std::vector<bool>{false});
}

TEST_F(QmRaceDemoStorageIntegration, InvalidStateBeforeStopCompletionRemainsLatched)
{
	Prepare();
	m_StopCompletes = false;
	m_RecordingValid = false;
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::RETRY);
	m_StopCompletes = true;
	m_RecordingValid = true;
	EXPECT_EQ(Attempt(1s), CFinalizer::EOutcome::RETRY);
	EXPECT_TRUE(Exists(SOURCE));
	EXPECT_TRUE(Exists(OLD));
	EXPECT_EQ(m_Operations->m_Scans, 0);
}

TEST_F(QmRaceDemoStorageIntegration, UnfinishedInvalidCaptureCanStillBeDiscarded)
{
	Write(SOURCE, "broken");
	Write(OLD, "keep");
	ASSERT_TRUE(m_Finalizer.Queue(SOURCE, "map", "", false, 0));
	m_RecordingValid = false;
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::DISCARDED);
	EXPECT_FALSE(Exists(SOURCE));
	EXPECT_EQ(Read(OLD), "keep");
	EXPECT_TRUE(m_Finalizer.CanStartCapture());
}

TEST_F(QmRaceDemoStorageIntegration, NewRequestDoesNotInheritDiscardedCapturesFailure)
{
	Write(SOURCE, "broken");
	ASSERT_TRUE(m_Finalizer.Queue(SOURCE, "map", "", false, 0));
	m_RecordingValid = false;
	ASSERT_EQ(Attempt(), CFinalizer::EOutcome::DISCARDED);
	Prepare();
	m_RecordingValid = true;
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::SAVED);
	EXPECT_EQ(Read(DESTINATION), "new10");
}

TEST_F(QmRaceDemoStorageIntegration, BetterExistingRecordKeepsItsContentsAndDiscardsCapture)
{
	Write(SOURCE, "new10");
	Write("race/map_5.000.demo", "best5");
	ASSERT_TRUE(m_Finalizer.Queue(SOURCE, "map", "", false, 10000));
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::DISCARDED);
	EXPECT_EQ(Read("race/map_5.000.demo"), "best5");
	EXPECT_FALSE(Exists(SOURCE));
	EXPECT_FALSE(Exists(DESTINATION));
	EXPECT_EQ(m_Operations->m_Renames, 0);
}

TEST_F(QmRaceDemoStorageIntegration, UnfinishedCaptureIsRemovedWithoutEnumeratingRecords)
{
	Write(SOURCE, "unfinished");
	Write(OLD, "keep");
	ASSERT_TRUE(m_Finalizer.Queue(SOURCE, "", "", false, 0));
	m_Operations->m_Failure = CObservedStorage::EFailure::SCAN_FALSE;
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::DISCARDED);
	EXPECT_EQ(m_Operations->m_Scans, 0);
	EXPECT_FALSE(Exists(SOURCE));
	EXPECT_EQ(Read(OLD), "keep");
}

TEST_F(QmRaceDemoStorageIntegration, ExpiryNeverQueuesRemovalUntilRecorderStops)
{
	Write(SOURCE, "open");
	ASSERT_TRUE(m_Finalizer.Queue(SOURCE, "", "", false, -1));
	m_StopCompletes = false;
	EXPECT_EQ(Attempt(0ns, EAttempt::EXPIRED_PREPARATION), CFinalizer::EOutcome::RETRY);
	EXPECT_EQ(m_Engine.m_pJob, nullptr);
	EXPECT_FALSE(m_Finalizer.RemovingExpiredPreparation());
	EXPECT_EQ(Read(SOURCE), "open");
	m_StopCompletes = true;
	EXPECT_EQ(Attempt(999ms), CFinalizer::EOutcome::DEFERRED);
	EXPECT_EQ(Attempt(1s), CFinalizer::EOutcome::DISCARDED);
	EXPECT_FALSE(Exists(SOURCE));
	EXPECT_EQ(m_Notifications, std::vector<bool>{false});
}

TEST_F(QmRaceDemoStorageIntegration, ExpiryCannotDiscardATimedCapture)
{
	Prepare();
	ASSERT_EQ(Attempt(0ns, EAttempt::EXPIRED_PREPARATION), CFinalizer::EOutcome::SAVED);
	EXPECT_EQ(m_Engine.m_pJob, nullptr);
	EXPECT_EQ(Read(DESTINATION), "new10");
	EXPECT_FALSE(Exists(SOURCE));
	EXPECT_FALSE(Exists(OLD));
	EXPECT_TRUE(m_Finalizer.CanStartCapture());
}

TEST_F(QmRaceDemoStorageIntegration, ExpiryStopsRecordingBeforeWorkerDeletesOnlyTheTemporaryFile)
{
	Write(OLD, "best");
	// 兼容仅交接已关闭路径的调用方，真实竞速录制的句柄交接另测。
	BeginRealRecording(-1);
	ASSERT_EQ(Attempt(0ns, EAttempt::EXPIRED_PREPARATION), CFinalizer::EOutcome::DEFERRED);
	ASSERT_FALSE(m_Recorder.IsRecording());
	EXPECT_TRUE(Exists(SOURCE));
	EXPECT_TRUE(m_Finalizer.RemovingExpiredPreparation());
	EXPECT_FALSE(m_Finalizer.CanStartCapture());
	EXPECT_EQ(Attempt(2s), CFinalizer::EOutcome::DEFERRED);
	ASSERT_NO_FATAL_FAILURE(m_Engine.RunQueued());
	EXPECT_FALSE(Exists(SOURCE));
	EXPECT_EQ(Attempt(2s), CFinalizer::EOutcome::DISCARDED);
	EXPECT_EQ(m_StopCalls, 1);
	EXPECT_TRUE(m_Finalizer.CanStartCapture());
	EXPECT_EQ(Read(OLD), "best");
	EXPECT_TRUE(m_Notifications.empty());
}

TEST_F(QmRaceDemoExpiryIntegration, TemporarySelectionPreservesFilesFromAnEarlierProcess)
{
	ASSERT_NO_FATAL_FAILURE(Write(SOURCE, "previous"));
	ASSERT_NO_FATAL_FAILURE(Write("race/map_tmp_9_1.demo", "another"));
	const auto Path = m_Finalizer.SelectTemporaryPath(*m_Operations, "race", "map", 9);
	EXPECT_EQ(Path, "race/map_tmp_9_2.demo");
	ASSERT_NO_FATAL_FAILURE(BeginRealRecording(-1));
	EXPECT_EQ(m_Recorder.CurrentFilename(), Path);
	EXPECT_TRUE(m_Finalizer.SelectTemporaryPath(*m_Operations, "race", "map", 9).empty());
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::DISCARDED);
	EXPECT_FALSE(Exists(Path.c_str()));
	EXPECT_EQ(Read(SOURCE), "previous");
	EXPECT_EQ(Read("race/map_tmp_9_1.demo"), "another");
}

TEST_F(QmRaceDemoExpiryIntegration, TemporarySelectionResumesAfterABoundedBusyRange)
{
	ASSERT_NO_FATAL_FAILURE(Write(SOURCE, "first"));
	for(int Index = 1; Index < 64; ++Index)
	{
		const auto Name = "race/map_tmp_9_" + std::to_string(Index) + ".demo";
		ASSERT_NO_FATAL_FAILURE(Write(Name.c_str(), "busy"));
	}
	EXPECT_TRUE(m_Finalizer.SelectTemporaryPath(*m_Operations, "race", "map", 9).empty());
	std::string Selected;
	for(int Attempt = 0; Attempt < 64 && Selected.empty(); ++Attempt)
		Selected = m_Finalizer.SelectTemporaryPath(*m_Operations, "race", "map", 9);
	EXPECT_EQ(Selected, "race/map_tmp_9_64.demo");
	EXPECT_EQ(Read(SOURCE), "first");
	EXPECT_EQ(Read("race/map_tmp_9_63.demo"), "busy");
	EXPECT_TRUE(m_Finalizer.SelectTemporaryPath(*m_Operations, "", "map", 9).empty());
	EXPECT_EQ(m_Finalizer.TemporaryPath("race", "map", 9), Selected);
}

TEST_F(QmRaceDemoExpiryIntegration, FileAppearingBeforeOpenIsNeverOverwrittenOrDiscarded)
{
	ASSERT_TRUE(qmclient::media_paths::PrepareWrite(m_pStorage.get(), SOURCE));
	ASSERT_TRUE(m_Finalizer.ReserveCapture(m_Recorder, SOURCE));
	ASSERT_NO_FATAL_FAILURE(Write(SOURCE, "already exists"));
	unsigned char MapData = 0;
	EXPECT_EQ(m_Recorder.Start(m_pStorage.get(), SOURCE, "test", "map", SHA256_DIGEST{}, 0, "client", 0, &MapData, nullptr, nullptr, nullptr), -1);
	ASSERT_FALSE(m_Recorder.IsRecording());
	ASSERT_TRUE(m_Finalizer.Queue(SOURCE, "map", "", false, 0));
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::DISCARDED_CLEANUP_FAILED);
	EXPECT_EQ(Read(SOURCE), "already exists");
	EXPECT_EQ(m_StopCalls, 0);
	ASSERT_NO_FATAL_FAILURE(BeginRealRecording(-1));
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::DISCARDED);
	EXPECT_EQ(Read(SOURCE), "already exists");
}

TEST_F(QmRaceDemoExpiryIntegration, DisconnectClosesACaptureBeforeTheComponentDiscardsIt)
{
	ASSERT_NO_FATAL_FAILURE(BeginRealRecording(-1));
	m_Recorder.RecordTickMarker(100, true);
	ASSERT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), 0);
	ASSERT_TRUE(Exists(SOURCE));
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::DISCARDED);
	EXPECT_EQ(m_StopCalls, 0);
	EXPECT_FALSE(Exists(SOURCE));
	EXPECT_TRUE(m_Notifications.empty());
}

TEST_F(QmRaceDemoExpiryIntegration, DisconnectCannotRemoveAReusedNameOrStopTheNextRecording)
{
	ASSERT_NO_FATAL_FAILURE(BeginRealRecording(-1));
	ASSERT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), 0);
	ASSERT_TRUE(m_pStorage->RenameFile(SOURCE, "race/moved.demo", IStorage::TYPE_SAVE, false));
	unsigned char MapData = 0;
	ASSERT_EQ(m_Recorder.Start(m_pStorage.get(), SOURCE, "test", "map", SHA256_DIGEST{}, 0, "client", 0, &MapData, nullptr, nullptr, nullptr), 0);
	m_Recorder.RecordTickMarker(100, true);
	EXPECT_EQ(Attempt(0ns, EAttempt::SHUTDOWN), CFinalizer::EOutcome::DISCARDED_CLEANUP_FAILED);
	EXPECT_EQ(m_StopCalls, 0);
	EXPECT_TRUE(m_Recorder.IsRecording());
	m_Recorder.RecordTickMarker(150, true);
	EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), 0);
	EXPECT_TRUE(Exists(SOURCE));
	EXPECT_TRUE(Exists("race/moved.demo"));
}

TEST_F(QmRaceDemoExpiryIntegration, CancelAfterExternalMovePreservesBothFiles)
{
	ASSERT_NO_FATAL_FAILURE(BeginRealRecording(0));
	ASSERT_TRUE(m_pStorage->RenameFile(SOURCE, "race/moved.demo", IStorage::TYPE_SAVE, false));
	ASSERT_NO_FATAL_FAILURE(Write(SOURCE, "replacement"));
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::DISCARDED_CLEANUP_FAILED);
	EXPECT_FALSE(m_Recorder.IsRecording());
	EXPECT_EQ(Read(SOURCE), "replacement");
	EXPECT_TRUE(Exists("race/moved.demo"));
}

TEST_F(QmRaceDemoExpiryIntegration, BestTimeDoesNotOverwriteAFileCreatedAfterTheAvailabilityCheck)
{
	ASSERT_NO_FATAL_FAILURE(BeginRealRecording());
	ASSERT_NO_FATAL_FAILURE(Write(OLD, "previous"));
	m_Operations->m_AfterAvailable = [&] { Write(DESTINATION, "concurrent"); };
	ASSERT_EQ(Attempt(), CFinalizer::EOutcome::RETRY);
	EXPECT_TRUE(Exists(SOURCE));
	EXPECT_EQ(Read(DESTINATION), "concurrent");
	EXPECT_EQ(Read(OLD), "previous");
	m_Operations->m_AfterAvailable = nullptr;
	ASSERT_TRUE(m_pStorage->RemoveFile(DESTINATION, IStorage::TYPE_SAVE));
	EXPECT_EQ(Attempt(1s), CFinalizer::EOutcome::SAVED);
	EXPECT_FALSE(Exists(SOURCE));
	EXPECT_FALSE(Exists(OLD));
	EXPECT_TRUE(Exists(DESTINATION));
}

TEST_F(QmRaceDemoExpiryIntegration, BestTimeRetryCannotPublishAReplacementOrRetireThePreviousBest)
{
	ASSERT_NO_FATAL_FAILURE(BeginRealRecording());
	ASSERT_NO_FATAL_FAILURE(Write(OLD, "previous"));
	m_Operations->m_Failure = CObservedStorage::EFailure::SCAN_FALSE;
	ASSERT_EQ(Attempt(), CFinalizer::EOutcome::RETRY);
	ASSERT_FALSE(m_Recorder.IsRecording());
	ASSERT_TRUE(m_pStorage->RenameFile(SOURCE, "race/moved.demo", IStorage::TYPE_SAVE, false));
	ASSERT_NO_FATAL_FAILURE(Write(SOURCE, "replacement"));
	m_Operations->m_Failure = CObservedStorage::EFailure::NONE;
	EXPECT_EQ(Attempt(1s), CFinalizer::EOutcome::DISCARDED_CLEANUP_FAILED);
	EXPECT_EQ(Read(SOURCE), "replacement");
	EXPECT_EQ(Read(OLD), "previous");
	EXPECT_FALSE(Exists(DESTINATION));
	EXPECT_TRUE(Exists("race/moved.demo"));
	EXPECT_EQ(m_StopCalls, 1);
	EXPECT_EQ(m_Notifications, std::vector<bool>{false});
}

TEST_F(QmRaceDemoExpiryIntegration, StaleRequestCannotStopANewRecordingOrRemoveTheOldPath)
{
	Write(SOURCE, "unrelated");
	constexpr const char *pNewRecording = "race/other_tmp_9.demo";
	unsigned char MapData = 0;
	ASSERT_EQ(m_Recorder.Start(m_pStorage.get(), pNewRecording, "test", "other", SHA256_DIGEST{}, 0, "client", 0, &MapData, nullptr, nullptr, nullptr), 0);
	ASSERT_TRUE(m_Finalizer.Queue(SOURCE, "map", "", false, -1));
	EXPECT_EQ(Attempt(0ns, EAttempt::EXPIRED_PREPARATION, &m_Recorder), CFinalizer::EOutcome::DISCARDED_CLEANUP_FAILED);
	EXPECT_TRUE(m_Recorder.IsRecording());
	EXPECT_EQ(m_StopCalls, 0);
	EXPECT_EQ(m_Engine.m_pJob, nullptr);
	EXPECT_EQ(Read(SOURCE), "unrelated");
	EXPECT_TRUE(m_Finalizer.CanStartCapture());
	EXPECT_NE(m_Finalizer.TemporaryPath("race", "map", 9), SOURCE);
	EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), 0);
}

TEST_F(QmRaceDemoExpiryIntegration, SynchronousFallbackChecksFileIdentityWhenTheWorkerIsUnavailable)
{
	constexpr const char *pMoved = "race/moved.demo";
	ASSERT_NO_FATAL_FAILURE(BeginRealRecording(-1));
	ASSERT_TRUE(m_pStorage->RenameFile(SOURCE, pMoved, IStorage::TYPE_SAVE, false));
	ASSERT_NO_FATAL_FAILURE(Write(SOURCE, "replacement"));
	const auto Stop = [] {
		ADD_FAILURE() << "Expiry must not release the handle before verifying the source";
		return CFinalizer::CStopResult{false, false};
	};
	const auto Result = m_Finalizer.Try(0ns, *m_Operations, Stop, [] {}, [](bool) {}, EAttempt::EXPIRED_PREPARATION, nullptr, &m_Recorder);
	EXPECT_EQ(Result, CFinalizer::EOutcome::DISCARDED_CLEANUP_FAILED);
	EXPECT_FALSE(m_Recorder.IsRecording());
	EXPECT_EQ(Read(SOURCE), "replacement");
	EXPECT_TRUE(Exists(pMoved));
	EXPECT_TRUE(m_Finalizer.CanStartCapture());
}

TEST_F(QmRaceDemoExpiryIntegration, TemporaryClaimFailureRetriesOnWorkerAtOneSecond)
{
	ASSERT_NO_FATAL_FAILURE(BeginBlockedExpiry());
	ASSERT_NO_FATAL_FAILURE(UnblockExpiry());
	const auto pFirst = m_Engine.m_pJob;
	EXPECT_EQ(Attempt(999ms), CFinalizer::EOutcome::DEFERRED);
	EXPECT_EQ(m_Engine.m_pJob, pFirst);
	ASSERT_EQ(Attempt(1s), CFinalizer::EOutcome::DEFERRED);
	ASSERT_NE(m_Engine.m_pJob, pFirst);
	EXPECT_TRUE(Exists(SOURCE));
	ASSERT_NO_FATAL_FAILURE(m_Engine.RunQueued());
	EXPECT_FALSE(Exists(SOURCE));
	EXPECT_EQ(Attempt(1001ms), CFinalizer::EOutcome::DISCARDED);
	EXPECT_EQ(m_StopCalls, 0);
	EXPECT_TRUE(m_Notifications.empty());
	ASSERT_NO_FATAL_FAILURE(BeginRealRecording(-1));
	EXPECT_STREQ(m_Recorder.CurrentFilename(), SOURCE);
	EXPECT_EQ(Attempt(2s), CFinalizer::EOutcome::DISCARDED);
}

TEST_F(QmRaceDemoExpiryIntegration, RetryRefusesReplacementAndSealsOnlyTheOriginal)
{
	static constexpr const char *MOVED = "race/moved.demo";
	ASSERT_NO_FATAL_FAILURE(BeginBlockedExpiry());
	ASSERT_EQ(Attempt(1s), CFinalizer::EOutcome::DEFERRED);
	ASSERT_NO_FATAL_FAILURE(UnblockExpiry());
	ASSERT_TRUE(m_pStorage->RenameFile(SOURCE, MOVED, IStorage::TYPE_SAVE, false));
	Write(SOURCE, "replacement");
	ASSERT_NO_FATAL_FAILURE(m_Engine.RunQueued());
	EXPECT_EQ(Attempt(1001ms), CFinalizer::EOutcome::DISCARDED_CLEANUP_FAILED);
	EXPECT_EQ(Attempt(3s), CFinalizer::EOutcome::IDLE);
	EXPECT_EQ(Read(SOURCE), "replacement");
	EXPECT_EQ(m_Notifications, std::vector<bool>{true});
	CDemoPlayer Player(nullptr, nullptr, false);
	CDemoHeader Header{};
	CTimelineMarkers Markers{};
	CMapInfo MapInfo{};
	ASSERT_TRUE(Player.GetDemoInfo(m_pStorage.get(), MOVED, IStorage::TYPE_SAVE, &Header, &Markers, &MapInfo));
	EXPECT_EQ(bytes_be_to_uint(Header.m_aLength), 1U);
	EXPECT_EQ(bytes_be_to_uint(Markers.m_aTimelineMarkers[0]), 150U);
}

TEST_F(QmRaceDemoExpiryIntegration, PersistentClaimFailureSealsWhenTheNextCaptureNeedsThePath)
{
	ASSERT_NO_FATAL_FAILURE(BeginBlockedExpiry());
	ASSERT_EQ(Attempt(1s), CFinalizer::EOutcome::DEFERRED);
	ASSERT_NO_FATAL_FAILURE(m_Engine.RunQueued());
	const auto pSecond = m_Engine.m_pJob;
	EXPECT_EQ(Attempt(1999ms), CFinalizer::EOutcome::DEFERRED);
	EXPECT_EQ(m_Engine.m_pJob, pSecond);
	ASSERT_EQ(Attempt(2s), CFinalizer::EOutcome::DEFERRED);
	ASSERT_NE(m_Engine.m_pJob, pSecond);
	ASSERT_NO_FATAL_FAILURE(m_Engine.RunQueued());
	EXPECT_EQ(Attempt(2001ms), CFinalizer::EOutcome::DEFERRED);
	ASSERT_EQ(Attempt(3s), CFinalizer::EOutcome::DEFERRED);
	ASSERT_NO_FATAL_FAILURE(m_Engine.RunQueued());
	EXPECT_EQ(Attempt(3001ms), CFinalizer::EOutcome::DEFERRED);
	EXPECT_EQ(Attempt(3002ms, EAttempt::BEFORE_CAPTURE), CFinalizer::EOutcome::DISCARDED_CLEANUP_FAILED);
	ASSERT_NO_FATAL_FAILURE(UnblockExpiry());
	EXPECT_EQ(Attempt(3003ms), CFinalizer::EOutcome::IDLE);
	EXPECT_EQ(Attempt(4s, EAttempt::SHUTDOWN), CFinalizer::EOutcome::IDLE);
	EXPECT_TRUE(m_Finalizer.CanStartCapture());
	EXPECT_EQ(m_Notifications, std::vector<bool>{true});
	CDemoPlayer Player(nullptr, nullptr, false);
	CDemoHeader Header{};
	CTimelineMarkers Markers{};
	CMapInfo MapInfo{};
	ASSERT_TRUE(Player.GetDemoInfo(m_pStorage.get(), SOURCE, IStorage::TYPE_SAVE, &Header, &Markers, &MapInfo));
	EXPECT_EQ(bytes_be_to_uint(Header.m_aLength), 1U);
	EXPECT_EQ(bytes_be_to_uint(Markers.m_aTimelineMarkers[0]), 150U);

	const std::string First = Read(SOURCE);
	ASSERT_FALSE(First.empty());
	ASSERT_NO_FATAL_FAILURE(BeginRealRecording());
	const std::string Second = m_Recorder.CurrentFilename();
	EXPECT_EQ(Second, "race/map_tmp_9_1.demo");
	m_Recorder.RecordTickMarker(300, true);
	m_Recorder.RecordTickMarker(450, true);
	ASSERT_EQ(Attempt(5s), CFinalizer::EOutcome::SAVED);
	EXPECT_FALSE(Exists(Second.c_str()));
	EXPECT_EQ(Read(SOURCE), First);
	ASSERT_TRUE(Player.GetDemoInfo(m_pStorage.get(), DESTINATION, IStorage::TYPE_SAVE, &Header, &Markers, &MapInfo));
	EXPECT_EQ(bytes_be_to_uint(Header.m_aLength), 3U);
	EXPECT_EQ(m_Finalizer.TemporaryPath("race", "other", 9), "race/other_tmp_9_1.demo");
}

TEST_F(QmRaceDemoExpiryIntegration, BeforeCaptureCompletesClaimRetryWithoutWaitingForTheDeadline)
{
	ASSERT_NO_FATAL_FAILURE(BeginBlockedExpiry());
	ASSERT_NO_FATAL_FAILURE(UnblockExpiry());
	const auto pFirst = m_Engine.m_pJob;
	EXPECT_EQ(Attempt(20ms, EAttempt::BEFORE_CAPTURE), CFinalizer::EOutcome::DISCARDED);
	EXPECT_EQ(m_Engine.m_pJob, pFirst);
	EXPECT_FALSE(Exists(SOURCE));
	EXPECT_TRUE(m_Notifications.empty());
}

TEST_F(QmRaceDemoExpiryIntegration, ShutdownTakesQueuedRetryBeforeLateWorkerCanTouchANewFile)
{
	ASSERT_NO_FATAL_FAILURE(BeginBlockedExpiry());
	ASSERT_EQ(Attempt(1s), CFinalizer::EOutcome::DEFERRED);
	ASSERT_NO_FATAL_FAILURE(UnblockExpiry());
	ASSERT_EQ(Attempt(1001ms, EAttempt::SHUTDOWN), CFinalizer::EOutcome::DISCARDED);
	ASSERT_FALSE(Exists(SOURCE));
	Write(SOURCE, "new");
	ASSERT_NO_FATAL_FAILURE(m_Engine.RunQueued());
	EXPECT_EQ(Read(SOURCE), "new");
	EXPECT_TRUE(m_Notifications.empty());
}

TEST_F(QmRaceDemoExpiryIntegration, ThrowAfterRetryEnqueueDoesNotRepeatTheRemoval)
{
	ASSERT_NO_FATAL_FAILURE(BeginBlockedExpiry());
	ASSERT_NO_FATAL_FAILURE(UnblockExpiry());
	m_Engine.m_ThrowAfterEnqueue = true;
	ASSERT_EQ(Attempt(1s), CFinalizer::EOutcome::DISCARDED);
	ASSERT_FALSE(Exists(SOURCE));
	Write(SOURCE, "new");
	ASSERT_NO_FATAL_FAILURE(m_Engine.RunQueued());
	EXPECT_EQ(Read(SOURCE), "new");
	EXPECT_TRUE(m_Notifications.empty());
}

TEST_F(QmRaceDemoExpiryIntegration, ExpiredWorkerSealsTheMovedFileAndNeverRetriesAtTheReusedName)
{
	static constexpr const char *MOVED = "race/moved.demo";
	ASSERT_NO_FATAL_FAILURE(BeginRealRecording(-1));
	m_Recorder.RecordTickMarker(100, true);
	m_Recorder.RecordTickMarker(150, true);
	ASSERT_TRUE(m_Recorder.AddDemoMarker(150));
	EXPECT_FALSE(m_Recorder.DetachExpiredPreparation(OLD));
	EXPECT_TRUE(m_Recorder.IsRecording());
	ASSERT_EQ(Attempt(0ns, EAttempt::EXPIRED_PREPARATION, &m_Recorder), CFinalizer::EOutcome::DEFERRED);
	EXPECT_FALSE(m_Recorder.IsRecording());
	EXPECT_FALSE(m_Recorder.DetachExpiredPreparation(SOURCE));
	m_Recorder.RecordTickMarker(200, true);
	ASSERT_TRUE(m_pStorage->RenameFile(SOURCE, MOVED, IStorage::TYPE_SAVE, false));
	Write(SOURCE, "replacement");
	ASSERT_NO_FATAL_FAILURE(m_Engine.RunQueued());

	EXPECT_EQ(Attempt(2s), CFinalizer::EOutcome::DISCARDED_CLEANUP_FAILED);
	EXPECT_FALSE(m_Finalizer.Pending());
	EXPECT_TRUE(m_Finalizer.CanStartCapture());
	EXPECT_EQ(Attempt(3s), CFinalizer::EOutcome::IDLE);
	EXPECT_EQ(Attempt(4s, EAttempt::SHUTDOWN), CFinalizer::EOutcome::IDLE);
	EXPECT_EQ(m_Notifications, std::vector<bool>{true});
	EXPECT_FALSE(m_Operations->DestinationAvailable(SOURCE, IStorage::TYPE_SAVE));
	EXPECT_EQ(Read(SOURCE), "replacement");
	EXPECT_FALSE(m_Recorder.HasWriteError());
	CDemoPlayer Player(nullptr, nullptr, false);
	CDemoHeader Header{};
	CTimelineMarkers Markers{};
	CMapInfo MapInfo{};
	ASSERT_TRUE(Player.GetDemoInfo(m_pStorage.get(), MOVED, IStorage::TYPE_SAVE, &Header, &Markers, &MapInfo));
	EXPECT_EQ(bytes_be_to_uint(Header.m_aLength), 1U);
	EXPECT_EQ(bytes_be_to_uint(Markers.m_aNumTimelineMarkers), 1U);
	EXPECT_EQ(bytes_be_to_uint(Markers.m_aTimelineMarkers[0]), 150U);
}

TEST_F(QmRaceDemoExpiryIntegration, BeforeCaptureWillNotRemoveAnUnrelatedFileAtTheTemporaryName)
{
	ASSERT_NO_FATAL_FAILURE(BeginRealRecording(-1));
	ASSERT_EQ(Attempt(0ns, EAttempt::EXPIRED_PREPARATION, &m_Recorder), CFinalizer::EOutcome::DEFERRED);
	ASSERT_TRUE(m_pStorage->RenameFile(SOURCE, "race/moved.demo", IStorage::TYPE_SAVE, false));
	Write(SOURCE, "replacement");
	EXPECT_EQ(Attempt(2s, EAttempt::BEFORE_CAPTURE), CFinalizer::EOutcome::DISCARDED_CLEANUP_FAILED);
	EXPECT_FALSE(m_Operations->DestinationAvailable(SOURCE, IStorage::TYPE_SAVE));
	EXPECT_TRUE(m_Finalizer.CanStartCapture());
	ASSERT_NO_FATAL_FAILURE(m_Engine.RunQueued());
	EXPECT_EQ(Attempt(3s), CFinalizer::EOutcome::IDLE);
	EXPECT_EQ(Read(SOURCE), "replacement");
	EXPECT_TRUE(Exists("race/moved.demo"));
	EXPECT_EQ(m_Notifications, std::vector<bool>{true});
}

TEST_F(QmRaceDemoExpiryIntegration, EachReplacedCaptureAdvancesOnlyItsOwnFinalizer)
{
	ASSERT_NO_FATAL_FAILURE(BeginRealRecording(-1));
	ASSERT_STREQ(m_Recorder.CurrentFilename(), SOURCE);
	ASSERT_EQ(Attempt(0ns, EAttempt::EXPIRED_PREPARATION, &m_Recorder), CFinalizer::EOutcome::DEFERRED);
	ASSERT_TRUE(m_pStorage->RenameFile(SOURCE, "race/first.demo", IStorage::TYPE_SAVE, false));
	Write(SOURCE, "first replacement");
	ASSERT_NO_FATAL_FAILURE(m_Engine.RunQueued());
	ASSERT_EQ(Attempt(1s), CFinalizer::EOutcome::DISCARDED_CLEANUP_FAILED);

	ASSERT_NO_FATAL_FAILURE(BeginRealRecording(-1));
	const std::string Second = m_Recorder.CurrentFilename();
	ASSERT_EQ(Second, "race/map_tmp_9_1.demo");
	ASSERT_EQ(Attempt(2s, EAttempt::EXPIRED_PREPARATION, &m_Recorder), CFinalizer::EOutcome::DEFERRED);
	ASSERT_TRUE(m_pStorage->RenameFile(Second.c_str(), "race/second.demo", IStorage::TYPE_SAVE, false));
	Write(Second.c_str(), "second replacement");
	ASSERT_NO_FATAL_FAILURE(m_Engine.RunQueued());
	ASSERT_EQ(Attempt(3s), CFinalizer::EOutcome::DISCARDED_CLEANUP_FAILED);
	EXPECT_EQ(m_Finalizer.TemporaryPath("race", "map", 9), "race/map_tmp_9_2.demo");
	EXPECT_EQ(CFinalizer{}.TemporaryPath("race", "map", 9), SOURCE);
	EXPECT_EQ(Read(SOURCE), "first replacement");
	EXPECT_EQ(Read(Second.c_str()), "second replacement");
}

TEST_F(QmRaceDemoExpiryIntegration, ExpiryLeavesHeaderUntouchedUntilTheJobRuns)
{
	Write(OLD, "best");
	ASSERT_NO_FATAL_FAILURE(BeginRealRecording(-1));
	m_Recorder.RecordTickMarker(100, true);
	m_Recorder.RecordTickMarker(150, true);
	ASSERT_TRUE(m_Recorder.AddDemoMarker(150));
	ASSERT_TRUE(m_Recorder.FlushForPlayback());
	const std::string Before = Read(SOURCE);
	ASSERT_FALSE(Before.empty());
	ASSERT_EQ(Attempt(0ns, EAttempt::EXPIRED_PREPARATION, &m_Recorder), CFinalizer::EOutcome::DEFERRED);
	EXPECT_FALSE(m_Recorder.IsRecording());
	EXPECT_EQ(Attempt(2s), CFinalizer::EOutcome::DEFERRED);
	EXPECT_EQ(Read(SOURCE), Before);
	EXPECT_FALSE(m_Finalizer.CanStartCapture());
	ASSERT_NO_FATAL_FAILURE(m_Engine.RunQueued());
	EXPECT_FALSE(Exists(SOURCE));
	EXPECT_EQ(Attempt(2s), CFinalizer::EOutcome::DISCARDED);
	EXPECT_FALSE(m_Recorder.HasWriteError());
	EXPECT_EQ(Read(OLD), "best");
	EXPECT_TRUE(m_Notifications.empty());
}

TEST_F(QmRaceDemoExpiryIntegration, BeforeCaptureFinishesDetachedFileOnceBeforeReusingThePath)
{
	ASSERT_NO_FATAL_FAILURE(BeginRealRecording(-1));
	ASSERT_EQ(Attempt(0ns, EAttempt::EXPIRED_PREPARATION, &m_Recorder), CFinalizer::EOutcome::DEFERRED);
	ASSERT_EQ(Attempt(1ms, EAttempt::BEFORE_CAPTURE), CFinalizer::EOutcome::DISCARDED);
	ASSERT_FALSE(Exists(SOURCE));
	ASSERT_NO_FATAL_FAILURE(BeginRealRecording(-1));
	m_Recorder.RecordTickMarker(100, true);
	ASSERT_TRUE(m_Recorder.FlushForPlayback());
	const auto Before = Read(SOURCE);
	ASSERT_NO_FATAL_FAILURE(m_Engine.RunQueued());
	EXPECT_EQ(Read(SOURCE), Before);
	EXPECT_TRUE(m_Recorder.IsRecording());
	EXPECT_EQ(Attempt(2ms), CFinalizer::EOutcome::DISCARDED);
}

TEST_F(QmRaceDemoExpiryIntegration, DetachedStopSurvivesQueueExceptionAndLateExecution)
{
	ASSERT_NO_FATAL_FAILURE(BeginRealRecording(-1));
	m_Engine.m_ThrowAfterEnqueue = true;
	ASSERT_EQ(Attempt(0ns, EAttempt::EXPIRED_PREPARATION, &m_Recorder), CFinalizer::EOutcome::DISCARDED);
	EXPECT_FALSE(m_Recorder.IsRecording());
	ASSERT_FALSE(Exists(SOURCE));
	Write(SOURCE, "new recording");
	ASSERT_NO_FATAL_FAILURE(m_Engine.RunQueued());
	EXPECT_EQ(Read(SOURCE), "new recording");
	EXPECT_TRUE(m_Notifications.empty());
}

TEST_F(QmRaceDemoExpiryIntegration, ShutdownOfTheOldPreparationLeavesTheNewRecordingWritable)
{
	static constexpr const char *MOVED = "race/moved.demo";
	ASSERT_NO_FATAL_FAILURE(BeginRealRecording(-1));
	m_Recorder.RecordTickMarker(100, true);
	m_Recorder.RecordTickMarker(150, true);
	ASSERT_TRUE(m_Recorder.AddDemoMarker(150));
	ASSERT_EQ(Attempt(0ns, EAttempt::EXPIRED_PREPARATION, &m_Recorder), CFinalizer::EOutcome::DEFERRED);
	ASSERT_TRUE(m_pStorage->RenameFile(SOURCE, MOVED, IStorage::TYPE_SAVE, false));

	// 直接复用引擎录像器，核对旧任务不会关停或改写已打开的新文件。
	unsigned char MapData = 0;
	ASSERT_EQ(m_Recorder.Start(m_pStorage.get(), SOURCE, "test", "map", SHA256_DIGEST{}, 0, "client", 0, &MapData, nullptr, nullptr, nullptr), 0);
	m_Recorder.RecordTickMarker(400, true);
	ASSERT_TRUE(m_Recorder.AddDemoMarker(400));
	ASSERT_EQ(Attempt(1ms, EAttempt::SHUTDOWN), CFinalizer::EOutcome::DISCARDED_CLEANUP_FAILED);
	EXPECT_FALSE(m_Finalizer.Pending());
	ASSERT_NO_FATAL_FAILURE(m_Engine.RunQueued());
	ASSERT_TRUE(m_Recorder.IsRecording());
	m_Recorder.RecordTickMarker(500, true);
	ASSERT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), 0);
	EXPECT_FALSE(m_Recorder.HasWriteError());
	EXPECT_EQ(m_Notifications, std::vector<bool>{true});
	CDemoPlayer Player(nullptr, nullptr, false);
	CDemoHeader Header{};
	CTimelineMarkers Markers{};
	CMapInfo MapInfo{};
	ASSERT_TRUE(Player.GetDemoInfo(m_pStorage.get(), SOURCE, IStorage::TYPE_SAVE, &Header, &Markers, &MapInfo));
	EXPECT_EQ(bytes_be_to_uint(Header.m_aLength), 2U);
	EXPECT_EQ(bytes_be_to_uint(Markers.m_aNumTimelineMarkers), 1U);
	EXPECT_EQ(bytes_be_to_uint(Markers.m_aTimelineMarkers[0]), 400U);
	ASSERT_TRUE(Player.GetDemoInfo(m_pStorage.get(), MOVED, IStorage::TYPE_SAVE, &Header, &Markers, &MapInfo));
	EXPECT_EQ(bytes_be_to_uint(Header.m_aLength), 1U);
	EXPECT_EQ(bytes_be_to_uint(Markers.m_aNumTimelineMarkers), 1U);
	EXPECT_EQ(bytes_be_to_uint(Markers.m_aTimelineMarkers[0]), 150U);
}

TEST_F(QmRaceDemoExpiryIntegration, TimedRecordingPublishesImmediatelyEvenWithAnExpiringRecorder)
{
	ASSERT_NO_FATAL_FAILURE(BeginRealRecording());
	m_Recorder.RecordTickMarker(100, true);
	m_Recorder.RecordTickMarker(150, true);
	ASSERT_EQ(Attempt(0ns, EAttempt::EXPIRED_PREPARATION, &m_Recorder), CFinalizer::EOutcome::SAVED);
	EXPECT_EQ(m_Engine.m_pJob, nullptr);
	EXPECT_FALSE(m_Recorder.IsRecording());
	EXPECT_TRUE(Exists(DESTINATION));
	EXPECT_FALSE(Exists(SOURCE));
	EXPECT_TRUE(m_Finalizer.CanStartCapture());
}

TEST_F(QmRaceDemoStorageIntegration, ReenteringSameMapBeforeWorkerStartsPreservesNewRecording)
{
	Write(SOURCE, "old");
	const std::string Path = Absolute(SOURCE);
	ASSERT_TRUE(m_Finalizer.Queue(Path.c_str(), "", "", false, -1));
	ASSERT_EQ(Attempt(0ns, EAttempt::EXPIRED_PREPARATION), CFinalizer::EOutcome::DEFERRED);
	EXPECT_FALSE(m_Finalizer.Queue(SOURCE, "", "", false, 0));
	ASSERT_EQ(Attempt(1ms, EAttempt::BEFORE_CAPTURE), CFinalizer::EOutcome::DISCARDED);
	ASSERT_TRUE(m_Finalizer.CanStartCapture());
	ASSERT_FALSE(Exists(SOURCE));
	Write(SOURCE, "new");
	ASSERT_NO_FATAL_FAILURE(m_Engine.RunQueued());
	EXPECT_EQ(Read(SOURCE), "new");
	EXPECT_EQ(Attempt(2s), CFinalizer::EOutcome::IDLE);
}

TEST_F(QmRaceDemoStorageIntegration, ShutdownCompletesAnUnscheduledExpiry)
{
	Write(SOURCE, "old");
	ASSERT_TRUE(m_Finalizer.Queue(SOURCE, "", "", false, -1));
	ASSERT_EQ(Attempt(0ns, EAttempt::EXPIRED_PREPARATION), CFinalizer::EOutcome::DEFERRED);
	ASSERT_EQ(Attempt(1ms, EAttempt::SHUTDOWN), CFinalizer::EOutcome::DISCARDED);
	EXPECT_FALSE(Exists(SOURCE));
	EXPECT_FALSE(m_Finalizer.Pending());
	EXPECT_TRUE(m_Notifications.empty());
}

TEST_F(QmRaceDemoStorageIntegration, FailedExpiredRemovalKeepsOriginalRetryDeadline)
{
	Write(OLD, "keep");
	ASSERT_TRUE(m_pStorage->CreateFolder(SOURCE, IStorage::TYPE_SAVE));
	ASSERT_TRUE(m_Finalizer.Queue(SOURCE, "", "", false, -1));
	ASSERT_EQ(Attempt(0ns, EAttempt::EXPIRED_PREPARATION), CFinalizer::EOutcome::DEFERRED);
	ASSERT_NO_FATAL_FAILURE(m_Engine.RunQueued());
	EXPECT_EQ(Attempt(20ms), CFinalizer::EOutcome::RETRY);
	EXPECT_FALSE(m_Finalizer.CanStartCapture());
	EXPECT_EQ(Attempt(999ms), CFinalizer::EOutcome::DEFERRED);
	EXPECT_EQ(Attempt(1s), CFinalizer::EOutcome::RETRY);
	EXPECT_EQ(m_Notifications, std::vector<bool>{false});
	ASSERT_TRUE(m_pStorage->RemoveFolder(SOURCE, IStorage::TYPE_SAVE));
	EXPECT_EQ(Attempt(2s), CFinalizer::EOutcome::DISCARDED);
	EXPECT_TRUE(m_Finalizer.CanStartCapture());
	EXPECT_EQ(Read(OLD), "keep");
}

TEST_F(QmRaceDemoStorageIntegration, ExpiryFallsBackWhenPoolRejectsTheJob)
{
	Write(SOURCE, "old");
	ASSERT_TRUE(m_Finalizer.Queue(SOURCE, "", "", false, -1));
	m_Engine.m_Reject = true;
	EXPECT_EQ(Attempt(0ns, EAttempt::EXPIRED_PREPARATION), CFinalizer::EOutcome::DISCARDED);
	EXPECT_FALSE(Exists(SOURCE));
	EXPECT_TRUE(m_Finalizer.CanStartCapture());
	EXPECT_EQ(m_Engine.m_pJob, nullptr);
}

TEST_F(QmRaceDemoStorageIntegration, QueueExceptionCannotCauseASecondRemoval)
{
	Write(SOURCE, "old");
	ASSERT_TRUE(m_Finalizer.Queue(SOURCE, "", "", false, -1));
	m_Engine.m_ThrowAfterEnqueue = true;
	ASSERT_EQ(Attempt(0ns, EAttempt::EXPIRED_PREPARATION), CFinalizer::EOutcome::DISCARDED);
	ASSERT_FALSE(Exists(SOURCE));
	Write(SOURCE, "another capture");
	ASSERT_NO_FATAL_FAILURE(m_Engine.RunQueued());
	EXPECT_EQ(Read(SOURCE), "another capture");
}

TEST_F(QmRaceDemoStorageIntegration, EmptyRecordSetAcceptsNewCapture)
{
	Write(SOURCE, "first");
	ASSERT_TRUE(m_Finalizer.Queue(SOURCE, "map", "", false, 10000));
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::SAVED);
	EXPECT_EQ(Read(DESTINATION), "first");
}

TEST_F(QmRaceDemoStorageIntegration, NamedCaptureKeepsOtherMapsPlayersAndDirectories)
{
	Write(SOURCE, "newAlpha");
	Write("race/map_20.000_Alpha.demo", "oldAlpha");
	Write("race/map_1.000_Beta.demo", "beta");
	Write("race/map_1.000.demo", "unnamed");
	Write("race/other_1.000_Alpha.demo", "other");
	ASSERT_TRUE(m_pStorage->CreateFolder("race/map_5.000_Alpha.demo", IStorage::TYPE_SAVE));
	ASSERT_TRUE(m_Finalizer.Queue(SOURCE, "map", "Alpha", true, 10000));
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::SAVED);
	EXPECT_EQ(Read("race/map_10.000_Alpha.demo"), "newAlpha");
	EXPECT_FALSE(Exists("race/map_20.000_Alpha.demo"));
	EXPECT_EQ(Read("race/map_1.000_Beta.demo"), "beta");
	EXPECT_EQ(Read("race/map_1.000.demo"), "unnamed");
	EXPECT_EQ(Read("race/other_1.000_Alpha.demo"), "other");
	EXPECT_TRUE(m_pStorage->FolderExists("race/map_5.000_Alpha.demo", IStorage::TYPE_SAVE));
}

TEST_F(QmRaceDemoStorageIntegration, UnnamedCaptureDoesNotCompeteWithNamedRecords)
{
	Prepare();
	Write("race/map_1.000_Alpha.demo", "named");
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::SAVED);
	EXPECT_EQ(Read("race/map_1.000_Alpha.demo"), "named");
	EXPECT_EQ(Read(DESTINATION), "new10");
}

TEST_F(QmRaceDemoStorageIntegration, PendingRequestOwnsNamingAndCannotBeReplaced)
{
	Write(SOURCE, "original");
	char aSource[64];
	str_copy(aSource, SOURCE);
	char aMap[16] = "map";
	char aPlayer[16] = "Alpha";
	ASSERT_TRUE(m_Finalizer.Queue(aSource, aMap, aPlayer, true, 10000));
	str_copy(aSource, "other/tmp.demo");
	str_copy(aMap, "other");
	str_copy(aPlayer, "Beta");
	EXPECT_FALSE(m_Finalizer.Queue(aSource, aMap, aPlayer, false, 5000));
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::SAVED);
	EXPECT_EQ(Read("race/map_10.000_Alpha.demo"), "original");
	EXPECT_FALSE(Exists("other/other_5.000.demo"));
}

TEST_F(QmRaceDemoStorageIntegration, AbsoluteUtf8DirectoryKeepsOriginalStorageScope)
{
	const std::string Source = Absolute("自定义回放/map_tmp_9.demo");
	const std::string Destination = Absolute("自定义回放/map_10.000.demo");
	Write(Source.c_str(), "absolute");
	ASSERT_TRUE(m_Finalizer.Queue(Source.c_str(), "map", "", false, 10000));
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::SAVED);
	EXPECT_EQ(Read(Destination.c_str()), "absolute");
	EXPECT_FALSE(Exists("race/map_10.000.demo"));
}

TEST_F(QmRaceDemoStorageIntegration, NativeEnumerationDistinguishesMissingAndEmptyDirectories)
{
	int Entries = 0;
	const auto Visit = [&](const char *, bool) { ++Entries; return true; };
	EXPECT_FALSE(m_Operations->Enumerate("missing", IStorage::TYPE_SAVE, Visit));
	ASSERT_TRUE(m_pStorage->CreateFolder("empty", IStorage::TYPE_SAVE));
	EXPECT_TRUE(m_Operations->Enumerate("empty", IStorage::TYPE_SAVE, Visit));
	EXPECT_EQ(Entries, 0);
}

TEST_F(QmRaceDemoStorageIntegration, NativeEnumerationRejectsAFileAsDirectory)
{
	Write("blocked", "file");
	EXPECT_FALSE(m_Operations->Enumerate("blocked", IStorage::TYPE_SAVE, [](const char *, bool) { return true; }));
	EXPECT_EQ(Read("blocked"), "file");
}

TEST_F(QmRaceDemoStorageIntegration, FailedScanDoesNotRenameOrDeleteAnything)
{
	Prepare();
	m_Operations->m_Failure = CObservedStorage::EFailure::SCAN_FALSE;
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::RETRY);
	EXPECT_EQ(Read(SOURCE), "new10");
	EXPECT_EQ(Read(OLD), "old20");
	EXPECT_EQ(m_Operations->m_Renames, 0);
	EXPECT_EQ(m_Operations->m_Removes, 0);
	EXPECT_FALSE(m_Finalizer.CanStartCapture());
}

TEST_F(QmRaceDemoStorageIntegration, PartialScanFailureDiscardsPreparedCleanupAndCanRetry)
{
	Prepare();
	m_Operations->m_Failure = CObservedStorage::EFailure::SCAN_PARTIAL_FALSE;
	m_Operations->m_FailurePath = "map_20.000.demo";
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::RETRY);
	EXPECT_GT(m_ProgressCalls, 0);
	EXPECT_TRUE(Exists(SOURCE));
	EXPECT_TRUE(Exists(OLD));
	m_Operations->m_Failure = CObservedStorage::EFailure::NONE;
	EXPECT_EQ(Attempt(1s), CFinalizer::EOutcome::SAVED);
	EXPECT_EQ(Read(DESTINATION), "new10");
}

TEST_F(QmRaceDemoStorageIntegration, AllocationFailureDuringScanPreservesFilesAndReleasesIterator)
{
	Prepare();
	m_Operations->m_Failure = CObservedStorage::EFailure::SCAN_ALLOCATION;
	m_Operations->m_FailurePath = "map_20.000.demo";
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::RETRY);
	EXPECT_EQ(Read(SOURCE), "new10");
	EXPECT_EQ(Read(OLD), "old20");
	m_Operations->m_Failure = CObservedStorage::EFailure::NONE;
	EXPECT_EQ(Attempt(1s), CFinalizer::EOutcome::SAVED);
	EXPECT_FALSE(Exists(OLD));
}

TEST_F(QmRaceDemoStorageIntegration, UnknownScanExceptionDoesNotPublishAPartialObservation)
{
	Prepare();
	m_Operations->m_Failure = CObservedStorage::EFailure::SCAN_UNKNOWN;
	m_Operations->m_FailurePath = "map_20.000.demo";
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::RETRY);
	EXPECT_TRUE(m_Finalizer.Pending());
	EXPECT_TRUE(Exists(SOURCE));
	EXPECT_TRUE(Exists(OLD));
	EXPECT_EQ(m_Operations->m_Removes, 0);
}

TEST_F(QmRaceDemoStorageIntegration, LoadingProgressFailureLeavesAllPreparedFilesUntouched)
{
	Prepare();
	m_OnProgress = [] { throw std::length_error("loading progress"); };
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::RETRY);
	EXPECT_TRUE(Exists(SOURCE));
	EXPECT_TRUE(Exists(OLD));
	m_OnProgress = {};
	EXPECT_EQ(Attempt(1s), CFinalizer::EOutcome::SAVED);
}

TEST_F(QmRaceDemoStorageIntegration, DestinationPreparationFailureKeepsCaptureAndPreviousBest)
{
	Prepare();
	m_Operations->m_Failure = CObservedStorage::EFailure::DESTINATION_ALLOCATION;
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::RETRY);
	EXPECT_EQ(Read(SOURCE), "new10");
	EXPECT_EQ(Read(OLD), "old20");
	EXPECT_EQ(m_Operations->m_Renames, 0);
}

TEST_F(QmRaceDemoStorageIntegration, ExistingDestinationDirectoryIsNotReplaced)
{
	Prepare();
	ASSERT_TRUE(m_pStorage->CreateFolder(DESTINATION, IStorage::TYPE_SAVE));
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::RETRY);
	EXPECT_EQ(m_Operations->m_Renames, 0);
	EXPECT_TRUE(m_pStorage->FolderExists(DESTINATION, IStorage::TYPE_SAVE));
	EXPECT_EQ(Read(SOURCE), "new10");
	EXPECT_EQ(Read(OLD), "old20");
}

TEST_F(QmRaceDemoStorageIntegration, RenameFailureKeepsOldBestAndRetriesTheSameCapture)
{
	Prepare();
	m_Operations->m_Failure = CObservedStorage::EFailure::RENAME_FALSE;
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::RETRY);
	EXPECT_EQ(m_Operations->m_Removes, 0);
	EXPECT_EQ(Read(SOURCE), "new10");
	EXPECT_EQ(Read(OLD), "old20");
	m_Operations->m_Failure = CObservedStorage::EFailure::NONE;
	EXPECT_EQ(Attempt(1s), CFinalizer::EOutcome::SAVED);
	EXPECT_EQ(Read(DESTINATION), "new10");
	EXPECT_FALSE(Exists(SOURCE));
	EXPECT_FALSE(Exists(OLD));
}

TEST_F(QmRaceDemoStorageIntegration, RenameExceptionCannotTriggerCleanup)
{
	Prepare();
	m_Operations->m_Failure = CObservedStorage::EFailure::RENAME_ALLOCATION;
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::RETRY);
	EXPECT_EQ(m_Operations->m_Removes, 0);
	EXPECT_TRUE(Exists(SOURCE));
	EXPECT_TRUE(Exists(OLD));
}

TEST_F(QmRaceDemoStorageIntegration, StopMustCompleteBeforeAnyDirectoryOrFileOperation)
{
	Prepare();
	m_StopCompletes = false;
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::RETRY);
	EXPECT_EQ(m_Operations->m_Scans, 0);
	EXPECT_EQ(m_Operations->m_Removes, 0);
	EXPECT_EQ(m_Operations->m_Renames, 0);
	EXPECT_TRUE(Exists(SOURCE));
}

TEST_F(QmRaceDemoStorageIntegration, StopExceptionKeepsTheRealRecorderAndCaptureForRetry)
{
	BeginRealRecording();
	Write(OLD, "old20");
	m_StopThrows = true;
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::RETRY);
	EXPECT_TRUE(m_Recorder.IsRecording());
	EXPECT_TRUE(Exists(OLD));
	m_StopThrows = false;
	EXPECT_EQ(Attempt(1s), CFinalizer::EOutcome::SAVED);
	EXPECT_FALSE(m_Recorder.IsRecording());
	EXPECT_TRUE(Exists(DESTINATION));
	EXPECT_FALSE(Exists(OLD));
}

TEST_F(QmRaceDemoStorageIntegration, RealRecorderIsStoppedBeforeItsCompletedFileIsPublished)
{
	BeginRealRecording();
	m_Operations->m_BeforeRename = [&] { EXPECT_FALSE(m_Recorder.IsRecording()); };
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::SAVED);
	EXPECT_FALSE(m_Recorder.IsRecording());
	EXPECT_FALSE(Read(DESTINATION).empty());
	EXPECT_FALSE(Exists(SOURCE));
}

TEST_F(QmRaceDemoStorageIntegration, RetryKeepsOneSecondBoundaryAndReportsFailureOnlyOnce)
{
	Prepare();
	m_Operations->m_Failure = CObservedStorage::EFailure::RENAME_FALSE;
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::RETRY);
	EXPECT_EQ(Attempt(999ms), CFinalizer::EOutcome::DEFERRED);
	EXPECT_EQ(m_StopCalls, 1);
	EXPECT_EQ(Attempt(1s), CFinalizer::EOutcome::RETRY);
	EXPECT_EQ(m_StopCalls, 2);
	EXPECT_EQ(m_Notifications, std::vector<bool>{false});
	m_Operations->m_Failure = CObservedStorage::EFailure::NONE;
	EXPECT_EQ(Attempt(2s), CFinalizer::EOutcome::SAVED);
	EXPECT_EQ(Attempt(3s), CFinalizer::EOutcome::IDLE);
	EXPECT_EQ(m_Operations->m_Renames, 3);
}

TEST_F(QmRaceDemoStorageIntegration, ShutdownCanForceOneAttemptBeforeRetryDeadline)
{
	Prepare();
	m_Operations->m_Failure = CObservedStorage::EFailure::RENAME_FALSE;
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::RETRY);
	m_Operations->m_Failure = CObservedStorage::EFailure::NONE;
	EXPECT_EQ(Attempt(1ns, EAttempt::SHUTDOWN), CFinalizer::EOutcome::SAVED);
	EXPECT_EQ(m_StopCalls, 2);
	EXPECT_TRUE(m_Finalizer.CanStartCapture());
}

TEST_F(QmRaceDemoStorageIntegration, FailedDiscardRetainsTemporaryFileAndExistingBetterRecord)
{
	Write(SOURCE, "new10");
	Write("race/map_5.000.demo", "best5");
	ASSERT_TRUE(m_Finalizer.Queue(SOURCE, "map", "", false, 10000));
	m_Operations->m_Failure = CObservedStorage::EFailure::REMOVE_FALSE;
	m_Operations->m_FailurePath = SOURCE;
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::RETRY);
	EXPECT_TRUE(m_Finalizer.Pending());
	EXPECT_EQ(Read(SOURCE), "new10");
	EXPECT_EQ(Read("race/map_5.000.demo"), "best5");
	m_Operations->m_Failure = CObservedStorage::EFailure::NONE;
	EXPECT_EQ(Attempt(1s), CFinalizer::EOutcome::DISCARDED);
	EXPECT_FALSE(Exists(SOURCE));
}

TEST_F(QmRaceDemoStorageIntegration, OldRecordReplacedBetweenScanAndPublicationIsNotRemoved)
{
	ASSERT_NO_FATAL_FAILURE(BeginRealRecording(10000, true));
	ASSERT_NO_FATAL_FAILURE(Write(OLD, "original"));
	m_Operations->m_AfterAvailable = [&] {
		ASSERT_EQ(m_Operations->m_Observed, 1);
		ASSERT_TRUE(m_pStorage->RenameFile(OLD, "race/moved.demo", IStorage::TYPE_SAVE, false));
		ASSERT_NO_FATAL_FAILURE(Write(OLD, "replacement"));
	};
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::SAVED_CLEANUP_FAILED);
	EXPECT_TRUE(Exists(DESTINATION));
	EXPECT_FALSE(Exists(SOURCE));
	EXPECT_EQ(Read("race/moved.demo"), "original");
	EXPECT_EQ(Read(OLD), "replacement");
	EXPECT_EQ(m_Notifications, std::vector<bool>{true});
	EXPECT_EQ(Attempt(1s), CFinalizer::EOutcome::IDLE);
}

TEST_F(QmRaceDemoStorageIntegration, CleanupRechecksEachOldRecordAndContinuesAfterReplacement)
{
	Prepare();
	ASSERT_NO_FATAL_FAILURE(Write("race/map_30.000.demo", "old30"));
	m_Operations->m_BeforeRemove = [&](const char *pPath) {
		if(str_comp(pPath, OLD) != 0)
			return;
		EXPECT_EQ(Read(DESTINATION), "new10");
		ASSERT_TRUE(m_pStorage->RenameFile(OLD, "race/moved.demo", IStorage::TYPE_SAVE, false));
		ASSERT_NO_FATAL_FAILURE(Write(OLD, "replacement"));
	};
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::SAVED_CLEANUP_FAILED);
	EXPECT_EQ(Read(DESTINATION), "new10");
	EXPECT_EQ(Read(OLD), "replacement");
	EXPECT_EQ(Read("race/moved.demo"), "old20");
	EXPECT_FALSE(Exists("race/map_30.000.demo"));
	EXPECT_EQ(m_Operations->m_Renames, 1);
	EXPECT_FALSE(m_Finalizer.Pending());
}

TEST_F(QmRaceDemoStorageIntegration, FailedOldRecordPreparationCannotBlockTheNewBest)
{
	Prepare();
	m_Operations->m_Failure = CObservedStorage::EFailure::OBSERVE_ALLOCATION;
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::SAVED_CLEANUP_FAILED);
	EXPECT_EQ(Read(DESTINATION), "new10");
	EXPECT_EQ(Read(OLD), "old20");
	EXPECT_EQ(m_Operations->m_Removes, 0);
	EXPECT_EQ(m_Notifications, std::vector<bool>{true});
	EXPECT_EQ(Attempt(1s), CFinalizer::EOutcome::IDLE);
}

TEST_F(QmRaceDemoStorageIntegration, LargeHistoryLimitsRetainedIdentitiesAndPublishesTheBest)
{
	constexpr int Records = 64;
	ASSERT_NO_FATAL_FAILURE(BeginRealRecording(10000, true));
	const auto Path = [](int Index) { return "race/map_" + std::to_string(20 + Index) + ".000.demo"; };
	for(int Index = 0; Index < Records; ++Index)
		ASSERT_NO_FATAL_FAILURE(Write(Path(Index).c_str(), "old"));
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::SAVED_CLEANUP_FAILED);
	EXPECT_TRUE(Exists(DESTINATION));
	EXPECT_FALSE(Exists(SOURCE));
	EXPECT_GT(m_Operations->m_Observed, 0);
	EXPECT_LT(m_Operations->m_Observed, Records);
	EXPECT_EQ(m_Operations->m_Removes, m_Operations->m_Observed);
	int Remaining = 0;
	for(int Index = 0; Index < Records; ++Index)
	{
		const auto Filename = Path(Index);
		if(Exists(Filename.c_str()))
		{
			++Remaining;
			EXPECT_EQ(Read(Filename.c_str()), "old");
		}
	}
	EXPECT_EQ(Remaining, Records - m_Operations->m_Removes);
	EXPECT_TRUE(m_Finalizer.CanStartCapture());
	EXPECT_EQ(m_Notifications, std::vector<bool>{true});
}

TEST_F(QmRaceDemoStorageIntegration, CleanupFailureDoesNotReplaySaveAndStillRemovesOtherOldRecords)
{
	Prepare();
	Write("race/map_30.000.demo", "old30");
	m_Operations->m_Failure = CObservedStorage::EFailure::REMOVE_FALSE;
	m_Operations->m_FailurePath = OLD;
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::SAVED_CLEANUP_FAILED);
	EXPECT_EQ(Read(DESTINATION), "new10");
	EXPECT_EQ(Read(OLD), "old20");
	EXPECT_FALSE(Exists("race/map_30.000.demo"));
	EXPECT_EQ(m_Notifications, std::vector<bool>{true});
	EXPECT_EQ(Attempt(1s), CFinalizer::EOutcome::IDLE);
	EXPECT_EQ(m_Operations->m_Renames, 1);
	EXPECT_TRUE(m_Finalizer.CanStartCapture());
}

TEST_F(QmRaceDemoStorageIntegration, CleanupExceptionKeepsPublishedCaptureAndEndsPendingState)
{
	Prepare();
	m_Operations->m_Failure = CObservedStorage::EFailure::REMOVE_UNKNOWN;
	m_Operations->m_FailurePath = OLD;
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::SAVED_CLEANUP_FAILED);
	EXPECT_EQ(Read(DESTINATION), "new10");
	EXPECT_TRUE(Exists(OLD));
	EXPECT_FALSE(m_Finalizer.Pending());
	EXPECT_EQ(Attempt(1s), CFinalizer::EOutcome::IDLE);
}

TEST_F(QmRaceDemoStorageIntegration, FailureReportExceptionCannotLoseThePendingCapture)
{
	Prepare();
	m_Operations->m_Failure = CObservedStorage::EFailure::RENAME_FALSE;
	m_NotifyThrows = true;
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::RETRY);
	EXPECT_TRUE(m_Finalizer.Pending());
	EXPECT_EQ(Read(SOURCE), "new10");
	EXPECT_EQ(Read(OLD), "old20");
	m_Operations->m_Failure = CObservedStorage::EFailure::NONE;
	m_NotifyThrows = false;
	EXPECT_EQ(Attempt(1s), CFinalizer::EOutcome::SAVED);
	EXPECT_EQ(m_Notifications.size(), 1U);
}

TEST_F(QmRaceDemoStorageIntegration, ProgressReentryCannotPublishOrReplaceTheActiveRequest)
{
	Prepare();
	m_OnProgress = [&] {
		EXPECT_FALSE(m_Finalizer.CanStartCapture());
		EXPECT_FALSE(m_Finalizer.Queue("other/tmp.demo", "other", "", false, 5000));
		EXPECT_EQ(Attempt(1s, EAttempt::SHUTDOWN), CFinalizer::EOutcome::DEFERRED);
	};
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::SAVED);
	EXPECT_EQ(Read(DESTINATION), "new10");
	EXPECT_EQ(m_StopCalls, 1);
}

TEST_F(QmRaceDemoStorageIntegration, CleanupReportCannotStartAnotherCaptureBeforeTheAttemptReturns)
{
	Prepare();
	m_Operations->m_Failure = CObservedStorage::EFailure::REMOVE_FALSE;
	m_Operations->m_FailurePath = OLD;
	m_OnNotify = [&](bool AfterCommit) {
		EXPECT_TRUE(AfterCommit);
		EXPECT_FALSE(m_Finalizer.Pending());
		EXPECT_FALSE(m_Finalizer.CanStartCapture());
		EXPECT_FALSE(m_Finalizer.Queue("other/tmp.demo", "other", "", false, 5000));
	};
	EXPECT_EQ(Attempt(), CFinalizer::EOutcome::SAVED_CLEANUP_FAILED);
	EXPECT_TRUE(m_Finalizer.CanStartCapture());
}
