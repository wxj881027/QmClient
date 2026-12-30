#include "vote_automation_component.h"

#include <base/str.h>

#include <engine/client.h>
#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/client/components/qmclient/auto_vote.h>
#include <game/client/gameclient.h>

#include <algorithm>
#include <cinttypes>

void CQmVoteAutomation::OnMessage(int MsgType, void *pRawMsg)
{
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
		return;
	if(MsgType != NETMSGTYPE_SV_VOTESET)
		return;

	const int LocalId = GameClient()->m_aLocalIds[g_Config.m_ClDummy]; // Do not care about spec behaviour
	const bool Afk = LocalId >= 0 && GameClient()->m_aClients[LocalId].m_Afk; // TODO Depends on server afk time
	CNetMsg_Sv_VoteSet *pMsg = (CNetMsg_Sv_VoteSet *)pRawMsg;
	if(!pMsg->m_Timeout || Afk)
		return;

	char aDescription[VOTE_DESC_LENGTH];
	char aReason[VOTE_REASON_LENGTH];
	str_copy(aDescription, pMsg->m_pDescription);
	str_copy(aReason, pMsg->m_pReason);
	bool KickVote = str_startswith(aDescription, "Kick ") != 0 ? true : false;
	bool SpecVote = str_startswith(aDescription, "Pause ") != 0 ? true : false;
	bool SettingVote = !KickVote && !SpecVote;
	bool RandomMapVote = SettingVote && str_find_nocase(aDescription, "random");
	bool MapCoolDown = SettingVote && (str_find_nocase(aDescription, "change map") || str_find_nocase(aDescription, "no not change map"));
	bool CategoryVote = SettingVote && (str_find_nocase(aDescription, "☐") || str_find_nocase(aDescription, "☒"));
	bool FunVote = SettingVote && str_find_nocase(aDescription, "funvote");
	bool MapVote = SettingVote && !RandomMapVote && !MapCoolDown && !CategoryVote && !FunVote && (str_find_nocase(aDescription, "Map:") || str_find_nocase(aDescription, "★") || str_find_nocase(aDescription, "✰"));

	const int AutoMapVote = std::clamp(g_Config.m_QmAutoVoteWhenFar, 0, 2);
	if(AutoMapVote == 0 || (!MapVote && !RandomMapVote))
		return;

	int64_t RaceTime = 0;
	if(GameClient()->m_Snap.m_pGameInfoObj && GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_RACETIME)
		RaceTime = ((int64_t)Client()->GameTick(g_Config.m_ClDummy) + GameClient()->m_Snap.m_pGameInfoObj->m_WarmupTimer) / Client()->GameTickSpeed();

	if(RaceTime / 60 < g_Config.m_QmAutoVoteWhenFarTime)
		return;

	// 0.6 投票描述不含可靠发起人；0.7 使用翻译消息携带的 ID。
	const int CallerId = Client()->IsSixup() && m_VoteCallerId >= 0 && m_VoteCallerId < MAX_CLIENTS && GameClient()->m_aClients[m_VoteCallerId].m_Active ? m_VoteCallerId : -1;
	const int LocalTeam = LocalId >= 0 ? GameClient()->m_Teams.Team(LocalId) : 0;
	const int CallerTeam = CallerId >= 0 ? GameClient()->m_Teams.Team(CallerId) : 0;
	const bool Friend = CallerId >= 0 && GameClient()->m_aClients[CallerId].m_Friend;
	const int Choice = QmAutoVoteChoice(AutoMapVote, CallerId, LocalId, Friend, LocalTeam, CallerTeam);
	if(Choice != 0)
	{
		GameClient()->m_Voting.Vote(Choice);
		if(g_Config.m_QmAutoVoteWhenFarMessage[0] != '\0')
			GameClient()->m_QmChatAutomation.SendNonDuplicateMessage(0, g_Config.m_QmAutoVoteWhenFarMessage);
	}
}
