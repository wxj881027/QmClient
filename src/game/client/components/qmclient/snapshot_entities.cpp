#include "snapshot_entities.h"

#include <game/client/prediction/gameworld.h>

const CSnapshotObjects &CQmSnapshotEntities::Objects(CGameWorld &World)
{
	auto &Objects = m_Objects;
	const bool UseTuneZones = World.m_WorldConfig.m_UseTuneZones;
	if(Objects.m_Ready && Objects.m_UseTuneZones == UseTuneZones && Objects.m_pCollision == World.Collision())
		return Objects;

	// 爆炸归属可能在新一轮地图参数生效之前读取本帧。参数改变时重新取调校区。
	Objects.m_vProjectiles.clear();
	Objects.m_vPickups.clear();
	Objects.m_vLasers.clear();
	for(auto &Entity : Objects.m_vOrdered)
	{
		const auto &Item = Entity.m_Item;
		switch(Entity.m_Kind)
		{
		case CSnapEntities::EKind::PROJECTILE:
			Entity.m_DataIndex = static_cast<unsigned>(Objects.m_vProjectiles.size());
			Objects.m_vProjectiles.push_back(ExtractProjectileInfo(Item.m_Type, Item.m_pData, &World, Entity.m_pDataEx));
			break;
		case CSnapEntities::EKind::PICKUP:
			Entity.m_DataIndex = static_cast<unsigned>(Objects.m_vPickups.size());
			Objects.m_vPickups.push_back(ExtractPickupInfo(Item.m_Type, Item.m_pData, Entity.m_pDataEx));
			break;
		case CSnapEntities::EKind::LASER:
			Entity.m_DataIndex = static_cast<unsigned>(Objects.m_vLasers.size());
			Objects.m_vLasers.push_back(ExtractLaserInfo(Item.m_Type, Item.m_pData, &World, Entity.m_pDataEx));
			break;
		}
	}
	Objects.m_pCollision = World.Collision();
	Objects.m_UseTuneZones = UseTuneZones;
	Objects.m_Ready = true;
	return Objects;
}
