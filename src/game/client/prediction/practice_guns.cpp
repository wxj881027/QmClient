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

void CPracticeGuns::Add(vec2 Position, int SwitchNumber, int Subtype, vec2 Velocity)
{
	auto &pLayout = m_State.m_pLayout;
	if(!pLayout)
		pLayout = std::make_shared<SLayout>();
	else if(pLayout.use_count() != 1)
		pLayout = std::make_shared<SLayout>(*pLayout);

	// 静止炮位不会自行进入移动格。只有起点在移动格的炮需要独立的位置和速度。
	int Mover = -1;
	if(Velocity != vec2(0, 0))
	{
		auto &pMovers = m_State.m_pMovers;
		if(!pMovers)
			pMovers = std::make_shared<std::vector<SMover>>();
		else if(pMovers.use_count() != 1)
			pMovers = std::make_shared<std::vector<SMover>>(*pMovers);
		Mover = static_cast<int>(pMovers->size());
		pMovers->push_back({Position, Velocity});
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

void CPracticeGuns::RebindCooldowns(SPracticeGunParticipants Previous, SPracticeGunParticipants Next) noexcept
{
	// 所有键从同一组旧 ID 映射，互换 ID 时不会把已经写入的新键再迁移一次。
	size_t Write = 0;
	for(auto Entry : m_vCooldowns)
	{
		if(Entry.m_Key >= MAX_CLIENTS)
		{
			const int Id = Previous.Rebind(Entry.m_Key - MAX_CLIENTS, Next);
			if(Id < 0)
				continue;
			Entry.m_Key = MAX_CLIENTS + Id;
		}
		m_vCooldowns[Write++] = Entry;
	}
	m_vCooldowns.resize(Write);
	m_vNext.clear();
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
	// 暂停和重开会整体平移世界时间，移动炮位也沿用原来距下一步的间隔。
	if(Interval <= 0 || (static_cast<int64_t>(World.GameTick()) - m_State.m_InitialTick) % Interval != 0)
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
	const float Range = static_cast<float>(m_State.m_Settings.m_Range);
	vec2 Min(std::numeric_limits<float>::max(), std::numeric_limits<float>::max());
	vec2 Max = -Min;
	if(Size() > BLOCK_SIZE)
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
	// 屏幕裁剪和发射检测共用相同的空间块，但玩家离开射程后仍须保留未到期的冷却。
	const auto KeepBefore = [&](size_t End) {
		while(Read < m_vCooldowns.size() && m_vCooldowns[Read].m_Order < End)
		{
			const auto &Entry = m_vCooldowns[Read++];
			if(Cooling(Entry.m_LastFire))
				m_vNext.push_back(Entry);
		}
	};
	ForEachCandidate(Min, Max, [&](size_t GunOrder, const SView &Gun) {
		KeepBefore(GunOrder);
		const size_t First = m_vNext.size();
		KeepBefore(GunOrder + 1);
		const vec2 Position = Gun.m_Pos;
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
	});
	KeepBefore(Size());
	m_vCooldowns.swap(m_vNext);
}

CLaserData CPracticeGuns::SView::RenderData(int StartTick) const
{
	CLaserData Data{};
	Data.m_From = Data.m_To = m_Pos;
	Data.m_StartTick = StartTick;
	Data.m_ExtraInfo = true;
	Data.m_Owner = -1;
	Data.m_Type = LASERTYPE_GUN;
	Data.m_SwitchNumber = m_Number;
	Data.m_Subtype = m_Subtype;
	Data.m_Predict = true;
	return Data;
}
