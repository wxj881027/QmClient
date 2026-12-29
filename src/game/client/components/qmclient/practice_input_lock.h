#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_PRACTICE_INPUT_LOCK_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_PRACTICE_INPUT_LOCK_H

#include <game/client/components/qmclient/practice_branch_state.h>

#include <array>

// 发往真实服务器的输入锁。练习期间服务器只看到进入练习时的输入状态，
// 退出后的短时间内再压制动作请求，避免落地瞬间挥锤/开枪。
//
// 以前这四个数组和两段分支直接写在 CFastPractice 的发送路径里，规则只能靠
// 实机复现验证；抽出来后 PrepareForSend 成为唯一入口，可以被行为测试直接覆盖。
class CPracticeInputLock
{
public:
	// 会话重置：锁定输入与退出后压制窗口清空。
	// 保留服务器开火计数，供 Disable 在重置后压制退出时的输入。
	void Reset()
	{
		ClearLocks();
		m_aPostPracticeSuppressTicks.fill(0);
		m_aPostPracticeWaitFireRelease.fill(false);
	}

	void Forget(int Slot)
	{
		m_aLockedInputs[Slot] = {};
		m_aHasLockedInputs[Slot] = false;
		m_aPendingSend[Slot] = false;
		m_aReleased[Slot] = {};
		m_aPostPracticeSuppressTicks[Slot] = 0;
		m_aPostPracticeWaitFireRelease[Slot] = false;
	}

	void ClearLocks()
	{
		m_aLockedInputs = {};
		m_aHasLockedInputs.fill(false);
		m_aPendingSend.fill(false);
	}

	// 控制层按本地 tick 采样，网络恢复时只需发送一次锁定状态，不能补发练习动作。
	void RequestSend(int Slot)
	{
		if(Slot >= 0 && Slot < NUM_DUMMIES)
			m_aPendingSend[Slot] = true;
	}

	bool TakeServerInput(int Slot, bool Force, CNetObj_PlayerInput &Input)
	{
		if(Slot < 0 || Slot >= NUM_DUMMIES || (!Force && !m_aPendingSend[Slot]))
			return false;
		m_aPendingSend[Slot] = false;
		Input = {};
		PrepareForSend(Input, Slot, true);
		return true;
	}

	// 记录服务器输入锁；已经锁过的槽位由调用方判断是否跳过。
	// WantedWeapon 是协议里的 1-based 武器号，0 表示不请求切换。
	bool Capture(int Slot, const CNetObj_PlayerInput &ServerInput, int WantedWeapon = 0)
	{
		if(Slot < 0 || Slot >= NUM_DUMMIES)
			return false;
		m_aLockedInputs[Slot] = QmBuildPracticeServerLockedInput(ServerInput, WantedWeapon);
		// 退出时接续这条连接实际锁定的计数，练习中的开火和旁观都不能覆盖它。
		m_aReleased[Slot] = SQmInputCounters::From(m_aLockedInputs[Slot]);
		m_aHasLockedInputs[Slot] = true;
		return true;
	}

	bool HasLockedInput(int Slot) const
	{
		return Slot >= 0 && Slot < NUM_DUMMIES && m_aHasLockedInputs[Slot];
	}

	SQmInputCounters Released(int Slot) const
	{
		return Slot >= 0 && Slot < NUM_DUMMIES ? m_aReleased[Slot] : SQmInputCounters{};
	}

	// 退出练习后按槽位压制的 tick 数；每个槽位独立倒计时。
	void BeginPostPracticeSuppression(int Ticks)
	{
		m_aPostPracticeSuppressTicks.fill(Ticks);
		m_aPostPracticeWaitFireRelease.fill(true);
	}

	// 发包前的输入处理：
	//   练习中  —— 有锁定输入就用锁定输入，否则发中性输入；
	//   已退出  —— 在压制窗口内改写动作请求并递减倒计时。
	void PrepareForSend(CNetObj_PlayerInput &Input, int Slot, bool Enabled)
	{
		if(Slot < 0 || Slot >= NUM_DUMMIES)
			return;
		if(!Enabled)
		{
			// 退出练习时如果开火键还按着，直接放行会被服务器当成一次新的按下。
			// 先保持压制，等真实输入完全松开后再交还控制权。
			if(m_aPostPracticeWaitFireRelease[Slot])
			{
				// m_Fire 是计数器，只有 bit0 表示本 tick 按下；偶数（包括已释放
				// 计数器 2/4…）仍然是松开状态，不能用整个位图判断。
				const bool FireHeld = (Input.m_Fire & 1) != 0;
				QmPracticeSuppressActionInput(Input, m_aReleased[Slot]);
				if(!FireHeld)
					m_aPostPracticeWaitFireRelease[Slot] = false;
				if(m_aPostPracticeSuppressTicks[Slot] > 0)
					m_aPostPracticeSuppressTicks[Slot]--;
				return;
			}
			if(m_aPostPracticeSuppressTicks[Slot] > 0)
			{
				QmPracticeSuppressActionInput(Input, m_aReleased[Slot]);
				m_aPostPracticeSuppressTicks[Slot]--;
			}
			return;
		}
		if(m_aHasLockedInputs[Slot])
			Input = m_aLockedInputs[Slot];
		else
			QmNeutralizePracticeInput(Input);
	}

private:
	std::array<CNetObj_PlayerInput, NUM_DUMMIES> m_aLockedInputs{};
	std::array<bool, NUM_DUMMIES> m_aHasLockedInputs{};
	std::array<bool, NUM_DUMMIES> m_aPendingSend{};
	std::array<SQmInputCounters, NUM_DUMMIES> m_aReleased{};
	std::array<int, NUM_DUMMIES> m_aPostPracticeSuppressTicks{};
	std::array<bool, NUM_DUMMIES> m_aPostPracticeWaitFireRelease{};
};

#endif
