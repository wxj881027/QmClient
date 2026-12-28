#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_IMPACT_SOURCES_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_IMPACT_SOURCES_H

#include "hammer_hit_detection.h"

#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <game/gamecore.h>

#include <algorithm>
#include <array>
#include <vector>

// 服务器原始位置与客户端演算后的角色位置不同。一个快照的全部锤击共用同一批原始证据。
class CQmHammerSources
{
	std::array<SQmHammerAttackSample, MAX_CLIENTS> m_aAttacks;
	std::array<SQmHammerTargetSample, MAX_CLIENTS> m_aTargets;
	int m_Attacks = 0;
	int m_Targets = 0;

public:
	void Add(int Id, const CNetObj_Character *pCurrent, const CNetObj_Character *pPrevious, int Flags, int Team, int NumTeams)
	{
		if((!pCurrent && !pPrevious) || Id < 0 || Id >= MAX_CLIENTS || m_Targets >= MAX_CLIENTS)
			return;
		const bool Super = (Flags & CHARACTERFLAG_SUPER) != 0 || QmIsHammerSuperTeam(Team, NumTeams);
		const bool Solo = (Flags & CHARACTERFLAG_SOLO) != 0;
		const auto *pStart = pPrevious ? pPrevious : pCurrent;
		const vec2 Prev(pStart->m_X, pStart->m_Y);
		const vec2 Cur = pCurrent ? vec2(pCurrent->m_X, pCurrent->m_Y) : Prev;
		// 刚离开视野的角色仍可能是目标。攻击者必须出现在当前快照，允许挥锤后立即切枪。
		m_aTargets[m_Targets++] = {Id, Prev, Cur, CCharacterCore::PhysicalSize(), Team, Solo, Super};
		if(!pCurrent || (Flags & CHARACTERFLAG_HAMMER_HIT_DISABLED) ||
			(pCurrent->m_Weapon != WEAPON_HAMMER && pStart->m_Weapon != WEAPON_HAMMER))
			return;
		auto &Attack = m_aAttacks[m_Attacks++];
		Attack.m_ClientId = Id;
		Attack.m_AttackTick = pCurrent->m_AttackTick;
		Attack.m_Weapon = pCurrent->m_Weapon;
		Attack.m_PrevWeapon = pStart->m_Weapon;
		Attack.m_PrevPos = Prev;
		Attack.m_CurPos = Cur;
		Attack.m_Direction = direction(pCurrent->m_Angle / 256.0f);
		Attack.m_ProximityRadius = CCharacterCore::PhysicalSize();
		Attack.m_DDTeam = Team;
		Attack.m_Solo = Solo;
		Attack.m_Super = Super;
	}

	SQmHammerHitMatch Match(vec2 Pos, int Tick) const
	{
		return QmMatchHammerHitEvent(Pos, Tick, m_aAttacks.data(), m_Attacks, m_aTargets.data(), m_Targets);
	}
};

// 弹道只在需要归属时解析。保存这一快照区间内的轨迹值，不持有世界中的实体地址。
class CQmExplosionSources
{
	struct SPath
	{
		vec2 m_From;
		vec2 m_Delta;
		float m_LengthSquared;
		int m_Owner;
	};

	std::vector<SPath> m_vPaths;
	bool m_Ready = false;

public:
	void Reset()
	{
		m_Ready = false;
		m_vPaths.clear();
	}

	void Add(int Owner, vec2 From, vec2 To)
	{
		if(Owner < 0 || Owner >= MAX_CLIENTS)
			return;
		const vec2 Delta = To - From;
		m_vPaths.push_back({From, Delta, length_squared(Delta), Owner});
	}

	template<typename F>
	int OwnerAt(vec2 Pos, F &&Gather)
	{
		if(!m_Ready)
		{
			m_vPaths.clear();
			Gather(*this);
			m_Ready = true;
		}
		int Owner = -1;
		for(const auto &Path : m_vPaths)
		{
			if(Path.m_Owner == Owner)
				continue;
			vec2 Closest = Path.m_From;
			if(Path.m_LengthSquared > 0.000001f)
			{
				const float Progress = std::clamp(dot(Pos - Path.m_From, Path.m_Delta) / Path.m_LengthSquared, 0.0f, 1.0f);
				Closest += Path.m_Delta * Progress;
			}
			if(distance(Pos, Closest) <= 96.f)
			{
				if(Owner >= 0)
					return -1;
				Owner = Path.m_Owner;
			}
		}
		return Owner;
	}
};

template<typename FOwner, typename FOtherTeam>
float QmImpactAlpha(int OthersAlpha, FOwner &&Owner, FOtherTeam &&OtherTeam)
{
	if(OthersAlpha == 100)
		return 1.f;
	const int Id = Owner();
	return Id >= 0 && Id < MAX_CLIENTS && OtherTeam(Id) ? OthersAlpha / 100.f : 1.f;
}

#endif
