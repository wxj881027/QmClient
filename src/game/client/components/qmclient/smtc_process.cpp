#include "smtc_process.h"

#if defined(CONF_FAMILY_WINDOWS) && defined(_MSC_VER)
#include <base/log.h>
#include <base/time.h>

#include <windows.h>

#include <charconv>
#include <cstring>
#include <stdexcept>
#include <type_traits>

namespace QmSmtc
{
	using namespace std::chrono_literals;
	using CHandle = std::unique_ptr<void, decltype(&CloseHandle)>;
	using CView = std::unique_ptr<void, decltype(&UnmapViewOfFile)>;
	constexpr int MAX_SIDE = SystemMediaControls::ALBUM_ART_MAX_DIMENSION;
	constexpr unsigned VERSION = 1;

	// 固定大小的匿名映射只携带值。封面和命令各自保留到接收端取走。
	struct SExchange
	{
		unsigned m_Version = VERSION;
		unsigned m_Size = sizeof(SExchange);
		uint64_t m_FirstGeneration;
		std::atomic_bool m_Stop{false};
		std::atomic_uint m_Heartbeat{0};
		SRequests m_Requests{};
		SPlayback m_Playback{};
		SystemMediaControls::STimelineProperties m_Timeline{};
		SystemMediaControls::SAlbumArtGradient m_Gradient{};
		int m_ArtSide = -1;
		uint8_t m_aOriginal[MAX_SIDE * MAX_SIDE * 4];
		uint8_t m_aCircular[MAX_SIDE * MAX_SIDE * 4];
	};
	static_assert(std::is_trivially_copyable_v<SPlayback> && std::is_trivially_copyable_v<SRequests>);
	static_assert(std::is_trivially_copyable_v<SystemMediaControls::SAlbumArtGradient>);
	static_assert(std::atomic_bool::is_always_lock_free && std::atomic_uint::is_always_lock_free);

	static void Require(bool Success)
	{
		if(!Success)
			throw std::runtime_error("SMTC IPC failed");
	}

	void SRequests::Append(const SRequests &Newer)
	{
		Require(Newer.m_Count <= Newer.m_aCommands.size() && m_Count <= m_aCommands.size());
		if(Newer.m_Count)
		{
			if(m_SessionGeneration != Newer.m_SessionGeneration)
				m_Count = 0;
			m_SessionGeneration = Newer.m_SessionGeneration;
			for(size_t i = 0; i < Newer.m_Count && m_Count < m_aCommands.size(); ++i)
				m_aCommands[m_Count++] = Newer.m_aCommands[i];
		}
		if(Newer.m_Volume.m_Generation)
			m_Volume = Newer.m_Volume;
		m_ReloadArt |= Newer.m_ReloadArt;
	}

	CSignal::CSignal() :
		m_pEvent(CreateEventW(nullptr, FALSE, FALSE, nullptr))
	{
		Require(m_pEvent != nullptr);
	}

	CSignal::~CSignal() { CloseHandle(m_pEvent); }
	void CSignal::Notify() const noexcept { SetEvent(m_pEvent); }
	void CSignal::Wait(unsigned TimeoutMs) const { Require(WaitForSingleObject(m_pEvent, TimeoutMs) != WAIT_FAILED); }

	class CLock
	{
		HANDLE m_Mutex;

	public:
		explicit CLock(HANDLE Mutex) :
			m_Mutex(Mutex)
		{
			// 对端在写入时退出，整份快照作废。
			const DWORD Result = WaitForSingleObject(Mutex, 250);
			if(Result == WAIT_ABANDONED)
				ReleaseMutex(Mutex);
			Require(Result == WAIT_OBJECT_0);
		}
		~CLock() { ReleaseMutex(m_Mutex); }
	};

	struct CChannel::SImpl
	{
		CHandle m_Job{nullptr, CloseHandle};
		CHandle m_Process{nullptr, CloseHandle};
		CHandle m_Mapping{nullptr, CloseHandle};
		CHandle m_Mutex{nullptr, CloseHandle};
		CHandle m_Request{nullptr, CloseHandle};
		CHandle m_Update{nullptr, CloseHandle};
		CView m_View{nullptr, UnmapViewOfFile};

		SExchange &Data() const { return *static_cast<SExchange *>(m_View.get()); }

		void Map()
		{
			m_View.reset(MapViewOfFile(m_Mapping.get(), FILE_MAP_WRITE, 0, 0, sizeof(SExchange)));
			Require(m_View != nullptr);
		}

		void Launch()
		{
			// 客户端异常退出时由系统回收辅助进程，包含卡在 WinRT 内的线程。
			m_Job.reset(CreateJobObjectW(nullptr, nullptr));
			JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits{};
			Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
			Require(m_Job && SetInformationJobObject(m_Job.get(), JobObjectExtendedLimitInformation, &Limits, sizeof(Limits)));

			wchar_t aPath[32768];
			const DWORD Length = GetModuleFileNameW(nullptr, aPath, std::size(aPath));
			Require(Length && Length < std::size(aPath));
			std::wstring Command = L"\"" + std::wstring(aPath) + L"\" --qm-smtc-worker";
			HANDLE aHandles[] = {m_Mapping.get(), m_Mutex.get(), m_Request.get(), m_Update.get()};
			for(const auto Handle : aHandles)
				Command += L" " + std::to_wstring(reinterpret_cast<uintptr_t>(Handle));

			SIZE_T Size = 0;
			InitializeProcThreadAttributeList(nullptr, 1, 0, &Size);
			auto pBuffer = std::make_unique<unsigned char[]>(Size);
			auto *pList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(pBuffer.get());
			Require(InitializeProcThreadAttributeList(pList, 1, 0, &Size));
			STARTUPINFOEXW Startup{};
			Startup.StartupInfo.cb = sizeof(Startup);
			Startup.lpAttributeList = pList;
			PROCESS_INFORMATION Info{};
			const bool Created = UpdateProcThreadAttribute(pList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, aHandles, sizeof(aHandles), nullptr, nullptr) &&
					     CreateProcessW(aPath, Command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT,
						     nullptr, nullptr, &Startup.StartupInfo, &Info);
			DeleteProcThreadAttributeList(pList);
			Require(Created);
			CHandle Thread(Info.hThread, CloseHandle);
			m_Process.reset(Info.hProcess);
			for(const auto Handle : aHandles)
				SetHandleInformation(Handle, HANDLE_FLAG_INHERIT, 0);
			if(!AssignProcessToJobObject(m_Job.get(), m_Process.get()) || ResumeThread(Thread.get()) == DWORD(-1))
			{
				TerminateProcess(m_Process.get(), 1);
				throw std::runtime_error("SMTC worker startup failed");
			}
		}
	};

	CChannel::CChannel(uint64_t Generation) :
		m_pImpl(std::make_unique<SImpl>())
	{
		auto &Ipc = *m_pImpl;
		SECURITY_ATTRIBUTES Attributes{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
		Ipc.m_Mapping.reset(CreateFileMappingW(INVALID_HANDLE_VALUE, &Attributes, PAGE_READWRITE, 0, sizeof(SExchange), nullptr));
		Ipc.m_Mutex.reset(CreateMutexW(&Attributes, FALSE, nullptr));
		Ipc.m_Request.reset(CreateEventW(&Attributes, FALSE, FALSE, nullptr));
		Ipc.m_Update.reset(CreateEventW(&Attributes, FALSE, FALSE, nullptr));
		Require(Ipc.m_Mapping && Ipc.m_Mutex && Ipc.m_Request && Ipc.m_Update);
		Ipc.Map();
		new(Ipc.m_View.get()) SExchange;
		Ipc.Data().m_FirstGeneration = Generation;
		Ipc.Launch();
	}

	static HANDLE InheritedHandle(const char *pArg)
	{
		uintptr_t Value = 0;
		const auto *pEnd = pArg + std::strlen(pArg);
		const auto Result = std::from_chars(pArg, pEnd, Value);
		HANDLE Handle = reinterpret_cast<HANDLE>(Value);
		DWORD Flags;
		Require(Result.ec == std::errc{} && Result.ptr == pEnd && Value &&
			GetHandleInformation(Handle, &Flags) && (Flags & HANDLE_FLAG_INHERIT));
		Require(SetHandleInformation(Handle, HANDLE_FLAG_INHERIT, 0));
		return Handle;
	}

	CChannel::CChannel(int argc, const char **ppArgv) :
		m_pImpl(std::make_unique<SImpl>())
	{
		Require(argc == 6);
		SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
		auto &Ipc = *m_pImpl;
		Ipc.m_Mapping.reset(InheritedHandle(ppArgv[2]));
		Ipc.m_Mutex.reset(InheritedHandle(ppArgv[3]));
		Ipc.m_Request.reset(InheritedHandle(ppArgv[4]));
		Ipc.m_Update.reset(InheritedHandle(ppArgv[5]));
		Ipc.Map();
		Require(Ipc.Data().m_Version == VERSION && Ipc.Data().m_Size == sizeof(SExchange));
	}

	CChannel::~CChannel()
	{
		if(m_pImpl->m_Process)
		{
			m_pImpl->Data().m_Stop.store(true);
			SetEvent(m_pImpl->m_Request.get());
			// 超时后由 Job 收尾，游戏退出不依赖系统媒体调用返回。
			WaitForSingleObject(m_pImpl->m_Process.get(), 350);
		}
	}

	uint64_t CChannel::FirstGeneration() const { return m_pImpl->Data().m_FirstGeneration; }
	const std::atomic_bool &CChannel::StopRequested() const { return m_pImpl->Data().m_Stop; }

	bool CChannel::WaitForRequest(const CSignal &Local, unsigned TimeoutMs)
	{
		HANDLE aHandles[] = {m_pImpl->m_Request.get(), Local.m_pEvent};
		const DWORD Result = WaitForMultipleObjects(std::size(aHandles), aHandles, FALSE, TimeoutMs);
		Require(Result != WAIT_FAILED);
		return Result == WAIT_OBJECT_0;
	}

	SRequests CChannel::TakeRequests()
	{
		const CLock Lock(m_pImpl->m_Mutex.get());
		auto &Data = m_pImpl->Data();
		++Data.m_Heartbeat;
		Require(Data.m_Requests.m_Count <= Data.m_Requests.m_aCommands.size());
		return std::exchange(Data.m_Requests, {});
	}

	void CChannel::Publish(const SPlayback &Playback, const SystemMediaControls::STimelineProperties &Timeline, const TAlbumArtUpdate &Art)
	{
		{
			const CLock Lock(m_pImpl->m_Mutex.get());
			auto &Data = m_pImpl->Data();
			Data.m_Playback = Playback;
			Data.m_Timeline = Timeline;
			if(Art && *Art)
			{
				const auto &Original = (*Art)->m_Original;
				const auto &Circular = (*Art)->m_Circular;
				const auto Side = Original.m_Width;
				Require(Side > 0 && Side <= MAX_SIDE && Original.m_Height == Side && Circular.m_Width == Side &&
					Circular.m_Height == Side && Original.m_pData && Circular.m_pData);
				Data.m_Gradient = (*Art)->m_Gradient;
				Data.m_ArtSide = static_cast<int>(Side);
				std::memcpy(Data.m_aOriginal, Original.m_pData, Side * Side * 4);
				std::memcpy(Data.m_aCircular, Circular.m_pData, Side * Side * 4);
			}
			else if(Art || !Playback.m_SessionGeneration)
				Data.m_ArtSide = 0;
		}
		Require(SetEvent(m_pImpl->m_Update.get()));
	}

	static void ApplyTimeline(SPlayback &State, const SystemMediaControls::STimelineProperties &Timeline)
	{
		// time_get_impl 的起点属于当前进程，不能沿用辅助进程的 tick。
		FILETIME Now;
		GetSystemTimeAsFileTime(&Now);
		const int64_t Utc = (static_cast<int64_t>(Now.dwHighDateTime) << 32) | Now.dwLowDateTime;
		const auto Snapshot = SystemMediaControls::NormalizeTimelineProperties(Timeline, Utc, time_get_impl(), time_freq());
		State.m_PositionMs = Snapshot.m_PositionMs;
		State.m_DurationMs = Snapshot.m_DurationMs;
		State.m_PositionUpdatedTick = Snapshot.m_PositionUpdatedTick;
	}

	template<size_t N>
	static bool ValidText(const char (&aText)[N])
	{
		return std::memchr(aText, 0, N) && str_utf8_check(aText);
	}

	void CChannel::Pump(CReceiver &Receiver, const std::atomic_bool &Enabled, const std::atomic_bool &Stop)
	{
		auto &Ipc = *m_pImpl;
		auto &Data = Ipc.Data();
		HANDLE aHandles[] = {Ipc.m_Process.get(), Receiver.m_Changed.m_pEvent, Ipc.m_Update.get()};
		auto LastActive = std::chrono::steady_clock::now();
		unsigned Heartbeat = 0;
		while(Enabled.load() && !Stop.load())
		{
			const DWORD Result = WaitForMultipleObjects(std::size(aHandles), aHandles, FALSE, 1000);
			if(!Enabled.load() || Stop.load())
				return;
			if(Result == WAIT_OBJECT_0)
			{
				DWORD Code = 0;
				GetExitCodeProcess(Ipc.m_Process.get(), &Code);
				log_warn("smtc", "media worker exited unexpectedly (0x%08lx)", Code);
				return;
			}
			Require(Result != WAIT_FAILED);
			const auto Now = std::chrono::steady_clock::now();
			const unsigned Current = Data.m_Heartbeat.load();
			if(Current != Heartbeat)
			{
				LastActive = Now;
				Heartbeat = Current;
			}
			if(Now - LastActive >= 30s)
			{
				log_warn("smtc", "media worker timed out after 30 seconds");
				return;
			}
			if(Result == WAIT_OBJECT_0 + 1)
			{
				const auto Requests = Receiver.Collect();
				{
					const CLock Lock(Ipc.m_Mutex.get());
					Data.m_Requests.Append(Requests);
				}
				Require(SetEvent(Ipc.m_Request.get()));
			}
			else if(Result == WAIT_OBJECT_0 + 2)
			{
				SPlayback Playback;
				SystemMediaControls::STimelineProperties Timeline;
				TAlbumArtUpdate Art;
				{
					const CLock Lock(Ipc.m_Mutex.get());
					Playback = Data.m_Playback;
					Timeline = Data.m_Timeline;
					const int Side = std::exchange(Data.m_ArtSide, -1);
					Require(Side >= -1 && Side <= MAX_SIDE);
					if(Side == 0)
						Art.emplace();
					else if(Side > 0)
					{
						Art.emplace(std::make_unique<SDecodedAlbumArt>(Data.m_aOriginal, Data.m_aCircular, Side, Side));
						Require((*Art)->m_Original.m_pData && (*Art)->m_Circular.m_pData);
						(*Art)->m_Gradient = Data.m_Gradient;
					}
				}
				Require(ValidText(Playback.m_aSourceAppId) && ValidText(Playback.m_aTitle) && ValidText(Playback.m_aArtist) &&
					ValidText(Playback.m_aAlbum) && std::isfinite(Playback.m_PlaybackRate) && std::isfinite(Playback.m_Volume) &&
					Playback.m_PlaybackState <= CSystemMediaControls::EPlaybackState::Stopped);
				ApplyTimeline(Playback, Timeline);
				Receiver.Receive(Playback, Art);
			}
		}
	}

	void CReceiver::Supervise(const std::atomic_bool &Enabled, const std::atomic_bool &Stop)
	{
		// 新进程即使选回同一播放器，也不能接收上一轮的按钮或音量操作。
		static std::atomic_uint s_Epoch{0};
		auto Delay = 500ms;
		while(!Stop.load())
		{
			if(!Enabled.load())
			{
				Delay = 500ms;
				m_Changed.Wait(200);
				continue;
			}
			const auto Start = std::chrono::steady_clock::now();
			try
			{
				CChannel Channel((static_cast<uint64_t>(++s_Epoch) << 32) | 1);
				Channel.Pump(*this, Enabled, Stop);
			}
			catch(const std::exception &Error)
			{
				// 创建失败、锁超时或数据损坏时关闭整条通道，避免回退到游戏进程内。
				log_warn("smtc", "media worker unavailable (%s)", Error.what());
			}
			Reset();
			const auto Now = std::chrono::steady_clock::now();
			if(Now - Start >= 1min)
				Delay = 500ms;
			const auto RetryAt = Now + Delay;
			while(!Stop.load() && Enabled.load() && std::chrono::steady_clock::now() < RetryAt)
				m_Changed.Wait(100);
			Delay = std::min(Delay * 2, 30000ms);
		}
	}
}
#endif
