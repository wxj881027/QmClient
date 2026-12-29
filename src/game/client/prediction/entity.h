/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_PREDICTION_ENTITY_H
#define GAME_CLIENT_PREDICTION_ENTITY_H

#include "gameworld.h"

#include <base/system.h>
#include <base/vmath.h>

#include <algorithm>
#include <limits>
#include <new>
#include <utility>

class CEntity
{
public:
	// 保留实体堆分配清零约定，标准分配失败由调用边界捕获。
	void *operator new(size_t Size);
	void operator delete(void *pMemory) noexcept;

private:
	// 同一批复制按具体类型连续分配。返回首个实体的存储，后续槽按 Stride 排列。
	static void *AllocateSlots(size_t Size, size_t Count, size_t &Stride);
	friend CGameWorld; // entity list handling
	CEntity *m_pPrevTypeEntity;
	CEntity *m_pNextTypeEntity;
	CEntity *m_pNextLookup = nullptr;
	// 只有世界工厂与复制提交知道确切的分配类型，外部派生实体与栈上临时对象不参与。
	void *m_pStorage = nullptr;

protected:
	CGameWorld *m_pGameWorld;

private:
	// 离链时标记直接表示是否保留，入链和摘链时转换为所在链的代次。
	bool m_InList = false;
	bool m_KeepToken = true;
	void SetMarkedForDestroy(bool Marked) noexcept
	{
		if(!m_InList)
		{
			m_KeepToken = !Marked;
			return;
		}

		auto &List = m_pGameWorld->m_aEntities[m_ObjType];
		const bool Token = Marked ? !List.m_KeepToken : List.m_KeepToken;
		if(m_KeepToken == Token)
			return;
		m_KeepToken = Token;
		if(Marked)
			++List.m_PendingRemoval;
		else
			--List.m_PendingRemoval;
	}

protected:
	// 只由具体实体的私有赋值使用。整链回滚会同步链上的代次，故这里直接传递相对年龄和保留标记。
	// 地址、所属世界、主链与索引链接归目标世界所有，跨世界引用由 CGameWorld 单独核对。
	CEntity &operator=(const CEntity &Other) noexcept
	{
		m_KeepToken = Other.m_KeepToken;
		m_Id = Other.m_Id;
		m_ProximityRadius = Other.m_ProximityRadius;
		m_Pos = Other.m_Pos;
		m_Number = Other.m_Number;
		m_Layer = Other.m_Layer;
		m_SnapOffset = Other.m_SnapOffset;
		m_DestroyTick = Other.m_DestroyTick;
		m_LastRenderTick = Other.m_LastRenderTick;
		return *this;
	}

	void MarkForDestroy() noexcept { SetMarkedForDestroy(true); }
	bool IsMarkedForDestroy() const noexcept
	{
		return m_InList ? m_KeepToken != m_pGameWorld->m_aEntities[m_ObjType].m_KeepToken : !m_KeepToken;
	}
	int m_Id;
	int m_ObjType;

public:
	int GetId() const { return m_Id; }

	CEntity(CGameWorld *pGameWorld, int Objtype, vec2 Pos = vec2(0, 0), int ProximityRadius = 0);
	// 复制数据但不复制列表身份，派生成员准备失败时不能从源世界移除实体。
	CEntity(const CEntity &Other) noexcept;
	virtual ~CEntity();

	const std::vector<SSwitchers> &Switchers() const { return m_pGameWorld->Switchers(); }
	CGameWorld *GameWorld() { return m_pGameWorld; }
	CTuningParams *GlobalTuning() { return &GameWorld()->TuningList()[0]; }
	CTuningParams *TuningList() { return GameWorld()->TuningList(); }
	CTuningParams *GetTuning(int i) { return GameWorld()->GetTuning(i); }
	class CCollision *Collision() { return GameWorld()->Collision(); }
	const vec2 &GetPos() const { return m_Pos; }
	float GetProximityRadius() const { return m_ProximityRadius; }
	virtual bool CanCollide(int ClientId) { return true; }

	virtual void Destroy()
	{
		if(m_pStorage)
			m_pGameWorld->RetireEntity(this);
		else
			delete this;
	}
	virtual void PreTick() {}
	virtual void Tick() {}
	virtual void TickDeferred() {}

	bool GameLayerClipped(vec2 CheckPos);
	float m_ProximityRadius;
	vec2 m_Pos;
	int m_Number;
	int m_Layer;

private:
	// 离链时为实际年龄，入链时扣除链上已经推进的次数。新实体在第一次延迟阶段前为 -1。
	int m_SnapOffset = -1;
	int SnapAdvance() const noexcept { return m_InList ? m_pGameWorld->m_aEntities[m_ObjType].m_SnapAdvance : 0; }

	int m_DestroyTick;
	int m_LastRenderTick;
	void SetRenderTimes(int Destruction, int Rendered) noexcept
	{
		if(m_DestroyTick == Destruction && m_LastRenderTick == Rendered)
			return;
		m_DestroyTick = Destruction;
		m_LastRenderTick = Rendered;
		if(!m_InList)
			return;
		// 改动父侧或子侧都要在下次续推时以父侧为准。外推销毁可直接改动祖先快照。
		if(m_pParent)
			m_pGameWorld->m_ChangedEntityTimes[m_ObjType] = true;
		if(m_pChild && m_pGameWorld->m_pChild)
			m_pGameWorld->m_pChild->m_ChangedEntityTimes[m_ObjType] = true;
	}

public:
	int SnapTicks() const noexcept
	{
		const int Advance = SnapAdvance();
		return m_SnapOffset > std::numeric_limits<int>::max() - Advance ? std::numeric_limits<int>::max() : m_SnapOffset + Advance;
	}
	void SetSnapTicks(int Ticks) noexcept { m_SnapOffset = std::max(-1, Ticks) - SnapAdvance(); }

	int DestroyTick() const { return m_DestroyTick; }
	int LastRenderTick() const { return m_LastRenderTick; }
	void SetDestroyTick(int Tick) noexcept { SetRenderTimes(Tick, m_LastRenderTick); }
	void SetLastRenderTick(int Tick) noexcept { SetRenderTimes(m_DestroyTick, Tick); }

	CEntity *m_pParent;
	CEntity *m_pChild;
	CEntity *NextEntity() const { return m_pNextTypeEntity; }
	CEntity *PreviousEntity() const { return m_pPrevTypeEntity; }
	void Keep()
	{
		SetSnapTicks(0);
		SetMarkedForDestroy(false);
	}

	CEntity() = delete;
};

// 构造普通实体时仍执行原有的整块清零。构造失败时基类析构先摘链，随后释放原始存储。
template<typename T, typename... TArgs>
T *CGameWorld::NewEntity(TArgs &&...Args)
{
	static_assert(sizeof(T) >= sizeof(SFreeSlot) && alignof(T) >= alignof(SFreeSlot));
	static_assert(alignof(T) <= __STDCPP_DEFAULT_NEW_ALIGNMENT__);
	constexpr int Type = T::ENTITY_TYPE;
	auto &Slots = m_aFreeSlots[Type];
	void *pStorage;
	if(Slots.m_pFirst)
	{
		pStorage = Slots.Take();
		mem_zero(pStorage, sizeof(T));
	}
	else
		pStorage = CEntity::operator new(sizeof(T));
	T *pEntity;
	try
	{
		pEntity = ::new (pStorage) T(this, std::forward<TArgs>(Args)...);
	}
	catch(...)
	{
		CEntity::operator delete(pStorage);
		throw;
	}
	pEntity->m_pStorage = pStorage;
	// 本地开火构造函数在计算弹道前已插入主链，快照构造则由调用方随后插入。
	if(pEntity->m_InList)
		++m_aEntities[Type].m_ReusableCount;
	return pEntity;
}

#endif
