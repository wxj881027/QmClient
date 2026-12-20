#include <base/system.h>

#include <engine/client/qm_hang_diagnostics.h>
#include <engine/storage.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <memory>
#include <new>
#include <stdexcept>
#include <string>

#if defined(CONF_FAMILY_WINDOWS)
#include <base/crashdump_windows.h>

#include <windows.h>
#endif

namespace
{
	class CQmHangDumpReportTest : public ::testing::Test
	{
	protected:
		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage;
		char m_aReportPath[IO_MAX_PATH_LENGTH];
		char m_aDumpPath[IO_MAX_PATH_LENGTH];

		void SetUp() override
		{
			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, "hang_report.txt", m_aReportPath, sizeof(m_aReportPath));
			m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, "hang_dump.dmp", m_aDumpPath, sizeof(m_aDumpPath));
			IOHANDLE File = io_open(m_aReportPath, IOFLAG_WRITE);
			ASSERT_TRUE(File);
			const char *pContent = "Report type: hang\nClient state: offline (0)\n";
			EXPECT_EQ(io_write(File, pContent, str_length(pContent)), str_length(pContent));
			EXPECT_EQ(io_close(File), 0);
		}

		std::string ReadReport()
		{
			IOHANDLE File = io_open(m_aReportPath, IOFLAG_READ);
			EXPECT_TRUE(File);
			if(!File)
				return {};
			std::string Content((size_t)io_length(File), '\0');
			EXPECT_EQ(io_read(File, Content.data(), Content.size()), Content.size());
			EXPECT_EQ(io_close(File), 0);
			return Content;
		}

		void WriteText(const char *pPath, const char *pText)
		{
			IOHANDLE File = io_open(pPath, IOFLAG_WRITE);
			ASSERT_NE(File, nullptr);
			EXPECT_EQ(io_write(File, pText, str_length(pText)), str_length(pText));
			EXPECT_EQ(io_close(File), 0);
		}
	};
}

TEST_F(CQmHangDumpReportTest, StartupCaptureIsSilentBeforeAndAfterRecovery)
{
	using namespace QmHangDiagnostics;
	WriteText(m_aReportPath, "Report type: hang\nHang phase: startup\nStartup stage: graphics\n");
	EXPECT_EQ(ReportPrompt(m_aReportPath), EReportPrompt::SKIP);
	ASSERT_TRUE(AppendResolution(m_aReportPath, 1'000'000'000, 35'250'000'000));
	EXPECT_EQ(ReportPrompt(m_aReportPath), EReportPrompt::SKIP);
	EXPECT_NE(ReadReport().find("Total stall duration: 34.250 seconds\n"), std::string::npos);
}

TEST_F(CQmHangDumpReportTest, RecoveryDuringFailedDumpRetainsFailureAndSuppressesThePrompt)
{
	using namespace QmHangDiagnostics;
	WriteText(m_aReportPath, "Report type: hang\nHang phase: main_loop\nHang status at capture: unresponsive\n");
	CSnapshotStore Store;
	Store.StartWatchdog();
	SSnapshot Progress;
	Store.Publish(Progress);
	const auto Capture = Store.TryClaimReport(10'000'000'000);
	ASSERT_TRUE(Capture);
	EXPECT_EQ(ReportPrompt(m_aReportPath), EReportPrompt::WATCH_FOR_RECOVERY);
	Progress.m_LastHeartbeat = 12'500'000'000;
	Store.Publish(Progress);
	ASSERT_TRUE(AppendDumpResult(m_aReportPath, m_aDumpPath, {EDumpStage::WAIT_WORKER, 1460}));
	Progress.m_LastHeartbeat = 16'000'000'000;
	Store.Publish(Progress);
	ASSERT_FALSE(Store.StillUnresponsive());
	ASSERT_TRUE(AppendResolution(m_aReportPath, Capture->m_LastHeartbeat, Store.WaitForResolution()));
	const auto Report = ReadReport();
	EXPECT_NE(Report.find("Minidump status: failed\n"), std::string::npos);
	EXPECT_NE(Report.find("Minidump stage: wait_worker\nMinidump error: 1460\n"), std::string::npos);
	EXPECT_NE(Report.find("Hang outcome: recovered\nTotal stall duration: 12.500 seconds\n"), std::string::npos);
	EXPECT_EQ(ReportPrompt(m_aReportPath), EReportPrompt::SKIP);
	EXPECT_TRUE(Store.TryClaimReport(26'000'000'000));
}

TEST_F(CQmHangDumpReportTest, StopSuppressesPendingReportWithoutClaimingRecovery)
{
	using namespace QmHangDiagnostics;
	WriteText(m_aReportPath, "Report type: hang\r\nHang phase: shutdown\r\n");
	EXPECT_EQ(ReportPrompt(m_aReportPath), EReportPrompt::WATCH_FOR_RECOVERY);
	ASSERT_TRUE(AppendResolution(m_aReportPath, 0, std::nullopt));
	EXPECT_EQ(ReportPrompt(m_aReportPath), EReportPrompt::SKIP);
	EXPECT_EQ(ReadReport().find("recovered"), std::string::npos);
}

TEST_F(CQmHangDumpReportTest, ShownMarkerSuppressesLegacyAndCurrentReports)
{
	using namespace QmHangDiagnostics;
	EXPECT_EQ(ReportPrompt(m_aReportPath), EReportPrompt::SHOW);
	const std::string Marker = std::string(m_aReportPath) + ".shown";
	WriteText(Marker.c_str(), "123\n");
	EXPECT_EQ(ReportPrompt(m_aReportPath), EReportPrompt::SKIP);
	WriteText(m_aReportPath, "Report type: hang\nHang phase: main_loop\n");
	EXPECT_EQ(ReportPrompt(m_aReportPath), EReportPrompt::SKIP);
}

TEST_F(CQmHangDumpReportTest, RealCrashIsIndependentOfHangFieldsAndRespectsItsOwnMarker)
{
	using namespace QmHangDiagnostics;
	char aFatalPath[IO_MAX_PATH_LENGTH];
	m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, "client_fatal_report.txt", aFatalPath, sizeof(aFatalPath));
	WriteText(aFatalPath, "Report type: fatal-crash\nHang phase: startup\nHang outcome: recovered\n");
	EXPECT_EQ(ReportPrompt(aFatalPath), EReportPrompt::SHOW);
	const std::string Marker = std::string(aFatalPath) + ".shown";
	WriteText(Marker.c_str(), "123\n");
	EXPECT_EQ(ReportPrompt(aFatalPath), EReportPrompt::SKIP);
}

TEST_F(CQmHangDumpReportTest, SuccessfulDumpIsRecordedWithoutReplacingTheHangReport)
{
	const QmHangDiagnostics::SDumpResult Result{QmHangDiagnostics::EDumpStage::COMPLETE, 0};
	ASSERT_TRUE(QmHangDiagnostics::AppendDumpResult(m_aReportPath, m_aDumpPath, Result));
	const std::string Expected = std::string("Report type: hang\nClient state: offline (0)\nMinidump status: written\nMinidump path: ") + m_aDumpPath + "\nMinidump stage: complete\nMinidump error: 0\n";
	EXPECT_EQ(ReadReport(), Expected);
}

TEST_F(CQmHangDumpReportTest, FailedDumpRetainsThePathStageAndOriginalError)
{
	const QmHangDiagnostics::SDumpResult Result{QmHangDiagnostics::EDumpStage::WRITE_DUMP, 5};
	ASSERT_TRUE(QmHangDiagnostics::AppendDumpResult(m_aReportPath, m_aDumpPath, Result));
	const std::string Expected = std::string("Report type: hang\nClient state: offline (0)\nMinidump status: failed\nMinidump path: ") + m_aDumpPath + "\nMinidump stage: write_dump\nMinidump error: 5\n";
	EXPECT_EQ(ReadReport(), Expected);
}

TEST_F(CQmHangDumpReportTest, AppendFailureIsReturnedToTheCaller)
{
	char aMissingReport[IO_MAX_PATH_LENGTH];
	m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, "missing/hang_report.txt", aMissingReport, sizeof(aMissingReport));
	const QmHangDiagnostics::SDumpResult Result{QmHangDiagnostics::EDumpStage::WRITE_DUMP, 5};
	EXPECT_FALSE(QmHangDiagnostics::AppendDumpResult(aMissingReport, m_aDumpPath, Result));
	EXPECT_EQ(ReadReport(), "Report type: hang\nClient state: offline (0)\n");
}

TEST_F(CQmHangDumpReportTest, FlushFailureIsRecordedWithoutClaimingACompletedDump)
{
	const QmHangDiagnostics::SDumpResult Result{QmHangDiagnostics::EDumpStage::FLUSH_FILE, 112};
	ASSERT_TRUE(QmHangDiagnostics::AppendDumpResult(m_aReportPath, m_aDumpPath, Result));
	EXPECT_NE(ReadReport().find("Minidump status: failed\n"), std::string::npos);
	EXPECT_NE(ReadReport().find("Minidump stage: flush_file\nMinidump error: 112\n"), std::string::npos);
}

TEST_F(CQmHangDumpReportTest, CloseFailureIsRecordedWithoutClaimingACompletedDump)
{
	const QmHangDiagnostics::SDumpResult Result{QmHangDiagnostics::EDumpStage::CLOSE_FILE, 29};
	ASSERT_TRUE(QmHangDiagnostics::AppendDumpResult(m_aReportPath, m_aDumpPath, Result));
	EXPECT_NE(ReadReport().find("Minidump status: failed\n"), std::string::npos);
	EXPECT_NE(ReadReport().find("Minidump stage: close_file\nMinidump error: 29\n"), std::string::npos);
}

TEST_F(CQmHangDumpReportTest, PublishFailureIsRecordedWithoutClaimingACompletedDump)
{
	const QmHangDiagnostics::SDumpResult Result{QmHangDiagnostics::EDumpStage::PUBLISH_FILE, 5};
	ASSERT_TRUE(QmHangDiagnostics::AppendDumpResult(m_aReportPath, m_aDumpPath, Result));
	EXPECT_NE(ReadReport().find("Minidump status: failed\n"), std::string::npos);
	EXPECT_NE(ReadReport().find("Minidump stage: publish_file\nMinidump error: 5\n"), std::string::npos);
}

#if defined(CONF_FAMILY_WINDOWS)
TEST_F(CQmHangDumpReportTest, BusyDumpReturnsWithoutOpeningCandidate)
{
	char aCandidatePath[IO_MAX_PATH_LENGTH + 4];
	str_format(aCandidatePath, sizeof(aCandidatePath), "%s.tmp", m_aDumpPath);

	const crashdump_windows::CMiniDumpWriteGuard ActiveDump;
	ASSERT_TRUE(ActiveDump.Acquired());
	const auto Result = QmHangDiagnostics::WriteDump(m_aDumpPath);

	EXPECT_FALSE(Result.Written());
	EXPECT_EQ(Result.m_Stage, QmHangDiagnostics::EDumpStage::WRITE_DUMP);
	EXPECT_EQ(Result.m_Error, ERROR_BUSY);
	EXPECT_FALSE(fs_is_file(aCandidatePath));
	EXPECT_FALSE(fs_is_file(m_aDumpPath));
}

TEST_F(CQmHangDumpReportTest, InvalidFilenameReturnsOpenFailureBeforeNativePreparation)
{
	const char aInvalid[] = {'x', static_cast<char>(0xff), '\0'};
	const char *apPaths[] = {nullptr, "", aInvalid};
	for(const char *pPath : apPaths)
	{
		const auto Result = QmHangDiagnostics::WriteDump(pPath);
		EXPECT_FALSE(Result.Written());
		EXPECT_EQ(Result.m_Stage, QmHangDiagnostics::EDumpStage::OPEN_FILE);
		EXPECT_EQ(Result.m_Error, ERROR_INVALID_PARAMETER);
	}
}

TEST_F(CQmHangDumpReportTest, MissingDumpDirectoryReportsTheWindowsOpenError)
{
	char aMissingDump[IO_MAX_PATH_LENGTH];
	m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, "missing/hang_dump.dmp", aMissingDump, sizeof(aMissingDump));
	const auto Result = QmHangDiagnostics::WriteDump(aMissingDump);
	EXPECT_FALSE(Result.Written());
	EXPECT_EQ(Result.m_Stage, QmHangDiagnostics::EDumpStage::OPEN_FILE);
	EXPECT_EQ(Result.m_Error, ERROR_PATH_NOT_FOUND);
	ASSERT_TRUE(QmHangDiagnostics::AppendDumpResult(m_aReportPath, aMissingDump, Result));
	const std::string Expected = std::string("Report type: hang\nClient state: offline (0)\nMinidump status: failed\nMinidump path: ") + aMissingDump + "\nMinidump stage: open_file\nMinidump error: 3\n";
	EXPECT_EQ(ReadReport(), Expected);
}
TEST_F(CQmHangDumpReportTest, FilenameAllocationFailureReturnsTheFailedStage)
{
	const auto Result = QmHangDiagnostics::WriteDump(m_aDumpPath, [](const char *) -> std::wstring { throw std::bad_alloc(); });
	EXPECT_FALSE(Result.Written());
	EXPECT_EQ(Result.m_Stage, QmHangDiagnostics::EDumpStage::OPEN_FILE);
	EXPECT_EQ(Result.m_Error, ERROR_NOT_ENOUGH_MEMORY);
	EXPECT_FALSE(fs_is_file(m_aDumpPath));
	ASSERT_TRUE(QmHangDiagnostics::AppendDumpResult(m_aReportPath, m_aDumpPath, Result));
	EXPECT_NE(ReadReport().find("Minidump error: 8\n"), std::string::npos);
}

TEST_F(CQmHangDumpReportTest, UnexpectedFilenameFailureReturnsGenericWindowsError)
{
	const auto Result = QmHangDiagnostics::WriteDump(m_aDumpPath, [](const char *) -> std::wstring { throw std::runtime_error("encoding failed"); });
	EXPECT_FALSE(Result.Written());
	EXPECT_EQ(Result.m_Stage, QmHangDiagnostics::EDumpStage::OPEN_FILE);
	EXPECT_EQ(Result.m_Error, ERROR_GEN_FAILURE);
	EXPECT_FALSE(fs_is_file(m_aDumpPath));
}

TEST_F(CQmHangDumpReportTest, EncodingFailureAllowsALaterNativeOpenAttempt)
{
	EXPECT_FALSE(QmHangDiagnostics::WriteDump(m_aDumpPath, [](const char *) -> std::wstring { throw std::bad_alloc(); }).Written());
	char aMissingDump[IO_MAX_PATH_LENGTH];
	m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, "missing/hang_dump.dmp", aMissingDump, sizeof(aMissingDump));
	const auto Result = QmHangDiagnostics::WriteDump(aMissingDump);
	EXPECT_EQ(Result.m_Stage, QmHangDiagnostics::EDumpStage::OPEN_FILE);
	EXPECT_EQ(Result.m_Error, ERROR_PATH_NOT_FOUND);
}

#endif
