#ifndef GAME_CLIENT_PREDICTION_QPI_MOTION_H
#define GAME_CLIENT_PREDICTION_QPI_MOTION_H

#include <base/math.h>

#include <generated/protocol.h>

#include <game/collision.h>
#include <game/gamecore.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>

// 同一拍内松键或反打会重新计算整个预览。从已画出的位置接向新的刹车终点，
// 只重排这一物理段的剩余路程，抵达终点后不留偏移。发包、物理和瞄准都不使用这里的结果。
class CQpiMotion
{
public:
	struct SFloor
	{
		const CCollision *m_pCollision;
		float m_Gravity;
		bool m_GoresAirBrake = false;
	};

private:
	static constexpr int VELOCITY_SCALE = 256;
	struct SEndpoint
	{
		int m_X;
		int m_Y;
		int m_VelX;
		int m_VelY;
		int m_Jumped;
		int m_Direction;
		int m_HookState;

		bool operator==(const SEndpoint &) const = default;
		static SEndpoint Read(const CNetObj_CharacterCore &Core)
		{
			return {Core.m_X, Core.m_Y, Core.m_VelX, Core.m_VelY, Core.m_Jumped, Core.m_Direction, Core.m_HookState};
		}
	};
	struct SSegment
	{
		int m_Tick = -1;
		int m_Owner = -1;
		SEndpoint m_From{};
		SEndpoint m_To{};

		bool SameOrigin(const SSegment &Other) const
		{
			return m_Tick == Other.m_Tick && m_Owner == Other.m_Owner && m_From == Other.m_From;
		}
	};
	struct SBrake
	{
		float m_Intra = -1.0f;
		float m_X = 0.0f;

		bool Active() const { return m_Intra >= 0.0f; }
		float Sample(int EndX, float Intra) const { return mix(m_X, float(EndX), (Intra - m_Intra) / (1.0f - m_Intra)); }
	};
	// 提前量不足一拍时，预览物理段的后半部分会由下一拍的常规区间画完。
	struct SContinuation
	{
		SSegment m_Segment;
		SBrake m_Brake;
		float m_LastIntra = -1.0f;
		float m_Boundary = 0.0f;
	};
	SContinuation m_Regular;
	SSegment m_Last;
	float m_LastIntra = -1.0f;
	float m_LastX = 0.0f;
	float m_EndLead = 1.0f;
	SBrake m_Brake;
	int m_RunningStep = 0;

	// MoveBox 分步累加后，坐标取整可能仍在原高度，速度却保留了重力。
	// 只在同拍刹车且有竖直余速时检查脚底，不增加逐帧或常规预测的地图查询。
	bool OnSameFloor(const SSegment &Next, SFloor Floor) const
	{
		if(Next.m_From.m_VelY == 0 && m_Last.m_To.m_VelY == 0 && Next.m_To.m_VelY == 0)
			return true;
		if(!Floor.m_pCollision || !(Floor.m_Gravity > 0.0f && Floor.m_Gravity <= 0.5f))
			return false;

		// 速度按 1/256 取整。只承认从静止逐拍累积的余速，或下一步被地板清零的结果。
		const int Gravity = round_to_int(Floor.m_Gravity * VELOCITY_SCALE);
		if(Gravity == 0 || Next.m_From.m_VelY % Gravity != 0)
			return false;
		const int Falling = Next.m_From.m_VelY + Gravity;
		if((m_Last.m_To.m_VelY != 0 && m_Last.m_To.m_VelY != Falling) || (Next.m_To.m_VelY != 0 && Next.m_To.m_VelY != Falling))
			return false;

		// 踩地探针低于脚底五个单位。起点和两次预览终点都须紧贴同高的实心地板。
		constexpr int Half = static_cast<int>(CCharacterCore::PhysicalSize() / 2);
		if(Next.m_From.m_Y > std::numeric_limits<int>::max() - Half - 1)
			return false;
		const int Bottom = Next.m_From.m_Y + Half;
		const auto Foot = [&](int X) {
			return Floor.m_pCollision->IsSolid(X, Bottom + 1) && !Floor.m_pCollision->IsSolid(X, Bottom);
		};
		const auto Supported = [&](int X) {
			return X >= std::numeric_limits<int>::min() + Half && X <= std::numeric_limits<int>::max() - Half &&
			       (Foot(X - Half) || Foot(X + Half));
		};
		return Supported(Next.m_From.m_X) && Supported(m_Last.m_To.m_X) && Supported(Next.m_To.m_X);
	}

	// Gores 自由落体时，左右键只会改变横向终点。只在同拍出现真实刹车时检查
	// 两段扫过的并集。冰面、墙、脚底探针与调参层等有任何交集都服从原始预测。
	bool ClearAirBrake(const SSegment &Next, SFloor Floor) const
	{
		if(!Floor.m_GoresAirBrake || !Floor.m_pCollision || Floor.m_pCollision->QmAxiomQuadCollisionEnabled() ||
			m_Last.m_To.m_Y != Next.m_To.m_Y || m_Last.m_To.m_VelY != Next.m_To.m_VelY)
			return false;

		constexpr int Half = static_cast<int>(CCharacterCore::PhysicalSize() / 2);
		const int64_t Left = int64_t(std::min({Next.m_From.m_X, Next.m_To.m_X, m_Last.m_To.m_X})) - Half;
		const int64_t Right = int64_t(std::max({Next.m_From.m_X, Next.m_To.m_X, m_Last.m_To.m_X})) + Half;
		const int64_t Top = int64_t(std::min(Next.m_From.m_Y, Next.m_To.m_Y)) - Half;
		const int64_t Bottom = int64_t(std::max(Next.m_From.m_Y, Next.m_To.m_Y)) + Half + 5;
		const auto &Collision = *Floor.m_pCollision;
		const int Width = Collision.GetWidth();
		const int Height = Collision.GetHeight();
		if(Left < 0 || Top < 0 || Right / 32 >= Width || Bottom / 32 >= Height || int64_t(Width) * Height > std::numeric_limits<int>::max())
			return false;
		for(int64_t Y = Top / 32; Y <= Bottom / 32; ++Y)
		{
			for(int64_t X = Left / 32; X <= Right / 32; ++X)
			{
				const int Index = static_cast<int>(Y * Width + X);
				if(Collision.GetTileIndex(Index) || Collision.GetFrontTileIndex(Index) || Collision.TileExists(Index))
					return false;
			}
		}
		return true;
	}

public:
	void Reset()
	{
		m_Last.m_Tick = -1;
		m_LastIntra = -1.0f;
		m_Brake = {};
		m_Regular.m_Brake = {};
		m_RunningStep = 0;
	}

	void Publish(int Tick, int Owner, const CNetObj_CharacterCore &From, const CNetObj_CharacterCore &To, SFloor Floor = {nullptr, 0.0f, false})
	{
		const int64_t Step = int64_t(To.m_X) - From.m_X;
		const int64_t Vertical = int64_t(To.m_Y) - From.m_Y;
		// 空中必须与原重力及端点速度逐位吻合。只有发布新预测时检查，不在渲染帧探图。
		const bool FreeVertical = Vertical != 0 ?
						  Floor.m_GoresAirBrake && Floor.m_pCollision && Floor.m_Gravity > 0.f && Floor.m_Gravity <= 1.f &&
							  absolute(Vertical) < int64_t(CCharacterCore::PhysicalSize()) &&
							  int64_t(To.m_VelY) - From.m_VelY == round_to_int(Floor.m_Gravity * VELOCITY_SCALE) &&
							  absolute(Vertical * VELOCITY_SCALE - To.m_VelY) <= VELOCITY_SCALE / 2 :
						  From.m_VelY >= 0 && To.m_VelY >= 0 && From.m_VelY <= VELOCITY_SCALE / 2 && To.m_VelY <= VELOCITY_SCALE / 2;
		if(!FreeVertical || From.m_HookState != HOOK_IDLE || To.m_HookState != HOOK_IDLE ||
			From.m_Jumped != To.m_Jumped || absolute(Step) >= int64_t(CCharacterCore::PhysicalSize()) ||
			absolute(Step * VELOCITY_SCALE - To.m_VelX) > VELOCITY_SCALE / 2)
		{
			Reset();
			return;
		}

		const SSegment Next{Tick, Owner, SEndpoint::Read(From), SEndpoint::Read(To)};
		if(!Next.SameOrigin(m_Last))
		{
			// 新一拍即使已停稳，仍可能先画上一段的末尾。零步长本身不能触发下方的刹车条件。
			if(m_Brake.Active() && m_EndLead > 0.0f && m_EndLead < 1.0f && int64_t(m_Last.m_Tick) + 1 == Tick &&
				Owner == m_Last.m_Owner && m_Last.m_To == Next.m_From)
				m_Regular = {m_Last, m_Brake, m_LastIntra, m_EndLead};
			else
				m_Regular.m_Brake = {};
			m_Brake = {};
			m_LastIntra = -1.0f;
			m_RunningStep = 0;
		}
		else if(m_Last.m_To != Next.m_To)
		{
			// 左右键可以先重叠再松开旧键。刹车过程中始终与最初的行进终点比，
			// 不能因中间多显示了一帧双键抵消，就把反打误判为重新加速。
			const int64_t Before = m_Brake.Active() ? m_RunningStep : int64_t(m_Last.m_To.m_X) - From.m_X;
			const int Direction = Before > 0 ? 1 : -1;
			const bool Braking = m_LastIntra >= 0.0f && m_Last.m_To.m_Direction != Next.m_To.m_Direction &&
					     (m_Brake.Active() || m_Last.m_To.m_Direction == Direction) && Next.m_To.m_Direction != Direction &&
					     Step * Direction > 0 && absolute(Step) < absolute(Before) &&
					     (Vertical != 0 ? ClearAirBrake(Next, Floor) : (m_Last.m_To.m_Y == From.m_Y && OnSameFloor(Next, Floor)));
			m_Brake = Braking ? SBrake{m_LastIntra, m_LastX} : SBrake{};
			m_RunningStep = Braking ? static_cast<int>(Before) : 0;
		}
		m_Last = Next;
	}

	float SampleRegular(float Intra, float Raw, const CNetObj_CharacterCore &From, const CNetObj_CharacterCore &To, float StartLead)
	{
		// 同一拍已经画过预览又退回常规区间，连预览锚点也必须作废。
		if(m_LastIntra >= 0.0f)
			Reset();
		auto &Part = m_Regular;
		if(!Part.m_Brake.Active())
			return Raw;
		// 同一个物理区间只接续一次。时钟不连续、端点修正或回拨后，不再借用旧位置。
		if(StartLead != Part.m_Boundary || !(Intra >= Part.m_LastIntra && Intra < 1.0f) ||
			Part.m_Segment.m_From != SEndpoint::Read(From) || Part.m_Segment.m_To != SEndpoint::Read(To))
		{
			Part.m_Brake = {};
			return Raw;
		}
		Part.m_LastIntra = Intra;
		return Part.m_Brake.Sample(Part.m_Segment.m_To.m_X, Intra);
	}

	float Sample(float Intra, float Raw, float EndLead = 1.0f)
	{
		if(m_Regular.m_Brake.Active())
			m_Regular.m_Brake = {};
		if(Intra < m_LastIntra || !(Intra >= 0.0f && Intra < 1.0f))
			Reset();
		if(m_Last.m_Tick < 0)
			return Raw;
		m_LastIntra = Intra;
		m_EndLead = EndLead;
		// 使用固定的起止点，插入额外渲染帧不会改变同一时刻的结果。
		m_LastX = m_Brake.Active() ? m_Brake.Sample(m_Last.m_To.m_X, Intra) : Raw;
		return m_LastX;
	}
};

// 双人飞行的同拍重瞄可能改变两人的受力。只接续已经画出的那一段，
// 不移动物理端点，不跨入下一段，也不用画面坐标决定实际输入。
class CQpiFlightMotion
{
public:
	// 是否已有可复用的预测世界与两人起点是否相同无关。快照、聊天等都会撤销前者。
	struct SOrigin
	{
		vec2 m_Position{};
		vec2 m_Velocity{};
		vec2 m_HookPosition{};
		vec2 m_HookDirection{};
		int m_HookState = 0;
		int m_HookTick = 0;
		int m_Target = -1;
		int m_Jumped = 0;
		int m_Direction = 0;
		int m_Weapon = 0;
		int m_TuneZone = 0;

		bool operator==(const SOrigin &) const = default;
		static SOrigin Read(const CCharacterCore &Core, int TuneZone)
		{
			return {Core.m_Pos, Core.m_Vel, Core.m_HookPos, Core.m_HookDir, Core.m_HookState, Core.m_HookTick,
				Core.HookedPlayer(), Core.m_Jumped, Core.m_Direction, Core.m_ActiveWeapon, TuneZone};
		}
	};
	struct SStep
	{
		bool m_RegularFree = false;
		bool m_PreviewFree = false;
		SOrigin m_Local{};
		SOrigin m_Partner{};
	};
	struct SSample
	{
		vec2 m_Position;
		std::optional<vec2> m_Velocity;
	};

private:
	struct SEndpoint
	{
		vec2 m_Position{};
		vec2 m_Velocity{};

		bool operator==(const SEndpoint &) const = default;
		static SEndpoint Read(const CNetObj_CharacterCore &Core)
		{
			return {vec2(Core.m_X, Core.m_Y), vec2(Core.m_VelX, Core.m_VelY) / 256.0f};
		}
	};
	struct STrack
	{
		int m_FromTick = -1;
		SEndpoint m_From;
		SEndpoint m_To;
		bool m_Contact = false;
		float m_Intra = -1.0f;
		vec2 m_Position{};
		float m_AnchorIntra = -1.0f;
		SEndpoint m_Anchor;

		float Progress(float Intra) const { return (Intra - m_AnchorIntra) / (1.0f - m_AnchorIntra); }
		vec2 Velocity(float Intra) const
		{
			return m_AnchorIntra < 0.0f ? mix(m_From.m_Velocity, m_To.m_Velocity, Intra) :
						      mix(m_Anchor.m_Velocity, m_To.m_Velocity, Progress(Intra));
		}

		SSample Sample(int FromTick, bool Contact, bool Retarget, float Intra, vec2 Raw, SEndpoint From, SEndpoint To)
		{
			if(m_FromTick != FromTick || m_From != From || Intra < m_Intra)
				m_AnchorIntra = -1.0f;
			else if(m_To != To)
			{
				if(Retarget && (Contact || m_Contact) && m_Intra >= 0.0f && m_Intra < 1.0f &&
					length_squared(m_To.m_Position - To.m_Position) < CCharacterCore::PhysicalSize() * CCharacterCore::PhysicalSize())
				{
					// 重瞄也会改变漂移镜头与拖尾使用的速度。重新接续时保留上一帧实际可见的两个值。
					m_Anchor = {m_Position, Velocity(m_Intra)};
					m_AnchorIntra = m_Intra;
				}
				else
					m_AnchorIntra = -1.0f;
			}
			m_FromTick = FromTick;
			m_From = From;
			m_To = To;
			m_Contact = Contact;
			m_Intra = Intra;
			if(Intra >= 1.0f)
				m_AnchorIntra = -1.0f;
			if(m_AnchorIntra < 0.0f)
			{
				m_Position = Raw;
				return {Raw, std::nullopt};
			}
			m_Position = mix(m_Anchor.m_Position, To.m_Position, Progress(Intra));
			return {m_Position, Velocity(Intra)};
		}
	};

	STrack m_aTracks[2];
	int m_Tick = -1;
	int m_Local = -1;
	int m_Partner = -1;
	bool m_Contact = false;
	SStep m_Step;

public:
	void Reset()
	{
		m_Tick = -1;
		for(auto &Track : m_aTracks)
		{
			Track.m_FromTick = -1;
			Track.m_AnchorIntra = -1.0f;
		}
	}

	void Publish(int Tick, int Local, int Partner, bool Contact, const SStep &Step)
	{
		if(!Step.m_RegularFree || Local < 0 || Partner < 0 || Local == Partner)
		{
			Reset();
			return;
		}
		const bool SameTick = Tick == m_Tick;
		if(Local != m_Local || Partner != m_Partner || Tick < m_Tick || static_cast<int64_t>(Tick) > static_cast<int64_t>(m_Tick) + 1 ||
			(SameTick && (m_Step.m_Local != Step.m_Local || m_Step.m_Partner != Step.m_Partner)))
			Reset();
		m_Tick = Tick;
		m_Local = Local;
		m_Partner = Partner;
		m_Contact = Contact;
		m_Step = Step;
		if(!Step.m_PreviewFree)
		{
			// 下一段将碰墙或冻结，只停用该段。上一段仍可能在常规插值区间收尾。
			for(auto &Track : m_aTracks)
				if(Track.m_FromTick == Tick)
					Track.m_FromTick = -1;
		}
	}

	SSample Sample(int Id, bool Ahead, float Intra, vec2 Raw, const CNetObj_CharacterCore &From, const CNetObj_CharacterCore &To)
	{
		if(m_Tick < 0 || (Id != m_Local && Id != m_Partner))
			return {Raw, std::nullopt};
		auto &Track = m_aTracks[Id == m_Local ? 0 : 1];
		const int FromTick = m_Tick - int(!Ahead);
		if((Ahead && !m_Step.m_PreviewFree) || (!Ahead && (Track.m_FromTick != FromTick || Track.m_AnchorIntra < 0.0f)))
		{
			Track.m_FromTick = -1;
			return {Raw, std::nullopt};
		}
		return Track.Sample(FromTick, m_Contact, Ahead, Intra, Raw, SEndpoint::Read(From), SEndpoint::Read(To));
	}
};

#endif
