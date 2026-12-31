#ifndef GAME_CLIENT_ORDERED_SPATIAL_INDEX_H
#define GAME_CLIENT_ORDERED_SPATIAL_INDEX_H

#include <base/vmath.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

// 各轴单独分桶，再对候选集合取交。远处坐标折回同一桶只增加候选，不会改变结果。
// 每个编号只访问一次，始终按原始 ID 顺序。位置和速度的最终计算仍由调用方负责。
template<int Capacity, int CellSize>
class COrderedSpatialIndex
{
	static constexpr int BUCKETS = 32;
	static constexpr int WORDS = (Capacity + 63) / 64;
	using TMask = std::array<uint64_t, WORDS>;
	using TAxis = std::array<TMask, BUCKETS>;
	TAxis m_X;
	TAxis m_Y;
	bool m_Usable = false;

	static bool InBounds(vec2 Pos)
	{
		return std::abs(Pos.x) <= 8388608.f && std::abs(Pos.y) <= 8388608.f;
	}

	static int Cell(float Value)
	{
		return static_cast<int>(std::floor(Value / CellSize));
	}

	static TMask Gather(const TAxis &Axis, int Low, int High)
	{
		TMask Result = Axis[Low & (BUCKETS - 1)];
		for(int Index = Low + 1; Index <= High; ++Index)
			for(int Word = 0; Word < WORDS; ++Word)
				Result[Word] |= Axis[Index & (BUCKETS - 1)][Word];
		return Result;
	}

public:
	void Reset()
	{
		m_X = {};
		m_Y = {};
		m_Usable = true;
	}

	void Insert(int Id, vec2 Pos)
	{
		if(!InBounds(Pos) || Id < 0 || Id >= Capacity)
		{
			m_Usable = false;
			return;
		}
		const uint64_t Bit = uint64_t{1} << (Id % 64);
		m_X[Cell(Pos.x) & (BUCKETS - 1)][Id / 64] |= Bit;
		m_Y[Cell(Pos.y) & (BUCKETS - 1)][Id / 64] |= Bit;
	}

	// 过长的线段或异常坐标让调用方直接遍历。浮点边界保留两个世界单位余量。
	template<typename F>
	bool Visit(vec2 From, vec2 To, float Radius, int First, F &&Accept) const
	{
		if(!m_Usable || !InBounds(From) || !InBounds(To) || !(Radius >= 0.f && Radius <= CellSize * BUCKETS) || First < 0)
			return false;
		const int X0 = Cell(std::min(From.x, To.x) - Radius - 2.f);
		const int X1 = Cell(std::max(From.x, To.x) + Radius + 2.f);
		const int Y0 = Cell(std::min(From.y, To.y) - Radius - 2.f);
		const int Y1 = Cell(std::max(From.y, To.y) + Radius + 2.f);
		if(X1 - X0 >= BUCKETS || Y1 - Y0 >= BUCKETS)
			return false;
		const auto X = Gather(m_X, X0, X1);
		const auto Y = Gather(m_Y, Y0, Y1);
		for(int Word = First / 64; Word < WORDS; ++Word)
		{
			uint64_t Bits = X[Word] & Y[Word];
			if(Word == First / 64)
				Bits &= ~uint64_t{0} << (First % 64);
			while(Bits != 0)
			{
				Accept(Word * 64 + std::countr_zero(Bits));
				Bits &= Bits - 1;
			}
		}
		return true;
	}
};

#endif
