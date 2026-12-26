#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_REPLAY_SEEK_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_REPLAY_SEEK_H

#include <base/vmath.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <tuple>
#include <vector>

namespace qmclient::rank_ghost
{
	// 借鉴 DDFile Viewer 的局部连通域思路。只在定位时读取地图，不模拟角色或修改碰撞。
	class CSeekRegion
	{
		static constexpr int RADIUS = 36;
		static constexpr int SIDE = 2 * RADIUS + 1;
		std::array<int8_t, SIDE * SIDE> m_aSteps;
		int m_Left = 0;
		int m_Top = 0;

	public:
		vec2 m_Origin;

		template<typename TPassable>
		CSeekRegion(vec2 Origin, int Width, int Height, TPassable Passable) :
			m_Origin(Origin)
		{
			m_aSteps.fill(-1);
			if(!(Origin.x >= 0 && Origin.y >= 0 && Origin.x < Width * 32.0f && Origin.y < Height * 32.0f))
				return;
			m_Left = static_cast<int>(Origin.x / 32) - RADIUS;
			m_Top = static_cast<int>(Origin.y / 32) - RADIUS;
			if(!Passable(m_Left + RADIUS, m_Top + RADIUS))
				return;
			std::array<int, SIDE * SIDE> aQueue;
			int Count = 1;
			aQueue[0] = RADIUS * SIDE + RADIUS;
			m_aSteps[aQueue[0]] = 0;
			for(int i = 0; i < Count; ++i)
			{
				const int Cell = aQueue[i];
				if(m_aSteps[Cell] >= RADIUS)
					break;
				// 离中心不到 RADIUS 的格子四邻一定在数组内。
				for(int Next : {Cell - SIDE, Cell + SIDE, Cell - 1, Cell + 1})
				{
					const int X = m_Left + Next % SIDE;
					const int Y = m_Top + Next / SIDE;
					if(m_aSteps[Next] >= 0 || X < 0 || Y < 0 || X >= Width || Y >= Height || !Passable(X, Y))
						continue;
					m_aSteps[Next] = static_cast<int8_t>(m_aSteps[Cell] + 1);
					aQueue[Count++] = Next;
				}
			}
		}

		int Steps(int X, int Y) const
		{
			const int Col = X / 32 - m_Left;
			const int Row = Y / 32 - m_Top;
			if(X < 0 || Y < 0 || Col < 0 || Row < 0 || Col >= SIDE || Row >= SIDE)
				return -1;
			return m_aSteps[Row * SIDE + Col];
		}

		bool Intersects(int MinX, int MinY, int MaxX, int MaxY) const
		{
			return MaxX / 32 >= m_Left && MaxY / 32 >= m_Top && MinX / 32 < m_Left + SIDE && MinY / 32 < m_Top + SIDE;
		}
	};

	// 每个块只保存包围盒和入块前最近的检查点，不给每帧重复保存坐标。
	class CTrackIndex
	{
		struct SBlock
		{
			int m_MinX, m_MinY, m_MaxX, m_MaxY;
			int m_Checkpoint;
			bool Overlaps(const CSeekRegion &Region) const { return Region.Intersects(m_MinX, m_MinY, m_MaxX, m_MaxY); }
		};
		std::vector<SBlock> m_vBlocks;

	public:
		static constexpr int BLOCK_SIZE = 128;
		const auto &Blocks() const { return m_vBlocks; }
		void Append(int Frame, int X, int Y, int Checkpoint)
		{
			if(Frame % BLOCK_SIZE == 0)
				m_vBlocks.push_back({X, Y, X, Y, Checkpoint});
			else
			{
				auto &Block = m_vBlocks.back();
				Block.m_MinX = std::min(Block.m_MinX, X);
				Block.m_MinY = std::min(Block.m_MinY, Y);
				Block.m_MaxX = std::max(Block.m_MaxX, X);
				Block.m_MaxY = std::max(Block.m_MaxY, Y);
			}
		}
	};

	struct SSeekMatch
	{
		int m_Member = 0;
		int m_Tick = -1;
		std::tuple<bool, bool, int, float> m_Score{};

		void Consider(const CSeekRegion &Region, int X, int Y, int Member, int Tick, bool SameName, int Wanted, int Checkpoint)
		{
			const int Steps = Region.Steps(X, Y);
			if(Steps < 0)
				return;
			const vec2 Delta = vec2(X, Y) - Region.m_Origin;
			const auto Score = std::make_tuple(!SameName, Wanted >= 0 && Wanted != Checkpoint, Steps, dot(Delta, Delta));
			if(m_Tick < 0 || Score < m_Score)
			{
				m_Score = Score;
				m_Member = Member;
				m_Tick = Tick;
			}
		}
	};
}

#endif
