#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_WEAPON_ANIMATION_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_WEAPON_ANIMATION_H

#include "collision_position.h"

#include <base/math.h>

#include <game/gamecore.h>

#include <algorithm>
#include <cstdint>
#include <optional>

struct SQmWeaponReloadRotation
{
	bool m_Active = false;
	float m_Angle = 0.0f;
};

// 同一角色在大画面、小窗里共用这一帧的火光。暂停只保留同一武器、同一次开火的贴图。
class CQmMuzzleFrame
{
	uint64_t m_Frame = 0;
	int m_Weapon = -1;
	int m_AttackTick = 0;
	int m_Index = -1;

public:
	template<typename FChoose>
	int Sample(uint64_t Frame, int Weapon, std::optional<int> AttackTick, int Count, bool Paused, FChoose &&Choose)
	{
		if(Count <= 0)
			return -1;
		// 服务器暂停时仍每拍增加开火编号，调用方此时省略它。回放拖动则要识别不同的开火。
		if(m_Weapon != Weapon || (AttackTick && m_AttackTick != *AttackTick) || m_Index < 0 || m_Index >= Count || (!Paused && (!Frame || Frame != m_Frame)))
		{
			m_Weapon = Weapon;
			m_AttackTick = AttackTick.value_or(0);
			m_Index = Choose(Count);
		}
		m_Frame = Frame;
		return m_Index;
	}
};

struct SQmWeaponPhase
{
	float m_Distance = 0.0f;
	float m_Angle = 0.0f;
	vec2 Offset(vec2 Direction) const { return Direction * m_Distance; }
};

struct SQmWeaponAnimationState
{
	struct SObservation
	{
		int m_Weapon;
		int m_PreviousAttackTick;
		int m_AttackTick;
		double m_Clock;
		bool m_Paused;
		bool m_Predicted;
		bool m_AnimateSwitch;
	};

	int m_LastWeapon = -1;
	int m_AttackWeapon = -1;
	int m_AttackTuneZone = 0;
	bool m_PlayReload = false;
	bool m_FacingLeft = false;

	bool Observe(const SObservation &Observation)
	{
		const auto &[Weapon, PreviousAttackTick, AttackTick, Clock, Paused, Predicted, AnimateSwitch] = Observation;
		if(m_LastClock > Clock)
			*this = {};
		if(m_SwitchStart >= 0.0 && (Paused || m_WasPaused))
			m_SwitchStart += Clock - m_LastClock;
		m_LastClock = Clock;
		m_WasPaused = Paused;

		if(m_LastWeapon != Weapon)
		{
			m_SwitchStart = AnimateSwitch && !Paused && m_LastWeapon >= 0 ? Clock : -1.0;
			m_LastWeapon = Weapon;
			m_AttackWeapon = -1;
			m_PlayReload = false;
		}
		else if(!AnimateSwitch)
			m_SwitchStart = -1.0;

		if(m_ObservedAttackTick < 0)
			m_ObservedAttackTick = m_ReloadAttackTick = PreviousAttackTick;
		const int PreviousObservedTick = m_ObservedAttackTick;
		m_ObservedAttackTick = AttackTick;
		if(AttackTick == PreviousObservedTick)
			return false;
		if(Paused)
		{
			// 服务端暂停时同步推进攻击 tick，保持开火相位与选择结果。
			if(m_AttackWeapon >= 0)
				m_ReloadAttackTick += static_cast<int64_t>(AttackTick) - PreviousObservedTick;
			return false;
		}
		if(Predicted && m_AttackWeapon == Weapon && absolute(static_cast<int64_t>(AttackTick) - m_ReloadAttackTick) <= 1)
			return false;

		m_PlayReload = false;
		m_AttackWeapon = -1;
		if(AttackTick <= 0 || AttackTick < PreviousObservedTick)
			return false;
		m_AttackWeapon = Weapon;
		m_ReloadAttackTick = AttackTick;
		m_SwitchStart = -1.0;
		return true;
	}

	float SwitchProgress(float Duration) const
	{
		if(m_SwitchStart < 0.0)
			return 1.0f;
		return std::clamp(static_cast<float>(m_LastClock - m_SwitchStart) / Duration, 0.0f, 1.0f);
	}

	float ReloadElapsed(float ObservedElapsed, int TickSpeed) const
	{
		return std::max(0.0f, ObservedElapsed + static_cast<float>(m_ObservedAttackTick - m_ReloadAttackTick) / TickSpeed);
	}

private:
	int m_ObservedAttackTick = -1;
	int64_t m_ReloadAttackTick = -1;
	double m_LastClock = -1.0;
	double m_SwitchStart = -1.0;
	bool m_WasPaused = false;
};

// 切枪和换弹跟随角色。只缓存距离和角度，正身与残影分别按各自的朝向计算偏移。
class CQmWeaponAnimation
{
	SQmWeaponAnimationState m_State;
	SQmWeaponPhase m_Phase;
	uint64_t m_Frame = 0;
	int m_AttackTick = 0;

public:
	template<typename FResolve>
	SQmWeaponPhase Sample(uint64_t Frame, int Weapon, int AttackTick, FResolve &&Resolve)
	{
		if(!Frame || m_Frame != Frame || m_State.m_LastWeapon != Weapon || m_AttackTick != AttackTick)
		{
			m_Phase = Resolve(m_State);
			m_Frame = Frame;
			m_AttackTick = AttackTick;
		}
		return m_Phase;
	}
};

template<typename F>
inline int QmResolveWeaponAnimationTuneZone(bool HasExtendedData, int TuneZoneOverride, vec2 Position, F &&QueryTuneZone)
{
	if(HasExtendedData && TuneZoneOverride >= 0)
		return std::clamp(TuneZoneOverride, 0, NUM_TUNEZONES - 1);
	// 无法安全查图时用默认区，服务器显式覆盖仍有优先权。
	if(!QmCollision::CanRoundPosition(Position))
		return 0;
	return std::clamp(QueryTuneZone(Position), 0, NUM_TUNEZONES - 1);
}

inline bool QmWeaponReloadAnimationSelected(int Probability, float RandomValue)
{
	Probability = std::clamp(Probability, 0, 100);
	return Probability >= 100 || (Probability > 0 && RandomValue < Probability / 100.0f);
}

inline bool QmWeaponUsesReloadFlip(int Weapon)
{
	return Weapon == WEAPON_SHOTGUN || Weapon == WEAPON_GRENADE || Weapon == WEAPON_LASER;
}

inline int QmWeaponReloadTicks(float ReloadSeconds, int TickSpeed)
{
	return ReloadSeconds > 0.0f && TickSpeed > 0 ? (int)(ReloadSeconds * TickSpeed) : 0;
}

inline bool QmWeaponReloadAnimationEligible(float ReloadSeconds, float DefaultReloadSeconds, int TickSpeed)
{
	return ReloadSeconds >= 0.20f && DefaultReloadSeconds > 0.0f && ReloadSeconds < DefaultReloadSeconds * 1.5f && QmWeaponReloadTicks(ReloadSeconds, TickSpeed) >= 10;
}

inline float QmWeaponReloadDelaySeconds(const CTuningParams &Tuning, int Weapon)
{
	if(Weapon < WEAPON_HAMMER || Weapon > WEAPON_NINJA)
		return 0.0f;
	return Tuning.GetWeaponFireDelay(Weapon);
}

inline float QmWeaponFlipAngle(float Progress, bool FacingLeft)
{
	constexpr float aKeyframeProgress[] = {0.0f, 0.10f, 0.35f, 0.60f, 0.78f, 0.90f, 1.0f};
	constexpr float aKeyframeDegrees[] = {0.0f, -8.0f, 120.0f, 240.0f, 370.0f, 355.0f, 360.0f};

	Progress = std::clamp(Progress, 0.0f, 1.0f);
	float AngleDegrees = aKeyframeDegrees[0];
	for(int i = 1; i < 7; ++i)
	{
		if(Progress > aKeyframeProgress[i])
			continue;
		const float SegmentProgress = (Progress - aKeyframeProgress[i - 1]) / (aKeyframeProgress[i] - aKeyframeProgress[i - 1]);
		const float SmoothProgress = SegmentProgress * SegmentProgress * (3.0f - 2.0f * SegmentProgress);
		AngleDegrees = mix(aKeyframeDegrees[i - 1], aKeyframeDegrees[i], SmoothProgress);
		break;
	}

	const float Angle = AngleDegrees * pi / 180.0f;
	return FacingLeft ? -Angle : Angle;
}

inline SQmWeaponReloadRotation QmWeaponReloadRotation(float TimeSinceAttack, float ReloadSeconds, float DefaultReloadSeconds, int TickSpeed, bool FacingLeft)
{
	if(TimeSinceAttack < 0.0f || !QmWeaponReloadAnimationEligible(ReloadSeconds, DefaultReloadSeconds, TickSpeed))
		return {};

	const int ReloadTicks = QmWeaponReloadTicks(ReloadSeconds, TickSpeed);
	const float ReloadDuration = ReloadTicks / (float)TickSpeed;
	if(TimeSinceAttack >= ReloadDuration)
		return {};

	return {true, QmWeaponFlipAngle(TimeSinceAttack / ReloadDuration, FacingLeft)};
}

// Gores 模式自动切锤会让武器在锤子与原武器之间来回切换，每次都播放切换动画会很吵。
// 只有选项开启、Gores 武器循环确实接管了武器、且这次切换涉及锤子时才跳过动画。
inline bool QmShouldSkipGoresHammerSwitchAnimation(bool SuppressEnabled, bool GoresWeaponCycleActive, int PreviousWeapon, int CurrentWeapon)
{
	return SuppressEnabled && GoresWeaponCycleActive && (PreviousWeapon == WEAPON_HAMMER || CurrentWeapon == WEAPON_HAMMER);
}

#endif
