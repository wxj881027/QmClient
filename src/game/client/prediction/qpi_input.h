#ifndef GAME_CLIENT_PREDICTION_QPI_INPUT_H
#define GAME_CLIENT_PREDICTION_QPI_INPUT_H

#include <base/vmath.h>

#include <game/client/components/qmclient/input_state.h>

#include <array>

// 正常情况整帧移动只应用一次。切换主控时按 SDL 已确认的累计位移分段，
// 各段从相应角色自己的准星起算。位置截断只作用于结果，不改变下一段的原始增量。
class CQpiCursorFrame
{
	int m_Slot = -1;
	vec2 m_Start{0, 0};
	vec2 m_Total{0, 0};
	vec2 m_Prefix{0, 0};
	float m_Sensitivity = 1.0f;

public:
	void Begin(int Slot, vec2 Start, vec2 Total, float Sensitivity)
	{
		m_Slot = Slot;
		m_Start = Start;
		m_Total = Total;
		m_Prefix = vec2(0, 0);
		m_Sensitivity = Sensitivity;
	}

	void Cancel() { m_Slot = -1; }
	bool Owns(int Slot) const { return m_Slot >= 0 && m_Slot == Slot; }
	bool Moved(vec2 Report) const { return Report != m_Prefix; }
	bool Remaining() const { return Moved(m_Total); }

	template<typename TClamp>
	vec2 Position(vec2 Report, TClamp Clamp) const
	{
		if(!Moved(Report))
			return m_Start;
		vec2 Pos = m_Start + (Report - m_Prefix) * m_Sensitivity;
		Clamp(Pos);
		return Pos;
	}

	template<typename TClamp>
	vec2 Transfer(int Slot, vec2 Start, vec2 Report, TClamp Clamp)
	{
		m_Slot = Slot;
		m_Start = Start;
		m_Prefix = Report;
		return Position(m_Total, Clamp);
	}
};

// 一个网络输入只能携带一组瞄准位置。保留实际开火时的方向，避免同拍稍后的钩子
// 把锤击甩向另一边。钩子的短按队列仍然保存各自的方向，松开开火键不占用它。
class CActionAim
{
	struct SPress
	{
		vec2 m_Pos{0, 0};
		bool m_Pending = false;
		bool m_Present = false;

		void Finish(vec2 Mouse)
		{
			if(m_Pending)
			{
				m_Pos = Mouse;
				m_Pending = false;
			}
		}
	};

	SPress m_Latest;
	SPress m_Fire;

public:
	enum class EAction
	{
		HOOK,
		FIRE,
	};

	void Press(EAction Action, vec2 Aim, bool AtFrameEnd)
	{
		m_Latest = {Aim, AtFrameEnd, true};
		if(Action == EAction::FIRE)
			m_Fire = m_Latest;
	}

	void Finish(vec2 Mouse)
	{
		m_Latest.Finish(Mouse);
		m_Fire.Finish(Mouse);
	}

	vec2 Sample(vec2 Mouse, bool Precision, int LastFire, int Fire) const
	{
		const bool Firing = Precision && m_Fire.m_Present && QmInputHasPress(LastFire, Fire);
		const auto &Point = Firing ? m_Fire : m_Latest;
		if(!Point.m_Present || Point.m_Pending || (!Precision && Point.m_Pos == vec2(0, 0)))
			return Mouse;
		return Point.m_Pos;
	}

	void Reset() { *this = {}; }
};

// 主控键与分身独立绑定共用同一套短按队列，按下事件可附带当时的瞄准点。
class CQpiButton
{
public:
	struct SEdge
	{
		bool m_Down;
		int m_TargetX;
		int m_TargetY;
	};

private:
	// 钩子和跳跃在协议里各只有一个开关。保留两组快速点按，溢出时成对丢弃最旧的变化，
	// 始终保留最后的松开，避免卡键，也不会在一次卡顿后长时间回放操作。
	std::array<SEdge, 4> m_aEdges{};
	int m_Count = 0;

	void Pop(int Count)
	{
		m_Count -= Count;
		for(int i = 0; i < m_Count; ++i)
			m_aEdges[i] = m_aEdges[i + Count];
	}

public:
	bool Pending() const { return m_Count != 0; }
	void Reset() { m_Count = 0; }

	void Push(SEdge Edge)
	{
		if(m_Count && m_aEdges[m_Count - 1].m_Down == Edge.m_Down)
			return;
		if(m_Count == (int)m_aEdges.size())
			Pop(2);
		m_aEdges[m_Count++] = Edge;
	}

	const SEdge *Front(bool Physical) const
	{
		return m_Count && m_aEdges[m_Count - 1].m_Down == Physical ? m_aEdges.data() : nullptr;
	}

	void Consume(bool Physical)
	{
		if(Front(Physical))
			Pop(1);
		else
			Reset();
	}
};

// 每个连接独立记录游戏实际收到的按键变化。预测可反复取样，只有组装联网输入时才推进。
// 开火和切换武器本来就使用计数器，无需再次排队。
class CQpiInput
{
	using SEdge = CQpiButton::SEdge;
	CQpiButton m_Hook;
	CQpiButton m_Jump;
	int m_TapDirection = 0;
	int m_OverlappingPress = 0;
	int m_CommitTick = -1;
	CNetObj_PlayerInput m_Committed{};
	bool m_Restore = false;

	bool TrackOverride(const CNetObj_PlayerInput &Physical, const CNetObj_PlayerInput &Output)
	{
		const bool Restore = m_Restore;
		m_Restore = Physical.m_Hook != Output.m_Hook || Physical.m_Jump != Output.m_Jump || Physical.m_Direction != Output.m_Direction;
		return Restore || m_Restore;
	}

public:
	void Hook(bool Down, int TargetX, int TargetY) { m_Hook.Push({Down, TargetX, TargetY}); }
	void Jump(bool Down) { m_Jump.Push({Down, 0, 0}); }

	enum class EMoveKey
	{
		LEFT = -1,
		RIGHT = 1,
	};

	void Direction(EMoveKey Key, bool Pressed, bool OtherHeld)
	{
		// 直接使用这次发生变化的按键。打开 QPI 或失焦复位后，队列没有上一拍的按键历史。
		const int Sign = static_cast<int>(Key);
		if(Pressed)
		{
			m_OverlappingPress = OtherHeld ? Sign : 0;
			m_TapDirection = OtherHeld ? 0 : Sign;
		}
		else
		{
			// 两键重叠时相互抵消。只在旧键先松开时，保留新键单独生效的那一小段。
			if(OtherHeld && m_OverlappingPress == -Sign)
				m_TapDirection = -Sign;
			m_OverlappingPress = 0;
		}
	}

	bool Sampling() const
	{
		return m_CommitTick >= 0 || m_Hook.Pending() || m_Jump.Pending() || m_TapDirection != 0 || m_OverlappingPress != 0;
	}

	bool HookHeld(bool Physical) const
	{
		return m_CommitTick >= 0 ? m_Committed.m_Hook != 0 : Physical;
	}

	// 一份输入只有一个瞄准坐标。只有真正的新开火才需要占用它，单纯松开不能覆盖排队短钩的落点。
	static bool CanUseHookAim(bool SubTickAiming, int LastFire, int Fire)
	{
		return SubTickAiming && !QmInputHasPress(LastFire, Fire);
	}

	// 两键一起按住时，转向不会为自动射击多发一次直接输入。若这一拍刚发过且
	// 下一拍仍会沿用该包，物理预览也必须沿用它的方向。鼠标位置和待发送输入不变。
	template<typename TReuse>
	void AlignHeldAim(CNetObj_PlayerInput &Preview, const CNetObj_PlayerInput &Sent, TReuse &&Reuse) const
	{
		if(!Preview.m_Hook || !(Preview.m_Fire & 1) || m_CommitTick < 0 || m_Restore ||
			(Preview.m_TargetX == Sent.m_TargetX && Preview.m_TargetY == Sent.m_TargetY) ||
			Preview.m_PlayerFlags != Sent.m_PlayerFlags || !(Preview.m_PlayerFlags & PLAYERFLAG_PLAYING) ||
			(Preview.m_PlayerFlags & PLAYERFLAG_SPEC_CAM) || QmInputActionsChanged(Preview, Sent) || !Reuse(m_CommitTick))
			return;
		Preview.m_TargetX = Sent.m_TargetX;
		Preview.m_TargetY = Sent.m_TargetY;
	}

	bool ShouldReaim(const CNetObj_PlayerInput &Preview, const CNetObj_PlayerInput &Previous, const CNetObj_PlayerInput &Last, bool HeldAim = false) const
	{
		if(Preview.m_TargetX == Previous.m_TargetX && Preview.m_TargetY == Previous.m_TargetY)
			return false;
		// 首钩和新开火始终跟随待发送的方向。按住钩或开火时只重演实际依赖准星的那一拍。
		return HeldAim || (Preview.m_Hook && !HookHeld(Last.m_Hook != 0)) || QmInputHasPress(Last.m_Fire, Preview.m_Fire);
	}

	void Cancel()
	{
		m_Hook.Reset();
		m_Jump.Reset();
		m_TapDirection = 0;
		m_OverlappingPress = 0;
		m_CommitTick = -1;
	}

	CNetObj_PlayerInput Preview(CNetObj_PlayerInput Input, bool UseHookAim) const
	{
		if(const SEdge *pHook = m_Hook.Front(Input.m_Hook != 0))
		{
			Input.m_Hook = pHook->m_Down;
			if(UseHookAim && pHook->m_Down && (pHook->m_TargetX || pHook->m_TargetY))
			{
				Input.m_TargetX = pHook->m_TargetX;
				Input.m_TargetY = pHook->m_TargetY;
			}
		}
		if(const SEdge *pJump = m_Jump.Front(Input.m_Jump != 0))
			Input.m_Jump = pJump->m_Down;
		if(!Input.m_Direction)
			Input.m_Direction = m_TapDirection;
		return Input;
	}

	// 返回是否必须发送。即使中途关闭 QPI 或打开菜单，也要发出上次脉冲之后的真实按键状态。
	bool Commit(int Tick, bool Enabled, bool UseHookAim, CNetObj_PlayerInput &Input)
	{
		if(!Enabled || Tick < m_CommitTick)
			Cancel();
		if(!Enabled)
			return TrackOverride(Input, Input);

		const auto Physical = Input;
		if(Tick == m_CommitTick)
		{
			Input.m_Hook = m_Committed.m_Hook;
			Input.m_Jump = m_Committed.m_Jump;
			Input.m_Direction = m_Committed.m_Direction;
			if(Input.m_Hook && !QmInputHasPress(m_Committed.m_Fire, Input.m_Fire))
			{
				Input.m_TargetX = m_Committed.m_TargetX;
				Input.m_TargetY = m_Committed.m_TargetY;
			}
		}
		else
		{
			Input = Preview(Physical, UseHookAim);
			m_Hook.Consume(Physical.m_Hook != 0);
			m_Jump.Consume(Physical.m_Jump != 0);
			m_TapDirection = 0;
			m_OverlappingPress = 0;
			m_CommitTick = Tick;
		}
		// 同拍补采样不消费下一次钩跳，但新开火会替换这份输入唯一的瞄准点。
		// 后续重发或单纯松开须对比刚采样的开火计数，不能让同一次按下反复改向。
		m_Committed = Input;
		return TrackOverride(Physical, Input);
	}

	// 复制移动时只把主控的短按覆盖到本次发包。停用复制、切换主控后仍要给原连接补发松开。
	bool CommitDummy(const CNetObj_PlayerInput *pSource, bool ControlButtons, CNetObj_PlayerInput &Input)
	{
		const auto Physical = Input;
		if(pSource)
		{
			Input.m_Direction = pSource->m_Direction;
			if(!ControlButtons)
			{
				Input.m_Hook = pSource->m_Hook;
				Input.m_Jump = pSource->m_Jump;
			}
		}
		return TrackOverride(Physical, Input);
	}
};

#endif
