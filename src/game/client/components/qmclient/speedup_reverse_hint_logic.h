#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SPEEDUP_REVERSE_HINT_LOGIC_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SPEEDUP_REVERSE_HINT_LOGIC_H

#include <game/gamecore.h>
#include <game/mapitems.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

namespace qm_speedup_reverse_hint
{
	constexpr int TILE_SIZE = 32;
	constexpr int TICK_SPEED = 50;
	constexpr int VELOCITY_SCALE = 256;
	constexpr int CORE_SPEED_LIMIT = 6000;

	enum class EAxis
	{
		X,
		Y,
	};

	enum class EState
	{
		PASS,
		MARGINAL,
		FAIL,
	};

	enum EFreeze
	{
		FREEZE = 1 << 0,
		UNFREEZE = 1 << 1,
		DEEP_FREEZE = 1 << 2,
		DEEP_UNFREEZE = 1 << 3,
		LIVE_FREEZE = 1 << 4,
		LIVE_UNFREEZE = 1 << 5,
	};

	inline unsigned FreezeAt(int GameTile, int FrontTile)
	{
		unsigned Flags = 0;
		for(int Tile : {GameTile, FrontTile})
		{
			switch(Tile)
			{
			case TILE_FREEZE:
				Flags |= FREEZE;
				break;
			case TILE_UNFREEZE:
				Flags |= UNFREEZE;
				break;
			case TILE_DFREEZE:
				Flags |= DEEP_FREEZE;
				break;
			case TILE_DUNFREEZE:
				Flags |= DEEP_UNFREEZE;
				break;
			case TILE_LFREEZE:
				Flags |= LIVE_FREEZE;
				break;
			case TILE_LUNFREEZE:
				Flags |= LIVE_UNFREEZE;
				break;
			}
		}
		return Flags;
	}

	struct SCell
	{
		int m_Angle = 0;
		int m_Force = 0;
		int m_MaxSpeed = 0;
		int m_Type = 0;
		int m_TuneZone = 0;
		unsigned m_Freeze = 0;
		bool m_Solid = false;
		bool m_HasSolidBelow = false;

		bool operator==(const SCell &) const = default;
	};

	struct SRun
	{
		EAxis m_Axis;
		int m_Push;
		int m_First;
		int m_Last;
		int m_Lane;
		std::vector<SCell> m_vCells;
		SCell m_Approach;
		bool m_ExitSolid = false;

		int Length() const { return (m_Last - m_First + 1) * TILE_SIZE; }
		int EntryPixel() const { return (m_Push > 0 ? (m_Last + 1) * TILE_SIZE - 1 : m_First * TILE_SIZE); }
		const SCell &CellAt(int Progress) const
		{
			if(Progress < 0)
				return m_Approach;
			const int Offset = Progress / TILE_SIZE;
			return m_vCells[m_Push > 0 ? m_vCells.size() - 1 - Offset : Offset];
		}
	};

	inline int Angle(const SCell &Cell)
	{
		return (Cell.m_Angle % 360 + 360) % 360;
	}

	inline int PushOnAxis(EAxis Axis, const SCell &Cell)
	{
		if(Cell.m_Solid || Cell.m_Force <= 0 || (Cell.m_Type != TILE_SPEED_BOOST && Cell.m_Type != TILE_SPEED_BOOST_OLD))
			return 0;
		const int Positive = Axis == EAxis::X ? 0 : 90;
		const int Normalized = Angle(Cell);
		return Normalized == Positive ? 1 : Normalized == Positive + 180 ? -1 :
										   0;
	}

	template<typename F>
	void AppendRunsForLane(std::vector<SRun> &vRuns, EAxis Axis, int AxialSize, int Lane, F &&Sample)
	{
		const auto At = [&](int Axial) {
			if(Axial < 0 || Axial >= AxialSize)
				return SCell{};
			return Axis == EAxis::X ? Sample(Axial, Lane) : Sample(Lane, Axial);
		};
		for(int Axial = 0; Axial < AxialSize;)
		{
			SCell Cell = At(Axial);
			const int Push = PushOnAxis(Axis, Cell);
			if(Push == 0)
			{
				++Axial;
				continue;
			}
			SRun Run{Axis, Push, Axial, Axial, Lane, {}, {}};
			do
			{
				Run.m_vCells.push_back(Cell);
				++Axial;
				Cell = At(Axial);
			} while(Axial < AxialSize && PushOnAxis(Axis, Cell) == Push);
			Run.m_Last = Axial - 1;
			const SCell Before = At(Run.m_First - 1);
			Run.m_Approach = Push > 0 ? Cell : Before;
			Run.m_ExitSolid = (Push > 0 ? Before : Cell).m_Solid;
			vRuns.push_back(std::move(Run));
		}
	}

	template<typename F>
	std::vector<SRun> BuildRuns(int Width, int Height, F &&Sample)
	{
		std::vector<SRun> vRuns;
		for(EAxis Axis : {EAxis::X, EAxis::Y})
		{
			const int AxialSize = Axis == EAxis::X ? Width : Height;
			const int LaneCount = Axis == EAxis::X ? Height : Width;
			for(int Lane = 0; Lane < LaneCount; ++Lane)
				AppendRunsForLane(vRuns, Axis, AxialSize, Lane, Sample);
		}
		return vRuns;
	}

	struct SThresholds
	{
		std::optional<float> m_Guaranteed;
		std::optional<float> m_Minimum;
		bool m_JumpOnly = false;

		bool operator==(const SThresholds &) const = default;
	};

	struct SCluster
	{
		EAxis m_Axis;
		int m_Push;
		int m_First;
		int m_Last;
		int m_FirstLane;
		int m_LastLane;
		SThresholds m_Thresholds;
	};

	inline std::vector<SCluster> BuildClusters(std::span<const SRun> Runs, std::span<const SThresholds> Thresholds)
	{
		std::vector<SCluster> vClusters;
		vClusters.reserve(Runs.size());
		for(size_t i = 0; i < Runs.size(); ++i)
		{
			const SRun &Run = Runs[i];
			vClusters.push_back({Run.m_Axis, Run.m_Push, Run.m_First, Run.m_Last, Run.m_Lane, Run.m_Lane, Thresholds[i]});
		}
		std::sort(vClusters.begin(), vClusters.end(), [](const SCluster &A, const SCluster &B) {
			return std::tie(A.m_Axis, A.m_Push, A.m_First, A.m_Last, A.m_FirstLane) < std::tie(B.m_Axis, B.m_Push, B.m_First, B.m_Last, B.m_FirstLane);
		});
		auto Out = vClusters.begin();
		for(const SCluster &Cluster : vClusters)
		{
			if(Out != vClusters.begin())
			{
				SCluster &Previous = *(Out - 1);
				if(std::tie(Previous.m_Axis, Previous.m_Push, Previous.m_First, Previous.m_Last) ==
						std::tie(Cluster.m_Axis, Cluster.m_Push, Cluster.m_First, Cluster.m_Last) &&
					Previous.m_LastLane + 1 == Cluster.m_FirstLane && Previous.m_Thresholds == Cluster.m_Thresholds)
				{
					Previous.m_LastLane = Cluster.m_LastLane;
					continue;
				}
			}
			*Out++ = Cluster;
		}
		vClusters.erase(Out, vClusters.end());
		return vClusters;
	}

	inline float AxisValue(EAxis Axis, vec2 Value)
	{
		return Axis == EAxis::X ? Value.x : Value.y;
	}

	inline vec2 AxialVector(EAxis Axis, float Along, float Across = 0.0f)
	{
		return Axis == EAxis::X ? vec2(Along, Across) : vec2(Across, Along);
	}

	inline float Ramp(vec2 Vel, const CTuningParams &Tuning, int TickSpeed = TICK_SPEED)
	{
		return VelocityRamp(length(Vel) * TickSpeed, Tuning.m_VelrampStart, Tuning.m_VelrampRange, Tuning.m_VelrampCurvature);
	}

	inline float AxisBps(EAxis Axis, int Push, vec2 Vel, const CTuningParams &Tuning, int TickSpeed = TICK_SPEED)
	{
		const float Speed = AxisValue(Axis, Vel) * -Push * (static_cast<float>(TickSpeed) / TILE_SIZE);
		return Axis == EAxis::X ? Speed * Ramp(Vel, Tuning, TickSpeed) : Speed;
	}

	inline float CurrentAxisBps(EAxis Axis, int Push, vec2 Vel, const CTuningParams &Tuning, int TickSpeed = TICK_SPEED)
	{
		// 与 HUD 速度的小幅抖动过滤一致。
		if(std::abs(AxisValue(Axis, Vel)) <= (Axis == EAxis::X ? 1.0f / VELOCITY_SCALE : 0.5f))
			return 0.0f;
		return AxisBps(Axis, Push, Vel, Tuning, TickSpeed);
	}

	inline const CTuningParams &TuningAt(std::span<const CTuningParams> Tunings, const SCell &Cell)
	{
		if(Tunings.empty())
			return CTuningParams::DEFAULT;
		return Cell.m_TuneZone >= 0 && static_cast<size_t>(Cell.m_TuneZone) < Tunings.size() ? Tunings[Cell.m_TuneZone] : Tunings.front();
	}

	inline float LegacyAngle(vec2 Value, bool Speeder)
	{
		// 保留旧砖的角度分支和近零比较，结果会影响 SpeedLeft 的整数截断。
		float Result;
		if(Value.x > 0.0000001f)
			Result = -std::atan(Value.y / Value.x);
		else if(Value.x < 0.0000001f)
			Result = std::atan(Value.y / Value.x) + 2.0f * std::asin(1.0f);
		else if((Speeder ? Value.y : Value.x) > 0.0000001f)
			Result = std::asin(1.0f);
		else
			Result = std::asin(-1.0f);
		return Result < 0.0f ? 4.0f * std::asin(1.0f) + Result : Result;
	}

	inline vec2 ApplySpeedup(vec2 Vel, const SCell &Cell, const CTuningParams &Tuning)
	{
		if(Cell.m_Force <= 0)
			return Vel;
		const vec2 Direction = direction(Cell.m_Angle * (pi / 180.0f));
		int MaxSpeed = Cell.m_MaxSpeed;
		const int Force = Cell.m_Force;
		if(Cell.m_Type == TILE_SPEED_BOOST_OLD)
		{
			if(Force == 255 && MaxSpeed > 0)
				return Direction * (MaxSpeed / 5);
			if(MaxSpeed <= 0)
				return Vel + Direction * Force;
			MaxSpeed = std::max(MaxSpeed, 5);
			const float TeeSpeed = std::sqrt(std::pow(Vel.x, 2) + std::pow(Vel.y, 2));
			const float SpeedLeft = MaxSpeed / 5.0f - std::cos(LegacyAngle(Direction, true) - LegacyAngle(Vel, false)) * TeeSpeed;
			if(std::isfinite(SpeedLeft) && absolute(static_cast<int>(SpeedLeft)) > Force)
				return Vel + Direction * (SpeedLeft > 0.0000001f ? Force : -Force);
			return std::isfinite(SpeedLeft) ? Vel + Direction * SpeedLeft : Vel;
		}
		if(Cell.m_Type == TILE_SPEED_BOOST)
		{
			if(MaxSpeed == 0)
			{
				const float MaxRampSpeed = Tuning.m_VelrampRange / (TICK_SPEED * std::log(std::max(static_cast<float>(Tuning.m_VelrampCurvature), 1.01f)));
				MaxSpeed = static_cast<int>(std::max(MaxRampSpeed, Tuning.m_VelrampStart / TICK_SPEED) * 5.0f);
			}
			const float Current = dot(Direction, Vel);
			const float Cap = MaxSpeed / 5.0f;
			return Vel + Direction * (Current + Force > Cap ? Cap - Current : Force);
		}
		return Vel;
	}

	struct SState
	{
		int m_Pos;
		vec2 m_Vel;
		unsigned m_Frozen;
		int m_PreviousPos;
	};

	inline unsigned ApplyFreeze(unsigned State, unsigned Flags)
	{
		if(!(State & DEEP_FREEZE))
		{
			if(Flags & FREEZE)
				State |= FREEZE;
			else if(Flags & UNFREEZE)
				State &= ~FREEZE;
		}
		if((Flags & DEEP_FREEZE) && !(State & DEEP_FREEZE))
			State |= DEEP_FREEZE;
		else if(Flags & DEEP_UNFREEZE)
			State &= ~DEEP_FREEZE;
		if(Flags & LIVE_FREEZE)
			State |= LIVE_FREEZE;
		else if(Flags & LIVE_UNFREEZE)
			State &= ~LIVE_FREEZE;
		return State;
	}

	inline int AdvanceAxis(int WorldPos, EAxis Axis, vec2 MoveVel)
	{
		const float Distance = length(MoveVel);
		if(Distance <= 0.00001f)
			return WorldPos;
		const int Steps = round_truncate(Distance) + 1;
		const float Velocity = AxisValue(Axis, MoveVel);
		const float End = WorldPos + Velocity;
		const int Pixel = round_to_int(End);
		// 远离半像素时，一次加法与 MoveBox 的子步会量化到同一像素。
		const float ErrorBound = (std::abs(static_cast<float>(WorldPos)) + std::abs(Velocity)) *
					 std::numeric_limits<float>::epsilon() * (Steps + 2);
		if(std::abs(End - Pixel) + ErrorBound < 0.5f)
			return Pixel;

		float Pos = WorldPos;
		const float Move = Velocity * (1.0f / Steps);
		for(int i = 0; i < Steps; ++i)
			Pos += Move;
		return round_to_int(Pos);
	}

	inline void Step(const SRun &Run, std::span<const CTuningParams> Tunings, SState &State)
	{
		const SCell &Cell = Run.CellAt(State.m_Pos);
		const CTuningParams &Tuning = TuningAt(Tunings, Cell);
		vec2 Vel = State.m_Vel;
		Vel.y += Tuning.m_Gravity;
		const bool Grounded = Cell.m_HasSolidBelow;
		if(Run.m_Axis == EAxis::X && !(State.m_Frozen & (FREEZE | LIVE_FREEZE)))
		{
			const float Limit = Grounded ? Tuning.m_GroundControlSpeed : Tuning.m_AirControlSpeed;
			const float Accel = Grounded ? Tuning.m_GroundControlAccel : Tuning.m_AirControlAccel;
			Vel.x = SaturatedAdd(-Limit, Limit, Vel.x, -Run.m_Push * Accel);
		}
		else
			Vel.x *= Grounded ? Tuning.m_GroundFriction : Tuning.m_AirFriction;
		if(length(Vel) > CORE_SPEED_LIMIT)
			Vel = normalize(Vel) * CORE_SPEED_LIMIT;

		Vel = ApplySpeedup(Vel, Cell, Tuning);

		// 加速只取中心格。冰冻沿上一次位移采样，并从下一 tick 起影响输入。
		if(State.m_Frozen & DEEP_FREEZE)
			State.m_Frozen |= FREEZE;
		const int First = std::min(State.m_PreviousPos, State.m_Pos);
		const int Last = std::max(State.m_PreviousPos, State.m_Pos);
		const int Direction = State.m_PreviousPos <= State.m_Pos ? 1 : -1;
		const int FirstCell = First < 0 ? -1 : First / TILE_SIZE;
		const int LastCell = Last < 0 ? -1 : Last / TILE_SIZE;
		for(int Offset = Direction > 0 ? FirstCell : LastCell; Offset >= FirstCell && Offset <= LastCell; Offset += Direction)
			State.m_Frozen = ApplyFreeze(State.m_Frozen, Run.CellAt(Offset * TILE_SIZE).m_Freeze);

		vec2 MoveVel = Vel;
		const float RampValue = Ramp(Vel, Tuning);
		const float Inverse = 1.0f / RampValue;
		if(std::isfinite(Inverse) && Inverse != 0.0f)
		{
			MoveVel.x *= RampValue;
			Vel.x = MoveVel.x * Inverse;
		}
		// 水平通道固定在同一行。贴地下落时消解竖向速度，空中速度仍参与 Ramp。
		if(Run.m_Axis == EAxis::X && Grounded && Vel.y > 0.0f)
			Vel.y *= -std::clamp(static_cast<float>(Tuning.m_GroundElasticityY), -1.0f, 1.0f);
		const int WorldPos = Run.EntryPixel() - Run.m_Push * State.m_Pos;
		State.m_PreviousPos = State.m_Pos;
		State.m_Pos = (Run.EntryPixel() - AdvanceAxis(WorldPos, Run.m_Axis, MoveVel)) * Run.m_Push;
		State.m_Vel = vec2(round_to_int(Vel.x * VELOCITY_SCALE), round_to_int(Vel.y * VELOCITY_SCALE)) / VELOCITY_SCALE;
	}

	inline float EntrySpeedLimit(EAxis Axis, const CTuningParams &Tuning)
	{
		if(Axis == EAxis::Y || Tuning.m_VelrampCurvature <= 1.0f)
			return CORE_SPEED_LIMIT;
		const float Peak = std::max(static_cast<float>(Tuning.m_VelrampStart), Tuning.m_VelrampRange / std::log(static_cast<float>(Tuning.m_VelrampCurvature))) / TICK_SPEED;
		return std::clamp(Peak, 0.0f, static_cast<float>(CORE_SPEED_LIMIT));
	}

	inline bool Crosses(const SRun &Run, std::span<const CTuningParams> Tunings, SState State)
	{
		const int Length = Run.Length();
		// 每个像素允许若干次停滞，随后按无法继续直穿处理。
		int Stalled = 0;
		while(State.m_Pos < Length)
		{
			const SState Before = State;
			Step(Run, Tunings, State);
			if(State.m_Pos < Before.m_Pos || AxisValue(Run.m_Axis, State.m_Vel) * Run.m_Push > 0.0f)
				return false;
			if(State.m_Pos == Before.m_Pos)
			{
				if(State.m_Vel == Before.m_Vel && State.m_Frozen == Before.m_Frozen && State.m_PreviousPos == Before.m_PreviousPos)
					return false;
				if(++Stalled == TICK_SPEED)
					return false;
			}
			else
				Stalled = 0;
		}
		return true;
	}

	template<typename F>
	std::optional<float> FirstPassingSpeed(float Limit, F &&Passes)
	{
		int Low = 0;
		int High = static_cast<int>(Limit * VELOCITY_SCALE);
		if(!Passes(High))
			return std::nullopt;
		while(Low < High)
		{
			const int Middle = Low + (High - Low) / 2;
			if(Passes(Middle))
				High = Middle;
			else
				Low = Middle + 1;
		}
		return static_cast<float>(Low) / VELOCITY_SCALE;
	}

	inline SThresholds Solve(const SRun &Run, std::span<const CTuningParams> Tunings)
	{
		SThresholds Result;
		if(Run.m_vCells.empty() || Run.m_Approach.m_Solid || Run.m_ExitSolid)
			return Result;
		const SCell &Entry = Run.CellAt(0);
		const CTuningParams &EntryTuning = TuningAt(Tunings, Entry);
		const CTuningParams &ApproachTuning = TuningAt(Tunings, Run.m_Approach);
		const auto Start = [&](int Pos, int Speed) {
			return SState{Pos, AxialVector(Run.m_Axis, static_cast<float>(Speed) / VELOCITY_SCALE * -Run.m_Push), 0, Pos};
		};
		const auto Bps = [&](float Speed, const CTuningParams &Tuning) {
			return AxisBps(Run.m_Axis, Run.m_Push, AxialVector(Run.m_Axis, -Run.m_Push * Speed), Tuning);
		};
		const int Length = Run.Length();
		const bool HasOverwrite = std::any_of(Run.m_vCells.begin(), Run.m_vCells.end(), [](const SCell &Cell) {
			return Cell.m_Type == TILE_SPEED_BOOST_OLD && Cell.m_Force == 255 && Cell.m_MaxSpeed > 0;
		});
		if(!HasOverwrite)
		{
			const auto Guaranteed = FirstPassingSpeed(EntrySpeedLimit(Run.m_Axis, EntryTuning), [&](int Speed) {
				for(int Pos = 0; Pos < TILE_SIZE; ++Pos)
				{
					if(!Crosses(Run, Tunings, Start(Pos, Speed)))
						return false;
				}
				return true;
			});
			if(Guaranteed)
				Result.m_Guaranteed = Bps(*Guaranteed, EntryTuning);
		}
		const float ApproachLimit = EntrySpeedLimit(Run.m_Axis, ApproachTuning);
		const auto Jump = FirstPassingSpeed(ApproachLimit, [&](int Speed) {
			SState State = Start(-1, Speed);
			Step(Run, Tunings, State);
			return State.m_Pos >= Length;
		});

		// 每个可能落点分别求入口速度，避免把跳格成功当作较低速度也能硬顶的证据。
		std::optional<float> Hard;
		const int Limit = static_cast<int>((Jump ? *Jump : ApproachLimit) * VELOCITY_SCALE);
		SState Fastest = Start(-1, Limit);
		Step(Run, Tunings, Fastest);
		int Low = 0;
		const int LastLanding = std::min(Length - 1, Fastest.m_Pos);
		for(int Landing = 0; Landing <= LastLanding && Low <= Limit; ++Landing)
		{
			const auto PositionAt = [&](int Speed) {
				SState State = Start(-1, Speed);
				Step(Run, Tunings, State);
				return State.m_Pos;
			};
			int High = Limit;
			while(Low < High)
			{
				const int Middle = Low + (High - Low) / 2;
				if(PositionAt(Middle) >= Landing)
					High = Middle;
				else
					Low = Middle + 1;
			}
			if(PositionAt(Low) != Landing)
				continue;
			int End = Low;
			int Upper = Limit;
			while(End < Upper)
			{
				const int Middle = End + (Upper - End + 1) / 2;
				if(PositionAt(Middle) == Landing)
					End = Middle;
				else
					Upper = Middle - 1;
			}
			const auto Passes = [&](int Speed) {
				SState State = Start(-1, Speed);
				Step(Run, Tunings, State);
				return Crosses(Run, Tunings, State);
			};
			if(Passes(End))
			{
				while(Low < End)
				{
					const int Middle = Low + (End - Low) / 2;
					if(Passes(Middle))
						End = Middle;
					else
						Low = Middle + 1;
				}
				Hard = static_cast<float>(Low) / VELOCITY_SCALE;
				break;
			}
			Low = End + 1;
		}
		if(Hard || Jump)
			Result.m_Minimum = Bps(Hard ? *Hard : *Jump, ApproachTuning);
		Result.m_JumpOnly = Jump.has_value() && !Hard && !Result.m_Guaranteed;
		return Result;
	}

	inline EState Classify(const SThresholds &Thresholds, float Bps)
	{
		if(Thresholds.m_Guaranteed && Bps >= *Thresholds.m_Guaranteed)
			return EState::PASS;
		if(Thresholds.m_Minimum && Bps >= *Thresholds.m_Minimum)
			return EState::MARGINAL;
		return EState::FAIL;
	}

	struct SCoords
	{
		bool m_ShowX;
		bool m_ShowY;
		bool m_ShowGo;
	};

	inline SCoords ResolveCoords(bool CoordsVisible, bool ShowX, bool ShowY, int Mode, const SCluster *pTarget, EState State)
	{
		const bool Pass = State == EState::PASS || (Mode != 0 && State == EState::MARGINAL);
		const bool Temporary = !CoordsVisible && pTarget && Pass;
		return {
			(CoordsVisible && ShowX) || (Temporary && (ShowX || pTarget->m_Axis == EAxis::X)),
			(CoordsVisible && ShowY) || (Temporary && (ShowY || pTarget->m_Axis == EAxis::Y)),
			pTarget && (CoordsVisible || Temporary),
		};
	}

	struct SProximity
	{
		bool m_Inside;
		float m_Distance;
		vec2 m_Entrance;
	};

	inline std::optional<SProximity> Proximity(const SCluster &Cluster, vec2 Pos, vec2 Vel)
	{
		const float Axial = AxisValue(Cluster.m_Axis, Pos);
		const float Across = AxisValue(Cluster.m_Axis == EAxis::X ? EAxis::Y : EAxis::X, Pos);
		const float FirstLane = Cluster.m_FirstLane * TILE_SIZE;
		const float LastLane = (Cluster.m_LastLane + 1) * TILE_SIZE;
		const float First = Cluster.m_First * TILE_SIZE;
		const float End = (Cluster.m_Last + 1) * TILE_SIZE;
		if(Across < FirstLane - 2 * TILE_SIZE || Across > LastLane + 2 * TILE_SIZE)
			return std::nullopt;
		const bool Inside = Axial >= First && Axial < End;
		const float Entrance = Cluster.m_Push > 0 ? End : First;
		const float Distance = (Axial - Entrance) * Cluster.m_Push;
		const float DetectionRange = std::max(12.0f * TILE_SIZE, std::abs(AxisValue(Cluster.m_Axis, Vel)) * TICK_SPEED * 0.8f);
		if(!Inside && (Distance < 0.0f || Distance > DetectionRange))
			return std::nullopt;
		const float TargetAxis = Inside ? Axial : Entrance - (Cluster.m_Push > 0 ? 1.0f : 0.0f);
		return SProximity{Inside, std::abs(Distance),
			AxialVector(Cluster.m_Axis, TargetAxis, std::clamp(Across, FirstLane, LastLane - 1.0f))};
	}

	inline bool IsNear(const SCluster &Cluster, vec2 Pos, vec2 Vel)
	{
		return Proximity(Cluster, Pos, Vel).has_value();
	}

	template<typename F>
	const SCluster *FindTarget(std::span<const SCluster> Clusters, vec2 Pos, vec2 Vel, F &&IsBlocked)
	{
		const SCluster *pBest = nullptr;
		std::tuple<int, float, float> Best;
		for(const SCluster &Cluster : Clusters)
		{
			const auto Near = Proximity(Cluster, Pos, Vel);
			if(!Near)
				continue;
			const bool Approaching = AxisValue(Cluster.m_Axis, Vel) * Cluster.m_Push < 0.0f;
			if(!Approaching && Near->m_Distance > 6 * TILE_SIZE)
				continue;
			const auto Score = std::make_tuple(Approaching ? (Near->m_Inside ? 0 : 1) : 2, Near->m_Distance, distance(Pos, Near->m_Entrance));
			if((!pBest || Score < Best) && !IsBlocked(Pos, Near->m_Entrance))
			{
				Best = Score;
				pBest = &Cluster;
			}
		}
		return pBest;
	}
} // namespace qm_speedup_reverse_hint

#endif
