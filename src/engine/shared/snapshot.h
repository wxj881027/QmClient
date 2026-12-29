/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef ENGINE_SHARED_SNAPSHOT_H
#define ENGINE_SHARED_SNAPSHOT_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

// CSnapshot

class CSnapshotItemIndex;

class CSnapshotItem
{
	friend class CSnapshotBuilder;
	friend class CSnapshotDelta;

	int *Data() { return (int *)(this + 1); }

public:
	int m_TypeAndId;

	const int *Data() const { return (int *)(this + 1); }
	int InternalType() const { return static_cast<unsigned>(m_TypeAndId) >> 16; }
	int Id() const { return m_TypeAndId & 0xffff; }
	int Key() const { return m_TypeAndId; }
	void Invalidate() { m_TypeAndId = -1; }
};

class CSnapshot
{
	friend class CSnapshotBuilder;
	friend class CSnapshotDelta;
	int m_DataSize = 0;
	int m_NumItems = 0;

	int *Offsets() const { return (int *)(this + 1); }
	char *DataStart() const { return (char *)(Offsets() + m_NumItems); }

	size_t OffsetSize() const { return sizeof(int) * m_NumItems; }
	size_t TotalSize() const { return sizeof(CSnapshot) + OffsetSize() + m_DataSize; }

	static const CSnapshot ms_EmptySnapshot;

public:
	enum
	{
		OFFSET_UUID_TYPE = 0x4000,
		MAX_EXTENDED_TYPE = 0x7fff,
		MAX_TYPE = 0xffff,
		MAX_ID = 0xffff,
		MAX_ITEMS = 1024,
		MAX_PARTS = 64,
		MAX_SIZE = MAX_PARTS * 1024
	};

	int NumItems() const { return m_NumItems; }
	int DataSize() const { return m_DataSize; }
	const CSnapshotItem *GetItem(int Index) const;
	int GetItemSize(int Index) const;
	int GetItemIndex(int Key) const;
	void InvalidateItem(int Index);
	int GetItemType(int Index) const;
	int GetExternalItemType(int InternalType, int *pDescription = nullptr, const CSnapshotItemIndex *pIndex = nullptr) const;
	int GetInternalItemType(int Type, int *pDescription = nullptr) const;
	const void *FindItem(int Type, int Id) const;

	unsigned Crc() const;
	// Prints the raw snapshot data showing item and int boundaries.
	// See also `CNetObjHandler::DebugDumpSnapshot(const CSnapshot *pSnap)`
	// For more detailed annotations of the data.
	void DebugDump() const;
	// 可在校验布局时同时计算校验值。无效快照不改写输出。
	bool IsValid(size_t ActualSize, unsigned *pCrc = nullptr) const;

	static const CSnapshot *EmptySnapshot() { return &ms_EmptySnapshot; }
};

// 增量编解码和展示共用同一种索引，只保存条目下标。倒序插入使重复键仍命中第一项。
class CSnapshotItemIndex
{
	friend class CSnapshotDelta;
	static_assert(CSnapshot::MAX_ITEMS <= std::numeric_limits<int16_t>::max());
	static constexpr int BUCKET_BITS = 9;
	std::array<int16_t, 1 << BUCKET_BITS> m_aHeads;
	int16_t m_aNext[CSnapshot::MAX_ITEMS];

	static unsigned Bucket(int Key)
	{
		return (static_cast<uint32_t>(Key) * 0x9e3779b1u) >> (32 - BUCKET_BITS);
	}

	CSnapshotItemIndex() { Clear(); }

	void Clear() { m_aHeads.fill(-1); }

	void Add(int Key, int Index)
	{
		int16_t &Head = m_aHeads[Bucket(Key)];
		m_aNext[Index] = Head;
		Head = static_cast<int16_t>(Index);
	}

	void AddSnapshot(const CSnapshot &Snapshot)
	{
		for(int i = Snapshot.NumItems() - 1; i >= 0; --i)
			Add(Snapshot.GetItem(i)->Key(), i);
	}

	template<typename F>
	int Find(int Key, F KeyAt) const
	{
		for(int i = m_aHeads[Bucket(Key)]; i >= 0; i = m_aNext[i])
		{
			if(KeyAt(i) == Key)
				return i;
		}
		return -1;
	}

	template<typename F>
	void ForEach(const CSnapshot &Snapshot, int Key, F Visit) const
	{
		for(int i = m_aHeads[Bucket(Key)]; i >= 0; i = m_aNext[i])
		{
			if(Snapshot.GetItem(i)->Key() == Key)
				Visit(i);
		}
	}

public:
	explicit CSnapshotItemIndex(const CSnapshot &Snapshot) :
		CSnapshotItemIndex()
	{
		if(static_cast<unsigned>(Snapshot.NumItems()) <= CSnapshot::MAX_ITEMS)
			AddSnapshot(Snapshot);
	}

	int Find(const CSnapshot &Snapshot, int Key) const
	{
		// 回放可以把已建索引的键原位标为 -1，该标记可能来自任意桶。
		if(Key == -1)
			return Snapshot.GetItemIndex(Key);
		return Find(Key, [&Snapshot](int Index) { return Snapshot.GetItem(Index)->Key(); });
	}
};

class alignas(int32_t) CSnapshotBuffer
{
public:
	alignas(int32_t) unsigned char m_aData[CSnapshot::MAX_SIZE];

	CSnapshot *AsSnapshot() { return (CSnapshot *)m_aData; }
	const CSnapshot *AsSnapshot() const { return (const CSnapshot *)m_aData; }
};

// delta 可能比快照本身更大（对象多时逐个新增项的头部开销），按两倍快照上限留空间
class alignas(int32_t) CSnapshotDeltaBuffer
{
	static constexpr int MAX_SIZE = 2 * CSnapshot::MAX_SIZE;

public:
	unsigned char m_aData[MAX_SIZE];

	void *Data() { return m_aData; }
	const void *Data() const { return m_aData; }
};

// CSnapshotDelta

class CSnapshotDelta
{
public:
	class CData
	{
	public:
		int m_NumDeletedItems;
		int m_NumUpdateItems;
		int m_NumTempItems; // needed?
		int m_aData[1];
	};

private:
	enum
	{
		MAX_NETOBJSIZES = 64
	};
	short m_aItemSizes[MAX_NETOBJSIZES]{};
	CData m_Empty{};

	// 协议对象编号分布在普通、扩展两段。只为实际收到的编号页建立统计。
	struct SDataStats
	{
		uint64_t m_Bits = 0;
		uint64_t m_Updates = 0;
	};
	static constexpr size_t STATS_PAGE_SIZE = 256;
	std::array<uint16_t, (CSnapshot::MAX_TYPE + 1) / STATS_PAGE_SIZE> m_aStatsPages{};
	std::vector<std::array<SDataStats, STATS_PAGE_SIZE>> m_vStats;
	SDataStats DataStats(int Type) const;
	SDataStats *EnsureDataStats(int Type);

public:
	static int DiffItem(const int *pPast, const int *pCurrent, int *pOut, int Size);
	uint64_t GetDataRate(int Index) const { return DataStats(Index).m_Bits; }
	uint64_t GetDataUpdates(int Index) const { return DataStats(Index).m_Updates; }
	void SetStaticsize(int ItemType, size_t Size);
	const CData *EmptyDelta() const;
	int CreateDelta(const CSnapshot *pFrom, const CSnapshot *pTo, void *pDstData, int DstSize = 2 * CSnapshot::MAX_SIZE);
	int UnpackDelta(const CSnapshot *pFrom, CSnapshotBuffer *pTo, const void *pSrcData, int DataSize);
	int DebugDumpDelta(const void *pSrcData, int DataSize);
};

// CSnapshotStorage

class CSnapshotStorage
{
public:
	class CHolder
	{
	public:
		CHolder *m_pPrev;
		CHolder *m_pNext;

		int64_t m_Tagtime;
		int m_Tick;

		int m_SnapSize;
		int m_AltSnapSize;

		CSnapshot *m_pSnap;
		CSnapshot *m_pAltSnap;
	};

private:
	struct CBlock;
	CBlock *m_pSpare = nullptr;
	// 同槽发生覆盖时老快照仍留在有序链表里，供迟到的增量包引用。
	std::array<CHolder *, 64> m_apRecent{};
	size_t Slot(int Tick) const { return static_cast<unsigned>(Tick) % m_apRecent.size(); }

public:
	CHolder *m_pFirst = nullptr;
	CHolder *m_pLast = nullptr;

	CSnapshotStorage() = default;
	CSnapshotStorage(const CSnapshotStorage &) = delete;
	CSnapshotStorage &operator=(const CSnapshotStorage &) = delete;
	~CSnapshotStorage() { PurgeAll(); }
	void Init();
	void PurgeAll();
	void PurgeUntil(int Tick) { PurgeUntilExcept(Tick, {}); }
	void PurgeUntilExcept(int Tick, std::span<const int> Keep);
	void Add(int Tick, int64_t Tagtime, size_t DataSize, const void *pData, size_t AltDataSize, const void *pAltData);
	int Get(int Tick, int64_t *pTagtime, const CSnapshot **ppData, const CSnapshot **ppAltData) const;
};

class CSnapshotBuilder
{
	enum
	{
		MAX_EXTENDED_ITEM_TYPES = 64,
	};

	alignas(int32_t) char m_aData[CSnapshot::MAX_SIZE];
	int m_DataSize;

	int m_aOffsets[CSnapshot::MAX_ITEMS];
	int m_NumItems;

	int m_aExtendedItemTypes[MAX_EXTENDED_ITEM_TYPES];
	int m_NumExtendedItemTypes = 0;

	bool AddExtendedItemType(int Index);
	int GetExtendedItemTypeIndex(int TypeId);
	int GetTypeFromIndex(int Index) const;

	bool m_Building = false;
	bool m_HasDroppedItem = false;
	bool m_Sixup = false;

public:
	void Init(bool Sixup = false);
	void Init7(const CSnapshot *pSnapshot);

	bool NewItem(int Type, int Id, const void *pData, int Size);
	void *NewItemRaw(int Type, int Id, int Size);

	int FinishIfNoDroppedItems(CSnapshotBuffer *pSnapData);
	int Finish(CSnapshotBuffer *pBuffer);
};

#endif // ENGINE_SHARED_SNAPSHOT_H
