#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_FRIEND_GREETINGS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_FRIEND_GREETINGS_H

#include <base/str.h>

#include <engine/friends.h>
#include <engine/shared/config.h>

#include <map>
#include <string>
#include <string_view>

namespace qm_friend_notify
{
	// 入服提示只有完整昵称。同名的不同战队记录共用一条问候，不写入好友码。
	class CFriendGreetings
	{
		std::map<std::string, std::string, std::less<>> m_Texts;

		static void ConSetGreeting(IConsole::IResult *pResult, void *pUser)
		{
			static_cast<CFriendGreetings *>(pUser)->Set(pResult->GetString(0), pResult->GetString(1));
		}

	public:
		static constexpr size_t MAX_TEXT_SIZE = sizeof(CConfig::m_QmFriendEnterGreetText);

		const char *Personal(std::string_view Name) const
		{
			const auto It = m_Texts.find(Name);
			return It == m_Texts.end() ? "" : It->second.c_str();
		}

		std::string_view Resolve(std::string_view Name, std::string_view DefaultText) const
		{
			const char *pText = Personal(Name);
			return *pText ? std::string_view(pText) : DefaultText;
		}

		bool Set(const char *pName, const char *pText)
		{
			const auto Valid = [](const char *pValue, size_t Limit) {
				return pValue && str_utf8_check(pValue) && std::string_view(pValue).size() < Limit &&
				       std::string_view(pValue).find_first_of("\r\n") == std::string_view::npos;
			};
			if(!Valid(pName, MAX_NAME_LENGTH) || !*pName || !Valid(pText, MAX_TEXT_SIZE))
				return false;
			if(!*pText)
				m_Texts.erase(pName);
			else if(m_Texts.size() < static_cast<size_t>(IFriends::MAX_FRIENDS) || m_Texts.contains(pName))
				m_Texts.insert_or_assign(pName, pText);
			else
				return false;
			return true;
		}

		void Register(IConsole &Console)
		{
			Console.Register("qm_friend_greeting", "s[name] r[text]", CFGFLAG_CLIENT, ConSetGreeting, this, "Set a personal greeting by exact friend name, or clear it with empty text");
		}

		template<typename TWriteLine>
		void Save(const TWriteLine &WriteLine) const
		{
			static_assert(sizeof("qm_friend_greeting \"\" \"\"") + 2 * (MAX_NAME_LENGTH + MAX_TEXT_SIZE) <= IConsole::CMDLINE_LENGTH);
			for(const auto &[Name, Text] : m_Texts)
			{
				char aLine[IConsole::CMDLINE_LENGTH] = "qm_friend_greeting \"";
				char *pDst = aLine + str_length(aLine);
				str_escape(&pDst, Name.c_str(), aLine + sizeof(aLine));
				*pDst++ = '"';
				*pDst++ = ' ';
				*pDst++ = '"';
				str_escape(&pDst, Text.c_str(), aLine + sizeof(aLine));
				*pDst++ = '"';
				*pDst = '\0';
				WriteLine(aLine);
			}
		}
	};
}

#endif
