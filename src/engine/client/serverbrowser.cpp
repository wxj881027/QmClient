/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "serverbrowser.h"

#include "server_info_update.h"
#include "serverbrowser_addresses.h"
#include "serverbrowser_entry.h"
#include "serverbrowser_http.h"
#include "serverbrowser_ping_cache.h"

#include <base/hash_ctxt.h>
#include <base/log.h>
#include <base/system.h>

#include <engine/console.h>
#include <engine/engine.h>
#include <engine/favorites.h>
#include <engine/friends.h>
#include <engine/http.h>
#include <engine/http_response_validation.h>
#include <engine/shared/config.h>
#include <engine/shared/jobs.h>
#include <engine/shared/json.h>
#include <engine/shared/masterserver.h>
#include <engine/shared/network.h>
#include <engine/shared/packer.h>
#include <engine/shared/protocol.h>
#include <engine/shared/serverinfo.h>
#include <engine/storage.h>

#include <algorithm>
#include <array>
#include <map>
#include <new>
#include <set>
#include <span>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace
{

	class CSortWrap
	{
		typedef bool (CServerBrowser::*SortFunc)(int, int) const;
		SortFunc m_pfnSort;
		CServerBrowser *m_pThis;
		bool m_Descending;

	public:
		CSortWrap(CServerBrowser *pServer, SortFunc Func, bool Descending) :
			m_pfnSort(Func), m_pThis(pServer), m_Descending(Descending) {}
		bool operator()(int a, int b) { return m_Descending ? (m_pThis->*m_pfnSort)(b, a) : (m_pThis->*m_pfnSort)(a, b); }
	};

	template<typename T>
	bool SameExclusions(const std::vector<T> &vPrevious, const std::set<T> *pCurrent)
	{
		return pCurrent ? std::equal(vPrevious.begin(), vPrevious.end(), pCurrent->begin(), pCurrent->end()) : vPrevious.empty();
	}

	// 大列表的单列整数键直接按值分桶。小列表和超出常规范围的值仍按原比较器排序。
	template<int Maximum>
	bool TrySortNumeric(const std::vector<IServerBrowser::CServerEntry *> &vpServers, std::vector<int> &vIndices,
		std::vector<int> &vScratch, int CServerInfo::*pField, bool LargerFirst)
	{
		if(vIndices.size() < static_cast<size_t>(Maximum) + 1)
			return false;
		std::array<int, Maximum + 1> aOffsets{};
		int Previous = 0;
		bool Sorted = true;
		for(const int Index : vIndices)
		{
			const int Value = vpServers[Index]->m_Info.*pField;
			if(Value < 0 || Value > Maximum)
				return false;
			const int Bucket = LargerFirst ? Maximum - Value : Value;
			++aOffsets[Bucket];
			Sorted = Sorted && Previous <= Bucket;
			Previous = Bucket;
		}
		if(Sorted)
			return true;
		try
		{
			vScratch.resize(vIndices.size());
		}
		catch(const std::bad_alloc &)
		{
			return false;
		}
		int Offset = 0;
		for(int &Count : aOffsets)
		{
			const int Size = Count;
			Count = Offset;
			Offset += Size;
		}
		// 仅翻转桶的次序，同值服务器在升降序下均保留原始发布顺序。
		for(const int Index : vIndices)
		{
			const int Value = vpServers[Index]->m_Info.*pField;
			const int Bucket = LargerFirst ? Maximum - Value : Value;
			vScratch[aOffsets[Bucket]++] = Index;
		}
		std::copy(vScratch.begin(), vScratch.end(), vIndices.begin());
		return true;
	}

	NETADDR CommunityAddressKey(const NETADDR &Addr)
	{
		NETADDR AddressKey = Addr;
		AddressKey.type &= ~NETTYPE_TW7;
		return AddressKey;
	}

	std::vector<const CCommunity *> CollectFavorites(const CServerCommunityList &Communities, const CFavoriteCommunityFilterList &Favorites)
	{
		std::vector<const CCommunity *> vpResult;
		for(const auto &Id : Favorites.Entries())
		{
			if(const auto *pCommunity = Communities.Find(Id.Id()))
				vpResult.push_back(pCommunity);
		}
		return vpResult;
	}

	std::vector<const CCommunity *> CollectCurrentCommunities(const CServerCommunityList &Communities, int Type, const CFavoriteCommunityFilterList &Favorites, const CExcludedCommunityFilterList &Excluded)
	{
		std::vector<const CCommunity *> vpResult;
		if(Type == IServerBrowser::TYPE_INTERNET || Type == IServerBrowser::TYPE_FAVORITES)
		{
			for(const auto &Community : Communities.Entries())
			{
				if(!Excluded.Filtered(Community.Id()))
					vpResult.push_back(&Community);
			}
		}
		else if(Type >= IServerBrowser::TYPE_FAVORITE_COMMUNITY_1 && Type <= IServerBrowser::TYPE_FAVORITE_COMMUNITY_5)
		{
			const auto vpFavorites = CollectFavorites(Communities, Favorites);
			const size_t Index = Type - IServerBrowser::TYPE_FAVORITE_COMMUNITY_1;
			if(Index < vpFavorites.size())
				vpResult.push_back(vpFavorites[Index]);
		}
		return vpResult;
	}

	const CCommunityServer &FindCommunityServer(std::span<const NETADDR> Addresses, const std::unordered_map<NETADDR, CCommunityServer> &ServersByAddr)
	{
		for(const auto &Address : Addresses)
		{
			const auto Found = ServersByAddr.find(CommunityAddressKey(Address));
			if(Found != ServersByAddr.end())
				return Found->second;
		}
		static const CCommunityServer s_None(IServerBrowser::COMMUNITY_NONE, IServerBrowser::COMMUNITY_COUNTRY_NONE, IServerBrowser::COMMUNITY_TYPE_NONE);
		return s_None;
	}

	void SetCommunityInfo(CServerInfo &Info, const CCommunityServer &Server) noexcept
	{
		str_copy(Info.m_aCommunityId, Server.CommunityId());
		str_copy(Info.m_aCommunityCountry, Server.CountryName());
		str_copy(Info.m_aCommunityType, Server.TypeName());
	}

	CServerInfo::ERankState CommunityRank(const CServerCommunityList &Communities, const char *pId, const char *pMap)
	{
		const auto *pCommunity = Communities.Find(pId);
		return pCommunity == nullptr ? CServerInfo::RANK_UNAVAILABLE : pCommunity->HasRank(pMap);
	}

	struct SServerLatency
	{
		int m_Value;
		bool m_Estimated;

		void Publish(CServerInfo &Info) const noexcept
		{
			Info.m_Latency = m_Value;
			Info.m_LatencyIsEstimated = m_Estimated;
		}
	};

	SServerLatency ReadServerLatency(const IServerBrowserPingCache &Cache, const CServerInfo &Info, int OwnLocation)
	{
		const int Ping = Cache.GetPing(Info.m_aAddresses, Info.m_NumAddresses);
		// 没有缓存值（含已过期条目）或缓存值触到测量上限时，先按地区估算，列表显示时再补测。
		if(!CServerInfo::IsUsableLatency(Ping))
			return {CServerInfo::EstimateLatency(OwnLocation, Info.m_Location), true};
		return {Ping, false};
	}

	void SetFavoriteStatus(CServerInfo &Info, const IFavorites &Favorites)
	{
		const auto Status = Favorites.GetStatus(Info.m_aAddresses, Info.m_NumAddresses);
		Info.m_Favorite = Status.m_Favorite;
		Info.m_FavoriteAllowPing = Status.m_AllowPing;
	}

	bool PreserveUnloadedCustomFilters(bool HasCustomSource)
	{
		return g_Config.m_QmCustomCommunitiesUrl[0] != '\0' && !HasCustomSource;
	}

	unsigned HashCurrentCommunities(const CServerCommunityList &Communities, int Type, const CFavoriteCommunityFilterList &Favorites, const CExcludedCommunityFilterList &Excluded)
	{
		unsigned Hash = 5381;
		if(Type == IServerBrowser::TYPE_INTERNET || Type == IServerBrowser::TYPE_FAVORITES)
		{
			// 只在选择或顺序变化时遍历，避免为了计算哈希创建临时指针数组。
			for(const auto &Community : Communities.Entries())
			{
				if(!Excluded.Filtered(Community.Id()))
					Hash = (Hash << 5) + Hash + str_quickhash(Community.Id());
			}
		}
		else if(Type >= IServerBrowser::TYPE_FAVORITE_COMMUNITY_1 && Type <= IServerBrowser::TYPE_FAVORITE_COMMUNITY_5)
		{
			const size_t CommunityIndex = Type - IServerBrowser::TYPE_FAVORITE_COMMUNITY_1;
			size_t CurrentIndex = 0;
			for(const auto &CommunityId : Favorites.Entries())
			{
				const CCommunity *pCommunity = Communities.Find(CommunityId.Id());
				if(pCommunity == nullptr)
					continue;
				if(CurrentIndex == CommunityIndex)
				{
					Hash = (Hash << 5) + Hash + str_quickhash(pCommunity->Id());
					break;
				}
				++CurrentIndex;
			}
		}
		return Hash;
	}

} // namespace

void CServerCommunityList::Append(CCommunity &&Community)
{
	// 只在候选列表中追加。自定义源可能也叫 none，保留排在最前面的条目。
	m_ById.try_emplace(Community.Id(), m_vEntries.size());
	m_vEntries.push_back(std::move(Community));
}

void CServerCommunityList::Swap(CServerCommunityList &Other) noexcept
{
	m_vEntries.swap(Other.m_vEntries);
	m_ById.swap(Other.m_ById);
}

void CServerCommunityList::Remap(const std::vector<size_t> &vDestination) noexcept
{
	for(auto &[Id, Index] : m_ById)
		Index = vDestination[Index];
	if(m_ById.size() == m_vEntries.size())
		return;
	// 重名时按新列表的首项决定归属。
	for(size_t Index = 0; Index < m_vEntries.size(); ++Index)
	{
		auto &First = m_ById.find(m_vEntries[Index].Id())->second;
		First = std::min(First, vDestination[Index]);
	}
}

const CCommunity *CServerCommunityList::Find(const char *pId) const
{
	if(!pId)
		return nullptr;
	const auto It = m_ById.find(pId);
	return It == m_ById.end() ? nullptr : &m_vEntries[It->second];
}

CCommunity *CServerCommunityList::Find(const char *pId)
{
	if(!pId)
		return nullptr;
	const auto It = m_ById.find(pId);
	return It == m_ById.end() ? nullptr : &m_vEntries[It->second];
}

// 只备份筛选与排序会改写的字段；容量跨次复用，不复制服务器文本和客户端数组。
struct CServerBrowser::CSortBackup
{
	struct CEntry
	{
		CServerEntry *m_pEntry;
		TRISTATE m_Favorite;
		TRISTATE m_FavoriteAllowPing;
		int m_NumFilteredPlayers;
		int m_QuickSearchHit;
		int m_FriendState;
		int m_FriendNum;
		uint64_t m_FriendRevision;
		bool m_FriendStateValid;
		bool m_FriendStateIgnoreClan;
		bool m_RestoreClientFriends;
	};
	std::vector<CEntry> m_vEntries;
	std::vector<int> m_vClientFriends;
	std::vector<int> m_vCommunityPlayers;

	void Clear() noexcept
	{
		// 事务结束后不保留借用条目，HTTP 重建和 CleanUp 可以正常释放旧列表。
		m_vEntries.clear();
		m_vClientFriends.clear();
		m_vCommunityPlayers.clear();
	}
};

CServerBrowser::CServerBrowser(std::function<int64_t()> UpdateClock) :
	m_UpdateClock(std::move(UpdateClock)),
	m_CommunityCache(this),
	m_CountriesFilter(&m_CommunityCache, &m_CommunityCache.m_Revision),
	m_TypesFilter(&m_CommunityCache)
{
	m_NeedResort = false;
	m_Sorthash = 0;

	m_ServerlistType = 0;
	m_BroadcastTime = 0;
	secure_random_fill(m_aTokenSeed, sizeof(m_aTokenSeed));

	CleanUp();
}

CServerBrowser::~CServerBrowser()
{
	CancelCustomInfoUpdate();
	m_pCustomInfoDownload.reset();
	m_pInfoDownload.reset();

	delete m_pHttp;
	m_pHttp = nullptr;
	delete m_pPingCache;
	m_pPingCache = nullptr;
}

void CServerBrowser::Shutdown()
{
	CancelCustomInfoUpdate();
	m_pCustomInfoDownload.reset();
	m_pInfoDownload.reset();
	if(m_pHttp != nullptr)
	{
		m_pHttp->Shutdown();
	}
}

void CServerBrowser::SetBaseInfo(class CNetClient *pClient, const char *pNetVersion)
{
	m_pNetClient = pClient;
	str_copy(m_aNetVersion, pNetVersion);
	m_pConsole = Kernel()->RequestInterface<IConsole>();
	m_pConfigManager = Kernel()->RequestInterface<IConfigManager>();
	m_pEngine = Kernel()->RequestInterface<IEngine>();
	m_pFavorites = Kernel()->RequestInterface<IFavorites>();
	m_FavoritesRevision = 0;
	m_pFriends = Kernel()->RequestInterface<IFriends>();
	m_pStorage = Kernel()->RequestInterface<IStorage>();
	m_pHttpClient = Kernel()->RequestInterface<IHttp>();
	m_pPingCache = CreateServerBrowserPingCache(m_pConsole, m_pStorage);

	RegisterCommands();
}

void CServerBrowser::OnInit()
{
	m_pHttp = CreateServerBrowserHttp(m_pEngine, m_pStorage, m_pHttpClient, g_Config.m_BrCachedBestServerinfoUrl);
}

void CServerBrowser::RegisterCommands()
{
	m_pConfigManager->RegisterCallback(CServerBrowser::ConfigSaveCallback, this);
	m_pConsole->Register("add_favorite_community", "s[community_id]", CFGFLAG_CLIENT, Con_AddFavoriteCommunity, this, "Add a community as a favorite");
	m_pConsole->Register("remove_favorite_community", "s[community_id]", CFGFLAG_CLIENT, Con_RemoveFavoriteCommunity, this, "Remove a community from the favorites");
	m_pConsole->Register("add_excluded_community", "s[community_id]", CFGFLAG_CLIENT, Con_AddExcludedCommunity, this, "Add a community to the exclusion filter");
	m_pConsole->Register("remove_excluded_community", "s[community_id]", CFGFLAG_CLIENT, Con_RemoveExcludedCommunity, this, "Remove a community from the exclusion filter");
	m_pConsole->Register("add_excluded_country", "s[community_id] s[country_code]", CFGFLAG_CLIENT, Con_AddExcludedCountry, this, "Add a country to the exclusion filter for a specific community (ISO 3166-1 numeric)");
	m_pConsole->Register("remove_excluded_country", "s[community_id] s[country_code]", CFGFLAG_CLIENT, Con_RemoveExcludedCountry, this, "Remove a country from the exclusion filter for a specific community (ISO 3166-1 numeric)");
	m_pConsole->Register("add_allowed_country", "s[community_id] s[country_code]", CFGFLAG_CLIENT, Con_AddAllowedCountry, this, "Add a country to the allowed filter list for a specific community (kept visible while its country filter is active)");
	m_pConsole->Register("remove_allowed_country", "s[community_id] s[country_code]", CFGFLAG_CLIENT, Con_RemoveAllowedCountry, this, "Remove a country from the allowed filter list for a specific community");
	m_pConsole->Register("add_excluded_type", "s[community_id] s[type]", CFGFLAG_CLIENT, Con_AddExcludedType, this, "Add a type to the exclusion filter for a specific community");
	m_pConsole->Register("remove_excluded_type", "s[community_id] s[type]", CFGFLAG_CLIENT, Con_RemoveExcludedType, this, "Remove a type from the exclusion filter for a specific community");
	m_pConsole->Register("leak_ip_address_to_all_servers", "", CFGFLAG_CLIENT, Con_LeakIpAddress, this, "Leaks your IP address to all servers by pinging each of them, also acquiring the latency in the process");
#if defined(CONF_QMCLIENT_TEST_STORAGE)
	// 隔离进程测试查询实际消费者；普通发布客户端不注册测试命令。
	m_pConsole->Register("qm_serverlist_status", "i[token]", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *pUserData) {
		auto *pThis = static_cast<CServerBrowser *>(pUserData);
		const auto *pFirst = pThis->Get(0);
		log_info("test/serverlist", "token=%d count=%d revision=%llu stale=%d error=%d name=%s", pResult->GetInteger(0), pThis->NumServers(), (unsigned long long)pThis->m_HttpRevision, pThis->m_pHttp->IsStale(), pThis->m_pHttp->IsError(), pFirst ? pFirst->m_aName : ""); }, this, "Query isolated serverlist consumer state");
	m_pConsole->Register("qm_serverlist_refresh", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pUserData) { static_cast<CServerBrowser *>(pUserData)->Refresh(TYPE_INTERNET, true); }, this, "Refresh isolated serverlist consumer");
#endif
}

void CServerBrowser::ConfigSaveCallback(IConfigManager *pConfigManager, void *pUserData)
{
	CServerBrowser *pThis = static_cast<CServerBrowser *>(pUserData);
	pThis->FavoriteCommunitiesFilter().Save(pConfigManager);
	pThis->CommunitiesFilter().Save(pConfigManager);
	pThis->CountriesFilter().Save(pConfigManager);
	pThis->TypesFilter().Save(pConfigManager);
}

void CServerBrowser::Con_AddFavoriteCommunity(IConsole::IResult *pResult, void *pUserData)
{
	CServerBrowser *pThis = static_cast<CServerBrowser *>(pUserData);
	const char *pCommunityId = pResult->GetString(0);
	if(!pThis->ValidateCommunityId(pCommunityId))
		return;
	pThis->FavoriteCommunitiesFilter().Add(pCommunityId);
}

void CServerBrowser::Con_RemoveFavoriteCommunity(IConsole::IResult *pResult, void *pUserData)
{
	CServerBrowser *pThis = static_cast<CServerBrowser *>(pUserData);
	const char *pCommunityId = pResult->GetString(0);
	if(!pThis->ValidateCommunityId(pCommunityId))
		return;
	pThis->FavoriteCommunitiesFilter().Remove(pCommunityId);
}

void CServerBrowser::Con_AddExcludedCommunity(IConsole::IResult *pResult, void *pUserData)
{
	CServerBrowser *pThis = static_cast<CServerBrowser *>(pUserData);
	const char *pCommunityId = pResult->GetString(0);
	if(!pThis->ValidateCommunityId(pCommunityId))
		return;
	pThis->CommunitiesFilter().Add(pCommunityId);
}

void CServerBrowser::Con_RemoveExcludedCommunity(IConsole::IResult *pResult, void *pUserData)
{
	CServerBrowser *pThis = static_cast<CServerBrowser *>(pUserData);
	const char *pCommunityId = pResult->GetString(0);
	if(!pThis->ValidateCommunityId(pCommunityId))
		return;
	pThis->CommunitiesFilter().Remove(pCommunityId);
}

void CServerBrowser::Con_AddExcludedCountry(IConsole::IResult *pResult, void *pUserData)
{
	CServerBrowser *pThis = static_cast<CServerBrowser *>(pUserData);
	const char *pCommunityId = pResult->GetString(0);
	const char *pCountryName = pResult->GetString(1);
	if(!pThis->ValidateCommunityId(pCommunityId) || !pThis->ValidateCountryName(pCountryName))
		return;
	pThis->CountriesFilter().Add(pCommunityId, pCountryName);
}

void CServerBrowser::Con_RemoveExcludedCountry(IConsole::IResult *pResult, void *pUserData)
{
	CServerBrowser *pThis = static_cast<CServerBrowser *>(pUserData);
	const char *pCommunityId = pResult->GetString(0);
	const char *pCountryName = pResult->GetString(1);
	if(!pThis->ValidateCommunityId(pCommunityId) || !pThis->ValidateCountryName(pCountryName))
		return;
	pThis->CountriesFilter().Remove(pCommunityId, pCountryName);
}

void CServerBrowser::Con_AddAllowedCountry(IConsole::IResult *pResult, void *pUserData)
{
	CServerBrowser *pThis = static_cast<CServerBrowser *>(pUserData);
	const char *pCommunityId = pResult->GetString(0);
	const char *pCountryName = pResult->GetString(1);
	if(!pThis->ValidateCommunityId(pCommunityId) || !pThis->ValidateCountryName(pCountryName))
		return;
	pThis->CountriesFilter().AddAllowed(pCommunityId, pCountryName);
}

void CServerBrowser::Con_RemoveAllowedCountry(IConsole::IResult *pResult, void *pUserData)
{
	CServerBrowser *pThis = static_cast<CServerBrowser *>(pUserData);
	const char *pCommunityId = pResult->GetString(0);
	const char *pCountryName = pResult->GetString(1);
	if(!pThis->ValidateCommunityId(pCommunityId) || !pThis->ValidateCountryName(pCountryName))
		return;
	pThis->CountriesFilter().RemoveAllowed(pCommunityId, pCountryName);
}

void CServerBrowser::Con_AddExcludedType(IConsole::IResult *pResult, void *pUserData)
{
	CServerBrowser *pThis = static_cast<CServerBrowser *>(pUserData);
	const char *pCommunityId = pResult->GetString(0);
	const char *pTypeName = pResult->GetString(1);
	if(!pThis->ValidateCommunityId(pCommunityId) || !pThis->ValidateTypeName(pTypeName))
		return;
	pThis->TypesFilter().Add(pCommunityId, pTypeName);
}

void CServerBrowser::Con_RemoveExcludedType(IConsole::IResult *pResult, void *pUserData)
{
	CServerBrowser *pThis = static_cast<CServerBrowser *>(pUserData);
	const char *pCommunityId = pResult->GetString(0);
	const char *pTypeName = pResult->GetString(1);
	if(!pThis->ValidateCommunityId(pCommunityId) || !pThis->ValidateTypeName(pTypeName))
		return;
	pThis->TypesFilter().Remove(pCommunityId, pTypeName);
}

void CServerBrowser::Con_LeakIpAddress(IConsole::IResult *pResult, void *pUserData)
{
	CServerBrowser *pThis = static_cast<CServerBrowser *>(pUserData);

	// We only consider the first address of every server.

	std::vector<int> vSortedServers;
	// Sort servers by IP address, ignoring port.
	class CAddrComparer
	{
	public:
		CServerBrowser *m_pThis;
		bool operator()(int i, int j) const
		{
			NETADDR Addr1 = m_pThis->m_vpServerlist[i]->m_Info.m_aAddresses[0];
			NETADDR Addr2 = m_pThis->m_vpServerlist[j]->m_Info.m_aAddresses[0];
			Addr1.port = 0;
			Addr2.port = 0;
			return net_addr_comp(&Addr1, &Addr2) < 0;
		}
	};
	vSortedServers.reserve(pThis->m_vpServerlist.size());
	for(int i = 0; i < (int)pThis->m_vpServerlist.size(); i++)
	{
		vSortedServers.push_back(i);
	}
	std::sort(vSortedServers.begin(), vSortedServers.end(), CAddrComparer{pThis});

	// Group the servers into those with same IP address (but differing
	// port).
	NETADDR Addr;
	int Start = -1;
	for(int i = 0; i <= (int)vSortedServers.size(); i++)
	{
		NETADDR NextAddr;
		if(i < (int)vSortedServers.size())
		{
			NextAddr = pThis->m_vpServerlist[vSortedServers[i]]->m_Info.m_aAddresses[0];
			NextAddr.port = 0;
		}
		bool New = Start == -1 || i == (int)vSortedServers.size() || net_addr_comp(&Addr, &NextAddr) != 0;
		if(Start != -1 && New)
		{
			int Chosen = Start + secure_rand_below(i - Start);
			CServerEntry *pChosen = pThis->m_vpServerlist[vSortedServers[Chosen]];
			if(pThis->QueueRequest(pChosen))
			{
				pChosen->m_RequestIgnoreInfo = true;
				char aAddr[NETADDR_MAXSTRSIZE];
				net_addr_str(&pChosen->m_Info.m_aAddresses[0], aAddr, sizeof(aAddr), true);
				dbg_msg("serverbrowser", "queuing ping request for %s", aAddr);
			}
		}
		if(i < (int)vSortedServers.size() && New)
		{
			Start = i;
			Addr = NextAddr;
		}
	}
}

static bool ValidIdentifier(const char *pId, size_t MaxLength)
{
	if(pId[0] == '\0' || (size_t)str_length(pId) >= MaxLength)
	{
		return false;
	}

	for(int i = 0; pId[i] != '\0'; ++i)
	{
		if(pId[i] == '"' || pId[i] == '/' || pId[i] == '\\')
		{
			return false;
		}
	}
	return true;
}

static bool ValidateIdentifier(const char *pId, size_t MaxLength, const char *pContext, IConsole *pConsole)
{
	if(!ValidIdentifier(pId, MaxLength))
	{
		char aError[32 + IConsole::CMDLINE_LENGTH];
		str_format(aError, sizeof(aError), "%s '%s' is not valid", pContext, pId);
		pConsole->Print(IConsole::OUTPUT_LEVEL_STANDARD, "serverbrowser", aError);
		return false;
	}
	return true;
}

bool CServerBrowser::ValidateCommunityId(const char *pCommunityId) const
{
	return ValidateIdentifier(pCommunityId, CServerInfo::MAX_COMMUNITY_ID_LENGTH, "Community ID", m_pConsole);
}

bool CServerBrowser::ValidateCountryName(const char *pCountryName) const
{
	return ValidateIdentifier(pCountryName, CServerInfo::MAX_COMMUNITY_COUNTRY_LENGTH, "Country name", m_pConsole);
}

bool CServerBrowser::ValidateTypeName(const char *pTypeName) const
{
	return ValidateIdentifier(pTypeName, CServerInfo::MAX_COMMUNITY_TYPE_LENGTH, "Type name", m_pConsole);
}

int CServerBrowser::Players(const CServerInfo &Item) const
{
	return g_Config.m_BrFilterSpectators ? Item.m_NumPlayers : Item.m_NumClients;
}

int CServerBrowser::Max(const CServerInfo &Item) const
{
	return g_Config.m_BrFilterSpectators ? Item.m_MaxPlayers : Item.m_MaxClients;
}

const CServerInfo *CServerBrowser::SortedGet(int Index) const
{
	if(Index < 0 || Index >= (int)m_vSortedServerlist.size())
		return nullptr;
	return &m_vpServerlist[m_vSortedServerlist[Index]]->m_Info;
}

const CServerInfo *CServerBrowser::Get(int Index) const
{
	if(Index < 0 || Index >= (int)m_vpServerlist.size())
		return nullptr;
	return &m_vpServerlist[Index]->m_Info;
}

uint64_t CServerBrowser::HttpListRevision() const
{
	return m_pHttp != nullptr ? m_pHttp->Revision() : 0;
}

int CServerBrowser::NumHttpServers() const
{
	return m_pHttp != nullptr ? m_pHttp->NumServers() : 0;
}

const CServerInfo *CServerBrowser::HttpGet(int Index) const
{
	if(Index < 0 || m_pHttp == nullptr || Index >= m_pHttp->NumServers())
		return nullptr;
	return &m_pHttp->Server(Index);
}

int CServerBrowser::GenerateToken(const NETADDR &Addr) const
{
	SHA256_CTX Sha256;
	sha256_init(&Sha256);
	sha256_update(&Sha256, m_aTokenSeed, sizeof(m_aTokenSeed));
	sha256_update(&Sha256, (unsigned char *)&Addr, sizeof(Addr));
	SHA256_DIGEST Digest = sha256_finish(&Sha256);
	return (Digest.data[0] << 16) | (Digest.data[1] << 8) | Digest.data[2];
}

int CServerBrowser::GetBasicToken(int Token)
{
	return Token & 0xff;
}

int CServerBrowser::GetExtraToken(int Token)
{
	return Token >> 8;
}

bool CServerBrowser::SortCompareName(int Index1, int Index2) const
{
	CServerEntry *pIndex1 = m_vpServerlist[Index1];
	CServerEntry *pIndex2 = m_vpServerlist[Index2];
	//	make sure empty entries are listed last
	return (pIndex1->m_GotInfo && pIndex2->m_GotInfo) || (!pIndex1->m_GotInfo && !pIndex2->m_GotInfo) ? str_comp(pIndex1->m_Info.m_aName, pIndex2->m_Info.m_aName) < 0 :
													    pIndex1->m_GotInfo != 0;
}

bool CServerBrowser::SortCompareMap(int Index1, int Index2) const
{
	CServerEntry *pIndex1 = m_vpServerlist[Index1];
	CServerEntry *pIndex2 = m_vpServerlist[Index2];
	return str_comp(pIndex1->m_Info.m_aMap, pIndex2->m_Info.m_aMap) < 0;
}

bool CServerBrowser::SortComparePing(int Index1, int Index2) const
{
	CServerEntry *pIndex1 = m_vpServerlist[Index1];
	CServerEntry *pIndex2 = m_vpServerlist[Index2];
	return pIndex1->m_Info.m_Latency < pIndex2->m_Info.m_Latency;
}

bool CServerBrowser::SortCompareGametype(int Index1, int Index2) const
{
	CServerEntry *pIndex1 = m_vpServerlist[Index1];
	CServerEntry *pIndex2 = m_vpServerlist[Index2];
	return str_comp(pIndex1->m_Info.m_aGameType, pIndex2->m_Info.m_aGameType) < 0;
}

bool CServerBrowser::SortCompareNumPlayers(int Index1, int Index2) const
{
	CServerEntry *pIndex1 = m_vpServerlist[Index1];
	CServerEntry *pIndex2 = m_vpServerlist[Index2];
	return pIndex1->m_Info.m_NumFilteredPlayers > pIndex2->m_Info.m_NumFilteredPlayers;
}

bool CServerBrowser::SortCompareNumClients(int Index1, int Index2) const
{
	CServerEntry *pIndex1 = m_vpServerlist[Index1];
	CServerEntry *pIndex2 = m_vpServerlist[Index2];
	return pIndex1->m_Info.m_NumClients > pIndex2->m_Info.m_NumClients;
}

bool CServerBrowser::SortCompareNumFriends(int Index1, int Index2) const
{
	CServerEntry *pIndex1 = m_vpServerlist[Index1];
	CServerEntry *pIndex2 = m_vpServerlist[Index2];

	if(pIndex1->m_Info.m_FriendNum == pIndex2->m_Info.m_FriendNum)
		return pIndex1->m_Info.m_NumFilteredPlayers > pIndex2->m_Info.m_NumFilteredPlayers;
	else
		return pIndex1->m_Info.m_FriendNum > pIndex2->m_Info.m_FriendNum;
}

bool CServerBrowser::SortCompareNumPlayersAndPing(int Index1, int Index2) const
{
	CServerEntry *pIndex1 = m_vpServerlist[Index1];
	CServerEntry *pIndex2 = m_vpServerlist[Index2];

	if(pIndex1->m_Info.m_NumFilteredPlayers == pIndex2->m_Info.m_NumFilteredPlayers)
		return pIndex1->m_Info.m_Latency > pIndex2->m_Info.m_Latency;
	else if(pIndex1->m_Info.m_NumFilteredPlayers == 0 || pIndex2->m_Info.m_NumFilteredPlayers == 0 || pIndex1->m_Info.m_Latency / 100 == pIndex2->m_Info.m_Latency / 100)
		return pIndex1->m_Info.m_NumFilteredPlayers < pIndex2->m_Info.m_NumFilteredPlayers;
	else
		return pIndex1->m_Info.m_Latency > pIndex2->m_Info.m_Latency;
}

bool CServerBrowser::SortCompareFavoritesNumPlayersAndPing(int Index1, int Index2) const
{
	const CServerEntry *pIndex1 = m_vpServerlist[Index1];
	const CServerEntry *pIndex2 = m_vpServerlist[Index2];
	const bool IsFavorite1 = pIndex1->m_Info.m_Favorite != TRISTATE::NONE;
	const bool IsFavorite2 = pIndex2->m_Info.m_Favorite != TRISTATE::NONE;
	if(IsFavorite1 == IsFavorite2)
		return SortCompareNumPlayersAndPing(Index1, Index2);
	return IsFavorite1 && !IsFavorite2;
}

bool CServerBrowser::SortCompareQmClients(int Index1, int Index2) const
{
	return m_vpServerlist[Index1]->m_Info.m_QmClientCount > m_vpServerlist[Index2]->m_Info.m_QmClientCount;
}

bool CServerBrowser::SortCompareDifficulty(const SQmMapDifficultySortKey &Key1, const SQmMapDifficultySortKey &Key2, bool Descending)
{
	// 未收录/无难度始终排在最后，不随升/降序翻转。
	const bool Known1 = Key1.m_Stars >= 0;
	const bool Known2 = Key2.m_Stars >= 0;
	if(Known1 != Known2)
		return Known1;

	// 分数是全局主键；娱乐图的 0 分也参与正常排序。缺失分数的旧条目排在
	// 已知分数之后，再回退星级。
	const bool HasPoints1 = Key1.m_Points >= 0;
	const bool HasPoints2 = Key2.m_Points >= 0;
	if(HasPoints1 != HasPoints2)
		return HasPoints1;
	if(HasPoints1 && Key1.m_Points != Key2.m_Points)
		return Descending ? Key1.m_Points > Key2.m_Points : Key1.m_Points < Key2.m_Points;
	if(Key1.m_Stars != Key2.m_Stars)
		return Descending ? Key1.m_Stars > Key2.m_Stars : Key1.m_Stars < Key2.m_Stars;
	return false;
}

bool CServerBrowser::SetQmClientServerCounts(const std::unordered_map<std::string, int> &Counts)
{
	if(m_QmClientServerCounts.size() == Counts.size() && std::all_of(Counts.begin(), Counts.end(), [this](const auto &Item) {
		   const auto It = m_QmClientServerCounts.find(Item.first);
		   return It != m_QmClientServerCounts.end() && It->second == Item.second;
	   }))
		return true;
	try
	{
		// 索引拥有输入字节。准备成功后只做无分配的地址查找和整数赋值。
		decltype(m_QmClientServerCounts) Candidate(Counts.begin(), Counts.end(), Counts.size());
		m_QmClientServerCounts.swap(Candidate);
		bool Changed = false;
		for(CServerEntry *pEntry : m_vpServerlist)
		{
			auto &Info = pEntry->m_Info;
			const int Count = QmClientCountForServer(Info);
			if(Info.m_QmClientCount == Count)
				continue;
			Info.m_QmClientCount = Count;
			Changed |= m_Filtered.KeyChanged(Info.m_ServerIndex);
		}
		if(Changed)
		{
			++m_QmClientCountsRevision;
			if(GetSortColumn() == IServerBrowser::SORT_QM_CLIENTS)
				m_NeedResort = true;
		}
		return true;
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
}

int CServerBrowser::QmClientCountForServer(const CServerInfo &Info) const
{
	if(m_QmClientServerCounts.empty() || Info.m_NumAddresses <= 0)
		return 0;
	const auto It = m_QmClientServerCounts.find(ServerBrowserFirstEndpoint(Info.m_aAddress));
	return It == m_QmClientServerCounts.end() ? 0 : It->second;
}

bool CServerBrowser::UsesNoneCommunitySort() const
{
	if(m_ServerlistType < TYPE_FAVORITE_COMMUNITY_1 || m_ServerlistType > TYPE_FAVORITE_COMMUNITY_5)
		return false;

	// 主循环、表头和排序共用同一个页签编号。收藏变动和社区发布都会推进修订，
	// 仅按人数移动社区对象不会改变按收藏顺序分配的页签。
	if(m_NoneTabRevision != m_FavoriteCommunitiesFilter.Revision())
	{
		m_NoneTab = NUM_TYPES;
		int Tab = TYPE_FAVORITE_COMMUNITY_1;
		for(const auto &Id : m_FavoriteCommunitiesFilter.Entries())
		{
			const CCommunity *pCommunity = Community(Id.Id());
			if(!pCommunity)
				continue;
			if(str_comp(pCommunity->Id(), COMMUNITY_NONE) == 0)
			{
				m_NoneTab = Tab;
				break;
			}
			++Tab;
		}
		m_NoneTabRevision = m_FavoriteCommunitiesFilter.Revision();
	}
	return m_ServerlistType == m_NoneTab;
}

int CServerBrowser::GetSortColumn() const
{
	return UsesNoneCommunitySort() ? m_NoneSortColumn : g_Config.m_BrSort;
}

int CServerBrowser::GetSortOrder() const
{
	return UsesNoneCommunitySort() ? m_NoneSortOrder : g_Config.m_BrSortOrder;
}

void CServerBrowser::SetSort(int Column, int Order)
{
	if(Column < IServerBrowser::SORT_NAME || Column > IServerBrowser::SORT_DIFFICULTY)
		return;
	Order = std::clamp(Order, 0, 2);
	if(UsesNoneCommunitySort())
	{
		m_NoneSortColumn = Column;
		m_NoneSortOrder = Order;
	}
	else
	{
		g_Config.m_BrSort = Column;
		g_Config.m_BrSortOrder = Order;
	}
	RequestResort();
}

bool CServerBrowser::CanReuseFilter() const
{
	// 仅在确实需要重排时检查文本和有效排除项。配置命令也可能直接改写输入。
	if(!m_Filtered.m_Valid || m_Filtered.m_Type != m_ServerlistType || m_Filtered.m_Options != FilterOptions() ||
		m_Filtered.m_Friends != m_pFriends->Revision() || m_Filtered.m_IgnoreClan != (g_Config.m_ClFriendsIgnoreClan != 0) ||
		m_Filtered.m_ExcludedCommunities != m_CommunitiesFilter.Revision() ||
		m_Filtered.m_Country != g_Config.m_BrFilterCountryIndex || m_Filtered.m_Address != g_Config.m_BrFilterServerAddress ||
		m_Filtered.m_Gametype != g_Config.m_BrFilterGametype || !m_FilterCache.SameQuery(g_Config.m_BrFilterString, g_Config.m_BrExcludeString))
		return false;

	return m_Communities.m_vEntries.empty() || m_ServerlistType == TYPE_LAN ||
	       (SameExclusions(m_Filtered.m_vCountries, m_CountriesFilter.ActiveExclusions()) &&
		       SameExclusions(m_Filtered.m_vTypes, m_TypesFilter.ActiveExclusions()));
}

void CServerBrowser::Filter()
{
	m_Filtered.m_Valid = false;
	m_NumSortedPlayers = 0;
	const uint64_t FriendsRevision = m_pFriends->Revision();
	const bool IgnoreClan = g_Config.m_ClFriendsIgnoreClan != 0;
	m_FilterCache.Prepare(m_vpServerlist.size(), g_Config.m_BrFilterString, g_Config.m_BrExcludeString, g_Config.m_BrFilterConnectingPlayers != 0);
	const bool FilterCommunities = !m_Communities.m_vEntries.empty() && (m_ServerlistType == TYPE_INTERNET || m_ServerlistType == TYPE_FAVORITES);
	const bool FilterCountriesAndTypes = FilterCommunities || (!m_Communities.m_vEntries.empty() &&
									  m_ServerlistType >= TYPE_FAVORITE_COMMUNITY_1 && m_ServerlistType <= TYPE_FAVORITE_COMMUNITY_5);
	// 同一次同步过滤共用当前社区的有效排除集合，只检查一次是否已排除全部可选项。
	const auto *pCountries = FilterCountriesAndTypes ? m_CountriesFilter.ActiveExclusions() : nullptr;
	const auto *pTypes = FilterCountriesAndTypes ? m_TypesFilter.ActiveExclusions() : nullptr;

	m_Filtered.m_Type = m_ServerlistType;
	m_Filtered.m_Options = FilterOptions();
	m_Filtered.m_Country = g_Config.m_BrFilterCountryIndex;
	m_Filtered.m_Address = g_Config.m_BrFilterServerAddress;
	m_Filtered.m_Gametype = g_Config.m_BrFilterGametype;
	m_Filtered.m_Friends = FriendsRevision;
	m_Filtered.m_IgnoreClan = IgnoreClan;
	m_Filtered.m_ExcludedCommunities = m_CommunitiesFilter.Revision();
	m_Filtered.m_vCountries.clear();
	m_Filtered.m_vTypes.clear();
	if(pCountries)
		m_Filtered.m_vCountries.assign(pCountries->begin(), pCountries->end());
	if(pTypes)
		m_Filtered.m_vTypes.assign(pTypes->begin(), pTypes->end());
	m_Filtered.m_vIndices.clear();
	m_Filtered.m_vIndices.reserve(m_vpServerlist.size());
	m_Filtered.m_vRows.assign(m_vpServerlist.size(), SFilteredRows::ERow::HIDDEN);
	m_Filtered.m_vChanged.clear();
	m_Filtered.m_vChanged.reserve(m_vpServerlist.size());

	for(auto &Community : m_Communities.m_vEntries)
	{
		Community.m_NumPlayers = 0;
	}

	// filter the servers
	CCommunity *pLastCommunity = nullptr;
	for(int ServerIndex = 0; ServerIndex < (int)m_vpServerlist.size(); ServerIndex++)
	{
		CServerEntry *pEntry = m_vpServerlist[ServerIndex];
		CServerInfo &Info = pEntry->m_Info;
		Info.m_NumFilteredPlayers = m_FilterCache.CountPlayers(ServerIndex, Info, g_Config.m_BrFilterSpectators != 0);
		bool Filtered = false;

		if(g_Config.m_QmMapBrowserEmptyOnly && Info.m_NumFilteredPlayers != 0)
		{
			Filtered = true;
		}
		else if(g_Config.m_BrFilterEmpty && Info.m_NumFilteredPlayers == 0)
		{
			Filtered = true;
		}
		else if(g_Config.m_BrFilterFull && Players(Info) == Max(Info))
		{
			Filtered = true;
		}
		else if(g_Config.m_BrFilterPw && Info.m_Flags & SERVER_FLAG_PASSWORD)
		{
			Filtered = true;
		}
		else if(g_Config.m_BrFilterServerAddress[0] && !str_find_nocase(Info.m_aAddress, g_Config.m_BrFilterServerAddress))
		{
			Filtered = true;
		}
		else if(g_Config.m_BrFilterGametypeStrict && g_Config.m_BrFilterGametype[0] && str_comp_nocase(Info.m_aGameType, g_Config.m_BrFilterGametype))
		{
			Filtered = true;
		}
		else if(!g_Config.m_BrFilterGametypeStrict && g_Config.m_BrFilterGametype[0] && !str_utf8_find_nocase(Info.m_aGameType, g_Config.m_BrFilterGametype))
		{
			Filtered = true;
		}
		else if(g_Config.m_BrFilterUnfinishedMap && Info.m_HasRank == CServerInfo::RANK_RANKED)
		{
			Filtered = true;
		}
		else if(g_Config.m_BrFilterLogin && Info.m_RequiresLogin)
		{
			Filtered = true;
		}
		else
		{
			Filtered = (FilterCommunities && m_CommunitiesFilter.Filtered(Info.m_aCommunityId)) ||
				   (pCountries && pCountries->contains(CCommunityCountryName(Info.m_aCommunityCountry))) ||
				   (pTypes && pTypes->contains(CCommunityTypeName(Info.m_aCommunityType)));

			if(!Filtered && g_Config.m_BrFilterCountry)
			{
				Filtered = true;
				// match against player country
				for(const auto &Client : Info.m_vClients)
				{
					if(Client.m_Country == g_Config.m_BrFilterCountryIndex)
					{
						Filtered = false;
						break;
					}
				}
			}

			if(!Filtered)
				Filtered = !m_FilterCache.Matches(ServerIndex, Info, m_QuickSearchMatchFunction, m_QuickExcludeMatchFunction);
		}

		if(!pEntry->m_FriendStateValid || pEntry->m_FriendStateRevision != FriendsRevision || pEntry->m_FriendStateIgnoreClan != IgnoreClan)
		{
			UpdateServerFriends(&Info);
			pEntry->m_FriendStateRevision = FriendsRevision;
			pEntry->m_FriendStateIgnoreClan = IgnoreClan;
			pEntry->m_FriendStateValid = true;
		}

		if(!Filtered)
		{
			if(!g_Config.m_BrFilterFriends || Info.m_FriendState != IFriends::FRIEND_NO)
			{
				m_NumSortedPlayers += Info.m_NumFilteredPlayers;
				m_Filtered.m_vIndices.push_back(ServerIndex);
				m_Filtered.m_vRows[ServerIndex] = SFilteredRows::ERow::VISIBLE;
			}
		}

		if(Info.m_NumClients > 0 && !m_Communities.m_vEntries.empty())
		{
			// 同一社区的相邻实例复用上一次查找。社区重排发生在本次过滤结束之后。
			if(!pLastCommunity || str_comp(pLastCommunity->Id(), Info.m_aCommunityId) != 0)
				pLastCommunity = m_Communities.Find(Info.m_aCommunityId);
			if(pLastCommunity)
				pLastCommunity->m_NumPlayers += Info.m_NumClients;
		}
	}
}

int CServerBrowser::FilterOptions() const
{
	int i = 0;
	i |= g_Config.m_BrFilterEmpty << 4;
	i |= g_Config.m_BrFilterFull << 5;
	i |= g_Config.m_BrFilterSpectators << 6;
	i |= g_Config.m_BrFilterFriends << 7;
	i |= g_Config.m_BrFilterPw << 8;
	i |= g_Config.m_BrFilterGametypeStrict << 12;
	i |= g_Config.m_BrFilterUnfinishedMap << 13;
	i |= g_Config.m_BrFilterCountry << 14;
	i |= g_Config.m_BrFilterConnectingPlayers << 15;
	i |= g_Config.m_BrFilterLogin << 16;
	i |= g_Config.m_QmMapBrowserEmptyOnly << 17;
	return i;
}

int CServerBrowser::SortHash() const
{
	const bool UseNone = UsesNoneCommunitySort();
	const int Column = UseNone ? m_NoneSortColumn : g_Config.m_BrSort;
	const int Order = UseNone ? m_NoneSortOrder : g_Config.m_BrSortOrder;
	return (Column & 0xff) | (Order << 9) | FilterOptions();
}

class CServerBrowser::CSortUpdate
{
	CServerBrowser &m_Browser;
	int m_NumSortedPlayers;
	bool m_Prepared = false;
	bool m_Committed = false;

public:
	explicit CSortUpdate(CServerBrowser &Browser) :
		m_Browser(Browser),
		m_NumSortedPlayers(Browser.m_NumSortedPlayers)
	{
	}
	CSortUpdate(const CSortUpdate &) = delete;
	CSortUpdate &operator=(const CSortUpdate &) = delete;
	void Prepare()
	{
		if(!m_Browser.m_pSortBackup)
			m_Browser.m_pSortBackup = std::make_unique<CSortBackup>();
		auto &Backup = *m_Browser.m_pSortBackup;
		Backup.Clear();
		Backup.m_vEntries.reserve(m_Browser.m_vpServerlist.size());
		Backup.m_vCommunityPlayers.reserve(m_Browser.m_Communities.m_vEntries.size());
		const uint64_t FriendsRevision = m_Browser.m_pFriends->Revision();
		const bool IgnoreClan = g_Config.m_ClFriendsIgnoreClan != 0;
		for(CServerEntry *pEntry : m_Browser.m_vpServerlist)
		{
			const CServerInfo &Info = pEntry->m_Info;
			const bool UpdateFriends = !pEntry->m_FriendStateValid || pEntry->m_FriendStateRevision != FriendsRevision || pEntry->m_FriendStateIgnoreClan != IgnoreClan;
			Backup.m_vEntries.push_back({pEntry, Info.m_Favorite, Info.m_FavoriteAllowPing,
				Info.m_NumFilteredPlayers, Info.m_QuickSearchHit, Info.m_FriendState, Info.m_FriendNum,
				pEntry->m_FriendStateRevision, pEntry->m_FriendStateValid, pEntry->m_FriendStateIgnoreClan, UpdateFriends});
			// 好友缓存有效的服务器不会改写逐玩家状态，无需额外扫描或备份这些玩家。
			if(UpdateFriends)
			{
				for(const auto &Client : Info.m_vClients)
					Backup.m_vClientFriends.push_back(Client.m_FriendState);
			}
		}
		for(const auto &Community : m_Browser.m_Communities.m_vEntries)
			Backup.m_vCommunityPlayers.push_back(Community.NumPlayers());
		// 此前只准备备份；任一分配失败都未改动可见状态。
		m_Prepared = true;
	}
	~CSortUpdate() noexcept
	{
		if(!m_Browser.m_pSortBackup)
			return;
		auto &Backup = *m_Browser.m_pSortBackup;
		if(m_Prepared && !m_Committed)
		{
			size_t ClientIndex = 0;
			for(const auto &Entry : Backup.m_vEntries)
			{
				auto &Info = Entry.m_pEntry->m_Info;
				Info.m_Favorite = Entry.m_Favorite;
				Info.m_FavoriteAllowPing = Entry.m_FavoriteAllowPing;
				Info.m_NumFilteredPlayers = Entry.m_NumFilteredPlayers;
				Info.m_QuickSearchHit = Entry.m_QuickSearchHit;
				Info.m_FriendState = Entry.m_FriendState;
				Info.m_FriendNum = Entry.m_FriendNum;
				Entry.m_pEntry->m_FriendStateRevision = Entry.m_FriendRevision;
				Entry.m_pEntry->m_FriendStateValid = Entry.m_FriendStateValid;
				Entry.m_pEntry->m_FriendStateIgnoreClan = Entry.m_FriendStateIgnoreClan;
				// Sort 不修改客户端数组的数量和顺序，备份可按原顺序无分配写回。
				if(Entry.m_RestoreClientFriends)
				{
					for(auto &Client : Info.m_vClients)
						Client.m_FriendState = Backup.m_vClientFriends[ClientIndex++];
				}
			}
			for(size_t Index = 0; Index < Backup.m_vCommunityPlayers.size(); ++Index)
				m_Browser.m_Communities.m_vEntries[Index].m_NumPlayers = Backup.m_vCommunityPlayers[Index];
			m_Browser.m_NumSortedPlayers = m_NumSortedPlayers;
		}
		Backup.Clear();
	}
	void Commit() noexcept { m_Committed = true; }
};

bool CServerBrowser::TrySort()
{
	try
	{
		const uint64_t FavoritesRevision = m_pFavorites->Revision();
		const bool RefreshFavorites = FavoritesRevision == 0 || m_FavoritesRevision != FavoritesRevision;
		if(!RefreshFavorites && CanReuseFilter())
			Sort(true);
		else
		{
			CSortUpdate Update(*this);
			Update.Prepare();
			if(RefreshFavorites)
			{
				for(CServerEntry *pEntry : m_vpServerlist)
					SetFavoriteStatus(pEntry->m_Info, *m_pFavorites);
			}
			Sort();
			Update.Commit();
		}
		// 排序失败时恢复了旧收藏状态，只有成功发布后才能推进修订号。
		m_FavoritesRevision = FavoritesRevision;
		m_SortUpdateFailed = false;
		m_SortUpdateRetryAt = 0;
		return true;
	}
	catch(...)
	{
		if(!m_SortUpdateFailed)
			log_error("serverbrowser", "failed to sort visible server list; retaining previous state and retrying");
		m_SortUpdateFailed = true;
		const int64_t Now = UpdateNow();
		m_SortUpdateRetryAt = Now + std::min<int64_t>(time_freq(), INT64_MAX - Now);
		return false;
	}
}

bool CServerBrowser::SFilteredRows::KeyChanged(int Index)
{
	if(!m_Valid)
		return true; // 需要完整筛选，暂时无法确定行是否可见。
	if(m_vRows[Index] == ERow::HIDDEN)
		return false;
	if(m_vRows[Index] == ERow::VISIBLE)
	{
		// 筛选时已预留整张表的容量，每行至多登记一次。
		m_vChanged.push_back(Index);
		m_vRows[Index] = ERow::CHANGED;
	}
	return true;
}

void CServerBrowser::SFilteredRows::ClearChanges()
{
	for(const int Index : m_vChanged)
		m_vRows[Index] = ERow::VISIBLE;
	m_vChanged.clear();
}

bool CServerBrowser::MergeChangedRows(int Column, int Order)
{
	auto &vChanged = m_Filtered.m_vChanged;
	if(vChanged.empty() || vChanged.size() > m_vSortedServerlist.size() / 4)
		return false;
	auto Compare = &CServerBrowser::SortComparePing;
	if(Order == 2 && (Column == SORT_NUMPLAYERS || Column == SORT_PING))
		Compare = &CServerBrowser::SortCompareNumPlayersAndPing;
	else if(Column == SORT_FAVORITES)
		Compare = &CServerBrowser::SortCompareFavoritesNumPlayersAndPing;
	else if(Column == SORT_QM_CLIENTS)
		Compare = &CServerBrowser::SortCompareQmClients;
	else if(Column != SORT_PING)
		return false;

	// 旧行之间的次序不变。只排本批变过的行，双向比较相等时始终按发布下标合并。
	const auto Less = [this, Compare, Order](int Left, int Right) {
		if((this->*Compare)(Left, Right))
			return Order == 0;
		if((this->*Compare)(Right, Left))
			return Order != 0;
		return Left < Right;
	};
	m_vNextSorted.clear();
	m_vNextSorted.reserve(m_vSortedServerlist.size());
	std::sort(vChanged.begin(), vChanged.end(), Less);
	auto Next = vChanged.begin();
	for(int Index : m_vSortedServerlist)
	{
		if(m_Filtered.m_vRows[Index] == SFilteredRows::ERow::CHANGED)
			continue;
		while(Next != vChanged.end() && Less(*Next, Index))
			m_vNextSorted.push_back(*Next++);
		m_vNextSorted.push_back(Index);
	}
	m_vNextSorted.insert(m_vNextSorted.end(), Next, vChanged.end());
	return true;
}

void CServerBrowser::Sort(bool ReuseFilter)
{
	if(!ReuseFilter)
		Filter();

	const int SortColumn = GetSortColumn();
	const int SortOrder = GetSortOrder();
	const int Hash = SortHash();
	if(!ReuseFilter || Hash != m_Sorthash || !MergeChangedRows(SortColumn, SortOrder))
	{
		// 即使反转排序方向，同分仍按筛选后的原始顺序排列。
		m_vNextSorted = m_Filtered.m_vIndices;
		SortAllRows(SortColumn, SortOrder);
	}
	if(!ReuseFilter && !SortCommunities(m_Communities).empty())
	{
		m_CurrentCommunityHash.m_Type = IServerBrowser::NUM_TYPES;
		m_CommunityCache.Invalidate();
	}
	// 排序和社区准备均已完成，此后只交换资源并发布修订号。
	if(!ReuseFilter || m_vNextSorted != m_vSortedServerlist)
	{
		m_vSortedServerlist.swap(m_vNextSorted);
		++m_FriendListRevision;
		++m_SortedRowsRevision;
		// 完整筛选会写回人数、好友和收藏等字段。仅重排下标时保留未排序名单版本。
		if(!ReuseFilter)
			m_SourceRowsRevision = m_SortedRowsRevision;
	}
	m_Filtered.ClearChanges();
	m_Filtered.m_Valid = true;
	m_Sorthash = Hash;
	m_NeedResort = false;
}

void CServerBrowser::SortAllRows(int SortColumn, int SortOrder)
{
	const bool Descending = SortOrder != 0;
	if(SortOrder == 2 && (SortColumn == IServerBrowser::SORT_NUMPLAYERS || SortColumn == IServerBrowser::SORT_PING))
		std::stable_sort(m_vNextSorted.begin(), m_vNextSorted.end(), CSortWrap(this, &CServerBrowser::SortCompareNumPlayersAndPing, Descending));
	else if(SortColumn == IServerBrowser::SORT_NAME)
		std::stable_sort(m_vNextSorted.begin(), m_vNextSorted.end(), CSortWrap(this, &CServerBrowser::SortCompareName, Descending));
	else if(SortColumn == IServerBrowser::SORT_PING)
	{
		if(!TrySortNumeric<CServerInfo::LATENCY_UNKNOWN>(m_vpServerlist, m_vNextSorted, m_vNumericSortScratch, &CServerInfo::m_Latency, Descending))
			std::stable_sort(m_vNextSorted.begin(), m_vNextSorted.end(), CSortWrap(this, &CServerBrowser::SortComparePing, Descending));
	}
	else if(SortColumn == IServerBrowser::SORT_MAP)
		std::stable_sort(m_vNextSorted.begin(), m_vNextSorted.end(), CSortWrap(this, &CServerBrowser::SortCompareMap, Descending));
	else if(SortColumn == IServerBrowser::SORT_NUMFRIENDS)
		std::stable_sort(m_vNextSorted.begin(), m_vNextSorted.end(), CSortWrap(this, &CServerBrowser::SortCompareNumFriends, Descending));
	else if(SortColumn == IServerBrowser::SORT_NUMPLAYERS)
	{
		if(!TrySortNumeric<SERVERINFO_MAX_CLIENTS>(m_vpServerlist, m_vNextSorted, m_vNumericSortScratch, &CServerInfo::m_NumFilteredPlayers, !Descending))
			std::stable_sort(m_vNextSorted.begin(), m_vNextSorted.end(), CSortWrap(this, &CServerBrowser::SortCompareNumPlayers, Descending));
	}
	else if(SortColumn == IServerBrowser::SORT_GAMETYPE)
		std::stable_sort(m_vNextSorted.begin(), m_vNextSorted.end(), CSortWrap(this, &CServerBrowser::SortCompareGametype, Descending));
	else if(SortColumn == IServerBrowser::SORT_FAVORITES)
		std::stable_sort(m_vNextSorted.begin(), m_vNextSorted.end(), CSortWrap(this, &CServerBrowser::SortCompareFavoritesNumPlayersAndPing, Descending));
	else if(SortColumn == IServerBrowser::SORT_QM_CLIENTS)
	{
		if(!TrySortNumeric<SERVERINFO_MAX_CLIENTS>(m_vpServerlist, m_vNextSorted, m_vNumericSortScratch, &CServerInfo::m_QmClientCount, !Descending))
			std::stable_sort(m_vNextSorted.begin(), m_vNextSorted.end(), CSortWrap(this, &CServerBrowser::SortCompareQmClients, Descending));
	}
	else if(SortColumn == IServerBrowser::SORT_DIFFICULTY && m_MapDifficultySortKeyFunction && m_vNextSorted.size() > 1)
	{
		// 分类解析和目录查询只需对筛选后的每台服务器做一次。键的生命周期限于本次
		// 排序，下一次目录更新立即生效，同分时保留筛选顺序。
		struct SRow
		{
			int m_Index;
			SQmMapDifficultySortKey m_Key;
		};
		std::vector<SRow> vRows;
		vRows.reserve(m_vNextSorted.size());
		for(int Index : m_vNextSorted)
			vRows.push_back({Index, m_MapDifficultySortKeyFunction(&m_vpServerlist[Index]->m_Info)});
		std::stable_sort(vRows.begin(), vRows.end(), [Descending](const SRow &Left, const SRow &Right) {
			return SortCompareDifficulty(Left.m_Key, Right.m_Key, Descending);
		});
		for(size_t i = 0; i < vRows.size(); ++i)
			m_vNextSorted[i] = vRows[i].m_Index;
	}
}

std::vector<size_t> CServerBrowser::SortCommunities(CServerCommunityList &Communities)
{
	if(std::is_sorted(Communities.m_vEntries.begin(), Communities.m_vEntries.end(), [](const CCommunity &Left, const CCommunity &Right) {
		   return Left.NumPlayers() > Right.NumPlayers();
	   }))
		return {};
	std::vector<size_t> vOrder(Communities.m_vEntries.size());
	std::vector<size_t> vDestination(Communities.m_vEntries.size());
	for(size_t Index = 0; Index < vOrder.size(); ++Index)
		vOrder[Index] = Index;
	std::stable_sort(vOrder.begin(), vOrder.end(), [&Communities](size_t Left, size_t Right) {
		return Communities.m_vEntries[Left].NumPlayers() > Communities.m_vEntries[Right].NumPlayers();
	});
	for(size_t Index = 0; Index < vOrder.size(); ++Index)
		vDestination[vOrder[Index]] = Index;
	ReorderCommunities(Communities, vDestination);
	return vOrder;
}

void CServerBrowser::ReorderCommunities(CServerCommunityList &Communities, std::vector<size_t> &vDestination) noexcept
{
	// 这里只交换已有资源；分配失败不会留下移动了一半的社区和悬空的国家/类型指针。
	Communities.Remap(vDestination);
	for(size_t Index = 0; Index < vDestination.size(); ++Index)
	{
		while(vDestination[Index] != Index)
		{
			const size_t Other = vDestination[Index];
			Communities.m_vEntries[Index].Swap(Communities.m_vEntries[Other]);
			std::swap(vDestination[Index], vDestination[Other]);
		}
	}
}

bool CServerBrowser::IsRequestQueued(const CServerEntry *pEntry) const
{
	return pEntry->m_pPrevReq || pEntry->m_pNextReq || m_pFirstReqServer == pEntry;
}

void CServerBrowser::RemoveRequest(CServerEntry *pEntry)
{
	// 补测请求已发出、在队列里被释放却没等到回复：标记该条目本次列表生命周期
	// 内不再自动补测。按 IP 的去重窗口较短，同 IP 的其他端口实例随后仍有机会
	// 被测。RequestTime 为 0 说明请求还没发出，不算失败，下次仍可尝试。
	if(IsRequestQueued(pEntry))
	{
		if(pEntry->m_PingProbePending)
		{
			pEntry->m_PingProbePending = false;
			pEntry->m_PingProbeFailed = pEntry->m_RequestTime > 0;
		}
		if(pEntry->m_pPrevReq)
			pEntry->m_pPrevReq->m_pNextReq = pEntry->m_pNextReq;
		else
			m_pFirstReqServer = pEntry->m_pNextReq;

		if(pEntry->m_pNextReq)
			pEntry->m_pNextReq->m_pPrevReq = pEntry->m_pPrevReq;
		else
			m_pLastReqServer = pEntry->m_pPrevReq;

		pEntry->m_pPrevReq = nullptr;
		pEntry->m_pNextReq = nullptr;
		// 成功实测和本轮已失败的实例均不再重试。只有可能重新入队时才通知可见行。
		if(pEntry->m_Info.m_LatencyIsEstimated && !pEntry->m_PingProbeFailed)
			++m_PingRequestRevision;
		m_NumRequests--;
		m_RequestDeadline = 0;
	}
}

CServerBrowser::CServerEntry *CServerBrowser::Find(const NETADDR &Addr)
{
	auto Entry = m_ByAddr.find(Addr);
	if(Entry == m_ByAddr.end())
	{
		return nullptr;
	}
	return m_vpServerlist[Entry->second];
}

int CServerBrowser::MeasuredPing(const NETADDR &Address) const
{
	const auto PingAt = [this](int Index) {
		const CServerInfo *pInfo = Get(Index);
		return pInfo && !pInfo->m_LatencyIsEstimated && CServerInfo::IsUsableLatency(pInfo->m_Latency) ? pInfo->m_Latency : -1;
	};
	for(const auto &Server : m_aMeasuredServers)
	{
		if(Server.m_Valid && Server.m_Address == Address)
			return PingAt(Server.m_Index);
	}

	const auto It = m_ByAddr.find(Address);
	const int Index = It == m_ByAddr.end() ? -1 : It->second;
	m_aMeasuredServers[m_NextMeasuredServer] = {Address, Index, true};
	m_NextMeasuredServer ^= 1;
	return PingAt(Index);
}

bool CServerBrowser::QueueRequest(CServerEntry *pEntry)
{
	if(IsRequestQueued(pEntry))
		return false;

	// 上次查询已结束时，重新入队要作为一次尚未发送的新请求。
	pEntry->m_RequestTime = 0;
	pEntry->m_RequestSentAt = -1;
	pEntry->m_pPrevReq = m_pLastReqServer;
	if(m_pLastReqServer)
		m_pLastReqServer->m_pNextReq = pEntry;
	else
		m_pFirstReqServer = pEntry;
	m_pLastReqServer = pEntry;
	pEntry->m_pNextReq = nullptr;
	m_NumRequests++;
	m_RequestDeadline = 0;
	return true;
}

void CServerBrowser::SetInfo(CServerEntry *pEntry, const CServerInfo &Info)
{
	server_info::Update(pEntry->m_Info, Info, [this, pEntry](CServerInfo &Candidate) {
		const CServerInfo &Previous = pEntry->m_Info;
		Candidate.m_Favorite = Previous.m_Favorite;
		Candidate.m_FavoriteAllowPing = Previous.m_FavoriteAllowPing;
		Candidate.m_ServerIndex = Previous.m_ServerIndex;
		Candidate.m_QmClientCount = Previous.m_QmClientCount;
		mem_copy(Candidate.m_aAddresses, Previous.m_aAddresses, sizeof(Candidate.m_aAddresses));
		Candidate.m_NumAddresses = Previous.m_NumAddresses;
		str_copy(Candidate.m_aAddress, Previous.m_aAddress);
		str_copy(Candidate.m_aCommunityId, Previous.m_aCommunityId);
		str_copy(Candidate.m_aCommunityCountry, Previous.m_aCommunityCountry);
		str_copy(Candidate.m_aCommunityType, Previous.m_aCommunityType);
		UpdateServerRank(&Candidate);
		Candidate.m_GametypeColor = CServerInfo::GametypeColor(Candidate.m_aGameType);

		if(Candidate.m_ClientScoreKind == CServerInfo::CLIENT_SCORE_KIND_UNSPECIFIED)
		{
			if(str_find_nocase(Candidate.m_aGameType, "race") || str_find_nocase(Candidate.m_aGameType, "fastcap"))
			{
				Candidate.m_ClientScoreKind = CServerInfo::CLIENT_SCORE_KIND_TIME_BACKCOMPAT;
			}
			else
			{
				Candidate.m_ClientScoreKind = CServerInfo::CLIENT_SCORE_KIND_POINTS;
			}
		}

		class CPlayerScoreNameLess
		{
			const int m_ScoreKind;

		public:
			CPlayerScoreNameLess(int ClientScoreKind) :
				m_ScoreKind(ClientScoreKind)
			{
			}

			bool operator()(const CServerInfo::CClient &Client0, const CServerInfo::CClient &Client1) const
			{
				// Sort players before non players
				if(Client0.m_Player && !Client1.m_Player)
					return true;
				if(!Client0.m_Player && Client1.m_Player)
					return false;

				int Score0 = Client0.m_Score;
				int Score1 = Client1.m_Score;

				if(m_ScoreKind == CServerInfo::CLIENT_SCORE_KIND_TIME || m_ScoreKind == CServerInfo::CLIENT_SCORE_KIND_TIME_BACKCOMPAT)
				{
					// Sort unfinished (-9999) and still connecting players (-1) after others
					if(Score0 < 0 && Score1 >= 0)
						return false;
					if(Score0 >= 0 && Score1 < 0)
						return true;
				}

				if(Score0 != Score1)
				{
					// Handle the sign change introduced with CLIENT_SCORE_KIND_TIME
					if(m_ScoreKind == CServerInfo::CLIENT_SCORE_KIND_TIME)
						return Score0 < Score1;
					else
						return Score0 > Score1;
				}

				return str_comp_nocase(Client0.m_aName, Client1.m_aName) < 0;
			}
		};

		std::sort(Candidate.m_vClients.begin(), Candidate.m_vClients.end(), CPlayerScoreNameLess(Candidate.m_ClientScoreKind));
	});
	pEntry->m_FriendStateValid = false;
	m_Filtered.m_Valid = false;
	m_FilterCache.Invalidate(pEntry->m_Info.m_ServerIndex);
	pEntry->m_GotInfo = 1;
	pEntry->m_Info.m_BrowserRevision = ++m_ServerInfoRevision;
	++m_PingRequestRevision;
	// 保留成功更新原有的两次修订增量，失败准备不触碰真实条目和缓存标志。
	m_FriendListRevision += 2;
	m_SourceRowsRevision = ++m_SortedRowsRevision;
}

void CServerBrowser::InvalidateAddressLookups() noexcept
{
	++m_PingRequestRevision;
	for(auto &Server : m_aMeasuredServers)
		Server.m_Valid = false;
	m_NextMeasuredServer = 0;
	if(!m_PingTargetsPrepared)
		return;
	m_PingTargets.clear();
	m_vPingTargets.clear();
	m_PingTargetsPrepared = false;
}

void CServerBrowser::PreparePingTargets() noexcept
{
	m_PingTargetsPrepared = true;
	try
	{
		// 所有 IP 共用一块连续的下标存储，0 表示链尾。逆序插到链首保留原回填顺序。
		m_PingTargets.reserve(m_vpServerlist.size());
		m_vPingTargets.reserve(m_vpServerlist.size());
		for(int Index = NumServers() - 1; Index >= 0; --Index)
		{
			const CServerInfo &Info = m_vpServerlist[Index]->m_Info;
			for(int i = 0; i < Info.m_NumAddresses; ++i)
			{
				NETADDR Ip = Info.m_aAddresses[i];
				Ip.port = 0;
				auto &Head = m_PingTargets[Ip];
				if(Head && m_vPingTargets[Head - 1].m_Index == Index)
					continue;
				m_vPingTargets.push_back({Index, Head});
				Head = m_vPingTargets.size();
			}
		}
	}
	catch(...)
	{
		// 内存不足时保留原遍历路径，本次列表生命周期内不为后续回包重复尝试分配。
		m_PingTargets.clear();
		m_vPingTargets.clear();
	}
}

void CServerBrowser::SetLatency(NETADDR Addr, int Latency)
{
	if(!CServerInfo::IsUsableLatency(Latency))
	{
		// 触到上限等于超时：不要把它写进缓存并广播给同一 IP 的其他服务器。
		return;
	}
	m_pPingCache->CachePing(Addr, Latency);

	bool LatencyChanged = false;
	Addr.port = 0;
	const auto ApplyPing = [&](CServerEntry *pEntry) {
		if(!pEntry->m_GotInfo)
			return;
		const int Ping = m_pPingCache->GetPing(pEntry->m_Info.m_aAddresses, pEntry->m_Info.m_NumAddresses);
		if(Ping == -1)
			return;
		if(pEntry->m_Info.m_Latency == Ping && !pEntry->m_Info.m_LatencyIsEstimated)
			return;
		++m_FriendListRevision;
		if(pEntry->m_Info.m_Latency != Ping)
			LatencyChanged |= m_Filtered.KeyChanged(pEntry->m_Info.m_ServerIndex);
		pEntry->m_Info.m_Latency = Ping;
		pEntry->m_Info.m_LatencyIsEstimated = false;
	};
	if(!m_PingTargetsPrepared)
		PreparePingTargets();
	if(!m_PingTargets.empty())
	{
		const auto It = m_PingTargets.find(Addr);
		if(It != m_PingTargets.end())
		{
			for(size_t Target = It->second; Target; Target = m_vPingTargets[Target - 1].m_Next)
				ApplyPing(m_vpServerlist[m_vPingTargets[Target - 1].m_Index]);
		}
	}
	else
	{
		for(CServerEntry *pEntry : m_vpServerlist)
		{
			for(int i = 0; i < pEntry->m_Info.m_NumAddresses; ++i)
			{
				NETADDR Ip = pEntry->m_Info.m_aAddresses[i];
				Ip.port = 0;
				if(Addr == Ip)
				{
					ApplyPing(pEntry);
					break;
				}
			}
		}
	}
	// 可见行自动补测会让延迟在浏览过程中从估算值变成实测值；按延迟排序时
	// 必须重新排序，否则显示的顺序停留在补测前。
	if(!LatencyChanged || m_NeedResort)
		return;
	const int SortColumn = GetSortColumn();
	if(SortColumn == SORT_PING || SortColumn == SORT_FAVORITES || (SortColumn == SORT_NUMPLAYERS && GetSortOrder() == 2))
		m_NeedResort = true;
}

void CServerBrowser::PrepareEntryInfo(CServerInfo &Info) const
{
	Info.m_Latency = 999;
	Info.m_HasRank = CServerInfo::RANK_UNAVAILABLE;
	ServerBrowserFormatAddresses(Info.m_aAddress, sizeof(Info.m_aAddress), Info.m_aAddresses, Info.m_NumAddresses);
	Info.m_QmClientCount = QmClientCountForServer(Info);
	UpdateServerCommunity(&Info);
	str_copy(Info.m_aName, Info.m_aAddress);
	SetFavoriteStatus(Info, *m_pFavorites);
}

CServerBrowser::CServerEntry *CServerBrowser::Add(const NETADDR *pAddrs, int NumAddrs)
{
	CServerEntry *pEntry = server_browser::AddEntry(m_ServerlistStorage, m_vpServerlist, m_ByAddr, pAddrs, NumAddrs, [this](CServerInfo &Info) {
		PrepareEntryInfo(Info);
	});
	InvalidateAddressLookups();
	pEntry->m_Info.m_BrowserRevision = ++m_ServerInfoRevision;
	m_Filtered.m_Valid = false;
	++m_FriendListRevision;
	m_SourceRowsRevision = ++m_SortedRowsRevision;
	return pEntry;
}

CServerBrowser::CServerEntry *CServerBrowser::ReplaceEntry(CServerEntry *pEntry, const NETADDR *pAddrs, int NumAddrs)
{
	server_browser::ReplaceEntry(*pEntry, m_ByAddr, pAddrs, NumAddrs, [this](CServerInfo &Info) {
		PrepareEntryInfo(Info);
	});
	InvalidateAddressLookups();
	pEntry->m_Info.m_BrowserRevision = ++m_ServerInfoRevision;
	m_Filtered.m_Valid = false;
	m_FilterCache.Invalidate(pEntry->m_Info.m_ServerIndex);
	// 地址已换，上一条地址的补测状态不适用于新地址。
	pEntry->m_RequestSentAt = -1;
	pEntry->m_PingProbePending = false;
	pEntry->m_PingProbeFailed = false;
	++m_FriendListRevision;
	m_SourceRowsRevision = ++m_SortedRowsRevision;
	return pEntry;
}

void CServerBrowser::OnServerInfoUpdate(const NETADDR &Addr, int Token, const CServerInfo *pInfo, const SNetConnlessTiming *pTiming)
{
	int BasicToken = Token;
	int ExtraToken = 0;
	if(pInfo->m_Type == SERVERINFO_EXTENDED)
	{
		BasicToken = Token & 0xff;
		ExtraToken = Token >> 8;
	}

	CServerEntry *pEntry = Find(Addr);

	if(m_ServerlistType == IServerBrowser::TYPE_LAN)
	{
		// 其他客户端 socket 仍可能收到无连接回复。
		if(!m_pNetClient || !m_pNetClient->m_Socket)
			return;

		// 先校验广播令牌，再允许替换已有的 0.7 地址或新增条目。
		NETADDR Broadcast = NETADDR_ZEROED;
		Broadcast.type = (m_pNetClient->NetType() & ~(NETTYPE_WEBSOCKET_IPV4 | NETTYPE_WEBSOCKET_IPV6)) | NETTYPE_LINK_BROADCAST;
		int TokenBC = GenerateToken(Broadcast);
		bool Drop = false;
		Drop = Drop || BasicToken != GetBasicToken(TokenBC);
		Drop = Drop || (pInfo->m_Type == SERVERINFO_EXTENDED && ExtraToken != GetExtraToken(TokenBC));
		if(Drop)
		{
			return;
		}

		if(!pEntry)
		{
			NETADDR LookupAddr = Addr;
			if(Addr.type & NETTYPE_TW7)
			{
				// don't add 0.7 server if 0.6 server with the same IP and port already exists
				LookupAddr.type &= ~NETTYPE_TW7;
				pEntry = Find(LookupAddr);
				if(pEntry)
					return;
			}
			else
			{
				// replace 0.7 bridge server with 0.6
				LookupAddr.type |= NETTYPE_TW7;
				pEntry = Find(LookupAddr);
				if(pEntry)
					pEntry = ReplaceEntry(pEntry, &Addr, 1);
			}
		}

		if(!pEntry)
			pEntry = Add(&Addr, 1);
	}
	else
	{
		if(!pEntry)
		{
			return;
		}
		int TokenAddr = GenerateToken(Addr);
		bool Drop = false;
		Drop = Drop || BasicToken != GetBasicToken(TokenAddr);
		Drop = Drop || (pInfo->m_Type == SERVERINFO_EXTENDED && ExtraToken != GetExtraToken(TokenAddr));
		if(Drop)
		{
			return;
		}
	}

	const auto Timing = pTiming ? *pTiming : SNetConnlessTiming{time_get_impl()};
	const auto Measured = [&Timing](int64_t SentAt) {
		const int Latency = Timing.LatencyMs(SentAt);
		return CServerInfo::IsUsableLatency(Latency) ? Latency : CServerInfo::LATENCY_UNKNOWN;
	};
	if(m_ServerlistType == IServerBrowser::TYPE_LAN)
	{
		SetInfo(pEntry, *pInfo);
		pEntry->m_Info.m_Latency = Measured(m_BroadcastTime);
	}
	else
	{
		if(pEntry->m_RequestTime <= 0)
			return;

		if(!pEntry->m_RequestIgnoreInfo)
		{
			SetInfo(pEntry, *pInfo);
		}

		const int Latency = Measured(pEntry->m_RequestSentAt >= 0 ? pEntry->m_RequestSentAt : pEntry->m_RequestTime);
		if(!pEntry->m_RequestIgnoreInfo)
		{
			if(CServerInfo::IsUsableLatency(Latency))
			{
				pEntry->m_Info.m_Latency = Latency;
			}
			else
			{
				// 这次 GETINFO 往返触到测量上限：回落到缓存/地区估算，避免把上限值当成实测延迟。
				UpdateServerLatency(&pEntry->m_Info, DetermineOwnLocation());
			}
		}
		else
		{
			char aAddr[NETADDR_MAXSTRSIZE];
			net_addr_str(&Addr, aAddr, sizeof(aAddr), true);
			dbg_msg("serverbrowser", "received ping response from %s", aAddr);
			SetLatency(Addr, Latency);
		}
		pEntry->m_RequestTime = -1; // Request has been answered
		pEntry->m_RequestSentAt = -1;
		if(pEntry->m_PingProbePending)
		{
			// 回复触到测量上限同样不可用，按失败处理，避免每隔一个去重窗口就重测。
			pEntry->m_PingProbePending = false;
			pEntry->m_PingProbeFailed = !CServerInfo::IsUsableLatency(Latency);
		}
	}
	RemoveRequest(pEntry);
	// 单纯测延迟时由 SetLatency 判断当前排序是否依赖这次测量。
	if(m_ServerlistType == TYPE_LAN || !pEntry->m_RequestIgnoreInfo)
		m_NeedResort = true;
}

void CServerBrowser::Refresh(int Type, bool Force)
{
	bool ServerListTypeChanged = Force || m_ServerlistType != Type;
	int OldServerListType = m_ServerlistType;
	m_ServerlistType = Type;
	secure_random_fill(m_aTokenSeed, sizeof(m_aTokenSeed));

	if(Type == IServerBrowser::TYPE_LAN || (ServerListTypeChanged && OldServerListType == IServerBrowser::TYPE_LAN))
		CleanUp();

	if(Type == IServerBrowser::TYPE_LAN)
	{
		m_CommunityListDirty = false;
		m_HttpUpdateFailed = false;
		m_HttpUpdateRetryAt = 0;
		m_SortUpdateFailed = false;
		m_SortUpdateRetryAt = 0;
		if(!m_pNetClient || !m_pNetClient->m_Socket)
			return;

		unsigned char aBuffer[sizeof(SERVERBROWSE_GETINFO) + 1];
		CNetChunk Packet;

		/* do the broadcast version */
		mem_zero(&Packet, sizeof(Packet));
		Packet.m_Address.type = (m_pNetClient->NetType() & ~(NETTYPE_WEBSOCKET_IPV4 | NETTYPE_WEBSOCKET_IPV6)) | NETTYPE_LINK_BROADCAST;
		Packet.m_Flags = NETSENDFLAG_CONNLESS | NETSENDFLAG_EXTENDED;
		Packet.m_DataSize = sizeof(aBuffer);
		Packet.m_pData = aBuffer;

		int Token = GenerateToken(Packet.m_Address);
		mem_copy(aBuffer, SERVERBROWSE_GETINFO, sizeof(SERVERBROWSE_GETINFO));
		aBuffer[sizeof(SERVERBROWSE_GETINFO)] = GetBasicToken(Token);

		Packet.m_aExtraData[0] = GetExtraToken(Token) >> 8;
		Packet.m_aExtraData[1] = GetExtraToken(Token) & 0xff;

		CPacker Packer;
		Packer.Reset();
		Packer.AddRaw(SERVERBROWSE_GETINFO, sizeof(SERVERBROWSE_GETINFO));
		Packer.AddInt(Token);

		CNetChunk Packet7;
		mem_zero(&Packet7, sizeof(Packet7));
		Packet7.m_Address.type = (m_pNetClient->NetType() & ~(NETTYPE_WEBSOCKET_IPV4 | NETTYPE_WEBSOCKET_IPV6)) | NETTYPE_TW7 | NETTYPE_LINK_BROADCAST;
		Packet7.m_Flags = NETSENDFLAG_CONNLESS;
		Packet7.m_DataSize = Packer.Size();
		Packet7.m_pData = Packer.Data();

		m_BroadcastTime = time_get_impl();
		for(int Port = LAN_PORT_BEGIN; Port <= LAN_PORT_END; Port++)
		{
			Packet.m_Address.port = Port;
			m_pNetClient->Send(&Packet);

			Packet7.m_Address.port = Port;
			m_pNetClient->Send(&Packet7);
		}

		if(g_Config.m_Debug)
			m_pConsole->Print(IConsole::OUTPUT_LEVEL_DEBUG, "serverbrowser", "broadcasting for servers");
	}
	else
	{
		m_pHttp->Refresh();
		m_pPingCache->Load();
		m_RefreshingHttp = true;

		if(m_HttpUpdateFailed || m_SortUpdateFailed || (ServerListTypeChanged && m_pHttp->NumServers() > 0))
		{
			TryUpdateFromHttp();
		}
	}
}

void CServerBrowser::RefreshHttpServerList()
{
	m_pHttp->Refresh();
	m_pPingCache->Load();
}

int64_t CServerBrowser::RequestImpl(const NETADDR &Addr, CServerEntry *pEntry, int *pBasicToken, int *pToken, bool RandomToken) const
{
	if(g_Config.m_Debug)
	{
		char aAddrStr[NETADDR_MAXSTRSIZE];
		net_addr_str(&Addr, aAddrStr, sizeof(aAddrStr), true);
		char aBuf[256];
		str_format(aBuf, sizeof(aBuf), "requesting server info from %s", aAddrStr);
		m_pConsole->Print(IConsole::OUTPUT_LEVEL_DEBUG, "serverbrowser", aBuf);
	}

	int Token = GenerateToken(Addr);
	if(RandomToken)
	{
		int AvoidBasicToken = GetBasicToken(Token);
		do
		{
			secure_random_fill(&Token, sizeof(Token));
			Token &= 0xffffff;
		} while(GetBasicToken(Token) == AvoidBasicToken);
	}
	if(pToken)
	{
		*pToken = Token;
	}
	if(pBasicToken)
	{
		*pBasicToken = GetBasicToken(Token);
	}

	int64_t SentAt = -1;
	if(Addr.type & NETTYPE_TW7)
	{
		CPacker Packer;
		Packer.Reset();
		Packer.AddRaw(SERVERBROWSE_GETINFO, sizeof(SERVERBROWSE_GETINFO));
		Packer.AddInt(Token);

		CNetChunk Packet;
		Packet.m_ClientId = -1;
		Packet.m_Address = Addr;
		Packet.m_Flags = NETSENDFLAG_CONNLESS;
		Packet.m_DataSize = Packer.Size();
		Packet.m_pData = Packer.Data();
		mem_zero(&Packet.m_aExtraData, sizeof(Packet.m_aExtraData));

		m_pNetClient->Send(&Packet, &SentAt);
	}
	else
	{
		unsigned char aBuffer[sizeof(SERVERBROWSE_GETINFO) + 1];
		mem_copy(aBuffer, SERVERBROWSE_GETINFO, sizeof(SERVERBROWSE_GETINFO));
		aBuffer[sizeof(SERVERBROWSE_GETINFO)] = GetBasicToken(Token);

		CNetChunk Packet;
		Packet.m_ClientId = -1;
		Packet.m_Address = Addr;
		Packet.m_Flags = NETSENDFLAG_CONNLESS | NETSENDFLAG_EXTENDED;
		Packet.m_DataSize = sizeof(aBuffer);
		Packet.m_pData = aBuffer;
		mem_zero(&Packet.m_aExtraData, sizeof(Packet.m_aExtraData));
		Packet.m_aExtraData[0] = GetExtraToken(Token) >> 8;
		Packet.m_aExtraData[1] = GetExtraToken(Token) & 0xff;

		m_pNetClient->Send(&Packet, &SentAt);
	}

	if(pEntry)
	{
		pEntry->m_RequestTime = time_get();
		pEntry->m_RequestSentAt = SentAt;
	}
	return SentAt;
}

void CServerBrowser::RequestCurrentServer(const NETADDR &Addr) const
{
	RequestImpl(Addr, nullptr, nullptr, nullptr, false);
}

int64_t CServerBrowser::RequestCurrentServerWithRandomToken(const NETADDR &Addr, int *pBasicToken, int *pToken) const
{
	return RequestImpl(Addr, nullptr, pBasicToken, pToken, true);
}

void CServerBrowser::SetCurrentServerPing(const NETADDR &Addr, int Ping)
{
	SetLatency(Addr, std::min(Ping, CServerInfo::LATENCY_UNKNOWN));
}

bool CServerBrowser::IsChineseServer(const CServerInfo &Info) const
{
	if(Info.m_Location == CServerInfo::LOC_CHINA)
		return true;
	// 国服也挂在 DDraceNetwork 等社区下（社区 id 不含 chn），所以同时看社区
	// id 与服务器名；可见行补测与名称列短名必须用同一口径。
	return str_find_nocase(Info.m_aName, "CHN") != nullptr ||
	       (str_find_nocase(Info.m_aCommunityId, "chn") != nullptr && Community(Info.m_aCommunityId) != nullptr);
}

int64_t CServerBrowser::RequestServerPing(const NETADDR &Addr)
{
	CServerEntry *pEntry = Find(Addr);
	if(pEntry == nullptr)
		return 0;
	// 已有可用实测值就不再补测；只有估计值（从未测过或缓存已过期）才需要。
	if(!pEntry->m_Info.m_LatencyIsEstimated)
		return 0;
	// 本次列表生命周期内已失败过一次：不再自动重试这个实例。
	if(pEntry->m_PingProbeFailed)
		return 0;
	if(IsRequestQueued(pEntry))
		return 0;
	// 同一个地址可能隶属多行，按地址索引最终指向的条目判断探测资格。
	if(!IsChineseServer(pEntry->m_Info))
		return 0;
	// 同一 IP 往往挂多个端口实例，只测其中一个：SetLatency 按 IP 把结果广播给
	// 同 IP 的所有条目并写入 ping 缓存。短窗口只挡住同 IP 的并发重复探测，
	// 探测失败由条目自身记录，不会让无响应的端口长期占住整个 IP 的机会。
	NETADDR IpAddr = Addr;
	IpAddr.type &= ~NETTYPE_TW7;
	IpAddr.port = 0;
	const int64_t Now = time_get();
	const auto It = m_PingRequestTimeByIp.find(IpAddr);
	const int64_t Window = PING_SAME_IP_DEDUP_SECONDS * time_freq();
	if(It != m_PingRequestTimeByIp.end() && Now - It->second < Window)
		return It->second > INT64_MAX - Window ? INT64_MAX : It->second + Window;
	m_PingRequestTimeByIp[IpAddr] = Now;
	// 已有信息的条目只测延迟，避免回复里的信息覆盖列表数据。
	if(pEntry->m_GotInfo)
		pEntry->m_RequestIgnoreInfo = true;
	pEntry->m_PingProbePending = true;
	QueueRequest(pEntry);
	return 0;
}

class CServerBrowser::CServerListUpdate
{
	CServerBrowser &m_Browser;
	std::deque<CServerEntry> m_Storage;
	std::vector<CServerEntry *> m_vpServers;
	std::vector<int> m_vSorted;
	std::unordered_map<NETADDR, int> m_ByAddr;
	std::unordered_map<NETADDR, int64_t> m_PingRequestTimeByIp;
	std::vector<int> m_vCommunityPlayers;
	std::optional<CCommunityCache> m_PreviousCommunityCache;
	int m_PreviousType;
	CServerEntry *m_pFirstRequest;
	CServerEntry *m_pLastRequest;
	int m_NumRequests;
	int m_MaxRequests;
	int m_NumSortedPlayers;
	bool m_NeedResort;
	int m_Sorthash;
	uint64_t m_FriendRevision;
	uint64_t m_SortedRevision;
	uint64_t m_SourceRevision;
	bool m_Committed = false;

	void SwapLists() noexcept
	{
		// 发布和回滚都可能复用相同行号；只丢弃可重算的派生量，不修改已发布条目。
		m_Browser.m_Filtered.m_Valid = false;
		m_Browser.m_FilterCache.Clear();
		m_Browser.InvalidateAddressLookups();
		m_Storage.swap(m_Browser.m_ServerlistStorage);
		m_vpServers.swap(m_Browser.m_vpServerlist);
		m_vSorted.swap(m_Browser.m_vSortedServerlist);
		m_ByAddr.swap(m_Browser.m_ByAddr);
		m_PingRequestTimeByIp.swap(m_Browser.m_PingRequestTimeByIp);
	}

public:
	explicit CServerListUpdate(CServerBrowser &Browser) :
		m_Browser(Browser),
		m_vCommunityPlayers(Browser.m_Communities.m_vEntries.size()),
		m_PreviousType(Browser.m_ServerlistType),
		m_pFirstRequest(Browser.m_pFirstReqServer),
		m_pLastRequest(Browser.m_pLastReqServer),
		m_NumRequests(Browser.m_NumRequests),
		m_MaxRequests(Browser.m_CurrentMaxRequests),
		m_NumSortedPlayers(Browser.m_NumSortedPlayers),
		m_NeedResort(Browser.m_NeedResort),
		m_Sorthash(Browser.m_Sorthash),
		m_FriendRevision(Browser.m_FriendListRevision),
		m_SortedRevision(Browser.m_SortedRowsRevision),
		m_SourceRevision(Browser.m_SourceRowsRevision)
	{
		// 备份所需分配先完成；交换保留旧条目地址、索引和请求链的对应关系。
		for(size_t Index = 0; Index < m_vCommunityPlayers.size(); ++Index)
			m_vCommunityPlayers[Index] = Browser.m_Communities.m_vEntries[Index].NumPlayers();
		SwapLists();
		Browser.CleanUp();
	}
	CServerListUpdate(const CServerListUpdate &) = delete;
	CServerListUpdate &operator=(const CServerListUpdate &) = delete;
	~CServerListUpdate()
	{
		if(m_Committed)
			return;
		SwapLists();
		m_Browser.m_ServerlistType = m_PreviousType;
		if(m_PreviousCommunityCache)
			m_Browser.m_CommunityCache.Swap(*m_PreviousCommunityCache);
		m_Browser.m_pFirstReqServer = m_pFirstRequest;
		m_Browser.m_pLastReqServer = m_pLastRequest;
		m_Browser.m_NumRequests = m_NumRequests;
		m_Browser.m_CurrentMaxRequests = m_MaxRequests;
		m_Browser.m_NumSortedPlayers = m_NumSortedPlayers;
		m_Browser.m_NeedResort = m_NeedResort;
		m_Browser.m_Sorthash = m_Sorthash;
		m_Browser.m_FriendListRevision = m_FriendRevision;
		m_Browser.m_SortedRowsRevision = m_SortedRevision;
		m_Browser.m_SourceRowsRevision = m_SourceRevision;
		// Sort 的最后一步才无异常地交换社区；此前失败时顺序仍与备份一致。
		for(size_t Index = 0; Index < m_vCommunityPlayers.size(); ++Index)
			m_Browser.m_Communities.m_vEntries[Index].m_NumPlayers = m_vCommunityPlayers[Index];
	}
	void FallbackToInternet()
	{
		// 先为回退列表准备互联网筛选。重建失败时，旧列表和筛选一起恢复。
		m_Browser.m_ServerlistType = TYPE_INTERNET;
		CCommunityCache Prepared(&m_Browser);
		Prepared.Prepare(m_Browser.CurrentCommunities(), m_Browser.DDNetInfoSha256(), TYPE_INTERNET, m_Browser.CurrentCommunitiesHash());
		m_PreviousCommunityCache.emplace(std::move(Prepared));
		m_PreviousCommunityCache->Swap(m_Browser.m_CommunityCache);
	}
	void Commit() noexcept { m_Committed = true; }
};

int64_t CServerBrowser::UpdateNow() const
{
	return m_UpdateClock ? m_UpdateClock() : time_get();
}

bool CServerBrowser::TryUpdateFromHttp()
{
	try
	{
		CServerListUpdate Update(*this);
		const CCommunity *pWantedCommunity = nullptr;
		if(m_ServerlistType >= TYPE_FAVORITE_COMMUNITY_1 && m_ServerlistType <= TYPE_FAVORITE_COMMUNITY_5)
		{
			const size_t CommunityIndex = m_ServerlistType - TYPE_FAVORITE_COMMUNITY_1;
			const auto vpFavorites = FavoriteCommunities();
			if(CommunityIndex < vpFavorites.size())
				pWantedCommunity = vpFavorites[CommunityIndex];
			else
				Update.FallbackToInternet();
		}
		// 新增和替换地址都在 PrepareEntryInfo 里初始化收藏状态。
		const uint64_t FavoritesRevision = m_pFavorites->Revision();
		UpdateFromHttp(pWantedCommunity);
		Sort();
		Update.Commit();
		m_FavoritesRevision = FavoritesRevision;
		m_CommunityListDirty = false;
		m_HttpUpdateFailed = false;
		m_HttpUpdateRetryAt = 0;
		m_SortUpdateFailed = false;
		m_SortUpdateRetryAt = 0;
		return true;
	}
	catch(...)
	{
		// 保留旧列表和未消费版本；持续低内存时不逐帧重建，也不重复记录日志。
		if(!m_HttpUpdateFailed)
			log_error("serverbrowser", "failed to rebuild visible server list; retaining previous list and retrying");
		m_HttpUpdateFailed = true;
		const int64_t Now = UpdateNow();
		m_HttpUpdateRetryAt = Now + std::min<int64_t>(time_freq(), INT64_MAX - Now);
		return false;
	}
}

void CServerBrowser::UpdateFromHttp(const CCommunity *pWantedCommunity)
{
	const int OwnLocation = DetermineOwnLocation();

	const int NumServers = m_pHttp->NumServers();
	if(m_ServerlistType == TYPE_INTERNET)
	{
		m_vpServerlist.reserve(NumServers);
		m_ByAddr.reserve(NumServers);
	}
	const bool FavoritesOnly = m_ServerlistType == TYPE_FAVORITES;
	const bool IsNoneCommunity = pWantedCommunity && str_comp(pWantedCommunity->Id(), COMMUNITY_NONE) == 0;
	const auto Want = [this, FavoritesOnly, pWantedCommunity, IsNoneCommunity](const CServerInfo &Info) {
		if(FavoritesOnly)
			return m_pFavorites->IsFavorite(Info.m_aAddresses, Info.m_NumAddresses) != TRISTATE::NONE;
		if(!pWantedCommunity)
			return true;
		for(int Index = 0; Index < Info.m_NumAddresses; ++Index)
		{
			const auto Server = m_CommunityServersByAddr.find(CommunityAddressKey(Info.m_aAddresses[Index]));
			if(Server == m_CommunityServersByAddr.end())
				continue;
			// 任一地址已归属某个社区，就不属于“无社区”列表。
			if(IsNoneCommunity)
				return false;
			if(str_comp(Server->second.CommunityId(), pWantedCommunity->Id()) == 0)
				return true;
		}
		return IsNoneCommunity;
	};

	for(int i = 0; i < NumServers; i++)
	{
		const CServerInfo &Info = m_pHttp->Server(i);
		if(!Want(Info))
		{
			continue;
		}
		CServerEntry *pEntry = Add(Info.m_aAddresses, Info.m_NumAddresses);
		SetInfo(pEntry, Info);
		UpdateServerLatency(&pEntry->m_Info, OwnLocation);
		pEntry->m_RequestIgnoreInfo = true;
	}

	if(m_ServerlistType == IServerBrowser::TYPE_FAVORITES)
	{
		const IFavorites::CEntry *pFavorites;
		int NumFavorites;
		m_pFavorites->AllEntries(&pFavorites, &NumFavorites);
		for(int i = 0; i < NumFavorites; i++)
		{
			bool Found = false;
			for(int j = 0; j < pFavorites[i].m_NumAddrs; j++)
			{
				if(Find(pFavorites[i].m_aAddrs[j]))
				{
					Found = true;
					break;
				}
			}
			if(Found)
			{
				continue;
			}
			// (Also add favorites we're not allowed to ping.)
			CServerEntry *pEntry = Add(pFavorites[i].m_aAddrs, pFavorites[i].m_NumAddrs);
			if(pFavorites[i].m_AllowPing)
			{
				QueueRequest(pEntry);
			}
		}
	}

	m_NeedResort = true;
}

void CServerBrowser::CleanUp()
{
	// clear out everything
	m_Filtered.m_Valid = false;
	m_Filtered.m_vIndices.clear();
	m_FilterCache.Clear();
	InvalidateAddressLookups();
	m_vSortedServerlist.clear();
	m_vpServerlist.clear();
	m_ServerlistStorage.clear();
	m_NumSortedPlayers = 0;
	m_ByAddr.clear();
	m_pFirstReqServer = nullptr;
	m_pLastReqServer = nullptr;
	m_NumRequests = 0;
	m_RequestDeadline = 0;
	m_CurrentMaxRequests = g_Config.m_BrMaxRequests;
	// 条目已全部销毁，按 IP 的探测记录随之失效；清空避免表随会话无限增长。
	m_PingRequestTimeByIp.clear();
	++m_FriendListRevision;
	m_SourceRowsRevision = ++m_SortedRowsRevision;
}

void CServerBrowser::UpdateRequests(int64_t Now)
{
	// 未增删请求且首个超时点未到时，队列可发送的集合不会变化。仍按原顺序保留超时项供迟到回复和重试。
	const int64_t Timeout = time_freq();
	int Count = 0;
	m_RequestDeadline = 0;
	for(CServerEntry *pEntry = m_pFirstReqServer; pEntry && Count < m_CurrentMaxRequests; pEntry = pEntry->m_pNextReq)
	{
		if(pEntry->m_RequestTime && pEntry->m_RequestTime + Timeout < Now)
			continue;
		if(pEntry->m_RequestTime == 0)
			RequestImpl(pEntry->m_Info.m_aAddresses[0], pEntry, nullptr, nullptr, false);

		const int64_t Deadline = pEntry->m_RequestTime + Timeout;
		if(!m_RequestDeadline || Deadline < m_RequestDeadline)
			m_RequestDeadline = Deadline;
		++Count;
	}

	if(Count != 0)
		return;
	if(m_CurrentMaxRequests > 1)
	{
		// 整轮均超时，下一帧降低并发重新发起。
		for(CServerEntry *pEntry = m_pFirstReqServer; pEntry; pEntry = pEntry->m_pNextReq)
		{
			pEntry->m_RequestTime = 0;
			pEntry->m_RequestSentAt = -1;
		}
		m_CurrentMaxRequests /= 2;
	}
	else if(m_CurrentMaxRequests == 1)
	{
		while(m_pFirstReqServer)
			RemoveRequest(m_pFirstReqServer);
	}
}

void CServerBrowser::Update()
{
	if(m_CommunityUpdateFailed && UpdateNow() >= m_CommunityUpdateRetryAt)
		LoadDDNetServers();
	const int64_t Now = m_pFirstReqServer ? time_get() : 0;

	const char *pHttpBestUrl;
	if(!m_pHttp->GetBestUrl(&pHttpBestUrl) && str_comp(pHttpBestUrl, g_Config.m_BrCachedBestServerinfoUrl) != 0)
	{
		str_copy(g_Config.m_BrCachedBestServerinfoUrl, pHttpBestUrl);
	}

	m_pHttp->Update();

	const uint64_t HttpRevision = m_pHttp->Revision();
	const bool HttpListChanged = m_HttpRevision != HttpRevision;
	const bool HttpRefreshFinished = m_RefreshingHttp && !m_pHttp->IsRefreshing();
	if(m_ServerlistType != TYPE_LAN && (m_CommunityListDirty || m_HttpUpdateFailed || HttpRefreshFinished || HttpListChanged))
	{
		const bool CanRebuild = !m_HttpUpdateFailed || UpdateNow() >= m_HttpUpdateRetryAt;
		if(CanRebuild && TryUpdateFromHttp())
		{
			if(HttpRefreshFinished || HttpListChanged)
				m_RefreshingHttp = false;
			m_HttpRevision = HttpRevision;
			return;
		}
		// 重建失败或等待重试时，继续处理已发布列表的查询和排序。
	}

	if(m_pFirstReqServer && (!m_RequestDeadline || Now > m_RequestDeadline))
		UpdateRequests(Now);

	const bool FilterOrOrderChanged = m_Sorthash != SortHash();
	if(FilterOrOrderChanged || m_NeedResort || m_SortUpdateFailed)
	{
		const int64_t SortNow = UpdateNow();
		if(m_SortUpdateFailed && SortNow < m_SortUpdateRetryAt)
			return;
		if((FilterOrOrderChanged || SortNow >= m_SortNotBefore) && TrySort())
			m_SortNotBefore = SortNow + time_freq() / 5;
	}
}

// 文档持有整棵 JSON 树。网络任务按页释放，避免在主线程逐个回收节点。
static std::shared_ptr<const json_value> ParseDDNetInfo(const void *pBytes, size_t Length)
{
	if(!pBytes || !Length)
		return {};
	char aError[json_error_max]{};
	auto pDocument = std::make_shared<CJsonDocument>();
	const json_value *pRoot = pDocument->Parse(static_cast<const char *>(pBytes), Length, 0, aError);
	if(!pRoot || pRoot->type != json_object)
	{
		log_error("serverbrowser", "invalid DDNet info: %s", pRoot ? "root must be an object" : aError);
		return {};
	}
	return {std::move(pDocument), pRoot};
}

// 解析任务只持有文档与行输入的副本，不借用浏览器里的地址、筛选器或配置。
class CServerBrowser::CCommunityData
{
public:
	CServerCommunityList m_Communities;
	std::unordered_map<NETADDR, CCommunityServer> m_CommunityServersByAddr;

	struct SRowInputs
	{
		struct SRow
		{
			int m_NumAddresses;
			char m_aMap[MAX_MAP_LENGTH];
			char m_aCommunityId[CServerInfo::MAX_COMMUNITY_ID_LENGTH];
			char m_aCommunityCountry[CServerInfo::MAX_COMMUNITY_COUNTRY_LENGTH];
			char m_aCommunityType[CServerInfo::MAX_COMMUNITY_TYPE_LENGTH];
			CServerInfo::ERankState m_HasRank;

			explicit SRow(const CServerInfo &Info) :
				m_NumAddresses(Info.m_NumAddresses), m_HasRank(Info.m_HasRank)
			{
				mem_copy(m_aMap, Info.m_aMap, sizeof(m_aMap));
				mem_copy(m_aCommunityId, Info.m_aCommunityId, sizeof(m_aCommunityId));
				mem_copy(m_aCommunityCountry, Info.m_aCommunityCountry, sizeof(m_aCommunityCountry));
				mem_copy(m_aCommunityType, Info.m_aCommunityType, sizeof(m_aCommunityType));
			}
		};

		uint64_t m_Revision = 0;
		std::vector<SRow> m_vRows;
		std::vector<NETADDR> m_vAddresses;
		void Capture(const CServerBrowser &Browser)
		{
			m_Revision = Browser.m_ServerInfoRevision;
			m_vRows.reserve(Browser.m_vpServerlist.size());
			// 仅复制实际存在的地址。绝大多数行只有一个，协议最多允许十六个。
			m_vAddresses.reserve(Browser.m_vpServerlist.size());
			for(const auto *pEntry : Browser.m_vpServerlist)
			{
				const auto &Info = pEntry->m_Info;
				m_vRows.emplace_back(Info);
				m_vAddresses.insert(m_vAddresses.end(), Info.m_aAddresses, Info.m_aAddresses + Info.m_NumAddresses);
			}
		}
	};

	struct SChange
	{
		size_t m_Index;
		// 指向本次候选地址表的节点或默认社区；交换地址表不会使节点地址失效。
		const CCommunityServer *m_pServer;
		CServerInfo::ERankState m_Rank;
	};
	std::vector<SChange> m_vChanges;
	std::optional<uint64_t> m_RowRevision;
	size_t m_RowCount = 0;

	template<typename TRow>
	void Inspect(size_t Index, std::span<const NETADDR> Addresses, const TRow &Row)
	{
		const auto &Server = FindCommunityServer(Addresses, m_CommunityServersByAddr);
		const auto Rank = CommunityRank(m_Communities, Server.CommunityId(), Row.m_aMap);
		if(Rank != Row.m_HasRank || str_comp(Server.CommunityId(), Row.m_aCommunityId) ||
			str_comp(Server.CountryName(), Row.m_aCommunityCountry) || str_comp(Server.TypeName(), Row.m_aCommunityType))
			m_vChanges.push_back({Index, &Server, Rank});
	}

	void PrepareRows(const SRowInputs &Inputs)
	{
		std::span<const NETADDR> Addresses = Inputs.m_vAddresses;
		for(size_t Index = 0; Index < Inputs.m_vRows.size(); ++Index)
		{
			const auto &Row = Inputs.m_vRows[Index];
			Inspect(Index, Addresses.first(Row.m_NumAddresses), Row);
			Addresses = Addresses.subspan(Row.m_NumAddresses);
		}
		m_RowCount = Inputs.m_vRows.size();
		m_RowRevision = Inputs.m_Revision;
	}

	void CheckRows(const CServerBrowser &Browser)
	{
		if(m_RowRevision == Browser.m_ServerInfoRevision && m_RowCount == Browser.m_vpServerlist.size())
			return;
		// 解析或落盘期间可能重载了整个列表。同样的行数不保证地址或地图不变。
		m_vChanges.clear();
		for(size_t Index = 0; Index < Browser.m_vpServerlist.size(); ++Index)
		{
			const auto &Info = Browser.m_vpServerlist[Index]->m_Info;
			Inspect(Index, {Info.m_aAddresses, static_cast<size_t>(Info.m_NumAddresses)}, Info);
		}
		m_RowCount = Browser.m_vpServerlist.size();
		m_RowRevision = Browser.m_ServerInfoRevision;
	}

	void Swap(CCommunityData &Other) noexcept
	{
		m_Communities.Swap(Other.m_Communities);
		m_CommunityServersByAddr.swap(Other.m_CommunityServersByAddr);
		m_vChanges.swap(Other.m_vChanges);
		std::swap(m_RowRevision, Other.m_RowRevision);
		std::swap(m_RowCount, Other.m_RowCount);
	}

	static std::span<json_value *const> Official(const json_value *pInfo)
	{
		if(!pInfo)
			return {};
		const json_value &Communities = (*pInfo)["communities"];
		if(Communities.type != json_array || Communities.u.array.length == 0)
			return {};
		return {Communities.u.array.values, Communities.u.array.length};
	}

	void Add(const json_value *pInfo, std::span<json_value *const> vpCommunities);
};

// 浏览器持有最新的用户选择。工作线程不借用此对象，文件落盘后再核对参与准备的版本。
class CServerBrowser::CCommunityUpdate
{
	struct SInputs
	{
		uint64_t m_Communities;
		uint64_t m_Rows;
		uint64_t m_Info;
		uint64_t m_Pings;
		uint64_t m_Favorites;
		uint64_t m_Excluded;
		uint64_t m_Countries;
		uint64_t m_Types;
		size_t m_Count;
		int m_Type;
		int m_Location;
		bool m_AutoLocation;
		bool m_PreserveFilters;
		bool operator==(const SInputs &) const = default;

		static SInputs Read(const CServerBrowser &Browser, const json_value *pCustomInfo)
		{
			return {
				Browser.m_CommunityRevision, Browser.m_SourceRowsRevision, Browser.m_ServerInfoRevision, Browser.m_PingRequestRevision,
				Browser.m_FavoriteCommunitiesFilter.Revision(), Browser.m_CommunitiesFilter.Revision(),
				Browser.m_CountriesFilter.Revision(), Browser.m_TypesFilter.Revision(),
				Browser.m_vpServerlist.size(), Browser.m_ServerlistType, Browser.DetermineOwnLocation(),
				str_comp(g_Config.m_BrLocation, "auto") == 0, PreserveUnloadedCustomFilters(pCustomInfo || Browser.m_CustomCommunitiesFunction)};
		}
	};
	CServerBrowser &m_Browser;
	const SInputs m_Inputs;
	const json_value *m_pInfo;
	const json_value *m_pCustomInfo;
	const bool m_HasOverride;
	std::optional<SHA256_DIGEST> m_InfoSha256;
	bool m_ReloadLocation;
	int m_OwnLocation;
	int m_ServerlistType;
	CCommunityData m_Data;
	CFavoriteCommunityFilterList m_Favorites;
	CExcludedCommunityFilterList m_Excluded;
	CExcludedCommunityCountryFilterList m_Countries;
	CExcludedCommunityTypeFilterList m_Types;
	CCommunityCache m_Cache;
	std::vector<SServerLatency> m_vLatencies;
	uint64_t m_PingValuesRevision = 0;
	bool m_ReuseRows = false;
	std::vector<size_t> m_vDocumentOrder;

	bool CanReuseRows() const;
	bool ReuseRows();

public:
	CCommunityUpdate(CServerBrowser &Browser, const json_value *pInfo, const json_value *pCustomInfo, std::optional<SHA256_DIGEST> InfoSha256, bool ReloadLocation) :
		m_Browser(Browser), m_Inputs(SInputs::Read(Browser, pCustomInfo)), m_pInfo(pInfo), m_pCustomInfo(pCustomInfo), m_HasOverride(static_cast<bool>(Browser.m_CustomCommunitiesFunction)), m_InfoSha256(InfoSha256), m_ReloadLocation(ReloadLocation), m_OwnLocation(Browser.m_OwnLocation), m_ServerlistType(Browser.m_ServerlistType), m_Favorites(Browser.m_FavoriteCommunitiesFilter), m_Excluded(Browser.m_CommunitiesFilter), m_Countries(Browser.m_CountriesFilter), m_Types(Browser.m_TypesFilter), m_Cache(&Browser)
	{
	}
	void Prepare(CCommunityData *pPrepared = nullptr);
	void BindRows();
	void Rebind(CCommunityUpdate &Previous)
	{
		if(m_HasOverride || Previous.m_HasOverride)
		{
			// 旧接口允许回调按当时的用户选择重排或移除社区，不能复用改写前的顺序。
			Prepare();
			return;
		}
		m_Data.Swap(Previous.m_Data);
		// 之前可能按旧人数排过社区。同分顺序始终以原始文档为准。
		if(!Previous.m_vDocumentOrder.empty())
			ReorderCommunities(m_Data.m_Communities, Previous.m_vDocumentOrder);
		if(Previous.m_ReuseRows)
		{
			for(auto &Community : m_Data.m_Communities.m_vEntries)
				Community.m_NumPlayers = 0;
		}
		BindRows();
	}
	bool Current() const
	{
		// 文件提交期间新收到的实测值不能被旧估算覆盖。地区未变时完全不回写延迟。
		return (m_vLatencies.empty() || m_PingValuesRevision == m_Browser.m_FriendListRevision) &&
		       m_Inputs == SInputs::Read(m_Browser, m_pCustomInfo) && (!m_ReuseRows || CanReuseRows());
	}
	void Commit() noexcept
	{
		dbg_assert(m_Data.m_RowRevision == m_Browser.m_ServerInfoRevision && m_Data.m_RowCount == m_Browser.m_vpServerlist.size(), "server list changed before community publication");
		++m_Browser.m_CommunityRevision;
		m_Browser.m_Communities.Swap(m_Data.m_Communities);
		m_Browser.m_CurrentCommunityHash.m_Type = IServerBrowser::NUM_TYPES;
		m_Browser.m_CommunityServersByAddr.swap(m_Data.m_CommunityServersByAddr);
		m_Browser.m_FavoriteCommunitiesFilter.Swap(m_Favorites);
		m_Browser.m_CommunitiesFilter.Swap(m_Excluded);
		m_Browser.m_CountriesFilter.Swap(m_Countries);
		m_Browser.m_TypesFilter.Swap(m_Types);
		m_Browser.m_CommunityCache.Swap(m_Cache);
		m_Browser.m_OwnLocation = m_OwnLocation;
		const int PreviousType = m_Browser.m_ServerlistType;
		m_Browser.m_ServerlistType = m_ServerlistType;
		// 收藏社区只保留原始列表的子集。归属变更或退回互联网后需要重新选取条目。
		if(PreviousType >= TYPE_FAVORITE_COMMUNITY_1 && PreviousType <= TYPE_FAVORITE_COMMUNITY_5)
			m_Browser.m_CommunityListDirty = true;
		for(const auto &Change : m_Data.m_vChanges)
		{
			auto &Info = m_Browser.m_vpServerlist[Change.m_Index]->m_Info;
			SetCommunityInfo(Info, *Change.m_pServer);
			Info.m_HasRank = Change.m_Rank;
			Info.m_BrowserRevision = ++m_Browser.m_ServerInfoRevision;
		}
		for(size_t Index = 0; Index < m_vLatencies.size(); ++Index)
			m_vLatencies[Index].Publish(m_Browser.m_vpServerlist[Index]->m_Info);
		if(!m_Data.m_vChanges.empty() || !m_vLatencies.empty())
		{
			++m_Browser.m_PingRequestRevision;
			m_Browser.m_SourceRowsRevision = ++m_Browser.m_SortedRowsRevision;
		}
		// 国家和类型在新社区中可能从“全选”变成“部分选中”，交换后再核对实际排除项。
		auto &Filtered = m_Browser.m_Filtered;
		if(m_ReuseRows && Filtered.m_Valid &&
			SameExclusions(Filtered.m_vCountries, m_Browser.m_CountriesFilter.ActiveExclusions()) &&
			SameExclusions(Filtered.m_vTypes, m_Browser.m_TypesFilter.ActiveExclusions()))
			Filtered.m_ExcludedCommunities = m_Browser.m_CommunitiesFilter.Revision();
		else
		{
			Filtered.m_Valid = false;
			m_Browser.m_NeedResort = true;
		}
		m_Browser.m_CommunityUpdateFailed = false;
		m_Browser.m_CommunityUpdateRetryAt = 0;
	}
};

const json_value *CServerBrowser::LoadDDNetInfo()
{
	try
	{
		void *pData = nullptr;
		unsigned Length = 0;
		if(!m_pStorage->ReadFile(DDNET_INFO_FILE, IStorage::TYPE_SAVE, &pData, &Length))
			return LoadDDNetServers() ? m_pDDNetInfo.get() : nullptr;
		const std::unique_ptr<void, decltype(&free)> pBuffer(pData, free);
		auto pInfo = ParseDDNetInfo(pData, Length);
		if(!pInfo)
			return nullptr;
		const SHA256_DIGEST Digest = sha256(pData, Length);
		CCommunityUpdate Update(*this, pInfo.get(), m_CustomInfo.m_pInfo.get(), Digest, true);
		Update.Prepare();
		Update.Commit();
		m_pDDNetInfo = std::move(pInfo);
		m_DDNetInfoSha256 = Digest;
		return m_pDDNetInfo.get();
	}
	catch(...)
	{
		log_error("serverbrowser", "failed to load DDNet info; retaining previous info and communities");
		return nullptr;
	}
}

// 完成响应只交给一个文件任务。解析和验收都通过后才入队，放弃时自动丢弃临时文件。
class CServerBrowser::CInfoDownload
{
	class CFile final : public IJob
	{
	public:
		const std::shared_ptr<IHttpRequest> m_pResponse;

	private:
		std::optional<CHttpResponseValidation> m_Validation;
		bool m_Committed = false;

		void Run() override
		{
			if(State() != STATE_ABORTED)
				m_Committed = m_Validation->Commit();
		}

	public:
		explicit CFile(std::shared_ptr<IHttpRequest> pResponse) :
			IJob(EPriority::BACKGROUND), m_pResponse(std::move(pResponse)), m_Validation(std::in_place, *m_pResponse)
		{
			Abortable(true);
		}

		// 在解析任务结束前拒绝损坏的正文，临时文件的删除也由工作线程完成。
		void Discard() { m_Validation.reset(); }
		bool Committed() const { return State() == STATE_DONE && m_Committed; }
	};

	// 两份文档都由任务持有。工作线程不持有组件、浏览器、用户回调或服务器行。
	class CParse final : public IJob
	{
	public:
		bool m_Custom = false;
		std::shared_ptr<CFile> m_pFile;
		FCustomInfoReader m_Read;
		SCommunityDocument m_Previous;
		SCommunityDocument m_Document;
		std::shared_ptr<const json_value> m_pOther;
		IStorage *m_pReloadStorage = nullptr;
		CCommunityData m_Data;
		CCommunityData::SRowInputs m_Rows;
		bool m_Ready = false;
		bool m_Unchanged = false;

		CParse() :
			IJob(EPriority::BACKGROUND)
		{
			Abortable(true);
		}

	private:
		void Run() override
		{
			const auto pFile = std::move(m_pFile);
			const auto Rows = std::move(m_Rows);
			const auto Cancelled = [&] { return State() == STATE_ABORTED || (pFile && pFile->m_pResponse->IsAbortRequested()); };
			if(Cancelled())
			{
				if(pFile)
					pFile->Discard();
				return;
			}
			const bool ReadSource = static_cast<bool>(m_Read);
			if(ReadSource)
			{
				auto Read = std::move(m_Read);
				m_Document = Read(m_Previous);
				m_Unchanged = m_Document.m_pInfo && m_Document.m_pInfo == m_Previous.m_pInfo;
			}
			else if(m_pReloadStorage)
			{
				void *pData = nullptr;
				unsigned Length = 0;
				if(!m_pReloadStorage->ReadFile(DDNET_INFO_FILE, IStorage::TYPE_SAVE, &pData, &Length))
					return;
				const std::unique_ptr<void, decltype(&free)> pBuffer(pData, free);
				m_Document = {ParseDDNetInfo(pData, Length), sha256(pData, Length)};
			}
			else if(pFile && !m_Document.m_pInfo)
			{
				unsigned char *pData = nullptr;
				size_t Length = 0;
				pFile->m_pResponse->Result(&pData, &Length);
				m_Document.m_pInfo = ParseDDNetInfo(pData, Length);
			}
			if(Cancelled() || (!m_Document.m_pInfo && (!m_Custom || pFile || ReadSource)))
			{
				if(pFile)
					pFile->Discard();
				return;
			}
			if(!m_Unchanged)
			{
				const auto *pOfficial = m_Custom ? m_pOther.get() : m_Document.m_pInfo.get();
				const auto *pCustom = m_Custom ? m_Document.m_pInfo.get() : m_pOther.get();
				// 官方优先，重复社区、地址和特殊字段的回退仍按原始顺序合并。
				m_Data.Add(pOfficial, CCommunityData::Official(pOfficial));
				if(Cancelled())
				{
					if(pFile)
						pFile->Discard();
					return;
				}
				m_Data.Add(pOfficial, CCommunityData::Official(pCustom));
				if(!Rows.m_vRows.empty() && !Cancelled())
					m_Data.PrepareRows(Rows);
			}
			m_Ready = true;
		}
	};

	const bool m_Custom;
	const CCompletionSignal m_Signal;
	std::shared_ptr<CFile> m_pFile;
	std::shared_ptr<CParse> m_pParse;
	SCommunityDocument m_Document;
	std::shared_ptr<const json_value> m_pOther;
	std::unique_ptr<CCommunityUpdate> m_pUpdate;
	bool m_FileStarted = false;
	bool m_Cancelled = false;
	bool m_Unchanged = false;
	static constexpr SInfoResult FAILED{nullptr, false};

	const std::shared_ptr<const json_value> &Other(const CServerBrowser &Browser) const
	{
		return m_Custom ? Browser.m_pDDNetInfo : Browser.m_CustomInfo.m_pInfo;
	}

	bool QueueParse(IEngine &Engine, const CServerBrowser &Browser, FCustomInfoReader Read = {}, IStorage *pReloadStorage = nullptr)
	{
		m_pUpdate.reset();
		m_pOther = Other(Browser);
		m_pParse = std::make_shared<CParse>();
		m_pParse->m_Custom = m_Custom;
		m_pParse->m_Document = m_Document;
		m_pParse->m_pOther = m_pOther;
		m_pParse->m_pReloadStorage = pReloadStorage;
		if(!Browser.m_CustomCommunitiesFunction)
			m_pParse->m_Rows.Capture(Browser);
		if(Read)
		{
			m_pParse->m_Previous = Browser.m_CustomInfo;
			m_pParse->m_Read = std::move(Read);
		}
		if(!m_FileStarted)
			m_pParse->m_pFile = m_pFile;
		m_pParse->NotifyOnCompletion(m_Signal);
		return Engine.TryAddJob(m_pParse);
	}

	bool QueueFile(IEngine &Engine)
	{
		m_pFile->NotifyOnCompletion(m_Signal);
		m_FileStarted = Engine.TryAddJob(m_pFile);
		return m_FileStarted;
	}

	std::unique_ptr<CCommunityUpdate> NewUpdate(CServerBrowser &Browser) const
	{
		if(m_Custom)
			return std::make_unique<CCommunityUpdate>(Browser, m_pOther.get(), m_Document.m_pInfo.get(), Browser.m_DDNetInfoSha256, false);
		return std::make_unique<CCommunityUpdate>(Browser, m_Document.m_pInfo.get(), m_pOther.get(), m_Document.m_Digest, true);
	}

public:
	CInfoDownload(bool Custom, const CCompletionSignal &Signal, const std::shared_ptr<IHttpRequest> &pResponse) :
		m_Custom(Custom), m_Signal(Signal)
	{
		if(pResponse)
		{
			m_Document.m_Digest = pResponse->ResultSha256();
			m_pFile = std::make_shared<CFile>(pResponse);
		}
	}

	~CInfoDownload()
	{
		if(m_pParse && !m_pParse->Finished())
			m_pParse->Abort();
		if(m_pFile && !m_pFile->Finished())
			m_pFile->Abort();
	}

	bool Start(IEngine &Engine, const CServerBrowser &Browser, FCustomInfoReader Read)
	{
		const auto &pCurrent = m_Custom ? Browser.m_CustomInfo.m_pInfo : Browser.m_pDDNetInfo;
		const auto &Digest = m_Custom ? Browser.m_CustomInfo.m_Digest : Browser.m_DDNetInfoSha256;
		// 老缓存只要求根为对象，不能据此放行缺少 communities 数组的新下载。
		if(m_pFile && pCurrent && m_Document.m_Digest == Digest && (!m_Custom || (*pCurrent)["communities"].type == json_array))
		{
			m_Unchanged = true;
			m_Document.m_pInfo = pCurrent;
			return QueueFile(Engine);
		}
		return QueueParse(Engine, Browser, std::move(Read));
	}

	// 尚未开始的候选立即撤回。已经交给文件任务的请求只发取消信号；
	// 等它真正退出才允许下一次写入同一路径，主线程不等待磁盘。
	bool Cancel()
	{
		m_Cancelled = true;
		if(m_pFile)
			m_pFile->m_pResponse->Abort();
		return !m_FileStarted || m_pFile->Finished();
	}

	std::optional<SInfoResult> Poll(IEngine &Engine, CServerBrowser &Browser)
	{
		if(m_Cancelled)
		{
			if(m_FileStarted && !m_pFile->Finished())
				return std::nullopt;
			return FAILED;
		}
		if(m_pParse)
		{
			if(!m_pParse->Finished())
				return std::nullopt;
			const auto pParse = std::move(m_pParse);
			if(pParse->State() != IJob::STATE_DONE || !pParse->m_Ready || (m_pFile && m_pFile->m_pResponse->IsAbortRequested()))
				return FAILED;
			m_Document = std::move(pParse->m_Document);
			m_Unchanged = pParse->m_Unchanged;
			if(!m_Unchanged && m_pOther == Other(Browser))
			{
				m_pUpdate = NewUpdate(Browser);
				m_pUpdate->Prepare(&pParse->m_Data);
			}
		}

		if(m_Cancelled)
			return FAILED;
		if(m_FileStarted)
		{
			if(!m_pFile->Finished())
				return std::nullopt;
			if(!m_pFile->Committed())
				return FAILED;
		}
		if(!m_Unchanged && m_pOther != Other(Browser))
		{
			// 另一份文档先发布时，重用解析结果重新合并。已提交的文件不能再提交一次。
			if(!QueueParse(Engine, Browser))
				return FAILED;
			return std::nullopt;
		}
		if(m_pFile && !m_FileStarted)
		{
			if(!QueueFile(Engine))
				return FAILED;
			if(!m_pFile->Finished())
				return std::nullopt;
			if(!m_pFile->Committed())
				return FAILED;
		}
		if(m_Unchanged)
		{
			if(!m_Custom && Browser.m_DDNetInfoSha256 != m_Document.m_Digest)
			{
				// 恢复网络期间可能重新载入了别的本地版本，重新读取最终文件也走后台。
				if(!Browser.m_pStorage || !QueueParse(Engine, Browser, {}, Browser.m_pStorage))
					return FAILED;
				return std::nullopt;
			}
			return SInfoResult{m_Custom ? Browser.m_CustomInfo.m_pInfo.get() : Browser.m_pDDNetInfo.get(), false};
		}

		if(!m_pUpdate->Current())
		{
			auto pLatest = NewUpdate(Browser);
			pLatest->Rebind(*m_pUpdate);
			m_pUpdate = std::move(pLatest);
		}
		if(m_Cancelled)
			return FAILED;
		m_pUpdate->Commit();
		if(m_Custom)
		{
			Browser.m_CustomInfo = std::move(m_Document);
			return SInfoResult{Browser.m_CustomInfo.m_pInfo.get(), true};
		}
		Browser.m_pDDNetInfo = std::move(m_Document.m_pInfo);
		Browser.m_DDNetInfoSha256 = m_Document.m_Digest;
		return SInfoResult{Browser.m_pDDNetInfo.get(), true};
	}
};

bool CServerBrowser::BeginInfoUpdate(IEngine &Engine, const std::shared_ptr<IHttpRequest> &pResponse, bool Custom, FCustomInfoReader Read, const CCompletionSignal &Signal)
{
	auto &pCurrent = Custom ? m_pCustomInfoDownload : m_pInfoDownload;
	if(pCurrent || (!Custom && !pResponse) || (pResponse && pResponse->State() != EHttpState::DONE) || (Custom && pResponse && !Read))
		return false;

	std::shared_ptr<CInfoDownload> pDownload;
	try
	{
		pDownload = std::make_shared<CInfoDownload>(Custom, Signal, pResponse);
		if(!pDownload->Start(Engine, *this, std::move(Read)))
			return false;
		pCurrent = std::move(pDownload);
		return true;
	}
	catch(...)
	{
		if(pResponse && !pDownload)
		{
			CHttpResponseValidation Discard(*pResponse);
		}
		log_error("serverbrowser", "failed to queue community info");
		return false;
	}
}

std::optional<CServerBrowser::SInfoResult> CServerBrowser::PollInfoUpdate(IEngine &Engine, std::shared_ptr<CInfoDownload> &pCurrent)
{
	const auto pDownload = pCurrent;
	if(!pDownload)
		return std::nullopt;
	try
	{
		auto Result = pDownload->Poll(Engine, *this);
		if(Result && pDownload == pCurrent)
			pCurrent.reset();
		return Result;
	}
	catch(...)
	{
		if(pDownload == pCurrent)
			pCurrent.reset();
		log_error("serverbrowser", "failed to publish community info; retaining previous info and communities");
		return SInfoResult{nullptr, false};
	}
}

bool CServerBrowser::BeginDDNetInfoUpdate(IEngine &Engine, const std::shared_ptr<IHttpRequest> &pResponse)
{
	return BeginInfoUpdate(Engine, pResponse, false, {}, {});
}

std::optional<CServerBrowser::SInfoResult> CServerBrowser::PollDDNetInfoUpdate(IEngine &Engine)
{
	return PollInfoUpdate(Engine, m_pInfoDownload);
}

bool CServerBrowser::BeginCustomInfoUpdate(IEngine &Engine, FCustomInfoReader Read, const std::shared_ptr<IHttpRequest> &pResponse, const CCompletionSignal &Signal)
{
	return BeginInfoUpdate(Engine, pResponse, true, std::move(Read), Signal);
}

std::optional<CServerBrowser::SInfoResult> CServerBrowser::PollCustomInfoUpdate(IEngine &Engine)
{
	return PollInfoUpdate(Engine, m_pCustomInfoDownload);
}

void CServerBrowser::CancelCustomInfoUpdate()
{
	if(m_pCustomInfoDownload && m_pCustomInfoDownload->Cancel())
		m_pCustomInfoDownload.reset();
}

void CServerBrowser::ClearCustomInfo()
{
	// 移除来源不能因任务池拒绝而失效。保留原来的失败重试路径。
	SetCustomCommunitiesSource(nullptr);
	LoadDDNetServers();
}

bool CServerBrowser::LoadDDNetServers()
{
	++m_CommunityRevision;
	try
	{
		CCommunityUpdate Update(*this, m_pDDNetInfo.get(), m_CustomInfo.m_pInfo.get(), m_DDNetInfoSha256, false);
		Update.Prepare();
		Update.Commit();
		return true;
	}
	catch(...)
	{
		if(!m_CommunityUpdateFailed)
			log_error("serverbrowser", "failed to reload communities; retaining previous state and retrying");
		m_CommunityUpdateFailed = true;
		const int64_t Now = UpdateNow();
		m_CommunityUpdateRetryAt = Now + std::min<int64_t>(time_freq(), INT64_MAX - Now);
		return false;
	}
}

bool CServerBrowser::ParseCommunityServers(CCommunity *pCommunity, const json_value &Servers)
{
	for(unsigned ServerIndex = 0; ServerIndex < Servers.u.array.length; ++ServerIndex)
	{
		// pServer - { name, flagId, servers }
		const json_value &Server = Servers[ServerIndex];
		if(Server.type != json_object)
		{
			log_error("serverbrowser", "invalid server (ServerIndex=%u)", ServerIndex);
			return false;
		}

		const json_value &Name = Server["name"];
		const json_value &FlagId = Server["flagId"];
		const json_value &Types = Server["servers"];
		if(Name.type != json_string || FlagId.type != json_integer || Types.type != json_object)
		{
			log_error("serverbrowser", "invalid server attribute (ServerIndex=%u)", ServerIndex);
			return false;
		}
		// communities JSON 由第三方维护，超范围 flagId 会在浏览器渲染国家过滤器时
		// 触发 CCountryFlags::GetByCountryCode 的 dbg_assert（Invalid CountryCode）。
		// 国家码是 ISO 3166-1 数值码，只有 -1（默认旗）允许落在负数侧。
		if(!in_range(FlagId.u.integer, (int64_t)CountryCode::MINIMUM, (int64_t)CountryCode::MAXIMUM))
		{
			log_error("serverbrowser", "community country flagId out of range (ServerIndex=%u, flagId=%" PRId64 "), skipping country '%s'",
				ServerIndex, FlagId.u.integer, Name.u.string.ptr);
			continue;
		}
		if(Types.u.object.length == 0)
			continue;

		if(str_has_cc(Name.u.string.ptr))
		{
			log_error("serverbrowser", "invalid community country name (ServerIndex=%u)", ServerIndex);
			return false;
		}
		pCommunity->m_vCountries.emplace_back(Name.u.string.ptr, FlagId.u.integer);
		CCommunityCountry *pCountry = &pCommunity->m_vCountries.back();

		for(unsigned TypeIndex = 0; TypeIndex < Types.u.object.length; ++TypeIndex)
		{
			const json_value &Addresses = *Types.u.object.values[TypeIndex].value;
			if(Addresses.type != json_array)
			{
				log_error("serverbrowser", "invalid addresses (ServerIndex=%u, TypeIndex=%u)", ServerIndex, TypeIndex);
				return false;
			}
			if(Addresses.u.array.length == 0)
				continue;

			const char *pTypeName = Types.u.object.values[TypeIndex].name;

			// add type if it doesn't exist already
			const auto CommunityType = std::find_if(pCommunity->m_vTypes.begin(), pCommunity->m_vTypes.end(), [pTypeName](const auto &Elem) {
				return str_comp(Elem.Name(), pTypeName) == 0;
			});
			if(CommunityType == pCommunity->m_vTypes.end())
			{
				pCommunity->m_vTypes.emplace_back(pTypeName);
			}

			// add addresses
			for(unsigned AddressIndex = 0; AddressIndex < Addresses.u.array.length; ++AddressIndex)
			{
				const json_value &Address = Addresses[AddressIndex];
				if(Address.type != json_string)
				{
					log_error("serverbrowser", "invalid address (ServerIndex=%u, TypeIndex=%u, AddressIndex=%u)", ServerIndex, TypeIndex, AddressIndex);
					return false;
				}
				NETADDR NetAddr;
				if(net_addr_from_str(&NetAddr, Address.u.string.ptr))
				{
					log_error("serverbrowser", "invalid address (ServerIndex=%u, TypeIndex=%u, AddressIndex=%u)", ServerIndex, TypeIndex, AddressIndex);
					continue;
				}
				pCountry->m_vServers.emplace_back(NetAddr, pTypeName);
			}
		}
	}
	return true;
}

bool CServerBrowser::ParseCommunityFinishes(CCommunity *pCommunity, const json_value &Finishes)
{
	for(unsigned FinishIndex = 0; FinishIndex < Finishes.u.array.length; ++FinishIndex)
	{
		const json_value &Finish = Finishes[FinishIndex];
		if(Finish.type != json_string)
		{
			log_error("serverbrowser", "invalid rank (FinishIndex=%u)", FinishIndex);
			return false;
		}
		pCommunity->m_FinishedMaps.emplace((const char *)Finish);
	}
	return true;
}

void CServerBrowser::CCommunityData::Add(const json_value *pInfo, std::span<json_value *const> vpCommunities)
{
	// 主线程回调可以追加或移除社区，不能再发布按旧地址表求出的变更。
	m_RowRevision.reset();
	m_vChanges.clear();
	for(unsigned CommunityIndex = 0; CommunityIndex < vpCommunities.size(); ++CommunityIndex)
	{
		const json_value &Community = *vpCommunities[CommunityIndex];
		if(Community.type != json_object)
		{
			log_error("serverbrowser", "invalid community (CommunityIndex=%d)", (int)CommunityIndex);
			continue;
		}
		const json_value &Id = Community["id"];
		if(Id.type != json_string)
		{
			log_error("serverbrowser", "invalid community id (CommunityIndex=%d)", (int)CommunityIndex);
			continue;
		}
		const json_value &Icon = Community["icon"];
		const json_value &IconSha256 = Icon["sha256"];
		const json_value &IconUrl = Icon["url"];
		const json_value &Name = Community["name"];
		const json_value HasFinishes = Community["has_finishes"];
		const json_value *pFinishes = &Community["finishes"];
		const json_value *pServers = &Community["servers"];
		// We accidentally set finishes/servers to be part of icon in
		// the past, so support that, too. Can be removed once we make
		// a breaking change to the whole thing, necessitating a new
		// endpoint.
		if(pFinishes->type == json_none)
		{
			pFinishes = &Icon["finishes"];
		}
		if(pServers->type == json_none)
		{
			pServers = &Icon["servers"];
		}
		// Backward compatibility.
		if(pFinishes->type == json_none)
		{
			if(str_comp(Id, COMMUNITY_DDNET) == 0 && pInfo != nullptr)
			{
				pFinishes = &(*pInfo)["maps"];
			}
		}
		if(pServers->type == json_none)
		{
			if(str_comp(Id, COMMUNITY_DDNET) == 0 && pInfo != nullptr)
			{
				pServers = &(*pInfo)["servers"];
			}
			else if(str_comp(Id, "kog") == 0 && pInfo != nullptr)
			{
				pServers = &(*pInfo)["servers-kog"];
			}
		}
		if(false ||
			Icon.type != json_object ||
			IconSha256.type != json_string ||
			IconUrl.type != json_string ||
			Name.type != json_string ||
			HasFinishes.type != json_boolean ||
			(pFinishes->type != json_array && pFinishes->type != json_none) ||
			pServers->type != json_array)
		{
			log_error("serverbrowser", "invalid community attribute (CommunityId=%s)", (const char *)Id);
			continue;
		}
		SHA256_DIGEST ParsedIconSha256;
		if(sha256_from_str(&ParsedIconSha256, IconSha256) != 0)
		{
			log_error("serverbrowser", "invalid community icon sha256 (CommunityId=%s)", (const char *)Id);
			continue;
		}
		CCommunity NewCommunity(Id, Name, ParsedIconSha256, IconUrl);
		if(!ParseCommunityServers(&NewCommunity, *pServers))
		{
			log_error("serverbrowser", "invalid community servers (CommunityId=%s)", NewCommunity.Id());
			continue;
		}
		NewCommunity.m_HasFinishes = HasFinishes;
		if(NewCommunity.m_HasFinishes && pFinishes->type == json_array && !ParseCommunityFinishes(&NewCommunity, *pFinishes))
		{
			log_error("serverbrowser", "invalid community finishes (CommunityId=%s)", NewCommunity.Id());
			continue;
		}

		// 官方 info 与自定义社区源可能包含同一 id（例如 away）。保留先出现的条目，
		// 把后者的国家和服务器并入，避免筛选列表出现重复社区并丢失服务器归属。
		CCommunity *pExisting = m_Communities.Find(NewCommunity.Id());
		if(pExisting)
		{
			for(const auto &Country : NewCommunity.Countries())
			{
				const auto ExistingCountry = std::find_if(pExisting->m_vCountries.begin(), pExisting->m_vCountries.end(), [&](const auto &Elem) {
					return str_comp(Elem.Name(), Country.Name()) == 0;
				});
				if(ExistingCountry == pExisting->m_vCountries.end())
					pExisting->m_vCountries.push_back(Country);
				else
					ExistingCountry->m_vServers.insert(ExistingCountry->m_vServers.end(), Country.Servers().begin(), Country.Servers().end());
			}
			for(const auto &Type : NewCommunity.Types())
			{
				if(!pExisting->HasType(Type.Name()))
					pExisting->m_vTypes.push_back(Type);
			}
			if(NewCommunity.m_HasFinishes)
			{
				pExisting->m_HasFinishes = true;
				pExisting->m_FinishedMaps.insert(NewCommunity.m_FinishedMaps.begin(), NewCommunity.m_FinishedMaps.end());
			}
		}

		for(const auto &Country : NewCommunity.Countries())
		{
			for(const auto &Server : Country.Servers())
			{
				m_CommunityServersByAddr.emplace(CommunityAddressKey(Server.Address()), CCommunityServer(NewCommunity.Id(), Country.Name(), Server.TypeName()));
			}
		}
		if(!pExisting)
			m_Communities.Append(std::move(NewCommunity));
	}
}

void CServerBrowser::CCommunityUpdate::Prepare(CCommunityData *pPrepared)
{
	if(m_HasOverride)
	{
		// 本地回调可能借用主线程对象，不能随文档交给后台任务。
		const auto Official = CCommunityData::Official(m_pInfo);
		std::vector<json_value *> vCombined;
		if(!Official.empty())
			vCombined.assign(Official.begin(), Official.end());
		const auto Override = m_Browser.m_CustomCommunitiesFunction;
		Override(vCombined);
		std::span<json_value *const> Communities = vCombined;
		if(pPrepared && !m_pCustomInfo && Communities.size() >= Official.size() &&
			(Official.empty() || std::equal(Official.begin(), Official.end(), Communities.begin())))
		{
			m_Data.Swap(*pPrepared);
			Communities = Communities.subspan(Official.size());
		}
		m_Data.Add(m_pInfo, Communities);
	}
	else if(pPrepared)
	{
		m_Data.Swap(*pPrepared);
	}
	else
	{
		m_Data.Add(m_pInfo, CCommunityData::Official(m_pInfo));
		m_Data.Add(m_pInfo, CCommunityData::Official(m_pCustomInfo));
	}

	// Add default none community
	{
		CCommunity NoneCommunity(COMMUNITY_NONE, "None", std::nullopt, "");
		NoneCommunity.m_vCountries.emplace_back(COMMUNITY_COUNTRY_NONE, -1);
		NoneCommunity.m_vTypes.emplace_back(COMMUNITY_TYPE_NONE);
		m_Data.m_Communities.Append(std::move(NoneCommunity));
	}
	BindRows();
}

bool CServerBrowser::CCommunityUpdate::CanReuseRows() const
{
	return m_ServerlistType == m_Inputs.m_Type && (m_ServerlistType == TYPE_INTERNET || m_ServerlistType == TYPE_FAVORITES) &&
	       !m_Browser.m_NeedResort && !m_Browser.m_SortUpdateFailed && m_Browser.CanReuseFilter() &&
	       m_Browser.m_FavoritesRevision != 0 && m_Browser.m_FavoritesRevision == m_Browser.m_pFavorites->Revision();
}

bool CServerBrowser::CCommunityUpdate::ReuseRows()
{
	// 新闻、图标、未在线服务器的资料更新不要求重新筛选和排序整张列表。
	if(!m_Data.m_vChanges.empty() || !m_vLatencies.empty() || m_Excluded.Revision() != m_Inputs.m_Excluded || !CanReuseRows())
		return false;

	auto &Next = m_Data.m_Communities;
	const auto &Current = m_Browser.m_Communities;
	// 重名时人数归属取决于先后顺序，沿用完整筛选逻辑。
	if(Current.m_vEntries.empty() || Current.m_ById.size() != Current.m_vEntries.size() || Next.m_ById.size() != Next.m_vEntries.size())
		return false;
	for(auto &Community : Next.m_vEntries)
	{
		if(const auto *pOld = Current.Find(Community.Id()))
			Community.m_NumPlayers = pOld->NumPlayers();
	}
	m_vDocumentOrder = SortCommunities(Next);
	return true;
}

void CServerBrowser::CCommunityUpdate::BindRows()
{
	if(!m_Inputs.m_PreserveFilters)
	{
		m_Favorites.Clean(m_Data.m_Communities.Entries());
		m_Excluded.Clean(m_Data.m_Communities.Entries());
		m_Countries.Clean(m_Data.m_Communities.Entries());
		m_Types.Clean(m_Data.m_Communities.Entries());
	}
	if(m_ServerlistType >= TYPE_FAVORITE_COMMUNITY_1 && m_ServerlistType <= TYPE_FAVORITE_COMMUNITY_5 &&
		static_cast<size_t>(m_ServerlistType - TYPE_FAVORITE_COMMUNITY_1) >= CollectFavorites(m_Data.m_Communities, m_Favorites).size())
		m_ServerlistType = TYPE_INTERNET;

	if(m_ReloadLocation)
	{
		m_OwnLocation = CServerInfo::LOC_UNKNOWN;
		if(m_pInfo)
		{
			const auto &Location = (*m_pInfo)["location"];
			if(Location.type != json_string || CServerInfo::ParseLocation(&m_OwnLocation, Location))
				log_error("serverbrowser", "invalid location");
		}
	}
	const int PreviousLocation = m_Inputs.m_Location;
	const int OwnLocation = m_Inputs.m_AutoLocation ? m_OwnLocation : PreviousLocation;
	m_Data.CheckRows(m_Browser);
	if(PreviousLocation != OwnLocation)
	{
		m_PingValuesRevision = m_Browser.m_FriendListRevision;
		m_vLatencies.reserve(m_Browser.m_vpServerlist.size());
		for(const auto *pEntry : m_Browser.m_vpServerlist)
			m_vLatencies.push_back(ReadServerLatency(*m_Browser.m_pPingCache, pEntry->m_Info, OwnLocation));
	}
	m_ReuseRows = ReuseRows();
	m_Cache.Prepare(CollectCurrentCommunities(m_Data.m_Communities, m_ServerlistType, m_Favorites, m_Excluded),
		m_InfoSha256, m_ServerlistType, HashCurrentCommunities(m_Data.m_Communities, m_ServerlistType, m_Favorites, m_Excluded));
}

void CServerBrowser::UpdateServerFilteredPlayers(CServerInfo *pInfo) const
{
	pInfo->m_NumFilteredPlayers = CServerBrowserFilterCache::CountPlayers(*pInfo, g_Config.m_BrFilterSpectators != 0, g_Config.m_BrFilterConnectingPlayers != 0);
}

void CServerBrowser::UpdateServerFriends(CServerInfo *pInfo) const
{
	pInfo->m_FriendState = IFriends::FRIEND_NO;
	pInfo->m_FriendNum = 0;
	for(auto &Client : pInfo->m_vClients)
	{
		Client.m_FriendState = m_pFriends->GetFriendState(Client.m_aName, Client.m_aClan);
		pInfo->m_FriendState = std::max(pInfo->m_FriendState, Client.m_FriendState);
		if(Client.m_FriendState != IFriends::FRIEND_NO)
			++pInfo->m_FriendNum;
	}
}

void CServerBrowser::UpdateServerCommunity(CServerInfo *pInfo) const
{
	SetCommunityInfo(*pInfo, FindCommunityServer({pInfo->m_aAddresses, static_cast<size_t>(pInfo->m_NumAddresses)}, m_CommunityServersByAddr));
}

void CServerBrowser::UpdateServerRank(CServerInfo *pInfo) const
{
	pInfo->m_HasRank = CommunityRank(m_Communities, pInfo->m_aCommunityId, pInfo->m_aMap);
}

void CServerBrowser::UpdateServerLatency(CServerInfo *pInfo, int OwnLocation) const
{
	ReadServerLatency(*m_pPingCache, *pInfo, OwnLocation).Publish(*pInfo);
}

int CServerBrowser::DetermineOwnLocation() const
{
	if(str_comp(g_Config.m_BrLocation, "auto") == 0)
	{
		return m_OwnLocation;
	}

	int OwnLocation;
	if(CServerInfo::ParseLocation(&OwnLocation, g_Config.m_BrLocation))
	{
		log_error("serverbrowser", "Cannot parse br_location: '%s'", g_Config.m_BrLocation);
	}
	return OwnLocation;
}

const char *CServerBrowser::GetTutorialServer()
{
	const CCommunity *pCommunity = Community(COMMUNITY_DDNET);
	if(pCommunity == nullptr)
		return nullptr;

	const char *pBestAddr = nullptr;
	int BestLatency = std::numeric_limits<int>::max();
	for(const auto &Country : pCommunity->Countries())
	{
		for(const auto &Server : Country.Servers())
		{
			if(str_comp(Server.TypeName(), "Tutorial") != 0)
				continue;
			const CServerEntry *pEntry = Find(Server.Address());
			if(!pEntry)
				continue;
			if(pEntry->m_Info.m_NumPlayers > pEntry->m_Info.m_MaxPlayers - 10)
				continue;
			if(pEntry->m_Info.m_Latency >= BestLatency)
				continue;
			BestLatency = pEntry->m_Info.m_Latency;
			pBestAddr = pEntry->m_Info.m_aAddress;
		}
	}
	return pBestAddr;
}

bool CServerBrowser::IsRefreshing() const
{
	return m_pFirstReqServer != nullptr;
}

bool CServerBrowser::AwaitingUdpReplies(int64_t Now) const
{
	// 局域网没有逐条请求队列。仅在广播请求的有效期内让回复提前唤醒，不限制迟到结果的处理。
	return m_pFirstReqServer != nullptr ||
	       (m_ServerlistType == TYPE_LAN && m_BroadcastTime > 0 && Now - m_BroadcastTime < time_freq() * NET_TOKENCACHE_PACKETEXPIRY);
}

bool CServerBrowser::IsGettingServerlist() const
{
	return m_pHttp->IsRefreshing();
}

bool CServerBrowser::IsServerlistError() const
{
	return m_HttpUpdateFailed || m_SortUpdateFailed || m_CommunityUpdateFailed || m_CommunityCache.m_UpdateFailed || m_pHttp->IsError();
}

bool CServerBrowser::IsServerlistStale() const
{
	return m_pHttp->IsStale();
}

int CServerBrowser::LoadingProgression() const
{
	if(m_vpServerlist.empty())
		return 0;

	int Servers = m_vpServerlist.size();
	int Loaded = m_vpServerlist.size() - m_NumRequests;
	return 100.0f * Loaded / Servers;
}

void CCommunity::Swap(CCommunity &Other) noexcept
{
	std::swap(m_aId, Other.m_aId);
	std::swap(m_aName, Other.m_aName);
	std::swap(m_IconSha256, Other.m_IconSha256);
	std::swap(m_aIconUrl, Other.m_aIconUrl);
	m_vCountries.swap(Other.m_vCountries);
	m_vTypes.swap(Other.m_vTypes);
	std::swap(m_NumPlayers, Other.m_NumPlayers);
	std::swap(m_HasFinishes, Other.m_HasFinishes);
	m_FinishedMaps.swap(Other.m_FinishedMaps);
}

bool CCommunity::HasCountry(const char *pCountryName) const
{
	return std::find_if(Countries().begin(), Countries().end(), [pCountryName](const auto &Elem) {
		return str_comp(Elem.Name(), pCountryName) == 0;
	}) != Countries().end();
}

bool CCommunity::HasType(const char *pTypeName) const
{
	return std::find_if(Types().begin(), Types().end(), [pTypeName](const auto &Elem) {
		return str_comp(Elem.Name(), pTypeName) == 0;
	}) != Types().end();
}

CServerInfo::ERankState CCommunity::HasRank(const char *pMap) const
{
	if(!HasRanks())
		return CServerInfo::RANK_UNAVAILABLE;
	const CCommunityMap Needle(pMap);
	return !m_FinishedMaps.contains(Needle) ? CServerInfo::RANK_UNRANKED : CServerInfo::RANK_RANKED;
}

const std::vector<CCommunity> &CServerBrowser::Communities() const
{
	return m_Communities.Entries();
}

const CCommunity *CServerBrowser::Community(const char *pCommunityId) const
{
	return m_Communities.Find(pCommunityId);
}

std::vector<const CCommunity *> CServerBrowser::SelectedCommunities() const
{
	return CollectCurrentCommunities(m_Communities, TYPE_INTERNET, m_FavoriteCommunitiesFilter, m_CommunitiesFilter);
}

std::vector<const CCommunity *> CServerBrowser::FavoriteCommunities() const
{
	return CollectFavorites(m_Communities, m_FavoriteCommunitiesFilter);
}

std::vector<const CCommunity *> CServerBrowser::CurrentCommunities() const
{
	return CollectCurrentCommunities(m_Communities, m_ServerlistType, m_FavoriteCommunitiesFilter, m_CommunitiesFilter);
}

unsigned CServerBrowser::CurrentCommunitiesHash() const
{
	// 社区整体发布时交换筛选表会推进修订；按在线人数交换槽位时另行作废顺序。
	const uint64_t Favorites = m_FavoriteCommunitiesFilter.Revision();
	const uint64_t Excluded = m_CommunitiesFilter.Revision();
	if(m_CurrentCommunityHash.m_Type != m_ServerlistType || m_CurrentCommunityHash.m_Favorites != Favorites || m_CurrentCommunityHash.m_Excluded != Excluded)
		m_CurrentCommunityHash = {m_ServerlistType, Favorites, Excluded, HashCurrentCommunities(m_Communities, m_ServerlistType, m_FavoriteCommunitiesFilter, m_CommunitiesFilter)};
	return m_CurrentCommunityHash.m_Value;
}

void CCommunityCache::Swap(CCommunityCache &Other) noexcept
{
	++m_Revision;
	++Other.m_Revision;
	std::swap(m_InfoSha256, Other.m_InfoSha256);
	std::swap(m_LastType, Other.m_LastType);
	std::swap(m_SelectedCommunitiesHash, Other.m_SelectedCommunitiesHash);
	std::swap(m_UpdateFailed, Other.m_UpdateFailed);
	m_vpSelectedCommunities.swap(Other.m_vpSelectedCommunities);
	m_vpSelectableCountries.swap(Other.m_vpSelectableCountries);
	m_vpSelectableTypes.swap(Other.m_vpSelectableTypes);
	std::swap(m_AnyRanksAvailable, Other.m_AnyRanksAvailable);
	std::swap(m_CountryTypesFilterAvailable, Other.m_CountryTypesFilterAvailable);
	std::swap(m_aCountryTypeFilterKey, Other.m_aCountryTypeFilterKey);
}

void CCommunityCache::Prepare(std::vector<const CCommunity *> vpSelected, std::optional<SHA256_DIGEST> InfoSha256, int Type, unsigned CommunitiesHash)
{
	m_vpSelectedCommunities = std::move(vpSelected);
	m_InfoSha256 = InfoSha256;
	m_LastType = Type;
	m_SelectedCommunitiesHash = CommunitiesHash;
	m_vpSelectableCountries.clear();
	m_vpSelectableTypes.clear();
	for(const CCommunity *pCommunity : m_vpSelectedCommunities)
	{
		for(const auto &Country : pCommunity->Countries())
		{
			const auto ExistingCountry = std::find_if(m_vpSelectableCountries.begin(), m_vpSelectableCountries.end(), [&](const CCommunityCountry *pOther) {
				return str_comp(Country.Name(), pOther->Name()) == 0 && Country.FlagId() == pOther->FlagId();
			});
			if(ExistingCountry == m_vpSelectableCountries.end())
			{
				m_vpSelectableCountries.push_back(&Country);
			}
		}
		for(const auto &CommunityType : pCommunity->Types())
		{
			const auto ExistingType = std::find_if(m_vpSelectableTypes.begin(), m_vpSelectableTypes.end(), [&](const CCommunityType *pOther) {
				return str_comp(CommunityType.Name(), pOther->Name()) == 0;
			});
			if(ExistingType == m_vpSelectableTypes.end())
			{
				m_vpSelectableTypes.push_back(&CommunityType);
			}
		}
	}

	m_AnyRanksAvailable = std::any_of(m_vpSelectedCommunities.begin(), m_vpSelectedCommunities.end(), [](const CCommunity *pCommunity) {
		return pCommunity->HasRanks();
	});

	// Country/type filters not shown if there are no countries and types, or if only the none-community is selected
	m_CountryTypesFilterAvailable = (!m_vpSelectableCountries.empty() || !m_vpSelectableTypes.empty()) &&
					(m_vpSelectedCommunities.size() != 1 || str_comp(m_vpSelectedCommunities[0]->Id(), IServerBrowser::COMMUNITY_NONE) != 0);

	if(Type >= IServerBrowser::TYPE_FAVORITE_COMMUNITY_1 && Type <= IServerBrowser::TYPE_FAVORITE_COMMUNITY_5 && !m_vpSelectedCommunities.empty())
		str_copy(m_aCountryTypeFilterKey, m_vpSelectedCommunities.front()->Id());
	else
		str_copy(m_aCountryTypeFilterKey, IServerBrowser::COMMUNITY_ALL);
}

void CCommunityCache::Update(bool Force)
{
	try
	{
		unsigned CommunitiesHash = m_pServerBrowser->CurrentCommunitiesHash();
		int Type = m_pServerBrowser->GetCurrentType();
		const bool SelectionChanged = m_LastType == Type && m_SelectedCommunitiesHash != CommunitiesHash;
		if(SelectionChanged && Type >= IServerBrowser::TYPE_FAVORITE_COMMUNITY_1 && Type <= IServerBrowser::TYPE_FAVORITE_COMMUNITY_5)
		{
			m_pServerBrowser->Refresh(Type, true);
			// Refresh 中的排序可以作废本缓存，准备时重新读取最终社区顺序与页面。
			CommunitiesHash = m_pServerBrowser->CurrentCommunitiesHash();
			Type = m_pServerBrowser->GetCurrentType();
		}
		if(!Force && !m_UpdateFailed && m_InfoSha256 == m_pServerBrowser->DDNetInfoSha256() &&
			m_LastType == Type && m_SelectedCommunitiesHash == CommunitiesHash)
			return;
		CCommunityCache Prepared(m_pServerBrowser);
		Prepared.Prepare(m_pServerBrowser->CurrentCommunities(), m_pServerBrowser->DDNetInfoSha256(), Type, CommunitiesHash);
		m_pServerBrowser->CleanFilters();
		Swap(Prepared);
	}
	catch(...)
	{
		if(!m_UpdateFailed)
			log_error("serverbrowser", "failed to rebuild community cache; retaining previous state and retrying");
		m_UpdateFailed = true;
	}
}

void CFavoriteCommunityFilterList::Add(const char *pCommunityId)
{
	// 重新收藏会排到最后。参数可能来自 Entries，移动槽位前先保存原 ID。
	const CCommunityId Id(pCommunityId);
	const auto Existing = std::find(m_vEntries.begin(), m_vEntries.end(), Id);
	if(Existing != m_vEntries.end())
	{
		if(Existing + 1 == m_vEntries.end())
			return;
		m_vEntries.erase(Existing);
	}

	// Ensure maximum number of favorite communities, by removing the least-recently
	// added community from the beginning, when the maximum number of favorite
	// communities has been reached.
	constexpr size_t MaxFavoriteCommunities = IServerBrowser::TYPE_FAVORITE_COMMUNITY_5 - IServerBrowser::TYPE_FAVORITE_COMMUNITY_1 + 1;
	if(m_vEntries.size() >= MaxFavoriteCommunities)
	{
		dbg_assert(m_vEntries.size() == MaxFavoriteCommunities, "Maximum number of communities can never be exceeded");
		m_vEntries.erase(m_vEntries.begin());
	}
	m_vEntries.push_back(Id);
	++m_Revision;
}

void CFavoriteCommunityFilterList::Remove(const char *pCommunityId)
{
	auto FoundCommunity = std::find(m_vEntries.begin(), m_vEntries.end(), CCommunityId(pCommunityId));
	if(FoundCommunity != m_vEntries.end())
	{
		m_vEntries.erase(FoundCommunity);
		++m_Revision;
	}
}

void CFavoriteCommunityFilterList::Clear()
{
	if(!m_vEntries.empty())
		++m_Revision;
	m_vEntries.clear();
}

bool CFavoriteCommunityFilterList::Filtered(const char *pCommunityId) const
{
	return std::find(m_vEntries.begin(), m_vEntries.end(), CCommunityId(pCommunityId)) != m_vEntries.end();
}

bool CFavoriteCommunityFilterList::Empty() const
{
	return m_vEntries.empty();
}

void CFavoriteCommunityFilterList::Clean(const std::vector<CCommunity> &vAllowedCommunities)
{
	auto It = std::remove_if(m_vEntries.begin(), m_vEntries.end(), [&](const auto &Community) {
		return std::find_if(vAllowedCommunities.begin(), vAllowedCommunities.end(), [&](const CCommunity &AllowedCommunity) {
			return str_comp(Community.Id(), AllowedCommunity.Id()) == 0;
		}) == vAllowedCommunities.end();
	});
	if(It != m_vEntries.end())
	{
		m_vEntries.erase(It, m_vEntries.end());
		++m_Revision;
	}
}

void CFavoriteCommunityFilterList::Save(IConfigManager *pConfigManager) const
{
	char aBuf[32 + CServerInfo::MAX_COMMUNITY_ID_LENGTH];
	for(const auto &FavoriteCommunity : m_vEntries)
	{
		str_copy(aBuf, "add_favorite_community \"");
		str_append(aBuf, FavoriteCommunity.Id());
		str_append(aBuf, "\"");
		pConfigManager->WriteLine(aBuf);
	}
}

const std::vector<CCommunityId> &CFavoriteCommunityFilterList::Entries() const
{
	return m_vEntries;
}

template<typename TNamedElement, typename TElementName>
static bool IsSubsetEquals(const std::vector<const TNamedElement *> &vpLeft, const std::set<TElementName> &Right)
{
	return vpLeft.size() <= Right.size() && std::all_of(vpLeft.begin(), vpLeft.end(), [&](const TNamedElement *pElem) {
		return Right.contains(TElementName(pElem->Name()));
	});
}

void CExcludedCommunityFilterList::Add(const char *pCommunityId)
{
	if(m_Entries.emplace(pCommunityId).second)
		++m_Revision;
}

void CExcludedCommunityFilterList::Remove(const char *pCommunityId)
{
	if(m_Entries.erase(CCommunityId(pCommunityId)))
		++m_Revision;
}

void CExcludedCommunityFilterList::Clear()
{
	if(!m_Entries.empty())
		++m_Revision;
	m_Entries.clear();
}

bool CExcludedCommunityFilterList::Filtered(const char *pCommunityId) const
{
	return !m_Entries.empty() && m_Entries.contains(CCommunityId(pCommunityId));
}

bool CExcludedCommunityFilterList::Empty() const
{
	return m_Entries.empty();
}

void CExcludedCommunityFilterList::Clean(const std::vector<CCommunity> &vAllowedCommunities)
{
	const size_t PreviousSize = m_Entries.size();
	for(auto It = m_Entries.begin(); It != m_Entries.end();)
	{
		const bool Found = std::find_if(vAllowedCommunities.begin(), vAllowedCommunities.end(), [&](const CCommunity &AllowedCommunity) {
			return str_comp(It->Id(), AllowedCommunity.Id()) == 0;
		}) != vAllowedCommunities.end();
		if(Found)
		{
			++It;
		}
		else
		{
			It = m_Entries.erase(It);
		}
	}
	// Prevent filter that would exclude all allowed communities
	if(m_Entries.size() == vAllowedCommunities.size())
	{
		m_Entries.clear();
	}
	if(m_Entries.size() != PreviousSize)
		++m_Revision;
}

void CExcludedCommunityFilterList::Save(IConfigManager *pConfigManager) const
{
	char aBuf[32 + CServerInfo::MAX_COMMUNITY_ID_LENGTH];
	for(const auto &ExcludedCommunity : m_Entries)
	{
		str_copy(aBuf, "add_excluded_community \"");
		str_append(aBuf, ExcludedCommunity.Id());
		str_append(aBuf, "\"");
		pConfigManager->WriteLine(aBuf);
	}
}

void CExcludedCommunityCountryFilterList::Add(const char *pCountryName)
{
	++m_Revision;
	m_CheckedRevision.reset();
	// Handle special case that all selectable entries are currently filtered,
	// where adding more entries to the exclusion list would have no effect.
	auto CommunityEntry = m_Entries.find(m_pCommunityCache->CountryTypeFilterKey());
	if(CommunityEntry != m_Entries.end() && IsSubsetEquals(m_pCommunityCache->SelectableCountries(), CommunityEntry->second))
	{
		for(const CCommunityCountry *pSelectableCountry : m_pCommunityCache->SelectableCountries())
		{
			CommunityEntry->second.erase(pSelectableCountry->Name());
		}
	}

	Add(m_pCommunityCache->CountryTypeFilterKey(), pCountryName);
	// 被排除的国家不再是"保留可见"的，避免它之后重新出现时被当成用户特意保留。
	RemoveAllowed(pCountryName);
}

void CExcludedCommunityCountryFilterList::Add(const char *pCommunityId, const char *pCountryName)
{
	++m_Revision;
	m_CheckedRevision.reset();
	CCommunityId CommunityId(pCommunityId);
	if(!m_Entries.contains(CommunityId))
	{
		m_Entries[CommunityId] = {};
	}
	m_Entries[CommunityId].emplace(pCountryName);
}

void CExcludedCommunityCountryFilterList::AddAllowed(const char *pCountryName)
{
	++m_Revision;
	m_CheckedRevision.reset();
	const CCommunityId Key(m_pCommunityCache->CountryTypeFilterKey());
	EnsureAllowedBaseline(Key);
	AddAllowed(Key.Id(), pCountryName);
}

void CExcludedCommunityCountryFilterList::EnsureAllowedBaseline(const CCommunityId &Key)
{
	++m_Revision;
	if(m_AllowedCountries.contains(Key))
		return;

	const auto DeniedEntry = m_Entries.find(Key);
	std::set<CCommunityCountryName> Prepared;
	for(const CCommunityCountry *pCountry : m_pCommunityCache->SelectableCountries())
	{
		if(DeniedEntry == m_Entries.end() || !DeniedEntry->second.contains(CCommunityCountryName(pCountry->Name())))
		{
			Prepared.emplace(pCountry->Name());
		}
	}
	// 构造完成后一次发布，失败时不能留下被当作有效基线的空项。
	m_AllowedCountries.emplace(Key, std::move(Prepared));
}

void CExcludedCommunityCountryFilterList::AddAllowed(const char *pCommunityId, const char *pCountryName)
{
	++m_Revision;
	m_CheckedRevision.reset();
	CCommunityId CommunityId(pCommunityId);
	if(!m_AllowedCountries.contains(CommunityId))
	{
		m_AllowedCountries[CommunityId] = {};
	}
	m_AllowedCountries[CommunityId].emplace(pCountryName);
}

void CExcludedCommunityCountryFilterList::RemoveAllowed(const char *pCountryName)
{
	++m_Revision;
	RemoveAllowed(m_pCommunityCache->CountryTypeFilterKey(), pCountryName);
}

void CExcludedCommunityCountryFilterList::RemoveAllowed(const char *pCommunityId, const char *pCountryName)
{
	++m_Revision;
	m_CheckedRevision.reset();
	auto CommunityEntry = m_AllowedCountries.find(CCommunityId(pCommunityId));
	if(CommunityEntry != m_AllowedCountries.end())
	{
		CommunityEntry->second.erase(pCountryName);
	}
}

bool CExcludedCommunityCountryFilterList::AutoExcludeNewCountries() noexcept
try
{
	if(m_pSelectableRevision && m_CheckedRevision == *m_pSelectableRevision)
		return false;
	const bool Changed = ReconcileCountries();
	if(m_pSelectableRevision)
		m_CheckedRevision = *m_pSelectableRevision;
	return Changed;
}
catch(...)
{
	// 失败不登记此次修订，下一帧继续重试。
	return false;
}

bool CExcludedCommunityCountryFilterList::ReconcileCountries()
{
	const CCommunityId Key(m_pCommunityCache->CountryTypeFilterKey());
	auto DeniedEntry = m_Entries.find(Key);
	if(DeniedEntry == m_Entries.end() || DeniedEntry->second.empty())
		return false; // 未设置国家筛选，没有需要保持的结果

	const auto &vpSelectable = m_pCommunityCache->SelectableCountries();
	const auto &CountryEntries = DeniedEntry->second;
	// 排除名单覆盖了全部可选国家时筛选等价于不过滤（与 Filtered/Empty 的判断一致），
	// 此时用户没有"只看某些国家"的结果需要保持。
	if(std::none_of(vpSelectable.begin(), vpSelectable.end(), [&](const CCommunityCountry *pCountry) {
		   return !CountryEntries.contains(CCommunityCountryName(pCountry->Name()));
	   }))
	{
		return false;
	}

	const bool HadBaseline = m_AllowedCountries.contains(Key);
	// 旧配置或本次会话第一次同步：没有保留基线，无法区分"新出现的国家"和"用户保留的国家"。
	// 按当前可见的国家建立基线，本次不自动排除任何国家，用户已有的结果原样保留。
	EnsureAllowedBaseline(Key);
	if(!HadBaseline)
		return false;

	const auto &AllowedCountries = m_AllowedCountries.find(Key)->second;
	std::set<CCommunityCountryName> Prepared;
	bool Changed = false;
	for(const CCommunityCountry *pCountry : vpSelectable)
	{
		if(str_comp(pCountry->Name(), IServerBrowser::COMMUNITY_COUNTRY_NONE) == 0)
		{
			// 与筛选网格一致：未分类(none) 不参与排除。
			continue;
		}
		if(CountryEntries.contains(CCommunityCountryName(pCountry->Name())) || AllowedCountries.contains(CCommunityCountryName(pCountry->Name())))
			continue;
		// 无新增国家时不复制；有变化时先完整准备，避免异常只排除一部分新国家。
		if(!Changed)
			Prepared = CountryEntries;
		Prepared.emplace(pCountry->Name());
		Changed = true;
	}
	if(Changed)
	{
		++m_Revision;
		DeniedEntry->second.swap(Prepared);
	}
	return Changed;
}

void CExcludedCommunityCountryFilterList::Remove(const char *pCountryName)
{
	++m_Revision;
	Remove(m_pCommunityCache->CountryTypeFilterKey(), pCountryName);
	// 用户显式让这个国家可见，之后新国家出现时不能把它一并排除。
	AddAllowed(pCountryName);
}

void CExcludedCommunityCountryFilterList::Remove(const char *pCommunityId, const char *pCountryName)
{
	++m_Revision;
	m_CheckedRevision.reset();
	auto CommunityEntry = m_Entries.find(CCommunityId(pCommunityId));
	if(CommunityEntry != m_Entries.end())
	{
		CommunityEntry->second.erase(pCountryName);
	}
}

void CExcludedCommunityCountryFilterList::Clear()
{
	++m_Revision;
	m_CheckedRevision.reset();
	auto CommunityEntry = m_Entries.find(m_pCommunityCache->CountryTypeFilterKey());
	if(CommunityEntry != m_Entries.end())
	{
		CommunityEntry->second.clear();
	}
	// 筛选被清空后没有需要保持的结果，丢弃保留基线，下次设置筛选时按当时状态重建。
	m_AllowedCountries.erase(CCommunityId(m_pCommunityCache->CountryTypeFilterKey()));
}

const std::set<CCommunityCountryName> *CExcludedCommunityCountryFilterList::ActiveExclusions() const
{
	const auto Entry = m_Entries.find(CCommunityId(m_pCommunityCache->CountryTypeFilterKey()));
	if(Entry == m_Entries.end() || Entry->second.empty() || IsSubsetEquals(m_pCommunityCache->SelectableCountries(), Entry->second))
		return nullptr;
	return &Entry->second;
}

bool CExcludedCommunityCountryFilterList::Filtered(const char *pCountryName) const
{
	const auto *pEntries = ActiveExclusions();
	return pEntries && pEntries->contains(CCommunityCountryName(pCountryName));
}

bool CExcludedCommunityCountryFilterList::Empty() const
{
	return ActiveExclusions() == nullptr;
}

void CExcludedCommunityCountryFilterList::Clean(const std::vector<CCommunity> &vAllowedCommunities)
{
	++m_Revision;
	std::set<CCommunityId> ExistingCommunityIds;
	for(const CCommunity &AllowedCommunity : vAllowedCommunities)
	{
		ExistingCommunityIds.emplace(AllowedCommunity.Id());
	}
	CleanCountries(ExistingCommunityIds);
}

void CExcludedCommunityCountryFilterList::CleanCountries(const std::set<CCommunityId> &vExistingCommunityIds)
{
	++m_Revision;
	m_CheckedRevision.reset();
	// 只清理"社区本身已不存在"的条目。不再因为某个国家暂时不在当前社区列表里就删除它：社区国家
	// 列表由当时的服务器聚合而成，服务器掉线或换位置会让国家临时消失，删掉条目会让用户"只看某国"
	// 的结果永久漂移（该国回来后就再也不会被排除）。
	for(auto It = m_Entries.begin(); It != m_Entries.end();)
	{
		const bool AllEntry = str_comp(It->first.Id(), IServerBrowser::COMMUNITY_ALL) == 0;
		if(AllEntry || vExistingCommunityIds.contains(It->first))
		{
			++It;
		}
		else
		{
			It = m_Entries.erase(It);
		}
	}
	for(auto It = m_AllowedCountries.begin(); It != m_AllowedCountries.end();)
	{
		const bool AllEntry = str_comp(It->first.Id(), IServerBrowser::COMMUNITY_ALL) == 0;
		if(AllEntry || vExistingCommunityIds.contains(It->first))
		{
			++It;
		}
		else
		{
			It = m_AllowedCountries.erase(It);
		}
	}

	// 这里不再做"排除名单覆盖了社区全部国家就清空名单"的处理：Filtered()/Empty() 已经把这种状态
	// 当作"没有筛选"（全部显示）处理，而清空会把用户设置的名单永久丢掉。社区国家列表只是当时
	// 服务器的快照，某个国家临时缺失也会让名单看起来覆盖了全部国家，清空同样会误伤用户设置。
}

void CExcludedCommunityCountryFilterList::Save(IConfigManager *pConfigManager) const
{
	char aBuf[32 + CServerInfo::MAX_COMMUNITY_ID_LENGTH + CServerInfo::MAX_COMMUNITY_COUNTRY_LENGTH];
	for(const auto &[Community, Countries] : m_Entries)
	{
		for(const auto &Country : Countries)
		{
			str_copy(aBuf, "add_excluded_country \"");
			str_append(aBuf, Community.Id());
			str_append(aBuf, "\" \"");
			str_append(aBuf, Country.Name());
			str_append(aBuf, "\"");
			pConfigManager->WriteLine(aBuf);
		}
	}
	// 只持久化仍然生效（排除名单非空）的筛选所对应的保留基线，未设置筛选时不写入整份国家列表。
	for(const auto &[Community, Countries] : m_AllowedCountries)
	{
		const auto DeniedEntry = m_Entries.find(Community);
		if(DeniedEntry == m_Entries.end() || DeniedEntry->second.empty())
			continue;
		for(const auto &Country : Countries)
		{
			str_copy(aBuf, "add_allowed_country \"");
			str_append(aBuf, Community.Id());
			str_append(aBuf, "\" \"");
			str_append(aBuf, Country.Name());
			str_append(aBuf, "\"");
			pConfigManager->WriteLine(aBuf);
		}
	}
}

void CExcludedCommunityTypeFilterList::Add(const char *pTypeName)
{
	++m_Revision;
	// Handle special case that all selectable entries are currently filtered,
	// where adding more entries to the exclusion list would have no effect.
	auto CommunityEntry = m_Entries.find(m_pCommunityCache->CountryTypeFilterKey());
	if(CommunityEntry != m_Entries.end() && IsSubsetEquals(m_pCommunityCache->SelectableTypes(), CommunityEntry->second))
	{
		for(const CCommunityType *pSelectableType : m_pCommunityCache->SelectableTypes())
		{
			CommunityEntry->second.erase(pSelectableType->Name());
		}
	}

	Add(m_pCommunityCache->CountryTypeFilterKey(), pTypeName);
}

void CExcludedCommunityTypeFilterList::Add(const char *pCommunityId, const char *pTypeName)
{
	++m_Revision;
	CCommunityId CommunityId(pCommunityId);
	if(!m_Entries.contains(CommunityId))
	{
		m_Entries[CommunityId] = {};
	}
	m_Entries[CommunityId].emplace(pTypeName);
}

void CExcludedCommunityTypeFilterList::Remove(const char *pTypeName)
{
	++m_Revision;
	Remove(m_pCommunityCache->CountryTypeFilterKey(), pTypeName);
}

void CExcludedCommunityTypeFilterList::Remove(const char *pCommunityId, const char *pTypeName)
{
	++m_Revision;
	auto CommunityEntry = m_Entries.find(CCommunityId(pCommunityId));
	if(CommunityEntry != m_Entries.end())
	{
		CommunityEntry->second.erase(pTypeName);
	}
}

void CExcludedCommunityTypeFilterList::Clear()
{
	++m_Revision;
	auto CommunityEntry = m_Entries.find(m_pCommunityCache->CountryTypeFilterKey());
	if(CommunityEntry != m_Entries.end())
	{
		CommunityEntry->second.clear();
	}
}

const std::set<CCommunityTypeName> *CExcludedCommunityTypeFilterList::ActiveExclusions() const
{
	const auto Entry = m_Entries.find(CCommunityId(m_pCommunityCache->CountryTypeFilterKey()));
	if(Entry == m_Entries.end() || Entry->second.empty() || IsSubsetEquals(m_pCommunityCache->SelectableTypes(), Entry->second))
		return nullptr;
	return &Entry->second;
}

bool CExcludedCommunityTypeFilterList::Filtered(const char *pTypeName) const
{
	const auto *pEntries = ActiveExclusions();
	return pEntries && pEntries->contains(CCommunityTypeName(pTypeName));
}

bool CExcludedCommunityTypeFilterList::Empty() const
{
	return ActiveExclusions() == nullptr;
}

void CExcludedCommunityTypeFilterList::Clean(const std::vector<CCommunity> &vAllowedCommunities)
{
	++m_Revision;
	for(auto It = m_Entries.begin(); It != m_Entries.end();)
	{
		const bool AllEntry = str_comp(It->first.Id(), IServerBrowser::COMMUNITY_ALL) == 0;
		const bool Found = AllEntry || std::find_if(vAllowedCommunities.begin(), vAllowedCommunities.end(), [&](const CCommunity &AllowedCommunity) {
			return str_comp(It->first.Id(), AllowedCommunity.Id()) == 0;
		}) != vAllowedCommunities.end();
		if(Found)
		{
			++It;
		}
		else
		{
			It = m_Entries.erase(It);
		}
	}

	for(const CCommunity &AllowedCommunity : vAllowedCommunities)
	{
		auto CommunityEntry = m_Entries.find(CCommunityId(AllowedCommunity.Id()));
		if(CommunityEntry != m_Entries.end())
		{
			auto &TypeEntries = CommunityEntry->second;
			for(auto It = TypeEntries.begin(); It != TypeEntries.end();)
			{
				if(AllowedCommunity.HasType(It->Name()))
				{
					++It;
				}
				else
				{
					It = TypeEntries.erase(It);
				}
			}
			// Prevent filter that would exclude all allowed types
			if(TypeEntries.size() == AllowedCommunity.Types().size())
			{
				TypeEntries.clear();
			}
		}
	}

	auto AllCommunityEntry = m_Entries.find(CCommunityId(IServerBrowser::COMMUNITY_ALL));
	if(AllCommunityEntry != m_Entries.end())
	{
		auto &TypeEntries = AllCommunityEntry->second;
		for(auto It = TypeEntries.begin(); It != TypeEntries.end();)
		{
			if(std::any_of(vAllowedCommunities.begin(), vAllowedCommunities.end(), [&](const auto &Community) { return Community.HasType(It->Name()); }))
			{
				++It;
			}
			else
			{
				It = TypeEntries.erase(It);
			}
		}
		// Prevent filter that would exclude all allowed types
		std::unordered_set<CCommunityCountryName> UniqueTypes;
		for(const CCommunity &AllowedCommunity : vAllowedCommunities)
		{
			for(const CCommunityType &Type : AllowedCommunity.Types())
			{
				UniqueTypes.emplace(Type.Name());
			}
		}
		if(TypeEntries.size() == UniqueTypes.size())
		{
			TypeEntries.clear();
		}
	}
}

void CExcludedCommunityTypeFilterList::Save(IConfigManager *pConfigManager) const
{
	char aBuf[32 + CServerInfo::MAX_COMMUNITY_ID_LENGTH + CServerInfo::MAX_COMMUNITY_TYPE_LENGTH];
	for(const auto &[Community, Types] : m_Entries)
	{
		for(const auto &Type : Types)
		{
			str_copy(aBuf, "add_excluded_type \"");
			str_append(aBuf, Community.Id());
			str_append(aBuf, "\" \"");
			str_append(aBuf, Type.Name());
			str_append(aBuf, "\"");
			pConfigManager->WriteLine(aBuf);
		}
	}
}

void CServerBrowser::CleanFilters()
{
	if(m_Communities.m_vEntries.empty() || PreserveUnloadedCustomFilters(m_CustomInfo.m_pInfo || m_CustomCommunitiesFunction))
		return;
	// 清理可能分配集合；所有列表准备成功后才同时替换，避免只删除一部分用户筛选。
	auto Favorites = m_FavoriteCommunitiesFilter;
	auto Excluded = m_CommunitiesFilter;
	auto Countries = m_CountriesFilter;
	auto Types = m_TypesFilter;
	Favorites.Clean(m_Communities.Entries());
	Excluded.Clean(m_Communities.Entries());
	Countries.Clean(m_Communities.Entries());
	Types.Clean(m_Communities.Entries());
	m_FavoriteCommunitiesFilter.Swap(Favorites);
	m_CommunitiesFilter.Swap(Excluded);
	m_CountriesFilter.Swap(Countries);
	m_TypesFilter.Swap(Types);
}

bool CServerBrowser::IsRegistered(const NETADDR &Addr)
{
	const int NumServers = m_pHttp->NumServers();
	for(int i = 0; i < NumServers; i++)
	{
		const CServerInfo &Info = m_pHttp->Server(i);
		for(int j = 0; j < Info.m_NumAddresses; j++)
		{
			if(net_addr_comp(&Info.m_aAddresses[j], &Addr) == 0)
			{
				return true;
			}
		}
	}
	return false;
}

int CServerInfo::EstimateLatency(int Loc1, int Loc2)
{
	if(Loc1 == LOC_UNKNOWN || Loc2 == LOC_UNKNOWN)
	{
		return LATENCY_UNKNOWN;
	}
	if(Loc1 != Loc2)
	{
		return 199;
	}
	return 99;
}

bool CServerInfo::IsUsableLatency(int Latency)
{
	return Latency >= 0 && Latency < LATENCY_UNKNOWN;
}

ColorRGBA CServerInfo::GametypeColor(const char *pGametype)
{
	ColorHSLA HslaColor;
	if(str_comp(pGametype, "DM") == 0 || str_comp(pGametype, "TDM") == 0 || str_comp(pGametype, "CTF") == 0 || str_comp(pGametype, "LMS") == 0 || str_comp(pGametype, "LTS") == 0)
		HslaColor = ColorHSLA(0.33f, 1.0f, 0.75f);
	else if(str_find_nocase(pGametype, "catch"))
		HslaColor = ColorHSLA(0.17f, 1.0f, 0.75f);
	else if(str_find_nocase(pGametype, "dm") || str_find_nocase(pGametype, "tdm") || str_find_nocase(pGametype, "ctf") || str_find_nocase(pGametype, "lms") || str_find_nocase(pGametype, "lts"))
	{
		if(pGametype[0] == 'i' || pGametype[0] == 'g')
			HslaColor = ColorHSLA(0.0f, 1.0f, 0.75f);
		else
			HslaColor = ColorHSLA(0.40f, 1.0f, 0.75f);
	}
	else if(str_find_nocase(pGametype, "s-ddracex"))
		HslaColor = ColorHSLA(1.0f, 1.0f, 0.7f);
	else if(str_find_nocase(pGametype, "f-ddrace") || str_find_nocase(pGametype, "freeze"))
		HslaColor = ColorHSLA(0.0f, 1.0f, 0.75f);
	else if(str_find_nocase(pGametype, "fng"))
		HslaColor = ColorHSLA(0.83f, 1.0f, 0.75f);
	else if(str_find_nocase(pGametype, "gores"))
		HslaColor = ColorHSLA(0.525f, 1.0f, 0.75f);
	else if(str_find_nocase(pGametype, "BW"))
		HslaColor = ColorHSLA(0.05f, 1.0f, 0.75f);
	else if(str_find_nocase(pGametype, "ddracenet") || str_find_nocase(pGametype, "ddnet") || str_find_nocase(pGametype, "0xf"))
		HslaColor = ColorHSLA(0.58f, 1.0f, 0.75f);
	else if(str_find_nocase(pGametype, "ddrace") || str_find_nocase(pGametype, "mkrace"))
		HslaColor = ColorHSLA(0.75f, 1.0f, 0.75f);
	else if(str_find_nocase(pGametype, "race") || str_find_nocase(pGametype, "fastcap"))
		HslaColor = ColorHSLA(0.46f, 1.0f, 0.75f);
	else
		HslaColor = ColorHSLA(1.0f, 1.0f, 1.0f);
	return color_cast<ColorRGBA>(HslaColor);
}

bool CServerInfo::ParseLocation(int *pResult, const char *pString)
{
	*pResult = LOC_UNKNOWN;
	int Length = str_length(pString);
	if(Length < 2)
	{
		return true;
	}
	// ISO continent code. Allow antarctica, but treat it as unknown.
	static const char s_apLocations[NUM_LOCS][6] = {
		"an", // LOC_UNKNOWN
		"af", // LOC_AFRICA
		"as", // LOC_ASIA
		"oc", // LOC_AUSTRALIA
		"eu", // LOC_EUROPE
		"na", // LOC_NORTH_AMERICA
		"sa", // LOC_SOUTH_AMERICA
		"as:cn", // LOC_CHINA
	};
	for(int i = std::size(s_apLocations) - 1; i >= 0; i--)
	{
		if(str_startswith(pString, s_apLocations[i]))
		{
			*pResult = i;
			return false;
		}
	}
	return true;
}
