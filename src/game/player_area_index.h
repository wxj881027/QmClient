#ifndef GAME_PLAYER_AREA_INDEX_H
#define GAME_PLAYER_AREA_INDEX_H

#include "client_id_set.h"

#include <base/vmath.h>

#include <array>
#include <cmath>
#include <optional>

// 两轴分别折叠到固定数量的格子，位号由调用方选择角色 ID 或实体链顺序。
// 只在一轮模拟内借用。移动后补入新位置，不必移除旧位，重复命中仍只会精判一次。
class CPlayerAreaIndex
{
	static constexpr int NUM_BINS = 32;
	using TAxis = std::array<CClientIdSet, NUM_BINS>;
	TAxis m_aX;
	TAxis m_aY;

public:
	static bool InRange(vec2 Pos)
	{
		// 大坐标、无穷和 NaN 回到直接遍历，确保格号和跨度的运算在 int 范围内。
		constexpr float Max = 16777216.0f;
		return std::abs(Pos.x) <= Max && std::abs(Pos.y) <= Max;
	}

private:
	static int Cell(float Value) { return static_cast<int>(Value / 128.0f); }
	static unsigned Bin(int Index) { return static_cast<unsigned>(Index) % NUM_BINS; }

	static CClientIdSet Gather(const TAxis &Axis, int First, int Last)
	{
		CClientIdSet Result = Axis[Bin(First)];
		for(int Index = First + 1; Index <= Last; ++Index)
			Result |= Axis[Bin(Index)];
		return Result;
	}

public:
	// 失败后整张表不可用于排除候选。
	[[nodiscard]] bool Include(int Id, vec2 Pos)
	{
		if(!InRange(Pos) || Id < 0 || Id >= MAX_CLIENTS)
			return false;
		m_aX[Bin(Cell(Pos.x))].insert(Id);
		m_aY[Bin(Cell(Pos.y))].insert(Id);
		return true;
	}

	// 空集合表示无候选。没有返回值表示范围过大或异常，调用方保留原集合。
	std::optional<CClientIdSet> Query(vec2 Min, vec2 Max) const
	{
		if(!InRange(Min) || !InRange(Max) || Min.x > Max.x || Min.y > Max.y)
			return std::nullopt;
		const int Left = Cell(Min.x), Right = Cell(Max.x);
		const int Top = Cell(Min.y), Bottom = Cell(Max.y);
		if(Right - Left + Bottom - Top >= NUM_BINS / 2)
			return std::nullopt;
		CClientIdSet X = Gather(m_aX, Left, Right);
		X &= Gather(m_aY, Top, Bottom);
		return X;
	}

	CClientIdSet Narrow(CClientIdSet Players, vec2 Min, vec2 Max, int Always = -1) const
	{
		if(auto Around = Query(Min, Max))
		{
			Around->insert(Always);
			Players &= *Around;
		}
		return Players;
	}
};

#endif
