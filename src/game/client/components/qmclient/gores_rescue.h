#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_GORES_RESCUE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_GORES_RESCUE_H

#include <base/time.h>
#include <base/vmath.h>

#include <game/teamscore.h>

#include <array>
#include <cstdint>
#include <limits>

namespace qm_gores_rescue
{
	struct SPlayer
	{
		int m_Team = -1;
		vec2 m_Position{};
		bool m_Playing = false;
		bool m_Local = false;
		bool m_Frozen = false;
	};

	template<typename F>
	int NearestTeammate(const SPlayer &Local, F &&PlayerAt)
	{
		if(!Local.m_Playing || Local.m_Team < TEAM_FLOCK || Local.m_Team >= NUM_DDRACE_TEAMS)
			return -1;
		float BestDistance = std::numeric_limits<float>::max();
		int BestId = -1;
		for(int Id = 0; Id < MAX_CLIENTS; ++Id)
		{
			const SPlayer Player = PlayerAt(Id);
			if(!Player.m_Playing || Player.m_Local || Player.m_Frozen || Player.m_Team != Local.m_Team)
				continue;
			const float Distance = length_squared(Player.m_Position - Local.m_Position);
			if(Distance < BestDistance)
			{
				BestDistance = Distance;
				BestId = Id;
			}
		}
		return BestId;
	}

	class CRescue
	{
		struct SFall
		{
			int m_ClientId = -1;
			int64_t m_Since = -1;
			bool m_Handled = false;
		};
		std::array<SFall, 2> m_aFalls{};
		int64_t m_LastSent = -1;

	public:
		void ResetSession()
		{
			m_aFalls = {};
		}

		void Suspend()
		{
			// 暂停或关掉开关不算获救，恢复后不能对同一次落水重复发信。
			for(auto &Fall : m_aFalls)
				Fall.m_Since = -1;
		}

		// 每个账号单独跟踪冻结，只有当前操作的账号可以求救，两者共用发送冷却。
		template<typename F>
		bool Observe(int Connection, int ClientId, bool Frozen, bool Controlled, int64_t Now, F &&TrySend)
		{
			if(Connection < 0 || Connection >= (int)m_aFalls.size())
				return false;
			auto &Fall = m_aFalls[Connection];
			if(!Frozen || ClientId < 0 || ClientId >= MAX_CLIENTS)
			{
				Fall = {};
				return false;
			}
			if(Fall.m_ClientId != ClientId)
				Fall = {ClientId, Now, false};
			else if(Fall.m_Since < 0)
				Fall.m_Since = Now;
			if(!Controlled)
				Fall.m_Handled = true;
			if(Fall.m_Handled || Now - Fall.m_Since < 3 * time_freq())
				return false;

			// 到期只选一次人。无人可救、冷却中或发送失败都不补发过时的求救。
			Fall.m_Handled = true;
			if((m_LastSent >= 0 && Now - m_LastSent < 30 * time_freq()) || !TrySend())
				return false;
			m_LastSent = Now;
			return true;
		}
	};
}

#endif
