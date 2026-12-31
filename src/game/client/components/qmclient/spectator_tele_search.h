#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SPECTATOR_TELE_SEARCH_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SPECTATOR_TELE_SEARCH_H

#include <base/str.h>
#include <base/vmath.h>

#include <game/mapitems.h>

#include <array>
#include <limits>

namespace qm_spectator_tele
{
	constexpr int GRID_COLUMNS = 8;
	constexpr int NUMBERS_PER_PAGE = GRID_COLUMNS * 2;

	inline bool Searchable(const CTeleTile &Tile)
	{
		return Tile.m_Number != 0 && IsValidTeleTile(Tile.m_Type) && IsTeleTileNumberUsedAny(Tile.m_Type);
	}

	inline int TileCount(int Width, int Height)
	{
		return Width > 0 && Height > 0 && Width <= std::numeric_limits<int>::max() / Height ? Width * Height : 0;
	}

	// 沿用编辑器的距离规则，跳过上一个目标附近的同编号格子。
	inline bool SeparateLocation(int First, int Second, int Width)
	{
		return distance(vec2(First % Width, First / Width), vec2(Second % Width, Second / Width)) >= 10.0f;
	}

	inline int FindNext(const CTeleTile *pTiles, int Width, int Height, int Number, int LastIndex)
	{
		const int Count = TileCount(Width, Height);
		if(!pTiles || Count == 0 || Number < 1 || Number > 255)
			return -1;
		if(LastIndex < 0 || LastIndex >= Count)
			LastIndex = -1;
		const auto Matches = [&](int Index) {
			const CTeleTile &Tile = pTiles[Index];
			return Tile.m_Number == Number && Searchable(Tile);
		};
		for(int Index = LastIndex + 1; Index < Count; ++Index)
		{
			if(!Matches(Index))
				continue;
			if(LastIndex == -1 || SeparateLocation(LastIndex, Index, Width))
				return Index;
		}
		// 到末尾后从地图起点重新查找；只有一处时仍定位到该处。
		for(int Index = 0; Index <= LastIndex; ++Index)
		{
			if(Matches(Index))
				return Index;
		}
		return -1;
	}

	class CNumberGrid
	{
		std::array<unsigned char, 255> m_aNumbers{};
		std::array<int, 256> m_aFirstIndex{};
		std::array<bool, 256> m_aCanCycle{};
		int m_Count = 0;
		int m_Page = 0;
		int m_Selected = -1;
		int m_LastIndex = -1;
		char m_aPageLabel[16]{};
		char m_aaLabels[NUMBERS_PER_PAGE][4]{};

		void FormatPage()
		{
			if(PageCount() > 1)
				str_format(m_aPageLabel, sizeof(m_aPageLabel), "%d / %d", m_Page + 1, PageCount());
			for(int Slot = 0; Slot < NUMBERS_PER_PAGE; ++Slot)
			{
				const int Number = NumberAt(Slot);
				if(!Number)
					break;
				str_format(m_aaLabels[Slot], sizeof(m_aaLabels[Slot]), "%d", Number);
			}
		}

	public:
		void Load(const CTeleTile *pTiles, int Width, int Height)
		{
			*this = {};
			if(!pTiles)
				return;

			// 只在第一次打开面板时收集编号，不持有跨地图的图层指针。
			m_aFirstIndex.fill(-1);
			const int Count = TileCount(Width, Height);
			for(int Index = 0; Index < Count; ++Index)
			{
				const CTeleTile &Tile = pTiles[Index];
				const int Number = Tile.m_Number;
				if(m_aCanCycle[Number] || !Searchable(Tile))
					continue;
				if(m_aFirstIndex[Number] == -1)
					m_aFirstIndex[Number] = Index;
				else if(SeparateLocation(m_aFirstIndex[Number], Index, Width))
					m_aCanCycle[Number] = true;
			}
			for(int Number = 1; Number <= 255; ++Number)
				if(m_aFirstIndex[Number] >= 0)
					m_aNumbers[m_Count++] = static_cast<unsigned char>(Number);
			FormatPage();
		}

		int Count() const { return m_Count; }
		int Page() const { return m_Page; }
		int PageCount() const { return (m_Count + NUMBERS_PER_PAGE - 1) / NUMBERS_PER_PAGE; }
		const char *PageLabel() const { return m_aPageLabel; }
		const char *LabelAt(int Slot) const { return NumberAt(Slot) ? m_aaLabels[Slot] : ""; }
		int SelectedNumber() const { return m_Selected < 0 ? 0 : m_aNumbers[m_Selected]; }
		bool ShowCycleHint() const { return m_Selected >= 0 && m_Selected / NUMBERS_PER_PAGE == m_Page && m_aCanCycle[SelectedNumber()]; }

		void ChangePage(int Direction)
		{
			if(Direction != 0 && PageCount() > 1)
			{
				m_Page = (m_Page + (Direction < 0 ? PageCount() - 1 : 1)) % PageCount();
				FormatPage();
			}
		}

		int NumberAt(int Slot) const
		{
			if(Slot < 0 || Slot >= NUMBERS_PER_PAGE)
				return 0;
			const int Index = m_Page * NUMBERS_PER_PAGE + Slot;
			return Index < m_Count ? m_aNumbers[Index] : 0;
		}

		int Select(int Slot, const CTeleTile *pTiles, int Width, int Height)
		{
			const int Number = NumberAt(Slot);
			if(!Number || !pTiles || m_aFirstIndex[Number] >= TileCount(Width, Height))
				return -1;
			// 首次点选直接使用缓存位置，仅连续点击有多处落点的编号时继续查找。
			int Index = m_aFirstIndex[Number];
			if(Number == SelectedNumber() && m_aCanCycle[Number])
				Index = FindNext(pTiles, Width, Height, Number, m_LastIndex);
			if(Index >= 0)
			{
				m_Selected = m_Page * NUMBERS_PER_PAGE + Slot;
				m_LastIndex = Index;
			}
			return Index;
		}
	};
}

#endif
