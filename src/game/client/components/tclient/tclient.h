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

#include <game/client/component.h>
#include <game/client/components/qmclient/auto_reply.h>
#include <game/client/components/qmclient/gores_drown_tracker.h>
#include <game/client/components/qmclient/gores_rescue.h>
#include <game/client/components/qmclient/hammer_hit_detection.h>
#include <game/client/components/qmclient/keyword_reply_rules.h>
#include <game/client/components/qmclient/map_progress.h>
#include <game/client/components/qmclient/modes.h>
#include <game/client/components/qmclient/practice_rescue.h>
#include <game/client/components/qmclient/red_packet_auto_claim.h>
#include <game/client/components/qmclient/route_render_cache.h>
#include <game/client/components/qmclient/route_start_index.h>
#include <game/client/components/qmclient/route_visited.h>

#include <array>
#include <deque>
#include <memory>
#include <queue>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

class IJob;
struct CNetMsg_Sv_Chat;

template<typename TPickFlagCode>
void QmApplyRandomFlag(int &CountryCode, size_t FlagCount, TPickFlagCode &&PickFlagCode)
{
	if(FlagCount != 0)
		CountryCode = PickFlagCode(FlagCount);
}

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

	int m_EmoteCycle = 0;
	static void ConEmoteCycle(IConsole::IResult *pResult, void *pUserData);

	class IEngineGraphics *m_pGraphics = nullptr;

	char m_PreviousOwnMessage[2048] = {};

	bool SendNonDuplicateMessage(int Team, const char *pLine);
	bool SendAutomaticWhisper(int Connection, const char *pName, const char *pMessage);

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

	// Auto Switch on Unfreeze (HJ大佬辅助)
	bool m_aWasInFreezeForSwitch[NUM_DUMMIES] = {false, false};
	void CheckAutoSwitchOnUnfreeze();
	bool m_aWasInFreezeForGoresHammer[NUM_DUMMIES] = {false, false};
	bool m_aGoresHammerWakeupFirePendingRelease[NUM_DUMMIES] = {false, false};

	// Auto Close Chat on Unfreeze (HJ大佬辅助)
	bool m_aWasInFreezeForChatClose[NUM_DUMMIES] = {false, false};
	void CheckAutoCloseChatOnUnfreeze();

	int m_aLastGameplayLogicTick[NUM_DUMMIES] = {-1, -1};

	// Kog 组队落水榜：救起后重新出钩才允许计入下一次落水。
	CQmGoresDrownTracker m_GoresDrownTracker;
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

	// 复读功能
	char m_aLastChatMessage[2048] = ""; // 最新一条公屏或队伍聊天消息
	int m_LastChatTeam = 0;
	int64_t m_LastRepeatTime = 0; // 上次发送复读时间
	int64_t m_LastRepeatKeyPressTime = 0; // 上次按下复读按键时间
	bool m_RepeatKeyDown = false; // 仅在按下沿计次，避免长按触发双击
	void RepeatLastMessage();
	static void ConRepeat(IConsole::IResult *pResult, void *pUserData);

	bool m_QmAspectApplyPending = false;
	int m_VoteCallerId = -1;

public:
	CTClient();
	int Sizeof() const override { return sizeof(*this); }
	void OnInit() override;
	void OnMapLoad() override { InvalidateGoresDistanceField(); }
	void OnReset() override
	{
		m_VoteCallerId = -1;
	}
	void SetVoteCallerId(int ClientId) { m_VoteCallerId = ClientId; }
	void OnShutdown() override;
	void OnMessage(int MsgType, void *pRawMsg) override;
	void OnChatMessage(const CNetMsg_Sv_Chat *pMsg, int Connection);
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
	int GetGoresDrownCount(int ClientId) const { return m_GoresDrownTracker.Count(ClientId); }
	void ResetGoresDrownCounts();

	void OnStateChange(int NewState, int OldState) override;
	void OnNewSnapshot() override;
	void QueueAspectApply();
	void SetForcedAspect();

	void RenderCenterLines();
	void RenderCtfFlag(vec2 Pos, float Alpha, float Scale = 1.0f);

	bool ChatDoSpecId(const char *pInput);

	Regex m_RegexChatIgnore;
	void ApplyRegexChatIgnore(const char *pPattern);

	bool IsGoresMapProgressEnabled() const;
	bool IsGoresRelativeProgressEnabled() const;
	bool HasGoresDistanceField() const;
	int QueryGoresDistanceToFinish(vec2 Pos) const;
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
