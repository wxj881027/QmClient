#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_AUTOMATION_COMPONENT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_AUTOMATION_COMPONENT_H

#include <engine/external/regex.h>
#include <engine/shared/console.h>

#include <game/client/component.h>
#include <game/client/components/qmclient/auto_reply.h>
#include <game/client/components/qmclient/keyword_reply_rules.h>
#include <game/client/components/qmclient/red_packet_auto_claim.h>

#include <cstdint>

struct CNetMsg_Sv_Chat;
class IEngineGraphics;

// 聊天自动化：自动回复、关键词回复、红包口令与复读功能。
class CQmChatAutomation : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void OnInit() override;
	void OnConsoleInit() override;
	void OnMessage(int MsgType, void *pRawMsg) override;
	void OnStateChange(int NewState, int OldState) override;

	void OnChatMessage(const CNetMsg_Sv_Chat *pMsg, int Connection);
	bool SendNonDuplicateMessage(int Team, const char *pLine);
	void UpdateAutoReplyStatus();
	bool ServerCommandExists(const char *pCommand) const;
	void ApplyRegexChatIgnore(const char *pPattern);
	Regex &RegexChatIgnore() { return m_RegexChatIgnore; }

private:
	static void ConRepeat(IConsole::IResult *pResult, void *pUserData);
	void RepeatLastMessage();
	void TryAppendKeywordReplyRenameSuffix(bool UseDummy);
	bool TryHandleRedPacketAutoClaim(const CNetMsg_Sv_Chat *pMsg);

	IEngineGraphics *m_pGraphics = nullptr;

	char m_PreviousOwnMessage[2048] = {};
	qm_auto_reply::CSendState m_AutoReplySendState;
	QmKeywordReplyRules::CRuleSet m_KeywordReplyRules;
	CQmRedPacketAutoClaim m_RedPacketAutoClaim;
	Regex m_RegexChatIgnore;

	// 复读功能
	char m_aLastChatMessage[2048] = "";
	int m_LastChatTeam = 0;
	int64_t m_LastRepeatTime = 0;
	int64_t m_LastRepeatKeyPressTime = 0;
	bool m_RepeatKeyDown = false;
};

#endif
