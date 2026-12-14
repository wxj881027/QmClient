#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_PROGRESS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_MAP_PROGRESS_H

#include <engine/shared/protocol.h>

#include <game/collision.h>
#include <game/mapitems.h>

#include <algorithm>
#include <array>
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

	struct SRouteCost
	{
		int m_Risk = INF;
		int m_Water = INF;
		int m_Length = INF;
		int m_Unsupported = 0;

		auto Key() const { return std::tie(m_Risk, m_Water, m_Length, m_Unsupported); }
		bool operator<(const SRouteCost &Other) const { return Key() < Other.Key(); }
		bool operator==(const SRouteCost &Other) const { return Key() == Other.Key(); }
		bool operator!=(const SRouteCost &Other) const { return !(*this == Other); }

		SRouteCost AddTile(bool Water, bool NearDeath, int Length = 1, bool Grounded = false) const
		{
			const int Risk = Water || NearDeath;
			const int Unsupported = Grounded ? 0 : Length;
			if(m_Risk >= INF - Risk || m_Water >= INF - Water || m_Length >= INF - Length || m_Unsupported >= INF - Unsupported)
				return {};
			return {m_Risk + Risk, m_Water + Water, m_Length + Length, m_Unsupported + Unsupported};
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
		int m_Restrictions = 0;
		int m_TimeCheckpoint = -1;
		int m_TeleType = 0;
		int m_TeleNumber = 0;
		bool m_Solid = false;
		bool m_Death = false;
		bool m_Water = false;
		bool m_NearDeath = false;
		bool m_Grounded = false;
		bool m_Start = false;
		bool m_Finish = false;
		bool m_Spawn = false;

		bool Blocked() const { return m_Solid || m_Death; }
	};

	inline STile MakeTile(int Game, int Front = TILE_AIR, int TeleType = 0, int TeleNumber = 0, int Restrictions = 0)
	{
		STile Tile;
		Tile.m_Restrictions = Restrictions;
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
				Tile.m_TimeCheckpoint = Type - TILE_TIME_CHECKPOINT_FIRST;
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
			if((size_t)Index == m_vTiles.size())
				m_vTiles.push_back(Tile);
			else
			{
				if((size_t)Index > m_vTiles.size())
					m_vTiles.resize((size_t)Index + 1);
				m_vTiles[(size_t)Index] = Tile;
			}
		}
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
					Cell.m_TimeCheckpoint >= 0 ? &m_avTimeCheckpoints[(size_t)Cell.m_TimeCheckpoint] : nullptr,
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
				if(m_ScanCursor == PreviousCursor)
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
				Label.m_Cost = {0, 0, 0};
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
					const auto ExitCost = Cost(m_PendingTarget).AddTile(Exit.m_Water, Exit.m_NearDeath, 0);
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
				const SRouteCost EnterCost = Cost.AddTile(Cell.m_Water, Cell.m_NearDeath, 1, Cell.m_Grounded);
				const int X = Index % Map.m_Width;
				const int aPred[4] = {X > 0 ? Index - 1 : -1, X + 1 < Map.m_Width ? Index + 1 : -1, Index - Map.m_Width, Index + Map.m_Width};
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
		int m_PreviousTimeCheckpoint = -1;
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
