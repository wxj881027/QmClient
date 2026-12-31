#ifndef ENGINE_CLIENT_BACKEND_READBACK_IMAGE_H
#define ENGINE_CLIENT_BACKEND_READBACK_IMAGE_H

#include <engine/client/backend/screenshot_image.h>
#include <engine/image.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace readback_image
{
	enum class EChannels
	{
		RGBA,
		BGRA,
		RGBA_OPAQUE,
		BGRA_OPAQUE,
	};

	struct SRgbaLayout
	{
		size_t m_RowBytes = 0;
		size_t m_DataBytes = 0;
		size_t m_RowPitch = 0;
		size_t m_SourceBytes = 0;
	};

	inline bool GetRgbaLayout(size_t Width, size_t Height, uint64_t RowPitch, uint64_t AvailableBytes, SRgbaLayout &Layout) noexcept
	{
		Layout = {};
		if(Width == 0 || Height == 0)
			return false;
		CImageInfo Image;
		Image.m_Width = Width;
		Image.m_Height = Height;
		Image.m_Format = CImageInfo::FORMAT_RGBA;
		size_t DataBytes = 0;
		if(!Image.DataSize(DataBytes))
			return false;
		const size_t RowBytes = DataBytes / Height;
		const uint64_t MaxBytes = std::numeric_limits<ptrdiff_t>::max();
		const uint64_t SourceLimit = std::min(AvailableBytes, MaxBytes);
		if(DataBytes > MaxBytes || RowPitch < RowBytes || RowPitch > MaxBytes || SourceLimit < RowBytes)
			return false;
		if(Height - 1 > (SourceLimit - RowBytes) / RowPitch)
			return false;
		Layout = {RowBytes, DataBytes, static_cast<size_t>(RowPitch), static_cast<size_t>((Height - 1) * RowPitch + RowBytes)};
		return true;
	}

	// 调用前用 GetRgbaLayout 检查映射和行距。源与目标互不重叠，转换时只走一遍有效像素。
	inline void CopyRgbaRows(uint8_t *pDestination, const uint8_t *pSource, const SRgbaLayout &Layout, EChannels Channels,
		screenshot_image::ERowOrder Order = screenshot_image::ERowOrder::TOP_DOWN)
	{
		const bool SwapRedBlue = Channels == EChannels::BGRA || Channels == EChannels::BGRA_OPAQUE;
		const bool ResetAlpha = Channels == EChannels::RGBA_OPAQUE || Channels == EChannels::BGRA_OPAQUE;
		const bool BottomUp = Order == screenshot_image::ERowOrder::BOTTOM_UP;
		if(!BottomUp && !SwapRedBlue && !ResetAlpha && Layout.m_RowBytes == Layout.m_RowPitch)
		{
			std::memcpy(pDestination, pSource, Layout.m_DataBytes);
			return;
		}
		// 最后一行只需要有效像素，不能假定其后仍有完整的行尾填充。
		const size_t Height = Layout.m_DataBytes / Layout.m_RowBytes;
		const size_t Red = SwapRedBlue ? 2 : 0;
		const size_t Blue = SwapRedBlue ? 0 : 2;
		for(size_t Y = 0; Y < Height; ++Y)
		{
			const uint8_t *pRow = pSource + Y * Layout.m_RowPitch;
			uint8_t *pOut = pDestination + (BottomUp ? Height - 1 - Y : Y) * Layout.m_RowBytes;
			if(!SwapRedBlue && !ResetAlpha)
			{
				std::memcpy(pOut, pRow, Layout.m_RowBytes);
				continue;
			}
			for(size_t X = 0; X < Layout.m_RowBytes; X += 4)
			{
				pOut[X] = pRow[X + Red];
				pOut[X + 1] = pRow[X + 1];
				pOut[X + 2] = pRow[X + Blue];
				pOut[X + 3] = ResetAlpha ? 255 : pRow[X + 3];
			}
		}
	}

	// 源是独立的 GPU 映射，不能借用目标 vector 的内存；所有范围在扩容和复制前校验。
	template<typename TAllocator>
	bool PackRgba(std::vector<uint8_t, TAllocator> &vDestination, const uint8_t *pSource, size_t Width, size_t Height,
		uint64_t RowPitch, uint64_t AvailableBytes, EChannels Channels,
		screenshot_image::ERowOrder Order = screenshot_image::ERowOrder::TOP_DOWN) noexcept
	{
		SRgbaLayout Layout;
		if(pSource == nullptr || !GetRgbaLayout(Width, Height, RowPitch, AvailableBytes, Layout))
			return false;
		try
		{
			if(vDestination.size() < Layout.m_DataBytes)
				vDestination.resize(Layout.m_DataBytes);
		}
		catch(...)
		{
			return false;
		}
		CopyRgbaRows(vDestination.data(), pSource, Layout, Channels, Order);
		return true;
	}
}

#endif
