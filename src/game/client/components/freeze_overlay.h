#ifndef GAME_CLIENT_COMPONENTS_FREEZE_OVERLAY_H
#define GAME_CLIENT_COMPONENTS_FREEZE_OVERLAY_H

#include <algorithm>
#include <cstdint>

enum class EFreezeOverlay
{
	NONE,
	BAR,
	STARS,
};

constexpr EFreezeOverlay FreezeOverlay(int FreezeEnd, bool ShowProgress, bool UseStars)
{
	if(FreezeEnd <= 0 || !ShowProgress)
		return EFreezeOverlay::NONE;
	return UseStars ? EFreezeOverlay::STARS : EFreezeOverlay::BAR;
}

constexpr float FreezeOverlayAlpha(float Alpha, bool InFreezeArea, int InsideOpacity)
{
	return InFreezeArea ? Alpha * std::clamp(InsideOpacity, 0, 100) / 100.0f : Alpha;
}

constexpr int64_t FreezeCountdownStars(int64_t RemainingTicks, int TickSpeed)
{
	return RemainingTicks > 0 ? (RemainingTicks - 1) / std::max(1, TickSpeed) + 1 : 0;
}

inline constexpr float FREEZE_STAR_BURST_DURATION = 0.75f;

#endif
