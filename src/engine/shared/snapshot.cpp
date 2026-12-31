/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "snapshot.h"

#include "compression.h"
#include "uuid_manager.h"

#include <base/bytes.h>
#include <base/dbg.h>
#include <base/math.h>
#include <base/mem.h>
#include <base/str.h>
#include <base/system.h>

#include <generated/protocol7.h>
#include <generated/protocolglue.h>

#include <algorithm>
#include <bit>
#include <bitset>
#include <cstdlib>
#include <limits>
#include <memory>
#include <new>
#include <type_traits>

// CSnapshot

const CSnapshotItem *CSnapshot::GetItem(int Index) const
{
	return (const CSnapshotItem *)(DataStart() + Offsets()[Index]);
}

const CSnapshot CSnapshot::ms_EmptySnapshot;

int CSnapshot::GetItemSize(int Index) const
{
	if(Index == m_NumItems - 1)
		return (m_DataSize - Offsets()[Index]) - sizeof(CSnapshotItem);
	return (Offsets()[Index + 1] - Offsets()[Index]) - sizeof(CSnapshotItem);
}

int CSnapshot::GetItemType(int Index) const
{
	int InternalType = GetItem(Index)->InternalType();
	return GetExternalItemType(InternalType);
}

int CSnapshot::GetExternalItemType(int InternalType, int *pDescription, const CSnapshotItemIndex *pIndex) const
{
	if(pDescription)
		*pDescription = -1;
	if(InternalType < OFFSET_UUID_TYPE)
	{
		return InternalType;
	}

	const int TypeItemIndex = pIndex ? pIndex->Find(*this, InternalType) : GetItemIndex(InternalType);
	if(pDescription)
		*pDescription = TypeItemIndex;
	if(TypeItemIndex == -1 || GetItemSize(TypeItemIndex) < (int)sizeof(CUuid))
	{
		return -1;
	}
	const CSnapshotItem *pTypeItem = GetItem(TypeItemIndex);
	const CUuid Uuid = UuidFromInts(pTypeItem->Data(), UUID_INT_SIZE);

	return g_UuidManager.LookupUuid(Uuid);
}

int CSnapshot::GetItemIndex(int Key) const
{
	// 小快照或单次查询不用构建索引。
	for(int i = 0; i < m_NumItems; i++)
	{
		if(GetItem(i)->Key() == Key)
			return i;
	}
	return -1;
}

void CSnapshot::InvalidateItem(int Index)
{
	((CSnapshotItem *)(DataStart() + Offsets()[Index]))->Invalidate();
}

int CSnapshot::GetInternalItemType(int Type, int *pDescription) const
{
	if(pDescription)
		*pDescription = -1;
	if(Type < OFFSET_UUID)
		return Type;
	if(!g_UuidManager.IsValidId(Type))
		return -1;
	int aTypeUuidItem[UUID_INT_SIZE];
	UuidToInts(g_UuidManager.GetUuid(Type), aTypeUuidItem);
	for(int i = 0; i < m_NumItems; i++)
	{
		const CSnapshotItem *pItem = GetItem(i);
		if(pItem->InternalType() == 0 && pItem->Id() >= OFFSET_UUID_TYPE && GetItemSize(i) >= (int)sizeof(CUuid) &&
			mem_comp(pItem->Data(), aTypeUuidItem, sizeof(CUuid)) == 0)
		{
			if(pDescription)
				*pDescription = i;
			return pItem->Id();
		}
	}
	return -1;
}

const void *CSnapshot::FindItem(int Type, int Id) const
{
	if(Id < 0 || Id > MAX_ID)
		return nullptr;
	const int InternalType = GetInternalItemType(Type);
	if(InternalType < 0)
		return nullptr;
	int Index = GetItemIndex(static_cast<int>((static_cast<unsigned>(InternalType) << 16) | static_cast<unsigned>(Id)));
	return Index < 0 ? nullptr : GetItem(Index)->Data();
}

static unsigned SnapshotItemCrc(const CSnapshotItem &Item, int Size)
{
	unsigned Crc = 0;
	for(int i = 0; i < Size / static_cast<int>(sizeof(int32_t)); ++i)
		Crc += Item.Data()[i];
	return Crc;
}

unsigned CSnapshot::Crc() const
{
	unsigned Crc = 0;
	for(int i = 0; i < m_NumItems; ++i)
		Crc += SnapshotItemCrc(*GetItem(i), GetItemSize(i));
	return Crc;
}

void CSnapshot::DebugDump() const
{
	dbg_msg("snapshot", "data_size=%d num_items=%d", m_DataSize, m_NumItems);
	for(int i = 0; i < m_NumItems; i++)
	{
		const CSnapshotItem *pItem = GetItem(i);
		int Size = GetItemSize(i);
		dbg_msg("snapshot", "\ttype=%d id=%d", pItem->InternalType(), pItem->Id());
		for(size_t b = 0; b < Size / sizeof(int32_t); b++)
			dbg_msg("snapshot", "\t\t%3d %12d\t%08x", (int)b, pItem->Data()[b], pItem->Data()[b]);
	}
}

bool CSnapshot::IsValid(size_t ActualSize, unsigned *pCrc) const
{
	// validate total size
	if(ActualSize < sizeof(CSnapshot) ||
		ActualSize > MAX_SIZE ||
		m_NumItems < 0 ||
		m_NumItems > MAX_ITEMS ||
		m_DataSize < 0 ||
		ActualSize != TotalSize())
	{
		return false;
	}

	// 逐项先检查起止边界，再访问该段数据。保留允许第一项前存在空隙的旧录像格式。
	const int *pOffsets = Offsets();
	int Start = m_NumItems ? pOffsets[0] : 0;
	if(Start < 0 || Start > m_DataSize || Start % sizeof(int32_t) != 0)
		return false;
	unsigned Crc = 0;
	for(int i = 0; i < m_NumItems; ++i)
	{
		const int End = i + 1 < m_NumItems ? pOffsets[i + 1] : m_DataSize;
		if(End < Start + static_cast<int>(sizeof(CSnapshotItem)) || End > m_DataSize || End % sizeof(int32_t) != 0)
			return false;
		if(pCrc)
			Crc += SnapshotItemCrc(*GetItem(i), End - Start - static_cast<int>(sizeof(CSnapshotItem)));
		Start = End;
	}
	if(pCrc)
		*pCrc = Crc;
	return true;
}

// CSnapshotDelta

int CSnapshotDelta::DiffItem(const int *pPast, const int *pCurrent, int *pOut, int Size)
{
	int Needed = 0;
	while(Size)
	{
		// subtraction with wrapping by casting to unsigned
		*pOut = (unsigned)*pCurrent - (unsigned)*pPast;
		Needed |= *pOut;
		pOut++;
		pPast++;
		pCurrent++;
		Size--;
	}

	return Needed;
}

// 统计沿用零差值记 1 bit 的规则。非零差值首字节容纳 6 位，后续每字节容纳 7 位。
static uint64_t SnapshotDiffBits(const int *pDiff, int Count)
{
	static_assert(CVariableInt::MAX_BYTES_PACKED == 5);
	uint64_t Bits = 0;
	for(int i = 0; i < Count; ++i)
	{
		const unsigned Value = pDiff[i] < 0 ? ~pDiff[i] : pDiff[i];
		Bits += pDiff[i] == 0 ? 1 : 8 * (1 + std::bit_width(Value) / 7);
	}
	return Bits;
}

CSnapshotDelta::SDataStats CSnapshotDelta::DataStats(int Type) const
{
	if(Type < 0 || Type > CSnapshot::MAX_TYPE)
		return {};
	const uint16_t Page = m_aStatsPages[Type / STATS_PAGE_SIZE];
	return Page ? m_vStats[Page - 1][Type % STATS_PAGE_SIZE] : SDataStats{};
}

CSnapshotDelta::SDataStats *CSnapshotDelta::EnsureDataStats(int Type)
{
	uint16_t &Page = m_aStatsPages[Type / STATS_PAGE_SIZE];
	if(!Page)
	{
		try
		{
			m_vStats.emplace_back();
		}
		catch(const std::bad_alloc &)
		{
			return nullptr;
		}
		Page = static_cast<uint16_t>(m_vStats.size());
	}
	return &m_vStats[Page - 1][Type % STATS_PAGE_SIZE];
}

void CSnapshotDelta::SetStaticsize(int ItemType, size_t Size)
{
	dbg_assert(ItemType >= 0 && ItemType < MAX_NETOBJSIZES, "ItemType invalid");
	dbg_assert(Size <= (size_t)std::numeric_limits<int16_t>::max(), "Size invalid");
	m_aItemSizes[ItemType] = Size;
}

const CSnapshotDelta::CData *CSnapshotDelta::EmptyDelta() const
{
	return &m_Empty;
}

int CSnapshotDelta::CreateDelta(const CSnapshot *pFrom, const CSnapshot *pTo, void *pDstData, int DstSize)
{
	// 头部固定三个 int，容量连头部都放不下时必须在写入前失败。
	if(DstSize < (int)(3 * sizeof(int32_t)) || !pDstData || !pFrom || !pTo ||
		static_cast<unsigned>(pFrom->NumItems()) > CSnapshot::MAX_ITEMS ||
		static_cast<unsigned>(pTo->NumItems()) > CSnapshot::MAX_ITEMS)
		return -1;

	CData *pDelta = (CData *)pDstData;
	int *pData = (int *)pDelta->m_aData;
	const size_t DstWords = DstSize / sizeof(int32_t);
	const int *pDataEnd = static_cast<const int *>(pDstData) + DstWords;

	pDelta->m_NumDeletedItems = 0;
	pDelta->m_NumUpdateItems = 0;
	pDelta->m_NumTempItems = 0;

	CSnapshotItemIndex Index;
	if(pFrom->NumItems())
		Index.AddSnapshot(*pTo);

	// pack deleted stuff
	for(int i = 0; i < pFrom->NumItems(); i++)
	{
		const CSnapshotItem *pFromItem = pFrom->GetItem(i);
		if(Index.Find(*pTo, pFromItem->Key()) == -1)
		{
			// deleted
			pDelta->m_NumDeletedItems++;
			if(pData == pDataEnd)
			{
				return -1;
			}
			*pData = pFromItem->Key();
			pData++;
		}
	}

	const int NumItems = pTo->NumItems();
	if(pFrom->NumItems())
	{
		Index.Clear();
		Index.AddSnapshot(*pFrom);
	}

	for(int i = 0; i < NumItems; i++)
	{
		// do delta
		const int ItemSize = pTo->GetItemSize(i);
		const CSnapshotItem *pCurItem = pTo->GetItem(i);
		const int PastIndex = pFrom->NumItems() ? Index.Find(*pFrom, pCurItem->Key()) : -1;
		const bool IncludeSize = pCurItem->InternalType() >= MAX_NETOBJSIZES || !m_aItemSizes[pCurItem->InternalType()];
		const int NumDataInts = ItemSize / sizeof(int32_t);
		const int HeaderInts = IncludeSize ? 3 : 2;

		if(pDataEnd - pData < HeaderInts + NumDataInts)
		{
			return -1;
		}

		if(PastIndex != -1)
		{
			int *pItemDataDst = pData + HeaderInts;

			// 解包端要求同键对象的尺寸一致，尺寸变化时不能按新尺寸读取旧对象。
			if(pFrom->GetItemSize(PastIndex) != ItemSize)
			{
				return -1;
			}
			const CSnapshotItem *pPastItem = pFrom->GetItem(PastIndex);

			if(DiffItem(pPastItem->Data(), pCurItem->Data(), pItemDataDst, ItemSize / sizeof(int32_t)))
			{
				*pData++ = pCurItem->InternalType();
				*pData++ = pCurItem->Id();
				if(IncludeSize)
					*pData++ = ItemSize / sizeof(int32_t);
				pData += ItemSize / sizeof(int32_t); // NOLINT(bugprone-sizeof-expression)
				pDelta->m_NumUpdateItems++;
			}
		}
		else
		{
			*pData++ = pCurItem->InternalType();
			*pData++ = pCurItem->Id();
			if(IncludeSize)
				*pData++ = ItemSize / sizeof(int32_t);

			mem_copy(pData, pCurItem->Data(), ItemSize);
			pData += ItemSize / sizeof(int32_t); // NOLINT(bugprone-sizeof-expression)
			pDelta->m_NumUpdateItems++;
		}
	}

	if(!pDelta->m_NumDeletedItems && !pDelta->m_NumUpdateItems && !pDelta->m_NumTempItems)
		return 0;

	return (int)((char *)pData - (char *)pDstData);
}

int CSnapshotDelta::DebugDumpDelta(const void *pSrcData, int DataSize)
{
	CData *pDelta = (CData *)pSrcData;
	int *pData = (int *)pDelta->m_aData;
	int *pEnd = (int *)(((char *)pSrcData + DataSize));

	dbg_msg("delta_dump", "+-----------------------------------------------");
	if(DataSize < 3 * (int)sizeof(int32_t))
	{
		dbg_msg("delta_dump", "|  delta size %d too small. Should at least fit the empty delta header.", DataSize);
		return -505;
	}

	dbg_msg("delta_dump", "|  data_size=%d", DataSize);

	int DumpIndex = 0;

	// dump header
	{
		int *pDumpHeader = (int *)pSrcData;
		dbg_msg("delta_dump", "|  %3d %12d  %08x m_NumDeletedItems=%d", DumpIndex++, *pDumpHeader, *pDumpHeader, *pDumpHeader);
		pDumpHeader++;
		dbg_msg("delta_dump", "|  %3d %12d  %08x m_NumUpdatedItems=%d", DumpIndex++, *pDumpHeader, *pDumpHeader, *pDumpHeader);
		pDumpHeader++;
		dbg_msg("delta_dump", "|  %3d %12d  %08x _zero=%d", DumpIndex++, *pDumpHeader, *pDumpHeader, *pDumpHeader);
		pDumpHeader++;

		dbg_assert(pDumpHeader == pData, "invalid header size");
	}

	// unpack deleted stuff
	int *pDeleted = pData;
	if(pDelta->m_NumDeletedItems < 0)
	{
		dbg_msg("delta_dump", "|  Invalid delta. Number of deleted items %d is negative.", pDelta->m_NumDeletedItems);
		return -201;
	}
	if(pDelta->m_NumDeletedItems > pEnd - pData)
	{
		dbg_msg("delta_dump", "|  Invalid delta. Read past the end.");
		return -101;
	}
	pData += pDelta->m_NumDeletedItems;

	// list deleted items
	// (all other items should be copied from the last full snap)
	for(int d = 0; d < pDelta->m_NumDeletedItems; d++)
	{
		int Type = static_cast<unsigned>(pDeleted[d]) >> 16;
		int Id = pDeleted[d] & 0xffff;
		dbg_msg("delta_dump", "  %3d %12d %08x deleted Type=%d Id=%d", DumpIndex++, pDeleted[d], pDeleted[d], Type, Id);
	}

	// unpack updated stuff
	for(int i = 0; i < pDelta->m_NumUpdateItems; i++)
	{
		if(pData + 2 > pEnd)
		{
			dbg_msg("delta_dump", "|  Invalid delta. NumUpdateItems=%d can't be fit into DataSize=%d", pDelta->m_NumUpdateItems, DataSize);
			return -102;
		}

		dbg_msg("delta_dump", "|  --------------------------------");
		dbg_msg("delta_dump", "|  %3d %12d  %08x updated Type=%d", DumpIndex++, *pData, *pData, *pData);
		const int Type = *pData++;
		if(Type < 0 || Type > CSnapshot::MAX_TYPE)
		{
			dbg_msg("delta_dump", "|  Invalid delta. Type=%d out of range (0 - %d)", Type, CSnapshot::MAX_TYPE);
			return -202;
		}

		dbg_msg("delta_dump", "|  %3d %12d  %08x updated Id=%d", DumpIndex++, *pData, *pData, *pData);
		const int Id = *pData++;
		if(Id < 0 || Id > CSnapshot::MAX_ID)
		{
			dbg_msg("delta_dump", "|  Invalid delta. Id=%d out of range (0 - %d)", Id, CSnapshot::MAX_ID);
			return -203;
		}

		// size of the item in bytes
		int ItemSize;
		if(Type < MAX_NETOBJSIZES && m_aItemSizes[Type])
		{
			ItemSize = m_aItemSizes[Type];
			dbg_msg("delta_dump", "|                             updated size=%d (known)", ItemSize);
		}
		else
		{
			if(pData + 1 > pEnd)
			{
				dbg_msg("delta_dump", "|  Invalid delta. Expected item size but got end of data.");
				return -103;
			}
			if(*pData < 0 || (size_t)*pData > std::numeric_limits<int32_t>::max() / sizeof(int32_t))
			{
				dbg_msg("delta_dump", "|  Invalid delta. Item size %d out of range (0 - %" PRIzu ")", *pData, std::numeric_limits<int32_t>::max() / sizeof(int32_t));
				return -204;
			}
			dbg_msg("delta_dump", "|  %3d %12d  %08x updated size=%d", DumpIndex++, *pData, *pData, *pData);
			ItemSize = (*pData++) * sizeof(int32_t);
		}

		if(ItemSize < 0)
		{
			dbg_msg("delta_dump", "|  Invalid delta. Item size %d is negative.", ItemSize);
			return -205;
		}
		if((const char *)pEnd - (const char *)pData < ItemSize)
		{
			dbg_msg("delta_dump", "|  Invalid delta. Item with type=%d id=%d size=%d does not fit into the delta.", Type, Id, ItemSize);
			return -205;
		}

		// divide item size in bytes by size of integers
		// to get the number of integers we want to increment the pointer
		const int *pItemEnd = pData + (ItemSize / sizeof(int32_t));

		for(size_t b = 0; b < ItemSize / sizeof(int32_t); b++)
		{
			dbg_msg("delta_dump", "|  %3d %12d  %08x item data", DumpIndex++, *pData, *pData);
			pData++;
		}

		dbg_assert(pItemEnd == pData, "Incorrect amount of data dumped for this item.");
	}

	dbg_msg("delta_dump", "|  Finished with expected_data_size=%d parsed_data_size=%" PRIzu, DataSize, (pData - (int *)pSrcData) * sizeof(int32_t));
	dbg_msg("delta_dump", "+--------------------");

	return 0;
}

int CSnapshotDelta::UnpackDelta(const CSnapshot *pFrom, CSnapshotBuffer *pTo, const void *pSrcData, int DataSize)
{
	constexpr int HEADER_WORDS = 3;
	if(DataSize < HEADER_WORDS * static_cast<int>(sizeof(int32_t)) || !pSrcData || !pFrom || !pTo)
		return -100;
	if(static_cast<unsigned>(pFrom->NumItems()) > CSnapshot::MAX_ITEMS)
		return -301;

	const auto *pWords = static_cast<const int *>(pSrcData);
	const int NumDeleted = pWords[0];
	const int NumUpdated = pWords[1];
	const int NumTemporary = pWords[2];
	const int *pData = pWords + HEADER_WORDS;
	const size_t DataWords = DataSize / sizeof(int32_t);
	const int *pEnd = pWords + DataWords;
	if(NumDeleted < 0)
		return -201;
	if(NumDeleted > pEnd - pData)
		return -101;
	if(NumUpdated < 0 || NumTemporary < 0)
		return -208;

	// 服务器的空增量沿用原包。对于带前置空隙的旧录像仍按条目重新紧排。
	if(!NumDeleted && !NumUpdated && (pFrom->NumItems() ? pFrom->Offsets()[0] == 0 : pFrom->DataSize() == 0))
	{
		const size_t Size = pFrom->TotalSize();
		if(Size > CSnapshot::MAX_SIZE)
			return -301;
		if(pFrom != pTo->AsSnapshot())
			mem_move(pTo->m_aData, pFrom, Size);
		return static_cast<int>(Size);
	}

	// 先解析对象顺序和尺寸，再直接写最终缓冲区。原包和增量保持只读，失败不改写输出。
	struct SItem
	{
		int m_Key;
		int m_UpdateOffset;
		int16_t m_FromIndex;
		uint16_t m_Size;
	};
	static_assert(CSnapshot::MAX_SIZE - sizeof(CSnapshot) <= std::numeric_limits<uint16_t>::max());
	SItem aItems[CSnapshot::MAX_ITEMS];
	int NumItems = 0;
	size_t TotalSize = sizeof(CSnapshot);
	auto Append = [&](int Key, int Size, int FromIndex) {
		const size_t Extra = sizeof(int) + sizeof(CSnapshotItem) + static_cast<size_t>(Size);
		if(NumItems == CSnapshot::MAX_ITEMS || Extra > CSnapshot::MAX_SIZE - TotalSize)
			return false;
		aItems[NumItems++] = {Key, -1, static_cast<int16_t>(FromIndex), static_cast<uint16_t>(Size)};
		TotalSize += Extra;
		return true;
	};

	CSnapshotItemIndex FromIndex;
	std::bitset<CSnapshot::MAX_ITEMS> Deleted;
	if(NumDeleted)
	{
		FromIndex.AddSnapshot(*pFrom);
		for(int i = 0; i < NumDeleted; ++i)
			FromIndex.ForEach(*pFrom, *pData++, [&](int Match) { Deleted.set(Match); });
	}

	for(int i = 0; i < pFrom->NumItems(); ++i)
	{
		if(!Deleted[i] && !Append(pFrom->GetItem(i)->Key(), pFrom->GetItemSize(i), i))
			return -301;
	}

	CSnapshotItemIndex ToIndex;
	if(NumUpdated)
	{
		for(int i = NumItems - 1; i >= 0; --i)
			ToIndex.Add(aItems[i].m_Key, i);
	}

	for(int i = 0; i < NumUpdated; ++i)
	{
		if(pEnd - pData < 2)
			return -102;
		const int Type = *pData++;
		if(Type < 0 || Type > CSnapshot::MAX_TYPE)
			return -202;
		const int Id = *pData++;
		if(Id < 0 || Id > CSnapshot::MAX_ID)
			return -203;

		int ItemSize;
		if(Type < MAX_NETOBJSIZES && m_aItemSizes[Type])
			ItemSize = m_aItemSizes[Type];
		else
		{
			if(pData == pEnd)
				return -103;
			if(*pData < 0 || (size_t)*pData > std::numeric_limits<int32_t>::max() / sizeof(int32_t))
				return -204;
			ItemSize = (*pData++) * sizeof(int32_t);
		}

		const int Words = ItemSize / static_cast<int>(sizeof(int32_t));
		if(ItemSize < 0 || ItemSize % sizeof(int32_t) != 0 || pEnd - pData < Words)
			return -205;
		const int Key = static_cast<int>((static_cast<unsigned>(Type) << 16) | static_cast<unsigned>(Id));
		int Index = ToIndex.Find(Key, [&](int Item) { return aItems[Item].m_Key; });
		if(Index >= 0)
		{
			if(ItemSize != aItems[Index].m_Size)
				return -206;
		}
		else
		{
			// 先删除后重加的键仍以原始对象为增量基准，位置按首次重加的顺序追加。
			Index = NumItems;
			const int Previous = NumDeleted ? FromIndex.Find(*pFrom, Key) : -1;
			if(!Append(Key, ItemSize, Previous))
				return -302;
			if(Previous >= 0 && pFrom->GetItemSize(Previous) != ItemSize)
				return -207;
			ToIndex.Add(Key, Index);
		}

		// 同一对象重复更新时，每次都统计流量，只将最后一份差值应用到原始值。
		auto *pStats = EnsureDataStats(Type);
		if(!pStats)
			return -302;
		pStats->m_Bits += aItems[Index].m_FromIndex < 0 ? ItemSize * 8 : SnapshotDiffBits(pData, Words);
		++pStats->m_Updates;
		aItems[Index].m_UpdateOffset = static_cast<int>(pData - pWords);
		pData += Words;
	}

	// 允许调用方原地解包。正常收包和回放使用独立输出，不分配临时快照。
	std::unique_ptr<CSnapshotBuffer> pScratch;
	const auto OverlapsOutput = [&](const void *pDataStart, size_t Length) {
		const auto Output = reinterpret_cast<uintptr_t>(pTo);
		const auto Source = reinterpret_cast<uintptr_t>(pDataStart);
		return Source <= Output ? Output - Source < Length : Source - Output < TotalSize;
	};
	if(OverlapsOutput(pFrom, pFrom->TotalSize()) || OverlapsOutput(pSrcData, DataSize))
	{
		pScratch.reset(new(std::nothrow) CSnapshotBuffer);
		if(!pScratch)
			return -302;
	}

	CSnapshot *pResult = (pScratch ? pScratch.get() : pTo)->AsSnapshot();
	pResult->m_NumItems = NumItems;
	pResult->m_DataSize = static_cast<int>(TotalSize - sizeof(CSnapshot) - pResult->OffsetSize());
	int Offset = 0;
	for(int i = 0; i < NumItems; ++i)
	{
		const SItem &Item = aItems[i];
		pResult->Offsets()[i] = Offset;
		auto *pDest = reinterpret_cast<CSnapshotItem *>(pResult->DataStart() + Offset);
		Offset += sizeof(CSnapshotItem) + Item.m_Size;
		if(Item.m_UpdateOffset < 0)
		{
			mem_copy(pDest, pFrom->GetItem(Item.m_FromIndex), sizeof(CSnapshotItem) + Item.m_Size);
			continue;
		}
		pDest->m_TypeAndId = Item.m_Key;
		const int *pDiff = pWords + Item.m_UpdateOffset;
		if(Item.m_FromIndex < 0)
			mem_copy(pDest->Data(), pDiff, Item.m_Size);
		else
		{
			const int *pPast = pFrom->GetItem(Item.m_FromIndex)->Data();
			for(size_t Word = 0; Word < Item.m_Size / sizeof(int32_t); ++Word)
				pDest->Data()[Word] = static_cast<unsigned>(pPast[Word]) + static_cast<unsigned>(pDiff[Word]);
		}
	}
	if(pScratch)
		mem_copy(pTo->m_aData, pScratch->m_aData, TotalSize);
	return static_cast<int>(TotalSize);
}

// CSnapshotStorage

// 录制回放可以单独借用 CHolder。只有存储链表中的节点才拥有紧跟其后的原包和展示副本。
struct CSnapshotStorage::CBlock : CHolder
{
	size_t m_Capacity;
};

void CSnapshotStorage::Init()
{
	PurgeAll();
}

void CSnapshotStorage::PurgeAll()
{
	while(m_pFirst)
	{
		CHolder *pNext = m_pFirst->m_pNext;
		std::free(static_cast<CBlock *>(m_pFirst));
		m_pFirst = pNext;
	}
	m_pLast = nullptr;
	std::free(m_pSpare);
	m_pSpare = nullptr;
	m_apRecent.fill(nullptr);
}

void CSnapshotStorage::PurgeUntilExcept(int Tick, std::span<const int> Keep)
{
	CHolder *pEntry = m_pFirst;
	while(pEntry && pEntry->m_Tick < Tick)
	{
		CHolder *pNext = pEntry->m_pNext;
		if(!Keep.empty() && std::find(Keep.begin(), Keep.end(), pEntry->m_Tick) != Keep.end())
		{
			pEntry = pNext;
			continue;
		}

		CHolder *pPrev = pEntry->m_pPrev;
		if(pPrev)
			pPrev->m_pNext = pNext;
		else
			m_pFirst = pNext;
		if(pNext)
			pNext->m_pPrev = pPrev;
		else
			m_pLast = pPrev;

		const size_t Index = Slot(pEntry->m_Tick);
		if(m_apRecent[Index] == pEntry)
		{
			// 前方最多剩下显式保留的几份基准。若近期条目与基准同槽，恢复较早的索引。
			while(pPrev && Slot(pPrev->m_Tick) != Index)
				pPrev = pPrev->m_pPrev;
			m_apRecent[Index] = pPrev;
		}
		// 每条连接只留最近淘汰的一块。仍被插值、录像或增量解包引用的节点地址不变。
		std::free(m_pSpare);
		m_pSpare = static_cast<CBlock *>(pEntry);
		pEntry = pNext;
	}
}

void CSnapshotStorage::Add(int Tick, int64_t Tagtime, size_t DataSize, const void *pData, size_t AltDataSize, const void *pAltData)
{
	dbg_assert(DataSize <= (size_t)CSnapshot::MAX_SIZE, "Snapshot data size invalid");
	dbg_assert(AltDataSize <= (size_t)CSnapshot::MAX_SIZE, "Alt snapshot data size invalid");
	dbg_assert(!m_pLast || m_pLast->m_Tick < Tick, "Snapshots must be inserted in increasing tick order");
	if((DataSize && !pData) || (AltDataSize && !pAltData) || DataSize > CSnapshot::MAX_SIZE ||
		AltDataSize > CSnapshot::MAX_SIZE || (m_pLast && m_pLast->m_Tick >= Tick))
		return;

	static_assert(std::is_trivially_destructible_v<CBlock>);
	static_assert(alignof(CBlock) >= alignof(CSnapshot));
	constexpr size_t ALIGNMENT = alignof(CSnapshot);
	const size_t AltOffset = (DataSize + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
	const size_t Required = AltOffset + AltDataSize;
	CBlock *pBlock = m_pSpare;
	if(pBlock && pBlock->m_Capacity >= Required && pBlock->m_Capacity <= 2 * Required + 512)
	{
		m_pSpare = nullptr;
	}
	else
	{
		// 给相邻快照的尺寸波动留少量空间，大场景退出后不让峰值容量跟随整个队列循环。
		const size_t Capacity = (Required + 255) / 256 * 256;
		void *pAllocation = std::malloc(sizeof(CBlock) + Capacity);
		if(!pAllocation)
			return;
		pBlock = new(pAllocation) CBlock;
		pBlock->m_Capacity = Capacity;
	}

	// 两份数据准备好以后才发布节点，分配失败时旧链表和索引均保持原样。
	unsigned char *pBytes = reinterpret_cast<unsigned char *>(pBlock + 1);
	if(DataSize)
		mem_copy(pBytes, pData, DataSize);
	if(AltDataSize)
		mem_copy(pBytes + AltOffset, pAltData, AltDataSize);
	pBlock->m_Tick = Tick;
	pBlock->m_Tagtime = Tagtime;
	pBlock->m_pSnap = reinterpret_cast<CSnapshot *>(pBytes);
	pBlock->m_SnapSize = DataSize;
	pBlock->m_pAltSnap = AltDataSize ? reinterpret_cast<CSnapshot *>(pBytes + AltOffset) : nullptr;
	pBlock->m_AltSnapSize = AltDataSize;
	pBlock->m_pNext = nullptr;
	pBlock->m_pPrev = m_pLast;
	if(m_pLast)
		m_pLast->m_pNext = pBlock;
	else
		m_pFirst = pBlock;
	m_pLast = pBlock;
	m_apRecent[Slot(Tick)] = pBlock;
}

int CSnapshotStorage::Get(int Tick, int64_t *pTagtime, const CSnapshot **ppData, const CSnapshot **ppAltData) const
{
	const CHolder *pHolder = m_apRecent[Slot(Tick)];
	if(!pHolder || Tick < m_pFirst->m_Tick)
		return -1;
	while(pHolder->m_Tick > Tick)
	{
		pHolder = pHolder->m_pPrev;
		if(!pHolder)
			return -1;
	}
	if(pHolder->m_Tick != Tick)
		return -1;
	if(pTagtime)
		*pTagtime = pHolder->m_Tagtime;
	if(ppData)
		*ppData = pHolder->m_pSnap;
	if(ppAltData)
		*ppAltData = pHolder->m_pAltSnap;
	return pHolder->m_SnapSize;
}

// CSnapshotBuilder
void CSnapshotBuilder::Init(bool Sixup)
{
	dbg_assert(!m_Building, "Snapshot builder is already building snapshot. Call `Finish` for each call to `Init`.");

	m_DataSize = 0;
	m_NumItems = 0;
	m_Building = true;
	m_HasDroppedItem = false;
	m_Sixup = Sixup;

	for(int i = 0; i < m_NumExtendedItemTypes; i++)
	{
		AddExtendedItemType(i);
	}
}

int CSnapshotBuilder::FinishIfNoDroppedItems(CSnapshotBuffer *pSnapData)
{
	dbg_assert(m_Building, "Snapshot builder is not building snapshot. Call `FinishIfNoDroppedItems` after `Init`.");
	if(m_HasDroppedItem)
	{
		m_Building = false;
		return -1;
	}
	return Finish(pSnapData);
}

int CSnapshotBuilder::Finish(CSnapshotBuffer *pBuffer)
{
	dbg_assert(m_Building, "Snapshot builder is not building snapshot. Call `Finish` after `Init`.");
	m_Building = false;

	// flatten and make the snapshot
	dbg_assert(m_NumItems <= CSnapshot::MAX_ITEMS, "Too many snap items");
	CSnapshot *pSnap = pBuffer->AsSnapshot();
	pSnap->m_DataSize = m_DataSize;
	pSnap->m_NumItems = m_NumItems;
	const size_t TotalSize = pSnap->TotalSize();
	dbg_assert(TotalSize <= (size_t)CSnapshot::MAX_SIZE, "Snapshot too large");
	mem_copy(pSnap->Offsets(), m_aOffsets, pSnap->OffsetSize());
	mem_copy(pSnap->DataStart(), m_aData, m_DataSize);
	return TotalSize;
}

int CSnapshotBuilder::GetTypeFromIndex(int Index) const
{
	return CSnapshot::MAX_EXTENDED_TYPE - Index;
}

bool CSnapshotBuilder::AddExtendedItemType(int Index)
{
	dbg_assert(m_Building, "Snapshot builder is not building snapshot. Call `AddExtendedItemType` between `Init` and `Finish`.");
	dbg_assert(0 <= Index && Index < m_NumExtendedItemTypes, "Index out of range: %d", Index);

	int *pUuidItem = static_cast<int *>(NewItemRaw(0, GetTypeFromIndex(Index), sizeof(CUuid))); // NETOBJTYPE_EX
	if(pUuidItem == nullptr)
	{
		return false;
	}

	const int TypeId = m_aExtendedItemTypes[Index];
	const CUuid Uuid = g_UuidManager.GetUuid(TypeId);
	UuidToInts(Uuid, pUuidItem, UUID_INT_SIZE);
	return true;
}

int CSnapshotBuilder::GetExtendedItemTypeIndex(int TypeId)
{
	for(int i = 0; i < m_NumExtendedItemTypes; i++)
	{
		if(m_aExtendedItemTypes[i] == TypeId)
		{
			return i;
		}
	}
	dbg_assert(m_NumExtendedItemTypes < MAX_EXTENDED_ITEM_TYPES, "too many extended item types");
	int Index = m_NumExtendedItemTypes;
	m_NumExtendedItemTypes++;
	m_aExtendedItemTypes[Index] = TypeId;
	if(AddExtendedItemType(Index))
	{
		return Index;
	}
	m_NumExtendedItemTypes--;
	return -1;
}

bool CSnapshotBuilder::NewItem(int Type, int Id, const void *pData, int Size)
{
	dbg_assert(m_Building, "Snapshot builder is not building snapshot. Call `NewItem` between `Init` and `Finish`.");
	if(m_HasDroppedItem)
	{
		return false;
	}
	void *pUninitData = NewItemRaw(Type, Id, Size);
	if(!pUninitData)
	{
		m_HasDroppedItem = true;
		return false;
	}
	mem_copy(pUninitData, pData, Size);
	return true;
}

void *CSnapshotBuilder::NewItemRaw(int Type, int Id, int Size)
{
	dbg_assert(m_Building, "Snapshot builder is not building snapshot. Call `NewItemRaw` between `Init` and `Finish`.");
	const bool Extended = Type >= OFFSET_UUID;
	dbg_assert((Type >= 0 && Type <= CSnapshot::MAX_TYPE) || Extended || (m_Sixup && Type >= -CSnapshot::MAX_TYPE && Type < 0), "Invalid snap item Type: %d", Type);
	dbg_assert(Id >= 0 && Id <= CSnapshot::MAX_ID, "Invalid snap item Id: %d", Id);
	dbg_assert(Size >= 0 && Size % sizeof(int32_t) == 0, "Invalid snap item Size: %d", Size);

	// 增量解包后的单项也可能超过快照容量，沿用构建失败返回。
	if((size_t)Size > CSnapshot::MAX_SIZE - sizeof(CSnapshot) - sizeof(CSnapshotItem) - sizeof(int))
	{
		return nullptr;
	}

	// 先解析扩展类型：UUID 说明项也要占用一个 item，必须计入下面的容量检查。
	if(Extended)
	{
		dbg_assert(g_UuidManager.IsValidId(Type), "type id must be registered");
		const int ExtendedItemTypeIndex = GetExtendedItemTypeIndex(Type);
		if(ExtendedItemTypeIndex == -1)
		{
			return nullptr;
		}
		Type = GetTypeFromIndex(ExtendedItemTypeIndex);
	}

	if(m_NumItems >= CSnapshot::MAX_ITEMS)
	{
		return nullptr;
	}

	const size_t OffsetSize = (m_NumItems + 1) * sizeof(int);
	const size_t ItemSize = sizeof(CSnapshotItem) + Size;
	if(sizeof(CSnapshot) + OffsetSize + m_DataSize + ItemSize > CSnapshot::MAX_SIZE)
	{
		return nullptr;
	}

	CSnapshotItem *pObj = (CSnapshotItem *)(m_aData + m_DataSize);

	if(m_Sixup && !Extended)
	{
		if(Type >= 0)
			Type = Obj_SixToSeven(Type);
		else
			Type *= -1;

		if(Type < 0)
			return pObj;
	}
	else if(Type < 0)
		return nullptr;

	pObj->m_TypeAndId = static_cast<int>((static_cast<unsigned>(Type) << 16) | static_cast<unsigned>(Id));
	m_aOffsets[m_NumItems] = m_DataSize;
	m_DataSize += ItemSize;
	m_NumItems++;

	mem_zero(pObj->Data(), Size);
	return pObj->Data();
}
