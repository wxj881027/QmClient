#ifndef GAME_EDITOR_EDITOR_PALETTE_H
#define GAME_EDITOR_EDITOR_PALETTE_H

#include <game/client/ui_rect.h>
#include <game/mapitems.h>

#include <algorithm>
#include <bitset>
#include <optional>

namespace EditorPalette
{
	// .map 的图集固定为 16 × 16 格。单格、反向拖选和整张图集都包含两个端点。
	struct SRegion
	{
		static constexpr int SIDE = 16;
		int m_X;
		int m_Y;
		int m_Width;
		int m_Height;

		static int TileAt(const CUIRect &Grid, vec2 Position)
		{
			if(Grid.w <= 0.0f || Grid.h <= 0.0f || Position.x < Grid.x || Position.y < Grid.y || Position.x >= Grid.x + Grid.w || Position.y >= Grid.y + Grid.h)
				return -1;
			const int Col = std::min(SIDE - 1, (int)((Position.x - Grid.x) * SIDE / Grid.w));
			const int Row = std::min(SIDE - 1, (int)((Position.y - Grid.y) * SIDE / Grid.h));
			return Col + Row * SIDE;
		}

		static SRegion Between(int First, int Last)
		{
			const int X = std::min(First % SIDE, Last % SIDE);
			const int Y = std::min(First / SIDE, Last / SIDE);
			return {X, Y, std::max(First % SIDE, Last % SIDE) - X + 1, std::max(First / SIDE, Last / SIDE) - Y + 1};
		}

		// 从图集取出的画笔翻转、旋转后仍标记原选区。普通地图取样可能有空洞或重复格。
		static std::optional<SRegion> FromBrush(const CTile *pTiles, int Width, int Height)
		{
			if(!pTiles || Width < 1 || Width > SIDE || Height < 1 || Height > SIDE)
				return std::nullopt;
			std::bitset<SIDE * SIDE> Used;
			int Left = SIDE, Right = 0, Top = SIDE, Bottom = 0;
			for(int i = 0; i < Width * Height; ++i)
			{
				const int Id = pTiles[i].m_Index;
				if(Used.test(Id))
					return std::nullopt;
				Used.set(Id);
				Left = std::min(Left, Id % SIDE);
				Right = std::max(Right, Id % SIDE);
				Top = std::min(Top, Id / SIDE);
				Bottom = std::max(Bottom, Id / SIDE);
			}
			const int W = Right - Left + 1, H = Bottom - Top + 1;
			if((W != Width || H != Height) && (W != Height || H != Width))
				return std::nullopt;
			return SRegion{Left, Top, W, H};
		}

		CUIRect Rect(const CUIRect &Grid) const
		{
			const float W = Grid.w / SIDE, H = Grid.h / SIDE;
			return {Grid.x + m_X * W, Grid.y + m_Y * H, m_Width * W, m_Height * H};
		}
	};
}

#endif
