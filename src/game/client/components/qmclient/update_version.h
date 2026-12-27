// 请抬头享受阳光｜日子很好 我很我---------致咩子
#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_UPDATE_VERSION_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_UPDATE_VERSION_H

#include <array>

// 用户选择的更新通道只决定能接收哪些发布，安装包身份独立决定同版本能否升级。
enum class EQmClientUpdateBuild
{
	STABLE,
	CANDIDATE,
	DEVELOPMENT,
};

struct SQmClientVersion
{
	std::array<int, 4> m_aParts{};
	int m_Preview = 0;
};

bool ParseQmClientVersion(const char *pVersion, SQmClientVersion &Version);
// 候选版与正式版共用 X.Y：同版本正式版可晋级候选版，同版本候选版不重复更新。
bool IsQmClientRemoteVersionNewer(const char *pRemoteVersion, const char *pLocalVersion, bool PreviewChannel = false, EQmClientUpdateBuild LocalBuild = EQmClientUpdateBuild::STABLE, bool RemoteIsCandidate = false);

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_UPDATE_VERSION_H
