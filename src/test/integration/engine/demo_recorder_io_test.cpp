// 记录器、真实隔离文件与保存状态协作；故障只注入文件操作的返回结果。
#include <base/bytes.h>

#include <engine/shared/config.h>
#include <engine/shared/demo.h>
#include <engine/shared/network.h>
#include <engine/shared/qm_crash_context.h>
#include <engine/storage.h>

#include <game/client/components/qmclient/race_demo_storage.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <array>
#include <chrono>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace
{
	class CObservedDemoFileOperations : public CDemoRecorder::CFileOperations
	{
	public:
		enum EOperation
		{
			READ,
			WRITE,
			SEEK,
			LENGTH,
			FLUSH,
			ERROR,
			CLOSE,
			COUNT,
		};

		std::array<int, COUNT> m_aCalls{};
#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_CRASHDUMP)
		QmCrashContext::EPhase m_LastWritePhase = QmCrashContext::EPhase::STARTUP;
		QmCrashContext::EPhase m_LastClosePhase = QmCrashContext::EPhase::STARTUP;
#endif
		EOperation m_Failure = COUNT;
		int m_FailureCall = 0;

		void Fail(EOperation Operation, int AfterCalls = 1)
		{
			m_Failure = Operation;
			m_FailureCall = m_aCalls[Operation] + AfterCalls;
		}

		bool Fails(EOperation Operation) noexcept
		{
			return ++m_aCalls[Operation] == m_FailureCall && m_Failure == Operation;
		}

		unsigned Read(IOHANDLE File, void *pData, unsigned Size) noexcept override
		{
			return CFileOperations::Read(File, pData, Fails(READ) && Size > 0 ? Size - 1 : Size);
		}

		unsigned Write(IOHANDLE File, const void *pData, unsigned Size) noexcept override
		{
#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_CRASHDUMP)
			if(QmCrashContext::gs_pPhase)
				m_LastWritePhase = QmCrashContext::gs_pPhase->load();
#endif
			return CFileOperations::Write(File, pData, Fails(WRITE) && Size > 0 ? Size - 1 : Size);
		}

		int Seek(IOHANDLE File, int64_t Offset, ESeekOrigin Origin) noexcept override
		{
			return Fails(SEEK) ? -1 : CFileOperations::Seek(File, Offset, Origin);
		}

		int64_t Length(IOHANDLE File) noexcept override
		{
			return Fails(LENGTH) ? -1 : CFileOperations::Length(File);
		}

		int Flush(IOHANDLE File) noexcept override
		{
			const int Result = CFileOperations::Flush(File);
			return Fails(FLUSH) ? -1 : Result;
		}

		int Error(IOHANDLE File) noexcept override
		{
			return Fails(ERROR) ? 1 : CFileOperations::Error(File);
		}

		int Close(IOHANDLE File) noexcept override
		{
#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_CRASHDUMP)
			if(QmCrashContext::gs_pPhase)
				m_LastClosePhase = QmCrashContext::gs_pPhase->load();
#endif
			const int Result = CFileOperations::Close(File);
			return Fails(CLOSE) ? 1 : Result;
		}
	};

	class DemoRecorderIoIntegration : public ::testing::Test
	{
	protected:
		using COperations = CObservedDemoFileOperations;
		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage = m_Info.CreateTestStorage();
		COperations m_Operations;
		CDemoRecorder m_Recorder{nullptr, false, &m_Operations};
		IOHANDLE m_MapFile = nullptr;
		int m_SliceBegin = -1;
		int m_SliceEnd = -1;
		static constexpr const char *SOURCE = "capture.demo";
		static constexpr const char *TARGET = "saved.demo";

		void SetUp() override
		{
			m_SliceBegin = g_Config.m_ClDemoSliceBegin;
			m_SliceEnd = g_Config.m_ClDemoSliceEnd;
			ASSERT_NE(m_pStorage, nullptr);
			CNetBase::Init();
		}

		void TearDown() override
		{
			m_Operations.m_Failure = COperations::COUNT;
			if(m_Recorder.IsRecording())
				m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE);
			if(m_MapFile)
				io_close(m_MapFile);
			g_Config.m_ClDemoSliceBegin = m_SliceBegin;
			g_Config.m_ClDemoSliceEnd = m_SliceEnd;
		}

		int Start(unsigned char *pMapData = nullptr, unsigned MapSize = 0, IOHANDLE MapFile = nullptr)
		{
			unsigned char EmptyMap = 0;
			return m_Recorder.Start(m_pStorage.get(), SOURCE, "test", "map", SHA256_DIGEST{}, 0, "client", MapSize, pMapData ? pMapData : (MapFile ? nullptr : &EmptyMap), MapFile, nullptr, nullptr);
		}

		void Write(const char *pFilename, const char *pText)
		{
			IOHANDLE File = m_pStorage->OpenFile(pFilename, IOFLAG_WRITE, IStorage::TYPE_SAVE);
			ASSERT_NE(File, nullptr);
			EXPECT_EQ(io_write(File, pText, str_length(pText)), static_cast<unsigned>(str_length(pText)));
			EXPECT_EQ(io_close(File), 0);
		}

		std::string Read(const char *pFilename)
		{
			IOHANDLE File = m_pStorage->OpenFile(pFilename, IOFLAG_READ, IStorage::TYPE_SAVE);
			EXPECT_NE(File, nullptr);
			if(!File)
				return {};
			const int64_t Size = io_length(File);
			std::string Bytes(Size > 0 ? static_cast<size_t>(Size) : 0, '\0');
			EXPECT_EQ(io_read(File, Bytes.data(), Bytes.size()), Bytes.size());
			EXPECT_EQ(io_close(File), 0);
			return Bytes;
		}

		void OpenMap()
		{
			Write("input.map", "mapbytes");
			m_MapFile = m_pStorage->OpenFile("input.map", IOFLAG_READ, IStorage::TYPE_SAVE);
			ASSERT_NE(m_MapFile, nullptr);
		}

		void RecordMessage()
		{
			const int aMessage[] = {1, 2, 3};
			m_Recorder.RecordMessage(aMessage, sizeof(aMessage));
		}

		void ExpectClosedFailure()
		{
			EXPECT_TRUE(m_Recorder.HasWriteError());
			EXPECT_FALSE(m_Recorder.IsRecording());
			EXPECT_EQ(m_Operations.m_aCalls[COperations::CLOSE], 1);
			EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), -1);
			EXPECT_EQ(m_Operations.m_aCalls[COperations::CLOSE], 1);
		}
	};
}

TEST_F(DemoRecorderIoIntegration, HealthyRecordingKeepsReadableHeaderLengthAndTimeline)
{
	ASSERT_EQ(Start(), 0);
	m_Recorder.RecordTickMarker(100, true);
	m_Recorder.RecordTickMarker(150, true);
	ASSERT_TRUE(m_Recorder.AddDemoMarker(150));
	EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE, TARGET), 0);
	EXPECT_FALSE(m_Recorder.HasWriteError());
	EXPECT_FALSE(m_pStorage->FileExists(SOURCE, IStorage::TYPE_SAVE));
	CDemoPlayer Player(nullptr, nullptr, false);
	CDemoHeader Header{};
	CTimelineMarkers Markers{};
	CMapInfo MapInfo{};
	ASSERT_TRUE(Player.GetDemoInfo(m_pStorage.get(), TARGET, IStorage::TYPE_SAVE, &Header, &Markers, &MapInfo));
	EXPECT_TRUE(Header.Valid());
	EXPECT_EQ(bytes_be_to_uint(Header.m_aLength), 1U);
	EXPECT_EQ(bytes_be_to_uint(Markers.m_aNumTimelineMarkers), 1U);
	EXPECT_EQ(bytes_be_to_uint(Markers.m_aTimelineMarkers[0]), 150U);
	EXPECT_EQ(Player.Load(m_pStorage.get(), TARGET, IStorage::TYPE_SAVE), 0);
	Player.Stop();
}

TEST_F(DemoRecorderIoIntegration, HealthySnapshotAndMessageChunksRemainReadable)
{
	ASSERT_EQ(Start(), 0);
	const CSnapshot *pSnapshot = CSnapshot::EmptySnapshot();
	const int SnapshotSize = static_cast<int>(sizeof(CSnapshot));
	m_Recorder.RecordSnapshot(100, pSnapshot, SnapshotSize);
	RecordMessage();
	m_Recorder.RecordSnapshot(150, pSnapshot, SnapshotSize, true);
	ASSERT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), 0);
	CDemoPlayer Player(nullptr, nullptr, false);
	EXPECT_EQ(Player.Load(m_pStorage.get(), SOURCE, IStorage::TYPE_SAVE), 0);
	Player.Stop();
}

#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_CRASHDUMP)
TEST_F(DemoRecorderIoIntegration, ReportsOnlyTheActiveRecordingOperationAndRestoresUpdateAfterFailure)
{
	using QmCrashContext::EPhase;
	struct CBinding
	{
		std::atomic<EPhase> m_Phase{EPhase::UPDATE};
		std::atomic<EPhase> *m_pPrevious = QmCrashContext::gs_pPhase;
		CBinding() { QmCrashContext::gs_pPhase = &m_Phase; }
		~CBinding() { QmCrashContext::gs_pPhase = m_pPrevious; }
	} Binding;

	ASSERT_EQ(Start(), 0);
	EXPECT_EQ(m_Operations.m_LastWritePhase, EPhase::DEMO_START);
	EXPECT_EQ(Binding.m_Phase.load(), EPhase::UPDATE);
	m_Recorder.RecordSnapshot(100, CSnapshot::EmptySnapshot(), sizeof(CSnapshot));
	EXPECT_EQ(m_Operations.m_LastWritePhase, EPhase::DEMO_SNAPSHOT);
	EXPECT_EQ(Binding.m_Phase.load(), EPhase::UPDATE);
	m_Operations.Fail(COperations::WRITE);
	RecordMessage();
	EXPECT_TRUE(m_Recorder.HasWriteError());
	EXPECT_EQ(m_Operations.m_LastWritePhase, EPhase::DEMO_MESSAGE);
	EXPECT_EQ(Binding.m_Phase.load(), EPhase::UPDATE);
	EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), -1);
	EXPECT_EQ(m_Operations.m_LastClosePhase, EPhase::DEMO_STOP);
	EXPECT_EQ(Binding.m_Phase.load(), EPhase::UPDATE);
}
#endif

TEST_F(DemoRecorderIoIntegration, SnapshotMarkerFailureStopsBeforeSnapshotPayload)
{
	ASSERT_EQ(Start(), 0);
	const int Writes = m_Operations.m_aCalls[COperations::WRITE];
	m_Operations.Fail(COperations::WRITE);
	const CSnapshot *pSnapshot = CSnapshot::EmptySnapshot();
	m_Recorder.RecordSnapshot(100, pSnapshot, static_cast<int>(sizeof(CSnapshot)));
	EXPECT_EQ(m_Operations.m_aCalls[COperations::WRITE], Writes + 1);
	EXPECT_TRUE(m_Recorder.HasWriteError());
	EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), -1);
}

TEST_F(DemoRecorderIoIntegration, MissingMapClosesAlreadyOpenedOutput)
{
	EXPECT_EQ(m_Recorder.Start(m_pStorage.get(), SOURCE, "test", "missing-map", SHA256_DIGEST{}, 0, "client", 0, nullptr, nullptr, nullptr, nullptr), -1);
	EXPECT_FALSE(m_Recorder.IsRecording());
	EXPECT_EQ(m_Operations.m_aCalls[COperations::CLOSE], 1);
	EXPECT_TRUE(m_pStorage->RenameFile(SOURCE, TARGET, IStorage::TYPE_SAVE));
}

TEST_F(DemoRecorderIoIntegration, FailedReplacementStartPreservesTheExistingRecording)
{
	ASSERT_NO_FATAL_FAILURE(Write(SOURCE, "previous demo"));
	m_Operations.Fail(COperations::WRITE);
	EXPECT_EQ(Start(), -1);
	EXPECT_FALSE(m_Recorder.IsRecording());
	EXPECT_EQ(Read(SOURCE), "previous demo");

	ASSERT_EQ(Start(), 0);
	m_Recorder.RecordTickMarker(100, true);
	m_Recorder.RecordTickMarker(150, true);
	ASSERT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), 0);
	CDemoPlayer Player(nullptr, nullptr, false);
	EXPECT_EQ(Player.Load(m_pStorage.get(), SOURCE, IStorage::TYPE_SAVE, false), 0);
	Player.Stop();
}

TEST_F(DemoRecorderIoIntegration, FailedStartupFlushDoesNotReplaceAnExistingRecording)
{
	ASSERT_NO_FATAL_FAILURE(Write(SOURCE, "previous demo"));
	m_Operations.Fail(COperations::FLUSH);
	EXPECT_EQ(Start(), -1);
	EXPECT_FALSE(m_Recorder.IsRecording());
	EXPECT_EQ(Read(SOURCE), "previous demo");
}

TEST_F(DemoRecorderIoIntegration, ShortHeaderWriteClosesOutputAndRejectsStart)
{
	m_Operations.Fail(COperations::WRITE);
	EXPECT_EQ(Start(), -1);
	ExpectClosedFailure();
}

TEST_F(DemoRecorderIoIntegration, ShortTimelineReservationClosesOutputAndRejectsStart)
{
	m_Operations.Fail(COperations::WRITE, 2);
	EXPECT_EQ(Start(), -1);
	ExpectClosedFailure();
}

TEST_F(DemoRecorderIoIntegration, ShortShaExtensionClosesOutputAndRejectsStart)
{
	m_Operations.Fail(COperations::WRITE, 3);
	EXPECT_EQ(Start(), -1);
	ExpectClosedFailure();
}

TEST_F(DemoRecorderIoIntegration, ShortShaDigestClosesOutputAndRejectsStart)
{
	m_Operations.Fail(COperations::WRITE, 4);
	EXPECT_EQ(Start(), -1);
	ExpectClosedFailure();
}

TEST_F(DemoRecorderIoIntegration, ShortEmbeddedMapWriteRejectsStart)
{
	unsigned char aMap[] = {1, 2, 3, 4};
	m_Operations.Fail(COperations::WRITE, 5);
	EXPECT_EQ(Start(aMap, sizeof(aMap)), -1);
	ExpectClosedFailure();
}

TEST_F(DemoRecorderIoIntegration, BorrowedMapSeekFailureLeavesCallerHandleOpen)
{
	OpenMap();
	m_Operations.Fail(COperations::SEEK);
	EXPECT_EQ(Start(nullptr, 0, m_MapFile), -1);
	ExpectClosedFailure();
	EXPECT_EQ(io_tell(m_MapFile), 0);
	char Byte = 0;
	EXPECT_EQ(io_read(m_MapFile, &Byte, 1), 1U);
	EXPECT_EQ(Byte, 'm');
}

TEST_F(DemoRecorderIoIntegration, NegativeMapLengthRejectsStartAndRewindsBorrowedInput)
{
	OpenMap();
	m_Operations.Fail(COperations::LENGTH);
	EXPECT_EQ(Start(nullptr, 0, m_MapFile), -1);
	ExpectClosedFailure();
	EXPECT_EQ(io_tell(m_MapFile), 0);
}

TEST_F(DemoRecorderIoIntegration, TruncatedMapReadCannotPublishPartialMap)
{
	OpenMap();
	m_Operations.Fail(COperations::READ);
	EXPECT_EQ(Start(nullptr, 0, m_MapFile), -1);
	ExpectClosedFailure();
	EXPECT_EQ(io_tell(m_MapFile), 0);
}

TEST_F(DemoRecorderIoIntegration, BorrowedMapRewindFailureRejectsOtherwiseCompleteStart)
{
	OpenMap();
	m_Operations.Fail(COperations::SEEK, 2);
	EXPECT_EQ(Start(nullptr, 0, m_MapFile), -1);
	ExpectClosedFailure();
	EXPECT_EQ(io_tell(m_MapFile), 8);
}

TEST_F(DemoRecorderIoIntegration, HealthyBorrowedMapRemainsOpenAndRewindsForCaller)
{
	OpenMap();
	ASSERT_EQ(Start(nullptr, 0, m_MapFile), 0);
	EXPECT_EQ(io_tell(m_MapFile), 0);
	EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), 0);
	EXPECT_EQ(m_Operations.m_aCalls[COperations::CLOSE], 1);
	CDemoPlayer Player(nullptr, nullptr, false);
	CDemoHeader Header{};
	CTimelineMarkers Markers{};
	CMapInfo MapInfo{};
	ASSERT_TRUE(Player.GetDemoInfo(m_pStorage.get(), SOURCE, IStorage::TYPE_SAVE, &Header, &Markers, &MapInfo));
	EXPECT_EQ(bytes_be_to_uint(Header.m_aMapSize), 8U);
}

TEST_F(DemoRecorderIoIntegration, OwnedMapCloseFailureRejectsStartAndClosesOutputToo)
{
	ASSERT_TRUE(m_pStorage->CreateFolder("maps", IStorage::TYPE_SAVE));
	Write("maps/map.map", "mapbytes");
	m_Operations.Fail(COperations::CLOSE);
	EXPECT_EQ(m_Recorder.Start(m_pStorage.get(), SOURCE, "test", "map", SHA256_DIGEST{}, 0, "client", 0, nullptr, nullptr, nullptr, nullptr), -1);
	EXPECT_FALSE(m_Recorder.IsRecording());
	EXPECT_TRUE(m_Recorder.HasWriteError());
	EXPECT_EQ(m_Operations.m_aCalls[COperations::CLOSE], 2);
}

TEST_F(DemoRecorderIoIntegration, RecordingWithoutMapDataStillReleasesOwnedMap)
{
	ASSERT_TRUE(m_pStorage->CreateFolder("maps", IStorage::TYPE_SAVE));
	Write("maps/map.map", "mapbytes");
	CDemoRecorder Recorder(nullptr, true, &m_Operations);
	EXPECT_EQ(Recorder.Start(m_pStorage.get(), SOURCE, "test", "map", SHA256_DIGEST{}, 0, "client", 0, nullptr, nullptr, nullptr, nullptr), 0);
	EXPECT_EQ(m_Operations.m_aCalls[COperations::CLOSE], 1);
	EXPECT_EQ(Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), 0);
	EXPECT_EQ(m_Operations.m_aCalls[COperations::CLOSE], 2);
}

TEST_F(DemoRecorderIoIntegration, ShortTickMarkerDoesNotAdvanceLengthOrAllowFurtherChunks)
{
	ASSERT_EQ(Start(), 0);
	m_Recorder.RecordTickMarker(100);
	m_Operations.Fail(COperations::WRITE);
	m_Recorder.RecordTickMarker(200);
	EXPECT_EQ(m_Recorder.Length(), 0);
	const int Writes = m_Operations.m_aCalls[COperations::WRITE];
	m_Recorder.RecordTickMarker(300);
	RecordMessage();
	EXPECT_EQ(m_Operations.m_aCalls[COperations::WRITE], Writes);
	EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), -1);
	ExpectClosedFailure();
}

TEST_F(DemoRecorderIoIntegration, ShortChunkHeaderStopsBeforePayload)
{
	ASSERT_EQ(Start(), 0);
	const int Writes = m_Operations.m_aCalls[COperations::WRITE];
	m_Operations.Fail(COperations::WRITE);
	RecordMessage();
	EXPECT_EQ(m_Operations.m_aCalls[COperations::WRITE], Writes + 1);
	EXPECT_TRUE(m_Recorder.HasWriteError());
	EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), -1);
}

TEST_F(DemoRecorderIoIntegration, ShortChunkPayloadLatchesFailureAcrossLaterWrites)
{
	ASSERT_EQ(Start(), 0);
	m_Operations.Fail(COperations::WRITE, 2);
	RecordMessage();
	EXPECT_TRUE(m_Recorder.HasWriteError());
	const int Writes = m_Operations.m_aCalls[COperations::WRITE];
	RecordMessage();
	EXPECT_EQ(m_Operations.m_aCalls[COperations::WRITE], Writes);
	EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), -1);
}

TEST_F(DemoRecorderIoIntegration, LengthSeekFailureStillClosesAndKeepsSource)
{
	ASSERT_EQ(Start(), 0);
	m_Operations.Fail(COperations::SEEK);
	EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE, TARGET), -1);
	ExpectClosedFailure();
	EXPECT_TRUE(m_pStorage->FileExists(SOURCE, IStorage::TYPE_SAVE));
	EXPECT_FALSE(m_pStorage->FileExists(TARGET, IStorage::TYPE_SAVE));
}

TEST_F(DemoRecorderIoIntegration, LengthWriteFailureStillClosesAndRejectsSuccess)
{
	ASSERT_EQ(Start(), 0);
	m_Operations.Fail(COperations::WRITE);
	EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), -1);
	ExpectClosedFailure();
}

TEST_F(DemoRecorderIoIntegration, TimelineSeekFailureStillClosesAndRejectsSuccess)
{
	ASSERT_EQ(Start(), 0);
	m_Operations.Fail(COperations::SEEK, 2);
	EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), -1);
	ExpectClosedFailure();
}

TEST_F(DemoRecorderIoIntegration, TimelineCountWriteFailureStillClosesAndRejectsSuccess)
{
	ASSERT_EQ(Start(), 0);
	m_Operations.Fail(COperations::WRITE, 2);
	EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), -1);
	ExpectClosedFailure();
}

TEST_F(DemoRecorderIoIntegration, TimelineMarkerWriteFailureStillClosesAndRejectsSuccess)
{
	ASSERT_EQ(Start(), 0);
	m_Recorder.RecordTickMarker(100);
	ASSERT_TRUE(m_Recorder.AddDemoMarker(100));
	m_Operations.Fail(COperations::WRITE, 3);
	EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), -1);
	ExpectClosedFailure();
}

TEST_F(DemoRecorderIoIntegration, FailedFinalRenameKeepsTheExistingDestination)
{
	Write(TARGET, "previous recording");
	ASSERT_EQ(Start(), 0);
	m_Recorder.RecordTickMarker(100, true);
	ASSERT_TRUE(m_pStorage->RenameFile(SOURCE, "moved.demo", IStorage::TYPE_SAVE, false));
	Write(SOURCE, "new recording at the old name");
	EXPECT_NE(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE, TARGET), 0);
	EXPECT_EQ(Read(SOURCE), "new recording at the old name");
	EXPECT_EQ(Read(TARGET), "previous recording");
	EXPECT_TRUE(m_pStorage->FileExists("moved.demo", IStorage::TYPE_SAVE));
}

TEST_F(DemoRecorderIoIntegration, FlushFailureCannotRenameToExistingSuccessFile)
{
	Write(TARGET, "previous success");
	ASSERT_EQ(Start(), 0);
	m_Operations.Fail(COperations::FLUSH);
	EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE, TARGET), -1);
	ExpectClosedFailure();
	EXPECT_TRUE(m_pStorage->FileExists(SOURCE, IStorage::TYPE_SAVE));
	EXPECT_EQ(Read(TARGET), "previous success");
}

TEST_F(DemoRecorderIoIntegration, StreamErrorAfterFullWriteRejectsStart)
{
	m_Operations.Fail(COperations::ERROR);
	EXPECT_EQ(Start(), -1);
	ExpectClosedFailure();
}

TEST_F(DemoRecorderIoIntegration, ExpiredStopDoesNotRetainBorrowedFileOperations)
{
	ASSERT_EQ(Start(), 0);
	EXPECT_FALSE(m_Recorder.DetachExpiredPreparation(SOURCE));
	EXPECT_TRUE(m_Recorder.IsRecording());
	m_Operations.Fail(COperations::CLOSE);
	EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), -1);
	ExpectClosedFailure();
	EXPECT_TRUE(m_pStorage->FileExists(SOURCE, IStorage::TYPE_SAVE));
}

TEST_F(DemoRecorderIoIntegration, CloseFailureCannotRenameToSuccessFile)
{
	ASSERT_EQ(Start(), 0);
	m_Operations.Fail(COperations::CLOSE);
	EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE, TARGET), -1);
	ExpectClosedFailure();
	EXPECT_TRUE(m_pStorage->FileExists(SOURCE, IStorage::TYPE_SAVE));
	EXPECT_FALSE(m_pStorage->FileExists(TARGET, IStorage::TYPE_SAVE));
}

TEST_F(DemoRecorderIoIntegration, StreamErrorAtStopStillClosesAndKeepsSource)
{
	ASSERT_EQ(Start(), 0);
	m_Operations.Fail(COperations::ERROR);
	EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE, TARGET), -1);
	ExpectClosedFailure();
	EXPECT_TRUE(m_pStorage->FileExists(SOURCE, IStorage::TYPE_SAVE));
	EXPECT_FALSE(m_pStorage->FileExists(TARGET, IStorage::TYPE_SAVE));
}

TEST_F(DemoRecorderIoIntegration, DiscardLeavesAReplacementAtTheOriginalName)
{
	ASSERT_EQ(Start(), 0);
	m_Recorder.RecordTickMarker(100, true);
	ASSERT_TRUE(m_pStorage->RenameFile(SOURCE, "moved.demo", IStorage::TYPE_SAVE, false));
	Write(SOURCE, "replacement");
	EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::REMOVE_FILE), -1);
	EXPECT_FALSE(m_Recorder.IsRecording());
	EXPECT_EQ(Read(SOURCE), "replacement");
	EXPECT_TRUE(m_pStorage->FileExists("moved.demo", IStorage::TYPE_SAVE));
}

TEST_F(DemoRecorderIoIntegration, FinalizingAtTheSourceNameKeepsTheRecording)
{
	ASSERT_EQ(Start(), 0);
	m_Recorder.RecordTickMarker(100, true);
	m_Recorder.RecordTickMarker(101, true);
	ASSERT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE, SOURCE), 0);
	CDemoPlayer Player(nullptr, nullptr, false);
	EXPECT_EQ(Player.Load(m_pStorage.get(), SOURCE, IStorage::TYPE_SAVE, false), 0);
	Player.Stop();
}

TEST_F(DemoRecorderIoIntegration, ExplicitDiscardRemovesBrokenCaptureWithoutPublishingIt)
{
	ASSERT_EQ(Start(), 0);
	m_Operations.Fail(COperations::WRITE);
	m_Recorder.RecordTickMarker(100);
	EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::REMOVE_FILE), -1);
	ExpectClosedFailure();
	EXPECT_FALSE(m_pStorage->FileExists(SOURCE, IStorage::TYPE_SAVE));
}

TEST_F(DemoRecorderIoIntegration, NewRecordingClearsPreviousIoFailure)
{
	ASSERT_EQ(Start(), 0);
	m_Operations.Fail(COperations::WRITE);
	m_Recorder.RecordTickMarker(100);
	ASSERT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::REMOVE_FILE), -1);
	ASSERT_TRUE(m_Recorder.HasWriteError());
	ASSERT_EQ(Start(), 0);
	EXPECT_FALSE(m_Recorder.HasWriteError());
	m_Recorder.RecordTickMarker(100);
	EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE, TARGET), 0);
	EXPECT_TRUE(m_pStorage->FileExists(TARGET, IStorage::TYPE_SAVE));
}

TEST_F(DemoRecorderIoIntegration, TickMarkerBeforeStartOrAfterStopDoesNotTouchAFile)
{
	m_Recorder.RecordTickMarker(100);
	EXPECT_EQ(m_Operations.m_aCalls[COperations::WRITE], 0);
	ASSERT_EQ(Start(), 0);
	ASSERT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), 0);
	const int Writes = m_Operations.m_aCalls[COperations::WRITE];
	m_Recorder.RecordTickMarker(150);
	EXPECT_EQ(m_Operations.m_aCalls[COperations::WRITE], Writes);
}

TEST_F(DemoRecorderIoIntegration, RaceFinalizerRetainsBrokenRealRecordingAndPreviousBest)
{
	Write("map_20.000.demo", "previous best");
	ASSERT_EQ(Start(), 0);
	m_Operations.Fail(COperations::WRITE);
	m_Recorder.RecordTickMarker(100);
	qm_race_demo::CFinalizer Finalizer;
	ASSERT_TRUE(Finalizer.Queue(SOURCE, "map", "", false, 10000));
	qm_race_demo::CStorageOperations StorageOperations(*m_pStorage);
	int Notifications = 0;
	const auto Result = Finalizer.Try(std::chrono::nanoseconds(0), StorageOperations, [&]() {
			EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), -1);
			return qm_race_demo::CFinalizer::CStopResult{!m_Recorder.IsRecording(), !m_Recorder.HasWriteError()}; }, []() {}, [&](bool AfterCommit) {
			EXPECT_FALSE(AfterCommit);
			++Notifications; });
	EXPECT_EQ(Result, qm_race_demo::CFinalizer::EOutcome::RETRY);
	EXPECT_TRUE(Finalizer.Pending());
	EXPECT_TRUE(m_pStorage->FileExists(SOURCE, IStorage::TYPE_SAVE));
	EXPECT_EQ(Read("map_20.000.demo"), "previous best");
	EXPECT_FALSE(m_pStorage->FileExists("map_10.000.demo", IStorage::TYPE_SAVE));
	EXPECT_EQ(Notifications, 1);
}

TEST_F(DemoRecorderIoIntegration, RaceFinalizerRefusesCaptureWhoseOnlyFailureIsClose)
{
	Write("map_20.000.demo", "previous best");
	ASSERT_EQ(Start(), 0);
	m_Recorder.RecordTickMarker(100);
	m_Operations.Fail(COperations::CLOSE);
	qm_race_demo::CFinalizer Finalizer;
	ASSERT_TRUE(Finalizer.Queue(SOURCE, "map", "", false, 10000));
	qm_race_demo::CStorageOperations StorageOperations(*m_pStorage);
	const auto Result = Finalizer.Try(std::chrono::nanoseconds(0), StorageOperations, [&]() {
			EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), -1);
			return qm_race_demo::CFinalizer::CStopResult{!m_Recorder.IsRecording(), !m_Recorder.HasWriteError()}; }, []() {}, [](bool) {});
	EXPECT_EQ(Result, qm_race_demo::CFinalizer::EOutcome::RETRY);
	EXPECT_FALSE(m_Recorder.IsRecording());
	EXPECT_TRUE(m_Recorder.HasWriteError());
	EXPECT_EQ(Read("map_20.000.demo"), "previous best");
	EXPECT_TRUE(m_pStorage->FileExists(SOURCE, IStorage::TYPE_SAVE));
	EXPECT_FALSE(m_pStorage->FileExists("map_10.000.demo", IStorage::TYPE_SAVE));
}

TEST_F(DemoRecorderIoIntegration, PackedMessagesPreserveOriginalBytesAndOnlyPadTheLastWord)
{
	std::vector<std::string> vMessages;
	for(const int Length : {1, 2, 3, 4, 5, 65, 1027, 65536})
	{
		std::string Bytes(Length, '\0');
		for(int Index = 0; Index < Length && Index < 1027; ++Index)
			Bytes[Index] = static_cast<char>((Index * 71 + Length) & 0xff);
		vMessages.push_back(std::move(Bytes));
	}
	const auto Record = [&](CDemoRecorder &Recorder) {
		Recorder.RecordTickMarker(100, true);
		for(const auto &Message : vMessages)
			Recorder.RecordMessage(Message.data(), static_cast<int>(Message.size()));
		Recorder.RecordTickMarker(150, true);
	};
	ASSERT_EQ(Start(), 0);
	Record(m_Recorder);
	ASSERT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), 0);
	CDemoRecorder Recorder(nullptr);
	unsigned char Empty = 0;
	ASSERT_EQ(Recorder.Start(m_pStorage.get(), TARGET, "test", "map", SHA256_DIGEST{}, 0, "client", 0, &Empty, nullptr, nullptr, nullptr), 0);
	Record(Recorder);
	ASSERT_EQ(Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE), 0);
	// 两次开始时间可以不同，文件头之后的字节须完全一致。
	const auto Observed = Read(SOURCE);
	const auto Default = Read(TARGET);
	ASSERT_GT(Observed.size(), sizeof(CDemoHeader));
	ASSERT_GT(Default.size(), sizeof(CDemoHeader));
	EXPECT_EQ(Observed.substr(sizeof(CDemoHeader)), Default.substr(sizeof(CDemoHeader)));

	struct CListener : CDemoPlayer::IListener
	{
		std::vector<std::string> m_vMessages;
		void OnDemoPlayerSnapshot(void *, int) override {}
		void OnDemoPlayerMessage(void *pData, int Size) override { m_vMessages.emplace_back(static_cast<const char *>(pData), Size); }
	} Listener;
	CDemoPlayer Player(nullptr, nullptr, false, nullptr, CDemoPlayer::ETimeMode::UNCACHED);
	Player.SetListener(&Listener);
	ASSERT_EQ(Player.Load(m_pStorage.get(), TARGET, IStorage::TYPE_SAVE, false), 0);
	EXPECT_TRUE(Player.Play());
	Player.Stop();
	for(auto &Message : vMessages)
		while(Message.size() % 4)
			Message.push_back('\0');
	EXPECT_EQ(Listener.m_vMessages, vMessages);
}

TEST_F(DemoRecorderIoIntegration, PlaybackFlushPublishesCompleteBlocksAndFailurePreventsFinalRename)
{
	ASSERT_EQ(Start(), 0);
	m_Recorder.RecordSnapshot(100, CSnapshot::EmptySnapshot(), sizeof(CSnapshot));
	RecordMessage();
	m_Recorder.RecordSnapshot(150, CSnapshot::EmptySnapshot(), sizeof(CSnapshot), true);
	ASSERT_TRUE(m_Recorder.FlushForPlayback());
	ASSERT_TRUE(m_Recorder.IsRecording());
	CDemoPlayer Player(nullptr, nullptr, false, nullptr, CDemoPlayer::ETimeMode::UNCACHED);
	ASSERT_EQ(Player.Load(m_pStorage.get(), SOURCE, IStorage::TYPE_SAVE, false), 0);
	EXPECT_EQ(Player.BaseInfo()->m_FirstTick, 100);
	EXPECT_EQ(Player.BaseInfo()->m_LastTick, 150);
	Player.Stop();

	m_Recorder.RecordTickMarker(200);
	m_Operations.Fail(COperations::FLUSH);
	EXPECT_FALSE(m_Recorder.FlushForPlayback());
	EXPECT_TRUE(m_Recorder.HasWriteError());
	const int Writes = m_Operations.m_aCalls[COperations::WRITE];
	RecordMessage();
	EXPECT_EQ(m_Operations.m_aCalls[COperations::WRITE], Writes);
	EXPECT_EQ(m_Recorder.Stop(IDemoRecorder::EStopMode::KEEP_FILE, TARGET), -1);
	EXPECT_FALSE(m_pStorage->FileExists(TARGET, IStorage::TYPE_SAVE));
	EXPECT_TRUE(m_pStorage->FileExists(SOURCE, IStorage::TYPE_SAVE));
}
