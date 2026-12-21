#include "screenshot_image_job.h"

#include "bounded_file_reader.h"

#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>

#include <game/client/components/assets_preview_scale.h>

#include <cstdlib>
#include <exception>
#include <limits>
#include <utility>

namespace
{
	uint32_t ReadLe16(const uint8_t *pData)
	{
		return (uint32_t)pData[0] | (uint32_t)pData[1] << 8;
	}

	uint32_t ReadLe24(const uint8_t *pData)
	{
		return (uint32_t)pData[0] | (uint32_t)pData[1] << 8 | (uint32_t)pData[2] << 16;
	}

	uint32_t ReadBe32(const uint8_t *pData)
	{
		return (uint32_t)pData[0] << 24 | (uint32_t)pData[1] << 16 | (uint32_t)pData[2] << 8 | (uint32_t)pData[3];
	}

	// 只读文件头取原始宽高：超采样静帧在确认解码预算前不应读入整份大文件。
	bool ProbeImageDimensions(IStorage *pStorage, const char *pPath, int StorageType, uint32_t &OutWidth, uint32_t &OutHeight)
	{
		if(pStorage == nullptr || pPath == nullptr || pPath[0] == '\0')
			return false;
		IOHANDLE File = pStorage->OpenFile(pPath, IOFLAG_READ, StorageType);
		if(File == nullptr)
			return false;
		uint8_t aHeader[32];
		const unsigned ReadSize = io_read(File, aHeader, sizeof(aHeader));
		io_close(File);
		if(ReadSize < 24)
			return false;

		static const uint8_t s_aPngSignature[8] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a};
		if(mem_comp(aHeader, s_aPngSignature, sizeof(s_aPngSignature)) == 0 && mem_comp(aHeader + 12, "IHDR", 4) == 0)
		{
			OutWidth = ReadBe32(aHeader + 16);
			OutHeight = ReadBe32(aHeader + 20);
			return OutWidth > 0 && OutHeight > 0;
		}

		if(ReadSize >= 30 && mem_comp(aHeader, "RIFF", 4) == 0 && mem_comp(aHeader + 8, "WEBP", 4) == 0)
		{
			if(mem_comp(aHeader + 12, "VP8X", 4) == 0)
			{
				OutWidth = ReadLe24(aHeader + 24) + 1;
				OutHeight = ReadLe24(aHeader + 27) + 1;
				return true;
			}
			if(mem_comp(aHeader + 12, "VP8 ", 4) == 0 && aHeader[23] == 0x9d && aHeader[24] == 0x01 && aHeader[25] == 0x2a)
			{
				OutWidth = ReadLe16(aHeader + 26) & 0x3fffu;
				OutHeight = ReadLe16(aHeader + 28) & 0x3fffu;
				return OutWidth > 0 && OutHeight > 0;
			}
			if(mem_comp(aHeader + 12, "VP8L", 4) == 0 && aHeader[20] == 0x2f)
			{
				const uint32_t Bits = ReadLe16(aHeader + 21) | (uint32_t)ReadLe16(aHeader + 23) << 16;
				OutWidth = (Bits & 0x3fffu) + 1;
				OutHeight = ((Bits >> 14) & 0x3fffu) + 1;
				return true;
			}
		}
		return false;
	}

	// 与 PNG/WebP 解码前的 RGBA 最坏情况预算使用同一口径。
	bool ComputeDecodedBytes(uint32_t Width, uint32_t Height, size_t &OutBytes)
	{
		const uint64_t Bytes = (uint64_t)Width * (uint64_t)Height * 4u;
		if(Width == 0 || Height == 0 || Bytes > std::numeric_limits<size_t>::max())
			return false;
		OutBytes = (size_t)Bytes;
		return true;
	}
}

CQmScreenshotImageJob::CQmScreenshotImageJob(IStorage *pStorage, std::string Path, int StorageType, int MaxEdge, size_t MaxDecodedBytes) :
	m_pStorage(pStorage),
	m_Path(std::move(Path)),
	m_StorageType(StorageType),
	m_MaxEdge(MaxEdge),
	m_MaxDecodedBytes(MaxDecodedBytes)
{
	Abortable(true);
}

CQmScreenshotImageJob::~CQmScreenshotImageJob()
{
	m_Image.Free();
}

void CQmScreenshotImageJob::Run()
{
	if(State() == STATE_ABORTED)
		return;

	try
	{
		uint32_t Width = 0;
		uint32_t Height = 0;
		size_t DecodedBytes = 0;
		if(ProbeImageDimensions(m_pStorage, m_Path.c_str(), m_StorageType, Width, Height) &&
			ComputeDecodedBytes(Width, Height, DecodedBytes) &&
			DecodedBytes > m_MaxDecodedBytes)
		{
			// 常规预算装不下但大预算能装下：交回调度器换大预算独占重试，避免读整份大文件。
			if(m_MaxDecodedBytes < QM_SCREENSHOT_IMAGE_LARGE_DECODED_BYTES && DecodedBytes <= QM_SCREENSHOT_IMAGE_LARGE_DECODED_BYTES)
				m_NeedsLargerBudget = true;
			return;
		}
		LoadImageFromDisk(m_pStorage, m_Path, m_StorageType, m_MaxEdge, m_Image, m_MaxDecodedBytes);
		if(State() == STATE_ABORTED)
			m_Image.Free();
	}
	catch(const std::exception &)
	{
		m_Image.Free();
	}
}

bool CQmScreenshotImageJob::LoadRgbaImageFromDisk(IStorage *pStorage, const std::string &Path, int StorageType, CImageInfo &Image, size_t MaxDecodedBytes)
{
	if(!LoadImageFromDisk(pStorage, Path, StorageType, 0, Image, MaxDecodedBytes))
		return false;
	// 旧接口返回原图是否已是 RGBA；转换是否成功应检查转换后的像素和格式。
	ConvertToRgba(Image);
	if(Image.m_pData == nullptr || Image.m_Format != CImageInfo::FORMAT_RGBA)
	{
		Image.Free();
		return false;
	}
	return true;
}

bool CQmScreenshotImageJob::LoadImageFromDisk(IStorage *pStorage, const std::string &Path, int StorageType, int MaxEdge, CImageInfo &Image, size_t MaxDecodedBytes)
{
	Image.Free();
	if(pStorage == nullptr || Path.empty())
		return false;

	{
		// 文件读取与解码沿用调用方的预算，查看器可以读取更大的超采样静帧。
		CQmCheckedFileData FileData;
		if(!FileData.Read(*pStorage, Path.c_str(), StorageType, MaxDecodedBytes))
			return false;

		// 按内容而不是扩展名判断格式：截图目录里可能出现改名或后缀不符的文件。
		const bool Decoded = CImageLoader::LoadPng(FileData.Data(), FileData.Size(), Path.c_str(), Image, MaxDecodedBytes) ||
				     CImageLoader::LoadWebP(FileData.Data(), FileData.Size(), Path.c_str(), Image, MaxDecodedBytes);
		if(!Decoded || Image.m_pData == nullptr || Image.m_Width == 0 || Image.m_Height == 0)
		{
			Image.Free();
			return false;
		}
	}

	// 缩略图只保留最大边以内的像素：全尺寸纹理会把上传和显存开销放大到与屏幕无关的量级。
	if(MaxEdge > 0)
	{
		const SPreviewTargetSize Target = ComputePreviewTargetSize((int)Image.m_Width, (int)Image.m_Height, MaxEdge);
		if(Target.m_Resized)
		{
			ResizeImage(Image, Target.m_Width, Target.m_Height);
			if(Image.m_Width != (size_t)Target.m_Width || Image.m_Height != (size_t)Target.m_Height)
			{
				// 缩图分配失败会保留原图，不能继续把超限原图交给缩略图上传。
				Image.Free();
				return false;
			}
		}
	}

	if(Image.m_Format != CImageInfo::FORMAT_R)
		return true;

	// PNG 的单通道值是亮度。展开成不透明 RGBA 后，查看器和纹理上传可共用像素。
	CImageInfo Rgba;
	Rgba.m_Width = Image.m_Width;
	Rgba.m_Height = Image.m_Height;
	Rgba.m_Format = CImageInfo::FORMAT_RGBA;
	Rgba.m_pData = static_cast<uint8_t *>(std::malloc(Rgba.DataSize()));
	if(Rgba.m_pData == nullptr)
	{
		Image.Free();
		return false;
	}

	const size_t PixelCount = Image.DataSize();
	const size_t RgbaPixelSize = Rgba.PixelSize();
	for(size_t Index = 0; Index < PixelCount; ++Index)
	{
		const uint8_t Gray = Image.m_pData[Index];
		uint8_t *pPixel = &Rgba.m_pData[Index * RgbaPixelSize];
		pPixel[0] = pPixel[1] = pPixel[2] = Gray;
		pPixel[3] = 255;
	}
	Image = std::move(Rgba);
	return true;
}
