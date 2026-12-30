/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef ENGINE_SHARED_DATAFILE_H
#define ENGINE_SHARED_DATAFILE_H

#include "uuid_manager.h"

#include <base/hash.h>
#include <base/types.h>

#include <engine/storage.h>

#include <cstdint>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <vector>

enum
{
	ITEMTYPE_EX = 0xFFFF,
};

/**
 * 数据处理器函数在某数据项首次成功解压后被调用。
 * 函数可以校验数据，出错时返回 `std::make_pair(nullptr, 0)`，成功时返回原始数据。
 * 函数也可以替换数据并返回新的数据指针与大小；新数据必须用 `malloc` 分配。
 * 返回不同数据或出错时，函数必须用 `free` 释放原始数据。
 * 返回长度须能由读取器的 `int` 长度接口表示，超范围结果由读取器释放并拒绝。
 */
// 取消回调只在处理期间有效，不得保存到块或地图中。取消时返回值仍按相同的所有权规则释放。
using FDataProcessor = std::function<std::pair<void *, size_t>(void *pData, size_t Size, const std::function<bool()> &Cancelled)>;

// raw datafile access
class IAllocationResource;

class CDataFileReader
{
public:
	class IOperations
	{
	public:
		virtual ~IOperations() = default;
		// 与 io_length 一致，查询后将文件位置恢复到起点。
		virtual int64_t Length(IOHANDLE File) noexcept;
		virtual unsigned Read(IOHANDLE File, void *pData, unsigned Size) noexcept;
		// 返回的缓冲必须可由 free 回收，包括交给数据处理器的输入。
		virtual void *Allocate(size_t Size) noexcept;
	};

private:
	class CDatafile *m_pDataFile = nullptr;

	int GetExternalItemType(int InternalType, CUuid *pUuid);
	int GetInternalItemType(int ExternalType);

public:
	~CDataFileReader();
	CDataFileReader &operator=(CDataFileReader &&Other) noexcept;

	[[nodiscard]] bool Open(class IStorage *pStorage, const char *pFilename, int StorageType);
	// 校验分配器只在 Open 期间借用；空指针沿用普通 new/delete 分配。
	[[nodiscard]] bool Open(class IStorage *pStorage, const char *pFilename, int StorageType, IAllocationResource *pValidationMemory);
	// 文件操作只借用，须存活到 Close 或移动后的持有者关闭；默认操作不保留临时对象。
	[[nodiscard]] bool Open(class IStorage *pStorage, const char *pFilename, int StorageType, IAllocationResource *pValidationMemory, IOperations *pOperations, const std::function<bool()> &Cancelled = {});
	// 确认已完整读取两项文件校验值。取消或读取失败时不缓存部分结果，之后仍可重试。
	[[nodiscard]] bool PrepareIdentity(const std::function<bool()> &Cancelled) const;
	void Close();
	bool IsOpen() const;
	// 直接借用句柄时，调用者须自行排除与读取器并行操作游标的情况。
	IOHANDLE File() const;

	int GetDataSize(int Index) const;
	bool IsDataFailed(int Index) const;
	int GetStoredDataSize(int Index) const;
	void *GetData(int Index);
	// 同步准备缓存，取消时丢弃当前块的临时数据，不写入永久失败状态。
	[[nodiscard]] void *PrepareData(int Index, const std::function<bool()> &Cancelled);
	bool CanReadCompressedData(int Index) const;
	bool ReadCompressedData(int Index, std::vector<unsigned char> &vData) const;
	// 分片读取 v4 压缩块，避免为超大内嵌资源先分配整块压缩缓冲。
	// 回调可查询身份或读取其他块，不能关闭文件或销毁读取器。
	// 提供 RetryIo 时仅在寻址或短读失败后询问一次，重试不重复交付已消费的分片。
	bool ReadCompressedDataChunked(int Index, const std::function<bool(const unsigned char *, size_t)> &Consumer, const std::function<bool()> &RetryIo = {}) const;
	void *GetDataSwapped(int Index); // makes sure that the data is 32bit LE ints when saved
	const char *GetDataString(int Index);
	void AddDataProcessor(int Index, FDataProcessor DataProcessor);
	// 输入预算在读取/解压分配前检查，不改变处理结果长度的独立检查。
	void AddDataProcessor(int Index, size_t MaxInputSize, FDataProcessor DataProcessor);
	// 与 UnloadData 的缓存失效相同，只把已加载的缓冲转交给调用者以 free 释放。处理器在下次读取时仍生效。
	[[nodiscard]] void *TakeData(int Index);
	void UnloadData(int Index);
	int NumData() const;

	int GetItemSize(int Index) const;
	void *GetItem(int Index, int *pType = nullptr, int *pId = nullptr, CUuid *pUuid = nullptr);
	void GetType(int Type, int *pStart, int *pNum);
	int FindItemIndex(int Type, int Id);
	void *FindItem(int Type, int Id);
	bool OverrideItemData(int Index, const void *pData, size_t Size);
	int NumItems() const;

	SHA256_DIGEST Sha256() const;
	unsigned Crc() const;
	int Size() const;
};

// write access
class CDataFileWriter
{
public:
	enum ECompressionLevel
	{
		COMPRESSION_DEFAULT,
		COMPRESSION_BEST,
	};

	class IOperations
	{
	public:
		virtual ~IOperations() = default;
		// 返回的内存由 free 释放；注入对象须比写入器及其移动后的实例存活更久。
		virtual void *Allocate(size_t Size) noexcept;
		virtual bool Compress(void *pOutput, unsigned long &OutputSize, const void *pInput, unsigned long InputSize, int Level);
		virtual unsigned Write(IOHANDLE File, const void *pData, unsigned Size);
		virtual int Error(IOHANDLE File);
		// 即使返回失败也已消费句柄，不能重试关闭。
		virtual int Close(IOHANDLE File) noexcept;
	};

private:
	struct CFreeDeleter
	{
		void operator()(void *pData) const noexcept { std::free(pData); }
	};
	using CBuffer = std::unique_ptr<void, CFreeDeleter>;

	class CDataInfo
	{
	public:
		CBuffer m_pUncompressedData;
		int m_UncompressedSize;
		CBuffer m_pCompressedData;
		int m_CompressedSize;
		ECompressionLevel m_CompressionLevel;
	};

	class CItemInfo
	{
	public:
		int m_Type;
		int m_Id;
		int m_Size;
		int m_Next;
		int m_Prev;
		CBuffer m_pData;
	};

	class CItemTypeInfo
	{
	public:
		int m_Num = 0;
		int m_First = -1;
		int m_Last = -1;
	};

	class CExtendedItemType
	{
	public:
		int m_Type;
		CUuid m_Uuid;
	};

	IOperations m_DefaultOperations;
	IOperations *m_pOperations;
	IOHANDLE m_File = nullptr;
	bool m_Error = false;
	bool m_Finished = false;
	std::map<uint16_t, CItemTypeInfo, std::less<>> m_ItemTypes; // item types must be sorted in ascending order
	std::vector<CItemInfo> m_vItems;
	std::vector<CDataInfo> m_vDatas;
	std::vector<CExtendedItemType> m_vExtendedItemTypes;

	// 导入地图设置时，允许地图把可卸载的已解压块直接交给写入器。
	friend class CMap;
	int AddOwnedData(size_t Size, CBuffer pData, ECompressionLevel CompressionLevel);
	int GetTypeFromIndex(int Index) const;
	int GetExtendedItemTypeIndex(int Type, const CUuid *pUuid);
	bool WriteFile();
	bool Write(const void *pData, unsigned Size);

public:
	explicit CDataFileWriter(IOperations *pOperations = nullptr);
	// NOLINTNEXTLINE(bugprone-exception-escape)
	CDataFileWriter(CDataFileWriter &&Other) :
		m_pOperations(Other.m_pOperations == &Other.m_DefaultOperations ? &m_DefaultOperations : Other.m_pOperations),
		m_File(Other.m_File),
		m_Error(Other.m_Error),
		m_Finished(Other.m_Finished),
		m_ItemTypes(std::move(Other.m_ItemTypes)),
		m_vItems(std::move(Other.m_vItems)),
		m_vDatas(std::move(Other.m_vDatas)),
		m_vExtendedItemTypes(std::move(Other.m_vExtendedItemTypes))
	{
		Other.m_File = nullptr;
		Other.m_Error = true;
		Other.m_Finished = true;
	}
	~CDataFileWriter();

	[[nodiscard]] bool Open(class IStorage *pStorage, const char *pFilename, int StorageType = IStorage::TYPE_SAVE);
	int AddItem(int Type, int Id, size_t Size, const void *pData, const CUuid *pUuid = nullptr);
	int AddData(size_t Size, const void *pData, ECompressionLevel CompressionLevel = COMPRESSION_DEFAULT);
	int AddDataSwapped(size_t Size, const void *pData);
	int AddDataString(const char *pStr);
	// 只完成一次；任何准备、压缩、写入或关闭失败都禁止发布候选文件。
	bool Finish() noexcept;
};

#endif
