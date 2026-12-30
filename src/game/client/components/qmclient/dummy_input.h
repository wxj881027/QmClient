#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_DUMMY_INPUT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_DUMMY_INPUT_H

#include <base/vmath.h>

#include <engine/client/enums.h>

#include <generated/protocol.h>

#include <game/client/components/qmclient/input_state.h>
#include <game/client/prediction/qpi_input.h>

// 只跟踪由独立控制实际按下的键。临时关闭控制、菜单或切换视角时，
// 手动留给分身的钩子仍归玩家。松开请求跟着物理连接，直到该连接真正被取样。
class CQmDummyButtons
{
	bool m_Jump = false;
	bool m_Fire = false;
	bool m_Hook = false;
	bool m_Send = false;

public:
	bool Held() const { return m_Jump || m_Fire || m_Hook; }
	bool NeedsPreview() const { return Held() || m_Send; }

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

	void RequestSend() { m_Send = true; }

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

	SInputLink Link(const CQmDummyButtons &Buttons = {}) const { return Buttons.Link(m_Copy, m_Control); }

	// 返回独立控制的按钮是否发生变化。普通复制移动仍由主号发包节拍驱动。
	[[nodiscard]] bool Apply(CNetObj_PlayerInput &Dummy, const CNetObj_PlayerInput &Physical, const CNetObj_PlayerInput &Sample, const CNetObj_PlayerInput &Last, CQmDummyButtons *pButtons = nullptr) const
	{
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
			Dummy.m_NextWeapon = QmCopyInputCounter(Dummy.m_NextWeapon, Sample.m_NextWeapon, Last.m_NextWeapon);
			Dummy.m_PrevWeapon = QmCopyInputCounter(Dummy.m_PrevWeapon, Sample.m_PrevWeapon, Last.m_PrevWeapon);
			if(!m_Control)
			{
				Dummy.m_Hook = Physical.m_Hook;
				Dummy.m_Jump = Physical.m_Jump;
				Dummy.m_Fire = QmCopyInputCounter(Dummy.m_Fire, Sample.m_Fire, Last.m_Fire);
			}
		}
		if(!m_Control)
			return Released;

		CQmDummyButtons Temporary;
		return (pButtons ? *pButtons : Temporary).Apply(Dummy, m_Jump, m_Fire, m_Hook);
	}

	CNetObj_PlayerInput Preview(CNetObj_PlayerInput Dummy, const CNetObj_PlayerInput &Sample, const CNetObj_PlayerInput &Last, CQmDummyButtons Buttons = {}) const
	{
		// 预览不修改计数器或消费输入队列。主号已经解析过短按，直接把本拍的最终按钮交给副本。
		(void)Apply(Dummy, Sample, Sample, Last, &Buttons);
		return Dummy;
	}

	// 复制准星时两个角色的解冻、钩子和装填进度可以不同，是否重瞄以分身的实际预览为准。
	bool NeedsReplay(const CNetObj_PlayerInput &Current, const CNetObj_PlayerInput &Previous, const CNetObj_PlayerInput &Sampled, bool HeldAim = false) const
	{
		if(QmInputActionsChanged(Current, Previous))
			return true;
		if(!m_Copy || (Current.m_TargetX == Previous.m_TargetX && Current.m_TargetY == Previous.m_TargetY))
			return false;
		return HeldAim || (m_Control && ((Current.m_Hook && !Sampled.m_Hook) || QmInputHasPress(Sampled.m_Fire, Current.m_Fire)));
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

	// 主号可能只采样而未发包，也可能本拍早已作为分身发过。仅在两个采样之间保留复制来源，
	// 不提前改分身实体键、计数器或消耗独立按键。
	struct SMainSample
	{
		int m_Tick = -1;
		int m_Slot = -1;
		SDummyInputRoute m_Route{};
		CNetObj_PlayerInput m_Physical{};
		CNetObj_PlayerInput m_Output{};
		CNetObj_PlayerInput m_Last{};
	};
	SMainSample m_Main;

	// 上一拍分身已经发过、主号仍能操作时，下一次复制要接上没有送达的变化。
	// 中间跳拍、切号、改变按键归属都会截断复制，不能在重连后迟放旧动作。
	bool ContinueCopy(int PreviousTick, int Slot, const SDummyInputRoute &Route) const
	{
		return PreviousTick >= 0 && m_Main.m_Tick == PreviousTick && m_Main.m_Slot == Slot &&
		       m_Main.m_Route.m_Copy && Route.m_Copy && m_Main.m_Route.m_Control == Route.m_Control;
	}

	CNetObj_PlayerInput MergeCopy(CNetObj_PlayerInput Output, const CNetObj_PlayerInput &Physical, const CNetObj_PlayerInput &Last) const
	{
		const auto &Earlier = m_Main.m_Output;
		if(!Output.m_Direction && Earlier.m_Direction && (!m_Main.m_Physical.m_Direction || Earlier.m_Direction != m_Main.m_Last.m_Direction))
			Output.m_Direction = Earlier.m_Direction;
		if(m_Main.m_Route.m_Control)
			return Output;

		// 新按下的键和排队中的松开优先。上一拍按下又松开的短钩只覆盖包，不会写回实体键。
		const bool CopyHook = !Output.m_Hook && !Physical.m_Hook && Earlier.m_Hook &&
				      (!m_Main.m_Physical.m_Hook || !m_Main.m_Last.m_Hook);
		const bool CopyJump = !Output.m_Jump && !Physical.m_Jump && Earlier.m_Jump &&
				      (!m_Main.m_Physical.m_Jump || !m_Main.m_Last.m_Jump);
		const bool CopyFire = QmInputHasPress(m_Main.m_Last.m_Fire, Earlier.m_Fire);
		if(!QmInputHasPress(Last.m_Fire, Output.m_Fire) && (CopyFire || CopyHook))
		{
			Output.m_TargetX = Earlier.m_TargetX;
			Output.m_TargetY = Earlier.m_TargetY;
		}
		if(CopyHook)
			Output.m_Hook = 1;
		if(CopyJump)
			Output.m_Jump = 1;
		return Output;
	}

public:
	// 一次采样和它的预览共用相同的实体键、出包值、上次实体键，这些借用只在调用期间有效。
	struct SMainView
	{
		int m_Slot;
		const CNetObj_PlayerInput &m_Physical;
		const CNetObj_PlayerInput &m_Output;
		const CNetObj_PlayerInput &m_Last;
	};

	struct SSample
	{
		SInputLink m_Link;
		CNetObj_PlayerInput m_Source;
	};

	bool Pending() const { return m_Hook.Pending() || m_Jump.Pending() || m_Fire.Pending(); }

	void Cancel()
	{
		m_Hook.Reset();
		m_Jump.Reset();
		m_Fire.Reset();
		m_Tick = -1;
		m_Main.m_Tick = -1;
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

	void Prepare(int Tick, const SDummyInputRoute &Route, SMainView Main)
	{
		if(Tick > 0 && ContinueCopy(Tick - 1, Main.m_Slot, Route))
			m_Main.m_Output = MergeCopy(Main.m_Output, Main.m_Physical, Main.m_Last);
		else
		{
			m_Main.m_Last = Main.m_Last;
			m_Main.m_Output = Main.m_Output;
		}
		m_Main.m_Tick = Tick;
		m_Main.m_Slot = Main.m_Slot;
		m_Main.m_Route = Route;
		m_Main.m_Physical = Main.m_Physical;
	}

	bool Prepared(int Tick, int Slot) const { return Tick >= 0 && m_Main.m_Tick == Tick && m_Main.m_Slot == Slot; }

	// 独立短按会临时接管按键。先按配置判断两次复制是否相连，再解析本次短按，与实发顺序一致。
	struct SPreview
	{
		SDummyInputRoute m_Route;
		CNetObj_PlayerInput m_Output;
	};

	SPreview PreviewCopy(int PreviousTick, const SDummyInputRoute &Configured, SMainView Main, const CNetObj_PlayerInput &Dummy, const CQmDummyButtons &Buttons, const CNetObj_PlayerInput *pSubmitted = nullptr) const
	{
		// 换控后主号可能早已发出下一拍，分身仍可操作。用实发时选取的来源，
		// 不把之后的反打、出钩或开火复制给分身，也不提前消费独立按键。
		if(pSubmitted)
		{
			const int Tick = PreviousTick + 1;
			const bool HasMain = Prepared(Tick, Main.m_Slot);
			auto Actions = *this;
			const auto Route = Actions.Commit(Tick, HasMain ? m_Main.m_Route : Configured);
			const auto &Source = HasMain ? m_Main.m_Output : *pSubmitted;
			return {Route, Route.Preview(Dummy, Source, HasMain ? m_Main.m_Last : Source, Buttons)};
		}
		const auto Route = Preview(Configured);
		if(!ContinueCopy(PreviousTick, Main.m_Slot, Configured))
			return {Route, Route.Preview(Dummy, Main.m_Output, Main.m_Last, Buttons)};
		const auto Output = MergeCopy(Main.m_Output, Main.m_Physical, Main.m_Last);
		return {Route, Route.Preview(Dummy, Output, m_Main.m_Last, Buttons)};
	}

	SSample Sample(int Tick, int Slot, const SDummyInputRoute &Fallback, const CNetObj_PlayerInput &Sent, const CNetObj_PlayerInput &Held, CNetObj_PlayerInput &Dummy, CQmDummyButtons &Buttons)
	{
		// 主号本拍已经发出时，沿用已提交的方向，不重复复制开火或滚轮，短按不写回实体键。
		const bool HasMain = Prepared(Tick, Slot);
		const auto Route = Commit(Tick, HasMain ? m_Main.m_Route : Fallback);
		const auto Link = Route.Link(Buttons);
		const auto &Source = HasMain ? m_Main.m_Output : Sent;
		if(Route.Active() || Buttons.Held())
			(void)Route.Apply(Dummy, HasMain ? m_Main.m_Physical : Held, Source, HasMain ? m_Main.m_Last : Source, &Buttons);
		m_Main.m_Tick = -1;
		return {Link, Source};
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

// 按键、预览和网络采样共享物理连接编号。分身直接使用该连接的实体键；
// 自动锤只替换当次采样，不会覆盖关掉自动锤后应恢复的方向、钩子和武器。
class CQmDummyInputOwner
{
	int m_Slot = 0;
	CQmDummyButtons m_aButtons[NUM_DUMMIES]{};
	CNetObj_PlayerInput m_aSampled[NUM_DUMMIES]{};
	int m_aMotionTick[NUM_DUMMIES]{};
	bool m_HammerActive = false;
	unsigned m_HammerStep = 0;
	int m_Resends = 0;

	void CancelHammer()
	{
		m_HammerActive = false;
		m_HammerStep = 0;
		m_Resends = 0;
	}

public:
	int Slot() const { return m_Slot; }
	void Reset(int Slot)
	{
		*this = {};
		m_Slot = Slot;
	}
	void Rebase(int Slot, const CNetObj_PlayerInput &Sample)
	{
		if(Slot != m_Slot)
			CancelHammer();
		m_aButtons[Slot] = {};
		m_aSampled[Slot] = Sample;
		CancelMotion(Slot);
	}
	CQmDummyButtons &Buttons(int Slot) { return m_aButtons[Slot]; }
	const CNetObj_PlayerInput &Sampled(int Slot) const { return m_aSampled[Slot]; }
	void CancelMotion(int Slot) { m_aMotionTick[Slot] = 0; }

	// 方向、钩、跳变化的首包可能丢失。下一拍用刚采到的状态缩短恢复时间，
	// 绝不重放旧按键或重复同拍。按住开火时仍由原有节拍驱动服务端的直接开火。
	bool NeedMotionSample(int Slot, int PrecisionTick, const CNetObj_PlayerInput &Output) const
	{
		const int Changed = m_aMotionTick[Slot];
		return Changed > 0 && PrecisionTick > Changed && !(Output.m_Fire & 1);
	}

	void Record(int Slot, const CNetObj_PlayerInput &Output, int PrecisionTick = 0)
	{
		const auto &Sent = m_aSampled[Slot];
		const bool Changed = Sent.m_Direction != Output.m_Direction || Sent.m_Jump != Output.m_Jump || Sent.m_Hook != Output.m_Hook;
		if(Changed || PrecisionTick != m_aMotionTick[Slot])
			m_aMotionTick[Slot] = Changed ? PrecisionTick : 0;
		m_aSampled[Slot] = Output;
	}

	const CNetObj_PlayerInput *Hammer(int Slot) const
	{
		return m_HammerActive && Slot != m_Slot ? &m_aSampled[Slot] : nullptr;
	}

	// 生成新一锤才需要查询两个角色的位置。补发必须逐字段相同，不能用新的准星。
	template<typename TAim>
	const CNetObj_PlayerInput *SampleHammer(CNetObj_PlayerInput &Physical, bool RestoreWeapon, TAim Aim)
	{
		CancelMotion(!m_Slot);
		const auto Snap = QmResolveDummyHammerSnap(m_HammerStep, m_Resends);
		m_HammerStep = Snap.m_DummyFire % QM_DUMMY_HAMMER_INTERVAL;
		m_Resends = Snap.m_DummyHammerResends;
		if(Snap.m_Action == EDummyHammerSnapAction::NONE)
			return nullptr;
		auto &Packet = m_aSampled[!m_Slot];
		if(Snap.m_Action == EDummyHammerSnapAction::REFRESH)
		{
			auto Counters = SQmInputCounters::From(Packet).Released();
			Counters.m_Fire = QmPressedFireState(Packet.m_Fire) & INPUT_STATE_MASK;
			Packet = {};
			Counters.Store(Packet);
			Packet.m_WantedWeapon = WEAPON_HAMMER + 1;
			if(!RestoreWeapon)
				Physical.m_WantedWeapon = Packet.m_WantedWeapon;
			const vec2 Direction = Aim();
			Packet.m_TargetX = static_cast<int>(Direction.x);
			Packet.m_TargetY = static_cast<int>(Direction.y);
			m_HammerActive = true;
		}
		return &Packet;
	}

	// QPI 只读下一次采样。平时直接沿用已发的按住状态，刷新拍在副本上走真实采样，
	// 同一拍重演多少次都不消耗计数器、重发次数或实体武器选择。
	bool PreviewHammer(int Slot, vec2 Direction, CNetObj_PlayerInput &Output) const
	{
		if(Slot != !m_Slot)
			return false;
		if(QmResolveDummyHammerSnap(m_HammerStep, m_Resends).m_Action != EDummyHammerSnapAction::REFRESH)
		{
			const auto *pHeld = Hammer(Slot);
			if(!pHeld)
				return false;
			Output = *pHeld;
			return true;
		}
		auto Preview = *this;
		CNetObj_PlayerInput Physical{};
		const auto *pNext = Preview.SampleHammer(Physical, true, [Direction] { return Direction; });
		if(!pNext)
			return false;
		Output = *pNext;
		return true;
	}

	void ReleaseButtons(int Slot, CNetObj_PlayerInput &Physical, CNetObj_PlayerInput &Last)
	{
		auto &Buttons = m_aButtons[Slot];
		if(!Buttons.Held())
			return;
		const auto Previous = Physical;
		Buttons.Release(Physical);
		// 菜单重置会读上次实体键，不能再恢复已释放的独立按键。
		if(Physical.m_Jump != Previous.m_Jump)
			Last.m_Jump = Physical.m_Jump;
		if(Physical.m_Fire != Previous.m_Fire)
			Last.m_Fire = Physical.m_Fire;
		if(Physical.m_Hook != Previous.m_Hook)
			Last.m_Hook = Physical.m_Hook;
	}

	void LeaveHammer(CNetObj_PlayerInput *pInputs, CNetObj_PlayerInput *pLast)
	{
		if(!m_HammerActive)
			return;
		const int Other = !m_Slot;
		const auto &Packet = m_aSampled[Other];
		auto &Physical = pInputs[Other];
		m_aButtons[Other].LeaveHammer(Physical, Packet.m_Fire);
		Physical.m_NextWeapon = Packet.m_NextWeapon;
		Physical.m_PrevWeapon = Packet.m_PrevWeapon;
		SQmInputCounters::From(Physical).Store(pLast[Other]);
		CancelHammer();
	}

	// 分身静止时也必须送出最后一次松开。只移动准星依然沿用原来的保活节拍。
	bool CommitDummy(const CNetObj_PlayerInput &Output, bool Force, int PrecisionTick = 0)
	{
		const int Other = !m_Slot;
		const bool Requested = m_aButtons[Other].TakeSend();
		if(!PrecisionTick)
			CancelMotion(Other);
		if(!Force && !Requested && !Output.m_Direction && !Output.m_Jump && !Output.m_Hook &&
			!QmInputActionsChanged(Output, m_aSampled[Other]) && !NeedMotionSample(Other, PrecisionTick, Output))
			return false;
		Record(Other, Output, PrecisionTick);
		return true;
	}

	// 按键回调可能先于视角通知。交接一次后，迟到的通知不能覆盖首个新操作。
	template<typename TPrepare>
	void Handoff(int Slot, int ResetMode, CNetObj_PlayerInput *pInputs, CNetObj_PlayerInput *pLast, TPrepare Prepare)
	{
		if(m_Slot == Slot)
			return;
		LeaveHammer(pInputs, pLast);
		ReleaseButtons(Slot, pInputs[Slot], pLast[Slot]);
		const auto Counters = SQmInputCounters::From(pInputs[Slot]);
		Prepare(QmDummyResetSlot(ResetMode, Slot));
		// 复制移动按本次计数与历史之差工作。交接时同步三项，避免再次复制已送出的滚轮。
		Counters.Store(pInputs[Slot]);
		Counters.Store(pLast[Slot]);
		if(QmInputActionsChanged(pInputs[Slot], m_aSampled[Slot]))
			m_aButtons[Slot].RequestSend();
		m_Slot = Slot;
	}
};

#endif
