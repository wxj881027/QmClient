#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_TITLE_BADGE_MOTION_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_TITLE_BADGE_MOTION_H

#include "qm_title_appearance.h"

#include <cstdint>

class IGraphics;
class CUIRect;

inline constexpr double QM_TITLE_SWEEP_CYCLE_SEC = 240.0;
inline constexpr double QM_TITLE_SWEEP_DURATION_SEC = 0.78;

struct SQmTitleSweepSchedule
{
	std::array<double, 94> m_aStarts{};
	size_t m_Count = 0;
};

SQmTitleSweepSchedule QmTitleSweepSchedule(uint32_t Seed);
double QmTitleSweepProgress(double TimeSec, uint32_t Seed);
void QmDrawTitleBadgeSurface(IGraphics *pGraphics, const CUIRect &Rect, const SQmTitleAppearance &Appearance, float Alpha, double TimeSec);
void QmDrawTitleBadgeSweep(IGraphics *pGraphics, const CUIRect &Rect, const SQmTitleAppearance &Appearance, float Alpha, double TimeSec, uint32_t Seed);

#endif
