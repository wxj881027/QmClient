#ifndef ENGINE_CLIENT_QM_SNAPSHOT_LOOKUP_H
#define ENGINE_CLIENT_QM_SNAPSHOT_LOOKUP_H

#include <engine/shared/snapshot.h>
#include <engine/shared/uuid_manager.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <utility>

// 每份快照有独立的内部类型编号。接收校验、录像准备、发布各自限定解析表的生命周期。
// 只记住标准解析结果，不缓存对象载荷或校验结论。冲突时仍按快照中的第一条声明解析。
class CQmSnapshotTypes
{
	struct SEntry
	{
		int m_Internal = -1;
		int m_External = -1;
	};

	const CSnapshot *m_pSource;
	std::array<SEntry, 32> m_aEntries{};

public:
	explicit CQmSnapshotTypes(const CSnapshot *pSource) :
		m_pSource(pSource) {}

	int ItemType(const CSnapshot &Snapshot, int Internal)
	{
		if(Internal < CSnapshot::OFFSET_UUID_TYPE)
			return Internal;
		if(&Snapshot != m_pSource)
			return Snapshot.GetExternalItemType(Internal);
		auto &Entry = m_aEntries[Internal % m_aEntries.size()];
		if(Entry.m_Internal != Internal)
			Entry = {Internal, Snapshot.GetExternalItemType(Internal)};
		return Entry.m_External;
	}
};

// 仅在发布这一对不可变快照时使用。下一次发布可能复用同一块内存。
class CQmSnapshotLookup
{
	struct SType
	{
		int m_Internal = -1;
		int m_External = -1;
	};

	CQmSnapshotLookup *&m_pActive;
	CQmSnapshotLookup *m_pOuter;
	CQmSnapshotTypes m_CurrentTypes;
	const CSnapshot *m_pPrevious;
	// 当前帧按发送顺序读，上一帧按 (类型, ID) 查找。两帧 UUID 表可能完全不同。
	mutable std::array<SType, 32> m_aPreviousTypes{};
	std::array<uint16_t, 2 * CSnapshot::MAX_ITEMS> m_aPrevious;
	unsigned m_Mask = 0;

	unsigned Slot(unsigned Key) const
	{
		// 同一玩家的对象只有高位不同，先把类型混入低位。
		unsigned Mixed = (Key ^ (Key >> 16)) * 0x9e3779b1u;
		return (Mixed ^ (Mixed >> 16)) & m_Mask;
	}

public:
	CQmSnapshotLookup(CQmSnapshotLookup *&pActive, const CSnapshot *pCurrent, const CSnapshot *pPrevious) :
		m_pActive(pActive),
		m_pOuter(std::exchange(pActive, this)),
		m_CurrentTypes(pCurrent),
		m_pPrevious(pPrevious)
	{
		if(!pPrevious || pPrevious->NumItems() < 12 || pPrevious->NumItems() > CSnapshot::MAX_ITEMS)
			return;
		const unsigned Capacity = std::bit_ceil(2u * pPrevious->NumItems());
		m_Mask = Capacity - 1;
		std::fill_n(m_aPrevious.begin(), Capacity, 0);
		for(int i = 0; i < pPrevious->NumItems(); ++i)
		{
			const int Key = pPrevious->GetItem(i)->Key();
			unsigned Index = Slot(Key);
			while(m_aPrevious[Index] && pPrevious->GetItem(m_aPrevious[Index] - 1)->Key() != Key)
				Index = (Index + 1) & m_Mask;
			// 零保留为空槽，重复键与线性查询一致，始终返回第一项。
			if(!m_aPrevious[Index])
				m_aPrevious[Index] = static_cast<uint16_t>(i + 1);
		}
	}

	CQmSnapshotLookup(const CQmSnapshotLookup &) = delete;
	CQmSnapshotLookup &operator=(const CQmSnapshotLookup &) = delete;
	~CQmSnapshotLookup() { m_pActive = m_pOuter; }

	int ItemType(const CSnapshot &Snapshot, int Internal)
	{
		return m_CurrentTypes.ItemType(Snapshot, Internal);
	}

	const void *Find(const CSnapshot &Snapshot, int Type, int Id) const
	{
		if(&Snapshot != m_pPrevious || !m_Mask)
			return Snapshot.FindItem(Type, Id);
		if(Type < 0 || Id < 0 || Id > CSnapshot::MAX_ID)
			return nullptr;
		int Internal = Type;
		if(Type >= OFFSET_UUID)
		{
			auto &Entry = m_aPreviousTypes[Type % m_aPreviousTypes.size()];
			if(Entry.m_External != Type)
				Entry = {Snapshot.GetInternalItemType(Type), Type};
			Internal = Entry.m_Internal;
			if(Internal < 0)
				return nullptr;
		}
		const unsigned Key = (static_cast<unsigned>(Internal) << 16) | static_cast<unsigned>(Id);
		for(unsigned Index = Slot(Key); m_aPrevious[Index]; Index = (Index + 1) & m_Mask)
		{
			const CSnapshotItem *pItem = Snapshot.GetItem(m_aPrevious[Index] - 1);
			if(static_cast<unsigned>(pItem->Key()) == Key)
				return pItem->Data();
		}
		return nullptr;
	}
};

#endif
