#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SNAPSHOT_ENTITIES_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SNAPSHOT_ENTITIES_H

#include <engine/client.h>

#include <generated/protocol.h>

#include <game/client/laser_data.h>
#include <game/client/pickup_data.h>
#include <game/client/projectile_data.h>

#include <algorithm>
#include <bitset>
#include <cstddef>
#include <type_traits>
#include <vector>

class CSnapEntities
{
public:
	enum class EKind
	{
		PROJECTILE,
		PICKUP,
		LASER,
	};

	IClient::CSnapItem m_Item;
	const CNetObj_EntityEx *m_pDataEx;
	const void *m_pPrevious = nullptr;
	EKind m_Kind = EKind::PROJECTILE;
	unsigned m_DataIndex = 0;
};

// 复用调用方容量，原地关联扩展信息；实体类型、排序和同 ID 关联规则沿用原实现。
inline void QmAttachSnapshotEntityExtensions(std::vector<CSnapEntities> &vEntities, std::vector<CSnapEntities> &vExtensions)
{
	const auto Compare = [](const CSnapEntities &Lhs, const CSnapEntities &Rhs) {
		return Lhs.m_Item.m_Id < Rhs.m_Item.m_Id;
	};
	std::sort(vEntities.begin(), vEntities.end(), Compare);
	std::sort(vExtensions.begin(), vExtensions.end(), Compare);

	size_t IndexEx = 0;
	for(CSnapEntities &Entity : vEntities)
	{
		while(IndexEx < vExtensions.size() && vExtensions[IndexEx].m_Item.m_Id < Entity.m_Item.m_Id)
			++IndexEx;
		Entity.m_pDataEx = nullptr;
		if(IndexEx < vExtensions.size() && vExtensions[IndexEx].m_Item.m_Id == Entity.m_Item.m_Id)
			Entity.m_pDataEx = static_cast<const CNetObj_EntityEx *>(vExtensions[IndexEx].m_Item.m_pData);
	}
	// 暂存区保留容量，但不跨快照保留借用的数据指针。
	vExtensions.clear();
}

// 每种对象连续存放。跨类型的绘制和预测仍按原来的实体顺序访问对应下标。
class CSnapshotObjects
{
	friend class CQmSnapshotEntities;
	std::vector<CSnapEntities> m_vOrdered;
	std::vector<CProjectileData> m_vProjectiles;
	std::vector<CPickupData> m_vPickups;
	std::vector<CLaserData> m_vLasers;
	struct SDoor
	{
		int m_Id;
		unsigned m_LaserIndex;
	};
	std::vector<SDoor> m_vDoors;
	bool m_HasLasers = false;
	const class CCollision *m_pCollision = nullptr;
	bool m_Ready = false;
	bool m_UseTuneZones = false;

	void Invalidate()
	{
		m_vOrdered.clear();
		m_vDoors.clear();
		m_HasLasers = false;
		m_pCollision = nullptr;
		m_Ready = false;
	}

public:
	const auto &Ordered() const { return m_vOrdered; }
	const auto &Projectiles() const { return m_vProjectiles; }
	const auto &Pickups() const { return m_vPickups; }
	const auto &Lasers() const { return m_vLasers; }
};

// 只复用同一次发布期间的只读结果。每次收到新快照（含回放和合影）都先 Reset，
// 即使复用了相同地址和 tick 也重新收集。回调切换分身时还要检查当前视角。
class CQmSnapshotEntities
{
public:
	struct SView
	{
		int m_Connection;
		IClient::EClientState m_State;
		int m_Count;
		const void *m_pFirstItem;

		bool operator==(const SView &) const = default;
	};

	struct SEvent
	{
		int m_Index;
		IClient::CSnapItem m_Item;
	};

	using TDeaths = std::bitset<MAX_CLIENTS>;

	void Reset()
	{
		m_View = {};
		m_Objects.Invalidate();
		m_vEvents.clear();
		m_vMetadata.clear();
		m_vExtensions.clear();
		m_Deaths.reset();
	}

	const auto &Entities() const { return m_Objects.Ordered(); }
	const auto &Events() const { return m_vEvents; }
	const auto &Metadata() const { return m_vMetadata; }
	const CSnapshotObjects &Objects(class CGameWorld &World);
	void AddToPrediction(CGameWorld &World);

	template<typename F, typename FPrevious = std::nullptr_t>
	void Collect(const SView &View, F &&ItemAt, FPrevious Previous = nullptr)
	{
		if(Ready(View))
			return;
		Reset();
		using EKind = CSnapEntities::EKind;
		auto &vOrdered = m_Objects.m_vOrdered;
		for(int Index = 0; Index < View.m_Count; ++Index)
		{
			const auto Item = ItemAt(Index);
			switch(Item.m_Type)
			{
			case NETOBJTYPE_ENTITYEX:
				m_vExtensions.push_back({Item, nullptr});
				break;
			case NETOBJTYPE_PICKUP:
			case NETOBJTYPE_DDNETPICKUP:
			case NETOBJTYPE_PROJECTILE:
			case NETOBJTYPE_DDRACEPROJECTILE:
			case NETOBJTYPE_DDNETPROJECTILE:
			{
				const bool Pickup = Item.m_Type == NETOBJTYPE_PICKUP || Item.m_Type == NETOBJTYPE_DDNETPICKUP;
				const void *pPrevious = nullptr;
				if constexpr(!std::is_same_v<FPrevious, std::nullptr_t>)
					pPrevious = Previous(Item.m_Type, Item.m_Id);
				vOrdered.push_back({Item, nullptr, pPrevious, Pickup ? EKind::PICKUP : EKind::PROJECTILE});
				break;
			}
			case NETOBJTYPE_LASER:
			case NETOBJTYPE_DDNETLASER:
			{
				m_Objects.m_HasLasers = true;
				const void *pPrevious = nullptr;
				if constexpr(!std::is_same_v<FPrevious, std::nullptr_t>)
				{
					// 只给有明确类型的炮弹取上次位置。普通激光、门和回放不需要额外查找。
					if(View.m_State == IClient::STATE_ONLINE && Item.m_Type == NETOBJTYPE_DDNETLASER &&
						Item.m_pData && Item.m_DataSize >= static_cast<int>(sizeof(CNetObj_DDNetLaser)))
					{
						const auto *pLaser = static_cast<const CNetObj_DDNetLaser *>(Item.m_pData);
						if(pLaser->m_Type == LASERTYPE_PLASMA && !(pLaser->m_Flags & LASERFLAG_NO_PREDICT))
							pPrevious = Previous(Item.m_Type, Item.m_Id);
					}
				}
				vOrdered.push_back({Item, nullptr, pPrevious, EKind::LASER});
				break;
			}
			case NETEVENTTYPE_DEATH:
				RecordDeath(Item, m_Deaths);
				[[fallthrough]];
			case NETEVENTTYPE_DAMAGEIND:
			case NETEVENTTYPE_EXPLOSION:
			case NETEVENTTYPE_HAMMERHIT:
			case NETEVENTTYPE_BIRTHDAY:
			case NETEVENTTYPE_FINISH:
			case NETEVENTTYPE_SPAWN:
			case NETEVENTTYPE_SOUNDWORLD:
			case NETEVENTTYPE_MAPSOUNDWORLD:
				m_vEvents.push_back({Index, Item});
				break;
			default:
				m_vMetadata.push_back(Item);
			}
		}
		QmAttachSnapshotEntityExtensions(vOrdered, m_vExtensions);
		m_View = View;
	}

	template<typename F>
	TDeaths Deaths(const SView &View, F &&ItemAt) const
	{
		if(Ready(View))
			return m_Deaths;
		// 视角已切换时只查询死亡事件，不提前替换其他组件正在使用的实体数组。
		TDeaths Result;
		for(int Index = 0; Index < View.m_Count; ++Index)
			RecordDeath(ItemAt(Index), Result);
		return Result;
	}

private:
	SView m_View{};
	CSnapshotObjects m_Objects;
	std::vector<SEvent> m_vEvents;
	std::vector<IClient::CSnapItem> m_vMetadata;
	std::vector<CSnapEntities> m_vExtensions;
	TDeaths m_Deaths;

	bool Ready(const SView &View) const
	{
		return (View.m_State == IClient::STATE_ONLINE || View.m_State == IClient::STATE_DEMOPLAYBACK) && m_View == View;
	}

	static void RecordDeath(const IClient::CSnapItem &Item, TDeaths &Deaths)
	{
		if(Item.m_Type != NETEVENTTYPE_DEATH || !Item.m_pData || Item.m_DataSize < (int)sizeof(CNetEvent_Death))
			return;
		const int Id = static_cast<const CNetEvent_Death *>(Item.m_pData)->m_ClientId;
		if(Id >= 0 && Id < MAX_CLIENTS)
			Deaths[Id] = true;
	}
};

#endif
