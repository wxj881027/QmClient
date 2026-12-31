#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_RACE_START_DETECTION_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_RACE_START_DETECTION_H

#include "collision_position.h"

#include <game/collision.h>
#include <game/mapitems.h>

namespace qm_race_start
{
	inline bool IsTileStart(const CCollision &Collision, vec2 Prev, vec2 Pos)
	{
		// 起跑点来自快照，拒绝越界输入。碰撞本身允许将超出整数范围的坐标夹到地图边缘。
		if(!QmCollision::CanQueryLine(Prev, Pos))
			return false;
		CCollision::CMapIndexScan Scan(Collision, Prev, Pos);
		if(!Scan.IsValid() || !QmCollision::CanRoundPosition(Scan.LastPosition()))
			return false;
		return Scan.ContainsTile(TILE_START, Pos);
	}
}

#endif
