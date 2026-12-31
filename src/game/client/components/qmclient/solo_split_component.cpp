#include "solo_split_component.h"

#include <base/log.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/client/components/chat.h>
#include <game/client/gameclient.h>

#include <algorithm>
#include <array>

void CQmSoloSplit::OnConsoleInit()
{
	// 单刷模式：一键分队（本体/分身各进一个空闲 team），再按恢复 team 0
	Console()->Register("qm_solo_split", "", CFGFLAG_CLIENT, ConSoloSplit, this, "Toggle solo split mode");
	Console()->Register("qm_solo_split_enter", "", CFGFLAG_CLIENT, ConSoloSplitEnter, this, "Enter solo split mode");
	Console()->Register("qm_solo_split_leave", "", CFGFLAG_CLIENT, ConSoloSplitLeave, this, "Leave solo split mode");
}

void CQmSoloSplit::OnUpdate()
{
	if(m_SoloSplit.WaitingForPlayers())
	{
		const bool PlayerIdsValid = GameClient()->m_aLocalIds[0] >= 0 && GameClient()->m_aLocalIds[1] >= 0;
		const int Action = m_SoloSplit.TakeReadyAction(Client()->State() == IClient::STATE_ONLINE, Client()->DummyConnected(), PlayerIdsValid, time_get());
		if(Action != 0)
			SoloSplitStart(Action);
	}
	else if(m_SoloSplit.Pending())
		SoloSplitUpdate();
	UpdateSoloSplitLockRetries();
}

void CQmSoloSplit::OnStateChange(int NewState, int OldState)
{
	if(NewState != IClient::STATE_ONLINE)
		CancelSoloSplit();
}

void CQmSoloSplit::OnChatMessage(const CNetMsg_Sv_Chat *pMsg, int Connection)
{
	if(Client()->State() != IClient::STATE_ONLINE || pMsg == nullptr || pMsg->m_pMessage == nullptr ||
		Connection < 0 || Connection >= NUM_DUMMIES)
		return;

	const char *pLocalName = Connection == IClient::CONN_MAIN ? Client()->PlayerName() : Client()->DummyName();
	const SQmSoloSplitTeamLockMessage LockMessage = QmParseSoloSplitTeamLockMessage(pMsg->m_pMessage, pLocalName);
	if(LockMessage.m_Recognized && m_SoloSplitLockHints.ApplyConfirmation(Connection, LockMessage.m_Locked))
	{
		log_debug("qm_solo_split", "lock confirmation conn=%d locked=%d", Connection, LockMessage.m_Locked);
		m_aSoloSplitLockRetryAt[Connection] = 0;
		m_aSoloSplitLockRetryAttempts[Connection] = 0;
	}
}

void CQmSoloSplit::CancelSoloSplit()
{
	m_SoloSplit.Reset();
	ResetSoloSplitLockRetries();
}

void CQmSoloSplit::ConSoloSplit(IConsole::IResult *pResult, void *pUserData)
{
	static_cast<CQmSoloSplit *>(pUserData)->SoloSplitToggle();
}

void CQmSoloSplit::ConSoloSplitEnter(IConsole::IResult *pResult, void *pUserData)
{
	static_cast<CQmSoloSplit *>(pUserData)->SoloSplitEnter();
}

void CQmSoloSplit::ConSoloSplitLeave(IConsole::IResult *pResult, void *pUserData)
{
	static_cast<CQmSoloSplit *>(pUserData)->SoloSplitLeave();
}

void CQmSoloSplit::SoloSplitToggle()
{
	if(m_SoloSplit.Pending())
		return;
	if(Client()->State() != IClient::STATE_ONLINE)
		return;
	if(Client()->DummyConnected())
	{
		const int MainId = GameClient()->m_aLocalIds[0];
		const int DummyId = GameClient()->m_aLocalIds[1];
		const CTeamsCore &MainTeams = GameClient()->m_aConnectionTeams[IClient::CONN_MAIN];
		const CTeamsCore &DummyTeams = GameClient()->m_aConnectionTeams[IClient::CONN_DUMMY];
		if(MainId >= 0 && DummyId >= 0 && MainTeams.Team(MainId) > 0 && DummyTeams.Team(DummyId) > 0 && MainTeams.Team(MainId) != DummyTeams.Team(DummyId))
		{
			SoloSplitLeave();
			return;
		}
	}
	SoloSplitEnter();
}

void CQmSoloSplit::SoloSplitEnter()
{
	SoloSplitStart(1);
}

void CQmSoloSplit::SoloSplitLeave()
{
	SoloSplitStart(2);
}

void CQmSoloSplit::SoloSplitStart(int Action)
{
	if(m_SoloSplit.Pending() || Client()->State() != IClient::STATE_ONLINE)
		return;
	ResetSoloSplitLockRetries();
	if(!Client()->DummyConnected())
	{
		if(Action != 1 || !g_Config.m_QmSoloSplitLinkDummy)
			return;
		m_SoloSplit.WaitForPlayers(Action, time_get(), time_freq());
		Client()->DummyConnect();
		return;
	}

	const int MainId = GameClient()->m_aLocalIds[0];
	const int DummyId = GameClient()->m_aLocalIds[1];
	if(MainId < 0 || DummyId < 0)
	{
		m_SoloSplit.WaitForPlayers(Action, time_get(), time_freq());
		return;
	}

	const CTeamsCore &MainTeams = GameClient()->m_aConnectionTeams[IClient::CONN_MAIN];
	const CTeamsCore &DummyTeams = GameClient()->m_aConnectionTeams[IClient::CONN_DUMMY];
	const int MainTeam = MainTeams.Team(MainId);
	const int DummyTeam = DummyTeams.Team(DummyId);
	const int TeamSuper = std::min(MainTeams.TeamSuper(), DummyTeams.TeamSuper());
	const int RestoreTeam = g_Config.m_QmSoloSplitRestoreTeam;
	if(RestoreTeam < 0 || RestoreTeam >= TeamSuper)
	{
		return;
	}
	std::array<int, 2> aTargetTeams;
	if(Action == 2)
	{
		aTargetTeams = {RestoreTeam, RestoreTeam};
	}
	else
	{
		// 进队时找两个未被其他玩家占用的合法 team。主号和分身自己的旧队伍
		// 不能算作占用：否则已经分好的 1/2 队会被跳过，反而把两人挤到后续队伍。
		std::array<bool, NUM_DDRACE_TEAMS> aTeamUsed{};
		const auto &Scene = GameClient()->Scene();
		for(const int i : Scene.HasRelations() ? Scene.Active() : CClientScene::CIds::All())
		{
			if(!GameClient()->m_aClients[i].m_Active)
				continue;
			if(i == MainId || i == DummyId)
				continue;
			const int Team = MainTeams.Team(i);
			if(Team > 0 && Team < TeamSuper && Team < NUM_DDRACE_TEAMS)
				aTeamUsed[Team] = true;
		}

		const SQmSoloSplitTeamSelection Selection = QmSelectSoloSplitTeams(MainTeam, DummyTeam, TeamSuper, aTeamUsed);
		if(!Selection.Valid())
			return;
		aTargetTeams = {Selection.m_Main, Selection.m_Dummy};
	}
	m_SoloSplit.StartTeams(Action, {MainTeam, DummyTeam}, aTargetTeams, time_get());
	SoloSplitUpdate();
}

void CQmSoloSplit::ResetSoloSplitLockRetries()
{
	m_aSoloSplitLockRetryAt.fill(0);
	m_aSoloSplitLockRetryAttempts.fill(0);
	m_SoloSplitLockHints.Reset();
}

void CQmSoloSplit::ScheduleSoloSplitLockRetry(int Connection, int Team)
{
	if(Connection < 0 || Connection >= NUM_DUMMIES || !g_Config.m_QmSoloSplitAutoTeamLock)
		return;
	// 同帧 mc; 命令已经尝试锁队；这里只处理服务端聊天冷却把主连接 /lock
	// 静默丢弃的情况。正常连接会在补发前就显示锁图标，补发是幂等操作。
	m_SoloSplitLockHints.ExpectLock(Connection, Team);
	m_aSoloSplitLockRetryAt[Connection] = time_get() + time_freq() * 11 / 10;
	m_aSoloSplitLockRetryAttempts[Connection] = 1;
}

void CQmSoloSplit::UpdateSoloSplitLockRetries()
{
	if(Client()->State() != IClient::STATE_ONLINE || !Client()->DummyConnected() || !g_Config.m_QmSoloSplitAutoTeamLock)
	{
		ResetSoloSplitLockRetries();
		return;
	}

	if(std::none_of(m_aSoloSplitLockRetryAttempts.begin(), m_aSoloSplitLockRetryAttempts.end(), [](int Attempts) { return Attempts > 0; }))
		return;
	const int64_t Now = time_get();
	for(int Conn = 0; Conn < NUM_DUMMIES; ++Conn)
	{
		if(m_aSoloSplitLockRetryAttempts[Conn] <= 0 || Now < m_aSoloSplitLockRetryAt[Conn])
			continue;
		if(GameClient()->m_Chat.SendChatOnConn(Conn, 0, "/lock 1"))
		{
			--m_aSoloSplitLockRetryAttempts[Conn];
			if(m_aSoloSplitLockRetryAttempts[Conn] > 0)
				m_aSoloSplitLockRetryAt[Conn] = Now + time_freq() * 11 / 10;
		}
		else
		{
			m_aSoloSplitLockRetryAt[Conn] = Now + time_freq() / 4;
		}
	}
}

void CQmSoloSplit::SoloSplitUpdate()
{
	const int MainId = GameClient()->m_aLocalIds[0];
	const int DummyId = GameClient()->m_aLocalIds[1];
	const bool PlayerIdsValid = MainId >= 0 && DummyId >= 0;
	const CTeamsCore &MainTeams = GameClient()->m_aConnectionTeams[IClient::CONN_MAIN];
	const CTeamsCore &DummyTeams = GameClient()->m_aConnectionTeams[IClient::CONN_DUMMY];
	const std::array<int, 2> aCurrentTeams = PlayerIdsValid ? std::array<int, 2>{MainTeams.Team(MainId), DummyTeams.Team(DummyId)} : std::array<int, 2>{};
	const auto Teams = m_SoloSplit.UpdateTeams(Client()->State() == IClient::STATE_ONLINE, Client()->DummyConnected(), PlayerIdsValid, aCurrentTeams, time_get(), time_freq());
	if(Teams.has_value())
	{
		const bool LockAfterJoin = g_Config.m_QmSoloSplitAutoTeamLock && m_SoloSplit.LocksEnteredTeams();
		for(int Conn : {IClient::CONN_MAIN, IClient::CONN_DUMMY})
		{
			char aCmd[64];
			if(QmBuildSoloSplitTeamCommand(aCmd, sizeof(aCmd), (*Teams)[Conn], LockAfterJoin))
			{
				const bool Sent = GameClient()->m_Chat.SendChatOnConn(Conn, 0, aCmd);
				if(Sent && LockAfterJoin)
					ScheduleSoloSplitLockRetry(Conn, (*Teams)[Conn]);
			}
		}
	}
}
