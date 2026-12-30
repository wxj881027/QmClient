/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "character.h"

#include "laser.h"
#include "projectile.h"

#include <engine/shared/config.h>

#include <generated/client_data.h>

#include <game/collision.h>
#include <game/mapitems.h>
#include <game/player_area_index.h>
#include <game/qm_axiom_quad_collision.h>

#include <array>

// Character, "physical" player's part

void CCharacter::SetWeapon(int Weapon)
{
	if(Weapon == m_Core.m_ActiveWeapon)
		return;

	m_LastWeapon = m_Core.m_ActiveWeapon;
	m_QueuedWeapon = -1;
	SetActiveWeapon(Weapon);

	GameWorld()->CreatePredictedSound(m_Pos, SOUND_WEAPON_SWITCH, GetCid());
}

void CCharacter::SetSolo(bool Solo)
{
	m_Core.m_Solo = Solo;
	TeamsCore()->SetSolo(GetCid(), Solo);
}

void CCharacter::SetSuper(bool Super)
{
	m_Core.m_Super = Super;
	if(m_Core.m_Super)
		TeamsCore()->Team(GetCid(), TeamsCore()->TeamSuper());
}

bool CCharacter::IsGrounded()
{
	if(Collision()->IsOnGround(m_Pos, GetProximityRadius()))
		return true;

	int MoveRestrictionsBelow = Collision()->GetMoveRestrictions(m_Pos + vec2(0, GetProximityRadius() / 2 + 4), 0.0f);
	return (MoveRestrictionsBelow & CANTMOVE_DOWN) != 0;
}

void CCharacter::HandleJetpack()
{
	if(m_NumInputs < 2)
		return;

	if(m_Core.m_ActiveWeapon < 0)
		return;

	vec2 Direction = normalize(vec2(m_LatestInput.m_TargetX, m_LatestInput.m_TargetY));

	bool FullAuto = false;
	if(m_Core.m_ActiveWeapon == WEAPON_GRENADE || m_Core.m_ActiveWeapon == WEAPON_SHOTGUN || m_Core.m_ActiveWeapon == WEAPON_LASER)
		FullAuto = true;
	if(m_Core.m_Jetpack && m_Core.m_ActiveWeapon == WEAPON_GUN)
		FullAuto = true;

	// check if we gonna fire
	bool WillFire = false;
	if(CountInput(m_LatestPrevInput.m_Fire, m_LatestInput.m_Fire).m_Presses)
		WillFire = true;

	if(FullAuto && (m_LatestInput.m_Fire & 1) && m_Core.m_aWeapons[m_Core.m_ActiveWeapon].m_Ammo)
		WillFire = true;

	if(!WillFire)
		return;

	// check for ammo
	if(!m_Core.m_aWeapons[m_Core.m_ActiveWeapon].m_Ammo || m_FreezeTime)
	{
		return;
	}

	switch(m_Core.m_ActiveWeapon)
	{
	case WEAPON_GUN:
	{
		if(m_Core.m_Jetpack)
		{
			float Strength = GetTuning(GetOverriddenTuneZone())->m_JetpackStrength;
			// 喷气推力在装填检查前生效，不能只靠本拍是否生成弹体判断。
			if(Strength != 0.0f)
				GameWorld()->ObserveWeaponAim(GetCid(), m_LatestInput);
			TakeDamage(Direction * -1.0f * (Strength / 100.0f / 6.11f), 0, GetCid(), m_Core.m_ActiveWeapon);
		}
	}
	}
}

void CCharacter::RemoveNinja()
{
	m_Core.m_Ninja.m_CurrentMoveTime = 0;
	m_Core.m_aWeapons[WEAPON_NINJA].m_Got = false;
	m_Core.m_ActiveWeapon = m_LastWeapon;

	SetWeapon(m_Core.m_ActiveWeapon);
}

void CCharacter::HandleNinja()
{
	if(m_Core.m_ActiveWeapon != WEAPON_NINJA)
		return;

	if((static_cast<int64_t>(GameWorld()->GameTick()) - m_Core.m_Ninja.m_ActivationTick) > (g_pData->m_Weapons.m_Ninja.m_Duration * GameWorld()->GameTickSpeed() / 1000))
	{
		// time's up, return
		RemoveNinja();
		return;
	}

	// force ninja Weapon
	SetWeapon(WEAPON_NINJA);

	m_Core.m_Ninja.m_CurrentMoveTime--;

	if(m_Core.m_Ninja.m_CurrentMoveTime == 0)
	{
		// reset velocity
		m_Core.m_Vel = m_Core.m_Ninja.m_ActivationDir * m_Core.m_Ninja.m_OldVelAmount;
	}

	if(m_Core.m_Ninja.m_CurrentMoveTime > 0)
	{
		// Set velocity
		m_Core.m_Vel = m_Core.m_Ninja.m_ActivationDir * g_pData->m_Weapons.m_Ninja.m_Velocity;
		vec2 OldPos = m_Pos;
		Collision()->MoveBox(&m_Core.m_Pos, &m_Core.m_Vel, vec2(m_ProximityRadius, m_ProximityRadius), vec2(GetTuning(GetOverriddenTuneZone())->m_GroundElasticityX, GetTuning(GetOverriddenTuneZone())->m_GroundElasticityY));

		// reset velocity so the client doesn't predict stuff
		m_Core.m_Vel = vec2(0.f, 0.f);

		// check if we Hit anything along the way
		{
			if(TeamsCore()->GetSolo(GetCid()))
				return;
			// MoveBox 推进核心位置，实体位置仍是本次移动前的 OldPos。
			const float Radius = m_ProximityRadius * 2.0f;
			CGameWorld::SCharacterHit aHits[MAX_CLIENTS];
			for(const auto &Hit : GameWorld()->FindCharacters(OldPos, Radius, aHits))
			{
				auto *pChr = Hit.m_pCharacter;
				if(pChr == this)
					continue;

				// Don't hit players in other teams
				if(Team() != pChr->Team())
					continue;

				const int ClientId = pChr->GetCid();

				// Don't hit players in solo parts
				if(TeamsCore()->GetSolo(ClientId))
					continue;

				// make sure we haven't Hit this object before
				if(m_NinjaHitClients.test(ClientId))
					continue;

				// check so we are sufficiently close
				if(Hit.m_Distance > Radius)
					continue;

				// Hit a player, give them damage and stuffs...
				GameWorld()->CreatePredictedSound(pChr->m_Pos, SOUND_NINJA_HIT, GetCid());
				// set their velocity to fast upward (for now)
				m_NinjaHitClients.set(ClientId);

				pChr->TakeDamage(vec2(0, -10.0f), g_pData->m_Weapons.m_Ninja.m_pBase->m_Damage, GetCid(), WEAPON_NINJA);
			}
		}

		return;
	}
}

void CCharacter::DoWeaponSwitch()
{
	// make sure we can switch
	if(m_ReloadTimer != 0 || m_QueuedWeapon == -1)
		return;
	if(m_Core.m_aWeapons[WEAPON_NINJA].m_Got || !m_Core.m_aWeapons[m_QueuedWeapon].m_Got)
		return;

	// switch Weapon
	SetWeapon(m_QueuedWeapon);
}

void CCharacter::HandleWeaponSwitch()
{
	if(m_NumInputs < 2)
		return;

	int WantedWeapon = m_Core.m_ActiveWeapon;
	if(m_QueuedWeapon != -1)
		WantedWeapon = m_QueuedWeapon;

	bool Anything = false;
	for(int i = 0; i < NUM_WEAPONS - 1; ++i)
		if(m_Core.m_aWeapons[i].m_Got)
			Anything = true;
	if(!Anything)
		return;
	// select Weapon
	int Next = CountInput(m_LatestPrevInput.m_NextWeapon, m_LatestInput.m_NextWeapon).m_Presses;
	int Prev = CountInput(m_LatestPrevInput.m_PrevWeapon, m_LatestInput.m_PrevWeapon).m_Presses;

	if(Next < 128) // make sure we only try sane stuff
	{
		while(Next) // Next Weapon selection
		{
			WantedWeapon = (WantedWeapon + 1) % NUM_WEAPONS;
			if(m_Core.m_aWeapons[WantedWeapon].m_Got)
				Next--;
		}
	}

	if(Prev < 128) // make sure we only try sane stuff
	{
		while(Prev) // Prev Weapon selection
		{
			WantedWeapon = (WantedWeapon - 1) < 0 ? NUM_WEAPONS - 1 : WantedWeapon - 1;
			if(m_Core.m_aWeapons[WantedWeapon].m_Got)
				Prev--;
		}
	}

	// Direct Weapon selection
	if(m_LatestInput.m_WantedWeapon)
		WantedWeapon = m_Input.m_WantedWeapon - 1;

	// check for insane values
	if(WantedWeapon >= 0 && WantedWeapon < NUM_WEAPONS && WantedWeapon != m_Core.m_ActiveWeapon && m_Core.m_aWeapons[WantedWeapon].m_Got)
		m_QueuedWeapon = WantedWeapon;

	DoWeaponSwitch();
}

void CCharacter::FireWeapon()
{
	if(m_PredictedDead || m_NumInputs < 2)
		return;

	if(!GameWorld()->m_WorldConfig.m_PredictWeapons)
		return;

	if(m_ReloadTimer != 0)
		return;

	DoWeaponSwitch();
	vec2 Direction = normalize(vec2(m_LatestInput.m_TargetX, m_LatestInput.m_TargetY));

	bool FullAuto = false;
	if(m_Core.m_ActiveWeapon == WEAPON_GRENADE || m_Core.m_ActiveWeapon == WEAPON_SHOTGUN || m_Core.m_ActiveWeapon == WEAPON_LASER)
		FullAuto = true;
	if(m_Core.m_Jetpack && m_Core.m_ActiveWeapon == WEAPON_GUN)
		FullAuto = true;
	if(m_FrozenLastTick)
		FullAuto = true;

	// don't fire hammer when player is deep and sv_deepfly is disabled
	if(!g_Config.m_SvDeepfly && m_Core.m_ActiveWeapon == WEAPON_HAMMER && m_Core.m_DeepFrozen)
		return;

	// check if we gonna fire
	const bool FirePressed = CountInput(m_LatestPrevInput.m_Fire, m_LatestInput.m_Fire).m_Presses != 0;
	bool WillFire = FirePressed;

	if(FullAuto && (m_LatestInput.m_Fire & 1) && m_Core.m_ActiveWeapon >= 0 && m_Core.m_aWeapons[m_Core.m_ActiveWeapon].m_Ammo)
		WillFire = true;

	if(!WillFire)
		return;

	if(m_FreezeTime)
	{
		// Timer stuff to avoid shrieking orchestra caused by unfreeze-plasma
		if(m_PainSoundTimer <= 0 && !(m_LatestPrevInput.m_Fire & 1))
		{
			m_PainSoundTimer = 1 * GameWorld()->GameTickSpeed();
			GameWorld()->CreatePredictedSound(m_Pos, SOUND_PLAYER_PAIN_LONG, GetCid());
		}
		return;
	}

	// check for ammo
	if(m_Core.m_ActiveWeapon < 0 || !m_Core.m_aWeapons[m_Core.m_ActiveWeapon].m_Ammo || m_FreezeTime)
	{
		return;
	}

	// 只登记真正读取方向的路径。锤子这次即使挥空了，重瞄后也可能击中另一侧的角色。
	const auto ObserveAim = [this] { GameWorld()->ObserveWeaponAim(GetCid(), m_LatestInput); };
	vec2 ProjStartPos = m_Pos + Direction * m_ProximityRadius * 0.75f;

	switch(m_Core.m_ActiveWeapon)
	{
	case WEAPON_HAMMER:
	{
		if(m_Core.m_HammerHitDisabled)
			break;

		// 一份输入可能已经包含松开边沿，取最近一次按下的奇数计数。自动开火不复用旧按键。
		const int Fire = m_LatestInput.m_Fire & INPUT_STATE_MASK;
		const int HammerFire = FirePressed ? (((Fire - 1) & INPUT_STATE_MASK) | 1) : -1;
		GameWorld()->CreatePredictedSound(m_Pos, SOUND_HAMMER_FIRE, GetCid(), HammerFire);

		ObserveAim();
		CGameWorld::SCharacterHit aHits[MAX_CLIENTS];
		int Hits = 0;
		for(const auto &Hit : GameWorld()->FindCharacters(ProjStartPos, m_ProximityRadius * 0.5f, aHits))
		{
			auto *pTarget = Hit.m_pCharacter;
			if(pTarget == this || !CanCollide(pTarget->GetCid()))
				continue;

			const vec2 Contact = Hit.m_Distance > 0.0f ?
				pTarget->m_Pos - Hit.NormalizeOffset(pTarget->m_Pos - ProjStartPos) * GetProximityRadius() * 0.5f :
				ProjStartPos;
			GameWorld()->CreatePredictedHammerHitEvent(Contact, GetCid(), pTarget->GetCid(), HammerFire);

			const vec2 Delta = pTarget->m_Pos - m_Pos;
			const float Distance = length(Delta);
			const vec2 Dir = Distance > 0.0f ? Delta * (1.0f / Distance) : vec2(0.f, -1.f);

			float Strength = GetTuning(GetOverriddenTuneZone())->m_HammerStrength;

			vec2 Temp = pTarget->m_Core.m_Vel + normalize(Dir + vec2(0.f, -1.1f)) * 10.0f;
			Temp = ClampVel(pTarget->m_MoveRestrictions, Temp);
			Temp -= pTarget->m_Core.m_Vel;

			vec2 Force = vec2(0.f, -1.0f) + Temp;

			if(GameWorld()->m_WorldConfig.m_IsFNG)
			{
				if(m_GameTeam == pTarget->m_GameTeam && pTarget->m_LastSnapWeapon == WEAPON_NINJA) // melt hammer
				{
					Force.x *= 50 * 0.01f;
					Force.y *= 50 * 0.01f;
				}
				else
				{
					Force.x *= 320 * 0.01f;
					Force.y *= 120 * 0.01f;
				}
			}
			else
			{
				Force *= Strength;
			}

			pTarget->TakeDamage(Force, g_pData->m_Weapons.m_Hammer.m_pBase->m_Damage,
				GetCid(), m_Core.m_ActiveWeapon);
			pTarget->Unfreeze(GetCid());

			Hits++;

			AntiPingInterference(pTarget->GetCid());
		}

		// if we Hit anything, we have to wait for the reload
		if(Hits)
		{
			float FireDelay = GetTuning(GetOverriddenTuneZone())->m_HammerHitFireDelay;
			m_ReloadTimer = FireDelay * GameWorld()->GameTickSpeed() / 1000;
		}
	}
	break;

	case WEAPON_GUN:
	{
		if(!m_Core.m_Jetpack || !m_NinjaJetpack || m_Core.m_HasTelegunGun)
		{
			ObserveAim();
			int Lifetime = (int)(GameWorld()->GameTickSpeed() * GetTuning(GetOverriddenTuneZone())->m_GunLifetime);

			GameWorld()->NewEntity<CProjectile>(
				WEAPON_GUN, //Type
				GetCid(), //Owner
				ProjStartPos, //Pos
				Direction, //Dir
				Lifetime, //Span
				false, //Freeze
				false, //Explosive
				0, //Force
				-1 //SoundImpact
			);

			GameWorld()->CreatePredictedSound(m_Pos, SOUND_GUN_FIRE, GetCid()); // NOLINT(clang-analyzer-unix.Malloc)
		}
	}
	break;

	case WEAPON_SHOTGUN:
	{
		if(GameWorld()->m_WorldConfig.m_IsVanilla)
		{
			ObserveAim();
			int ShotSpread = 2;
			for(int i = -ShotSpread; i <= ShotSpread; ++i)
			{
				const float aSpreading[] = {-0.185f, -0.070f, 0, 0.070f, 0.185f};
				float a = angle(Direction);
				a += aSpreading[i + 2];
				float v = 1 - (absolute(i) / (float)ShotSpread);
				float Speed = mix((float)GlobalTuning()->m_ShotgunSpeeddiff, 1.0f, v);
				GameWorld()->NewEntity<CProjectile>(
					WEAPON_SHOTGUN, //Type
					GetCid(), //Owner
					ProjStartPos, //Pos
					direction(a) * Speed, //Dir
					(int)(GameWorld()->GameTickSpeed() * GlobalTuning()->m_ShotgunLifetime), //Span
					false, //Freeze
					false, //Explosive
					-1 //SoundImpact
				);
			}
		}
		else if(GameWorld()->m_WorldConfig.m_IsDDRace)
		{
			ObserveAim();
			float LaserReach = GetTuning(GetOverriddenTuneZone())->m_LaserReach;

			GameWorld()->NewEntity<CLaser>(m_Pos, Direction, LaserReach, GetCid(), WEAPON_SHOTGUN);
		}

		GameWorld()->CreatePredictedSound(m_Pos, SOUND_SHOTGUN_FIRE, GetCid());
	}
	break;

	case WEAPON_GRENADE:
	{
		ObserveAim();
		int Lifetime = (int)(GameWorld()->GameTickSpeed() * GetTuning(GetOverriddenTuneZone())->m_GrenadeLifetime);

		GameWorld()->NewEntity<CProjectile>(
			WEAPON_GRENADE, //Type
			GetCid(), //Owner
			ProjStartPos, //Pos
			Direction, //Dir
			Lifetime, //Span
			false, //Freeze
			true, //Explosive
			SOUND_GRENADE_EXPLODE //SoundImpact
		); //SoundImpact

		GameWorld()->CreatePredictedSound(m_Pos, SOUND_GRENADE_FIRE, GetCid());
	}
	break;

	case WEAPON_LASER:
	{
		ObserveAim();
		float LaserReach = GetTuning(GetOverriddenTuneZone())->m_LaserReach;

		GameWorld()->NewEntity<CLaser>(m_Pos, Direction, LaserReach, GetCid(), WEAPON_LASER);
		GameWorld()->CreatePredictedSound(m_Pos, SOUND_LASER_FIRE, GetCid());
	}
	break;

	case WEAPON_NINJA:
	{
		// reset Hit objects
		m_NinjaHitClients.reset();

		ObserveAim();
		m_Core.m_Ninja.m_ActivationDir = Direction;
		m_Core.m_Ninja.m_CurrentMoveTime = g_pData->m_Weapons.m_Ninja.m_Movetime * GameWorld()->GameTickSpeed() / 1000;

		// clamp to prevent massive MoveBox calculation lag with SG bug
		m_Core.m_Ninja.m_OldVelAmount = std::clamp(length(m_Core.m_Vel), 0.0f, 6000.0f);

		GameWorld()->CreatePredictedSound(m_Pos, SOUND_NINJA_FIRE, GetCid());
	}
	break;
	}

	m_AttackTick = GameWorld()->GameTick(); // NOLINT(clang-analyzer-unix.Malloc)

	// -1 is no weapon, handled here so pain sound still plays when firing in freeze
	if(!m_ReloadTimer && m_Core.m_ActiveWeapon != -1)
	{
		m_ReloadTimer = GetTuning(GetOverriddenTuneZone())->GetWeaponFireDelay(m_Core.m_ActiveWeapon) * GameWorld()->GameTickSpeed();
	}
}

void CCharacter::HandleWeapons()
{
	//ninja
	HandleNinja();
	HandleJetpack();

	if(m_PainSoundTimer > 0)
		m_PainSoundTimer--;

	// check reload timer
	if(m_ReloadTimer)
	{
		m_ReloadTimer--;
		return;
	}

	// fire Weapon, if wanted
	FireWeapon();
}

void CCharacter::GiveNinja()
{
	m_Core.m_Ninja.m_ActivationTick = GameWorld()->GameTick();
	m_Core.m_aWeapons[WEAPON_NINJA].m_Got = true;
	if(m_FreezeTime == 0)
		m_Core.m_aWeapons[WEAPON_NINJA].m_Ammo = -1;
	if(m_Core.m_ActiveWeapon != WEAPON_NINJA)
		m_LastWeapon = m_Core.m_ActiveWeapon;
	SetActiveWeapon(WEAPON_NINJA);

	if(GameWorld()->m_WorldConfig.m_IsVanilla)
		GameWorld()->CreatePredictedSound(m_Pos, SOUND_PICKUP_NINJA, GetCid());
}

void CCharacter::OnPredictedInput(const CNetObj_PlayerInput *pNewInput)
{
	// skip the input if chat is active
	if(!GameWorld()->m_WorldConfig.m_BugDDRaceInput && pNewInput->m_PlayerFlags & PLAYERFLAG_CHATTING)
	{
		// save the reset input
		mem_copy(&m_SavedInput, &m_Input, sizeof(m_SavedInput));
		return;
	}

	// 旁观模式的输入不在瞄准坐标系内，保留上一个有效目标点。
	const int PrevTargetX = m_Input.m_TargetX;
	const int PrevTargetY = m_Input.m_TargetY;
	mem_copy(&m_Input, pNewInput, sizeof(m_Input));
	if(pNewInput->m_PlayerFlags & PLAYERFLAG_SPEC_CAM)
	{
		m_Input.m_TargetX = PrevTargetX;
		m_Input.m_TargetY = PrevTargetY;
	}

	// it is not allowed to aim in the center
	if(m_Input.m_TargetX == 0 && m_Input.m_TargetY == 0)
		m_Input.m_TargetY = -1;

	mem_copy(&m_SavedInput, &m_Input, sizeof(m_SavedInput));
}

void CCharacter::OnDirectInput(const CNetObj_PlayerInput *pNewInput)
{
	// skip the input if chat is active
	if(!GameWorld()->m_WorldConfig.m_BugDDRaceInput && pNewInput->m_PlayerFlags & PLAYERFLAG_CHATTING)
	{
		// reset input
		ResetInput();
		// mods that do not allow inputs to be held while chatting also do not allow to hold hook
		m_Input.m_Hook = 0;
		return;
	}

	m_NumInputs++;
	mem_copy(&m_LatestPrevInput, &m_LatestInput, sizeof(m_LatestInput));
	const int PrevTargetX = m_LatestPrevInput.m_TargetX;
	const int PrevTargetY = m_LatestPrevInput.m_TargetY;
	mem_copy(&m_LatestInput, pNewInput, sizeof(m_LatestInput));
	if(pNewInput->m_PlayerFlags & PLAYERFLAG_SPEC_CAM)
	{
		m_LatestInput.m_TargetX = PrevTargetX;
		m_LatestInput.m_TargetY = PrevTargetY;
	}

	// it is not allowed to aim in the center
	if(m_LatestInput.m_TargetX == 0 && m_LatestInput.m_TargetY == 0)
		m_LatestInput.m_TargetY = -1;

	// 死亡期间仍消费输入计数，防止恢复时补发已松开的按键。
	if(!m_PredictedDead && m_NumInputs > 1 && Team() != TEAM_SPECTATORS)
	{
		HandleWeaponSwitch();
		FireWeapon();
	}

	mem_copy(&m_LatestPrevInput, &m_LatestInput, sizeof(m_LatestInput));
}

void CCharacter::ReleaseHook()
{
	m_Core.SetHookedPlayer(-1);
	m_Core.m_HookState = HOOK_RETRACTED;
	m_Core.m_TriggeredEvents |= COREEVENT_HOOK_RETRACT;
}

void CCharacter::ResetHook()
{
	ReleaseHook();
	m_Core.m_HookPos = m_Core.m_Pos;
}

void CCharacter::ResetInput()
{
	m_Input.m_Direction = 0;
	// m_Input.m_Hook = 0;
	// simulate releasing the fire button
	if((m_Input.m_Fire & 1) != 0)
		m_Input.m_Fire++;
	m_Input.m_Fire &= INPUT_STATE_MASK;
	m_Input.m_Jump = 0;
	m_LatestPrevInput = m_LatestInput = m_Input;
}

CCharacter::SPreTickContact CCharacter::TickCore()
{
	UpdateQmAxiomHook();
	SPreTickContact Pre = DDRaceTick();
	const bool SameCenter = m_Core.m_Pos == m_Pos && m_Core.m_Id == GetCid() && m_Core.m_Id >= 0 && m_Core.Collision() == Collision();
	m_Core.m_Input = m_Input;
	const auto Result = m_Core.Tick(true, !m_pGameWorld->m_WorldConfig.m_NoWeakHookAndBounce, GameWorld()->CharacterIds(), GameWorld()->m_pCoreArea);
	// 冻结期间可以一直按钩，真正读取准星的是解冻后首次出钩的这一拍。
	if(Result.m_HookUsedAim)
		GameWorld()->ObserveActionAim(GetCid(), m_Input);
	// 核心按编号依次尝试更近的目标。只把本拍最终抓住的玩家加入预测交互组。
	if((m_Core.m_TriggeredEvents & COREEVENT_HOOK_ATTACH_PLAYER) && m_Core.HookedPlayer() >= 0)
		GameWorld()->ObserveInteraction(GetCid(), m_Core.HookedPlayer());
	if(SameCenter)
		Pre.m_MoveRestrictions = m_Core.MoveRestrictions();
	UpdateQmAxiomHook();
	return Pre;
}

void CCharacter::PreTick()
{
	if(!m_PredictedDead)
		TickCore();
}

void CCharacter::Tick()
{
	if(m_PredictedDead)
	{
		m_Core.m_TriggeredEvents = 0;
		return;
	}
	const vec2 Before = m_Core.m_Pos;
	SPreTickContact Pre;
	if(m_pGameWorld->m_WorldConfig.m_NoWeakHookAndBounce)
		m_Core.TickDeferred(GameWorld()->CharacterIds(), GameWorld()->m_pCoreArea);
	else
		Pre = TickCore();

	// handle Weapons
	HandleWeapons();
	HandleQmAxiomQuads();

	DDRacePostCoreTick(Pre);
	// 跨过深冻与解深冻格时，普通冻结的倒计时仍独立推进。只补齐显示标记，不改变输入限制。
	if(m_Core.m_DeepFrozen)
	{
		if(m_Core.m_FreezeEnd == 0 && GameWorld()->m_WorldConfig.m_PredictFreeze)
			m_Core.m_FreezeEnd = -1;
	}
	else if(m_Core.m_FreezeEnd == -1 && GameWorld()->m_WorldConfig.m_PredictFreeze)
	{
		if(m_FreezeTime <= 0)
			m_Core.m_FreezeEnd = 0;
		else if(QmTickShift::CanShift(GameWorld()->GameTick(), m_FreezeTime))
			m_Core.m_FreezeEnd = static_cast<int>(GameWorld()->GameTick() + m_FreezeTime);
	}
	// 同一拍锤醒后还可能进入深冻、活冻或死亡区域，这些判定不一定调用 Freeze。
	ClearBlockedRescue();

	// antiping
	if(IsInterfering())
	{
		// 玩家移动或钩住墙壁时关闭基于交互的动态 antiping
		if((!m_FreezeTime || g_Config.m_ClAntiPingPlayers != 3) && (m_Input.m_Direction != m_PrevInput.m_Direction || m_Input.m_Jump != m_PrevInput.m_Jump || m_Core.m_TriggeredEvents & COREEVENT_HOOK_ATTACH_GROUND))
		{
			m_Interfering = false;
		}
	}

	// Previnput
	m_PrevInput = m_Input;

	m_PrevPrevPos = m_PrevPos;
	m_PrevPos = m_Core.m_Pos;
	UpdateCoreArea(Before);
}

void CCharacter::UpdateCoreArea(vec2 Before)
{
	// 同拍后面的人必须能命中已跨格的角色，包括传送和忍者冲刺。
	auto &pArea = GameWorld()->m_pCoreArea;
	if(pArea && Before != m_Core.m_Pos && !m_PredictedDead && !pArea->Include(GetCid(), m_Core.m_Pos))
		pArea = nullptr;
}

void CCharacter::TickDeferred()
{
	if(m_PredictedDead)
		return;
	const vec2 Before = m_Core.m_Pos;
	m_Core.Move(GameWorld()->CharacterIds(), GameWorld()->m_pCoreArea);
	m_Core.Quantize();
	m_Pos = m_Core.m_Pos;
	UpdateCoreArea(Before);
}

bool CCharacter::TakeDamage(vec2 Force, int Dmg, int From, int Weapon)
{
	if(m_PredictedDead)
		return false;
	m_LastDamageTick = GameWorld()->GameTick();
	m_LastDamageFrom = From;
	m_LastDamageWeapon = Weapon;

	vec2 Temp = m_Core.m_Vel + Force;
	m_Core.m_Vel = ClampVel(m_MoveRestrictions, Temp);
	return true;
}

// DDRace

bool CCharacter::CanCollide(int ClientId)
{
	return TeamsCore()->CanCollide(GetCid(), ClientId);
}

bool CCharacter::SameTeam(int ClientId)
{
	return TeamsCore()->SameTeam(GetCid(), ClientId);
}

int CCharacter::Team()
{
	return TeamsCore()->Team(GetCid());
}

void CCharacter::SetPredictedDead(bool Dead)
{
	SetPhysicsInactive(Dead, false);
}

void CCharacter::PauseForPractice()
{
	SetPhysicsInactive(true, true);
}

void CCharacter::SetPhysicsInactive(bool Dead, bool PracticePause)
{
	if(m_PredictedDead == Dead)
		return;
	m_PredictedDead = Dead;

	CGameWorld *pWorld = GameWorld();
	const bool Registered = pWorld && pWorld->GetCharacterById(m_Id) == this;
	if(Registered)
	{
		pWorld->InvalidateChildPrediction();
		pWorld->m_Core.m_apCharacters[m_Id] = PhysicsCore();
	}

	if(!Dead)
	{
		if(Registered)
		{
			// 恢复可能发生在索引建立后，当前位置未必在旧候选里。
			pWorld->m_pCharacterGrid = nullptr;
			pWorld->m_pCoreArea = nullptr;
			if(!pWorld->m_ReadingSnapshot && !pWorld->m_PendingHookLinks.empty())
				pWorld->ResolvePendingHooks();
		}
		return;
	}

	// 本地 /spec 已解开玩家之间的钩子，只暂时摘除物理槽。
	// 保留地形挂钩、动态墙面锚点和单人状态，恢复后继续使用。
	if(PracticePause)
	{
		if(Registered)
			pWorld->m_PendingHookLinks |= m_Core.m_AttachedPlayers;
		m_Core.m_AttachedPlayers.clear();
		return;
	}

	m_Rescuer = -1;
	m_QmAxiomHookQuad = -1;
	if(Registered)
	{
		// 其他人的钩子在各自下一次核心 Tick 读到空槽才回收，不能提前替他们松钩。
		// 期间若快照纠正了死亡，仅给仍持钩的角色补回反向挂接。
		pWorld->m_PendingHookLinks |= m_Core.m_AttachedPlayers;
		pWorld->m_PendingHookLinks.erase(m_Id);
		SetSolo(false);
	}
	else
	{
		// 未登记副本和已被同号新角色替代的旧对象都不拥有世界里的挂接与队伍。
		m_Core = m_Core.DetachedCopy();
		m_Core.m_Solo = false;
	}
	DropPhysicsHooks();
	if(!Registered && pWorld)
		SetCoreWorld(pWorld);
}

void CCharacter::PredictDeath(const SPreTickContact &Pre)
{
	if(!GameWorld()->m_WorldConfig.m_PredictDeath || !GameWorld()->m_WorldConfig.m_PredictTiles || Team() != TEAM_FLOCK)
		return;
	if(GameLayerClipped(m_Pos))
	{
		SetPredictedDead(true);
		return;
	}
	if(m_Core.m_Super || m_Core.m_Invincible)
		return;
	const float Offset = GetProximityRadius() / 3.0f;
	if(!(Pre.m_CornersRead ? Pre.m_CornerDeath : Collision()->HasDeathAtCorners(m_Pos, vec2(-Offset, -Offset))))
		return;
	if(m_PracticeMode)
		Freeze();
	else
		SetPredictedDead(true);
}

void CCharacter::HandleSkippableTiles(int Index)
{
	vec2 Direction;
	int Force, Type, MaxSpeed;
	if(Index < 0 || !Collision()->GetActiveSpeedup(Index, &Direction, &Force, &MaxSpeed, &Type))
		return;
	vec2 TempVel = m_Core.m_Vel;
	if(Type == TILE_SPEED_BOOST_OLD)
	{
		float TeeAngle, SpeederAngle, DiffAngle, SpeedLeft, TeeSpeed;
		if(Force == 255 && MaxSpeed)
		{
			m_Core.m_Vel = Direction * (MaxSpeed / 5);
		}
		else
		{
			if(MaxSpeed > 0 && MaxSpeed < 5)
				MaxSpeed = 5;
			if(MaxSpeed > 0)
			{
				if(Direction.x > 0.0000001f)
					SpeederAngle = -std::atan(Direction.y / Direction.x);
				else if(Direction.x < 0.0000001f)
					SpeederAngle = std::atan(Direction.y / Direction.x) + 2.0f * std::asin(1.0f);
				else if(Direction.y > 0.0000001f)
					SpeederAngle = std::asin(1.0f);
				else
					SpeederAngle = std::asin(-1.0f);

				if(SpeederAngle < 0)
					SpeederAngle = 4.0f * std::asin(1.0f) + SpeederAngle;

				if(TempVel.x > 0.0000001f)
					TeeAngle = -std::atan(TempVel.y / TempVel.x);
				else if(TempVel.x < 0.0000001f)
					TeeAngle = std::atan(TempVel.y / TempVel.x) + 2.0f * std::asin(1.0f);
				else if(TempVel.y > 0.0000001f)
					TeeAngle = std::asin(1.0f);
				else
					TeeAngle = std::asin(-1.0f);

				if(TeeAngle < 0)
					TeeAngle = 4.0f * std::asin(1.0f) + TeeAngle;

				TeeSpeed = std::sqrt(std::pow(TempVel.x, 2) + std::pow(TempVel.y, 2));

				DiffAngle = SpeederAngle - TeeAngle;
				SpeedLeft = MaxSpeed / 5.0f - std::cos(DiffAngle) * TeeSpeed;
				if(absolute((int)SpeedLeft) > Force && SpeedLeft > 0.0000001f)
					TempVel += Direction * Force;
				else if(absolute((int)SpeedLeft) > Force)
					TempVel += Direction * -Force;
				else
					TempVel += Direction * SpeedLeft;
			}
			else
			{
				TempVel += Direction * Force;
			}

			m_Core.m_Vel = ClampVel(m_MoveRestrictions, TempVel);
		}
	}
	else if(Type == TILE_SPEED_BOOST)
	{
		constexpr float MaxSpeedScale = 5.0f;
		if(MaxSpeed == 0)
		{
			const auto *pTuning = GetTuning(GetOverriddenTuneZone());
			float MaxRampSpeed = pTuning->m_VelrampRange / (50 * log(std::max((float)pTuning->m_VelrampCurvature, 1.01f)));
			MaxSpeed = std::max(MaxRampSpeed, pTuning->m_VelrampStart / 50) * MaxSpeedScale;
		}

		// (signed) length of projection
		float CurrentDirectionalSpeed = dot(Direction, m_Core.m_Vel);
		float TempMaxSpeed = MaxSpeed / MaxSpeedScale;
		if(CurrentDirectionalSpeed + Force > TempMaxSpeed)
			TempVel += Direction * (TempMaxSpeed - CurrentDirectionalSpeed);
		else
			TempVel += Direction * Force;
		m_Core.m_Vel = ClampVel(m_MoveRestrictions, TempVel);
	}
}

bool CCharacter::IsSwitchActiveCb(unsigned char Number, void *pUser)
{
	auto *pThis = static_cast<CCharacter *>(pUser);
	const auto &vSwitchers = pThis->Switchers();
	const int Team = pThis->Team();
	return Number < vSwitchers.size() && Team != pThis->TeamsCore()->TeamSuper() &&
	       Team >= 0 && Team < NUM_DDRACE_TEAMS && vSwitchers[Number].m_aStatus[Team];
}

namespace
{
	// 先后顺序沿用原本的游戏层与前景层联合判定，每格最多涉及两类效果。
	enum class ETileEffect : unsigned char
	{
		FREEZE,
		DEEP_FREEZE,
		LIVE_FREEZE,
		ENDLESS_HOOK,
		HIT_DISABLED,
		COLLISION_DISABLED,
		HOOK_HIT_DISABLED,
		ENDLESS_JUMP,
		WALL_JUMP,
		JETPACK,
		SOLO,
		REFILL_JUMPS,
		TELE_GUN,
		TELE_GRENADE,
		TELE_LASER,
		NONE,
	};

	struct STileEffect
	{
		ETileEffect m_Type = ETileEffect::NONE;
		bool m_Set = false;
		bool m_Clear = false;

		// 同一格两层同时要求开和关时，保留原来根据进入前状态选择分支的行为。
		bool Next(bool Value) const { return Value ? !m_Clear : m_Set; }
	};

	constexpr auto s_aTileEffects = [] {
		std::array<STileEffect, 256> aEffects{};
		const auto Pair = [&](ETileEffect Type, int Set, int Clear) {
			aEffects[Set] = {Type, true, false};
			aEffects[Clear] = {Type, false, true};
		};
		Pair(ETileEffect::FREEZE, TILE_FREEZE, TILE_UNFREEZE);
		Pair(ETileEffect::DEEP_FREEZE, TILE_DFREEZE, TILE_DUNFREEZE);
		Pair(ETileEffect::LIVE_FREEZE, TILE_LFREEZE, TILE_LUNFREEZE);
		Pair(ETileEffect::ENDLESS_HOOK, TILE_EHOOK_ENABLE, TILE_EHOOK_DISABLE);
		Pair(ETileEffect::HIT_DISABLED, TILE_HIT_DISABLE, TILE_HIT_ENABLE);
		Pair(ETileEffect::COLLISION_DISABLED, TILE_NPC_DISABLE, TILE_NPC_ENABLE);
		Pair(ETileEffect::HOOK_HIT_DISABLED, TILE_NPH_DISABLE, TILE_NPH_ENABLE);
		Pair(ETileEffect::ENDLESS_JUMP, TILE_UNLIMITED_JUMPS_ENABLE, TILE_UNLIMITED_JUMPS_DISABLE);
		aEffects[TILE_WALLJUMP] = {ETileEffect::WALL_JUMP, true, false};
		Pair(ETileEffect::JETPACK, TILE_JETPACK_ENABLE, TILE_JETPACK_DISABLE);
		Pair(ETileEffect::SOLO, TILE_SOLO_ENABLE, TILE_SOLO_DISABLE);
		aEffects[TILE_REFILL_JUMPS] = {ETileEffect::REFILL_JUMPS, true, false};
		Pair(ETileEffect::TELE_GUN, TILE_TELE_GUN_ENABLE, TILE_TELE_GUN_DISABLE);
		Pair(ETileEffect::TELE_GRENADE, TILE_TELE_GRENADE_ENABLE, TILE_TELE_GRENADE_DISABLE);
		Pair(ETileEffect::TELE_LASER, TILE_TELE_LASER_ENABLE, TILE_TELE_LASER_DISABLE);
		return aEffects;
	}();
}

void CCharacter::HandleStateTiles(unsigned char Game, unsigned char Front)
{
	auto First = s_aTileEffects[Game];
	auto Second = s_aTileEffects[Front];
	if(First.m_Type > Second.m_Type)
		std::swap(First, Second);
	else if(First.m_Type == Second.m_Type)
	{
		First.m_Set |= Second.m_Set;
		First.m_Clear |= Second.m_Clear;
		Second = {};
	}
	if(First.m_Type != ETileEffect::REFILL_JUMPS && Second.m_Type != ETileEffect::REFILL_JUMPS)
		m_LastRefillJumps = false;

	const bool Protected = m_Core.m_Super || m_Core.m_Invincible;
	for(const STileEffect Effect : {First, Second})
	{
		switch(Effect.m_Type)
		{
		case ETileEffect::NONE: return;
		case ETileEffect::FREEZE:
			if(!m_Core.m_DeepFrozen)
			{
				if(Effect.m_Set && !Protected)
					Freeze();
				else if(Effect.m_Clear)
					Unfreeze();
			}
			break;
		case ETileEffect::DEEP_FREEZE:
			if(!Protected)
				m_Core.m_DeepFrozen = Effect.Next(m_Core.m_DeepFrozen);
			break;
		case ETileEffect::LIVE_FREEZE:
			if(!Protected)
				m_Core.m_LiveFrozen = Effect.m_Set;
			break;
		case ETileEffect::ENDLESS_HOOK:
			m_Core.m_EndlessHook = Effect.Next(m_Core.m_EndlessHook);
			break;
		case ETileEffect::HIT_DISABLED:
		{
			const bool Disabled = m_Core.m_HammerHitDisabled && m_Core.m_ShotgunHitDisabled && m_Core.m_GrenadeHitDisabled && m_Core.m_LaserHitDisabled;
			const bool Next = Effect.Next(Disabled);
			m_Core.m_HammerHitDisabled = m_Core.m_ShotgunHitDisabled = m_Core.m_GrenadeHitDisabled = m_Core.m_LaserHitDisabled = Next;
			break;
		}
		case ETileEffect::COLLISION_DISABLED:
			m_Core.m_CollisionDisabled = Effect.Next(m_Core.m_CollisionDisabled);
			break;
		case ETileEffect::HOOK_HIT_DISABLED:
			m_Core.m_HookHitDisabled = Effect.Next(m_Core.m_HookHitDisabled);
			break;
		case ETileEffect::ENDLESS_JUMP:
			m_Core.m_EndlessJump = Effect.Next(m_Core.m_EndlessJump);
			break;
		case ETileEffect::WALL_JUMP:
			if(m_Core.m_Vel.y > 0 && m_Core.m_Colliding && m_Core.m_LeftWall)
			{
				m_Core.m_LeftWall = false;
				m_Core.m_JumpedTotal = m_Core.m_Jumps >= 2 ? m_Core.m_Jumps - 2 : 0;
				m_Core.m_Jumped = 1;
			}
			break;
		case ETileEffect::JETPACK:
			m_Core.m_Jetpack = Effect.Next(m_Core.m_Jetpack);
			break;
		case ETileEffect::SOLO:
		{
			const bool Solo = TeamsCore()->GetSolo(GetCid());
			if(Effect.Next(Solo) != Solo)
				SetSolo(!Solo);
			break;
		}
		case ETileEffect::REFILL_JUMPS:
			if(!m_LastRefillJumps)
				m_Core.m_JumpedTotal = m_Core.m_Jumped = 0;
			m_LastRefillJumps = true;
			break;
		case ETileEffect::TELE_GUN:
			m_Core.m_HasTelegunGun = Effect.Next(m_Core.m_HasTelegunGun);
			break;
		case ETileEffect::TELE_GRENADE:
			m_Core.m_HasTelegunGrenade = Effect.Next(m_Core.m_HasTelegunGrenade);
			break;
		case ETileEffect::TELE_LASER:
			m_Core.m_HasTelegunLaser = Effect.Next(m_Core.m_HasTelegunLaser);
			break;
		}
	}
}

void CCharacter::HandleSwitchTile(const SCharacterTileContact &Contact)
{
	const int Type = Contact.m_SwitchType;
	const int Number = Contact.m_SwitchNumber;
	const int Delay = Contact.m_SwitchDelay;
	switch(Type)
	{
	case TILE_SWITCHOPEN:
	case TILE_SWITCHCLOSE:
	case TILE_SWITCHTIMEDOPEN:
	case TILE_SWITCHTIMEDCLOSE:
		if(Number > 0 && Team() != TeamsCore()->TeamSuper())
			(void)GameWorld()->TrySetSwitchState(Number, Team(), Type, Delay);
		break;
	case TILE_FREEZE:
	case TILE_DFREEZE:
	case TILE_DUNFREEZE:
	case TILE_LFREEZE:
	case TILE_LUNFREEZE:
		// 零号冻结格无条件生效，普通门的零号开关仍要读取队伍状态。
		if(m_Core.m_Invincible || (Number == 0 ? Team() == TeamsCore()->TeamSuper() : !IsSwitchActiveCb(Contact.m_SwitchNumber, this)))
			break;
		if(Type == TILE_FREEZE)
			Freeze(Delay);
		else if(Type == TILE_DFREEZE || Type == TILE_DUNFREEZE)
			m_Core.m_DeepFrozen = Type == TILE_DFREEZE;
		else
			m_Core.m_LiveFrozen = Type == TILE_LFREEZE;
		break;
	case TILE_HIT_ENABLE:
	case TILE_HIT_DISABLE:
		switch(Delay)
		{
		case WEAPON_HAMMER: m_Core.m_HammerHitDisabled = Type == TILE_HIT_DISABLE; break;
		case WEAPON_SHOTGUN: m_Core.m_ShotgunHitDisabled = Type == TILE_HIT_DISABLE; break;
		case WEAPON_GRENADE: m_Core.m_GrenadeHitDisabled = Type == TILE_HIT_DISABLE; break;
		case WEAPON_LASER: m_Core.m_LaserHitDisabled = Type == TILE_HIT_DISABLE; break;
		}
		break;
	case TILE_JUMP:
		m_Core.m_Jumps = Delay == 255 ? -1 : Delay;
		break;
	}
}

void CCharacter::HandleTiles(const SCharacterTileContact &Contact)
{
	m_TileIndex = Contact.m_Game;
	m_TileFIndex = Contact.m_Front;
	m_MoveRestrictions = Contact.m_MoveRestrictions;
	if(!GameWorld()->m_WorldConfig.m_PredictTiles)
		return;
	if(Contact.m_Index < 0)
	{
		m_LastRefillJumps = false;
		return;
	}

	if(Contact.m_TeleType == TILE_TELECHECK && Contact.m_TeleNumber)
		m_TeleCheckpoint = Contact.m_TeleNumber;
	HandleStateTiles(Contact.m_Game, Contact.m_Front);
	if(m_Core.m_Vel.y > 0 && (m_MoveRestrictions & CANTMOVE_DOWN))
	{
		m_Core.m_Jumped = 0;
		m_Core.m_JumpedTotal = 0;
	}
	m_Core.m_Vel = ClampVel(m_MoveRestrictions, m_Core.m_Vel);
	if(Contact.m_SwitchType)
		HandleSwitchTile(Contact);
	if(Contact.m_TeleType && GameWorld()->m_WorldConfig.m_PredictTeleport)
		HandleTeleport(Contact.m_TeleType, Contact.m_TeleNumber);
}

void CCharacter::ApplyTeleport(vec2 Pos, bool ResetVelocity, bool ReleaseHookedPlayers, bool LoseWeapons)
{
	m_Core.m_Pos = Pos;
	if(ResetVelocity)
		m_Core.m_Vel = vec2(0, 0);
	if(!g_Config.m_SvTeleportHoldHook)
	{
		ResetHook();
		if(ReleaseHookedPlayers)
			GameWorld()->ReleaseHooked(GetCid());
	}
	if(LoseWeapons)
		ResetPickups();
}

void CCharacter::TeleportToCheckpoint(bool ResetVelocity, bool ReleaseHookedPlayers)
{
	const auto *pvOuts = Collision()->FindTeleCheckpointOuts(m_TeleCheckpoint);
	if(!pvOuts)
		return;
	const int TeleOut = GameWorld()->m_Core.RandomOr0((int)pvOuts->size());
	ApplyTeleport((*pvOuts)[TeleOut], ResetVelocity, ReleaseHookedPlayers, false);
}

void CCharacter::HandleTeleport(int Type, int Number)
{
	if(m_Core.m_Super || m_Core.m_Invincible)
		return;
	if(Type == TILE_TELECHECKINEVIL || Type == TILE_TELECHECKIN)
	{
		const bool Evil = Type == TILE_TELECHECKINEVIL;
		TeleportToCheckpoint(Evil, Evil);
		return;
	}
	if(Number <= 0 || (Type != TILE_TELEIN && Type != TILE_TELEINEVIL))
		return;
	const bool OldTeleport = g_Config.m_SvOldTeleportHook || g_Config.m_SvOldTeleportWeapons;
	if(OldTeleport && Type == TILE_TELEIN)
		return;
	const auto &vOuts = Collision()->TeleOuts(Number - 1);
	if(vOuts.empty())
		return;
	const int TeleOut = GameWorld()->m_Core.RandomOr0((int)vOuts.size());
	const bool ResetState = Type == TILE_TELEINEVIL && !OldTeleport;
	ApplyTeleport(vOuts[TeleOut], ResetState, ResetState, !OldTeleport && g_Config.m_SvTeleportLoseWeapons);
}

void CCharacter::HandleTuneLayer()
{
	int Zone = 0;
	if(GameWorld()->m_WorldConfig.m_UseTuneZones)
	{
		Zone = Collision()->TuneZoneAt(m_Pos);
		if(Zone == 0)
			Zone = Collision()->GetQmAxiomQuadTuneZone(m_Pos);
	}
	SetTuneZone(Zone);
	m_Core.m_Tuning = *GetTuning(GetOverriddenTuneZone());
}

CCharacter::SPreTickContact CCharacter::DDRaceTick()
{
	mem_copy(&m_Input, &m_SavedInput, sizeof(m_Input));
	if(m_Core.m_LiveFrozen && !m_CanMoveInFreeze && !m_Core.m_Super && !m_Core.m_Invincible)
	{
		m_Input.m_Direction = 0;
		m_Input.m_Jump = 0;
		//Hook and weapons are possible in live freeze
	}
	if(m_FreezeTime > 0)
	{
		m_FreezeTime--;
		if(!m_CanMoveInFreeze)
		{
			m_Input.m_Direction = 0;
			m_Input.m_Jump = 0;
			m_Input.m_Hook = 0;
		}
		if(m_FreezeTime == 1)
			Unfreeze();
		else if(m_FreezeTime == 0)
		{
			// 已过期的快照仍限输入一拍，扣到零后不能继续显示旧倒计时或多触发一次解冻。
			m_Core.m_FreezeEnd = m_Core.m_DeepFrozen ? -1 : 0;
		}

		m_AliveAccumulation = std::min(m_AliveAccumulation - 1, 0);
		m_AliveAccumulation = std::max(m_AliveAccumulation, -g_Config.m_QmUnfreezeLagDelayTicks);
	}
	else
	{
		m_AliveAccumulation = std::max(m_AliveAccumulation, 1);
		m_AliveAccumulation = std::min(m_AliveAccumulation + 1, g_Config.m_QmUnfreezeLagDelayTicks);
	}

	HandleTuneLayer();

	// 中心判定包含开关和动态区域，四角仍只检查原有的死亡格。
	SPreTickContact Pre;
	Pre.m_Center = Collision()->GetPureMapIndex(m_Pos);
	m_Core.m_IsInFreeze = Collision()->HasPenaltyAt(Pre.m_Center, m_Pos);
	if(m_Core.m_IsInFreeze && IsGrounded())
	{
		m_FreezeAccumulation = std::min(m_FreezeAccumulation + 1, g_Config.m_QmUnfreezeLagDelayTicks);
	}
	else
	{
		m_FreezeAccumulation = static_cast<int>(std::min<int64_t>(m_FreezeAccumulation, m_FreezeTime));
	}
	if(!m_Core.m_IsInFreeze)
	{
		const float Offset = GetProximityRadius() / 3.0f;
		Pre.m_CornersRead = true;
		Pre.m_CornerDeath = Collision()->HasDeathAtCorners(m_Pos, vec2(Offset, -Offset));
		m_Core.m_IsInFreeze = Pre.m_CornerDeath;
	}
	return Pre;
}

void CCharacter::DDRacePostCoreTick(const SPreTickContact &Pre)
{
	if(!GameWorld()->m_WorldConfig.m_PredictDDRace)
		return;

	if(m_Core.m_EndlessHook)
		m_Core.m_HookTick = 0;

	m_FrozenLastTick = false;

	if(m_Core.m_DeepFrozen && !m_Core.m_Super && !m_Core.m_Invincible)
		Freeze();

	// following jump rules can be overridden by tiles, like Refill Jumps, Stopper and Wall Jump
	if(m_Core.m_Jumps == -1)
	{
		// The player has only one ground jump, so their feet are always dark
		m_Core.m_Jumped |= 2;
	}
	else if(m_Core.m_Jumps == 0)
	{
		// The player has no jumps at all, so their feet are always dark
		m_Core.m_Jumped |= 2;
	}
	else if(m_Core.m_Jumps == 1 && m_Core.m_Jumped > 0)
	{
		// If the player has only one jump, each jump is the last one
		m_Core.m_Jumped |= 2;
	}
	else if(m_Core.m_JumpedTotal < m_Core.m_Jumps - 1 && m_Core.m_Jumped > 1)
	{
		// The player has not yet used up all their jumps, so their feet remain light
		m_Core.m_Jumped = 1;
	}

	if((m_Core.m_Super || m_Core.m_EndlessJump) && m_Core.m_Jumped > 1)
	{
		// Super players and players with infinite jumps always have light feet
		m_Core.m_Jumped = 1;
	}

	CCollision::CMapIndexScan Scan(*Collision(), m_PrevPos, m_Pos);
	const int CurrentIndex = Scan.DestinationIndex();
	PredictDeath(Pre);
	if(m_PredictedDead)
		return;
	HandleSkippableTiles(CurrentIndex);

	int Index;
	if(!Scan.NextAcceptedIndex(Index))
		Index = CurrentIndex;
	const bool PredictTiles = GameWorld()->m_WorldConfig.m_PredictTiles;
	if(!PredictTiles)
	{
		// 关闭图块预测时只发布最后一格及移动限制，不执行中间格的效果。
		int Next;
		while(Scan.NextAcceptedIndex(Next))
			Index = Next;
	}

	// 同步步进中，首格处理前还没有任何开关写入。单向门必须与物理核心的舍入中心相同。
	// 传送或忍者位移后重新取样，拆开的 PreTick 阶段也不传递这份状态。
	if(Pre.m_MoveRestrictions >= 0 && m_Core.m_Pos == m_Pos && (Index < 0 || Index == Pre.m_Center))
	{
		HandleTiles(Collision()->CharacterTile(Index, Pre.m_MoveRestrictions, PredictTiles));
		if(!PredictTiles || !Scan.NextAcceptedIndex(Index))
			return;
	}

	// 越格时只取一次四周几何，沿途开关即时生效，传送也不改变尚未处理的路径。
	const CCollision::CCharacterTileProbe Probe(*Collision(), m_Pos);
	do
	{
		HandleTiles(Probe.Sample(Index, IsSwitchActiveCb, this, PredictTiles));
	} while(PredictTiles && Scan.NextAcceptedIndex(Index));
}

bool CCharacter::Freeze(int Seconds)
{
	if(m_PredictedDead || !GameWorld()->m_WorldConfig.m_PredictFreeze)
		return false;
	const int64_t FreezeTicks = static_cast<int64_t>(Seconds) * GameWorld()->GameTickSpeed();
	if(Seconds <= 0 || m_Core.m_Super || m_Core.m_Invincible || m_FreezeTime > FreezeTicks)
		return false;
	// DDRace 的一秒冷却只限制续冻。新开局、锤醒后同一拍再入冻都按服务端的首冻处理。
	const bool FirstFreeze = GameWorld()->m_WorldConfig.m_PredictDDRace && GameWorld()->GameTick() >= MIN_TICK && m_FreezeTime == 0;
	if(!FirstFreeze && m_Core.m_FreezeStart >= static_cast<int64_t>(GameWorld()->GameTick()) - GameWorld()->GameTickSpeed())
		return false;
	// 核心结束 tick 保持原 int 字段，无法表示时不发布半份冻结状态。
	if(!m_Core.m_DeepFrozen && !QmTickShift::CanShift(GameWorld()->GameTick(), FreezeTicks))
		return false;
	m_Rescuer = -1;
	m_FreezeTime = FreezeTicks;
	m_Core.m_FreezeStart = GameWorld()->GameTick();
	m_Core.m_FreezeEnd = m_Core.m_DeepFrozen ? -1 : static_cast<int>(static_cast<int64_t>(GameWorld()->GameTick()) + FreezeTicks);
	return true;
}

bool CCharacter::Freeze()
{
	return Freeze(g_Config.m_SvFreezeDelay);
}

bool CCharacter::Unfreeze(int Rescuer)
{
	if(!m_PredictedDead && m_FreezeTime > 0)
	{
		if(m_Core.m_ActiveWeapon < 0 || m_Core.m_ActiveWeapon >= NUM_WEAPONS || !m_Core.m_aWeapons[m_Core.m_ActiveWeapon].m_Got)
			m_Core.m_ActiveWeapon = WEAPON_GUN;
		m_FreezeTime = 0;
		m_Core.m_FreezeStart = 0;
		m_Core.m_FreezeEnd = m_Core.m_DeepFrozen ? -1 : 0;
		m_Rescuer = Rescuer != GetCid() && Rescuer >= 0 && Rescuer < MAX_CLIENTS ? Rescuer : -1;
		ClearBlockedRescue();
		if(GameWorld()->m_WorldConfig.m_PredictDDRace)
			m_FrozenLastTick = true;
		return true;
	}
	return false;
}

void CCharacter::GiveWeapon(int Weapon, bool Remove)
{
	if(Weapon == WEAPON_NINJA)
	{
		if(Remove)
			RemoveNinja();
		else
			GiveNinja();
		return;
	}

	if(Remove)
	{
		if(GetActiveWeapon() == Weapon)
			SetActiveWeapon(WEAPON_GUN);
	}
	else
	{
		m_Core.m_aWeapons[Weapon].m_Ammo = -1;
	}

	m_Core.m_aWeapons[Weapon].m_Got = !Remove;
}

void CCharacter::GiveAllWeapons()
{
	for(int i = WEAPON_GUN; i < NUM_WEAPONS - 1; i++)
	{
		GiveWeapon(i);
	}
}

void CCharacter::ResetPickups()
{
	for(int Weapon = WEAPON_SHOTGUN; Weapon < NUM_WEAPONS - 1; Weapon++)
	{
		m_Core.m_aWeapons[Weapon].m_Got = false;
		if(m_Core.m_ActiveWeapon == Weapon)
			m_Core.m_ActiveWeapon = WEAPON_GUN;
	}
}

void CCharacter::ResetVelocity()
{
	m_Core.m_Vel = vec2(0, 0);
}

// The method is needed only to reproduce 'shotgun bug' ddnet#5258
// Use SetVelocity() instead.
void CCharacter::SetVelocity(const vec2 NewVelocity)
{
	m_Core.m_Vel = ClampVel(m_MoveRestrictions, NewVelocity);
}

void CCharacter::SetRawVelocity(const vec2 NewVelocity)
{
	m_Core.m_Vel = NewVelocity;
}

void CCharacter::AddVelocity(const vec2 Addition)
{
	SetVelocity(m_Core.m_Vel + Addition);
}

void CCharacter::ApplyMoveRestrictions()
{
	m_Core.m_Vel = ClampVel(m_MoveRestrictions, m_Core.m_Vel);
}

bool CCharacter::ShiftTickBase(int64_t TickDelta, QmTickShift::EMode Mode)
{
	return QmTickShift::TryShiftFields(TickDelta, Mode, {&m_AttackTick, m_LastDamageTick >= 0 ? &m_LastDamageTick : nullptr, &m_LastWeaponSwitchTick, &m_LastTuneZoneTick, m_Core.m_aWeapons[WEAPON_NINJA].m_Got ? &m_Core.m_Ninja.m_ActivationTick : nullptr, m_Core.m_FreezeStart > 0 ? &m_Core.m_FreezeStart : nullptr, m_Core.m_FreezeEnd > 0 ? &m_Core.m_FreezeEnd : nullptr});
}

CTeamsCore *CCharacter::TeamsCore()
{
	return GameWorld()->Teams();
}

CCharacter::CCharacter(CGameWorld *pGameWorld, int Id, CNetObj_Character *pChar, CNetObj_DDNetCharacter *pExtended) :
	CEntity(pGameWorld, ENTITY_TYPE, vec2(0, 0), CCharacterCore::PhysicalSize())
{
	m_Id = Id;
	m_IsLocal = false;

	m_LastWeapon = WEAPON_HAMMER;
	m_LastSnapWeapon = -1;
	m_QueuedWeapon = -1;
	m_LastRefillJumps = false;
	m_PrevPrevPos = m_PrevPos = m_Pos = vec2(pChar->m_X, pChar->m_Y);
	m_Core.Reset();
	m_Core.Init(&GameWorld()->m_Core, GameWorld()->Collision(), GameWorld()->Teams());
	m_Core.m_Id = Id;
	m_Core.BindAntiPingInterference<&CCharacter::OnCoreInterference>(*this);
	m_Core.m_ActiveWeapon = -1; // set by the first Read below
	mem_zero(&m_Core.m_Ninja, sizeof(m_Core.m_Ninja));
	m_Core.m_LeftWall = true;
	m_ReloadTimer = 0;
	m_LastDamageTick = -1;
	m_LastDamageFrom = -1;
	m_LastDamageWeapon = -1;
	m_NinjaHitClients.reset();
	m_LastRefillJumps = false;
	m_TeleCheckpoint = 0;
	m_StrongWeakId = 0;
	m_TuneZone = 0;
	m_TuneZoneOverride = TuneZone::OVERRIDE_NONE;

	mem_zero(&m_Input, sizeof(m_Input));
	// never initialize both to zero
	m_Input.m_TargetX = 0;
	m_Input.m_TargetY = -1;

	m_LatestPrevInput = m_LatestInput = m_PrevInput = m_SavedInput = m_Input;

	ResetPrediction();
	Read(pChar, pExtended, false);
}

void CCharacter::AntiPingInterference(int ClientId)
{
	// 武器命中已经完成判定，锤醒时也要登记。
	GameWorld()->ObserveInteraction(GetCid(), ClientId);
	UpdateAntiPingInterference(ClientId, false);
}

void CCharacter::OnCoreInterference(int ClientId, bool DisallowReset)
{
	// 推挤已经施加了冲量，逐次登记。飞钩的中间候选只保留原有的 AntiPing 通知顺序。
	if(DisallowReset)
		GameWorld()->ObserveInteraction(GetCid(), ClientId);
	if(!m_FreezeTime)
		UpdateAntiPingInterference(ClientId, DisallowReset);
}

void CCharacter::UpdateAntiPingInterference(int ClientId, bool DisallowReset)
{
	// 尚未出现、已移除或只为回滚保留的角色都不参与干扰传播。
	CCharacter *pInterferingChar = GameWorld()->GetAliveCharacterById(ClientId);
	if(pInterferingChar == nullptr)
		return;

	bool AllowEnablePrediction = m_IsLocal || m_Interfering;
	if(!AllowEnablePrediction && !DisallowReset)
	{
		// 非预测玩家与目标交互时关闭 antiping（此处不含玩家弹跳）
		if(!pInterferingChar->m_FreezeTime || g_Config.m_ClAntiPingPlayers != 3)
		{
			pInterferingChar->m_Interfering = false;
		}
	}
	else if(AllowEnablePrediction)
	{
		pInterferingChar->m_Interfering = true;
	}
}

void CCharacter::ResetPrediction()
{
	m_QmAxiomHookQuad = -1;
	m_LastQmAxiomRefillJumps = false;
	SetSolo(false);
	SetSuper(false);
	m_Core.m_EndlessHook = false;
	m_Core.m_HammerHitDisabled = false;
	m_Core.m_ShotgunHitDisabled = false;
	m_Core.m_GrenadeHitDisabled = false;
	m_Core.m_LaserHitDisabled = false;
	m_Core.m_EndlessJump = false;
	m_Core.m_Jetpack = false;
	m_NinjaJetpack = false;
	m_Core.m_Jumps = 2;
	m_Core.m_HookHitDisabled = false;
	m_Core.m_CollisionDisabled = false;
	m_NumInputs = 0;
	m_Rescuer = -1;
	m_FreezeTime = 0;
	// 死亡消息可以早于下一份角色快照，旧的冻结倒计时和反卡累计不能进入下一条命。
	m_FreezeAccumulation = 0;
	m_AliveAccumulation = 0;
	m_CanMoveInFreeze = false;
	m_Core.m_FreezeStart = 0;
	m_Core.m_FreezeEnd = 0;
	m_Core.m_IsInFreeze = false;
	m_Core.m_DeepFrozen = false;
	m_Core.m_LiveFrozen = false;
	m_FrozenLastTick = false;
	for(int w = 0; w < NUM_WEAPONS; w++)
	{
		SetWeaponGot(w, false);
		SetWeaponAmmo(w, -1);
	}
	if(m_Core.HookedPlayer() >= 0)
	{
		m_Core.SetHookedPlayer(-1);
		m_Core.m_HookState = HOOK_IDLE;
	}
	m_LastWeaponSwitchTick = 0;
	m_LastTuneZoneTick = 0;
	m_Interfering = false;
	m_LastDamageTick = -1;
	m_LastDamageFrom = -1;
	m_LastDamageWeapon = -1;
}

void CCharacter::Read(CNetObj_Character *pChar, CNetObj_DDNetCharacter *pExtended, bool IsLocal)
{
	// 预测世界未必带碰撞对象（只做几何推演的单测世界就是这样），传指针让作用域
	// 自己判空；这里写 *Collision() 会把空指针绑成引用（UBSan: reference binding
	// to null pointer of type 'CCollision'）。
	CQmAxiomQuadTimeScope QuadTime(Collision(), GameWorld()->GameTick(), GameWorld()->GameTickSpeed());
	// 服务端快照替换钩子位置；世界复制则保留各自的局部锚点。
	m_QmAxiomHookQuad = -1;
	m_Rescuer = -1;
	if(m_PredictedDead)
		SetPredictedDead(false);
	m_PracticeMode = pExtended && (pExtended->m_Flags & CHARACTERFLAG_PRACTICE_MODE);
	m_Core.Read((const CNetObj_CharacterCore *)pChar);
	CCollision *const pCollision = Collision();
	if(m_Core.m_HookState == HOOK_GRABBED && m_Core.HookedPlayer() == -1 && pCollision != nullptr)
		pCollision->FindQmAxiomHookAnchor(m_Core.m_HookPos, &m_QmAxiomHookQuad, &m_QmAxiomHookLocalPos);
	m_IsLocal = IsLocal;

	if(pExtended)
	{
		SetSolo(pExtended->m_Flags & CHARACTERFLAG_SOLO);
		SetSuper(pExtended->m_Flags & CHARACTERFLAG_SUPER);

		m_TeleCheckpoint = std::clamp<int>(pExtended->m_TeleCheckpoint, 0, 255);
		m_StrongWeakId = pExtended->m_StrongWeakId;
		m_TuneZoneOverride = pExtended->m_TuneZoneOverride;

		const bool Ninja = (pExtended->m_Flags & CHARACTERFLAG_WEAPON_NINJA) != 0;
		if(Ninja && m_Core.m_ActiveWeapon != WEAPON_NINJA)
			GiveNinja();
		else if(!Ninja && m_Core.m_ActiveWeapon == WEAPON_NINJA)
			RemoveNinja();

		if(GameWorld()->m_WorldConfig.m_PredictFreeze && pExtended->m_FreezeEnd != 0)
		{
			if(pExtended->m_FreezeEnd > 0)
			{
				if(m_FreezeTime == 0)
					Freeze();
				m_FreezeTime = std::max<int64_t>(1, static_cast<int64_t>(pExtended->m_FreezeEnd) - GameWorld()->GameTick());
			}
			else if(pExtended->m_FreezeEnd == -1)
			{
				m_Core.m_DeepFrozen = true;
			}
		}
		else
		{
			Unfreeze();
		}

		// 等待服务器告知冻结状态而非用预测的 Freeze()，因为后者可能误判导致 antiping 抖动
		if(pExtended->m_FreezeEnd != 0 && g_Config.m_ClAntiPingPlayers == 3)
		{
			// 若开启，冻结玩家始终预测以便救援
			m_Interfering = true;
		}

		m_Core.ReadDDNet(pExtended);

		if(!GameWorld()->m_WorldConfig.m_PredictFreeze)
		{
			Unfreeze();
		}
	}
	else
	{
		// ddnetcharacter is not available, try to get some info from the tunings and the character netobject instead.

		// remove weapons that are unavailable. if the current weapon is ninja just set ammo to zero in case the player is frozen
		if(m_Core.m_ActiveWeapon >= 0 && pChar->m_Weapon != m_Core.m_ActiveWeapon)
		{
			if(pChar->m_Weapon == WEAPON_NINJA)
			{
				m_Core.m_aWeapons[m_Core.m_ActiveWeapon].m_Ammo = 0;
			}
			else
			{
				if(m_Core.m_ActiveWeapon == WEAPON_NINJA)
				{
					SetNinjaActivationDir(vec2(0, 0));
					SetNinjaActivationTick(-500);
					SetNinjaCurrentMoveTime(0);
				}
				if(pChar->m_Weapon == m_LastSnapWeapon)
					m_Core.m_aWeapons[m_Core.m_ActiveWeapon].m_Got = false;
			}
		}
		// add weapon
		if(pChar->m_Weapon >= 0 && pChar->m_Weapon != WEAPON_NINJA)
		{
			m_Core.m_aWeapons[pChar->m_Weapon].m_Got = true;
		}

		// without ddnetcharacter we don't know if we have jetpack, so try to predict jetpack if strength isn't 0, on vanilla it's always 0
		if(GameWorld()->m_WorldConfig.m_PredictWeapons && GetTuning(GetOverriddenTuneZone())->m_JetpackStrength != 0)
		{
			m_Core.m_Jetpack = true;
			m_Core.m_aWeapons[WEAPON_GUN].m_Got = true;
			m_Core.m_aWeapons[WEAPON_GUN].m_Ammo = -1;
			m_NinjaJetpack = pChar->m_Weapon == WEAPON_NINJA;
		}
		else if(pChar->m_Weapon != WEAPON_NINJA)
		{
			m_Core.m_Jetpack = false;
		}

		// number of jumps
		if(GameWorld()->m_WorldConfig.m_PredictTiles)
		{
			if(pChar->m_Jumped & 2)
			{
				m_Core.m_EndlessJump = false;
				if(m_Core.m_Jumps > m_Core.m_JumpedTotal && m_Core.m_JumpedTotal > 0 && m_Core.m_Jumps > 2)
					m_Core.m_Jumps = m_Core.m_JumpedTotal + 1;
			}
			else if(m_Core.m_Jumps < 2)
			{
				m_Core.m_Jumps = m_Core.m_JumpedTotal + 2;
			}
			if(GetTuning(GetOverriddenTuneZone())->m_AirJumpImpulse == 0)
			{
				m_Core.m_Jumps = 0;
				m_Core.m_Jumped = 3;
			}
		}

		// set player collision
		SetSolo(!GetTuning(GetOverriddenTuneZone())->m_PlayerCollision && !GetTuning(GetOverriddenTuneZone())->m_PlayerHooking);
		m_Core.m_CollisionDisabled = !GetTuning(GetOverriddenTuneZone())->m_PlayerCollision;
		m_Core.m_HookHitDisabled = !GetTuning(GetOverriddenTuneZone())->m_PlayerHooking;

		if(m_Core.m_HookTick != 0)
			m_Core.m_EndlessHook = false;

		// detect unfreeze (in case the player was frozen in the tile prediction and not correctly unfrozen)
		if(pChar->m_Emote != EMOTE_PAIN && pChar->m_Emote != EMOTE_NORMAL)
			m_Core.m_DeepFrozen = false;
		if(pChar->m_Weapon != WEAPON_NINJA || pChar->m_AttackTick > m_Core.m_FreezeStart || absolute(pChar->m_VelX) == 256 * 10 || !GameWorld()->m_WorldConfig.m_PredictFreeze)
		{
			m_Core.m_DeepFrozen = false;
			Unfreeze();
		}

		m_TuneZoneOverride = TuneZone::OVERRIDE_NONE;
	}

	vec2 PosBefore = m_Pos;
	m_Pos = m_Core.m_Pos;

	if(distance(PosBefore, m_Pos) > 2.f) // misprediction, don't use prevpos
		m_PrevPos = m_Pos;

	if(distance(m_PrevPos, m_Pos) > 10.f * 32.f) // reset prevpos if the distance is high
		m_PrevPos = m_Pos;

	if(pChar->m_Jumped & 2)
		m_Core.m_JumpedTotal = m_Core.m_Jumps;
	m_AttackTick = pChar->m_AttackTick;
	m_LastSnapWeapon = pChar->m_Weapon;

	SetTuneZone(GameWorld()->m_WorldConfig.m_UseTuneZones ? Collision()->TuneZoneAt(m_Pos) : 0);

	// set the current weapon
	if(pChar->m_Weapon != WEAPON_NINJA)
	{
		if(pChar->m_Weapon >= 0)
			m_Core.m_aWeapons[pChar->m_Weapon].m_Ammo = (GameWorld()->m_WorldConfig.m_InfiniteAmmo || pChar->m_Weapon == WEAPON_HAMMER) ? -1 : pChar->m_AmmoCount;

		if(pChar->m_Weapon != m_Core.m_ActiveWeapon)
			SetActiveWeapon(pChar->m_Weapon);
	}
	else if(m_Core.m_ActiveWeapon < 0)
	{
		SetActiveWeapon(pChar->m_Weapon);
	}

	// 非本地玩家保留方向、钩子和跳跃按住状态，避免下一帧误触发额外跳跃。
	if(!IsLocal)
	{
		mem_zero(&m_Input, sizeof(m_Input));
		mem_zero(&m_SavedInput, sizeof(m_SavedInput));
		m_Input.m_Direction = m_SavedInput.m_Direction = m_Core.m_Direction;
		m_Input.m_Hook = m_SavedInput.m_Hook = (m_Core.m_HookState != HOOK_IDLE);
		m_Input.m_Jump = m_SavedInput.m_Jump = (m_Core.m_Jumped & 1) != 0;

		if(pExtended && pExtended->m_TargetX != 0 && pExtended->m_TargetY != 0)
		{
			m_Input.m_TargetX = m_SavedInput.m_TargetX = pExtended->m_TargetX;
			m_Input.m_TargetY = m_SavedInput.m_TargetY = pExtended->m_TargetY;
		}
		else
		{
			m_Input.m_TargetX = m_SavedInput.m_TargetX = std::cos(pChar->m_Angle / 256.0f) * 256.0f;
			m_Input.m_TargetY = m_SavedInput.m_TargetY = std::sin(pChar->m_Angle / 256.0f) * 256.0f;
		}
	}

	// in most cases the reload timer can be determined from the last attack tick
	// (this is only needed for autofire weapons to prevent the predicted reload timer from desyncing)
	if(IsLocal && m_Core.m_ActiveWeapon != -1 && m_Core.m_ActiveWeapon != WEAPON_HAMMER && !m_Core.m_aWeapons[WEAPON_NINJA].m_Got)
	{
		if(static_cast<int64_t>(std::max(m_LastTuneZoneTick, m_LastWeaponSwitchTick)) + GameWorld()->GameTickSpeed() < GameWorld()->GameTick())
		{
			const int FireDelayTicks = GetTuning(GetOverriddenTuneZone())->GetWeaponFireDelay(m_Core.m_ActiveWeapon) * GameWorld()->GameTickSpeed();
			m_ReloadTimer = std::max<int64_t>(0, static_cast<int64_t>(m_AttackTick) + FireDelayTicks - GameWorld()->GameTick());
		}
	}
}

void CCharacter::SetCoreWorld(CGameWorld *pGameWorld)
{
	m_Core.SetCoreWorld(&pGameWorld->m_Core, pGameWorld->Collision(), pGameWorld->Teams());
	m_Core.BindAntiPingInterference<&CCharacter::OnCoreInterference>(*this);
}

bool CCharacter::Match(const CNetObj_Character &Data) const
{
	return distance(m_Core.m_Pos, vec2(Data.m_X, Data.m_Y)) <= 32.f;
}

void CCharacter::SetActiveWeapon(int ActiveWeapon)
{
	if(ActiveWeapon < WEAPON_HAMMER || ActiveWeapon >= NUM_WEAPONS)
	{
		m_Core.m_ActiveWeapon = -1;
	}
	else
	{
		m_Core.m_ActiveWeapon = ActiveWeapon;
	}
	m_LastWeaponSwitchTick = GameWorld()->GameTick();
}

void CCharacter::SetTuneZone(int Zone)
{
	if(Zone == m_TuneZone)
		return;
	m_TuneZone = Zone;
	m_LastTuneZoneTick = GameWorld()->GameTick();
}

int CCharacter::CurrentTuneZone()
{
	if(m_TuneZoneOverride != TuneZone::OVERRIDE_NONE)
		return m_TuneZoneOverride;
	return GameWorld()->m_WorldConfig.m_UseTuneZones ? Collision()->TuneZoneAt(m_Pos) : 0;
}

int CCharacter::GetOverriddenTuneZone() const
{
	return m_TuneZoneOverride == TuneZone::OVERRIDE_NONE ? m_TuneZone : m_TuneZoneOverride;
}

int CCharacter::GetPureTuneZone() const
{
	return m_TuneZone;
}

CCharacter::~CCharacter()
{
	if(GameWorld())
		GameWorld()->RemoveCharacter(this);
}

void CCharacter::UpdateQmAxiomHook()
{
	if(!Collision()->QmAxiomQuadCollisionEnabled() || m_Core.m_HookState != HOOK_GRABBED || m_Core.HookedPlayer() != -1)
		m_QmAxiomHookQuad = -1;
	else if(m_QmAxiomHookQuad >= 0)
	{
		if(!Collision()->GetQmAxiomHookAnchor(m_QmAxiomHookQuad, m_QmAxiomHookLocalPos, &m_Core.m_HookPos))
		{
			m_QmAxiomHookQuad = -1;
			m_Core.m_HookState = HOOK_RETRACTED;
			m_Core.m_HookPos = m_Core.m_Pos;
		}
	}
	else
		Collision()->FindQmAxiomHookAnchor(m_Core.m_HookPos, &m_QmAxiomHookQuad, &m_QmAxiomHookLocalPos);
}

void CCharacter::HandleQmAxiomQuads()
{
	if(!Collision()->QmAxiomQuadCollisionEnabled() || !GameWorld()->m_WorldConfig.m_PredictDDRace)
	{
		m_LastQmAxiomRefillJumps = false;
		return;
	}
	bool Refill = false;
	// 按组、图层和四边形顺序处理全部命中，后续解冻层可以覆盖冻结。
	Collision()->VisitQmAxiomQuadTiles(m_Pos, [this, &Refill](int Tile) {
		if(Tile == TILE_FREEZE && !m_Core.m_Super && !m_Core.m_Invincible && !m_Core.m_DeepFrozen)
			Freeze();
		else if(Tile == TILE_UNFREEZE && !m_Core.m_DeepFrozen)
			Unfreeze();
		else if(Tile == TILE_LFREEZE && !m_Core.m_Super && !m_Core.m_Invincible)
			m_Core.m_LiveFrozen = true;
		else if(Tile == TILE_LUNFREEZE)
			m_Core.m_LiveFrozen = false;
		else if(Tile == TILE_DFREEZE && !m_Core.m_Super && !m_Core.m_Invincible)
			m_Core.m_DeepFrozen = true;
		else if(Tile == TILE_DUNFREEZE)
			m_Core.m_DeepFrozen = false;
		else if(Tile == TILE_REFILL_JUMPS)
		{
			Refill = true;
			if(!m_LastQmAxiomRefillJumps)
				m_Core.m_JumpedTotal = m_Core.m_Jumped = 0;
		}
		else if(Tile == TILE_TELECHECKINEVIL && !m_Core.m_Super && !m_Core.m_Invincible)
		{
			TeleportToCheckpoint(true, true);
		}
		// QKill 与 QFinish 可供碰撞查询，死亡和过关仍由服务端确认。
	});
	m_LastQmAxiomRefillJumps = Refill;
}
