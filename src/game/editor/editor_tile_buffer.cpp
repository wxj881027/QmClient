#include "editor_tile_buffer.h"

#include "mapitems/layer_tiles.h"

#include <engine/client/graphics_buffer_pair.h>
#include <engine/graphics.h>

#include <game/map/render_screen.h>

using namespace EditorTiles;

namespace
{
	constexpr size_t MAX_BYTES = 256 * 1024 * 1024;
	constexpr int MIN_VISIBLE_TILES = 64 * 64;
	static_assert(sizeof(SVertex) == 2 * sizeof(float) + 4);
}

CEditorTileBuffer::~CEditorTileBuffer()
{
	Clear();
}

void CEditorTileBuffer::Release(SBlock &Block)
{
	DeleteGraphicsBufferPair(m_pGraphics, Block.m_Container, Block.m_Object);
	m_Bytes -= Block.m_Bytes;
	Block = {};
}

void CEditorTileBuffer::Release(CGrid &Grid)
{
	for(auto &Block : Grid.m_vBlocks)
		Release(Block);
	Grid.m_vBlocks.clear();
}

void CEditorTileBuffer::Clear()
{
	for(const auto &pGrid : m_vpGrids)
		Release(*pGrid);
	m_vpGrids.clear();
	m_pMap = nullptr;
	m_pGraphics = nullptr;
}

void CEditorTileBuffer::BeginFrame(IGraphics *pGraphics, const CEditorMap *pMap)
{
	if(m_pMap != pMap || m_pGraphics != pGraphics)
		Clear();
	m_pMap = pMap;
	m_pGraphics = pGraphics;

	// 删除、撤销和替换图层时，图层不再引用旧的网格。切换标签时只保留当前地图的缓存。
	m_vpGrids.erase(std::remove_if(m_vpGrids.begin(), m_vpGrids.end(), [&](const auto &pGrid) {
		if(pGrid.use_count() > 1)
			return false;
		Release(*pGrid);
		return true;
	}),
		m_vpGrids.end());
}

bool CEditorTileBuffer::Build(SBlock &Block, const CLayerTiles &Layer, int Col, int Row, bool Textured)
{
	Release(Block);
	m_vVertices.clear();
	const int X0 = Col * SIDE, Y0 = Row * SIDE;
	const int X1 = X0 + std::min(SIDE, Layer.m_Width - X0);
	const int Y1 = Y0 + std::min(SIDE, Layer.m_Height - Y0);
	for(int Y = Y0; Y < Y1; ++Y)
	{
		const CTile *pRow = Layer.m_pTiles + (size_t)Y * Layer.m_Width;
		for(int X = X0; X < X1; ++X)
		{
			if(pRow[X].m_Index != TILE_AIR)
				AppendTile(m_vVertices, pRow[X], X, Y);
		}
	}
	if(!m_vVertices.empty())
	{
		const size_t Bytes = m_vVertices.size() * (Textured ? sizeof(SVertex) : sizeof(vec2));
		if(Bytes > MAX_BYTES - m_Bytes)
			return false;

		SBufferContainerInfo Info;
		Info.m_Stride = Textured ? sizeof(SVertex) : 0;
		Info.m_vAttributes.push_back({2, GRAPHICS_TYPE_FLOAT, false, nullptr, 0});
		void *pData = m_vVertices.data();
		if(Textured)
			Info.m_vAttributes.push_back({4, GRAPHICS_TYPE_UNSIGNED_BYTE, false, (void *)offsetof(SVertex, m_TexCoord), 1});
		else
		{
			// 新建、尚未指定图片的图块层只使用位置属性。
			m_vPositions.resize(m_vVertices.size());
			std::transform(m_vVertices.begin(), m_vVertices.end(), m_vPositions.begin(), [](const SVertex &Vertex) { return Vertex.m_Position; });
			pData = m_vPositions.data();
		}
		Block.m_Object = m_pGraphics->CreateBufferObject(Bytes, pData, 0);
		if(Block.m_Object < 0)
			return false;
		Info.m_VertBufferBindingIndex = Block.m_Object;
		Block.m_Container = m_pGraphics->CreateBufferContainer(&Info);
		if(Block.m_Container < 0)
		{
			Release(Block);
			return false;
		}

		Block.m_Indices = (unsigned int)(m_vVertices.size() / 4 * 6);
		Block.m_Bytes = (unsigned int)Bytes;
		m_Bytes += Bytes;
		m_pGraphics->IndicesNumRequiredNotify(Block.m_Indices);
	}
	Block.m_Dirty = false;
	return true;
}

bool CEditorTileBuffer::Render(CLayerTiles &Layer, const ColorRGBA &Color, bool Textured)
{
	if(!m_pGraphics || Layer.Map() != m_pMap || !m_pGraphics->IsTileBufferingEnabled() || (Textured && !m_pGraphics->HasTextureArraysSupport()))
		return false;
	float Left, Top, Right, Bottom;
	m_pGraphics->GetScreen(&Left, &Top, &Right, &Bottom);
	const auto Range = MapRenderScreen::TileRange(Left, Top, Right, Bottom, 32.0f, MapRenderScreen::ETileRangeMode::IMMEDIATE);
	if(!Range)
		return false;
	const int X0 = std::max(0, Range->m_X0), Y0 = std::max(0, Range->m_Y0);
	const int X1 = std::min(Layer.m_Width, Range->m_X1), Y1 = std::min(Layer.m_Height, Range->m_Y1);
	if(X1 <= X0 || Y1 <= Y0)
	{
		m_pGraphics->BlendNormal();
		return true;
	}
	// 小地图和近景沿用即时绘制，连续画笔不会为了改一格反复上传整块。
	if((int64_t)(X1 - X0) * (Y1 - Y0) < MIN_VISIBLE_TILES)
		return false;

	auto &pGrid = Layer.m_pTileGrid;
	if(!pGrid || pGrid->m_vBlocks.empty() || pGrid->m_Width != Layer.m_Width || pGrid->m_Height != Layer.m_Height || pGrid->m_Textured != Textured)
	{
		m_vpGrids.push_back(std::make_shared<CGrid>(Layer.m_Width, Layer.m_Height, Textured));
		pGrid = m_vpGrids.back();
	}

	// 先准备整个可视区。超过预算或上传失败时整层回退，避免已经画出的透明块叠加两遍。
	const int LastCol = (X1 - 1) / SIDE, LastRow = (Y1 - 1) / SIDE;
	for(int Row = Y0 / SIDE; Row <= LastRow; ++Row)
	{
		for(int Col = X0 / SIDE; Col <= LastCol; ++Col)
		{
			auto &Block = pGrid->Block(Col, Row);
			if(Block.m_Dirty && !Build(Block, Layer, Col, Row, Textured))
				return false;
		}
	}

	m_pGraphics->BlendNormal();
	for(int Row = Y0 / SIDE; Row <= LastRow; ++Row)
	{
		for(int Col = X0 / SIDE; Col <= LastCol; ++Col)
		{
			auto &Block = pGrid->Block(Col, Row);
			if(Block.m_Container < 0)
				continue;
			char *pOffset = nullptr;
			m_pGraphics->RenderTileLayer(Block.m_Container, Color, &pOffset, &Block.m_Indices, 1);
		}
	}
	return true;
}
