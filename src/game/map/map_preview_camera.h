#ifndef GAME_MAP_MAP_PREVIEW_CAMERA_H
#define GAME_MAP_MAP_PREVIEW_CAMERA_H

#include <engine/map.h>

#include <game/layers.h>
#include <game/map/render_interfaces.h>
#include <game/mapitems.h>

#include <algorithm>
#include <optional>
#include <span>

// 优先普通出生点，其次队伍出生点和计时起点；不取全图平均，避免落在远处空白。
inline std::optional<vec2> QmBrowserMapPreviewFindStart(std::span<const CTile> Tiles, int Width, int Height)
{
	if(Width <= 0 || Height <= 0 || static_cast<size_t>(Width) * Height > Tiles.size())
		return std::nullopt;
	std::optional<vec2> TeamSpawn, Start;
	for(size_t Index = 0; Index < static_cast<size_t>(Width) * Height; ++Index)
	{
		const int Tile = Tiles[Index].m_Index;
		const vec2 Position((Index % Width) * 32.0f + 16.0f, (Index / Width) * 32.0f + 16.0f);
		if(Tile == ENTITY_OFFSET + ENTITY_SPAWN)
			return Position;
		if(!TeamSpawn && (Tile == ENTITY_OFFSET + ENTITY_SPAWN_RED || Tile == ENTITY_OFFSET + ENTITY_SPAWN_BLUE))
			TeamSpawn = Position;
		if(!Start && Tile == TILE_START)
			Start = Position;
	}
	return TeamSpawn ? TeamSpawn : Start;
}

namespace EntityBgPreview
{
	inline bool GameLayerHasTiles(IMap *pMap, const CLayers &Layers)
	{
		if(pMap == nullptr)
			return false;
		const auto *pGame = Layers.GameLayer();
		if(pGame == nullptr || pGame->m_Width <= 0 || pGame->m_Height <= 0 || pGame->m_Data < 0)
			return false;
		const auto *pTiles = static_cast<const CTile *>(pMap->GetData(pGame->m_Data));
		const int Size = pMap->GetDataSize(pGame->m_Data);
		if(pTiles == nullptr || Size <= 0)
			return false;
		const int64_t Count = (int64_t)pGame->m_Width * pGame->m_Height;
		if(Count <= 0 || Count > Size / (int)sizeof(CTile))
			return false;
		for(int64_t Index = 0; Index < Count; ++Index)
			if(pTiles[Index].m_Index != 0)
				return true;
		return false;
	}

	// 背景场景图（assets/entity_bg/*.map）只放一个空游戏层作边界标记，内容
	// 以原点为中心编排；普通可玩地图则取游戏层中心，避免把场景整体推离画面。
	// 有出生点的地图由加载任务提供 Start，优先使用 Start。
	inline vec2 ResolveCameraCenter(IMap *pMap, const CLayers &Layers)
	{
		if(!GameLayerHasTiles(pMap, Layers))
			return vec2(0.0f, 0.0f);
		const auto *pGame = Layers.GameLayer();
		return vec2(pGame->m_Width * 16.0f, pGame->m_Height * 16.0f);
	}

	struct SCoverCamera
	{
		vec2 m_Center;
		float m_Zoom;
	};

	// 上游 map_render.cpp 的取景范围是游戏层包围盒。这里优先用游戏层之前的
	// 设计组裁剪框：它既是地图作者实际设计的背景范围，也保证镜头落在裁剪框
	// 内部，不会因为实体背景组的裁剪把画面切掉一截。没有裁剪框时退回游戏层。
	inline bool ResolveDesignBounds(const CLayers &Layers, vec2 &Min, vec2 &Max)
	{
		vec2 ClipMin(1.0e30f, 1.0e30f);
		vec2 ClipMax(-1.0e30f, -1.0e30f);
		bool HaveClip = false;
		bool PassedGameLayer = false;
		for(int GroupId = 0; GroupId < Layers.NumGroups() && !PassedGameLayer; ++GroupId)
		{
			const CMapItemGroup *pGroup = Layers.GetGroup(GroupId);
			if(pGroup == nullptr)
				continue;
			for(int LayerId = 0; LayerId < pGroup->m_NumLayers; ++LayerId)
			{
				const CMapItemLayer *pLayer = Layers.GetLayer(pGroup->m_StartLayer + LayerId);
				if(pLayer == nullptr || pLayer->m_Type != LAYERTYPE_TILES)
					continue;
				const auto *pTileLayer = reinterpret_cast<const CMapItemLayerTilemap *>(pLayer);
				if(pTileLayer->m_Flags & TILESLAYERFLAG_GAME)
				{
					PassedGameLayer = true;
					break;
				}
			}
			if(PassedGameLayer)
				break;
			if(pGroup->m_Version >= 2 && pGroup->m_UseClipping && pGroup->m_ClipW > 0 && pGroup->m_ClipH > 0)
			{
				ClipMin.x = std::min(ClipMin.x, (float)pGroup->m_ClipX);
				ClipMin.y = std::min(ClipMin.y, (float)pGroup->m_ClipY);
				ClipMax.x = std::max(ClipMax.x, (float)pGroup->m_ClipX + (float)pGroup->m_ClipW);
				ClipMax.y = std::max(ClipMax.y, (float)pGroup->m_ClipY + (float)pGroup->m_ClipH);
				HaveClip = true;
			}
		}
		if(HaveClip)
		{
			Min = ClipMin;
			Max = ClipMax;
			return Max.x > Min.x && Max.y > Min.y;
		}

		const auto *pGame = Layers.GameLayer();
		if(pGame != nullptr && pGame->m_Width > 0 && pGame->m_Height > 0)
		{
			Min = vec2(0.0f, 0.0f);
			Max = vec2(pGame->m_Width * 32.0f, pGame->m_Height * 32.0f);
			return true;
		}
		return false;
	}

	// 背景预览不是整图缩略图：用 cover 取景铺满卡片，裁掉比例不一致的一边，
	// 而不是像上游工具那样 contain 留白。镜头中心取设计范围中心，缩放仍按
	// MapScreenToWorld 的视差语义参与后续渲染，背景会随镜头正常跟随。
	inline SCoverCamera ResolveCamera(IMap &Map, const CLayers &Layers, IGraphics &Graphics, float Aspect, std::optional<vec2> Start, ERenderType Type)
	{
		if(Type == RENDERTYPE_BACKGROUND_FORCE && Start)
			return {*Start, 1.0f};
		float BaseWidth, BaseHeight;
		Graphics.CalcScreenParams(Aspect, 1.0f, &BaseWidth, &BaseHeight);
		const auto *pGame = Layers.GameLayer();
		if(Type == RENDERTYPE_FULL_DESIGN && pGame && BaseWidth > 0 && BaseHeight > 0)
		{
			const vec2 Size(pGame->m_Width * 32.0f, pGame->m_Height * 32.0f);
			return {Size * 0.5f, std::max(Size.x / BaseWidth, Size.y / BaseHeight)};
		}
		vec2 Min, Max;
		if(BaseWidth <= 0 || BaseHeight <= 0 || !ResolveDesignBounds(Layers, Min, Max))
			return {ResolveCameraCenter(&Map, Layers), 1.0f};
		const vec2 BoundsSize = Max - Min;
		// 取较小比例是 cover：视口至少覆盖设计框的一边，另一边按比例裁切。
		const float Zoom = std::clamp(std::min(BoundsSize.x / BaseWidth, BoundsSize.y / BaseHeight) * 0.999f, 0.05f, 32.0f);
		return SCoverCamera{(Min + Max) * 0.5f, Zoom};
	}
}

#endif
