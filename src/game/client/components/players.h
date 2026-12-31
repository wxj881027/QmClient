/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_PLAYERS_H
#define GAME_CLIENT_COMPONENTS_PLAYERS_H
#include <base/dbg.h>

#include <engine/graphics.h>

#include <generated/protocol.h>

#include <game/client/client_scene_time.h>
#include <game/client/component.h>
#include <game/client/components/qmclient/jelly_tee.h>
#include <game/client/components/qmclient/player_pose.h>
#include <game/client/components/qmclient/qm_hook_chain.h>
#include <game/client/components/qmclient/qm_hook_coll_geometry.h>
#include <game/client/components/qmclient/qm_hook_coll_visibility.h>
#include <game/client/components/qmclient/weapon_animation.h>
#include <game/client/render.h>
#include <game/client_id_set.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

template<typename TResolveTargetPosition>
std::optional<vec2> QmRenderedHookPosition(const CNetObj_Character &Prev, const CNetObj_Character &Cur, float Intra, const TResolveTargetPosition &ResolveTargetPosition)
{
	if(Cur.m_HookState <= 0)
		return std::nullopt;
	if(Cur.m_HookedPlayer != -1)
	{
		const std::optional<vec2> Target = ResolveTargetPosition(Cur.m_HookedPlayer);
		if(Target)
			return Target;
		// 目标玩家不在当前快照里（demo 跳到半途/目标已消失）时退回快照的钩点，
		// 不能把仍处于抓取状态的钩子整个藏掉。
		if(Prev.m_HookState <= 0)
			return vec2(Cur.m_HookX, Cur.m_HookY);
	}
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

// 钩子和弹道始终使用原始样本。只有眨眼或冻结切刀改变外观时，实体和残影才共用一份临时副本。
struct SQmTeeRenderAppearance
{
	int m_Weapon;
	int m_Emote;

	const CNetObj_Character &Resolve(std::reference_wrapper<const CNetObj_Character> Source, CNetObj_Character &Scratch) const
	{
		const auto &Current = Source.get();
		if(Current.m_Weapon == m_Weapon && Current.m_Emote == m_Emote)
			return Current;
		Scratch = Current;
		Scratch.m_Weapon = m_Weapon;
		Scratch.m_Emote = m_Emote;
		return Scratch;
	}
};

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

	struct SPlayerMotion
	{
		float m_Intra;
		float m_Angle;
		vec2 m_Direction;
		vec2 m_PrevVel;
		vec2 m_Vel;
		bool m_Braking;
		bool m_Afk;
		bool m_Inactive;
	};
	struct SPlayerDraw
	{
		int m_ClientId;
		const CNetObj_Character &m_Prev;
		const CNetObj_Character &m_Player;
		const CTeeRenderInfo *m_pInfo;
		CClientSceneTime::SAttack m_Attack;
		const SPlayerMotion &m_Motion;
		CQmMuzzleFrame *m_pMuzzle;
		bool m_ReplayPaused = false;
	};
	struct SPreparedPlayer
	{
		uint64_t m_Frame = 0;
		SQmTeeRenderAppearance m_Current{};
		CClientSceneTime::SAttack m_Attack{};
		CQmTeeRenderOverride m_Appearance;
		CQmVolleyBallRotation m_BallRotation;
		CQmPlayerGround m_Ground;
		std::optional<SPlayerMotion> m_Motion;
	};
	SPreparedPlayer m_aPlayers[MAX_CLIENTS];
	CClientIdSet m_AnimatedPlayers;
	SPreparedPlayer &PreparePlayer(int ClientId);
	std::optional<float> PracticeAttackTime(int ClientId);

	void RenderHand6(const CTeeRenderInfo *pInfo, vec2 HandPos, float HandAngle, float Alpha, bool Local);
	void RenderHand7(const CTeeRenderInfo *pInfo, vec2 HandPos, float HandAngle, float Alpha);

	void RenderHand(const CTeeRenderInfo *pInfo, vec2 CenterPos, vec2 Dir, float AngleOffset, vec2 PostRotOffset, float Alpha, bool Local);
	bool DrawWeaponGlint(int Weapon, vec2 Center, float Rotation, bool Flipped, ColorRGBA Tint, int Owner);
	struct SWeaponDraw;
	void RenderPlayerWeapon(const SWeaponDraw &Draw);
	void RenderRangedWeapon(const SWeaponDraw &Draw, int Weapon, vec2 SwitchOffset, float WeaponAngle, ColorRGBA Tint);
	void RenderHammer(const SWeaponDraw &Draw, vec2 SwitchOffset, float SwitchAngle, ColorRGBA Tint);
	void RenderNinjaSlash(const SWeaponDraw &Draw, ColorRGBA Tint);
	// 游戏内持刀分支与设置页预览共用同一套贴图、挂点与旋转。
	void RenderNinjaWeapon(const CAnimState &State, vec2 Position, vec2 Direction, float Alpha, float Scale, bool AllowEffects, bool IsSit, vec2 SwitchOffset, float SwitchAngle = 0.0f, bool Preview = false, int GlintOwner = -1);
	SPlayerMotion SampleMotion(int ClientId, const CNetObj_Character &Prev, const CNetObj_Character &Player, float Intra);
	void RenderPlayer(const SPlayerDraw &Draw, EQmPlayerView View, vec2 Position, float Alpha);
	// 跑图和查看模式有独立的播放头，使用同一个角色绘制入口，时间和枪口帧由槽位提供。
	void RenderPlaybackPlayer(const CScreenRect &ScreenRect, const CNetObj_Character &Prev, const CNetObj_Character &Player,
		const CTeeRenderInfo *pInfo, float Intra, CClientSceneTime::SAttack Attack, CQmMuzzleFrame &Muzzle, bool Paused = false);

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
	// 正身与预测残影各有一个样本。同一帧的其他镜头只读已经推进的动画。
	struct SAnimationSample
	{
		uint64_t m_JellyFrame = 0;
		CQmJelly::CState m_JellyState;
		SQmJellyDeform m_Jelly;
		CQmPlayerPose m_Pose;
	};
	SAnimationSample m_aaAnimationSamples[2][MAX_CLIENTS];
	CQmPlayerPose m_ReplayPose;
	CQmPlayerGround m_ReplayGround;
	CQmPlayerAim m_aAim[MAX_CLIENTS];
	CQmPlayerAim m_ReplayAim;
	CQmPlayerAim &PlayerAim(int ClientId);
	float LocalAimAngle(int ClientId);
	SQmJellyDeform SampleJelly(int ClientId, bool Ghost, vec2 Position, vec2 PrevVel, vec2 Vel, vec2 Direction, bool InAir, bool WantOtherDir);
	SQmWeaponPhase SampleWeapon(const SWeaponDraw &Draw);
	SQmWeaponPhase ResolveWeaponAnimation(SQmWeaponAnimationState &State, const SWeaponDraw &Draw);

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
	CQmWeaponAnimation m_aWeaponAnimations[MAX_CLIENTS];
	CQmMuzzleFrame m_aMuzzles[MAX_CLIENTS];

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
	void ResetPlayerAnimation(int ClientId);
	void ResetMissingAnimations(CClientIdSet Players, const CClientIdSet &Characters);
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
