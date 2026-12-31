// 更新检查、下载、验签和退出安装的 CQmUpdateClient 适配层；策略由独立更新模块负责。
#include <base/fs.h>
#include <base/fs_path.h>
#include <base/hash.h>
#include <base/log.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/client/qm_storage_mode.h>
#include <engine/engine.h>
#include <engine/shared/config.h>
#include <engine/shared/localization.h>
#include <engine/shared/qm_storage_layout.h>
#include <engine/storage.h>

#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/components/qmclient/update_client.h>
#include <game/client/components/qmclient/update_package.h>
#include <game/client/components/qmclient/update_version.h>
#include <game/client/gameclient.h>
#include <game/localization.h>
#include <game/version.h>

#if defined(CONF_FAMILY_WINDOWS)
#include <engine/shared/qm_update.h>

#include <windows.h>
#endif

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <memory>

static constexpr int64_t QMCLIENT_UPDATE_RETRY_INTERVAL = 15 * 60;
static constexpr int64_t QMCLIENT_UPDATE_CHECK_INTERVAL = 6 * 60 * 60;
static constexpr EQmClientUpdateBuild QMCLIENT_UPDATE_BUILD = QMCLIENT_CANDIDATE_BUILD      ? EQmClientUpdateBuild::CANDIDATE :
							      QMCLIENT_IS_DEVELOPMENT_BUILD ? EQmClientUpdateBuild::DEVELOPMENT :
											      EQmClientUpdateBuild::STABLE;
#if defined(CONF_FAMILY_WINDOWS)
static constexpr int64_t QMCLIENT_UPDATE_MAX_PACKAGE_SIZE = 5LL * 1024 * 1024 * 1024;
static constexpr const char *QMCLIENT_INFO_URL = "https://api.github.com/repos/wxj881027/QmClient/releases/latest";
static constexpr const char *QMCLIENT_PREVIEW_INFO_URL = "https://api.github.com/repos/wxj881027/QmClient/releases?per_page=100";
static constexpr int64_t QMCLIENT_UPDATE_MAX_MANIFEST_SIZE = 32 * 1024 * 1024;
#endif

// ARM64 只发布安装器附件（QmClient-Setup-arm64.exe），附件名按架构区分；
// x64 继续走 7z / ZIP / Setup 三种通道。
static constexpr bool IsQmClientArmUpdateBuild()
{
#if defined(CONF_FAMILY_WINDOWS) && defined(CONF_ARCH_ARM64)
	return true;
#else
	return false;
#endif
}

void CQmUpdateClient::OnInit()
{
	CleanupStaleUpdateDirectories();
	LoadUpdateMirrorCatalog();
}

void CQmUpdateClient::OnShutdown()
{
	ShutdownUpdateLifecycle();
}

void CQmUpdateClient::OnConsoleInit()
{
	RegisterUpdateCommands();
}

void CQmUpdateClient::OnUpdate()
{
	TickUpdateLifecycle();
}

bool CQmUpdateClient::UsePreviewUpdateChannel() const
{
	// -1 跟随安装包：nightly 与人工候选包默认预览通道，正式包默认正式通道。
	if(g_Config.m_QmUpdatePreviewChannel >= 0)
		return g_Config.m_QmUpdatePreviewChannel != 0;
	return QMCLIENT_UPDATE_BUILD != EQmClientUpdateBuild::STABLE;
}

void CQmUpdateClient::ShutdownUpdateLifecycle()
{
	m_UpdateMirrorCatalog.Abort();
	ResetUpdateTasks();
	RemoveUpdateTempFiles();
}

void CQmUpdateClient::LoadUpdateMirrorCatalog()
{
	m_UpdateMirrorCatalog.LoadCache(*Storage());
	m_UpdateSources.SetRemoteSources(m_UpdateMirrorCatalog.Sources());
}

void CQmUpdateClient::RegisterUpdateCommands()
{
	Console()->Register("qm_update", "?s[action]", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *pUserData) {
		auto *pSelf = static_cast<CQmUpdateClient *>(pUserData);
		const char *pAction = pResult->NumArguments() > 0 ? pResult->GetString(0) : "check";
		if(str_comp(pAction, "cancel") == 0)
			pSelf->CancelQmClientUpdate();
		else if(str_comp(pAction, "status") == 0)
		{
			const char *pState = pSelf->IsUpdateChecking() ? "checking" : pSelf->IsUpdateDownloading() ? "downloading" :
				pSelf->m_UpdateReady ? "ready" : pSelf->m_UpdateCheckFailed ? "failed" : pSelf->m_FetchedQmClientUpdateInfo ? "checked" : "idle";
			log_info("qm-update", "state=%s network_error=%d", pState, pSelf->m_UpdateNetworkError ? 1 : 0);
		}
		else
		{
			pSelf->RequestQmClientUpdateCheckAndUpdate();
			pSelf->GameClient()->m_Menus.SetActive(true);
			pSelf->GameClient()->m_Menus.ShowQmUpdatePopup();
		} }, this, "Update");
}

void CQmUpdateClient::TickUpdateLifecycle()
{
	// 仅在性能日志开启时细分各阶段，用于定位慢更新落在哪一段（常态零开销）。
	const bool PerfEnabled = QmPerfEnabled();
	const int64_t PerfStartNs = PerfEnabled ? time_get_nanoseconds().count() : 0;
	int64_t PerfLastNs = PerfStartNs;
	double StageStartCheckMs = 0.0;
	double StageMirrorCatalogMs = 0.0;
	double StagePollProxyMs = 0.0;
	double StagePollRequestsMs = 0.0;
	double StageFinishDownloadsMs = 0.0;
	double StageMetadataPollMs = 0.0;
	double StageFinishInfoMs = 0.0;
	double StageSuspendDownloadMs = 0.0;
	double StageDownloadPendingMs = 0.0;
	double StageSurveyMs = 0.0;
	double StageShutdownMs = 0.0;
	const auto StageDone = [&](double &OutMs) {
		if(!PerfEnabled)
			return;
		const int64_t NowNs = time_get_nanoseconds().count();
		OutMs = static_cast<double>(NowNs - PerfLastNs) / 1000000.0;
		PerfLastNs = NowNs;
	};
	const auto LogPhases = [&]() {
		if(!PerfEnabled)
			return;
		const double TotalMs = static_cast<double>(time_get_nanoseconds().count() - PerfStartNs) / 1000000.0;
		if(TotalMs < 4.0)
			return;
		const double AccountedMs = StageStartCheckMs + StageMirrorCatalogMs + StagePollProxyMs + StagePollRequestsMs + StageFinishDownloadsMs +
					   StageMetadataPollMs + StageFinishInfoMs + StageSuspendDownloadMs + StageDownloadPendingMs + StageSurveyMs + StageShutdownMs;
		char aPayload[1024];
		str_format(aPayload, sizeof(aPayload),
			"event=qm_update_lifecycle_phase total_ms=%.3f start_check_ms=%.3f mirror_catalog_ms=%.3f poll_proxy_ms=%.3f poll_requests_ms=%.3f finish_downloads_ms=%.3f metadata_poll_ms=%.3f finish_info_ms=%.3f suspend_download_ms=%.3f download_pending_ms=%.3f survey_ms=%.3f shutdown_ms=%.3f other_ms=%.3f",
			TotalMs, StageStartCheckMs, StageMirrorCatalogMs, StagePollProxyMs, StagePollRequestsMs, StageFinishDownloadsMs,
			StageMetadataPollMs, StageFinishInfoMs, StageSuspendDownloadMs, StageDownloadPendingMs, StageSurveyMs, StageShutdownMs, std::max(0.0, TotalMs - AccountedMs));
		QmPerfLogPayload("perf/gameclient", aPayload, Client());
	};

	StartUpdateCheckIfDue();
	StageDone(StageStartCheckMs);

	if(m_UpdateMirrorCatalog.Poll(*Storage()))
	{
		m_UpdateSources.SetRemoteSources(m_UpdateMirrorCatalog.Sources());
	}
	StageDone(StageMirrorCatalogMs);

	PollUpdateProxyRequests();
	StageDone(StagePollProxyMs);
	PollUpdateRequests();
	StageDone(StagePollRequestsMs);
	// 下载线程可能已经完成全部附件但还没合并/验签；必须先在主线程完成收尾，
	// 否则用户恰在此时离开离线菜单会把完整安装包当作未完成下载清理掉。
	if(m_UpdateDownloadTasks.AllDone() && !m_UpdateReady && !m_UpdateCheckFailed)
		FinishUpdateDownloads();
	StageDone(StageFinishDownloadsMs);

	// 对局/编辑器/连接中不做更新下载，避免带宽与磁盘抢占造成卡顿；回到离线菜单后继续。
	if(IsUpdateDownloading() && !CanDownloadQmClientUpdateNow())
		SuspendUpdateDownload();
	StageDone(StageSuspendDownloadMs);

	// 更新元数据响应在主线程解析（预览通道一次可达数百 KB，解析约 10–20ms）。
	// 对局中不消费响应，等回到离线菜单再处理，避免给游戏内制造单帧卡顿。
	const bool InActiveGameplay = Client()->State() == IClient::STATE_ONLINE && !GameClient()->m_Menus.IsActive();
	if(m_pQmClientUpdateInfoTask && !InActiveGameplay)
	{
		const auto State = m_UpdateMetadataRequest.Poll(time_get() / static_cast<double>(time_freq()));
		m_pQmClientUpdateInfoTask = m_UpdateMetadataRequest.Request();
		StageDone(StageMetadataPollMs);
		if(State == qm_update::CUpdateRequest::EState::SUCCEEDED)
		{
			str_copy(g_Config.m_QmUpdateRecentSource, m_UpdateSources.Recent().c_str());
			FinishQmClientUpdateInfo();
			ResetQmClientUpdateInfoTask();
			m_UpdateDownloadAfterCheck = false;
		}
		else if(State == qm_update::CUpdateRequest::EState::FAILED)
		{
			const bool LocalError = m_UpdateMetadataRequest.LocalError();
			FailUpdateMetadataCheck(Localizable("Failed to check for updates"), !LocalError && !m_UpdateMetadataRequest.RejectedContent());
			try
			{
				log_error("qm-update", "%s", LocalError ? "Metadata check failed locally" : "All approved metadata sources failed");
			}
			catch(...)
			{
				// 状态和重试已经完成，诊断异常不重新启动本次检查。
			}
		}
		StageDone(StageFinishInfoMs);
	}

	if(m_UpdateDownloadPending && !IsUpdateChecking() && !IsUpdateDownloading() && !m_UpdateReady && !m_UpdateCheckFailed && CanDownloadQmClientUpdateNow() &&
		(!m_UpdateMirrorCatalog.Pending() || m_UpdateMirrorCatalog.HasSources()))
	{
		if(m_UpdateBackgroundDownload && g_Config.m_QmUpdateAutoDownload == 0)
			m_UpdateDownloadPending = false;
		else
		{
			m_UpdateDownloadPending = false;
			log_info("qm-update", "Starting deferred update download in idle menu");
			StartUpdateSourceSurvey();
		}
	}
	StageDone(StageDownloadPendingMs);
	if(m_UpdateSurvey.Running() && m_UpdateSurvey.Poll(m_UpdateSources, time_get() / static_cast<double>(time_freq())))
	{
		if(m_UpdateSurvey.LocalError())
			FailUpdateDownloadPreparation();
		else
			StartUpdateDownload();
	}
	StageDone(StageSurveyMs);
	if(m_UpdateReady && g_Config.m_QmUpdateAutoRestart && !m_UpdateShutdownRequested && !m_UpdateInstallerStarted && CanAutoRestartForUpdate())
	{
		m_UpdateShutdownRequested = true;
		m_UpdateAutoRestartRequested = true;
	}
	if(m_UpdateShutdownRequested && !IsUpdateChecking() && !IsUpdateDownloading() && !m_UpdateReady && !m_UpdateCheckFailed)
	{
		m_UpdateShutdownRequested = false;
		m_UpdateAutoRestartRequested = false;
		m_UpdateInstallOnExitRequested = false;
		Client()->Quit();
	}

	if(m_UpdateShutdownRequested && (m_UpdateReady || m_UpdateCheckFailed) &&
		(!m_UpdateCheckFailed || m_UpdateFailureExitAt == 0 || time_get() >= m_UpdateFailureExitAt))
	{
		if(m_UpdateReady && !m_UpdateInstallerStarted)
		{
			if(!LaunchUpdateInstaller())
			{
				m_UpdateReady = false;
				m_UpdateCheckFailed = true;
				m_UpdateFailureExitAt = time_get() + 2 * time_freq();
				RemoveUpdateTempFiles();
				m_UpdatePopupRequested = true;
				log_error("qm-update", "Failed to launch the update installer");
				// 自动重启只是便捷入口，安装器启动失败时撤销退出，避免客户端直接关掉却没更新。
				if(m_UpdateAutoRestartRequested)
				{
					m_UpdateShutdownRequested = false;
					m_UpdateAutoRestartRequested = false;
					m_UpdateInstallOnExitRequested = false;
					m_UpdateFailureExitAt = 0;
					StageDone(StageShutdownMs);
					LogPhases();
					return;
				}
			}
		}
		if((!m_UpdateReady || m_UpdateInstallerStarted || m_UpdateCheckFailed) &&
			(!m_UpdateCheckFailed || m_UpdateFailureExitAt == 0 || time_get() >= m_UpdateFailureExitAt))
		{
			m_UpdateShutdownRequested = false;
			m_UpdateAutoRestartRequested = false;
			m_UpdateInstallOnExitRequested = false;
			Client()->Quit();
		}
	}
	StageDone(StageShutdownMs);
	LogPhases();
}

void CQmUpdateClient::RequestQmClientUpdateCheckAndUpdate()
{
	RequestQmClientUpdateCheck(true);
}

bool CQmUpdateClient::CanDownloadQmClientUpdate() const
{
	return m_FetchedQmClientUpdateInfo && m_UpdateRelease.m_NewVersion && (m_UpdateRelease.m_PackageAvailable || m_UpdateUseSetup);
}

bool CQmUpdateClient::CanDownloadQmClientUpdateNow() const
{
	return CanRunQmClientUpdateDownload(Client()->State() == IClient::STATE_OFFLINE, GameClient()->m_Menus.IsActive());
}

void CQmUpdateClient::SuspendUpdateDownload()
{
	if(!IsUpdateDownloading())
		return;
	// 已完成的附件无法跨源/跨会话续传；这里只保留下载意图，回到菜单后重新走源探测。
	m_UpdateDownloadPending = true;
	m_UpdateSurvey.Cancel();
	ResetUpdateDownloadTasks();
	m_UpdateDownloadAttempt.Cancel();
	RemoveUpdateTempFiles();
	m_UpdateSpeedTracker.Reset();
	m_UpdateDownloadDirect = false;
	log_info("qm-update", "Update download suspended outside idle menu; it will resume later");
}

EQmClientUpdateStatus CQmUpdateClient::QmClientUpdateStatus() const
{
	const auto &PackageTask = m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::PACKAGE);
	return ResolveQmClientUpdateStatus(IsUpdateChecking(), IsUpdateDownloading(), PackageTask != nullptr,
		PackageTask && PackageTask->State() == EHttpState::DONE,
		m_UpdateReady, m_UpdateInstallerStarted, m_UpdateCheckFailed, m_FetchedQmClientUpdateInfo, m_UpdateRelease.m_NewVersion);
}

const char *CQmUpdateClient::QmClientUpdateStatusText() const
{
	switch(QmClientUpdateStatus())
	{
	case EQmClientUpdateStatus::CHECKING: return Localize("Checking for updates...");
	case EQmClientUpdateStatus::SELECTING_SOURCE: return Localize("Selecting download source...");
	case EQmClientUpdateStatus::DOWNLOADING: return Localize("Downloading update...");
	case EQmClientUpdateStatus::VERIFYING: return Localize("Verifying downloaded update...");
	case EQmClientUpdateStatus::READY: return Localize("Update ready to install");
	case EQmClientUpdateStatus::INSTALLING: return Localize("Installing update. Please wait...");
	case EQmClientUpdateStatus::FAILED: return Localize("Update failed. Please try again");
	case EQmClientUpdateStatus::AVAILABLE: return Localize("New version available");
	case EQmClientUpdateStatus::CURRENT: return Localize("You are already on the latest version");
	case EQmClientUpdateStatus::IDLE: return Localize("Check for updates");
	}
	return Localize("Check for updates");
}

void CQmUpdateClient::RequestQmClientUpdateDownload()
{
	if(IsUpdateChecking() || IsUpdateDownloading() || m_UpdateReady || m_UpdateInstallerStarted || !CanDownloadQmClientUpdate())
		return;
	m_UpdateCheckFailed = false;
	m_UpdateNetworkError = false;
	m_aUpdateError[0] = '\0';
	m_UpdateBackgroundDownload = false;
	m_UpdateDownloadPending = false;
	StartUpdateSourceSurvey();
}

void CQmUpdateClient::RequestQmClientUpdateCheck(const bool UpdateAfterCheck)
{
	if(IsUpdateChecking())
	{
		m_UpdateDownloadAfterCheck = m_UpdateDownloadAfterCheck || UpdateAfterCheck;
		return;
	}
	if(IsUpdateDownloading() || m_UpdateReady || m_UpdateInstallerStarted)
		return;

	m_UpdateDownloadAfterCheck = UpdateAfterCheck;
	m_FetchedQmClientUpdateInfo = false;
	m_UpdateCheckFailed = false;
	FetchQmClientUpdateInfo();
}

void CQmUpdateClient::StartUpdateSourceSurvey()
try
{
#if defined(CONF_FAMILY_WINDOWS)
	if(!CanDownloadQmClientUpdateNow())
	{
		m_UpdateDownloadPending = true;
		log_info("qm-update", "Update download deferred until the client is idle in menus");
		return;
	}
	char aSetupMarker[IO_MAX_PATH_LENGTH];
	Storage()->GetBinaryPath("QmClient-Setup.ini", aSetupMarker, sizeof(aSetupMarker));
	const bool SetupInstalled = fs_is_file(aSetupMarker);
	m_UpdateUseSetup = UseQmClientSetupUpdate(SetupInstalled, m_UpdateRelease, IsQmClientPortableBuild(), IsQmClientArmUpdateBuild());
	if(!CanDownloadQmClientRelease(m_UpdateRelease, SetupInstalled, IsQmClientPortableBuild(), IsQmClientArmUpdateBuild()))
	{
		FailUpdateDownloadPreparation();
		return;
	}
	const char *pSignatureUrl = m_UpdateUseSetup ? m_UpdateRelease.m_aSetupSignatureUrl : m_UpdateRelease.m_aPackageSignatureUrl;
	const double Now = time_get() / static_cast<double>(time_freq());
	m_UpdateMirrorCatalog.FetchIfDue(*Http(), Now, [this](const std::shared_ptr<IHttpRequest> &pRequest) { RunUpdateHttp(pRequest); });
	if(m_UpdateMirrorCatalog.Pending() && !m_UpdateMirrorCatalog.HasSources())
	{
		m_UpdateDownloadPending = true;
		return;
	}
	const auto StartRequest = [this](const std::string &Url, bool Direct, bool Sample) -> std::shared_ptr<IHttpRequest> {
		std::shared_ptr<IHttpRequest> pRequest = HttpGet(Url.c_str());
		try
		{
			pRequest->Timeout(Sample ? CTimeout{5000, 8000, 1, 5} : CTimeout{5000, 10000, 1, 10});
			pRequest->MaxResponseSize(Sample ? QMCLIENT_UPDATE_MAX_PACKAGE_SIZE : 64);
			if(Sample)
				pRequest->ResponseSample(qm_update::CSourceSurvey::SAMPLE_BYTES);
			pRequest->LogProgress(HTTPLOG::FAILURE);
			if(Direct)
			{
				pRequest->Proxy("");
				Http()->Run(pRequest);
			}
			else
				RunUpdateHttp(pRequest);
		}
		catch(...)
		{
			// 尚未返回给探测 owner；配置或启动失败时取消可能已入队的请求。
			pRequest->Abort();
			throw;
		}
		return pRequest;
	};
	const char *pPackageUrl = m_UpdateUseSetup ? m_UpdateRelease.m_aSetupUrl : m_UpdateRelease.m_aPackageUrl;
	m_UpdateSources.SetMode(g_Config.m_QmUpdateSourceMode);
	m_UpdateSurvey.Begin(m_UpdateSources.Candidates(pSignatureUrl, qm_update::RELEASE, Now), pSignatureUrl, Now, [StartRequest](const std::string &Url) { return StartRequest(Url, false, false); }, [StartRequest](const std::string &Url) { return StartRequest(Url, true, false); }, pPackageUrl, [StartRequest](const std::string &Url, bool Direct) { return StartRequest(Url, Direct, true); });
	if(m_UpdateSurvey.LocalError())
		FailUpdateDownloadPreparation();
	else if(!m_UpdateSurvey.Running())
		StartUpdateDownload();
#endif
}
catch(...)
{
	// 覆盖进入 Begin 前的候选快照和回调/字符串参数准备。
	m_UpdateSurvey.Cancel();
	FailUpdateDownloadPreparation();
}

#if defined(CONF_FAMILY_WINDOWS)
static bool UpdateAssetDirectoryInUse(const std::filesystem::path &Directory)
{
	// 只清理本模块生成的 update-<pid>-<session>；异常目录留给人工处理。
	const std::wstring Name = Directory.filename().wstring();
	if(Name.rfind(L"update-", 0) != 0)
		return true;
	const wchar_t *pStart = Name.c_str() + 7;
	wchar_t *pEnd = nullptr;
	const unsigned long PidValue = wcstoul(pStart, &pEnd, 10);
	if(pEnd == pStart || *pEnd != L'-' || PidValue == 0 || PidValue > std::numeric_limits<uint32_t>::max())
		return true;
	if(PidValue == static_cast<unsigned long>(pid()))
		return true;
	const HANDLE Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(PidValue));
	if(!Process)
		return GetLastError() == ERROR_ACCESS_DENIED;
	DWORD ExitCode = 0;
	const bool Alive = GetExitCodeProcess(Process, &ExitCode) && ExitCode == STILL_ACTIVE;
	CloseHandle(Process);
	return Alive;
}

static void CleanupStaleUpdateAssetDirectories(IStorage &Storage)
{
	char aRoot[IO_MAX_PATH_LENGTH];
	Storage.GetCompletePath(IStorage::TYPE_SAVE, qm_storage::RUNTIME_UPDATES_DIR, aRoot, sizeof(aRoot));
	if(aRoot[0] == '\0')
		return;
	std::error_code Error;
	for(std::filesystem::directory_iterator It(fs_path_from_utf8(aRoot), Error), End; !Error && It != End; It.increment(Error))
	{
		std::error_code StatusError;
		if(!It->is_directory(StatusError) || StatusError)
			continue;
		if(UpdateAssetDirectoryInUse(It->path()))
			continue;
		std::error_code RemoveError;
		std::filesystem::remove_all(It->path(), RemoveError);
	}
}

static bool CreateUpdateAssetDirectory(IStorage &Storage, uint64_t &Session, char (&aDirectory)[IO_MAX_PATH_LENGTH])
{
	if(!qm_storage::EnsureFolder(&Storage, qm_storage::RUNTIME_UPDATES_DIR))
		return false;
	CleanupStaleUpdateAssetDirectories(Storage);

	char aRoot[IO_MAX_PATH_LENGTH];
	Storage.GetCompletePath(IStorage::TYPE_SAVE, qm_storage::RUNTIME_UPDATES_DIR, aRoot, sizeof(aRoot));
	const auto Root = fs_path_from_utf8(aRoot);
	// PID 可能被新客户端复用。只接管本次新建的目录，避开仍归旧安装会话的附件。
	constexpr int MAX_ATTEMPTS = 16;
	for(int Attempt = 0; Attempt < MAX_ATTEMPTS; ++Attempt)
	{
		char aName[64];
		str_format(aName, sizeof(aName), "update-%d-%llu", pid(), static_cast<unsigned long long>(++Session));
		if(str_length(aRoot) + 1 + str_length(aName) >= IO_MAX_PATH_LENGTH)
			return false;
		std::error_code Error;
		if(std::filesystem::create_directory(Root / aName, Error))
		{
			str_format(aDirectory, sizeof(aDirectory), "%s/%s", qm_storage::RUNTIME_UPDATES_DIR, aName);
			return true;
		}
		if(Error && Error != std::errc::file_exists)
			return false;
	}
	return false;
}
#endif

void CQmUpdateClient::CleanupStaleUpdateDirectories()
{
#if defined(CONF_FAMILY_WINDOWS)
	CleanupStaleUpdateAssetDirectories(*Storage());
#endif
}

void CQmUpdateClient::StartUpdateDownload(bool NextSource)
try
{
#if !defined(CONF_FAMILY_WINDOWS)
	return;
#else
	if(!m_UpdateDownloadTasks.CanStart(m_UpdateSurvey.Running(), NextSource))
		return;

	const auto Fail = [this](const char *pMessage, bool NetworkError = false) {
		FailUpdateDownloadPreparation();
		m_UpdateNetworkError = NetworkError;
		str_copy(m_aUpdateError, pMessage);
	};
	if(!NextSource)
	{
		m_UpdateDownloadDirect = false;
		m_UpdateDownloadAttempt.Begin(m_UpdateSurvey.Candidates());
	}
	if(!m_UpdateDownloadAttempt.Current())
	{
		Fail(Localizable("Update sources are temporarily unavailable"), true);
		return;
	}
	if(!NextSource)
		m_UpdateDownloadDirect = m_UpdateSurvey.Direct(*m_UpdateDownloadAttempt.Current());
	m_UpdateSwitchForSpeed = false;
	m_UpdateSpeedMonitor.Begin(time_get() / static_cast<double>(time_freq()));
	m_UpdateSpeedTracker.Reset();
	ResetUpdateDownloadTasks();
	RemoveUpdateTempFiles();
	m_UpdateReady = false;
	m_UpdateCheckFailed = false;
	m_UpdateFailureNoticeShown = false;
	m_UpdateFailureExitAt = 0;
	// 下载和换源沿用探测选定的附件类型，每次换源使用独立目录。
	if(!CreateUpdateAssetDirectory(*Storage(), m_UpdateDownloadSession, m_aUpdateAssetDirectory))
	{
		Fail(Localizable("Failed to create the update working directory"));
		return;
	}
	const auto TempPath = [&](char *pDestination, size_t Size, const char *pUrl) {
		const char *pName = str_rchr(pUrl, '/');
		str_format(pDestination, Size, "%s/%s.%d.tmp", m_aUpdateAssetDirectory, pName ? pName + 1 : "invalid", pid());
	};
	if(m_UpdateUseSetup)
	{
		// 更新器参数校验按规范临时名匹配；ARM64 Setup 也必须使用同一组签名/清单文件名。
		TempPath(m_aUpdatePackageTmp, sizeof(m_aUpdatePackageTmp), m_UpdateRelease.m_aSetupUrl);
		str_format(m_aUpdatePackageSignatureTmp, sizeof(m_aUpdatePackageSignatureTmp), "%s/QmClient-Setup.exe.sig.%d.tmp", m_aUpdateAssetDirectory, pid());
		str_format(m_aUpdateManifestTmp, sizeof(m_aUpdateManifestTmp), "%s/QmClient-windows-setup-update.json.%d.tmp", m_aUpdateAssetDirectory, pid());
		str_format(m_aUpdateManifestSignatureTmp, sizeof(m_aUpdateManifestSignatureTmp), "%s/QmClient-windows-setup-update.json.sig.%d.tmp", m_aUpdateAssetDirectory, pid());
	}
	else
	{
		TempPath(m_aUpdatePackageTmp, sizeof(m_aUpdatePackageTmp), m_UpdateRelease.m_aPackageUrl);
		TempPath(m_aUpdatePackageSignatureTmp, sizeof(m_aUpdatePackageSignatureTmp), m_UpdateRelease.m_aPackageSignatureUrl);
		TempPath(m_aUpdateManifestTmp, sizeof(m_aUpdateManifestTmp), m_UpdateRelease.m_aManifestUrl);
		TempPath(m_aUpdateManifestSignatureTmp, sizeof(m_aUpdateManifestSignatureTmp), m_UpdateRelease.m_aManifestSignatureUrl);
	}

	for(int Index = 0; Index < 4; ++Index)
		m_UpdateDeadlines[Index].Begin(time_get() / static_cast<double>(time_freq()));
	const char *apUrls[] = {
		m_UpdateUseSetup ? m_UpdateRelease.m_aSetupUrl : m_UpdateRelease.m_aPackageUrl,
		m_UpdateUseSetup ? m_UpdateRelease.m_aSetupSignatureUrl : m_UpdateRelease.m_aPackageSignatureUrl,
		m_UpdateUseSetup ? m_UpdateRelease.m_aSetupManifestUrl : m_UpdateRelease.m_aManifestUrl,
		m_UpdateUseSetup ? m_UpdateRelease.m_aSetupManifestSignatureUrl : m_UpdateRelease.m_aManifestSignatureUrl,
	};
	const char *apPaths[] = {m_aUpdatePackageTmp, m_aUpdatePackageSignatureTmp, m_aUpdateManifestTmp, m_aUpdateManifestSignatureTmp};
	const int64_t aMaxSizes[] = {QMCLIENT_UPDATE_MAX_PACKAGE_SIZE, 64, QMCLIENT_UPDATE_MAX_MANIFEST_SIZE, 64};
	// 官方源保留 8 段并发；镜像源回到 4 段，避免镜像限流或整包回退拖慢下载。
	const int PackageSegments = m_UpdateDownloadAttempt.Current()->m_Prefix.empty() ? qm_update::QMCLIENT_MAX_PACKAGE_SEGMENTS : qm_update::QMCLIENT_MIRROR_MAX_PACKAGE_SEGMENTS;
	if(!m_UpdateDownloadTasks.TryStart([&](qm_update::CDownloadTasks::EFile File, std::shared_ptr<IHttpRequest> &pTask, std::shared_ptr<qm_update::CPackageFileCleanup> &pCleanup) {
		   const std::string Url = qm_update::SourceUrl(*m_UpdateDownloadAttempt.Current(), apUrls[File]);
		   if(Url.empty())
			   return;
		   if(File == qm_update::CDownloadTasks::PACKAGE)
		   {
			   m_pUpdatePackageDownload = std::make_shared<qm_update::CPackageDownload>(Url, Storage(), m_aUpdatePackageTmp, QMCLIENT_UPDATE_MAX_PACKAGE_SIZE, [this](const std::shared_ptr<IHttpRequest> &Request) {
				   if(m_UpdateDownloadDirect)
				   {
					   Request->Proxy("");
					   Http()->Run(Request);
				   }
				   else
					   RunUpdateHttp(Request); }, [this](std::shared_ptr<IJob> Job) { return Engine()->TryAddJob(std::move(Job)); }, [](const std::string &Address) -> std::shared_ptr<IHttpRequest> { return HttpGet(Address.c_str()); }, PackageSegments);
			   pTask = m_pUpdatePackageDownload;
			   return;
		   }
		   pTask = HttpGet(Url.c_str());
		   if(!pTask)
			   return;
		   pTask->Timeout(CTimeout{5000, 0, 1, 20});
		   pTask->MaxResponseSize(aMaxSizes[File]);
		   pTask->SkipByFileTime(false);
		   pTask->LogProgress(HTTPLOG::FAILURE);
		   pTask->WriteToFile(Storage(), apPaths[File], IStorage::TYPE_SAVE);
		   char aAbsolute[IO_MAX_PATH_LENGTH];
		   Storage()->GetCompletePath(IStorage::TYPE_SAVE, apPaths[File], aAbsolute, sizeof(aAbsolute));
		   pCleanup = std::make_shared<qm_update::CPackageFileCleanup>(aAbsolute);
		   pTask->SetProgressCallback(pCleanup);
		   if(m_UpdateDownloadDirect)
		   {
			   pTask->Proxy("");
			   Http()->Run(pTask);
		   }
		   else
			   RunUpdateHttp(pTask);
	   }))
		FailUpdateDownloadPreparation();
#endif
}
catch(...)
{
	FailUpdateDownloadPreparation();
}

void CQmUpdateClient::FailUpdateDownloadPreparation() noexcept
{
	// 先完成可见失败状态；清理分配失败不能重新逃到调用它的主循环或输入命令。
	m_UpdateReady = false;
	m_UpdateCheckFailed = true;
	m_UpdateNetworkError = false;
	m_UpdateFailureNoticeShown = false;
	m_UpdatePopupRequested = true;
	m_UpdateDownloadAfterCheck = false;
	m_UpdateDownloadPending = false;
	m_UpdateBackgroundDownload = false;
	const int64_t Now = time_get();
	m_UpdateNextCheck = Now + time_freq() * QMCLIENT_UPDATE_RETRY_INTERVAL;
	m_UpdateFailureExitAt = m_UpdateShutdownRequested ? Now + 2 * time_freq() : 0;
	str_copy(m_aUpdateError, "Failed to prepare or assemble the downloaded update package");
	m_UpdateDownloadTasks.Reset(true);
	m_pUpdatePackageDownload.reset();
	RemoveUpdateTempFiles();
}

void CQmUpdateClient::ResetUpdateDownloadTasks()
{
	m_UpdateDownloadTasks.Reset();
	m_pUpdatePackageDownload.reset();
	m_UpdateSpeedTracker.Reset();
}

void CQmUpdateClient::RemoveUpdateTempFiles()
{
	if(m_UpdateInstallerStarted)
		return;

	const auto Remove = [this](char *pPath, int Type) {
		if(pPath[0] == '\0')
			return;
		try
		{
			if(Storage()->RemoveFile(pPath, Type))
				pPath[0] = '\0';
		}
		catch(...)
		{
			// 保留此路径供后续重试，继续回收其余附件。
		}
	};
	Remove(m_aUpdatePackageTmp, IStorage::TYPE_SAVE);
	Remove(m_aUpdatePackageSignatureTmp, IStorage::TYPE_SAVE);
	Remove(m_aUpdateManifestTmp, IStorage::TYPE_SAVE);
	Remove(m_aUpdateManifestSignatureTmp, IStorage::TYPE_SAVE);
	Remove(m_aUpdateInstallerTmp, IStorage::TYPE_ABSOLUTE);
	if(m_aUpdateAssetDirectory[0] == '\0')
		return;

	try
	{
		char aAbsolute[IO_MAX_PATH_LENGTH] = "";
		Storage()->GetCompletePath(IStorage::TYPE_SAVE, m_aUpdateAssetDirectory, aAbsolute, sizeof(aAbsolute));
		if(aAbsolute[0] != '\0')
		{
			const auto Directory = fs_path_from_utf8(aAbsolute);
			std::error_code Error;
			std::filesystem::remove_all(Directory, Error);
			std::error_code ExistsError;
			const bool Exists = std::filesystem::exists(Directory, ExistsError);
			if(!Error || (!ExistsError && !Exists))
			{
				m_aUpdateAssetDirectory[0] = '\0';
				m_aUpdatePackageTmp[0] = '\0';
				m_aUpdatePackageSignatureTmp[0] = '\0';
				m_aUpdateManifestTmp[0] = '\0';
				m_aUpdateManifestSignatureTmp[0] = '\0';
				m_aUpdateInstallerTmp[0] = '\0';
			}
		}
	}
	catch(...)
	{
		// 目录转换或清理也可能抛出异常。保留路径供下次清理，避免中断更新失败提示。
	}
}

void CQmUpdateClient::ResetUpdateTasks()
{
	for(auto &Pending : m_vUpdateProxyRequests)
		Pending.m_pRequest->Abort();
	m_vUpdateProxyRequests.clear();
	m_vResolvedUpdateProxies.clear();
	m_UpdateSurvey.Cancel();
	m_UpdateDownloadPending = false;
	m_UpdateBackgroundDownload = false;
	m_UpdateAutoRestartRequested = false;
	m_UpdateInstallOnExitRequested = false;
	ResetQmClientUpdateInfoTask();
	ResetUpdateDownloadTasks();
}

void CQmUpdateClient::ResetQmClientUpdateInfoTask() noexcept
{
	auto Request = std::move(m_pQmClientUpdateInfoTask);
	m_UpdateMetadataPrevalidated = {};
	m_UpdateMetadataRequest.Cancel();
	try
	{
		if(Request && !Request->Done() && !Request->IsAbortRequested())
			Request->Abort();
	}
	catch(...)
	{
		// 当前检查已解除引用，单个请求取消失败不阻止后续恢复或退出。
	}
}

void CQmUpdateClient::FailUpdateMetadataCheck(const char *pMessage, bool NetworkError) noexcept
{
	m_UpdateCheckFailed = true;
	m_UpdateNetworkError = NetworkError;
	m_FetchedQmClientUpdateInfo = false;
	m_UpdateDownloadAfterCheck = false;
	m_UpdateDownloadPending = false;
	str_copy(m_aUpdateError, pMessage);
	const int64_t Now = time_get();
	m_UpdateNextCheck = Now + time_freq() * QMCLIENT_UPDATE_RETRY_INTERVAL;
	m_UpdateFailureExitAt = m_UpdateShutdownRequested ? Now + 2 * time_freq() : 0;
	ResetQmClientUpdateInfoTask();
}

std::shared_ptr<IHttpRequest> CQmUpdateClient::CreateUpdateInfoRequest(const std::string &Url, bool Direct)
{
	log_info("qm-update", "Checking approved metadata source: %s%s", Url.c_str(), Direct ? " (direct fallback)" : "");
	std::shared_ptr<IHttpRequest> Request = HttpGet(Url.c_str());
	try
	{
		Request->Timeout(CTimeout{5000, 30000, 1, 10});
		Request->MaxResponseSize(4 * 1024 * 1024);
		Request->LogProgress(HTTPLOG::FAILURE);
		if(Direct)
		{
			Request->Proxy("");
			Http()->Run(Request);
		}
		else
			RunUpdateHttp(Request);
	}
	catch(...)
	{
		// 工厂尚未返回，状态机还没有接管；取消可能已经移交 HTTP/代理队列的请求。
		Request->Abort();
		throw;
	}
	return Request;
}

void CQmUpdateClient::FetchQmClientUpdateInfo()
try
{
	m_QmClientUpdateCheckAttempted = true;
#if !defined(CONF_FAMILY_WINDOWS) || (!defined(CONF_ARCH_AMD64) && !defined(CONF_ARCH_ARM64))
	FailUpdateMetadataCheck(Localizable("Automatic updates require Windows x64"), false);
	return;
#else
	if(m_pQmClientUpdateInfoTask && !m_pQmClientUpdateInfoTask->Done())
		return;
	m_FetchedQmClientUpdateInfo = false;
	m_UpdateCheckFailed = false;
	m_UpdateFailureNoticeShown = false;
	m_UpdateFailureExitAt = 0;
	m_aUpdateError[0] = '\0';
	m_UpdateNextCheck = time_get() + time_freq() * QMCLIENT_UPDATE_CHECK_INTERVAL;
	m_UpdateRelease = {};
	m_UpdateMetadataPrevalidated = {};
	m_UpdateSources.SetRecent(g_Config.m_QmUpdateRecentSource);
	m_UpdateSources.SetMode(g_Config.m_QmUpdateSourceMode);
	m_UpdateMirrorCatalog.FetchIfDue(*Http(), time_get() / static_cast<double>(time_freq()), [this](const std::shared_ptr<IHttpRequest> &pRequest) { RunUpdateHttp(pRequest); });
	const bool PreviewChannel = UsePreviewUpdateChannel();
	const bool ArmUpdateBuild = IsQmClientArmUpdateBuild();
	m_UpdateMetadataRequest.Begin(m_UpdateSources, PreviewChannel ? QMCLIENT_PREVIEW_INFO_URL : QMCLIENT_INFO_URL, qm_update::API, time_get() / static_cast<double>(time_freq()), [this](const std::string &Url) -> std::shared_ptr<IHttpRequest> { return CreateUpdateInfoRequest(Url); }, [this, PreviewChannel, ArmUpdateBuild](const IHttpRequest &Request) {
			unsigned char *pResult = nullptr;
			size_t Size = 0;
			Request.Result(&pResult, &Size);
			SQmClientUpdateRelease Release;
			char aError[256];
			if(!ParseQmClientReleaseInfo(reinterpret_cast<const char *>(pResult), Size, QMCLIENT_VERSION, Release, aError, sizeof(aError), PreviewChannel, IsQmClientPortableBuild(), ArmUpdateBuild, QMCLIENT_UPDATE_BUILD))
				return false;
			m_UpdateMetadataPrevalidated = Release;
			return true; }, [this](const std::string &Url) { return CreateUpdateInfoRequest(Url, true); });
	m_pQmClientUpdateInfoTask = m_UpdateMetadataRequest.Request();
	if(m_UpdateMetadataRequest.State() == qm_update::CUpdateRequest::EState::FAILED || !m_pQmClientUpdateInfoTask)
	{
		const bool LocalError = m_UpdateMetadataRequest.LocalError();
		FailUpdateMetadataCheck(LocalError ? Localizable("Failed to check for updates") : Localizable("Update sources are temporarily unavailable"), !LocalError);
	}
#endif
}
catch(...)
{
	// 包含 Begin 的字符串/回调参数准备以及源注册表设置，不能只依赖状态机内部捕获。
	FailUpdateMetadataCheck("Failed to check for updates", false);
}

void CQmUpdateClient::CancelQmClientUpdate()
{
	if(m_UpdateInstallerStarted)
		return;
	log_info("qm-update", "Update cancelled");
	m_UpdateMetadataRequest.Cancel();
	m_UpdateDownloadAttempt.Cancel();
	ResetUpdateTasks();
	RemoveUpdateTempFiles();
	m_UpdateDownloadPending = false;
	m_UpdateDownloadAfterCheck = false;
	m_UpdateReady = false;
	m_UpdatePopupRequested = false;
	m_UpdateShutdownRequested = false;
	m_UpdateNextCheck = time_get() + time_freq() * QMCLIENT_UPDATE_CHECK_INTERVAL;
}

void CQmUpdateClient::RunUpdateHttp(const std::shared_ptr<IHttpRequest> &pRequest)
{
	const std::string Url = pRequest->Url();
	// 镜像固定直连，显式空代理同时屏蔽 curl 的环境代理和系统代理。
	if(!g_Config.m_QmUpdateUseProxy || !qm_update::UpdateUsesSystemProxy(Url))
	{
		pRequest->Proxy("");
		Http()->Run(pRequest);
		return;
	}
	if(g_Config.m_QmUpdateProxy[0] != '\0')
	{
		const std::string Proxy = qm_update::SelectSystemProxy(g_Config.m_QmUpdateProxy);
		if(!Proxy.empty())
		{
			pRequest->Proxy(Proxy.c_str());
			Http()->Run(pRequest);
			return;
		}
	}
#if defined(CONF_FAMILY_WINDOWS)
	if(!qm_update::HasEnvironmentProxy())
	{
		const double Now = time_get() / static_cast<double>(time_freq());
		// 同一 URL 的更新包探测与全部分段共享一次系统代理解析，避免 8 段并发产生 8 个 WinHTTP 查询。
		for(const auto &Resolved : m_vResolvedUpdateProxies)
		{
			if(Resolved.m_Url == Url && Now - Resolved.m_ResolvedAt < 60.0)
			{
				RunProxyResolvedUpdateRequest(pRequest, Resolved.m_Proxy.c_str(), Now);
				return;
			}
		}
		std::shared_ptr<qm_update::CSystemProxyJob> pJob;
		for(const auto &Pending : m_vUpdateProxyRequests)
		{
			if(Pending.m_Url == Url && !Pending.m_pJob->Finished())
			{
				pJob = Pending.m_pJob;
				break;
			}
		}
		if(!pJob)
		{
			pJob = std::make_shared<qm_update::CSystemProxyJob>(Url);
			Engine()->AddJob(pJob);
		}
		m_vUpdateProxyRequests.push_back({pJob, pRequest, Now, Url});
		return;
	}
#endif
	Http()->Run(pRequest);
}

void CQmUpdateClient::RunProxyResolvedUpdateRequest(const std::shared_ptr<IHttpRequest> &pRequest, const char *pProxy, double Now)
{
	pRequest->Proxy(pProxy != nullptr ? pProxy : "");
	m_UpdateSurvey.BeginTransfer(pRequest, Now);
	if(pRequest == m_UpdateMetadataRequest.Request())
		m_UpdateMetadataRequest.BeginTransfer(Now);
	const std::shared_ptr<IHttpRequest> apTasks[] = {m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::PACKAGE), m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::PACKAGE_SIGNATURE), m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::MANIFEST), m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::MANIFEST_SIGNATURE)};
	for(size_t Index = 0; Index < std::size(apTasks); ++Index)
		if(pRequest == apTasks[Index])
		{
			m_UpdateDeadlines[Index].Begin(Now);
			if(Index == 0)
				m_UpdateSpeedMonitor.Begin(Now);
		}
	Http()->Run(pRequest);
}

void CQmUpdateClient::PollUpdateProxyRequests()
{
	const double Now = time_get() / static_cast<double>(time_freq());
	for(auto It = m_vUpdateProxyRequests.begin(); It != m_vUpdateProxyRequests.end();)
	{
		if(qm_update::CompleteAbortedUpdateRequest(*Http(), It->m_pRequest))
		{
			It = m_vUpdateProxyRequests.erase(It);
			continue;
		}
		if(!It->m_pJob->Finished() && Now - It->m_Start < (It->m_pJob->HasFallback() && !It->m_pJob->HasAutoConfig() ? 3.0 : 8.0))
		{
			++It;
			continue;
		}
		std::string Proxy;
		if(It->m_pJob->Finished() && It->m_pJob->State() == IJob::STATE_DONE && It->m_pJob->HasDecision())
			Proxy = It->m_pJob->Proxy();
		else if(It->m_pJob->HasFallback())
			Proxy = It->m_pJob->FallbackProxy();
		auto &Resolved = m_vResolvedUpdateProxies;
		const auto Existing = std::find_if(Resolved.begin(), Resolved.end(), [&](const SResolvedUpdateProxy &Entry) { return Entry.m_Url == It->m_Url; });
		if(Existing != Resolved.end())
		{
			Existing->m_Proxy = Proxy;
			Existing->m_ResolvedAt = Now;
		}
		else
			Resolved.push_back({It->m_Url, Proxy, Now});
		// 只在主线程移交 HTTP；后台任务不持有 Http 指针，退出时不存在晚到 Run。
		RunProxyResolvedUpdateRequest(It->m_pRequest, Proxy.c_str(), Now);
		It = m_vUpdateProxyRequests.erase(It);
	}
}

void CQmUpdateClient::PollUpdateRequests()
{
	const double Now = time_get() / static_cast<double>(time_freq());
	const auto &PackageTask = m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::PACKAGE);
	if(m_pUpdatePackageDownload)
	{
		m_pUpdatePackageDownload->Poll(Now);
		if(m_pUpdatePackageDownload->TakeSpeedWindowReset())
		{
			m_UpdateSpeedMonitor.Begin(Now);
			m_UpdateSpeedTracker.Reset();
		}
		if(m_pUpdatePackageDownload->Downloading() && PackageTask)
			m_UpdateSpeedTracker.Update(Now, PackageTask->Current());
		else
			m_UpdateSpeedTracker.Reset();
	}
	// 包的分段有各自的传输期限；后台合并不受网络无进展期限影响。
	const std::shared_ptr<IHttpRequest> apRequests[] = {m_pUpdatePackageDownload ? nullptr : PackageTask, m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::PACKAGE_SIGNATURE), m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::MANIFEST), m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::MANIFEST_SIGNATURE)};
	qm_update::PollDownloadBatch(apRequests, m_UpdateDeadlines, Now);
	bool Failed = PackageTask && PackageTask->Done() && PackageTask->State() != EHttpState::DONE;
	for(const auto &Request : apRequests)
		Failed |= Request && Request->Done() && Request->State() != EHttpState::DONE;
	if(Failed && PackageTask && !PackageTask->Done())
		PackageTask->Abort();
	if(Failed)
		for(const auto &Request : apRequests)
			if(Request && !Request->Done())
				Request->Abort();
	if(m_pUpdatePackageDownload && m_pUpdatePackageDownload->Downloading() && m_UpdateDownloadAttempt.Current() &&
		m_UpdateSpeedMonitor.ShouldSwitch(Now, PackageTask->Current(), PackageTask->Size(), m_UpdateSurvey.Speed(m_UpdateDownloadAttempt.NextCandidate()), m_UpdateDownloadAttempt.Current()->m_Prefix.empty()))
	{
		m_UpdateSwitchForSpeed = true;
		log_info("qm-update", "Package remained below 100 KiB/s for 5 seconds; switching approved source");
		PackageTask->Abort();
		for(const auto &pRequest : apRequests)
			if(pRequest && !pRequest->Done())
				pRequest->Abort();
	}
}

void CQmUpdateClient::FinishQmClientUpdateInfo()
{
	// 解析已由 m_UpdateMetadataRequest 的校验器完成，这里只消费缓存结果。
	const SQmClientUpdateRelease Release = m_UpdateMetadataPrevalidated;
	m_UpdateMetadataPrevalidated = {};
	m_UpdateRelease = Release;
	char aSetupMarker[IO_MAX_PATH_LENGTH];
	Storage()->GetBinaryPath("QmClient-Setup.ini", aSetupMarker, sizeof(aSetupMarker));
	m_UpdateUseSetup = UseQmClientSetupUpdate(fs_is_file(aSetupMarker), Release, IsQmClientPortableBuild(), IsQmClientArmUpdateBuild());
	m_FetchedQmClientUpdateInfo = true;
	m_UpdateCheckFailed = false;
	m_UpdateNetworkError = false;
	++m_UpdateInfoRevision;
	log_info("qm-update", "release_info version=%s newer=%d package_available=%d", Release.m_aVersion, Release.m_NewVersion, Release.m_PackageAvailable);
	const bool DownloadAfterCheck = m_UpdateDownloadAfterCheck;
	const bool AutoDownload = g_Config.m_QmUpdateAutoDownload != 0 && !m_UpdateShutdownRequested;
	m_UpdateBackgroundDownload = false;
	m_UpdateDownloadPending = false;
	if(ShouldDownloadQmClientUpdateAfterInfo(Release.m_NewVersion, DownloadAfterCheck, AutoDownload, CanDownloadQmClientUpdate()))
	{
		m_UpdateBackgroundDownload = !DownloadAfterCheck;
		if(CanDownloadQmClientUpdateNow())
			StartUpdateSourceSurvey();
		else
		{
			m_UpdateDownloadPending = true;
			log_info("qm-update", "Update download deferred until the client is idle in menus");
		}
	}
}

void CQmUpdateClient::StartUpdateCheckIfDue()
{
#if defined(CONF_FAMILY_WINDOWS) && (defined(CONF_ARCH_AMD64) || defined(CONF_ARCH_ARM64)) && !defined(CONF_QMCLIENT_TEST_STORAGE)
	if(m_UpdateInstallerStarted || m_UpdateShutdownRequested || m_UpdateReady || IsUpdateChecking() || IsUpdateDownloading())
		return;
	// 自动检查可关闭；关掉后只在用户点「检查更新」时联网，后台不再定时请求。
	if(!g_Config.m_QmUpdateAutoCheck)
		return;
	if(m_UpdateNextCheck == 0 || time_get() >= m_UpdateNextCheck)
		FetchQmClientUpdateInfo();
#endif
}

void CQmUpdateClient::FinishUpdateDownloads()
{
#if !defined(CONF_FAMILY_WINDOWS)
	return;
#else
	auto Fail = [&](const char *pMessage, bool Retryable = true, bool NetworkError = false) {
		if(Retryable && m_UpdateDownloadAttempt.Current())
		{
			double RetryAfter = 0;
			for(const auto &pTask : {m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::PACKAGE), m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::PACKAGE_SIGNATURE), m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::MANIFEST), m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::MANIFEST_SIGNATURE)})
				if(pTask)
					RetryAfter = std::max(RetryAfter, qm_update::SourceRetryDelay(pTask.get()));
			const std::shared_ptr<IHttpRequest> apRequests[] = {m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::PACKAGE), m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::PACKAGE_SIGNATURE), m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::MANIFEST), m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::MANIFEST_SIGNATURE)};
			if(!m_UpdateSwitchForSpeed && qm_update::CanRetryOfficialDirect(m_UpdateDownloadAttempt.Current(), m_UpdateDownloadDirect, apRequests))
			{
				m_UpdateDownloadDirect = true;
				log_info("qm-update", "Official proxy route failed; trying one direct route");
				StartUpdateDownload(true);
				return;
			}
			m_UpdateSources.Failed(*m_UpdateDownloadAttempt.Current(), time_get() / static_cast<double>(time_freq()), RetryAfter);
			if(m_UpdateDownloadAttempt.Next())
			{
				m_UpdateDownloadDirect = m_UpdateSurvey.Direct(*m_UpdateDownloadAttempt.Current());
				log_info("qm-update", "Trying next approved update source after: %s", pMessage);
				StartUpdateDownload(true);
				return;
			}
		}
		m_UpdateReady = false;
		m_UpdateCheckFailed = true;
		m_UpdateNetworkError = NetworkError;
		m_UpdateDownloadPending = false;
		m_UpdateBackgroundDownload = false;
		m_UpdateNextCheck = time_get() + time_freq() * QMCLIENT_UPDATE_RETRY_INTERVAL;
		str_copy(m_aUpdateError, pMessage != nullptr && pMessage[0] != '\0' ? pMessage : Localizable("Update failed"), sizeof(m_aUpdateError));
		log_error("qm-update", "update download or validation failed: %s", m_aUpdateError);
		ResetUpdateDownloadTasks();
		RemoveUpdateTempFiles();
		if(m_UpdateShutdownRequested)
			m_UpdateFailureExitAt = time_get() + 2 * time_freq();
		m_UpdatePopupRequested = true;
	};

	const auto IsSuccessful = [](const std::shared_ptr<IHttpRequest> &pTask) {
		return pTask && pTask->State() == EHttpState::DONE && pTask->StatusCode() == 200;
	};
	if(!IsSuccessful(m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::PACKAGE)) || !IsSuccessful(m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::PACKAGE_SIGNATURE)) ||
		!IsSuccessful(m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::MANIFEST)) || !IsSuccessful(m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::MANIFEST_SIGNATURE)))
	{
		const bool LocalError = m_pUpdatePackageDownload && m_pUpdatePackageDownload->LocalError();
		Fail(LocalError ? "Failed to prepare or assemble the downloaded update package" : "All approved update sources failed to download", !LocalError, !LocalError);
		return;
	}

	using TUpdateData = std::unique_ptr<unsigned char, void (*)(void *)>;
	TUpdateData ManifestData(nullptr, std::free);
	TUpdateData ManifestSignatureData(nullptr, std::free);
	TUpdateData PackageSignatureData(nullptr, std::free);
	unsigned ManifestSize = 0;
	unsigned ManifestSignatureSize = 0;
	unsigned PackageSignatureSize = 0;
	void *pRawData = nullptr;
	if(!Storage()->ReadFile(m_aUpdateManifestTmp, IStorage::TYPE_SAVE, &pRawData, &ManifestSize))
	{
		Fail("Failed to read the downloaded update manifest", false);
		return;
	}
	ManifestData.reset(static_cast<unsigned char *>(pRawData));
	pRawData = nullptr;
	if(!Storage()->ReadFile(m_aUpdateManifestSignatureTmp, IStorage::TYPE_SAVE, &pRawData, &ManifestSignatureSize))
	{
		Fail("Failed to read the downloaded manifest signature", false);
		return;
	}
	ManifestSignatureData.reset(static_cast<unsigned char *>(pRawData));
	pRawData = nullptr;
	if(!Storage()->ReadFile(m_aUpdatePackageSignatureTmp, IStorage::TYPE_SAVE, &pRawData, &PackageSignatureSize))
	{
		Fail("Failed to read the downloaded package signature", false);
		return;
	}
	PackageSignatureData.reset(static_cast<unsigned char *>(pRawData));

	char aError[256] = "";
	uint64_t SignedPackageSize = 0;
	uint8_t aSignedPackageDigest[SHA256_DIGEST_LENGTH] = {};
	char aManifestVersion[32] = "";
	char aManifestPackageName[64] = "";
	if(!qm_update_verify_manifest_metadata(ManifestData.get(), ManifestSize, ManifestSignatureData.get(), ManifestSignatureSize,
		   static_cast<uint8_t>(m_UpdateUseSetup), aManifestVersion, sizeof(aManifestVersion), aManifestPackageName, sizeof(aManifestPackageName),
		   &SignedPackageSize, aSignedPackageDigest, sizeof(aSignedPackageDigest), aError, sizeof(aError)))
	{
		Fail(aError);
		return;
	}

	SQmClientUpdateManifest Manifest;
	if(!ValidateQmClientUpdateManifest(aManifestVersion, aManifestPackageName, SignedPackageSize, aSignedPackageDigest,
		   QMCLIENT_VERSION, Manifest, aError, sizeof(aError), UsePreviewUpdateChannel(), m_UpdateUseSetup, IsQmClientPortableBuild(), m_UpdateRelease.m_SevenZip, IsQmClientArmUpdateBuild(), QMCLIENT_UPDATE_BUILD) ||
		str_comp(Manifest.m_aVersion, m_UpdateRelease.m_aVersion) != 0)
	{
		Fail(aError[0] != '\0' ? aError : "Update manifest does not match the selected release");
		return;
	}

	const SHA256_DIGEST ActualDigest = m_UpdateDownloadTasks.Get(qm_update::CDownloadTasks::PACKAGE)->ResultSha256();
	IOHANDLE PackageFile = Storage()->OpenFile(m_aUpdatePackageTmp, IOFLAG_READ, IStorage::TYPE_SAVE);
	const int64_t ActualSize = PackageFile ? io_length(PackageFile) : -1;
	if(PackageFile)
		io_close(PackageFile);
	if(ActualSize < 0 || static_cast<uint64_t>(ActualSize) != SignedPackageSize || ActualDigest != Manifest.m_PackageSha256)
	{
		Fail("Downloaded update package size or SHA-256 is invalid", ActualSize >= 0);
		return;
	}
	if(!qm_update_verify_package_digest(ActualDigest.data, sizeof(ActualDigest.data), PackageSignatureData.get(), PackageSignatureSize, aError, sizeof(aError)))
	{
		Fail(aError);
		return;
	}
	if(!Storage()->CreateFolder("qmclient", IStorage::TYPE_SAVE))
	{
		Fail("Failed to create the update working directory", false);
		return;
	}
	char aPackagePath[IO_MAX_PATH_LENGTH] = "";
	char aInstallerPath[IO_MAX_PATH_LENGTH] = "";
	Storage()->GetCompletePath(IStorage::TYPE_SAVE, m_aUpdatePackageTmp, aPackagePath, sizeof(aPackagePath));
	if(m_UpdateUseSetup)
	{
		// 下载临时名以 .tmp 结尾，Windows 执行带参数的程序必须保留 .exe 扩展名。
		char aSetupRelativePath[IO_MAX_PATH_LENGTH];
		str_format(aSetupRelativePath, sizeof(aSetupRelativePath), "%s/QmClient-Setup-%d.exe", m_aUpdateAssetDirectory, pid());
		if(!Storage()->RenameFile(m_aUpdatePackageTmp, aSetupRelativePath, IStorage::TYPE_SAVE))
		{
			Fail("Failed to prepare the Setup executable", false);
			return;
		}
		str_copy(m_aUpdatePackageTmp, aSetupRelativePath);
		Storage()->GetCompletePath(IStorage::TYPE_SAVE, m_aUpdatePackageTmp, aInstallerPath, sizeof(aInstallerPath));
		char aHelperDirectory[IO_MAX_PATH_LENGTH];
		str_format(aHelperDirectory, sizeof(aHelperDirectory), "%s/qmclient", m_aUpdateAssetDirectory);
		if(!Storage()->CreateFolder(aHelperDirectory, IStorage::TYPE_SAVE))
		{
			Fail("Failed to create the Setup session directory", false);
			return;
		}
		char aHelperRelativePath[IO_MAX_PATH_LENGTH];
		str_format(aHelperRelativePath, sizeof(aHelperRelativePath), "%s/QmClient-Updater-%d.exe", aHelperDirectory, pid());
		Storage()->GetCompletePath(IStorage::TYPE_SAVE, aHelperRelativePath, aInstallerPath, sizeof(aInstallerPath));
		char aInstalledHelper[IO_MAX_PATH_LENGTH];
		Storage()->GetBinaryPathAbsolute("QmClient-Updater.exe", aInstalledHelper, sizeof(aInstalledHelper));
		str_copy(m_aUpdateInstallerTmp, aInstallerPath);
		std::error_code CopyError;
		if(!std::filesystem::copy_file(fs_path_from_utf8(aInstalledHelper), fs_path_from_utf8(aInstallerPath), CopyError))
		{
			Fail("Failed to prepare the Setup session helper", false);
			return;
		}
		m_UpdateSources.Succeeded(*m_UpdateDownloadAttempt.Current());
		str_copy(g_Config.m_QmUpdateRecentSource, m_UpdateSources.Recent().c_str());
		m_UpdateReady = true;
		m_UpdateCheckFailed = false;
		m_aUpdateError[0] = '\0';
		ResetUpdateDownloadTasks();
		// 就绪不弹公告：更新入口常驻开始菜单，避免打断正在进行的对局；
		// 失败路径仍然弹窗，错误需要立刻可见。
		return;
	}
	char aBootstrapDirectory[IO_MAX_PATH_LENGTH];
	str_format(aBootstrapDirectory, sizeof(aBootstrapDirectory), "%s/qmclient", m_aUpdateAssetDirectory);
	if(!Storage()->CreateFolder(aBootstrapDirectory, IStorage::TYPE_SAVE))
	{
		Fail("Failed to create the update working directory", false);
		return;
	}
	str_format(m_aUpdateInstallerTmp, sizeof(m_aUpdateInstallerTmp), "%s/qmclient/QmClient-Updater-%d.exe", m_aUpdateAssetDirectory, pid());
	Storage()->GetCompletePath(IStorage::TYPE_SAVE, m_aUpdateInstallerTmp, aInstallerPath, sizeof(aInstallerPath));
	str_copy(m_aUpdateInstallerTmp, aInstallerPath, sizeof(m_aUpdateInstallerTmp));
	Storage()->RemoveFile(aInstallerPath, IStorage::TYPE_ABSOLUTE);
	if(!qm_update_extract_bootstrap_updater(aPackagePath, ManifestData.get(), ManifestSize,
		   ManifestSignatureData.get(), ManifestSignatureSize, aInstallerPath, aError, sizeof(aError)))
	{
		Fail(aError);
		return;
	}

	m_UpdateSources.Succeeded(*m_UpdateDownloadAttempt.Current());
	str_copy(g_Config.m_QmUpdateRecentSource, m_UpdateSources.Recent().c_str());
	m_UpdateReady = true;
	m_UpdateCheckFailed = false;
	m_aUpdateError[0] = '\0';
	ResetUpdateDownloadTasks();
	// 同上：7z 包准备完成后只更新状态，由开始菜单的更新按钮提示。
#endif
}

bool CQmUpdateClient::LaunchUpdateInstaller()
try
{
#if !defined(CONF_FAMILY_WINDOWS)
	return false;
#else
	if(!m_UpdateReady || m_UpdateInstallerStarted)
		return m_UpdateInstallerStarted;
	if(!str_endswith(m_aUpdateInstallerTmp, ".exe") || !fs_is_file(m_aUpdateInstallerTmp))
		return false;

	char aExecutable[IO_MAX_PATH_LENGTH];
	if(fs_executable_path(aExecutable, sizeof(aExecutable)) != 0)
		return false;
	const auto InstallDirectory = fs_path_from_utf8(aExecutable).parent_path();
	if(!InstallDirectory.is_absolute())
		return false;

	const auto ToUtf8 = [](const std::filesystem::path &Path) {
		const auto Text = Path.u8string();
		return std::string(reinterpret_cast<const char *>(Text.data()), Text.size());
	};
	// 存储配置允许相对路径，安装助手只接受绝对路径。
	const auto AssetPath = [this, &ToUtf8](const char *pRelative) {
		char aPath[IO_MAX_PATH_LENGTH];
		Storage()->GetCompletePath(IStorage::TYPE_SAVE, pRelative, aPath, sizeof(aPath));
		return ToUtf8(std::filesystem::absolute(fs_path_from_utf8(aPath)));
	};
	const auto PackagePath = AssetPath(m_aUpdatePackageTmp);
	const auto PackageSignaturePath = AssetPath(m_aUpdatePackageSignatureTmp);
	const auto ManifestPath = AssetPath(m_aUpdateManifestTmp);
	const auto ManifestSignaturePath = AssetPath(m_aUpdateManifestSignatureTmp);
	const auto InstallPath = ToUtf8(InstallDirectory);
	const auto InstallerPath = ToUtf8(std::filesystem::absolute(fs_path_from_utf8(m_aUpdateInstallerTmp)));

	char aPid[32];
	str_format(aPid, sizeof(aPid), "%d", pid());
	const char *apArguments[] = {
		"--parent-pid",
		aPid,
		"--package",
		PackagePath.c_str(),
		"--package-signature",
		PackageSignaturePath.c_str(),
		"--manifest",
		ManifestPath.c_str(),
		"--manifest-signature",
		ManifestSignaturePath.c_str(),
		"--install",
		InstallPath.c_str(),
		"--setup",
	};
	// 安装助手接管父进程退出后的复验、等待与文件清理。
	const size_t NumArguments = std::size(apArguments) - (m_UpdateUseSetup ? 0 : 1);
	const PROCESS Process = shell_execute(InstallerPath.c_str(), EShellExecuteWindowState::FOREGROUND, apArguments, NumArguments);
	if(Process == INVALID_PROCESS)
		return false;
	CloseHandle(static_cast<HANDLE>(Process));
	m_UpdateInstallerStarted = true;
	m_UpdateInstallOnExitRequested = false;
	return true;
#endif
}
catch(...)
{
	return false;
}

bool CQmUpdateClient::CanAutoRestartForUpdate() const
{
#if defined(CONF_FAMILY_WINDOWS)
	return CanAutoRestartQmClientUpdate(Client()->State() == IClient::STATE_OFFLINE, GameClient()->m_Menus.IsActive(), GameClient()->Editor()->HasUnsavedData(), GameClient()->m_TouchControls.HasEditingChanges(), GameClient()->m_Menus.HasUnsavedTouchControlChanges());
#else
	return false;
#endif
}

bool CQmUpdateClient::QmClientUpdateInstallOnExitEnabled() const
{
	return g_Config.m_QmUpdateInstallOnExit != 0 || g_Config.m_QmUpdateAutoRestart != 0 || m_UpdateInstallOnExitRequested;
}

bool CQmUpdateClient::QmClientUpdateInstallsOnExit() const
{
	return m_UpdateReady && QmClientUpdateInstallOnExitEnabled();
}

bool CQmUpdateClient::PrepareForShutdown(bool Force)
{
#if defined(CONF_FAMILY_WINDOWS)
	if(m_UpdateInstallerStarted)
		return false;

	// 后台自动下载不算用户已经开始更新：未启用退出安装/自动重启时直接取消并退出。
	const bool InstallOnExit = QmClientUpdateInstallOnExitEnabled();
	const bool Updating = ShouldWaitForQmClientUpdateDuringShutdown(IsUpdateDownloading(), IsUpdateChecking(), m_UpdateDownloadAfterCheck, m_UpdateBackgroundDownload, InstallOnExit);
	if(Force && m_UpdateShutdownRequested && (m_UpdateReady || Updating))
	{
		ShutdownUpdateLifecycle();
		return false;
	}
	// 退出时自动安装：手动开关或「自动重启更新」都代表已下载更新应被安装。
	if((m_UpdateReady && InstallOnExit) || (Updating && !m_UpdateCheckFailed))
	{
		m_UpdateShutdownRequested = true;
		return true;
	}
	if(IsUpdateChecking() || IsUpdateDownloading())
		ShutdownUpdateLifecycle();
#else
	(void)Force;
#endif
	return false;
}

const char *CQmUpdateClient::UpdateShutdownMessage() const
{
	if(m_UpdateCheckFailed)
		return Localize("Update failed. Please try again");
	if(m_UpdateReady)
		return Localize("Installing update. Please wait...");
	return Localize("Downloading update...");
}
