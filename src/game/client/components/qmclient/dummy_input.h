#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_DUMMY_INPUT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_DUMMY_INPUT_H

#include <engine/client/enums.h>

#include <generated/protocol.h>

#include <game/client/components/qmclient/input_state.h>
#include <game/client/prediction/qpi_input.h>

// 分身切换与分身自动上锤的纯判定。
//
// 切换时新受控连接必须继承旧分身的开火位图：否则按住的开火键会在切换
// 瞬间丢失按下状态，玩家要再按一次才能继续开火。自动上锤按固定节拍刷新
// 并按同一份输入重发若干包，单个非关键包丢失时不能吞锤。
// CGameClient 只负责把这里的判定结果写入输入缓冲并发送。

// 只跟踪由独立控制实际按下的键。临时关闭控制、菜单或切换视角时，
// 手动留给分身的钩子仍归玩家。松开请求跟着物理连接，直到该连接真正被取样。
class CQpiDummyButtons
{
	bool m_Jump = false;
	bool m_Fire = false;
	bool m_Hook = false;
	bool m_Send = false;

public:
	bool Held() const { return m_Jump || m_Fire || m_Hook; }

	SInputLink Link(bool Copy, bool OwnButtons) const
	{
		if(!Copy)
			return {};
		if(OwnButtons)
			return {true, true};
		return {true, false, m_Hook, m_Jump, m_Fire};
	}

	void LeaveHammer(CNetObj_PlayerInput &Dummy, int LastHammer)
	{
		m_Fire = false;
		Dummy.m_Fire = QmInputCounterAfterEvent(LastHammer, 0);
		m_Send = true;
	}

	bool TakeSend()
	{
		const bool Send = m_Send;
		m_Send = false;
		return Send;
	}

	bool Apply(CNetObj_PlayerInput &Dummy, int Jump, int Fire, int Hook)
	{
		m_Jump = Jump && (m_Jump || !Dummy.m_Jump);
		m_Fire = Fire && (m_Fire || !(Dummy.m_Fire & 1));
		m_Hook = Hook && (m_Hook || !Dummy.m_Hook);
		// 配置值表示是否按下，不能把 1 直接覆盖到已滚动多次的开火计数器。
		const int Counter = QmInputCounterAfterEvent(Dummy.m_Fire, Fire != 0);
		const bool Changed = Dummy.m_Jump != Jump || Dummy.m_Fire != Counter || Dummy.m_Hook != Hook;
		Dummy.m_Jump = Jump;
		Dummy.m_Fire = Counter;
		Dummy.m_Hook = Hook;
		m_Send |= Changed;
		return Changed;
	}

	bool Release(CNetObj_PlayerInput &Dummy, int KeepJump = 0, int KeepFire = 0, int KeepHook = 0)
	{
		bool Changed = false;
		if(m_Jump && !KeepJump)
		{
			Changed |= Dummy.m_Jump != 0;
			Dummy.m_Jump = 0;
			m_Jump = false;
		}
		if(m_Fire && !KeepFire)
		{
			Changed |= (Dummy.m_Fire & 1) != 0;
			Dummy.m_Fire = QmInputCounterAfterEvent(Dummy.m_Fire, 0);
			m_Fire = false;
		}
		if(m_Hook && !KeepHook)
		{
			Changed |= Dummy.m_Hook != 0;
			Dummy.m_Hook = 0;
			m_Hook = false;
		}
		m_Send |= Changed;
		return Changed;
	}
};

// 输入的复制规则只在这里决定。实体键供切换主控时继承，采样值供预览和本拍发包。
// 短按只覆盖本拍，不把已经松开的按钮写回分身实体键。
struct SDummyInputRoute
{
	bool m_Copy;
	bool m_Control;
	int m_Jump;
	int m_Fire;
	int m_Hook;
	int m_AimX = 0;
	int m_AimY = 0;

	bool Active() const { return m_Copy || m_Control; }

	SInputLink Link(const CQpiDummyButtons &Buttons = {}) const { return Buttons.Link(m_Copy, m_Control); }

	// 返回独立控制的按钮是否发生变化。普通复制移动仍由主号发包节拍驱动。
	[[nodiscard]] bool Apply(CNetObj_PlayerInput &Dummy, const CNetObj_PlayerInput &Physical, const CNetObj_PlayerInput &Sample, const CNetObj_PlayerInput &Last, CQpiDummyButtons *pButtons = nullptr) const
	{
		const int OldJump = Dummy.m_Jump;
		const int OldFire = Dummy.m_Fire;
		const int OldHook = Dummy.m_Hook;
		bool Released = false;
		if(pButtons && !m_Control && pButtons->Held())
		{
			// 单独关闭控制、按键仍按住时继续留键。重新交给复制移动时先结清独立开火，
			// 再叠加主号本次的计数差，同拍的新开火不会被松开覆盖。
			if(m_Copy)
				Released = pButtons->Release(Dummy);
			else
				Released = pButtons->Release(Dummy, m_Jump, m_Fire, m_Hook);
		}
		if(m_Copy)
		{
			Dummy.m_Direction = Physical.m_Direction;
			Dummy.m_PlayerFlags = Sample.m_PlayerFlags;
			const bool HasAim = m_AimX || m_AimY;
			Dummy.m_TargetX = HasAim ? m_AimX : Sample.m_TargetX;
			Dummy.m_TargetY = HasAim ? m_AimY : Sample.m_TargetY;
			Dummy.m_WantedWeapon = Sample.m_WantedWeapon;
			// 两条连接的按键计数各自回绕，主号从 63 到 0 只前进了一次。
			const auto CopyEdges = [](int Base, int Now, int Previous) {
				return static_cast<int>((static_cast<unsigned>(Base) + Now - Previous) & INPUT_STATE_MASK);
			};
			Dummy.m_NextWeapon = CopyEdges(Dummy.m_NextWeapon, Sample.m_NextWeapon, Last.m_NextWeapon);
			Dummy.m_PrevWeapon = CopyEdges(Dummy.m_PrevWeapon, Sample.m_PrevWeapon, Last.m_PrevWeapon);
			if(!m_Control)
			{
				Dummy.m_Hook = Physical.m_Hook;
				Dummy.m_Jump = Physical.m_Jump;
				Dummy.m_Fire = CopyEdges(Dummy.m_Fire, Sample.m_Fire, Last.m_Fire);
			}
		}
		if(!m_Control)
			return Released;

		if(pButtons)
			return pButtons->Apply(Dummy, m_Jump, m_Fire, m_Hook);
		Dummy.m_Jump = m_Jump;
		Dummy.m_Hook = m_Hook;
		if(m_Fire)
			Dummy.m_Fire = m_Fire;
		else if((Dummy.m_Fire & 1) != 0)
			Dummy.m_Fire = QmInputCounterAfterEvent(Dummy.m_Fire, 0);
		return OldJump != Dummy.m_Jump || OldFire != Dummy.m_Fire || OldHook != Dummy.m_Hook;
	}

	CNetObj_PlayerInput Preview(CNetObj_PlayerInput Dummy, const CNetObj_PlayerInput &Sample, const CNetObj_PlayerInput &Last, CQpiDummyButtons Buttons = {}) const
	{
		// 预览不修改计数器或消费输入队列。主号已经解析过短按，直接把本拍的最终按钮交给副本。
		(void)Apply(Dummy, Sample, Sample, Last, &Buttons);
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

	// 对照分支只推迟来自主控的新动作。独立短按的松开和接回复制移动在同拍发生时，
	// 不能让分身继续挂住一拍，也不能把主控刚按下的跳跃提前复制给它。
	static CNetObj_PlayerInput DelayedCopy(SInputLink Link, CNetObj_PlayerInput Previous, const CNetObj_PlayerInput &Current, const CNetObj_PlayerInput *pHeldMain)
	{
		if(!Link.m_Copy)
			return Current;
		if(Link.m_OwnButtons)
			return DelayedCopyWithIndependentButtons(Previous, Current);
		if(Link.m_ReleaseHook)
			Previous.m_Hook = pHeldMain ? pHeldMain->m_Hook : 0;
		if(Link.m_ReleaseJump)
			Previous.m_Jump = pHeldMain ? pHeldMain->m_Jump : 0;
		if(Link.m_ReleaseFire)
			Previous.m_Fire = QmInputCounterAfterEvent(Previous.m_Fire, 0);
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

// 分身绑定通常先切换控制，再切换实际按键。只采集一条完整输入事件前后的状态，
// 避免把配置命令的中间状态发给服务器。独立开火也是开关，真正发包时才推进计数器。
class CQpiDummyActions
{
	CQpiButton m_Hook;
	CQpiButton m_Jump;
	CQpiButton m_Fire;
	int m_Tick = -1;
	SDummyInputRoute m_Committed{};

public:
	bool Pending() const { return m_Hook.Pending() || m_Jump.Pending() || m_Fire.Pending(); }

	void Cancel()
	{
		m_Hook.Reset();
		m_Jump.Reset();
		m_Fire.Reset();
		m_Tick = -1;
	}

	void Record(const SDummyInputRoute &Before, const SDummyInputRoute &After, int X, int Y)
	{
		const auto Capture = [&](CQpiButton &Button, int Previous, int Current) {
			if(After.m_Control && Current && (!Before.m_Control || !Previous))
				Button.Push({true, X, Y});
			else if(!Current && Previous && (Before.m_Control || Button.Pending()))
				Button.Push({false, 0, 0});
		};
		Capture(m_Hook, Before.m_Hook, After.m_Hook);
		Capture(m_Jump, Before.m_Jump, After.m_Jump);
		Capture(m_Fire, Before.m_Fire, After.m_Fire);
	}

	SDummyInputRoute Preview(SDummyInputRoute Route) const
	{
		const auto Resolve = [&](const CQpiButton &Button, int &State, bool Aim) {
			if(const auto *pEdge = Button.Front(State != 0))
			{
				State = pEdge->m_Down;
				// 短按已经松开时，首拍仍由独立键接管。单纯松开沿用留钩与复制移动的交接规则。
				Route.m_Control |= pEdge->m_Down;
				if(Aim && pEdge->m_Down && Route.m_Copy)
				{
					Route.m_AimX = pEdge->m_TargetX;
					Route.m_AimY = pEdge->m_TargetY;
				}
			}
		};
		Resolve(m_Jump, Route.m_Jump, false);
		Resolve(m_Hook, Route.m_Hook, true);
		Resolve(m_Fire, Route.m_Fire, true);
		return Route;
	}

	SDummyInputRoute Commit(int Tick, const SDummyInputRoute &Physical)
	{
		if(Tick < m_Tick)
			Cancel();
		if(Tick == m_Tick)
			return m_Committed;
		if(!Pending())
			return Physical;
		m_Tick = Tick;
		m_Committed = Preview(Physical);
		m_Hook.Consume(Physical.m_Hook != 0);
		m_Fire.Consume(Physical.m_Fire != 0);
		m_Jump.Consume(Physical.m_Jump != 0);
		return m_Committed;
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

// 按键回调可能在引擎切换视角之前执行。缓冲归属独立于视角，
// 首个新操作和随后的视角通知只交接一次，不能覆盖新槽位已经收到的输入。
class CQmDummyInputOwner
{
	int m_Slot = 0;

public:
	int Slot() const { return m_Slot; }
	void Reset(int Slot) { m_Slot = Slot; }

	template<typename TPrepare>
	void Handoff(int Slot, int ResetMode, CNetObj_PlayerInput *pInputs, CNetObj_PlayerInput &Dummy, CNetObj_PlayerInput *pLast, TPrepare Prepare)
	{
		if(m_Slot == Slot)
			return;
		Prepare(QmDummyResetSlot(ResetMode, Slot));
		QmApplyDummySwap(pInputs[m_Slot], Dummy, pInputs[Slot]);
		// 复制移动和短按瞄准都按上次已发送的开火计数来识别新边沿。
		if(pLast)
			pLast[Slot].m_Fire = pInputs[Slot].m_Fire;
		m_Slot = Slot;
	}
};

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
