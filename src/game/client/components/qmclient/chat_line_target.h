#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_LINE_TARGET_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_CHAT_LINE_TARGET_H

#include "friend_enter_tracker.h"

#include <base/str.h>

#include <string>
#include <string_view>

namespace qm_chat_line_target
{
	inline std::string ServerPlayer(int Sender, int Team, std::string_view Text)
	{
		if(Sender != -1 || Team != 0)
			return {};
		const auto Trim = [&] {
			while(!Text.empty() && str_isspace(Text.front()))
				Text.remove_prefix(1);
			while(!Text.empty() && str_isspace(Text.back()))
				Text.remove_suffix(1);
		};
		Trim();
		if(Text.starts_with("***"))
		{
			Text.remove_prefix(3);
			Trim();
		}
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

	// 名字可留在历史消息里供复制，面向玩家的操作只看这一帧的在线目标。
	struct SMenuActions
	{
		int m_Target;
		bool m_Local;
		bool m_PrivateLine;
		bool m_SupportsWhisper;

		bool OnlinePeer() const { return m_Target >= 0 && !m_Local; }
		bool CanWhisper() const { return OnlinePeer() && m_SupportsWhisper; }
		// 公开消息可以单独复读。私信复读和回复都不能退回到公开频道。
		bool CanRepeat() const { return !m_PrivateLine || CanWhisper(); }
		bool CanReply() const { return m_Target >= 0 && CanRepeat(); }
	};

	inline bool NameBoundary(std::string_view Text, size_t Pos, bool Before)
	{
		if(Before ? Pos == 0 : Pos == Text.size())
			return true;
		const char Ch = Text[Before ? Pos - 1 : Pos];
		if(str_isspace(Ch) || std::string_view("()[]{}<>:;,!?\"|@").find(Ch) != std::string_view::npos)
			return true;
		if(Ch == '\'' || Ch == '.')
		{
			// 词中的撇号和点不分隔昵称，避免把 O'Brien、a.b 拆成两人。
			return Before ? Pos == 1 || str_isspace(Text[Pos - 2]) || std::string_view("([:").find(Text[Pos - 2]) != std::string_view::npos :
					Pos + 1 == Text.size() || str_isspace(Text[Pos + 1]) || std::string_view(".,:;!?)]").find(Text[Pos + 1]) != std::string_view::npos;
		}
		if(static_cast<unsigned char>(Ch) < 0x80)
			return false;
		for(const char *const pSeparator : {"，", "。", "、", "：", "；", "！", "？", "（", "）", "【", "】", "「", "」", "“", "”", "‘", "’", "　"})
			if(Before ? Text.substr(0, Pos).ends_with(pSeparator) : Text.substr(Pos).starts_with(pSeparator))
				return true;
		return false;
	}

	// 只在打开服务器消息菜单时查找。含空格、标点的长昵称整体匹配，不再把其中的短昵称当成第二人。
	template<typename TActiveName>
	int UniqueOnlinePlayer(std::string_view Text, int Count, TActiveName ActiveName)
	{
		int Target = -1;
		for(size_t Pos = 0; Pos < Text.size();)
		{
			size_t Length = 0;
			int Match = -1;
			if(NameBoundary(Text, Pos, true))
			{
				const auto Tail = Text.substr(Pos);
				for(int Id = 0; Id < Count; ++Id)
				{
					const std::string_view Name = ActiveName(Id);
					if(Name.empty() || Name.size() < Length || !Tail.starts_with(Name) || !NameBoundary(Text, Pos + Name.size(), false))
						continue;
					Match = Name.size() == Length ? -1 : Id;
					Length = Name.size();
				}
			}
			if(Length == 0)
			{
				++Pos;
				continue;
			}
			if(Match < 0 || (Target >= 0 && Target != Match))
				return -1;
			Target = Match;
			Pos += Length;
		}
		return Target;
	}

	template<typename TActiveName, typename THideIdentity>
	std::string ServerMenuName(int Sender, int Team, std::string_view Text, int Count, TActiveName ActiveName, THideIdentity HideIdentity)
	{
		if(Sender != -1)
			return {};
		// 已知句式保留主语供离线时复制。未知句式必须有唯一在线目标。
		auto Name = ServerPlayer(Sender, Team, Text);
		if(!Name.empty())
			return HideIdentity(Resolve(Sender, Name, Count, ActiveName)) ? std::string() : Name;
		const int Id = UniqueOnlinePlayer(Text, Count, ActiveName);
		return Id < 0 || HideIdentity(Id) ? std::string() : std::string(ActiveName(Id));
	}
}

#endif
