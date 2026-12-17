#include "render_layer.h"

#include "qm_entity_overlay_build_plan.h"
#include "qm_entity_procedural.h"
#include "qm_outline_gradient_render.h"
#include "qm_outline_palette.h"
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
	// 同块的几何连续存放。视口只需读取块首尾的索引，边界块由 GPU 裁剪。
	constexpr int TILE_BLOCK_SIZE = 16;

	constexpr int TileBlockCount(int Size)
	{
		return Size / TILE_BLOCK_SIZE + (Size % TILE_BLOCK_SIZE != 0);
	}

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

	m_vBlockOffsets.reserve((size_t)TileBlockCount(Height) * TileBlockCount(Width) + 1);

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

	if(!g_Config.m_GfxNoclip || Params.m_RenderType == ERenderType::RENDERTYPE_FULL_DESIGN || Params.m_PreviewOnly)
	{
		Graphics()->ClipDisable();
		if(m_pGroup->m_Version >= 2 && m_pGroup->m_UseClipping)
		{
			std::array<float, 4> aPoints;
			Graphics()->MapScreenToWorld(Params.m_Center.x, Params.m_Center.y, 100.0f, 100.0f, 100.0f,
				0, 0, Graphics()->GameScreenAspect(), Params.m_Zoom, aPoints.data());
			// ClipEnable 的坐标空间是画布而不是离屏目标：后端会把该矩形按
			// 目标尺寸换算，因此这里必须始终使用画布尺寸。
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
				const auto &vOffsets = Visuals.m_vBlockOffsets;
				QmBuildTileLayerDrawRanges(TileBlockCount(Visuals.m_Width), X0 / TILE_BLOCK_SIZE, TileBlockCount(X1), Y0 / TILE_BLOCK_SIZE, TileBlockCount(Y1), [&](size_t Index) { return static_cast<offset_ptr>(vOffsets[Index]) * 6 * sizeof(uint32_t); }, [&](size_t Index) { return vOffsets[Index + 1] - vOffsets[Index]; }, m_vRenderTileLayerRanges);
				if(Visuals.m_HasRepeatedTiles)
				{
					// 边框着色器支持重复 UV 和正确的纹理梯度，这里保持世界坐标与缩放不变。
					for(const auto &Range : m_vRenderTileLayerRanges)
						Graphics()->RenderBorderTiles(Visuals.m_BufferContainerIndex, Color, (offset_ptr_size)Range.m_Offset, vec2(0.0f, 0.0f), vec2(1.0f, 1.0f), Range.m_Count / 6);
				}
				else if(!m_vRenderTileLayerRanges.empty())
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
	// 实体背景默认不画图块层，避免把墙体当成背景。预览图始终只保留背景
	// 美术层（四边形等），不跟随玩家的“显示背景地图图块层”开关，否则同一
	// 张缩略图会混入墙体/前景图块。
	if(Params.m_RenderType == ERenderType::RENDERTYPE_BACKGROUND_FORCE &&
		(Params.m_PreviewOnly || !g_Config.m_ClBackgroundShowTilesLayers))
		return false;

	// skip rendering anything but entities if we only want to render entities
	if(Params.m_EntityOverlayVal == 100 && Params.m_RenderType != ERenderType::RENDERTYPE_BACKGROUND_FORCE)
		return false;

	// skip rendering if detail layers if not wanted
	if(m_Flags & LAYERFLAG_DETAIL && !g_Config.m_GfxHighDetail && Params.m_RenderType != ERenderType::RENDERTYPE_FULL_DESIGN && !Params.m_PreviewOnly) // detail but no details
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

CMapLoadTask CRenderLayerTile::UploadTileData(std::optional<CTileLayerVisuals> &VisualsOptional, int CurOverlay, bool AddAsSpeedup, bool IsGameLayer, FTileFilter Filter, bool ForceUntextured)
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
	const bool DoTextureCoords = !ForceUntextured && (CurOverlay != 0 || GetTexture().IsValid());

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
	const int Width = m_pLayerTilemap->m_Width;
	const int Height = m_pLayerTilemap->m_Height;
	const int BlocksX = TileBlockCount(Width);
	const size_t NumBlocks = (size_t)BlocksX * TileBlockCount(Height);
	for(size_t Block = 0; Block < NumBlocks; ++Block)
	{
		const int Left = (int)(Block % BlocksX) * TILE_BLOCK_SIZE;
		const int Top = (int)(Block / BlocksX) * TILE_BLOCK_SIZE;
		const int Right = Left + std::min(TILE_BLOCK_SIZE, Width - Left);
		const int Bottom = Top + std::min(TILE_BLOCK_SIZE, Height - Top);
		Visuals.m_vBlockOffsets.push_back((offset_ptr32)vTmpTiles.size());

		for(int y = Top; y < Bottom; ++y)
		{
			unsigned char PreviousIndex = 0;
			for(int x = Left; x < Right; ++x)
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

				// 仅合并同一行连续、方向相同的普通格。变换格和加速格保留各自的 UV。
				const bool Repeatable = !AddAsSpeedup && (Flags & (TILEFLAG_XFLIP | TILEFLAG_YFLIP | TILEFLAG_ROTATE)) == 0;
				if(Index != 0)
				{
					if(Repeatable && Index == PreviousIndex)
					{
						auto &Tile = vTmpTiles.back();
						Tile.m_TopRight.x += 32.0f;
						Tile.m_BottomRight.x += 32.0f;
						if(DoTextureCoords)
						{
							auto &Tex = vTmpTileTexCoords.back();
							++Tex.m_TexCoordTopRight.x;
							++Tex.m_TexCoordBottomRight.x;
							Visuals.m_HasRepeatedTiles = true;
						}
					}
					else
						AddTile(vTmpTiles, vTmpTileTexCoords, Index, Flags, x, y, DoTextureCoords, AddAsSpeedup, AngleRotate);

					// calculate clip region boundaries based on draws
					DrawLeft = std::min(DrawLeft, x);
					DrawRight = std::max(DrawRight, x);
					DrawTop = std::min(DrawTop, y);
					DrawBottom = std::max(DrawBottom, y);
				}

				PreviousIndex = Repeatable ? Index : 0;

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
	}
	Visuals.m_vBlockOffsets.push_back((offset_ptr32)vTmpTiles.size());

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
	if(m_Flags & LAYERFLAG_DETAIL && !g_Config.m_GfxHighDetail && Params.m_RenderType != ERenderType::RENDERTYPE_FULL_DESIGN && !Params.m_PreviewOnly) // detail but no details
		return false;

	// this option only deactivates quads in the background
	if(Params.m_RenderType == ERenderType::RENDERTYPE_BACKGROUND || Params.m_RenderType == ERenderType::RENDERTYPE_BACKGROUND_FORCE)
	{
		if(!g_Config.m_ClShowQuads && !Params.m_PreviewOnly)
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

static ColorRGBA QmEntityApplyPulse(ColorRGBA Color, float Brightness)
{
	Color = QmEntityApplyBrightness(Color, Brightness);
	Color.a = std::clamp(Color.a * Brightness, 0.0f, 1.0f);
	return Color;
}

static ColorRGBA QmEntityCategoryFillColor(const CRenderLayerParams &Params, CQmEntityOverlayBuildPlan::ECategory Category)
{
	const int Alpha = QmEntityProceduralFillAlpha(Category);
	if(Params.m_pGoresPalette && !g_Config.m_QmEntityCustomColors && QmEntityIsBlockCategory(Category))
		return Params.m_pGoresPalette->m_aBlocks[Category].Fill(QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, Alpha));

	ColorRGBA Color = QmEntityProceduralFillColor(g_Config.m_QmEntityRenderStyle, Category, Params.m_EntityOverlayVal, Alpha);
	if(g_Config.m_QmEntityRenderStyle == QM_ENTITY_STYLE_ENAMEL)
	{
		switch(Category)
		{
		case CQmEntityOverlayBuildPlan::DEATH: Color = ColorRGBA(0xE8626B, false).WithAlpha(Color.a); break;
		case CQmEntityOverlayBuildPlan::FREEZE: Color = ColorRGBA(0x12141A, false).WithAlpha(Color.a); break;
		case CQmEntityOverlayBuildPlan::DEEP_FREEZE: Color = ColorRGBA(0x9AA3B2, false).WithAlpha(Color.a); break;
		case CQmEntityOverlayBuildPlan::UNFREEZE: Color = ColorRGBA(0xFFC9D4, false).WithAlpha(Color.a); break;
		case CQmEntityOverlayBuildPlan::DEEP_UNFREEZE: Color = ColorRGBA(0xFFF1BF, false).WithAlpha(Color.a); break;
		default: break;
		}
	}
	if(g_Config.m_QmEntityCustomColors)
	{
		switch(Category)
		{
		case CQmEntityOverlayBuildPlan::DEATH: return color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmEntityDeathColor)).WithAlpha(Color.a);
		case CQmEntityOverlayBuildPlan::FREEZE: return color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmEntityFreezeColor)).WithAlpha(Color.a);
		case CQmEntityOverlayBuildPlan::UNFREEZE: return color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmEntityUnfreezeColor)).WithAlpha(Color.a);
		case CQmEntityOverlayBuildPlan::DEEP_FREEZE: return color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmEntityDeepFreezeColor)).WithAlpha(Color.a);
		case CQmEntityOverlayBuildPlan::DEEP_UNFREEZE: return color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmEntityDeepUnfreezeColor)).WithAlpha(Color.a);
		case CQmEntityOverlayBuildPlan::START: return color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmEntityStartColor)).WithAlpha(Color.a);
		case CQmEntityOverlayBuildPlan::FINISH: return color_cast<ColorRGBA>(ColorHSLA(g_Config.m_QmEntityFinishColor)).WithAlpha(Color.a);
		default: break;
		}
	}
	return Color;
}

static ColorRGBA QmEntityWallFillColor(const CRenderLayerParams &Params, int Wall)
{
	const float Alpha = QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityWallAlpha);
	if(g_Config.m_QmEntityCustomColors)
		return color_cast<ColorRGBA>(ColorHSLA(Wall == 0 ? g_Config.m_QmEntityWallColorSolid : g_Config.m_QmEntityWallColorNoHook)).WithAlpha(Alpha);
	if(Params.m_pGoresPalette)
		return Params.m_pGoresPalette->m_aWalls[Wall].Fill(Alpha);
	if(g_Config.m_QmEntityRenderStyle == QM_ENTITY_STYLE_ENAMEL)
		return ColorRGBA(Wall == 0 ? 0x8E7B7A : 0x7F8C9E, false).WithAlpha(Alpha);
	return ColorRGBA(Wall == 0 ? 0x819FBB : 0x83714D, false).WithAlpha(Alpha);
}

static int QmEntityMotionLevel()
{
	return g_Config.m_QmEntityMotionLevel;
}

static int QmEntityOutlineEffect(int Type)
{
	static const std::array<const int *, QM_ENTITY_EFFECT_TARGET_COUNT> spEffects = {
		&g_Config.m_QmEntityEffectWallSolid,
		&g_Config.m_QmEntityEffectWallNoHook,
		&g_Config.m_QmEntityEffectDeath,
		&g_Config.m_QmEntityEffectFreeze,
		&g_Config.m_QmEntityEffectDeepFreeze,
		&g_Config.m_QmEntityEffectUnfreeze,
		&g_Config.m_QmEntityEffectDeepUnfreeze,
		&g_Config.m_QmEntityEffectStart,
		&g_Config.m_QmEntityEffectFinish,
		&g_Config.m_QmEntityEffectTeleIn,
		&g_Config.m_QmEntityEffectTeleOut,
	};
	const int Target = QmEntityEffectTargetForType(Type);
	return Target < 0 ? static_cast<int>(QM_ENTITY_EFFECT_OFF) :
			    std::clamp(*spEffects[Target], static_cast<int>(QM_ENTITY_EFFECT_OFF), static_cast<int>(QM_ENTITY_EFFECT_PULSE));
}

static std::pair<ColorRGBA, SQmEntityMaterial> QmEntitySurfaceFill(int Type, const CRenderLayerParams &Params, bool Textured)
{
	if(QmEntityGridIsWallType(Type))
	{
		SQmEntityMaterial Material;
		Material.m_Textured = Textured;
		return {QmEntityWallFillColor(Params, QmEntityWallCategory(Type)), Material};
	}
	const auto Category = QmEntityGridCategory(Type);
	const auto Motion = QmResolveEntityMotion(1, QmEntityMotionLevel(), Category, Params.m_EntityTime, 3.0f);
	return {QmEntityCategoryFillColor(Params, Category), QmEntityMaterialForCategory(Textured, Category, Motion)};
}

static void QmEntityDrawQuad(IGraphics *pGraphics, const std::array<vec2, 4> &aPoints, const ColorRGBA &Color, const SQmEntityMaterial &Material)
{
	const auto aFreeform = QmEntityFreeformOrder(aPoints);
	pGraphics->SetColor(Color);
	if(Material.m_Textured)
	{
		const vec2 UV0 = QmEntityMaterialUV(aFreeform[0], Material);
		const vec2 UV1 = QmEntityMaterialUV(aFreeform[1], Material);
		const vec2 UV2 = QmEntityMaterialUV(aFreeform[2], Material);
		const vec2 UV3 = QmEntityMaterialUV(aFreeform[3], Material);
		pGraphics->QuadsSetSubsetFree(UV0.x, UV0.y, UV1.x, UV1.y, UV2.x, UV2.y, UV3.x, UV3.y);
	}
	else
	{
		// 不显式重置时，后续无贴图 quad 会沿用上一格的材质 UV。
		pGraphics->QuadsSetSubset(0.0f, 0.0f, 1.0f, 1.0f);
	}
	const IGraphics::CFreeformItem Item(aFreeform[0], aFreeform[1], aFreeform[2], aFreeform[3]);
	pGraphics->QuadsDrawFreeform(&Item, 1);
}

template<typename FMaterial>
static void QmEntityDrawMapEdgeExtension(IGraphics *pGraphics, const CRenderLayerParams &Params, int Width, int Height, bool Walls, FMaterial &&GetMaterial)
{
	if(!Params.m_RenderTileBorder || !g_Config.m_QmEntityMapEdgeExtend || Width <= 0 || Height <= 0)
		return;
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	pGraphics->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const auto Range = MapRenderScreen::TileRange(ScreenX0, ScreenY0, ScreenX1, ScreenY1, 32.0f, MapRenderScreen::ETileRangeMode::IMMEDIATE);
	if(!Range)
		return;

	pGraphics->TextureClear();
	pGraphics->BlendNormal();
	pGraphics->QuadsBegin();
	QmForEachEntityMapEdgeExtension(Width, Height, Range->m_X0, Range->m_Y0, Range->m_X1, Range->m_Y1, GetMaterial, [&](const SQmEntityMapEdgeExtension &Extension) {
		const int Type = Extension.m_Material;
		if(QmEntityGridIsWallType(Type) != Walls)
			return;
		const auto Category = QmEntityGridCategory(Type);
		if(!Walls && !QmEntityIsBlockCategory(Category))
			return;
		const ColorRGBA Color = QmEntitySurfaceFill(Type, Params, false).first;
		if(Color.a <= 0.0f)
			return;
		const float Left = Extension.m_X * 32.0f;
		const float Top = Extension.m_Y * 32.0f;
		const float Right = (Extension.m_X + Extension.m_Width) * 32.0f;
		const float Bottom = (Extension.m_Y + Extension.m_Height) * 32.0f;
		QmEntityDrawQuad(pGraphics, {vec2(Left, Top), vec2(Right, Top), vec2(Right, Bottom), vec2(Left, Bottom)}, Color, {});
	});
	pGraphics->QuadsEnd();
}

static constexpr int QM_ENTITY_ARC_SEGMENTS = 16;
static constexpr float ENTITY_CORNER_RADIUS = 6.0f;

static vec2 QmEntityArcPoint(int Quarter, int Step, int Segments)
{
	static const auto s_aCircle = [] {
		std::array<vec2, 4 * QM_ENTITY_ARC_SEGMENTS + 1> aPoints;
		for(size_t Index = 0; Index < aPoints.size(); ++Index)
		{
			const float Angle = Index * (3.14159265358979323846f / (2.0f * QM_ENTITY_ARC_SEGMENTS));
			aPoints[Index] = vec2(std::cos(Angle), std::sin(Angle));
		}
		aPoints[0] = vec2(1.0f, 0.0f);
		aPoints[QM_ENTITY_ARC_SEGMENTS] = vec2(0.0f, 1.0f);
		aPoints[2 * QM_ENTITY_ARC_SEGMENTS] = vec2(-1.0f, 0.0f);
		aPoints[3 * QM_ENTITY_ARC_SEGMENTS] = vec2(0.0f, -1.0f);
		aPoints.back() = aPoints.front();
		return aPoints;
	}();
	return s_aCircle[Quarter * QM_ENTITY_ARC_SEGMENTS + Step * (QM_ENTITY_ARC_SEGMENTS / Segments)];
}

static float QmEntityPixelsPerWorldUnit(IGraphics *pGraphics)
{
	float X0, Y0, X1, Y1;
	pGraphics->GetScreen(&X0, &Y0, &X1, &Y1);
	if(X1 <= X0 || Y1 <= Y0)
		return 1.0f;
	return std::max(pGraphics->ScreenWidth() / (X1 - X0), pGraphics->ScreenHeight() / (Y1 - Y0));
}

static bool QmEntityUseRoundedCorners(float PixelScale, const CRenderLayerParams &Params)
{
	constexpr float MinCornerRadiusPixels = 2.0f;
	return g_Config.m_QmEntityRoundedCorners && (!Params.m_pGoresPalette || Params.m_pGoresPalette->m_SoftEdges) &&
	       PixelScale * ENTITY_CORNER_RADIUS >= MinCornerRadiusPixels;
}

static int QmEntityBuildCellPolygon(float X, float Y, unsigned RoundedCorners, std::array<vec2, 4 * (QM_ENTITY_ARC_SEGMENTS + 1)> &aPoints, int Segments)
{
	constexpr float Radius = ENTITY_CORNER_RADIUS;
	constexpr float TileSize = 32.0f;
	int Count = 0;
	auto Add = [&](vec2 Point) {
		aPoints[Count++] = Point;
	};
	// 圆弧只用于区域外角；不圆角的角直接落到真实格角，避免把每格缩进半径。
	auto AddArc = [&](float CenterX, float CenterY, float CornerX, float CornerY, int Quarter, bool Rounded) {
		if(!Rounded)
		{
			Add(vec2(CornerX, CornerY));
			return;
		}
		for(int i = 0; i <= Segments; ++i)
			Add(vec2(CenterX, CenterY) + QmEntityArcPoint(Quarter, i, Segments) * Radius);
	};

	AddArc(X + Radius, Y + Radius, X, Y, 2, (RoundedCorners & QM_ENTITY_CORNER_TOP_LEFT) != 0);
	AddArc(X + TileSize - Radius, Y + Radius, X + TileSize, Y, 3, (RoundedCorners & QM_ENTITY_CORNER_TOP_RIGHT) != 0);
	AddArc(X + TileSize - Radius, Y + TileSize - Radius, X + TileSize, Y + TileSize, 0, (RoundedCorners & QM_ENTITY_CORNER_BOTTOM_RIGHT) != 0);
	AddArc(X + Radius, Y + TileSize - Radius, X, Y + TileSize, 1, (RoundedCorners & QM_ENTITY_CORNER_BOTTOM_LEFT) != 0);
	return Count;
}

struct SQmEntityFillet
{
	vec2 m_Corner;
	vec2 m_Center;
	int m_Quarter = 0;
};

static SQmEntityFillet QmEntityFilletGeometry(float X, float Y, unsigned EmptyQuadrant)
{
	constexpr float Radius = ENTITY_CORNER_RADIUS;
	SQmEntityFillet Fillet;
	Fillet.m_Corner = vec2(X, Y);
	switch(EmptyQuadrant)
	{
	case QM_ENTITY_CORNER_TOP_LEFT:
		Fillet.m_Center = vec2(X - Radius, Y - Radius);
		break;
	case QM_ENTITY_CORNER_TOP_RIGHT:
		Fillet.m_Center = vec2(X + Radius, Y - Radius);
		Fillet.m_Quarter = 1;
		break;
	case QM_ENTITY_CORNER_BOTTOM_RIGHT:
		Fillet.m_Center = vec2(X + Radius, Y + Radius);
		Fillet.m_Quarter = 2;
		break;
	default:
		Fillet.m_Center = vec2(X - Radius, Y + Radius);
		Fillet.m_Quarter = 3;
		break;
	}
	return Fillet;
}

static void QmEntityDrawFilletFill(IGraphics *pGraphics, float X, float Y, unsigned EmptyQuadrant, const ColorRGBA &Color, const SQmEntityMaterial &Material, int Segments = QM_ENTITY_ARC_SEGMENTS)
{
	if(EmptyQuadrant == 0)
		return;
	const float Radius = ENTITY_CORNER_RADIUS;
	const SQmEntityFillet Fillet = QmEntityFilletGeometry(X, Y, EmptyQuadrant);
	const int Quarter = Fillet.m_Quarter;
	vec2 Previous = Fillet.m_Center + QmEntityArcPoint(Quarter, 0, Segments) * Radius;
	for(int i = 0; i < Segments; ++i)
	{
		const vec2 Next = Fillet.m_Center + QmEntityArcPoint(Quarter, i + 1, Segments) * Radius;
		const std::array<vec2, 4> Triangle = {Fillet.m_Corner, Previous, Next, Next};
		QmEntityDrawQuad(pGraphics, Triangle, Color, Material);
		Previous = Next;
	}
}

static void QmEntityDrawOutlineQuad(IGraphics *pGraphics, const std::array<vec2, 4> &aPoints, const ColorRGBA &Color, const qm_outline::SBrush &Brush)
{
	if(Brush.m_pGradient)
		qm_outline::DrawGradientQuad(pGraphics, Brush, aPoints, Color.a, Color.a);
	else
		QmEntityDrawQuad(pGraphics, aPoints, Color, {});
}

static ColorRGBA QmEntityRimColor(ColorRGBA Color, vec2 Normal)
{
	// 左上受光，右下压暗。只按外沿法线着色，同一条边跨过砖缝时保持连续。
	return QmEntityApplyBrightness(Color, 0.86f - Normal.x * 0.075f - Normal.y * 0.16f);
}

static void QmEntityDrawRimArc(IGraphics *pGraphics, const std::array<vec2, 4> &aPoints, ColorRGBA Color, vec2 From, vec2 To)
{
	// 两端分别取色，相邻弧段及其相接的直边共享同一法线。
	const ColorRGBA Start = QmEntityRimColor(Color, From);
	const ColorRGBA End = QmEntityRimColor(Color, To);
	const IGraphics::CColorVertex aColors[] = {{0, Start}, {1, End}, {2, Start}, {3, End}};
	const auto aOrder = QmEntityFreeformOrder(aPoints);
	const IGraphics::CFreeformItem Item(aOrder[0], aOrder[1], aOrder[2], aOrder[3]);
	pGraphics->SetColorVertex(aColors, std::size(aColors));
	pGraphics->QuadsSetSubset(0.0f, 0.0f, 1.0f, 1.0f);
	pGraphics->QuadsDrawFreeform(&Item, 1);
}

static void QmEntityDrawFilletOutline(IGraphics *pGraphics, float X, float Y, unsigned EmptyQuadrant, float Width, const ColorRGBA &Color, int Segments, const qm_outline::SBrush &Brush, bool SoftEdge)
{
	if(EmptyQuadrant == 0)
		return;
	constexpr float Radius = ENTITY_CORNER_RADIUS;
	const float W = std::clamp(Width, 1.0f, 16.0f);
	// 补料在圆弧外侧（凹角一侧），描边带也必须画在圆弧与区域之间。
	const float OuterRadius = Radius + W;
	const SQmEntityFillet Fillet = QmEntityFilletGeometry(X, Y, EmptyQuadrant);
	const int Quarter = Fillet.m_Quarter;
	vec2 Previous = QmEntityArcPoint(Quarter, 0, Segments);
	for(int i = 0; i < Segments; ++i)
	{
		const vec2 Next = QmEntityArcPoint(Quarter, i + 1, Segments);
		const std::array<vec2, 4> aPoints{Fillet.m_Center + Previous * OuterRadius, Fillet.m_Center + Next * OuterRadius,
			Fillet.m_Center + Next * Radius, Fillet.m_Center + Previous * Radius};
		if(SoftEdge)
			QmEntityDrawRimArc(pGraphics, aPoints, Color, -Previous, -Next);
		else
			QmEntityDrawOutlineQuad(pGraphics, aPoints, Color, Brush);
		Previous = Next;
	}
}

static void QmEntityDrawSquareOutlineJoin(IGraphics *pGraphics, float X, float Y, unsigned EmptyQuadrant, float Width, const ColorRGBA &Color, const qm_outline::SBrush &Brush)
{
	const float Size = std::clamp(Width, 1.0f, 16.0f);
	const float Left = X - ((EmptyQuadrant & (QM_ENTITY_CORNER_TOP_RIGHT | QM_ENTITY_CORNER_BOTTOM_RIGHT)) ? Size : 0.0f);
	const float Top = Y - ((EmptyQuadrant & (QM_ENTITY_CORNER_BOTTOM_LEFT | QM_ENTITY_CORNER_BOTTOM_RIGHT)) ? Size : 0.0f);
	QmEntityDrawOutlineQuad(pGraphics, {vec2(Left, Top), vec2(Left + Size, Top), vec2(Left + Size, Top + Size), vec2(Left, Top + Size)}, Color, Brush);
}

static void QmEntityDrawOutlineJoin(IGraphics *pGraphics, float X, float Y, unsigned EmptyQuadrant, float Width, const ColorRGBA &Color, bool Rounded, int Segments, const qm_outline::SBrush &Brush, bool SoftEdge = false)
{
	if(Rounded)
		QmEntityDrawFilletOutline(pGraphics, X, Y, EmptyQuadrant, Width, Color, Segments, Brush, SoftEdge);
	else
		QmEntityDrawSquareOutlineJoin(pGraphics, X, Y, EmptyQuadrant, Width, Color, Brush);
}

static void QmEntityDrawCellFill(IGraphics *pGraphics, float X, float Y, unsigned RoundedCorners, const ColorRGBA &Color, const SQmEntityMaterial &Material, int Segments = QM_ENTITY_ARC_SEGMENTS)
{
	// 直段内部没有圆角，退化为单格 quad，避免每格都拆成三角扇。
	if(RoundedCorners == 0)
	{
		const std::array<vec2, 4> Quad = {vec2(X, Y), vec2(X + 32.0f, Y), vec2(X + 32.0f, Y + 32.0f), vec2(X, Y + 32.0f)};
		QmEntityDrawQuad(pGraphics, Quad, Color, Material);
		return;
	}
	std::array<vec2, 4 * (QM_ENTITY_ARC_SEGMENTS + 1)> aPoints;
	const int Count = QmEntityBuildCellPolygon(X, Y, RoundedCorners, aPoints, Segments);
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

template<typename F>
static void QmEntityDrawSeamedCell(IGraphics *pGraphics, int X, int Y, SQmEntityCellTopology Topology, const ColorRGBA &Color, const SQmEntityMaterial &Material, int Segments, F &&GetFill)
{
	unsigned Corners = QmEntityRoundedCornerMask(Topology.Neighbors());
	for(int Corner = 0; Corner < 4; ++Corner)
	{
		const int Type = Topology.SeamMaterial(Corner);
		if(Type == 0 || Topology.IsFillet(Corner))
			continue;
		const auto [SeamColor, SeamMaterial] = GetFill(Type);
		const unsigned Bit = 1u << Corner;
		Corners |= Bit;
		QmEntityDrawFilletFill(pGraphics, (X + (Corner == 1 || Corner == 2)) * 32.0f, (Y + (Corner >= 2)) * 32.0f,
			1u << ((Corner + 2) % 4), SeamColor, SeamMaterial, Segments);
	}
	QmEntityDrawCellFill(pGraphics, X * 32.0f, Y * 32.0f, Corners, Color, Material, Segments);
}

template<typename F>
static void QmEntityDrawSurfaceFillets(IGraphics *pGraphics, int X, int Y, SQmEntityCellTopology Topology, const ColorRGBA &Color, const SQmEntityMaterial &Material, int Segments, F &&GetFill)
{
	for(unsigned Fillets = Topology.OwnedFillets(); Fillets != 0; Fillets &= Fillets - 1)
	{
		const int Corner = std::countr_zero(Fillets);
		const int Type = Topology.SeamMaterial(Corner);
		const auto [FillColor, FillMaterial] = Type ? GetFill(Type) : std::pair{Color, Material};
		QmEntityDrawFilletFill(pGraphics, (X + (Corner == 1 || Corner == 2)) * 32.0f, (Y + (Corner >= 2)) * 32.0f,
			1u << static_cast<unsigned>(Corner), FillColor, FillMaterial, Segments);
	}
}

static void QmEntityDrawSurfaceCell(IGraphics *pGraphics, const CRenderLayerParams &Params, int X, int Y, SQmEntityCellTopology Topology, const ColorRGBA &Color, const SQmEntityMaterial &Material, bool Rounded, int Segments)
{
	const auto GetFill = [&](int Type) { return QmEntitySurfaceFill(Type, Params, Material.m_Textured); };
	if(Rounded && Topology.CellSeams())
		QmEntityDrawSeamedCell(pGraphics, X, Y, Topology, Color, Material, Segments, GetFill);
	else
		QmEntityDrawCellFill(pGraphics, X * 32.0f, Y * 32.0f, Rounded ? QmEntityRoundedCornerMask(Topology.Neighbors()) : 0, Color, Material, Segments);
	if(Rounded)
		QmEntityDrawSurfaceFillets(pGraphics, X, Y, Topology, Color, Material, Segments, GetFill);
}

static void QmEntityDrawOutlineGlowBand(IGraphics *pGraphics, vec2 From, vec2 To, vec2 Outward, const ColorRGBA &Color, float Spread, const qm_outline::SBrush &Brush)
{
	if(Brush.m_pGradient)
	{
		qm_outline::DrawGradientQuad(pGraphics, Brush, {From, To, To + Outward * Spread, From + Outward * Spread}, Color.a * 0.42f, 0.0f);
		return;
	}
	const ColorRGBA Inner = Color.WithAlpha(Color.a * 0.42f);
	const ColorRGBA Outer = Color.WithAlpha(0.0f);
	const IGraphics::CColorVertex aVertices[] = {
		{0, Inner},
		{1, Inner},
		{2, Outer},
		{3, Outer},
	};
	pGraphics->SetColorVertex(aVertices, std::size(aVertices));
	pGraphics->QuadsSetSubset(0.0f, 0.0f, 1.0f, 1.0f);
	const IGraphics::CFreeformItem Band(From, To, From + Outward * Spread, To + Outward * Spread);
	pGraphics->QuadsDrawFreeform(&Band, 1);
}

static void QmEntityDrawRoundedSdfGlow(IGraphics *pGraphics, float CenterX, float CenterY, float Radius, const ColorRGBA &Color, float Spread, float PixelSize)
{
	IGraphics::SRoundedRectSdfParams Glow;
	Glow.m_Rect = vec4(CenterX - Radius - Spread, CenterY - Radius - Spread, 2.0f * (Radius + Spread), 2.0f * (Radius + Spread));
	Glow.m_FillColor = vec4(0.0f, 0.0f, 0.0f, 0.0f);
	const ColorRGBA GlowColor = Color.WithAlpha(Color.a * 0.65f);
	Glow.m_BorderColor = vec4(GlowColor.r, GlowColor.g, GlowColor.b, GlowColor.a);
	Glow.m_CornerRadii = vec4(Radius, Radius, Radius, Radius);
	Glow.m_Params = vec4(Spread, PixelSize, PixelSize * 2.0f, 0.0f);
	Glow.m_GradientParams2.y = 1.0f;
	Glow.m_GradientParams2.z = 2.4f;
	Glow.m_TextureParams1.w = Spread;
	pGraphics->RenderRoundedRectSdf(Glow);
}

static void QmEntityDrawCellOutline(IGraphics *pGraphics, float X, float Y, bool Top, bool Right, bool Bottom, bool Left, unsigned InBoundsNeighbors, unsigned RoundedCorners, unsigned ConcaveCorners, float Width, float DashLength, float GapLength, const ColorRGBA &Color, bool InsetEnds = true, int Segments = QM_ENTITY_ARC_SEGMENTS, bool Glow = false, float GlowSpread = 4.0f, const qm_outline::SBrush &Brush = {}, bool SoftEdge = false)
{
	constexpr float Radius = ENTITY_CORNER_RADIUS;
	constexpr float FilletRadius = ENTITY_CORNER_RADIUS;
	constexpr float TileSize = 32.0f;
	constexpr float EndInset = 2.0f;
	const float W = std::clamp(Width, 1.0f, 16.0f);
	auto Quad = [&](vec2 P0, vec2 P1, vec2 P2, vec2 P3, vec2 Normal, std::optional<vec2> EndNormal = std::nullopt) {
		if(Glow && GlowSpread > 0.0f)
		{
			const float OpposingEdges02 = distance(P0, P1) + distance(P2, P3);
			const float OpposingEdges13 = distance(P1, P2) + distance(P3, P0);
			const vec2 Center = (P0 + P1 + P2 + P3) * 0.25f;
			const auto EmitBand = [&](vec2 From, vec2 To) {
				const vec2 Direction = (From + To) * 0.5f - Center;
				if(length(Direction) > 0.0f)
					QmEntityDrawOutlineGlowBand(pGraphics, From, To, normalize(Direction), Color, GlowSpread, Brush);
			};
			if(OpposingEdges02 >= OpposingEdges13)
			{
				EmitBand(P0, P1);
				EmitBand(P2, P3);
			}
			else
			{
				EmitBand(P1, P2);
				EmitBand(P3, P0);
			}
		}
		if(SoftEdge && EndNormal)
			QmEntityDrawRimArc(pGraphics, {P0, P1, P2, P3}, Color, Normal, *EndNormal);
		else
			QmEntityDrawOutlineQuad(pGraphics, {P0, P1, P2, P3}, SoftEdge ? QmEntityRimColor(Color, Normal) : Color, Brush);
	};
	const bool TopLeft = Top && Left && (RoundedCorners & QM_ENTITY_CORNER_TOP_LEFT) != 0;
	const bool TopRight = Top && Right && (RoundedCorners & QM_ENTITY_CORNER_TOP_RIGHT) != 0;
	const bool BottomRight = Bottom && Right && (RoundedCorners & QM_ENTITY_CORNER_BOTTOM_RIGHT) != 0;
	const bool BottomLeft = Bottom && Left && (RoundedCorners & QM_ENTITY_CORNER_BOTTOM_LEFT) != 0;
	const bool ConcaveTopLeft = (ConcaveCorners & QM_ENTITY_CORNER_TOP_LEFT) != 0;
	const bool ConcaveTopRight = (ConcaveCorners & QM_ENTITY_CORNER_TOP_RIGHT) != 0;
	const bool ConcaveBottomRight = (ConcaveCorners & QM_ENTITY_CORNER_BOTTOM_RIGHT) != 0;
	const bool ConcaveBottomLeft = (ConcaveCorners & QM_ENTITY_CORNER_BOTTOM_LEFT) != 0;
	const float TopJoin = !InsetEnds && Top ? W : 0.0f;
	const float BottomJoin = !InsetEnds && Bottom ? W : 0.0f;
	// 1 格宽死胡同：端头整条边向内收 2px，侧边停在端头带内侧，避免拐角叠色。
	const int CardinalCount = ((InBoundsNeighbors & QM_ENTITY_NEIGHBOR_LEFT) != 0) +
				  ((InBoundsNeighbors & QM_ENTITY_NEIGHBOR_RIGHT) != 0) +
				  ((InBoundsNeighbors & QM_ENTITY_NEIGHBOR_TOP) != 0) +
				  ((InBoundsNeighbors & QM_ENTITY_NEIGHBOR_BOTTOM) != 0);
	const bool HasEnd = InsetEnds && CardinalCount == 1;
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
		const float Step = DashLength + GapLength;
		const int Dashes = std::max(0, static_cast<int>(std::ceil((End - Start) / Step)));
		for(int Dash = 0; Dash < Dashes; ++Dash)
		{
			const float Position = Start + Dash * Step;
			Emit(Position, std::min(Position + DashLength, End));
		}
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
			Quad(vec2(A0, Y), vec2(A1, Y), vec2(A1, Y + W), vec2(A0, Y + W), vec2(0, -1));
		});
	}
	if(Right)
	{
		float Y0 = Y + (TopRight ? std::max(Radius, W) : TopJoin) + (ConcaveTopRight ? FilletRadius : 0.0f);
		float Y1 = Y + TileSize - (BottomRight ? std::max(Radius, W) : BottomJoin) - (ConcaveBottomRight ? FilletRadius : 0.0f);
		const float X1 = EndAtRight ? X + TileSize - EndInset : X + TileSize;
		if(EndAtTop)
			Y0 = Y + EndInset + W;
		if(EndAtBottom)
			Y1 = Y + TileSize - EndInset - W;
		DashedSpan(Y0, Y1, [&](float A0, float A1) {
			Quad(vec2(X1 - W, A0), vec2(X1, A0), vec2(X1, A1), vec2(X1 - W, A1), vec2(1, 0));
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
			Quad(vec2(A0, Y1 - W), vec2(A1, Y1 - W), vec2(A1, Y1), vec2(A0, Y1), vec2(0, 1));
		});
	}
	if(Left)
	{
		float Y0 = Y + (TopLeft ? std::max(Radius, W) : TopJoin) + (ConcaveTopLeft ? FilletRadius : 0.0f);
		float Y1 = Y + TileSize - (BottomLeft ? std::max(Radius, W) : BottomJoin) - (ConcaveBottomLeft ? FilletRadius : 0.0f);
		const float X0 = EndAtLeft ? X + EndInset : X;
		if(EndAtTop)
			Y0 = Y + EndInset + W;
		if(EndAtBottom)
			Y1 = Y + TileSize - EndInset - W;
		DashedSpan(Y0, Y1, [&](float A0, float A1) {
			Quad(vec2(X0, A0), vec2(X0 + W, A0), vec2(X0 + W, A1), vec2(X0, A1), vec2(-1, 0));
		});
	}

	auto Arc = [&](bool Rounded, vec2 Center, int Quarter) {
		if(!Rounded)
			return;
		const float InnerRadius = std::max(0.0f, Radius - W);
		if(W > Radius)
		{
			const float InnerX = Center.x + (Quarter == 0 || Quarter == 3 ? Radius - W : W - Radius);
			const float InnerY = Center.y + (Quarter < 2 ? Radius - W : W - Radius);
			const float OuterX = Center.x + (Quarter == 0 || Quarter == 3 ? Radius : -Radius);
			Quad(vec2(Center.x, Center.y), vec2(OuterX, Center.y), vec2(OuterX, InnerY), vec2(Center.x, InnerY), vec2(OuterX > Center.x ? 1 : -1, 0));
			const float OuterY = Center.y + (Quarter < 2 ? Radius : -Radius);
			Quad(vec2(Center.x, Center.y), vec2(InnerX, Center.y), vec2(InnerX, OuterY), vec2(Center.x, OuterY), vec2(0, OuterY > Center.y ? 1 : -1));
		}
		vec2 Previous = QmEntityArcPoint(Quarter, 0, Segments);
		for(int i = 0; i < Segments; ++i)
		{
			const vec2 Next = QmEntityArcPoint(Quarter, i + 1, Segments);
			Quad(Center + Previous * Radius, Center + Next * Radius, Center + Next * InnerRadius, Center + Previous * InnerRadius, Previous, Next);
			Previous = Next;
		}
	};
	Arc(TopLeft, vec2(X + Radius, Y + Radius), 2);
	Arc(TopRight, vec2(X + TileSize - Radius, Y + Radius), 3);
	Arc(BottomRight, vec2(X + TileSize - Radius, Y + TileSize - Radius), 0);
	Arc(BottomLeft, vec2(X + Radius, Y + TileSize - Radius), 1);
}

static void QmEntityDrawMosaic(IGraphics *pGraphics, float X, float Y, unsigned char Flags, ColorRGBA Color, bool Start)
{
	const bool Enamel = g_Config.m_QmEntityRenderStyle == QM_ENTITY_STYLE_ENAMEL;
	const int Cells = QmEntityMosaicCells(g_Config.m_QmEntityRenderStyle);
	const float Size = 32.0f / Cells;
	const bool Horizontal = Start && (Flags & TILEFLAG_ROTATE) != 0;
	const ColorRGBA Base = Enamel ? QmEntityEnamelMosaicBase(Start, g_Config.m_QmEntityCustomColors != 0, Color) : Color;
	for(int Row = 0; Row < Cells; ++Row)
	{
		for(int Column = 0; Column < Cells; ++Column)
		{
			const ColorRGBA CellColor = QmEntityMosaicCellColor(g_Config.m_QmEntityRenderStyle, Start, Base, Row, Column);
			const float Left = X + (Horizontal ? Row : Column) * Size;
			const float Top = Y + (Horizontal ? Column : Row) * Size;
			QmEntityDrawQuad(pGraphics, {vec2(Left, Top), vec2(Left + Size, Top), vec2(Left + Size, Top + Size), vec2(Left, Top + Size)}, CellColor, {});
		}
	}
}

struct SQmEntityOutlineStyle
{
	bool m_Enabled;
	ColorRGBA m_Color;
	const qm_outline::CGradient *m_pGradient = nullptr;
	float m_Brightness = 1.0f;
};

static qm_outline::SBrush QmEntityOutlineBrush(const SQmEntityOutlineStyle &Outline, const qm_outline::CRegions &Regions, size_t Index, int X, int Type)
{
	if(!Outline.m_pGradient || !Regions.Ready())
		return {};
	const auto Region = Regions.TypeAt(Index) == Type ? Regions.At(Index, X) : qm_outline::SRegion{X, X + 1};
	return {Outline.m_pGradient, Region.m_Left * 32.0f, Region.m_Right * 32.0f, Outline.m_Brightness};
}

static SQmEntityOutlineStyle QmEntityOutlineStyle(const CRenderLayerParams &Params, CQmEntityOverlayBuildPlan::ECategory Category)
{
	if(!g_Config.m_QmEntitySurfaceOutline || QmEntityProceduralFillAlpha(Category) <= 0)
		return {};
	using qm_outline::EType;
	EType Type;
	switch(Category)
	{
	case CQmEntityOverlayBuildPlan::DEATH:
		Type = EType::KILL;
		break;
	case CQmEntityOverlayBuildPlan::FREEZE:
		Type = EType::FREEZE;
		break;
	case CQmEntityOverlayBuildPlan::UNFREEZE:
		Type = EType::UNFREEZE;
		break;
	case CQmEntityOverlayBuildPlan::DEEP_FREEZE:
		Type = EType::DEEP_FREEZE;
		break;
	case CQmEntityOverlayBuildPlan::DEEP_UNFREEZE:
		Type = EType::DEEP_UNFREEZE;
		break;
	default:
		return {};
	}
	const bool Custom = g_Config.m_QmEntityCustomOutlineColors;
	static constexpr unsigned aSolidOutline[] = {0xE86A6A, 0x8CCFF7, 0xF0A45E, 0xA99CF0, 0xE8C07A};
	static constexpr unsigned aEnamelOutline[] = {0xFFC9D4, 0x383F4C, 0xFFC9D4, 0xB0BACA, 0xFFF1BF};
	const unsigned *pOutline = g_Config.m_QmEntityRenderStyle == QM_ENTITY_STYLE_ENAMEL ? aEnamelOutline : aSolidOutline;
	const bool Unified = g_Config.m_QmEntityUnifiedOutlineColor;
	const unsigned ColorValue = Unified ? g_Config.m_QmEntityOutlineColor : *qm_outline::PaletteConfig(Type).m_apColors[0];
	const unsigned DefaultColor = Params.m_pGoresPalette ? Params.m_pGoresPalette->m_aBlocks[Category].m_Outline : pOutline[Category];
	ColorRGBA Color = Custom ? color_cast<ColorRGBA>(ColorHSLA(ColorValue)) : ColorRGBA(DefaultColor);
	Color.a = QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, Custom ? g_Config.m_QmOutlineAlpha : 85);
	if(Params.m_pGoresPalette && !Custom)
		Color.a *= QmEntityProceduralFillAlpha(Category) / 100.0f;
	return {true, Color, Custom && !Unified ? qm_outline::Gradient(Type) : nullptr};
}

static SQmEntityOutlineStyle QmEntityWallOutlineStyle(const CRenderLayerParams &Params, int Wall)
{
	if(!g_Config.m_QmEntitySurfaceOutline)
		return {};
	const bool Custom = g_Config.m_QmEntityCustomOutlineColors;
	const bool Enamel = g_Config.m_QmEntityRenderStyle == QM_ENTITY_STYLE_ENAMEL;
	const float Alpha = QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityWallAlpha);
	const float OutlineAlpha = Alpha * (Custom ? g_Config.m_QmOutlineAlpha * g_Config.m_QmOutlineSolidAlpha / 10000.0f : 0.85f);
	const auto Type = Wall == 0 ? qm_outline::EType::SOLID : qm_outline::EType::NOHOOK;
	const bool Unified = g_Config.m_QmEntityUnifiedOutlineColor;
	const unsigned ColorValue = Unified ? g_Config.m_QmEntityOutlineColor : *qm_outline::PaletteConfig(Type).m_apColors[0];
	const unsigned DefaultColor = Params.m_pGoresPalette ? Params.m_pGoresPalette->m_aWalls[Wall].m_Outline :
				      Enamel                 ? (Wall == 0 ? 0xB7A6A4 : 0xA9B6C7) :
							       (Wall == 0 ? 0xB9D2E6 : 0xC9B08E);
	const ColorRGBA Color = Custom ? color_cast<ColorRGBA>(ColorHSLA(ColorValue)) : ColorRGBA(DefaultColor, false);
	return {OutlineAlpha > 0.0f, Color.WithAlpha(OutlineAlpha), Custom && !Unified ? qm_outline::Gradient(Type) : nullptr};
}

struct SQmEntitySurfaceOutlines
{
	const CRenderLayerParams &m_Params;
	const qm_outline::CRegions &m_Regions;
	ivec2 m_GridSize;
	float m_Width;
	float m_GlowSpread;
	int m_ArcSegments;
	bool m_Rounded;
	bool m_SoftEdge;
	std::array<SQmEntityOutlineStyle, 2> m_aWalls;
	std::array<SQmEntityOutlineStyle, CQmEntityOverlayBuildPlan::NUM_CATEGORIES> m_aEntities;
	bool m_HasGradient;

	SQmEntitySurfaceOutlines(const CRenderLayerParams &Params, const qm_outline::CRegions &Regions, ivec2 GridSize, float PixelScale) :
		m_Params(Params),
		m_Regions(Regions),
		m_GridSize(GridSize),
		m_Width(g_Config.m_QmEntitySurfaceOutlineWidth),
		m_GlowSpread(std::clamp(5.0f / std::max(PixelScale, 0.0001f), 0.25f, 16.0f)),
		m_ArcSegments(QmEntityArcSegments(ENTITY_CORNER_RADIUS * PixelScale)),
		m_Rounded(QmEntityUseRoundedCorners(PixelScale, Params)),
		m_SoftEdge(false),
		m_aWalls{QmEntityWallOutlineStyle(Params, 0), QmEntityWallOutlineStyle(Params, 1)},
		m_HasGradient(m_aWalls[0].m_pGradient || m_aWalls[1].m_pGradient)
	{
		if(Params.m_pGoresPalette && !g_Config.m_QmEntityCustomOutlineColors)
		{
			m_Width = QmGoresEntityEdgeWidth(m_Width, PixelScale);
			m_SoftEdge = m_Rounded && Params.m_pGoresPalette->m_SoftEdges;
		}
		const int MotionLevel = QmEntityMotionLevel();
		for(size_t Index = 0; Index < m_aEntities.size(); ++Index)
		{
			const auto Category = static_cast<CQmEntityOverlayBuildPlan::ECategory>(Index);
			auto &Outline = m_aEntities[Index];
			Outline = QmEntityOutlineStyle(Params, Category);
			m_HasGradient |= Outline.m_pGradient != nullptr;
			if(Outline.m_Enabled && MotionLevel > 0)
			{
				const auto Motion = QmResolveEntityMotion(1, MotionLevel, Category, Params.m_EntityTime, 3.0f);
				Outline.m_Brightness = Motion.m_Brightness;
				Outline.m_Color = QmEntityApplyBrightness(Outline.m_Color, Motion.m_Brightness);
			}
		}
	}

	SQmEntityOutlineStyle ForType(int Type) const
	{
		return QmEntityGridIsWallType(Type) ? m_aWalls[QmEntityWallCategory(Type)] : m_aEntities[QmEntityGridCategory(Type)];
	}

	void Draw(IGraphics *pGraphics, int X, int Y, int Type, SQmEntityCellTopology Topology, SQmEntityOutlineStyle Outline) const;
};

void SQmEntitySurfaceOutlines::Draw(IGraphics *pGraphics, int X, int Y, int Type, SQmEntityCellTopology Topology, SQmEntityOutlineStyle Outline) const
{
	const size_t Index = (size_t)Y * m_GridSize.x + X;
	const unsigned Neighbors = Topology.Neighbors();
	const auto Category = QmEntityGridCategory(Type);
	const int Effect = QmEntityOutlineEffect(Type);
	if(Effect == QM_ENTITY_EFFECT_PULSE && Outline.m_Enabled)
	{
		const float Pulse = QmEntityPulseBrightness(m_Params.m_EntityTime);
		Outline.m_Brightness *= Pulse;
		Outline.m_Color = QmEntityApplyPulse(Outline.m_Color, Pulse);
	}
	const auto Brush = QmEntityOutlineBrush(Outline, m_Regions, Index, X, Type);
	const auto JoinBrush = [&](const SQmEntityOutlineStyle &Join, int JoinType, int CornerX, int CornerY) {
		if(!Join.m_pGradient || !m_Regions.Ready())
			return qm_outline::SBrush{};
		if(JoinType == 0 || JoinType == Type)
			return Brush;
		for(int TileY = std::max(0, CornerY - 1); TileY < std::min(CornerY + 1, m_GridSize.y); ++TileY)
		{
			for(int TileX = std::max(0, CornerX - 1); TileX < std::min(CornerX + 1, m_GridSize.x); ++TileX)
			{
				const size_t TileIndex = (size_t)TileY * m_GridSize.x + TileX;
				if(m_Regions.TypeAt(TileIndex) == JoinType)
					return QmEntityOutlineBrush(Join, m_Regions, TileIndex, TileX, JoinType);
			}
		}
		return qm_outline::SBrush{};
	};
	for(unsigned Fillets = Topology.OwnedFillets(); Fillets != 0; Fillets &= Fillets - 1)
	{
		const int Corner = std::countr_zero(Fillets);
		const int JoinType = Topology.SeamMaterial(Corner);
		auto Join = Outline;
		if(JoinType)
			Join = QmEntityGridIsWallType(JoinType) ? QmEntityWallOutlineStyle(m_Params, QmEntityWallCategory(JoinType)) : QmEntityOutlineStyle(m_Params, QmEntityGridCategory(JoinType));
		if(!Join.m_Enabled || Join.m_Color.a <= 0.0f)
			continue;
		const int CornerX = X + (Corner == 1 || Corner == 2);
		const int CornerY = Y + (Corner >= 2);
		QmEntityDrawOutlineJoin(pGraphics, CornerX * 32.0f, CornerY * 32.0f, 1u << Corner, m_Width, Join.m_Color, m_Rounded, m_ArcSegments, JoinBrush(Join, JoinType, CornerX, CornerY), m_SoftEdge);
	}
	if(!Outline.m_Enabled)
		return;
	const bool Unfreeze = Category == CQmEntityOverlayBuildPlan::UNFREEZE;
	const bool DeepUnfreeze = Category == CQmEntityOverlayBuildPlan::DEEP_UNFREEZE;
	const float DashLength = Unfreeze ? 6.0f : (DeepUnfreeze ? 3.5f : 0.0f);
	const float GapLength = Unfreeze ? 4.0f : (DeepUnfreeze ? 2.5f : 0.0f);
	QmEntityDrawCellOutline(pGraphics, X * 32.0f, Y * 32.0f,
		!(Neighbors & QM_ENTITY_NEIGHBOR_TOP), !(Neighbors & QM_ENTITY_NEIGHBOR_RIGHT),
		!(Neighbors & QM_ENTITY_NEIGHBOR_BOTTOM), !(Neighbors & QM_ENTITY_NEIGHBOR_LEFT), Neighbors,
		m_Rounded ? QmEntityRoundedCornerMask(Neighbors) : 0, m_Rounded ? Topology.ConcaveCorners() : 0, m_Width, DashLength, GapLength, Outline.m_Color, false, m_ArcSegments,
		Effect == QM_ENTITY_EFFECT_GLOW, m_GlowSpread, Brush, m_SoftEdge);
}

void CQmEntitySurfacePreview::Draw(IGraphics *pGraphics, const CRenderLayerParams &Params, vec2 Origin, float TileSize, int Width, std::span<const int> Grid)
{
	if(TileSize <= 0.0f || Width <= 0 || Grid.empty() || Grid.size() % Width != 0 || Params.m_EntityOverlayVal <= 0)
		return;

	const int Height = (int)(Grid.size() / Width);
	bool Changed = m_Width != Width || m_vMaterials.size() != Grid.size();
	m_Width = Width;
	m_vMaterials.resize(Grid.size());
	for(size_t Index = 0; Index < Grid.size(); ++Index)
	{
		const int Type = Grid[Index];
		const bool Visible = QmEntityGridIsWallType(Type) ? g_Config.m_QmEntityWallAlpha > 0 :
								    QmEntityGridIsBlock(Type) && QmEntityProceduralFillAlpha(QmEntityGridCategory(Type)) > 0;
		const int Material = Visible ? Type : 0;
		Changed |= m_vMaterials[Index] != Material;
		m_vMaterials[Index] = Material;
	}
	if(Changed)
	{
		// 隐藏的砖不参与拼接，旁边原本被挡住的边需要重新露出来。
		m_vTopology.resize(Grid.size());
		QmBuildEntitySurfaceTopology(Width, Height, m_vTopology, [&](int X, int Y) { return m_vMaterials[(size_t)Y * Width + X]; });
		m_Regions.Clear();
	}

	const CScreenRect Previous = pGraphics->GetScreen();
	const float Scale = 32.0f / TileSize;
	pGraphics->MapScreen(CScreenRect((Previous.m_TopLeft - Origin) * Scale, (Previous.m_BottomRight - Origin) * Scale));
	const SQmEntitySurfaceOutlines Outlines(Params, m_Regions, ivec2(Width, Height), QmEntityPixelsPerWorldUnit(pGraphics));
	if(Outlines.m_HasGradient)
		m_Regions.Ensure(Width, Height, [&](size_t Index) { return m_vMaterials[Index]; });
	const auto ForEach = [&](auto &&DrawCell) {
		for(int Y = 0; Y < Height; ++Y)
		{
			for(int X = 0; X < Width; ++X)
			{
				const size_t Index = (size_t)Y * Width + X;
				if(m_vMaterials[Index])
					DrawCell(X, Y, m_vMaterials[Index], SQmEntityCellTopology{m_vTopology[Index]});
			}
		}
	};
	pGraphics->TextureClear();
	pGraphics->BlendNormal();
	pGraphics->TrianglesBegin();
	ForEach([&](int X, int Y, int Type, SQmEntityCellTopology Topology) {
		const auto [Color, Material] = QmEntitySurfaceFill(Type, Params, false);
		QmEntityDrawSurfaceCell(pGraphics, Params, X, Y, Topology, Color, Material, Outlines.m_Rounded, Outlines.m_ArcSegments);
	});
	pGraphics->TrianglesEnd();
	if(g_Config.m_QmEntitySurfaceOutline)
	{
		pGraphics->QuadsBegin();
		ForEach([&](int X, int Y, int Type, SQmEntityCellTopology Topology) {
			if(Topology.Neighbors() != QM_ENTITY_INTERIOR_NEIGHBORS || Topology.OwnedFillets())
				Outlines.Draw(pGraphics, X, Y, Type, Topology, Outlines.ForType(Type));
		});
		pGraphics->QuadsEnd();
	}
	pGraphics->MapScreen(Previous);
}

static bool FilterBaseEntityAlphaTile(unsigned char Index, void *pUser)
{
	(void)pUser;
	return !IsSpecialEntityAlphaTile(Index);
}

// 程序化墙体接管贴图时，基础层不再提交 Solid / Nohook，避免圆角处漏出原贴图。
static bool QmEntityIsSpawnTile(int Index)
{
	return Index >= ENTITY_OFFSET + ENTITY_SPAWN && Index <= ENTITY_OFFSET + ENTITY_SPAWN_BLUE;
}

static bool QmEntityIsProceduralMarker(int Index)
{
	return QmEntityIsSpawnTile(Index);
}

static bool FilterBaseEntityAlphaTileNoWalls(unsigned char Index, void *pUser)
{
	return FilterBaseEntityAlphaTile(Index, pUser) && !QmEntityIsWallTile(Index) && !QmEntityIsProceduralMarker(Index);
}

static bool FilterBaseEntityAlphaTileNoMarkers(unsigned char Index, void *pUser)
{
	return FilterBaseEntityAlphaTile(Index, pUser) && !QmEntityIsProceduralMarker(Index);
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

CMapLoadTask CRenderLayerEntityBase::BuildProceduralGrid()
{
	CMapLoadSliceBudget SliceBudget;
	m_ProceduralGridBuilt = true;
	m_ProceduralSurfaceVisibility = ~0u;
	m_ProceduralSurfaceEdges.Clear();
	m_ProceduralFillCells.Clear();
	m_ProceduralWallRuns.Clear();
	m_vProceduralGrid.clear();
	m_GradientRegions.Clear();
	m_vProceduralSurfaceTopology.clear();
	m_ProceduralGridSize = {0, 0};
	m_HasWallTiles = false;
	if(m_pTiles == nullptr || m_pLayerTilemap == nullptr || m_pLayerTilemap->m_Width <= 0 || m_pLayerTilemap->m_Height <= 0)
		co_return;

	const size_t Width = (size_t)m_pLayerTilemap->m_Width;
	const size_t Height = (size_t)m_pLayerTilemap->m_Height;
	constexpr size_t MaxTiles = 4096 * 4096;
	if(Width > std::numeric_limits<size_t>::max() / Height)
		co_return;
	const size_t NumTiles = Width * Height;
	if(NumTiles > MaxTiles)
		co_return;

	try
	{
		m_vProceduralGrid.reserve(NumTiles);
		m_vProceduralSurfaceTopology.reserve(NumTiles);
	}
	catch(const std::bad_alloc &)
	{
		m_vProceduralGrid.clear();
		m_vProceduralSurfaceTopology.clear();
		co_return;
	}
	for(size_t i = 0; i < NumTiles; ++i)
	{
		if(i % 256 == 0 && SliceBudget.Expired())
			co_await std::suspend_always{};
		m_vProceduralGrid.push_back(0);
		m_vProceduralSurfaceTopology.push_back(0);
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
	auto GetType = [&](int X, int Y) {
		X = std::clamp(X, 0, (int)Width - 1);
		Y = std::clamp(Y, 0, (int)Height - 1);
		return QmEntityGridType(m_vProceduralGrid[(size_t)Y * Width + X]);
	};
	for(int Y = 0; Y < (int)Height; ++Y)
	{
		for(int X = 0; X < (int)Width; ++X)
		{
			if(X % 256 == 0 && SliceBudget.Expired())
				co_await std::suspend_always{};
			int &Cell = m_vProceduralGrid[(size_t)Y * Width + X];
			const int Type = QmEntityGridType(Cell);
			const bool Wall = QmEntityGridIsWallBlock(Type);
			if(!Wall && !QmEntityGridIsBlock(Type))
				continue;
			const auto Topology = QmBuildEntityCellTopology(X, Y, [&](int NeighborX, int NeighborY) {
				const int Neighbor = GetType(NeighborX, NeighborY);
				return Wall ? QmEntityGridIsWallBlock(Neighbor) : QmEntityGridIsBlock(Neighbor);
			});
			Cell |= Topology.Packed() << QM_ENTITY_TOPOLOGY_SHIFT;
		}
	}
	m_ProceduralGridSize = {m_pLayerTilemap->m_Width, m_pLayerTilemap->m_Height};
	if(Graphics()->HasProceduralEntityBatch())
	{
		try
		{
			for(int Y = 0; Y < m_ProceduralGridSize.y; ++Y)
				for(int X = 0; X < m_ProceduralGridSize.x; ++X)
				{
					if(X % 256 == 0 && SliceBudget.Expired())
						co_await std::suspend_always{};
					if(QmEntityGridCategory(QmEntityGridType(m_vProceduralGrid[static_cast<size_t>(Y) * Width + X])) != CQmEntityOverlayBuildPlan::NUM_CATEGORIES)
						m_ProceduralFillCells.Add(X, Y, {});
				}
			m_ProceduralFillCells.Finish();
		}
		catch(const std::bad_alloc &)
		{
			m_ProceduralFillCells.Clear();
		}
	}
	co_await UpdateProceduralSurfaceTopology();
}

void CRenderLayerEntityBase::SetProceduralSurfaceTele(const CMapItemLayerTilemap *pTele)
{
	if(pTele && pTele->m_Width == m_pLayerTilemap->m_Width && pTele->m_Height == m_pLayerTilemap->m_Height)
		m_ProceduralSurfaceTeleData = pTele->m_Tele;
}

unsigned CRenderLayerEntityBase::ProceduralSurfaceVisibility() const
{
	unsigned Visibility = 0;
	for(int Type = 1; Type <= CQmEntityOverlayBuildPlan::NUM_CATEGORIES; ++Type)
	{
		if(QmEntityGridIsBlock(Type) && QmEntityProceduralFillAlpha(QmEntityGridCategory(Type)) > 0)
			Visibility |= 1u << Type;
	}
	if(g_Config.m_QmEntityWallAlpha > 0)
		Visibility |= (1u << QM_ENTITY_GRID_WALL_SOLID) | (1u << QM_ENTITY_GRID_WALL_NOHOOK);
	const bool TeleVisible = m_ProceduralSurfaceTeleData >= 0 && g_Config.m_QmEntityOverlayTeleAlpha > 0;
	const bool CheckpointVisible = m_ProceduralSurfaceTeleData >= 0 && g_Config.m_QmEntityOverlayTeleCheckpointAlpha > 0;
	const bool ExtendMapBoundary = g_Config.m_QmEntityMapEdgeExtend != 0;
	Visibility |= (static_cast<unsigned>(TeleVisible) << 16) | (static_cast<unsigned>(CheckpointVisible) << 17) |
		      (static_cast<unsigned>(ExtendMapBoundary) << 18);
	return Visibility;
}

void CRenderLayerEntityBase::EnsureProceduralSurfaceTopology(bool NeedGradientRegions)
{
	if(!m_vProceduralGrid.empty() && (ProceduralSurfaceVisibility() != m_ProceduralSurfaceVisibility || (NeedGradientRegions && !m_GradientRegions.Attempted())))
		UpdateProceduralSurfaceTopology(NeedGradientRegions).Finish();
}

CMapLoadTask CRenderLayerEntityBase::UpdateProceduralSurfaceTopology(bool NeedGradientRegions)
{
	if(m_vProceduralGrid.empty())
		co_return;
	CMapLoadSliceBudget SliceBudget;
	const unsigned Visibility = ProceduralSurfaceVisibility();
	const bool TeleVisible = (Visibility & (1u << 16)) != 0;
	const bool CheckpointVisible = (Visibility & (1u << 17)) != 0;
	const bool ExtendMapBoundary = (Visibility & (1u << 18)) != 0;
	const bool TopologyChanged = Visibility != m_ProceduralSurfaceVisibility;
	if(!TopologyChanged && (!NeedGradientRegions || m_GradientRegions.Attempted()))
		co_return;
	if(TopologyChanged)
	{
		m_ProceduralSurfaceVisibility = Visibility;
		m_ProceduralSurfaceEdges.Clear();
		m_GradientRegions.Clear();
	}

	const int Width = m_ProceduralGridSize.x;
	const int Height = m_ProceduralGridSize.y;
	const CTeleTile *pTeleTiles = nullptr;
	size_t TeleBytes = 0;
	if((TeleVisible || CheckpointVisible) && CheckedDataSize(m_vProceduralGrid.size(), sizeof(CTeleTile), TeleBytes) &&
		m_pMap->GetDataSize(m_ProceduralSurfaceTeleData) >= static_cast<int>(TeleBytes))
		pTeleTiles = static_cast<const CTeleTile *>(m_pMap->GetData(m_ProceduralSurfaceTeleData));
	const CTile *pPeerTiles = nullptr;
	if(m_pProceduralSurfacePeer && m_ProceduralSurfacePeerData >= 0 &&
		m_pProceduralSurfacePeer->m_Width == Width && m_pProceduralSurfacePeer->m_Height == Height &&
		m_pMap->GetDataSize(m_ProceduralSurfacePeerData) >= (int)(m_vProceduralGrid.size() * sizeof(CTile)))
		pPeerTiles = static_cast<const CTile *>(m_pMap->GetData(m_ProceduralSurfacePeerData));

	auto Visible = [Visibility](int Type) { return (Visibility & (1u << Type)) != 0; };
	auto GetMaterial = [&](int X, int Y) {
		if(X < 0 || Y < 0 || X >= Width || Y >= Height)
			return 0;
		const size_t Index = (size_t)Y * Width + X;
		const int Own = QmEntityGridType(m_vProceduralGrid[Index]);
		const auto OwnOrTele = [&] {
			if(Visible(Own))
				return Own;
			return pTeleTiles && QmEntityVisibleTeleEntrance(pTeleTiles[Index].m_Type, TeleVisible, CheckpointVisible) ?
				       static_cast<int>(QM_ENTITY_SURFACE_TELE_ENTRANCE) :
				       0;
		};
		if(!pPeerTiles)
			return OwnOrTele();
		const int Tile = pPeerTiles[Index].m_Index;
		const auto Category = CQmEntityOverlayBuildPlan::Classify(Tile);
		if(Tile != TILE_SOLID && Tile != TILE_NOHOOK && Category == CQmEntityOverlayBuildPlan::NUM_CATEGORIES)
			return OwnOrTele();
		int Peer = (int)Category + 1;
		if(Tile == TILE_SOLID || Tile == TILE_NOHOOK)
			Peer = Tile == TILE_SOLID ? QM_ENTITY_GRID_WALL_SOLID : QM_ENTITY_GRID_WALL_NOHOOK;
		if(Visible(Peer) && (m_ProceduralSurfacePeerIsFront || !Visible(Own)))
			return Peer;
		return OwnOrTele();
	};
	if(NeedGradientRegions)
		m_GradientRegions.Ensure(Width, Height, [&](size_t Index) { return GetMaterial((int)(Index % Width), (int)(Index / Width)); });
	if(!TopologyChanged)
		co_return;
	const auto BuildSurface = [&](std::span<unsigned> Topology) -> CMapLoadTask {
		for(size_t Index = 0; Index < Topology.size(); Index += 4096)
		{
			if(SliceBudget.Expired())
				co_await std::suspend_always{};
			std::fill_n(Topology.begin() + Index, std::min<size_t>(4096, Topology.size() - Index), 0u);
		}
		for(int Y = 0; Y <= Height; ++Y)
		{
			if(SliceBudget.Expired())
				co_await std::suspend_always{};
			QmAccumulateEntitySurfaceTopologyRow(Width, Height, Y, Topology, GetMaterial, ExtendMapBoundary);
		}
	};
	std::span<const unsigned> SurfaceTopology = m_vProceduralSurfaceTopology;
	if(m_pSharedSurfaceTopology && pPeerTiles)
	{
		auto &Shared = *m_pSharedSurfaceTopology;
		try
		{
			if(Shared.m_Visibility != Visibility || Shared.m_vCells.size() != m_vProceduralGrid.size())
			{
				Shared.m_vCells.reserve(m_vProceduralGrid.size());
				while(Shared.m_vCells.size() < m_vProceduralGrid.size())
				{
					if(SliceBudget.Expired())
						co_await std::suspend_always{};
					Shared.m_vCells.resize(std::min(m_vProceduralGrid.size(), Shared.m_vCells.size() + 4096));
				}
				co_await BuildSurface(Shared.m_vCells);
				Shared.m_Visibility = Visibility;
			}
			SurfaceTopology = Shared.m_vCells;
		}
		catch(const std::bad_alloc &)
		{
			Shared.m_Visibility = ~0u;
		}
	}
	if(SurfaceTopology.data() == m_vProceduralSurfaceTopology.data())
		co_await BuildSurface(m_vProceduralSurfaceTopology);
	bool CacheEdges = true;
	for(int Y = 0; Y < Height; ++Y)
	{
		for(int X = 0; X < Width; ++X)
		{
			if(X % 256 == 0 && SliceBudget.Expired())
				co_await std::suspend_always{};
			const size_t Index = (size_t)Y * Width + X;
			if(Visible(QmEntityGridType(m_vProceduralGrid[Index])))
			{
				auto Topology = SQmEntityCellTopology{SurfaceTopology[Index]};
				if((Topology.OwnedFillets() || Topology.MaterialSeams()) && GetMaterial(X, Y) != QmEntityGridType(m_vProceduralGrid[Index]))
					Topology.RemoveOwnedFilletsAndMaterialSeams();
				m_vProceduralSurfaceTopology[Index] = Topology.Packed();
				if(CacheEdges)
				{
					try
					{
						m_ProceduralSurfaceEdges.Add(X, Y, Topology);
					}
					catch(const std::bad_alloc &)
					{
						m_ProceduralSurfaceEdges.Clear();
						CacheEdges = false;
					}
				}
			}
			else
				m_vProceduralSurfaceTopology[Index] = 0;
		}
	}
	if(CacheEdges)
		m_ProceduralSurfaceEdges.Finish();
	m_ProceduralWallRuns.Clear();
	if(m_HasWallTiles && Graphics()->HasProceduralEntityBatch())
	{
		try
		{
			co_await m_ProceduralWallRuns.BuildSliced(Width, Height, m_vProceduralGrid, m_vProceduralSurfaceTopology);
		}
		catch(const std::bad_alloc &)
		{
			m_ProceduralWallRuns.Clear();
		}
	}
}

void CRenderLayerEntityBase::UnloadProceduralSurfaces()
{
	m_ProceduralSurfaceEdges.Clear();
	m_ProceduralFillCells.Clear();
	m_vProceduralMarkers.clear();
	if(m_VisualTilesWithoutWalls.has_value())
	{
		m_VisualTilesWithoutWalls->Unload();
		m_VisualTilesWithoutWalls.reset();
	}
	if(m_VisualTilesWithoutMarkers)
	{
		m_VisualTilesWithoutMarkers->Unload();
		m_VisualTilesWithoutMarkers.reset();
	}
	m_ProceduralGridBuilt = false;
	m_DistantSurfacesReady = false;
	for(auto &Visuals : m_aDistantSurfaces)
	{
		if(Visuals)
			Visuals->Unload();
		Visuals.reset();
	}
	m_ProceduralWallRuns.Clear();
	m_vProceduralGrid.clear();
	m_GradientRegions.Clear();
	m_vProceduralSurfaceTopology.clear();
	m_ProceduralGridSize = {0, 0};
}

void CRenderLayerEntityBase::RenderProceduralEntities(const CRenderLayerParams &Params)
{
	if(RenderBufferedProceduralSurfaces(Params, false))
	{
		QmEntityDrawMapEdgeExtension(Graphics(), Params, m_ProceduralGridSize.x, m_ProceduralGridSize.y, false, [&](int X, int Y) {
			return QmEntityGridType(m_vProceduralGrid[(size_t)Y * m_ProceduralGridSize.x + X]);
		});
		return;
	}
	if(!m_ProceduralGridBuilt)
		BuildProceduralGrid().Finish();
	if(m_vProceduralGrid.empty() || m_pTiles == nullptr || m_ProceduralGridSize.x <= 0 || m_ProceduralGridSize.y <= 0 || Params.m_EntityOverlayVal <= 0)
		return;
	if(Graphics()->HasProceduralEntityBatch())
	{
		RenderProceduralEntitiesGpu(Params);
		return;
	}

	const int Style = g_Config.m_QmEntityRenderStyle;
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const auto Range = MapRenderScreen::TileRange(ScreenX0, ScreenY0, ScreenX1, ScreenY1, 32.0f, MapRenderScreen::ETileRangeMode::IMMEDIATE);
	if(!Range)
		return;

	const int StartX = std::max(Range->m_X0, 0);
	const int StartY = std::max(Range->m_Y0, 0);
	const int EndX = std::min(Range->m_X1, m_ProceduralGridSize.x);
	const int EndY = std::min(Range->m_Y1, m_ProceduralGridSize.y);

	const int Width = m_ProceduralGridSize.x;
	EnsureProceduralSurfaceTopology();
	const float PixelScale = QmEntityPixelsPerWorldUnit(Graphics());
	const int ArcSegments = QmEntityArcSegments(ENTITY_CORNER_RADIUS * PixelScale);
	const bool RoundedCorners = QmEntityUseRoundedCorners(PixelScale, Params);
	constexpr bool UseMaterialTexture = false;
	auto GetCategory = [&](int X, int Y) {
		return QmEntityGridCategory(QmEntityGridType(m_vProceduralGrid[(size_t)Y * Width + X]));
	};
	auto Surface = [&](int X, int Y) {
		const size_t Index = (size_t)Y * Width + X;
		return SQmEntityCellTopology{m_vProceduralSurfaceTopology[Index]};
	};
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
			ColorRGBA Color = QmEntityCategoryFillColor(Params, Category);
			if(Color.a <= 0.0f)
				continue;

			const SQmEntityMotion Motion = QmResolveEntityMotion(Style, QmEntityMotionLevel(), Category, Params.m_EntityTime, DistanceToCell(X, Y));
			const SQmEntityMaterial Material = QmEntityMaterialForCategory(UseMaterialTexture, Category, Motion);

			if(QmEntityIsBlockCategory(Category))
			{
				const auto Topology = Surface(X, Y);
				QmEntityDrawSurfaceCell(Graphics(), Params, X, Y, Topology, Color, Material, RoundedCorners, ArcSegments);
			}
			else if(Category == CQmEntityOverlayBuildPlan::START)
			{
				QmEntityDrawMosaic(Graphics(), X * 32.0f, Y * 32.0f, m_pTiles[(size_t)Y * Width + X].m_Flags, Color, true);
			}
			else if(Category == CQmEntityOverlayBuildPlan::FINISH)
			{
				QmEntityDrawMosaic(Graphics(), X * 32.0f, Y * 32.0f, 0, Color, false);
			}
		}
	}
	Graphics()->TrianglesEnd();
	QmEntityDrawMapEdgeExtension(Graphics(), Params, Width, m_ProceduralGridSize.y, false, [&](int X, int Y) {
		return QmEntityGridType(m_vProceduralGrid[(size_t)Y * Width + X]);
	});
}

void CRenderLayerEntityBase::AppendProceduralEntityQuad(float X, float Y, float Width, float Height, unsigned Packed, unsigned BoundaryMask)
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
	const GL_SColor Color((unsigned char)(Packed & 0xFFu), (unsigned char)((Packed >> 8) & 0xFFu), (unsigned char)BoundaryMask, 255);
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
	BatchParams.m_Params0 = vec4(Params.m_EntityTime, std::max(Params.m_Zoom, 0.001f), (float)QmEntityMotionLevel(), g_Config.m_QmEntityRenderStyle == QM_ENTITY_STYLE_ENAMEL ? 1.0f : 0.0f);
	BatchParams.m_Params1 = vec4(0.0f, Params.m_EntityLocalPos.x, Params.m_EntityLocalPos.y, 0.0f);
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
		BuildProceduralGrid().Finish();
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
	EnsureProceduralSurfaceTopology();
	const float PixelScale = QmEntityPixelsPerWorldUnit(Graphics());
	const int ArcSegments = QmEntityArcSegments(ENTITY_CORNER_RADIUS * PixelScale);
	const bool RoundedCorners = QmEntityUseRoundedCorners(PixelScale, Params);
	auto Surface = [&](size_t Index) {
		return SQmEntityCellTopology{m_vProceduralSurfaceTopology[Index]};
	};
	SQmEntityBatchPalette Palette;
	SQmEntityMotion aMotion[CQmEntityOverlayBuildPlan::NUM_CATEGORIES];
	const int MotionLevel = QmEntityMotionLevel();
	for(int Category = 0; Category < CQmEntityOverlayBuildPlan::NUM_CATEGORIES; ++Category)
	{
		const auto CategoryEnum = static_cast<CQmEntityOverlayBuildPlan::ECategory>(Category);
		Palette.m_aCategories[Category] = QmEntityCategoryFillColor(Params, CategoryEnum);
		if(g_Config.m_QmEntityRenderStyle == QM_ENTITY_STYLE_ENAMEL && (CategoryEnum == CQmEntityOverlayBuildPlan::START || CategoryEnum == CQmEntityOverlayBuildPlan::FINISH))
			Palette.m_aCategories[Category] = QmEntityEnamelMosaicBase(CategoryEnum == CQmEntityOverlayBuildPlan::START, g_Config.m_QmEntityCustomColors != 0, Palette.m_aCategories[Category]);
		aMotion[Category] = QmResolveEntityMotion(1, MotionLevel, CategoryEnum, Params.m_EntityTime, 3.0f);
	}
	m_vProceduralEntityVertices.clear();
	constexpr size_t BatchVertices = 4096 * 4;
	try
	{
		m_vProceduralEntityVertices.reserve(std::min(BatchVertices, (size_t)(EndX - StartX) * (EndY - StartY) * 4));
	}
	catch(const std::bad_alloc &)
	{
		m_vProceduralEntityVertices.clear();
		return;
	}

	int RunRow = StartY;
	int RunEnd = StartX;
	m_ProceduralFillCells.ForEach(StartX, StartY, EndX, EndY, [&](int CellX, int Y) {
		if(Y != RunRow)
		{
			RunRow = Y;
			RunEnd = StartX;
		}
		if(CellX < RunEnd)
			return;
		int X = CellX + 1;
		const int *pRow = &m_vProceduralGrid[(size_t)Y * Width];
		const int Cell = pRow[CellX];
		const auto Category = QmEntityGridCategory(QmEntityGridType(Cell));
		if(!QmEntityProceduralFillReplacesCategory(1, Category) || Palette.m_aCategories[Category].a <= 0.0f)
			return;
		if(QmEntityIsBlockCategory(Category))
		{
			const size_t Row = (size_t)Y * Width;
			const auto Topology = Surface(Row + CellX);
			if(RoundedCorners && Topology.CellSeams())
				return;
			const unsigned Neighbors = Topology.Neighbors();
			if(QmEntityCanJoinHorizontalRun(Neighbors))
			{
				const int Type = QmEntityGridType(Cell);
				while(X < EndX && QmEntityGridType(pRow[X]) == Type && Surface(Row + X).Neighbors() == Neighbors &&
					(!RoundedCorners || !Surface(Row + X).CellSeams()))
					++X;
			}
			const unsigned Packed = QmEntityPackCellBits(RoundedCorners ? QmEntityRoundedCornerMask(Neighbors) : 0, (int)Category);
			const unsigned Boundary = QmEntityBatchBoundaryMask(Neighbors);
			AppendProceduralEntityQuad(CellX * 32.0f, Y * 32.0f, (X - CellX) * 32.0f, 32.0f, Packed, Boundary);
		}
		else if(Category == CQmEntityOverlayBuildPlan::FINISH)
		{
			auto IsFinish = [&](int TileX, int TileY) {
				return TileX >= 0 && TileX < Width && TileY >= 0 && TileY < Height &&
				       QmEntityGridCategory(QmEntityGridType(m_vProceduralGrid[(size_t)TileY * Width + TileX])) == CQmEntityOverlayBuildPlan::FINISH;
			};
			auto VerticalNeighbors = [&](int TileX) -> unsigned {
				return (IsFinish(TileX, Y - 1) ? QM_ENTITY_NEIGHBOR_TOP : 0u) |
				       (IsFinish(TileX, Y + 1) ? QM_ENTITY_NEIGHBOR_BOTTOM : 0u);
			};
			unsigned Neighbors = VerticalNeighbors(CellX);
			while(X < EndX && IsFinish(X, Y) && VerticalNeighbors(X) == Neighbors)
				++X;
			if(IsFinish(CellX - 1, Y))
				Neighbors |= QM_ENTITY_NEIGHBOR_LEFT;
			if(IsFinish(X, Y))
				Neighbors |= QM_ENTITY_NEIGHBOR_RIGHT;
			const unsigned Packed = QmEntityPackCellBits(0, (int)Category, false, false, 100);
			AppendProceduralEntityQuad(CellX * 32.0f, Y * 32.0f, (X - CellX) * 32.0f, 32.0f, Packed, QmEntityBatchBoundaryMask(Neighbors));
		}
		else if(Category == CQmEntityOverlayBuildPlan::START)
		{
			const unsigned char Flags = m_pTiles[(size_t)Y * Width + CellX].m_Flags;
			const bool Horizontal = (Flags & TILEFLAG_ROTATE) != 0;
			const bool Reverse = Horizontal ? (Flags & TILEFLAG_XFLIP) != 0 : (Flags & TILEFLAG_YFLIP) != 0;
			const unsigned Packed = QmEntityPackCellBits(0, (int)Category, Horizontal, Reverse, 100);
			AppendProceduralEntityQuad(CellX * 32.0f, Y * 32.0f, 32.0f, 32.0f, Packed);
		}
		RunEnd = X;
		if(m_vProceduralEntityVertices.size() == BatchVertices)
			FlushProceduralEntityBatch(Params, Palette);
	});
	FlushProceduralEntityBatch(Params, Palette);

	// 凹角补料仍是 4px 小三角扇；它只有少量格子，保留 CPU 路径比在片元里
	// 再推一套四象限 SDF 更稳定，也继续复用同一张程序化材质。
	if(RoundedCorners)
	{
		constexpr bool Textured = false;
		Graphics()->TextureClear();
		Graphics()->BlendNormal();
		Graphics()->TrianglesBegin();
		m_ProceduralSurfaceEdges.ForEach(StartX, StartY, EndX, EndY, [&](int X, int Y) {
			const int Cell = m_vProceduralGrid[(size_t)Y * Width + X];
			const auto Topology = Surface((size_t)Y * Width + X);
			const unsigned Fillets = Topology.OwnedFillets();
			if(Fillets == 0 && Topology.MaterialSeams() == 0)
				return;
			const auto Category = QmEntityGridCategory(QmEntityGridType(Cell));
			if(!QmEntityIsBlockCategory(Category))
				return;
			const ColorRGBA &CategoryColor = Palette.m_aCategories[(int)Category];
			if(CategoryColor.a <= 0.0f)
				return;
			const SQmEntityMotion &Motion = aMotion[Category];
			const ColorRGBA Color = CategoryColor;
			const SQmEntityMaterial Material = QmEntityMaterialForCategory(Textured, Category, Motion);
			if(Topology.CellSeams())
				QmEntityDrawSeamedCell(Graphics(), X, Y, Topology, Color, Material, ArcSegments, [&](int Type) { return QmEntitySurfaceFill(Type, Params, Textured); });
			QmEntityDrawSurfaceFillets(Graphics(), X, Y, Topology, Color, Material, ArcSegments, [&](int Type) { return QmEntitySurfaceFill(Type, Params, Textured); });
		});
		Graphics()->TrianglesEnd();
	}

	Graphics()->TextureClear();
	QmEntityDrawMapEdgeExtension(Graphics(), Params, Width, Height, false, [&](int X, int Y) {
		return QmEntityGridType(m_vProceduralGrid[(size_t)Y * Width + X]);
	});
}

bool CRenderLayerEntityBase::ShouldRenderProceduralWallFill(const CRenderLayerParams &Params)
{
	if(!UseProceduralWallSurface() || Params.m_EntityOverlayVal <= 0)
		return false;
	if(!m_ProceduralGridBuilt)
		BuildProceduralGrid().Finish();
	EnsureProceduralSurfaceTopology();
	return m_HasWallTiles;
}

bool CRenderLayerEntityBase::UseProceduralWallSurface() const
{
	return QmEntityRenderStyleUsesProceduralFill(g_Config.m_QmEntityRenderStyle);
}

CMapLoadTask CRenderLayerEntityBase::PrepareProceduralMarkers()
{
	m_vProceduralMarkers.clear();
	CMapLoadSliceBudget SliceBudget;
	const int Width = m_pLayerTilemap->m_Width;
	const int Height = m_pLayerTilemap->m_Height;
	for(int Row = 0; Row < Height; ++Row)
	{
		for(int Column = 0; Column < Width; ++Column)
		{
			if(Column % 256 == 0 && SliceBudget.Expired())
				co_await std::suspend_always{};
			if(QmEntityIsProceduralMarker(m_pTiles[(size_t)Row * Width + Column].m_Index))
				m_vProceduralMarkers.emplace_back(Column, Row);
		}
	}
}

void CRenderLayerEntityBase::RenderProceduralMarkers(const CRenderLayerParams &Params)
{
	if(!QmEntityRenderStyleUsesProceduralFill(g_Config.m_QmEntityRenderStyle) || m_vProceduralMarkers.empty() || Params.m_EntityOverlayVal <= 0)
		return;
	float X0, Y0, X1, Y1;
	Graphics()->GetScreen(&X0, &Y0, &X1, &Y1);
	const auto Range = MapRenderScreen::TileRange(X0, Y0, X1, Y1, 32.0f, MapRenderScreen::ETileRangeMode::IMMEDIATE);
	if(!Range)
		return;
	const int Width = m_pLayerTilemap->m_Width;
	const ColorRGBA aColors[] = {ColorRGBA(0x9FE6C1, false), ColorRGBA(0xFF8F82, false), ColorRGBA(0x87C0FF, false)};
	auto Marker = std::lower_bound(m_vProceduralMarkers.begin(), m_vProceduralMarkers.end(), Range->m_Y0, [](ivec2 Position, int Row) { return Position.y < Row; });
	if(Marker == m_vProceduralMarkers.end() || Marker->y >= Range->m_Y1)
		return;
	const bool Enamel = g_Config.m_QmEntityRenderStyle == QM_ENTITY_STYLE_ENAMEL;
	const int ArcSegments = QmEntityArcSegments(12.0f * QmEntityPixelsPerWorldUnit(Graphics()));
	Graphics()->TextureClear();
	Graphics()->BlendNormal();
	Graphics()->QuadsBegin();
	const float Alpha = QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, 100);
	for(; Marker != m_vProceduralMarkers.end() && Marker->y < Range->m_Y1; ++Marker)
	{
		if(Marker->x < Range->m_X0 || Marker->x >= Range->m_X1)
			continue;
		const int Index = m_pTiles[(size_t)Marker->y * Width + Marker->x].m_Index;
		const float Left = Marker->x * 32.0f;
		const float Top = Marker->y * 32.0f;
		const ColorRGBA Color = aColors[Index - ENTITY_OFFSET - ENTITY_SPAWN].WithAlpha(Alpha);
		if(Enamel)
		{
			Graphics()->SetColor(Color.WithAlpha(Alpha * 0.5f));
			Graphics()->DrawCircle(Left + 16.0f, Top + 16.0f, 12.5f, 4 * ArcSegments);
			Graphics()->SetColor(ColorRGBA(1.0f, 1.0f, 1.0f, Alpha * 0.28f));
			Graphics()->DrawCircle(Left + 16.0f, Top + 16.0f, 5.5f, 4 * ArcSegments);
			continue;
		}
		const vec2 Center(Left + 16.0f, Top + 16.0f);
		const vec2 aOffsets[] = {{0.0f, -7.5f}, {-7.5f, 0.0f}, {}, {7.5f, 0.0f}, {0.0f, 7.5f}};
		for(const vec2 Offset : aOffsets)
		{
			const vec2 Point = Center + Offset;
			constexpr float Radius = 3.2f;
			QmEntityDrawQuad(Graphics(), {Point - vec2(0.0f, Radius), Point + vec2(Radius, 0.0f), Point + vec2(0.0f, Radius), Point - vec2(Radius, 0.0f)}, Color, {});
		}
	}
	Graphics()->QuadsEnd();
}

void CRenderLayerEntityBase::RenderProceduralWallFills(const CRenderLayerParams &Params)
{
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

	const int Width = m_ProceduralGridSize.x;
	const float PixelScale = QmEntityPixelsPerWorldUnit(Graphics());
	const int ArcSegments = QmEntityArcSegments(ENTITY_CORNER_RADIUS * PixelScale);
	const bool RoundedCorners = QmEntityUseRoundedCorners(PixelScale, Params);

	const float Alpha = QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityWallAlpha);
	SQmEntityBatchPalette Palette;
	Palette.m_aWalls[0] = QmEntityWallFillColor(Params, 0);
	Palette.m_aWalls[1] = QmEntityWallFillColor(Params, 1);
	if(Alpha <= 0.0f)
		return;

	const bool BufferedFill = !RoundedCorners && RenderBufferedProceduralSurfaces(Params, true);
	if(!BufferedFill && Graphics()->HasProceduralEntityBatch())
	{
		m_vProceduralEntityVertices.clear();
		constexpr size_t BatchVertices = 4096 * 4;
		try
		{
			m_vProceduralEntityVertices.reserve(std::min(BatchVertices, (size_t)(EndX - StartX) * (EndY - StartY) * 4));
		}
		catch(const std::bad_alloc &)
		{
			return;
		}
		const auto Emit = [&](int X, int Y, int RunEnd, int WallCategory, unsigned Neighbors) {
			if(RoundedCorners && SQmEntityCellTopology{m_vProceduralSurfaceTopology[(size_t)Y * Width + X]}.CellSeams())
				return;
			const unsigned Corners = RoundedCorners ? QmEntityRoundedCornerMask(Neighbors) : 0;
			const unsigned Packed = QmEntityPackCellBits(Corners, WallCategory, false, true, 100);
			AppendProceduralEntityQuad(X * 32.0f, Y * 32.0f, (RunEnd - X) * 32.0f, 32.0f, Packed, QmEntityBatchBoundaryMask(Neighbors));
			if(m_vProceduralEntityVertices.size() == BatchVertices)
				FlushProceduralEntityBatch(Params, Palette);
		};
		if(m_ProceduralWallRuns.Valid())
			m_ProceduralWallRuns.ForEach(StartX, StartY, EndX, EndY, Emit);
		else
		{
			for(int Y = StartY; Y < EndY; ++Y)
			{
				const size_t Row = (size_t)Y * Width;
				CQmEntityWallRuns::ScanRow(std::span(m_vProceduralGrid).subspan(Row, Width), std::span(m_vProceduralSurfaceTopology).subspan(Row, Width), StartX, EndX,
					[&](int X, int RunEnd, int Category, unsigned Neighbors) {
						Emit(X, Y, RunEnd, Category, Neighbors);
						return true;
					});
			}
		}
		FlushProceduralEntityBatch(Params, Palette);

		if(RoundedCorners)
		{
			Graphics()->TextureClear();
			Graphics()->BlendNormal();
			Graphics()->TrianglesBegin();
			SQmEntityMaterial Material;
			m_ProceduralSurfaceEdges.ForEach(StartX, StartY, EndX, EndY, [&](int X, int Y) {
				const int Cell = m_vProceduralGrid[(size_t)Y * Width + X];
				const SQmEntityCellTopology Topology{m_vProceduralSurfaceTopology[(size_t)Y * Width + X]};
				const unsigned Fillets = Topology.OwnedFillets();
				const int Type = QmEntityGridType(Cell);
				if((Fillets == 0 && Topology.MaterialSeams() == 0) || !QmEntityGridIsWallBlock(Type))
					return;
				const int WallCategory = QmEntityWallCategory(Type);
				if(Topology.CellSeams())
					QmEntityDrawSeamedCell(Graphics(), X, Y, Topology, Palette.m_aWalls[WallCategory], Material, ArcSegments, [&](int FillType) { return QmEntitySurfaceFill(FillType, Params, false); });
				QmEntityDrawSurfaceFillets(Graphics(), X, Y, Topology, Palette.m_aWalls[WallCategory], Material, ArcSegments, [&](int FillType) { return QmEntitySurfaceFill(FillType, Params, false); });
			});
			Graphics()->TrianglesEnd();
			Graphics()->TextureClear();
		}
	}
	else if(!BufferedFill)
	{
		Graphics()->TextureClear();
		Graphics()->BlendNormal();
		Graphics()->TrianglesBegin();
		const SQmEntityMaterial Material;
		for(int Y = StartY; Y < EndY; ++Y)
		{
			for(int X = StartX; X < EndX; ++X)
			{
				const size_t Index = (size_t)Y * Width + X;
				const int Type = QmEntityGridType(m_vProceduralGrid[Index]);
				if(!QmEntityGridIsWallBlock(Type))
					continue;
				const SQmEntityCellTopology Topology{m_vProceduralSurfaceTopology[Index]};
				const ColorRGBA &Color = Palette.m_aWalls[QmEntityWallCategory(Type)];
				QmEntityDrawSurfaceCell(Graphics(), Params, X, Y, Topology, Color, Material, RoundedCorners, ArcSegments);
			}
		}
		Graphics()->TrianglesEnd();
	}
	QmEntityDrawMapEdgeExtension(Graphics(), Params, Width, m_ProceduralGridSize.y, true, [&](int X, int Y) {
		return QmEntityGridType(m_vProceduralGrid[(size_t)Y * Width + X]);
	});
}

void CRenderLayerEntityBase::RenderSurfaceOutlines(const CRenderLayerParams &Params)
{
	if(!g_Config.m_QmEntitySurfaceOutline || !UseProceduralWallSurface() || m_vProceduralGrid.empty() || Params.m_EntityOverlayVal <= 0)
		return;
	const bool DrawWalls = m_HasWallTiles && (!Graphics()->IsTileBufferingEnabled() || !m_TileAndQuadBuffering || m_VisualTilesWithoutWalls.has_value());
	const bool DrawEntities = !UseDistantProceduralSurfaces(false);
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const auto Range = MapRenderScreen::TileRange(ScreenX0, ScreenY0, ScreenX1, ScreenY1, 32.0f, MapRenderScreen::ETileRangeMode::IMMEDIATE);
	if(!Range || (!DrawWalls && !DrawEntities))
		return;
	const int StartX = std::max(Range->m_X0, 0);
	const int StartY = std::max(Range->m_Y0, 0);
	const int EndX = std::min(Range->m_X1, m_ProceduralGridSize.x);
	const int EndY = std::min(Range->m_Y1, m_ProceduralGridSize.y);
	if(StartX >= EndX || StartY >= EndY)
		return;
	const SQmEntitySurfaceOutlines Outlines(Params, m_GradientRegions, m_ProceduralGridSize, QmEntityPixelsPerWorldUnit(Graphics()));
	const int MotionLevel = QmEntityMotionLevel();
	EnsureProceduralSurfaceTopology(Outlines.m_HasGradient);
	Graphics()->TextureClear();
	Graphics()->BlendNormal();
	Graphics()->QuadsBegin();
	m_ProceduralSurfaceEdges.ForEach(StartX, StartY, EndX, EndY, [&](int X, int Y) {
		const size_t Index = (size_t)Y * m_ProceduralGridSize.x + X;
		const int Type = QmEntityGridType(m_vProceduralGrid[Index]);
		const bool Wall = QmEntityGridIsWallBlock(Type);
		const auto Category = QmEntityGridCategory(Type);
		if(Wall ? !DrawWalls : !DrawEntities || !QmEntityIsBlockCategory(Category))
			return;
		const SQmEntityCellTopology Topology{m_vProceduralSurfaceTopology[Index]};
		const unsigned Neighbors = Topology.Neighbors();
		const unsigned Fillets = Topology.OwnedFillets();
		if(Neighbors == QM_ENTITY_INTERIOR_NEIGHBORS && Fillets == 0)
			return;
		auto Outline = Outlines.ForType(Type);
		const auto Local = Params.m_EntityLocalPos;
		if(!Wall && Category == CQmEntityOverlayBuildPlan::DEATH && Outline.m_Enabled && MotionLevel > 0 &&
			Local.x > (X - 3) * 32.0f && Local.x < (X + 4) * 32.0f &&
			Local.y > (Y - 3) * 32.0f && Local.y < (Y + 4) * 32.0f)
		{
			const vec2 Min(X * 32.0f, Y * 32.0f);
			const vec2 Closest(std::clamp(Local.x, Min.x, Min.x + 32.0f), std::clamp(Local.y, Min.y, Min.y + 32.0f));
			const auto Motion = QmResolveEntityMotion(1, MotionLevel, Category, Params.m_EntityTime, distance(Closest, Local) / 32.0f);
			Outline.m_Color = QmEntityOutlineStyle(Params, Category).m_Color;
			Outline.m_Brightness = Motion.m_Brightness;
			Outline.m_Color = QmEntityApplyBrightness(Outline.m_Color, Motion.m_Brightness);
		}
		Outlines.Draw(Graphics(), X, Y, Type, Topology, Outline);
	});
	Graphics()->QuadsEnd();
}

CMapLoadTask CRenderLayerEntityBase::PrepareDistantProceduralSurfaces(const CQmEntityOverlayBuildPlan &Plan, bool HasWalls)
{
	if(!Graphics()->HasProceduralEntityBatch() || !Graphics()->IsTileBufferingEnabled() || !m_TileAndQuadBuffering)
		co_return;

	constexpr int64_t MaxCells = 1024 * 1024;
	if(static_cast<int64_t>(m_pLayerTilemap->m_Width) * m_pLayerTilemap->m_Height > MaxCells)
		co_return;

	constexpr int NumCategories = CQmEntityOverlayBuildPlan::NUM_CATEGORIES;
	const std::optional<CClipRegion> LayerClip = m_LayerClip;
	bool UploadFailed = false;
	auto Upload = [&](int Slot, FTileFilter Filter) -> CMapLoadTask {
		bool HasTiles = false;
		const auto TrackSelection = [&](unsigned char Index, unsigned char Flags, int Angle, unsigned int X, unsigned int Y, int Overlay) {
			const bool Selected = Filter(Index, Flags, Angle, X, Y, Overlay);
			HasTiles |= Selected;
			return Selected;
		};
		co_await UploadTileData(m_aDistantSurfaces[Slot], 0, false, false, TrackSelection, true);
		m_LayerClip = LayerClip;
		const auto &Visuals = m_aDistantSurfaces[Slot];
		UploadFailed |= HasTiles && (!Visuals || Visuals->m_BufferContainerIndex < 0);
	};
	if(HasWalls)
	{
		co_await Upload(NumCategories, [](unsigned char Index, unsigned char, int, unsigned int, unsigned int, int) { return Index == TILE_SOLID; });
		co_await Upload(NumCategories + 1, [](unsigned char Index, unsigned char, int, unsigned int, unsigned int, int) { return Index == TILE_NOHOOK; });
	}
	for(auto Category = Plan.NextPresent(); Category != CQmEntityOverlayBuildPlan::NUM_CATEGORIES; Category = Plan.NextPresent(Category + 1))
	{
		co_await Upload(Category, [Category](unsigned char Index, unsigned char, int, unsigned int, unsigned int, int) {
			return CQmEntityOverlayBuildPlan::Classify(Index) == Category;
		});
	}
	m_DistantSurfacesReady = !UploadFailed;
}

bool CRenderLayerEntityBase::UseDistantProceduralSurfaces(bool Walls)
{
	constexpr float MaxDistantTilePixels = 5.0f;
	return m_DistantSurfacesReady && Graphics()->IsTileBufferingEnabled() &&
	       (Walls || QmEntityPixelsPerWorldUnit(Graphics()) * 32.0f <= MaxDistantTilePixels);
}

bool CRenderLayerEntityBase::RenderBufferedProceduralSurfaces(const CRenderLayerParams &Params, bool Walls)
{
	if(!UseDistantProceduralSurfaces(Walls))
		return false;

	constexpr int NumCategories = CQmEntityOverlayBuildPlan::NUM_CATEGORIES;
	CRenderLayerParams SurfaceParams = Params;
	SurfaceParams.m_RenderTileBorder = false;
	Graphics()->TextureClear();
	Graphics()->BlendNormal();
	for(int Slot = Walls ? NumCategories : 0; Slot < (Walls ? NumCategories + 2 : NumCategories); ++Slot)
	{
		auto &Visuals = m_aDistantSurfaces[Slot];
		if(!Visuals || Visuals->m_BufferContainerIndex < 0)
			continue;
		ColorRGBA Color;
		if(Walls)
		{
			Color = QmEntityWallFillColor(Params, Slot - NumCategories);
		}
		else
		{
			const auto Category = static_cast<CQmEntityOverlayBuildPlan::ECategory>(Slot);
			Color = QmEntityCategoryFillColor(Params, Category);
			if(g_Config.m_QmEntityRenderStyle == QM_ENTITY_STYLE_ENAMEL && (Category == CQmEntityOverlayBuildPlan::START || Category == CQmEntityOverlayBuildPlan::FINISH))
			{
				Color = QmEntityEnamelMosaicBase(Category == CQmEntityOverlayBuildPlan::START, g_Config.m_QmEntityCustomColors != 0, Color);
				Color = QmEntityEnamelMosaicCell(Color, 0.5f, 0.5f);
			}
			else if(Category == CQmEntityOverlayBuildPlan::START)
				Color.a *= 0.64f;
			else if(Category == CQmEntityOverlayBuildPlan::FINISH)
				Color.a *= 0.675f;
		}
		if(Color.a > 0.0f)
			RenderTileLayer(Color, SurfaceParams, &*Visuals);
	}
	return true;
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

	const int Alpha = g_Config.m_QmEntityOverlayDeathAlpha;
	const ColorRGBA SpecialColor(1.0f, 1.0f, 1.0f, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, Alpha));
	// 七类图块占用互不重叠的格子；颜色相同时共用一对不透明和透明 pass。
	if(SpecialColor == BaseColor && Alpha == g_Config.m_QmEntityOverlayFreezeAlpha && Alpha == g_Config.m_QmEntityOverlayUnfreezeAlpha &&
		Alpha == g_Config.m_QmEntityOverlayDeepFreezeAlpha && Alpha == g_Config.m_QmEntityOverlayDeepUnfreezeAlpha)
	{
		RenderFiltered(BaseColor, [](unsigned char Index, void *) { return IsSpecialEntityAlphaTile(Index); });
	}
	else
	{
		RenderFiltered(ColorRGBA(1.0f, 1.0f, 1.0f, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayDeathAlpha)), FilterDeathAlphaTile);
		RenderFiltered(ColorRGBA(1.0f, 1.0f, 1.0f, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayFreezeAlpha)), FilterFreezeAlphaTile);
		RenderFiltered(ColorRGBA(1.0f, 1.0f, 1.0f, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayUnfreezeAlpha)), FilterUnfreezeAlphaTile);
		RenderFiltered(ColorRGBA(1.0f, 1.0f, 1.0f, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayDeepFreezeAlpha)), FilterDeepFreezeAlphaTile);
		RenderFiltered(ColorRGBA(1.0f, 1.0f, 1.0f, QmComposeEntityOverlayAlpha(Params.m_EntityOverlayVal, g_Config.m_QmEntityOverlayDeepUnfreezeAlpha)), FilterDeepUnfreezeAlphaTile);
		RenderFiltered(BaseColor, FilterStartAlphaTile);
		RenderFiltered(BaseColor, FilterFinishAlphaTile);
	}
	UseTexture(GetTexture());
}

// GAME
CRenderLayerEntityGame::CRenderLayerEntityGame(int GroupId, int LayerId, int Flags, CMapItemLayerTilemap *pLayerTilemap) :
	CRenderLayerEntityBase(GroupId, LayerId, Flags, pLayerTilemap) {}

void CRenderLayerEntityGame::Render(const CRenderLayerParams &Params)
{
	CRenderLayerTile::Render(Params);
	if(!Params.m_DeferEntitySurfaceOutlines)
		RenderSurfaceOutlines(Params);
}

void CRenderLayerEntityGame::SetProceduralSurfacePeer(CMapItemLayerTilemap *pFront)
{
	m_pProceduralSurfacePeer = pFront;
	m_ProceduralSurfacePeerData = pFront ? pFront->m_Front : -1;
	m_ProceduralSurfacePeerIsFront = true;
}

CMapLoadTask CRenderLayerEntityGame::Init()
{
	co_await PrepareProceduralMarkers();
	const std::optional<CClipRegion> LayerClip = m_LayerClip;
	CQmEntityOverlayBuildPlan Plan;
	bool HasWallTiles = false;
	co_await UploadTileData(m_VisualTiles, 0, false, true, [&](unsigned char Index, unsigned char Flags, int AngleRotate, unsigned int x, unsigned int y, int CurOverlay) {
		(void)Flags;
		(void)AngleRotate;
		(void)CurOverlay;
		(void)x;
		(void)y;
		Plan.Record(Index);
		HasWallTiles |= QmEntityIsWallTile(Index);
		return !IsSpecialEntityAlphaTile(Index);
	});
	m_LayerClip = LayerClip;
	if(!m_vProceduralMarkers.empty())
	{
		co_await UploadTileData(m_VisualTilesWithoutMarkers, 0, false, false, [](unsigned char Index, unsigned char, int, unsigned int, unsigned int, int) {
			return FilterBaseEntityAlphaTileNoMarkers(Index, nullptr);
		});
		m_LayerClip = LayerClip;
	}
	if(HasWallTiles)
	{
		co_await UploadTileData(m_VisualTilesWithoutWalls, 0, false, false, [](unsigned char Index, unsigned char, int, unsigned int, unsigned int, int) {
			return FilterBaseEntityAlphaTileNoWalls(Index, nullptr);
		});
		m_LayerClip = LayerClip;
	}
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
	co_await PrepareDistantProceduralSurfaces(Plan, HasWallTiles);
	co_await BuildProceduralGrid();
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
	UnloadProceduralSurfaces();
}

void CRenderLayerEntityGame::RenderTileLayerWithTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params)
{
	const bool WallFill = m_VisualTilesWithoutWalls.has_value() && ShouldRenderProceduralWallFill(Params);
	if(Params.m_RenderTileBorder)
	{
		if(QmEntityRenderStyleUsesProceduralFill(g_Config.m_QmEntityRenderStyle))
		{
			RenderProceduralKillBorder(Params);
			UseTexture(GetTexture());
		}
		else
			RenderKillTileBorder(Color.Multiply(GetDeathBorderColor()));
	}
	const bool Markers = QmEntityRenderStyleUsesProceduralFill(g_Config.m_QmEntityRenderStyle) && m_VisualTilesWithoutMarkers.has_value();
	RenderTileLayer(Color, Params, WallFill ? &*m_VisualTilesWithoutWalls : (Markers ? &*m_VisualTilesWithoutMarkers : nullptr));
	if(WallFill)
		RenderProceduralWallFills(Params);
	RenderProceduralMarkers(Params);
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

	const bool WallFill = ShouldRenderProceduralWallFill(Params);
	const bool Markers = QmEntityRenderStyleUsesProceduralFill(g_Config.m_QmEntityRenderStyle) && !m_vProceduralMarkers.empty();
	RenderFiltered(Color, WallFill ? FilterBaseEntityAlphaTileNoWalls : (Markers ? FilterBaseEntityAlphaTileNoMarkers : FilterBaseEntityAlphaTile));
	if(WallFill)
		RenderProceduralWallFills(Params);
	RenderProceduralMarkers(Params);

	if(Params.m_RenderTileBorder)
	{
		if(QmEntityRenderStyleUsesProceduralFill(g_Config.m_QmEntityRenderStyle))
			RenderProceduralKillBorder(Params);
		else
			RenderMap()->RenderTileRectangle(-BorderRenderDistance, -BorderRenderDistance, m_pLayerTilemap->m_Width + 2 * BorderRenderDistance, m_pLayerTilemap->m_Height + 2 * BorderRenderDistance,
				TILE_AIR, TILE_DEATH,
				32.0f, Color.Multiply(GetDeathBorderColor()), TileRenderFlags | LAYERRENDERFLAG_TRANSPARENT);
	}

	RenderSpecialEntityTilemap(Params, TileRenderFlags, Color);
}

void CRenderLayerEntityGame::RenderProceduralKillBorder(const CRenderLayerParams &Params)
{
	std::array<float, 4> aScreen;
	Graphics()->GetScreen(aScreen.data(), &aScreen[1], &aScreen[2], &aScreen[3]);
	if(!MapRenderScreen::IsValidScreen(aScreen))
		return;

	constexpr float TileSize = 32.0f;
	constexpr float Min = -BorderRenderDistance * TileSize;
	const float Right = (static_cast<float>(m_pLayerTilemap->m_Width) + BorderRenderDistance) * TileSize;
	const float Bottom = (static_cast<float>(m_pLayerTilemap->m_Height) + BorderRenderDistance) * TileSize;
	const auto [LeftX, TopY, RightX, BottomY] = aScreen;
	if(LeftX >= Min && TopY >= Min && RightX <= Right && BottomY <= Bottom)
		return;

	constexpr auto Category = CQmEntityOverlayBuildPlan::DEATH;
	const ColorRGBA Fill = QmEntityCategoryFillColor(Params, Category);
	if(Fill.a <= 0.0f)
		return;

	const float InnerLeft = std::clamp(Min, LeftX, RightX);
	const float InnerRight = std::clamp(Right, LeftX, RightX);
	const float InnerTop = std::clamp(Min, TopY, BottomY);
	const float InnerBottom = std::clamp(Bottom, TopY, BottomY);
	std::array<IGraphics::CQuadItem, 4> aQuads;
	int NumQuads = 0;
	const auto Add = [&](float X0, float Y0, float X1, float Y1) {
		if(X1 > X0 && Y1 > Y0)
			aQuads[NumQuads++] = IGraphics::CQuadItem(X0, Y0, X1 - X0, Y1 - Y0);
	};
	Add(LeftX, TopY, InnerLeft, BottomY);
	Add(InnerRight, TopY, RightX, BottomY);
	Add(InnerLeft, TopY, InnerRight, InnerTop);
	Add(InnerLeft, InnerBottom, InnerRight, BottomY);

	Graphics()->TextureClear();
	Graphics()->BlendNormal();
	Graphics()->QuadsBegin();
	Graphics()->SetColor(Fill);
	Graphics()->QuadsDrawTL(aQuads.data(), NumQuads);
	Graphics()->QuadsEnd();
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

void CRenderLayerEntityFront::SetProceduralSurfacePeer(CMapItemLayerTilemap *pGame)
{
	m_pProceduralSurfacePeer = pGame;
	m_ProceduralSurfacePeerData = pGame ? pGame->m_Data : -1;
}

int CRenderLayerEntityFront::GetDataIndex() const
{
	return m_pLayerTilemap->m_Front;
}

CMapLoadTask CRenderLayerEntityFront::Init()
{
	co_await PrepareProceduralMarkers();
	const std::optional<CClipRegion> LayerClip = m_LayerClip;
	CQmEntityOverlayBuildPlan Plan;
	bool HasWallTiles = false;
	co_await UploadTileData(m_VisualTiles, 0, false, false, [&](unsigned char Index, unsigned char Flags, int AngleRotate, unsigned int x, unsigned int y, int CurOverlay) {
		(void)Flags;
		(void)AngleRotate;
		(void)CurOverlay;
		(void)x;
		(void)y;
		Plan.Record(Index);
		HasWallTiles |= QmEntityIsWallTile(Index);
		return !IsSpecialEntityAlphaTile(Index);
	});
	m_LayerClip = LayerClip;
	if(!m_vProceduralMarkers.empty())
	{
		co_await UploadTileData(m_VisualTilesWithoutMarkers, 0, false, false, [](unsigned char Index, unsigned char, int, unsigned int, unsigned int, int) {
			return FilterBaseEntityAlphaTileNoMarkers(Index, nullptr);
		});
		m_LayerClip = LayerClip;
	}
	if(HasWallTiles)
	{
		co_await UploadTileData(m_VisualTilesWithoutWalls, 0, false, false, [](unsigned char Index, unsigned char, int, unsigned int, unsigned int, int) {
			return FilterBaseEntityAlphaTileNoWalls(Index, nullptr);
		});
		m_LayerClip = LayerClip;
	}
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
	co_await PrepareDistantProceduralSurfaces(Plan, HasWallTiles);
	co_await BuildProceduralGrid();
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
	UnloadProceduralSurfaces();
}

void CRenderLayerEntityFront::Render(const CRenderLayerParams &Params)
{
	CRenderLayerTile::Render(Params);
	if(!Params.m_DeferEntitySurfaceOutlines)
		RenderSurfaceOutlines(Params);
}

void CRenderLayerEntityFront::RenderTileLayerWithTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params)
{
	const bool WallFill = m_VisualTilesWithoutWalls.has_value() && ShouldRenderProceduralWallFill(Params);
	const bool Markers = QmEntityRenderStyleUsesProceduralFill(g_Config.m_QmEntityRenderStyle) && m_VisualTilesWithoutMarkers.has_value();
	RenderTileLayer(Color, Params, WallFill ? &*m_VisualTilesWithoutWalls : (Markers ? &*m_VisualTilesWithoutMarkers : nullptr));
	if(WallFill)
		RenderProceduralWallFills(Params);
	RenderProceduralMarkers(Params);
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

	const bool WallFill = ShouldRenderProceduralWallFill(Params);
	const bool Markers = QmEntityRenderStyleUsesProceduralFill(g_Config.m_QmEntityRenderStyle) && !m_vProceduralMarkers.empty();
	RenderFiltered(Color, WallFill ? FilterBaseEntityAlphaTileNoWalls : (Markers ? FilterBaseEntityAlphaTileNoMarkers : FilterBaseEntityAlphaTile));
	if(WallFill)
		RenderProceduralWallFills(Params);
	RenderProceduralMarkers(Params);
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
	m_ProceduralTeleCells.Clear();
	m_vProceduralTeleTopology.clear();
	m_HasCheckpointTiles = false;
	const int Width = m_pLayerTilemap->m_Width;
	const int Height = m_pLayerTilemap->m_Height;
	bool HasLabels = false;
	try
	{
		m_vProceduralTeleTopology.resize(static_cast<size_t>(Width) * Height);
		for(int Y = 0; Y < Height; ++Y)
		{
			if(Y % 16 == 0)
				co_await std::suspend_always{};
			for(int X = 0; X < Width; ++X)
			{
				const size_t Index = static_cast<size_t>(Y) * Width + X;
				const CTeleTile &Tile = m_pTeleTiles[Index];
				if(Tile.m_Type == TILE_AIR)
					continue;
				if(IsTeleCheckpointAlphaTile(Tile.m_Type))
				{
					m_HasCheckpointTiles = true;
					continue;
				}
				HasLabels |= Tile.m_Number != 0 && IsTeleTileNumberUsedAny(Tile.m_Type);
				m_ProceduralTeleCells.Add(X, Y, {});
				if(Tile.m_Type != TILE_TELEOUT)
				{
					const auto Matches = [&](int NeighborX, int NeighborY) {
						if(NeighborX < 0 || NeighborX >= Width || NeighborY < 0 || NeighborY >= Height)
							return false;
						const CTeleTile &Neighbor = m_pTeleTiles[static_cast<size_t>(NeighborY) * Width + NeighborX];
						return Neighbor.m_Type == Tile.m_Type && (!IsTeleTileNumberUsedAny(Tile.m_Type) || Neighbor.m_Number == Tile.m_Number);
					};
					m_vProceduralTeleTopology[Index] = QmBuildEntityCellTopology(X, Y, Matches).Packed();
				}
			}
		}
		m_ProceduralTeleCells.Finish();
	}
	catch(const std::bad_alloc &)
	{
		m_ProceduralTeleCells.Clear();
		m_vProceduralTeleTopology.clear();
	}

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
	if(HasLabels && TextRender() && Graphics()->HasRoundedRectSdf() && Graphics()->HasRoundedRectSdfTexture())
	{
		co_await std::suspend_always{};
		co_await PrepareGlyphSdf();
	}
}

bool CRenderLayerEntityTele::InitTileData()
{
	m_TeleGradientRegions.Clear();
	m_pTeleTiles = GetData<CTeleTile>();
	return m_pTeleTiles != nullptr;
}

void CRenderLayerEntityTele::SetProceduralSurfacePeers(const CMapItemLayerTilemap *pGame, const CMapItemLayerTilemap *pFront)
{
	const auto Fits = [&](const CMapItemLayerTilemap *pPeer) {
		return pPeer && pPeer->m_Width == m_pLayerTilemap->m_Width && pPeer->m_Height == m_pLayerTilemap->m_Height;
	};
	m_aProceduralSurfacePeerData = {Fits(pGame) ? pGame->m_Data : -1, Fits(pFront) ? pFront->m_Front : -1};
}

void CRenderLayerEntityTele::Unload()
{
	m_GlyphSdfTask = {};
	CRenderLayerTile::Unload();
	m_ProceduralTeleCells.Clear();
	m_vProceduralTeleTopology.clear();
	m_TeleGradientRegions.Clear();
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

CMapLoadTask CRenderLayerEntityTele::PrepareGlyphSdf()
{
	const uint64_t Revision = TextRender()->GlyphAtlasRevision();
	if(m_GlyphSdfRevision == Revision)
	{
		if(!m_GlyphSdf.IsValid() || m_GlyphSdf.IsNullTexture())
			co_return;
		if(Graphics()->IsTextureHandleAllocated(m_GlyphSdf))
			co_return;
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
	std::unique_ptr<uint8_t, decltype(&free)> pPixels(static_cast<uint8_t *>(calloc(AtlasSize * AtlasSize, 4)), free);
	if(!pPixels)
		co_return;
	CMapLoadSliceBudget SliceBudget;

	for(size_t Index = 0; Index < m_aGlyphSizes.size(); ++Index)
	{
		if(SliceBudget.Expired())
			co_await std::suspend_always{};
		std::array<unsigned char, TELE_GLYPH_CELL * TELE_GLYPH_CELL> aPixels{};
		ivec2 Size;
		if(!TextRender()->RasterizeGlyphSdf(TELE_GLYPHS[Index], 40, aPixels.data(), TELE_GLYPH_CELL, Size))
			co_return;
		m_aGlyphSizes[Index] = Size;
		const size_t Offset = Index / TELE_GLYPH_COLUMNS * TELE_GLYPH_CELL * AtlasSize + Index % TELE_GLYPH_COLUMNS * TELE_GLYPH_CELL;
		for(int Row = 0; Row < Size.y; ++Row)
			for(int Column = 0; Column < Size.x; ++Column)
				pPixels.get()[(Offset + Row * AtlasSize + Column) * 4] = aPixels[Row * TELE_GLYPH_CELL + Column];
	}
	if(Revision != TextRender()->GlyphAtlasRevision())
		co_return;
	Image.m_pData = pPixels.release();
	m_GlyphSdf = Graphics()->LoadTextureRawMove(Image, IGraphics::TEXLOAD_NO_MIPMAPS, "tele-glyph-sdf");
}

bool CRenderLayerEntityTele::EnsureGlyphSdf()
{
	const auto IsUsable = [&] { return m_GlyphSdf.IsValid() && !m_GlyphSdf.IsNullTexture() && Graphics()->IsTextureHandleAllocated(m_GlyphSdf); };
	if(m_GlyphSdfTask.Done())
	{
		if(m_GlyphSdfRevision == TextRender()->GlyphAtlasRevision() && (IsUsable() || !m_GlyphSdf.IsValid() || m_GlyphSdf.IsNullTexture()))
			return IsUsable();
		m_GlyphSdfTask = PrepareGlyphSdf();
	}
	if(!Graphics()->IsIdle() || !m_GlyphSdfTask.RunUntil(CMapLoadTask::TClock::now() + QmLoadingFrameBudget(Graphics()->ScreenRefreshRate()).m_Resources / 6))
		return false;
	m_GlyphSdfTask = {};
	return IsUsable();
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
	const int Height = m_pLayerTilemap->m_Height;
	const int StartX = std::max(Range->m_X0, 0);
	const int StartY = std::max(Range->m_Y0, 0);
	const int EndX = std::min(Range->m_X1, Width);
	const int EndY = std::min(Range->m_Y1, Height);

	const bool CustomOutline = g_Config.m_QmEntityCustomOutlineColors;
	const float OutlineOpacity = std::clamp(g_Config.m_QmOutlineAlpha / 100.0f, 0.0f, 1.0f);
	const float OutlineWidth = g_Config.m_QmEntitySurfaceOutlineWidth;
	const auto *pGradient = g_Config.m_QmEntitySurfaceOutline && CustomOutline && !g_Config.m_QmEntityUnifiedOutlineColor && OutlineOpacity > 0.0f ?
					qm_outline::Gradient(qm_outline::EType::TELE) :
					nullptr;
	if(pGradient)
	{
		m_TeleGradientRegions.Ensure(Width, Height, [&](size_t Index) {
			const auto &Tile = m_pTeleTiles[Index];
			if(Tile.m_Type != TILE_TELEOUT && !QmEntityVisibleTeleEntrance(Tile.m_Type, true, true))
				return 0;
			return (Tile.m_Type << 8) | (IsTeleTileNumberUsedAny(Tile.m_Type) ? Tile.m_Number : 0);
		});
		if(!m_TeleGradientRegions.Ready())
			pGradient = nullptr;
	}
	const bool Sdf = Graphics()->HasRoundedRectSdf();
	const float PixelSize = (ScreenX1 - ScreenX0) / std::max(Graphics()->ScreenWidth(), 1);
	const float GlowSpread = std::clamp(5.0f * PixelSize, 0.25f, 16.0f);
	auto *pTextRender = TextRender();
	const int TextOverlayLimit = std::max(g_Config.m_GfxTextOverlay, 1);
	const bool DrawLabels = Params.m_RenderText && pTextRender != nullptr && (ScreenX1 - ScreenX0) / 32.0f <= Graphics()->ScreenWidth() / TextOverlayLimit &&
				(ScreenY1 - ScreenY0) / 32.0f <= Graphics()->ScreenHeight() / TextOverlayLimit;
	const bool GlyphSdf = DrawLabels && Sdf && Graphics()->HasRoundedRectSdfTexture() && EnsureGlyphSdf();
	const ColorRGBA PreviousTextColor = DrawLabels ? pTextRender->GetTextColor() : ColorRGBA();
	const ColorRGBA PreviousOutlineColor = DrawLabels ? pTextRender->GetTextOutlineColor() : ColorRGBA();
	Graphics()->TextureClear();
	Graphics()->BlendNormal();
	const float PixelScale = QmEntityPixelsPerWorldUnit(Graphics());
	const int ArcSegments = QmEntityArcSegments(ENTITY_CORNER_RADIUS * PixelScale);
	const bool RoundedCorners = QmEntityUseRoundedCorners(PixelScale, Params);
	const bool UseSdfExit = Sdf && PixelSize <= 2.0f;
	std::array<const CTile *, 2> apSurfacePeers{};
	size_t PeerBytes = 0;
	if(RoundedCorners && CheckedDataSize((size_t)Width * Height, sizeof(CTile), PeerBytes))
	{
		for(size_t Peer = 0; Peer < apSurfacePeers.size(); ++Peer)
		{
			const int Data = m_aProceduralSurfacePeerData[Peer];
			if(Data >= 0 && m_pMap->GetDataSize(Data) >= static_cast<int>(PeerBytes))
				apSurfacePeers[Peer] = static_cast<const CTile *>(m_pMap->GetData(Data));
		}
	}
	const auto HasSurface = [&](size_t Index) {
		for(const CTile *pTiles : apSurfacePeers)
		{
			if(!pTiles)
				continue;
			const int Tile = pTiles[Index].m_Index;
			const auto Category = CQmEntityOverlayBuildPlan::Classify(Tile);
			if(QmEntityIsWallTile(Tile) ? g_Config.m_QmEntityWallAlpha > 0 :
						      (QmEntityIsBlockCategory(Category) && QmEntityProceduralFillAlpha(Category) > 0))
				return true;
		}
		return false;
	};
	bool GeometryOpen = false;
	const auto BeginGeometry = [&] {
		if(GeometryOpen)
			return;
		Graphics()->TextureClear();
		Graphics()->QuadsBegin();
		GeometryOpen = true;
	};
	const auto EndGeometry = [&] {
		if(!GeometryOpen)
			return;
		Graphics()->QuadsEnd();
		GeometryOpen = false;
	};

	enum class EPass
	{
		FILL,
		OUTLINE,
		LABEL,
	};
	const auto RenderCell = [&](int X, int Y, EPass Pass) {
		const CTeleTile &Tile = m_pTeleTiles[(size_t)Y * Width + X];
		if(Pass == EPass::LABEL && (Tile.m_Number == 0 || !IsTeleTileNumberUsedAny(Tile.m_Type)))
			return;
		unsigned AccentRgb;
		switch(Tile.m_Type)
		{
		case TILE_TELEIN:
			AccentRgb = 0x66D5F4;
			break;
		case TILE_TELEINEVIL:
			AccentRgb = 0xFF9385;
			break;
		case TILE_TELEOUT:
			AccentRgb = 0xE7B9C2;
			break;
		case TILE_TELEINWEAPON:
			AccentRgb = 0xFFD47D;
			break;
		case TILE_TELEINHOOK:
			AccentRgb = 0xA6AAFF;
			break;
		case TILE_TELECHECKIN:
			AccentRgb = 0x86BFFF;
			break;
		case TILE_TELECHECKINEVIL:
			AccentRgb = 0xFFA465;
			break;
		default: return;
		}
		const bool Checkpoint = Tile.m_Type == TILE_TELECHECKIN || Tile.m_Type == TILE_TELECHECKINEVIL;
		const float Alpha = Checkpoint ? CheckpointAlpha : TeleAlpha;
		if(Alpha <= 0.0f)
			return;
		ColorRGBA Accent(AccentRgb, false);
		Accent.a = Alpha;
		const bool Exit = Tile.m_Type == TILE_TELEOUT;
		const bool CustomFill = g_Config.m_QmEntityCustomColors;
		auto [Fill, Border] = QmEntityTelePaint(Accent, Exit, CustomFill, Exit ? g_Config.m_QmEntityTeleExitColor : g_Config.m_QmEntityTeleColor,
			CustomOutline, g_Config.m_QmEntityUnifiedOutlineColor ? g_Config.m_QmEntityOutlineColor : g_Config.m_QmOutlineColorTele, OutlineOpacity);
		const int EffectTile = Exit ? static_cast<int>(TILE_TELEOUT) : static_cast<int>(QM_ENTITY_SURFACE_TELE_ENTRANCE);
		const int Effect = QmEntityOutlineEffect(EffectTile);
		const float Brightness = Effect == QM_ENTITY_EFFECT_PULSE ? QmEntityPulseBrightness(Params.m_EntityTime) : 1.0f;
		if(Effect == QM_ENTITY_EFFECT_PULSE)
			Border = QmEntityApplyPulse(Border, Brightness);
		qm_outline::SBrush Brush;
		if(pGradient && Pass == EPass::OUTLINE)
		{
			const auto Region = m_TeleGradientRegions.At((size_t)Y * Width + X, X);
			const float Inset = Exit ? 4.0f : 0.0f;
			Brush = {pGradient, Region.m_Left * 32.0f + Inset, Region.m_Right * 32.0f - Inset, Brightness};
		}
		const float Left = X * 32.0f;
		const float Top = Y * 32.0f;
		constexpr float ExitRadius = 12.0f;
		const auto Matches = [&](int NeighborX, int NeighborY) {
			if(NeighborX < 0 || NeighborX >= Width || NeighborY < 0 || NeighborY >= Height)
				return false;
			const CTeleTile &Neighbor = m_pTeleTiles[(size_t)NeighborY * Width + NeighborX];
			return Neighbor.m_Type == Tile.m_Type && (!IsTeleTileNumberUsedAny(Tile.m_Type) || Neighbor.m_Number == Tile.m_Number);
		};
		if(Pass == EPass::FILL && Exit && UseSdfExit)
		{
			EndGeometry();
			if(!pGradient && Effect == QM_ENTITY_EFFECT_GLOW && g_Config.m_QmEntitySurfaceOutline && Border.a > 0.0f)
				QmEntityDrawRoundedSdfGlow(Graphics(), Left + 16.0f, Top + 16.0f, ExitRadius, Border, GlowSpread, PixelSize);
			IGraphics::SRoundedRectSdfParams Rect;
			Rect.m_Rect = vec4(Left + 16.0f - ExitRadius, Top + 16.0f - ExitRadius, 2.0f * ExitRadius, 2.0f * ExitRadius);
			Rect.m_CornerRadii = vec4(ExitRadius, ExitRadius, ExitRadius, ExitRadius);
			Rect.m_FillColor = vec4(Fill.r, Fill.g, Fill.b, Fill.a);
			Rect.m_BorderColor = vec4(Border.r, Border.g, Border.b, Border.a);
			Rect.m_Params = vec4(g_Config.m_QmEntitySurfaceOutline && !pGradient ? OutlineWidth : 0.0f, PixelSize, 0.0f, 0.0f);
			Graphics()->RenderRoundedRectSdf(Rect);
		}
		else if(Exit && (Pass == EPass::FILL || (Pass == EPass::OUTLINE && (!UseSdfExit || pGradient))))
		{
			BeginGeometry();
			if(Pass == EPass::FILL)
			{
				Graphics()->SetColor(Fill);
				Graphics()->DrawCircle(Left + 16.0f, Top + 16.0f, ExitRadius, 4 * ArcSegments);
			}
			else
			{
				const vec2 Center(Left + 16.0f, Top + 16.0f);
				const float InnerRadius = std::max(0.0f, ExitRadius - OutlineWidth);
				if(Effect == QM_ENTITY_EFFECT_GLOW && Border.a > 0.0f)
				{
					for(int Quarter = 0; Quarter < 4; ++Quarter)
					{
						for(int Segment = 0; Segment < ArcSegments; ++Segment)
						{
							const vec2 Start = QmEntityArcPoint(Quarter, Segment, ArcSegments);
							const vec2 End = QmEntityArcPoint(Quarter, Segment + 1, ArcSegments);
							const vec2 Outward = normalize(Start + End);
							QmEntityDrawOutlineGlowBand(Graphics(), Center + Start * ExitRadius, Center + End * ExitRadius, Outward, Border, GlowSpread, Brush);
							if(InnerRadius > 0.0f)
								QmEntityDrawOutlineGlowBand(Graphics(), Center + End * InnerRadius, Center + Start * InnerRadius, -Outward, Border, GlowSpread, Brush);
						}
					}
				}
				for(int Quarter = 0; Quarter < 4; ++Quarter)
				{
					for(int Segment = 0; Segment < ArcSegments; ++Segment)
					{
						const vec2 Start = QmEntityArcPoint(Quarter, Segment, ArcSegments);
						const vec2 End = QmEntityArcPoint(Quarter, Segment + 1, ArcSegments);
						QmEntityDrawOutlineQuad(Graphics(), {Center + Start * ExitRadius, Center + End * ExitRadius, Center + End * InnerRadius, Center + Start * InnerRadius},
							Border, Brush);
					}
				}
			}
		}
		else if(!Exit && Pass != EPass::LABEL)
		{
			BeginGeometry();
			const size_t Index = static_cast<size_t>(Y) * Width + X;
			const auto Topology = m_vProceduralTeleTopology.empty() ? QmBuildEntityCellTopology(X, Y, Matches) : SQmEntityCellTopology{m_vProceduralTeleTopology[Index]};
			const auto HasAdjacentSurface = [&](int NeighborX, int NeighborY) {
				if(NeighborX < 0 || NeighborX >= Width || NeighborY < 0 || NeighborY >= Height)
					return false;
				const size_t NeighborIndex = static_cast<size_t>(NeighborY) * Width + NeighborX;
				return QmEntityVisibleTeleEntrance(m_pTeleTiles[NeighborIndex].m_Type, TeleAlpha > 0.0f, CheckpointAlpha > 0.0f) || HasSurface(NeighborIndex);
			};
			const unsigned SurfaceNeighbors = QmEntityCardinalNeighbors(X, Y, HasAdjacentSurface);
			const unsigned SharedBorderNeighbors = QmEntityCardinalNeighbors(X, Y, [&](int NeighborX, int NeighborY) {
				if(NeighborX < 0 || NeighborX >= Width || NeighborY < 0 || NeighborY >= Height)
					return false;
				const size_t NeighborIndex = static_cast<size_t>(NeighborY) * Width + NeighborX;
				return Matches(NeighborX, NeighborY) || HasSurface(NeighborIndex);
			});
			unsigned Corners = 0;
			if(RoundedCorners)
				Corners = QmEntityRoundedCornerMask(SurfaceNeighbors);
			const unsigned Fillets = Topology.OwnedFillets();
			unsigned RoundedFillets = RoundedCorners ? Topology.ConcaveCorners() : 0;
			for(unsigned Corner = 0; Corner < 4 && RoundedFillets != 0; ++Corner)
			{
				const unsigned Bit = 1u << Corner;
				if(!(RoundedFillets & Bit))
					continue;
				const int CornerX = X + (Corner == 1 || Corner == 2);
				const int CornerY = Y + (Corner >= 2);
				const unsigned Empty = QmEntityConcaveEmptyQuadrant(CornerX, CornerY, Matches);
				const int EmptyX = CornerX - ((Empty & (QM_ENTITY_CORNER_TOP_LEFT | QM_ENTITY_CORNER_BOTTOM_LEFT)) != 0);
				const int EmptyY = CornerY - ((Empty & (QM_ENTITY_CORNER_TOP_LEFT | QM_ENTITY_CORNER_TOP_RIGHT)) != 0);
				if(EmptyX >= 0 && EmptyX < Width && EmptyY >= 0 && EmptyY < Height)
				{
					const size_t CellIndex = (size_t)EmptyY * Width + EmptyX;
					if(m_pTeleTiles[CellIndex].m_Type != TILE_AIR || HasSurface(CellIndex))
						RoundedFillets &= ~Bit;
				}
			}
			if(Pass == EPass::FILL)
				QmEntityDrawCellFill(Graphics(), Left, Top, Corners, Fill, {}, ArcSegments);
			for(unsigned Corner = 0; Corner < 4; ++Corner)
			{
				const unsigned Bit = 1u << Corner;
				if((Fillets & Bit) == 0)
					continue;
				const float CornerX = Left + (Corner == 1 || Corner == 2 ? 32.0f : 0.0f);
				const float CornerY = Top + (Corner >= 2 ? 32.0f : 0.0f);
				if(Pass == EPass::FILL && (RoundedFillets & Bit))
					QmEntityDrawFilletFill(Graphics(), CornerX, CornerY, Bit, Fill, {}, ArcSegments);
				else if(Pass == EPass::OUTLINE)
					QmEntityDrawOutlineJoin(Graphics(), CornerX, CornerY, Bit, OutlineWidth, Border, (RoundedFillets & Bit) != 0, ArcSegments, Brush);
			}
			if(Pass == EPass::OUTLINE)
				QmEntityDrawCellOutline(Graphics(), Left, Top,
					(SharedBorderNeighbors & QM_ENTITY_NEIGHBOR_TOP) == 0, (SharedBorderNeighbors & QM_ENTITY_NEIGHBOR_RIGHT) == 0,
					(SharedBorderNeighbors & QM_ENTITY_NEIGHBOR_BOTTOM) == 0, (SharedBorderNeighbors & QM_ENTITY_NEIGHBOR_LEFT) == 0,
					SurfaceNeighbors, Corners, RoundedFillets, OutlineWidth, 0.0f, 0.0f, Border, false, ArcSegments,
					Effect == QM_ENTITY_EFFECT_GLOW, GlowSpread, Brush);
		}
		if(Pass != EPass::LABEL || Tile.m_Number == 0 || !IsTeleTileNumberUsedAny(Tile.m_Type))
			return;
		EndGeometry();
		char aNumber[4];
		str_format(aNumber, sizeof(aNumber), "%u", (unsigned)Tile.m_Number);
		constexpr float FontSize = 15.0f;
		const ColorRGBA TextColor = Exit ? ColorRGBA(0.07f, 0.08f, 0.10f, Alpha) : ColorRGBA(1.0f, 1.0f, 1.0f, Alpha);
		if(GlyphSdf && DrawGlyphSdfLabel(aNumber, vec2(Left + 16.0f, Top + 16.0f), FontSize, PixelSize, TextColor))
			return;
		const float TextWidth = pTextRender->TextWidth(FontSize, aNumber);
		const float Fit = TextWidth > 0.0f ? std::min(1.0f, 22.0f / TextWidth) : 1.0f;
		pTextRender->TextColor(TextColor);
		pTextRender->TextOutlineColor(ColorRGBA(0.0f, 0.0f, 0.0f, Exit ? 0.0f : Alpha * 0.65f));
		pTextRender->Text(Left + 16.0f - TextWidth * Fit * 0.5f, Top + 16.0f - FontSize * Fit * 0.5f, FontSize * Fit, aNumber);
	};
	const auto DrawPass = [&](EPass Pass) {
		m_ProceduralTeleCells.ForEach(StartX, StartY, EndX, EndY, [&](int X, int Y) { RenderCell(X, Y, Pass); });
		EndGeometry();
	};
	DrawPass(EPass::FILL);
	if(g_Config.m_QmEntitySurfaceOutline && (!CustomOutline || OutlineOpacity > 0.0f))
		DrawPass(EPass::OUTLINE);
	if(DrawLabels)
		DrawPass(EPass::LABEL);
	if(DrawLabels)
	{
		pTextRender->TextColor(PreviousTextColor);
		pTextRender->TextOutlineColor(PreviousOutlineColor);
	}
	if(CheckpointAlpha > 0.0f && (m_HasCheckpointTiles || m_VisualCheckpointTiles))
	{
		const ColorRGBA Color(1.0f, 1.0f, 1.0f, CheckpointAlpha);
		UseTexture(GetTexture());
		if(Graphics()->IsTileBufferingEnabled() && m_TileAndQuadBuffering)
		{
			if(m_VisualCheckpointTiles)
				RenderTileLayer(Color, Params, &*m_VisualCheckpointTiles);
			if(DrawLabels && m_VisualCheckpointNumbers && BindTileNumberTexture(*Graphics(), m_pMapImages->GetOverlayCenter()))
				RenderTileLayer(Color, Params, &*m_VisualCheckpointNumbers);
		}
		else
		{
			const int TileRenderFlags = ImmediateTileRenderFlags(Params, m_TileAndQuadBuffering);
			RenderMap()->RenderTelemap(m_pTeleTiles, Width, Height, 32.0f, Color, TileRenderFlags | LAYERRENDERFLAG_TRANSPARENT, FilterCheckpointTeleAlphaTile);
			if(DrawLabels)
				RenderMap()->RenderTeleOverlay(m_pTeleTiles, Width, Height, 32.0f, OVERLAYRENDERFLAG_TEXT, CheckpointAlpha, FilterCheckpointTeleAlphaTile);
		}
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
	m_vProceduralArrows.clear();
	CMapLoadSliceBudget SliceBudget;
	for(int Row = 0; Row < m_pLayerTilemap->m_Height; ++Row)
	{
		for(int Column = 0; Column < m_pLayerTilemap->m_Width; ++Column)
		{
			if(Column % 256 == 0 && SliceBudget.Expired())
				co_await std::suspend_always{};
			unsigned char Index, Flags;
			int Angle;
			GetTileData(&Index, &Flags, &Angle, Column, Row, 0);
			if(Index != 0)
				m_vProceduralArrows.push_back({ivec2(Column, Row), direction(Angle * (pi / 180.0f))});
		}
	}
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
	m_vProceduralArrows.clear();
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

bool CRenderLayerEntitySpeedup::RenderTileLayerProcedural(const CRenderLayerParams &Params)
{
	if(!QmEntityRenderStyleUsesProceduralFill(g_Config.m_QmEntityRenderStyle) || Params.m_RenderInvalidTiles)
		return false;
	const ColorRGBA Color = GetRenderColor(Params);
	if(Color.a <= 0 || m_vProceduralArrows.empty())
		return true;
	float ScreenX0, ScreenY0, ScreenX1, ScreenY1;
	Graphics()->GetScreen(&ScreenX0, &ScreenY0, &ScreenX1, &ScreenY1);
	const auto Range = MapRenderScreen::TileRange(ScreenX0, ScreenY0, ScreenX1, ScreenY1, 32.0f, MapRenderScreen::ETileRangeMode::IMMEDIATE);
	if(!Range)
		return true;
	const auto First = std::lower_bound(m_vProceduralArrows.begin(), m_vProceduralArrows.end(), Range->m_Y0,
		[](const CProceduralArrow &Arrow, int Row) { return Arrow.m_Tile.y < Row; });
	if(First == m_vProceduralArrows.end() || First->m_Tile.y >= Range->m_Y1)
		return true;

	Graphics()->TextureClear();
	Graphics()->BlendNormal();
	Graphics()->QuadsBegin();
	Graphics()->SetColor(ColorRGBA(1.0f, 1.0f, 1.0f, Color.a));
	for(auto Arrow = First; Arrow != m_vProceduralArrows.end() && Arrow->m_Tile.y < Range->m_Y1; ++Arrow)
	{
		if(Arrow->m_Tile.x < Range->m_X0 || Arrow->m_Tile.x >= Range->m_X1)
			continue;
		const vec2 Center(Arrow->m_Tile.x * 32.0f + 16.0f, Arrow->m_Tile.y * 32.0f + 16.0f);
		const vec2 Forward = Arrow->m_Direction;
		const vec2 Side(-Forward.y, Forward.x);
		const vec2 Tail = Center - Forward * 12.0f;
		const vec2 Neck = Center + Forward * 3.0f;
		const vec2 Tip = Center + Forward * 12.0f;
		const IGraphics::CFreeformItem aParts[] = {
			{Tail - Side * 2.0f, Neck - Side * 2.0f, Tail + Side * 2.0f, Neck + Side * 2.0f},
			{Neck - Side * 7.0f, Tip, Neck + Side * 7.0f, Tip},
		};
		Graphics()->QuadsDrawFreeform(aParts, std::size(aParts));
	}
	Graphics()->QuadsEnd();

	if(Params.m_RenderText && Graphics()->HasProceduralEntityBatch())
	{
		const int Width = m_pLayerTilemap->m_Width;
		for(auto Arrow = First; Arrow != m_vProceduralArrows.end() && Arrow->m_Tile.y < Range->m_Y1; ++Arrow)
		{
			const ivec2 Position = Arrow->m_Tile;
			if(Position.x < Range->m_X0 || Position.x >= Range->m_X1)
				continue;
			const CSpeedupTile &Tile = m_pSpeedupTiles[(size_t)Position.y * Width + Position.x];
			if(Tile.m_Force > 0)
				RenderSdfDigits(Tile.m_Force, Position.x * 32.0f + 16.0f, Position.y * 32.0f + 24.0f, 11.0f, 0, Params);
			if(Tile.m_MaxSpeed > 0)
				RenderSdfDigits(Tile.m_MaxSpeed, Position.x * 32.0f + 16.0f, Position.y * 32.0f + 8.0f, 11.0f, 0, Params);
		}
		SQmEntityBatchPalette Palette;
		Palette.m_aDigits[0] = ColorRGBA(1.0f, 1.0f, 1.0f, Color.a);
		FlushProceduralEntityBatch(Params, Palette);
	}
	else
		RenderNumbers(Color, Params, true);
	return true;
}

void CRenderLayerEntitySpeedup::RenderTileLayerWithTileBuffer(const ColorRGBA &Color, const CRenderLayerParams &Params)
{
	// draw arrow -- clamp to the edge of the arrow image
	Graphics()->WrapClamp();
	UseTexture(GetTexture());
	RenderTileLayer(Color, Params);
	Graphics()->WrapNormal();
	RenderNumbers(Color, Params, false);
}

void CRenderLayerEntitySpeedup::RenderNumbers(const ColorRGBA &Color, const CRenderLayerParams &Params, bool Procedural)
{
	if(!Params.m_RenderText)
		return;
	if(Graphics()->IsTileBufferingEnabled() && m_TileAndQuadBuffering)
	{
		if(BindTileNumberTexture(*Graphics(), m_pMapImages->GetOverlayBottom()))
			RenderTileLayer(Color, Params, &QmCheckedOptional(m_VisualForce));
		if(BindTileNumberTexture(*Graphics(), m_pMapImages->GetOverlayTop()))
			RenderTileLayer(Color, Params, &QmCheckedOptional(m_VisualMaxSpeed));
	}
	else if(Procedural)
		RenderMap()->RenderSpeedupOverlay(m_pSpeedupTiles, m_pLayerTilemap->m_Width, m_pLayerTilemap->m_Height, 32.0f, OVERLAYRENDERFLAG_TEXT | OVERLAYRENDERFLAG_NO_ARROW, Color.a);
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
