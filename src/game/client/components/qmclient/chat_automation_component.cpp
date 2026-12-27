#include "chat_automation_component.h"

#include <base/log.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/engine.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/client/components/chat.h>
#include <game/client/components/qmclient/chat_message_filter.h>
#include <game/client/components/qmclient/friend_notify_component.h>
#include <game/client/components/qmclient/solo_split_component.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>
#include <new>
#include <string>

void CQmChatAutomation::OnInit()
{
	m_pGraphics = Kernel()->RequestInterface<IEngineGraphics>();
}

void CQmChatAutomation::OnConsoleInit()
{
	Console()->Register("+qm_repeat", "", CFGFLAG_CLIENT, ConRepeat, this, "Repeat the latest chat message");

	// 启动时按已保存的配置重建一次；控制台链只在运行期赋值，
	// 缺了这一步重启后过滤规则会静默失效。
	ApplyRegexChatIgnore(g_Config.m_QmRegexChatIgnore);
	Console()->Chain(
		"qm_regex_chat_ignore", [](IConsole::IResult *pResult, void *pUserData, IConsole::FCommandCallback pfnCallback, void *pCallbackUserData) {
			if(pResult->NumArguments() == 1)
				((CQmChatAutomation *)pUserData)->ApplyRegexChatIgnore(pResult->GetString(0));
			pfnCallback(pResult, pCallbackUserData);
		},
		this);
}

void CQmChatAutomation::ApplyRegexChatIgnore(const char *pPattern)
{
	// 空字符串表示「不过滤」：Regex("") 会匹配任意消息，必须显式清空。
	if(pPattern == nullptr || pPattern[0] == '\0')
	{
		m_RegexChatIgnore = Regex();
		return;
	}
	auto Re = Regex(pPattern);
	if(!Re.error().empty())
	{
		log_error("qmclient", "Invalid regex in qm_regex_chat_ignore: %s", Re.error().c_str());
		return;
	}
	m_RegexChatIgnore = std::move(Re);
}

void CQmChatAutomation::UpdateAutoReplyStatus()
{
	m_AutoReplySendState.UpdateStatus(g_Config.m_QmAutoReplyMuted != 0, g_Config.m_QmAutoReplyMinimized && m_pGraphics && !m_pGraphics->WindowActive());
}

bool CQmChatAutomation::SendNonDuplicateMessage(int Team, const char *pLine)
{
	if(str_comp(pLine, m_PreviousOwnMessage) == 0 || !GameClient()->m_Chat.SendChat(Team, pLine))
		return false;
	str_copy(m_PreviousOwnMessage, pLine);
	return true;
}

bool CQmChatAutomation::ServerCommandExists(const char *pCommand) const
{
	for(const auto &Command : GameClient()->m_Chat.m_vServerCommands)
		if(str_comp_nocase(pCommand, Command.m_aName) == 0)
			return true;
	return false;
}

void CQmChatAutomation::TryAppendKeywordReplyRenameSuffix(bool UseDummy)
{
	char *pConfigName = UseDummy ? g_Config.m_ClDummyName : g_Config.m_PlayerName;
	const int ConfigNameSize = UseDummy ? (int)sizeof(g_Config.m_ClDummyName) : (int)sizeof(g_Config.m_PlayerName);
	if(!pConfigName || pConfigName[0] == '\0')
		return;

	const int NameLen = str_length(pConfigName);
	const bool AlreadyHasQia = NameLen >= 3 &&
				   (unsigned char)pConfigName[NameLen - 3] == 0xE6 &&
				   (unsigned char)pConfigName[NameLen - 2] == 0x81 &&
				   (unsigned char)pConfigName[NameLen - 1] == 0xB0;
	if(AlreadyHasQia || NameLen + 3 >= ConfigNameSize)
		return;

	char aNewName[MAX_NAME_LENGTH];
	str_copy(aNewName, pConfigName, sizeof(aNewName));
	str_append(aNewName, "恰", sizeof(aNewName));
	str_copy(pConfigName, aNewName, ConfigNameSize);

	if(UseDummy)
		GameClient()->SendDummyInfo(false);
	else
		GameClient()->SendInfo(false);
}

bool CQmChatAutomation::TryHandleRedPacketAutoClaim(const CNetMsg_Sv_Chat *pMsg)
{
	if(pMsg == nullptr || pMsg->m_ClientId != -1 || pMsg->m_pMessage == nullptr)
		return false;

	const int MainClientId = GameClient()->m_aLocalIds[0];
	if(MainClientId < 0 || MainClientId >= MAX_CLIENTS || !GameClient()->m_aClients[MainClientId].m_Active)
		return false;

	const NETADDR *pServerAddress = Client()->ServerAddress();
	if(pServerAddress == nullptr)
		return false;
	char aServerAddress[NETADDR_MAXSTRSIZE];
	net_addr_str(pServerAddress, aServerAddress, sizeof(aServerAddress), true);

	std::string Password;
	if(!m_RedPacketAutoClaim.TryPrepare(aServerAddress, GameClient()->m_aClients[MainClientId].m_aName, pMsg->m_pMessage, Password))
		return false;

	GameClient()->m_Chat.SendChatOnConn(IClient::CONN_MAIN, 0, Password.c_str(), true, false);
	return true;
}

void CQmChatAutomation::OnChatMessage(const CNetMsg_Sv_Chat *pMsg, int Connection)
try
{
	GameClient()->m_QmSoloSplit.OnChatMessage(pMsg, Connection);

	if(Client()->State() != IClient::STATE_ONLINE || pMsg == nullptr || pMsg->m_pMessage == nullptr ||
		pMsg->m_ClientId < 0 || pMsg->m_ClientId >= MAX_CLIENTS)
		return;
	const int Sender = pMsg->m_ClientId;
	const bool OwnMessage = GameClient()->IsLocalClientId(Sender);
	if(!qm_auto_reply::ShouldHandle(Connection, g_Config.m_ClDummy, pMsg->m_Team, OwnMessage))
		return;
	const auto &Player = GameClient()->m_aClients[Sender];
	if(!Player.m_Active)
		return;
	const bool MutedEnabled = g_Config.m_QmAutoReplyMuted != 0;
	const bool Away = g_Config.m_QmAutoReplyMinimized && m_pGraphics && !m_pGraphics->WindowActive();
	m_AutoReplySendState.UpdateStatus(MutedEnabled, Away);
	const int64_t Now = time_get();
	const bool CheckKeywords = g_Config.m_QmKeywordReplyEnabled && pMsg->m_Team == 0 &&
				   pMsg->m_pMessage[0] != '/' && pMsg->m_pMessage[0] != '\0' &&
				   m_AutoReplySendState.KeywordReady(Now, false);
	if(!MutedEnabled && !Away && !CheckKeywords)
		return;
	const int64_t Cooldown = (int64_t)std::max(0, g_Config.m_QmAutoReplyCooldown) * time_freq();
	if(!m_AutoReplySendState.Ready(Now, Cooldown))
		return;
	const std::string Identity = std::string(Player.m_aName) + "\t" + Player.m_aClan;
	const auto Send = [&](int Target, qm_auto_reply::EKind Kind, const std::string &Text) {
		return m_AutoReplySendState.TrySend(Target, Sender, Identity, Kind, Text, Now, Cooldown, [&] {
			return GameClient()->m_Chat.SendAutomaticChat(Target, Text.c_str());
		});
	};

	if(CheckKeywords)
	{
		m_KeywordReplyRules.SetConfig(g_Config.m_QmKeywordReplyRules);
		char aReply[256];
		bool Rename = false;
		if(m_KeywordReplyRules.Match(pMsg->m_pMessage, aReply, sizeof(aReply), Rename, secure_rand_below, m_AutoReplySendState.KeywordReady(Now, true)))
		{
			const bool UseDummy = g_Config.m_QmKeywordReplyUseDummy && Client()->DummyConnected();
			const auto Kind = Rename ? qm_auto_reply::EKind::KEYWORD_RENAME : qm_auto_reply::EKind::KEYWORD;
			if(Send(UseDummy ? IClient::CONN_DUMMY : IClient::CONN_MAIN, Kind, aReply))
			{
				if(Rename)
					TryAppendKeywordReplyRenameSuffix(UseDummy);
				return;
			}
		}
	}

	bool Ping = pMsg->m_Team == TEAM_WHISPER_RECV;
	for(int LocalConnection = 0; LocalConnection < NUM_DUMMIES; ++LocalConnection)
	{
		const int LocalId = GameClient()->m_aLocalIds[LocalConnection];
		if(LocalId >= 0 && LocalId < MAX_CLIENTS && (LocalConnection == 0 || Client()->DummyConnected()))
			Ping |= QmChatMessageFilter::MentionsName(pMsg->m_pMessage, GameClient()->m_aClients[LocalId].m_aName);
	}
	if(!Ping)
		return;
	const bool Muted = MutedEnabled && (Player.m_Foe || Player.m_ChatIgnore);
	const char *pReply = Muted ? g_Config.m_QmAutoReplyMutedMessage : g_Config.m_QmAutoReplyMinimizedMessage;
	if((!Muted && !Away) || *str_utf8_skip_whitespaces(pReply) == '\0')
		return;
	const std::string Text = pMsg->m_Team == TEAM_WHISPER_RECV || ServerCommandExists("w") ?
					 qm_auto_reply::Whisper(Player.m_aName, pReply) :
					 std::string(Player.m_aName) + ": " + pReply;
	Send(Connection, Muted ? qm_auto_reply::EKind::MUTED : qm_auto_reply::EKind::AWAY, Text);
}
catch(const std::bad_alloc &)
{
	// 配置解析可能只编译了部分规则，清空后由下一条消息重新加载。
	m_KeywordReplyRules = {};
}

void CQmChatAutomation::OnMessage(int MsgType, void *pRawMsg)
{
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
		return;

	if(MsgType == NETMSGTYPE_SV_CHAT)
	{
		CNetMsg_Sv_Chat *pMsg = (CNetMsg_Sv_Chat *)pRawMsg;
		int ClientId = pMsg->m_ClientId;
		TryHandleRedPacketAutoClaim(pMsg);

		if(ClientId < 0)
		{
			GameClient()->m_QmFriendNotify.HandleFriendEnterMessage(ClientId, pMsg->m_Team, pMsg->m_pMessage);
			return;
		}

		if(ClientId >= MAX_CLIENTS)
			return;
		int LocalId = GameClient()->m_Snap.m_LocalClientId;
		const auto IsOwnClientId = [&](int Id) {
			if(Id < 0)
				return false;
			if(Id == GameClient()->m_aLocalIds[0])
				return true;
			return Client()->DummyConnected() && Id == GameClient()->m_aLocalIds[1];
		};
		const bool IsOwnMessage = IsOwnClientId(ClientId);
		if(ClientId == LocalId && pMsg->m_pMessage != nullptr)
			str_copy(m_PreviousOwnMessage, pMsg->m_pMessage);

		// === 复读功能: 保存最新的公屏或队伍消息 ===
		const bool IsRepeatChatChannel = pMsg->m_Team == 0 || pMsg->m_Team == 1;
		if(ClientId >= 0 && ClientId < MAX_CLIENTS && IsRepeatChatChannel && pMsg->m_pMessage != nullptr)
		{
			const char *pMessage = pMsg->m_pMessage;
			const bool IsValidCandidate = pMessage[0] != '\0' && pMessage[0] != '/';
			const bool SenderIsActiveClient = GameClient()->m_aClients[ClientId].m_Active;
			const bool IsRepeatCandidate = !IsOwnMessage && SenderIsActiveClient && IsValidCandidate;
			// 保存最新的公屏或队伍消息（不是自己发的）
			if(IsRepeatCandidate)
			{
				str_copy(m_aLastChatMessage, pMessage, sizeof(m_aLastChatMessage));
				m_LastChatTeam = pMsg->m_Team;
			}
		}
	}
}

void CQmChatAutomation::OnStateChange(int NewState, int OldState)
{
	if(NewState == IClient::STATE_ONLINE)
		return;

	m_aLastChatMessage[0] = '\0';
	m_LastChatTeam = 0;
	m_LastRepeatTime = 0;
	m_LastRepeatKeyPressTime = 0;
	m_RepeatKeyDown = false;
	m_AutoReplySendState.ResetSession();
	m_PreviousOwnMessage[0] = '\0';
	m_RedPacketAutoClaim.Reset();
}

void CQmChatAutomation::ConRepeat(IConsole::IResult *pResult, void *pUserData)
{
	CQmChatAutomation *pThis = static_cast<CQmChatAutomation *>(pUserData);
	if(!pThis->GameClient())
		return;

	// 仅在按下沿判定，避免按住时键盘重复触发。
	const bool Pressed = pResult->GetInteger(0) != 0;
	if(!Pressed)
	{
		pThis->m_RepeatKeyDown = false;
		return;
	}
	if(pThis->m_RepeatKeyDown)
		return;
	pThis->m_RepeatKeyDown = true;

	if(!g_Config.m_QmRepeatEnabled)
		return;

	const int64_t Now = time_get();
	const int64_t DoublePressWindow = time_freq(); // 1秒内连按两次触发
	if(Now - pThis->m_LastRepeatKeyPressTime > DoublePressWindow)
	{
		pThis->m_LastRepeatKeyPressTime = Now;
		return;
	}

	pThis->m_LastRepeatKeyPressTime = 0;
	pThis->RepeatLastMessage();
}

void CQmChatAutomation::RepeatLastMessage()
{
	// 检查是否有消息可以复读
	if(m_aLastChatMessage[0] == '\0')
	{
		GameClient()->m_Chat.AddLine(-2, 0, Localize("No chat message available to repeat"));
		return;
	}

	// 检查冷却时间（1秒）
	int64_t Now = time_get();
	if(Now - m_LastRepeatTime < time_freq())
	{
		return;
	}
	m_LastRepeatTime = Now;

	// 发送复读消息
	GameClient()->m_Chat.SendChat(m_LastChatTeam, m_aLastChatMessage);
}
