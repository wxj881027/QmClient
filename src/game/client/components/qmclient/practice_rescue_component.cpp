#include "practice_rescue_component.h"

#include <engine/client.h>
#include <engine/shared/config.h>

#include <game/client/gameclient.h>

void CQmPracticeRescue::OnStateChange(int NewState, int OldState)
{
	if(NewState != IClient::STATE_ONLINE)
		m_ServerDuoRescue.Reset();
}

void CQmPracticeRescue::CheckDuoPracticeRescue()
{
	if(Client()->State() != IClient::STATE_ONLINE ||
		GameClient()->m_FastPractice.Enabled() || !Client()->DummyConnected())
	{
		m_ServerDuoRescue.Reset();
		return;
	}

	const auto &Snap = GameClient()->m_Snap;
	const int MainId = GameClient()->m_aLocalIds[IClient::CONN_MAIN];
	const int DummyId = GameClient()->m_aLocalIds[IClient::CONN_DUMMY];
	const auto CanObserve = [&](int Id) {
		if(Id < 0 || Id >= MAX_CLIENTS)
			return false;
		const auto &Player = GameClient()->m_aClients[Id];
		const auto &Character = Snap.m_aCharacters[Id];
		return !Player.m_Paused && !Player.m_Spec && Character.m_Active && Character.m_HasExtendedData;
	};
	if(Snap.m_SpecInfo.m_Active || !Snap.m_pGameInfoObj ||
		(Snap.m_pGameInfoObj->m_GameStateFlags & (GAMESTATEFLAG_PAUSED | GAMESTATEFLAG_GAMEOVER)) ||
		!CanObserve(MainId) || !CanObserve(DummyId))
	{
		m_ServerDuoRescue.Suspend();
		return;
	}
	const bool BothFrozen = QmIsFrozenPracticeTee(Snap.m_aCharacters[MainId].m_ExtendedData) &&
				QmIsFrozenPracticeTee(Snap.m_aCharacters[DummyId].m_ExtendedData);
	if(BothFrozen && !QmIsDuoPracticeTeam(GameClient()->m_Teams, Snap.m_apPlayerInfos, MainId, DummyId))
	{
		m_ServerDuoRescue.Suspend();
		return;
	}
	// 关闭自动救援时仍观察冻结状态：暂停计时并保留已触发标记，真正解冻后才允许下次触发。
	if(!m_ServerDuoRescue.Observe(Client()->GameTick(g_Config.m_ClDummy), BothFrozen, g_Config.m_QmDuoPracticeAutoRescue != 0))
		return;

	// /r 只救援发起连接。分别发送，不依赖当前操控角色或分身复制设置。
	for(int Conn : {IClient::CONN_MAIN, IClient::CONN_DUMMY})
		GameClient()->m_Chat.SendChatOnConn(Conn, 0, "/r");
}
