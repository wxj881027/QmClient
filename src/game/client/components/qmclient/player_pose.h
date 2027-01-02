#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_PLAYER_POSE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_PLAYER_POSE_H

#include <base/vmath.h>

#include <generated/client_data.h>
#include <generated/protocol.h>

#include <game/client/animstate.h>
#include <game/client/components/qmclient/collision_position.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <numbers>

// 主视图推进特效；小窗可以绘制同一枪口，不再发射粒子。位置对照残影只画装备。
enum class EQmPlayerView
{
	MAIN,
	INSET,
	GHOST,
};

struct SQmPlayerEffects
{
	bool m_Emit;
	bool m_Muzzle;
	bool m_LocalWeapon;

	static constexpr SQmPlayerEffects ForView(EQmPlayerView View, bool Local, bool HideMuzzle)
	{
		const bool Main = View == EQmPlayerView::MAIN;
		return {Main, View != EQmPlayerView::GHOST && !HideMuzzle, Main && Local};
	}
};

// 快照脚下的静态地面只在端点或碰撞图变化时重取。移动四边形与连续插值的
// 脚底位置各有自己的时钟，不能沿用上一次静态检查的结果。
class CQmPlayerGround
{
	uint64_t m_Revision = 0;
	ivec2 m_Center{};
	bool m_InAir = true;

public:
	template<typename TCollision>
	bool InAir(const TCollision *pMap, const CNetObj_Character &Player)
	{
		if(!pMap)
			return true;
		const ivec2 Center(Player.m_X, Player.m_Y);
		const uint64_t Revision = pMap->QmAxiomQuadCollisionEnabled() ? 0 : pMap->PredictionRevision();
		if(Revision != 0 && Revision == m_Revision && Center == m_Center)
			return m_InAir;
		const auto Sample = QmCollision::OffsetSnapshotPosition(Center, ivec2(0, 16));
		m_InAir = !Sample || !pMap->CheckPoint(*Sample);
		m_Center = Center;
		m_Revision = Revision;
		return m_InAir;
	}
};

// 速度以每个游戏 Tick 的位移表示。只累计本帧经过的游戏时间，
// 主画面和小窗无论先画哪一份，同一帧都只能滚动一次。
class CQmVolleyBallRotation
{
	uint64_t m_Frame = 0;
	double m_Angle = 0.0;

public:
	float Sample(uint64_t Frame, float DeltaSeconds, int TickSpeed, float VelocityX)
	{
		if(Frame != m_Frame)
		{
			m_Frame = Frame;
			if(DeltaSeconds > 0.0f && TickSpeed > 0 && std::isfinite(DeltaSeconds) && std::isfinite(VelocityX))
			{
				constexpr double Turn = 2.0 * std::numbers::pi;
				const double Distance = double(VelocityX) * TickSpeed * DeltaSeconds;
				m_Angle = std::fmod(m_Angle + Distance / 64.0, Turn);
				if(m_Angle < 0.0)
					m_Angle += Turn;
			}
		}
		return static_cast<float>(m_Angle);
	}
};

// 角色、武器、钩线和小窗均在各自的输入或插值之后取样。两种来源可以交替：
// 扩展快照给出目标坐标，普通快照直接给出角度。不能用帧号代替实时输入。
class CQmPlayerAim
{
	vec2 m_Target{0.f, 0.f};
	float m_TargetAngle = 0.f;
	float m_DirectionAngle = 0.f;
	vec2 m_Direction{1.f, 0.f};

	static bool Same(float A, float B)
	{
		return std::bit_cast<uint32_t>(A) == std::bit_cast<uint32_t>(B);
	}

public:
	float TargetAngle(vec2 Target)
	{
		if(!Same(Target.x, m_Target.x) || !Same(Target.y, m_Target.y))
		{
			m_Target = Target;
			m_TargetAngle = angle(Target);
		}
		return m_TargetAngle;
	}

	vec2 Direction(float Angle)
	{
		if(!Same(Angle, m_DirectionAngle))
		{
			m_DirectionAngle = Angle;
			m_Direction = direction(Angle);
		}
		return m_Direction;
	}
};

// 姿势只取决于动作、步伐位置与挥动相位，和视口、皮肤、武器特效的推进无关。
// 正身和预测残影各保留最近一次求值，静止或腾空时不计算步伐。
class CQmPlayerPose
{
	struct SKey
	{
		int m_Motion = -1;
		int m_Swing = -1;
		float m_StrideX = 0.0f;
		float m_SwingTime = 0.0f;

		bool operator==(const SKey &Other) const
		{
			return m_Motion == Other.m_Motion && m_Swing == Other.m_Swing &&
			       std::bit_cast<uint32_t>(m_StrideX) == std::bit_cast<uint32_t>(Other.m_StrideX) &&
			       std::bit_cast<uint32_t>(m_SwingTime) == std::bit_cast<uint32_t>(Other.m_SwingTime);
		}
	};

	SKey m_Key;
	CAnimState m_State{};

public:
	static constexpr float HAMMER_TIME_SCALE = 5.0f;

	bool Sitting() const { return m_Key.m_Motion == ANIM_SIT_LEFT || m_Key.m_Motion == ANIM_SIT_RIGHT; }
	float HammerPhase() const { return m_Key.m_Swing == ANIM_HAMMER_SWING ? m_Key.m_SwingTime : -1.f; }

	const CAnimState &Sample(const CNetObj_Character &Player, float PositionX, float DirectionX, bool InAir, bool Inactive, bool WantOtherDir, float AttackTime)
	{
		SKey Key;
		if(InAir)
			Key.m_Motion = ANIM_INAIR;
		else if(Player.m_VelX >= -1 && Player.m_VelX <= 1)
			Key.m_Motion = Inactive ? (DirectionX < 0.0f ? ANIM_SIT_LEFT : ANIM_SIT_RIGHT) : ANIM_IDLE;
		else if(WantOtherDir)
			Key.m_Motion = ANIM_BASE;
		else
		{
			const bool Running = Player.m_VelX >= 5000 || Player.m_VelX <= -5000;
			Key.m_Motion = Running ? (Player.m_VelX < 0 ? ANIM_RUN_LEFT : ANIM_RUN_RIGHT) : ANIM_WALK;
			Key.m_StrideX = PositionX;
		}

		if(Player.m_Weapon == WEAPON_HAMMER)
		{
			Key.m_Swing = ANIM_HAMMER_SWING;
			Key.m_SwingTime = std::clamp(AttackTime * HAMMER_TIME_SCALE, 0.0f, 1.0f);
		}
		else if(Player.m_Weapon == WEAPON_NINJA)
		{
			Key.m_Swing = ANIM_NINJA_SWING;
			Key.m_SwingTime = std::clamp(AttackTime * 2.0f, 0.0f, 1.0f);
		}
		if(m_Key == Key)
			return m_State;

		m_State.Set(&g_pData->m_aAnimations[ANIM_BASE], 0.0f);
		if(Key.m_Motion != ANIM_BASE)
		{
			float Phase = 0.0f;
			if(Key.m_Motion == ANIM_WALK || Key.m_Motion == ANIM_RUN_LEFT || Key.m_Motion == ANIM_RUN_RIGHT)
			{
				const float Stride = Key.m_Motion == ANIM_WALK ? 100.0f : 200.0f;
				Phase = std::fmod(PositionX, Stride) / Stride;
				if(Phase < 0.0f)
					Phase += 1.0f;
			}
			m_State.Add(&g_pData->m_aAnimations[Key.m_Motion], Phase, 1.0f);
		}
		if(Key.m_Swing >= 0)
			m_State.Add(&g_pData->m_aAnimations[Key.m_Swing], Key.m_SwingTime, 1.0f);
		m_Key = Key;
		return m_State;
	}
};

#endif
