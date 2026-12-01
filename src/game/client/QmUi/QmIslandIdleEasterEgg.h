#ifndef GAME_CLIENT_QMUI_QMISLANDIDLEEASTEREGG_H
#define GAME_CLIENT_QMUI_QMISLANDIDLEEASTEREGG_H

#include "UiTokens.h"

class IGraphics;

class CQmIslandIdleEasterEgg
{
public:
	enum class EKind
	{
		NONE,
		LIQUID_DRIP,
		DOZE_ZZZ
	};

private:
	EKind m_Kind = EKind::NONE;
	double m_IdleSeconds = 0.0;
	float m_Cooldown = -1.0f;
	float m_Elapsed = 0.0f;
	float m_ReturnSeconds = 0.0f;
	float m_Extension = 1.0f;
	float m_ReturnVelocity = 0.0f;
	bool m_Returning = false;

	float Duration() const
	{
		switch(m_Kind)
		{
		case EKind::LIQUID_DRIP: return 3.6f;
		case EKind::DOZE_ZZZ: return 5.6f;
		default: return 0.0f;
		}
	}

public:
	EKind Kind() const { return m_Kind; }
	bool Returning() const { return m_Returning; }
	float RecoveryAlpha() const
	{
		const float T = std::clamp(m_ReturnSeconds / 0.45f, 0.0f, 1.0f);
		return 1.0f - T * T * (3.0f - 2.0f * T);
	}
	float Extension() const { return m_Kind == EKind::NONE ? 0.0f : m_Extension; }
	double IdleSeconds() const { return m_IdleSeconds; }
	bool NeedsRandom(float Dt, bool ServerAfk) const
	{
		return m_Kind == EKind::NONE && (ServerAfk || m_IdleSeconds + Dt >= ui_token::island_idle::IDLE_THRESHOLD_SECONDS) && m_Cooldown <= Dt;
	}

	void Update(bool Eligible, bool PlayerActive, bool ServerAfk, float Dt, int MotionLevel, float RandomRoll, float RandomChoice)
	{
		if(MotionLevel <= 0)
		{
			*this = {};
			return;
		}
		Dt = std::clamp(Dt, 0.0f, 0.1f);
		const float StandbyDt = ServerAfk ? Dt : std::max(0.0f, Dt - static_cast<float>(ui_token::island_idle::IDLE_THRESHOLD_SECONDS - m_IdleSeconds));
		if(PlayerActive || !Eligible)
		{
			m_IdleSeconds = 0.0;
			m_Cooldown = -1.0f;
			m_Returning = m_Kind != EKind::NONE;
		}
		else
			m_IdleSeconds = std::min(m_IdleSeconds + Dt, double(ui_token::island_idle::IDLE_THRESHOLD_SECONDS));

		if(m_Kind != EKind::NONE)
		{
			// 复原时原姿势继续推进，第一帧仍承接抛落或呼吸的速度。
			m_Elapsed = std::min(m_Elapsed + Dt, Duration());
			if(m_Returning)
			{
				m_ReturnSeconds += Dt;
				QmSpringAdvance(m_Extension, m_ReturnVelocity, 0.0f, SUiSpringConfig::FromResponse(0.38f, 0.82f), Dt);
			}
			if(m_Returning ? m_ReturnSeconds >= 0.45f : m_Elapsed >= Duration())
			{
				m_Kind = EKind::NONE;
				m_Cooldown = -1.0f;
				m_Returning = false;
			}
			return;
		}
		if(!Eligible || PlayerActive || (!ServerAfk && m_IdleSeconds < ui_token::island_idle::IDLE_THRESHOLD_SECONDS))
			return;
		if(m_Cooldown < 0.0f)
			m_Cooldown = mix(18.0f, 30.0f, RandomChoice);
		m_Cooldown -= StandbyDt;
		if(m_Cooldown > 0.0f)
			return;
		m_Cooldown = -1.0f;
		if(RandomRoll >= 0.42f)
			return;
		m_Kind = RandomChoice < 0.5f ? EKind::LIQUID_DRIP : EKind::DOZE_ZZZ;
		m_Elapsed = m_ReturnSeconds = m_ReturnVelocity = 0.0f;
		m_Extension = 1.0f;
	}

	float ShellScaleOffset() const
	{
		if(m_Kind == EKind::DOZE_ZZZ)
			return 0.018f * std::sin(m_Elapsed * 2.0f * pi / 2.8f) * std::sin(pi * m_Elapsed / Duration()) * m_Extension;
		if(m_Kind == EKind::LIQUID_DRIP && m_Elapsed > 1.1f)
		{
			const float T = m_Elapsed - 1.1f;
			return 0.018f * std::exp(-10.0f * T) * std::sin(23.0f * T) * m_Extension;
		}
		return 0.0f;
	}

	void RenderOverlay(IGraphics &Graphics, const CUIRect &Shell, ColorRGBA Background, float Alpha) const;
};

#endif
