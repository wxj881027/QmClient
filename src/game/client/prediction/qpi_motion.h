#ifndef GAME_CLIENT_PREDICTION_QPI_MOTION_H
#define GAME_CLIENT_PREDICTION_QPI_MOTION_H

#include <base/math.h>

#include <generated/protocol.h>

#include <game/gamecore.h>

#include <cstdint>

// 同一拍内松键或反打会重新计算整个预览。从已画出的位置接向新的刹车终点，
// 只重排这一段的剩余路程。下一拍没有残余偏移，发包、物理和瞄准都不使用这里的结果。
class CQpiMotion
{
	struct SSegment
	{
		int m_Tick = -1;
		int m_Owner = -1;
		int m_StartX = 0;
		int m_Y = 0;
		int m_VelX = 0;
		int m_Jumped = 0;
		int m_EndX = 0;
		int m_Direction = 0;

		bool SameOrigin(const SSegment &Other) const
		{
			return m_Tick == Other.m_Tick && m_Owner == Other.m_Owner && m_StartX == Other.m_StartX &&
			       m_Y == Other.m_Y && m_VelX == Other.m_VelX && m_Jumped == Other.m_Jumped;
		}
	};
	SSegment m_Last;
	float m_LastIntra = -1.0f;
	float m_LastX = 0.0f;
	float m_AnchorIntra = -1.0f;
	float m_AnchorX = 0.0f;

public:
	void Reset()
	{
		m_Last.m_Tick = -1;
		m_LastIntra = -1.0f;
		m_AnchorIntra = -1.0f;
	}

	void Publish(int Tick, int Owner, const CNetObj_CharacterCore &From, const CNetObj_CharacterCore &To)
	{
		// 只允许未改变高度的自由移动。撞墙、传送、钩子和换向后已实际倒退的角色直接服从物理。
		const int64_t Step = int64_t(To.m_X) - From.m_X;
		if(From.m_Y != To.m_Y || From.m_VelY != 0 || To.m_VelY != 0 ||
			From.m_HookState != HOOK_IDLE || To.m_HookState != HOOK_IDLE ||
			From.m_Jumped != To.m_Jumped || Step == 0 || absolute(Step) >= int64_t(CCharacterCore::PhysicalSize()) ||
			absolute(Step * 256 - To.m_VelX) > 128)
		{
			Reset();
			return;
		}

		const SSegment Next{Tick, Owner, From.m_X, From.m_Y, From.m_VelX, From.m_Jumped, To.m_X, To.m_Direction};
		if(!Next.SameOrigin(m_Last))
			Reset();
		else if(Next.m_EndX != m_Last.m_EndX || Next.m_Direction != m_Last.m_Direction)
		{
			const int64_t Before = int64_t(m_Last.m_EndX) - From.m_X;
			const bool Braking = m_Last.m_Direction != 0 && m_Last.m_Direction != Next.m_Direction &&
					     Before * m_Last.m_Direction > 0 && Step * m_Last.m_Direction > 0 && absolute(Step) < absolute(Before);
			m_AnchorIntra = Braking ? m_LastIntra : -1.0f;
			m_AnchorX = m_LastX;
		}
		m_Last = Next;
	}

	float Sample(float Intra, float Raw)
	{
		if(Intra < m_LastIntra || !(Intra >= 0.0f && Intra < 1.0f))
			Reset();
		if(m_Last.m_Tick < 0)
			return Raw;
		m_LastIntra = Intra;
		// 使用固定的起止点，插入额外渲染帧不会改变同一时刻的结果。
		m_LastX = m_AnchorIntra >= 0.0f ? mix(m_AnchorX, float(m_Last.m_EndX), (Intra - m_AnchorIntra) / (1.0f - m_AnchorIntra)) : Raw;
		return m_LastX;
	}
};

#endif
