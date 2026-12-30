#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_UPDATE_CLIENT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_UPDATE_CLIENT_H

#include <base/io.h>

#include <engine/client/enums.h>
#include <engine/http.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/update_catalog.h>
#include <game/client/components/qmclient/update_manifest.h>
#include <game/client/components/qmclient/update_proxy.h>
#include <game/client/components/qmclient/update_survey.h>

#include <memory>
#include <string>
#include <vector>

namespace qm_update
{
	class CPackageDownload;
}

// QmClient 更新组件：检查、下载、验签和退出安装的客户端适配层；
// 更新策略由 qmclient/update_*.h 中的独立模块负责。
class CQmUpdateClient : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void OnInit() override;
	void OnShutdown() override;
	void OnConsoleInit() override;
	void OnUpdate() override;

	bool PrepareForShutdown(bool Force);
	bool CanAutoRestartForUpdate() const;
	bool QmClientUpdateInstallOnExitEnabled() const;
	bool QmClientUpdateInstallsOnExit() const;
	const char *UpdateShutdownMessage() const;
	bool IsPreparingUpdateForShutdown() const { return m_UpdateShutdownRequested; }
	// 用户明确点了「退出并安装」：一次性的意图，优先于 qm_update_install_on_exit 开关。
	void RequestQmClientUpdateInstallOnExit() { m_UpdateInstallOnExitRequested = true; }

	void ShutdownUpdateLifecycle();
	void LoadUpdateMirrorCatalog();
	void RegisterUpdateCommands();
	void TickUpdateLifecycle();
	std::shared_ptr<IHttpRequest> CreateUpdateInfoRequest(const std::string &Url, bool Direct = false);
	void FetchQmClientUpdateInfo();
	void FinishQmClientUpdateInfo();
	// 更新通道：配置未指定时跟随安装包（预览包进预览通道，正式包进正式通道）。
	bool UsePreviewUpdateChannel() const;
	void ResetQmClientUpdateInfoTask() noexcept;
	void RequestQmClientUpdateCheck(bool UpdateAfterCheck = false);
	void RequestQmClientUpdateCheckAndUpdate();
	bool CanDownloadQmClientUpdate() const;
	bool CanDownloadQmClientUpdateNow() const;
	void SuspendUpdateDownload();
	EQmClientUpdateStatus QmClientUpdateStatus() const;
	const char *QmClientUpdateStatusText() const;
	double QmClientUpdateDownloadSpeed() const { return m_UpdateSpeedTracker.Speed(); }
	void RequestQmClientUpdateDownload();
	void CancelQmClientUpdate();
	bool IsUpdateChecking() const { return m_pQmClientUpdateInfoTask != nullptr; }
	bool IsUpdateDownloading() const
	{
		return m_UpdateSurvey.Running() || m_UpdateDownloadTasks.Any();
	}
	bool InfoTaskDone() const { return m_pQmClientUpdateInfoTask && m_pQmClientUpdateInfoTask->State() == EHttpState::DONE; }

private:
	void StartUpdateDownload(bool NextSource = false);
	void FailUpdateDownloadPreparation() noexcept;
	void FailUpdateMetadataCheck(const char *pMessage, bool NetworkError) noexcept;
	void StartUpdateSourceSurvey();
	void PollUpdateRequests();
	// 请求只被转发给 HTTP 层或被记入代理等待表，两条路径都会自己留引用，不需要再复制一次。
	void RunUpdateHttp(const std::shared_ptr<IHttpRequest> &pRequest);
	void RunProxyResolvedUpdateRequest(const std::shared_ptr<IHttpRequest> &pRequest, const char *pProxy, double Now);
	void PollUpdateProxyRequests();
	void ResetUpdateDownloadTasks();
	void RemoveUpdateTempFiles();
	void CleanupStaleUpdateDirectories();
	bool LaunchUpdateInstaller();
	void ResetUpdateTasks();
	void StartUpdateCheckIfDue();
	void FinishUpdateDownloads();

	std::shared_ptr<IHttpRequest> m_pQmClientUpdateInfoTask = nullptr;
	qm_update::CDownloadTasks m_UpdateDownloadTasks;
	std::shared_ptr<qm_update::CPackageDownload> m_pUpdatePackageDownload = nullptr;
	bool m_FetchedQmClientUpdateInfo = false;
	bool m_QmClientUpdateCheckAttempted = false;
	bool m_UpdateDownloadAfterCheck = false;
	bool m_UpdateBackgroundDownload = false;
	// 已决定下载但当前不在安全窗口（对局/编辑器/连接中），回到离线菜单后继续。
	bool m_UpdateDownloadPending = false;
	bool m_UpdateAutoRestartRequested = false;
	char m_aUpdatePackageTmp[IO_MAX_PATH_LENGTH] = "";
	char m_aUpdatePackageSignatureTmp[IO_MAX_PATH_LENGTH] = "";
	char m_aUpdateManifestTmp[IO_MAX_PATH_LENGTH] = "";
	char m_aUpdateManifestSignatureTmp[IO_MAX_PATH_LENGTH] = "";
	char m_aUpdateInstallerTmp[IO_MAX_PATH_LENGTH] = "";
	char m_aUpdateAssetDirectory[IO_MAX_PATH_LENGTH] = "";
#if defined(CONF_FAMILY_WINDOWS)
	uint64_t m_UpdateDownloadSession = 0;
#endif
	SQmClientUpdateRelease m_UpdateRelease;
	// Poll 的校验器解析成功后缓存结果，FinishQmClientUpdateInfo 复用，避免主线程重复解析大 JSON。
	SQmClientUpdateRelease m_UpdateMetadataPrevalidated;
	uint64_t m_UpdateInfoRevision = 0;
	qm_update::CSourceRegistry m_UpdateSources;
	qm_update::CUpdateMirrorCatalog m_UpdateMirrorCatalog;
	qm_update::CUpdateRequest m_UpdateMetadataRequest;
	qm_update::CSourceAttempt m_UpdateDownloadAttempt;
	qm_update::CSourceSurvey m_UpdateSurvey;
	struct SPendingUpdateProxy
	{
		std::shared_ptr<qm_update::CSystemProxyJob> m_pJob;
		std::shared_ptr<IHttpRequest> m_pRequest;
		double m_Start;
		std::string m_Url;
	};
	struct SResolvedUpdateProxy
	{
		std::string m_Url;
		std::string m_Proxy;
		double m_ResolvedAt = 0;
	};
	std::vector<SPendingUpdateProxy> m_vUpdateProxyRequests;
	std::vector<SResolvedUpdateProxy> m_vResolvedUpdateProxies;
	// 下载进度显示速率，换源/分段重启后重新起算。
	qm_update::CDownloadSpeedTracker m_UpdateSpeedTracker;
	qm_update::CProgressDeadline m_UpdateDeadlines[4];
	qm_update::CDownloadSpeedMonitor m_UpdateSpeedMonitor;
	bool m_UpdateSwitchForSpeed = false;
	bool m_UpdatePopupRequested = false;
	bool m_UpdateShutdownRequested = false;
	bool m_UpdateInstallOnExitRequested = false;
	bool m_UpdateInstallerStarted = false;
	bool m_UpdateReady = false;
	bool m_UpdateUseSetup = false;
	bool m_UpdateDownloadDirect = false;
	bool m_UpdateCheckFailed = false;
	bool m_UpdateNetworkError = false;
	bool m_UpdateFailureNoticeShown = false;
	int64_t m_UpdateFailureExitAt = 0;
	int64_t m_UpdateNextCheck = 0;
	char m_aUpdateError[256] = "";

public:
	// 下列状态由菜单/弹窗直接读写，按现有 UI 代码保持不变。
	bool UpdatePopupRequested() const { return m_UpdatePopupRequested; }
	void ClearUpdatePopupRequested() { m_UpdatePopupRequested = false; }
	bool UpdateReady() const { return m_UpdateReady; }
	bool UpdateCheckFailed() const { return m_UpdateCheckFailed; }
	bool UpdateInstallerStarted() const { return m_UpdateInstallerStarted; }
	bool FetchedUpdateInfo() const { return m_FetchedQmClientUpdateInfo; }
	bool QmClientUpdateCheckAttempted() const { return m_QmClientUpdateCheckAttempted; }
	const char *UpdateError() const { return m_aUpdateError; }
	const SQmClientUpdateRelease &UpdateRelease() const { return m_UpdateRelease; }
	uint64_t UpdateInfoRevision() const { return m_UpdateInfoRevision; }
	qm_update::CSourceRegistry &UpdateSources() { return m_UpdateSources; }
	qm_update::CUpdateRequest &UpdateMetadataRequest() { return m_UpdateMetadataRequest; }
	qm_update::CSourceAttempt &UpdateDownloadAttempt() { return m_UpdateDownloadAttempt; }
	qm_update::CDownloadTasks &UpdateDownloadTasks() { return m_UpdateDownloadTasks; }
};

#endif
