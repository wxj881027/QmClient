#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_DEVELOPER_BADGE_MOTION_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_DEVELOPER_BADGE_MOTION_H

#include <base/vmath.h>

#include <game/client/QmUi/UiTokens.h>

#include <cmath>

constexpr float QM_DEVELOPER_BADGE_WIDTH = 91.0f;
constexpr float QM_DEVELOPER_BADGE_HEIGHT = 24.0f;

struct SQmDeveloperBadgeMotion
{
	vec2 m_Center{0.0f, 0.0f};
	float m_Alpha = 0.0f;
};

inline SQmDeveloperBadgeMotion QmSampleDeveloperBadgeMotion(double TimeSec, int MotionLevel)
{
	namespace Token = ui_token::developer_badge;
	if(MotionLevel <= 0 || !std::isfinite(TimeSec))
		return {};
	double Phase = std::fmod(TimeSec, Token::PERIOD);
	if(Phase < 0.0)
		Phase += Token::PERIOD;
	if(Phase >= Token::SWEEP_SECONDS)
		return {};

	// 高光只沿斜分隔线移动。两端留出光芒半径，不穿过兔子和 Dev 字样。
	const float T = static_cast<float>(Phase / Token::SWEEP_SECONDS);
	const float Pulse = 4.0f * T * (1.0f - T);
	const float Progress = MotionLevel == 1 ? 0.5f : T * T * (3.0f - 2.0f * T);
	const float Y = mix(4.0f, 20.0f, Progress);
	return {{36.0f - (Y - 1.0f) * (5.0f / 22.0f), Y}, Pulse * Pulse * (MotionLevel == 1 ? 0.35f : 1.0f)};
}

#endif
