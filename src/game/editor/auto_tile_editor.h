#ifndef GAME_EDITOR_AUTO_TILE_EDITOR_H
#define GAME_EDITOR_AUTO_TILE_EDITOR_H

#include "auto_tile.h"

namespace EditorAutoTile
{
	// 每页至多展示 16×16 格，行列余数各自截断，不能把上一行末尾选成下一行开头。
	struct SPage
	{
		int m_Column;
		int m_Row;
		int m_Width;
		int m_Height;
		int m_Count;

		static SPage For(const SGrid &Grid, int Page)
		{
			if(!Grid.Valid())
				return {0, 0, 0, 0, 0};
			const int Across = (Grid.m_Columns + 15) / 16;
			const int Count = Across * ((Grid.m_Rows + 15) / 16);
			Page = std::clamp(Page, 0, Count - 1);
			const int Column = Page % Across * 16;
			const int Row = Page / Across * 16;
			return {Column, Row, std::min(16, Grid.m_Columns - Column), std::min(16, Grid.m_Rows - Row), Count};
		}

		int Hit(const SGrid &Grid, float U, float V) const
		{
			if(m_Count == 0 || !(U >= 0 && V >= 0 && U < 1 && V < 1))
				return EMPTY;
			const int Cell = (m_Row + (int)(V * m_Height)) * Grid.m_Columns + m_Column + (int)(U * m_Width);
			return Grid.Contains(Cell) ? Cell : EMPTY;
		}
	};

	// 切换来源类型保留各模式的草稿；切换图片时由上层重新创建。
	struct SAuthoring
	{
		enum EMode
		{
			ATLAS,
			GRID,
			SINGLE,
			NUM_MODES
		};
		std::array<SRecipe, NUM_MODES> m_aRecipes;
		int m_Mode = ATLAS;
		int m_Terrain = 1;
		int m_Slot = CENTER;
		int m_Rule = 0;
		int m_Page = 0;
		bool m_Custom = false;
		bool m_Block = false;
		bool m_SingleInitialized = false;

		SAuthoring()
		{
			m_aRecipes[GRID].m_Grid = {3, 3, false};
			m_aRecipes[SINGLE].m_Grid = {1, 1, false};
		}

		SRecipe &Recipe() { return m_aRecipes[m_Mode]; }
		SPattern &Pattern() { return Recipe().m_aPatterns[m_Terrain]; }
		SRule &Rule() { return Pattern().m_aRules[m_Rule]; }
		int &Cell() { return m_Custom ? Rule().m_Cell : Pattern().m_aSlots[m_Slot]; }

		void SelectMode(int Mode)
		{
			if(Mode < 0 || Mode >= NUM_MODES)
				return;
			m_Mode = Mode;
			if(Mode == SINGLE && !m_SingleInitialized)
			{
				Pattern().m_aSlots[CENTER] = 0;
				m_SingleInitialized = true;
			}
			m_Page = 0;
			m_Block = false;
			m_Custom = false;
			m_Slot = CENTER;
		}

		void SelectImage(bool Game, int Width, int Height)
		{
			*this = SAuthoring{};
			m_Terrain = Game ? 1 : 0;
			m_aRecipes[GRID].m_Grid = {std::min(3, Width), std::min(3, Height), false};
			SelectMode(m_aRecipes[ATLAS].m_Grid.Fits(Width, Height) ? ATLAS : SINGLE);
		}

		void SetGrid(int Columns, int Rows)
		{
			const SGrid Grid{Columns, Rows, false};
			if(!Grid.Valid() || Grid == m_aRecipes[GRID].m_Grid)
				return;
			m_aRecipes[GRID] = {};
			m_aRecipes[GRID].m_Grid = Grid;
			SelectMode(GRID);
		}

		bool Restore(const SRecipe &Saved, int Width, int Height)
		{
			if(!Saved.m_Grid.Fits(Width, Height) || !ValidRecipe(Saved))
				return false;
			SelectMode(Saved.m_Grid.m_Native ? ATLAS : Saved.m_Grid.m_Columns == 1 && Saved.m_Grid.m_Rows == 1 ? SINGLE :
															     GRID);
			Recipe() = Saved;
			return true;
		}

		bool Assign(int Index)
		{
			if(!Recipe().m_Grid.Contains(Index))
				return false;
			if(m_Block)
			{
				if(!Pattern().AssignBlock(Recipe().m_Grid, Index))
					return false;
				m_Block = false;
				m_Slot = CENTER;
			}
			else
				Cell() = Index;
			return true;
		}
	};
}

#endif
