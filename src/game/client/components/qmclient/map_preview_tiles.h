#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_PREVIEW_TILES_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_PREVIEW_TILES_H

#include "preview_image_upload.h"

#include <engine/gfx/image_manipulation.h>
#include <engine/image.h>
#include <engine/shared/jobs.h>

#include <game/mapitems.h>

#include <array>

// 预览只用三个独立小图。只转换裁切后的像素，不为整张实体图集分配一份 RGBA 副本。
class CQmHookPreviewTiles
{
	static constexpr std::array<int, 3> INDICES{TILE_NOHOOK, TILE_SOLID, TILE_FREEZE};
	std::array<COwnedImage, INDICES.size()> m_aTiles;
	size_t m_Next = 0;

public:
	static int Slot(int TileIndex)
	{
		for(size_t i = 0; i < INDICES.size(); ++i)
			if(INDICES[i] == TileIndex)
				return static_cast<int>(i);
		return -1;
	}

	bool Extract(const CImageInfo &Source, const IJob &Job)
	{
		const size_t Width = Source.m_Width / 16;
		const size_t Height = Source.m_Height / 16;
		if(!Source.m_pData || !Width || !Height || Source.m_Format == CImageInfo::FORMAT_UNDEFINED)
			return false;
		for(size_t i = 0; i < INDICES.size(); ++i)
		{
			if(Job.State() == IJob::STATE_ABORTED || !m_aTiles[i].Allocate(Width, Height, Source.m_Format))
				return false;
			auto &Tile = m_aTiles[i].Image();
			Tile.CopyRectFrom(Source, (INDICES[i] % 16) * Width, (INDICES[i] / 16) * Height, Width, Height, 0, 0);
			if(Tile.m_Format != CImageInfo::FORMAT_RGBA)
				(void)ConvertToRgba(Tile);
		}
		return Job.State() != IJob::STATE_ABORTED;
	}

	// 拒收时保留当前像素和已经交出的槽位。取消时调用方负责清理已提交的前缀。
	EQmMapPreviewUpload Upload(IGraphics &Graphics, const char *pPath, IGraphics::CTextureHandle (&aTextures)[INDICES.size()])
	{
		for(; m_Next < INDICES.size(); ++m_Next)
		{
			const auto Result = QmUploadMapPreviewImage(Graphics, m_aTiles[m_Next].Image(), 2, pPath, aTextures[m_Next]);
			if(Result != EQmMapPreviewUpload::COMPLETE)
				return Result;
			if(!aTextures[m_Next].IsValid() || aTextures[m_Next].IsNullTexture())
				return EQmMapPreviewUpload::DISCARDED;
		}
		return EQmMapPreviewUpload::COMPLETE;
	}
};

#endif
