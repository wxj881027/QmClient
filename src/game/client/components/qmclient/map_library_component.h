#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_LIBRARY_COMPONENT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_LIBRARY_COMPONENT_H

#include <base/io.h>
#include <base/str.h>

#include <engine/shared/console.h>
#include <engine/shared/json.h>
#include <engine/shared/jsonwriter.h>
#include <engine/shared/qm_storage_layout.h>
#include <engine/storage.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/map_history_session.h>
#include <game/client/components/qmclient/map_history_storage.h>
#include <game/client/components/tclient/map_history.h>

#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace qm_tclient_map_data
{
	struct SFile
	{
		const char *m_pPath;
		const char *m_pKey;
	};

	inline constexpr SFile NOTES{qm_storage::MAP_NOTES_FILE, "notes"};
	inline constexpr SFile CATEGORIES{qm_storage::MAP_CATEGORIES_FILE, "maps"};

	// 浏览器按成员变化更新可见行。重复添加和移除不存在的地图都保持原修订号。
	class CFavoriteMaps
	{
		std::set<std::string> m_Maps;
		uint64_t m_Revision = 0;

	public:
		const std::set<std::string> &Entries() const { return m_Maps; }
		uint64_t Revision() const { return m_Revision; }

		void Add(const char *pMapName)
		{
			if(m_Maps.emplace(pMapName).second)
				++m_Revision;
		}

		void Remove(const std::string &Name)
		{
			if(m_Maps.erase(Name))
				++m_Revision;
		}

		void Clear()
		{
			if(!m_Maps.empty())
			{
				m_Maps.clear();
				++m_Revision;
			}
		}
	};

	inline bool FormatFavoriteCommand(const char *pMapName, char (&aLine)[IConsole::CMDLINE_LENGTH])
	{
		if(!str_utf8_check(pMapName))
			return false;
		constexpr char PREFIX[] = "add_favorite_map \"";
		size_t Length = sizeof(PREFIX) + 1;
		for(const char *pChar = pMapName; *pChar; ++pChar)
		{
			if(static_cast<unsigned char>(*pChar) < ' ' && *pChar != '\t')
				return false;
			Length += (*pChar == '"' || *pChar == '\\') ? 2 : 1;
			if(Length > sizeof(aLine))
				return false;
		}
		str_copy(aLine, PREFIX);
		char *pEnd = aLine + sizeof(PREFIX) - 1;
		str_escape(&pEnd, pMapName, aLine + sizeof(aLine) - 1);
		*pEnd++ = '"';
		*pEnd = '\0';
		return true;
	}

	inline bool Save(IStorage &Storage, const SFile &File, const std::unordered_map<std::string, std::string> &Entries, bool &Dirty) noexcept
	try
	{
		char aCandidate[IO_MAX_PATH_LENGTH];
		IStorage::FormatTmpPath(aCandidate, sizeof(aCandidate), File.m_pPath);
		char aRoot[IO_MAX_PATH_LENGTH] = "";
		Storage.GetCompletePath(IStorage::TYPE_SAVE, "", aRoot, sizeof(aRoot));
		if(str_length(aRoot) + str_length(aCandidate) >= IO_MAX_PATH_LENGTH)
			return false;
		qm_storage::EnsureFolder(&Storage, qm_storage::STATE_MAPS_DIR);
		qm_map_history_storage::STemporaryFile Candidate{Storage, aCandidate};
		std::unique_ptr<void, decltype(&io_close)> pFile(Storage.OpenFile(aCandidate, IOFLAG_WRITE | IOFLAG_EXCLUSIVE, IStorage::TYPE_SAVE), io_close);
		if(!pFile)
			return false;
		Candidate.m_Owned = true;
		CJsonFileWriter Writer(pFile.get());
		// Writer 构造成功后才接管关闭责任，构造失败时仍由 pFile 关闭。
		std::ignore = pFile.release();
		Writer.BeginObject();
		Writer.WriteAttribute("version");
		Writer.WriteIntValue(1);
		Writer.WriteAttribute(File.m_pKey);
		Writer.BeginObject();
		for(const auto &[Map, Value] : Entries)
		{
			if(Map.empty() || Value.empty())
				continue;
			if(!str_utf8_check(Map.c_str()) || !str_utf8_check(Value.c_str()))
				return false;
			Writer.WriteAttribute(Map.c_str());
			Writer.WriteStrValue(Value.c_str());
		}
		Writer.EndObject();
		Writer.EndObject();
		// 候选写入、同步和关闭都成功后才能替换，重命名失败时保留旧文件。
		if(!Writer.Finish() || !Storage.RenameFile(aCandidate, File.m_pPath, IStorage::TYPE_SAVE, false))
			return false;
		Candidate.m_Owned = false;
		Dirty = false;
		return true;
	}
	catch(...)
	{
		return false;
	}
}

// 地图资料库：收藏地图、分类缓存、地图备注与游玩历史。
class CQmMapLibrary : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void OnInit() override;
	void OnShutdown() override;
	void OnConsoleInit() override;
	void OnUpdate() override;
	void OnStateChange(int NewState, int OldState) override;
	void OnMessage(int MsgType, void *pRawMsg) override;

	// 收藏地图
	bool IsFavoriteMap(const char *pMapName) const;
	void AddFavoriteMap(const char *pMapName);
	void RemoveFavoriteMap(const char *pMapName);
	void ClearFavoriteMaps();
	const std::set<std::string> &GetFavoriteMaps() const { return m_FavoriteMaps.Entries(); }
	uint64_t FavoriteMapsRevision() const { return m_FavoriteMaps.Revision(); }

	// 分类缓存与备注
	const char *GetCachedMapCategoryKey(const char *pMapName) const;
	void UpdateMapCategoryCache(const char *pMapName, const char *pCategoryKey);
	const char *GetMapNote(const char *pMapName) const;
	void SetMapNote(const char *pMapName, const char *pNote);

	// 游玩历史
	const QmMapHistory::CMapHistory &GetMapHistory() const { return m_MapHistory; }
	uint64_t MapHistoryRevision() const { return m_MapHistoryRevision; }
	std::vector<QmMapHistory::SMapHistoryRecord> GetMapHistoryRecords(QmMapHistory::EMapHistoryFilter Filter) const { return m_MapHistory.Sorted(Filter); }
	void RemoveMapHistoryRecord(const char *pMapId);
	void ClearFinishedMapHistory();
	void ClearAllMapHistory();

private:
	qm_tclient_map_data::CFavoriteMaps m_FavoriteMaps;
	static void ConAddFavoriteMap(IConsole::IResult *pResult, void *pUserData);
	static void ConRemoveFavoriteMap(IConsole::IResult *pResult, void *pUserData);
	static void ConClearFavoriteMaps(IConsole::IResult *pResult, void *pUserData);
	static void ConfigSaveFavoriteMaps(IConfigManager *pConfigManager, void *pUserData);

	// Map category cache
	std::unordered_map<std::string, std::string> m_MapCategoryCache;
	bool m_MapCategoryCacheDirty = false;
	int64_t m_MapCategoryCacheNextSave = 0;
	void LoadMapCategoryCache();
	void SaveMapCategoryCache();
	void MaybeSaveMapCategoryCache();

	// Map notes
	std::unordered_map<std::string, std::string> m_MapNotes;
	bool m_MapNotesDirty = false;
	int64_t m_MapNotesNextSave = 0;
	void LoadMapNotes();
	void SaveMapNotes();
	void MaybeSaveMapNotes();

	// Map play history
	QmMapHistory::CMapHistory m_MapHistory;
	uint64_t m_MapHistoryRevision = 0;
	bool m_MapHistoryDirty = false;
	QmMapHistory::CSession m_MapHistorySession;
	std::string m_MapHistorySuppressedMapId;
	void LoadMapHistory();
	void SaveMapHistory();
	void MarkMapHistoryDirty();
	void EndMapHistorySession(bool SaveNow);
	void UpdateMapHistorySession();
	void TouchMapHistoryPlayTime();
	bool TryCurrentMapHistoryId(std::string &Output) const;
	int64_t CurrentMapHistoryPlayTimeMs() const;
	void HandleMapHistoryDeath(int ClientId);
	void HandleMapHistoryTeamDeath(int Team);
	void HandleMapHistoryFinish(int ClientId, int FinishTimeMs);
};

#endif
