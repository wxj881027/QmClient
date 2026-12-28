#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_PREVIEW_MAP_IMAGES_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_PREVIEW_MAP_IMAGES_H

#include "preview_image_upload.h"

#include <game/client/components/mapimages.h>

#include <algorithm>

// 地图纹理归预览缓存所有。浏览器借用客户端实体图集，实体背景预览只绘制设计层。
class CQmPreviewImages final : public CMapImages
{
	IGraphics &m_Graphics;
	CMapImages *m_pShared;

public:
	CQmPreviewImages(IGraphics &Graphics, int Count, CMapImages *pShared = nullptr) :
		m_Graphics(Graphics), m_pShared(pShared)
	{
		m_Count = std::clamp<int>(Count, 0, MAX_MAPIMAGES);
	}

	IGraphics::CTextureHandle Get(int Index) const override
	{
		return Index >= 0 && Index < m_Count ? m_Textures[Index] : IGraphics::CTextureHandle{};
	}

	EQmMapPreviewUpload Upload(int Index, CImageInfo &Image, int Usage)
	{
		if(Index < 0 || Index >= m_Count)
			return EQmMapPreviewUpload::DISCARDED;
		return QmUploadMapPreviewImage(m_Graphics, Image, Usage, m_pShared ? "map-preview" : "entity-bg-preview", m_Textures[Index]);
	}

	bool Reuse(int Index, int Source) { return Index >= 0 && Index < m_Count && m_Textures.Reuse(Index, Source); }

	void UnloadPreview()
	{
		m_Textures.Unload(m_Graphics, m_Count);
		m_Count = 0;
	}

	IGraphics::CTextureHandle GetEntities(EMapImageEntityLayerType Type) override { return m_pShared ? m_pShared->GetEntities(Type) : IGraphics::CTextureHandle{}; }
	IGraphics::CTextureHandle GetSpeedupArrow() override { return m_pShared ? m_pShared->GetSpeedupArrow() : IGraphics::CTextureHandle{}; }
	IGraphics::CTextureHandle GetTuneColors() override { return m_pShared ? m_pShared->GetTuneColors() : IGraphics::CTextureHandle{}; }
	IGraphics::CTextureHandle GetOverlayBottom() override { return m_pShared ? m_pShared->GetOverlayBottom() : IGraphics::CTextureHandle{}; }
	IGraphics::CTextureHandle GetOverlayTop() override { return m_pShared ? m_pShared->GetOverlayTop() : IGraphics::CTextureHandle{}; }
	IGraphics::CTextureHandle GetOverlayCenter() override { return m_pShared ? m_pShared->GetOverlayCenter() : IGraphics::CTextureHandle{}; }
};

#endif
