/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "projectile.h"

#include "character.h"

#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/client/components/qmclient/collision_position.h>
#include <game/client/projectile_data.h>
#include <game/collision.h>
#include <game/mapitems.h>

CProjectile::CProjectile(
	CGameWorld *pGameWorld,
	int Type,
	int Owner,
	vec2 Pos,
	vec2 Dir,
	int Span,
	bool Freeze,
	bool Explosive,
	int SoundImpact,
	int Layer,
	int Number) :
	CEntity(pGameWorld, ENTITY_TYPE)
{
	m_Type = Type;
	m_Pos = Pos;
	m_Direction = Dir;
	m_LifeSpan = Span;
	m_Owner = Owner;
	m_SoundImpact = SoundImpact;
	m_StartTick = GameWorld()->GameTick();
	m_Explosive = Explosive;

	m_Layer = Layer;
	m_Number = Number;
	m_Bouncing = 0;
	m_Freeze = Freeze;

	m_TuneZone = GameWorld()->m_WorldConfig.m_UseTuneZones ? Collision()->TuneZoneAt(m_Pos) : 0;

	GameWorld()->InsertEntity(this);
}

void CProjectile::Tick()
{
	CCharacter *const pOwnerChar = GameWorld()->GetAliveCharacterById(m_Owner);
	// 服务器会移除死亡者的普通子弹。仅缺席快照可能是视野裁剪，不能据此判死。
	// 榴弹是否随主人销毁取决于服务器配置，沿用收到的实弹。
	if(!pOwnerChar && m_Owner >= 0 && !m_InferredOwner && m_Type != WEAPON_GRENADE && GameWorld()->GetCharacterById(m_Owner))
	{
		MarkForDestroy();
		return;
	}

	// 一段轨迹的两个端点必须使用同一组调参，保留原来的浮点运算顺序。
	float Curvature = 0;
	float Speed = 0;
	CTuningParams *pTuning = GetTuning(m_TuneZone);

	switch(m_Type)
	{
	case WEAPON_GRENADE:
		Curvature = pTuning->m_GrenadeCurvature;
		Speed = pTuning->m_GrenadeSpeed;
		break;

	case WEAPON_SHOTGUN:
		Curvature = pTuning->m_ShotgunCurvature;
		Speed = pTuning->m_ShotgunSpeed;
		break;

	case WEAPON_GUN:
		Curvature = pTuning->m_GunCurvature;
		Speed = pTuning->m_GunSpeed;
		break;
	}

	const int64_t Ticks = static_cast<int64_t>(GameWorld()->GameTick()) - m_StartTick;
	const float TickSpeed = GameWorld()->GameTickSpeed();
	const vec2 PrevPos = CalcPos(m_Pos, m_Direction, Curvature, Speed, (Ticks - 1) / TickSpeed);
	const vec2 CurPos = CalcPos(m_Pos, m_Direction, Curvature, Speed, Ticks / TickSpeed);
	if(!QmCollision::CanQueryLine(PrevPos, CurPos))
	{
		MarkForDestroy();
		return;
	}
	vec2 ColPos;
	vec2 NewPos;
	int Collide = Collision()->IntersectLine(PrevPos, CurPos, &ColPos, &NewPos);

	// solo 模式下投射物不命中角色，先判断再检测，跳过无用的角色遍历。
	CCharacter *pTargetChr = nullptr;
	if(!GameWorld()->m_WorldConfig.m_IsSolo || (m_Type == WEAPON_SHOTGUN && GameWorld()->m_WorldConfig.m_IsDDRace))
		pTargetChr = GameWorld()->IntersectCharacter(PrevPos, ColPos, m_Freeze ? 1.0f : 6.0f, ColPos, pOwnerChar, m_Owner);

	if(m_LifeSpan > -1)
		m_LifeSpan--;

	// IntersectCharacter 已按同一发射者过滤队伍；查询完成后还没有任何角色状态变化。
	const bool Hit = pTargetChr && (pOwnerChar ? !pOwnerChar->GrenadeHitDisabled() : g_Config.m_SvHit || m_Owner == -1);
	const bool Clipped = !Hit && !Collide && GameLayerClipped(CurPos);
	if(Hit || Collide || Clipped)
	{
		if(m_Explosive && (!pTargetChr || (!m_Freeze || (m_Type == WEAPON_SHOTGUN && Collide))))
		{
			GameWorld()->CreateExplosion(ColPos, m_Owner, m_Type, m_Owner == -1, (!pTargetChr ? -1 : pTargetChr->Team()), CClientMask().set(), m_StartTick);
			if(GameWorld()->m_WorldConfig.m_IsDDRace && GameWorld()->m_WorldConfig.m_PredictDDRace)
			{
				// vanilla has different projectile physics
				GameWorld()->CreatePredictedSound(ColPos, m_SoundImpact, m_StartTick);
			}
		}
		else if(m_Freeze && GameWorld()->m_WorldConfig.m_PredictFreeze)
		{
			const bool Switched = m_Layer == LAYER_SWITCH;
			if(!Switched || (m_Number > 0 && static_cast<size_t>(m_Number) < Switchers().size()))
			{
				CEntity *apEnts[MAX_CLIENTS];
				const int Num = GameWorld()->FindEntities(CurPos, 1.0f, apEnts, MAX_CLIENTS, CGameWorld::ENTTYPE_CHARACTER);
				for(int i = 0; i < Num; ++i)
				{
					auto *pChr = static_cast<CCharacter *>(apEnts[i]);
					if(!Switched || Switchers()[m_Number].m_aStatus[pChr->Team()])
						pChr->Freeze();
				}
			}
		}
		if(Collide && m_Bouncing != 0)
		{
			m_StartTick = GameWorld()->GameTick();
			m_Pos = NewPos + (-(m_Direction * 4));
			if(m_Bouncing == 1)
				m_Direction.x = -m_Direction.x;
			else if(m_Bouncing == 2)
				m_Direction.y = -m_Direction.y;
			if(absolute(m_Direction.x) < 1e-6f)
				m_Direction.x = 0;
			if(absolute(m_Direction.y) < 1e-6f)
				m_Direction.y = 0;
			m_Pos += m_Direction;
		}
		else if(m_Type == WEAPON_GUN)
		{
			if(GameWorld()->m_WorldConfig.m_IsDDRace && GameWorld()->m_WorldConfig.m_PredictDDRace)
				GameWorld()->CreatePredictedDamageIndEvent(CurPos, -std::atan2(m_Direction.x, m_Direction.y), 10, m_StartTick, m_Owner);
			MarkForDestroy();
		}
		else if(!m_Freeze || Clipped || GameLayerClipped(CurPos))
		{
			MarkForDestroy();
		}
	}
	if(m_LifeSpan == -1)
	{
		if(m_Explosive)
		{
			GameWorld()->CreateExplosion(ColPos, m_Owner, m_Type, m_Owner == -1, (!pOwnerChar ? -1 : pOwnerChar->Team()), CClientMask().set(), m_StartTick);
			GameWorld()->CreatePredictedSound(ColPos, m_SoundImpact, m_StartTick);
		}
		MarkForDestroy();
	}
}

// DDRace

void CProjectile::SetBouncing(int Value)
{
	m_Bouncing = Value;
}

CProjectile::CProjectile(CGameWorld *pGameWorld, int Id, const CProjectileData *pProj) :
	CEntity(pGameWorld, ENTITY_TYPE)
{
	m_Pos = pProj->m_StartPos;
	m_Direction = pProj->m_StartVel;
	if(pProj->m_ExtraInfo)
	{
		m_Owner = pProj->m_Owner;
		m_Explosive = pProj->m_Explosive;
		m_Bouncing = pProj->m_Bouncing;
		m_Freeze = pProj->m_Freeze;
	}
	else
	{
		m_Owner = -1;
		m_Bouncing = 0;
		m_Freeze = false;
		m_Explosive = (pProj->m_Type == WEAPON_GRENADE) && (absolute(1.0f - length(m_Direction)) < 0.015f);
	}
	m_Type = pProj->m_Type;
	m_StartTick = pProj->m_StartTick;
	m_TuneZone = pProj->m_TuneZone;

	m_SoundImpact = m_Type == WEAPON_GRENADE ? SOUND_GRENADE_EXPLODE : -1;
	m_LifeSpan = CalcLifeSpan();
	m_Id = Id;
	m_Number = pProj->m_SwitchNumber;
	m_Layer = m_Number > 0 ? LAYER_SWITCH : LAYER_GAME;
}

int64_t CProjectile::CalcLifeSpan()
{
	int Lifetime = 20 * GameWorld()->GameTickSpeed();
	if(m_Type == WEAPON_GRENADE)
		Lifetime = GetTuning(m_TuneZone)->m_GrenadeLifetime * GameWorld()->GameTickSpeed();
	else if(m_Type == WEAPON_GUN)
		Lifetime = GetTuning(m_TuneZone)->m_GunLifetime * GameWorld()->GameTickSpeed();
	else if(m_Type == WEAPON_SHOTGUN && !GameWorld()->m_WorldConfig.m_IsDDRace)
		Lifetime = GetTuning(m_TuneZone)->m_ShotgunLifetime * GameWorld()->GameTickSpeed();
	return static_cast<int64_t>(Lifetime) - (static_cast<int64_t>(GameWorld()->GameTick()) - m_StartTick);
}

CProjectileData CProjectile::GetData() const
{
	CProjectileData Result;
	Result.m_StartPos = m_Pos;
	Result.m_StartVel = m_Direction;
	Result.m_Type = m_Type;
	Result.m_StartTick = m_StartTick;
	Result.m_ExtraInfo = true;
	Result.m_Owner = m_Owner;
	Result.m_Explosive = m_Explosive;
	Result.m_Bouncing = m_Bouncing;
	Result.m_Freeze = m_Freeze;
	Result.m_TuneZone = m_TuneZone;
	Result.m_SwitchNumber = m_Number;
	return Result;
}

bool CProjectile::Match(const CProjectileData &Data) const
{
	if(m_Type != Data.m_Type || m_StartTick != Data.m_StartTick)
		return false;
	if(distance(m_Pos, Data.m_StartPos) > 2.f)
		return false;
	if(distance(m_Direction, Data.m_StartVel) > 2.f)
		return false;
	return true;
}
