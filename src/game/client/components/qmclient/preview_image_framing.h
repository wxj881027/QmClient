#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_PREVIEW_IMAGE_FRAMING_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_PREVIEW_IMAGE_FRAMING_H

#include <engine/image.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace PreviewImageFraming
{
	// DDNet 地图的菜单背景、实体层背景和编辑器设计基准均为 16:9。
	// 预览先按该比例渲染，再按目标槽位居中裁剪，避免视差 0 的背景组在
	// 更宽的 2:1 图标槽内无法被镜头缩放覆盖，从而露出两侧底色。
	inline constexpr int SOURCE_ASPECT_WIDTH = 16;
	inline constexpr int SOURCE_ASPECT_HEIGHT = 9;

	// 计算覆盖目标尺寸的最小 16:9 渲染尺寸。
	inline void ResolveCoverRenderSize(int TargetWidth, int TargetHeight, int &RenderWidth, int &RenderHeight)
	{
		const int SafeTargetWidth = std::max(1, TargetWidth);
		const int SafeTargetHeight = std::max(1, TargetHeight);
		const int64_t ByHeightWidth = ((int64_t)SafeTargetHeight * SOURCE_ASPECT_WIDTH + SOURCE_ASPECT_HEIGHT - 1) / SOURCE_ASPECT_HEIGHT;
		const int64_t ByWidthHeight = ((int64_t)SafeTargetWidth * SOURCE_ASPECT_HEIGHT + SOURCE_ASPECT_WIDTH - 1) / SOURCE_ASPECT_WIDTH;
		RenderWidth = static_cast<int>(std::max<int64_t>(SafeTargetWidth, ByHeightWidth));
		RenderHeight = static_cast<int>(std::max<int64_t>(SafeTargetHeight, ByWidthHeight));
	}

	// 居中裁剪到目标尺寸；只做行内 memmove，不分配新图像缓冲。
	inline bool CropCenterCover(CImageInfo &Image, int TargetWidth, int TargetHeight)
	{
		if(Image.m_pData == nullptr || Image.m_Format == CImageInfo::FORMAT_UNDEFINED || TargetWidth <= 0 || TargetHeight <= 0)
			return false;
		const size_t Pixel = Image.PixelSize();
		if(Pixel == 0 || Image.m_Width < static_cast<size_t>(TargetWidth) || Image.m_Height < static_cast<size_t>(TargetHeight))
			return false;
		const size_t TargetW = static_cast<size_t>(TargetWidth);
		const size_t TargetH = static_cast<size_t>(TargetHeight);
		if(Image.m_Width > TargetW)
		{
			const size_t OffsetX = (Image.m_Width - TargetW) / 2;
			const size_t RowBytes = Image.m_Width * Pixel;
			for(size_t y = 0; y < Image.m_Height; ++y)
				std::memmove(Image.m_pData + y * RowBytes, Image.m_pData + y * RowBytes + OffsetX * Pixel, TargetW * Pixel);
			Image.m_Width = TargetW;
		}
		if(Image.m_Height > TargetH)
		{
			const size_t OffsetY = (Image.m_Height - TargetH) / 2;
			std::memmove(Image.m_pData, Image.m_pData + OffsetY * TargetW * Pixel, TargetH * TargetW * Pixel);
			Image.m_Height = TargetH;
		}
		return true;
	}
}

#endif
