#ifndef GAME_MAP_PREPARED_MAP_H
#define GAME_MAP_PREPARED_MAP_H

#include <game/collision.h>
#include <game/layers.h>

#include <functional>
#include <utility>

// 一个候选地图的图层与碰撞共享同一份文件内存，准备期间碰撞还借用此处的图层。
// 调度器和客户端只转移整体的所有权，不能单独复制或提前析构其中一项。
class CPreparedMapPhysics
{
	CLayers m_Layers;
	CCollision m_Collision;

public:
	CPreparedMapPhysics() = default;
	CPreparedMapPhysics(const CPreparedMapPhysics &) = delete;
	CPreparedMapPhysics &operator=(const CPreparedMapPhysics &) = delete;

	bool Prepare(IMap &Map, const std::function<bool()> &Cancelled)
	{
		if(!m_Layers.InitForTransfer(&Map, false, Cancelled))
		{
			m_Collision.Unload();
			return false;
		}
		if(m_Collision.Init(&m_Layers, Cancelled))
			return true;
		m_Layers.Unload();
		return false;
	}

	CLayers &Layers() { return m_Layers; }

	bool AdoptInto(IMap *pMap, CLayers &Layers, CCollision &Collision)
	{
		if(!pMap || m_Layers.Map() != pMap || m_Collision.Layers() != &m_Layers)
			return false;
		Layers = std::exchange(m_Layers, CLayers{});
		Collision.AdoptPrepared(std::move(m_Collision), &Layers);
		return true;
	}
};

#endif
