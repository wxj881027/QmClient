/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "pickup.h"

#include "character.h"

#include <generated/protocol.h>

#include <game/client/pickup_data.h>
#include <game/collision.h>
#include <game/mapitems.h>

#include <iterator>
#include <span>

static constexpr int gs_PickupPhysSize = 14;

// 同一批拾取物只改变角色的状态、武器和音效，角色的位置与链顺序在整个阶段内保持不变。
struct CPickup::STickContext
{
	CGameWorld &m_World;
	const bool m_Move;
	const size_t m_NumCharacters;
	CCharacter *m_apPlayers[2];
	CGameWorld::SCharacterHit m_aHits[MAX_CLIENTS];

	explicit STickContext(CGameWorld &World) :
		m_World(World),
		m_Move(World.GameTick() % static_cast<int>(World.GameTickSpeed() * 0.15f) == 0),
		m_NumCharacters(World.m_aEntities[CGameWorld::ENTTYPE_CHARACTER].m_Count)
	{
		const auto &Players = World.m_aEntities[CGameWorld::ENTTYPE_CHARACTER];
		m_apPlayers[0] = static_cast<CCharacter *>(Players.m_pFirst);
		m_apPlayers[1] = static_cast<CCharacter *>(Players.m_pLast);
	}

	std::span<const CGameWorld::SCharacterHit> FindCharacters(vec2 Pos, float Radius)
	{
		if(m_NumCharacters > std::size(m_apPlayers))
			return m_World.FindCharacters(Pos, Radius, m_aHits);
		// 本体与分身直接按链首、链尾顺序采样。与世界查询使用相同的严格半径判定。
		size_t Count = 0;
		for(size_t i = 0; i < m_NumCharacters; ++i)
		{
			auto *pChar = m_apPlayers[i];
			const float Distance = QmPhysics::DistanceInsideRadius(pChar->m_Pos, Pos, Radius + pChar->GetProximityRadius());
			if(Distance >= 0.0f)
				m_aHits[Count++] = {pChar, Distance};
		}
		return {m_aHits, Count};
	}
};

void CPickup::TickBatch(CGameWorld &World, CEntity *pFirst)
{
	STickContext Context(World);
	if(!Context.m_Move && !Context.m_NumCharacters)
		return;
	CGameWorld::CEntityIterator It(&World, pFirst);
	It.AllowEntityRemoval();
	while(auto *pPickup = static_cast<CPickup *>(It.Next()))
		pPickup->TickWithContext(Context);
}

void CPickup::Tick()
{
	STickContext Context(*GameWorld());
	TickWithContext(Context);
}

void CPickup::TickWithContext(STickContext &Context)
{
	if(Context.m_Move)
		Move();
	if(!Context.m_NumCharacters)
		return;
	const auto &Config = Context.m_World.m_WorldConfig;
	const bool PredictDDRace = Config.m_IsDDRace && Config.m_PredictDDRace;
	// 类型和玩法只判定一次。没有角色效果的物品仍然在上方正常随平台移动。
	const auto ForEachCharacter = [&](auto &&Apply) {
		const float Radius = GetProximityRadius() + ms_CollisionExtraSize;
		const bool Switched = m_Layer == LAYER_SWITCH && m_Number > 0 && static_cast<size_t>(m_Number) < Switchers().size();
		for(const auto &Hit : Context.FindCharacters(m_Pos, Radius))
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
	if(Collision()->MoverSpeed(m_Pos.x, m_Pos.y, &m_Core) && !m_IsCoreActive)
	{
		m_IsCoreActive = true;
		GameWorld()->PickupStartedMoving(*this);
	}
	m_Pos += m_Core;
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
