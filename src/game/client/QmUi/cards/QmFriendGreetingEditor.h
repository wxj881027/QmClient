#ifndef GAME_CLIENT_QMUI_CARDS_QMFRIENDGREETINGEDITOR_H
#define GAME_CLIENT_QMUI_CARDS_QMFRIENDGREETINGEDITOR_H

#include <game/client/components/qmclient/friend_greetings.h>

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

class CQmFriendGreetingEditor
{
	std::optional<uint64_t> m_Revision;
	std::vector<std::string> m_vNames;
	std::vector<const char *> m_vpOptions;
	int m_Selected = -1;

public:
	CQmFriendGreetingEditor() = default;
	CQmFriendGreetingEditor(const CQmFriendGreetingEditor &) = delete;
	CQmFriendGreetingEditor &operator=(const CQmFriendGreetingEditor &) = delete;

	int Selected() const { return m_Selected; }
	const char *Name() const { return m_Selected < 0 ? "" : m_vpOptions[m_Selected]; }
	const auto &Options() const { return m_vpOptions; }

	bool Refresh(const IFriends &Friends)
	{
		if(m_Revision == Friends.Revision())
			return false;

		// 好友码导入和分组调整都可能改变索引，按原昵称恢复选择。
		std::vector<std::string> vNames;
		for(int i = 0; i < Friends.NumFriends(); ++i)
		{
			const char *pName = Friends.GetFriend(i)->m_aName;
			if(*pName)
				vNames.emplace_back(pName);
		}
		std::sort(vNames.begin(), vNames.end());
		vNames.erase(std::unique(vNames.begin(), vNames.end()), vNames.end());
		std::vector<const char *> vpOptions;
		vpOptions.reserve(vNames.size());
		for(const auto &Option : vNames)
			vpOptions.push_back(Option.c_str());

		const auto It = std::find(vNames.begin(), vNames.end(), Name());
		const bool Changed = It == vNames.end() && (m_Selected >= 0 || !vNames.empty());
		m_Selected = It != vNames.end() ? static_cast<int>(It - vNames.begin()) : (vNames.empty() ? -1 : 0);
		m_vNames.swap(vNames);
		m_vpOptions.swap(vpOptions);
		m_Revision = Friends.Revision();
		return Changed;
	}

	bool Select(int Index)
	{
		if(Index < 0 || Index >= static_cast<int>(m_vpOptions.size()) || Index == m_Selected)
			return false;
		m_Selected = Index;
		return true;
	}

	const char *Text(const qm_friend_notify::CFriendGreetings &Greetings) const
	{
		return Greetings.Personal(Name());
	}

	bool Commit(qm_friend_notify::CFriendGreetings &Greetings, const char *pText) const
	{
		return m_Selected >= 0 && Greetings.Set(Name(), pText);
	}
};

#endif
