/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "gameworld.h"

#include "copy_links.h"
#include "entities/character.h"
#include "entities/door.h"
#include "entities/dragger.h"
#include "entities/laser.h"
#include "entities/pickup.h"
#include "entities/plasma.h"
#include "entities/practice_light.h"
#include "entities/projectile.h"
#include "entity.h"
#include "render_frame.h"

#include <engine/shared/config.h>

#include <game/client/laser_data.h>
#include <game/client/pickup_data.h>
#include <game/client/projectile_data.h>
#include <game/collision.h>
#include <game/mapbugs.h>
#include <game/mapitems.h>
#include <game/player_area_index.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <type_traits>
#include <utility>

namespace
{
	// 同一份清单决定内部实体的复制顺序和需要执行的回调。未登记的类型保留虚调用。
	template<typename F>
	constexpr void VisitPredictionTypes(F &&Visit)
	{
		Visit.template operator()<CProjectile>();
		Visit.template operator()<CLaser>();
		Visit.template operator()<CDoor>();
		Visit.template operator()<CDragger>();
		Visit.template operator()<CPracticeLight>();
		Visit.template operator()<CPlasma>();
		Visit.template operator()<CPickup>();
		Visit.template operator()<CCharacter>();
	}

	struct SEntityPhases
	{
		bool m_Tick = true;
		bool m_Deferred = true;
	};

	// 仅继承基类空实现时可整链略过。新增覆写会自动恢复该阶段的逐个调用。
	constexpr auto gs_aEntityPhases = [] {
		std::array<SEntityPhases, CGameWorld::NUM_ENTTYPES> aPhases{};
		VisitPredictionTypes([&]<typename T>() {
			aPhases[T::ENTITY_TYPE] = {
				!std::is_same_v<decltype(&T::Tick), decltype(&CEntity::Tick)>,
				!std::is_same_v<decltype(&T::TickDeferred), decltype(&CEntity::TickDeferred)>};
		});
		return aPhases;
	}();
}

//////////////////////////////////////////////////
// game world
//////////////////////////////////////////////////

CGameWorld::CEntityIterator::CEntityIterator(CGameWorld *pWorld, CEntity *pFirstEntity) :
	m_pWorld(pWorld),
	m_pNext(pFirstEntity)
{
	m_pOuter = m_pWorld->m_pActiveIterator;
	m_pWorld->m_pActiveIterator = this;
}

CGameWorld::CEntityIterator::CEntityIterator(CGameWorld *pWorld, int EntityType) :
	m_pWorld(pWorld)
{
	dbg_assert(EntityType >= 0 && EntityType < NUM_ENTTYPES, "Invalid EntityType: %d", EntityType);
	if(EntityType >= 0 && EntityType < NUM_ENTTYPES)
		m_pNext = m_pWorld->m_aEntities[EntityType].m_pFirst;
	m_pOuter = m_pWorld->m_pActiveIterator;
	m_pWorld->m_pActiveIterator = this;
}

CGameWorld::CEntityIterator::~CEntityIterator()
{
	dbg_assert(m_pWorld->m_pActiveIterator == this, "Inconsistent entity iterator removal");
	m_pWorld->m_pActiveIterator = m_pOuter;
}

void CGameWorld::CEntityIterator::AllowEntityRemoval()
{
	m_AllowEntityRemoval = true;
}

CEntity *CGameWorld::CEntityIterator::Next()
{
	CEntity *pResult = m_pNext;
	if(m_pNext != nullptr)
	{
		m_pNext = m_pNext->m_pNextTypeEntity;
	}
	return pResult;
}

void CGameWorld::CEntityIterator::FinishDeferredAge() noexcept
{
	// 外部实体可在自己的延迟回调内摘链甚至销毁。交出地址前结算本拍，返回后不再访问旧对象。
	if(auto *pEntity = std::exchange(m_pPendingAge, nullptr))
	{
		if(pEntity->m_SnapOffset < std::numeric_limits<int>::max())
			++pEntity->m_SnapOffset;
	}
}

CGameWorld::CGameWorld()
{
	m_pCollision = nullptr;
	m_GameTick = 0;
	m_pParent = nullptr;
	m_pChild = nullptr;
	m_IsValidCopy = false;
}

CGameWorld::~CGameWorld()
{
	DetachPrediction();
	ClearEntities(nullptr);
}

void CGameWorld::Init(CCollision *pCollision, CTuningParams *pTuningList, const CMapBugs *pMapBugs)
{
	InvalidateChildPrediction();
	if(m_pCollision != pCollision)
	{
		m_MoverPhase = 0;
		// 独立世界可直接改绑碰撞层。新地图没有门缓冲时也要撤销旧地图上的登记。
		for(auto *pDoor = m_aEntities[ENTTYPE_DOOR].m_pFirst; pDoor; pDoor = pDoor->m_pNextTypeEntity)
			static_cast<CDoor *>(pDoor)->m_DoorLine.Remove();
	}
	m_pCollision = pCollision;
	m_pTuningList = pTuningList;
	m_pMapBugs = pMapBugs;
}

template<typename F>
void CGameWorld::QueryEntities(int Type, F &&Visit)
{
	// 仅供只读查询使用。允许增删的 Tick 仍通过 CEntityIterator 逐个推进。
	const size_t Count = m_aEntities[ENTTYPE_CHARACTER].m_Count;
	const bool UseOrder = Type == ENTTYPE_CHARACTER && Count >= MIN_BATCH_COUNT && Count <= MAX_CLIENTS;
	if(UseOrder && m_QueryOrderValid)
	{
		for(size_t i = 0; i < Count; ++i)
			if(!Visit(m_apQueryOrder[i]))
				break;
		return;
	}

	CEntityIterator Iterator(this, Type);
	size_t Index = 0;
	while(CEntity *pEnt = Iterator.Next())
	{
		if(UseOrder)
			m_apQueryOrder[Index++] = pEnt;
		if(!Visit(pEnt))
			return;
	}
	// 第一次完整查询时顺手收集顺序，提前达到命中上限时不能发布半份结果。
	if(UseOrder)
		m_QueryOrderValid = true;
}

// 投射物、激光、等离子体、牵引器和拾取物在同一 tick 查询同一组角色位置。
// 两轴分别折叠到固定格子，位号是实体链顺序。折叠冲突只会多检查候选，不改变命中顺序。
struct CGameWorld::SCharacterGrid
{
	CGameWorld &m_World;
	std::optional<CPlayerAreaIndex> m_Index;
	float m_MaxRadius = 0.0f;

	explicit SCharacterGrid(CGameWorld &World) :
		m_World(World)
	{
		// 嵌套推进可以改写外层正在借用的坐标。内层结束后外层保持直接查询。
		World.m_pCharacterGrid = nullptr;
		World.m_pCoreArea = nullptr;
		const TEntityLists &Lists = World.m_aEntities;
		const size_t Actors = Lists[ENTTYPE_CHARACTER].m_Count;
		if(Actors < MIN_INDEXED_COUNT || Actors > MAX_CLIENTS)
			return;
		const size_t Queries = World.m_PracticeGuns.Size() + Lists[ENTTYPE_PROJECTILE].m_Count + Lists[ENTTYPE_LASER].m_Count +
				       Lists[ENTTYPE_PICKUP].m_Count + Lists[ENTTYPE_PLASMA].m_Count + Lists[ENTTYPE_DRAGGER].m_Count +
				       (World.m_WorldConfig.m_PredictFreeze ? Lists[ENTTYPE_LIGHT].m_Count : 0);
		if(Queries >= MIN_BATCH_COUNT)
			World.m_pCharacterGrid = this;
	}
	~SCharacterGrid()
	{
		m_World.m_pCharacterGrid = nullptr;
		m_World.m_pCoreArea = nullptr;
	}

	bool Build()
	{
		auto &Index = m_Index.emplace();
		int Rank = 0;
		m_World.QueryEntities(ENTTYPE_CHARACTER, [&](CEntity *pEnt) {
			if(!std::isfinite(pEnt->m_ProximityRadius) || !Index.Include(Rank, pEnt->m_Pos))
				return false;
			m_MaxRadius = std::max(m_MaxRadius, pEnt->m_ProximityRadius);
			++Rank;
			return true;
		});
		if(static_cast<size_t>(Rank) == m_World.m_aEntities[ENTTYPE_CHARACTER].m_Count)
			return true;
		m_World.m_pCharacterGrid = nullptr;
		return false;
	}

	template<typename F>
	bool Query(vec2 From, vec2 To, float Radius, F &&Visit)
	{
		if(!m_Index && !Build())
			return false;
		// closest_point_on_line 使用 From + (To - From) * t，按同一表达式保留端点舍入。
		const vec2 End = mix(From, To, 1.0f);
		if(!CPlayerAreaIndex::InRange(From) || !CPlayerAreaIndex::InRange(End) || !std::isfinite(Radius))
			return false;
		const float Bound = std::max(1.0f, Radius + m_MaxRadius);
		const vec2 Min(std::min(From.x, End.x) - Bound, std::min(From.y, End.y) - Bound);
		const vec2 Max(std::max(From.x, End.x) + Bound, std::max(From.y, End.y) + Bound);
		const auto Candidates = m_Index->Query(Min, Max);
		if(!Candidates)
			return false;
		for(int Rank : *Candidates)
			if(!Visit(m_World.m_apQueryOrder[Rank]))
				break;
		return true;
	}

	void BeginPhysics()
	{
		// 实体查询按强弱顺序，角色核心按编号顺序，位置也可能因传送分离。重用存储，不借用旧的位号。
		m_World.m_pCharacterGrid = nullptr;
		const size_t Count = m_World.m_aEntities[ENTTYPE_CHARACTER].m_Count;
		if(Count < MIN_INDEXED_COUNT || Count > MAX_CLIENTS || !m_World.HasInternalCharacterIndex())
			return;
		auto &Index = m_Index.emplace();
		size_t Included = 0;
		for(int Id : m_World.m_CharacterIds)
		{
			const auto *pCore = m_World.m_Core.m_apCharacters[Id];
			auto *pCharacter = m_World.m_apCharacters[Id];
			// 保留登记编号顺序。预期的空物理槽不占空间索引，也不会让整群人回退到遍历。
			if(!pCharacter || pCore != pCharacter->PhysicsCore() || (pCore && !Index.Include(Id, pCore->m_Pos)))
				return;
			++Included;
		}
		if(Included == Count)
			m_World.m_pCoreArea = &Index;
	}
};

template<typename F>
void CGameWorld::QueryArea(int Type, vec2 From, vec2 To, float Radius, F &&Visit)
{
	if(Type != ENTTYPE_CHARACTER)
	{
		QueryEntities(Type, Visit);
		return;
	}
	// 死亡角色仍供回滚和镜头查询，但不得拦截弹道或占用队伍的爆炸名额。
	auto VisitAlive = [&](CEntity *pEntity) {
		return static_cast<CCharacter *>(pEntity)->IsPredictedDead() || Visit(pEntity);
	};
	if(!m_pCharacterGrid || !m_pCharacterGrid->Query(From, To, Radius, VisitAlive))
		QueryEntities(Type, VisitAlive);
}

template<typename F>
int CGameWorld::CollectRadiusHits(int Type, vec2 Pos, float Radius, int Max, F &&Emit)
{
	int Num = 0;
	QueryArea(Type, Pos, Pos, Radius, [&](CEntity *pEnt) {
		const float Distance = QmPhysics::DistanceInsideRadius(pEnt->m_Pos, Pos, Radius + pEnt->m_ProximityRadius);
		if(Distance < 0.0f)
			return true;
		Emit(Num, pEnt, Distance);
		return ++Num != Max;
	});
	return Num;
}

int CGameWorld::FindEntities(vec2 Pos, float Radius, CEntity **ppEnts, int Max, int Type)
{
	return CollectRadiusHits(Type, Pos, Radius, Max, [ppEnts](int Index, CEntity *pEnt, float) {
		if(ppEnts)
			ppEnts[Index] = pEnt;
	});
}

std::span<const CGameWorld::SCharacterHit> CGameWorld::FindCharacters(vec2 Pos, float Radius, SCharacterHit (&aHits)[MAX_CLIENTS])
{
	const int Count = CollectRadiusHits(ENTTYPE_CHARACTER, Pos, Radius, MAX_CLIENTS, [&](int Index, CEntity *pEnt, float Distance) {
		aHits[Index] = {static_cast<CCharacter *>(pEnt), Distance};
	});
	return {aHits, static_cast<size_t>(Count)};
}

CGameWorld::SCharacterHit CGameWorld::FindFirstCharacterInRadius(int ClientId, vec2 Pos, float Radius)
{
	if(ClientId < 0 || ClientId >= MAX_CLIENTS || m_aEntities[ENTTYPE_CHARACTER].m_Count > MAX_CLIENTS)
		return {};
	auto *pChar = static_cast<CCharacter *>(GetEntity(ClientId, ENTTYPE_CHARACTER));
	if(!pChar || pChar->IsPredictedDead())
		return {};
	const float Distance = QmPhysics::DistanceInsideRadius(pChar->m_Pos, Pos, Radius + pChar->m_ProximityRadius);
	return Distance >= 0.0f ? SCharacterHit{pChar, Distance} : SCharacterHit{};
}

void CGameWorld::SEntityList::BeginSnapshot() noexcept
{
	if(m_PendingRemoval == m_Count)
		return;
	if(m_PendingRemoval == 0)
		m_KeepToken = !m_KeepToken;
	else
	{
		// 未完成的快照或本地刚产生的弹体可能已经带删除标记，直接翻转会令它们复活。
		for(auto *pEnt = m_pFirst; pEnt; pEnt = pEnt->m_pNextTypeEntity)
			pEnt->m_KeepToken = !m_KeepToken;
	}
	m_PendingRemoval = m_Count;
}

void CGameWorld::SEntityList::Insert(CEntity *pEnt, bool Last) noexcept
{
	dbg_assert(!pEnt->m_InList, "Prediction entity already linked");
	const bool Keep = pEnt->m_KeepToken;
	m_PendingRemoval += !Keep;
	pEnt->m_SnapOffset -= m_SnapAdvance;
	pEnt->m_InList = true;
	pEnt->m_KeepToken = Keep ? m_KeepToken : !m_KeepToken;
	pEnt->m_pPrevTypeEntity = Last ? m_pLast : nullptr;
	pEnt->m_pNextTypeEntity = Last ? nullptr : m_pFirst;
	if(pEnt->m_pPrevTypeEntity)
		pEnt->m_pPrevTypeEntity->m_pNextTypeEntity = pEnt;
	else
		m_pFirst = pEnt;
	if(pEnt->m_pNextTypeEntity)
		pEnt->m_pNextTypeEntity->m_pPrevTypeEntity = pEnt;
	else
		m_pLast = pEnt;
	++m_Count;
	m_ReusableCount += pEnt->m_pStorage != nullptr;
}

void CGameWorld::SEntityList::Remove(CEntity *pEnt) noexcept
{
	if(pEnt->m_pPrevTypeEntity)
		pEnt->m_pPrevTypeEntity->m_pNextTypeEntity = pEnt->m_pNextTypeEntity;
	else
		m_pFirst = pEnt->m_pNextTypeEntity;
	if(pEnt->m_pNextTypeEntity)
		pEnt->m_pNextTypeEntity->m_pPrevTypeEntity = pEnt->m_pPrevTypeEntity;
	else
		m_pLast = pEnt->m_pPrevTypeEntity;
	pEnt->m_SnapOffset = pEnt->SnapTicks();
	if(--m_Count == 0)
		m_SnapAdvance = 0;
	m_ReusableCount -= pEnt->m_pStorage != nullptr;
	pEnt->m_InList = false;
	pEnt->m_KeepToken = pEnt->m_KeepToken == m_KeepToken;
	m_PendingRemoval -= !pEnt->m_KeepToken;
}

void CGameWorld::SpawnPlasma(int Id, const CLaserData &Data)
{
	InsertEntity(NewEntity<CPlasma>(Id, &Data));
}

void CGameWorld::SpawnPickup(int Id, const CPickupData &Data)
{
	InsertEntity(NewEntity<CPickup>(Id, &Data), true);
}

void CGameWorld::SpawnDragger(int Id, const CLaserData &Data)
{
	InsertEntity(NewEntity<CDragger>(Id, &Data));
}

void CGameWorld::SpawnDoor(int Id, const CLaserData &Data, bool GeometryOnly)
{
	std::unique_ptr<CDoor> pDoor(NewEntity<CDoor>(Id, &Data));
	if(GeometryOnly)
		pDoor->PrepareRenderGeometry();
	InsertEntity(pDoor.get());
	pDoor.release();
}

CPracticeLight *CGameWorld::SpawnLight(vec2 Position, float Rotation, int Length, int Layer, int Number)
{
	// 灯在构造期间已注册，不能再插入一次。
	return NewEntity<CPracticeLight>(Position, Rotation, Length, Layer, Number);
}

void CGameWorld::InsertEntity(CEntity *pEnt, bool Last)
{
	const int Type = pEnt->m_ObjType;
	if(Type == ENTTYPE_CHARACTER && pEnt->m_pGameWorld && pEnt->m_pGameWorld != this)
	{
		// 摘链仍保留角色编号，便于同世界重排。跨世界移交前必须解除原登记和反向挂接。
		auto *pChar = static_cast<CCharacter *>(pEnt);
		pEnt->m_pGameWorld->RemoveCharacter(pChar);
		pChar->m_Core.m_AttachedPlayers.clear();
	}
	// 单门跨世界移动时不能带走旧世界的发布权。整座世界的接管保留原有登记。
	if(Type == ENTTYPE_DOOR && pEnt->m_pGameWorld != this)
		static_cast<CDoor *>(pEnt)->m_DoorLine.Remove();
	InvalidateChildPrediction();
	pEnt->m_pGameWorld = this;
	m_aEntities[Type].Insert(pEnt, Last);
	if(Type == ENTTYPE_PICKUP && static_cast<CPickup *>(pEnt)->InDDNetTile())
		PickupStartedMoving(*static_cast<CPickup *>(pEnt));
	if(Type == ENTTYPE_DOOR)
		InvalidateDoorOrder();
	if(m_IndexedTypes[Type])
		LinkLookup(pEnt, Last);

	if(Type == ENTTYPE_CHARACTER)
	{
		InvalidateCharacterQueries();
		auto *pChar = static_cast<CCharacter *>(pEnt);
		RegisterCharacter(pChar);
		pChar->SetCoreWorld(this);
		// 快速练习会在快照之外补建本体或分身，不能等下一次 NetObjEnd。
		if(!m_ReadingSnapshot && !m_PendingHookLinks.empty())
			ResolvePendingHooks();
		LinkCharacterHook(*pChar);
	}
}

void CGameWorld::RemoveEntity(CEntity *pEnt)
{
	if(!pEnt->m_InList || pEnt->m_pGameWorld != this)
		return;

	for(CEntityIterator *pEntityIterator = m_pActiveIterator; pEntityIterator; pEntityIterator = pEntityIterator->m_pOuter)
	{
		dbg_assert(pEntityIterator->m_AllowEntityRemoval, "Removing entities not allowed with current iterator");
	}

	const int Type = pEnt->m_ObjType;
	if(m_IndexedTypes[Type])
		UnlinkLookup(pEnt);
	InvalidateChildPrediction();
	m_aEntities[Type].Remove(pEnt);
	if(Type == ENTTYPE_PICKUP && m_MovingPickupCount != 0)
	{
		if(m_aEntities[Type].m_Count)
			m_MovingPickupCount.reset();
		else
			m_MovingPickupCount = 0;
	}
	if(Type == ENTTYPE_DOOR)
		InvalidateDoorOrder();
	if(Type == ENTTYPE_CHARACTER)
	{
		InvalidateCharacterQueries();
		// 单独摘链保留 GetCharacterById，不能让按实体链查询命中该角色。
		if(GetCharacterById(pEnt->m_Id) == pEnt)
			m_CharacterIdsUnique = false;
	}

	// 规模缩小时退回直接遍历，启停阈值分离，避免在阈值附近反复建表。
	if(m_IndexedTypes[Type] && m_aEntities[Type].m_Count < MIN_BATCH_COUNT / 2)
	{
		for(CEntity *pRemaining = m_aEntities[Type].m_pFirst; pRemaining; pRemaining = pRemaining->m_pNextTypeEntity)
			UnlinkLookup(pRemaining);
		m_IndexedTypes[Type] = false;
	}

	// keep list traversing valid
	for(CEntityIterator *pEntityIterator = m_pActiveIterator; pEntityIterator; pEntityIterator = pEntityIterator->m_pOuter)
	{
		if(pEntityIterator->m_pPendingAge == pEnt)
			pEntityIterator->FinishDeferredAge();
		if(pEntityIterator->m_pNext == pEnt)
		{
			pEntityIterator->m_pNext = pEnt->m_pNextTypeEntity;
		}
	}

	pEnt->m_pNextTypeEntity = nullptr;
	pEnt->m_pPrevTypeEntity = nullptr;
	DetachEntityCopy(pEnt);
}

void CGameWorld::DetachEntityCopy(CEntity *pEnt)
{
	if(pEnt->m_pParent && pEnt->m_pParent->m_pChild == pEnt && m_IsValidCopy && m_pParent && m_pParent->m_pChild == this)
	{
		CEntity *pSource = pEnt->m_pParent;
		if(m_FastInputFork)
		{
			// 外推此前直接推进快照的子世界。分叉后仍把销毁时间写给原快照，
			// 不能污染常规末 tick，也不能给模拟中新生成的实体伪造快照身份。
			if(!m_pParent->m_IsValidCopy || !m_pParent->m_pParent || m_pParent->m_pParent->m_pChild != m_pParent ||
				!pSource->m_pParent || pSource->m_pParent->m_pChild != pSource)
				pSource = nullptr;
			else
				pSource = pSource->m_pParent;
		}
		if(pSource)
			pSource->SetDestroyTick(GameTick());
	}
	QmCopyLinks::Unlink(*pEnt);
}

void CGameWorld::ResetCharacterIndex()
{
	// 清空旧登记，包括未析构的原槽角色、摘链对象和快照中的重复编号。
	for(const int Id : m_CharacterIds)
	{
		m_apCharacters[Id] = nullptr;
		m_Core.m_apCharacters[Id] = nullptr;
	}
	m_CharacterIds.clear();
	m_CharacterIdsUnique = true;
}

void CGameWorld::RegisterCharacter(CCharacter *pChar)
{
	const int Id = pChar->GetCid();
	if(Id >= 0 && Id < MAX_CLIENTS)
	{
		if(m_apCharacters[Id])
			m_CharacterIdsUnique = false;
		m_apCharacters[Id] = pChar;
		m_CharacterIds.insert(Id);
		m_Core.m_apCharacters[Id] = pChar->PhysicsCore();
	}
	else
		m_CharacterIdsUnique = false;
}

void CGameWorld::LinkCharacterHook(CCharacter &Character)
{
	const int TargetId = Character.m_Core.HookedPlayer();
	if(TargetId == -1 || Character.IsPredictedDead())
		return;
	// 目标可能在另一份快照里才恢复。钩子编号不变时核心不会再次触发换钩。
	if(auto *pTarget = GetAliveCharacterById(TargetId))
		pTarget->m_Core.m_AttachedPlayers.insert(Character.GetCid());
	else
		m_PendingHookLinks.insert(Character.GetCid());
}

void CGameWorld::ResolvePendingHooks()
{
	const CClientIdSet Pending = std::exchange(m_PendingHookLinks, CClientIdSet{});
	for(const int Id : Pending)
	{
		// 同一编号可能在快照中重读、换钩或被移除，始终采用最终登记结果。
		if(auto *pChar = GetCharacterById(Id))
			LinkCharacterHook(*pChar);
	}
}

void CGameWorld::RemoveCharacter(CCharacter *pChar)
{
	int Id = pChar->GetCid();
	if(Id >= 0 && Id < MAX_CLIENTS)
	{
		// 临时匹配对象和未登记副本也会析构，只解除仍属于该对象的索引。
		if(m_apCharacters[Id] == pChar)
		{
			// 析构不会再走松钩输入。只移除本世界真实登记角色留下的挂接记录。
			if(auto *pTarget = GetCharacterById(pChar->m_Core.HookedPlayer()))
				pTarget->m_Core.m_AttachedPlayers.erase(Id);
			// 尚未松钩的角色保留自己的目标编号。若目标在下一次物理推进前重建，
			// 只按届时仍有效的正向关系恢复反向挂接。
			for(const int Hooker : pChar->m_Core.m_AttachedPlayers)
				m_PendingHookLinks.insert(Hooker);
			m_PendingHookLinks.erase(Id);
			m_apCharacters[Id] = nullptr;
			m_CharacterIds.erase(Id);
		}
		if(m_Core.m_apCharacters[Id] == &pChar->m_Core)
			m_Core.m_apCharacters[Id] = nullptr;
	}
}

void CGameWorld::RefreshStrongWeakOrder(CCharOrder &Order) const
{
	// 玩家按 ID 升序登记，同一强弱编号仍由最后一人覆盖。依次 GiveStrong 的最终前缀
	// 恰为强弱编号降序，其余玩家（包括被覆盖者）保持原来的相对顺序。
	std::array<int, MAX_CLIENTS> aByRank;
	CClientIdSet ReverseRanks;
	for(const int Id : m_CharacterIds)
	{
		const int Rank = m_apCharacters[Id]->GetStrongWeakId();
		if(Rank < 0 || Rank >= MAX_CLIENTS)
			continue;
		const int Reverse = MAX_CLIENTS - 1 - Rank;
		aByRank[Reverse] = Id;
		ReverseRanks.insert(Reverse);
	}

	CClientIdSet Promoted;
	size_t Count = 0;
	bool Changed = false;
	for(const int Reverse : ReverseRanks)
	{
		const int Id = aByRank[Reverse];
		Changed |= Order.m_Ids[Count++] != Id;
		Promoted.insert(Id);
	}
	if(!Changed)
		return;

	// 从尾部压紧未提升的玩家，写入不会覆盖尚未读到的编号。
	size_t Out = Order.m_Ids.size();
	for(size_t i = Out; i-- > 0;)
	{
		const int Id = Order.m_Ids[i];
		if(!Promoted.contains(Id))
			Order.m_Ids[--Out] = Id;
	}
	size_t First = 0;
	for(const int Reverse : ReverseRanks)
		Order.m_Ids[First++] = aByRank[Reverse];
}

void CCharOrder::DetectStrongHook(CGameWorld &World, CTeamsCore &Teams, int LocalId, int PrevTick, int Tick, const SHookPlayer &From, const SHookPlayer &To)
{
	// 和正常预测一样，跨越整秒或倒退的快照无法用于重放这段物理。
	const int64_t Steps = static_cast<int64_t>(Tick) - PrevTick;
	if(Steps <= 0 || Steps >= World.GameTickSpeed() || World.m_WorldConfig.m_NoWeakHookAndBounce || !World.Collision())
		return;
	if(From.m_Id == To.m_Id || From.m_Prev.m_HookedPlayer != To.m_Id || From.m_Cur.m_HookedPlayer != To.m_Id ||
		From.m_Prev.m_Direction != From.m_Cur.m_Direction || To.m_Prev.m_Direction != To.m_Cur.m_Direction)
		return;

	const CCharacter *pFrom = World.GetAliveCharacterById(From.m_Id);
	const CCharacter *pTo = World.GetAliveCharacterById(To.m_Id);
	if(!pFrom || !pTo)
		return;
	const int LastSample = std::min(m_aLastHookSample[To.m_Id], m_aLastHookSample[From.m_Id]);
	if(std::abs(static_cast<int64_t>(Tick) - LastSample) < World.GameTickSpeed() / 4)
		return;
	m_aLastHookSample[To.m_Id] = m_aLastHookSample[From.m_Id] = Tick;

	CClientIdSet Players;
	Players.insert(From.m_Id);
	Players.insert(To.m_Id);
	const vec2 ObservedVelocity(To.m_Cur.m_VelX / 256.0f, To.m_Cur.m_VelY / 256.0f);
	CQmAxiomQuadTimeScope QuadTime(World.Collision(), PrevTick, World.GameTickSpeed());
	const auto Error = [&](bool FromFirst) {
		CWorldCore Pair;
		CCharacterCore Hooker = pFrom->GetCore();
		CCharacterCore Target = pTo->GetCore();
		// 各自保留调校，按快照编号登记。先清理脱离世界的副本，再在临时世界内重建双向挂接。
		const auto Attach = [&](CCharacterCore &Core, int Id) {
			Core.SetHookedPlayer(-1);
			Core.m_AttachedPlayers.clear();
			Core.m_Id = Id;
			Core.SetCoreWorld(&Pair, World.Collision(), &Teams);
			Pair.m_apCharacters[Id] = &Core;
		};
		Attach(Hooker, From.m_Id);
		Attach(Target, To.m_Id);
		Hooker.Read(&From.m_Prev);
		Target.Read(&To.m_Prev);

		CCharacterCore &First = FromFirst ? Hooker : Target;
		CCharacterCore &Second = FromFirst ? Target : Hooker;
		for(int Step = PrevTick; Step < Tick; ++Step)
		{
			World.Collision()->SetQmAxiomQuadTick(Step + 1, World.GameTickSpeed());
			First.Tick(false, true, Players);
			Second.Tick(false, true, Players);
			Hooker.Move(Players);
			Hooker.Quantize();
			Target.Move(Players);
			Target.Quantize();
		}
		return distance(Target.m_Vel, ObservedVelocity);
	};

	// 强者在物理链中后执行。先试与当前判断相反的顺序，只有吻合快照时才复算原顺序。
	const bool FromStrong = HasStrongAgainst(From.m_Id, To.m_Id);
	if(Error(FromStrong) < 0.0001f && Error(!FromStrong) > 0.07f)
	{
		if(To.m_Id == LocalId)
		{
			if(FromStrong)
				GiveWeak(From.m_Id);
			else
				GiveStrong(From.m_Id);
		}
		else if(FromStrong)
			GiveStrong(To.m_Id);
		else
			GiveWeak(To.m_Id);
	}
}

void CGameWorld::ReorderCharacters(const CCharOrder &Order)
{
	InvalidateChildPrediction();
	SEntityList &List = m_aEntities[ENTTYPE_CHARACTER];
	// 正常快照中每个角色恰好出现一次。先收集完整顺序，避免一边摘链一边重建索引。
	if(m_CharacterIdsUnique && !m_IndexedTypes[ENTTYPE_CHARACTER] && !m_pActiveIterator && List.m_Count)
	{
		InvalidateCharacterQueries();
		std::bitset<MAX_CLIENTS> Seen;
		size_t Count = 0;
		for(size_t i = Order.m_Ids.size(); i-- > 0;)
		{
			const int Id = Order.m_Ids[i];
			CCharacter *pChar = GetCharacterById(Id);
			if(!pChar)
				continue;
			if(Seen[Id])
			{
				Count = 0;
				break;
			}
			Seen[Id] = true;
			m_apQueryOrder[Count++] = pChar;
		}
		if(Count == List.m_Count)
		{
			List.m_pFirst = m_apQueryOrder[0];
			List.m_pLast = m_apQueryOrder[Count - 1];
			// 按原摘链次序解除父子关系，保留父世界记录的销毁 tick。
			for(size_t i = Count; i-- > 0;)
			{
				auto *pChar = static_cast<CCharacter *>(m_apQueryOrder[i]);
				DetachEntityCopy(pChar);
				pChar->m_pPrevTypeEntity = i ? m_apQueryOrder[i - 1] : nullptr;
				pChar->m_pNextTypeEntity = i + 1 < Count ? m_apQueryOrder[i + 1] : nullptr;
				pChar->m_Core.SetCoreWorld(&m_Core, m_pCollision, &m_Teams);
			}
			m_QueryOrderValid = true;
			return;
		}
	}

	// 非完整顺序、重复角色或嵌套迭代时，逐个移动以维护其余角色和迭代位置。
	for(int Id : Order.m_Ids)
		if(CCharacter *pChar = GetCharacterById(Id))
		{
			RemoveEntity(pChar);
			InsertEntity(pChar);
		}
}

void CGameWorld::RemoveEntities()
{
	// 标记只统计数量。实际销毁仍按类型和主链顺序进行，保留嵌套迭代时的摘链语义。
	for(const SEntityList &List : m_aEntities)
	{
		if(!List.m_PendingRemoval)
			continue;
		CEntityIterator Iterator(this, List.m_pFirst);
		Iterator.AllowEntityRemoval();
		while(List.m_PendingRemoval)
		{
			CEntity *pEnt = Iterator.Next();
			if(!pEnt)
				break;
			if(pEnt->m_KeepToken != List.m_KeepToken)
				pEnt->Destroy();
		}
	}
}

void CGameWorld::InitSwitchers(int Highest)
{
	InvalidateChildPrediction();
	m_Core.InitSwitchers(Highest);
	m_SwitchTimeline.Reset(Switchers().size());
}

std::vector<SSwitchers> &CGameWorld::EditSwitchers()
{
	InvalidateChildPrediction();
	m_SwitchTimeline.Invalidate();
	return m_Core.m_vSwitchers;
}

void CGameWorld::ApplySwitchState(int Number, int Team, bool Open, int EndTick)
{
	if(Number < 0 || static_cast<size_t>(Number) >= Switchers().size() || Team < 0 || Team >= NUM_DDRACE_TEAMS)
		return;
	const int Type = Open ? (EndTick ? TILE_SWITCHTIMEDOPEN : TILE_SWITCHOPEN) : (EndTick ? TILE_SWITCHTIMEDCLOSE : TILE_SWITCHCLOSE);
	if(m_SwitchTimeline.Write(m_Core.m_vSwitchers, Number, Team, Type, EndTick, Switchers()[Number].m_aLastUpdateTick[Team]))
		InvalidateChildPrediction();
}

bool CGameWorld::TrySetSwitchState(int Number, int Team, int Type, int Delay)
{
	if(Number <= 0 || static_cast<size_t>(Number) >= Switchers().size() || Team < 0 || Team >= NUM_DDRACE_TEAMS)
		return false;
	const bool Timed = Type == TILE_SWITCHTIMEDOPEN || Type == TILE_SWITCHTIMEDCLOSE;
	if(!Timed && Type != TILE_SWITCHOPEN && Type != TILE_SWITCHCLOSE)
		return false;
	int EndTick = 0;
	if(Timed)
	{
		if(Delay < 0)
			return false;
		const int64_t Deadline = static_cast<int64_t>(GameTick()) + 1 + static_cast<int64_t>(Delay) * GameTickSpeed();
		if(Deadline < std::numeric_limits<int>::min() || Deadline > std::numeric_limits<int>::max())
			return false;
		EndTick = static_cast<int>(Deadline);
	}
	// 完整期限与索引检查后才发布，失败不留下仅改变开闭状态的半次更新。
	InvalidateChildPrediction();
	m_SwitchTimeline.Write(m_Core.m_vSwitchers, Number, Team, Type, EndTick, GameTick());
	return true;
}

void CGameWorld::Tick()
{
	CQmAxiomQuadTimeScope QuadTime(m_pCollision, GameTick(), GameTickSpeed());
	// 非角色实体只查强弱顺序。角色阶段重建为核心坐标，随本轮移动增量补入。
	SCharacterGrid Grid(*this);
	// 服务端把新炮弹插在地图激光之前。解冻弹与光束同拍命中时，先解冻再由光束冻结。
	static constexpr int s_aTickOrder[] = {
		ENTTYPE_PROJECTILE, ENTTYPE_LASER, ENTTYPE_PLASMA, ENTTYPE_DOOR, ENTTYPE_DRAGGER,
		ENTTYPE_LIGHT, ENTTYPE_GUN, ENTTYPE_PICKUP, ENTTYPE_FLAG, ENTTYPE_CHARACTER};
	static_assert(std::size(s_aTickOrder) == NUM_ENTTYPES);
	for(int i : s_aTickOrder)
	{
		// 旧炮弹先移动，新炮弹只在发射点入链，下一 tick 才第一次移动。
		if(i == ENTTYPE_PICKUP && m_PracticeGuns.Size())
			m_PracticeGuns.Tick(*this);
		if(i == ENTTYPE_CHARACTER)
			Grid.BeginPhysics();
		const auto &List = m_aEntities[i];
		if(!List.m_pFirst)
			continue;
		if(List.m_Count == List.m_ReusableCount)
		{
			if(!gs_aEntityPhases[i].m_Tick)
				continue;
			if(i == ENTTYPE_PICKUP)
			{
				CPickup::TickBatch(*this, List.m_pFirst);
				continue;
			}
		}
		// It's important to call PreTick() and Tick() after each other.
		// If we call PreTick() before, and Tick() after other entities have been processed, it causes physics changes such as a stronger shotgun or grenade.
		if(m_WorldConfig.m_NoWeakHookAndBounce && i == ENTTYPE_CHARACTER)
		{
			CEntityIterator Iterator(this, m_aEntities[ENTTYPE_CHARACTER].m_pFirst);
			Iterator.AllowEntityRemoval();
			while(CCharacter *pCharacter = static_cast<CCharacter *>(Iterator.Next()))
			{
				pCharacter->PreTick();
			}
		}

		CEntityIterator Iterator(this, List.m_pFirst);
		Iterator.AllowEntityRemoval();
		while(CEntity *pEnt = Iterator.Next())
		{
			pEnt->Tick();
		}
	}

	for(int Type = 0; Type < NUM_ENTTYPES; ++Type)
	{
		auto &List = m_aEntities[Type];
		if(!List.m_pFirst)
			continue;
		// 空延迟回调只需整链推进一次年龄。外部派生对象和达到计数上限的链仍逐个结算。
		if(!gs_aEntityPhases[Type].m_Deferred && List.m_ReusableCount == List.m_Count && List.m_SnapAdvance < std::numeric_limits<int>::max())
		{
			++List.m_SnapAdvance;
			continue;
		}
		// 外部实体可在延迟回调中改写角色位置。此后整轮使用直接查询。
		if(Type != ENTTYPE_CHARACTER && (gs_aEntityPhases[Type].m_Deferred || List.m_ReusableCount != List.m_Count))
			m_pCoreArea = nullptr;
		CEntityIterator Iterator(this, List.m_pFirst);
		Iterator.AllowEntityRemoval();
		while(CEntity *pEnt = Iterator.Next())
		{
			Iterator.m_pPendingAge = pEnt;
			pEnt->TickDeferred();
			Iterator.FinishDeferredAge();
		}
	}

	RemoveEntities();

	m_SwitchTimeline.Advance(m_Core.m_vSwitchers, GameTick());
	OnModified();
}

CCharacter *CGameWorld::IntersectCharacter(vec2 Pos0, vec2 Pos1, float Radius, vec2 &NewPos, const CCharacter *pNotThis, int CollideWith, const CCharacter *pThisOnly)
{
	return (CCharacter *)IntersectEntity(Pos0, Pos1, Radius, ENTTYPE_CHARACTER, NewPos, pNotThis, CollideWith, pThisOnly);
}

template<typename F>
void CGameWorld::QueryLine(int Type, vec2 From, vec2 To, float Radius, const CEntity *pNotThis, const CEntity *pThisOnly, F &&Emit)
{
	if(From == To || (pThisOnly && pThisOnly == pNotThis))
		return;
	QueryArea(Type, From, To, Radius, [&](CEntity *pEntity) {
		if(pEntity == pNotThis || (pThisOnly && pEntity != pThisOnly))
			return true;
		vec2 Contact;
		if(closest_point_on_line(From, To, pEntity->m_Pos, Contact) &&
			QmPhysics::DistanceInsideRadius(pEntity->m_Pos, Contact, pEntity->m_ProximityRadius + Radius) >= 0.0f)
			Emit(pEntity, Contact);
		return pThisOnly == nullptr;
	});
}

CEntity *CGameWorld::IntersectEntity(vec2 Pos0, vec2 Pos1, float Radius, int Type, vec2 &NewPos, const CEntity *pNotThis, int CollideWith, const CEntity *pThisOnly)
{
	float ClosestLen = 0.0f;
	CEntity *pClosest = nullptr;
	QueryLine(Type, Pos0, Pos1, Radius, pNotThis, pThisOnly, [&](CEntity *pEntity, vec2 IntersectPos) {
		// 只有可能刷新最短命中的候选需要检查队伍。没有几何命中时也不必计算初始长度。
		const float Len = distance(Pos0, IntersectPos);
		const float Limit = pClosest ? ClosestLen : distance(Pos0, Pos1) * 100.0f;
		if(Len < Limit && (CollideWith == -1 || pEntity->CanCollide(CollideWith)))
		{
			NewPos = IntersectPos;
			ClosestLen = Len;
			pClosest = pEntity;
		}
	});
	return pClosest;
}

void CGameWorld::FreezeCharactersAlongLine(vec2 From, vec2 To, int SwitchNumber)
{
	if(!m_WorldConfig.m_PredictFreeze)
		return;
	const auto &vSwitchers = Switchers();
	if(SwitchNumber > 0 && static_cast<size_t>(SwitchNumber) >= vSwitchers.size())
		return;
	// 冻结只更改角色计时，不改位置、队伍或实体链。按主链顺序处理全部命中。
	QueryLine(ENTTYPE_CHARACTER, From, To, 0.0f, nullptr, nullptr, [&](CEntity *pEnt, vec2) {
		auto *pChar = static_cast<CCharacter *>(pEnt);
		if(SwitchNumber > 0)
		{
			const int Team = pChar->Team();
			if(Team < 0 || Team >= NUM_DDRACE_TEAMS || !vSwitchers[SwitchNumber].m_aStatus[Team])
				return;
		}
		pChar->Freeze();
	});
}

void CGameWorld::ReleaseHooked(int ClientId)
{
	CEntityIterator Iterator(this, m_aEntities[ENTTYPE_CHARACTER].m_pFirst);
	while(CCharacter *pChr = static_cast<CCharacter *>(Iterator.Next()))
	{
		if(pChr->Core()->HookedPlayer() == ClientId && !pChr->IsSuper())
		{
			pChr->ReleaseHook();
		}
	}
}

size_t CGameWorld::LookupSlot(int Id, int Type)
{
	return (static_cast<unsigned>(Id) + static_cast<unsigned>(Type) * 137U) % NUM_LOOKUP_SLOTS;
}

void CGameWorld::LinkLookup(CEntity *pEnt, bool Last)
{
	CEntity **ppNext = &m_apLookup[LookupSlot(pEnt->m_Id, pEnt->m_ObjType)];
	if(Last)
		while(*ppNext)
			ppNext = &(*ppNext)->m_pNextLookup;
	pEnt->m_pNextLookup = *ppNext;
	*ppNext = pEnt;
}

void CGameWorld::UnlinkLookup(CEntity *pEnt)
{
	CEntity **ppNext = &m_apLookup[LookupSlot(pEnt->m_Id, pEnt->m_ObjType)];
	while(*ppNext != pEnt)
	{
		dbg_assert(*ppNext, "Missing entity in world lookup");
		ppNext = &(*ppNext)->m_pNextLookup;
	}
	*ppNext = pEnt->m_pNextLookup;
	pEnt->m_pNextLookup = nullptr;
}

CEntity *CGameWorld::FindIndexed(int Id, int Type)
{
	if(!m_IndexedTypes[Type])
	{
		if(m_IndexedTypes.none())
			m_apLookup.fill(nullptr);
		// 各类型共享槽位，只索引实际查询的类型，相同类型和 ID 的先后顺序与主链一致。
		for(CEntity *pEnt = m_aEntities[Type].m_pLast; pEnt; pEnt = pEnt->m_pPrevTypeEntity)
			LinkLookup(pEnt, false);
		m_IndexedTypes[Type] = true;
	}
	for(CEntity *pEnt = m_apLookup[LookupSlot(Id, Type)]; pEnt; pEnt = pEnt->m_pNextLookup)
		if(pEnt->m_ObjType == Type && pEnt->m_Id == Id)
			return pEnt;
	return nullptr;
}

CEntity *CGameWorld::GetEntity(int Id, int EntityType)
{
	dbg_assert(EntityType >= 0 && EntityType < NUM_ENTTYPES, "Invalid EntityType: %d", EntityType);
	if(EntityType < 0 || EntityType >= NUM_ENTTYPES)
		return nullptr;
	if(EntityType == ENTTYPE_CHARACTER && m_CharacterIdsUnique)
		return GetCharacterById(Id);
	if(m_IndexedTypes[EntityType] || m_aEntities[EntityType].m_Count >= MIN_INDEXED_COUNT)
		return FindIndexed(Id, EntityType);
	for(CEntity *pEnt = m_aEntities[EntityType].m_pFirst; pEnt; pEnt = pEnt->m_pNextTypeEntity)
		if(pEnt->m_Id == Id)
			return pEnt;
	return nullptr;
}

void CGameWorld::CreateExplosion(vec2 Pos, int Owner, int Weapon, bool NoDamage, int ActivatedTeam, CClientMask Mask, int Id, EExplosionOrigin Origin)
{
	if(Owner < 0 && m_WorldConfig.m_IsSolo && !(Weapon == WEAPON_SHOTGUN && m_WorldConfig.m_IsDDRace))
		return;

	if(m_WorldConfig.m_IsDDRace && m_WorldConfig.m_PredictDDRace)
	{
		// vanilla has different projectile physics
		CreatePredictedExplosionEvent(Pos, Id, Owner, Origin);
	}

	constexpr float Radius = 135.0f;
	constexpr float InnerRadius = 48.0f;
	SCharacterHit aHits[MAX_CLIENTS];
	const auto Hits = FindCharacters(Pos, Radius, aHits);
	if(Hits.empty())
		return;
	// 同次爆炸只改变速度、受击记录和预测干扰标记，发射者的区域与命中权限保持不变。
	// 服务器保留原发射者的调参区，但死亡后按无存活角色处理命中权限。
	auto *pSource = GetCharacterById(Owner);
	const float Strength = pSource ? pSource->GetTuning(pSource->CurrentTuneZone())->m_ExplosionStrength : GlobalTuning()->m_ExplosionStrength;
	auto *pOwnerChar = GetAliveCharacterById(Owner);
	const bool CanHitOthers = pOwnerChar ? !pOwnerChar->GrenadeHitDisabled() : g_Config.m_SvHit;
	const bool LimitPerTeam = !CanHitOthers || NoDamage;
	CClientIdSet HitTeams;
	for(const auto &Hit : Hits)
	{
		auto *pChar = Hit.m_pCharacter;
		const float Falloff = 1 - std::clamp((Hit.m_Distance - InnerRadius) / (Radius - InnerRadius), 0.0f, 1.0f);
		const float Dmg = Strength * Falloff;
		if(!(int)Dmg || (!CanHitOthers && !NoDamage && Owner != pChar->GetCid()))
			continue;
		if(Owner != -1 && !pChar->CanCollide(Owner))
			continue;
		if(Owner == -1 && ActivatedTeam != -1 && pChar->Team() != ActivatedTeam)
			continue;

		// 与服务端一致，机关爆炸按实体顺序给每队的首名合格角色施力，超级玩家不占名额。
		if(LimitPerTeam)
		{
			const int Team = pChar->Team();
			if(Team < 0 || Team >= MAX_CLIENTS || Team == m_Teams.TeamSuper() || HitTeams.contains(Team))
				continue;
			HitTeams.insert(Team);
		}

		const vec2 ForceDir = Hit.m_Distance != 0.0f ? Hit.NormalizeOffset(pChar->m_Pos - Pos) : vec2(0, 1);
		pChar->TakeDamage(ForceDir * Dmg * 2, (int)Dmg, Owner, Weapon);
		if(pOwnerChar)
			pOwnerChar->AntiPingInterference(pChar->GetCid());
	}
}

bool CGameWorld::IsLocalTeam(int OwnerId) const
{
	return OwnerId == -1 || (OwnerId >= 0 && OwnerId < MAX_CLIENTS && m_LocalClientId >= 0 && m_LocalClientId < MAX_CLIENTS &&
					m_Teams.CanCollide(m_LocalClientId, OwnerId));
}

void CGameWorld::NetObjBegin(const CTeamsCore &Teams, int LocalClientId)
{
	m_SnapshotUpdateFailed = false;
	m_ReadingSnapshot = true;
	m_PendingHookLinks.clear();
	m_Teams = Teams;
	m_LocalClientId = LocalClientId;

	for(auto &List : m_aEntities)
		List.BeginSnapshot();
	OnModified();
}

void CGameWorld::NetCharAdd(int ObjId, CNetObj_Character *pCharObj, CNetObj_DDNetCharacter *pExtended, int GameTeam, bool IsLocal, bool ForceAdd)
try
{
	if(m_SnapshotUpdateFailed || ObjId < 0 || ObjId >= MAX_CLIENTS || (!ForceAdd && !IsLocalTeam(ObjId)))
		return;

	if(auto *pChar = static_cast<CCharacter *>(GetEntity(ObjId, ENTTYPE_CHARACTER)))
	{
		pChar->Read(pCharObj, pExtended, IsLocal);
		LinkCharacterHook(*pChar);
		pChar->Keep();
		pChar->m_GameTeam = GameTeam;
	}
	else
	{
		std::unique_ptr<CCharacter> pNewChar(NewEntity<CCharacter>(ObjId, pCharObj, pExtended));
		// 第一份快照没有可沿用的输入，构造时仍从快照恢复按键，首次物理交互前登记本地身份。
		pNewChar->m_IsLocal = IsLocal;
		pNewChar->m_GameTeam = GameTeam;
		InsertEntity(pNewChar.get());
		pNewChar.release();
	}
}
catch(const std::bad_alloc &)
{
	m_SnapshotUpdateFailed = true;
}

void CGameWorld::NetObjAdd(int ObjId, int ObjType, const void *pObjData, const CNetObj_EntityEx *pDataEx)
try
{
	if(m_SnapshotUpdateFailed)
		return;
	if((ObjType == NETOBJTYPE_PROJECTILE || ObjType == NETOBJTYPE_DDRACEPROJECTILE || ObjType == NETOBJTYPE_DDNETPROJECTILE) && m_WorldConfig.m_PredictWeapons)
		NetObjAdd(ObjId, ExtractProjectileInfo(ObjType, pObjData, this, pDataEx));
	else if((ObjType == NETOBJTYPE_PICKUP || ObjType == NETOBJTYPE_DDNETPICKUP) && m_WorldConfig.m_PredictWeapons)
		NetObjAdd(ObjId, ExtractPickupInfo(ObjType, pObjData, pDataEx));
	else if(ObjType == NETOBJTYPE_LASER || ObjType == NETOBJTYPE_DDNETLASER)
		NetObjAdd(ObjId, ExtractLaserInfo(ObjType, pObjData, this, pDataEx));
}
catch(const std::bad_alloc &)
{
	m_SnapshotUpdateFailed = true;
}

template<typename T, typename TData>
T *CGameWorld::ClaimLocalMatch(int Type, int Id, const TData &Data, bool IdInUse)
{
	// 调用方已经查过快照 ID。未认领的发射物共用 -1，命中时沿同一游标摘下，
	// 不再从槽头重复查找。小规模世界只遍历主链，不额外建立索引。
	const bool Indexed = m_IndexedTypes[Type];
	CEntity **ppNext = Indexed ? &m_apLookup[LookupSlot(-1, Type)] : &m_aEntities[Type].m_pFirst;
	while(CEntity *pEnt = *ppNext)
	{
		if(pEnt->m_ObjType != Type || pEnt->m_Id != -1 || !static_cast<T *>(pEnt)->Match(Data))
		{
			ppNext = Indexed ? &pEnt->m_pNextLookup : &pEnt->m_pNextTypeEntity;
			continue;
		}
		if(Indexed && Id != -1)
		{
			*ppNext = pEnt->m_pNextLookup;
			CEntity **ppDestination = &m_apLookup[LookupSlot(Id, Type)];
			// 只有真正重复的 ID 才需寻找前驱。哈希碰撞不影响其他 ID 的相对顺序。
			if(IdInUse)
				for(CEntity *pPrev = pEnt->m_pPrevTypeEntity; pPrev; pPrev = pPrev->m_pPrevTypeEntity)
					if(pPrev->m_Id == Id)
					{
						ppDestination = &pPrev->m_pNextLookup;
						break;
					}
			pEnt->m_pNextLookup = *ppDestination;
			*ppDestination = pEnt;
		}
		InvalidateChildPrediction();
		pEnt->m_Id = Id;
		return static_cast<T *>(pEnt);
	}
	return nullptr;
}

void CGameWorld::NetObjAdd(int ObjId, const CProjectileData &Data)
try
{
	if(m_SnapshotUpdateFailed || !m_WorldConfig.m_PredictWeapons || !Data.HasValidStart() || !IsLocalTeam(Data.m_Owner))
		return;
	// 跳过球类模式中借用手榴弹表示的球。
	if(Data.m_Type != WEAPON_SHOTGUN && absolute(length(Data.m_StartVel) - 1.f) > 0.02f)
		return;
	auto *pExisting = static_cast<CProjectile *>(GetEntity(ObjId, ENTTYPE_PROJECTILE));
	if(pExisting && pExisting->Match(Data))
	{
		pExisting->Keep();
		if(pExisting->m_InferredOwner && Data.m_ExtraInfo)
		{
			pExisting->m_Owner = Data.m_Owner;
			pExisting->m_InferredOwner = false;
		}
		if(pExisting->m_Type == WEAPON_SHOTGUN && m_WorldConfig.m_IsDDRace)
			pExisting->m_LifeSpan = pExisting->CalcLifeSpan();
		return;
	}

	int Owner = -1;
	if(!Data.m_ExtraInfo)
	{
		if(auto *pLocal = ClaimLocalMatch<CProjectile>(ENTTYPE_PROJECTILE, ObjId, Data, pExisting != nullptr))
		{
			pLocal->Keep();
			return;
		}
		// 无扩展数据的新发射物仍按同一距离、强弱顺序和时间窗口推断唯一发射者。
		if(static_cast<int64_t>(Data.m_StartTick) >= static_cast<int64_t>(GameTick()) - 4)
		{
			const vec2 NetPos = Data.m_StartPos - normalize(Data.m_StartVel) * CCharacterCore::PhysicalSize() * 0.75;
			const bool Prev = (static_cast<int64_t>(GameTick()) - Data.m_StartTick) > 1;
			float First = 200.0f, Second = 200.0f;
			CCharacter *pClosest = nullptr;
			QueryEntities(ENTTYPE_CHARACTER, [&](CEntity *pEnt) {
				auto *pChar = static_cast<CCharacter *>(pEnt);
				if(pChar->IsPredictedDead())
					return true;
				const float Squared = distance_squared(Prev ? pChar->m_PrevPrevPos : pChar->m_PrevPos, NetPos);
				if(Squared > Second * Second)
					return true;
				const float Dist = std::sqrt(Squared);
				if(Dist < First)
				{
					Second = First;
					pClosest = pChar;
					First = Dist;
				}
				else if(Dist < Second)
					Second = Dist;
				// 次近距离只能缩小，低于唯一性门槛后，后续玩家不可能消除歧义。
				return Second > 2.f * 1.2f;
			});
			if(pClosest && std::max(First, 2.f) * 1.2f < Second)
				Owner = pClosest->m_Id;
		}
	}
	auto *pNew = NewEntity<CProjectile>(ObjId, &Data);
	if(!Data.m_ExtraInfo)
	{
		pNew->m_Owner = Owner;
		pNew->m_InferredOwner = Owner >= 0;
	}
	InsertEntity(pNew);
}
catch(const std::bad_alloc &)
{
	m_SnapshotUpdateFailed = true;
}

void CGameWorld::NetObjAdd(int ObjId, const CPickupData &Data)
try
{
	if(m_SnapshotUpdateFailed || !m_WorldConfig.m_PredictWeapons || (Data.m_Flags & PICKUPFLAG_NO_PREDICT) || !Data.HasValidPosition())
		return;
	auto *pPickup = static_cast<CPickup *>(GetEntity(ObjId, ENTTYPE_PICKUP));
	if(pPickup && pPickup->Match(Data))
	{
		pPickup->Read(Data);
		pPickup->Keep();
		return;
	}
	SpawnPickup(ObjId, Data);
}
catch(const std::bad_alloc &)
{
	m_SnapshotUpdateFailed = true;
}

void CGameWorld::NetObjAdd(int ObjId, const CLaserData &Data, const CLaserData *pPrevious)
try
{
	if(m_SnapshotUpdateFailed || !Data.HasValidPositions() || !IsLocalTeam(Data.m_Owner) || !Data.m_Predict)
		return;
	if(!(Data.m_Type == LASERTYPE_DOOR ? m_WorldConfig.m_PredictTiles : m_WorldConfig.m_PredictWeapons))
		return;
	if(Data.m_Type == LASERTYPE_RIFLE || Data.m_Type == LASERTYPE_SHOTGUN || Data.m_Type < 0)
	{
		auto *pLaser = static_cast<CLaser *>(GetEntity(ObjId, ENTTYPE_LASER));
		if(!pLaser || !pLaser->Match(Data))
		{
			pLaser = ClaimLocalMatch<CLaser>(ENTTYPE_LASER, ObjId, Data, pLaser != nullptr);
			if(!pLaser)
				return;
		}
		pLaser->Keep();
		if(distance(Data.m_From, Data.m_To) < distance(pLaser->m_From, pLaser->m_Pos) - 2.f)
		{
			// 激光比预测提前结束，截断后续反射。
			pLaser->m_Energy = 0.f;
			pLaser->m_Pos = Data.m_To;
		}
	}
	else if(Data.m_Type == LASERTYPE_DRAGGER)
	{
		if(CDragger::StrengthForSubtype(Data.m_Subtype) <= 0)
			return;
		auto *pDragger = static_cast<CDragger *>(GetEntity(ObjId, ENTTYPE_DRAGGER));
		if(pDragger && pDragger->Match(Data))
		{
			pDragger->Keep();
			pDragger->Read(&Data);
			return;
		}
		SpawnDragger(ObjId, Data);
	}
	else if(Data.m_Type == LASERTYPE_DOOR)
	{
		auto *pDoor = static_cast<CDoor *>(GetEntity(ObjId, ENTTYPE_DOOR));
		if(pDoor && pDoor->Match(Data))
		{
			pDoor->Keep();
			pDoor->Read(&Data);
			return;
		}
		SpawnDoor(ObjId, Data, false);
	}
	else if(Data.m_Type == LASERTYPE_PLASMA)
	{
		auto *pPlasma = static_cast<CPlasma *>(GetEntity(ObjId, ENTTYPE_PLASMA));
		if(!GetAliveCharacterById(Data.m_Owner))
		{
			if(pPlasma)
				pPlasma->Reset();
			return;
		}
		if(pPlasma && pPlasma->MatchesSnapshot(Data))
		{
			pPlasma->Keep();
			pPlasma->ReadSnapshot(Data, pPrevious);
			return;
		}
		auto *pNew = NewEntity<CPlasma>(ObjId, &Data);
		pNew->ReadSnapshot(Data, pPrevious);
		if(pPlasma)
			pPlasma->Reset();
		InsertEntity(pNew);
	}
}
catch(const std::bad_alloc &)
{
	m_SnapshotUpdateFailed = true;
}

void CGameWorld::InvalidateDoorOrder() noexcept
{
	// 一批增删只在第一次解除旧链接，防止被摘下的门仍借用其他门的地址。
	while(m_pDoorOrder)
		m_pDoorOrder = std::exchange(m_pDoorOrder->m_pCollisionNext, nullptr);
}

void CGameWorld::ResetDoorCollision(int TickSpeed)
{
	if(!Collision())
		return;
	auto *pFirst = static_cast<CDoor *>(m_aEntities[ENTTYPE_DOOR].m_pFirst);
	// 空世界也要撤销上一批门，但不会为此切换地图动画或扫描整张地图。
	CQmAxiomQuadTimeScope QuadTime(pFirst && TickSpeed > 0 ? Collision() : nullptr, GameTick(), TickSpeed);
	CCollision::CDoorUpdate Update(*Collision());
	if(!pFirst)
		return;
	if(!pFirst->NextEntity())
	{
		pFirst->PublishCollision(Update);
		return;
	}

	// 检查当前排序键，保留同格覆盖关系。登记顺序和实际覆盖均未变时不重写地图。
	bool Reorder = m_pDoorOrder == nullptr;
	bool Sorted = true;
	CDoor *pPrevious = nullptr;
	for(auto *pDoor = pFirst; pDoor; pDoor = static_cast<CDoor *>(pDoor->NextEntity()))
	{
		const int Index = QmCollision::CanRoundPosition(pDoor->m_Pos) ? Collision()->GetPureMapIndex(pDoor->m_Pos) : -1;
		const int64_t Key = static_cast<int64_t>(Index) * 2 + (pDoor->m_Number > 0);
		Reorder |= pDoor->m_CollisionKey != Key;
		pDoor->m_CollisionKey = Key;
		if(pPrevious && pPrevious->m_CollisionKey > Key)
			Sorted = false;
		pPrevious = pDoor;
	}

	const auto Sort = [](auto &&Self, CDoor *pList) -> CDoor * {
		if(!pList || !pList->m_pCollisionNext)
			return pList;
		CDoor *pSlow = pList;
		CDoor *pFast = pList->m_pCollisionNext;
		while(pFast && pFast->m_pCollisionNext)
		{
			pSlow = pSlow->m_pCollisionNext;
			pFast = pFast->m_pCollisionNext->m_pCollisionNext;
		}
		CDoor *pRight = pSlow->m_pCollisionNext;
		pSlow->m_pCollisionNext = nullptr;
		CDoor *pLeft = Self(Self, pList);
		pRight = Self(Self, pRight);
		CDoor *pMerged = nullptr;
		CDoor **ppNext = &pMerged;
		while(pLeft && pRight)
		{
			// 相同键先取左侧，维持原 stable_sort 的稳定性。
			CDoor *&pChosen = pLeft->m_CollisionKey <= pRight->m_CollisionKey ? pLeft : pRight;
			*ppNext = pChosen;
			pChosen = pChosen->m_pCollisionNext;
			ppNext = &(*ppNext)->m_pCollisionNext;
		}
		*ppNext = pLeft ? pLeft : pRight;
		return pMerged;
	};
	if(Reorder)
	{
		// 增删和换序使链头失效。即使排序键相同，也必须按新主链重新处理并列项。
		for(auto *pDoor = pFirst; pDoor; pDoor = pDoor->m_pCollisionNext)
			pDoor->m_pCollisionNext = static_cast<CDoor *>(pDoor->NextEntity());
		m_pDoorOrder = Sorted ? pFirst : Sort(Sort, pFirst);
	}
	for(auto *pDoor = m_pDoorOrder; pDoor; pDoor = pDoor->m_pCollisionNext)
		pDoor->PublishCollision(Update);
}

bool CGameWorld::NetObjEnd()
{
	m_ReadingSnapshot = false;
	m_PlasmaSnapshot = {};
	if(m_SnapshotUpdateFailed)
	{
		// 角色和实体可能已经部分更新，先撤销门写入，再清空本次预测结果。
		while(CEntity *pDoor = m_aEntities[ENTTYPE_DOOR].m_pFirst)
			pDoor->Destroy();
		Clear();
		return false;
	}

	// 只有缺席的角色才需要用钩子位置续留。非唯一索引还可能指向已摘链的角色。
	if(m_aEntities[ENTTYPE_CHARACTER].m_PendingRemoval || !m_CharacterIdsUnique)
	{
		for(const int Id : CharacterIds())
		{
			auto *pChar = GetAliveCharacterById(Id);
			if(!pChar || pChar->IsMarkedForDestroy())
				continue;
			auto *pHookedChar = GetAliveCharacterById(pChar->m_Core.HookedPlayer());
			if(!pHookedChar || !pHookedChar->IsMarkedForDestroy())
				continue;
			pHookedChar->m_Pos = pHookedChar->m_Core.m_Pos = pChar->m_Core.m_HookPos;
			pHookedChar->ResetVelocity();
			mem_zero(&pHookedChar->m_SavedInput, sizeof(pHookedChar->m_SavedInput));
			pHookedChar->m_SavedInput.m_TargetY = -1;
			// 钩子延续不代表收到了快照，不能像 Keep 一样重置缺失 tick 数。
			pHookedChar->SetMarkedForDestroy(false);
		}
	}
	const bool CheckPlasmaTargets = m_aEntities[ENTTYPE_PLASMA].m_pFirst && (m_aEntities[ENTTYPE_CHARACTER].m_PendingRemoval || !m_CharacterIdsUnique);
	RemoveEntities();
	ResetDoorCollision();

	// 唯一 ID 已随增删同步。重名或单独摘链时按快照正序重新登记，最后一名获胜。
	if(!m_CharacterIdsUnique)
	{
		ResetCharacterIndex();
		for(CEntity *pEnt = m_aEntities[ENTTYPE_CHARACTER].m_pFirst; pEnt; pEnt = pEnt->m_pNextTypeEntity)
			RegisterCharacter(static_cast<CCharacter *>(pEnt));
	}
	if(!m_PendingHookLinks.empty())
		ResolvePendingHooks();
	// 导入炮弹时还能查到待删角色。等钩子续留和重名索引确定后再清理失去目标的实战弹。
	if(CheckPlasmaTargets)
	{
		CEntityIterator Plasmas(this, ENTTYPE_PLASMA);
		Plasmas.AllowEntityRemoval();
		while(auto *pEntity = Plasmas.Next())
		{
			if(!pEntity->m_pStorage)
				continue;
			auto *pPlasma = static_cast<CPlasma *>(pEntity);
			if(pPlasma->m_Observation && !GetAliveCharacterById(pPlasma->m_ForClientId))
				pPlasma->Destroy();
		}
	}
	return true;
}

CGameWorld::SSlots::~SSlots()
{
	Trim(0);
}

void CGameWorld::SSlots::Add(void *pStorage) noexcept
{
	m_pFirst = ::new(pStorage) SFreeSlot{m_pFirst};
	++m_Count;
}

void *CGameWorld::SSlots::Take() noexcept
{
	dbg_assert(m_pFirst, "Missing prepared prediction slot");
	SFreeSlot *pSlot = m_pFirst;
	m_pFirst = pSlot->m_pNext;
	--m_Count;
	return pSlot;
}

void CGameWorld::SSlots::Trim(size_t Limit) noexcept
{
	while(m_Count > Limit)
		CEntity::operator delete(Take());
}

void CGameWorld::RetireEntity(CEntity *pEntity, bool Replacing) noexcept
{
	// Destroy 可在迭代中调用。先执行完整虚析构，包括摘链、索引清理及父子销毁时间回写。
	auto &Slots = m_aFreeSlots[pEntity->m_ObjType];
	void *pStorage = pEntity->m_pStorage;
	pEntity->~CEntity();
	if(Replacing || Slots.m_Count < MAX_CLIENTS)
		Slots.Add(pStorage);
	else
		CEntity::operator delete(pStorage);
}

// 准备阶段只分配增长部分。练习的两个目标都准备成功后才提交。
// 可复用的内部链保留共同前缀。其余旧对象完整析构后，空槽才能执行同类型的无抛复制构造。
struct CGameWorld::SPreparedCopy
{
	// 已有缓冲能容纳时只在准备与提交之间借用源向量；扩容或切换到小图时才准备新缓冲。
	template<typename T>
	struct SValues
	{
		std::optional<std::vector<T>> m_Replacement;
		const std::vector<T> *m_pSource = nullptr;

		void Prepare(const std::vector<T> &vLive, const std::vector<T> &vSource)
		{
			const size_t Capacity = vLive.capacity();
			// 事件在开火和空闲帧之间反复清空。保留小队列容量，开关表仍按地图大小收缩。
			const bool KeepTransient = (std::is_same_v<T, CPredictedEvent> || std::is_same_v<T, CPracticeGuns::SCooldown>) && Capacity <= MAX_CLIENTS;
			if(Capacity >= vSource.size() && (KeepTransient || Capacity / 2 <= vSource.size()))
			{
				m_pSource = &vSource;
				return;
			}
			auto &vNew = m_Replacement.emplace();
			if(Capacity < vSource.size())
				vNew.reserve(std::max(vSource.size(), Capacity + Capacity / 2));
			vNew = vSource;
		}

		void Publish(std::vector<T> &vLive) noexcept
		{
			static_assert(std::is_nothrow_copy_constructible_v<T> && std::is_nothrow_copy_assignable_v<T>);
			if(m_Replacement)
			{
				vLive.swap(*m_Replacement);
				return;
			}
			dbg_assert(m_pSource != &vLive && vLive.capacity() >= m_pSource->size(), "Invalid prepared prediction buffer");
			const size_t Shared = std::min(vLive.size(), m_pSource->size());
			std::copy_n(m_pSource->begin(), Shared, vLive.begin());
			while(vLive.size() > Shared)
				vLive.pop_back();
			for(size_t i = Shared; i < m_pSource->size(); ++i)
				vLive.push_back((*m_pSource)[i]);
		}
	};

	std::array<SSlots, NUM_ENTTYPES> m_aSlots;
	// 只在所有准备步骤成功后使用，不持有实体指针或所有权。
	std::bitset<NUM_ENTTYPES> m_RestoreTypes;
	SValues<SSwitchers> m_Switchers;
	SValues<CPredictedEvent> m_Events;
	SValues<CPracticeGuns::SCooldown> m_GunCooldowns;
	ECopyMode m_Mode;
	int m_ClientId;
	const bool m_Silent;

	explicit SPreparedCopy(ECopyMode Mode, int ClientId = -1) :
		m_Mode(Mode),
		m_ClientId(ClientId),
		// 两阶段之间即使配置发生变化，提交也不能读取未准备的事件缓冲。
		m_Silent((Mode == ECopyMode::SIMULATION || Mode == ECopyMode::CLEAN_FOR_CLIENT || Mode == ECopyMode::FAST_INPUT) &&
			 !g_Config.m_DbgPredictEvents && !g_Config.m_Debug)
	{
	}
	SPreparedCopy(const SPreparedCopy &) = delete;
	SPreparedCopy &operator=(const SPreparedCopy &) = delete;
	bool Linked() const
	{
		return m_Mode == ECopyMode::LINKED || m_Mode == ECopyMode::LINKED_KEEP_EVENTS || m_Mode == ECopyMode::FAST_INPUT;
	}
};

bool CGameWorld::CopyWorldClean(CGameWorld *pFrom) noexcept
{
	return !pFrom || TryCopyWorld(*pFrom, ECopyMode::CLEAN);
}

bool CGameWorld::CommitPracticeStep(CGameWorld &Stepped, int TickSpeed) noexcept
{
	// 换图时必须先撤销旧地图上的登记。只有同图且本次会立即发布，才延续原有门线。
	const auto Mode = m_pCollision && m_pCollision == Stepped.m_pCollision ? ECopyMode::PRACTICE_STEP : ECopyMode::CLEAN;
	if(!TryCopyWorld(Stepped, Mode))
		return false;
	ResetDoorCollision(TickSpeed);
	return true;
}

bool CGameWorld::CopyWorld(CGameWorld *pFrom) noexcept
{
	return !pFrom || TryCopyWorld(*pFrom, ECopyMode::LINKED);
}

bool CGameWorld::CopyWorldKeepingEvents(CGameWorld &From) noexcept
{
	return TryCopyWorld(From, ECopyMode::LINKED_KEEP_EVENTS);
}

bool CGameWorld::ForkFastInput(CGameWorld &Regular) noexcept
{
	return TryCopyWorld(Regular, ECopyMode::FAST_INPUT);
}

bool CGameWorld::MatchesPredictionMap(const CGameWorld &From) const
{
	return m_pCollision == From.m_pCollision && (!m_pCollision || m_CopyCollisionRevision == m_pCollision->PredictionRevision());
}

bool CGameWorld::HasCurrentPredictionSource(const CGameWorld &From) const
{
	// 同地址实体也可能已经被替换。父子双向关系、快照完整性、输入身份和物理依赖都须一致。
	return m_PredictionReuse != EPredictionReuse::NONE && m_IsValidCopy && m_pParent == &From && From.m_pChild == this &&
	       !m_ReadingSnapshot && !From.m_ReadingSnapshot && !m_SnapshotUpdateFailed && !From.m_SnapshotUpdateFailed &&
	       m_ResumeSourceTick == From.GameTick() && m_LocalClientId == From.m_LocalClientId &&
	       m_CharacterIdsUnique && From.m_CharacterIdsUnique && !m_Core.m_pPrng && !From.m_Core.m_pPrng &&
	       MatchesPredictionMap(From) && m_pTuningList == From.m_pTuningList && m_pMapBugs == From.m_pMapBugs &&
	       m_MoverPhase == From.m_MoverPhase && m_WorldConfig == From.m_WorldConfig;
}

CGameWorld::EPredictionReuse CGameWorld::FastInputReuse(const CGameWorld &Regular, int FinalTick) const
{
	if(!m_FastInputFork || GameTick() != FinalTick || FinalTick <= Regular.GameTick() ||
		!HasCurrentPredictionSource(Regular) || !m_PredictedEvents.Entries().empty() || m_CharacterIds != Regular.m_CharacterIds)
		return EPredictionReuse::NONE;
	return m_PredictionReuse;
}

namespace
{
	// 只在容量不足时准备新缓冲。四组分配均成功前不改动已发布的值或地址。
	template<typename T>
	class CRenderListReservation
	{
		std::vector<T> &m_vLive;
		std::optional<std::vector<T>> m_Replacement;

	public:
		CRenderListReservation(std::vector<T> &vLive, size_t Count) :
			m_vLive(vLive)
		{
			static_assert(std::is_nothrow_move_constructible_v<T> && std::is_nothrow_copy_constructible_v<T>);
			const size_t Capacity = vLive.capacity();
			if(Count > Capacity)
				m_Replacement.emplace().reserve(std::max(Count, Capacity + Capacity / 2));
		}

		void BeginWrite() noexcept
		{
			if(m_Replacement)
				m_vLive.swap(*m_Replacement);
			else
				m_vLive.clear();
		}
	};
}

void CGameWorld::PickupStartedMoving(const CPickup &Pickup)
{
	if(Pickup.m_InList && m_MovingPickupCount)
		++*m_MovingPickupCount;
}

size_t CGameWorld::MovingPickupCount() const
{
	if(!m_MovingPickupCount)
	{
		size_t Count = 0;
		for(CEntity *pEnt = m_aEntities[ENTTYPE_PICKUP].m_pFirst; pEnt; pEnt = pEnt->NextEntity())
			Count += static_cast<const CPickup *>(pEnt)->InDDNetTile();
		m_MovingPickupCount = Count;
	}
	return *m_MovingPickupCount;
}

bool CGameWorld::CaptureRenderFrame(CPredictionRenderFrame &Frame, bool IncludeCharacters, bool TrackShots) noexcept
try
{
	// 静态拾取物由快照或练习分支绘制。整张地图上没有运动物品时无需遍历拾取物链。
	const size_t PickupCount = MovingPickupCount();
	CRenderListReservation ProjectileRoom(Frame.m_vProjectiles, m_aEntities[ENTTYPE_PROJECTILE].m_Count);
	CRenderListReservation LaserRoom(Frame.m_vLasers, m_aEntities[ENTTYPE_LASER].m_Count);
	CRenderListReservation PickupRoom(Frame.m_vPickups, PickupCount);
	CRenderListReservation CharacterRoom(Frame.m_vCharacters, IncludeCharacters ? m_aEntities[ENTTYPE_CHARACTER].m_Count : 0);
	ProjectileRoom.BeginWrite();
	LaserRoom.BeginWrite();
	PickupRoom.BeginWrite();
	CharacterRoom.BeginWrite();

	// 此后只向已预留的数组追加值。队伍、开关、眨眼和视口仍由当前绘制帧判定。
	const size_t MaxSlots = std::numeric_limits<int>::max();
	TrackShots = TrackShots && m_aEntities[ENTTYPE_PROJECTILE].m_Count <= MaxSlots && m_aEntities[ENTTYPE_LASER].m_Count <= MaxSlots;
	Frame.ResetShots(TrackShots);
	for(CEntity *pEnt = m_aEntities[ENTTYPE_PROJECTILE].m_pFirst; pEnt; pEnt = pEnt->NextEntity())
	{
		auto *pShot = static_cast<CProjectile *>(pEnt);
		if(TrackShots)
			pShot->m_RenderSlot = static_cast<int>(Frame.m_vProjectiles.size());
		Frame.m_vProjectiles.push_back({pEnt->GetId(), pShot->GetData()});
	}
	for(CEntity *pEnt = m_aEntities[ENTTYPE_LASER].m_pFirst; pEnt; pEnt = pEnt->NextEntity())
	{
		auto *pShot = static_cast<CLaser *>(pEnt);
		if(TrackShots)
			pShot->m_RenderSlot = static_cast<int>(Frame.m_vLasers.size());
		Frame.m_vLasers.push_back(pShot->GetData());
	}
	if(PickupCount)
	{
		for(CEntity *pEnt = m_aEntities[ENTTYPE_PICKUP].m_pFirst; pEnt; pEnt = pEnt->NextEntity())
		{
			auto *pPickup = static_cast<CPickup *>(pEnt);
			CPredictionRenderFrame::SPickup Item{};
			if(!pPickup->InDDNetTile() || !pPickup->FillInfo(&Item.m_Current))
				continue;
			// 首个同 ID 可以是静态实体。先在完整来源中查找，不能仅查筛选后的插值数组。
			auto *pFirst = static_cast<CPickup *>(GetEntity(pPickup->GetId(), ENTTYPE_PICKUP));
			if(pFirst == pPickup)
				Item.m_Previous = Item.m_Current;
			else if(!pFirst || !pFirst->FillInfo(&Item.m_Previous))
				continue;
			Item.m_SwitchNumber = pPickup->m_Layer == LAYER_SWITCH ? pPickup->m_Number : 0;
			Item.m_Flags = pPickup->Flags();
			Frame.m_vPickups.push_back(Item);
		}
	}
	if(IncludeCharacters)
		for(CEntity *pEnt = m_aEntities[ENTTYPE_CHARACTER].m_pFirst; pEnt; pEnt = pEnt->NextEntity())
			Frame.m_vCharacters.push_back({pEnt->GetId(), SPreviousPrediction::Capture(*static_cast<CCharacter *>(pEnt)->Core())});
	Frame.m_GameTick = GameTick();
	return true;
}
catch(...)
{
	return false;
}

void CGameWorld::CaptureDirectShots(CPredictionRenderFrame &Frame, bool Ahead) const noexcept
try
{
	using EShots = CPredictionRenderFrame::EShots;
	if(Frame.m_Shots == EShots::NONE)
		return;
	// 同拍重瞄只替换后一拍的直接射击，不能再次叠加上一次预览。
	const bool FromSnapshot = Ahead && (Frame.m_Shots == EShots::SNAPSHOT || Frame.m_Shots == EShots::SNAPSHOT_PREVIEW);
	const bool SecondStep = Ahead && !FromSnapshot;
	const bool Expected = SecondStep ? Frame.m_Shots == EShots::ADVANCED || Frame.m_Shots == EShots::READY : FromSnapshot || Frame.m_Shots == EShots::BASE;
	if(!Expected || static_cast<int64_t>(Frame.GameTick()) + 1 + int(SecondStep) != GameTick())
	{
		Frame.ResetShots(false);
		return;
	}

	const auto &Projectiles = m_aEntities[ENTTYPE_PROJECTILE];
	CEntity *pNext = Projectiles.m_pFirst;
	const bool ProjectilesReady = Frame.m_ProjectileStep.Direct(SecondStep, Frame.m_vProjectiles.size(), Projectiles.m_Count, [&] {
		const auto *pShot = static_cast<const CProjectile *>(pNext);
		pNext = pNext->NextEntity();
		return CPredictionRenderFrame::SProjectile{pShot->GetId(), pShot->GetData()};
	});
	const auto &Lasers = m_aEntities[ENTTYPE_LASER];
	pNext = Lasers.m_pFirst;
	const bool LasersReady = Frame.m_LaserStep.Direct(SecondStep, Frame.m_vLasers.size(), Lasers.m_Count, [&] {
		const auto *pShot = static_cast<const CLaser *>(pNext);
		pNext = pNext->NextEntity();
		return pShot->GetData();
	});
	if(ProjectilesReady && LasersReady)
		Frame.m_Shots = FromSnapshot ? EShots::SNAPSHOT_PREVIEW : Ahead ? EShots::READY :
										  EShots::DIRECT;
	else
		Frame.ResetShots(false);
}
catch(...)
{
	// 可选的提前显示不能中断物理或输入。保留已完整发布的基础帧。
	Frame.ResetShots(false);
}

void CGameWorld::CaptureAdvancedShots(CPredictionRenderFrame &Frame) const noexcept
try
{
	using EShots = CPredictionRenderFrame::EShots;
	if(Frame.m_Shots != EShots::DIRECT || static_cast<int64_t>(Frame.GameTick()) + 1 != GameTick())
	{
		Frame.ResetShots(false);
		return;
	}
	for(CEntity *pEnt = m_aEntities[ENTTYPE_PROJECTILE].m_pFirst; pEnt; pEnt = pEnt->NextEntity())
	{
		const auto *pShot = static_cast<const CProjectile *>(pEnt);
		if(!Frame.m_ProjectileStep.Append(Frame.m_vProjectiles, pShot->m_RenderSlot, {pShot->GetId(), pShot->GetData()}))
		{
			Frame.ResetShots(false);
			return;
		}
	}
	for(CEntity *pEnt = m_aEntities[ENTTYPE_LASER].m_pFirst; pEnt; pEnt = pEnt->NextEntity())
	{
		const auto *pShot = static_cast<const CLaser *>(pEnt);
		if(!Frame.m_LaserStep.Append(Frame.m_vLasers, pShot->m_RenderSlot, pShot->GetData()))
		{
			Frame.ResetShots(false);
			return;
		}
	}
	Frame.m_ProjectileStep.Finish(Frame.m_vProjectiles.size());
	Frame.m_LaserStep.Finish(Frame.m_vLasers.size());
	Frame.m_Shots = EShots::ADVANCED;
}
catch(...)
{
	Frame.ResetShots(false);
}

bool CGameWorld::CanResumePrediction(const CGameWorld &From, int TickSpeed) const
{
	if(m_FastInputFork || !HasCurrentPredictionSource(From))
		return false;
	// 未播放、被过滤或已校正的接触仍要重演。完整保留的声音和锤花才允许跳过。
	return (!m_ContactHistory || *m_ContactHistory == m_PredictedEvents.m_HistoryRevision) &&
	       m_PredictedEvents.CanResume(GameTick(), TickSpeed);
}

void CGameWorld::SyncPredictedEvents(CGameWorld &From)
{
	// 同一对父子世界都未写入时，不用为每次重瞄复制已经播放过的三秒历史。
	const bool Linked = !m_FastInputFork && m_IsValidCopy && m_pParent == &From && From.m_pChild == this;
	if(Linked && m_SyncedEvents == m_PredictedEvents.m_Revision && m_ParentEvents == From.m_PredictedEvents.m_Revision)
		return;
	From.m_PredictedEvents.CopyFrom(m_PredictedEvents);
	if(Linked)
	{
		m_SyncedEvents = m_PredictedEvents.m_Revision;
		m_ParentEvents = From.m_PredictedEvents.m_Revision;
	}
}

bool CGameWorld::TryResumePrediction(CGameWorld &From, int TickSpeed) noexcept
{
	if(!CanResumePrediction(From, TickSpeed))
		return false;
	try
	{
		SyncPredictedEvents(From);
	}
	catch(...)
	{
		return false;
	}
	// 失败重试前保留所有改动。只访问发生过写入的类型，按仍有效的双向来源同步，
	// 本轮新生的同 ID 实体没有父引用，不能继承已回收实体的时间。
	if(m_ChangedEntityTimes.any())
	{
		for(int Type = 0; Type < NUM_ENTTYPES; ++Type)
		{
			if(!m_ChangedEntityTimes[Type])
				continue;
			for(CEntity *pEnt = m_aEntities[Type].m_pFirst; pEnt; pEnt = pEnt->m_pNextTypeEntity)
				if(const auto *pSource = pEnt->m_pParent)
					pEnt->SetRenderTimes(pSource->DestroyTick(), pSource->LastRenderTick());
		}
		m_ChangedEntityTimes.reset();
	}
	return true;
}

bool CGameWorld::CopyWorldForSimulation(CGameWorld &From) noexcept
{
	return TryCopyWorld(From, ECopyMode::SIMULATION);
}

void CGameWorld::DiscardPrediction(bool KeepEvents)
{
	Clear();
	if(!KeepEvents)
		m_PredictedEvents.Clear();
	InitSwitchers(0);
	m_GameTick = 0;
}

bool CGameWorld::RefreshSmoothingBaseline(CGameWorld &From, bool Practice)
{
	if(this == &From || m_pActiveIterator)
		return false;

	// 视野里可能有很多其他队伍的玩家，但实际对照必须同时找到本人和另一名角色。
	// 旧副本不会新增角色，下一拍即使切换本地编号或有人加入，单人副本也不能提供比较。
	// 分身仍可能在下一拍变成普通玩家。移动地图还要重设对照时钟，保留这些世界的完整副本。
	const bool Skip = From.m_aEntities[ENTTYPE_CHARACTER].m_Count < 2 && From.HasInternalCharacterIndex() &&
			  !From.m_ReadingSnapshot && !From.m_SnapshotUpdateFailed &&
			  !Practice && !m_Core.m_pPrng && !From.m_Core.m_pPrng && !g_Config.m_Debug && !g_Config.m_DbgPredictEvents &&
			  (!From.m_pCollision || !From.m_pCollision->QmAxiomQuadCollisionEnabled());
	if(!Skip && CopyWorldForSimulation(From))
		return true;

	if(!Skip || GameTick() != 0 || !m_CharacterIds.empty())
		DiscardPrediction();
	return false;
}

bool CGameWorld::CopyWorldCleanForClient(CGameWorld &From, int ClientId) noexcept
{
	return TryCopyWorld(From, ECopyMode::CLEAN_FOR_CLIENT, ClientId);
}

bool CGameWorld::PredictFreezeCorrection(CGameWorld &From, int ClientId, int Delay, bool Practice)
{
	if(this == &From)
		return false;
	const auto *pLocal = From.GetAliveCharacterById(ClientId);
	// 显示校正量上限为 min(冻结剩余时间, 冻结累计)。上限非正时无需外推。
	// 练习分支可能在绘制前切换世界；随机流与调试输出也必须保留实际步进。
	if((!pLocal || pLocal->m_FreezeTime <= 0 || pLocal->m_FreezeAccumulation <= 0) &&
		!Practice && !m_Core.m_pPrng && !g_Config.m_Debug && !g_Config.m_DbgPredictEvents)
	{
		if(GameTick() || m_aEntities[ENTTYPE_CHARACTER].m_pFirst)
		{
			Clear();
			m_GameTick = 0;
		}
		m_PredictedEvents.Clear();
		return true;
	}
	if(!CopyWorldCleanForClient(From, ClientId))
		return false;
	bool Frozen = false;
	for(int i = 0; i < Delay; ++i)
	{
		auto *pExtra = GetAliveCharacterById(ClientId);
		if(!pExtra)
			break;
		if(Frozen && pExtra->m_AliveAccumulation > 0)
		{
			// 首次解冻后旧循环不再推进世界，只逐 tick 加一并截在 Delay。
			pExtra->m_AliveAccumulation = static_cast<int>(std::min<int64_t>(Delay,
				static_cast<int64_t>(pExtra->m_AliveAccumulation) + (Delay - i)));
			break;
		}
		Frozen |= pExtra->m_AliveAccumulation < 0;
		++m_GameTick;
		Tick();
	}
	m_PredictedEvents.Clear();
	return true;
}

template<typename T>
CEntity *CGameWorld::RestoreType(const CGameWorld &From, const SPreparedCopy &Copy, CEntity *pSource, size_t Count) noexcept
{
	static_assert(noexcept(std::declval<T &>() = std::declval<const T &>()));
	constexpr int Type = T::ENTITY_TYPE;
	auto &List = m_aEntities[Type];
	const auto &Source = From.m_aEntities[Type];
	dbg_assert(List.m_pFirst && pSource && List.m_Count == List.m_ReusableCount, "Prediction restore requires internal slots");

	// 共同前缀保留目标链地址和顺序。数量变化时即使已有编号都相同，旧哈希桶也可能包含被裁掉的节点。
	if(List.m_Count != Count && m_IndexedTypes[Type])
		m_IndexedTypes.reset();
	// 外部派生角色可自行修改编号，仍逐个验证范围和重复项。
	const bool DirectIds = Type == ENTTYPE_CHARACTER && Count == Source.m_Count && From.HasInternalCharacterIndex();
	if(DirectIds)
		m_CharacterIds = From.m_CharacterIds;

	if constexpr(std::is_same_v<T, CDoor>)
	{
		// 数量变化前先解除排序链。等长时所有地址保留，发布时仍核对地图位置和开关排序键。
		if(List.m_Count != Count)
			InvalidateDoorOrder();
	}

	const bool Linked = Copy.Linked();
	bool Indexed = m_IndexedTypes[Type];
	// 单人裁剪选中的角色未必是链尾。以他的下一节点为界，不能顺着源链恢复相邻队友。
	const CEntity *pEnd = Count == Source.m_Count ? nullptr : pSource->m_pNextTypeEntity;
	CEntity *pSlot = List.m_pFirst;
	[[maybe_unused]] size_t Rank = 0;
	for(; pSlot && pSource != pEnd; pSlot = pSlot->m_pNextTypeEntity, pSource = pSource->m_pNextTypeEntity)
	{
		if(Indexed && pSource->m_Id != pSlot->m_Id)
		{
			// 各类型共用哈希桶。编号或顺序改变时整体失效，下次实际查询再建立。
			m_IndexedTypes.reset();
			Indexed = false;
		}

		// 只保留双方仍互相指向的直接来源。旧分支永远脱离，禁止把销毁时刻写给新对象。
		if(pSlot->m_pChild)
			QmCopyLinks::DetachChild(*pSlot);
		if(Linked)
		{
			if(pSlot->m_pParent != pSource || pSource->m_pChild != pSlot)
				QmCopyLinks::Attach(*pSource, *pSlot);
		}
		else if(pSlot->m_pParent)
			QmCopyLinks::DetachParent(*pSlot);

		auto *pCopy = static_cast<T *>(pSlot);
		if constexpr(std::is_same_v<T, CDoor>)
		{
			// 普通复制没有发布权，即使新旧几何恰好相同也须撤销旧登记。
			if(Copy.m_Mode != ECopyMode::PRACTICE_STEP)
				pCopy->m_DoorLine.Remove();
		}
		*pCopy = *static_cast<const T *>(pSource);
		if constexpr(std::is_same_v<T, CCharacter>)
		{
			// 核心内的世界、队伍、碰撞和干扰回调均属于目标角色。挂钩集合已按源状态完整覆盖。
			pCopy->SetCoreWorld(this);
			if(!m_QueryOrderValid && Count >= MIN_BATCH_COUNT && Count <= MAX_CLIENTS)
				m_apQueryOrder[Rank++] = pCopy;
			const int Id = pCopy->GetCid();
			if(DirectIds)
			{
				auto *pCore = pCopy->PhysicsCore();
				if(m_apCharacters[Id] != pCopy || m_Core.m_apCharacters[Id] != pCore)
				{
					m_apCharacters[Id] = pCopy;
					m_Core.m_apCharacters[Id] = pCore;
				}
			}
			else if(GetCharacterById(Id))
				m_CharacterIdsUnique = false;
			else
				RegisterCharacter(pCopy);
		}
	}

	if(pSlot)
	{
		// 缩短只摘掉多余的尾段。已改绑到保留槽的父子关系和角色编号不得被旧对象析构撤销。
		List.m_pLast = pSlot->m_pPrevTypeEntity;
		List.m_pLast->m_pNextTypeEntity = nullptr;
		List.m_Count = List.m_ReusableCount = Count;
		while(pSlot)
		{
			auto *pNext = SEntityList::DetachForReplacement(pSlot, List.m_KeepToken);
			RetireEntity(pSlot, true);
			pSlot = pNext;
		}
	}

	// 前缀保存的相对年龄和保留标记需要按源链的代次解释。新增尾段仍走普通构造并按此代次入链。
	List.m_SnapAdvance = Source.m_SnapAdvance;
	List.m_KeepToken = Source.m_KeepToken;
	return pSource;
}

template<bool Prepare, typename T>
void CGameWorld::TransferType(SPreparedCopy &Copy, const CGameWorld &From) noexcept(!Prepare)
{
	constexpr int Type = T::ENTITY_TYPE;
	static_assert(sizeof(T) >= sizeof(SFreeSlot) && alignof(T) >= alignof(SFreeSlot));
	static_assert(alignof(T) <= __STDCPP_DEFAULT_NEW_ALIGNMENT__, "Over-aligned prediction entities require aligned slots");
	static_assert(std::is_nothrow_copy_constructible_v<T>, "Prediction entities must support non-throwing publication");
	static_assert(!std::is_copy_assignable_v<T>, "Only the world can restore registered entities");
	const SEntityList &Source = From.m_aEntities[Type];
	CEntity *pFirst = Source.m_pFirst;
	size_t Count = Source.m_Count;
	if constexpr(std::is_same_v<T, CCharacter>)
	{
		// 反卡只保留本地角色。正常快照直接定位该角色，不为其余玩家分配临时副本。
		if(Copy.m_Mode == ECopyMode::CLEAN_FOR_CLIENT && From.m_CharacterIdsUnique)
		{
			const int Id = Copy.m_ClientId;
			pFirst = Id >= 0 && Id < MAX_CLIENTS ? From.m_apCharacters[Id] : nullptr;
			Count = pFirst ? 1 : 0;
		}
	}

	std::bitset<MAX_CLIENTS> Skipped;
	const auto Skip = [&](const CEntity &Entity) {
		if constexpr(std::is_same_v<T, CCharacter>)
		{
			// 重复 ID 保留旧删除循环只移除主链首个同 ID 角色的行为。
			const int Id = Entity.m_Id;
			if(Copy.m_Mode == ECopyMode::CLEAN_FOR_CLIENT && Id >= 0 && Id < MAX_CLIENTS && Id != Copy.m_ClientId && !Skipped[Id])
			{
				Skipped.set(Id);
				return true;
			}
		}
		return false;
	};
	auto &NewSlots = Copy.m_aSlots[Type];
	auto &FreeSlots = m_aFreeSlots[Type];
	auto &List = m_aEntities[Type];
	if constexpr(Prepare)
	{
		// 在所有分配成功前，不动目的世界的空闲槽与现有实体。
		size_t Required = Count;
		if constexpr(std::is_same_v<T, CCharacter>)
		{
			if(Copy.m_Mode == ECopyMode::CLEAN_FOR_CLIENT && !From.m_CharacterIdsUnique)
			{
				for(const CEntity *pEnt = pFirst; pEnt; pEnt = pEnt->m_pNextTypeEntity)
					Required -= Skip(*pEnt);
			}
		}
		// 重复编号的裁剪可能跳过多个不连续的节点，仍按旧顺序逐个构造。
		if((Type != ENTTYPE_CHARACTER || Copy.m_Mode != ECopyMode::CLEAN_FOR_CLIENT || From.m_CharacterIdsUnique) &&
			Required > 0 && List.m_Count > 0 && List.m_Count == List.m_ReusableCount)
			Copy.m_RestoreTypes[Type] = true;
		const size_t Available = List.m_ReusableCount + FreeSlots.m_Count;
		if(Required <= Available)
			return;
		// 小批量仍用独立槽。大批量限制单页跨度，避免零散的长寿命实体留住整张地图的内存。
		size_t Missing = Required - Available;
		constexpr size_t PerPage = std::clamp<size_t>(16 * 1024 / sizeof(T), 1, 32);
		while(Missing)
		{
			const size_t Batch = Missing < MIN_BATCH_COUNT ? 1 : std::min(Missing, PerPage);
			size_t Stride;
			auto *pFirstSlot = static_cast<std::byte *>(CEntity::AllocateSlots(sizeof(T), Batch, Stride));
			// 空槽是后进先出，逆序登记后第一次构造沿地址递增，角色和碰撞遍历保持源链顺序。
			for(size_t i = Batch; i; --i)
				NewSlots.Add(pFirstSlot + (i - 1) * Stride);
			Missing -= Batch;
		}
	}
	else
	{
		const bool Linked = Copy.Linked();
		CEntity *pEnt = pFirst;
		size_t Restored = 0;
		if(List.m_pFirst)
		{
			dbg_assert(Copy.m_RestoreTypes[Type], "Unexpected prediction restore chain");
			pEnt = RestoreType<T>(From, Copy, pFirst, Count);
			Restored = List.m_Count;
		}
		for(size_t i = Restored; i < Count; ++i, pEnt = pEnt->m_pNextTypeEntity)
		{
			if(Skip(*pEnt))
				continue;
			void *pStorage = FreeSlots.m_pFirst ? FreeSlots.Take() : NewSlots.Take();
			T *pCopy = ::new(pStorage) T(*static_cast<T *>(pEnt));
			pCopy->m_pStorage = pStorage;
			pCopy->m_pGameWorld = this;
			List.Insert(pCopy, true);
			if constexpr(std::is_same_v<T, CCharacter>)
			{
				pCopy->SetCoreWorld(this);
				if(Count >= MIN_BATCH_COUNT && Count <= MAX_CLIENTS)
					m_apQueryOrder[List.m_Count - 1] = pCopy;
				// 构造时直接登记。旧副本倒序覆盖，等价于正序仅接受首个同 ID 角色。
				const int Id = pCopy->GetCid();
				if((Copy.m_Mode == ECopyMode::CLEAN_FOR_CLIENT && Id != Copy.m_ClientId) || GetCharacterById(Id))
					m_CharacterIdsUnique = false;
				else
					RegisterCharacter(pCopy);
			}
			if(Linked)
				QmCopyLinks::Attach(*pEnt, *static_cast<CEntity *>(pCopy));
		}
		if(Restored)
			List.m_PendingRemoval = Count == Source.m_Count ? Source.m_PendingRemoval : static_cast<size_t>(pFirst->IsMarkedForDestroy());
		if constexpr(std::is_same_v<T, CCharacter>)
		{
			m_QueryOrderValid = Count <= MAX_CLIENTS && List.m_Count >= MIN_BATCH_COUNT;
			if(Copy.m_Mode == ECopyMode::CLEAN_FOR_CLIENT && From.m_CharacterIdsUnique)
			{
				// 原世界的反向挂接和待补挂接还包含被筛掉的队友。保留本人的正向目标，
				// 目标在本世界重新出现时再补回反向挂接，不改动常规世界。
				m_PendingHookLinks.clear();
				if(auto *pLocal = GetCharacterById(Copy.m_ClientId))
				{
					pLocal->m_Core.m_AttachedPlayers.clear();
					LinkCharacterHook(*pLocal);
				}
			}
		}
	}
}

template<bool Prepare>
void CGameWorld::TransferEntities(SPreparedCopy &Copy, const CGameWorld &From) noexcept(!Prepare)
{
	VisitPredictionTypes([&]<typename T>() {
		if constexpr(std::is_same_v<T, CDoor> || std::is_same_v<T, CPracticeLight>)
		{
			if(Copy.Linked())
				return;
		}
		TransferType<Prepare, T>(Copy, From);
	});
}

bool CGameWorld::CanReplaceEntities() const
{
	for(const auto *pIt = m_pActiveIterator; pIt; pIt = pIt->m_pOuter)
		if(!pIt->m_AllowEntityRemoval)
			return false;
	return true;
}

bool CGameWorld::TryCopyWorld(CGameWorld &From, ECopyMode Mode, int ClientId) noexcept
{
	if(&From == this)
		return true;
	if(!CanReplaceEntities())
		return false;
	try
	{
		// 常规预测从目的世界同步已处理事件。与原调用顺序一致，即使后续复制失败，
		// 已同步的源事件仍可用于快照确认，目的世界不再反向复制同一队列。
		if(Mode == ECopyMode::LINKED_KEEP_EVENTS)
			SyncPredictedEvents(From);
		SPreparedCopy Copy(Mode, ClientId);
		PrepareCopy(Copy, From);
		CommitCopy(From, Copy, Copy.Linked() ? &From : nullptr);
		return true;
	}
	catch(...)
	{
		return false;
	}
}

bool CGameWorld::PublishPracticeFrame(CPredictionRenderFrame &Frame, CGameWorld *pPredicted) noexcept
{
	if(!pPredicted || pPredicted == this)
		return CaptureRenderFrame(Frame, true);
	if(!pPredicted->CanReplaceEntities())
		return false;
	try
	{
		// 先准备模拟世界，再保存上一帧。此后模拟世界的提交不再分配或调用用户回调。
		SPreparedCopy PredictedCopy(ECopyMode::CLEAN);
		pPredicted->PrepareCopy(PredictedCopy, *this);
		if(!CaptureRenderFrame(Frame, true))
			return false;
		pPredicted->CommitCopy(*this, PredictedCopy, nullptr);
		return true;
	}
	catch(...)
	{
		return false;
	}
}

void CGameWorld::PrepareCopy(SPreparedCopy &Copy, const CGameWorld &From)
{
	Copy.m_Switchers.Prepare(m_Core.m_vSwitchers, From.m_Core.m_vSwitchers);
	Copy.m_GunCooldowns.Prepare(m_PracticeGuns.m_vCooldowns, From.m_PracticeGuns.m_vCooldowns);
	if(Copy.m_Mode != ECopyMode::LINKED_KEEP_EVENTS && !Copy.m_Silent)
		Copy.m_Events.Prepare(m_PredictedEvents.Entries(), From.m_PredictedEvents.Entries());

	TransferEntities<true>(Copy, From);
}

bool CGameWorld::AdoptPracticeRebind(CGameWorld &Candidate, SPracticeGunParticipants Previous, SPracticeGunParticipants Next, bool KeepShots) noexcept
{
	const auto Valid = [](SPracticeGunParticipants Ids) {
		return Ids.m_Local >= 0 && Ids.m_Local < MAX_CLIENTS && Ids.m_Dummy >= -1 &&
		       Ids.m_Dummy < MAX_CLIENTS && Ids.m_Dummy != Ids.m_Local;
	};
	const auto HasParticipant = [&](int Id) {
		const auto *pChar = Candidate.GetAliveCharacterById(Id);
		return pChar && pChar->m_InList && pChar->m_pGameWorld == &Candidate;
	};
	if(&Candidate == this || Candidate.m_pCollision != m_pCollision || !Valid(Previous) || !Valid(Next) ||
		m_pActiveIterator || Candidate.m_pActiveIterator || m_pParent || m_pChild || Candidate.m_pParent || Candidate.m_pChild ||
		Candidate.m_aEntities[ENTTYPE_PLASMA].m_pFirst || Candidate.m_PracticeGuns.Size() ||
		Candidate.m_aEntities[ENTTYPE_LIGHT].m_pFirst || Candidate.m_aEntities[ENTTYPE_DRAGGER].m_pFirst ||
		Candidate.m_aEntities[ENTTYPE_PICKUP].m_pFirst ||
		!HasParticipant(Next.m_Local) || (Next.m_Dummy >= 0 && !HasParticipant(Next.m_Dummy)))
		return false;

	// 重绑等待期间分支没有实际步进。只平移绝对时刻，不扣弹体寿命，也不多走一次轨迹。
	using QmTickShift::EMode;
	const int64_t Delta = static_cast<int64_t>(Candidate.GameTick()) - GameTick();
	if(!m_PracticeGuns.ShiftTicks(Delta, EMode::CHECK))
		return false;
	// 角色回到锚点可以清除在途弹体，平台上的灯、拖拽和拾取物仍属于当前练习时间线。
	for(auto *pEnt = m_aEntities[ENTTYPE_LIGHT].m_pFirst; pEnt; pEnt = pEnt->NextEntity())
	{
		auto *pLight = dynamic_cast<CPracticeLight *>(pEnt);
		if(!pLight || !pLight->ShiftEvalTick(Delta, EMode::CHECK))
			return false;
	}
	for(auto *pEnt = m_aEntities[ENTTYPE_DRAGGER].m_pFirst; pEnt; pEnt = pEnt->NextEntity())
		if(!dynamic_cast<CDragger *>(pEnt))
			return false;
	auto &Plasmas = m_aEntities[ENTTYPE_PLASMA];
	if(KeepShots)
	{
		for(auto *pEntity = Plasmas.m_pFirst; pEntity; pEntity = pEntity->NextEntity())
		{
			const auto *pPlasma = static_cast<CPlasma *>(pEntity);
			if(Previous.Rebind(pPlasma->m_ForClientId, Next) >= 0 && !QmTickShift::CanShift(pPlasma->m_EvalTick, Delta))
				return false;
		}
	}

	// 从这里到接管完成均不分配。复用整条弹体链，保留方向、加速度、寿命、ID 和命中次序。
	const bool Shifted = m_PracticeGuns.ShiftTicks(Delta, EMode::COMMIT);
	dbg_assert(Shifted, "Prechecked practice gun timestamps must fit");
	m_PracticeGuns.RebindCooldowns(Previous, Next);
	Candidate.m_PracticeGuns = std::move(m_PracticeGuns);
	Candidate.m_MoverPhase = m_MoverPhase;
	Candidate.ShiftMoverPhase(Delta);
	for(auto *pEnt = m_aEntities[ENTTYPE_LIGHT].m_pFirst; pEnt; pEnt = pEnt->NextEntity())
	{
		const bool ShiftedLight = static_cast<CPracticeLight *>(pEnt)->ShiftEvalTick(Delta, EMode::COMMIT);
		dbg_assert(ShiftedLight, "Prechecked practice light timestamps must fit");
	}
	for(auto *pEnt = m_aEntities[ENTTYPE_DRAGGER].m_pFirst; pEnt; pEnt = pEnt->NextEntity())
	{
		auto *pDragger = static_cast<CDragger *>(pEnt);
		// 回到锚点时解除原牵引，等下一次平台步进重新选人。普通重绑保留同一参与者。
		pDragger->m_TargetId = KeepShots ? Previous.Rebind(pDragger->m_TargetId, Next) : -1;
	}
	// 按整链保留原顺序、平台离格速度和旋转角。AdoptCleanWorld 统一接管指针及索引。
	for(int Type : {ENTTYPE_LIGHT, ENTTYPE_DRAGGER, ENTTYPE_PICKUP})
		Candidate.m_aEntities[Type] = std::exchange(m_aEntities[Type], SEntityList{});
	Candidate.m_MovingPickupCount = m_MovingPickupCount;
	if(KeepShots)
	{
		for(auto *pEntity = Plasmas.m_pFirst; pEntity;)
		{
			auto *pPlasma = static_cast<CPlasma *>(pEntity);
			pEntity = pEntity->NextEntity();
			const int Target = Previous.Rebind(pPlasma->m_ForClientId, Next);
			if(Target < 0)
			{
				pPlasma->Destroy();
				continue;
			}
			pPlasma->m_ForClientId = Target;
			pPlasma->m_EvalTick = static_cast<int>(pPlasma->m_EvalTick + Delta);
		}
		Candidate.m_aEntities[ENTTYPE_PLASMA] = std::exchange(Plasmas, SEntityList{});
	}
	AdoptCleanWorld(Candidate);
	return true;
}

void CGameWorld::AdoptCleanWorld(CGameWorld &Candidate) noexcept
{
	if(&Candidate == this)
		return;
	ResetForReplacement(Candidate, nullptr);
	const bool DetachFamily = Candidate.m_pParent || Candidate.m_pChild;
	Candidate.DetachPrediction();
	// 原世界不再拥有这些实体，仍在使用的迭代器不能继续借用移交后的地址。
	for(auto *pIt = Candidate.m_pActiveIterator; pIt; pIt = pIt->m_pOuter)
	{
		pIt->FinishDeferredAge();
		pIt->m_pNext = nullptr;
	}
	Candidate.m_ChangedEntityTimes.reset();
	Candidate.m_ReadingSnapshot = false;
	Candidate.m_SnapshotUpdateFailed = false;
	Candidate.m_PendingHookLinks.clear();
	Candidate.m_MovingPickupCount = 0;
	Candidate.m_MoverPhase = 0;
	m_aEntities = std::exchange(Candidate.m_aEntities, TEntityLists{});
	m_pDoorOrder = std::exchange(Candidate.m_pDoorOrder, nullptr);
	const size_t Count = m_aEntities[ENTTYPE_CHARACTER].m_Count;
	const bool SaveOrder = Count >= MIN_BATCH_COUNT && Count <= MAX_CLIENTS;
	size_t Rank = 0;
	for(int Type = 0; Type < NUM_ENTTYPES; Type++)
		for(CEntity *pEnt = m_aEntities[Type].m_pFirst; pEnt; pEnt = pEnt->m_pNextTypeEntity)
		{
			if(DetachFamily)
				QmCopyLinks::Unlink(*pEnt);
			pEnt->m_pGameWorld = this;
			pEnt->m_pNextLookup = nullptr;
			if(Type == ENTTYPE_CHARACTER)
			{
				static_cast<CCharacter *>(pEnt)->SetCoreWorld(this);
				if(SaveOrder)
					m_apQueryOrder[Rank++] = pEnt;
			}
		}
	m_QueryOrderValid = SaveOrder;
	Candidate.m_IndexedTypes.reset();
	Candidate.InvalidateCharacterQueries();
	m_CharacterIdsUnique = std::exchange(Candidate.m_CharacterIdsUnique, true);
	m_CharacterIds = std::exchange(Candidate.m_CharacterIds, CClientIdSet{});
	m_Core.m_vSwitchers.swap(Candidate.m_Core.m_vSwitchers);
	std::swap(m_SwitchTimeline, Candidate.m_SwitchTimeline);
	m_PredictedEvents.Swap(Candidate.m_PredictedEvents);
	m_PracticeGuns = std::move(Candidate.m_PracticeGuns);
	Candidate.m_PracticeGuns.Reset({});
	for(const int Id : m_CharacterIds)
	{
		// 只有实体链上的对象随世界一起移动。单独摘下的对象仍归调用方，
		// 保留在原世界登记，避免它析构时新世界的编号表仍指向已释放的内存。
		if(!m_CharacterIdsUnique && !Candidate.m_apCharacters[Id]->m_InList)
		{
			m_CharacterIds.erase(Id);
			Candidate.m_CharacterIds.insert(Id);
			Candidate.m_CharacterIdsUnique = false;
			continue;
		}
		m_apCharacters[Id] = std::exchange(Candidate.m_apCharacters[Id], nullptr);
		m_Core.m_apCharacters[Id] = std::exchange(Candidate.m_Core.m_apCharacters[Id], nullptr);
	}
	if(!Candidate.m_CharacterIds.empty())
	{
		// 一条钩绳的两端可能分到了不同世界。按双方仍登记的角色分别恢复挂接，
		// 保留缺失目标的等待状态，绝不借用另一世界同编号的角色。
		const auto RebindHooks = [](CGameWorld &World) {
			World.m_PendingHookLinks.clear();
			for(const int Id : World.m_CharacterIds)
				World.m_apCharacters[Id]->m_Core.m_AttachedPlayers.clear();
			for(const int Id : World.m_CharacterIds)
				World.LinkCharacterHook(*World.m_apCharacters[Id]);
		};
		RebindHooks(*this);
		RebindHooks(Candidate);
	}
}

void CGameWorld::CommitCopy(const CGameWorld &From, SPreparedCopy &Copy, CGameWorld *pParent) noexcept
{
	ResetForReplacement(From, &Copy);
	if(pParent)
	{
		if(pParent->m_pChild)
			pParent->m_pChild->m_IsValidCopy = false;
		QmCopyLinks::Attach(*pParent, *this);
	}
	TransferEntities<false>(Copy, From);
	m_PracticeGuns.m_State = From.m_PracticeGuns.m_State;
	Copy.m_GunCooldowns.Publish(m_PracticeGuns.m_vCooldowns);
	m_PracticeGuns.m_vNext.clear();
	// 收缩后只保留相当于当前同型实体数量的一批空槽，低水位留给短暂消失的弹道。
	for(int Type = 0; Type < NUM_ENTTYPES; ++Type)
		if(m_aFreeSlots[Type].m_Count > MIN_BATCH_COUNT)
			m_aFreeSlots[Type].Trim(std::clamp<size_t>(m_aEntities[Type].m_Count, MIN_BATCH_COUNT, MAX_CLIENTS));
	m_IsValidCopy = pParent != nullptr;
	m_FastInputFork = Copy.m_Mode == ECopyMode::FAST_INPUT;
	m_ContactHistory.reset();
	m_PredictionReuse = (Copy.m_Mode == ECopyMode::LINKED_KEEP_EVENTS || m_FastInputFork) ? EPredictionReuse::COMPLETE : EPredictionReuse::NONE;
	m_ResumeSourceTick = From.GameTick();
	m_CopyCollisionRevision = m_pCollision ? m_pCollision->PredictionRevision() : 0;
	if(Copy.m_Switchers.m_Replacement || !m_SwitchTimeline.TrySyncFrom(m_Core.m_vSwitchers, From.m_SwitchTimeline, From.m_Core.m_vSwitchers))
	{
		Copy.m_Switchers.Publish(m_Core.m_vSwitchers);
		m_SwitchTimeline = From.m_SwitchTimeline;
	}
	if(Copy.m_Silent)
	{
		m_PredictedEvents.Clear();
		// 外推由调用方按 tick 临时关闭，保留与常规世界相同的基础配置。
		if(!m_FastInputFork)
			m_WorldConfig.m_PredictEvents = false;
	}
	else if(Copy.m_Mode != ECopyMode::LINKED_KEEP_EVENTS)
	{
		Copy.m_Events.Publish(m_PredictedEvents.m_vEvents);
		m_PredictedEvents.CopiedFrom(From.m_PredictedEvents);
	}
	if(pParent && !Copy.m_Silent)
	{
		m_SyncedEvents = m_PredictedEvents.m_Revision;
		m_ParentEvents = From.m_PredictedEvents.m_Revision;
	}
}

void CGameWorld::DetachPrediction() noexcept
{
	// 丢弃整段模拟不代表其中的实体被击中。逐个析构前先禁止向快照回写销毁时刻。
	m_IsValidCopy = false;
	m_PredictionReuse = EPredictionReuse::NONE;
	m_FastInputFork = false;
	OnModified();
	QmCopyLinks::Unlink(*this);
}

void CGameWorld::ResetForReplacement(const CGameWorld &From, const SPreparedCopy *pCopy) noexcept
{
	DetachPrediction();
	ClearEntities(pCopy);
	// 只有保留了整条角色链且双方均为相同的唯一编号集合，才可保留已登记的槽。
	// 次序变化时，RestoreType 仍会逐个改正编号指向的角色及物理核心。
	const auto &Characters = m_aEntities[ENTTYPE_CHARACTER];
	if(!Characters.m_pFirst || Characters.m_Count != From.m_aEntities[ENTTYPE_CHARACTER].m_Count ||
		(pCopy && pCopy->m_Mode == ECopyMode::CLEAN_FOR_CLIENT && Characters.m_Count > 1) ||
		!m_CharacterIdsUnique || !From.HasInternalCharacterIndex() || m_CharacterIds != From.m_CharacterIds)
		ResetCharacterIndex();
	m_GameTick = From.m_GameTick;
	m_MoverPhase = From.m_MoverPhase;
	m_LocalClientId = From.m_LocalClientId;
	m_ReadingSnapshot = From.m_ReadingSnapshot;
	m_PlasmaSnapshot = m_ReadingSnapshot ? From.m_PlasmaSnapshot : decltype(m_PlasmaSnapshot){};
	m_SnapshotUpdateFailed = From.m_SnapshotUpdateFailed;
	m_PendingHookLinks = From.m_PendingHookLinks;
	// 所有分支都保留完整拾取物链，源世界和各分叉只需共同确认一次运动数量。
	m_MovingPickupCount = From.MovingPickupCount();
	m_pCollision = From.m_pCollision;
	m_WorldConfig = From.m_WorldConfig;
	m_pTuningList = From.m_pTuningList;
	m_pMapBugs = From.m_pMapBugs;
	m_Teams = From.m_Teams;
}

CEntity *CGameWorld::FindMatch(int ObjId, int ObjType, const void *pObjData)
{
	switch(ObjType)
	{
	case NETOBJTYPE_CHARACTER:
	{
		auto *pEnt = static_cast<CCharacter *>(GetEntity(ObjId, ENTTYPE_CHARACTER));
		// 构造临时角色会改写队伍的单人标记和被钩角色的反向记录。
		return pEnt && pEnt->Match(*static_cast<const CNetObj_Character *>(pObjData)) ? pEnt : nullptr;
	}
	case NETOBJTYPE_PROJECTILE:
	case NETOBJTYPE_DDRACEPROJECTILE:
	case NETOBJTYPE_DDNETPROJECTILE:
		return FindMatch(ObjId, ExtractProjectileInfo(ObjType, pObjData, this, nullptr));
	case NETOBJTYPE_LASER:
	case NETOBJTYPE_DDNETLASER:
		return FindMatch(ObjId, ExtractLaserInfo(ObjType, pObjData, this, nullptr));
	case NETOBJTYPE_PICKUP:
	case NETOBJTYPE_DDNETPICKUP:
		return FindMatch(ObjId, ExtractPickupInfo(ObjType, pObjData, nullptr));
	}
	return nullptr;
}

CProjectile *CGameWorld::FindMatch(int ObjId, const CProjectileData &Data)
{
	if(!Data.HasValidStart())
		return nullptr;
	auto *pEnt = static_cast<CProjectile *>(GetEntity(ObjId, ENTTYPE_PROJECTILE));
	return pEnt && pEnt->Match(Data) ? pEnt : nullptr;
}

CPickup *CGameWorld::FindMatch(int ObjId, const CPickupData &Data)
{
	if(!Data.HasValidPosition())
		return nullptr;
	auto *pEnt = static_cast<CPickup *>(GetEntity(ObjId, ENTTYPE_PICKUP));
	return pEnt && pEnt->Match(Data) ? pEnt : nullptr;
}

CEntity *CGameWorld::FindMatch(int ObjId, const CLaserData &Data)
{
	if(!Data.HasValidPositions())
		return nullptr;
	if(Data.m_Type == LASERTYPE_RIFLE || Data.m_Type == LASERTYPE_SHOTGUN)
	{
		auto *pEnt = static_cast<CLaser *>(GetEntity(ObjId, ENTTYPE_LASER));
		return pEnt && pEnt->Match(Data) ? pEnt : nullptr;
	}
	if(Data.m_Type == LASERTYPE_DRAGGER)
	{
		auto *pEnt = static_cast<CDragger *>(GetEntity(ObjId, ENTTYPE_DRAGGER));
		return pEnt && pEnt->Match(Data) ? pEnt : nullptr;
	}
	if(Data.m_Type == LASERTYPE_DOOR)
	{
		auto *pEnt = static_cast<CDoor *>(GetEntity(ObjId, ENTTYPE_DOOR));
		return pEnt && pEnt->Match(Data) ? pEnt : nullptr;
	}
	if(Data.m_Type == LASERTYPE_PLASMA)
	{
		auto *pEnt = static_cast<CPlasma *>(GetEntity(ObjId, ENTTYPE_PLASMA));
		return pEnt && pEnt->Match(Data) ? pEnt : nullptr;
	}
	return nullptr;
}

void CGameWorld::OnModified() const
{
	if(m_pChild)
		m_pChild->m_IsValidCopy = false;
}

void CGameWorld::Clear()
{
	DetachPrediction();
	m_ReadingSnapshot = false;
	m_PlasmaSnapshot = {};
	m_PendingHookLinks.clear();
	ClearEntities(nullptr);
	m_PracticeGuns = {};
	m_MoverPhase = 0;
	// 清图时逐个摘链会临时取消唯一性。外部单独摘下的角色仍在索引中时保留慢路径。
	m_CharacterIdsUnique = m_CharacterIds.empty();
}

CEntity *CGameWorld::SEntityList::DetachForReplacement(CEntity *pEnt, bool KeepToken) noexcept
{
	CEntity *pNext = pEnt->m_pNextTypeEntity;
	pEnt->m_InList = false;
	pEnt->m_KeepToken = pEnt->m_KeepToken == KeepToken;
	pEnt->m_pPrevTypeEntity = pEnt->m_pNextTypeEntity = nullptr;
	QmCopyLinks::Unlink(*pEnt);
	return pNext;
}

void CGameWorld::ClearEntities(const SPreparedCopy *pCopy)
{
	const bool KeepStorage = pCopy != nullptr;
	// 迭代器可能预取下一节点，外部派生对象的析构也可能查询其它类型并重建索引。
	// 此时整座世界都要逐个摘链，保证观察顺序和新建索引在摘链时同步失效。
	const bool Bulk = KeepStorage && !m_pActiveIterator &&
			  std::all_of(m_aEntities.begin(), m_aEntities.end(), [](const SEntityList &List) { return List.m_Count == List.m_ReusableCount; });
	m_ChangedEntityTimes.reset();
	// 所有已建索引都只引用原槽时才可继续使用。实体位置在回滚后可能完全不同，空间筛选表总要释放。
	if(!Bulk || (m_IndexedTypes & ~pCopy->m_RestoreTypes).any())
		m_IndexedTypes.reset();
	if(!Bulk || !pCopy->m_RestoreTypes[ENTTYPE_CHARACTER])
		m_QueryOrderValid = false;
	m_pCharacterGrid = nullptr;
	m_pCoreArea = nullptr;
	for(int Type = 0; Type < NUM_ENTTYPES; Type++)
	{
		auto &List = m_aEntities[Type];
		if(!KeepStorage)
			m_aFreeSlots[Type].Trim(0);
		if(!List.m_pFirst || (Bulk && pCopy->m_RestoreTypes[Type]))
			continue;

		// 一次摘下整链，仍按原顺序解除实体间双向借用并完整析构。
		if(Bulk)
		{
			if(Type == ENTTYPE_DOOR)
				InvalidateDoorOrder();
			CEntity *pEntity = List.m_pFirst;
			const bool KeepToken = List.m_KeepToken;
			List = {};
			while(pEntity)
			{
				CEntity *pNext = SEntityList::DetachForReplacement(pEntity, KeepToken);
				RetireEntity(pEntity, true);
				pEntity = pNext;
			}
			continue;
		}

		while(CEntity *pEntity = List.m_pFirst)
		{
			RemoveEntity(pEntity);
			if(KeepStorage && pEntity->m_pStorage)
				RetireEntity(pEntity, true);
			else
				delete pEntity; // NOLINT(clang-analyzer-cplusplus.NewDelete)
		}
	}
	m_MovingPickupCount = 0;
}

bool CGameWorld::EmulateBug(int Bug) const
{
	return m_pMapBugs->Contains(Bug);
}

bool CGameWorld::TryAppendPredictedEvent(const CPredictedEvent &Event) noexcept
{
	m_PredictionReuse = EPredictionReuse::NONE;
	return m_PredictedEvents.TryAppend(Event);
}

void CGameWorld::TrackContactEvent(const CPredictedEvent &Event, const CPredictedEvent *pPrevious)
{
	if(m_PredictionReuse == EPredictionReuse::NONE)
		return;

	// 只认带明确来源和按下计数的锤击，以及直接挂人的声音。同一输入再次模拟时，
	// 完全相同的记录不会再触发回调。匿名确认、跨拍匹配和位置修正仍走完整重演。
	const bool Sound = Event.m_EventId == NETEVENTTYPE_SOUNDWORLD;
	const bool Hit = Event.m_EventId == NETEVENTTYPE_HAMMERHIT && in_range(Event.m_ExtraInfo, MAX_CLIENTS - 1);
	const bool Hammer = Event.m_HammerFire >= 0 && (Hit || (Sound && Event.m_ExtraInfo == SOUND_HAMMER_FIRE));
	const bool Hook = Sound && Event.m_ExtraInfo == SOUND_HOOK_ATTACH_PLAYER;
	if(m_FastInputFork || !in_range(Event.m_Id, MAX_CLIENTS - 1) || (!Hammer && !Hook) || Event.m_ServerConfirmed ||
		(pPrevious && (pPrevious->m_ServerConfirmed || pPrevious->m_Id != Event.m_Id || pPrevious->m_Tick != Event.m_Tick ||
				      pPrevious->m_HammerFire != Event.m_HammerFire || pPrevious->m_Pos != Event.m_Pos)))
	{
		m_PredictionReuse = EPredictionReuse::NONE;
		return;
	}
	if(!m_ContactHistory)
		m_ContactHistory = m_PredictedEvents.m_HistoryRevision;
}

void CGameWorld::CreatePredictedEvent(const CPredictedEvent &NewEvent)
{
	// 只认世界配置：cl_predict_events 与服务器的 PREDICT_EVENTS 能力已经在
	// m_WorldConfig.m_PredictEvents 里合成过一次。快速练习会为分支世界单独打开
	// 这个开关（分支不消费服务器事件），这里再查一遍全局配置会把它挡掉。
	if(!NewEvent.HasValidPosition() || !m_WorldConfig.m_PredictEvents)
		return;
	auto *pFound = m_PredictedEvents.FindSince(static_cast<int64_t>(NewEvent.m_Tick) - QM_HAMMER_CORRECTION_TICKS,
		[&](const CPredictedEvent &Event) { return QmPredictedEventMatchesForCreation(Event, NewEvent); });
	TrackContactEvent(NewEvent, pFound);
	if(!pFound)
	{
		if(!m_PredictedEvents.TryAppend(NewEvent))
			m_PredictionReuse = EPredictionReuse::NONE;
	}
	else if(NewEvent.m_EventId == NETEVENTTYPE_SOUNDWORLD && pFound->m_ServerConfirmed && pFound->m_Id < 0 && NewEvent.m_Id >= 0)
	{
		// 快照先发声时，只有第一份匹配的预测可以认领这条匿名记录。
		// 保留确认时的位置和时间，同来源重演仍由原先的匹配窗口去重。
		pFound->m_Id = NewEvent.m_Id;
		pFound->m_HammerFire = NewEvent.m_HammerFire;
		m_PredictedEvents.Changed(false);
	}
	else if(NewEvent.m_EventId == NETEVENTTYPE_SOUNDWORLD && !pFound->m_Handled && pFound->m_Pos != NewEvent.m_Pos)
	{
		// 预测校正位置时保留同一声音身份，同时更新尚未播放事件的
		// 空间化位置。已播放事件保留原位置，确保服务器确认仍能匹配。
		pFound->m_Pos = NewEvent.m_Pos;
		m_PredictedEvents.Changed(false);
	}
}

bool CGameWorld::CheckPredictedEventHandled(const CPredictedEvent &CheckEvent, bool *pUnplayedMatch, int *pVisualOwner)
{
	// 网络确认事件没有实体 Id，只能在有限 tick 窗口内按类型、附加信息和位置匹配。
	if(!QmCheckPredictedEventHandled(m_PredictedEvents.m_vEvents, CheckEvent, pUnplayedMatch, pVisualOwner))
		return false;
	m_PredictedEvents.Changed();
	return true;
}

bool CGameWorld::CheckPredictedHammerHitHandled(const CPredictedEvent &CheckEvent, bool *pUnplayedMatch)
{
	if(!QmCheckPredictedHammerHitHandled(m_PredictedEvents.m_vEvents, CheckEvent, pUnplayedMatch))
		return false;
	m_PredictedEvents.Changed();
	return true;
}

bool CGameWorld::CheckPredictedHammerHitHandledLoose(int AttackerId, vec2 Pos, int Tick, bool *pUnplayedMatch, int TargetId)
{
	if(!QmCheckPredictedHammerHitHandledLoose(m_PredictedEvents.m_vEvents, AttackerId, Pos, Tick, pUnplayedMatch, TargetId))
		return false;
	m_PredictedEvents.Changed();
	return true;
}

void CGameWorld::CreatePredictedSound(vec2 Pos, int SoundId, int Id, int HammerFire)
{
	if(!g_Config.m_SndEnable)
		return;

	if(g_Config.m_DbgPredictEvents)
		dbg_msg("pred_event", "create sound=%d id=%d tick=%d pos=%.1f,%.1f", SoundId, Id, GameTick(), Pos.x, Pos.y);

	CPredictedEvent Event(NETEVENTTYPE_SOUNDWORLD, Pos, Id, GameTick(), SoundId);
	if(SoundId == SOUND_HAMMER_FIRE)
		Event.m_HammerFire = HammerFire;
	CreatePredictedEvent(Event);
}

bool CGameWorld::ClaimImmediateSound(vec2 Pos, int SoundId, int Id)
{
	if(!g_Config.m_SndEnable)
		return true;

	CPredictedEvent Event(NETEVENTTYPE_SOUNDWORLD, Pos, Id, GameTick(), SoundId);
	if(!Event.HasValidPosition())
		return false;
	// 本地跳跃和钩墙只在首次推进时认领，重演不会再次调用这里。已处理的声音
	// 可以随常规世界保留，待播、过期和普通物理事件仍由原有的续推条件拦截。
	if(auto *pFound = m_PredictedEvents.FindSince(static_cast<int64_t>(Event.m_Tick) - 1,
		   [&](const CPredictedEvent &Existing) { return QmPredictedEventMatchesForCreation(Existing, Event); }))
	{
		if(pFound->m_Handled)
		{
			// 快照先到时认领该匿名记录，避免紧邻的另一个角色再匹配这条确认。
			if(pFound->m_ServerConfirmed && pFound->m_Id < 0)
			{
				pFound->m_Id = Id;
				m_PredictedEvents.Changed(false);
			}
			return false;
		}
		pFound->m_Handled = true;
		pFound->m_Pos = Event.m_Pos;
		m_PredictedEvents.Changed();
		return true;
	}

	// 扩容失败不影响现场反馈。队列依然可以接收接下来的事件。
	Event.m_Handled = true;
	if(!m_PredictedEvents.TryAppend(Event))
		m_PredictionReuse = EPredictionReuse::NONE;
	return true;
}

void CGameWorld::CreatePredictedExplosionEvent(vec2 Pos, int Id, int Owner, EExplosionOrigin Origin)
{
	CPredictedEvent Event(NETEVENTTYPE_EXPLOSION, Pos, Id, GameTick());
	Event.m_VisualOwner = Owner;
	Event.m_ExplosionOrigin = Origin;
	CreatePredictedEvent(Event);
}

void CGameWorld::CreatePredictedHammerHitEvent(vec2 Pos, int Id, int TargetId, int HammerFire)
{
	// 同上：世界配置已经包含用户开关，分支世界可以独立决定是否预测事件。
	if(!m_WorldConfig.m_PredictEvents)
		return;
	CPredictedEvent Event(NETEVENTTYPE_HAMMERHIT, Pos, Id, GameTick(), TargetId);
	Event.m_VisualOwner = Id;
	Event.m_HammerFire = HammerFire;
	if(!Event.HasValidPosition())
		return;
	// 预测在同一 tick 内可能重复运行，位置修正不应把同一次命中拆成多个粒子事件。
	if(auto *pFound = m_PredictedEvents.FindSince(static_cast<int64_t>(Event.m_Tick) - QM_HAMMER_CORRECTION_TICKS,
		   [&](const CPredictedEvent &Existing) { return QmPredictedHammerHitMatchesForCreation(Existing, Event); }))
	{
		TrackContactEvent(Event, pFound);
		// 已播放的粒子保留原位置，以便快照确认时找到对应的命中。
		if(!pFound->m_Handled && pFound->m_Pos != Event.m_Pos)
		{
			pFound->m_Pos = Event.m_Pos;
			m_PredictedEvents.Changed(false);
		}
		return;
	}
	CreatePredictedEvent(Event);
}

void CGameWorld::CreatePredictedDamageIndEvent(vec2 Pos, float Angle, int Amount, int Id, int Owner)
{
	float a = 3 * pi / 2 + Angle;
	float s = a - pi / 3;
	float e = a + pi / 3;
	for(int i = 0; i < Amount; i++)
	{
		float f = mix(s, e, (i + 1) / (float)(Amount + 1));

		CPredictedEvent Event(NETEVENTTYPE_DAMAGEIND, Pos, Id, GameTick(), (int)(f * 256.0f));
		Event.m_VisualOwner = Owner;
		CreatePredictedEvent(Event);
	}
}
