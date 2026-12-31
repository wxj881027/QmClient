#ifndef ENGINE_SHARED_TRANSLATION_CONTEXT_H
#define ENGINE_SHARED_TRANSLATION_CONTEXT_H

#include <engine/client/enums.h>
#include <engine/shared/protocol.h>

#include <generated/protocol7.h>

#include <cstdint>

class CTranslationContext
{
	int m_Watching = 0;
	uint64_t m_DeadRevision = 0;

public:
	CTranslationContext()
	{
		Reset();
	}

	void Reset();

	// 翻译新快照、分身消息和玩家退出时立即更新，显示端无需反复遍历整个连接。
	void SetPlayerFlags7(int Id, int Flags)
	{
		int &Old = m_aClients[Id].m_PlayerFlags7;
		const int Changed = Old ^ Flags;
		if(Changed & protocol7::PLAYERFLAG_WATCHING)
			m_Watching += Flags & protocol7::PLAYERFLAG_WATCHING ? 1 : -1;
		if(Changed & protocol7::PLAYERFLAG_DEAD)
			++m_DeadRevision;
		Old = Flags;
	}

	void DropClient(int Id)
	{
		SetPlayerFlags7(Id, 0);
		m_aClients[Id].Reset();
	}

	uint64_t DeadRevision() const { return m_DeadRevision; }

	int SpectatorCount(int Main, int Dummy) const
	{
		const auto Watching = [this](int Id) {
			return Id >= 0 && Id < MAX_CLIENTS && (m_aClients[Id].m_PlayerFlags7 & protocol7::PLAYERFLAG_WATCHING);
		};
		return m_Watching - Watching(Main) - (Main != Dummy && Watching(Dummy));
	}

	// this class is not used
	// it could be used in the in game menu
	// to grey out buttons and similar
	//
	// but that can not be done without mixing it
	// into the 0.6 code so it is out of scope for ddnet
	class CServerSettings
	{
	public:
		bool m_KickVote;
		int m_KickMin;
		bool m_SpecVote;
		bool m_TeamLock;
		bool m_TeamBalance;
		int m_PlayerSlots;

		CServerSettings()
		{
			Reset();
		}

		void Reset()
		{
			m_KickVote = false;
			m_KickMin = 0;
			m_SpecVote = false;
			m_TeamLock = false;
			m_TeamBalance = false;
			m_PlayerSlots = 0;
		}

	} m_ServerSettings;

	class CClientData
	{
	public:
		CClientData()
		{
			Reset();
		}

		void Reset()
		{
			m_Active = false;

			m_aName[0] = '\0';
			m_aClan[0] = '\0';
			m_Country = CountryCode::DEFAULT;
			m_Team = 0;
			m_PlayerFlags7 = 0;
		}

		bool m_Active;

		char m_aName[MAX_NAME_LENGTH];
		char m_aClan[MAX_CLAN_LENGTH];
		int m_Country;
		int m_Team;
		int m_PlayerFlags7;
	};

	CClientData m_aClients[MAX_CLIENTS];
	int m_aDamageTaken[MAX_CLIENTS];
	float m_aDamageTakenTick[MAX_CLIENTS];

	int m_aLocalClientId[NUM_DUMMIES];

	bool m_ShouldSendGameInfo;
	int m_GameStateFlags7;
	// 0.7 game flags
	// use in combination with protocol7::GAMEFLAG_*
	// for example protocol7::GAMEFLAG_TEAMS
	int m_GameFlags;
	int m_ScoreLimit;
	int m_TimeLimit;
	int m_MatchNum;
	int m_MatchCurrent;

	int m_MapdownloadTotalsize;
	int m_MapDownloadChunkSize;
	int m_MapDownloadChunksPerRequest;

	int m_FlagCarrierBlue;
	int m_FlagCarrierRed;
	int m_TeamscoreRed;
	int m_TeamscoreBlue;

	int m_GameStartTick7;
	int m_GameStateEndTick7;
};

#endif
