#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_PRACTICE_TICK_SHIFT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_PRACTICE_TICK_SHIFT_H

#include <game/client/prediction/tick_shift.h>

#include <cstdint>
#include <span>

class CGameWorld;

namespace QmPractice
{
	[[nodiscard]] bool ShiftWorldTicks(CGameWorld &World, int64_t Delta, std::span<int> LastAttackTicks, QmTickShift::EMode Mode);
	// 暂停时只向前平移；世界及其独立攻击历史全部可表示时才一起提交。
	[[nodiscard]] bool TryShiftTicks(CGameWorld &World, int64_t Delta, std::span<int> LastAttackTicks);
	// 分支入口、重开和重绑在待发布世界中使用；重绑可能需要把新快照移到较早的练习拍。
	[[nodiscard]] bool TrySetWorldTick(CGameWorld &World, int TargetTick);
}

#endif
