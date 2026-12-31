#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_PRACTICE_INPUT_LOCK_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_PRACTICE_INPUT_LOCK_H

#include <game/client/components/qmclient/practice_branch_state.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

// 服务器保存进入练习时的输入。控制层在写入预测、分身和网络之前处理动作交接，
// 同一个实体的开火和两种切枪计数始终来自同一条时间线。
class CPracticeInputLock
{
public:
	struct SActionSample
	{
		bool m_Blocked = false;
		bool m_KeepHeld = false;
		bool m_Send = false;

		// 只给下一次实体按键采样保留按住位。已发布的计数和复制移动的基准仍然是松开。
		void RestoreHeld(CNetObj_PlayerInput &Physical) const
		{
			if(m_KeepHeld)
				Physical.m_Fire |= 1;
		}
	};

private:
	struct SActionWindow
	{
		SQmInputCounters m_Released{};
		int m_Remaining = 0;
		bool m_WaitRelease = false;
		std::optional<int> m_LastTick{};

		bool Active() const { return m_Remaining > 0 || m_WaitRelease; }

		SActionSample Consume(CNetObj_PlayerInput &Input, int Tick, bool WaitForRelease, int64_t Steps)
		{
			const bool Repeated = m_LastTick == Tick;
			if(!Active() && !Repeated)
			{
				m_LastTick.reset();
				return {};
			}
			const bool Held = WaitForRelease && (Input.m_Fire & 1);
			const bool Send = !Repeated && (m_Remaining > 0 || (m_WaitRelease && !Held));
			// 同拍补采样不会缩短窗口。第二拍才按住也要等待真实松开。
			if(!Repeated && m_Remaining > 0)
				m_Remaining -= static_cast<int>(std::clamp<int64_t>(Steps, 1, m_Remaining));
			m_LastTick = Tick;
			m_WaitRelease = Held;
			QmPracticeSuppressActionInput(Input, m_Released);
			return {true, Held, Send};
		}
	};

	struct SConnection
	{
		CNetObj_PlayerInput m_Locked{};
		std::optional<SQmInputCounters> m_Released{};
		SActionWindow m_Window{};
		bool m_HasLock = false;
		bool m_PendingSend = false;
	};
	std::array<SConnection, NUM_DUMMIES> m_aConnections{};

	static bool Valid(int Slot) { return Slot >= 0 && Slot < NUM_DUMMIES; }

public:
	// 退出时保留每条连接最后锁定的计数。换图、重新连接和丢弃分身则撤销对应的记录。
	void Reset()
	{
		ClearLocks();
		for(auto &Connection : m_aConnections)
			Connection.m_Window = {};
	}

	void Forget(int Slot)
	{
		if(Valid(Slot))
			m_aConnections[Slot] = {};
	}

	void ClearLocks()
	{
		for(auto &Connection : m_aConnections)
		{
			Connection.m_Locked = {};
			Connection.m_HasLock = false;
			Connection.m_PendingSend = false;
		}
	}

	void RequestSend(int Slot)
	{
		if(Valid(Slot))
			m_aConnections[Slot].m_PendingSend = true;
	}

	// 练习期间先生成真实连接的锁定输入，再把同一份结果交给输入环和发包。
	void PrepareServerInput(CNetObj_PlayerInput &Input, int Slot) const
	{
		if(!Valid(Slot))
			return;
		const auto &Connection = m_aConnections[Slot];
		if(Connection.m_HasLock)
			Input = Connection.m_Locked;
		else
			QmNeutralizePracticeInput(Input);
	}

	bool TakeServerInput(int Slot, bool Force, CNetObj_PlayerInput &Input)
	{
		if(!Valid(Slot) || (!Force && !m_aConnections[Slot].m_PendingSend))
			return false;
		m_aConnections[Slot].m_PendingSend = false;
		Input = {};
		PrepareServerInput(Input, Slot);
		return true;
	}

	bool Capture(int Slot, const CNetObj_PlayerInput &ServerInput, int WantedWeapon = 0)
	{
		if(!Valid(Slot))
			return false;
		auto &Connection = m_aConnections[Slot];
		Connection.m_Locked = QmBuildPracticeServerLockedInput(ServerInput, WantedWeapon);
		Connection.m_Released = SQmInputCounters::From(Connection.m_Locked);
		Connection.m_HasLock = true;
		Connection.m_Window = {};
		return true;
	}

	bool HasLockedInput(int Slot) const { return Valid(Slot) && m_aConnections[Slot].m_HasLock; }

	SQmInputCounters Released(int Slot) const
	{
		return Valid(Slot) ? m_aConnections[Slot].m_Released.value_or(SQmInputCounters{}) : SQmInputCounters{};
	}

	void BeginPostPracticeSuppression(int Ticks)
	{
		for(auto &Connection : m_aConnections)
		{
			if(Connection.m_Released)
				Connection.m_Window = {*Connection.m_Released, Ticks};
		}
	}

	void BeginPracticeSuppression(int Slot, SQmInputCounters Released, int Ticks)
	{
		if(Valid(Slot))
			m_aConnections[Slot].m_Window = {Released, Ticks};
	}

	bool HasWindow(int Slot) const
	{
		if(!Valid(Slot))
			return false;
		const auto &Window = m_aConnections[Slot].m_Window;
		return Window.Active() || Window.m_LastTick.has_value();
	}

	bool Suppressing(int Slot) const { return Valid(Slot) && m_aConnections[Slot].m_Window.Active(); }

	void Preview(int Slot, CNetObj_PlayerInput &Input) const
	{
		if(Suppressing(Slot))
			QmPracticeSuppressActionInput(Input, m_aConnections[Slot].m_Window.m_Released);
	}

	SActionSample Consume(int Slot, CNetObj_PlayerInput &Input, int Tick, bool WaitForRelease = true, int64_t Steps = 1)
	{
		if(!Valid(Slot))
			return {};
		return m_aConnections[Slot].m_Window.Consume(Input, Tick, WaitForRelease, Steps);
	}
};

#endif
