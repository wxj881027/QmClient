#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_DEVELOPER_BADGE_MOTION_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_DEVELOPER_BADGE_MOTION_H

#include <game/client/QmUi/UiTokens.h>

#include <cmath>

// 兔子在原有留白内轻跳，字标和胶囊始终不动。减少动效及关闭动效时保持静止。
inline float QmDeveloperBadgeIconOffset(double TimeSec, int MotionLevel)
{
	namespace Token = ui_token::developer_badge;
	if(MotionLevel < 2 || !std::isfinite(TimeSec))
		return 0.0f;
	double Phase = std::fmod(TimeSec, Token::PERIOD);
	if(Phase < 0.0)
		Phase += Token::PERIOD;
	if(Phase >= Token::HOP_SECONDS)
		return 0.0f;
	const float T = static_cast<float>(Phase / Token::HOP_SECONDS);
	const float Lift = 4.0f * T * (1.0f - T);
	return -Token::HOP_HEIGHT * Lift * Lift;
}

#endif
