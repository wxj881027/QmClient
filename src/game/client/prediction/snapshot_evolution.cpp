#include "snapshot_evolution.h"

#include <base/mem.h>

#include <game/collision.h>
#include <game/teamscore.h>

#include <algorithm>
#include <cstdint>
#include <new>

namespace
{
	bool CanEvolve(const CNetObj_Character &Character, int Tick)
	{
		// 角色 tick 为零时服务器直接给出结果。先用宽整数过滤超出三秒的追帧。
		return Character.m_Tick != 0 && static_cast<int64_t>(Tick) - Character.m_Tick <= 3LL * SERVER_TICK_SPEED;
	}

	bool PrepareSteps(CNetObj_Character &Character, int Tick)
	{
		if(Character.m_Tick < Tick)
			return true;

		// 同拍与未来的快照也要按协议量化坐标并校验钩子编号，但不用创建世界或切换地图时间。
		CCharacterCore Core;
		Core.Read(&Character);
		Core.Write(&Character);
		return false;
	}

	// 保留非空的世界指针。目标不存在时仍要回收钩子，穿传送门也要走原来的出口选择。
	class CIsolatedPhysics
	{
		CWorldCore m_EmptyWorld;
		CTeamsCore m_Teams;

	public:
		void Read(CCharacterCore &Core, CCollision &Collision, const CNetObj_Character &Character)
		{
			Core.Init(&m_EmptyWorld, &Collision, &m_Teams);
			Core.Read(&Character);
			Core.m_ActiveWeapon = Character.m_Weapon;
		}

		static void Step(CCharacterCore &Core)
		{
			constexpr CClientIdSet NoPeers{};
			Core.Tick(false, true, NoPeers);
			Core.Move(NoPeers);
			Core.Quantize();
		}

		void Advance(CCollision &Collision, CNetObj_Character &Character, int Tick)
		{
			CCharacterCore Core{};
			Read(Core, Collision, Character);
			while(Character.m_Tick < Tick)
			{
				++Character.m_Tick;
				if(Collision.QmAxiomQuadCollisionEnabled())
					Collision.SetQmAxiomQuadTick(Character.m_Tick, SERVER_TICK_SPEED);
				Step(Core);
			}
			Core.Write(&Character);
		}
	};
}

void CSnapshotEvolution::Advance(CCollision &Collision, CNetObj_Character &Character, int Tick)
{
	if(!CanEvolve(Character, Tick) || !PrepareSteps(Character, Tick))
		return;
	CQmAxiomQuadTimeScope Time(&Collision, Character.m_Tick + 1, SERVER_TICK_SPEED);
	CIsolatedPhysics Physics;
	Physics.Advance(Collision, Character, Tick);
}

void CSnapshotEvolution::Run(CCollision &Collision, int Tick, std::span<CNetObj_Character *> Characters)
{
	if(Characters.empty())
		return;
	bool Batch = Collision.QmAxiomQuadCollisionEnabled() && Characters.size() > 1;
	if(Batch && m_vCores.capacity() < Characters.size())
	{
		try
		{
			const size_t Capacity = m_vCores.capacity();
			m_vCores.reserve(std::min<size_t>(MAX_CLIENTS, std::max(Characters.size(), Capacity + Capacity / 2)));
		}
		catch(const std::bad_alloc &)
		{
			// 还没有推进任何角色，可逐人使用栈上的单个核心。
			Batch = false;
		}
	}
	if(Batch)
	{
		// 比较器只读取快照 tick，从不比较地址。同拍角色在隔离的物理世界中独立推进。
		// NOLINTNEXTLINE(bugprone-nondeterministic-pointer-iteration-order)
		std::sort(Characters.begin(), Characters.end(), [](const auto *pLeft, const auto *pRight) { return pLeft->m_Tick < pRight->m_Tick; });
	}

	CIsolatedPhysics Physics;
	CQmAxiomQuadTimeScope Time(&Collision, Characters.front()->m_Tick + 1, SERVER_TICK_SPEED);
	if(!Batch)
	{
		for(auto *pCharacter : Characters)
			Physics.Advance(Collision, *pCharacter, Tick);
		return;
	}

	// 核心借用本次的空世界。碰撞查询抛出异常时也要在离开作用域前移除所有借用。
	struct SScope
	{
		std::vector<CCharacterCore> &m_vStorage;
		~SScope() { m_vStorage.clear(); }
	} Scope{m_vCores};

	// 所有请求的终点相同。按起点逐步扩大活跃前缀，不反复回拨动画和重建碰撞树。
	for(const auto *pCharacter : Characters)
		Physics.Read(m_vCores.emplace_back(), Collision, *pCharacter);
	size_t Active = 0;
	for(int Step = Characters.front()->m_Tick; Step < Tick; ++Step)
	{
		while(Active < Characters.size() && Characters[Active]->m_Tick <= Step)
			++Active;
		Collision.SetQmAxiomQuadTick(Step + 1, SERVER_TICK_SPEED);
		for(size_t Index = 0; Index < Active; ++Index)
			CIsolatedPhysics::Step(m_vCores[Index]);
	}
	for(size_t Index = 0; Index < Characters.size(); ++Index)
	{
		auto *pCharacter = Characters[Index];
		pCharacter->m_Tick = Tick;
		m_vCores[Index].Write(pCharacter);
	}
}

void CSnapshotEvolution::CBatch::Add(int Id, CNetObj_Character &Previous, CNetObj_Character &Current, CNetObj_Character &Raw, CHistory &History)
{
	if(Id < 0 || Id >= MAX_CLIENTS)
		return;
	m_aSamples[Id] = {&Previous, &Current, &Raw, &History};
	m_Ids.insert(Id);
}

void CSnapshotEvolution::Resolve(CCollision &Collision, int Connection, int PrevTick, int Tick, CBatch &Batch)
{
	std::array<CNetObj_Character *, MAX_CLIENTS> apPrevious;
	std::array<CNetObj_Character *, MAX_CLIENTS> apCurrent;
	const uint64_t Revision = Collision.PredictionRevision();
	size_t PreviousCount = 0;
	size_t CurrentCount = 0;
	for(int Id : Batch.m_Ids)
	{
		const auto &Sample = Batch.m_aSamples[Id];
		auto &Previous = *Sample.m_pPrevious;
		auto &Current = *Sample.m_pCurrent;
		auto &Raw = *Sample.m_pRaw;
		auto &History = *Sample.m_pHistory;
		const bool Reusable = History.m_Connection == Connection && Connection >= 0 && History.m_Result.m_Tick == PrevTick &&
				      PrevTick <= Tick && History.m_CollisionRevision == Revision;
		if(Reusable && mem_comp(&Previous, &Raw, sizeof(Raw)) == 0)
			Previous = History.m_Result;
		else if(CanEvolve(Previous, PrevTick) && PrepareSteps(Previous, PrevTick))
			apPrevious[PreviousCount++] = &Previous;

		const bool AdvanceCurrent = CanEvolve(Current, Tick);
		const bool Resume = AdvanceCurrent && Reusable && mem_comp(&Current, &Raw, sizeof(Raw)) == 0;
		// 原始记录写给小窗。整批发布前旧结果与新原始记录不能再配对。
		History.Reset();
		Raw = Current;
		if(Resume)
			Current = History.m_Result;
		if(AdvanceCurrent && (!Resume || Current.m_Tick != Tick) && PrepareSteps(Current, Tick))
			apCurrent[CurrentCount++] = &Current;
	}

	Run(Collision, PrevTick, {apPrevious.data(), PreviousCount});
	Run(Collision, Tick, {apCurrent.data(), CurrentCount});
	for(int Id : Batch.m_Ids)
	{
		const auto &Sample = Batch.m_aSamples[Id];
		auto &History = *Sample.m_pHistory;
		History.m_Result = *Sample.m_pCurrent;
		History.m_CollisionRevision = Revision;
		History.m_Connection = History.m_Result.m_Tick == Tick && Tick != 0 ? Connection : -1;
	}
	Batch.m_Ids.clear();
}

void CSnapshotEvolution::Reset()
{
	std::vector<CCharacterCore>().swap(m_vCores);
}
