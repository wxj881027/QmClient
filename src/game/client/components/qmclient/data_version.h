// 请抬头享受阳光｜日子很好 我很我---------致咩子
#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_DATA_VERSION_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_DATA_VERSION_H

#include <base/system.h>

#include <engine/shared/linereader.h>

#include <game/localization.h>
#include <game/version.h>

#define DATA_VERSION_PATH "data_version.txt"

inline void CheckDataVersion(char *pError, int Length, IOHANDLE File)
{
	if(!File)
		return;

	io_close(File);
}

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_DATA_VERSION_H
