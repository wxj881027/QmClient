// 请抬头享受阳光｜日子很好 我很我---------致咩子
#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_UPDATE_VERSION_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_UPDATE_VERSION_H

#include <array>

struct SQmClientVersion
{
	std::array<int, 4> m_aParts{};
	int m_Preview = 0;
};

bool ParseQmClientVersion(const char *pVersion, SQmClientVersion &Version);
// 候选版与正式版共用 X.Y：同版本正式版可晋级候选版，同版本候选版不重复更新。
bool IsQmClientRemoteVersionNewer(const char *pRemoteVersion, const char *pLocalVersion, bool LocalIsDevelopmentBuild = false, bool LocalIsCandidateBuild = false, bool RemoteIsCandidate = false);

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_UPDATE_VERSION_H
