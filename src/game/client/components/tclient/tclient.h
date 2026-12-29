#ifndef GAME_CLIENT_COMPONENTS_TCLIENT_TCLIENT_H
#define GAME_CLIENT_COMPONENTS_TCLIENT_TCLIENT_H

#include <base/color.h>
#include <base/hash.h>
#include <base/io.h>
#include <base/str.h>

#include <engine/client/enums.h>
#include <engine/external/regex.h>
#include <engine/graphics.h>
#include <engine/http.h>
#include <engine/shared/console.h>
#include <engine/shared/json.h>
#include <engine/shared/jsonwriter.h>
#include <engine/shared/protocol.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <generated/protocol.h>

#include <game/client/client_scene.h>
#include <game/client/component.h>
#include <game/client/components/qmclient/auto_reply.h>
#include <game/client/components/qmclient/friend_enter_notify.h>
#include <game/client/components/qmclient/friend_online_notify.h>
#include <game/client/components/qmclient/friend_online_scan.h>
#include <game/client/components/qmclient/gores_drown_tracker.h>
#include <game/client/components/qmclient/gores_rescue.h>
#include <game/client/components/qmclient/hammer_hit_detection.h>
#include <game/client/components/qmclient/local_saves.h>
#include <game/client/components/qmclient/map_history_session.h>
#include <game/client/components/qmclient/map_history_storage.h>
#include <game/client/components/qmclient/map_progress.h>
#include <game/client/components/qmclient/modes.h>
#include <game/client/components/qmclient/practice_rescue.h>
#include <game/client/components/qmclient/red_packet_auto_claim.h>
#include <game/client/components/qmclient/route_render_cache.h>
#include <game/client/components/qmclient/route_start_index.h>
#include <game/client/components/qmclient/route_visited.h>
#include <game/client/components/qmclient/solo_split_state.h>
#include <game/client/components/qmclient/update_manifest.h>
#include <game/client/components/qmclient/update_proxy.h>
#include <game/client/components/qmclient/update_survey.h>
#include <game/client/components/tclient/map_history.h>
#include <game/client/components/tclient/swap_countdown_message.h>

#include <array>
#include <deque>
#include <memory>
#include <queue>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

class CCollision;
class IJob;
namespace qm_update
{
	class CPackageDownload;
}
struct CNetMsg_Sv_Chat;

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
		pFile.release();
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

template<typename TPickFlagCode>
void QmApplyRandomFlag(int &CountryCode, size_t FlagCount, TPickFlagCode &&PickFlagCode)
{
	if(FlagCount != 0)
		CountryCode = PickFlagCode(FlagCount);
}

// 玩家统计数据结构
struct SPlayerStats
{
	// 存活时长统计
	int m_TotalAliveTime = 0; // 总存活时间（tick）
	int m_MaxAliveTime = 0; // 最大存活时间（tick）
	int m_AliveCount = 0; // 存活次数（用于计算平均）
	int m_CurrentAliveStart = 0; // 当前存活开始时间（tick）
	bool m_IsAlive = false; // 当前是否存活（未被freeze）
	float m_FreezeX = 0.0f; // 被冻结时的X位置
	float m_FreezeY = 0.0f; // 被冻结时的Y位置

	// 被救/落水统计
	int m_RescueCount = 0; // 被救醒次数（被别人解冻）
	int m_FreezeCount = 0; // 落水次数（自己被冻结）

	// 出钩统计
	int m_HookLeftCount = 0; // 向左出钩次数
	int m_HookRightCount = 0; // 向右出钩次数
	bool m_WasHooking = false; // 上一帧是否在出钩

	void Reset()
	{
		m_TotalAliveTime = 0;
		m_MaxAliveTime = 0;
		m_AliveCount = 0;
		m_CurrentAliveStart = 0;
		m_IsAlive = false;
		m_FreezeX = 0.0f;
		m_FreezeY = 0.0f;
		m_RescueCount = 0;
		m_FreezeCount = 0;
		m_HookLeftCount = 0;
		m_HookRightCount = 0;
		m_WasHooking = false;
	}

	float GetAverageAliveTime(int TickSpeed) const
	{
		if(m_AliveCount == 0)
			return 0.0f;
		return (float)m_TotalAliveTime / (float)m_AliveCount / (float)TickSpeed;
	}

	float GetMaxAliveTime(int TickSpeed) const
	{
		return (float)m_MaxAliveTime / (float)TickSpeed;
	}

	float GetCurrentAliveTime(int CurrentTick, int TickSpeed) const
	{
		if(!m_IsAlive || m_CurrentAliveStart == 0)
			return 0.0f;
		int AliveTime = CurrentTick - m_CurrentAliveStart;
		return (float)AliveTime / (float)TickSpeed;
	}

	float GetHookLeftRatio() const
	{
		int Total = m_HookLeftCount + m_HookRightCount;
		if(Total == 0)
			return 0.5f;
		return (float)m_HookLeftCount / (float)Total;
	}

	float GetHookRightRatio() const
	{
		return 1.0f - GetHookLeftRatio();
	}
};

// 双人存档只在选择、加入或检查目标队伍时需要人数。队伍消息可在同一 tick 更新，
// 使用场景的队伍版本，不缓存主副号选择、角色状态或玩家名称。
class CTClientRestoreTeams
{
	std::array<int, NUM_DDRACE_TEAMS> m_aSizes{};
	uint64_t m_Revision = 0;

public:
	template<typename TClients, typename TTeams>
	const auto &Sizes(const CClientScene &Scene, const TClients &aClients, const TTeams &Teams)
	{
		if(Scene.HasRelations() && m_Revision == Scene.TeamRevision())
			return m_aSizes;

		m_aSizes.fill(0);
		for(const int Id : Scene.HasRelations() ? Scene.Active() : CClientScene::CIds::All())
		{
			if(!aClients[Id].m_Active)
				continue;
			const int Team = Teams.Team(Id);
			if(Team >= 0 && Team < NUM_DDRACE_TEAMS)
				++m_aSizes[Team];
		}
		m_Revision = Scene.HasRelations() ? Scene.TeamRevision() : 0;
		return m_aSizes;
	}
};

class CTClient : public CComponent
{
	std::deque<vec2> m_aAirRescuePositions[NUM_DUMMIES];
	void AirRescue();
	static void ConAirRescue(IConsole::IResult *pResult, void *pUserData);

	static void ConCalc(IConsole::IResult *pResult, void *pUserData);
	static void ConRandomTee(IConsole::IResult *pResult, void *pUserData);
	static void ConchainRandomColor(IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData);
	static void RandomBodyColor();
	static void RandomFeetColor();
	static void RandomSkin(void *pUserData);
	static void RandomFlag(void *pUserData);

	static void ConSpecId(IConsole::IResult *pResult, void *pUserData);
	void SpecId(int ClientId);

	// 单刷模式：支持一键切换与独立的进队/出队命令。
	static void ConSoloSplit(IConsole::IResult *pResult, void *pUserData);
	static void ConSoloSplitEnter(IConsole::IResult *pResult, void *pUserData);
	static void ConSoloSplitLeave(IConsole::IResult *pResult, void *pUserData);
	void SoloSplitToggle();
	void SoloSplitEnter();
	void SoloSplitLeave();
	void SoloSplitStart(int Action);
	void SoloSplitUpdate();
	void ResetSoloSplitLockRetries();
	void ScheduleSoloSplitLockRetry(int Connection, int Team);
	void UpdateSoloSplitLockRetries();
	CQmSoloSplitState m_SoloSplit;
	CQmSoloSplitLockHints m_SoloSplitLockHints;
	std::array<int64_t, NUM_DUMMIES> m_aSoloSplitLockRetryAt = {};
	std::array<int, NUM_DUMMIES> m_aSoloSplitLockRetryAttempts = {};

	int m_EmoteCycle = 0;
	static void ConEmoteCycle(IConsole::IResult *pResult, void *pUserData);

	class IEngineGraphics *m_pGraphics = nullptr;

	char m_PreviousOwnMessage[2048] = {};

	bool SendNonDuplicateMessage(int Team, const char *pLine);
	bool SendAutomaticWhisper(int Connection, const char *pName, const char *pMessage);

	float m_FinishTextTimeout = 0.0f;
	bool m_aFinishRenamePending[NUM_DUMMIES] = {false, false};
	int m_aFinishRenameAttempts[NUM_DUMMIES] = {0, 0};
	int64_t m_aFinishRenamePendingSince[NUM_DUMMIES] = {0, 0};
	char m_aaFinishRenameTarget[NUM_DUMMIES][MAX_NAME_LENGTH] = {};
	void ResetFinishRenameState(int Dummy = -1);
	void DoFinishCheck();
	const char *CurrentCommunityIdForFinishCheck() const;
	void StartUpdateDownload(bool NextSource = false);
	void FailUpdateDownloadPreparation() noexcept;
	void FailUpdateMetadataCheck(const char *pMessage, bool NetworkError) noexcept;
	void StartUpdateSourceSurvey();
	void PollUpdateRequests();
	// 请求只被转发给 HTTP 层或被记入代理等待表，两条路径都会自己留引用，不需要再复制一次。
	void RunUpdateHttp(const std::shared_ptr<IHttpRequest> &pRequest);
	void PollUpdateProxyRequests();
	void ResetUpdateDownloadTasks();
	void RemoveUpdateTempFiles();
	bool LaunchUpdateInstaller();
	void ResetUpdateTasks();
	void StartUpdateCheckIfDue();
	void FinishUpdateDownloads();

	bool ServerCommandExists(const char *pCommand);
	qm_auto_reply::CSendState m_AutoReplySendState;
	qm_gores_rescue::CRescue m_GoresRescue;
	void CheckGoresRescue();
	CQmRedPacketAutoClaim m_RedPacketAutoClaim;
	bool TryHandleRedPacketAutoClaim(const CNetMsg_Sv_Chat *pMsg);

	CQmDuoPracticeRescue m_ServerDuoRescue;
	void CheckDuoPracticeRescue();

	// Water Fall Detection
	bool m_aWasInDeath[NUM_DUMMIES] = {false, false};
	int64_t m_aLastWaterHeartTime[NUM_DUMMIES] = {0, 0}; // 添加爱心发送时间记录
	void CheckWaterFall();

	// Freeze Detection
	bool m_aWasInFreeze[NUM_DUMMIES] = {false, false};
	int64_t m_aLastFreezeEmoteTime[NUM_DUMMIES] = {0, 0};
	void CheckFreeze();

	struct SFreezeWakeupPopup
	{
		bool m_Active = false;
		int m_AnchorClientId = -1;
		int m_TextType = 0;
		float m_StartTime = 0.0f;
		float m_HorizontalSign = 1.0f;
		float m_ColorPhase = 0.0f;
		bool m_UseRollingColor = false;
		ColorRGBA m_Color = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
	};
	static constexpr int FREEZE_WAKEUP_POPUP_MAX = 8;
	static constexpr int TEXT_POPUP_TEXTURE_MAX = 1;
	struct STextPopupCache
	{
		STextContainerIndex m_TextContainerIndex;
		vec2 m_TextSize = vec2(0.0f, 0.0f);
	};
	SFreezeWakeupPopup m_aFreezeWakeupPopups[FREEZE_WAKEUP_POPUP_MAX];
	STextPopupCache m_aTextPopupCaches[TEXT_POPUP_TEXTURE_MAX];
	char m_aTextPopupFont[256] = "";
	CQmHammerWakeupActionTracker m_HammerWakeupActionTracker;
	void CheckHammerWakeupActions();
	void AddFreezeWakeupPopup(int WokenDummy);
	bool EnsureTextPopupCache(int TextType);
	bool AddTextPopup(int AnchorClientId, int TextType, bool UseRollingColor, ColorRGBA Color);
	void UnloadTextPopupCaches();
	void ClearFreezeWakeupPopups();

	// Auto Switch on Unfreeze (HJ大佬辅助)
	bool m_aWasInFreezeForSwitch[NUM_DUMMIES] = {false, false};
	void CheckAutoSwitchOnUnfreeze();
	bool m_aWasInFreezeForGoresHammer[NUM_DUMMIES] = {false, false};
	bool m_aGoresHammerWakeupFirePendingRelease[NUM_DUMMIES] = {false, false};

	// Auto Close Chat on Unfreeze (HJ大佬辅助)
	bool m_aWasInFreezeForChatClose[NUM_DUMMIES] = {false, false};
	void CheckAutoCloseChatOnUnfreeze();

	// 玩家统计跟踪
	SPlayerStats m_aPlayerStats[NUM_DUMMIES];
	int m_aLastGameplayLogicTick[NUM_DUMMIES] = {-1, -1};
	void UpdatePlayerStats();
	void TrackHookDirection(int Dummy);

	bool m_VolleyBallEnabled = false;

	// Kog 组队落水榜：救起后重新出钩才允许计入下一次落水。
	CQmGoresDrownTracker m_GoresDrownTracker;
	CClientScene::CIds m_GoresDrownPlayers;
	bool m_GoresDrownModeActive = false;
	char m_aGoresDrownMap[128] = "";
	void UpdateGoresDrownCounts();

	// 地图进度：保留 Gores 距离场，DDRace 使用计时 CP 分段路径场。
	QmMapProgress::CMap m_QmDDraceProgressMap;
	// 最后一个槽位独立跟踪当前观战对象，不覆盖本体和分身的路径状态。
	QmMapProgress::CPlayer m_aQmDDraceProgress[NUM_DUMMIES + 1];
	const void *m_pQmDDraceProgressGame = nullptr;
	const void *m_pQmDDraceProgressFront = nullptr;
	const void *m_pQmDDraceProgressTele = nullptr;
	int m_QmDDraceProgressWidth = 0;
	int m_QmDDraceProgressScanCursor = 0;
	int m_aMapProgressClientId[NUM_DUMMIES + 1] = {-1, -1, -1};
	int m_aQmDDraceTeleCheckpoint[NUM_DUMMIES + 1] = {};
	vec2 m_aQmDDraceProgressPreviousPos[NUM_DUMMIES + 1] = {};
	bool m_aQmDDraceProgressHasPreviousPos[NUM_DUMMIES + 1] = {};
	int GoresMapProgressSlot(int Dummy) const;
	int GoresMapProgressClientId(int Slot) const;
	std::optional<vec2> GoresMapProgressPosition(int ClientId) const;
	bool IsDDraceMapProgressMap() const;
	void ResetDDraceMapProgress(bool KeepMap = false);
	void UpdateDDraceMapProgress();

	enum class EGoresDistanceFieldBuildStage
	{
		IDLE,
		SCAN_TILES,
		SCAN_VISUAL_LAYERS,
		BUILD_TERRAIN,
		INIT_QUEUE,
		DIJKSTRA,
		CHECK_REACHABLE_START,
	};
	bool m_GoresDistanceFieldValid = false;
	bool m_GoresDistanceFieldAttempted = false;
	int64_t m_GoresDistanceFieldNextBuildTryTick = 0;
	char m_aGoresDistanceFieldMap[128] = "";
	int m_GoresDistanceFieldWidth = 0;
	int m_GoresDistanceFieldHeight = 0;
	int m_GoresStartDistanceToFinish = -1;
	std::vector<unsigned char> m_vGoresCMap;
	std::vector<int> m_vGoresDistanceToFinish;
	QmMapProgress::CTerrainBuilder m_GoresTerrainBuilder;
	std::vector<int> m_vGoresTerrainPenalty;
	std::vector<int> m_vGoresRouteNext;
	CQmRouteStartIndex m_GoresRouteStartIndex;
	CQmRouteVisited m_GoresDebugRouteVisited;
	CQmRouteRenderCache m_GoresDebugRouteCache;
	uint64_t m_GoresDebugRouteRevision = 0;
	std::vector<int> m_vDDraceDebugRouteIndices;
	std::vector<IGraphics::CQuadItem> m_vGoresDebugRouteDots;
	EGoresDistanceFieldBuildStage m_GoresDistanceFieldBuildStage = EGoresDistanceFieldBuildStage::IDLE;
	int m_GoresDistanceFieldBuildMapSize = 0;
	int m_GoresDistanceFieldBuildCursor = 0;
	int m_GoresDistanceFieldBuildGroup = 0;
	int m_GoresDistanceFieldBuildLayer = 0;
	int m_GoresDistanceFieldBuildLoadedVisualLayerData = -1;
	bool m_GoresDistanceFieldBuildHadStart = false;
	const void *m_pGoresDistanceFieldBuildMap = nullptr;
	const void *m_pGoresDistanceFieldBuildGameLayer = nullptr;
	const void *m_pGoresDistanceFieldBuildFrontLayer = nullptr;
	const void *m_pGoresDistanceFieldBuildTeleLayer = nullptr;
	int m_GoresDistanceFieldBuildPendingTeleNumber = 0;
	int m_GoresDistanceFieldBuildPendingTeleCursor = 0;
	int m_GoresDistanceFieldBuildPendingTeleOut = -1;
	QmMapProgress::SRouteCost m_GoresDistanceFieldBuildPendingTeleCost;
	std::array<bool, 256> m_aGoresDistanceFieldBuildHasTeleOut = {};
	std::vector<unsigned char> m_vGoresDistanceFieldBuildRestrictions;
	std::vector<unsigned char> m_vGoresDistanceFieldBuildWaterImages;
	std::vector<int> m_vGoresDistanceFieldBuildFinishIndices;
	std::vector<std::vector<int>> m_vvGoresDistanceFieldBuildDirectTeleInputs;
	using TGoresDistanceNode = std::pair<QmMapProgress::SRouteCost, int>;
	std::vector<TGoresDistanceNode> m_vGoresFrontier;
	std::priority_queue<TGoresDistanceNode, std::vector<TGoresDistanceNode>, std::greater<TGoresDistanceNode>> m_GoresDistanceFieldBuildQueue;
	bool m_aGoresWasOnStartLastTick[NUM_DUMMIES] = {false, false};
	bool m_aGoresRunStarted[NUM_DUMMIES] = {false, false};
	int m_aGoresRunStartDistanceToFinish[NUM_DUMMIES] = {0, 0};
	bool m_aGoresMapProgressValid[NUM_DUMMIES + 1] = {};
	float m_aGoresMapProgress[NUM_DUMMIES + 1] = {};
	int m_aGoresPreHammerWeapon[NUM_DUMMIES] = {WEAPON_GUN, WEAPON_GUN};
	bool m_aGoresHasPreHammerWeapon[NUM_DUMMIES] = {false, false};
	bool m_aPrevFireForGores[NUM_DUMMIES] = {false, false};
	bool IsGoresMapProgressMap() const;
	bool IsGoresModuleEnabled() const;
	EQmGoresWeaponCycle GoresWeaponCycle() const;
	bool HasExtraGoresWeapon() const;
	void UpdateGoresWeaponCycle();
	void InvalidateGoresDistanceField();
	void EnsureGoresDistanceField();
	void ResetGoresDistanceFieldBuild();
	void ReleaseGoresDistanceFieldVisualLayerData();
	void StartGoresDistanceFieldBuild();
	void ContinueGoresDistanceFieldBuild();
	bool IsGoresDistanceFieldBuildContextCurrent() const;
	void FailGoresDistanceFieldBuild();
	void CompleteGoresDistanceFieldBuild();
	void StepGoresDistanceFieldTileScan(int Budget);
	void StepGoresDistanceFieldVisualLayers(int Budget);
	void StepGoresDistanceFieldTerrain(int Budget);
	void RelaxGoresDistance(int Index, int Next, const QmMapProgress::SRouteCost &Cost);
	void StepGoresDistanceFieldQueueInit(int Budget);
	void StepGoresDistanceFieldDijkstra(int Budget);
	void StepGoresDistanceFieldReachableStartCheck(int Budget);
	void UpdateGoresMapProgress();
	bool IsGoresMapProgressDebugRouteEnabled() const;
	int FindGoresDebugRouteStart(int Dummy) const;
	bool BuildGoresDebugRoute(std::vector<vec2> &vRoutePoints, int Dummy, int StartIndex);
	void RenderGoresDebugRoute();

	// 收藏地图功能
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

	// 本地存档列表
	using SLocalSaveEntry = QmLocalSaves::SEntry;
	char m_aLastLocalSaveHintMap[128] = "";
	std::vector<SLocalSaveEntry> m_vLocalSaveCandidates;
	bool m_LocalSavePromptActive = false;
	QmLocalSaves::CConfirmation m_LocalSaveConfirmation;
	QmLocalSaves::CRestore m_LocalSaveRestore;
	bool LoadLocalSaveEntries(std::vector<SLocalSaveEntry> &vEntries, bool *pFileExists = nullptr) const;
	bool RemoveLocalSaveByCode(const char *pMap, const char *pCode);
	void MaybeShowLocalSaveJoinHint();
	CTClientRestoreTeams m_RestoreTeams;
	QmLocalSaves::CRestore::SWorld LocalSaveWorld() const;
	void UpdateLocalSaveRestore();
	void CompleteLocalSaveLoad(bool Success);
	static void ConSaveList(IConsole::IResult *pResult, void *pUserData);
	static void ConBindEditor(IConsole::IResult *pResult, void *pUserData);

	// 复读功能
	char m_aLastChatMessage[2048] = ""; // 最新一条公屏或队伍聊天消息
	int m_LastChatTeam = 0;
	int64_t m_LastRepeatTime = 0; // 上次发送复读时间
	int64_t m_LastRepeatKeyPressTime = 0; // 上次按下复读按键时间
	bool m_RepeatKeyDown = false; // 仅在按下沿计次，避免长按触发双击
	void RepeatLastMessage();
	static void ConRepeat(IConsole::IResult *pResult, void *pUserData);

	// Swap倒计时提示
	CSwapCountdownTracker m_aSwapCountdownTrackers[NUM_DUMMIES];
	void StartSwapCountdown(int Dummy, const char *pCounterpart, bool Outgoing);
	void ClearSwapCountdown(int Dummy = -1);

	// 好友上线提醒
	qm_friend_notify::COnlineNotifier m_FriendOnlineNotifier;
	float m_FriendPruneThrough = 0.0f;
	qm_friend_notify::COnlineScanner m_FriendOnlineScanner;
	float m_FriendNotifyNextCheck = 0.0f;
	int m_FriendNotifyPrevEnabled = -1;
	int m_FriendNotifyPrevIgnoreClan = -1;
	uint64_t m_FriendNotifyPrevRevision = 0;
	float m_FriendAutoRefreshNext = 0.0f;
	int m_FriendAutoRefreshPrevEnabled = -1;
	int m_FriendAutoRefreshPrevSeconds = -1;
	void CheckFriendOnline();
	// 本服进服通知与问候由服务端出入提示驱动，共享事务状态。
	qm_friend_notify::CFriendGreetings m_FriendGreetings;
	qm_friend_notify::CEnterNotifier m_FriendEnterNotifier;
	int m_FriendEnterPrevEnabled = -1;
	int m_FriendEnterPrevDummy = -1;
	uint64_t m_FriendEnterPrevRevision = 0;
	void ResetFriendEnter();
	bool SyncFriendEnterSettings();
	qm_friend_notify::CEnterNotifier::CSettings FriendEnterSettings() const;
	void CheckFriendEnterGreet();

	bool m_QmAspectApplyPending = false;
	int m_VoteCallerId = -1;

public:
	CTClient();
	int Sizeof() const override { return sizeof(*this); }
	void OnInit() override;
	void OnMapLoad() override { InvalidateGoresDistanceField(); }
	void OnReset() override
	{
		CancelSoloSplit();
		m_VoteCallerId = -1;
	}
	void SetVoteCallerId(int ClientId) { m_VoteCallerId = ClientId; }
	void CancelSoloSplit()
	{
		m_SoloSplit.Reset();
		ResetSoloSplitLockRetries();
	}
	bool IsSoloSplitPending() const { return m_SoloSplit.Pending(); }
	uint64_t SoloSplitLockRevision() const { return m_SoloSplitLockHints.Revision(); }
	bool IsSoloSplitTeamLocked(int Team) const { return m_SoloSplitLockHints.IsTeamLocked(Team); }
	void OnShutdown() override;
	void OnWindowResize() override;
	void OnMessage(int MsgType, void *pRawMsg) override;
	void OnChatMessage(const CNetMsg_Sv_Chat *pMsg, int Connection);
	void HandleFriendEnterMessage(int Sender, int Team, const char *pMessage);
	qm_friend_notify::CFriendGreetings &FriendGreetings() { return m_FriendGreetings; }
	void OnConsoleInit() override;
	void OnUpdate() override;
	void OnRender() override;
	bool OnInput(const IInput::CEvent &Event) override;
	bool ShouldAppendGoresPrevWeapon() const;
	// Gores 自动切锤是否正在接管武器（锤后自动切回，或拿到额外武器后的脉冲模式）。
	bool IsGoresWeaponCycleActive() const;
	// Gores 自动切锤引起的锤子切换是否要跳过切换动画（受 qm_gores_suppress_switch_anim 控制）。
	bool ShouldSkipGoresHammerSwitchAnimation(int ClientId, int PreviousWeapon, int CurrentWeapon) const;
	bool IsGoresGameMode() const;
	bool IsGoresDrownBoardMode() const;
	bool IsFinishRenamePending(int Dummy) const { return Dummy >= 0 && Dummy < NUM_DUMMIES && m_aFinishRenamePending[Dummy]; }
	int GetGoresDrownCount(int ClientId) const { return m_GoresDrownTracker.Count(ClientId); }
	void ResetGoresDrownCounts();

	void OnStateChange(int NewState, int OldState) override;
	void OnNewSnapshot() override;
	void QueueAspectApply();
	void SetForcedAspect();
	bool HasFreezeWakeupPopups() const;
	void RenderFreezeWakeupPopups();
	bool PrepareForShutdown(bool Force);
	const char *UpdateShutdownMessage() const;
	bool IsPreparingUpdateForShutdown() const { return m_UpdateShutdownRequested; }
	// 用户明确点了「退出并安装」：一次性的意图，优先于 qm_update_install_on_exit 开关。
	void RequestQmClientUpdateInstallOnExit() { m_UpdateInstallOnExitRequested = true; }

	std::shared_ptr<IHttpRequest> m_pQmClientUpdateInfoTask = nullptr;
	qm_update::CDownloadTasks m_UpdateDownloadTasks;
	std::shared_ptr<qm_update::CPackageDownload> m_pUpdatePackageDownload = nullptr;
	void TickUpdateLifecycle();
	void ShutdownUpdateLifecycle();
	void RegisterUpdateCommands();
	std::shared_ptr<IHttpRequest> CreateUpdateInfoRequest(const std::string &Url, bool Direct = false);
	void FetchQmClientUpdateInfo();
	void FinishQmClientUpdateInfo();
	// 更新通道：配置未指定时跟随安装包（预览包进预览通道，正式包进正式通道）。
	bool UsePreviewUpdateChannel() const;
	void ResetQmClientUpdateInfoTask() noexcept;
	void RequestQmClientUpdateCheck(bool UpdateAfterCheck = false);
	void RequestQmClientUpdateCheckAndUpdate();
	bool CanDownloadQmClientUpdate() const;
	EQmClientUpdateStatus QmClientUpdateStatus() const;
	const char *QmClientUpdateStatusText() const;
	void RequestQmClientUpdateDownload();
	void CancelQmClientUpdate();
	bool IsUpdateChecking() const { return m_pQmClientUpdateInfoTask != nullptr; }
	bool IsUpdateDownloading() const
	{
		return m_UpdateSurvey.Running() || m_UpdateDownloadTasks.Any();
	}

	void RenderCenterLines();
	void RenderCtfFlag(vec2 Pos, float Alpha, float Scale = 1.0f);

	bool ChatDoSpecId(const char *pInput);
	bool InfoTaskDone() const { return m_pQmClientUpdateInfoTask && m_pQmClientUpdateInfoTask->State() == EHttpState::DONE; }
	bool m_FetchedQmClientUpdateInfo = false;
	bool m_QmClientUpdateCheckAttempted = false;
	bool m_UpdateDownloadAfterCheck = false;
	char m_aUpdatePackageTmp[IO_MAX_PATH_LENGTH] = "";
	char m_aUpdatePackageSignatureTmp[IO_MAX_PATH_LENGTH] = "";
	char m_aUpdateManifestTmp[IO_MAX_PATH_LENGTH] = "";
	char m_aUpdateManifestSignatureTmp[IO_MAX_PATH_LENGTH] = "";
	char m_aUpdateInstallerTmp[IO_MAX_PATH_LENGTH] = "";
	char m_aUpdateAssetDirectory[IO_MAX_PATH_LENGTH] = "";
	uint64_t m_UpdateDownloadSession = 0;
	SQmClientUpdateRelease m_UpdateRelease;
	uint64_t m_UpdateInfoRevision = 0;
	qm_update::CSourceRegistry m_UpdateSources;
	qm_update::CUpdateRequest m_UpdateMetadataRequest;
	qm_update::CSourceAttempt m_UpdateDownloadAttempt;
	qm_update::CSourceSurvey m_UpdateSurvey;
	struct SPendingUpdateProxy
	{
		std::shared_ptr<qm_update::CSystemProxyJob> m_pJob;
		std::shared_ptr<IHttpRequest> m_pRequest;
		double m_Start;
	};
	std::vector<SPendingUpdateProxy> m_vUpdateProxyRequests;
	qm_update::CProgressDeadline m_UpdateDeadlines[4];
	qm_update::CDownloadSpeedMonitor m_UpdateSpeedMonitor;
	bool m_UpdateSwitchForSpeed = false;
	bool m_UpdatePopupRequested = false;
	bool m_UpdateShutdownRequested = false;
	bool m_UpdateInstallOnExitRequested = false;
	bool m_UpdateInstallerStarted = false;
	bool m_UpdateReady = false;
	bool m_UpdateUseSetup = false;
	bool m_UpdateDownloadDirect = false;
	bool m_UpdateCheckFailed = false;
	bool m_UpdateNetworkError = false;
	bool m_UpdateFailureNoticeShown = false;
	int64_t m_UpdateFailureExitAt = 0;
	int64_t m_UpdateNextCheck = 0;
	char m_aUpdateError[256] = "";

	Regex m_RegexChatIgnore;
	void ApplyRegexChatIgnore(const char *pPattern);

	// 玩家统计公开接口
	const SPlayerStats &GetPlayerStats(int Dummy = 0) const { return m_aPlayerStats[Dummy]; }
	void ResetPlayerStats(int Dummy = -1); // -1 = 重置所有

	// Swap倒计时公开接口
	void HandleSwapCountdownMessage(const char *pText, int Dummy);
	bool HasSwapCountdown(int Dummy = -1) const;
	const std::vector<SSwapCountdownState> &GetSwapCountdowns(int Dummy) const;

	// 收藏地图公开接口
	bool IsFavoriteMap(const char *pMapName) const;
	void AddFavoriteMap(const char *pMapName);
	void RemoveFavoriteMap(const char *pMapName);
	void ClearFavoriteMaps();
	const std::set<std::string> &GetFavoriteMaps() const { return m_FavoriteMaps.Entries(); }
	uint64_t FavoriteMapsRevision() const { return m_FavoriteMaps.Revision(); }

	const char *GetCachedMapCategoryKey(const char *pMapName) const;
	void UpdateMapCategoryCache(const char *pMapName, const char *pCategoryKey);
	const char *GetMapNote(const char *pMapName) const;
	void SetMapNote(const char *pMapName, const char *pNote);
	const QmMapHistory::CMapHistory &GetMapHistory() const { return m_MapHistory; }
	uint64_t MapHistoryRevision() const { return m_MapHistoryRevision; }
	std::vector<QmMapHistory::SMapHistoryRecord> GetMapHistoryRecords(QmMapHistory::EMapHistoryFilter Filter) const { return m_MapHistory.Sorted(Filter); }
	void RemoveMapHistoryRecord(const char *pMapId);
	void ClearFinishedMapHistory();
	void ClearAllMapHistory();
	void TrackLocalSaveLoadCommand(int Conn, const char *pLine);
	bool TryHandleLocalSaveReply(const char *pLine);
	void HandleLocalSaveMessage(const CNetMsg_Sv_Chat *pMsg, int Conn);
	bool IsGoresMapProgressEnabled() const;
	bool IsGoresRelativeProgressEnabled() const;
	// 只在本次同步采样中借用。地图或距离场重建后须重新取得视图。
	struct SGoresDistanceView
	{
		const CCollision *m_pCollision = nullptr;
		std::span<const int> m_Distances;

		explicit operator bool() const { return m_pCollision != nullptr; }
		int DistanceAt(int Index) const
		{
			if(Index < 0 || static_cast<size_t>(Index) >= m_Distances.size())
				return -1;
			const int Length = m_Distances[Index];
			return Length == QmMapProgress::INF ? -1 : Length;
		}
		int Query(vec2 Pos) const;
	};
	SGoresDistanceView GoresDistanceView() const;
	bool ShouldHideGoresGuides(bool ManualGuideVisible = false) const;
	int GetGoresMapProgressClientId(int Dummy = 0) const { return GoresMapProgressClientId(GoresMapProgressSlot(Dummy)); }
	bool HasGoresMapProgress(int Dummy = 0) const;
	float GetGoresMapProgress(int Dummy = 0) const
	{
		return HasGoresMapProgress(Dummy) ? m_aGoresMapProgress[GoresMapProgressSlot(Dummy)] : 0.0f;
	}

	// Focus Mode (Zen Mode)
	bool m_FocusModeStateKnown = false;
	bool m_PrevFocusModeActive = false;
	SQmFocusConfigOverrideState m_FocusHudOverrideState;
	SQmFocusConfigOverrideState m_FocusStatusBarOverrideState;
	SQmFocusConfigOverrideState m_FocusNamePlatesOverrideState;
	SQmFocusConfigOverrideState m_FocusNamePlatesOwnOverrideState;
	SQmFocusConfigOverrideState m_FocusNameplateShowScopeOverrideState;
	SQmFocusConfigOverrideState m_FocusNameplateCoordsOverrideState;
	SQmFocusConfigOverrideState m_FocusNameplateCoordsOwnOverrideState;
	SQmFocusConfigOverrideState m_FocusNameplateCoordXOverrideState;
	SQmFocusConfigOverrideState m_FocusNameplateCoordYOverrideState;
	SQmFocusConfigOverrideState m_FocusDirectionOverrideState;
	void ApplyFocusModeEffects();

	// Gores 快速输入临时覆盖
	bool m_GoresModeStateKnown = false;
	bool m_PrevGoresModeActive = false;
	bool m_GoresGameModeStateKnown = false;
	bool m_PrevGoresGameMode = false;
	SQmFocusConfigOverrideState m_GoresAutoEnableOverride;
	SQmFocusConfigOverrideState m_GoresFastInputOverride;
	SQmFocusConfigOverrideState m_GoresFastInputOthersOverride;
	SQmFocusConfigOverrideState m_GoresDummyHammerOverride;
	void ResetGoresConfigOverrides();
	bool IsFastInputActive() const;
	bool IsFastInputOthersActive() const;
	void ApplyGoresFastInputLink();
};

#endif
