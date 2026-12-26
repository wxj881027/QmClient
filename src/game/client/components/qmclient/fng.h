#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_FNG_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_FNG_H

#include <base/str.h>

#include <engine/shared/protocol.h>

#include <generated/protocol.h>

#include <algorithm>
#include <array>
#include <span>

namespace QmFng
{
	struct STeamCount
	{
		int m_Known = 0;
		int m_Frozen = 0;

		void Format(char *pBuffer, int Size, int Score, const char *pLabel) const
		{
			if(m_Known > 0 && pLabel)
				str_format(pBuffer, Size, "%d   %s %d/%d", Score, pLabel, m_Frozen, m_Known);
			else
				str_format(pBuffer, Size, "%d", Score);
		}
	};

	struct SFrozenCounts
	{
		STeamCount m_aTeams[2];

		void Observe(int Team, bool Active, bool Extended, int FreezeEnd, int Weapon)
		{
			if(!Active || (Team != TEAM_RED && Team != TEAM_BLUE))
				return;

			// 旧版 FNG2 冻结时切到忍者，带扩展角色信息的服务器则直接给出冻结状态。
			auto &Count = m_aTeams[Team];
			++Count.m_Known;
			if(Extended ? FreezeEnd != 0 : Weapon == WEAPON_NINJA)
				++Count.m_Frozen;
		}
	};

	enum class ECue
	{
		NONE,
		FREEZE,
		SPIKE_1,
		SPIKE_2,
		SPIKE_3,
		SPIKE_4,
		SPIKE_5,
		WIN,
		COUNT,
	};

	inline bool Won(const CNetObj_PlayerInfo &Local, bool TeamPlay, const CNetObj_GameData *pData, std::span<const CNetObj_PlayerInfo *const> Players)
	{
		if(Local.m_Team != TEAM_RED && Local.m_Team != TEAM_BLUE)
			return false;
		if(TeamPlay)
		{
			if(!pData)
				return false;
			return Local.m_Team == TEAM_RED ? pData->m_TeamscoreRed > pData->m_TeamscoreBlue : pData->m_TeamscoreBlue > pData->m_TeamscoreRed;
		}

		bool HasOpponent = false;
		for(const auto *pPlayer : Players)
		{
			if(!pPlayer || pPlayer->m_Team == TEAM_SPECTATORS || pPlayer->m_ClientId == Local.m_ClientId)
				continue;
			if(pPlayer->m_Score >= Local.m_Score)
				return false;
			HasOpponent = true;
		}
		return HasOpponent;
	}

	class CFeedback
	{
		int m_LocalId = -1;
		int m_Team = TEAM_SPECTATORS;
		bool m_TeamPlay = false;
		bool m_GameOver = false;
		int m_Spree = 0;
		int m_LastTick = -1;
		std::array<unsigned char, MAX_CLIENTS> m_aSeen{};

	public:
		bool Active() const { return m_LocalId >= 0; }

		// 只在同一名参赛玩家从对局进入结算时判胜，重连与切换分身不补播。
		ECue ObserveRound(const CNetObj_PlayerInfo &Local, bool TeamPlay, bool GameOver,
			const CNetObj_GameData *pData, std::span<const CNetObj_PlayerInfo *const> Players)
		{
			const bool SamePlayer = Active() && m_LocalId == Local.m_ClientId && m_Team == Local.m_Team && m_TeamPlay == TeamPlay;
			const bool Finished = SamePlayer && !m_GameOver && GameOver;
			if(!SamePlayer || m_GameOver != GameOver)
			{
				m_Spree = 0;
				m_LastTick = -1;
			}
			m_LocalId = Local.m_ClientId;
			m_Team = Local.m_Team;
			m_TeamPlay = TeamPlay;
			m_GameOver = GameOver;
			return Finished && Won(Local, TeamPlay, pData, Players) ? ECue::WIN : ECue::NONE;
		}

		ECue OnKill(const CNetMsg_Sv_KillMsg &Msg, int VictimTeam, int Tick)
		{
			if(m_GameOver || m_LocalId < 0 || m_LocalId >= MAX_CLIENTS || m_Team == TEAM_SPECTATORS ||
				Msg.m_Victim < 0 || Msg.m_Victim >= MAX_CLIENTS || Tick < 0)
				return ECue::NONE;

			// FNG2 用击杀消息区分冰冻、锤救和插刺。被冻结或获救仍属于同一条命。
			const bool Freeze = Msg.m_Weapon == WEAPON_LASER || Msg.m_Weapon == WEAPON_GRENADE;
			if(Msg.m_Victim == m_LocalId)
			{
				if(!Freeze && Msg.m_Weapon != WEAPON_HAMMER)
					m_Spree = 0;
				return ECue::NONE;
			}
			if(Msg.m_Killer != m_LocalId || (VictimTeam != TEAM_RED && VictimTeam != TEAM_BLUE) ||
				(m_TeamPlay && VictimTeam == m_Team) || (!Freeze && Msg.m_Weapon != WEAPON_NINJA))
				return ECue::NONE;

			// 同一 tick 可同时冻住和击败多名玩家；只去掉同目标同类型的重复通知。
			if(m_LastTick != Tick)
			{
				m_aSeen.fill(0);
				m_LastTick = Tick;
			}
			const unsigned char Flag = Freeze ? 1 : 2;
			if(m_aSeen[Msg.m_Victim] & Flag)
				return ECue::NONE;
			m_aSeen[Msg.m_Victim] |= Flag;
			if(Freeze)
				return ECue::FREEZE;

			m_Spree = std::min(m_Spree + 1, 5);
			return static_cast<ECue>(static_cast<int>(ECue::SPIKE_1) + m_Spree - 1);
		}
	};
}

#endif
