/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "pickup.h"

#include "character.h"

#include <generated/protocol.h>

#include <game/client/pickup_data.h>
#include <game/collision.h>
#include <game/mapitems.h>

static constexpr int gs_PickupPhysSize = 14;

void CPickup::Tick()
{
	Move();
	const auto &Config = GameWorld()->m_WorldConfig;
	const bool PredictDDRace = Config.m_IsDDRace && Config.m_PredictDDRace;
	// 类型和玩法只判定一次。没有角色效果的物品仍然在上方正常随平台移动。
	const auto ForEachCharacter = [&](auto &&Apply) {
		const float Radius = GetProximityRadius() + ms_CollisionExtraSize;
		const bool Switched = m_Layer == LAYER_SWITCH && m_Number > 0 && static_cast<size_t>(m_Number) < Switchers().size();
		CGameWorld::SCharacterHit aHits[MAX_CLIENTS];
		for(const auto &Hit : GameWorld()->FindCharacters(m_Pos, Radius, aHits))
		{
			if(Config.m_IsVanilla && Hit.m_Distance >= Radius * 2)
				continue;
			auto *pChr = Hit.m_pCharacter;
			if(Switched && !Switchers()[m_Number].m_aStatus[pChr->Team()])
				continue;
			Apply(pChr);
		}
	};
	switch(m_Type)
	{
	case POWERUP_FREEZE:
		if(Config.m_PredictDDRace && Config.m_PredictFreeze)
			ForEachCharacter([&](CCharacter *pChr) {
				if(pChr->Freeze())
					GameWorld()->CreatePredictedSound(m_Pos, SOUND_PICKUP_HEALTH, pChr->GetCid());
			});
		break;
	case POWERUP_ARMOR:
		if(!PredictDDRace)
			return;
		ForEachCharacter([&](CCharacter *pChr) {
			if(pChr->Team() == pChr->TeamsCore()->TeamSuper())
				return;
			bool CreateSound = false;
			for(int Weapon = WEAPON_SHOTGUN; Weapon < NUM_WEAPONS; ++Weapon)
			{
				if(pChr->GetWeaponGot(Weapon))
				{
					pChr->SetWeaponGot(Weapon, false);
					pChr->SetWeaponAmmo(Weapon, 0);
					CreateSound = true;
				}
			}
			pChr->SetNinjaActivationDir(vec2(0, 0));
			pChr->SetNinjaActivationTick(-500);
			pChr->SetNinjaCurrentMoveTime(0);
			if(CreateSound)
			{
				pChr->SetLastWeapon(WEAPON_GUN);
				GameWorld()->CreatePredictedSound(m_Pos, SOUND_PICKUP_ARMOR, pChr->GetCid());
			}
			if(pChr->GetActiveWeapon() >= WEAPON_SHOTGUN)
				pChr->SetActiveWeapon(WEAPON_HAMMER);
		});
		break;
	case POWERUP_ARMOR_SHOTGUN:
	case POWERUP_ARMOR_GRENADE:
	case POWERUP_ARMOR_LASER:
	{
		if(!PredictDDRace)
			return;
		const int Weapon = m_Type == POWERUP_ARMOR_SHOTGUN ? WEAPON_SHOTGUN : m_Type == POWERUP_ARMOR_GRENADE ? WEAPON_GRENADE : WEAPON_LASER;
		ForEachCharacter([&](CCharacter *pChr) {
			if(pChr->Team() == pChr->TeamsCore()->TeamSuper())
				return;
			if(pChr->GetWeaponGot(Weapon))
			{
				pChr->SetWeaponGot(Weapon, false);
				pChr->SetWeaponAmmo(Weapon, 0);
				pChr->SetLastWeapon(WEAPON_GUN);
				GameWorld()->CreatePredictedSound(m_Pos, SOUND_PICKUP_ARMOR, pChr->GetCid());
			}
			if(pChr->GetActiveWeapon() == Weapon)
				pChr->SetActiveWeapon(WEAPON_HAMMER);
		});
		break;
	}
	case POWERUP_ARMOR_NINJA:
		if(PredictDDRace)
			ForEachCharacter([](CCharacter *pChr) {
				if(pChr->Team() == pChr->TeamsCore()->TeamSuper())
					return;
				pChr->SetNinjaActivationDir(vec2(0, 0));
				pChr->SetNinjaActivationTick(-500);
				pChr->SetNinjaCurrentMoveTime(0);
			});
		break;
	case POWERUP_WEAPON:
		if(m_Subtype < 0 || m_Subtype >= NUM_WEAPONS)
			return;
		ForEachCharacter([&](CCharacter *pChr) {
			if(pChr->GetWeaponGot(m_Subtype) && pChr->GetWeaponAmmo(m_Subtype) == -1)
				return;
			pChr->GiveWeapon(m_Subtype);
			if(Config.m_AutoSwitchWeaponOnPickup && pChr->m_IsLocal && pChr->GetActiveWeapon() != m_Subtype)
			{
				pChr->SetQueuedWeapon(m_Subtype);
				pChr->DoWeaponSwitch();
			}
			if(PredictDDRace)
			{
				if(m_Subtype == WEAPON_GRENADE)
					GameWorld()->CreatePredictedSound(m_Pos, SOUND_PICKUP_GRENADE, pChr->GetCid());
				else if(m_Subtype == WEAPON_SHOTGUN || m_Subtype == WEAPON_LASER)
					GameWorld()->CreatePredictedSound(m_Pos, SOUND_PICKUP_SHOTGUN, pChr->GetCid());
			}
		});
		break;
	case POWERUP_NINJA:
		ForEachCharacter([](CCharacter *pChr) { pChr->GiveNinja(); });
		break;
	}
}

void CPickup::Move()
{
	if(GameWorld()->GameTick() % (int)(GameWorld()->GameTickSpeed() * 0.15f) == 0)
	{
		if(Collision()->MoverSpeed(m_Pos.x, m_Pos.y, &m_Core) && !m_IsCoreActive)
		{
			m_IsCoreActive = true;
			GameWorld()->PickupStartedMoving(*this);
		}
		m_Pos += m_Core;
	}
}

CPickup::CPickup(CGameWorld *pGameWorld, int Id, const CPickupData *pPickup) :
	CEntity(pGameWorld, ENTITY_TYPE, vec2(0, 0), gs_PickupPhysSize)
{
	m_Core = vec2(0.f, 0.f);
	m_IsCoreActive = false;
	m_Id = Id;
	Read(*pPickup);
}

void CPickup::Read(const CPickupData &Data)
{
	// 同编号、同位置的拾取物仍可能更换开关或显示标记。保留平台赋予的运动速度。
	m_Pos = Data.m_Pos;
	m_Type = Data.m_Type;
	m_Subtype = Data.m_Subtype;
	m_Number = Data.m_SwitchNumber;
	m_Layer = m_Number > 0 ? LAYER_SWITCH : LAYER_GAME;
	m_Flags = Data.m_Flags;
}

bool CPickup::FillInfo(CNetObj_Pickup *pPickup)
{
	CPickupData Data{};
	Data.m_Pos = m_Pos;
	Data.m_Type = m_Type;
	Data.m_Subtype = m_Subtype;
	return Data.TryFillNetObj(*pPickup);
}

bool CPickup::Match(const CPickupData &Data) const
{
	if(m_Type != Data.m_Type || m_Subtype != Data.m_Subtype)
		return false;
	if(distance(m_Pos, Data.m_Pos) > 2.0f)
		return false;
	return true;
}
