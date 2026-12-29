#include "practice_guns.h"

#include "entities/character.h"
#include "gameworld.h"

#include <game/client/laser_data.h>
#include <game/collision.h>
#include <game/mapitems.h>

#include <algorithm>
#include <iterator>
#include <limits>
#include <span>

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
	auto &pMovers = m_State.m_pMovers;
	int Mover = -1;
	if(Velocity != vec2(0, 0))
	{
		if(!pMovers)
			pMovers = std::make_shared<std::vector<SMover>>();
		else if(pMovers.use_count() != 1)
			pMovers = std::make_shared<std::vector<SMover>>(*pMovers);
		Mover = static_cast<int>(pMovers->size());
	}

	// 炮位、移动轨迹与空间块必须同时发布。扩容失败后也允许继续向原布局追加。
	const bool NewBlock = pLayout->m_vGuns.size() % BLOCK_SIZE == 0;
	if(NewBlock)
		pLayout->m_vBlocks.push_back({Position, Position, false});
	try
	{
		if(Mover >= 0)
			pMovers->push_back({Position, Velocity});
		pLayout->m_vGuns.push_back({Position, SwitchNumber, Subtype, Mover});
	}
	catch(...)
	{
		if(Mover >= 0 && pMovers->size() > static_cast<size_t>(Mover))
			pMovers->pop_back();
		if(NewBlock)
			pLayout->m_vBlocks.pop_back();
		throw;
	}
	auto &Block = pLayout->m_vBlocks.back();
	Block.m_HasMovers |= Mover >= 0;
	Block.m_Min.x = std::min(Block.m_Min.x, Position.x);
	Block.m_Min.y = std::min(Block.m_Min.y, Position.y);
	Block.m_Max.x = std::max(Block.m_Max.x, Position.x);
	Block.m_Max.y = std::max(Block.m_Max.y, Position.y);
	// 新炮排在发射顺序的最前面。已运行过的分支追加炮位时，旧冷却仍跟随原炮。
	for(auto &Entry : m_vCooldowns)
		++Entry.m_Order;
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
	if(!pMovers || pMovers->empty())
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

// 一轮发射只创建弹体，期间角色不会移动、换队或进入单人模式。
// 本体与分身的常见组合只收集一次，更多角色继续走世界的空间索引和命中上限。
class CPracticeGuns::CTargetQuery
{
	struct STarget
	{
		CCharacter *m_pCharacter;
		int m_Team;
		int m_Key;
	};
	struct SWindow
	{
		vec2 m_Min;
		vec2 m_Max;
	};
	CGameWorld &m_World;
	const float m_Range;
	STarget m_aCrew[2];
	SWindow m_aWindows[2];
	size_t m_CrewSize = 0;
	size_t m_NumWindows = 0;
	bool m_UseCrew;
	int m_aTargets[MAX_CLIENTS];
	int m_aDistances[MAX_CLIENTS];

	STarget Describe(CCharacter *pChar) const
	{
		const int Id = pChar->GetCid();
		if(Id < 0 || Id >= MAX_CLIENTS || pChar->m_PredictedDead)
			return {};
		const int Team = pChar->Team();
		if(Team < 0 || Team >= MAX_CLIENTS || Team == m_World.m_Teams.TeamSuper())
			return {};
		return {pChar, Team, m_World.m_Teams.GetSolo(Id) ? MAX_CLIENTS + Id : Team};
	}

public:
	CTargetQuery(CGameWorld &World, size_t GunCount, float Range) :
		m_World(World), m_Range(Range), m_UseCrew(GunCount > 1)
	{
		if(!m_UseCrew)
			return;
		CGameWorld::CEntityIterator It(&World, CGameWorld::ENTTYPE_CHARACTER);
		size_t Count = 0;
		while(auto *pChar = static_cast<CCharacter *>(It.Next()))
		{
			if(++Count > std::size(m_aCrew))
			{
				m_UseCrew = false;
				if(GunCount <= BLOCK_SIZE)
					break;
			}
			else if(const auto Target = Describe(pChar); Target.m_pCharacter)
				m_aCrew[m_CrewSize++] = Target;
			if(GunCount <= BLOCK_SIZE)
				continue;
			// 两个角色相距较远时，分别剔除射程外的静态块。更多角色并入第二个范围。
			const float Radius = Range + pChar->GetProximityRadius() + 1.0f;
			const vec2 Extent(Radius, Radius);
			const vec2 Min = pChar->m_Pos - Extent;
			const vec2 Max = pChar->m_Pos + Extent;
			if(m_NumWindows < std::size(m_aWindows))
				m_aWindows[m_NumWindows++] = {Min, Max};
			else
			{
				auto &Last = m_aWindows[m_NumWindows - 1];
				Last.m_Min.x = std::min(Last.m_Min.x, Min.x);
				Last.m_Min.y = std::min(Last.m_Min.y, Min.y);
				Last.m_Max.x = std::max(Last.m_Max.x, Max.x);
				Last.m_Max.y = std::max(Last.m_Max.y, Max.y);
			}
		}
	}

	bool InRange(const SBlock &Block) const
	{
		for(size_t i = 0; i < m_NumWindows; ++i)
			if(Block.Overlaps(m_aWindows[i].m_Min, m_aWindows[i].m_Max))
				return true;
		return false;
	}

	CClientIdSet Select(const SView &Gun, std::span<const SCooldown> Cooldowns)
	{
		CClientIdSet Teams;
		CClientIdSet Targets;
		const auto Ready = [&](const STarget &Target) {
			for(const auto &Entry : Cooldowns)
				if(Entry.m_Key == Target.m_Key)
					return false;
			return Gun.m_Number <= 0 || (static_cast<size_t>(Gun.m_Number) < m_World.Switchers().size() &&
							    m_World.Switchers()[Gun.m_Number].m_aStatus[Target.m_Team]);
		};
		const auto Consider = [&](const STarget &Target, float HitDistance) {
			const int Team = Target.m_Team;
			const bool Solo = Target.m_Key >= MAX_CLIENTS;
			// 服务端比较截断后的整数距离。零距离允许后一个目标替换，其余同分保留首个。
			const int Distance = Solo ? 0 : static_cast<int>(HitDistance);
			if(!Solo && Teams.contains(Team) && m_aDistances[Team] != 0 && m_aDistances[Team] <= Distance)
				return;
			if(m_World.Collision()->IntersectLine(Gun.m_Pos, Target.m_pCharacter->m_Pos, nullptr, nullptr))
				return;
			const int Id = Target.m_pCharacter->GetCid();
			if(Solo)
				Targets.insert(Id);
			else
			{
				Teams.insert(Team);
				m_aDistances[Team] = Distance;
				m_aTargets[Team] = Id;
			}
		};
		if(m_UseCrew)
		{
			for(size_t i = 0; i < m_CrewSize; ++i)
			{
				const STarget &Target = m_aCrew[i];
				if(!Ready(Target))
					continue;
				const auto *pChar = Target.m_pCharacter;
				const float Distance = QmPhysics::DistanceInsideRadius(pChar->m_Pos, Gun.m_Pos, m_Range + pChar->GetProximityRadius());
				if(Distance >= 0.0f)
					Consider(Target, Distance);
			}
		}
		else
		{
			CGameWorld::SCharacterHit aHits[MAX_CLIENTS];
			for(const auto &Hit : m_World.FindCharacters(Gun.m_Pos, m_Range, aHits))
			{
				const STarget Target = Describe(Hit.m_pCharacter);
				if(Target.m_pCharacter && Ready(Target))
					Consider(Target, Hit.m_Distance);
			}
		}
		for(int Team : Teams)
			Targets.insert(m_aTargets[Team]);
		return Targets;
	}
};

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

	CTargetQuery Query(World, Size(), static_cast<float>(m_State.m_Settings.m_Range));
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
	ForEachCandidate([&](const SBlock &Block) { return Query.InRange(Block); }, [&](size_t GunOrder, const SView &Gun) {
		KeepBefore(GunOrder);
		const size_t First = m_vNext.size();
		KeepBefore(GunOrder + 1);
		const vec2 Position = Gun.m_Pos;
		const auto Targets = Query.Select(Gun, std::span<const SCooldown>(m_vNext).subspan(First));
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
		} });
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
