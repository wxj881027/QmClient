/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "entity.h"

#include <game/client/components/qmclient/collision_position.h>
#include <game/collision.h>
#include <game/mapitems.h>

#include <atomic>
#include <cstddef>
#include <limits>

namespace
{
	// 槽位可能被删除、回收到不同的世界或由练习分支接管。页头直到最后一个槽位释放才销毁，
	// 普通实体和成批实体都支持原有的虚析构与 delete 路径。
	struct alignas(__STDCPP_DEFAULT_NEW_ALIGNMENT__) SEntitySlotHeader
	{
		SEntitySlotHeader *m_pPage;
		std::atomic<size_t> m_Remaining;
	};
}

void *CEntity::AllocateSlots(size_t Size, size_t Count, size_t &Stride)
{
	constexpr size_t Mask = alignof(SEntitySlotHeader) - 1;
	constexpr size_t Limit = std::numeric_limits<size_t>::max();
	if(!Count || Size > Limit - sizeof(SEntitySlotHeader) - Mask)
		throw std::bad_alloc();
	Stride = (sizeof(SEntitySlotHeader) + Size + Mask) & ~Mask;
	if(Count > Limit / Stride)
		throw std::bad_alloc();
	auto *pBase = static_cast<std::byte *>(::operator new(Stride * Count));
	auto *pFirst = ::new (pBase) SEntitySlotHeader{nullptr, Count};
	if(Count > 1)
	{
		pFirst->m_pPage = pFirst;
		for(size_t i = 1; i < Count; ++i)
			::new (pBase + i * Stride) SEntitySlotHeader{pFirst, 0};
	}
	return pBase + sizeof(SEntitySlotHeader);
}

void *CEntity::operator new(size_t Size)
{
	size_t Stride;
	// 普通实体保留初始化前清零的约定。批量槽位随后直接复制构造，与复用旧槽相同。
	void *pStorage = AllocateSlots(Size, 1, Stride);
	mem_zero(pStorage, Size);
	return pStorage;
}

void CEntity::operator delete(void *pMemory) noexcept
{
	if(!pMemory)
		return;
	auto *pSlot = reinterpret_cast<SEntitySlotHeader *>(static_cast<std::byte *>(pMemory) - sizeof(SEntitySlotHeader));
	auto *pPage = pSlot->m_pPage;
	if(!pPage)
		::operator delete(pSlot);
	else if(pPage->m_Remaining.fetch_sub(1, std::memory_order_acq_rel) == 1)
		::operator delete(pPage);
}

//////////////////////////////////////////////////
// Entity
//////////////////////////////////////////////////
CEntity::CEntity(CGameWorld *pGameWorld, int ObjType, vec2 Pos, int ProximityRadius)
{
	m_pGameWorld = pGameWorld;

	m_ObjType = ObjType;
	m_Number = 0;
	m_Layer = LAYER_GAME;
	m_Pos = Pos;
	m_ProximityRadius = ProximityRadius;

	m_Id = -1;

	m_pPrevTypeEntity = nullptr;
	m_pNextTypeEntity = nullptr;
	m_SnapTicks = -1;

	// DDRace
	m_pParent = nullptr;
	m_pChild = nullptr;
	m_DestroyTick = -1;
	m_LastRenderTick = -1;
}

CEntity::CEntity(const CEntity &Other) noexcept :
	m_pPrevTypeEntity(nullptr),
	m_pNextTypeEntity(nullptr),
	m_pGameWorld(Other.m_pGameWorld),
	m_KeepToken(!Other.IsMarkedForDestroy()),
	m_Id(Other.m_Id),
	m_ObjType(Other.m_ObjType),
	m_ProximityRadius(Other.m_ProximityRadius),
	m_Pos(Other.m_Pos),
	m_Number(Other.m_Number),
	m_Layer(Other.m_Layer),
	m_SnapTicks(Other.m_SnapTicks),
	m_DestroyTick(Other.m_DestroyTick),
	m_LastRenderTick(Other.m_LastRenderTick),
	m_pParent(nullptr),
	m_pChild(nullptr)
{
}

CEntity::~CEntity()
{
	if(m_InList)
		GameWorld()->RemoveEntity(this);
}

bool CEntity::GameLayerClipped(vec2 CheckPos)
{
	if(!QmCollision::CanRoundPosition(CheckPos))
		return true;
	return round_to_int(CheckPos.x) / 32 < -200 || round_to_int(CheckPos.x) / 32 > static_cast<int64_t>(Collision()->GetWidth()) + 200 ||
	       round_to_int(CheckPos.y) / 32 < -200 || round_to_int(CheckPos.y) / 32 > static_cast<int64_t>(Collision()->GetHeight()) + 200;
}
