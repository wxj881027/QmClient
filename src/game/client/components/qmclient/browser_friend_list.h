#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_FRIEND_LIST_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_FRIEND_LIST_H

#include "browser_friend_ui_id.h"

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
			if(!pServer || pServer->m_FriendState != IFriends::FRIEND_PLAYER)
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

// 战队列表的逐项高度取决于展开进度。稳定后只在滚动时重算绝对坐标，
// 不从头重放所有战队的动画，也不借用可能在好友变动时失效的控件状态。
class CQmBrowserClanLayout
{
public:
	struct SBody
	{
		float m_Height;
		bool m_Settled;
	};
	struct SRow
	{
		float m_Top;
		float m_BodyHeight;
		float m_Bottom;
	};

	void Invalidate() { m_Settled = false; }

	template<typename F>
	float Measure(size_t Count, float Top, float Spacing, float Header, F &&Body)
	{
		const bool Refresh = !m_Settled || Count != m_vRows.size();
		if(!Refresh && Top == m_Top && Spacing == m_Spacing && Header == m_Header)
			return m_Height;
		m_Settled = false;
		m_vRows.resize(Count);
		float Y = Top;
		float Height = 0.0f;
		bool Settled = true;
		for(size_t i = 0; i < Count; ++i)
		{
			auto &Row = m_vRows[i];
			if(Refresh)
			{
				const SBody Result = Body(i);
				Row.m_BodyHeight = Result.m_Height;
				Settled &= Result.m_Settled;
			}
			// 与 HSplitTop 逐步推进的浮点顺序一致，内容总高度则沿用原先的分组累加。
			Row.m_Top = Y;
			Y += Spacing;
			Y += Header;
			Y += Row.m_BodyHeight;
			Row.m_Bottom = Y;
			Height += Spacing + Header + Row.m_BodyHeight;
		}
		m_Top = Top;
		m_Header = Header;
		m_Spacing = Spacing;
		m_Settled = Settled;
		m_Height = Height;
		return Height;
	}

	const SRow &Row(size_t Index) const { return m_vRows[Index]; }

	std::pair<size_t, size_t> Range(float Top, float Bottom, bool Locate) const
	{
		if(Locate)
			return {0, m_vRows.size()};
		const auto First = std::lower_bound(m_vRows.begin(), m_vRows.end(), Top, [](const SRow &Row, float Y) { return Row.m_Bottom < Y; });
		const auto End = std::upper_bound(First, m_vRows.end(), Bottom, [](float Y, const SRow &Row) { return Y < Row.m_Top; });
		return {static_cast<size_t>(First - m_vRows.begin()), static_cast<size_t>(End - m_vRows.begin())};
	}

private:
	std::vector<SRow> m_vRows;
	float m_Top = 0.0f;
	float m_Height = 0.0f;
	float m_Header = 0.0f;
	float m_Spacing = 0.0f;
	bool m_Settled = false;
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
		size_t m_ClientIndex = 0;
		int m_FollowIndex;
		int m_FriendState;
		bool m_IsPinned;
		uintptr_t m_UiIdBase;

		// 个人行和战队行共用同一份服务器快照，皮肤及 0.7 部件只保存一次。
		const CServerInfo::CClient &Client() const
		{
			static const CServerInfo::CClient s_Offline{};
			return m_pServerInfo ? m_pServerInfo->m_vClients[m_ClientIndex] : s_Offline;
		}

		void SetIdentity(const char *pName, const char *pClan, const char *pCategory)
		{
			str_copy(m_aName, pName);
			str_copy(m_aClan, pClan);
			str_copy(m_aCategory, pCategory && pCategory[0] ? pCategory : IFriends::DEFAULT_CATEGORY);
			m_UiIdBase = QmBrowserFriendUiIdBase(str_quickhash(m_aName), str_quickhash(m_aClan),
				m_pServerInfo ? str_quickhash(m_pServerInfo->m_aAddress) : 0, m_FriendState);
		}

	public:
		CItem(const CFriendInfo &Friend, int FollowIndex) :
			m_FollowIndex(FollowIndex), m_FriendState(IFriends::FRIEND_PLAYER), m_IsPinned(Friend.m_Pinned)
		{
			SetIdentity(Friend.m_aName, Friend.m_aClan, Friend.m_aCategory);
		}

		CItem(size_t ClientIndex, std::shared_ptr<const CServerInfo> pServerInfo, size_t SnapshotIndex, const char *pCategory, int FriendState, int FollowIndex, bool Pinned) :
			m_pServerInfo(std::move(pServerInfo)), m_SnapshotIndex(SnapshotIndex), m_ClientIndex(ClientIndex),
			m_FollowIndex(FollowIndex), m_FriendState(FriendState), m_IsPinned(FriendState == IFriends::FRIEND_PLAYER && Pinned)
		{
			SetIdentity(Client().m_aName, Client().m_aClan, pCategory);
		}

		const char *Name() const { return m_aName; }
		const char *Clan() const { return m_aClan; }
		const char *Category() const { return m_aCategory; }
		uintptr_t UiIdBase() const { return m_UiIdBase; }
		bool IsPinned() const { return m_IsPinned; }
		const CServerInfo *ServerInfo() const { return m_pServerInfo.get(); }
		int FriendState() const { return m_FriendState; }
		bool IsIndividuallyFollowed() const { return m_FollowIndex >= 0; }
		bool IsPlayer() const { return Client().m_Player; }
		bool IsAfk() const { return Client().m_Afk; }
		const char *Skin() const { return Client().m_aSkin; }
		bool CustomSkinColors() const { return Client().m_CustomSkinColors; }
		int CustomSkinColorBody() const { return Client().m_CustomSkinColorBody; }
		int CustomSkinColorFeet() const { return Client().m_CustomSkinColorFeet; }
		const char *Skin7(int Part) const { return Client().m_aaSkin7[Part]; }
		bool UseCustomSkinColor7(int Part) const { return Client().m_aUseCustomSkinColor7[Part]; }
		int CustomSkinColor7(int Part) const { return Client().m_aCustomSkinColor7[Part]; }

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
	CQmBrowserClanLayout m_ClanLayout;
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
			if(!vpNext[Index] || vpNext[Index]->m_vClients.size() != Old.m_pServer->m_vClients.size())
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
	CQmBrowserClanLayout &ClanLayout() { return m_ClanLayout; }
	int ClanMembers() const { return m_ClanMembers; }
	int PlayerItems() const { return m_PlayerItems; }
	const std::vector<SFollowedClanGroup> &FollowedClans() const { return m_vFollowedClans; }

	// 备注修改不会提升好友版本。只复用下标，当前帧若已增删好友则回到实时查找。
	const char *Note(const IFriends &Friends, const CItem &Item, bool IgnoreClan) const
	{
		if(!Item.IsIndividuallyFollowed())
			return "";
		if(m_pFriends == &Friends && m_FriendsRevision == Friends.Revision() && IgnoreClan == m_IgnoreClan && Item.m_FollowIndex < Friends.NumFriends())
		{
			const auto *pFriend = Friends.GetFriend(Item.m_FollowIndex);
			if(pFriend && str_comp(pFriend->m_aName, Item.Name()) == 0 && (IgnoreClan || str_comp(pFriend->m_aClan, Item.Clan()) == 0))
				return pFriend->m_aNote;
		}
		return Friends.GetFriendNote(Item.Name(), Item.Clan());
	}

	template<typename TCopyServer>
	bool Update(const IFriends &Friends, IServerBrowser &Browser, bool IgnoreClan, TCopyServer &&CopyServer) noexcept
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
				int m_Index;
				bool m_Pinned;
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
					Players.try_emplace(PlayerKey(pFriendInfo->m_aName, pFriendInfo->m_aClan), SPlayerFollow{FriendIndex, pFriendInfo->m_Pinned, CategoryIndex});
				}
				else if(pFriendInfo->m_aClan[0] != '\0' && ClanIndices.try_emplace(pFriendInfo->m_aClan, vFollowedClans.size()).second)
					vFollowedClans.push_back({pFriendInfo->m_aClan, {}});
			}
			const int NumServers = Players.empty() && ClanIndices.empty() ? 0 : Browser.NumServers();
			for(int ServerIndex = 0; ServerIndex < NumServers; ++ServerIndex)
			{
				const CServerInfo *pServer = Browser.Get(ServerIndex);
				if(!pServer || pServer->m_vClients.empty())
					continue;
				// 全局好友面板也包含被筛掉的服务器。只借用属于本条目且与好友名单同步的匹配结果。
				// 同地址覆盖、尚未筛选或本帧刚修改关注时，仍按实时名单完整匹配。
				const auto *pEntry = pServer->m_NumAddresses > 0 ? Browser.Find(pServer->m_aAddresses[0]) : nullptr;
				const bool Current = pEntry && &pEntry->m_Info == pServer && pEntry->m_FriendStateValid &&
					pEntry->m_FriendStateRevision == FriendsRevision && pEntry->m_FriendStateIgnoreClan == IgnoreClan;
				if(Current && pServer->m_FriendState == IFriends::FRIEND_NO)
					continue;
				std::shared_ptr<const CServerInfo> pSnapshot;
				for(size_t ClientIndex = 0; ClientIndex < pServer->m_vClients.size(); ++ClientIndex)
				{
					const auto &Client = pServer->m_vClients[ClientIndex];
					if(Current && Client.m_FriendState == IFriends::FRIEND_NO)
						continue;
					// 服务器只保存最高的关注状态，单独关注的玩家仍可能同时属于已关注战队。
					const auto Clan = ClanIndices.empty() ? ClanIndices.end() : ClanIndices.find(Client.m_aClan);
					const auto Player = Current && Client.m_FriendState == IFriends::FRIEND_CLAN ? Players.end() : Players.find(PlayerKey(Client.m_aName, Client.m_aClan));
					const int FollowIndex = Player != Players.end() ? Player->second.m_Index : -1;
					if(Clan == ClanIndices.end() && FollowIndex < 0)
						continue;
					if(!pSnapshot)
					{
						// 同服条目共用自有只读快照，不为每个玩家重复复制整份名单。
						pSnapshot = CopyServer(*pServer);
						if(!pSnapshot || pSnapshot->m_vClients.size() != pServer->m_vClients.size())
							return false;
						vSnapshots.push_back({ServerIndex, pSnapshot});
					}
					const size_t SnapshotIndex = vSnapshots.size() - 1;
					if(Clan != ClanIndices.end())
					{
						vFollowedClans[Clan->second].m_vMembers.emplace_back(ClientIndex, pSnapshot, SnapshotIndex, IFriends::CLAN_MEMBERS_CATEGORY, IFriends::FRIEND_CLAN, FollowIndex, false);
						++NumClanMembers;
					}
					if(FollowIndex >= 0)
					{
						Player->second.m_Online = true;
						const int CategoryIndex = Player->second.m_CategoryIndex;
						vvFriends[CategoryIndex].emplace_back(ClientIndex, pSnapshot, SnapshotIndex, Friends.GetCategory(CategoryIndex), IFriends::FRIEND_PLAYER, FollowIndex, Player->second.m_Pinned);
						++vOnlineCounts[CategoryIndex];
						++NumPlayerItems;
					}
				}
			}
			for(int FriendIndex = 0; FriendIndex < Friends.NumFriends(); ++FriendIndex)
			{
				const CFriendInfo *pFriendInfo = Friends.GetFriend(FriendIndex);
				if(!pFriendInfo->m_aName[0])
					continue;
				const auto &Follow = Players.find(PlayerKey(pFriendInfo->m_aName, pFriendInfo->m_aClan))->second;
				if(!Follow.m_Online)
				{
					vvFriends[OfflineCategoryIndex].emplace_back(*pFriendInfo, Follow.m_Index);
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
			m_ClanLayout.Invalidate();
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

	bool Update(const IFriends &Friends, IServerBrowser &Browser, bool IgnoreClan) noexcept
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
