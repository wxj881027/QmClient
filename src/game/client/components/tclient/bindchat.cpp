#include "bindchat.h"

#include <base/log.h>
#include <base/system.h>

#include <engine/shared/config.h>

#include <game/client/components/qmclient/chat_bind_config.h>
#include <game/client/gameclient.h>

static constexpr LOG_COLOR BINDCHAT_PRINT_COLOR{255, 255, 204};

CBindChat::CBind::CBind(const char *pName, const char *pCommand)
{
	str_copy(m_aName, pName);
	str_copy(m_aCommand, pCommand);
}

static const CBindChat::CBind gs_aDefaultChatBinds[] = {
	{"!shrug", "chai qmclient/builtinscripts/sayemoticon.chai ¯\\_(ツ)_/¯D"},
	{"!flip", "chai qmclient/builtinscripts/sayemoticon.chai (╯°□°)╯︵ ┻━┻D"},
	{"!unflip", "chai qmclient/builtinscripts/sayemoticon.chai ┬─┬ノ( º _ ºノ)D"},
	{"!cute", "chai qmclient/builtinscripts/sayemoticon.chai ૮ ˶ᵔ ᵕ ᵔ˶ აD"},
	{"!lenny", "chai qmclient/builtinscripts/sayemoticon.chai ( ͡° ͜ʖ ͡°)D"},
	{"!war", "war_name_index 1"},
	{"!warclan", "war_clan_index 1"},
	{"!team", "war_name_index 2"},
	{"!teamclan", "war_clan_index 2"},
	{"!delwar", "remove_war_name_index 1"},
	{"!delwarclan", "remove_war_clan_index 1"},
	{"!delteam", "remove_war_name_index 2"},
	{"!delteamclan", "remove_war_clan_index 2"},
	{"!name", "war_name"},
	{"!clan", "war_clan"},
	{"!delname", "remove_war_name"},
	{"!delclan", "remove_war_clan"},
	{"!translate", "translate"},
	{"!translateid", "translate_id"},
	{"!mute", "add_foe"},
	{"!unmute", "remove_foe"},
};

CBindChat::CBindChat()
{
	OnReset();
}

void CBindChat::ConAddBindchat(IConsole::IResult *pResult, void *pUserData)
{
	const char *pName = pResult->GetString(0);
	const char *pCommand = pResult->GetString(1);

	CBindChat *pThis = static_cast<CBindChat *>(pUserData);
	pThis->AddBind({pName, pCommand});
}

void CBindChat::ConBindchats(IConsole::IResult *pResult, void *pUserData)
{
	CBindChat *pThis = static_cast<CBindChat *>(pUserData);
	if(pResult->NumArguments() == 1)
	{
		const char *pName = pResult->GetString(0);
		for(const CBind &Bind : pThis->m_vBinds)
		{
			if(str_comp_nocase(Bind.m_aName, pName) == 0)
			{
				log_info_color(BINDCHAT_PRINT_COLOR, "bindchat", "%s = %s", Bind.m_aName, Bind.m_aCommand);
				return;
			}
		}
		log_info_color(BINDCHAT_PRINT_COLOR, "bindchat", "%s is not bound", pName);
	}
	else
	{
		for(const CBind &Bind : pThis->m_vBinds)
			log_info_color(BINDCHAT_PRINT_COLOR, "bindchat", "%s = %s", Bind.m_aName, Bind.m_aCommand);
	}
}

void CBindChat::ConRemoveBindchat(IConsole::IResult *pResult, void *pUserData)
{
	const char *aName = pResult->GetString(0);
	CBindChat *pThis = static_cast<CBindChat *>(pUserData);
	if(!pThis->RemoveBind(aName))
		log_info_color(BINDCHAT_PRINT_COLOR, "bindchat", "bindchat \"%s\" not found", aName);
}

void CBindChat::ConRemoveBindchatAll(IConsole::IResult *pResult, void *pUserData)
{
	CBindChat *pThis = static_cast<CBindChat *>(pUserData);
	pThis->RemoveAllBinds();
}

void CBindChat::ConBindchatDefaults(IConsole::IResult *pResult, void *pUserData)
{
	CBindChat *pThis = static_cast<CBindChat *>(pUserData);

	for(const CBind &Bind : gs_aDefaultChatBinds)
		if(!pThis->AddBind(Bind))
			return;
}

bool CBindChat::AddBind(const CBind &Bind)
{
	return QmPublishChatBind(m_vBinds, Bind);
}

bool CBindChat::RemoveBind(const char *pName)
{
	for(auto It = m_vBinds.begin(); It != m_vBinds.end(); ++It)
	{
		if(str_comp(It->m_aName, pName) == 0)
		{
			m_vBinds.erase(It);
			return true;
		}
	}
	return false;
}

void CBindChat::RemoveAllBinds()
{
	m_vBinds.clear();
}

void CBindChat::OnConsoleInit()
{
	IConfigManager *pConfigManager = Kernel()->RequestInterface<IConfigManager>();
	if(pConfigManager)
		pConfigManager->RegisterCallback(ConfigSaveCallback, this, ConfigDomain::TCLIENTCHATBINDS);

	Console()->Register("bindchat", "s[name] r[command]", CFGFLAG_CLIENT, ConAddBindchat, this, "Add a chat bind");
	Console()->Register("bindchats", "?s[name]", CFGFLAG_CLIENT, ConBindchats, this, "Print command executed by this name or all chat binds");
	Console()->Register("unbindchat", "s[name]", CFGFLAG_CLIENT, ConRemoveBindchat, this, "Remove a chat bind");
	Console()->Register("unbindchatall", "", CFGFLAG_CLIENT, ConRemoveBindchatAll, this, "Removes all chat binds");
	Console()->Register("bindchatdefaults", "", CFGFLAG_CLIENT, ConBindchatDefaults, this, "Adds default chat binds");

	ConBindchatDefaults(nullptr, this);
}

void CBindChat::ExecuteBind(const CBindChat::CBind &Bind, const char *pArgs)
{
	char aBuf[BINDCHAT_MAX_CMD] = "";
	str_append(aBuf, Bind.m_aCommand);
	if(pArgs && pArgs[0] != '\0')
	{
		str_append(aBuf, " ");
		str_append(aBuf, pArgs);
		// Remove extra space caused by tab
		if(aBuf[str_length(aBuf) - 1] == ' ')
			aBuf[str_length(aBuf) - 1] = '\0';
	}
	Console()->ExecuteLine(aBuf);
}

bool CBindChat::CheckBindChat(const char *pText)
{
	const char *pSpace = str_find(pText, " ");
	size_t SpaceIndex = pSpace ? pSpace - pText : strlen(pText);
	for(const CBind &Bind : m_vBinds)
	{
		if(str_comp_nocase_num(pText, Bind.m_aName, SpaceIndex) == 0)
			return true;
	}
	return false;
}

bool CBindChat::ChatDoBinds(const char *pText)
{
	if(pText[0] == ' ' || pText[0] == '\0' || pText[1] == '\0')
		return false;

	CChat &Chat = GameClient()->m_Chat;
	const char *pSpace = str_find(pText, " ");
	size_t SpaceIndex = pSpace ? pSpace - pText : strlen(pText);
	for(const CBind &Bind : m_vBinds)
	{
		if(str_startswith_nocase(pText, Bind.m_aName) &&
			str_comp_nocase_num(pText, Bind.m_aName, SpaceIndex) == 0)
		{
			ExecuteBind(Bind, pSpace ? pSpace + 1 : nullptr);
			// Add to history (see CChat::SendChatQueued)
			QmAppendChatHistory(Chat.m_History, 0, pText);
			return true;
		}
	}
	return false;
}

void CBindChat::ConfigSaveCallback(IConfigManager *pConfigManager, void *pUserData)
{
	const auto *pThis = static_cast<const CBindChat *>(pUserData);
	std::vector<std::reference_wrapper<const CBind>> vDefaultBinds;
	for(const CBind &Bind : gs_aDefaultChatBinds)
		vDefaultBinds.emplace_back(Bind);
	const auto vLines = QmPrepareChatBindConfig(pThis->m_vBinds, std::move(vDefaultBinds));
	for(const auto &Line : vLines)
		pConfigManager->WriteLine(Line.c_str(), ConfigDomain::TCLIENTCHATBINDS);
}
