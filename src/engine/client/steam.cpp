#include "steam_client_path.h"
#include "steam_probe.h"
#include "steam_startup.h"

#include <base/fs.h>
#include <base/system.h>

#include <engine/shared/config.h>
#include <engine/steam.h>

#include <game/version.h>

#include <steam/steam_api_flat.h>

#if defined(CONF_FAMILY_WINDOWS)
#include <base/windows.h>

#include <windows.h>

#include <shellapi.h>

#include <cfenv>
#elif defined(CONF_PLATFORM_MACOS)
#include <base/os.h>
#elif defined(CONF_FAMILY_UNIX) && !defined(CONF_PLATFORM_ANDROID) && !defined(CONF_PLATFORM_EMSCRIPTEN)
#include <base/thread.h>

#include <sys/wait.h>

#include <cerrno>
#include <future>
#endif

namespace
{

	// Unix argv 拆分：引号内不拆词、引号本身去掉；没有引号语法的参数按空白切。
	std::vector<std::string> SplitSteamLaunchArguments(const char *pArguments)
	{
		std::vector<std::string> vArguments;
		if(pArguments == nullptr)
			return vArguments;
		std::string Current;
		char Quote = '\0';
		bool InToken = false;
		for(const char *pCursor = pArguments; *pCursor != '\0'; ++pCursor)
		{
			const char Ch = *pCursor;
			if(Quote != '\0')
			{
				if(Ch == Quote)
					Quote = '\0';
				else
					Current += Ch;
				continue;
			}
			if(Ch == '"' || Ch == '\'')
			{
				Quote = Ch;
				InToken = true;
			}
			else if(Ch == ' ' || Ch == '\t')
			{
				if(InToken)
				{
					vArguments.push_back(std::move(Current));
					Current.clear();
					InToken = false;
				}
			}
			else
			{
				Current += Ch;
				InToken = true;
			}
		}
		if(InToken)
			vArguments.push_back(std::move(Current));
		return vArguments;
	}

#if defined(CONF_FAMILY_WINDOWS)
	bool LaunchSteamWindows(const char *pPath, const char *pArguments)
	{
		const std::wstring WidePath = windows_utf8_to_wide(pPath);
		std::wstring WideParameters = windows_utf8_to_wide(pArguments != nullptr ? pArguments : "");
		if(!WideParameters.empty())
			WideParameters += L" ";
		WideParameters += L"-silent";
		SHELLEXECUTEINFOW Info = {};
		Info.cbSize = sizeof(Info);
		Info.lpVerb = L"open";
		Info.lpFile = WidePath.c_str();
		Info.lpParameters = WideParameters.c_str();
		Info.nShow = SW_SHOWMINNOACTIVE;
		// Steam 可能复用已启动的实例。这里只需要 shell 的启动结果。
		std::fenv_t Environment;
		const bool RestoreEnvironment = std::fegetenv(&Environment) == 0;
		const bool Launched = ShellExecuteExW(&Info) != 0;
		if(RestoreEnvironment)
			std::fesetenv(&Environment);
		return Launched;
	}
#elif defined(CONF_FAMILY_UNIX) && !defined(CONF_PLATFORM_ANDROID) && !defined(CONF_PLATFORM_MACOS) && !defined(CONF_PLATFORM_EMSCRIPTEN)
	bool LaunchSteamUnix(const char *pPath, const char *pArguments)
	{
		// 在启动前准备回收者，否则线程创建失败后就没有人等待子进程退出。
		std::promise<PROCESS> Launch;
		auto pResult = std::make_unique<std::future<PROCESS>>(Launch.get_future());
		void *pReaper = thread_try_init([](void *pUser) {
			const std::unique_ptr<std::future<PROCESS>> pChildResult(static_cast<std::future<PROCESS> *>(pUser));
			const PROCESS Child = pChildResult->get();
			if(Child == INVALID_PROCESS)
				return;
			while(true)
			{
				int Status;
				const pid_t Waited = waitpid(Child, &Status, 0);
				if(Waited == Child && (WIFEXITED(Status) || WIFSIGNALED(Status)))
					return;
				if(Waited < 0 && errno != EINTR)
					return;
			}
		},
			pResult.get(), "steam launch reaper");
		if(!pReaper)
			return false;
		pResult.release();
		thread_detach(pReaper);

		std::vector<std::string> vArguments = SplitSteamLaunchArguments(pArguments);
		vArguments.emplace_back("-silent");
		std::vector<const char *> apArguments;
		apArguments.reserve(vArguments.size());
		for(const std::string &Argument : vArguments)
			apArguments.push_back(Argument.c_str());
		const PROCESS Child = shell_execute(pPath, EShellExecuteWindowState::BACKGROUND, apArguments.data(), (int)apArguments.size());
		Launch.set_value(Child);
		return Child != INVALID_PROCESS;
	}
#endif

	const char *SteamSourceName(ESteamClientSource Source)
	{
		switch(Source)
		{
		case ESteamClientSource::NOT_FOUND: return "not found";
		case ESteamClientSource::MANUAL: return "manual path";
		case ESteamClientSource::REGISTRY: return "registry";
		case ESteamClientSource::RUNNING_PROCESS: return "running process";
		case ESteamClientSource::COMMON_DIRECTORY: return "common directory";
		case ESteamClientSource::ENVIRONMENT_PATH: return "PATH";
		case ESteamClientSource::PLATFORM_DIRECTORY: return "platform directory";
		}
		return "unknown";
	}

	class CSteam : public ISteam
	{
		HSteamPipe m_SteamPipe;
		ISteamApps *m_pSteamApps;
		ISteamFriends *m_pSteamFriends;
		char m_aPlayerName[16];
		bool m_GotConnectAddr;
		NETADDR m_ConnectAddr;

		void SetClientPresence()
		{
			SteamAPI_ISteamFriends_SetRichPresence(m_pSteamFriends, "status", CLIENT_NAME);
			SteamAPI_ISteamFriends_SetRichPresence(m_pSteamFriends, "steam_display", "#Status");
		}
		void ResetClientPresence()
		{
			SteamAPI_ISteamFriends_ClearRichPresence(m_pSteamFriends);
			SetClientPresence();
		}

	public:
		CSteam()
		{
			SteamAPI_ManualDispatch_Init();
			m_SteamPipe = SteamAPI_GetHSteamPipe();
			m_pSteamApps = SteamAPI_SteamApps_v008();
			m_pSteamFriends = SteamAPI_SteamFriends_v017();

			ReadLaunchCommandLine();
			str_copy(m_aPlayerName, SteamAPI_ISteamFriends_GetPersonaName(m_pSteamFriends));
			ResetClientPresence();
		}
		~CSteam() override
		{
			SteamAPI_Shutdown();
		}

		void ParseConnectString(const char *pConnect)
		{
			if(pConnect[0])
			{
				NETADDR Connect;
				if(net_host_lookup(pConnect, &Connect, NETTYPE_ALL) == 0)
				{
					m_ConnectAddr = Connect;
					m_GotConnectAddr = true;
				}
				else
				{
					dbg_msg("steam", "got unparsable connect string: '%s'", pConnect);
				}
			}
		}

		void ReadLaunchCommandLine()
		{
			char aConnect[NETADDR_MAXSTRSIZE];
			int ConnectSize = SteamAPI_ISteamApps_GetLaunchCommandLine(m_pSteamApps, aConnect, sizeof(aConnect));
			if(ConnectSize >= NETADDR_MAXSTRSIZE)
			{
				ConnectSize = NETADDR_MAXSTRSIZE - 1;
			}
			aConnect[ConnectSize] = 0;
			m_GotConnectAddr = false;
			ParseConnectString(aConnect);
		}

		void OnGameRichPresenceJoinRequested(GameRichPresenceJoinRequested_t *pEvent)
		{
			ParseConnectString(pEvent->m_aRGCHConnect);
		}

		const char *GetPlayerName() override
		{
			return m_aPlayerName;
		}

		const NETADDR *GetConnectAddress() override
		{
			if(m_GotConnectAddr)
			{
				return &m_ConnectAddr;
			}
			else
			{
				return nullptr;
			}
		}
		void ClearConnectAddress() override
		{
			m_GotConnectAddr = false;
		}

		void Update() override
		{
			SteamAPI_ManualDispatch_RunFrame(m_SteamPipe);
			CallbackMsg_t Callback;
			while(SteamAPI_ManualDispatch_GetNextCallback(m_SteamPipe, &Callback))
			{
				switch(Callback.m_iCallback)
				{
				case NewUrlLaunchParameters_t::k_iCallback:
					ReadLaunchCommandLine();
					break;
				case GameRichPresenceJoinRequested_t::k_iCallback:
					OnGameRichPresenceJoinRequested((GameRichPresenceJoinRequested_t *)Callback.m_pubParam);
					break;
				default:
					if(g_Config.m_Debug)
					{
						dbg_msg("steam/dbg", "unhandled callback id=%d", Callback.m_iCallback);
					}
				}
				SteamAPI_ManualDispatch_FreeLastCallback(m_SteamPipe);
			}
		}
		void ClearGameInfo() override
		{
			ResetClientPresence();
		}
		void SetGameInfo(const NETADDR &ServerAddr, const char *pMapName, bool AnnounceAddr) override
		{
			if(AnnounceAddr)
			{
				char aServerAddr[NETADDR_MAXSTRSIZE];
				net_addr_str(&ServerAddr, aServerAddr, sizeof(aServerAddr), true);
				SteamAPI_ISteamFriends_SetRichPresence(m_pSteamFriends, "connect", aServerAddr);
				SteamAPI_ISteamFriends_SetRichPresence(m_pSteamFriends, "steam_player_group", aServerAddr);
			}

			SteamAPI_ISteamFriends_SetRichPresence(m_pSteamFriends, "map", pMapName);
			SetClientPresence();
		}
	};

	class CSteamStub : public ISteam
	{
	public:
		const char *GetPlayerName() override { return nullptr; }
		const NETADDR *GetConnectAddress() override { return nullptr; }
		void ClearConnectAddress() override {}
		void Update() override {}
		void ClearGameInfo() override {}
		void SetGameInfo(const NETADDR &ServerAddr, const char *pMapName, bool AnnounceAddr) override {}
	};

} // namespace

#if defined(CONF_FAMILY_UNIX)
namespace
{
	// Unix 智能识别：标准安装脚本位置与常见二进制路径。
	bool SteamFindClientUnix(char *pBuffer, int BufferSize)
	{
#if defined(CONF_PLATFORM_MACOS)
		return steam_path::Accept("/Applications/Steam.app", pBuffer, BufferSize, fs_is_dir);
#else
		const char *apSystemCandidates[] = {"/usr/bin/steam", "/usr/local/bin/steam"};
		for(const char *pCandidate : apSystemCandidates)
		{
			if(steam_path::Accept(pCandidate, pBuffer, BufferSize, fs_is_file))
				return true;
		}
		const char *pHome = getenv("HOME");
		if(pHome == nullptr || pHome[0] == '\0')
			return false;
		const char *apHomeCandidates[] = {
			"/.steam/steam/steam.sh",
			"/.steam/root/steam.sh",
			"/.local/share/Steam/steam.sh",
		};
		for(const char *pCandidate : apHomeCandidates)
		{
			const auto Path = steam_path::Join(pHome, pCandidate);
			if(Path && steam_path::Accept(Path->data(), pBuffer, BufferSize, fs_is_file))
				return true;
		}
		return false;
#endif
	}
} // namespace
#endif

bool SteamFindClient(char *pBuffer, int BufferSize, ESteamClientSource *pSource, const char *pManualPath, std::string *pLaunchArguments)
{
	if(pLaunchArguments != nullptr)
		pLaunchArguments->clear();
	if(pSource != nullptr)
		*pSource = ESteamClientSource::NOT_FOUND;
	if(pBuffer == nullptr || BufferSize <= 0)
		return false;
	pBuffer[0] = '\0';
#if defined(CONF_PLATFORM_ANDROID)
	return false;
#else
	bool ManualFound = false;
	SSteamManualLaunch ManualLaunch;
#if defined(CONF_FAMILY_WINDOWS)
	ManualFound = SteamProbeValidateManualPath(pManualPath, pBuffer, BufferSize);
	if(ManualFound)
		ManualLaunch = ParseSteamManualLaunch(pManualPath, ESteamClientPlatform::WINDOWS);
#else
#if defined(CONF_PLATFORM_MACOS)
	ManualLaunch = ParseSteamManualLaunch(pManualPath, ESteamClientPlatform::MACOS);
	ManualFound = steam_path::Accept(ManualLaunch.m_Path.c_str(), pBuffer, BufferSize, fs_is_dir);
#else
	ManualLaunch = ParseSteamManualLaunch(pManualPath, ESteamClientPlatform::UNIX);
	ManualFound = steam_path::Accept(ManualLaunch.m_Path.c_str(), pBuffer, BufferSize, fs_is_file);
#endif
#endif
	if(ManualFound)
	{
		if(pSource != nullptr)
			*pSource = ESteamClientSource::MANUAL;
		if(pLaunchArguments != nullptr)
			*pLaunchArguments = ManualLaunch.m_Arguments;
		return true;
	}
#if defined(CONF_FAMILY_WINDOWS)
	return SteamProbeFindClientWindows(pBuffer, BufferSize, pSource);
#else
	const bool Found = SteamFindClientUnix(pBuffer, BufferSize);
	if(Found && pSource != nullptr)
		*pSource = ESteamClientSource::PLATFORM_DIRECTORY;
	return Found;
#endif
#endif
}

SSteamClientInfo SteamInspectClient(const char *pManualPath)
{
	SSteamClientInfo Info;
	SteamFindClient(Info.m_aPath, sizeof(Info.m_aPath), &Info.m_Source, pManualPath);
	Info.m_ManualPathRejected = pManualPath != nullptr && pManualPath[0] != '\0' && Info.m_Source != ESteamClientSource::MANUAL;
#if defined(CONF_FAMILY_WINDOWS)
	char aRunningPath[1024];
	Info.m_Running = SteamProbePathFromRunningProcess(aRunningPath, sizeof(aRunningPath));
	Info.m_RunningKnown = true;
#endif
	dbg_msg("steam", "detection: source=%s, path='%s', manual_rejected=%d", SteamSourceName(Info.m_Source), Info.m_aPath, Info.m_ManualPathRejected);
	return Info;
}

bool SteamOpenClient()
{
#if defined(CONF_PLATFORM_ANDROID)
	return false;
#else
	// 智能识别：先定位 Steam 客户端再启动；未安装时直接放弃，
	// 绝不把找不到的名字交给 shell，避免触发系统「找不到文件」弹窗。
	ESteamClientSource Source;
	std::string LaunchArguments;
	return steam_startup::Open([&Source, &LaunchArguments](char *pPath, int Size) {
		const bool Found = SteamFindClient(pPath, Size, &Source, g_Config.m_QmSteamClientPath, &LaunchArguments);
		if(!Found)
			dbg_msg("steam", "steam client not found, skip launch");
		return Found; }, [&Source, &LaunchArguments](const char *pPath) {
		if(g_Config.m_Debug)
			dbg_msg("steam", "found steam client: '%s', source=%s", pPath, SteamSourceName(Source));
#if defined(CONF_PLATFORM_MACOS)
		// macOS 只能按路径打开 .app，启动参数没有透传入口，手动填写的参数在此忽略。
		return os_open_link(pPath) != 0;
#elif defined(CONF_FAMILY_WINDOWS)
		return LaunchSteamWindows(pPath, LaunchArguments.c_str());
#elif defined(CONF_FAMILY_UNIX) && !defined(CONF_PLATFORM_EMSCRIPTEN)
		return LaunchSteamUnix(pPath, LaunchArguments.c_str());
#else
		std::vector<std::string> vArguments = SplitSteamLaunchArguments(LaunchArguments.c_str());
		vArguments.emplace_back("-silent");
		std::vector<const char *> apArguments;
		for(const std::string &Argument : vArguments)
			apArguments.push_back(Argument.c_str());
		return shell_execute(pPath, EShellExecuteWindowState::BACKGROUND, apArguments.data(), (int)apArguments.size()) != INVALID_PROCESS;
#endif
	});
#endif
}

ISteam *CreateSteam()
{
	// 在SDK初始化前准备禁用实现，失败回退不再依赖另一次对象分配。
	std::unique_ptr<ISteam> pFallback = std::make_unique<CSteamStub>();
	auto pSteam = steam_startup::Create(pFallback, [] { return SteamAPI_Init(); }, [] { return std::make_unique<CSteam>(); }, []() noexcept { SteamAPI_Shutdown(); });
	if(!pFallback)
	{
		// 初始化失败时降级为 stub：Steam 侧不会显示运行状态、不计时长，
		// Rich Presence 与 connect 参数全部不可用。此处打日志避免静默降级难以定位，
		// 常见原因：CWD 缺 steam_appid.txt（Steam 只在当前工作目录查找）、
		// Steam 未运行/未登录、进程与 Steam 客户端权限上下文不一致、账号无该 AppID license。
		try
		{
			dbg_msg("steam", "Steam initialization failed, steam integration disabled (no presence, no playtime)");
		}
		catch(...)
		{
		}
	}
	return pSteam.release();
}
