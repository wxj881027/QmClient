#include "fng_sounds.h"

#include <engine/client.h>
#include <engine/shared/config.h>
#include <engine/sound.h>

#include <game/client/components/sounds.h>
#include <game/client/gameclient.h>

using QmFng::ECue;

void CQmFngSounds::OnInit()
{
	// 本地提示音不占用协议声音编号，击杀回调不读取或解码文件。
	if(!Sound()->IsSoundEnabled())
		return;
	static constexpr const char *s_apPaths[] = {
		"qmclient/audio/fng-freeze.opus",
		"qmclient/audio/fng-spike-1.opus",
		"qmclient/audio/fng-spike-2.opus",
		"qmclient/audio/fng-spike-3.opus",
		"qmclient/audio/fng-spike-4.opus",
		"qmclient/audio/fng-spike-5.opus",
		"qmclient/audio/fng-win.opus",
	};
	static_assert(std::size(s_apPaths) + 1 == static_cast<int>(ECue::COUNT));
	for(size_t i = 0; i < std::size(s_apPaths); ++i)
		m_aSamples[i + 1] = Sound()->LoadOpus(s_apPaths[i]);
}

void CQmFngSounds::OnReset()
{
	m_Feedback = {};
}

void CQmFngSounds::OnShutdown()
{
	for(int &Sample : m_aSamples)
	{
		if(Sample != -1)
			Sound()->UnloadSample(Sample);
		Sample = -1;
	}
}

bool CQmFngSounds::Active() const
{
	const auto &Snap = GameClient()->m_Snap;
	return g_Config.m_QmModeProfiles && GameClient()->m_QmGameMode == EQmGameMode::FNG &&
	       Client()->State() == IClient::STATE_ONLINE && !GameClient()->m_SuppressEvents &&
	       Snap.m_pGameInfoObj && Snap.m_pLocalInfo && Snap.m_pLocalInfo->m_Team != TEAM_SPECTATORS && !Snap.m_SpecInfo.m_Active;
}

void CQmFngSounds::PlayCue(ECue Cue)
{
	if(Cue == ECue::NONE || !g_Config.m_SndEnable || !g_Config.m_SndGame)
		return;
	if(Cue == ECue::FREEZE && !g_Config.m_QmFngFreezeSound)
		return;
	if(Cue >= ECue::SPIKE_1 && Cue <= ECue::SPIKE_5 && !g_Config.m_QmFngSpreeSound)
		return;
	if(Cue == ECue::WIN && !g_Config.m_QmFngWinSound)
		return;

	GameClient()->m_Sounds.PlaySample(CSounds::CHN_GLOBAL, m_aSamples[static_cast<int>(Cue)], 0, 0.8f);
}

void CQmFngSounds::OnNewSnapshot()
{
	if(!Active())
	{
		if(m_Feedback.Active())
			OnReset();
		return;
	}
	const auto &Snap = GameClient()->m_Snap;
	const bool GameOver = (Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER) != 0;
	PlayCue(m_Feedback.ObserveRound(*Snap.m_pLocalInfo, GameClient()->IsTeamPlay(), GameOver, Snap.m_pGameDataObj, Snap.m_apPlayerInfos));
}

void CQmFngSounds::OnMessage(int MsgType, void *pRawMsg)
{
	if(MsgType != NETMSGTYPE_SV_KILLMSG || !Active())
		return;
	const auto &Msg = *static_cast<const CNetMsg_Sv_KillMsg *>(pRawMsg);
	if(Msg.m_Victim < 0 || Msg.m_Victim >= MAX_CLIENTS)
		return;
	const auto *pVictim = GameClient()->m_Snap.m_apPlayerInfos[Msg.m_Victim];
	PlayCue(m_Feedback.OnKill(Msg, pVictim ? pVictim->m_Team : TEAM_SPECTATORS, Client()->GameTick(g_Config.m_ClDummy)));
}
