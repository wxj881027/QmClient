/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_PREDICTION_ENTITY_H
#define GAME_CLIENT_PREDICTION_ENTITY_H

#include "gameworld.h"

#include <base/system.h>
#include <base/vmath.h>

#include <new>

class CEntity
{
public:
	// 保留实体堆分配清零约定，标准分配失败由调用边界捕获。
	void *operator new(size_t Size)
	{
		void *pMemory = ::operator new(Size);
		mem_zero(pMemory, Size);
		return pMemory;
	}
	void operator delete(void *pMemory) noexcept { ::operator delete(pMemory); }

private:
	friend CGameWorld; // entity list handling
	CEntity *m_pPrevTypeEntity;
	CEntity *m_pNextTypeEntity;
	CEntity *m_pNextLookup = nullptr;
	// 仅由世界复制分配的实体可回收，栈上临时对象和普通实体不参与。
	void *m_pCopyStorage = nullptr;

protected:
	CGameWorld *m_pGameWorld;
	bool m_MarkedForDestroy;
	int m_Id;
	int m_ObjType;

public:
	int GetId() const { return m_Id; }

	CEntity(CGameWorld *pGameWorld, int Objtype, vec2 Pos = vec2(0, 0), int ProximityRadius = 0);
	// 复制数据但不复制列表身份，派生成员准备失败时不能从源世界移除实体。
	CEntity(const CEntity &Other) noexcept;
	CEntity &operator=(const CEntity &) = delete;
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

	virtual void Destroy() { delete this; }
	virtual void PreTick() {}
	virtual void Tick() {}
	virtual void TickDeferred() {}

	bool GameLayerClipped(vec2 CheckPos);
	float m_ProximityRadius;
	vec2 m_Pos;
	int m_Number;
	int m_Layer;

	int m_SnapTicks;
	int m_DestroyTick;
	int m_LastRenderTick;
	CEntity *m_pParent;
	CEntity *m_pChild;
	CEntity *NextEntity() const { return m_pNextTypeEntity; }
	CEntity *PreviousEntity() const { return m_pPrevTypeEntity; }
	void Keep()
	{
		m_SnapTicks = 0;
		m_MarkedForDestroy = false;
	}

	CEntity() = delete;
};

#endif
