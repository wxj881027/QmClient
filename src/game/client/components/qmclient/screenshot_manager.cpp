#include "screenshot_manager.h"

#include <base/fs_path.h>
#include <base/log.h>
#include <base/str.h>
#include <base/system.h>
#include <base/time.h>
#include <base/windows.h>

#include <engine/client/gpu_upload_limiter.h>
#include <engine/engine.h>
#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/shared/config.h>
#include <engine/shared/json.h>
#include <engine/shared/jsonwriter.h>

#include <game/client/QmUi/UiTokens.h>

#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <limits>
#include <new>
#include <utility>

#if defined(CONF_FAMILY_WINDOWS)
#include <windows.h>
#endif

// 水印编辑器拖拽时只改变图层参数；底图、字体、Logo 与文字印章都必须跨预览任务复用，
// 否则每次移动鼠标都要重新解码整张截图、读取 20 MB 字体并重建字形。
// 接口与存储布局见 screenshot_manager.h 的 CQmScreenshotWatermarkCache。
namespace
{
	struct SImageLifetime
	{
		CImageInfo m_Image;
		~SImageLifetime() { m_Image.Free(); }
	};

	void BlendImagePixel(CImageInfo &Image, int X, int Y, ColorRGBA Color)
	{
		if(X < 0 || Y < 0 || X >= (int)Image.m_Width || Y >= (int)Image.m_Height)
			return;
		const ColorRGBA Base = Image.PixelColor((size_t)X, (size_t)Y);
		const float Alpha = std::clamp(Color.a, 0.0f, 1.0f);
		const float OutAlpha = Alpha + Base.a * (1.0f - Alpha);
		if(OutAlpha > 0.0f)
			Image.SetPixelColor((size_t)X, (size_t)Y, ColorRGBA((Base.r * Base.a * (1.0f - Alpha) + Color.r * Alpha) / OutAlpha, (Base.g * Base.a * (1.0f - Alpha) + Color.g * Alpha) / OutAlpha, (Base.b * Base.a * (1.0f - Alpha) + Color.b * Alpha) / OutAlpha, OutAlpha));
	}

	// 水印导出需要把用户输入的 UTF-8 文字栅格化到图片中。
	// 编辑会话的字体字节由水印缓存持有，预览任务只创建轻量 FreeType 字面。
	struct SWatermarkFont
	{
		FT_Library m_Library = nullptr;
		FT_Face m_Face = nullptr;
		std::unique_ptr<unsigned char, decltype(&free)> m_pOwnedData{nullptr, free};
		std::shared_ptr<const std::vector<unsigned char>> m_pSharedData;

		~SWatermarkFont()
		{
			if(m_Face != nullptr)
				FT_Done_Face(m_Face);
			if(m_Library != nullptr)
				FT_Done_FreeType(m_Library);
		}

		bool Load(IStorage *pStorage, const std::vector<std::string> &vFontPaths, CQmScreenshotWatermarkCache *pCache = nullptr)
		{
			if(pStorage == nullptr || FT_Init_FreeType(&m_Library) != 0)
				return false;

			// 水印与当前随包中文资源保持一致；从集合中选择简体中文的字面，
			// 缺失或损坏时仍可用 DejaVu 导出拉丁文本。
			const std::vector<std::string> vPaths = vFontPaths.empty() ? std::vector<std::string>{"fonts/SourceHanSans.ttc", "fonts/DejaVuSans.ttf"} : vFontPaths;
			std::vector<std::shared_ptr<const std::vector<unsigned char>>> vCachedFonts;
			if(pCache != nullptr)
				vCachedFonts = pCache->FontData(pStorage, vPaths);
			for(size_t Index = 0; Index < vPaths.size(); ++Index)
			{
				const unsigned char *pBytes = nullptr;
				size_t BytesSize = 0;
				std::unique_ptr<unsigned char, decltype(&free)> OwnedBytes(nullptr, free);
				std::shared_ptr<const std::vector<unsigned char>> SharedBytes;
				if(pCache != nullptr)
				{
					if(Index >= vCachedFonts.size() || !vCachedFonts[Index] || vCachedFonts[Index]->empty())
						continue;
					SharedBytes = vCachedFonts[Index];
					pBytes = SharedBytes->data();
					BytesSize = SharedBytes->size();
				}
				else
				{
					const std::string &Path = vPaths[Index];
					IOHANDLE File = pStorage->OpenFile(Path.c_str(), IOFLAG_READ, IStorage::TYPE_ALL_OR_ABSOLUTE);
					if(File == nullptr)
						continue;
					void *pData = nullptr;
					unsigned DataSize = 0;
					const bool ReadOk = io_read_all(File, &pData, &DataSize);
					io_close(File);
					OwnedBytes.reset(static_cast<unsigned char *>(pData));
					if(!ReadOk || OwnedBytes == nullptr || DataSize == 0)
						continue;
					pBytes = OwnedBytes.get();
					BytesSize = DataSize;
				}
				if(BytesSize == 0 || (uint64_t)BytesSize > (uint64_t)std::numeric_limits<FT_Long>::max())
					continue;

				// FreeType 借用字体缓冲，字体面释放前始终由本对象持有，不再复制一份。
				m_pOwnedData = std::move(OwnedBytes);
				m_pSharedData = std::move(SharedBytes);
				if(FT_New_Memory_Face(m_Library, pBytes, static_cast<FT_Long>(BytesSize), 0, &m_Face) == 0)
				{
					// TTC 的默认字面是日文，不依赖当前集合中的简体字面序号。
					for(FT_Long FaceIndex = 1; FaceIndex < m_Face->num_faces; ++FaceIndex)
					{
						FT_Face Candidate = nullptr;
						if(FT_New_Memory_Face(m_Library, pBytes, static_cast<FT_Long>(BytesSize), FaceIndex, &Candidate) != 0)
							continue;
						if(Candidate->family_name != nullptr && str_comp(Candidate->family_name, "Source Han Sans SC") == 0)
						{
							FT_Done_Face(m_Face);
							m_Face = Candidate;
							break;
						}
						FT_Done_Face(Candidate);
					}
					return true;
				}
				m_pOwnedData.reset();
				m_pSharedData.reset();
			}

			return false;
		}

		bool SetPixelSize(int PixelSize)
		{
			return m_Face != nullptr && PixelSize > 0 && FT_Set_Pixel_Sizes(m_Face, 0, static_cast<FT_UInt>(PixelSize)) == 0;
		}

		bool LoadGlyph(int Codepoint)
		{
			if(m_Face == nullptr)
				return false;
			// FreeType 加载缺字字形也会成功，必须先检查 cmap 才能避免导出方框。
			if(FT_Get_Char_Index(m_Face, static_cast<FT_ULong>(Codepoint)) != 0 && FT_Load_Char(m_Face, static_cast<FT_ULong>(Codepoint), FT_LOAD_RENDER | FT_LOAD_NO_BITMAP) == 0)
				return true;
			if(Codepoint == '?')
				return false;
			return FT_Get_Char_Index(m_Face, static_cast<FT_ULong>('?')) != 0 && FT_Load_Char(m_Face, static_cast<FT_ULong>('?'), FT_LOAD_RENDER | FT_LOAD_NO_BITMAP) == 0;
		}

		int TextWidth(const std::string &Text) const
		{
			if(m_Face == nullptr)
				return 0;
			int Width = 0;
			const char *pCursor = Text.c_str();
			while(*pCursor != '\0')
			{
				const int Codepoint = str_utf8_decode(&pCursor);
				if(Codepoint <= 0)
					break;
				if(!const_cast<SWatermarkFont *>(this)->LoadGlyph(Codepoint))
					continue;
				Width += std::max(0, static_cast<int>(m_Face->glyph->advance.x >> 6));
			}
			return Width;
		}

		bool Draw(CImageInfo &Image, const std::string &Text, int X, int BaselineY, ColorRGBA Color)
		{
			if(m_Face == nullptr)
				return false;
			const int StartX = X;
			const char *pCursor = Text.c_str();
			while(*pCursor != '\0')
			{
				const int Codepoint = str_utf8_decode(&pCursor);
				if(Codepoint <= 0)
					break;
				if(!LoadGlyph(Codepoint))
					continue;

				const FT_Bitmap &Bitmap = m_Face->glyph->bitmap;
				const int Pitch = Bitmap.pitch;
				for(unsigned Row = 0; Row < Bitmap.rows; ++Row)
				{
					const unsigned SourceRow = Pitch >= 0 ? Row : Bitmap.rows - 1 - Row;
					const uint8_t *pSource = Bitmap.buffer + SourceRow * std::abs(Pitch);
					for(unsigned Column = 0; Column < Bitmap.width; ++Column)
					{
						const float Alpha = pSource[Column] / 255.0f;
						if(Alpha <= 0.0f)
							continue;
						BlendImagePixel(Image, X + m_Face->glyph->bitmap_left + static_cast<int>(Column), BaselineY - m_Face->glyph->bitmap_top + static_cast<int>(Row), ColorRGBA(Color.r, Color.g, Color.b, Color.a * Alpha));
					}
				}
				X += std::max(0, static_cast<int>(m_Face->glyph->advance.x >> 6));
			}
			return X >= StartX;
		}
	};

	// 找不到随包字体时保留轻量 5x7 回退字模，确保旧资源环境仍能导出时间和基础拉丁文本。
	static const uint8_t s_aDigits[10][7] = {
		{0x0e, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0e},
		{0x04, 0x0c, 0x04, 0x04, 0x04, 0x04, 0x0e},
		{0x0e, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1f},
		{0x1e, 0x01, 0x01, 0x0e, 0x01, 0x01, 0x1e},
		{0x02, 0x06, 0x0a, 0x12, 0x1f, 0x02, 0x02},
		{0x1f, 0x10, 0x10, 0x1e, 0x01, 0x01, 0x1e},
		{0x06, 0x08, 0x10, 0x1e, 0x11, 0x11, 0x0e},
		{0x1f, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},
		{0x0e, 0x11, 0x11, 0x0e, 0x11, 0x11, 0x0e},
		{0x0e, 0x11, 0x11, 0x0f, 0x01, 0x02, 0x0c},
	};

	static const uint8_t s_aLetters[26][7] = {
		{0x0e, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x11},
		{0x1e, 0x11, 0x11, 0x1e, 0x11, 0x11, 0x1e},
		{0x0e, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0e},
		{0x1e, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1e},
		{0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x1f},
		{0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x10},
		{0x0e, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0f},
		{0x11, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x11},
		{0x0e, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0e},
		{0x01, 0x01, 0x01, 0x01, 0x11, 0x11, 0x0e},
		{0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11},
		{0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1f},
		{0x11, 0x1b, 0x15, 0x15, 0x11, 0x11, 0x11},
		{0x11, 0x19, 0x19, 0x15, 0x13, 0x13, 0x11},
		{0x0e, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0e},
		{0x1e, 0x11, 0x11, 0x1e, 0x10, 0x10, 0x10},
		{0x0e, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0d},
		{0x1e, 0x11, 0x11, 0x1e, 0x14, 0x12, 0x11},
		{0x0f, 0x10, 0x10, 0x0e, 0x01, 0x01, 0x1e},
		{0x1f, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04},
		{0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0e},
		{0x11, 0x11, 0x11, 0x11, 0x11, 0x0a, 0x04},
		{0x11, 0x11, 0x11, 0x15, 0x15, 0x1b, 0x11},
		{0x11, 0x11, 0x0a, 0x04, 0x0a, 0x11, 0x11},
		{0x11, 0x11, 0x0a, 0x04, 0x04, 0x04, 0x04},
		{0x1f, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1f},
	};

	static const uint8_t s_aPunctuation[7][7] = {
		{0x00, 0x04, 0x04, 0x00, 0x04, 0x04, 0x00}, // :
		{0x00, 0x00, 0x00, 0x1f, 0x00, 0x00, 0x00}, // -
		{0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0x06}, // .
		{0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x00}, // /
		{0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, // space
		{0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}, // |
		{0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1f}, // _
	};

	std::string ResolveScreenshotTargetPath(IStorage &Storage, const char *pPath)
	{
		if(pPath == nullptr || pPath[0] == '\0' || str_length(pPath) >= IO_MAX_PATH_LENGTH)
			return {};
		// 先解析完整路径，再检查存储前缀与文件名的总长度。
		char aPath[IO_MAX_PATH_LENGTH * 2] = {};
		Storage.GetCompletePath(IStorage::TYPE_SAVE_OR_ABSOLUTE, pPath, aPath, sizeof(aPath));
		if(str_length(aPath) >= IO_MAX_PATH_LENGTH)
			return {};
		return aPath;
	}

	const uint8_t *Glyph(char Character)
	{
		if(Character >= '0' && Character <= '9')
			return s_aDigits[Character - '0'];
		if(Character >= 'A' && Character <= 'Z')
			return s_aLetters[Character - 'A'];
		switch(Character)
		{
		case ':': return s_aPunctuation[0];
		case '-': return s_aPunctuation[1];
		case '.': return s_aPunctuation[2];
		case '/': return s_aPunctuation[3];
		case ' ': return s_aPunctuation[4];
		case '|': return s_aPunctuation[5];
		case '_': return s_aPunctuation[6];
		default: return s_aPunctuation[4];
		}
	}
}

std::shared_ptr<const CImageInfo> CQmScreenshotWatermarkCache::PreviewBase(IStorage *pStorage, const std::string &SourcePath, int StorageType, int MaxEdge, bool *pCreated)
{
	if(pCreated != nullptr)
		*pCreated = false;
	if(pStorage == nullptr || SourcePath.empty() || MaxEdge <= 0)
		return nullptr;
	{
		const std::lock_guard<std::mutex> Lock(m_Mutex);
		if(m_pBaseImage && m_BasePath == SourcePath && m_BaseStorageType == StorageType && m_BaseMaxEdge == MaxEdge)
			return m_pBaseImage;
	}

	auto pImage = MakeSharedImage();
	if(!CQmScreenshotImageJob::LoadImageFromDisk(pStorage, SourcePath, StorageType, MaxEdge, *pImage, QM_SCREENSHOT_IMAGE_LARGE_DECODED_BYTES))
		return nullptr;
	if(pImage->m_Format != CImageInfo::FORMAT_RGBA)
		ConvertToRgba(*pImage);
	if(pImage->m_pData == nullptr || pImage->m_Format != CImageInfo::FORMAT_RGBA)
		return nullptr;

	std::shared_ptr<const CImageInfo> pResult = pImage;
	{
		const std::lock_guard<std::mutex> Lock(m_Mutex);
		m_BasePath = SourcePath;
		m_BaseStorageType = StorageType;
		m_BaseMaxEdge = MaxEdge;
		m_pBaseImage = pResult;
	}
	if(pCreated != nullptr)
		*pCreated = true;
	return pResult;
}

std::shared_ptr<const CImageInfo> CQmScreenshotWatermarkCache::CachedPreviewBase() const
{
	const std::lock_guard<std::mutex> Lock(m_Mutex);
	return m_pBaseImage;
}

std::shared_ptr<const CImageInfo> CQmScreenshotWatermarkCache::CachedLogoImage(const std::string &Path, int MaxEdge) const
{
	const std::lock_guard<std::mutex> Lock(m_Mutex);
	if(m_pLogoImage && m_LogoPath == Path && m_LogoMaxEdge == MaxEdge)
		return m_pLogoImage;
	return nullptr;
}

std::vector<std::shared_ptr<const std::vector<unsigned char>>> CQmScreenshotWatermarkCache::FontData(IStorage *pStorage, const std::vector<std::string> &vPaths)
{
	if(pStorage == nullptr)
		return {};
	{
		const std::lock_guard<std::mutex> Lock(m_Mutex);
		if(m_FontsLoaded && m_vFontPaths == vPaths)
			return m_vFontData;
	}

	std::vector<std::shared_ptr<const std::vector<unsigned char>>> vData(vPaths.size());
	for(size_t Index = 0; Index < vPaths.size(); ++Index)
	{
		IOHANDLE File = pStorage->OpenFile(vPaths[Index].c_str(), IOFLAG_READ, IStorage::TYPE_ALL_OR_ABSOLUTE);
		if(File == nullptr)
			continue;
		void *pData = nullptr;
		unsigned DataSize = 0;
		const bool ReadOk = io_read_all(File, &pData, &DataSize);
		io_close(File);
		std::unique_ptr<unsigned char, decltype(&free)> Data(static_cast<unsigned char *>(pData), free);
		if(!ReadOk || Data == nullptr || DataSize == 0)
			continue;
		try
		{
			vData[Index] = std::make_shared<std::vector<unsigned char>>(Data.get(), Data.get() + DataSize);
		}
		catch(const std::bad_alloc &)
		{
			continue;
		}
	}

	const std::lock_guard<std::mutex> Lock(m_Mutex);
	if(m_FontsLoaded && m_vFontPaths == vPaths)
		return m_vFontData;
	m_vFontPaths = vPaths;
	m_vFontData = std::move(vData);
	m_FontsLoaded = true;
	return m_vFontData;
}

std::shared_ptr<const CImageInfo> CQmScreenshotWatermarkCache::LogoImage(IStorage *pStorage, const std::string &Path, int MaxEdge)
{
	if(pStorage == nullptr || Path.empty() || MaxEdge <= 0)
		return nullptr;
	{
		const std::lock_guard<std::mutex> Lock(m_Mutex);
		if(m_pLogoImage && m_LogoPath == Path && m_LogoMaxEdge == MaxEdge)
			return m_pLogoImage;
	}

	auto pImage = MakeSharedImage();
	if(!CQmScreenshotImageJob::LoadImageFromDisk(pStorage, Path, IStorage::TYPE_ALL_OR_ABSOLUTE, MaxEdge, *pImage, QM_SCREENSHOT_IMAGE_MAX_DECODED_BYTES))
		return nullptr;
	if(pImage->m_Format != CImageInfo::FORMAT_RGBA)
		ConvertToRgba(*pImage);
	if(pImage->m_pData == nullptr || pImage->m_Format != CImageInfo::FORMAT_RGBA)
		return nullptr;

	std::shared_ptr<const CImageInfo> pResult = pImage;
	{
		const std::lock_guard<std::mutex> Lock(m_Mutex);
		m_LogoPath = Path;
		m_LogoMaxEdge = MaxEdge;
		m_pLogoImage = pResult;
	}
	return pResult;
}

std::shared_ptr<const CImageInfo> CQmScreenshotWatermarkCache::TextStamp(const std::string &Text, int ImageWidth, int LayerSize) const
{
	const std::lock_guard<std::mutex> Lock(m_Mutex);
	if(m_pTextStamp && m_TextStampText == Text && m_TextStampImageWidth == ImageWidth && m_TextStampLayerSize == LayerSize)
		return m_pTextStamp;
	return nullptr;
}

void CQmScreenshotWatermarkCache::CacheTextStamp(const std::string &Text, int ImageWidth, int LayerSize, std::shared_ptr<const CImageInfo> pStamp)
{
	const std::lock_guard<std::mutex> Lock(m_Mutex);
	m_TextStampText = Text;
	m_TextStampImageWidth = ImageWidth;
	m_TextStampLayerSize = LayerSize;
	m_pTextStamp = std::move(pStamp);
}

std::shared_ptr<CQmScreenshotWatermarkCache> CQmScreenshotManager::CreateWatermarkPreviewCache()
{
	try
	{
		return std::make_shared<CQmScreenshotWatermarkCache>();
	}
	catch(const std::bad_alloc &)
	{
		return nullptr;
	}
}

void CQmScreenshotManager::Refresh(IStorage *pStorage, const char *pFolder, int StorageType)
{
	m_vEntries.clear();
	m_CaptureMetadata.clear();
	if(pStorage == nullptr || pFolder == nullptr || pFolder[0] == '\0')
		return;
	SScanContext Context{&m_vEntries, pFolder};
	pStorage->ListDirectoryInfo(StorageType, pFolder, ScanCallback, &Context);
	std::sort(m_vEntries.begin(), m_vEntries.end(), [](const SEntry &Left, const SEntry &Right) {
		if(Left.m_Modified != Right.m_Modified)
			return Left.m_Modified > Right.m_Modified;
		return Left.m_RelativePath < Right.m_RelativePath;
	});
}

std::string CQmScreenshotManager::ThumbnailKey(const char *pPath, int StorageType)
{
	return std::to_string(StorageType) + ":" + (pPath != nullptr ? pPath : "");
}

const CQmScreenshotManager::SThumbnail *CQmScreenshotManager::LoadThumbnail(const char *pPath, int StorageType)
{
	if(m_ThumbnailClearPending || pPath == nullptr || pPath[0] == '\0')
		return nullptr;

	try
	{
		const std::string Key = ThumbnailKey(pPath, StorageType);
		auto It = m_vThumbnails.find(Key);
		if(It == m_vThumbnails.end())
		{
			SThumbnailEntry Entry;
			Entry.m_Path = pPath;
			Entry.m_StorageType = StorageType;
			Entry.m_Thumbnail.m_Loading = true;
			Entry.m_LastUsedFrame = m_ThumbnailFrame;
			It = m_vThumbnails.emplace(Key, std::move(Entry)).first;
		}

		SThumbnailEntry &Entry = It->second;
		QmTryQueueScreenshotThumbnailRequest(m_vThumbnailRequests, Entry.m_Requested, Key);
		Entry.m_LastUsedFrame = m_ThumbnailFrame;
		if(Entry.m_pJob != nullptr && !Entry.m_Thumbnail.m_Loading)
			return nullptr;
		return &Entry.m_Thumbnail;
	}
	catch(const std::bad_alloc &)
	{
		return nullptr;
	}
}

void CQmScreenshotManager::PumpThumbnails(IGraphics *pGraphics, IStorage *pStorage, IEngine *pEngine, CGpuUploadLimiter *pLimiter)
{
	try
	{
		if(m_ThumbnailClearPending)
			ClearThumbnails(pGraphics);
		if(!m_ThumbnailClearPending)
			PumpThumbnailWork(pGraphics, pStorage, pEngine, pLimiter);
	}
	catch(const std::bad_alloc &)
	{
		// 保留尚未交付的图像与纹理；已完成的上传或卸载不回滚，下帧继续处理。
	}
	for(const std::string &Key : m_vThumbnailRequests)
	{
		const auto It = m_vThumbnails.find(Key);
		if(It != m_vThumbnails.end())
			It->second.m_Requested = false;
	}
	m_vThumbnailRequests.clear();
	++m_ThumbnailFrame;
}

void CQmScreenshotManager::PumpThumbnailWork(IGraphics *pGraphics, IStorage *pStorage, IEngine *pEngine, CGpuUploadLimiter *pLimiter)
{
	// 请求表记录的是「本帧可见」的条目：先回收上一帧的结果，再按需补足后台任务。
	if(pGraphics != nullptr)
	{
		int UploadsLeft = QM_SCREENSHOT_THUMBNAIL_MAX_UPLOADS_PER_FRAME;
		for(auto &[Key, Entry] : m_vThumbnails)
		{
			(void)Key;
			if(!Entry.m_Thumbnail.m_Loading || Entry.m_pJob == nullptr || !Entry.m_pJob->Finished())
				continue;
			if(Entry.m_pJob->NeedsLargerBudget())
			{
				// 常规预算装不下的超采样静帧：保持加载中，下一轮按大预算独占槽位重试。
				Entry.m_LargeBudget = true;
				Entry.m_pJob.reset();
				continue;
			}
			if(Entry.m_pJob->State() != IJob::STATE_DONE)
			{
				Entry.m_Thumbnail.m_LoadFailed = true;
				Entry.m_Thumbnail.m_Loading = false;
				Entry.m_pJob.reset();
				continue;
			}

			CImageInfo *pImage = Entry.m_pJob->Image();
			if(pImage != nullptr && pImage->m_Width > 0 && pImage->m_Height > 0)
			{
				if(UploadsLeft <= 0 || (pLimiter != nullptr && !pLimiter->CanUpload()))
					continue;

				const int Width = (int)pImage->m_Width;
				const int Height = (int)pImage->m_Height;
				const auto Texture = pGraphics->LoadTextureRawMove(*pImage, 0, Entry.m_Path.c_str());
				Entry.m_Thumbnail.m_Width = Width;
				Entry.m_Thumbnail.m_Height = Height;
				Entry.m_Thumbnail.m_Texture = Texture;
				Entry.m_Thumbnail.m_AppearStart = 0;
				Entry.m_Thumbnail.m_LoadFailed = !Entry.m_Thumbnail.m_Texture.IsValid();
				if(pLimiter != nullptr)
					pLimiter->OnUploaded();
				--UploadsLeft;
			}
			else
			{
				Entry.m_Thumbnail.m_LoadFailed = true;
			}
			Entry.m_Thumbnail.m_Loading = false;
			Entry.m_pJob.reset();
		}
	}

	int OutstandingUnits = 0;
	for(auto &[Key, Entry] : m_vThumbnails)
	{
		(void)Key;
		if(Entry.m_pJob == nullptr)
			continue;
		// 刷新前的结果只释放名额，不能发布到刷新后的列表。
		if(!Entry.m_Thumbnail.m_Loading && Entry.m_pJob->Finished())
		{
			Entry.m_pJob.reset();
			Entry.m_Thumbnail.m_Loading = true;
			continue;
		}
		// 在途解码和等待上传的结果都占名额；大预算任务独占全部槽位。
		OutstandingUnits += QmScreenshotImageJobSlotCost(Entry.m_LargeBudget, QM_SCREENSHOT_THUMBNAIL_MAX_CONCURRENT_JOBS);
	}

	int PendingRequests = 0;
	bool PendingLarge = false;
	for(const std::string &Key : m_vThumbnailRequests)
	{
		const auto It = m_vThumbnails.find(Key);
		if(It == m_vThumbnails.end() || It->second.m_pJob != nullptr || !It->second.m_Thumbnail.m_Loading)
			continue;
		++PendingRequests;
		PendingLarge |= It->second.m_LargeBudget;
	}

	if(pEngine != nullptr && pStorage != nullptr)
	{
		int JobsToStart = QmScreenshotImageAdmissionBudget(OutstandingUnits, PendingRequests, PendingLarge, QM_SCREENSHOT_THUMBNAIL_MAX_CONCURRENT_JOBS);
		for(const std::string &Key : m_vThumbnailRequests)
		{
			if(JobsToStart <= 0)
				break;
			const auto It = m_vThumbnails.find(Key);
			if(It == m_vThumbnails.end())
				continue;

			SThumbnailEntry &Entry = It->second;
			// 大图等待时只启动大图任务；普通任务只在不等待大图时启动。
			if(Entry.m_pJob != nullptr || !Entry.m_Thumbnail.m_Loading || Entry.m_LargeBudget != PendingLarge)
				continue;

			try
			{
				const size_t MaxDecodedBytes = Entry.m_LargeBudget ? QM_SCREENSHOT_IMAGE_LARGE_DECODED_BYTES : QM_SCREENSHOT_IMAGE_MAX_DECODED_BYTES;
				auto pJob = std::make_shared<CQmScreenshotImageJob>(pStorage, Entry.m_Path, Entry.m_StorageType, QM_SCREENSHOT_THUMBNAIL_MAX_EDGE, MaxDecodedBytes);
				if(!pEngine->TryAddJob(pJob))
					continue;
				Entry.m_pJob = std::move(pJob);
				--JobsToStart;
			}
			catch(const std::bad_alloc &)
			{
				// 未接收的条目保持待处理，帧末清理请求标记后可重新尝试。
				break;
			}
		}
	}

	// 常驻纹理按最久未使用淘汰；本帧可见和仍在加载的条目保留，避免滚动时反复重解码。
	if(pGraphics != nullptr)
	{
		int ResidentEntries = 0;
		for(const auto &[Key, Entry] : m_vThumbnails)
		{
			(void)Key;
			if(Entry.m_pJob == nullptr)
				++ResidentEntries;
		}

		const int EvictionsNeeded = QmScreenshotImageEvictionCount(ResidentEntries, QM_SCREENSHOT_THUMBNAIL_MAX_RESIDENT);
		if(EvictionsNeeded > 0)
		{
			std::vector<std::string> vEvictable;
			vEvictable.reserve(m_vThumbnails.size());
			// 入队分配失败时也保留本帧可见项，不能把“未排队”当成“不可见”。
			for(const auto &[Key, Entry] : m_vThumbnails)
				if(Entry.m_pJob == nullptr && Entry.m_LastUsedFrame != m_ThumbnailFrame)
					vEvictable.push_back(Key);
			std::sort(vEvictable.begin(), vEvictable.end(), [this](const std::string &Left, const std::string &Right) {
				return m_vThumbnails.at(Left).m_LastUsedFrame < m_vThumbnails.at(Right).m_LastUsedFrame;
			});

			const int EvictCount = std::min(EvictionsNeeded, (int)vEvictable.size());
			for(int Index = 0; Index < EvictCount; ++Index)
			{
				const auto It = m_vThumbnails.find(vEvictable[Index]);
				if(It == m_vThumbnails.end())
					continue;
				if(It->second.m_Thumbnail.m_Texture.IsValid())
					pGraphics->UnloadTexture(&It->second.m_Thumbnail.m_Texture);
				m_vThumbnails.erase(It);
			}
		}
	}
}

void CQmScreenshotManager::ClearThumbnails(IGraphics *pGraphics)
{
	m_ThumbnailClearPending = true;
	m_vThumbnailRequests.clear();
	bool TextureReleasePending = false;
	for(auto It = m_vThumbnails.begin(); It != m_vThumbnails.end();)
	{
		SThumbnailEntry &Entry = It->second;
		if(Entry.m_Thumbnail.m_Texture.IsValid())
		{
			if(pGraphics == nullptr)
			{
				TextureReleasePending = true;
				++It;
				continue;
			}
			try
			{
				pGraphics->UnloadTexture(&Entry.m_Thumbnail.m_Texture);
			}
			catch(const std::bad_alloc &)
			{
				// 保留尚未交付的句柄，并继续释放其它条目；成功的卸载不重复提交。
				TextureReleasePending = true;
				++It;
				continue;
			}
		}
		if(Entry.m_pJob != nullptr && !Entry.m_pJob->Finished())
		{
			// 清空显示状态，任务结束前继续计入解码上限。
			Entry.m_Thumbnail = {};
			Entry.m_Requested = false;
			++It;
			continue;
		}
		It = m_vThumbnails.erase(It);
	}
	m_ThumbnailClearPending = TextureReleasePending;
}

int CQmScreenshotManager::ScanCallback(const CFsFileInfo *pInfo, int IsDir, int StorageType, void *pUser)
{
	(void)StorageType;
	if(pInfo == nullptr || IsDir || pUser == nullptr ||
		(str_endswith_nocase(pInfo->m_pName, ".png") == nullptr && str_endswith_nocase(pInfo->m_pName, ".webp") == nullptr))
		return 0;
	SScanContext *pContext = static_cast<SScanContext *>(pUser);
	SEntry Entry;
	Entry.m_RelativePath = pContext->m_Folder + "/" + pInfo->m_pName;
	if(Entry.m_RelativePath.size() >= IO_MAX_PATH_LENGTH)
		return 0;
	Entry.m_Modified = pInfo->m_TimeModified;
	Entry.m_StorageType = StorageType;
	pContext->m_pEntries->push_back(std::move(Entry));
	return 0;
}

bool CQmScreenshotManager::LoadScreenshotImage(IStorage *pStorage, const char *pPath, int StorageType, CImageInfo &Image)
{
	return pPath != nullptr && CQmScreenshotImageJob::LoadImageFromDisk(pStorage, pPath, StorageType, 0, Image);
}

bool CQmScreenshotManager::EnsureRgba(CImageInfo &Image)
{
	if(Image.m_Format == CImageInfo::FORMAT_RGBA)
		return true;
	if(Image.m_Format != CImageInfo::FORMAT_RGB || Image.m_Width == 0 || Image.m_Height == 0)
		return false;

	CImageInfo Rgba;
	Rgba.m_Width = Image.m_Width;
	Rgba.m_Height = Image.m_Height;
	Rgba.m_Format = CImageInfo::FORMAT_RGBA;
	size_t RgbaDataSize = 0;
	if(!Rgba.DataSize(RgbaDataSize))
		return false;
	Rgba.m_pData = static_cast<uint8_t *>(std::malloc(RgbaDataSize));
	if(Rgba.m_pData == nullptr)
		return false;
	for(size_t Y = 0; Y < Image.m_Height; ++Y)
		for(size_t X = 0; X < Image.m_Width; ++X)
			Rgba.SetPixelColor(X, Y, Image.PixelColor(X, Y));
	Image.Free();
	Image = std::move(Rgba);
	return true;
}

void CQmScreenshotManager::BlendPixel(CImageInfo &Image, int X, int Y, ColorRGBA Color)
{
	if(X < 0 || Y < 0 || X >= (int)Image.m_Width || Y >= (int)Image.m_Height)
		return;
	const ColorRGBA Base = Image.PixelColor((size_t)X, (size_t)Y);
	const float Alpha = std::clamp(Color.a, 0.0f, 1.0f);
	const float OutAlpha = Alpha + Base.a * (1.0f - Alpha);
	if(OutAlpha > 0.0f)
		Image.SetPixelColor((size_t)X, (size_t)Y, ColorRGBA((Base.r * Base.a * (1.0f - Alpha) + Color.r * Alpha) / OutAlpha, (Base.g * Base.a * (1.0f - Alpha) + Color.g * Alpha) / OutAlpha, (Base.b * Base.a * (1.0f - Alpha) + Color.b * Alpha) / OutAlpha, OutAlpha));
}

int CQmScreenshotManager::TextWidth(const std::string &Text, int Scale)
{
	return (int)Text.size() * 6 * Scale;
}

void CQmScreenshotManager::DrawBitmapText(CImageInfo &Image, const std::string &Text, int X, int Y, int Scale, ColorRGBA Color)
{
	for(char RawCharacter : Text)
	{
		const char Character = (char)std::toupper((unsigned char)RawCharacter);
		const uint8_t *pGlyph = Glyph(Character);
		for(int Row = 0; Row < 7; ++Row)
			for(int Column = 0; Column < 5; ++Column)
				if(pGlyph[Row] & (1 << (4 - Column)))
					for(int Dy = 0; Dy < Scale; ++Dy)
						for(int Dx = 0; Dx < Scale; ++Dx)
							BlendPixel(Image, X + Column * Scale + Dx, Y + Row * Scale + Dy, Color);
		X += 6 * Scale;
	}
}

CQmScreenshotManager::SWatermarkOptions CQmScreenshotManager::CurrentWatermarkOptions()
{
	SWatermarkOptions Options;
	Options.m_ShowTimestamp = g_Config.m_QmScreenshotWatermarkTimestamp != 0;
	Options.m_ShowMapName = g_Config.m_QmScreenshotWatermarkMap != 0;
	Options.m_CustomText = g_Config.m_QmScreenshotWatermarkText;
	Options.m_Position = static_cast<EWatermarkPosition>(std::clamp(g_Config.m_QmScreenshotWatermarkPosition, 0, 3));
	return Options;
}

IGraphics::FScreenshotProcessor CQmScreenshotManager::CaptureProcessor(IStorage *pStorage, bool Watermark, const SWatermarkOptions &Options, const char *pMapName, time_t Timestamp)
{
	char aTimestamp[64];
	str_timestamp_ex(Timestamp, aTimestamp, sizeof(aTimestamp), FORMAT_SPACE);
	const std::string MapName = pMapName != nullptr ? pMapName : "";
	CJsonStringWriter Writer;
	Writer.BeginObject();
	Writer.WriteAttribute("qm_screenshot");
	Writer.WriteIntValue(1);
	Writer.WriteAttribute("timestamp");
	Writer.WriteStrValue(aTimestamp);
	Writer.WriteAttribute("map");
	Writer.WriteStrValue(MapName.c_str());
	Writer.EndObject();
	return [pStorage, Watermark, Options, MapName, TimestampText = std::string(aTimestamp), Metadata = Writer.GetOutputString()](CImageInfo &Image, std::string &Comment) {
		Comment = Metadata;
		if(!Watermark)
			return true;
		const std::string Text = ComposeWatermarkText(Options.m_ShowTimestamp ? TimestampText.c_str() : nullptr, Options.m_ShowMapName ? MapName.c_str() : nullptr, Options.m_CustomText);
		return DrawWatermark(pStorage, Image, Text, Options.m_Position);
	};
}

bool CQmScreenshotManager::ReadCaptureMetadataRaw(IStorage *pStorage, const char *pPath, int StorageType, SCaptureMetadata &Metadata)
{
	if(pStorage == nullptr || pPath == nullptr || str_endswith_nocase(pPath, ".png") == nullptr)
		return false;
	std::string Comment;
	if(!CImageLoader::ReadPngComment(pStorage->OpenFile(pPath, IOFLAG_READ, StorageType), pPath, Comment) || Comment.empty())
		return false;
	std::unique_ptr<json_value, decltype(&json_value_free)> Json(JsonParse(Comment.c_str(), Comment.size()), json_value_free);
	if(!Json || Json->type != json_object)
		return false;
	const json_value *pVersion = json_object_get(Json.get(), "qm_screenshot");
	const json_value *pTimestamp = json_object_get(Json.get(), "timestamp");
	const json_value *pMap = json_object_get(Json.get(), "map");
	if(pVersion->type != json_integer || pVersion->u.integer != 1 || pTimestamp->type != json_string || pMap->type != json_string ||
		pTimestamp->u.string.length == 0 || pTimestamp->u.string.length > 64 || pMap->u.string.length > 128 ||
		pTimestamp->u.string.length != static_cast<size_t>(str_length(pTimestamp->u.string.ptr)) || pMap->u.string.length != static_cast<size_t>(str_length(pMap->u.string.ptr)) ||
		!str_utf8_check(pTimestamp->u.string.ptr) || !str_utf8_check(pMap->u.string.ptr))
		return false;
	Metadata.m_Timestamp = pTimestamp->u.string.ptr;
	Metadata.m_MapName = pMap->u.string.ptr;
	Metadata.m_Comment = std::move(Comment);
	return true;
}

const CQmScreenshotManager::SCaptureMetadata &CQmScreenshotManager::CaptureMetadata(IStorage *pStorage, const char *pPath, int StorageType) const
{
	const std::string Key = ThumbnailKey(pPath, StorageType);
	auto [It, Inserted] = m_CaptureMetadata.try_emplace(Key);
	if(!Inserted || pStorage == nullptr || pPath == nullptr || str_endswith_nocase(pPath, ".png") == nullptr)
		return It->second;
	SCaptureMetadata Parsed;
	if(ReadCaptureMetadataRaw(pStorage, pPath, StorageType, Parsed))
		It->second = std::move(Parsed);
	return It->second;
}

std::string CQmScreenshotManager::BuildWatermarkTextFromMetadata(IStorage *pStorage, const char *pSourcePath, int SourceStorageType, const SWatermarkOptions &Options, const SCaptureMetadata &Metadata)
{
	std::string Timestamp;
	if(Options.m_ShowTimestamp)
	{
		Timestamp = Metadata.m_Timestamp;
		if(Timestamp.empty())
		{
			char aTimestamp[64];
			time_t Created = 0;
			time_t Modified = 0;
			if(pStorage != nullptr && pSourcePath != nullptr && pSourcePath[0] != '\0' && pStorage->RetrieveTimes(pSourcePath, SourceStorageType, &Created, &Modified) && Modified > 0)
			{
				str_timestamp_ex(Modified, aTimestamp, sizeof(aTimestamp), FORMAT_SPACE);
				Timestamp = aTimestamp;
			}
		}
	}
	// 旧图没有拍摄地图信息，保持空白，不能拿当前服务器的地图填补。
	return ComposeWatermarkText(Options.m_ShowTimestamp ? Timestamp.c_str() : nullptr, Options.m_ShowMapName ? Metadata.m_MapName.c_str() : nullptr, Options.m_CustomText);
}

std::string CQmScreenshotManager::BuildWatermarkText(IStorage *pStorage, const char *pSourcePath, int SourceStorageType, const SWatermarkOptions &Options) const
{
	const SCaptureMetadata &Metadata = CaptureMetadata(pStorage, pSourcePath, SourceStorageType);
	return BuildWatermarkTextFromMetadata(pStorage, pSourcePath, SourceStorageType, Options, Metadata);
}

bool CQmScreenshotManager::DrawWatermark(IStorage *pStorage, CImageInfo &Image, const std::string &Text, EWatermarkPosition Position, const std::vector<std::string> &vFontPaths)
{
	if(Image.m_pData == nullptr || Image.m_Width == 0 || Image.m_Height == 0 || !EnsureRgba(Image))
		return false;
	if(!Text.empty())
	{
		const int Scale = std::clamp((int)Image.m_Width / 640, 1, 4);
		const int FontSize = std::clamp((int)Image.m_Width / 50, 14, 32);
		SWatermarkFont Font;
		const bool UseFont = Font.Load(pStorage, vFontPaths) && Font.SetPixelSize(FontSize);
		const int Margin = UseFont ? std::max(8, FontSize / 2) : 12 * Scale;
		const int TextW = UseFont ? Font.TextWidth(Text) : TextWidth(Text, Scale);
		const int TextH = UseFont ? FontSize : 7 * Scale;
		const int BandH = std::min((int)Image.m_Height, TextH + 2 * Margin);
		const bool Top = Position == EWatermarkPosition::TOP_LEFT || Position == EWatermarkPosition::TOP_RIGHT;
		const bool Right = Position == EWatermarkPosition::BOTTOM_RIGHT || Position == EWatermarkPosition::TOP_RIGHT;
		const int BandY = Top ? 0 : (int)Image.m_Height - BandH;
		for(int Y = BandY; Y < BandY + BandH; ++Y)
			for(int X = 0; X < (int)Image.m_Width; ++X)
				BlendPixel(Image, X, Y, ui_token::color::NEUTRAL_BLACK.WithAlpha(0.62f));
		const int TextX = Right ? (int)Image.m_Width - TextW - Margin : Margin;
		if(UseFont)
			Font.Draw(Image, Text, std::max(Margin, TextX), BandY + Margin + FontSize, ui_token::color::NEUTRAL_WHITE);
		else
			DrawBitmapText(Image, Text, std::max(Margin, TextX), BandY + Margin, Scale, ui_token::color::NEUTRAL_WHITE);
	}
	return true;
}

bool CQmScreenshotManager::PrepareEditorWatermark(IStorage *pStorage, int ImageWidth, int ImageHeight, const std::string &Text, const SWatermarkOptions &Options, const std::vector<std::string> &vFontPaths, std::array<SQmWatermarkBounds, 2> *pBounds, CQmScreenshotWatermarkCache *pCache, std::shared_ptr<const CImageInfo> *ppTextStamp, std::shared_ptr<const CImageInfo> *ppLogoStamp)
{
	if(pStorage == nullptr || ImageWidth <= 0 || ImageHeight <= 0)
		return false;
	if(pBounds)
		*pBounds = {};
	if(ppTextStamp)
		ppTextStamp->reset();
	if(ppLogoStamp)
		ppLogoStamp->reset();
	if(!Text.empty())
	{
		// 拖拽只改图层坐标时复用已栅格化的文字印章，避免每次预览重新解析字体并绘制字形。
		std::shared_ptr<const CImageInfo> pStamp;
		if(pCache != nullptr)
			pStamp = pCache->TextStamp(Text, ImageWidth, Options.m_TextLayer.m_Size);
		if(!pStamp)
		{
			SWatermarkFont Font;
			if(!Font.Load(pStorage, vFontPaths, pCache))
				return false;
			const int FontSize = std::clamp((int)std::lround(ImageWidth * std::clamp(Options.m_TextLayer.m_Size, 3, 70) / 100.0f * 0.08f), 6, 512);
			if(!Font.SetPixelSize(FontSize))
				return false;
			// 先按足够容纳上伸/下伸的临时画布栅格化，随后只保留实际字形和阴影像素。
			SImageLifetime RawLifetime;
			CImageInfo &Raw = RawLifetime.m_Image;
			const int Pad = std::max(2, FontSize / 4);
			Raw.m_Width = std::clamp(Font.TextWidth(Text) + 2 * Pad, 1, 16384);
			Raw.m_Height = FontSize * 2 + 2 * Pad;
			Raw.m_Format = CImageInfo::FORMAT_RGBA;
			Raw.m_pData = static_cast<uint8_t *>(std::calloc(Raw.DataSize(), 1));
			if(!Raw.m_pData)
				return false;
			// 阴影随文字图层变换，不绘制原先贯穿图片的黑色条带。
			Font.Draw(Raw, Text, Pad + 1, Pad + FontSize + 1, ui_token::color::NEUTRAL_BLACK.WithAlpha(0.75f));
			Font.Draw(Raw, Text, Pad, Pad + FontSize, ui_token::color::NEUTRAL_WHITE);

			int MinX = (int)Raw.m_Width, MinY = (int)Raw.m_Height, MaxX = -1, MaxY = -1;
			for(int Y = 0; Y < (int)Raw.m_Height; ++Y)
			{
				const uint8_t *pRow = Raw.m_pData + (size_t)Y * Raw.m_Width * 4;
				for(int X = 0; X < (int)Raw.m_Width; ++X)
				{
					if(pRow[(size_t)X * 4 + 3] == 0)
						continue;
					MinX = std::min(MinX, X);
					MaxX = std::max(MaxX, X);
					MinY = std::min(MinY, Y);
					MaxY = std::max(MaxY, Y);
				}
			}
			if(MaxX < MinX || MaxY < MinY)
			{
				MinX = MaxX = (int)Raw.m_Width / 2;
				MinY = MaxY = (int)Raw.m_Height / 2;
			}
			// 只保留实际字形和阴影像素，不留整行透明空白；需要留白时由图层 Padding 控制。
			const int CropLeft = MinX;
			const int CropTop = MinY;
			const int CropRight = MaxX + 1;
			const int CropBottom = MaxY + 1;
			auto pNewStamp = CQmScreenshotWatermarkCache::MakeSharedImage();
			CImageInfo &Stamp = *pNewStamp;
			Stamp.m_Width = (size_t)(CropRight - CropLeft);
			Stamp.m_Height = (size_t)(CropBottom - CropTop);
			Stamp.m_Format = CImageInfo::FORMAT_RGBA;
			Stamp.m_pData = static_cast<uint8_t *>(std::malloc(Stamp.DataSize()));
			if(!Stamp.m_pData)
				return false;
			for(int Y = 0; Y < (int)Stamp.m_Height; ++Y)
				std::memcpy(Stamp.m_pData + (size_t)Y * Stamp.m_Width * 4,
					Raw.m_pData + ((size_t)(CropTop + Y) * Raw.m_Width + CropLeft) * 4,
					Stamp.m_Width * 4);
			pStamp = pNewStamp;
			if(pCache != nullptr)
				pCache->CacheTextStamp(Text, ImageWidth, Options.m_TextLayer.m_Size, pStamp);
		}
		if(pBounds)
			(*pBounds)[0] = QmWatermarkBounds(ImageWidth, ImageHeight, pStamp->m_Width, pStamp->m_Height, Options.m_TextLayer);
		if(ppTextStamp)
			*ppTextStamp = pStamp;
	}
	if(!Options.m_LogoPath.empty())
	{
		const int LogoMaxEdge = std::min(4096, ImageWidth);
		std::shared_ptr<const CImageInfo> pLogo;
		if(pCache != nullptr)
		{
			pLogo = pCache->LogoImage(pStorage, Options.m_LogoPath, LogoMaxEdge);
			if(!pLogo)
				return false;
		}
		else
		{
			auto pLoaded = CQmScreenshotWatermarkCache::MakeSharedImage();
			if(!CQmScreenshotImageJob::LoadImageFromDisk(pStorage, Options.m_LogoPath, IStorage::TYPE_ALL_OR_ABSOLUTE, LogoMaxEdge, *pLoaded) || !EnsureRgba(*pLoaded))
				return false;
			pLogo = pLoaded;
		}
		if(pBounds)
			(*pBounds)[1] = QmWatermarkBounds(ImageWidth, ImageHeight, pLogo->m_Width, pLogo->m_Height, Options.m_LogoLayer);
		if(ppLogoStamp)
			*ppLogoStamp = pLogo;
	}
	return true;
}

bool CQmScreenshotManager::DrawEditorWatermark(IStorage *pStorage, CImageInfo &Image, const std::string &Text, const SWatermarkOptions &Options, const std::vector<std::string> &vFontPaths, std::array<SQmWatermarkBounds, 2> *pBounds, CQmScreenshotWatermarkCache *pCache)
{
	if(!EnsureRgba(Image) || !Image.m_pData || Image.m_Width == 0 || Image.m_Height == 0)
		return false;
	std::shared_ptr<const CImageInfo> pTextStamp, pLogo;
	if(!PrepareEditorWatermark(pStorage, (int)Image.m_Width, (int)Image.m_Height, Text, Options, vFontPaths, pBounds, pCache, &pTextStamp, &pLogo))
		return false;
	if(pTextStamp && !QmCompositeWatermark(Image, *pTextStamp, Options.m_TextLayer))
		return false;
	if(pLogo && !QmCompositeWatermark(Image, *pLogo, Options.m_LogoLayer))
		return false;
	return true;
}

bool CQmScreenshotManager::ApplyWatermark(IStorage *pStorage, const char *pSourcePath, int SourceStorageType, const char *pTargetPath, const SWatermarkOptions &Options) const
{
	if(pStorage == nullptr || pSourcePath == nullptr)
		return false;
	const std::string Target = ResolveScreenshotTargetPath(*pStorage, pTargetPath);
	if(Target.empty())
		return false;
	SImageLifetime ImageLifetime;
	CImageInfo &Image = ImageLifetime.m_Image;
	if(!LoadScreenshotImage(pStorage, pSourcePath, SourceStorageType, Image) || !(Options.m_Editor ? DrawEditorWatermark(pStorage, Image, BuildWatermarkText(pStorage, pSourcePath, SourceStorageType, Options), Options, {}) : DrawWatermark(pStorage, Image, BuildWatermarkText(pStorage, pSourcePath, SourceStorageType, Options), Options.m_Position)))
		return false;
	const SCaptureMetadata &Metadata = CaptureMetadata(pStorage, pSourcePath, SourceStorageType);
	return SavePngAtomically(Target, Image, Metadata.m_Comment.c_str());
}

namespace
{
	std::string AbsoluteScreenshotPath(const char *pPath)
	{
		if(pPath == nullptr || pPath[0] == '\0')
			return {};
		std::error_code Error;
		const auto Path = std::filesystem::absolute(fs_path_from_utf8(pPath), Error);
		if(Error)
			return {};
		const auto Utf8 = Path.u8string();
		return std::string(Utf8.begin(), Utf8.end());
	}

	bool ReplaceScreenshotFile(const std::string &TempPath, const std::string &TargetPath)
	{
#if defined(CONF_FAMILY_WINDOWS)
		// 不使用 fs_rename 的“失败后删目标”回退，替换失败必须保留已有导出。
		const auto TempWide = windows_utf8_to_wide(TempPath.c_str());
		const auto TargetWide = windows_utf8_to_wide(TargetPath.c_str());
		return MoveFileExW(TempWide.c_str(), TargetWide.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
		return std::rename(TempPath.c_str(), TargetPath.c_str()) == 0;
#endif
	}
}

void CQmScreenshotExportControl::Cancel()
{
	const std::lock_guard<std::mutex> Lock(m_Mutex);
	if(!m_Committed)
		m_Canceled = true;
}

bool CQmScreenshotExportControl::Canceled() const
{
	const std::lock_guard<std::mutex> Lock(m_Mutex);
	return m_Canceled;
}

bool CQmScreenshotExportControl::Commit(const std::string &TempPath, const std::string &TargetPath)
{
	const std::lock_guard<std::mutex> Lock(m_Mutex);
	if(m_Canceled || m_Committed || !ReplaceScreenshotFile(TempPath, TargetPath))
		return false;
	m_Committed = true;
	return true;
}

bool CQmScreenshotExportControl::TryRemoveCandidate(const std::string &Path) noexcept
{
	return TryRemoveCandidate(Path, fs_remove);
}

bool CQmScreenshotManager::SavePngAtomically(const std::string &TargetPath, const CImageInfo &Image, const char *pComment, CQmScreenshotExportControl *pControl)
{
	if(TargetPath.empty() || (pControl != nullptr && pControl->Canceled()))
		return false;
	CByteBufferWriter Writer;
	if(!CImageLoader::SavePng(Writer, Image, pComment))
		return false;
	if(pControl != nullptr && pControl->Canceled())
		return false;

	static std::atomic<uint64_t> s_NextTemp{0};
	std::string TempPath;
	FILE *pFile = nullptr;
	for(int Attempt = 0; Attempt < 32 && pFile == nullptr; ++Attempt)
	{
		TempPath = TargetPath + "." + std::to_string(pid()) + "." + std::to_string(s_NextTemp.fetch_add(1)) + ".tmp";
#if defined(CONF_FAMILY_WINDOWS)
		const auto Wide = windows_utf8_to_wide(TempPath.c_str());
		pFile = _wfopen(Wide.c_str(), L"wbx");
#else
		pFile = std::fopen(TempPath.c_str(), "wbx");
#endif
		if(pFile == nullptr && errno != EEXIST)
			return false;
	}
	if(pFile == nullptr)
		return false;
	struct STempCleanup
	{
		const std::string &m_Path;
		bool m_Active = true;
		~STempCleanup()
		{
			if(m_Active)
				CQmScreenshotExportControl::TryRemoveCandidate(m_Path);
		}
	} Cleanup{TempPath};
	std::unique_ptr<FILE, decltype(&std::fclose)> File(pFile, std::fclose);
	const bool Wrote = std::fwrite(Writer.Data(), 1, Writer.Size(), File.get()) == Writer.Size();
	const bool Flushed = std::fflush(File.get()) == 0;
	const bool Closed = std::fclose(File.release()) == 0;
	if(!Wrote || !Flushed || !Closed)
		return false;
	const bool Saved = pControl != nullptr ? pControl->Commit(TempPath, TargetPath) : ReplaceScreenshotFile(TempPath, TargetPath);
	Cleanup.m_Active = !Saved;
	return Saved;
}

std::shared_ptr<CQmScreenshotWatermarkJob> CQmScreenshotManager::CreateWatermarkJob(IStorage *pStorage, const char *pSourcePath, int SourceStorageType, const char *pTargetPath, const SWatermarkOptions &Options, int PreviewMaxEdge, std::shared_ptr<CQmScreenshotWatermarkCache> pCache, bool BasePreviewOnly, bool ReturnPreviewImage) const
{
	if(pStorage == nullptr || pSourcePath == nullptr)
		return nullptr;
	const std::string TargetPath = ResolveScreenshotTargetPath(*pStorage, pTargetPath);
	if(TargetPath.empty())
		return nullptr;
	char aSource[IO_MAX_PATH_LENGTH];
	IOHANDLE SourceFile = pStorage->OpenFile(pSourcePath, IOFLAG_READ, SourceStorageType, aSource, sizeof(aSource));
	if(SourceFile == nullptr)
		return nullptr;
	io_close(SourceFile);
	const std::string Source = AbsoluteScreenshotPath(aSource);
	const std::string Target = AbsoluteScreenshotPath(TargetPath.c_str());
	if(Source.empty() || Target.empty() || Source == Target)
		return nullptr;
	std::vector<std::string> vFontPaths;
	for(const char *pPath : {"fonts/SourceHanSans.ttc", "fonts/DejaVuSans.ttf"})
	{
		char aFont[IO_MAX_PATH_LENGTH];
		IOHANDLE File = pStorage->OpenFile(pPath, IOFLAG_READ, IStorage::TYPE_ALL, aFont, sizeof(aFont));
		const bool Found = File != nullptr;
		if(Found)
			io_close(File);
		vFontPaths.push_back(Found ? AbsoluteScreenshotPath(aFont) : std::string());
	}
	// GPU 编辑器首帧的字体、PNG 元数据与文字拼接全部丢给后台任务，避免进编辑器时同步读盘。
	std::string Text, Comment;
	if(!BasePreviewOnly)
	{
		Text = BuildWatermarkText(pStorage, pSourcePath, SourceStorageType, Options);
		Comment = CaptureMetadata(pStorage, pSourcePath, SourceStorageType).m_Comment;
	}
	return std::make_shared<CQmScreenshotWatermarkJob>(Source, Target, std::move(Text), std::move(Comment), std::move(vFontPaths), Options, PreviewMaxEdge, std::move(pCache), BasePreviewOnly, ReturnPreviewImage);
}

CQmScreenshotWatermarkJob::CQmScreenshotWatermarkJob(std::string SourcePath, std::string TargetPath, std::string Text, std::string Comment, std::vector<std::string> vFontPaths, CQmScreenshotManager::SWatermarkOptions Options, int PreviewMaxEdge, std::shared_ptr<CQmScreenshotWatermarkCache> pCache, bool BasePreviewOnly, bool ReturnPreviewImage) :
	m_SourcePath(std::move(SourcePath)),
	m_TargetPath(std::move(TargetPath)),
	m_Text(std::move(Text)),
	m_Comment(std::move(Comment)),
	m_vFontPaths(std::move(vFontPaths)),
	m_Options(std::move(Options)),
	m_pCache(std::move(pCache)),
	m_PreviewMaxEdge(std::clamp(PreviewMaxEdge, 0, (int)QM_SCREENSHOT_PREVIEW_MAX_EDGE)),
	m_BasePreviewOnly(BasePreviewOnly),
	m_ReturnPreviewImage(ReturnPreviewImage)
{
}

void CQmScreenshotWatermarkJob::Run()
{
	if(m_Control.Canceled())
		return;
	SImageLifetime ImageLifetime;
	CImageInfo &Image = ImageLifetime.m_Image;
	try
	{
		auto pStorage = CreateLocalStorage();
		if(!pStorage || m_Control.Canceled())
			return;
		if(m_Options.m_Editor && m_BasePreviewOnly && m_pCache && m_PreviewMaxEdge > 0)
		{
			if(m_Text.empty())
			{
				CQmScreenshotManager::SCaptureMetadata Metadata;
				CQmScreenshotManager::ReadCaptureMetadataRaw(pStorage.get(), m_SourcePath.c_str(), IStorage::TYPE_ABSOLUTE, Metadata);
				m_Text = CQmScreenshotManager::BuildWatermarkTextFromMetadata(pStorage.get(), m_SourcePath.c_str(), IStorage::TYPE_ABSOLUTE, m_Options, Metadata);
				if(m_Comment.empty())
					m_Comment = Metadata.m_Comment;
			}
			bool Created = false;
			const auto pBase = m_pCache->PreviewBase(pStorage.get(), m_SourcePath, IStorage::TYPE_ABSOLUTE, m_PreviewMaxEdge, &Created);
			if(!pBase || m_Control.Canceled())
				return;
			if(!CQmScreenshotManager::PrepareEditorWatermark(pStorage.get(), (int)pBase->m_Width, (int)pBase->m_Height, m_Text, m_Options, m_vFontPaths, &m_aBounds, m_pCache.get()) || m_Control.Canceled())
				return;
			if(m_ReturnPreviewImage)
			{
				m_Preview = pBase->DeepCopy();
				if(m_Preview.m_pData == nullptr)
					return;
			}
			m_Succeeded = true;
			return;
		}
		if(m_pCache && m_PreviewMaxEdge > 0)
		{
			// 预览底图只在首次请求时解码；后续拖拽只复制已缩小的 RGBA 底图再合成水印。
			const auto pBase = m_pCache->PreviewBase(pStorage.get(), m_SourcePath, IStorage::TYPE_ABSOLUTE, m_PreviewMaxEdge);
			if(!pBase || m_Control.Canceled())
				return;
			Image = pBase->DeepCopy();
			if(Image.m_pData == nullptr || m_Control.Canceled())
				return;
		}
		else if(!CQmScreenshotImageJob::LoadImageFromDisk(pStorage.get(), m_SourcePath, IStorage::TYPE_ABSOLUTE, m_PreviewMaxEdge, Image, QM_SCREENSHOT_IMAGE_LARGE_DECODED_BYTES) || m_Control.Canceled())
			return;
		if(!(m_Options.m_Editor ? CQmScreenshotManager::DrawEditorWatermark(pStorage.get(), Image, m_Text, m_Options, m_vFontPaths, &m_aBounds, m_pCache.get()) : CQmScreenshotManager::DrawWatermark(pStorage.get(), Image, m_Text, m_Options.m_Position, m_vFontPaths)) || m_Control.Canceled())
			return;
		if(m_PreviewMaxEdge > 0)
		{
			m_Preview = std::move(Image);
			m_Succeeded = true;
			return;
		}
		m_Saved = CQmScreenshotManager::SavePngAtomically(m_TargetPath, Image, m_Comment.c_str(), &m_Control);
	}
	catch(const std::exception &Error)
	{
		log_error("screenshot", "watermark export failed: %s", Error.what());
	}
}
