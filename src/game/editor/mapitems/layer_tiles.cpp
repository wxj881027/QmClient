/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "layer_tiles.h"

#include "image.h"

#include <engine/keys.h>
#include <engine/shared/config.h>

#include <game/editor/editor.h>
#include <game/editor/editor_actions.h>
#include <game/editor/enums.h>

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <limits>
#include <numeric>

static bool IsTilePositionInLayer(const CLayerTiles &Layer, int64_t X, int64_t Y)
{
	return X >= 0 && X < Layer.m_Width && Y >= 0 && Y < Layer.m_Height;
}

static std::shared_ptr<CLayerGroup> GameTileSourceGroup(const CLayerTiles &Layer)
{
	const CEditorMap *pMap = Layer.Map();
	if(!pMap->m_pGameLayer || !pMap->m_pGameGroup || Layer.IsEntitiesLayer())
		return nullptr;

	const auto pGroup = pMap->SelectedGroup();
	if(!pGroup || pGroup->m_OffsetX % 32 || pGroup->m_OffsetY % 32 || pGroup->m_ParallaxX != 100 || pGroup->m_ParallaxY != 100)
		return nullptr;
	return pGroup;
}

static std::shared_ptr<CLayerTele> CreateTeleLayerForGameTiles(CEditorMap *pMap)
{
	const auto pTele = std::make_shared<CLayerTele>(pMap, pMap->m_pGameLayer->m_Width, pMap->m_pGameLayer->m_Height);
	pMap->m_pGameGroup->AddLayer(pTele);
	pMap->MakeTeleLayer(pTele);
	return pTele;
}

static bool ResizeAffectsGameLayers(const CLayerTiles &Layer)
{
	return Layer.m_HasGame || Layer.m_HasFront || Layer.m_HasSwitch || Layer.m_HasSpeedup || Layer.m_HasTune || Layer.m_HasTele;
}

static int MaxTileLayerCells(const CEditorMap &Map, bool ResizeGameLayers)
{
	// 地图数据块以有符号 int 记录字节数。同步调整物理层时也要容纳速度层的数据。
	const auto TileSize = ResizeGameLayers && Map.m_pSpeedupLayer ? sizeof(CSpeedupTile) : sizeof(CTile);
	return std::numeric_limits<int>::max() / TileSize;
}

static bool TileLayerSizeFits(int64_t Width, int64_t Height, int MaxCells)
{
	return Width > 0 && Height > 0 && Width <= MaxCells / Height;
}

static void ShowTileLayerSizeError(CEditor *pEditor)
{
	pEditor->ShowFileDialogError("%s", Localize("The requested tile layer dimensions are too large.", "Editor"));
}

CLayerTiles::CLayerTiles(CEditorMap *pMap, int w, int h) :
	CLayer(pMap, LAYERTYPE_TILES)
{
	m_aName[0] = '\0';
	m_aFilename[0] = '\0';
	m_Width = w;
	m_Height = h;
	m_Image = -1;
	m_HasGame = false;
	m_Color.r = 255;
	m_Color.g = 255;
	m_Color.b = 255;
	m_Color.a = 255;
	m_ColorEnv = -1;
	m_ColorEnvOffset = 0;

	m_HasTele = false;
	m_HasSpeedup = false;
	m_HasFront = false;
	m_HasSwitch = false;
	m_HasTune = false;
	m_AutomapperConfig = -1;
	m_AutomapperReference = -1;
	m_Seed = 0;
	m_AutoAutomapper = false;

	m_pTiles = new CTile[m_Width * m_Height];
	mem_zero(m_pTiles, (size_t)m_Width * m_Height * sizeof(CTile));
}

CLayerTiles::CLayerTiles(const CLayerTiles &Other) :
	CLayer(Other)
{
	m_Width = Other.m_Width;
	m_Height = Other.m_Height;
	m_pTiles = new CTile[m_Width * m_Height];
	mem_copy(m_pTiles, Other.m_pTiles, (size_t)m_Width * m_Height * sizeof(CTile));

	m_Image = Other.m_Image;
	m_HasGame = Other.m_HasGame;
	m_Color = Other.m_Color;
	m_ColorEnv = Other.m_ColorEnv;
	m_ColorEnvOffset = Other.m_ColorEnvOffset;

	m_AutomapperConfig = Other.m_AutomapperConfig;
	m_AutomapperReference = Other.m_AutomapperReference;
	m_Seed = Other.m_Seed;
	m_AutoAutomapper = Other.m_AutoAutomapper;
	m_HasTele = Other.m_HasTele;
	m_HasSpeedup = Other.m_HasSpeedup;
	m_HasFront = Other.m_HasFront;
	m_HasSwitch = Other.m_HasSwitch;
	m_HasTune = Other.m_HasTune;

	str_copy(m_aFilename, Other.m_aFilename);
}

CLayerTiles::~CLayerTiles()
{
	delete[] m_pTiles;
}

CTile CLayerTiles::GetTile(int x, int y) const
{
	if(!IsTilePositionInLayer(*this, x, y))
		return CTile{TILE_AIR};
	return m_pTiles[y * m_Width + x];
}

void CLayerTiles::SetTile(int x, int y, CTile Tile)
{
	if(!IsTilePositionInLayer(*this, x, y))
		return;

	CTile &TileSlot = m_pTiles[y * m_Width + x];
	const CTile Previous = TileSlot;
	TileSlot = Tile;
	RecordStateChange(x, y, Previous, Tile);

	if(m_FillGameTile != -1 && m_LiveGameTiles)
	{
		const auto pGroup = GameTileSourceGroup(*this);
		if(!pGroup)
			return;

		const int64_t GameX = (int64_t)x - pGroup->m_OffsetX / 32;
		const int64_t GameY = (int64_t)y - pGroup->m_OffsetY / 32;
		const bool UseTeleLayer = m_FillGameTile == TILE_TELECHECKIN || m_FillGameTile == TILE_TELECHECKINEVIL;
		std::shared_ptr<CLayerTiles> pTarget = Map()->m_pGameLayer;
		if(UseTeleLayer && Map()->m_pTeleLayer)
			pTarget = Map()->m_pTeleLayer;
		if(!IsTilePositionInLayer(*pTarget, GameX, GameY))
			return;

		if(UseTeleLayer && !Map()->m_pTeleLayer)
		{
			pTarget = CreateTeleLayerForGameTiles(Map());
			const int GameGroupIndex = std::find(Map()->m_vpGroups.begin(), Map()->m_vpGroups.end(), Map()->m_pGameGroup) - Map()->m_vpGroups.begin();
			const int LayerIndex = Map()->m_pGameGroup->m_vpLayers.size() - 1;
			Map()->m_EditorHistory.RecordAction(std::make_shared<CEditorActionAddLayer>(Map(), GameGroupIndex, LayerIndex));
		}

		pTarget->SetTile((int)GameX, (int)GameY, CTile{(unsigned char)(Tile.m_Index != TILE_AIR ? m_FillGameTile : TILE_AIR)});
	}
}

void CLayerTiles::SetTileIgnoreHistory(int x, int y, CTile Tile) const
{
	if(IsTilePositionInLayer(*this, x, y))
	{
		m_pTiles[y * m_Width + x] = Tile;
		InvalidateTiles(x, y);
	}
}

void CLayerTiles::RecordStateChange(int x, int y, CTile Previous, CTile Tile)
{
	InvalidateTiles(x, y);
	STileStateChange &Change = m_TilesHistory[y][x];
	if(!Change.m_Changed)
		Change = STileStateChange{true, Previous, Tile};
	else
		Change.m_Current = Tile;
}

void CLayerTiles::PrepareForSave()
{
	for(int y = 0; y < m_Height; y++)
		for(int x = 0; x < m_Width; x++)
			m_pTiles[y * m_Width + x].m_Flags &= TILEFLAG_XFLIP | TILEFLAG_YFLIP | TILEFLAG_ROTATE;

	if(m_Image != -1 && m_Color.a == 255)
	{
		for(int y = 0; y < m_Height; y++)
			for(int x = 0; x < m_Width; x++)
				m_pTiles[y * m_Width + x].m_Flags |= Map()->m_vpImages[m_Image]->m_aTileFlags[m_pTiles[y * m_Width + x].m_Index];
	}
}

void CLayerTiles::MakePalette() const
{
	for(int y = 0; y < m_Height; y++)
		for(int x = 0; x < m_Width; x++)
			m_pTiles[y * m_Width + x].m_Index = y * 16 + x;
}

void CLayerTiles::Render(const CEditorMap *pRenderMap)
{
	RenderWithOpacity(pRenderMap, 1.0f);
}

void CLayerTiles::RenderWithOpacity(const CEditorMap *pRenderMap, float Opacity)
{
	IGraphics::CTextureHandle Texture;
	if(m_Image >= 0 && (size_t)m_Image < pRenderMap->m_vpImages.size())
	{
		const auto &pImage = pRenderMap->m_vpImages[m_Image];
		if(pImage->m_Width % 16 == 0 && pImage->m_Height % 16 == 0)
		{
			Texture = pImage->m_Texture;
		}
	}
	else if(m_HasGame)
		Texture = Editor()->GetEntitiesTexture();
	else if(m_HasFront)
		Texture = Editor()->GetFrontTexture();
	else if(m_HasTele)
		Texture = Editor()->GetTeleTexture();
	else if(m_HasSpeedup)
		Texture = Editor()->GetSpeedupTexture();
	else if(m_HasSwitch)
		Texture = Editor()->GetSwitchTexture();
	else if(m_HasTune)
		Texture = Editor()->GetTuneTexture();
	Graphics()->TextureSet(Texture);

	ColorRGBA ColorEnv = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
	pRenderMap->m_EnvelopeEvaluator.EnvelopeEval(m_ColorEnvOffset, m_ColorEnv, ColorEnv, 4);
	const ColorRGBA Color = ColorRGBA(m_Color.r / 255.0f, m_Color.g / 255.0f, m_Color.b / 255.0f, m_Color.a / 255.0f * Opacity).Multiply(ColorEnv);

	if(Map() != pRenderMap || !Editor()->MapView()->TileBuffer().Render(*this, Color, Texture.IsValid()))
	{
		Graphics()->BlendNone();
		Editor()->RenderMap()->RenderTilemap(m_pTiles, m_Width, m_Height, 32.0f, Color, LAYERRENDERFLAG_OPAQUE);
		Graphics()->BlendNormal();
		Editor()->RenderMap()->RenderTilemap(m_pTiles, m_Width, m_Height, 32.0f, Color, LAYERRENDERFLAG_TRANSPARENT);
	}

	// Render DDRace Layers
	if(m_RenderOverlays)
	{
		int OverlayRenderFlags = (g_Config.m_ClTextEntitiesEditor ? OVERLAYRENDERFLAG_TEXT : 0) | OVERLAYRENDERFLAG_EDITOR;
		if(m_HasTele)
			Editor()->RenderMap()->RenderTeleOverlay(static_cast<CLayerTele *>(this)->m_pTeleTile, m_Width, m_Height, 32.0f, OverlayRenderFlags);
		if(m_HasSpeedup)
			Editor()->RenderMap()->RenderSpeedupOverlay(static_cast<CLayerSpeedup *>(this)->m_pSpeedupTile, m_Width, m_Height, 32.0f, OverlayRenderFlags);
		if(m_HasSwitch)
			Editor()->RenderMap()->RenderSwitchOverlay(static_cast<CLayerSwitch *>(this)->m_pSwitchTile, m_Width, m_Height, 32.0f, OverlayRenderFlags);
		if(m_HasTune)
			Editor()->RenderMap()->RenderTuneOverlay(static_cast<CLayerTune *>(this)->m_pTuneTile, m_Width, m_Height, 32.0f, OverlayRenderFlags);
	}
}

int CLayerTiles::ConvertX(float x) const { return (int)(x / 32.0f); }
int CLayerTiles::ConvertY(float y) const { return (int)(y / 32.0f); }

void CLayerTiles::Convert(CUIRect Rect, CIntRect *pOut) const
{
	pOut->x = ConvertX(Rect.x);
	pOut->y = ConvertY(Rect.y);
	pOut->w = ConvertX(Rect.x + Rect.w + 31) - pOut->x;
	pOut->h = ConvertY(Rect.y + Rect.h + 31) - pOut->y;
}

void CLayerTiles::Snap(CUIRect *pRect) const
{
	CIntRect Out;
	Convert(*pRect, &Out);
	pRect->x = Out.x * 32.0f;
	pRect->y = Out.y * 32.0f;
	pRect->w = Out.w * 32.0f;
	pRect->h = Out.h * 32.0f;
}

void CLayerTiles::Clamp(CIntRect *pRect) const
{
	if(pRect->x < 0)
	{
		pRect->w += pRect->x;
		pRect->x = 0;
	}

	if(pRect->y < 0)
	{
		pRect->h += pRect->y;
		pRect->y = 0;
	}

	if(pRect->x + pRect->w > m_Width)
		pRect->w = m_Width - pRect->x;

	if(pRect->y + pRect->h > m_Height)
		pRect->h = m_Height - pRect->y;

	if(pRect->h < 0)
		pRect->h = 0;
	if(pRect->w < 0)
		pRect->w = 0;
}

bool CLayerTiles::IsEntitiesLayer() const
{
	return Map()->m_pGameLayer.get() == this || Map()->m_pTeleLayer.get() == this || Map()->m_pSpeedupLayer.get() == this || Map()->m_pFrontLayer.get() == this || Map()->m_pSwitchLayer.get() == this || Map()->m_pTuneLayer.get() == this;
}

bool CLayerTiles::IsEmpty() const
{
	for(int y = 0; y < m_Height; y++)
	{
		for(int x = 0; x < m_Width; x++)
		{
			if(GetTile(x, y).m_Index != 0)
			{
				return false;
			}
		}
	}
	return true;
}

bool CLayerTiles::HasContentInRect(const CIntRect &Rect) const
{
	return AnyInRect(m_Width, m_Height, Rect.x, Rect.y, Rect.w, Rect.h, [this](int x, int y) { return m_pTiles[y * m_Width + x].m_Index != TILE_AIR; });
}

void CLayerTiles::BrushSelecting(CUIRect Rect)
{
	Snap(&Rect);

	Rect.Draw(ColorRGBA(1.0f, 1.0f, 1.0f, 0.4f), IGraphics::CORNER_NONE, 0.0f);

	char aBuf[16];
	str_format(aBuf, sizeof(aBuf), "%d⨯%d", ConvertX(Rect.w), ConvertY(Rect.h));
	TextRender()->Text(Rect.x + 3.0f, Rect.y + 3.0f, Editor()->m_ShowPicker ? 15.0f : Editor()->MapView()->ScaleLength(15.0f), aBuf, -1.0f);
}

template<typename T>
static void InitGrabbedLayer(std::shared_ptr<T> &pLayer, CLayerTiles *pThisLayer)
{
	pLayer->m_Image = pThisLayer->m_Image;
	pLayer->m_HasGame = pThisLayer->m_HasGame;
	pLayer->m_HasFront = pThisLayer->m_HasFront;
	pLayer->m_HasTele = pThisLayer->m_HasTele;
	pLayer->m_HasSpeedup = pThisLayer->m_HasSpeedup;
	pLayer->m_HasSwitch = pThisLayer->m_HasSwitch;
	pLayer->m_HasTune = pThisLayer->m_HasTune;
	if(pThisLayer->Editor()->m_BrushColorEnabled)
	{
		pLayer->m_Color = pThisLayer->m_Color;
		pLayer->m_Color.a = 255;
	}
}

int CLayerTiles::BrushGrab(CLayerGroup *pBrush, CUIRect Rect)
{
	// 侧栏和临时全屏图集共用拾取器，普通图层则要复制区域内的实体参数。
	const bool Palette = this == Editor()->m_pTilesetPicker.get();
	CIntRect r;
	Convert(Rect, &r);
	Clamp(&r);

	if(!r.w || !r.h)
		return 0;

	// create new layers
	if(m_HasTele)
	{
		std::shared_ptr<CLayerTele> pGrabbed = std::make_shared<CLayerTele>(pBrush->Map(), r.w, r.h);
		InitGrabbedLayer(pGrabbed, this);

		pBrush->AddLayer(pGrabbed);

		for(int y = 0; y < r.h; y++)
		{
			for(int x = 0; x < r.w; x++)
			{
				// copy the tiles
				pGrabbed->m_pTiles[y * pGrabbed->m_Width + x] = GetTile(r.x + x, r.y + y);

				// copy the tele data
				if(!Palette)
				{
					pGrabbed->m_pTeleTile[y * pGrabbed->m_Width + x] = static_cast<CLayerTele *>(this)->m_pTeleTile[(r.y + y) * m_Width + (r.x + x)];
					unsigned char TgtIndex = pGrabbed->m_pTeleTile[y * pGrabbed->m_Width + x].m_Type;
					if(IsValidTeleTile(TgtIndex))
					{
						if(IsTeleTileNumberUsed(TgtIndex, false))
							Editor()->m_TeleNumber = pGrabbed->m_pTeleTile[y * pGrabbed->m_Width + x].m_Number;
						else if(IsTeleTileNumberUsed(TgtIndex, true))
							Editor()->m_TeleCheckpointNumber = pGrabbed->m_pTeleTile[y * pGrabbed->m_Width + x].m_Number;
					}
				}
				else
				{
					const CTile &Tile = pGrabbed->m_pTiles[y * pGrabbed->m_Width + x];
					if(IsValidTeleTile(Tile.m_Index) && IsTeleTileNumberUsedAny(Tile.m_Index))
					{
						pGrabbed->m_pTeleTile[y * pGrabbed->m_Width + x].m_Type = Tile.m_Index;
						pGrabbed->m_pTeleTile[y * pGrabbed->m_Width + x].m_Number = IsTeleTileCheckpoint(Tile.m_Index) ? Editor()->m_TeleCheckpointNumber : Editor()->m_TeleNumber;
					}
				}
			}
		}

		pGrabbed->m_TeleNumber = Editor()->m_TeleNumber;
		pGrabbed->m_TeleCheckpointNumber = Editor()->m_TeleCheckpointNumber;

		str_copy(pGrabbed->m_aFilename, pGrabbed->Map()->m_aFilename);
	}
	else if(m_HasSpeedup)
	{
		std::shared_ptr<CLayerSpeedup> pGrabbed = std::make_shared<CLayerSpeedup>(pBrush->Map(), r.w, r.h);
		InitGrabbedLayer(pGrabbed, this);

		pBrush->AddLayer(pGrabbed);

		for(int y = 0; y < r.h; y++)
		{
			for(int x = 0; x < r.w; x++)
			{
				// copy the tiles
				pGrabbed->m_pTiles[y * pGrabbed->m_Width + x] = GetTile(r.x + x, r.y + y);

				// copy the speedup data
				if(!Palette)
				{
					pGrabbed->m_pSpeedupTile[y * pGrabbed->m_Width + x] = static_cast<CLayerSpeedup *>(this)->m_pSpeedupTile[(r.y + y) * m_Width + (r.x + x)];
					if(IsValidSpeedupTile(pGrabbed->m_pSpeedupTile[y * pGrabbed->m_Width + x].m_Type))
					{
						Editor()->m_SpeedupAngle = pGrabbed->m_pSpeedupTile[y * pGrabbed->m_Width + x].m_Angle;
						Editor()->m_SpeedupForce = pGrabbed->m_pSpeedupTile[y * pGrabbed->m_Width + x].m_Force;
						Editor()->m_SpeedupMaxSpeed = pGrabbed->m_pSpeedupTile[y * pGrabbed->m_Width + x].m_MaxSpeed;
					}
				}
				else
				{
					const CTile &Tile = pGrabbed->m_pTiles[y * pGrabbed->m_Width + x];
					if(IsValidSpeedupTile(Tile.m_Index))
					{
						pGrabbed->m_pSpeedupTile[y * pGrabbed->m_Width + x].m_Type = Tile.m_Index;
						pGrabbed->m_pSpeedupTile[y * pGrabbed->m_Width + x].m_Angle = Editor()->m_SpeedupAngle;
						pGrabbed->m_pSpeedupTile[y * pGrabbed->m_Width + x].m_Force = Editor()->m_SpeedupForce;
						pGrabbed->m_pSpeedupTile[y * pGrabbed->m_Width + x].m_MaxSpeed = Editor()->m_SpeedupMaxSpeed;
					}
				}
			}
		}

		pGrabbed->m_SpeedupForce = Editor()->m_SpeedupForce;
		pGrabbed->m_SpeedupMaxSpeed = Editor()->m_SpeedupMaxSpeed;
		pGrabbed->m_SpeedupAngle = Editor()->m_SpeedupAngle;
		str_copy(pGrabbed->m_aFilename, pGrabbed->Map()->m_aFilename);
	}
	else if(m_HasSwitch)
	{
		std::shared_ptr<CLayerSwitch> pGrabbed = std::make_shared<CLayerSwitch>(pBrush->Map(), r.w, r.h);
		InitGrabbedLayer(pGrabbed, this);

		pBrush->AddLayer(pGrabbed);

		for(int y = 0; y < r.h; y++)
		{
			for(int x = 0; x < r.w; x++)
			{
				// copy the tiles
				pGrabbed->m_pTiles[y * pGrabbed->m_Width + x] = GetTile(r.x + x, r.y + y);

				// copy the switch data
				if(!Palette)
				{
					pGrabbed->m_pSwitchTile[y * pGrabbed->m_Width + x] = static_cast<CLayerSwitch *>(this)->m_pSwitchTile[(r.y + y) * m_Width + (r.x + x)];
					if(IsValidSwitchTile(pGrabbed->m_pSwitchTile[y * pGrabbed->m_Width + x].m_Type))
					{
						Editor()->m_SwitchNumber = pGrabbed->m_pSwitchTile[y * pGrabbed->m_Width + x].m_Number;
						Editor()->m_SwitchDelay = pGrabbed->m_pSwitchTile[y * pGrabbed->m_Width + x].m_Delay;
					}
				}
				else
				{
					const CTile &Tile = pGrabbed->m_pTiles[y * pGrabbed->m_Width + x];
					if(IsValidSwitchTile(Tile.m_Index))
					{
						pGrabbed->m_pSwitchTile[y * pGrabbed->m_Width + x].m_Type = Tile.m_Index;
						pGrabbed->m_pSwitchTile[y * pGrabbed->m_Width + x].m_Number = Editor()->m_SwitchNumber;
						pGrabbed->m_pSwitchTile[y * pGrabbed->m_Width + x].m_Delay = Editor()->m_SwitchDelay;
						pGrabbed->m_pSwitchTile[y * pGrabbed->m_Width + x].m_Flags = Tile.m_Flags;
					}
				}
			}
		}

		pGrabbed->m_SwitchNumber = Editor()->m_SwitchNumber;
		pGrabbed->m_SwitchDelay = Editor()->m_SwitchDelay;
		str_copy(pGrabbed->m_aFilename, pGrabbed->Map()->m_aFilename);
	}

	else if(m_HasTune)
	{
		std::shared_ptr<CLayerTune> pGrabbed = std::make_shared<CLayerTune>(pBrush->Map(), r.w, r.h);
		InitGrabbedLayer(pGrabbed, this);

		pBrush->AddLayer(pGrabbed);

		// copy the tiles
		for(int y = 0; y < r.h; y++)
		{
			for(int x = 0; x < r.w; x++)
			{
				pGrabbed->m_pTiles[y * pGrabbed->m_Width + x] = GetTile(r.x + x, r.y + y);

				if(!Palette)
				{
					pGrabbed->m_pTuneTile[y * pGrabbed->m_Width + x] = static_cast<CLayerTune *>(this)->m_pTuneTile[(r.y + y) * m_Width + (r.x + x)];
					if(IsValidTuneTile(pGrabbed->m_pTuneTile[y * pGrabbed->m_Width + x].m_Type))
					{
						Editor()->m_TuningNumber = pGrabbed->m_pTuneTile[y * pGrabbed->m_Width + x].m_Number;
					}
				}
				else
				{
					const CTile &Tile = pGrabbed->m_pTiles[y * pGrabbed->m_Width + x];
					if(IsValidTuneTile(Tile.m_Index))
					{
						pGrabbed->m_pTuneTile[y * pGrabbed->m_Width + x].m_Type = Tile.m_Index;
						pGrabbed->m_pTuneTile[y * pGrabbed->m_Width + x].m_Number = Editor()->m_TuningNumber;
					}
				}
			}
		}

		pGrabbed->m_TuningNumber = Editor()->m_TuningNumber;
		str_copy(pGrabbed->m_aFilename, pGrabbed->Map()->m_aFilename);
	}
	else // game, front and tiles layers
	{
		std::shared_ptr<CLayerTiles> pGrabbed;
		if(m_HasGame)
		{
			pGrabbed = std::make_shared<CLayerGame>(pBrush->Map(), r.w, r.h);
		}
		else if(m_HasFront)
		{
			pGrabbed = std::make_shared<CLayerFront>(pBrush->Map(), r.w, r.h);
		}
		else
		{
			pGrabbed = std::make_shared<CLayerTiles>(pBrush->Map(), r.w, r.h);
		}
		InitGrabbedLayer(pGrabbed, this);

		pBrush->AddLayer(pGrabbed);

		// copy the tiles
		for(int y = 0; y < r.h; y++)
			for(int x = 0; x < r.w; x++)
				pGrabbed->m_pTiles[y * pGrabbed->m_Width + x] = GetTile(r.x + x, r.y + y);
		str_copy(pGrabbed->m_aFilename, pGrabbed->Map()->m_aFilename);
	}

	return 1;
}

void CLayerTiles::FillSelection(bool Empty, CLayer *pBrush, CUIRect Rect)
{
	const CLayerTiles *pLt;
	if(m_Readonly || !ResolveFillBrush(Empty, pBrush, pLt))
		return;
	if(!Empty && (pLt->m_Width <= 0 || pLt->m_Height <= 0))
		return;

	Snap(&Rect);

	int sx = ConvertX(Rect.x);
	int sy = ConvertY(Rect.y);
	int w = ConvertX(Rect.w);
	int h = ConvertY(Rect.h);

	const bool Destructive = Editor()->m_BrushDrawDestructive || Empty || pLt->IsEmpty();
	CIntRect Bounds{sx, sy, w, h};
	Clamp(&Bounds);
	const int EndY = Bounds.w == 0 ? Bounds.y : Bounds.y + Bounds.h;
	for(int fy = Bounds.y; fy < EndY; fy++)
	{
		const int BrushY = Empty ? 0 : (fy - sy) % pLt->m_Height;
		for(int fx = Bounds.x; fx < Bounds.x + Bounds.w; fx++)
		{
			const int BrushX = Empty ? 0 : (fx - sx) % pLt->m_Width;

			bool HasTile = GetTile(fx, fy).m_Index;
			if(!Empty && pLt->GetTile(BrushX, BrushY).m_Index == TILE_THROUGH_CUT)
			{
				if(m_HasGame && Map()->m_pFrontLayer)
				{
					HasTile = HasTile || Map()->m_pFrontLayer->GetTile(fx, fy).m_Index;
				}
				else if(m_HasFront)
				{
					HasTile = HasTile || Map()->m_pGameLayer->GetTile(fx, fy).m_Index;
				}
			}

			if(!Destructive && HasTile)
				continue;

			SetTile(fx, fy, Empty ? CTile{TILE_AIR} : pLt->CLayerTiles::GetTile(BrushX, BrushY));
		}
	}
	FlagModified(sx, sy, w, h);
}

void CLayerTiles::BrushDraw(CLayer *pBrush, vec2 WorldPos)
{
	if(m_Readonly)
		return;

	CLayerTiles *pTileLayer = static_cast<CLayerTiles *>(pBrush);
	int sx = ConvertX(WorldPos.x);
	int sy = ConvertY(WorldPos.y);

	bool Destructive = Editor()->m_BrushDrawDestructive || pTileLayer->IsEmpty();

	for(int y = 0; y < pTileLayer->m_Height; y++)
		for(int x = 0; x < pTileLayer->m_Width; x++)
		{
			int fx = x + sx;
			int fy = y + sy;

			if(fx < 0 || fx >= m_Width || fy < 0 || fy >= m_Height)
				continue;

			bool HasTile = GetTile(fx, fy).m_Index;
			if(pTileLayer->CLayerTiles::GetTile(x, y).m_Index == TILE_THROUGH_CUT)
			{
				if(m_HasGame && Map()->m_pFrontLayer)
				{
					HasTile = HasTile || Map()->m_pFrontLayer->GetTile(fx, fy).m_Index;
				}
				else if(m_HasFront)
				{
					HasTile = HasTile || Map()->m_pGameLayer->GetTile(fx, fy).m_Index;
				}
			}

			if(!Destructive && HasTile)
				continue;

			SetTile(fx, fy, pTileLayer->CLayerTiles::GetTile(x, y));
		}

	FlagModified(sx, sy, pTileLayer->m_Width, pTileLayer->m_Height);
}

void CLayerTiles::BrushFlipX()
{
	m_pTileGrid.reset();
	BrushFlipXImpl(m_pTiles);

	if(m_HasTele || m_HasSpeedup || m_HasTune)
		return;

	bool Rotate = !(m_HasGame || m_HasFront || m_HasSwitch) || Editor()->IsAllowPlaceUnusedTiles();
	for(int y = 0; y < m_Height; y++)
		for(int x = 0; x < m_Width; x++)
			if(!Rotate && !IsRotatableTile(m_pTiles[y * m_Width + x].m_Index))
				m_pTiles[y * m_Width + x].m_Flags = 0;
			else
				m_pTiles[y * m_Width + x].m_Flags ^= (m_pTiles[y * m_Width + x].m_Flags & TILEFLAG_ROTATE) ? TILEFLAG_YFLIP : TILEFLAG_XFLIP;
}

void CLayerTiles::BrushFlipY()
{
	m_pTileGrid.reset();
	BrushFlipYImpl(m_pTiles);

	if(m_HasTele || m_HasSpeedup || m_HasTune)
		return;

	bool Rotate = !(m_HasGame || m_HasFront || m_HasSwitch) || Editor()->IsAllowPlaceUnusedTiles();
	for(int y = 0; y < m_Height; y++)
		for(int x = 0; x < m_Width; x++)
			if(!Rotate && !IsRotatableTile(m_pTiles[y * m_Width + x].m_Index))
				m_pTiles[y * m_Width + x].m_Flags = 0;
			else
				m_pTiles[y * m_Width + x].m_Flags ^= (m_pTiles[y * m_Width + x].m_Flags & TILEFLAG_ROTATE) ? TILEFLAG_XFLIP : TILEFLAG_YFLIP;
}

void CLayerTiles::BrushRotate(float Amount)
{
	m_pTileGrid.reset();
	int Rotation = (round_to_int(360.0f * Amount / (pi * 2)) / 90) % 4; // 0=0°, 1=90°, 2=180°, 3=270°
	if(Rotation < 0)
		Rotation += 4;

	if(Rotation == 1 || Rotation == 3)
	{
		// 90° rotation
		CTile *pTempData = new CTile[m_Width * m_Height];
		mem_copy(pTempData, m_pTiles, (size_t)m_Width * m_Height * sizeof(CTile));
		CTile *pDst = m_pTiles;
		bool Rotate = !(m_HasGame || m_HasFront) || Editor()->IsAllowPlaceUnusedTiles();
		for(int x = 0; x < m_Width; ++x)
			for(int y = m_Height - 1; y >= 0; --y, ++pDst)
			{
				*pDst = pTempData[y * m_Width + x];
				if(!Rotate && !IsRotatableTile(pDst->m_Index))
				{
					pDst->m_Flags = 0;
				}
				else
				{
					if(pDst->m_Flags & TILEFLAG_ROTATE)
						pDst->m_Flags ^= (TILEFLAG_YFLIP | TILEFLAG_XFLIP);
					pDst->m_Flags ^= TILEFLAG_ROTATE;
				}
			}

		std::swap(m_Width, m_Height);
		delete[] pTempData;
	}

	if(Rotation == 2 || Rotation == 3)
	{
		BrushFlipX();
		BrushFlipY();
	}
}

std::shared_ptr<CLayer> CLayerTiles::Duplicate() const
{
	return std::make_shared<CLayerTiles>(*this);
}

const char *CLayerTiles::TypeName() const
{
	return "tiles";
}

void CLayerTiles::Resize(int NewW, int NewH)
{
	m_pTileGrid.reset();
	CTile *pNewData = new CTile[NewW * NewH];
	mem_zero(pNewData, (size_t)NewW * NewH * sizeof(CTile));

	// copy old data
	for(int y = 0; y < std::min(NewH, m_Height); y++)
		mem_copy(&pNewData[y * NewW], &m_pTiles[y * m_Width], std::min(m_Width, NewW) * sizeof(CTile));

	// replace old
	delete[] m_pTiles;
	m_pTiles = pNewData;
	m_Width = NewW;
	m_Height = NewH;

	// resize tele layer if available
	if(m_HasGame && Map()->m_pTeleLayer && (Map()->m_pTeleLayer->m_Width != NewW || Map()->m_pTeleLayer->m_Height != NewH))
		Map()->m_pTeleLayer->Resize(NewW, NewH);

	// resize speedup layer if available
	if(m_HasGame && Map()->m_pSpeedupLayer && (Map()->m_pSpeedupLayer->m_Width != NewW || Map()->m_pSpeedupLayer->m_Height != NewH))
		Map()->m_pSpeedupLayer->Resize(NewW, NewH);

	// resize front layer
	if(m_HasGame && Map()->m_pFrontLayer && (Map()->m_pFrontLayer->m_Width != NewW || Map()->m_pFrontLayer->m_Height != NewH))
		Map()->m_pFrontLayer->Resize(NewW, NewH);

	// resize switch layer if available
	if(m_HasGame && Map()->m_pSwitchLayer && (Map()->m_pSwitchLayer->m_Width != NewW || Map()->m_pSwitchLayer->m_Height != NewH))
		Map()->m_pSwitchLayer->Resize(NewW, NewH);

	// resize tune layer if available
	if(m_HasGame && Map()->m_pTuneLayer && (Map()->m_pTuneLayer->m_Width != NewW || Map()->m_pTuneLayer->m_Height != NewH))
		Map()->m_pTuneLayer->Resize(NewW, NewH);
}

void CLayerTiles::Shift(EShiftDirection Direction)
{
	m_pTileGrid.reset();
	ShiftImpl(m_pTiles, Direction, Map()->m_ShiftBy);
}

void CLayerTiles::ShowInfo()
{
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	Graphics()->TextureSet(Editor()->Client()->GetDebugFont());
	Graphics()->QuadsBegin();

	int StartY = std::max(0, (int)(ScreenY0 / 32.0f) - 1);
	int StartX = std::max(0, (int)(ScreenX0 / 32.0f) - 1);
	int EndY = std::min((int)(ScreenY1 / 32.0f) + 1, m_Height);
	int EndX = std::min((int)(ScreenX1 / 32.0f) + 1, m_Width);

	for(int y = StartY; y < EndY; y++)
		for(int x = StartX; x < EndX; x++)
		{
			int c = x + y * m_Width;
			if(m_pTiles[c].m_Index)
			{
				char aBuf[4];
				if(Editor()->m_ShowTileInfo == CEditor::SHOW_TILE_HEXADECIMAL)
				{
					str_hex(aBuf, sizeof(aBuf), &m_pTiles[c].m_Index, 1);
					aBuf[2] = '\0'; // would otherwise be a space
				}
				else
				{
					str_format(aBuf, sizeof(aBuf), "%d", m_pTiles[c].m_Index);
				}
				Graphics()->QuadsText(x * 32, y * 32, 16.0f, aBuf);

				char aFlags[4] = {m_pTiles[c].m_Flags & TILEFLAG_XFLIP ? 'X' : ' ',
					m_pTiles[c].m_Flags & TILEFLAG_YFLIP ? 'Y' : ' ',
					m_pTiles[c].m_Flags & TILEFLAG_ROTATE ? 'R' : ' ',
					0};
				Graphics()->QuadsText(x * 32, y * 32 + 16, 16.0f, aFlags);
			}
			x += m_pTiles[c].m_Skip;
		}

	Graphics()->QuadsEnd();
	Graphics()->MapScreen(ScreenX0, ScreenY0, ScreenX1, ScreenY1);
}

void CLayerTiles::FillGameTiles(EGameTileOp Fill)
{
	const auto pSourceGroup = GameTileSourceGroup(*this);
	if(!pSourceGroup)
		return;

	auto GameTileOpToIndex = [](EGameTileOp Op) -> int {
		switch(Op)
		{
		case EGameTileOp::AIR: return TILE_AIR;
		case EGameTileOp::HOOKABLE: return TILE_SOLID;
		case EGameTileOp::DEATH: return TILE_DEATH;
		case EGameTileOp::UNHOOKABLE: return TILE_NOHOOK;
		case EGameTileOp::HOOKTHROUGH: return TILE_THROUGH_CUT;
		case EGameTileOp::FREEZE: return TILE_FREEZE;
		case EGameTileOp::UNFREEZE: return TILE_UNFREEZE;
		case EGameTileOp::DEEP_FREEZE: return TILE_DFREEZE;
		case EGameTileOp::DEEP_UNFREEZE: return TILE_DUNFREEZE;
		case EGameTileOp::BLUE_CHECK_TELE: return TILE_TELECHECKIN;
		case EGameTileOp::RED_CHECK_TELE: return TILE_TELECHECKINEVIL;
		case EGameTileOp::LIVE_FREEZE: return TILE_LFREEZE;
		case EGameTileOp::LIVE_UNFREEZE: return TILE_LUNFREEZE;
		default: return -1;
		}
	};

	const int Result = GameTileOpToIndex(Fill);
	if(Result < 0)
		return;

	CEditorMap *pMap = Map();
	const int OffsetX = -(pSourceGroup->m_OffsetX / 32);
	const int OffsetY = -(pSourceGroup->m_OffsetY / 32);
	const bool UseTeleLayer = Result == TILE_TELECHECKIN || Result == TILE_TELECHECKINEVIL;
	const bool NeedsTeleLayer = UseTeleLayer && !pMap->m_pTeleLayer;
	auto pTeleLayer = pMap->m_pTeleLayer;
	const auto &pGameLayer = pMap->m_pGameLayer;
	std::shared_ptr<CLayerTiles> pTarget = pGameLayer;
	if(UseTeleLayer && pTeleLayer)
		pTarget = pTeleLayer;

	// 首次创建传送层时仍可按装饰层的尺寸扩张游戏层。
	const int MinWidth = NeedsTeleLayer ? std::max(m_Width, pTarget->m_Width) : pTarget->m_Width;
	const int MinHeight = NeedsTeleLayer ? std::max(m_Height, pTarget->m_Height) : pTarget->m_Height;
	const int64_t Width = std::max<int64_t>(MinWidth, (int64_t)m_Width + OffsetX);
	const int64_t Height = std::max<int64_t>(MinHeight, (int64_t)m_Height + OffsetY);
	const bool NeedsResize = Width != pTarget->m_Width || Height != pTarget->m_Height;
	if(NeedsResize)
	{
		if(!TileLayerSizeFits(Width, Height, MaxTileLayerCells(*pMap, true)))
		{
			ShowTileLayerSizeError(Editor());
			return;
		}

		// 尺寸不一致时，自动扩层及其撤销会用同一个尺寸重建所有物理层。
		const auto SizeMatchesGame = [&pGameLayer](const auto &pLayer) {
			return !pLayer || (pLayer->m_Width == pGameLayer->m_Width && pLayer->m_Height == pGameLayer->m_Height);
		};
		if(!SizeMatchesGame(pMap->m_pFrontLayer) || !SizeMatchesGame(pTeleLayer) || !SizeMatchesGame(pMap->m_pSpeedupLayer) || !SizeMatchesGame(pMap->m_pSwitchLayer) || !SizeMatchesGame(pMap->m_pTuneLayer))
		{
			Editor()->ShowFileDialogError("%s", Localize("The game and physics layers must have matching dimensions before they can be extended.", "Editor"));
			return;
		}
	}

	m_FillGameTile = Result;
	std::vector<std::shared_ptr<IEditorAction>> vpActions;
	const auto &pGameGroup = pMap->m_pGameGroup;
	const int GameGroupIndex = std::find(pMap->m_vpGroups.begin(), pMap->m_vpGroups.end(), pGameGroup) - pMap->m_vpGroups.begin();
	if(NeedsTeleLayer)
	{
		pTeleLayer = CreateTeleLayerForGameTiles(pMap);
		pTarget = pTeleLayer;
		vpActions.push_back(std::make_shared<CEditorActionAddLayer>(pMap, GameGroupIndex, pGameGroup->m_vpLayers.size() - 1));
	}

	if(NeedsResize)
	{
		const std::map<int, std::shared_ptr<CLayer>> SavedLayers{{LAYERTYPE_TILES, pTarget->Duplicate()}};
		const int LayerIndex = std::find(pGameGroup->m_vpLayers.begin(), pGameGroup->m_vpLayers.end(), pTarget) - pGameGroup->m_vpLayers.begin();
		const int PrevW = pTarget->m_Width;
		const int PrevH = pTarget->m_Height;
		const int NewW = (int)Width;
		const int NewH = (int)Height;
		pTarget->Resize(NewW, NewH);
		if(PrevW != NewW)
		{
			auto pAction = std::make_shared<CEditorActionEditLayerTilesProp>(pMap, GameGroupIndex, LayerIndex, ETilesProp::PROP_WIDTH, PrevW, NewW);
			pAction->SetSavedLayers(SavedLayers);
			vpActions.push_back(pAction);
		}
		if(PrevH != NewH)
		{
			auto pAction = std::make_shared<CEditorActionEditLayerTilesProp>(pMap, GameGroupIndex, LayerIndex, ETilesProp::PROP_HEIGHT, PrevH, NewH);
			pAction->SetSavedLayers(SavedLayers);
			vpActions.push_back(pAction);
		}
	}

	int Changes = 0;
	for(int y = std::max(0, -OffsetY); y < m_Height; y++)
	{
		for(int x = std::max(0, -OffsetX); x < m_Width; x++)
		{
			if(GetTile(x, y).m_Index == TILE_AIR)
				continue;
			++Changes;

			const int TargetX = x + OffsetX;
			const int TargetY = y + OffsetY;
			if(UseTeleLayer)
			{
				const int TileIndex = TargetY * pTeleLayer->m_Width + TargetX;
				CTile &Tile = pTeleLayer->m_pTiles[TileIndex];
				CTeleTile &TeleTile = pTeleLayer->m_pTeleTile[TileIndex];
				const STeleTileStateChange::SData Previous{TeleTile.m_Number, TeleTile.m_Type, Tile.m_Index};
				Tile.m_Index = Result;
				TeleTile.m_Number = 1;
				TeleTile.m_Type = Result;
				pTeleLayer->RecordStateChange(TargetX, TargetY, Previous, {TeleTile.m_Number, TeleTile.m_Type, Tile.m_Index});
			}
			else
			{
				pGameLayer->SetTile(TargetX, TargetY, CTile{(unsigned char)Result});
			}
		}
	}

	if(Changes != 0 || !vpActions.empty())
		pMap->OnModify();
	vpActions.push_back(std::make_shared<CEditorBrushDrawAction>(pMap, GameGroupIndex));
	char aDisplay[256];
	if(UseTeleLayer)
		str_format(aDisplay, sizeof(aDisplay), Localize("Construct 'tele' game tiles (x%d)", "Editor"), Changes);
	else
		str_format(aDisplay, sizeof(aDisplay), Localize("Construct '%s' game tiles (x%d)", "Editor"), Localize(GAME_TILE_OP_NAMES[(int)Fill], "Editor"), Changes);
	pMap->m_EditorHistory.RecordAction(std::make_shared<CEditorActionBulk>(pMap, vpActions, aDisplay, true));
}

bool CLayerTiles::CanFillGameTiles() const
{
	return GameTileSourceGroup(*this) != nullptr;
}

CUi::EPopupMenuFunctionResult CLayerTiles::RenderProperties(CUIRect *pToolBox)
{
	CUIRect Button;

	const bool EntitiesLayer = IsEntitiesLayer();

	if(CanFillGameTiles())
	{
		pToolBox->HSplitBottom(12.0f, pToolBox, &Button);
		static int s_GameTilesButton = 0;

		auto GameTileToOp = [](int TileIndex) -> EGameTileOp {
			switch(TileIndex)
			{
			case TILE_AIR: return EGameTileOp::AIR;
			case TILE_SOLID: return EGameTileOp::HOOKABLE;
			case TILE_DEATH: return EGameTileOp::DEATH;
			case TILE_NOHOOK: return EGameTileOp::UNHOOKABLE;
			case TILE_THROUGH_CUT: return EGameTileOp::HOOKTHROUGH;
			case TILE_FREEZE: return EGameTileOp::FREEZE;
			case TILE_UNFREEZE: return EGameTileOp::UNFREEZE;
			case TILE_DFREEZE: return EGameTileOp::DEEP_FREEZE;
			case TILE_DUNFREEZE: return EGameTileOp::DEEP_UNFREEZE;
			case TILE_TELECHECKIN: return EGameTileOp::BLUE_CHECK_TELE;
			case TILE_TELECHECKINEVIL: return EGameTileOp::RED_CHECK_TELE;
			case TILE_LFREEZE: return EGameTileOp::LIVE_FREEZE;
			case TILE_LUNFREEZE: return EGameTileOp::LIVE_UNFREEZE;
			default: return EGameTileOp::AIR;
			}
		};

		char aBuf[128];
		str_copy(aBuf, Localize("Game tiles", "Editor"));
		if(m_LiveGameTiles)
		{
			auto TileOp = GameTileToOp(m_FillGameTile);
			if(TileOp != EGameTileOp::AIR)
				str_format(aBuf, sizeof(aBuf), Localize("Game tiles: %s", "Editor"), Localize(GAME_TILE_OP_NAMES[(size_t)TileOp], "Editor"));
		}
		if(Editor()->DoButton_Editor(&s_GameTilesButton, aBuf, 0, &Button, BUTTONFLAG_LEFT, Localize("Construct game tiles from this layer.", "Editor tile action")))
			Editor()->PopupSelectGametileOpInvoke(Editor()->Ui()->MouseX(), Editor()->Ui()->MouseY());
		const int Selected = Editor()->PopupSelectGameTileOpResult();
		FillGameTiles((EGameTileOp)Selected);
	}

	if(Map()->m_pGameLayer.get() != this)
	{
		if(m_Image >= 0 && (size_t)m_Image < Map()->m_vpImages.size() && Map()->m_vpImages[m_Image]->m_Automapper.IsLoaded() && m_AutomapperConfig != -1)
		{
			pToolBox->HSplitBottom(2.0f, pToolBox, nullptr);
			pToolBox->HSplitBottom(12.0f, pToolBox, &Button);
			if(m_Seed != 0)
			{
				CUIRect ButtonAuto;
				Button.VSplitRight(16.0f, &Button, &ButtonAuto);
				Button.VSplitRight(2.0f, &Button, nullptr);
				static int s_AutomapperButtonAuto = 0;
				if(Editor()->DoButton_Editor(&s_AutomapperButtonAuto, Localize("A", "Editor automapper"), m_AutoAutomapper, &ButtonAuto, BUTTONFLAG_LEFT, Localize("Automatically run the automapper after modifications.", "Editor")))
				{
					m_AutoAutomapper = !m_AutoAutomapper;
					FlagModified(0, 0, m_Width, m_Height);
					if(!m_TilesHistory.empty()) // Sometimes pressing that button causes the automap to run so we should be able to undo that
					{
						// record undo
						Map()->m_EditorHistory.RecordAction(std::make_shared<CEditorActionTileChanges>(Map(), Editor()->Map()->m_SelectedGroup, Editor()->Map()->m_vSelectedLayers[0], Localize("Automap", "Editor"), m_TilesHistory));
						ClearHistory();
					}
				}
			}

			static int s_AutomapperButton = 0;
			if(Editor()->DoButton_Editor(&s_AutomapperButton, Localize("Automap", "Editor"), 0, &Button, BUTTONFLAG_LEFT, Localize("Run the automapper.", "Editor")))
			{
				Map()->m_vpImages[m_Image]->m_Automapper.Proceed(this, Map()->m_pGameLayer.get(), m_AutomapperReference, m_AutomapperConfig, m_Seed);
				// record undo
				Map()->m_EditorHistory.RecordAction(std::make_shared<CEditorActionTileChanges>(Map(), Editor()->Map()->m_SelectedGroup, Editor()->Map()->m_vSelectedLayers[0], Localize("Automap", "Editor"), m_TilesHistory));
				ClearHistory();
				return CUi::POPUP_CLOSE_CURRENT;
			}
		}
	}

	const int MaxCells = MaxTileLayerCells(*Map(), ResizeAffectsGameLayers(*this));
	const int MaxWidth = std::clamp(MaxCells / std::max(1, m_Height), 1, 100000);
	const int MaxHeight = std::clamp(MaxCells / std::max(1, m_Width), 1, 100000);
	CProperty aProps[] = {
		{Localize("Width", "Editor"), m_Width, PROPTYPE_INT, std::min(2, MaxWidth), MaxWidth},
		{Localize("Height", "Editor"), m_Height, PROPTYPE_INT, std::min(2, MaxHeight), MaxHeight},
		{Localize("shift", "Editor tile shift"), 0, PROPTYPE_SHIFT, 0, 0},
		{Localize("Shift by", "Editor tile shift amount"), Map()->m_ShiftBy, PROPTYPE_INT, 1, 100000},
		{Localize("Image", "Editor"), m_Image, PROPTYPE_IMAGE, 0, 0},
		{Localize("Color", "Editor"), PackColor(m_Color), PROPTYPE_COLOR, 0, 0},
		{Localize("Color Env", "Editor"), m_ColorEnv + 1, PROPTYPE_ENVELOPE, 0, 0},
		{Localize("Color TO", "Editor"), m_ColorEnvOffset, PROPTYPE_INT, -1000000, 1000000},
		{Localize("Auto Rule", "Editor"), m_AutomapperConfig, PROPTYPE_AUTOMAPPER, m_Image, 0},
		{Localize("Reference", "Editor"), m_AutomapperReference, PROPTYPE_AUTOMAPPER_REFERENCE, 0, 0},
		{Localize("Live Gametiles", "Editor"), m_LiveGameTiles, PROPTYPE_BOOL, 0, 1},
		{Localize("Seed", "Editor"), m_Seed, PROPTYPE_INT, 0, 1000000000},
		{nullptr},
	};

	if(EntitiesLayer) // remove the image and color properties if this is a game layer
	{
		aProps[(int)ETilesProp::PROP_IMAGE].m_pName = nullptr;
		aProps[(int)ETilesProp::PROP_COLOR].m_pName = nullptr;
		aProps[(int)ETilesProp::PROP_AUTOMAPPER].m_pName = nullptr;
		aProps[(int)ETilesProp::PROP_AUTOMAPPER_REFERENCE].m_pName = nullptr;
	}
	if(m_Image == -1)
	{
		aProps[(int)ETilesProp::PROP_AUTOMAPPER].m_pName = nullptr;
		aProps[(int)ETilesProp::PROP_AUTOMAPPER_REFERENCE].m_pName = nullptr;
		aProps[(int)ETilesProp::PROP_SEED].m_pName = nullptr;
	}

	static int s_aIds[(int)ETilesProp::NUM_PROPS] = {0};
	int NewVal = 0;
	auto [State, Prop] = Editor()->DoPropertiesWithState<ETilesProp>(pToolBox, aProps, s_aIds, &NewVal);

	Map()->m_LayerTilesPropTracker.Begin(this, Prop, State);
	Map()->m_EditorHistory.BeginBulk();

	if(Prop == ETilesProp::PROP_WIDTH)
	{
		if(NewVal > 1000 && !Editor()->m_LargeLayerWasWarned)
		{
			Editor()->m_PopupEventType = CEditor::POPEVENT_LARGELAYER;
			Editor()->m_PopupEventActivated = true;
			Editor()->m_LargeLayerWasWarned = true;
		}
		Resize(NewVal, m_Height);
	}
	else if(Prop == ETilesProp::PROP_HEIGHT)
	{
		if(NewVal > 1000 && !Editor()->m_LargeLayerWasWarned)
		{
			Editor()->m_PopupEventType = CEditor::POPEVENT_LARGELAYER;
			Editor()->m_PopupEventActivated = true;
			Editor()->m_LargeLayerWasWarned = true;
		}
		Resize(m_Width, NewVal);
	}
	else if(Prop == ETilesProp::PROP_SHIFT)
	{
		Shift((EShiftDirection)NewVal);
	}
	else if(Prop == ETilesProp::PROP_SHIFT_BY)
	{
		Map()->m_ShiftBy = NewVal;
	}
	else if(Prop == ETilesProp::PROP_IMAGE)
	{
		m_Image = NewVal;
		if(NewVal == -1)
		{
			m_Image = -1;
		}
		else
		{
			m_Image = NewVal % Map()->m_vpImages.size();
			m_AutomapperConfig = -1;

			if(Map()->m_vpImages[m_Image]->m_Width % 16 != 0 || Map()->m_vpImages[m_Image]->m_Height % 16 != 0)
			{
				Editor()->m_PopupEventType = CEditor::POPEVENT_IMAGEDIV16;
				Editor()->m_PopupEventActivated = true;
				m_Image = -1;
			}
		}
	}
	else if(Prop == ETilesProp::PROP_COLOR)
	{
		m_Color = UnpackColor(NewVal);
	}
	else if(Prop == ETilesProp::PROP_COLOR_ENV)
	{
		int Index = std::clamp(NewVal - 1, -1, (int)Map()->m_vpEnvelopes.size() - 1);
		const int Step = (Index - m_ColorEnv) % 2;
		if(Step != 0)
		{
			for(; Index >= -1 && Index < (int)Map()->m_vpEnvelopes.size(); Index += Step)
			{
				if(Index == -1 || Map()->m_vpEnvelopes[Index]->GetChannels() == 4)
				{
					m_ColorEnv = Index;
					break;
				}
			}
		}
	}
	else if(Prop == ETilesProp::PROP_COLOR_ENV_OFFSET)
	{
		m_ColorEnvOffset = NewVal;
	}
	else if(Prop == ETilesProp::PROP_SEED)
	{
		m_Seed = NewVal;
	}
	else if(Prop == ETilesProp::PROP_AUTOMAPPER)
	{
		if(m_Image >= 0 && Map()->m_vpImages[m_Image]->m_Automapper.ConfigNamesNum() > 0 && NewVal >= 0)
			m_AutomapperConfig = NewVal % Map()->m_vpImages[m_Image]->m_Automapper.ConfigNamesNum();
		else
			m_AutomapperConfig = -1;
	}
	else if(Prop == ETilesProp::PROP_AUTOMAPPER_REFERENCE)
	{
		m_AutomapperReference = NewVal;
	}
	else if(Prop == ETilesProp::PROP_LIVE_GAMETILES)
	{
		m_LiveGameTiles = NewVal != 0;
	}

	Map()->m_LayerTilesPropTracker.End(Prop, State);

	// Check if modified property could have an effect on automapper
	if((State == EEditState::END || State == EEditState::ONE_GO) && HasAutomapEffect(Prop))
	{
		FlagModified(0, 0, m_Width, m_Height);

		// Record undo if automapper was ran
		if(m_AutoAutomapper && !m_TilesHistory.empty())
		{
			Map()->m_EditorHistory.RecordAction(std::make_shared<CEditorActionTileChanges>(Map(), Editor()->Map()->m_SelectedGroup, Editor()->Map()->m_vSelectedLayers[0], Localize("Automap", "Editor"), m_TilesHistory));
			ClearHistory();
		}
	}

	// End undo bulk, taking the first action display as the displayed text in the history
	// This is usually the resulting text of the edit layer tiles prop action
	// Since we may also squeeze a tile changes action, we want both to appear as one, thus using a bulk
	Map()->m_EditorHistory.EndBulk(0);

	return CUi::POPUP_KEEP_OPEN;
}

bool CLayerTiles::ApplyCommonProperties(SCommonPropState &State, CEditorMap *pEditorMap, const std::vector<std::shared_ptr<CLayerTiles>> &vpLayers, const std::vector<int> &vLayerIndices)
{
	CEditor *pEditor = pEditorMap->Editor();
	const bool HasModifiedSize = (State.m_Modified & SCommonPropState::MODIFIED_SIZE) != 0;
	const bool HasModifiedColor = (State.m_Modified & SCommonPropState::MODIFIED_COLOR) != 0;

	if(HasModifiedSize)
	{
		// 撤销和重做会逐轴调整尺寸，期间也不能超过数据块的容量。
		const auto SizeFits = [&](const auto &pLayer) {
			const int MaxCells = MaxTileLayerCells(*pEditorMap, ResizeAffectsGameLayers(*pLayer));
			return State.m_Width > 0 && State.m_Height > 0 &&
			       TileLayerSizeFits(std::max(State.m_Width, pLayer->m_Width), std::max(State.m_Height, pLayer->m_Height), MaxCells);
		};
		if(!std::all_of(vpLayers.begin(), vpLayers.end(), SizeFits))
		{
			ShowTileLayerSizeError(pEditor);
			return false;
		}
	}

	std::vector<std::shared_ptr<IEditorAction>> vpActions;
	int j = 0;
	int GroupIndex = pEditorMap->m_SelectedGroup;
	for(const auto &pLayer : vpLayers)
	{
		int LayerIndex = vLayerIndices[j++];
		if(HasModifiedSize)
		{
			std::map<int, std::shared_ptr<CLayer>> SavedLayers;
			SavedLayers[LAYERTYPE_TILES] = pLayer->Duplicate();
			if(ResizeAffectsGameLayers(*pLayer))
			{
				if(pEditorMap->m_pFrontLayer && !pLayer->m_HasFront)
					SavedLayers[LAYERTYPE_FRONT] = pEditorMap->m_pFrontLayer->Duplicate();
				if(pEditorMap->m_pTeleLayer && !pLayer->m_HasTele)
					SavedLayers[LAYERTYPE_TELE] = pEditorMap->m_pTeleLayer->Duplicate();
				if(pEditorMap->m_pSwitchLayer && !pLayer->m_HasSwitch)
					SavedLayers[LAYERTYPE_SWITCH] = pEditorMap->m_pSwitchLayer->Duplicate();
				if(pEditorMap->m_pSpeedupLayer && !pLayer->m_HasSpeedup)
					SavedLayers[LAYERTYPE_SPEEDUP] = pEditorMap->m_pSpeedupLayer->Duplicate();
				if(pEditorMap->m_pTuneLayer && !pLayer->m_HasTune)
					SavedLayers[LAYERTYPE_TUNE] = pEditorMap->m_pTuneLayer->Duplicate();
				if(!pLayer->m_HasGame)
					SavedLayers[LAYERTYPE_GAME] = pEditorMap->m_pGameLayer->Duplicate();
			}

			int PrevW = pLayer->m_Width;
			int PrevH = pLayer->m_Height;
			pLayer->Resize(State.m_Width, State.m_Height);

			if(PrevW != State.m_Width)
			{
				std::shared_ptr<CEditorActionEditLayerTilesProp> pAction;
				vpActions.push_back(pAction = std::make_shared<CEditorActionEditLayerTilesProp>(pEditorMap, GroupIndex, LayerIndex, ETilesProp::PROP_WIDTH, PrevW, State.m_Width));
				pAction->SetSavedLayers(SavedLayers);
			}

			if(PrevH != State.m_Height)
			{
				std::shared_ptr<CEditorActionEditLayerTilesProp> pAction;
				vpActions.push_back(pAction = std::make_shared<CEditorActionEditLayerTilesProp>(pEditorMap, GroupIndex, LayerIndex, ETilesProp::PROP_HEIGHT, PrevH, State.m_Height));
				pAction->SetSavedLayers(SavedLayers);
			}
		}

		if(HasModifiedColor && !pLayer->IsEntitiesLayer())
		{
			const int PackedColor = PackColor(pLayer->m_Color);
			pLayer->m_Color = UnpackColor(State.m_Color);
			vpActions.push_back(std::make_shared<CEditorActionEditLayerTilesProp>(pEditorMap, GroupIndex, LayerIndex, ETilesProp::PROP_COLOR, PackedColor, State.m_Color));
		}

		pLayer->FlagModified(0, 0, pLayer->m_Width, pLayer->m_Height);
	}
	State.m_Modified = 0;

	char aDisplay[256];
	str_format(aDisplay, sizeof(aDisplay), Localize("Edit %d layers common property: %s", "Editor"), (int)vpLayers.size(), HasModifiedColor && HasModifiedSize ? Localize("color, size", "Editor") : (HasModifiedColor ? Localize("Color", "Editor") : Localize("size", "Editor")));
	pEditorMap->m_EditorHistory.RecordAction(std::make_shared<CEditorActionBulk>(pEditorMap, vpActions, aDisplay));
	return true;
}

CUi::EPopupMenuFunctionResult CLayerTiles::RenderCommonProperties(SCommonPropState &State, CEditorMap *pEditorMap, CUIRect *pToolbox, std::vector<std::shared_ptr<CLayerTiles>> &vpLayers, std::vector<int> &vLayerIndices)
{
	CEditor *pEditor = pEditorMap->Editor();
	if(State.m_Modified)
	{
		CUIRect Commit;
		pToolbox->HSplitBottom(20.0f, pToolbox, &Commit);
		static int s_CommitButton = 0;
		if(pEditor->DoButton_Editor(&s_CommitButton, Localize("Commit", "Editor"), 0, &Commit, BUTTONFLAG_LEFT, Localize("Apply the changes.", "Editor")))
		{
			if(!ApplyCommonProperties(State, pEditorMap, vpLayers, vLayerIndices))
				return CUi::POPUP_KEEP_OPEN;
		}
	}
	else
	{
		for(auto &pLayer : vpLayers)
		{
			if(pLayer->m_Width > State.m_Width)
				State.m_Width = pLayer->m_Width;
			if(pLayer->m_Height > State.m_Height)
				State.m_Height = pLayer->m_Height;
		}

		State.m_Color = PackColor(vpLayers[0]->m_Color);
	}

	{
		CUIRect Warning;
		pToolbox->HSplitTop(13.0f, &Warning, pToolbox);
		Warning.HMargin(0.5f, &Warning);

		pEditor->TextRender()->TextColor(ColorRGBA(1.0f, 0.0f, 0.0f, 1.0f));
		SLabelProperties Props;
		Props.m_MaxWidth = Warning.w;
		pEditor->Ui()->DoLabel(&Warning, Localize("Editing multiple layers", "Editor"), 9.0f, TEXTALIGN_ML, Props);
		pEditor->TextRender()->TextColor(ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f));
		pToolbox->HSplitTop(2.0f, nullptr, pToolbox);
	}

	CProperty aProps[] = {
		{Localize("Width", "Editor"), State.m_Width, PROPTYPE_INT, 2, 100000},
		{Localize("Height", "Editor"), State.m_Height, PROPTYPE_INT, 2, 100000},
		{Localize("shift", "Editor tile shift"), 0, PROPTYPE_SHIFT, 0, 0},
		{Localize("Shift by", "Editor tile shift amount"), pEditorMap->m_ShiftBy, PROPTYPE_INT, 1, 100000},
		{Localize("Color", "Editor"), State.m_Color, PROPTYPE_COLOR, 0, 0},
		{nullptr},
	};

	static int s_aIds[(int)ETilesCommonProp::NUM_PROPS] = {0};
	int NewVal = 0;
	auto [PropState, Prop] = pEditor->DoPropertiesWithState<ETilesCommonProp>(pToolbox, aProps, s_aIds, &NewVal);

	pEditorMap->m_LayerTilesCommonPropTracker.m_vpLayers = vpLayers;
	pEditorMap->m_LayerTilesCommonPropTracker.m_vLayerIndices = vLayerIndices;

	pEditorMap->m_LayerTilesCommonPropTracker.Begin(nullptr, Prop, PropState);

	if(Prop == ETilesCommonProp::PROP_WIDTH)
	{
		if(NewVal > 1000 && !pEditor->m_LargeLayerWasWarned)
		{
			pEditor->m_PopupEventType = CEditor::POPEVENT_LARGELAYER;
			pEditor->m_PopupEventActivated = true;
			pEditor->m_LargeLayerWasWarned = true;
		}
		State.m_Width = NewVal;
	}
	else if(Prop == ETilesCommonProp::PROP_HEIGHT)
	{
		if(NewVal > 1000 && !pEditor->m_LargeLayerWasWarned)
		{
			pEditor->m_PopupEventType = CEditor::POPEVENT_LARGELAYER;
			pEditor->m_PopupEventActivated = true;
			pEditor->m_LargeLayerWasWarned = true;
		}
		State.m_Height = NewVal;
	}
	else if(Prop == ETilesCommonProp::PROP_SHIFT)
	{
		for(auto &pLayer : vpLayers)
			pLayer->Shift((EShiftDirection)NewVal);
	}
	else if(Prop == ETilesCommonProp::PROP_SHIFT_BY)
	{
		pEditorMap->m_ShiftBy = NewVal;
	}
	else if(Prop == ETilesCommonProp::PROP_COLOR)
	{
		State.m_Color = NewVal;
	}

	pEditorMap->m_LayerTilesCommonPropTracker.End(Prop, PropState);

	if(PropState == EEditState::END || PropState == EEditState::ONE_GO)
	{
		if(Prop == ETilesCommonProp::PROP_WIDTH || Prop == ETilesCommonProp::PROP_HEIGHT)
		{
			State.m_Modified |= SCommonPropState::MODIFIED_SIZE;
		}
		else if(Prop == ETilesCommonProp::PROP_COLOR)
		{
			State.m_Modified |= SCommonPropState::MODIFIED_COLOR;
		}
	}

	return CUi::POPUP_KEEP_OPEN;
}

void CLayerTiles::InvalidateTiles(int X, int Y, int Width, int Height) const
{
	if(m_pTileGrid)
		m_pTileGrid->Invalidate(X, Y, Width, Height);
}

void CLayerTiles::FlagModified(int x, int y, int w, int h)
{
	InvalidateTiles(x, y, w, h);
	Map()->OnModify();
	if(m_Seed != 0 && m_AutomapperConfig != -1 && m_AutoAutomapper && m_Image >= 0)
	{
		Map()->m_vpImages[m_Image]->m_Automapper.ProceedLocalized(this, Map()->m_pGameLayer.get(), m_AutomapperReference, m_AutomapperConfig, m_Seed, x, y, w, h);
	}
}

bool CLayerTiles::IsEnvelopeUsed(int EnvelopeIndex) const
{
	return m_ColorEnv == EnvelopeIndex;
}

bool CLayerTiles::IsImageUsed(int ImageIndex) const
{
	return m_Image == ImageIndex;
}

void CLayerTiles::ModifyImageIndex(const FIndexModifyFunction &IndexModifyFunction)
{
	IndexModifyFunction(&m_Image);
}

void CLayerTiles::ModifyEnvelopeIndex(const FIndexModifyFunction &IndexModifyFunction)
{
	IndexModifyFunction(&m_ColorEnv);
}

void CLayerTiles::ShowPreventUnusedTilesWarning()
{
	if(!Editor()->m_PreventUnusedTilesWasWarned)
	{
		Editor()->m_PopupEventType = CEditor::POPEVENT_PREVENTUNUSEDTILES;
		Editor()->m_PopupEventActivated = true;
		Editor()->m_PreventUnusedTilesWasWarned = true;
	}
}

bool CLayerTiles::HasAutomapEffect(ETilesProp Prop)
{
	switch(Prop)
	{
	case ETilesProp::PROP_WIDTH:
	case ETilesProp::PROP_HEIGHT:
	case ETilesProp::PROP_SHIFT:
	case ETilesProp::PROP_IMAGE:
	case ETilesProp::PROP_AUTOMAPPER:
	case ETilesProp::PROP_SEED:
		return true;
	default:
		return false;
	}
	return false;
}
