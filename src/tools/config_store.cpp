#include <base/io.h>
#include <base/log.h>
#include <base/mem.h>
#include <base/str.h>

#include <engine/shared/datafile.h>
#include <engine/shared/linereader.h>
#include <engine/shared/map.h>
#include <engine/storage.h>

#include <game/mapitems.h>

#include <algorithm>
#include <vector>

static constexpr const char *const TOOL_NAME = "config_store";

static void Process(IStorage *pStorage, const char *pMapName, const char *pConfigName)
{
	CLineReader LineReader;
	if(!LineReader.OpenFile(pStorage->OpenFile(pConfigName, IOFLAG_READ, IStorage::TYPE_ABSOLUTE)))
	{
		log_error(TOOL_NAME, "Failed to import settings from '%s': failed to open config for reading", pConfigName);
		return;
	}

	std::vector<const char *> vpLines;
	int TotalLength = 0;
	while(const char *pLine = LineReader.Get())
	{
		vpLines.push_back(pLine);
		TotalLength += str_length(pLine) + 1;
	}

	CMap Map(pStorage);
	if(!Map.Load(pMapName, IStorage::TYPE_ABSOLUTE))
	{
		log_error(TOOL_NAME, "Failed to import settings from '%s': failed to open map '%s' for reading", pConfigName, pMapName);
		return;
	}

	char *pSettings = (char *)malloc(std::max(1, TotalLength));
	int Offset = 0;
	for(const char *pLine : vpLines)
	{
		int Length = str_length(pLine) + 1;
		mem_copy(pSettings + Offset, pLine, Length);
		Offset += Length;
	}

	CDataFileWriter Writer;

	int SettingsIndex = Map.NumData();
	bool FoundInfo = false;
	for(int i = 0; i < Map.NumItems(); i++)
	{
		int Type, Id;
		CUuid Uuid;
		int *pItem = (int *)Map.GetReader()->GetItem(i, &Type, &Id, &Uuid);
		if(Type == ITEMTYPE_EX)
			continue;
		int Size = Map.GetItemSize(i);
		CMapItemInfoSettings MapInfo;
		if(Type == MAPITEMTYPE_INFO && Id == 0)
		{
			FoundInfo = true;
			CMapItemInfoSettings *pInfo = (CMapItemInfoSettings *)pItem;
			if(Size >= (int)sizeof(CMapItemInfoSettings))
			{
				MapInfo = *pInfo;
				pItem = (int *)&MapInfo;
				Size = sizeof(MapInfo);
				if(pInfo->m_Settings > -1)
				{
					SettingsIndex = pInfo->m_Settings;
					char *pMapSettings = (char *)Map.GetData(SettingsIndex);
					int DataSize = Map.GetDataSize(SettingsIndex);
					if(DataSize == TotalLength && mem_comp(pSettings, pMapSettings, DataSize) == 0)
					{
						log_info(TOOL_NAME, "Configs coincide, not updating map");
						free(pSettings);
						return;
					}
					Map.UnloadData(pInfo->m_Settings);
				}
				else
				{
					MapInfo = *pInfo;
					MapInfo.m_Settings = SettingsIndex;
					pItem = (int *)&MapInfo;
					Size = sizeof(MapInfo);
				}
			}
			else
			{
				*(CMapItemInfo *)&MapInfo = *(CMapItemInfo *)pInfo;
				MapInfo.m_Settings = SettingsIndex;
				pItem = (int *)&MapInfo;
				Size = sizeof(MapInfo);
			}
		}
		Writer.AddItem(Type, Id, Size, pItem, &Uuid);
	}

	if(!FoundInfo)
	{
		CMapItemInfoSettings Info;
		Info.m_Version = 1;
		Info.m_Author = -1;
		Info.m_MapVersion = -1;
		Info.m_Credits = -1;
		Info.m_License = -1;
		Info.m_Settings = SettingsIndex;
		Writer.AddItem(MAPITEMTYPE_INFO, 0, sizeof(Info), &Info);
	}

	for(int i = 0; i < Map.NumData() || i == SettingsIndex; i++)
	{
		if(i == SettingsIndex)
		{
			Writer.AddData(TotalLength, pSettings);
			continue;
		}
		unsigned char *pData = (unsigned char *)Map.GetData(i);
		int Size = Map.GetDataSize(i);
		Writer.AddData(Size, pData);
		Map.UnloadData(i);
	}

	free(pSettings);
	Map.Unload();

	if(!Writer.Open(pStorage, pMapName))
	{
		log_error(TOOL_NAME, "Failed to import settings from '%s': failed to open map '%s' for writing", pConfigName, pMapName);
		return;
	}
	if(!Writer.Finish())
	{
		log_error(TOOL_NAME, "Failed to write map '%s'", pMapName);
		return;
	}
	log_info(TOOL_NAME, "Imported settings from '%s' into '%s'", pConfigName, pMapName);
}
#include "config_common.h"
