#ifndef GAME_EDITOR_AUTO_TILE_H
#define GAME_EDITOR_AUTO_TILE_H

#include <game/mapitems.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

class IStorage;

namespace EditorAutoTile
{
	// 0 为普通图层轮廓，其余下标与自动映射的游戏层参考项一致。
	constexpr std::array<int, 10> TERRAIN_TILES = {0, TILE_SOLID, TILE_DEATH, TILE_NOHOOK, TILE_FREEZE, TILE_UNFREEZE, TILE_DFREEZE, TILE_DUNFREEZE, TILE_LFREEZE, TILE_LUNFREEZE};
	constexpr int MAX_GRID = 256;
	constexpr int MAX_RULES = 12;
	constexpr int EMPTY = -1;
	enum ESlot
	{
		TOP_LEFT,
		TOP,
		TOP_RIGHT,
		LEFT,
		CENTER,
		RIGHT,
		BOTTOM_LEFT,
		BOTTOM,
		BOTTOM_RIGHT,
		INNER_TOP_LEFT,
		INNER_TOP_RIGHT,
		INNER_BOTTOM_LEFT,
		INNER_BOTTOM_RIGHT,
		NUM_SLOTS
	};

	// 自定义网格的第 0 格也可以是素材。只有原生图集保留第 0 格为空。
	struct SGrid
	{
		int m_Columns = 16;
		int m_Rows = 16;
		bool m_Native = true;
		bool Valid() const;
		bool Fits(int Width, int Height) const;
		bool Contains(int Cell) const;
		bool operator==(const SGrid &) const = default;
	};

	// 八邻域按从左到右、从上到下的顺序编号，跳过中心格。
	constexpr int NeighborBit(int Slot)
	{
		return Slot == CENTER ? 0 : 1 << (Slot < CENTER ? Slot : Slot - 1);
	}

	struct SRule
	{
		int m_Cell = EMPTY;
		uint8_t m_Same = 0;
		uint8_t m_Different = 0;
		void Cycle(int Slot);
		bool operator==(const SRule &) const = default;
	};

	struct SPattern
	{
		std::array<int, NUM_SLOTS> m_aSlots;
		std::array<SRule, MAX_RULES> m_aRules{};
		SPattern() { m_aSlots.fill(EMPTY); }
		bool AssignBlock(const SGrid &Grid, int TopLeft);
		int Match(int Mask) const;
		bool operator==(const SPattern &) const = default;
	};

	struct SRecipe
	{
		SGrid m_Grid;
		std::array<SPattern, TERRAIN_TILES.size()> m_aPatterns;
		bool operator==(const SRecipe &) const = default;
	};

	struct STiles
	{
		const CTile *m_pTiles;
		int m_Width;
		int m_Height;
		bool Inside(int X, int Y) const { return m_pTiles && X >= 0 && Y >= 0 && X < m_Width && Y < m_Height; }
		uint8_t Index(int X, int Y) const { return Inside(X, Y) ? m_pTiles[(size_t)Y * m_Width + X].m_Index : 0; }
	};

	// 预览、整层生成和局部更新共用查找表。每种地形只需展开 256 种邻接关系一次。
	struct SPlan
	{
		std::array<int, 256> m_aCells{};
		std::array<uint8_t, 256> m_aTerrain{};
		std::array<std::array<uint8_t, 256>, TERRAIN_TILES.size()> m_aaOutput{};
		int m_NumCells = 0;

		template<typename F>
		uint8_t Resolve(int X, int Y, F Read) const
		{
			const int Terrain = m_aTerrain[Read(X, Y)];
			if(Terrain == 0)
				return 0;
			int Mask = 0;
			for(int Slot = TOP_LEFT; Slot <= BOTTOM_RIGHT; ++Slot)
				if(Slot != CENTER && m_aTerrain[Read(X + (Slot % 3 - 1), Y + (Slot / 3 - 1))] == Terrain)
					Mask |= NeighborBit(Slot);
			return m_aaOutput[Terrain - 1][Mask];
		}

		uint8_t At(const STiles &Source, int X, int Y) const
		{
			return Resolve(X, Y, [&](int Col, int Row) { return Source.Index(Col, Row); });
		}

		// 用原笔画的历史还原笔画前的邻域，保留与旧规则结果不同的手绘格（包括手动擦除）。
		// 按行合并相邻范围，远隔的两笔之间不扫描。跨行重叠由调用方按坐标合并。
		template<typename THistory, typename F>
		void Changes(const STiles &Source, const STiles &Target, const THistory &History, F Emit) const
		{
			if(!Target.m_pTiles || !Source.m_pTiles || Target.m_Width != Source.m_Width || Target.m_Height != Source.m_Height)
				return;
			const auto Before = [&](int X, int Y) -> uint8_t {
				if(!Source.Inside(X, Y))
					return 0;
				const auto Line = History.find(Y);
				if(Line != History.end())
				{
					const auto Cell = Line->second.find(X);
					if(Cell != Line->second.end() && Cell->second.m_Changed)
						return Cell->second.m_Previous.m_Index;
				}
				return Source.Index(X, Y);
			};
			for(const auto &[Y, Line] : History)
			{
				int NextX = 0;
				for(const auto &[X, Change] : Line)
				{
					if(!Change.m_Changed || !Source.Inside(X, Y) || m_aTerrain[Change.m_Previous.m_Index] == m_aTerrain[Source.Index(X, Y)])
						continue;
					for(int Col = std::max(X - 1, NextX); Col < Target.m_Width && Col <= X + 1; ++Col)
						for(int Row = std::max(0, Y - 1); Row < Target.m_Height && Row <= Y + 1; ++Row)
						{
							const auto &Tile = Target.m_pTiles[(size_t)Row * Target.m_Width + Col];
							const uint8_t New = At(Source, Col, Row);
							if(Tile.m_Index == New || (Tile.m_Flags & (TILEFLAG_ROTATE | TILEFLAG_XFLIP | TILEFLAG_YFLIP)))
								continue;
							if(Tile.m_Index == Resolve(Col, Row, Before))
								Emit(Col, Row, New);
						}
					NextX = X >= Target.m_Width - 1 ? Target.m_Width : X + 2;
				}
			}
		}
	};

	bool ValidRecipe(const SRecipe &Recipe);
	std::optional<SPlan> Compile(const SRecipe &Recipe, bool Game);
	int PackedSize(const SGrid &Grid, int Width, int Height);
	bool Pack(const SGrid &Grid, const SPlan &Plan, int Width, int Height, std::span<const uint8_t> Pixels, std::span<uint8_t> Output);

	// 编辑器本地预设。只记录原图中的格号和匹配条件，不改动地图格式或 DDNet 的 .rules。
	constexpr unsigned MAX_PRESET_SIZE = 8192;
	std::string Serialize(const SRecipe &Recipe);
	std::optional<SRecipe> Parse(std::string_view Text);
	bool SavePreset(IStorage &Storage, std::string_view Name, bool Game, const SRecipe &Recipe);
	std::optional<SRecipe> LoadPreset(IStorage &Storage, std::string_view Name, bool Game);
}

#endif
