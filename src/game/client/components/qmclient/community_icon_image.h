#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_COMMUNITY_ICON_IMAGE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_COMMUNITY_ICON_IMAGE_H

#include "community_icon_limits.h"

#include <base/detect.h>
#include <base/hash.h>
#include <base/io.h>

#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/http.h>
#include <engine/storage.h>

#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <utility>

namespace qm_community_icons
{
	// 只读取普通文件，限长检查和读取共用同一个句柄。
	class CBoundedFileReader
	{
		IStorage &m_Storage;
		std::size_t m_MaxBytes;
		bool m_TooLarge = false;

	public:
		explicit CBoundedFileReader(IStorage &Storage, std::size_t MaxBytes = MAX_FILE_BYTES) :
			m_Storage(Storage), m_MaxBytes(MaxBytes) {}
		bool TooLarge() const { return m_TooLarge; }
		bool ReadFile(const char *pPath, int StorageType, void **ppData, unsigned *pSize)
		{
			*ppData = nullptr;
			*pSize = 0;
			m_TooLarge = false;
			if(!pPath || !pPath[0] || StorageType < IStorage::TYPE_SAVE || StorageType >= m_Storage.NumPaths())
				return false;
			if(pPath[0] == '/' || pPath[0] == '\\' || std::strstr(pPath, "../") || std::strstr(pPath, "..\\")
#if defined(CONF_FAMILY_WINDOWS)
				|| pPath[1] == ':'
#endif
			)
				return false;

			// 图标任务已选定存储根。先检查拼接长度，避免打开被截断的路径。
			char aPath[IO_MAX_PATH_LENGTH + 1];
			m_Storage.GetCompletePath(StorageType, "", aPath, sizeof(aPath));
			const std::size_t RootLength = std::strlen(aPath);
			const std::size_t PathLength = std::strlen(pPath);
			if(RootLength >= IO_MAX_PATH_LENGTH || PathLength >= IO_MAX_PATH_LENGTH - RootLength)
				return false;
			std::memcpy(aPath + RootLength, pPath, PathLength + 1);

			struct SFile
			{
				IOHANDLE m_Handle;
				~SFile()
				{
					if(m_Handle)
						io_close(m_Handle);
				}
			} File{io_open_read_regular_checked(aPath, nullptr)};
			if(!File.m_Handle)
				return false;
			const int64_t Length = io_length(File.m_Handle);
			if(Length < 0)
				return false;
			if(static_cast<uint64_t>(Length) > m_MaxBytes || static_cast<uint64_t>(Length) > std::numeric_limits<unsigned>::max())
			{
				m_TooLarge = true;
				return false;
			}
			const unsigned Size = static_cast<unsigned>(Length);
			std::unique_ptr<uint8_t, decltype(&std::free)> pData(static_cast<uint8_t *>(std::malloc(Size ? Size : 1)), &std::free);
			if(!pData || io_read(File.m_Handle, pData.get(), Size) != Size)
				return false;
			uint8_t Extra;
			if(io_read(File.m_Handle, &Extra, 1) != 0 || io_error(File.m_Handle))
				return false;
			*ppData = pData.release();
			*pSize = Size;
			return true;
		}
	};

	enum class ELoadResult
	{
		LOADED,
		READ_FAILED,
		DECODE_FAILED,
		FORMAT_UNSUPPORTED,
		COPY_FAILED,
		PROCESSING_FAILED,
	};

	// 完整解码彩色和灰度图后才交接输出。
	inline ELoadResult PrepareImage(const void *pBytes, size_t Size, const char *pSource, CImageInfo &Original, CImageInfo &Grayscale, size_t MaxDecodedBytes) noexcept
	{
		struct SImage
		{
			CImageInfo m_Image;
			~SImage() { m_Image.Free(); }
		} Decoded, Grey;
		try
		{
			if(!pBytes || !CImageLoader::LoadPng(pBytes, Size, pSource, Decoded.m_Image, MaxDecodedBytes))
				return ELoadResult::DECODE_FAILED;
			if(Decoded.m_Image.m_Format != CImageInfo::FORMAT_RGBA)
				return ELoadResult::FORMAT_UNSUPPORTED;
			Grey.m_Image = Decoded.m_Image.DeepCopy();
			if(!Grey.m_Image.m_pData)
				return ELoadResult::COPY_FAILED;
			ConvertToGrayscale(Grey.m_Image);
			Original = std::move(Decoded.m_Image);
			Grayscale = std::move(Grey.m_Image);
			return ELoadResult::LOADED;
		}
		catch(...)
		{
			return ELoadResult::PROCESSING_FAILED;
		}
	}

	// 灰度转换有浮点截断，不能仅凭 RGB 各通道相等就认定结果相同。
	inline bool DiscardDuplicateGrayscale(const CImageInfo &Original, CImageInfo &Grayscale)
	{
		if(!Original.m_pData || &Original == &Grayscale || !Original.DataEquals(Grayscale))
			return false;
		Grayscale.Free();
		return true;
	}

	// 解码与摘要消费同一份文件快照。
	template<typename TStorage>
	ELoadResult LoadImage(TStorage &Storage, const char *pPath, int StorageType, CImageInfo &Original, CImageInfo &Grayscale, SHA256_DIGEST &Sha256, std::size_t MaxDecodedBytes = MAX_DECODED_RGBA_BYTES) noexcept
	{
		struct SFile
		{
			void *m_pData = nullptr;
			~SFile() { std::free(m_pData); }
		} File;
		try
		{
			unsigned Size = 0;
			if(!Storage.ReadFile(pPath, StorageType, &File.m_pData, &Size))
				return ELoadResult::READ_FAILED;
			const auto Result = PrepareImage(File.m_pData, Size, pPath, Original, Grayscale, MaxDecodedBytes);
			if(Result == ELoadResult::LOADED)
				Sha256 = sha256(File.m_pData, Size);
			return Result;
		}
		catch(...)
		{
			return ELoadResult::PROCESSING_FAILED;
		}
	}

	inline ELoadResult LoadResponseImage(const IHttpRequest &Response, CImageInfo &Original, CImageInfo &Grayscale, SHA256_DIGEST &Sha256) noexcept
	{
		if(Response.State() != EHttpState::DONE || Response.StatusCode() != 200)
			return ELoadResult::READ_FAILED;
		unsigned char *pBytes;
		size_t Size;
		Response.Result(&pBytes, &Size);
		const auto Result = PrepareImage(pBytes, Size, Response.Url(), Original, Grayscale, MAX_DECODED_RGBA_BYTES);
		if(Result == ELoadResult::LOADED)
			Sha256 = Response.ResultSha256();
		return Result;
	}
}

#endif
