#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_GHOST_TEAM_METADATA_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_GHOST_TEAM_METADATA_H

#include <base/str.h>
#include <base/system.h>

#include <engine/shared/qm_rank_ghost.h>
#include <engine/storage.h>

#include <string>
#include <vector>

// 影子队伍 sidecar：.gho 的二进制格式保持不变，队伍信息只作为同目录/同前缀的
// 可丢失元数据读取。旧缓存没有这份文件时，旁观面板按“未知队伍”处理。
struct SGhostTeamEntry
{
	std::string m_Filename;
	int m_Team = -1;
};

inline const char *QmGhostTeamMetadataName()
{
	return "teams.qmtm";
}

inline std::string QmGhostBasename(const char *pPath)
{
	if(pPath == nullptr)
		return {};
	const char *pSlash = str_rchr(pPath, '/');
	const char *pBackslash = str_rchr(pPath, '\\');
	const char *pName = pPath;
	if(pSlash != nullptr)
		pName = pSlash + 1;
	if(pBackslash != nullptr && pBackslash + 1 > pName)
		pName = pBackslash + 1;
	return pName;
}

inline std::string QmGhostTeamMetadataForSingleFile(const char *pGhostPath)
{
	std::string Path = pGhostPath != nullptr ? pGhostPath : "";
	if(Path.size() > 4 && str_endswith_nocase(Path.c_str(), ".gho"))
		Path.resize(Path.size() - 4);
	Path += ".qmtm";
	return Path;
}

inline int QmGhostTeamForFile(const std::vector<SGhostTeamEntry> &vEntries, const std::string &Filename)
{
	for(const SGhostTeamEntry &Entry : vEntries)
	{
		if(str_comp_nocase(Entry.m_Filename.c_str(), Filename.c_str()) == 0)
			return Entry.m_Team;
	}
	return -1;
}

inline bool QmWriteGhostTeamMetadata(IStorage *pStorage, const char *pPath, const std::vector<SGhostTeamEntry> &vEntries)
{
	if(pStorage == nullptr || pPath == nullptr || pPath[0] == '\0')
		return false;

	std::vector<QmRankTeamEntryView> vViews;
	try
	{
		vViews.reserve(vEntries.size());
		for(const SGhostTeamEntry &Entry : vEntries)
			vViews.push_back({reinterpret_cast<const uint8_t *>(Entry.m_Filename.data()), Entry.m_Filename.size(), Entry.m_Team});
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
	uint8_t *pData = nullptr;
	size_t DataSize = 0;
	if(!qm_rank_team_metadata_write(vViews.empty() ? nullptr : vViews.data(), vViews.size(), &pData, &DataSize) || pData == nullptr)
		return false;

	char aTmpPath[IO_MAX_PATH_LENGTH];
	str_format(aTmpPath, sizeof(aTmpPath), "%s.tmp_%d", pPath, pid());
	pStorage->RemoveFile(aTmpPath, IStorage::TYPE_SAVE);
	IOHANDLE File = pStorage->OpenFile(aTmpPath, IOFLAG_WRITE, IStorage::TYPE_SAVE);
	bool Ok = File != nullptr;
	if(File != nullptr)
	{
		Ok = io_write(File, pData, static_cast<unsigned>(DataSize)) == DataSize && io_flush(File) == 0 && io_error(File) == 0;
		Ok = io_close(File) == 0 && Ok;
	}
	qm_rank_team_metadata_free_bytes(pData, DataSize);
	if(!Ok || !pStorage->RenameFile(aTmpPath, pPath, IStorage::TYPE_SAVE))
	{
		pStorage->RemoveFile(aTmpPath, IStorage::TYPE_SAVE);
		return false;
	}
	return true;
}

inline bool QmReadGhostTeamMetadata(IStorage *pStorage, const char *pPath, std::vector<SGhostTeamEntry> &vEntries)
{
	vEntries.clear();
	if(pStorage == nullptr || pPath == nullptr || !pStorage->FileExists(pPath, IStorage::TYPE_SAVE))
		return false;
	IOHANDLE File = pStorage->OpenFile(pPath, IOFLAG_READ, IStorage::TYPE_SAVE);
	if(File == nullptr)
		return false;
	const int64_t Length = io_length(File);
	if(Length <= 0 || Length > 1024 * 1024)
	{
		io_close(File);
		return false;
	}

	std::string Content((size_t)Length, '\0');
	const bool ReadOk = io_read(File, Content.data(), (unsigned)Content.size()) == (unsigned)Content.size();
	io_close(File);
	if(!ReadOk)
		return false;

	char aError[256];
	void *pHandle = qm_rank_team_metadata_parse(reinterpret_cast<const uint8_t *>(Content.data()), Content.size(), aError, sizeof(aError));
	if(pHandle == nullptr)
		return false;
	const size_t Count = qm_rank_team_metadata_count(pHandle);
	try
	{
		vEntries.reserve(Count);
		for(size_t i = 0; i < Count; i++)
		{
			QmRankSpan Filename{};
			int32_t Team = -1;
			if(!qm_rank_team_metadata_entry(pHandle, i, &Filename, &Team))
				break;
			vEntries.push_back({std::string(reinterpret_cast<const char *>(Filename.m_pData), Filename.m_Length), Team});
		}
	}
	catch(const std::bad_alloc &)
	{
		vEntries.clear();
		qm_rank_team_metadata_free(pHandle);
		return false;
	}
	qm_rank_team_metadata_free(pHandle);
	return true;
}

#endif
