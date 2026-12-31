#include "qm_hang_diagnostics.h"

#include "qm_crash_report_file.h"

#include <base/crash_output.h>
#include <base/crash_output_windows.h>
#include <base/system.h>
#include <base/windows.h>

#include <memory>
#include <new>
#include <string_view>
#include <type_traits>
#include <utility>

#if defined(CONF_FAMILY_WINDOWS)
#include <base/crashdump_windows.h>

#include <windows.h>

#include <dbghelp.h>

#include <charconv>
#include <cwchar>
#include <iterator>
#endif

namespace QmHangDiagnostics
{
	const char *StartupStageName(IClient::EStartupStage Stage)
	{
		using EStage = IClient::EStartupStage;
		switch(Stage)
		{
		case EStage::NONE: return "none";
		case EStage::NETWORK: return "network";
		case EStage::HTTP: return "http";
		case EStage::GRAPHICS: return "graphics";
		case EStage::FIRST_FRAME: return "first_frame";
		case EStage::LANGUAGE: return "language";
		case EStage::AUDIO: return "audio";
		case EStage::VIDEO: return "video";
		case EStage::TEXT_RENDER: return "text_render";
		case EStage::INPUT: return "input";
		case EStage::EDITOR: return "editor";
		case EStage::SERVER_BROWSER: return "server_browser";
		case EStage::DEBUG_FONT: return "debug_font";
		case EStage::GAME_CLIENT: return "game_client";
		case EStage::FONTS: return "fonts";
		case EStage::COMPONENTS: return "components";
		case EStage::GAME_ASSETS: return "game_assets";
		case EStage::FINALIZE: return "finalize";
		}
		return "unknown";
	}

	const char *MainStageName(EMainStage Stage)
	{
		switch(Stage)
		{
		case EMainStage::HEARTBEAT: return "heartbeat";
		case EMainStage::INPUT: return "input";
		case EMainStage::CLIENT_UPDATE: return "client_update";
		case EMainStage::RENDER_PREPARE: return "render_prepare";
		case EMainStage::FRAME_RENDER: return "frame_render";
		case EMainStage::GRAPHICS_SWAP: return "graphics_swap";
		case EMainStage::FRAME_END: return "frame_end";
		case EMainStage::IDLE_WAIT: return "idle_wait";
		case EMainStage::SHUTDOWN: return "shutdown";
		}
		return "unknown";
	}

	void CSnapshotStore::Publish(const SSnapshot &Snapshot)
	{
		const std::lock_guard<std::mutex> Lock(m_Mutex);
		if(m_WatchdogActive && m_ReportClaimed)
		{
			// 相同时间戳的重复发布不能把一次持续停顿拆成两次。
			if(Snapshot.m_LastHeartbeat <= m_Snapshot.m_LastHeartbeat)
				return;
			m_RecoveredAt = Snapshot.m_LastHeartbeat;
			m_ReportClaimed = false;
			m_Resolution.notify_one();
		}
		m_Snapshot = Snapshot;
		MarkStage(Snapshot.m_Stage);
		m_HaveHeartbeat = true;
		m_LastHeartbeat.store(Snapshot.m_LastHeartbeat, std::memory_order_release);
	}

	SSnapshot CSnapshotStore::Read() const
	{
		const std::lock_guard<std::mutex> Lock(m_Mutex);
		SSnapshot Snapshot = m_Snapshot;
		Snapshot.m_Stage = m_Stage.load(std::memory_order_relaxed);
		return Snapshot;
	}

	int64_t CSnapshotStore::LastHeartbeat() const
	{
		return m_LastHeartbeat.load(std::memory_order_acquire);
	}

	void CSnapshotStore::StartWatchdog()
	{
		const std::lock_guard<std::mutex> Lock(m_Mutex);
		m_WatchdogActive = true;
		m_HaveHeartbeat = false;
		m_ReportClaimed = false;
		m_RecoveredAt.reset();
		m_Snapshot = {};
		MarkStage(EMainStage::HEARTBEAT);
		m_LastHeartbeat.store(0, std::memory_order_release);
	}

	void CSnapshotStore::StopWatchdog()
	{
		const std::lock_guard<std::mutex> Lock(m_Mutex);
		m_WatchdogActive = false;
		m_Resolution.notify_one();
	}

	std::optional<SSnapshot> CSnapshotStore::TryClaimReport(int64_t Now, int64_t MainLoopTimeoutNs)
	{
		const std::lock_guard<std::mutex> Lock(m_Mutex);
		const int64_t LastHeartbeat = m_Snapshot.m_LastHeartbeat;
		if(!m_WatchdogActive || !m_HaveHeartbeat || m_ReportClaimed || Now < LastHeartbeat)
			return std::nullopt;
		// 已确认 Now 不早于心跳，无符号差值可表示两个有符号时间戳的完整间隔。
		const uint64_t ElapsedNanoseconds = static_cast<uint64_t>(Now) - static_cast<uint64_t>(LastHeartbeat);
		if(std::cmp_less(ElapsedNanoseconds, m_Snapshot.TimeoutNs(MainLoopTimeoutNs)))
			return std::nullopt;
		m_ReportClaimed = true;
		m_RecoveredAt.reset();
		m_Snapshot.m_Stage = m_Stage.load(std::memory_order_relaxed);
		return m_Snapshot;
	}

	bool CSnapshotStore::StillUnresponsive() const
	{
		const std::lock_guard<std::mutex> Lock(m_Mutex);
		return m_WatchdogActive && m_ReportClaimed;
	}

	std::optional<int64_t> CSnapshotStore::WaitForResolution()
	{
		std::unique_lock<std::mutex> Lock(m_Mutex);
		m_Resolution.wait(Lock, [this] { return !m_WatchdogActive || !m_ReportClaimed; });
		return m_RecoveredAt;
	}

	CWatchdog::~CWatchdog()
	{
		Stop();
	}

	bool CWatchdog::Start(const SSnapshot &Initial, int64_t TimeoutNanoseconds, FReport pfnReport, void *pUser, std::chrono::milliseconds PollInterval, FCreateThread pfnCreate) noexcept
	{
		if(Started())
			return true;
		if(pfnReport == nullptr || TimeoutNanoseconds <= 0 || PollInterval.count() <= 0)
			return false;
		try
		{
			m_Stop.store(false, std::memory_order_release);
			m_Store.StartWatchdog();
			m_Store.Publish(Initial);
			std::function<void()> Entry = [this, TimeoutNanoseconds, pfnReport, pUser, PollInterval] {
				Run(TimeoutNanoseconds, pfnReport, pUser, PollInterval);
			};
			m_Thread = pfnCreate ? pfnCreate(std::move(Entry)) : std::thread(std::move(Entry));
			if(Started())
				return true;
		}
		catch(...)
		{
		}
		// std::function/线程申请失败或创建器返回空线程时，不留下活动报告状态。
		m_Stop.store(true, std::memory_order_release);
		m_Store.StopWatchdog();
		return false;
	}

	void CWatchdog::Run(int64_t TimeoutNanoseconds, FReport pfnReport, void *pUser, std::chrono::milliseconds PollInterval) noexcept
	{
		try
		{
			while(!m_Stop.load(std::memory_order_acquire))
			{
				std::this_thread::sleep_for(PollInterval);
				if(m_Stop.load(std::memory_order_acquire))
					break;
				// 单调时钟不依赖主循环 set_new_tick，主线程阻塞时仍能识别超时。
				const int64_t Now = time_get_nanoseconds().count();
				const auto Snapshot = m_Store.TryClaimReport(Now, TimeoutNanoseconds);
				if(!Snapshot.has_value())
					continue;
				try
				{
					pfnReport(pUser, Now, *Snapshot);
				}
				catch(...)
				{
					// 报告是尽力采集；失败也保留单次领取，不能从后台终止客户端。
				}
			}
		}
		catch(...)
		{
			m_Stop.store(true, std::memory_order_release);
			m_Store.StopWatchdog();
		}
	}

	void CWatchdog::Stop()
	{
		m_Store.StopWatchdog();
		m_Stop.store(true, std::memory_order_release);
		if(m_Thread.joinable())
			m_Thread.join();
	}

	const char *DumpStageName(EDumpStage Stage)
	{
		switch(Stage)
		{
		case EDumpStage::START_WORKER: return "start_worker";
		case EDumpStage::WAIT_WORKER: return "wait_worker";
		case EDumpStage::LOAD_LIBRARY: return "load_library";
		case EDumpStage::FIND_WRITER: return "find_writer";
		case EDumpStage::OPEN_FILE: return "open_file";
		case EDumpStage::WRITE_DUMP: return "write_dump";
		case EDumpStage::FLUSH_FILE: return "flush_file";
		case EDumpStage::CLOSE_FILE: return "close_file";
		case EDumpStage::PUBLISH_FILE: return "publish_file";
		case EDumpStage::COMPLETE: return "complete";
		}
		return "unknown";
	}

	static bool AppendReportText(const char *pReportPath, const char *pText)
	{
		IOHANDLE File = io_open(pReportPath, IOFLAG_APPEND);
		if(!File)
			return false;
		const unsigned Length = str_length(pText);
		const bool Written = io_write(File, pText, Length) == Length;
		const bool Synced = io_sync(File) == 0;
		const bool Closed = io_close(File) == 0;
		return Written && Synced && Closed;
	}

	bool AppendDumpResult(const char *pReportPath, const char *pDumpPath, const SDumpResult &Result)
	{
		char aBuf[IO_MAX_PATH_LENGTH + 256];
		str_format(aBuf, sizeof(aBuf),
			"Minidump status: %s\n"
			"Minidump path: %s\n"
			"Minidump stage: %s\n"
			"Minidump error: %lu\n",
			Result.Written() ? "written" : "failed", pDumpPath, DumpStageName(Result.m_Stage), Result.m_Error);
		return AppendReportText(pReportPath, aBuf);
	}

	bool AppendResolution(const char *pReportPath, int64_t LastHeartbeat, std::optional<int64_t> RecoveredAt)
	{
		if(!RecoveredAt)
			return AppendReportText(pReportPath, "Hang outcome: monitoring stopped\n");
		const auto DurationNs = static_cast<uint64_t>(*RecoveredAt) - static_cast<uint64_t>(LastHeartbeat);
		char aBuf[160];
		str_format(aBuf, sizeof(aBuf), "Hang outcome: recovered\nTotal stall duration: %.3f seconds\n", DurationNs / 1e9);
		return AppendReportText(pReportPath, aBuf);
	}

	EReportPrompt ReportPrompt(const char *pReportPath, std::string_view Text)
	{
		char aShown[IO_MAX_PATH_LENGTH + 16];
		if(!pReportPath || !crash_output::AppendPathSuffix(pReportPath, ".shown", aShown, sizeof(aShown)) || fs_is_file(aShown))
			return EReportPrompt::SKIP;
		if(str_endswith_nocase(pReportPath, "_fatal_report.txt"))
			return EReportPrompt::SHOW;

		// 启动扫描、独立报告进程和正在显示的窗口使用同一份落盘结果。
		// 旧报告没有阶段和恢复字段，继续按原来的 .shown 规则展示。
		std::optional<QmCrashReportFile::CText> Report;
		if(Text.empty())
		{
			Report = QmCrashReportFile::ReadFile(pReportPath);
			if(!Report)
				return EReportPrompt::SKIP;
			Text = std::string_view(Report->data(), Report->size());
		}
		auto Prompt = EReportPrompt::SHOW;
		while(!Text.empty())
		{
			const auto End = Text.find('\n');
			auto Line = Text.substr(0, End);
			if(Line.ends_with('\r'))
				Line.remove_suffix(1);
			if(Line == "Hang phase: startup" || Line == "Hang outcome: recovered" || Line == "Hang outcome: monitoring stopped")
				return EReportPrompt::SKIP;
			if(Line == "Hang phase: main_loop" || Line == "Hang phase: shutdown")
				Prompt = EReportPrompt::WATCH_FOR_RECOVERY;
			if(End == std::string_view::npos)
				break;
			Text.remove_prefix(End + 1);
		}
		return Prompt;
	}

#if defined(CONF_FAMILY_WINDOWS)
	namespace
	{
		using THandle = std::unique_ptr<void, decltype(&CloseHandle)>;

		HANDLE InheritedHandle(std::string_view Text)
		{
			uintptr_t Value = 0;
			const auto Parsed = std::from_chars(Text.data(), Text.data() + Text.size(), Value);
			if(Parsed.ec != std::errc{} || Parsed.ptr != Text.data() + Text.size())
				return nullptr;
			HANDLE Handle = reinterpret_cast<HANDLE>(Value);
			DWORD Flags = 0;
			return GetHandleInformation(Handle, &Flags) && (Flags & HANDLE_FLAG_INHERIT) ? Handle : nullptr;
		}

		// 只把本进程的只读句柄和已打开的候选文件交给同一可执行文件的采集分支。
		// 辅助进程不接收 PID 和文件名，不能自行打开目标或替换正式转储。
		DWORD StartDumpWorker(HANDLE File, PROCESS_INFORMATION &Process)
		{
			wchar_t aExecutable[IO_MAX_PATH_LENGTH];
			const DWORD Length = GetModuleFileNameW(nullptr, aExecutable, std::size(aExecutable));
			if(!Length || Length >= std::size(aExecutable))
				return Length ? ERROR_FILENAME_EXCED_RANGE : GetLastError();

			SIZE_T Bytes = 0;
			InitializeProcThreadAttributeList(nullptr, 1, 0, &Bytes);
			if(!Bytes)
				return GetLastError();
			auto pStorage = std::make_unique<unsigned char[]>(Bytes);
			auto *pList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(pStorage.get());
			if(!InitializeProcThreadAttributeList(pList, 1, 0, &Bytes))
				return GetLastError();
			const std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>, decltype(&DeleteProcThreadAttributeList)> Attributes(pList, &DeleteProcThreadAttributeList);

			HANDLE aHandles[2]{};
			const HANDLE Self = GetCurrentProcess();
			if(!DuplicateHandle(Self, Self, Self, &aHandles[0], PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, TRUE, 0))
				return GetLastError();
			const THandle Target(aHandles[0], &CloseHandle);
			if(!DuplicateHandle(Self, File, Self, &aHandles[1], GENERIC_WRITE, TRUE, 0))
				return GetLastError();
			const THandle Output(aHandles[1], &CloseHandle);
			if(!UpdateProcThreadAttribute(pList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, aHandles, sizeof(aHandles), nullptr, nullptr))
				return GetLastError();

			wchar_t aCommandLine[IO_MAX_PATH_LENGTH + 96];
			if(_snwprintf_s(aCommandLine, std::size(aCommandLine), _TRUNCATE, L"\"%ls\" --qm-hang-dump-worker %llu %llu",
				   aExecutable, static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(Target.get())), static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(Output.get()))) < 0)
				return ERROR_FILENAME_EXCED_RANGE;

			STARTUPINFOEXW Startup{};
			Startup.StartupInfo.cb = sizeof(Startup);
			Startup.StartupInfo.dwFlags = STARTF_USESHOWWINDOW;
			Startup.StartupInfo.wShowWindow = SW_HIDE;
			Startup.lpAttributeList = Attributes.get();
			if(!CreateProcessW(aExecutable, aCommandLine, nullptr, nullptr, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &Startup.StartupInfo, &Process))
				return GetLastError();
			return ERROR_SUCCESS;
		}

		SDumpResult CaptureHang(HANDLE File)
		{
			PROCESS_INFORMATION Process{};
			const DWORD Error = StartDumpWorker(File, Process);
			if(Error != ERROR_SUCCESS)
				return {EDumpStage::START_WORKER, Error};
			CloseHandle(Process.hThread);
			const THandle Worker(Process.hProcess, &CloseHandle);
			// 不让看门狗的 Stop 在辅助进程异常时无限等待。仅收尾本次创建的采集进程。
			const DWORD Wait = WaitForSingleObject(Worker.get(), 6000);
			if(Wait != WAIT_OBJECT_0)
			{
				const DWORD WaitError = Wait == WAIT_TIMEOUT ? ERROR_TIMEOUT : GetLastError();
				if(TerminateProcess(Worker.get(), WaitError))
					WaitForSingleObject(Worker.get(), 500);
				return {EDumpStage::WAIT_WORKER, WaitError};
			}
			DWORD ExitCode = 0;
			if(!GetExitCodeProcess(Worker.get(), &ExitCode))
				return {EDumpStage::WAIT_WORKER, GetLastError()};
			if(ExitCode == ERROR_MOD_NOT_FOUND)
				return {EDumpStage::LOAD_LIBRARY, ExitCode};
			if(ExitCode == ERROR_PROC_NOT_FOUND)
				return {EDumpStage::FIND_WRITER, ExitCode};
			if(ExitCode != ERROR_SUCCESS)
				return {EDumpStage::WRITE_DUMP, ExitCode};

			// 子进程提前退出也可能返回零。检查实际写出的头和流目录后才允许发布。
			LARGE_INTEGER Length{};
			MINIDUMP_HEADER Header{};
			DWORD Read = 0;
			if(!GetFileSizeEx(File, &Length) || !SetFilePointerEx(File, {}, nullptr, FILE_BEGIN) ||
				!ReadFile(File, &Header, sizeof(Header), &Read, nullptr))
				return {EDumpStage::WRITE_DUMP, GetLastError()};
			if(Read != sizeof(Header) || Header.Signature != MINIDUMP_SIGNATURE || Header.NumberOfStreams == 0 ||
				Header.StreamDirectoryRva < sizeof(Header) ||
				Header.StreamDirectoryRva + uint64_t{Header.NumberOfStreams} * sizeof(MINIDUMP_DIRECTORY) > static_cast<uint64_t>(Length.QuadPart))
				return {EDumpStage::WRITE_DUMP, ERROR_INVALID_DATA};
			return {EDumpStage::COMPLETE, ERROR_SUCCESS};
		}
	}

	std::optional<int> RunDumpWorker(int argc, const char **ppArgv) noexcept
	{
		if(argc < 2 || str_comp(ppArgv[1], "--qm-hang-dump-worker") != 0)
			return std::nullopt;
		if(argc != 4)
			return ERROR_INVALID_PARAMETER;
		SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
		const HANDLE Target = InheritedHandle(ppArgv[2]);
		const HANDLE Output = InheritedHandle(ppArgv[3]);
		const DWORD ProcessId = Target ? GetProcessId(Target) : 0;
		if(!ProcessId || ProcessId == GetCurrentProcessId() || !Output || GetFileType(Output) != FILE_TYPE_DISK)
			return ERROR_INVALID_HANDLE;

		const std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(&FreeLibrary)> Module(LoadLibraryW(L"dbghelp.dll"), &FreeLibrary);
		if(!Module)
			return ERROR_MOD_NOT_FOUND;
		const auto pWriter = reinterpret_cast<decltype(&::MiniDumpWriteDump)>(GetProcAddress(Module.get(), "MiniDumpWriteDump"));
		if(!pWriter)
			return ERROR_PROC_NOT_FOUND;
		// 卡死定位仅需模块和线程栈，不遍历播放器等外部资源的句柄，也不追踪间接引用。
		if(!pWriter(Target, ProcessId, Output, MiniDumpNormal, nullptr, nullptr, nullptr))
		{
			const DWORD Error = GetLastError();
			return static_cast<int>(Error ? Error : ERROR_WRITE_FAULT);
		}
		return ERROR_SUCCESS;
	}

	SDumpResult WriteDump(const char *pFilename, FEncodeFilename pfnEncode, const crash_output::SWindowsFileOperations *pOperations) noexcept
	{
		if(!pFilename || !pFilename[0] || !str_utf8_check(pFilename))
			return {EDumpStage::OPEN_FILE, ERROR_INVALID_PARAMETER};

		const crashdump_windows::CMiniDumpWriteGuard DumpGuard;
		if(!DumpGuard.Acquired())
			return {EDumpStage::WRITE_DUMP, ERROR_BUSY};

		EDumpStage Stage = EDumpStage::OPEN_FILE;
		try
		{
			char aCandidate[IO_MAX_PATH_LENGTH];
			if(!crash_output::AppendPathSuffix(pFilename, ".tmp", aCandidate, sizeof(aCandidate)))
				return {Stage, ERROR_FILENAME_EXCED_RANGE};
			const std::wstring Filename = pfnEncode ? pfnEncode(pFilename) : windows_utf8_to_wide(pFilename);
			const std::wstring Candidate = pfnEncode ? pfnEncode(aCandidate) : windows_utf8_to_wide(aCandidate);
			HANDLE FileHandle = CreateFileW(Candidate.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			if(FileHandle == INVALID_HANDLE_VALUE)
				return {Stage, GetLastError()};
			crash_output::CWindowsFile File(FileHandle, pOperations);
			crash_output::CWriter Output(File);
			Stage = EDumpStage::START_WORKER;
			const auto Result = CaptureHang(FileHandle);
			if(!Result.Written())
			{
				Output.Finish(false);
				return Result;
			}
			if(!Output.Finish())
			{
				using EOperation = crash_output::CWindowsFile::EOperation;
				if(File.FailedOperation() == EOperation::FLUSH)
					Stage = EDumpStage::FLUSH_FILE;
				else if(File.FailedOperation() == EOperation::CLOSE)
					Stage = EDumpStage::CLOSE_FILE;
				return {Stage, File.Error()};
			}
			if(!crash_output::PublishWindowsOutput(Candidate.c_str(), Filename.c_str()))
			{
				File.Fail(GetLastError(), crash_output::CWindowsFile::EOperation::PUBLISH);
				return {EDumpStage::PUBLISH_FILE, File.Error()};
			}
			return {EDumpStage::COMPLETE, ERROR_SUCCESS};
		}
		catch(const std::bad_alloc &)
		{
			return {Stage, ERROR_NOT_ENOUGH_MEMORY};
		}
		catch(...)
		{
			return {Stage, ERROR_GEN_FAILURE};
		}
	}
#endif
}
