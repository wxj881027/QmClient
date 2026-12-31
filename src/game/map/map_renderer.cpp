#include "map_renderer.h"

#include "render_screen.h"

#include <base/log.h>

#include <game/map/envelope_manager.h>
#include <game/map/map_render_items.h>

#include <algorithm>

const int LAYER_DEFAULT_TILESET = -1;

void CMapRenderer::Clear()
{
	m_LayerTask = {};
	if(m_pPreparingLayer)
	{
		m_pPreparingLayer->Unload();
		m_pPreparingLayer.reset();
	}
	for(auto &pLayer : m_vpRenderLayers)
		if(pLayer)
			pLayer->Unload();
	// 全部卸载成功后才释放数组，失败时保留原来的重试路径。
	std::vector<SRenderGroup>().swap(m_vGroups);
	std::vector<std::unique_ptr<CRenderLayer>>().swap(m_vpRenderLayers);
	m_pSharedSurfaceTopology.reset();
	m_BackgroundGroups = {};
	m_ForegroundGroups = {};
	m_NumBackgroundLayers = 0;
	m_FirstWorldTile.reset();
	m_LayersStart = 0;
	m_pSurfaceGame = nullptr;
	m_pSurfaceFront = nullptr;
	m_pLoadEnvelopeManager.reset();
	m_pLoadLayers = nullptr;
	m_pLoadImages = nullptr;
	m_LoadCallback.reset();
	m_GameGroupId = -1;
	m_GameLayerId = -1;
	m_LoadFinished = true;
}

void CMapRenderer::BeginLoad(ERenderType Type, CLayers *pLayers, IMapImages *pMapImages, const IEnvelopeEval *pEnvelopeEval, std::optional<FCallbackMapRendererInit> CallbackMapRendererInitOptional)
{
	Clear();
	m_LoadType = Type;
	m_pLoadLayers = pLayers;
	m_pLoadImages = pMapImages;
	m_pLoadEnvelopeManager = std::make_shared<CEnvelopeManager>(pEnvelopeEval, pLayers->Map());
	m_LoadCallback = std::move(CallbackMapRendererInitOptional);
	m_LoadGroupId = 0;
	m_LoadLayerId = 0;
	m_LoadCompletedWork = 0;
	m_LoadPassedGameLayer = false;
	m_LoadFinished = false;

	m_LoadTotalWork = 0;
	bool CountPassedGameLayer = false;
	for(int GroupId = 0; GroupId < pLayers->NumGroups(); ++GroupId)
	{
		CMapItemGroup *pGroup = pLayers->GetGroup(GroupId);
		for(int LayerId = 0; LayerId < pGroup->m_NumLayers; ++LayerId)
		{
			const int LayerType = GetLayerType(pLayers->GetLayer(pGroup->m_StartLayer + LayerId));
			if(LayerType == LAYER_GAME && m_GameGroupId < 0)
			{
				m_GameGroupId = GroupId;
				m_GameLayerId = LayerId;
			}
			CountPassedGameLayer |= LayerType == LAYER_GAME;
			if((Type == ERenderType::RENDERTYPE_BACKGROUND || Type == ERenderType::RENDERTYPE_BACKGROUND_FORCE) && CountPassedGameLayer)
				break;
			if(Type == ERenderType::RENDERTYPE_FOREGROUND && !CountPassedGameLayer)
				continue;
			++m_LoadTotalWork;
		}
		if((Type == ERenderType::RENDERTYPE_BACKGROUND || Type == ERenderType::RENDERTYPE_BACKGROUND_FORCE) && CountPassedGameLayer)
			break;
	}
	if(pLayers->Map() && m_LoadTotalWork > 0)
	{
		int LayersCount = 0;
		pLayers->Map()->GetType(MAPITEMTYPE_LAYER, &m_LayersStart, &LayersCount);
		if(LayersCount > 0)
			m_vpRenderLayers.reserve(std::min(m_LoadTotalWork, LayersCount));
		m_vGroups.reserve(std::min(m_LoadTotalWork, pLayers->NumGroups()));
	}
	if(m_LoadTotalWork == 0 && m_LoadCallback.has_value())
		(*m_LoadCallback)(1, 1);
}

void CMapRenderer::LoadStep(int MaxLayers, CMapLoadTask::TClock::time_point Deadline, SLoadProfile *pProfile)
{
	if(m_LoadFinished || m_pLoadLayers == nullptr)
		return;
	if(m_pLoadLayers->Map() == nullptr)
	{
		m_LoadFinished = true;
		return;
	}

	MaxLayers = std::max(MaxLayers, 1);
	int ProcessedLayers = 0;
	// 首轮至少推进一个位置，后续扫描都检查截止时间。
	for(bool WithinDeadline = true;
		WithinDeadline && ProcessedLayers < MaxLayers && m_LoadGroupId < m_pLoadLayers->NumGroups();
		WithinDeadline = Deadline == CMapLoadTask::TClock::time_point::max() || CMapLoadTask::TClock::now() < Deadline)
	{
		CMapItemGroup *pGroup = m_pLoadLayers->GetGroup(m_LoadGroupId);
		if(pGroup == nullptr || m_LoadLayerId >= pGroup->m_NumLayers)
		{
			++m_LoadGroupId;
			m_LoadLayerId = 0;
			continue;
		}

		if(!m_pPreparingLayer)
		{
			CMapItemLayer *pLayer = m_pLoadLayers->GetLayer(pGroup->m_StartLayer + m_LoadLayerId);
			const int LayerType = GetLayerType(pLayer);
			m_LoadPassedGameLayer |= LayerType == LAYER_GAME;
			if((m_LoadType == ERenderType::RENDERTYPE_BACKGROUND_FORCE || m_LoadType == ERenderType::RENDERTYPE_BACKGROUND) && m_LoadPassedGameLayer)
			{
				m_LoadFinished = true;
				return;
			}
			if(m_LoadType == ERenderType::RENDERTYPE_FOREGROUND && !m_LoadPassedGameLayer)
			{
				++m_LoadLayerId;
				++ProcessedLayers;
				continue;
			}

			if(m_vGroups.empty() || m_vGroups.back().m_View.GetGroup() != m_LoadGroupId)
			{
				m_vGroups.push_back({CRenderLayerGroup(m_LoadGroupId, pGroup), {}, {}, {}});
				m_vGroups.back().m_View.CRenderComponent::OnInit(this);
			}

			std::unique_ptr<CRenderLayer> pRenderLayer;
			if(pLayer->m_Type == LAYERTYPE_TILES)
			{
				CMapItemLayerTilemap *pTileLayer = (CMapItemLayerTilemap *)pLayer;
				switch(LayerType)
				{
				case LAYER_DEFAULT_TILESET: pRenderLayer = std::make_unique<CRenderLayerTile>(m_LoadGroupId, m_LoadLayerId, pLayer->m_Flags, pTileLayer); break;
				case LAYER_GAME:
				{
					auto pGame = std::make_unique<CRenderLayerEntityGame>(m_LoadGroupId, m_LoadLayerId, pLayer->m_Flags, pTileLayer);
					if(pTileLayer == m_pLoadLayers->GameLayer() && m_LoadGroupId == m_GameGroupId && m_LoadLayerId == m_GameLayerId)
					{
						pGame->SetProceduralSurfaceTele(m_pLoadLayers->TeleLayer());
						for(int LayerId = m_LoadLayerId + 1; LayerId < pGroup->m_NumLayers; ++LayerId)
						{
							const CMapItemLayer *pPeerLayer = m_pLoadLayers->GetLayer(pGroup->m_StartLayer + LayerId);
							const auto *pFrontItem = m_pLoadLayers->FrontLayer();
							if(pFrontItem && pPeerLayer == &pFrontItem->m_Layer && GetLayerType(pPeerLayer) == LAYER_FRONT)
							{
								pGame->SetProceduralSurfacePeer(m_pLoadLayers->FrontLayer());
								if(pFrontItem->m_Width == pTileLayer->m_Width && pFrontItem->m_Height == pTileLayer->m_Height)
								{
									m_pSharedSurfaceTopology = std::make_shared<CRenderLayerEntityBase::SSharedSurfaceTopology>();
									pGame->SetSharedSurfaceTopology(m_pSharedSurfaceTopology);
								}
								break;
							}
						}
					}
					pRenderLayer = std::move(pGame);
					break;
				}
				case LAYER_FRONT:
				{
					auto pFront = std::make_unique<CRenderLayerEntityFront>(m_LoadGroupId, m_LoadLayerId, pLayer->m_Flags, pTileLayer);
					if(m_LoadGroupId == m_GameGroupId && m_LoadLayerId > m_GameLayerId && pTileLayer == m_pLoadLayers->FrontLayer())
					{
						pFront->SetProceduralSurfaceTele(m_pLoadLayers->TeleLayer());
						pFront->SetProceduralSurfacePeer(m_pLoadLayers->GameLayer());
						pFront->SetSharedSurfaceTopology(m_pSharedSurfaceTopology);
					}
					pRenderLayer = std::move(pFront);
					break;
				}
				case LAYER_TELE:
				{
					auto pTele = std::make_unique<CRenderLayerEntityTele>(m_LoadGroupId, m_LoadLayerId, pLayer->m_Flags, pTileLayer);
					if(m_LoadGroupId == m_GameGroupId && pTileLayer == m_pLoadLayers->TeleLayer())
						pTele->SetProceduralSurfacePeers(m_pLoadLayers->GameLayer(), m_pLoadLayers->FrontLayer());
					pRenderLayer = std::move(pTele);
					break;
				}
				case LAYER_SPEEDUP: pRenderLayer = std::make_unique<CRenderLayerEntitySpeedup>(m_LoadGroupId, m_LoadLayerId, pLayer->m_Flags, pTileLayer); break;
				case LAYER_SWITCH: pRenderLayer = std::make_unique<CRenderLayerEntitySwitch>(m_LoadGroupId, m_LoadLayerId, pLayer->m_Flags, pTileLayer); break;
				case LAYER_TUNE: pRenderLayer = std::make_unique<CRenderLayerEntityTune>(m_LoadGroupId, m_LoadLayerId, pLayer->m_Flags, pTileLayer); break;
				default: dbg_assert_failed("Unknown LayerType %d", LayerType);
				}
			}
			else if(pLayer->m_Type == LAYERTYPE_QUADS)
			{
				auto *pQuadLayer = MapRenderItems::QuadLayer(*m_pLoadLayers->Map(), m_LayersStart + pGroup->m_StartLayer + m_LoadLayerId);
				if(pQuadLayer != nullptr)
					pRenderLayer = std::make_unique<CRenderLayerQuads>(m_LoadGroupId, m_LoadLayerId, pLayer->m_Flags, pQuadLayer);
			}
			if(pRenderLayer)
			{
				pRenderLayer->OnInit(Graphics(), TextRender(), RenderMap(), m_pLoadEnvelopeManager, m_pLoadLayers->Map(), m_pLoadImages, m_TileAndQuadBuffering);
				if(pRenderLayer->IsValid())
				{
					if(!m_FirstWorldTile && pLayer->m_Type == LAYERTYPE_TILES && pGroup->m_ParallaxX == 100 && pGroup->m_ParallaxY == 100)
						m_FirstWorldTile = m_vpRenderLayers.size();
					m_LayerTask = pRenderLayer->Prepare();
					m_pPreparingLayer = std::move(pRenderLayer);
				}
				else
				{
					log_debug("map_renderer", "Ignoring invalid group %d layer %d", m_LoadGroupId, m_LoadLayerId);
				}
			}
		}
		if(m_pPreparingLayer)
		{
			// 图层 OnInit 里的同步解析（quad 数据换序、大对象构造）是独立单元。
			// 如果它已经吃满本次切片，先返回，别把 Prepare 的首段压进同一帧。
			if(Deadline != CMapLoadTask::TClock::time_point::max() && CMapLoadTask::TClock::now() >= Deadline)
				return;
			if(pProfile)
			{
				const CMapItemLayer *pLayer = m_pLoadLayers->GetLayer(pGroup->m_StartLayer + m_LoadLayerId);
				pProfile->m_Group = m_LoadGroupId;
				pProfile->m_Layer = m_LoadLayerId;
				pProfile->m_Type = pLayer->m_Type;
				if(pLayer->m_Type == LAYERTYPE_TILES)
				{
					const auto *pTiles = reinterpret_cast<const CMapItemLayerTilemap *>(pLayer);
					pProfile->m_Width = pTiles->m_Width;
					pProfile->m_Height = pTiles->m_Height;
				}
				else if(pLayer->m_Type == LAYERTYPE_QUADS)
					pProfile->m_Quads = reinterpret_cast<const CMapItemLayerQuads *>(pLayer)->m_NumQuads;
			}
			if(Deadline == CMapLoadTask::TClock::time_point::max())
				m_LayerTask.Finish();
			else if(!m_LayerTask.RunUntil(Deadline))
				return;

			m_LayerTask = {};
			if(m_pSharedSurfaceTopology && m_LoadGroupId == m_GameGroupId)
			{
				const auto *pLayer = m_pLoadLayers->GetLayer(pGroup->m_StartLayer + m_LoadLayerId);
				if(m_LoadLayerId == m_GameLayerId && GetLayerType(pLayer) == LAYER_GAME)
					m_pSurfaceGame = static_cast<CRenderLayerEntityGame *>(m_pPreparingLayer.get());
				const auto *pFront = m_pLoadLayers->FrontLayer();
				if(m_LoadLayerId > m_GameLayerId && pFront && pLayer == &pFront->m_Layer && GetLayerType(pLayer) == LAYER_FRONT)
					m_pSurfaceFront = static_cast<CRenderLayerEntityFront *>(m_pPreparingLayer.get());
			}
			if(pProfile)
				pProfile->m_Complete = true;
		}

		// 无绘制内容的位置只保留空槽，调试裁剪叠加仍能按原始图层顺序显示。
		const size_t Index = m_vpRenderLayers.size();
		m_vpRenderLayers.push_back(std::move(m_pPreparingLayer));
		auto &Group = m_vGroups.back();
		Group.m_All.Include(Index);
		(m_LoadPassedGameLayer ? m_ForegroundGroups : m_BackgroundGroups).Include(m_vGroups.size() - 1);
		if(!m_LoadPassedGameLayer)
			m_NumBackgroundLayers = Index + 1;
		if(const auto &pLayer = m_vpRenderLayers.back())
			(pLayer->IsDesignLayer() ? Group.m_Design : Group.m_Entities).Include(Index);
		++m_LoadLayerId;
		++m_LoadCompletedWork;
		if(m_LoadCallback.has_value())
			(*m_LoadCallback)(m_LoadCompletedWork, m_LoadTotalWork);
		++ProcessedLayers;
	}

	if(m_LoadGroupId >= m_pLoadLayers->NumGroups())
	{
		m_LoadFinished = true;
	}
}

void CMapRenderer::Load(ERenderType Type, CLayers *pLayers, IMapImages *pMapImages, const IEnvelopeEval *pEnvelopeEval, std::optional<FCallbackMapRendererInit> CallbackMapRendererInitOptional, bool TileAndQuadBuffering)
{
	m_TileAndQuadBuffering = TileAndQuadBuffering;
	BeginLoad(Type, pLayers, pMapImages, pEnvelopeEval, std::move(CallbackMapRendererInitOptional));
	while(!IsLoadFinished())
		LoadStep(64);
}

void CMapRenderer::Render(const CRenderLayerParams &Params, const std::function<void()> &BeforeWorldTiles)
{
	std::array<float, 4> aRestoreScreen;
	Graphics()->GetScreen(&aRestoreScreen[0], &aRestoreScreen[1], &aRestoreScreen[2], &aRestoreScreen[3]);

	std::array<float, 4> aInterface;
	auto UpdateInterface = [&] {
		Graphics()->MapScreenToWorld(Params.m_Center.x, Params.m_Center.y, 100.0f, 100.0f, 100.0f,
			0, 0, Graphics()->GameScreenAspect(), Params.m_Zoom, aInterface.data());
	};
	UpdateInterface();
	// 同一份完整地图可在主视图、小窗和预览中切换通道。只复用层序，投影和裁剪仍取当前相机。
	const bool Foreground = Params.m_RenderType == RENDERTYPE_FOREGROUND;
	const bool FullDesign = Params.m_RenderType == RENDERTYPE_FULL_DESIGN;
	const bool ForceBackground = Params.m_RenderType == RENDERTYPE_BACKGROUND_FORCE;
	const size_t PassFirst = Foreground ? m_NumBackgroundLayers : 0;
	const size_t PassEnd = (FullDesign || Foreground) ? m_vpRenderLayers.size() : m_NumBackgroundLayers;
	const bool Design = Params.m_EntityOverlayVal != 100 || ForceBackground;
	const bool Entities = Params.m_EntityOverlayVal && !FullDesign && !ForceBackground;
	bool DrewBeforeTiles = false;
	bool DeferredGameOutlines = false;
	const SLayerRange Groups = (FullDesign || Params.m_DebugRenderGroupClips) ?
					   SLayerRange{0, m_vGroups.size()} :
					   (Foreground ? m_ForegroundGroups : m_BackgroundGroups);
	for(size_t GroupIndex = Groups.m_First; GroupIndex < Groups.m_End; ++GroupIndex)
	{
		auto &Group = m_vGroups[GroupIndex];
		const size_t First = std::max(Group.m_All.m_First, PassFirst);
		const size_t End = std::min(Group.m_All.m_End, PassEnd);
		const bool HasCallback = BeforeWorldTiles && m_FirstWorldTile && *m_FirstWorldTile >= First && *m_FirstWorldTile < End;
		SLayerRange Range = Group.m_All;
		bool Visible = false;
		if(!Params.m_DebugRenderGroupClips)
		{
			// 首个世界图块即使被隐藏，也要保留它前面的插入点。
			if(!HasCallback)
			{
				if(!Design && !Entities)
					continue;
				if(!Design || !Entities)
					Range = Design ? Group.m_Design : Group.m_Entities;
			}
			Range.m_First = std::max(Range.m_First, First);
			Range.m_End = std::min(Range.m_End, End);
			if(Range.m_First >= Range.m_End)
				continue;
			Visible = Group.m_View.ApplyView(Params, aInterface);
			if(!Visible && !HasCallback)
				continue;
		}
		for(size_t i = Range.m_First; i < Range.m_End; ++i)
		{
			// 调试模式在所有原始位置叠加裁剪框，包括空槽和当前通道之外的图层。
			if(Params.m_DebugRenderGroupClips)
			{
				Visible = Group.m_View.DoRender(Params) && Group.m_View.ApplyView(Params, aInterface);
				if(i < First || i >= End)
					continue;
			}
			const auto &pRenderLayer = m_vpRenderLayers[i];
			if(!pRenderLayer)
				continue;

			if(HasCallback && i == *m_FirstWorldTile)
			{
				Graphics()->ClipDisable();
				Graphics()->MapScreenToGameInterface(Params.m_Center.x, Params.m_Center.y, Params.m_Zoom);
				BeforeWorldTiles();
				DrewBeforeTiles = true;
				UpdateInterface();
				Visible = Group.m_View.ApplyView(Params, aInterface);
			}
			if(!Visible)
				continue;

			if(!pRenderLayer->DoRender(Params))
				continue;
			if(pRenderLayer.get() == m_pSurfaceGame && m_pSurfaceFront &&
				MapRenderLayerInPass(Params.m_RenderType, m_pSurfaceFront->GetGroup(), m_pSurfaceFront->GetLayer(), m_GameGroupId, m_GameLayerId) &&
				m_pSurfaceFront->DoRender(Params))
			{
				CRenderLayerParams FillParams = Params;
				FillParams.m_DeferEntitySurfaceOutlines = true;
				pRenderLayer->Render(FillParams);
				DeferredGameOutlines = true;
			}
			else
			{
				if(DeferredGameOutlines && pRenderLayer.get() == m_pSurfaceFront)
				{
					CRenderLayerParams FillParams = Params;
					FillParams.m_DeferEntitySurfaceOutlines = true;
					pRenderLayer->Render(FillParams);
					m_pSurfaceGame->RenderSurfaceOutlines(Params);
					m_pSurfaceFront->RenderSurfaceOutlines(Params);
					DeferredGameOutlines = false;
				}
				else
					pRenderLayer->Render(Params);
			}
		}
	}

	// Reset clip from last group
	Graphics()->ClipDisable();

	if(BeforeWorldTiles && !DrewBeforeTiles)
	{
		Graphics()->MapScreenToGameInterface(Params.m_Center.x, Params.m_Center.y, Params.m_Zoom);
		BeforeWorldTiles();
		UpdateInterface();
	}

	if(Params.m_RenderType == ERenderType::RENDERTYPE_BACKGROUND || Params.m_RenderType == ERenderType::RENDERTYPE_BACKGROUND_FORCE)
	{
		if(MapRenderScreen::IsValidScreen(aInterface))
			aRestoreScreen = aInterface;
	}
	// 背景目标无效时回到进入渲染器时的有效视口，避免收尾再次发布坏投影。
	if(MapRenderScreen::IsValidScreen(aRestoreScreen))
		Graphics()->MapScreen(aRestoreScreen[0], aRestoreScreen[1], aRestoreScreen[2], aRestoreScreen[3]);
}

int CMapRenderer::GetLayerType(const CMapItemLayer *pLayer) const
{
	if(pLayer->m_Type != LAYERTYPE_TILES)
		return LAYER_DEFAULT_TILESET;

	const int Flags = reinterpret_cast<const CMapItemLayerTilemap *>(pLayer)->m_Flags;
	if(Flags & TILESLAYERFLAG_GAME)
		return LAYER_GAME;
	else if(Flags & TILESLAYERFLAG_FRONT)
		return LAYER_FRONT;
	else if(Flags & TILESLAYERFLAG_SWITCH)
		return LAYER_SWITCH;
	else if(Flags & TILESLAYERFLAG_TELE)
		return LAYER_TELE;
	else if(Flags & TILESLAYERFLAG_SPEEDUP)
		return LAYER_SPEEDUP;
	else if(Flags & TILESLAYERFLAG_TUNE)
		return LAYER_TUNE;
	return LAYER_DEFAULT_TILESET;
}
