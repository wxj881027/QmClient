#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SELF_KILL_PROTECTION_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SELF_KILL_PROTECTION_H

#include <base/vmath.h>

#include <engine/client/enums.h>

#include <array>
#include <chrono>
#include <optional>

// 自杀保护的状态机。
//
// 默认关闭。启用后也要等本次跑图过了起点才拦截本地 kill。
// 进图后的自动开启只影响本局；主 Tee 和分身各自记录是否过了起点。
class CQmSelfKillProtection
{
public:
	struct SRaceObservation
	{
		int m_ClientId;
		int m_Tick;
		std::optional<vec2> m_Position;
		bool m_Paused;
		bool m_ServerStarted;
	};

	// 次数为零时保持锁定，直到玩家关闭保护。
	void Configure(bool Enabled, int DelaySeconds, int PressesToConfirm = 0)
	{
		m_AutoDelaySeconds = DelaySeconds > 0 ? DelaySeconds : 0;
		if(PressesToConfirm != m_PressesToConfirm)
		{
			m_PressesToConfirm = PressesToConfirm;
			ResetPresses();
		}
		if(Enabled != m_ConfiguredEnabled || !m_RoundActive)
			SetEnabled(Enabled);
		m_ConfiguredEnabled = Enabled;
	}

	void BeginRound() { ResetRound(true); }
	void EndRound() { ResetRound(false); }

	void SetEnabled(bool Enabled)
	{
		if(m_Enabled != Enabled)
			ResetPresses();
		m_Enabled = Enabled;
	}

	bool Enabled() const { return m_Enabled; }

	void ResetPresses() { m_Confirmation = {}; }

	void ResetRace(int Connection)
	{
		SRunner &Runner = m_aRunners[Connection];
		if(Runner.m_Started && m_Confirmation.Targets(Connection))
			ResetPresses();
		Runner = {};
	}

	template<typename FIsStartLine>
	void ObserveRace(int Connection, const SRaceObservation &Observation, FIsStartLine &&IsStartLine)
	{
		SRunner &Runner = m_aRunners[Connection];
		if(Runner.m_ClientId == Observation.m_ClientId && Runner.m_Tick == Observation.m_Tick)
			return;
		if(Runner.m_ClientId != Observation.m_ClientId || Runner.m_Tick > Observation.m_Tick ||
			(!Observation.m_Position && !Observation.m_Paused))
			ResetRace(Connection);

		Runner.m_ClientId = Observation.m_ClientId;
		Runner.m_Tick = Observation.m_Tick;
		if(Observation.m_Paused || !Observation.m_Position)
		{
			Runner.m_Position.reset();
			return;
		}

		const vec2 Pos = *Observation.m_Position;
		if(!Runner.m_Started &&
			(Observation.m_ServerStarted || (Runner.m_Position && *Runner.m_Position != Pos && IsStartLine(*Runner.m_Position, Pos))) &&
			!IsStartLine(Pos, Pos))
		{
			Runner.m_Started = true;
			if(m_Confirmation.Targets(Connection))
				ResetPresses();
		}
		Runner.m_Position = Pos;
	}

	bool BlocksKill(int Connection, bool CopyMoves, std::chrono::nanoseconds Now, bool Repeated = false)
	{
		const bool Started = m_aRunners[Connection].m_Started || (CopyMoves && m_aRunners[!Connection].m_Started);
		if(!m_RoundActive || !m_Enabled || !Started)
		{
			ResetPresses();
			return false;
		}
		if(m_PressesToConfirm == 0 || Repeated)
			return true;

		if(m_Confirmation.m_Connection != Connection || m_Confirmation.m_CopyMoves != CopyMoves)
			m_Confirmation = {Connection, CopyMoves};
		if(const auto LastPress = m_Confirmation.m_LastPress)
		{
			// 一次输入可能执行多个 kill 命令，同一帧只算一次。
			if(Now == *LastPress)
				return true;
			if(Now < *LastPress || Now - *LastPress > std::chrono::milliseconds(500))
				m_Confirmation.m_Count = 0;
		}
		m_Confirmation.m_LastPress = Now;
		if(++m_Confirmation.m_Count < m_PressesToConfirm)
			return true;

		m_Confirmation.m_Count = 0;
		return false;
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
		const bool Changed = !m_Enabled;
		SetEnabled(true);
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
	void ResetRound(bool InRound)
	{
		m_RoundActive = InRound;
		m_RoundSeconds = 0.0f;
		m_AutoFiredThisRound = false;
		m_Enabled = m_ConfiguredEnabled;
		m_aRunners = {};
		ResetPresses();
	}

	struct SRunner
	{
		int m_ClientId = -1;
		int m_Tick = -1;
		std::optional<vec2> m_Position;
		bool m_Started = false;
	};

	struct SConfirmation
	{
		int m_Connection = -1;
		bool m_CopyMoves = false;
		int m_Count = 0;
		std::optional<std::chrono::nanoseconds> m_LastPress{};

		bool Targets(int Connection) const { return m_Connection == Connection || m_CopyMoves; }
	};

	bool m_ConfiguredEnabled = false;
	int m_AutoDelaySeconds = 0;
	bool m_RoundActive = false;
	bool m_Enabled = false;
	float m_RoundSeconds = 0.0f;
	bool m_AutoFiredThisRound = false;
	int m_PressesToConfirm = 0;
	std::array<SRunner, NUM_DUMMIES> m_aRunners{};
	SConfirmation m_Confirmation;
};

#endif
