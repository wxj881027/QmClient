#include <base/fs.h>
#include <base/io.h>
#include <base/log.h>
#include <base/str.h>

#include <engine/shared/map.h>
#include <engine/storage.h>

#include <game/map_settings.h>
#include <game/mapitems.h>

static constexpr const char *const TOOL_NAME = "config_retrieve";

static bool Process(IStorage *pStorage, const char *pMapName, const char *pConfigName)
{
	CMap Map(pStorage);
	if(!Map.Load(pMapName, IStorage::TYPE_ABSOLUTE))
	{
		log_error(TOOL_NAME, "Failed to open map '%s' for reading", pMapName);
		return false;
	}
	bool ConfigFound = false;
	int Start, Num;
	Map.GetType(MAPITEMTYPE_INFO, &Start, &Num);
	for(int i = Start; i < Start + Num; i++)
	{
		int Id;
		CMapItemInfoSettings *pItem = (CMapItemInfoSettings *)Map.GetItem(i, nullptr, &Id);
		int ItemSize = Map.GetItemSize(i);
		if(!pItem || Id != 0)
			continue;

		if(ItemSize < (int)sizeof(CMapItemInfoSettings))
			break;
		if(pItem->m_Version != 1 || pItem->m_Settings >= Map.NumData())
			return false;
		if(pItem->m_Settings < 0)
			break;

		const auto *pSettings = static_cast<const char *>(Map.GetData(pItem->m_Settings));
		const int Size = Map.GetDataSize(pItem->m_Settings);
		if(!ValidMapSettings(pSettings, Size))
		{
			log_error(TOOL_NAME, "Invalid map settings");
			return false;
		}
		ConfigFound = true;
		IOHANDLE Config = pStorage->OpenFile(pConfigName, IOFLAG_WRITE, IStorage::TYPE_ABSOLUTE);
		if(!Config)
		{
			log_error(TOOL_NAME, "Failed to open config '%s' for writing", pConfigName);
			return false;
		}

		bool Written = true;
		for(const char *pLine = pSettings; pLine < pSettings + Size; pLine += str_length(pLine) + 1)
		{
			const auto Length = str_length(pLine);
			Written &= io_write(Config, pLine, Length) == static_cast<unsigned>(Length) && io_write_newline(Config);
		}
		Map.UnloadData(pItem->m_Settings);
		if(io_close(Config) != 0 || !Written)
		{
			log_error(TOOL_NAME, "Failed to write config '%s'", pConfigName);
			return false;
		}
		break;
	}
	Map.Unload();
	if(!ConfigFound)
	{
		(void)fs_remove(pConfigName);
	}
	return true;
}
#include "config_common.h"
