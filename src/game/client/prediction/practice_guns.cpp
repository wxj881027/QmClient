#include "practice_guns.h"

#include "entities/character.h"
#include "gameworld.h"

#include <game/client/laser_data.h>
#include <game/collision.h>
#include <game/mapitems.h>

#include <algorithm>
#include <limits>

void CPracticeGuns::Reset(const SPracticeGunSettings &Settings)
{
	m_State = {};
	m_State.m_Settings = Settings;
	m_vCooldowns.clear();
	m_vNext.clear();
}

void CPracticeGuns::Add(const CCollision &Collision, vec2 Position, int SwitchNumber, int Subtype)
{
	auto &pLayout = m_State.m_pLayout;
	if(!pLayout)
		pLayout = std::make_shared<SLayout>();
	else if(pLayout.use_count() != 1)
		pLayout = std::make_shared<SLayout>(*pLayout);

	// 静止炮位不会自行进入移动格。只有起点在移动格的炮需要独立的位置和速度。
	int Mover = -1;
	vec2 Velocity(0, 0);
	if(Collision.MoverSpeed(Position.x, Position.y, &Velocity))
	{
		auto &pMovers = m_State.m_pMovers;
		if(!pMovers)
			pMovers = std::make_shared<std::vector<SMover>>();
		else if(pMovers.use_count() != 1)
			pMovers = std::make_shared<std::vector<SMover>>(*pMovers);
		Mover = static_cast<int>(pMovers->size());
		pMovers->push_back({Position, vec2(0, 0)});
	}
	if(pLayout->m_vGuns.size() % BLOCK_SIZE == 0)
		pLayout->m_vBlocks.push_back({Position, Position, false});
	auto &Block = pLayout->m_vBlocks.back();
	Block.m_HasMovers |= Mover >= 0;
	Block.m_Min.x = std::min(Block.m_Min.x, Position.x);
	Block.m_Min.y = std::min(Block.m_Min.y, Position.y);
	Block.m_Max.x = std::max(Block.m_Max.x, Position.x);
	Block.m_Max.y = std::max(Block.m_Max.y, Position.y);
	pLayout->m_vGuns.push_back({Position, SwitchNumber, Subtype, Mover});
}

bool CPracticeGuns::ShiftTicks(int64_t Delta, QmTickShift::EMode Mode)
{
	if(Size() == 0)
		return true;
	if(!QmTickShift::TryShiftFields(Delta, Mode, {&m_State.m_InitialTick}))
		return false;
	for(auto &Entry : m_vCooldowns)
		if(!QmTickShift::TryShiftFields(Delta, Mode, {&Entry.m_LastFire}))
			return false;
	return true;
}

void CPracticeGuns::Move(CGameWorld &World)
{
	auto &pMovers = m_State.m_pMovers;
	if(!pMovers)
		return;
	const int Interval = static_cast<int>(World.GameTickSpeed() * 0.15f);
	if(Interval <= 0 || World.GameTick() % Interval != 0)
		return;
	if(pMovers.use_count() != 1)
		pMovers = std::make_shared<std::vector<SMover>>(*pMovers);
	for(auto &Mover : *pMovers)
	{
		World.Collision()->MoverSpeed(Mover.m_Pos.x, Mover.m_Pos.y, &Mover.m_Vel);
		Mover.m_Pos += Mover.m_Vel;
	}
}

void CPracticeGuns::Tick(CGameWorld &World)
{
	try
	{
		Move(World);
		m_vNext.clear();
		m_vNext.reserve(m_vCooldowns.size());
	}
	catch(const std::bad_alloc &)
	{
		return;
	}
	const int Rate = m_State.m_Settings.m_PerSecond;
	if(Rate <= 0)
		return;
	const int Delay = World.GameTickSpeed() / Rate;
	const int Tick = World.GameTick();
	const auto Cooling = [&](int Last) { return static_cast<int64_t>(Last) + Delay > Tick; };
	if(Cooling(m_State.m_InitialTick))
		return;

	CGameWorld::SCharacterHit aHits[MAX_CLIENTS];
	int aTargets[MAX_CLIENTS];
	int aDistances[MAX_CLIENTS];
	const auto &Layout = *m_State.m_pLayout;
	const auto &vGuns = Layout.m_vGuns;
	const float Range = static_cast<float>(m_State.m_Settings.m_Range);
	vec2 Min(std::numeric_limits<float>::max(), std::numeric_limits<float>::max());
	vec2 Max = -Min;
	if(vGuns.size() > BLOCK_SIZE)
	{
		// 只剔除整块均在所有角色射程外的静态机关。边缘和混合块仍走精确查询。
		CGameWorld::CEntityIterator It(&World, CGameWorld::ENTTYPE_CHARACTER);
		while(const auto *pChar = It.Next())
		{
			const float Radius = Range + pChar->GetProximityRadius() + 1.0f;
			Min.x = std::min(Min.x, pChar->m_Pos.x - Radius);
			Min.y = std::min(Min.y, pChar->m_Pos.y - Radius);
			Max.x = std::max(Max.x, pChar->m_Pos.x + Radius);
			Max.y = std::max(Max.y, pChar->m_Pos.y + Radius);
		}
	}
	size_t Read = 0;
	// 服务端在链首插入机关，先扫描到的炮后开火。整块跳过时仍保留尚未到期的冷却。
	for(size_t Order = 0; Order < vGuns.size();)
	{
		const size_t Index = vGuns.size() - 1 - Order;
		bool Skip = false;
		if(vGuns.size() > BLOCK_SIZE && (Order == 0 || (Index + 1) % BLOCK_SIZE == 0))
		{
			const auto &Block = Layout.m_vBlocks[Index / BLOCK_SIZE];
			Skip = !Block.m_HasMovers && (Block.m_Min.x > Max.x || Block.m_Min.y > Max.y ||
							 Block.m_Max.x < Min.x || Block.m_Max.y < Min.y);
		}
		const size_t First = m_vNext.size();
		const size_t GunOrder = Order;
		Order += Skip ? Index % BLOCK_SIZE + 1 : 1;
		while(Read < m_vCooldowns.size() && m_vCooldowns[Read].m_Order < Order)
		{
			const auto &Entry = m_vCooldowns[Read++];
			if(Cooling(Entry.m_LastFire))
				m_vNext.push_back(Entry);
		}
		if(Skip)
			continue;
		const auto &Gun = vGuns[Index];
		const vec2 Position = Gun.m_Mover < 0 ? Gun.m_Pos : (*m_State.m_pMovers)[Gun.m_Mover].m_Pos;
		const auto Blocked = [&](int Key) {
			for(size_t i = First; i < m_vNext.size(); ++i)
				if(m_vNext[i].m_Key == Key)
					return true;
			return false;
		};

		const auto Hits = World.FindCharacters(Position, Range, aHits);
		CClientIdSet Teams;
		CClientIdSet Targets;
		for(const auto &Hit : Hits)
		{
			auto *pChar = Hit.m_pCharacter;
			const int Id = pChar->GetCid();
			if(Id < 0 || Id >= MAX_CLIENTS || pChar->m_PredictedDead)
				continue;
			const int Team = pChar->Team();
			if(Team < 0 || Team >= MAX_CLIENTS || Team == World.m_Teams.TeamSuper())
				continue;
			if(Gun.m_Number > 0 && (static_cast<size_t>(Gun.m_Number) >= World.Switchers().size() || !World.Switchers()[Gun.m_Number].m_aStatus[Team]))
				continue;
			const bool Solo = World.m_Teams.GetSolo(Id);
			if(Blocked(Solo ? MAX_CLIENTS + Id : Team) || World.Collision()->IntersectLine(Position, pChar->m_Pos, nullptr, nullptr))
				continue;
			if(Solo)
				Targets.insert(Id);
			else
			{
				// 与 CGun 相同，比较截断后的整数距离。同分时保留实体链中的第一个。
				const int Distance = static_cast<int>(Hit.m_Distance);
				if(!Teams.contains(Team) || aDistances[Team] == 0 || aDistances[Team] > Distance)
				{
					Teams.insert(Team);
					aDistances[Team] = Distance;
					aTargets[Team] = Id;
				}
			}
		}
		for(int Team : Teams)
			Targets.insert(aTargets[Team]);
		for(int Id : Targets)
		{
			CCharacter *pTarget = World.GetCharacterById(Id);
			if(!pTarget)
				continue;
			CLaserData Data{};
			Data.m_From = Data.m_To = Position;
			Data.m_ExtraInfo = true;
			Data.m_Type = LASERTYPE_PLASMA;
			Data.m_Subtype = Gun.m_Subtype;
			Data.m_StartTick = Tick;
			Data.m_Owner = Id;
			// 开关控制发射器。弹体离膛后不再依赖该开关。
			Data.m_SwitchNumber = 0;
			const int Key = World.m_Teams.GetSolo(Id) ? MAX_CLIENTS + Id : pTarget->Team();
			// 为本发以及尚未处理的旧冷却留足容量。分配失败时不会丢失旧冷却或留下空发计时。
			try
			{
				const size_t Required = m_vNext.size() + 1 + (m_vCooldowns.size() - Read);
				if(Required > m_vNext.capacity())
					m_vNext.reserve(std::max(Required, m_vNext.capacity() * 2));
				World.SpawnPlasma(m_State.m_NextId, Data);
			}
			catch(const std::bad_alloc &)
			{
				continue;
			}
			m_vNext.push_back({GunOrder, Key, Tick});
			m_State.m_NextId = m_State.m_NextId == std::numeric_limits<int>::max() ? 100000 : m_State.m_NextId + 1;
		}
	}
	m_vCooldowns.swap(m_vNext);
}
