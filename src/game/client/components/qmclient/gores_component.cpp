#include "gores_component.h"

#include <base/hash.h>
#include <base/log.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/client/enums.h>
#include <engine/engine.h>
#include <engine/external/regex.h>
#include <engine/external/tinyexpr.h>
#include <engine/friends.h>
#include <engine/graphics.h>
#include <engine/keys.h>
#include <engine/map.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/shared/jobs.h>
#include <engine/shared/json.h>
#include <engine/storage.h>

#include <generated/client_data.h>

#include <game/client/animstate.h>
#include <game/client/components/chat.h>
#include <game/client/components/hud_editor.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/auto_vote.h>
#include <game/client/components/qmclient/chat_message_filter.h>
#include <game/client/components/qmclient/data_version.h>
#include <game/client/components/qmclient/freeze_wakeup_component.h>
#include <game/client/components/qmclient/gores_drown_observation.h>
#include <game/client/components/qmclient/map_history_storage.h>
#include <game/client/components/qmclient/modes.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/components/qmclient/weapon_animation.h>
#include <game/client/gameclient.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/render.h>
#include <game/client/ui.h>
#include <game/gamecore.h>
#include <game/layers.h>
#include <game/localization.h>
#include <game/map/map_render_items.h>
#include <game/mapitems.h>
#include <game/version.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cinttypes>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <queue>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(CONF_FAMILY_WINDOWS)
#include <windows.h>
#endif

static constexpr int GORES_DISTANCE_FIELD_TILE_SCAN_BUDGET = 4096;
static constexpr int GORES_DISTANCE_FIELD_VISUAL_TILE_BUDGET = 4096;
static constexpr int TERRAIN_SCAN_BUDGET = 16384;
static constexpr int GORES_DISTANCE_FIELD_QUEUE_INIT_BUDGET = 4096;
static constexpr int GORES_DISTANCE_FIELD_DIJKSTRA_BUDGET = 2048;
static constexpr int GORES_DISTANCE_FIELD_REACHABLE_SCAN_BUDGET = 4096;

static bool HasGoresTeeClearance(const CCollision *pCollision, const CTile *pGame, const CTile *pFront, int Index)
{
	if(!pCollision || !pGame || Index < 0)
		return false;

	const vec2 Pos = pCollision->GetPos(Index);
	const float HalfSize = CCharacterCore::PhysicalSize() / 2.0f;
	const vec2 aSamples[] = {
		vec2(-HalfSize, -HalfSize),
		vec2(HalfSize, -HalfSize),
		vec2(-HalfSize, HalfSize),
		vec2(HalfSize, HalfSize),
	};
	for(const vec2 SampleOffset : aSamples)
	{
		const int SampleIndex = pCollision->GetPureMapIndex(Pos + SampleOffset);
		if(QmMapProgress::IsSolidGround(pGame[SampleIndex].m_Index, pFront ? pFront[SampleIndex].m_Index : (unsigned char)TILE_AIR))
			return false;
	}
	return true;
}

// NOLINTNEXTLINE(misc-use-internal-linkage)
enum EGoresRouteTileFlags
{
	GORES_ROUTE_BLOCKED = 1 << 0,
	GORES_ROUTE_WATER = 1 << 1,
	GORES_ROUTE_NEAR_DEATH = 1 << 2,
	GORES_ROUTE_SUPPORTED = 1 << 3,
	GORES_ROUTE_DEATH = 1 << 4,
	GORES_ROUTE_WALL = 1 << 5,
	GORES_ROUTE_SETTLED = 1 << 6,
};

static bool IsPlayerTeleportInputTileForGoresDistanceField(int TeleType)
{
	return TeleType == TILE_TELEIN || TeleType == TILE_TELEINEVIL ||
	       TeleType == TILE_TELECHECKIN || TeleType == TILE_TELECHECKINEVIL;
}

static bool IsDirectTeleportInputTileForGoresDistanceField(int TeleType)
{
	return TeleType == TILE_TELEIN || TeleType == TILE_TELEINEVIL;
}

static bool IsGoresWaterImage(const char *pImageName)
{
	// Gores 地图中的黑水和普通水图集都含有 water。
	return pImageName && !str_find_nocase(pImageName, "sun") && str_find_nocase(pImageName, "water");
}

void CQmGores::OnShutdown()
{
	InvalidateGoresDistanceField();
	ResetGoresConfigOverrides();
}

void CQmGores::OnConsoleInit()
{
	Console()->Chain(
		"qm_gores", [](IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData) {
			pfnCallback(pResult, pCallbackUserData);
			((CQmGores *)pUserData)->ApplyGoresFastInputLink();
		},
		this);
}

void CQmGores::OnRender()
{
	RenderGoresDebugRoute();
}

void CQmGores::OnStateChange(int NewState, int OldState)
{
	ResetGoresDrownCounts();
	if(NewState != IClient::STATE_ONLINE)
	{
		ResetGoresConfigOverrides();
		m_GoresModeStateKnown = false;
		m_PrevGoresModeActive = false;
		m_GoresRescue.ResetSession();
		for(int i = 0; i < NUM_DUMMIES; ++i)
		{
			m_aWasInFreezeForGoresHammer[i] = false;
			m_aGoresHammerWakeupFirePendingRelease[i] = false;
		}
		InvalidateGoresDistanceField();
	}
	if(NewState == IClient::STATE_ONLINE)
	{
		m_GoresModeStateKnown = false;
		m_PrevGoresModeActive = IsGoresModuleEnabled();
	}
}

void CQmGores::ResetGoresDrownCounts()
{
	m_GoresDrownTracker.Reset();
	m_GoresDrownPlayers.Clear();
	m_GoresDrownModeActive = false;
	m_aGoresDrownMap[0] = '\0';
}

void CQmGores::UpdateGoresDrownCounts()
{
	if(Client()->State() != IClient::STATE_ONLINE)
		return;

	const char *pMap = Client()->GetCurrentMap();
	if(pMap != nullptr && str_comp(m_aGoresDrownMap, pMap) != 0)
	{
		ResetGoresDrownCounts();
		str_copy(m_aGoresDrownMap, pMap);
	}

	const bool IsGores = IsGoresDrownBoardMode();
	if(IsGores != m_GoresDrownModeActive)
	{
		ResetGoresDrownCounts();
		m_GoresDrownModeActive = IsGores;
		if(pMap != nullptr)
			str_copy(m_aGoresDrownMap, pMap);
	}
	if(!IsGores)
		return;

	const CCollision *pCollision = Collision();
	const auto &Scene = GameClient()->Scene();
	const auto &Players = Scene.HasRelations() ? Scene.Players() : CClientScene::CIds::All();
	// 角色暂时消失仍需交给跟踪器观察。只有玩家离开才撤销槽位，避免同名重连继承计数。
	if(m_GoresDrownPlayers.Members() != Players.Members())
	{
		for(const int Id : m_GoresDrownPlayers)
			if(!Players.Contains(Id))
				m_GoresDrownTracker.Observe(Id, false, {}, {}, 0, false, false, false, false, false);
		m_GoresDrownPlayers = Players;
	}
	for(const int ClientId : Players)
	{
		const auto &Player = GameClient()->m_aClients[ClientId];
		const auto &Character = GameClient()->m_Snap.m_aCharacters[ClientId];
		const bool Active = Player.m_Active && GameClient()->m_Snap.m_apPlayerInfos[ClientId] != nullptr;
		const bool Hooking = Character.m_Active && (Character.m_Cur.m_HookState == HOOK_FLYING || Character.m_Cur.m_HookState == HOOK_GRABBED);
		QmObserveGoresDrownPlayer(m_GoresDrownTracker, *pCollision, ClientId, Active, Player.m_aName, Player.m_aClan, GameClient()->m_Teams.Team(ClientId),
			Character.m_Active, Player.m_FreezeEnd != 0, Hooking, vec2(static_cast<float>(Character.m_Cur.m_X), static_cast<float>(Character.m_Cur.m_Y)),
			g_Config.m_QmGoresDrownBoardIncludeTeam0 != 0);
	}
}

bool CQmGores::IsGoresDrownBoardMode() const
{
	// 落水榜仅采用服务器模式判定，不让手动 Gores 工具开关扩大支持范围。
	return IsGoresGameMode();
}

void CQmGores::OnNewSnapshot()
{
	const auto &Snap = GameClient()->m_Snap;
	if(!g_Config.m_QmGoresRescueEnabled || Client()->State() != IClient::STATE_ONLINE || !IsGoresGameMode() ||
		Snap.m_SpecInfo.m_Active || !Snap.m_pGameInfoObj ||
		(Snap.m_pGameInfoObj->m_GameStateFlags & (GAMESTATEFLAG_PAUSED | GAMESTATEFLAG_GAMEOVER)))
	{
		m_GoresRescue.Suspend();
		return;
	}

	const auto PlayerAt = [&](int Id) -> qm_gores_rescue::SPlayer {
		if(Id < 0 || Id >= MAX_CLIENTS)
			return {};
		const auto &Player = GameClient()->m_aClients[Id];
		const auto &Character = Snap.m_aCharacters[Id];
		if(!Player.m_Active || !Snap.m_apPlayerInfos[Id] || Player.m_Team == TEAM_SPECTATORS || Player.m_Paused ||
			Player.m_Spec || !Player.m_aName[0] || !Character.m_Active || !Character.m_HasExtendedData)
			return {};
		const bool Local = GameClient()->IsLocalClientId(Id);
		const int Flags = Character.m_ExtendedData.m_Flags;
		// 自己必须真的被冻结，候选队友还要排除身在水中但暂时免冻的角色。
		const bool Frozen = Character.m_ExtendedData.m_FreezeEnd != 0 || (Flags & CHARACTERFLAG_MOVEMENTS_DISABLED) ||
				    (!Local && (Flags & CHARACTERFLAG_IN_FREEZE));
		return {GameClient()->m_Teams.Team(Id), vec2((float)Character.m_Cur.m_X, (float)Character.m_Cur.m_Y),
			true, Local, Frozen};
	};

	const int64_t Now = time_get();
	for(int Conn : {IClient::CONN_MAIN, IClient::CONN_DUMMY})
	{
		const int Id = Conn == IClient::CONN_DUMMY && !Client()->DummyConnected() ? -1 : GameClient()->m_aLocalIds[Conn];
		const auto Local = PlayerAt(Id);
		m_GoresRescue.Observe(Conn, Id, Local.m_Playing && Local.m_Frozen, Conn == g_Config.m_ClDummy, Now, [&] {
			const int Rescuer = qm_gores_rescue::NearestTeammate(Local, PlayerAt);
			return Rescuer >= 0 && GameClient()->m_QmChatAutomation.SendAutomaticWhisper(Conn, GameClient()->m_aClients[Rescuer].m_aName, g_Config.m_QmGoresRescueMessage);
		});
	}
}

bool CQmGores::IsGoresGameMode() const
{
	return GameClient()->m_QmServerModes.IsGoresGameMode(GameClient()->m_GameInfo.m_aGameType);
}

bool CQmGores::IsGoresMapProgressMap() const
{
	if(IsGoresGameMode() || IsDDraceMapProgressMap())
		return true;

	const char *pMap = Client()->GetCurrentMap();
	return pMap != nullptr && str_comp_nocase(pMap, "NUT_race9") == 0;
}

bool CQmGores::IsDDraceMapProgressMap() const
{
	const char *pMap = Client()->GetCurrentMap();
	return !IsGoresGameMode() && GameClient()->m_GameInfo.m_Race && GameClient()->m_GameInfo.m_PredictDDRace &&
	       (!pMap || str_comp_nocase(pMap, "NUT_race9") != 0);
}

bool CQmGores::IsGoresModuleEnabled() const
{
	return g_Config.m_QmGores != 0;
}

bool CQmGores::IsFastInputActive() const
{
	return g_Config.m_QmFastInput != 0 && !GameClient()->QpiActive();
}

bool CQmGores::IsFastInputOthersActive() const
{
	return g_Config.m_QmFastInputOthers != 0 && IsFastInputActive();
}

bool CQmGores::ShouldHideGoresGuides(bool ManualGuideVisible) const
{
	return ShouldHideGoresGuide(IsGoresModuleEnabled(), g_Config.m_QmGoresHideGuides != 0, ManualGuideVisible);
}

bool CQmGores::HasExtraGoresWeapon() const
{
	if(Client()->State() != IClient::STATE_ONLINE || !GameClient()->m_Snap.m_pLocalCharacter)
		return false;
	const CCharacterCore &Core = GameClient()->m_PredictedPrevChar;
	return Core.m_aWeapons[WEAPON_SHOTGUN].m_Got ||
	       Core.m_aWeapons[WEAPON_GRENADE].m_Got ||
	       Core.m_aWeapons[WEAPON_LASER].m_Got ||
	       Core.m_aWeapons[WEAPON_NINJA].m_Got;
}

EQmGoresWeaponCycle CQmGores::GoresWeaponCycle() const
{
	if(Client()->State() != IClient::STATE_ONLINE ||
		GameClient()->m_Snap.m_SpecInfo.m_Active ||
		GameClient()->m_Snap.m_pLocalCharacter == nullptr ||
		!IsGoresModuleEnabled() ||
		g_Config.m_QmGoresAutoWeaponSwitch == 0)
		return EQmGoresWeaponCycle::OFF;
	return QmResolveGoresWeaponCycle(GameClient()->IsFngServer(), HasExtraGoresWeapon(), g_Config.m_QmGoresDisableIfWeapons != 0);
}

bool CQmGores::ShouldAppendGoresPrevWeapon() const
{
	return GoresWeaponCycle() == EQmGoresWeaponCycle::RETURN_TO_GUN;
}

bool CQmGores::IsGoresWeaponCycleActive() const
{
	return GoresWeaponCycle() != EQmGoresWeaponCycle::OFF;
}

bool CQmGores::ShouldSkipGoresHammerSwitchAnimation(int ClientId, int PreviousWeapon, int CurrentWeapon) const
{
	// 只作用于自己的武器循环：动画范围设成"所有玩家"时不应连带压掉别人的切换动画。
	return ClientId >= 0 &&
	       ClientId == GameClient()->m_aLocalIds[g_Config.m_ClDummy] &&
	       QmShouldSkipGoresHammerSwitchAnimation(g_Config.m_QmGoresSuppressSwitchAnim != 0, IsGoresWeaponCycleActive(), PreviousWeapon, CurrentWeapon);
}

void CQmGores::UpdateGoresWeaponCycle()
{
	const int Dummy = g_Config.m_ClDummy;
	CNetObj_PlayerInput &Input = GameClient()->m_Controls.m_aInputData[Dummy];
	const bool FireHeld = (Input.m_Fire & 1) != 0;
	const bool FireJustPressed = FireHeld && !m_aPrevFireForGores[Dummy];
	m_aPrevFireForGores[Dummy] = FireHeld;
	if(ShouldReleaseQmGoresHammerWakeupFire(m_aGoresHammerWakeupFirePendingRelease[Dummy], Input.m_Fire))
		Input.m_Fire = QmGoresHammerWakeupReleaseFireState(Input.m_Fire);
	m_aGoresHammerWakeupFirePendingRelease[Dummy] = false;

	const auto Cycle = GoresWeaponCycle();
	const bool GoresCycleActive = Cycle == EQmGoresWeaponCycle::RETURN_TO_GUN;
	const bool MultiWeaponPulseActive = Cycle == EQmGoresWeaponCycle::HAMMER_PULSE;
	if(!GoresCycleActive && !MultiWeaponPulseActive)
	{
		for(bool &WasInFreeze : m_aWasInFreezeForGoresHammer)
			WasInFreeze = false;
		m_aGoresHasPreHammerWeapon[Dummy] = false;
		return;
	}

	const int ClientId = GameClient()->m_aLocalIds[Dummy];
	bool InFreeze = false;
	bool ExternalHammerWakeup = false;
	if(ClientId >= 0 && ClientId < MAX_CLIENTS && GameClient()->m_aClients[ClientId].m_Active)
	{
		InFreeze = GameClient()->m_aClients[ClientId].m_FreezeEnd != 0;
		const bool JustUnfrozen = m_aWasInFreezeForGoresHammer[Dummy] && !InFreeze;
		ExternalHammerWakeup = JustUnfrozen && DetectFreezeWakeupType(GameClient(), ClientId, Client()->GameTick(Dummy)) == EFreezeWakeupType::EXTERNAL_HAMMER;
	}

	const bool CurrentWeaponIsHammer = GameClient()->m_Snap.m_pLocalCharacter->m_Weapon == WEAPON_HAMMER;
	if(ShouldPulseGoresHammerOnFire(MultiWeaponPulseActive, FireJustPressed, CurrentWeaponIsHammer, ExternalHammerWakeup))
	{
		m_aGoresPreHammerWeapon[Dummy] = GameClient()->m_Snap.m_pLocalCharacter->m_Weapon;
		m_aGoresHasPreHammerWeapon[Dummy] = true;
		Input.m_WantedWeapon = WEAPON_HAMMER + 1;
		Input.m_Fire = QmGoresHammerWakeupFireState(Input.m_Fire);
		m_aGoresHammerWakeupFirePendingRelease[Dummy] = !FireHeld;
		m_aWasInFreezeForGoresHammer[Dummy] = InFreeze;
		return;
	}

	if(ShouldRestoreGoresWeaponAfterHammer(CurrentWeaponIsHammer, m_aGoresHasPreHammerWeapon[Dummy]))
	{
		const int RestoreWeapon = GoresRestoreWeaponAfterHammer(m_aGoresPreHammerWeapon[Dummy], true);
		GameClient()->m_Controls.m_aInputData[Dummy].m_WantedWeapon = RestoreWeapon + 1;
		m_aGoresHasPreHammerWeapon[Dummy] = false;
		m_aWasInFreezeForGoresHammer[Dummy] = InFreeze;
		return;
	}

	if(!GoresCycleActive)
	{
		m_aWasInFreezeForGoresHammer[Dummy] = InFreeze;
		return;
	}

	const bool HammerRequested = Input.m_WantedWeapon == WEAPON_HAMMER + 1;
	if(ShouldTriggerQmGoresHammerWakeup(GoresCycleActive, HammerRequested, ExternalHammerWakeup))
	{
		Input.m_WantedWeapon = WEAPON_HAMMER + 1;
		Input.m_Fire = QmGoresHammerWakeupFireState(Input.m_Fire);
		m_aGoresHammerWakeupFirePendingRelease[Dummy] = !FireHeld;
		m_aWasInFreezeForGoresHammer[Dummy] = InFreeze;
		return;
	}

	if(ShouldKeepQmGoresHammerInFreeze(GoresCycleActive, InFreeze, HammerRequested))
	{
		m_aWasInFreezeForGoresHammer[Dummy] = InFreeze;
		return;
	}

	if(GameClient()->m_Snap.m_pLocalCharacter->m_Weapon == WEAPON_HAMMER)
	{
		const int RestoreWeapon = GoresRestoreWeaponAfterHammer(m_aGoresPreHammerWeapon[Dummy], m_aGoresHasPreHammerWeapon[Dummy]);
		GameClient()->m_Controls.m_aInputData[Dummy].m_WantedWeapon = RestoreWeapon + 1;
		m_aGoresHasPreHammerWeapon[Dummy] = false;
	}

	m_aWasInFreezeForGoresHammer[Dummy] = InFreeze;
}

bool CQmGores::IsGoresMapProgressEnabled() const
{
	return g_Config.m_QmPlayerStatsMapProgress && IsGoresMapProgressMap();
}

bool CQmGores::IsGoresRelativeProgressEnabled() const
{
	return g_Config.m_QmGoresRelativeProgress != 0 && IsGoresDrownBoardMode();
}

CQmGores::SGoresDistanceView CQmGores::GoresDistanceView() const
{
	const CCollision *pCollision = Collision();
	if(!pCollision || !m_GoresDistanceFieldValid || IsDDraceMapProgressMap() || !IsGoresDistanceFieldBuildContextCurrent())
		return {};
	const int Width = pCollision->GetWidth();
	const int Height = pCollision->GetHeight();
	const int64_t MapCellCount64 = (int64_t)Width * Height;
	if(MapCellCount64 <= 0 || MapCellCount64 > std::numeric_limits<int>::max() ||
		m_GoresDistanceFieldWidth != Width || m_GoresDistanceFieldHeight != Height ||
		m_vGoresDistanceToFinish.size() != static_cast<size_t>(MapCellCount64))
		return {};
	return {pCollision, m_vGoresDistanceToFinish};
}

int CQmGores::SGoresDistanceView::Query(vec2 Pos) const
{
	return m_pCollision ? DistanceAt(m_pCollision->GetPureMapIndex(Pos)) : -1;
}

int CQmGores::GoresMapProgressClientId(int Slot) const
{
	if(Slot < NUM_DUMMIES)
		return GameClient()->m_aLocalIds[Slot];
	const auto &Spec = GameClient()->m_Snap.m_SpecInfo;
	return QmMapProgress::ResolveClientId(-1, Spec.m_Active, Spec.m_SpectatorId);
}

int CQmGores::GoresMapProgressSlot(int Dummy) const
{
	const int Idx = std::clamp(Dummy, 0, NUM_DUMMIES - 1);
	return Idx == g_Config.m_ClDummy && GoresMapProgressClientId(NUM_DUMMIES) >= 0 ? NUM_DUMMIES : Idx;
}

std::optional<vec2> CQmGores::GoresMapProgressPosition(int ClientId) const
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS)
		return std::nullopt;
	std::optional<vec2> CharacterPosition;
	std::optional<vec2> SpecCharacterPosition;
	std::optional<vec2> SpectatorPosition;
	const auto &Character = GameClient()->m_Snap.m_aCharacters[ClientId];
	if(Character.m_Active)
		CharacterPosition = vec2((float)Character.m_Cur.m_X, (float)Character.m_Cur.m_Y);
	if(ClientId == GoresMapProgressClientId(NUM_DUMMIES))
	{
		const auto &Client = GameClient()->m_aClients[ClientId];
		if(Client.m_SpecCharPresent)
			SpecCharacterPosition = Client.m_SpecChar;
		const auto *pSpectator = GameClient()->m_Snap.m_pSpectatorInfo;
		// 跟随坐标必须属于当前目标，切换目标时不能沿用上一人的位置。
		if(pSpectator && pSpectator->m_SpectatorId == ClientId)
			SpectatorPosition = vec2((float)pSpectator->m_X, (float)pSpectator->m_Y);
	}
	return QmMapProgress::ResolvePosition(CharacterPosition, SpecCharacterPosition, SpectatorPosition);
}

bool CQmGores::HasGoresMapProgress(int Dummy) const
{
	const int Slot = GoresMapProgressSlot(Dummy);
	const int ClientId = GoresMapProgressClientId(Slot);
	return GoresMapProgressPosition(ClientId).has_value() &&
	       m_aMapProgressClientId[Slot] == ClientId && m_aGoresMapProgressValid[Slot];
}

bool CQmGores::IsGoresMapProgressDebugRouteEnabled() const
{
	return IsGoresMapProgressMap() && g_Config.m_QmPlayerStatsMapProgressDbgRoute != 0;
}

void CQmGores::InvalidateGoresDistanceField()
{
	ResetDDraceMapProgress();
	m_GoresDistanceFieldValid = false;
	m_GoresDistanceFieldAttempted = false;
	m_GoresDistanceFieldNextBuildTryTick = 0;
	ResetGoresDistanceFieldBuild();
	for(int i = 0; i < NUM_DUMMIES; ++i)
	{
		m_aGoresWasOnStartLastTick[i] = false;
		m_aGoresRunStarted[i] = false;
		m_aGoresRunStartDistanceToFinish[i] = 0;
		m_aGoresMapProgressValid[i] = false;
		m_aGoresMapProgress[i] = 0.0f;
	}
	m_aGoresMapProgressValid[NUM_DUMMIES] = false;
	m_aGoresMapProgress[NUM_DUMMIES] = 0.0f;
}

void CQmGores::EnsureGoresDistanceField()
{
	if(Client()->State() != IClient::STATE_ONLINE || !IsGoresMapProgressMap() || IsDDraceMapProgressMap())
		return;

	const char *pCurrentMap = Client()->GetCurrentMap();
	const char *pMap = pCurrentMap ? pCurrentMap : "";
	if(str_comp(m_aGoresDistanceFieldMap, pMap) != 0 || m_QmDDraceProgressMap.Size() > 0 ||
		(m_GoresDistanceFieldValid && !IsGoresDistanceFieldBuildContextCurrent()))
	{
		InvalidateGoresDistanceField();
		str_copy(m_aGoresDistanceFieldMap, pMap, sizeof(m_aGoresDistanceFieldMap));
	}

	if(m_GoresDistanceFieldValid)
		return;

	const int64_t Now = time_get();
	if(m_GoresDistanceFieldBuildStage == EGoresDistanceFieldBuildStage::IDLE && m_GoresDistanceFieldAttempted && Now < m_GoresDistanceFieldNextBuildTryTick)
		return;

	try
	{
		if(m_GoresDistanceFieldBuildStage == EGoresDistanceFieldBuildStage::IDLE)
		{
			m_GoresDistanceFieldAttempted = true;
			StartGoresDistanceFieldBuild();
		}
		ContinueGoresDistanceFieldBuild();
	}
	catch(const std::bad_alloc &)
	{
		FailGoresDistanceFieldBuild();
	}
	catch(const std::length_error &)
	{
		FailGoresDistanceFieldBuild();
	}
	if(m_GoresDistanceFieldValid || m_GoresDistanceFieldBuildStage != EGoresDistanceFieldBuildStage::IDLE)
		m_GoresDistanceFieldNextBuildTryTick = 0;
	else
		m_GoresDistanceFieldNextBuildTryTick = Now + time_freq();
}

void CQmGores::ResetGoresDistanceFieldBuild()
{
	ReleaseGoresDistanceFieldVisualLayerData();
	m_GoresDistanceFieldBuildStage = EGoresDistanceFieldBuildStage::IDLE;
	m_GoresDistanceFieldBuildMapSize = 0;
	m_GoresDistanceFieldBuildCursor = 0;
	m_GoresDistanceFieldBuildGroup = 0;
	m_GoresDistanceFieldBuildLayer = 0;
	m_GoresDistanceFieldBuildLoadedVisualLayerData = -1;
	m_GoresDistanceFieldBuildHadStart = false;
	if(!m_GoresDistanceFieldValid)
	{
		m_GoresDistanceFieldWidth = 0;
		m_GoresDistanceFieldHeight = 0;
		m_GoresStartDistanceToFinish = -1;
		std::vector<unsigned char>().swap(m_vGoresCMap);
		std::vector<int>().swap(m_vGoresDistanceToFinish);
		std::vector<int>().swap(m_vGoresRouteNext);
		m_GoresRouteStartIndex.Reset();
		m_pGoresDistanceFieldBuildMap = nullptr;
		m_pGoresDistanceFieldBuildGameLayer = nullptr;
		m_pGoresDistanceFieldBuildFrontLayer = nullptr;
		m_pGoresDistanceFieldBuildTeleLayer = nullptr;
	}
	m_GoresTerrainBuilder = {};
	std::vector<int>().swap(m_vGoresTerrainPenalty);
	std::vector<TGoresDistanceNode>().swap(m_vGoresFrontier);
	m_GoresDistanceFieldBuildPendingTeleNumber = 0;
	m_GoresDistanceFieldBuildPendingTeleCursor = 0;
	m_GoresDistanceFieldBuildPendingTeleOut = -1;
	m_GoresDistanceFieldBuildPendingTeleCost = {};
	m_aGoresDistanceFieldBuildHasTeleOut.fill(false);
	std::vector<unsigned char>().swap(m_vGoresDistanceFieldBuildRestrictions);
	m_GoresDebugRouteVisited.Reset();
	m_vGoresDistanceFieldBuildWaterImages.clear();
	m_vGoresDistanceFieldBuildFinishIndices.clear();
	m_vvGoresDistanceFieldBuildDirectTeleInputs.clear();
	m_GoresDistanceFieldBuildQueue = {};
}

void CQmGores::ReleaseGoresDistanceFieldVisualLayerData()
{
	if(m_GoresDistanceFieldBuildLoadedVisualLayerData < 0)
		return;
	if(const CLayers *pLayers = Layers())
	{
		if(IMap *pMap = pLayers->Map())
		{
			if(pMap == m_pGoresDistanceFieldBuildMap)
				pMap->UnloadData(m_GoresDistanceFieldBuildLoadedVisualLayerData);
		}
	}
	m_GoresDistanceFieldBuildLoadedVisualLayerData = -1;
}

void CQmGores::StartGoresDistanceFieldBuild()
{
	m_GoresDistanceFieldValid = false;
	ResetGoresDistanceFieldBuild();

	const CCollision *pCollision = Collision();
	if(!pCollision)
		return;

	const CTile *pGame = pCollision->GameLayer();
	if(!pGame)
		return;
	const CTile *pFront = pCollision->FrontLayer();
	const CTeleTile *pTele = pCollision->TeleLayer();

	const int Width = pCollision->GetWidth();
	const int Height = pCollision->GetHeight();
	if(Width <= 0 || Height <= 0)
		return;

	const int64_t MapSize64 = (int64_t)Width * Height;
	if(MapSize64 <= 0 || MapSize64 > std::numeric_limits<int>::max())
		return;
	const int MapSize = (int)MapSize64;

	m_pGoresDistanceFieldBuildMap = Layers() ? Layers()->Map() : nullptr;
	m_pGoresDistanceFieldBuildGameLayer = pGame;
	m_pGoresDistanceFieldBuildFrontLayer = pFront;
	m_pGoresDistanceFieldBuildTeleLayer = pTele;
	m_vGoresCMap.reserve((size_t)MapSize);
	m_vGoresDistanceFieldBuildRestrictions.reserve((size_t)MapSize);
	m_vGoresDistanceFieldBuildFinishIndices.reserve(16);
	m_GoresDistanceFieldBuildMapSize = MapSize;
	m_GoresDistanceFieldWidth = Width;
	m_GoresDistanceFieldHeight = Height;
	m_GoresDistanceFieldBuildStage = EGoresDistanceFieldBuildStage::SCAN_TILES;
}

void CQmGores::ContinueGoresDistanceFieldBuild()
{
	if(!IsGoresDistanceFieldBuildContextCurrent())
	{
		FailGoresDistanceFieldBuild();
		return;
	}

	switch(m_GoresDistanceFieldBuildStage)
	{
	case EGoresDistanceFieldBuildStage::IDLE:
		return;
	case EGoresDistanceFieldBuildStage::SCAN_TILES:
		StepGoresDistanceFieldTileScan(GORES_DISTANCE_FIELD_TILE_SCAN_BUDGET);
		break;
	case EGoresDistanceFieldBuildStage::SCAN_VISUAL_LAYERS:
		StepGoresDistanceFieldVisualLayers(GORES_DISTANCE_FIELD_VISUAL_TILE_BUDGET);
		break;
	case EGoresDistanceFieldBuildStage::BUILD_TERRAIN:
		StepGoresDistanceFieldTerrain(TERRAIN_SCAN_BUDGET);
		break;
	case EGoresDistanceFieldBuildStage::INIT_QUEUE:
		StepGoresDistanceFieldQueueInit(GORES_DISTANCE_FIELD_QUEUE_INIT_BUDGET);
		break;
	case EGoresDistanceFieldBuildStage::DIJKSTRA:
		StepGoresDistanceFieldDijkstra(GORES_DISTANCE_FIELD_DIJKSTRA_BUDGET);
		break;
	case EGoresDistanceFieldBuildStage::CHECK_REACHABLE_START:
		StepGoresDistanceFieldReachableStartCheck(GORES_DISTANCE_FIELD_REACHABLE_SCAN_BUDGET);
		break;
	}
}

bool CQmGores::IsGoresDistanceFieldBuildContextCurrent() const
{
	if(!m_GoresDistanceFieldValid && m_GoresDistanceFieldBuildStage == EGoresDistanceFieldBuildStage::IDLE)
		return true;
	const CCollision *pCollision = Collision();
	if(!pCollision)
		return false;
	if(pCollision->GetWidth() != m_GoresDistanceFieldWidth ||
		pCollision->GetHeight() != m_GoresDistanceFieldHeight)
		return false;
	if(pCollision->GameLayer() != m_pGoresDistanceFieldBuildGameLayer ||
		pCollision->FrontLayer() != m_pGoresDistanceFieldBuildFrontLayer ||
		pCollision->TeleLayer() != m_pGoresDistanceFieldBuildTeleLayer)
		return false;
	const CLayers *pLayers = Layers();
	return (pLayers ? pLayers->Map() : nullptr) == m_pGoresDistanceFieldBuildMap;
}

void CQmGores::FailGoresDistanceFieldBuild()
{
	m_GoresDistanceFieldValid = false;
	ResetGoresDistanceFieldBuild();
}

void CQmGores::CompleteGoresDistanceFieldBuild()
{
	++m_GoresDebugRouteRevision;
	m_GoresDistanceFieldValid = true;
	ResetGoresDistanceFieldBuild();
}

void CQmGores::StepGoresDistanceFieldTileScan(int Budget)
{
	const CCollision *pCollision = Collision();
	if(!pCollision || m_GoresDistanceFieldBuildMapSize <= 0)
	{
		FailGoresDistanceFieldBuild();
		return;
	}

	const CTile *pGame = pCollision->GameLayer();
	if(!pGame)
	{
		FailGoresDistanceFieldBuild();
		return;
	}
	const CTile *pFront = pCollision->FrontLayer();
	const CTeleTile *pTele = pCollision->TeleLayer();
	const int MapSize = m_GoresDistanceFieldBuildMapSize;
	const int Width = m_GoresDistanceFieldWidth;
	const auto FrontAt = [&](int Index) { return pFront ? pFront[Index].m_Index : (unsigned char)TILE_AIR; };
	const auto IsDeath = [&](int Index) { return pGame[Index].m_Index == TILE_DEATH || FrontAt(Index) == TILE_DEATH; };
	const int Start = m_GoresDistanceFieldBuildCursor;
	ConsumeQmBudgetedWork(m_GoresDistanceFieldBuildCursor, MapSize, std::min(Budget, MapSize - Start));
	m_vGoresCMap.resize((size_t)m_GoresDistanceFieldBuildCursor);
	m_vGoresDistanceFieldBuildRestrictions.resize((size_t)m_GoresDistanceFieldBuildCursor);
	for(int Index = Start; Index < m_GoresDistanceFieldBuildCursor; ++Index)
	{
		const int Tile = pGame[Index].m_Index;
		const int FrontTile = FrontAt(Index);
		// 顺带记录潜在起点（游戏层/前景层同格只记一次），供路线显示按需查询，避免每帧全图扫描。
		const bool IsStart = m_GoresRouteStartIndex.AddTile(Index, Tile, FrontTile);
		const bool IsFinish = Tile == TILE_FINISH || FrontTile == TILE_FINISH;
		unsigned char &Flags = m_vGoresCMap[(size_t)Index];
		if(IsDeath(Index))
			Flags |= GORES_ROUTE_DEATH;
		if(QmMapProgress::IsSolidGround(Tile, FrontTile))
			Flags |= GORES_ROUTE_WALL;
		if(QmMapProgress::IsWaterTile(Tile) || QmMapProgress::IsWaterTile(FrontTile))
			Flags |= GORES_ROUTE_WATER;
		if((Flags & (GORES_ROUTE_DEATH | GORES_ROUTE_WALL)) || !HasGoresTeeClearance(pCollision, pGame, pFront, Index))
			Flags |= GORES_ROUTE_BLOCKED;
		else
		{
			if(QmMapProgress::NearDeathTile(Index, Width, MapSize, IsDeath))
				Flags |= GORES_ROUTE_NEAR_DEATH;
			const int Restrictions = pCollision->GetMoveRestrictions(nullptr, nullptr, pCollision->GetPos(Index), 18.0f, Index);
			m_vGoresDistanceFieldBuildRestrictions[(size_t)Index] = (unsigned char)Restrictions;
			const bool SolidBelow = Index < MapSize - Width && QmMapProgress::IsSolidGround(pGame[Index + Width].m_Index, FrontAt(Index + Width));
			if(QmMapProgress::IsSupportedGround((Flags & GORES_ROUTE_WATER) != 0, SolidBelow, Restrictions))
				Flags |= GORES_ROUTE_SUPPORTED;
			if(IsStart)
				m_GoresDistanceFieldBuildHadStart = true;
			if(IsFinish)
				m_vGoresDistanceFieldBuildFinishIndices.push_back(Index);
		}

		if(pTele)
		{
			const int TeleType = pTele[Index].m_Type;
			const int TeleNumber = pTele[Index].m_Number;
			if(IsDirectTeleportInputTileForGoresDistanceField(TeleType) && TeleNumber > 0)
			{
				if((int)m_vvGoresDistanceFieldBuildDirectTeleInputs.size() < TeleNumber)
					m_vvGoresDistanceFieldBuildDirectTeleInputs.resize(TeleNumber);
				m_vvGoresDistanceFieldBuildDirectTeleInputs[(size_t)TeleNumber - 1].push_back(Index);
			}
			else if(TeleType == TILE_TELEOUT && TeleNumber > 0)
				m_aGoresDistanceFieldBuildHasTeleOut[(size_t)TeleNumber] = true;
		}
	}

	if(m_GoresDistanceFieldBuildCursor < MapSize)
		return;

	if(!m_GoresDistanceFieldBuildHadStart || m_vGoresDistanceFieldBuildFinishIndices.empty())
	{
		FailGoresDistanceFieldBuild();
		return;
	}

	m_GoresDistanceFieldBuildCursor = 0;
	m_GoresDistanceFieldBuildGroup = 0;
	m_GoresDistanceFieldBuildLayer = 0;
	m_GoresDistanceFieldBuildStage = EGoresDistanceFieldBuildStage::SCAN_VISUAL_LAYERS;
}

void CQmGores::StepGoresDistanceFieldVisualLayers(int Budget)
{
	if(m_GoresDistanceFieldBuildMapSize <= 0)
	{
		FailGoresDistanceFieldBuild();
		return;
	}

	if(const CLayers *pLayers = Layers())
	{
		if(IMap *pMap = pLayers->Map())
		{
			if(m_vGoresDistanceFieldBuildWaterImages.empty())
			{
				int ImageStart = 0;
				int ImageCount = 0;
				pMap->GetType(MAPITEMTYPE_IMAGE, &ImageStart, &ImageCount);
				m_vGoresDistanceFieldBuildWaterImages.assign((size_t)std::max(ImageCount, 0), 0);
				const auto DataIndex = [](const CMapItemLayerTilemap *pLayer, auto pIndex) {
					return pLayer ? pLayer->*pIndex : -1;
				};
				const std::array aCollisionDataIndices{
					DataIndex(pLayers->GameLayer(), &CMapItemLayerTilemap::m_Data),
					DataIndex(pLayers->FrontLayer(), &CMapItemLayerTilemap::m_Front),
					DataIndex(pLayers->TeleLayer(), &CMapItemLayerTilemap::m_Tele),
					DataIndex(pLayers->SpeedupLayer(), &CMapItemLayerTilemap::m_Speedup),
					DataIndex(pLayers->SwitchLayer(), &CMapItemLayerTilemap::m_Switch),
					DataIndex(pLayers->TuneLayer(), &CMapItemLayerTilemap::m_Tune),
				};
				for(int ImageIndex = 0; ImageIndex < ImageCount; ++ImageIndex)
				{
					const auto ImageItem = MapRenderItems::ReadImage(*pMap, ImageStart + ImageIndex);
					// 碰撞层在整张地图的使用期间借用这些数据。
					if(!ImageItem || std::find(aCollisionDataIndices.begin(), aCollisionDataIndices.end(), ImageItem->m_ImageName) != aCollisionDataIndices.end())
						continue;

					const char *pImageName = pMap->GetDataString(ImageItem->m_ImageName);
					m_vGoresDistanceFieldBuildWaterImages[(size_t)ImageIndex] = IsGoresWaterImage(pImageName);
					pMap->UnloadData(ImageItem->m_ImageName);
				}
			}

			int WorkLeft = std::max(0, Budget);
			for(; m_GoresDistanceFieldBuildGroup < pLayers->NumGroups(); ++m_GoresDistanceFieldBuildGroup)
			{
				const CMapItemGroup *pGroup = pLayers->GetGroup(m_GoresDistanceFieldBuildGroup);
				if(!pGroup)
					continue;

				for(; m_GoresDistanceFieldBuildLayer < pGroup->m_NumLayers; ++m_GoresDistanceFieldBuildLayer)
				{
					const CMapItemLayer *pLayer = pLayers->GetLayer(pGroup->m_StartLayer + m_GoresDistanceFieldBuildLayer);
					if(!pLayer || pLayer->m_Type != LAYERTYPE_TILES)
						continue;

					const auto *pTilemap = reinterpret_cast<const CMapItemLayerTilemap *>(pLayer);
					if(pTilemap->m_Flags != 0 ||
						pTilemap->m_Width != m_GoresDistanceFieldWidth ||
						pTilemap->m_Height != m_GoresDistanceFieldHeight ||
						pTilemap->m_Image < 0 ||
						pTilemap->m_Image >= (int)m_vGoresDistanceFieldBuildWaterImages.size())
						continue;

					if(!m_vGoresDistanceFieldBuildWaterImages[(size_t)pTilemap->m_Image])
						continue;

					if(pMap->GetDataSize(pTilemap->m_Data) / (int)sizeof(CTile) < m_GoresDistanceFieldBuildMapSize)
						continue;

					if(m_GoresDistanceFieldBuildLoadedVisualLayerData != pTilemap->m_Data)
					{
						ReleaseGoresDistanceFieldVisualLayerData();
						m_GoresDistanceFieldBuildLoadedVisualLayerData = pTilemap->m_Data;
					}
					const CTile *pLayerTiles = static_cast<const CTile *>(pMap->GetData(pTilemap->m_Data));
					if(!pLayerTiles)
					{
						ReleaseGoresDistanceFieldVisualLayerData();
						continue;
					}

					const int End = m_GoresDistanceFieldBuildCursor + std::min(m_GoresDistanceFieldBuildMapSize - m_GoresDistanceFieldBuildCursor, WorkLeft);
					for(int Index = m_GoresDistanceFieldBuildCursor; Index < End; ++Index)
					{
						if(pLayerTiles[Index].m_Index == TILE_AIR)
							continue;

						m_vGoresCMap[(size_t)Index] |= GORES_ROUTE_WATER;
					}

					WorkLeft -= End - m_GoresDistanceFieldBuildCursor;
					m_GoresDistanceFieldBuildCursor = End;
					if(m_GoresDistanceFieldBuildCursor < m_GoresDistanceFieldBuildMapSize)
						return;
					ReleaseGoresDistanceFieldVisualLayerData();
					m_GoresDistanceFieldBuildCursor = 0;
					if(WorkLeft <= 0)
					{
						++m_GoresDistanceFieldBuildLayer;
						return;
					}
				}
				m_GoresDistanceFieldBuildLayer = 0;
			}
		}
	}

	m_vGoresTerrainPenalty.reserve((size_t)m_GoresDistanceFieldBuildMapSize);
	m_vGoresDistanceToFinish.reserve((size_t)m_GoresDistanceFieldBuildMapSize);
	m_vGoresRouteNext.reserve((size_t)m_GoresDistanceFieldBuildMapSize);
	m_GoresDistanceFieldBuildStage = EGoresDistanceFieldBuildStage::BUILD_TERRAIN;
}

void CQmGores::StepGoresDistanceFieldTerrain(int Budget)
{
	const auto Read = [&](int Index) {
		const unsigned char Flags = m_vGoresCMap[(size_t)Index];
		return QmMapProgress::STerrainSource{(Flags & GORES_ROUTE_DEATH) != 0, (Flags & GORES_ROUTE_WATER) != 0, (Flags & GORES_ROUTE_WALL) != 0};
	};
	const auto Write = [&](int, int Penalty) {
		m_vGoresTerrainPenalty.push_back(Penalty);
		m_vGoresDistanceToFinish.push_back(QmMapProgress::INF);
		m_vGoresRouteNext.push_back(-1);
	};
	if(!m_GoresTerrainBuilder.Step(m_GoresDistanceFieldWidth, m_GoresDistanceFieldBuildMapSize, Budget, Read, Write))
		return;
	m_GoresDistanceFieldBuildCursor = 0;
	m_GoresDistanceFieldBuildStage = EGoresDistanceFieldBuildStage::INIT_QUEUE;
}

void CQmGores::RelaxGoresDistance(int Index, int Next, const QmMapProgress::SRouteCost &Cost)
{
	if((m_vGoresCMap[(size_t)Index] & (GORES_ROUTE_BLOCKED | GORES_ROUTE_SETTLED)) || Cost.m_Length == QmMapProgress::INF)
		return;

	// 只为已入队但尚未结算的格子保存完整代价。结算前长度槽暂存其在候选表中的位置。
	int &Slot = m_vGoresDistanceToFinish[(size_t)Index];
	if(Slot == QmMapProgress::INF)
	{
		Slot = (int)m_vGoresFrontier.size();
		m_vGoresFrontier.emplace_back(Cost, Index);
	}
	else
	{
		auto &Best = m_vGoresFrontier[(size_t)Slot].first;
		if(!(Cost < Best))
			return;
		Best = Cost;
	}
	m_vGoresRouteNext[(size_t)Index] = Next;
	m_GoresDistanceFieldBuildQueue.emplace(Cost, Index);
}

void CQmGores::StepGoresDistanceFieldQueueInit(int Budget)
{
	constexpr auto Zero = QmMapProgress::SRouteCost::Zero();
	const int Total = (int)m_vGoresDistanceFieldBuildFinishIndices.size();
	const int End = m_GoresDistanceFieldBuildCursor + std::clamp(Budget, 0, Total - m_GoresDistanceFieldBuildCursor);
	for(int Cursor = m_GoresDistanceFieldBuildCursor; Cursor < End; ++Cursor)
	{
		const int FinishIndex = m_vGoresDistanceFieldBuildFinishIndices[(size_t)Cursor];
		RelaxGoresDistance(FinishIndex, -1, Zero);
	}
	m_GoresDistanceFieldBuildCursor = End;
	if(m_GoresDistanceFieldBuildCursor < Total)
		return;

	if(m_GoresDistanceFieldBuildQueue.empty())
	{
		FailGoresDistanceFieldBuild();
		return;
	}
	m_GoresDistanceFieldBuildStage = EGoresDistanceFieldBuildStage::DIJKSTRA;
}

void CQmGores::StepGoresDistanceFieldDijkstra(int Budget)
{
	const CCollision *pCollision = Collision();
	if(!pCollision || !pCollision->GameLayer() || m_GoresDistanceFieldWidth <= 0)
	{
		FailGoresDistanceFieldBuild();
		return;
	}
	const CTeleTile *pTele = pCollision->TeleLayer();
	const int Width = m_GoresDistanceFieldWidth;
	const int Height = m_GoresDistanceFieldHeight;

	int WorkLeft = std::max(0, Budget);
	while(WorkLeft > 0)
	{
		if(m_GoresDistanceFieldBuildPendingTeleNumber > 0)
		{
			const int TeleIndex = m_GoresDistanceFieldBuildPendingTeleNumber - 1;
			if(TeleIndex < 0 || TeleIndex >= (int)m_vvGoresDistanceFieldBuildDirectTeleInputs.size())
			{
				m_GoresDistanceFieldBuildPendingTeleNumber = 0;
				m_GoresDistanceFieldBuildPendingTeleCursor = 0;
				continue;
			}
			const auto &vInputs = m_vvGoresDistanceFieldBuildDirectTeleInputs[(size_t)TeleIndex];
			while(WorkLeft > 0 && m_GoresDistanceFieldBuildPendingTeleCursor < (int)vInputs.size())
			{
				--WorkLeft;
				RelaxGoresDistance(vInputs[(size_t)m_GoresDistanceFieldBuildPendingTeleCursor], m_GoresDistanceFieldBuildPendingTeleOut, m_GoresDistanceFieldBuildPendingTeleCost);
				++m_GoresDistanceFieldBuildPendingTeleCursor;
			}
			if(m_GoresDistanceFieldBuildPendingTeleCursor < (int)vInputs.size())
				return;
			m_GoresDistanceFieldBuildPendingTeleNumber = 0;
			m_GoresDistanceFieldBuildPendingTeleCursor = 0;
			continue;
		}

		if(m_GoresDistanceFieldBuildQueue.empty())
			break;

		{
			--WorkLeft;
			const auto CurDistance = m_GoresDistanceFieldBuildQueue.top().first;
			const int Cur = m_GoresDistanceFieldBuildQueue.top().second;
			m_GoresDistanceFieldBuildQueue.pop();
			// 所有边的各项增量都非负，首次出队即为最优。旧队列项由结算位过滤。
			if(m_vGoresCMap[(size_t)Cur] & GORES_ROUTE_SETTLED)
				continue;
			m_vGoresCMap[(size_t)Cur] |= GORES_ROUTE_SETTLED;
			const int Slot = m_vGoresDistanceToFinish[(size_t)Cur];
			const auto &Last = m_vGoresFrontier.back();
			m_vGoresFrontier[(size_t)Slot] = Last;
			m_vGoresDistanceToFinish[(size_t)Last.second] = Slot;
			m_vGoresFrontier.pop_back();
			m_vGoresDistanceToFinish[(size_t)Cur] = CurDistance.m_Length;

			const int X = Cur % Width;
			const int Y = Cur / Width;
			const unsigned char Flags = m_vGoresCMap[(size_t)Cur];
			const bool Water = (Flags & GORES_ROUTE_WATER) != 0;
			const bool NearDeath = (Flags & GORES_ROUTE_NEAR_DEATH) != 0;
			const bool Standable = !Water && (Flags & GORES_ROUTE_SUPPORTED) != 0;
			const int Penalty = m_vGoresTerrainPenalty[(size_t)Cur];
			const auto WalkCost = CurDistance.AddTile(Water, NearDeath, Penalty, Standable);
			const int aDx[4] = {1, -1, 0, 0};
			const int aDy[4] = {0, 0, 1, -1};
			const int aBlockedDirection[4] = {CANTMOVE_LEFT, CANTMOVE_RIGHT, CANTMOVE_UP, CANTMOVE_DOWN};

			for(int Dir = 0; Dir < 4; ++Dir)
			{
				const int PredX = X + aDx[Dir];
				const int PredY = Y + aDy[Dir];
				if(PredX < 0 || PredY < 0 || PredX >= Width || PredY >= Height)
					continue;

				const int PredIndex = PredY * Width + PredX;
				if(m_vGoresDistanceFieldBuildRestrictions[(size_t)PredIndex] & aBlockedDirection[Dir])
					continue;

				const int PredTeleType = pTele ? pTele[PredIndex].m_Type : 0;
				if(PredTeleType == TILE_TELECHECKIN || PredTeleType == TILE_TELECHECKINEVIL ||
					(IsDirectTeleportInputTileForGoresDistanceField(PredTeleType) && m_aGoresDistanceFieldBuildHasTeleOut[pTele[PredIndex].m_Number]))
					continue;
				RelaxGoresDistance(PredIndex, Cur, WalkCost);
			}

			if(pTele && pTele[Cur].m_Type == TILE_TELEOUT)
			{
				const int TeleNumber = pTele[Cur].m_Number;
				if(TeleNumber > 0 && (int)m_vvGoresDistanceFieldBuildDirectTeleInputs.size() >= TeleNumber)
				{
					m_GoresDistanceFieldBuildPendingTeleNumber = TeleNumber;
					m_GoresDistanceFieldBuildPendingTeleCursor = 0;
					m_GoresDistanceFieldBuildPendingTeleOut = Cur;
					m_GoresDistanceFieldBuildPendingTeleCost = CurDistance.AddTile(Water, NearDeath, Penalty, Standable, true);
				}
			}
		}
	}

	if(!m_GoresDistanceFieldBuildQueue.empty() || m_GoresDistanceFieldBuildPendingTeleNumber > 0)
		return;
	m_GoresDistanceFieldBuildCursor = 0;
	m_GoresDistanceFieldBuildStage = EGoresDistanceFieldBuildStage::CHECK_REACHABLE_START;
}

void CQmGores::StepGoresDistanceFieldReachableStartCheck(int Budget)
{
	const CCollision *pCollision = Collision();
	if(!pCollision || !pCollision->GameLayer())
	{
		FailGoresDistanceFieldBuild();
		return;
	}
	const CTile *pGame = pCollision->GameLayer();
	const CTile *pFront = pCollision->FrontLayer();
	static constexpr int DISTANCE_INF = std::numeric_limits<int>::max();
	const int End = m_GoresDistanceFieldBuildCursor + std::clamp(Budget, 0, m_GoresDistanceFieldBuildMapSize - m_GoresDistanceFieldBuildCursor);
	for(int Index = m_GoresDistanceFieldBuildCursor; Index < End; ++Index)
	{
		const int Tile = pGame[Index].m_Index;
		const int FrontTile = pFront ? pFront[Index].m_Index : (unsigned char)TILE_AIR;
		const bool IsStart = Tile == TILE_START || FrontTile == TILE_START;
		if(IsStart && m_vGoresDistanceToFinish[(size_t)Index] != DISTANCE_INF)
		{
			m_GoresStartDistanceToFinish = m_vGoresDistanceToFinish[(size_t)Index];
			CompleteGoresDistanceFieldBuild();
			return;
		}
	}

	m_GoresDistanceFieldBuildCursor = End;
	if(m_GoresDistanceFieldBuildCursor < m_GoresDistanceFieldBuildMapSize)
		return;

	FailGoresDistanceFieldBuild();
}

void CQmGores::ApplyGoresFastInputLink()
{
	if(Client()->State() != IClient::STATE_ONLINE)
	{
		ResetGoresConfigOverrides();
		m_GoresModeStateKnown = false;
		m_PrevGoresModeActive = false;
		m_GoresGameModeStateKnown = false;
		m_PrevGoresGameMode = false;
		return;
	}

	const bool StateWasKnown = m_GoresModeStateKnown;
	const bool GoresGameMode = IsGoresGameMode();
	// 状态未知时也必须以"当前确实处于 Gores 模式"为准，否则进入任意服务器
	// 都会被当成进入 Gores 模式，从而误触发 qm_gores 自动开启。
	const bool GoresGameModeEntered = GoresGameMode && (!m_GoresGameModeStateKnown || !m_PrevGoresGameMode);
	const bool GoresGameModeLeft = m_GoresGameModeStateKnown && m_PrevGoresGameMode && !GoresGameMode;
	// 与禅模式同理：临时接管生效期间必须登记写盘覆盖，否则在 Gores 状态下退出会把这几个
	// 接管值写进配置，下次启动就分不清是自动接管还是用户自己开的。
	// pOwnerId 为空 = 只保护落盘、不锁定设置页开关：用于"进入时启用一次"的一次性接管，
	// 用户随后仍可手动开关（用户改值时纯函数会自行释放接管）；持续强制的项才传来源并灰化。
	const auto ApplyGoresSaveOverride = [this](const char *pScriptName, const SQmFocusConfigOverrideState &State, bool OwnedBefore, const char *pOwnerId) {
		if(State.m_AutoChangedValue != OwnedBefore)
			ConfigManager()->SetSaveValueOverride(pScriptName, State.m_AutoChangedValue, State.m_SavedValue, pOwnerId);
	};
	const bool GoresAutoEnableOwnedBefore = m_GoresAutoEnableOverride.m_AutoChangedValue;
	bool GoresAutoEnableChanged = false;
	const int GoresEnabled = ApplyQmGoresAutoEnableConfig(m_GoresAutoEnableOverride, GoresGameModeEntered, GoresGameModeLeft, g_Config.m_QmGoresAutoEnable != 0, g_Config.m_QmGores, GoresAutoEnableChanged);
	if(GoresAutoEnableChanged)
		g_Config.m_QmGores = GoresEnabled;
	// 总开关是一次性启用：进入 Gores 服务器时打开一次即撒手，之后用户可随手关，
	// 只保留"退出不把自动值写进配置"的落盘保护。
	ApplyGoresSaveOverride("qm_gores", m_GoresAutoEnableOverride, GoresAutoEnableOwnedBefore, nullptr);
	m_GoresGameModeStateKnown = true;
	m_PrevGoresGameMode = GoresGameMode;
	if(!m_GoresModeStateKnown)
		m_GoresModeStateKnown = true;

	bool TcFastInputChanged = false;
	bool TcFastInputOthersChanged = false;
	const bool GoresActive = g_Config.m_QmGores != 0;
	const bool TcFastInputOwnedBefore = m_GoresFastInputOverride.m_AutoChangedValue;
	const bool TcFastInputOthersOwnedBefore = m_GoresFastInputOthersOverride.m_AutoChangedValue;
	const int QmFastInput = ApplyQmGoresLinkedConfig(m_GoresFastInputOverride, GoresActive, g_Config.m_QmGoresFastInput != 0, g_Config.m_QmFastInput, TcFastInputChanged);
	const int QmFastInputOthers = ApplyQmGoresLinkedConfig(m_GoresFastInputOthersOverride, GoresActive, g_Config.m_QmGoresFastInputOthers != 0, g_Config.m_QmFastInputOthers, TcFastInputOthersChanged);
	if(TcFastInputChanged)
		g_Config.m_QmFastInput = QmFastInput;
	if(TcFastInputOthersChanged)
		g_Config.m_QmFastInputOthers = QmFastInputOthers;
	// 快速输入联动随 Gores 模式持续强制，保持灰化与来源提示。
	ApplyGoresSaveOverride("qm_fast_input", m_GoresFastInputOverride, TcFastInputOwnedBefore, "qm_gores_mode");
	ApplyGoresSaveOverride("qm_fast_input_others", m_GoresFastInputOthersOverride, TcFastInputOthersOwnedBefore, "qm_gores_mode");
	// 分身锤只在"进入 Gores 模式"那一帧关一次，之后不再持续接管 cl_dummy_hammer：
	// 持续覆盖会让用户重新打开的分身锤被反复压回 0，看起来像开关被锁住。
	// 激活/去激活边界：qm_gores 0→1 视为进入（含自动启用在连服首帧打开的情况），1→0 视为退出。
	const bool GoresModeActivated = GoresActive && !m_PrevGoresModeActive;
	const bool GoresModeDeactivated = StateWasKnown && m_PrevGoresModeActive && !GoresActive;
	const bool DummyHammerOwnedBefore = m_GoresDummyHammerOverride.m_AutoChangedValue;
	bool DummyHammerChanged = false;
	const int DummyHammer = ApplyQmGoresDummyHammerConfig(m_GoresDummyHammerOverride, GoresModeActivated, GoresModeDeactivated, g_Config.m_QmGoresDisableDummyHammer != 0, g_Config.m_ClDummyHammer, DummyHammerChanged);
	if(DummyHammerChanged)
		g_Config.m_ClDummyHammer = DummyHammer;
	ApplyGoresSaveOverride("cl_dummy_hammer", m_GoresDummyHammerOverride, DummyHammerOwnedBefore, nullptr);
	if(!StateWasKnown)
		m_PrevGoresModeActive = GoresActive;
	if(StateWasKnown && GoresActive != m_PrevGoresModeActive)
	{
		char aGoresMsg[128];
		str_format(aGoresMsg, sizeof(aGoresMsg), "%s%s: %s",
			GoresActive ? "[[$FF7F7F]]" : "[[$A5FFA5]]",
			Localize("Gores Mode"),
			Localize(GoresActive ? "On" : "Off"));
		GameClient()->Echo(aGoresMsg);
	}

	const bool FastInputConfigChanged = TcFastInputChanged || TcFastInputOthersChanged || DummyHammerChanged;

	m_PrevGoresModeActive = GoresActive;

	if(FastInputConfigChanged)
	{
		GameClient()->RequestPredictionRefresh();
	}
}

void CQmGores::ResetGoresConfigOverrides()
{
	bool Changed = false;
	g_Config.m_QmGores = ResetQmConfigOverride(m_GoresAutoEnableOverride, g_Config.m_QmGores, 1, Changed);
	g_Config.m_QmFastInput = ResetQmConfigOverride(m_GoresFastInputOverride, g_Config.m_QmFastInput, 1, Changed);
	g_Config.m_QmFastInputOthers = ResetQmConfigOverride(m_GoresFastInputOthersOverride, g_Config.m_QmFastInputOthers, 1, Changed);
	g_Config.m_ClDummyHammer = ResetQmConfigOverride(m_GoresDummyHammerOverride, g_Config.m_ClDummyHammer, 0, Changed);
	// 恢复之后必须解除写盘覆盖，否则这些配置项会一直按接管前的旧值保存。
	ConfigManager()->SetSaveValueOverride("qm_gores", false);
	ConfigManager()->SetSaveValueOverride("qm_fast_input", false);
	ConfigManager()->SetSaveValueOverride("qm_fast_input_others", false);
	ConfigManager()->SetSaveValueOverride("cl_dummy_hammer", false);
	m_GoresGameModeStateKnown = false;
	m_PrevGoresGameMode = false;
}

int CQmGores::FindGoresDebugRouteStart(int Dummy) const
{
	const CCollision *pCollision = Collision();
	if(!pCollision || !m_GoresDistanceFieldValid)
		return -1;

	const int Width = pCollision->GetWidth();
	const int Height = pCollision->GetHeight();
	const int64_t MapCellCount64 = (int64_t)Width * Height;
	if(MapCellCount64 <= 0 || MapCellCount64 > std::numeric_limits<int>::max())
		return -1;
	const int MapCellCount = (int)MapCellCount64;
	static constexpr int DISTANCE_INF = std::numeric_limits<int>::max();
	if(MapCellCount <= 0 ||
		m_GoresDistanceFieldWidth != Width ||
		m_GoresDistanceFieldHeight != Height ||
		m_vGoresCMap.size() != (size_t)MapCellCount ||
		m_vGoresDistanceToFinish.size() != (size_t)MapCellCount)
		return -1;

	const int Slot = GoresMapProgressSlot(Dummy);
	if(Slot == 1 && !Client()->DummyConnected())
		return -1;

	const auto Position = GoresMapProgressPosition(GoresMapProgressClientId(Slot));
	if(!Position)
		return -1;

	const CTile *pGame = pCollision->GameLayer();
	if(!pGame)
		return -1;
	const CTile *pFront = pCollision->FrontLayer();

	const vec2 RefPos = *Position;
	const auto IsReachableIndex = [&](int Index) {
		return Index >= 0 && Index < MapCellCount &&
		       m_vGoresDistanceToFinish[(size_t)Index] != DISTANCE_INF;
	};

	int StartIndex = pCollision->GetPureMapIndex(RefPos);
	// 起点候选已在距离场构建期随递增扫描登记，此处不再全图扫描。
	// 保留原有的「玩家所在格不可达时才改选起点格」守卫：远程在同一重构里去掉了该守卫，
	// 但那会让「可达但非起点格」的情形改从最近的起点格出发——属可观察行为变化，
	// 且与本次性能优化的意图（消除全图扫描）无关，故此处只吸收缓存收益、不改判定。
	if(!IsReachableIndex(StartIndex))
	{
		StartIndex = m_GoresRouteStartIndex.FindClosest(
			RefPos, StartIndex,
			[&](int Index) { return IsReachableIndex(Index) && (pGame[Index].m_Index == TILE_START || (pFront && pFront[Index].m_Index == TILE_START)); },
			[&](int Index) { return pCollision->GetPos(Index); });
	}

	if(!IsReachableIndex(StartIndex))
		return -1;

	return StartIndex;
}

bool CQmGores::BuildGoresDebugRoute(std::vector<vec2> &vRoutePoints, int Dummy, int StartIndex)
{
	vRoutePoints.clear();

	const CCollision *pCollision = Collision();
	if(IsDDraceMapProgressMap())
	{
		if(!pCollision)
			return false;
		if(!m_aQmDDraceProgress[GoresMapProgressSlot(Dummy)].BuildRoute(m_vDDraceDebugRouteIndices))
			return false;
		for(const int Index : m_vDDraceDebugRouteIndices)
			vRoutePoints.push_back(pCollision->GetPos(Index));
		return !vRoutePoints.empty();
	}
	if(!pCollision || !m_GoresDistanceFieldValid)
		return false;

	const int Width = pCollision->GetWidth();
	const int Height = pCollision->GetHeight();
	const int64_t MapCellCount64 = (int64_t)Width * Height;
	if(MapCellCount64 <= 0 || MapCellCount64 > std::numeric_limits<int>::max())
		return false;
	const int MapCellCount = (int)MapCellCount64;
	if(m_GoresDistanceFieldWidth != Width || m_GoresDistanceFieldHeight != Height ||
		m_vGoresRouteNext.size() != (size_t)MapCellCount || m_vGoresDistanceToFinish.size() != (size_t)MapCellCount ||
		StartIndex < 0 || StartIndex >= MapCellCount || m_vGoresDistanceToFinish[(size_t)StartIndex] == QmMapProgress::INF)
		return false;

	// 按距离场保存的后继还原路线，传送入口只连向选中的出口。
	m_GoresDebugRouteVisited.Begin((size_t)MapCellCount);
	for(int Index = StartIndex; Index >= 0; Index = m_vGoresRouteNext[(size_t)Index])
	{
		if(Index >= MapCellCount || !m_GoresDebugRouteVisited.Visit((size_t)Index))
			return false;
		vRoutePoints.push_back(pCollision->GetPos(Index));
	}
	return true;
}

void CQmGores::RenderGoresDebugRoute()
{
	if(!ShouldRenderGoresDebugRoute(Client()->State() == IClient::STATE_ONLINE, g_Config.m_QmPlayerStatsMapProgressDbgRoute != 0, IsGoresMapProgressEnabled()))
	{
		m_GoresDebugRouteCache.Invalidate();
		return;
	}

	EnsureGoresDistanceField();
	CQmRouteRenderCache::SKey Key;
	Key.m_Dummy = std::clamp(g_Config.m_ClDummy, 0, NUM_DUMMIES - 1);
	const int Slot = GoresMapProgressSlot(Key.m_Dummy);
	Key.m_ClientId = GoresMapProgressClientId(Slot);
	Key.m_DDrace = IsDDraceMapProgressMap();
	if(Key.m_DDrace)
	{
		const auto &Progress = m_aQmDDraceProgress[Slot];
		Key.m_StartIndex = Progress.RouteIndex();
		Key.m_Revision = Progress.RouteRevision();
		Key.m_Segment = Progress.UsesSegmentRoute();
	}
	else
	{
		Key.m_StartIndex = FindGoresDebugRouteStart(Key.m_Dummy);
		Key.m_Revision = m_GoresDebugRouteRevision;
	}
	if(!m_GoresDebugRouteCache.Update(Key, [&](std::vector<vec2> &vPoints) {
		   return BuildGoresDebugRoute(vPoints, Key.m_Dummy, Key.m_StartIndex);
	   }))
		return;

	float ScreenX0 = 0.0f;
	float ScreenY0 = 0.0f;
	float ScreenX1 = 0.0f;
	float ScreenY1 = 0.0f;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);

	constexpr float DotSize = 6.0f;
	constexpr float StartDotSize = 8.0f;
	const float Margin = 48.0f;
	auto &vRouteDots = m_vGoresDebugRouteDots;
	vRouteDots.clear();
	try
	{
		vRouteDots.reserve(512);
	}
	catch(const std::bad_alloc &)
	{
		return;
	}

	Graphics()->TextureClear();
	Graphics()->QuadsBegin();
	Graphics()->SetColor(0.15f, 1.0f, 0.45f, 0.95f);
	bool HasStartDot = false;
	IGraphics::CQuadItem StartDot(0.0f, 0.0f, StartDotSize, StartDotSize);

	const auto &vVisible = m_GoresDebugRouteCache.QueryVisible({ScreenX0 - Margin, ScreenY0 - Margin, ScreenX1 + Margin, ScreenY1 + Margin});
	for(const size_t i : vVisible)
	{
		const vec2 &Pos = m_GoresDebugRouteCache.Point(i);

		if(i == 0)
		{
			StartDot = IGraphics::CQuadItem(Pos.x, Pos.y, StartDotSize, StartDotSize);
			HasStartDot = true;
			continue;
		}

		vRouteDots.emplace_back(Pos.x, Pos.y, DotSize, DotSize);
		if(vRouteDots.size() >= 512)
		{
			if(HasStartDot)
			{
				Graphics()->SetColor(0.15f, 1.0f, 0.45f, 0.95f);
				Graphics()->QuadsDraw(&StartDot, 1);
				HasStartDot = false;
			}
			Graphics()->SetColor(0.15f, 1.0f, 0.45f, 0.72f);
			Graphics()->QuadsDraw(vRouteDots.data(), (int)vRouteDots.size());
			vRouteDots.clear();
		}
	}

	if(HasStartDot)
	{
		Graphics()->SetColor(0.15f, 1.0f, 0.45f, 0.95f);
		Graphics()->QuadsDraw(&StartDot, 1);
	}
	if(!vRouteDots.empty())
	{
		Graphics()->SetColor(0.15f, 1.0f, 0.45f, 0.72f);
		Graphics()->QuadsDraw(vRouteDots.data(), (int)vRouteDots.size());
	}
	Graphics()->QuadsEnd();
}

void CQmGores::ResetDDraceMapProgress(bool KeepMap)
{
	m_GoresDebugRouteCache.Invalidate();
	m_vDDraceDebugRouteIndices.clear();
	m_vGoresDebugRouteDots.clear();
	for(int Dummy = 0; Dummy <= NUM_DUMMIES; ++Dummy)
	{
		m_aQmDDraceProgress[Dummy].Reset();
		m_aMapProgressClientId[Dummy] = -1;
		m_aQmDDraceTeleCheckpoint[Dummy] = 0;
		m_aQmDDraceProgressHasPreviousPos[Dummy] = false;
	}
	if(KeepMap)
		return;
	m_QmDDraceProgressMap = {};
	m_pQmDDraceProgressGame = nullptr;
	m_pQmDDraceProgressFront = nullptr;
	m_pQmDDraceProgressTele = nullptr;
	m_QmDDraceProgressWidth = 0;
	m_QmDDraceProgressScanCursor = 0;
}

void CQmGores::UpdateDDraceMapProgress()
{
	for(bool &Valid : m_aGoresMapProgressValid)
		Valid = false;
	const CCollision *pCollision = Collision();
	if(!pCollision || !pCollision->GameLayer())
	{
		if(m_QmDDraceProgressMap.Size() > 0)
			ResetDDraceMapProgress();
		return;
	}
	const int Width = pCollision->GetWidth();
	const int Height = pCollision->GetHeight();
	const int64_t Size = (int64_t)Width * Height;
	if(Width <= 0 || Height <= 0 || Size > std::numeric_limits<int>::max())
		return;
	const CTile *pGame = pCollision->GameLayer();
	const CTile *pFront = pCollision->FrontLayer();
	const CTeleTile *pTele = pCollision->TeleLayer();
	const char *pCurrentMap = Client()->GetCurrentMap();
	const char *pMapName = pCurrentMap ? pCurrentMap : "";
	const bool MapChanged = str_comp(m_aGoresDistanceFieldMap, pMapName) != 0;
	if(MapChanged ||
		m_pQmDDraceProgressGame != pGame || m_pQmDDraceProgressFront != pFront || m_pQmDDraceProgressTele != pTele ||
		m_QmDDraceProgressWidth != Width || m_QmDDraceProgressMap.Size() != Size)
	{
		const int64_t Now = time_get();
		if(!MapChanged && Now < m_GoresDistanceFieldNextBuildTryTick)
			return;
		InvalidateGoresDistanceField();
		str_copy(m_aGoresDistanceFieldMap, pMapName);
		try
		{
			m_QmDDraceProgressMap = QmMapProgress::CMap(Width, Height);
		}
		catch(const std::bad_alloc &)
		{
			m_GoresDistanceFieldNextBuildTryTick = Now + time_freq();
			return;
		}
		catch(const std::length_error &)
		{
			m_GoresDistanceFieldNextBuildTryTick = Now + time_freq();
			return;
		}
		m_pQmDDraceProgressGame = pGame;
		m_pQmDDraceProgressFront = pFront;
		m_pQmDDraceProgressTele = pTele;
		m_QmDDraceProgressWidth = Width;
	}
	const auto ReadTile = [&](int Index) {
		return QmMapProgress::MakeTile(pGame[Index].m_Index, pFront ? pFront[Index].m_Index : (unsigned char)TILE_AIR,
			pTele ? pTele[Index].m_Type : 0, pTele ? pTele[Index].m_Number : 0);
	};
	if(m_QmDDraceProgressScanCursor < Size)
	{
		const int End = (int)std::min<int64_t>(Size, (int64_t)m_QmDDraceProgressScanCursor + GORES_DISTANCE_FIELD_TILE_SCAN_BUDGET);
		for(; m_QmDDraceProgressScanCursor < End; ++m_QmDDraceProgressScanCursor)
		{
			const int Index = m_QmDDraceProgressScanCursor;
			auto Tile = ReadTile(Index);
			Tile.m_Restrictions = (uint8_t)pCollision->GetMoveRestrictions(nullptr, nullptr, pCollision->GetPos(Index), 18.0f, Index);
			m_QmDDraceProgressMap.SetTile(Index, Tile);
		}
	}
	else if(!m_QmDDraceProgressMap.Finalized())
	{
		try
		{
			const bool Indexing = m_QmDDraceProgressMap.TileIndexing();
			m_QmDDraceProgressMap.FinalizeStep(Indexing ? GORES_DISTANCE_FIELD_TILE_SCAN_BUDGET : TERRAIN_SCAN_BUDGET);
		}
		catch(const std::bad_alloc &)
		{
			ResetDDraceMapProgress();
			m_GoresDistanceFieldNextBuildTryTick = time_get() + time_freq();
			return;
		}
	}

	for(int Dummy = 0; Dummy <= NUM_DUMMIES; ++Dummy)
	{
		auto &Progress = m_aQmDDraceProgress[Dummy];
		const int ClientId = GoresMapProgressClientId(Dummy);
		const auto Position = GoresMapProgressPosition(ClientId);
		if((Dummy == 1 && !Client()->DummyConnected()) || !Position)
		{
			if(m_aMapProgressClientId[Dummy] >= 0)
			{
				Progress.Reset();
				m_GoresDebugRouteCache.Invalidate();
			}
			m_aMapProgressClientId[Dummy] = -1;
			m_aQmDDraceProgressHasPreviousPos[Dummy] = false;
			m_aQmDDraceTeleCheckpoint[Dummy] = 0;
			continue;
		}
		if(m_aMapProgressClientId[Dummy] != ClientId)
		{
			Progress.Reset();
			m_GoresDebugRouteCache.Invalidate();
			m_aQmDDraceProgressHasPreviousPos[Dummy] = false;
			m_aQmDDraceTeleCheckpoint[Dummy] = 0;
			m_aMapProgressClientId[Dummy] = ClientId;
		}
		const auto &Character = GameClient()->m_Snap.m_aCharacters[ClientId];
		const vec2 Pos = *Position;
		const int Index = pCollision->GetPureMapIndex(Pos);
		if(Index < 0 || Index >= Size)
			continue;
		const auto Observe = [&](int TileIndex) {
			Progress.Observe(ReadTile(TileIndex), TileIndex);
			if((!Character.m_Active || !Character.m_HasExtendedData) && pTele && pTele[TileIndex].m_Type == TILE_TELECHECK)
				m_aQmDDraceTeleCheckpoint[Dummy] = pTele[TileIndex].m_Number;
		};
		if(m_aQmDDraceProgressHasPreviousPos[Dummy])
		{
			const vec2 Previous = m_aQmDDraceProgressPreviousPos[Dummy];
			const int PreviousIndex = pCollision->GetPureMapIndex(Previous);
			const bool TeleportEndpoints = pTele &&
						       (IsPlayerTeleportInputTileForGoresDistanceField(pTele[PreviousIndex].m_Type) ||
							       pTele[Index].m_Type == TILE_TELEOUT || pTele[Index].m_Type == TILE_TELECHECKOUT);
			// 补读正常移动跨过的薄 CP；大跨度移动和传送不沿两点之间虚构触碰。
			if(!TeleportEndpoints && length_squared(Pos - Previous) <= 128.0f * 128.0f && Pos != Previous)
			{
				CCollision::CMapIndexScan Scan(*pCollision, Previous, Pos, 8);
				int CrossedIndex;
				while(Scan.NextAcceptedIndex(CrossedIndex))
					Observe(CrossedIndex);
			}
		}
		Observe(Index);
		if(Character.m_Active && Character.m_HasExtendedData)
			m_aQmDDraceTeleCheckpoint[Dummy] = Character.m_ExtendedData.m_TeleCheckpoint;
		m_aQmDDraceProgressPreviousPos[Dummy] = Pos;
		m_aQmDDraceProgressHasPreviousPos[Dummy] = true;
		// 观战只按当前位置到终点估算，不把已观察到的计时 CP 当作进度依据。
		Progress.Update(m_QmDDraceProgressMap, Index, m_aQmDDraceTeleCheckpoint[Dummy], GORES_DISTANCE_FIELD_DIJKSTRA_BUDGET, Dummy < NUM_DUMMIES);
		m_aGoresMapProgressValid[Dummy] = Progress.Estimate().m_Valid;
		m_aGoresMapProgress[Dummy] = Progress.Estimate().m_Progress;
	}
}

void CQmGores::UpdateGoresMapProgress()
{
	const auto ResetAllProgressState = [this]() {
		for(int i = 0; i < NUM_DUMMIES; ++i)
		{
			m_aGoresWasOnStartLastTick[i] = false;
			m_aGoresRunStarted[i] = false;
			m_aGoresRunStartDistanceToFinish[i] = 0;
			m_aGoresMapProgressValid[i] = false;
			m_aGoresMapProgress[i] = 0.0f;
		}
		m_aMapProgressClientId[NUM_DUMMIES] = -1;
		m_aGoresMapProgressValid[NUM_DUMMIES] = false;
		m_aGoresMapProgress[NUM_DUMMIES] = 0.0f;
	};

	if(Client()->State() != IClient::STATE_ONLINE)
	{
		ResetAllProgressState();
		if(m_QmDDraceProgressMap.Size() > 0)
			ResetDDraceMapProgress();
		return;
	}
	if(!IsGoresMapProgressEnabled())
	{
		// 关闭时只丢弃各槽位的动态状态，保留已扫描的静态地形供再次开启。
		if(m_QmDDraceProgressMap.Size() > 0 && std::any_of(std::begin(m_aMapProgressClientId), std::end(m_aMapProgressClientId), [](int Id) { return Id >= 0; }))
			ResetDDraceMapProgress(true);
		ResetAllProgressState();
		// 前后玩家统计面板复用 Gores 全图距离场，未开进度条时也需继续构建。
		if(IsGoresRelativeProgressEnabled())
			EnsureGoresDistanceField();
		return;
	}
	if(IsDDraceMapProgressMap())
	{
		UpdateDDraceMapProgress();
		return;
	}

	const CCollision *pCollision = Collision();
	if(!pCollision)
	{
		ResetAllProgressState();
		return;
	}

	EnsureGoresDistanceField();
	const int64_t MapCellCount = (int64_t)pCollision->GetWidth() * pCollision->GetHeight();
	static constexpr int DISTANCE_INF = std::numeric_limits<int>::max();
	if(!m_GoresDistanceFieldValid || MapCellCount <= 0 ||
		m_GoresDistanceFieldWidth != pCollision->GetWidth() ||
		m_GoresDistanceFieldHeight != pCollision->GetHeight() ||
		m_vGoresCMap.size() != (size_t)MapCellCount ||
		m_vGoresDistanceToFinish.size() != (size_t)MapCellCount)
	{
		ResetAllProgressState();
		return;
	}

	const int SpectatorId = GoresMapProgressClientId(NUM_DUMMIES);
	m_aMapProgressClientId[NUM_DUMMIES] = SpectatorId;
	m_aGoresMapProgressValid[NUM_DUMMIES] = false;
	m_aGoresMapProgress[NUM_DUMMIES] = 0.0f;
	if(const auto Position = GoresMapProgressPosition(SpectatorId))
	{
		const int Index = pCollision->GetPureMapIndex(*Position);
		if(Index >= 0 && Index < MapCellCount)
		{
			const auto Estimate = QmMapProgress::EstimateDistance(m_vGoresDistanceToFinish[(size_t)Index], m_GoresStartDistanceToFinish);
			m_aGoresMapProgressValid[NUM_DUMMIES] = Estimate.m_Valid;
			m_aGoresMapProgress[NUM_DUMMIES] = Estimate.m_Progress;
		}
	}

	for(int Dummy = 0; Dummy < NUM_DUMMIES; ++Dummy)
	{
		m_aGoresMapProgressValid[Dummy] = false;
		m_aMapProgressClientId[Dummy] = GoresMapProgressClientId(Dummy);

		if(Dummy == 1 && !Client()->DummyConnected())
			continue;

		const int ClientId = GameClient()->m_aLocalIds[Dummy];
		if(ClientId < 0 || ClientId >= MAX_CLIENTS)
			continue;

		const auto &Char = GameClient()->m_Snap.m_aCharacters[ClientId];
		if(!Char.m_Active)
			continue;

		const vec2 Pos = vec2((float)Char.m_Cur.m_X, (float)Char.m_Cur.m_Y);
		const int PosIndex = pCollision->GetPureMapIndex(Pos);
		if(PosIndex < 0 || PosIndex >= MapCellCount)
			continue;

		const int CurrentDistanceToFinish = m_vGoresDistanceToFinish[(size_t)PosIndex];
		if(CurrentDistanceToFinish == DISTANCE_INF)
			continue;
		const int Tile = pCollision->GetTileIndex(PosIndex);
		const int FrontTile = pCollision->GetFrontTileIndex(PosIndex);
		const bool IsOnStart = Tile == TILE_START || FrontTile == TILE_START;
		if(IsOnStart)
		{
			m_aGoresWasOnStartLastTick[Dummy] = true;
			m_aGoresRunStarted[Dummy] = false;
			m_aGoresRunStartDistanceToFinish[Dummy] = CurrentDistanceToFinish;
			m_aGoresMapProgress[Dummy] = 0.0f;
			m_aGoresMapProgressValid[Dummy] = true;
			continue;
		}

		if(!m_aGoresRunStarted[Dummy])
		{
			if(!m_aGoresWasOnStartLastTick[Dummy])
			{
				m_aGoresMapProgressValid[Dummy] = false;
				continue;
			}
			m_aGoresRunStarted[Dummy] = true;
		}
		m_aGoresWasOnStartLastTick[Dummy] = false;

		const int StartDistanceToFinish = std::max(0, m_aGoresRunStartDistanceToFinish[Dummy]);
		if(StartDistanceToFinish <= 0)
			m_aGoresMapProgress[Dummy] = 1.0f;
		else
			m_aGoresMapProgress[Dummy] = std::clamp((StartDistanceToFinish - CurrentDistanceToFinish) / (float)StartDistanceToFinish, 0.0f, 1.0f);
		m_aGoresMapProgressValid[Dummy] = true;
	}
}
