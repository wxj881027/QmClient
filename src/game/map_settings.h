#ifndef GAME_MAP_SETTINGS_H
#define GAME_MAP_SETTINGS_H

#include <base/str.h>

// 先校验整个数据块，避免只应用损坏数据中的前半段设置。
inline bool ValidMapSettings(const char *pData, int Size)
{
	if(!pData || Size <= 0 || pData[Size - 1] != '\0')
		return false;
	for(const char *pLine = pData; pLine < pData + Size; pLine += str_length(pLine) + 1)
		if(!str_utf8_check(pLine))
			return false;
	return true;
}

template<typename TExecute>
void ForEachMapSetting(const char *pData, int Size, TExecute &&Execute)
{
	if(!ValidMapSettings(pData, Size))
		return;
	for(const char *pLine = pData; pLine < pData + Size; pLine += str_length(pLine) + 1)
		Execute(pLine);
}

#endif
