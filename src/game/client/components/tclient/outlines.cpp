#include "outlines.h"

#include <base/log.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <game/client/animstate.h>
#include <game/client/components/qmclient/solid_quad_batch.h>
#include <game/client/components/tclient/qm_outline_viewport.h>
#include <game/client/gameclient.h>
#include <game/client/render.h>
#include <game/map/qm_entity_neighbors.h>
#include <game/map/qm_entity_overlay_build_plan.h>
#include <game/map/qm_outline_gradient_render.h>
#include <game/map/qm_outline_palette.h>
#include <game/mapitems.h>

#include <array>
#include <iterator>
#include <limits>

// The order of this is the order of priority for outlines
enum
{
	OUTLINE_NONE = 0,
	OUTLINE_UNFREEZE,
	OUTLINE_DEEPUNFREEZE,
	OUTLINE_FREEZE,
	OUTLINE_DEEPFREEZE,
	OUTLINE_TELE,
	OUTLINE_KILL,
	OUTLINE_NOHOOK,
	OUTLINE_SOLID,
};

// NOLINTNEXTLINE(misc-use-internal-linkage)
enum class OutlineLayer
{
	GAME,
	FRONT,
	TELE
};

// NOLINTNEXTLINE(misc-use-internal-linkage)
class COutLineLayer
{
private:
	CMapItemLayerTilemap *GetLayer(CGameClient *pThis) const
	{
		switch(m_Type)
		{
		case OutlineLayer::GAME:
			return pThis->Layers()->GameLayer();
		case OutlineLayer::FRONT:
			return pThis->Layers()->FrontLayer();
		case OutlineLayer::TELE:
			return pThis->Layers()->TeleLayer();
		default:
			return nullptr;
		}
	}
	int GetLayerData(CGameClient *pThis) const
	{
		switch(m_Type)
		{
		case OutlineLayer::GAME:
			return pThis->Layers()->GameLayer()->m_Data;
		case OutlineLayer::FRONT:
			return pThis->Layers()->FrontLayer()->m_Front;
		case OutlineLayer::TELE:
			return pThis->Layers()->TeleLayer()->m_Tele;
		default:
			return -1;
		}
	}

public:
	const OutlineLayer m_Type;
	void GetMeta(CGameClient *pThis, ivec2 &Size) const
	{
		Size = {0, 0};
		const auto *pLayer = GetLayer(pThis);
		if(!pLayer)
			return;
		const size_t TileSize = m_Type == OutlineLayer::TELE ? sizeof(CTeleTile) : sizeof(CTile);
		const int DataSize = pThis->Layers()->Map()->GetDataSize(GetLayerData(pThis));
		if(DataSize <= 0 || (size_t)DataSize < (size_t)pLayer->m_Width * (size_t)pLayer->m_Height * TileSize)
			return;
		Size = {pLayer->m_Width, pLayer->m_Height};
	}
	CMapLoadTask SetData(CGameClient *pThis, int *pData, const ivec2 &Size) const
	{
		const auto *pLayer = GetLayer(pThis);
		if(!pLayer)
			co_return;
		const auto *pTiles = (CTile *)pThis->Layers()->Map()->GetData(GetLayerData(pThis));
		if(!pTiles)
			co_return;
		CMapLoadSliceBudget SliceBudget;
		for(int y = 0; y < pLayer->m_Height; ++y)
		{
			for(int x = 0; x < pLayer->m_Width; ++x)
			{
				if(x % 256 == 0 && SliceBudget.Expired())
					co_await std::suspend_always{};
				const int Index = y * pLayer->m_Width + x;
				const int IndexOut = y * Size.x + x;
				if(m_Type == OutlineLayer::TELE)
				{
					const auto &Tile = ((CTeleTile *)pTiles)[Index];
					if(Tile.m_Number != 0 && Tile.m_Type != 0)
						pData[IndexOut] = OUTLINE_TELE;
				}
				else
				{
					const auto Tile = pTiles[Index].m_Index;
					if(Tile == TILE_SOLID)
						pData[IndexOut] = OUTLINE_SOLID;
					else if(Tile == TILE_NOHOOK)
						pData[IndexOut] = OUTLINE_NOHOOK;
					else if(Tile == TILE_DFREEZE)
						pData[IndexOut] = OUTLINE_DEEPFREEZE;
					else if(Tile == TILE_FREEZE || Tile == TILE_LFREEZE)
						pData[IndexOut] = OUTLINE_FREEZE;
					else if(Tile == TILE_DUNFREEZE)
						pData[IndexOut] = OUTLINE_DEEPUNFREEZE;
					else if(Tile == TILE_UNFREEZE || Tile == TILE_LUNFREEZE)
						pData[IndexOut] = OUTLINE_UNFREEZE;
					else if(Tile == TILE_DEATH)
						pData[IndexOut] = OUTLINE_KILL;
				}
			}
		}
	}
};

// The order of this determines order of priority into the one map (tele + freeze = tele)
static constexpr COutLineLayer OUTLINE_LAYERS[] = {{OutlineLayer::TELE}, {OutlineLayer::GAME}, {OutlineLayer::FRONT}};
static constexpr size_t MAX_OUTLINE_MAP_TILES = 4096 * 4096;

static CQmEntityOverlayBuildPlan::ECategory QmOutlineCategory(int Type)
{
	switch(Type)
	{
	case OUTLINE_FREEZE: return CQmEntityOverlayBuildPlan::FREEZE;
	case OUTLINE_DEEPUNFREEZE: return CQmEntityOverlayBuildPlan::DEEP_UNFREEZE;
	case OUTLINE_DEEPFREEZE: return CQmEntityOverlayBuildPlan::DEEP_FREEZE;
	case OUTLINE_UNFREEZE: return CQmEntityOverlayBuildPlan::UNFREEZE;
	case OUTLINE_KILL: return CQmEntityOverlayBuildPlan::DEATH;
	default: return CQmEntityOverlayBuildPlan::NUM_CATEGORIES;
	}
}

void COutlines::ClearGeometry()
{
	if(m_QuadContainer != -1)
		Graphics()->DeleteQuadContainer(m_QuadContainer);
	m_CachedQuads = -1;
	m_LastDraw = {};
}

void COutlines::OnMapLoad()
{
	ClearGeometry();
	m_MapPreparation.Reset();
	m_MapDataSize = {0, 0};
	std::vector<int>().swap(m_vMapData);
	m_GradientRegions.Clear();
}

CMapLoadTask COutlines::PrepareMap()
{
	// 图层集合固定，保留原筛选及覆盖顺序。
	std::array<const COutLineLayer *, std::size(OUTLINE_LAYERS)> apValidLayers{};
	size_t NumValidLayers = 0;
	size_t NumTiles = 0;
	if(!QmPrepareOutlineMapCache(m_MapDataSize, m_vMapData, [&] {
		for(const auto &Layer : OUTLINE_LAYERS)
		{
			ivec2 LayerSize;
			Layer.GetMeta(GameClient(), LayerSize);
			if(LayerSize.x <= 0 || LayerSize.y <= 0)
				continue;
			m_MapDataSize.x = std::max(m_MapDataSize.x, LayerSize.x);
			m_MapDataSize.y = std::max(m_MapDataSize.y, LayerSize.y);
			apValidLayers[NumValidLayers++] = &Layer;
		}
		if(m_MapDataSize.x <= 0 || m_MapDataSize.y <= 0)
			return;

		const size_t MapWidth = (size_t)m_MapDataSize.x;
		const size_t MapHeight = (size_t)m_MapDataSize.y;
		if(MapWidth > std::numeric_limits<size_t>::max() / MapHeight)
		{
			log_warn("outlines", "Map size overflow for outline cache: %dx%d", m_MapDataSize.x, m_MapDataSize.y);
			m_MapDataSize = {0, 0};
			return;
		}
		NumTiles = MapWidth * MapHeight;
		if(NumTiles > MAX_OUTLINE_MAP_TILES)
		{
			log_warn("outlines", "Map too large for outline cache: %dx%d", m_MapDataSize.x, m_MapDataSize.y);
			m_MapDataSize = {0, 0};
			NumTiles = 0;
			return;
		}

		m_vMapData.reserve(NumTiles);
	}))
		co_return;
	CMapLoadSliceBudget SliceBudget;
	while(m_vMapData.size() < NumTiles)
	{
		if(SliceBudget.Expired())
			co_await std::suspend_always{};
		m_vMapData.resize(std::min(NumTiles, m_vMapData.size() + 4096), OUTLINE_NONE);
	}
	for(size_t Index = 0; Index < NumValidLayers && NumTiles > 0; ++Index)
		co_await apValidLayers[Index]->SetData(GameClient(), m_vMapData.data(), m_MapDataSize);
}

void COutlines::OnRender()
{
	if(!g_Config.m_QmOutline || (Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK))
	{
		if(m_MapPreparation.HasWork() || m_QuadContainer != -1)
			OnMapLoad();
		return;
	}
	if(!g_Config.m_ClOverlayEntities && g_Config.m_QmOutlineEntities)
		return;
	if(!Layers()->Map() || !m_MapPreparation.Advance(Graphics()->ScreenRefreshRate(), [this] { return PrepareMap(); }) || m_vMapData.empty())
		return;

	const float Scale = 32.0f;

	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const auto Range = QmCalcOutlineTileRange(vec2(ScreenX0, ScreenY0), vec2(ScreenX1, ScreenY1), ivec2(Graphics()->ScreenWidth(), Graphics()->ScreenHeight()));
	if(!Range)
		return;

	// 配置与颜色只随帧变化，不随 tile 变化。
	struct COutlineConfig
	{
		int m_Enable;
		int m_Width;
		unsigned int m_Color;
	};
	const COutlineConfig aConfigs[] = {
		{0, 0, 0},
		{g_Config.m_QmOutlineUnfreeze, g_Config.m_QmOutlineWidthUnfreeze, g_Config.m_QmOutlineColorUnfreeze},
		{g_Config.m_QmOutlineDeepUnfreeze, g_Config.m_QmOutlineWidthDeepUnfreeze, g_Config.m_QmOutlineColorDeepUnfreeze},
		{g_Config.m_QmOutlineFreeze, g_Config.m_QmOutlineWidthFreeze, g_Config.m_QmOutlineColorFreeze},
		{g_Config.m_QmOutlineDeepFreeze, g_Config.m_QmOutlineWidthDeepFreeze, g_Config.m_QmOutlineColorDeepFreeze},
		{g_Config.m_QmOutlineTele, g_Config.m_QmOutlineWidthTele, g_Config.m_QmOutlineColorTele},
		{g_Config.m_QmOutlineKill, g_Config.m_QmOutlineWidthKill, g_Config.m_QmOutlineColorKill},
		{g_Config.m_QmOutlineNoHook, g_Config.m_QmOutlineWidthNoHook, g_Config.m_QmOutlineColorNoHook},
		{g_Config.m_QmOutlineSolid, g_Config.m_QmOutlineWidthSolid, g_Config.m_QmOutlineColorSolid},
	};
	using qm_outline::EType;
	const EType aTypes[] = {EType::COUNT, EType::UNFREEZE, EType::DEEP_UNFREEZE, EType::FREEZE, EType::DEEP_FREEZE, EType::TELE, EType::KILL, EType::NOHOOK, EType::SOLID};
	const qm_outline::CGradient *apGradients[OUTLINE_SOLID + 1] = {};
	bool HasGradient = false;
	for(int Type = OUTLINE_UNFREEZE; Type <= OUTLINE_SOLID; ++Type)
	{
		if(aConfigs[Type].m_Enable)
			apGradients[Type] = qm_outline::Gradient(aTypes[Type]);
		HasGradient |= apGradients[Type] != nullptr;
	}
	if(HasGradient)
		m_GradientRegions.Ensure(m_MapDataSize.x, m_MapDataSize.y, [&](size_t Index) { return m_vMapData[Index] & 15; });

	ColorRGBA aColors[OUTLINE_SOLID + 1];
	for(int Type = OUTLINE_NONE; Type <= OUTLINE_SOLID; ++Type)
	{
		// 轮廓颜色的高字节不参与渲染：每个类型的透明度只由全局开关统一缩放，
		// 避免颜色自带 alpha 与全局滑条形成两套互相打架的不透明度。
		aColors[Type] = color_cast<ColorRGBA>(ColorHSLA(aConfigs[Type].m_Color));
		aColors[Type].a *= g_Config.m_QmOutlineAlpha / 100.0f;
	}
	aColors[OUTLINE_SOLID].a *= g_Config.m_QmOutlineSolidAlpha / 100.0f;
	aColors[OUTLINE_NOHOOK].a *= g_Config.m_QmOutlineSolidAlpha / 100.0f;

	std::array<bool, OUTLINE_SOLID + 1> aEnabled{};
	const bool ProceduralOverlay = g_Config.m_ClOverlayEntities && QmEntityRenderStyleUsesProceduralFill(g_Config.m_QmEntityRenderStyle);
	for(int Type = OUTLINE_UNFREEZE; Type <= OUTLINE_SOLID; ++Type)
	{
		const bool Replaced = QmEntityProceduralFillReplacesCategory(g_Config.m_QmEntityRenderStyle, QmOutlineCategory(Type)) ||
			(ProceduralOverlay && (Type == OUTLINE_SOLID || Type == OUTLINE_NOHOOK || Type == OUTLINE_TELE));
		aEnabled[Type] = !Replaced && aConfigs[Type].m_Enable && aConfigs[Type].m_Width > 0 && aColors[Type].a > 0.0f;
	}
	const auto Enabled = [&](int Type, int X, int Y) {
		if(Type <= OUTLINE_SOLID)
			return aEnabled[Type];
		static bool s_InvalidOutlineTypeWarned = false;
		if(!s_InvalidOutlineTypeWarned)
		{
			s_InvalidOutlineTypeWarned = true;
			log_warn("outlines", "Invalid outline type %d at %d,%d on %dx%d map", Type, X, Y, m_MapDataSize.x, m_MapDataSize.y);
		}
		return false;
	};

	SQmOutlineDrawKey Key;
	static_assert(OUTLINE_SOLID == std::tuple_size_v<decltype(Key.m_aStyles)>);
	Key.m_Begin = Range->m_Begin;
	Key.m_End = Range->m_End;
	Key.m_Alpha = g_Config.m_QmOutlineAlpha;
	Key.m_SolidAlpha = g_Config.m_QmOutlineSolidAlpha;
	for(int Type = OUTLINE_UNFREEZE; Type <= OUTLINE_SOLID; ++Type)
	{
		if(!aEnabled[Type])
			continue;
		auto &Style = Key.m_aStyles[Type - 1];
		Style.m_Width = aConfigs[Type].m_Width;
		const auto Palette = qm_outline::PaletteConfig(aTypes[Type]);
		Style.m_Count = Palette.Count();
		for(int i = 0; i < Style.m_Count; ++i)
			Style.m_aColors[i] = *Palette.m_apColors[i];
	}

	Graphics()->TextureClear();
	// 顶点使用世界坐标。只有可见格范围或配色改变时才需要重算，不按浮点镜头位置失效。
	const bool SameView = Key == m_LastDraw;
	if(!SameView)
	{
		m_LastDraw = Key;
		m_CachedQuads = -1;
	}
	else if(m_CachedQuads >= 0)
	{
		if(m_CachedQuads > 0)
			Graphics()->RenderQuadContainer(m_QuadContainer, 0, m_CachedQuads, false);
		return;
	}

	const auto Draw = [&](bool Cache) {
		CQmSolidQuadBatch<> Batch;
		int Quads = 0;
		const auto Append = [&](const auto *pItems, int Count) {
			if(Quads >= 0)
				Quads = Graphics()->QuadContainerAddQuads(m_QuadContainer, pItems, Count) < 0 ? -1 : Quads + Count;
		};
		for(int y = Range->m_Begin.y; y < Range->m_End.y; y++)
		{
			QmVisitOutlineRow(m_vMapData, m_MapDataSize.x, m_MapDataSize.y, y, Range->m_Begin.x, Range->m_End.x, Enabled, [&](int x, int Type, int Neighbors) {
				const COutlineConfig &Config = aConfigs[Type];
				const ColorRGBA &OutlineColor = aColors[Type];
				bool aNeighbors[8];
				for(int i = 0; i < 8; ++i)
					aNeighbors[i] = (Neighbors & (1 << i)) != 0;
				// Figure out edges
				IGraphics::CQuadItem aQuads[8];
				int NumQuads = 0;
				// Lone corners first
				if(!aNeighbors[0] && aNeighbors[1] && aNeighbors[3])
					aQuads[NumQuads++] = IGraphics::CQuadItem(x * Scale, y * Scale, Config.m_Width, Config.m_Width);
				if(!aNeighbors[2] && aNeighbors[1] && aNeighbors[4])
					aQuads[NumQuads++] = IGraphics::CQuadItem(x * Scale + Scale - Config.m_Width, y * Scale, Config.m_Width, Config.m_Width);
				if(!aNeighbors[5] && aNeighbors[3] && aNeighbors[6])
					aQuads[NumQuads++] = IGraphics::CQuadItem(x * Scale, y * Scale + Scale - Config.m_Width, Config.m_Width, Config.m_Width);
				if(!aNeighbors[7] && aNeighbors[6] && aNeighbors[4])
					aQuads[NumQuads++] = IGraphics::CQuadItem(x * Scale + Scale - Config.m_Width, y * Scale + Scale - Config.m_Width, Config.m_Width, Config.m_Width);
				// Top
				if(!aNeighbors[1])
					aQuads[NumQuads++] = IGraphics::CQuadItem(x * Scale, y * Scale, Scale, Config.m_Width);
				// Bottom
				if(!aNeighbors[6])
					aQuads[NumQuads++] = IGraphics::CQuadItem(x * Scale, y * Scale + Scale - Config.m_Width, Scale, Config.m_Width);
				// Left
				if(!aNeighbors[3])
				{
					if(aNeighbors[1] && aNeighbors[6])
						aQuads[NumQuads++] = IGraphics::CQuadItem(x * Scale, y * Scale, Config.m_Width, Scale);
					else if(aNeighbors[6])
						aQuads[NumQuads++] = IGraphics::CQuadItem(x * Scale, y * Scale + Config.m_Width, Config.m_Width, Scale - Config.m_Width);
					else if(aNeighbors[1])
						aQuads[NumQuads++] = IGraphics::CQuadItem(x * Scale, y * Scale, Config.m_Width, Scale - Config.m_Width);
					else
						aQuads[NumQuads++] = IGraphics::CQuadItem(x * Scale, y * Scale + Config.m_Width, Config.m_Width, Scale - Config.m_Width * 2.0f);
				}
				// Right
				if(!aNeighbors[4])
				{
					if(aNeighbors[1] && aNeighbors[6])
						aQuads[NumQuads++] = IGraphics::CQuadItem(x * Scale + Scale - Config.m_Width, y * Scale, Config.m_Width, Scale);
					else if(aNeighbors[6])
						aQuads[NumQuads++] = IGraphics::CQuadItem(x * Scale + Scale - Config.m_Width, y * Scale + Config.m_Width, Config.m_Width, Scale - Config.m_Width);
					else if(aNeighbors[1])
						aQuads[NumQuads++] = IGraphics::CQuadItem(x * Scale + Scale - Config.m_Width, y * Scale, Config.m_Width, Scale - Config.m_Width);
					else
						aQuads[NumQuads++] = IGraphics::CQuadItem(x * Scale + Scale - Config.m_Width, y * Scale + Config.m_Width, Config.m_Width, Scale - Config.m_Width * 2.0f);
				}
				if(NumQuads <= 0)
					return;

				if(apGradients[Type] && m_GradientRegions.Ready())
				{
					const int TileX = std::clamp(x, 0, m_MapDataSize.x - 1);
					const int TileY = std::clamp(y, 0, m_MapDataSize.y - 1);
					const auto Region = m_GradientRegions.At((size_t)TileY * m_MapDataSize.x + TileX, TileX);
					const qm_outline::SBrush Brush{apGradients[Type], Region.m_Left * Scale, Region.m_Right * Scale};
					for(int i = 0; i < NumQuads; ++i)
					{
						const auto &Rect = aQuads[i];
						const float Right = Rect.m_X + Rect.m_Width;
						const float Bottom = Rect.m_Y + Rect.m_Height;
						qm_outline::VisitGradientQuad(Brush, {vec2(Rect.m_X, Rect.m_Y), vec2(Right, Rect.m_Y), vec2(Right, Bottom), vec2(Rect.m_X, Bottom)}, OutlineColor.a, OutlineColor.a, [&](const auto &aVertices, const auto &Item) {
							if(Cache)
							{
								Graphics()->SetColorVertex(aVertices, std::size(aVertices));
								Append(&Item, 1);
							}
							else
								Batch.AddFreeform(*Graphics(), Item, aVertices);
						});
					}
				}
				else
				{
					if(Cache)
					{
						Graphics()->SetColor(OutlineColor);
						Append(aQuads, NumQuads);
					}
					else
					{
						const auto Packed = IGraphics::NormalizeColor(OutlineColor);
						for(int i = 0; i < NumQuads; ++i)
							Batch.AddRect(*Graphics(), aQuads[i], Packed);
					}
				}
			});
		}

		if(!Cache)
			Batch.Flush(*Graphics());
		return Quads;
	};

	// 连续两帧取景相同再上传。快速平移和持续缩放时保持即时绘制。
	Graphics()->QuadsBegin();
	if(SameView && Graphics()->IsQuadContainerBufferingEnabled())
	{
		try
		{
			if(m_QuadContainer == -1)
				m_QuadContainer = Graphics()->CreateQuadContainer(false);
			else
				Graphics()->QuadContainerReset(m_QuadContainer);
			if(m_QuadContainer >= 0)
			{
				m_CachedQuads = Draw(true);
				if(m_CachedQuads > 0)
					Graphics()->QuadContainerUpload(m_QuadContainer);
			}
		}
		catch(const std::bad_alloc &)
		{
			ClearGeometry();
		}
		catch(const std::length_error &)
		{
			ClearGeometry();
		}
	}
	if(m_CachedQuads < 0)
		Draw(false);
	Graphics()->QuadsEnd();
	if(m_CachedQuads > 0)
		Graphics()->RenderQuadContainer(m_QuadContainer, 0, m_CachedQuads, false);
}
