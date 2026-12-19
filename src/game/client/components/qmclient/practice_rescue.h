#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_PRACTICE_RESCUE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_PRACTICE_RESCUE_H

#include <base/vmath.h>

#include <game/gamecore.h>

#include <cmath>
#include <cstdint>

// 快速练习 /r 的判定规则，逐条对齐服务器 CCharacter::TrySetRescue 与 Rescue。
// 救援点只在下面四个条件同时成立时刷新；这里不看 m_FreezeTime——被普通冻结但已经
// 落在平台上的情况，服务器同样会刷新救援点，于是 /r 的结果是就地解冻。
inline bool QmPracticeCanSetRescuePoint(bool InFreeze, bool DeepFrozen, bool Grounded, bool InFreezePickup)
{
	return !InFreeze && !DeepFrozen && Grounded && !InFreezePickup;
}

// 与 CFastPractice::IsFrozenState 同源：普通冻结计时、深冻、活冻或核心仍带
// 冻结结束标记都算冻结。放到这里是为了让 /r 命令层和自动救援点采样共用。
inline bool QmPracticeIsFrozenForRescue(int FreezeTime, bool DeepFrozen, bool LiveFrozen, int FreezeEnd)
{
	return FreezeTime > 0 || DeepFrozen || LiveFrozen || FreezeEnd != 0;
}

// 只接受服务器明确标记为练习的角色，单独站在冻结地块上不算冻结。
inline bool QmIsFrozenPracticeTee(const CNetObj_DDNetCharacter &Character)
{
	return (Character.m_Flags & CHARACTERFLAG_PRACTICE_MODE) != 0 &&
	       (Character.m_FreezeEnd != 0 || (Character.m_Flags & CHARACTERFLAG_MOVEMENTS_DISABLED) != 0);
}

inline bool QmIsDuoPracticeTeam(const CTeamsCore &Teams, const CNetObj_PlayerInfo *const *ppPlayers, int MainId, int DummyId)
{
	if(MainId < 0 || MainId >= MAX_CLIENTS || DummyId < 0 || DummyId >= MAX_CLIENTS || MainId == DummyId ||
		!ppPlayers[MainId] || !ppPlayers[DummyId] ||
		ppPlayers[MainId]->m_Team == TEAM_SPECTATORS || ppPlayers[DummyId]->m_Team == TEAM_SPECTATORS)
		return false;
	const int Team = Teams.Team(MainId);
	if(Team <= TEAM_FLOCK || Team >= Teams.TeamSuper() || Teams.Team(DummyId) != Team)
		return false;
	// 暂停或死亡的队友可能没有角色快照，仍然算队员。
	for(int i = 0; i < MAX_CLIENTS; ++i)
		if(i != MainId && i != DummyId && ppPlayers[i] && Teams.Team(i) == Team)
			return false;
	return true;
}

class CQmDuoPracticeRescue
{
	int64_t m_FirstTick = -1;
	int64_t m_LastTick = -1;
	bool m_Triggered = false;
	bool m_Paused = false;

public:
	void Reset() { *this = {}; }

	// 暂停、快照不完整或队伍混入其他玩家时中断计时，但不能当作已经解冻。
	void Suspend()
	{
		m_FirstTick = -1;
		m_LastTick = -1;
		m_Paused = false;
	}

	// 服务器快照可跳 tick，本地快速练习使用实际模拟的 tick。持续冻结时救援失败也不重试。
	// Enabled=false（关闭自动救援）时暂停计时并保留已触发标记，只有观察到真正解冻才清除；
	// 重新开启后从暂停前的累计时长继续，而不是把关闭期间的冻结时间算进来。
	bool Observe(int64_t Tick, bool BothFrozen, bool Enabled = true)
	{
		if(!BothFrozen || Tick < 0)
		{
			Reset();
			return false;
		}
		if(!Enabled)
		{
			m_Paused = true;
			return false;
		}
		if(m_Paused)
		{
			// 把关闭期间的 tick 差从已累计时长里剔除，保留暂停前的计时进度。
			if(m_LastTick >= 0 && Tick >= m_LastTick)
			{
				const int64_t PausedTicks = Tick - m_LastTick;
				if(m_FirstTick >= 0)
					m_FirstTick += PausedTicks;
				m_LastTick = Tick;
			}
			m_Paused = false;
		}
		if(m_Triggered)
			return false;
		if(m_FirstTick < 0 || Tick < m_LastTick)
			m_FirstTick = Tick;
		m_LastTick = Tick;
		m_Triggered = Tick - m_FirstTick > 100;
		return m_Triggered;
	}
};

// 本地练习每推进一 tick 后统一走这里：角色缺失或分身未接入时暂停，不把缺席当作解冻；
// 关闭自动救援时暂停计时并观察解冻，避免重新开启后在同一次冻结里重复触发。
inline bool QmObserveDuoPracticeRescue(CQmDuoPracticeRescue &Rescue, int64_t Tick, bool Enabled, bool HasParticipants, bool LocalFrozen, bool DummyFrozen)
{
	if(!HasParticipants)
	{
		Rescue.Suspend();
		return false;
	}
	return Rescue.Observe(Tick, LocalFrozen && DummyFrozen, Enabled);
}

// 练习模式的救援点刷新规则。与服务器 TrySetRescue 有意不同：服务器只看
// “当前是否踩在冻结 tile 上”，被冻住后即使落到普通地面也会继续覆盖救援点；
// 在练习里这会把水/冻结中的 /r 变成原地解冻，回不到冻结前的平台。冻结期间
// 保留旧救援点，才能让 /r 真正把人送回上一个安全平台。
inline bool QmPracticeCanRefreshRescuePoint(bool Frozen, bool InFreeze, bool DeepFrozen, bool Grounded, bool InFreezePickup)
{
	return !Frozen && QmPracticeCanSetRescuePoint(InFreeze, DeepFrozen, Grounded, InFreezePickup);
}

// 角色碰撞盒是否与冻结/死亡 tile 体积重叠。只看中心点会漏掉“脚踩在岸上、
// 身体已经泡进水里”的情况：此时 m_IsInFreeze 仍可能是 false，救援点会被
// 刷新到水边。这里按完整物理盒采样中心、四角与四边中点。
template<typename F>
inline bool QmPracticeBoxTouchesPenaltyVolume(vec2 Position, float BoxSize, F &&IsPenaltyAt)
{
	if(!std::isfinite(Position.x) || !std::isfinite(Position.y) || !std::isfinite(BoxSize) || BoxSize <= 0.0f)
		return false;
	const float Half = BoxSize * 0.5f;
	const vec2 aSamples[] = {
		{0.0f, 0.0f},
		{-Half, -Half},
		{Half, -Half},
		{-Half, Half},
		{Half, Half},
		{0.0f, -Half},
		{0.0f, Half},
		{-Half, 0.0f},
		{Half, 0.0f},
	};
	for(const vec2 Offset : aSamples)
	{
		if(IsPenaltyAt(Position + Offset))
			return true;
	}
	return false;
}

// 练习救援点的刷新计划。站地时只记录“当前平台待定点”，不立刻覆盖 /r 的落点；
// 离开地面（跳跃/走出边缘/被冻结）才把上一帧的站立点固定为救援点。这样落在
// 新平台上不会把 /r 改成新平台，/r 回的是“上一个平台”。
struct SQmPracticeRescueRefreshPlan
{
	bool m_CaptureGround = false;
	bool m_SeedRescue = false;
	bool m_PromoteGround = false;
};

inline SQmPracticeRescueRefreshPlan QmPlanPracticeRescueRefresh(bool SafeGround, bool HasGroundTee, bool HasRescueAuto)
{
	SQmPracticeRescueRefreshPlan Plan;
	if(SafeGround)
	{
		Plan.m_CaptureGround = true;
		Plan.m_SeedRescue = !HasRescueAuto;
		return Plan;
	}
	Plan.m_PromoteGround = HasGroundTee;
	return Plan;
}

struct SQmPracticeRescueDecision
{
	bool m_SavePoint = false;
	bool m_Teleport = false;
};

// 服务器 ConRescue：manual 模式下 /r 先尝试就地设点，设点成功就完全不传送；
// 设点失败才退化成 Rescue()。auto 模式直接 Rescue()。
// Rescue() 在 super/invincible 时直接拒绝，所以这两个状态只拦住传送，不影响设点。
inline SQmPracticeRescueDecision QmEvaluatePracticeRescue(bool ManualMode, bool CanSetNow, bool HasSavedPoint, bool TeleportBlocked)
{
	SQmPracticeRescueDecision Decision;
	if(ManualMode && CanSetNow)
	{
		Decision.m_SavePoint = true;
		return Decision;
	}
	Decision.m_Teleport = HasSavedPoint && !TeleportBlocked;
	return Decision;
}

// 救援点保存的 tee 状态，对应服务器 CSaveTee 里客户端侧存在的字段。
// 服务器 Rescue() 在载入后还会强制清空速度与钩子，因此这两项不在这里保存。
// 冻结开始与忍者激活的 tick 按服务器做法存成相对值：载入时换算回绝对 tick，
// 保证剩余时长不随保存与使用之间的时间差缩短。
struct SQmPracticeSavedTee
{
	bool m_Valid = false;

	struct SQmPracticeSavedWeapon
	{
		int m_AmmoRegenStart = 0;
		int m_Ammocost = 0;
		bool m_Got = false;
	};

	vec2 m_Pos = vec2(0.0f, 0.0f);
	int m_ActiveWeapon = WEAPON_GUN;
	SQmPracticeSavedWeapon m_aWeapons[NUM_WEAPONS];

	int m_Jumped = 0;
	int m_JumpedTotal = 0;
	int m_Jumps = 0;
	bool m_EndlessJump = false;
	bool m_EndlessHook = false;
	bool m_Jetpack = false;

	bool m_CollisionDisabled = false;
	bool m_HookHitDisabled = false;
	bool m_HammerHitDisabled = false;
	bool m_ShotgunHitDisabled = false;
	bool m_GrenadeHitDisabled = false;
	bool m_LaserHitDisabled = false;
	bool m_HasTelegunGun = false;
	bool m_HasTelegunGrenade = false;
	bool m_HasTelegunLaser = false;
	bool m_Solo = false;

	int m_FreezeStartRelative = 0;
	bool m_DeepFrozen = false;
	bool m_LiveFrozen = false;

	vec2 m_NinjaActivationDir = vec2(0.0f, 0.0f);
	int m_NinjaActivationTickRelative = 0;
	int m_NinjaCurrentMoveTime = 0;
	int m_NinjaOldVelAmount = 0;

	// CCharacter 侧字段（CCharacterCore 之外）
	int m_FreezeTime = 0;
	int m_ReloadTimer = 0;
	int m_LastWeapon = WEAPON_HAMMER;
	int m_QueuedWeapon = -1;
	bool m_NinjaJetpack = false;
	int m_TuneZone = 0;
};

inline void QmCapturePracticeRescueCore(const CCharacterCore &Core, int NowTick, SQmPracticeSavedTee &Tee)
{
	Tee.m_Valid = true;
	Tee.m_Pos = Core.m_Pos;
	Tee.m_ActiveWeapon = Core.m_ActiveWeapon;
	for(int i = 0; i < NUM_WEAPONS; i++)
	{
		Tee.m_aWeapons[i].m_AmmoRegenStart = Core.m_aWeapons[i].m_AmmoRegenStart;
		Tee.m_aWeapons[i].m_Ammocost = Core.m_aWeapons[i].m_Ammocost;
		Tee.m_aWeapons[i].m_Got = Core.m_aWeapons[i].m_Got;
	}

	Tee.m_Jumped = Core.m_Jumped;
	Tee.m_JumpedTotal = Core.m_JumpedTotal;
	Tee.m_Jumps = Core.m_Jumps;
	Tee.m_EndlessJump = Core.m_EndlessJump;
	Tee.m_EndlessHook = Core.m_EndlessHook;
	Tee.m_Jetpack = Core.m_Jetpack;

	Tee.m_CollisionDisabled = Core.m_CollisionDisabled;
	Tee.m_HookHitDisabled = Core.m_HookHitDisabled;
	Tee.m_HammerHitDisabled = Core.m_HammerHitDisabled;
	Tee.m_ShotgunHitDisabled = Core.m_ShotgunHitDisabled;
	Tee.m_GrenadeHitDisabled = Core.m_GrenadeHitDisabled;
	Tee.m_LaserHitDisabled = Core.m_LaserHitDisabled;
	Tee.m_HasTelegunGun = Core.m_HasTelegunGun;
	Tee.m_HasTelegunGrenade = Core.m_HasTelegunGrenade;
	Tee.m_HasTelegunLaser = Core.m_HasTelegunLaser;
	Tee.m_Solo = Core.m_Solo;

	Tee.m_FreezeStartRelative = Core.m_FreezeStart ? NowTick - Core.m_FreezeStart : 0;
	Tee.m_DeepFrozen = Core.m_DeepFrozen;
	Tee.m_LiveFrozen = Core.m_LiveFrozen;

	Tee.m_NinjaActivationDir = Core.m_Ninja.m_ActivationDir;
	Tee.m_NinjaActivationTickRelative = Core.m_Ninja.m_ActivationTick ? NowTick - Core.m_Ninja.m_ActivationTick : 0;
	Tee.m_NinjaCurrentMoveTime = Core.m_Ninja.m_CurrentMoveTime;
	Tee.m_NinjaOldVelAmount = Core.m_Ninja.m_OldVelAmount;
}

inline void QmApplyPracticeRescueCore(CCharacterCore &Core, int NowTick, const SQmPracticeSavedTee &Tee)
{
	if(!Tee.m_Valid)
		return;

	Core.m_Pos = Tee.m_Pos;
	Core.m_Vel = vec2(0.0f, 0.0f);
	Core.m_ActiveWeapon = Tee.m_ActiveWeapon;
	for(int i = 0; i < NUM_WEAPONS; i++)
	{
		Core.m_aWeapons[i].m_AmmoRegenStart = Tee.m_aWeapons[i].m_AmmoRegenStart;
		Core.m_aWeapons[i].m_Ammocost = Tee.m_aWeapons[i].m_Ammocost;
		Core.m_aWeapons[i].m_Got = Tee.m_aWeapons[i].m_Got;
		// 服务器载入救援点时不恢复弹药数量（ddnet #2086），统一置 -1。
		Core.m_aWeapons[i].m_Ammo = -1;
	}

	Core.m_Jumped = Tee.m_Jumped;
	Core.m_JumpedTotal = Tee.m_JumpedTotal;
	Core.m_Jumps = Tee.m_Jumps;
	Core.m_EndlessJump = Tee.m_EndlessJump;
	Core.m_EndlessHook = Tee.m_EndlessHook;
	Core.m_Jetpack = Tee.m_Jetpack;

	Core.m_CollisionDisabled = Tee.m_CollisionDisabled;
	Core.m_HookHitDisabled = Tee.m_HookHitDisabled;
	Core.m_HammerHitDisabled = Tee.m_HammerHitDisabled;
	Core.m_ShotgunHitDisabled = Tee.m_ShotgunHitDisabled;
	Core.m_GrenadeHitDisabled = Tee.m_GrenadeHitDisabled;
	Core.m_LaserHitDisabled = Tee.m_LaserHitDisabled;
	Core.m_HasTelegunGun = Tee.m_HasTelegunGun;
	Core.m_HasTelegunGrenade = Tee.m_HasTelegunGrenade;
	Core.m_HasTelegunLaser = Tee.m_HasTelegunLaser;
	Core.m_Solo = Tee.m_Solo;

	Core.m_FreezeStart = Tee.m_FreezeStartRelative ? NowTick - Tee.m_FreezeStartRelative : 0;
	Core.m_DeepFrozen = Tee.m_DeepFrozen;
	Core.m_LiveFrozen = Tee.m_LiveFrozen;
	// FreezeEnd 是服务端按剩余冻结量现算的网络字段，CSaveTee 不保存它。
	// 不重算就会把救援前的状态留在核心上：/deep 后 /r，人已经能动能跳，
	// 渲染却因为 FreezeEnd == -1 一直把 Tee 画成冻结/深冻皮肤。
	Core.m_FreezeEnd = Tee.m_DeepFrozen ? -1 : (Tee.m_FreezeTime == 0 ? 0 : NowTick + Tee.m_FreezeTime);

	Core.m_Ninja.m_ActivationDir = Tee.m_NinjaActivationDir;
	Core.m_Ninja.m_ActivationTick = Tee.m_NinjaActivationTickRelative ? NowTick - Tee.m_NinjaActivationTickRelative : 0;
	Core.m_Ninja.m_CurrentMoveTime = Tee.m_NinjaCurrentMoveTime;
	Core.m_Ninja.m_OldVelAmount = Tee.m_NinjaOldVelAmount;

	// Rescue() 载入后强制恢复为无钩、静止，并且不恢复被保存时的事件队列，
	// 否则回放旧事件会重复播放音效/特效。
	Core.m_HookState = HOOK_IDLE;
	Core.m_HookPos = Core.m_Pos;
	Core.m_HookDir = vec2(0.0f, 0.0f);
	Core.m_HookTeleBase = vec2(0.0f, 0.0f);
	Core.m_HookTick = 0;
	Core.m_NewHook = false;
	Core.SetHookedPlayer(-1);
	Core.m_AttachedPlayers.clear();
	Core.m_TriggeredEvents = 0;
}

#endif
