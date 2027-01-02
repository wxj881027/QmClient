/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "client.h"

#include "demoedit.h"
#include "frame_pacer.h"
#include "friends.h"
#include "input_packet.h"
#include "ios_socket_recovery.h"
#include "map_download_request.h"
#include "map_download_resolver.h"
#include "map_download_writer.h"
#include "message_repack.h"
#include "perf_file_logger.h"
#include "qm_crash_monitor.h"
#include "qm_crash_report_file.h"
#include "qm_crash_report_marker.h"
#include "qm_demo_snapshot.h"
#include "qm_festive_message_box.h"
#include "qm_forced_exit_watchdog.h"
#include "qm_graphics_diagnostics.h"
#include "qm_snapshot_lookup.h"
#include "qm_storage_mode.h"
#include "qm_tracy.h"
#include "replay_save.h"
#include "server_info_client.h"
#include "server_info_update.h"
#include "serverbrowser.h"
#include "snapshot_ticks.h"
#include "video_export.h"

#include <base/bytes.h>
#include <base/crashdump.h>
#include <base/dbg.h>
#include <base/fs.h>
#include <base/hash.h>
#include <base/hash_ctxt.h>
#include <base/lock.h>
#include <base/log.h>
#include <base/logger.h>
#include <base/math.h>
#include <base/mem.h>
#include <base/os.h>
#include <base/perf_timer.h>
#include <base/str.h>
#include <base/system.h>
#include <base/thread.h>
#include <base/windows.h>

#include <engine/client/backend/graphics_backend_contract.h>
#include <engine/config.h>
#include <engine/console.h>
#include <engine/discord.h>
#include <engine/editor.h>
#include <engine/engine.h>
#include <engine/external/json-parser/json.h>
#include <engine/favorites.h>
#include <engine/graphics.h>
#include <engine/http.h>
#include <engine/input.h>
#include <engine/keys.h>
#include <engine/map.h>
#include <engine/notifications.h>
#include <engine/serverbrowser.h>
#include <engine/shared/assertion_logger.h>
#include <engine/shared/client_brand.h>
#include <engine/shared/config.h>
#include <engine/shared/demo.h>
#include <engine/shared/demo_output.h>
#include <engine/shared/fifo.h>
#include <engine/shared/filecollection.h>
#include <engine/shared/jobs.h>
#include <engine/shared/localization.h>
#include <engine/shared/map.h>
#include <engine/shared/masterserver.h>
#include <engine/shared/network.h>
#include <engine/shared/packer.h>
#include <engine/shared/protocol.h>
#include <engine/shared/protocol7.h>
#include <engine/shared/protocol_ex.h>
#include <engine/shared/protocolglue.h>
#include <engine/shared/qm_background_refresh.h>
#include <engine/shared/qm_crash_context.h>
#include <engine/shared/qm_default_profile.h>
#include <engine/shared/qm_removed_config.h>
#include <engine/shared/qm_storage_layout.h>
#include <engine/shared/rust_version.h>
#include <engine/shared/snapshot.h>
#include <engine/shared/uuid_manager.h>
#include <engine/sound.h>
#include <engine/steam.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <generated/protocol.h>
#include <generated/protocol7.h>
#include <generated/protocolglue.h>

#include <game/client/QmUi/UiTextRenderState.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/qmclient/demo_display.h>
#include <game/client/components/qmclient/media_paths.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/components/qmclient/perf_mouse.h>
#include <game/client/components/qmclient/pose_capture.h>
#include <game/client/components/qmclient/pose_file.h>
#include <game/client/components/qmclient/pose_scene.h>
#include <game/client/components/qmclient/screenshot_clipboard.h>
#include <game/client/components/qmclient/screenshot_viewer.h>
#include <game/client/components/qmclient/smoothness_probe.h>
#include <game/client/components/qmclient/smtc_process.h>
#include <game/client/frame_scheduler.h>
#include <game/localization.h>
#include <game/map/map_render_items.h>
#include <game/map/prepared_map.h>
#include <game/mapitems.h>
#include <game/version.h>

#if defined(CONF_VIDEORECORDER)
#include "video.h"
#endif

#if defined(CONF_PLATFORM_ANDROID)
#include <android/android_main.h>
#elif defined(CONF_PLATFORM_IOS)
#include <ios/ios_main.h>
#endif

#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

namespace
{
}
#ifdef main
#undef main
#endif

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <iterator>
#include <limits>
#include <new>
#include <stack>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <utility>

#if defined(CONF_FAMILY_WINDOWS)
#include <windows.h>
#ifdef ERROR
#undef ERROR
#endif
#endif

using namespace std::chrono_literals;

class CMapLoadJob final : public IJob
{
	IStorage *m_pStorage;
	std::vector<std::string> m_vPaths;
	std::string m_SearchMap;
	std::string m_DownloadTemp;
	std::optional<SHA256_DIGEST> m_WantedSha256;
	unsigned m_WantedCrc;
	bool m_PrefetchSoundSources;
	std::unique_ptr<CMap> m_pLoadedMap;
	std::unique_ptr<CPreparedMapPhysics> m_pPhysics;
	std::string m_LoadedPath;
	std::string m_Error;
	double m_ElapsedMs = 0.0;
	bool m_Success = false;
	bool m_DownloadPublishFailed = false;

protected:
	void Run() override
	{
		const auto Start = std::chrono::steady_clock::now();
		try
		{
			if(!m_DownloadTemp.empty() && State() != STATE_ABORTED &&
				!map_download::Publish(*m_pStorage, m_DownloadTemp.c_str(), m_vPaths.front().c_str()))
			{
				m_DownloadPublishFailed = true;
				return;
			}
			CMap::SLoadOptions Options;
			Options.m_Cancelled = [this] { return State() == STATE_ABORTED; };
			if(m_WantedSha256 || m_WantedCrc != 0)
			{
				Options.m_AcceptIdentity = [this](const SHA256_DIGEST &Sha256, unsigned Crc) {
					if(m_WantedSha256 ? Sha256 == *m_WantedSha256 : Crc == m_WantedCrc)
						return true;
					m_Error = m_WantedSha256 ? "map differs from the server (SHA-256 mismatch)" : "map differs from the server (CRC mismatch)";
					return false;
				};
			}
			const auto LoadCandidate = [&](const std::string &Path) {
				if(Options.m_Cancelled())
					return false;
				auto pCandidate = std::make_unique<CMap>(m_pStorage);
				if(!pCandidate->Load(Path.c_str(), IStorage::TYPE_ALL, Options))
					return false;

				auto pPhysics = std::make_unique<CPreparedMapPhysics>();
				if(!pPhysics->Prepare(*pCandidate, Options.m_Cancelled))
					return false;
				MapRenderItems::PrefetchDesignResources(*pCandidate, Options.m_Cancelled, m_PrefetchSoundSources);
				if(Options.m_Cancelled())
					return false;
				m_LoadedPath = Path;
				m_pLoadedMap = std::move(pCandidate);
				m_pPhysics = std::move(pPhysics);
				m_Success = true;
				return true;
			};
			for(const std::string &Path : m_vPaths)
				if(LoadCandidate(Path) || State() == STATE_ABORTED)
					break;
			if(!m_Success && State() != STATE_ABORTED && !m_SearchMap.empty())
			{
				char aPath[IO_MAX_PATH_LENGTH];
				char aFilename[IO_MAX_PATH_LENGTH];
				str_format(aFilename, sizeof(aFilename), "%s.map", m_SearchMap.c_str());
				if(m_pStorage->FindFile(aFilename, "maps", IStorage::TYPE_ALL, aPath, sizeof(aPath), Options.m_Cancelled))
					LoadCandidate(aPath);
			}
		}
		catch(const std::exception &Error)
		{
			m_Error = Error.what();
		}
		catch(...)
		{
			m_Error = "unknown map loading error";
		}
		m_ElapsedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Start).count();
	}

public:
	CMapLoadJob(IStorage *pStorage, std::vector<std::string> vPaths, const std::optional<SHA256_DIGEST> &WantedSha256, unsigned WantedCrc,
		const char *pSearchMap, const char *pDownloadTemp, bool PrefetchSoundSources) :
		IJob(EPriority::INTERACTIVE),
		m_pStorage(pStorage),
		m_vPaths(std::move(vPaths)),
		m_SearchMap(pSearchMap ? pSearchMap : ""),
		m_DownloadTemp(pDownloadTemp ? pDownloadTemp : ""),
		m_WantedSha256(WantedSha256),
		m_WantedCrc(WantedCrc),
		m_PrefetchSoundSources(PrefetchSoundSources)
	{
		Abortable(true);
	}

	bool Success() const { return m_Success; }
	bool DownloadPublishFailed() const { return m_DownloadPublishFailed; }
	const std::string &LoadedPath() const { return m_LoadedPath; }
	const std::string &Error() const { return m_Error; }
	double ElapsedMs() const { return m_ElapsedMs; }
	std::unique_ptr<CPreparedMapPhysics> AdoptInto(CMap &Map)
	{
		dbg_assert(m_Success && m_pLoadedMap && m_pPhysics, "Missing prepared map");
		Map.Adopt(std::move(*m_pLoadedMap), m_pPhysics->Layers());
		return std::move(m_pPhysics);
	}
};

class CConnectionLookupJob final : public IJob
{
	std::string m_Address;
	int m_NetType;

protected:
	void Run() override
	{
		const char *pNextAddr = m_Address.c_str();
		char aBuffer[128];
		while(State() != STATE_ABORTED && (pNextAddr = str_next_token(pNextAddr, ",", aBuffer, sizeof(aBuffer))))
		{
			NETADDR NextAddr;
			char aHost[128];
			const int UrlParseResult = net_addr_from_url(&NextAddr, aBuffer, aHost, sizeof(aHost));
			bool Sixup = NextAddr.type & NETTYPE_TW7;
			if(UrlParseResult > 0)
				str_copy(aHost, aBuffer);

			if(net_host_lookup(aHost, &NextAddr, m_NetType) != 0)
			{
				log_error("client", "could not find address of %s", aHost);
				continue;
			}
			if(m_NumConnectAddrs == (int)std::size(m_aConnectAddrs))
			{
				log_warn("client", "too many connect addresses, ignoring %s", aHost);
				continue;
			}
			if(NextAddr.port == 0)
			{
				NextAddr.port = 8303;
			}
			if(Sixup)
				NextAddr.type |= NETTYPE_TW7;
			else
				m_OnlySixup = false;

			char aNextAddr[NETADDR_MAXSTRSIZE];
			net_addr_str(&NextAddr, aNextAddr, sizeof(aNextAddr), true);
			log_debug("client", "resolved connect address '%s' to %s", aBuffer, aNextAddr);

			m_aConnectAddrs[m_NumConnectAddrs++] = NextAddr;
		}
	}

public:
	const uint64_t m_Generation;
	const NETADDR m_LastAddr;
	const std::optional<std::string> m_Password;
	const bool m_PreservePassword;
	NETADDR m_aConnectAddrs[MAX_SERVER_ADDRESSES]{};
	int m_NumConnectAddrs = 0;
	bool m_OnlySixup = true;

	CConnectionLookupJob(const char *pAddress, int NetType, uint64_t Generation, NETADDR LastAddr, const char *pPassword, bool PreservePassword) :
		IJob(EPriority::INTERACTIVE),
		m_Address(pAddress),
		m_NetType(NetType),
		m_Generation(Generation),
		m_LastAddr(LastAddr),
		m_Password(pPassword ? std::make_optional<std::string>(pPassword) : std::nullopt),
		m_PreservePassword(PreservePassword)
	{
		Abortable(true);
	}
};

static constexpr ColorRGBA gs_ClientNetworkPrintColor{0.7f, 1, 0.7f, 1.0f};

#if defined(CONF_FAMILY_WINDOWS)
static const char *QmIntegrityLevelName(DWORD Rid)
{
	switch(Rid)
	{
	case SECURITY_MANDATORY_UNTRUSTED_RID: return "untrusted";
	case SECURITY_MANDATORY_LOW_RID: return "low";
	case SECURITY_MANDATORY_MEDIUM_RID: return "medium";
	case SECURITY_MANDATORY_MEDIUM_PLUS_RID: return "medium-plus";
	case SECURITY_MANDATORY_HIGH_RID: return "high";
	case SECURITY_MANDATORY_SYSTEM_RID: return "system";
	case SECURITY_MANDATORY_PROTECTED_PROCESS_RID: return "protected";
	default: return "unknown";
	}
}
#endif

// 进程令牌的完整性级别与受限令牌标记：Windows 低完整性/受限令牌对用户目录只读，
// 保存失败时这条信息能直接说明是环境限制而不是配置内容损坏。
static void QmProcessTokenDescription(char *pBuffer, int BufferSize)
{
#if defined(CONF_FAMILY_WINDOWS)
	HANDLE Token = INVALID_HANDLE_VALUE;
	if(!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
	{
		str_copy(pBuffer, "integrity=unknown restricted=unknown", BufferSize);
		return;
	}
	DWORD Needed = 0;
	GetTokenInformation(Token, TokenIntegrityLevel, nullptr, 0, &Needed);
	const char *pIntegrity = "unknown";
	if(Needed > 0)
	{
		std::vector<unsigned char> Buffer(Needed);
		if(GetTokenInformation(Token, TokenIntegrityLevel, Buffer.data(), Needed, &Needed))
		{
			const auto *pLabel = reinterpret_cast<const TOKEN_MANDATORY_LABEL *>(Buffer.data());
			const DWORD Count = *GetSidSubAuthorityCount(pLabel->Label.Sid);
			if(Count > 0)
				pIntegrity = QmIntegrityLevelName(*GetSidSubAuthority(pLabel->Label.Sid, Count - 1));
		}
	}
	const bool Restricted = IsTokenRestricted(Token) != 0;
	str_format(pBuffer, BufferSize, "integrity=%s restricted=%s", pIntegrity, Restricted ? "yes" : "no");
	CloseHandle(Token);
#else
	str_copy(pBuffer, "integrity=n/a restricted=n/a", BufferSize);
#endif
}
static constexpr ColorRGBA gs_ClientNetworkErrPrintColor{1.0f, 0.25f, 0.25f, 1.0f};
static constexpr char gs_aMapResourcePreparationError[] = "Could not prepare map resources.";
// 网络积压分帧处理，避免异常 burst 把整个渲染帧占满。
static constexpr int gs_NetworkPumpMaxChunksPerFrame = 256;
static constexpr std::chrono::nanoseconds gs_NetworkPumpOnlineBudget = 2ms;
// QmClient: 退出兜底超时（秒）。正常退出通常 1-2 秒，超过该时间视为退出清理挂起。
static constexpr int64_t gs_ForcedExitTimeoutSeconds = 10;
static QmForcedExit::CWatchdog gs_ForcedExitWatchdog;
// QmClient: 测试专用注入开关（--qm-test-main-thread-assert），供进程级回归测试
// 在真实客户端里触发一次主线程断言，验证弹窗期间看门狗的行为。
static bool gs_QmTestMainThreadAssert = false;
// QmClient: 测试专用注入开关（--qm-test-main-thread-stall），供进程级回归测试在
// 主循环内模拟一次长时间阻塞，验证看门狗使用单调时钟后能真实报告卡死。
static bool gs_QmTestMainThreadStall = false;
#if defined(CONF_FAMILY_WINDOWS)
// 进程回归注入真实结构化异常，验证本地报告完成后不会阻塞在旧处理器中。
static bool gs_QmTestMainThreadException = false;
#endif
// 进程回归注入最终清理卡死，验证隐藏窗口后的强制退出。
static bool gs_QmTestShutdownCleanupStall = false;
static constexpr const char *gs_pQmCrashDumpDir = "dumps/QmClient_Crash";
#if defined(CONF_FAMILY_WINDOWS)
static constexpr const char *gs_pQmCrashReporterBaselineFile = qm_storage::CRASH_REPORTER_MARKER_FILE;
#if defined(CONF_CRASHDUMP)
static QmCrashMonitor::CMonitor gs_CrashMonitor;
#endif
#endif
static bool gs_aLoadedPreviousConfigPath[ConfigDomain::NUM] = {};

// QmClient: 退出流程兜底。个别图形驱动会让进程停留在退出清理阶段不再响应，
// 用户只能手动结束进程（证据见 dumps/QmClient_Crash 下的 hang report）。
// 配置保存完成后启动本看门狗线程：清理若未在超时前解除看门狗，直接强制退出。
static void StartForcedExitWatchdog()
{
#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_CRASHDUMP)
	const auto pTimeout = gs_CrashMonitor.WatchdogTimeout();
#endif
	const bool Started = gs_ForcedExitWatchdog.Start(std::chrono::seconds(gs_ForcedExitTimeoutSeconds), [=]() {
#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_CRASHDUMP)
		if(pTimeout)
			pTimeout->store(gs_ForcedExitTimeoutSeconds, std::memory_order_relaxed);
#endif
		std::_Exit(0);
	});
	if(Started)
		log_info("client", "shutdown watchdog armed: forcing exit if shutdown does not finish within %lld seconds", (long long)gs_ForcedExitTimeoutSeconds);
	else
		log_warn("client", "failed to start a new shutdown watchdog; normal cleanup will continue");
}

static void StopForcedExitWatchdog()
{
	// 弹窗路径也会调用本函数（此时看门狗可能并未武装），因此只在真正解除时记录日志。
	const bool WasArmed = gs_ForcedExitWatchdog.Stop();
	if(WasArmed)
		log_info("client", "shutdown watchdog disarmed after cleanup completed");
}

#if defined(CONF_FAMILY_WINDOWS)
static bool IsQmCrashReporterFilename(const char *pName)
{
	return pName != nullptr &&
	       (str_endswith_nocase(pName, "_fatal_report.txt") != nullptr ||
		       (str_find_nocase(pName, "_hang_report_") != nullptr && str_endswith_nocase(pName, ".txt") != nullptr));
}

static bool IsQmCrashReporterPath(const char *pPath)
{
	if(pPath == nullptr || pPath[0] == '\0')
		return false;

	char aNormalizedPath[IO_MAX_PATH_LENGTH];
	str_copy(aNormalizedPath, pPath);
	fs_normalize_path(aNormalizedPath);
	return !fs_is_relative_path(aNormalizedPath) &&
	       str_find_nocase(aNormalizedPath, "/dumps/QmClient_Crash/") != nullptr &&
	       IsQmCrashReporterFilename(fs_filename(aNormalizedPath));
}

static bool MarkQmCrashReportShown(const char *pReportPath)
{
	char aMarkerPath[IO_MAX_PATH_LENGTH + 16];
	return crash_output::AppendPathSuffix(pReportPath, ".shown", aMarkerPath, sizeof(aMarkerPath)) &&
	       QmCrashReportMarker::Save(aMarkerPath, time_timestamp());
}

static bool ShowQmCrashReporterDialog(const char *pReportPath)
{
	try
	{
		if(!IsQmCrashReporterPath(pReportPath))
			return false;

		auto Report = QmCrashReportFile::ReadFile(pReportPath);
		if(!Report)
			return false;

		// 采集进程启动到窗口创建之间主线程仍可能恢复。
		const auto Prompt = QmHangDiagnostics::ReportPrompt(pReportPath, {Report->data(), Report->size()});
		if(Prompt == QmHangDiagnostics::EReportPrompt::SKIP)
			return true;
		const bool WatchRecovery = Prompt == QmHangDiagnostics::EReportPrompt::WATCH_FOR_RECOVERY;
		const std::vector<IGraphics::CMessageBoxButton> vButtons = {
			{.m_pLabel = WatchRecovery ? "Show hang reports" : "Show crash reports"},
			{.m_pLabel = "Close report", .m_Confirm = true, .m_Cancel = true},
		};
		const IGraphics::CMessageBox Dialog{
			.m_pTitle = WatchRecovery ? "QmClient Hang Report" : "QmClient Crash Report",
			.m_pMessage = Report->c_str(),
			.m_Style = IGraphics::EMessageBoxStyle::QM_FESTIVE,
			.m_vButtons = vButtons,
		};
		// 只有新格式的运行期卡顿需要可撤销的窗口。崩溃和旧报告沿用原回退路径。
		const auto ShouldClose = [pReportPath] { return QmHangDiagnostics::ReportPrompt(pReportPath) == QmHangDiagnostics::EReportPrompt::SKIP; };
		std::optional<int> Result;
		if(WatchRecovery)
			Result = ShowQmFestiveMessageBox(Dialog, ShouldClose);
		else
			Result = ShowMessageBoxWithoutGraphics(Dialog);
		if(!Result.has_value())
			return WatchRecovery && ShouldClose();

		if(!MarkQmCrashReportShown(pReportPath))
			log_warn("crash_reporter", "failed to mark report as shown: %s", pReportPath);
		if(*Result == 0)
		{
			char aReportDirectory[IO_MAX_PATH_LENGTH];
			str_copy(aReportDirectory, pReportPath);
			if(fs_parent_dir(aReportDirectory) == 0)
				os_open_file(aReportDirectory);
		}
		return true;
	}
	catch(...)
	{
		// 报告准备的C++异常按失败返回，原报告仍保留在磁盘。
		return false;
	}
}

struct SQmPendingCrashReportSearch
{
	IStorage *m_pStorage = nullptr;
	int64_t m_StartedAt = 0;
	char m_aPath[IO_MAX_PATH_LENGTH] = "";
	time_t m_TimeModified = 0;
};

static int FindPendingQmCrashReportCallback(const CFsFileInfo *pInfo, int IsDir, int Type, void *pUser)
{
	(void)Type;
	if(IsDir || pInfo == nullptr || !IsQmCrashReporterFilename(pInfo->m_pName))
		return 0;

	SQmPendingCrashReportSearch *pSearch = static_cast<SQmPendingCrashReportSearch *>(pUser);
	if((int64_t)pInfo->m_TimeModified < pSearch->m_StartedAt || pInfo->m_TimeModified < pSearch->m_TimeModified)
		return 0;

	char aRelativePath[IO_MAX_PATH_LENGTH];
	str_format(aRelativePath, sizeof(aRelativePath), "%s/%s", gs_pQmCrashDumpDir, pInfo->m_pName);
	// fatal signal 路径不能在信号处理器中创建子进程，因此这类报告没有
	// .confirmed 标记；报告写入已完成，启动时统一按时间基线展示。
	char aAbsolutePath[IO_MAX_PATH_LENGTH];
	pSearch->m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, aRelativePath, aAbsolutePath, sizeof(aAbsolutePath));
	if(QmHangDiagnostics::ReportPrompt(aAbsolutePath) == QmHangDiagnostics::EReportPrompt::SKIP)
		return 0;

	str_copy(pSearch->m_aPath, aRelativePath);
	pSearch->m_TimeModified = pInfo->m_TimeModified;
	return 0;
}

static bool ReadQmCrashReporterStartedAt(IStorage *pStorage, int64_t &StartedAt) noexcept
{
	StartedAt = 0;
	try
	{
		char aPath[IO_MAX_PATH_LENGTH + 64];
		pStorage->GetCompletePath(IStorage::TYPE_SAVE, gs_pQmCrashReporterBaselineFile, aPath, sizeof(aPath));
		const auto Timestamp = QmCrashReportMarker::ReadStartedAt(aPath);
		StartedAt = Timestamp.value_or(0);
		return Timestamp.has_value();
	}
	catch(...)
	{
		return false;
	}
}

static bool WriteQmCrashReporterStartedAt(IStorage *pStorage, int64_t StartedAt)
{
	try
	{
		pStorage->CreateFolder("qmclient", IStorage::TYPE_SAVE);
		char aPath[IO_MAX_PATH_LENGTH + 64];
		pStorage->GetCompletePath(IStorage::TYPE_SAVE, gs_pQmCrashReporterBaselineFile, aPath, sizeof(aPath));
		return QmCrashReportMarker::Save(aPath, StartedAt);
	}
	catch(...)
	{
		return false;
	}
}

static void ShowPendingQmCrashReport(IStorage *pStorage)
{
	int64_t StartedAt = 0;
	if(!ReadQmCrashReporterStartedAt(pStorage, StartedAt))
	{
		// 首次启用时只建立基线，不对更新前的历史报告重复弹窗。
		WriteQmCrashReporterStartedAt(pStorage, time_timestamp());
		return;
	}

	SQmPendingCrashReportSearch Search;
	Search.m_pStorage = pStorage;
	Search.m_StartedAt = StartedAt;
	pStorage->ListDirectoryInfo(IStorage::TYPE_SAVE, gs_pQmCrashDumpDir, FindPendingQmCrashReportCallback, &Search);
	if(Search.m_aPath[0] == '\0')
		return;

	// 默认不打扰：报告仍保留在 dumps/QmClient_Crash 供反馈问题时取用，打开开关才在启动时弹窗
	if(g_Config.m_QmCrashReportOnStartup == 0)
	{
		log_info("crash_reporter", "pending crash report kept on disk: %s (set qm_crash_report_on_startup 1 to show it at startup)", Search.m_aPath);
		return;
	}

	char aAbsolutePath[IO_MAX_PATH_LENGTH];
	pStorage->GetCompletePath(IStorage::TYPE_SAVE, Search.m_aPath, aAbsolutePath, sizeof(aAbsolutePath));
	// 启动阶段只负责拉起独立报告进程，不能在这里进入报告窗口的消息循环，
	// 否则用户必须先关闭报告窗口，客户端才会继续启动。
	if(!crashdump_launch_reporter_if_available(aAbsolutePath))
		log_warn("crash_reporter", "failed to launch pending report '%s'; client startup will continue", aAbsolutePath);
}
#endif

#if defined(CONF_PLATFORM_ANDROID)
// 应用沙盒（Android/data/<pkg>/files）在 Android 11+ 对文件管理器不可见，
// 因此把本次崩溃新产生的报告搬到公共「下载/QmClient」。
// 只处理带 .pending 标记的报告，打开开关后不会把历史报告成批倒出来。
struct SQmMobileCrashExportSearch
{
	char m_aaFound[3][IO_MAX_PATH_LENGTH] = {};
	int m_NumFound = 0;
};

static int FindPendingQmMobileCrashReportCallback(const CFsFileInfo *pInfo, int IsDir, int Type, void *pUser)
{
	(void)Type;
	if(IsDir || pInfo == nullptr || pUser == nullptr)
		return 0;
	if(str_endswith_nocase(pInfo->m_pName, ".pending") == nullptr)
		return 0;

	SQmMobileCrashExportSearch *pSearch = static_cast<SQmMobileCrashExportSearch *>(pUser);
	constexpr int NumSlots = (int)(sizeof(pSearch->m_aaFound) / sizeof(pSearch->m_aaFound[0]));
	if(pSearch->m_NumFound >= NumSlots)
		return 0;

	str_format(pSearch->m_aaFound[pSearch->m_NumFound], (int)sizeof(pSearch->m_aaFound[0]), "%s/%s", gs_pQmCrashDumpDir, pInfo->m_pName);
	pSearch->m_NumFound++;
	return 0;
}

static void ExportPendingQmMobileCrashReports(IStorage *pStorage)
{
	if(pStorage == nullptr || g_Config.m_QmMobileCrashReportExport == 0)
		return;

	SQmMobileCrashExportSearch Search;
	pStorage->ListDirectoryInfo(IStorage::TYPE_SAVE, gs_pQmCrashDumpDir, FindPendingQmMobileCrashReportCallback, &Search);
	if(Search.m_NumFound == 0)
		return;

	int Exported = 0;
	for(int i = 0; i < Search.m_NumFound; i++)
	{
		// 标记文件名为 "<report>.pending"，报告本体去掉该后缀。
		char aReportRelative[IO_MAX_PATH_LENGTH];
		str_copy(aReportRelative, Search.m_aaFound[i]);
		aReportRelative[str_length(aReportRelative) - str_length(".pending")] = '\0';

		char aReportAbsolute[IO_MAX_PATH_LENGTH];
		pStorage->GetCompletePath(IStorage::TYPE_SAVE, aReportRelative, aReportAbsolute, sizeof(aReportAbsolute));
		if(!fs_is_file(aReportAbsolute))
		{
			pStorage->RemoveFile(Search.m_aaFound[i], IStorage::TYPE_SAVE);
			continue;
		}
		if(!ExportAndroidCrashReport(aReportAbsolute))
			continue;

		char aExportedMarker[IO_MAX_PATH_LENGTH + 16];
		str_format(aExportedMarker, sizeof(aExportedMarker), "%s.exported", aReportRelative);
		IOHANDLE Marker = pStorage->OpenFile(aExportedMarker, IOFLAG_WRITE, IStorage::TYPE_SAVE);
		if(Marker != nullptr)
			io_close(Marker);

		pStorage->RemoveFile(Search.m_aaFound[i], IStorage::TYPE_SAVE);
		Exported++;
	}

	if(Exported > 0)
		log_info("crash_reporter", "exported %d mobile crash report(s) to Downloads/QmClient", Exported);
}

// 崩溃循环会不断产生新报告，沙盒目录需要自我约束；公共目录由用户自行管理。
static constexpr int QM_MOBILE_CRASH_REPORT_MAX_KEEP = 10;

struct SQmMobileCrashPruneSearch
{
	struct SEntry
	{
		char m_aPath[IO_MAX_PATH_LENGTH] = "";
		time_t m_TimeModified = 0;
	};

	SEntry m_aEntries[32];
	int m_NumEntries = 0;
};

// 崩溃与卡死报告都落在这个目录；长期使用（尤其崩溃循环）会持续累积，
// 因此按同一份上限统一清理。
static bool IsQmMobileCrashReportName(const char *pName)
{
	if(pName == nullptr)
		return false;
	if(str_endswith_nocase(pName, "_fatal_report.txt") != nullptr || str_endswith_nocase(pName, "_exit_report.txt") != nullptr)
		return true;
	return str_find_nocase(pName, "_hang_report_") != nullptr && str_endswith_nocase(pName, ".txt") != nullptr;
}

static int FindQmMobileCrashReportCallback(const CFsFileInfo *pInfo, int IsDir, int Type, void *pUser)
{
	(void)Type;
	if(IsDir || pInfo == nullptr || pUser == nullptr)
		return 0;
	if(!IsQmMobileCrashReportName(pInfo->m_pName))
		return 0;

	SQmMobileCrashPruneSearch *pSearch = static_cast<SQmMobileCrashPruneSearch *>(pUser);
	constexpr int NumSlots = (int)(sizeof(pSearch->m_aEntries) / sizeof(pSearch->m_aEntries[0]));
	if(pSearch->m_NumEntries >= NumSlots)
		return 0;

	SQmMobileCrashPruneSearch::SEntry &Entry = pSearch->m_aEntries[pSearch->m_NumEntries];
	str_format(Entry.m_aPath, (int)sizeof(Entry.m_aPath), "%s/%s", gs_pQmCrashDumpDir, pInfo->m_pName);
	Entry.m_TimeModified = pInfo->m_TimeModified;
	pSearch->m_NumEntries++;
	return 0;
}

static void PruneQmMobileCrashReports(IStorage *pStorage)
{
	if(pStorage == nullptr)
		return;

	SQmMobileCrashPruneSearch Search;
	pStorage->ListDirectoryInfo(IStorage::TYPE_SAVE, gs_pQmCrashDumpDir, FindQmMobileCrashReportCallback, &Search);
	if(Search.m_NumEntries <= QM_MOBILE_CRASH_REPORT_MAX_KEEP)
		return;

	time_t aTimes[32];
	for(int i = 0; i < Search.m_NumEntries; i++)
		aTimes[i] = Search.m_aEntries[i].m_TimeModified;

	size_t aIndices[32];
	const size_t StaleCount = crashdump_select_stale_reports(aTimes, (size_t)Search.m_NumEntries, QM_MOBILE_CRASH_REPORT_MAX_KEEP, aIndices, sizeof(aIndices) / sizeof(aIndices[0]));
	int Removed = 0;
	for(size_t i = 0; i < StaleCount; i++)
	{
		const char *pPath = Search.m_aEntries[aIndices[i]].m_aPath;
		// 标记一并删除，避免留下指向已删报告的 .pending。
		char aMarker[IO_MAX_PATH_LENGTH + 16];
		str_format(aMarker, sizeof(aMarker), "%s.pending", pPath);
		pStorage->RemoveFile(aMarker, IStorage::TYPE_SAVE);
		str_format(aMarker, sizeof(aMarker), "%s.exported", pPath);
		pStorage->RemoveFile(aMarker, IStorage::TYPE_SAVE);
		if(pStorage->RemoveFile(pPath, IStorage::TYPE_SAVE))
			Removed++;
	}

	if(Removed > 0)
		log_info("crash_reporter", "pruned %d old mobile crash report(s), keeping the newest %d", Removed, QM_MOBILE_CRASH_REPORT_MAX_KEEP);
}
#endif

static const char *ClientStateToString(int State)
{
	switch(State)
	{
	case IClient::STATE_OFFLINE:
		return "offline";
	case IClient::STATE_CONNECTING:
		return "connecting";
	case IClient::STATE_LOADING:
		return "loading";
	case IClient::STATE_ONLINE:
		return "online";
	case IClient::STATE_DEMOPLAYBACK:
		return "demoplayback";
	case IClient::STATE_QUITTING:
		return "quitting";
	case IClient::STATE_RESTARTING:
		return "restarting";
	default:
		return "unknown";
	}
}

#if defined(CONF_FAMILY_WINDOWS)
// QmClient 测试专用：阻塞主线程指定时长，同时泵窗口消息使窗口保持"响应"状态，
// 避免 Windows 幽灵窗口机制打扰桌面。看门狗心跳在此期间照旧停滞，不影响被测
// 行为（已实测： pump 不能消除退出清理阶段 NVIDIA ICD 的访问违例，那是驱动
// 内部问题，由 crashdump 的退出期驱动故障忽略策略兜底）。
static void QmTestStallPumpWindowMessages(std::chrono::nanoseconds Duration)
{
	const auto Deadline = std::chrono::steady_clock::now() + Duration;
	MSG Message;
	while(std::chrono::steady_clock::now() < Deadline)
	{
		while(PeekMessageW(&Message, nullptr, 0, 0, PM_REMOVE))
		{
			TranslateMessage(&Message);
			DispatchMessageW(&Message);
		}
		std::this_thread::sleep_for(10ms);
	}
}
#endif

CSnapshotDelta *CClient::SnapshotDelta()
{
	if(IsSixup())
	{
		return &m_SnapshotDeltaSixup;
	}
	return &m_SnapshotDelta;
}

CClient::CClient() :
	m_DemoPlayer(&m_SnapshotDelta, &m_SnapshotDeltaSixup, true, [&]() { UpdateDemoIntraTimers(); }),
	m_Timeline(time_get()),
	m_aInputtimeMarginGraphs{{128, 2, true}, {128, 2, true}},
	m_aGametimeMarginGraphs{{128, 2, true}, {128, 2, true}}
{
	m_StateStartTime = time_get();
	for(auto &DemoRecorder : m_aDemoRecorders)
		DemoRecorder.Reset(&m_SnapshotDelta);
	for(auto &DemoRecorder : m_aDemoRecordersSixup)
		DemoRecorder.Reset(&m_SnapshotDeltaSixup);
	m_LastRenderTime = time_get();
	mem_zero(m_aDemorecSnapshotHolders, sizeof(m_aDemorecSnapshotHolders));
	m_CurrentServerInfo = {};
	m_Checksum = CChecksum();

	m_Sixup = false;
}

CClient::~CClient()
{
	m_LastSilentDisconnectHadDummy = false;
	mem_zero(m_aLastSilentDisconnectPassword, sizeof(m_aLastSilentDisconnectPassword));
	m_DetachedTimeoutStore.Clear();
	// Run 初始化中途返回时也要关闭已经打开的 socket。
	for(CNetClient &NetClient : m_aNetClient)
		NetClient.Close();

#if defined(CONF_VIDEORECORDER)
	// 等待拼接线程写完文件尾部，再销毁客户端成员。
	m_SegmentConcat.Join();
#endif
	if(m_OwnExecutable != nullptr)
		io_close(m_OwnExecutable);
}

// ----- send functions -----
int CClient::SendMsg(int Conn, CMsgPacker *pMsg, int Flags)
{
	return SendMsgImpl(Conn, pMsg, Flags, nullptr);
}

int CClient::SendMsgImpl(int Conn, CMsgPacker *pMsg, int Flags, int64_t *pSentAt)
{
	if(pSentAt)
		*pSentAt = -1;
	if(State() == IClient::STATE_OFFLINE)
		return -1;

	CPacker Pack;
	if(!client_message::Repack(*pMsg, Pack, IsSixup(), g_UuidManager, Flags))
		return -1;
	const bool Input = pMsg->m_System && pMsg->m_MsgId == NETMSG_INPUT && (Flags & MSGFLAG_FLUSH);
	return SendPacked(Conn, Pack, Flags, pSentAt, Input ? ENetSubmission::PLAYER_INPUT : ENetSubmission::STANDARD);
}

int CClient::SendPacked(int Conn, const CPacker &Pack, int Flags, int64_t *pSentAt, ENetSubmission Submission)
{
	CNetChunk Packet{};
	Packet.m_ClientId = 0;
	Packet.m_pData = Pack.Data();
	Packet.m_DataSize = Pack.Size();

	if(Flags & MSGFLAG_VITAL)
		Packet.m_Flags |= NETSENDFLAG_VITAL;
	if(Flags & MSGFLAG_FLUSH)
		Packet.m_Flags |= NETSENDFLAG_FLUSH;

	if((Flags & MSGFLAG_RECORD) && Conn == g_Config.m_ClDummy)
	{
		for(auto &DemoRecorder : DemoRecorders())
		{
			if(DemoRecorder.IsRecording())
			{
				DemoRecorder.RecordMessage(Packet.m_pData, Packet.m_DataSize);
			}
		}
	}

	if(!(Flags & MSGFLAG_NOSEND))
		return m_aNetClient[Conn].Send(&Packet, pSentAt, Submission);

	return 0;
}

int CClient::SendMsgActive(CMsgPacker *pMsg, int Flags)
{
	return SendMsg(g_Config.m_ClDummy, pMsg, Flags);
}

void CClient::SendTClientInfo(int Conn)
{
	CMsgPacker Msg(NETMSG_IAMTATER, true);
	Msg.AddString(QMCLIENT_VERSION " built on " __DATE__ ", " __TIME__);
	SendMsg(Conn, &Msg, MSGFLAG_VITAL);
}

void CClient::SendInfo(int Conn)
{
	// 静默断开后的同端口重连会保留服务器游戏态，因此先用游戏层消息恢复 DDNet 版本。
	CMsgPacker MsgLegacyVersion(NETMSGTYPE_CL_ISDDNETLEGACY, false);
	MsgLegacyVersion.AddInt(GameClient()->DDNetVersion());
	SendMsg(Conn, &MsgLegacyVersion, MSGFLAG_VITAL);

	SendTClientInfo(Conn);

	CMsgPacker MsgVer(NETMSG_CLIENTVER, true);
	MsgVer.AddRaw(&m_ConnectionId, sizeof(m_ConnectionId));
	MsgVer.AddInt(GameClient()->DDNetVersion());
	MsgVer.AddString(GameClient()->DDNetVersionStr());
	SendMsg(Conn, &MsgVer, MSGFLAG_VITAL);

	if(IsSixup())
	{
		CMsgPacker Msg(NETMSG_INFO, true);
		Msg.AddString(GAME_NETVERSION7, 128);
		Msg.AddString(Config()->m_Password);
		Msg.AddInt(GameClient()->ClientVersion7());
		SendMsg(Conn, &Msg, MSGFLAG_VITAL | MSGFLAG_FLUSH);
		return;
	}

	CMsgPacker Msg(NETMSG_INFO, true);
	Msg.AddString(GameClient()->NetVersion());
	Msg.AddString(m_aPassword);
	SendMsg(Conn, &Msg, MSGFLAG_VITAL | MSGFLAG_FLUSH);
}

bool CClient::SendEnterGame(int Conn)
{
	CMsgPacker Msg(NETMSG_ENTERGAME, true);
	return SendMsg(Conn, &Msg, MSGFLAG_VITAL | MSGFLAG_FLUSH) == 0;
}

void CClient::SendReady(int Conn)
{
	CMsgPacker Msg(NETMSG_READY, true);
	SendMsg(Conn, &Msg, MSGFLAG_VITAL | MSGFLAG_FLUSH);
}

void CClient::SendMapRequest()
{
	dbg_assert(!m_pMapDownloadWriter, "Map download already in progress");
	try
	{
		m_pMapDownloadWriter = std::make_shared<CMapDownloadWriteJob>(Storage(), ++m_MapDownloadWriteSerial);
	}
	catch(const std::bad_alloc &)
	{
		ReportMapDownloadSaveFailure(map_download::ESaveError::JOB);
		return;
	}
	if(!Engine()->TryAddJob(m_pMapDownloadWriter))
	{
		m_pMapDownloadWriter.reset();
		ReportMapDownloadSaveFailure(map_download::ESaveError::JOB);
		return;
	}
	map_download::SendRequest(IsSixup(), m_MapdownloadChunk, [this](CMsgPacker &Msg) {
		SendMsg(CONN_MAIN, &Msg, MSGFLAG_VITAL | MSGFLAG_FLUSH);
	});
}

void CClient::RconAuth(const char *pName, const char *pPassword, bool Dummy)
{
	if(m_aRconAuthed[Dummy] != 0)
		return;

	if(pName != m_aRconUsername)
		str_copy(m_aRconUsername, pName);
	if(pPassword != m_aRconPassword)
		str_copy(m_aRconPassword, pPassword);

	if(IsSixup())
	{
		CMsgPacker Msg7(protocol7::NETMSG_RCON_AUTH, true, true);
		Msg7.AddString(pPassword);
		SendMsg(Dummy, &Msg7, MSGFLAG_VITAL);
		return;
	}

	CMsgPacker Msg(NETMSG_RCON_AUTH, true);
	Msg.AddString(pName);
	Msg.AddString(pPassword);
	Msg.AddInt(1);
	SendMsg(Dummy, &Msg, MSGFLAG_VITAL);
}

void CClient::Rcon(const char *pCmd)
{
	// TClient
	if(str_comp_nocase(pCmd, "clear") == 0)
	{
		m_pConsole->ExecuteLine("clear_remote_console", IConsole::CLIENT_ID_UNSPECIFIED);
		return;
	}
	CMsgPacker Msg(NETMSG_RCON_CMD, true);
	Msg.AddString(pCmd);
	SendMsgActive(&Msg, MSGFLAG_VITAL);
}

float CClient::GotRconCommandsPercentage() const
{
	if(m_ExpectedRconCommands <= 0)
		return -1.0f;
	if(m_GotRconCommands > m_ExpectedRconCommands)
		return -1.0f;

	return (float)m_GotRconCommands / (float)m_ExpectedRconCommands;
}

float CClient::GotMaplistPercentage() const
{
	if(m_ExpectedMaplistEntries <= 0)
		return -1.0f;
	if(m_vMaplistEntries.size() > (size_t)m_ExpectedMaplistEntries)
		return -1.0f;

	return (float)m_vMaplistEntries.size() / (float)m_ExpectedMaplistEntries;
}

bool CClient::ConnectionProblems() const
{
	return m_aNetClient[g_Config.m_ClDummy].GotProblems(MaxLatencyTicks() * time_freq() / GameTickSpeed());
}

float CClient::PacketLoss() const
{
	return m_aNetClient[g_Config.m_ClDummy].PacketLoss();
}

void CClient::UpdateNetStatsSnapshot() const
{
	const std::chrono::nanoseconds Now = time_get_nanoseconds();
	if(Now - m_NetstatsLastUpdate <= 1s)
		return;

	m_NetstatsSampleInterval = m_NetstatsLastUpdate.count() > 0 ? Now - m_NetstatsLastUpdate : std::chrono::nanoseconds::zero();
	m_NetstatsLastUpdate = Now;
	m_NetstatsPrev = m_NetstatsCurrent;
	net_stats(&m_NetstatsCurrent);
}

float CClient::PingMs() const
{
	const int Conn = g_Config.m_ClDummy;
	if(!IsGameConnectionAlive())
		return -1.0f;
	return (float)m_aGamePingProbes[Conn].m_RttMs;
}

float CClient::PredictionLeadMs() const
{
	if(!IsGameConnectionAlive())
		return -1.0f;
	return PredictionWindow().LeadMs();
}

float CClient::PredictionMarginMs() const
{
	if(!IsGameConnectionAlive())
		return -1.0f;
	return std::chrono::duration<float, std::milli>(m_PredictionMargin).count();
}

float CClient::PredictionJitterMs() const
{
	if(!IsGameConnectionAlive())
		return -1.0f;
	return m_InputTiming.JitterMs(g_Config.m_ClDummy);
}

float CClient::GameTimeMarginMs() const
{
	return m_aLastGameTimeMarginMs[g_Config.m_ClDummy];
}

bool CClient::IsGameConnectionAlive() const
{
	if(State() != IClient::STATE_ONLINE)
		return false;
	if(g_Config.m_ClDummy == 0)
		return true;
	return m_DummyConnected && m_aNetClient[CONN_DUMMY].State() == NETSTATE_ONLINE;
}

void CClient::NetStatsSnapshot(NETSTATS &Prev, NETSTATS &Current, std::chrono::nanoseconds &LastUpdate) const
{
	UpdateNetStatsSnapshot();
	Prev = m_NetstatsPrev;
	Current = m_NetstatsCurrent;
	LastUpdate = m_NetstatsSampleInterval;
}

void CClient::UpdateGamePing()
{
	const int64_t Now = time_get();
	const int64_t Frequency = time_freq();
	for(int Conn = 0; Conn < NUM_DUMMIES; ++Conn)
	{
		SGamePingProbe &Probe = m_aGamePingProbes[Conn];
		if(Conn == CONN_MAIN && m_ManualPingProbe.HandleTimeout(Now, Frequency))
			m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client/network", "ping timeout");
		if(m_aNetClient[Conn].State() != NETSTATE_ONLINE)
		{
			Probe.Reset();
			continue;
		}

		if(Probe.m_StartTime >= 0)
		{
			if(!Probe.HandleTimeout(Now, Frequency))
				continue;
		}

		if(Probe.m_NextTime >= 0 && Now < Probe.m_NextTime)
			continue;

		if(m_ServerCapabilities.m_PingEx)
		{
			const CUuid Uuid = RandomUuid();
			CMsgPacker Msg(NETMSG_PINGEX, true);
			Msg.AddRaw(&Uuid, sizeof(Uuid));
			Probe.Begin(Uuid, Now, Frequency);
			SendMsgImpl(Conn, &Msg, MSGFLAG_FLUSH, &Probe.m_SentAt);
		}
		else
		{
			CMsgPacker Msg(NETMSG_PING, true);
			Probe.BeginLegacy(Now, Frequency);
			SendMsgImpl(Conn, &Msg, MSGFLAG_FLUSH, &Probe.m_SentAt);
		}
	}
}

void CClient::SnapshotStats(SClientSnapshotStats &Stats) const
{
	const auto &Stream = m_aSnapshotStreams[g_Config.m_ClDummy];
	Stats = Stream.Stats();
	if(Stats.m_SnapshotCount > 0 && Stream.LastTime() > 0)
		Stats.m_CurrentGapMs = std::max(0.0f, (float)(time_get() - Stream.LastTime()) * 1000.0f / (float)time_freq());
}

int CClient::PendingResendCount() const
{
	return m_aNetClient[g_Config.m_ClDummy].PendingResendCount();
}

std::optional<int64_t> CClient::SendInputPacket(int Conn, int AckTick, int InputTick, std::span<const int> Payload)
{
	CPacker Pack;
	if(State() == IClient::STATE_OFFLINE || !PackClientInput(Pack, AckTick, InputTick, Payload, IsSixup(), g_UuidManager))
		return std::nullopt;
	int64_t SentAt = -1;
	if(SendPacked(Conn, Pack, MSGFLAG_FLUSH, &SentAt, ENetSubmission::PLAYER_INPUT) != 0 || SentAt < 0)
		return std::nullopt;
	if(g_Config.m_QmMotionProbe && Payload.size_bytes() == sizeof(CNetObj_PlayerInput))
	{
		CNetObj_PlayerInput Input;
		mem_copy(&Input, Payload.data(), sizeof(Input));
		qm_smoothness::InputSent(Conn, InputTick, SentAt, Input);
	}
	return SentAt;
}

void CClient::RequestSnapshot(int Conn)
{
	const int Tick = m_aPredTick[g_Config.m_ClDummy];
	// 已经发送过这一拍时，只重发缺失快照的连接，避免同一拍重复消费输入或触发分身锤。
	const auto Transmit = [this, Conn](int Ack, int InputTick, std::span<const int> Payload) {
		return SendInputPacket(Conn, Ack, InputTick, Payload);
	};
	if(!m_aInputs[Conn].Resync(Tick, Transmit))
		m_aInputs[Conn].RequestSnapshot();
}

void CClient::SendInput(const CPredictionTimeline::SFrame &Frame, bool RecoveryOnly)
{
	const int ViewConn = Frame.m_Connection;
	const int InputTick = m_aPredTick[ViewConn];
	if(InputTick <= 0)
		return;

	// 视角切换只改变角色分工。各连接独立检查本拍是否真的发过，仍空闲的连接可立即出手。
	const bool KeepSubmitted = DummyConnected() && GameClient()->QpiActive();
	bool Force = false;
	for(int Dummy = 0; Dummy < NUM_DUMMIES; Dummy++)
	{
		if(!DummyConnected() && Dummy != 0)
			break;
		const int Conn = ViewConn ^ Dummy;
		const auto &Stream = m_aSnapshotStreams[Conn];
		const uint64_t Generation = Stream.Generation();
		auto &Ring = m_aInputs[Conn];
		const auto Transmit = [&](int Ack, int Tick, std::span<const int> Data) { return SendInputPacket(Conn, Ack, Tick, Data); };
		if(KeepSubmitted && (!RecoveryOnly || Ring.NeedsSample(InputTick)) && Ring.ReuseSubmitted(InputTick, Stream.AckTick(), Transmit))
			continue;
		const bool Recover = Ring.BeginSample(InputTick, Stream.AckTick(), RecoveryOnly);
		if(RecoveryOnly && !Recover)
			continue;
		int *pInput = Ring.WriteBuffer();
		const auto Sample = GameClient()->OnSnapInput(pInput, Dummy, Force || Recover);
		const int Size = Sample.m_Size;
		if(ViewConn != g_Config.m_ClDummy || Generation != Stream.Generation())
			return;

		if(Size)
		{
			dbg_assert(Size > 0 && Size % (int)sizeof(int) == 0 && (size_t)Size <= MAX_INPUT_SIZE * sizeof(int), "invalid input size");
			const size_t Count = (size_t)Size / sizeof(int);
			const CInputRing<MAX_INPUT_SIZE>::STiming Timing{.m_PredictedTime = Frame.m_Window.m_Predicted, .m_PredictionMargin = Frame.m_AppliedMargin, .m_FrameAt = Frame.m_Window.m_At};
			Ring.Send(InputTick, Timing, Stream.AckTick(), Count, Transmit, Sample.m_Link);
			// ugly workaround for dummy. we need to send input with dummy to prevent
			// prediction time resets. but if we do it too often, then it's
			// impossible to use grenade with frozen dummy that gets hammered...
			if(g_Config.m_ClDummyCopyMoves || Ring.NextSlot() % 2)
				Force = true;
		}
	}
}

const char *CClient::LatestVersion() const
{
	return m_aVersionStr;
}

// TODO: OPT: do this a lot smarter!
const int *CClient::GetInput(int Tick, int IsDummy) const
{
	return m_aInputs[IsDummy ^ g_Config.m_ClDummy].Latest(Tick);
}

uint64_t CClient::InputRevision(int IsDummy) const
{
	return m_aInputs[IsDummy ^ g_Config.m_ClDummy].Revision();
}

SInputLink CClient::InputLinkAt(int Tick, int IsDummy) const
{
	return m_aInputs[IsDummy ^ g_Config.m_ClDummy].LinkAt(Tick);
}

bool CClient::InputSubmitted(int Tick, int IsDummy) const
{
	return m_aInputs[IsDummy ^ g_Config.m_ClDummy].SentAt(Tick) != nullptr;
}

void CClient::GetInputRange(int FirstTick, int IsDummy, std::span<const int *> Inputs) const
{
	m_aInputs[IsDummy ^ g_Config.m_ClDummy].Range(FirstTick, Inputs);
}

// ------ state handling -----
void CClient::SetState(EClientState State)
{
	if(m_State == IClient::STATE_QUITTING || m_State == IClient::STATE_RESTARTING)
		return;
	if(m_State == State)
		return;

	if(g_Config.m_Debug)
	{
		char aBuf[64];
		str_format(aBuf, sizeof(aBuf), "state change. last=%d current=%d", m_State, State);
		m_pConsole->Print(IConsole::OUTPUT_LEVEL_DEBUG, "client", aBuf);
	}

	const EClientState OldState = m_State;
	const bool SuppressAutoReconnect = State == IClient::STATE_OFFLINE && std::exchange(m_SuppressAutoReconnectOnNextOffline, false);
	m_State = State;
	m_QmPerfSnapshotGapConn = -1;
	m_QmPerfFrameMaxPollGapNs = 0;

	m_StateStartTime = time_get();
	GameClient()->OnStateChange(m_State, OldState);

	if(State == IClient::STATE_OFFLINE && !SuppressAutoReconnect && m_ReconnectTime == 0 && !GameClient()->IsCrossServerFollowing())
	{
		if(g_Config.m_ClReconnectFull > 0 && (str_find_nocase(ErrorString(), "full") || str_find_nocase(ErrorString(), "reserved")))
			m_ReconnectTime = time_get() + time_freq() * g_Config.m_ClReconnectFull;
		else if(g_Config.m_ClReconnectTimeout > 0 && (str_find_nocase(ErrorString(), "Timeout") || str_find_nocase(ErrorString(), "Too weak connection")))
			m_ReconnectTime = time_get() + time_freq() * g_Config.m_ClReconnectTimeout;
	}

	if(State == IClient::STATE_ONLINE)
	{
		m_QmJoinWatchdog.OnOnline();
		const NETADDR *pServerAddr = ServerAddress();
		dbg_assert(pServerAddr != nullptr, "online state requires server address");
		const bool Registered = m_ServerBrowser.IsRegistered(*pServerAddr);
		Discord()->SetGameInfo(m_CurrentServerInfo, Registered);
		Steam()->SetGameInfo(*pServerAddr, m_aCurrentMap, Registered);
	}
	else if(OldState == IClient::STATE_ONLINE)
	{
		Discord()->ClearGameInfo();
		Steam()->ClearGameInfo();
	}
}

void CClient::ResetSnapshotStream(int Conn)
{
	// 输入历史、反馈和快照属于同一条连接。切图或断开即失效，不能等下一次入服才清理。
	m_aInputs[Conn].Reset();
	m_aPredTick[Conn] = 0;
	m_aPredIntraTick[Conn] = 0.0f;
	m_aSnapshotStreams[Conn].Reset();
	if(Conn == CONN_MAIN)
		m_PoseLookup.Reset();
	m_ReclaimSnapshots = true;
	if(m_QmPerfSnapshotGapConn == Conn)
		m_QmPerfSnapshotGapConn = -1;
}

void CClient::ReclaimDetachedSnapshots()
{
	if(!m_ReclaimSnapshots || m_pSnapshotLookup)
		return;
	// 游戏层只借用已发布连接的对象。重置另一条连接时，不清空当前场景。
	if(m_PublishedSnapshotConn >= 0 && m_aSnapshotStreams[m_PublishedSnapshotConn].Generation() != m_PublishedSnapshotGeneration)
	{
		GameClient()->InvalidateSnapshot();
		m_PublishedSnapshotConn = -1;
	}
	for(auto &Stream : m_aSnapshotStreams)
		Stream.Reclaim();
	m_ReclaimSnapshots = false;
}

// called when the map is loaded and we should init for a new round
void CClient::OnEnterGame(bool Dummy)
{
	// reset snapshots
	if(!Dummy)
		m_PoseCurrentSnapshot = -1;
	ResetSnapshotStream(Dummy);
	ReclaimDetachedSnapshots();

	// reset times
	m_aPrevGameTick[Dummy] = 0;
	m_aCurGameTick[Dummy] = 0;
	m_aGameIntraTick[Dummy] = 0.0f;
	m_aGameTickTime[Dummy] = 0.0f;
	m_aGameIntraTickSincePrev[Dummy] = 0.0f;
	const int64_t Now = time_get();
	m_Timeline.ResetGame(Dummy, 0, Now);
	// 两个物理连接共用预测时钟。分身进服时主号仍在连续发送输入。
	if(!Dummy)
	{
		m_Timeline.ResetPrediction(0, Now);
		ResetAutoPredictionMargin();
		m_LastDummyConnectTime = 0.0f;
	}
	else
		m_InputTiming.DisconnectDummy();

	GameClient()->OnEnterGame();
}

void CClient::EnterGame(int Conn)
{
	if(State() == IClient::STATE_DEMOPLAYBACK)
		return;

	m_aDidPostConnect[Conn] = false;
	m_aGamePingProbes[Conn].Reset();
	m_aGamePingProbes[Conn].m_NextTime = time_get() + time_freq() / 2;

	// TClient
	m_aExecuteOnJoinDone[Conn] = false;

	// now we will wait for two snapshots
	// to finish the connection
	// 分身已把可靠进服消息与初始资料一起提交。确认时仍重置当前连接的快照和时钟，
	// 但只在未提前提交或提交失败时补发，避免同一轮握手让服务器重复执行进服逻辑。
	if(Conn != CONN_DUMMY || std::exchange(m_DummyHandshake, EDummyHandshake::IDLE) != EDummyHandshake::ENTER_SENT)
		SendEnterGame(Conn);
	OnEnterGame(Conn);

	ServerInfoRequest(); // fresh one for timeout protection
	m_CurrentServerNextPingTime = time_get() + time_freq() / 2;
}

void CClient::OnPostConnect(int Conn)
{
	if(!m_ServerCapabilities.m_ChatTimeoutCode)
		return;

	char aBufMsg[256];
	if(!g_Config.m_ClRunOnJoin[0] && !g_Config.m_ClDummyDefaultEyes && !g_Config.m_ClPlayerDefaultEyes)
		str_format(aBufMsg, sizeof(aBufMsg), "/timeout %s", m_aTimeoutCodes[Conn]);
	else
		str_format(aBufMsg, sizeof(aBufMsg), "/mc;timeout %s", m_aTimeoutCodes[Conn]);

	if(g_Config.m_ClDummyDefaultEyes || g_Config.m_ClPlayerDefaultEyes)
	{
		int Emote = Conn == CONN_DUMMY ? g_Config.m_ClDummyDefaultEyes : g_Config.m_ClPlayerDefaultEyes;

		if(Emote != EMOTE_NORMAL)
		{
			char aBuf[32];
			static const char *s_EMOTE_NAMES[] = {
				"pain",
				"happy",
				"surprise",
				"angry",
				"blink",
			};
			static_assert(std::size(s_EMOTE_NAMES) == NUM_EMOTES - 1, "The size of EMOTE_NAMES must match NUM_EMOTES - 1");

			str_append(aBufMsg, ";");
			str_format(aBuf, sizeof(aBuf), "emote %s %d", s_EMOTE_NAMES[Emote - 1], g_Config.m_ClEyeDuration);
			str_append(aBufMsg, aBuf);
		}
	}
	if(g_Config.m_ClRunOnJoin[0])
	{
		str_append(aBufMsg, ";");
		str_append(aBufMsg, g_Config.m_ClRunOnJoin);
	}
	SendTimeoutChatCommand(Conn, aBufMsg);
}

int CClient::SendTimeoutChatCommand(int Conn, const char *pCommand)
{
	if(IsSixup())
	{
		protocol7::CNetMsg_Cl_Say Msg7;
		Msg7.m_Mode = protocol7::CHAT_ALL;
		Msg7.m_Target = -1;
		Msg7.m_pMessage = pCommand;
		return SendPackMsg(Conn, &Msg7, MSGFLAG_VITAL, true);
	}
	else
	{
		CNetMsg_Cl_Say MsgP;
		MsgP.m_Team = 0;
		MsgP.m_pMessage = pCommand;
		CMsgPacker PackerTimeout(&MsgP);
		MsgP.Pack(&PackerTimeout);
		return SendMsg(Conn, &PackerTimeout, MSGFLAG_VITAL);
	}
}

static void GenerateTimeoutCode(char *pBuffer, unsigned Size, char *pSeed, const NETADDR *pAddrs, int NumAddrs, bool Dummy)
{
	MD5_CTX Md5;
	md5_init(&Md5);
	const char *pDummy = Dummy ? "dummy" : "normal";
	md5_update(&Md5, (unsigned char *)pDummy, str_length(pDummy) + 1);
	md5_update(&Md5, (unsigned char *)pSeed, str_length(pSeed) + 1);
	for(int i = 0; i < NumAddrs; i++)
	{
		md5_update(&Md5, (unsigned char *)&pAddrs[i], sizeof(pAddrs[i]));
	}
	MD5_DIGEST Digest = md5_finish(&Md5);

	unsigned short aRandom[8];
	mem_copy(aRandom, Digest.data, sizeof(aRandom));
	generate_password(pBuffer, Size, aRandom, 8);
}

void CClient::GenerateTimeoutSeed()
{
	secure_random_password(g_Config.m_ClTimeoutSeed, sizeof(g_Config.m_ClTimeoutSeed), 16);
}

void CClient::GenerateTimeoutCodes(const NETADDR *pAddrs, int NumAddrs)
{
	if(std::exchange(m_UseEphemeralTimeoutCodesNextConnect, false))
	{
		for(int i = 0; i < NUM_DUMMIES; ++i)
		{
			bool Distinct = false;
			for(int Attempt = 0; Attempt < 8 && !Distinct; ++Attempt)
			{
				secure_random_password(m_aTimeoutCodes[i], sizeof(m_aTimeoutCodes[i]), 16);
				Distinct = str_comp(m_aTimeoutCodes[i], m_DetachedTimeoutStore.MainTimeoutCode()) != 0 &&
					   str_comp(m_aTimeoutCodes[i], m_DetachedTimeoutStore.DummyTimeoutCode()) != 0 &&
					   (i == CONN_MAIN || str_comp(m_aTimeoutCodes[i], m_aTimeoutCodes[CONN_MAIN]) != 0);
			}
			if(!Distinct)
			{
				DisconnectWithReason("Could not generate distinct temporary codes");
				return;
			}
		}
		return;
	}
	if(g_Config.m_ClTimeoutSeed[0])
	{
		for(int i = 0; i < 2; i++)
		{
			GenerateTimeoutCode(m_aTimeoutCodes[i], sizeof(m_aTimeoutCodes[i]), g_Config.m_ClTimeoutSeed, pAddrs, NumAddrs, i);

			char aBuf[64];
			str_format(aBuf, sizeof(aBuf), "timeout code '%s' (%s)", m_aTimeoutCodes[i], i == 0 ? "normal" : "dummy");
			m_pConsole->Print(IConsole::OUTPUT_LEVEL_ADDINFO, "client", aBuf);
		}
	}
	else
	{
		str_copy(m_aTimeoutCodes[0], g_Config.m_ClTimeoutCode);
		str_copy(m_aTimeoutCodes[1], g_Config.m_ClDummyTimeoutCode);
	}
}

void CClient::Connect(const char *pAddress, const char *pPassword)
{
	if(GameClient())
		GameClient()->OnManualConnect(pAddress);
	ConnectInternal(pAddress, pPassword);
}

void CClient::ConnectInternal(const char *pAddress, const char *pPassword, bool IsJoinWatchdogRetry)
{
	if(!IsJoinWatchdogRetry)
		m_QmJoinWatchdog.Reset();
	// Disconnect will not change the state if we are already quitting/restarting
	if(m_State == IClient::STATE_QUITTING || m_State == IClient::STATE_RESTARTING)
		return;
	if(!m_aNetClient[CONN_MAIN].m_Socket)
	{
		log_error("client", "Cannot connect without a network socket.");
		return;
	}
	const NETADDR *pLastAddr = m_aNetClient[CONN_MAIN].ServerAddress();
	const NETADDR LastAddr = pLastAddr ? *pLastAddr : NETADDR{};
	// 同服重连会自动置 m_SendPassword，仍须保留静默断开时使用的密码（包括空密码）。
	const bool UseSilentPassword = m_LastDisconnectWasSilent && (pPassword || !m_SendPassword) && str_comp_nocase(pAddress, m_aConnectAddressStr) == 0;
	m_LastDisconnectWasSilent = false;
	m_LastSilentDisconnectHadDummy = false;
	mem_zero(m_aLastSilentDisconnectPassword, sizeof(m_aLastSilentDisconnectPassword));
	DisconnectInternal();
	dbg_assert(m_State == IClient::STATE_OFFLINE, "Disconnect must ensure that client is offline");

	if(pAddress != m_aConnectAddressStr)
		str_copy(m_aConnectAddressStr, pAddress);

	char aMsg[512];
	str_format(aMsg, sizeof(aMsg), "connecting to '%s'", m_aConnectAddressStr);
	m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", aMsg, gs_ClientNetworkPrintColor);

	try
	{
		m_pConnectionLookup = std::make_shared<CConnectionLookupJob>(m_aConnectAddressStr, m_aNetClient[CONN_MAIN].NetType(), m_ConnectionGeneration, LastAddr, pPassword, UseSilentPassword || IsJoinWatchdogRetry);
	}
	catch(const std::bad_alloc &)
	{
		log_error("client", "could not allocate connection lookup");
		return;
	}
	if(!Engine()->TryAddJob(m_pConnectionLookup))
	{
		m_pConnectionLookup.reset();
		log_error("client", "connection lookup worker is unavailable");
		return;
	}
	SetState(IClient::STATE_CONNECTING);
}

void CClient::PollConnectionLookup()
{
	if(!m_pConnectionLookup || !m_pConnectionLookup->Done())
		return;
	const auto pJob = std::move(m_pConnectionLookup);
	if(State() != IClient::STATE_CONNECTING || pJob->m_Generation != m_ConnectionGeneration)
		return;

	const int NumConnectAddrs = pJob->State() == IJob::STATE_DONE ? pJob->m_NumConnectAddrs : 0;
	const auto &aConnectAddrs = pJob->m_aConnectAddrs;

	if(NumConnectAddrs == 0)
	{
		SetState(IClient::STATE_OFFLINE);
		log_error("client", "could not find any connect address");
		char aWarning[256];
		str_format(aWarning, sizeof(aWarning), Localize("Could not resolve connect address '%s'. See local console for details."), m_aConnectAddressStr);
		SWarning Warning(Localize("Connect address error"), aWarning);
		Warning.m_AutoHide = false;
		AddWarning(Warning);
		return;
	}

	for(int Index = 0; Index < NumConnectAddrs; ++Index)
		if(aConnectAddrs[Index] == pJob->m_LastAddr)
			m_SendPassword = true;

	m_ConnectionId = RandomUuid();
	ServerInfoRequest();

	// TClient
	// If user has manually specified password don't run autoexec
	if(!m_SendPassword)
	{
		m_pGameClient->SetConnectInfo(&aConnectAddrs[0]);
		m_pConsole->ExecuteLine(g_Config.m_QmExecuteOnConnect, IConsole::CLIENT_ID_UNSPECIFIED);
	}
	m_pGameClient->SetConnectInfo(nullptr);
	if(pJob->m_Generation != m_ConnectionGeneration || State() != IClient::STATE_CONNECTING)
		return;

	const char *pPassword = pJob->m_Password ? pJob->m_Password->c_str() : nullptr;
	if(m_SendPassword && !pJob->m_PreservePassword)
		pPassword = g_Config.m_Password;
	str_copy(m_aPassword, pPassword ? pPassword : "");
	m_SendPassword = false;

	m_CanReceiveServerCapabilities = true;

	m_Sixup = pJob->m_OnlySixup;
	if(m_Sixup)
	{
		m_aNetClient[CONN_MAIN].Connect7(aConnectAddrs, NumConnectAddrs);
	}
	else
	{
		m_aNetClient[CONN_MAIN].Connect(aConnectAddrs, NumConnectAddrs);
	}

	m_aNetClient[CONN_MAIN].RefreshStun();

	m_aInputtimeMarginGraphs[CONN_MAIN].Init(-150.0f, 150.0f);
	m_aGametimeMarginGraphs[CONN_MAIN].Init(-150.0f, 150.0f);

	GenerateTimeoutCodes(aConnectAddrs, NumConnectAddrs);
}

void CClient::DisconnectWithReason(const char *pReason)
{
	++m_ConnectionGeneration;
	m_NetworkWait = {};
	if(m_pConnectionLookup)
		m_pConnectionLookup->Abort();
	m_pConnectionLookup.reset();
	if(!m_SuppressAutoReconnectOnNextOffline)
	{
		m_LastDisconnectWasSilent = false;
		m_LastSilentDisconnectHadDummy = false;
		mem_zero(m_aLastSilentDisconnectPassword, sizeof(m_aLastSilentDisconnectPassword));
	}
	if(pReason != nullptr && pReason[0] == '\0')
		pReason = nullptr;
	// 断开或退出时先撤掉合成快照，
	// 再卸载地图，避免离线渲染帧继续访问已关闭的 datafile。
	if(m_PoseSessionActive)
		LeavePoseSession(false);
	m_PoseCurrentSnapshot = -1;

	DummyDisconnect(pReason);

	char aBuf[512];
	str_format(aBuf, sizeof(aBuf), "disconnecting. reason='%s'", pReason ? pReason : "unknown");
	m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", aBuf, gs_ClientNetworkPrintColor);

	// stop demo playback and recorder
	// make sure to remove replay tmp demo
	m_DemoPlayer.Stop();
#if defined(CONF_VIDEORECORDER)
	// 断开即中断分段导出：进度文件已保存，续渲时跳过已完成片段
	CancelSegmentedVideoExport();
#endif
	for(int Recorder = 0; Recorder < RECORDER_MAX; Recorder++)
	{
		DemoRecorder_Stop(Recorder);
	}

	m_aRconAuthed[0] = 0;
	// Make sure to clear credentials completely from memory
	mem_zero(m_aRconUsername, sizeof(m_aRconUsername));
	mem_zero(m_aRconPassword, sizeof(m_aRconPassword));
	m_MapDetails = std::nullopt;
	m_ServerSentCapabilities = false;
	m_ServerCapabilities = {};
	m_UseTempRconCommands = 0;
	m_ExpectedRconCommands = -1;
	m_GotRconCommands = 0;
	m_pConsole->DeregisterTempAll();
	m_ExpectedMaplistEntries = -1;
	m_vMaplistEntries.clear();
	// 补全建议分配失败时保持待刷新，继续关闭连接并释放地图。
	try
	{
		GameClient()->ForceUpdateConsoleRemoteCompletionSuggestions();
	}
	catch(const std::bad_alloc &)
	{
	}
	catch(const std::length_error &)
	{
	}
	m_aNetClient[CONN_MAIN].Disconnect(pReason);
	SetState(IClient::STATE_OFFLINE);
	if(m_pMapLoadJob)
		m_pMapLoadJob->Abort();
	m_pMapLoadJob.reset();
	// 退出和重启会跳过离线重置。让 Kernel 先销毁仍借用地图图块的 GameClient，再释放地图。
	if(m_State != IClient::STATE_QUITTING && m_State != IClient::STATE_RESTARTING)
		m_pMap->Unload();
	m_CurrentServerPingInfoType = -1;
	m_CurrentServerPingBasicToken = -1;
	m_CurrentServerPingToken = -1;
	mem_zero(&m_CurrentServerPingUuid, sizeof(m_CurrentServerPingUuid));
	m_CurrentServerCurrentPingTime = -1;
	m_CurrentServerNextPingTime = -1;
	m_LinkProbeTracker.Reset(time_get());
	m_UpstreamProbeEnabled = false;
	m_NextUpstreamProbeTime = 0;
	m_ManualPingProbe.Reset();
	for(int Conn = 0; Conn < NUM_DUMMIES; ++Conn)
		m_aGamePingProbes[Conn].Reset();
	ResetAutoPredictionMargin();

	ResetMapDownload(true);

	// clear the current server info
	m_CurrentServerInfo = {};

	ResetSnapshotStream(CONN_MAIN);
	m_LastDummy = false;

	// 0.7
	m_TranslationContext.Reset();
	m_Sixup = false;
}

void CClient::Disconnect()
{
	m_QmJoinWatchdog.Reset();
	if(GameClient())
		GameClient()->NotifyManualDisconnect();
	if(m_State == STATE_OFFLINE)
	{
		m_LastDisconnectWasSilent = false;
		m_LastSilentDisconnectHadDummy = false;
		mem_zero(m_aLastSilentDisconnectPassword, sizeof(m_aLastSilentDisconnectPassword));
	}
	DisconnectInternal();
}

void CClient::DisconnectInternal()
{
	if(m_State != IClient::STATE_OFFLINE)
	{
		DisconnectWithReason(nullptr);
	}
}

void CClient::DropCurrentServerConnection()
{
	HandleTimeoutDisconnect(qm_timeout_disconnect::EAction::ALL);
}

bool CClient::ReopenSocketOnFreshPort(int Conn)
{
	if(m_aNetClient[Conn].State() != NETSTATE_OFFLINE)
		return false;
	NETADDR BindAddr{};
	if(g_Config.m_Bindaddr[0] && net_host_lookup(g_Config.m_Bindaddr, &BindAddr, NETTYPE_ALL) != 0)
		return false;
	BindAddr.type = NETTYPE_ALL;
	BindAddr.port = 0;
	return m_aNetClient[Conn].Open(BindAddr, g_Config.m_QmNetQos && (Conn == CONN_MAIN || Conn == CONN_DUMMY));
}

bool CClient::ReopenDetachedSockets(bool HadDummy)
{
	if(!ReopenSocketOnFreshPort(CONN_MAIN))
	{
		log_error("client", "Cannot detach: failed to open a fresh local port for the main connection.");
		return false;
	}
	if(HadDummy && !ReopenSocketOnFreshPort(CONN_DUMMY))
		log_warn("client", "Failed to open a fresh local port for the dummy.");
	return true;
}

void CClient::HandleTimeoutDisconnect(qm_timeout_disconnect::EAction Action)
{
	using namespace qm_timeout_disconnect;
	if(Action == EAction::INVALID)
	{
		m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", "Usage: qm_timeout_disconnect [all|dummy|reconnect|detach]", gs_ClientNetworkErrPrintColor);
		return;
	}
	const bool HadDummy = DummyConnected() || DummyConnecting();
	if(Action == EAction::DUMMY && (m_State != STATE_ONLINE || !HadDummy))
	{
		m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", "dummy is not connected", gs_ClientNetworkErrPrintColor);
		return;
	}
	if(m_State == STATE_QUITTING || m_State == STATE_RESTARTING)
		return;
	if(m_State == STATE_OFFLINE || m_State == STATE_DEMOPLAYBACK ||
		((Action == EAction::RECONNECT || Action == EAction::DETACH) && !m_aConnectAddressStr[0]))
	{
		m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", "not connected", gs_ClientNetworkErrPrintColor);
		return;
	}

	const int Conn = Action == EAction::DUMMY ? CONN_DUMMY : CONN_MAIN;
	const EProtectionStatus Status = EvaluateProtectionStatus({m_State, IsSixup(), m_ServerCapabilities.m_ChatTimeoutCode,
		m_aDidPostConnect[Conn], m_aTimeoutCodes[Conn][0] != '\0'});
	const char *pReason = Localize(ProtectionReasonText(Status));
	if(Action == EAction::DUMMY)
	{
		if(GameClient())
			GameClient()->OnDummyManualDisconnect();
		m_aNetClient[CONN_DUMMY].Drop(pReason);
		DummyDisconnect(pReason);
		m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "dummy", pReason);
		return;
	}

	const bool WasDummyConnected = DummyConnected();
	const bool DeactivateDummy = g_Config.m_ClDummy == 0;
	char aAddr[sizeof(m_aConnectAddressStr)];
	str_copy(aAddr, m_aConnectAddressStr);
	if(Action == EAction::ALL || Action == EAction::DETACH)
	{
		if(!m_DetachedTimeoutStore.Record(aAddr, m_aTimeoutCodes[CONN_MAIN], m_aTimeoutCodes[CONN_DUMMY], HadDummy, Status == EProtectionStatus::PROTECTED))
		{
			if(Action == EAction::DETACH)
			{
				m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", "Cannot detach: server address is too long to store", gs_ClientNetworkErrPrintColor);
				return;
			}
			m_DetachedTimeoutStore.Clear();
			mem_zero(m_aDetachedPeerAddresses, sizeof(m_aDetachedPeerAddresses));
		}
		else
		{
			const NETADDR *pMainPeer = ServerAddress();
			const NETADDR *pDummyPeer = m_aNetClient[CONN_DUMMY].ServerAddress();
			m_aDetachedPeerAddresses[CONN_MAIN] = pMainPeer ? *pMainPeer : NETADDR{};
			m_aDetachedPeerAddresses[CONN_DUMMY] = HadDummy && pDummyPeer ? *pDummyPeer : NETADDR{};
		}
		if(Action == EAction::DETACH && HadDummy)
			m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", "Leaving both Tees on the server. Its per-IP connection limit may reject the new connection.");
	}

	m_LastSilentDisconnectHadDummy = HadDummy;
	char aPass[sizeof(m_aPassword)];
	str_copy(aPass, m_aPassword);
	str_copy(m_aLastSilentDisconnectPassword, aPass);
	m_ReconnectTime = 0;
	if(GameClient())
	{
		GameClient()->NotifyManualDisconnect();
		if(HadDummy && Action != EAction::RECONNECT)
			GameClient()->OnDummyManualDisconnect();
	}
	m_aNetClient[CONN_DUMMY].Drop(pReason);
	m_aNetClient[CONN_MAIN].Drop(pReason);
	m_LastDisconnectWasSilent = true;
	m_SuppressAutoReconnectOnNextOffline = true;
	DisconnectWithReason(pReason);
	m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", pReason);

	if(Action == EAction::DETACH)
	{
		if(!ReopenDetachedSockets(HadDummy))
		{
			mem_zero(aPass, sizeof(aPass));
			return;
		}
		m_UseEphemeralTimeoutCodesNextConnect = true;
	}
	if(Action != EAction::ALL)
	{
		ConnectInternal(aAddr, aPass[0] ? aPass : nullptr);
		// 地址解析可能在生成临时码前失败，此时不能把开关留给下一台服务器。
		m_UseEphemeralTimeoutCodesNextConnect = false;
		if(m_State == STATE_CONNECTING && Action == EAction::RECONNECT && WasDummyConnected)
		{
			m_DummyReconnectOnReload = true;
			m_DummyDeactivateOnReconnect = DeactivateDummy;
		}
		if(m_State == STATE_CONNECTING && Action == EAction::DETACH)
			m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", "Reconnecting independently on a fresh port with temporary timeout codes. Use qm_timeout_reclaim once the old Tee enters timeout protection.");
	}
	mem_zero(aPass, sizeof(aPass));
}

void CClient::ReconnectLastServer()
{
	if(!CanReconnectLastServer())
		return;
	char aAddr[sizeof(m_aConnectAddressStr)];
	char aPass[sizeof(m_aLastSilentDisconnectPassword)];
	str_copy(aAddr, m_aConnectAddressStr);
	str_copy(aPass, m_aLastSilentDisconnectPassword);
	mem_zero(m_aLastSilentDisconnectPassword, sizeof(m_aLastSilentDisconnectPassword));
	Connect(aAddr, aPass[0] ? aPass : nullptr);
	mem_zero(aPass, sizeof(aPass));
}

void CClient::ReconnectLastServerDetached()
{
	if(!CanReconnectLastServer())
		return;
	char aAddr[sizeof(m_aConnectAddressStr)];
	char aPass[sizeof(m_aLastSilentDisconnectPassword)];
	str_copy(aAddr, m_aConnectAddressStr);
	str_copy(aPass, m_aLastSilentDisconnectPassword);
	mem_zero(m_aLastSilentDisconnectPassword, sizeof(m_aLastSilentDisconnectPassword));
	if(!ReopenDetachedSockets(m_LastSilentDisconnectHadDummy))
	{
		mem_zero(aPass, sizeof(aPass));
		return;
	}
	m_UseEphemeralTimeoutCodesNextConnect = true;
	Connect(aAddr, aPass[0] ? aPass : nullptr);
	m_UseEphemeralTimeoutCodesNextConnect = false;
	mem_zero(aPass, sizeof(aPass));
	if(m_State == STATE_CONNECTING)
	{
		m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", "Reconnecting as a new player on a fresh local port with temporary timeout codes, leaving the old Tee on the server.");
		if(m_DetachedTimeoutStore.Valid())
			m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", "Use qm_timeout_reclaim once the old Tee enters timeout protection.");
		else
			m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", "The server address could not be stored for qm_timeout_reclaim.");
	}
}

bool CClient::DummyConnected() const
{
	return m_DummyConnected;
}

bool CClient::DummyConnecting() const
{
	return m_DummyConnecting;
}

bool CClient::DummyConnectingDelayed() const
{
	return !DummyConnected() && !DummyConnecting() && m_LastDummyConnectTime > 0.0f && m_LastDummyConnectTime + 5.0f > GlobalTime();
}

void CClient::DummyConnect()
{
	if(m_aNetClient[CONN_MAIN].State() != NETSTATE_ONLINE)
	{
		log_info("client", "Not online.");
		return;
	}

	if(!DummyAllowed())
	{
		log_info("client", "Dummy is not allowed on this server.");
		return;
	}
	if(DummyConnecting())
	{
		log_info("client", "Dummy is already connecting.");
		return;
	}
	if(DummyConnected())
	{
		// causes log spam with connect+swap binds
		// https://github.com/ddnet/ddnet/issues/9426
		// log_info("client", "Dummy is already connected.");
		return;
	}
	if(DummyConnectingDelayed())
	{
		log_info("client", "Wait before connecting dummy again.");
		return;
	}
	if(!m_aNetClient[CONN_DUMMY].m_Socket)
	{
		log_error("client", "Cannot connect dummy without a network socket.");
		return;
	}

	const NETADDR *pMainAddr = m_aNetClient[CONN_MAIN].ServerAddress();
	if(!pMainAddr)
		return;
	m_LastDummyConnectTime = GlobalTime();
	m_aDidPostConnect[CONN_DUMMY] = false;
	m_aRconAuthed[1] = 0;
	m_DummyHandshake = EDummyHandshake::SEND_INFO;

	g_Config.m_ClDummyCopyMoves = 0;
	g_Config.m_ClDummyHammer = 0;

	m_DummyConnecting = true;
	// connect to the server
	if(IsSixup())
		m_aNetClient[CONN_DUMMY].Connect7(pMainAddr, 1);
	else
		m_aNetClient[CONN_DUMMY].Connect(pMainAddr, 1);

	m_aGametimeMarginGraphs[CONN_DUMMY].Init(-150.0f, 150.0f);
	m_aInputtimeMarginGraphs[CONN_DUMMY].Init(-150.0f, 150.0f);
}

void CClient::DummyDisconnect(const char *pReason)
{
	m_aNetClient[CONN_DUMMY].Disconnect(pReason);
	g_Config.m_ClDummy = 0;

	m_aRconAuthed[1] = 0;
	ResetSnapshotStream(CONN_DUMMY);
	m_aGamePingProbes[CONN_DUMMY].Reset();
	m_InputTiming.DisconnectDummy();
	m_DummyHandshake = EDummyHandshake::IDLE;
	m_DummyConnected = false;
	m_DummyConnecting = false;
	m_DummyReconnectOnReload = false;
	m_DummyDeactivateOnReconnect = false;
#if defined(CONF_PLATFORM_IOS)
	m_DummyReconnectOnResume = false;
#endif
	GameClient()->OnDummyDisconnect();
}

bool CClient::DummyAllowed() const
{
#if defined(CONF_PLATFORM_ANDROID) || defined(CONF_PLATFORM_IOS)
	return false;
#else
	return m_ServerCapabilities.m_AllowDummy;
#endif
}

const CServerInfo &CClient::ServerInfo() const
{
	return m_CurrentServerInfo;
}

void CClient::SetCurrentServerInfo(const CServerInfo &ServerInfo)
{
	server_info::Update(m_CurrentServerInfo, ServerInfo, [this](CServerInfo &Candidate) {
		str_copy(Candidate.m_aMap, GetCurrentMap());
		Candidate.m_MapCrc = m_pMap->Crc();
		Candidate.m_MapSize = m_pMap->Size();
	});
	m_CurrentServerInfoRequestTime = -1;
}

void CClient::ServerInfoRequest()
{
	m_CurrentServerInfo = {};
	m_CurrentServerInfoRequestTime = 0;
}

void CClient::LoadDebugFont()
{
	m_DebugFont = Graphics()->LoadTexture("debug_font.png", IStorage::TYPE_ALL);
}

// ---

const CSnapshot *CClient::SnapshotForGame(int SnapId) const
{
	dbg_assert(SnapId >= 0 && SnapId < NUM_SNAPSHOT_TYPES, "invalid SnapId");
	if(g_Config.m_ClDummy == CONN_MAIN && m_PoseCurrentSnapshot >= 0)
	{
		const int PoseSnapshot = SnapId == SNAP_CURRENT ? m_PoseCurrentSnapshot : m_PosePreviousSnapshot;
		if(PoseSnapshot >= 0)
			return m_aPosePresentationSnapshots[PoseSnapshot].AsSnapshot();
		// 首次应用时，上一帧仍来自当前的在线或回放快照。
		SnapId = SNAP_CURRENT;
	}
	const auto &Stream = m_aSnapshotStreams[g_Config.m_ClDummy];
	const auto *pHolder = SnapId == SNAP_CURRENT ? Stream.Current() : Stream.Previous();
	return pHolder ? pHolder->m_pAltSnap : nullptr;
}

const CQmSnapshotLookup &CClient::LookupForGame() const
{
	if(m_pSnapshotLookup)
		return *m_pSnapshotLookup;
	if(g_Config.m_ClDummy == CONN_MAIN && m_PoseCurrentSnapshot >= 0)
		return m_PoseLookup;
	return m_aSnapshotStreams[g_Config.m_ClDummy].Lookup();
}

IClient::CSnapItem CClient::SnapGetItem(int SnapId, int Index) const
{
	const CSnapshot *pSnapshot = SnapshotForGame(SnapId);
	const CSnapshotItem *pSnapshotItem = pSnapshot->GetItem(Index);
	CSnapItem Item;
	const int InternalType = pSnapshotItem->InternalType();
	Item.m_Type = InternalType < CSnapshot::OFFSET_UUID_TYPE ? InternalType : LookupForGame().ItemType(*pSnapshot, InternalType);
	Item.m_Id = pSnapshotItem->Id();
	Item.m_pData = pSnapshotItem->Data();
	Item.m_DataSize = pSnapshot->GetItemSize(Index);
	return Item;
}

const void *CClient::SnapFindItem(int SnapId, int Type, int Id) const
{
	const CSnapshot *pSnapshot = SnapshotForGame(SnapId);
	if(!pSnapshot)
		return nullptr;
	return LookupForGame().Find(*pSnapshot, Type, Id);
}

const CSnapshot *CClient::CurrentSnapshotForConnection(int Conn) const
{
	if(Conn != CONN_MAIN && Conn != CONN_DUMMY)
		return nullptr;
	const auto *pHolder = m_aSnapshotStreams[Conn].Current();
	return pHolder ? pHolder->m_pAltSnap : nullptr;
}

int CClient::SnapNumItems(int SnapId) const
{
	const CSnapshot *pSnapshot = SnapshotForGame(SnapId);
	return pSnapshot ? pSnapshot->NumItems() : 0;
}

int CClient::GetLocalClientId(int Conn) const
{
	if(Conn < 0 || Conn >= NUM_DUMMIES || !m_aSnapshotStreams[Conn].Current())
		return -1;

	const CSnapshot *pSnapshot = m_aSnapshotStreams[Conn].Current()->m_pAltSnap;
	if(!pSnapshot)
		return -1;

	for(int Index = pSnapshot->NumItems() - 1; Index >= 0; --Index)
	{
		const CSnapshotItem *pItem = pSnapshot->GetItem(Index);
		if(pItem->InternalType() != NETOBJTYPE_PLAYERINFO || pSnapshot->GetItemSize(Index) < (int)sizeof(CNetObj_PlayerInfo))
			continue;

		const auto *pInfo = reinterpret_cast<const CNetObj_PlayerInfo *>(pItem->Data());
		if(pInfo->m_Local && pInfo->m_ClientId == pItem->Id() && pInfo->m_ClientId < MAX_CLIENTS)
			return pInfo->m_ClientId;
	}
	return -1;
}

void CClient::SnapSetStaticsize(int ItemType, int Size)
{
	m_SnapshotDelta.SetStaticsize(ItemType, Size);
}

void CClient::SnapSetStaticsize7(int ItemType, int Size)
{
	m_SnapshotDeltaSixup.SetStaticsize(ItemType, Size);
}

void CClient::RenderDebug()
{
	if(!g_Config.m_Debug)
	{
		return;
	}

	UpdateNetStatsSnapshot();

	const float Height = 300.0f;
	const float Width = Height * Graphics()->ScreenAspect();
	Graphics()->MapScreen(0.0f, 0.0f, Width, Height);
	const CUiScopedTextRenderState TextState(*TextRender());
	TextRender()->SetFontPreset(ui_token::hud::font::DEBUG_PRESET);
	TextRender()->TextColor(TextRender()->DefaultTextColor());
	TextRender()->TextOutlineColor(TextRender()->DefaultTextOutlineColor());

	const float FontSize = ui_token::hud::font::DebugSize(Width, Height);
	const float Gap = ui_token::spacing::XS;
	const float RowHeight = FontSize * 1.2f;
	const float PanelWidth = std::min(Width - 2.0f * Gap, ui_token::hud::font::DEBUG_TEXT_REFERENCE_WIDTH);
	const float ColumnWidth = PanelWidth / 3.0f;
	auto DrawCell = [&](float X, float Y, float Size, float Available, const char *pText) {
		if(Available <= 0.0f)
			return;
		const float Measured = TextRender()->TextWidth(Size, pText);
		if(Measured > Available && Measured > 0.0f)
			Size *= Available / Measured;
		TextRender()->Text(X, Y, Size, pText);
	};
	char aBuffer[512];
	auto DrawStat = [&](int Column, int Row, const char *pLabel, const char *pValue) {
		str_format(aBuffer, sizeof(aBuffer), "%s: %s", pLabel, pValue);
		DrawCell(Gap + Column * ColumnWidth, Gap + Row * RowHeight, FontSize, ColumnWidth - Gap, aBuffer);
	};
	char aValue[64];
	str_format(aValue, sizeof(aValue), "%d / %d", m_aCurGameTick[g_Config.m_ClDummy], m_aPredTick[g_Config.m_ClDummy]);
	DrawStat(0, 0, Localize("Game / predicted tick"), aValue);
	str_format(aValue, sizeof(aValue), "%d ms", GetPredictionTime());
	DrawStat(0, 1, Localize("Prediction time"), aValue);
	str_format(aValue, sizeof(aValue), "%d", round_to_int(1.0f / m_FrameTimeAverage));
	DrawStat(1, 0, Localize("Frame rate"), aValue);
	str_format(aValue, sizeof(aValue), "%d µs", round_to_int(m_FrameTimeAverage * 1000000.0f));
	DrawStat(1, 1, Localize("Frame time"), aValue);
	auto DrawMemory = [&](int Row, const char *pLabel, uint64_t Bytes) {
		str_format(aValue, sizeof(aValue), "%" PRIu64 " KiB", Bytes / 1024);
		DrawStat(2, Row, pLabel, aValue);
	};
	DrawMemory(0, Localize("Texture memory"), Graphics()->TextureMemoryUsage());
	DrawMemory(1, Localize("Buffer memory"), Graphics()->BufferMemoryUsage());
	DrawMemory(2, Localize("Streamed memory"), Graphics()->StreamedMemoryUsage());
	DrawMemory(3, Localize("Staging memory"), Graphics()->StagingMemoryUsage());

	// Network
	{
		const uint64_t OverheadSize = 14 + 20 + 8; // ETH + IP + UDP
		const auto CounterDelta = [](uint64_t Current, uint64_t Previous) {
			return Current >= Previous ? Current - Previous : 0;
		};
		const double SampleSeconds = m_NetstatsSampleInterval.count() > 0 ? (double)m_NetstatsSampleInterval.count() / 1000000000.0 : 0.0;
		const auto RateKibitPerSec = [SampleSeconds](uint64_t Bytes) {
			return SampleSeconds > 0.0 ? (uint64_t)((double)Bytes * 8.0 / 1024.0 / SampleSeconds) : 0;
		};
		const bool HasSample = SampleSeconds > 0.0;
		const bool SendCountersValid = m_NetstatsCurrent.sent_packets >= m_NetstatsPrev.sent_packets && m_NetstatsCurrent.sent_bytes >= m_NetstatsPrev.sent_bytes;
		const bool RecvCountersValid = m_NetstatsCurrent.recv_packets >= m_NetstatsPrev.recv_packets && m_NetstatsCurrent.recv_bytes >= m_NetstatsPrev.recv_bytes;
		const uint64_t SendPackets = CounterDelta(m_NetstatsCurrent.sent_packets, m_NetstatsPrev.sent_packets);
		const uint64_t SendBytes = CounterDelta(m_NetstatsCurrent.sent_bytes, m_NetstatsPrev.sent_bytes);
		const uint64_t SendTotal = SendBytes + SendPackets * OverheadSize;
		const uint64_t RecvPackets = CounterDelta(m_NetstatsCurrent.recv_packets, m_NetstatsPrev.recv_packets);
		const uint64_t RecvBytes = CounterDelta(m_NetstatsCurrent.recv_bytes, m_NetstatsPrev.recv_bytes);
		const uint64_t RecvTotal = RecvBytes + RecvPackets * OverheadSize;
		char aSendRateBuf[32];
		char aRecvRateBuf[32];
		if(HasSample && SendCountersValid)
			str_format(aSendRateBuf, sizeof(aSendRateBuf), "%" PRIu64, RateKibitPerSec(SendTotal));
		else
			str_copy(aSendRateBuf, "--");
		if(HasSample && RecvCountersValid)
			str_format(aRecvRateBuf, sizeof(aRecvRateBuf), "%" PRIu64, RateKibitPerSec(RecvTotal));
		else
			str_copy(aRecvRateBuf, "--");

		auto DrawTraffic = [&](int Row, const char *pLabel, uint64_t Packets, uint64_t Bytes, uint64_t Total, const char *pRate) {
			str_format(aBuffer, sizeof(aBuffer), "%s: %" PRIu64 " %s, %" PRIu64 " + %" PRIu64 " = %" PRIu64 " B (%s Kibit/s), %s: %" PRIu64 " B",
				pLabel, Packets, Localize("packets"), Bytes, Total - Bytes, Total, pRate, Localize("Average payload"), Packets == 0 ? 0 : Bytes / Packets);
			DrawCell(Gap, Gap + Row * RowHeight, FontSize, PanelWidth, aBuffer);
		};
		DrawTraffic(4, Localize("Process UDP send (estimated)"), SendPackets, SendBytes, SendTotal, aSendRateBuf);
		DrawTraffic(5, Localize("Process UDP receive (estimated)"), RecvPackets, RecvBytes, RecvTotal, aRecvRateBuf);
	}

	// 扩展对象的统计使用内部编号，显示时换成协议类型名。
	struct SSnapshotStat
	{
		int m_Id;
		const char *m_pName;
		uint64_t m_Bytes;
		uint64_t m_Updates;
	};
	SSnapshotStat aStats[NUM_NETOBJTYPES + 64];
	int NumStats = 0;
	auto AddStat = [&](int Id, const char *pName, uint64_t Bits, uint64_t Updates) {
		aStats[NumStats++] = {Id, pName, Bits / 8, Updates};
	};
	for(int i = 0; i < NUM_NETOBJTYPES; ++i)
	{
		const uint64_t Bits = SnapshotDelta()->GetDataRate(i);
		const uint64_t Updates = SnapshotDelta()->GetDataUpdates(i);
		if(Bits && Updates)
			AddStat(i, GameClient()->GetItemName(i), Bits, Updates);
	}
	const auto *pCurrent = m_aSnapshotStreams[g_Config.m_ClDummy].Current();
	if(pCurrent)
	{
		for(int i = CSnapshot::MAX_EXTENDED_TYPE; i > CSnapshot::MAX_EXTENDED_TYPE - 64; --i)
		{
			const uint64_t Bits = SnapshotDelta()->GetDataRate(i);
			const uint64_t Updates = SnapshotDelta()->GetDataUpdates(i);
			if(!Bits || !Updates)
				continue;
			const int Type = pCurrent->m_pAltSnap->GetExternalItemType(i);
			if(Type == UUID_INVALID)
				AddStat(i, Localize("Unknown UUID"), Bits, Updates);
			else if(Type != i)
				AddStat(Type, GameClient()->GetItemName(Type), Bits, Updates);
		}
	}

	const float TableTop = Gap + 7.0f * RowHeight;
	const float TableWidth = std::min(PanelWidth * 0.75f, Width * 0.55f);
	const float TableRowHeight = std::min(RowHeight, (Height - TableTop - RowHeight - Gap) / (NumStats + 1));
	const float TableFontSize = FontSize * TableRowHeight / RowHeight;
	// 用实际列宽排版，中文与比例字体无需依赖空格对齐。
	auto DrawRow = [&](int Row, const char *pId, const char *pName, const char *pBytes, const char *pUpdates, const char *pAverage) {
		const float Y = TableTop + Row * TableRowHeight;
		const float aColumnEnds[] = {0.09f, 0.44f, 0.63f, 0.81f, 1.0f};
		const char *apCells[] = {pId, pName, pBytes, pUpdates, pAverage};
		float X = Gap;
		for(size_t Column = 0; Column < std::size(apCells); ++Column)
		{
			const float NextX = Gap + TableWidth * aColumnEnds[Column];
			DrawCell(X, Y, TableFontSize, NextX - X - Gap, apCells[Column]);
			X = NextX;
		}
	};
	DrawRow(0, Localize("Type ID"), Localize("Name"), Localize("Total bytes"), Localize("Updates"), Localize("Bytes per update"));
	for(int i = 0; i < NumStats; ++i)
	{
		const SSnapshotStat &Stat = aStats[i];
		char aId[16], aBytes[32], aUpdates[32], aAverage[32];
		str_format(aId, sizeof(aId), "%d", Stat.m_Id);
		str_format(aBytes, sizeof(aBytes), "%" PRIu64, Stat.m_Bytes);
		str_format(aUpdates, sizeof(aUpdates), "%" PRIu64, Stat.m_Updates);
		str_format(aAverage, sizeof(aAverage), "%" PRIu64, Stat.m_Bytes / Stat.m_Updates);
		DrawRow(i + 1, aId, Stat.m_pName, aBytes, aUpdates, aAverage);
	}
}

void CClient::RenderGraphs()
{
	if(!g_Config.m_ClShowPerf)
		return;

	Graphics()->MapScreen(0, 0, Graphics()->ScreenWidth(), Graphics()->ScreenHeight());
	TextRender()->TextColor(TextRender()->DefaultTextColor());
	GameClient()->RenderQmMonitoringHud();
}

void CClient::Restart()
{
	SetState(IClient::STATE_RESTARTING);
}

void CClient::Quit()
{
	if(!GameClient()->PrepareForShutdown(false))
		SetState(IClient::STATE_QUITTING);
}

bool CClient::ResetSocket(int OnlyConn)
{
	NETADDR BindAddr;
	if(g_Config.m_Bindaddr[0] == '\0')
	{
		mem_zero(&BindAddr, sizeof(BindAddr));
	}
	else if(net_host_lookup(g_Config.m_Bindaddr, &BindAddr, NETTYPE_ALL) != 0)
	{
		log_error("client", "The configured bindaddr '%s' cannot be resolved.", g_Config.m_Bindaddr);
		return false;
	}
	BindAddr.type = NETTYPE_ALL;
	bool Success = true;
	for(int Conn = 0; Conn < NUM_CONNS; ++Conn)
	{
		if(OnlyConn != -1 && OnlyConn != Conn)
			continue;
		char aError[256];
		if(!InitNetworkClientImpl(BindAddr, Conn, aError, sizeof(aError)))
		{
			Success = false;
			log_error("client", "%s", aError);
		}
	}
	return Success;
}

#if defined(CONF_PLATFORM_IOS)
void CClient::RecreateBrokenSockets()
{
	if(std::none_of(std::begin(m_aNetClient), std::end(m_aNetClient), [](const CNetClient &NetClient) { return NetClient.SocketIsBroken(); }))
	{
		return;
	}

	// iOS 在应用挂起期间关闭 UDP socket，恢复后仅在明确检测到 EPIPE 时重建。
	log_info("client", "network sockets were closed by the system, recreating them");

	char aConnectAddress[sizeof(m_aConnectAddressStr)];
	str_copy(aConnectAddress, m_aConnectAddressStr);
	const bool Reconnect = State() != IClient::STATE_OFFLINE && State() < IClient::STATE_QUITTING;
	const bool ReconnectDummy = Reconnect && m_DummyConnected;
	const bool DeactivateDummy = g_Config.m_ClDummy == 0;

	auto QueueDummy = [this, DeactivateDummy]() {
		// 等主连接就绪后再连接分身。
		m_DummyReconnectOnResume = true;
		m_DummyDeactivateOnReconnect = DeactivateDummy;
	};
	if(!RestoreIosSockets(*this, m_aNetClient, Reconnect ? aConnectAddress : nullptr, ReconnectDummy, QueueDummy))
	{
		log_error("client", "network socket recreation failed");
	}
}
#endif

const char *CClient::PlayerName() const
{
	if(g_Config.m_PlayerName[0])
	{
		return g_Config.m_PlayerName;
	}
	if(g_Config.m_SteamName[0])
	{
		return g_Config.m_SteamName;
	}
	return "nameless tee";
}

const char *CClient::DummyName()
{
	if(g_Config.m_ClDummyName[0])
	{
		return g_Config.m_ClDummyName;
	}
	const char *pBase = nullptr;
	if(g_Config.m_PlayerName[0])
	{
		pBase = g_Config.m_PlayerName;
	}
	else if(g_Config.m_SteamName[0])
	{
		pBase = g_Config.m_SteamName;
	}
	if(pBase)
	{
		str_format(m_aAutomaticDummyName, sizeof(m_aAutomaticDummyName), "[D] %s", pBase);
		return m_aAutomaticDummyName;
	}
	return "brainless tee";
}

const char *CClient::ErrorString() const
{
	return m_aNetClient[CONN_MAIN].ErrorString();
}

void CClient::Render()
{
	const QmCrashContext::CPhaseScope Phase(QmCrashContext::EPhase::RENDER);
	if(!QmPerfEnabled())
	{
		if(m_EditorActive)
			m_pEditor->OnRender();
		else
			GameClient()->OnRender();
		RenderDebug();
		RenderGraphs();
		return;
	}

	CPerfTimer RenderTimer;

	if(m_EditorActive)
	{
		CPerfTimer StageTimer;
		m_pEditor->OnRender();
		QmPerfLogStage("perf/render", "editor_onrender", StageTimer.ElapsedMs(), false, this);
	}
	else
	{
		QM_TRACY_ZONE("GameClientRender");
		CPerfTimer StageTimer;
		GameClient()->OnRender();
		QmPerfLogStage("perf/render", "gameclient_onrender", StageTimer.ElapsedMs(), false, this);
	}

	{
		CPerfTimer StageTimer;
		RenderDebug();
		QmPerfLogStage("perf/render", "client_render_debug", StageTimer.ElapsedMs(), false, this);
	}

	{
		CPerfTimer StageTimer;
		RenderGraphs();
		QmPerfLogStage("perf/render", "client_render_graphs", StageTimer.ElapsedMs(), false, this);
	}

	QmPerfLogStage("perf/render", "client_render_total", RenderTimer.ElapsedMs(), false, this);
}

const char *CClient::LoadMap(const char *pName, const char *pFilename, const std::optional<SHA256_DIGEST> &WantedSha256, unsigned WantedCrc)
{
	static char s_aErrorMsg[128];

	PrepareMapLoad();

	const bool PerfEnabled = QmPerfEnabled();
	CPerfTimer MapLoadTimer(PerfEnabled);
	const bool MapLoaded = m_pMap->Load(pFilename, IStorage::TYPE_ALL);
	if(PerfEnabled)
		QmPerfLogStageForce("perf/map", "map_file_parse_validate", MapLoadTimer.ElapsedMs(), this);
	if(!MapLoaded)
	{
		str_format(s_aErrorMsg, sizeof(s_aErrorMsg), "map '%s' not found", pFilename);
		return s_aErrorMsg;
	}

	if(WantedSha256.has_value() && m_pMap->Sha256() != WantedSha256.value())
	{
		char aWanted[SHA256_MAXSTRSIZE];
		char aGot[SHA256_MAXSTRSIZE];
		sha256_str(WantedSha256.value(), aWanted, sizeof(aWanted));
		sha256_str(m_pMap->Sha256(), aGot, sizeof(aWanted));
		str_format(s_aErrorMsg, sizeof(s_aErrorMsg), "map differs from the server. %s != %s", aGot, aWanted);
		m_pConsole->Print(IConsole::OUTPUT_LEVEL_ADDINFO, "client", s_aErrorMsg);
		m_pMap->Unload();
		return s_aErrorMsg;
	}

	// Only check CRC if we don't have the secure SHA256.
	// A local pose fallback has no server-provided CRC. Keep the historical
	// zero sentinel as "no CRC constraint"; network/demo callers always pass
	// a non-zero CRC or a SHA-256 digest.
	if(!WantedSha256.has_value() && WantedCrc != 0 && m_pMap->Crc() != WantedCrc)
	{
		str_format(s_aErrorMsg, sizeof(s_aErrorMsg), "map differs from the server. %08x != %08x", m_pMap->Crc(), WantedCrc);
		m_pConsole->Print(IConsole::OUTPUT_LEVEL_ADDINFO, "client", s_aErrorMsg);
		m_pMap->Unload();
		return s_aErrorMsg;
	}

	char aBuf[256];
	str_format(aBuf, sizeof(aBuf), "loaded map '%s'", pFilename);
	m_pConsole->Print(IConsole::OUTPUT_LEVEL_ADDINFO, "client", aBuf);

	str_copy(m_aCurrentMap, pName);
	str_copy(m_aCurrentMapPath, pFilename);

	return nullptr;
}

void CClient::PrepareMapLoad()
{
	SetState(IClient::STATE_LOADING);
	GameClient()->OnMapLoadStart();
	SetLoadingStateDetail(IClient::ELoadingStateDetail::LOADING_MAP);

	// 加载新地图前停止 demo 录制。
	for(int Recorder = 0; Recorder < RECORDER_MAX; Recorder++)
	{
		DemoRecorder_Stop(Recorder);
	}

	// 加载新地图前卸载当前地图并重置所有快照，因为快照只对旧地图有效。
	m_PoseCurrentSnapshot = -1;
	m_pMap->Unload();
	for(int Conn = 0; Conn < NUM_DUMMIES; ++Conn)
		ResetSnapshotStream(Conn);
	ReclaimDetachedSnapshots();
}

static void FormatMapDownloadFilename(const char *pName, const std::optional<SHA256_DIGEST> &Sha256, int Crc, bool Temp, char *pBuffer, int BufferSize)
{
	char aSha256[SHA256_MAXSTRSIZE];
	const char *pSha256 = nullptr;
	if(Sha256.has_value())
	{
		sha256_str(Sha256.value(), aSha256, sizeof(aSha256));
		pSha256 = aSha256;
	}
	const std::string FileName = QmMapDownloadFileName(pName, pSha256, Crc);
	if(!FileName.empty())
	{
		if(!Temp)
		{
			str_copy(pBuffer, FileName.c_str(), BufferSize);
			return;
		}
		char aTmpSuffix[32];
		IStorage::FormatTmpPath(aTmpSuffix, sizeof(aTmpSuffix), "");
		std::string Base = FileName;
		if(Base.size() > 4 && Base.compare(Base.size() - 4, 4, ".map") == 0)
			Base.resize(Base.size() - 4);
		str_format(pBuffer, BufferSize, "%s%s", Base.c_str(), aTmpSuffix);
		return;
	}

	// 兜底保留旧行为：无效地图名或未知 CRC 时仍按旧格式落盘。
	char aSuffix[32];
	if(Temp)
		IStorage::FormatTmpPath(aSuffix, sizeof(aSuffix), "");
	else
		str_copy(aSuffix, ".map");
	if(Sha256.has_value())
	{
		str_format(pBuffer, BufferSize, "downloadedmaps/%s_%s%s", pName, aSha256, aSuffix);
	}
	else
	{
		str_format(pBuffer, BufferSize, "downloadedmaps/%s_%08x%s", pName, Crc, aSuffix);
	}
}

const char *CClient::LoadMapSearch(const char *pMapName, const std::optional<SHA256_DIGEST> &WantedSha256, int WantedCrc)
{
	char aBuf[512];
	char aWanted[SHA256_MAXSTRSIZE + 16];
	aWanted[0] = 0;
	if(WantedSha256.has_value())
	{
		char aWantedSha256[SHA256_MAXSTRSIZE];
		sha256_str(WantedSha256.value(), aWantedSha256, sizeof(aWantedSha256));
		str_format(aWanted, sizeof(aWanted), "sha256=%s ", aWantedSha256);
	}
	str_format(aBuf, sizeof(aBuf), "loading map, map=%s wanted %scrc=%08x", pMapName, aWanted, WantedCrc);
	m_pConsole->Print(IConsole::OUTPUT_LEVEL_ADDINFO, "client", aBuf);

	// try the normal maps folder
	str_format(aBuf, sizeof(aBuf), "maps/%s.map", pMapName);
	const char *pError = LoadMap(pMapName, aBuf, WantedSha256, WantedCrc);
	if(!pError)
		return nullptr;

	// try the downloaded maps
	FormatMapDownloadFilename(pMapName, WantedSha256, WantedCrc, false, aBuf, sizeof(aBuf));
	pError = LoadMap(pMapName, aBuf, WantedSha256, WantedCrc);
	if(!pError)
		return nullptr;

	// backward compatibility with old names
	if(WantedSha256.has_value())
	{
		FormatMapDownloadFilename(pMapName, std::nullopt, WantedCrc, false, aBuf, sizeof(aBuf));
		pError = LoadMap(pMapName, aBuf, WantedSha256, WantedCrc);
		if(!pError)
			return nullptr;
	}

	// search for the map within subfolders
	char aFilename[IO_MAX_PATH_LENGTH];
	str_format(aFilename, sizeof(aFilename), "%s.map", pMapName);
	if(Storage()->FindFile(aFilename, "maps", IStorage::TYPE_ALL, aBuf, sizeof(aBuf)))
	{
		pError = LoadMap(pMapName, aBuf, WantedSha256, WantedCrc);
		if(!pError)
			return nullptr;
	}

	static char s_aErrorMsg[256];
	str_format(s_aErrorMsg, sizeof(s_aErrorMsg), "Could not find map '%s'", pMapName);
	return s_aErrorMsg;
}

void CClient::StartMapLoad(std::vector<std::string> vPaths, const std::optional<SHA256_DIGEST> &WantedSha256, unsigned WantedCrc, EMapLoadSource Source, const char *pSearchMap, const char *pDownloadTemp)
{
	try
	{
		m_pMapLoadJob = std::make_shared<CMapLoadJob>(Storage(), std::move(vPaths), WantedSha256, WantedCrc, pSearchMap, pDownloadTemp,
			Sound() && Sound()->IsSoundEnabled());
	}
	catch(const std::bad_alloc &)
	{
		DisconnectWithReason("could not allocate map loading job");
		return;
	}
	m_MapLoadSource = Source;
	if(QmPerfEnabled())
	{
		char aPayload[160];
		str_format(aPayload, sizeof(aPayload), "event=map_parse_worker_start from_download=%d", (int)(Source != EMapLoadSource::LOCAL));
		QmPerfLogPayloadForce("perf/map", aPayload, this);
	}
	if(!Engine()->TryAddJob(m_pMapLoadJob))
	{
		m_pMapLoadJob.reset();
		DisconnectWithReason("map loading worker is unavailable");
		return;
	}
	PollMapLoad();
}

void CClient::StartMapSearch(const char *pMapName, const std::optional<SHA256_DIGEST> &WantedSha256, unsigned WantedCrc)
{
	char aDescription[SHA256_MAXSTRSIZE + 48];
	if(WantedSha256.has_value())
	{
		char aSha256[SHA256_MAXSTRSIZE];
		sha256_str(WantedSha256.value(), aSha256, sizeof(aSha256));
		str_format(aDescription, sizeof(aDescription), "sha256=%s ", aSha256);
	}
	else
	{
		aDescription[0] = '\0';
	}
	char aLoadingMessage[512];
	str_format(aLoadingMessage, sizeof(aLoadingMessage), "loading map, map=%s wanted %scrc=%08x", pMapName, aDescription, WantedCrc);
	m_pConsole->Print(IConsole::OUTPUT_LEVEL_ADDINFO, "client", aLoadingMessage);

	std::vector<std::string> vPaths;
	try
	{
		char aPath[IO_MAX_PATH_LENGTH];
		str_format(aPath, sizeof(aPath), "maps/%s.map", pMapName);
		vPaths.emplace_back(aPath);
		FormatMapDownloadFilename(pMapName, WantedSha256, WantedCrc, false, aPath, sizeof(aPath));
		vPaths.emplace_back(aPath);
		if(WantedSha256.has_value())
		{
			FormatMapDownloadFilename(pMapName, std::nullopt, WantedCrc, false, aPath, sizeof(aPath));
			vPaths.emplace_back(aPath);
		}
	}
	catch(const std::bad_alloc &)
	{
		DisconnectWithReason("could not prepare map search");
		return;
	}

	PrepareMapLoad();
	StartMapLoad(std::move(vPaths), WantedSha256, WantedCrc, EMapLoadSource::LOCAL, pMapName);
}

void CClient::StartMapDownload(const char *pMapUrl, int MapSize)
{
	FormatMapDownloadFilename(m_aMapdownloadName, m_MapdownloadSha256, m_MapdownloadCrc, false, m_aMapdownloadFilename, sizeof(m_aMapdownloadFilename));
	FormatMapDownloadFilename(m_aMapdownloadName, m_MapdownloadSha256, m_MapdownloadCrc, true, m_aMapdownloadFilenameTemp, sizeof(m_aMapdownloadFilenameTemp));
	m_MapdownloadTotalsize = MapSize;

	char aBuf[256];
	str_format(aBuf, sizeof(aBuf), "starting to download map to '%s'", m_aMapdownloadFilenameTemp);
	m_pConsole->Print(IConsole::OUTPUT_LEVEL_ADDINFO, "client/network", aBuf);

	if(m_MapdownloadSha256.has_value())
	{
		const bool UseConfigUrl = str_comp(g_Config.m_ClMapDownloadUrl, "https://maps.ddnet.org") != 0 || m_aMapDownloadUrl[0] == '\0';
		char aSha256[SHA256_MAXSTRSIZE];
		sha256_str(m_MapdownloadSha256.value(), aSha256, sizeof(aSha256));
		SQmMapDownloadRequest Request;
		Request.m_pMapName = m_aMapdownloadName;
		Request.m_pSha256Hex = aSha256;
		Request.m_Crc = m_MapdownloadCrc;
		Request.m_pServerUrl = pMapUrl;
		Request.m_pBaseUrl = UseConfigUrl ? g_Config.m_ClMapDownloadUrl : m_aMapDownloadUrl;
		SQmMapDownloadPlan Plan;
		if(!QmBuildMapDownloadPlan(Request, &Plan) || Plan.m_Url.empty())
		{
			log_error("client/network", "failed to resolve map download URL for '%s'", m_aMapdownloadName);
			SendMapRequest();
			return;
		}
		str_copy(m_aMapdownloadFilename, Plan.m_FileName.c_str(), sizeof(m_aMapdownloadFilename));
		m_pMapdownloadTask = HttpGetFile(Plan.m_Url.c_str(), Storage(), m_aMapdownloadFilenameTemp, IStorage::TYPE_SAVE);
		m_pMapdownloadTask->Timeout(CTimeout{g_Config.m_ClMapDownloadConnectTimeoutMs, 0, g_Config.m_ClMapDownloadLowSpeedLimit, g_Config.m_ClMapDownloadLowSpeedTime});
		m_pMapdownloadTask->MaxResponseSize(MapSize);
		m_pMapdownloadTask->ExpectSha256(m_MapdownloadSha256.value());
		Http()->Run(m_pMapdownloadTask);
	}
	else
	{
		SendMapRequest();
	}
}

void CClient::PollMapLoad()
{
	const std::shared_ptr<CMapLoadJob> pJob = m_pMapLoadJob;
	if(!pJob || (pJob->State() != IJob::STATE_DONE && pJob->State() != IJob::STATE_FAILED))
		return;
	m_pMapLoadJob.reset();

	if(QmPerfEnabled())
	{
		QmPerfLogStageForce("perf/map", "map_file_parse_validate", pJob->ElapsedMs(), this);
		char aPayload[192];
		str_format(aPayload, sizeof(aPayload), "event=map_parse_worker_complete success=%d from_download=%d duration_ms=%.3f", (int)(pJob->State() == IJob::STATE_DONE && pJob->Success()), (int)(m_MapLoadSource != EMapLoadSource::LOCAL), pJob->ElapsedMs());
		QmPerfLogPayloadForce("perf/map", aPayload, this);
	}

	const bool Loaded = pJob->State() == IJob::STATE_DONE && pJob->Success();
	if(!Loaded)
	{
		if(m_MapLoadSource == EMapLoadSource::LOCAL)
		{
			StartMapDownload(m_aMapServerUrl[0] ? m_aMapServerUrl : nullptr, m_MapdownloadTotalsize);
		}
		else if(m_MapLoadSource == EMapLoadSource::HTTP)
		{
			ResetMapDownload(false);
			SendMapRequest();
		}
		else if(pJob->DownloadPublishFailed())
			ReportMapDownloadSaveFailure(map_download::ESaveError::PUBLISH);
		else
		{
			char aError[256];
			str_format(aError, sizeof(aError), "could not load downloaded map%s%s", pJob->Error().empty() ? "" : ": ", pJob->Error().c_str());
			DisconnectWithReason(aError);
		}
		return;
	}

	GameClient()->SetPreparedMapPhysics(pJob->AdoptInto(*static_cast<CMap *>(m_pMap)));
	str_copy(m_aCurrentMap, m_aMapdownloadName);
	str_copy(m_aCurrentMapPath, pJob->LoadedPath().c_str());
	char aBuf[256];
	str_format(aBuf, sizeof(aBuf), "loaded map '%s'", pJob->LoadedPath().c_str());
	m_pConsole->Print(IConsole::OUTPUT_LEVEL_ADDINFO, "client", aBuf);
	m_pConsole->Print(IConsole::OUTPUT_LEVEL_ADDINFO, "client/network", "loading done");
	if(m_MapLoadSource != EMapLoadSource::LOCAL)
		ResetMapDownload(true);
	SetLoadingStateDetail(IClient::ELoadingStateDetail::SENDING_READY);
	SendReady(CONN_MAIN);
}

void CClient::ProcessConnlessPacket(CNetChunk *pPacket, const SNetConnlessTiming &Timing)
{
	// server info
	if(pPacket->m_DataSize >= (int)sizeof(SERVERBROWSE_INFO))
	{
		int Type = -1;
		if(mem_comp(pPacket->m_pData, SERVERBROWSE_INFO, sizeof(SERVERBROWSE_INFO)) == 0)
			Type = SERVERINFO_VANILLA;
		else if(mem_comp(pPacket->m_pData, SERVERBROWSE_INFO_EXTENDED, sizeof(SERVERBROWSE_INFO_EXTENDED)) == 0)
			Type = SERVERINFO_EXTENDED;
		else if(mem_comp(pPacket->m_pData, SERVERBROWSE_INFO_EXTENDED_MORE, sizeof(SERVERBROWSE_INFO_EXTENDED_MORE)) == 0)
			Type = SERVERINFO_EXTENDED_MORE;

		if(Type != -1)
		{
			void *pData = (unsigned char *)pPacket->m_pData + sizeof(SERVERBROWSE_INFO);
			int DataSize = pPacket->m_DataSize - sizeof(SERVERBROWSE_INFO);
			ProcessServerInfo(Type, &pPacket->m_Address, pData, DataSize, Timing);
		}
	}
}

static int SavedServerInfoType(int Type)
{
	if(Type == SERVERINFO_EXTENDED_MORE)
		return SERVERINFO_EXTENDED;

	return Type;
}

void CClient::ProcessServerInfo(int RawType, NETADDR *pFrom, const void *pData, int DataSize, const SNetConnlessTiming &Timing)
try
{
	CServerBrowser::CServerEntry *pEntry = m_ServerBrowser.Find(*pFrom);

	CServerInfo Info = {0};
	int SavedType = SavedServerInfoType(RawType);
	if(SavedType == SERVERINFO_EXTENDED && pEntry && pEntry->m_GotInfo && SavedType == pEntry->m_Info.m_Type)
	{
		Info = pEntry->m_Info;
	}
	else
	{
		Info.m_NumAddresses = 1;
		Info.m_aAddresses[0] = *pFrom;
	}

	Info.m_Type = SavedType;

	net_addr_str(pFrom, Info.m_aAddress, sizeof(Info.m_aAddress), true);

	CUnpacker Up;
	Up.Reset(pData, DataSize);

#define GET_STRING(array) str_copy(array, Up.GetString(CUnpacker::SANITIZE_CC | CUnpacker::SKIP_START_WHITESPACES))
#define GET_INT(integer) (integer) = str_toint(Up.GetString())

	int Token;
	int PacketNo = 0; // Only used if SavedType == SERVERINFO_EXTENDED

	GET_INT(Token);
	if(RawType != SERVERINFO_EXTENDED_MORE)
	{
		GET_STRING(Info.m_aVersion);
		GET_STRING(Info.m_aName);
		GET_STRING(Info.m_aMap);

		if(SavedType == SERVERINFO_EXTENDED)
		{
			GET_INT(Info.m_MapCrc);
			GET_INT(Info.m_MapSize);
		}

		GET_STRING(Info.m_aGameType);
		GET_INT(Info.m_Flags);
		GET_INT(Info.m_NumPlayers);
		GET_INT(Info.m_MaxPlayers);
		GET_INT(Info.m_NumClients);
		GET_INT(Info.m_MaxClients);

		// don't add invalid info to the server browser list
		if(Info.m_NumClients < 0 || Info.m_MaxClients < 0 ||
			Info.m_NumPlayers < 0 || Info.m_MaxPlayers < 0 ||
			Info.m_NumPlayers > Info.m_NumClients || Info.m_MaxPlayers > Info.m_MaxClients)
		{
			return;
		}

		m_ServerBrowser.UpdateServerCommunity(&Info);
		m_ServerBrowser.UpdateServerRank(&Info);

		switch(SavedType)
		{
		case SERVERINFO_VANILLA:
			if(Info.m_MaxPlayers > VANILLA_MAX_CLIENTS ||
				Info.m_MaxClients > VANILLA_MAX_CLIENTS)
			{
				return;
			}
			break;
		case SERVERINFO_64_LEGACY:
			if(Info.m_MaxPlayers > MAX_CLIENTS ||
				Info.m_MaxClients > MAX_CLIENTS)
			{
				return;
			}
			break;
		case SERVERINFO_EXTENDED:
			if(Info.m_NumPlayers > Info.m_NumClients)
				return;
			break;
		default:
			dbg_assert_failed("unknown serverinfo type");
		}

		if(SavedType == SERVERINFO_EXTENDED)
			PacketNo = 0;
	}
	else
	{
		GET_INT(PacketNo);
		// 0 needs to be excluded because that's reserved for the main packet.
		if(PacketNo <= 0 || PacketNo >= 64)
			return;
	}

	bool DuplicatedPacket = false;
	if(SavedType == SERVERINFO_EXTENDED)
	{
		Up.GetString(); // extra info, reserved

		uint64_t Flag = (uint64_t)1 << PacketNo;
		DuplicatedPacket = Info.m_ReceivedPackets & Flag;
		Info.m_ReceivedPackets |= Flag;
	}

	const int ClientLimit = SavedType == SERVERINFO_64_LEGACY ? LEGACY_MAX_CLIENTS : MAX_CLIENTS;
	for(int i = 0; i < ClientLimit && (int)Info.m_vClients.size() < MAX_CLIENTS && !Up.Error(); i++)
	{
		CServerInfo::CClient Client = {};
		const auto ReadResult = server_info::ReadClient(Up, SavedType == SERVERINFO_EXTENDED, Client);
		if(ReadResult == server_info::EClientReadResult::INVALID)
			return;
		if(ReadResult == server_info::EClientReadResult::END)
			break;
		if(!Up.Error())
		{
			if(SavedType == SERVERINFO_64_LEGACY)
			{
				uint64_t Flag = (uint64_t)1 << i;
				if(!(Info.m_ReceivedPackets & Flag))
				{
					Info.m_ReceivedPackets |= Flag;
					Info.m_vClients.push_back(Client);
				}
			}
			else
			{
				Info.m_vClients.push_back(Client);
			}
		}
	}

	str_clean_whitespaces(Info.m_aName);

	if(!Up.Error())
	{
		if(!DuplicatedPacket && (!pEntry || !pEntry->m_GotInfo || SavedType >= pEntry->m_Info.m_Type))
		{
			m_ServerBrowser.OnServerInfoUpdate(*pFrom, Token, &Info, &Timing);
		}

		// Player info is irrelevant for the client (while connected),
		// it gets its info from elsewhere.
		//
		// SERVERINFO_EXTENDED_MORE doesn't carry any server
		// information, so just skip it.
		const NETADDR *pServerAddr = ServerAddress();
		if(m_aNetClient[CONN_MAIN].State() == NETSTATE_ONLINE &&
			pServerAddr != nullptr &&
			net_addr_comp(pServerAddr, pFrom) == 0 &&
			RawType != SERVERINFO_EXTENDED_MORE)
		{
			// Only accept server info that has a type that is
			// newer or equal to something the server already sent
			// us.
			if(SavedType >= m_CurrentServerInfo.m_Type &&
				m_pMap->IsLoaded())
			{
				SetCurrentServerInfo(Info);
				Discord()->UpdateServerInfo(m_CurrentServerInfo);
			}

			bool ValidPong = false;
			if(!m_ServerCapabilities.m_PingEx && m_CurrentServerCurrentPingTime >= 0 && SavedType >= m_CurrentServerPingInfoType)
			{
				if(RawType == SERVERINFO_VANILLA)
				{
					ValidPong = Token == m_CurrentServerPingBasicToken;
				}
				else if(RawType == SERVERINFO_EXTENDED)
				{
					ValidPong = Token == m_CurrentServerPingToken;
				}
			}
			const int LatencyMs = ValidPong ? Timing.LatencyMs(m_CurrentServerCurrentPingTime) : -1;
			if(LatencyMs >= 0)
			{
				m_ServerBrowser.SetCurrentServerPing(*pServerAddr, LatencyMs);
				m_CurrentServerInfo.m_Latency = LatencyMs;
				m_CurrentServerPingInfoType = SavedType;
				m_CurrentServerCurrentPingTime = -1;

				char aBuf[64];
				str_format(aBuf, sizeof(aBuf), "got pong from current server, latency=%dms", LatencyMs);
				m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", aBuf);
			}
		}
	}

#undef GET_STRING
#undef GET_INT
}
catch(...)
{
	// 候选/列表准备或通知异常不逸出收包循环；已完成发布不自动回滚或重放。
	log_warn("client", "Failed to process server info packet");
}

static CServerCapabilities GetServerCapabilities(int Version, int Flags, bool Sixup)
{
	CServerCapabilities Result;
	bool DDNet = false;
	if(Version >= 1)
	{
		DDNet = Flags & SERVERCAPFLAG_DDNET;
	}
	Result.m_ChatTimeoutCode = DDNet;
	Result.m_AnyPlayerFlag = !Sixup;
	Result.m_PingEx = false;
	Result.m_AllowDummy = true;
	Result.m_SyncWeaponInput = true;
	if(Version >= 1)
	{
		Result.m_ChatTimeoutCode = Flags & SERVERCAPFLAG_CHATTIMEOUTCODE;
	}
	if(Version >= 2)
	{
		Result.m_AnyPlayerFlag = Flags & SERVERCAPFLAG_ANYPLAYERFLAG;
	}
	if(Version >= 3)
	{
		Result.m_PingEx = Flags & SERVERCAPFLAG_PINGEX;
	}
	if(Version >= 4)
	{
		Result.m_AllowDummy = Flags & SERVERCAPFLAG_ALLOWDUMMY;
	}
	if(Version >= 5)
	{
		Result.m_SyncWeaponInput = true;
	}
	return Result;
}

void CClient::ProcessServerPacket(CNetChunk *pPacket, int Conn, bool Dummy)
{
	if(Conn < 0 || Conn >= NUM_DUMMIES)
		return;

	// 翻译和游戏回调可能重入收包，先取得原数据报独立的时间戳。
	const int64_t ReceivedAt = m_aNetClient[Conn].ReceivedAt();
	CUnpacker Unpacker;
	Unpacker.Reset(pPacket->m_pData, pPacket->m_DataSize);
	CMsgPacker Packer(NETMSG_EX, true);

	// unpack msgid and system flag
	int Msg;
	bool Sys;

	int Result = UnpackMessageId(&Msg, &Sys, &Unpacker, &Packer);
	if(Result == UNPACKMESSAGE_ERROR)
	{
		return;
	}
	else if(Result == UNPACKMESSAGE_ANSWER)
	{
		SendMsg(Conn, &Packer, MSGFLAG_VITAL);
	}

	// allocates the memory for the translated data
	CPacker Packer6;
	if(IsSixup())
	{
		bool IsExMsg = false;
		int Success = !TranslateSysMsg(&Msg, Sys, &Unpacker, &Packer6, pPacket, &IsExMsg);
		if(Msg < 0)
			return;
		if(Success && !IsExMsg)
		{
			Unpacker.Reset(Packer6.Data(), Packer6.Size());
		}
	}

	if(Sys)
	{
		// system message
		if(Conn == CONN_MAIN && (pPacket->m_Flags & NET_CHUNKFLAG_VITAL) != 0 && Msg == NETMSG_MAP_DETAILS)
		{
			const char *pMap = Unpacker.GetString(CUnpacker::SANITIZE_CC | CUnpacker::SKIP_START_WHITESPACES);
			SHA256_DIGEST *pMapSha256 = (SHA256_DIGEST *)Unpacker.GetRaw(sizeof(*pMapSha256));
			int MapCrc = Unpacker.GetInt();
			int MapSize = Unpacker.GetInt();
			if(Unpacker.Error())
			{
				return;
			}

			const char *pMapUrl = Unpacker.GetString(CUnpacker::SANITIZE_CC);
			if(Unpacker.Error())
			{
				pMapUrl = "";
			}

			CMapDetails MapDetails;
			str_copy(MapDetails.m_aName, pMap);
			MapDetails.m_Size = MapSize;
			MapDetails.m_Crc = MapCrc;
			MapDetails.m_Sha256 = *pMapSha256;
			str_copy(MapDetails.m_aUrl, pMapUrl);
			m_MapDetails = MapDetails;
		}
		else if(Conn == CONN_MAIN && (pPacket->m_Flags & NET_CHUNKFLAG_VITAL) != 0 && Msg == NETMSG_CAPABILITIES)
		{
			if(!m_CanReceiveServerCapabilities)
			{
				return;
			}
			int Version = Unpacker.GetInt();
			int Flags = Unpacker.GetInt();
			if(Unpacker.Error() || Version <= 0)
			{
				return;
			}
			m_ServerCapabilities = GetServerCapabilities(Version, Flags, IsSixup());
			m_CanReceiveServerCapabilities = false;
			m_ServerSentCapabilities = true;
		}
		else if(Conn == CONN_MAIN && (pPacket->m_Flags & NET_CHUNKFLAG_VITAL) != 0 && Msg == NETMSG_CLIENT_BRANDS)
		{
			GameClient()->OnClientBrandsMessage(&Unpacker);
		}
		else if(Conn == CONN_MAIN && (pPacket->m_Flags & NET_CHUNKFLAG_VITAL) != 0 && Msg == NETMSG_MAP_CHANGE)
		{
			if(m_CanReceiveServerCapabilities)
			{
				m_ServerCapabilities = GetServerCapabilities(0, 0, IsSixup());
				m_CanReceiveServerCapabilities = false;
			}
			std::optional<CMapDetails> MapDetails = std::nullopt;
			std::swap(MapDetails, m_MapDetails);

			const char *pMap = Unpacker.GetString(CUnpacker::SANITIZE_CC | CUnpacker::SKIP_START_WHITESPACES);
			int MapCrc = Unpacker.GetInt();
			int MapSize = Unpacker.GetInt();
			if(Unpacker.Error())
			{
				return;
			}
			if(MapSize < 0 || MapSize > 1024 * 1024 * 1024) // 1 GiB
			{
				DisconnectWithReason("invalid map size");
				return;
			}

			if(!str_valid_filename(pMap))
			{
				DisconnectWithReason("map name is not a valid filename");
				return;
			}

			if(m_DummyConnected && !m_DummyReconnectOnReload)
			{
				DummyDisconnect(nullptr);
			}

			if(m_pMapLoadJob)
				m_pMapLoadJob->Abort();
			m_pMapLoadJob.reset();
			ResetMapDownload(true);

			std::optional<SHA256_DIGEST> MapSha256;
			const char *pMapUrl = nullptr;
			if(MapDetails.has_value() &&
				str_comp(MapDetails->m_aName, pMap) == 0 &&
				MapDetails->m_Size == MapSize &&
				MapDetails->m_Crc == MapCrc)
			{
				MapSha256 = MapDetails->m_Sha256;
				pMapUrl = MapDetails->m_aUrl[0] ? MapDetails->m_aUrl : nullptr;
			}

			str_copy(m_aMapdownloadName, pMap);
			str_copy(m_aMapServerUrl, pMapUrl ? pMapUrl : "");
			m_MapdownloadSha256 = MapSha256;
			m_MapdownloadCrc = MapCrc;
			m_MapdownloadTotalsize = MapSize;
			StartMapSearch(pMap, MapSha256, MapCrc);
		}
		else if(Conn == CONN_MAIN && Msg == NETMSG_MAP_DATA)
		{
			if(!m_pMapDownloadWriter || !m_pMapDownloadWriter->Accepting())
			{
				return;
			}
			int Last = -1;
			int MapCRC = -1;
			int Chunk = -1;
			int Size = -1;

			if(IsSixup())
			{
				if(m_TranslationContext.m_MapdownloadTotalsize <= 0 ||
					m_TranslationContext.m_MapDownloadChunkSize <= 0 ||
					m_TranslationContext.m_MapDownloadChunksPerRequest <= 0)
				{
					return;
				}
				MapCRC = m_MapdownloadCrc;
				Chunk = m_MapdownloadChunk;
				Size = std::min(m_TranslationContext.m_MapDownloadChunkSize, m_TranslationContext.m_MapdownloadTotalsize - m_MapdownloadAmount);
			}
			else
			{
				Last = Unpacker.GetInt();
				MapCRC = Unpacker.GetInt();
				Chunk = Unpacker.GetInt();
				Size = Unpacker.GetInt();
			}

			if(Unpacker.Error() || Size <= 0 || MapCRC != m_MapdownloadCrc || Chunk != m_MapdownloadChunk)
			{
				return;
			}
			if(!map_download::CanAppend(m_MapdownloadAmount, Size, m_MapdownloadTotalsize))
			{
				DisconnectWithReason("invalid map size");
				return;
			}
			const unsigned char *pData = Unpacker.GetRaw(Size);
			if(Unpacker.Error())
				return;

			if(!m_pMapDownloadWriter->Append(pData, static_cast<unsigned>(Size)))
			{
				// 检查接收状态后写入线程可能刚好失败，优先报告它发布的原因。
				if(m_pMapDownloadWriter->Done())
					PollMapDownloadWriter();
				else
					ReportMapDownloadSaveFailure(map_download::ESaveError::JOB);
				return;
			}

			m_MapdownloadAmount += Size;

			if(IsSixup())
				Last = m_MapdownloadAmount == m_TranslationContext.m_MapdownloadTotalsize;

			if(Last)
				m_pMapDownloadWriter->Complete();
			else
			{
				// request new chunk
				m_MapdownloadChunk++;

				const bool Requested = map_download::ContinueRequest(IsSixup(), m_MapdownloadChunk,
					m_TranslationContext.m_MapDownloadChunksPerRequest, [this](CMsgPacker &MsgP) {
						SendMsg(CONN_MAIN, &MsgP, MSGFLAG_VITAL | MSGFLAG_FLUSH);
					});

				if(Requested && g_Config.m_Debug)
				{
					char aBuf[256];
					str_format(aBuf, sizeof(aBuf), "requested chunk %d", m_MapdownloadChunk);
					m_pConsole->Print(IConsole::OUTPUT_LEVEL_DEBUG, "client/network", aBuf);
				}
			}
		}
		else if(Conn == CONN_MAIN && (pPacket->m_Flags & NET_CHUNKFLAG_VITAL) != 0 && Msg == NETMSG_MAP_RELOAD)
		{
			if(m_DummyConnected)
			{
				m_DummyReconnectOnReload = true;
				m_DummyDeactivateOnReconnect = g_Config.m_ClDummy == 0;
				g_Config.m_ClDummy = 0;
			}
			else
			{
				m_DummyDeactivateOnReconnect = false;
			}
		}
		else if(Conn == CONN_MAIN && (pPacket->m_Flags & NET_CHUNKFLAG_VITAL) != 0 && Msg == NETMSG_CON_READY)
		{
			if(!m_pMap->IsLoaded())
			{
				return;
			}
			GameClient()->OnConnected();
			if(GameClient()->ConnectionResourcePreparationFailed())
			{
				DisconnectWithReason(gs_aMapResourcePreparationError);
				return;
			}
		}
		else if(Conn == CONN_DUMMY && Msg == NETMSG_CON_READY)
		{
			m_DummyConnected = true;
			m_DummyConnecting = false;
			g_Config.m_ClDummy = 1;
			Rcon("crashmeplx");
			if(m_aRconAuthed[0] && !m_aRconAuthed[1])
				RconAuth(m_aRconUsername, m_aRconPassword);
		}
		else if(Msg == NETMSG_PING)
		{
			CMsgPacker MsgP(NETMSG_PING_REPLY, true);
			int Vital = (pPacket->m_Flags & NET_CHUNKFLAG_VITAL) != 0 ? MSGFLAG_VITAL : 0;
			SendMsg(Conn, &MsgP, MSGFLAG_FLUSH | Vital);
		}
		else if(Msg == NETMSG_PINGEX)
		{
			CUuid *pId = (CUuid *)Unpacker.GetRaw(sizeof(*pId));
			if(Unpacker.Error())
			{
				return;
			}
			CMsgPacker MsgP(NETMSG_PONGEX, true);
			MsgP.AddRaw(pId, sizeof(*pId));
			int Vital = (pPacket->m_Flags & NET_CHUNKFLAG_VITAL) != 0 ? MSGFLAG_VITAL : 0;
			SendMsg(Conn, &MsgP, MSGFLAG_FLUSH | Vital);
		}
		else if(Conn < NUM_DUMMIES && Msg == NETMSG_PONGEX)
		{
			CUuid *pId = (CUuid *)Unpacker.GetRaw(sizeof(*pId));
			if(Unpacker.Error())
			{
				return;
			}
			if(Conn == CONN_MAIN && m_LinkProbeTracker.Confirm(*pId))
				return;
			const int64_t Now = time_get();
			m_aGamePingProbes[Conn].HandlePong(*pId, ReceivedAt, time_freq(), Now);
			if(Conn == CONN_MAIN && m_ServerCapabilities.m_PingEx && m_CurrentServerCurrentPingTime >= 0 &&
				ReceivedAt >= m_CurrentServerCurrentPingTime && *pId == m_CurrentServerPingUuid)
			{
				int LatencyMs = (ReceivedAt - m_CurrentServerCurrentPingTime) * 1000 / time_freq();
				const NETADDR *pServerAddr = ServerAddress();
				if(pServerAddr)
					m_ServerBrowser.SetCurrentServerPing(*pServerAddr, LatencyMs);
				m_CurrentServerInfo.m_Latency = LatencyMs;
				m_CurrentServerCurrentPingTime = -1;

				char aBuf[64];
				str_format(aBuf, sizeof(aBuf), "got pong from current server, latency=%dms", LatencyMs);
				m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", aBuf);
			}
		}
		else if(Msg == NETMSG_CHECKSUM_REQUEST)
		{
			CUuid *pUuid = (CUuid *)Unpacker.GetRaw(sizeof(*pUuid));
			if(Unpacker.Error())
			{
				return;
			}
			int ResultCheck = HandleChecksum(Conn, *pUuid, &Unpacker);
			if(ResultCheck)
			{
				CMsgPacker MsgP(NETMSG_CHECKSUM_ERROR, true);
				MsgP.AddRaw(pUuid, sizeof(*pUuid));
				MsgP.AddInt(ResultCheck);
				SendMsg(Conn, &MsgP, MSGFLAG_VITAL);
			}
		}
		else if(Msg == NETMSG_TATER_CHECKSUM_REQUEST)
		{
#ifndef TCLIENT_CHECKSUM_SALT
// salt@sjrc6.github.io: 26e65800-d8d9-3e8f-8d53-acdd1461f0a9
#define TCLIENT_CHECKSUM_SALT \
	{ \
		{ \
			0x26, 0xe6, 0x58, 0x00, 0xd8, 0xd9, 0x3e, 0x8f, \
				0x8d, 0x53, 0xac, 0xdd, 0x14, 0x61, 0xf0, 0xa9, \
		} \
	}
#endif
			CUuid *pUuid = (CUuid *)Unpacker.GetRaw(sizeof(*pUuid));
			if(Unpacker.Error())
			{
				return;
			}
			SHA256_CTX Sha256Ctxt;
			sha256_init(&Sha256Ctxt);
			CUuid Salt = TCLIENT_CHECKSUM_SALT;
			sha256_update(&Sha256Ctxt, &Salt, sizeof(Salt));
			sha256_update(&Sha256Ctxt, pUuid, sizeof(*pUuid));
			SHA256_DIGEST Sha256 = sha256_finish(&Sha256Ctxt);

			CMsgPacker CSMsg(NETMSG_TATER_CHECKSUM_RESPONSE, true);
			CSMsg.AddRaw(pUuid, sizeof(*pUuid));
			CSMsg.AddRaw(&Sha256, sizeof(Sha256));
			SendMsg(Conn, &CSMsg, MSGFLAG_VITAL);
		}
		else if(Msg == NETMSG_RECONNECT)
		{
			if(Conn == CONN_MAIN)
			{
				ConnectInternal(m_aConnectAddressStr);
			}
			else
			{
				DummyDisconnect("reconnect");
				// Reset dummy connect time to allow immediate reconnect
				m_LastDummyConnectTime = 0.0f;
				DummyConnect();
			}
		}
		else if(Msg == NETMSG_REDIRECT)
		{
			int RedirectPort = Unpacker.GetInt();
			if(Unpacker.Error())
			{
				return;
			}
			if(Conn == CONN_MAIN)
			{
				const NETADDR *pServerAddr = ServerAddress();
				if(!pServerAddr)
					return;
				NETADDR ServerAddr = *pServerAddr;
				ServerAddr.port = RedirectPort;
				char aAddr[NETADDR_MAXSTRSIZE];
				net_addr_str(&ServerAddr, aAddr, sizeof(aAddr), true);
				ConnectInternal(aAddr);
			}
			else
			{
				DummyDisconnect("redirect");
				const NETADDR *pServerAddr = ServerAddress();
				if(!pServerAddr || pServerAddr->port != RedirectPort)
				{
					// Only allow redirecting to the same port to reconnect. The dummy
					// should not be connected to a different server than the main, as
					// the client assumes that main and dummy use the same map.
					return;
				}
				// Reset dummy connect time to allow immediate reconnect
				m_LastDummyConnectTime = 0.0f;
				DummyConnect();
			}
		}
		else if(Conn == CONN_MAIN && (pPacket->m_Flags & NET_CHUNKFLAG_VITAL) != 0 && Msg == NETMSG_RCON_CMD_ADD)
		{
			const char *pName = Unpacker.GetString(CUnpacker::SANITIZE_CC);
			const char *pHelp = Unpacker.GetString(CUnpacker::SANITIZE_CC);
			const char *pParams = Unpacker.GetString(CUnpacker::SANITIZE_CC);
			if(!Unpacker.Error())
			{
				m_pConsole->RegisterTemp(pName, pParams, CFGFLAG_SERVER, pHelp);
				GameClient()->ForceUpdateConsoleRemoteCompletionSuggestions();
			}
			m_GotRconCommands++;
		}
		else if(Conn == CONN_MAIN && (pPacket->m_Flags & NET_CHUNKFLAG_VITAL) != 0 && Msg == NETMSG_RCON_CMD_REM)
		{
			const char *pName = Unpacker.GetString(CUnpacker::SANITIZE_CC);
			if(!Unpacker.Error())
			{
				m_pConsole->DeregisterTemp(pName);
				GameClient()->ForceUpdateConsoleRemoteCompletionSuggestions();
			}
		}
		else if((pPacket->m_Flags & NET_CHUNKFLAG_VITAL) != 0 && Msg == NETMSG_RCON_AUTH_STATUS)
		{
			int ResultInt = Unpacker.GetInt();
			if(!Unpacker.Error())
			{
				m_aRconAuthed[Conn] = ResultInt;

				if(m_aRconAuthed[Conn])
					RconAuth(m_aRconUsername, m_aRconPassword, g_Config.m_ClDummy ^ 1);
			}
			if(Conn == CONN_MAIN)
			{
				int Old = m_UseTempRconCommands;
				m_UseTempRconCommands = Unpacker.GetInt();
				if(Unpacker.Error())
				{
					m_UseTempRconCommands = 0;
				}
				if(Old != 0 && m_UseTempRconCommands == 0)
				{
					m_pConsole->DeregisterTempAll();
					m_ExpectedRconCommands = -1;
					m_vMaplistEntries.clear();
					GameClient()->ForceUpdateConsoleRemoteCompletionSuggestions();
					m_ExpectedMaplistEntries = -1;
				}
			}
		}
		else if(!Dummy && (pPacket->m_Flags & NET_CHUNKFLAG_VITAL) != 0 && Msg == NETMSG_RCON_LINE)
		{
			const char *pLine = Unpacker.GetString();
			if(!Unpacker.Error())
			{
				GameClient()->OnRconLine(pLine);
			}
		}
		else if(Msg == NETMSG_PING_REPLY)
		{
			if(Conn < NUM_DUMMIES)
				m_aGamePingProbes[Conn].HandleLegacyPong(ReceivedAt, time_freq(), time_get());
			float RttMs;
			if(Conn == CONN_MAIN && m_ManualPingProbe.HandlePong(ReceivedAt, time_freq(), RttMs))
			{
				char aBuf[256];
				str_format(aBuf, sizeof(aBuf), "latency %.2f", RttMs);
				m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client/network", aBuf);
			}
		}
		else if(Msg == NETMSG_INPUTTIMING)
		{
			int InputPredTick = Unpacker.GetInt();
			int TimeLeft = Unpacker.GetInt();
			if(Unpacker.Error())
			{
				return;
			}

			const int64_t Now = time_get();
			const bool Precision = g_Config.m_QmQpi != 0;
			const auto *pSent = m_aInputs[Conn].FeedbackFor(InputPredTick, ReceivedAt, Precision);
			if(!pSent)
				return;

			// 先复制控制样本，外部回调不能借用之后可能重写的环形槽。
			const auto Sent = *pSent;
			const uint64_t Generation = m_aSnapshotStreams[Conn].Generation();
			m_InputTiming.SetPrecision(Precision);
			const int SentMarginMs = (int)(Sent.m_PredictionMargin / (time_freq() / 1000));
			if(g_Config.m_QmMotionProbe)
				qm_smoothness::InputFeedback(Conn, InputPredTick, Sent.m_Time, ReceivedAt, SentMarginMs, TimeLeft);
			const bool Adaptive = m_ServerCapabilities.m_SyncWeaponInput && g_Config.m_QmAutoMargin && !g_Config.m_QmSmoothPredictionMargin;
			// 余量控制器与游戏时钟按帧取样。当前帧内刚出队的回包不能带入未来时间，
			// 跨帧才处理的旧分块也不能伪装成本帧刚收到的样本。
			const auto ObservedAt = std::chrono::nanoseconds(std::min(Now, ReceivedAt));
			const auto SentClock = CInputTiming::SSentClock::Sample(InputPredTick, std::chrono::nanoseconds(Sent.m_PredictedTime), std::chrono::nanoseconds(Sent.m_Time), SentMarginMs, std::chrono::nanoseconds(Sent.m_FrameAt));
			const auto Reply = m_InputTiming.Observe(Conn, InputPredTick, SentMarginMs, TimeLeft, ObservedAt, Adaptive, DummyConnected(), SentClock);
			if(Reply.m_CurrentView && Conn == g_Config.m_ClDummy)
			{
				GameClient()->OnInputTiming(Conn, InputPredTick, TimeLeft);
				if(Generation != m_aSnapshotStreams[Conn].Generation())
					return;
			}
			if(!Reply.m_CorrectClock)
			{
				// 时钟不重复校正，但保留真实的到达余量供网络图表查看。
				m_aInputtimeMarginGraphs[Conn].Add(TimeLeft, TimeLeft < 0 ? ColorRGBA(1.0f, 0.0f, 0.0f, 0.75f) : ColorRGBA(0.0f, 1.0f, 0.0f, 0.75f));
				return;
			}
			const int64_t Target = Sent.ClockTarget(Now, int64_t{TimeLeft} * (time_freq() / 1000), m_Timeline.SmoothMargin());

			if(Target)
			{
				const auto Status = m_Timeline.CorrectPrediction(m_aInputtimeMarginGraphs[Conn], Target, TimeLeft, Now);
				if(Status == CSmoothTime::EUpdateStatus::IGNORED_SPIKE)
					m_InputTiming.ClockSampleIgnored(InputPredTick);
			}
		}
		else if(Msg == NETMSG_SNAP || Msg == NETMSG_SNAPSINGLE || Msg == NETMSG_SNAPEMPTY)
		{
			ReceiveSnapshot(Conn, Dummy, Msg, Unpacker, ReceivedAt);
		}
		else if(Conn == CONN_MAIN && Msg == NETMSG_RCONTYPE)
		{
			bool UsernameReq = Unpacker.GetInt() & 1;
			if(!Unpacker.Error())
			{
				GameClient()->OnRconType(UsernameReq);
			}
		}
		else if(Conn == CONN_MAIN && (pPacket->m_Flags & NET_CHUNKFLAG_VITAL) != 0 && Msg == NETMSG_RCON_CMD_GROUP_START)
		{
			const int ExpectedRconCommands = Unpacker.GetInt();
			if(Unpacker.Error() || ExpectedRconCommands < 0)
				return;

			m_ExpectedRconCommands = ExpectedRconCommands;
			m_GotRconCommands = 0;
			GameClient()->ForceUpdateConsoleRemoteCompletionSuggestions();
		}
		else if(Conn == CONN_MAIN && (pPacket->m_Flags & NET_CHUNKFLAG_VITAL) != 0 && Msg == NETMSG_RCON_CMD_GROUP_END)
		{
			m_ExpectedRconCommands = -1;
			GameClient()->ForceUpdateConsoleRemoteCompletionSuggestions();
		}
		else if(Conn == CONN_MAIN && (pPacket->m_Flags & NET_CHUNKFLAG_VITAL) != 0 && Msg == NETMSG_MAPLIST_ADD)
		{
			while(true)
			{
				const char *pMapName = Unpacker.GetString(CUnpacker::SANITIZE_CC | CUnpacker::SKIP_START_WHITESPACES);
				if(Unpacker.Error())
				{
					return;
				}
				if(pMapName[0] != '\0')
				{
					m_vMaplistEntries.emplace_back(pMapName);
					GameClient()->ForceUpdateConsoleRemoteCompletionSuggestions();
				}
			}
		}
		else if(Conn == CONN_MAIN && (pPacket->m_Flags & NET_CHUNKFLAG_VITAL) != 0 && Msg == NETMSG_MAPLIST_GROUP_START)
		{
			const int ExpectedMaplistEntries = Unpacker.GetInt();
			if(Unpacker.Error() || ExpectedMaplistEntries < 0)
				return;

			m_vMaplistEntries.clear();
			GameClient()->ForceUpdateConsoleRemoteCompletionSuggestions();
			m_ExpectedMaplistEntries = ExpectedMaplistEntries;
		}
		else if(Conn == CONN_MAIN && (pPacket->m_Flags & NET_CHUNKFLAG_VITAL) != 0 && Msg == NETMSG_MAPLIST_GROUP_END)
		{
			m_ExpectedMaplistEntries = -1;
		}
	}
	// the client handles only vital messages https://github.com/ddnet/ddnet/issues/11178
	else if((pPacket->m_Flags & NET_CHUNKFLAG_VITAL) != 0 || Msg == NETMSGTYPE_SV_PREINPUT)
	{
		// game message
		if(!Dummy)
		{
			for(auto &DemoRecorder : DemoRecorders())
			{
				if(DemoRecorder.IsRecording())
				{
					DemoRecorder.RecordMessage(pPacket->m_pData, pPacket->m_DataSize);
				}
			}
		}

		GameClient()->OnMessage(Msg, &Unpacker, Conn, Dummy);
	}
}

void CClient::ReceiveSnapshot(int Conn, bool Dummy, int Msg, CUnpacker &Unpacker, int64_t ReceivedAt)
{
	// 旧连接残留的数据不能写入回放、合影或正在退出的会话。
	const bool Accepting = State() == IClient::STATE_ONLINE ||
			       (State() == IClient::STATE_LOADING && LoadingStateDetail() == IClient::ELoadingStateDetail::GETTING_READY);
	if(!Accepting || !m_pMap->IsLoaded())
	{
		return;
	}

	client_snapshot::STicks Ticks;
	if(!client_snapshot::UnpackTicks(Unpacker, Ticks))
		return;
	const int GameTick = Ticks.m_GameTick;
	const int DeltaTick = Ticks.m_DeltaTick;

	int NumParts = 1;
	int Part = 0;
	if(Msg == NETMSG_SNAP)
	{
		NumParts = Unpacker.GetInt();
		Part = Unpacker.GetInt();
	}

	unsigned int Crc = 0;
	int PartSize = 0;
	if(Msg != NETMSG_SNAPEMPTY)
	{
		Crc = Unpacker.GetInt();
		PartSize = Unpacker.GetInt();
	}

	const unsigned char *pData = Unpacker.GetRaw(PartSize);
	if(Unpacker.Error())
		return;

	if(m_aSnapshotStreams[Conn].Detached())
	{
		ReclaimDetachedSnapshots();
		if(m_aSnapshotStreams[Conn].Detached())
			return;
	}
	const auto Complete = m_aSnapshotStreams[Conn].Receive({GameTick, DeltaTick, Crc, NumParts, Part, {pData, (size_t)PartSize}});
	if(Complete)
		ApplySnapshot(Conn, Dummy, GameTick, DeltaTick, Crc, Msg != NETMSG_SNAPEMPTY, *Complete, ReceivedAt);
}

void CClient::ApplySnapshot(int Conn, bool Dummy, int GameTick, int DeltaTick, unsigned Crc, bool CheckCrc, std::span<const unsigned char> Compressed, int64_t ReceivedAt)
{
	auto &Stream = m_aSnapshotStreams[Conn];
	const uint64_t Generation = Stream.Generation();
	CSnapshotBuffer Raw;
	const auto Decoded = Stream.Decode(*SnapshotDelta(), DeltaTick, Compressed, Raw);
	if(Generation != Stream.Generation())
		return;
	if(Decoded.m_MissingBase)
	{
		if(g_Config.m_Debug)
			m_pConsole->Print(IConsole::OUTPUT_LEVEL_DEBUG, "client", "error, couldn't find the delta snapshot");
		RequestSnapshot(Conn);
		return;
	}
	if(Decoded.m_DeltaSize < 0)
		return;
	const int SnapSize = Decoded.m_Size;
	if(SnapSize < 0)
	{
		dbg_msg("client", "delta unpack failed. error=%d", SnapSize);
		return;
	}

	CDemoSnapshotWriter DemoSnapshot(*Raw.AsSnapshot());
	std::optional<IGameClient::SSixupSnapshotTranslation> Translation;
	const auto Translate = [&](CSnapshotBuffer &Alternate) {
		CDemoSnapshotWriter *pDemo = Dummy ? nullptr : &DemoSnapshot;
		if(IsSixup())
			return GameClient()->TranslateSnap(&Alternate, Raw.AsSnapshot(), Conn, &Translation.emplace(), pDemo);
		return UnpackAndValidateSnapshot(Raw.AsSnapshot(), &Alternate, pDemo);
	};

	using EStore = client_snapshot::CStream::EStore;
	const int PreviousCrcErrors = Stream.CrcErrors();
	const auto Result = Stream.Store(GameTick, DeltaTick, *Raw.AsSnapshot(), SnapSize, CheckCrc ? std::optional(Crc) : std::nullopt, Translate, [ReceivedAt] { return ReceivedAt; });
	switch(Result.m_Status)
	{
	case EStore::INVALID:
		dbg_msg("client", "snapshot invalid. SnapSize=%d, DeltaSize=%d", SnapSize, Decoded.m_DeltaSize);
		return;
	case EStore::CRC_ERROR:
		log_error("client", "snapshot crc error #%d - tick=%d wantedcrc=%d gotcrc=%d compressed_size=%d delta_tick=%d",
			PreviousCrcErrors, GameTick, Crc, Result.m_ActualCrc, (int)Compressed.size(), DeltaTick);
		if(Result.m_Resync)
			RequestSnapshot(Conn);
		return;
	case EStore::INVALID_ALT:
		dbg_msg("client", "unpack snapshot and validate failed. error=%d", Result.m_AltSize);
		return;
	case EStore::NO_MEMORY:
		dbg_msg("client", "couldn't store snapshot. tick=%d", GameTick);
		return;
	case EStore::STALE:
		return;
	case EStore::OK:
		break;
	}

	if(Translation)
	{
		GameClient()->CommitSnapshotTranslation(*Translation);
		if(!Stream.IsCurrent(Generation, GameTick))
			return;
	}
	const uint64_t Received = Stream.Stats().m_SnapshotCount;
	if(Conn == CONN_MAIN && State() == IClient::STATE_LOADING &&
		Received == 1 && GameTick >= MIN_TICK && GameTick <= MAX_TICK)
	{
		// 首份快照已校验、翻译并入库。录像写盘前先用中立输入确认，尽早允许服务端发送后续增量。
		const CNetObj_PlayerInput Input = {0, 0, -1};
		const auto aInput = std::bit_cast<std::array<int, sizeof(Input) / sizeof(int)>>(Input);
		static_assert(aInput.size() == MIN_INPUT_SIZE);
		SendInputPacket(Conn, GameTick, GameTick, aInput);
		if(!Stream.IsCurrent(Generation, GameTick))
			return;
	}

	if(!Dummy)
	{
		const int DemoSize = DemoSnapshot.Record(*GameClient(), DemoRecorders(), GameTick, SnapSize, Conn, IsSixup());
		if(DemoSize < 0)
			dbg_msg("sixup", "demo snapshot failed. error=%d", DemoSize);
	}

	if(!Stream.IsCurrent(Generation, GameTick))
		return;

	// TClient
	if(!m_aExecuteOnJoinDone[Conn] && Received > static_cast<uint64_t>(g_Config.m_QmExecuteOnJoinDelay))
	{
		m_aExecuteOnJoinDone[Conn] = true;
		if(g_Config.m_QmExecuteOnJoin[0] != '\0')
			m_pConsole->ExecuteLine(g_Config.m_QmExecuteOnJoin, IConsole::CLIENT_ID_UNSPECIFIED);
	}

	// 入服命令可能同步断开连接或切图，不能再发布旧连接借用的快照。
	if(!Stream.IsCurrent(Generation, GameTick))
		return;

	// we got two snapshots until we see us self as connected
	if(Received == 2)
	{
		const int64_t FrameTime = time_get();
		const auto Clock = Stream.ClockSample(FrameTime, time_freq());
		m_Timeline.ResetGame(Conn, Clock.m_Previous, FrameTime);
		// 共享时钟只由主号初始化，与此时正在显示哪一个角色无关。
		if(Conn == CONN_MAIN)
		{
			m_Timeline.ResetPrediction(Clock.m_Current, FrameTime, true);
			PublishPredictionFrame(FrameTime);
		}
		if(!Stream.BeginPlayback(time_freq()))
			return;
		m_aPrevGameTick[Conn] = Stream.Previous()->m_Tick;
		m_aCurGameTick[Conn] = Stream.Current()->m_Tick;
		if(Conn == CONN_MAIN)
		{
			m_LocalStartTime = FrameTime;
			m_LocalTime = 0.0;
#if defined(CONF_VIDEORECORDER)
			if(auto *pVideo = IVideo::Current())
				pVideo->SetLocalStartTime(pVideo->Time());
#endif
		}
		if(!Dummy)
		{
			PublishSourceSnapshot(false);
			if(!Stream.IsCurrent(Generation, GameTick))
				return;
		}
		if(Conn == CONN_MAIN)
		{
			SetState(IClient::STATE_ONLINE);
			if(!Stream.IsCurrent(Generation, GameTick))
				return;
			DemoRecorder_HandleAutoStart();
		}
	}

	// adjust game time
	if(Received > 2)
	{
		const int64_t FrameTime = time_get();
		const auto Clock = Stream.ClockSample(FrameTime, time_freq());
		const int64_t Now = m_Timeline.GameAt(Conn, FrameTime);
		const int64_t TimeLeft = (Clock.m_Current - Now) * 1000 / time_freq();
		m_aLastGameTimeMarginMs[Conn] = (float)TimeLeft;
		m_Timeline.CorrectGame(Conn, m_aGametimeMarginGraphs[Conn], Clock.m_Previous, TimeLeft, FrameTime);
	}

	if(Received > static_cast<uint64_t>(GameTickSpeed()) && !m_aDidPostConnect[Conn])
	{
		OnPostConnect(Conn);
		if(!Stream.IsCurrent(Generation, GameTick))
			return;
		m_aDidPostConnect[Conn] = true;
	}

	Stream.Acknowledge(Generation, GameTick);
}

int CClient::UnpackAndValidateSnapshot(const CSnapshot *pFrom, CSnapshotBuffer *pTo, CDemoSnapshotWriter *pDemo)
{
	CUnpacker Unpacker;
	CSnapshotBuilder Builder;
	Builder.Init();
	CNetObjHandler *pNetObjHandler = GameClient()->GetNetObjHandler();
	CQmSnapshotReader Reader(*pFrom, pDemo);

	while(Reader.HasNext())
	{
		const auto [pFromItem, ItemType, FromItemSize] = Reader.Next();

		if(ItemType <= 0)
		{
			// Don't add extended item type descriptions, they get
			// added implicitly (== 0).
			//
			// Don't add items of unknown item types either (< 0).
			continue;
		}

		Unpacker.Reset(pFromItem->Data(), FromItemSize);
		const void *pSecuredData = pNetObjHandler->SecureUnpackObj(ItemType, &Unpacker);
		if(!pSecuredData)
		{
			if(g_Config.m_Debug && ItemType != UUID_UNKNOWN)
			{
				char aBuf[256];
				str_format(aBuf, sizeof(aBuf), "dropped weird object '%s' (%d), failed on '%s'", pNetObjHandler->GetObjName(ItemType), ItemType, pNetObjHandler->FailedObjOn());
				m_pConsole->Print(IConsole::OUTPUT_LEVEL_ADDINFO, "client", aBuf);
			}
			continue;
		}
		const int ItemSize = pNetObjHandler->GetUnpackedObjSize(ItemType);

		if(!Builder.NewItem(ItemType, pFromItem->Id(), pSecuredData, ItemSize))
		{
			return -4;
		}
	}

	return Builder.Finish(pTo);
}

void CClient::ResetMapDownload(bool ResetActive)
{
	if(m_pMapdownloadTask)
	{
		m_pMapdownloadTask->Abort();
		m_pMapdownloadTask = nullptr;
	}

	if(m_pMapDownloadWriter)
		m_pMapDownloadWriter->Cancel();
	m_pMapDownloadWriter.reset();

	if(Storage()->FileExists(m_aMapdownloadFilenameTemp, IStorage::TYPE_SAVE))
	{
		Storage()->RemoveFile(m_aMapdownloadFilenameTemp, IStorage::TYPE_SAVE);
	}

	// HTTP 完成后若加载失败，服务器重传也要从第一个分块、零字节开始。
	m_MapdownloadChunk = 0;
	m_MapdownloadAmount = 0;
	if(ResetActive)
	{
		m_MapdownloadSha256 = std::nullopt;
		m_MapdownloadCrc = 0;
		m_MapdownloadTotalsize = -1;
		m_aMapdownloadFilename[0] = '\0';
		m_aMapdownloadFilenameTemp[0] = '\0';
		m_aMapdownloadName[0] = '\0';
		m_aMapServerUrl[0] = '\0';
	}
}

void CClient::ReportMapDownloadSaveFailure(map_download::ESaveError Error)
{
	using ESaveError = map_download::ESaveError;
	const char *pReason;
	switch(Error)
	{
	case ESaveError::DIRECTORY:
		pReason = Localize("Could not create the downloadedmaps folder. Check write permissions.");
		break;
	case ESaveError::OPEN:
		pReason = Localize("Could not create a temporary map file in downloadedmaps. Check write permissions.");
		break;
	case ESaveError::WRITE:
		pReason = Localize("Could not write the downloaded map. Check free disk space.");
		break;
	case ESaveError::CLOSE:
		pReason = Localize("Could not close the map file after writing. Check free disk space.");
		break;
	case ESaveError::PUBLISH:
		pReason = Localize("Could not move the downloaded map into place. Check if the destination is in use.");
		break;
	default:
		pReason = Localize("The background task could not save the map. Try reconnecting.");
		break;
	}
	log_error("client/map", "failed to save '%s' after receiving %d/%d bytes: %s", m_aMapdownloadName, m_MapdownloadAmount, m_MapdownloadTotalsize, pReason);
	DisconnectWithReason(pReason);
}

void CClient::PollMapDownloadWriter()
{
	if(!m_pMapDownloadWriter || !m_pMapDownloadWriter->Done())
		return;
	auto pJob = std::move(m_pMapDownloadWriter);
	const auto Error = pJob->State() == IJob::STATE_DONE ? pJob->Error() : map_download::ESaveError::JOB;
	if(Error != map_download::ESaveError::NONE)
	{
		ReportMapDownloadSaveFailure(Error);
		return;
	}
	str_copy(m_aMapdownloadFilenameTemp, pJob->Path());
	pJob->KeepFile();
	FinishMapDownload(EMapLoadSource::GAME_SERVER);
}

void CClient::FinishMapDownload(EMapLoadSource Source)
{
	m_pConsole->Print(IConsole::OUTPUT_LEVEL_ADDINFO, "client/network", "download complete, loading map");
	std::vector<std::string> vPaths;
	try
	{
		vPaths.emplace_back(m_aMapdownloadFilename);
	}
	catch(const std::bad_alloc &)
	{
		DisconnectWithReason("could not prepare downloaded map path");
		return;
	}
	StartMapLoad(std::move(vPaths), m_MapdownloadSha256, m_MapdownloadCrc, Source, nullptr, m_aMapdownloadFilenameTemp);
}

void CClient::PollDDNetInfo()
{
	if(m_pDDNetInfoTask)
	{
		if(!m_ServerBrowser.BeginDDNetInfoUpdate(*Engine(), std::exchange(m_pDDNetInfoTask, nullptr)))
			m_InfoState = EInfoState::ERROR;
	}
	if(!m_ServerBrowser.DDNetInfoPending())
		return;
	const auto Result = m_ServerBrowser.PollDDNetInfoUpdate(*Engine());
	if(!Result)
		return;
	if(Result->m_Changed && Result->m_pInfo)
		ApplyDDNetInfo(Result->m_pInfo);
	else
		m_InfoState = Result->m_pInfo ? EInfoState::SUCCESS : EInfoState::ERROR;
}

typedef std::tuple<int, int, int> TVersion;
static const TVersion gs_InvalidVersion = std::make_tuple(-1, -1, -1);

static TVersion ToVersion(char *pStr)
{
	int aVersion[3] = {0, 0, 0};
	const char *p = strtok(pStr, ".");

	for(int i = 0; i < 3 && p; ++i)
	{
		if(!str_isallnum(p))
			return gs_InvalidVersion;

		aVersion[i] = str_toint(p);
		p = strtok(nullptr, ".");
	}

	if(p)
		return gs_InvalidVersion;

	return std::make_tuple(aVersion[0], aVersion[1], aVersion[2]);
}

void CClient::LoadDDNetInfo()
{
	ApplyDDNetInfo(m_ServerBrowser.LoadDDNetInfo());
}

void CClient::ApplyDDNetInfo(const json_value *pDDNetInfo)
{
	if(!pDDNetInfo)
	{
		m_InfoState = EInfoState::ERROR;
		return;
	}

	const json_value &DDNetInfo = *pDDNetInfo;
	const json_value &CurrentVersion = DDNetInfo["version"];
	if(CurrentVersion.type == json_string)
	{
		char aNewVersionStr[64];
		str_copy(aNewVersionStr, CurrentVersion);
		char aCurVersionStr[64];
		str_copy(aCurVersionStr, GAME_RELEASE_VERSION);
		if(ToVersion(aNewVersionStr) > ToVersion(aCurVersionStr))
		{
			str_copy(m_aVersionStr, CurrentVersion);
		}
		else
		{
			m_aVersionStr[0] = '0';
			m_aVersionStr[1] = '\0';
		}
	}

	const json_value &News = DDNetInfo["news"];
	if(News.type == json_string)
	{
		// Only mark news button if something new was added to the news
		if(m_aNews[0] && str_find(m_aNews, News) == nullptr)
			g_Config.m_UiUnreadNews = true;

		str_copy(m_aNews, News);
	}

	const json_value &MapDownloadUrl = DDNetInfo["map-download-url"];
	if(MapDownloadUrl.type == json_string)
	{
		str_copy(m_aMapDownloadUrl, MapDownloadUrl);
	}

	const json_value &Points = DDNetInfo["points"];
	if(Points.type == json_integer)
	{
		m_Points = Points.u.integer;
	}

	const json_value &StunServersIpv6 = DDNetInfo["stun-servers-ipv6"];
	if(StunServersIpv6.type == json_array && StunServersIpv6[0].type == json_string)
	{
		NETADDR Addr;
		if(!net_addr_from_str(&Addr, StunServersIpv6[0]))
		{
			m_aNetClient[CONN_MAIN].FeedStunServer(Addr);
		}
	}
	const json_value &StunServersIpv4 = DDNetInfo["stun-servers-ipv4"];
	if(StunServersIpv4.type == json_array && StunServersIpv4[0].type == json_string)
	{
		NETADDR Addr;
		if(!net_addr_from_str(&Addr, StunServersIpv4[0]))
		{
			m_aNetClient[CONN_MAIN].FeedStunServer(Addr);
		}
	}
	const json_value &ConnectingIp = DDNetInfo["connecting-ip"];
	if(ConnectingIp.type == json_string)
	{
		NETADDR Addr;
		if(!net_addr_from_str(&Addr, ConnectingIp))
		{
			m_HaveGlobalTcpAddr = true;
			m_GlobalTcpAddr = Addr;
			log_debug("info", "got global tcp ip address: %s", (const char *)ConnectingIp);
		}
	}
	const json_value &WarnPngliteIncompatibleImages = DDNetInfo["warn-pnglite-incompatible-images"];
	Graphics()->WarnPngliteIncompatibleImages(WarnPngliteIncompatibleImages.type == json_boolean && (bool)WarnPngliteIncompatibleImages);
	m_InfoState = EInfoState::SUCCESS;
}

int CClient::ConnectNetTypes() const
{
	const NETADDR *pConnectAddrs;
	int NumConnectAddrs;
	m_aNetClient[CONN_MAIN].ConnectAddresses(&pConnectAddrs, &NumConnectAddrs);
	int NetType = 0;
	for(int i = 0; i < NumConnectAddrs; i++)
	{
		NetType |= pConnectAddrs[i].type;
	}
	return NetType;
}

CNetClient::ETransition CClient::ConnectionTransition(int Conn) const
{
	if(State() == IClient::STATE_DEMOPLAYBACK)
		return CNetClient::ETransition::NONE;
	const bool AwaitingConnect = Conn == CONN_MAIN ? State() == IClient::STATE_CONNECTING : m_DummyHandshake == EDummyHandshake::SEND_INFO;
	return m_aNetClient[Conn].PendingTransition(AwaitingConnect);
}

bool CClient::PumpNetwork()
{
	PollConnectionLookup();
#if defined(CONF_PLATFORM_IOS)
	RecreateBrokenSockets();
#endif

	for(int Conn = 0; Conn < NUM_CONNS; ++Conn)
	{
		m_aNetClient[Conn].SetLowLatency(g_Config.m_QmNetQos && (Conn == CONN_MAIN || Conn == CONN_DUMMY));
		m_aNetClient[Conn].Update();
	}

	if(State() != IClient::STATE_DEMOPLAYBACK)
	{
		// check for errors of main and dummy
		if(State() != IClient::STATE_OFFLINE && State() < IClient::STATE_QUITTING)
		{
			if(!m_pConnectionLookup && m_aNetClient[CONN_MAIN].State() == NETSTATE_OFFLINE)
			{
				// This will also disconnect the dummy, so the branch below is an `else if`
				DisconnectInternal();
				char aBuf[256];
				str_format(aBuf, sizeof(aBuf), "offline error='%s'", m_aNetClient[CONN_MAIN].ErrorString());
				m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", aBuf, gs_ClientNetworkErrPrintColor);
			}
			else if((DummyConnecting() || DummyConnected()) && m_aNetClient[CONN_DUMMY].State() == NETSTATE_OFFLINE)
			{
				const bool WasConnecting = DummyConnecting();
				DummyDisconnect(nullptr);
				char aBuf[256];
				str_format(aBuf, sizeof(aBuf), "offline dummy error='%s'", m_aNetClient[CONN_DUMMY].ErrorString());
				m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", aBuf, gs_ClientNetworkErrPrintColor);
				if(WasConnecting)
				{
					str_format(aBuf, sizeof(aBuf), "%s: %s", Localize("Could not connect dummy"), m_aNetClient[CONN_DUMMY].ErrorString());
					GameClient()->Echo(aBuf);
				}
			}
		}

		// check if main was connected
		if(ConnectionTransition(CONN_MAIN) == CNetClient::ETransition::CONNECTED)
		{
			// we switched to online
			m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", "connected, sending info", gs_ClientNetworkPrintColor);
			SetState(IClient::STATE_LOADING);
			SetLoadingStateDetail(IClient::ELoadingStateDetail::INITIAL);
			SendInfo(CONN_MAIN);
		}
		// progress on dummy connect when the connection is online
		if(ConnectionTransition(CONN_DUMMY) == CNetClient::ETransition::CONNECTED)
		{
			m_DummyHandshake = EDummyHandshake::IDLE;
			SendInfo(CONN_DUMMY);
			m_aNetClient[CONN_DUMMY].Update();
			SendReady(CONN_DUMMY);
			GameClient()->SendDummyInfo(true);
			if(SendEnterGame(CONN_DUMMY))
				m_DummyHandshake = EDummyHandshake::ENTER_SENT;
		}
	}

	// process packets
	CNetChunk Packet;
	SECURITY_TOKEN ResponseToken;
	const std::chrono::nanoseconds NetworkPumpStart = time_get_nanoseconds();
	const bool LoadingBudgetActive = State() == IClient::STATE_CONNECTING || State() == IClient::STATE_LOADING;
	const auto NetworkPumpBudget = m_NetworkWait.BeginPump(NetworkPumpStart, LoadingBudgetActive,
		LoadingBudgetActive ? Graphics()->ScreenRefreshRate() : 0, gs_NetworkPumpOnlineBudget);
	if(NetworkPumpBudget <= 0ns)
		return false;
	const bool PerfEnabled = QmPerfEnabled();
	const int SnapshotConn = g_Config.m_ClDummy;
	const bool TrackSnapshotGap = PerfEnabled && m_QmPerfFileLoggerActive && State() == IClient::STATE_ONLINE;
	const int TrackedConn = TrackSnapshotGap ? SnapshotConn : -1;
	if(m_QmPerfSnapshotGapConn != TrackedConn)
	{
		m_QmPerfSnapshotGap = {};
		m_QmPerfSnapshotGapConn = TrackedConn;
		m_QmPerfFrameMaxPollGapNs = 0;
	}
	const auto AccountLoadingTime = [&] {
		if(LoadingBudgetActive)
			m_NetworkWait.AccountLoading(time_get_nanoseconds() - NetworkPumpStart);
	};
	const int FirstConn = m_NetworkPumpFirstConn;
	m_NetworkPumpFirstConn = (FirstConn + 1) % NUM_CONNS;
	const bool MainBacklogged = m_pMapDownloadWriter && m_pMapDownloadWriter->Backlogged();
	const bool QueuesEmpty = [&] {
		// 只复用“有包”这一方向的提示。即使在唤醒后换了连接，也只会多走一次非阻塞接收。
		if(m_NetworkWait.ConsumeReadWake())
			return false;
		NETSOCKET aSockets[NUM_CONNS];
		size_t Count = 0;
		for(int i = 0; i < NUM_CONNS; ++i)
		{
			if(i == CONN_MAIN && MainBacklogged)
				continue;
			if(m_aNetClient[i].HasBufferedPacket())
				return false;
			if(m_aNetClient[i].m_Socket)
				aSockets[Count++] = m_aNetClient[i].m_Socket;
		}
		return net_udp_queues_empty(aSockets, Count);
	}();
	const bool MainAvailable = !MainBacklogged && m_aNetClient[CONN_MAIN].m_Socket;
	if(QueuesEmpty && !PerfEnabled)
	{
		AccountLoadingTime();
		return MainAvailable;
	}

	const auto PreviousSnapshotCount = TrackSnapshotGap ? m_aSnapshotStreams[SnapshotConn].Stats().m_SnapshotCount : 0;
	bool SnapshotConnDrained = QueuesEmpty && TrackSnapshotGap && m_aNetClient[SnapshotConn].m_Socket &&
				   (SnapshotConn != CONN_MAIN || !MainBacklogged);
	double aNetworkRecvMs[NUM_CONNS] = {};
	double aNetworkProcessMs[NUM_CONNS] = {};
	int aNetworkChunks[NUM_CONNS] = {};
	double MaxNetworkProcessMs = 0.0;
	int MaxNetworkProcessConn = -1;
	int MaxNetworkPacketBytes = 0;
	int SlowestNetworkPacketBytes = 0;
	SQmPerfWireMessage SlowestNetworkMessage;
	int SlowestNetworkSixup = -1;
	const auto Generation = m_ConnectionGeneration;
	const auto Receive = [&](int Conn, std::chrono::nanoseconds SliceEnd, CNetClient::CReceiveTurn &Turn) {
		if(Generation != m_ConnectionGeneration ||
			(Conn == CONN_MAIN && m_pMapDownloadWriter && m_pMapDownloadWriter->Backlogged()))
			return CNetClient::EReceive::STOPPED;
		const auto Read = [&] { return m_aNetClient[Conn].ReceiveChunk(&Packet, &ResponseToken, IsSixup(), Turn, SliceEnd.count()); };
		CNetClient::EReceive Status;
		if(PerfEnabled)
		{
			CPerfTimer RecvTimer;
			Status = Read();
			aNetworkRecvMs[Conn] += RecvTimer.ElapsedMs();
		}
		else
		{
			Status = Read();
		}
		if(Status != CNetClient::EReceive::CHUNK)
			return Status;

		if(PerfEnabled)
		{
			++aNetworkChunks[Conn];
			MaxNetworkPacketBytes = std::max(MaxNetworkPacketBytes, Packet.m_DataSize);
		}
		if(Packet.m_ClientId == -1)
		{
			if(ResponseToken != NET_SECURITY_TOKEN_UNKNOWN && !PreprocessConnlessPacket7(&Packet))
				return Status;

			if(PerfEnabled)
			{
				CPerfTimer ProcessTimer;
				ProcessConnlessPacket(&Packet, Turn.ConnlessTiming());
				const double ProcessMs = ProcessTimer.ElapsedMs();
				aNetworkProcessMs[Conn] += ProcessMs;
				if(ProcessMs > MaxNetworkProcessMs)
				{
					MaxNetworkProcessMs = ProcessMs;
					MaxNetworkProcessConn = Conn;
					SlowestNetworkPacketBytes = Packet.m_DataSize;
					SlowestNetworkMessage = {};
					SlowestNetworkSixup = -1;
				}
			}
			else
			{
				ProcessConnlessPacket(&Packet, Turn.ConnlessTiming());
			}
			return Status;
		}
		if(Conn == CONN_MAIN || Conn == CONN_DUMMY)
		{
			if(PerfEnabled)
			{
				// 包处理可能切换连接状态，在调用前保留标量包头，避免依赖包体的后续生命周期。
				const SQmPerfWireMessage Message = QmPerfWireMessage(Packet.m_pData, Packet.m_DataSize);
				const int PacketBytes = Packet.m_DataSize;
				const int PacketSixup = IsSixup() ? 1 : 0;
				CPerfTimer ProcessTimer;
				ProcessServerPacket(&Packet, Conn, g_Config.m_ClDummy ^ Conn);
				const double ProcessMs = ProcessTimer.ElapsedMs();
				aNetworkProcessMs[Conn] += ProcessMs;
				if(ProcessMs > MaxNetworkProcessMs)
				{
					MaxNetworkProcessMs = ProcessMs;
					MaxNetworkProcessConn = Conn;
					SlowestNetworkPacketBytes = PacketBytes;
					SlowestNetworkMessage = Message;
					SlowestNetworkSixup = PacketSixup;
				}
			}
			else
			{
				ProcessServerPacket(&Packet, Conn, g_Config.m_ClDummy ^ Conn);
			}
		}
		return Status;
	};

	int NetworkChunksProcessed = 0;
	bool MainDrained = QueuesEmpty && MainAvailable;
	if(!QueuesEmpty)
	{
		const int NextFirst = m_NetworkPumpFirstConn;
		const auto Result = CNetworkWait::PumpConnections<NUM_CONNS>(FirstConn, NetworkPumpStart, NetworkPumpBudget,
			gs_NetworkPumpMaxChunksPerFrame, time_get_nanoseconds, Receive);
		NetworkChunksProcessed = Result.m_Chunks;
		MainDrained = Result.Drained(CONN_MAIN);
		if(TrackSnapshotGap)
			SnapshotConnDrained = Result.Drained(SnapshotConn);
		// 处理消息可能重连或重入收包，不能用外层旧轮次覆盖新的轮转顺序。
		if(Generation == m_ConnectionGeneration && NextFirst == m_NetworkPumpFirstConn)
			m_NetworkPumpFirstConn = Result.m_NextFirst;
	}

	AccountLoadingTime();
	if(PerfEnabled)
	{
		const auto PumpEnd = time_get_nanoseconds();
		const double NetworkPumpMs = (PumpEnd - NetworkPumpStart).count() / 1000000.0;
		if(TrackSnapshotGap && m_QmPerfSnapshotGapConn == SnapshotConn && State() == IClient::STATE_ONLINE && g_Config.m_ClDummy == SnapshotConn)
		{
			const auto &Stats = m_aSnapshotStreams[SnapshotConn].Stats();
			const auto Gap = m_QmPerfSnapshotGap.Observe(PumpEnd.count(), Stats.m_SnapshotCount > PreviousSnapshotCount, SnapshotConnDrained);
			m_QmPerfFrameMaxPollGapNs = std::max(m_QmPerfFrameMaxPollGapNs, Gap.m_PollGapNs);
			if(Gap.m_Stalled || Gap.m_Recovered)
			{
				char aPayload[384];
				str_format(aPayload, sizeof(aPayload),
					"event=%s monotonic_ms=%.3f conn=%d snapshot_gap_ms=%.3f pump_gap_ms=%.3f queue_drained=%d snapshot_tick=%d snapshot_tick_gap=%d",
					Gap.m_Stalled ? "snapshot_delivery_stall" : "snapshot_delivery_recovered", PumpEnd.count() / 1000000.0,
					SnapshotConn, Gap.m_SnapshotGapNs / 1000000.0, Gap.m_PollGapNs / 1000000.0,
					SnapshotConnDrained ? 1 : 0, m_aSnapshotStreams[SnapshotConn].PublishedTick(), Stats.m_LastTickGap);
				QmPerfLogPayloadForce("perf/tick", aPayload, this);
			}
		}
		if(NetworkPumpMs >= std::max(QmPerfThresholdMs(), 8.0))
		{
			char aPayload[768];
			str_format(aPayload, sizeof(aPayload),
				"event=network_pump_detail state=%d chunks=%d conn0_chunks=%d conn0_recv_ms=%.3f conn0_process_ms=%.3f conn1_chunks=%d conn1_recv_ms=%.3f conn1_process_ms=%.3f max_process_ms=%.3f max_process_conn=%d max_packet_bytes=%d slowest_packet_bytes=%d slowest_wire_msg=%d slowest_wire_sys=%d sixup=%d",
				State(), NetworkChunksProcessed,
				aNetworkChunks[0], aNetworkRecvMs[0], aNetworkProcessMs[0],
				aNetworkChunks[1], aNetworkRecvMs[1], aNetworkProcessMs[1],
				MaxNetworkProcessMs, MaxNetworkProcessConn, MaxNetworkPacketBytes,
				SlowestNetworkPacketBytes, SlowestNetworkMessage.m_Id, SlowestNetworkMessage.m_System, SlowestNetworkSixup);
			QmPerfLogPayloadForce("perf/main_thread", aPayload, this);
		}
	}
	return MainDrained && Generation == m_ConnectionGeneration;
}

void CClient::OnDemoPlayerSnapshot(void *pData, int Size)
{
	if(State() != IClient::STATE_DEMOPLAYBACK)
		return;
	auto &Stream = m_aSnapshotStreams[CONN_MAIN];
	const uint64_t Generation = Stream.Generation();
	// update ticks, they could have changed
	const CDemoPlayer::CPlaybackInfo *pInfo = m_DemoPlayer.Info();
	m_aCurGameTick[0] = pInfo->m_Info.m_CurrentTick;
	m_aPrevGameTick[0] = pInfo->m_PreviousTick;

	// create a verified and unpacked snapshot
	CSnapshotBuffer AltSnapBuffer;
	int AltSnapSize;

	if(IsSixup())
	{
		AltSnapSize = GameClient()->TranslateSnap(&AltSnapBuffer, (CSnapshot *)pData, CONN_MAIN);
		if(AltSnapSize < 0)
		{
			dbg_msg("sixup", "failed to translate snapshot. error=%d", AltSnapSize);
			return;
		}
	}
	else
	{
		AltSnapSize = UnpackAndValidateSnapshot(static_cast<const CSnapshot *>(pData), &AltSnapBuffer);
		if(AltSnapSize < 0)
		{
			dbg_msg("client", "unpack snapshot and validate failed. error=%d", AltSnapSize);
			return;
		}
	}

	// handle snapshots after validation
	auto *pHolder = Stream.NextDemo(Generation);
	if(!pHolder)
		return;
	mem_copy(pHolder->m_pSnap, pData, Size);
	mem_copy(pHolder->m_pAltSnap, &AltSnapBuffer, AltSnapSize);

	PublishSourceSnapshot(false);
}

void CClient::BeginDemoSnapshots()
{
	ReclaimDetachedSnapshots();
	mem_zero(m_aaDemorecSnapshotData, sizeof(m_aaDemorecSnapshotData));
	for(int Type = 0; Type < NUM_SNAPSHOT_TYPES; ++Type)
	{
		auto &Holder = m_aDemorecSnapshotHolders[Type];
		Holder = {};
		Holder.m_Tick = -1;
		Holder.m_pSnap = m_aaDemorecSnapshotData[Type][0].AsSnapshot();
		Holder.m_pAltSnap = m_aaDemorecSnapshotData[Type][1].AsSnapshot();
	}
	m_aSnapshotStreams[CONN_MAIN].BindDemo(m_aDemorecSnapshotHolders);
}

void CClient::PublishSourceSnapshot(bool DummySwapped)
{
	if(m_PoseCurrentSnapshot >= 0)
	{
		m_PoseCurrentSnapshot = -1;
		m_PoseLookup.Reset();
	}
	m_PublishedSnapshotConn = g_Config.m_ClDummy;
	const auto &Stream = m_aSnapshotStreams[m_PublishedSnapshotConn];
	m_PublishedSnapshotGeneration = Stream.Generation();
	CQmSnapshotLookup::CScope Scope(m_pSnapshotLookup, Stream.Lookup());
	GameClient()->OnNewSnapshot(DummySwapped);
}

bool CClient::ApplySyntheticSnapshot(const void *pData, int Size, int Tick)
{
	// 合影只替换游戏侧看到的快照。网络与回放继续持有各自的原始帧和游标。
	if(State() != IClient::STATE_ONLINE && State() != IClient::STATE_DEMOPLAYBACK)
		return false;
	if(!pData || Size <= 0 || (size_t)Size > sizeof(CSnapshotBuffer))
		return false;
	const auto &Source = m_aSnapshotStreams[CONN_MAIN];
	if(!Source.Current() || !Source.Previous())
		return false;
	const uint64_t Generation = Source.Generation();
	if(!((const CSnapshot *)pData)->IsValid((size_t)Size))
		return false;

	// alt 快照按原样展开：合成快照本身就是完整快照，没有 delta 需要叠加。
	CSnapshotBuffer AltSnapBuffer;
	const int AltSnapSize = UnpackAndValidateSnapshot(static_cast<const CSnapshot *>(pData), &AltSnapBuffer);
	if(Source.Generation() != Generation || AltSnapSize <= 0 || (size_t)AltSnapSize > sizeof(AltSnapBuffer))
		return false;

	const int NextSnapshot = m_PoseCurrentSnapshot == SNAP_CURRENT ? SNAP_PREV : SNAP_CURRENT;
	mem_copy(m_aPosePresentationSnapshots[NextSnapshot].m_aData, AltSnapBuffer.m_aData, (size_t)AltSnapSize);
	m_PosePreviousSnapshot = m_PoseCurrentSnapshot;
	m_PoseCurrentSnapshot = NextSnapshot;
	if(State() == IClient::STATE_DEMOPLAYBACK)
	{
		// 回放中的合影沿用合影时钟。在线输入继续使用真实快照的时钟。
		m_aCurGameTick[0] = Tick;
		m_aPrevGameTick[0] = Tick - 1;
	}

	const auto *pCurrent = m_aPosePresentationSnapshots[m_PoseCurrentSnapshot].AsSnapshot();
	if(m_PosePreviousSnapshot >= 0)
		m_PoseLookup.Advance(pCurrent);
	else
		m_PoseLookup.Reset(pCurrent, Source.Current()->m_pAltSnap);

	m_PublishedSnapshotConn = g_Config.m_ClDummy;
	const auto &Stream = m_aSnapshotStreams[m_PublishedSnapshotConn];
	m_PublishedSnapshotGeneration = Stream.Generation();
	CQmSnapshotLookup::CScope Scope(m_pSnapshotLookup, m_PublishedSnapshotConn == CONN_MAIN ? m_PoseLookup : Stream.Lookup());
	GameClient()->OnNewSnapshot(false);
	log_info("poses", "applied synthetic snapshot tick=%d size=%d", Tick, Size);
	return true;
}

void CClient::ClearSyntheticSnapshot()
{
	// 异常路径：会话在离屏帧中途被收掉（例如渲染期间执行了 poses_close）时，
	// 也要把离屏目标收口，否则 ScreenWidth 会停在目标尺寸，之后所有界面排版都会错位。
	if(m_PoseOffscreenActive)
	{
		CImageInfo Discarded;
		m_pGraphics->EndOffscreenFrame(Discarded);
		Discarded.Free();
		m_PoseOffscreenActive = false;
	}
	m_PoseCurrentSnapshot = -1;
	m_PoseLookup.Reset();
	if(State() == IClient::STATE_DEMOPLAYBACK)
	{
		if(m_DemoPlayer.IsPlaying())
		{
			UpdateDemoIntraTimers();
		}
		else
		{
			// 只有未播放录像的合影会话才清空回放槽位。
			ResetSnapshotStream(CONN_MAIN);
		}
	}
	// GameClient caches pointers into the current snapshot while rendering.
	// Invalidate those pointers before the map or snapshot storage is reused.
	GameClient()->InvalidateSnapshot();
	m_PublishedSnapshotConn = -1;
	m_PoseScreenshotPending = false;
	m_PoseScreenshotHandled = false;
	m_PoseScreenshotScale = 1;
	m_PoseOffscreenActive = false;
	m_PoseSkinsGatePassed = false;
	m_PoseSkinWaitStart = 0;
	m_aPoseScreenshotPath[0] = '\0';
}

bool CClient::RequestPoseScreenshot(const char *pFilename, int Scale, bool KeepSession)
{
	if(!pFilename || pFilename[0] == '\0')
		return false;
	// 只在合成快照生效时有意义：普通游戏画面截图走既有 screenshot 命令。
	if(!m_aSnapshotStreams[0].Current())
		return false;
	// 截图管线自己会写进 screenshots/ 并补时间戳：调用方带上的前缀要去掉，
	// 否则会落成 screenshots/screenshots/<名字>.png_<时间>.png。
	const char *pName = str_startswith_nocase(pFilename, "screenshots/") ? pFilename + str_length("screenshots/") : pFilename;
	str_copy(m_aPoseScreenshotPath, pName);
	m_PoseScreenshotScale = qm_pose::NormalizeCaptureScale(Scale);
	// 上一帧若还挂着离屏帧（异常路径，例如 UI 在渲染中途又发起一次抓帧），
	// 必须先收口：这个标志被清掉而目标还活动的话，之后每次 Begin 都会失败，
	// 而且会带着活动渲染目标 Swap——Vulkan 下就是死锁。
	if(m_PoseOffscreenActive)
	{
		CImageInfo Discarded;
		m_pGraphics->EndOffscreenFrame(Discarded);
		Discarded.Free();
		m_PoseOffscreenActive = false;
	}
	m_PoseScreenshotPending = true;
	// 预览 HUD 的「拍一张」看完还要继续看，拍完不撤会话；渲染则出图即收尾。
	m_PoseCaptureKeepSession = KeepSession;
	// 命令通常在菜单的渲染过程中执行：本帧画出来的是回放列表，不是合影。
	// 等合影真正画过两帧再抓，否则拿到的是一张黑图或菜单截图。
	m_PoseScreenshotWarmupFrames = 2;
	// 新请求重新武装皮肤闸门：上一次抓帧的判定结果不能沿用。
	m_PoseSkinsGatePassed = false;
	m_PoseSkinWaitStart = 0;
	return true;
}

// 离屏帧从「开始」到「读回」之间是真正的渲染耗时（含界面按目标像素重排）。
// 和建目标、读回分开计，才能在变慢时判断是渲染本身慢还是同步等待久。
static std::chrono::nanoseconds s_PoseOffscreenFrameStart{};

bool CClient::BeginPoseOffscreenCapture()
{
	// 输出尺寸 = 窗口渲染尺寸 × N；超出后端上限时 ComputeCaptureSize 会逐级下调，
	// 下调到 1 倍就不再走离屏（和普通截图完全一致，只少了放大）。
	// 像素预算跟尺寸上限一起判：4K 窗口 4 倍会顶到 1.5 亿像素，显存与编码都会把主线程拖死。
	// 像素预算可由 qm_pose_capture_max_megapixels 调整（0 = 不限）：上限取决于显存与
	// 编码耗时，不同机器差别很大，写死一个值要么浪费高端机、要么拖死低端机。
	// 按「百万像素」换算：这里用 1000*1000，和配置项的说明一致。
	const int64_t MaxPixels = qm_pose::ConfiguredPixelBudget(g_Config.m_QmPoseCaptureMaxMegapixels);
	const qm_pose::SCaptureSize Size = qm_pose::ComputeCaptureSize(
		m_pGraphics->ScreenWidth(), m_pGraphics->ScreenHeight(), m_PoseScreenshotScale,
		qm_pose::MAX_CAPTURE_DIMENSION, MaxPixels);
	// 1 倍必须走窗口截图：让 1 倍也建离屏目标会在 Vulkan 后端触发驱动层访问违例
	// （实测崩溃在 CCommandProcessorFragment_Vulkan 的渲染命令里），原因未查清，
	// 因此恢复成「1 倍 = 窗口截图」的原有行为。窗口没焦点时由 ScreenshotDirect
	// 重试并最终报错，不再静默丢图。
	if(Size.m_Width <= 0 || Size.m_Height <= 0 || Size.m_Scale <= 1)
		return false;
	if(Size.m_Clamped)
	{
		char aBuf[192];
		str_format(aBuf, sizeof(aBuf), "supersampling clamped to %dx from %dx (target %dx%d)", Size.m_Scale, m_PoseScreenshotScale, Size.m_Width, Size.m_Height);
		m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", aBuf);
	}
	// 4 倍 4K 是 1.3 亿像素：建目标与读回都可能卡住主线程。这里量出各段耗时，
	// 卡死时日志能直接指出是哪一段，不必靠猜。
	// 必须用 CPerfTimer（纳秒时钟）：time_get() 在同一帧内返回缓存值，段内耗时
	// 永远量成 0.0 ms——之前这两个计时器就是这样失效的，看起来像"不耗时"。
	CPerfTimer TargetTimer;
	if(!m_pGraphics->BeginOffscreenFrame(Size.m_Width, Size.m_Height))
	{
		m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", "the graphics backend could not start an offscreen frame; falling back to the window resolution");
		return false;
	}
	char aBuf[192];
	str_format(aBuf, sizeof(aBuf), "offscreen target %dx%d ready in %.2f ms", Size.m_Width, Size.m_Height, TargetTimer.ElapsedMs());
	m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", aBuf);
	str_format(aBuf, sizeof(aBuf), "rendering the pose still at %dx%d (%dx supersampling)", Size.m_Width, Size.m_Height, Size.m_Scale);
	m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", aBuf);
	s_PoseOffscreenFrameStart = time_get_nanoseconds();
	return true;
}

void CClient::FinishPoseOffscreenCapture()
{
	CImageInfo Image;
	// 这一帧离屏画面的实际渲染耗时：从开目标之后算到读回之前。
	const double FrameMs = s_PoseOffscreenFrameStart.count() != 0 ?
				       std::chrono::duration<double, std::milli>(time_get_nanoseconds() - s_PoseOffscreenFrameStart).count() :
				       0.0;
	s_PoseOffscreenFrameStart = std::chrono::nanoseconds::zero();
	CPerfTimer ReadTimer;
	const bool Read = m_pGraphics->EndOffscreenFrame(Image);
	m_PoseOffscreenActive = false;
	{
		char aBuf[192];
		str_format(aBuf, sizeof(aBuf), "supersampled frame rendered in %.2f ms, offscreen readback finished in %.2f ms (ok=%d)", FrameMs, ReadTimer.ElapsedMs(), Read ? 1 : 0);
		m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", aBuf);
	}
	// 锐化在编码之前就地做：此时像素已经读回 CPU，改动不会影响任何渲染状态。
	if(Read && Image.m_pData != nullptr && m_PoseSharpenAmount > 0)
	{
		CPerfTimer SharpenTimer;
		qm_pose::ApplyUnsharpMask(Image.m_pData, (int)Image.m_Width, (int)Image.m_Height, m_PoseSharpenAmount);
		char aBuf[128];
		str_format(aBuf, sizeof(aBuf), "pose sharpen (%.0f%%) took %.2f ms", (double)m_PoseSharpenAmount, SharpenTimer.ElapsedMs());
		m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", aBuf);
	}
	// 落盘复用截图管线：同一套 screenshots/ 命名、媒体目录解析、水印与 png/webp 选择。
	CPerfTimer HandoffTimer;
	if(Read)
	{
		CImageInfo Handoff = std::move(Image);
		if(m_pGraphics->TakeScreenshotFromImage(std::move(Handoff), m_aPoseScreenshotPath, [this](CImageInfo &&TakenImage, const char *pPath) { GameClient()->OnScreenshotTaken(std::move(TakenImage), pPath); }, GameClient()->ScreenshotProcessor()))
		{
			char aBuf[128];
			str_format(aBuf, sizeof(aBuf), "screenshot handoff (texture upload + queue) took %.2f ms", HandoffTimer.ElapsedMs());
			m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", aBuf);
			return;
		}
		Handoff.Free();
	}
	else
	{
		Image.Free();
	}

	// 读回失败时不能在本帧退回窗口截图：这一帧整幅画面已经画进离屏目标，
	// 窗口帧缓冲里没有可用内容（会得到一张空白图）。把请求降级成 1 倍并重新排队，
	// 下一帧照常画进窗口后再抓，至少保证这次渲染有产物。
	m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", "supersampled capture failed; retrying once at the window resolution");
	m_PoseScreenshotScale = 1;
	m_PoseScreenshotPending = true;
	m_PoseScreenshotHandled = false;
	m_PoseScreenshotWarmupFrames = 1;
}

void CClient::OnDemoPlayerMessage(void *pData, int Size)
{
	CUnpacker Unpacker;
	Unpacker.Reset(pData, Size);
	CMsgPacker Packer(NETMSG_EX, true);

	// unpack msgid and system flag
	int Msg;
	bool Sys;

	int Result = UnpackMessageId(&Msg, &Sys, &Unpacker, &Packer);
	if(Result == UNPACKMESSAGE_ERROR)
	{
		return;
	}

	if(GameClient()->OnDemoPlaybackMessage(Msg, &Unpacker))
		return;

	if(!Sys)
		GameClient()->OnMessage(Msg, &Unpacker, CONN_MAIN, false);
}

void CClient::UpdateDemoIntraTimers()
{
	// update timers
	const CDemoPlayer::CPlaybackInfo *pInfo = m_DemoPlayer.Info();
	m_aCurGameTick[0] = pInfo->m_Info.m_CurrentTick;
	m_aPrevGameTick[0] = pInfo->m_PreviousTick;
	m_aGameIntraTick[0] = pInfo->m_IntraTick;
	m_aGameTickTime[0] = pInfo->m_TickTime;
	m_aGameIntraTickSincePrev[0] = pInfo->m_IntraTickSincePrev;
}

void CClient::UpdateUpstreamRedundancy(bool MainDrained)
{
	const bool MainOnline = State() == IClient::STATE_ONLINE && m_aNetClient[CONN_MAIN].State() == NETSTATE_ONLINE;
	const bool ProbeEnabled = MainOnline && g_Config.m_QmUpstreamRedundancy && m_ServerCapabilities.m_PingEx;
	const bool LogProbe = g_Config.m_Debug && g_Config.m_QmUpstreamRedundancy && MainOnline;
	// 退出探测时仍执行一次恢复。新连接也由 CNetConnection::Reset 初始化为单份发送。
	if(!ProbeEnabled && !m_UpstreamProbeEnabled && !LogProbe)
		return;
	const int64_t Now = time_get();
	if(ProbeEnabled != m_UpstreamProbeEnabled)
	{
		m_LinkProbeTracker.Reset(Now);
		m_UpstreamProbeEnabled = ProbeEnabled;
		m_NextUpstreamProbeTime = ProbeEnabled ? Now : 0;
	}

	if(ProbeEnabled)
		m_LinkProbeTracker.Update(Now, time_freq(), MainDrained);
	const int Copies = ProbeEnabled ? m_LinkProbeTracker.Copies(g_Config.m_QmUpstreamRedundancyMaxCopies) : 1;
	for(int Conn = 0; Conn < NUM_DUMMIES; ++Conn)
		m_aNetClient[Conn].SetQmUpstreamCopies(m_aNetClient[Conn].State() == NETSTATE_ONLINE ? Copies : 1);

	if(ProbeEnabled && Now >= m_NextUpstreamProbeTime)
	{
		// 先发送已排队的游戏数据，再单发独立探针；不补发暂停期间错过的探针。
		m_NextUpstreamProbeTime = Now + time_freq() / 2;
		m_aNetClient[CONN_MAIN].Flush();
		m_aNetClient[CONN_MAIN].SetQmUpstreamCopies(1);
		const CUuid Id = RandomUuid();
		CMsgPacker Probe(NETMSG_PINGEX, true);
		Probe.AddRaw(&Id, sizeof(Id));
		// Flush 的返回值只说明构包成功。系统尚未接收的数据不能记成链路丢包。
		int64_t SentAt = -1;
		SendMsgImpl(CONN_MAIN, &Probe, MSGFLAG_FLUSH, &SentAt);
		m_LinkProbeTracker.RecordSent(Id, SentAt);
		m_aNetClient[CONN_MAIN].SetQmUpstreamCopies(Copies);
	}

	static int64_t s_LastLogTime = 0;
	if(LogProbe && Now - s_LastLogTime >= time_freq())
	{
		s_LastLogTime = Now;
		dbg_msg("upstream-redundancy", "copies=%d probe_enabled=%d estimated=%d round_trip_unconfirmed=%.1f%% samples=%llu ignored=%llu",
			Copies, (int)ProbeEnabled, (int)m_LinkProbeTracker.HasEstimate(), m_LinkProbeTracker.UnconfirmedPercent(),
			(unsigned long long)m_LinkProbeTracker.WindowSamples(), (unsigned long long)m_LinkProbeTracker.TotalIgnored());
	}
}

void CClient::UpdateQmJoinWatchdog()
{
	const bool LoadingInitial = State() == IClient::STATE_LOADING && LoadingStateDetail() == IClient::ELoadingStateDetail::INITIAL;
	// 离开握手或关闭开关仍须撤销计时，避免把重试次数也一起清掉。
	const bool Watching = LoadingInitial && g_Config.m_QmJoinWatchdog;
	const EQmJoinWatchdogAction Action = m_QmJoinWatchdog.Update(
		LoadingInitial, Watching ? time_get() : 0, Watching ? time_freq() : 0, g_Config.m_QmJoinWatchdog != 0,
		g_Config.m_QmJoinWatchdogTimeoutMs, g_Config.m_QmJoinWatchdogMaxRetries);
	if(Action == EQmJoinWatchdogAction::NONE)
		return;

	const int64_t Now = time_get();
	const int64_t LoadingMs = (Now - StateStartTime()) * 1000 / time_freq();
	const NETADDR *pServer = m_aNetClient[CONN_MAIN].ServerAddress();
	char aServer[NETADDR_MAXSTRSIZE] = "";
	if(pServer != nullptr)
		net_addr_str(pServer, aServer, sizeof(aServer), true);
	char aBuf[640];
	str_format(aBuf, sizeof(aBuf),
		"join watchdog action=%s connect='%s' server='%s' loading_ms=%lld retries=%d/%d net_state=%d rtt_ms=%d pending_resends=%d packet_loss=%.1f%% caps_recv=%d caps_sent=%d",
		Action == EQmJoinWatchdogAction::RETRY ? "retry" : "abort",
		m_aConnectAddressStr, aServer, (long long)LoadingMs, m_QmJoinWatchdog.Retries(),
		g_Config.m_QmJoinWatchdogMaxRetries, m_aNetClient[CONN_MAIN].State(), (int)PingMs(),
		m_aNetClient[CONN_MAIN].PendingResendCount(),
		m_aNetClient[CONN_MAIN].PacketLoss(), (int)m_CanReceiveServerCapabilities, (int)m_ServerSentCapabilities);
	log_warn("client/network", "%s", aBuf);
	if(m_pConsole != nullptr)
	{
		m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client/network", aBuf,
			Action == EQmJoinWatchdogAction::RETRY ? gs_ClientNetworkPrintColor : gs_ClientNetworkErrPrintColor);
	}

	if(Action == EQmJoinWatchdogAction::ABORT || m_aConnectAddressStr[0] == '\0')
	{
		DisconnectWithReason("Server did not send map info");
		return;
	}
	ConnectInternal(m_aConnectAddressStr, m_aPassword, true);
}

void CClient::Update()
{
	const QmCrashContext::CPhaseScope Phase(QmCrashContext::EPhase::UPDATE);
	ReclaimDetachedSnapshots();
	m_QmPerfLastSnapshotPredictMs = 0.0;
	m_QmPerfUpdatePumpMs = 0.0;
	m_QmPerfUpdatePollMapLoadMs = 0.0;
	m_QmPerfUpdateRedundancyMs = 0.0;
	m_QmPerfUpdateGameClientMs = 0.0;
	m_QmPerfUpdateEditorMs = 0.0;
	m_QmPerfUpdateServerBrowserMs = 0.0;
	m_QmPerfUpdateDiscordSteamMs = 0.0;
	// 开启探测时会在发出首包前重置窗口。已有样本仍须在接收回包前判断主线程停顿。
	if(m_UpstreamProbeEnabled)
		m_LinkProbeTracker.OnFrame(time_get(), time_freq());

	// 点了垂直同步开关后固定等 2 秒再真正切换：交换链重建必然停顿一下，
	// 这 2 秒足够页面切换和开关动画全部播完，停顿落在静止画面上。
	if(m_QmPendingVSync >= 0 && m_QmVSyncQueuedAt != 0)
	{
		const int64_t Elapsed = time_get() - m_QmVSyncQueuedAt;
		if(Elapsed >= time_freq() * 2)
		{
			const int ApplyState = m_QmPendingVSync;
			m_QmPendingVSync = -1;
			m_QmVSyncQueuedAt = 0;
			m_QmVSyncIdleFrames = 0;
			// 连点后值转回原样就不用再动交换链。
			if(ApplyState != m_QmAppliedVSync)
			{
				const int64_t ApplyStart = time_get();
				Graphics()->SetVSync(ApplyState != 0);
				m_QmAppliedVSync = ApplyState;
				dbg_msg("gfx/qm", "vsync_apply state=%d apply=%.2fms waited=%.0fms", ApplyState,
					(time_get() - ApplyStart) * 1000.0 / time_freq(), Elapsed * 1000.0 / time_freq());
			}
		}
	}

	const bool GraphicsTrace = QmGraphicsTraceEnabled(2);
	const bool PerfRuntime = QmPerfEnabled();
	// GraphicsTrace 走原有 perf/graphics 通道；常规性能/卡顿诊断下把 client_update 的子阶段
	// 记录到 perf/main_thread，避免定位 [client_update] 长帧时必须开启 graphics trace。
	const bool UpdateStagePerf = GraphicsTrace || PerfRuntime;
	const bool MainThreadStagePerf = PerfRuntime && !GraphicsTrace;
	auto LogSlowUpdatePhase = [this, PerfRuntime](const char *pStage, double DurationMs) {
		if(!PerfRuntime || DurationMs < 4.0)
			return;
		char aPayload[192];
		str_format(aPayload, sizeof(aPayload), "event=slow_update_phase stage=%s duration_ms=%.3f state=%d editor=%d", pStage, DurationMs, State(), m_EditorActive ? 1 : 0);
		QmPerfLogPayload("perf/main_thread", aPayload, this);
	};
	if(g_Config.m_QmMotionProbe)
		qm_smoothness::g_Loop.Mark(qm_smoothness::SLoop::NETWORK_START, time_get_impl());
	bool MainDrained;
	const auto PumpStart = GraphicsTrace ? time_get_nanoseconds() : std::chrono::nanoseconds::zero();
	const int64_t PumpGapNs = GraphicsTrace && m_QmGraphicsLastPumpNetworkNs != 0 ? PumpStart.count() - m_QmGraphicsLastPumpNetworkNs : 0;
	if(UpdateStagePerf)
	{
		CPerfTimer PumpTimer;
		MainDrained = PumpNetwork();
		const double PumpMs = PumpTimer.ElapsedMs();
		m_QmPerfUpdatePumpMs = PumpMs;
		if(GraphicsTrace)
		{
			const double GapMs = PumpGapNs > 0 ? (double)PumpGapNs / 1000000.0 : 0.0;
			if(PumpMs >= 8.0 || GapMs >= 100.0)
			{
				char aPayload[256];
				str_format(aPayload, sizeof(aPayload), "event=network_pump pump_ms=%.3f gap_ms=%.3f state=%d", PumpMs, GapMs, State());
				QmPerfLogPayloadForce("perf/graphics/network", aPayload, this);
			}
			m_QmGraphicsLastPumpNetworkNs = time_get_nanoseconds().count();
		}
		else if(MainThreadStagePerf && QmPerfShouldLogDuration(PumpMs))
		{
			char aExtra[96];
			str_format(aExtra, sizeof(aExtra), "state=%d", State());
			QmPerfLogStage("perf/main_thread", "pump_network", PumpMs, false, this, nullptr, nullptr, aExtra);
		}
	}
	else
		MainDrained = PumpNetwork();
	if(g_Config.m_QmMotionProbe)
		qm_smoothness::g_Loop.Mark(qm_smoothness::SLoop::NETWORK_END, time_get_impl());
	PollMapDownloadWriter();
	if(UpdateStagePerf)
	{
		CPerfTimer PollMapLoadTimer;
		PollMapLoad();
		m_QmPerfUpdatePollMapLoadMs = PollMapLoadTimer.ElapsedMs();
	}
	else
		PollMapLoad();

	if(UpdateStagePerf)
	{
		CPerfTimer RedundancyTimer;
		UpdateUpstreamRedundancy(MainDrained);
		m_QmPerfUpdateRedundancyMs = RedundancyTimer.ElapsedMs();
	}
	else
		UpdateUpstreamRedundancy(MainDrained);

	if(GameClient()->ConnectionResourcePreparationFailed())
	{
		DisconnectWithReason(gs_aMapResourcePreparationError);
		return;
	}
	if(State() == IClient::STATE_LOADING && LoadingStateDetail() == IClient::ELoadingStateDetail::GETTING_READY)
	{
		if(m_DummyReconnectOnReload && m_DummyConnected)
		{
			m_DummyHandshake = EDummyHandshake::SEND_INFO;
			m_DummyReconnectOnReload = false;
		}
#if defined(CONF_PLATFORM_IOS)
		else if(m_DummyReconnectOnResume)
		{
			m_DummyReconnectOnResume = false;
			DummyConnect();
		}
#endif
	}
	// 官方 178da1ead：在采集/发送输入之前先更新 editor/gameclient，
	// 低刷新率下输入能早一个循环发出。
	if(m_EditorActive)
	{
		if(UpdateStagePerf)
		{
			CPerfTimer StageTimer;
			m_pEditor->OnUpdate();
			const double DurationMs = StageTimer.ElapsedMs();
			m_QmPerfUpdateEditorMs = DurationMs;
			LogSlowUpdatePhase("editor_onupdate", DurationMs);
			if(GraphicsTrace)
				QmPerfLogStageForce("perf/graphics/update", "editor_onupdate", DurationMs, this);
			else
				QmPerfLogStage("perf/main_thread", "editor_onupdate", DurationMs, false, this);
		}
		else
			m_pEditor->OnUpdate();
	}
	else
	{
		QM_TRACY_ZONE("GameClientUpdate");
		if(UpdateStagePerf)
		{
			CPerfTimer StageTimer;
			GameClient()->OnUpdate();
			const double DurationMs = StageTimer.ElapsedMs();
			m_QmPerfUpdateGameClientMs = DurationMs;
			LogSlowUpdatePhase("gameclient_onupdate", DurationMs);
			if(GraphicsTrace)
				QmPerfLogStageForce("perf/graphics/update", "gameclient_onupdate", DurationMs, this);
			else
				QmPerfLogStage("perf/main_thread", "gameclient_onupdate", DurationMs, false, this);
		}
		else
			GameClient()->OnUpdate();
	}
	if(g_Config.m_QmMotionProbe)
		qm_smoothness::g_Loop.Mark(qm_smoothness::SLoop::GAME_UPDATE, time_get_impl());
	// 上游快照/预测子阶段计时：声明位置保持在上游流程中的同一语义点，
	// 共享上下文尾部的 update_snapshot_predict 记录会消费它。
	const bool PerfEnabled = PerfRuntime;
	std::optional<CPerfTimer> SnapshotPredictTimer;
	if(PerfEnabled)
		SnapshotPredictTimer.emplace();
	int PublishedSnapshots = 0;
	double PublishMs = 0.0;
	double OnPredictMs = 0.0;
	const bool DummySwapped = m_LastDummy != (bool)g_Config.m_ClDummy;

	if(State() == IClient::STATE_ONLINE)
		PublishPredictionFrame(time_get());

	if(State() == IClient::STATE_DEMOPLAYBACK)
	{
#if defined(CONF_VIDEORECORDER)
		// 图形线程仅发布录制失败，主线程在推进回放前完成停止与清理。
		if(IVideo::Current() && IVideo::Current()->HasError())
		{
			// 先给任务打标记：错误段的容器可能仍是可打开的文件（mkv 无 trailer 亦然），
			// 只有录制侧知道本次是以错误终止，不能让收尾阶段把它记成"已完成"。
			if(m_pVideoExportTask)
				m_pVideoExportTask->MarkSegmentRecordingFailed();
			m_DemoPlayer.Stop(Localize("Failed to record video. See local console for details."));
		}
#endif
		// 合影会话没有 demo 时间轴：合成快照就是唯一画面来源，进度由合影自己推进。
		// 这条分支必须排在 demo 之前——否则 demo 没在播放时会掉进下面的收尾分支，
		// 进入会话的下一帧就被 DisconnectWithReason 拆掉地图和快照（结果是黑图、被踢回菜单）。
		if(m_PoseSessionActive)
		{
#if defined(CONF_VIDEORECORDER)
			// 录制时每帧重新应用合成快照并提交一帧给编码器，直到设定的秒数用完；
			// 只观看时不推进任何时间轴。
			if(IVideo::Current())
				AdvancePoseVideo();
#endif
		}
		else if(m_DemoPlayer.IsPlaying())
		{
#if defined(CONF_VIDEORECORDER)
			if(IVideo::Current())
			{
				IVideo::Current()->NextVideoFrame();
				IVideo::Current()->NextAudioFrameTimeline([this](short *pFinalOut, unsigned Frames) {
					Sound()->Mix(pFinalOut, Frames);
				});
			}
#endif

			m_DemoPlayer.Update();

			// update timers
			const CDemoPlayer::CPlaybackInfo *pInfo = m_DemoPlayer.Info();
			m_aCurGameTick[0] = pInfo->m_Info.m_CurrentTick;
			m_aPrevGameTick[0] = pInfo->m_PreviousTick;
			m_aGameIntraTick[0] = pInfo->m_IntraTick;
			m_aGameTickTime[0] = pInfo->m_TickTime;

#if defined(CONF_VIDEORECORDER)
			// 分段导出状态机：预热到段起点开录、到段末停录收尾
			DriveSegmentedExport(pInfo->m_Info.m_CurrentTick);
#endif
		}
		else
		{
#if defined(CONF_VIDEORECORDER)
			// demo 自然结束路径的停录发生在 CDemoPlayer::Stop 内部（同样走 IVideo::Stop）：
			// 闭锁同样被置位，这里消费掉并把结果传给任务，防止错误段被记成已完成。
			if(m_pVideoExportTask && m_pVideoExportTask->Active() && m_PublishingClipVideoOutput.empty())
			{
				if(IVideo::TakeStopResult())
					m_pVideoExportTask->MarkSegmentRecordingFailed();
				FinishSegmentedExport();
			}
			CancelSegmentedVideoExport();
#endif
			// Disconnect when demo playback stopped, either due to playback error
			// or because the end of the demo was reached when rendering it.
			DisconnectWithReason(m_DemoPlayer.ErrorMessage());
			if(m_DemoPlayer.ErrorMessage()[0] != '\0')
			{
				SWarning Warning(Localize("Error playing demo"), m_DemoPlayer.ErrorMessage());
				Warning.m_AutoHide = false;
				AddWarning(Warning);
			}
		}
	}
	else if(State() == IClient::STATE_ONLINE)
	{
		const int ViewConn = g_Config.m_ClDummy;
		const int OtherConn = !ViewConn;
		auto &View = m_aSnapshotStreams[ViewConn];
		const uint64_t Generation = View.Generation();
		if(DummySwapped)
		{
			// 记录已处理的视角。回调或重连在本轮稍后切回主号时，下轮仍会重新发布主号快照。
			m_LastDummy = ViewConn != 0;
			m_InputTiming.BeginView(ViewConn, m_aInputs[ViewConn].LatestTick());
			m_PublishedSnapshotConn = -1;
			GameClient()->InvalidateSnapshot();
			GameClient()->OnDummySwap();
		}

		const auto Active = [&] {
			return State() == IClient::STATE_ONLINE && ViewConn == g_Config.m_ClDummy &&
			       View.Generation() == Generation && View.Current();
		};
		const auto Advance = [&](int Conn, int64_t Now) {
			auto &Stream = m_aSnapshotStreams[Conn];
			if(!Stream.Advance(Now, time_freq()))
				return false;
			m_aCurGameTick[Conn] = Stream.Current()->m_Tick;
			m_aPrevGameTick[Conn] = Stream.Previous()->m_Tick;
			return true;
		};

		// 先推进非当前视角。没有排队快照时，无需读取第二条平滑时钟。
		if(m_aSnapshotStreams[OtherConn].HasNext())
		{
			const int64_t Now = m_Timeline.GameAt(OtherConn, time_get());
			while(Advance(OtherConn, Now))
			{
			}
		}

		if(Active())
		{
			bool Repredict = false;
			auto Frame = m_Timeline.FrameAt(ViewConn, time_get());
			const int64_t Now = Frame.m_Window.m_Game;
			const int64_t PredNow = Frame.m_Window.m_Predicted;
			const auto Publish = [&](bool Swapped) {
				CPerfTimer Timer(PerfEnabled);
				PublishSourceSnapshot(Swapped);
				PublishMs += Timer.ElapsedMs();
				++PublishedSnapshots;
				Repredict = true;
			};

			if(DummySwapped && View.Previous())
				Publish(true);

			// 发布过程可能触发切图、断开或切换分身。不要再使用旧视角的游标和时钟。
			while(Active() && Advance(ViewConn, Now))
				Publish(false);

			// 本地模拟需要最新的分身映射和控制输入，但不等待新快照或联网预测窗口。
			const bool LocalPrediction = Active() && GameClient()->UpdateLocalPrediction();
			if(Active() && View.Previous())
			{
				const int64_t CurTickStart = View.CurrentStart();
				const int64_t PrevTickStart = View.PreviousStart();
				const auto Prediction = CInputTiming::SamplePrediction(PredNow, View.Previous()->m_Tick, CurTickStart, MaxLatencyTicks(), GameTickSpeed(), time_freq());
				const int NewPredTick = Prediction.m_Tick;

				m_aGameIntraTick[ViewConn] = (Now - PrevTickStart) / (float)(CurTickStart - PrevTickStart);
				m_aGameTickTime[ViewConn] = (Now - PrevTickStart) / (float)time_freq();
				m_aGameIntraTickSincePrev[ViewConn] = (Now - PrevTickStart) / (float)(time_freq() / GameTickSpeed());

				if(Prediction.m_ResetTime)
				{
					m_pConsole->Print(IConsole::OUTPUT_LEVEL_ADDINFO, "client", "prediction time reset!");
					m_Timeline.ResetPrediction(Prediction.m_ResetTime, Frame.m_Window.m_At);
					Frame = m_Timeline.FrameAt(ViewConn, Frame.m_Window.m_At);
					m_InputTiming.Reset();
					for(int Conn = 0; Conn < NUM_DUMMIES; ++Conn)
					{
						m_aInputs[Conn].Rebase(NewPredTick);
						if(m_aPredTick[Conn] >= NewPredTick)
						{
							m_aPredTick[Conn] = NewPredTick - 1;
							m_aPredIntraTick[Conn] = 0.0f;
						}
					}
				}

				m_aPredIntraTick[ViewConn] = g_Config.m_QmQpi && !LocalPrediction ?
								     Prediction.PresentationIntra(m_aPredTick[ViewConn], m_aPredIntraTick[ViewConn]) :
								     Prediction.m_Intra;
				if(NewPredTick > m_aPredTick[ViewConn])
				{
					m_aPredTick[ViewConn] = NewPredTick;
					Repredict = true;

					// send input
					SendInput(Frame);
				}
				else if(m_aInputs[ViewConn].NeedsSample(m_aPredTick[ViewConn]) ||
					(DummyConnected() && m_aInputs[OtherConn].NeedsSample(m_aPredTick[ViewConn])))
				{
					// 只补本拍还没采样的物理连接。期间若已收到完整快照，自动取消请求。
					SendInput(Frame, true);
				}

				// 快照、配置和实时按键都到齐后再处理本轮预测。已有请求时仍须更新预览输入。
				if(!LocalPrediction && Active())
					Repredict |= GameClient()->UpdatePredictionInputs();
			}

			// only do sane predictions
			if(Repredict && !LocalPrediction && Active())
			{
				const int Predicted = m_aPredTick[ViewConn];
				const int Snapshot = m_aCurGameTick[ViewConn];
				if(CInputTiming::NeedsPrediction(Predicted, Snapshot, MaxLatencyTicks(), Predicted == Snapshot && GameClient()->PredictAtSnapshot()))
				{
					CPerfTimer Timer(PerfEnabled);
					GameClient()->OnPredict();
					OnPredictMs = Timer.ElapsedMs();
				}
			}

			// fetch server info if we don't have it
			if(m_CurrentServerInfoRequestTime >= 0 &&
				time_get() > m_CurrentServerInfoRequestTime)
			{
				const NETADDR *pServerAddr = ServerAddress();
				if(pServerAddr)
					m_ServerBrowser.RequestCurrentServer(*pServerAddr);
				m_CurrentServerInfoRequestTime = time_get() + time_freq() * 2;
			}

			// periodically ping server
			if(m_CurrentServerNextPingTime >= 0 &&
				time_get() > m_CurrentServerNextPingTime)
			{
				int64_t NowPing = time_get();
				int64_t Freq = time_freq();

				char aBuf[64];
				str_format(aBuf, sizeof(aBuf), "pinging current server%s", !m_ServerCapabilities.m_PingEx ? ", using fallback via server info" : "");
				m_pConsole->Print(IConsole::OUTPUT_LEVEL_ADDINFO, "client", aBuf);

				m_CurrentServerPingUuid = RandomUuid();
				if(!m_ServerCapabilities.m_PingEx)
				{
					const NETADDR *pServerAddr = ServerAddress();
					int64_t SentAt = -1;
					if(pServerAddr)
						SentAt = m_ServerBrowser.RequestCurrentServerWithRandomToken(*pServerAddr, &m_CurrentServerPingBasicToken, &m_CurrentServerPingToken);
					m_CurrentServerCurrentPingTime = SentAt >= 0 ? SentAt : NowPing;
				}
				else
				{
					CMsgPacker Msg(NETMSG_PINGEX, true);
					Msg.AddRaw(&m_CurrentServerPingUuid, sizeof(m_CurrentServerPingUuid));
					SendMsgImpl(CONN_MAIN, &Msg, MSGFLAG_FLUSH, &m_CurrentServerCurrentPingTime);
				}
				m_CurrentServerNextPingTime = NowPing + 600 * Freq; // ping every 10 minutes
			}

			UpdateGamePing();
		}

		if(m_DummyReconnectOnReload && !m_DummyConnected && !m_DummyConnecting)
		{
			m_DummyReconnectOnReload = false;
			DummyConnect();
		}
		if(m_DummyDeactivateOnReconnect && g_Config.m_ClDummy == 1)
		{
			m_DummyDeactivateOnReconnect = false;
			g_Config.m_ClDummy = 0;
		}
		else if(!m_DummyConnected && !m_DummyConnecting && m_DummyDeactivateOnReconnect)
		{
			m_DummyDeactivateOnReconnect = false;
		}
	}

	if(g_Config.m_QmMotionProbe)
		qm_smoothness::g_Loop.Mark(qm_smoothness::SLoop::PREDICTION_END, time_get_impl());
	if(PerfEnabled)
	{
		m_QmPerfLastSnapshotPredictMs = SnapshotPredictTimer->ElapsedMs();
		QmPerfLogStage("perf/main_thread", "update_snapshot_predict", m_QmPerfLastSnapshotPredictMs, false, this);
		// 一次 Update 可能连续发布多份快照，只在末尾执行一次预测。
		if(State() == IClient::STATE_ONLINE && (m_QmPerfLastSnapshotPredictMs >= QM_PERF_SLOW_FRAME_MS || PublishedSnapshots > 1))
		{
			char aPayload[320];
			str_format(aPayload, sizeof(aPayload),
				"event=snapshot_predict_detail total_ms=%.3f conn=%d dummy_swapped=%d published_snapshots=%d publish_ms=%.3f on_predict_ms=%.3f",
				m_QmPerfLastSnapshotPredictMs, g_Config.m_ClDummy, DummySwapped ? 1 : 0, PublishedSnapshots, PublishMs, OnPredictMs);
			QmPerfLogPayload("perf/tick", aPayload, this);
		}
	}

	// STRESS TEST: join the server again
	if(g_Config.m_DbgStress)
	{
		static int64_t s_ActionTaken = 0;
		int64_t Now = time_get();
		if(State() == IClient::STATE_OFFLINE)
		{
			if(Now > s_ActionTaken + time_freq() * 2)
			{
				m_pConsole->Print(IConsole::OUTPUT_LEVEL_DEBUG, "stress", "reconnecting!");
				Connect(g_Config.m_DbgStressServer);
				s_ActionTaken = Now;
			}
		}
		else
		{
			if(Now > s_ActionTaken + time_freq() * (10 + g_Config.m_DbgStress))
			{
				m_pConsole->Print(IConsole::OUTPUT_LEVEL_DEBUG, "stress", "disconnecting!");
				Disconnect();
				s_ActionTaken = Now;
			}
		}
	}

	if(m_pMapdownloadTask)
	{
		if(m_pMapdownloadTask->State() == EHttpState::DONE)
		{
			m_MapdownloadAmount = m_MapdownloadTotalsize;
			m_pMapdownloadTask.reset();
			FinishMapDownload(EMapLoadSource::HTTP);
		}
		else if(m_pMapdownloadTask->State() == EHttpState::ERROR || m_pMapdownloadTask->State() == EHttpState::ABORTED)
		{
			dbg_msg("webdl", "http failed, falling back to gameserver");
			ResetMapDownload(false);
			SendMapRequest();
		}
	}

	if((m_pDDNetInfoTask && m_pDDNetInfoTask->Done()) || m_ServerBrowser.DDNetInfoPending())
	{
		CPerfTimer Stage(PerfEnabled);
		PollDDNetInfo();
		if(PerfEnabled)
			QmPerfLogStage("perf/main_thread", "update_ddnet_info", Stage.ElapsedMs(), false, this);
	}

	if(State() == IClient::STATE_ONLINE)
	{
		replay_save::ConsumeCompleted(m_EditJobs, [this](const std::shared_ptr<CDemoEdit> &pJob) {
			char aBuf[IO_MAX_PATH_LENGTH + 64];
			const bool Success = pJob->State() == IJob::STATE_DONE && pJob->Success();
			if(pJob->IsHighlight())
				GameClient()->OnHighlightSaved(Success);
			if(Success)
			{
				str_format(aBuf, sizeof(aBuf), "Successfully saved the replay to '%s'!", pJob->Destination());
				m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "replay", aBuf);

				GameClient()->Echo(Localize("Successfully saved the replay!"));
			}
			else
			{
				str_format(aBuf, sizeof(aBuf), "Failed saving the replay to '%s'...", pJob->Destination());
				m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "replay", aBuf);

				GameClient()->Echo(Localize("Failed saving the replay!"));
			}
		});
	}

	// 连接中保留当前服务器列表，延后自动刷新和排序。
	const bool BrowserActive = State() != IClient::STATE_CONNECTING && State() != IClient::STATE_LOADING;
	if(BrowserActive && UpdateStagePerf)
	{
		CPerfTimer StageTimer;
		m_ServerBrowser.Update();
		m_QmPerfUpdateServerBrowserMs = StageTimer.ElapsedMs();
		char aExtra[96];
		str_format(aExtra, sizeof(aExtra), "servers=%d sorted=%d", m_ServerBrowser.NumServers(), m_ServerBrowser.NumSortedServers());
		if(GraphicsTrace)
			QmPerfLogStageForce("perf/graphics/update", "serverbrowser_update", m_QmPerfUpdateServerBrowserMs, this, nullptr, nullptr, aExtra);
		else
			QmPerfLogStage("perf/main_thread", "serverbrowser_update", m_QmPerfUpdateServerBrowserMs, false, this, nullptr, nullptr, aExtra);
	}
	else if(BrowserActive)
		m_ServerBrowser.Update();
	else
		m_QmPerfUpdateServerBrowserMs = 0.0;

	if(MainThreadStagePerf)
	{
		CPerfTimer StageTimer;
		Discord()->Update(g_Config.m_QmDiscordRPC);
		Steam()->Update();
		m_QmPerfUpdateDiscordSteamMs = StageTimer.ElapsedMs();
		char aExtra[64];
		str_format(aExtra, sizeof(aExtra), "rpc=%d", g_Config.m_QmDiscordRPC);
		QmPerfLogStage("perf/main_thread", "discord_steam_update", m_QmPerfUpdateDiscordSteamMs, false, this, nullptr, nullptr, aExtra);
	}
	else
	{
		Discord()->Update(g_Config.m_QmDiscordRPC);
		Steam()->Update();
	}
	if(Steam()->GetConnectAddress())
	{
		HandleConnectAddress(Steam()->GetConnectAddress());
		Steam()->ClearConnectAddress();
	}

	if(m_ReconnectTime > 0 && time_get() > m_ReconnectTime)
	{
		if(State() != STATE_ONLINE)
			ConnectInternal(m_aConnectAddressStr);
		m_ReconnectTime = 0;
	}

	UpdateQmJoinWatchdog();
}

void CClient::RegisterInterfaces()
{
	Kernel()->RegisterInterface(static_cast<IDemoPlayer *>(&m_DemoPlayer), false);
	Kernel()->RegisterInterface(static_cast<IGhostRecorder *>(&m_GhostRecorder), false);
	Kernel()->RegisterInterface(static_cast<IGhostLoader *>(&m_GhostLoader), false);
	Kernel()->RegisterInterface(static_cast<IServerBrowser *>(&m_ServerBrowser), false);
#if defined(CONF_AUTOUPDATE)
	Kernel()->RegisterInterface(static_cast<IUpdater *>(&m_Updater), false);
#endif
	Kernel()->RegisterInterface(static_cast<IFriends *>(&m_Friends), false);
	Kernel()->ReregisterInterface(static_cast<IFriends *>(&m_Foes));
}

void CClient::RegisterEditor()
{
	m_pEditor.reset(CreateEditor());
	Kernel()->RegisterInterface(m_pEditor.get(), false);
}

void CClient::InitInterfaces()
{
	// fetch interfaces
	m_pEngine = Kernel()->RequestInterface<IEngine>();
	m_pFavorites = Kernel()->RequestInterface<IFavorites>();
	m_pSound = Kernel()->RequestInterface<IEngineSound>();
	m_pGameClient = Kernel()->RequestInterface<IGameClient>();
	m_pInput = Kernel()->RequestInterface<IEngineInput>();
	m_pMap = Kernel()->RequestInterface<IEngineMap>();
	m_pConfigManager = Kernel()->RequestInterface<IConfigManager>();
	m_pConfig = m_pConfigManager->Values();
#if defined(CONF_AUTOUPDATE)
	m_pUpdater = Kernel()->RequestInterface<IUpdater>();
#endif
	m_pDiscord = Kernel()->RequestInterface<IDiscord>();
	m_pSteam = Kernel()->RequestInterface<ISteam>();
	m_pNotifications = Kernel()->RequestInterface<INotifications>();
	m_pStorage = Kernel()->RequestInterface<IStorage>();
	m_pHttp = Kernel()->RequestInterface<IEngineHttp>();

	m_DemoEditor.Init(&m_SnapshotDelta, &m_SnapshotDeltaSixup, m_pStorage);

#if defined(CONF_AUTOUPDATE)
	m_Updater.Init(m_pHttp);
#endif

	m_pConfigManager->RegisterCallback(IFavorites::ConfigSaveCallback, m_pFavorites);

	m_GhostRecorder.Init();
	m_GhostLoader.Init();
}

void CClient::InitConfigCommands()
{
	IGameClient *pGameClient = Kernel()->RequestInterface<IGameClient>();
	m_ServerBrowser.SetBaseInfo(&m_aNetClient[CONN_CONTACT], pGameClient->NetVersion());
	m_Friends.Init();
	m_Foes.Init(true);
}

void CClient::QmProbeSaveDirectory()
{
	if(m_pStorage == nullptr)
	{
		str_copy(m_aQmSaveDiagnostics, "save_dir=unknown\nprocess=integrity=unknown restricted=unknown\nwrite_probe=unknown");
		return;
	}
	char aSaveDir[IO_MAX_PATH_LENGTH] = "";
	m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, "", aSaveDir, sizeof(aSaveDir));
	char aProcess[128];
	QmProcessTokenDescription(aProcess, sizeof(aProcess));
	qm_storage::EnsureFolder(m_pStorage, qm_storage::RUNTIME_DIR);
	char aProbePath[IO_MAX_PATH_LENGTH];
	str_format(aProbePath, sizeof(aProbePath), "%s/.save_probe_%d", qm_storage::RUNTIME_DIR, pid());
	IOHANDLE Probe = m_pStorage->OpenFile(aProbePath, IOFLAG_WRITE, IStorage::TYPE_SAVE);
	m_QmSaveDirectoryWritable = Probe != nullptr;
	if(Probe != nullptr)
	{
		io_close(Probe);
		m_pStorage->RemoveFile(aProbePath, IStorage::TYPE_SAVE);
	}
	str_format(m_aQmSaveDiagnostics, sizeof(m_aQmSaveDiagnostics), "save_dir=%s\nprocess=%s\nwrite_probe=%s",
		aSaveDir, aProcess, m_QmSaveDirectoryWritable ? "ok" : "denied");
	if(!m_QmSaveDirectoryWritable)
	{
		// 诊断只在保存失败弹出系统对话框时展示，不额外增加启动弹窗。
		log_error("config", "save directory is not writable: %s (%s)", aSaveDir, aProcess);
	}
}

void CClient::Run()
{
#if defined(CONF_PLATFORM_ANDROID)
	ExportPendingQmMobileCrashReports(Storage());
	PruneQmMobileCrashReports(Storage());
#endif
	QmProbeSaveDirectory();
	m_LocalStartTime = m_GlobalStartTime = time_get();

	StartHangWatchdog();
	struct CHangWatchdogGuard
	{
		CClient *m_pClient;
		~CHangWatchdogGuard()
		{
			m_pClient->StopHangWatchdog();
		}
	} HangWatchdogGuard{this};

	if(m_GenerateTimeoutSeed)
	{
		GenerateTimeoutSeed();
	}

	unsigned int Seed;
	secure_random_fill(&Seed, sizeof(Seed));
	srand(Seed);

	if(g_Config.m_Debug)
	{
		g_UuidManager.DebugDump();
	}

	char aNetworkError[256];
	if(!InitNetworkClient(aNetworkError, sizeof(aNetworkError)))
	{
		log_error("client", "%s", aNetworkError);
		ShowMessageBox({.m_pTitle = "Network Error", .m_pMessage = aNetworkError});
		return;
	}

	OnStartupProgress(EStartupStage::HTTP);
	if(!m_pHttp->Init(std::chrono::seconds{1}))
	{
		const char *pErrorMessage = "Failed to initialize the HTTP client.";
		log_error("client", "%s", pErrorMessage);
		ShowMessageBox({.m_pTitle = "HTTP Error", .m_pMessage = pErrorMessage});
		return;
	}

	// init graphics
	OnStartupProgress(EStartupStage::GRAPHICS);
	m_pGraphics = CreateEngineGraphicsThreaded();
	Kernel()->RegisterInterface(m_pGraphics); // IEngineGraphics
	Kernel()->RegisterInterface(static_cast<IGraphics *>(m_pGraphics), false);
	{
		CMemoryLogger MemoryLogger;
		MemoryLogger.SetParent(log_get_scope_logger());
		bool Success;
		{
			CLogScope LogScope(&MemoryLogger);
			Success = m_pGraphics->Init() == 0;
		}
		if(!Success)
		{
			log_error("client", "Failed to initialize the graphics (see details above)");
			const std::string Message = std::string(
							    "Failed to initialize the graphics. See details below.\n\n"
							    "For detailed troubleshooting instructions please read our Wiki:\n"
							    "https://wiki.ddnet.org/wiki/GFX_Troubleshooting\n\n") +
						    MemoryLogger.ConcatenatedLines();
			const std::vector<IGraphics::CMessageBoxButton> vButtons = {
				{.m_pLabel = "Show Wiki"},
				{.m_pLabel = "OK", .m_Confirm = true, .m_Cancel = true},
			};
			const std::optional<int> MessageResult = ShowMessageBox({.m_pTitle = "Graphics Initialization Error", .m_pMessage = Message.c_str(), .m_vButtons = vButtons});
			if(MessageResult && *MessageResult == 0)
			{
				ViewLink("https://wiki.ddnet.org/wiki/GFX_Troubleshooting");
			}
			return;
		}
	}

#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_CRASHDUMP)
	gs_CrashMonitor.SetBackend(crashdump_graphics_backend_for_report());
#endif
	// 可见窗口先呈现干净的初始帧；隐藏窗口只清理后缓冲，等有效内容就绪再显示。
	OnStartupProgress(EStartupStage::FIRST_FRAME);
	Graphics()->Clear(0, 0, 0);
	if(Graphics()->WindowOpen())
		Graphics()->Swap();

	// init localization first, making sure all errors during init can be localized
	OnStartupProgress(EStartupStage::LANGUAGE);
	GameClient()->InitializeLanguage();

	// init sound, allowed to fail
	OnStartupProgress(EStartupStage::AUDIO);
	const bool SoundInitFailed = Sound()->Init() != 0;

#if defined(CONF_VIDEORECORDER)
	// init video recorder aka ffmpeg
	OnStartupProgress(EStartupStage::VIDEO);
	CVideo::Init();
#endif

	// init text render
	OnStartupProgress(EStartupStage::TEXT_RENDER);
	m_pTextRender = Kernel()->RequestInterface<IEngineTextRender>();
	if(!m_pTextRender->Init())
	{
		log_error("client", "Failed to initialize text rendering (see details above)");
		try
		{
			ShowMessageBox({.m_pTitle = "Text Rendering Error", .m_pMessage = "Failed to initialize text rendering. See the log for details."});
		}
		catch(const std::exception &Error)
		{
			// 低内存故障下，提示窗口分配失败也不能中断后续退出清理。
			log_error("client", "Failed to show text rendering initialization error: %s", Error.what());
		}
		return;
	}

	// init the input
	OnStartupProgress(EStartupStage::INPUT);
	Input()->Init();

	// init the editor
	OnStartupProgress(EStartupStage::EDITOR);
	m_pEditor->Init();

	OnStartupProgress(EStartupStage::SERVER_BROWSER);
	m_ServerBrowser.OnInit();
	// loads the existing ddnet info file if it exists
	LoadDDNetInfo();

	OnStartupProgress(EStartupStage::DEBUG_FONT);
	LoadDebugFont();

	if(Steam()->GetPlayerName())
	{
		str_copy(g_Config.m_SteamName, Steam()->GetPlayerName());
	}

	Graphics()->AddWindowResizeListener([this] { OnWindowResize(); });

	OnStartupProgress(EStartupStage::GAME_CLIENT);
	GameClient()->OnInit();

	OnStartupProgress(EStartupStage::FINALIZE);
	m_Fifo.Init(m_pConsole, g_Config.m_ClInputFifo, CFGFLAG_CLIENT);

	m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", "version " GAME_RELEASE_VERSION " on " CONF_PLATFORM_STRING " " CONF_ARCH_STRING, ColorRGBA(0.7f, 0.7f, 1.0f, 1.0f));
	if(GIT_SHORTREV_HASH)
	{
		char aBuf[64];
		str_format(aBuf, sizeof(aBuf), "git revision hash: %s", GIT_SHORTREV_HASH);
		m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", aBuf, ColorRGBA(0.7f, 0.7f, 1.0f, 1.0f));
	}

	// never start with the editor
	g_Config.m_ClEditor = 0;

	// process pending commands
	m_pConsole->StoreCommands(false);
	FinishQmConfigMigration();

	InitChecksum();
	m_pConsole->InitChecksum(ChecksumData());

	// request the new ddnet info from server if already past the welcome dialog
	if(g_Config.m_ClShowWelcome)
		g_Config.m_ClShowWelcome = 0;
	else
		RequestDDNetInfo();

	if(SoundInitFailed)
	{
		SWarning Warning(Localize("Sound error"), Localize("The audio device couldn't be initialised."));
		Warning.m_AutoHide = false;
		AddWarning(Warning);
	}

	// QmClient: 测试专用注入点（--qm-test-main-thread-assert）。放在主循环之前，
	// 模拟启动阶段的错误弹窗（网络/图形初始化失败等）阻塞主线程的情形：
	// 此时看门狗时钟仍在推进，可验证弹窗期间不会误报“客户端卡死”。
	if(gs_QmTestMainThreadAssert)
		dbg_assert_failed("qm test main thread assertion (--qm-test-main-thread-assert)");
#if defined(CONF_FAMILY_WINDOWS)
	if(gs_QmTestMainThreadException)
	{
		log_info("test/crashdump", "raising_noncontinuable_access_violation");
		const ULONG_PTR aParameters[] = {0, 1};
		RaiseException(EXCEPTION_ACCESS_VIOLATION, EXCEPTION_NONCONTINUABLE, 2, aParameters);
	}
#endif

	bool LastD = false;
	bool LastE = false;
	bool LastG = false;

	CFramePacer Pacer;
#if defined(CONF_FAMILY_WINDOWS)
	// 最低目标版本的 SDK 宏未公开 CREATE_WAITABLE_TIMER_HIGH_RESOLUTION。
	constexpr DWORD HighResolution = 0x00000002;
	const std::unique_ptr<void, decltype(&CloseHandle)> IdleTimer(
		CreateWaitableTimerExW(nullptr, nullptr, HighResolution, TIMER_MODIFY_STATE | SYNCHRONIZE), &CloseHandle);
	CNetworkWait::CInputHint WindowInput;
	CQmWindowsIdle WindowsIdle;
	const auto TryWaitForIdle = [&IdleTimer](int64_t DueTime, uint32_t TimeoutMs, bool WatchFocus) {
		using EWake = CQmWindowsIdle::EWake;
		if(WatchFocus && (SDL_HasEvent(SDL_EVENT_WINDOW_FOCUS_GAINED) || SDL_HasEvent(SDL_EVENT_QUIT)))
			return EWake::WINDOW;

		LARGE_INTEGER RelativeTime;
		RelativeTime.QuadPart = DueTime;
		HANDLE Timer = IdleTimer.get();
		const bool Armed = Timer && SetWaitableTimer(Timer, &RelativeTime, 0, nullptr, nullptr, FALSE);
		if(!WatchFocus)
			return Armed && WaitForSingleObject(Timer, TimeoutMs) != WAIT_FAILED ? EWake::ELAPSED : EWake::FAILED;

		// 后台等待要包含完整的鼠标消息。只等按键和鼠标按钮时，即使 SDL 一直在取消息，
		// Windows 也可能在几秒后把窗口判为未响应并盖上白色替身窗口。
		// 不取走消息，也不监听原始输入。同一截止时间内的重复唤醒由 CQmWindowsIdle 合并。
		const DWORD Count = Armed ? 1 : 0;
		const DWORD Wake = MsgWaitForMultipleObjectsEx(Count, Armed ? &Timer : nullptr, TimeoutMs, QS_SENDMESSAGE | QS_KEY | QS_MOUSE, 0);
		if(Wake == WAIT_FAILED)
			return EWake::FAILED;
		return Wake == WAIT_OBJECT_0 + Count ? EWake::WINDOW : EWake::ELAPSED;
	};
#endif
	int LastIdleRenderThrottleRate = -1;
	int LastRequestedRenderThrottleRate = -1;
	bool LastPerfLoggerActive = false;
	int64_t LastTickDiagnosticTime = 0;
	int LastTickDiagnosticState = -1;
	int LastTickDiagnosticGameTick = -1;
	int LastTickDiagnosticPredTick = -1;
	int TickDiagnosticFrameCount = 0;
	double TickDiagnosticFrameMsMax = 0.0;
	double TickDiagnosticUpdateMs = 0.0;
	int TickDiagnosticUpdateCalls = 0;
	double TickDiagnosticMaxUpdateMs = 0.0;
	double TickDiagnosticSnapshotPredictMs = 0.0;
	double TickDiagnosticResourceMs = 0.0;
	double TickDiagnosticRenderMs = 0.0;
	double TickDiagnosticSwapMs = 0.0;
	double FrameAccumulatedUpdateMs = 0.0;
	int FrameUpdateCalls = 0;
	double FrameMaxUpdateMs = 0.0;
	double FrameAccumulatedSnapshotPredictMs = 0.0;
	double FrameResourcePrepareMs = 0.0;
	double FrameAccumulatedRenderMs = 0.0;
	int FrameBackendBusyLoops = 0;
	int FrameRateLimitedLoops = 0;
	double FrameIdleWaitMs = 0.0;
	uint64_t PreviousSubmittedFrame = 0;
	double MainThreadBusyAccumMs = 0.0;

	// 没有加载帧的启动路径也走同一入口，避免后台渲染关闭时窗口始终隐藏。
	EnsureWindowShown();

	IFrameScheduler &Scheduler = *Kernel()->RequestInterface<IFrameScheduler>();
	const QmCrashContext::CPhaseScope LoopPhase(QmCrashContext::EPhase::MAIN_LOOP);
	// 主菜单仍然离线。进入循环就切换期限，后续地图加载帧也不能退回启动阶段。
	m_HangStartupStage = EStartupStage::NONE;
	UpdateHangHeartbeat();
	while(true)
	{
		const bool PerfEnabled = QmPerfEnabled();
		UpdateQmPerfFileLogger(); // 游戏内开关立即开/关性能日志文件（状态无变化时仅几次内存读）
		if(LastPerfLoggerActive != m_QmPerfFileLoggerActive)
		{
			LastPerfLoggerActive = m_QmPerfFileLoggerActive;
			m_QmPerfSnapshotGapConn = -1;
			m_QmPerfFrameMaxPollGapNs = 0;
			LastTickDiagnosticTime = 0;
			LastTickDiagnosticState = -1;
			LastTickDiagnosticGameTick = -1;
			LastTickDiagnosticPredTick = -1;
			TickDiagnosticFrameCount = 0;
			TickDiagnosticFrameMsMax = 0.0;
			TickDiagnosticUpdateMs = 0.0;
			TickDiagnosticUpdateCalls = 0;
			TickDiagnosticMaxUpdateMs = 0.0;
			TickDiagnosticSnapshotPredictMs = 0.0;
			TickDiagnosticResourceMs = 0.0;
			TickDiagnosticRenderMs = 0.0;
			TickDiagnosticSwapMs = 0.0;
			FrameAccumulatedUpdateMs = 0.0;
			FrameUpdateCalls = 0;
			FrameMaxUpdateMs = 0.0;
			FrameAccumulatedSnapshotPredictMs = 0.0;
			FrameResourcePrepareMs = 0.0;
			FrameAccumulatedRenderMs = 0.0;
			FrameBackendBusyLoops = 0;
			FrameRateLimitedLoops = 0;
			FrameIdleWaitMs = 0.0;
			PreviousSubmittedFrame = 0;
			MainThreadBusyAccumMs = 0.0;
		}
		// QmClient：日志开启期间按秒把生效配置的增量变化写进性能日志（见 perf_diagnostics.h）。
		if(m_QmPerfFileLoggerActive && time_get() - m_QmPerfLastConfigCheck >= time_freq())
		{
			m_QmPerfConfigSnapshot.Update(this);
			m_QmPerfLastConfigCheck = time_get();
		}
		// 始终测量主循环 CPU 忙时：后台预热必须看真实占用，不能把 vsync 休眠
		// 当成已用预算，否则高刷显示器上会永远算出 0 余量。
		CPerfTimer LoopTimer;
		// Swap 在 vsync 下会把等显示器的时间算进 LoopTimer；单独扣除后才是
		// 主线程实际可支配的 CPU 忙时。Swap 自身的阶段日志仍保留墙钟耗时。
		double MainThreadSwapMs = 0.0;
		bool MainThreadRenderActive = false;
		bool MainThreadFrameSubmitted = false;
		const IFrameScheduler::CFrame FrameScope(Scheduler, ++m_PerfFrame);
		QM_TRACY_FRAME_MARK();
		set_new_tick();
		// 输入、预测、镜头和所有视图使用本轮的同一份时间。实际耗时与网络截止时间仍用单调时钟。
		const int64_t FrameStart = time_get();
		if(g_Config.m_QmMotionProbe)
			qm_smoothness::g_Loop.Start(FrameStart);
		m_LocalTime = static_cast<double>(FrameStart - m_LocalStartTime) / time_freq();
		m_GlobalTime = static_cast<double>(FrameStart - m_GlobalStartTime) / time_freq();
		UpdateHangHeartbeat();

		// QmClient: 测试专用注入点（--qm-test-main-thread-stall）。主循环内阻塞一次，
		// 验证看门狗使用单调时钟后能在主线程阻塞期间真实写出卡死报告。
		if(gs_QmTestMainThreadStall)
		{
			gs_QmTestMainThreadStall = false;
#if defined(CONF_FAMILY_WINDOWS)
			QmTestStallPumpWindowMessages(12s); // 必须超过主循环的 10 秒阈值
#else
			std::this_thread::sleep_for(12s);
#endif
		}

		// 消费图形故障时先保存后端诊断、停止提交，再写报告并收尾。
		// 运行期图形故障不在主线程弹模态框，避免阻塞心跳造成误导性的 hang 报告。
		if(Graphics()->TakeFatalError())
		{
			if(HandleQmGraphicsFatalError())
				break;
		}

		// handle pending connects
		if(m_aCmdConnect[0])
		{
			str_copy(g_Config.m_UiServerAddress, m_aCmdConnect);
			Connect(m_aCmdConnect);
			m_aCmdConnect[0] = 0;
		}

		// handle pending demo play
		if(m_aCmdPlayDemo[0])
		{
			const char *pError = DemoPlayer_Play(m_aCmdPlayDemo, IStorage::TYPE_ALL_OR_ABSOLUTE);
			if(pError)
				log_error("demo_player", "playing passed demo file '%s' failed: %s", m_aCmdPlayDemo, pError);
			m_aCmdPlayDemo[0] = 0;
		}

		if(m_aCmdOpenPoses[0])
		{
			char aCommand[IO_MAX_PATH_LENGTH * 2 + 32];
			str_format(aCommand, sizeof(aCommand), "poses_open \"%s\"", m_aCmdOpenPoses);
			m_pConsole->ExecuteLine(aCommand, IConsole::CLIENT_ID_UNSPECIFIED, false);
			m_aCmdOpenPoses[0] = 0;
		}

		// handle pending map edits
		if(m_aCmdEditMap[0])
		{
			int Result = m_pEditor->HandleMapDrop(m_aCmdEditMap, IStorage::TYPE_ALL_OR_ABSOLUTE);
			if(Result)
				g_Config.m_ClEditor = true;
			else
				log_error("editor", "editing passed map file '%s' failed", m_aCmdEditMap);
			m_aCmdEditMap[0] = 0;
		}

		// update input
		m_HangInfo.MarkStage(QmHangDiagnostics::EMainStage::INPUT);
		{
			bool QuitRequested = std::exchange(m_QuitRequestedWhileLoading, false);
			if(PerfEnabled)
			{
				if(State() == IClient::STATE_ONLINE && !m_EditorActive && Graphics()->WindowActive())
					QmPerfMouse().Poll(time_get_nanoseconds().count());
				else
					QmPerfMouse().Interrupt();
				CPerfTimer StageTimer;
				QuitRequested |= Input()->Update() != 0;
				const double InputMs = StageTimer.ElapsedMs();
				if(QmPerfShouldLogDuration(InputMs, QuitRequested))
				{
					char aExtra[96];
					str_format(aExtra, sizeof(aExtra), "state=%d quit=%d", State(), QuitRequested ? 1 : 0);
					QmPerfLogStage("perf/main_thread", "input_update", InputMs, QuitRequested, this, nullptr, nullptr, aExtra);
				}
			}
			else
				QuitRequested |= Input()->Update() != 0;
			if(QuitRequested)
			{
				if(!GameClient()->PrepareForShutdown(true))
				{
					SetState(IClient::STATE_QUITTING); // SDL_EVENT_QUIT
					break;
				}
			}
		}

		if(g_Config.m_QmMotionProbe)
			qm_smoothness::g_Loop.Mark(qm_smoothness::SLoop::INPUT, time_get_impl());
		char aFile[IO_MAX_PATH_LENGTH];
		if(Input()->GetDropFile(aFile, sizeof(aFile)))
		{
			if(str_startswith(aFile, CONNECTLINK_NO_SLASH))
				HandleConnectLink(aFile);
			else if(str_endswith(aFile, ".demo"))
				HandleDemoPath(aFile);
			else if(str_endswith_nocase(aFile, ".poses"))
				HandlePosesPath(aFile);
			else if(str_endswith(aFile, ".map"))
				HandleMapPath(aFile);
		}

#if defined(CONF_AUTOUPDATE)
		if(PerfEnabled)
		{
			CPerfTimer StageTimer;
			Updater()->Update();
			QmPerfLogStage("perf/main_thread", "updater_update", StageTimer.ElapsedMs(), false, this);
		}
		else
			Updater()->Update();
#endif

		// update sound
		if(PerfEnabled)
		{
			CPerfTimer StageTimer;
			Sound()->Update();
			QmPerfLogStage("perf/main_thread", "sound_update", StageTimer.ElapsedMs(), false, this);
		}
		else
			Sound()->Update();

		if(CtrlShiftKey(KEY_D, LastD))
			g_Config.m_Debug ^= 1;

		// 调试图表与 Ctrl+Shift+D 同级：主循环全局处理，菜单/编辑器/游戏内都能切换。
		if(CtrlShiftKey(KEY_G, LastG))
			g_Config.m_ClShowPerf ^= 1;

		if(CtrlShiftKey(KEY_E, LastE) && !GameClient()->IsBindEditorActive())
		{
			if(g_Config.m_ClEditor)
				m_pEditor->OnClose();
			g_Config.m_ClEditor = g_Config.m_ClEditor ^ 1;
		}

		int IdleRenderThrottleRate = 0;
		bool Inactive = false;
		int64_t WakeTime = std::numeric_limits<int64_t>::max();
#if defined(CONF_PLATFORM_HARMONYOS)
		bool QmHarmonyYieldLoop = false;
#endif

		// render
		{
			if(g_Config.m_ClEditor)
			{
				if(!m_EditorActive)
				{
					Input()->MouseModeRelative();
					GameClient()->OnActivateEditor();
					m_pEditor->OnActivate();
					m_EditorActive = true;
				}
			}
			else if(m_EditorActive)
			{
				m_EditorActive = false;
			}

			m_HangInfo.MarkStage(QmHangDiagnostics::EMainStage::CLIENT_UPDATE);
			double ClientUpdateMs = 0.0;
			if(PerfEnabled)
			{
				CPerfTimer StageTimer;
				Update();
				ClientUpdateMs = StageTimer.ElapsedMs();
				if(QmPerfShouldLogDuration(ClientUpdateMs))
				{
					char aExtra[96];
					str_format(aExtra, sizeof(aExtra), "state=%d editor=%d", State(), m_EditorActive ? 1 : 0);
					QmPerfLogStage("perf/main_thread", "client_update", ClientUpdateMs, false, this, nullptr, nullptr, aExtra);
				}
			}
			else
				Update();
			if(g_Config.m_QmMotionProbe)
				qm_smoothness::g_Loop.Mark(qm_smoothness::SLoop::UPDATE_END, time_get_impl());
			if(PerfEnabled && ClientUpdateMs >= 8.0)
			{
				const double AccountedMs = m_QmPerfUpdatePumpMs + m_QmPerfUpdatePollMapLoadMs + m_QmPerfUpdateRedundancyMs +
							   m_QmPerfUpdateGameClientMs + m_QmPerfUpdateEditorMs +
							   m_QmPerfLastSnapshotPredictMs + m_QmPerfUpdateServerBrowserMs + m_QmPerfUpdateDiscordSteamMs;
				const double OtherMs = std::max(0.0, ClientUpdateMs - AccountedMs);
				char aPayload[512];
				str_format(aPayload, sizeof(aPayload),
					"event=update_spike_detail total_ms=%.3f pump_ms=%.3f poll_map_load_ms=%.3f redundancy_ms=%.3f gameclient_ms=%.3f editor_ms=%.3f snapshot_predict_ms=%.3f serverbrowser_ms=%.3f discord_steam_ms=%.3f other_ms=%.3f state=%d editor=%d",
					ClientUpdateMs,
					m_QmPerfUpdatePumpMs,
					m_QmPerfUpdatePollMapLoadMs,
					m_QmPerfUpdateRedundancyMs,
					m_QmPerfUpdateGameClientMs,
					m_QmPerfUpdateEditorMs,
					m_QmPerfLastSnapshotPredictMs,
					m_QmPerfUpdateServerBrowserMs,
					m_QmPerfUpdateDiscordSteamMs,
					OtherMs,
					State(),
					m_EditorActive ? 1 : 0);
				QmPerfLogPayloadForce("perf/main_thread", aPayload, this);
			}
			if(m_QmPerfFileLoggerActive)
			{
				FrameAccumulatedUpdateMs += ClientUpdateMs;
				++FrameUpdateCalls;
				FrameMaxUpdateMs = std::max(FrameMaxUpdateMs, ClientUpdateMs);
				FrameAccumulatedSnapshotPredictMs += m_QmPerfLastSnapshotPredictMs;
			}
			int64_t Now = time_get();

			m_HangInfo.MarkStage(QmHangDiagnostics::EMainStage::RENDER_PREPARE);
			bool IsRenderActive = (g_Config.m_GfxBackgroundRender || m_pGraphics->WindowOpen());
			MainThreadRenderActive = IsRenderActive;

			bool AsyncRenderOld = g_Config.m_GfxAsyncRenderOld;
			// 后台节拍按模式解析：跟随显示器 / 自定义 cl_refresh_rate_inactive / 不限。
			// 每帧重算，切换模式或显示器刷新率变化后无需重启；前台限帧更低时沿用前台值。
			const int DisplayRate = Graphics()->ScreenRefreshRate();
			const int InactiveRefreshRate = QmResolveBackgroundRefreshRate(QmBackgroundRefreshModeFromConfig(g_Config.m_QmBackgroundRefreshMode), g_Config.m_ClRefreshRateInactive, DisplayRate, g_Config.m_ClRefreshRate);
			Inactive = InactiveRefreshRate > 0 && !m_pGraphics->WindowActive();
			const int RefreshRate = Inactive ? InactiveRefreshRate : g_Config.m_ClRefreshRate;
			int GfxRefreshRate = g_Config.m_GfxRefreshRate;
			int RequestedRenderThrottleRate = 0;
			if(g_Config.m_GfxVsync == 0 && GfxRefreshRate == 0)
			{
				RequestedRenderThrottleRate = GameClient()->RenderThrottleRefreshRate();
				if(RequestedRenderThrottleRate > 0)
				{
					GfxRefreshRate = std::clamp(RequestedRenderThrottleRate, 10, 10000);
					IdleRenderThrottleRate = GfxRefreshRate;
				}
			}

#if defined(CONF_VIDEORECORDER)
			// keep rendering synced
			if(IVideo::Current())
			{
				AsyncRenderOld = false;
				GfxRefreshRate = 0;
				RequestedRenderThrottleRate = 0;
				IdleRenderThrottleRate = 0;
			}
#endif
			if(QmPerfEnabled() && (IdleRenderThrottleRate != LastIdleRenderThrottleRate || RequestedRenderThrottleRate != LastRequestedRenderThrottleRate))
			{
				char aPayload[192];
				str_format(aPayload, sizeof(aPayload), "event=idle_render_throttle rate=%d requested=%d configured=%d vsync=%d state=%d render_active=%d async_old=%d",
					IdleRenderThrottleRate, RequestedRenderThrottleRate, g_Config.m_GfxRefreshRate, g_Config.m_GfxVsync, State(), IsRenderActive ? 1 : 0, AsyncRenderOld ? 1 : 0);
				QmPerfLogPayload("perf/main_thread", aPayload, this);
				LastIdleRenderThrottleRate = IdleRenderThrottleRate;
				LastRequestedRenderThrottleRate = RequestedRenderThrottleRate;
			}
			const bool RenderDue = Pacer.Begin(Now, RefreshRate, GfxRefreshRate, IsRenderActive);
			const bool BackendReady = !RenderDue || !IsRenderActive || !AsyncRenderOld || m_pGraphics->IsIdle();
			if(m_QmPerfFileLoggerActive && IsRenderActive)
			{
				FrameBackendBusyLoops += RenderDue && !BackendReady;
				FrameRateLimitedLoops += !RenderDue;
			}

			using EConnectionWork = CFramePacer::EConnectionWork;
			EConnectionWork Work = EConnectionWork::NONE;
			if(State() == IClient::STATE_CONNECTING || State() == IClient::STATE_LOADING)
				Work = GameClient()->ConnectionResourcePreparationPending() ? EConnectionWork::PREPARING : EConnectionWork::WAITING;
			const bool Submitting = IsRenderActive && BackendReady && RenderDue;
			if(Pacer.ScheduleConnection(Now, Work, DisplayRate, Submitting))
			{
				CPerfTimer ResourcePrepareTimer(m_QmPerfFileLoggerActive);
				GameClient()->OnConnectionResourceUpdate();
				if(m_QmPerfFileLoggerActive)
					FrameResourcePrepareMs += ResourcePrepareTimer.ElapsedMs();
			}
			if(Submitting)
			{
				if(PerfEnabled)
				{
					m_PerfRenderLimit = Pacer.RenderRate();
					if(g_Config.m_GfxVsync && DisplayRate > 0 && (m_PerfRenderLimit == 0 || DisplayRate < m_PerfRenderLimit))
						m_PerfRenderLimit = DisplayRate;
				}
				// update frametime
				m_RenderFrameTime = (Now - m_LastRenderTime) / (float)time_freq();

				if(m_pBenchmarkFile)
				{
					char aBuf[64];
					str_format(aBuf, sizeof(aBuf), "Frametime %d us\n", (int)(m_RenderFrameTime * 1000000));
					io_write(m_pBenchmarkFile.get(), aBuf, str_length(aBuf));
					if(time_get() > m_BenchmarkStopTime)
					{
						m_pBenchmarkFile.reset();
						Quit();
					}
				}

				m_FrameTimeAverage = m_FrameTimeAverage * 0.9f + m_RenderFrameTime * 0.1f;

				Pacer.Submitted(Now);
				m_LastRenderTime = Now;

				// 合影超采样静帧：抓帧那一帧整幅画面改画到 N 倍离屏目标。
				// 必须在 Render() 之前开始——世界取景只由宽高比与相机缩放决定，
				// 换目标尺寸不会改变构图，但几何、皮肤与文字会按目标像素重新光栅化。
				// 皮肤闸门必须在离屏帧开始之前完成：闸门没放行就整帧跳过拍摄，
				// 等下一帧再试。否则这一帧已经把 default 皮肤画进离屏目标了。
				// 本帧是否走过「开离屏帧」这一步：闸门可能直到渲染后那次检查才放行，
				// 那一帧根本没有离屏目标，不能拿窗口帧缓冲冒充超采样成片。
				bool PoseOffscreenAttempted = false;
				if(m_PoseScreenshotPending && m_PoseScreenshotWarmupFrames == 0 && !PoseSkinsReadyForCapture())
				{
					// 本帧不进入离屏，也不提交截图；继续渲染窗口画面等待加载完成。
					// 上一帧若留下了活动离屏目标，必须先收口：离屏帧不允许跨帧存在。
					if(m_PoseOffscreenActive)
					{
						CImageInfo Discarded;
						m_pGraphics->EndOffscreenFrame(Discarded);
						Discarded.Free();
						m_PoseOffscreenActive = false;
					}
				}
				else if(m_PoseScreenshotPending && m_PoseScreenshotWarmupFrames == 0)
				{
					m_PoseOffscreenActive = BeginPoseOffscreenCapture();
					PoseOffscreenAttempted = true;
				}
#if defined(CONF_VIDEORECORDER)
				// 视频导出离屏帧：整幅画面画进跨帧复用的离屏目标（可选多采样），窗口照常回绘预览。
				// 必须在 Render() 之前开始（与静帧离屏同因：几何与文字按导出尺寸光栅化）。
				// Begin 失败分两种：超采样导出没有降级余地（窗口帧缓冲只有窗口大），直接让录制
				// 报错终止；纯 FSAA 导出本帧退回读窗口帧缓冲（丢一帧 AA，画面仍正确）。
				bool VideoOffscreenThisFrame = false;
				if(IVideo::Current() != nullptr)
				{
					if(m_VideoOffscreenPlan.m_Offscreen)
					{
						if(Graphics()->BeginVideoFrame(m_VideoOffscreenPlan.m_RenderWidth, m_VideoOffscreenPlan.m_RenderHeight, m_VideoOffscreenPlan.m_SampleCount))
						{
							VideoOffscreenThisFrame = true;
							IVideo::Current()->SetOffscreenCapture(true);
						}
						else if(m_VideoOffscreenPlan.m_Upscale)
						{
							log_error("videorecorder", "offscreen export target could not be created at %dx%d; stopping the recording",
								m_VideoOffscreenPlan.m_RenderWidth, m_VideoOffscreenPlan.m_RenderHeight);
							IVideo::Current()->FailCapture();
						}
						else
						{
							// 本帧由窗口路径接管（帧计数与队列语义两条路径一致）；
							// 下一帧继续尝试离屏，瞬时冲突（如静帧离屏）不会永久降级。
							if(!m_VideoOffscreenFailed)
							{
								m_VideoOffscreenFailed = true;
								log_warn("videorecorder", "offscreen video frame unavailable this pass; capturing from the window framebuffer");
							}
							IVideo::Current()->SetOffscreenCapture(false);
						}
					}
				}
				else
				{
					// 录制已结束：销毁复用的离屏目标并复位计划（幂等，未创建时无操作）。
					Graphics()->StopVideoFrame();
					m_VideoOffscreenPlan = SVideoOffscreenPlan{};
					m_VideoOffscreenFailed = false;
				}
#endif
				m_HangInfo.MarkStage(QmHangDiagnostics::EMainStage::FRAME_RENDER);
				const bool Probe = g_Config.m_QmMotionProbe || g_Config.m_QmInputLatencyProbe;
				if(Probe)
					qm_smoothness::Begin(*this, *m_pGraphics, g_Config.m_ClDummy, g_Config.m_QmMotionProbe, g_Config.m_QmInputLatencyProbe);
				double FrameRenderMs = 0.0;
				if(PerfEnabled)
				{
					CPerfTimer StageTimer;
					Render();
					FrameRenderMs = StageTimer.ElapsedMs();
					char aExtra[96];
					str_format(aExtra, sizeof(aExtra), "state=%d render_rate=%d throttle=%d", State(), GfxRefreshRate, RequestedRenderThrottleRate);
					QmPerfLogStage("perf/main_thread", "frame_render", FrameRenderMs, false, this, nullptr, nullptr, aExtra);
				}
				else
					Render();
				if(m_QmPerfFileLoggerActive)
					FrameAccumulatedRenderMs += FrameRenderMs;
#if defined(CONF_VIDEORECORDER)
				// 离屏帧收尾：结束目标（含 MSAA resolve）、回绘窗口保持预览；读回是
				// 异步的（一帧延迟），这里拿到的是上一帧的像素——首帧没有在途读回，
				// 空图像不提交（Submit 会按读回失败终止录制），最后一帧由 CVideo::Stop 结算。
				if(VideoOffscreenThisFrame && IVideo::Current() != nullptr)
				{
					CImageInfo FrameImage;
					if(!Graphics()->EndVideoFrame(FrameImage))
						IVideo::Current()->FailCapture();
					if(FrameImage.m_pData != nullptr)
						IVideo::Current()->SubmitOffscreenFrame(std::move(FrameImage));
					else
						FrameImage.Free();
				}
#endif
				// 合影截图：请求必须在 Swap() 之前提交——ScreenshotDirect 在 Swap 开头
				// 消费该标志，之后提交就要等下一帧；demo 暂停时根本没有下一帧。
				if(m_PoseScreenshotPending)
				{
					// 皮肤闸门已在渲染之前判定过；这里只需要确认它仍放行。
					if(m_PoseScreenshotWarmupFrames > 0)
						m_PoseScreenshotWarmupFrames--;
					else
						switch(qm_pose::DecideCaptureSubmit(m_PoseScreenshotScale, PoseOffscreenAttempted, m_PoseOffscreenActive, PoseSkinsReadyForCapture()))
						{
						case qm_pose::ECaptureSubmit::WAIT_FOR_SKINS:
							// 仍未就绪：本帧不提交截图，下一帧重试。
							// 闸门通过后不会再走这里；万一走到，也不能带着活动离屏目标
							// Swap——Vulkan 的渲染通道没结束就 Present 会卡死图形线程。
							if(m_PoseOffscreenActive)
							{
								CImageInfo Discarded;
								m_pGraphics->EndOffscreenFrame(Discarded);
								Discarded.Free();
								m_PoseOffscreenActive = false;
							}
							break;
						case qm_pose::ECaptureSubmit::DEFER_TO_NEXT_FRAME:
							// 闸门直到这次渲染之后才放行：本帧没开离屏帧，下一帧再拍。
							// 直接走窗口截图会让超采样请求静默降级成 1 倍（实测 4 倍
							// 在皮肤加载较慢时会掉成 1280x720，且日志里没有任何提示）。
							break;
						case qm_pose::ECaptureSubmit::SUBMIT_OFFSCREEN:
						case qm_pose::ECaptureSubmit::SUBMIT_WINDOW:
						{
							const bool Offscreen = m_PoseOffscreenActive;
							m_PoseScreenshotPending = false;
							m_PoseScreenshotHandled = true;
							// 超采样帧已经在离屏目标里画完，这里只负责读回并落盘；
							// 其余情况沿用原来的窗口帧缓冲截图。
							if(Offscreen)
								FinishPoseOffscreenCapture();
							else
							{
								// 1 倍走窗口截图：锐化必须在这里也生效，否则玩家把滑条拉到
								// 60% 却看不到任何变化（只有 2 倍以上才经过离屏的锐化）。
								const int SharpenAmount = m_PoseSharpenAmount;
								m_pGraphics->TakeScreenshot(m_aPoseScreenshotPath, [this, SharpenAmount](CImageInfo &&Image, const char *pPath) {
								if(SharpenAmount > 0 && Image.m_pData != nullptr)
									qm_pose::ApplyUnsharpMask(Image.m_pData, (int)Image.m_Width, (int)Image.m_Height, SharpenAmount);
								GameClient()->OnScreenshotTaken(std::move(Image), pPath); }, GameClient()->ScreenshotProcessor());
							}
							break;
						}
						}
				}
				if(Probe)
					qm_smoothness::ArmSwap();
				QM_TRACY_ZONE("GraphicsSwap");
				m_HangInfo.MarkStage(QmHangDiagnostics::EMainStage::GRAPHICS_SWAP);
				if(PerfEnabled)
				{
					CPerfTimer StageTimer;
					m_pGraphics->Swap(PerfFrame());
					MainThreadFrameSubmitted = true;
					if(Probe)
						qm_smoothness::End();
					MainThreadSwapMs = StageTimer.ElapsedMs();
					QmPerfMouse().Swap(g_Config.m_ClDummy, time_get_nanoseconds().count());
					char aExtra[96];
					str_format(aExtra, sizeof(aExtra), "state=%d render_rate=%d throttle=%d", State(), GfxRefreshRate, RequestedRenderThrottleRate);
					QmPerfLogStage("perf/main_thread", "graphics_swap", MainThreadSwapMs, false, this, nullptr, nullptr, aExtra);
				}
				else
				{
					CPerfTimer StageTimer;
					m_pGraphics->Swap();
					MainThreadFrameSubmitted = true;
					if(Probe)
						qm_smoothness::End();
					MainThreadSwapMs = StageTimer.ElapsedMs();
				}
				m_HangInfo.MarkStage(QmHangDiagnostics::EMainStage::FRAME_END);
				// 合影截图：TakeScreenshot 请求已在 Swap 之前提交，由本帧的 ScreenshotDirect
				// 消费；这里只负责撤掉合成快照，避免假角色留在之后的正常渲染里。
				if(m_PoseScreenshotHandled)
				{
					m_PoseScreenshotHandled = false;
					if(m_PoseCaptureKeepSession)
					{
						// 预览里的「拍一张」：照片已经在落盘路上，会话和取景都留着，
						// 玩家可以接着调整构图再拍，或者当场切去渲染。
						m_PoseCaptureKeepSession = false;
					}
					else
					{
						// 实体层覆盖只属于这次拍摄，拍完立刻还原玩家的背景设置。
						if(m_PoseEntityOverlayPrevious >= 0)
						{
							g_Config.m_ClOverlayEntities = m_PoseEntityOverlayPrevious;
							m_PoseEntityOverlayPrevious = -1;
						}
						// 静帧已经落盘，停止显示合影。仍在录制时保留合影会话。
						if(!IVideo::Current())
							LeavePoseSession();
						else
							ClearSyntheticSnapshot();
					}
				}
				// 逐帧阶段日志按「容量或耗时」攒批落盘：帧统计不参与明细限流，
				// 这里把帧号与帧耗时压成一条 frame_batch 事件，避免逐帧刷屏。
				if(PerfEnabled && QmPerfEnabled() && m_QmPerfFileLoggerActive)
				{
					const int64_t FrameEnd = time_get_nanoseconds().count();
					const double FrameMs = m_QmPerfLastFrameEnd != 0 ? (FrameEnd - m_QmPerfLastFrameEnd) * 1000.0 / time_freq() : 0.0;
					m_QmPerfLastFrameEnd = FrameEnd;

					const int Conn = g_Config.m_ClDummy;
					const int CurrentTick = GameTick(Conn);
					const int PredTick = PredGameTick(Conn);
					const int CurrentState = State();
					const bool EditorActive = m_EditorActive;
					const bool WindowActive = m_pGraphics->WindowActive() != 0;
					const SQmPerfFrameScope Scope{CurrentState, WindowActive, EditorActive, PerfRenderLimit(),
						g_Config.m_QmGaussianBlur ? g_Config.m_QmBlurMode : -1, EditorActive ? IGameClient::SPerfUiState{} : GameClient()->PerfUiState()};
					m_QmPerfFrameBatch.RecordAndLog(PerfFrame(), FrameMs, this, Scope);
					const double IntervalUpdateMs = FrameAccumulatedUpdateMs;
					const int IntervalUpdateCalls = FrameUpdateCalls;
					const double IntervalMaxUpdateMs = FrameMaxUpdateMs;
					const double IntervalSnapshotPredictMs = FrameAccumulatedSnapshotPredictMs;
					const double IntervalResourcePrepareMs = std::exchange(FrameResourcePrepareMs, 0.0);
					const double IntervalRenderMs = FrameAccumulatedRenderMs;
					const double IntervalSwapMs = MainThreadSwapMs;
					const int BackendBusyLoops = std::exchange(FrameBackendBusyLoops, 0);
					const int RateLimitedLoops = std::exchange(FrameRateLimitedLoops, 0);
					const double IdleWaitMs = std::exchange(FrameIdleWaitMs, 0.0);
					const uint64_t PriorFrame = std::exchange(PreviousSubmittedFrame, PerfFrame());
					const auto MaxPollGapNs = std::exchange(m_QmPerfFrameMaxPollGapNs, 0);
					FrameAccumulatedUpdateMs = 0.0;
					FrameUpdateCalls = 0;
					FrameMaxUpdateMs = 0.0;
					FrameAccumulatedSnapshotPredictMs = 0.0;
					FrameAccumulatedRenderMs = 0.0;

					if(FrameMs >= QM_PERF_SLOW_FRAME_MS)
					{
						char aPayload[1024];
						const bool HasSnapshot = CurrentState == IClient::STATE_ONLINE && m_aSnapshotStreams[Conn].LastTime() > 0;
						str_format(aPayload, sizeof(aPayload),
							"event=slow_frame_diag frame_ms=%.3f update_ms=%.3f update_calls=%d update_max_ms=%.3f snapshot_predict_ms=%.3f resource_prepare_ms=%.3f render_ms=%.3f swap_ms=%.3f state=%d editor=%d game_tick=%d prev_game_tick=%d pred_tick=%d intra_tick=%.4f pred_intra_tick=%.4f game_tick_time_ms=%.3f prediction_lead_ms=%.3f prediction_margin_ms=%.3f monotonic_ms=%.3f snapshot_age_ms=%.3f snapshot_tick=%d snapshot_delivery_stalled=%d max_pump_gap_ms=%.3f backend_busy_loops=%d rate_limited_loops=%d idle_wait_ms=%.3f window_active=%d inactive_throttle=%d render_limit=%d previous_submit_frame=%" PRIu64,
							FrameMs,
							IntervalUpdateMs,
							IntervalUpdateCalls,
							IntervalMaxUpdateMs,
							IntervalSnapshotPredictMs,
							IntervalResourcePrepareMs,
							IntervalRenderMs,
							IntervalSwapMs,
							CurrentState,
							EditorActive ? 1 : 0,
							CurrentTick,
							PrevGameTick(Conn),
							PredTick,
							IntraGameTick(Conn),
							PredIntraGameTick(Conn),
							GameTickTime(Conn) * 1000.0f,
							CurrentState == IClient::STATE_ONLINE ? PredictionLeadMs() : -1.0f,
							CurrentState == IClient::STATE_ONLINE ? PredictionMarginMs() : -1.0f,
							FrameEnd / 1000000.0, HasSnapshot ? (FrameEnd - m_aSnapshotStreams[Conn].LastTime()) / 1000000.0 : -1.0,
							HasSnapshot ? m_aSnapshotStreams[Conn].PublishedTick() : -1,
							HasSnapshot && m_QmPerfSnapshotGapConn == Conn && m_QmPerfSnapshotGap.HasProgress() ? (int)m_QmPerfSnapshotGap.Stalled() : -1,
							MaxPollGapNs > 0 ? MaxPollGapNs / 1000000.0 : -1.0,
							BackendBusyLoops, RateLimitedLoops, IdleWaitMs, WindowActive ? 1 : 0, Inactive ? 1 : 0, GfxRefreshRate ? GfxRefreshRate : RefreshRate, PriorFrame);
						QmPerfLogPayload("perf/tick", aPayload, this);
					}

					TickDiagnosticFrameCount++;
					TickDiagnosticFrameMsMax = std::max(TickDiagnosticFrameMsMax, FrameMs);
					TickDiagnosticUpdateMs += IntervalUpdateMs;
					TickDiagnosticUpdateCalls += IntervalUpdateCalls;
					TickDiagnosticMaxUpdateMs = std::max(TickDiagnosticMaxUpdateMs, IntervalMaxUpdateMs);
					TickDiagnosticSnapshotPredictMs += IntervalSnapshotPredictMs;
					TickDiagnosticResourceMs += IntervalResourcePrepareMs;
					TickDiagnosticRenderMs += IntervalRenderMs;
					TickDiagnosticSwapMs += IntervalSwapMs;
					if(LastTickDiagnosticTime == 0)
						LastTickDiagnosticTime = FrameEnd;
					if(FrameEnd - LastTickDiagnosticTime >= time_freq() / 4)
					{
						const double SampleIntervalMs = (FrameEnd - LastTickDiagnosticTime) * 1000.0 / time_freq();
						const int GameTickDelta = LastTickDiagnosticState == CurrentState && LastTickDiagnosticGameTick >= 0 && CurrentState == IClient::STATE_ONLINE ? CurrentTick - LastTickDiagnosticGameTick : -1;
						const int PredTickDelta = LastTickDiagnosticState == CurrentState && LastTickDiagnosticPredTick >= 0 && CurrentState == IClient::STATE_ONLINE ? PredTick - LastTickDiagnosticPredTick : -1;
						char aPayload[640];
						str_format(aPayload, sizeof(aPayload),
							"event=render_tick_sample interval_ms=%.1f render_frames=%d max_frame_ms=%.3f update_ms=%.3f update_calls=%d max_update_ms=%.3f snapshot_predict_ms=%.3f resource_prepare_ms=%.3f render_ms=%.3f swap_ms=%.3f state=%d editor=%d game_tick=%d game_tick_delta=%d prev_game_tick=%d pred_tick=%d pred_tick_delta=%d intra_tick=%.4f pred_intra_tick=%.4f game_tick_time_ms=%.3f prediction_lead_ms=%.3f prediction_margin_ms=%.3f",
							SampleIntervalMs,
							TickDiagnosticFrameCount,
							TickDiagnosticFrameMsMax,
							TickDiagnosticUpdateMs,
							TickDiagnosticUpdateCalls,
							TickDiagnosticMaxUpdateMs,
							TickDiagnosticSnapshotPredictMs,
							TickDiagnosticResourceMs,
							TickDiagnosticRenderMs,
							TickDiagnosticSwapMs,
							CurrentState,
							EditorActive ? 1 : 0,
							CurrentTick,
							GameTickDelta,
							PrevGameTick(Conn),
							PredTick,
							PredTickDelta,
							IntraGameTick(Conn),
							PredIntraGameTick(Conn),
							GameTickTime(Conn) * 1000.0f,
							CurrentState == IClient::STATE_ONLINE ? PredictionLeadMs() : -1.0f,
							CurrentState == IClient::STATE_ONLINE ? PredictionMarginMs() : -1.0f);
						QmPerfLogPayload("perf/tick", aPayload, this);
						LastTickDiagnosticTime = FrameEnd;
						LastTickDiagnosticState = CurrentState;
						LastTickDiagnosticGameTick = CurrentTick;
						LastTickDiagnosticPredTick = PredTick;
						TickDiagnosticFrameCount = 0;
						TickDiagnosticFrameMsMax = 0.0;
						TickDiagnosticUpdateMs = 0.0;
						TickDiagnosticUpdateCalls = 0;
						TickDiagnosticMaxUpdateMs = 0.0;
						TickDiagnosticSnapshotPredictMs = 0.0;
						TickDiagnosticResourceMs = 0.0;
						TickDiagnosticRenderMs = 0.0;
						TickDiagnosticSwapMs = 0.0;
					}
				}
				// 只在连接/加载阶段记录，避免菜单和游戏内每帧刷屏
				if(g_Config.m_QmGraphicsTrace >= 3 &&
					(State() == IClient::STATE_CONNECTING || State() == IClient::STATE_LOADING))
					dbg_msg("gfx/swap", "swap source=mainloop state=%d", State());
			}
			WakeTime = Pacer.WakeTime(Now, Inactive);
			if(IdleRenderThrottleRate > 0 && !RefreshRate && WakeTime == std::numeric_limits<int64_t>::max())
				WakeTime = Now + time_freq() / IdleRenderThrottleRate;
#if defined(CONF_PLATFORM_HARMONYOS)
			// 鸿蒙上图形线程与主线程共享有限的大核预算。完全无限循环时主循环会以
			// 一万赫兹以上空转；渲染已到期但图形后端尚未空闲时（例如设置页这类
			// 后端耗时超过帧预算的页面）同样会持续空转并反复 Update，反过来抢走
			// 图形线程的 CPU 并拖低帧率。两种情况下都给主循环 1000 Hz 轮询上限，
			// 对 500+ FPS 目标没有影响，也保留输入和网络轮询。
			const bool BackendBusyWait = IsRenderActive && RenderDue && !BackendReady;
			if(!Inactive && m_pGraphics->WindowActive() &&
				((RefreshRate == 0 && GfxRefreshRate == 0) || BackendBusyWait))
				QmHarmonyYieldLoop = true;
#endif
		}

		m_HangInfo.MarkStage(QmHangDiagnostics::EMainStage::FRAME_END);
		AutoScreenshot_Cleanup();
		AutoStatScreenshot_Cleanup();
		AutoCSV_Cleanup();

		// QmClient: 渲染帧收尾，结算本帧文本统计（容器创建/字形光栅化），
		// 超阈值帧会打 text_frame_stats 日志用于定位文本渲染卡顿。
		TextRender()->QmTextFrameEnd();

		m_Fifo.Update();
		const double LoopMs = LoopTimer.ElapsedMs();
		const double BusyMs = std::max(0.0, LoopMs - MainThreadSwapMs);
		if(MainThreadRenderActive)
		{
			MainThreadBusyAccumMs += BusyMs;
			if(MainThreadFrameSubmitted)
			{
				m_MainThreadFrameTime = (float)(MainThreadBusyAccumMs / 1000.0);
				if(m_MainThreadFrameTimeAverage <= 0.0f)
					m_MainThreadFrameTimeAverage = m_MainThreadFrameTime;
				else
					m_MainThreadFrameTimeAverage = m_MainThreadFrameTimeAverage * 0.9f + m_MainThreadFrameTime * 0.1f;
				MainThreadBusyAccumMs = 0.0;
			}
		}
		else
			MainThreadBusyAccumMs = 0.0;
		if(PerfEnabled)
			QmPerfLogStage("perf/main_thread", "loop_total", LoopMs, false, this);

		if(State() == IClient::STATE_QUITTING || State() == IClient::STATE_RESTARTING)
			break;

		// 收到握手确认或关闭后，下一次 PumpNetwork 已能推进。保留原有连接处理顺序，
		// 只跳过这次帧尾等待，避免限帧时双方都在等客户端发下一条消息。
		bool WaitScheduled = WakeTime != std::numeric_limits<int64_t>::max();
#if defined(CONF_PLATFORM_HARMONYOS)
		WaitScheduled = WaitScheduled || QmHarmonyYieldLoop;
#endif
		if(WaitScheduled && ConnectionTransition(CONN_MAIN) == CNetClient::ETransition::NONE &&
			ConnectionTransition(CONN_DUMMY) == CNetClient::ETransition::NONE)
		{
			m_HangInfo.MarkStage(QmHangDiagnostics::EMainStage::IDLE_WAIT);
			const auto WaitStart = time_get_nanoseconds();
			if(State() == IClient::STATE_ONLINE && m_aPredTick[g_Config.m_ClDummy] > 0 && !Inactive && WakeTime != std::numeric_limits<int64_t>::max())
			{
				const int64_t TickStart = m_aPredTick[g_Config.m_ClDummy] * time_freq() / GameTickSpeed();
				WakeTime = CNetworkWait::PredictionDeadline(WaitStart.count(), WakeTime, TickStart, [this](int64_t At) { return m_Timeline.PredictAt(At); });
			}
			const int64_t EffectiveWakeTime =
#if defined(CONF_PLATFORM_HARMONYOS)
				QmHarmonyYieldLoop ? time_get() + time_freq() / 1000 :
#endif
						     WakeTime;
			const std::chrono::nanoseconds Deadline(EffectiveWakeTime);
			std::chrono::nanoseconds WaitTime = Deadline - WaitStart;
#if defined(CONF_PLATFORM_HARMONYOS)
			// OpenHarmony 的 select 在 UDP/WebSocket 组合下会立即返回就绪，主循环
			// 因此完全不休眠并空转。这里直接按 1ms 粒度睡眠，输入和网络仍以
			// 1000 Hz 轮询，避免主线程抢走图形线程的 CPU。
			if(QmHarmonyYieldLoop)
			{
				const auto LoopTime = std::chrono::duration_cast<std::chrono::nanoseconds>(
					std::chrono::duration<double, std::milli>(LoopMs));
				WaitTime = std::chrono::nanoseconds(1000000) - LoopTime;
			}
			if(WaitTime > 0ns)
				SDL_DelayPrecise(std::min(WaitTime, std::chrono::nanoseconds(1000000)).count());
#else
			const auto SleepFor = [&](std::chrono::nanoseconds Delay) {
#if defined(CONF_FAMILY_WINDOWS)
				// 避免 SDL 精确延时在截止时间过后仍循环等待，阻塞下一次主循环心跳。
				WindowsIdle.Wait(Delay, Deadline, Inactive, TryWaitForIdle, ::Sleep);
#else
				if(Delay > 0ns)
					SDL_DelayPrecise(Delay.count());
#endif
			};
			auto *const pMainSocket = m_aNetClient[CONN_MAIN].m_Socket;
			if(Inactive || !pMainSocket)
				SleepFor(WaitTime);
			else if(WaitTime > 0ns)
			{
				// 列表、局域网和旧版延迟查询走独立套接字。只在等回复时加入监听，仍交回原顺序收包。
				auto *const pDummySocket = m_aNetClient[CONN_DUMMY].m_Socket;
				auto *const pContactSocket = m_aNetClient[CONN_CONTACT].m_Socket;
				const bool FallbackPing = !m_ServerCapabilities.m_PingEx && m_CurrentServerCurrentPingTime >= 0 &&
							  WaitStart.count() - m_CurrentServerCurrentPingTime < time_freq() * NET_TOKENCACHE_PACKETEXPIRY;
				const bool CurrentQuery = State() == IClient::STATE_ONLINE && (m_CurrentServerInfoRequestTime > 0 || FallbackPing);
				bool WatchContact = pContactSocket && (CurrentQuery || m_ServerBrowser.AwaitingUdpReplies(WaitStart.count()));
#if defined(CONF_WEBSOCKETS)
				// 多路原生等待无法观察 WebSocket 内部队列。保留这些平台已有的等待路径，避免空唤醒。
				if(WatchContact && ((m_aNetClient[CONN_MAIN].NetType() | m_aNetClient[CONN_DUMMY].NetType() | m_aNetClient[CONN_CONTACT].NetType()) &
							   (NETTYPE_WEBSOCKET_IPV4 | NETTYPE_WEBSOCKET_IPV6)))
					WatchContact = false;
#endif
				const CNetworkWait::SState Sources{
					{true, m_aNetClient[CONN_MAIN].HasBufferedPacket()},
					{pDummySocket != nullptr, m_aNetClient[CONN_DUMMY].HasBufferedPacket()},
					DummyConnected(),
					DummyConnecting(),
					State() == IClient::STATE_CONNECTING || State() == IClient::STATE_LOADING,
					m_pMapDownloadWriter && m_pMapDownloadWriter->Backlogged(),
					WatchContact};
				const auto PendingInput = [&] {
#if defined(CONF_FAMILY_WINDOWS)
					// 原始输入可能尚未转换成 SDL 事件。只观察提示，不提前取走或派发系统消息。
					const DWORD Status = GetQueueStatus(QS_INPUT);
					if(WindowInput.Observe(HIWORD(Status) & QS_INPUT, LOWORD(Status) & QS_INPUT))
						return true;
#endif
					return SDL_HasEvents(SDL_EVENT_QUIT, SDL_EVENT_FINGER_CANCELED);
				};
				NETSOCKET aSockets[NUM_CONNS];
				size_t NumSockets = 0;
				const auto WaitForRead = [&](CNetworkWait::SReaders Readers, std::chrono::nanoseconds Slice, [[maybe_unused]] bool WatchInput) {
					// 一次等待期间连接集合不变。输入已排队或已到截止时间时无需准备套接字。
					if(!NumSockets)
					{
						if(Readers.m_Main)
							aSockets[NumSockets++] = pMainSocket;
						if(Readers.m_Dummy)
							aSockets[NumSockets++] = pDummySocket;
						if(Readers.m_Contact)
							aSockets[NumSockets++] = pContactSocket;
					}
#if defined(CONF_FAMILY_WINDOWS)
					if(WatchInput && Slice > 0ns)
						return net_udp_wait_input(aSockets, NumSockets, Slice, IdleTimer.get(), WindowInput.NewInputOnly());
#endif
					const bool Ready = NumSockets == 1 ? net_socket_read_wait(aSockets[0], Slice) != 0 :
									     !net_udp_queues_empty(aSockets, NumSockets, Slice);
					return Ready ? ENetUdpWake::READABLE : ENetUdpWake::QUIET;
				};
				const auto WaitWhilePaused = [&](std::chrono::nanoseconds Delay) {
#if defined(CONF_FAMILY_WINDOWS)
					// 下载写盘或加载预算暂停网络时，仍允许窗口输入打断这一次短等待。
					if(IdleTimer && Delay >= 100ns)
					{
						const auto Before = time_get_nanoseconds();
						const auto Wake = net_udp_wait_input(nullptr, 0, Delay, IdleTimer.get(), WindowInput.NewInputOnly());
						if(Wake == ENetUdpWake::QUIET || PendingInput())
							return;
						Delay -= time_get_nanoseconds() - Before;
					}
#endif
					SleepFor(Delay);
				};
				m_NetworkWait.Wait(WaitStart, Deadline, Sources, time_get_nanoseconds, PendingInput, WaitForRead, WaitWhilePaused);
			}
#endif
			if(m_QmPerfFileLoggerActive && Deadline > WaitStart)
				FrameIdleWaitMs += (time_get_nanoseconds() - WaitStart).count() / 1000000.0;
		}
	}

	UpdateHangHeartbeat(QmHangDiagnostics::EMainStage::SHUTDOWN);
	const QmCrashContext::CPhaseScope ShutdownPhase(QmCrashContext::EPhase::SHUTDOWN);
	GameClient()->RenderShutdownMessage();
	DisconnectInternal();

	if(!m_pConfigManager->Save())
	{
		/*
		char aError[128] = "";
		for(ConfigDomain ConfigDomain = ConfigDomain::START; ConfigDomain < ConfigDomain::NUM; ++ConfigDomain)
		{
			if(DIDNTFAIL)
				continue
			if(aError[0] != '\0')
				str_append(aError, ", ");
			str_append(s_aConfigDomains[ConfigDomain].m_aConfigPath);
		}
		*/
		const char *pSaveError = m_pConfigManager->LastSaveError();
		char aMessage[1024];
		str_format(aMessage, sizeof(aMessage), "%s\n%s\n%s",
			Localize("Error saving settings"),
			pSaveError[0] != '\0' ? pSaveError : "stage=unknown",
			m_aQmSaveDiagnostics[0] != '\0' ? m_aQmSaveDiagnostics : "save_dir=unknown");
		m_vQuittingWarnings.emplace_back(aMessage);
	}

	// QmClient: 配置已保存，启动退出兜底看门狗；若退出清理（如驱动销毁渲染上下文、
	// 图形设备丢失弹出的错误框）挂起，超时后强制结束进程，避免用户手动杀进程。
	StartForcedExitWatchdog();

	// QmClient: 退出清理可能因驱动/GPU 挂起长时间无响应，窗口会停留在最后一次
	// present 的旧帧上（实测为游戏画面），看起来像卡死。这里不经渲染线程直接隐藏
	// 窗口；即便后续步骤挂起并最终由兜底看门狗强杀，用户看到的也是干净的退出。
	Graphics()->HideWindow();
	dbg_msg("perf/client", "event=shutdown_step step=window_hidden");

	m_ServerBrowser.Shutdown();
	dbg_msg("perf/client", "event=shutdown_step step=server_browser");
	m_Fifo.Shutdown();
	dbg_msg("perf/client", "event=shutdown_step step=fifo");
	m_pHttp->Shutdown();
	dbg_msg("perf/client", "event=shutdown_step step=http");
	// 性能日志的异步关闭任务只持有日志对象；退出时在这里同步接管，
	// 不把未完成的文件关闭留给作业线程。
	if(m_pQmPerfFileSwitch != nullptr)
		m_pQmPerfFileSwitch->FinishPending();
	Engine()->ShutdownJobs();
	dbg_msg("perf/client", "event=shutdown_step step=jobs");

	// Stop the hang watchdog AFTER ShutdownJobs() so that hangs occurring
	// during the shutdown sequence (e.g. a stuck non-abortable job) are
	// still detected and reported while we wait.
	StopHangWatchdog();
	dbg_msg("perf/client", "event=shutdown_step step=hang_watchdog");

	GameClient()->RenderShutdownMessage();
	dbg_msg("perf/client", "event=shutdown_step step=render_shutdown_message");
	if(m_QmPerfFileLoggerActive)
		FinishQmPerfSession(true);
	GameClient()->OnShutdown();
	dbg_msg("perf/client", "event=shutdown_step step=game_client");
	DestroyEditor();
	dbg_msg("perf/client", "event=shutdown_step step=editor");

	// close sockets
	for(unsigned int i = 0; i < std::size(m_aNetClient); i++)
		m_aNetClient[i].Close();
	dbg_msg("perf/client", "event=shutdown_step step=sockets");

	// shutdown text render while graphics are still available
	m_pTextRender->Shutdown();
	dbg_msg("perf/client", "event=shutdown_step step=text_render");

	// 看门狗由 main 在图形、kernel 和 SDL 清理完成后解除。
	dbg_msg("perf/client", "event=shutdown_step step=done");
}

void CClient::FinishQmConfigMigration()
{
	if(!QmConfigMigrationPending(m_pStorage))
		return;

	if(!m_pConfigManager->Save(true) || !QmFinalizeConfigMigration(m_pStorage))
	{
		AddWarning(SWarning(Localize("Error saving settings")));
		return;
	}
	log_info("config", "Merged managed client configs into qmclient/settings.cfg");
}

bool CClient::InitNetworkClient(char *pError, size_t ErrorSize)
{
	NETADDR BindAddr;
	if(g_Config.m_Bindaddr[0] == '\0')
	{
		mem_zero(&BindAddr, sizeof(BindAddr));
	}
	else if(net_host_lookup(g_Config.m_Bindaddr, &BindAddr, NETTYPE_ALL) != 0)
	{
		str_format(pError, ErrorSize, "The configured bindaddr '%s' cannot be resolved.", g_Config.m_Bindaddr);
		return false;
	}
	BindAddr.type = NETTYPE_ALL;
	for(size_t i = 0; i < std::size(m_aNetClient); i++)
	{
		if(!InitNetworkClientImpl(BindAddr, i, pError, ErrorSize))
		{
			return false;
		}
	}
	return true;
}

bool CClient::InitNetworkClientImpl(NETADDR BindAddr, int Conn, char *pError, size_t ErrorSize)
{
	int *pPort;
	const char *pName;
	switch(Conn)
	{
	case CONN_MAIN:
		pPort = &g_Config.m_ClPort;
		pName = "main";
		break;
	case CONN_DUMMY:
		pPort = &g_Config.m_ClDummyPort;
		pName = "dummy";
		break;
	case CONN_CONTACT:
		pPort = &g_Config.m_ClContactPort;
		pName = "contact";
		break;
	default:
		dbg_assert_failed("unreachable");
	}
	if(m_aNetClient[Conn].State() != NETSTATE_OFFLINE)
	{
		str_format(pError, ErrorSize, "Could not open network client %s while already connected.", pName);
		return false;
	}
	if(*pPort < 1024) // Reject users setting ports that we don't want to use
		*pPort = 0;
	BindAddr.port = *pPort;
	const bool LowLatency = g_Config.m_QmNetQos && (Conn == CONN_MAIN || Conn == CONN_DUMMY);
	if(m_aNetClient[Conn].m_Socket)
	{
		if(m_aNetClient[Conn].Rebind(BindAddr, LowLatency))
			return true;
		str_format(pError, ErrorSize, "Could not rebind network client %s to port %d, keeping a working socket.", pName, *pPort);
		return false;
	}

	// 首次启动或恢复已关闭的套接字时，保留端口不可用时尝试随机端口的策略。
	unsigned RemainingAttempts = 25;
	while(!m_aNetClient[Conn].Open(BindAddr, LowLatency))
	{
		--RemainingAttempts;
		if(RemainingAttempts == 0)
		{
			if(g_Config.m_Bindaddr[0])
				str_format(pError, ErrorSize, "Could not open network client %s, try changing or unsetting the bindaddr '%s'.", pName, g_Config.m_Bindaddr);
			else
				str_format(pError, ErrorSize, "Could not open network client %s.", pName);
			return false;
		}
		if(BindAddr.port != 0)
			BindAddr.port = 0;
	}
	return true;
}

bool CClient::CtrlShiftKey(int Key, bool &Last)
{
	if(Input()->ModifierIsPressed() && Input()->ShiftIsPressed() && !Last && Input()->KeyIsPressed(Key))
	{
		Last = true;
		return true;
	}
	else if(Last && !Input()->KeyIsPressed(Key))
	{
		Last = false;
	}

	return false;
}

void CClient::Con_Connect(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pSelf->HandleConnectLink(pResult->GetString(0));
}

void CClient::Con_Disconnect(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pSelf->Disconnect();
}

void CClient::Con_QmTimeoutDisconnect(IConsole::IResult *pResult, void *pUserData)
{
	static_cast<CClient *>(pUserData)->HandleTimeoutDisconnect(qm_timeout_disconnect::ParseAction(pResult->GetString(0)));
}

void CClient::Con_QmTimeoutReclaim(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = static_cast<CClient *>(pUserData);
	const char *pTarget = pResult->GetString(0);
	const bool ForDummy = str_comp_nocase(pTarget, "dummy") == 0;
	if(pTarget[0] && !ForDummy && str_comp_nocase(pTarget, "main") != 0)
	{
		pSelf->m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", "Usage: qm_timeout_reclaim [main|dummy]", gs_ClientNetworkErrPrintColor);
		return;
	}
	if(pSelf->State() != STATE_ONLINE || (ForDummy && !pSelf->DummyConnected()))
	{
		pSelf->m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", "The requested connection must be online to reclaim a Tee.", gs_ClientNetworkErrPrintColor);
		return;
	}
	const auto &Store = pSelf->m_DetachedTimeoutStore;
	if(!Store.Valid() || (ForDummy && !Store.HadDummy()))
	{
		pSelf->m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", "No detached Tee recorded for this target.", gs_ClientNetworkErrPrintColor);
		return;
	}
	const int Conn = ForDummy ? CONN_DUMMY : CONN_MAIN;
	// 同一域名或多地址连接串也可能连到不同服务器，认领前核对实际收包端点。
	const NETADDR *pCurrentPeer = pSelf->m_aNetClient[Conn].ServerAddress();
	if(!Store.MatchesServer(pSelf->m_aConnectAddressStr) || !pCurrentPeer || pSelf->m_aDetachedPeerAddresses[Conn] != *pCurrentPeer)
	{
		pSelf->m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", "The current server does not match the detached Tee's server.", gs_ClientNetworkErrPrintColor);
		return;
	}
	char aCommand[64];
	if(!Store.BuildReclaimChatCommand(ForDummy, aCommand, sizeof(aCommand)))
	{
		pSelf->m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", "No stored timeout code for this Tee.", gs_ClientNetworkErrPrintColor);
		return;
	}
	const int Result = pSelf->SendTimeoutChatCommand(Conn, aCommand);
	mem_zero(aCommand, sizeof(aCommand));
	if(Result < 0)
		pSelf->m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", "Failed to send timeout protection reclaim command.", gs_ClientNetworkErrPrintColor);
	else
		pSelf->m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", "Sent timeout protection reclaim command.");
}

void CClient::Con_QmNetQosStatus(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	NETSTATS Stats = {};
	net_stats(&Stats);
	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "enabled=%d main=%s dummy=%s send_errors=%llu",
		g_Config.m_QmNetQos,
		pSelf->m_aNetClient[CONN_MAIN].QosStatusName(),
		pSelf->m_aNetClient[CONN_DUMMY].QosStatusName(),
		(unsigned long long)Stats.send_errors);
	pSelf->m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "net/qos", aBuf);
}

void CClient::Con_DummyConnect(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pSelf->DummyConnect();
}

void CClient::Con_DummyDisconnect(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pSelf->GameClient()->OnDummyManualDisconnect();
	pSelf->DummyDisconnect(nullptr);
}

void CClient::Con_DummyResetInput(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pSelf->GameClient()->DummyResetInput();
}

void CClient::Con_Quit(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pSelf->Quit();
}

void CClient::Con_Restart(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pSelf->Restart();
}

void CClient::Con_Minimize(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pSelf->Graphics()->Minimize();
}

void CClient::Con_Ping(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	if(pSelf->m_aNetClient[CONN_MAIN].State() != NETSTATE_ONLINE)
	{
		pSelf->m_ManualPingProbe.Reset();
		return;
	}
	const int64_t Now = time_get();
	if(!pSelf->m_ServerCapabilities.m_PingEx)
	{
		SGamePingProbe &Probe = pSelf->m_aGamePingProbes[CONN_MAIN];
		if(!pSelf->m_ManualPingProbe.Begin(Now))
			return;
		if(Probe.m_Legacy)
		{
			pSelf->m_ManualPingProbe.m_StartTime = Probe.m_StartTime;
			pSelf->m_ManualPingProbe.m_SentAt = Probe.m_SentAt;
			return;
		}

		CMsgPacker Msg(NETMSG_PING, true);
		Probe.BeginLegacy(Now, time_freq());
		pSelf->SendMsgImpl(CONN_MAIN, &Msg, MSGFLAG_FLUSH, &Probe.m_SentAt);
		pSelf->m_ManualPingProbe.m_SentAt = Probe.m_SentAt;
		return;
	}
	if(!pSelf->m_ManualPingProbe.Begin(Now))
		return;

	CMsgPacker Msg(NETMSG_PING, true);
	pSelf->SendMsgImpl(CONN_MAIN, &Msg, MSGFLAG_FLUSH, &pSelf->m_ManualPingProbe.m_SentAt);
}

void CClient::ConNetReset(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	// 启动阶段尚未记录本地起始时间，此时重建 socket 会打断端口配置。
	if(pSelf->m_LocalStartTime > 0)
		pSelf->ResetSocket();
}

void CClient::AutoScreenshot_Start()
{
	if(g_Config.m_ClAutoScreenshot)
	{
		m_AutoScreenshotCleanupPath = qmclient::media_paths::Resolve(Storage(), g_Config, "screenshots/auto");
		Graphics()->TakeScreenshot("auto/autoscreen", nullptr, GameClient()->ScreenshotProcessor());
		m_AutoScreenshotRecycle = true;
	}
}

void CClient::AutoStatScreenshot_Start()
{
	if(g_Config.m_ClAutoStatboardScreenshot)
	{
		m_AutoStatScreenshotCleanupPath = qmclient::media_paths::Resolve(Storage(), g_Config, "screenshots/auto/stats");
		Graphics()->TakeScreenshot("auto/stats/autoscreen", nullptr, GameClient()->ScreenshotProcessor());
		m_AutoStatScreenshotRecycle = true;
	}
}

void CClient::AutoScreenshot_Cleanup()
{
	if(m_AutoScreenshotRecycle)
	{
		if(g_Config.m_ClAutoScreenshotMax && !m_AutoScreenshotCleanupPath.empty())
		{
			// clean up auto taken screens
			CFileCollection AutoScreens;
			AutoScreens.Init(Storage(), m_AutoScreenshotCleanupPath.c_str(), "autoscreen", ".png", g_Config.m_ClAutoScreenshotMax);
		}
		m_AutoScreenshotRecycle = false;
	}
}

void CClient::AutoStatScreenshot_Cleanup()
{
	if(m_AutoStatScreenshotRecycle)
	{
		if(g_Config.m_ClAutoStatboardScreenshotMax && !m_AutoStatScreenshotCleanupPath.empty())
		{
			// clean up auto taken screens
			CFileCollection AutoScreens;
			AutoScreens.Init(Storage(), m_AutoStatScreenshotCleanupPath.c_str(), "autoscreen", ".png", g_Config.m_ClAutoStatboardScreenshotMax);
		}
		m_AutoStatScreenshotRecycle = false;
	}
}

void CClient::AutoCSV_Start()
{
	if(g_Config.m_ClAutoCSV)
		m_AutoCSVRecycle = true;
}

void CClient::AutoCSV_Cleanup()
{
	if(m_AutoCSVRecycle)
	{
		if(g_Config.m_ClAutoCSVMax)
		{
			// clean up auto csvs
			CFileCollection AutoRecord;
			AutoRecord.Init(Storage(), "record/csv", "autorecord", ".csv", g_Config.m_ClAutoCSVMax);
		}
		m_AutoCSVRecycle = false;
	}
}

bool CClient::EnterPoseSession(const char *pPosesPath, int &TeeCountOut, const char *pMapPath)
{
	// 三条入口共用的准备逻辑：读文件 → 解析 → 合成快照 → 应用两次 → 记住会话状态。
	// 合影与 demo 同构：先建立「当前画面」的数据源，再由调用方决定是观看还是导出。
	std::vector<SPoseTee> vPoses;
	try
	{
		const std::string WholePath = qmclient::media_paths::CompletePath(Storage(),
			qmclient::media_paths::Resolve(Storage(), g_Config, pPosesPath));
		std::unique_ptr<void, decltype(&io_close)> File(io_open(WholePath.c_str(), IOFLAG_READ), &io_close);
		if(!File)
		{
			m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", "could not open the .poses file");
			return false;
		}
		const int64_t Size = io_length(File.get());
		if(Size <= 0 || Size > 64 * 1024 * 1024)
		{
			File.reset();
			m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", "the .poses file is empty or too large");
			return false;
		}
		std::vector<unsigned char> vData((size_t)Size);
		const unsigned Read = io_read(File.get(), vData.data(), vData.size());
		File.reset();
		if(Read != vData.size())
		{
			m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", "could not read the .poses file");
			return false;
		}
		const qm_pose::ELoadResult Result = qm_pose::Load(vData.data(), vData.size(), vPoses);
		if(Result != qm_pose::ELoadResult::OK)
		{
			char aBuf[160];
			str_format(aBuf, sizeof(aBuf), "could not parse the .poses file: %s", qm_pose::LoadResultName(Result));
			m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", aBuf);
			return false;
		}
	}
	catch(const std::bad_alloc &)
	{
		// 准备阶段失败不暂停回放，也不发布半份合影；文件随作用域关闭。
		return false;
	}
	catch(const std::length_error &)
	{
		return false;
	}

	// demo 播放中必须先暂停：播放器每 tick 都会推送新快照，会把合成快照整体覆盖掉。
	m_DemoPlayer.Pause();
	if(!EnsurePosePlaybackContext(pMapPath))
	{
		// 没有地图时不静默失败，也不退回 dm1：把这份合影交给界面，
		// 由玩家选好地图后再走同一条 poses_open（Windows 双击 .poses 也在这里）。
		m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", "no map is loaded for this .poses file; waiting for a map selection");
		str_copy(m_aPendingPoseMapPath, pPosesPath);
		return false;
	}

	qm_pose::SSceneStats Stats{};
	m_PoseSnapshotSize = qm_pose::BuildSnapshot(vPoses, {}, m_PoseSnapshot.m_aData, sizeof(m_PoseSnapshot.m_aData), &Stats);
	if(m_PoseSnapshotSize <= 0)
	{
		m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", "could not build the pose snapshot");
		return false;
	}
	m_PoseSnapshotTick = GameTick(CONN_MAIN);

	// 连续应用两次：客户端要求同一角色在 SNAP_PREV 与 SNAP_CURRENT 都存在才会激活。
	// 两次用不同 tick，避免被时间轴判定为重复快照而丢弃。
	for(int Pass = 0; Pass < 2; ++Pass)
	{
		// 每次递增 tick：客户端要求 PREV/CURRENT 形成有效的新旧对才会激活角色。
		if(!ApplySyntheticSnapshot(m_PoseSnapshot.m_aData, m_PoseSnapshotSize, m_PoseSnapshotTick + Pass))
		{
			m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", "could not apply the pose snapshot (load a map first)");
			return false;
		}
		m_PoseSnapshotTick++;
	}

	// 合影首次打开时自动取景：把所有 Tee 的包围盒放进当前画面，并保留
	// 足够的边距给 Tee 的身体、脚和名字。之后用户仍可自由拖动和缩放。
	float BaseWidth = 0.0f;
	float BaseHeight = 0.0f;
	Graphics()->CalcScreenParams(Graphics()->GameScreenAspect(), 1.0f, &BaseWidth, &BaseHeight);
	const float FitZoom = qm_pose::ComputeFitZoom(vPoses, BaseWidth, BaseHeight);
	GameClient()->SetPoseCamera(vec2(Stats.m_CenterX, Stats.m_CenterY), FitZoom);
	// 取景归会话持有：相机每帧从这里取，预览 HUD 改的也是这一份。
	m_PoseFitCenter = m_PoseCameraCenter = vec2(Stats.m_CenterX, Stats.m_CenterY);
	m_PoseFitZoom = m_PoseCameraZoom = FitZoom;
	m_PoseViewBaseWidth = BaseWidth;
	m_PoseViewBaseHeight = BaseHeight;
	str_copy(m_aPoseSource, pPosesPath != nullptr ? pPosesPath : "");
	m_PoseCaptureKeepSession = false;

	m_PoseSessionActive = true;
	TeeCountOut = Stats.m_Tees;

	char aBuf[192];
	str_format(aBuf, sizeof(aBuf), "%d poses centered at (%d, %d)", Stats.m_Tees, Stats.m_CenterX, Stats.m_CenterY);
	m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", aBuf);
	return true;
}

bool CClient::EnsurePosePlaybackContext(const char *pMapPath)
{
	if(State() == IClient::STATE_QUITTING || State() == IClient::STATE_RESTARTING)
		return false;
	// 在线合影沿用当前地图及连接。现有回放也保留自己的两个快照。
	const bool HasSnapshots = m_aSnapshotStreams[0].Current() && m_aSnapshotStreams[0].Previous();
	if(State() == IClient::STATE_ONLINE)
		return HasSnapshots;
	if(State() == IClient::STATE_DEMOPLAYBACK && HasSnapshots)
		return true;

	// .poses 本身没有地图字段。只有显式给出地图路径时才加载地图，
	// 不猜测 dm1 或其它地图，避免把错误的地图上下文交给渲染器。
	if((m_aCurrentMap[0] == '\0' || !m_pMap->IsLoaded()) && (!pMapPath || pMapPath[0] == '\0'))
	{
		constexpr const char *pMessage = "No map is loaded for this .poses file. Use poses_open <poses> <map> or load the matching demo first.";
		m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", pMessage);
		AddWarning(SWarning("Pose file", pMessage));
		return false;
	}
	if(pMapPath && pMapPath[0] != '\0')
	{
		const char *pError = LoadMap("poses", pMapPath, std::nullopt, 0);
		if(pError)
		{
			m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", pError);
			return false;
		}
	}
	if(!m_pMap->IsLoaded())
	{
		constexpr const char *pMessage = "The selected map could not be loaded for this .poses file.";
		m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", pMessage);
		AddWarning(SWarning("Pose file", pMessage));
		return false;
	}

	SetState(IClient::STATE_DEMOPLAYBACK);
	GameClient()->OnConnected();
	BeginDemoSnapshots();
	GameClient()->OnEnterGame();
	return true;
}

void CClient::LeavePoseSession(bool RestorePlaybackSnapshot)
{
	if(!m_PoseSessionActive)
		return;
	const bool RestorePlayback = RestorePlaybackSnapshot && m_PoseCurrentSnapshot >= 0 &&
				     State() == IClient::STATE_DEMOPLAYBACK && m_DemoPlayer.IsPlaying();
	m_PoseSessionActive = false;
	m_PoseSnapshotSize = 0;
	m_PoseCaptureKeepSession = false;
	m_aPoseSource[0] = '\0';
	ClearSyntheticSnapshot();
	if(RestorePlayback)
		PublishSourceSnapshot(false);
	m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", "left the pose session");
}

bool CClient::PoseCameraView(vec2 *pCenter, float *pZoom) const
{
	if(!m_PoseSessionActive)
		return false;
	if(pCenter != nullptr)
		*pCenter = m_PoseCameraCenter;
	if(pZoom != nullptr)
		*pZoom = m_PoseCameraZoom;
	return true;
}

void CClient::PoseCameraZoomBy(float Factor)
{
	if(!m_PoseSessionActive || Factor <= 0.0f)
		return;
	// Zoom 是「一屏看多少世界单位」，所以放大是除法。上下限按自动适配的倍数给：
	// 最远退到适配的 1.5 倍（还看得见全部 Tee 周边），最近推到适配的 1/8（看脸）。
	const float MinZoom = m_PoseFitZoom / 8.0f;
	const float MaxZoom = m_PoseFitZoom * 1.5f;
	m_PoseCameraZoom = std::clamp(m_PoseCameraZoom / Factor, MinZoom, MaxZoom);
}

void CClient::PoseCameraPanFraction(float FracX, float FracY)
{
	if(!m_PoseSessionActive)
		return;
	// 位移按屏幕比例给：UI 缩放与窗口分辨率都不影响手感，拖多少像素就走多少像素。
	// 手抓着画面拖的方向与相机相反，所以这里取负号。
	m_PoseCameraCenter.x -= FracX * m_PoseViewBaseWidth * m_PoseCameraZoom;
	m_PoseCameraCenter.y -= FracY * m_PoseViewBaseHeight * m_PoseCameraZoom;
	GameClient()->SetPoseCamera(m_PoseCameraCenter, m_PoseCameraZoom);
}

float CClient::PoseCameraZoomLevel() const
{
	// 1.0 = 自动适配（全部 Tee 在画面内），2.0 = 放大到两倍。
	return m_PoseCameraZoom > 0.0f ? m_PoseFitZoom / m_PoseCameraZoom : 1.0f;
}

void CClient::PoseCameraFit()
{
	if(!m_PoseSessionActive)
		return;
	m_PoseCameraCenter = m_PoseFitCenter;
	m_PoseCameraZoom = m_PoseFitZoom;
	GameClient()->SetPoseCamera(m_PoseCameraCenter, m_PoseCameraZoom);
}

bool CClient::RequestPoseCapture(const char *pFilename, int Scale, bool KeepSession, int Sharpen, bool EntityLayer)
{
	// 只服务预览 HUD：会话不在就什么都不做，避免外部在普通游戏里排一张合影静帧。
	if(!m_PoseSessionActive)
		return false;
	// 锐化跟着请求走：HUD 的滑条改这里，控制台的 poses_render 走它自己的参数，
	// 两边互不残留。
	m_PoseSharpenAmount = std::min(std::max(Sharpen, 0), 100);
	// 实体层同样跟着请求走。以前只靠预览开关改 g_Config 的副作用，
	// 开关状态与实际出图会不一致（玩家关掉实体层，成片仍然带实体）。
	// 这里按请求强制设定，拍完由收尾逻辑还原成玩家原来的设置。
	if(m_PoseEntityOverlayPrevious < 0)
		m_PoseEntityOverlayPrevious = g_Config.m_ClOverlayEntities;
	g_Config.m_ClOverlayEntities = EntityLayer ? 100 : 0;
	return RequestPoseScreenshot(pFilename, Scale, KeepSession);
}

bool CClient::PoseSkinsReadyForCapture()
{
	// 合成快照里的皮肤由 CSkins 按名字异步加载，而抓帧只等两帧就会发生。
	// 不等的话，社区皮肤在成片里会退回 default（预览看得到、成片没有）。
	// 一次抓帧只判定一次：放行后渲染前/渲染后的两次检查都直接通过。
	// 之前每次放行都把 m_PoseSkinWaitStart 清零，导致渲染后那次重新开始等 5 秒，
	// 离屏帧在这 5 秒里跨帧保持活动——Vulkan 下带着活动渲染目标 Swap 会卡死图形线程。
	if(m_PoseSkinsGatePassed)
		return true;
	if(GameClient()->PoseSkinsReady())
	{
		m_PoseSkinsGatePassed = true;
		return true;
	}
	const int64_t Now = time_get();
	if(m_PoseSkinWaitStart == 0)
	{
		m_PoseSkinWaitStart = Now;
		m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", "waiting for pose skins to finish loading");
		return false;
	}
	// 硬超时：断网或下载失败的皮肤永远等不到 LOADED，不能让渲染卡死。
	constexpr int64_t MAX_SKIN_WAIT_SECONDS = 5;
	if(Now - m_PoseSkinWaitStart < MAX_SKIN_WAIT_SECONDS * time_freq())
		return false;
	// 超时同样只放行这一次抓帧；新的请求会重新武装等待。
	m_PoseSkinWaitStart = 0;
	m_PoseSkinsGatePassed = true;
	m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", "pose skins did not finish loading in time; capturing anyway");
	return true;
}

void CClient::AdvancePoseVideo()
{
#if defined(CONF_VIDEORECORDER)
	if(!IVideo::Current() || m_PoseSnapshotSize <= 0)
		return;

	// 起步跳过菜单帧：命令是在回放列表里执行的，先写进去的两帧会是菜单。
	if(m_PoseVideoWarmupFrames > 0)
	{
		m_PoseVideoWarmupFrames--;
		m_PoseSnapshotTick++;
		ApplySyntheticSnapshot(m_PoseSnapshot.m_aData, m_PoseSnapshotSize, m_PoseSnapshotTick);
		return;
	}

	// demo 已暂停，时间轴不会自己走：每帧固定推进 1/fps 秒。
	const float FrameSeconds = 1.0f / (float)std::max(g_Config.m_ClVideoRecorderFPS, 1);
	m_PoseVideoSecondsLeft -= FrameSeconds;
	const int TotalFrames = qm_pose::VideoFrameCount(m_PoseVideoTotalSeconds, std::max(g_Config.m_ClVideoRecorderFPS, 1));
	m_PoseVideoFramesWritten++;

	// 重新应用合成快照：录制的每一帧都必须基于合影数据。tick 递增让客户端看到
	// 「新快照」，PREV/CURRENT 才会形成有效的角色对。
	m_PoseSnapshotTick++;
	ApplySyntheticSnapshot(m_PoseSnapshot.m_aData, m_PoseSnapshotSize, m_PoseSnapshotTick);

	IVideo::Current()->NextVideoFrame();
	IVideo::Current()->NextAudioFrameTimeline([this](short *pFinalOut, unsigned Frames) {
		Sound()->Mix(pFinalOut, Frames);
	});

	if(m_PoseVideoFramesWritten >= TotalFrames || m_PoseVideoSecondsLeft <= 0.0f)
	{
		// 收尾：先撤合影会话再停录，确保成片最后一帧仍是合影画面。
		m_PoseVideoTotalSeconds = 0.0f;
		m_PoseVideoFramesWritten = 0;
		LeavePoseSession();
		IVideo::Current()->Stop();
		char aBuf[128];
		str_format(aBuf, sizeof(aBuf), "pose video finished after %d frames", TotalFrames);
		m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", aBuf);
	}
#endif
}

void CClient::Con_PosesOpen(IConsole::IResult *pResult, void *pUserData)
{
	// 游戏内观看：与 demo 回放同一条路径——建立画面数据源后不做任何导出，
	// 相机可以自由移动、缩放，随时用 poses_close 退出。
	CClient *pSelf = static_cast<CClient *>(pUserData);
	int TeeCount = 0;
	const char *pMapPath = pResult->NumArguments() > 1 ? pResult->GetString(1) : nullptr;
	if(!pSelf->EnterPoseSession(pResult->GetString(0), TeeCount, pMapPath))
		return;

	char aBuf[160];
	str_format(aBuf, sizeof(aBuf), "viewing %d poses; move the camera freely, poses_close to exit", TeeCount);
	pSelf->m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", aBuf);
}

void CClient::Con_PosesClose(IConsole::IResult *pResult, void *pUserData)
{
	// 退出合影会话：清空合成快照，恢复正常渲染。
	static_cast<CClient *>(pUserData)->LeavePoseSession();
}

#if defined(CONF_VIDEORECORDER)
void CClient::Con_PosesVideo(IConsole::IResult *pResult, void *pUserData)
{
#if defined(CONF_VIDEORECORDER)
	CClient *pSelf = static_cast<CClient *>(pUserData);

	// 用法：poses_video <poses 文件> <视频名> [秒数]
	// 与 demo 导出同一条管线：建立合影会话后按真实时间推进指定秒数并录制。
	// 相机可以在这段时间里自由移动（和录制 demo 时的运镜一致）。
	const char *pPosesPath = pResult->GetString(0);
	const char *pVideoName = pResult->GetString(1);
	const float Seconds = pResult->NumArguments() > 2 ? pResult->GetFloat(2) : 5.0f;

	if(Seconds <= 0.0f || Seconds > 600.0f)
	{
		pSelf->m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", "duration must be between 0 and 600 seconds");
		return;
	}

	int TeeCount = 0;
	const char *pMapPath = pResult->NumArguments() > 3 ? pResult->GetString(3) : nullptr;
	if(!pSelf->EnterPoseSession(pPosesPath, TeeCount, pMapPath))
		return;

	// 合影会话本身就处在 demo 回放态（EnsurePosePlaybackContext 负责切入），
	// 不再要求「先放一个 demo」：没有 demo 时由 AdvancePoseVideo 按帧推进录制。
	if(pSelf->State() != IClient::STATE_DEMOPLAYBACK)
		pSelf->SetState(IClient::STATE_DEMOPLAYBACK);

	pSelf->StartVideo(pVideoName, false);
	if(!IVideo::Current())
	{
		pSelf->LeavePoseSession();
		return;
	}
	// demo 播放器在合影会话里是暂停的，StartVideo 会顺手把录制器也暂停；
	// 合影的时间轴由 AdvancePoseVideo 手动推进，这里必须立刻恢复，否则一帧都写不出来。
	IVideo::Current()->Pause(false);

	pSelf->m_PoseVideoSecondsLeft = Seconds;
	pSelf->m_PoseVideoTotalSeconds = Seconds;
	pSelf->m_PoseVideoFramesWritten = 0;
	// 菜单帧不进成片（见 AdvancePoseVideo）。
	pSelf->m_PoseVideoWarmupFrames = 2;
	char aBuf[192];
	str_format(aBuf, sizeof(aBuf), "recording %d poses for %.1f seconds (%d frames) to '%s'", TeeCount, Seconds,
		qm_pose::VideoFrameCount(Seconds, std::max(g_Config.m_ClVideoRecorderFPS, 1)), pVideoName);
	pSelf->m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", aBuf);
#else
	// 未启用视频录制（FFmpeg 不可用或平台关闭）时该命令只做提示，不录制。
	static_cast<void>(pResult);
	static_cast<CClient *>(pUserData)->m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", "video recording is not available in this build");
#endif
}
#endif

void CClient::Con_RenderPoses(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = static_cast<CClient *>(pUserData);

	// 用法：poses_render <poses 文件> [<输出 png|webp>] [<地图>] [<分辨率倍数 1-4>]
	// 地图用当前已加载的地图（合影通常配固定背景图，先手动进入那张图再调用）。
	// 倍数是可选的第 4 个参数，缺省 1：旧调用不带它，行为与以前完全一致。
	const char *pPosesPath = pResult->GetString(0);
	const char *pOutPath = pResult->NumArguments() > 1 ? pResult->GetString(1) : "poses_capture.png";
	const char *pMapPath = pResult->NumArguments() > 2 ? pResult->GetString(2) : nullptr;
	const int RequestedScale = pResult->NumArguments() > 3 ? pResult->GetInteger(3) : 1;
	const int Scale = qm_pose::NormalizeCaptureScale(RequestedScale);

	// 第 5 个参数：实体层。1 = 这次拍摄用实体铺满背景（盖掉地图方块），拍完立即还原。
	const bool EntityLayer = pResult->NumArguments() > 4 && pResult->GetInteger(4) != 0;
	// 第 6 个参数：成片锐化强度 0-100，缺省 0（不改动成片）。
	pSelf->m_PoseSharpenAmount = pResult->NumArguments() > 5 ? std::min(std::max(pResult->GetInteger(5), 0), 100) : 0;

	int TeeCount = 0;
	if(!pSelf->EnterPoseSession(pPosesPath, TeeCount, pMapPath))
		return;
	if(EntityLayer)
	{
		if(pSelf->m_PoseEntityOverlayPrevious < 0)
			pSelf->m_PoseEntityOverlayPrevious = g_Config.m_ClOverlayEntities;
		g_Config.m_ClOverlayEntities = 100;
	}

	if(!pSelf->RequestPoseScreenshot(pOutPath, Scale))
	{
		pSelf->m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", "could not queue the screenshot");
		return;
	}

	char aBuf[192];
	if(Scale != RequestedScale)
		str_format(aBuf, sizeof(aBuf), "supersampling %dx is out of range; using %dx", RequestedScale, Scale);
	else
		str_format(aBuf, sizeof(aBuf), "rendering %d poses to '%s' at %dx", TeeCount, pOutPath, Scale);
	pSelf->m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "poses", aBuf);
}

void CClient::Con_Screenshot(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	qm_screenshot_clipboard::RequestCapture(*pSelf->Graphics(), g_Config.m_QmScreenshotClipboard != 0 && qm_screenshot_clipboard::Supported(), [pSelf](CImageInfo &&Image, const char *pPath) { pSelf->GameClient()->OnScreenshotTaken(std::move(Image), pPath); }, [pSelf] { return pSelf->GameClient()->ScreenshotProcessor(); });
}

#if defined(CONF_VIDEORECORDER)

void CClient::Con_StartVideo(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = static_cast<CClient *>(pUserData);

	// 选区与断点续渲共用任务入口；失败时不能回退为整段录制。
	const int NumArgs = pResult->NumArguments();
	const float RangeStartSec = NumArgs >= 2 ? pResult->GetFloat(1) : -1.0f;
	const float RangeEndSec = NumArgs >= 3 ? pResult->GetFloat(2) : -1.0f;
	if(g_Config.m_QmVideoSegmentSeconds > 0 || CVideoExportTask::HasRange(RangeStartSec, RangeEndSec))
	{
		const auto Result = pSelf->StartSegmentedVideoExport(NumArgs ? pResult->GetString(0) : "video", !NumArgs, RangeStartSec, RangeEndSec);
		if(Result != EVideoExportStartResult::FALLBACK)
			return;
	}

	if(pResult->NumArguments())
	{
		pSelf->StartVideo(pResult->GetString(0), false);
	}
	else
	{
		pSelf->StartVideo("video", true);
	}
}

// —— 分段渲染与断点续渲（M3）——
// 区分无需分段与启动失败，只有前者允许调用方回退整段导出。
CClient::EVideoExportStartResult CClient::StartSegmentedVideoExport(const char *pName, bool AppendTimestamp, float RangeStartSec, float RangeEndSec, const SClipVideoExport *pClips)
{
	if(State() != IClient::STATE_DEMOPLAYBACK || !m_DemoPlayer.IsPlaying())
	{
		log_error("video_export", "Segmented export can only be started in demo player.");
		return EVideoExportStartResult::FAILED;
	}
	if(m_pVideoExportTask)
	{
		log_error("video_export", "A segmented export is already running ('%s').", m_pVideoExportTask->Name());
		return EVideoExportStartResult::FAILED;
	}
	// 上一次导出的拼接线程仍在读段文件：此时开始新导出会重写同名段文件
	// （<name>_p%03d）并可能与 <output>.part 替换目标并发，撕裂成片。
	// 返回启动失败，避免调用方回退整段导出与拼接并发写同名输出。
	if(VideoExportConcatPending())
	{
		log_error("video_export", "The previous export is still concatenating; wait for it to finish before starting a new export.");
		return EVideoExportStartResult::FAILED;
	}

	// 新一轮导出：重置上一次的拼接结果，避免 UI 沿用旧的"完成/失败"状态。
	m_SegmentConcat.ResetResult();

	char aName[IO_MAX_PATH_LENGTH];
	str_copy(aName, pName);
	if(AppendTimestamp)
	{
		char aTimestamp[20];
		str_timestamp(aTimestamp, sizeof(aTimestamp));
		str_format(aName, sizeof(aName), "%s_%s", pName, aTimestamp);
	}

	const CDemoPlayer::CPlaybackInfo *pInfo = m_DemoPlayer.Info();
	int FirstTick = pInfo->m_Info.m_FirstTick;
	int LastTick = pInfo->m_Info.m_LastTick;

	const bool HasRange = CVideoExportTask::HasRange(RangeStartSec, RangeEndSec);
	if(!CVideoExportTask::ResolveRange(FirstTick, LastTick, RangeStartSec, RangeEndSec))
	{
		log_error("video_export", "Invalid export range [%.3fs, %.3fs]; export was not started.", RangeStartSec, RangeEndSec);
		return EVideoExportStartResult::FAILED;
	}

	// demo 文件属性（任务指纹）。Resolve 的默认配置结果可能是相对路径（锚定 IStorage 语义），
	// 而此处用裸 io_open 读取，必须再经 CompletePath 锚定为绝对路径才能与写入方一致。
	char aDemoWhole[IO_MAX_PATH_LENGTH];
	const std::string DemoResolved = qmclient::media_paths::CompletePath(Storage(),
		qmclient::media_paths::Resolve(Storage(), g_Config, m_DemoPlayer.Filename()));
	str_copy(aDemoWhole, !DemoResolved.empty() ? DemoResolved.c_str() : m_DemoPlayer.Filename());
	uint64_t DemoSize = 0;
	int64_t DemoMtime = 0;
	if(IOHANDLE DemoFile = io_open(aDemoWhole, IOFLAG_READ))
	{
		DemoSize = (uint64_t)io_length(DemoFile);
		io_close(DemoFile);
	}
	time_t Created = 0, Modified = 0;
	if(fs_file_time(aDemoWhole, &Created, &Modified) == 0)
		DemoMtime = (int64_t)Modified;

	std::unique_ptr<CVideoExportTask> pTask = std::make_unique<CVideoExportTask>(
		aName, m_DemoPlayer.Filename(), FirstTick, LastTick,
		g_Config.m_QmVideoSegmentSeconds, g_Config.m_ClVideoRecorderFPS,
		Graphics()->ScreenWidth(), Graphics()->ScreenHeight(),
		g_Config.m_ClVideoX264Crf, g_Config.m_ClVideoX264Preset, g_Config.m_QmVideoSegmentWarmup);
	if(pClips && !pTask->ConfigureClips(*pClips))
		return EVideoExportStartResult::FAILED;

	// 导出启动时冻结显示配置：所有段都用这一份渲染，指纹也用它判断旧段是否仍适用。
	const SVideoDisplaySnapshot DisplaySnapshot = qm_demo_display::Capture(g_Config);
	pTask->SetDisplaySnapshot(DisplaySnapshot);
	// 指纹附加参数：只影响产物、不影响段切分的导出设置。任一变化都必须让旧段失效，
	// 否则续渲会把不同编码器/质量/容器/尺寸的旧段拼进同一个文件。
	std::string FingerprintParams = VideoExportConfigParams(g_Config, DisplaySnapshot);
	if(pClips)
	{
		FingerprintParams += "|speed:" + std::to_string(pClips->m_SpeedIndex) +
				     "|fsaa:" + std::to_string(g_Config.m_QmVideoFsaa);
		const std::string CameraPath = std::string(aDemoWhole) + ".qm-camera.json";
		const std::unique_ptr<void, decltype(&io_close)> pCamera(io_open_read_regular_checked(CameraPath.c_str(), nullptr), &io_close);
		if(pCamera)
		{
			// 镜头端点可以在同一秒内修改，续渲按内容区分。
			const int64_t Size = io_length(pCamera.get());
			if(Size > 0 && Size <= 512 * 1024)
			{
				std::string Json(static_cast<size_t>(Size), '\0');
				if(io_read(pCamera.get(), Json.data(), static_cast<unsigned>(Size)) == Size && io_error(pCamera.get()) == 0)
				{
					char aCameraDigest[MD5_MAXSTRSIZE];
					md5_str(md5(Json.data(), Json.size()), aCameraDigest, sizeof(aCameraDigest));
					FingerprintParams += std::string("|camera:") + aCameraDigest;
				}
			}
		}
	}
	pTask->ComputeFingerprint(DemoSize, DemoMtime, FingerprintParams.c_str());

	// 未指定 Range 且只有一段：走原有整段导出，省去分段任务与流复制拼接的开销。
	// 指定了 Range 时必须留在任务里，否则选区会被 StartVideo 的整段导出静默丢弃。
	if(pTask->Segments().size() <= 1 && !HasRange && !pClips)
		return EVideoExportStartResult::FALLBACK;

	// 复用已有进度：进度文件损坏或指纹不匹配时整单从头渲染（新任务段默认未完成）
	char aProgress[IO_MAX_PATH_LENGTH];
	str_format(aProgress, sizeof(aProgress), "videos/%s.progress", pTask->WorkName().c_str());
	const std::string ProgressPath = qmclient::media_paths::CompletePath(Storage(),
		qmclient::media_paths::Resolve(Storage(), g_Config, aProgress));
	pTask->LoadProgress(ProgressPath.c_str()); // 失败/不匹配时保留默认（全部未完成）

	// 已完成段逐一核对段文件：进度只是记录，文件可能被用户删除或损坏；
	// 缺失/无效的段重置为待渲染，避免同名续渲永远跳过缺失段后在拼接时报错。
	// 回调把无扩展名的段逻辑路径锚定为绝对路径并补上容器扩展名。
	pTask->RestoreMissingDoneSegments([this](const char *pLogicalPath) -> const char * {
		static char aWhole[IO_MAX_PATH_LENGTH];
		char aWithExt[IO_MAX_PATH_LENGTH];
		str_format(aWithExt, sizeof(aWithExt), "%s.%s", pLogicalPath, ContainerName());
		const std::string Whole = qmclient::media_paths::CompletePath(Storage(),
			qmclient::media_paths::Resolve(Storage(), g_Config, aWithExt));
		str_copy(aWhole, Whole.c_str());
		return Whole.empty() ? nullptr : aWhole;
	});

	if(pClips)
	{
		m_DemoPlayer.KeepOpenAtVideoEnd(true);
		m_NextClipVideoOutput = 0;
		m_pVideoExportTask = std::move(pTask);
		AdvanceClipVideoExport();
		return EVideoExportStartResult::STARTED;
	}

	const int Pending = pTask->NextPendingSegment();
	if(Pending < 0)
	{
		// 全部段已渲染：不重渲，直接重建拼接输出（拼接文件可能缺失或损坏）
		log_info("video_export", "All segments of '%s' are already done; rebuilding concat output.", aName);
		m_pVideoExportTask = std::move(pTask);
		StartSegmentConcat(m_pVideoExportTask.get());
		m_pVideoExportTask.reset();
		return EVideoExportStartResult::STARTED;
	}

	m_pVideoExportTask = std::move(pTask);
	m_pVideoExportTask->BeginSegment(Pending);

	// 定位到段起点前的预热区，由状态机在到达段起点时开始录制
	const int StartTick = m_pVideoExportTask->Segments()[Pending].m_StartTick;
	m_DemoPlayer.SetPos(StartTick - m_pVideoExportTask->WarmupTicks());
	log_info("video_export", "Segmented export '%s': ticks [%d..%d] (%.1fs), %d segment(s) x %ds, warmup %d ticks.",
		aName, FirstTick, LastTick, (LastTick - FirstTick) / (float)SERVER_TICK_SPEED,
		(int)m_pVideoExportTask->Segments().size(), g_Config.m_QmVideoSegmentSeconds, m_pVideoExportTask->WarmupTicks());
	log_info("video_export", "Segmented export '%s' starting at segment %d/%d.", aName, Pending + 1, (int)m_pVideoExportTask->Segments().size());
	return EVideoExportStartResult::STARTED;
}

void CClient::CancelSegmentedVideoExport()
{
	m_DemoPlayer.KeepOpenAtVideoEnd(false);
	m_ClipVideoPaused = false;
	if(!m_pVideoExportTask)
		return;
	log_info("video_export", "Segmented export '%s' cancelled; progress kept.", m_pVideoExportTask->Name());
	m_pVideoExportTask.reset();
}

void CClient::CollectClipVideoOutput()
{
	if(m_PublishingClipVideoOutput.empty() || m_SegmentConcat.Pending())
		return;
	if(!m_SegmentConcat.Failed())
		m_vPublishedClipVideoOutputs.push_back(m_PublishingClipVideoOutput);
	m_PublishingClipVideoOutput.clear();
}

void CClient::AdvanceClipVideoExport()
{
	auto *pTask = m_pVideoExportTask.get();
	if(!pTask || m_ClipVideoPaused || m_SegmentConcat.Pending())
		return;
	CollectClipVideoOutput();

	if(m_NextClipVideoOutput == static_cast<int>(pTask->Outputs().size()))
	{
		if(m_vPublishedClipVideoOutputs.size() == pTask->Outputs().size())
		{
			const std::string Path = qmclient::media_paths::Resolve(Storage(), g_Config, ("videos/" + pTask->WorkName() + ".progress").c_str());
			if(!Path.empty())
				Storage()->RemoveFile(Path.c_str(), fs_is_relative_path(Path.c_str()) ? IStorage::TYPE_SAVE : IStorage::TYPE_ABSOLUTE);
			for(int i = 0; i < static_cast<int>(pTask->Segments().size()); ++i)
			{
				char aName[IO_MAX_PATH_LENGTH];
				pTask->SegmentFilename(i, aName, sizeof(aName));
				const std::string Part = qmclient::media_paths::Resolve(Storage(), g_Config, (std::string("videos/") + aName + "." + ContainerName()).c_str());
				if(!Part.empty())
					Storage()->RemoveFile(Part.c_str(), fs_is_relative_path(Part.c_str()) ? IStorage::TYPE_SAVE : IStorage::TYPE_ABSOLUTE);
			}
		}
		m_pVideoExportTask.reset();
		m_DemoPlayer.KeepOpenAtVideoEnd(false);
		m_DemoPlayer.Pause();
		return;
	}

	const auto &Output = pTask->Outputs()[m_NextClipVideoOutput];
	const int Pending = pTask->NextPendingSegment();
	if(Pending < 0 || Pending >= Output.m_EndSegment)
	{
		m_DemoPlayer.Pause();
		m_PublishingClipVideoOutput = Output.m_Target.m_Name;
		StartSegmentConcat(pTask, m_NextClipVideoOutput++);
		return;
	}

	m_SegmentConcat.ResetResult();
	pTask->BeginSegment(Pending);
	const int NextTick = std::max(pTask->FirstTick(), pTask->Segments()[Pending].m_StartTick - pTask->WarmupTicks());
	if(!m_DemoPlayer.SetPos(NextTick))
	{
		m_SegmentConcat.MarkFailed();
		CancelSegmentedVideoExport();
		return;
	}
	m_DemoPlayer.Unpause();
}

// 导出容器扩展名（M6）：仅允许 mp4/mov/mkv（libavformat 按文件名匹配的容器），
// 其余值一律回退 mp4，避免拼出无法推断容器的文件名。
const char *CClient::ContainerName() const
{
	if(str_comp(g_Config.m_QmVideoContainer, "mp4") == 0 ||
		str_comp(g_Config.m_QmVideoContainer, "mov") == 0 ||
		str_comp(g_Config.m_QmVideoContainer, "mkv") == 0)
		return g_Config.m_QmVideoContainer;
	return "mp4";
}

// 拼接 muxer 格式名：mkv 容器的 libavformat 名是 "matroska"（非 "mkv"），mp4/mov 同名。
const char *CClient::ConcatFormatName() const
{
	return str_comp(ContainerName(), "mkv") == 0 ? "matroska" : ContainerName();
}

void CClient::FinishSegmentedExport()
{
	CVideoExportTask *pTask = m_pVideoExportTask.get();
	if(!pTask)
		return;

	const int SegmentIndex = pTask->CurrentSegment();
	if(SegmentIndex < 0)
		return;

	// 录制未启动或以错误终止时，保留该段为待渲状态。
	// 同名旧段和未完整写出的段都可能通过容器检查。
	if(pTask->State() != CVideoExportTask::EState::RECORDING || pTask->SegmentRecordingFailed())
	{
		log_error("video_export", "Segment %d recording failed; keeping it pending for the next run.", SegmentIndex + 1);
		// 本次导出失败：让 UI 不弹"渲染完成"。
		m_SegmentConcat.MarkFailed();
		CancelSegmentedVideoExport();
		return;
	}

	char aSegmentName[IO_MAX_PATH_LENGTH];
	pTask->SegmentFilename(SegmentIndex, aSegmentName, sizeof(aSegmentName));
	char aLogical[IO_MAX_PATH_LENGTH];
	str_format(aLogical, sizeof(aLogical), "videos/%s.%s", aSegmentName, ContainerName());
	// VerifySegmentFile 走 libavformat 的裸文件 IO（不经 IStorage），必须用绝对路径
	const std::string WholePath = qmclient::media_paths::CompletePath(Storage(),
		qmclient::media_paths::Resolve(Storage(), g_Config, aLogical));
	if(WholePath.empty() || !pTask->CompleteSegmentFile(SegmentIndex, WholePath.c_str()))
	{
		// 段文件不完整：终止任务（进度文件保留，续渲时将重渲该段），避免状态滞留被误判为外部停录
		log_error("video_export", "Segment file '%s' is incomplete; segmented export cancelled (will re-render on resume).", aSegmentName);
		m_SegmentConcat.MarkFailed();
		CancelSegmentedVideoExport();
		return;
	}

	char aProgress[IO_MAX_PATH_LENGTH];
	str_format(aProgress, sizeof(aProgress), "videos/%s.progress", pTask->WorkName().c_str());
	const std::string ProgressPath = qmclient::media_paths::CompletePath(Storage(),
		qmclient::media_paths::Resolve(Storage(), g_Config, aProgress));
	// 写失败时续渲会重渲本段（安全但耗时），必须让用户知道原因。
	if(!pTask->SaveProgress(ProgressPath.c_str()))
		log_warn("video_export", "Could not write progress file '%s'; the next resume will re-render this segment.", ProgressPath.c_str());

	if(pTask->ExplicitOutputs())
	{
		AdvanceClipVideoExport();
		return;
	}

	// 推进到下一段或收尾
	const bool WasLast = pTask->NextPendingSegment() < 0;
	pTask->OnRecordingStopped();

	if(pTask->State() == CVideoExportTask::EState::WARMING_UP)
	{
		const int NextStart = pTask->Segments()[pTask->CurrentSegment()].m_StartTick;
		m_DemoPlayer.SetPos(NextStart - pTask->WarmupTicks());
		log_info("video_export", "Segment %d done; resuming at segment %d/%d.", SegmentIndex + 1, pTask->CurrentSegment() + 1, (int)pTask->Segments().size());
	}
	else if(WasLast)
	{
		// 全部完成：流复制拼接为最终文件（后台线程，避免阻塞主循环）
		StartSegmentConcat(pTask);
		// 拼接线程已持有自己的文件列表，释放任务以允许拼接完成后再次导出。
		m_pVideoExportTask.reset();
	}
}

// 收尾拼接：检查全部段文件在位后在后台线程流复制拼接（libavformat 裸 IO，用绝对路径）。
void CClient::StartSegmentConcat(const CVideoExportTask *pTask, int OutputIndex)
try
{
	// 仍在拼接时拒绝新请求，避免并发访问同名的段文件和输出文件。
	if(m_SegmentConcat.Pending())
	{
		log_info("video_export", "A previous concat is still running; skipping the new concat request.");
		return;
	}

	const auto *pOutput = OutputIndex >= 0 ? &pTask->Outputs()[OutputIndex] : nullptr;
	const int Begin = pOutput ? pOutput->m_FirstSegment : 0;
	const int End = pOutput ? pOutput->m_EndSegment : static_cast<int>(pTask->Segments().size());
	std::vector<std::string> vSegmentPaths;
	for(int i = Begin; i < End; ++i)
	{
		char aName[IO_MAX_PATH_LENGTH];
		pTask->SegmentFilename(i, aName, sizeof(aName));
		char aSegLogical[IO_MAX_PATH_LENGTH];
		str_format(aSegLogical, sizeof(aSegLogical), "videos/%s.%s", aName, ContainerName());
		// 拼接线程用 libavformat 裸 IO 读写，需要绝对路径
		std::string WholePath = qmclient::media_paths::CompletePath(Storage(),
			qmclient::media_paths::Resolve(Storage(), g_Config, aSegLogical));
		if(WholePath.empty() || !CVideoExportTask::VerifySegmentFile(WholePath.c_str()))
		{
			log_error("video_export", "Segment '%s' missing or unreadable; skipping concat.", aSegLogical);
			m_SegmentConcat.MarkFailed();
			return;
		}
		vSegmentPaths.push_back(std::move(WholePath));
	}

	char aOutName[IO_MAX_PATH_LENGTH];
	if(pOutput)
		str_copy(aOutName, pOutput->m_Target.m_Name.c_str());
	else
		pTask->FinalOutputName(aOutName, sizeof(aOutName));
	char aOutFull[IO_MAX_PATH_LENGTH];
	str_format(aOutFull, sizeof(aOutFull), "videos/%s.%s", aOutName, ContainerName());
	std::string DestinationPath = pOutput ? pOutput->m_Target.m_Path : qmclient::media_paths::CompletePath(Storage(), qmclient::media_paths::Resolve(Storage(), g_Config, aOutFull));

	// muxer 格式名跟随容器（mkv → "matroska"），避免容器与后缀不一致
	std::string MuxerName = ConcatFormatName();
	const bool MoveSinglePart = pOutput && vSegmentPaths.size() == 1;
	const bool Replace = !pOutput || pOutput->m_Target.m_Replace;
	m_SegmentConcat.Start([vFiles = std::move(vSegmentPaths), OutputPath = std::move(DestinationPath), FormatName = std::move(MuxerName), MoveSinglePart, Replace] {
		if(OutputPath.empty() || fs_makedir_rec_for(OutputPath.c_str()) != 0)
			return false;
		if(MoveSinglePart)
		{
			const char *pInput = vFiles.front().c_str();
			return (Replace ? fs_rename(pInput, OutputPath.c_str(), false) : fs_move_file_no_replace(pInput, OutputPath.c_str())) == 0;
		}
		return ConcatVideoFiles(vFiles, OutputPath.c_str(), FormatName.c_str(), nullptr, Replace);
	});
}
catch(...)
{
	m_SegmentConcat.MarkFailed();
	log_error("video_export", "Could not prepare the segment files for video concat.");
}

void CClient::DriveSegmentedExport(int CurrentTick)
{
	CVideoExportTask *pTask = m_pVideoExportTask.get();
	if(!pTask || m_ClipVideoPaused)
		return;
	if(!m_PublishingClipVideoOutput.empty())
	{
		AdvanceClipVideoExport();
		return;
	}
	if(pTask->State() == CVideoExportTask::EState::IDLE)
		return;

	// 录制态但录像器已不存在：段末自动停录（demo 播完经 CDemoPlayer::Stop）属正常路径，
	// 继续走段末收尾；段末之前消失则是用户手动停录或错误 → 取消任务（进度保留）。
	if(pTask->State() == CVideoExportTask::EState::RECORDING && !IVideo::Current())
	{
		const int SegmentEnd = pTask->Segments()[pTask->CurrentSegment()].m_EndTick;
		if(CurrentTick < SegmentEnd)
		{
			log_info("video_export", "Recording stopped externally; segmented export '%s' cancelled.", pTask->Name());
			CancelSegmentedVideoExport();
			return;
		}
	}

	switch(pTask->UpdatePlayback(CurrentTick))
	{
	case CVideoExportTask::ACT_START_RECORD:
	{
		char aSegmentName[IO_MAX_PATH_LENGTH];
		pTask->SegmentFilename(pTask->CurrentSegment(), aSegmentName, sizeof(aSegmentName));
		// 起点追赶：主循环卡顿（如后端首帧编译）会让一次 Update 越过段起始 tick，
		// 高 demo_speed 下一次能跳几十 tick；从越过后的位置开录会静默截掉段头
		//（时长不足、帧网格仍均匀）。预热态里任何「已越过」都是超调，回 seek 到
		// 起始 tick 再开录，保证录制区间与任务声明一致。
		const int SegmentStart = pTask->Segments()[pTask->CurrentSegment()].m_StartTick;
		if(CurrentTick > SegmentStart)
		{
			log_info("video_export", "Passed segment start tick %d during a stall (now at %d); seeking back before recording.", SegmentStart, CurrentTick);
			m_DemoPlayer.SetPos(SegmentStart);
		}
		StartVideo(aSegmentName, false);
		if(IVideo::Current())
			pTask->OnRecordingStarted();
		else
			FinishSegmentedExport();
		break;
	}
	case CVideoExportTask::ACT_STOP_RECORD:
	{
		// 停止录像收尾；若 demo 恰好自然结束，CDemoPlayer::Stop 已停录，此处跳过。
		// Stop() 内部才排空编码器并写 trailer，且会自删除对象：最终结果只能经静态
		// 闭锁读取（TakeStopResult 消费一次），否则错误段会被收尾记成已完成。
		if(IVideo::Current())
			IVideo::Current()->Stop();
		if(IVideo::TakeStopResult())
			pTask->MarkSegmentRecordingFailed();
		FinishSegmentedExport();
		break;
	}
	default:
		break;
	}
}

void CClient::StartVideo(const char *pFilename, bool WithTimestamp)
{
	// 整段直录入口也必须等待拼接，避免绕过任务入口覆盖正在生成的同名成片。
	if(VideoExportConcatPending())
	{
		log_error("videorecorder", "The previous export is still concatenating; wait for it to finish before recording.");
		return;
	}
	if(State() != IClient::STATE_DEMOPLAYBACK)
	{
		log_error("videorecorder", "Video can only be recorded in demo player.");
		return;
	}

	if(IVideo::Current())
	{
		log_error("videorecorder", "Already recording.");
		return;
	}

	char aFilename[IO_MAX_PATH_LENGTH];
	if(WithTimestamp)
	{
		char aTimestamp[20];
		str_timestamp(aTimestamp, sizeof(aTimestamp));
		str_format(aFilename, sizeof(aFilename), "videos/%s_%s.%s", pFilename, aTimestamp, ContainerName());
	}
	else
	{
		str_format(aFilename, sizeof(aFilename), "videos/%s.%s", pFilename, ContainerName());
	}

	const std::string Path = qmclient::media_paths::Resolve(Storage(), g_Config, aFilename);
	if(!qmclient::media_paths::PrepareWrite(Storage(), Path))
	{
		m_DemoPlayer.Stop("Failed to save video");
		return;
	}
	str_copy(aFilename, Path.c_str());

	// wait for idle, so there is no data race
	Graphics()->WaitForIdle();
	// 分段导出使用任务启动时冻结的显示配置，整段直录在开始时捕获一份。
	const SVideoDisplaySnapshot DisplaySnapshot = m_pVideoExportTask ? m_pVideoExportTask->DisplaySnapshot() : qm_demo_display::Capture(g_Config);
	if(!StartVideoRecorder(*Sound(), [&] {
		   // 输出分辨率（M7 超采样）：qm_video_width/height 为 0 时跟随渲染分辨率；
		   // 离屏导出计划（导出 FSAA / 输出大于窗口）：离屏时 CVideo 的读回尺寸按目标尺寸
		   // 建立（输出可大于窗口，M7 的"防上采样回退"由目标尺寸天然满足）；
		   // 降级回窗口路径时按窗口读回，行为与旧实现一致。
		   m_VideoOffscreenPlan = PlanVideoOffscreenFrame(
			   Graphics()->ScreenWidth(), Graphics()->ScreenHeight(),
			   g_Config.m_QmVideoWidth, g_Config.m_QmVideoHeight,
			   g_Config.m_QmVideoFsaa, g_Config.m_GfxFsaaSamples,
			   Graphics()->MaxMultisampleRenderTargetSamples());
		   m_VideoOffscreenFailed = false;
		   const int RenderWidth = m_VideoOffscreenPlan.m_Offscreen ? m_VideoOffscreenPlan.m_RenderWidth : Graphics()->ScreenWidth();
		   const int RenderHeight = m_VideoOffscreenPlan.m_Offscreen ? m_VideoOffscreenPlan.m_RenderHeight : Graphics()->ScreenHeight();
		   return new CVideo(Graphics(), Sound(), Storage(), RenderWidth, RenderHeight, m_LocalStartTime, aFilename, g_Config.m_QmVideoWidth, g_Config.m_QmVideoHeight, &DisplaySnapshot, m_pVideoExportTask != nullptr);
	   }))
	{
		log_error("videorecorder", "Failed to start recording to '%s'", aFilename);
		m_DemoPlayer.Stop("Failed to start video recording. See local console for details.");
		return;
	}
	if(m_VideoOffscreenPlan.m_Offscreen)
	{
		IVideo::Current()->SetOffscreenCapture(true);
		log_info("videorecorder", "Offscreen export: rendering %dx%d (%dx multisampling) into an offscreen target%s",
			m_VideoOffscreenPlan.m_RenderWidth, m_VideoOffscreenPlan.m_RenderHeight, m_VideoOffscreenPlan.m_SampleCount,
			m_VideoOffscreenPlan.m_SampleCount < 2 && g_Config.m_QmVideoFsaa > 1 ? "; multisampling unsupported by the backend, using 1x" : "");
	}
	if(m_DemoPlayer.Info()->m_Info.m_Paused)
	{
		IVideo::Current()->Pause(true);
	}
	// 段启动时记录冻结的显示快照：E2E 用它证明导出中改配置不会影响已启动的段，
	// 同时便于定位"同一任务不同段画面不一致"的报告。
	log_info("videorecorder", "Recording to '%s' (display snapshot: hud=%d chat=%d direction=%d strong_weak=%d strong_scope=%d strong_size=%d)",
		aFilename, DisplaySnapshot.m_Hud, DisplaySnapshot.m_Chat, DisplaySnapshot.m_Direction,
		DisplaySnapshot.m_StrongWeak, DisplaySnapshot.m_StrongWeakScope, DisplaySnapshot.m_StrongWeakSize);
}

void CClient::Con_StopVideo(IConsole::IResult *pResult, void *pUserData)
{
	if(!IVideo::Current())
	{
		log_error("videorecorder", "Not recording.");
		return;
	}

	IVideo::Current()->Stop();
	log_info("videorecorder", "Stopped recording.");
}

#endif

void CClient::Con_Rcon(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pSelf->Rcon(pResult->GetString(0));
}

void CClient::Con_RconAuth(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pSelf->RconAuth("", pResult->GetString(0));
}

void CClient::Con_RconLogin(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pSelf->RconAuth(pResult->GetString(0), pResult->GetString(1));
}

void CClient::Con_BeginFavoriteGroup(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	if(pSelf->m_FavoritesGroup)
	{
		log_error("client", "opening favorites group while there is already one, discarding old one");
		for(int i = 0; i < pSelf->m_FavoritesGroupNum; i++)
		{
			char aAddr[NETADDR_MAXSTRSIZE];
			net_addr_str(&pSelf->m_aFavoritesGroupAddresses[i], aAddr, sizeof(aAddr), true);
			log_warn("client", "discarding %s", aAddr);
		}
	}
	pSelf->m_FavoritesGroup = true;
	pSelf->m_FavoritesGroupAllowPing = false;
	pSelf->m_FavoritesGroupNum = 0;
}

void CClient::Con_EndFavoriteGroup(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	if(!pSelf->m_FavoritesGroup)
	{
		log_error("client", "closing favorites group while there is none, ignoring");
		return;
	}
	log_info("client", "adding group of %d favorites", pSelf->m_FavoritesGroupNum);
	pSelf->m_pFavorites->Add(pSelf->m_aFavoritesGroupAddresses, pSelf->m_FavoritesGroupNum);
	if(pSelf->m_FavoritesGroupAllowPing)
	{
		pSelf->m_pFavorites->AllowPing(pSelf->m_aFavoritesGroupAddresses, pSelf->m_FavoritesGroupNum, true);
	}
	pSelf->m_FavoritesGroup = false;
}

void CClient::Con_AddFavorite(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	NETADDR Addr;

	if(net_addr_from_url(&Addr, pResult->GetString(0), nullptr, 0) != 0 && net_addr_from_str(&Addr, pResult->GetString(0)) != 0)
	{
		char aBuf[128];
		str_format(aBuf, sizeof(aBuf), "invalid address '%s'", pResult->GetString(0));
		pSelf->m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "client", aBuf);
		return;
	}
	bool AllowPing = pResult->NumArguments() > 1 && str_find(pResult->GetString(1), "allow_ping");
	char aAddr[NETADDR_MAXSTRSIZE];
	net_addr_str(&Addr, aAddr, sizeof(aAddr), true);
	if(pSelf->m_FavoritesGroup)
	{
		if(pSelf->m_FavoritesGroupNum == (int)std::size(pSelf->m_aFavoritesGroupAddresses))
		{
			log_error("client", "discarding %s because groups can have at most a size of %d", aAddr, pSelf->m_FavoritesGroupNum);
			return;
		}
		// 启动执行 favorites.cfg 恢复收藏会复用本命令，降为 debug 避免启动期刷屏。
		log_debug("client", "adding %s to favorites group", aAddr);
		pSelf->m_aFavoritesGroupAddresses[pSelf->m_FavoritesGroupNum] = Addr;
		pSelf->m_FavoritesGroupAllowPing = pSelf->m_FavoritesGroupAllowPing || AllowPing;
		pSelf->m_FavoritesGroupNum += 1;
	}
	else
	{
		log_debug("client", "adding %s to favorites", aAddr);
		pSelf->m_pFavorites->Add(&Addr, 1);
		if(AllowPing)
		{
			pSelf->m_pFavorites->AllowPing(&Addr, 1, true);
		}
	}
}

void CClient::Con_RemoveFavorite(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	NETADDR Addr;
	if(net_addr_from_str(&Addr, pResult->GetString(0)) == 0)
		pSelf->m_pFavorites->Remove(&Addr, 1);
}

void CClient::DemoSliceBegin()
{
	if(State() == IClient::STATE_DEMOPLAYBACK && m_DemoPlayer.IsPlaying())
		GameClient()->OnDemoClipPoint(true, m_DemoPlayer.BaseInfo()->m_CurrentTick);
}
void CClient::DemoSliceEnd()
{
	if(State() == IClient::STATE_DEMOPLAYBACK && m_DemoPlayer.IsPlaying())
		GameClient()->OnDemoClipPoint(false, m_DemoPlayer.BaseInfo()->m_CurrentTick);
}
void CClient::Con_DemoSliceBegin(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pSelf->DemoSliceBegin();
}

void CClient::Con_DemoSliceEnd(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pSelf->DemoSliceEnd();
}

void CClient::Con_SaveReplay(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	if(pResult->NumArguments())
	{
		int Length = pResult->GetInteger(0);
		if(Length <= 0)
		{
			pSelf->m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "replay", "ERROR: length must be greater than 0 second.");
		}
		else
		{
			if(pResult->NumArguments() >= 2)
			{
				pSelf->SaveReplay(Length, pResult->GetString(1));
			}
			else
			{
				pSelf->SaveReplay(Length);
			}
		}
	}
	else
	{
		pSelf->SaveReplay(g_Config.m_ClReplayLength);
	}
}

void CClient::SaveReplay(const int Length, const char *pFilename)
{
	const bool IsHighlight = pFilename[0] == '\0';
	const auto ReportFailure = [this, IsHighlight](const char *pMessage = Localizable("Failed to save demo")) noexcept {
		try
		{
			if(IsHighlight)
				GameClient()->OnHighlightSaved(false);
			if(pMessage)
				GameClient()->Echo(Localize(pMessage));
		}
		catch(...)
		{
		}
	};
	try
	{
		if(!g_Config.m_ClReplays)
		{
			m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "replay", "Feature is disabled. Please enable it via configuration.");
			ReportFailure(Localizable("Replay feature is disabled!"));
			return;
		}

		IDemoRecorder *pRecorder = DemoRecorder(RECORDER_REPLAYS);
		if(!pRecorder->IsRecording())
		{
			m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "replay", "ERROR: demorecorder isn't recording. Try to rejoin to fix that.");
			ReportFailure(nullptr);
		}
		else if(pRecorder->Length() < 1)
		{
			m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "replay", "ERROR: demorecorder isn't recording for at least 1 second.");
			ReportFailure(nullptr);
		}
		else
		{
			char aFilename[IO_MAX_PATH_LENGTH];
			if(IsHighlight)
			{
				char aTimestamp[20];
				str_timestamp(aTimestamp, sizeof(aTimestamp));
				str_format(aFilename, sizeof(aFilename), "demos/highlight/高光-%s.demo", aTimestamp);
			}
			else
			{
				str_format(aFilename, sizeof(aFilename), "demos/replays/%s.demo", pFilename);
			}
			const std::string Path = qmclient::media_paths::Resolve(Storage(), g_Config, aFilename);
			if(!demo_output::ValidDestination(*Storage(), Path.c_str()) || !qmclient::media_paths::PrepareWrite(Storage(), Path))
			{
				ReportFailure();
				return;
			}
			str_copy(aFilename, Path.c_str());
			const int EndTick = GameTick(g_Config.m_ClDummy);
			const int StartTick = replay_save::StartTick(EndTick, Length, GameTickSpeed());
			const auto MakeJob = [&]() {
				return std::make_shared<CDemoEdit>(GameClient()->NetVersion(), &m_SnapshotDelta, &m_SnapshotDeltaSixup,
					m_pStorage, pRecorder->CurrentFilename(), aFilename, StartTick, EndTick, nullptr, IsHighlight);
			};
			const auto Enqueue = [this](const std::shared_ptr<CDemoEdit> &pJob) { return Engine()->TryAddJob(pJob); };
			const auto Restart = [this]() {
				DemoRecorder_UpdateReplayRecorder();
				return !g_Config.m_ClReplays || DemoRecorder(RECORDER_REPLAYS)->IsRecording();
			};
			const auto Result = replay_save::Submit(*pRecorder, m_EditJobs, MakeJob, Enqueue, Restart);
			if(Result.m_Outcome == replay_save::EOutcome::SUBMITTED)
				m_pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "replay", "Saving replay...");
			else
				ReportFailure();
			if(Result.m_RestartFailed)
				log_warn("replay", "Replay recording could not be restarted");
		}
	}
	catch(...)
	{
		ReportFailure();
	}
}

bool CClient::DemoSlice(const char *pDstPath, CLIENTFUNC_FILTER pfnFilter, void *pUser)
{
	if(m_DemoPlayer.IsPlaying())
	{
		return m_DemoEditor.Slice(m_DemoPlayer.Filename(), pDstPath, g_Config.m_ClDemoSliceBegin, g_Config.m_ClDemoSliceEnd, pfnFilter, pUser);
	}
	return false;
}

bool CClient::DemoSlice(const char *pDstPath, const std::vector<SDemoSliceSegment> &vSegments, CLIENTFUNC_FILTER pfnFilter, void *pUser)
{
	if(m_DemoPlayer.IsPlaying())
	{
		return m_DemoEditor.Slice(m_DemoPlayer.Filename(), pDstPath, vSegments, pfnFilter, pUser);
	}
	return false;
}

std::shared_ptr<CDemoExportJob> CClient::StartDemoExport(const std::string &Source, const std::string &Destination, const std::vector<SDemoSliceSegment> &vSegments,
	DEMOFUNC_FILTER pFilter, bool ReplaceExisting, std::function<bool()> &&ExportCamera)
{
	try
	{
		auto pJob = std::make_shared<CDemoExportJob>(m_SnapshotDelta, m_SnapshotDeltaSixup, *Storage(), Source, Destination,
			vSegments, pFilter, ReplaceExisting, std::move(ExportCamera));
		return Engine()->TryAddJob(pJob) ? pJob : nullptr;
	}
	catch(...)
	{
		return nullptr;
	}
}

bool CClient::IsForegroundDemoPlayback() const
{
	if(State() != IClient::STATE_DEMOPLAYBACK || !m_DemoPlayer.IsPlaying() || PoseSessionActive() || PoseCaptureActive())
		return false;
#if defined(CONF_VIDEORECORDER)
	// 分段导出预热和段间切换时，录像器可能尚未创建。
	if(IVideo::Current() || m_pVideoExportTask || VideoExportConcatPending())
		return false;
#endif
	return m_pGraphics != nullptr && m_pGraphics->WindowOpen() && m_pGraphics->WindowActive();
}

const char *CClient::DemoPlayer_Play(const char *pFilename, int StorageType)
{
	// Don't disconnect unless the file exists (only for play command)
	if(!Storage()->FileExists(pFilename, StorageType))
		return Localize("No demo with this filename exists");

	DisconnectInternal();
	m_aNetClient[CONN_MAIN].ResetErrorString();

	SetState(IClient::STATE_LOADING);
	SetLoadingStateDetail(IClient::ELoadingStateDetail::LOADING_DEMO);
	if((bool)m_LoadingCallback)
		m_LoadingCallback(IClient::ELoadingCallbackDetail::DEMO);

	// try to start playback
	m_DemoPlayer.SetListener(this);
	if(m_DemoPlayer.Load(Storage(), pFilename, StorageType))
	{
		DisconnectWithReason(m_DemoPlayer.ErrorMessage());
		return m_DemoPlayer.ErrorMessage();
	}

	m_DemoSourceStorageType = StorageType;
	m_Sixup = m_DemoPlayer.IsSixup();

	// load map
	const CMapInfo *pMapInfo = m_DemoPlayer.GetMapInfo();
	const char *pError = LoadMapSearch(pMapInfo->m_aName, pMapInfo->m_Sha256, pMapInfo->m_Crc);
	if(pError)
	{
		if(!m_DemoPlayer.ExtractMap(Storage()))
		{
			DisconnectWithReason(pError);
			return pError;
		}

		pError = LoadMapSearch(pMapInfo->m_aName, pMapInfo->m_Sha256, pMapInfo->m_Crc);
		if(pError)
		{
			DisconnectWithReason(pError);
			return pError;
		}
	}

	// setup current server info
	m_CurrentServerInfo = {};
	str_copy(m_CurrentServerInfo.m_aMap, pMapInfo->m_aName);
	m_CurrentServerInfo.m_MapCrc = pMapInfo->m_Crc;
	m_CurrentServerInfo.m_MapSize = pMapInfo->m_Size;

	// enter demo playback state
	SetState(IClient::STATE_DEMOPLAYBACK);

	GameClient()->OnConnected();

	// setup buffers
	BeginDemoSnapshots();

	if(!m_DemoPlayer.Play())
	{
		const char *pPlayError = m_DemoPlayer.ErrorMessage()[0] != '\0' ? m_DemoPlayer.ErrorMessage() : Localize("Error playing demo");
		DisconnectWithReason(pPlayError);
		return pPlayError;
	}
	GameClient()->OnEnterGame();

	return nullptr;
}

#if defined(CONF_VIDEORECORDER)
const char *CClient::DemoPlayer_RenderClips(const SClipVideoExport &Request)
{
	if(IVideo::Current() || m_pVideoExportTask || m_SegmentConcat.Pending() || Request.m_vTargets.empty())
		return Localize("Failed to save video");

	m_vPublishedClipVideoOutputs.clear();
	m_PublishingClipVideoOutput.clear();
	m_ClipVideoPaused = false;
	if(const char *pError = DemoPlayer_Play(Request.m_Source.c_str(), Request.m_StorageType))
		return pError;
	m_DemoPlayer.SetSpeedIndex(Request.m_SpeedIndex);
	if(StartSegmentedVideoExport(Request.m_vTargets.front().m_Name.c_str(), false, -1.0f, -1.0f, &Request) != EVideoExportStartResult::STARTED)
		return Localize("Failed to save video");
	return nullptr;
}

bool CClient::ClipVideoExportActive() const
{
	return (m_pVideoExportTask && m_pVideoExportTask->ExplicitOutputs()) ||
	       (!m_PublishingClipVideoOutput.empty() && m_SegmentConcat.Pending());
}

int CClient::ClipVideoProgress() const
{
	return m_pVideoExportTask ? m_pVideoExportTask->ProgressPercent(m_DemoPlayer.BaseInfo()->m_CurrentTick) : 100;
}

std::vector<std::string> CClient::TakeClipVideoOutputs()
{
	CollectClipVideoOutput();
	return std::exchange(m_vPublishedClipVideoOutputs, std::vector<std::string>{});
}

void CClient::PauseClipVideoExport(bool Paused)
{
	m_ClipVideoPaused = Paused;
	if(Paused)
		m_DemoPlayer.Pause();
	else if(m_PublishingClipVideoOutput.empty())
		m_DemoPlayer.Unpause();
	// 确认 UI 只在采集完全暂停后显示，不受「随回放暂停」配置影响。
	if(IVideo::Current())
		IVideo::Current()->Pause(Paused);
}

void CClient::SetDemoExportWindowTitle(const char *pTitle)
{
	SDL_Window *pWindow = SDL_GetWindowFromID(Graphics()->GetWindowId());
	if(!pWindow)
		return;
	if(pTitle)
	{
		if(!m_DemoExportWindowTitle)
		{
			const char *pOriginal = SDL_GetWindowTitle(pWindow);
			m_DemoExportWindowTitle = pOriginal ? pOriginal : "";
		}
		SDL_SetWindowTitle(pWindow, pTitle);
	}
	else if(m_DemoExportWindowTitle)
	{
		SDL_SetWindowTitle(pWindow, m_DemoExportWindowTitle->c_str());
		m_DemoExportWindowTitle.reset();
	}
}

const char *CClient::DemoPlayer_Render(const char *pFilename, int StorageType, const char *pVideoName, int SpeedIndex, bool StartPaused, float RangeStartSec, float RangeEndSec)
{
	const char *pError = DemoPlayer_Play(pFilename, StorageType);
	if(pError)
		return pError;

	// 两个入口共享选区校验；启动失败返回错误，不能把非法选区变成整段录像。
	if(g_Config.m_QmVideoSegmentSeconds > 0 || CVideoExportTask::HasRange(RangeStartSec, RangeEndSec))
	{
		const auto Result = StartSegmentedVideoExport(pVideoName, false, RangeStartSec, RangeEndSec);
		if(Result == EVideoExportStartResult::FAILED)
			return Localize("Failed to save video");
		if(Result == EVideoExportStartResult::STARTED)
		{
			m_DemoPlayer.SetSpeedIndex(SpeedIndex);
			if(StartPaused)
				m_DemoPlayer.Pause();
			return nullptr;
		}
	}

	StartVideo(pVideoName, false);
	if(!IVideo::Current())
		return Localize("Failed to save video");
	m_DemoPlayer.SetSpeedIndex(SpeedIndex);
	if(StartPaused)
	{
		m_DemoPlayer.Pause();
	}
	return nullptr;
}
#endif

void CClient::Con_Play(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pSelf->HandleDemoPath(pResult->GetString(0));
}

void CClient::Con_DemoPlay(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	if(pSelf->m_DemoPlayer.IsPlaying())
	{
		if(pSelf->m_DemoPlayer.BaseInfo()->m_Paused)
		{
			pSelf->m_DemoPlayer.Unpause();
		}
		else
		{
			pSelf->m_DemoPlayer.Pause();
		}
	}
}

void CClient::Con_DemoSpeed(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pSelf->m_DemoPlayer.SetSpeed(pResult->GetFloat(0));
}

void CClient::DemoRecorder_Start(const char *pFilename, bool WithTimestamp, int Recorder)
{
	dbg_assert(State() == IClient::STATE_ONLINE, "Client must be online to record demo");

	if(!m_pMap || !m_pMap->IsLoaded())
	{
		log_error("demo_recorder", "Map is not loaded yet.");
		return;
	}

	char aFilename[IO_MAX_PATH_LENGTH];
	if(WithTimestamp)
	{
		char aTimestamp[20];
		str_timestamp(aTimestamp, sizeof(aTimestamp));
		if(Recorder == RECORDER_REPLAYS)
		{
			char aRandomSuffix[9];
			secure_random_password(aRandomSuffix, sizeof(aRandomSuffix), 8);
			str_format(aFilename, sizeof(aFilename), "demos/%s_%s_%s.demo", pFilename, aTimestamp, aRandomSuffix);
		}
		else
		{
			str_format(aFilename, sizeof(aFilename), "demos/%s_%s.demo", pFilename, aTimestamp);
		}
	}
	else
	{
		str_format(aFilename, sizeof(aFilename), "demos/%s.demo", pFilename);
	}

	const std::string Path = qmclient::media_paths::Resolve(Storage(), g_Config, aFilename);
	if(!qmclient::media_paths::PrepareWrite(Storage(), Path))
	{
		GameClient()->Echo(Localize("Failed to save demo"));
		return;
	}
	str_copy(aFilename, Path.c_str());
	if(DemoRecorders()[Recorder].Start(
		   Storage(),
		   aFilename,
		   IsSixup() ? GameClient()->NetVersion7() : GameClient()->NetVersion(),
		   m_aCurrentMap,
		   m_pMap->Sha256(),
		   m_pMap->Crc(),
		   "client",
		   m_pMap->Size(),
		   nullptr,
		   m_pMap->File(),
		   nullptr,
		   nullptr) == -1)
		GameClient()->Echo(Localize("Failed to save demo"));
}

void CClient::DemoRecorder_HandleAutoStart()
{
	if(State() != IClient::STATE_ONLINE)
	{
		return;
	}

	if(g_Config.m_ClAutoDemoRecord)
	{
		DemoRecorder_Stop(RECORDER_AUTO);

		char aFilename[IO_MAX_PATH_LENGTH];
		str_format(aFilename, sizeof(aFilename), "auto/%s", m_aCurrentMap);
		DemoRecorder_Start(aFilename, true, RECORDER_AUTO);

		if(g_Config.m_ClAutoDemoMax && DemoRecorder(RECORDER_AUTO)->IsRecording())
		{
			// clean up auto recorded demos
			CFileCollection AutoDemos;
			const std::string Path = qmclient::media_paths::Resolve(Storage(), g_Config, "demos/auto");
			if(!Path.empty())
				AutoDemos.Init(Storage(), Path.c_str(), "" /* empty for wild card */, ".demo", g_Config.m_ClAutoDemoMax);
		}
	}

	DemoRecorder_UpdateReplayRecorder();
}

void CClient::DemoRecorder_UpdateReplayRecorder()
{
	if(!g_Config.m_ClReplays && DemoRecorder(RECORDER_REPLAYS)->IsRecording())
	{
		DemoRecorder(RECORDER_REPLAYS)->Stop(IDemoRecorder::EStopMode::REMOVE_FILE);
	}

	if(g_Config.m_ClReplays && !DemoRecorder(RECORDER_REPLAYS)->IsRecording())
	{
		char aFilename[IO_MAX_PATH_LENGTH];
		str_format(aFilename, sizeof(aFilename), "replays/replay_tmp_%s", m_aCurrentMap);
		DemoRecorder_Start(aFilename, true, RECORDER_REPLAYS);
	}
}

void CClient::DemoRecorder_Stop(int Recorder)
{
	auto &Demo = DemoRecorders()[Recorder];
	if(Recorder == RECORDER_AUTO && Demo.IsRecording() && Demo.HasMarkers())
	{
		// 使用开始录制时的实际目录，录制期间修改媒体路径也能保留带时间标记的录像。
		const char *pCurrent = Demo.CurrentFilename();
		const char *pBase = fs_filename(pCurrent);
		const std::string MarkedPath = std::string(pCurrent, pBase) + "marked/" + pBase;
		if(qmclient::media_paths::PrepareWrite(Storage(), MarkedPath))
		{
			Demo.Stop(IDemoRecorder::EStopMode::KEEP_FILE, MarkedPath.c_str());
			return;
		}
	}
	Demo.Stop(Recorder == RECORDER_REPLAYS ? IDemoRecorder::EStopMode::REMOVE_FILE : IDemoRecorder::EStopMode::KEEP_FILE);
}

bool CClient::DemoRecorder_AddDemoMarker(int Recorder)
{
	return DemoRecorders()[Recorder].AddDemoMarker();
}

CDemoRecorder (&CClient::DemoRecorders()) [RECORDER_MAX] {
	if(IsSixup())
	{
		return m_aDemoRecordersSixup;
	}
	return m_aDemoRecorders;
}

IDemoRecorder *CClient::DemoRecorder(int Recorder)
{
	return &DemoRecorders()[Recorder];
}

void CClient::Con_Record(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;

	if(pSelf->State() != IClient::STATE_ONLINE)
	{
		log_error("demo_recorder", "Client is not online.");
		return;
	}
	if(pSelf->DemoRecorder(RECORDER_MANUAL)->IsRecording())
	{
		log_error("demo_recorder", "Demo recorder already recording to '%s'.", pSelf->DemoRecorder(RECORDER_MANUAL)->CurrentFilename());
		return;
	}

	if(pResult->NumArguments())
		pSelf->DemoRecorder_Start(pResult->GetString(0), false, RECORDER_MANUAL);
	else
		pSelf->DemoRecorder_Start(pSelf->m_aCurrentMap, true, RECORDER_MANUAL);
}

void CClient::Con_StopRecord(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pSelf->DemoRecorder(RECORDER_MANUAL)->Stop(IDemoRecorder::EStopMode::KEEP_FILE);
}

void CClient::Con_AddDemoMarker(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	for(int Recorder = 0; Recorder < RECORDER_MAX; Recorder++)
		pSelf->DemoRecorder_AddDemoMarker(Recorder);
}

void CClient::Con_BenchmarkQuit(IConsole::IResult *pResult, void *pUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	int Seconds = pResult->GetInteger(0);
	const char *pFilename = pResult->GetString(1);
	pSelf->BenchmarkQuit(Seconds, pFilename);
}

void CClient::BenchmarkQuit(int Seconds, const char *pFilename)
{
	// 同名文件会被截断，先关闭上一次的输出并写完缓冲。
	m_pBenchmarkFile.reset();
	m_pBenchmarkFile.reset(Storage()->OpenFile(pFilename, IOFLAG_WRITE, IStorage::TYPE_ABSOLUTE));
	m_BenchmarkStopTime = time_get() + time_freq() * Seconds;
}

void CClient::StartHangWatchdog()
{
	if(m_HangWatchdog.Started())
		return;
	try
	{
		if(m_aHangDumpDir[0] == '\0' && Storage() != nullptr)
			Storage()->GetCompletePath(IStorage::TYPE_SAVE, gs_pQmCrashDumpDir, m_aHangDumpDir, sizeof(m_aHangDumpDir));
		OnStartupProgress(EStartupStage::NETWORK);
		if(!m_HangWatchdog.Start(m_HangInfo.Read(), QmHangDiagnostics::MAIN_LOOP_TIMEOUT_NS, [](void *pUser, int64_t Now, const QmHangDiagnostics::SSnapshot &Snapshot) { static_cast<CClient *>(pUser)->WriteHangReportAndDump(Now, Snapshot); }, this))
			log_warn("hang", "failed to start hang watchdog");
	}
	catch(...)
	{
		// 路径或心跳准备失败不影响客户端运行，活动状态仍须回收。
		m_HangWatchdog.Stop();
	}
}

void CClient::StopHangWatchdog()
{
	m_HangWatchdog.Stop();
}

void CClient::OnStartupProgress(EStartupStage Stage)
{
	m_HangStartupStage = Stage;
	UpdateHangHeartbeat();
}

void CClient::UpdateHangHeartbeat(QmHangDiagnostics::EMainStage Stage)
{
#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_CRASHDUMP)
	const auto &aRecorders = DemoRecorders();
	unsigned ActiveRecorders = 0;
	for(int i = 0; i < RECORDER_MAX; ++i)
	{
		if(aRecorders[i].IsRecording())
			ActiveRecorders |= 1U << i;
	}
	gs_CrashMonitor.RecordHeartbeat(m_State, GameTick(CONN_MAIN), ActiveRecorders);
#endif
	QmHangDiagnostics::SSnapshot Info;
	Info.m_StartupStage = m_HangStartupStage;
	Info.m_Stage = Stage;
	Info.m_State = m_State;
#if defined(CONF_FAMILY_WINDOWS)
	Info.m_MainThreadId = GetCurrentThreadId();
#endif
	Info.m_SmtcEnabled = g_Config.m_QmSmtcEnable != 0;
	Info.m_LyricsEnabled = g_Config.m_QmLyricsEnable != 0;
	str_copy(Info.m_aConfiguredBackend, g_Config.m_GfxBackend);
	str_copy(Info.m_aCurrentMap, m_aCurrentMap);
	const NETADDR *pAddr = ServerAddress();
	if(!pAddr || pAddr->type == NETTYPE_INVALID)
	{
		str_copy(Info.m_aServerAddr, "unknown");
	}
	else
	{
		char aAddr[NETADDR_MAXSTRSIZE];
		net_addr_str(pAddr, aAddr, sizeof(aAddr), true);
		str_copy(Info.m_aServerAddr, aAddr);
	}
	// 心跳使用单调时钟纳秒，与客户端状态作为同一份快照发布。
	Info.m_LastHeartbeat = time_get_nanoseconds().count();
	m_HangInfo.Publish(Info);
}

void CClient::WriteHangReportAndDump(int64_t Now, const QmHangDiagnostics::SSnapshot &Snapshot)
{
	if(m_aHangDumpDir[0] == '\0')
		return;

	char aDate[64];
	str_timestamp(aDate, sizeof(aDate));

	char aReportFilename[IO_MAX_PATH_LENGTH];
	str_format(aReportFilename, sizeof(aReportFilename),
		GAME_NAME "_%s_hang_report_%s_%d_%s.txt",
		CONF_PLATFORM_STRING, aDate, pid(), GIT_SHORTREV_HASH != nullptr ? GIT_SHORTREV_HASH : "");
	char aReportPath[IO_MAX_PATH_LENGTH];
	str_format(aReportPath, sizeof(aReportPath), "%s/%s", m_aHangDumpDir, aReportFilename);
	fs_makedir_rec_for(aReportPath);

	bool ReportWritten = false;
	IOHANDLE File = io_open(aReportPath, IOFLAG_WRITE);
	if(File)
	{
		std::unique_ptr<void, decltype(&io_close)> FileOwner(File, &io_close);
		const int64_t LastHeartbeat = Snapshot.m_LastHeartbeat;
		const float SecondsSinceHeartbeat = (Now - LastHeartbeat) / 1e9f;
		char aOsVersion[128];
		if(!os_version_str(aOsVersion, sizeof(aOsVersion)))
			str_copy(aOsVersion, "unknown");

		char aBuf[2048];
		str_copy(aBuf, "QmClient hang diagnostic report\n");
		io_write(File, aBuf, str_length(aBuf));

		str_copy(aBuf, "Report type: hang\n");
		io_write(File, aBuf, str_length(aBuf));

		str_format(aBuf, sizeof(aBuf), "Timestamp: %s\n", aDate);
		io_write(File, aBuf, str_length(aBuf));

		str_format(aBuf, sizeof(aBuf), "Process ID: %d\n", pid());
		io_write(File, aBuf, str_length(aBuf));

		const char *pPhase = Snapshot.Starting() ? "startup" : (Snapshot.m_Stage == QmHangDiagnostics::EMainStage::SHUTDOWN ? "shutdown" : "main_loop");
		str_format(aBuf, sizeof(aBuf), "Hang phase: %s\nHang status at capture: unresponsive\nHang timeout threshold: %lld seconds\n",
			pPhase, (long long)(Snapshot.TimeoutNs() / 1'000'000'000));
		io_write(File, aBuf, str_length(aBuf));

		str_format(aBuf, sizeof(aBuf), "No heartbeat duration: %.1f seconds\n", SecondsSinceHeartbeat);
		io_write(File, aBuf, str_length(aBuf));

		str_format(aBuf, sizeof(aBuf), "%s: %s\nConfigured graphics backend: %s\nSMTC enabled: %d\nLyrics enabled: %d\n",
			Snapshot.Starting() ? "Startup stage" : "Last main loop stage",
			Snapshot.Starting() ? QmHangDiagnostics::StartupStageName(Snapshot.m_StartupStage) : QmHangDiagnostics::MainStageName(Snapshot.m_Stage),
			Snapshot.m_aConfiguredBackend, Snapshot.m_SmtcEnabled, Snapshot.m_LyricsEnabled);
		io_write(File, aBuf, str_length(aBuf));
#if defined(CONF_FAMILY_WINDOWS)
		str_format(aBuf, sizeof(aBuf), "Main thread ID: %lu\n", Snapshot.m_MainThreadId);
		io_write(File, aBuf, str_length(aBuf));
#endif

		str_format(aBuf, sizeof(aBuf), "Heartbeat clock: now=%lld, last=%lld, delta=%lld\n", (long long)Now, (long long)LastHeartbeat, (long long)(Now - LastHeartbeat));
		io_write(File, aBuf, str_length(aBuf));

		str_format(aBuf, sizeof(aBuf), "Client state: %s (%d)\n", ClientStateToString(Snapshot.m_State), Snapshot.m_State);
		io_write(File, aBuf, str_length(aBuf));

		str_format(aBuf, sizeof(aBuf), "Current map: %s\n", Snapshot.m_aCurrentMap);
		io_write(File, aBuf, str_length(aBuf));

		str_format(aBuf, sizeof(aBuf), "Server address: %s\n", Snapshot.m_aServerAddr);
		io_write(File, aBuf, str_length(aBuf));

		str_format(aBuf, sizeof(aBuf), "OS version: %s\n", aOsVersion);
		io_write(File, aBuf, str_length(aBuf));

		str_format(aBuf, sizeof(aBuf), "Game version: %s %s %s\n", GAME_NAME, GAME_RELEASE_VERSION, GIT_SHORTREV_HASH != nullptr ? GIT_SHORTREV_HASH : "");
		io_write(File, aBuf, str_length(aBuf));

		str_format(aBuf, sizeof(aBuf), "Report directory: %s\n", m_aHangDumpDir);
		io_write(File, aBuf, str_length(aBuf));

		const bool Synced = io_sync(File) == 0 && !io_error(File);
		ReportWritten = io_close(FileOwner.release()) == 0 && Synced;
	}

#if defined(CONF_FAMILY_WINDOWS)
	char aDumpFilename[IO_MAX_PATH_LENGTH];
	str_format(aDumpFilename, sizeof(aDumpFilename),
		GAME_NAME "_%s_hang_dump_%s_%d_%s.dmp",
		CONF_PLATFORM_STRING, aDate, pid(), GIT_SHORTREV_HASH != nullptr ? GIT_SHORTREV_HASH : "");
	char aDumpPath[IO_MAX_PATH_LENGTH];
	str_format(aDumpPath, sizeof(aDumpPath), "%s/%s", m_aHangDumpDir, aDumpFilename);
	fs_makedir_rec_for(aDumpPath);
	const auto DumpResult = QmHangDiagnostics::WriteDump(aDumpPath);
	const bool Appended = ReportWritten && QmHangDiagnostics::AppendDumpResult(aReportPath, aDumpPath, DumpResult);
	if(!DumpResult.Written())
	{
		try
		{
			log_warn("hang", "failed to write minidump '%s': stage=%s error=%lu (%s)", aDumpPath,
				QmHangDiagnostics::DumpStageName(DumpResult.m_Stage), DumpResult.m_Error, windows_format_system_message(DumpResult.m_Error).c_str());
		}
		catch(...)
		{
			// 日志说明分配失败后仍继续尝试报告器。
		}
	}
	if(!Appended)
		log_warn("hang", "failed to append minidump result to '%s': status=%s stage=%s error=%lu dump='%s'", aReportPath,
			DumpResult.Written() ? "written" : "failed", QmHangDiagnostics::DumpStageName(DumpResult.m_Stage), DumpResult.m_Error, aDumpPath);
#endif

	if(!ReportWritten)
	{
		log_warn("hang", "failed to write hang report '%s'", aReportPath);
#if defined(CONF_FAMILY_WINDOWS)
		// 部分写入的报告可能缺少阶段字段，不能按旧格式补弹。
		if(fs_is_file(aReportPath))
			MarkQmCrashReportShown(aReportPath);
#endif
		return;
	}
#if defined(CONF_FAMILY_WINDOWS)
	if(!Snapshot.Starting() && m_HangInfo.StillUnresponsive() && !crashdump_launch_reporter_if_available(aReportPath))
		log_warn("hang", "failed to launch hang reporter for '%s'", aReportPath);
#endif

	// 报告线程只等待主线程发布进展或停止。转储期间已经恢复时直接取首次恢复时间。
	const auto RecoveredAt = m_HangInfo.WaitForResolution();
	if(!QmHangDiagnostics::AppendResolution(aReportPath, Snapshot.m_LastHeartbeat, RecoveredAt))
	{
		log_warn("hang", "failed to append hang outcome to '%s'", aReportPath);
#if defined(CONF_FAMILY_WINDOWS)
		// 磁盘满或报告被占用时仍尽力阻止下次启动误报。
		MarkQmCrashReportShown(aReportPath);
#endif
	}
}

bool CClient::HandleQmGraphicsFatalError()
{
	// 图形后端已经记录了致命错误（例如 Vulkan VK_ERROR_DEVICE_LOST）。
	// TakeFatalError 已保存第一份诊断并停止提交；这里写诊断报告再干净退出。
	// 用户的渲染后端与窗口模式等显式设置保持原样。
	// qm_enhanced_rendering 已移除：SDF 常驻，设备丢失不再持久化改写渲染开关，
	// 避免自动重启循环；下一次会话由 SDF 管线重新尝试创建。
	if(m_QmGraphicsFatalErrorHandled)
		return false;
	m_QmGraphicsFatalErrorHandled = true;

	const char *pFatalError = Graphics()->GetFatalError();

	const int EnhancedRenderingMode = 0; // 配置已移除；保留报告字段兼容旧日志格式
	char aQmFallbackInfo[256] = "none (qm_enhanced_rendering removed)";

	char aGpuInfo[512];
	GetGpuInfoString(aGpuInfo);
	char aDate[64];
	str_timestamp(aDate, sizeof(aDate));
	char aBackend[64];
	str_copy(aBackend, g_Config.m_GfxBackend);
	EBackendType FailedBackend = graphics_backend::BackendFromCrashReport(aGpuInfo);
	if(FailedBackend == BACKEND_TYPE_AUTO)
		FailedBackend = graphics_backend::ParseBackendName(aBackend, BACKEND_TYPE_AUTO);
	char aServerAddr[NETADDR_MAXSTRSIZE];
	const NETADDR *pAddr = ServerAddress();
	if(!pAddr || pAddr->type == NETTYPE_INVALID)
		str_copy(aServerAddr, "unknown");
	else
		net_addr_str(pAddr, aServerAddr, sizeof(aServerAddr), true);
	char aFilename[IO_MAX_PATH_LENGTH];
	// 文件名保持与 echndl 的崩溃报告一致，便于统一归档与反馈。
	str_format(aFilename, sizeof(aFilename), "%s/" GAME_NAME "_%s_crash_log_%s_%d_%s_fatal_report.txt",
		gs_pQmCrashDumpDir, CONF_PLATFORM_STRING, aDate, pid(), GIT_SHORTREV_HASH != nullptr ? GIT_SHORTREV_HASH : "");

	char aPath[IO_MAX_PATH_LENGTH];
	Storage()->GetCompletePath(IStorage::TYPE_SAVE, aFilename, aPath, sizeof(aPath));
	fs_makedir_rec_for(aPath);

	char aHeader[2048];
	str_format(aHeader, sizeof(aHeader),
		"QmClient runtime graphics fault report\n"
		"Report type: graphics_fatal_error\n"
		"Timestamp: %s\n"
		"Process ID: %d\n"
		"Graphics backend: %s\n"
		"Configured graphics backend: %s\n"
		"Client state: %s (%d)\n"
		"Qm enhanced rendering fallback: %s\n"
		"Qm enhanced rendering mode before fallback: %d\n"
		"Configured Vulkan recording threads: %d\n"
		"Current map: %s\n"
		"Server address: %s\n"
		"Game version: %s %s %s\n",
		aDate, pid(), graphics_backend::BackendName(FailedBackend), aBackend, ClientStateToString(m_State), m_State,
		aQmFallbackInfo, EnhancedRenderingMode, g_Config.m_GfxRenderThreadCount,
		m_aCurrentMap[0] != '\0' ? m_aCurrentMap : "(none)",
		aServerAddr,
		GAME_NAME, GAME_RELEASE_VERSION, GIT_SHORTREV_HASH != nullptr ? GIT_SHORTREV_HASH : "");
	if(!QmGraphicsDiagnostics::WriteReport(aPath, aHeader, pFatalError, aGpuInfo))
	{
		log_error("gfx", "could not write runtime graphics fault report to '%s'", aPath);
	}

	log_error("gfx", "graphics backend reported a fatal error, stopping the client: %s",
		pFatalError[0] != '\0' ? pFatalError : "(no details)");
	SetState(IClient::STATE_QUITTING);
	return true;
}

void CClient::EnsureWindowShown()
{
	if(m_WindowShown)
		return;
	// 隐藏路径先完成后缓冲绘制再显示；可见创建路径无需重复同步与显示。
	if(!Graphics()->WindowOpen())
		Graphics()->ShowWindow();
	m_WindowShown = true;
}

void CClient::UpdateAndSwap()
{
	// 加载帧可能在组件初始化期间处理事件，关闭请求交给主循环统一收尾。
	m_QuitRequestedWhileLoading |= Input()->Update() != 0;
	EnsureWindowShown();
	Graphics()->Swap();
	Graphics()->Clear(0, 0, 0);
	if(g_Config.m_QmGraphicsTrace >= 3)
		dbg_msg("gfx/swap", "swap source=loading state=%d", State());
	m_GlobalTime = static_cast<double>(time_get_impl() - m_GlobalStartTime) / time_freq();
	// 加载帧完成也是主线程进展，保留当前启动阶段或主循环期限。
	UpdateHangHeartbeat();
}

void CClient::ServerBrowserUpdate()
{
	m_ServerBrowser.RequestResort();
}

void CClient::ConchainServerBrowserUpdate(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	pfnCallback(pResult, pCallbackUserData);
	if(pResult->NumArguments())
		((CClient *)pUserData)->ServerBrowserUpdate();
}

void CClient::InitChecksum()
{
	CChecksumData *pData = &m_Checksum.m_Data;
	pData->m_SizeofData = sizeof(*pData);
	str_copy(pData->m_aVersionStr, CLIENT_NAME " " GAME_RELEASE_VERSION " (" CONF_PLATFORM_STRING "; " CONF_ARCH_STRING ")");
	pData->m_Start = time_get();
	os_version_str(pData->m_aOsVersion, sizeof(pData->m_aOsVersion));
	secure_random_fill(&pData->m_Random, sizeof(pData->m_Random));
	pData->m_Version = GameClient()->DDNetVersion();
	pData->m_SizeofClient = sizeof(*this);
	pData->m_SizeofConfig = sizeof(pData->m_Config);
	pData->InitFiles();
}

#ifndef DDNET_CHECKSUM_SALT
// salt@checksum.ddnet.tw: db877f2b-2ddb-3ba6-9f67-a6d169ec671d
#define DDNET_CHECKSUM_SALT \
	{ \
		{ \
			0xdb, 0x87, 0x7f, 0x2b, 0x2d, 0xdb, 0x3b, 0xa6, \
				0x9f, 0x67, 0xa6, 0xd1, 0x69, 0xec, 0x67, 0x1d, \
		} \
	}
#endif

int CClient::HandleChecksum(int Conn, CUuid Uuid, CUnpacker *pUnpacker)
{
	int Start = pUnpacker->GetInt();
	int Length = pUnpacker->GetInt();
	if(pUnpacker->Error())
	{
		return 1;
	}
	if(Start < 0 || Length < 0 || Start > std::numeric_limits<int>::max() - Length)
	{
		return 2;
	}
	int End = Start + Length;
	int ChecksumBytesEnd = std::min(End, (int)sizeof(m_Checksum.m_aBytes));
	int FileStart = std::max(Start, (int)sizeof(m_Checksum.m_aBytes));
	unsigned char aStartBytes[sizeof(int32_t)];
	unsigned char aEndBytes[sizeof(int32_t)];
	uint_to_bytes_be(aStartBytes, Start);
	uint_to_bytes_be(aEndBytes, End);

	if(Start <= (int)sizeof(m_Checksum.m_aBytes))
	{
		m_Checksum.m_Data.m_Config = CConfig();
#define CHECKSUM_RECORD(Flags) (((Flags) & CFGFLAG_CLIENT) == 0 || ((Flags) & CFGFLAG_INSENSITIVE) != 0)
#define MACRO_CONFIG_INT(Name, ScriptName, Def, Min, Max, Flags, Desc) \
	if(CHECKSUM_RECORD(Flags)) \
	{ \
		m_Checksum.m_Data.m_Config.m_##Name = g_Config.m_##Name; \
	}
#define MACRO_CONFIG_COL(Name, ScriptName, Def, Flags, Desc) \
	if(CHECKSUM_RECORD(Flags)) \
	{ \
		m_Checksum.m_Data.m_Config.m_##Name = g_Config.m_##Name; \
	}
#define MACRO_CONFIG_STR(Name, ScriptName, Len, Def, Flags, Desc) \
	if(CHECKSUM_RECORD(Flags)) \
	{ \
		str_copy(m_Checksum.m_Data.m_Config.m_##Name, g_Config.m_##Name); \
	}
#include <engine/shared/config_variables.h>
#undef CHECKSUM_RECORD
#undef MACRO_CONFIG_INT
#undef MACRO_CONFIG_COL
#undef MACRO_CONFIG_STR
	}
	if(End > (int)sizeof(m_Checksum.m_aBytes))
	{
		if(m_OwnExecutableSize == 0 && m_OwnExecutable == nullptr)
		{
			m_OwnExecutable = io_current_exe();
			// io_length returns -1 on error.
			m_OwnExecutableSize = m_OwnExecutable ? io_length(m_OwnExecutable) : -1;
		}
		// Own executable not available.
		if(m_OwnExecutableSize < 0)
		{
			return 3;
		}
		if(End - (int)sizeof(m_Checksum.m_aBytes) > m_OwnExecutableSize)
		{
			return 4;
		}
	}

	SHA256_CTX Sha256Ctxt;
	sha256_init(&Sha256Ctxt);
	CUuid Salt = DDNET_CHECKSUM_SALT;
	sha256_update(&Sha256Ctxt, &Salt, sizeof(Salt));
	sha256_update(&Sha256Ctxt, &Uuid, sizeof(Uuid));
	sha256_update(&Sha256Ctxt, aStartBytes, sizeof(aStartBytes));
	sha256_update(&Sha256Ctxt, aEndBytes, sizeof(aEndBytes));
	if(Start < (int)sizeof(m_Checksum.m_aBytes))
	{
		sha256_update(&Sha256Ctxt, m_Checksum.m_aBytes + Start, ChecksumBytesEnd - Start);
	}
	if(End > (int)sizeof(m_Checksum.m_aBytes) &&
		!ChecksumAppendFileRange(Sha256Ctxt, m_OwnExecutable, FileStart - (int)sizeof(m_Checksum.m_aBytes), End - FileStart))
	{
		return 5;
	}
	SHA256_DIGEST Sha256 = sha256_finish(&Sha256Ctxt);

	CMsgPacker Msg(NETMSG_CHECKSUM_RESPONSE, true);
	Msg.AddRaw(&Uuid, sizeof(Uuid));
	Msg.AddRaw(&Sha256, sizeof(Sha256));
	SendMsg(Conn, &Msg, MSGFLAG_VITAL);

	return 0;
}

void CClient::ConchainWindowScreen(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	if(pSelf->Graphics() && pResult->NumArguments())
	{
		if(g_Config.m_GfxScreen != pResult->GetInteger(0))
		{
			pSelf->Graphics()->SwitchWindowScreen(pResult->GetInteger(0), true);
		}
	}
	else
	{
		pfnCallback(pResult, pCallbackUserData);
	}
}

void CClient::ConchainFullscreen(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	if(pSelf->Graphics() && pResult->NumArguments())
	{
		if(g_Config.m_GfxFullscreen != pResult->GetInteger(0))
		{
			pSelf->Graphics()->SetWindowParams(pResult->GetInteger(0), g_Config.m_GfxBorderless);
		}
	}
	else
	{
		pfnCallback(pResult, pCallbackUserData);
	}
}

void CClient::ConchainWindowBordered(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	if(pSelf->Graphics() && pResult->NumArguments())
	{
		if(!g_Config.m_GfxFullscreen && (g_Config.m_GfxBorderless != pResult->GetInteger(0)))
		{
			pSelf->Graphics()->SetWindowParams(g_Config.m_GfxFullscreen, !g_Config.m_GfxBorderless);
		}
	}
	else
	{
		pfnCallback(pResult, pCallbackUserData);
	}
}

void CClient::Notify(const char *pTitle, const char *pMessage)
{
	if(m_pGraphics->WindowActive() || !g_Config.m_ClShowNotifications)
		return;

	Notifications()->Notify(pTitle, pMessage);
	Graphics()->NotifyWindow();
}

void CClient::QueueVSyncChange(bool State)
{
	if(Graphics() == nullptr)
		return;
	// 开关外观必须立刻跟手：点击就把配置写上，真正切换交给下面 2 秒后的应用点。
	g_Config.m_GfxVsync = State ? 1 : 0;
	m_QmPendingVSync = State ? 1 : 0;
	// 连点不能把计时器一直往后推，否则永远落不了地——那就是"点了没反应"的成因。
	if(m_QmVSyncQueuedAt == 0)
		m_QmVSyncQueuedAt = time_get();
	dbg_msg("gfx/qm", "vsync_queue state=%d", State ? 1 : 0);
}

void CClient::OnWindowResize()
{
	TextRender()->OnPreWindowResize();
	GameClient()->OnWindowResize();
	if(m_pEditor)
		m_pEditor->OnWindowResize();
	TextRender()->OnWindowResize();
}

void CClient::ConchainWindowVSync(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	if(pSelf->Graphics() && pResult->NumArguments())
	{
		if(g_Config.m_GfxVsync != pResult->GetInteger(0))
		{
			pSelf->QueueVSyncChange(pResult->GetInteger(0) != 0);
		}
	}
	else
	{
		pfnCallback(pResult, pCallbackUserData);
	}
}

void CClient::ConchainWindowResize(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pfnCallback(pResult, pCallbackUserData);
	if(pSelf->Graphics() && pResult->NumArguments())
	{
		pSelf->Graphics()->ResizeToScreen();
	}
}

void CClient::ConchainTimeoutSeed(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pfnCallback(pResult, pCallbackUserData);
	if(pResult->NumArguments())
		pSelf->m_GenerateTimeoutSeed = false;
}

void CClient::ConchainPassword(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pfnCallback(pResult, pCallbackUserData);
	if(pResult->NumArguments() && pSelf->m_LocalStartTime) //won't set m_SendPassword before game has started
		pSelf->m_SendPassword = true;
}

void CClient::ConchainReplays(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pfnCallback(pResult, pCallbackUserData);
	if(pResult->NumArguments() && pSelf->State() == IClient::STATE_ONLINE)
	{
		pSelf->DemoRecorder_UpdateReplayRecorder();
	}
}

void CClient::ConchainInputFifo(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pfnCallback(pResult, pCallbackUserData);
	if(pResult->NumArguments() && pSelf->m_Fifo.IsInit())
	{
		pSelf->m_Fifo.Shutdown();
		pSelf->m_Fifo.Init(pSelf->m_pConsole, pSelf->Config()->m_ClInputFifo, CFGFLAG_CLIENT);
	}
}

template<int Conn>
void CClient::ConchainNetReset(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pfnCallback(pResult, pCallbackUserData);
	// 启动时不重建。改动单个端口不能清空其他连接已排队的报文。
	if(pResult->NumArguments() && pSelf->m_LocalStartTime > 0)
		pSelf->ResetSocket(Conn);
}

void CClient::ConchainLoglevel(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pfnCallback(pResult, pCallbackUserData);
	if(pResult->NumArguments())
	{
		pSelf->m_pFileLogger->SetFilter(CLogFilter{IConsole::ToLogLevelFilter(g_Config.m_Loglevel)});
	}
}

void CClient::ConchainStdoutOutputLevel(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData)
{
	CClient *pSelf = (CClient *)pUserData;
	pfnCallback(pResult, pCallbackUserData);
	if(pResult->NumArguments() && pSelf->m_pStdoutLogger)
	{
		pSelf->m_pStdoutLogger->SetFilter(CLogFilter{IConsole::ToLogLevelFilter(g_Config.m_StdoutOutputLevel)});
	}
}

void CClient::RegisterCommands()
{
	m_pConsole = Kernel()->RequestInterface<IConsole>();
	m_pFavorites = Kernel()->RequestInterface<IFavorites>();

	m_pConsole->Register("dummy_connect", "", CFGFLAG_CLIENT, Con_DummyConnect, this, "Connect dummy");
	m_pConsole->Register("dummy_disconnect", "", CFGFLAG_CLIENT | CFGFLAG_STORE, Con_DummyDisconnect, this, "Disconnect dummy");
	m_pConsole->Register("dummy_reset", "", CFGFLAG_CLIENT | CFGFLAG_STORE, Con_DummyResetInput, this, "Reset dummy");

	m_pConsole->Register("quit", "", CFGFLAG_CLIENT | CFGFLAG_STORE, Con_Quit, this, "Quit the client");
	m_pConsole->Register("exit", "", CFGFLAG_CLIENT | CFGFLAG_STORE, Con_Quit, this, "Quit the client");
	m_pConsole->Register("restart", "", CFGFLAG_CLIENT | CFGFLAG_STORE, Con_Restart, this, "Restart the client");
	m_pConsole->Register("minimize", "", CFGFLAG_CLIENT | CFGFLAG_STORE, Con_Minimize, this, "Minimize the client");
	m_pConsole->Register("connect", "r[host|ip]", CFGFLAG_CLIENT, Con_Connect, this, "Connect to the specified host/ip");
	m_pConsole->Register("disconnect", "", CFGFLAG_CLIENT, Con_Disconnect, this, "Disconnect from the server");
	m_pConsole->Register("qm_timeout_disconnect", "?s[mode]", CFGFLAG_CLIENT, Con_QmTimeoutDisconnect, this, "Silently disconnect using all|dummy|reconnect|detach (default: all)");
	m_pConsole->Register("qm_timeout_disconnect_dummy", "", CFGFLAG_CLIENT, Con_QmTimeoutAction<qm_timeout_disconnect::EAction::DUMMY>, this, "Silently disconnect the dummy");
	m_pConsole->Register("qm_timeout_reconnect", "", CFGFLAG_CLIENT, Con_QmTimeoutAction<qm_timeout_disconnect::EAction::RECONNECT>, this, "Silently reconnect using the same local port");
	m_pConsole->Register("qm_timeout_detach", "", CFGFLAG_CLIENT, Con_QmTimeoutAction<qm_timeout_disconnect::EAction::DETACH>, this, "Leave the old Tee and reconnect with a fresh port and temporary timeout codes");
	m_pConsole->Register("qm_timeout_reclaim", "?s[target]", CFGFLAG_CLIENT, Con_QmTimeoutReclaim, this, "Reclaim the last detached main or dummy Tee (default: main)");
	m_pConsole->Register("qm_net_qos_status", "", CFGFLAG_CLIENT, Con_QmNetQosStatus, this, "Show outgoing game traffic QoS status");
	m_pConsole->Register("ping", "", CFGFLAG_CLIENT, Con_Ping, this, "Ping the current server");
	m_pConsole->Register("screenshot", "", CFGFLAG_CLIENT | CFGFLAG_STORE, Con_Screenshot, this, "Take a screenshot");
	m_pConsole->Register("poses_render", "s[poses] ?s[output] ?s[map] ?i[scale] ?i[entities] ?i[sharpen]", CFGFLAG_CLIENT | CFGFLAG_STORE, Con_RenderPoses, this, "Render a MomentCap .poses file as a screenshot (optional 1-4x supersampling, entity overlay, sharpen 0-100)");
	// 无下划线别名：部分键盘布局/输入注入方式打不出下划线，留一个同样可用的短名。
	m_pConsole->Register("posesrender", "s[poses] ?s[output] ?s[map] ?i[scale]", CFGFLAG_CLIENT | CFGFLAG_STORE, Con_RenderPoses, this, "Alias of poses_render");
	// 与 demo 一致的两条路径：游戏内观看 / 导出。poses_render 是第三种（静态截图）。
	m_pConsole->Register("poses_open", "s[poses] ?s[map]", CFGFLAG_CLIENT | CFGFLAG_STORE, Con_PosesOpen, this, "Show a MomentCap .poses file in game (no export)");
	m_pConsole->Register("poses_close", "", CFGFLAG_CLIENT | CFGFLAG_STORE, &CClient::Con_PosesClose, this, "Leave the pose session");
	// 无下划线别名，与 posesrender 一致。
	m_pConsole->Register("posesopen", "s[poses] ?s[map]", CFGFLAG_CLIENT | CFGFLAG_STORE, Con_PosesOpen, this, "Alias of poses_open");
	m_pConsole->Register("posesclose", "", CFGFLAG_CLIENT | CFGFLAG_STORE, &CClient::Con_PosesClose, this, "Alias of poses_close");
	m_pConsole->Register("net_reset", "", CFGFLAG_CLIENT, ConNetReset, this, "Rebinds the client's listening address and port");

#if defined(CONF_VIDEORECORDER)
	m_pConsole->Register("poses_video", "s[poses] s[name] ?f[seconds] ?s[map]", CFGFLAG_CLIENT | CFGFLAG_STORE, Con_PosesVideo, this, "Record a MomentCap .poses scene to a video");
	m_pConsole->Register("posesvideo", "s[poses] s[name] ?f[seconds] ?s[map]", CFGFLAG_CLIENT | CFGFLAG_STORE, Con_PosesVideo, this, "Alias of poses_video");
	// 第一个参数必须是 s 而不是 r：r 会吞掉整行剩余内容，后面的 start/end 永远收不到。
	// 文件名含空格时用引号包裹（"my demo"）。
	m_pConsole->Register("start_video", "?s[file] ?f[start_sec] ?f[end_sec]", CFGFLAG_CLIENT, Con_StartVideo, this, "Start recording a video");
	m_pConsole->Register("stop_video", "", CFGFLAG_CLIENT | CFGFLAG_STORE, Con_StopVideo, this, "Stop recording a video");
#endif

	m_pConsole->Register("rcon", "r[rcon-command]", CFGFLAG_CLIENT, Con_Rcon, this, "Send specified command to rcon");
	m_pConsole->Register("rcon_auth", "r[password]", CFGFLAG_CLIENT, Con_RconAuth, this, "Authenticate to rcon");
	m_pConsole->Register("rcon_login", "s[username] r[password]", CFGFLAG_CLIENT, Con_RconLogin, this, "Authenticate to rcon with a username");
	m_pConsole->Register("play", "r[file]", CFGFLAG_CLIENT | CFGFLAG_STORE, Con_Play, this, "Play back a demo");
	m_pConsole->Register("record", "?r[file]", CFGFLAG_CLIENT, Con_Record, this, "Start recording a demo");
	m_pConsole->Register("stoprecord", "", CFGFLAG_CLIENT, Con_StopRecord, this, "Stop recording a demo");
	m_pConsole->Register("add_demomarker", "", CFGFLAG_CLIENT, Con_AddDemoMarker, this, "Add demo timeline marker");
	m_pConsole->Register("begin_favorite_group", "", CFGFLAG_CLIENT, Con_BeginFavoriteGroup, this, "Use this before `add_favorite` to group favorites. End with `end_favorite_group`");
	m_pConsole->Register("end_favorite_group", "", CFGFLAG_CLIENT, Con_EndFavoriteGroup, this, "Use this after `add_favorite` to group favorites. Start with `begin_favorite_group`");
	m_pConsole->Register("add_favorite", "s[host|ip] ?s['allow_ping']", CFGFLAG_CLIENT, Con_AddFavorite, this, "Add a server as a favorite");
	m_pConsole->Register("remove_favorite", "r[host|ip]", CFGFLAG_CLIENT, Con_RemoveFavorite, this, "Remove a server from favorites");
	m_pConsole->Register("demo_slice_start", "", CFGFLAG_CLIENT, Con_DemoSliceBegin, this, "Mark the beginning of a demo cut");
	m_pConsole->Register("demo_slice_end", "", CFGFLAG_CLIENT, Con_DemoSliceEnd, this, "Mark the end of a demo cut");
	m_pConsole->Register("demo_play", "", CFGFLAG_CLIENT, Con_DemoPlay, this, "Play/pause the current demo");
	m_pConsole->Register("demo_speed", "f[speed]", CFGFLAG_CLIENT, Con_DemoSpeed, this, "Set current demo speed");

	m_pConsole->Register("save_replay", "?i[length] ?r[filename]", CFGFLAG_CLIENT | CFGFLAG_STORE, Con_SaveReplay, this, "Save a replay of the last defined amount of seconds");
	m_pConsole->Register("benchmark_quit", "i[seconds] r[file]", CFGFLAG_CLIENT | CFGFLAG_STORE, Con_BenchmarkQuit, this, "Benchmark frame times for number of seconds to file, then quit");

	RustVersionRegister(*m_pConsole);

	m_pConsole->Chain("cl_timeout_seed", ConchainTimeoutSeed, this);
	m_pConsole->Chain("cl_replays", ConchainReplays, this);
	m_pConsole->Chain("cl_input_fifo", ConchainInputFifo, this);
	m_pConsole->Chain("cl_port", ConchainNetReset<CONN_MAIN>, this);
	m_pConsole->Chain("cl_dummy_port", ConchainNetReset<CONN_DUMMY>, this);
	m_pConsole->Chain("cl_contact_port", ConchainNetReset<CONN_CONTACT>, this);
	m_pConsole->Chain("bindaddr", ConchainNetReset<-1>, this);

	m_pConsole->Chain("password", ConchainPassword, this);

	// used for server browser update
	m_pConsole->Chain("br_filter_string", ConchainServerBrowserUpdate, this);
	m_pConsole->Chain("br_exclude_string", ConchainServerBrowserUpdate, this);
	m_pConsole->Chain("br_filter_full", ConchainServerBrowserUpdate, this);
	m_pConsole->Chain("br_filter_empty", ConchainServerBrowserUpdate, this);
	m_pConsole->Chain("br_filter_spectators", ConchainServerBrowserUpdate, this);
	m_pConsole->Chain("br_filter_friends", ConchainServerBrowserUpdate, this);
	m_pConsole->Chain("br_filter_country", ConchainServerBrowserUpdate, this);
	m_pConsole->Chain("br_filter_country_index", ConchainServerBrowserUpdate, this);
	m_pConsole->Chain("br_filter_pw", ConchainServerBrowserUpdate, this);
	m_pConsole->Chain("br_filter_gametype", ConchainServerBrowserUpdate, this);
	m_pConsole->Chain("br_filter_gametype_strict", ConchainServerBrowserUpdate, this);
	m_pConsole->Chain("br_filter_connecting_players", ConchainServerBrowserUpdate, this);
	m_pConsole->Chain("br_filter_serveraddress", ConchainServerBrowserUpdate, this);
	m_pConsole->Chain("br_filter_unfinished_map", ConchainServerBrowserUpdate, this);
	m_pConsole->Chain("br_filter_login", ConchainServerBrowserUpdate, this);
	m_pConsole->Chain("add_favorite", ConchainServerBrowserUpdate, this);
	m_pConsole->Chain("remove_favorite", ConchainServerBrowserUpdate, this);
	m_pConsole->Chain("end_favorite_group", ConchainServerBrowserUpdate, this);

	m_pConsole->Chain("gfx_screen", ConchainWindowScreen, this);
	m_pConsole->Chain("gfx_screen_width", ConchainWindowResize, this);
	m_pConsole->Chain("gfx_screen_height", ConchainWindowResize, this);
	m_pConsole->Chain("gfx_screen_refresh_rate", ConchainWindowResize, this);
	m_pConsole->Chain("gfx_fullscreen", ConchainFullscreen, this);
	m_pConsole->Chain("gfx_borderless", ConchainWindowBordered, this);
	m_pConsole->Chain("gfx_vsync", ConchainWindowVSync, this);

	m_pConsole->Chain("loglevel", ConchainLoglevel, this);
	m_pConsole->Chain("stdout_output_level", ConchainStdoutOutputLevel, this);
}

static CClient *CreateClient()
{
	return new CClient;
}

void CClient::HandleConnectAddress(const NETADDR *pAddr)
{
	net_addr_str(pAddr, m_aCmdConnect, sizeof(m_aCmdConnect), true);
}

void CClient::HandleConnectLink(const char *pLink)
{
	// Chrome works fine with ddnet:// but not with ddnet:
	// Check ddnet:// before ddnet: because we don't want the // as part of connect command
	const char *pConnectLink = str_startswith(pLink, CONNECTLINK_DOUBLE_SLASH);
	if(pConnectLink)
	{
		str_copy(m_aCmdConnect, pConnectLink);
	}
	else
	{
		pConnectLink = str_startswith(pLink, CONNECTLINK_NO_SLASH);
		if(pConnectLink)
		{
			str_copy(m_aCmdConnect, pConnectLink);
		}
		else
		{
			str_copy(m_aCmdConnect, pLink);
		}
	}
	// Edge appends / to the URL
	const int Length = str_length(m_aCmdConnect);
	if(Length > 0 && m_aCmdConnect[Length - 1] == '/')
		m_aCmdConnect[Length - 1] = '\0';
}

void CClient::HandleDemoPath(const char *pPath)
{
	str_copy(m_aCmdPlayDemo, pPath);
}

void CClient::HandlePosesPath(const char *pPath)
{
	str_copy(m_aCmdOpenPoses, pPath);
}

void CClient::HandleMapPath(const char *pPath)
{
	str_copy(m_aCmdEditMap, pPath);
}

static bool UnknownArgumentCallback(const char *pCommand, void *pUser)
{
	CClient *pClient = static_cast<CClient *>(pUser);
	if(str_startswith(pCommand, CONNECTLINK_NO_SLASH))
	{
		pClient->HandleConnectLink(pCommand);
		return true;
	}
	else if(str_endswith_nocase(pCommand, ".demo"))
	{
		pClient->HandleDemoPath(pCommand);
		return true;
	}
	else if(str_endswith_nocase(pCommand, ".poses"))
	{
		pClient->HandlePosesPath(pCommand);
		return true;
	}
	else if(str_endswith(pCommand, ".map"))
	{
		pClient->HandleMapPath(pCommand);
		return true;
	}
	return false;
}

struct SSaveUnknownCommandContext
{
	IConfigManager *m_pConfigManager;
	ConfigDomain m_ConfigDomain;
};

static bool SaveUnknownDomainCommandCallback(const char *pCommand, void *pUser)
{
	SSaveUnknownCommandContext *pContext = static_cast<SSaveUnknownCommandContext *>(pUser);
	pContext->m_pConfigManager->StoreUnknownCommand(pCommand, pContext->m_ConfigDomain);
	return true;
}

// Windows 发布客户端只从固定存档目录自动读取配置；资源目录不承载玩家配置。
#if defined(CONF_FAMILY_WINDOWS)
static constexpr int CLIENT_CONFIG_STORAGE_TYPE = IStorage::TYPE_SAVE;
#else
static constexpr int CLIENT_CONFIG_STORAGE_TYPE = IStorage::TYPE_ALL;
#endif

static const char *GetConfigLoadPath(IStorage *pStorage, const CConfigDomain &ConfigDomain)
{
	if(ConfigDomain.m_aConfigPath == nullptr)
		return nullptr;
	if(pStorage->FileExists(ConfigDomain.m_aConfigPath, CLIENT_CONFIG_STORAGE_TYPE))
		return ConfigDomain.m_aConfigPath;
	if(ConfigDomain.m_aPreviousConfigPath != nullptr && pStorage->FileExists(ConfigDomain.m_aPreviousConfigPath, CLIENT_CONFIG_STORAGE_TYPE))
		return ConfigDomain.m_aPreviousConfigPath;
	if(ConfigDomain.m_aLegacyConfigPath != nullptr && pStorage->FileExists(ConfigDomain.m_aLegacyConfigPath, CLIENT_CONFIG_STORAGE_TYPE))
		return ConfigDomain.m_aLegacyConfigPath;
	return nullptr;
}

/*
	Server Time
	Client Mirror Time
	Client Predicted Time

	Snapshot Latency
		Downstream latency

	Prediction Latency
		Upstream latency
*/

#if defined(CONF_PLATFORM_MACOS)
extern "C" int TWMain(int argc, const char **argv)
#elif defined(CONF_PLATFORM_ANDROID)
static int gs_AndroidStarted = false;
extern "C" [[gnu::visibility("default")]] int SDL_main(int argc, char *argv[]);
int SDL_main(int argc, char *argv2[])
#elif defined(CONF_PLATFORM_HARMONYOS)
extern "C" [[gnu::visibility("default")]] int SDL_main(int argc, char *argv[]);
int SDL_main(int argc, char *argv2[])
#elif defined(CONF_PLATFORM_IOS)
extern "C" int SDL_main(int argc, char *argv[]);
int SDL_main(int argc, char *argv2[])
#else
int main(int argc, const char **argv)
#endif
{
#if defined(CONF_FAMILY_WINDOWS) && defined(_MSC_VER)
	// 媒体进程在游戏、配置和崩溃监视器初始化前分流。
	if(argc >= 2 && str_comp(argv[1], "--qm-smtc-worker") == 0)
		return QmSmtc::RunWorker(argc, argv);
#endif
#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_CRASHDUMP)
	// 仅接收两个十进制句柄。等待进程不初始化 COM、SDL、配置和游戏，也不会再启动监视器。
	if(argc >= 2 && str_comp(argv[1], "--qm-crash-monitor") == 0)
		return argc == 4 ? QmCrashMonitor::Run(argv[2], argv[3]) : 2;
#endif
#if defined(CONF_FAMILY_WINDOWS)
	if(const auto Result = QmHangDiagnostics::RunDumpWorker(argc, argv))
		return *Result;
#endif
	const int64_t MainStart = time_get();

#if defined(CONF_PLATFORM_HARMONYOS)
	// SDL 的 OpenHarmony 后端以 argc=0/argv=nullptr 调用 SDL_main，而存储初始化
	// 需要 argv[0] 来定位可执行文件同级的 data 目录。prepareEngine 已把引擎目录
	// 写入环境变量，这里补一个稳定的程序名，避免空指针访问并保留便携路径语义。
	static char s_aHarmonyArgv0[IO_MAX_PATH_LENGTH];
	static char *s_apHarmonyArgv[2];
	if(argc <= 0 || argv2 == nullptr)
	{
		const char *pEngineDirectory = SDL_getenv("QM_HARMONY_ENGINE_DIR");
		str_format(s_aHarmonyArgv0, sizeof(s_aHarmonyArgv0), "%s/QmClient",
			pEngineDirectory != nullptr && pEngineDirectory[0] != '\0' ? pEngineDirectory : ".");
		s_apHarmonyArgv[0] = s_aHarmonyArgv0;
		s_apHarmonyArgv[1] = nullptr;
		argc = 1;
		argv2 = s_apHarmonyArgv;
	}
#endif

#if defined(CONF_PLATFORM_ANDROID) || defined(CONF_PLATFORM_IOS)
	const char **argv = const_cast<const char **>(argv2);
#elif defined(CONF_PLATFORM_HARMONYOS)
	const char **argv = const_cast<const char **>(argv2);
#endif
#if defined(CONF_PLATFORM_ANDROID)
	// Android might not unload the library from memory, causing globals like gs_AndroidStarted
	// not to be initialized correctly when starting the app again.
	if(gs_AndroidStarted)
	{
		ShowMessageBoxWithoutGraphics({.m_pTitle = "Android Error", .m_pMessage = "The app was started, but not closed properly, this causes bugs. Please restart or manually close this task."});
		std::exit(0);
	}
	gs_AndroidStarted = true;
#elif defined(CONF_FAMILY_WINDOWS)
	CWindowsComLifecycle WindowsComLifecycle(true, CWindowsComLifecycle::EInitMode::CHECKED);
	if(!WindowsComLifecycle.IsInitialized())
	{
		try
		{
			log_error("client", "Failed to initialize Windows COM.");
		}
		catch(...)
		{
			// 诊断失败不影响失败退出。
		}
		return -1;
	}
#endif
	CCmdlineFix CmdlineFix(&argc, &argv);
#if defined(CONF_FAMILY_WINDOWS)
	// 宽字符参数准备失败时可能沿用 CRT 参数，不把本地代码页字节交给 UTF-8 路径接口。
	if(!std::all_of(argv, argv + argc, str_utf8_check))
	{
		try
		{
			log_error("client", "Failed to convert command-line arguments to UTF-8.");
		}
		catch(...)
		{
			// 诊断失败不影响失败退出。
		}
		return -1;
	}
#endif

	// 独立看图进程在游戏、配置和网络初始化之前分流。
	if(argc >= 2 && str_comp(argv[1], "--qm-screenshot-viewer") == 0)
		return argc == 5 ? RunQmScreenshotViewer(argv[2], argv[3], argv[4]) : 2;

	// QmClient: 测试专用注入开关，供 qmclient_scripts/integration 的进程级回归测试
	// 在真实客户端里触发主线程断言。正常运行不会传入该参数。
	for(int i = 1; i < argc; ++i)
	{
		if(str_comp(argv[i], "--qm-test-main-thread-assert") == 0)
			gs_QmTestMainThreadAssert = true;
		if(str_comp(argv[i], "--qm-test-main-thread-stall") == 0)
			gs_QmTestMainThreadStall = true;
#if defined(CONF_FAMILY_WINDOWS)
		if(str_comp(argv[i], "--qm-test-main-thread-exception") == 0)
			gs_QmTestMainThreadException = true;
#endif
		if(str_comp(argv[i], "--qm-test-shutdown-cleanup-stall") == 0)
			gs_QmTestShutdownCleanupStall = true;
	}

#if defined(CONF_FAMILY_WINDOWS)
	for(int i = 1; i < argc; ++i)
	{
		if(str_comp(argv[i], "--qm-preview-launch-crash-reporter") == 0)
		{
			if(i + 1 >= argc || !IsQmCrashReporterPath(argv[i + 1]) || !crashdump_launch_reporter_if_available(argv[i + 1]))
				return 2;
			return 0;
		}
		if(str_comp(argv[i], "--qm-crash-reporter") == 0)
		{
			if(i + 1 >= argc || !ShowQmCrashReporterDialog(argv[i + 1]))
				return 2;
			return 0;
		}
		if(str_comp(argv[i], "--qm-preview-crash-dialog") == 0)
		{
			// 预览也覆盖“退出清理已完成后弹出报告”的真实时序，
			// 确保过期的看门狗不会在 10 秒后关掉用户正在阅读的窗口。
			StartForcedExitWatchdog();
			StopForcedExitWatchdog();
			const char *pPreviewType = i + 1 < argc ? argv[i + 1] : "graphics";
			const char *pPreviewTitle = "Graphics Error";
			const char *pPreviewMessage =
				"Submitting to graphics queue failed.\n"
				"device lost\n"
				"Submitting the render commands failed. Try to update your GPU drivers.\n\n"
				"For detailed troubleshooting instructions please read our Wiki:\n"
				"https://wiki.ddnet.org/wiki/GFX_Troubleshooting\n\n"
				"Platform: win64 (little endian)\n"
				"Configuration: development preview\n"
				"Game version: QmClient development build\n"
				"OS version: Windows\n\n"
				"Configured graphics backend: Vulkan 1.4.0\n"
				"GPU: Preview GPU - 4K / high-DPI layout test\n"
				"Texture: 101.34 MiB, Buffer: 24.38 MiB, Streamed: 20.50 MiB, Staging: 48.00 MiB";
			if(str_comp_nocase(pPreviewType, "assertion") == 0)
			{
				pPreviewTitle = "Assertion Error";
				pPreviewMessage =
					"An assertion error occurred. Please take a screenshot and report this error.\n"
					"Please also share the assert log and crash log found in the 'dumps/QmClient_Crash' folder in your config directory.\n\n"
					"menus.cpp(2048): popup state must have an active owner\n\n"
					"Platform: win64 (little endian)\n"
					"Configuration: development preview\n"
					"Game version: QmClient development build\n"
					"OS version: Windows";
			}
			else if(str_comp_nocase(pPreviewType, "fatal") == 0)
			{
				pPreviewTitle = "QmClient Crash Report";
				pPreviewMessage =
					"QmClient fatal error report\n"
					"Report type: fatal-crash\n"
					"Timestamp: 2026-09-10 20:26:00.000\n"
					"Reason: Unhandled structured exception\n"
					"Process ID: 12345\n"
					"Thread ID: 67890\n"
					"Exception code: 0xC0000005 (EXCEPTION_ACCESS_VIOLATION)\n"
					"Exception address: 0x00007FF612345678\n"
					"Exception module: DDNet.exe + 0x123456\n"
					"Access violation operation: read\n"
					"Access violation target address: 0x0000000000000000\n"
					"Fallback minidump written: yes";
			}
			else if(str_comp_nocase(pPreviewType, "hang") == 0)
			{
				pPreviewTitle = "QmClient Hang Report";
				pPreviewMessage =
					"QmClient hang diagnostic report\n"
					"Report type: hang\n"
					"Timestamp: 2026-09-10_20-26-00\n"
					"Process ID: 12345\n"
					"Hang timeout threshold: 10 seconds\n"
					"No heartbeat duration: 12.4 seconds\n"
					"Client state: online (3)\n"
					"Current map: Tutorial\n"
					"Server address: 127.0.0.1:8303\n"
					"OS version: Windows\n"
					"Game version: QmClient development build\n"
					"Report directory: dumps/QmClient_Crash";
			}
			std::vector<IGraphics::CMessageBoxButton> vPreviewButtons;
			if(str_comp_nocase(pPreviewType, "graphics") == 0)
				vPreviewButtons.push_back({.m_pLabel = "Show Wiki"});
			vPreviewButtons.push_back({.m_pLabel = "Show crash reports"});
			vPreviewButtons.push_back({.m_pLabel = "Close report", .m_Confirm = true, .m_Cancel = true});
			ShowMessageBoxWithoutGraphics({
				.m_pTitle = pPreviewTitle,
				.m_pMessage = pPreviewMessage,
				.m_Style = IGraphics::EMessageBoxStyle::QM_FESTIVE,
				.m_vButtons = vPreviewButtons,
			});
			return 0;
		}
	}
#endif

	std::vector<std::shared_ptr<ILogger>> vpLoggers;
	std::shared_ptr<ILogger> pStdoutLogger = nullptr;
#if defined(CONF_PLATFORM_ANDROID)
	pStdoutLogger = std::shared_ptr<ILogger>(log_logger_android());
#elif defined(CONF_PLATFORM_HARMONYOS)
	pStdoutLogger = std::shared_ptr<ILogger>(log_logger_harmonyos());
#else
	bool Silent = false;
	for(int i = 1; i < argc; i++)
	{
		if(str_comp("-s", argv[i]) == 0 || str_comp("--silent", argv[i]) == 0)
		{
			Silent = true;
		}
	}
	if(!Silent)
	{
		pStdoutLogger = std::shared_ptr<ILogger>(log_logger_stdout());
	}
#endif
	std::shared_ptr<CFutureLogger> pFuturePerfFileLogger = std::make_shared<CFutureLogger>();
	if(pStdoutLogger)
	{
		vpLoggers.push_back(pStdoutLogger);
	}
	std::shared_ptr<CFutureLogger> pFutureFileLogger = std::make_shared<CFutureLogger>();
	vpLoggers.push_back(pFutureFileLogger);
	std::shared_ptr<CFutureLogger> pFutureConsoleLogger = std::make_shared<CFutureLogger>();
	vpLoggers.push_back(pFutureConsoleLogger);
	std::shared_ptr<CFutureLogger> pFutureAssertionLogger = std::make_shared<CFutureLogger>();
	vpLoggers.push_back(pFutureAssertionLogger);
	std::shared_ptr<ILogger> pFallbackLogger(log_logger_collection(std::move(vpLoggers)).release());
	log_set_global_logger(log_logger_prefix_router(pFuturePerfFileLogger, pFallbackLogger, "perf/").release());

#if defined(CONF_PLATFORM_ANDROID)
	// Initialize Android after logger is available
	const char *pAndroidInitError = InitAndroid();
	if(pAndroidInitError != nullptr)
	{
		log_error("android", "%s", pAndroidInitError);
		ShowMessageBoxWithoutGraphics({.m_pTitle = "Android Error", .m_pMessage = pAndroidInitError});
		std::exit(0);
	}
#elif defined(CONF_PLATFORM_IOS)
	const char *pIosInitError = InitIos();
	if(pIosInitError != nullptr)
	{
		log_error("ios", "%s", pIosInitError);
		ShowMessageBoxWithoutGraphics({.m_pTitle = "iOS Error", .m_pMessage = pIosInitError});
		std::exit(0);
	}
#endif

	std::stack<std::function<void()>> CleanerFunctions;
	std::function<void()> PerformCleanup = [&CleanerFunctions]() mutable {
		while(!CleanerFunctions.empty())
		{
			CleanerFunctions.top()();
			CleanerFunctions.pop();
		}
	};
	std::function<void()> PerformFinalCleanup = []() {
#if defined(CONF_PLATFORM_ANDROID)
		// 客户端与 SDL 已完成显式清理。只结束原生主线程会留下 Java 进程和旧静态状态，
		// 继续执行进程级静态析构又会破坏仍在运行的 Android HWUI 线程所用的锁。
		// 先完成日志写入，再直接结束进程，保持下次启动与重启时的全新状态。
		log_global_logger_finish();
		std::_Exit(0);
#elif defined(CONF_PLATFORM_EMSCRIPTEN)
		// We cannot use atexit with Emscripten so we finish the global logger here.
		// See comment in the log_set_global_logger function for details.
		log_global_logger_finish();
#endif
	};
	std::function<void()> PerformAllCleanup = [PerformCleanup, PerformFinalCleanup]() mutable {
		PerformCleanup();
		StopForcedExitWatchdog();
		PerformFinalCleanup();
	};

	// Register SDL for cleanup before creating the kernel and client,
	// so SDL is shutdown after kernel and client. Otherwise the client
	// may crash when shutting down after SDL is already shutdown.
	CleanerFunctions.emplace([]() { SDL_Quit(); });

	CClient *pClient = CreateClient();
	pClient->SetLoggers(pFutureFileLogger, std::move(pStdoutLogger), pFuturePerfFileLogger);

	IKernel *pKernel = IKernel::Create();
	pKernel->RegisterInterface(pClient, false);
	pClient->RegisterInterfaces();
	CleanerFunctions.emplace([pKernel, pClient]() {
		// Ensure that the assert handler doesn't use the client/graphics after they've been destroyed
		dbg_assert_set_handler(nullptr);
		if(gs_QmTestShutdownCleanupStall)
		{
			log_info("client", "qm test final cleanup stalled");
			std::this_thread::sleep_for(std::chrono::seconds(30));
		}
		pClient->DestroyEditor();
		pKernel->Shutdown();
		qm_smoothness::Flush();
		delete pKernel;
		delete pClient;
	});

	const std::thread::id MainThreadId = std::this_thread::get_id();
	dbg_assert_set_handler([MainThreadId, pClient](const char *pMsg) {
		if(MainThreadId != std::this_thread::get_id())
			return;

		const char *pGraphicsError = pClient->Graphics() == nullptr ? "" : pClient->Graphics()->GetFatalError();
		const bool GotGraphicsError = pGraphicsError[0] != '\0';
		const char *pTitle;
		const char *pPreamble;
		const char *pPostamble;
		if(GotGraphicsError)
		{
			pTitle = "Graphics Error";
			pPreamble =
				"A graphics error occurred. Please see details and instructions below.\n\n";
			pPostamble =
				"For detailed troubleshooting instructions please read our Wiki:\n"
				"https://wiki.ddnet.org/wiki/GFX_Troubleshooting\n\n"
				"If this did not resolve the issue, please take a screenshot and report this error.\n"
				"Please also share the assert log"
#if defined(CONF_CRASHDUMP)
				" and crash log"
#endif
				" found in the 'dumps/QmClient_Crash' folder in your config directory.\n\n";
			// This is more human readable and we don't care about the source location here,
			// because all graphics assertions come from CGraphicsBackend_Threaded::ProcessError
			// and the original message is also logged separately by the assertion system.
			pMsg = pGraphicsError;
		}
		else
		{
			pTitle = "Assertion Error";
			pPreamble =
				"An assertion error occurred. Please take a screenshot and report this error.\n"
				"Please also share the assert log"
#if defined(CONF_CRASHDUMP)
				" and crash log"
#endif
				" found in the 'dumps/QmClient_Crash' folder in your config directory.\n\n";
			pPostamble = "";
		}

		char aOsVersionString[128];
		if(!os_version_str(aOsVersionString, sizeof(aOsVersionString)))
		{
			str_copy(aOsVersionString, "unknown");
		}

		char aGpuInfo[512];
		pClient->GetGpuInfoString(aGpuInfo);

		char aMessage[2048];
		str_format(aMessage, sizeof(aMessage),
			"%s"
			"%s\n\n"
			"%s"
			"Platform: %s (%s)\n"
			"Configuration: base"
#if defined(CONF_AUTOUPDATE)
			" + autoupdate"
#endif
#if defined(CONF_CRASHDUMP)
			" + crashdump"
#endif
#if defined(CONF_DEBUG)
			" + debug"
#endif
#if defined(CONF_DISCORD)
			" + discord"
#endif
#if defined(CONF_VIDEORECORDER)
			" + videorecorder"
#endif
#if defined(CONF_WEBSOCKETS)
			" + websockets"
#endif
			"\n"
			"Game version: %s %s %s\n"
			"OS version: %s\n\n"
			"%s", // GPU info
			pPreamble,
			pMsg,
			pPostamble,
			CONF_PLATFORM_STRING, CONF_ARCH_ENDIAN_STRING,
			GAME_NAME, GAME_RELEASE_VERSION, GIT_SHORTREV_HASH != nullptr ? GIT_SHORTREV_HASH : "",
			aOsVersionString,
			aGpuInfo);
		// Also log all of this information to the assertion log file
		log_error("assertion", "%s", aMessage);
		std::vector<IGraphics::CMessageBoxButton> vButtons;
		if(GotGraphicsError)
		{
			vButtons.push_back({.m_pLabel = "Show Wiki"});
		}
		// Storage may not have been initialized yet and viewing files is not supported on Android yet
#if !defined(CONF_PLATFORM_ANDROID)
		if(pClient->Storage() != nullptr)
		{
			vButtons.push_back({.m_pLabel = "Show crash reports"});
		}
#endif
		vButtons.push_back({.m_pLabel = "OK", .m_Confirm = true, .m_Cancel = true});
		const std::optional<int> MessageResult = pClient->ShowMessageBox({
			.m_pTitle = pTitle,
			.m_pMessage = aMessage,
			.m_Style = IGraphics::EMessageBoxStyle::QM_FESTIVE,
			.m_vButtons = vButtons,
		});
		if(MessageResult.has_value())
		{
			crashdump_suppress_reporter_once();
#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_CRASHDUMP)
			gs_CrashMonitor.SuppressDialog();
#endif
		}
		if(GotGraphicsError && MessageResult && *MessageResult == 0)
		{
			pClient->ViewLink("https://wiki.ddnet.org/wiki/GFX_Troubleshooting");
		}
#if !defined(CONF_PLATFORM_ANDROID)
		if(pClient->Storage() != nullptr && MessageResult && *MessageResult == (GotGraphicsError ? 1 : 0))
		{
			char aDumpsPath[IO_MAX_PATH_LENGTH];
			pClient->Storage()->GetCompletePath(IStorage::TYPE_SAVE, gs_pQmCrashDumpDir, aDumpsPath, sizeof(aDumpsPath));
			pClient->ViewFile(aDumpsPath);
		}
#endif
		// Client will crash due to assertion, don't call PerformAllCleanup in this inconsistent state
	});

	// create the components
	IEngine *pEngine = CreateEngine(GAME_NAME, pFutureConsoleLogger, EJobPoolPolicy::INTERACTIVE);
	if(!pEngine)
	{
		log_error("client", "Failed to initialize worker threads");
		pClient->ShowMessageBox({.m_pTitle = "Initialization Error", .m_pMessage = "Failed to initialize worker threads. Close other applications and try again."});
		PerformAllCleanup();
		return -1;
	}
	pKernel->RegisterInterface(pEngine, false);
	CleanerFunctions.emplace([pEngine]() {
		// Engine has to be destroyed before the graphics so that skin download thread can finish
		delete pEngine;
	});

	IStorage *pStorage;
	{
		CMemoryLogger MemoryLogger;
		MemoryLogger.SetParent(log_get_scope_logger());
		{
			CLogScope LogScope(&MemoryLogger);
			pStorage = CreateStorage(QmClientStorageMode(), argc, argv);
		}
		if(!pStorage)
		{
			log_error("client", "Failed to initialize the storage location (see details above)");
			const std::string Details = MemoryLogger.ConcatenatedLines();
			std::string Message = "Failed to initialize the storage location.";
			if(!Details.empty())
				Message += "\n\n" + Details;
			else
				Message += " Check storage.cfg and the permissions of your save directory.";
			pClient->ShowMessageBox({.m_pTitle = "Storage Error", .m_pMessage = Message.c_str()});
			PerformAllCleanup();
			return -1;
		}
	}
	pKernel->RegisterInterface(pStorage);
	if(!qm_storage::MigrateStorageLayout(pStorage))
		log_error("client", "QmClient storage layout migration is incomplete; conflicting files were preserved");

	pFutureAssertionLogger->Set(CreateAssertionLogger(pStorage, GAME_NAME));

	{
		char aBufPath[IO_MAX_PATH_LENGTH];
		char aBufName[IO_MAX_PATH_LENGTH];
		char aDate[64];
		str_timestamp(aDate, sizeof(aDate));
		str_format(aBufName, sizeof(aBufName), "%s/" GAME_NAME "_%s_%s_%s_crash_log_%s_%d_%s.RTP", gs_pQmCrashDumpDir, GAME_RELEASE_VERSION, CONF_PLATFORM_STRING, CONF_ARCH_STRING, aDate, pid(), GIT_SHORTREV_HASH != nullptr ? GIT_SHORTREV_HASH : "");
		pStorage->GetCompletePath(IStorage::TYPE_SAVE, aBufName, aBufPath, sizeof(aBufPath));
		fs_makedir_rec_for(aBufPath);
		crashdump_init_if_available(aBufPath);
#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_CRASHDUMP)
		if(const unsigned MonitorId = gs_CrashMonitor.Start(aBufPath))
			log_info("crashdump", "exit monitor started (pid=%u)", MonitorId);
		else
			log_warn("crashdump", "exit monitor unavailable; keeping in-process crash handlers");
#endif
	}

	IConsole *pConsole = CreateConsole(CFGFLAG_CLIENT).release();
	pKernel->RegisterInterface(pConsole);

	IConfigManager *pConfigManager = CreateConfigManager();
	pKernel->RegisterInterface(pConfigManager);

	IEngineSound *pEngineSound = CreateEngineSound();
	pKernel->RegisterInterface(pEngineSound); // IEngineSound
	pKernel->RegisterInterface(static_cast<ISound *>(pEngineSound), false);

	IEngineInput *pEngineInput = CreateEngineInput();
	pKernel->RegisterInterface(pEngineInput); // IEngineInput
	pKernel->RegisterInterface(static_cast<IInput *>(pEngineInput), false);

	IEngineTextRender *pEngineTextRender = CreateEngineTextRender();
	pKernel->RegisterInterface(pEngineTextRender); // IEngineTextRender
	pKernel->RegisterInterface(static_cast<ITextRender *>(pEngineTextRender), false);

	IEngineHttp *pEngineHttp = CreateEngineHttp();
	pKernel->RegisterInterface(pEngineHttp); // IEngineHttp
	pKernel->RegisterInterface(static_cast<IHttp *>(pEngineHttp), false);

	IFrameScheduler *pFrameScheduler = CreateFrameScheduler();
	pKernel->RegisterInterface(pFrameScheduler);

	IEngineMap *pEngineMap = CreateEngineMap();
	pKernel->RegisterInterface(pEngineMap); // IEngineMap
	pKernel->RegisterInterface(static_cast<IMap *>(pEngineMap), false);

	IDiscord *pDiscord = CreateDiscord();
	pKernel->RegisterInterface(pDiscord);

	INotifications *pNotifications = CreateNotifications();
	pKernel->RegisterInterface(pNotifications);

	pClient->RegisterEditor();
	pKernel->RegisterInterface(CreateFavorites().release());
	pKernel->RegisterInterface(CreateGameClient());

	pEngine->Init();
	pConsole->Init();
	try
	{
		pConfigManager->Init();
	}
	catch(...)
	{
		log_error("client", "Failed to initialize configuration");
		PerformAllCleanup();
		return -1;
	}
	pNotifications->Init(GAME_NAME " Client");

	// register all console commands
	pClient->RegisterCommands();

	pKernel->RequestInterface<IGameClient>()->OnConsoleInit();
	pClient->InitConfigCommands();

	// execute config file
	bool LoadedClientConfig = false;
	bool LoadedQmConfig = false;
	for(ConfigDomain ConfigDomain = ConfigDomain::START; ConfigDomain < ConfigDomain::NUM; ++ConfigDomain)
	{
		std::vector<const char *> vConfigPaths;
		if(ConfigDomain == ConfigDomain::QMCLIENT)
		{
			// 变量域（v3 合并）：优先 qmclient/settings.cfg，否则按 v2 → v1 → v0 回退读取旧文件
			QmGetVariableConfigLoadPaths(pStorage, vConfigPaths);
		}
		else if(const char *pConfigPath = GetConfigLoadPath(pStorage, s_aConfigDomains[ConfigDomain]); pConfigPath != nullptr)
		{
			vConfigPaths.push_back(pConfigPath);
		}
		for(const char *pConfigPath : vConfigPaths)
		{
			LoadedClientConfig = true;
			LoadedQmConfig |= ConfigDomain == ConfigDomain::QMCLIENT && str_comp(pConfigPath, "settings_ddnet.cfg") != 0;
			if(s_aConfigDomains[ConfigDomain].m_aPreviousConfigPath != nullptr && str_comp(pConfigPath, s_aConfigDomains[ConfigDomain].m_aPreviousConfigPath) == 0)
				gs_aLoadedPreviousConfigPath[ConfigDomain] = true;

			SSaveUnknownCommandContext UnknownCommandContext{pConfigManager, ConfigDomain};
			pConsole->SetUnknownCommandCallback(SaveUnknownDomainCommandCallback, &UnknownCommandContext);
			if(!pConsole->ExecuteFile(pConfigPath, IConsole::CLIENT_ID_UNSPECIFIED, false, CLIENT_CONFIG_STORAGE_TYPE, true))
			{
				pConsole->SetUnknownCommandCallback(IConsole::EmptyUnknownCommandCallback, nullptr);
				char aError[2048];
				str_format(aError, sizeof(aError), "Failed to load config from '%s'.", pConfigPath);
				log_error("client", "%s", aError);
				pClient->ShowMessageBox({.m_pTitle = "Config File Error", .m_pMessage = aError});
				PerformAllCleanup();
				return -1;
			}
			pConsole->SetUnknownCommandCallback(IConsole::EmptyUnknownCommandCallback, nullptr);
		}
	}

	if(pStorage->FileExists(AUTOEXEC_CLIENT_FILE, CLIENT_CONFIG_STORAGE_TYPE))
	{
		pConsole->ExecuteFile(AUTOEXEC_CLIENT_FILE, IConsole::CLIENT_ID_UNSPECIFIED, false, CLIENT_CONFIG_STORAGE_TYPE);
	}
	else // fallback
	{
		pConsole->ExecuteFile(AUTOEXEC_FILE, IConsole::CLIENT_ID_UNSPECIFIED, false, CLIENT_CONFIG_STORAGE_TYPE);
	}

	QmInitializeDefaultProfile(g_Config, LoadedQmConfig, [pConfigManager](const char *pName) {
		return QmConfigValueWasExplicitlySet(*pConfigManager, pName);
	});

	if(g_Config.m_ClConfigVersion < 1)
	{
		if(g_Config.m_ClAntiPing == 0)
		{
			g_Config.m_ClAntiPingPlayers = 1;
			g_Config.m_ClAntiPingGrenade = 1;
			g_Config.m_ClAntiPingWeapons = 1;
		}
	}
	// 在清理旧遗留开关前记录其真实模式，供后续语义开关迁移使用。
	const bool WasLegacyCollisionHitbox = g_Config.m_QmShowCollisionHitbox != 0 && g_Config.m_QmHitboxMode == 0;
	const bool WasHitboxMode = g_Config.m_QmHitboxMode != 0;
	if(g_Config.m_ClConfigVersion < 3)
	{
		if(g_Config.m_QmShowCollisionHitbox && !g_Config.m_QmHitboxMode)
			g_Config.m_QmHitboxMode = 1;
		g_Config.m_QmHitboxAlpha = g_Config.m_QmCollisionHitboxAlpha;
		g_Config.m_QmHitboxColorFreeze = g_Config.m_QmCollisionHitboxColorFreeze;
		g_Config.m_QmShowCollisionHitbox = 0;
	}
	if(g_Config.m_ClConfigVersion < 4)
	{
		if(WasLegacyCollisionHitbox)
		{
			// 遗留模式不显示 Tee 圆和武器，只显示地图危险边界、探针及拾取物。
			g_Config.m_QmHitboxShowMap = 1;
			g_Config.m_QmHitboxShowTeeCollision = 0;
			g_Config.m_QmHitboxShowTeeFreeze = 1;
			g_Config.m_QmHitboxShowPickups = 1;
			g_Config.m_QmHitboxShowHammer = 0;
			g_Config.m_QmHitboxShowProjectiles = 0;
			g_Config.m_QmHitboxShowFreezeProjectiles = 0;
		}
		else if(WasHitboxMode || g_Config.m_QmHitboxShowMap || g_Config.m_QmHitboxShowTees || g_Config.m_QmHitboxShowPickups || g_Config.m_QmHitboxShowWeapons)
		{
			g_Config.m_QmHitboxShowTeeCollision = g_Config.m_QmHitboxShowTees;
			g_Config.m_QmHitboxShowTeeFreeze = g_Config.m_QmHitboxShowTees;
			g_Config.m_QmHitboxShowHammer = g_Config.m_QmHitboxShowWeapons;
			g_Config.m_QmHitboxShowProjectiles = g_Config.m_QmHitboxShowWeapons;
			g_Config.m_QmHitboxShowFreezeProjectiles = g_Config.m_QmHitboxShowWeapons;
		}
	}
	if(LoadedClientConfig && g_Config.m_ClConfigVersion < 5)
	{
		// qm_graphics_mode 是新版新增配置。旧配置没有该字段时，按原 gfx_backend
		// 推导模式，避免首次启动新版时把用户手动选择的 OpenGL/GLES 改成现代后端。
		const char *pPerformanceBackend = graphics_backend::BackendNameForGraphicsMode(graphics_backend::GRAPHICS_MODE_PERFORMANCE);
		g_Config.m_QmGraphicsMode = str_comp_nocase(g_Config.m_GfxBackend, pPerformanceBackend) == 0 ? graphics_backend::GRAPHICS_MODE_PERFORMANCE : graphics_backend::GRAPHICS_MODE_COMPATIBILITY;
	}
	if(LoadedClientConfig && g_Config.m_ClConfigVersion < 6)
	{
		// 控制台筛选把系统类拆成服务器类（bit4）与客户端类（沿用原系统位 bit0）。
		// 旧版服务器播报归在命令类（bit2），命令类开启时补上服务器位，保持原有可见性。
		if(g_Config.m_QmConsoleFilterMask & (1 << 2))
			g_Config.m_QmConsoleFilterMask |= (1 << 4);
	}
	g_Config.m_ClConfigVersion = 6;

	// parse the command line arguments
	pConsole->SetUnknownCommandCallback(UnknownArgumentCallback, pClient);
	pConsole->ParseArguments(argc - 1, &argv[1]);
	pConsole->SetUnknownCommandCallback(IConsole::EmptyUnknownCommandCallback, nullptr);

#if defined(CONF_FAMILY_WINDOWS)
	// 配置文件和命令行都生效后再决定是否显示上次遗留的报告。
	ShowPendingQmCrashReport(pStorage);
#endif

#if defined(CONF_PLATFORM_ANDROID)
	if(g_Config.m_QmMobileCrashReportExport != 0)
	{
		char aDate[64];
		str_timestamp(aDate, sizeof(aDate));
		char aDisplayName[96];
		str_format(aDisplayName, sizeof(aDisplayName), "QmClient_crash_%s_%d.txt", aDate, pid());
		const int ReportFd = PrepareAndroidCrashReportSink(aDisplayName);
		if(ReportFd >= 0)
			crashdump_set_live_report_fd(ReportFd);
		else
			log_info("crash_reporter", "could not pre-open the live crash report; the sandbox copy will be exported on the next launch");
	}
#endif

	// 静默在后台启动 Steam，客户端仍由当前进程继续启动。
	if(g_Config.m_QmSteamAutoLaunch)
		SteamOpenClient();

	ISteam *pSteam = CreateSteam();
	pKernel->RegisterInterface(pSteam);
	pClient->InitInterfaces();

	if(pSteam->GetConnectAddress())
	{
		pClient->HandleConnectAddress(pSteam->GetConnectAddress());
		pSteam->ClearConnectAddress();
	}

	std::shared_ptr<ILogger> pConfiguredFileLogger(log_logger_noop());
	if(g_Config.m_Logfile[0])
	{
		const bool Prepared = log_prepare_backend(pConfiguredFileLogger, [&]() -> std::unique_ptr<ILogger> {
			const int Mode = g_Config.m_Logappend ? IOFLAG_APPEND : IOFLAG_WRITE;
			const IOHANDLE Logfile = pStorage->OpenFile(g_Config.m_Logfile, Mode, IStorage::TYPE_SAVE_OR_ABSOLUTE);
			if(!Logfile)
				return nullptr;
			auto pFileLogger = log_logger_file(Logfile);
			pFileLogger->SetFilter(CLogFilter{IConsole::ToLogLevelFilter(g_Config.m_Loglevel)});
			return pFileLogger;
		});
		if(!Prepared)
			log_error("client", "failed to open '%s' for logging", g_Config.m_Logfile);
	}
#if defined(CONF_FAMILY_WINDOWS)
	// 试用包可在程序旁放置标记文件，只记录音频状态，避免收集聊天、设备名和完整客户端日志。
	char aAudioMarker[IO_MAX_PATH_LENGTH];
	pStorage->GetBinaryPath("qm-audio-diagnostics.txt", aAudioMarker, sizeof(aAudioMarker));
	if(fs_is_file(aAudioMarker))
	{
		const char *pDriver = SDL_getenv("SDL_AUDIO_DRIVER");
		const char *pLog = pDriver && str_comp_nocase(pDriver, "directsound") == 0 ? "dumps/qm_audio_directsound.log" : "dumps/qm_audio.log";
		const bool Prepared = log_prepare_backend(pConfiguredFileLogger, [&]() -> std::unique_ptr<ILogger> {
			const IOHANDLE File = pStorage->OpenFile(pLog, IOFLAG_WRITE, IStorage::TYPE_SAVE);
			if(!File)
				return nullptr;
			std::shared_ptr<ILogger> pAudioLogger(log_logger_prefix_file(File, "audio/device"));
			if(!pAudioLogger || !pAudioLogger->IsAvailable())
				return nullptr;
			return log_logger_collection({pConfiguredFileLogger, std::move(pAudioLogger)});
		});
		if(!Prepared)
			log_warn("client", "Unable to open audio diagnostics");
	}
#endif
	pFutureFileLogger->Set(std::move(pConfiguredFileLogger));

	// 性能诊断按保存的开关自动开始记录：qm_perf 1/0 只改配置，下次启动沿用。
	g_Config.m_QmPerfEnabled = g_Config.m_QmPerfAutoRecord != 0;

	// 性能日志文件：CFutureLogger 只能 Set 一次，启动时固定到可切换包装；
	// 游戏内 qm_perf 变化由 CClient::UpdateQmPerfFileLogger 按帧检测，立即打开/关闭文件。
	std::shared_ptr<CQmPerfFileSwitchLogger> pQmPerfFileSwitchLogger = std::make_shared<CQmPerfFileSwitchLogger>();
	pFuturePerfFileLogger->Set(pQmPerfFileSwitchLogger);
	pClient->SetQmPerfFileSwitch(std::move(pQmPerfFileSwitchLogger));
	pClient->UpdateQmPerfFileLogger();
	// QmClient: 仅开启 macOS 自动诊断（未配置性能日志）时预创建诊断目录，
	// 目录按需写入方依赖启动期存在。
	if(g_Config.m_QmMacosGraphicsDiagnostics != 0 && !g_Config.m_QmPerfEnabled && g_Config.m_QmGraphicsTrace == 0)
	{
		pStorage->CreateFolder("dumps", IStorage::TYPE_SAVE);
		pStorage->CreateFolder("dumps/QmClient_AutoDiagnostics", IStorage::TYPE_SAVE);
	}

	// Register protocol and file extensions
#if defined(CONF_FAMILY_WINDOWS)
	pClient->ShellRegister();
#endif

	// Do not automatically translate touch events to mouse events and vice versa.
	SDL_SetHint("SDL_TOUCH_MOUSE_EVENTS", "0");
	SDL_SetHint("SDL_MOUSE_TOUCH_EVENTS", "0");

#if defined(CONF_PLATFORM_MACOS)
	// Hints will not be set if there is an existing override hint or environment variable that takes precedence.
	// So this respects cli environment overrides.
	SDL_SetHint("SDL_MAC_OPENGL_ASYNC_DISPATCH", "1");
#endif

#if defined(CONF_FAMILY_WINDOWS)
	SDL_SetHint(SDL_HINT_IME_IMPLEMENTED_UI, g_Config.m_InpImeNativeUi ? "none" : "composition,candidates");
#endif
#if defined(CONF_PLATFORM_ANDROID)
	SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
#endif
#if defined(CONF_PLATFORM_ANDROID) || defined(CONF_PLATFORM_IOS)
	SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
#endif
#if defined(CONF_PLATFORM_IOS)
	// SDL 默认使用 AVAudioSessionCategoryAmbient，会被 iPhone 静音键静音；
	// 游戏音频按 playback 处理，保证静音键打开时仍有声音。
	SDL_SetHint(SDL_HINT_AUDIO_CATEGORY, "playback");
#endif

	// init SDL
	SDL_SetMainReady();
	if(!SDL_Init(0))
	{
		char aError[256];
		str_format(aError, sizeof(aError), "Unable to initialize SDL base: %s", SDL_GetError());
		log_error("client", "%s", aError);
		pClient->ShowMessageBox({.m_pTitle = "SDL Error", .m_pMessage = aError});
		PerformAllCleanup();
		return -1;
	}

	// SDL raises the timer resolution on Windows while initializing, the other platforms need this.
	thread_request_precise_wakeups();

	// run the client
	log_trace("client", "initialization finished after %.2fms, starting...", (time_get() - MainStart) * 1000.0f / (float)time_freq());
	pClient->Run();

	const bool Restarting = pClient->State() == CClient::STATE_RESTARTING;
#if !defined(CONF_PLATFORM_ANDROID)
	char aRestartBinaryPath[IO_MAX_PATH_LENGTH];
	if(Restarting)
	{
		pStorage->GetBinaryPath(PLAT_CLIENT_EXEC, aRestartBinaryPath, sizeof(aRestartBinaryPath));
	}
#endif

	std::vector<SWarning> vQuittingWarnings = pClient->QuittingWarnings();

	// QmClient: 从这里开始销毁图形后端。个别图形驱动（NVIDIA nvoglv64.dll 等）
	// 会在销毁设备/上下文时访问已释放内存。进程此时本来就要结束，这类退出期故障
	// 不再弹窗或写完整转储，只留一条日志；标记在清理前后各置一次以限定作用范围。
	const QmCrashContext::CPhaseScope ShutdownPhase(QmCrashContext::EPhase::SHUTDOWN);
#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_CRASHDUMP)
	gs_CrashMonitor.SuppressDialog();
#endif
	crashdump_mark_shutdown_begin(nullptr);

	PerformCleanup();
	// 驱动与 SDL 销毁也属于退出保护范围；后面的用户提示允许保持打开。
	StopForcedExitWatchdog();

	crashdump_mark_shutdown_end();

	for(const SWarning &Warning : vQuittingWarnings)
	{
		ShowMessageBoxWithoutGraphics({.m_pTitle = Warning.m_aWarningTitle, .m_pMessage = Warning.m_aWarningMsg});
	}

	if(Restarting)
	{
#if defined(CONF_PLATFORM_ANDROID)
		RestartAndroidApp();
#else
		shell_execute(aRestartBinaryPath, EShellExecuteWindowState::FOREGROUND);
#endif
	}

	PerformFinalCleanup();

	return 0;
}

// DDRace

const char *CClient::GetCurrentMap() const
{
	return m_aCurrentMap;
}

const char *CClient::GetCurrentMapPath() const
{
	return m_aCurrentMapPath;
}

void CClient::RaceRecord_Start(const char *pFilename)
{
	dbg_assert(State() == IClient::STATE_ONLINE, "Client must be online to record demo");
	dbg_assert(m_pMap && m_pMap->IsLoaded(), "Map must be loaded to record demo");

	if(DemoRecorders()[RECORDER_RACE].Start(
		   Storage(),
		   pFilename,
		   IsSixup() ? GameClient()->NetVersion7() : GameClient()->NetVersion(),
		   m_aCurrentMap,
		   m_pMap->Sha256(),
		   m_pMap->Crc(),
		   "client",
		   m_pMap->Size(),
		   nullptr,
		   m_pMap->File(),
		   nullptr,
		   nullptr) == -1)
		GameClient()->Echo(Localize("Failed to save demo"));
}

void CClient::RaceRecord_Stop()
{
	if(DemoRecorder(RECORDER_RACE)->IsRecording())
	{
		DemoRecorder(RECORDER_RACE)->Stop(IDemoRecorder::EStopMode::KEEP_FILE);
	}
}

bool CClient::RaceRecord_IsRecording()
{
	return DemoRecorder(RECORDER_RACE)->IsRecording();
}

EDemoMarkerResult CClient::AddDemoMarker()
{
	bool Added = false;
	for(auto &DemoRecorder : DemoRecorders())
	{
		if(DemoRecorder.IsRecording())
			Added |= DemoRecorder.AddDemoMarker();
	}
	return Added ? EDemoMarkerResult::ADDED : EDemoMarkerResult::NONE;
}

void CClient::RequestDDNetInfo()
{
	if(m_pDDNetInfoTask || m_ServerBrowser.DDNetInfoPending())
		return;

	char aUrl[256];
	str_copy(aUrl, DDNET_INFO_URL);

	if(g_Config.m_BrIndicateFinished)
	{
		char aEscaped[128];
		EscapeUrl(aEscaped, PlayerName());
		str_append(aUrl, "?name=");
		str_append(aUrl, aEscaped);
	}

	m_pDDNetInfoTask = HttpGetBoth(aUrl, Storage(), DDNET_INFO_FILE, IStorage::TYPE_SAVE);
	m_pDDNetInfoTask->ValidateBeforeOverwrite(true);
	m_pDDNetInfoTask->Timeout(CTimeout{10000, 0, 500, 10});
	m_pDDNetInfoTask->SkipByFileTime(false); // Always re-download.
	// Use ipv4 so we can know the ingame ip addresses of players before they join game servers
	m_pDDNetInfoTask->IpResolve(IPRESOLVE::V4);
	Http()->Run(m_pDDNetInfoTask);
	m_InfoState = EInfoState::LOADING;
}

SPredictionWindow CClient::PredictionWindow() const
{
	const int Conn = client_snapshot::PredictionConnection(m_aSnapshotStreams, g_Config.m_ClDummy);
	return m_Timeline.FrameAt(Conn, time_get()).m_Window;
}

void CClient::AddWarning(const SWarning &Warning)
{
	const std::unique_lock<std::mutex> Lock(m_WarningsMutex);
	m_vWarnings.emplace_back(Warning);
}

std::optional<SWarning> CClient::CurrentWarning()
{
	const std::unique_lock<std::mutex> Lock(m_WarningsMutex);
	if(m_vWarnings.empty())
	{
		return std::nullopt;
	}
	else
	{
		std::optional<SWarning> Result = std::make_optional(m_vWarnings[0]);
		m_vWarnings.erase(m_vWarnings.begin());
		return Result;
	}
}

int CClient::MaxLatencyTicks() const
{
	return GameTickSpeed() + (PredictionMargin() * GameTickSpeed()) / 1000;
}

void CClient::ResetAutoPredictionMargin()
{
	m_InputTiming.Reset();
	m_PredictionMargin = 10ms;
}

void CClient::PublishPredictionFrame(int64_t Now)
{
	const int Conn = client_snapshot::PredictionConnection(m_aSnapshotStreams, g_Config.m_ClDummy);
	m_Timeline.BeginFrame(Conn, Now, g_Config.m_QmSmoothPredictionMargin, [&](int64_t Base, int64_t GameTime) {
		m_PredictionMargin = ChoosePredictionMargin(Conn, Now, Base, GameTime);
		return m_PredictionMargin.count();
	});
}

std::chrono::nanoseconds CClient::ChoosePredictionMargin(int Conn, int64_t Now, int64_t WithoutMargin, int64_t GameTime)
{
	m_InputTiming.SetPrecision(g_Config.m_QmQpi != 0);
	if(!m_ServerCapabilities.m_SyncWeaponInput)
	{
		m_InputTiming.ClearMargin();
		return 10ms;
	}

	SQmFastInputSettings Settings;
	// QPI 外推只参与显示，不将旧快速输入的视觉提前量叠到网络边距上。
	Settings.m_Enabled = !g_Config.m_QmQpi && g_Config.m_QmFastInput != 0;
	Settings.m_FastAmountMs = g_Config.m_QmFastInputAmount;
	Settings.m_BasePredictionMarginMs = g_Config.m_ClPredictionMargin;
	const int BaseMargin = QmFastInputBasePredictionMarginMs(Settings);
	if(!g_Config.m_QmAutoMargin)
	{
		m_InputTiming.ClearMargin();
		return std::chrono::milliseconds(std::clamp(BaseMargin, 1, 300));
	}
	const int64_t Difference = WithoutMargin - GameTime;
	const int LivePredictionMs = static_cast<int>(std::clamp<int64_t>(Difference / (time_freq() / 1000), 0, std::numeric_limits<int>::max()));
	const auto &Latency = m_InputTiming.ObserveLatency(Conn, (float)LivePredictionMs, std::chrono::nanoseconds(Now));

	const int BaseMaxLatencyTicks = GameTickSpeed() + (BaseMargin * GameTickSpeed()) / 1000;
	const bool ConnectionProblems = m_aNetClient[Conn].GotProblems(BaseMaxLatencyTicks * time_freq() / GameTickSpeed());
	const NETADDR *pServerAddr = ServerAddress();
	const int Ping = pServerAddr ? m_ServerBrowser.MeasuredPing(*pServerAddr) : -1;
	const float MeasuredPingMargin = std::max(0, Ping) * 0.5f;
	const int EstimateMs = QmComputeAutoPredictionMargin(BaseMargin, MeasuredPingMargin, Latency.m_AverageMs, (float)LivePredictionMs, Latency.m_JitterMs, ConnectionProblems);
	const CInputTiming::SPhase Phase{
		std::chrono::nanoseconds(WithoutMargin), std::chrono::nanoseconds(time_freq() / GameTickSpeed()),
		std::max(m_aPredTick[CONN_MAIN], m_aPredTick[CONN_DUMMY])};
	return m_InputTiming.Apply(std::clamp(BaseMargin, 1, 300), EstimateMs, std::chrono::nanoseconds(Now),
		ConnectionProblems, g_Config.m_QmSmoothPredictionMargin, DummyConnected(), Latency.m_JitterMs > 2.0f, Phase);
}

int CClient::PredictionMargin() const
{
	return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(m_PredictionMargin).count());
}

IClient::EConnectivity CClient::UdpConnectivity(int NetType)
{
	static const int NETTYPES[2] = {NETTYPE_IPV6, NETTYPE_IPV4};
	EConnectivity Connectivity = EConnectivity::UNKNOWN;
	for(int PossibleNetType : NETTYPES)
	{
		if((NetType & PossibleNetType) == 0)
		{
			continue;
		}
		NETADDR GlobalUdpAddr;
		EConnectivity NewConnectivity;
		switch(m_aNetClient[CONN_MAIN].GetConnectivity(PossibleNetType, &GlobalUdpAddr))
		{
		case CONNECTIVITY::UNKNOWN:
			NewConnectivity = EConnectivity::UNKNOWN;
			break;
		case CONNECTIVITY::CHECKING:
			NewConnectivity = EConnectivity::CHECKING;
			break;
		case CONNECTIVITY::UNREACHABLE:
			NewConnectivity = EConnectivity::UNREACHABLE;
			break;
		case CONNECTIVITY::REACHABLE:
			NewConnectivity = EConnectivity::REACHABLE;
			break;
		case CONNECTIVITY::ADDRESS_KNOWN:
			GlobalUdpAddr.port = 0;
			if(m_HaveGlobalTcpAddr && NetType == (int)m_GlobalTcpAddr.type && net_addr_comp(&m_GlobalTcpAddr, &GlobalUdpAddr) != 0)
			{
				NewConnectivity = EConnectivity::DIFFERING_UDP_TCP_IP_ADDRESSES;
				break;
			}
			NewConnectivity = EConnectivity::REACHABLE;
			break;
		default:
			dbg_assert(false, "invalid connectivity value");
			return EConnectivity::UNKNOWN;
		}
		Connectivity = std::max(Connectivity, NewConnectivity);
	}
	return Connectivity;
}

static bool ViewLinkImpl(const char *pLink)
{
#if defined(CONF_PLATFORM_ANDROID) || defined(CONF_PLATFORM_IOS) || defined(CONF_PLATFORM_HARMONYOS)
	if(SDL_OpenURL(pLink))
	{
		return true;
	}
	log_error("client", "Failed to open link '%s' (%s)", pLink, SDL_GetError());
	return false;
#else
	if(os_open_link(pLink))
	{
		return true;
	}
	log_error("client", "Failed to open link '%s'", pLink);
	return false;
#endif
}

bool CClient::ViewLink(const char *pLink)
{
	if(!str_startswith(pLink, "https://"))
	{
		log_error("client", "Failed to open link '%s': only https-links are allowed", pLink);
		return false;
	}
	return ViewLinkImpl(pLink);
}

bool CClient::ViewFile(const char *pFilename)
{
#if defined(CONF_PLATFORM_MACOS)
	return ViewLinkImpl(pFilename);
#else
	// Create a file link so the path can contain forward and
	// backward slashes. But the file link must be absolute.
	char aWorkingDir[IO_MAX_PATH_LENGTH];
	if(fs_is_relative_path(pFilename))
	{
		if(!fs_getcwd(aWorkingDir, sizeof(aWorkingDir)))
		{
			log_error("client", "Failed to open file '%s' (failed to get working directory)", pFilename);
			return false;
		}
		str_append(aWorkingDir, "/");
	}
	else
	{
		aWorkingDir[0] = '\0';
	}

	char aFileLink[IO_MAX_PATH_LENGTH];
#if defined(CONF_PLATFORM_IOS)
	str_format(aFileLink, sizeof(aFileLink), "shareddocuments://%s%s", aWorkingDir, pFilename);
#else
	str_format(aFileLink, sizeof(aFileLink), "file://%s%s", aWorkingDir, pFilename);
#endif
	return ViewLinkImpl(aFileLink);
#endif
}

#if defined(CONF_FAMILY_WINDOWS)
void CClient::ShellRegister()
{
	char aFullPath[IO_MAX_PATH_LENGTH];
	Storage()->GetBinaryPathAbsolute(PLAT_CLIENT_EXEC, aFullPath, sizeof(aFullPath));
	if(!aFullPath[0])
	{
		log_error("client", "Failed to register protocol and file extensions: could not determine absolute path");
		return;
	}

	bool Updated = false;
	if(!windows_shell_register_protocol("ddnet", aFullPath, &Updated))
		log_error("client", "Failed to register ddnet protocol");
	if(!windows_shell_register_extension(".map", "Map File", GAME_NAME, aFullPath, &Updated))
		log_error("client", "Failed to register .map file extension");
	if(!windows_shell_register_extension(".demo", "Demo File", GAME_NAME, aFullPath, &Updated))
		log_error("client", "Failed to register .demo file extension");
	if(!windows_shell_register_extension(".poses", "Pose File", GAME_NAME, aFullPath, &Updated))
		log_error("client", "Failed to register .poses file extension");
	if(!windows_shell_register_application(GAME_NAME, aFullPath, &Updated))
		log_error("client", "Failed to register application");
	if(Updated)
		windows_shell_update();
}

void CClient::ShellUnregister()
{
	char aFullPath[IO_MAX_PATH_LENGTH];
	Storage()->GetBinaryPathAbsolute(PLAT_CLIENT_EXEC, aFullPath, sizeof(aFullPath));
	if(!aFullPath[0])
	{
		log_error("client", "Failed to unregister protocol and file extensions: could not determine absolute path");
		return;
	}

	bool Updated = false;
	if(!windows_shell_unregister_class("ddnet", &Updated))
		log_error("client", "Failed to unregister ddnet protocol");
	if(!windows_shell_unregister_class(GAME_NAME ".map", &Updated))
		log_error("client", "Failed to unregister .map file extension");
	if(!windows_shell_unregister_class(GAME_NAME ".demo", &Updated))
		log_error("client", "Failed to unregister .demo file extension");
	if(!windows_shell_unregister_class(GAME_NAME ".poses", &Updated))
		log_error("client", "Failed to unregister .poses file extension");
	if(!windows_shell_unregister_application(aFullPath, &Updated))
		log_error("client", "Failed to unregister application");
	if(Updated)
		windows_shell_update();
}
#endif

std::optional<int> CClient::ShowMessageBox(const IGraphics::CMessageBox &MessageBox)
{
	// QmClient: 弹窗在主线程上模态运行，期间主循环不再更新心跳，退出兜底看门狗也可能
	// 正在倒计时。若不在这里停用两个看门狗，用户阅读弹窗超过 10 秒会被误判为“客户端
	// 卡死”（写出误导性 hang 报告并叠加第二个弹窗），退出清理阶段的弹窗还会被兜底
	// 看门狗连窗带进程一起结束，丢失用户正在阅读的诊断信息。
	// 当前所有进程内弹窗路径在关闭后都会退出或终止进程；若将来出现关闭后继续正常
	// 运行的弹窗，需要改为暂停/恢复语义。
	StopHangWatchdog();
	StopForcedExitWatchdog();
	std::optional<int> Result = m_pGraphics == nullptr ? std::nullopt : m_pGraphics->ShowMessageBox(MessageBox);
	if(!Result)
	{
		Result = ShowMessageBoxWithoutGraphics(MessageBox);
	}
	return Result;
}

void CClient::GetGpuInfoString(char (&aGpuInfo)[512])
{
#if defined(CONF_HEADLESS_CLIENT)
	if(m_pGraphics == nullptr || !m_pGraphics->IsBackendInitialized())
	{
		str_format(aGpuInfo, std::size(aGpuInfo),
			"Configured graphics backend: headless\n"
			"Graphics %s not yet initialized.",
			m_pGraphics == nullptr ? "were" : "backend was");
	}
	else
	{
		str_copy(aGpuInfo, "Configured graphics backend: headless");
	}
#else
	char aConfiguredBackend[128];
	int DetectedMajor = 0, DetectedMinor = 0, DetectedPatch = 0;
	const char *pDetectedBackend = "";
	if(m_pGraphics != nullptr && m_pGraphics->IsBackendInitialized() && m_pGraphics->GetDetectedContextVersion(DetectedMajor, DetectedMinor, DetectedPatch, pDetectedBackend) && pDetectedBackend[0] != '\0')
		str_format(aConfiguredBackend, sizeof(aConfiguredBackend), "%s %d.%d.%d", pDetectedBackend, DetectedMajor, DetectedMinor, DetectedPatch);
	else if(str_comp_nocase(g_Config.m_GfxBackend, "Vulkan") == 0)
		str_format(aConfiguredBackend, sizeof(aConfiguredBackend), "Vulkan API %s", g_Config.m_QmVulkanApiVersion == 14 ? "1.4 (fallback 1.3/1.1)" : (g_Config.m_QmVulkanApiVersion == 13 ? "1.3 (fallback 1.1)" : "1.1"));
	else
		str_format(aConfiguredBackend, sizeof(aConfiguredBackend), "%s %d.%d.%d", g_Config.m_GfxBackend, g_Config.m_GfxGLMajor, g_Config.m_GfxGLMinor, g_Config.m_GfxGLPatch);
	if(m_pGraphics == nullptr || !m_pGraphics->IsBackendInitialized())
	{
		str_format(aGpuInfo, std::size(aGpuInfo),
			"Configured graphics backend: %s\n"
			"Graphics %s not yet initialized.",
			aConfiguredBackend,
			m_pGraphics == nullptr ? "were" : "backend was");
	}
	else
	{
		str_format(aGpuInfo, std::size(aGpuInfo),
			"Configured graphics backend: %s\n"
			"GPU: %s - %s - %s\n"
			"Texture: %.2f MiB, "
			"Buffer: %.2f MiB, "
			"Streamed: %.2f MiB, "
			"Staging: %.2f MiB",
			aConfiguredBackend,
			m_pGraphics->GetVendorString(), m_pGraphics->GetRendererString(), m_pGraphics->GetVersionString(),
			m_pGraphics->TextureMemoryUsage() / 1024.0 / 1024.0,
			m_pGraphics->BufferMemoryUsage() / 1024.0 / 1024.0,
			m_pGraphics->StreamedMemoryUsage() / 1024.0 / 1024.0,
			m_pGraphics->StagingMemoryUsage() / 1024.0 / 1024.0);
	}
#endif
}

void CClient::SetLoggers(std::shared_ptr<ILogger> &&pFileLogger, std::shared_ptr<ILogger> &&pStdoutLogger, std::shared_ptr<ILogger> &&pPerfFileLogger)
{
	m_pFileLogger = pFileLogger;
	m_pStdoutLogger = pStdoutLogger;
	m_pPerfFileLogger = pPerfFileLogger;
}

void CClient::SetQmPerfFileSwitch(std::shared_ptr<CQmPerfFileSwitchLogger> pSwitch)
{
	m_pQmPerfFileSwitchLogger = std::move(pSwitch);
	m_pQmPerfFileSwitch = static_cast<CQmPerfFileSwitchLogger *>(m_pQmPerfFileSwitchLogger.get());
}

// 按配置开/关性能日志文件：任一性能开关开启即打开专用文件并立即落盘，
// 全部关闭则关闭文件。启动时调用一次建立初始状态，主循环按帧调用处理游戏内切换。
void CClient::UpdateQmPerfFileLogger()
{
	const bool Wanted = QmPerfEnabled();
	if(Wanted == m_QmPerfFileLoggerWanted || m_pQmPerfFileSwitch == nullptr)
		return;
	// 打开失败后等待下一次开关变化再尝试，不把失败标记为正在采集。
	m_QmPerfFileLoggerWanted = Wanted;

	if(Wanted)
	{
		char aPerfLogCompletePath[IO_MAX_PATH_LENGTH] = {};
		std::shared_ptr<ILogger> pPrepared;
		const bool Prepared = log_prepare_backend(pPrepared, [&]() -> std::unique_ptr<ILogger> {
			m_pStorage->CreateFolder("dumps", IStorage::TYPE_SAVE);
			m_pStorage->CreateFolder("dumps/QmClient_Perf", IStorage::TYPE_SAVE);
			char aDate[64];
			str_timestamp(aDate, sizeof(aDate));
			char aPerfLogPath[128];
			// 每次开启都新建文件、绝不覆盖旧日志：首次用干净时间戳名，
			// 之后（同一进程内）追加递增序号。
			++m_QmPerfLogReopenCounter;
			if(m_QmPerfLogReopenCounter == 1)
				str_format(aPerfLogPath, sizeof(aPerfLogPath), "dumps/QmClient_Perf/qm_perf_%s.log", aDate);
			else
				str_format(aPerfLogPath, sizeof(aPerfLogPath), "dumps/QmClient_Perf/qm_perf_%s_%d.log", aDate, m_QmPerfLogReopenCounter);

			m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, aPerfLogPath, aPerfLogCompletePath, sizeof(aPerfLogCompletePath));
			IOHANDLE PerfLogfile = m_pStorage->OpenFile(aPerfLogPath, IOFLAG_WRITE, IStorage::TYPE_SAVE);
			if(!PerfLogfile)
			{
				fs_makedir_rec_for(aPerfLogCompletePath);
				PerfLogfile = io_open(aPerfLogCompletePath, IOFLAG_WRITE);
			}
			if(!PerfLogfile)
			{
				char aWorkingDir[IO_MAX_PATH_LENGTH];
				if(fs_getcwd(aWorkingDir, sizeof(aWorkingDir)))
				{
					str_format(aPerfLogCompletePath, sizeof(aPerfLogCompletePath), "%s/%s", aWorkingDir, aPerfLogPath);
					fs_makedir_rec_for(aPerfLogCompletePath);
					PerfLogfile = io_open(aPerfLogCompletePath, IOFLAG_WRITE);
				}
			}
			if(!PerfLogfile)
				return nullptr;
			return log_logger_prefix_file(PerfLogfile, "perf/");
		});
		bool Published = false;
		if(Prepared)
		{
			try
			{
				m_pQmPerfFileSwitch->Set(std::move(pPrepared));
				Published = true;
			}
			catch(...)
			{
			}
		}
		if(!Published)
		{
			log_error("client", "failed to open '%s' for performance logging", aPerfLogCompletePath);
			return;
		}
		m_QmPerfFileLoggerActive = true;
		QmPerfBeginSession();
		m_QmPerfLastFrameEnd = 0;
		m_QmPerfFrameBatch = CQmPerfFrameBatch();
		QmPerfMouse() = {};
		try
		{
			QmPerfLogFields("perf/session", "\"event\":\"session_start\",\"schema\":2,\"sampling\":\"automatic\",\"frame_samples\":\"all\",\"target_fps\":300,\"version\":" + QmPerfJsonString(CLIENT_RELEASE_VERSION) + ",\"revision\":" + QmPerfJsonString(GIT_SHORTREV_HASH != nullptr ? GIT_SHORTREV_HASH : "unknown"), this);
		}
		catch(...)
		{
		}
		m_QmPerfConfigSnapshot.Start(ConfigManager(), this);
		m_QmPerfLastConfigCheck = time_get();
		log_info("client", "writing performance log to '%s'", aPerfLogCompletePath);
	}
	else
	{
		if(m_QmPerfFileLoggerActive)
			FinishQmPerfSession(false);
		log_info("client", "stopped writing performance log");
	}
}

// 关闭采集前的收尾：补齐帧批次、配置增量、被限流丢弃的明细与会话结束标记，
// 再断开文件后端（退出用同步，运行中切走用预先准备的关闭任务）。
void CClient::FinishQmPerfSession(bool Shutdown)
{
	try
	{
		m_QmPerfFrameBatch.Flush(this);
		const auto &Mouse = QmPerfMouse();
		auto LogMouse = [this, &Mouse](const char *pStage, const CQmPerfMouse::CDistribution &Samples) {
			if(Samples.Count() == 0)
				return;
			char aPayload[320];
			str_format(aPayload, sizeof(aPayload),
				"event=mouse_latency stage=%s samples=%" PRIu64 " coalesced=%" PRIu64 " p50_ms=%.2f p95_ms=%.2f p99_ms=%.2f max_ms=%.3f",
				pStage, Samples.Count(), Mouse.m_Coalesced, Samples.PercentileMs(50), Samples.PercentileMs(95), Samples.PercentileMs(99), Samples.MaxMs());
			QmPerfLogPayloadUnchecked("perf/mouse", aPayload, this);
		};
		LogMouse("poll_gap", Mouse.m_PollGap);
		LogMouse("poll_to_read", Mouse.m_PollToRead);
		LogMouse("read_to_cursor", Mouse.m_ReadToCursor);
		LogMouse("read_to_swap", Mouse.m_ReadToSwap);
		m_QmPerfConfigSnapshot.Update(this);
		QmPerfFlushDropped(this);
		QmPerfLogFields("perf/session", std::string("\"event\":\"session_end\",\"reason\":") + QmPerfJsonString(Shutdown ? "shutdown" : "disabled"), this);
	}
	catch(...)
	{
		// 诊断文本失败仍须关闭文件并停止采集。
	}
	if(Shutdown)
		m_pQmPerfFileSwitch->Set(nullptr);
	else
	{
		auto pClose = m_pQmPerfFileSwitch->SetAsync(nullptr);
		if(pClose)
		{
			try
			{
				// 拒绝或异常时 Switch 仍持有关闭任务，退出收尾可继续接管。
				Engine()->TryAddJob(std::move(pClose));
			}
			catch(...)
			{
			}
		}
	}
	m_QmPerfFileLoggerActive = false;
	m_QmPerfLastFrameEnd = 0;
}
