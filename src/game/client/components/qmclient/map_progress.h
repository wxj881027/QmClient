#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_PROGRESS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_PROGRESS_H

#include <engine/shared/protocol.h>

#include <game/collision.h>
#include <game/mapitems.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <queue>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>

namespace QmMapProgress
{
	constexpr int NUM_TIME_CHECKPOINTS = TILE_TIME_CHECKPOINT_LAST - TILE_TIME_CHECKPOINT_FIRST + 1;
	constexpr int INF = std::numeric_limits<int>::max();

	constexpr int EFFORT_SCALE = 1000;
	constexpr int64_t EFFORT_INF = std::numeric_limits<int64_t>::max();

	struct SRouteCost
	{
		int m_Risk = INF;
		int m_Water = INF;
		int64_t m_Effort = EFFORT_INF;
		int m_Length = INF;
		int m_Unsupported = INF;

		static constexpr SRouteCost Zero() { return {0, 0, 0, 0, 0}; }

		auto Key() const { return std::tie(m_Risk, m_Water, m_Effort, m_Length, m_Unsupported); }
		bool operator<(const SRouteCost &Other) const { return Key() < Other.Key(); }
		bool operator==(const SRouteCost &Other) const { return Key() == Other.Key(); }
		bool operator!=(const SRouteCost &Other) const { return !(*this == Other); }

		// 反向松弛时计入正向落点。传送只免去基础步长，落点仍有风险和地形代价。
		SRouteCost AddTile(bool Water, bool NearDeath, int Penalty, bool Grounded, bool Teleport = false) const
		{
			const int Risk = Water || NearDeath;
			const int Length = Teleport ? 0 : 1;
			const int Unsupported = Grounded ? 0 : Length;
			const int64_t Effort = (int64_t)Penalty + Length * EFFORT_SCALE;
			if(Penalty < 0 || m_Risk >= INF - Risk || m_Water >= INF - Water || m_Effort >= EFFORT_INF - Effort ||
				m_Length >= INF - Length || m_Unsupported >= INF - Unsupported)
				return {};
			return {m_Risk + Risk, m_Water + Water, m_Effort + Effort, m_Length + Length, m_Unsupported + Unsupported};
		}
	};

	struct STerrainSource
	{
		bool m_Death;
		bool m_Water;
		bool m_Wall;
	};

	// 先沿列求最近的垂直距离，再沿行求抛物线下包络。仅保留影响半径内的精确欧氏距离。
	class CTerrainBuilder
	{
		static constexpr int DEATH_RADIUS = 20;
		static constexpr int WATER_RADIUS = 10;
		static constexpr int WALL_RADIUS = 5;
		static constexpr int DEATH_PEAK = 1000;
		static constexpr int WATER_PEAK = 100;
		static constexpr int WALL_PEAK = 10;
		static constexpr int WATER_CENTER = 500;
		static constexpr int MAX_RADIUS = std::max({DEATH_RADIUS, WATER_RADIUS, WALL_RADIUS});
		static constexpr int BLOCK_SIZE = 256;
		static_assert(MAX_RADIUS < std::numeric_limits<uint8_t>::max());

		struct SVertical
		{
			uint8_t m_Death;
			uint8_t m_Water;
			uint8_t m_Wall;
		};
		std::vector<SVertical> m_vVertical;
		int m_ReverseCount = 0;
		int m_Written = 0;

		template<int Radius, int Peak, int Center = 0>
		static const auto &PenaltyTable()
		{
			static const auto s_aPenalties = [] {
				std::array<int, Radius * Radius + 1> aResult{};
				aResult[0] = Center * EFFORT_SCALE;
				for(int D2 = 1; D2 <= Radius * Radius; ++D2)
				{
					const double Slope = 1.0 - (std::sqrt((double)D2) - 1.0) / Radius;
					aResult[D2] = (int)std::lround(Peak * EFFORT_SCALE * Slope * Slope * Slope);
				}
				return aResult;
			}();
			return s_aPenalties;
		}

		template<int Radius, uint8_t SVertical::*pDistance, size_t N>
		void ApplyRow(int Index, int Width, int Count, const std::array<int, N> &aTable, int *pPenalties) const
		{
			// 分块两端各读一个半径，既不漏掉跨块的源，也让平方和交点运算与地图尺寸无关。
			struct SSite
			{
				int m_X;
				int m_Y2;
				int m_Begin;
			};
			SSite aSites[BLOCK_SIZE + 2 * Radius];
			int Sites = 0;
			const int X = Index % Width;
			const int Left = -std::min(X, Radius);
			const int Right = std::min(Width - X, Count + Radius);
			const SVertical *pCenter = m_vVertical.data() + Index;
			for(int I = Left; I < Right; ++I)
			{
				const int Dy = pCenter[I].*pDistance;
				if(Dy > Radius)
					continue;
				const int Y2 = Dy * Dy;
				int Begin = 0;
				while(Sites > 0)
				{
					const SSite &Last = aSites[Sites - 1];
					// 新抛物线首次不高于上一条的整数横坐标，向上取整并裁到当前块。
					const int Delta = I * I + Y2 - Last.m_X * Last.m_X - Last.m_Y2;
					const int Denominator = 2 * (I - Last.m_X);
					Begin = Delta > 0 ? (Delta - 1) / Denominator + 1 : 0;
					if(Begin > Last.m_Begin)
						break;
					--Sites;
				}
				if(Begin < Count)
					aSites[Sites++] = {I, Y2, Begin};
			}
			for(int I = 0; I < Sites; ++I)
			{
				const auto &Site = aSites[I];
				const int End = I + 1 < Sites ? aSites[I + 1].m_Begin : Count;
				for(int J = Site.m_Begin; J < End; ++J)
				{
					const int Dx = J - Site.m_X;
					const int D2 = Site.m_Y2 + Dx * Dx;
					if(D2 <= Radius * Radius)
						pPenalties[J] = std::max(pPenalties[J], aTable[(size_t)D2]);
				}
			}
		}

	public:
		template<typename FRead, typename FWrite>
		bool Step(int Width, int Size, int Budget, FRead Read, FWrite Write)
		{
			if(Size < 0 || (Size > 0 && (Width <= 0 || Size % Width != 0)))
				return false;
			if(m_Written == Size)
				return true;
			if(Budget <= 0)
				return false;
			if(m_vVertical.empty())
				m_vVertical.reserve((size_t)Size);
			constexpr uint8_t Far = MAX_RADIUS + 1;
			while(Budget > 0 && (int)m_vVertical.size() < Size)
			{
				const int Index = (int)m_vVertical.size();
				const auto Source = Read(Index);
				const auto Above = Index >= Width ? m_vVertical[(size_t)(Index - Width)] : SVertical{Far, Far, Far};
				const auto Distance = [](bool Here, int Previous) -> uint8_t {
					return Here ? 0 : (uint8_t)std::min(Previous + 1, MAX_RADIUS + 1);
				};
				m_vVertical.push_back({Distance(Source.m_Death, Above.m_Death), Distance(Source.m_Water, Above.m_Water), Distance(Source.m_Wall, Above.m_Wall)});
				--Budget;
			}
			// 墙只接受来自同一行和上方的贡献，反向扫描不传播下方地面。
			while(Budget > 0 && m_ReverseCount < Size - Width)
			{
				const int Index = Size - Width - 1 - m_ReverseCount++;
				auto &Here = m_vVertical[(size_t)Index];
				const auto &Below = m_vVertical[static_cast<size_t>(Index) + static_cast<size_t>(Width)];
				Here.m_Death = (uint8_t)std::min<int>(Here.m_Death, Below.m_Death + 1);
				Here.m_Water = (uint8_t)std::min<int>(Here.m_Water, Below.m_Water + 1);
				--Budget;
			}
			while(Budget > 0 && m_Written < Size)
			{
				const int Count = std::min({BLOCK_SIZE, Width - m_Written % Width, Budget});
				int aPenalties[BLOCK_SIZE];
				std::fill_n(aPenalties, Count, 0);
				ApplyRow<DEATH_RADIUS, &SVertical::m_Death>(m_Written, Width, Count, PenaltyTable<DEATH_RADIUS, DEATH_PEAK>(), aPenalties);
				ApplyRow<WATER_RADIUS, &SVertical::m_Water>(m_Written, Width, Count, PenaltyTable<WATER_RADIUS, WATER_PEAK, WATER_CENTER>(), aPenalties);
				ApplyRow<WALL_RADIUS, &SVertical::m_Wall>(m_Written, Width, Count, PenaltyTable<WALL_RADIUS, WALL_PEAK>(), aPenalties);
				for(int I = 0; I < Count; ++I)
					Write(m_Written + I, aPenalties[I]);
				m_Written += Count;
				Budget -= Count;
			}
			if(m_Written != Size)
				return false;
			std::vector<SVertical>().swap(m_vVertical);
			return true;
		}
	};

	inline bool IsSolidGround(int Game, int Front)
	{
		return Game == TILE_SOLID || Game == TILE_NOHOOK || Front == TILE_SOLID || Front == TILE_NOHOOK;
	}

	inline bool IsWaterTile(int Type)
	{
		return Type == TILE_FREEZE || Type == TILE_DFREEZE || Type == TILE_LFREEZE;
	}

	inline bool IsSupportedGround(bool Water, bool SolidBelow, int Restrictions)
	{
		return !Water && (SolidBelow || (Restrictions & CANTMOVE_DOWN) != 0);
	}

	template<typename F>
	bool NearDeathTile(int Index, int Width, int Size, F IsDeath)
	{
		if(Width <= 0 || Index < 0 || Index >= Size)
			return false;
		const int X = Index % Width;
		const int Y = Index / Width;
		for(int Ny = std::max(Y - 1, 0); Ny <= std::min(Y + 1, Size / Width - 1); ++Ny)
		{
			for(int Nx = std::max(X - 1, 0); Nx <= std::min(X + 1, Width - 1); ++Nx)
			{
				const int Neighbor = Ny * Width + Nx;
				if(Neighbor != Index && IsDeath(Neighbor))
					return true;
			}
		}
		return false;
	}

	struct STile
	{
		int m_TeleType = 0;
		int m_TeleNumber = 0;
		int m_Penalty = 0;
		// 移动限制只有四个方向，计时 CP 还需表示未设置的 -1。压紧静态格子，抵消标签的增长。
		static_assert(NUM_TIME_CHECKPOINTS <= std::numeric_limits<int8_t>::max());
		uint8_t m_Restrictions = 0;
		int8_t m_TimeCheckpoint = -1;
		bool m_Solid : 1 = false;
		bool m_Death : 1 = false;
		bool m_Water : 1 = false;
		bool m_NearDeath : 1 = false;
		bool m_Grounded : 1 = false;
		bool m_Start : 1 = false;
		bool m_Finish : 1 = false;
		bool m_Spawn : 1 = false;

		bool Blocked() const { return m_Solid || m_Death; }
	};

	inline STile MakeTile(int Game, int Front = TILE_AIR, int TeleType = 0, int TeleNumber = 0, int Restrictions = 0)
	{
		STile Tile;
		Tile.m_Restrictions = (uint8_t)Restrictions;
		Tile.m_TeleType = TeleType;
		Tile.m_TeleNumber = TeleNumber;
		Tile.m_Start = Game == TILE_START || Front == TILE_START;
		Tile.m_Finish = Game == TILE_FINISH || Front == TILE_FINISH;
		Tile.m_Spawn = Game == ENTITY_OFFSET + ENTITY_SPAWN;
		Tile.m_Solid = IsSolidGround(Game, Front);
		Tile.m_Death = Game == TILE_DEATH || Front == TILE_DEATH;
		for(const int Type : {Game, Front})
		{
			if(IsWaterTile(Type))
				Tile.m_Water = true;
			if(Type >= TILE_TIME_CHECKPOINT_FIRST && Type <= TILE_TIME_CHECKPOINT_LAST)
				Tile.m_TimeCheckpoint = (int8_t)(Type - TILE_TIME_CHECKPOINT_FIRST);
		}
		return Tile;
	}

	class CMap
	{
		friend class CField;
		std::vector<STile> m_vTiles;
		int m_Size = 0;
		std::vector<int> m_vStarts;
		std::vector<int> m_vFinishes;
		std::vector<int> m_vSpawns;
		std::array<std::vector<int>, NUM_TIME_CHECKPOINTS> m_avTimeCheckpoints;
		std::array<std::vector<int>, 256> m_avTeleInputs;
		std::array<std::vector<int>, 256> m_avTeleOutputs;
		std::array<std::vector<int>, 256> m_avCheckOutputs;
		std::vector<int> m_vCheckInputs;
		int m_Width = 0;
		CTerrainBuilder m_TerrainBuilder;
		int m_ScanCursor = 0;
		int m_CheckpointCount = 0;
		bool m_Finalized = false;

	public:
		CMap() = default;
		CMap(int Width, int Height)
		{
			const int64_t Size = (int64_t)Width * Height;
			if(Width > 0 && Height > 0 && Size <= INF)
			{
				m_Width = Width;
				// 预留地址，随扫描分批构造格子，避免进图首帧写完整张地图。
				m_Size = (int)Size;
				m_vTiles.reserve((size_t)Size);
			}
		}

		int Size() const { return m_Size; }
		const STile &Tile(int Index) const
		{
			static constexpr STile Empty{};
			return (size_t)Index < m_vTiles.size() ? m_vTiles[(size_t)Index] : Empty;
		}
		void SetTile(int Index, const STile &Tile)
		{
			if(Index < 0 || Index >= Size() || m_ScanCursor != 0 || m_Finalized)
				return;
			if((size_t)Index == m_vTiles.size())
				m_vTiles.push_back(Tile);
			else
			{
				if((size_t)Index > m_vTiles.size())
					m_vTiles.resize((size_t)Index + 1);
				m_vTiles[(size_t)Index] = Tile;
			}
		}
		bool TileIndexing() const { return m_ScanCursor < Size(); }
		bool Finalized() const { return m_Finalized; }
		bool Ready() const { return m_Finalized && !m_vStarts.empty() && !m_vFinishes.empty(); }
		int CheckpointCount() const { return m_CheckpointCount; }

		void FinalizeStep(int Budget)
		{
			if(m_Finalized)
				return;
			for(; Budget > 0 && m_ScanCursor < Size(); --Budget, ++m_ScanCursor)
			{
				const int Index = m_ScanCursor;
				if((size_t)Index == m_vTiles.size())
					m_vTiles.emplace_back();
				STile &Cell = m_vTiles[(size_t)Index];
				if(Cell.Blocked())
					continue;
				Cell.m_NearDeath = NearDeathTile(Index, m_Width, Size(), [&](int Neighbor) { return Tile(Neighbor).m_Death; });
				const bool SolidBelow = Index < Size() - m_Width && Tile(Index + m_Width).m_Solid;
				Cell.m_Grounded = IsSupportedGround(Cell.m_Water, SolidBelow, Cell.m_Restrictions);
				std::vector<int> *pTeleportIndices = nullptr;
				const int Number = Cell.m_TeleNumber;
				if(Cell.m_TeleType == TILE_TELECHECKIN || Cell.m_TeleType == TILE_TELECHECKINEVIL)
					pTeleportIndices = &m_vCheckInputs;
				else if(Number > 0 && Number < 256)
				{
					if(Cell.m_TeleType == TILE_TELEIN || Cell.m_TeleType == TILE_TELEINEVIL)
						pTeleportIndices = &m_avTeleInputs[(size_t)Number];
					else if(Cell.m_TeleType == TILE_TELEOUT)
						pTeleportIndices = &m_avTeleOutputs[(size_t)Number];
					else if(Cell.m_TeleType == TILE_TELECHECKOUT)
						pTeleportIndices = &m_avCheckOutputs[(size_t)Number];
				}
				const std::array apIndices{
					Cell.m_Start ? &m_vStarts : nullptr,
					Cell.m_Finish ? &m_vFinishes : nullptr,
					Cell.m_Spawn ? &m_vSpawns : nullptr,
					Cell.m_TimeCheckpoint >= 0 && Cell.m_TimeCheckpoint < NUM_TIME_CHECKPOINTS ? &m_avTimeCheckpoints[static_cast<uint8_t>(Cell.m_TimeCheckpoint)] : nullptr,
					pTeleportIndices};
				size_t Appended = 0;
				try
				{
					while(Appended < apIndices.size())
					{
						if(apIndices[Appended])
							apIndices[Appended]->push_back(Index);
						++Appended;
					}
				}
				catch(...)
				{
					// 回退本格已登记的索引，保留扫描位置供下一次重试。
					while(Appended > 0)
					{
						if(auto *pIndices = apIndices[--Appended])
							pIndices->pop_back();
					}
					return;
				}
			}
			if(m_ScanCursor != Size())
				return;
			const auto Read = [&](int Index) {
				const auto &Cell = m_vTiles[(size_t)Index];
				return STerrainSource{Cell.m_Death, Cell.m_Water, Cell.m_Solid};
			};
			const auto Write = [&](int Index, int Penalty) {
				m_vTiles[(size_t)Index].m_Penalty = Penalty;
			};
			if(!m_TerrainBuilder.Step(m_Width, Size(), Budget, Read, Write))
				return;
			m_Finalized = true;
			bool Gap = false;
			for(const auto &vCheckpoint : m_avTimeCheckpoints)
			{
				if(vCheckpoint.empty())
					Gap = true;
				else if(Gap)
				{
					m_CheckpointCount = 0;
					break;
				}
				else
					++m_CheckpointCount;
			}
		}

		void Finalize()
		{
			while(!Finalized())
			{
				const int PreviousCursor = m_ScanCursor;
				FinalizeStep(4096);
				if(m_ScanCursor == PreviousCursor && m_ScanCursor < Size())
					return;
			}
		}

		const std::vector<int> &Sources(int Stage) const
		{
			return Stage <= 0 ? m_vStarts : m_avTimeCheckpoints[(size_t)Stage - 1];
		}

		const std::vector<int> &Targets(int Stage) const
		{
			return Stage < 0 || Stage == m_CheckpointCount ? m_vFinishes : m_avTimeCheckpoints[(size_t)Stage];
		}
	};

	class CField
	{
		struct SLabel
		{
			SRouteCost m_Cost;
			int m_Next = -1;
			bool m_Settled = false;
		};
		using TNode = std::pair<SRouteCost, int>;
		// 只为寻路实际到达的区域分配标签。切换计时段或回传点时，按页复用内存。
		static constexpr size_t LABELS_PER_PAGE = 512;
		using TLabels = std::array<SLabel, LABELS_PER_PAGE>;
		struct SPage
		{
			std::unique_ptr<TLabels> m_pLabels;
			uint64_t m_Revision = 0;
		};
		std::vector<SPage> m_vPages;
		int m_Size = 0;
		std::priority_queue<TNode, std::vector<TNode>, std::greater<TNode>> m_Queue;
		std::array<const std::vector<int> *, 2> m_apPending = {};
		int m_PendingSlot = 0;
		int m_PendingCursor = 0;
		int m_PendingTarget = -1;
		int m_TeleCheckpoint = -1;
		int m_CheckOutputNumber = 0;
		int m_Stage = -2;
		uint64_t m_Revision = 0;

		SLabel &WriteLabel(int Index)
		{
			auto &Page = m_vPages[(size_t)Index / LABELS_PER_PAGE];
			if(!Page.m_pLabels)
				Page.m_pLabels = std::make_unique<TLabels>();
			else if(Page.m_Revision != m_Revision)
				Page.m_pLabels->fill({});
			Page.m_Revision = m_Revision;
			return (*Page.m_pLabels)[(size_t)Index % LABELS_PER_PAGE];
		}

		const SLabel *SettledLabel(int Index) const
		{
			if(Index < 0 || Index >= m_Size)
				return nullptr;
			const auto &Page = m_vPages[(size_t)Index / LABELS_PER_PAGE];
			if(!Page.m_pLabels || Page.m_Revision != m_Revision)
				return nullptr;
			const auto &Label = (*Page.m_pLabels)[(size_t)Index % LABELS_PER_PAGE];
			return Label.m_Settled ? &Label : nullptr;
		}

		bool Allowed(const CMap &Map, int Index) const
		{
			const STile &Cell = Map.Tile(Index);
			if(Cell.Blocked())
				return false;
			if(m_Stage < 0)
				return true;
			if(Cell.m_Finish && m_Stage != Map.CheckpointCount())
				return false;
			return Cell.m_TimeCheckpoint < 0 || Cell.m_TimeCheckpoint == m_Stage || Cell.m_TimeCheckpoint == m_Stage - 1;
		}

		void Relax(int Index, int Target, const SRouteCost &NewCost)
		{
			auto &Label = WriteLabel(Index);
			if(!(NewCost < Label.m_Cost))
				return;
			Label.m_Cost = NewCost;
			Label.m_Next = Target;
			m_Queue.emplace(NewCost, Index);
		}

		bool ForcesTeleport(const CMap &Map, const STile &Cell) const
		{
			if(Cell.m_TeleType == TILE_TELECHECKIN || Cell.m_TeleType == TILE_TELECHECKINEVIL)
				return true;
			return (Cell.m_TeleType == TILE_TELEIN || Cell.m_TeleType == TILE_TELEINEVIL) &&
			       Cell.m_TeleNumber > 0 && Cell.m_TeleNumber < 256 &&
			       !Map.m_avTeleOutputs[(size_t)Cell.m_TeleNumber].empty();
		}

	public:
		void Discard()
		{
			const uint64_t Revision = m_Revision + 1;
			*this = CField();
			m_Revision = Revision;
		}

		uint64_t Revision() const { return m_Revision; }
		bool Matches(int TeleCheckpoint, int Stage) const { return m_TeleCheckpoint == TeleCheckpoint && m_Stage == Stage; }
		bool Complete() const { return m_Queue.empty() && m_apPending[0] == nullptr && m_apPending[1] == nullptr; }
		bool Settled(int Index) const { return SettledLabel(Index) != nullptr; }
		int Length(int Index) const
		{
			const auto *pLabel = SettledLabel(Index);
			return pLabel ? pLabel->m_Cost.m_Length : -1;
		}
		SRouteCost Cost(int Index) const
		{
			const auto *pLabel = SettledLabel(Index);
			return pLabel ? pLabel->m_Cost : SRouteCost{};
		}
		int Next(int Index) const
		{
			const auto *pLabel = SettledLabel(Index);
			return pLabel ? pLabel->m_Next : -1;
		}

		void Start(const CMap &Map, int TeleCheckpoint, int Stage = -1)
		{
			++m_Revision;
			m_vPages.resize(((size_t)Map.Size() + LABELS_PER_PAGE - 1) / LABELS_PER_PAGE);
			m_Size = Map.Size();
			m_Queue = {};
			m_apPending = {};
			m_PendingSlot = 0;
			m_PendingCursor = 0;
			m_PendingTarget = -1;
			m_TeleCheckpoint = TeleCheckpoint;
			m_Stage = Stage;
			// 与角色回传一致：向下找最近的 CTO，没有 CTO 时使用出生点。
			m_CheckOutputNumber = std::clamp(TeleCheckpoint, 0, 255);
			while(m_CheckOutputNumber > 0 && Map.m_avCheckOutputs[(size_t)m_CheckOutputNumber].empty())
				--m_CheckOutputNumber;
			for(const int Index : Map.Targets(Stage))
			{
				if(!Allowed(Map, Index))
					continue;
				auto &Label = WriteLabel(Index);
				Label.m_Cost = SRouteCost::Zero();
				m_Queue.emplace(Label.m_Cost, Index);
			}
		}

		void Step(const CMap &Map, int Budget)
		{
			while(Budget > 0)
			{
				if(m_PendingSlot < 2 && m_apPending[(size_t)m_PendingSlot])
				{
					const auto &vInputs = *m_apPending[(size_t)m_PendingSlot];
					const auto &Exit = Map.Tile(m_PendingTarget);
					const auto ExitCost = Cost(m_PendingTarget).AddTile(Exit.m_Water, Exit.m_NearDeath, Exit.m_Penalty, Exit.m_Grounded, true);
					while(Budget > 0 && m_PendingCursor < (int)vInputs.size())
					{
						--Budget;
						const int Index = vInputs[(size_t)m_PendingCursor++];
						if(Allowed(Map, Index))
							Relax(Index, m_PendingTarget, ExitCost);
					}
					if(m_PendingCursor < (int)vInputs.size())
						return;
					m_apPending[(size_t)m_PendingSlot++] = nullptr;
					m_PendingCursor = 0;
					continue;
				}
				if(m_PendingSlot == 0 && m_apPending[1])
				{
					m_PendingSlot = 1;
					continue;
				}
				if(m_Queue.empty())
					return;
				--Budget;
				const auto [Cost, Index] = m_Queue.top();
				m_Queue.pop();
				auto &Label = WriteLabel(Index);
				if(Label.m_Settled || Cost != Label.m_Cost)
					continue;
				Label.m_Settled = true;
				const STile &Cell = Map.Tile(Index);
				const SRouteCost EnterCost = Cost.AddTile(Cell.m_Water, Cell.m_NearDeath, Cell.m_Penalty, Cell.m_Grounded);
				const int X = Index % Map.m_Width;
				const int aPred[4] = {X > 0 ? Index - 1 : -1, X + 1 < Map.m_Width ? Index + 1 : -1, Index - Map.m_Width, Index < Map.Size() - Map.m_Width ? Index + Map.m_Width : -1};
				const int aDirection[4] = {CANTMOVE_RIGHT, CANTMOVE_LEFT, CANTMOVE_DOWN, CANTMOVE_UP};
				for(int Direction = 0; Direction < 4; ++Direction)
				{
					const int Pred = aPred[Direction];
					if(Pred < 0 || Pred >= Map.Size() || !Allowed(Map, Pred))
						continue;
					const STile &From = Map.Tile(Pred);
					if((From.m_Restrictions & aDirection[Direction]) == 0 && !ForcesTeleport(Map, From))
						Relax(Pred, Index, EnterCost);
				}

				m_apPending = {};
				m_PendingSlot = 0;
				m_PendingCursor = 0;
				m_PendingTarget = Index;
				if(Cell.m_TeleType == TILE_TELEOUT && Cell.m_TeleNumber > 0 && Cell.m_TeleNumber < 256)
					m_apPending[0] = &Map.m_avTeleInputs[(size_t)Cell.m_TeleNumber];
				if((m_CheckOutputNumber > 0 && Cell.m_TeleType == TILE_TELECHECKOUT && Cell.m_TeleNumber == m_CheckOutputNumber) ||
					(m_CheckOutputNumber == 0 && Cell.m_Spawn))
					m_apPending[1] = &Map.m_vCheckInputs;
			}
		}

		int Source(const std::vector<int> &vSources, int ObservedSource) const
		{
			if(ObservedSource >= 0)
				return Settled(ObservedSource) ? ObservedSource : -1;
			int Best = -1;
			for(const int Index : vSources)
			{
				if(Settled(Index) && (Best < 0 || Cost(Index) < Cost(Best)))
					Best = Index;
			}
			return Best;
		}

		bool BuildRoute(int Index, std::vector<int> &vRoute) const
		{
			vRoute.clear();
			for(int Step = 0; Step < m_Size && Settled(Index); ++Step)
			{
				vRoute.push_back(Index);
				Index = Next(Index);
				if(Index < 0)
					return true;
			}
			return false;
		}
	};

	struct SEstimate
	{
		bool m_Valid = false;
		float m_Progress = 0.0f;
	};

	inline int ResolveClientId(int LocalClientId, bool Spectating, int SpectatorId)
	{
		return Spectating && SpectatorId >= 0 && SpectatorId < MAX_CLIENTS ? SpectatorId : LocalClientId;
	}

	inline std::optional<vec2> ResolvePosition(std::optional<vec2> Character, std::optional<vec2> SpecCharacter, std::optional<vec2> Spectator)
	{
		if(Character)
			return Character;
		return SpecCharacter ? SpecCharacter : Spectator;
	}

	inline SEstimate EstimateDistance(int RemainingDistance, int StartDistance)
	{
		if(RemainingDistance < 0 || RemainingDistance == INF || StartDistance <= 0 || StartDistance == INF)
			return {};
		return {true, std::clamp(1.0f - (float)RemainingDistance / StartDistance, 0.0f, 1.0f)};
	}

	class CPlayer
	{
		CField m_Global;
		CField m_Segment;
		SEstimate m_Estimate;
		int m_Stage = -1;
		int m_StartIndex = -1;
		int m_SourceIndex = -1;
		int m_CurrentIndex = -1;
		int8_t m_PreviousTimeCheckpoint = -1;
		int m_TeleCheckpoint = -1;
		bool m_OnStart = false;
		bool m_OnFinish = false;
		bool m_PendingDirection = false;
		bool m_SegmentsRejected = false;
		bool m_UseSegmentForRoute = false;

		void DiscardFields()
		{
			// 路线缓存使用修订号。丢弃半成品后仍保留观测到的起点与检查点。
			m_Global.Discard();
			m_Segment.Discard();
			m_Estimate = {};
			m_CurrentIndex = -1;
			m_UseSegmentForRoute = false;
		}

	public:
		void Reset() { *this = CPlayer(); }
		const SEstimate &Estimate() const { return m_Estimate; }

		void Observe(const STile &Tile, int Index)
		{
			if(Tile.m_Start)
			{
				if(!m_OnStart)
					m_SegmentsRejected = false;
				m_Stage = 0;
				m_StartIndex = Index;
				m_SourceIndex = Index;
				m_PendingDirection = false;
			}
			else if(Tile.m_TimeCheckpoint >= 0 && Tile.m_TimeCheckpoint != m_PreviousTimeCheckpoint)
			{
				m_Stage = Tile.m_TimeCheckpoint + 1;
				m_SourceIndex = Index;
				m_PendingDirection = true;
			}
			m_PreviousTimeCheckpoint = Tile.m_TimeCheckpoint;
			m_OnStart = Tile.m_Start;
			m_OnFinish = Tile.m_Finish;
		}

		void Update(const CMap &Map, int Index, int TeleCheckpoint, int Budget, bool UseTimeCheckpoints = true)
		try
		{
			m_CurrentIndex = Index;
			if(!Map.Ready() || Index < 0 || Index >= Map.Size())
			{
				m_Estimate = {};
				return;
			}
			TeleCheckpoint = std::clamp(TeleCheckpoint, 0, 255);
			if(m_TeleCheckpoint != TeleCheckpoint)
			{
				m_TeleCheckpoint = TeleCheckpoint;
				m_Estimate = {};
			}
			if(!m_Global.Matches(TeleCheckpoint, -1))
				m_Global.Start(Map, TeleCheckpoint);
			const bool UseSegments = UseTimeCheckpoints && !m_SegmentsRejected && Map.CheckpointCount() > 0 && m_Stage >= 0 && m_Stage <= Map.CheckpointCount();
			const int GlobalBudget = UseSegments ? Budget / 2 : Budget;
			m_Global.Step(Map, GlobalBudget);
			m_UseSegmentForRoute = false;
			if(UseSegments)
			{
				if(!m_Segment.Matches(TeleCheckpoint, m_Stage))
					m_Segment.Start(Map, TeleCheckpoint, m_Stage);
				m_Segment.Step(Map, Budget - GlobalBudget);
				const int Source = m_Segment.Source(Map.Sources(m_Stage), m_SourceIndex);
				const int SourceLength = m_Segment.Length(Source);
				const int CurrentLength = m_Segment.Length(Index);
				if(m_Segment.Complete() && SourceLength <= 0)
					m_SegmentsRejected = true;
				else if(SourceLength > 0 && CurrentLength >= 0)
				{
					if(m_PendingDirection && Map.Tile(Index).m_TimeCheckpoint < 0)
					{
						m_PendingDirection = false;
						if(m_Stage > 0 && m_Segment.Cost(Source) < m_Segment.Cost(Index))
						{
							// 刚穿回计时 CP 的前一侧：切回上一段，避免把历史最高 CP 当进度。
							m_Estimate = {true, (float)m_Stage / (Map.CheckpointCount() + 1)};
							--m_Stage;
							m_SourceIndex = -1;
							return;
						}
					}
					const float Fraction = 1.0f - (float)CurrentLength / SourceLength;
					m_Estimate = {true, std::clamp((m_Stage + Fraction) / (Map.CheckpointCount() + 1), 0.0f, 1.0f)};
					m_UseSegmentForRoute = true;
					return;
				}
			}
			if(m_OnStart || m_OnFinish)
			{
				m_Estimate = {true, m_OnFinish ? 1.0f : 0.0f};
				return;
			}
			const int Source = m_Global.Source(Map.Sources(-1), m_StartIndex);
			const int SourceLength = m_Global.Length(Source);
			const int CurrentLength = m_Global.Length(Index);
			if(SourceLength > 0 && CurrentLength >= 0)
				m_Estimate = {true, std::clamp(1.0f - (float)CurrentLength / SourceLength, 0.0f, 1.0f)};
			else
				m_Estimate = {};
		}
		catch(const std::bad_alloc &)
		{
			DiscardFields();
		}
		catch(const std::length_error &)
		{
			DiscardFields();
		}

		int RouteIndex() const { return m_CurrentIndex; }
		bool UsesSegmentRoute() const { return m_UseSegmentForRoute; }
		uint64_t RouteRevision() const
		{
			// 起点结算后，通往终点的各个后继已固定。扩展其他区域时可继续使用同一路线。
			const auto &Field = m_UseSegmentForRoute ? m_Segment : m_Global;
			return (Field.Revision() << 1) | static_cast<uint64_t>(Field.Settled(m_CurrentIndex));
		}

		bool BuildRoute(std::vector<int> &vRoute) const
		try
		{
			return (m_UseSegmentForRoute ? m_Segment : m_Global).BuildRoute(m_CurrentIndex, vRoute);
		}
		catch(const std::bad_alloc &)
		{
			vRoute.clear();
			// 资源失败交给路线缓存处理，不能发布成同一键下的无路线结果。
			throw;
		}
		catch(const std::length_error &)
		{
			vRoute.clear();
			throw std::bad_alloc();
		}
	};
}

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_PROGRESS_H
