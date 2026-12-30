#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_GORES_COMPONENT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_GORES_COMPONENT_H

#include <engine/client/enums.h>
#include <engine/graphics.h>
#include <engine/shared/console.h>
#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <game/client/client_scene.h>
#include <game/client/component.h>
#include <game/client/components/qmclient/gores_drown_tracker.h>
#include <game/client/components/qmclient/gores_rescue.h>
#include <game/client/components/qmclient/map_progress.h>
#include <game/client/components/qmclient/modes.h>
#include <game/client/components/qmclient/route_render_cache.h>
#include <game/client/components/qmclient/route_start_index.h>
#include <game/client/components/qmclient/route_visited.h>

#include <array>
#include <cstdint>
#include <optional>
#include <queue>
#include <span>
#include <utility>
#include <vector>

// Gores / DDRace 玩法辅助：自动切锤、落水计数、地图进度与距离场。
class CQmGores : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void OnMapLoad() override { InvalidateGoresDistanceField(); }
	void OnShutdown() override;
	void OnConsoleInit() override;
	void OnRender() override;
	void OnStateChange(int NewState, int OldState) override;

	// 落水求救只采样一次已发布的服务器快照。
	void OnNewSnapshot() override;

	// Gores 自动切锤与武器循环
	EQmGoresWeaponCycle GoresWeaponCycle() const;
	bool ShouldAppendGoresPrevWeapon() const;
	bool IsGoresWeaponCycleActive() const;
	bool ShouldSkipGoresHammerSwitchAnimation(int ClientId, int PreviousWeapon, int CurrentWeapon) const;
	void UpdateGoresWeaponCycle();

	// 模式识别与落水榜
	bool IsGoresGameMode() const;
	bool IsGoresDrownBoardMode() const;
	int GetGoresDrownCount(int ClientId) const { return m_GoresDrownTracker.Count(ClientId); }
	void ResetGoresDrownCounts();
	void UpdateGoresDrownCounts();

	// 地图进度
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
	void UpdateGoresMapProgress();

	// 快速输入与配置临时覆盖
	void ResetGoresConfigOverrides();
	bool IsFastInputActive() const;
	bool IsFastInputOthersActive() const;
	void ApplyGoresFastInputLink();

private:
	// Gores 自动切锤状态
	bool m_aWasInFreezeForGoresHammer[NUM_DUMMIES] = {false, false};
	bool m_aGoresHammerWakeupFirePendingRelease[NUM_DUMMIES] = {false, false};
	int m_aGoresPreHammerWeapon[NUM_DUMMIES] = {WEAPON_GUN, WEAPON_GUN};
	bool m_aGoresHasPreHammerWeapon[NUM_DUMMIES] = {false, false};
	bool m_aPrevFireForGores[NUM_DUMMIES] = {false, false};

	// Gores 落水求救状态
	qm_gores_rescue::CRescue m_GoresRescue;

	// Kog 组队落水榜：救起后重新出钩才允许计入下一次落水。
	CQmGoresDrownTracker m_GoresDrownTracker;
	CClientScene::CIds m_GoresDrownPlayers;
	bool m_GoresDrownModeActive = false;
	char m_aGoresDrownMap[128] = "";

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

	bool IsGoresMapProgressMap() const;
	bool IsGoresModuleEnabled() const;
	bool HasExtraGoresWeapon() const;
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
	bool IsGoresMapProgressDebugRouteEnabled() const;
	int FindGoresDebugRouteStart(int Dummy) const;
	bool BuildGoresDebugRoute(std::vector<vec2> &vRoutePoints, int Dummy, int StartIndex);
	void RenderGoresDebugRoute();

	// Gores 快速输入临时覆盖
	bool m_GoresModeStateKnown = false;
	bool m_PrevGoresModeActive = false;
	bool m_GoresGameModeStateKnown = false;
	bool m_PrevGoresGameMode = false;
	SQmFocusConfigOverrideState m_GoresAutoEnableOverride;
	SQmFocusConfigOverrideState m_GoresFastInputOverride;
	SQmFocusConfigOverrideState m_GoresFastInputOthersOverride;
	SQmFocusConfigOverrideState m_GoresDummyHammerOverride;
};

#endif
