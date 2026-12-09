#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SELF_KILL_PROTECTION_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SELF_KILL_PROTECTION_H

#include <base/types.h>

// 自杀保护的两种模式：
//   BLOCK        —— 拦截所有客户端自杀请求，直到玩家按下允许键（qm_self_kill_on / 设置卡开关）。
//   TRIPLE_PRESS —— 在时间窗内连续按 3 次 kill 才放行一次，窗口过期后重新计数。
enum class EQmSelfKillMode : int
{
	BLOCK = 0,
	TRIPLE_PRESS = 1,
};

// 一次客户端自杀请求的判定结果。
struct SQmSelfKillAttempt
{
	// 本次请求是否可以真正发给服务器。
	bool m_Allowed = false;
	// 本次请求是否被计入连按序列；按键自动重复和同一 tick 的重复命令不计入。
	bool m_Counted = false;
	// 本次请求是否应被静默忽略（按键自动重复 / 同一 tick 的重复命令）。
	bool m_Ignored = false;
	// 当前连按进度（从 1 开始）；未计数或拦截模式为 0。
	int m_Press = 0;
	// 连按放行需要的次数。
	int m_Required = 3;
};

// 自杀保护的状态机。
//
// 语义：默认不拦截，只拦客户端主动发起的 K 键 / kill 命令；服务端命令不受影响。
// 拦截状态只在玩家自己按下绑定键（qm_self_kill_off / qm_self_kill_on）或
// 在设置卡里勾选后成立，不会"自己打开"。
//
// "开局 N 分钟后自动开启"是可选项，默认关闭（DelaySeconds = 0 = 永不自动开启）。
// 自动开启只改本局的运行时状态，不写回配置：否则一次触发会留在存档里，
// 下一次启动就变成"莫名其妙自己开着"。配置只记录玩家的意图（键位、默认状态、延迟）。
class CQmSelfKillProtection
{
public:
	static constexpr int TRIPLE_PRESS_COUNT = 3;

	// 读取配置与开局状态。Enabled 是配置里的默认状态，DelaySeconds 是自动开启延迟。
	// 配置值本身变了（玩家在设置卡或控制台改了）就当作一次手动开关立即生效，
	// 对局中改也照做；只有"配置没变"时才靠 BeginRound 取默认值。
	void Configure(bool Enabled, int DelaySeconds, int Mode = static_cast<int>(EQmSelfKillMode::BLOCK))
	{
		m_AutoDelaySeconds = DelaySeconds > 0 ? DelaySeconds : 0;
		const int NewMode = Mode == static_cast<int>(EQmSelfKillMode::TRIPLE_PRESS) ? static_cast<int>(EQmSelfKillMode::TRIPLE_PRESS) : static_cast<int>(EQmSelfKillMode::BLOCK);
		if(NewMode != m_Mode)
		{
			m_Mode = NewMode;
			ResetAttempt();
		}
		if(Enabled != m_ConfiguredEnabled)
		{
			m_ConfiguredEnabled = Enabled;
			m_Blocking = Enabled;
			ResetAttempt();
			return;
		}
		m_ConfiguredEnabled = Enabled;
		if(!m_RoundActive)
			m_Blocking = Enabled;
	}

	// 进入一局：本局状态回到配置默认值，自动开启重新计时。
	void BeginRound()
	{
		m_RoundActive = true;
		m_RoundSeconds = 0.0f;
		m_AutoFiredThisRound = false;
		m_Blocking = m_ConfiguredEnabled;
		ResetAttempt();
	}

	// 离开对局 / 切换服务器：回到配置默认值并停止计时。
	void EndRound()
	{
		m_RoundActive = false;
		m_RoundSeconds = 0.0f;
		m_AutoFiredThisRound = false;
		m_Blocking = m_ConfiguredEnabled;
		ResetAttempt();
	}

	// 玩家手动开关：写运行时状态（并按需写回配置由调用方处理）。
	void SetEnabled(bool Enabled)
	{
		m_Blocking = Enabled;
		ResetAttempt();
	}
	bool Enabled() const { return m_Blocking; }

	// 是否拦截客户端的自杀请求。
	bool BlocksKill() const { return m_Blocking; }

	// 放弃进行中的连按序列（例如本次 kill 被快速练习或回放路径接管）。
	void ResetKillAttempt() { ResetAttempt(); }

	// 记录一次客户端自杀请求：
	//   BLOCK        —— 永远不放行；
	//   TRIPLE_PRESS —— 同一时间窗内第 3 次放行，窗口从第一次计数开始计时。
	// Repeated 表示这次请求来自按住按键产生的自动重复；它既不计数也不重置窗口。
	SQmSelfKillAttempt RegisterKillAttempt(int64_t Now, int64_t WindowTicks, bool Repeated)
	{
		SQmSelfKillAttempt Attempt;
		Attempt.m_Required = TRIPLE_PRESS_COUNT;
		if(!m_Blocking)
		{
			ResetAttempt();
			Attempt.m_Allowed = true;
			return Attempt;
		}
		if(m_Mode != static_cast<int>(EQmSelfKillMode::TRIPLE_PRESS))
			return Attempt;
		if(Repeated || (m_KillPressCount > 0 && Now == m_LastCountedTick))
		{
			Attempt.m_Ignored = true;
			return Attempt;
		}

		const int64_t Window = WindowTicks > 0 ? WindowTicks : 1;
		if(m_KillPressCount <= 0 || Now < m_KillFirstPressTick || Now - m_KillFirstPressTick > Window)
		{
			m_KillPressCount = 1;
			m_KillFirstPressTick = Now;
		}
		else
		{
			++m_KillPressCount;
		}
		m_LastCountedTick = Now;
		Attempt.m_Counted = true;
		Attempt.m_Press = m_KillPressCount;
		if(m_KillPressCount >= TRIPLE_PRESS_COUNT)
		{
			ResetAttempt();
			Attempt.m_Allowed = true;
		}
		return Attempt;
	}

	// 每帧推进；返回 true 表示这一帧刚好自动开启，调用方据此回显提示。
	// 本局只触发一次：之后玩家手动关掉，不会被同一次延迟再打开。
	bool Update(float FrameSeconds)
	{
		if(!m_RoundActive || m_AutoDelaySeconds <= 0 || m_AutoFiredThisRound)
			return false;
		if(FrameSeconds > 0.0f)
			m_RoundSeconds += FrameSeconds;
		if(m_RoundSeconds < static_cast<float>(m_AutoDelaySeconds))
			return false;
		m_AutoFiredThisRound = true;
		// 已经开着就不再重复回显，但延迟仍然算用掉。
		const bool Changed = !m_Blocking;
		m_Blocking = true;
		if(Changed)
			ResetAttempt();
		return Changed;
	}

	// 距自动开启还剩几秒；未启用、已触发或不在对局中时返回 0。
	float SecondsUntilAutoEnable() const
	{
		if(!m_RoundActive || m_AutoDelaySeconds <= 0 || m_AutoFiredThisRound)
			return 0.0f;
		const float Remaining = static_cast<float>(m_AutoDelaySeconds) - m_RoundSeconds;
		return Remaining > 0.0f ? Remaining : 0.0f;
	}

	int AutoDelaySeconds() const { return m_AutoDelaySeconds; }
	bool AutoEnableScheduled() const { return m_AutoDelaySeconds > 0 && !m_AutoFiredThisRound; }

private:
	void ResetAttempt()
	{
		m_KillPressCount = 0;
		m_KillFirstPressTick = 0;
		m_LastCountedTick = 0;
	}

	bool m_ConfiguredEnabled = false;
	int m_AutoDelaySeconds = 0;
	bool m_RoundActive = false;
	bool m_Blocking = false;
	float m_RoundSeconds = 0.0f;
	bool m_AutoFiredThisRound = false;
	int m_Mode = static_cast<int>(EQmSelfKillMode::BLOCK);
	int m_KillPressCount = 0;
	int64_t m_KillFirstPressTick = 0;
	int64_t m_LastCountedTick = 0;
};

#endif
