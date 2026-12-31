/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_PREDICTION_ENTITIES_CHARACTER_H
#define GAME_CLIENT_PREDICTION_ENTITIES_CHARACTER_H

#include <generated/protocol.h>

#include <game/client/prediction/entity.h>
#include <game/client/prediction/tick_shift.h>
#include <game/gamecore.h>
#include <game/race_state.h>

#include <bitset>
#include <utility>

enum
{
	FAKETUNE_FREEZE = 1 << 0,
	FAKETUNE_SOLO = 1 << 1,
	FAKETUNE_NOJUMP = 1 << 2,
	FAKETUNE_NOCOLL = 1 << 3,
	FAKETUNE_NOHOOK = 1 << 4,
	FAKETUNE_JETPACK = 1 << 5,
	FAKETUNE_NOHAMMER = 1 << 6,
};

struct SCharacterTileContact;

class CCharacter : public CEntity
{
	friend class CGameWorld;
	CCharacter &operator=(const CCharacter &) = default;

public:
	static constexpr int ENTITY_TYPE = CGameWorld::ENTTYPE_CHARACTER;
	CCharacter(const CCharacter &) = default;

	~CCharacter() override;

	void PreTick() override;
	void Tick() override;
	void TickDeferred() override;

	bool IsGrounded();

	void SetWeapon(int Weapon);
	void SetSolo(bool Solo);
	void SetSuper(bool Super);
	void HandleWeaponSwitch();
	void DoWeaponSwitch();

	void HandleWeapons();
	void HandleNinja();
	void HandleJetpack();

	void OnPredictedInput(const CNetObj_PlayerInput *pNewInput);
	void OnDirectInput(const CNetObj_PlayerInput *pNewInput);
	void ReleaseHook();
	void ResetHook();
	void ResetInput();
	void FireWeapon();

	bool TakeDamage(vec2 Force, int Dmg, int From, int Weapon);

	void GiveWeapon(int Weapon, bool Remove = false);
	void GiveNinja();
	void RemoveNinja();

	void ResetVelocity();
	void SetVelocity(vec2 NewVelocity);
	void SetRawVelocity(vec2 NewVelocity);
	void AddVelocity(vec2 Addition);
	void ApplyMoveRestrictions();

	bool m_IsLocal;

	CTeamsCore *TeamsCore();
	bool Freeze(int Seconds);
	bool Freeze();
	bool Unfreeze(int Rescuer = -1);
	int Rescuer() const { return m_Rescuer; }
	void GiveAllWeapons();
	void ResetPickups();
	int Team();
	bool CanCollide(int ClientId) override;
	bool SameTeam(int ClientId);
	bool m_NinjaJetpack;
	int64_t m_FreezeTime;
	bool m_FrozenLastTick;
	vec2 m_PrevPos;
	vec2 m_PrevPrevPos;
	int m_TeleCheckpoint;

	int m_TileIndex = 0;
	int m_TileFIndex = 0;

	bool m_LastRefillJumps;

	// Setters/Getters because i don't want to modify vanilla vars access modifiers
	int GetLastWeapon() const { return m_LastWeapon; }
	void SetLastWeapon(int LastWeap) { m_LastWeapon = LastWeap; }
	int GetQueuedWeapon() const { return m_QueuedWeapon; }
	void SetQueuedWeapon(int QueuedWeap) { m_QueuedWeapon = QueuedWeap; }
	int GetReloadTimer() const { return m_ReloadTimer; }
	void SetReloadTimer(int Timer) { m_ReloadTimer = Timer; }
	int GetActiveWeapon() const { return m_Core.m_ActiveWeapon; }
	void SetActiveWeapon(int ActiveWeapon);
	CCharacterCore GetCore() const { return m_Core.DetachedCopy(); }
	void SetCore(const CCharacterCore &Core)
	{
		// 快练编辑副本中的钩子，写回时同步实际世界的挂接关系。
		if(m_PredictedDead)
		{
			// 编辑已死亡的留存对象不能替活人挂钩。显式恢复或收到新快照后才重新参与。
			m_Core = Core.DetachedCopy();
			DropPhysicsHooks();
		}
		else
		{
			m_Core.SetHookedPlayer(Core.HookedPlayer());
			m_Core = Core;
		}
		ClearBlockedRescue();
		SetCoreWorld(GameWorld());
	}
	const CCharacterCore *Core() const { return &m_Core; }
	bool GetWeaponGot(int Type) { return m_Core.m_aWeapons[Type].m_Got; }
	void SetWeaponGot(int Type, bool Value) { m_Core.m_aWeapons[Type].m_Got = Value; }
	int GetWeaponAmmo(int Type) { return m_Core.m_aWeapons[Type].m_Ammo; }
	void SetWeaponAmmo(int Type, int Value) { m_Core.m_aWeapons[Type].m_Ammo = Value; }
	void SetNinjaActivationDir(vec2 ActivationDir) { m_Core.m_Ninja.m_ActivationDir = ActivationDir; }
	void SetNinjaActivationTick(int ActivationTick) { m_Core.m_Ninja.m_ActivationTick = ActivationTick; }
	void SetNinjaCurrentMoveTime(int CurrentMoveTime) { m_Core.m_Ninja.m_CurrentMoveTime = CurrentMoveTime; }
	bool IsPredictedDead() const { return m_PredictedDead; }
	void SetPredictedDead(bool Dead);
	void PauseForPractice();
	int GetCid() { return m_Id; }
	void SetInput(const CNetObj_PlayerInput *pNewInput)
	{
		m_LatestInput = m_Input = *pNewInput;
		// it is not allowed to aim in the center
		if(m_Input.m_TargetX == 0 && m_Input.m_TargetY == 0)
		{
			m_Input.m_TargetY = m_LatestInput.m_TargetY = -1;
		}
	}
	// 世界分支重建和瞬移后，直接开火、下一次物理步进和冻结恢复都要接续同一份输入。
	void RebaseInput(const CNetObj_PlayerInput &Input)
	{
		SetInput(&Input);
		m_LatestPrevInput = m_PrevInput = m_SavedInput = m_Input;
	}
	int GetJumped() const { return m_Core.m_Jumped; }
	int GetAttackTick() const { return m_AttackTick; }
	int GetStrongWeakId() const { return m_StrongWeakId; }
	int GetLastDamageTick() const { return m_LastDamageTick; }
	int GetLastDamageFrom() const { return m_LastDamageFrom; }
	int GetLastDamageWeapon() const { return m_LastDamageWeapon; }

	CCharacter(CGameWorld *pGameWorld, int Id, CNetObj_Character *pChar, CNetObj_DDNetCharacter *pExtended = nullptr);
	void Read(CNetObj_Character *pChar, CNetObj_DDNetCharacter *pExtended, bool IsLocal);
	void SetCoreWorld(CGameWorld *pGameWorld);

	int m_LastSnapWeapon;
	int m_GameTeam = 0;
	bool m_CanMoveInFreeze;

	bool Match(const CNetObj_Character &Data) const;
	void ResetPrediction();
	void SetTuneZone(int Zone);
	int GetOverriddenTuneZone() const;
	int CurrentTuneZone();
	int GetPureTuneZone() const;

	bool HammerHitDisabled() const { return m_Core.m_HammerHitDisabled; }
	bool ShotgunHitDisabled() const { return m_Core.m_ShotgunHitDisabled; }
	bool LaserHitDisabled() const { return m_Core.m_LaserHitDisabled; }
	bool GrenadeHitDisabled() const { return m_Core.m_GrenadeHitDisabled; }

	bool IsSuper() const { return m_Core.m_Super; }

	// antiping
	void AntiPingInterference(int ClientId);
	bool IsInterfering() const { return m_Interfering; }
	int m_FreezeAccumulation;
	int m_AliveAccumulation;

	// TClient
	CNetObj_PlayerInput *LatestInput() { return &m_LatestInput; }
	[[nodiscard]] bool ShiftTickBase(int64_t TickDelta, QmTickShift::EMode Mode = QmTickShift::EMode::COMMIT);

private:
	// 保留镜头和回滚读取的角色对象，死亡后仅从物理核心登记表移除。
	void SetPhysicsInactive(bool Inactive, bool PracticePause);
	bool m_PredictedDead = false;
	CCharacterCore *PhysicsCore() { return m_PredictedDead ? nullptr : &m_Core; }
	void DropPhysicsHooks()
	{
		m_Core.SetHookedPlayer(-1);
		m_Core.m_HookState = HOOK_RETRACTED;
		m_Core.m_HookPos = m_Core.m_Pos;
		m_Core.m_AttachedPlayers.clear();
	}
	void UpdateQmAxiomHook();
	void HandleQmAxiomQuads();
	int m_QmAxiomHookQuad = -1;
	vec2 m_QmAxiomHookLocalPos = vec2(0, 0);
	bool m_LastQmAxiomRefillJumps = false;

	void OnCoreInterference(int ClientId, bool DisallowReset);
	void UpdateAntiPingInterference(int ClientId, bool DisallowReset);

	// weapon info
	std::bitset<MAX_CLIENTS> m_NinjaHitClients;

	int m_LastWeapon;
	int m_QueuedWeapon;

	int64_t m_ReloadTimer;
	int m_AttackTick;
	int m_LastDamageTick;
	int m_LastDamageFrom;
	int m_LastDamageWeapon;

	int m_MoveRestrictions = 0;

	int m_PainSoundTimer = 0;

	// these are non-heldback inputs
	CNetObj_PlayerInput m_LatestPrevInput;
	CNetObj_PlayerInput m_LatestInput;

	// input
	CNetObj_PlayerInput m_PrevInput;
	CNetObj_PlayerInput m_Input;
	CNetObj_PlayerInput m_SavedInput;

	int m_NumInputs;

	// 只跟随本次预测分支，重读服务器或再次冻结后不沿用旧的施救关系。
	int m_Rescuer = -1;
	void ClearBlockedRescue()
	{
		if(m_Rescuer >= 0 && (m_Core.m_DeepFrozen || m_Core.m_LiveFrozen || m_PredictedDead))
			m_Rescuer = -1;
	}

	// tune
	int m_TuneZone;
	int m_TuneZoneOverride;

	// the player core for the physics
	CCharacterCore m_Core;

	// DDRace

	static bool IsSwitchActiveCb(unsigned char Number, void *pUser);
	void HandleTiles(const SCharacterTileContact &Contact);
	void HandleStateTiles(unsigned char Game, unsigned char Front);
	void HandleSwitchTile(const SCharacterTileContact &Contact);
	bool m_PracticeMode = false;
	// 仅在同一次同步 Tick 内传递。分开执行的 PreTick 和 Tick 之间其他人可能已经切换门。
	struct SPreTickContact
	{
		int m_Center = -1;
		int m_MoveRestrictions = -1;
		bool m_CornersRead = false;
		bool m_CornerDeath = false;
	};
	SPreTickContact TickCore();
	void UpdateCoreArea(vec2 Before);
	void PredictDeath(const SPreTickContact &Pre);
	void HandleTeleport(int Type, int Number);
	void TeleportToCheckpoint(bool ResetVelocity, bool ReleaseHookedPlayers);
	void ApplyTeleport(vec2 Pos, bool ResetVelocity, bool ReleaseHookedPlayers, bool LoseWeapons);
	void HandleSkippableTiles(int Index);
	SPreTickContact DDRaceTick();
	void DDRacePostCoreTick(const SPreTickContact &Pre);
	void HandleTuneLayer();

	uint8_t m_StrongWeakId;

	int m_LastWeaponSwitchTick;
	int m_LastTuneZoneTick;

	bool m_Interfering;
};

#endif
