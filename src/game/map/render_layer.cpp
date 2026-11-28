#include "render_layer.h"

#include "qm_entity_overlay_build_plan.h"
#include "qm_entity_procedural.h"
#include "render_screen.h"

#include <base/log.h>

#include <engine/client/graphics_buffer_pair.h>
#include <engine/graphics.h>
#include <engine/map.h>
#include <engine/shared/config.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <game/localization.h>
#include <game/map/map_render_items.h>
#include <game/map/qm_entity_neighbors.h>
#include <game/mapitems.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <span>
#include <utility>

namespace
{
	template<typename T>
	T &QmCheckedOptional(std::optional<T> &Opt)
	{
		dbg_assert(Opt.has_value(), "optional must contain a value");
		return *Opt; // NOLINT(bugprone-unchecked-optional-access)
	}

	template<typename T>
	const T &QmCheckedOptional(const std::optional<T> &Opt)
	{
		dbg_assert(Opt.has_value(), "optional must contain a value");
		return *Opt; // NOLINT(bugprone-unchecked-optional-access)
	}

	/************************
	 * Render Buffer Helper *
	 ************************/
	class CTexCoords
	{
	public:
		std::array<uint8_t, 4> m_aTexX;
		std::array<uint8_t, 4> m_aTexY;
	};

	constexpr static CTexCoords CalculateTexCoords(unsigned int Flags)
	{
		CTexCoords TexCoord;
		TexCoord.m_aTexX = {0, 1, 1, 0};
		TexCoord.m_aTexY = {0, 0, 1, 1};

		if(Flags & TILEFLAG_XFLIP)
			std::rotate(std::begin(TexCoord.m_aTexX), std::begin(TexCoord.m_aTexX) + 2, std::end(TexCoord.m_aTexX));

		if(Flags & TILEFLAG_YFLIP)
			std::rotate(std::begin(TexCoord.m_aTexY), std::begin(TexCoord.m_aTexY) + 2, std::end(TexCoord.m_aTexY));

		if(Flags & (TILEFLAG_ROTATE >> 1))
		{
			std::rotate(std::begin(TexCoord.m_aTexX), std::begin(TexCoord.m_aTexX) + 3, std::end(TexCoord.m_aTexX));
			std::rotate(std::begin(TexCoord.m_aTexY), std::begin(TexCoord.m_aTexY) + 3, std::end(TexCoord.m_aTexY));
		}
		return TexCoord;
	}

	template<std::size_t N>
	constexpr static std::array<CTexCoords, N> MakeTexCoordsTable()
	{
		std::array<CTexCoords, N> aTexCoords = {};
		for(std::size_t i = 0; i < N; ++i)
			aTexCoords[i] = CalculateTexCoords(i);
		return aTexCoords;
	}

	constexpr std::array<CTexCoords, 8> TEX_COORDS_TABLE = MakeTexCoordsTable<8>();

	static void FillTmpTile(CGraphicTile *pTmpTile, CGraphicTileTextureCoords *pTmpTex, unsigned char Flags, unsigned char Index, int x, int y, const ivec2 &Offset, int Scale)
	{
		if(pTmpTex)
		{
			uint8_t TableFlag = (Flags & (TILEFLAG_XFLIP | TILEFLAG_YFLIP)) + ((Flags & TILEFLAG_ROTATE) >> 1);
			const auto &aTexX = TEX_COORDS_TABLE[TableFlag].m_aTexX;
			const auto &aTexY = TEX_COORDS_TABLE[TableFlag].m_aTexY;

			pTmpTex->m_TexCoordTopLeft.x = aTexX[0];
			pTmpTex->m_TexCoordTopLeft.y = aTexY[0];
			pTmpTex->m_TexCoordBottomLeft.x = aTexX[3];
			pTmpTex->m_TexCoordBottomLeft.y = aTexY[3];
			pTmpTex->m_TexCoordTopRight.x = aTexX[1];
			pTmpTex->m_TexCoordTopRight.y = aTexY[1];
			pTmpTex->m_TexCoordBottomRight.x = aTexX[2];
			pTmpTex->m_TexCoordBottomRight.y = aTexY[2];

			pTmpTex->m_TexCoordTopLeft.z = Index;
			pTmpTex->m_TexCoordBottomLeft.z = Index;
			pTmpTex->m_TexCoordTopRight.z = Index;
			pTmpTex->m_TexCoordBottomRight.z = Index;

			bool HasRotation = (Flags & TILEFLAG_ROTATE) != 0;
			pTmpTex->m_TexCoordTopLeft.w = HasRotation;
			pTmpTex->m_TexCoordBottomLeft.w = HasRotation;
			pTmpTex->m_TexCoordTopRight.w = HasRotation;
			pTmpTex->m_TexCoordBottomRight.w = HasRotation;
		}

		const int64_t Left = static_cast<int64_t>(x) * Scale + Offset.x;
		const int64_t Top = static_cast<int64_t>(y) * Scale + Offset.y;
		vec2 TopLeft(static_cast<float>(Left), static_cast<float>(Top));
		vec2 BottomRight(static_cast<float>(Left + Scale), static_cast<float>(Top + Scale));
		pTmpTile->m_TopLeft = TopLeft;
		pTmpTile->m_BottomLeft.x = TopLeft.x;
		pTmpTile->m_BottomLeft.y = BottomRight.y;
		pTmpTile->m_TopRight.x = BottomRight.x;
		pTmpTile->m_TopRight.y = TopLeft.y;
		pTmpTile->m_BottomRight = BottomRight;
	}

	static void FillTmpTileSpeedup(CGraphicTile *pTmpTile, CGraphicTileTextureCoords *pTmpTex, unsigned char Flags, int x, int y, const ivec2 &Offset, int Scale, short AngleRotate)
	{
		int Angle = AngleRotate % 360;
		FillTmpTile(pTmpTile, pTmpTex, Angle >= 270 ? ROTATION_270 : (Angle >= 180 ? ROTATION_180 : (Angle >= 90 ? ROTATION_90 : 0)), AngleRotate % 90, x, y, Offset, Scale);
	}

	static bool AddTile(std::vector<CGraphicTile> &vTmpTiles, std::vector<CGraphicTileTextureCoords> &vTmpTileTexCoords, unsigned char Index, unsigned char Flags, int x, int y, bool DoTextureCoords, bool FillSpeedup = false, int AngleRotate = -1, const ivec2 &Offset = ivec2{0, 0}, int Scale = 32)
	{
		if(Index <= 0)
			return false;

		vTmpTiles.emplace_back();
		CGraphicTile &Tile = vTmpTiles.back();
		CGraphicTileTextureCoords *pTileTex = nullptr;
		if(DoTextureCoords)
		{
			vTmpTileTexCoords.emplace_back();
			CGraphicTileTextureCoords &TileTex = vTmpTileTexCoords.back();
			pTileTex = &TileTex;
		}
		if(FillSpeedup)
			FillTmpTileSpeedup(&Tile, pTileTex, Flags, x, y, Offset, Scale, AngleRotate);
		else
			FillTmpTile(&Tile, pTileTex, Flags, Index, x, y, Offset, Scale);

		return true;
	}

	class CTmpQuadVertexTextured
	{
	public:
		float m_X, m_Y, m_CenterX, m_CenterY;
		unsigned char m_R, m_G, m_B, m_A;
		float m_U, m_V;
	};

	class CTmpQuadVertex
	{
	public:
		float m_X, m_Y, m_CenterX, m_CenterY;
		unsigned char m_R, m_G, m_B, m_A;
	};

	class CTmpQuad
	{
	public:
		CTmpQuadVertex m_aVertices[4];
	};

	class CTmpQuadTextured
	{
	public:
		CTmpQuadVertexTextured m_aVertices[4];
	};

	int ImmediateTileRenderFlags(const CRenderLayerParams &Params, bool TileAndQuadBuffering)
	{
		int Flags = Params.m_RenderTileBorder ? TILERENDERFLAG_EXTEND : 0;
		// 整图导出按完整设计绘制并显式关闭图层缓冲，保留完整导出范围。
		if(TileAndQuadBuffering || Params.m_RenderType != ERenderType::RENDERTYPE_FULL_DESIGN)
			Flags |= TILERENDERFLAG_LIMIT_IMMEDIATE_WORK;
		return Flags;
	}

	bool BindTileNumberTexture(IGraphics &Graphics, IGraphics::CTextureHandle Texture)
	{
		if(!Graphics.IsTextureHandleAllocated(Texture))
			return false;
		Graphics.TextureSet(Texture);
		return true;
	}

}

static bool CheckedDataSize(size_t Count, size_t ItemSize, size_t &DataSize)
{
	if(ItemSize != 0 && Count > std::numeric_limits<size_t>::max() / ItemSize)
	{
		DataSize = 0;
		return false;
	}
	DataSize = Count * ItemSize;
	return true;
}

static bool CheckedAddSize(size_t Lhs, size_t Rhs, size_t &DataSize)
{
	if(Lhs > std::numeric_limits<size_t>::max() - Rhs)
	{
		DataSize = 0;
		return false;
	}
	DataSize = Lhs + Rhs;
	return true;
}

bool CRenderLayerTile::CTileLayerVisuals::Init(unsigned int Width, unsigned int Height)
{
	m_Width = Width;
	m_Height = Height;
	if(Width == 0 || Height == 0)
		return false;
	if constexpr(sizeof(unsigned int) >= sizeof(ptrdiff_t))
		if(Width >= std::numeric_limits<std::ptrdiff_t>::max() || Height >= std::numeric_limits<std::ptrdiff_t>::max())
			return false;

	m_vTilesOfLayer.reserve((size_t)Height * (size_t)Width);

	m_vBorderTop.resize(Width);
	m_vBorderBottom.resize(Width);

	m_vBorderLeft.resize(Height);
	m_vBorderRight.resize(Height);
	return true;
}

/**************
 * Base Layer *
 **************/

CRenderLayer::CRenderLayer(int GroupId, int LayerId, int Flags) :
	m_GroupId(GroupId), m_LayerId(LayerId), m_Flags(Flags) {}

void CRenderLayer::OnInit(IGraphics *pGraphics, ITextRender *pTextRender, CRenderMap *pRenderMap, std::shared_ptr<CEnvelopeManager> &pEnvelopeManager, IMap *pMap, IMapImages *pMapImages, bool TileAndQuadBuffering)
{
	CRenderComponent::OnInit(pGraphics, pTextRender, pRenderMap);
	m_pMap = pMap;
	m_pMapImages = pMapImages;
	m_pEnvelopeManager = pEnvelopeManager;
	m_TileAndQuadBuffering = TileAndQuadBuffering;
}

void CRenderLayer::UseTexture(IGraphics::CTextureHandle TextureHandle)
{
	if(TextureHandle.IsValid())
		Graphics()->TextureSet(TextureHandle);
	else
		Graphics()->TextureClear();
}

bool CRenderLayer::IsVisibleInClipRegion(const std::optional<CClipRegion> &ClipRegion) const
{
	// always show unclipped regions
	if(!ClipRegion.has_value())
		return true;

	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	float Left = ClipRegion->m_X;
	float Top = ClipRegion->m_Y;
	float Right = ClipRegion->m_X + ClipRegion->m_Width;
	float Bottom = ClipRegion->m_Y + ClipRegion->m_Height;

	return Right >= ScreenX0 && Left <= ScreenX1 && Bottom >= ScreenY0 && Top <= ScreenY1;
}

/**************
 * Group *
 **************/

CRenderLayerGroup::CRenderLayerGroup(int GroupId, CMapItemGroup *pGroup) :
	CRenderLayer(GroupId, 0, 0), m_pGroup(pGroup) {}

CMapLoadTask CRenderLayerGroup::Init()
{
	co_return;
}

std::optional<std::array<float, 4>> CRenderLayerGroup::ScreenForGroup(const CRenderLayerParams &Params) const
{
	const int ParallaxZoom = std::clamp(maximum(m_pGroup->m_ParallaxX, m_pGroup->m_ParallaxY), 0, 100);
	std::array<float, 4> aPoints;
	Graphics()->MapScreenToWorld(Params.m_Center.x, Params.m_Center.y, m_pGroup->m_ParallaxX, m_pGroup->m_ParallaxY, static_cast<float>(ParallaxZoom),
		m_pGroup->m_OffsetX, m_pGroup->m_OffsetY, Graphics()->GameScreenAspect(), Params.m_Zoom, aPoints.data());
	return MapRenderScreen::IsValidScreen(aPoints) ? std::make_optional(aPoints) : std::nullopt;
}

bool CRenderLayerGroup::DoRender(const CRenderLayerParams &Params)
{
	// 组没有 clip 时也不能发布坏投影；失败关闭旧裁剪并跳过组成员。
	if(!ScreenForGroup(Params))
	{
		Graphics()->ClipDisable();
		return false;
	}

	if(!g_Config.m_GfxNoclip || Params.m_RenderType == ERenderType::RENDERTYPE_FULL_DESIGN)
	{
		Graphics()->ClipDisable();
		if(m_pGroup->m_Version >= 2 && m_pGroup->m_UseClipping)
		{
			std::array<float, 4> aPoints;
			Graphics()->MapScreenToWorld(Params.m_Center.x, Params.m_Center.y, 100.0f, 100.0f, 100.0f,
				0, 0, Graphics()->GameScreenAspect(), Params.m_Zoom, aPoints.data());
			const auto Clip = MapRenderScreen::GroupClip(aPoints, Graphics()->ScreenWidth(), Graphics()->ScreenHeight(),
				{m_pGroup->m_ClipX, m_pGroup->m_ClipY, m_pGroup->m_ClipW, m_pGroup->m_ClipH});
			if(!Clip)
				return false;
			Graphics()->MapScreen(aPoints[0], aPoints[1], aPoints[2], aPoints[3]);

			// Render debug before enabling the clip
			if(Params.m_DebugRenderGroupClips)
			{
				char aDebugText[32];
				str_format(aDebugText, sizeof(aDebugText), "Group %d", m_GroupId);
				RenderMap()->RenderDebugClip(m_pGroup->m_ClipX, m_pGroup->m_ClipY, m_pGroup->m_ClipW, m_pGroup->m_ClipH, ColorRGBA(1.0f, 0.0f, 0.0f, 1.0f), Params.m_Zoom, aDebugText);
			}

			Graphics()->ClipEnable(Clip->m_X, Clip->m_Y, Clip->m_Width, Clip->m_Height);
		}
	}
	return true;
}

void CRenderLayerGroup::Render(const CRenderLayerParams &Params)
{
	const auto Screen = ScreenForGroup(Params);
	if(!Screen)
	{
		Graphics()->ClipDisable();
		return;
	}
	Graphics()->MapScreen((*Screen)[0], (*Screen)[1], (*Screen)[2], (*Screen)[3]);
}

/**************
 * Tile Layer *
 **************/

CRenderLayerTile::CRenderLayerTile(int GroupId, int LayerId, int Flags, CMapItemLayerTilemap *pLayerTilemap) :
	CRenderLayer(GroupId, LayerId, Flags)
{
	m_pLayerTilemap = pLayerTilemap;
	m_Color = ColorRGBA(m_pLayerTilemap->m_Color.r / 255.0f, m_pLayerTilemap->m_Color.g / 255.0f, m_pLayerTilemap->m_Color.b / 255.0f, pLayerTilemap->m_Color.a / 255.0f);
	m_pTiles = nullptr;
}

void CRenderLayerTile::RenderTileLayer(const ColorRGBA &Color, const CRenderLayerParams &Params, CTileLayerVisuals *pTileLayerVisuals)
{
	CTileLayerVisuals &Visuals = pTileLayerVisuals ? *pTileLayerVisuals : QmCheckedOptional(m_VisualTiles);
	if(Visuals.m_BufferContainerIndex == -1)
		return; // no visuals were created

	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);

	const auto ScreenRectRange = MapRenderScreen::TileRange(ScreenX0, ScreenY0, ScreenX1, ScreenY1, 32.0f, MapRenderScreen::ETileRangeMode::BUFFERED);
	if(!ScreenRectRange)
		return;
	int ScreenRectY0 = ScreenRectRange->m_Y0;
	int ScreenRectX0 = ScreenRectRange->m_X0;
	int ScreenRectY1 = ScreenRectRange->m_Y1;
	int ScreenRectX1 = ScreenRectRange->m_X1;

	if(IsVisibleInClipRegion(m_LayerClip))
	{
		float VisibleX0 = ScreenX0;
		float VisibleY0 = ScreenY0;
		float VisibleX1 = ScreenX1;
		float VisibleY1 = ScreenY1;
		if(m_LayerClip.has_value())
		{
			const CClipRegion &Clip = QmCheckedOptional(m_LayerClip);
			VisibleX0 = std::max(VisibleX0, Clip.m_X);
			VisibleY0 = std::max(VisibleY0, Clip.m_Y);
			VisibleX1 = std::min(VisibleX1, Clip.m_X + Clip.m_Width);
			VisibleY1 = std::min(VisibleY1, Clip.m_Y + Clip.m_Height);
		}

		// create the indice buffers we want to draw -- reuse them
		m_vpRenderTileLayerIndexOffsets.clear();
		m_vRenderTileLayerDrawCounts.clear();

		const auto VisibleRectRange = MapRenderScreen::TileRange(VisibleX0, VisibleY0, VisibleX1, VisibleY1, 32.0f, MapRenderScreen::ETileRangeMode::BUFFERED);
		if(VisibleRectRange)
		{
			const int X0 = std::max(VisibleRectRange->m_X0, 0);
			const int X1 = std::min(VisibleRectRange->m_X1, (int)Visuals.m_Width);
			const int Y0 = std::max(VisibleRectRange->m_Y0, 0);
			const int Y1 = std::min(VisibleRectRange->m_Y1, (int)Visuals.m_Height);
			if(X0 < X1 && Y0 < Y1)
			{
				QmBuildTileLayerDrawRanges((int)Visuals.m_Width, X0, X1, Y0, Y1,
					[&](size_t Index) { return Visuals.m_vTilesOfLayer[Index].IndexBufferByteOffset(); },
					[&](size_t Index) { return Visuals.m_vTilesOfLayer[Index].DoDraw(); },
					m_vRenderTileLayerRanges);
				if(!m_vRenderTileLayerRanges.empty())
				{
					m_vpRenderTileLayerIndexOffsets.resize(m_vRenderTileLayerRanges.size());
					m_vRenderTileLayerDrawCounts.resize(m_vRenderTileLayerRanges.size());
					for(size_t i = 0; i < m_vRenderTileLayerRanges.size(); ++i)
					{
						m_vpRenderTileLayerIndexOffsets[i] = (offset_ptr_size)m_vRenderTileLayerRanges[i].m_Offset;
						m_vRenderTileLayerDrawCounts[i] = m_vRenderTileLayerRanges[i].m_Count;
					}
					Graphics()->RenderTileLayer(Visuals.m_BufferContainerIndex, Color, m_vpRenderTileLayerIndexOffsets.data(), m_vRenderTileLayerDrawCounts.data(), m_vpRenderTileLayerIndexOffsets.size());
				}
			}
		}
	}

	if(Params.m_RenderTileBorder && (ScreenRectX1 > (int)Visuals.m_Width || ScreenRectY1 > (int)Visuals.m_Height || ScreenRectX0 < 0 || ScreenRectY0 < 0))
	{
		RenderTileBorder(Color, ScreenRectX0, ScreenRectY0, ScreenRectX1, ScreenRectY1, &Visuals);
	}
}

void CRenderLayerTile::RenderTileBorder(const ColorRGBA &Color, int BorderX0, int BorderY0, int BorderX1, int BorderY1, CTileLayerVisuals *pTileLayerVisuals)
{
	CTileLayerVisuals &Visuals = *pTileLayerVisuals;

	int Y0 = std::max(0, BorderY0);
	int X0 = std::max(0, BorderX0);
	int Y1 = std::min((int)Visuals.m_Height, BorderY1);
	int X1 = std::min((int)Visuals.m_Width, BorderX1);

	// corners
	auto DrawCorner = [&](vec2 Offset, vec2 Scale, CTileLayerVisuals::CTileVisual &Visual) {
		Offset *= 32.0f;
		Graphics()->RenderBorderTiles(Visuals.m_BufferContainerIndex, Color, (offset_ptr_size)Visual.IndexBufferByteOffset(), Offset, Scale, 1);
	};

	if(BorderX0 < 0)
	{
		// Draw corners on left side
		if(BorderY0 < 0 && Visuals.m_BorderTopLeft.DoDraw())
		{
			DrawCorner(
				vec2(0, 0),
				vec2(std::abs(BorderX0), std::abs(BorderY0)),
				Visuals.m_BorderTopLeft);
		}
		if(BorderY1 > (int)Visuals.m_Height && Visuals.m_BorderBottomLeft.DoDraw())
		{
			DrawCorner(
				vec2(0, Visuals.m_Height),
				vec2(std::abs(BorderX0), BorderY1 - Visuals.m_Height),
				Visuals.m_BorderBottomLeft);
		}
	}
	if(BorderX1 > (int)Visuals.m_Width)
	{
		// Draw corners on right side
		if(BorderY0 < 0 && Visuals.m_BorderTopRight.DoDraw())
		{
			DrawCorner(
				vec2(Visuals.m_Width, 0),
				vec2(BorderX1 - Visuals.m_Width, std::abs(BorderY0)),
				Visuals.m_BorderTopRight);
		}
		if(BorderY1 > (int)Visuals.m_Height && Visuals.m_BorderBottomRight.DoDraw())
		{
			DrawCorner(
				vec2(Visuals.m_Width, Visuals.m_Height),
				vec2(BorderX1 - Visuals.m_Width, BorderY1 - Visuals.m_Height),
				Visuals.m_BorderBottomRight);
		}
	}

	// borders
	auto DrawBorder = [&](vec2 Offset, vec2 Scale, CTileLayerVisuals::CTileVisual &StartVisual, CTileLayerVisuals::CTileVisual &EndVisual) {
		unsigned int DrawNum = ((EndVisual.IndexBufferByteOffset() - StartVisual.IndexBufferByteOffset()) / (sizeof(unsigned int) * 6)) + (EndVisual.DoDraw() ? 1lu : 0lu);
		offset_ptr_size pOffset = (offset_ptr_size)StartVisual.IndexBufferByteOffset();
		Offset *= 32.0f;
		Graphics()->RenderBorderTiles(Visuals.m_BufferContainerIndex, Color, pOffset, Offset, Scale, DrawNum);
	};

	if(Y0 < (int)Visuals.m_Height && Y1 > 0)
	{
		if(BorderX1 > (int)Visuals.m_Width)
		{
			// Draw right border
			DrawBorder(
				vec2(Visuals.m_Width, 0),
				vec2(BorderX1 - Visuals.m_Width, 1.f),
				Visuals.m_vBorderRight[Y0], Visuals.m_vBorderRight[Y1 - 1]);
		}
		if(BorderX0 < 0)
		{
			// Draw left border
			DrawBorder(
				vec2(0, 0),
				vec2(std::abs(BorderX0), 1),
				Visuals.m_vBorderLeft[Y0], Visuals.m_vBorderLeft[Y1 - 1]);
		}
	}

	if(X0 < (int)Visuals.m_Width && X1 > 0)
	{
		if(BorderY0 < 0)
		{
			// Draw top border
			DrawBorder(
				vec2(0, 0),
				vec2(1, std::abs(BorderY0)),
				Visuals.m_vBorderTop[X0], Visuals.m_vBorderTop[X1 - 1]);
		}
		if(BorderY1 > (int)Visuals.m_Height)
		{
			// Draw bottom border
			DrawBorder(
				vec2(0, Visuals.m_Height),
				vec2(1, BorderY1 - Visuals.m_Height),
				Visuals.m_vBorderBottom[X0], Visuals.m_vBorderBottom[X1 - 1]);
		}
	}
}

void CRenderLayerTile::RenderKillTileBorder(const ColorRGBA &Color)
{
	CTileLayerVisuals &Visuals = QmCheckedOptional(m_VisualTiles);
	if(Visuals.m_BufferContainerIndex == -1)
		return; // no visuals were created

	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);

	const auto BorderRange = MapRenderScreen::TileRange(ScreenX0, ScreenY0, ScreenX1, ScreenY1, 32.0f, MapRenderScreen::ETileRangeMode::BUFFERED);
	if(!BorderRange)
		return;
	int BorderY0 = BorderRange->m_Y0;
	int BorderX0 = BorderRange->m_X0;
	int BorderY1 = BorderRange->m_Y1;
	int BorderX1 = BorderRange->m_X1;

	if(BorderX0 >= -BorderRenderDistance && BorderY0 >= -BorderRenderDistance && BorderX1 <= (int)Visuals.m_Width + BorderRenderDistance && BorderY1 <= (int)Visuals.m_Height + BorderRenderDistance)
		return;
	if(!Visuals.m_BorderKillTile.DoDraw())
		return;

	BorderX0 = std::clamp(BorderX0, -300, (int)Visuals.m_Width + 299);
	BorderY0 = std::clamp(BorderY0, -300, (int)Visuals.m_Height + 299);
	BorderX1 = std::clamp(BorderX1, -300, (int)Visuals.m_Width + 299);
	BorderY1 = std::clamp(BorderY1, -300, (int)Visuals.m_Height + 299);

	auto DrawKillBorder = [&](vec2 Offset, vec2 Scale) {
		offset_ptr_size pOffset = (offset_ptr_size)Visuals.m_BorderKillTile.IndexBufferByteOffset();
		Offset *= 32.0f;
		Graphics()->RenderBorderTiles(Visuals.m_BufferContainerIndex, Color, pOffset, Offset, Scale, 1);
	};

	// Draw left kill tile border
	if(BorderX0 < -BorderRenderDistance)
	{
		DrawKillBorder(
			vec2(BorderX0, BorderY0),
			vec2(-BorderRenderDistance - BorderX0, BorderY1 - BorderY0));
	}
	// Draw top kill tile border
	if(BorderY0 < -BorderRenderDistance)
	{
		DrawKillBorder(
			vec2(std::max(BorderX0, -BorderRenderDistance), BorderY0),
			vec2(std::min(BorderX1, (int)Visuals.m_Width + BorderRenderDistance) - std::max(BorderX0, -BorderRenderDistance), -BorderRenderDistance - BorderY0));
	}
	// Draw right kill tile border
	if(BorderX1 > (int)Visuals.m_Width + BorderRenderDistance)
	{
		DrawKillBorder(
			vec2(Visuals.m_Width + BorderRenderDistance, BorderY0),
			vec2(BorderX1 - (Visuals.m_Width + BorderRenderDistance), BorderY1 - BorderY0));
	}
	// Draw bottom kill tile border
	if(BorderY1 > (int)Visuals.m_Height + BorderRenderDistance)
	{
		DrawKillBorder(
			vec2(std::max(BorderX0, -BorderRenderDistance), Visuals.m_Height + BorderRenderDistance),
			vec2(std::min(BorderX1, (int)Visuals.m_Width + BorderRenderDistance) - std::max(BorderX0, -BorderRenderDistance), BorderY1 - (Visuals.m_Height + BorderRenderDistance)));
	}
}

ColorRGBA CRenderLayerTile::GetRenderColor(const CRenderLayerParams &Params) const
{
	ColorRGBA Color = m_Color;
	if(Params.m_EntityOverlayVal && Params.m_RenderType != ERenderType::RENDERTYPE_BACKGROUND_FORCE)
		Color.a *= (100 - Params.m_EntityOverlayVal) / 100.0f;

	ColorRGBA ColorEnv = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
	m_pEnvelopeManager->EnvelopeEval()->EnvelopeEval(m_pLayerTilemap->m_ColorEnvOffset, m_pLayerTilemap->m_ColorEnv, ColorEnv, 4);
	Color = Color.Multiply(ColorEnv);
	return Color;
}

void CRenderLayerTile::Render(const CRenderLayerParams &Params)
{
	if(!RenderTileLayerProcedural(Params))
	{
		UseTexture(GetTexture());
		const ColorRGBA Color = GetRenderColor(Params);
		if(Graphics()->IsTileBufferingEnabled() && m_TileAndQuadBuffering)
			RenderTileLayerWithTileBuffer(Color, Params);
		else
			RenderTileLayerNoTileBuffer(Color, Params);
	}

	if(Params.m_DebugRenderTileClips && m_LayerClip.has_value())
	{
		const CClipRegion &Clip = QmCheckedOptional(m_LayerClip);
		char aDebugText[32];
		str_format(aDebugText, sizeof(aDebugText), "Group %d LayerId %d", m_GroupId, m_LayerId);
		RenderMap()->RenderDebugClip(Clip.m_X, Clip.m_Y, Clip.m_Width, Clip.m_Height, ColorRGBA(1.0f, 0.5f, 0.0f, 1.0f), Params.m_Zoom, aDebugText);
	}
}

bool CRenderLayerTile::DoRender(const CRenderLayerParams &Params)
{
	// skip rendering if we render background force, but deactivated tile layer and want to render a tilelayer
	if(!g_Config.m_ClBackgroundShowTilesLayers && Params.m_RenderType == ERenderType::RENDERTYPE_BACKGROUND_FORCE)
		return false;

	// skip rendering anything but entities if we only want to render entities
	if(Params.m_EntityOverlayVal == 100 && Params.m_RenderType != ERenderType::RENDERTYPE_BACKGROUND_FORCE)
		return false;

	// skip rendering if detail layers if not wanted
	if(m_Flags & LAYERFLAG_DETAIL && !g_Config.m_GfxHighDetail && Params.m_RenderType != ERenderType::RENDERTYPE_FULL_DESIGN) // detail but no details
		return false;
	return true;
}

void CRenderLayerTile::RenderTileLayerWithTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params)
{
	RenderTileLayer(Color, Params);
}

void CRenderLayerTile::RenderTileLayerNoTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params)
{
	const int TileRenderFlags = ImmediateTileRenderFlags(Params, m_TileAndQuadBuffering);
	Graphics()->BlendNone();
	RenderMap()->RenderTilemap(m_pTiles, m_pLayerTilemap->m_Width, m_pLayerTilemap->m_Height, 32.0f, Color, TileRenderFlags | LAYERRENDERFLAG_OPAQUE);
	Graphics()->BlendNormal();
	RenderMap()->RenderTilemap(m_pTiles, m_pLayerTilemap->m_Width, m_pLayerTilemap->m_Height, 32.0f, Color, TileRenderFlags | LAYERRENDERFLAG_TRANSPARENT);
}

CMapLoadTask CRenderLayerTile::Init()
{
	if(m_pLayerTilemap->m_Image >= 0 && m_pLayerTilemap->m_Image < m_pMapImages->Num())
		m_TextureHandle = m_pMapImages->Get(m_pLayerTilemap->m_Image);
	else
		m_TextureHandle.Invalidate();
	co_await UploadTileData(m_VisualTiles, 0, false);

	// 设计层上传 GPU 后不再需要原始 tile 数据，释放可显著降低大地图内存占用。
	if(IsDesignLayer() && Graphics()->IsTileBufferingEnabled() && m_TileAndQuadBuffering)
	{
		m_pMap->UnloadData(GetDataIndex());
		m_pTiles = nullptr;
		m_TileDataLoaded = false;
	}
}

CMapLoadTask CRenderLayerTile::UploadTileData(std::optional<CTileLayerVisuals> &VisualsOptional, int CurOverlay, bool AddAsSpeedup, bool IsGameLayer, FTileFilter Filter)
{
	if(!Graphics()->IsTileBufferingEnabled() || !m_TileAndQuadBuffering)
		co_return;

	CMapLoadSliceBudget SliceBudget;

	// prepare all visuals for all tile layers
	std::vector<CGraphicTile> vTmpTiles;
	std::vector<CGraphicTileTextureCoords> vTmpTileTexCoords;
	std::vector<CGraphicTile> vTmpBorderTopTiles;
	std::vector<CGraphicTileTextureCoords> vTmpBorderTopTilesTexCoords;
	std::vector<CGraphicTile> vTmpBorderLeftTiles;
	std::vector<CGraphicTileTextureCoords> vTmpBorderLeftTilesTexCoords;
	std::vector<CGraphicTile> vTmpBorderRightTiles;
	std::vector<CGraphicTileTextureCoords> vTmpBorderRightTilesTexCoords;
	std::vector<CGraphicTile> vTmpBorderBottomTiles;
	std::vector<CGraphicTileTextureCoords> vTmpBorderBottomTilesTexCoords;
	std::vector<CGraphicTile> vTmpBorderCorners;
	std::vector<CGraphicTileTextureCoords> vTmpBorderCornersTexCoords;

	// 数字覆盖层绘制时绑定独立图集，底层贴图失败也需要保留纹理坐标。
	const bool DoTextureCoords = CurOverlay != 0 || GetTexture().IsValid();

	// create the visual and set it in the optional, afterwards get it
	CTileLayerVisuals v;
	v.OnInit(this);
	VisualsOptional = v;
	CTileLayerVisuals &Visuals = QmCheckedOptional(VisualsOptional);

	if(!Visuals.Init(m_pLayerTilemap->m_Width, m_pLayerTilemap->m_Height))
		co_return;

	Visuals.m_IsTextured = DoTextureCoords;

	if(!DoTextureCoords)
	{
		vTmpTiles.reserve((size_t)m_pLayerTilemap->m_Width * m_pLayerTilemap->m_Height);
		vTmpBorderTopTiles.reserve((size_t)m_pLayerTilemap->m_Width);
		vTmpBorderBottomTiles.reserve((size_t)m_pLayerTilemap->m_Width);
		vTmpBorderLeftTiles.reserve((size_t)m_pLayerTilemap->m_Height);
		vTmpBorderRightTiles.reserve((size_t)m_pLayerTilemap->m_Height);
		vTmpBorderCorners.reserve((size_t)4);
	}
	else
	{
		vTmpTileTexCoords.reserve((size_t)m_pLayerTilemap->m_Width * m_pLayerTilemap->m_Height);
		vTmpBorderTopTilesTexCoords.reserve((size_t)m_pLayerTilemap->m_Width);
		vTmpBorderBottomTilesTexCoords.reserve((size_t)m_pLayerTilemap->m_Width);
		vTmpBorderLeftTilesTexCoords.reserve((size_t)m_pLayerTilemap->m_Height);
		vTmpBorderRightTilesTexCoords.reserve((size_t)m_pLayerTilemap->m_Height);
		vTmpBorderCornersTexCoords.reserve((size_t)4);
	}

	int DrawLeft = m_pLayerTilemap->m_Width;
	int DrawRight = 0;
	int DrawTop = m_pLayerTilemap->m_Height;
	int DrawBottom = 0;

	unsigned TilesSinceYield = 0;
	int x = 0;
	int y = 0;
	for(y = 0; y < m_pLayerTilemap->m_Height; ++y)
	{
		for(x = 0; x < m_pLayerTilemap->m_Width; ++x)
		{
			// 纹理层每块 tile 的坐标/顶点计算可达数微秒，4096 块会超过 2ms 预算；
			// 改为每 256 块检查一次时间预算，超出即让出。
			if(++TilesSinceYield >= 256)
			{
				TilesSinceYield = 0;
				if(SliceBudget.Expired())
					co_await std::suspend_always{};
			}
			unsigned char Index = 0;
			unsigned char Flags = 0;
			int AngleRotate = -1;
			GetTileData(&Index, &Flags, &AngleRotate, x, y, CurOverlay);
			if(Filter && !Filter(Index, Flags, AngleRotate, x, y, CurOverlay))
				Index = 0;

			// the amount of tiles handled before this tile
			int TilesHandledCount = vTmpTiles.size();
			auto &TileVisual = Visuals.m_vTilesOfLayer.emplace_back();
			TileVisual.SetIndexBufferByteOffset((offset_ptr32)(TilesHandledCount));

			if(AddTile(vTmpTiles, vTmpTileTexCoords, Index, Flags, x, y, DoTextureCoords, AddAsSpeedup, AngleRotate))
			{
				TileVisual.Draw(true);

				// calculate clip region boundaries based on draws
				DrawLeft = std::min(DrawLeft, x);
				DrawRight = std::max(DrawRight, x);
				DrawTop = std::min(DrawTop, y);
				DrawBottom = std::max(DrawBottom, y);
			}

			// do the border tiles
			if(x == 0)
			{
				if(y == 0)
				{
					Visuals.m_BorderTopLeft.SetIndexBufferByteOffset((offset_ptr32)(vTmpBorderCorners.size()));
					if(AddTile(vTmpBorderCorners, vTmpBorderCornersTexCoords, Index, Flags, 0, 0, DoTextureCoords, AddAsSpeedup, AngleRotate, ivec2{-32, -32}))
						Visuals.m_BorderTopLeft.Draw(true);
				}
				else if(y == m_pLayerTilemap->m_Height - 1)
				{
					Visuals.m_BorderBottomLeft.SetIndexBufferByteOffset((offset_ptr32)(vTmpBorderCorners.size()));
					if(AddTile(vTmpBorderCorners, vTmpBorderCornersTexCoords, Index, Flags, 0, 0, DoTextureCoords, AddAsSpeedup, AngleRotate, ivec2{-32, 0}))
						Visuals.m_BorderBottomLeft.Draw(true);
				}
				Visuals.m_vBorderLeft[y].SetIndexBufferByteOffset((offset_ptr32)(vTmpBorderLeftTiles.size()));
				if(AddTile(vTmpBorderLeftTiles, vTmpBorderLeftTilesTexCoords, Index, Flags, 0, y, DoTextureCoords, AddAsSpeedup, AngleRotate, ivec2{-32, 0}))
					Visuals.m_vBorderLeft[y].Draw(true);
			}
			else if(x == m_pLayerTilemap->m_Width - 1)
			{
				if(y == 0)
				{
					Visuals.m_BorderTopRight.SetIndexBufferByteOffset((offset_ptr32)(vTmpBorderCorners.size()));
					if(AddTile(vTmpBorderCorners, vTmpBorderCornersTexCoords, Index, Flags, 0, 0, DoTextureCoords, AddAsSpeedup, AngleRotate, ivec2{0, -32}))
						Visuals.m_BorderTopRight.Draw(true);
				}
				else if(y == m_pLayerTilemap->m_Height - 1)
				{
					Visuals.m_BorderBottomRight.SetIndexBufferByteOffset((offset_ptr32)(vTmpBorderCorners.size()));
					if(AddTile(vTmpBorderCorners, vTmpBorderCornersTexCoords, Index, Flags, 0, 0, DoTextureCoords, AddAsSpeedup, AngleRotate, ivec2{0, 0}))
						Visuals.m_BorderBottomRight.Draw(true);
				}
				Visuals.m_vBorderRight[y].SetIndexBufferByteOffset((offset_ptr32)(vTmpBorderRightTiles.size()));
				if(AddTile(vTmpBorderRightTiles, vTmpBorderRightTilesTexCoords, Index, Flags, 0, y, DoTextureCoords, AddAsSpeedup, AngleRotate, ivec2{0, 0}))
					Visuals.m_vBorderRight[y].Draw(true);
			}
			if(y == 0)
			{
				Visuals.m_vBorderTop[x].SetIndexBufferByteOffset((offset_ptr32)(vTmpBorderTopTiles.size()));
				if(AddTile(vTmpBorderTopTiles, vTmpBorderTopTilesTexCoords, Index, Flags, x, 0, DoTextureCoords, AddAsSpeedup, AngleRotate, ivec2{0, -32}))
					Visuals.m_vBorderTop[x].Draw(true);
			}
			else if(y == m_pLayerTilemap->m_Height - 1)
			{
				Visuals.m_vBorderBottom[x].SetIndexBufferByteOffset((offset_ptr32)(vTmpBorderBottomTiles.size()));
				if(AddTile(vTmpBorderBottomTiles, vTmpBorderBottomTilesTexCoords, Index, Flags, x, 0, DoTextureCoords, AddAsSpeedup, AngleRotate, ivec2{0, 0}))
					Visuals.m_vBorderBottom[x].Draw(true);
			}
		}
	}

	// shrink clip region
	// we only apply the clip once for the first overlay type (tile visuals). Physic layers can have multiple layers for text, e.g. speedup force
	// the first overlay is always the largest and you will never find an overlay, where the text is written over AIR
	if(CurOverlay == 0)
	{
		if(DrawLeft > DrawRight || DrawTop > DrawBottom)
		{
			// we are drawing nothing, layer is empty
			QmCheckedOptional(m_LayerClip).m_Height = 0.0f;
			QmCheckedOptional(m_LayerClip).m_Width = 0.0f;
		}
		else
		{
			QmCheckedOptional(m_LayerClip).m_X = DrawLeft * 32.0f;
			QmCheckedOptional(m_LayerClip).m_Y = DrawTop * 32.0f;
			QmCheckedOptional(m_LayerClip).m_Width = (DrawRight - DrawLeft + 1) * 32.0f;
			QmCheckedOptional(m_LayerClip).m_Height = (DrawBottom - DrawTop + 1) * 32.0f;
		}
	}

	// append one kill tile to the gamelayer
	if(IsGameLayer)
	{
		Visuals.m_BorderKillTile.SetIndexBufferByteOffset((offset_ptr32)(vTmpTiles.size()));
		if(AddTile(vTmpTiles, vTmpTileTexCoords, TILE_DEATH, 0, 0, 0, DoTextureCoords))
			Visuals.m_BorderKillTile.Draw(true);
	}

	// CTileVisual 的第 28 位存储绘制标记，索引的字节偏移也必须能用 offset_ptr 表示。
	constexpr uint64_t MaxTileOffset = std::min<uint64_t>(0x0fffffff, std::numeric_limits<offset_ptr>::max() / (6 * sizeof(uint32_t)));
	const uint64_t TotalTiles = static_cast<uint64_t>(vTmpTiles.size()) + vTmpBorderCorners.size() +
				    vTmpBorderTopTiles.size() + vTmpBorderBottomTiles.size() + vTmpBorderLeftTiles.size() + vTmpBorderRightTiles.size();
	if(TotalTiles > MaxTileOffset)
	{
		log_error("map/render", "Tile layer exceeds the buffered index range.");
		co_return;
	}

	// inserts and clears tiles and tile texture coords
	auto InsertTiles = [&](std::vector<CGraphicTile> &vTiles, std::vector<CGraphicTileTextureCoords> &vTexCoords) {
		vTmpTiles.insert(vTmpTiles.end(), vTiles.begin(), vTiles.end());
		vTmpTileTexCoords.insert(vTmpTileTexCoords.end(), vTexCoords.begin(), vTexCoords.end());
		vTiles.clear();
		vTexCoords.clear();
	};

	// add the border corners, then the borders and fix their byte offsets
	int TilesHandledCount = vTmpTiles.size();
	Visuals.m_BorderTopLeft.AddIndexBufferByteOffset(TilesHandledCount);
	Visuals.m_BorderTopRight.AddIndexBufferByteOffset(TilesHandledCount);
	Visuals.m_BorderBottomLeft.AddIndexBufferByteOffset(TilesHandledCount);
	Visuals.m_BorderBottomRight.AddIndexBufferByteOffset(TilesHandledCount);

	// add the Corners to the tiles
	InsertTiles(vTmpBorderCorners, vTmpBorderCornersTexCoords);

	// now the borders
	int TilesHandledCountTop = vTmpTiles.size();
	int TilesHandledCountBottom = TilesHandledCountTop + vTmpBorderTopTiles.size();
	int TilesHandledCountLeft = TilesHandledCountBottom + vTmpBorderBottomTiles.size();
	int TilesHandledCountRight = TilesHandledCountLeft + vTmpBorderLeftTiles.size();

	if(m_pLayerTilemap->m_Width > 0 && m_pLayerTilemap->m_Height > 0)
	{
		for(int i = 0; i < std::max(m_pLayerTilemap->m_Width, m_pLayerTilemap->m_Height); ++i)
		{
			if(i < m_pLayerTilemap->m_Width)
			{
				Visuals.m_vBorderTop[i].AddIndexBufferByteOffset(TilesHandledCountTop);
				Visuals.m_vBorderBottom[i].AddIndexBufferByteOffset(TilesHandledCountBottom);
			}
			if(i < m_pLayerTilemap->m_Height)
			{
				Visuals.m_vBorderLeft[i].AddIndexBufferByteOffset(TilesHandledCountLeft);
				Visuals.m_vBorderRight[i].AddIndexBufferByteOffset(TilesHandledCountRight);
			}
		}
	}

	InsertTiles(vTmpBorderTopTiles, vTmpBorderTopTilesTexCoords);
	InsertTiles(vTmpBorderBottomTiles, vTmpBorderBottomTilesTexCoords);
	InsertTiles(vTmpBorderLeftTiles, vTmpBorderLeftTilesTexCoords);
	InsertTiles(vTmpBorderRightTiles, vTmpBorderRightTilesTexCoords);

	Visuals.m_BufferContainerIndex = -1;

	size_t TileTexCoordsDataSize = 0;
	size_t TileDataSize = 0;
	size_t UploadDataSize = 0;
	if(!CheckedDataSize(vTmpTileTexCoords.size(), sizeof(CGraphicTileTextureCoords), TileTexCoordsDataSize) ||
		!CheckedDataSize(vTmpTiles.size(), sizeof(CGraphicTile), TileDataSize) ||
		!CheckedAddSize(TileTexCoordsDataSize, TileDataSize, UploadDataSize))
	{
		log_error("map/render", "Tile layer upload data size overflow.");
		co_return;
	}
	if(UploadDataSize == 0)
	{
		co_return;
	}

	// 合并与缓冲上传是内存/驱动侧的原子单元，先让出，避免和上一段循环落在同一 2ms 切片。
	co_await std::suspend_always{};

	std::unique_ptr<void, decltype(&free)> pUploadData(malloc(UploadDataSize), free);
	if(pUploadData == nullptr)
	{
		log_error("map/render", "Failed to allocate tile layer upload data.");
		co_return;
	}

	if(DoTextureCoords)
	{
		class CVertex
		{
		public:
			vec2 m_Pos;
			ubvec4 m_Tex;
		};

		static_assert(sizeof(CVertex) == sizeof(vec2) + sizeof(ubvec4)); // no padding

		CVertex *pDst = static_cast<CVertex *>(pUploadData.get());
		dbg_assert(UploadDataSize == vTmpTiles.size() * sizeof(*pDst) * 4, "invalid upload size");

		for(size_t TileIndex = 0; TileIndex < vTmpTiles.size(); ++TileIndex)
		{
			if(TileIndex != 0 && TileIndex % 512 == 0 && SliceBudget.Expired())
				co_await std::suspend_always{};
			const auto &GraphicTile = vTmpTiles[TileIndex];
			const auto &GraphicCoords = vTmpTileTexCoords[TileIndex];

			*pDst++ = {GraphicTile.m_TopLeft, GraphicCoords.m_TexCoordTopLeft};
			*pDst++ = {GraphicTile.m_TopRight, GraphicCoords.m_TexCoordTopRight};
			*pDst++ = {GraphicTile.m_BottomRight, GraphicCoords.m_TexCoordBottomRight};
			*pDst++ = {GraphicTile.m_BottomLeft, GraphicCoords.m_TexCoordBottomLeft};
		}
	}
	else
	{
		// we don't have texture coords, so we can optimize
		dbg_assert(UploadDataSize == vTmpTiles.size() * sizeof(CGraphicTile), "invalid upload size");
		auto *pDst = static_cast<CGraphicTile *>(pUploadData.get());
		for(size_t Start = 0; Start < vTmpTiles.size(); Start += 4096)
		{
			if(Start != 0 && SliceBudget.Expired())
				co_await std::suspend_always{};
			const size_t Count = std::min<size_t>(4096, vTmpTiles.size() - Start);
			mem_copy(pDst + Start, vTmpTiles.data() + Start, Count * sizeof(CGraphicTile));
		}
	}

	co_await std::suspend_always{};

	// first create the buffer object
	Visuals.m_BufferObjectIndex = Graphics()->CreateBufferObject(UploadDataSize, pUploadData.release(), 0, true);

	// then create the buffer container
	SBufferContainerInfo ContainerInfo;
	ContainerInfo.m_Stride = (DoTextureCoords ? (sizeof(float) * 2 + sizeof(ubvec4)) : 0);
	ContainerInfo.m_VertBufferBindingIndex = Visuals.m_BufferObjectIndex;
	ContainerInfo.m_vAttributes.emplace_back();
	SBufferContainerInfo::SAttribute *pAttr = &ContainerInfo.m_vAttributes.back();
	pAttr->m_DataTypeCount = 2;
	pAttr->m_Type = GRAPHICS_TYPE_FLOAT;
	pAttr->m_Normalized = false;
	pAttr->m_pOffset = nullptr;
	pAttr->m_FuncType = 0;
	if(DoTextureCoords)
	{
		ContainerInfo.m_vAttributes.emplace_back();
		pAttr = &ContainerInfo.m_vAttributes.back();
		pAttr->m_DataTypeCount = 4;
		pAttr->m_Type = GRAPHICS_TYPE_UNSIGNED_BYTE;
		pAttr->m_Normalized = false;
		pAttr->m_pOffset = (void *)(sizeof(vec2));
		pAttr->m_FuncType = 1;
	}

	Visuals.m_BufferContainerIndex = Graphics()->CreateBufferContainer(&ContainerInfo);
	// and finally inform the backend how many indices are required
	Graphics()->IndicesNumRequiredNotify(vTmpTiles.size() * 6);
}

void CRenderLayerTile::Unload()
{
	if(m_VisualTiles.has_value())
	{
		m_VisualTiles->Unload();
		m_VisualTiles = std::nullopt;
	}
}

void CRenderLayerTile::CTileLayerVisuals::Unload()
{
	DeleteGraphicsBufferPair(Graphics(), m_BufferContainerIndex, m_BufferObjectIndex);
}

int CRenderLayerTile::GetDataIndex() const
{
	return m_pLayerTilemap->m_Data;
}

void *CRenderLayerTile::GetRawData() const
{
	return m_pMap->GetData(GetDataIndex());
}

void CRenderLayerTile::OnInit(IGraphics *pGraphics, ITextRender *pTextRender, CRenderMap *pRenderMap, std::shared_ptr<CEnvelopeManager> &pEnvelopeManager, IMap *pMap, IMapImages *pMapImages, bool TileAndQuadBuffering)
{
	CRenderLayer::OnInit(pGraphics, pTextRender, pRenderMap, pEnvelopeManager, pMap, pMapImages, TileAndQuadBuffering);
	// 文件声明的长度仍可能有效，必须以图层实际取得的缓冲为准。
	m_TileDataLoaded = InitTileData();
}

CMapLoadTask CRenderLayerTile::Prepare()
{
	// set clip region
	if(!Graphics()->IsTileBufferingEnabled() || !m_TileAndQuadBuffering)
	{
		// shrink clip region, this is done in `UploadTileData` for buffered backends
		int MinX = m_pLayerTilemap->m_Width;
		int MaxX = 0;
		int MinY = m_pLayerTilemap->m_Height;
		int MaxY = 0;
		unsigned TilesSinceYield = 0;
		for(int TileY = 0; TileY < m_pLayerTilemap->m_Height; ++TileY)
		{
			for(int TileX = 0; TileX < m_pLayerTilemap->m_Width; ++TileX)
			{
				if(++TilesSinceYield == 4096)
				{
					TilesSinceYield = 0;
					co_await std::suspend_always{};
				}
				unsigned char Index = 0;
				unsigned char Flags = 0;
				int Angle = 0;
				GetTileData(&Index, &Flags, &Angle, static_cast<unsigned int>(TileX), static_cast<unsigned int>(TileY), 0);

				if(Index > 0)
				{
					MinX = std::min(TileX, MinX);
					MaxX = std::max(TileX, MaxX);
					MinY = std::min(TileY, MinY);
					MaxY = std::max(TileY, MaxY);
				}
			}
		}

		if(MinX > MaxX || MinY > MaxY)
		{
			// layer is empty
			m_LayerClip = CClipRegion(0.0f, 0.0f, 0.0f, 0.0f);
		}
		else
		{
			m_LayerClip = CClipRegion(MinX * 32.0f, MinY * 32.0f, (MaxX - MinX + 1) * 32.0f, (MaxY - MinY + 1) * 32.0f);
		}
	}
	else
	{
		m_LayerClip = CClipRegion(0.0f, 0.0f, m_pLayerTilemap->m_Width * 32.0f, m_pLayerTilemap->m_Height * 32.0f);
	}
	co_await Init();
}

bool CRenderLayerTile::InitTileData()
{
	m_pTiles = GetData<CTile>();
	return m_pTiles != nullptr;
}

template<class T>
T *CRenderLayerTile::GetData() const
{
	return (T *)GetRawData();
}

void CRenderLayerTile::GetTileData(unsigned char *pIndex, unsigned char *pFlags, int *pAngleRotate, unsigned int x, unsigned int y, int CurOverlay) const
{
	*pIndex = m_pTiles[y * m_pLayerTilemap->m_Width + x].m_Index;
	*pFlags = m_pTiles[y * m_pLayerTilemap->m_Width + x].m_Flags;
}

/**************
 * Quad Layer *
 **************/

CRenderLayerQuads::CRenderLayerQuads(int GroupId, int LayerId, int Flags, CMapItemLayerQuads *pLayerQuads) :
	CRenderLayer(GroupId, LayerId, Flags)
{
	m_pLayerQuads = pLayerQuads;
	m_pQuads = nullptr;
}

void CRenderLayerQuads::RenderQuadLayer(float Alpha, const CRenderLayerParams &Params)
{
	CQuadLayerVisuals &Visuals = QmCheckedOptional(m_VisualQuad);
	if(Visuals.m_BufferContainerIndex == -1)
		return; // no visuals were created

	std::optional<std::span<const CQuad>> Quads;
	for(auto &QuadCluster : m_vQuadClusters)
	{
		if(!IsVisibleInClipRegion(QuadCluster.m_ClipRegion))
			continue;

		if(!QuadCluster.m_Grouped)
		{
			// 图层上传后共享的数据块可能已经释放，绘制时按需重新借用。
			if(!Quads)
				Quads.emplace(MapRenderItems::QuadData(*m_pMap, *m_pLayerQuads));
			if(Quads->empty())
				continue;

			bool AnyVisible = false;
			for(int QuadClusterId = 0; QuadClusterId < QuadCluster.m_NumQuads; ++QuadClusterId)
			{
				const CQuad *pQuad = &(*Quads)[QuadCluster.m_StartIndex + QuadClusterId];

				ColorRGBA Color = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
				if(pQuad->m_ColorEnv >= 0)
				{
					m_pEnvelopeManager->EnvelopeEval()->EnvelopeEval(pQuad->m_ColorEnvOffset, pQuad->m_ColorEnv, Color, 4);
				}
				Color.a *= Alpha;

				SQuadRenderInfo &QInfo = QuadCluster.m_vQuadRenderInfo[QuadClusterId];
				if(Color.a < 0.0f)
					Color.a = 0.0f;
				QInfo.m_Color = Color;
				if(Color.a > 0.0f)
				{
					AnyVisible = true;
					ColorRGBA Position = ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f);
					m_pEnvelopeManager->EnvelopeEval()->EnvelopeEval(pQuad->m_PosEnvOffset, pQuad->m_PosEnv, Position, 3);
					QInfo.m_Offsets.x = Position.r;
					QInfo.m_Offsets.y = Position.g;
					QInfo.m_Rotation = Position.b / 180.0f * pi;
				}
			}
			if(AnyVisible)
				Graphics()->RenderQuadLayer(Visuals.m_BufferContainerIndex, QuadCluster.m_vQuadRenderInfo.data(), QuadCluster.m_NumQuads, QuadCluster.m_StartIndex);
		}
		else
		{
			SQuadRenderInfo &QInfo = QuadCluster.m_vQuadRenderInfo[0];

			ColorRGBA Color = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
			if(QuadCluster.m_ColorEnv >= 0)
			{
				m_pEnvelopeManager->EnvelopeEval()->EnvelopeEval(QuadCluster.m_ColorEnvOffset, QuadCluster.m_ColorEnv, Color, 4);
			}

			Color.a *= Alpha;
			if(Color.a <= 0.0f)
				continue;
			QInfo.m_Color = Color;

			if(QuadCluster.m_PosEnv >= 0)
			{
				ColorRGBA Position = ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f);
				m_pEnvelopeManager->EnvelopeEval()->EnvelopeEval(QuadCluster.m_PosEnvOffset, QuadCluster.m_PosEnv, Position, 3);

				QInfo.m_Offsets.x = Position.r;
				QInfo.m_Offsets.y = Position.g;
				QInfo.m_Rotation = Position.b / 180.0f * pi;
			}
			Graphics()->RenderQuadLayer(Visuals.m_BufferContainerIndex, &QInfo, (size_t)QuadCluster.m_NumQuads, QuadCluster.m_StartIndex, true);
		}
	}

	if(Params.m_DebugRenderClusterClips)
	{
		for(auto &QuadCluster : m_vQuadClusters)
		{
			if(!IsVisibleInClipRegion(QuadCluster.m_ClipRegion) || !QuadCluster.m_ClipRegion.has_value())
				continue;

			char aDebugText[64];
			str_format(aDebugText, sizeof(aDebugText), "Group %d, quad layer %d, quad start %d, grouped %d", m_GroupId, m_LayerId, QuadCluster.m_StartIndex, QuadCluster.m_Grouped);
			RenderMap()->RenderDebugClip(QuadCluster.m_ClipRegion->m_X, QuadCluster.m_ClipRegion->m_Y, QuadCluster.m_ClipRegion->m_Width, QuadCluster.m_ClipRegion->m_Height, ColorRGBA(1.0f, 0.0f, 1.0f, 1.0f), Params.m_Zoom, aDebugText);
		}
	}
}

void CRenderLayerQuads::OnInit(IGraphics *pGraphics, ITextRender *pTextRender, CRenderMap *pRenderMap, std::shared_ptr<CEnvelopeManager> &pEnvelopeManager, IMap *pMap, IMapImages *pMapImages, bool TileAndQuadBuffering)
{
	CRenderLayer::OnInit(pGraphics, pTextRender, pRenderMap, pEnvelopeManager, pMap, pMapImages, TileAndQuadBuffering);
	m_pQuads = MapRenderItems::QuadData(*m_pMap, *m_pLayerQuads).data();
}

CMapLoadTask CRenderLayerQuads::Init()
{
	m_LayerClip.reset();
	if(m_pLayerQuads->m_Image >= 0 && m_pLayerQuads->m_Image < m_pMapImages->Num())
		m_TextureHandle = m_pMapImages->Get(m_pLayerQuads->m_Image);
	else
		m_TextureHandle.Invalidate();

	if(!Graphics()->IsQuadBufferingEnabled() || !m_TileAndQuadBuffering)
	{
		// create clip region for unbuffered backends
		CQuadCluster QuadCluster;
		QuadCluster.m_Grouped = false;
		QuadCluster.m_StartIndex = 0;
		QuadCluster.m_NumQuads = m_pLayerQuads->m_NumQuads;

		// unused, because cluster is not grouped
		QuadCluster.m_PosEnv = -1;
		QuadCluster.m_PosEnvOffset = 0;
		QuadCluster.m_ColorEnv = -1;
		QuadCluster.m_ColorEnvOffset = 0;

		co_await CalculateClipping(QuadCluster);
		co_return;
	}

	CQuadLayerVisuals v;
	v.OnInit(this);
	m_VisualQuad = v;
	CQuadLayerVisuals *pQLayerVisuals = &QmCheckedOptional(m_VisualQuad);
	CMapLoadSliceBudget SliceBudget;

	const bool Textured = GetTexture().IsValid();

	size_t UploadDataSize = 0;
	if(!CheckedDataSize(m_pLayerQuads->m_NumQuads, Textured ? sizeof(CTmpQuadTextured) : sizeof(CTmpQuad), UploadDataSize))
	{
		log_error("map/render", "Quad layer upload data size overflow.");
		co_return;
	}
	if(UploadDataSize == 0)
		co_return;
	// 分段直接填充提交缓冲，完成后由渲染后端接管，取消时由当前任务释放。
	std::unique_ptr<void, decltype(&free)> pUploadData(malloc(UploadDataSize), free);
	if(!pUploadData)
	{
		log_error("map/render", "Failed to allocate quad layer upload data.");
		co_return;
	}
	auto *pQuads = static_cast<CTmpQuad *>(pUploadData.get());
	auto *pQuadsTextured = static_cast<CTmpQuadTextured *>(pUploadData.get());

	auto SetQuadRenderInfo = [&](SQuadRenderInfo &QInfo, int QuadId, bool InitInfo) {
		CQuad *pQuad = &m_pQuads[QuadId];

		// init for envelopeless quad layers
		if(InitInfo)
		{
			QInfo.m_Color = ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f);
			QInfo.m_Offsets.x = 0;
			QInfo.m_Offsets.y = 0;
			QInfo.m_Rotation = 0;
		}

		for(int j = 0; j < 4; ++j)
		{
			int QuadIdX = j;
			if(j == 2)
				QuadIdX = 3;
			else if(j == 3)
				QuadIdX = 2;
			if(!Textured)
			{
				// ignore the conversion for the position coordinates
				pQuads[QuadId].m_aVertices[j].m_X = fx2f(pQuad->m_aPoints[QuadIdX].x);
				pQuads[QuadId].m_aVertices[j].m_Y = fx2f(pQuad->m_aPoints[QuadIdX].y);
				pQuads[QuadId].m_aVertices[j].m_CenterX = fx2f(pQuad->m_aPoints[4].x);
				pQuads[QuadId].m_aVertices[j].m_CenterY = fx2f(pQuad->m_aPoints[4].y);
				pQuads[QuadId].m_aVertices[j].m_R = (unsigned char)pQuad->m_aColors[QuadIdX].r;
				pQuads[QuadId].m_aVertices[j].m_G = (unsigned char)pQuad->m_aColors[QuadIdX].g;
				pQuads[QuadId].m_aVertices[j].m_B = (unsigned char)pQuad->m_aColors[QuadIdX].b;
				pQuads[QuadId].m_aVertices[j].m_A = (unsigned char)pQuad->m_aColors[QuadIdX].a;
			}
			else
			{
				// ignore the conversion for the position coordinates
				pQuadsTextured[QuadId].m_aVertices[j].m_X = fx2f(pQuad->m_aPoints[QuadIdX].x);
				pQuadsTextured[QuadId].m_aVertices[j].m_Y = fx2f(pQuad->m_aPoints[QuadIdX].y);
				pQuadsTextured[QuadId].m_aVertices[j].m_CenterX = fx2f(pQuad->m_aPoints[4].x);
				pQuadsTextured[QuadId].m_aVertices[j].m_CenterY = fx2f(pQuad->m_aPoints[4].y);
				pQuadsTextured[QuadId].m_aVertices[j].m_U = fx2f(pQuad->m_aTexcoords[QuadIdX].x);
				pQuadsTextured[QuadId].m_aVertices[j].m_V = fx2f(pQuad->m_aTexcoords[QuadIdX].y);
				pQuadsTextured[QuadId].m_aVertices[j].m_R = (unsigned char)pQuad->m_aColors[QuadIdX].r;
				pQuadsTextured[QuadId].m_aVertices[j].m_G = (unsigned char)pQuad->m_aColors[QuadIdX].g;
				pQuadsTextured[QuadId].m_aVertices[j].m_B = (unsigned char)pQuad->m_aColors[QuadIdX].b;
				pQuadsTextured[QuadId].m_aVertices[j].m_A = (unsigned char)pQuad->m_aColors[QuadIdX].a;
			}
		}
	};

	m_vQuadClusters.clear();

	// create quad clusters
	bool AllClustersBounded = true;
	int QuadStart = 0;
	while(QuadStart < m_pLayerQuads->m_NumQuads)
	{
		CQuadCluster QuadCluster;
		QuadCluster.m_StartIndex = QuadStart;
		QuadCluster.m_Grouped = true;
		QuadCluster.m_ColorEnv = m_pQuads[QuadStart].m_ColorEnv;
		QuadCluster.m_ColorEnvOffset = m_pQuads[QuadStart].m_ColorEnvOffset;
		QuadCluster.m_PosEnv = m_pQuads[QuadStart].m_PosEnv;
		QuadCluster.m_PosEnvOffset = m_pQuads[QuadStart].m_PosEnvOffset;

		int QuadOffset = 0;
		for(int QuadClusterId = 0; QuadClusterId < m_pLayerQuads->m_NumQuads - QuadStart; ++QuadClusterId)
		{
			if(QuadClusterId != 0 && QuadClusterId % 256 == 0 && SliceBudget.Expired())
				co_await std::suspend_always{};
			const CQuad *pQuad = &m_pQuads[QuadStart + QuadClusterId];
			bool IsGrouped = QuadCluster.m_Grouped && pQuad->m_ColorEnv == QuadCluster.m_ColorEnv && pQuad->m_ColorEnvOffset == QuadCluster.m_ColorEnvOffset && pQuad->m_PosEnv == QuadCluster.m_PosEnv && pQuad->m_PosEnvOffset == QuadCluster.m_PosEnvOffset;

			// we are reaching gpu batch limit, here we break and close the QuadCluster if it's ungrouped
			if(QuadClusterId >= (int)gs_GraphicsMaxQuadsRenderCount)
			{
				// expand a cluster, if it's grouped
				if(!IsGrouped)
					break;
			}
			QuadOffset++;
			QuadCluster.m_Grouped = IsGrouped;
		}
		QuadCluster.m_NumQuads = QuadOffset;

		// fill cluster info
		if(QuadCluster.m_Grouped)
		{
			// grouped quads only need one render info, because all their envs and env offsets are equal
			QuadCluster.m_vQuadRenderInfo.resize(1);
			for(int QuadClusterId = 0; QuadClusterId < QuadCluster.m_NumQuads; ++QuadClusterId)
			{
				if(QuadClusterId != 0 && QuadClusterId % 256 == 0 && SliceBudget.Expired())
					co_await std::suspend_always{};
				SetQuadRenderInfo(QuadCluster.m_vQuadRenderInfo[0], QuadCluster.m_StartIndex + QuadClusterId, QuadClusterId == 0);
			}
		}
		else
		{
			QuadCluster.m_vQuadRenderInfo.resize(QuadCluster.m_NumQuads);
			for(int QuadClusterId = 0; QuadClusterId < QuadCluster.m_NumQuads; ++QuadClusterId)
			{
				if(QuadClusterId != 0 && QuadClusterId % 256 == 0 && SliceBudget.Expired())
					co_await std::suspend_always{};
				SetQuadRenderInfo(QuadCluster.m_vQuadRenderInfo[QuadClusterId], QuadCluster.m_StartIndex + QuadClusterId, true);
			}
		}

		co_await CalculateClipping(QuadCluster);

		if(!QuadCluster.m_ClipRegion.has_value())
			AllClustersBounded = false;
		m_vQuadClusters.push_back(std::move(QuadCluster));
		QuadStart += QuadOffset;
	}
	if(!AllClustersBounded)
		m_LayerClip.reset();

	co_await std::suspend_always{};

	// gpu upload
	pQLayerVisuals->m_BufferObjectIndex = Graphics()->CreateBufferObject(UploadDataSize, pUploadData.release(), 0, true);
	// then create the buffer container
	SBufferContainerInfo ContainerInfo;
	ContainerInfo.m_Stride = (Textured ? (sizeof(CTmpQuadTextured) / 4) : (sizeof(CTmpQuad) / 4));
	ContainerInfo.m_VertBufferBindingIndex = pQLayerVisuals->m_BufferObjectIndex;
	ContainerInfo.m_vAttributes.emplace_back();
	SBufferContainerInfo::SAttribute *pAttr = &ContainerInfo.m_vAttributes.back();
	pAttr->m_DataTypeCount = 4;
	pAttr->m_Type = GRAPHICS_TYPE_FLOAT;
	pAttr->m_Normalized = false;
	pAttr->m_pOffset = nullptr;
	pAttr->m_FuncType = 0;
	ContainerInfo.m_vAttributes.emplace_back();
	pAttr = &ContainerInfo.m_vAttributes.back();
	pAttr->m_DataTypeCount = 4;
	pAttr->m_Type = GRAPHICS_TYPE_UNSIGNED_BYTE;
	pAttr->m_Normalized = true;
	pAttr->m_pOffset = (void *)(sizeof(float) * 4);
	pAttr->m_FuncType = 0;
	if(Textured)
	{
		ContainerInfo.m_vAttributes.emplace_back();
		pAttr = &ContainerInfo.m_vAttributes.back();
		pAttr->m_DataTypeCount = 2;
		pAttr->m_Type = GRAPHICS_TYPE_FLOAT;
		pAttr->m_Normalized = false;
		pAttr->m_pOffset = (void *)(sizeof(float) * 4 + sizeof(unsigned char) * 4);
		pAttr->m_FuncType = 0;
	}

	pQLayerVisuals->m_BufferContainerIndex = Graphics()->CreateBufferContainer(&ContainerInfo);
	// and finally inform the backend how many indices are required
	Graphics()->IndicesNumRequiredNotify(m_pLayerQuads->m_NumQuads * 6);
}

void CRenderLayerQuads::Unload()
{
	if(m_VisualQuad.has_value())
	{
		m_VisualQuad->Unload();
		m_VisualQuad = std::nullopt;
	}
}

void CRenderLayerQuads::CQuadLayerVisuals::Unload()
{
	DeleteGraphicsBufferPair(Graphics(), m_BufferContainerIndex, m_BufferObjectIndex);
}

CMapLoadTask CRenderLayerQuads::CalculateQuadClipping(const CQuadCluster &QuadCluster, float aQuadOffsetMin[2], float aQuadOffsetMax[2], bool &Available) const
{
	CMapLoadSliceBudget SliceBudget;
	// check if the grouped clipping is available for early exit
	if(QuadCluster.m_Grouped)
	{
		const CEnvelopeExtrema::CEnvelopeExtremaItem &Extrema = m_pEnvelopeManager->EnvelopeExtrema()->GetExtrema(QuadCluster.m_PosEnv);
		if(!Extrema.m_Available)
			co_return;
	}

	// calculate quad position offsets
	for(int Channel = 0; Channel < 2; ++Channel)
	{
		aQuadOffsetMin[Channel] = std::numeric_limits<float>::max(); // minimum of channel
		aQuadOffsetMax[Channel] = std::numeric_limits<float>::lowest(); // maximum of channel
	}

	for(int QuadId = QuadCluster.m_StartIndex; QuadId < QuadCluster.m_StartIndex + QuadCluster.m_NumQuads; ++QuadId)
	{
		if(QuadId != QuadCluster.m_StartIndex && (QuadId - QuadCluster.m_StartIndex) % 256 == 0 && SliceBudget.Expired())
			co_await std::suspend_always{};
		const CQuad *pQuad = &m_pQuads[QuadId];

		const CEnvelopeExtrema::CEnvelopeExtremaItem &Extrema = m_pEnvelopeManager->EnvelopeExtrema()->GetExtrema(pQuad->m_PosEnv);
		if(!Extrema.m_Available)
			co_return;

		// calculate clip region
		if(!Extrema.m_Rotating)
		{
			for(int QuadIdPoint = 0; QuadIdPoint < 4; ++QuadIdPoint)
			{
				for(int Channel = 0; Channel < 2; ++Channel)
				{
					float OffsetMinimum = fx2f(pQuad->m_aPoints[QuadIdPoint][Channel]);
					float OffsetMaximum = fx2f(pQuad->m_aPoints[QuadIdPoint][Channel]);

					// calculate env offsets for every ungrouped quad
					if(!QuadCluster.m_Grouped && pQuad->m_PosEnv >= 0)
					{
						OffsetMinimum += fx2f(Extrema.m_Minima[Channel]);
						OffsetMaximum += fx2f(Extrema.m_Maxima[Channel]);
					}
					aQuadOffsetMin[Channel] = std::min(aQuadOffsetMin[Channel], OffsetMinimum);
					aQuadOffsetMax[Channel] = std::max(aQuadOffsetMax[Channel], OffsetMaximum);
				}
			}
		}
		else
		{
			const CPoint &CenterFX = pQuad->m_aPoints[4];
			vec2 Center(fx2f(CenterFX.x), fx2f(CenterFX.y));
			float MaxDistance = 0;
			for(int QuadIdPoint = 0; QuadIdPoint < 4; ++QuadIdPoint)
			{
				const CPoint &QuadPointFX = pQuad->m_aPoints[QuadIdPoint];
				vec2 QuadPoint(fx2f(QuadPointFX.x), fx2f(QuadPointFX.y));
				float Distance = length(Center - QuadPoint);
				MaxDistance = std::max(Distance, MaxDistance);
			}

			for(int Channel = 0; Channel < 2; ++Channel)
			{
				float OffsetMinimum = Center[Channel] - MaxDistance;
				float OffsetMaximum = Center[Channel] + MaxDistance;
				if(!QuadCluster.m_Grouped && pQuad->m_PosEnv >= 0)
				{
					OffsetMinimum += fx2f(Extrema.m_Minima[Channel]);
					OffsetMaximum += fx2f(Extrema.m_Maxima[Channel]);
				}
				aQuadOffsetMin[Channel] = std::min(aQuadOffsetMin[Channel], OffsetMinimum);
				aQuadOffsetMax[Channel] = std::max(aQuadOffsetMax[Channel], OffsetMaximum);
			}
		}
	}

	// add env offsets for the quad group
	if(QuadCluster.m_Grouped && QuadCluster.m_PosEnv >= 0)
	{
		const CEnvelopeExtrema::CEnvelopeExtremaItem &Extrema = m_pEnvelopeManager->EnvelopeExtrema()->GetExtrema(QuadCluster.m_PosEnv);

		for(int Channel = 0; Channel < 2; ++Channel)
		{
			aQuadOffsetMin[Channel] += fx2f(Extrema.m_Minima[Channel]);
			aQuadOffsetMax[Channel] += fx2f(Extrema.m_Maxima[Channel]);
		}
	}
	Available = true;
}

CMapLoadTask CRenderLayerQuads::CalculateClipping(CQuadCluster &QuadCluster)
{
	float aQuadOffsetMin[2];
	float aQuadOffsetMax[2];

	bool CreateClip = false;
	co_await CalculateQuadClipping(QuadCluster, aQuadOffsetMin, aQuadOffsetMax, CreateClip);

	if(!CreateClip)
		co_return;

	QuadCluster.m_ClipRegion = std::make_optional<CClipRegion>();
	std::optional<CClipRegion> &ClipRegion = QuadCluster.m_ClipRegion;

	// X channel
	ClipRegion->m_X = aQuadOffsetMin[0];
	ClipRegion->m_Width = aQuadOffsetMax[0] - aQuadOffsetMin[0];

	// Y channel
	ClipRegion->m_Y = aQuadOffsetMin[1];
	ClipRegion->m_Height = aQuadOffsetMax[1] - aQuadOffsetMin[1];

	// update layer clip
	if(!m_LayerClip.has_value())
	{
		m_LayerClip = ClipRegion;
	}
	else
	{
		auto &LayerClip = QmCheckedOptional(m_LayerClip);
		float ClipRight = std::max(ClipRegion->m_X + ClipRegion->m_Width, LayerClip.m_X + LayerClip.m_Width);
		float ClipBottom = std::max(ClipRegion->m_Y + ClipRegion->m_Height, LayerClip.m_Y + LayerClip.m_Height);
		LayerClip.m_X = std::min(ClipRegion->m_X, LayerClip.m_X);
		LayerClip.m_Y = std::min(ClipRegion->m_Y, LayerClip.m_Y);
		LayerClip.m_Width = ClipRight - LayerClip.m_X;
		LayerClip.m_Height = ClipBottom - LayerClip.m_Y;
	}
}

void CRenderLayerQuads::Render(const CRenderLayerParams &Params)
{
	UseTexture(GetTexture());

	bool Force = Params.m_RenderType == ERenderType::RENDERTYPE_BACKGROUND_FORCE || Params.m_RenderType == ERenderType::RENDERTYPE_FULL_DESIGN;
	float Alpha = Force ? 1.f : (100 - Params.m_EntityOverlayVal) / 100.0f;
	if(!Graphics()->IsQuadBufferingEnabled() || !m_TileAndQuadBuffering)
	{
		const auto Quads = MapRenderItems::QuadData(*m_pMap, *m_pLayerQuads);
		if(!Quads.empty())
			RenderMap()->ForceRenderQuads(Quads.data(), m_pLayerQuads->m_NumQuads, m_pEnvelopeManager->EnvelopeEval(), Alpha);
	}
	else
	{
		RenderQuadLayer(Alpha, Params);
	}

	if(Params.m_DebugRenderQuadClips && m_LayerClip.has_value())
	{
		char aDebugText[64];
		str_format(aDebugText, sizeof(aDebugText), "Group %d, quad layer %d", m_GroupId, m_LayerId);
		const auto &LayerClip = QmCheckedOptional(m_LayerClip);
		RenderMap()->RenderDebugClip(LayerClip.m_X, LayerClip.m_Y, LayerClip.m_Width, LayerClip.m_Height, ColorRGBA(1.0f, 0.0f, 0.5f, 1.0f), Params.m_Zoom, aDebugText);
	}
}

bool CRenderLayerQuads::DoRender(const CRenderLayerParams &Params)
{
	// skip rendering anything but entities if we only want to render entities
	if(Params.m_EntityOverlayVal == 100 && Params.m_RenderType != ERenderType::RENDERTYPE_BACKGROUND_FORCE)
		return false;

	// skip rendering if detail layers if not wanted
	if(m_Flags & LAYERFLAG_DETAIL && !g_Config.m_GfxHighDetail && Params.m_RenderType != ERenderType::RENDERTYPE_FULL_DESIGN) // detail but no details
		return false;

	// this option only deactivates quads in the background
	if(Params.m_RenderType == ERenderType::RENDERTYPE_BACKGROUND || Params.m_RenderType == ERenderType::RENDERTYPE_BACKGROUND_FORCE)
	{
		if(!g_Config.m_ClShowQuads)
			return false;
	}

	return IsVisibleInClipRegion(m_LayerClip);
}

/****************
 * Entity Layer *
 ****************/
static bool IsFreezeAlphaTile(int Index)
{
	return CQmEntityOverlayBuildPlan::Classify(Index) == CQmEntityOverlayBuildPlan::FREEZE;
}

static bool IsUnfreezeAlphaTile(int Index)
{
	return CQmEntityOverlayBuildPlan::Classify(Index) == CQmEntityOverlayBuildPlan::UNFREEZE;
}

static bool IsDeepFreezeAlphaTile(int Index)
{
	return CQmEntityOverlayBuildPlan::Classify(Index) == CQmEntityOverlayBuildPlan::DEEP_FREEZE;
}

static bool IsDeepUnfreezeAlphaTile(int Index)
{
	return CQmEntityOverlayBuildPlan::Classify(Index) == CQmEntityOverlayBuildPlan::DEEP_UNFREEZE;
}

static bool IsStartAlphaTile(int Index)
{
	return CQmEntityOverlayBuildPlan::Classify(Index) == CQmEntityOverlayBuildPlan::START;
}

static bool IsFinishAlphaTile(int Index)
{
	return CQmEntityOverlayBuildPlan::Classify(Index) == CQmEntityOverlayBuildPlan::FINISH;
}

static bool IsSpecialEntityAlphaTile(int Index)
{
	return CQmEntityOverlayBuildPlan::Classify(Index) != CQmEntityOverlayBuildPlan::NUM_CATEGORIES;
}

static bool IsSpecialSwitchAlphaTile(int Index)
{
	const auto Category = CQmEntityOverlayBuildPlan::Classify(Index);
	return Category != CQmEntityOverlayBuildPlan::NUM_CATEGORIES && Category != CQmEntityOverlayBuildPlan::DEATH;
}

static int QmEntityProceduralFillAlpha(CQmEntityOverlayBuildPlan::ECategory Category)
{
	switch(Category)
	{
	case CQmEntityOverlayBuildPlan::DEATH: return g_Config.m_QmEntityOverlayDeathAlpha;
	case CQmEntityOverlayBuildPlan::FREEZE: return g_Config.m_QmEntityOverlayFreezeAlpha;
	case CQmEntityOverlayBuildPlan::UNFREEZE: return g_Config.m_QmEntityOverlayUnfreezeAlpha;
	case CQmEntityOverlayBuildPlan::DEEP_FREEZE: return g_Config.m_QmEntityOverlayDeepFreezeAlpha;
	case CQmEntityOverlayBuildPlan::DEEP_UNFREEZE: return g_Config.m_QmEntityOverlayDeepUnfreezeAlpha;
	case CQmEntityOverlayBuildPlan::START:
	case CQmEntityOverlayBuildPlan::FINISH: return 100;
	default: return 0;
	}
}

static int QmEntityGridType(int Tile)
{
	return Tile & 15;
}

static CQmEntityOverlayBuildPlan::ECategory QmEntityGridCategory(int Type)
{
	if(Type <= 0 || Type > CQmEntityOverlayBuildPlan::NUM_CATEGORIES)
		return CQmEntityOverlayBuildPlan::NUM_CATEGORIES;
	return static_cast<CQmEntityOverlayBuildPlan::ECategory>(Type - 1);
}

static bool QmEntityGridIsBlock(int Type)
{
	return QmEntityIsBlockCategory(QmEntityGridCategory(Type));
}

static unsigned QmEntityResolveRoundedCorners(unsigned Corners)
{
	return g_Config.m_QmEntityRoundedCorners != 0 ? Corners : 0u;
}

static bool QmEntityGridIsWallBlock(int Type)
{
	return QmEntityGridIsWallType(Type);
}

static ColorRGBA QmEntityApplyBrightness(ColorRGBA Color, float Brightness)
{
	Color.r = std::clamp(Color.r * Brightness, 0.0f, 1.0f);
	Color.g = std::clamp(Color.g * Brightness, 0.0f, 1.0f);
	Color.b = std::clamp(Color.b * Brightness, 0.0f, 1.0f);
	return Color;
}

static ColorRGBA QmEntityApplyMapColor(ColorRGBA Color, CQmEntityOverlayBuildPlan::ECategory Category, IMapImages *pMapImages)
{
	if(g_Config.m_QmEntityMapColor <= 0 || pMapImages == nullptr)
		return Color;
	const ColorRGBA MapColor = pMapImages->GetEntityDominantColor(Category);
	if(MapColor.a <= 0.0f)
		return Color;
	return QmMixEntityMapColor(Color, MapColor, g_Config.m_QmEntityMapColor);
}

static void QmEntityDrawQuad(IGraphics *pGraphics, const std::array<vec2, 4> &aPoints, const ColorRGBA &Color, const SQmEntityMaterial &Material)
{
	pGraphics->SetColor(Color);
	if(Material.m_Textured)
	{
		const vec2 UV0 = QmEntityMaterialUV(aPoints[0], Material);
		const vec2 UV1 = QmEntityMaterialUV(aPoints[1], Material);
		const vec2 UV2 = QmEntityMaterialUV(aPoints[2], Material);
		const vec2 UV3 = QmEntityMaterialUV(aPoints[3], Material);
		pGraphics->QuadsSetSubsetFree(UV0.x, UV0.y, UV1.x, UV1.y, UV2.x, UV2.y, UV3.x, UV3.y);
	}
	else
	{
		// 不显式重置时，后续无贴图 quad 会沿用上一格的材质 UV。
		pGraphics->QuadsSetSubset(0.0f, 0.0f, 1.0f, 1.0f);
	}
	const IGraphics::CFreeformItem Item(aPoints[0], aPoints[1], aPoints[2], aPoints[3]);
	pGraphics->QuadsDrawFreeform(&Item, 1);
}

static int QmEntityBuildCellPolygon(float X, float Y, unsigned RoundedCorners, std::array<vec2, 24> &aPoints)
{
	constexpr float Radius = 6.0f;
	constexpr float TileSize = 32.0f;
	int Count = 0;
	auto Add = [&](vec2 Point) {
		aPoints[Count++] = Point;
	};
	// 圆弧只用于区域外角；不圆角的角直接落到真实格角，避免把每格缩进半径。
	auto AddArc = [&](float CenterX, float CenterY, float CornerX, float CornerY, float StartDegrees, float EndDegrees, bool Rounded) {
		if(!Rounded)
		{
			Add(vec2(CornerX, CornerY));
			return;
		}
		constexpr int Segments = 3;
		for(int i = 0; i <= Segments; ++i)
		{
			const float Angle = (StartDegrees + (EndDegrees - StartDegrees) * i / (float)Segments) * 3.14159265358979323846f / 180.0f;
			Add(vec2(CenterX + std::cos(Angle) * Radius, CenterY + std::sin(Angle) * Radius));
		}
	};

	AddArc(X + Radius, Y + Radius, X, Y, 180.0f, 270.0f, (RoundedCorners & QM_ENTITY_CORNER_TOP_LEFT) != 0);
	AddArc(X + TileSize - Radius, Y + Radius, X + TileSize, Y, 270.0f, 360.0f, (RoundedCorners & QM_ENTITY_CORNER_TOP_RIGHT) != 0);
	AddArc(X + TileSize - Radius, Y + TileSize - Radius, X + TileSize, Y + TileSize, 0.0f, 90.0f, (RoundedCorners & QM_ENTITY_CORNER_BOTTOM_RIGHT) != 0);
	AddArc(X + Radius, Y + TileSize - Radius, X, Y + TileSize, 90.0f, 180.0f, (RoundedCorners & QM_ENTITY_CORNER_BOTTOM_LEFT) != 0);
	return Count;
}

struct SQmEntityFillet
{
	vec2 m_Corner;
	vec2 m_Center;
	float m_StartDegrees = 0.0f;
	float m_EndDegrees = 0.0f;
};

static SQmEntityFillet QmEntityFilletGeometry(float X, float Y, unsigned EmptyQuadrant)
{
	constexpr float Radius = 4.0f;
	SQmEntityFillet Fillet;
	Fillet.m_Corner = vec2(X, Y);
	switch(EmptyQuadrant)
	{
	case QM_ENTITY_CORNER_TOP_LEFT:
		Fillet.m_Center = vec2(X - Radius, Y - Radius);
		Fillet.m_StartDegrees = 0.0f;
		Fillet.m_EndDegrees = 90.0f;
		break;
	case QM_ENTITY_CORNER_TOP_RIGHT:
		Fillet.m_Center = vec2(X + Radius, Y - Radius);
		Fillet.m_StartDegrees = 90.0f;
		Fillet.m_EndDegrees = 180.0f;
		break;
	case QM_ENTITY_CORNER_BOTTOM_RIGHT:
		Fillet.m_Center = vec2(X + Radius, Y + Radius);
		Fillet.m_StartDegrees = 180.0f;
		Fillet.m_EndDegrees = 270.0f;
		break;
	default:
		Fillet.m_Center = vec2(X - Radius, Y + Radius);
		Fillet.m_StartDegrees = 270.0f;
		Fillet.m_EndDegrees = 360.0f;
		break;
	}
	return Fillet;
}

static void QmEntityDrawFilletFill(IGraphics *pGraphics, float X, float Y, unsigned EmptyQuadrant, const ColorRGBA &Color, const SQmEntityMaterial &Material)
{
	if(EmptyQuadrant == 0)
		return;
	constexpr int Segments = 3;
	constexpr float Radius = 4.0f;
	constexpr float Pi = 3.14159265358979323846f;
	const SQmEntityFillet Fillet = QmEntityFilletGeometry(X, Y, EmptyQuadrant);
	std::array<vec2, Segments + 1> aArc;
	for(int i = 0; i <= Segments; ++i)
	{
		const float Angle = (Fillet.m_StartDegrees + (Fillet.m_EndDegrees - Fillet.m_StartDegrees) * i / (float)Segments) * Pi / 180.0f;
		aArc[i] = vec2(Fillet.m_Center.x + std::cos(Angle) * Radius, Fillet.m_Center.y + std::sin(Angle) * Radius);
	}
	for(int i = 0; i < Segments; ++i)
	{
		const std::array<vec2, 4> Triangle = {Fillet.m_Corner, aArc[i], aArc[i + 1], aArc[i + 1]};
		QmEntityDrawQuad(pGraphics, Triangle, Color, Material);
	}
}

static void QmEntityDrawFilletOutline(IGraphics *pGraphics, float X, float Y, unsigned EmptyQuadrant, float Width, const ColorRGBA &Color)
{
	if(EmptyQuadrant == 0)
		return;
	constexpr int Segments = 3;
	constexpr float Radius = 4.0f;
	constexpr float Pi = 3.14159265358979323846f;
	const float W = std::clamp(Width, 1.0f, Radius);
	// 补料在圆弧外侧（凹角一侧），描边带也必须画在圆弧与区域之间。
	const float OuterRadius = Radius + W;
	const SQmEntityFillet Fillet = QmEntityFilletGeometry(X, Y, EmptyQuadrant);
	pGraphics->SetColor(Color);
	for(int i = 0; i < Segments; ++i)
	{
		const float A0 = (Fillet.m_StartDegrees + (Fillet.m_EndDegrees - Fillet.m_StartDegrees) * i / (float)Segments) * Pi / 180.0f;
		const float A1 = (Fillet.m_StartDegrees + (Fillet.m_EndDegrees - Fillet.m_StartDegrees) * (i + 1) / (float)Segments) * Pi / 180.0f;
		const vec2 Outer0(Fillet.m_Center.x + std::cos(A0) * OuterRadius, Fillet.m_Center.y + std::sin(A0) * OuterRadius);
		const vec2 Outer1(Fillet.m_Center.x + std::cos(A1) * OuterRadius, Fillet.m_Center.y + std::sin(A1) * OuterRadius);
		const vec2 Inner0(Fillet.m_Center.x + std::cos(A0) * Radius, Fillet.m_Center.y + std::sin(A0) * Radius);
		const vec2 Inner1(Fillet.m_Center.x + std::cos(A1) * Radius, Fillet.m_Center.y + std::sin(A1) * Radius);
		const IGraphics::CFreeformItem Item(Outer0, Outer1, Inner1, Inner0);
		pGraphics->QuadsDrawFreeform(&Item, 1);
	}
}

static void QmEntityDrawCellFill(IGraphics *pGraphics, float X, float Y, unsigned RoundedCorners, const ColorRGBA &Color, const SQmEntityMaterial &Material)
{
	// 直段内部没有圆角，退化为单格 quad，避免每格都拆成三角扇。
	if(RoundedCorners == 0)
	{
		const std::array<vec2, 4> Quad = {vec2(X, Y), vec2(X + 32.0f, Y), vec2(X + 32.0f, Y + 32.0f), vec2(X, Y + 32.0f)};
		QmEntityDrawQuad(pGraphics, Quad, Color, Material);
		return;
	}
	std::array<vec2, 24> aPoints;
	const int Count = QmEntityBuildCellPolygon(X, Y, RoundedCorners, aPoints);
	if(Count < 3)
		return;
	const vec2 Center(X + 16.0f, Y + 16.0f);
	for(int i = 0; i < Count; ++i)
	{
		// 三角形模式下第四点重复第三点，后端只保留一个三角形。
		const std::array<vec2, 4> Triangle = {Center, aPoints[i], aPoints[(i + 1) % Count], aPoints[(i + 1) % Count]};
		QmEntityDrawQuad(pGraphics, Triangle, Color, Material);
	}
}

static void QmEntityDrawCellOutline(IGraphics *pGraphics, float X, float Y, bool Top, bool Right, bool Bottom, bool Left, unsigned InBoundsNeighbors, unsigned RoundedCorners, unsigned ConcaveCorners, float Width, float DashLength, float GapLength, const ColorRGBA &Color)
{
	constexpr float Radius = 6.0f;
	constexpr float FilletRadius = 4.0f;
	constexpr float TileSize = 32.0f;
	constexpr float EndInset = 2.0f;
	const float W = std::clamp(Width, 1.0f, 16.0f);
	auto Quad = [&](vec2 P0, vec2 P1, vec2 P2, vec2 P3) {
		const IGraphics::CFreeformItem Item(P0, P1, P2, P3);
		pGraphics->SetColor(Color);
		pGraphics->QuadsDrawFreeform(&Item, 1);
	};
	const bool TopLeft = (RoundedCorners & QM_ENTITY_CORNER_TOP_LEFT) != 0;
	const bool TopRight = (RoundedCorners & QM_ENTITY_CORNER_TOP_RIGHT) != 0;
	const bool BottomRight = (RoundedCorners & QM_ENTITY_CORNER_BOTTOM_RIGHT) != 0;
	const bool BottomLeft = (RoundedCorners & QM_ENTITY_CORNER_BOTTOM_LEFT) != 0;
	const bool ConcaveTopLeft = (ConcaveCorners & QM_ENTITY_CORNER_TOP_LEFT) != 0;
	const bool ConcaveTopRight = (ConcaveCorners & QM_ENTITY_CORNER_TOP_RIGHT) != 0;
	const bool ConcaveBottomRight = (ConcaveCorners & QM_ENTITY_CORNER_BOTTOM_RIGHT) != 0;
	const bool ConcaveBottomLeft = (ConcaveCorners & QM_ENTITY_CORNER_BOTTOM_LEFT) != 0;
	// 1 格宽死胡同：端头整条边向内收 2px，侧边停在端头带内侧，避免拐角叠色。
	const int CardinalCount = ((InBoundsNeighbors & QM_ENTITY_NEIGHBOR_LEFT) != 0) +
				  ((InBoundsNeighbors & QM_ENTITY_NEIGHBOR_RIGHT) != 0) +
				  ((InBoundsNeighbors & QM_ENTITY_NEIGHBOR_TOP) != 0) +
				  ((InBoundsNeighbors & QM_ENTITY_NEIGHBOR_BOTTOM) != 0);
	const bool HasEnd = CardinalCount == 1;
	const bool EndAtLeft = HasEnd && (InBoundsNeighbors & QM_ENTITY_NEIGHBOR_RIGHT) != 0;
	const bool EndAtRight = HasEnd && (InBoundsNeighbors & QM_ENTITY_NEIGHBOR_LEFT) != 0;
	const bool EndAtTop = HasEnd && (InBoundsNeighbors & QM_ENTITY_NEIGHBOR_BOTTOM) != 0;
	const bool EndAtBottom = HasEnd && (InBoundsNeighbors & QM_ENTITY_NEIGHBOR_TOP) != 0;
	// 解冻用虚线框，和冻结的实线框在灰度下也能区分；圆角仍保持实线过渡。
	auto DashedSpan = [&](float Start, float End, auto &&Emit) {
		if(End <= Start)
			return;
		if(DashLength <= 0.0f || GapLength < 0.0f)
		{
			Emit(Start, End);
			return;
		}
		for(float Position = Start; Position < End; Position += DashLength + GapLength)
			Emit(Position, std::min(Position + DashLength, End));
	};

	if(Top)
	{
		float X0 = X + (TopLeft ? Radius : 0.0f) + (ConcaveTopLeft ? FilletRadius : 0.0f);
		float X1 = X + TileSize - (TopRight ? Radius : 0.0f) - (ConcaveTopRight ? FilletRadius : 0.0f);
		if(EndAtLeft)
			X0 = X + EndInset + W;
		if(EndAtRight)
			X1 = X + TileSize - EndInset - W;
		DashedSpan(X0, X1, [&](float A0, float A1) {
			Quad(vec2(A0, Y), vec2(A1, Y), vec2(A1, Y + W), vec2(A0, Y + W));
		});
	}
	if(Right)
	{
		float Y0 = Y + (TopRight ? Radius : 0.0f) + (ConcaveTopRight ? FilletRadius : 0.0f);
		float Y1 = Y + TileSize - (BottomRight ? Radius : 0.0f) - (ConcaveBottomRight ? FilletRadius : 0.0f);
		const float X1 = EndAtRight ? X + TileSize - EndInset : X + TileSize;
		if(EndAtTop)
			Y0 = Y + EndInset + W;
		if(EndAtBottom)
			Y1 = Y + TileSize - EndInset - W;
		DashedSpan(Y0, Y1, [&](float A0, float A1) {
			Quad(vec2(X1 - W, A0), vec2(X1, A0), vec2(X1, A1), vec2(X1 - W, A1));
		});
	}
	if(Bottom)
	{
		float X0 = X + (BottomLeft ? Radius : 0.0f) + (ConcaveBottomLeft ? FilletRadius : 0.0f);
		float X1 = X + TileSize - (BottomRight ? Radius : 0.0f) - (ConcaveBottomRight ? FilletRadius : 0.0f);
		const float Y1 = EndAtBottom ? Y + TileSize - EndInset : Y + TileSize;
		if(EndAtLeft)
			X0 = X + EndInset + W;
		if(EndAtRight)
			X1 = X + TileSize - EndInset - W;
		DashedSpan(X0, X1, [&](float A0, float A1) {
			Quad(vec2(A0, Y1 - W), vec2(A1, Y1 - W), vec2(A1, Y1), vec2(A0, Y1));
		});
	}
	if(Left)
	{
		float Y0 = Y + (TopLeft ? Radius : 0.0f) + (ConcaveTopLeft ? FilletRadius : 0.0f);
		float Y1 = Y + TileSize - (BottomLeft ? Radius : 0.0f) - (ConcaveBottomLeft ? FilletRadius : 0.0f);
		const float X0 = EndAtLeft ? X + EndInset : X;
		if(EndAtTop)
			Y0 = Y + EndInset + W;
		if(EndAtBottom)
			Y1 = Y + TileSize - EndInset - W;
		DashedSpan(Y0, Y1, [&](float A0, float A1) {
			Quad(vec2(X0, A0), vec2(X0 + W, A0), vec2(X0 + W, A1), vec2(X0, A1));
		});
	}

	auto Arc = [&](bool Rounded, float CenterX, float CenterY, float StartDegrees, float EndDegrees) {
		if(!Rounded)
			return;
		constexpr int Segments = 3;
		const float InnerRadius = std::max(0.0f, Radius - W);
		for(int i = 0; i < Segments; ++i)
		{
			const float A0 = (StartDegrees + (EndDegrees - StartDegrees) * i / (float)Segments) * 3.14159265358979323846f / 180.0f;
			const float A1 = (StartDegrees + (EndDegrees - StartDegrees) * (i + 1) / (float)Segments) * 3.14159265358979323846f / 180.0f;
			const vec2 Outer0(CenterX + std::cos(A0) * Radius, CenterY + std::sin(A0) * Radius);
			const vec2 Outer1(CenterX + std::cos(A1) * Radius, CenterY + std::sin(A1) * Radius);
			const vec2 Inner0(CenterX + std::cos(A0) * InnerRadius, CenterY + std::sin(A0) * InnerRadius);
			const vec2 Inner1(CenterX + std::cos(A1) * InnerRadius, CenterY + std::sin(A1) * InnerRadius);
			Quad(Outer0, Outer1, Inner1, Inner0);
		}
	};
	Arc(TopLeft, X + Radius, Y + Radius, 180.0f, 270.0f);
	Arc(TopRight, X + TileSize - Radius, Y + Radius, 270.0f, 360.0f);
	Arc(BottomRight, X + TileSize - Radius, Y + TileSize - Radius, 0.0f, 90.0f);
	Arc(BottomLeft, X + Radius, Y + TileSize - Radius, 90.0f, 180.0f);
}

static void QmEntityDrawStart(IGraphics *pGraphics, float X, float Y, unsigned char Flags, const ColorRGBA &Color, const SQmEntityMaterial &Material, const SQmEntityMotion &Motion, bool Animate)
{
	constexpr float TileSize = 32.0f;
	constexpr float BandWidth = 12.8f;
	constexpr int BandSlices = 9;
	const bool Horizontal = (Flags & TILEFLAG_ROTATE) != 0;
	// 起点是一条带羽化边缘的窄光带，而不是五根离散竖条；分片越多，
	// 在 1x/2x zoom 下越不会重新读成“条纹”。
	for(int i = 0; i < BandSlices; ++i)
	{
		const float T0 = -1.0f + 2.0f * i / (float)BandSlices;
		const float T1 = -1.0f + 2.0f * (i + 1) / (float)BandSlices;
		const float Mid = (T0 + T1) * 0.5f;
		const float Alpha = std::clamp(1.0f - Mid * Mid, 0.0f, 1.0f);
		ColorRGBA BandColor = Color;
		BandColor.a *= Alpha;
		if(Horizontal)
			QmEntityDrawQuad(pGraphics, {vec2(X, Y + 16.0f + T0 * BandWidth * 0.5f), vec2(X + TileSize, Y + 16.0f + T0 * BandWidth * 0.5f), vec2(X + TileSize, Y + 16.0f + T1 * BandWidth * 0.5f), vec2(X, Y + 16.0f + T1 * BandWidth * 0.5f)}, BandColor, Material);
		else
			QmEntityDrawQuad(pGraphics, {vec2(X + 16.0f + T0 * BandWidth * 0.5f, Y), vec2(X + 16.0f + T1 * BandWidth * 0.5f, Y), vec2(X + 16.0f + T1 * BandWidth * 0.5f, Y + TileSize), vec2(X + 16.0f + T0 * BandWidth * 0.5f, Y + TileSize)}, BandColor, Material);
	}
	ColorRGBA CoreColor = Color;
	CoreColor.r = std::clamp(CoreColor.r * 1.18f, 0.0f, 1.0f);
	CoreColor.g = std::clamp(CoreColor.g * 1.18f, 0.0f, 1.0f);
	CoreColor.b = std::clamp(CoreColor.b * 1.18f, 0.0f, 1.0f);
	CoreColor.a = std::min(1.0f, Color.a * 1.45f);
	if(Horizontal)
		QmEntityDrawQuad(pGraphics, {vec2(X, Y + 15.0f), vec2(X + TileSize, Y + 15.0f), vec2(X + TileSize, Y + 17.0f), vec2(X, Y + 17.0f)}, CoreColor, Material);
	else
		QmEntityDrawQuad(pGraphics, {vec2(X + 15.0f, Y), vec2(X + 17.0f, Y), vec2(X + 17.0f, Y + TileSize), vec2(X + 15.0f, Y + TileSize)}, CoreColor, Material);

	if(!Animate)
		return;
	float Sweep = Motion.m_Sweep;
	if((Horizontal && (Flags & TILEFLAG_XFLIP)) || (!Horizontal && (Flags & TILEFLAG_YFLIP)))
		Sweep = 1.0f - Sweep;
	Sweep = std::clamp(Sweep, 0.0f, 1.0f);
	ColorRGBA ScanColor = Color;
	ScanColor.a *= 0.35f;
	if(Horizontal)
	{
		const float ScanX = X + Sweep * (TileSize - 3.0f);
		QmEntityDrawQuad(pGraphics, {vec2(ScanX, Y + 9.6f), vec2(ScanX + 3.0f, Y + 9.6f), vec2(ScanX + 3.0f, Y + 22.4f), vec2(ScanX, Y + 22.4f)}, ScanColor, Material);
	}
	else
	{
		const float ScanY = Y + Sweep * (TileSize - 3.0f);
		QmEntityDrawQuad(pGraphics, {vec2(X + 9.6f, ScanY), vec2(X + 22.4f, ScanY), vec2(X + 22.4f, ScanY + 3.0f), vec2(X + 9.6f, ScanY + 3.0f)}, ScanColor, Material);
	}
}

static void QmEntityDrawFinish(IGraphics *pGraphics, float X, float Y, unsigned char Flags, const ColorRGBA &Color, const SQmEntityMaterial &Material, const SQmEntityMotion &Motion, bool Animate)
{
	constexpr float TileSize = 32.0f;
	constexpr int CurtainSlices = 9;
	const bool Horizontal = (Flags & TILEFLAG_ROTATE) != 0;
	// 终点是整格光幕：中心亮、两侧/上下渐暗，和起点的窄光带在形态上分开。
	for(int i = 0; i < CurtainSlices; ++i)
	{
		const float T0 = -1.0f + 2.0f * i / (float)CurtainSlices;
		const float T1 = -1.0f + 2.0f * (i + 1) / (float)CurtainSlices;
		const float Mid = (T0 + T1) * 0.5f;
		const float Alpha = 0.35f + 0.65f * std::clamp(1.0f - std::pow(std::abs(Mid), 1.6f), 0.0f, 1.0f);
		ColorRGBA SliceColor = Color;
		SliceColor.a *= Alpha;
		if(Horizontal)
			QmEntityDrawQuad(pGraphics, {vec2(X, Y + 16.0f + T0 * 16.0f), vec2(X + TileSize, Y + 16.0f + T0 * 16.0f), vec2(X + TileSize, Y + 16.0f + T1 * 16.0f), vec2(X, Y + 16.0f + T1 * 16.0f)}, SliceColor, Material);
		else
			QmEntityDrawQuad(pGraphics, {vec2(X + 16.0f + T0 * 16.0f, Y), vec2(X + 16.0f + T1 * 16.0f, Y), vec2(X + 16.0f + T1 * 16.0f, Y + TileSize), vec2(X + 16.0f + T0 * 16.0f, Y + TileSize)}, SliceColor, Material);
	}

	if(!Animate)
		return;
	float Sweep = Motion.m_Sweep;
	if((Horizontal && (Flags & TILEFLAG_XFLIP)) || (!Horizontal && (Flags & TILEFLAG_YFLIP)))
		Sweep = 1.0f - Sweep;
	Sweep = std::clamp(Sweep, 0.0f, 1.0f);
	ColorRGBA ScanColor = Color;
	ScanColor.a *= 0.22f;
	if(Horizontal)
	{
		const float ScanX = X + Sweep * (TileSize - 5.0f);
		QmEntityDrawQuad(pGraphics, {vec2(ScanX, Y), vec2(ScanX + 5.0f, Y), vec2(ScanX + 5.0f, Y + TileSize), vec2(ScanX, Y + TileSize)}, ScanColor, Material);
	}
	else
	{
		const float ScanY = Y + Sweep * (TileSize - 5.0f);
		QmEntityDrawQuad(pGraphics, {vec2(X, ScanY), vec2(X + TileSize, ScanY), vec2(X + TileSize, ScanY + 5.0f), vec2(X, ScanY + 5.0f)}, ScanColor, Material);
	}
}

struct SQmEntityOutlineStyle
{
	bool m_Enabled;
	float m_Width;
	ColorRGBA m_Color;
};

static SQmEntityOutlineStyle QmEntityOutlineStyle(const CRenderLayerParams &Params, CQmEntityOverlayBuildPlan::ECategory Category)
{
	int Enabled = 0;
	int Width = 0;
	unsigned ColorValue = 0;
	switch(Category)
	{
	case CQmEntityOverlayBuildPlan::DEATH:
		Enabled = g_Config.m_QmOutlineKill;
		Width = g_Config.m_QmOutlineWidthKill;
		ColorValue = g_Config.m_QmOutlineColorKill;
		break;
	case CQmEntityOverlayBuildPlan::FREEZE:
		Enabled = g_Config.m_QmOutlineFreeze;
		Width = g_Config.m_QmOutlineWidthFreeze;
		ColorValue = g_Config.m_QmOutlineColorFreeze;
		break;
	case CQmEntityOverlayBuildPlan::UNFREEZE:
		Enabled = g_Config.m_QmOutlineUnfreeze;
		Width = g_Config.m_QmOutlineWidthUnfreeze;
		ColorValue = g_Config.m_QmOutlineColorUnfreeze;
		break;
	case CQmEntityOverlayBuildPlan::DEEP_FREEZE:
		Enabled = g_Config.m_QmOutlineDeepFreeze;
		Width = g_Config.m_QmOutlineWidthDeepFreeze;
		ColorValue = g_Config.m_QmOutlineColorDeepFreeze;
		break;
	case CQmEntityOverlayBuildPlan::DEEP_UNFREEZE:
		Enabled = g_Config.m_QmOutlineDeepUnfreeze;
		Width = g_Config.m_QmOutlineWidthDeepUnfreeze;
		ColorValue = g_Config.m_QmOutlineColorDeepUnfreeze;
		break;
	default:
		return {false, 0.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f)};
	}
	ColorRGBA Color = color_cast<ColorRGBA>(ColorHSLA(ColorValue));
	Color.a = std::clamp(g_Config.m_QmOutlineAlpha / 100.0f, 0.0f, 1.0f) * std::clamp(Params.m_EntityOverlayVal / 100.0f, 0.0f, 1.0f);
	return {Enabled != 0, (float)Width, Color};
}

static bool FilterBaseEntityAlphaTile(unsigned char Index, void *pUser)
{
	(void)pUser;
	return !IsSpecialEntityAlphaTile(Index);
}

// 程序化墙体接管贴图时，基础层不再提交 Solid / Nohook，避免圆角处漏出原贴图。
static bool FilterBaseEntityAlphaTileNoWalls(unsigned char Index, void *pUser)
{
	(void)pUser;
	if(Index == TILE_SOLID || Index == TILE_NOHOOK)
		return false;
	return !IsSpecialEntityAlphaTile(Index);
}

static bool FilterDeathAlphaTile(unsigned char Index, void *pUser)
{
	(void)pUser;
	return Index == TILE_DEATH;
}

static bool FilterFreezeAlphaTile(unsigned char Index, void *pUser)
{
	(void)pUser;
	return IsFreezeAlphaTile(Index);
}

static bool FilterUnfreezeAlphaTile(unsigned char Index, void *pUser)
{
	(void)pUser;
	return IsUnfreezeAlphaTile(Index);
}

static bool FilterDeepFreezeAlphaTile(unsigned char Index, void *pUser)
{
	(void)pUser;
	return IsDeepFreezeAlphaTile(Index);
}

static bool FilterDeepUnfreezeAlphaTile(unsigned char Index, void *pUser)
{
	(void)pUser;
	return IsDeepUnfreezeAlphaTile(Index);
}

static bool FilterStartAlphaTile(unsigned char Index, void *pUser)
{
	(void)pUser;
	return IsStartAlphaTile(Index);
}

static bool FilterFinishAlphaTile(unsigned char Index, void *pUser)
{
	(void)pUser;
	return IsFinishAlphaTile(Index);
}

static bool IsTeleCheckpointAlphaTile(int Index)
{
	return IsTeleTileCheckpoint(Index);
}

static bool FilterBaseTeleAlphaTile(unsigned char Index, void *pUser)
{
	(void)pUser;
	return !IsTeleCheckpointAlphaTile(Index);
}

static bool FilterCheckpointTeleAlphaTile(unsigned char Index, void *pUser)
{
	(void)pUser;
	return IsTeleCheckpointAlphaTile(Index);
}

static bool FilterBaseSwitchAlphaTile(unsigned char Index, void *pUser)
{
	(void)pUser;
	return !IsSpecialSwitchAlphaTile(Index);
}

// BASE
CRenderLayerEntityBase::CRenderLayerEntityBase(int GroupId, int LayerId, int Flags, CMapItemLayerTilemap *pLayerTilemap) :
	CRenderLayerTile(GroupId, LayerId, Flags, pLayerTilemap) {}

bool CRenderLayerEntityBase::DoRender(const CRenderLayerParams &Params)
{
	// skip rendering if we render background force or full design
	if(Params.m_RenderType == ERenderType::RENDERTYPE_BACKGROUND_FORCE || Params.m_RenderType == ERenderType::RENDERTYPE_FULL_DESIGN)
		return false;

	// skip rendering of entities if don't want them
	if(!Params.m_EntityOverlayVal)
		return false;

	return true;
}

IGraphics::CTextureHandle CRenderLayerEntityBase::GetTexture() const
{
	return m_pMapImages->GetEntities(MAP_IMAGE_ENTITY_LAYER_TYPE_ALL_EXCEPT_SWITCH);
}

void CRenderLayerEntityBase::BuildProceduralGrid()
{
	m_ProceduralGridBuilt = true;
	m_vProceduralGrid.clear();
	m_ProceduralGridSize = {0, 0};
	m_HasWallTiles = false;
	if(m_pTiles == nullptr || m_pLayerTilemap == nullptr || m_pLayerTilemap->m_Width <= 0 || m_pLayerTilemap->m_Height <= 0)
		return;

	const size_t Width = (size_t)m_pLayerTilemap->m_Width;
	const size_t Height = (size_t)m_pLayerTilemap->m_Height;
	constexpr size_t MaxTiles = 4096 * 4096;
	if(Width > std::numeric_limits<size_t>::max() / Height)
		return;
	const size_t NumTiles = Width * Height;
	if(NumTiles > MaxTiles)
		return;

	try
	{
		m_vProceduralGrid.assign(NumTiles, 0);
	}
	catch(const std::bad_alloc &)
	{
		return;
	}
	for(size_t i = 0; i < NumTiles; ++i)
	{
		const int Index = m_pTiles[i].m_Index;
		if(Index == TILE_SOLID)
		{
			m_vProceduralGrid[i] = QM_ENTITY_GRID_WALL_SOLID;
			m_HasWallTiles = true;
			continue;
		}
		if(Index == TILE_NOHOOK)
		{
			m_vProceduralGrid[i] = QM_ENTITY_GRID_WALL_NOHOOK;
			m_HasWallTiles = true;
			continue;
		}
		const auto Category = CQmEntityOverlayBuildPlan::Classify(Index);
		if(Category != CQmEntityOverlayBuildPlan::NUM_CATEGORIES)
			m_vProceduralGrid[i] = (int)Category + 1;
	}
	m_ProceduralGridSize = {m_pLayerTilemap->m_Width, m_pLayerTilemap->m_Height};
}

void CRenderLayerEntityBase::EnsureProceduralTexture()
{
	if(Graphics()->IsTextureHandleAllocated(m_ProceduralTexture))
		return;
	// 纹理创建失败时保留纯色填充，不在逐帧路径反复分配。
	if(m_ProceduralTextureAttempted)
		return;
	m_ProceduralTextureAttempted = true;

	// 低对比、低频的可平铺值噪声。旧材质由两条高频正弦叠加，单格只覆盖
	// 不到一个周期，32px 一格看起来就是斜向三角；这里把基频降到 4/8/16 格，
	// 并把亮度压到 200–255，让填充读成“一块带细微颗粒的底色”。
	auto HashLattice = [](int X, int Y, unsigned Seed) {
		uint32_t H = (uint32_t)X * 374761393u + (uint32_t)Y * 668265263u + Seed * 1442695041u;
		H = (H ^ (H >> 13)) * 1274126177u;
		H ^= H >> 16;
		return (H & 0xFFFFFFu) / 16777215.0f;
	};
	auto ValueNoise = [&](float U, float V, int Cells, unsigned Seed) {
		const float X = U * Cells;
		const float Y = V * Cells;
		const int X0 = (int)std::floor(X);
		const int Y0 = (int)std::floor(Y);
		const float FX = X - X0;
		const float FY = Y - Y0;
		const float SX = FX * FX * (3.0f - 2.0f * FX);
		const float SY = FY * FY * (3.0f - 2.0f * FY);
		auto Wrap = [Cells](int Value) {
			Value %= Cells;
			return Value < 0 ? Value + Cells : Value;
		};
		const int XA = Wrap(X0);
		const int XB = Wrap(X0 + 1);
		const int YA = Wrap(Y0);
		const int YB = Wrap(Y0 + 1);
		const float A = HashLattice(XA, YA, Seed);
		const float B = HashLattice(XB, YA, Seed);
		const float C = HashLattice(XA, YB, Seed);
		const float D = HashLattice(XB, YB, Seed);
		return (A + (B - A) * SX) * (1.0f - SY) + (C + (D - C) * SX) * SY;
	};

	constexpr int TextureSize = 128;
	std::array<uint8_t, TextureSize * TextureSize * 4> aPixels{};
	for(int y = 0; y < TextureSize; ++y)
	{
		for(int x = 0; x < TextureSize; ++x)
		{
			const float U = x / (float)TextureSize;
			const float V = y / (float)TextureSize;
			const float Noise = 0.55f * ValueNoise(U, V, 4, 11u) +
					    0.30f * ValueNoise(U, V, 8, 37u) +
					    0.15f * ValueNoise(U, V, 16, 73u);
			const uint8_t Value = (uint8_t)std::clamp(200.0f + Noise * 55.0f, 0.0f, 255.0f);
			const size_t Index = ((size_t)y * TextureSize + x) * 4;
			aPixels[Index + 0] = Value;
			aPixels[Index + 1] = Value;
			aPixels[Index + 2] = Value;
			aPixels[Index + 3] = 255;
		}
	}
	CImageInfo Image;
	Image.m_Width = TextureSize;
	Image.m_Height = TextureSize;
	Image.m_Format = CImageInfo::FORMAT_RGBA;
	Image.m_pData = aPixels.data();
	m_ProceduralTexture = Graphics()->LoadTextureRaw(Image, IGraphics::TEXLOAD_NO_MIPMAPS, "qm-entity-material");
}

void CRenderLayerEntityBase::UnloadProceduralTexture()
{
	if(m_ProceduralTexture.IsValid())
		Graphics()->UnloadTexture(&m_ProceduralTexture);
	m_ProceduralTexture.Invalidate();
	m_ProceduralTextureAttempted = false;
	m_ProceduralGridBuilt = false;
	m_vProceduralGrid.clear();
	m_ProceduralGridSize = {0, 0};
}

void CRenderLayerEntityBase::RenderProceduralEntities(const CRenderLayerParams &Params)
{
	// 地图加载时样式为 0 不预构建；切到程序化样式后由首帧补齐类型网格。
	if(!m_ProceduralGridBuilt)
		BuildProceduralGrid();
	if(m_vProceduralGrid.empty() || m_pTiles == nullptr || m_ProceduralGridSize.x <= 0 || m_ProceduralGridSize.y <= 0 || Params.m_EntityOverlayVal <= 0)
		return;
	if(g_Config.m_QmEntityRenderStyle == 1 && Graphics()->HasProceduralEntityBatch())
	{
		RenderProceduralEntitiesGpu(Params);
		return;
	}

	const int Style = 1;
	const bool Textured = Style == 1;
	if(Textured)
		EnsureProceduralTexture();

	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const auto Range = MapRenderScreen::TileRange(ScreenX0, ScreenY0, ScreenX1, ScreenY1, 32.0f, MapRenderScreen::ETileRangeMode::IMMEDIATE);
	if(!Range)
		return;

	const int StartX = std::max(Range->m_X0, 0);
	const int StartY = std::max(Range->m_Y0, 0);
	const int EndX = std::min(Range->m_X1, m_ProceduralGridSize.x);
	const int EndY = std::min(Range->m_Y1, m_ProceduralGridSize.y);
	if(StartX >= EndX || StartY >= EndY)
		return;

	const int Width = m_ProceduralGridSize.x;
	const int Height = m_ProceduralGridSize.y;
	auto GetType = [&](int X, int Y) {
		X = std::clamp(X, 0, Width - 1);
		Y = std::clamp(Y, 0, Height - 1);
		return QmEntityGridType(m_vProceduralGrid[(size_t)Y * Width + X]);
	};
	auto GetBlock = [&](int X, int Y) {
		return QmEntityGridIsBlock(GetType(X, Y)) ? 1 : 0;
	};
	auto GetCategory = [&](int X, int Y) {
		return QmEntityGridCategory(GetType(X, Y));
	};
	auto CardinalBlockMask = [&](int X, int Y) {
		unsigned Mask = 0;
		if(GetBlock(X - 1, Y))
			Mask |= QM_ENTITY_NEIGHBOR_LEFT;
		if(GetBlock(X + 1, Y))
			Mask |= QM_ENTITY_NEIGHBOR_RIGHT;
		if(GetBlock(X, Y - 1))
			Mask |= QM_ENTITY_NEIGHBOR_TOP;
		if(GetBlock(X, Y + 1))
			Mask |= QM_ENTITY_NEIGHBOR_BOTTOM;
		return Mask;
	};
	// 端头判断只认地图内的实体邻居，避免地图边缘被夹取成"有邻居"。
	auto InBoundsNeighborMask = [&](int X, int Y) {
		unsigned Mask = 0;
		if(X > 0 && GetBlock(X - 1, Y))
			Mask |= QM_ENTITY_NEIGHBOR_LEFT;
		if(X + 1 < Width && GetBlock(X + 1, Y))
			Mask |= QM_ENTITY_NEIGHBOR_RIGHT;
		if(Y > 0 && GetBlock(X, Y - 1))
			Mask |= QM_ENTITY_NEIGHBOR_TOP;
		if(Y + 1 < Height && GetBlock(X, Y + 1))
			Mask |= QM_ENTITY_NEIGHBOR_BOTTOM;
		return Mask;
	};
	const bool Animate = g_Config.m_QmEntityMotionLevel > 0;
	// 距离响应按格边界计算，而不是格中心，贴合“距边界 3 格内”的口径。
	auto DistanceToCell = [&](int X, int Y) {
		const vec2 Min(X * 32.0f, Y * 32.0f);
		const vec2 Closest(
			std::clamp(Params.m_EntityLocalPos.x, Min.x, Min.x + 32.0f),
			std::clamp(Params.m_EntityLocalPos.y, Min.y, Min.y + 32.0f));
		return distance(Closest, Params.m_EntityLocalPos) / 32.0f;
	};

	Graphics()->BlendNormal();
	// 纹理绑定必须在 begin 之前：Graphics 的绘制状态在 begin 后锁定。
	if(Textured && Graphics()->IsTextureHandleAllocated(m_ProceduralTexture))
		Graphics()->TextureSet(m_ProceduralTexture);
	else
		Graphics()->TextureClear();
	// 圆角填充用三角扇，三角形模式同时兼容 quad-as-triangle 后端。
	Graphics()->TrianglesBegin();

	for(int Y = StartY; Y < EndY; ++Y)
	{
		for(int X = StartX; X < EndX; ++X)
		{
			const auto Category = GetCategory(X, Y);
			if(!QmEntityProceduralFillReplacesCategory(Style, Category))
				continue;
			ColorRGBA Color = QmEntityProceduralFillColor(Style, Category, Params.m_EntityOverlayVal, QmEntityProceduralFillAlpha(Category));
			Color = QmEntityApplyMapColor(Color, Category, m_pMapImages);
			if(Color.a <= 0.0f)
				continue;

			const SQmEntityMotion Motion = QmResolveEntityMotion(Style, g_Config.m_QmEntityMotionLevel, Category, Params.m_EntityTime, DistanceToCell(X, Y));
			Color = QmEntityApplyBrightness(Color, QmEntityFillBrightness(Category, Motion));
			const SQmEntityMaterial Material = QmEntityMaterialForCategory(Textured, Category, Motion);

			if(QmEntityIsBlockCategory(Category))
			{
				QmEntityDrawCellFill(Graphics(), X * 32.0f, Y * 32.0f, QmEntityResolveRoundedCorners(QmEntityRoundedCornerMask(CardinalBlockMask(X, Y))), Color, Material);
				// 2x2 只有一个空格时，由空格的斜对角格向空角补 4px 圆角。
				const unsigned aCornerBits[] = {QM_ENTITY_CORNER_TOP_LEFT, QM_ENTITY_CORNER_TOP_RIGHT, QM_ENTITY_CORNER_BOTTOM_RIGHT, QM_ENTITY_CORNER_BOTTOM_LEFT};
				const int aCornerX[] = {X, X + 1, X + 1, X};
				const int aCornerY[] = {Y, Y, Y + 1, Y + 1};
				for(int Corner = 0; Corner < 4; ++Corner)
				{
					if(QmEntityConcaveEmptyQuadrant(aCornerX[Corner], aCornerY[Corner], GetBlock) == aCornerBits[Corner])
						QmEntityDrawFilletFill(Graphics(), aCornerX[Corner] * 32.0f, aCornerY[Corner] * 32.0f, aCornerBits[Corner], Color, Material);
				}
			}
			else if(Category == CQmEntityOverlayBuildPlan::START)
			{
				QmEntityDrawStart(Graphics(), X * 32.0f, Y * 32.0f, m_pTiles[(size_t)Y * Width + X].m_Flags, Color, Material, Motion, Animate);
			}
			else if(Category == CQmEntityOverlayBuildPlan::FINISH)
			{
				QmEntityDrawFinish(Graphics(), X * 32.0f, Y * 32.0f, m_pTiles[(size_t)Y * Width + X].m_Flags, Color, Material, Motion, Animate);
			}
		}
	}
	Graphics()->TrianglesEnd();

	Graphics()->TextureClear();
	Graphics()->BlendNormal();
	Graphics()->QuadsBegin();
	for(int Y = StartY; Y < EndY; ++Y)
	{
		for(int X = StartX; X < EndX; ++X)
		{
			const auto Category = GetCategory(X, Y);
			if(!QmEntityIsBlockCategory(Category))
				continue;
			const SQmEntityOutlineStyle Outline = QmEntityOutlineStyle(Params, Category);
			if(!Outline.m_Enabled || Outline.m_Width <= 0.0f || Outline.m_Color.a <= 0.0f)
				continue;

			int &Tile = m_vProceduralGrid[(size_t)Y * Width + X];
			const int Neighbors = QmOutlineCachedNeighbors(Tile, X, Y, Width, Height, GetType);
			const bool Top = (Neighbors & (1 << 1)) == 0;
			const bool Right = (Neighbors & (1 << 4)) == 0;
			const bool Bottom = (Neighbors & (1 << 6)) == 0;
			const bool Left = (Neighbors & (1 << 3)) == 0;

			const SQmEntityMotion Motion = QmResolveEntityMotion(Style, g_Config.m_QmEntityMotionLevel, Category, Params.m_EntityTime, DistanceToCell(X, Y));
			const ColorRGBA OutlineColor = QmEntityApplyBrightness(Outline.m_Color, Motion.m_Brightness);
			const unsigned aCornerBits[] = {QM_ENTITY_CORNER_TOP_LEFT, QM_ENTITY_CORNER_TOP_RIGHT, QM_ENTITY_CORNER_BOTTOM_RIGHT, QM_ENTITY_CORNER_BOTTOM_LEFT};
			const int aCornerX[] = {X, X + 1, X + 1, X};
			const int aCornerY[] = {Y, Y, Y + 1, Y + 1};
			unsigned ConcaveCorners = 0;
			for(int Corner = 0; Corner < 4; ++Corner)
			{
				const unsigned EmptyQuadrant = QmEntityConcaveEmptyQuadrant(aCornerX[Corner], aCornerY[Corner], GetBlock);
				if(EmptyQuadrant == 0)
					continue;
				ConcaveCorners |= aCornerBits[Corner];
				if(EmptyQuadrant == aCornerBits[Corner])
					QmEntityDrawFilletOutline(Graphics(), aCornerX[Corner] * 32.0f, aCornerY[Corner] * 32.0f, EmptyQuadrant, Outline.m_Width, OutlineColor);
			}
			float DashLength = 0.0f;
			float GapLength = 0.0f;
			if(Category == CQmEntityOverlayBuildPlan::UNFREEZE)
			{
				DashLength = 6.0f;
				GapLength = 4.0f;
			}
			else if(Category == CQmEntityOverlayBuildPlan::DEEP_UNFREEZE)
			{
				DashLength = 3.5f;
				GapLength = 2.5f;
			}
			QmEntityDrawCellOutline(Graphics(), X * 32.0f, Y * 32.0f, Top, Right, Bottom, Left,
				InBoundsNeighborMask(X, Y), QmEntityResolveRoundedCorners(QmEntityRoundedCornerMask(CardinalBlockMask(X, Y))), ConcaveCorners, Outline.m_Width, DashLength, GapLength, OutlineColor);
		}
	}
	Graphics()->QuadsEnd();
}

void CRenderLayerEntityBase::AppendProceduralEntityQuad(float X, float Y, float Width, float Height, unsigned Packed)
{
	const size_t Base = m_vProceduralEntityVertices.size();
	m_vProceduralEntityVertices.resize(Base + 4);
	GL_SVertex *pVertices = &m_vProceduralEntityVertices[Base];
	pVertices[0].m_Pos = vec2(X, Y);
	pVertices[1].m_Pos = vec2(X + Width, Y);
	pVertices[2].m_Pos = vec2(X + Width, Y + Height);
	pVertices[3].m_Pos = vec2(X, Y + Height);
	pVertices[0].m_Tex = vec2(0.0f, 0.0f);
	pVertices[1].m_Tex = vec2(1.0f, 0.0f);
	pVertices[2].m_Tex = vec2(1.0f, 1.0f);
	pVertices[3].m_Tex = vec2(0.0f, 1.0f);
	const GL_SColor Color((unsigned char)(Packed & 0xFFu), (unsigned char)((Packed >> 8) & 0xFFu), 255, 255);
	pVertices[0].m_Color = Color;
	pVertices[1].m_Color = Color;
	pVertices[2].m_Color = Color;
	pVertices[3].m_Color = Color;
}

void CRenderLayerEntityBase::FlushProceduralEntityBatch(const CRenderLayerParams &Params, const SQmEntityBatchPalette &Palette)
{
	if(m_vProceduralEntityVertices.empty() || !Graphics()->HasProceduralEntityBatch())
	{
		m_vProceduralEntityVertices.clear();
		return;
	}

	IGraphics::SProceduralEntityBatchParams BatchParams;
	BatchParams.m_Params0 = vec4(Params.m_EntityTime, std::max(Params.m_Zoom, 0.001f), (float)g_Config.m_QmEntityMotionLevel, std::clamp(g_Config.m_QmEntityNoise, 0, 100) / 100.0f);
	BatchParams.m_Params1 = vec4(std::clamp(g_Config.m_QmEntityGradient, 0, 100) / 100.0f, Params.m_EntityLocalPos.x, Params.m_EntityLocalPos.y, 0.0f);
	for(int Category = 0; Category < CQmEntityOverlayBuildPlan::NUM_CATEGORIES; ++Category)
	{
		const ColorRGBA &Color = Palette.m_aCategories[Category];
		BatchParams.m_aCategoryColors[Category] = vec4(Color.r, Color.g, Color.b, Color.a);
	}
	for(int Digit = 0; Digit < 4; ++Digit)
	{
		const ColorRGBA &Color = Palette.m_aDigits[Digit];
		BatchParams.m_aDigitColors[Digit] = vec4(Color.r, Color.g, Color.b, Color.a);
	}
	for(int Wall = 0; Wall < 2; ++Wall)
	{
		const ColorRGBA &Color = Palette.m_aWalls[Wall];
		BatchParams.m_aWallColors[Wall] = vec4(Color.r, Color.g, Color.b, Color.a);
	}

	Graphics()->BlendNormal();
	Graphics()->TextureClear();
	Graphics()->RenderProceduralEntityBatch(BatchParams, m_vProceduralEntityVertices.data(), (int)(m_vProceduralEntityVertices.size() / 4));
	m_vProceduralEntityVertices.clear();
}

void CRenderLayerEntityBase::RenderSdfDigits(int Value, float CenterX, float CenterY, float DigitHeight, int Variant, const CRenderLayerParams &Params)
{
	(void)Params;
	if(Value < 0)
		return;
	Value = std::min(Value, 999);
	int aDigits[3];
	int Count = 0;
	if(Value == 0)
	{
		aDigits[Count++] = 0;
	}
	else
	{
		int Remaining = Value;
		while(Remaining > 0 && Count < 3)
		{
			aDigits[Count++] = Remaining % 10;
			Remaining /= 10;
		}
		for(int i = 0; i < Count / 2; ++i)
			std::swap(aDigits[i], aDigits[Count - 1 - i]);
	}

	const float DigitWidth = DigitHeight * 0.56f;
	const float Gap = DigitWidth * 0.18f;
	const float TotalWidth = Count * DigitWidth + (Count - 1) * Gap;
	const float StartX = CenterX - TotalWidth * 0.5f;
	const float Top = CenterY - DigitHeight * 0.5f;
	const float Thickness = std::max(1.4f, DigitWidth * 0.20f);
	const float Arm = std::max(0.0f, DigitHeight * 0.5f - Thickness * 1.55f);
	const float Cross = std::max(0.0f, DigitWidth - Thickness * 1.55f);
	const unsigned Packed = QmEntityPackCellBits(15, 7, false, false, (unsigned)std::clamp(Variant, 0, 3));

	for(int i = 0; i < Count; ++i)
	{
		const float X = StartX + i * (DigitWidth + Gap);
		const unsigned Mask = QmEntitySevenSegmentMask(aDigits[i]);
		auto AddSegment = [&](int Segment, float SegmentX, float SegmentY, float SegmentWidth, float SegmentHeight) {
			if((Mask & (1u << Segment)) == 0 || SegmentWidth <= 0.0f || SegmentHeight <= 0.0f)
				return;
			AppendProceduralEntityQuad(X + SegmentX, Top + SegmentY, SegmentWidth, SegmentHeight, Packed);
		};
		// a / g / d：横段；f / b / e / c：左右竖段。
		AddSegment(0, Thickness * 0.55f, 0.0f, Cross, Thickness);
		AddSegment(6, Thickness * 0.55f, DigitHeight * 0.5f - Thickness * 0.5f, Cross, Thickness);
		AddSegment(3, Thickness * 0.55f, DigitHeight - Thickness, Cross, Thickness);
		AddSegment(5, 0.0f, Thickness * 0.55f, Thickness, Arm);
		AddSegment(1, DigitWidth - Thickness, Thickness * 0.55f, Thickness, Arm);
		AddSegment(4, 0.0f, DigitHeight * 0.5f + Thickness * 0.55f, Thickness, Arm);
		AddSegment(2, DigitWidth - Thickness, DigitHeight * 0.5f + Thickness * 0.55f, Thickness, Arm);
	}
}

void CRenderLayerEntityBase::RenderProceduralEntitiesGpu(const CRenderLayerParams &Params)
{
	if(!m_ProceduralGridBuilt)
		BuildProceduralGrid();
	if(m_vProceduralGrid.empty() || m_pTiles == nullptr || m_ProceduralGridSize.x <= 0 || m_ProceduralGridSize.y <= 0 || Params.m_EntityOverlayVal <= 0)
		return;

	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const auto Range = MapRenderScreen::TileRange(ScreenX0, ScreenY0, ScreenX1, ScreenY1, 32.0f, MapRenderScreen::ETileRangeMode::IMMEDIATE);
	if(!Range)
		return;

	const int StartX = std::max(Range->m_X0, 0);
	const int StartY = std::max(Range->m_Y0, 0);
	const int EndX = std::min(Range->m_X1, m_ProceduralGridSize.x);
	const int EndY = std::min(Range->m_Y1, m_ProceduralGridSize.y);
	if(StartX >= EndX || StartY >= EndY)
		return;

	const int Width = m_ProceduralGridSize.x;
	const int Height = m_ProceduralGridSize.y;
	auto GetType = [&](int X, int Y) {
		X = std::clamp(X, 0, Width - 1);
		Y = std::clamp(Y, 0, Height - 1);
		return QmEntityGridType(m_vProceduralGrid[(size_t)Y * Width + X]);
	};
	auto GetBlock = [&](int X, int Y) {
		return QmEntityGridIsBlock(GetType(X, Y)) ? 1 : 0;
	};
	auto GetCategory = [&](int X, int Y) {
		return QmEntityGridCategory(GetType(X, Y));
	};
	auto CardinalBlockMask = [&](int X, int Y) {
		unsigned Mask = 0;
		if(GetBlock(X - 1, Y))
			Mask |= QM_ENTITY_NEIGHBOR_LEFT;
		if(GetBlock(X + 1, Y))
			Mask |= QM_ENTITY_NEIGHBOR_RIGHT;
		if(GetBlock(X, Y - 1))
			Mask |= QM_ENTITY_NEIGHBOR_TOP;
		if(GetBlock(X, Y + 1))
			Mask |= QM_ENTITY_NEIGHBOR_BOTTOM;
		return Mask;
	};
	auto InBoundsNeighborMask = [&](int X, int Y) {
		unsigned Mask = 0;
		if(X > 0 && GetBlock(X - 1, Y))
			Mask |= QM_ENTITY_NEIGHBOR_LEFT;
		if(X + 1 < Width && GetBlock(X + 1, Y))
			Mask |= QM_ENTITY_NEIGHBOR_RIGHT;
		if(Y > 0 && GetBlock(X, Y - 1))
			Mask |= QM_ENTITY_NEIGHBOR_TOP;
		if(Y + 1 < Height && GetBlock(X, Y + 1))
			Mask |= QM_ENTITY_NEIGHBOR_BOTTOM;
		return Mask;
	};
	auto DistanceToCell = [&](int X, int Y) {
		const vec2 Min(X * 32.0f, Y * 32.0f);
		const vec2 Closest(
			std::clamp(Params.m_EntityLocalPos.x, Min.x, Min.x + 32.0f),
			std::clamp(Params.m_EntityLocalPos.y, Min.y, Min.y + 32.0f));
		return distance(Closest, Params.m_EntityLocalPos) / 32.0f;
	};
	const bool Animate = g_Config.m_QmEntityMotionLevel > 0;

	SQmEntityBatchPalette Palette;
	for(int Category = 0; Category < CQmEntityOverlayBuildPlan::NUM_CATEGORIES; ++Category)
	{
		const auto CategoryEnum = static_cast<CQmEntityOverlayBuildPlan::ECategory>(Category);
		ColorRGBA Color = QmEntityProceduralFillColor(1, CategoryEnum, Params.m_EntityOverlayVal, QmEntityProceduralFillAlpha(CategoryEnum));
		Palette.m_aCategories[Category] = QmEntityApplyMapColor(Color, CategoryEnum, m_pMapImages);
	}

	m_vProceduralEntityVertices.clear();
	try
	{
		m_vProceduralEntityVertices.reserve((size_t)(EndX - StartX) * (EndY - StartY) * 4);
	}
	catch(const std::bad_alloc &)
	{
		m_vProceduralEntityVertices.clear();
		return;
	}

	for(int Y = StartY; Y < EndY; ++Y)
	{
		for(int X = StartX; X < EndX; ++X)
		{
			const auto Category = GetCategory(X, Y);
			if(!QmEntityProceduralFillReplacesCategory(1, Category))
				continue;
			const ColorRGBA &Color = Palette.m_aCategories[(int)Category];
			if(Color.a <= 0.0f)
				continue;

			const SQmEntityMotion Motion = QmResolveEntityMotion(1, g_Config.m_QmEntityMotionLevel, Category, Params.m_EntityTime, DistanceToCell(X, Y));
			if(QmEntityIsBlockCategory(Category))
			{
				const float Brightness = QmEntityFillBrightness(Category, Motion);
				const unsigned Variant = (unsigned)std::clamp((int)std::lround(Brightness * 100.0f), 0, 127);
				const unsigned Packed = QmEntityPackCellBits(QmEntityResolveRoundedCorners(QmEntityRoundedCornerMask(CardinalBlockMask(X, Y))), (int)Category, false, false, Variant);
				AppendProceduralEntityQuad(X * 32.0f, Y * 32.0f, 32.0f, 32.0f, Packed);
			}
			else if(Category == CQmEntityOverlayBuildPlan::START || Category == CQmEntityOverlayBuildPlan::FINISH)
			{
				const unsigned char Flags = m_pTiles[(size_t)Y * Width + X].m_Flags;
				const bool Horizontal = (Flags & TILEFLAG_ROTATE) != 0;
				const bool Reverse = Horizontal ? (Flags & TILEFLAG_XFLIP) != 0 : (Flags & TILEFLAG_YFLIP) != 0;
				const unsigned Packed = QmEntityPackCellBits(0, (int)Category, Horizontal, Reverse, 100);
				AppendProceduralEntityQuad(X * 32.0f, Y * 32.0f, 32.0f, 32.0f, Packed);
			}
		}
	}
	FlushProceduralEntityBatch(Params, Palette);

	// 凹角补料仍是 4px 小三角扇；它只有少量格子，保留 CPU 路径比在片元里
	// 再推一套四象限 SDF 更稳定，也继续复用同一张程序化材质。
	EnsureProceduralTexture();
	if(Graphics()->IsTextureHandleAllocated(m_ProceduralTexture))
	{
		Graphics()->TextureSet(m_ProceduralTexture);
		Graphics()->BlendNormal();
		Graphics()->TrianglesBegin();
		for(int Y = StartY; Y < EndY; ++Y)
		{
			for(int X = StartX; X < EndX; ++X)
			{
				const auto Category = GetCategory(X, Y);
				if(!QmEntityIsBlockCategory(Category))
					continue;
				const ColorRGBA &CategoryColor = Palette.m_aCategories[(int)Category];
				if(CategoryColor.a <= 0.0f)
					continue;
				const SQmEntityMotion Motion = QmResolveEntityMotion(1, g_Config.m_QmEntityMotionLevel, Category, Params.m_EntityTime, DistanceToCell(X, Y));
				const ColorRGBA Color = QmEntityApplyBrightness(CategoryColor, QmEntityFillBrightness(Category, Motion));
				const SQmEntityMaterial Material = QmEntityMaterialForCategory(true, Category, Motion);
				const unsigned aCornerBits[] = {QM_ENTITY_CORNER_TOP_LEFT, QM_ENTITY_CORNER_TOP_RIGHT, QM_ENTITY_CORNER_BOTTOM_RIGHT, QM_ENTITY_CORNER_BOTTOM_LEFT};
				const int aCornerX[] = {X, X + 1, X + 1, X};
				const int aCornerY[] = {Y, Y, Y + 1, Y + 1};
				for(int Corner = 0; Corner < 4; ++Corner)
				{
					if(QmEntityConcaveEmptyQuadrant(aCornerX[Corner], aCornerY[Corner], GetBlock) == aCornerBits[Corner])
						QmEntityDrawFilletFill(Graphics(), aCornerX[Corner] * 32.0f, aCornerY[Corner] * 32.0f, aCornerBits[Corner], Color, Material);
				}
			}
		}
		Graphics()->TrianglesEnd();
	}

	Graphics()->TextureClear();
	Graphics()->BlendNormal();
	Graphics()->QuadsBegin();
	for(int Y = StartY; Y < EndY; ++Y)
	{
		for(int X = StartX; X < EndX; ++X)
		{
			const auto Category = GetCategory(X, Y);
			if(!QmEntityIsBlockCategory(Category))
				continue;
			const SQmEntityOutlineStyle Outline = QmEntityOutlineStyle(Params, Category);
			if(!Outline.m_Enabled || Outline.m_Width <= 0.0f || Outline.m_Color.a <= 0.0f)
				continue;

			int &Tile = m_vProceduralGrid[(size_t)Y * Width + X];
			const int Neighbors = QmOutlineCachedNeighbors(Tile, X, Y, Width, Height, GetType);
			const bool Top = (Neighbors & (1 << 1)) == 0;
			const bool Right = (Neighbors & (1 << 4)) == 0;
			const bool Bottom = (Neighbors & (1 << 6)) == 0;
			const bool Left = (Neighbors & (1 << 3)) == 0;

			const SQmEntityMotion Motion = QmResolveEntityMotion(1, g_Config.m_QmEntityMotionLevel, Category, Params.m_EntityTime, DistanceToCell(X, Y));
			const ColorRGBA OutlineColor = QmEntityApplyBrightness(Outline.m_Color, Motion.m_Brightness);
			const unsigned aCornerBits[] = {QM_ENTITY_CORNER_TOP_LEFT, QM_ENTITY_CORNER_TOP_RIGHT, QM_ENTITY_CORNER_BOTTOM_RIGHT, QM_ENTITY_CORNER_BOTTOM_LEFT};
			const int aCornerX[] = {X, X + 1, X + 1, X};
			const int aCornerY[] = {Y, Y, Y + 1, Y + 1};
			unsigned ConcaveCorners = 0;
			for(int Corner = 0; Corner < 4; ++Corner)
			{
				const unsigned EmptyQuadrant = QmEntityConcaveEmptyQuadrant(aCornerX[Corner], aCornerY[Corner], GetBlock);
				if(EmptyQuadrant == 0)
					continue;
				ConcaveCorners |= aCornerBits[Corner];
				if(EmptyQuadrant == aCornerBits[Corner])
					QmEntityDrawFilletOutline(Graphics(), aCornerX[Corner] * 32.0f, aCornerY[Corner] * 32.0f, EmptyQuadrant, Outline.m_Width, OutlineColor);
			}
			float DashLength = 0.0f;
			float GapLength = 0.0f;
			if(Category == CQmEntityOverlayBuildPlan::UNFREEZE)
			{
				DashLength = 6.0f;
				GapLength = 4.0f;
			}
			else if(Category == CQmEntityOverlayBuildPlan::DEEP_UNFREEZE)
			{
				DashLength = 3.5f;
				GapLength = 2.5f;
			}
			QmEntityDrawCellOutline(Graphics(), X * 32.0f, Y * 32.0f, Top, Right, Bottom, Left,
				InBoundsNeighborMask(X, Y), QmEntityResolveRoundedCorners(QmEntityRoundedCornerMask(CardinalBlockMask(X, Y))), ConcaveCorners, Outline.m_Width, DashLength, GapLength, OutlineColor);
		}
	}
	Graphics()->QuadsEnd();
}

bool CRenderLayerEntityBase::ShouldRenderProceduralWallFill() const
{
	// 墙体填充属于自渲染风格；跟随实体皮肤时保持地图原贴图不变。
	// 填充透明度为 0 时保留原贴图，避免把可碰撞墙体画成完全不可见。
	return g_Config.m_QmEntityRenderStyle == 1 && g_Config.m_QmEntityWallFill != 0 && g_Config.m_QmEntityWallAlpha > 0;
}

void CRenderLayerEntityBase::UpdateWallTilesetVisibility(bool Hide)
{
	if(m_WallTilesetHidden == Hide)
		return;
	m_WallTilesetHidden = Hide;
	if(!m_VisualTiles.has_value())
		return;
	if(!m_ProceduralGridBuilt)
		BuildProceduralGrid();
	if(!m_HasWallTiles)
		return;
	CTileLayerVisuals &Visuals = QmCheckedOptional(m_VisualTiles);
	const size_t Count = std::min(m_vProceduralGrid.size(), Visuals.m_vTilesOfLayer.size());
	for(size_t i = 0; i < Count; ++i)
	{
		if(QmEntityGridIsWallType(QmEntityGridType(m_vProceduralGrid[i])))
			Visuals.m_vTilesOfLayer[i].Draw(!Hide);
	}
}

void CRenderLayerEntityBase::RenderProceduralWallFills(const CRenderLayerParams &Params)
{
	if(!ShouldRenderProceduralWallFill() || Params.m_EntityOverlayVal <= 0)
		return;
	if(!m_ProceduralGridBuilt)
		BuildProceduralGrid();
	if(!m_HasWallTiles || m_vProceduralGrid.empty() || m_pTiles == nullptr || m_ProceduralGridSize.x <= 0 || m_ProceduralGridSize.y <= 0)
		return;

	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const auto Range = MapRenderScreen::TileRange(ScreenX0, ScreenY0, ScreenX1, ScreenY1, 32.0f, MapRenderScreen::ETileRangeMode::IMMEDIATE);
	if(!Range)
		return;

	const int StartX = std::max(Range->m_X0, 0);
	const int StartY = std::max(Range->m_Y0, 0);
	const int EndX = std::min(Range->m_X1, m_ProceduralGridSize.x);
	const int EndY = std::min(Range->m_Y1, m_ProceduralGridSize.y);
	if(StartX >= EndX || StartY >= EndY)
		return;

	const int Width = m_ProceduralGridSize.x;
	const int Height = m_ProceduralGridSize.y;
	auto GetWallType = [&](int X, int Y) {
		X = std::clamp(X, 0, Width - 1);
		Y = std::clamp(Y, 0, Height - 1);
		return QmEntityGridType(m_vProceduralGrid[(size_t)Y * Width + X]);
	};
	auto GetWallBlock = [&](int X, int Y) {
		return QmEntityGridIsWallBlock(GetWallType(X, Y)) ? 1 : 0;
	};
	auto CardinalWallMask = [&](int X, int Y) {
		unsigned Mask = 0;
		if(GetWallBlock(X - 1, Y))
			Mask |= QM_ENTITY_NEIGHBOR_LEFT;
		if(GetWallBlock(X + 1, Y))
			Mask |= QM_ENTITY_NEIGHBOR_RIGHT;
		if(GetWallBlock(X, Y - 1))
			Mask |= QM_ENTITY_NEIGHBOR_TOP;
		if(GetWallBlock(X, Y + 1))
			Mask |= QM_ENTITY_NEIGHBOR_BOTTOM;
		return Mask;
	};

	const float Alpha = QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityWallAlpha);
	SQmEntityBatchPalette Palette;
	Palette.m_aWalls[0] = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmEntityWallColorSolid));
	Palette.m_aWalls[1] = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmEntityWallColorNoHook));
	Palette.m_aWalls[0].a = Alpha;
	Palette.m_aWalls[1].a = Alpha;
	if(Alpha <= 0.0f)
		return;

	if(Graphics()->HasProceduralEntityBatch())
	{
		m_vProceduralEntityVertices.clear();
		try
		{
			m_vProceduralEntityVertices.reserve((size_t)(EndX - StartX) * (EndY - StartY) * 4);
		}
		catch(const std::bad_alloc &)
		{
			m_vProceduralEntityVertices.clear();
			return;
		}
		for(int Y = StartY; Y < EndY; ++Y)
		{
			for(int X = StartX; X < EndX; ++X)
			{
				const int Type = GetWallType(X, Y);
				if(!QmEntityGridIsWallBlock(Type))
					continue;
				const int WallCategory = QmEntityWallCategory(Type);
				const unsigned Corners = QmEntityResolveRoundedCorners(QmEntityRoundedCornerMask(CardinalWallMask(X, Y)));
				// Reverse 位在墙体上复用为“这是墙体”标记，片元据此选择墙体色板。
				const unsigned Packed = QmEntityPackCellBits(Corners, WallCategory, false, true, 100);
				AppendProceduralEntityQuad(X * 32.0f, Y * 32.0f, 32.0f, 32.0f, Packed);
			}
		}
		FlushProceduralEntityBatch(Params, Palette);

		// 凹角补料：空格一侧向角点补 4px，避免整块墙体在内凹处留下透明缺口。
		EnsureProceduralTexture();
		if(Graphics()->IsTextureHandleAllocated(m_ProceduralTexture))
		{
			Graphics()->TextureSet(m_ProceduralTexture);
			Graphics()->BlendNormal();
			Graphics()->TrianglesBegin();
			SQmEntityMaterial Material;
			Material.m_Textured = true;
			const unsigned aCornerBits[] = {QM_ENTITY_CORNER_TOP_LEFT, QM_ENTITY_CORNER_TOP_RIGHT, QM_ENTITY_CORNER_BOTTOM_RIGHT, QM_ENTITY_CORNER_BOTTOM_LEFT};
			const int aCornerX[] = {0, 1, 1, 0};
			const int aCornerY[] = {0, 0, 1, 1};
			for(int Y = StartY; Y < EndY; ++Y)
			{
				for(int X = StartX; X < EndX; ++X)
				{
					const int Type = GetWallType(X, Y);
					if(!QmEntityGridIsWallBlock(Type))
						continue;
					const int WallCategory = QmEntityWallCategory(Type);
					for(int Corner = 0; Corner < 4; ++Corner)
					{
						const int CornerX = X + aCornerX[Corner];
						const int CornerY = Y + aCornerY[Corner];
						if(QmEntityConcaveEmptyQuadrant(CornerX, CornerY, GetWallBlock) == aCornerBits[Corner])
							QmEntityDrawFilletFill(Graphics(), CornerX * 32.0f, CornerY * 32.0f, aCornerBits[Corner], Palette.m_aWalls[WallCategory], Material);
					}
				}
			}
			Graphics()->TrianglesEnd();
			Graphics()->TextureClear();
		}
		return;
	}

	Graphics()->TextureClear();
	Graphics()->BlendNormal();
	Graphics()->TrianglesBegin();
	const SQmEntityMaterial Material;
	for(int Y = StartY; Y < EndY; ++Y)
	{
		for(int X = StartX; X < EndX; ++X)
		{
			const int Type = GetWallType(X, Y);
			if(!QmEntityGridIsWallBlock(Type))
				continue;
			const int WallCategory = QmEntityWallCategory(Type);
			const unsigned Corners = QmEntityResolveRoundedCorners(QmEntityRoundedCornerMask(CardinalWallMask(X, Y)));
			QmEntityDrawCellFill(Graphics(), X * 32.0f, Y * 32.0f, Corners, Palette.m_aWalls[WallCategory], Material);
		}
	}
	Graphics()->TrianglesEnd();
}

void CRenderLayerEntityBase::RenderSpecialEntityTileLayers(const CRenderLayerParams &Params,
	const ColorRGBA &BaseColor,
	std::optional<CTileLayerVisuals> &Death,
	std::optional<CTileLayerVisuals> &Freeze,
	std::optional<CTileLayerVisuals> &Unfreeze,
	std::optional<CTileLayerVisuals> &DeepFreeze,
	std::optional<CTileLayerVisuals> &DeepUnfreeze,
	std::optional<CTileLayerVisuals> &Start,
	std::optional<CTileLayerVisuals> &Finish)
{
	if(QmEntityRenderStyleUsesProceduralFill(g_Config.m_QmEntityRenderStyle))
	{
		RenderProceduralEntities(Params);
		return;
	}

	auto RenderFiltered = [&](std::optional<CTileLayerVisuals> &Visuals, float Alpha) {
		if(!Visuals.has_value() || Alpha <= 0.0f)
			return;
		UseTexture(GetTexture());
		RenderTileLayer(ColorRGBA(1.0f, 1.0f, 1.0f, Alpha), Params, &QmCheckedOptional(Visuals));
	};
	// 风格 0 的 Start/Finish 过去在基础层里按图层颜色与 (100 - overlay) 透明度绘制，
	// 单独上传后必须沿用同一颜色，才能与改动前逐像素一致。
	auto RenderBaseColor = [&](std::optional<CTileLayerVisuals> &Visuals) {
		if(!Visuals.has_value() || BaseColor.a <= 0.0f)
			return;
		UseTexture(GetTexture());
		RenderTileLayer(BaseColor, Params, &QmCheckedOptional(Visuals));
	};

	RenderFiltered(Death, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayDeathAlpha));
	RenderFiltered(Freeze, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayFreezeAlpha));
	RenderFiltered(Unfreeze, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayUnfreezeAlpha));
	RenderFiltered(DeepFreeze, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayDeepFreezeAlpha));
	RenderFiltered(DeepUnfreeze, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayDeepUnfreezeAlpha));
	RenderBaseColor(Start);
	RenderBaseColor(Finish);
	UseTexture(GetTexture());
}

void CRenderLayerEntityBase::RenderSpecialEntityTilemap(const CRenderLayerParams &Params, int TileRenderFlags, const ColorRGBA &BaseColor)
{
	if(QmEntityRenderStyleUsesProceduralFill(g_Config.m_QmEntityRenderStyle))
	{
		RenderProceduralEntities(Params);
		return;
	}

	auto RenderFiltered = [&](ColorRGBA GroupColor, CRenderMap::FTileRenderFilter Filter) {
		if(GroupColor.a <= 0.0f)
			return;
		UseTexture(GetTexture());
		Graphics()->BlendNone();
		RenderMap()->RenderTilemap(m_pTiles, m_pLayerTilemap->m_Width, m_pLayerTilemap->m_Height, 32.0f, GroupColor, TileRenderFlags | LAYERRENDERFLAG_OPAQUE, Filter);
		Graphics()->BlendNormal();
		RenderMap()->RenderTilemap(m_pTiles, m_pLayerTilemap->m_Width, m_pLayerTilemap->m_Height, 32.0f, GroupColor, TileRenderFlags | LAYERRENDERFLAG_TRANSPARENT, Filter);
	};

	RenderFiltered(ColorRGBA(1.0f, 1.0f, 1.0f, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayDeathAlpha)), FilterDeathAlphaTile);
	RenderFiltered(ColorRGBA(1.0f, 1.0f, 1.0f, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayFreezeAlpha)), FilterFreezeAlphaTile);
	RenderFiltered(ColorRGBA(1.0f, 1.0f, 1.0f, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayUnfreezeAlpha)), FilterUnfreezeAlphaTile);
	RenderFiltered(ColorRGBA(1.0f, 1.0f, 1.0f, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayDeepFreezeAlpha)), FilterDeepFreezeAlphaTile);
	RenderFiltered(ColorRGBA(1.0f, 1.0f, 1.0f, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayDeepUnfreezeAlpha)), FilterDeepUnfreezeAlphaTile);
	RenderFiltered(BaseColor, FilterStartAlphaTile);
	RenderFiltered(BaseColor, FilterFinishAlphaTile);
	UseTexture(GetTexture());
}

// GAME
CRenderLayerEntityGame::CRenderLayerEntityGame(int GroupId, int LayerId, int Flags, CMapItemLayerTilemap *pLayerTilemap) :
	CRenderLayerEntityBase(GroupId, LayerId, Flags, pLayerTilemap) {}

CMapLoadTask CRenderLayerEntityGame::Init()
{
	const std::optional<CClipRegion> LayerClip = m_LayerClip;
	CQmEntityOverlayBuildPlan Plan;
	co_await UploadTileData(m_VisualTiles, 0, false, true, [&](unsigned char Index, unsigned char Flags, int AngleRotate, unsigned int x, unsigned int y, int CurOverlay) {
		(void)Flags;
		(void)AngleRotate;
		(void)x;
		(void)y;
		(void)CurOverlay;
		Plan.Record(Index);
		return !IsSpecialEntityAlphaTile(Index);
	});
	m_LayerClip = LayerClip;
	for(auto Category = Plan.NextPresent(); Category != CQmEntityOverlayBuildPlan::NUM_CATEGORIES; Category = Plan.NextPresent(Category + 1))
	{
		std::optional<CTileLayerVisuals> *pVisuals = nullptr;
		switch(Category)
		{
		case CQmEntityOverlayBuildPlan::DEATH: pVisuals = &m_VisualTilesDeath; break;
		case CQmEntityOverlayBuildPlan::FREEZE: pVisuals = &m_VisualTilesFreeze; break;
		case CQmEntityOverlayBuildPlan::UNFREEZE: pVisuals = &m_VisualTilesUnfreeze; break;
		case CQmEntityOverlayBuildPlan::DEEP_FREEZE: pVisuals = &m_VisualTilesDeepFreeze; break;
		case CQmEntityOverlayBuildPlan::DEEP_UNFREEZE: pVisuals = &m_VisualTilesDeepUnfreeze; break;
		case CQmEntityOverlayBuildPlan::START: pVisuals = &m_VisualTilesStart; break;
		case CQmEntityOverlayBuildPlan::FINISH: pVisuals = &m_VisualTilesFinish; break;
		case CQmEntityOverlayBuildPlan::NUM_CATEGORIES: continue;
		}
		co_await UploadTileData(*pVisuals, 0, false, false, [Category](unsigned char Index, unsigned char Flags, int AngleRotate, unsigned int x, unsigned int y, int CurOverlay) {
			(void)Flags;
			(void)AngleRotate;
			(void)x;
			(void)y;
			(void)CurOverlay;
			return CQmEntityOverlayBuildPlan::Classify(Index) == Category;
		});
		m_LayerClip = LayerClip;
	}
	// 默认样式不构建；之后切到程序化样式时由首帧惰性补齐。
	if(QmEntityRenderStyleUsesProceduralFill(g_Config.m_QmEntityRenderStyle))
		BuildProceduralGrid();
}

void CRenderLayerEntityGame::Unload()
{
	CRenderLayerTile::Unload();
	if(m_VisualTilesDeath.has_value())
	{
		m_VisualTilesDeath->Unload();
		m_VisualTilesDeath = std::nullopt;
	}
	if(m_VisualTilesFreeze.has_value())
	{
		m_VisualTilesFreeze->Unload();
		m_VisualTilesFreeze = std::nullopt;
	}
	if(m_VisualTilesUnfreeze.has_value())
	{
		m_VisualTilesUnfreeze->Unload();
		m_VisualTilesUnfreeze = std::nullopt;
	}
	if(m_VisualTilesDeepFreeze.has_value())
	{
		m_VisualTilesDeepFreeze->Unload();
		m_VisualTilesDeepFreeze = std::nullopt;
	}
	if(m_VisualTilesDeepUnfreeze.has_value())
	{
		m_VisualTilesDeepUnfreeze->Unload();
		m_VisualTilesDeepUnfreeze = std::nullopt;
	}
	if(m_VisualTilesStart.has_value())
	{
		m_VisualTilesStart->Unload();
		m_VisualTilesStart = std::nullopt;
	}
	if(m_VisualTilesFinish.has_value())
	{
		m_VisualTilesFinish->Unload();
		m_VisualTilesFinish = std::nullopt;
	}
	UnloadProceduralTexture();
}

void CRenderLayerEntityGame::RenderTileLayerWithTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params)
{
	const bool WallFill = ShouldRenderProceduralWallFill() && Params.m_EntityOverlayVal > 0;
	UpdateWallTilesetVisibility(WallFill);
	if(Params.m_RenderTileBorder)
		RenderKillTileBorder(Color.Multiply(GetDeathBorderColor()));
	RenderTileLayer(Color, Params);
	if(WallFill)
		RenderProceduralWallFills(Params);
	RenderSpecialEntityTileLayers(Params, Color, m_VisualTilesDeath, m_VisualTilesFreeze, m_VisualTilesUnfreeze, m_VisualTilesDeepFreeze, m_VisualTilesDeepUnfreeze, m_VisualTilesStart, m_VisualTilesFinish);
}

void CRenderLayerEntityGame::RenderTileLayerNoTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params)
{
	const int TileRenderFlags = ImmediateTileRenderFlags(Params, m_TileAndQuadBuffering);

	auto RenderFiltered = [&](ColorRGBA GroupColor, CRenderMap::FTileRenderFilter Filter) {
		if(GroupColor.a <= 0.0f)
			return;
		UseTexture(GetTexture());
		Graphics()->BlendNone();
		RenderMap()->RenderTilemap(m_pTiles, m_pLayerTilemap->m_Width, m_pLayerTilemap->m_Height, 32.0f, GroupColor, TileRenderFlags | LAYERRENDERFLAG_OPAQUE, Filter);
		Graphics()->BlendNormal();
		RenderMap()->RenderTilemap(m_pTiles, m_pLayerTilemap->m_Width, m_pLayerTilemap->m_Height, 32.0f, GroupColor, TileRenderFlags | LAYERRENDERFLAG_TRANSPARENT, Filter);
	};

	const bool WallFill = ShouldRenderProceduralWallFill() && Params.m_EntityOverlayVal > 0;
	RenderFiltered(Color, WallFill ? FilterBaseEntityAlphaTileNoWalls : FilterBaseEntityAlphaTile);
	if(WallFill)
		RenderProceduralWallFills(Params);

	if(Params.m_RenderTileBorder)
	{
		RenderMap()->RenderTileRectangle(-BorderRenderDistance, -BorderRenderDistance, m_pLayerTilemap->m_Width + 2 * BorderRenderDistance, m_pLayerTilemap->m_Height + 2 * BorderRenderDistance,
			TILE_AIR, TILE_DEATH, // display air inside, death outside
			32.0f, Color.Multiply(GetDeathBorderColor()), TileRenderFlags | LAYERRENDERFLAG_TRANSPARENT);
	}

	RenderSpecialEntityTilemap(Params, TileRenderFlags, Color);
}

ColorRGBA CRenderLayerEntityGame::GetDeathBorderColor() const
{
	// draw kill tiles outside the entity clipping rectangle
	// slow blinking to hint that it's not a part of the map
	float Seconds = time_get() / (float)time_freq();
	float Alpha = 0.3f + 0.35f * (1.f + std::sin(2.f * pi * Seconds / 3.f));
	return ColorRGBA(1.f, 1.f, 1.f, Alpha);
}

// FRONT
CRenderLayerEntityFront::CRenderLayerEntityFront(int GroupId, int LayerId, int Flags, CMapItemLayerTilemap *pLayerTilemap) :
	CRenderLayerEntityBase(GroupId, LayerId, Flags, pLayerTilemap) {}

int CRenderLayerEntityFront::GetDataIndex() const
{
	return m_pLayerTilemap->m_Front;
}

CMapLoadTask CRenderLayerEntityFront::Init()
{
	const std::optional<CClipRegion> LayerClip = m_LayerClip;
	CQmEntityOverlayBuildPlan Plan;
	co_await UploadTileData(m_VisualTiles, 0, false, false, [&](unsigned char Index, unsigned char Flags, int AngleRotate, unsigned int x, unsigned int y, int CurOverlay) {
		(void)Flags;
		(void)AngleRotate;
		(void)x;
		(void)y;
		(void)CurOverlay;
		Plan.Record(Index);
		return !IsSpecialEntityAlphaTile(Index);
	});
	m_LayerClip = LayerClip;
	for(auto Category = Plan.NextPresent(); Category != CQmEntityOverlayBuildPlan::NUM_CATEGORIES; Category = Plan.NextPresent(Category + 1))
	{
		std::optional<CTileLayerVisuals> *pVisuals = nullptr;
		switch(Category)
		{
		case CQmEntityOverlayBuildPlan::DEATH: pVisuals = &m_VisualTilesDeath; break;
		case CQmEntityOverlayBuildPlan::FREEZE: pVisuals = &m_VisualTilesFreeze; break;
		case CQmEntityOverlayBuildPlan::UNFREEZE: pVisuals = &m_VisualTilesUnfreeze; break;
		case CQmEntityOverlayBuildPlan::DEEP_FREEZE: pVisuals = &m_VisualTilesDeepFreeze; break;
		case CQmEntityOverlayBuildPlan::DEEP_UNFREEZE: pVisuals = &m_VisualTilesDeepUnfreeze; break;
		case CQmEntityOverlayBuildPlan::START: pVisuals = &m_VisualTilesStart; break;
		case CQmEntityOverlayBuildPlan::FINISH: pVisuals = &m_VisualTilesFinish; break;
		case CQmEntityOverlayBuildPlan::NUM_CATEGORIES: continue;
		}
		co_await UploadTileData(*pVisuals, 0, false, false, [Category](unsigned char Index, unsigned char Flags, int AngleRotate, unsigned int x, unsigned int y, int CurOverlay) {
			(void)Flags;
			(void)AngleRotate;
			(void)x;
			(void)y;
			(void)CurOverlay;
			return CQmEntityOverlayBuildPlan::Classify(Index) == Category;
		});
		m_LayerClip = LayerClip;
	}
	// 默认样式不构建；之后切到程序化样式时由首帧惰性补齐。
	if(QmEntityRenderStyleUsesProceduralFill(g_Config.m_QmEntityRenderStyle))
		BuildProceduralGrid();
}

void CRenderLayerEntityFront::Unload()
{
	CRenderLayerTile::Unload();
	if(m_VisualTilesDeath.has_value())
	{
		m_VisualTilesDeath->Unload();
		m_VisualTilesDeath = std::nullopt;
	}
	if(m_VisualTilesFreeze.has_value())
	{
		m_VisualTilesFreeze->Unload();
		m_VisualTilesFreeze = std::nullopt;
	}
	if(m_VisualTilesUnfreeze.has_value())
	{
		m_VisualTilesUnfreeze->Unload();
		m_VisualTilesUnfreeze = std::nullopt;
	}
	if(m_VisualTilesDeepFreeze.has_value())
	{
		m_VisualTilesDeepFreeze->Unload();
		m_VisualTilesDeepFreeze = std::nullopt;
	}
	if(m_VisualTilesDeepUnfreeze.has_value())
	{
		m_VisualTilesDeepUnfreeze->Unload();
		m_VisualTilesDeepUnfreeze = std::nullopt;
	}
	if(m_VisualTilesStart.has_value())
	{
		m_VisualTilesStart->Unload();
		m_VisualTilesStart = std::nullopt;
	}
	if(m_VisualTilesFinish.has_value())
	{
		m_VisualTilesFinish->Unload();
		m_VisualTilesFinish = std::nullopt;
	}
	UnloadProceduralTexture();
}

void CRenderLayerEntityFront::RenderTileLayerWithTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params)
{
	const bool WallFill = ShouldRenderProceduralWallFill() && Params.m_EntityOverlayVal > 0;
	UpdateWallTilesetVisibility(WallFill);
	RenderTileLayer(Color, Params);
	if(WallFill)
		RenderProceduralWallFills(Params);
	RenderSpecialEntityTileLayers(Params, Color, m_VisualTilesDeath, m_VisualTilesFreeze, m_VisualTilesUnfreeze, m_VisualTilesDeepFreeze, m_VisualTilesDeepUnfreeze, m_VisualTilesStart, m_VisualTilesFinish);
}

void CRenderLayerEntityFront::RenderTileLayerNoTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params)
{
	const int TileRenderFlags = ImmediateTileRenderFlags(Params, m_TileAndQuadBuffering);

	auto RenderFiltered = [&](ColorRGBA GroupColor, CRenderMap::FTileRenderFilter Filter) {
		if(GroupColor.a <= 0.0f)
			return;
		UseTexture(GetTexture());
		Graphics()->BlendNone();
		RenderMap()->RenderTilemap(m_pTiles, m_pLayerTilemap->m_Width, m_pLayerTilemap->m_Height, 32.0f, GroupColor, TileRenderFlags | LAYERRENDERFLAG_OPAQUE, Filter);
		Graphics()->BlendNormal();
		RenderMap()->RenderTilemap(m_pTiles, m_pLayerTilemap->m_Width, m_pLayerTilemap->m_Height, 32.0f, GroupColor, TileRenderFlags | LAYERRENDERFLAG_TRANSPARENT, Filter);
	};

	const bool WallFill = ShouldRenderProceduralWallFill() && Params.m_EntityOverlayVal > 0;
	RenderFiltered(Color, WallFill ? FilterBaseEntityAlphaTileNoWalls : FilterBaseEntityAlphaTile);
	if(WallFill)
		RenderProceduralWallFills(Params);
	RenderSpecialEntityTilemap(Params, TileRenderFlags, Color);
}

// TELE
CRenderLayerEntityTele::CRenderLayerEntityTele(int GroupId, int LayerId, int Flags, CMapItemLayerTilemap *pLayerTilemap) :
	CRenderLayerEntityBase(GroupId, LayerId, Flags, pLayerTilemap) {}

int CRenderLayerEntityTele::GetDataIndex() const
{
	return m_pLayerTilemap->m_Tele;
}

CMapLoadTask CRenderLayerEntityTele::Init()
{
	if(!m_pTeleTiles)
		co_return;
	m_CheckpointInitialized = false;

	const std::optional<CClipRegion> LayerClip = m_LayerClip;
	auto IsCheckpointTile = [&](unsigned int x, unsigned int y) {
		return IsTeleCheckpointAlphaTile(m_pTeleTiles[y * m_pLayerTilemap->m_Width + x].m_Type);
	};

	co_await UploadTileData(m_VisualTiles, 0, false, false, [&](unsigned char Index, unsigned char Flags, int AngleRotate, unsigned int x, unsigned int y, int CurOverlay) {
		(void)Index;
		(void)Flags;
		(void)AngleRotate;
		(void)CurOverlay;
		return !IsCheckpointTile(x, y);
	});
	m_LayerClip = LayerClip;
	co_await UploadTileData(m_VisualCheckpointTiles, 0, false, false, [&](unsigned char Index, unsigned char Flags, int AngleRotate, unsigned int x, unsigned int y, int CurOverlay) {
		(void)Index;
		(void)Flags;
		(void)AngleRotate;
		(void)CurOverlay;
		return IsCheckpointTile(x, y);
	});
	m_LayerClip = LayerClip;
	co_await UploadTileData(m_VisualTeleNumbers, 1, false, false, [&](unsigned char Index, unsigned char Flags, int AngleRotate, unsigned int x, unsigned int y, int CurOverlay) {
		(void)Index;
		(void)Flags;
		(void)AngleRotate;
		(void)CurOverlay;
		return !IsCheckpointTile(x, y);
	});
	m_LayerClip = LayerClip;
	co_await UploadTileData(m_VisualCheckpointNumbers, 1, false, false, [&](unsigned char Index, unsigned char Flags, int AngleRotate, unsigned int x, unsigned int y, int CurOverlay) {
		(void)Index;
		(void)Flags;
		(void)AngleRotate;
		(void)CurOverlay;
		return IsCheckpointTile(x, y);
	});
	m_LayerClip = LayerClip;
}

bool CRenderLayerEntityTele::InitTileData()
{
	m_pTeleTiles = GetData<CTeleTile>();
	return m_pTeleTiles != nullptr;
}

void CRenderLayerEntityTele::Unload()
{
	CRenderLayerTile::Unload();
	if(m_GlyphSdf.IsValid())
		Graphics()->UnloadTexture(&m_GlyphSdf);
	m_GlyphSdfRevision.reset();
	if(m_VisualTeleNumbers.has_value())
	{
		m_VisualTeleNumbers->Unload();
		m_VisualTeleNumbers = std::nullopt;
	}
	if(m_VisualCheckpointTiles.has_value())
	{
		m_VisualCheckpointTiles->Unload();
		m_VisualCheckpointTiles = std::nullopt;
	}
	if(m_VisualCheckpointNumbers.has_value())
	{
		m_VisualCheckpointNumbers->Unload();
		m_VisualCheckpointNumbers = std::nullopt;
	}
}

bool CRenderLayerEntityTele::PrepareGlyphSdf()
{
	const uint64_t Revision = TextRender()->GlyphAtlasRevision();
	if(m_GlyphSdfRevision == Revision)
	{
		if(!m_GlyphSdf.IsValid() || m_GlyphSdf.IsNullTexture())
			return false;
		if(Graphics()->IsTextureHandleAllocated(m_GlyphSdf))
			return true;
	}
	if(m_GlyphSdf.IsValid())
		Graphics()->UnloadTexture(&m_GlyphSdf);
	m_GlyphSdfRevision = Revision;

	constexpr int AtlasSize = TELE_GLYPH_COLUMNS * TELE_GLYPH_CELL;
	static_assert(sizeof(TELE_GLYPHS) - 1 <= TELE_GLYPH_COLUMNS * TELE_GLYPH_COLUMNS);
	CImageInfo Image;
	Image.m_Width = AtlasSize;
	Image.m_Height = AtlasSize;
	Image.m_Format = CImageInfo::FORMAT_RGBA;
	Image.m_pData = static_cast<uint8_t *>(calloc(AtlasSize * AtlasSize, 4));
	if(!Image.m_pData)
		return false;

	for(size_t Index = 0; Index < m_aGlyphSizes.size(); ++Index)
	{
		std::array<unsigned char, TELE_GLYPH_CELL * TELE_GLYPH_CELL> aPixels{};
		ivec2 Size;
		if(!TextRender()->RasterizeGlyphSdf(TELE_GLYPHS[Index], 40, aPixels.data(), TELE_GLYPH_CELL, Size))
		{
			Image.Free();
			return false;
		}
		m_aGlyphSizes[Index] = Size;
		const size_t Offset = Index / TELE_GLYPH_COLUMNS * TELE_GLYPH_CELL * AtlasSize + Index % TELE_GLYPH_COLUMNS * TELE_GLYPH_CELL;
		for(int Row = 0; Row < Size.y; ++Row)
			for(int Column = 0; Column < Size.x; ++Column)
				Image.m_pData[(Offset + Row * AtlasSize + Column) * 4] = aPixels[Row * TELE_GLYPH_CELL + Column];
	}
	m_GlyphSdf = Graphics()->LoadTextureRawMove(Image, IGraphics::TEXLOAD_NO_MIPMAPS, "tele-glyph-sdf");
	return m_GlyphSdf.IsValid() && !m_GlyphSdf.IsNullTexture();
}

bool CRenderLayerEntityTele::DrawGlyphSdfLabel(const char *pLabel, vec2 Center, float FontSize, float PixelSize, ColorRGBA Color)
{
	constexpr float Spread = 8.0f;
	constexpr float Gap = 3.0f;
	constexpr float SpaceWidth = 10.0f;
	constexpr float AtlasSize = TELE_GLYPH_COLUMNS * TELE_GLYPH_CELL;
	float Width = 0.0f;
	for(const char *pChar = pLabel; *pChar; ++pChar)
	{
		if(*pChar == ' ')
		{
			Width += SpaceWidth;
			continue;
		}
		const char *pGlyph = std::strchr(TELE_GLYPHS, *pChar);
		if(!pGlyph)
			return false;
		Width += m_aGlyphSizes[pGlyph - TELE_GLYPHS].x - Spread * 2.0f + Gap;
	}
	Width -= Gap;
	if(Width <= 0.0f)
		return false;
	const float Scale = std::min(FontSize / 40.0f, 26.0f / Width);
	float Left = Center.x - Width * Scale * 0.5f;
	Graphics()->TextureSet(m_GlyphSdf);
	for(const char *pChar = pLabel; *pChar; ++pChar)
	{
		if(*pChar == ' ')
		{
			Left += SpaceWidth * Scale;
			continue;
		}
		const size_t Index = std::strchr(TELE_GLYPHS, *pChar) - TELE_GLYPHS;
		const ivec2 Size = m_aGlyphSizes[Index];
		const float U = (Index % TELE_GLYPH_COLUMNS * TELE_GLYPH_CELL + Size.x * 0.5f) / AtlasSize;
		const float V = (Index / TELE_GLYPH_COLUMNS * TELE_GLYPH_CELL + Size.y * 0.5f) / AtlasSize;
		const float GlyphWidth = Size.x * Scale;
		const float GlyphHeight = Size.y * Scale;
		IGraphics::SRoundedRectSdfParams Glyph;
		Glyph.m_Rect = vec4(Left - Spread * Scale, Center.y - GlyphHeight * 0.5f, GlyphWidth, GlyphHeight);
		Glyph.m_FillColor = vec4(Color.r, Color.g, Color.b, Color.a);
		Glyph.m_Params.y = PixelSize;
		Glyph.m_TextureParams0 = vec4(2.0f, 1.0f / (AtlasSize * Scale), 1.0f / (AtlasSize * Scale), U);
		Glyph.m_TextureParams1 = vec4(V, 1.0f, 2.0f * Spread / AtlasSize, 0.0f);
		Graphics()->RenderRoundedRectSdf(Glyph);
		Left += (Size.x - Spread * 2.0f + Gap) * Scale;
	}
	Graphics()->TextureClear();
	return true;
}

bool CRenderLayerEntityTele::RenderTileLayerProcedural(const CRenderLayerParams &Params)
{
	if(!QmEntityRenderStyleUsesProceduralFill(g_Config.m_QmEntityRenderStyle))
		return false;
	if(m_pTeleTiles == nullptr)
		return true;

	const float TeleAlpha = QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayTeleAlpha);
	const float CheckpointAlpha = QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayTeleCheckpointAlpha);
	if(TeleAlpha <= 0.0f && CheckpointAlpha <= 0.0f)
		return true;

	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const auto Range = MapRenderScreen::TileRange(ScreenX0, ScreenY0, ScreenX1, ScreenY1, 32.0f, MapRenderScreen::ETileRangeMode::IMMEDIATE);
	if(!Range)
		return true;
	const int Width = m_pLayerTilemap->m_Width;
	const int StartX = std::max(Range->m_X0, 0);
	const int StartY = std::max(Range->m_Y0, 0);
	const int EndX = std::min(Range->m_X1, Width);
	const int EndY = std::min(Range->m_Y1, m_pLayerTilemap->m_Height);

	if(!m_CheckpointInitialized)
	{
		m_CheckpointInitialized = true;
		m_LastCheckpoint = Params.m_EntityCheckpoint;
		m_CheckpointChangeTime = Params.m_EntityTime - 1.0f;
	}
	else if(Params.m_EntityCheckpoint != m_LastCheckpoint)
	{
		m_LastCheckpoint = Params.m_EntityCheckpoint;
		m_CheckpointChangeTime = Params.m_EntityTime;
	}
	const float PassedTransition = std::clamp((Params.m_EntityTime - m_CheckpointChangeTime) / 0.4f, 0.0f, 1.0f);
	const bool CustomOutline = g_Config.m_QmOutline && g_Config.m_QmOutlineTele;
	const ColorRGBA OutlineColor = color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmOutlineColorTele));
	const float OutlineOpacity = std::clamp(g_Config.m_QmOutlineAlpha / 100.0f, 0.0f, 1.0f);
	const float OutlineWidth = CustomOutline ? std::clamp((float)g_Config.m_QmOutlineWidthTele, 1.0f, 16.0f) : 2.0f;
	const bool Sdf = Graphics()->HasRoundedRectSdf();
	const float PixelSize = (ScreenX1 - ScreenX0) / std::max(Graphics()->ScreenWidth(), 1);
	auto *pTextRender = TextRender();
	const int TextOverlayLimit = std::max(g_Config.m_GfxTextOverlay, 1);
	const bool DrawLabels = pTextRender != nullptr && (ScreenX1 - ScreenX0) / 32.0f <= Graphics()->ScreenWidth() / TextOverlayLimit &&
				(ScreenY1 - ScreenY0) / 32.0f <= Graphics()->ScreenHeight() / TextOverlayLimit;
	const bool GlyphSdf = DrawLabels && Sdf && Graphics()->HasRoundedRectSdfTexture() && PrepareGlyphSdf();
	const ColorRGBA PreviousTextColor = DrawLabels ? pTextRender->GetTextColor() : ColorRGBA();
	const ColorRGBA PreviousOutlineColor = DrawLabels ? pTextRender->GetTextOutlineColor() : ColorRGBA();
	Graphics()->TextureClear();
	Graphics()->BlendNormal();

	for(int Y = StartY; Y < EndY; ++Y)
	{
		for(int X = StartX; X < EndX; ++X)
		{
			const CTeleTile &Tile = m_pTeleTiles[(size_t)Y * Width + X];
			const char *pMark;
			unsigned AccentRgb;
			switch(Tile.m_Type)
			{
			case TILE_TELEIN:
				pMark = "IN";
				AccentRgb = 0x66D5F4;
				break;
			case TILE_TELEINEVIL:
				pMark = "IN!";
				AccentRgb = 0xFF9385;
				break;
			case TILE_TELEOUT:
				pMark = "OUT";
				AccentRgb = 0x84E3A8;
				break;
			case TILE_TELEINWEAPON:
				pMark = "W";
				AccentRgb = 0xFFD47D;
				break;
			case TILE_TELEINHOOK:
				pMark = "H";
				AccentRgb = 0xA6AAFF;
				break;
			case TILE_TELECHECK:
				pMark = "CP";
				AccentRgb = 0xFFCE7D;
				break;
			case TILE_TELECHECKOUT:
				pMark = "CP OUT";
				AccentRgb = 0x87E5B1;
				break;
			case TILE_TELECHECKIN:
				pMark = "CP IN";
				AccentRgb = 0x86BFFF;
				break;
			case TILE_TELECHECKINEVIL:
				pMark = "CP IN!";
				AccentRgb = 0xFFA465;
				break;
			default: continue;
			}
			const bool NumberedCheckpoint = IsTeleCheckpointAlphaTile(Tile.m_Type);
			const bool Checkpoint = NumberedCheckpoint || Tile.m_Type == TILE_TELECHECKIN || Tile.m_Type == TILE_TELECHECKINEVIL;
			const float Alpha = Checkpoint ? CheckpointAlpha : TeleAlpha;
			if(Alpha <= 0.0f)
				continue;
			ColorRGBA Accent(AccentRgb, false);
			Accent.a = Alpha;
			if(NumberedCheckpoint && g_Config.m_QmEntityCheckpointLink)
			{
				const auto State = QmEntityCheckpointState(Tile.m_Number, Params.m_EntityCheckpoint);
				Accent = QmEntityCheckpointTint(State, Accent, Tile.m_Number == m_LastCheckpoint ? PassedTransition : 1.0f);
			}
			const ColorRGBA Fill(Accent.r * 0.28f, Accent.g * 0.28f, Accent.b * 0.28f, Alpha * 0.78f);
			ColorRGBA Border = CustomOutline ? OutlineColor : Accent;
			Border.a = Accent.a * (CustomOutline ? OutlineOpacity : 0.95f);
			const float Left = X * 32.0f;
			const float Top = Y * 32.0f;
			constexpr float Radius = 6.0f;
			if(Sdf)
			{
				IGraphics::SRoundedRectSdfParams Rect;
				Rect.m_Rect = vec4(Left, Top, 32.0f, 32.0f);
				Rect.m_CornerRadii = vec4(Radius, Radius, Radius, Radius);
				Rect.m_FillColor = vec4(Fill.r, Fill.g, Fill.b, Fill.a);
				Rect.m_BorderColor = vec4(Border.r, Border.g, Border.b, Border.a);
				Rect.m_Params = vec4(Border.a > 0.0f ? OutlineWidth : 0.0f, PixelSize, PixelSize * 2.0f, 0.0f);
				Graphics()->RenderRoundedRectSdf(Rect);
			}
			else
			{
				Graphics()->DrawRect(Left, Top, 32.0f, 32.0f, Fill, IGraphics::CORNER_ALL, Radius);
				if(Border.a > 0.0f)
				{
					Graphics()->QuadsBegin();
					QmEntityDrawCellOutline(Graphics(), Left, Top, true, true, true, true, 15, 15, 0, OutlineWidth, 0.0f, 0.0f, Border);
					Graphics()->QuadsEnd();
				}
			}
			if(!DrawLabels)
				continue;
			const bool ShowNumber = Params.m_RenderText && Tile.m_Number != 0 && IsTeleTileNumberUsedAny(Tile.m_Type);
			auto DrawLabel = [&](const char *pLabel, float CenterY, float FontSize, ColorRGBA TextColor) {
				if(GlyphSdf && DrawGlyphSdfLabel(pLabel, vec2(Left + 16.0f, Top + CenterY), FontSize, PixelSize, TextColor))
					return;
				const float TextWidth = pTextRender->TextWidth(FontSize, pLabel);
				const float Fit = TextWidth > 0.0f ? std::min(1.0f, 26.0f / TextWidth) : 1.0f;
				pTextRender->TextColor(TextColor);
				pTextRender->TextOutlineColor(ColorRGBA(0.0f, 0.0f, 0.0f, Alpha * 0.65f));
				pTextRender->Text(Left + 16.0f - TextWidth * Fit * 0.5f, Top + CenterY - FontSize * Fit * 0.5f, FontSize * Fit, pLabel);
			};
			DrawLabel(pMark, ShowNumber ? 9.0f : 16.0f, 9.0f, Accent);
			if(ShowNumber)
			{
				char aNumber[4];
				str_format(aNumber, sizeof(aNumber), "%u", (unsigned)Tile.m_Number);
				DrawLabel(aNumber, 21.0f, 15.0f, ColorRGBA(1.0f, 1.0f, 1.0f, Alpha));
			}
		}
	}
	if(DrawLabels)
	{
		pTextRender->TextColor(PreviousTextColor);
		pTextRender->TextOutlineColor(PreviousOutlineColor);
	}
	return true;
}

void CRenderLayerEntityTele::RenderTileLayerWithTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params)
{
	(void)Color;
	const float TeleAlpha = QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayTeleAlpha);
	const ColorRGBA TeleColor(1.0f, 1.0f, 1.0f, TeleAlpha);
	const float CheckpointAlpha = QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayTeleCheckpointAlpha);
	const ColorRGBA CheckpointColor(1.0f, 1.0f, 1.0f, CheckpointAlpha);
	if(TeleAlpha > 0.0f)
		RenderTileLayer(TeleColor, Params);
	if(CheckpointAlpha > 0.0f && m_VisualCheckpointTiles.has_value())
		RenderTileLayer(CheckpointColor, Params, &QmCheckedOptional(m_VisualCheckpointTiles));
	if(Params.m_RenderText && BindTileNumberTexture(*Graphics(), m_pMapImages->GetOverlayCenter()))
	{
		if(TeleAlpha > 0.0f && m_VisualTeleNumbers.has_value())
			RenderTileLayer(TeleColor, Params, &QmCheckedOptional(m_VisualTeleNumbers));
		if(CheckpointAlpha > 0.0f && m_VisualCheckpointNumbers.has_value())
			RenderTileLayer(CheckpointColor, Params, &QmCheckedOptional(m_VisualCheckpointNumbers));
	}
}

void CRenderLayerEntityTele::RenderTileLayerNoTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params)
{
	(void)Color;
	const float TeleAlpha = QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayTeleAlpha);
	const ColorRGBA TeleColor(1.0f, 1.0f, 1.0f, TeleAlpha);
	const float CheckpointAlpha = QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayTeleCheckpointAlpha);
	const ColorRGBA CheckpointColor(1.0f, 1.0f, 1.0f, CheckpointAlpha);
	const int TileRenderFlags = ImmediateTileRenderFlags(Params, m_TileAndQuadBuffering);

	auto RenderFiltered = [&](ColorRGBA GroupColor, CRenderMap::FTileRenderFilter Filter) {
		if(GroupColor.a <= 0.0f)
			return;
		RenderMap()->RenderTelemap(m_pTeleTiles, m_pLayerTilemap->m_Width, m_pLayerTilemap->m_Height, 32.0f, GroupColor, TileRenderFlags | LAYERRENDERFLAG_TRANSPARENT, Filter);
	};

	RenderFiltered(TeleColor, FilterBaseTeleAlphaTile);
	RenderFiltered(CheckpointColor, FilterCheckpointTeleAlphaTile);

	int OverlayRenderFlags = (Params.m_RenderText ? OVERLAYRENDERFLAG_TEXT : 0) | (Params.m_RenderInvalidTiles ? OVERLAYRENDERFLAG_EDITOR : 0);
	if(TeleAlpha > 0.0f)
		RenderMap()->RenderTeleOverlay(m_pTeleTiles, m_pLayerTilemap->m_Width, m_pLayerTilemap->m_Height, 32.0f, OverlayRenderFlags, TeleColor.a, FilterBaseTeleAlphaTile);
	if(CheckpointAlpha > 0.0f)
		RenderMap()->RenderTeleOverlay(m_pTeleTiles, m_pLayerTilemap->m_Width, m_pLayerTilemap->m_Height, 32.0f, OverlayRenderFlags, CheckpointColor.a, FilterCheckpointTeleAlphaTile);
}

void CRenderLayerEntityTele::GetTileData(unsigned char *pIndex, unsigned char *pFlags, int *pAngleRotate, unsigned int x, unsigned int y, int CurOverlay) const
{
	*pIndex = m_pTeleTiles[y * m_pLayerTilemap->m_Width + x].m_Type;
	*pFlags = 0;
	if(CurOverlay == 1)
	{
		if(IsTeleTileNumberUsedAny(*pIndex))
			*pIndex = m_pTeleTiles[y * m_pLayerTilemap->m_Width + x].m_Number;
		else
			*pIndex = 0;
	}
}

// SPEEDUP
CRenderLayerEntitySpeedup::CRenderLayerEntitySpeedup(int GroupId, int LayerId, int Flags, CMapItemLayerTilemap *pLayerTilemap) :
	CRenderLayerEntityBase(GroupId, LayerId, Flags, pLayerTilemap) {}

IGraphics::CTextureHandle CRenderLayerEntitySpeedup::GetTexture() const
{
	return m_pMapImages->GetSpeedupArrow();
}

int CRenderLayerEntitySpeedup::GetDataIndex() const
{
	return m_pLayerTilemap->m_Speedup;
}

CMapLoadTask CRenderLayerEntitySpeedup::Init()
{
	co_await UploadTileData(m_VisualTiles, 0, true);
	co_await UploadTileData(m_VisualForce, 1, false);
	co_await UploadTileData(m_VisualMaxSpeed, 2, false);
}

bool CRenderLayerEntitySpeedup::InitTileData()
{
	m_pSpeedupTiles = GetData<CSpeedupTile>();
	return m_pSpeedupTiles != nullptr;
}

void CRenderLayerEntitySpeedup::Unload()
{
	CRenderLayerTile::Unload();
	if(m_VisualForce.has_value())
	{
		m_VisualForce->Unload();
		m_VisualForce = std::nullopt;
	}
	if(m_VisualMaxSpeed.has_value())
	{
		m_VisualMaxSpeed->Unload();
		m_VisualMaxSpeed = std::nullopt;
	}
}

void CRenderLayerEntitySpeedup::GetTileData(unsigned char *pIndex, unsigned char *pFlags, int *pAngleRotate, unsigned int x, unsigned int y, int CurOverlay) const
{
	*pIndex = m_pSpeedupTiles[y * m_pLayerTilemap->m_Width + x].m_Type;
	unsigned char Force = m_pSpeedupTiles[y * m_pLayerTilemap->m_Width + x].m_Force;
	unsigned char MaxSpeed = m_pSpeedupTiles[y * m_pLayerTilemap->m_Width + x].m_MaxSpeed;
	*pFlags = 0;
	*pAngleRotate = m_pSpeedupTiles[y * m_pLayerTilemap->m_Width + x].m_Angle;
	if((Force == 0 && *pIndex == TILE_SPEED_BOOST_OLD) || (Force == 0 && MaxSpeed == 0 && *pIndex == TILE_SPEED_BOOST) || !IsValidSpeedupTile(*pIndex))
		*pIndex = 0;
	else if(CurOverlay == 1)
		*pIndex = Force;
	else if(CurOverlay == 2)
		*pIndex = MaxSpeed;
}

void CRenderLayerEntitySpeedup::RenderTileLayerWithTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params)
{
	// draw arrow -- clamp to the edge of the arrow image
	Graphics()->WrapClamp();
	UseTexture(GetTexture());
	RenderTileLayer(Color, Params);
	Graphics()->WrapNormal();

	const bool SdfDigits = QmEntityRenderStyleUsesProceduralFill(g_Config.m_QmEntityRenderStyle) && Params.m_RenderText && Graphics()->HasProceduralEntityBatch() && m_pSpeedupTiles != nullptr;
	if(SdfDigits)
	{
		SQmEntityBatchPalette Palette;
		Palette.m_aDigits[0] = ColorRGBA(1.0f, 1.0f, 1.0f, Color.a);
		float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
		Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
		const auto Range = MapRenderScreen::TileRange(ScreenX0, ScreenY0, ScreenX1, ScreenY1, 32.0f, MapRenderScreen::ETileRangeMode::IMMEDIATE);
		if(Range && Palette.m_aDigits[0].a > 0.0f)
		{
			const int Width = m_pLayerTilemap->m_Width;
			const int Height = m_pLayerTilemap->m_Height;
			const int StartX = std::max(Range->m_X0, 0);
			const int StartY = std::max(Range->m_Y0, 0);
			const int EndX = std::min(Range->m_X1, Width);
			const int EndY = std::min(Range->m_Y1, Height);
			for(int Y = StartY; Y < EndY; ++Y)
			{
				for(int X = StartX; X < EndX; ++X)
				{
					const CSpeedupTile &Tile = m_pSpeedupTiles[(size_t)Y * Width + X];
					if(Tile.m_Force > 0)
						RenderSdfDigits(Tile.m_Force, X * 32.0f + 16.0f, Y * 32.0f + 24.0f, 11.0f, 0, Params);
					if(Tile.m_MaxSpeed > 0)
						RenderSdfDigits(Tile.m_MaxSpeed, X * 32.0f + 16.0f, Y * 32.0f + 8.0f, 11.0f, 0, Params);
				}
			}
		}
		FlushProceduralEntityBatch(Params, Palette);
	}
	else if(Params.m_RenderText)
	{
		if(BindTileNumberTexture(*Graphics(), m_pMapImages->GetOverlayBottom()))
			RenderTileLayer(Color, Params, &QmCheckedOptional(m_VisualForce));
		if(BindTileNumberTexture(*Graphics(), m_pMapImages->GetOverlayTop()))
			RenderTileLayer(Color, Params, &QmCheckedOptional(m_VisualMaxSpeed));
	}
}

void CRenderLayerEntitySpeedup::RenderTileLayerNoTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params)
{
	int OverlayRenderFlags = (Params.m_RenderText ? OVERLAYRENDERFLAG_TEXT : 0) | (Params.m_RenderInvalidTiles ? OVERLAYRENDERFLAG_EDITOR : 0);
	RenderMap()->RenderSpeedupOverlay(m_pSpeedupTiles, m_pLayerTilemap->m_Width, m_pLayerTilemap->m_Height, 32.0f, OverlayRenderFlags, Color.a);
}

// SWITCH
CRenderLayerEntitySwitch::CRenderLayerEntitySwitch(int GroupId, int LayerId, int Flags, CMapItemLayerTilemap *pLayerTilemap) :
	CRenderLayerEntityBase(GroupId, LayerId, Flags, pLayerTilemap) {}

IGraphics::CTextureHandle CRenderLayerEntitySwitch::GetTexture() const
{
	return m_pMapImages->GetEntities(MAP_IMAGE_ENTITY_LAYER_TYPE_SWITCH);
}

int CRenderLayerEntitySwitch::GetDataIndex() const
{
	return m_pLayerTilemap->m_Switch;
}

CMapLoadTask CRenderLayerEntitySwitch::Init()
{
	const std::optional<CClipRegion> LayerClip = m_LayerClip;
	CQmEntityOverlayBuildPlan Plan;
	auto BaseFilter = [this, &Plan](unsigned char Index, unsigned char Flags, int AngleRotate, unsigned int x, unsigned int y, int CurOverlay) {
		(void)Index;
		(void)Flags;
		(void)AngleRotate;
		(void)CurOverlay;
		const unsigned char Type = m_pSwitchTiles[y * m_pLayerTilemap->m_Width + x].m_Type;
		Plan.Record(Type, false);
		return !IsSpecialSwitchAlphaTile(Type);
	};

	auto NumberFilter = [this](unsigned char Index, unsigned char Flags, int AngleRotate, unsigned int x, unsigned int y, int CurOverlay) {
		(void)Index;
		(void)Flags;
		(void)AngleRotate;
		(void)CurOverlay;
		const unsigned char Type = m_pSwitchTiles[y * m_pLayerTilemap->m_Width + x].m_Type;
		return IsSwitchTileNumberUsed(Type);
	};

	auto DelayFilter = [this](unsigned char Index, unsigned char Flags, int AngleRotate, unsigned int x, unsigned int y, int CurOverlay) {
		(void)Index;
		(void)Flags;
		(void)AngleRotate;
		(void)CurOverlay;
		const unsigned char Type = m_pSwitchTiles[y * m_pLayerTilemap->m_Width + x].m_Type;
		return IsSwitchTileDelayUsed(Type);
	};

	co_await UploadTileData(m_VisualTiles, 0, false, false, BaseFilter);
	m_LayerClip = LayerClip;
	co_await UploadTileData(m_VisualSwitchNumberTop, 1, false, false, NumberFilter);
	m_LayerClip = LayerClip;
	co_await UploadTileData(m_VisualSwitchNumberBottom, 2, false, false, DelayFilter);
	m_LayerClip = LayerClip;
	for(auto Category = Plan.NextPresent(); Category != CQmEntityOverlayBuildPlan::NUM_CATEGORIES; Category = Plan.NextPresent(Category + 1))
	{
		std::optional<CTileLayerVisuals> *pVisuals = nullptr;
		switch(Category)
		{
		case CQmEntityOverlayBuildPlan::FREEZE: pVisuals = &m_VisualTilesFreeze; break;
		case CQmEntityOverlayBuildPlan::UNFREEZE: pVisuals = &m_VisualTilesUnfreeze; break;
		case CQmEntityOverlayBuildPlan::DEEP_FREEZE: pVisuals = &m_VisualTilesDeepFreeze; break;
		case CQmEntityOverlayBuildPlan::DEEP_UNFREEZE: pVisuals = &m_VisualTilesDeepUnfreeze; break;
		case CQmEntityOverlayBuildPlan::DEATH:
		case CQmEntityOverlayBuildPlan::START:
		case CQmEntityOverlayBuildPlan::FINISH:
		case CQmEntityOverlayBuildPlan::NUM_CATEGORIES: continue;
		}
		co_await UploadTileData(*pVisuals, 0, false, false, [this, Category](unsigned char Index, unsigned char Flags, int AngleRotate, unsigned int x, unsigned int y, int CurOverlay) {
			(void)Index;
			(void)Flags;
			(void)AngleRotate;
			(void)CurOverlay;
			const unsigned char Type = m_pSwitchTiles[y * m_pLayerTilemap->m_Width + x].m_Type;
			return CQmEntityOverlayBuildPlan::Classify(Type) == Category;
		});
		m_LayerClip = LayerClip;
	}
}

bool CRenderLayerEntitySwitch::InitTileData()
{
	m_pSwitchTiles = GetData<CSwitchTile>();
	return m_pSwitchTiles != nullptr;
}

void CRenderLayerEntitySwitch::Unload()
{
	CRenderLayerTile::Unload();
	if(m_VisualSwitchNumberTop.has_value())
	{
		m_VisualSwitchNumberTop->Unload();
		m_VisualSwitchNumberTop = std::nullopt;
	}
	if(m_VisualSwitchNumberBottom.has_value())
	{
		m_VisualSwitchNumberBottom->Unload();
		m_VisualSwitchNumberBottom = std::nullopt;
	}
	if(m_VisualTilesFreeze.has_value())
	{
		m_VisualTilesFreeze->Unload();
		m_VisualTilesFreeze = std::nullopt;
	}
	if(m_VisualTilesUnfreeze.has_value())
	{
		m_VisualTilesUnfreeze->Unload();
		m_VisualTilesUnfreeze = std::nullopt;
	}
	if(m_VisualTilesDeepFreeze.has_value())
	{
		m_VisualTilesDeepFreeze->Unload();
		m_VisualTilesDeepFreeze = std::nullopt;
	}
	if(m_VisualTilesDeepUnfreeze.has_value())
	{
		m_VisualTilesDeepUnfreeze->Unload();
		m_VisualTilesDeepUnfreeze = std::nullopt;
	}
}

void CRenderLayerEntitySwitch::GetTileData(unsigned char *pIndex, unsigned char *pFlags, int *pAngleRotate, unsigned int x, unsigned int y, int CurOverlay) const
{
	if(!m_pSwitchTiles)
	{
		*pIndex = 0;
		*pFlags = 0;
		return;
	}

	*pFlags = 0;
	const CSwitchTile &Tile = m_pSwitchTiles[y * m_pLayerTilemap->m_Width + x];
	*pIndex = Tile.m_Type;
	if(CurOverlay == 0)
	{
		*pFlags = Tile.m_Flags;
		if(*pIndex == TILE_SWITCHTIMEDOPEN)
			*pIndex = 8;
	}
	else if(CurOverlay == 1)
	{
		*pIndex = Tile.m_Number;
	}
	else if(CurOverlay == 2)
	{
		*pIndex = Tile.m_Delay;
	}
}

void CRenderLayerEntitySwitch::RenderTileLayerWithTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params)
{
	(void)Color;
	if(!m_pSwitchTiles)
		return;

	const float SwitchAlpha = QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlaySwitchAlpha);
	const ColorRGBA SwitchColor(1.0f, 1.0f, 1.0f, SwitchAlpha);
	if(SwitchAlpha > 0.0f)
		RenderTileLayer(SwitchColor, Params);

	auto RenderFiltered = [&](std::optional<CTileLayerVisuals> &Visuals, float Alpha) {
		if(!Visuals.has_value() || Alpha <= 0.0f)
			return;
		RenderTileLayer(ColorRGBA(1.0f, 1.0f, 1.0f, Alpha), Params, &QmCheckedOptional(Visuals));
	};

	RenderFiltered(m_VisualTilesFreeze, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayFreezeAlpha));
	RenderFiltered(m_VisualTilesUnfreeze, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayUnfreezeAlpha));
	RenderFiltered(m_VisualTilesDeepFreeze, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayDeepFreezeAlpha));
	RenderFiltered(m_VisualTilesDeepUnfreeze, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayDeepUnfreezeAlpha));

	const bool SdfDigits = QmEntityRenderStyleUsesProceduralFill(g_Config.m_QmEntityRenderStyle) && Params.m_RenderText && Graphics()->HasProceduralEntityBatch();
	if(SdfDigits)
	{
		SQmEntityBatchPalette Palette;
		Palette.m_aDigits[0] = ColorRGBA(1.0f, 1.0f, 1.0f, SwitchAlpha);
		float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
		Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
		const auto Range = MapRenderScreen::TileRange(ScreenX0, ScreenY0, ScreenX1, ScreenY1, 32.0f, MapRenderScreen::ETileRangeMode::IMMEDIATE);
		if(Range && Palette.m_aDigits[0].a > 0.0f)
		{
			const int Width = m_pLayerTilemap->m_Width;
			const int Height = m_pLayerTilemap->m_Height;
			const int StartX = std::max(Range->m_X0, 0);
			const int StartY = std::max(Range->m_Y0, 0);
			const int EndX = std::min(Range->m_X1, Width);
			const int EndY = std::min(Range->m_Y1, Height);
			for(int Y = StartY; Y < EndY; ++Y)
			{
				for(int X = StartX; X < EndX; ++X)
				{
					const CSwitchTile &Tile = m_pSwitchTiles[(size_t)Y * Width + X];
					if(IsSwitchTileNumberUsed(Tile.m_Type) && Tile.m_Number > 0)
						RenderSdfDigits(Tile.m_Number, X * 32.0f + 16.0f, Y * 32.0f + 8.0f, 11.0f, 0, Params);
					if(IsSwitchTileDelayUsed(Tile.m_Type) && Tile.m_Delay > 0)
						RenderSdfDigits(Tile.m_Delay, X * 32.0f + 16.0f, Y * 32.0f + 24.0f, 11.0f, 0, Params);
				}
			}
		}
		FlushProceduralEntityBatch(Params, Palette);
	}
	else if(SwitchAlpha > 0.0f && Params.m_RenderText && m_pMapImages && m_VisualSwitchNumberTop.has_value() && m_VisualSwitchNumberBottom.has_value())
	{
		if(BindTileNumberTexture(*Graphics(), m_pMapImages->GetOverlayTop()))
			RenderTileLayer(SwitchColor, Params, &QmCheckedOptional(m_VisualSwitchNumberTop));
		if(BindTileNumberTexture(*Graphics(), m_pMapImages->GetOverlayBottom()))
			RenderTileLayer(SwitchColor, Params, &QmCheckedOptional(m_VisualSwitchNumberBottom));
	}
}

void CRenderLayerEntitySwitch::RenderTileLayerNoTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params)
{
	(void)Color;
	if(!m_pSwitchTiles)
		return;

	const int TileRenderFlags = ImmediateTileRenderFlags(Params, m_TileAndQuadBuffering);

	auto RenderFiltered = [&](ColorRGBA GroupColor, CRenderMap::FTileRenderFilter Filter) {
		if(GroupColor.a <= 0.0f)
			return;
		RenderMap()->RenderSwitchmap(m_pSwitchTiles, m_pLayerTilemap->m_Width, m_pLayerTilemap->m_Height, 32.0f, GroupColor, TileRenderFlags | LAYERRENDERFLAG_TRANSPARENT, Filter);
	};

	const float SwitchAlpha = QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlaySwitchAlpha);
	const ColorRGBA SwitchColor(1.0f, 1.0f, 1.0f, SwitchAlpha);
	if(SwitchAlpha > 0.0f)
		RenderFiltered(SwitchColor, FilterBaseSwitchAlphaTile);

	RenderFiltered(ColorRGBA(1.0f, 1.0f, 1.0f, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayFreezeAlpha)), FilterFreezeAlphaTile);
	RenderFiltered(ColorRGBA(1.0f, 1.0f, 1.0f, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayUnfreezeAlpha)), FilterUnfreezeAlphaTile);
	RenderFiltered(ColorRGBA(1.0f, 1.0f, 1.0f, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayDeepFreezeAlpha)), FilterDeepFreezeAlphaTile);
	RenderFiltered(ColorRGBA(1.0f, 1.0f, 1.0f, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayDeepUnfreezeAlpha)), FilterDeepUnfreezeAlphaTile);

	if(SwitchAlpha > 0.0f && Params.m_RenderText)
	{
		int OverlayRenderFlags = (Params.m_RenderText ? OVERLAYRENDERFLAG_TEXT : 0) | (Params.m_RenderInvalidTiles ? OVERLAYRENDERFLAG_EDITOR : 0);
		RenderMap()->RenderSwitchOverlay(m_pSwitchTiles, m_pLayerTilemap->m_Width, m_pLayerTilemap->m_Height, 32.0f, OverlayRenderFlags, SwitchColor.a);
	}
}

// TUNE
CRenderLayerEntityTune::CRenderLayerEntityTune(int GroupId, int LayerId, int Flags, CMapItemLayerTilemap *pLayerTilemap) :
	CRenderLayerEntityBase(GroupId, LayerId, Flags, pLayerTilemap) {}

IGraphics::CTextureHandle CRenderLayerEntityTune::GetTexture() const
{
	// 关闭着色时改用普通实体贴图：编号颜色图集的每个切片都带色相，
	// 用原始 TILE_TUNE 序号采样会得到固定杂色而不是灰色 tune tile。
	if(!g_Config.m_QmShowTuneZoneColors)
		return m_pMapImages->GetEntities(MAP_IMAGE_ENTITY_LAYER_TYPE_ALL_EXCEPT_SWITCH);
	return m_pMapImages->GetTuneColors();
}

void CRenderLayerEntityTune::GetTileData(unsigned char *pIndex, unsigned char *pFlags, int *pAngleRotate, unsigned int x, unsigned int y, int CurOverlay) const
{
	const CTuneTile &Tile = m_pTuneTiles[y * m_pLayerTilemap->m_Width + x];
	// Assign color indices in encounter order for higher adjacent color distance.
	// 开关关闭时保留原始 tune tile，不按编号着色。
	*pIndex = g_Config.m_QmShowTuneZoneColors ? m_TuneColorMapper.TileTextureIndex(Tile.m_Type, Tile.m_Number, Graphics()->HasTextureArraysSupport()) : Tile.m_Type;
	*pFlags = 0;
}

CMapLoadTask CRenderLayerEntityTune::Init()
{
	m_TuneColorMapper.Reset();
	co_await CRenderLayerTile::Init();
}

int CRenderLayerEntityTune::GetDataIndex() const
{
	return m_pLayerTilemap->m_Tune;
}

bool CRenderLayerEntityTune::InitTileData()
{
	m_pTuneTiles = GetData<CTuneTile>();
	return m_pTuneTiles != nullptr;
}

void CRenderLayerEntityTune::RenderTileLayerNoTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params)
{
	// 开关关闭时传空 mapper，RenderTunemap 会退回原始单色 tile。
	CTuneColorMapper *pTuneColorMapper = g_Config.m_QmShowTuneZoneColors ? &m_TuneColorMapper : nullptr;
	const int TileRenderFlags = ImmediateTileRenderFlags(Params, m_TileAndQuadBuffering);
	RenderMap()->RenderTunemap(m_pTuneTiles, m_pLayerTilemap->m_Width, m_pLayerTilemap->m_Height, 32.0f, Color, TileRenderFlags | LAYERRENDERFLAG_TRANSPARENT, pTuneColorMapper);
}
