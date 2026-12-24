#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_UPDATE_MANIFEST_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_UPDATE_MANIFEST_H

#include "update_version.h"

#include <base/hash.h>

#include <cstddef>
#include <cstdint>
#include <string>

struct SQmClientUpdateManifest
{
	char m_aVersion[32] = "";
	uint64_t m_PackageSize = 0;
	SHA256_DIGEST m_PackageSha256{};
};

struct SQmClientUpdateRelease
{
	char m_aVersion[32] = "";
	char m_aPackageUrl[2048] = "";
	char m_aPackageSignatureUrl[2048] = "";
	char m_aManifestUrl[2048] = "";
	char m_aManifestSignatureUrl[2048] = "";
	char m_aSetupUrl[2048] = "";
	char m_aSetupSignatureUrl[2048] = "";
	char m_aSetupManifestUrl[2048] = "";
	char m_aSetupManifestSignatureUrl[2048] = "";
	std::string m_Notes;
	bool m_NewVersion = false;
	bool m_PackageAvailable = false;
	bool m_SevenZip = false;
	bool m_Candidate = false;
	bool HasSetup() const { return m_aSetupUrl[0] && m_aSetupSignatureUrl[0] && m_aSetupManifestUrl[0] && m_aSetupManifestSignatureUrl[0]; }
};

// 安装标记与完整 Setup 附件共同决定更新路径，旧发布保持 ZIP 回退。
// ARM64 只发布 Setup 附件，没有安装标记时也走 Setup 通道。
inline bool UseQmClientSetupUpdate(bool SetupInstalled, const SQmClientUpdateRelease &Release, bool PortableBuild = false, bool Arm64Build = false) { return !PortableBuild && Release.HasSetup() && (SetupInstalled || Arm64Build); }

// 发布信息与安装包能力分别解析；有效发布没有匹配附件时仍返回版本和说明。
bool ParseQmClientReleaseInfo(const char *pJson, size_t JsonSize, const char *pCurrentVersion, SQmClientUpdateRelease &Release, char *pError, size_t ErrorSize, bool PreviewChannel = false, bool PortableBuild = false, bool Arm64Build = false, EQmClientUpdateBuild LocalBuild = EQmClientUpdateBuild::STABLE);

inline bool CanDownloadQmClientRelease(const SQmClientUpdateRelease &Release, bool SetupInstalled, bool PortableBuild, bool Arm64Build = false)
{
	return Release.m_NewVersion && (Release.m_PackageAvailable || UseQmClientSetupUpdate(SetupInstalled, Release, PortableBuild, Arm64Build));
}

enum class EQmClientUpdateAction
{
	CANCEL,
	INSTALL,
	DOWNLOAD,
	CHECK,
	RETRY,
};

enum class EQmClientUpdateStatus
{
	IDLE,
	CHECKING,
	SELECTING_SOURCE,
	DOWNLOADING,
	VERIFYING,
	READY,
	INSTALLING,
	FAILED,
	AVAILABLE,
	CURRENT,
};

inline bool ShouldStartQmClientUpdateCheckOnOpen(bool Attempted, bool Busy, bool Ready, bool Installing)
{
	return !Attempted && !Busy && !Ready && !Installing;
}

// 主菜单和详情共用状态优先级；传输完成不代表签名校验及安装准备完成。
inline EQmClientUpdateStatus ResolveQmClientUpdateStatus(bool Checking, bool Downloading, bool HasPackage, bool PackageTransferred, bool Ready, bool Installing, bool Failed, bool Fetched, bool NewVersion)
{
	if(Installing)
		return EQmClientUpdateStatus::INSTALLING;
	if(Ready)
		return EQmClientUpdateStatus::READY;
	if(Checking)
		return EQmClientUpdateStatus::CHECKING;
	if(Downloading)
		return !HasPackage ? EQmClientUpdateStatus::SELECTING_SOURCE : PackageTransferred ? EQmClientUpdateStatus::VERIFYING :
												    EQmClientUpdateStatus::DOWNLOADING;
	if(Failed)
		return EQmClientUpdateStatus::FAILED;
	if(Fetched)
		return NewVersion ? EQmClientUpdateStatus::AVAILABLE : EQmClientUpdateStatus::CURRENT;
	return EQmClientUpdateStatus::IDLE;
}

// 更新标题栏右侧的自动行为提示：各开关独立，不能笼统写成「自动更新已开启」
// ——自动检查只查元数据，自动下载负责下载，退出安装只处理已下载更新，自动重启会退出并重启。
// 下载中状态优先于静态开关说明。
enum class EQmClientUpdateAutoHint
{
	NONE,
	AUTO_CHECK, // 只开自动检查：后台只查版本，不下载、不安装
	INSTALL_ON_EXIT, // 只开退出安装：已下载的更新退出时自动装（当前未必有已下载更新）
	AUTO_CHECK_AND_INSTALL_ON_EXIT, // 自动检查与退出安装都开
	AUTO_DOWNLOAD, // 自动下载更新
	AUTO_RESTART, // 更新就绪后自动重启
	DOWNLOADING, // 正在后台下载（手动触发也会显示，与开关无关）
};

inline EQmClientUpdateAutoHint ResolveQmClientUpdateAutoHint(bool AutoCheck, bool AutoDownload, bool AutoRestart, bool InstallOnExit, bool Downloading)
{
	if(Downloading)
		return EQmClientUpdateAutoHint::DOWNLOADING;
	if(AutoRestart)
		return EQmClientUpdateAutoHint::AUTO_RESTART;
	if(AutoDownload)
		return EQmClientUpdateAutoHint::AUTO_DOWNLOAD;
	if(AutoCheck && InstallOnExit)
		return EQmClientUpdateAutoHint::AUTO_CHECK_AND_INSTALL_ON_EXIT;
	if(AutoCheck)
		return EQmClientUpdateAutoHint::AUTO_CHECK;
	if(InstallOnExit)
		return EQmClientUpdateAutoHint::INSTALL_ON_EXIT;
	return EQmClientUpdateAutoHint::NONE;
}

// 自动下载只在元数据确认有新版本且存在本次可下载包/Setup 时触发；
// 手动「检查并下载」沿用原有流程，不依赖自动下载开关。
inline bool ShouldDownloadQmClientUpdateAfterInfo(bool NewVersion, bool DownloadAfterCheck, bool AutoDownload, bool Downloadable)
{
	return NewVersion && (DownloadAfterCheck || (AutoDownload && Downloadable));
}

// 更新下载只在离线菜单/界面空闲时进行；对局中继续下载会抢占带宽并造成卡顿。
inline bool CanRunQmClientUpdateDownload(bool Offline, bool MenusActive)
{
	return Offline && MenusActive;
}

// 自动重启只切在主菜单空闲且没有未保存编辑时执行；对局、连接中、地图/触控编辑都等待安全时机。
inline bool CanAutoRestartQmClientUpdate(bool Offline, bool MenusActive, bool EditorUnsaved, bool TouchEditingChanges, bool TouchMenuUnsaved)
{
	return Offline && MenusActive && !EditorUnsaved && !TouchEditingChanges && !TouchMenuUnsaved;
}

// 退出时是否等待正在进行的更新：用户主动发起的下载始终等待；
// 后台自动下载只有在用户启用了退出安装/自动重启时才等待，否则取消下载直接退出。
inline bool ShouldWaitForQmClientUpdateDuringShutdown(bool Downloading, bool Checking, bool DownloadAfterCheck, bool BackgroundDownload, bool InstallOnExit)
{
	const bool UserDownload = Downloading && !BackgroundDownload;
	const bool BackgroundInstallOnExit = Downloading && BackgroundDownload && InstallOnExit;
	const bool UserCheckAndDownload = Checking && DownloadAfterCheck;
	return UserDownload || BackgroundInstallOnExit || UserCheckAndDownload;
}

// 操作文案和点击路径共用状态，检查完成不会隐式开始下载。
inline EQmClientUpdateAction ResolveQmClientUpdateAction(bool Busy, bool Ready, bool Fetched, bool Failed, bool Downloadable)
{
	if(Busy)
		return EQmClientUpdateAction::CANCEL;
	if(Ready)
		return EQmClientUpdateAction::INSTALL;
	if(Failed)
		return EQmClientUpdateAction::RETRY;
	if(Fetched && Downloadable)
		return EQmClientUpdateAction::DOWNLOAD;
	return EQmClientUpdateAction::CHECK;
}

bool ValidateQmClientUpdateManifest(const char *pVersion, const char *pPackageName, uint64_t PackageSize, const uint8_t *pPackageSha256, const char *pCurrentVersion, SQmClientUpdateManifest &Manifest, char *pError, size_t ErrorSize, bool PreviewChannel = false, bool SetupPackage = false, bool PortableBuild = false, bool SevenZipPackage = false, bool Arm64Build = false, EQmClientUpdateBuild LocalBuild = EQmClientUpdateBuild::STABLE);
bool ParseQmClientUpdateManifest(const char *pJson, size_t JsonSize, const char *pCurrentVersion, SQmClientUpdateManifest &Manifest, char *pError, size_t ErrorSize, bool PreviewChannel = false, bool SetupPackage = false, bool PortableBuild = false, bool SevenZipPackage = false, bool Arm64Build = false, EQmClientUpdateBuild LocalBuild = EQmClientUpdateBuild::STABLE);
bool ParseQmClientUpdateRelease(const char *pJson, size_t JsonSize, const char *pCurrentVersion, SQmClientUpdateRelease &Release, char *pError, size_t ErrorSize, bool PreviewChannel = false, bool PortableBuild = false, bool Arm64Build = false, EQmClientUpdateBuild LocalBuild = EQmClientUpdateBuild::STABLE);

#endif
