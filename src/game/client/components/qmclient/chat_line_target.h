#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_LINE_TARGET_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_LINE_TARGET_H

#include "friend_enter_tracker.h"

#include <string>
#include <string_view>

namespace qm_chat_line_target
{
	inline std::string ServerPlayer(int Sender, int Team, std::string_view Text)
	{
		if(Sender != -1 || Team != 0)
			return {};
		if(Text.starts_with("*** "))
			Text.remove_prefix(4);
		const auto Message = qm_friend_notify::ParsePresenceMessage(Sender, Team, Text);
		if(!Message.m_Name.empty())
			return Message.m_NewName.empty() ? Message.m_Name : Message.m_NewName;

		// 切队也会指向玩家，但不能作为好友入服通知。
		static constexpr std::string_view s_aTeamSuffixes[] = {
			"' joined the red team", "' joined the blue team", "' joined the spectators",
			"' 加入了 game", "' 加入了 spectators"};
		if(Text.starts_with("'"))
		{
			for(const auto Suffix : s_aTeamSuffixes)
			{
				if(Text.size() <= Suffix.size() + 1 || !Text.ends_with(Suffix))
					continue;
				const auto Name = Text.substr(1, Text.size() - Suffix.size() - 1);
				if(Name.size() < MAX_NAME_LENGTH && Name.find_first_of("\r\n") == std::string_view::npos)
					return std::string(Name);
			}
		}
		return {};
	}

	// 服务器提示没有玩家编号。普通发言保留发送时的编号，防止旧消息指向后来占用该位置的玩家。
	template<typename TActiveName>
	int Resolve(int Sender, std::string_view Name, int Count, TActiveName ActiveName)
	{
		if(Name.empty() || Sender < -1 || Sender >= Count)
			return -1;
		if(Sender >= 0)
			return ActiveName(Sender) == Name ? Sender : -1;
		int Target = -1;
		for(int Id = 0; Id < Count; ++Id)
		{
			if(ActiveName(Id) != Name)
				continue;
			if(Target >= 0)
				return -1;
			Target = Id;
		}
		return Target;
	}
}

#endif
