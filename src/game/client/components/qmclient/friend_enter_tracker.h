#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_FRIEND_ENTER_TRACKER_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_FRIEND_ENTER_TRACKER_H

#include <engine/friends.h>

#include <algorithm>
#include <chrono>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace qm_friend_notify
{
	enum class EPresenceEvent
	{
		NONE,
		ENTER,
		LEAVE,
	};

	struct CPresenceMessage
	{
		EPresenceEvent m_Event = EPresenceEvent::NONE;
		std::string m_Name;
		std::string m_NewName;
	};

	inline CPresenceMessage ParsePresenceMessage(int Sender, int Team, std::string_view Text)
	{
		if(Sender != -1 || Team != 0 || Text.empty() || Text.front() != '\'')
			return {};

		const auto ExtractName = [&](size_t End, EPresenceEvent Event) -> CPresenceMessage {
			const std::string_view Name = Text.substr(1, End - 1);
			if(Name.empty() || Name.size() >= MAX_NAME_LENGTH || Name.find_first_of("\r\n") != std::string_view::npos)
				return {};
			return {Event, std::string(Name), {}};
		};
		static constexpr std::string_view s_aJoinSuffixes[] = {
			"' entered and joined the game",
			"' joined the game",
			"' entered and joined the red team",
			"' entered and joined the blue team",
			"' entered and joined the spectators",
			"' 已进入并加入了 game",
			"' 已进入并加入了 spectators",
		};
		for(const auto Suffix : s_aJoinSuffixes)
			if(Text.size() > Suffix.size() && Text.ends_with(Suffix))
				return ExtractName(Text.size() - Suffix.size(), EPresenceEvent::ENTER);

		static constexpr std::string_view s_aLeaveMarkers[] = {"' has left the game", "' 离开了游戏"};
		for(const auto Marker : s_aLeaveMarkers)
		{
			const size_t End = Text.find(Marker, 1);
			if(End == std::string_view::npos)
				continue;
			const std::string_view Reason = Text.substr(End + Marker.size());
			if(Reason.empty() || (Reason.starts_with(" (") && Reason.ends_with(")")) ||
				(Reason.starts_with("（") && Reason.ends_with("）")))
				return ExtractName(End, EPresenceEvent::LEAVE);
		}
		// 改名后旧昵称已不在场，新昵称不视作一次入服。
		static constexpr std::string_view s_aRenameMarkers[] = {"' changed name to '", "' 改名为 '"};
		for(const auto Marker : s_aRenameMarkers)
		{
			const size_t End = Text.find(Marker, 1);
			if(End != std::string_view::npos && Text.ends_with("'") && Text.size() > End + Marker.size() + 1)
			{
				auto Message = ExtractName(End, EPresenceEvent::LEAVE);
				const auto NewName = Text.substr(End + Marker.size(), Text.size() - End - Marker.size() - 1);
				if(!Message.m_Name.empty() && NewName.size() < MAX_NAME_LENGTH && NewName.find_first_of("\r\n") == std::string_view::npos)
					Message.m_NewName = NewName;
				return Message;
			}
		}
		return {};
	}

	// 只有服务端出入提示改变状态，不再从玩家快照和本地计时推断入服。
	class CEnterTracker
	{
		std::vector<std::string> m_vPresentNames;

	public:
		void Reset() noexcept { m_vPresentNames.clear(); }
		void Swap(CEnterTracker &Other) noexcept { m_vPresentNames.swap(Other.m_vPresentNames); }

		CPresenceMessage OnMessage(int Sender, int Team, std::string_view Text, const IFriends &Friends,
			std::string_view MainName, std::string_view DummyName)
		{
			CPresenceMessage Message = ParsePresenceMessage(Sender, Team, Text);
			if(Message.m_Event == EPresenceEvent::LEAVE)
			{
				m_vPresentNames.erase(std::remove(m_vPresentNames.begin(), m_vPresentNames.end(), Message.m_Name), m_vPresentNames.end());
				return Message;
			}
			if(Message.m_Event != EPresenceEvent::ENTER || Message.m_Name == MainName || Message.m_Name == DummyName ||
				std::find(m_vPresentNames.begin(), m_vPresentNames.end(), Message.m_Name) != m_vPresentNames.end())
				return {};

			// 入服提示没有战队信息；本功能按完整昵称匹配个人好友。
			for(int Index = 0; Index < Friends.NumFriends(); ++Index)
			{
				if(Message.m_Name == Friends.GetFriend(Index)->m_aName)
				{
					m_vPresentNames.push_back(Message.m_Name);
					return Message;
				}
			}
			return {};
		}
	};

	// 每位好友从各自的入服提示起计时，只合并已到期的问候。
	class CGreetQueue
	{
	public:
		using CClock = std::chrono::steady_clock;

	private:
		struct SPending
		{
			std::string m_Name;
			CClock::time_point m_ReadyAt;
		};
		std::vector<SPending> m_vPending;

	public:
		void Reset() noexcept { m_vPending.clear(); }
		void Swap(CGreetQueue &Other) noexcept { m_vPending.swap(Other.m_vPending); }
		bool Empty() const { return m_vPending.empty(); }

		void Add(const std::string &Name, CClock::time_point Now)
		{
			if(!Name.empty() && std::none_of(m_vPending.begin(), m_vPending.end(), [&](const SPending &Entry) { return Entry.m_Name == Name; }))
				m_vPending.push_back({Name, Now + std::chrono::seconds(1)});
		}

		void Remove(const std::string &Name)
		{
			std::erase_if(m_vPending, [&](const SPending &Entry) { return Entry.m_Name == Name; });
		}

		template<typename TResolve, typename TSend>
		bool TrySend(CClock::time_point Now, const TResolve &Resolve, const TSend &Send)
		{
			// 等待期间可能清空通用或专属文本。取消已无问候的名字，避免稍后补发。
			std::erase_if(m_vPending, [&](const SPending &Entry) { return Resolve(Entry.m_Name).empty(); });
			if(m_vPending.empty() || m_vPending.front().m_ReadyAt > Now)
				return false;

			// 按入服顺序每次只提交一条公聊。文本不同或整条放不下时留给下一次。
			const std::string_view Text = Resolve(m_vPending.front().m_Name);
			std::string Message = m_vPending.front().m_Name;
			auto End = m_vPending.begin() + 1;
			for(; End != m_vPending.end() && End->m_ReadyAt <= Now; ++End)
			{
				if(Resolve(End->m_Name) != Text || Message.size() + 1 + End->m_Name.size() + 2 + Text.size() >= MAX_CHAT_LENGTH)
					break;
				Message += ' ';
				Message += End->m_Name;
			}
			Message += ": ";
			Message += Text;
			if(!Send(Message))
				return false;
			m_vPending.erase(m_vPending.begin(), End);
			return true;
		}
	};
}

#endif
