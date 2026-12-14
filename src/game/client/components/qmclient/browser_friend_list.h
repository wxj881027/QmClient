#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_FRIEND_LIST_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_FRIEND_LIST_H

#include <base/math.h>
#include <base/system.h>

#include <engine/friends.h>
#include <engine/serverbrowser.h>

#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// 好友面板只在源数据变化时重建。在线条目保存服务器值快照，避免列表刷新后引用失效。
class CQmBrowserFriendList
{
public:
	class CItem
	{
		char m_aName[MAX_NAME_LENGTH];
		char m_aClan[MAX_CLAN_LENGTH];
		char m_aCategory[IFriends::MAX_FRIEND_CATEGORY_LENGTH];
		std::shared_ptr<const CServerInfo> m_pServerInfo;
		bool m_IsPinned;
		int m_FriendState;
		bool m_IsIndividuallyFollowed;
		bool m_IsPlayer;
		bool m_IsAfk;
		char m_aSkin[MAX_SKIN_LENGTH];
		bool m_CustomSkinColors;
		int m_CustomSkinColorBody;
		int m_CustomSkinColorFeet;
		char m_aaSkin7[protocol7::NUM_SKINPARTS][protocol7::MAX_SKIN_LENGTH];
		bool m_aUseCustomSkinColor7[protocol7::NUM_SKINPARTS];
		int m_aCustomSkinColor7[protocol7::NUM_SKINPARTS];

	public:
		CItem(const CFriendInfo *pFriendInfo) :
			m_IsPinned(pFriendInfo->m_Pinned), m_FriendState(IFriends::FRIEND_PLAYER), m_IsIndividuallyFollowed(true), m_IsPlayer(false), m_IsAfk(false), m_CustomSkinColors(false), m_CustomSkinColorBody(0), m_CustomSkinColorFeet(0)
		{
			str_copy(m_aName, pFriendInfo->m_aName);
			str_copy(m_aClan, pFriendInfo->m_aClan);
			str_copy(m_aCategory, pFriendInfo->m_aCategory[0] != '\0' ? pFriendInfo->m_aCategory : IFriends::DEFAULT_CATEGORY);
			m_aSkin[0] = '\0';
			for(int Part = 0; Part < protocol7::NUM_SKINPARTS; ++Part)
			{
				m_aaSkin7[Part][0] = '\0';
				m_aUseCustomSkinColor7[Part] = false;
				m_aCustomSkinColor7[Part] = 0;
			}
		}

		CItem(const CServerInfo::CClient &Client, std::shared_ptr<const CServerInfo> pServerInfo, const char *pCategory, int FriendState, const CFriendInfo *pPlayerFollow) :
			m_pServerInfo(std::move(pServerInfo)), m_IsPinned(FriendState == IFriends::FRIEND_PLAYER && pPlayerFollow && pPlayerFollow->m_Pinned), m_FriendState(FriendState), m_IsIndividuallyFollowed(pPlayerFollow != nullptr), m_IsPlayer(Client.m_Player), m_IsAfk(Client.m_Afk), m_CustomSkinColors(Client.m_CustomSkinColors), m_CustomSkinColorBody(Client.m_CustomSkinColorBody), m_CustomSkinColorFeet(Client.m_CustomSkinColorFeet)
		{
			str_copy(m_aName, Client.m_aName);
			str_copy(m_aClan, Client.m_aClan);
			str_copy(m_aCategory, pCategory != nullptr && pCategory[0] != '\0' ? pCategory : IFriends::DEFAULT_CATEGORY);
			str_copy(m_aSkin, Client.m_aSkin);
			for(int Part = 0; Part < protocol7::NUM_SKINPARTS; ++Part)
			{
				str_copy(m_aaSkin7[Part], Client.m_aaSkin7[Part]);
				m_aUseCustomSkinColor7[Part] = Client.m_aUseCustomSkinColor7[Part];
				m_aCustomSkinColor7[Part] = Client.m_aCustomSkinColor7[Part];
			}
		}

		const char *Name() const { return m_aName; }
		const char *Clan() const { return m_aClan; }
		const char *Category() const { return m_aCategory; }
		bool IsPinned() const { return m_IsPinned; }
		const CServerInfo *ServerInfo() const { return m_pServerInfo.get(); }
		int FriendState() const { return m_FriendState; }
		bool IsIndividuallyFollowed() const { return m_IsIndividuallyFollowed; }
		bool IsPlayer() const { return m_IsPlayer; }
		bool IsAfk() const { return m_IsAfk; }
		const char *Skin() const { return m_aSkin; }
		bool CustomSkinColors() const { return m_CustomSkinColors; }
		int CustomSkinColorBody() const { return m_CustomSkinColorBody; }
		int CustomSkinColorFeet() const { return m_CustomSkinColorFeet; }
		const char *Skin7(int Part) const { return m_aaSkin7[Part]; }
		bool UseCustomSkinColor7(int Part) const { return m_aUseCustomSkinColor7[Part]; }
		int CustomSkinColor7(int Part) const { return m_aCustomSkinColor7[Part]; }

		bool operator<(const CItem &Other) const
		{
			const int Result = str_comp_nocase(m_aName, Other.m_aName);
			return Result < 0 || (Result == 0 && str_comp_nocase(m_aClan, Other.m_aClan) < 0);
		}
	};

	struct SFollowedClanGroup
	{
		std::string m_Tag;
		std::vector<CItem> m_vMembers;
	};

private:
	std::vector<std::vector<CItem>> m_vvFriends;
	std::vector<SFollowedClanGroup> m_vFollowedClans;
	const IFriends *m_pFriends = nullptr;
	const IServerBrowser *m_pBrowser = nullptr;
	uint64_t m_FriendsRevision = 0;
	uint64_t m_BrowserRevision = 0;
	bool m_IgnoreClan = false;

public:
	const std::vector<std::vector<CItem>> &Groups() const { return m_vvFriends; }
	const std::vector<SFollowedClanGroup> &FollowedClans() const { return m_vFollowedClans; }

	template<typename TCopyServer>
	bool Update(const IFriends &Friends, const IServerBrowser &Browser, bool IgnoreClan, TCopyServer &&CopyServer) noexcept
	{
		try
		{
			const uint64_t FriendsRevision = Friends.Revision();
			const uint64_t BrowserRevision = Browser.FriendListRevision();
			if(m_pFriends == &Friends && m_pBrowser == &Browser && m_FriendsRevision == FriendsRevision && m_BrowserRevision == BrowserRevision && m_IgnoreClan == IgnoreClan)
				return true;
			const int NumCategories = std::max(1, Friends.NumCategories());
			std::vector<std::vector<CItem>> vvFriends(NumCategories);
			const int OfflineCategoryIndex = std::max(0, Friends.FindCategory(IFriends::OFFLINE_CATEGORY));
			std::vector<SFollowedClanGroup> vFollowedClans;
			std::unordered_map<std::string_view, size_t> ClanIndices;
			struct SPlayerFollow
			{
				const CFriendInfo *m_pInfo;
				int m_CategoryIndex;
				bool m_Online = false;
			};
			using TPlayerKey = std::pair<std::string_view, std::string_view>;
			std::map<TPlayerKey, SPlayerFollow> Players;
			const auto PlayerKey = [IgnoreClan](const char *pName, const char *pClan) -> TPlayerKey {
				return {pName, IgnoreClan ? "" : pClan};
			};
			const int DefaultCategoryIndex = std::max(0, Friends.FindCategory(Friends.DefaultCategory()));
			for(int FriendIndex = 0; FriendIndex < Friends.NumFriends(); ++FriendIndex)
			{
				const CFriendInfo *pFriendInfo = Friends.GetFriend(FriendIndex);
				if(pFriendInfo->m_aName[0] != '\0')
				{
					int CategoryIndex = Friends.FindCategory(pFriendInfo->m_aCategory);
					if(CategoryIndex < 0 || CategoryIndex == OfflineCategoryIndex)
						CategoryIndex = DefaultCategoryIndex;
					Players.try_emplace(PlayerKey(pFriendInfo->m_aName, pFriendInfo->m_aClan), SPlayerFollow{pFriendInfo, CategoryIndex});
				}
				else if(pFriendInfo->m_aClan[0] != '\0' && ClanIndices.try_emplace(pFriendInfo->m_aClan, vFollowedClans.size()).second)
					vFollowedClans.push_back({pFriendInfo->m_aClan, {}});
			}
			const int NumServers = Players.empty() && ClanIndices.empty() ? 0 : Browser.NumServers();
			for(int ServerIndex = 0; ServerIndex < NumServers; ++ServerIndex)
			{
				const CServerInfo *pServer = Browser.Get(ServerIndex);
				if(pServer == nullptr)
					continue;
				std::shared_ptr<const CServerInfo> pSnapshot;
				for(const CServerInfo::CClient &Client : pServer->m_vClients)
				{
					// 服务器条目只保留最高的关注状态。分别查两种身份，单独关注的玩家也能出现在战队里。
					const auto Clan = ClanIndices.find(Client.m_aClan);
					const auto Player = Players.find(PlayerKey(Client.m_aName, Client.m_aClan));
					const CFriendInfo *pPlayerFollow = Player != Players.end() ? Player->second.m_pInfo : nullptr;
					if(Clan == ClanIndices.end() && pPlayerFollow == nullptr)
						continue;
					if(!pSnapshot)
					{
						// 同服条目共用自有只读快照，不为每个玩家重复复制整份名单。
						pSnapshot = CopyServer(*pServer);
						if(!pSnapshot)
							return false;
					}
					if(Clan != ClanIndices.end())
						vFollowedClans[Clan->second].m_vMembers.emplace_back(Client, pSnapshot, IFriends::CLAN_MEMBERS_CATEGORY, IFriends::FRIEND_CLAN, pPlayerFollow);
					if(pPlayerFollow != nullptr)
					{
						Player->second.m_Online = true;
						const int CategoryIndex = Player->second.m_CategoryIndex;
						vvFriends[CategoryIndex].emplace_back(Client, pSnapshot, Friends.GetCategory(CategoryIndex), IFriends::FRIEND_PLAYER, pPlayerFollow);
					}
				}
			}
			for(int FriendIndex = 0; FriendIndex < Friends.NumFriends(); ++FriendIndex)
			{
				const CFriendInfo *pFriendInfo = Friends.GetFriend(FriendIndex);
				if(pFriendInfo->m_aName[0] != '\0' && !Players.find(PlayerKey(pFriendInfo->m_aName, pFriendInfo->m_aClan))->second.m_Online)
					vvFriends[OfflineCategoryIndex].emplace_back(pFriendInfo);
			}
			for(auto &vFriends : vvFriends)
				std::sort(vFriends.begin(), vFriends.end(), [](const CItem &Left, const CItem &Right) {
					if(Left.IsPinned() != Right.IsPinned())
						return Left.IsPinned();
					return (Left.ServerInfo() != nullptr) != (Right.ServerInfo() != nullptr) ? Left.ServerInfo() != nullptr : Left < Right;
				});
			for(auto &Clan : vFollowedClans)
				std::sort(Clan.m_vMembers.begin(), Clan.m_vMembers.end());
			std::sort(vFollowedClans.begin(), vFollowedClans.end(), [](const SFollowedClanGroup &Left, const SFollowedClanGroup &Right) {
				if(Left.m_vMembers.size() != Right.m_vMembers.size())
					return Left.m_vMembers.size() > Right.m_vMembers.size();
				const int Order = str_utf8_comp_nocase(Left.m_Tag.c_str(), Right.m_Tag.c_str());
				return Order != 0 ? Order < 0 : Left.m_Tag < Right.m_Tag;
			});
			m_vvFriends.swap(vvFriends);
			m_vFollowedClans.swap(vFollowedClans);
			m_pFriends = &Friends;
			m_pBrowser = &Browser;
			m_FriendsRevision = FriendsRevision;
			m_BrowserRevision = BrowserRevision;
			m_IgnoreClan = IgnoreClan;
			return true;
		}
		catch(...)
		{
			return false;
		}
	}

	bool Update(const IFriends &Friends, const IServerBrowser &Browser, bool IgnoreClan) noexcept
	{
		return Update(Friends, Browser, IgnoreClan, [](const CServerInfo &Info) { return std::make_shared<CServerInfo>(Info); });
	}
};

// 搜索只记索引和少量预览名字。服务器列表换代或输入改变才重扫，绘制时借用当前服务器数据。
class CQmBrowserFollowSearch
{
public:
	struct SOnlinePlayer
	{
		const CServerInfo *m_pServer = nullptr;
		const CServerInfo::CClient *m_pClient = nullptr;
	};

	struct SClanPreview
	{
		int m_Online = 0;
		std::array<std::string, 3> m_aNames;
	};

	void Update(const IServerBrowser &Browser, std::string_view Query, bool ClanMode)
	{
		const uint64_t Revision = Browser.FriendListRevision();
		if(m_pBrowser == &Browser && m_BrowserRevision == Revision && m_Query == Query && m_ClanMode == ClanMode)
			return;

		m_pBrowser = &Browser;
		m_BrowserRevision = Revision;
		m_Query = Query;
		m_ClanMode = ClanMode;
		m_ClanPreview = {};
		m_ServerIndex = -1;
		m_ClientIndex = 0;
		int BestLatency = -1;
		const int NumServers = Query.empty() ? 0 : Browser.NumServers();
		for(int ServerIndex = 0; ServerIndex < NumServers; ++ServerIndex)
		{
			const CServerInfo *pServer = Browser.Get(ServerIndex);
			if(pServer == nullptr)
				continue;
			for(size_t ClientIndex = 0; ClientIndex < pServer->m_vClients.size(); ++ClientIndex)
			{
				const auto &Client = pServer->m_vClients[ClientIndex];
				if(ClanMode)
				{
					if(Query != Client.m_aClan)
						continue;
					if(m_ClanPreview.m_Online < (int)m_ClanPreview.m_aNames.size())
						m_ClanPreview.m_aNames[m_ClanPreview.m_Online] = Client.m_aName;
					++m_ClanPreview.m_Online;
				}
				else if(Query == Client.m_aName && (m_ServerIndex < 0 || (pServer->m_Latency >= 0 && (BestLatency < 0 || pServer->m_Latency < BestLatency))))
				{
					m_ServerIndex = ServerIndex;
					m_ClientIndex = ClientIndex;
					BestLatency = pServer->m_Latency;
				}
			}
		}
	}

	SOnlinePlayer OnlinePlayer() const
	{
		if(m_ServerIndex < 0 || m_pBrowser->FriendListRevision() != m_BrowserRevision)
			return {};
		const CServerInfo *pServer = m_pBrowser->Get(m_ServerIndex);
		if(pServer == nullptr || m_ClientIndex >= pServer->m_vClients.size())
			return {};
		return {pServer, &pServer->m_vClients[m_ClientIndex]};
	}

	const SClanPreview &ClanPreview() const { return m_ClanPreview; }

private:
	const IServerBrowser *m_pBrowser = nullptr;
	uint64_t m_BrowserRevision = 0;
	std::string m_Query;
	bool m_ClanMode = false;
	int m_ServerIndex = -1;
	size_t m_ClientIndex = 0;
	SClanPreview m_ClanPreview;
};

#endif
