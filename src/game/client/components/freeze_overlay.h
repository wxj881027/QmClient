#ifndef GAME_CLIENT_COMPONENTS_FREEZE_OVERLAY_H
#define GAME_CLIENT_COMPONENTS_FREEZE_OVERLAY_H

#include <algorithm>
#include <cstdint>

struct SFreezeOverlay
{
	bool m_Bar;
	bool m_Stars;
};

constexpr SFreezeOverlay FreezeOverlay(int FreezeEnd, bool ShowProgress, bool ShowStars)
{
	// 深冻没有解冻截止时间，只能显示星星。
	return {ShowProgress && FreezeEnd > 0, ShowStars && FreezeEnd != 0};
}

constexpr float FreezeOverlayAlpha(float Alpha, bool InFreezeArea, int InsideOpacity)
{
	return InFreezeArea ? Alpha * std::clamp(InsideOpacity, 0, 100) / 100.0f : Alpha;
}

constexpr int64_t FreezeCountdownStars(int64_t RemainingTicks, int TickSpeed)
{
	return RemainingTicks > 0 ? (RemainingTicks - 1) / std::max(1, TickSpeed) + 1 : 0;
}

constexpr int64_t FreezeStarBurst(int FreezeEnd, int Tick, int TickSpeed)
{
	if(FreezeEnd < 0)
		return Tick / std::max(1, TickSpeed);
	const int64_t RemainingTicks = static_cast<int64_t>(FreezeEnd) - Tick;
	const int64_t Stars = FreezeCountdownStars(RemainingTicks, TickSpeed);
	return Stars > 0 ? FreezeEnd - (Stars - 1) * std::max(1, TickSpeed) : -1;
}

constexpr int FreezeStarAmount(int FreezeEnd, int64_t RemainingTicks, int TickSpeed)
{
	if(FreezeEnd < 0)
		return 3;
	return static_cast<int>(std::min<int64_t>(FreezeCountdownStars(RemainingTicks, TickSpeed), 3));
}

inline constexpr float FREEZE_STAR_BURST_DURATION = 0.75f;

#endif
