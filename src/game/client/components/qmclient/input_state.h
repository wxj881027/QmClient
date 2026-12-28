#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_INPUT_STATE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_INPUT_STATE_H

#include <engine/shared/protocol.h>
#include <generated/protocol.h>

#include <array>
#include <bit>
#include <cstdint>

// 输入位图与按键边沿的纯判定。
//
// 服务器只把开火计数器的最低位当作「本 tick 是否按下」；按住键产生的
// 重复按下事件不能再加一，松开事件必须改变奇偶性。这里集中这两条规则，
// 供控制台按键计数、分身自动上锤与练习输入锁共用，避免各处各写一份
// 奇偶运算。

// 一次按键事件之后的输入计数器。PressedState 为 0 表示松开，1 表示按下；
// 只在奇偶性与事件不符时递增，最后截断到输入位图宽度。
inline int QmInputCounterAfterEvent(int CurrentState, int PressedState)
{
	if((CurrentState & 1) != PressedState)
		CurrentState++;
	return CurrentState & INPUT_STATE_MASK;
}

// 生成「本 tick 按下」的计数器：保证为奇数并与旧值不同。
inline int QmPressedFireState(int FireState)
{
	return (FireState + 1) | 1;
}

// 生成「本 tick 松开」的计数器：保证为偶数；原本已松开时保持不变。
inline int QmReleasedFireState(int FireState)
{
	return (FireState + 1) & ~1;
}

// 按 tick 聚合各玩家的预输入。每位玩家独立覆盖自己的环槽，不能因为
// 某个玩家发来了下一圈的输入就丢掉同槽其他玩家尚未消费的记录。
class CQmPreInputHistory
{
	static constexpr int HISTORY_SIZE = 200;
	static constexpr int WORD_BITS = 64;
	static constexpr int WORDS = (MAX_CLIENTS + WORD_BITS - 1) / WORD_BITS;
	struct SSlot
	{
		std::array<uint64_t, WORDS> m_aOwners{};
		std::array<uint64_t, WORDS> m_aNewestOwners{};
		int m_NewestTick = -1;
	};
	struct SInput
	{
		int m_IntendedTick;
		CNetObj_PlayerInput m_Data;
	};
	// 索引连续存放。没有新输入的 tick 无需访问上一圈的消息数组。
	SSlot m_aSlots[HISTORY_SIZE];
	SInput m_aaInputs[HISTORY_SIZE][MAX_CLIENTS];

public:
	bool Store(const CNetMsg_Sv_PreInput &Input, int *pReplacedTick = nullptr)
	{
		const int Id = Input.m_Owner;
		if(Id < 0 || Id >= MAX_CLIENTS || Input.m_IntendedTick < 0)
			return false;
		const int Index = Input.m_IntendedTick % HISTORY_SIZE;
		SSlot &Slot = m_aSlots[Index];
		// 同一槽位的其他玩家仍保留各自的 tick。只报告这个玩家被替换的记录。
		const uint64_t Mask = uint64_t{1} << (Id % WORD_BITS);
		SInput &Saved = m_aaInputs[Index][Id];
		if(pReplacedTick)
			*pReplacedTick = (Slot.m_aOwners[Id / WORD_BITS] & Mask) ? Saved.m_IntendedTick : -1;

		// 在收包时转换一次。玩家 ID 由槽位给出，协议没有提供的玩家标志始终为零。
		Saved.m_IntendedTick = Input.m_IntendedTick;
		Saved.m_Data.m_Direction = Input.m_Direction;
		Saved.m_Data.m_TargetX = Input.m_TargetX;
		Saved.m_Data.m_TargetY = Input.m_TargetY;
		Saved.m_Data.m_Jump = Input.m_Jump;
		Saved.m_Data.m_Fire = Input.m_Fire;
		Saved.m_Data.m_Hook = Input.m_Hook;
		Saved.m_Data.m_PlayerFlags = 0;
		Saved.m_Data.m_WantedWeapon = Input.m_WantedWeapon;
		Saved.m_Data.m_NextWeapon = Input.m_NextWeapon;
		Saved.m_Data.m_PrevWeapon = Input.m_PrevWeapon;

		// 热路径只访问当前圈到达的玩家。乱序旧包覆盖该玩家时同步撤销当前圈的登记，
		// 其他圈仍按各自的完整 tick 回放。
		if(Input.m_IntendedTick > Slot.m_NewestTick)
		{
			Slot.m_NewestTick = Input.m_IntendedTick;
			Slot.m_aNewestOwners = {};
		}
		if(Input.m_IntendedTick == Slot.m_NewestTick)
			Slot.m_aNewestOwners[Id / WORD_BITS] |= Mask;
		else
			Slot.m_aNewestOwners[Id / WORD_BITS] &= ~Mask;
		Slot.m_aOwners[Id / WORD_BITS] |= Mask;
		return true;
	}

	void ResetClient(int Id)
	{
		if(Id < 0 || Id >= MAX_CLIENTS)
			return;
		const uint64_t Keep = ~(uint64_t{1} << (Id % WORD_BITS));
		for(auto &Slot : m_aSlots)
		{
			Slot.m_aOwners[Id / WORD_BITS] &= Keep;
			Slot.m_aNewestOwners[Id / WORD_BITS] &= Keep;
		}
	}

	void Reset()
	{
		for(auto &Slot : m_aSlots)
			Slot = {};
	}

	// 两次输入阶段和回滚重算均按原先的玩家编号升序读取，不消费记录。
	template<typename F>
	void ForEach(int Tick, F &&Visit) const
	{
		if(Tick < 0)
			return;
		const int Index = Tick % HISTORY_SIZE;
		const SSlot &Slot = m_aSlots[Index];
		if(Tick > Slot.m_NewestTick)
			return;
		const auto &aOwners = Tick == Slot.m_NewestTick ? Slot.m_aNewestOwners : Slot.m_aOwners;
		for(int Word = 0; Word < WORDS; ++Word)
		{
			for(uint64_t Owners = aOwners[Word]; Owners; Owners &= Owners - 1)
			{
				const int Id = Word * WORD_BITS + std::countr_zero(Owners);
				const auto &Input = m_aaInputs[Index][Id];
				if(Input.m_IntendedTick == Tick)
					Visit(Id, Input.m_Data);
			}
		}
	}
};

#endif
