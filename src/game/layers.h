/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_LAYERS_H
#define GAME_LAYERS_H

#include <functional>

class CMapLoadTask;
class IMap;

class CMapItemGroup;
class CMapItemLayer;
class CMapItemLayerTilemap;

class CLayers
{
	// 只有文件所有权一起移动时，才允许在保留图层指针的情况下替换地图接口。
	friend class CMap;

public:
	CLayers();
	void Init(IMap *pMap, bool GameOnly, bool InitializeTilemapSkip = true, bool DeferDesignTileSkips = false);
	// 后台只准备游戏层，装饰层由接收端按需处理。取消只影响尚未发布的候选。
	bool InitForTransfer(IMap *pMap, bool GameOnly, const std::function<bool()> &Cancelled);
	CMapLoadTask PrepareGameTileSkips();
	CMapLoadTask PrepareDesignTileSkips();
	void Unload();

	int NumGroups() const { return m_GroupsNum; }
	int NumLayers() const { return m_LayersNum; }
	IMap *Map() const { return m_pMap; }
	CMapItemGroup *GameGroup() const { return m_pGameGroup; }
	CMapItemLayerTilemap *GameLayer() const { return m_pGameLayer; }
	CMapItemGroup *GetGroup(int Index) const;
	CMapItemLayer *GetLayer(int Index) const;

	// DDRace

	CMapItemLayerTilemap *TeleLayer() const { return m_pTeleLayer; }
	CMapItemLayerTilemap *SpeedupLayer() const { return m_pSpeedupLayer; }
	CMapItemLayerTilemap *FrontLayer() const { return m_pFrontLayer; }
	CMapItemLayerTilemap *SwitchLayer() const { return m_pSwitchLayer; }
	CMapItemLayerTilemap *TuneLayer() const { return m_pTuneLayer; }

private:
	bool BindLayers(IMap *pMap, bool GameOnly, const std::function<bool()> &Cancelled);

	int m_GroupsNum;
	int m_GroupsStart;
	int m_LayersNum;
	int m_LayersStart;

	CMapItemGroup *m_pGameGroup;
	CMapItemLayerTilemap *m_pGameLayer;
	IMap *m_pMap;

	CMapItemLayerTilemap *m_pTeleLayer;
	CMapItemLayerTilemap *m_pSpeedupLayer;
	CMapItemLayerTilemap *m_pFrontLayer;
	CMapItemLayerTilemap *m_pSwitchLayer;
	CMapItemLayerTilemap *m_pTuneLayer;

	CMapLoadTask InitTilemapSkip(bool Game, bool Design);
};

#endif
