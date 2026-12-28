/* (c) Shereef Marzouk. See "licence DDRace.txt" and the readme.txt in the root of the distribution for more information. */
#include "dragger.h"

#include "character.h"
#include "door.h"

#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/client/components/qmclient/collision_position.h>
#include <game/client/laser_data.h>
#include <game/collision.h>
#include <game/mapitems.h>

bool CDragger::SwitchEnabled(int Team) const
{
	return m_Layer != LAYER_SWITCH || m_Number <= 0 || static_cast<size_t>(m_Number) >= Switchers().size() ||
	       (Team >= 0 && Team < NUM_DDRACE_TEAMS && Switchers()[m_Number].m_aStatus[Team]);
}

bool CDragger::CanReach(vec2 Target)
{
	if(!QmCollision::CanQueryLine(m_Pos, Target))
		return false;
	return m_IgnoreWalls ?
		       !Collision()->IntersectNoLaserNoWalls(m_Pos, Target, nullptr, nullptr) :
		       !Collision()->IntersectNoLaser(m_Pos, Target, nullptr, nullptr);
}

CGameWorld::SCharacterHit CDragger::SelectTarget()
{
	const float Radius = g_Config.m_SvDraggerRange - CCharacterCore::PhysicalSize();
	const auto Eligible = [this](CCharacter *pTarget) {
		if(pTarget->GetCid() < 0 || pTarget->GetCid() >= MAX_CLIENTS)
			return false;
		const int Team = pTarget->Team();
		return Team != pTarget->TeamsCore()->TeamSuper() && SwitchEnabled(Team) && CanReach(pTarget->m_Pos);
	};

	// 已连接的目标仍在范围内且可达时，不需要搜寻其他角色。
	const auto Current = GameWorld()->FindFirstCharacterInRadius(m_TargetId, m_Pos, Radius);
	if(Current.m_pCharacter && Eligible(Current.m_pCharacter))
		return Current;

	CGameWorld::SCharacterHit aHits[MAX_CLIENTS];
	const auto Hits = GameWorld()->FindCharacters(m_Pos, Radius, aHits);
	// 重名角色或超过命中上限时仍按完整查询决定是否保留旧目标。
	if(m_TargetId != -1)
		for(const auto &Hit : Hits)
			if(Hit.m_pCharacter != Current.m_pCharacter && Hit.m_pCharacter->GetCid() == m_TargetId && Eligible(Hit.m_pCharacter))
				return Hit;

	CGameWorld::SCharacterHit Closest{};
	int MinDistance = 0;
	for(const auto &Hit : Hits)
	{
		// 原规则把距离截成整数，零仍视为未选择。并列时保留链表中先出现的角色。
		if(Hit.m_pCharacter->GetCid() == m_TargetId || (MinDistance != 0 && Hit.m_Distance >= MinDistance))
			continue;
		if(Eligible(Hit.m_pCharacter))
		{
			Closest = Hit;
			MinDistance = static_cast<int>(Hit.m_Distance);
		}
	}
	return Closest;
}

void CDragger::Tick()
{
	if(!QmCollision::CanRoundPosition(m_Pos))
	{
		m_TargetId = -1;
		return;
	}

	const bool Retarget = GameWorld()->GameTick() % m_Tick == 0;
	CGameWorld::SCharacterHit Selected{};
	if(Retarget)
	{
		Collision()->MoverSpeed(m_Pos.x, m_Pos.y, &m_Core);
		const vec2 NextPos = m_Pos + m_Core;
		if(!QmCollision::CanRoundPosition(NextPos))
		{
			m_TargetId = -1;
			return;
		}
		m_Pos = NextPos;
		Selected = SelectTarget();
		m_TargetId = Selected.m_pCharacter ? Selected.m_pCharacter->GetCid() : -1;
	}

	CCharacter *pTarget = GameWorld()->GetCharacterById(m_TargetId);
	if(!pTarget)
	{
		m_TargetId = -1;
		return;
	}
	// 同一 tick 内选中后未发生移动。重名角色可能由另一对象占据登记表，必须重新检查。
	const bool Reuse = Selected.m_pCharacter == pTarget;
	if(!Reuse)
	{
		if(Retarget && !SwitchEnabled(pTarget->Team()))
		{
			m_TargetId = -1;
			return;
		}
		Selected = {pTarget, distance(pTarget->m_Pos, m_Pos)};
	}
	if(Selected.m_Distance >= g_Config.m_SvDraggerRange || (!Reuse && !CanReach(pTarget->m_Pos)))
	{
		m_TargetId = -1;
		return;
	}
	if(Selected.m_Distance > 28)
		pTarget->AddVelocity(Selected.NormalizeOffset(m_Pos - pTarget->m_Pos) * m_Strength);
}

CDragger::CDragger(CGameWorld *pGameWorld, int Id, const CLaserData *pData) :
	CEntity(pGameWorld, CGameWorld::ENTTYPE_DRAGGER)
{
	m_Core = vec2(0.f, 0.f);
	m_Id = Id;
	m_TargetId = -1;
	m_Tick = std::max(1, (int)(pGameWorld->GameTickSpeed() * 0.15f));

	m_Strength = StrengthForSubtype(pData->m_Subtype);
	m_IgnoreWalls = m_Strength > 0 && (pData->m_Subtype & 1);
	m_Number = pData->m_SwitchNumber;
	m_Layer = m_Number > 0 ? LAYER_SWITCH : LAYER_GAME;

	Read(pData);
	m_PlaybackStartPos = m_Pos;
	m_PlaybackTick = 0;
}

void CDragger::Read(const CLaserData *pData)
{
	m_Pos = pData->m_From;
	m_TargetId = pData->m_Owner;
}

void CDragger::SetPlaybackTick(int Tick)
{
	if(Tick < m_PlaybackTick)
	{
		// 拖动回退：回到地图初始位置后重放到目标 tick。
		m_Pos = m_PlaybackStartPos;
		m_Core = vec2(0.f, 0.f);
		m_PlaybackTick = 0;
		m_TargetId = -1;
	}
	while(m_PlaybackTick + m_Tick <= Tick)
	{
		m_PlaybackTick += m_Tick;
		Collision()->MoverSpeed(m_Pos.x, m_Pos.y, &m_Core);
		m_Pos += m_Core;
	}
}

float CDragger::StrengthForSubtype(int Subtype)
{
	return 0 <= Subtype && Subtype < NUM_LASERDRAGGERTYPES ? (Subtype >> 1) + 1 : 0;
}

bool CDragger::Match(const CLaserData &Data) const
{
	const float Strength = StrengthForSubtype(Data.m_Subtype);
	return m_Strength == Strength && m_Number == Data.m_SwitchNumber && m_IgnoreWalls == (Strength > 0 && (Data.m_Subtype & 1));
}

std::optional<CLaserData> CDragger::RenderData(int Team)
{
	const auto &vSwitchers = GameWorld()->Switchers();
	const bool IsSwitchLayer = m_Layer == LAYER_SWITCH;
	const bool SwitchStatus = IsSwitchLayer && m_Number > 0 && m_Number < (int)vSwitchers.size() &&
				  Team >= 0 && Team < NUM_DDRACE_TEAMS && vSwitchers[m_Number].m_aStatus[Team];
	if(!QmPracticeSwitchActive(IsSwitchLayer, m_Number, Team, (int)vSwitchers.size(), SwitchStatus))
		return std::nullopt;

	CCharacter *pTarget = m_TargetId >= 0 ? GameWorld()->GetCharacterById(m_TargetId) : nullptr;
	CLaserData Data = {};
	Data.m_From = m_Pos;
	Data.m_To = pTarget != nullptr ? pTarget->m_Pos : m_Pos;
	Data.m_StartTick = GameWorld()->GameTick();
	Data.m_ExtraInfo = true;
	Data.m_Owner = pTarget != nullptr ? pTarget->GetCid() : -1;
	Data.m_Type = LASERTYPE_DRAGGER;
	Data.m_SwitchNumber = m_Number;
	Data.m_Subtype = QmPracticeDraggerSubtype(m_Strength, m_IgnoreWalls);
	Data.m_Predict = false;
	Data.m_TuneZone = GameWorld()->m_WorldConfig.m_UseTuneZones ? Collision()->IsTune(Collision()->GetMapIndex(m_Pos)) : 0;
	return Data;
}
