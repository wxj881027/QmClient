/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_PLAYERS_H
#define GAME_CLIENT_COMPONENTS_PLAYERS_H
#include <base/dbg.h>

#include <engine/graphics.h>

#include <generated/protocol.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/collision_position.h>
#include <game/client/components/qmclient/qm_hook_coll_geometry.h>
#include <game/client/components/qmclient/qm_hook_coll_visibility.h>
#include <game/client/components/qmclient/weapon_animation.h>
#include <game/client/render.h>

#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <vector>

struct SQmFocusModeDecisions;

template<typename TResolveTargetPosition>
std::optional<vec2> QmRenderedHookPosition(const CNetObj_Character &Prev, const CNetObj_Character &Cur, float Intra, const TResolveTargetPosition &ResolveTargetPosition)
{
	if(Cur.m_HookState <= 0)
		return std::nullopt;
	if(Cur.m_HookedPlayer != -1)
		return ResolveTargetPosition(Cur.m_HookedPlayer);
	return mix(vec2(Prev.m_HookX, Prev.m_HookY), vec2(Cur.m_HookX, Cur.m_HookY), Intra);
}

template<typename TCharacterInfo, std::size_t N>
vec2 QmNinjaMuzzleMotion(const CNetObj_Character &RenderPrev, const CNetObj_Character &RenderCur, int ClientId, bool PredictLocalWeapons, const TCharacterInfo (&aCharacters)[N])
{
	const CNetObj_Character *pPrev = &RenderPrev;
	const CNetObj_Character *pCur = &RenderCur;
	// 回放幽灵没有玩家快照槽，使用回放提供的两帧。
	if(!PredictLocalWeapons && ClientId >= 0 && static_cast<std::size_t>(ClientId) < N)
	{
		pPrev = &aCharacters[ClientId].m_Prev;
		pCur = &aCharacters[ClientId].m_Cur;
	}
	return vec2(pCur->m_X, pCur->m_Y) - vec2(pPrev->m_X, pPrev->m_Y);
}

// 只存本帧需要的绘制项。实际钩子可从视口外伸入，辅助线也能经过传送门。
class CQmPlayerRenderList
{
public:
	struct SPlayer
	{
		int m_ClientId;
		bool m_Tee;
		EQmHookGuide m_Guide;
	};

private:
	int m_aHooks[MAX_CLIENTS];
	SPlayer m_aPlayers[MAX_CLIENTS];
	size_t m_HookCount = 0;
	size_t m_PlayerCount = 0;
	const int m_LocalId;
	const int m_LastId;
	const bool m_SwapGhosts;
	bool m_LocalHook = false;
	std::optional<SPlayer> m_LastPlayer;

public:
	CQmPlayerRenderList(int LocalId, int LastId, bool SwapGhosts) :
		m_LocalId(LocalId), m_LastId(LastId), m_SwapGhosts(SwapGhosts) {}

	// 按客户端编号依次加入可用玩家。返回值决定是否需要准备角色和皮肤。
	bool Add(int ClientId, int HookState, bool Inside, EQmHookGuide Guide)
	{
		dbg_assert(ClientId >= 0 && ClientId < MAX_CLIENTS && m_HookCount < MAX_CLIENTS && m_PlayerCount < MAX_CLIENTS, "Invalid player render entry (%d)", ClientId);
		const bool Hook = HookState > 0;
		const bool Tee = ClientId == m_LastId || Inside || m_SwapGhosts;
		if(Hook)
		{
			if(ClientId == m_LocalId)
				m_LocalHook = true;
			else
				m_aHooks[m_HookCount++] = ClientId;
		}
		if(ClientId == m_LastId)
			m_LastPlayer = SPlayer{ClientId, true, Guide};
		else if(Tee || Guide != EQmHookGuide::HIDDEN)
			m_aPlayers[m_PlayerCount++] = {ClientId, Tee, Guide};
		return Tee || Hook;
	}

	std::span<const int> Hooks() const { return {m_aHooks, m_HookCount}; }
	bool LocalHook() const { return m_LocalHook; }
	std::span<const SPlayer> Players() const { return {m_aPlayers, m_PlayerCount}; }
	const std::optional<SPlayer> &LastPlayer() const { return m_LastPlayer; }
};

// 钩子和弹道始终使用原始样本。只有眨眼或冻结切刀改变外观时，实体和残影才共用一份临时副本。
struct SQmTeeRenderAppearance
{
	int m_Weapon;
	int m_Emote;

	const CNetObj_Character &Resolve(const CNetObj_Character &Current, CNetObj_Character &Scratch) const
	{
		if(Current.m_Weapon == m_Weapon && Current.m_Emote == m_Emote)
			return Current;
		Scratch = Current;
		Scratch.m_Weapon = m_Weapon;
		Scratch.m_Emote = m_Emote;
		return Scratch;
	}
};

// 改进抗延迟的远端实体只采样渲染位置。残影及其他角色沿用快照的整数偏移和边界检查。
inline std::optional<vec2> QmTeeGroundSample(const CNetObj_Character &Player, const vec2 *pRenderPosition = nullptr)
{
	if(pRenderPosition == nullptr)
		return QmCollision::OffsetSnapshotPosition(ivec2(Player.m_X, Player.m_Y), ivec2(0, 16));
	const vec2 Sample = *pRenderPosition + vec2(0, 16);
	return QmCollision::CanRoundPosition(Sample) ? std::optional<vec2>(Sample) : std::nullopt;
}

// 每帧重新绑定借用的皮肤。冻结、换色和描边首次需要修改时再复制，
// 同一角色叠加多种效果时沿用这份副本，不回写玩家或换肤前的皮肤。
class CQmTeeRenderOverride
{
	const CTeeRenderInfo *m_pSource;
	std::optional<CTeeRenderInfo> m_Override;

public:
	explicit CQmTeeRenderOverride(const CTeeRenderInfo *pSource = nullptr) :
		m_pSource(pSource) {}

	void SetSource(const CTeeRenderInfo *pSource)
	{
		m_Override.reset();
		m_pSource = pSource;
	}

	const CTeeRenderInfo *Get() const { return m_Override ? &*m_Override : m_pSource; }

	CTeeRenderInfo &Edit()
	{
		dbg_assert(m_pSource != nullptr, "Missing tee render info");
		return m_Override ? *m_Override : m_Override.emplace(*m_pSource);
	}

	void SetFlags(int Flags)
	{
		dbg_assert(m_pSource != nullptr, "Missing tee render info");
		if(Get()->m_TeeRenderFlags != Flags)
			Edit().m_TeeRenderFlags = Flags;
	}

	void SetPlayerPose(bool GotAirJump, bool FeetFlipped)
	{
		const CTeeRenderInfo *pInfo = Get();
		dbg_assert(pInfo != nullptr, "Missing tee render info");
		if(pInfo->m_Size == 64.0f && pInfo->m_GotAirJump == GotAirJump && pInfo->m_FeetFlipped == FeetFlipped)
			return;
		auto &Info = Edit();
		Info.m_Size = 64.0f;
		Info.m_GotAirJump = GotAirJump;
		Info.m_FeetFlipped = FeetFlipped;
	}
};

class CPlayers : public CComponent
{
	friend class CGhost;

	CQmTeeRenderOverride m_aRenderInfo[MAX_CLIENTS];

	void RenderHand6(const CTeeRenderInfo *pInfo, vec2 HandPos, float HandAngle, float Alpha);
	void RenderHand7(const CTeeRenderInfo *pInfo, vec2 HandPos, float HandAngle, float Alpha);

	void RenderHand(const CTeeRenderInfo *pInfo, vec2 CenterPos, vec2 Dir, float AngleOffset, vec2 PostRotOffset, float Alpha);
	// 游戏内持刀分支与设置页预览共用同一套贴图、挂点与旋转。
	void RenderNinjaWeapon(const CAnimState &State, vec2 Position, vec2 Direction, float Alpha, float Scale, bool AllowEffects, bool IsSit, vec2 SwitchOffset, float SwitchAngle = 0.0f, bool Preview = false);
	// AttackTimeOverride：查看模式回放的播放头换算出的挥锤/开枪相位（秒）。
	// 传入后不再用实时游戏 tick 推导，暂停、拖动进度时动画随播放头冻结或跳转。
	void RenderPlayer(
		const CScreenRect &ScreenRect,
		const CNetObj_Character *pPrevChar,
		const CNetObj_Character *pPlayerChar,
		CQmTeeRenderOverride &Tee,
		const SQmFocusModeDecisions &Focus,
		int ClientId,
		float Intra = 0.f,
		std::optional<float> AttackTimeOverride = std::nullopt,
		bool PredictWeaponsForOverride = false);
	void RenderPlayerGhost(
		const CNetObj_Character *pPrevChar,
		const CNetObj_Character *pPlayerChar,
		const CTeeRenderInfo *pRenderInfo,
		const SQmFocusModeDecisions &Focus,
		int ClientId,
		float Intra = 0.f,
		std::optional<float> AttackTimeOverride = std::nullopt,
		bool PredictWeaponsForOverride = false);

	void RenderHook(
		const CScreenRect &ScreenRect,
		const CNetObj_Character *pPrevChar,
		const CNetObj_Character *pPlayerChar,
		const CTeeRenderInfo *pRenderInfo,
		int ClientId,
		float Intra = 0.f);
	void RenderHookCollLine(
		const CScreenRect &ScreenRect,
		const CNetObj_Character *pPrevChar,
		const CNetObj_Character *pPlayerChar,
		int ClientId, bool PressedHookColl);
	void RenderWeaponTrajectory(
		const CNetObj_Character *pPrevChar,
		const CNetObj_Character *pPlayerChar,
		int ClientId);
	bool ShouldRenderWeaponAnimation(int ClientId) const;
	struct SWeaponAnimationPose
	{
		vec2 m_Offset = vec2(0.0f, 0.0f);
		float m_Angle = 0.0f;
	};
	SWeaponAnimationPose ResolveWeaponAnimation(int ClientId, const CNetObj_Character &Prev, const CNetObj_Character &Player, vec2 Direction, float AttackElapsed, bool Predicted);

	SQmHookCollLineScratch m_HookCollLineScratch;
	CQmHookCollVisibility m_HookCollVisibility;
	int m_WeaponEmoteQuadContainerIndex;
	int m_aWeaponSpriteMuzzleQuadContainerIndex[NUM_WEAPONS];
	SQmWeaponAnimationState m_aWeaponAnimationStates[MAX_CLIENTS];

	void CreateNinjaTeeRenderInfo();
	void CreateSpectatorTeeRenderInfo();

	std::shared_ptr<CManagedTeeRenderInfo> m_pNinjaTeeRenderInfo;
	std::shared_ptr<CManagedTeeRenderInfo> m_pSpectatorTeeRenderInfo;

	// 钩子辅助线在拥挤服务器上对每个可见玩家各绘制一次；复用暂存缓冲
	// 避免每名玩家每帧重新分配线段与四边形。

public:
	bool IsPlayerInfoAvailable(int ClientId) const;
	float PlayerRenderAlpha(int ClientId) const;
	std::optional<vec2> GetHookRenderPosition(const CNetObj_Character &Prev, const CNetObj_Character &Cur, int ClientId, float Intra = 0.0f) const;
	float GetPlayerTargetAngle(
		const CNetObj_Character *pPrevChar,
		const CNetObj_Character *pPlayerChar,
		int ClientId,
		float Intra = 0.0f);

	int Sizeof() const override { return sizeof(*this); }
	void ResetWeaponAnimation(int ClientId);
	void OnMapLoad() override;
	void OnReset() override;
	void OnInit() override;
	void OnRender() override;

	const std::shared_ptr<CManagedTeeRenderInfo> &NinjaTeeRenderInfo() const { return m_pNinjaTeeRenderInfo; }
	const std::shared_ptr<CManagedTeeRenderInfo> &SpectatorTeeRenderInfo() const { return m_pSpectatorTeeRenderInfo; }
	// 设置页冻结预览：直接复用 RenderPlayer 的 WEAPON_NINJA 分支。
	void RenderFrozenKatanaPreview(vec2 Position, vec2 Direction, float TeeSize, float Alpha);
};

#endif
