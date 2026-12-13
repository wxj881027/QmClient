#ifndef GAME_EDITOR_EDITOR_TILE_BUFFER_H
#define GAME_EDITOR_EDITOR_TILE_BUFFER_H

#include <base/color.h>
#include <base/vmath.h>

#include <game/mapitems.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

class CEditorMap;
class CLayerTiles;
class IGraphics;

namespace EditorTiles
{
	// 以 256 格为一块。即使整块填满，重建一次最多上传 3 MiB 顶点。
	constexpr int SIDE = 256;

	struct SBlock
	{
		int m_Object = -1;
		int m_Container = -1;
		unsigned m_Indices = 0;
		unsigned m_Bytes = 0;
		bool m_Dirty = true;
	};

	class CGrid
	{
	public:
		CGrid(int Width, int Height, bool Textured) :
			m_Width(Width),
			m_Height(Height),
			m_Textured(Textured),
			m_Columns(1 + (Width - 1) / SIDE),
			m_vBlocks((size_t)m_Columns * (1 + (Height - 1) / SIDE))
		{
		}

		SBlock &Block(int X, int Y) { return m_vBlocks[(size_t)Y * m_Columns + X]; }

		void Invalidate(int X, int Y, int Width, int Height)
		{
			if(Width <= 0 || Height <= 0 || X >= m_Width || Y >= m_Height || m_vBlocks.empty())
				return;
			const int X1 = (int)std::min<int64_t>(m_Width, (int64_t)X + Width);
			const int Y1 = (int)std::min<int64_t>(m_Height, (int64_t)Y + Height);
			if(X1 <= 0 || Y1 <= 0)
				return;
			for(int Row = std::max(0, Y) / SIDE; Row <= (Y1 - 1) / SIDE; ++Row)
				for(int Col = std::max(0, X) / SIDE; Col <= (X1 - 1) / SIDE; ++Col)
					Block(Col, Row).m_Dirty = true;
		}

		const int m_Width;
		const int m_Height;
		const bool m_Textured;
		const int m_Columns;
		std::vector<SBlock> m_vBlocks;
	};

	struct SVertex
	{
		vec2 m_Position;
		ubvec4 m_TexCoord;
	};

	// 与地图图块着色器的顶点布局一致。纹理索引、翻转和旋转都来自原格子。
	inline void AppendTile(std::vector<SVertex> &vVertices, const CTile &Tile, int X, int Y)
	{
		if(Tile.m_Index == TILE_AIR)
			return;
		const bool Rotated = (Tile.m_Flags & TILEFLAG_ROTATE) != 0;
		auto Corner = [&](int Dx, int Dy) {
			const int U = (Rotated ? Dy : Dx) ^ ((Tile.m_Flags & TILEFLAG_XFLIP) != 0);
			const int V = (Rotated ? 1 - Dx : Dy) ^ ((Tile.m_Flags & TILEFLAG_YFLIP) != 0);
			vVertices.push_back({vec2((X + Dx) * 32.0f, (Y + Dy) * 32.0f), ubvec4(U, V, Tile.m_Index, Rotated)});
		};
		Corner(0, 0);
		Corner(1, 0);
		Corner(1, 1);
		Corner(0, 1);
	}
}

// 图层仅标记需要重建的块。所有图形资源都由当前视图持有，在渲染线程的提交端释放。
class CEditorTileBuffer
{
public:
	CEditorTileBuffer() = default;
	~CEditorTileBuffer();
	CEditorTileBuffer(const CEditorTileBuffer &) = delete;
	CEditorTileBuffer &operator=(const CEditorTileBuffer &) = delete;

	void BeginFrame(IGraphics *pGraphics, const CEditorMap *pMap);
	void Clear();
	bool Render(CLayerTiles &Layer, const ColorRGBA &Color, bool Textured);

private:
	void Release(EditorTiles::SBlock &Block);
	void Release(EditorTiles::CGrid &Grid);
	bool Build(EditorTiles::SBlock &Block, const CLayerTiles &Layer, int Col, int Row, bool Textured);

	IGraphics *m_pGraphics = nullptr;
	const CEditorMap *m_pMap = nullptr;
	std::vector<std::shared_ptr<EditorTiles::CGrid>> m_vpGrids;
	std::vector<EditorTiles::SVertex> m_vVertices;
	std::vector<vec2> m_vPositions;
	size_t m_Bytes = 0;
};

#endif
