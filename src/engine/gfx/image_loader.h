#ifndef ENGINE_GFX_IMAGE_LOADER_H
#define ENGINE_GFX_IMAGE_LOADER_H

#include <base/types.h>

#include <engine/image.h>

#include <functional>
#include <limits>
#include <memory>
#include <new>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

class CByteBufferReader
{
	const uint8_t *m_pData;
	size_t m_Size;
	size_t m_ReadOffset = 0;
	bool m_Error = false;

public:
	CByteBufferReader(const uint8_t *pData, size_t Size) :
		m_pData(pData),
		m_Size(Size) {}

	// 同步解码器可以直接借用输入。成功后和 Read 一样推进游标，空段与失败由 Error 区分。
	std::span<const uint8_t> Take(size_t Size);
	bool Read(void *pData, size_t Size);
	bool Error() const { return m_Error; }
	size_t Size() const { return m_Size; }
};

class CByteBufferWriter
{
public:
	struct SAllocation
	{
		void *(*m_pfnAllocate)(size_t Size, size_t Alignment, void *pUser);
		void (*m_pfnDeallocate)(void *pData, size_t Size, size_t Alignment, void *pUser) noexcept;
		void *m_pUser;
	};

private:
	friend class CImageLoader;
	// 使用普通标准分配器，避免给旧系统增加PMR运行库依赖。
	struct CByteAllocator
	{
		const SAllocation *m_pAllocation;
		explicit CByteAllocator(const SAllocation *pAllocation = nullptr) noexcept :
			m_pAllocation(pAllocation) {}
		uint8_t *allocate(size_t Count);
		void deallocate(uint8_t *pData, size_t Count) noexcept;
	};

	template<typename T>
	struct CReboundAllocator
	{
		const SAllocation *m_pAllocation = nullptr;
		T *allocate(size_t Count)
		{
			if(Count > std::numeric_limits<size_t>::max() / sizeof(T))
				throw std::bad_array_new_length();
			if(!m_pAllocation)
				return std::allocator<T>{}.allocate(Count);
			auto *pData = m_pAllocation->m_pfnAllocate(Count * sizeof(T), alignof(T), m_pAllocation->m_pUser);
			if(!pData)
				throw std::bad_alloc();
			return static_cast<T *>(pData);
		}
		void deallocate(T *pData, size_t Count) noexcept
		{
			if(m_pAllocation)
				m_pAllocation->m_pfnDeallocate(pData, Count * sizeof(T), alignof(T), m_pAllocation->m_pUser);
			else
				std::allocator<T>{}.deallocate(pData, Count);
		}
	};

	template<typename T>
	using TAllocatorBase = std::conditional_t<std::is_same_v<T, uint8_t>, CByteAllocator, CReboundAllocator<T>>;

	template<typename T>
	struct CAllocator : TAllocatorBase<T>
	{
		using value_type = T;
		CAllocator() = default;
		explicit CAllocator(const SAllocation *pAllocation) noexcept :
			TAllocatorBase<T>{pAllocation} {}
		template<typename U>
		CAllocator(const CAllocator<U> &Other) noexcept :
			CAllocator(Other.m_pAllocation)
		{
		}
		template<typename U>
		struct rebind
		{
			using other = CAllocator<U>;
		};
		template<typename U>
		bool operator==(const CAllocator<U> &Other) const noexcept
		{
			return this->m_pAllocation == Other.m_pAllocation;
		}
	};
	std::vector<uint8_t, CAllocator<uint8_t>> m_vBuffer;

	// 只回退本次编码；成功标志在最后一个可longjmp的调用结束后才修改。
	class CWriteScope
	{
		CByteBufferWriter &m_Writer;
		const size_t m_PreviousSize;
		bool m_Committed = false;

	public:
		explicit CWriteScope(CByteBufferWriter &Writer) :
			m_Writer(Writer), m_PreviousSize(Writer.m_vBuffer.size()) {}
		~CWriteScope()
		{
			if(!m_Committed)
				m_Writer.m_vBuffer.resize(m_PreviousSize);
		}
		CWriteScope(const CWriteScope &) = delete;
		CWriteScope &operator=(const CWriteScope &) = delete;
		void Commit() noexcept { m_Committed = true; }
	};

public:
	// 分配表及上下文须比writer活得久，分配/释放配对且释放不抛异常。
	explicit CByteBufferWriter(const SAllocation *pAllocation = nullptr) :
		m_vBuffer(CAllocator<uint8_t>(pAllocation)) {}
	// 输入须为独立有效字节区；失败保留原字节，不让分配异常跨过C回调。
	bool Write(const void *pData, size_t Size) noexcept;
	const uint8_t *Data() const { return m_vBuffer.data(); }
	size_t Size() const { return m_vBuffer.size(); }
};

// 文件保存接管句柄；可替换 I/O 边界，编码与关闭结果仍由同一生产路径处理。
class CImageFileOperations
{
public:
	virtual ~CImageFileOperations() = default;
	virtual unsigned Write(IOHANDLE File, const void *pData, unsigned Size) noexcept;
	virtual int Close(IOHANDLE File) noexcept;
};

// 只在同步 PNG 解码期间借用；像素须与 free 兼容，成功后由 CImageInfo 持有。
class CPngReadAllocator
{
public:
	enum class EKind
	{
		STATE,
		PIXELS,
		ROWS,
		LIBPNG,
	};

	virtual ~CPngReadAllocator() = default;
	// 默认分配使用 malloc，各类别共用 free 释放。
	virtual void *Allocate(EKind Kind, size_t Size) noexcept;
	// 接受空指针；STATE、ROWS、LIBPNG 由解码器配对释放，PIXELS 使用 CImageInfo::Free。
	virtual void Deallocate(EKind Kind, void *pData) noexcept;
};

class CImageLoader
{
public:
	CImageLoader() = delete;

	enum class EPngLoadResult
	{
		SUCCESS,
		INVALID,
		RESOURCE_ERROR,
	};

	enum
	{
		PNGLITE_COLOR_TYPE = 1 << 0,
		PNGLITE_BIT_DEPTH = 1 << 1,
		PNGLITE_INTERLACE_TYPE = 1 << 2,
		PNGLITE_COMPRESSION_TYPE = 1 << 3,
		PNGLITE_FILTER_TYPE = 1 << 4,
	};

	// 接管文件句柄，取消检查只在当前线程同步调用。预览保留原始通道，正式贴图只接收 RGB/RGBA PNG 或 WebP。
	static bool LoadPngRaw(IOHANDLE File, const char *pFilename, CImageInfo &Image, int &PngliteIncompatible, const std::function<bool()> &Cancelled);
	static bool LoadTextureFile(IOHANDLE File, const char *pFilename, CImageInfo &Image, int &PngliteIncompatible, bool &NativeRgbaPng, const std::function<bool()> &Cancelled);

	static bool LoadPng(CByteBufferReader &Reader, const char *pContextName, CImageInfo &Image, int &PngliteIncompatible, size_t MaxDecodedBytes = std::numeric_limits<size_t>::max());
	static bool LoadPng(IOHANDLE File, const char *pFilename, CImageInfo &Image, int &PngliteIncompatible);
	static bool LoadPng(const void *pData, size_t Size, const char *pContextName, CImageInfo &Image, size_t MaxDecodedBytes = std::numeric_limits<size_t>::max());
	static EPngLoadResult LoadPngChecked(CByteBufferReader &Reader, const char *pContextName, CImageInfo &Image, int &PngliteIncompatible, size_t MaxDecodedBytes = std::numeric_limits<size_t>::max(), CPngReadAllocator *pAllocator = nullptr);
	static EPngLoadResult LoadPngChecked(const void *pData, size_t Size, const char *pContextName, CImageInfo &Image, size_t MaxDecodedBytes = std::numeric_limits<size_t>::max(), CPngReadAllocator *pAllocator = nullptr);

	static bool LoadWebP(CByteBufferReader &Reader, const char *pContextName, CImageInfo &Image, size_t MaxDecodedBytes = std::numeric_limits<size_t>::max());
	static bool LoadWebP(IOHANDLE File, const char *pFilename, CImageInfo &Image);
	static bool LoadWebP(const void *pData, size_t Size, const char *pContextName, CImageInfo &Image, size_t MaxDecodedBytes = std::numeric_limits<size_t>::max());

	// Comment 使用 UTF-8 iTXt 写在像素前；读取只扫描 PNG 头，不解码图片。
	static bool ReadPngComment(IOHANDLE File, const char *pFilename, std::string &Comment);
	static bool SavePng(CByteBufferWriter &Writer, const CImageInfo &Image, const char *pComment = nullptr);
	// 文件接口接管非空 File（含失败），Operations 仅在同步保存期间借用。
	static bool SavePng(IOHANDLE File, const char *pFilename, const CImageInfo &Image, const char *pComment = nullptr);
	static bool SavePng(IOHANDLE File, const char *pFilename, const CImageInfo &Image, const char *pComment, CImageFileOperations &Operations);

	static bool SaveWebP(CByteBufferWriter &Writer, const CImageInfo &Image);
	static bool SaveWebP(IOHANDLE File, const char *pFilename, const CImageInfo &Image);
	static bool SaveWebP(IOHANDLE File, const char *pFilename, const CImageInfo &Image, CImageFileOperations &Operations);
};

#endif // ENGINE_GFX_IMAGE_LOADER_H
