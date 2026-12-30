#include "map_library_component.h"

#include <base/log.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/client/gameclient.h>

#include <cstdlib>
#include <memory>
#include <utility>

static constexpr int64_t MAP_CATEGORY_CACHE_SAVE_DELAY_SEC = 5;
static constexpr int64_t MAP_NOTES_SAVE_DELAY_SEC = 5;

void CQmMapLibrary::OnInit()
{
	LoadMapCategoryCache();
	LoadMapNotes();
	LoadMapHistory();
}

void CQmMapLibrary::OnShutdown()
{
	EndMapHistorySession(true);
	if(m_MapHistoryDirty)
		SaveMapHistory();
	if(m_MapNotesDirty)
		SaveMapNotes();
}

void CQmMapLibrary::OnConsoleInit()
{
	Console()->Register("add_favorite_map", "s[map_name]", CFGFLAG_CLIENT, ConAddFavoriteMap, this, "Add a map to favorites");
	Console()->Register("remove_favorite_map", "s[map_name]", CFGFLAG_CLIENT, ConRemoveFavoriteMap, this, "Remove a map from favorites");
	Console()->Register("clear_favorite_maps", "", CFGFLAG_CLIENT, ConClearFavoriteMaps, this, "Clear all favorite maps");
	ConfigManager()->RegisterCallback(ConfigSaveFavoriteMaps, this);
}

void CQmMapLibrary::OnUpdate()
{
	UpdateMapHistorySession();
	MaybeSaveMapCategoryCache();
	MaybeSaveMapNotes();
}

void CQmMapLibrary::OnStateChange(int NewState, int OldState)
{
	if(NewState != IClient::STATE_ONLINE)
	{
		EndMapHistorySession(true);
		m_MapHistorySuppressedMapId.clear();
	}
}

void CQmMapLibrary::OnMessage(int MsgType, void *pRawMsg)
{
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
		return;

	if(MsgType == NETMSGTYPE_SV_KILLMSG)
	{
		CNetMsg_Sv_KillMsg *pMsg = (CNetMsg_Sv_KillMsg *)pRawMsg;
		HandleMapHistoryDeath(pMsg->m_Victim);
	}
	else if(MsgType == NETMSGTYPE_SV_KILLMSGTEAM)
	{
		CNetMsg_Sv_KillMsgTeam *pMsg = (CNetMsg_Sv_KillMsgTeam *)pRawMsg;
		HandleMapHistoryTeamDeath(pMsg->m_Team);
	}
	else if(MsgType == NETMSGTYPE_SV_RACEFINISH)
	{
		CNetMsg_Sv_RaceFinish *pMsg = (CNetMsg_Sv_RaceFinish *)pRawMsg;
		HandleMapHistoryFinish(pMsg->m_ClientId, pMsg->m_Time);
	}
}

bool CQmMapLibrary::IsFavoriteMap(const char *pMapName) const
{
	if(!pMapName || pMapName[0] == '\0')
		return false;
	return m_FavoriteMaps.Entries().contains(std::string(pMapName));
}

void CQmMapLibrary::AddFavoriteMap(const char *pMapName)
{
	if(!pMapName || pMapName[0] == '\0')
		return;
	char aCommand[IConsole::CMDLINE_LENGTH];
	if(!qm_tclient_map_data::FormatFavoriteCommand(pMapName, aCommand))
	{
		log_warn("qmclient", "Map name could not be saved as a favorite map command");
		return;
	}
	m_FavoriteMaps.Add(pMapName);
	// 启动恢复收藏会复用本方法，成功路径不打 info 避免启动期刷屏。
	log_debug("qmclient", "Added favorite map: %s", pMapName);
}

void CQmMapLibrary::RemoveFavoriteMap(const char *pMapName)
{
	if(!pMapName || pMapName[0] == '\0')
		return;
	const std::string Name(pMapName);
	m_FavoriteMaps.Remove(Name);
	log_debug("qmclient", "Removed favorite map: %s", Name.c_str());
}

void CQmMapLibrary::ClearFavoriteMaps()
{
	m_FavoriteMaps.Clear();
	log_info("qmclient", "Cleared all favorite maps");
}

void CQmMapLibrary::ConAddFavoriteMap(IConsole::IResult *pResult, void *pUserData)
{
	static_cast<CQmMapLibrary *>(pUserData)->AddFavoriteMap(pResult->GetString(0));
}

void CQmMapLibrary::ConRemoveFavoriteMap(IConsole::IResult *pResult, void *pUserData)
{
	static_cast<CQmMapLibrary *>(pUserData)->RemoveFavoriteMap(pResult->GetString(0));
}

void CQmMapLibrary::ConClearFavoriteMaps(IConsole::IResult *pResult, void *pUserData)
{
	static_cast<CQmMapLibrary *>(pUserData)->ClearFavoriteMaps();
}

void CQmMapLibrary::ConfigSaveFavoriteMaps(IConfigManager *pConfigManager, void *pUserData)
{
	CQmMapLibrary *pThis = static_cast<CQmMapLibrary *>(pUserData);
	char aBuf[IConsole::CMDLINE_LENGTH];
	for(const auto &Map : pThis->GetFavoriteMaps())
	{
		if(!qm_tclient_map_data::FormatFavoriteCommand(Map.c_str(), aBuf))
		{
			pConfigManager->MarkSaveFailed();
			return;
		}
		pConfigManager->WriteLine(aBuf);
	}
}

// ==================== Map category cache ====================

void CQmMapLibrary::LoadMapCategoryCache()
{
	void *pFileData = nullptr;
	unsigned FileSize = 0;
	if(!Storage()->ReadFile(qm_tclient_map_data::CATEGORIES.m_pPath, IStorage::TYPE_SAVE, &pFileData, &FileSize))
		return;

	json_settings JsonSettings{};
	char aError[256];
	json_value *pJson = JsonParseEx(&JsonSettings, static_cast<json_char *>(pFileData), FileSize, aError);
	free(pFileData);

	if(pJson == nullptr)
	{
		log_error("qmclient", "map category cache json parse error: %s", aError);
		return;
	}

	if(pJson->type != json_object)
	{
		json_value_free(pJson);
		return;
	}

	const json_value *pMaps = json_object_get(pJson, qm_tclient_map_data::CATEGORIES.m_pKey);
	const json_value *pMapObject = (pMaps && pMaps->type == json_object) ? pMaps : pJson;
	if(pMapObject->type == json_object)
	{
		m_MapCategoryCache.clear();
		for(unsigned i = 0; i < pMapObject->u.object.length; ++i)
		{
			const char *pMapName = pMapObject->u.object.values[i].name;
			const json_value *pCategoryValue = pMapObject->u.object.values[i].value;
			if(!pMapName || !pCategoryValue || pCategoryValue->type != json_string)
				continue;
			if(pMapObject == pJson && str_comp(pMapName, "version") == 0)
				continue;
			const char *pCategoryKey = json_string_get(pCategoryValue);
			if(!pCategoryKey || pCategoryKey[0] == '\0')
				continue;
			m_MapCategoryCache.emplace(pMapName, pCategoryKey);
		}
	}

	json_value_free(pJson);
	m_MapCategoryCacheDirty = false;
	m_MapCategoryCacheNextSave = 0;
}

void CQmMapLibrary::SaveMapCategoryCache()
{
	if(!qm_tclient_map_data::Save(*Storage(), qm_tclient_map_data::CATEGORIES, m_MapCategoryCache, m_MapCategoryCacheDirty))
	{
		log_error("qmclient", "map category cache save failed; previous cache and pending changes retained");
		m_MapCategoryCacheNextSave = time_get() + time_freq() * MAP_CATEGORY_CACHE_SAVE_DELAY_SEC;
		return;
	}
	m_MapCategoryCacheNextSave = 0;
}

void CQmMapLibrary::MaybeSaveMapCategoryCache()
{
	if(!m_MapCategoryCacheDirty)
		return;

	// Avoid synchronous disk writes during active gameplay frames.
	if(Client()->State() == IClient::STATE_ONLINE && !GameClient()->m_Menus.IsActive())
		return;

	if(m_MapCategoryCacheNextSave == 0)
		m_MapCategoryCacheNextSave = time_get() + time_freq() * MAP_CATEGORY_CACHE_SAVE_DELAY_SEC;
	if(time_get() >= m_MapCategoryCacheNextSave)
		SaveMapCategoryCache();
}

const char *CQmMapLibrary::GetCachedMapCategoryKey(const char *pMapName) const
{
	if(!pMapName || pMapName[0] == '\0')
		return nullptr;
	const auto It = m_MapCategoryCache.find(pMapName);
	if(It == m_MapCategoryCache.end() || It->second.empty())
		return nullptr;
	return It->second.c_str();
}

void CQmMapLibrary::UpdateMapCategoryCache(const char *pMapName, const char *pCategoryKey)
{
	if(!pMapName || pMapName[0] == '\0' || !pCategoryKey || pCategoryKey[0] == '\0')
		return;

	bool Updated = false;
	auto It = m_MapCategoryCache.find(pMapName);
	if(It == m_MapCategoryCache.end())
	{
		m_MapCategoryCache.emplace(pMapName, pCategoryKey);
		Updated = true;
	}
	else if(It->second != pCategoryKey)
	{
		It->second = pCategoryKey;
		Updated = true;
	}

	if(Updated && !m_MapCategoryCacheDirty)
	{
		m_MapCategoryCacheDirty = true;
		m_MapCategoryCacheNextSave = time_get() + time_freq() * MAP_CATEGORY_CACHE_SAVE_DELAY_SEC;
	}
}

// ==================== Map notes ====================

void CQmMapLibrary::LoadMapNotes()
{
	void *pFileData = nullptr;
	unsigned FileSize = 0;
	if(!Storage()->ReadFile(qm_tclient_map_data::NOTES.m_pPath, IStorage::TYPE_SAVE, &pFileData, &FileSize))
		return;

	json_settings JsonSettings{};
	char aError[256];
	json_value *pJson = JsonParseEx(&JsonSettings, static_cast<json_char *>(pFileData), FileSize, aError);
	free(pFileData);

	if(pJson == nullptr)
	{
		log_error("qmclient", "map notes json parse error: %s", aError);
		return;
	}

	if(pJson->type != json_object)
	{
		json_value_free(pJson);
		return;
	}

	const json_value *pNotes = json_object_get(pJson, qm_tclient_map_data::NOTES.m_pKey);
	const json_value *pNotesObject = (pNotes && pNotes->type == json_object) ? pNotes : pJson;
	if(pNotesObject->type == json_object)
	{
		m_MapNotes.clear();
		for(unsigned i = 0; i < pNotesObject->u.object.length; ++i)
		{
			const char *pMapName = pNotesObject->u.object.values[i].name;
			const json_value *pNoteValue = pNotesObject->u.object.values[i].value;
			if(!pMapName || !pNoteValue || pNoteValue->type != json_string)
				continue;
			if(pNotesObject == pJson && str_comp(pMapName, "version") == 0)
				continue;
			const char *pNote = json_string_get(pNoteValue);
			if(!pNote || pNote[0] == '\0')
				continue;
			m_MapNotes.emplace(pMapName, pNote);
		}
	}

	json_value_free(pJson);
	m_MapNotesDirty = false;
	m_MapNotesNextSave = 0;
}

void CQmMapLibrary::SaveMapNotes()
{
	if(!qm_tclient_map_data::Save(*Storage(), qm_tclient_map_data::NOTES, m_MapNotes, m_MapNotesDirty))
	{
		log_error("qmclient", "map notes save failed; previous notes and pending changes retained");
		m_MapNotesNextSave = time_get() + time_freq() * MAP_NOTES_SAVE_DELAY_SEC;
		return;
	}
	m_MapNotesNextSave = 0;
}

void CQmMapLibrary::MaybeSaveMapNotes()
{
	if(!m_MapNotesDirty)
		return;

	// Avoid synchronous disk writes during active gameplay frames.
	if(Client()->State() == IClient::STATE_ONLINE && !GameClient()->m_Menus.IsActive())
		return;

	if(m_MapNotesNextSave == 0)
		m_MapNotesNextSave = time_get() + time_freq() * MAP_NOTES_SAVE_DELAY_SEC;
	if(time_get() >= m_MapNotesNextSave)
		SaveMapNotes();
}

const char *CQmMapLibrary::GetMapNote(const char *pMapName) const
{
	if(!pMapName || pMapName[0] == '\0')
		return nullptr;
	const auto It = m_MapNotes.find(pMapName);
	if(It == m_MapNotes.end() || It->second.empty())
		return nullptr;
	return It->second.c_str();
}

void CQmMapLibrary::SetMapNote(const char *pMapName, const char *pNote)
{
	if(!pMapName || pMapName[0] == '\0')
		return;

	bool Updated = false;
	const bool HasNote = pNote && pNote[0] != '\0';
	auto It = m_MapNotes.find(pMapName);
	if(!HasNote)
	{
		if(It != m_MapNotes.end())
		{
			m_MapNotes.erase(It);
			Updated = true;
		}
	}
	else if(It == m_MapNotes.end())
	{
		m_MapNotes.emplace(pMapName, pNote);
		Updated = true;
	}
	else if(It->second != pNote)
	{
		It->second = pNote;
		Updated = true;
	}

	if(Updated && !m_MapNotesDirty)
	{
		m_MapNotesDirty = true;
		m_MapNotesNextSave = time_get() + time_freq() * MAP_NOTES_SAVE_DELAY_SEC;
	}
}

// ==================== Map play history ====================

void CQmMapLibrary::LoadMapHistory()
{
	char aError[256] = "";
	switch(qm_map_history_storage::Load(Storage(), m_MapHistory, g_Config.m_QmAutoSaveHistoryCount, m_MapHistoryDirty, aError, sizeof(aError)))
	{
	case qm_map_history_storage::ELoadResult::READ_FAILED:
		log_error("qmclient", "map history read failed; previous history retained");
		break;
	case qm_map_history_storage::ELoadResult::PARSE_FAILED:
		log_error("qmclient", "map history json parse error: %s", aError);
		break;
	default:
		++m_MapHistoryRevision;
		break;
	}
}

void CQmMapLibrary::SaveMapHistory()
{
	if(!qm_map_history_storage::Save(Storage(), m_MapHistory, m_MapHistoryDirty))
		log_error("qmclient", "map history save failed; previous history and pending changes retained");
}

void CQmMapLibrary::MarkMapHistoryDirty()
{
	const size_t OldSize = m_MapHistory.Size();
	m_MapHistory.ApplyLimit(g_Config.m_QmAutoSaveHistoryCount);
	++m_MapHistoryRevision;
	m_MapHistoryDirty = true;
	if(m_MapHistory.Size() != OldSize)
		log_info("qmclient", "Trimmed map history to %d entries", g_Config.m_QmAutoSaveHistoryCount);
}

bool CQmMapLibrary::TryCurrentMapHistoryId(std::string &Output) const
{
	const char *pMapName = Client()->GetCurrentMap();
	const char *pMapPath = pMapName && pMapName[0] ? Client()->GetCurrentMapPath() : nullptr;
	return QmMapHistory::TrySessionMapId(pMapName, pMapPath, Output);
}

int64_t CQmMapLibrary::CurrentMapHistoryPlayTimeMs() const
{
	if(!m_MapHistorySession.Active() || m_MapHistorySession.StartTime() <= 0)
		return 0;
	const int64_t Elapsed = time_get() - m_MapHistorySession.StartTime();
	if(Elapsed <= 0)
		return 0;
	// 时间源固定为纳秒，先约去换算因子，避免长期会话先乘1000溢出。
	return Elapsed / (time_freq() / 1000);
}

void CQmMapLibrary::TouchMapHistoryPlayTime()
{
	if(!m_MapHistorySession.Active() || m_MapHistorySession.MapId().empty())
		return;
	m_MapHistory.UpdatePlayTime(m_MapHistorySession.MapId(), CurrentMapHistoryPlayTimeMs());
}

void CQmMapLibrary::EndMapHistorySession(bool SaveNow)
{
	if(!m_MapHistorySession.Active())
		return;
	TouchMapHistoryPlayTime();
	m_MapHistorySession.Reset();
	MarkMapHistoryDirty();
	if(SaveNow)
		SaveMapHistory();
}

void CQmMapLibrary::UpdateMapHistorySession()
{
	if(g_Config.m_QmAutoSaveHistoryCount <= 0 || Client()->State() != IClient::STATE_ONLINE)
	{
		EndMapHistorySession(true);
		return;
	}

	const char *pMapName = Client()->GetCurrentMap();
	if(!pMapName || !pMapName[0])
	{
		EndMapHistorySession(true);
		return;
	}
	const char *pMapPath = Client()->GetCurrentMapPath();
	const auto Current = QmMapHistory::SessionMapIdView(pMapName, pMapPath);
	if(!m_MapHistorySuppressedMapId.empty() && Current.Matches(m_MapHistorySuppressedMapId))
		return;
	if(m_MapHistorySession.Active() && Current.Matches(m_MapHistorySession.MapId()))
	{
		if(!m_MapHistorySuppressedMapId.empty())
			m_MapHistorySuppressedMapId.clear();
		TouchMapHistoryPlayTime();
		return;
	}

	std::string MapId;
	if(!QmMapHistory::TrySessionMapId(pMapName, pMapPath, MapId))
	{
		EndMapHistorySession(true);
		return;
	}
	m_MapHistorySuppressedMapId.clear();
	EndMapHistorySession(true);

	char aDate[32];
	str_timestamp_format(aDate, sizeof(aDate), "%Y-%m-%d");
	if(m_MapHistorySession.TryStart(m_MapHistory, pMapName, std::move(MapId), time_timestamp(), aDate, []() noexcept { return time_get(); }))
		MarkMapHistoryDirty();
}

void CQmMapLibrary::HandleMapHistoryDeath(int ClientId)
{
	if(g_Config.m_QmAutoSaveHistoryCount <= 0 || !m_MapHistorySession.Active() || ClientId < 0)
		return;

	const bool OwnMain = ClientId == GameClient()->m_aLocalIds[0];
	const bool OwnDummy = Client()->DummyConnected() && ClientId == GameClient()->m_aLocalIds[1];
	if(!OwnMain && !OwnDummy)
		return;

	if(m_MapHistory.AddDeath(m_MapHistorySession.MapId()))
		MarkMapHistoryDirty();
}

void CQmMapLibrary::HandleMapHistoryTeamDeath(int Team)
{
	if(g_Config.m_QmAutoSaveHistoryCount <= 0 || !m_MapHistorySession.Active())
		return;

	for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
	{
		if(Dummy == 1 && !Client()->DummyConnected())
			continue;
		const int ClientId = GameClient()->m_aLocalIds[Dummy];
		if(ClientId >= 0 && GameClient()->m_Teams.Team(ClientId) == Team)
		{
			if(m_MapHistory.AddDeath(m_MapHistorySession.MapId()))
				MarkMapHistoryDirty();
			return;
		}
	}
}

void CQmMapLibrary::HandleMapHistoryFinish(int ClientId, int FinishTimeMs)
{
	if(g_Config.m_QmAutoSaveHistoryCount <= 0 || !m_MapHistorySession.Active() || ClientId < 0 || ClientId >= MAX_CLIENTS)
		return;

	bool OwnFinish = false;
	for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
	{
		if(Dummy == 1 && !Client()->DummyConnected())
			continue;
		const int LocalId = GameClient()->m_aLocalIds[Dummy];
		if(LocalId < 0)
			continue;
		if(ClientId == LocalId)
		{
			OwnFinish = true;
			break;
		}
		const int LocalTeam = GameClient()->m_Teams.Team(LocalId);
		if(GameClient()->m_GameInfo.m_DDRaceTeam && LocalTeam > TEAM_FLOCK && GameClient()->m_Teams.Team(ClientId) == LocalTeam)
		{
			OwnFinish = true;
			break;
		}
	}

	if(!OwnFinish)
		return;

	m_MapHistory.MarkFinished(m_MapHistorySession.MapId(), FinishTimeMs, CurrentMapHistoryPlayTimeMs());
	MarkMapHistoryDirty();
	SaveMapHistory();
}

void CQmMapLibrary::RemoveMapHistoryRecord(const char *pMapId)
{
	if(pMapId == nullptr || pMapId[0] == '\0')
		return;
	std::string CurrentMapId;
	if(Client()->State() == IClient::STATE_ONLINE && !TryCurrentMapHistoryId(CurrentMapId))
		return;
	// pMapId可能借用待删除的记录，删除后不再读取它。
	const bool SuppressCurrent = !CurrentMapId.empty() && CurrentMapId == pMapId;
	const bool EndSession = m_MapHistorySession.MapId() == pMapId;
	if(m_MapHistory.Remove(pMapId))
	{
		++m_MapHistoryRevision;
		if(SuppressCurrent)
			m_MapHistorySuppressedMapId.swap(CurrentMapId);
		if(EndSession)
			m_MapHistorySession.Reset();
		m_MapHistoryDirty = true;
		SaveMapHistory();
	}
}

void CQmMapLibrary::ClearFinishedMapHistory()
{
	if(m_MapHistory.ClearFinished() > 0)
	{
		++m_MapHistoryRevision;
		m_MapHistoryDirty = true;
		SaveMapHistory();
	}
}

void CQmMapLibrary::ClearAllMapHistory()
{
	std::string SuppressedMapId;
	if(Client()->State() == IClient::STATE_ONLINE && !TryCurrentMapHistoryId(SuppressedMapId))
		return;
	m_MapHistory.Clear();
	++m_MapHistoryRevision;
	m_MapHistorySession.Reset();
	m_MapHistorySuppressedMapId.swap(SuppressedMapId);
	m_MapHistoryDirty = true;
	SaveMapHistory();
}
