#include "image_loader.h"

#include "image_manipulation.h"

#include <base/log.h>
#include <base/system.h>

#include <png.h>
#if !defined(PNG_USER_MEM_SUPPORTED)
#error "PNG decoding requires libpng user memory callbacks for resource failure classification."
#endif
#if defined(CONF_WEBP)
#include <webp/decode.h>
#include <webp/encode.h>
#endif

#include <algorithm>
#include <array>
#include <csetjmp>
#include <cstdlib>
#include <limits>
#include <memory>
#include <new>

std::span<const uint8_t> CByteBufferReader::Take(size_t Size)
{
	if(m_Error || Size > m_Size - m_ReadOffset || (Size && !m_pData))
	{
		m_Error = true;
		return {};
	}
	if(!Size)
		return {};
	const std::span<const uint8_t> Bytes(m_pData + m_ReadOffset, Size);
	m_ReadOffset += Size;
	return Bytes;
}

bool CByteBufferReader::Read(void *pData, size_t Size)
{
	const auto Bytes = Take(Size);
	if(!Bytes.empty())
		mem_copy(pData, Bytes.data(), Bytes.size());
	return !m_Error;
}

// 字节分配函数在此提供外部定义，供 Clang sanitizer 构建链接。
uint8_t *CByteBufferWriter::CByteAllocator::allocate(size_t Count)
{
	if(!m_pAllocation)
		return std::allocator<uint8_t>{}.allocate(Count);
	auto *pData = m_pAllocation->m_pfnAllocate(Count, alignof(uint8_t), m_pAllocation->m_pUser);
	if(!pData)
		throw std::bad_alloc();
	return static_cast<uint8_t *>(pData);
}

void CByteBufferWriter::CByteAllocator::deallocate(uint8_t *pData, size_t Count) noexcept
{
	if(m_pAllocation)
		m_pAllocation->m_pfnDeallocate(pData, Count, alignof(uint8_t), m_pAllocation->m_pUser);
	else
		std::allocator<uint8_t>{}.deallocate(pData, Count);
}

bool CByteBufferWriter::Write(const void *pData, size_t Size) noexcept
{
	if(!Size)
		return true;
	const size_t WriteOffset = m_vBuffer.size();
	if(!pData || Size > m_vBuffer.max_size() - WriteOffset)
		return false;
	try
	{
		m_vBuffer.resize(WriteOffset + Size);
	}
	catch(...)
	{
		return false;
	}
	mem_copy(&m_vBuffer[WriteOffset], pData, Size);
	return true;
}

namespace
{
	template<typename TEncode>
	bool SaveImageFile(IOHANDLE File, const char *pFilename, const char *pFormat, CImageFileOperations &Operations, TEncode &&Encode)
	{
		if(File == nullptr)
		{
			log_error(pFormat, "failed to open file for writing. filename='%s'", pFilename);
			return false;
		}
		// 编码异常也关闭句柄；显式关闭先交出所有权，关闭失败不能再关一次。
		const auto Close = [&Operations](void *pFile) { Operations.Close(pFile); };
		std::unique_ptr<void, decltype(Close)> Owned(File, Close);
		CByteBufferWriter Writer;
		if(!Encode(Writer))
			return false;
		const bool Written = Writer.Size() <= std::numeric_limits<unsigned>::max() &&
				     Operations.Write(Owned.get(), Writer.Data(), static_cast<unsigned>(Writer.Size())) == Writer.Size();
		const bool Closed = Operations.Close(Owned.release()) == 0;
		if(!Written)
			log_error(pFormat, "failed to write image data to file. filename='%s'", pFilename);
		if(!Closed)
			log_error(pFormat, "failed to close image file. filename='%s'", pFilename);
		return Written && Closed;
	}

	class CPngInput
	{
		CByteBufferReader *m_pReader = nullptr;
		IOHANDLE m_File = nullptr;
		size_t m_Remaining = MAX_FILE_SIZE;

	public:
		// 与 io_read_all 一致，文件在读取期间增长也不能绕过上限。
		static constexpr int64_t MAX_FILE_SIZE = 1024 * 1024 * 1024;

		explicit CPngInput(CByteBufferReader &Reader) :
			m_pReader(&Reader) {}
		explicit CPngInput(IOHANDLE File, size_t ReadBudget = MAX_FILE_SIZE) :
			m_File(File),
			m_Remaining(std::min<size_t>(ReadBudget, MAX_FILE_SIZE)) {}

		bool Read(void *pData, size_t Size)
		{
			if(m_pReader)
				return m_pReader->Read(pData, Size);
			if(Size > m_Remaining || io_read(m_File, pData, static_cast<unsigned>(Size)) != Size || io_error(m_File))
				return false;
			m_Remaining -= Size;
			return true;
		}
	};

	struct STexturePngRead
	{
		bool m_TryWebP = false;
		bool m_AddedAlpha = false;
	};

	class CUserErrorStruct
	{
	public:
		const char *m_pContextName;
		std::jmp_buf m_JmpBuf;
	};

	struct SPngReadState
	{
		CUserErrorStruct m_Error;
		CPngReadAllocator &m_Allocator;
		png_structp m_pPng = nullptr;
		png_infop m_pInfo = nullptr;
		png_bytepp m_pRows = nullptr;
		bool m_AllocationFailed = false;

		explicit SPngReadState(CPngReadAllocator &Allocator) noexcept :
			m_Allocator(Allocator) {}
		~SPngReadState()
		{
			m_Allocator.Deallocate(CPngReadAllocator::EKind::ROWS, m_pRows);
			if(m_pPng != nullptr)
				png_destroy_read_struct(&m_pPng, &m_pInfo, nullptr);
		}
	};

	struct SPngReadStateDeleter
	{
		CPngReadAllocator &m_Allocator;
		void operator()(SPngReadState *pState) const noexcept
		{
			if(pState)
			{
				pState->~SPngReadState();
				m_Allocator.Deallocate(CPngReadAllocator::EKind::STATE, pState);
			}
		}
	};

	png_voidp AllocatePngRead(png_structp pPng, png_alloc_size_t Size) noexcept
	{
		auto &State = *static_cast<SPngReadState *>(png_get_mem_ptr(pPng));
		void *pData = State.m_Allocator.Allocate(CPngReadAllocator::EKind::LIBPNG, Size);
		if(pData == nullptr)
			State.m_AllocationFailed = true;
		return pData;
	}

	void DeallocatePngRead(png_structp pPng, png_voidp pData) noexcept
	{
		auto &State = *static_cast<SPngReadState *>(png_get_mem_ptr(pPng));
		State.m_Allocator.Deallocate(CPngReadAllocator::EKind::LIBPNG, pData);
	}

} // namespace

void *CPngReadAllocator::Allocate(EKind, size_t Size) noexcept
{
	return std::malloc(Size);
}

void CPngReadAllocator::Deallocate(EKind, void *pData) noexcept
{
	std::free(pData);
}

unsigned CImageFileOperations::Write(IOHANDLE File, const void *pData, unsigned Size) noexcept
{
	return io_write(File, pData, Size);
}

int CImageFileOperations::Close(IOHANDLE File) noexcept
{
	return io_close(File);
}

[[noreturn]] static void PngErrorCallback(png_structp pPngStruct, png_const_charp pErrorMessage)
{
	CUserErrorStruct *pUserStruct = static_cast<CUserErrorStruct *>(png_get_error_ptr(pPngStruct));
	log_error("png", "error for file \"%s\": %s", pUserStruct->m_pContextName, pErrorMessage);
	std::longjmp(pUserStruct->m_JmpBuf, 1);
}

static void PngWarningCallback(png_structp pPngStruct, png_const_charp pWarningMessage)
{
	CUserErrorStruct *pUserStruct = static_cast<CUserErrorStruct *>(png_get_error_ptr(pPngStruct));
	log_warn("png", "warning for file \"%s\": %s", pUserStruct->m_pContextName, pWarningMessage);
}

static void PngReadDataCallback(png_structp pPngStruct, png_bytep pOutBytes, png_size_t ByteCountToRead)
{
	auto *pReader = static_cast<CPngInput *>(png_get_io_ptr(pPngStruct));
	if(!pReader->Read(pOutBytes, ByteCountToRead))
	{
		png_error(pPngStruct, "Could not read all bytes, file was too small");
	}
}

static CImageInfo::EImageFormat ImageFormatFromChannelCount(int ColorChannelCount)
{
	switch(ColorChannelCount)
	{
	case 1:
		return CImageInfo::FORMAT_R;
	case 2:
		return CImageInfo::FORMAT_RA;
	case 3:
		return CImageInfo::FORMAT_RGB;
	case 4:
		return CImageInfo::FORMAT_RGBA;
	default:
		dbg_assert_failed("ColorChannelCount invalid");
	}
}

static bool ImageDataSize(size_t Width, size_t Height, CImageInfo::EImageFormat Format, size_t &DataSize)
{
	const size_t PixelSize = CImageInfo::PixelSize(Format);
	if(Width == 0 || Height == 0 || Width > std::numeric_limits<size_t>::max() / Height)
	{
		DataSize = 0;
		return false;
	}
	const size_t PixelCount = Width * Height;
	if(PixelCount > std::numeric_limits<size_t>::max() / PixelSize)
	{
		DataSize = 0;
		return false;
	}
	DataSize = PixelCount * PixelSize;
	return true;
}

static int PngliteIncompatibility(png_structp pPngStruct, png_infop pPngInfo)
{
	int Result = 0;

	const int ColorType = png_get_color_type(pPngStruct, pPngInfo);
	switch(ColorType)
	{
	case PNG_COLOR_TYPE_GRAY:
	case PNG_COLOR_TYPE_RGB:
	case PNG_COLOR_TYPE_RGB_ALPHA:
	case PNG_COLOR_TYPE_GRAY_ALPHA:
		break;
	default:
		log_debug("png", "color type %d unsupported by pnglite", ColorType);
		Result |= CImageLoader::PNGLITE_COLOR_TYPE;
	}

	const int BitDepth = png_get_bit_depth(pPngStruct, pPngInfo);
	switch(BitDepth)
	{
	case 8:
	case 16:
		break;
	default:
		log_debug("png", "bit depth %d unsupported by pnglite", BitDepth);
		Result |= CImageLoader::PNGLITE_BIT_DEPTH;
	}

	const int InterlaceType = png_get_interlace_type(pPngStruct, pPngInfo);
	if(InterlaceType != PNG_INTERLACE_NONE)
	{
		log_debug("png", "interlace type %d unsupported by pnglite", InterlaceType);
		Result |= CImageLoader::PNGLITE_INTERLACE_TYPE;
	}

	if(png_get_compression_type(pPngStruct, pPngInfo) != PNG_COMPRESSION_TYPE_BASE)
	{
		log_debug("png", "non-default compression type unsupported by pnglite");
		Result |= CImageLoader::PNGLITE_COMPRESSION_TYPE;
	}

	if(png_get_filter_type(pPngStruct, pPngInfo) != PNG_FILTER_TYPE_BASE)
	{
		log_debug("png", "non-default filter type unsupported by pnglite");
		Result |= CImageLoader::PNGLITE_FILTER_TYPE;
	}

	return Result;
}

bool CImageLoader::LoadPng(CByteBufferReader &Reader, const char *pContextName, CImageInfo &Image, int &PngliteIncompatible, size_t MaxDecodedBytes)
{
	return LoadPngChecked(Reader, pContextName, Image, PngliteIncompatible, MaxDecodedBytes) == EPngLoadResult::SUCCESS;
}

static CImageLoader::EPngLoadResult DecodePng(CPngInput &Reader, const char *pContextName, CImageInfo &Image, int &PngliteIncompatible, size_t MaxDecodedBytes, CPngReadAllocator *pAllocator, const std::function<bool()> &Cancelled = {}, STexturePngRead *pTexture = nullptr)
{
	using EPngLoadResult = CImageLoader::EPngLoadResult;
	CPngReadAllocator DefaultAllocator;
	CPngReadAllocator &Allocator = pAllocator != nullptr ? *pAllocator : DefaultAllocator;
	void *pStateMemory = Allocator.Allocate(CPngReadAllocator::EKind::STATE, sizeof(SPngReadState));
	if(pStateMemory == nullptr)
		return EPngLoadResult::RESOURCE_ERROR;
	// owner 在 setjmp 前建立；回跳后只读取堆上的错误标记和已登记指针。
	const std::unique_ptr<SPngReadState, SPngReadStateDeleter> pState(new(pStateMemory) SPngReadState(Allocator), SPngReadStateDeleter{Allocator});
	pState->m_Error = {pContextName, {}};
	if(setjmp(pState->m_Error.m_JmpBuf))
	{
		Image.Free();
		return pState->m_AllocationFailed ? EPngLoadResult::RESOURCE_ERROR : EPngLoadResult::INVALID;
	}
	pState->m_pPng = png_create_read_struct_2(png_get_libpng_ver(nullptr), &pState->m_Error, PngErrorCallback, PngWarningCallback, pState.get(), AllocatePngRead, DeallocatePngRead);
	if(pState->m_pPng == nullptr)
		return pState->m_AllocationFailed ? EPngLoadResult::RESOURCE_ERROR : EPngLoadResult::INVALID;
	pState->m_pInfo = png_create_info_struct(pState->m_pPng);
	if(pState->m_pInfo == nullptr)
		return pState->m_AllocationFailed ? EPngLoadResult::RESOURCE_ERROR : EPngLoadResult::INVALID;

	png_byte aSignature[8];
	if(!Reader.Read(aSignature, sizeof(aSignature)) || png_sig_cmp(aSignature, 0, sizeof(aSignature)) != 0)
	{
		if(pTexture)
			pTexture->m_TryWebP = true;
		else
			log_error("png", "file is not a valid PNG file (signature mismatch).");
		return EPngLoadResult::INVALID;
	}

	png_set_read_fn(pState->m_pPng, &Reader, PngReadDataCallback);
	png_set_sig_bytes(pState->m_pPng, sizeof(aSignature));

#if defined(PNG_SET_USER_LIMITS_SUPPORTED)
	if(MaxDecodedBytes != std::numeric_limits<size_t>::max())
	{
		png_set_chunk_malloc_max(pState->m_pPng, 1024 * 1024);
		png_set_chunk_cache_max(pState->m_pPng, 16);
	}
#endif
	png_read_info(pState->m_pPng, pState->m_pInfo);

	const png_uint_32 PngWidth = png_get_image_width(pState->m_pPng, pState->m_pInfo);
	const png_uint_32 PngHeight = png_get_image_height(pState->m_pPng, pState->m_pInfo);
	const png_byte BitDepth = png_get_bit_depth(pState->m_pPng, pState->m_pInfo);
	const int ColorType = png_get_color_type(pState->m_pPng, pState->m_pInfo);
	// 兼容性判断必须在任何 png_set_* 变换前读取原始色彩类型。
	const int PngliteCompatible = PngliteIncompatibility(pState->m_pPng, pState->m_pInfo);

	if(PngWidth == 0 || PngHeight == 0 || PngWidth > (png_uint_32)std::numeric_limits<int>::max() || PngHeight > (png_uint_32)std::numeric_limits<int>::max())
	{
		log_error("png", "image has invalid dimensions. width=%u height=%u", (unsigned)PngWidth, (unsigned)PngHeight);
		return EPngLoadResult::INVALID;
	}
	const int Width = (int)PngWidth;
	const int Height = (int)PngHeight;
	// 按 RGBA 的最坏情况限制像素，后续格式转换也不能突破调用方预算。
	size_t RgbaDataSize = 0;
	if(!ImageDataSize(Width, Height, CImageInfo::FORMAT_RGBA, RgbaDataSize) || RgbaDataSize > MaxDecodedBytes)
	{
		log_error("png", "image exceeds decoded byte budget. width=%d height=%d", Width, Height);
		return EPngLoadResult::INVALID;
	}

	// 灰度 PNG 仅允许预览等原始通道读取者使用，正式贴图无需先解完整张再丢弃。
	if(pTexture && (ColorType == PNG_COLOR_TYPE_GRAY || ColorType == PNG_COLOR_TYPE_GRAY_ALPHA))
		return EPngLoadResult::INVALID;

	if(BitDepth == 16)
	{
		png_set_strip_16(pState->m_pPng);
	}
	else if(BitDepth > 8 || BitDepth == 0)
	{
		log_error("png", "bit depth %d not supported.", BitDepth);
		return EPngLoadResult::INVALID;
	}

	if(ColorType == PNG_COLOR_TYPE_PALETTE)
	{
		png_set_palette_to_rgb(pState->m_pPng);
	}

	if(ColorType == PNG_COLOR_TYPE_GRAY && BitDepth < 8)
	{
		png_set_expand_gray_1_2_4_to_8(pState->m_pPng);
	}

	if(png_get_valid(pState->m_pPng, pState->m_pInfo, PNG_INFO_tRNS))
	{
		png_set_tRNS_to_alpha(pState->m_pPng);
	}
#if defined(PNG_READ_FILLER_SUPPORTED)
	else if(pTexture && (ColorType == PNG_COLOR_TYPE_RGB || ColorType == PNG_COLOR_TYPE_PALETTE))
	{
		// 正式贴图在缩放前就需要不透明的 RGBA。让 libpng 直接写最终布局，避免同时保留 RGB 和 RGBA。
		png_set_filler(pState->m_pPng, 0xff, PNG_FILLER_AFTER);
		pTexture->m_AddedAlpha = true;
	}
#endif

	// Adam7 的每一遍都按完整图高提交各行，保留前一遍已经写入的像素。
#if defined(PNG_READ_INTERLACING_SUPPORTED)
	const int Passes = png_set_interlace_handling(pState->m_pPng);
#else
	constexpr int Passes = 1;
#endif
	png_read_update_info(pState->m_pPng, pState->m_pInfo);

	const int ColorChannelCount = png_get_channels(pState->m_pPng, pState->m_pInfo);
	const size_t BytesInRow = png_get_rowbytes(pState->m_pPng, pState->m_pInfo);
	const CImageInfo::EImageFormat ImageFormat = ImageFormatFromChannelCount(ColorChannelCount);
	size_t ExpectedDataSize = 0;
	if(BytesInRow == 0 || ColorChannelCount <= 0 || (size_t)Width > std::numeric_limits<size_t>::max() / CImageInfo::PixelSize(ImageFormat) ||
		(size_t)BytesInRow != (size_t)Width * CImageInfo::PixelSize(ImageFormat) ||
		!ImageDataSize(Width, Height, ImageFormat, ExpectedDataSize))
	{
		log_error("png", "image dimensions are too large. width=%d height=%d rowbytes=%" PRIzu " channels=%d", Width, Height, BytesInRow, ColorChannelCount);
		return EPngLoadResult::INVALID;
	}

	if(Cancelled && Cancelled())
		return EPngLoadResult::INVALID;
	Image.m_pData = static_cast<uint8_t *>(Allocator.Allocate(CPngReadAllocator::EKind::PIXELS, ExpectedDataSize));
	if(Image.m_pData == nullptr)
	{
		log_error("png", "failed to allocate image data. width=%d height=%d bytes=%" PRIzu, Width, Height, ExpectedDataSize);
		return EPngLoadResult::RESOURCE_ERROR;
	}
	// 在 libpng 调用之间检查取消。宽图每批约 1 MiB，至少读一整行，逐遍保留 Adam7 的前序像素。
	int RowCapacity = std::min(Height, 128);
	if(Cancelled)
		RowCapacity = std::min(RowCapacity, std::max(1, static_cast<int>((1024 * 1024) / BytesInRow)));
	pState->m_pRows = static_cast<png_bytepp>(Allocator.Allocate(CPngReadAllocator::EKind::ROWS, static_cast<size_t>(RowCapacity) * sizeof(png_bytep)));
	if(pState->m_pRows == nullptr)
	{
		Image.Free();
		log_error("png", "failed to allocate row pointers. height=%d", Height);
		return EPngLoadResult::RESOURCE_ERROR;
	}
	for(int Pass = 0; Pass < Passes; ++Pass)
	{
		for(int First = 0; First < Height;)
		{
			const int Rows = std::min(RowCapacity, Height - First);
			for(int y = 0; y < Rows; ++y)
				pState->m_pRows[y] = &Image.m_pData[static_cast<size_t>(First + y) * BytesInRow];
			png_read_rows(pState->m_pPng, pState->m_pRows, nullptr, static_cast<png_uint_32>(Rows));
			if(Cancelled && Cancelled())
			{
				Image.Free();
				return EPngLoadResult::INVALID;
			}
			First += Rows;
		}
	}

	// 读取不足由 PngReadDataCallback 触发错误回跳，只有全部像素读完才能发布元数据。
	Image.m_Width = Width;
	Image.m_Height = Height;
	Image.m_Format = ImageFormat;
	PngliteIncompatible = PngliteCompatible;
	// libpng 可跳过非关键元数据的分配失败；正文仍成功时保留旧 bool 成功语义。
	return EPngLoadResult::SUCCESS;
}

CImageLoader::EPngLoadResult CImageLoader::LoadPngChecked(CByteBufferReader &Reader, const char *pContextName, CImageInfo &Image, int &PngliteIncompatible, size_t MaxDecodedBytes, CPngReadAllocator *pAllocator)
{
	CPngInput Input(Reader);
	return DecodePng(Input, pContextName, Image, PngliteIncompatible, MaxDecodedBytes, pAllocator);
}

#if defined(CONF_WEBP)
static bool DecodeWebPFile(IOHANDLE File, int64_t Length, const char *pFilename, CImageInfo &Image, const std::function<bool()> &Cancelled);
#endif

static bool DecodeImageFile(IOHANDLE File, const char *pFilename, CImageInfo &Image, int &PngliteIncompatible, const std::function<bool()> &Cancelled, bool *pNativeRgbaPng)
{
	if(!File)
	{
		log_error("png", "failed to open file for reading. filename='%s'", pFilename);
		return false;
	}

	const std::unique_ptr<void, decltype(&io_close)> OwnedFile(File, io_close);
	if(Cancelled && Cancelled())
		return false;
	const int64_t Length = io_length(File);
	if(Length > CPngInput::MAX_FILE_SIZE)
	{
		log_error("png", "file is too large. filename='%s'", pFilename);
		return false;
	}

	// 不可定位的输入只读取一次。普通 PNG 直接按 libpng 请求的长度读取。
	std::unique_ptr<void, decltype(&free)> pBytes(nullptr, free);
	unsigned Size = 0;
	if(Length < 0)
	{
		void *pData;
		if(!io_read_all(File, &pData, &Size))
		{
			log_error("png", "failed to read file. filename='%s'", pFilename);
			return false;
		}
		pBytes.reset(pData);
		if(Cancelled && Cancelled())
			return false;
	}
	CByteBufferReader Memory(static_cast<const uint8_t *>(pBytes.get()), Size);
	CPngInput Input = Length < 0 ? CPngInput(Memory) : CPngInput(File);
	STexturePngRead Texture;
	if(DecodePng(Input, pFilename, Image, PngliteIncompatible, std::numeric_limits<size_t>::max(), nullptr, Cancelled, pNativeRgbaPng ? &Texture : nullptr) == CImageLoader::EPngLoadResult::SUCCESS)
	{
		if(!pNativeRgbaPng)
			return true;
		// 不支持 PNG_READ_FILLER_SUPPORTED 的构建仍走原来的 RGB 转换。
		*pNativeRgbaPng = Image.m_Format == CImageInfo::FORMAT_RGBA && !Texture.m_AddedAlpha;
		if(Image.m_Format == CImageInfo::FORMAT_RGB)
			ConvertToRgba(Image);
		if(Image.m_Format == CImageInfo::FORMAT_RGBA)
			return true;
		Image.Free();
		PngliteIncompatible = 0;
		return false;
	}

	// 只有签名不匹配时才尝试 WebP。复用同一文件，避免切图取消或损坏的 PNG 再次分配整份输入。
	if(!Texture.m_TryWebP || (Cancelled && Cancelled()))
		return false;
	if(Length >= 0)
	{
		if(io_seek(File, 0, IOSEEK_START) != 0)
			return false;
#if !defined(CONF_WEBP)
		// 只读到 RIFF 的格式标识，保留不支持 WebP 的原有诊断。
		std::array<uint8_t, 12> aHeader;
		const unsigned Read = io_read(File, aHeader.data(), static_cast<unsigned>(aHeader.size()));
		return CImageLoader::LoadWebP(aHeader.data(), Read, pFilename, Image);
#else
		if(!DecodeWebPFile(File, Length, pFilename, Image, Cancelled))
			return false;
#endif
	}
	else if(!CImageLoader::LoadWebP(pBytes.get(), Size, pFilename, Image))
		return false;
	if(Cancelled && Cancelled())
	{
		Image.Free();
		return false;
	}
	PngliteIncompatible = 0;
	return true;
}

bool CImageLoader::LoadTextureFile(IOHANDLE File, const char *pFilename, CImageInfo &Image, int &PngliteIncompatible, bool &NativeRgbaPng, const std::function<bool()> &Cancelled)
{
	NativeRgbaPng = false;
	return DecodeImageFile(File, pFilename, Image, PngliteIncompatible, Cancelled, &NativeRgbaPng);
}

bool CImageLoader::LoadPngRaw(IOHANDLE File, const char *pFilename, CImageInfo &Image, int &PngliteIncompatible, const std::function<bool()> &Cancelled)
{
	return DecodeImageFile(File, pFilename, Image, PngliteIncompatible, Cancelled, nullptr);
}

bool CImageLoader::LoadPng(IOHANDLE File, const char *pFilename, CImageInfo &Image, int &PngliteIncompatible)
{
	if(!LoadPngRaw(File, pFilename, Image, PngliteIncompatible, {}))
	{
		log_error("png", "failed to load image from file. filename='%s'", pFilename);
		return false;
	}

	if(Image.m_Format != CImageInfo::FORMAT_RGB && Image.m_Format != CImageInfo::FORMAT_RGBA)
	{
		log_error("png", "image has unsupported format. filename='%s' format='%s'", pFilename, Image.FormatName());
		Image.Free();
		return false;
	}

	return true;
}

static void PngWriteDataCallback(png_structp pPngStruct, png_bytep pOutBytes, png_size_t ByteCountToWrite) noexcept
{
	CByteBufferWriter *pWriter = static_cast<CByteBufferWriter *>(png_get_io_ptr(pPngStruct));
	// Write已完成C++展开并返回，之后才进入libpng自己的错误跳转。
	if(!pWriter->Write(pOutBytes, ByteCountToWrite))
		png_error(pPngStruct, "Could not append encoded PNG bytes");
}

static void PngOutputFlushCallback(png_structp pPngStruct)
{
	// no need to flush memory buffer
}

static int PngColorTypeFromFormat(CImageInfo::EImageFormat Format)
{
	switch(Format)
	{
	case CImageInfo::FORMAT_R:
		return PNG_COLOR_TYPE_GRAY;
	case CImageInfo::FORMAT_RA:
		return PNG_COLOR_TYPE_GRAY_ALPHA;
	case CImageInfo::FORMAT_RGB:
		return PNG_COLOR_TYPE_RGB;
	case CImageInfo::FORMAT_RGBA:
		return PNG_COLOR_TYPE_RGBA;
	default:
		dbg_assert_failed("Format invalid");
	}
}

bool CImageLoader::ReadPngComment(IOHANDLE File, const char *pFilename, std::string &Comment)
{
	Comment.clear();
	if(File == nullptr)
		return false;

	CUserErrorStruct UserErrorStruct = {pFilename, {}};
	png_structp pPngStruct = png_create_read_struct(png_get_libpng_ver(nullptr), &UserErrorStruct, PngErrorCallback, PngWarningCallback);
	if(pPngStruct == nullptr)
	{
		io_close(File);
		return false;
	}
	png_infop pPngInfo = png_create_info_struct(pPngStruct);
	if(pPngInfo == nullptr)
	{
		png_destroy_read_struct(&pPngStruct, nullptr, nullptr);
		io_close(File);
		return false;
	}
	if(setjmp(UserErrorStruct.m_JmpBuf))
	{
		png_destroy_read_struct(&pPngStruct, &pPngInfo, nullptr);
		io_close(File);
		return false;
	}

	// 元数据来自可移动的截图文件，限制辅助 chunk 的分配与数量。
#if defined(PNG_SET_USER_LIMITS_SUPPORTED)
	png_set_chunk_malloc_max(pPngStruct, 4096);
	png_set_chunk_cache_max(pPngStruct, 16);
#endif
	CPngInput Input(File, 64 * 1024);
	png_set_read_fn(pPngStruct, &Input, [](png_structp pPng, png_bytep pBytes, png_size_t Count) {
		auto *pInput = static_cast<CPngInput *>(png_get_io_ptr(pPng));
		if(!pInput->Read(pBytes, Count))
			png_error(pPng, "PNG metadata exceeds read budget or is truncated");
	});
	png_read_info(pPngStruct, pPngInfo);
	png_textp pText = nullptr;
	const int Count = png_get_text(pPngStruct, pPngInfo, &pText, nullptr);
	bool CommentRead = true;
	for(int Index = 0; Index < Count; ++Index)
	{
		if(pText[Index].key == nullptr || str_comp(pText[Index].key, "Comment") != 0 || pText[Index].text == nullptr)
			continue;
		const size_t Length = pText[Index].compression == PNG_ITXT_COMPRESSION_NONE || pText[Index].compression == PNG_ITXT_COMPRESSION_zTXt ? pText[Index].itxt_length : pText[Index].text_length;
		if(Length <= 4096)
		{
			try
			{
				Comment.assign(pText[Index].text, Length);
			}
			catch(const std::bad_alloc &)
			{
				CommentRead = false;
			}
		}
		break;
	}
	png_destroy_read_struct(&pPngStruct, &pPngInfo, nullptr);
	io_close(File);
	return CommentRead;
}

bool CImageLoader::SavePng(CByteBufferWriter &Writer, const CImageInfo &Image, const char *pComment)
{
	if(Image.m_pData == nullptr || Image.m_Width == 0 || Image.m_Height == 0 ||
		Image.m_Width > (size_t)std::numeric_limits<int>::max() || Image.m_Height > (size_t)std::numeric_limits<int>::max() ||
		Image.m_Format < CImageInfo::FORMAT_RGB || Image.m_Format > CImageInfo::FORMAT_RA)
		return false;
	size_t DataSize = 0;
	if(!ImageDataSize((int)Image.m_Width, (int)Image.m_Height, Image.m_Format, DataSize))
		return false;
	// scope在setjmp之前建立，成功标志只在全部png调用结束后设置。
	CByteBufferWriter::CWriteScope Output(Writer);
	// 清理状态置于堆上，libpng longjmp 后不会读取值已改变的自动局部变量。
	struct SWriteState
	{
		CUserErrorStruct m_Error{"PNG encode", {}};
		png_structp m_pPng = nullptr;
		png_infop m_pInfo = nullptr;
		png_bytepp m_pRows = nullptr;
		~SWriteState()
		{
			delete[] m_pRows;
			if(m_pPng != nullptr)
				png_destroy_write_struct(&m_pPng, &m_pInfo);
		}
	};
	auto pState = std::make_unique<SWriteState>();
	pState->m_pPng = png_create_write_struct(png_get_libpng_ver(nullptr), &pState->m_Error, PngErrorCallback, PngWarningCallback);
	if(pState->m_pPng == nullptr)
		return false;
	if(setjmp(pState->m_Error.m_JmpBuf))
		return false;
	pState->m_pInfo = png_create_info_struct(pState->m_pPng);
	if(pState->m_pInfo == nullptr)
		return false;
	png_set_write_fn(pState->m_pPng, &Writer, PngWriteDataCallback, PngOutputFlushCallback);
	png_set_IHDR(pState->m_pPng, pState->m_pInfo, Image.m_Width, Image.m_Height, 8, PngColorTypeFromFormat(Image.m_Format), PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_BASE, PNG_FILTER_TYPE_BASE);
	if(pComment != nullptr && pComment[0] != '\0')
	{
		png_text Text = {};
		Text.compression = PNG_ITXT_COMPRESSION_NONE;
		Text.key = const_cast<char *>("Comment");
		Text.text = const_cast<char *>(pComment);
		Text.itxt_length = str_length(pComment);
		Text.lang = const_cast<char *>("");
		Text.lang_key = const_cast<char *>("");
		png_set_text(pState->m_pPng, pState->m_pInfo, &Text, 1);
	}
	png_write_info(pState->m_pPng, pState->m_pInfo);
	for(size_t Y = 0; Y < Image.m_Height; ++Y)
		png_write_row(pState->m_pPng, Image.m_pData + Y * Image.m_Width * CImageInfo::PixelSize(Image.m_Format));
	png_write_end(pState->m_pPng, pState->m_pInfo);
	Output.Commit();
	return true;
}

bool CImageLoader::SavePng(IOHANDLE File, const char *pFilename, const CImageInfo &Image, const char *pComment)
{
	CImageFileOperations Operations;
	return SavePng(File, pFilename, Image, pComment, Operations);
}

bool CImageLoader::SavePng(IOHANDLE File, const char *pFilename, const CImageInfo &Image, const char *pComment, CImageFileOperations &Operations)
{
	return SaveImageFile(File, pFilename, "png", Operations, [&](CByteBufferWriter &Writer) { return SavePng(Writer, Image, pComment); });
}

bool CImageLoader::SaveWebP(CByteBufferWriter &Writer, const CImageInfo &Image)
{
#if defined(CONF_WEBP)
	if(!Image.m_pData || Image.m_Width == 0 || Image.m_Height == 0 ||
		Image.m_Width > WEBP_MAX_DIMENSION || Image.m_Height > WEBP_MAX_DIMENSION ||
		Image.m_Format < CImageInfo::FORMAT_RGB || Image.m_Format > CImageInfo::FORMAT_RA)
		return false;
	size_t DataSize;
	if(!ImageDataSize(Image.m_Width, Image.m_Height, Image.m_Format, DataSize))
		return false;
	CByteBufferWriter::CWriteScope Output(Writer);
	struct SRgbaOwner
	{
		CImageInfo m_Image;
		~SRgbaOwner() { m_Image.Free(); }
	} Rgba;
	const CImageInfo *pEncodeImage = &Image;
	if(Image.m_Format != CImageInfo::FORMAT_RGBA)
	{
		// ConvertToRgbaAlloc的布尔值表示是否原本RGBA，实际转换成功以目标指针确认。
		ConvertToRgbaAlloc(Rgba.m_Image.m_pData, Image);
		if(!Rgba.m_Image.m_pData)
			return false;
		Rgba.m_Image.m_Width = Image.m_Width;
		Rgba.m_Image.m_Height = Image.m_Height;
		Rgba.m_Image.m_Format = CImageInfo::FORMAT_RGBA;
		pEncodeImage = &Rgba.m_Image;
	}

	uint8_t *pOutput = nullptr;
	const size_t EncodedSize = WebPEncodeLosslessRGBA(
		pEncodeImage->m_pData,
		(int)pEncodeImage->m_Width,
		(int)pEncodeImage->m_Height,
		(int)(pEncodeImage->m_Width * 4),
		&pOutput);
	std::unique_ptr<uint8_t, decltype(&WebPFree)> Encoded(pOutput, WebPFree);
	Rgba.m_Image.Free();
	if(EncodedSize == 0 || !Encoded)
	{
		log_error("webp", "failed to encode WebP image");
		return false;
	}

	if(!Writer.Write(Encoded.get(), EncodedSize))
		return false;
	Output.Commit();
	return true;
#else
	(void)Writer;
	(void)Image;
	log_error("webp", "cannot save WebP: client was built without libwebp support");
	return false;
#endif
}

bool CImageLoader::SaveWebP(IOHANDLE File, const char *pFilename, const CImageInfo &Image)
{
	CImageFileOperations Operations;
	return SaveWebP(File, pFilename, Image, Operations);
}

bool CImageLoader::SaveWebP(IOHANDLE File, const char *pFilename, const CImageInfo &Image, CImageFileOperations &Operations)
{
	return SaveImageFile(File, pFilename, "webp", Operations, [&](CByteBufferWriter &Writer) { return SaveWebP(Writer, Image); });
}

#if defined(CONF_WEBP)
template<typename TDecode>
static bool DecodeWebPInto(int Width, int Height, const char *pContextName, CImageInfo &Image, size_t MaxDecodedBytes, TDecode Decode)
{
	if(Width == 0 || Height == 0)
	{
		log_error("webp", "invalid image dimensions for '%s': %dx%d", pContextName, Width, Height);
		return false;
	}

	// 先验证预算，再直接解码到最终缓冲，避免同时持有两份完整 RGBA。
	size_t DataSizeOut = 0;
	if(Width < 0 || Height < 0 || Width > std::numeric_limits<int>::max() / 4 ||
		!ImageDataSize(Width, Height, CImageInfo::FORMAT_RGBA, DataSizeOut) || DataSizeOut > MaxDecodedBytes)
	{
		log_error("webp", "image exceeds decoded byte budget for '%s': %dx%d", pContextName, Width, Height);
		return false;
	}
	std::unique_ptr<uint8_t, decltype(&free)> pOutput(static_cast<uint8_t *>(malloc(DataSizeOut)), free);
	if(!pOutput)
	{
		log_error("webp", "failed to allocate output buffer for '%s'", pContextName);
		return false;
	}
	if(!Decode(pOutput.get(), DataSizeOut, Width * 4))
		return false;
	Image.m_Width = Width;
	Image.m_Height = Height;
	Image.m_Format = CImageInfo::FORMAT_RGBA;
	Image.m_pData = pOutput.release();
	return true;
}

static bool LoadWebPData(const uint8_t *pData, size_t DataSize, const char *pContextName, CImageInfo &Image, size_t MaxDecodedBytes)
{
	if(pData == nullptr || DataSize == 0)
	{
		log_error("webp", "empty data for '%s'", pContextName);
		return false;
	}

	int Width = 0, Height = 0;
	if(!WebPGetInfo(pData, DataSize, &Width, &Height))
	{
		log_error("webp", "invalid WebP data for '%s'", pContextName);
		return false;
	}

	return DecodeWebPInto(Width, Height, pContextName, Image, MaxDecodedBytes, [&](uint8_t *pOutput, size_t Size, int Stride) {
		if(WebPDecodeRGBAInto(pData, DataSize, pOutput, Size, Stride))
			return true;
		log_error("webp", "failed to decode WebP for '%s'", pContextName);
		return false;
	});
}

static bool DecodeWebPFile(IOHANDLE File, int64_t Length, const char *pFilename, CImageInfo &Image, const std::function<bool()> &Cancelled)
{
	const auto Stopped = [&] { return Cancelled && Cancelled(); };
	if(Length == 0 || Length > CPngInput::MAX_FILE_SIZE || Stopped())
		return false;

	// 小文件一次读完。不可定位输入和超长扩展头仍交给完整解码入口。
	constexpr unsigned BLOCK = 64 * 1024;
	constexpr size_t LIMIT = std::numeric_limits<size_t>::max();
	const auto WholeFile = [&] {
		void *pData = nullptr;
		unsigned Size = 0;
		if(!io_read_all(File, &pData, &Size))
			return false;
		const std::unique_ptr<void, decltype(&free)> pBytes(pData, free);
		return !Stopped() && LoadWebPData(static_cast<const uint8_t *>(pData), Size, pFilename, Image, LIMIT);
	};
	if(Length <= BLOCK)
		return WholeFile();

	const std::unique_ptr<uint8_t, decltype(&free)> pBuffer(static_cast<uint8_t *>(malloc(BLOCK)), free);
	if(!pBuffer || io_read(File, pBuffer.get(), BLOCK) != BLOCK || io_error(File) || Stopped())
		return false;
	WebPBitstreamFeatures Features{};
	const auto Status = WebPGetFeatures(pBuffer.get(), BLOCK, &Features);
	if(Status == VP8_STATUS_NOT_ENOUGH_DATA)
		return io_seek(File, 0, IOSEEK_START) == 0 && WholeFile();
	if(Status != VP8_STATUS_OK)
		return false;
	// 增量解码由 libwebp 持有尚未消费的压缩数据。像素直接写最终布局，取消后不发布半张图。
	return DecodeWebPInto(Features.width, Features.height, pFilename, Image, LIMIT, [&](uint8_t *pOutput, size_t Size, int Stride) {
		const std::unique_ptr<WebPIDecoder, decltype(&WebPIDelete)> pDecoder(WebPINewRGB(MODE_RGBA, pOutput, Size, Stride), WebPIDelete);
		if(!pDecoder)
			return false;
		int64_t Remaining = Length;
		unsigned Read = BLOCK;
		for(;;)
		{
			const auto Result = WebPIAppend(pDecoder.get(), pBuffer.get(), Read);
			if(Stopped())
				return false;
			if(Result == VP8_STATUS_OK)
				return true;
			Remaining -= Read;
			if(Result != VP8_STATUS_SUSPENDED || Remaining <= 0)
				return false;
			Read = static_cast<unsigned>(std::min<int64_t>(Remaining, BLOCK));
			if(io_read(File, pBuffer.get(), Read) != Read || io_error(File) || Stopped())
				return false;
		}
	});
}
#endif

bool CImageLoader::LoadWebP(CByteBufferReader &Reader, const char *pContextName, CImageInfo &Image, size_t MaxDecodedBytes)
{
#if defined(CONF_WEBP)
	const auto Bytes = Reader.Take(Reader.Size());
	if(Reader.Error())
	{
		log_error("webp", "failed to read data for '%s'", pContextName);
		return false;
	}
	return LoadWebPData(Bytes.data(), Bytes.size(), pContextName, Image, MaxDecodedBytes);
#else
	(void)Image;
	(void)MaxDecodedBytes;

	const size_t DataSize = Reader.Size();
	if(DataSize < 12)
	{
		return false;
	}

	std::array<uint8_t, 12> aHeader;
	if(!Reader.Read(aHeader.data(), aHeader.size()))
	{
		return false;
	}

	static constexpr uint8_t WEBP_RIFF[] = {'R', 'I', 'F', 'F'};
	static constexpr uint8_t WEBP_WEBP[] = {'W', 'E', 'B', 'P'};
	const bool IsWebP = mem_comp(aHeader.data(), WEBP_RIFF, std::size(WEBP_RIFF)) == 0 &&
			    mem_comp(aHeader.data() + 8, WEBP_WEBP, std::size(WEBP_WEBP)) == 0;
	if(IsWebP)
	{
		log_error("webp", "cannot load '%s': client was built without libwebp support", pContextName);
	}
	return false;
#endif
}

bool CImageLoader::LoadWebP(IOHANDLE File, const char *pFilename, CImageInfo &Image)
{
#if defined(CONF_WEBP)
	if(!File)
	{
		log_error("webp", "failed to open file for reading. filename='%s'", pFilename);
		return false;
	}

	const std::unique_ptr<void, decltype(&io_close)> OwnedFile(File, io_close);
	if(!DecodeWebPFile(File, io_length(File), pFilename, Image, {}))
	{
		log_error("webp", "failed to load image from file. filename='%s'", pFilename);
		return false;
	}

	return true;
#else
	(void)Image;

	if(!File)
	{
		log_error("webp", "failed to open file for reading. filename='%s'", pFilename);
		return false;
	}

	io_close(File);
	log_error("webp", "cannot load image from file. filename='%s', client was built without libwebp support", pFilename);
	return false;
#endif
}

bool CImageLoader::LoadPng(const void *pData, size_t Size, const char *pContextName, CImageInfo &Image, size_t MaxDecodedBytes)
{
	return LoadPngChecked(pData, Size, pContextName, Image, MaxDecodedBytes) == EPngLoadResult::SUCCESS;
}

CImageLoader::EPngLoadResult CImageLoader::LoadPngChecked(const void *pData, size_t Size, const char *pContextName, CImageInfo &Image, size_t MaxDecodedBytes, CPngReadAllocator *pAllocator)
{
	CByteBufferReader Reader(static_cast<const uint8_t *>(pData), Size);
	int PngliteIncompatible = 0;
	return LoadPngChecked(Reader, pContextName, Image, PngliteIncompatible, MaxDecodedBytes, pAllocator);
}

bool CImageLoader::LoadWebP(const void *pData, size_t Size, const char *pContextName, CImageInfo &Image, size_t MaxDecodedBytes)
{
#if defined(CONF_WEBP)
	return LoadWebPData(static_cast<const uint8_t *>(pData), Size, pContextName, Image, MaxDecodedBytes);
#else
	CByteBufferReader Reader(static_cast<const uint8_t *>(pData), Size);
	return LoadWebP(Reader, pContextName, Image, MaxDecodedBytes);
#endif
}
