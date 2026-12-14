#include "qm_crash_monitor.h"

#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_CRASHDUMP)

#include <base/crash_output.h>
#include <base/crashdump.h>
#include <base/fs.h>
#include <base/str.h>
#include <base/system.h>
#include <base/windows.h>

#include <engine/client.h>
#include <engine/shared/qm_crash_context.h>

#include <game/version.h>

#include <atomic>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <memory>
#include <new>
#include <string_view>
#include <utility>

// 在引擎头之后引入 Windows 宏，避免 ERROR 与客户端枚举冲突。
#include <base/crash_output_windows.h>

namespace QmCrashMonitor
{
	using QmCrashContext::EPhase;

	// 子进程只在主进程退出后读现场。共享页不保存指针、聊天、服务器地址或配置原文。
	struct SState
	{
		DWORD m_ProcessId = GetCurrentProcessId();
		DWORD m_MainThreadId = GetCurrentThreadId();
		wchar_t m_aReportPath[IO_MAX_PATH_LENGTH]{};
		char m_aBackend[16] = "unknown";
		std::atomic<EPhase> m_Phase{EPhase::STARTUP};
		std::atomic<int> m_ClientState{-1};
		std::atomic<int> m_Tick{-1};
		std::atomic<unsigned> m_Recorders{0};
		std::atomic<unsigned> m_SuppressDialog{0};
		std::atomic<unsigned> m_WatchdogSeconds{0};
	};
	static_assert(std::atomic<int>::is_always_lock_free && std::atomic<unsigned>::is_always_lock_free);

	using CHandle = std::unique_ptr<void, decltype(&CloseHandle)>;
	using CView = std::unique_ptr<void, decltype(&UnmapViewOfFile)>;

	static DWORD Launch(HANDLE Process, HANDLE Mapping) noexcept
	{
		wchar_t aExecutable[IO_MAX_PATH_LENGTH];
		const DWORD Length = GetModuleFileNameW(nullptr, aExecutable, std::size(aExecutable));
		if(!Length || Length >= std::size(aExecutable))
			return 0;
		wchar_t aCommand[IO_MAX_PATH_LENGTH + 96];
		if(_snwprintf_s(aCommand, std::size(aCommand), _TRUNCATE, L"\"%ls\" --qm-crash-monitor %llu %llu", aExecutable,
			   static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(Process)),
			   static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(Mapping))) < 0)
			return 0;

		// 只继承这两个句柄，避免持有客户端的日志管道、网络连接或录制文件。
		SIZE_T Size = 0;
		InitializeProcThreadAttributeList(nullptr, 1, 0, &Size);
		if(!Size)
			return 0;
		std::unique_ptr<unsigned char[]> pStorage(new(std::nothrow) unsigned char[Size]);
		auto *pList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(pStorage.get());
		if(!pList || !InitializeProcThreadAttributeList(pList, 1, 0, &Size))
			return 0;
		HANDLE aHandles[] = {Process, Mapping};
		STARTUPINFOEXW Startup{};
		Startup.StartupInfo.cb = sizeof(Startup);
		Startup.lpAttributeList = pList;
		PROCESS_INFORMATION Info{};
		const bool Created = UpdateProcThreadAttribute(pList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, aHandles, sizeof(aHandles), nullptr, nullptr) &&
				     CreateProcessW(aExecutable, aCommand, nullptr, nullptr, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
					     nullptr, nullptr, &Startup.StartupInfo, &Info);
		DeleteProcThreadAttributeList(pList);
		if(!Created)
			return 0;
		CloseHandle(Info.hThread);
		CloseHandle(Info.hProcess);
		return Info.dwProcessId;
	}

	unsigned CMonitor::Start(const char *pLogPath) noexcept
	try
	{
		if(m_pState || !pLogPath || !str_endswith(pLogPath, ".RTP"))
			return 0;
		char aPath[IO_MAX_PATH_LENGTH];
		wchar_t aWidePath[IO_MAX_PATH_LENGTH];
		if(!crash_output::MakeSidecarPath(pLogPath, "_fatal_report.txt", aPath, sizeof(aPath)) ||
			!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, aPath, -1, aWidePath, std::size(aWidePath)))
			return 0;

		CHandle Mapping(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(SState), nullptr), CloseHandle);
		if(!Mapping)
			return 0;
		CView View(MapViewOfFile(Mapping.get(), FILE_MAP_WRITE, 0, 0, sizeof(SState)), UnmapViewOfFile);
		if(!View)
			return 0;
		std::shared_ptr<SState> pState(new(View.release()) SState, UnmapViewOfFile);
		const DWORD Length = GetFullPathNameW(aWidePath, std::size(pState->m_aReportPath), pState->m_aReportPath, nullptr);
		if(!Length || Length >= std::size(pState->m_aReportPath))
			return 0;

		// 继承的是本次启动的进程对象，主进程即刻退出或系统复用 PID 也不会观察错目标。
		const HANDLE Self = GetCurrentProcess();
		HANDLE Handle = nullptr;
		if(!DuplicateHandle(Self, Self, Self, &Handle, SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, TRUE, 0))
			return 0;
		CHandle Process(Handle, CloseHandle);
		if(!DuplicateHandle(Self, Mapping.get(), Self, &Handle, FILE_MAP_READ, TRUE, 0))
			return 0;
		CHandle ReadOnly(Handle, CloseHandle);
		const DWORD MonitorId = Launch(Process.get(), ReadOnly.get());
		if(MonitorId)
		{
			m_pState = std::move(pState);
			QmCrashContext::gs_pPhase = &m_pState->m_Phase;
		}
		return MonitorId;
	}
	catch(const std::bad_alloc &)
	{
		return 0;
	}

	CMonitor::~CMonitor()
	{
		if(m_pState)
			QmCrashContext::gs_pPhase = nullptr;
	}

	std::shared_ptr<std::atomic<unsigned>> CMonitor::WatchdogTimeout() const noexcept
	{
		return m_pState ? std::shared_ptr<std::atomic<unsigned>>(m_pState, &m_pState->m_WatchdogSeconds) : nullptr;
	}

	void CMonitor::RecordHeartbeat(int State, int Tick, unsigned Recorders) noexcept
	{
		if(!m_pState)
			return;
		m_pState->m_ClientState.store(State, std::memory_order_relaxed);
		m_pState->m_Tick.store(Tick, std::memory_order_relaxed);
		m_pState->m_Recorders.store(Recorders, std::memory_order_relaxed);
	}

	void CMonitor::SetBackend(const char *pBackend) noexcept
	{
		if(m_pState && pBackend)
			str_copy(m_pState->m_aBackend, pBackend);
	}

	void CMonitor::SuppressDialog() noexcept
	{
		if(m_pState)
			m_pState->m_SuppressDialog.store(1, std::memory_order_relaxed);
	}

	static HANDLE ParseHandle(const char *pValue) noexcept
	{
		uintptr_t Value = 0;
		const char *pEnd = pValue + std::strlen(pValue);
		const auto Result = std::from_chars(pValue, pEnd, Value);
		if(Result.ec != std::errc{} || Result.ptr != pEnd || !Value)
			return nullptr;
		const HANDLE Handle = reinterpret_cast<HANDLE>(Value);
		DWORD Flags;
		return GetHandleInformation(Handle, &Flags) && (Flags & HANDLE_FLAG_INHERIT) ? Handle : nullptr;
	}

	static const char *ExitName(DWORD Code)
	{
		// 普通退出、启动失败和手动结束进程都不应被当成堆损坏。
		switch(Code)
		{
		case 0xC0000374: return "STATUS_HEAP_CORRUPTION";
		case 0xC0000409: return "STATUS_STACK_BUFFER_OVERRUN / fast fail";
		case 0xC0000602: return "STATUS_FAIL_FAST_EXCEPTION";
		default: return nullptr;
		}
	}

	static const char *PhaseName(EPhase Phase)
	{
		switch(Phase)
		{
		case EPhase::STARTUP: return "startup";
		case EPhase::MAIN_LOOP: return "main loop";
		case EPhase::UPDATE: return "update";
		case EPhase::RENDER: return "render";
		case EPhase::DEMO_START: return "demo start";
		case EPhase::DEMO_SNAPSHOT: return "demo snapshot";
		case EPhase::DEMO_MESSAGE: return "demo message";
		case EPhase::DEMO_STOP: return "demo stop";
		case EPhase::SHUTDOWN: return "shutdown";
		}
		return "unknown";
	}

	static bool Publish(const SState &State, DWORD Code, const char *pName, unsigned Timeout, const wchar_t *pPath)
	{
		wchar_t aCandidate[IO_MAX_PATH_LENGTH + 32];
		if(_snwprintf_s(aCandidate, std::size(aCandidate), _TRUNCATE, L"%ls.%lu.tmp", pPath, GetCurrentProcessId()) < 0)
			return false;
		const HANDLE Handle = CreateFileW(aCandidate, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
		if(Handle == INVALID_HANDLE_VALUE)
			return false;
		crash_output::CWindowsFile File(Handle);
		crash_output::CWriter Writer(File);
		SYSTEMTIME Now;
		GetLocalTime(&Now);
		const unsigned Recorders = State.m_Recorders.load(std::memory_order_relaxed);
		const auto Active = [Recorders](int Index) { return (Recorders >> Index) & 1U; };
		char aReport[2048];
		if(Timeout)
		{
			str_format(aReport, sizeof(aReport),
				"QmClient forced exit report\r\nReport type: forced-exit\r\n"
				"Reason: Shutdown watchdog timed out after %u seconds\r\n", Timeout);
			Writer.WriteText(aReport);
		}
		else
		{
			Writer.WriteText("QmClient fatal error report\r\nReport type: fatal-crash\r\n"
					 "Reason: Windows process exited without an in-process fatal report\r\n");
		}
		str_format(aReport, sizeof(aReport),
			"Timestamp: %04u-%02u-%02u %02u:%02u:%02u.%03u\r\n"
			"Exit code: 0x%08lX (%s)\r\n"
			"Process ID: %lu\r\n"
			"Game version: QmClient %s / DDNet %s %s\r\n"
			"Platform: %s %s\r\n"
			"Graphics backend: %.15s\r\n"
			"Main thread ID: %lu\r\n"
			"Main thread phase: %s\r\n"
			"Last heartbeat (client state, main tick): %d, %d\r\n"
			"Recorders: manual=%u auto=%u race=%u replay=%u\r\n"
			"Only the exit status and last client activity are available. Faulting thread and stack are unknown.\r\n",
			(unsigned)Now.wYear, (unsigned)Now.wMonth, (unsigned)Now.wDay, (unsigned)Now.wHour,
			(unsigned)Now.wMinute, (unsigned)Now.wSecond, (unsigned)Now.wMilliseconds,
			Code, pName, State.m_ProcessId, QMCLIENT_VERSION, GAME_RELEASE_VERSION, GIT_SHORTREV_HASH ? GIT_SHORTREV_HASH : "",
			CONF_PLATFORM_STRING, CONF_ARCH_STRING, State.m_aBackend, State.m_MainThreadId,
			PhaseName(State.m_Phase.load(std::memory_order_relaxed)),
			State.m_ClientState.load(std::memory_order_relaxed), State.m_Tick.load(std::memory_order_relaxed),
			Active(RECORDER_MANUAL), Active(RECORDER_AUTO), Active(RECORDER_RACE), Active(RECORDER_REPLAYS));
		Writer.WriteText(aReport);
		// 不替换进程内已经发布的报告，候选文件不参与下次启动的检索。
		return Writer.Finish() && MoveFileExW(aCandidate, pPath, MOVEFILE_WRITE_THROUGH);
	}

	int Run(const char *pProcessHandle, const char *pMappingHandle) noexcept
	{
		const HANDLE Process = ParseHandle(pProcessHandle);
		const HANDLE Mapping = ParseHandle(pMappingHandle);
		if(!Process || !Mapping || Process == Mapping)
			return 2;
		const DWORD ProcessId = GetProcessId(Process);
		if(!ProcessId || ProcessId == GetCurrentProcessId())
			return 2;
		CView View(MapViewOfFile(Mapping, FILE_MAP_READ, 0, 0, sizeof(SState)), UnmapViewOfFile);
		if(!View)
			return 2;
		const auto &State = *static_cast<const SState *>(View.get());
		if(State.m_ProcessId != ProcessId || WaitForSingleObject(Process, INFINITE) != WAIT_OBJECT_0)
			return 2;
		DWORD Code;
		if(!GetExitCodeProcess(Process, &Code))
			return 2;
		const unsigned Timeout = Code == 0 ? State.m_WatchdogSeconds.load(std::memory_order_relaxed) : 0;
		const char *pName = Timeout ? "shutdown watchdog" : ExitName(Code);
		if(!pName)
			return 0;

		// 文件名来自父进程建好的匿名映射。再次规范化并核对目录，命令行不接受输出路径。
		wchar_t aPath[IO_MAX_PATH_LENGTH];
		if(!std::wmemchr(State.m_aReportPath, 0, std::size(State.m_aReportPath)))
			return 2;
		const DWORD Length = GetFullPathNameW(State.m_aReportPath, std::size(aPath), aPath, nullptr);
		if(!Length || Length >= std::size(aPath))
			return 2;
		constexpr std::wstring_view FatalSuffix = L"_fatal_report.txt";
		if(!std::wstring_view(aPath, Length).ends_with(FatalSuffix))
			return 2;
		auto Path = windows_wide_to_utf8(aPath);
		if(!Path || Path->size() >= IO_MAX_PATH_LENGTH)
			return 2;
		fs_normalize_path(Path->data());
		const char *pBase = fs_filename(Path->c_str());
		const std::string_view Directory(Path->c_str(), pBase - Path->c_str());
		if(!Directory.ends_with("/dumps/QmClient_Crash/") || !str_valid_filename(pBase) || !str_startswith(pBase, GAME_NAME "_"))
			return 2;
		if(GetFileAttributesW(aPath) != INVALID_FILE_ATTRIBUTES)
			return 0;
		if(Timeout)
		{
			// 退出看门狗和正常退出都返回 0，只有前者显式写入超时时长。不弹窗也不参与崩溃补显。
			constexpr std::wstring_view ExitSuffix = L"_exit_report.txt";
			static_assert(ExitSuffix.size() < FatalSuffix.size());
			std::wmemcpy(aPath + Length - FatalSuffix.size(), ExitSuffix.data(), ExitSuffix.size() + 1);
		}
		if(!Publish(State, Code, pName, Timeout, aPath))
			return 1;
		if(!Timeout && !State.m_SuppressDialog.load(std::memory_order_relaxed))
			crashdump_launch_reporter_if_available(Path->c_str());
		return 0;
	}
}
#endif
