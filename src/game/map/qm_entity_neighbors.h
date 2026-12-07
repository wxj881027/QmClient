#ifndef GAME_MAP_QM_ENTITY_NEIGHBORS_H
#define GAME_MAP_QM_ENTITY_NEIGHBORS_H

#include <algorithm>
#include <span>

// 低四位保留地图类型（含可钩与不可钩墙体），高位缓存静态邻接关系。
// 地图尺寸须为正，X/Y 及其相邻坐标须可表示，回调返回未带缓存的类型。
template<typename F>
int QmOutlineCachedNeighbors(int &Tile, int X, int Y, int Width, int Height, F &&GetTile)
{
	constexpr int TYPE_BITS = 4;
	constexpr int VALID = 1 << 12;
	const bool Inside = X >= 0 && Y >= 0 && X < Width && Y < Height;
	if(Inside && (Tile & VALID))
		return (Tile >> TYPE_BITS) & 255;
	const int Type = Tile & ((1 << TYPE_BITS) - 1);
	const int aDx[] = {-1, 0, 1, -1, 1, -1, 0, 1};
	const int aDy[] = {-1, -1, -1, 0, 0, 1, 1, 1};
	int Neighbors = 0;
	for(int i = 0; i < 8; ++i)
		Neighbors |= (GetTile(X + aDx[i], Y + aDy[i]) >= Type) << i;
	// 地图外的延伸边界依赖原始坐标，不能复用被夹取 tile 的缓存。
	if(Inside)
		Tile = (Tile & ~((255 << TYPE_BITS) | VALID)) | (Neighbors << TYPE_BITS) | VALID;
	return Neighbors;
}

// 地图左右两侧沿最外列延伸。同一行、同一侧的虚拟格有相同的八邻域，
// 只判断一次是否有轮廓；实际绘制仍使用原世界坐标和从左到右的顺序。
template<typename FEnabled, typename FDraw>
void QmVisitOutlineRow(std::span<int> vTiles, int Width, int Height, int Y, int BeginX, int EndX, FEnabled &&Enabled, FDraw &&Draw)
{
	const auto Row = vTiles.subspan(static_cast<size_t>(std::clamp(Y, 0, Height - 1)) * Width, Width);
	const auto GetType = [&](int X, int RowY) {
		return vTiles[static_cast<size_t>(std::clamp(RowY, 0, Height - 1)) * Width + std::clamp(X, 0, Width - 1)] & 15;
	};
	const auto Visit = [&](int &Tile, int SampleX, int From, int To) {
		const int Type = Tile & 15;
		if(!Enabled(Type, From, Y))
			return;
		const int Neighbors = QmOutlineCachedNeighbors(Tile, SampleX, Y, Width, Height, GetType);
		if(Neighbors == 255)
			return;
		for(int X = From; X < To; ++X)
			Draw(X, Type, Neighbors);
	};

	if(BeginX < 0)
		Visit(Row.front(), -1, BeginX, std::min(EndX, 0));
	const int InsideEnd = std::min(EndX, Width);
	for(int X = std::max(BeginX, 0); X < InsideEnd; ++X)
		Visit(Row[X], X, X, X + 1);
	if(EndX > Width)
		Visit(Row.back(), Width, std::max(BeginX, Width), EndX);
}

#endif
