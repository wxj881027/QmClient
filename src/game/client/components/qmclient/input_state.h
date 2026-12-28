#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_INPUT_STATE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_INPUT_STATE_H

#include <engine/shared/protocol.h>
#include <generated/protocol.h>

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
		uint64_t m_aOwners[WORDS]{};
		int m_NewestTick = -1;
	};
	// 索引连续存放。没有新输入的 tick 无需访问上一圈的消息数组。
	SSlot m_aSlots[HISTORY_SIZE];
	CNetMsg_Sv_PreInput m_aaInputs[HISTORY_SIZE][MAX_CLIENTS];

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
		if(pReplacedTick)
			*pReplacedTick = (Slot.m_aOwners[Id / WORD_BITS] & Mask) ? m_aaInputs[Index][Id].m_IntendedTick : -1;
		m_aaInputs[Index][Id] = Input;
		if(Input.m_IntendedTick > Slot.m_NewestTick)
			Slot.m_NewestTick = Input.m_IntendedTick;
		Slot.m_aOwners[Id / WORD_BITS] |= Mask;
		return true;
	}

	void ResetClient(int Id)
	{
		if(Id < 0 || Id >= MAX_CLIENTS)
			return;
		for(auto &Slot : m_aSlots)
			Slot.m_aOwners[Id / WORD_BITS] &= ~(uint64_t{1} << (Id % WORD_BITS));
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
		for(int Word = 0; Word < WORDS; ++Word)
		{
			for(uint64_t Owners = Slot.m_aOwners[Word]; Owners; Owners &= Owners - 1)
			{
				const int Id = Word * WORD_BITS + std::countr_zero(Owners);
				const auto &Input = m_aaInputs[Index][Id];
				if(Input.m_IntendedTick == Tick)
					Visit(Input);
			}
		}
	}
};

#endif
