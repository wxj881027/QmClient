#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_INPUT_STATE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_INPUT_STATE_H

#include <engine/shared/protocol.h>
#include <generated/protocol.h>

// 输入位图与按键边沿的纯判定。
//
// 服务器只把开火计数器的最低位当作「本 tick 是否按下」；按住键产生的
// 重复按下事件不能再加一，松开事件必须改变奇偶性。这里集中这两条规则，
// 供控制台按键计数、分身自动上锤与练习输入锁共用，避免各处各写一份
// 奇偶运算。

// 常规发包、帧间预览和分支模拟按同一组动作判定变化。准星坐标与玩家标志有各自的时序。
inline bool QmInputActionsChanged(const CNetObj_PlayerInput &Current, const CNetObj_PlayerInput &Previous)
{
	return Current.m_Direction != Previous.m_Direction || Current.m_Jump != Previous.m_Jump ||
	       Current.m_Hook != Previous.m_Hook || Current.m_Fire != Previous.m_Fire ||
	       Current.m_WantedWeapon != Previous.m_WantedWeapon || Current.m_NextWeapon != Previous.m_NextWeapon ||
	       Current.m_PrevWeapon != Previous.m_PrevWeapon;
}

// 偶数之后的第一次变化就是按下，奇数之后需要先松开。短按和回绕也必须能识别。
inline bool QmInputHasPress(int Previous, int Current)
{
	const unsigned Changes = (static_cast<unsigned>(Current) - static_cast<unsigned>(Previous)) & INPUT_STATE_MASK;
	return Changes > (static_cast<unsigned>(Previous) & 1u);
}

// 一次按键事件之后的输入计数器。PressedState 为 0 表示松开，1 表示按下；
// 只在奇偶性与事件不符时递增，最后截断到输入位图宽度。
inline int QmInputCounterAfterEvent(int CurrentState, int PressedState)
{
	if((CurrentState & 1) != PressedState)
		CurrentState++;
	return CurrentState & INPUT_STATE_MASK;
}

// 复制从上次采样开始的按键边沿。中途开启复制、退出上锤或切换主控时，
// 两边的按住位可能不同。分身已经松开就略过开头的松开，仍按住则先松再按。
// 没有新边沿时保留分身原状态，不把主号之前按下的键补发过去。
inline int QmCopyInputCounter(int Receiver, int Current, int Previous)
{
	const unsigned Changes = (static_cast<unsigned>(Current) - static_cast<unsigned>(Previous)) & INPUT_STATE_MASK;
	if(!Changes)
		return Receiver & INPUT_STATE_MASK;
	const unsigned Edges = Changes + (Receiver & 1u) - (Previous & 1u);
	// 一个包最多表示 63 次变化。如果补松开后恰好绕满一圈，保留可表示的
	// 最大完整按键数和最终按住位，避免整包被当成没有变化。
	const unsigned Representable = Edges > INPUT_STATE_MASK ? INPUT_STATE_MASK - 1 : Edges;
	return static_cast<int>((static_cast<unsigned>(Receiver) + Representable) & INPUT_STATE_MASK);
}

// 开火和两种滚轮切枪都使用循环计数。切换输入来源时必须一起移交，
// 把非零值直接清空会被服务器解释成跨越回绕点的多次按键。
struct SQmInputCounters
{
	int m_Fire = 0;
	int m_NextWeapon = 0;
	int m_PrevWeapon = 0;

	static SQmInputCounters From(const CNetObj_PlayerInput &Input)
	{
		return {Input.m_Fire & INPUT_STATE_MASK, Input.m_NextWeapon & INPUT_STATE_MASK, Input.m_PrevWeapon & INPUT_STATE_MASK};
	}

	SQmInputCounters Released() const
	{
		return {QmInputCounterAfterEvent(m_Fire, 0), QmInputCounterAfterEvent(m_NextWeapon, 0), QmInputCounterAfterEvent(m_PrevWeapon, 0)};
	}

	void Store(CNetObj_PlayerInput &Input) const
	{
		Input.m_Fire = m_Fire;
		Input.m_NextWeapon = m_NextWeapon;
		Input.m_PrevWeapon = m_PrevWeapon;
	}
};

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

#endif
