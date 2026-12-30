// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include "axiom_auto_login.h"

#include <base/str.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/client/components/chat.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

const char *CQmAxiomAutoLogin::CurrentCommunityId() const
{
	// 直连服务器可能不在服务器列表中；在线后的 ServerInfo 是当前连接的权威来源。
	if(Client()->State() == IClient::STATE_ONLINE)
	{
		const char *pCurrentCommunityId = Client()->ServerInfo().m_aCommunityId;
		if(pCurrentCommunityId[0] != '\0')
			return pCurrentCommunityId;
	}

	IServerBrowser *pServerBrowser = ServerBrowser();
	if(!pServerBrowser)
		return nullptr;

	const char *pCommunityId = nullptr;
	const NETADDR *pServerAddr = Client()->ServerAddress();
	const IServerBrowser::CServerEntry *pEntry = pServerAddr ? pServerBrowser->Find(*pServerAddr) : nullptr;
	if(pEntry)
		pCommunityId = pEntry->m_Info.m_aCommunityId;
	else if(GameClient()->m_ConnectServerInfo)
		pCommunityId = GameClient()->m_ConnectServerInfo->m_aCommunityId;

	if(!pCommunityId || pCommunityId[0] == '\0')
		return nullptr;
	return pCommunityId;
}

bool CQmAxiomAutoLogin::IsAxiomCommunity() const
{
	const char *pCommunityId = CurrentCommunityId();
	if(!pCommunityId)
		return false;

	if(str_find_nocase(pCommunityId, "axiom"))
		return true;

	IServerBrowser *pServerBrowser = ServerBrowser();
	if(!pServerBrowser)
		return false;

	const CCommunity *pCommunity = pServerBrowser->Community(pCommunityId);
	return pCommunity && pCommunity->Name() && str_find_nocase(pCommunity->Name(), "axiom");
}

void CQmAxiomAutoLogin::EnableDummyReconnectForServer()
{
	m_DummyLoginState.m_ReconnectAllowed = true;
}

void CQmAxiomAutoLogin::DisableDummyReconnectForServer()
{
	m_DummyLoginState = {};
	m_aDummyAutoLoginServer[0] = '\0';
}

void CQmAxiomAutoLogin::ResetConnectionObservation()
{
	m_LocalNameObservation = {};
	m_aObservedServerAddress[0] = '\0';
	m_MainFirstOnlineTick = -1;
	m_ServerAutoLoginPending = false;
	m_ServerAutoLoginDeadline = 0;
}

void CQmAxiomAutoLogin::ResetState()
{
	m_AutoLoginState = {};
	m_aAutoLoginServer[0] = '\0';
	m_DummyLoginState = {};
	m_PasswordHintAnnounced = false;
	m_ExhaustionAnnounced = false;
	m_aDummyAutoLoginServer[0] = '\0';
	m_ServerAutoLoginPending = false;
	m_ServerAutoLoginDeadline = 0;
}

void CQmAxiomAutoLogin::TrySendLogin()
{
	if(g_Config.m_QmAxiomAutoLogin == 0 || g_Config.m_QmAxiomLoginPassword[0] == '\0')
		return;
	if(Client()->State() != IClient::STATE_ONLINE || !IsAxiomCommunity())
		return;
	if(m_AutoLoginState.m_Succeeded || m_AutoLoginState.m_HardFailed)
		return;

	char aServerAddress[NETADDR_MAXSTRSIZE] = "";
	const NETADDR *pServerAddr = Client()->ServerAddress();
	if(pServerAddr)
		net_addr_str(pServerAddr, aServerAddress, sizeof(aServerAddress), true);
	if(aServerAddress[0] != '\0')
		str_copy(m_aAutoLoginServer, aServerAddress, sizeof(m_aAutoLoginServer));

	char aLoginCommand[192];
	str_format(aLoginCommand, sizeof(aLoginCommand), "/login %s", g_Config.m_QmAxiomLoginPassword);
	GameClient()->m_Chat.SendChatOnConn(IClient::CONN_MAIN, 0, aLoginCommand);

	QmMarkAxiomAutoLoginAttempt(m_AutoLoginState, time_get(), time_freq());

	if(!m_AutoLoginState.m_Announced)
	{
		GameClient()->Echo(Localize("Trying Axiom auto login"));
		m_AutoLoginState.m_Announced = true;
	}
}

void CQmAxiomAutoLogin::TrySendDummyLogin()
{
	if(g_Config.m_QmAxiomAutoLogin == 0 || g_Config.m_QmAxiomDummyLoginPassword[0] == '\0')
		return;
	if(Client()->State() != IClient::STATE_ONLINE || !Client()->DummyConnected() || !IsAxiomCommunity())
		return;

	char aServerAddress[NETADDR_MAXSTRSIZE] = "";
	const NETADDR *pServerAddr = Client()->ServerAddress();
	if(pServerAddr)
		net_addr_str(pServerAddr, aServerAddress, sizeof(aServerAddress), true);
	if(aServerAddress[0] != '\0')
		str_copy(m_aDummyAutoLoginServer, aServerAddress, sizeof(m_aDummyAutoLoginServer));

	char aLoginCommand[192];
	str_format(aLoginCommand, sizeof(aLoginCommand), "/login %s", g_Config.m_QmAxiomDummyLoginPassword);
	GameClient()->m_Chat.SendChatOnConn(IClient::CONN_DUMMY, 0, aLoginCommand);
	GameClient()->Echo(Localize("Trying Axiom dummy auto login"));
}

void CQmAxiomAutoLogin::OnMessage(int MsgType, void *pRawMsg)
{
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK || MsgType != NETMSGTYPE_SV_CHAT)
		return;

	CNetMsg_Sv_Chat *pMsg = (CNetMsg_Sv_Chat *)pRawMsg;
	if(pMsg->m_ClientId >= 0 || !pMsg->m_pMessage)
		return;

	const char *pText = pMsg->m_pMessage;
	if(m_AutoLoginState.m_Succeeded || m_AutoLoginState.m_HardFailed || !IsAxiomCommunity() || !pText || pText[0] == '\0')
		return;
	if(g_Config.m_QmAxiomAutoLogin == 0 || g_Config.m_QmAxiomLoginPassword[0] == '\0')
		return;

	const EQmAxiomLoginReply Reply = QmClassifyAxiomLoginReply(pText);
	// 服务端收到 /timeout 后会先用 timeout_code 尝试找回旧会话并回“自动登录中...”；
	// 该作业结束前 /login 会被服务端静默忽略，所以先等它的回执再发密码登录。
	if(m_AutoLoginState.m_Attempts == 0)
	{
		if(Reply == EQmAxiomLoginReply::PENDING)
		{
			m_ServerAutoLoginPending = true;
			m_ServerAutoLoginDeadline = time_get() + (int64_t)QMCLIENT_AXIOM_AUTO_LOGIN_REPLY_TIMEOUT_SECONDS * time_freq();
		}
		else if(m_ServerAutoLoginPending && Reply != EQmAxiomLoginReply::IGNORE)
		{
			m_ServerAutoLoginPending = false;
			m_ServerAutoLoginDeadline = 0;
		}
	}
	const EQmAxiomLoginReply AppliedReply = QmApplyAxiomLoginReply(m_AutoLoginState, Reply, time_get(), time_freq(), pText);
	if(AppliedReply == EQmAxiomLoginReply::SUCCESS)
	{
		m_ServerAutoLoginPending = false;
		m_ServerAutoLoginDeadline = 0;
	}
	if(AppliedReply == EQmAxiomLoginReply::IGNORE || AppliedReply == EQmAxiomLoginReply::PENDING)
		return;

	if(AppliedReply == EQmAxiomLoginReply::HARD_FAILURE)
	{
		GameClient()->Echo(Localize(QmAxiomAutoLoginFailureKey(m_AutoLoginState.m_LastFailureReason)));
		return;
	}

	if(AppliedReply == EQmAxiomLoginReply::SUCCESS)
	{
		m_LocalNameObservation.MarkLoginReported();
		GameClient()->Echo(Localize("Axiom auto login succeeded"));
	}
	else if(AppliedReply == EQmAxiomLoginReply::RETRYABLE_FAILURE)
	{
		GameClient()->Echo(Localize("Axiom auto login failed, retrying"));
	}
	// RETRYABLE_CONFLICT（账号已在线/会话尚未释放）静默短间隔重试：
	// 服务器原文已在聊天栏显示，避免每 2 秒刷一条本地提示。
}

void CQmAxiomAutoLogin::OnUpdate()
{
	if(Client()->State() != IClient::STATE_ONLINE)
	{
		return;
	}

	char aServerAddress[NETADDR_MAXSTRSIZE] = "";
	const NETADDR *pServerAddr = Client()->ServerAddress();
	if(pServerAddr)
		net_addr_str(pServerAddr, aServerAddress, sizeof(aServerAddress), true);
	if(m_aObservedServerAddress[0] != '\0' && aServerAddress[0] != '\0' && str_comp(m_aObservedServerAddress, aServerAddress) != 0)
	{
		ResetState();
		ResetConnectionObservation();
	}
	if(aServerAddress[0] != '\0')
		str_copy(m_aObservedServerAddress, aServerAddress, sizeof(m_aObservedServerAddress));
	if(m_MainFirstOnlineTick < 0)
		m_MainFirstOnlineTick = Client()->GameTick(IClient::CONN_MAIN);
	if(m_ServerAutoLoginPending && time_get() >= m_ServerAutoLoginDeadline)
	{
		m_ServerAutoLoginPending = false;
		m_ServerAutoLoginDeadline = 0;
	}

	// 自动登录开关和社区识别之前就要观察：中途开启开关、社区信息较晚或 /timeout 自动登录先完成时，
	// 都依赖连接期间已记录的名字变化判断登录成功。
	const int LocalClientId = Client()->GetLocalClientId(IClient::CONN_MAIN);
	if(LocalClientId >= 0 && LocalClientId < MAX_CLIENTS)
		m_LocalNameObservation.Observe(GameClient()->m_aClients[LocalClientId].m_aName);

	if(g_Config.m_QmAxiomAutoLogin == 0)
	{
		if(m_AutoLoginEnabledLastFrame)
			ResetState();
		m_AutoLoginEnabledLastFrame = false;
		return;
	}
	if(!m_AutoLoginEnabledLastFrame)
	{
		ResetState();
		m_AutoLoginEnabledLastFrame = true;
	}
	if(!IsAxiomCommunity())
	{
		ResetState();
		return;
	}

	if(m_aAutoLoginServer[0] != '\0' && aServerAddress[0] != '\0' && str_comp(m_aAutoLoginServer, aServerAddress) != 0)
		ResetState();

	const bool DummyConnected = Client()->DummyConnected();
	if(m_aDummyAutoLoginServer[0] != '\0' && aServerAddress[0] != '\0' && str_comp(m_aDummyAutoLoginServer, aServerAddress) != 0)
	{
		m_DummyLoginState = {};
		m_aDummyAutoLoginServer[0] = '\0';
	}
	const bool HasDummyPassword = g_Config.m_QmAxiomDummyLoginPassword[0] != '\0';
	const bool CanReconnect = !DummyConnected && m_DummyLoginState.m_ReconnectAllowed && HasDummyPassword && !Client()->DummyConnecting() && !Client()->DummyConnectingDelayed() && Client()->DummyAllowed();
	const EQmAxiomDummyLoginAction DummyAction = m_DummyLoginState.Update(DummyConnected, HasDummyPassword, CanReconnect);
	if(!DummyConnected || !HasDummyPassword)
		m_aDummyAutoLoginServer[0] = '\0';
	if(DummyAction == EQmAxiomDummyLoginAction::LOGIN)
		TrySendDummyLogin();
	else if(DummyAction == EQmAxiomDummyLoginAction::RECONNECT)
		Client()->DummyConnect();

	if(g_Config.m_QmAxiomLoginPassword[0] == '\0')
	{
		m_AutoLoginState = {};
		m_aAutoLoginServer[0] = '\0';
		// 密码未填时功能静默跳过；提示一次，避免玩家误以为功能失效。
		if(!m_PasswordHintAnnounced)
		{
			GameClient()->Echo(Localize("Axiom auto login skipped: no password"));
			m_PasswordHintAnnounced = true;
		}
	}
	else
	{
		const bool TimeoutCodeReady = QmAxiomPostConnectTimeoutCodeReady(m_MainFirstOnlineTick, Client()->GameTick(IClient::CONN_MAIN), Client()->GameTickSpeed());
		const bool WaitServerAutoLogin = m_ServerAutoLoginPending && time_get() < m_ServerAutoLoginDeadline;
		if(QmApplyAxiomObservedNameLogin(m_AutoLoginState, m_LocalNameObservation, time_get(), time_freq()))
			GameClient()->Echo(Localize("Axiom auto login succeeded"));
		// 未观察到基线时先等待快照下发未登录名，避免基线捕获晚于登录成功而漏判变化；
		// 同时等引擎发出 /timeout 并让服务端记录 timeout_code，服务端自动登录作业未结束前不抢发 /login。
		else if(TimeoutCodeReady && !WaitServerAutoLogin && !m_LocalNameObservation.ConfirmsLogin() && m_LocalNameObservation.m_aBaseline[0] != '\0' && QmUpdateAxiomAutoLoginState(m_AutoLoginState, time_get(), time_freq()))
			TrySendLogin();
	}

	// 重试耗尽（回执未被识别为已知失败原因）同样提示一次，避免无声停止。
	if(m_AutoLoginState.m_HardFailed && !m_ExhaustionAnnounced && m_AutoLoginState.m_LastFailureReason == EQmAxiomLoginFailureReason::NONE)
	{
		GameClient()->Echo(Localize("Axiom auto login stopped after repeated failures"));
		m_ExhaustionAnnounced = true;
	}
}

void CQmAxiomAutoLogin::OnStateChange(int NewState, int OldState)
{
	CComponent::OnStateChange(NewState, OldState);
	// 地图切换通常是 ONLINE -> LOADING -> ONLINE，同一连接的认证状态应保留。
	if(NewState == IClient::STATE_OFFLINE || NewState == IClient::STATE_DEMOPLAYBACK || OldState == IClient::STATE_DEMOPLAYBACK)
	{
		ResetState();
		ResetConnectionObservation();
	}
}
