/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */

#include "datafile.h"

#include "uuid_manager.h"

#include <base/borrowed_allocator.h>
#include <base/bytes.h>
#include <base/hash_ctxt.h>
#include <base/log.h>
#include <base/math.h>
#include <base/system.h>

#include <engine/storage.h>

#include <zlib.h>

#include <atomic>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <new>
#include <unordered_set>
#include <utility>

static constexpr int MAX_ITEM_TYPE = 0xFFFF;
static constexpr int MAX_ITEM_ID = 0xFFFF;
static constexpr int OFFSET_UUID_TYPE = 0x8000;

static inline void SwapEndianInPlace(void *pObj, size_t Size)
{
#if defined(CONF_ARCH_ENDIAN_BIG)
	swap_endian(pObj, sizeof(int), Size / sizeof(int));
#endif
}

template<typename T>
static inline void SwapEndianInPlace(T *pObj)
{
	static_assert(sizeof(T) % sizeof(int) == 0);
	SwapEndianInPlace(pObj, sizeof(T));
}

static inline int SwapEndianInt(int Number)
{
	SwapEndianInPlace(&Number);
	return Number;
}

namespace
{

	class CItemEx
	{
	public:
		int m_aUuid[UUID_INT_SIZE];

		static CItemEx FromUuid(CUuid Uuid)
		{
			CItemEx Result;
			UuidToInts(Uuid, Result.m_aUuid);
			return Result;
		}

		CUuid ToUuid() const
		{
			return UuidFromInts(m_aUuid);
		}
	};

	class CDatafileItemType
	{
	public:
		int m_Type;
		int m_Start;
		int m_Num;
	};

	class CDatafileItem
	{
	public:
		unsigned m_TypeAndId;
		int m_Size;

		int Type() const
		{
			return (m_TypeAndId >> 16u) & MAX_ITEM_TYPE;
		}

		int Id() const
		{
			return m_TypeAndId & MAX_ITEM_ID;
		}
	};

	class CDatafileHeader
	{
	public:
		char m_aId[4];
		int m_Version;
		int m_Size;
		int m_Swaplen;
		int m_NumItemTypes;
		int m_NumItems;
		int m_NumRawData;
		int m_ItemSize;
		int m_DataSize;

		constexpr size_t SizeOffset()
		{
			// The size of these members is not included in m_Size and m_Swaplen
			return sizeof(m_aId) + sizeof(m_Version) + sizeof(m_Size) + sizeof(m_Swaplen);
		}
	};

	class CDatafileInfo
	{
	public:
		CDatafileItemType *m_pItemTypes;
		int *m_pItemOffsets;
		int *m_pDataOffsets;
		int *m_pDataSizes;

		char *m_pItemStart;
	};

} // namespace

class CDataProcessorWrapper
{
public:
	FDataProcessor m_DataProcessor;
	size_t m_MaxInputSize = std::numeric_limits<size_t>::max();
};

// 顺序扫描整文件计算 CRC32 与 SHA-256。成功时输出实际字节数；
// 读取计数非法或seek失败时返回 false，输出不完整。
bool ScanDatafileIdentity(CDataFileReader::IOperations &Operations, IOHANDLE File, unsigned &Crc, SHA256_DIGEST &Sha256, int64_t &Size)
{
	if(io_seek(File, 0, IOSEEK_START) != 0)
		return false;
	SHA256_CTX Sha256Ctxt;
	sha256_init(&Sha256Ctxt);
	unsigned ResultCrc = 0;
	int64_t ResultSize = 0;
	unsigned char aBuffer[64 * 1024];
	while(true)
	{
		const unsigned Bytes = Operations.Read(File, aBuffer, sizeof(aBuffer));
		if(Bytes > sizeof(aBuffer) || (int64_t)Bytes > std::numeric_limits<int>::max() - ResultSize)
			return false;
		if(Bytes == 0)
			break;
		ResultSize += Bytes;
		ResultCrc = crc32(ResultCrc, aBuffer, Bytes);
		sha256_update(&Sha256Ctxt, aBuffer, Bytes);
	}
	Sha256 = sha256_finish(&Sha256Ctxt);
	Crc = ResultCrc;
	Size = ResultSize;
	return true;
}

class CDatafile
{
public:
	IOHANDLE m_File;
	CDataFileReader::IOperations *m_pOperations;
	unsigned m_FileSize;
	SHA256_DIGEST m_Sha256;
	unsigned m_Crc;
	// 文件身份延迟计算：Open 不扫描整文件，首次 Sha256()/Crc() 时在锁内
	// 算好两者并缓存；失败保持未计算，下次请求可重试。独立堆分配的互斥量
	// 随 Close 删除（CDatafile 本身用 malloc 裸分配，成员原地构造不可靠）。
	std::mutex *m_pIdentityMutex = nullptr;
	std::atomic<bool> m_IdentityComputed = false;

	void EnsureIdentity()
	{
		if(m_IdentityComputed.load(std::memory_order_acquire))
			return;
		CDataFileReader::IOperations DefaultOperations;
		auto &Operations = m_pOperations ? *m_pOperations : DefaultOperations;
		const std::lock_guard<std::mutex> Lock(*m_pIdentityMutex);
		if(m_IdentityComputed.load(std::memory_order_acquire))
			return;
		unsigned Crc = 0;
		SHA256_DIGEST Sha256{};
		int64_t Size = 0;
		if(ScanDatafileIdentity(Operations, m_File, Crc, Sha256, Size) && Size == m_FileSize)
		{
			m_Crc = Crc;
			m_Sha256 = Sha256;
			m_IdentityComputed.store(true, std::memory_order_release);
		}
		else
		{
			log_error("datafile", "failed to calculate file identity");
		}
	}
	CDatafileInfo m_Info;
	CDatafileHeader m_Header;
	int m_DataStartOffset;
	void **m_ppDataPtrs;
	CDataProcessorWrapper **m_ppDataProcessors;
	CDatafileItem **m_ppOverriddenItems;
	int *m_pDataSizes;
	char *m_pData;

	int GetFileDataSize(int Index) const
	{
		dbg_assert(Index >= 0 && Index < m_Header.m_NumRawData, "Invalid Index: %d", Index);

		if(Index == m_Header.m_NumRawData - 1)
		{
			return m_Header.m_DataSize - m_Info.m_pDataOffsets[Index];
		}

		return m_Info.m_pDataOffsets[Index + 1] - m_Info.m_pDataOffsets[Index];
	}

	int GetDataSize(int Index) const
	{
		// 无效索引和已加载失败的数据块没有可用长度。
		if(Index < 0 || Index >= m_Header.m_NumRawData || m_pDataSizes[Index] < 0)
		{
			return 0;
		}

		if(m_ppDataPtrs[Index] == nullptr)
		{
			if(m_Info.m_pDataSizes != nullptr)
			{
				return m_Info.m_pDataSizes[Index];
			}
			else
			{
				return GetFileDataSize(Index);
			}
		}

		return m_pDataSizes[Index];
	}

	bool IsDataFailed(int Index) const
	{
		return Index >= 0 && Index < m_Header.m_NumRawData && m_pDataSizes[Index] < 0;
	}

	void *GetData(int Index, bool Swap) const
	{
		// Invalid data indices may appear in map items
		if(Index < 0 || Index >= m_Header.m_NumRawData)
		{
			return nullptr;
		}

		// Data already loaded
		if(m_ppDataPtrs[Index] != nullptr)
		{
			return m_ppDataPtrs[Index];
		}

		// Don't try to load the data again if it previously failed
		if(m_pDataSizes[Index] < 0)
		{
			return nullptr;
		}

		const unsigned DataSize = GetFileDataSize(Index);
		const size_t InputSize = m_Info.m_pDataSizes ? (size_t)m_Info.m_pDataSizes[Index] : DataSize;
		if(m_ppDataProcessors[Index] && InputSize > m_ppDataProcessors[Index]->m_MaxInputSize)
		{
			log_error("datafile", "data exceeds processor input budget. index=%d size=%" PRIzu, Index, InputSize);
			m_pDataSizes[Index] = -1;
			return nullptr;
		}
		CDataFileReader::IOperations DefaultOperations;
		auto &Operations = m_pOperations ? *m_pOperations : DefaultOperations;
		if(m_Info.m_pDataSizes != nullptr)
		{
			// v4 has compressed data
			const unsigned OriginalUncompressedSize = m_Info.m_pDataSizes[Index];
			log_trace("datafile", "loading data. index=%d size=%d uncompressed=%d", Index, DataSize, OriginalUncompressedSize);
			if(OriginalUncompressedSize == 0)
			{
				log_error("datafile", "data size invalid. data will be ignored. index=%d size=%d uncompressed=%d", Index, DataSize, OriginalUncompressedSize);
				m_ppDataPtrs[Index] = nullptr;
				m_pDataSizes[Index] = -1;
				return nullptr;
			}

			// read the compressed data
			void *pCompressedData = Operations.Allocate(DataSize);
			if(pCompressedData == nullptr)
			{
				log_error("datafile", "out of memory. could not allocate memory for compressed data. index=%d size=%d", Index, DataSize);
				m_ppDataPtrs[Index] = nullptr;
				m_pDataSizes[Index] = -1;
				return nullptr;
			}
			unsigned ActualDataSize = 0;
			if(io_seek(m_File, m_DataStartOffset + m_Info.m_pDataOffsets[Index], IOSEEK_START) == 0)
			{
				ActualDataSize = Operations.Read(m_File, pCompressedData, DataSize);
			}
			if(DataSize != ActualDataSize)
			{
				log_error("datafile", "truncation error. could not read all compressed data. index=%d wanted=%d got=%d", Index, DataSize, ActualDataSize);
				free(pCompressedData);
				m_ppDataPtrs[Index] = nullptr;
				m_pDataSizes[Index] = -1;
				return nullptr;
			}

			// decompress the data
			m_ppDataPtrs[Index] = Operations.Allocate(OriginalUncompressedSize);
			if(m_ppDataPtrs[Index] == nullptr)
			{
				free(pCompressedData);
				log_error("datafile", "out of memory. could not allocate memory for uncompressed data. index=%d size=%d", Index, OriginalUncompressedSize);
				m_pDataSizes[Index] = -1;
				return nullptr;
			}
			unsigned long UncompressedSize = OriginalUncompressedSize;
			const int Result = uncompress(static_cast<Bytef *>(m_ppDataPtrs[Index]), &UncompressedSize, static_cast<Bytef *>(pCompressedData), DataSize);
			free(pCompressedData);
			if(Result != Z_OK || UncompressedSize != OriginalUncompressedSize)
			{
				log_error("datafile", "failed to uncompress data. index=%d result=%d wanted=%d got=%ld", Index, Result, OriginalUncompressedSize, UncompressedSize);
				free(m_ppDataPtrs[Index]);
				m_ppDataPtrs[Index] = nullptr;
				m_pDataSizes[Index] = -1;
				return nullptr;
			}
			m_pDataSizes[Index] = OriginalUncompressedSize;
		}
		else
		{
			log_trace("datafile", "loading data. index=%d size=%d", Index, DataSize);
			m_ppDataPtrs[Index] = Operations.Allocate(DataSize);
			if(m_ppDataPtrs[Index] == nullptr)
			{
				log_error("datafile", "out of memory. could not allocate memory for uncompressed data. index=%d size=%d", Index, DataSize);
				m_pDataSizes[Index] = -1;
				return nullptr;
			}
			unsigned ActualDataSize = 0;
			if(io_seek(m_File, m_DataStartOffset + m_Info.m_pDataOffsets[Index], IOSEEK_START) == 0)
			{
				ActualDataSize = Operations.Read(m_File, m_ppDataPtrs[Index], DataSize);
			}
			if(DataSize != ActualDataSize)
			{
				log_error("datafile", "truncation error. could not read all uncompressed data. index=%d wanted=%d got=%d", Index, DataSize, ActualDataSize);
				free(m_ppDataPtrs[Index]);
				m_ppDataPtrs[Index] = nullptr;
				m_pDataSizes[Index] = -1;
				return nullptr;
			}
			m_pDataSizes[Index] = DataSize;
		}
		if(Swap)
		{
			SwapEndianInPlace(m_ppDataPtrs[Index], m_pDataSizes[Index]);
		}

		if(m_ppDataProcessors[Index] != nullptr)
		{
			const auto [pNewData, NewSize] = m_ppDataProcessors[Index]->m_DataProcessor(m_ppDataPtrs[Index], m_pDataSizes[Index]);
			if(pNewData == nullptr || NewSize > (size_t)std::numeric_limits<int>::max())
			{
				free(pNewData);
				m_ppDataPtrs[Index] = nullptr;
				m_pDataSizes[Index] = -1;
				return nullptr;
			}
			m_ppDataPtrs[Index] = pNewData;
			m_pDataSizes[Index] = static_cast<int>(NewSize);
		}

		return m_ppDataPtrs[Index];
	}

	void AddDataProcessor(int Index, size_t MaxInputSize, FDataProcessor DataProcessor) const
	{
		dbg_assert(Index >= 0 && Index < m_Header.m_NumRawData, "Index invalid: %d", Index);
		dbg_assert(m_ppDataProcessors[Index] == nullptr, "Data already intercepted: %d", Index);

		m_ppDataProcessors[Index] = new CDataProcessorWrapper;
		m_ppDataProcessors[Index]->m_MaxInputSize = MaxInputSize;
		m_ppDataProcessors[Index]->m_DataProcessor = std::move(DataProcessor);
	}

	int GetFileItemSize(int Index) const
	{
		dbg_assert(Index >= 0 && Index < m_Header.m_NumItems, "Invalid Index: %d", Index);

		if(m_ppOverriddenItems[Index] != nullptr)
		{
			return m_ppOverriddenItems[Index]->m_Size + sizeof(CDatafileItem);
		}

		if(Index == m_Header.m_NumItems - 1)
		{
			return m_Header.m_ItemSize - m_Info.m_pItemOffsets[Index];
		}

		return m_Info.m_pItemOffsets[Index + 1] - m_Info.m_pItemOffsets[Index];
	}

	int GetItemSize(int Index) const
	{
		return GetFileItemSize(Index) - sizeof(CDatafileItem);
	}

	CDatafileItem *GetItem(int Index) const
	{
		dbg_assert(Index >= 0 && Index < m_Header.m_NumItems, "Invalid Index: %d", Index);

		if(m_ppOverriddenItems[Index] != nullptr)
		{
			return m_ppOverriddenItems[Index];
		}
		return static_cast<CDatafileItem *>(static_cast<void *>(m_Info.m_pItemStart + m_Info.m_pItemOffsets[Index]));
	}

	bool OverrideItemData(int Index, const void *pData, size_t Size) const
	{
		const CDatafileItem *pCurrentItem = GetItem(Index);
		dbg_assert(m_ppOverriddenItems[Index] == nullptr, "Item already overridden: %d", Index);
		dbg_assert(Size == 0 || pData != nullptr, "Data missing"); // 无数据的条目允许
		dbg_assert(Size <= (size_t)std::numeric_limits<int>::max(), "Data too large");
		dbg_assert(Size % sizeof(int) == 0, "Invalid data boundary");
		m_ppOverriddenItems[Index] = static_cast<CDatafileItem *>(malloc(sizeof(CDatafileItem) + Size));
		if(m_ppOverriddenItems[Index] == nullptr)
		{
			log_error("datafile", "out of memory. could not allocate memory for overridden item data. index=%d size=%" PRIzu, Index, Size);
			return false;
		}
		m_ppOverriddenItems[Index]->m_TypeAndId = pCurrentItem->m_TypeAndId;
		m_ppOverriddenItems[Index]->m_Size = Size;
		if(pData)
		{
			mem_copy(static_cast<void *>(m_ppOverriddenItems[Index] + 1), pData, Size);
		}
		return true;
	}

	bool Validate(IAllocationResource *pMemory) const
	{
#define Check(Test, ErrorMessage, ...) \
	do \
	{ \
		if(!(Test)) \
		{ \
			log_error("datafile", "invalid file information: " ErrorMessage, ##__VA_ARGS__); \
			return false; \
		} \
	} while(false)

		// validate item types
		using CValidationSet = std::unordered_set<int, std::hash<int>, std::equal_to<int>, CBorrowedAllocator<int>>;
		int64_t CountedItems = 0;
		CValidationSet UsedItemTypes{CBorrowedAllocator<int>{pMemory}};
		for(int Index = 0; Index < m_Header.m_NumItemTypes; Index++)
		{
			const CDatafileItemType &ItemType = m_Info.m_pItemTypes[Index];
			Check(ItemType.m_Type >= 0 && ItemType.m_Type <= MAX_ITEM_TYPE, "item type has invalid type. index=%d type=%d", Index, ItemType.m_Type);
			const auto [_, Inserted] = UsedItemTypes.insert(ItemType.m_Type);
			Check(Inserted, "item type has duplicate type. index=%d type=%d", Index, ItemType.m_Type);
			Check(ItemType.m_Num > 0, "item type has invalid number of items. index=%d type=%d num=%d", Index, ItemType.m_Type, ItemType.m_Num);
			Check(ItemType.m_Start == CountedItems, "item type has invalid start. index=%d type=%d start=%d", Index, ItemType.m_Type, ItemType.m_Start);
			CountedItems += ItemType.m_Num;
			if(CountedItems > m_Header.m_NumItems)
			{
				break;
			}
		}
		Check(CountedItems == m_Header.m_NumItems, "mismatched number of items in item types. counted=%" PRId64 " header=%d", CountedItems, m_Header.m_NumItems);

		// validate item offsets
		int PrevItemOffset = -1;
		for(int Index = 0; Index < m_Header.m_NumItems; Index++)
		{
			const int Offset = m_Info.m_pItemOffsets[Index];
			if(Index == 0)
			{
				Check(Offset == 0, "first item offset is not zero. offset=%d", Offset);
			}
			else
			{
				Check(Offset % sizeof(int) == 0, "item offset not integer aligned. index=%d offset=%d", Index, Offset);
				Check(Offset > PrevItemOffset, "item offset not greater than previous. index=%d offset=%d previous=%d", Index, Offset, PrevItemOffset);
			}
			Check(Offset < m_Header.m_ItemSize, "item offset larger than total item size. index=%d offset=%d total=%d", Index, Offset, m_Header.m_ItemSize);
			PrevItemOffset = Offset;
		}

		// validate item sizes, types and IDs
		int64_t TotalItemSize = 0;
		for(int TypeIndex = 0; TypeIndex < m_Header.m_NumItemTypes; TypeIndex++)
		{
			CValidationSet UsedItemIds{CBorrowedAllocator<int>{pMemory}};
			const CDatafileItemType &ItemType = m_Info.m_pItemTypes[TypeIndex];
			for(int ItemIndex = ItemType.m_Start; ItemIndex < ItemType.m_Start + ItemType.m_Num; ItemIndex++)
			{
				const int FileItemSize = GetFileItemSize(ItemIndex);
				Check(FileItemSize >= (int)sizeof(CDatafileItem), "map item too small for header. type_index=%d item_index=%d size=%d header=%d", TypeIndex, ItemIndex, FileItemSize, (int)sizeof(CDatafileItem));
				const CDatafileItem *pItem = GetItem(ItemIndex);
				Check(pItem->Type() == ItemType.m_Type, "mismatched item type. type_index=%d item_index=%d type=%d expected=%d", TypeIndex, ItemIndex, pItem->Type(), ItemType.m_Type);
				// Many old maps contain duplicate map items of type ITEMTYPE_EX due to a bug in DDNet tools.
				if(pItem->Type() != ITEMTYPE_EX)
				{
					const auto [_, Inserted] = UsedItemIds.insert(pItem->Id());
					Check(Inserted, "map item has duplicate ID. type_index=%d item_index=%d type=%d ID=%d", TypeIndex, ItemIndex, pItem->Type(), pItem->Id());
				}
				Check(pItem->m_Size >= 0, "map item size invalid. type_index=%d item_index=%d size=%d", TypeIndex, ItemIndex, pItem->m_Size);
				Check(pItem->m_Size % sizeof(int) == 0, "map item size not integer aligned. type_index=%d item_index=%d size=%d", TypeIndex, ItemIndex, pItem->m_Size);
				Check(pItem->m_Size == GetItemSize(ItemIndex), "map item size does not match file. type_index=%d item_index=%d size=%d file_size=%d", TypeIndex, ItemIndex, pItem->m_Size, GetItemSize(ItemIndex));
				TotalItemSize += FileItemSize;
				if(TotalItemSize > m_Header.m_ItemSize)
				{
					break;
				}
			}
		}
		Check(TotalItemSize == m_Header.m_ItemSize, "mismatched total item size. expected=%" PRId64 " header=%d", TotalItemSize, m_Header.m_ItemSize);

		// validate data offsets
		int PrevDataOffset = -1;
		for(int Index = 0; Index < m_Header.m_NumRawData; Index++)
		{
			const int Offset = m_Info.m_pDataOffsets[Index];
			if(Index == 0)
			{
				Check(Offset == 0, "first data offset must be zero. offset=%d", Offset);
			}
			else
			{
				Check(Offset > PrevDataOffset, "data offset not greater than previous. index=%d offset=%d previous=%d", Index, Offset, PrevDataOffset);
			}
			Check(Offset < m_Header.m_DataSize, "data offset larger than total data size. index=%d offset=%d total=%d", Index, Offset, m_Header.m_DataSize);
			PrevDataOffset = Offset;
		}

		// validate data sizes
		if(m_Info.m_pDataSizes != nullptr)
		{
			for(int Index = 0; Index < m_Header.m_NumRawData; Index++)
			{
				const int Size = m_Info.m_pDataSizes[Index];
				Check(Size >= 0, "data size invalid. index=%d size=%d", Index, Size);
				if(Size == 0)
				{
					// Data of size zero is not allowed, but due to existing maps with this quirk we instead allow
					// the file to be loaded and fail loading the data in the GetData function if the size is zero.
					log_warn("datafile", "invalid file information: data size invalid. index=%d size=%d", Index, Size);
				}
			}
		}

		return true;
#undef Check
	}
};

CDataFileReader::~CDataFileReader()
{
	Close();
}

CDataFileReader &CDataFileReader::operator=(CDataFileReader &&Other)
{
	if(this == &Other)
		return *this;
	Close();
	m_pDataFile = std::exchange(Other.m_pDataFile, nullptr);
	return *this;
}

bool CDataFileReader::Open(class IStorage *pStorage, const char *pFilename, int StorageType)
{
	return Open(pStorage, pFilename, StorageType, nullptr);
}

bool CDataFileReader::Open(class IStorage *pStorage, const char *pFilename, int StorageType, IAllocationResource *pValidationMemory)
{
	return Open(pStorage, pFilename, StorageType, pValidationMemory, nullptr);
}

int64_t CDataFileReader::IOperations::Length(IOHANDLE File) noexcept { return io_length(File); }
unsigned CDataFileReader::IOperations::Read(IOHANDLE File, void *pData, unsigned Size) noexcept { return io_read(File, pData, Size); }
void *CDataFileReader::IOperations::Allocate(size_t Size) noexcept { return malloc(Size); }

bool CDataFileReader::Open(class IStorage *pStorage, const char *pFilename, int StorageType, IAllocationResource *pValidationMemory, IOperations *pOperations)
try
{
	dbg_assert(m_pDataFile == nullptr, "File already open");

	log_trace("datafile", "loading '%s'", pFilename);

	IOHANDLE File = pStorage->OpenFile(pFilename, IOFLAG_READ, StorageType);
	std::unique_ptr<void, decltype(&io_close)> FileOwner(File, io_close);
	if(!File)
	{
		log_error("datafile", "failed to open file '%s' for reading", pFilename);
		return false;
	}
	IOperations DefaultOperations;
	auto &Operations = pOperations ? *pOperations : DefaultOperations;
	const int64_t ReportedSize = Operations.Length(File);
	if(ReportedSize < (int64_t)sizeof(CDatafileHeader) || ReportedSize > std::numeric_limits<int>::max())
	{
		log_error("datafile", "file size is not representable. size=%" PRId64, ReportedSize);
		return false;
	}

	// 文件身份（CRC32/SHA-256）延迟到首次 Sha256()/Crc() 调用时计算：
	// 内置标量 SHA-256 对 915 MB 文件的整文件扫描约需数秒，同步放在 Open 中
	// 会卡住编辑器主线程，而绝大多数打开路径根本不需要立刻知道身份。
	// 仅当报告长度与头部字段推导的总长不一致（Length 被篡改/文件在打开
	// 期间变化）时，才扫描实际字节确定真实长度并顺带算好身份。
	int64_t FileSize = ReportedSize;
	unsigned IdentityCrc = 0;
	SHA256_DIGEST IdentitySha256{};
	bool IdentityReady = false;

	// read header
	CDatafileHeader Header;
	if(Operations.Read(File, &Header, sizeof(Header)) != sizeof(Header))
	{
		log_error("datafile", "could not read file header. file truncated or not a datafile.");
		return false;
	}

	// check header magic
	if((Header.m_aId[0] != 'A' || Header.m_aId[1] != 'T' || Header.m_aId[2] != 'A' || Header.m_aId[3] != 'D') &&
		(Header.m_aId[0] != 'D' || Header.m_aId[1] != 'A' || Header.m_aId[2] != 'T' || Header.m_aId[3] != 'A'))
	{
		log_error("datafile", "wrong header magic. magic=%x%x%x%x", Header.m_aId[0], Header.m_aId[1], Header.m_aId[2], Header.m_aId[3]);
		return false;
	}

	SwapEndianInPlace(&Header);

	// check header version
	if(Header.m_Version != 3 && Header.m_Version != 4)
	{
		log_error("datafile", "unsupported header version. version=%d", Header.m_Version);
		return false;
	}

	// validate header information
	if(Header.m_NumItemTypes < 0 ||
		Header.m_NumItemTypes > MAX_ITEM_TYPE + 1 ||
		Header.m_NumItems < 0 ||
		Header.m_NumRawData < 0 ||
		Header.m_ItemSize < 0 ||
		Header.m_ItemSize % sizeof(int) != 0 ||
		Header.m_DataSize < 0)
	{
		log_error("datafile", "invalid header information. num_types=%d num_items=%d num_data=%d item_size=%d data_size=%d",
			Header.m_NumItemTypes, Header.m_NumItems, Header.m_NumRawData, Header.m_ItemSize, Header.m_DataSize);
		return false;
	}

	// calculate and validate sizes
	int64_t Size = 0;
	Size += (int64_t)Header.m_NumItemTypes * sizeof(CDatafileItemType);
	Size += (int64_t)Header.m_NumItems * sizeof(int);
	Size += (int64_t)Header.m_NumRawData * sizeof(int);
	int64_t SizeFix = 0;
	if(Header.m_Version == 4) // v4 has uncompressed data sizes as well
	{
		// The size of the uncompressed data sizes was not included in
		// Header.m_Size and Header.m_Swaplen of version 4 maps prior
		// to commit 3dd1ea0d8f6cb442ac41bd223279f41d1ed1b2bb. We also
		// support loading maps created prior to this commit by fixing
		// the sizes transparently when loading.
		SizeFix = (int64_t)Header.m_NumRawData * sizeof(int);
		Size += SizeFix;
	}
	Size += Header.m_ItemSize;

	if((int64_t)sizeof(Header) + Size + (int64_t)Header.m_DataSize != FileSize)
	{
		// 报告长度（含被篡改的测试注入长度）与头部推导不一致时，扫描实际字节
		// 确定真实长度；头部自洽但报告错误的历史文件仍可打开，且身份顺带算好。
		int64_t ActualSize = 0;
		if(!ScanDatafileIdentity(Operations, File, IdentityCrc, IdentitySha256, ActualSize))
		{
			log_error("datafile", "file grew beyond the supported size or read returned an invalid byte count");
			return false;
		}
		FileSize = ActualSize;
		IdentityReady = true;
		if(io_seek(File, (int64_t)sizeof(CDatafileHeader), IOSEEK_START) != 0)
		{
			log_error("datafile", "could not seek to metadata after calculating hashes");
			return false;
		}
	}

	if((int64_t)sizeof(Header) + Size + (int64_t)Header.m_DataSize != FileSize)
	{
		log_error("datafile", "invalid header data size or truncated file. data_size=%d file_size=%" PRId64, Header.m_DataSize, FileSize);
		return false;
	}

	const int64_t HeaderFileSize = (int64_t)Header.m_Size + Header.SizeOffset();
	if(HeaderFileSize != FileSize)
	{
		if(SizeFix != 0 && HeaderFileSize + SizeFix == FileSize)
		{
			log_warn("datafile", "fixing invalid header size. size=%d fix=+%" PRId64, Header.m_Size, SizeFix);
			Header.m_Size += SizeFix;
		}
		else
		{
			log_error("datafile", "invalid header size or truncated file. size=%" PRId64 " actual=%" PRId64, HeaderFileSize, FileSize);
			return false;
		}
	}

	const int64_t HeaderSwaplen = (int64_t)Header.m_Swaplen + Header.SizeOffset();
	const int64_t FileSizeSwaplen = FileSize - Header.m_DataSize;
	if(HeaderSwaplen != FileSizeSwaplen)
	{
		if(Header.m_Swaplen % sizeof(int) == 0 && SizeFix != 0 && HeaderSwaplen + SizeFix == FileSizeSwaplen)
		{
			log_warn("datafile", "fixing invalid header swaplen. swaplen=%d fix=+%" PRId64, Header.m_Swaplen, SizeFix);
			Header.m_Swaplen += SizeFix;
		}
		else
		{
			log_error("datafile", "invalid header swaplen or truncated file. swaplen=%" PRId64 " actual=%" PRId64, HeaderSwaplen, FileSizeSwaplen);
			return false;
		}
	}

	constexpr int64_t MaxAllocSize = (int64_t)2 * 1024 * 1024 * 1024;
	int64_t AllocSize = Size;
	AllocSize += sizeof(CDatafile); // add space for info structure
	AllocSize += (int64_t)Header.m_NumRawData * sizeof(void *); // add space for data pointers
	AllocSize += (int64_t)Header.m_NumRawData * sizeof(CDataProcessorWrapper *); // add space for data interceptors
	AllocSize += (int64_t)Header.m_NumItems * sizeof(CDatafileItem *); // add space for item overrides
	AllocSize += (int64_t)Header.m_NumRawData * sizeof(int); // add space for data sizes
	if(AllocSize > MaxAllocSize)
	{
		log_error("datafile", "file too large. alloc_size=%" PRId64 " max=%" PRId64, AllocSize, MaxAllocSize);
		return false;
	}

	std::unique_ptr<std::mutex> pIdentityMutexOwner = std::make_unique<std::mutex>();
	CDatafile *pTmpDataFile = static_cast<CDatafile *>(malloc(AllocSize));
	std::unique_ptr<CDatafile, decltype(&free)> Candidate(pTmpDataFile, free);
	if(pTmpDataFile == nullptr)
	{
		log_error("datafile", "out of memory. could not allocate memory for datafile. alloc_size=%" PRId64, AllocSize);
		return false;
	}
	pTmpDataFile->m_Header = Header;
	pTmpDataFile->m_pOperations = pOperations;
	pTmpDataFile->m_DataStartOffset = sizeof(CDatafileHeader) + Size;
	pTmpDataFile->m_ppDataPtrs = (void **)(pTmpDataFile + 1);
	pTmpDataFile->m_ppDataProcessors = (CDataProcessorWrapper **)(pTmpDataFile->m_ppDataPtrs + Header.m_NumRawData);
	pTmpDataFile->m_ppOverriddenItems = (CDatafileItem **)(pTmpDataFile->m_ppDataProcessors + Header.m_NumRawData);
	pTmpDataFile->m_pDataSizes = (int *)(pTmpDataFile->m_ppOverriddenItems + Header.m_NumItems);
	pTmpDataFile->m_pData = (char *)(pTmpDataFile->m_pDataSizes + Header.m_NumRawData);
	pTmpDataFile->m_FileSize = FileSize;
	pTmpDataFile->m_Sha256 = IdentitySha256;
	pTmpDataFile->m_Crc = IdentityCrc;
	new(&pTmpDataFile->m_IdentityComputed) std::atomic<bool>(IdentityReady);

	// clear the data pointers and sizes
	mem_zero(pTmpDataFile->m_ppDataPtrs, Header.m_NumRawData * sizeof(void *));
	mem_zero(pTmpDataFile->m_ppDataProcessors, Header.m_NumRawData * sizeof(CDataProcessorWrapper *));
	mem_zero(pTmpDataFile->m_ppOverriddenItems, Header.m_NumItems * sizeof(CDatafileItem *));
	mem_zero(pTmpDataFile->m_pDataSizes, Header.m_NumRawData * sizeof(int));

	// read types, offsets, sizes and item data
	const unsigned ReadSize = Operations.Read(File, pTmpDataFile->m_pData, Size);
	if((int64_t)ReadSize != Size)
	{
		log_error("datafile", "truncation error. could not read all item data. wanted=%" PRId64 " got=%d", Size, ReadSize);
		return false;
	}

	// The swap len also includes the size of the header (without the size offset), but the header was already swapped above.
	const int64_t DataSwapLen = pTmpDataFile->m_Header.m_Swaplen - (int)(sizeof(Header) - Header.SizeOffset());
	dbg_assert(DataSwapLen == Size, "Swap len and file size mismatch");
	SwapEndianInPlace(pTmpDataFile->m_pData, DataSwapLen);

	pTmpDataFile->m_Info.m_pItemTypes = (CDatafileItemType *)pTmpDataFile->m_pData;
	pTmpDataFile->m_Info.m_pItemOffsets = (int *)&pTmpDataFile->m_Info.m_pItemTypes[pTmpDataFile->m_Header.m_NumItemTypes];
	pTmpDataFile->m_Info.m_pDataOffsets = &pTmpDataFile->m_Info.m_pItemOffsets[pTmpDataFile->m_Header.m_NumItems];
	if(pTmpDataFile->m_Header.m_Version == 4) // v4 has uncompressed data sizes as well
	{
		pTmpDataFile->m_Info.m_pDataSizes = &pTmpDataFile->m_Info.m_pDataOffsets[pTmpDataFile->m_Header.m_NumRawData];
		pTmpDataFile->m_Info.m_pItemStart = (char *)&pTmpDataFile->m_Info.m_pDataSizes[pTmpDataFile->m_Header.m_NumRawData];
	}
	else
	{
		pTmpDataFile->m_Info.m_pDataSizes = nullptr;
		pTmpDataFile->m_Info.m_pItemStart = (char *)&pTmpDataFile->m_Info.m_pDataOffsets[pTmpDataFile->m_Header.m_NumRawData];
	}
	if(!pTmpDataFile->Validate(pValidationMemory))
	{
		return false;
	}

	log_trace("datafile", "loading done. datafile='%s'", pFilename);
	pTmpDataFile->m_pIdentityMutex = pIdentityMutexOwner.release();
	pTmpDataFile->m_File = FileOwner.release();
	m_pDataFile = Candidate.release();

	return true;
}
catch(...)
{
	log_error("datafile", "could not prepare datafile for reading: %s", pFilename);
	return false;
}

void CDataFileReader::Close()
{
	if(!m_pDataFile)
	{
		return;
	}

	for(int i = 0; i < m_pDataFile->m_Header.m_NumRawData; i++)
	{
		free(m_pDataFile->m_ppDataPtrs[i]);
		delete m_pDataFile->m_ppDataProcessors[i];
	}

	for(int i = 0; i < m_pDataFile->m_Header.m_NumItems; i++)
	{
		free(m_pDataFile->m_ppOverriddenItems[i]);
	}

	io_close(m_pDataFile->m_File);
	m_pDataFile->m_IdentityComputed.~atomic();
	delete m_pDataFile->m_pIdentityMutex;
	free(m_pDataFile);
	m_pDataFile = nullptr;
}

bool CDataFileReader::IsOpen() const
{
	return m_pDataFile != nullptr;
}

IOHANDLE CDataFileReader::File() const
{
	dbg_assert(m_pDataFile != nullptr, "File not open");

	return m_pDataFile->m_File;
}

int CDataFileReader::GetDataSize(int Index) const
{
	dbg_assert(m_pDataFile != nullptr, "File not open");

	return m_pDataFile->GetDataSize(Index);
}

bool CDataFileReader::IsDataFailed(int Index) const
{
	return m_pDataFile != nullptr && m_pDataFile->IsDataFailed(Index);
}

int CDataFileReader::GetStoredDataSize(int Index) const
{
	return m_pDataFile && Index >= 0 && Index < m_pDataFile->m_Header.m_NumRawData ? m_pDataFile->GetFileDataSize(Index) : 0;
}

bool CDataFileReader::CanReadCompressedData(int Index) const
{
	const CDatafile *pFile = m_pDataFile;
	return pFile && Index >= 0 && Index < pFile->m_Header.m_NumRawData && pFile->m_Info.m_pDataSizes &&
	       !pFile->m_ppDataProcessors[Index] && !pFile->m_ppDataPtrs[Index] && pFile->m_pDataSizes[Index] >= 0;
}

bool CDataFileReader::ReadCompressedData(int Index, std::vector<unsigned char> &vData) const
{
	vData.clear();
	if(!CanReadCompressedData(Index))
		return false;
	const CDatafile *pFile = m_pDataFile;
	const int Size = pFile->GetFileDataSize(Index);
	if(Size <= 0 || io_seek(pFile->m_File, pFile->m_DataStartOffset + pFile->m_Info.m_pDataOffsets[Index], IOSEEK_START) != 0)
		return false;
	try
	{
		vData.resize(Size);
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
	IOperations DefaultOperations;
	auto &Operations = pFile->m_pOperations ? *pFile->m_pOperations : DefaultOperations;
	if(Operations.Read(pFile->m_File, vData.data(), Size) == static_cast<unsigned>(Size))
		return true;
	vData.clear();
	return false;
}

bool CDataFileReader::ReadCompressedDataChunked(int Index, const std::function<bool(const unsigned char *, size_t)> &Consumer, const std::function<bool()> &RetryIo) const
{
	if(!Consumer || !CanReadCompressedData(Index))
		return false;
	const CDatafile *pFile = m_pDataFile;
	const int Size = pFile->GetFileDataSize(Index);
	const int Begin = pFile->m_DataStartOffset + pFile->m_Info.m_pDataOffsets[Index];
	bool Retried = false;
	const auto RetryAt = [&](int Offset) {
		if(Retried || !RetryIo || !RetryIo())
			return false;
		Retried = true;
		return io_seek(pFile->m_File, Begin + Offset, IOSEEK_START) == 0;
	};
	if(Size <= 0 || (io_seek(pFile->m_File, Begin, IOSEEK_START) != 0 && !RetryAt(0)))
		return false;
	IOperations DefaultOperations;
	auto &Operations = pFile->m_pOperations ? *pFile->m_pOperations : DefaultOperations;
	constexpr int ChunkSize = 256 * 1024;
	std::unique_ptr<unsigned char[]> pBuffer(new(std::nothrow) unsigned char[std::min(Size, ChunkSize)]);
	if(!pBuffer)
		return false;
	int Remaining = Size;
	while(Remaining > 0)
	{
		const unsigned Want = static_cast<unsigned>(std::min(Remaining, ChunkSize));
		unsigned Got = Operations.Read(pFile->m_File, pBuffer.get(), Want);
		if(Got < Want && RetryAt(Size - Remaining))
			Got = Operations.Read(pFile->m_File, pBuffer.get(), Want);
		if(Got != Want || !Consumer(pBuffer.get(), Got))
			return false;
		Remaining -= static_cast<int>(Got);
	}
	return true;
}

void *CDataFileReader::GetData(int Index)
{
	dbg_assert(m_pDataFile != nullptr, "File not open");

	return m_pDataFile->GetData(Index, false);
}

void *CDataFileReader::GetDataSwapped(int Index)
{
	dbg_assert(m_pDataFile != nullptr, "File not open");

	return m_pDataFile->GetData(Index, true);
}

const char *CDataFileReader::GetDataString(int Index)
{
	dbg_assert(m_pDataFile != nullptr, "File not open");

	if(Index == -1)
	{
		return "";
	}

	const char *pData = static_cast<const char *>(GetData(Index));
	if(pData == nullptr)
	{
		return nullptr;
	}

	// 数据处理器可替换缓冲和长度，字符串检查必须使用读取后的实际尺寸。
	const int DataSize = GetDataSize(Index);
	if(DataSize <= 0 || mem_has_null(pData, DataSize - 1) || pData[DataSize - 1] != '\0' || !str_utf8_check(pData))
	{
		return nullptr;
	}
	return pData;
}

void CDataFileReader::AddDataProcessor(int Index, FDataProcessor DataProcessor)
{
	AddDataProcessor(Index, std::numeric_limits<size_t>::max(), std::move(DataProcessor));
}

void CDataFileReader::AddDataProcessor(int Index, size_t MaxInputSize, FDataProcessor DataProcessor)
{
	dbg_assert(m_pDataFile != nullptr, "File not open");

	m_pDataFile->AddDataProcessor(Index, MaxInputSize, std::move(DataProcessor));
}

void *CDataFileReader::TakeData(int Index)
{
	dbg_assert(m_pDataFile != nullptr, "File not open");
	// 保留失败标记，不触发读取；移出后 GetDataSize 回到原始块的声明值。
	if(Index < 0 || Index >= m_pDataFile->m_Header.m_NumRawData || m_pDataFile->m_pDataSizes[Index] < 0)
		return nullptr;
	m_pDataFile->m_pDataSizes[Index] = 0;
	return std::exchange(m_pDataFile->m_ppDataPtrs[Index], nullptr);
}

void CDataFileReader::UnloadData(int Index)
{
	free(TakeData(Index));
}

int CDataFileReader::NumData() const
{
	dbg_assert(m_pDataFile != nullptr, "File not open");

	return m_pDataFile->m_Header.m_NumRawData;
}

int CDataFileReader::GetItemSize(int Index) const
{
	dbg_assert(m_pDataFile != nullptr, "File not open");

	return m_pDataFile->GetItemSize(Index);
}

int CDataFileReader::GetExternalItemType(int InternalType, CUuid *pUuid)
{
	if(InternalType <= OFFSET_UUID_TYPE || InternalType == ITEMTYPE_EX)
	{
		if(pUuid)
		{
			*pUuid = UUID_ZEROED;
		}
		return InternalType;
	}

	const int TypeIndex = FindItemIndex(ITEMTYPE_EX, InternalType);
	if(TypeIndex < 0 || GetItemSize(TypeIndex) < (int)sizeof(CItemEx))
	{
		if(pUuid)
		{
			*pUuid = UUID_ZEROED;
		}
		return InternalType;
	}

	const CItemEx *pItemEx = static_cast<const CItemEx *>(GetItem(TypeIndex));
	const CUuid Uuid = pItemEx->ToUuid();
	if(pUuid)
	{
		*pUuid = Uuid;
	}
	// Propagate UUID_UNKNOWN, it doesn't hurt.
	return g_UuidManager.LookupUuid(Uuid);
}

int CDataFileReader::GetInternalItemType(int ExternalType)
{
	if(ExternalType < OFFSET_UUID)
	{
		return ExternalType;
	}

	if(!g_UuidManager.IsValidId(ExternalType))
		return -1;
	const CUuid Uuid = g_UuidManager.GetUuid(ExternalType);
	int Start, Num;
	GetType(ITEMTYPE_EX, &Start, &Num);
	for(int Index = Start; Index < Start + Num; Index++)
	{
		if(GetItemSize(Index) < (int)sizeof(CItemEx))
		{
			continue;
		}
		int Id;
		if(Uuid == static_cast<const CItemEx *>(GetItem(Index, nullptr, &Id))->ToUuid())
		{
			return Id;
		}
	}
	return -1;
}

void *CDataFileReader::GetItem(int Index, int *pType, int *pId, CUuid *pUuid)
{
	dbg_assert(m_pDataFile != nullptr, "File not open");

	CDatafileItem *pItem = m_pDataFile->GetItem(Index);
	const int ExternalType = GetExternalItemType(pItem->Type(), pUuid);
	if(pType)
	{
		*pType = ExternalType;
	}
	if(pId)
	{
		*pId = pItem->Id();
	}
	return static_cast<void *>(pItem + 1);
}

void CDataFileReader::GetType(int Type, int *pStart, int *pNum)
{
	dbg_assert(m_pDataFile != nullptr, "File not open");

	*pStart = 0;
	*pNum = 0;

	const int InternalType = GetInternalItemType(Type);
	for(int Index = 0; Index < m_pDataFile->m_Header.m_NumItemTypes; Index++)
	{
		const CDatafileItemType &ItemType = m_pDataFile->m_Info.m_pItemTypes[Index];
		if(ItemType.m_Type == InternalType)
		{
			*pStart = ItemType.m_Start;
			*pNum = ItemType.m_Num;
			return;
		}
	}
}

int CDataFileReader::FindItemIndex(int Type, int Id)
{
	dbg_assert(m_pDataFile != nullptr, "File not open");

	int Start, Num;
	GetType(Type, &Start, &Num);
	for(int Index = Start; Index < Start + Num; Index++)
	{
		const CDatafileItem *pItem = m_pDataFile->GetItem(Index);
		if(pItem->Id() == Id)
		{
			return Index;
		}
	}
	return -1;
}

void *CDataFileReader::FindItem(int Type, int Id)
{
	const int Index = FindItemIndex(Type, Id);
	if(Index < 0)
	{
		return nullptr;
	}
	return GetItem(Index);
}

bool CDataFileReader::OverrideItemData(int Index, const void *pData, size_t Size)
{
	dbg_assert(m_pDataFile != nullptr, "File not open");

	return m_pDataFile->OverrideItemData(Index, pData, Size);
}

int CDataFileReader::NumItems() const
{
	dbg_assert(m_pDataFile != nullptr, "File not open");

	return m_pDataFile->m_Header.m_NumItems;
}

SHA256_DIGEST CDataFileReader::Sha256() const
{
	dbg_assert(m_pDataFile != nullptr, "File not open");

	m_pDataFile->EnsureIdentity();
	return m_pDataFile->m_Sha256;
}

unsigned CDataFileReader::Crc() const
{
	dbg_assert(m_pDataFile != nullptr, "File not open");

	m_pDataFile->EnsureIdentity();
	return m_pDataFile->m_Crc;
}

int CDataFileReader::Size() const
{
	dbg_assert(m_pDataFile != nullptr, "File not open");

	return m_pDataFile->m_FileSize;
}

void *CDataFileWriter::IOperations::Allocate(size_t Size) noexcept
{
	return malloc(Size);
}

bool CDataFileWriter::IOperations::Compress(void *pOutput, unsigned long &OutputSize, const void *pInput, unsigned long InputSize, int Level)
{
	return compress2(static_cast<Bytef *>(pOutput), &OutputSize, static_cast<const Bytef *>(pInput), InputSize, Level) == Z_OK;
}

unsigned CDataFileWriter::IOperations::Write(IOHANDLE File, const void *pData, unsigned Size)
{
	return io_write(File, pData, Size);
}

int CDataFileWriter::IOperations::Error(IOHANDLE File)
{
	return io_error(File);
}

int CDataFileWriter::IOperations::Close(IOHANDLE File) noexcept
{
	return io_close(File);
}

CDataFileWriter::CDataFileWriter(IOperations *pOperations) :
	m_pOperations(pOperations ? pOperations : &m_DefaultOperations)
{
}

CDataFileWriter::~CDataFileWriter()
{
	if(m_File)
	{
		m_pOperations->Close(m_File);
	}
}

bool CDataFileWriter::Open(class IStorage *pStorage, const char *pFilename, int StorageType)
{
	dbg_assert(!m_File, "File already open");
	if(m_Finished)
	{
		m_ItemTypes.clear();
		m_vItems.clear();
		m_vDatas.clear();
		m_vExtendedItemTypes.clear();
		m_Error = false;
		m_Finished = false;
	}
	// 组装已经失败时，保留已有的目标文件。
	if(m_Error)
		return false;
	try
	{
		m_File = pStorage->OpenFile(pFilename, IOFLAG_WRITE, StorageType);
	}
	catch(...)
	{
		return false;
	}
	return m_File != nullptr;
}

int CDataFileWriter::GetTypeFromIndex(int Index) const
{
	return ITEMTYPE_EX - Index - 1;
}

int CDataFileWriter::GetExtendedItemTypeIndex(int Type, const CUuid *pUuid)
{
	dbg_assert(Type == -1 || g_UuidManager.IsValidId(Type), "Unregistered external item type: %d", Type);
	int Index = 0;
	if(Type == -1)
	{
		// Unknown type, search for UUID
		for(const auto &ExtendedItemType : m_vExtendedItemTypes)
		{
			if(ExtendedItemType.m_Uuid == *pUuid)
			{
				return Index;
			}
			++Index;
		}
	}
	else
	{
		for(const auto &ExtendedItemType : m_vExtendedItemTypes)
		{
			if(ExtendedItemType.m_Type == Type)
			{
				return Index;
			}
			++Index;
		}
	}

	// Type not found, add it.
	if(GetTypeFromIndex(Index) <= OFFSET_UUID_TYPE)
	{
		m_Error = true;
		return -1;
	}
	const CUuid Uuid = Type == -1 ? *pUuid : g_UuidManager.GetUuid(Type);
	CExtendedItemType ExtendedType;
	ExtendedType.m_Type = Type;
	ExtendedType.m_Uuid = Uuid;
	m_vExtendedItemTypes.emplace_back(ExtendedType);

	const CItemEx ItemEx = CItemEx::FromUuid(Uuid);
	if(AddItem(ITEMTYPE_EX, GetTypeFromIndex(Index), sizeof(ItemEx), &ItemEx) < 0)
		return -1;
	return Index;
}

int CDataFileWriter::AddItem(int Type, int Id, size_t Size, const void *pData, const CUuid *pUuid)
{
	if(m_Error || m_Finished)
		return -1;
	if(Type == UUID_UNKNOWN && pUuid == nullptr)
	{
		m_Error = true;
		return -1;
	}

	dbg_assert((Type >= 0 && Type <= MAX_ITEM_TYPE) || Type >= OFFSET_UUID || Type == UUID_UNKNOWN, "Invalid Type: %d", Type);
	dbg_assert(Id >= 0 && Id <= MAX_ITEM_ID, "Invalid Id: %d", Id);
	dbg_assert(Size == 0 || pData != nullptr, "Data missing"); // Items without data are allowed
	dbg_assert(Size <= (size_t)std::numeric_limits<int>::max(), "Data too large");
	dbg_assert(Size % sizeof(int) == 0, "Invalid data boundary");
	dbg_assert(m_vItems.size() < (size_t)std::numeric_limits<int>::max(), "Too many items");

	try
	{
		if(Type == UUID_UNKNOWN || Type >= OFFSET_UUID)
		{
			const int Index = GetExtendedItemTypeIndex(Type, pUuid);
			if(Index < 0)
				return -1;
			Type = GetTypeFromIndex(Index);
		}
		if(m_vItems.size() >= (size_t)std::numeric_limits<int>::max())
		{
			m_Error = true;
			return -1;
		}

		const int NumItems = m_vItems.size();
		CItemInfo Info{};
		Info.m_Type = Type;
		Info.m_Id = Id;
		Info.m_Size = Size;

		if(Size > 0)
		{
			Info.m_pData.reset(m_pOperations->Allocate(Size));
			if(!Info.m_pData)
			{
				m_Error = true;
				return -1;
			}
			mem_copy(Info.m_pData.get(), pData, Size);
		}

		CItemTypeInfo &ItemType = m_ItemTypes[Type];
		Info.m_Prev = ItemType.m_Last;
		Info.m_Next = -1;
		m_vItems.emplace_back(std::move(Info));

		if(ItemType.m_Last != -1)
			m_vItems[ItemType.m_Last].m_Next = NumItems;
		ItemType.m_Last = NumItems;

		if(ItemType.m_First == -1)
			ItemType.m_First = NumItems;

		ItemType.m_Num++;
		return NumItems;
	}
	catch(...)
	{
		m_Error = true;
		return -1;
	}
}

int CDataFileWriter::AddData(size_t Size, const void *pData, ECompressionLevel CompressionLevel)
{
	if(m_Error || m_Finished)
		return -1;
	if(Size == 0 || pData == nullptr)
	{
		m_Error = true;
		return -1;
	}

	dbg_assert(Size <= (size_t)std::numeric_limits<int>::max(), "Data too large");
	dbg_assert(m_vDatas.size() < (size_t)std::numeric_limits<int>::max(), "Too many data");

	try
	{
		CDataInfo Info{};
		Info.m_pUncompressedData.reset(m_pOperations->Allocate(Size));
		if(!Info.m_pUncompressedData)
		{
			m_Error = true;
			return -1;
		}
		mem_copy(Info.m_pUncompressedData.get(), pData, Size);
		Info.m_UncompressedSize = Size;
		Info.m_CompressionLevel = CompressionLevel;
		m_vDatas.emplace_back(std::move(Info));
		return m_vDatas.size() - 1;
	}
	catch(...)
	{
		m_Error = true;
		return -1;
	}
}

int CDataFileWriter::AddDataSwapped(size_t Size, const void *pData)
{
	dbg_assert(Size > 0 && pData != nullptr, "Data missing");
	dbg_assert(Size <= (size_t)std::numeric_limits<int>::max(), "Data too large");
	dbg_assert(m_vDatas.size() < (size_t)std::numeric_limits<int>::max(), "Too many data");
	dbg_assert(Size % sizeof(int) == 0, "Invalid data boundary");

#if defined(CONF_ARCH_ENDIAN_BIG)
	if(m_Error || m_Finished)
		return -1;
	CBuffer pSwapped(m_pOperations->Allocate(Size));
	if(!pSwapped)
	{
		m_Error = true;
		return -1;
	}
	mem_copy(pSwapped.get(), pData, Size);
	swap_endian(pSwapped.get(), sizeof(int), Size / sizeof(int));
	return AddData(Size, pSwapped.get());
#else
	return AddData(Size, pData);
#endif
}

int CDataFileWriter::AddDataString(const char *pStr)
{
	dbg_assert(pStr != nullptr, "Data missing");

	if(pStr[0] == '\0')
	{
		return -1;
	}
	return AddData(str_length(pStr) + 1, pStr);
}

static int CompressionLevelToZlib(CDataFileWriter::ECompressionLevel CompressionLevel)
{
	switch(CompressionLevel)
	{
	case CDataFileWriter::COMPRESSION_DEFAULT:
		return Z_DEFAULT_COMPRESSION;
	case CDataFileWriter::COMPRESSION_BEST:
		return Z_BEST_COMPRESSION;
	default:
		dbg_assert_failed("Invalid CompressionLevel: %d", static_cast<int>(CompressionLevel));
	}
}

bool CDataFileWriter::Finish() noexcept
{
	if(m_Finished)
		return !m_Error;
	m_Finished = true;
	if(!m_File)
		m_Error = true;
	if(!m_Error)
	{
		try
		{
			m_Error = !WriteFile();
		}
		catch(...)
		{
			m_Error = true;
		}
	}
	if(m_File)
	{
		const IOHANDLE File = std::exchange(m_File, nullptr);
		try
		{
			m_Error = m_pOperations->Error(File) != 0 || m_Error;
		}
		catch(...)
		{
			m_Error = true;
		}
		if(m_pOperations->Close(File) != 0)
			m_Error = true;
	}
	m_vItems.clear();
	m_vDatas.clear();
	m_ItemTypes.clear();
	m_vExtendedItemTypes.clear();
	return !m_Error;
}

bool CDataFileWriter::Write(const void *pData, unsigned Size)
{
	return m_pOperations->Write(m_File, pData, Size) == Size && m_pOperations->Error(m_File) == 0;
}

bool CDataFileWriter::WriteFile()
{
	// Compress data. This takes the majority of the time when saving a datafile,
	// so it's delayed until the end so it can be off-loaded to another thread.
	for(CDataInfo &DataInfo : m_vDatas)
	{
		unsigned long CompressedSize = compressBound(DataInfo.m_UncompressedSize);
		const unsigned long Capacity = CompressedSize;
		DataInfo.m_pCompressedData.reset(m_pOperations->Allocate(CompressedSize));
		if(!DataInfo.m_pCompressedData ||
			!m_pOperations->Compress(DataInfo.m_pCompressedData.get(), CompressedSize, DataInfo.m_pUncompressedData.get(), DataInfo.m_UncompressedSize, CompressionLevelToZlib(DataInfo.m_CompressionLevel)) ||
			CompressedSize == 0 || CompressedSize > Capacity || CompressedSize > (unsigned long)std::numeric_limits<int>::max())
			return false;
		DataInfo.m_CompressedSize = CompressedSize;
		DataInfo.m_pUncompressedData.reset();
	}

	// Calculate total size of items
	int64_t ItemSize = 0;
	for(const CItemInfo &ItemInfo : m_vItems)
	{
		ItemSize += ItemInfo.m_Size;
		ItemSize += sizeof(CDatafileItem);
		if(ItemSize > std::numeric_limits<int>::max())
			return false;
	}

	// Calculate total size of data
	int64_t DataSize = 0;
	for(const CDataInfo &DataInfo : m_vDatas)
	{
		DataSize += DataInfo.m_CompressedSize;
		if(DataSize > std::numeric_limits<int>::max())
			return false;
	}

	// Calculate complete file size
	const int64_t TypesSize = (int64_t)m_ItemTypes.size() * sizeof(CDatafileItemType);
	const int64_t HeaderSize = sizeof(CDatafileHeader);
	const int64_t OffsetSize = ((int64_t)m_vItems.size() + (int64_t)m_vDatas.size() * 2) * sizeof(int); // ItemOffsets, DataOffsets, DataUncompressedSizes
	const int64_t SwapSize = HeaderSize + TypesSize + OffsetSize + ItemSize;
	const int64_t FileSize = SwapSize + DataSize;

	// This also ensures that SwapSize, ItemSize and DataSize are valid.
	if(FileSize > (int64_t)std::numeric_limits<int>::max())
		return false;

	// Construct and write header
	{
		CDatafileHeader Header;
		Header.m_aId[0] = 'D';
		Header.m_aId[1] = 'A';
		Header.m_aId[2] = 'T';
		Header.m_aId[3] = 'A';
		Header.m_Version = 4;
		Header.m_Size = FileSize - Header.SizeOffset();
		Header.m_Swaplen = SwapSize - Header.SizeOffset();
		Header.m_NumItemTypes = m_ItemTypes.size();
		Header.m_NumItems = m_vItems.size();
		Header.m_NumRawData = m_vDatas.size();
		Header.m_ItemSize = ItemSize;
		Header.m_DataSize = DataSize;

		SwapEndianInPlace(&Header);
		if(!Write(&Header, sizeof(Header)))
			return false;
	}

	// Write item types
	int ItemCount = 0;
	for(const auto &[Type, ItemType] : m_ItemTypes)
	{
		dbg_assert(ItemType.m_Num > 0, "Invalid ItemType.m_Num: %d", ItemType.m_Num);

		CDatafileItemType Info;
		Info.m_Type = Type;
		Info.m_Start = ItemCount;
		Info.m_Num = ItemType.m_Num;

		SwapEndianInPlace(&Info);
		if(!Write(&Info, sizeof(Info)))
			return false;
		ItemCount += ItemType.m_Num;
	}

	// Write item offsets sorted by type
	int ItemOffset = 0;
	for(const auto &[Type, ItemType] : m_ItemTypes)
	{
		// Write all items offsets of this type
		for(int ItemIndex = ItemType.m_First; ItemIndex != -1; ItemIndex = m_vItems[ItemIndex].m_Next)
		{
			const int ItemOffsetWrite = SwapEndianInt(ItemOffset);
			if(!Write(&ItemOffsetWrite, sizeof(ItemOffsetWrite)))
				return false;
			ItemOffset += m_vItems[ItemIndex].m_Size + sizeof(CDatafileItem);
		}
	}

	// Write data offsets
	int DataOffset = 0;
	for(const CDataInfo &DataInfo : m_vDatas)
	{
		const int DataOffsetWrite = SwapEndianInt(DataOffset);
		if(!Write(&DataOffsetWrite, sizeof(DataOffsetWrite)))
			return false;
		DataOffset += DataInfo.m_CompressedSize;
	}

	// Write data uncompressed sizes
	for(const CDataInfo &DataInfo : m_vDatas)
	{
		const int UncompressedSizeWrite = SwapEndianInt(DataInfo.m_UncompressedSize);
		if(!Write(&UncompressedSizeWrite, sizeof(UncompressedSizeWrite)))
			return false;
	}

	// Write items sorted by type
	for(const auto &[Type, ItemType] : m_ItemTypes)
	{
		// Write all items of this type
		for(int ItemIndex = ItemType.m_First; ItemIndex != -1; ItemIndex = m_vItems[ItemIndex].m_Next)
		{
			CDatafileItem Item;
			Item.m_TypeAndId = ((unsigned)Type << 16u) | (unsigned)m_vItems[ItemIndex].m_Id;
			Item.m_Size = m_vItems[ItemIndex].m_Size;

			SwapEndianInPlace(&Item);
			if(!Write(&Item, sizeof(Item)))
				return false;

			if(m_vItems[ItemIndex].m_pData != nullptr)
			{
				SwapEndianInPlace(m_vItems[ItemIndex].m_pData.get(), m_vItems[ItemIndex].m_Size);
				if(!Write(m_vItems[ItemIndex].m_pData.get(), m_vItems[ItemIndex].m_Size))
					return false;
				m_vItems[ItemIndex].m_pData.reset();
			}
		}
	}

	// Write data
	for(CDataInfo &DataInfo : m_vDatas)
	{
		if(!Write(DataInfo.m_pCompressedData.get(), DataInfo.m_CompressedSize))
			return false;
		DataInfo.m_pCompressedData.reset();
	}

	return true;
}
