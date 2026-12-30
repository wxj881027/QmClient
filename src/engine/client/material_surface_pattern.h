#ifndef ENGINE_CLIENT_MATERIAL_SURFACE_PATTERN_H
#define ENGINE_CLIENT_MATERIAL_SURFACE_PATTERN_H

#include <engine/client/rounded_rect_directions.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace material
{
	// 只按连接方式分组。尺寸、UV、弧线和阴影完全由顶点决定。
	enum class ESurfacePattern : uint8_t
	{
		QUADS,
		GRID,
		FEATHER,
		FEATHER_GRID,
		ROUND_1,
		ROUND_2,
		ROUND_3,
		ROUND_4,
		ROUND_GRID_1,
		ROUND_GRID_2,
		ROUND_GRID_3,
		ROUND_GRID_4,
		PARTIAL_1,
		PARTIAL_2,
		PARTIAL_3,
		PARTIAL_GRID_1,
		PARTIAL_GRID_2,
		PARTIAL_GRID_3,
		CAPSULE_32,
		CAPSULE_36,
		CAPSULE_64,
		CAPSULE_68,
		CAPSULE_EDGE_32,
		CAPSULE_EDGE_36,
		CAPSULE_EDGE_64,
		CAPSULE_EDGE_68,
		COUNT,
	};

	namespace surface
	{
		using EPattern = ESurfacePattern;
		inline constexpr unsigned SEGMENTS = CQmRoundedRectDirections::MAX_SEGMENTS;
		inline constexpr unsigned COLUMNS = 4;
		inline constexpr unsigned ROWS = 2;
		inline constexpr int CORNER_ROWS = 12;
		inline constexpr int BODY_ROWS = 8;
		inline constexpr int FEATHER_ROWS = CORNER_ROWS * 2 + BODY_ROWS;
		// 常用形状的固定索引可覆盖相邻的多个表面。超过容量时只拆分绘制。
		inline constexpr unsigned MAX_BATCH = 8;
		static_assert(SEGMENTS >= 2 && SEGMENTS % 2 == 0);

		constexpr EPattern Rounded(unsigned Corners, bool Grid)
		{
			return static_cast<EPattern>(static_cast<unsigned>(Grid ? EPattern::ROUND_GRID_1 : EPattern::ROUND_1) + Corners - 1);
		}

		constexpr EPattern Partial(unsigned Corners, bool Grid)
		{
			return static_cast<EPattern>(static_cast<unsigned>(Grid ? EPattern::PARTIAL_GRID_1 : EPattern::PARTIAL_1) + Corners - 1);
		}

		// 每象限有 8 段端头，可选 8 段肩部与 1 段直边。
		inline constexpr std::array<unsigned, 4> CAPSULE_SIZES{32, 36, 64, 68};
		constexpr EPattern Capsule(unsigned Count, bool Edge)
		{
			for(unsigned i = 0; i < CAPSULE_SIZES.size(); ++i)
				if(CAPSULE_SIZES[i] == Count)
					return static_cast<EPattern>(static_cast<unsigned>(Edge ? EPattern::CAPSULE_EDGE_32 : EPattern::CAPSULE_32) + i);
			return EPattern::COUNT;
		}

		// 兼容路径和设备索引都从这一处取四角，保留逐层混合、扇面顺序和退化图元。
		template<typename F>
		constexpr unsigned Visit(EPattern Pattern, F &&Quad)
		{
			if(Pattern == EPattern::QUADS)
			{
				Quad(0, 1, 2, 3);
				return 4;
			}
			if(Pattern == EPattern::FEATHER || Pattern == EPattern::FEATHER_GRID)
			{
				const unsigned Columns = Pattern == EPattern::FEATHER_GRID ? COLUMNS : 1;
				// 每行保留四个直接计算的侧边点，再排插值采样点。浮点 mix 的末点可能与右边界相差一个舍入单位。
				const unsigned Stride = 4 + Columns + 1;
				const auto Band = [&](unsigned Top, unsigned Bottom) {
					for(unsigned X = 0; X < Columns; ++X)
						Quad(Top + X, Top + X + 1, Bottom + X + 1, Bottom + X);
				};
				unsigned Prev = Columns + 1;
				Band(0, Prev + 4);
				for(int Y = 0; Y < FEATHER_ROWS; ++Y)
				{
					const unsigned Next = Prev + Stride;
					Quad(Prev, Prev + 1, Next + 1, Next);
					Band(Prev + 4, Next + 4);
					Quad(Prev + 2, Prev + 3, Next + 3, Next + 2);
					Prev = Next;
				}
				Band(Prev + 4, Prev + Stride);
				return Prev + Stride + Columns + 1;
			}

			if(Pattern >= EPattern::CAPSULE_32)
			{
				const bool Edge = Pattern >= EPattern::CAPSULE_EDGE_32;
				const auto First = Edge ? EPattern::CAPSULE_EDGE_32 : EPattern::CAPSULE_32;
				const unsigned Count = CAPSULE_SIZES[static_cast<unsigned>(Pattern) - static_cast<unsigned>(First)];
				const unsigned Stride = Edge ? 2 : 1;
				for(unsigned i = 0; i < Count; ++i)
				{
					const unsigned A = 1 + i * Stride;
					const unsigned B = 1 + ((i + 1) % Count) * Stride;
					if(Edge)
						Quad(A, B, B + 1, A + 1);
					Quad(0, A + Stride - 1, B + Stride - 1, 0);
				}
				return 1 + Count * Stride;
			}

			const bool PartialFeather = Pattern >= EPattern::PARTIAL_1;
			const bool Grid = Pattern == EPattern::GRID || Pattern >= (PartialFeather ? EPattern::PARTIAL_GRID_1 : EPattern::ROUND_GRID_1);
			const auto FirstCorner = PartialFeather ? Partial(1, Grid) : Rounded(1, Grid);
			const unsigned Corners = Pattern == EPattern::GRID ? 0 : static_cast<unsigned>(Pattern) - static_cast<unsigned>(FirstCorner) + 1;
			unsigned Prefix = 0;
			if(PartialFeather)
			{
				// 先沿外圈依次画圆弧和直边，再由通用圆角填充处理内圈。
				for(unsigned Corner = 0; Corner < Corners; ++Corner)
				{
					for(unsigned i = 0; i < CORNER_ROWS; ++i)
					{
						const unsigned A = Prefix + i * 2;
						Quad(A, A + 2, A + 3, A + 1);
					}
					Prefix += 2 * (CORNER_ROWS + 1);
				}
				for(int i = 0; i < 4; ++i)
				{
					Quad(Prefix, Prefix + 1, Prefix + 2, Prefix + 3);
					Prefix += 4;
				}
			}

			// 每角一个中心点和完整弧线，仍按每两段交替绘制各角。
			for(unsigned i = 0; i < SEGMENTS && Corners; i += 2)
				for(unsigned Corner = 0; Corner < Corners; ++Corner)
				{
					const unsigned Center = Prefix + Corner * (SEGMENTS + 2);
					Quad(Center, Center + i + 1, Center + i + 2, Center + i + 3);
				}

			const unsigned Rects = Corners ? 5 + (4 - Corners) : 1;
			unsigned Base = Prefix + Corners * (SEGMENTS + 2);
			for(unsigned Rect = 0; Rect < Rects; ++Rect)
			{
				if(Grid)
				{
					for(unsigned Y = 0; Y < ROWS; ++Y)
						for(unsigned X = 0; X < COLUMNS; ++X)
						{
							const unsigned Top = Base + Y * (COLUMNS + 1) + X;
							Quad(Top, Top + 1, Top + COLUMNS + 2, Top + COLUMNS + 1);
						}
					Base += (COLUMNS + 1) * (ROWS + 1);
				}
				else
				{
					Quad(Base, Base + 1, Base + 2, Base + 3);
					Base += 4;
				}
			}
			return Base;
		}

		struct SLayout
		{
			unsigned m_FirstIndex;
			unsigned m_Quads;
			unsigned m_Vertices;
		};

		inline constexpr auto LAYOUTS = [] {
			std::array<SLayout, static_cast<size_t>(EPattern::COUNT)> aLayouts{};
			unsigned First = 0;
			for(size_t i = 0; i < aLayouts.size(); ++i)
			{
				unsigned Quads = 0;
				const unsigned Vertices = Visit(static_cast<EPattern>(i), [&](unsigned, unsigned, unsigned, unsigned) { ++Quads; });
				aLayouts[i] = {First, Quads, Vertices};
				First += Quads * 6 * MAX_BATCH;
			}
			return aLayouts;
		}();

		constexpr const SLayout &Layout(EPattern Pattern) { return LAYOUTS[static_cast<size_t>(Pattern)]; }
		inline constexpr unsigned MAX_VERTICES = [] {
			unsigned Max = 0;
			for(const auto &Entry : LAYOUTS)
				if(Entry.m_Vertices > Max)
					Max = Entry.m_Vertices;
			return Max;
		}();
		static_assert(MAX_VERTICES * MAX_BATCH <= UINT16_MAX);
		inline constexpr unsigned INDEX_COUNT = LAYOUTS.back().m_FirstIndex + LAYOUTS.back().m_Quads * 6 * MAX_BATCH;
	}
}

#endif
