// 请抬头享受阳光｜日子很好 我很我---------致咩子
#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QMCLIENT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QMCLIENT_H

#include "ddnet_player_stats_state.h"
#include "map_tags.h"
#include "markdown_cache_writer.h"
#include "qm_developer_badge.h"
#include "qm_markdown_broadcast.h"
#include "qm_markdown_broadcast_payload.h"
#include "qm_realtime.h"
#include "qm_realtime_inbox.h"
#include "qm_realtime_users.h"
#include "qm_sponsors.h"
#include "qm_title_badge.h"
#include "qmclient_utils.h"
#include "sponsor_chat_style.h"

#include <base/hash.h>
#include <base/str.h>

#include <engine/http.h>
#include <engine/shared/protocol.h>
#include <engine/shared/websocket_client.h>

#include <game/client/component.h>

#include <algorithm>
#include <array>
#include <deque>
#include <memory>
#include <mutex>

class CJsonStringWriter;
class IJob;
class CQmStatisticsSaveJob;

namespace QmClientPlayers
{
	// 名单由玩家目录按不区分大小写的昵称、再按编号排序。同名时仍取编号最小的精确匹配。
	// 只在本次查询借用快照。首帧、切换连接及名单尚未绑定时直接查实时槽位。
	template<typename TGame>
	int FindActiveByName(const TGame &Game, const char *pName)
	{
		const auto &Scene = Game.Scene();
		const auto &ByName = Game.m_Snap.m_apInfoByName;
		const int Count = Scene.Players().Size();
		if(Scene.HasRelations() && Scene.Active().Members() == Scene.Players().Members() &&
			Count > 0 && ByName[Count - 1] != nullptr)
		{
			const auto *pEnd = ByName + Count;
			const auto *pFirst = std::lower_bound(ByName, pEnd, pName, [&](const auto *pInfo, const char *pKey) {
				return str_comp_nocase(Game.m_aClients[pInfo->m_ClientId].m_aName, pKey) < 0;
			});
			for(auto pIt = pFirst; pIt != pEnd; ++pIt)
			{
				const int Id = (*pIt)->m_ClientId;
				const auto &Player = Game.m_aClients[Id];
				if(str_comp_nocase(Player.m_aName, pName) != 0)
					break;
				if(Player.m_Active && str_comp(Player.m_aName, pName) == 0)
					return Id;
			}
			return -1;
		}

		for(int Id = 0; Id < MAX_CLIENTS; ++Id)
			if(Game.m_aClients[Id].m_Active && str_comp(Game.m_aClients[Id].m_aName, pName) == 0)
				return Id;
		return -1;
	}

	// 解析器已按服务器和服务端时间过滤租约。一次按编号归位，保留每位玩家首条同名记录。
	template<typename TClients, typename TVisit>
	void VisitParsedDevelopers(const SQmDeveloperPresenceParseResult &Result, const TClients &aClients, TVisit Visit)
	{
		if(Result.m_vPresences.empty())
			return;
		std::array<const SQmDeveloperPresence *, MAX_CLIENTS> apById{};
		for(const auto &Presence : Result.m_vPresences)
		{
			const int Id = Presence.m_PlayerId;
			if(Id >= 0 && Id < MAX_CLIENTS && !apById[Id] && aClients[Id].m_Active && Presence.m_PlayerName == aClients[Id].m_aName)
				apById[Id] = &Presence;
		}
		for(const auto *pPresence : apById)
			if(pPresence)
				Visit(*pPresence);
	}
}

struct SQmClientLocalModeStats
{
	std::string m_GameMode;
	std::string m_CommunityId;
	bool m_IsAxiom = false;
	int m_Maps = 0;
	int64_t m_Score = 0;
	int64_t m_PlaytimeSeconds = 0;
};

struct SQmClientDdnetPlayerStats
{
	std::string m_PlayerName;
	std::string m_FavoritePartner;
	int m_TotalFinishes = -1;
	int64_t m_Points = -1;
	int64_t m_PointsTotal = -1;
	// 官方 json2 的 activity[] 逐日 hours_played 求和，即生涯累计游玩小时数。
	// 空 activity 为 0；字段缺失或不可用时为 -1。
	int64_t m_PlaytimeHours = -1;
	// 官方 hours_played_past_365_days，最近一年游玩小时数，-1 表示缺失。
	int64_t m_PlaytimeHoursPastYear = -1;
};

class CQmClient : public CComponent
{
	enum class ETitleOperation
	{
		NONE,
		REDEEM,
		SAVE,
	};
	std::shared_ptr<IHttpRequest> m_pTitleOperation;
	ETitleOperation m_TitleOperation = ETitleOperation::NONE;
	int64_t m_TitleProfileRefreshStarted = -1;
	char m_aTitleToken[65] = "";
	char m_aTitleText[QM_TITLE_TEXT_SIZE] = "";
	char m_aTitleBoundName[64] = "";
	char m_aTitleProfileStyle[64] = "";
	EQmSponsorChatStyle m_TitleProfileChatStyle = EQmSponsorChatStyle::NONE;
	bool m_TitleChatStyleSupported = false;
	bool m_TitleAppearanceSupported = false;
	bool m_TitleExtendedAppearanceSupported = false;
	bool m_TitleTextStyleSupported = false;
	SQmTitleAppearance m_TitleAppearance;
	SQmTitleAppearance m_aPlayerTitleAppearances[MAX_CLIENTS];
	char m_aaPlayerTitles[MAX_CLIENTS][QM_TITLE_TEXT_SIZE] = {};
	char m_aaPlayerTitleStyles[MAX_CLIENTS][48] = {};
	EQmSponsorChatStyle m_aPlayerChatStyles[MAX_CLIENTS] = {};
	char m_aaTitleNames[MAX_CLIENTS][MAX_NAME_LENGTH] = {};
	int64_t m_aTitleExpires[MAX_CLIENTS] = {};
	double m_TitleServerTimeOffset = 0.0;
	bool m_TitleServerTimeOffsetValid = false;
	bool m_TitleAuthenticated = false;
	int m_TitleRevision = 0;
	const char *m_pTitleStatus = "Enter your sponsor code";
	void InitTitleAuthentication();
	void UpdateTitleAuthentication();
	void ResetTitlePresences();
	bool HasCurrentTitlePresence(int ClientId) const;
	void StartTitleRequest(const char *pPath, const char *pBody, std::shared_ptr<IHttpRequest> &pTask);

	std::shared_ptr<IJob> m_pQmClientUsersParseJob = nullptr;
	std::shared_ptr<IJob> m_pQmClientLifecycleMarkerWriteJob = nullptr;
	std::shared_ptr<std::mutex> m_pQmClientLifecycleMarkerMutex = std::make_shared<std::mutex>();
	std::shared_ptr<IHttpRequest> m_pQmDdnetPlayerTask = nullptr;
	std::shared_ptr<IJob> m_pQmDdnetPlayerParseJob = nullptr;
	CQmDdnetPlayerStatsState m_QmDdnetPlayerState;
	CQmMarkdownBroadcast m_QmMarkdownBroadcast;
	qm_news::CReceiver m_QmMarkdownBroadcastReceiver;
	// 每个缓存文件一个写作业实例：界面立即更新，磁盘只保留最新完整快照。
	CQmMarkdownCacheWriter m_QmMarkdownBroadcastCacheWriter;
	bool m_QmMarkdownBroadcastCacheDirty = false;
	int64_t m_QmMarkdownCacheNextRetryTick = 0;
	std::string m_QmNewsDraft;
	std::shared_ptr<IHttpRequest> m_pQmNewsPublishTask;
	enum class EQmNewsStatus
	{
		IDLE,
		PUBLISHING,
		PUBLISHED,
		PUBLISH_DENIED,
		PUBLISH_TOO_LARGE,
		PUBLISH_FAILED,
	};
	EQmNewsStatus m_QmNewsStatus = EQmNewsStatus::IDLE;
	CQmMarkdownCacheWriter m_QmSponsorsCacheWriter;
	bool m_QmSponsorsCacheDirty = false;
	qm_sponsors::CSnapshot m_QmSponsors;
	std::string m_QmSponsorsDraft;
	std::vector<std::string> m_vQmSponsorDraftNames;
	std::shared_ptr<IHttpRequest> m_pQmSponsorsPublishTask;
	enum class EQmSponsorsStatus
	{
		IDLE,
		EMPTY,
		READY,
		PUBLISHING,
		PUBLISHED,
		PUBLISH_DENIED,
		PUBLISH_TOO_LARGE,
		PUBLISH_FAILED,
	};
	EQmSponsorsStatus m_QmSponsorsStatus = EQmSponsorsStatus::IDLE;
	int m_QmSponsorsStatusRevision = 0;
	std::unique_ptr<IQmWebSocketClient> m_pQmRealtimeTransport;
	char m_aQmRealtimeUrl[512] = "";
	bool m_QmRealtimeFailureLogged = false;
	std::unique_ptr<IQmWebSocketClient> m_pQmAnonymousEmote;
	char m_aQmAnonymousClientId[65] = "";
	char m_aQmAnonymousSessionId[65] = "";
	int64_t m_QmAnonymousConnectedTick = 0;
	int64_t m_QmAnonymousNextHelloCheck = 0;
	std::string m_QmAnonymousHelloBody;
	CQmRealtimeInbox m_RealtimeInbox;
	CQmRealtimeInbox m_AnonymousInbox;
	std::deque<SQmRealtimeMessage> m_QmRealtimeEmoticonEvents;
	std::shared_ptr<const json_value> m_pQmRealtimeUsersPayload;
	CQmRealtimeUsersState m_QmRealtimeUsersState;
	int64_t m_QmRealtimeNextUsersResync = 0;
	char m_aQmRealtimeUsersServer[NETADDR_MAXSTRSIZE] = "";
	int64_t m_QmRealtimeUsersExpireTick = 0;
	bool m_QmRealtimeHelloSent = false;
	int m_QmRealtimeTitleRevision = -1;
	int64_t m_QmRealtimeConnectedTick = 0;
	int64_t m_QmRealtimeLastPresence = 0;
	int64_t m_QmRealtimeNextPresenceCheck = 0;
	std::string m_QmRealtimePresenceBody;
	int64_t m_QmClientPlaytimeManualRefreshTick = 0;

	char m_aQmClientMachineHash[SHA256_MAXSTRSIZE] = "";
	char m_aQmClientLifecycleSessionId[64] = "";
	char m_aQmClientPlaytimeClientId[65] = "";
	char m_aQmDdnetPlayerName[MAX_NAME_LENGTH] = "";
	char m_aQmDdnetFavoritePartner[MAX_NAME_LENGTH] = "";
	CQmDeveloperBadge m_DeveloperBadge;
	CQmTitleBadge m_TitleBadge;
	char m_aQmDeveloperToken[65] = "";
	char m_aQmDeveloperSessionId[33] = "";
	int64_t m_QmClientServerNow = 0;
	int64_t m_QmClientServerSessionStart = 0;
	int64_t m_QmClientServerTimeLastSync = 0;
	int64_t m_QmClientServerPlaytimeSeconds = -1;
	int64_t m_QmClientPlaytimeLastSync = 0;
	int64_t m_QmClientPlaytimeLastSuccessfulSyncTimestamp = 0;
	int64_t m_QmClientRecoveryStopAt = 0;
	int64_t m_QmClientMarkerStartedAt = 0;
	int64_t m_QmClientMarkerLastSeenAt = 0;
	int64_t m_QmClientMarkerLastFlushTick = 0;
	int m_QmDdnetTotalFinishes = -1;
	int64_t m_QmDdnetPoints = -1;
	int64_t m_QmDdnetPointsTotal = -1;
	int64_t m_QmDdnetPlaytimeHours = -1;
	int64_t m_QmDdnetPlaytimeHoursPastYear = -1;
	std::string SerializeQmClientStatistics() const;
	void RetryQmStatisticsSave(int64_t Now) const noexcept;
	mutable std::shared_ptr<CQmStatisticsSaveJob> m_pQmStatisticsSaveJob;
	mutable bool m_QmStatisticsFileExists = false;
	mutable bool m_QmStatisticsFileInvalid = false;
	mutable int64_t m_QmStatisticsNextSaveRetryTick = 0;
	// 本地统计在会话内被修改后置脏；落盘按 m_QmStatisticsLocalSaveDueTick
	// 节流，避免逐秒游玩时长触发逐秒写文件。崩溃时最多丢一个节流窗口。
	mutable bool m_QmStatisticsLocalStatsDirty = false;
	mutable int64_t m_QmStatisticsLocalSaveDueTick = 0;
	// 完成事件有两条通道：0.6 是聊天广播，0.7 是 RaceFinish 事件；官方
	// 服务端按协议二选一，个别魔改服可能都发，用 1 秒窗口去重兜底。
	int64_t m_QmLastLocalFinishRecordTime = -1;
	// 本次会话内是否成功拉取过 DDNet 档案；用于区分「查询中」与「查无此人」。
	bool m_QmDdnetStatsSucceededOnce = false;
	bool m_QmClientDistributionSuccessLatched = false;
	bool m_QmClientShutdownReported = false;
	bool m_QmClientAwaitingRecoveryStop = false;
	bool m_QmClientStartupSent = false;
	bool m_QmClientPlaytimeManualRefreshActive = false;
	bool m_QmClientPlaytimeManualRefreshFailed = false;
	SQmClientDistributionSnapshot m_QmClientDistribution;
	bool m_DistributionFromUsersSync = false;
	std::vector<SQmClientLocalModeStats> m_vQmClientLocalModeStats;
	bool m_HasAxiomGoresStats = false;
	std::vector<SQmClientDdnetPlayerStats> m_vQmClientDdnetPlayerStats;
	std::string m_QmDdnetPrimaryPlayerName;
	std::string m_QmClientActiveLocalMode;
	std::string m_QmClientActiveLocalCommunityId;
	bool m_QmClientActiveLocalIsAxiom = false;
	int64_t m_QmClientLocalModeLastTick = 0;
	int64_t m_QmClientLocalModeTickRemainder = 0;

	void InitQmClientLifecycle();
	void UpdateQmClientLifecycleAndServerTime();
	bool EnsureQmClientPlaytimeClientId();
	void TouchQmClientLifecycleMarker(bool ForceWrite);
	void WriteQmClientLifecycleMarker();
	void CancelQmClientLifecycleMarkerWrite();
	void ClearQmClientLifecycleMarker();

	void UpdateQmClientRecognition();
	void FinishQmClientUsers();
	bool ApplyQmClientUsersResult(SQmClientUsersParseResult &Result, int64_t ExpireTick);
	void ApplyQmRealtimeUsersSync(const SQmRealtimeMessage &Message);
	bool EnsureQmClientMachineHash();
	bool PushQmClientServerCounts(const std::vector<SQmClientServerDistribution> &vServers);
	void InitQmDeveloperAuthentication();
	void ResetQmDeveloperPresenceTasks();

	void UpdateQmDdnetPlayerStats();
	void FetchQmDdnetPlayerStats(const char *pPlayerName);
	void FinishQmDdnetPlayerStats();
	void StoreQmDdnetPlayerStats(const char *pPlayerName, const std::string &FavoritePartner, int TotalFinishes, int64_t Points, int64_t PointsTotal, int64_t PlaytimeHours, int64_t PlaytimeHoursPastYear);
	void SelectQmDdnetPlayerStats(const char *pFallbackPlayerName = nullptr);
	const SQmClientDdnetPlayerStats *FindQmDdnetPlayerStats(const char *pPlayerName) const;
	void LoadQmClientLocalModeStats() noexcept;
	void UpdateQmClientLocalModePlaytime();
	void AccumulateQmClientLocalModePlaytime(int64_t Now);
	void EndQmClientLocalModePlaytime();
	void RecordQmClientLocalRaceFinish(int TimeMs);
	void RefreshQmDdnetPlayerStats();
	void RefreshQmClientPlaytime();
	void UpdateQmRealtime();
	void UpdateQmAnonymousEmotes();
	void StopQmAnonymousEmotes();
	std::string BuildQmAnonymousEmoteHello() const;
	void SendQmAnonymousEmoteHello(bool ForceSend);
	void QueueQmAnonymousEmoticonEvent(SQmRealtimeMessage Message);
	void ApplyQmRealtimeServiceData(const SQmRealtimeMessage &Message);
	void ApplyQmRealtimeBroadcast(SQmRealtimeMessage &Message);
	void ApplyQmRealtimeTitles(const SQmRealtimeMessage &Message);
	void ApplyQmRealtimeUsers(const SQmRealtimeMessage &Message);
	void ApplyQmRealtimeDevelopers(const SQmRealtimeMessage &Message);
	void WritePresencePlayers(CJsonStringWriter &Writer, bool IncludeVoice) const;
	std::string BuildQmRealtimePresence(bool Hello) const;
	bool SendQmRealtimePresence(bool Hello, bool ForceSend);
	bool RequestQmRealtimeTitleRefresh();
	void SendQmRealtimeStop();
	// 广播 markdown 的磁盘缓存：Apply 成功后落盘（交给作业），启动时读回上次内容。
	void SaveQmMarkdownBroadcastCache();
	void LoadQmMarkdownBroadcastCache();
	void FinishQmNewsPublish();
	void LoadQmSponsorsCache();
	void SaveQmSponsorsCache();
	bool ApplyQmSponsorsPayload(const json_value *pPayload, bool SaveCache);
	void FinishQmSponsorsPublish();

public:
	using ENewsStatus = EQmNewsStatus;
	const char *QmNewsDraft() const { return m_QmNewsDraft.c_str(); }
	ENewsStatus QmNewsStatus() const { return m_QmNewsStatus; }
	bool QmNewsPublishing() const { return m_pQmNewsPublishTask != nullptr; }
	void QmNewsReloadDraft();
	void QmNewsPublishDraft();
	using ESponsorsStatus = EQmSponsorsStatus;
	const std::vector<std::string> &QmSponsorNames() const { return m_QmSponsors.Names(); }
	const std::vector<std::string> &QmSponsorDraftNames() const { return m_vQmSponsorDraftNames; }
	const std::vector<std::string> &QmSponsorDisplayNames() const { return m_vQmSponsorDraftNames.empty() ? m_QmSponsors.Names() : m_vQmSponsorDraftNames; }
	const char *QmSponsorsDraft() const { return m_QmSponsorsDraft.c_str(); }
	ESponsorsStatus QmSponsorsStatus() const { return m_QmSponsorsStatus; }
	int QmSponsorsRevision() const { return m_QmSponsors.Revision() + m_QmSponsorsStatusRevision; }
	bool QmSponsorsPublishing() const { return m_pQmSponsorsPublishTask != nullptr; }
	QmMapTags::CClient m_MapTags;
	bool HasDeveloperCredential() const { return m_aQmDeveloperToken[0] != '\0'; }
	void QmSponsorsRefresh();
	void QmSponsorsReloadDraft();
	void QmSponsorsPublishDraft();
	void RedeemTitleCode(const char *pCode);
	void SaveTitleProfile(const char *pTitle, const char *pBoundName, const char *pStyle, EQmSponsorChatStyle ChatStyle, const SQmTitleAppearance &Appearance);
	void RefreshTitleProfile();
	bool TitleBusy() const { return m_pTitleOperation != nullptr || m_TitleProfileRefreshStarted >= 0; }
	bool CanRefreshTitleProfile() const { return !TitleBusy() && m_aTitleToken[0] != '\0'; }
	bool TitleAuthenticated() const { return m_TitleAuthenticated; }
	const char *TitleStatus() const { return m_pTitleStatus; }
	const char *TitleText() const { return m_aTitleText; }
	const char *TitleBoundName() const { return m_aTitleBoundName; }
	const char *TitleProfileStyle() const { return m_aTitleProfileStyle; }
	const SQmTitleAppearance &TitleProfileAppearance() const { return m_TitleAppearance; }
	SQmTitleAppearance PlayerTitleAppearance(int ClientId, bool ForNameplateLayout = false) const;
	const CQmTitleBadge &TitleBadge() const { return m_TitleBadge; }
	EQmSponsorChatStyle TitleProfileChatStyle() const { return m_TitleProfileChatStyle; }
	int TitleRevision() const { return m_TitleRevision; }
	// 名牌测量可读取被屏蔽内容，但绘制时仍须遵循隐私状态。
	const char *PlayerTitle(int ClientId, bool ForNameplateLayout = false) const;
	// 保存聊天作者快照时保留自定义头衔，重排时再应用当前显示模式。
	const char *PlayerCustomTitle(int ClientId, bool ForNameplateLayout = false) const;
	bool PlayerHasDeveloperBadge(int ClientId, bool ForNameplateLayout = false) const;
	const CQmDeveloperBadge &DeveloperBadge() const { return m_DeveloperBadge; }
	bool ShouldShowPlayerTitle(int ClientId) const;
	const char *PlayerTitleStyle(int ClientId, bool ForNameplateLayout = false) const;
	EQmSponsorChatStyle PlayerChatStyle(int ClientId) const;
	double TitleAnimationTime() const;
	bool HasQmMarkdownBroadcast() const { return m_QmMarkdownBroadcast.HasMarkdown(); }
	const char *QmMarkdownBroadcast() const { return m_QmMarkdownBroadcast.Markdown(); }
	int QmMarkdownBroadcastVersion() const { return m_QmMarkdownBroadcast.Version(); }
	int QmMarkdownBroadcastRevision() const { return m_QmMarkdownBroadcast.Revision(); }
	bool HasUnreadQmNews() const;
	void MarkQmNewsRead();
	void ReceiveQmRealtimeMessage(SQmRealtimeMessage &Message);
	void ReceiveQmAnonymousMessage(SQmRealtimeMessage &Message);
	bool PopQmRealtimeEmoticon(SQmRealtimeMessage &Message);
	void SendQmAnonymousEmoticon(int Emoticon, int PlayerId, bool LaunchMode, bool SuperLaunch);
	int Sizeof() const override { return sizeof(*this); }
	void OnConsoleInit() override;
	void OnInit() override;
	void OnShutdown() override;
	void OnUpdate() override;
	void OnStateChange(int NewState, int OldState) override;

	bool HasQmClientRecognitionService() const;
	bool HasQmServerTime() const { return m_QmClientServerNow > 0; }
	int64_t QmServerTimeNow() const { return m_QmClientServerNow; }
	int64_t QmServerSessionStartTime() const { return m_QmClientServerSessionStart; }
	bool HasQmServerPlaytime() const { return m_QmClientServerPlaytimeSeconds >= 0; }
	int64_t QmServerPlaytimeSeconds() const { return m_QmClientServerPlaytimeSeconds; }
	const std::vector<SQmClientServerDistribution> &QmClientServerDistribution() const { return m_QmClientDistribution.m_vServers; }
	int QmClientOnlineUserCount() const { return m_QmClientDistribution.m_OnlineUserCount; }
	int QmClientOnlineDummyCount() const { return m_QmClientDistribution.m_OnlineDummyCount; }
	bool QmClientDistributionSyncing() const;
	int QmDdnetTotalFinishes() const { return m_QmDdnetTotalFinishes; }
	int64_t QmDdnetPoints() const { return m_QmDdnetPoints; }
	int64_t QmDdnetPointsTotal() const { return m_QmDdnetPointsTotal; }
	// 官方 DDNet 统计给出的游玩时长，单位小时。-1 表示尚未取得。
	int64_t QmDdnetPlaytimeHours() const { return m_QmDdnetPlaytimeHours; }
	int64_t QmDdnetPlaytimeHoursPastYear() const { return m_QmDdnetPlaytimeHoursPastYear; }
	const char *QmDdnetPlayerName() const { return m_aQmDdnetPlayerName; }
	const char *QmDdnetPrimaryPlayerName() const { return m_QmDdnetPrimaryPlayerName.c_str(); }
	const char *QmDdnetFavoritePartner() const { return m_aQmDdnetFavoritePartner; }
	bool QmDdnetStatsIsFetching() const { return m_QmDdnetPlayerState.IsFetching(); }
	bool QmDdnetStatsLastRequestFailed() const { return m_QmDdnetPlayerState.LastRequestFailed(); }
	// 本次会话内是否完成过一次成功的 DDNet 档案查询（HTTP 200 且 JSON 可解析）。
	bool QmDdnetStatsSucceededOnce() const { return m_QmDdnetStatsSucceededOnce; }
	// 统计文件加载失败时为真；此时保存被拒绝，UI 应给出提示。
	bool QmStatisticsFileInvalid() const { return m_QmStatisticsFileInvalid; }
	int64_t QmDdnetStatsLastSuccessfulSyncTimestamp() const { return m_QmDdnetPlayerState.LastSuccessfulSyncTimestamp(); }
	bool QmStatisticsIsFetching() const { return m_QmDdnetPlayerState.IsFetching() || m_QmClientPlaytimeManualRefreshActive; }
	bool QmStatisticsLastRequestFailed() const { return m_QmDdnetPlayerState.LastRequestFailed() || m_QmClientPlaytimeManualRefreshFailed; }
	int64_t QmStatisticsLastSuccessfulSyncTimestamp() const;
	const std::vector<SQmClientLocalModeStats> &QmClientLocalModeStats() const { return m_vQmClientLocalModeStats; }
	const std::vector<SQmClientDdnetPlayerStats> &QmClientDdnetPlayerStats() const { return m_vQmClientDdnetPlayerStats; }
	bool SaveQmClientStatistics() const noexcept;
	void RecordQmClientLocalMapFinish(const char *pGameMode, int Score);
	void OnMessage(int MsgType, void *pRawMsg) override;
	void UseCurrentQmDdnetPlayerName();
	void RefreshQmClientStatistics();
};

#endif
