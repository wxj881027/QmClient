#ifndef GAME_MAP_QM_OUTLINE_GRADIENT_H
#define GAME_MAP_QM_OUTLINE_GRADIENT_H

#include <base/color.h>
#include <base/vmath.h>

#include <game/client/QmUi/ColorPickerColor.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <new>
#include <stdexcept>
#include <vector>

namespace qm_outline
{
	inline constexpr int MAX_COLORS = 5;

	class CGradient
	{
		static constexpr int STEPS_PER_PAIR = 8;
		std::array<ColorRGBA, (MAX_COLORS - 1) * STEPS_PER_PAIR + 1> m_aSamples{};
		std::array<unsigned, MAX_COLORS> m_aColors{};
		int m_Count = 0;

	public:
		void Update(const std::array<unsigned, MAX_COLORS> &aColors, int Count)
		{
			Count = std::clamp(Count, 1, MAX_COLORS);
			if(m_Count == Count && m_aColors == aColors)
				return;
			m_Count = Count;
			m_aColors = aColors;

			ColorRGBA From = color_cast<ColorRGBA>(ColorHSLA(aColors[0]));
			m_aSamples[0] = From;
			for(int Pair = 0; Pair + 1 < Count; ++Pair)
			{
				const ColorRGBA To = color_cast<ColorRGBA>(ColorHSLA(aColors[Pair + 1]));
				auto Start = qm_picker_color::FromRgba(From);
				auto End = qm_picker_color::FromRgba(To);
				// 无彩色没有可见色相，沿用另一端的色相，避免灰色过渡时绕过额外颜色。
				constexpr float ACHROMATIC_CHROMA = 1.0e-4f;
				if(Start.m_C < ACHROMATIC_CHROMA)
					Start.m_H = End.m_H;
				if(End.m_C < ACHROMATIC_CHROMA)
					End.m_H = Start.m_H;
				const float HueDelta = std::remainder(End.m_H - Start.m_H, 1.0f);
				for(int Step = 1; Step < STEPS_PER_PAIR; ++Step)
				{
					const float T = (float)Step / STEPS_PER_PAIR;
					m_aSamples[Pair * STEPS_PER_PAIR + Step] = qm_picker_color::ToRgba({mix(Start.m_L, End.m_L, T), mix(Start.m_C, End.m_C, T), Start.m_H + HueDelta * T, 1.0f});
				}
				m_aSamples[(Pair + 1) * STEPS_PER_PAIR] = To;
				From = To;
			}
		}

		int Steps() const { return std::max(0, m_Count - 1) * STEPS_PER_PAIR; }

		ColorRGBA Sample(float Position) const
		{
			const float Index = std::clamp(Position, 0.0f, 1.0f) * Steps();
			const int Lower = (int)Index;
			const auto &From = m_aSamples[Lower];
			const auto &To = m_aSamples[std::min(Lower + 1, Steps())];
			const float T = Index - Lower;
			return ColorRGBA(mix(From.r, To.r, T), mix(From.g, To.g, T), mix(From.b, To.b, T), 1.0f);
		}
	};

	struct SRegion
	{
		int m_Left = 0;
		int m_Right = 0;
		bool operator==(const SRegion &) const = default;
	};

	// 每张地图按完整格网构建一次，颜色、缩放和视口变化无需重算连通域。
	class CRegions
	{
		std::vector<uint32_t> m_vCellRegions;
		static constexpr uint32_t SINGLE_COLUMN = 1u << 31;
		struct SComponent
		{
			SRegion m_Region;
			int m_Type;
		};
		std::vector<SComponent> m_vRegions;
		bool m_Attempted = false;

	public:
		void Clear()
		{
			*this = CRegions{};
		}

		template<typename FType>
		void Ensure(int Width, int Height, FType &&TypeAt)
		{
			if(m_Attempted)
				return;
			m_Attempted = true;
			constexpr size_t MAX_TILES = 4096u * 4096u;
			if(Width <= 0 || Height <= 0 || (size_t)Width > MAX_TILES / Height)
				return;

			try
			{
				const uint32_t Size = (uint32_t)Width * Height;
				// 0 表示未访问。单列区域直接使用本格的 X，省去独立的范围记录。
				m_vCellRegions.resize(Size);
				std::vector<uint32_t> vPending;
				for(uint32_t Cell = 0; Cell < Size; ++Cell)
				{
					if(m_vCellRegions[Cell] != 0)
						continue;
					const int Type = TypeAt(Cell);
					if(Type == 0)
						continue;

					const uint32_t Region = (uint32_t)m_vRegions.size() + 1;
					const int StartX = Cell % Width;
					int Left = StartX;
					int Right = StartX;
					vPending.clear();
					const auto Visit = [&](uint32_t Index) {
						if(m_vCellRegions[Index] == 0 && TypeAt(Index) == Type)
						{
							m_vCellRegions[Index] = Region;
							vPending.push_back(Index);
						}
					};
					Visit(Cell);
					// 广度优先队列在遍历中继续增长，range-for 无法表达动态边界。
					// NOLINTNEXTLINE(modernize-loop-convert)
					for(size_t Read = 0; Read < vPending.size(); ++Read)
					{
						const uint32_t Index = vPending[Read];
						const int X = Index % Width;
						Left = std::min(Left, X);
						Right = std::max(Right, X);
						if(X > 0)
							Visit(Index - 1);
						if(X + 1 < Width)
							Visit(Index + 1);
						if(Index >= (uint32_t)Width)
							Visit(Index - Width);
						if(Index + Width < Size)
							Visit(Index + Width);
					}
					if(Left != Right)
						m_vRegions.push_back({{Left, Right + 1}, Type});
					else
					{
						for(const uint32_t Index : vPending)
							m_vCellRegions[Index] = SINGLE_COLUMN | (uint32_t)Type;
					}
				}
			}
			catch(const std::bad_alloc &)
			{
				Clear();
				m_Attempted = true;
			}
			catch(const std::length_error &)
			{
				Clear();
				m_Attempted = true;
			}
		}

		SRegion At(size_t Index, int X) const
		{
			const uint32_t Region = Index < m_vCellRegions.size() ? m_vCellRegions[Index] : 0;
			if(Region == 0 || (Region & SINGLE_COLUMN))
				return {X, X + 1};
			return m_vRegions[Region - 1].m_Region;
		}

		int TypeAt(size_t Index) const
		{
			const uint32_t Region = Index < m_vCellRegions.size() ? m_vCellRegions[Index] : 0;
			if(Region == 0 || (Region & SINGLE_COLUMN))
				return (int)(Region & ~SINGLE_COLUMN);
			return m_vRegions[Region - 1].m_Type;
		}

		bool Attempted() const { return m_Attempted; }
		bool Ready() const { return !m_vCellRegions.empty(); }
	};

	struct SBrush
	{
		const CGradient *m_pGradient = nullptr;
		float m_Left = 0.0f;
		float m_Right = 1.0f;
		float m_Brightness = 1.0f;

		ColorRGBA At(float X, float Alpha) const
		{
			ColorRGBA Color = m_pGradient->Sample((X - m_Left) / (m_Right - m_Left));
			Color.r = std::min(1.0f, Color.r * m_Brightness);
			Color.g = std::min(1.0f, Color.g * m_Brightness);
			Color.b = std::min(1.0f, Color.b * m_Brightness);
			return Color.WithAlpha(Alpha);
		}
	};
}

#endif
