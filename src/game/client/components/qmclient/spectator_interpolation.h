#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SPECTATOR_INTERPOLATION_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SPECTATOR_INTERPOLATION_H

#include <base/vmath.h>

#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <algorithm>
#include <cstdint>

// 只保存跟随观战用的渲染副本，不持有引擎快照的指针。
class CQmSpectatorInterpolation
{
	// 最高每 tick 一份快照，保留两 tick 缓冲和恢复时的追帧余量。
	static constexpr int HISTORY_SIZE = 5;
	static constexpr double MIN_DELAY = static_cast<double>(SERVER_TICK_SPEED) * 0.020;
	static constexpr double MAX_DELAY = static_cast<double>(SERVER_TICK_SPEED) * 0.040;

	struct CSample
	{
		int m_Tick;
		vec2 m_Camera;
		CNetObj_Character m_aCharacters[MAX_CLIENTS];
	};

	CSample m_aSamples[HISTORY_SIZE]{};
	bool m_aActive[MAX_CLIENTS]{};
	int m_Count = 0;
	int m_Newest = 0;
	int m_Target = -1;
	int m_Prev = 0;
	int m_Cur = 0;
	uint64_t m_Revision = 0;
	float m_Intra = 0.0f;
	double m_LastGameTick = 0.0;
	double m_RenderTick = 0.0;
	double m_Delay = MIN_DELAY;

	int Index(int Age) const { return (m_Newest + HISTORY_SIZE - Age) % HISTORY_SIZE; }

	static bool Discontinuous(const CNetObj_Character &Prev, const CNetObj_Character &Cur, int Ticks)
	{
		// 快照没有通用传送标记。给高速移动留出速度对应的距离和两格误差。
		const float Speed = std::max(length(vec2(Prev.m_VelX, Prev.m_VelY)), length(vec2(Cur.m_VelX, Cur.m_VelY))) / 256.0f;
		return distance(vec2(Prev.m_X, Prev.m_Y), vec2(Cur.m_X, Cur.m_Y)) > std::max(128.0f, Speed * Ticks + 64.0f);
	}

public:
	void Reset() { m_Count = 0; }
	bool Active() const { return m_Count > 0; }
	float Intra() const { return m_Intra; }
	uint64_t Revision() const { return Active() ? m_Revision : 0; }

	template<typename TCharacterInfo>
	void Push(int Tick, int Target, vec2 Camera, const TCharacterInfo (&aCharacters)[MAX_CLIENTS])
	{
		if(Tick < 0 || Target < 0 || Target >= MAX_CLIENTS || !aCharacters[Target].m_Active)
		{
			Reset();
			return;
		}

		const CSample &Last = m_aSamples[m_Newest];
		const int Delta = Tick - Last.m_Tick;
		if(Active())
		{
			if(Target != m_Target || Delta < 0 || Delta > SERVER_TICK_SPEED / 5 ||
				Discontinuous(Last.m_aCharacters[Target], aCharacters[Target].m_Cur, Delta))
				Reset();
			else if(Delta == 0)
				return;
		}

		if(!Active())
		{
			m_Target = Target;
			m_LastGameTick = Tick;
			m_RenderTick = Tick;
			m_Delay = MIN_DELAY;
		}

		const int Next = (m_Newest + 1) % HISTORY_SIZE;
		CSample &Sample = m_aSamples[Next];
		Sample.m_Tick = Tick;
		Sample.m_Camera = Camera;
		for(int i = 0; i < MAX_CLIENTS; ++i)
		{
			const bool WasActive = m_aActive[i];
			m_aActive[i] = aCharacters[i].m_Active;
			if(!m_aActive[i])
				continue;
			Sample.m_aCharacters[i] = aCharacters[i].m_Cur;
			// 其他人的重生和传送只截断自己的轨迹，不打断正在跟随的镜头。
			if(Active() && i != Target && (!WasActive || Discontinuous(Last.m_aCharacters[i], Sample.m_aCharacters[i], Delta)))
			{
				for(int Age = 0; Age < m_Count; ++Age)
					m_aSamples[Index(Age)].m_aCharacters[i] = Sample.m_aCharacters[i];
			}
		}
		m_Newest = Next;
		m_Count = std::min(m_Count + 1, HISTORY_SIZE);
		// 历史槽可能复用，其他角色的传送也可能改写已有样本。
		++m_Revision;
	}

	// 每帧只选一次相邻样本，镜头、角色和钩子共用相同的插值系数。
	vec2 Advance(double GameTick)
	{
		const int Latest = m_aSamples[m_Newest].m_Tick;
		const double Elapsed = std::max(0.0, GameTick - m_LastGameTick);
		m_LastGameTick = std::max(m_LastGameTick, GameTick);
		// 快照迟到时增加缓冲，恢复后每秒收回 10 ms。数据耗尽就停在最新位置。
		m_Delay = std::clamp(std::max(m_Delay - Elapsed * 0.01, GameTick - Latest), MIN_DELAY, MAX_DELAY);
		const double Desired = std::min(GameTick - m_Delay, static_cast<double>(Latest));
		// 游戏时间校正不能倒放。断流后逐步追上，历史已被覆盖时从最早可用点继续。
		m_RenderTick = std::max(m_RenderTick, std::min(Desired, m_RenderTick + Elapsed * 1.1));
		m_RenderTick = std::max(m_RenderTick, static_cast<double>(m_aSamples[Index(m_Count - 1)].m_Tick));

		const int Previous = m_Prev;
		const int Current = m_Cur;
		m_Prev = m_Cur = m_Newest;
		for(int Age = 1; Age < m_Count; ++Age)
		{
			m_Cur = m_Prev;
			m_Prev = Index(Age);
			if(m_aSamples[m_Prev].m_Tick <= m_RenderTick)
				break;
		}
		if(m_Prev != Previous || m_Cur != Current)
			++m_Revision;
		const CSample &Prev = m_aSamples[m_Prev];
		const CSample &Cur = m_aSamples[m_Cur];
		m_Intra = m_Prev == m_Cur ? 0.0f : static_cast<float>((m_RenderTick - Prev.m_Tick) / (Cur.m_Tick - Prev.m_Tick));
		return mix(Prev.m_Camera, Cur.m_Camera, m_Intra);
	}

	void ReadCharacter(int ClientId, CNetObj_Character &Prev, CNetObj_Character &Cur) const
	{
		Prev = m_aSamples[m_Prev].m_aCharacters[ClientId];
		Cur = m_aSamples[m_Cur].m_aCharacters[ClientId];
	}

	vec2 Position(const CNetObj_Character &Prev, const CNetObj_Character &Cur) const
	{
		return mix(vec2(Prev.m_X, Prev.m_Y), vec2(Cur.m_X, Cur.m_Y), m_Intra);
	}
};

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_SPECTATOR_INTERPOLATION_H
