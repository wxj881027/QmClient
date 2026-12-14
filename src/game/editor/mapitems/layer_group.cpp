#include "layer_group.h"

#include <base/math.h>

#include <engine/shared/config.h>

#include <game/editor/editor.h>
#include <game/map/render_screen.h>

#include <array>

CLayerGroup::CLayerGroup(CEditorMap *pMap) :
	CMapObject(pMap)
{
	m_vpLayers.clear();
	m_aName[0] = 0;
	m_Visible = true;
	m_Collapse = false;
	m_GameGroup = false;
	m_OffsetX = 0;
	m_OffsetY = 0;
	m_ParallaxX = 100;
	m_ParallaxY = 100;

	m_UseClipping = 0;
	m_ClipX = 0;
	m_ClipY = 0;
	m_ClipW = 0;
	m_ClipH = 0;
}

void CLayerGroup::OnAttach(CEditorMap *pMap)
{
	CMapObject::OnAttach(pMap);
	for(const auto &pLayer : m_vpLayers)
	{
		pLayer->OnAttach(pMap);
	}
}

void CLayerGroup::Convert(CUIRect *pRect) const
{
	pRect->x += m_OffsetX;
	pRect->y += m_OffsetY;
}

void CLayerGroup::Mapping(float *pPoints) const
{
	float NormalParallaxZoom = std::clamp((double)(std::max(m_ParallaxX, m_ParallaxY)), 0., 100.);
	float ParallaxZoom = Editor()->Map()->m_PreviewZoom ? NormalParallaxZoom : 100.0f;

	Graphics()->MapScreenToWorld(
		Editor()->MapView()->GetWorldOffset().x, Editor()->MapView()->GetWorldOffset().y,
		m_ParallaxX, m_ParallaxY, ParallaxZoom, m_OffsetX, m_OffsetY,
		Graphics()->ScreenAspect(), Editor()->MapView()->GetWorldZoom(), pPoints);

	pPoints[0] += Editor()->MapView()->GetEditorOffset().x;
	pPoints[1] += Editor()->MapView()->GetEditorOffset().y;
	pPoints[2] += Editor()->MapView()->GetEditorOffset().x;
	pPoints[3] += Editor()->MapView()->GetEditorOffset().y;
}

void CLayerGroup::MapScreen()
{
	float aPoints[4];
	Mapping(aPoints);
	Graphics()->MapScreen(aPoints[0], aPoints[1], aPoints[2], aPoints[3]);
}

void CLayerGroup::Render(const CEditorMap *pRenderMap, const EditorWorkspace::CLayerFilter *pFilter)
{
	MapScreen();

	if(m_UseClipping)
	{
		std::array<float, 4> aPoints;
		Map()->m_pGameGroup->Mapping(aPoints.data());
		const auto Clip = MapRenderScreen::GroupClip(aPoints, Graphics()->ScreenWidth(), Graphics()->ScreenHeight(),
			{m_ClipX, m_ClipY, m_ClipW, m_ClipH});
		if(!Clip)
			return;
		Graphics()->ClipEnable(Clip->m_X, Clip->m_Y, Clip->m_Width, Clip->m_Height);
	}

	for(size_t i = 0; i < m_vpLayers.size(); ++i)
	{
		const auto &pLayer = m_vpLayers[i];
		if(pLayer->m_Visible && (!pFilter || pFilter->ShowLayer((int)i)))
		{
			if(pLayer->m_Type == LAYERTYPE_TILES)
			{
				std::shared_ptr<CLayerTiles> pTiles = std::static_pointer_cast<CLayerTiles>(pLayer);

				if(g_Config.m_EdShowIngameEntities &&
					pLayer->IsEntitiesLayer() &&
					(pLayer == Map()->m_pGameLayer || pLayer == Map()->m_pFrontLayer || pLayer == Map()->m_pSwitchLayer))
				{
					if(pLayer != Map()->m_pSwitchLayer)
						Editor()->RenderGameEntities(pTiles);
					Editor()->RenderSwitchEntities(pTiles);
				}

				if(pTiles->m_HasGame || pTiles->m_HasFront || pTiles->m_HasTele || pTiles->m_HasSpeedup || pTiles->m_HasTune || pTiles->m_HasSwitch)
					continue;
			}
			if(Editor()->Map()->m_ShowDetail || !(pLayer->m_Flags & LAYERFLAG_DETAIL))
				pLayer->Render(pRenderMap);
		}
	}

	for(size_t i = 0; i < m_vpLayers.size(); ++i)
	{
		const auto &pLayer = m_vpLayers[i];
		if(pLayer->m_Visible && pLayer->m_Type == LAYERTYPE_TILES && !pLayer->IsEntitiesLayer() && (!pFilter || pFilter->ShowLayer((int)i)))
		{
			std::shared_ptr<CLayerTiles> pTiles = std::static_pointer_cast<CLayerTiles>(pLayer);
			if(pTiles->m_HasGame || pTiles->m_HasFront || pTiles->m_HasTele || pTiles->m_HasSpeedup || pTiles->m_HasTune || pTiles->m_HasSwitch)
			{
				pLayer->Render(pRenderMap);
			}
		}
	}

	if(m_UseClipping)
		Graphics()->ClipDisable();
}

void CLayerGroup::AddLayer(const std::shared_ptr<CLayer> &pLayer)
{
	Map()->OnModify();
	m_vpLayers.push_back(pLayer);
}

void CLayerGroup::DeleteLayer(int Index)
{
	if(Index < 0 || Index >= (int)m_vpLayers.size())
		return;
	m_vpLayers.erase(m_vpLayers.begin() + Index);
	Map()->OnModify();
}

void CLayerGroup::DuplicateLayer(int Index)
{
	if(Index < 0 || Index >= (int)m_vpLayers.size())
		return;

	std::shared_ptr<CLayer> pDup = m_vpLayers[Index]->Duplicate();
	m_vpLayers.insert(m_vpLayers.begin() + Index + 1, pDup);

	Map()->OnModify();
}

void CLayerGroup::GetSize(float *pWidth, float *pHeight) const
{
	*pWidth = 0.0f;
	*pHeight = 0.0f;
	for(const auto &pLayer : m_vpLayers)
	{
		float LayerWidth, LayerHeight;
		pLayer->GetSize(&LayerWidth, &LayerHeight);
		*pWidth = std::max(*pWidth, LayerWidth);
		*pHeight = std::max(*pHeight, LayerHeight);
	}
}

int CLayerGroup::MoveLayer(int IndexFrom, int IndexTo)
{
	if(IndexFrom < 0 || IndexFrom >= (int)m_vpLayers.size())
		return IndexFrom;
	if(IndexTo < 0 || IndexTo >= (int)m_vpLayers.size())
		return IndexFrom;
	if(IndexFrom == IndexTo)
		return IndexFrom;
	Map()->OnModify();
	auto pMovedLayer = m_vpLayers[IndexFrom];
	m_vpLayers.erase(m_vpLayers.begin() + IndexFrom);
	m_vpLayers.insert(m_vpLayers.begin() + IndexTo, pMovedLayer);
	return IndexTo;
}

bool CLayerGroup::IsEmpty() const
{
	return m_vpLayers.empty();
}

void CLayerGroup::Clear()
{
	m_vpLayers.clear();
}

void CLayerGroup::ModifyImageIndex(const FIndexModifyFunction &IndexModifyFunction)
{
	for(auto &pLayer : m_vpLayers)
	{
		pLayer->ModifyImageIndex(IndexModifyFunction);
	}
}

void CLayerGroup::ModifyEnvelopeIndex(const FIndexModifyFunction &IndexModifyFunction)
{
	for(auto &pLayer : m_vpLayers)
	{
		pLayer->ModifyEnvelopeIndex(IndexModifyFunction);
	}
}

void CLayerGroup::ModifySoundIndex(const FIndexModifyFunction &IndexModifyFunction)
{
	for(auto &pLayer : m_vpLayers)
	{
		pLayer->ModifySoundIndex(IndexModifyFunction);
	}
}
