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
#include <limits>
#include <type_traits>

using namespace std::chrono_literals;

void CRenderMap::Init(IGraphics *pGraphics, ITextRender *pTextRender)
{
	m_pGraphics = pGraphics;
	m_pTextRender = pTextRender;
}

namespace
{
	// 只剔除所有顶点都在同一条边外的四边形。为大坐标下的投影舍入保留余量。
	bool OutsideQuadView(const std::array<float, 4> &aView, const std::array<vec2, 4> &aPoints)
	{
		auto All = [&](auto Predicate) { return std::all_of(aPoints.begin(), aPoints.end(), Predicate); };
		return All([&](vec2 Point) { return Point.x < aView[0]; }) ||
		       All([&](vec2 Point) { return Point.x > aView[2]; }) ||
		       All([&](vec2 Point) { return Point.y < aView[1]; }) ||
		       All([&](vec2 Point) { return Point.y > aView[3]; });
	}
}

void CRenderMap::ForceRenderQuads(const CQuad *pQuads, int NumQuads, const IEnvelopeEval *pEnvEval, float Alpha)
{
	// 单个四边形没有进一步拆分图层范围的收益，直接使用原有图层裁剪。
	std::array<float, 4> aView;
	bool Cull = false;
	if(NumQuads > 1)
	{
		auto &[Left, Top, Right, Bottom] = aView;
		Graphics()->GetScreen(&Left, &Top, &Right, &Bottom);
		Cull = MapRenderScreen::IsValidScreen(aView);
		if(Cull)
		{
			for(int Axis = 0; Axis < 2; ++Axis)
			{
				const float MaxCoord = std::max(std::abs(aView[Axis]), std::abs(aView[Axis + 2]));
				const float Margin = std::max(1.0f, MaxCoord * (16 * std::numeric_limits<float>::epsilon()));
				aView[Axis] -= Margin;
				aView[Axis + 2] += Margin;
			}
		}
	}

	std::array<IGraphics::CFreeformItem, 64> aQuads;
	int Count = 0;
	auto Flush = [&] {
		if(Count)
			Graphics()->QuadsDrawFreeform(aQuads.data(), Count);
		Count = 0;
	};
	const CQuad *pPrevious = nullptr;
	ColorRGBA PreviousColor{};
	float PreviousRotation = 0.0f;
	float Cos = 1.0f;
	float Sin = 0.0f;
	Graphics()->TrianglesBegin();
	const float Conv = 1 / 255.0f;
	for(int i = 0; i < NumQuads; i++)
	{
		const CQuad *pQuad = &pQuads[i];

		ColorRGBA Color = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
		pEnvEval->EnvelopeEval(pQuad->m_ColorEnvOffset, pQuad->m_ColorEnv, Color, 4);

		if(Color.a <= 0.0f)
			continue;

		ColorRGBA Position = ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f);
		pEnvEval->EnvelopeEval(pQuad->m_PosEnvOffset, pQuad->m_PosEnv, Position, 3);
		const vec2 Offset = vec2(Position.r, Position.g);
		const float Rotation = Position.b / 180.0f * pi;
		if(!std::isfinite(Rotation) || !std::isfinite(Offset.x) || !std::isfinite(Offset.y))
			continue;

		std::array<vec2, 4> aPoints;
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
			if(PreviousRotation != Rotation)
			{
				Cos = std::cos(Rotation);
				Sin = std::sin(Rotation);
				PreviousRotation = Rotation;
			}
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

		for(vec2 &Point : aPoints)
			Point += Offset;
		if(Cull && OutsideQuadView(aView, aPoints))
			continue;

		// 逐个求值包络，只有完全相同的纹理坐标和四角颜色才能共用设备状态。
		const bool NewSubset = !pPrevious || !std::equal(std::begin(pQuad->m_aTexcoords), std::end(pQuad->m_aTexcoords), pPrevious->m_aTexcoords);
		const bool NewColor = !pPrevious || Color != PreviousColor || !std::equal(std::begin(pQuad->m_aColors), std::end(pQuad->m_aColors), pPrevious->m_aColors);
		if(NewSubset || NewColor)
			Flush();
		if(NewSubset)
		{
			Graphics()->QuadsSetSubsetFree(
				fx2f(pQuad->m_aTexcoords[0].x), fx2f(pQuad->m_aTexcoords[0].y),
				fx2f(pQuad->m_aTexcoords[1].x), fx2f(pQuad->m_aTexcoords[1].y),
				fx2f(pQuad->m_aTexcoords[2].x), fx2f(pQuad->m_aTexcoords[2].y),
				fx2f(pQuad->m_aTexcoords[3].x), fx2f(pQuad->m_aTexcoords[3].y));
		}
		if(NewColor)
		{
			Graphics()->SetColor4(
				ColorRGBA(pQuad->m_aColors[0].r, pQuad->m_aColors[0].g, pQuad->m_aColors[0].b, pQuad->m_aColors[0].a * Alpha).Multiply(Color).Multiply(Conv),
				ColorRGBA(pQuad->m_aColors[1].r, pQuad->m_aColors[1].g, pQuad->m_aColors[1].b, pQuad->m_aColors[1].a * Alpha).Multiply(Color).Multiply(Conv),
				ColorRGBA(pQuad->m_aColors[3].r, pQuad->m_aColors[3].g, pQuad->m_aColors[3].b, pQuad->m_aColors[3].a * Alpha).Multiply(Color).Multiply(Conv),
				ColorRGBA(pQuad->m_aColors[2].r, pQuad->m_aColors[2].g, pQuad->m_aColors[2].b, pQuad->m_aColors[2].a * Alpha).Multiply(Color).Multiply(Conv));
			PreviousColor = Color;
		}
		pPrevious = pQuad;
		aQuads[Count++] = IGraphics::CFreeformItem(aPoints[0], aPoints[1], aPoints[2], aPoints[3]);
		if(Count == static_cast<int>(aQuads.size()))
			Flush();
	}
	Flush();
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
}

const CRenderMap::STileAtlas *CRenderMap::TileAtlas(float WorldWidth, float Scale, float TilePixelSize)
{
	if(Graphics()->HasTextureArraysSupport())
		return nullptr;

	const float FinalTileSize = Scale / WorldWidth * Graphics()->ScreenWidth();
	const float FinalTilesetScale = FinalTileSize / TilePixelSize;
	for(const auto &Atlas : m_aTileAtlases)
	{
		if(Atlas.m_Scale == FinalTilesetScale && FinalTilesetScale > 0.0f)
			return &Atlas;
	}

	STileAtlas &Atlas = m_aTileAtlases[m_NextAtlas];
	m_NextAtlas = (m_NextAtlas + 1) % m_aTileAtlases.size();
	Atlas.m_Scale = FinalTilesetScale;
	const float Frac = (1.25f / 1024.0f) * (1 / FinalTilesetScale);
	const float Nudge = (0.5f / 1024.0f) * (1 / FinalTilesetScale);
	for(size_t i = 0; i < Atlas.m_aBounds.size(); ++i)
	{
		const int Start = static_cast<int>(i) * 64;
		Atlas.m_aBounds[i] = vec2(Nudge + Start / 1024.0f + Frac, Nudge + (Start + 63) / 1024.0f - Frac);
	}
	return &Atlas;
}

// 保留逐格的顶点和顺序，只在纹理、方向或颜色变化时截断连续批次。
class CRenderMap::CImmediateTileBatch
{
	IGraphics &m_Graphics;
	const STileAtlas *m_pAtlas;
	std::array<IGraphics::CQuadItem, 128> m_aQuads;
	int m_Count = 0;
	int m_Index = -1;
	int m_Flags = 0;

	void Flush()
	{
		if(!m_Count)
			return;
		if(m_pAtlas)
			m_Graphics.QuadsDrawTL(m_aQuads.data(), m_Count);
		else
			m_Graphics.QuadsTex3DDrawTL(m_aQuads.data(), m_Count);
		m_Count = 0;
	}

public:
	CImmediateTileBatch(IGraphics &Graphics, const STileAtlas *pAtlas) :
		m_Graphics(Graphics),
		m_pAtlas(pAtlas)
	{
		if(m_pAtlas)
			m_Graphics.QuadsBegin();
		else
			m_Graphics.QuadsTex3DBegin();
	}

	void SetColor(ColorRGBA Color)
	{
		Flush();
		m_Graphics.SetColor(Color);
	}

	void Add(float X, float Y, float Scale, int Index, int Flags)
	{
		Flags &= TILEFLAG_XFLIP | TILEFLAG_YFLIP | TILEFLAG_ROTATE;
		if(Index != m_Index || Flags != m_Flags)
		{
			Flush();
			m_Index = Index;
			m_Flags = Flags;
			vec2 U = m_pAtlas ? m_pAtlas->m_aBounds[Index % 16] : vec2(0.0f, 1.0f);
			vec2 V = m_pAtlas ? m_pAtlas->m_aBounds[Index / 16] : vec2(0.0f, 1.0f);
			if(Flags & TILEFLAG_XFLIP)
				std::swap(U.x, U.y);
			if(Flags & TILEFLAG_YFLIP)
				std::swap(V.x, V.y);
			const int TextureIndex = m_pAtlas ? -1 : Index;
			if(Flags & TILEFLAG_ROTATE)
				m_Graphics.QuadsSetSubsetFree(U.x, V.y, U.x, V.x, U.y, V.x, U.y, V.y, TextureIndex);
			else
				m_Graphics.QuadsSetSubsetFree(U.x, V.x, U.y, V.x, U.y, V.y, U.x, V.y, TextureIndex);
		}
		m_aQuads[m_Count++] = IGraphics::CQuadItem(X, Y, Scale, Scale);
		if(m_Count == static_cast<int>(m_aQuads.size()))
			Flush();
	}

	void Finish()
	{
		Flush();
		if(m_pAtlas)
			m_Graphics.QuadsEnd();
		else
			m_Graphics.QuadsTex3DEnd();
	}
};

void CRenderMap::RenderTileRectangle(int RectX, int RectY, int RectW, int RectH,
	unsigned char IndexIn, unsigned char IndexOut,
	float Scale, ColorRGBA Color, int RenderFlags)
{
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const auto Range = MapRenderScreen::TileRange(ScreenX0, ScreenY0, ScreenX1, ScreenY1, Scale, MapRenderScreen::ETileRangeMode::IMMEDIATE);
	if(!Range || ((RenderFlags & TILERENDERFLAG_LIMIT_IMMEDIATE_WORK) && !CanDrawImmediateTileRange(*Range)))
		return;

	CImmediateTileBatch Batch(*Graphics(), TileAtlas(ScreenX1 - ScreenX0, Scale, 32.0f));
	Batch.SetColor(Color);
	if(RenderFlags & LAYERRENDERFLAG_TRANSPARENT)
	{
		// 死亡边界通常只有外围有图块，直接跳过整段空白。
		const int Left = std::clamp(RectX, Range->m_X0, Range->m_X1);
		const int Right = static_cast<int>(std::clamp<int64_t>(static_cast<int64_t>(RectX) + RectW, Left, Range->m_X1));
		const int64_t Bottom = static_cast<int64_t>(RectY) + RectH;
		for(int y = Range->m_Y0; y < Range->m_Y1; ++y)
		{
			auto DrawSpan = [&](int Start, int End, unsigned char Index) {
				if(Index)
				{
					for(int x = Start; x < End; ++x)
						Batch.Add(x * Scale, y * Scale, Scale, Index, 0);
				}
			};
			if(y < RectY || y >= Bottom)
				DrawSpan(Range->m_X0, Range->m_X1, IndexOut);
			else
			{
				DrawSpan(Range->m_X0, Left, IndexOut);
				DrawSpan(Left, Right, IndexIn);
				DrawSpan(Right, Range->m_X1, IndexOut);
			}
		}
	}
	Batch.Finish();
	Graphics()->MapScreen(ScreenX0, ScreenY0, ScreenX1, ScreenY1);
}

void CRenderMap::RenderTile(int x, int y, unsigned char Index, float Scale, ColorRGBA Color)
{
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	CImmediateTileBatch Batch(*Graphics(), TileAtlas(ScreenX1 - ScreenX0, Scale, 1024 / Scale));
	Batch.Add(x, y, Scale, Index, 0);
	Batch.Finish();
	Graphics()->MapScreen(ScreenX0, ScreenY0, ScreenX1, ScreenY1);
}

template<typename TTile>
void CRenderMap::RenderImmediateTiles(const TTile *pTiles, int Width, int Height, float Scale, ColorRGBA Color, int RenderFlags, FTileRenderFilter pFilter, void *pFilterUser, CTuneColorMapper *pTuneColorMapper)
{
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	auto Range = MapRenderScreen::TileRange(ScreenX0, ScreenY0, ScreenX1, ScreenY1, Scale, MapRenderScreen::ETileRangeMode::IMMEDIATE);
	if(!Range || !PrepareImmediateTilemapRange(*Range, Width, Height, RenderFlags))
		return;

	CImmediateTileBatch Batch(*Graphics(), TileAtlas(ScreenX1 - ScreenX0, Scale, 32.0f));
	Batch.SetColor(Color);
	const bool Extend = (RenderFlags & TILERENDERFLAG_EXTEND) != 0;
	const bool AllowOpaque = std::is_same_v<TTile, CSwitchTile> || (std::is_same_v<TTile, CTile> && Color.a > 254.0f / 255.0f);
	const bool DrawOpaque = AllowOpaque && (RenderFlags & LAYERRENDERFLAG_OPAQUE);
	const bool DrawTransparent = (RenderFlags & LAYERRENDERFLAG_TRANSPARENT) != 0;
	uint8_t TuneNumber = 0;
	// 过滤器仍按原顺序看到所有非空格，即使当前混合通道不出图。
	if((DrawOpaque || DrawTransparent || pFilter) && Range->m_X0 < Range->m_X1)
	{
		for(int y = Range->m_Y0; y < Range->m_Y1; ++y)
		{
			const int Row = Extend ? std::clamp(y, 0, Height - 1) : y;
			const TTile *pRow = pTiles + static_cast<size_t>(Row) * Width;
			for(int x = Range->m_X0; x < Range->m_X1;)
			{
				const int Column = x++;
				const TTile &Tile = pRow[Extend ? std::clamp(Column, 0, Width - 1) : Column];
				unsigned char Index;
				if constexpr(std::is_same_v<TTile, CTile>)
					Index = Tile.m_Index;
				else
					Index = Tile.m_Type;

				// 被过滤的格子不消费跳格数，空格和另一混合通道的格子仍消费。
				if(Index && pFilter && !pFilter(Index, pFilterUser))
					continue;
				if constexpr(std::is_same_v<TTile, CTile>)
					x += std::min<int>(Tile.m_Skip, Range->m_X1 - x);
				if(!Index)
					continue;

				int Flags = 0;
				if constexpr(std::is_same_v<TTile, CTile> || std::is_same_v<TTile, CSwitchTile>)
					Flags = Tile.m_Flags;
				const bool Opaque = AllowOpaque && (Flags & TILEFLAG_OPAQUE);
				if(Opaque ? !DrawOpaque : !DrawTransparent)
					continue;

				if constexpr(std::is_same_v<TTile, CSwitchTile>)
				{
					if(Index == TILE_SWITCHTIMEDOPEN)
						Index = 8;
				}
				if constexpr(std::is_same_v<TTile, CTuneTile>)
				{
					if(pTuneColorMapper && TuneNumber != Tile.m_Number)
					{
						TuneNumber = Tile.m_Number;
						const uint8_t ColorIndex = pTuneColorMapper->TuneNumberToColorIndex(TuneNumber);
						Batch.SetColor(TuneNumber ? pTuneColorMapper->TuneColorIndexToColor(ColorIndex).Multiply(Color) : Color);
					}
				}
				Batch.Add(Column * Scale, y * Scale, Scale, Index, Flags);
			}
		}
	}
	Batch.Finish();
	Graphics()->MapScreen(ScreenX0, ScreenY0, ScreenX1, ScreenY1);
}

void CRenderMap::RenderTilemap(const CTile *pTiles, int w, int h, float Scale, ColorRGBA Color, int RenderFlags, FTileRenderFilter pFilter, void *pFilterUser)
{
	RenderImmediateTiles(pTiles, w, h, Scale, Color, RenderFlags, pFilter, pFilterUser, nullptr);
}

void CRenderMap::RenderTelemap(const CTeleTile *pTele, int w, int h, float Scale, ColorRGBA Color, int RenderFlags, FTileRenderFilter pFilter, void *pFilterUser)
{
	RenderImmediateTiles(pTele, w, h, Scale, Color, RenderFlags, pFilter, pFilterUser, nullptr);
}

void CRenderMap::RenderSwitchmap(const CSwitchTile *pSwitchTile, int w, int h, float Scale, ColorRGBA Color, int RenderFlags, FTileRenderFilter pFilter, void *pFilterUser)
{
	RenderImmediateTiles(pSwitchTile, w, h, Scale, Color, RenderFlags, pFilter, pFilterUser, nullptr);
}

void CRenderMap::RenderTunemap(const CTuneTile *pTune, int w, int h, float Scale, ColorRGBA Color, int RenderFlags, CTuneColorMapper *pTuneColorMapper)
{
	RenderImmediateTiles(pTune, w, h, Scale, Color, RenderFlags, nullptr, nullptr, pTuneColorMapper);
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
