#include "moving_tiles.h"

#include <base/str.h>

#include <engine/graphics.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>

#include <game/client/components/qmclient/modes.h>
#include <game/client/gameclient.h>
#include <game/gamecore.h>
#include <game/map/map_render_items.h>
#include <game/map/qm_entity_overlay_build_plan.h>
#include <game/map/render_screen.h>

#include <algorithm>
#include <array>

namespace
{
	bool QuadLayerUsesMovingWaterImage(IMap *pMap, const CMapItemLayerQuads *pQuadLayer)
	{
		if(!pMap || !pQuadLayer)
			return false;
		int ImagesStart = 0;
		int ImagesNum = 0;
		pMap->GetType(MAPITEMTYPE_IMAGE, &ImagesStart, &ImagesNum);
		if(pQuadLayer->m_Image < 0 || pQuadLayer->m_Image >= ImagesNum)
			return false;
		const auto ImageItem = MapRenderItems::ReadImage(*pMap, ImagesStart + pQuadLayer->m_Image);
		if(!ImageItem)
			return false;
		const char *pImageName = pMap->GetDataString(ImageItem->m_ImageName);
		const bool IsMovingWater = QmIsMovingWaterImageName(pImageName);
		pMap->UnloadData(ImageItem->m_ImageName);
		return IsMovingWater;
	}

	ColorRGBA EntityColor(int Tile)
	{
		const auto Fill = [](unsigned Default, unsigned Custom) {
			return g_Config.m_QmEntityCustomColors ? color_cast<ColorRGBA>(ColorHSLA(Custom)) : ColorRGBA(Default);
		};
		switch(Tile)
		{
		case TILE_FREEZE: return Fill(0x5AA9E6, g_Config.m_QmEntityFreezeColor);
		case TILE_UNFREEZE: return Fill(0xE08A3C, g_Config.m_QmEntityUnfreezeColor);
		case TILE_DFREEZE: return Fill(0x6B5BD6, g_Config.m_QmEntityDeepFreezeColor);
		case TILE_DUNFREEZE: return Fill(0xD89A3C, g_Config.m_QmEntityDeepUnfreezeColor);
		case TILE_LFREEZE: return Fill(0x38B8BF, g_Config.m_QmEntityFreezeColor);
		case TILE_LUNFREEZE: return Fill(0xF2BD5C, g_Config.m_QmEntityUnfreezeColor);
		case TILE_DEATH: return Fill(0xD64545, g_Config.m_QmEntityDeathColor);
		case TILE_FINISH: return Fill(0xC9A227, g_Config.m_QmEntityFinishColor);
		case TILE_SOLID: return Fill(0x7296BC, g_Config.m_QmEntityWallColorSolid);
		case TILE_NOHOOK: return Fill(0x987854, g_Config.m_QmEntityWallColorNoHook);
		default: return ColorRGBA(0xB6B6B6u);
		}
	}

	bool Offscreen(const std::array<vec2, 4> &aPoints, const std::array<float, 4> &aScreen)
	{
		return std::all_of(aPoints.begin(), aPoints.end(), [&](vec2 P) { return P.x < aScreen[0]; }) ||
		       std::all_of(aPoints.begin(), aPoints.end(), [&](vec2 P) { return P.x > aScreen[2]; }) ||
		       std::all_of(aPoints.begin(), aPoints.end(), [&](vec2 P) { return P.y < aScreen[1]; }) ||
		       std::all_of(aPoints.begin(), aPoints.end(), [&](vec2 P) { return P.y > aScreen[3]; });
	}
}

bool CMovingTiles::ShouldRenderMovingWater() const
{
	if(Client()->State() != IClient::STATE_ONLINE)
		return false;

	const CServerInfo &ServerInfo = Client()->ServerInfo();
	const char *pServerInfoGameType = ServerInfo.m_aGameType;
	const char *pCommunityId = ServerInfo.m_aCommunityId;
	IServerBrowser *pServerBrowser = ServerBrowser();
	const NETADDR *pServerAddr = Client()->ServerAddress();
	const IServerBrowser::CServerEntry *pEntry = pServerBrowser && pServerAddr ? pServerBrowser->Find(*pServerAddr) : nullptr;
	if(pEntry)
	{
		if(!pServerInfoGameType || pServerInfoGameType[0] == '\0')
			pServerInfoGameType = pEntry->m_Info.m_aGameType;
		pCommunityId = pEntry->m_Info.m_aCommunityId;
	}
	else if(GameClient()->m_ConnectServerInfo)
	{
		if(!pServerInfoGameType || pServerInfoGameType[0] == '\0')
			pServerInfoGameType = GameClient()->m_ConnectServerInfo->m_aGameType;
		pCommunityId = GameClient()->m_ConnectServerInfo->m_aCommunityId;
	}

	const CCommunity *pCommunity = pServerBrowser && pCommunityId && pCommunityId[0] != '\0' ? pServerBrowser->Community(pCommunityId) : nullptr;
	return ShouldEnableQmMovingWaterTiles(GameClient()->m_GameInfo.m_aGameType, pServerInfoGameType, pCommunityId, pCommunity ? pCommunity->Name() : nullptr);
}

void CMovingTiles::Reset()
{
	m_MapPreparation.Reset();
	m_Ready = false;
	m_HasRequiresMovingWaterQuads = false;
	m_vBackground.clear();
	m_vForeground.clear();
	m_Animation = {};
}

void CMovingTiles::OnStateChange(int NewState, int OldState)
{
	if(NewState != OldState && NewState != IClient::STATE_ONLINE)
	{
		Reset();
		ClearViewPlaybackTime();
	}
}

void CMovingTiles::OnMapLoad()
{
	Reset();
	ClearViewPlaybackTime();
}

CMapLoadTask CMovingTiles::PrepareMap()
{
	IMap *pMap = Layers()->Map();
	if(!pMap)
		co_return;
	CMapLoadSliceBudget SliceBudget;
	qm_axiom::CQuadAnimation::TSampleIndex Samples;
	int GroupsStart, GroupsNum, LayersStart, LayersNum;
	pMap->GetType(MAPITEMTYPE_GROUP, &GroupsStart, &GroupsNum);
	pMap->GetType(MAPITEMTYPE_LAYER, &LayersStart, &LayersNum);
	for(int GroupIndex = 0; GroupIndex < GroupsNum; ++GroupIndex)
	{
		const int GroupSize = pMap->GetItemSize(GroupsStart + GroupIndex);
		if(GroupSize < static_cast<int>(sizeof(CMapItemGroup_v1)))
			continue;
		const auto *pGroup = Layers()->GetGroup(GroupIndex);
		if(!pGroup || pGroup->m_StartLayer < 0 || pGroup->m_StartLayer > LayersNum ||
			pGroup->m_NumLayers < 0 || pGroup->m_NumLayers > LayersNum - pGroup->m_StartLayer)
			continue;
		const auto *pClipGroup = qm_axiom::UsesClipping(*pGroup, GroupSize) ? pGroup : nullptr;
		for(int i = 0; i < pGroup->m_NumLayers; ++i)
		{
			if(SliceBudget.Expired())
				co_await std::suspend_always{};
			const int ItemIndex = LayersStart + pGroup->m_StartLayer + i;
			const auto *pLayer = MapRenderItems::QuadLayer(*pMap, ItemIndex);
			if(!pLayer || pLayer->m_Version < 2 || pMap->GetItemSize(ItemIndex) < static_cast<int>(sizeof(CMapItemLayerQuads)))
				continue;
			char aName[30]{};
			if(pMap->GetItemSize(ItemIndex) >= static_cast<int>(sizeof(CMapItemLayerQuads)))
				QmMovingTileLayerName(pLayer->m_aName, std::size(pLayer->m_aName), aName, sizeof(aName));
			EQmMovingTileType Type = QmMovingTileTypeFromLayerName(aName);
			bool RequiresMovingWater = false;
			if(Type == EQmMovingTileType::NONE && (QmIsMovingWaterImageName(aName) || QuadLayerUsesMovingWaterImage(pMap, pLayer)))
			{
				Type = EQmMovingTileType::FREEZE;
				RequiresMovingWater = true;
			}
			const int Tile = Type != EQmMovingTileType::NONE ? QmMovingTileEntityTile(Type) : qm_axiom::DisplayTile(aName);
			if(!Tile)
				continue;
			const auto Quads = MapRenderItems::QuadData(*pMap, *pLayer);
			if(Quads.empty())
				continue;
			if(m_vBackground.empty() && m_vForeground.empty())
				m_Animation.Init(Layers());
			const bool Foreground = Type != EQmMovingTileType::NONE ? QmMovingTileIsForeground(Type) : Tile == TILE_SOLID || Tile == TILE_NOHOOK;
			auto &vLayers = Foreground ? m_vForeground : m_vBackground;
			auto &Layer = vLayers.emplace_back(SLayer{pClipGroup, pLayer->m_Image, Tile, Type, RequiresMovingWater, {}});
			m_HasRequiresMovingWaterQuads = m_HasRequiresMovingWaterQuads || RequiresMovingWater;
			Layer.m_vQuads.reserve(Quads.size());
			for(const CQuad &Quad : Quads)
			{
				if(SliceBudget.Expired())
					co_await std::suspend_always{};
				Layer.m_vQuads.push_back({&Quad, m_Animation.Register(Quad, Samples), qm_axiom::UseEntityColor(Quad)});
			}
		}
	}
}

void CMovingTiles::OnRender()
{
	if(!g_Config.m_QmMovingTilesEntities)
	{
		if(m_MapPreparation.HasWork())
			Reset();
		return;
	}
	if(g_Config.m_ClOverlayEntities != 100 || (Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK))
		return;

	if(m_RenderAbove)
	{
		auto &Background = GameClient()->m_MovingTilesBackground;
		Background.Render(Background.m_vForeground);
		return;
	}
	m_Ready = m_MapPreparation.Advance(Graphics()->ScreenRefreshRate(), [this] { return PrepareMap(); });
	Render(m_vBackground);
}

void CMovingTiles::Render(const std::vector<SLayer> &vLayers)
{
	if(!m_Ready || vLayers.empty())
		return;

	// 服务器直接在游戏世界里判定 Q 图层，分组偏移和视差只适用于装饰。
	std::array<float, 4> aSaved, aScreen;
	Graphics()->GetScreen(&aSaved[0], &aSaved[1], &aSaved[2], &aSaved[3]);
	const vec2 Center = GameClient()->m_Camera.m_Center;
	Graphics()->MapScreenToGameInterface(Center.x, Center.y, GameClient()->m_Camera.m_Zoom);
	Graphics()->GetScreen(&aScreen[0], &aScreen[1], &aScreen[2], &aScreen[3]);

	const bool RenderMovingWater = !m_HasRequiresMovingWaterQuads || ShouldRenderMovingWater();
	const auto RenderPass = [&](double Seconds, float AlphaScale, bool GameplayOnly) {
		m_Animation.SetTime(Seconds);
		for(const auto &Layer : vLayers)
		{
			if(Layer.m_RequiresMovingWater && !RenderMovingWater)
				continue;
			if(GameplayOnly && Layer.m_Type == EQmMovingTileType::NONE)
				continue;
			Graphics()->ClipDisable();
			if(const auto *pGroup = Layer.m_pClipGroup)
			{
				const auto Clip = MapRenderScreen::GroupClip(aScreen, Graphics()->ScreenWidth(), Graphics()->ScreenHeight(),
					{pGroup->m_ClipX, pGroup->m_ClipY, pGroup->m_ClipW, pGroup->m_ClipH});
				if(!Clip || !Clip->m_Width || !Clip->m_Height)
					continue;
				Graphics()->ClipEnable(Clip->m_X, Clip->m_Y, Clip->m_Width, Clip->m_Height);
			}

			const auto aOrder = qm_axiom::DrawOrder(Layer.m_Tile);
			IGraphics::CTextureHandle DrawTexture;
			if(Layer.m_Image >= 0 && Layer.m_Image < GameClient()->m_MapImages.Num())
				DrawTexture = GameClient()->m_MapImages.Get(Layer.m_Image);
			int EntityFallbackTile = -1;
			CMapImages::SQmEntityTile2DInfo EntityFallbackInfo{};
			if(!DrawTexture.IsValid() && g_Config.m_QmEntityRenderStyle == QM_ENTITY_STYLE_SKIN)
			{
				const int CandidateTile = QmMovingTileEntityTile(Layer.m_Type);
				if(CandidateTile >= 0)
				{
					const IGraphics::CTextureHandle EntityTexture = GameClient()->m_MapImages.GetEntities2DTile(MAP_IMAGE_ENTITY_LAYER_TYPE_ALL_EXCEPT_SWITCH, CandidateTile);
					if(EntityTexture.IsValid())
					{
						EntityFallbackTile = CandidateTile;
						EntityFallbackInfo = GameClient()->m_MapImages.GetEntities2DTileInfo(MAP_IMAGE_ENTITY_LAYER_TYPE_ALL_EXCEPT_SWITCH, CandidateTile);
						DrawTexture = EntityTexture;
					}
				}
			}
			const bool HasTexture = DrawTexture.IsValid();
			const bool DrawOutlines = QmMovingTileOutlineStyle(Layer.m_Type, AlphaScale).m_Enabled;
			std::vector<std::array<vec2, 4>> RenderQuads;
			if(DrawOutlines)
				RenderQuads.reserve(Layer.m_vQuads.size());
			bool Drawing = false;
			bool Textured = false;
			for(const auto &Data : Layer.m_vQuads)
			{
				const auto Frame = m_Animation.Frame(Data.m_Tracks);
				if(!Frame.Visible())
					continue;
				const CQuad &Quad = *Data.m_pQuad;
				const auto aPoints = Frame.Corners(Quad);
				if(Offscreen(aPoints, aScreen))
					continue;

				const auto &aColor = Frame.m_aColor;
				const bool UseEntityFallback = EntityFallbackTile >= 0 && !Data.m_UseEntityColor;
				const bool UseTexture = UseEntityFallback || (HasTexture && !Data.m_UseEntityColor);
				if(!Drawing || Textured != UseTexture)
				{
					if(Drawing)
						Graphics()->TrianglesEnd();
					if(UseTexture)
						Graphics()->TextureSet(DrawTexture);
					else
						Graphics()->TextureClear();
					Graphics()->TrianglesBegin();
					Drawing = true;
					Textured = UseTexture;
				}
				if(DrawOutlines)
					RenderQuads.push_back({aPoints[0], aPoints[1], aPoints[2], aPoints[3]});

				if(UseEntityFallback)
				{
					const float EntityAlpha = aColor[3] * AlphaScale * QmMovingTileEntityAlpha(Layer.m_Type, 100);
					QmDrawMovingTileEntityQuad(Graphics(), aPoints.data(), ColorRGBA(1.0f, 1.0f, 1.0f, EntityAlpha), EntityFallbackInfo.m_UVInset);
				}
				else if(Data.m_UseEntityColor)
					Graphics()->SetColor(EntityColor(Layer.m_Tile).WithAlpha(0.55f * aColor[3] * AlphaScale));
				else
				{
					const auto &aTex = Quad.m_aTexcoords;
					Graphics()->QuadsSetSubsetFree(
						fx2f(aTex[aOrder[0]].x), fx2f(aTex[aOrder[0]].y), fx2f(aTex[aOrder[1]].x), fx2f(aTex[aOrder[1]].y),
						fx2f(aTex[aOrder[2]].x), fx2f(aTex[aOrder[2]].y), fx2f(aTex[aOrder[3]].x), fx2f(aTex[aOrder[3]].y));
					const ColorRGBA Tint(aColor[0], aColor[1], aColor[2], aColor[3] * AlphaScale);
					IGraphics::CColorVertex aColors[4];
					for(int i = 0; i < 4; ++i)
					{
						const auto &C = Quad.m_aColors[aOrder[i]];
						aColors[i] = IGraphics::CColorVertex(i, ColorRGBA(C.r, C.g, C.b, C.a).Multiply(Tint).Multiply(1.0f / 255.0f));
					}
					Graphics()->SetColorVertex(aColors, std::size(aColors));
					const IGraphics::CFreeformItem Item(aPoints[aOrder[0]], aPoints[aOrder[1]], aPoints[aOrder[2]], aPoints[aOrder[3]]);
					Graphics()->QuadsDrawFreeform(&Item, 1);
				}
			}
			if(Drawing)
				Graphics()->TrianglesEnd();
			if(DrawOutlines && !RenderQuads.empty())
			{
				Graphics()->TextureClear();
				Graphics()->QuadsBegin();
				QmDrawMovingTileOutlines(Graphics(), RenderQuads.data(), RenderQuads.size(), Layer.m_Type, AlphaScale);
				Graphics()->QuadsEnd();
			}
		}
	};

	RenderPass(GameClient()->QmMovingQuadTime(GameClient()->m_Snap.m_pGameInfoObj), 1.0f, false);
	if(m_ViewSeconds)
		RenderPass(*m_ViewSeconds, 0.45f, true);
	Graphics()->ClipDisable();
	Graphics()->TextureClear();
	Graphics()->MapScreen(aSaved[0], aSaved[1], aSaved[2], aSaved[3]);
}
