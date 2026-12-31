#include "snapshot_entities.h"

#include <generated/protocol.h>

#include <game/client/prediction/gameworld.h>

const CSnapshotObjects &CQmSnapshotEntities::Objects(CGameWorld &World)
{
	auto &Objects = m_Objects;
	const bool UseTuneZones = World.m_WorldConfig.m_UseTuneZones;
	if(Objects.m_Ready && Objects.m_UseTuneZones == UseTuneZones && Objects.m_pCollision == World.Collision())
		return Objects;

	// 爆炸归属可能在新一轮地图参数生效之前读取本帧。参数改变时重新取调校区。
	Objects.m_Ready = false;
	Objects.m_vDoors.clear();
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
			// 旧激光可能靠 EntityEx 才能确定是门，扩展激光则优先使用自身的开关层。
			// 只在完成同一份标准解码后记录顺序与下标，不能按原始协议字段猜测。
			if(Objects.m_vLasers.back().m_Type == LASERTYPE_DOOR)
				Objects.m_vDoors.push_back({Item.m_Id, Entity.m_DataIndex});
			break;
		}
	}
	Objects.m_pCollision = World.Collision();
	Objects.m_UseTuneZones = UseTuneZones;
	Objects.m_Ready = true;
	return Objects;
}

void CQmSnapshotEntities::AddToPrediction(CGameWorld &World)
{
	if(!World.m_WorldConfig.m_PredictWeapons)
	{
		// 武器预测关闭时只可能预测门。没有光束就把解码留到有真实读者时。
		if(!World.m_WorldConfig.m_PredictTiles || !m_Objects.m_HasLasers)
			return;
		const auto &Data = Objects(World);
		for(const auto &Door : Data.m_vDoors)
			World.NetObjAdd(Door.m_Id, Data.m_vLasers[Door.m_LaserIndex]);
		return;
	}

	const auto &Data = Objects(World);
	for(const auto &Entry : Data.Ordered())
	{
		switch(Entry.m_Kind)
		{
		case CSnapEntities::EKind::PROJECTILE:
			World.NetObjAdd(Entry.m_Item.m_Id, Data.Projectiles()[Entry.m_DataIndex]);
			break;
		case CSnapEntities::EKind::PICKUP:
			World.NetObjAdd(Entry.m_Item.m_Id, Data.Pickups()[Entry.m_DataIndex]);
			break;
		case CSnapEntities::EKind::LASER:
		{
			const auto &Laser = Data.Lasers()[Entry.m_DataIndex];
			if(Laser.m_Type == LASERTYPE_PLASMA && Entry.m_pPrevious && World.m_PlasmaSnapshot.m_Connection == m_View.m_Connection)
			{
				const auto Previous = ExtractLaserInfoDDNet(static_cast<const CNetObj_DDNetLaser *>(Entry.m_pPrevious), nullptr);
				World.NetObjAdd(Entry.m_Item.m_Id, Laser, &Previous);
			}
			else
				World.NetObjAdd(Entry.m_Item.m_Id, Laser);
			break;
		}
		}
	}
}
