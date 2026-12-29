#ifndef ENGINE_SHARED_QM_RANK_GHOST_H
#define ENGINE_SHARED_QM_RANK_GHOST_H

#include <cstddef>
#include <cstdint>

struct QmRankSpan
{
	const uint8_t *m_pData;
	size_t m_Length;
};

struct QmRankEntryView
{
	QmRankSpan m_Map;
	QmRankSpan m_Time;
	QmRankSpan m_Demo;
	QmRankSpan m_Names;
	QmRankSpan m_Kind;
	QmRankSpan m_Uuid;
	QmRankSpan m_Rev;
	const int32_t *m_pFinishers;
	const int32_t *m_pGhosts;
	size_t m_FinisherCount;
	size_t m_GhostCount;
	int64_t m_Ts;
	int32_t m_Rank;
	int32_t m_Cid;
	int32_t m_Team;
	uint32_t m_Flags;
};

static constexpr uint32_t QM_RANK_ENTRY_HAS_GHOSTS = 1u << 0;
static constexpr uint32_t QM_RANK_ENTRY_KEPT = 1u << 1;

struct QmRankViewEvent
{
	int32_t m_RelTick;
	int32_t m_Type;
	int32_t m_aData[3];
};

struct QmRankViewSwitchState
{
	int32_t m_RelTick;
	int32_t m_HighestSwitchNumber;
	int32_t m_Team;
	uint32_t m_aStatus[8];
};

struct QmRankViewMessage
{
	int32_t m_RelTick;
	int32_t m_Type;
	int32_t m_aData[5];
};

struct QmRankGhostFileInfo
{
	char m_aOwner[16];
	char m_aMap[64];
	int32_t m_NumTicks;
	int32_t m_Time;
};

struct QmRankTeamEntryView
{
	const uint8_t *m_pFilename;
	size_t m_FilenameLength;
	int32_t m_Team;
};

extern "C" {

void *qm_rank_manifest_parse(const uint8_t *pData, size_t DataSize, char *pError, size_t ErrorSize);
size_t qm_rank_manifest_count(const void *pHandle);
bool qm_rank_manifest_entry(const void *pHandle, size_t Index, QmRankEntryView *pOut);
void *qm_rank_manifest_build_list(const void *pHandle, const char *pMap, const char *pQuery, int32_t FirstRank, int32_t LastRank, int32_t SortColumn, int32_t Descending, int32_t DisplayLimit, const char *pSelectedDemo, int32_t SelectedIndex, int32_t *pOutSelectedIndex);
void qm_rank_manifest_free(void *pHandle);
void *qm_rank_manifest_cache_load(const char *pManifestPath, const char *pMetaPath, char *pError, size_t ErrorSize);
size_t qm_rank_manifest_cache_count(const void *pHandle);
bool qm_rank_manifest_cache_entry(const void *pHandle, size_t Index, QmRankEntryView *pOut);
bool qm_rank_manifest_cache_sha256(const void *pHandle, uint8_t *pOutSha256);
int64_t qm_rank_manifest_cache_last_modified(const void *pHandle);
void qm_rank_manifest_cache_free(void *pHandle);
bool qm_rank_manifest_parse_meta(const uint8_t *pData, size_t DataSize, int64_t *pOutLastModified, uint8_t *pOutSha256);
bool qm_rank_manifest_format_meta(int64_t LastModified, const uint8_t *pSha256, char *pOutBuffer, size_t OutSize);
bool qm_rank_download_next_candidate(const char *pCacheDir, char *pOutPath, size_t OutSize);
size_t qm_rank_download_max_concurrent();
bool qm_rank_demo_validate_or_unpack(const char *pPath, char *pError, size_t ErrorSize);
void *qm_rank_view_timeline_parse(const uint8_t *pData, size_t DataSize);
size_t qm_rank_view_timeline_event_count(const void *pHandle);
bool qm_rank_view_timeline_event(const void *pHandle, size_t Index, QmRankViewEvent *pOut);
size_t qm_rank_view_timeline_switch_count(const void *pHandle);
bool qm_rank_view_timeline_switch(const void *pHandle, size_t Index, QmRankViewSwitchState *pOut);
size_t qm_rank_view_timeline_message_count(const void *pHandle);
bool qm_rank_view_timeline_message(const void *pHandle, size_t Index, QmRankViewMessage *pOut);
void qm_rank_view_timeline_free(void *pHandle);
bool qm_rank_view_timeline_write(const QmRankViewEvent *pEvents, size_t EventCount, const QmRankViewSwitchState *pSwitchStates, size_t SwitchCount, const QmRankViewMessage *pMessages, size_t MessageCount, uint8_t **ppData, size_t *pDataSize);
void qm_rank_view_timeline_free_bytes(uint8_t *pData, size_t DataSize);
void *qm_rank_ghost_file_open(const char *pPath, const char *pMap, const uint8_t *pMapSha256, uint32_t MapCrc, bool StrictMap, QmRankGhostFileInfo *pInfo, char *pError, size_t ErrorSize);
bool qm_rank_ghost_read_info(const char *pPath, const char *pMap, const uint8_t *pMapSha256, uint32_t MapCrc, bool StrictMap, QmRankGhostFileInfo *pInfo, char *pError, size_t ErrorSize);
size_t qm_rank_ghost_file_item_count(const void *pHandle);
bool qm_rank_ghost_file_item(const void *pHandle, size_t Index, const uint8_t **ppData, size_t *pSize, uint32_t *pType);
bool qm_rank_ghost_file_item_type(const void *pHandle, size_t Index, uint32_t *pType);
void qm_rank_ghost_file_free(void *pHandle);
bool qm_rank_ghost_encode_chunk(uint32_t ItemType, const uint8_t *pRawItems, size_t ItemCount, size_t ItemSize, uint8_t **ppData, size_t *pDataSize, char *pError, size_t ErrorSize);
void qm_rank_ghost_free_bytes(uint8_t *pData, size_t DataSize);
void *qm_rank_team_metadata_parse(const uint8_t *pData, size_t DataSize, char *pError, size_t ErrorSize);
size_t qm_rank_team_metadata_count(const void *pHandle);
bool qm_rank_team_metadata_entry(const void *pHandle, size_t Index, QmRankSpan *pFilename, int32_t *pTeam);
void qm_rank_team_metadata_free(void *pHandle);
bool qm_rank_team_metadata_write(const QmRankTeamEntryView *pEntries, size_t Count, uint8_t **ppData, size_t *pDataSize);
void qm_rank_team_metadata_free_bytes(uint8_t *pData, size_t DataSize);
}

#endif
