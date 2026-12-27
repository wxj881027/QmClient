#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_REPLAY_SEEK_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_RANK_REPLAY_SEEK_H

#include "ghost_manual.h"

#include <base/vmath.h>

#include <game/mapitems.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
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

	template<typename TCollision>
	int CheckpointAt(const TCollision &Collision, int X, int Y, int Previous)
	{
		if(X < 0 || Y < 0 || X / 32 >= Collision.GetWidth() || Y / 32 >= Collision.GetHeight() || !Collision.GameLayer())
			return Previous;
		const int Index = Y / 32 * Collision.GetWidth() + X / 32;
		const int Checkpoint = std::max(Collision.IsTimeCheckpoint(Index), Collision.IsFrontTimeCheckpoint(Index));
		if(Checkpoint >= 0)
			return Checkpoint;
		if(Collision.GetTileIndex(Index) == TILE_START || Collision.GetFrontTileIndex(Index) == TILE_START)
			return -1;
		return Previous;
	}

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
			Consider(Member, Tick, SameName, Wanted, Checkpoint, Steps, dot(Delta, Delta));
		}

		bool Consider(int Member, int Tick, bool SameName, int Wanted, int Checkpoint, int Steps, float DistanceSq)
		{
			if(Steps < 0)
				return false;
			const auto Score = std::make_tuple(!SameName, Wanted >= 0 && Wanted != Checkpoint, Steps, DistanceSq);
			if(m_Tick < 0 || Score < m_Score)
			{
				m_Score = Score;
				m_Member = Member;
				m_Tick = Tick;
				return true;
			}
			return false;
		}
	};

	struct SSeekStats
	{
		int64_t m_Blocks = 0;
		int64_t m_Expanded = 0;
		int64_t m_Frames = 0;
		int64_t m_Visits = 0;
		int m_Alternatives = 0;
		int m_Descriptions = 0;
		int m_SeekChecks = 0;
		int m_NeighborReads = 0;
	};

	namespace seek
	{
		constexpr int CAPACITY = 16;
		static_assert(CAPACITY > 4);
		constexpr int MAX_EDGES = 48;
		constexpr int MAX_TICKS = 50;
		constexpr int MAX_GAP = 10;
		constexpr double MAX_JUMP = 96;
		constexpr double MAX_SPEED = 64;
		constexpr double MIN_CHORD = 8;
		constexpr std::array<double, 3> LENGTHS = {16, 64, 128};
		constexpr float MAX_DISTANCE = 32;
		constexpr float EXTRA_DISTANCE = 16;
		constexpr float RADIUS = MAX_DISTANCE + EXTRA_DISTANCE;
		constexpr float LEAVE = 16;
		constexpr float RETURN = 8;
		constexpr double DIRECTION_WEIGHT = 0.55;
		constexpr double SHAPE_WEIGHT = 0.35;
		constexpr double PROGRESS_WEIGHT = 0.10;
		constexpr double STATIONARY_WEIGHT = 0.05;
		constexpr double DISTANCE_COST = 0.30;
		constexpr double STEP_COST = 0.04;
		constexpr double MAX_DIRECTION_LOSS = 0.25;
		constexpr double MIN_GAIN = 0.005;

		template<typename TFrame>
		bool Continuous(const TFrame &Earlier, const TFrame &Later)
		{
			const int64_t Dt = static_cast<int64_t>(Later.m_Tick) - Earlier.m_Tick;
			if(Dt <= 0 || Dt > MAX_GAP)
				return false;
			const double X = static_cast<double>(Later.m_X) - Earlier.m_X;
			const double Y = static_cast<double>(Later.m_Y) - Earlier.m_Y;
			const double Limit = std::min(MAX_JUMP, MAX_SPEED * Dt);
			return X * X + Y * Y <= Limit * Limit;
		}
	}

	// 切换时旧轨迹会被卸载。只保存入向、出向的归一化弦和点击时的进度。
	struct SSeekContext
	{
		bool m_Valid = false;
		bool m_Interrupted = false;
		std::optional<double> m_Progress;
		using TSide = std::array<std::optional<vec2>, seek::LENGTHS.size()>;
		std::array<TSide, 2> m_aSides{};
	};

	namespace seek
	{
		template<typename TPath>
		SSeekContext Describe(const TPath &Path, int Frame, int Tick, int Duration, SSeekStats *pStats)
		{
			SSeekContext Result;
			const auto *pCenter = Path.Get(Frame);
			Result.m_Valid = true;
			if(Duration > 0 && Tick >= 0 && Tick <= Duration && Path.Size() > 1 && !(Frame == Path.Size() - 1 && Tick < Duration))
				Result.m_Progress = static_cast<double>(Tick) / Duration;
			if(pStats)
				++pStats->m_Descriptions;

			for(int Side = 0; Side < 2; ++Side)
			{
				const int Sign = Side == 0 ? -1 : 1;
				const auto *pPrev = pCenter;
				double Arc = 0;
				size_t Scale = 0;
				int Index = Frame;
				for(int Edge = 0; Edge < MAX_EDGES && Scale < LENGTHS.size(); ++Edge)
				{
					Index += Sign;
					if(Index < 0 || Index >= Path.Size())
						break;
					const auto *pNext = Path.Get(Index);
					if(pStats)
						++pStats->m_NeighborReads;
					if(!(Sign > 0 ? Continuous(*pPrev, *pNext) : Continuous(*pNext, *pPrev)))
					{
						// 只缺最远尺度时，可靠的近段仍可结合进度。断点始终禁止纯进度替换。
						Result.m_Interrupted = true;
						if(!Result.m_aSides[Side][0] || !Result.m_aSides[Side][1])
							Result.m_Progress.reset();
						break;
					}
					if((static_cast<int64_t>(pNext->m_Tick) - pCenter->m_Tick) * Sign > MAX_TICKS)
						break;
					const double Dx = static_cast<double>(pNext->m_X) - pPrev->m_X;
					const double Dy = static_cast<double>(pNext->m_Y) - pPrev->m_Y;
					const double Segment = std::sqrt(Dx * Dx + Dy * Dy);
					while(Segment > 0 && Scale < LENGTHS.size() && Arc + Segment >= LENGTHS[Scale])
					{
						const double Fraction = (LENGTHS[Scale] - Arc) / Segment;
						const double X = (static_cast<double>(pPrev->m_X) - pCenter->m_X + Dx * Fraction) * Sign;
						const double Y = (static_cast<double>(pPrev->m_Y) - pCenter->m_Y + Dy * Fraction) * Sign;
						const double Chord = std::sqrt(X * X + Y * Y);
						if(Chord >= MIN_CHORD)
						{
							const double Divisor = Scale == 0 ? Chord : LENGTHS[Scale];
							Result.m_aSides[Side][Scale] = vec2(static_cast<float>(X / Divisor), static_cast<float>(Y / Divisor));
						}
						++Scale;
					}
					Arc += Segment;
					pPrev = pNext;
				}
			}
			return Result;
		}
	}

	// Frame 与检查点共用一次 SeekIndex。首尾钳位、跨断档或与镜头脱节时只按原空间分定位。
	template<typename TPath>
	SSeekContext CaptureSeekContext(const TPath &Path, int Frame, int StartTick, int Tick, int Duration, vec2 Position)
	{
		if(Frame < 0 || Frame >= Path.Size() || Tick < 0 || Tick > Duration)
			return {};
		const auto *pFrame = Path.Get(Frame);
		const int64_t Target = static_cast<int64_t>(StartTick) + Tick;
		if(pFrame->m_Tick < StartTick || pFrame->m_Tick > Target)
			return {};
		if(pFrame->m_Tick != Target)
		{
			if(Frame + 1 >= Path.Size() || !seek::Continuous(*pFrame, *Path.Get(Frame + 1)))
				return {};
		}
		const vec2 Delta = Position - vec2(pFrame->m_X, pFrame->m_Y);
		if(!(dot(Delta, Delta) <= seek::MAX_DISTANCE * seek::MAX_DISTANCE))
			return {};
		return seek::Describe(Path, Frame, Tick, Duration, nullptr);
	}

	namespace seek
	{
		struct SSample
		{
			int m_Frame = -1;
			int m_Tick = 0;
			int m_Steps = 0;
			float m_DistanceSq = 0;
			int m_Visit = -1;

			auto Order() const { return std::tie(m_Steps, m_DistanceSq, m_Tick, m_Frame); }
			bool Near(const SSample &Base) const
			{
				if(m_Visit == Base.m_Visit || m_Tick == Base.m_Tick || m_Steps > Base.m_Steps + 1)
					return false;
				const float Limit = std::sqrt(Base.m_DistanceSq) + EXTRA_DISTANCE;
				return m_DistanceSq <= Limit * Limit;
			}
		};

		// 按经过时间顺序保存。满时保护两端、最近点和最接近源进度的点，
		// 在其余点中移除前后邻居时间跨度最小者，避免密集折返挤掉整段历史。
		class CVisits
		{
			std::array<SSample, CAPACITY> m_aVisits;
			int m_Count = 0;
			SSample m_Valley;
			float m_Peak = -1;
			int m_Visit = -1;
			double m_TargetTick;

			void Save(const SSample &Point)
			{
				if(m_Count < CAPACITY)
				{
					m_aVisits[m_Count++] = Point;
					return;
				}
				int Nearest = 0;
				int Spatial = 0;
				for(int i = 1; i < CAPACITY; ++i)
				{
					if(m_aVisits[i].m_DistanceSq < m_aVisits[Nearest].m_DistanceSq)
						Nearest = i;
					if(m_aVisits[i].Order() < m_aVisits[Spatial].Order())
						Spatial = i;
				}
				const auto &Best = Point.Order() < m_aVisits[Spatial].Order() ? Point : m_aVisits[Spatial];
				int ClosestTime = -1;
				for(int i = 0; i < CAPACITY; ++i)
				{
					if(m_aVisits[i].Near(Best) && (ClosestTime < 0 || std::abs(m_aVisits[i].m_Tick - m_TargetTick) < std::abs(m_aVisits[ClosestTime].m_Tick - m_TargetTick)))
						ClosestTime = i;
				}
				int Remove = -1;
				int SmallestSpan = 0;
				for(int i = 1; i < CAPACITY; ++i)
				{
					if(i == Nearest || i == Spatial || i == ClosestTime)
						continue;
					const auto &Next = i + 1 < CAPACITY ? m_aVisits[i + 1] : Point;
					const int Span = Next.m_Tick - m_aVisits[i - 1].m_Tick;
					if(Remove < 0 || Span < SmallestSpan || (Span == SmallestSpan && m_aVisits[Remove].Order() < m_aVisits[i].Order()))
					{
						Remove = i;
						SmallestSpan = Span;
					}
				}
				std::move(m_aVisits.begin() + Remove + 1, m_aVisits.end(), m_aVisits.begin() + Remove);
				m_aVisits.back() = Point;
			}

		public:
			explicit CVisits(double TargetTick = -1) :
				m_TargetTick(TargetTick) {}
			const SSample *begin() const { return m_aVisits.data(); }
			const SSample *end() const { return begin() + m_Count; }

			void Finish(SSeekStats *pStats, int Superseded = -1)
			{
				// 同 tick 的前一帧仍参与原评分和 CP 更新，但不能占用独立经过名额。
				if(m_Valley.m_Frame >= 0 && m_Valley.m_Frame != Superseded)
				{
					Save(m_Valley);
					if(pStats)
						++pStats->m_Visits;
				}
				m_Valley = {};
				m_Peak = -1;
				m_Visit = -1;
			}

			void Add(SSample &Point, SSeekStats *pStats)
			{
				const float Distance = std::sqrt(Point.m_DistanceSq);
				if(m_Peak >= 0)
				{
					m_Peak = std::max(m_Peak, Distance);
					if(Distance > m_Peak - RETURN)
					{
						Point.m_Visit = m_Visit;
						return;
					}
					m_Peak = -1;
				}
				if(m_Valley.m_Frame < 0)
					m_Visit = Point.m_Frame;
				Point.m_Visit = m_Visit;
				if(m_Valley.m_Frame < 0 || Point.m_DistanceSq < m_Valley.m_DistanceSq)
					m_Valley = Point;
				else if(Distance >= std::sqrt(m_Valley.m_DistanceSq) + LEAVE)
				{
					Finish(pStats);
					m_Peak = Distance;
					m_Visit = Point.m_Visit;
				}
			}
		};

		// 比较三方共有项，缺失项按零改善处理。始终相对于固定的旧最优计算。
		inline double Gain(const SSeekContext &Source, const SSeekContext &Base, const SSeekContext &Other, const SSample &B, const SSample &C)
		{
			double Direction = 0;
			double Shape = 0;
			double OtherLoss = 0;
			int Directions = 0;
			int Shapes = 0;
			for(int Side = 0; Side < 2; ++Side)
			{
				for(size_t Scale = 0; Scale < LENGTHS.size(); ++Scale)
				{
					const auto &S = Source.m_aSides[Side][Scale];
					const auto &A = Base.m_aSides[Side][Scale];
					const auto &T = Other.m_aSides[Side][Scale];
					if(!S || !A || !T)
						continue;
					if(Scale == 0)
					{
						const auto Loss = [&](vec2 V) { return (1.0 - std::clamp(dot(*S, V), -1.0f, 1.0f)) / 2; };
						OtherLoss += Loss(*T);
						Direction += Loss(*A) - Loss(*T);
						++Directions;
					}
					else
					{
						const auto Loss = [&](vec2 V) { return std::min(1.0f, length(*S - V) / 2); };
						Shape += Loss(*A) - Loss(*T);
						++Shapes;
					}
				}
			}
			if(OtherLoss > MAX_DIRECTION_LOSS * Directions)
				return 0;
			double Progress = 0;
			if(Source.m_Progress && Base.m_Progress && Other.m_Progress)
			{
				const double Delta = std::abs(*Source.m_Progress - *Base.m_Progress) - std::abs(*Source.m_Progress - *Other.m_Progress);
				if(Directions == 2 && Shapes >= 2)
					Progress = PROGRESS_WEIGHT * Delta;
				else if(!Directions && !Shapes && !Source.m_Interrupted && !Base.m_Interrupted && !Other.m_Interrupted &&
					B.m_Steps == C.m_Steps && B.m_DistanceSq == C.m_DistanceSq)
					Progress = STATIONARY_WEIGHT * Delta;
			}
			return DIRECTION_WEIGHT * Direction / 2 + SHAPE_WEIGHT * Shape / 4 + Progress -
			       DISTANCE_COST * std::max(0.0f, std::sqrt(C.m_DistanceSq) - std::sqrt(B.m_DistanceSq)) / MAX_DISTANCE -
			       STEP_COST * std::max(0, C.m_Steps - B.m_Steps);
		}
	}

	struct SSeekSource
	{
		int m_Checkpoint = -1;
		SSeekContext m_Context;
	};

	template<typename TPath, typename TCheckpoint>
	SSeekSource CaptureSource(const TPath &Path, const CTrackIndex &Index, int StartTick, int Tick, int Duration, std::optional<vec2> Position, TCheckpoint GetCheckpoint)
	{
		const int Last = qm_ghost_manual::SeekIndex(Path, static_cast<int64_t>(StartTick) + Tick);
		constexpr int BlockSize = CTrackIndex::BLOCK_SIZE;
		if(Last < 0 || static_cast<size_t>(Last / BlockSize) >= Index.Blocks().size())
			return {};
		SSeekSource Source;
		Source.m_Checkpoint = Index.Blocks()[Last / BlockSize].m_Checkpoint;
		for(int i = Last - Last % BlockSize; i <= Last; ++i)
		{
			const auto *pFrame = Path.Get(i);
			Source.m_Checkpoint = GetCheckpoint(pFrame->m_X, pFrame->m_Y, Source.m_Checkpoint);
		}
		if(Position)
			Source.m_Context = CaptureSeekContext(Path, Last, StartTick, Tick, Duration, *Position);
		return Source;
	}

	class CSeekSearch
	{
		const CSeekRegion &m_Region;
		int m_Wanted;
		int m_Duration;
		SSeekContext m_Source;
		SSeekStats *m_pStats;
		SSeekMatch m_Best;
		seek::SSample m_Base;
		seek::CVisits m_Visits;

		template<bool Enhanced, typename TPath, typename TCheckpoint>
		void Scan(const TPath &Path, const CTrackIndex &Index, int StartTick, int Member, bool SameName, TCheckpoint GetCheckpoint, bool UseIndex)
		{
			seek::CVisits Visits(m_Source.m_Progress.value_or(-1) * m_Duration);
			decltype(Path.Get(0)) pPrevious = nullptr;
			bool Won = false;
			int First = 0;
			for(const auto &Block : Index.Blocks())
			{
				const int End = First + std::min(CTrackIndex::BLOCK_SIZE, Path.Size() - First);
				if(m_pStats && UseIndex)
					++m_pStats->m_Blocks;
				if(UseIndex && !Block.Overlaps(m_Region))
				{
					if constexpr(Enhanced)
					{
						Visits.Finish(m_pStats);
						pPrevious = nullptr;
					}
					First = End;
					continue;
				}
				if(m_pStats)
				{
					++m_pStats->m_Expanded;
					m_pStats->m_Frames += End - First;
				}
				int Current = Block.m_Checkpoint;
				for(int i = First; i < End; ++i)
				{
					const auto *pFrame = Path.Get(i);
					if(m_Wanted >= 0)
						Current = GetCheckpoint(pFrame->m_X, pFrame->m_Y, Current);
					const int64_t Relative = static_cast<int64_t>(pFrame->m_Tick) - StartTick;
					const int Tick = static_cast<int>(std::clamp<int64_t>(Relative, 0, m_Duration));
					if constexpr(!Enhanced)
						m_Best.Consider(m_Region, pFrame->m_X, pFrame->m_Y, Member, Tick, SameName, m_Wanted, Current);
					else
					{
						const int Steps = m_Region.Steps(pFrame->m_X, pFrame->m_Y);
						const vec2 Delta = vec2(pFrame->m_X, pFrame->m_Y) - m_Region.m_Origin;
						seek::SSample Point{i, Tick, Steps, dot(Delta, Delta)};
						const bool Valid = Steps >= 0 && Point.m_DistanceSq <= seek::RADIUS * seek::RADIUS &&
								   (m_Wanted < 0 || m_Wanted == Current) && Relative == Tick;
						if(pPrevious && (!Valid || !seek::Continuous(*pPrevious, *pFrame)))
							Visits.Finish(m_pStats, pPrevious->m_Tick == pFrame->m_Tick ? i - 1 : -1);
						pPrevious = Valid ? pFrame : nullptr;
						if(Valid)
							Visits.Add(Point, m_pStats);
						if(m_Best.Consider(Member, Tick, SameName, m_Wanted, Current, Steps, Point.m_DistanceSq))
						{
							m_Base = Point;
							Won = true;
						}
					}
				}
				First = End;
			}
			if constexpr(Enhanced)
			{
				Visits.Finish(m_pStats);
				if(Won)
					m_Visits = Visits;
			}
		}

	public:
		CSeekSearch(const CSeekRegion &Region, int Wanted, int Duration, const SSeekContext &Source = {}, SSeekStats *pStats = nullptr) :
			m_Region(Region), m_Wanted(Wanted), m_Duration(std::max(0, Duration)), m_Source(Source), m_pStats(pStats) {}

		template<typename TPath, typename TCheckpoint>
		void ScanTrack(const TPath &Path, const CTrackIndex &Index, int StartTick, int Member, bool SameName, TCheckpoint GetCheckpoint, bool UseIndex = true)
		{
			if(m_Source.m_Valid)
				Scan<true>(Path, Index, StartTick, Member, SameName, GetCheckpoint, UseIndex);
			else
				Scan<false>(Path, Index, StartTick, Member, SameName, GetCheckpoint, UseIndex);
		}

		const SSeekMatch &Best() const { return m_Best; }

		// 仅在全部成员扫描完后读取胜者的邻帧。空间分和成员选择不受精排影响。
		template<typename TPath>
		int ResolveTick(const TPath &Path) const
		{
			if(m_Base.m_Visit < 0 || m_Base.m_DistanceSq > seek::MAX_DISTANCE * seek::MAX_DISTANCE)
				return m_Best.m_Tick;
			// 同 tick 只可跳到最后一帧。旧最优无法表示时保留原选择，不反查替代帧。
			const auto Seekable = [&](int Frame) {
				if(Frame + 1 == Path.Size())
					return true;
				if(m_pStats)
					++m_pStats->m_SeekChecks;
				return Path.Get(Frame + 1)->m_Tick > Path.Get(Frame)->m_Tick;
			};
			if(!Seekable(m_Base.m_Frame))
				return m_Best.m_Tick;
			SSeekContext Base;
			double BestGain = seek::MIN_GAIN;
			auto Selected = m_Base;
			for(const auto &Point : m_Visits)
			{
				if(!Point.Near(m_Base) || !Seekable(Point.m_Frame))
					continue;
				if(m_pStats)
					++m_pStats->m_Alternatives;
				if(!Base.m_Valid)
					Base = seek::Describe(Path, m_Base.m_Frame, m_Base.m_Tick, m_Duration, m_pStats);
				const auto Other = seek::Describe(Path, Point.m_Frame, Point.m_Tick, m_Duration, m_pStats);
				const double Gain = seek::Gain(m_Source, Base, Other, m_Base, Point);
				if(Gain > BestGain || (Gain == BestGain && BestGain > seek::MIN_GAIN && Point.Order() < Selected.Order()))
				{
					BestGain = Gain;
					Selected = Point;
				}
			}
			return Selected.m_Tick;
		}
	};
}

#endif
