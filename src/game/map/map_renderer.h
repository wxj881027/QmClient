#ifndef GAME_MAP_MAP_RENDERER_H
#define GAME_MAP_MAP_RENDERER_H

#include <engine/map.h>

#include <game/layers.h>
#include <game/map/envelope_manager.h>
#include <game/map/render_component.h>
#include <game/map/render_layer.h>

#include <memory>

typedef std::function<void(int Completed, int Total)> FCallbackMapRendererInit;

class CMapRenderer : public CRenderComponent
{
public:
	CMapRenderer() = default;

	// 管理器由已加载图层共享，交换所属组件后只重绑求值器借用。
	void RebindEnvelopeEval(const IEnvelopeEval *pEnvelopeEval)
	{
		if(m_pLoadEnvelopeManager)
			m_pLoadEnvelopeManager->SetEnvelopeEval(pEnvelopeEval);
	}
	void Clear();
	void BeginLoad(ERenderType Type, CLayers *pLayers, IMapImages *pMapImages, const IEnvelopeEval *pEnvelopeEval, std::optional<FCallbackMapRendererInit> CallbackMapRendererInitOptional = std::nullopt);
	struct SLoadProfile
	{
		int m_Group = -1;
		int m_Layer = -1;
		int m_Type = -1;
		int m_Width = 0;
		int m_Height = 0;
		int m_Quads = 0;
		bool m_Complete = false;
	};

	void LoadStep(int MaxLayers = 1, CMapLoadTask::TClock::time_point Deadline = CMapLoadTask::TClock::time_point::max(), SLoadProfile *pProfile = nullptr);
	bool IsLoadFinished() const { return m_LoadFinished; }
	void Load(ERenderType Type, CLayers *pLayers, IMapImages *pMapImages, const IEnvelopeEval *pEnvelopeEval, std::optional<FCallbackMapRendererInit> CallbackMapRendererInitOptional, bool TileAndQuadBuffering = true);
	void Render(const CRenderLayerParams &Params, const std::function<void()> &BeforeWorldTiles = {});

private:
	int GetLayerType(const CMapItemLayer *pLayer) const;

	// 组只拥有投影与裁剪。成员在同一数组内按地图顺序连续存放。
	struct SRenderGroup
	{
		CRenderLayerGroup m_View;
		size_t m_First;
		size_t m_End;
	};
	std::vector<SRenderGroup> m_vGroups;
	std::vector<std::unique_ptr<CRenderLayer>> m_vpRenderLayers;
	const CRenderLayer *m_pFirstWorldTile = nullptr;
	CRenderLayerEntityGame *m_pSurfaceGame = nullptr;
	CRenderLayerEntityFront *m_pSurfaceFront = nullptr;
	ERenderType m_LoadType = ERenderType::RENDERTYPE_FULL_DESIGN;
	CLayers *m_pLoadLayers = nullptr;
	IMapImages *m_pLoadImages = nullptr;
	bool m_TileAndQuadBuffering = true;
	std::shared_ptr<CEnvelopeManager> m_pLoadEnvelopeManager;
	std::shared_ptr<CRenderLayerEntityBase::SSharedSurfaceTopology> m_pSharedSurfaceTopology;
	std::optional<FCallbackMapRendererInit> m_LoadCallback;
	std::unique_ptr<CRenderLayer> m_pPreparingLayer;
	CMapLoadTask m_LayerTask;
	int m_LoadGroupId = 0;
	int m_GameGroupId = -1;
	int m_GameLayerId = -1;
	int m_LoadLayerId = 0;
	int m_LoadTotalWork = 0;
	int m_LoadCompletedWork = 0;
	bool m_LoadPassedGameLayer = false;
	bool m_LoadFinished = true;
};

#endif
