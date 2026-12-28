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
#include <unordered_set>
#include <utility>
#include <vector>

// 统计页采用筛选后的服务器范围，好友面板采用全部服务器。这里只保留去重后的数量。
class CQmBrowserOnlineFriends
{
	const IServerBrowser *m_pBrowser = nullptr;
	uint64_t m_Revision = 0;
	int m_Count = 0;

public:
	int Count(const IServerBrowser &Browser)
	{
		const uint64_t Revision = Browser.SortedRowsRevision();
		if(m_pBrowser == &Browser && m_Revision == Revision)
			return m_Count;
		std::unordered_set<std::string> Seen;
		const int NumServers = Browser.NumSortedServers();
		for(int Index = 0; Index < NumServers; ++Index)
		{
			const auto *pServer = Browser.SortedGet(Index);
			if(!pServer)
				continue;
			for(const auto &Player : pServer->m_vClients)
			{
				if(Player.m_FriendState != IFriends::FRIEND_PLAYER)
					continue;
				std::string Key(Player.m_aName);
				Key.push_back('\x1f');
				Key.append(Player.m_aClan);
				Seen.emplace(std::move(Key));
			}
		}
		m_Count = static_cast<int>(Seen.size());
		m_pBrowser = &Browser;
		m_Revision = Revision;
		return m_Count;
	}
};

// 好友面板只在源数据变化时重建。在线条目保存服务器值快照，避免列表刷新后引用失效。
class CQmBrowserFriendList
{
public:
	class CItem
	{
		friend class CQmBrowserFriendList;
		char m_aName[MAX_NAME_LENGTH];
		char m_aClan[MAX_CLAN_LENGTH];
		char m_aCategory[IFriends::MAX_FRIEND_CATEGORY_LENGTH];
		std::shared_ptr<const CServerInfo> m_pServerInfo;
		size_t m_SnapshotIndex = 0;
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

		CItem(const CServerInfo::CClient &Client, std::shared_ptr<const CServerInfo> pServerInfo, size_t SnapshotIndex, const char *pCategory, int FriendState, const CFriendInfo *pPlayerFollow) :
			m_pServerInfo(std::move(pServerInfo)), m_SnapshotIndex(SnapshotIndex), m_IsPinned(FriendState == IFriends::FRIEND_PLAYER && pPlayerFollow && pPlayerFollow->m_Pinned), m_FriendState(FriendState), m_IsIndividuallyFollowed(pPlayerFollow != nullptr), m_IsPlayer(Client.m_Player), m_IsAfk(Client.m_Afk), m_CustomSkinColors(Client.m_CustomSkinColors), m_CustomSkinColorBody(Client.m_CustomSkinColorBody), m_CustomSkinColorFeet(Client.m_CustomSkinColorFeet)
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
	struct SSnapshot
	{
		int m_ServerIndex;
		std::shared_ptr<const CServerInfo> m_pServer;
	};
	std::vector<SSnapshot> m_vSnapshots;
	std::vector<int> m_vOnlineCounts;
	int m_ClanMembers = 0;
	int m_PlayerItems = 0;
	uint64_t m_SortedRevision = 0;
	std::vector<std::vector<CItem>> m_vvFriends;
	std::vector<SFollowedClanGroup> m_vFollowedClans;
	const IFriends *m_pFriends = nullptr;
	const IServerBrowser *m_pBrowser = nullptr;
	uint64_t m_FriendsRevision = 0;
	uint64_t m_BrowserRevision = 0;
	bool m_IgnoreClan = false;

	// 单独补测延迟不改变玩家归属。只读取有关注对象的服务器，先准备所有新快照，
	// 再一次替换个人分组和战队的引用，失败时继续使用整份旧视图。
	template<typename F>
	bool RefreshSnapshots(const IServerBrowser &Browser, F &&CopyServer)
	{
		std::vector<std::shared_ptr<const CServerInfo>> vpNext;
		for(size_t Index = 0; Index < m_vSnapshots.size(); ++Index)
		{
			const SSnapshot &Old = m_vSnapshots[Index];
			const auto *pServer = Browser.Get(Old.m_ServerIndex);
			if(!pServer)
				return false;
			if(Old.m_pServer->m_Latency == pServer->m_Latency &&
				Old.m_pServer->m_LatencyIsEstimated == pServer->m_LatencyIsEstimated &&
				Old.m_pServer->m_QmClientCount == pServer->m_QmClientCount)
				continue;
			if(vpNext.empty())
				vpNext.resize(m_vSnapshots.size());
			vpNext[Index] = CopyServer(*pServer);
			if(!vpNext[Index])
				return false;
		}
		if(vpNext.empty())
			return true;
		const auto Publish = [&](std::vector<CItem> &vItems) {
			for(auto &Item : vItems)
				if(Item.m_pServerInfo && vpNext[Item.m_SnapshotIndex])
					Item.m_pServerInfo = vpNext[Item.m_SnapshotIndex];
		};
		for(size_t Index = 0; Index < m_vvFriends.size(); ++Index)
			if(m_vOnlineCounts[Index] > 0)
				Publish(m_vvFriends[Index]);
		for(auto &Clan : m_vFollowedClans)
			Publish(Clan.m_vMembers);
		for(size_t Index = 0; Index < vpNext.size(); ++Index)
			if(vpNext[Index])
				m_vSnapshots[Index].m_pServer = std::move(vpNext[Index]);
		return true;
	}

public:
	const std::vector<std::vector<CItem>> &Groups() const { return m_vvFriends; }
	int OnlineCount(int Group) const { return m_vOnlineCounts[Group]; }
	int ClanMembers() const { return m_ClanMembers; }
	int PlayerItems() const { return m_PlayerItems; }
	const std::vector<SFollowedClanGroup> &FollowedClans() const { return m_vFollowedClans; }

	template<typename TCopyServer>
	bool Update(const IFriends &Friends, const IServerBrowser &Browser, bool IgnoreClan, TCopyServer &&CopyServer) noexcept
	{
		try
		{
			const uint64_t FriendsRevision = Friends.Revision();
			const uint64_t BrowserRevision = Browser.FriendListRevision();
			const uint64_t SortedRevision = Browser.SortedRowsRevision();
			if(m_pFriends == &Friends && m_pBrowser == &Browser && m_FriendsRevision == FriendsRevision &&
				m_SortedRevision == SortedRevision && m_IgnoreClan == IgnoreClan)
			{
				if(m_BrowserRevision != BrowserRevision && !RefreshSnapshots(Browser, CopyServer))
					return false;
				m_BrowserRevision = BrowserRevision;
				return true;
			}
			const int NumCategories = std::max(1, Friends.NumCategories());
			std::vector<std::vector<CItem>> vvFriends(NumCategories);
			std::vector<SSnapshot> vSnapshots;
			std::vector<int> vOnlineCounts(NumCategories, 0);
			int NumClanMembers = 0;
			int NumPlayerItems = 0;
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
						vSnapshots.push_back({ServerIndex, pSnapshot});
					}
					const size_t SnapshotIndex = vSnapshots.size() - 1;
					if(Clan != ClanIndices.end())
					{
						vFollowedClans[Clan->second].m_vMembers.emplace_back(Client, pSnapshot, SnapshotIndex, IFriends::CLAN_MEMBERS_CATEGORY, IFriends::FRIEND_CLAN, pPlayerFollow);
						++NumClanMembers;
					}
					if(pPlayerFollow != nullptr)
					{
						Player->second.m_Online = true;
						const int CategoryIndex = Player->second.m_CategoryIndex;
						vvFriends[CategoryIndex].emplace_back(Client, pSnapshot, SnapshotIndex, Friends.GetCategory(CategoryIndex), IFriends::FRIEND_PLAYER, pPlayerFollow);
						++vOnlineCounts[CategoryIndex];
						++NumPlayerItems;
					}
				}
			}
			for(int FriendIndex = 0; FriendIndex < Friends.NumFriends(); ++FriendIndex)
			{
				const CFriendInfo *pFriendInfo = Friends.GetFriend(FriendIndex);
				if(pFriendInfo->m_aName[0] != '\0' && !Players.find(PlayerKey(pFriendInfo->m_aName, pFriendInfo->m_aClan))->second.m_Online)
				{
					vvFriends[OfflineCategoryIndex].emplace_back(pFriendInfo);
					++NumPlayerItems;
				}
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
			m_vSnapshots.swap(vSnapshots);
			m_vOnlineCounts.swap(vOnlineCounts);
			m_ClanMembers = NumClanMembers;
			m_PlayerItems = NumPlayerItems;
			m_SortedRevision = SortedRevision;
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
		const uint64_t SortedRevision = Browser.SortedRowsRevision();
		if(m_pBrowser != &Browser || m_SortedRevision != SortedRevision || m_Query != Query || m_ClanMode != ClanMode)
		{
			// 一台服务器只保留首个同名玩家。同服延迟相同，后续同名项不会优于首项。
			m_pBrowser = nullptr;
			m_pSavedFriends = nullptr;
			m_Query = Query;
			m_ClanMode = ClanMode;
			m_ClanPreview = {};
			m_vMatches.clear();
			const int NumServers = Query.empty() ? 0 : Browser.NumServers();
			for(int ServerIndex = 0; ServerIndex < NumServers; ++ServerIndex)
			{
				const CServerInfo *pServer = Browser.Get(ServerIndex);
				if(!pServer)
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
					else if(Query == Client.m_aName)
					{
						m_vMatches.push_back({ServerIndex, ClientIndex});
						break;
					}
				}
			}
			m_SortedRevision = SortedRevision;
		}
		else if(m_BrowserRevision == Revision)
			return;

		// 补测延迟后只在原有命中项之间重选，平局沿用浏览器原始顺序。
		m_Best = {};
		int BestLatency = -1;
		for(const auto &Match : m_vMatches)
		{
			const CServerInfo *pServer = Browser.Get(Match.m_Server);
			if(pServer && (m_Best.m_Server < 0 || (pServer->m_Latency >= 0 && (BestLatency < 0 || pServer->m_Latency < BestLatency))))
			{
				m_Best = Match;
				BestLatency = pServer->m_Latency;
			}
		}
		m_BrowserRevision = Revision;
		m_pBrowser = &Browser;
	}

	SOnlinePlayer OnlinePlayer() const
	{
		if(!m_pBrowser || m_Best.m_Server < 0 || m_pBrowser->FriendListRevision() != m_BrowserRevision || m_pBrowser->SortedRowsRevision() != m_SortedRevision)
			return {};
		const CServerInfo *pServer = m_pBrowser->Get(m_Best.m_Server);
		if(!pServer || m_Best.m_Client >= pServer->m_vClients.size())
			return {};
		return {pServer, &pServer->m_vClients[m_Best.m_Client]};
	}

	// 离线和忽略战队时按名字取首个关注项；在线时也可以要求战队精确匹配。
	// 只缓存下标，备注等无需切换修订号的字段在调用时读取。
	const CFriendInfo *SavedPlayer(const IFriends &Friends, const char *pRequiredClan)
	{
		if(m_ClanMode || m_Query.empty())
			return nullptr;
		const bool AnyClan = pRequiredClan == nullptr;
		const std::string_view Clan = AnyClan ? "" : pRequiredClan;
		const uint64_t Revision = Friends.Revision();
		if(m_pSavedFriends != &Friends || m_FriendsRevision != Revision || m_AnyClan != AnyClan || m_SavedClan != Clan)
		{
			m_SavedClan = Clan;
			m_AnyClan = AnyClan;
			m_SavedIndex = -1;
			const int Count = Friends.NumFriends();
			for(int Index = 0; Index < Count; ++Index)
			{
				const auto *pFriend = Friends.GetFriend(Index);
				if(m_Query == pFriend->m_aName && (AnyClan || Clan == pFriend->m_aClan))
				{
					m_SavedIndex = Index;
					break;
				}
			}
			m_pSavedFriends = &Friends;
			m_FriendsRevision = Revision;
		}
		return m_SavedIndex < 0 ? nullptr : Friends.GetFriend(m_SavedIndex);
	}

	const SClanPreview &ClanPreview() const { return m_ClanPreview; }

private:
	struct SMatch
	{
		int m_Server = -1;
		size_t m_Client = 0;
	};
	const IServerBrowser *m_pBrowser = nullptr;
	uint64_t m_BrowserRevision = 0;
	uint64_t m_SortedRevision = 0;
	std::string m_Query;
	bool m_ClanMode = false;
	std::vector<SMatch> m_vMatches;
	SMatch m_Best;
	SClanPreview m_ClanPreview;
	const IFriends *m_pSavedFriends = nullptr;
	uint64_t m_FriendsRevision = 0;
	bool m_AnyClan = false;
	std::string m_SavedClan;
	int m_SavedIndex = -1;
};

#endif
