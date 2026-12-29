#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_HUD_WEAPON_BAR_ANIM_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_HUD_WEAPON_BAR_ANIM_H

#include <generated/protocol.h>

#include <game/client/QmUi/QmAnimationBackend.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace qm_hud_weapon_bar
{
	constexpr float ACTIVE_SCALE = 1.2f;
	constexpr float INACTIVE_SCALE = 1.0f;
	constexpr float ACTIVE_ALPHA = 1.0f;
	constexpr float INACTIVE_ALPHA = 0.4f;
	constexpr float PICKUP_SCALE = 0.9f;
	constexpr float MAX_FRAME_DT = 0.1f;
	constexpr float SWITCH_IMPULSE = 17.0f;
	constexpr float REDUCED_IMPULSE_FACTOR = 0.65f;
	constexpr float MAX_SWITCH_SPEED = 18.0f;
	constexpr float MAX_SWITCH_SCALE = 1.4f;

	constexpr float SteadyScale(bool Active)
	{
		return Active ? ACTIVE_SCALE : INACTIVE_SCALE;
	}

	struct SWeaponTarget
	{
		bool m_Held = false;
		float m_PosX = 0.0f;
	};

	// 旧媒体面板和动画武器栏共用同一排布。首件武器补偿图像留白，后续只累计图标占宽。
	struct SLayout
	{
		std::array<SWeaponTarget, NUM_WEAPONS> m_aTargets{};
		float m_Right = 17.0f;

		template<typename TWeapons>
		static SLayout Build(const TWeapons &aWeapons)
		{
			constexpr float aWidth[NUM_WEAPONS] = {16, 12, 12, 12, 12, 12};
			constexpr float aInitialOffset[NUM_WEAPONS] = {-3, -4, -1, -1, -2, -4};
			SLayout Result;
			bool First = true;
			for(int Weapon = 0; Weapon < NUM_WEAPONS; ++Weapon)
			{
				if(!aWeapons[Weapon].m_Got)
					continue;
				if(First)
				{
					Result.m_Right += aInitialOffset[Weapon];
					First = false;
				}
				Result.m_aTargets[Weapon] = {true, Result.m_Right};
				Result.m_Right += aWidth[Weapon];
			}
			return Result;
		}
	};

	struct SWeaponSlot
	{
		float m_PosX = 0.0f;
		float m_Scale = INACTIVE_SCALE;
		float m_Alpha = 0.0f;
		float m_PosXVelocity = 0.0f;
		float m_ScaleVelocity = 0.0f;
		float m_AlphaVelocity = 0.0f;
		float m_TargetX = 0.0f;
		bool m_Held = false;
	};

	class CAnimation
	{
		std::array<SWeaponSlot, NUM_WEAPONS> m_aSlots{};
		int m_LastClientId = -1;
		int m_ActiveWeapon = -1;

		static SUiSpringConfig ResolveSpring(SUiSpringConfig Config, int MotionLevel, float RestEpsilon, float RestVelocity)
		{
			Config.m_RestEpsilon = RestEpsilon;
			Config.m_RestVelocity = RestVelocity;
			SUiAnimTransition Transition;
			Transition.m_Driver = EUiAnimDriver::SPRING;
			Transition.m_Spring = Config;
			return qm_animation::ApplyMotionLevel(Transition, MotionLevel).m_Spring;
		}

		static void Advance(float &Value, float &Velocity, float Target, const SUiSpringConfig &Config, float Dt)
		{
			if(Value == Target && Velocity == 0.0f)
				return;
			QmSpringAdvance(Value, Velocity, Target, Config, Dt);
			if(std::abs(Value - Target) <= Config.m_RestEpsilon && std::abs(Velocity) <= Config.m_RestVelocity)
			{
				Value = Target;
				Velocity = 0.0f;
			}
		}

		static void ApplySwitchImpulse(SWeaponSlot &Slot, int MotionLevel)
		{
			const float Impulse = MotionLevel == 1 ? SWITCH_IMPULSE * REDUCED_IMPULSE_FACTOR : SWITCH_IMPULSE;
			// 越接近峰值，可追加的速度越小。保留切换前的轨道速度。
			const float Headroom = std::clamp((MAX_SWITCH_SCALE - Slot.m_Scale) / (MAX_SWITCH_SCALE - INACTIVE_SCALE), 0.0f, 1.0f);
			const float SpeedRoom = std::max(0.0f, MAX_SWITCH_SPEED * Headroom - Slot.m_ScaleVelocity);
			Slot.m_ScaleVelocity += std::min(Impulse, SpeedRoom);
		}

	public:
		void Reset()
		{
			*this = {};
		}

		int ActiveWeapon() const { return m_ActiveWeapon; }
		const SWeaponSlot &Slot(int Weapon) const { return m_aSlots[Weapon]; }

		void Update(int ClientId, int ActiveWeapon, const std::array<SWeaponTarget, NUM_WEAPONS> &aTargets, int MotionLevel, float Dt)
		{
			if(ActiveWeapon < 0 || ActiveWeapon >= NUM_WEAPONS || !aTargets[ActiveWeapon].m_Held)
				ActiveWeapon = -1;
			MotionLevel = qm_animation::NormalizeMotionLevel(MotionLevel);
			const bool Snap = MotionLevel == 0 || m_LastClientId < 0 || m_LastClientId != ClientId;
			Dt = std::clamp(Dt, 0.0f, MAX_FRAME_DT);

			const SUiSpringConfig ScaleSpring = ResolveSpring(SUiSpringConfig::FromResponse(0.20f, 0.68f), MotionLevel, 0.002f, 0.05f);
			const SUiSpringConfig AlphaSpring = ResolveSpring(SUiSpringConfig::FromResponse(0.20f, 1.0f), MotionLevel, 0.002f, 0.05f);
			const SUiSpringConfig PositionSpring = ResolveSpring(SUiSpringConfig::FromResponse(0.22f, 1.0f), MotionLevel, 0.05f, 0.5f);
			for(int Weapon = 0; Weapon < NUM_WEAPONS; ++Weapon)
			{
				const auto &Target = aTargets[Weapon];
				auto &Slot = m_aSlots[Weapon];
				const bool Active = Weapon == ActiveWeapon;
				const float TargetScale = SteadyScale(Active);
				const float TargetAlpha = Target.m_Held ? (Active ? ACTIVE_ALPHA : INACTIVE_ALPHA) : 0.0f;
				if(Snap)
				{
					Slot = {};
					if(Target.m_Held)
					{
						Slot.m_PosX = Slot.m_TargetX = Target.m_PosX;
						Slot.m_Scale = TargetScale;
						Slot.m_Alpha = TargetAlpha;
						Slot.m_Held = true;
					}
					continue;
				}
				if(Target.m_Held)
				{
					if(!Slot.m_Held && Slot.m_Alpha == 0.0f)
					{
						Slot.m_PosX = Target.m_PosX;
						Slot.m_Scale = PICKUP_SCALE;
					}
					Slot.m_TargetX = Target.m_PosX;
				}
				Slot.m_Held = Target.m_Held;
				if(!Slot.m_Held && Slot.m_Alpha == 0.0f)
				{
					Slot = {};
					continue;
				}

				if(Active && ActiveWeapon != m_ActiveWeapon)
					ApplySwitchImpulse(Slot, MotionLevel);
				Advance(Slot.m_PosX, Slot.m_PosXVelocity, Slot.m_TargetX, PositionSpring, Dt);
				Advance(Slot.m_Scale, Slot.m_ScaleVelocity, TargetScale, ScaleSpring, Dt);
				Advance(Slot.m_Alpha, Slot.m_AlphaVelocity, TargetAlpha, AlphaSpring, Dt);
				Slot.m_Alpha = std::clamp(Slot.m_Alpha, 0.0f, 1.0f);
				if(!Slot.m_Held && Slot.m_Alpha == 0.0f)
					Slot = {};
			}

			m_LastClientId = ClientId;
			m_ActiveWeapon = ActiveWeapon;
		}
	};
} // namespace qm_hud_weapon_bar

#endif
