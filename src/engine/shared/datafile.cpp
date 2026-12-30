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

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <new>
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
	bool m_Processing = false;
	size_t m_MaxInputSize = std::numeric_limits<size_t>::max();
};

namespace
{
	constexpr unsigned DATA_CHUNK_SIZE = 256 * 1024;

	// 同一文件的身份扫描、分片消费与按需解压共用游标。只锁住定位和读取，
	// 哈希、解压及调用方回调均可在锁外进行。独立请求总是重新定位。
	class CDatafileAccess
	{
		std::mutex m_ReadMutex;
		int64_t m_NextOffset = -1;

	public:
		std::mutex m_IdentityMutex;

		bool ReadAt(CDataFileReader::IOperations &Operations, IOHANDLE File, int64_t Offset, void *pBuffer, unsigned Size, unsigned &Bytes, bool Continue)
		{
			const std::lock_guard<std::mutex> Lock(m_ReadMutex);
			if((!Continue || m_NextOffset != Offset) && io_seek(File, Offset, IOSEEK_START) != 0)
			{
				m_NextOffset = -1;
				Bytes = 0;
				return false;
			}
			Bytes = Operations.Read(File, pBuffer, Size);
			m_NextOffset = Bytes <= Size ? Offset + Bytes : -1;
			return true;
		}

		bool ScanIdentity(CDataFileReader::IOperations &Operations, IOHANDLE File, unsigned &Crc, SHA256_DIGEST &Sha256, int64_t &Size, const std::function<bool()> &Cancelled)
		{
			SHA256_CTX Sha256Ctxt;
			sha256_init(&Sha256Ctxt);
			unsigned ResultCrc = 0;
			int64_t ResultSize = 0;
			unsigned char aBuffer[64 * 1024];
			while(true)
			{
				if(Cancelled && Cancelled())
					return false;
				unsigned Bytes;
				if(!ReadAt(Operations, File, ResultSize, aBuffer, sizeof(aBuffer), Bytes, ResultSize != 0) ||
					Bytes > sizeof(aBuffer) || (int64_t)Bytes > std::numeric_limits<int>::max() - ResultSize)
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
	};
}

class CDatafile
{
public:
	IOHANDLE m_File;
	CDataFileReader::IOperations *m_pOperations;
	unsigned m_FileSize;
	SHA256_DIGEST m_Sha256;
	unsigned m_Crc;
	// 身份只在完整扫描成功后发布。失败的调用只返回空值，不读取并发重试中的结果。
	std::unique_ptr<CDatafileAccess> m_pAccess;
	std::atomic<bool> m_IdentityComputed = false;

	bool EnsureIdentity(const std::function<bool()> &Cancelled = {})
	{
		if(m_IdentityComputed.load(std::memory_order_acquire))
			return true;
		const std::lock_guard<std::mutex> Lock(m_pAccess->m_IdentityMutex);
		if(m_IdentityComputed.load(std::memory_order_acquire))
			return true;
		CDataFileReader::IOperations DefaultOperations;
		auto &Operations = m_pOperations ? *m_pOperations : DefaultOperations;
		unsigned Crc = 0;
		SHA256_DIGEST Sha256{};
		int64_t Size = 0;
		if(!m_pAccess->ScanIdentity(Operations, m_File, Crc, Sha256, Size, Cancelled) || Size != m_FileSize)
		{
			if(!Cancelled || !Cancelled())
				log_error("datafile", "failed to calculate file identity");
			return false;
		}
		m_Crc = Crc;
		m_Sha256 = Sha256;
		m_IdentityComputed.store(true, std::memory_order_release);
		return true;
	}

	CDatafileInfo m_Info;
	CDatafileHeader m_Header;
	int m_DataStartOffset;
	void **m_ppDataPtrs;
	CDataProcessorWrapper **m_ppDataProcessors;
	CDatafileItem **m_ppOverriddenItems;
	int *m_pDataSizes;
	char *m_pData;

	static void Destroy(CDatafile *pDataFile) noexcept
	{
		std::destroy_at(pDataFile);
		free(pDataFile);
	}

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

	// 分片读取只在本片完整后交付，重试从当前片起点开始，不重复消费前面的数据。
	template<typename F>
	bool ReadChunks(int Index, CDataFileReader::IOperations &Operations, unsigned char *pBuffer, unsigned Capacity, const F &Consume, const std::function<bool()> &RetryIo = {}) const
	{
		const int Begin = m_DataStartOffset + m_Info.m_pDataOffsets[Index];
		const unsigned Size = GetFileDataSize(Index);
		bool Retried = false;
		for(unsigned Offset = 0; Offset < Size;)
		{
			const unsigned Want = std::min(Capacity, Size - Offset);
			unsigned Got;
			if(!m_pAccess->ReadAt(Operations, m_File, Begin + Offset, pBuffer, Want, Got, Offset != 0) || Got < Want)
			{
				if(Retried || !RetryIo || !RetryIo())
					return false;
				Retried = true;
				if(!m_pAccess->ReadAt(Operations, m_File, Begin + Offset, pBuffer, Want, Got, false))
					return false;
			}
			if(Got != Want || !Consume(pBuffer, Got))
				return false;
			Offset += Got;
		}
		return true;
	}

	// 取消只在一次同步读取中有效，不能被已发布文件或延迟处理器持有。
	struct SBlockCancellation
	{
		const std::function<bool()> &m_Callback;
		bool m_Stopped = false;
		bool Check()
		{
			if(!m_Stopped)
				m_Stopped = m_Callback();
			return m_Stopped;
		}
	};

	void *ReadCompressedBlock(int Index, CDataFileReader::IOperations &Operations, unsigned StoredSize, unsigned OutputSize, SBlockCancellation *pCancel) const
	{
		// 小块只分配最终输出。大块按固定上限读入，直接解压到可移交的缓存。
		unsigned char aSmall[1024];
		const unsigned Capacity = std::min(StoredSize, DATA_CHUNK_SIZE);
		std::unique_ptr<unsigned char, decltype(&free)> pInput(nullptr, free);
		if(Capacity > sizeof(aSmall))
		{
			pInput.reset(static_cast<unsigned char *>(Operations.Allocate(Capacity)));
			if(!pInput)
			{
				log_error("datafile", "out of memory for compressed data. index=%d size=%u", Index, Capacity);
				return nullptr;
			}
		}

		std::unique_ptr<void, decltype(&free)> pOutput(nullptr, free);
		z_stream Stream{};
		if(inflateInit(&Stream) != Z_OK)
		{
			log_error("datafile", "could not initialize decompression. index=%d", Index);
			return nullptr;
		}
		const auto EndStream = [](z_stream *pStream) { inflateEnd(pStream); };
		const std::unique_ptr<z_stream, decltype(EndStream)> Guard(&Stream, EndStream);
		int Result = Z_OK;
		Bytef Overflow;
		const bool Read = ReadChunks(Index, Operations, pInput ? pInput.get() : aSmall, Capacity, [&](unsigned char *pBytes, unsigned Size) {
			if(pCancel && pCancel->Check())
				return false;
			if(!pOutput)
			{
				pOutput.reset(Operations.Allocate(OutputSize));
				if(!pOutput)
				{
					log_error("datafile", "out of memory for uncompressed data. index=%d size=%u", Index, OutputSize);
					return false;
				}
				Stream.next_out = static_cast<Bytef *>(pOutput.get());
			}
			// 与 uncompress 一致，允许流后填充，但整个存储块必须都能读出。
			Stream.next_in = pBytes;
			Stream.avail_in = Size;
			while(Stream.avail_in && Result != Z_STREAM_END)
			{
				const unsigned Remaining = OutputSize - static_cast<unsigned>(Stream.total_out);
				if(Remaining == 0)
				{
					// 输出恰好填满时，流尾校验字节可能还在下一片。只允许继续校验。
					Stream.next_out = &Overflow;
					Stream.avail_out = 1;
				}
				else if(Stream.avail_out == 0)
				{
					// 大片空白地图可能只有很小的压缩输入。按实际输出分段检查，仍直写最终缓冲。
					if(Stream.total_out && pCancel && pCancel->Check())
						return false;
					Stream.avail_out = pCancel ? std::min(Remaining, DATA_CHUNK_SIZE) : Remaining;
				}
				const bool Finish = StoredSize == Capacity && Stream.avail_out >= Remaining;
				Result = inflate(&Stream, Finish ? Z_FINISH : Z_NO_FLUSH);
				if((Result != Z_OK && Result != Z_STREAM_END) || Stream.total_out > OutputSize)
					return false;
			}
			return true;
		});
		if(pCancel && pCancel->m_Stopped)
			return nullptr;
		if(!Read || Result != Z_STREAM_END || Stream.total_out != OutputSize)
		{
			log_error("datafile", "failed to read or uncompress data. index=%d result=%d wanted=%u got=%lu", Index, Result, OutputSize, Stream.total_out);
			return nullptr;
		}
		return pOutput.release();
	}

	void *GetData(int Index, bool Swap, SBlockCancellation *pCancel = nullptr) const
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

		// 处理器可以读取其他块。直接或间接重入同一块时不能取走未校验的数据。
		auto *pProcessor = m_ppDataProcessors[Index];
		if(pProcessor && pProcessor->m_Processing)
			return nullptr;

		// Don't try to load the data again if it previously failed
		if(m_pDataSizes[Index] < 0)
		{
			return nullptr;
		}

		const unsigned DataSize = GetFileDataSize(Index);
		const size_t InputSize = m_Info.m_pDataSizes ? (size_t)m_Info.m_pDataSizes[Index] : DataSize;
		if(pProcessor && InputSize > pProcessor->m_MaxInputSize)
		{
			log_error("datafile", "data exceeds processor input budget. index=%d size=%" PRIzu, Index, InputSize);
			m_pDataSizes[Index] = -1;
			return nullptr;
		}
		CDataFileReader::IOperations DefaultOperations;
		auto &Operations = m_pOperations ? *m_pOperations : DefaultOperations;
		log_trace("datafile", "loading data. index=%d size=%u uncompressed=%" PRIzu, Index, DataSize, InputSize);
		void *pData = nullptr;
		if(InputSize == 0)
			log_error("datafile", "data size invalid. index=%d", Index);
		else if(m_Info.m_pDataSizes)
			pData = ReadCompressedBlock(Index, Operations, DataSize, static_cast<unsigned>(InputSize), pCancel);
		else
		{
			// v3 的原始数据直接读入最终缓冲。
			std::unique_ptr<void, decltype(&free)> pRaw(Operations.Allocate(DataSize), free);
			if(!pRaw)
				log_error("datafile", "out of memory for uncompressed data. index=%d size=%u", Index, DataSize);
			else
			{
				const auto Begin = m_DataStartOffset + m_Info.m_pDataOffsets[Index];
				unsigned Offset = 0;
				while(Offset < DataSize)
				{
					const unsigned Want = pCancel ? std::min(DATA_CHUNK_SIZE, DataSize - Offset) : DataSize;
					unsigned Got;
					if(!m_pAccess->ReadAt(Operations, m_File, Begin + Offset, static_cast<unsigned char *>(pRaw.get()) + Offset, Want, Got, Offset != 0) || Got != Want)
					{
						log_error("datafile", "truncation error. index=%d wanted=%u got=%u", Index, Want, Got);
						break;
					}
					Offset += Got;
					if(pCancel && pCancel->Check())
						return nullptr;
				}
				if(Offset == DataSize)
					pData = pRaw.release();
			}
		}
		if(pCancel && pCancel->m_Stopped)
			return nullptr;
		if(!pData)
		{
			m_pDataSizes[Index] = -1;
			return nullptr;
		}
		if(Swap)
			SwapEndianInPlace(pData, InputSize);

		// 处理器可能改变内存地址和展开长度。仅在处理成功时一起发布，取消则保留原有长度以便重试。
		size_t Size = InputSize;
		if(pProcessor)
		{
			struct SProcessingScope
			{
				bool &m_Active;
				~SProcessingScope() { m_Active = false; }
			} Scope{pProcessor->m_Processing};
			pProcessor->m_Processing = true;
			std::function<bool()> Cancelled;
			if(pCancel)
				Cancelled = [pCancel] { return pCancel->Check(); };
			const auto [pNewData, NewSize] = pProcessor->m_DataProcessor(pData, Size, Cancelled);
			if(pCancel && pCancel->m_Stopped)
			{
				free(pNewData);
				return nullptr;
			}
			if(!pNewData || NewSize > static_cast<size_t>(std::numeric_limits<int>::max()))
			{
				free(pNewData);
				m_pDataSizes[Index] = -1;
				return nullptr;
			}
			pData = pNewData;
			Size = NewSize;
		}
		m_ppDataPtrs[Index] = pData;
		m_pDataSizes[Index] = static_cast<int>(Size);
		return pData;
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

	bool Validate(IAllocationResource *pMemory, const std::function<bool()> &Cancelled) const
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

		const auto CheckCancel = [&](int Index) { return (Index & 1023) == 0 && Cancelled && Cancelled(); };

		// 类型和 ID 各占 16 位。复用同一张表，按类型切换时只重置访问到的字，
		// 避免为每个条目分配哈希节点，也避免在每种类型开始时清空整张表。
		struct CSeenWord
		{
			uint64_t m_Bits = 0;
			int m_Group = -1;
		};
		static_assert(MAX_ITEM_TYPE == MAX_ITEM_ID);
		std::vector<CSeenWord, CBorrowedAllocator<CSeenWord>> vSeen{CBorrowedAllocator<CSeenWord>{pMemory}};
		if(m_Header.m_NumItemTypes != 0)
			vSeen.resize((MAX_ITEM_ID + 1) / 64);
		const auto FirstUse = [&](int Group, int Value) {
			auto &Word = vSeen[Value / 64];
			if(Word.m_Group != Group)
			{
				Word.m_Group = Group;
				Word.m_Bits = 0;
			}
			const uint64_t Bit = uint64_t{1} << (Value % 64);
			const bool Unique = (Word.m_Bits & Bit) == 0;
			Word.m_Bits |= Bit;
			return Unique;
		};

		int64_t CountedItems = 0;
		for(int Index = 0; Index < m_Header.m_NumItemTypes; Index++)
		{
			if(CheckCancel(Index))
				return false;
			const CDatafileItemType &ItemType = m_Info.m_pItemTypes[Index];
			Check(ItemType.m_Type >= 0 && ItemType.m_Type <= MAX_ITEM_TYPE, "item type has invalid type. index=%d type=%d", Index, ItemType.m_Type);
			Check(FirstUse(0, ItemType.m_Type), "item type has duplicate type. index=%d type=%d", Index, ItemType.m_Type);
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
			if(CheckCancel(Index))
				return false;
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
			if(CheckCancel(TypeIndex))
				return false;
			const CDatafileItemType &ItemType = m_Info.m_pItemTypes[TypeIndex];
			for(int ItemIndex = ItemType.m_Start; ItemIndex < ItemType.m_Start + ItemType.m_Num; ItemIndex++)
			{
				if(CheckCancel(ItemIndex))
					return false;
				const int FileItemSize = GetFileItemSize(ItemIndex);
				Check(FileItemSize >= (int)sizeof(CDatafileItem), "map item too small for header. type_index=%d item_index=%d size=%d header=%d", TypeIndex, ItemIndex, FileItemSize, (int)sizeof(CDatafileItem));
				const CDatafileItem *pItem = GetItem(ItemIndex);
				Check(pItem->Type() == ItemType.m_Type, "mismatched item type. type_index=%d item_index=%d type=%d expected=%d", TypeIndex, ItemIndex, pItem->Type(), ItemType.m_Type);
				// Many old maps contain duplicate map items of type ITEMTYPE_EX due to a bug in DDNet tools.
				if(pItem->Type() != ITEMTYPE_EX)
				{
					Check(FirstUse(TypeIndex + 1, pItem->Id()), "map item has duplicate ID. type_index=%d item_index=%d type=%d ID=%d", TypeIndex, ItemIndex, pItem->Type(), pItem->Id());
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
			if(CheckCancel(Index))
				return false;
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
				if(CheckCancel(Index))
					return false;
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

CDataFileReader &CDataFileReader::operator=(CDataFileReader &&Other) noexcept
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

bool CDataFileReader::Open(class IStorage *pStorage, const char *pFilename, int StorageType, IAllocationResource *pValidationMemory, IOperations *pOperations, const std::function<bool()> &Cancelled)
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

	// 只读取文件头和元数据，避免在打开大地图时同步扫描整文件。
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

	// 先验证头部能否描述合法文件。长度不一致时，无法满足格式或分配上限的
	// 候选文件无需再整文件扫描，也不能根据尚未证实的长度提前分配元数据。
	const int64_t FileSize = (int64_t)sizeof(Header) + Size + Header.m_DataSize;
	if(FileSize > std::numeric_limits<int>::max())
	{
		log_error("datafile", "declared file size is not representable. size=%" PRId64, FileSize);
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

	auto pAccess = std::make_unique<CDatafileAccess>();
	unsigned IdentityCrc = 0;
	SHA256_DIGEST IdentitySha256{};
	// 仅在长度不一致时扫描实际字节并同时缓存两种校验值，否则延迟到首次查询。
	const bool IdentityReady = FileSize != ReportedSize;
	if(IdentityReady)
	{
		int64_t ActualSize = 0;
		if(!pAccess->ScanIdentity(Operations, File, IdentityCrc, IdentitySha256, ActualSize, Cancelled) || ActualSize != FileSize)
		{
			if(Cancelled && Cancelled())
				return false;
			log_error("datafile", "invalid file size or truncated file. expected=%" PRId64 " actual=%" PRId64, FileSize, ActualSize);
			return false;
		}
		if(io_seek(File, (int64_t)sizeof(CDatafileHeader), IOSEEK_START) != 0)
		{
			log_error("datafile", "could not seek to metadata after calculating hashes");
			return false;
		}
	}

	if(Cancelled && Cancelled())
		return false;
	void *pMemory = malloc(AllocSize);
	if(!pMemory)
	{
		log_error("datafile", "out of memory. could not allocate memory for datafile. alloc_size=%" PRId64, AllocSize);
		return false;
	}
	// 表和元数据仍共用一次分配，包含原子标记和访问状态的对象有完整构造与析构。
	auto *pTmpDataFile = new(pMemory) CDatafile;
	std::unique_ptr<CDatafile, decltype(&CDatafile::Destroy)> Candidate(pTmpDataFile, CDatafile::Destroy);
	pTmpDataFile->m_pAccess = std::move(pAccess);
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
	pTmpDataFile->m_IdentityComputed.store(IdentityReady, std::memory_order_relaxed);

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
	if((Cancelled && Cancelled()) || !pTmpDataFile->Validate(pValidationMemory, Cancelled))
	{
		return false;
	}

	log_trace("datafile", "loading done. datafile='%s'", pFilename);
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
		if(m_pDataFile->m_ppDataPtrs[i])
			free(m_pDataFile->m_ppDataPtrs[i]);
		delete m_pDataFile->m_ppDataProcessors[i];
	}

	for(int i = 0; i < m_pDataFile->m_Header.m_NumItems; i++)
	{
		if(m_pDataFile->m_ppOverriddenItems[i])
			free(m_pDataFile->m_ppOverriddenItems[i]);
	}

	io_close(m_pDataFile->m_File);
	CDatafile::Destroy(m_pDataFile);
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
	const unsigned Size = pFile->GetFileDataSize(Index);
	if(Size > vData.max_size())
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
	unsigned Got;
	if(pFile->m_pAccess->ReadAt(Operations, pFile->m_File, pFile->m_DataStartOffset + pFile->m_Info.m_pDataOffsets[Index], vData.data(), Size, Got, false) && Got == Size)
		return true;
	vData.clear();
	return false;
}

bool CDataFileReader::ReadCompressedDataChunked(int Index, const std::function<bool(const unsigned char *, size_t)> &Consumer, const std::function<bool()> &RetryIo) const
{
	if(!Consumer || !CanReadCompressedData(Index))
		return false;
	const CDatafile *pFile = m_pDataFile;
	const unsigned Capacity = std::min(static_cast<unsigned>(pFile->GetFileDataSize(Index)), DATA_CHUNK_SIZE);
	std::unique_ptr<unsigned char[]> pBuffer(new(std::nothrow) unsigned char[Capacity]);
	if(!pBuffer)
		return false;
	IOperations DefaultOperations;
	auto &Operations = pFile->m_pOperations ? *pFile->m_pOperations : DefaultOperations;
	return pFile->ReadChunks(Index, Operations, pBuffer.get(), Capacity, Consumer, RetryIo);
}

void *CDataFileReader::GetData(int Index)
{
	dbg_assert(m_pDataFile != nullptr, "File not open");

	return m_pDataFile->GetData(Index, false);
}

void *CDataFileReader::PrepareData(int Index, const std::function<bool()> &Cancelled)
{
	if(!Cancelled)
		return GetData(Index);
	CDatafile::SBlockCancellation Control{Cancelled};
	return m_pDataFile && !Control.Check() ? m_pDataFile->GetData(Index, false, &Control) : nullptr;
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

bool CDataFileReader::PrepareIdentity(const std::function<bool()> &Cancelled) const
{
	return m_pDataFile && (!Cancelled || !Cancelled()) && m_pDataFile->EnsureIdentity(Cancelled);
}

SHA256_DIGEST CDataFileReader::Sha256() const
{
	dbg_assert(m_pDataFile != nullptr, "File not open");

	return m_pDataFile->EnsureIdentity() ? m_pDataFile->m_Sha256 : SHA256_DIGEST{};
}

unsigned CDataFileReader::Crc() const
{
	dbg_assert(m_pDataFile != nullptr, "File not open");

	return m_pDataFile->EnsureIdentity() ? m_pDataFile->m_Crc : 0;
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
	CBuffer pCopy;
	if(pData && Size > 0 && Size <= (size_t)std::numeric_limits<int>::max() && m_vDatas.size() < (size_t)std::numeric_limits<int>::max())
	{
		pCopy.reset(m_pOperations->Allocate(Size));
		if(pCopy)
			mem_copy(pCopy.get(), pData, Size);
	}
	return AddOwnedData(Size, std::move(pCopy), CompressionLevel);
}

int CDataFileWriter::AddOwnedData(size_t Size, CBuffer pData, ECompressionLevel CompressionLevel)
{
	if(m_Error || m_Finished)
		return -1;
	if(!pData || Size == 0 || Size > (size_t)std::numeric_limits<int>::max() || m_vDatas.size() >= (size_t)std::numeric_limits<int>::max())
	{
		m_Error = true;
		return -1;
	}
	try
	{
		CDataInfo Info{};
		Info.m_pUncompressedData = std::move(pData);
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

	// 写入器已持有独立副本，只在该副本上转序。
	const int Index = AddData(Size, pData);
	if(Index >= 0)
		SwapEndianInPlace(m_vDatas[Index].m_pUncompressedData.get(), Size);
	return Index;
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
		// 所有块都压缩后才能写偏移表，提前归还大块的多余容量。自定义分配器只保证
		// 可用 free 释放，不能假定支持 realloc。缩容失败仍持有全部已压缩字节。
		if(m_pOperations == &m_DefaultOperations && Capacity - CompressedSize >= DATA_CHUNK_SIZE)
		{
			void *pBuffer = DataInfo.m_pCompressedData.release();
			void *pTrimmed = std::realloc(pBuffer, CompressedSize);
			DataInfo.m_pCompressedData.reset(pTrimmed ? pTrimmed : pBuffer);
		}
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
