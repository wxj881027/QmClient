#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_PLAYER_POSE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_PLAYER_POSE_H

#include <generated/client_data.h>
#include <generated/protocol.h>

#include <game/client/animstate.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>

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
