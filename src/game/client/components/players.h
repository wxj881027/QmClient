/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_PLAYERS_H
#define GAME_CLIENT_COMPONENTS_PLAYERS_H
#include <base/dbg.h>

#include <engine/graphics.h>

#include <generated/protocol.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/jelly_tee.h>
#include <game/client/components/qmclient/player_pose.h>
#include <game/client/components/qmclient/qm_hook_chain.h>
#include <game/client/components/qmclient/qm_hook_coll_geometry.h>
#include <game/client/components/qmclient/qm_hook_coll_visibility.h>
#include <game/client/components/qmclient/weapon_animation.h>
#include <game/client/render.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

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

// 每帧重新绑定借用的皮肤。冻结和换色首次需要修改时再复制，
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
};

class CPlayers : public CComponent
{
	friend class CGhost;

	struct SPreparedPlayer
	{
		uint64_t m_Frame = 0;
		CNetObj_Character m_Current;
		std::optional<float> m_AttackTime;
		CQmTeeRenderOverride m_Appearance;
	};
	SPreparedPlayer m_aPlayers[MAX_CLIENTS];
	const SPreparedPlayer &PreparePlayer(int ClientId);
	std::optional<float> PracticeAttackTime(int ClientId);

	void RenderHand6(const CTeeRenderInfo *pInfo, vec2 HandPos, float HandAngle, float Alpha);
	void RenderHand7(const CTeeRenderInfo *pInfo, vec2 HandPos, float HandAngle, float Alpha);

	void RenderHand(const CTeeRenderInfo *pInfo, vec2 CenterPos, vec2 Dir, float AngleOffset, vec2 PostRotOffset, float Alpha);
	bool DrawWeaponGlint(int Weapon, vec2 Center, float Rotation, bool Flipped, ColorRGBA Tint);
	void RenderRangedWeapon(int Weapon, vec2 Position, vec2 Direction, vec2 SwitchOffset, float WeaponAngle, float Angle, float AttackTicksPassed, bool IsSit, bool ShowMuzzle, ColorRGBA Tint, bool LocalEffects);
	// 游戏内持刀分支与设置页预览共用同一套贴图、挂点与旋转。
	void RenderNinjaWeapon(const CAnimState &State, vec2 Position, vec2 Direction, float Alpha, float Scale, bool AllowEffects, bool IsSit, vec2 SwitchOffset, float SwitchAngle = 0.0f, bool Preview = false, bool Local = false);
	// AttackTimeOverride：查看模式回放的播放头换算出的挥锤/开枪相位（秒）。
	// 传入后不再用实时游戏 tick 推导，暂停、拖动进度时动画随播放头冻结或跳转。
	void RenderPlayer(
		const CScreenRect &ScreenRect,
		const CNetObj_Character *pPrevChar,
		const CNetObj_Character *pPlayerChar,
		CQmTeeRenderOverride &Tee,
		int ClientId,
		float Intra = 0.f,
		std::optional<float> AttackTimeOverride = std::nullopt,
		bool PredictWeaponsForOverride = false);
	void RenderPlayerGhost(
		const CNetObj_Character *pPrevChar,
		const CNetObj_Character *pPlayerChar,
		const CTeeRenderInfo *pRenderInfo,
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
		int ClientId);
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
	// 正身与预测残影各有一个样本。同一帧的其他镜头只读已经推进的动画。
	struct SAnimationSample
	{
		uint64_t m_JellyFrame = 0;
		uint64_t m_WeaponFrame = 0;
		SQmJellyDeform m_Jelly;
		SWeaponAnimationPose m_Weapon;
		CQmPlayerPose m_Pose;
	};
	SAnimationSample m_aaAnimationSamples[2][MAX_CLIENTS];
	CQmPlayerPose m_ReplayPose;
	CQmPlayerAim m_aAim[MAX_CLIENTS];
	CQmPlayerAim m_ReplayAim;
	CQmPlayerAim &PlayerAim(int ClientId);
	float LocalAimAngle(int ClientId);
	SQmJellyDeform SampleJelly(int ClientId, bool Ghost, vec2 Position, vec2 PrevVel, vec2 Vel, vec2 Direction, bool InAir, bool WantOtherDir);
	SWeaponAnimationPose SampleWeapon(int ClientId, bool Ghost, const CNetObj_Character &Prev, const CNetObj_Character &Player, vec2 Direction, float AttackElapsed, bool Predicted);
	SWeaponAnimationPose ResolveWeaponAnimation(int ClientId, const CNetObj_Character &Prev, const CNetObj_Character &Player, vec2 Direction, float AttackElapsed, bool Predicted);

	CQmHookChain m_aHookChains[MAX_CLIENTS];
	CQmHookChain m_ReplayHookChain;
	CQmHookChain::TScratch m_HookChainScratch;
	SQmHookCollLineScratch m_HookCollLineScratch;
	CQmHookCollTraces m_HookCollTraces;
	CQmHookCollVisibility m_HookCollVisibility;
	int m_WeaponEmoteQuadContainerIndex;
	int m_HandQuadOffset;
	int m_HookQuadOffset;
	int m_EmoticonQuadOffset;
	int m_aMuzzleQuadOffset[NUM_WEAPONS]{};
	SQmWeaponAnimationState m_aWeaponAnimationStates[MAX_CLIENTS];

	void CreateNinjaTeeRenderInfo();
	void CreateSpectatorTeeRenderInfo();

	std::shared_ptr<CManagedTeeRenderInfo> m_pNinjaTeeRenderInfo;
	std::shared_ptr<CManagedTeeRenderInfo> m_pSpectatorTeeRenderInfo;

	// 钩子辅助线在拥挤服务器上对每个可见玩家各绘制一次；复用暂存缓冲
	// 避免每名玩家每帧重新分配线段与四边形。

public:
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
	void RenderView(const CScreenRect &ScreenRect);

	const std::shared_ptr<CManagedTeeRenderInfo> &NinjaTeeRenderInfo() const { return m_pNinjaTeeRenderInfo; }
	const std::shared_ptr<CManagedTeeRenderInfo> &SpectatorTeeRenderInfo() const { return m_pSpectatorTeeRenderInfo; }
	// 设置页冻结预览：直接复用 RenderPlayer 的 WEAPON_NINJA 分支。
	void RenderFrozenKatanaPreview(vec2 Position, vec2 Direction, float TeeSize, float Alpha);
};

#endif
