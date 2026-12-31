#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SPECTATOR_CURSOR_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SPECTATOR_CURSOR_H

#include <base/math.h>
#include <base/vmath.h>

#include <algorithm>
#include <array>
#include <optional>

// 即使本地游玩时收到扩展瞄准信息，准星仍由实体鼠标控制。录像中则可以直接使用录下的世界目标。
struct SQmSpectatorCursorView
{
	bool m_Playback;
	bool m_LocalCharacter;
	bool m_Following;
	bool m_Enabled;

	std::optional<vec2> Select(std::optional<vec2> WorldTarget) const
	{
		if(!m_Enabled || (!m_Playback && (m_LocalCharacter || !m_Following)))
			return std::nullopt;
		return WorldTarget;
	}
};

// 旁观准星采样由服务器时刻驱动。显示帧只在越过样本边界时重选三点窗口，
// 镜头跟随和 HUD 投影读取这一帧的同一个目标。
class CSpectatorCursorTrack
{
	static constexpr int CAPACITY = 8;
	static constexpr int WINDOW = 3;
	static constexpr double INTERP_DELAY = 4.25;
	static constexpr double REST_THRESHOLD = 3.0;

	struct SPoint
	{
		double m_Time;
		vec2 m_Target;
	};
	std::array<SPoint, CAPACITY> m_aPoints{};
	int m_Begin = 0;
	int m_Count = 0;
	int m_Owner = -1;
	int m_Connection = -1;
	int m_LastTick = -1;
	vec2 m_LastTarget{0.0f, 0.0f};
	int m_WindowEnd = -1;
	double m_aTime[WINDOW]{};
	vec2 m_aData[WINDOW]{};
	bool m_Constant = false;

	const SPoint &At(int Index) const { return m_aPoints[(m_Begin + Index) % CAPACITY]; }

	void Append(double Tick, vec2 Target)
	{
		if(m_Count == CAPACITY)
		{
			m_Begin = (m_Begin + 1) % CAPACITY;
			--m_Count;
		}
		m_aPoints[(m_Begin + m_Count) % CAPACITY] = {Tick, Target};
		++m_Count;
		m_WindowEnd = -1;
	}

	void Observe(int Tick, vec2 Target)
	{
		if(m_Count && Tick == m_LastTick && Target == m_LastTarget)
			return;
		m_LastTick = Tick;
		m_LastTarget = Target;
		if(!m_Count)
			Append(Tick - INTERP_DELAY, Target);

		const auto &Last = At(m_Count - 1);
		if(Last.m_Time == Tick)
		{
			// 同一拍被修正时原位替换。两个时间相同的点不能一起交给多项式插值。
			m_aPoints[(m_Begin + m_Count - 1) % CAPACITY].m_Target = Target;
			m_WindowEnd = -1;
		}
		else if(Last.m_Target != Target || Last.m_Time + REST_THRESHOLD < Tick)
			Append(Tick, Target);
	}

	void SelectWindow(double DisplayTime)
	{
		if(m_WindowEnd >= 0 &&
			(m_WindowEnd == 0 || At(m_WindowEnd - 1).m_Time <= DisplayTime) &&
			(m_WindowEnd == m_Count || At(m_WindowEnd).m_Time > DisplayTime))
			return;
		m_WindowEnd = 0;
		while(m_WindowEnd < m_Count && At(m_WindowEnd).m_Time <= DisplayTime)
			++m_WindowEnd;
		for(int i = 0; i < WINDOW; ++i)
		{
			const int Offset = i - (WINDOW - 1);
			const int Index = m_WindowEnd + Offset;
			const auto &Sample = At(std::clamp(Index, 0, m_Count - 1));
			m_aTime[i] = Sample.m_Time;
			if(Index < 0)
				m_aTime[i] += REST_THRESHOLD * Offset;
			else if(Index >= m_Count)
				m_aTime[i] += REST_THRESHOLD * (Offset + 1);
			m_aData[i] = Sample.m_Target;
		}
		m_Constant = m_aData[0] == m_aData[1] && m_aData[1] == m_aData[2];
	}

public:
	void Clear()
	{
		m_Begin = m_Count = 0;
		m_WindowEnd = m_Owner = m_Connection = m_LastTick = -1;
	}

	vec2 Sample(int Connection, int Owner, int Tick, vec2 Target, double IntraSincePrev)
	{
		if(Owner != m_Owner || Connection != m_Connection || Tick < m_LastTick)
		{
			Clear();
			m_Owner = Owner;
			m_Connection = Connection;
		}
		Observe(Tick, Target);
		const double DisplayTime = Tick - INTERP_DELAY + IntraSincePrev;
		SelectWindow(DisplayTime);
		if(m_Constant)
			return m_aData[0];
		return mix_polynomial(m_aTime, m_aData, WINDOW, DisplayTime, vec2(0, 0));
	}
};

#endif
