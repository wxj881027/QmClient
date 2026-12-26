/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "render_map.h"

#include "render_screen.h"

#include <base/math.h>

#include <engine/graphics.h>
#include <engine/map.h>
#include <engine/shared/config.h>
#include <engine/shared/datafile.h>
#include <engine/shared/map.h>
#include <engine/textrender.h>

#include <generated/client_data.h>

#include <game/mapitems.h>
#include <game/mapitems_ex.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iterator>

using namespace std::chrono_literals;

void CRenderMap::Init(IGraphics *pGraphics, ITextRender *pTextRender)
{
	m_pGraphics = pGraphics;
	m_pTextRender = pTextRender;
}

void CRenderMap::ForceRenderQuads(const CQuad *pQuads, int NumQuads, const IEnvelopeEval *pEnvEval, float Alpha)
{
	Graphics()->TrianglesBegin();
	float Conv = 1 / 255.0f;
	for(int i = 0; i < NumQuads; i++)
	{
		const CQuad *pQuad = &pQuads[i];

		ColorRGBA Color = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
		pEnvEval->EnvelopeEval(pQuad->m_ColorEnvOffset, pQuad->m_ColorEnv, Color, 4);

		if(Color.a <= 0.0f)
			continue;

		Graphics()->QuadsSetSubsetFree(
			fx2f(pQuad->m_aTexcoords[0].x), fx2f(pQuad->m_aTexcoords[0].y),
			fx2f(pQuad->m_aTexcoords[1].x), fx2f(pQuad->m_aTexcoords[1].y),
			fx2f(pQuad->m_aTexcoords[2].x), fx2f(pQuad->m_aTexcoords[2].y),
			fx2f(pQuad->m_aTexcoords[3].x), fx2f(pQuad->m_aTexcoords[3].y));

		ColorRGBA Position = ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f);
		pEnvEval->EnvelopeEval(pQuad->m_PosEnvOffset, pQuad->m_PosEnv, Position, 3);
		const vec2 Offset = vec2(Position.r, Position.g);
		const float Rotation = Position.b / 180.0f * pi;
		if(!std::isfinite(Rotation) || !std::isfinite(Offset.x) || !std::isfinite(Offset.y))
			continue;

		Graphics()->SetColor4(
			ColorRGBA(pQuad->m_aColors[0].r, pQuad->m_aColors[0].g, pQuad->m_aColors[0].b, pQuad->m_aColors[0].a * Alpha).Multiply(Color).Multiply(Conv),
			ColorRGBA(pQuad->m_aColors[1].r, pQuad->m_aColors[1].g, pQuad->m_aColors[1].b, pQuad->m_aColors[1].a * Alpha).Multiply(Color).Multiply(Conv),
			ColorRGBA(pQuad->m_aColors[3].r, pQuad->m_aColors[3].g, pQuad->m_aColors[3].b, pQuad->m_aColors[3].a * Alpha).Multiply(Color).Multiply(Conv),
			ColorRGBA(pQuad->m_aColors[2].r, pQuad->m_aColors[2].g, pQuad->m_aColors[2].b, pQuad->m_aColors[2].a * Alpha).Multiply(Color).Multiply(Conv));

		vec2 aPoints[4];
		if(Rotation == 0.0f)
		{
			for(size_t PointIndex = 0; PointIndex < std::size(aPoints); ++PointIndex)
			{
				const CPoint &Point = pQuad->m_aPoints[PointIndex];
				aPoints[PointIndex] = vec2(fx2f(Point.x), fx2f(Point.y));
			}
		}
		else
		{
			const CPoint &Center = pQuad->m_aPoints[4];
			const float Cos = std::cos(Rotation);
			const float Sin = std::sin(Rotation);
			for(size_t PointIndex = 0; PointIndex < std::size(aPoints); ++PointIndex)
			{
				const CPoint &Point = pQuad->m_aPoints[PointIndex];
				const float X = static_cast<int64_t>(Point.x) - Center.x;
				const float Y = static_cast<int64_t>(Point.y) - Center.y;
				// 保留旧定点截断，旋转后的坐标直接转成用于绘制的世界坐标。
				aPoints[PointIndex] = vec2(
					std::trunc(X * Cos - Y * Sin + Center.x) / fxpscale,
					std::trunc(X * Sin + Y * Cos + Center.y) / fxpscale);
			}
		}

		IGraphics::CFreeformItem Freeform(aPoints[0] + Offset, aPoints[1] + Offset, aPoints[2] + Offset, aPoints[3] + Offset);
		Graphics()->QuadsDrawFreeform(&Freeform, 1);
	}
	Graphics()->TrianglesEnd();
}

namespace
{
	// 默认无缓冲缩放上限在最大投影视口下约有 140 万格。
	constexpr int64_t MAX_IMMEDIATE_TILE_VISITS = 2 * 1024 * 1024;

	bool CanDrawImmediateTileRange(const MapRenderScreen::STileRange &Range)
	{
		const int64_t Columns = static_cast<int64_t>(Range.m_X1) - Range.m_X0;
		const int64_t Rows = static_cast<int64_t>(Range.m_Y1) - Range.m_Y0;
		return Columns > 0 && Rows > 0 && Columns * Rows <= MAX_IMMEDIATE_TILE_VISITS;
	}

	bool PrepareImmediateTilemapRange(MapRenderScreen::STileRange &Range, int Width, int Height, int RenderFlags)
	{
		if(Width <= 0 || Height <= 0)
			return false;
		const bool LimitWork = (RenderFlags & TILERENDERFLAG_LIMIT_IMMEDIATE_WORK) != 0;
		if((RenderFlags & TILERENDERFLAG_EXTEND) && (!LimitWork || CanDrawImmediateTileRange(Range)))
			return true;

		// 视口太大时先去掉重复边缘，地图本体仍按原来的格子绘制。
		Range.m_X0 = std::max(0, Range.m_X0);
		Range.m_Y0 = std::max(0, Range.m_Y0);
		Range.m_X1 = std::min(Width, Range.m_X1);
		Range.m_Y1 = std::min(Height, Range.m_Y1);
		return !LimitWork || CanDrawImmediateTileRange(Range);
	}

	// 兼容渲染按原遍历顺序累积相同的采样区域。固定容量不随视口或地图放大。
	class CImmediateTileBatch
	{
		IGraphics *m_pGraphics;
		float m_Scale;
		bool m_TextureArrays;
		float m_Frac = 0.0f;
		float m_Nudge = 0.0f;
		int m_Index = -1;
		int m_Flags = 0;
		IGraphics::CQuadItem m_aQuads[128];
		int m_Count = 0;

		void Flush()
		{
			if(!m_Count)
				return;
			if(m_TextureArrays)
				m_pGraphics->QuadsTex3DDrawTL(m_aQuads, m_Count);
			else
				m_pGraphics->QuadsDrawTL(m_aQuads, m_Count);
			m_Count = 0;
		}

		void Select(int Index, int Flags)
		{
			Flush();
			m_Index = Index;
			m_Flags = Flags;
			float U0 = 0.0f, V0 = 0.0f, U1 = 1.0f, V1 = 1.0f;
			if(!m_TextureArrays)
			{
				// 旧图集保留像素边界与缩放相关的 mipmap 修正。
				const int X = (Index % 16) * 64;
				const int Y = (Index / 16) * 64;
				U0 = m_Nudge + X / 1024.0f + m_Frac;
				V0 = m_Nudge + Y / 1024.0f + m_Frac;
				U1 = m_Nudge + (X + 63) / 1024.0f - m_Frac;
				V1 = m_Nudge + (Y + 63) / 1024.0f - m_Frac;
			}
			if(Flags & TILEFLAG_XFLIP)
				std::swap(U0, U1);
			if(Flags & TILEFLAG_YFLIP)
				std::swap(V0, V1);
			const int Layer = m_TextureArrays ? Index : -1;
			if(Flags & TILEFLAG_ROTATE)
				m_pGraphics->QuadsSetSubsetFree(U0, V1, U0, V0, U1, V0, U1, V1, Layer);
			else
				m_pGraphics->QuadsSetSubsetFree(U0, V0, U1, V0, U1, V1, U0, V1, Layer);
		}

	public:
		CImmediateTileBatch(IGraphics *pGraphics, float Scale, float ViewWidth, ColorRGBA Color) :
			m_pGraphics(pGraphics),
			m_Scale(Scale),
			m_TextureArrays(pGraphics->HasTextureArraysSupport())
		{
			if(m_TextureArrays)
				m_pGraphics->QuadsTex3DBegin();
			else
			{
				const float FinalTileSize = Scale / ViewWidth * m_pGraphics->ScreenWidth();
				const float FinalTilesetScale = FinalTileSize / (1024 / 32.0f);
				m_Frac = (1.25f / 1024.0f) * (1 / FinalTilesetScale);
				m_Nudge = (0.5f / 1024.0f) * (1 / FinalTilesetScale);
				m_pGraphics->QuadsBegin();
			}
			m_pGraphics->SetColor(Color);
		}

		void SetColor(ColorRGBA Color)
		{
			Flush();
			m_pGraphics->SetColor(Color);
		}

		void Add(int X, int Y, int Index, int Flags = 0)
		{
			Flags &= TILEFLAG_XFLIP | TILEFLAG_YFLIP | TILEFLAG_ROTATE;
			if(Index != m_Index || Flags != m_Flags)
				Select(Index, Flags);
			m_aQuads[m_Count++] = IGraphics::CQuadItem(X * m_Scale, Y * m_Scale, m_Scale, m_Scale);
			if(m_Count == (int)std::size(m_aQuads))
				Flush();
		}

		void End()
		{
			Flush();
			if(m_TextureArrays)
				m_pGraphics->QuadsTex3DEnd();
			else
				m_pGraphics->QuadsEnd();
		}
	};
}

void CRenderMap::RenderTileRectangle(int RectX, int RectY, int RectW, int RectH,
	unsigned char IndexIn, unsigned char IndexOut,
	float Scale, ColorRGBA Color, int RenderFlags)
{
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const auto Range = MapRenderScreen::TileRange(ScreenX0, ScreenY0, ScreenX1, ScreenY1, Scale, MapRenderScreen::ETileRangeMode::IMMEDIATE);
	if(!Range || ((RenderFlags & TILERENDERFLAG_LIMIT_IMMEDIATE_WORK) && !CanDrawImmediateTileRange(*Range)))
		return;

	CImmediateTileBatch Batch(Graphics(), Scale, ScreenX1 - ScreenX0, Color);
	if(RenderFlags & LAYERRENDERFLAG_TRANSPARENT)
	{
		const int InsideStart = std::clamp(RectX, Range->m_X0, Range->m_X1);
		const int InsideEnd = (int)std::clamp<int64_t>((int64_t)RectX + RectW, InsideStart, Range->m_X1);
		const auto DrawSpan = [&](int Start, int End, int Y, unsigned char Index) {
			if(Index == 0)
				return;
			for(int x = Start; x < End; ++x)
				Batch.Add(x, Y, Index);
		};
		for(int y = Range->m_Y0; y < Range->m_Y1; ++y)
		{
			if(y < RectY || y >= (int64_t)RectY + RectH || InsideStart == InsideEnd)
			{
				DrawSpan(Range->m_X0, Range->m_X1, y, IndexOut);
				continue;
			}
			DrawSpan(Range->m_X0, InsideStart, y, IndexOut);
			DrawSpan(InsideStart, InsideEnd, y, IndexIn);
			DrawSpan(InsideEnd, Range->m_X1, y, IndexOut);
		}
	}
	Batch.End();
	Graphics()->MapScreen(ScreenX0, ScreenY0, ScreenX1, ScreenY1);
}

void CRenderMap::RenderTile(int x, int y, unsigned char Index, float Scale, ColorRGBA Color)
{
	if(Graphics()->HasTextureArraysSupport())
		Graphics()->QuadsTex3DBegin();
	else
		Graphics()->QuadsBegin();

	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);

	// calculate the final pixelsize for the tiles
	float TilePixelSize = 1024 / Scale;
	float FinalTileSize = Scale / (ScreenX1 - ScreenX0) * Graphics()->ScreenWidth();
	float FinalTilesetScale = FinalTileSize / TilePixelSize;

	float TexSize = 1024.0f;
	float Frac = (1.25f / TexSize) * (1 / FinalTilesetScale);
	float Nudge = (0.5f / TexSize) * (1 / FinalTilesetScale);

	int tx = Index % 16;
	int ty = Index / 16;
	int Px0 = tx * (1024 / 16);
	int Py0 = ty * (1024 / 16);
	int Px1 = Px0 + (1024 / 16) - 1;
	int Py1 = Py0 + (1024 / 16) - 1;

	float x0 = Nudge + Px0 / TexSize + Frac;
	float y0 = Nudge + Py0 / TexSize + Frac;
	float x1 = Nudge + Px1 / TexSize - Frac;
	float y1 = Nudge + Py0 / TexSize + Frac;
	float x2 = Nudge + Px1 / TexSize - Frac;
	float y2 = Nudge + Py1 / TexSize - Frac;
	float x3 = Nudge + Px0 / TexSize + Frac;
	float y3 = Nudge + Py1 / TexSize - Frac;

	if(Graphics()->HasTextureArraysSupport())
	{
		x0 = 0;
		y0 = 0;
		x1 = x0 + 1;
		y1 = y0;
		x2 = x0 + 1;
		y2 = y0 + 1;
		x3 = x0;
		y3 = y0 + 1;
	}

	if(Graphics()->HasTextureArraysSupport())
	{
		Graphics()->QuadsSetSubsetFree(x0, y0, x1, y1, x2, y2, x3, y3, Index);
		IGraphics::CQuadItem QuadItem(x, y, Scale, Scale);
		Graphics()->QuadsTex3DDrawTL(&QuadItem, 1);
	}
	else
	{
		Graphics()->QuadsSetSubsetFree(x0, y0, x1, y1, x2, y2, x3, y3);
		IGraphics::CQuadItem QuadItem(x, y, Scale, Scale);
		Graphics()->QuadsDrawTL(&QuadItem, 1);
	}

	if(Graphics()->HasTextureArraysSupport())
		Graphics()->QuadsTex3DEnd();
	else
		Graphics()->QuadsEnd();
	Graphics()->MapScreen(ScreenX0, ScreenY0, ScreenX1, ScreenY1);
}

static bool TileColorIsOpaque(ColorRGBA Color)
{
	return Color.a > 254.0f / 255.0f;
}

void CRenderMap::RenderTilemapPasses(const CTile *pTiles, int w, int h, float Scale, ColorRGBA Color, int TileFlags, FTileRenderFilter pFilter, void *pFilterUser)
{
	// 图层自身半透明时，带 TILEFLAG_OPAQUE 的格子也只会进入透明批次。
	if(TileColorIsOpaque(Color))
	{
		Graphics()->BlendNone();
		RenderTilemap(pTiles, w, h, Scale, Color, TileFlags | LAYERRENDERFLAG_OPAQUE, pFilter, pFilterUser);
	}
	Graphics()->BlendNormal();
	RenderTilemap(pTiles, w, h, Scale, Color, TileFlags | LAYERRENDERFLAG_TRANSPARENT, pFilter, pFilterUser);
}

void CRenderMap::RenderTilemap(const CTile *pTiles, int w, int h, float Scale, ColorRGBA Color, int RenderFlags, FTileRenderFilter pFilter, void *pFilterUser)
{
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const bool ExtendTiles = (RenderFlags & TILERENDERFLAG_EXTEND) != 0;
	auto Range = MapRenderScreen::TileRange(ScreenX0, ScreenY0, ScreenX1, ScreenY1, Scale, MapRenderScreen::ETileRangeMode::IMMEDIATE);
	if(!Range || !PrepareImmediateTilemapRange(*Range, w, h, RenderFlags))
		return;

	CImmediateTileBatch Batch(Graphics(), Scale, ScreenX1 - ScreenX0, Color);
	const bool ColorOpaque = TileColorIsOpaque(Color);
	for(int y = Range->m_Y0; y < Range->m_Y1; ++y)
	{
		const size_t Row = static_cast<size_t>(ExtendTiles ? std::clamp(y, 0, h - 1) : y) * w;
		for(int x = Range->m_X0; x < Range->m_X1; ++x)
		{
			const int MapX = ExtendTiles ? std::clamp(x, 0, w - 1) : x;
			const auto &Tile = pTiles[Row + MapX];
			if(Tile.m_Index)
			{
				if(pFilter && !pFilter(Tile.m_Index, pFilterUser))
					continue;
				const bool Opaque = ColorOpaque && (Tile.m_Flags & TILEFLAG_OPAQUE);
				if(RenderFlags & (Opaque ? LAYERRENDERFLAG_OPAQUE : LAYERRENDERFLAG_TRANSPARENT))
					Batch.Add(x, y, Tile.m_Index, Tile.m_Flags);
			}
			x += std::min<int>(Tile.m_Skip, Range->m_X1 - x - 1);
		}
	}
	Batch.End();
	Graphics()->MapScreen(ScreenX0, ScreenY0, ScreenX1, ScreenY1);
}

void CRenderMap::RenderTeleOverlay(const CTeleTile *pTele, int w, int h, float Scale, int OverlayRenderFlag, float Alpha, FTileRenderFilter pFilter, void *pFilterUser)
{
	if(!(OverlayRenderFlag & OVERLAYRENDERFLAG_TEXT))
		return;

	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const auto Range = MapRenderScreen::TileRange(ScreenX0, ScreenY0, ScreenX1, ScreenY1, Scale, MapRenderScreen::ETileRangeMode::IMMEDIATE);
	if(!Range)
		return;

	int StartY = Range->m_Y0;
	int StartX = Range->m_X0;
	int EndY = Range->m_Y1;
	int EndX = Range->m_X1;

	if(EndX - StartX > Graphics()->ScreenWidth() / g_Config.m_GfxTextOverlay || EndY - StartY > Graphics()->ScreenHeight() / g_Config.m_GfxTextOverlay)
		return; // its useless to render text at this distance

	StartY = std::max(0, StartY);
	StartX = std::max(0, StartX);
	EndY = std::min(h, EndY);
	EndX = std::min(w, EndX);

	float Size = g_Config.m_ClTextEntitiesSize / 100.f;
	char aBuf[16];

	TextRender()->TextColor(1.0f, 1.0f, 1.0f, Alpha);
	for(int y = StartY; y < EndY; y++)
	{
		for(int x = StartX; x < EndX; x++)
		{
			int c = x + y * w;
			if(pFilter && !pFilter(pTele[c].m_Type, pFilterUser))
				continue;

			unsigned char Index = pTele[c].m_Number;
			if(Index && IsTeleTileNumberUsedAny(pTele[c].m_Type))
			{
				str_format(aBuf, sizeof(aBuf), "%d", Index);
				// Auto-resize text to fit inside the tile
				float ScaledWidth = TextRender()->TextWidth(Size * Scale, aBuf, -1);
				float Factor = std::clamp(Scale / ScaledWidth, 0.0f, 1.0f);
				float LocalSize = Size * Factor;
				float ToCenterOffset = (1 - LocalSize) / 2.f;
				TextRender()->Text((x + 0.5f) * Scale - (ScaledWidth * Factor) / 2.0f, (y + ToCenterOffset) * Scale, LocalSize * Scale, aBuf);
			}
		}
	}
	TextRender()->TextColor(TextRender()->DefaultTextColor());
	Graphics()->MapScreen(ScreenX0, ScreenY0, ScreenX1, ScreenY1);
}

void CRenderMap::RenderSpeedupOverlay(const CSpeedupTile *pSpeedup, int w, int h, float Scale, int OverlayRenderFlag, float Alpha)
{
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const auto Range = MapRenderScreen::TileRange(ScreenX0, ScreenY0, ScreenX1, ScreenY1, Scale, MapRenderScreen::ETileRangeMode::IMMEDIATE);
	if(!Range)
		return;

	int StartY = Range->m_Y0;
	int StartX = Range->m_X0;
	int EndY = Range->m_Y1;
	int EndX = Range->m_X1;

	if(EndX - StartX > Graphics()->ScreenWidth() / g_Config.m_GfxTextOverlay || EndY - StartY > Graphics()->ScreenHeight() / g_Config.m_GfxTextOverlay)
		return; // its useless to render text at this distance

	StartY = std::max(0, StartY);
	StartX = std::max(0, StartX);
	EndY = std::min(h, EndY);
	EndX = std::min(w, EndX);

	float Size = g_Config.m_ClTextEntitiesSize / 100.f;
	float ToCenterOffset = (1 - Size) / 2.f;
	char aBuf[16];

	TextRender()->TextColor(1.0f, 1.0f, 1.0f, Alpha);
	for(int y = StartY; y < EndY; y++)
	{
		for(int x = StartX; x < EndX; x++)
		{
			int c = x + y * w;

			int Force = (int)pSpeedup[c].m_Force;
			int MaxSpeed = (int)pSpeedup[c].m_MaxSpeed;
			int Type = (int)pSpeedup[c].m_Type;
			int Angle = (int)pSpeedup[c].m_Angle;
			if((Force && Type == TILE_SPEED_BOOST_OLD) || ((Force || MaxSpeed) && Type == TILE_SPEED_BOOST) || (OverlayRenderFlag & OVERLAYRENDERFLAG_EDITOR && (Type || Force || MaxSpeed || Angle)))
			{
				if(IsValidSpeedupTile(Type))
				{
					if(!(OverlayRenderFlag & OVERLAYRENDERFLAG_NO_ARROW))
					{
						Graphics()->TextureSet(g_pData->m_aImages[IMAGE_SPEEDUP_ARROW].m_Id);
						Graphics()->QuadsBegin();
						Graphics()->SetColor(1.0f, 1.0f, 1.0f, Alpha);
						Graphics()->SelectSprite(SPRITE_SPEEDUP_ARROW);
						Graphics()->QuadsSetRotation(pSpeedup[c].m_Angle * (pi / 180.0f));
						Graphics()->DrawSprite(x * Scale + 16, y * Scale + 16, 35.0f);
						Graphics()->QuadsEnd();
					}

					// draw force and max speed
					if(OverlayRenderFlag & OVERLAYRENDERFLAG_TEXT)
					{
						str_format(aBuf, sizeof(aBuf), "%d", Force);
						TextRender()->Text(x * Scale, (y + 0.5f + ToCenterOffset / 2) * Scale, Size * Scale / 2.f, aBuf);
						if(MaxSpeed)
						{
							str_format(aBuf, sizeof(aBuf), "%d", MaxSpeed);
							TextRender()->Text(x * Scale, (y + ToCenterOffset / 2) * Scale, Size * Scale / 2.f, aBuf);
						}
					}
				}
				else
				{
					// draw all three values
					if(OverlayRenderFlag & OVERLAYRENDERFLAG_TEXT)
					{
						float LineSpacing = Size * Scale / 3.f;
						float BaseY = (y + ToCenterOffset) * Scale;
						str_format(aBuf, sizeof(aBuf), "%d", Force);
						TextRender()->Text(x * Scale, BaseY, LineSpacing, aBuf);
						str_format(aBuf, sizeof(aBuf), "%d", MaxSpeed);
						TextRender()->Text(x * Scale, BaseY + LineSpacing, LineSpacing, aBuf);
						str_format(aBuf, sizeof(aBuf), "%d", Angle);
						TextRender()->Text(x * Scale, BaseY + 2 * LineSpacing, LineSpacing, aBuf);
					}
				}
			}
		}
	}
	TextRender()->TextColor(TextRender()->DefaultTextColor());
	Graphics()->MapScreen(ScreenX0, ScreenY0, ScreenX1, ScreenY1);
}

void CRenderMap::RenderSwitchOverlay(const CSwitchTile *pSwitch, int w, int h, float Scale, int OverlayRenderFlag, float Alpha)
{
	if(!(OverlayRenderFlag & OVERLAYRENDERFLAG_TEXT))
		return;

	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const auto Range = MapRenderScreen::TileRange(ScreenX0, ScreenY0, ScreenX1, ScreenY1, Scale, MapRenderScreen::ETileRangeMode::IMMEDIATE);
	if(!Range)
		return;

	int StartY = Range->m_Y0;
	int StartX = Range->m_X0;
	int EndY = Range->m_Y1;
	int EndX = Range->m_X1;

	if(EndX - StartX > Graphics()->ScreenWidth() / g_Config.m_GfxTextOverlay || EndY - StartY > Graphics()->ScreenHeight() / g_Config.m_GfxTextOverlay)
		return; // its useless to render text at this distance

	StartY = std::max(0, StartY);
	StartX = std::max(0, StartX);
	EndY = std::min(h, EndY);
	EndX = std::min(w, EndX);

	float Size = g_Config.m_ClTextEntitiesSize / 100.f;
	float ToCenterOffset = (1 - Size) / 2.f;
	char aBuf[16];

	TextRender()->TextColor(1.0f, 1.0f, 1.0f, Alpha);
	for(int y = StartY; y < EndY; y++)
	{
		for(int x = StartX; x < EndX; x++)
		{
			int c = x + y * w;

			unsigned char Index = pSwitch[c].m_Number;
			if(Index && IsSwitchTileNumberUsed(pSwitch[c].m_Type))
			{
				str_format(aBuf, sizeof(aBuf), "%d", Index);
				TextRender()->Text(x * Scale, (y + ToCenterOffset / 2) * Scale, Size * Scale / 2.f, aBuf);
			}

			unsigned char Delay = pSwitch[c].m_Delay;
			if(Delay && IsSwitchTileDelayUsed(pSwitch[c].m_Type))
			{
				str_format(aBuf, sizeof(aBuf), "%d", Delay);
				TextRender()->Text(x * Scale, (y + 0.5f + ToCenterOffset / 2) * Scale, Size * Scale / 2.f, aBuf);
			}
		}
	}
	TextRender()->TextColor(TextRender()->DefaultTextColor());
	Graphics()->MapScreen(ScreenX0, ScreenY0, ScreenX1, ScreenY1);
}

void CRenderMap::RenderTuneOverlay(const CTuneTile *pTune, int w, int h, float Scale, int OverlayRenderFlag, float Alpha)
{
	if(!(OverlayRenderFlag & OVERLAYRENDERFLAG_TEXT))
		return;

	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const auto Range = MapRenderScreen::TileRange(ScreenX0, ScreenY0, ScreenX1, ScreenY1, Scale, MapRenderScreen::ETileRangeMode::IMMEDIATE);
	if(!Range)
		return;

	int StartY = Range->m_Y0;
	int StartX = Range->m_X0;
	int EndY = Range->m_Y1;
	int EndX = Range->m_X1;

	if(EndX - StartX > Graphics()->ScreenWidth() / g_Config.m_GfxTextOverlay || EndY - StartY > Graphics()->ScreenHeight() / g_Config.m_GfxTextOverlay)
		return; // its useless to render text at this distance

	StartY = std::max(0, StartY);
	StartX = std::max(0, StartX);
	EndY = std::min(h, EndY);
	EndX = std::min(w, EndX);

	float Size = g_Config.m_ClTextEntitiesSize / 200.f;
	char aBuf[16];

	TextRender()->TextColor(1.0f, 1.0f, 1.0f, Alpha);
	for(int y = StartY; y < EndY; y++)
	{
		for(int x = StartX; x < EndX; x++)
		{
			int c = x + y * w;

			unsigned char Index = pTune[c].m_Number;
			if(Index)
			{
				str_format(aBuf, sizeof(aBuf), "%d", Index);
				// Auto-resize text to fit inside the tile
				float ScaledWidth = TextRender()->TextWidth(Size * Scale, aBuf, -1);
				float Factor = std::clamp(Scale / ScaledWidth, 0.0f, 1.0f);
				float LocalSize = Size * Factor;
				float ToCenterOffset = (1 - LocalSize) / 2.f;
				TextRender()->Text((x + 0.5f) * Scale - (ScaledWidth * Factor) / 2.0f, (y + ToCenterOffset) * Scale, LocalSize * Scale, aBuf);
			}
		}
	}
	TextRender()->TextColor(TextRender()->DefaultTextColor());
	Graphics()->MapScreen(ScreenX0, ScreenY0, ScreenX1, ScreenY1);
}

void CRenderMap::RenderTelemap(const CTeleTile *pTele, int w, int h, float Scale, ColorRGBA Color, int RenderFlags, FTileRenderFilter pFilter, void *pFilterUser)
{
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const bool ExtendTiles = (RenderFlags & TILERENDERFLAG_EXTEND) != 0;
	auto Range = MapRenderScreen::TileRange(ScreenX0, ScreenY0, ScreenX1, ScreenY1, Scale, MapRenderScreen::ETileRangeMode::IMMEDIATE);
	if(!Range || !PrepareImmediateTilemapRange(*Range, w, h, RenderFlags))
		return;

	CImmediateTileBatch Batch(Graphics(), Scale, ScreenX1 - ScreenX0, Color);
	for(int y = Range->m_Y0; y < Range->m_Y1; ++y)
	{
		const size_t Row = static_cast<size_t>(ExtendTiles ? std::clamp(y, 0, h - 1) : y) * w;
		for(int x = Range->m_X0; x < Range->m_X1; ++x)
		{
			const int MapX = ExtendTiles ? std::clamp(x, 0, w - 1) : x;
			const auto &Tile = pTele[Row + MapX];
			if(!Tile.m_Type || (pFilter && !pFilter(Tile.m_Type, pFilterUser)))
				continue;
			if(RenderFlags & LAYERRENDERFLAG_TRANSPARENT)
				Batch.Add(x, y, Tile.m_Type);
		}
	}
	Batch.End();
	Graphics()->MapScreen(ScreenX0, ScreenY0, ScreenX1, ScreenY1);
}

void CRenderMap::RenderSwitchmap(const CSwitchTile *pSwitchTile, int w, int h, float Scale, ColorRGBA Color, int RenderFlags, FTileRenderFilter pFilter, void *pFilterUser)
{
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const bool ExtendTiles = (RenderFlags & TILERENDERFLAG_EXTEND) != 0;
	auto Range = MapRenderScreen::TileRange(ScreenX0, ScreenY0, ScreenX1, ScreenY1, Scale, MapRenderScreen::ETileRangeMode::IMMEDIATE);
	if(!Range || !PrepareImmediateTilemapRange(*Range, w, h, RenderFlags))
		return;

	CImmediateTileBatch Batch(Graphics(), Scale, ScreenX1 - ScreenX0, Color);
	for(int y = Range->m_Y0; y < Range->m_Y1; ++y)
	{
		const size_t Row = static_cast<size_t>(ExtendTiles ? std::clamp(y, 0, h - 1) : y) * w;
		for(int x = Range->m_X0; x < Range->m_X1; ++x)
		{
			const int MapX = ExtendTiles ? std::clamp(x, 0, w - 1) : x;
			const auto &Tile = pSwitchTile[Row + MapX];
			if(!Tile.m_Type || (pFilter && !pFilter(Tile.m_Type, pFilterUser)))
				continue;
			const bool Opaque = (Tile.m_Flags & TILEFLAG_OPAQUE) != 0;
			if(RenderFlags & (Opaque ? LAYERRENDERFLAG_OPAQUE : LAYERRENDERFLAG_TRANSPARENT))
				Batch.Add(x, y, Tile.m_Type == TILE_SWITCHTIMEDOPEN ? 8 : Tile.m_Type, Tile.m_Flags);
		}
	}
	Batch.End();
	Graphics()->MapScreen(ScreenX0, ScreenY0, ScreenX1, ScreenY1);
}

void CRenderMap::RenderTunemap(const CTuneTile *pTune, int w, int h, float Scale, ColorRGBA Color, int RenderFlags, CTuneColorMapper *pTuneColorMapper)
{
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const bool ExtendTiles = (RenderFlags & TILERENDERFLAG_EXTEND) != 0;
	auto Range = MapRenderScreen::TileRange(ScreenX0, ScreenY0, ScreenX1, ScreenY1, Scale, MapRenderScreen::ETileRangeMode::IMMEDIATE);
	if(!Range || !PrepareImmediateTilemapRange(*Range, w, h, RenderFlags))
		return;

	CImmediateTileBatch Batch(Graphics(), Scale, ScreenX1 - ScreenX0, Color);
	uint8_t Number = 0;
	for(int y = Range->m_Y0; y < Range->m_Y1; ++y)
	{
		const size_t Row = static_cast<size_t>(ExtendTiles ? std::clamp(y, 0, h - 1) : y) * w;
		for(int x = Range->m_X0; x < Range->m_X1; ++x)
		{
			const int MapX = ExtendTiles ? std::clamp(x, 0, w - 1) : x;
			const auto &Tile = pTune[Row + MapX];
			if(!Tile.m_Type || !(RenderFlags & LAYERRENDERFLAG_TRANSPARENT))
				continue;
			if(pTuneColorMapper && Number != Tile.m_Number)
			{
				Number = Tile.m_Number;
				if(Number == 0)
					Batch.SetColor(Color);
				else
				{
					const uint8_t ColorIndex = pTuneColorMapper->TuneNumberToColorIndex(Number);
					Batch.SetColor(pTuneColorMapper->TuneColorIndexToColor(ColorIndex).Multiply(Color));
				}
			}
			Batch.Add(x, y, Tile.m_Type);
		}
	}
	Batch.End();
	Graphics()->MapScreen(ScreenX0, ScreenY0, ScreenX1, ScreenY1);
}

void CRenderMap::RenderDebugClip(float ClipX, float ClipY, float ClipW, float ClipH, ColorRGBA Color, float Zoom, const char *pLabel)
{
	Graphics()->TextureClear();
	Graphics()->LinesBegin();
	Graphics()->SetColor(Color);
	IGraphics::CLineItem aLineItems[] = {
		IGraphics::CLineItem(ClipX, ClipY, ClipX, ClipY + ClipH),
		IGraphics::CLineItem(ClipX + ClipW, ClipY, ClipX + ClipW, ClipY + ClipH),
		IGraphics::CLineItem(ClipX, ClipY, ClipX + ClipW, ClipY),
		IGraphics::CLineItem(ClipX, ClipY + ClipH, ClipX + ClipW, ClipY + ClipH),
	};
	Graphics()->LinesDraw(aLineItems, std::size(aLineItems));
	Graphics()->LinesEnd();

	TextRender()->TextColor(Color);

	// clamp zoom and set line width, because otherwise the text can be partially clipped out
	TextRender()->Text(ClipX, ClipY, std::min(12.0f * Zoom, 20.0f), pLabel, ClipW);
	TextRender()->TextColor(TextRender()->DefaultTextColor());
}
