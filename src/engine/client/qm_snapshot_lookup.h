#ifndef ENGINE_CLIENT_QM_SNAPSHOT_LOOKUP_H
#define ENGINE_CLIENT_QM_SNAPSHOT_LOOKUP_H

#include <engine/shared/protocol.h>
#include <engine/shared/snapshot.h>

#include <generated/protocol.h>

#include <array>
#include <utility>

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
	const CSnapshot *m_pCurrent;
	const CSnapshot *m_pPrevious;
	std::array<SType, 32> m_aTypes{};
	std::array<const void *, MAX_CLIENTS> m_apPlayers{};
	std::array<const void *, MAX_CLIENTS> m_apCharacters{};

public:
	CQmSnapshotLookup(CQmSnapshotLookup *&pActive, const CSnapshot *pCurrent, const CSnapshot *pPrevious) :
		m_pActive(pActive),
		m_pOuter(std::exchange(pActive, this)),
		m_pCurrent(pCurrent),
		m_pPrevious(pPrevious)
	{
		if(!pPrevious)
			return;
		for(int i = 0; i < pPrevious->NumItems(); ++i)
		{
			const CSnapshotItem *pItem = pPrevious->GetItem(i);
			const int Id = pItem->Id();
			if(Id >= MAX_CLIENTS)
				continue;
			// 与 FindItem 一致，重复键取首项。扩展对象仍由快照自身解析映射。
			if(pItem->InternalType() == NETOBJTYPE_PLAYERINFO && !m_apPlayers[Id])
				m_apPlayers[Id] = pItem->Data();
			else if(pItem->InternalType() == NETOBJTYPE_CHARACTER && !m_apCharacters[Id])
				m_apCharacters[Id] = pItem->Data();
		}
	}

	CQmSnapshotLookup(const CQmSnapshotLookup &) = delete;
	CQmSnapshotLookup &operator=(const CQmSnapshotLookup &) = delete;
	~CQmSnapshotLookup() { m_pActive = m_pOuter; }

	int ItemType(const CSnapshot &Snapshot, int Internal)
	{
		if(Internal < CSnapshot::OFFSET_UUID_TYPE)
			return Internal;
		if(&Snapshot != m_pCurrent)
			return Snapshot.GetExternalItemType(Internal);
		auto &Type = m_aTypes[Internal % m_aTypes.size()];
		if(Type.m_Internal != Internal)
			Type = {Internal, Snapshot.GetExternalItemType(Internal)};
		return Type.m_External;
	}

	const void *Find(const CSnapshot &Snapshot, int Type, int Id) const
	{
		if(&Snapshot == m_pPrevious && Id >= 0 && Id < MAX_CLIENTS)
		{
			if(Type == NETOBJTYPE_PLAYERINFO)
				return m_apPlayers[Id];
			if(Type == NETOBJTYPE_CHARACTER)
				return m_apCharacters[Id];
		}
		return Snapshot.FindItem(Type, Id);
	}
};

#endif
