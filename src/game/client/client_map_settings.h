#ifndef GAME_CLIENT_CLIENT_MAP_SETTINGS_H
#define GAME_CLIENT_CLIENT_MAP_SETTINGS_H

#include <engine/console.h>
#include <engine/shared/config.h>

#include <game/client/prediction/practice_gun_settings.h>
#include <game/map_settings.h>

// 调用方在加载每张地图前已执行 ResetGameSettings。沿用地图专用权限与整块数据校验，
// 仅读取控制台按服务端配置定义校验、限幅后的结果，不再解析或执行第二遍。
inline SPracticeGunSettings ApplyClientMapSettings(IConsole &Console, const char *pSettings, int Size)
{
	Console.SetUnknownCommandCallback([](const char *, void *) { return true; }, nullptr);
	ForEachMapSetting(pSettings, Size, [&Console](const char *pCommand) {
		Console.ExecuteLine(pCommand, IConsole::CLIENT_ID_GAME);
	});
	Console.SetUnknownCommandCallback(IConsole::EmptyUnknownCommandCallback, nullptr);
	return {g_Config.m_SvPlasmaRange, g_Config.m_SvPlasmaPerSec};
}

#endif
