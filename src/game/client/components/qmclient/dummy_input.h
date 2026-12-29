#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_DUMMY_INPUT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_DUMMY_INPUT_H

#include <generated/protocol.h>

#include <game/client/components/qmclient/input_state.h>

// 分身切换与分身自动上锤的纯判定。
//
// 切换时新受控连接必须继承旧分身的开火位图：否则按住的开火键会在切换
// 瞬间丢失按下状态，玩家要再按一次才能继续开火。自动上锤按固定节拍刷新
// 并按同一份输入重发若干包，单个非关键包丢失时不能吞锤。
// CGameClient 只负责把这里的判定结果写入输入缓冲并发送。

// 输入的复制规则只在这里决定。实体键供切换主控时继承，采样值供预览和本拍发包。
// 短按只覆盖本拍，不把已经松开的按钮写回分身实体键。
struct SDummyInputRoute
{
	bool m_Copy;
	bool m_Control;
	int m_Jump;
	int m_Fire;
	int m_Hook;

	bool Active() const { return m_Copy || m_Control; }

	// 返回独立控制的按钮是否发生变化。普通复制移动仍由主号发包节拍驱动。
	[[nodiscard]] bool Apply(CNetObj_PlayerInput &Dummy, const CNetObj_PlayerInput &Physical, const CNetObj_PlayerInput &Sample, const CNetObj_PlayerInput &Last) const
	{
		const int OldJump = Dummy.m_Jump;
		const int OldFire = Dummy.m_Fire;
		const int OldHook = Dummy.m_Hook;
		if(m_Copy)
		{
			Dummy.m_Direction = Physical.m_Direction;
			Dummy.m_PlayerFlags = Sample.m_PlayerFlags;
			Dummy.m_TargetX = Sample.m_TargetX;
			Dummy.m_TargetY = Sample.m_TargetY;
			Dummy.m_WantedWeapon = Sample.m_WantedWeapon;
			Dummy.m_NextWeapon += Sample.m_NextWeapon - Last.m_NextWeapon;
			Dummy.m_PrevWeapon += Sample.m_PrevWeapon - Last.m_PrevWeapon;
			if(!m_Control)
			{
				Dummy.m_Hook = Physical.m_Hook;
				Dummy.m_Jump = Physical.m_Jump;
				Dummy.m_Fire += Sample.m_Fire - Last.m_Fire;
			}
		}
		if(!m_Control)
			return false;

		Dummy.m_Jump = m_Jump;
		Dummy.m_Hook = m_Hook;
		if(m_Fire)
			Dummy.m_Fire = m_Fire;
		else if((Dummy.m_Fire & 1) != 0)
			++Dummy.m_Fire;
		return OldJump != Dummy.m_Jump || OldFire != Dummy.m_Fire || OldHook != Dummy.m_Hook;
	}

	CNetObj_PlayerInput Preview(CNetObj_PlayerInput Dummy, const CNetObj_PlayerInput &Sample, const CNetObj_PlayerInput &Last) const
	{
		// 预览不修改计数器或消费输入队列。主号已经解析过短按，直接把本拍的最终按钮交给副本。
		(void)Apply(Dummy, Sample, Sample, Last);
		return Dummy;
	}

	// 复制瞄准时，分身可以在主号不按键时单独甩钩或出锤。首次采样完成后
	// 单纯移动准星不改变已飞出的钩子，也不再触发物理重演。
	bool NeedsReplay(const CNetObj_PlayerInput &Current, const CNetObj_PlayerInput &Previous, const CNetObj_PlayerInput &Sampled) const
	{
		if(QmInputActionsChanged(Current, Previous))
			return true;
		if(!m_Copy || !m_Control || (Current.m_TargetX == Previous.m_TargetX && Current.m_TargetY == Previous.m_TargetY))
			return false;
		return (Current.m_Hook && !Sampled.m_Hook) || QmInputHasPress(Sampled.m_Fire, Current.m_Fire);
	}

	// QPI 同时复制移动和独立控制时，复制的方向与切枪延后一拍。独立按键沿用
	// 本拍已经采样的计数器和玩家标记。出钩、连发或拍内短按共享包里唯一的准星。
	static CNetObj_PlayerInput DelayedCopyWithIndependentButtons(CNetObj_PlayerInput Previous, const CNetObj_PlayerInput &Current)
	{
		if(Current.m_Hook || (Current.m_Fire & 1) || QmInputHasPress(Previous.m_Fire, Current.m_Fire))
		{
			Previous.m_TargetX = Current.m_TargetX;
			Previous.m_TargetY = Current.m_TargetY;
		}
		Previous.m_PlayerFlags = Current.m_PlayerFlags;
		Previous.m_Jump = Current.m_Jump;
		Previous.m_Fire = Current.m_Fire;
		Previous.m_Hook = Current.m_Hook;
		return Previous;
	}

	// 普通快速输入与快速练习沿用已发送的独立按键，不能在一次外推中重复推进计数器。
	CNetObj_PlayerInput FastPreview(const CNetObj_PlayerInput &Main, const CNetObj_PlayerInput &Other, const CNetObj_PlayerInput *pSent) const
	{
		auto Preview = Other;
		if(m_Copy)
		{
			Preview.m_Direction = Main.m_Direction;
			Preview.m_TargetX = Main.m_TargetX;
			Preview.m_TargetY = Main.m_TargetY;
			Preview.m_PlayerFlags = Main.m_PlayerFlags;
			Preview.m_Hook = Main.m_Hook;
			Preview.m_Jump = Main.m_Jump;
		}
		if(m_Control)
		{
			Preview.m_Hook = pSent ? pSent->m_Hook : 0;
			Preview.m_Jump = pSent ? pSent->m_Jump : 0;
			Preview.m_Fire = pSent ? pSent->m_Fire : 0;
		}
		return Preview;
	}
};

// cl_dummy_resetonswitch：0 关闭；1 重置即将变为分身的槽位；
// 2 重置即将受控的槽位。返回 -1 表示不重置。
inline int QmDummyResetSlot(int ResetMode, int Dummy)
{
	if(ResetMode == 0)
		return -1;
	return ResetMode == 2 ? Dummy : 1 - Dummy;
}

// 分身切换的输入交接。DummyInput 是发往新分身的输入缓冲，
// InactiveInputData 是刚被切出去的连接的历史输入，
// ActiveInputData 是刚受控连接的输入。新受控连接沿用旧分身的开火位图。
inline void QmApplyDummySwap(const CNetObj_PlayerInput &InactiveInputData, CNetObj_PlayerInput &DummyInput, CNetObj_PlayerInput &ActiveInputData)
{
	const int PrevDummyFire = DummyInput.m_Fire;
	DummyInput = InactiveInputData;
	ActiveInputData.m_Fire = PrevDummyFire;
}

// 分身自动上锤：每 QM_DUMMY_HAMMER_INTERVAL 个 SnapInput 刷新一锤，
// 之后的 QM_DUMMY_HAMMER_RESENDS 包重发同一发锤输入。
inline constexpr int QM_DUMMY_HAMMER_INTERVAL = 25;
inline constexpr int QM_DUMMY_HAMMER_RESENDS = 2;

enum class EDummyHammerSnapAction
{
	NONE,
	RESEND,
	REFRESH,
};

struct SDummyHammerSnapDecision
{
	unsigned int m_DummyFire = 0;
	int m_DummyHammerResends = 0;
	EDummyHammerSnapAction m_Action = EDummyHammerSnapAction::NONE;
};

// 一次分身 SnapInput 的节拍判定：非刷新 tick 先消耗重发次数，
// 刷新 tick 生成新的一锤并重置重发窗口。
inline SDummyHammerSnapDecision QmResolveDummyHammerSnap(unsigned int DummyFire, int DummyHammerResends)
{
	SDummyHammerSnapDecision Decision;
	Decision.m_DummyFire = DummyFire + 1;
	if(DummyFire % QM_DUMMY_HAMMER_INTERVAL != 0)
	{
		if(DummyHammerResends > 0)
		{
			Decision.m_DummyHammerResends = DummyHammerResends - 1;
			Decision.m_Action = EDummyHammerSnapAction::RESEND;
		}
		return Decision;
	}
	Decision.m_DummyHammerResends = QM_DUMMY_HAMMER_RESENDS;
	Decision.m_Action = EDummyHammerSnapAction::REFRESH;
	return Decision;
}

#endif
