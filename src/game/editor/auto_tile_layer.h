#ifndef GAME_EDITOR_AUTO_TILE_LAYER_H
#define GAME_EDITOR_AUTO_TILE_LAYER_H

#include "auto_tile.h"

#include <memory>

class CEditorImage;
class CEditorMap;
class CLayerGroup;
class CLayerTiles;

namespace EditorAutoTile
{
	// 关联由作品层持有，不以组号、层号或图片下标识别，重排图层不会误写其他图层。
	struct SLink
	{
		std::weak_ptr<CLayerTiles> m_pSource;
		std::weak_ptr<CEditorImage> m_pImage;
		int m_TextureId = -1;
		uint32_t m_Generation = 0;
		bool m_Follow = false;
		SPlan m_Plan;

		bool Usable(const CLayerGroup &Group, const CLayerTiles &Target) const;
	};

	bool Ready(const CEditorImage &Image);
	bool CanUse(const CEditorMap &Map, const std::shared_ptr<CLayerTiles> &pSource);
	// 成功返回空指针，失败时不发布半张图或部分图层。
	const char *Generate(CEditorMap &Map, const std::shared_ptr<CLayerTiles> &pSource, const std::shared_ptr<CEditorImage> &pImage, const SRecipe &Recipe, bool Follow);
	void SyncFollowers(CLayerGroup &Group);
}

#endif
