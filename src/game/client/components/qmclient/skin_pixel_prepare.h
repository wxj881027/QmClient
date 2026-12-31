#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_PIXEL_PREPARE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_PIXEL_PREPARE_H

#include <base/color.h>
#include <base/io.h>
#include <base/vmath.h>

#include <engine/gfx/image_loader.h>
#include <engine/gfx/image_manipulation.h>
#include <engine/shared/jobs.h>
#include <engine/storage.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <utility>

namespace QmSkinPixels
{
	inline bool Cancelled(const IJob *pJob)
	{
		return pJob && pJob->State() == IJob::STATE_ABORTED;
	}

	// 只有需要比对下载响应摘要的缓存任务才保留压缩文件。普通本地资源直接流式读取。
	inline bool LoadFile(IStorage &Storage, const char *pPath, int StorageType, CImageInfo &Image, const IJob *pJob, int *pTraceSize = nullptr)
	{
		if(Cancelled(pJob))
			return false;
		IOHANDLE File = Storage.OpenFile(pPath, IOFLAG_READ, StorageType);
		if(!File)
			return false;
		if(pTraceSize)
			*pTraceSize = static_cast<int>(std::clamp<int64_t>(io_length(File), 0, std::numeric_limits<int>::max()));
		if(Cancelled(pJob))
		{
			io_close(File);
			return false;
		}
		int Incompatible = 0;
		return CImageLoader::LoadPng(File, pPath, Image, Incompatible);
	}

	class CBloodColor
	{
		int64_t m_aColors[3]{};

	public:
		void Add(const uint8_t *pPixel)
		{
			for(int Channel = 0; Channel < 3; ++Channel)
				m_aColors[Channel] += pPixel[Channel];
		}

		ColorRGBA Color() const
		{
			const vec3 Normalized = normalize(vec3(m_aColors[0], m_aColors[1], m_aColors[2]));
			return ColorRGBA(Normalized.x, Normalized.y, Normalized.z);
		}
	};

	// 即使图像只有一行，也按有限的像素数检查撤销。已处理的行不再重复计算灰度。
	constexpr size_t BLOCK_PIXELS = 16 * 1024;

	// 0.6 只在身体区域统计主亮度和血色。第一次遍历把亮度暂存在红色通道，
	// 其余通道等映射表确定后再一次写完，透明像素的 RGB 同样参与着色。
	inline bool PrepareSkin(CImageInfo &Image, size_t BodyWidth, size_t BodyHeight, ColorRGBA &BloodColor, const IJob *pJob)
	{
		size_t Size = 0;
		if(!Image.m_pData || Image.m_Format != CImageInfo::FORMAT_RGBA || !Image.DataSize(Size) || !Size ||
			BodyWidth > Image.m_Width || BodyHeight > Image.m_Height || Cancelled(pJob))
			return false;

		CBloodColor Blood;
		size_t aFreq[256]{};
		for(size_t Y = 0; Y < BodyHeight; ++Y)
		{
			uint8_t *pRow = Image.m_pData + Y * Image.m_Width * 4;
			for(size_t First = 0; First < BodyWidth; First += BLOCK_PIXELS)
			{
				if(Cancelled(pJob))
					return false;
				const size_t End = std::min(First + BLOCK_PIXELS, BodyWidth);
				for(size_t X = First; X < End; ++X)
				{
					uint8_t *pPixel = pRow + X * 4;
					const uint8_t Gray = ImageGrayscaleValue(pPixel);
					if(pPixel[3] > 128)
					{
						Blood.Add(pPixel);
						++aFreq[Gray];
					}
					pPixel[0] = Gray;
				}
			}
		}

		// 亮度 0 不参与主值选择，并列时沿用较小的非零亮度。
		int Weight = 1;
		for(int Value = 2; Value < 256; ++Value)
			if(aFreq[Weight] < aFreq[Value])
				Weight = Value;
		constexpr int NewWeight = 192;
		uint8_t aRemap[256];
		for(int Value = 0; Value < 256; ++Value)
		{
			if(Value <= Weight)
				aRemap[Value] = static_cast<uint8_t>((Value / static_cast<float>(Weight)) * NewWeight);
			else
				aRemap[Value] = static_cast<uint8_t>(((Value - Weight) / static_cast<float>(255 - Weight)) * (255 - NewWeight) + NewWeight);
		}

		for(size_t Y = 0; Y < Image.m_Height; ++Y)
		{
			uint8_t *pRow = Image.m_pData + Y * Image.m_Width * 4;
			for(size_t First = 0; First < Image.m_Width; First += BLOCK_PIXELS)
			{
				if(Cancelled(pJob))
					return false;
				const size_t End = std::min(First + BLOCK_PIXELS, Image.m_Width);
				const size_t RemapEnd = Y < BodyHeight ? std::min(End, BodyWidth) : 0;
				size_t X = First;
				for(; X < RemapEnd; ++X)
				{
					uint8_t *pPixel = pRow + X * 4;
					pPixel[0] = pPixel[1] = pPixel[2] = aRemap[pPixel[0]];
				}
				for(; X < End; ++X)
				{
					uint8_t *pPixel = pRow + X * 4;
					pPixel[0] = pPixel[1] = pPixel[2] = ImageGrayscaleValue(pPixel);
				}
			}
		}
		BloodColor = Blood.Color();
		return !Cancelled(pJob);
	}

	// 0.7 直到第一个转换后实际变化的像素才分配第二张图。所有字节相同的部件
	// 共用原图，不会为了比较再构造一份。奇数尺寸的血色区域与旧版右上半格一致。
	inline bool PreparePart(const CImageInfo &Original, CImageInfo &Grayscale, ColorRGBA &BloodColor, const IJob *pJob)
	{
		size_t Size = 0;
		if(!Original.m_pData || Original.m_Format != CImageInfo::FORMAT_RGBA || !Original.DataSize(Size) || !Size ||
			Grayscale.m_pData || Cancelled(pJob))
			return false;

		CBloodColor Blood;
		const size_t HalfWidth = Original.m_Width / 2;
		COwnedImage Copy;
		uint8_t *pGray = nullptr;
		for(size_t Y = 0; Y < Original.m_Height; ++Y)
		{
			const size_t Row = Y * Original.m_Width;
			const bool BloodRow = Y < Original.m_Height / 2;
			for(size_t First = 0; First < Original.m_Width; First += BLOCK_PIXELS)
			{
				if(Cancelled(pJob))
					return false;
				const size_t End = std::min(First + BLOCK_PIXELS, Original.m_Width);
				for(size_t X = First; X < End; ++X)
				{
					const size_t Offset = (Row + X) * 4;
					const uint8_t *pPixel = Original.m_pData + Offset;
					if(BloodRow && X >= HalfWidth && X < HalfWidth * 2 && pPixel[3] > 128)
						Blood.Add(pPixel);
					const uint8_t Gray = ImageGrayscaleValue(pPixel);
					if(!pGray)
					{
						if(pPixel[0] == Gray && pPixel[1] == Gray && pPixel[2] == Gray)
							continue;
						if(!Copy.AllocateRgba(Original.m_Width, Original.m_Height))
							return false;
						pGray = Copy.Image().m_pData;
						for(size_t Start = 0; Start < Offset;)
						{
							if(Cancelled(pJob))
								return false;
							const size_t Count = std::min(BLOCK_PIXELS * 4, Offset - Start);
							std::memcpy(pGray + Start, Original.m_pData + Start, Count);
							Start += Count;
						}
					}
					pGray[Offset] = pGray[Offset + 1] = pGray[Offset + 2] = Gray;
					pGray[Offset + 3] = pPixel[3];
				}
			}
		}
		if(Cancelled(pJob))
			return false;
		BloodColor = Blood.Color();
		Grayscale = std::move(Copy.Image());
		return true;
	}
}

#endif
