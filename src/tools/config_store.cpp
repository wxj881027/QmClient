#include <base/io.h>
#include <base/log.h>
#include <base/str.h>

#include <engine/shared/linereader.h>
#include <engine/shared/map.h>
#include <engine/storage.h>

static constexpr const char *const TOOL_NAME = "config_store";

static bool Process(IStorage *pStorage, const char *pMapName, const char *pConfigName)
{
	CLineReader LineReader;
	if(!LineReader.OpenFile(pStorage->OpenFile(pConfigName, IOFLAG_READ, IStorage::TYPE_ABSOLUTE)))
	{
		log_error(TOOL_NAME, "Failed to import settings from '%s': failed to open config for reading", pConfigName);
		return false;
	}

	CMap Map(pStorage);
	if(!Map.Load(pMapName, IStorage::TYPE_ABSOLUTE))
	{
		log_error(TOOL_NAME, "Failed to import settings from '%s': failed to open map '%s' for reading", pConfigName, pMapName);
		return false;
	}

	CDataFileWriter Writer;
	const auto Result = Map.PrepareSettingsImport(LineReader, Writer);
	if(Result == CMap::ESettingsImport::UNCHANGED)
	{
		log_info(TOOL_NAME, "Configs coincide, not updating map");
		return true;
	}
	if(Result == CMap::ESettingsImport::FAILED)
	{
		log_error(TOOL_NAME, "Failed to prepare settings import from '%s' into '%s'", pConfigName, pMapName);
		return false;
	}
	Map.Unload();

	char aTemp[IO_MAX_PATH_LENGTH];
	if(str_length(pMapName) + 16 >= (int)sizeof(aTemp) ||
		!Writer.Open(pStorage, IStorage::FormatTmpPath(aTemp, sizeof(aTemp), pMapName), IStorage::TYPE_ABSOLUTE))
	{
		log_error(TOOL_NAME, "Failed to open temporary map for '%s' for writing", pMapName);
		return false;
	}
	if(!Writer.Finish() || !pStorage->RenameFile(aTemp, pMapName, IStorage::TYPE_ABSOLUTE, false))
	{
		pStorage->RemoveFile(aTemp, IStorage::TYPE_ABSOLUTE);
		log_error(TOOL_NAME, "Failed to write map '%s'", pMapName);
		return false;
	}
	log_info(TOOL_NAME, "Imported settings from '%s' into '%s'", pConfigName, pMapName);
	return true;
}
#include "config_common.h"
