#ifndef GAME_MAP_MAP_RENDERER_H
#define GAME_MAP_MAP_RENDERER_H

#include <engine/map.h>

#include <game/layers.h>
#include <game/map/envelope_manager.h>
#include <game/map/render_component.h>
#include <game/map/render_layer.h>

#include <memory>
#include <optional>
#include <vector>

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

	// 只索引已完成准备的图层。空区间和调试用空槽不要求额外的指针表。
	struct SLayerRange
	{
		size_t m_First = 0;
		size_t m_End = 0;

		void Include(size_t Index)
		{
			if(m_First == m_End)
				m_First = Index;
			m_End = Index + 1;
		}
	};
	struct SRenderGroup
	{
		CRenderLayerGroup m_View;
		SLayerRange m_All;
		SLayerRange m_Design;
		SLayerRange m_Entities;
	};
	std::vector<SRenderGroup> m_vGroups;
	std::vector<std::unique_ptr<CRenderLayer>> m_vpRenderLayers;
	// 游戏组可能跨越两个通道，分别记录组范围和组内的图层分界。
	SLayerRange m_BackgroundGroups;
	SLayerRange m_ForegroundGroups;
	size_t m_NumBackgroundLayers = 0;
	std::optional<size_t> m_FirstWorldTile;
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
	int m_LayersStart = 0;
	int m_LoadTotalWork = 0;
	int m_LoadCompletedWork = 0;
	bool m_LoadPassedGameLayer = false;
	bool m_LoadFinished = true;
};

#endif
