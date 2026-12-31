#ifndef GAME_PENALTY_SAMPLING_H
#define GAME_PENALTY_SAMPLING_H

#include <game/mapitems.h>
#include <game/qm_axiom_quad_collision.h>

#include <array>
#include <utility>

namespace QmCollision
{
	constexpr bool IsPenaltyTile(int Tile)
	{
		return Tile == TILE_DEATH || Tile == TILE_FREEZE || Tile == TILE_DFREEZE || Tile == TILE_LFREEZE;
	}

	template<typename TCollision>
	bool HasPenaltyTile(const TCollision &Collision, int Index)
	{
		return IsPenaltyTile(Collision.GetTileIndex(Index)) ||
		       IsPenaltyTile(Collision.GetFrontTileIndex(Index)) ||
		       IsPenaltyTile(Collision.GetSwitchType(Index));
	}

	// 一次采样内共用图层读取和动态候选。每个点仍单独判定，原有顺序、首个命中和提前退出不变。
	template<typename TCollision>
	class CPenaltyArea
	{
		const TCollision &m_Collision;
		// 角色宽度小于一格，通常至多跨四格。更大的区域照常检测未缓存的格子。
		std::array<int, 4> m_aChecked;
		size_t m_Count = 0;
		decltype(std::declval<const TCollision &>().PrepareQuadPenaltyArea(vec2(), 0.0f)) m_Quads;

	public:
		CPenaltyArea(const TCollision &Collision, vec2 Center, float Radius) :
			m_Collision(Collision), m_Quads(Collision.PrepareQuadPenaltyArea(Center, Radius))
		{
		}

		bool operator()(vec2 Sample)
		{
			const int Index = m_Collision.GetPureMapIndex(Sample);
			size_t i = 0;
			while(i < m_Count && m_aChecked[i] != Index)
				++i;
			if(i == m_Count)
			{
				if(HasPenaltyTile(m_Collision, Index))
					return true;
				if(m_Count < m_aChecked.size())
					m_aChecked[m_Count++] = Index;
			}
			// 同一格内的角点也可能跨过移动冻结区的边界。
			return m_Quads.HasPenalty(Sample);
		}
	};
}

#endif
