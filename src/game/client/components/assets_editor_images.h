#ifndef GAME_CLIENT_COMPONENTS_ASSETS_EDITOR_IMAGES_H
#define GAME_CLIENT_COMPONENTS_ASSETS_EDITOR_IMAGES_H

#include <engine/image.h>
#include <engine/storage.h>

#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <new>
#include <string>
#include <utility>

namespace qmclient::assets_editor
{
	// 资源名在同类内唯一。节点地址稳定，载入其他供图时仍可借用主图的原始像素。
	class CImageCache
	{
		std::map<std::string, COwnedImage, std::less<>> m_Images;

	public:
		void Clear() { m_Images.clear(); }

		const CImageInfo *Find(const char *pName) const
		{
			const auto It = m_Images.find(pName);
			return It == m_Images.end() ? nullptr : &It->second.Image();
		}

		const CImageInfo *Store(const char *pName, COwnedImage Image)
		{
			if(!Image.Image().m_pData || Image.Image().m_Format != CImageInfo::FORMAT_RGBA)
				return nullptr;
			try
			{
				return &m_Images.try_emplace(pName, std::move(Image)).first->second.Image();
			}
			catch(const std::bad_alloc &)
			{
				return nullptr;
			}
		}
	};

	// 预览按原图尺寸展示。仅在紧接着需要合成且网格无需调整时共享这次解码。
	template<typename TGraphics>
	auto LoadDonorPreview(TGraphics &Graphics, const char *pPath, const char *pName, int &Width, int &Height, CImageCache *pCache, int GridX, int GridY)
	{
		COwnedImage Source;
		auto &Image = Source.Image();
		if(Graphics.LoadPng(Image, pPath, IStorage::TYPE_ALL))
		{
			Width = static_cast<int>(Image.m_Width);
			Height = static_cast<int>(Image.m_Height);
			const bool Share = pCache && !pCache->Find(pName) && Image.m_Format == CImageInfo::FORMAT_RGBA &&
					   GridX > 0 && GridY > 0 && Width > 0 && Height > 0 && Width % GridX == 0 && Height % GridY == 0;
			const auto Texture = Share ? Graphics.LoadTextureRaw(Image, 0, pPath) : Graphics.LoadTextureRawMove(Image, 0, pPath);
			if(Texture.IsValid())
			{
				if(Share)
					pCache->Store(pName, std::move(Source));
				return Texture;
			}
		}

		// 保留原纹理接口对 WebP 及缺失纹理的处理，重试前先释放未移交的像素。
		Image.Free();
		return Graphics.LoadTexture(pPath, IStorage::TYPE_ALL);
	}

	// 只读图集和可写合成图分离。同宽时整行复制，缩放按整数商余数精确推进最近邻采样。
	inline bool CopyRectScaledNearest(CImageInfo &Dst, const CImageInfo &Src, int DstX, int DstY, int DstW, int DstH, int SrcX, int SrcY, int SrcW, int SrcH)
	{
		if(!Dst.m_pData || !Src.m_pData || Dst.m_Format != CImageInfo::FORMAT_RGBA || Src.m_Format != CImageInfo::FORMAT_RGBA ||
			DstW <= 0 || DstH <= 0 || SrcW <= 0 || SrcH <= 0 || DstX < 0 || DstY < 0 || SrcX < 0 || SrcY < 0)
			return false;
		size_t Bytes;
		if(static_cast<size_t>(DstX) + DstW > Dst.m_Width || static_cast<size_t>(DstY) + DstH > Dst.m_Height ||
			static_cast<size_t>(SrcX) + SrcW > Src.m_Width || static_cast<size_t>(SrcY) + SrcH > Src.m_Height ||
			!Dst.DataSize(Bytes) || !Src.DataSize(Bytes))
			return false;

		const size_t Step = SrcW / DstW;
		const int Remainder = SrcW % DstW;
		for(int Y = 0; Y < DstH; ++Y)
		{
			const size_t SampleY = SrcY + (static_cast<int64_t>(Y) * SrcH) / DstH;
			const uint8_t *pRead = Src.m_pData + (SampleY * Src.m_Width + SrcX) * 4;
			uint8_t *pWrite = Dst.m_pData + ((static_cast<size_t>(DstY) + Y) * Dst.m_Width + DstX) * 4;
			if(SrcW == DstW && Dst.m_pData != Src.m_pData)
			{
				std::memcpy(pWrite, pRead, static_cast<size_t>(DstW) * 4);
				continue;
			}
			size_t Column = 0;
			int64_t Error = 0;
			for(int X = 0; X < DstW; ++X)
			{
				std::memmove(pWrite, pRead + Column * 4, 4);
				pWrite += 4;
				Column += Step;
				Error += Remainder;
				if(Error >= DstW)
				{
					Error -= DstW;
					++Column;
				}
			}
		}
		return true;
	}
}

#endif
