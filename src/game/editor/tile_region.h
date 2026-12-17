#ifndef GAME_EDITOR_TILE_REGION_H
#define GAME_EDITOR_TILE_REGION_H

#include <base/vmath.h>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace EditorTileRegion
{
	struct SCell
	{
		int m_X;
		int m_Y;
	};

	inline ivec2 Snap(ivec2 Start, ivec2 End, bool Square)
	{
		const ivec2 Delta = End - Start;
		const int X = std::abs(Delta.x);
		const int Y = std::abs(Delta.y);
		// 直线吸附到最近的 45 度方向，几何图形只锁定长宽比。
		if(!Square)
		{
			if(Y < X * 0.41421356f)
				return {End.x, Start.y};
			if(X < Y * 0.41421356f)
				return {Start.x, End.y};
		}
		const int Side = std::max(X, Y);
		return Start + ivec2(Delta.x < 0 ? -Side : Side, Delta.y < 0 ? -Side : Side);
	}

	// 先圈定同编号图块，整笔通过大小检查后再提交。连通填充只沿四条边扩散。
	template<typename F>
	bool Collect(int Width, int Height, ivec2 Start, bool ReplaceAll, size_t Limit, F &&IndexAt, std::vector<SCell> &vOut)
	{
		vOut.clear();
		if(Start.x < 0 || Start.x >= Width || Start.y < 0 || Start.y >= Height)
			return true;

		const int Index = IndexAt(Start.x, Start.y);
		if(ReplaceAll)
		{
			for(int Y = 0; Y < Height; ++Y)
			{
				for(int X = 0; X < Width; ++X)
				{
					if(IndexAt(X, Y) != Index)
						continue;
					if(vOut.size() >= Limit)
					{
						vOut.clear();
						return false;
					}
					vOut.push_back({X, Y});
				}
			}
			return true;
		}

		// 复用输出作为队列，每个位置至多访问一次，避免深递归。
		std::vector<bool> vSeen(static_cast<size_t>(Width) * Height);
		const auto Add = [&](int X, int Y) {
			if(X < 0 || X >= Width || Y < 0 || Y >= Height)
				return;
			const size_t Offset = static_cast<size_t>(Y) * Width + X;
			if(vSeen[Offset])
				return;
			vSeen[Offset] = true;
			if(IndexAt(X, Y) == Index)
				vOut.push_back({X, Y});
		};
		Add(Start.x, Start.y);
		for(size_t Cursor = 0; Cursor < vOut.size(); ++Cursor)
		{
			if(vOut.size() > Limit)
			{
				vOut.clear();
				return false;
			}
			const SCell Cell = vOut[Cursor];
			Add(Cell.m_X - 1, Cell.m_Y);
			Add(Cell.m_X + 1, Cell.m_Y);
			Add(Cell.m_X, Cell.m_Y - 1);
			Add(Cell.m_X, Cell.m_Y + 1);
		}
		return true;
	}
}

#endif
