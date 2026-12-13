#include "auto_tile.h"

#include <cstring>

namespace EditorAutoTile
{
	bool SGrid::Valid() const
	{
		return m_Columns >= 1 && m_Columns <= MAX_GRID && m_Rows >= 1 && m_Rows <= MAX_GRID &&
		       (!m_Native || (m_Columns == 16 && m_Rows == 16));
	}

	bool SGrid::Fits(int Width, int Height) const
	{
		return Valid() && Width >= m_Columns && Height >= m_Rows &&
		       (!m_Native || (Width % 16 == 0 && Height % 16 == 0));
	}

	bool SGrid::Contains(int Cell) const
	{
		return Valid() && Cell >= (m_Native ? 1 : 0) && Cell < m_Columns * m_Rows;
	}

	void SRule::Cycle(int Slot)
	{
		if(Slot < TOP_LEFT || Slot > BOTTOM_RIGHT || Slot == CENTER)
			return;
		const int Bit = NeighborBit(Slot);
		if(m_Same & Bit)
		{
			m_Same &= ~Bit;
			m_Different |= Bit;
		}
		else if(m_Different & Bit)
			m_Different &= ~Bit;
		else
			m_Same |= Bit;
	}

	bool SPattern::AssignBlock(const SGrid &Grid, int TopLeft)
	{
		if(!Grid.Contains(TopLeft) || TopLeft % Grid.m_Columns + 3 > Grid.m_Columns || TopLeft / Grid.m_Columns + 3 > Grid.m_Rows)
			return false;
		for(int Slot = TOP_LEFT; Slot <= BOTTOM_RIGHT; ++Slot)
			m_aSlots[Slot] = TopLeft + Slot % 3 + Slot / 3 * Grid.m_Columns;
		return true;
	}

	int SPattern::Match(int Mask) const
	{
		// 自定义规则按显示顺序优先。未指定的角回退到相邻边，边再回退到填充格。
		for(const auto &Rule : m_aRules)
			if(Rule.m_Cell != EMPTY && (Mask & Rule.m_Same) == Rule.m_Same && !(Mask & Rule.m_Different))
				return Rule.m_Cell;

		const auto Has = [Mask](int Slot) { return (Mask & NeighborBit(Slot)) != 0; };
		for(int Corner : {TOP_LEFT, TOP_RIGHT, BOTTOM_LEFT, BOTTOM_RIGHT})
			if(!Has(Corner < CENTER ? TOP : BOTTOM) && !Has(Corner % 3 == 0 ? LEFT : RIGHT) && m_aSlots[Corner] != EMPTY)
				return m_aSlots[Corner];

		for(int Edge : {TOP, BOTTOM, LEFT, RIGHT})
			if(!Has(Edge) && m_aSlots[Edge] != EMPTY)
				return m_aSlots[Edge];

		for(int Corner : {TOP_LEFT, TOP_RIGHT, BOTTOM_LEFT, BOTTOM_RIGHT})
		{
			const int Inner = INNER_TOP_LEFT + (Corner > CENTER ? 2 : 0) + (Corner % 3 != 0 ? 1 : 0);
			if(!Has(Corner) && Has(Corner < CENTER ? TOP : BOTTOM) && Has(Corner % 3 == 0 ? LEFT : RIGHT) && m_aSlots[Inner] != EMPTY)
				return m_aSlots[Inner];
		}
		return m_aSlots[CENTER];
	}

	bool ValidRecipe(const SRecipe &Recipe)
	{
		const auto &Grid = Recipe.m_Grid;
		if(!Grid.Valid())
			return false;
		for(const auto &Pattern : Recipe.m_aPatterns)
		{
			for(int Cell : Pattern.m_aSlots)
				if(Cell != EMPTY && !Grid.Contains(Cell))
					return false;
			for(const auto &Rule : Pattern.m_aRules)
				if((Rule.m_Same & Rule.m_Different) || (Rule.m_Cell != EMPTY && !Grid.Contains(Rule.m_Cell)))
					return false;
		}
		return true;
	}

	std::optional<SPlan> Compile(const SRecipe &Recipe, bool Game)
	{
		if(!ValidRecipe(Recipe))
			return std::nullopt;

		// 每种地形至多引用 13 个基本格和 12 个自定义格，打包后不会占用保留的 0 号图块。
		static_assert((NUM_SLOTS + MAX_RULES) * (TERRAIN_TILES.size() - 1) <= 255);
		SPlan Plan;
		Plan.m_aCells.fill(EMPTY);
		for(size_t Type = 0; Type < TERRAIN_TILES.size(); ++Type)
		{
			if(Game != (Type != 0))
				continue;
			auto &aTable = Plan.m_aaOutput[Type];
			for(int Mask = 0; Mask < 256; ++Mask)
			{
				const int Cell = Recipe.m_aPatterns[Type].Match(Mask);
				if(Cell == EMPTY)
					continue;
				int Index = Cell;
				if(!Recipe.m_Grid.m_Native)
				{
					Index = 1;
					while(Index <= Plan.m_NumCells && Plan.m_aCells[Index] != Cell)
						++Index;
				}
				if(Plan.m_aCells[Index] == EMPTY)
				{
					Plan.m_aCells[Index] = Cell;
					++Plan.m_NumCells;
				}
				aTable[Mask] = (uint8_t)Index;
			}
			if(std::any_of(aTable.begin(), aTable.end(), [](uint8_t Id) { return Id != 0; }))
			{
				if(Game)
					Plan.m_aTerrain[TERRAIN_TILES[Type]] = (uint8_t)(Type + 1);
				else
					std::fill(Plan.m_aTerrain.begin() + 1, Plan.m_aTerrain.end(), 1);
			}
		}
		return Plan;
	}

	int PackedSize(const SGrid &Grid, int Width, int Height)
	{
		if(Grid.m_Native || !Grid.Fits(Width, Height))
			return 0;
		// 只打包最终会用到的素材。限制单格分辨率以免整张大图平铺时放大 256 倍。
		const int Side = std::max(1 + (Width - 1) / Grid.m_Columns, 1 + (Height - 1) / Grid.m_Rows);
		return std::min(Side, 128) * 16;
	}

	bool Pack(const SGrid &Grid, const SPlan &Plan, int Width, int Height, std::span<const uint8_t> Pixels, std::span<uint8_t> Output)
	{
		const int Size = PackedSize(Grid, Width, Height);
		if(!Size || (uint64_t)Width * Height * 4 != Pixels.size() || (size_t)Size * Size * 4 != Output.size())
			return false;
		const int Side = Size / 16;
		std::fill(Output.begin(), Output.end(), 0);
		for(int Id = 1; Id < 256; ++Id)
		{
			const int Cell = Plan.m_aCells[Id];
			if(Cell == EMPTY)
				continue;
			if(!Grid.Contains(Cell))
				return false;

			// 在原图的单元边界内按像素中心取样，非整除尺寸也不会越过最后一行或串到隔壁图块。
			const auto SourcePixel = [Side](int Block, int Count, int Length, int P) {
				const int64_t Begin = (int64_t)Block * Length / Count;
				const int64_t End = (int64_t)(Block + 1) * Length / Count;
				return (size_t)(Begin + (End - Begin) * (2 * P + 1) / (2 * Side));
			};
			for(int Y = 0; Y < Side; ++Y)
			{
				const size_t SrcY = SourcePixel(Cell / Grid.m_Columns, Grid.m_Rows, Height, Y);
				const size_t Row = (size_t)(Id / 16 * Side + Y) * Size + Id % 16 * Side;
				for(int X = 0; X < Side; ++X)
				{
					const size_t SrcX = SourcePixel(Cell % Grid.m_Columns, Grid.m_Columns, Width, X);
					std::memcpy(&Output[(Row + X) * 4], &Pixels[(SrcY * Width + SrcX) * 4], 4);
				}
			}
		}
		return true;
	}
}
