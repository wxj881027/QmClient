/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef ENGINE_CLIENT_SERVERBROWSER_H
#define ENGINE_CLIENT_SERVERBROWSER_H

#include "serverbrowser_filter.h"

#include <base/hash.h>
#include <base/system.h>

#include <engine/console.h>
#include <engine/serverbrowser.h>

#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

typedef struct _json_value json_value;
class CNetClient;
struct SNetConnlessTiming;
class IConfigManager;
class IConsole;
class IEngine;
class CCompletionSignal;
class IFavorites;
class IFriends;
class IServerBrowserHttp;
class IServerBrowserPingCache;
class IStorage;
class IHttp;
class IHttpRequest;

// 客户端注入的地图难度排序键：分数是主排序，星级用于缺失分数时的回退；
// 未收录地图始终排在已知难度之后。
struct SQmMapDifficultySortKey
{
	int m_Stars = -1;
	int m_Points = -1;
};

class CCommunityId
{
	char m_aId[CServerInfo::MAX_COMMUNITY_ID_LENGTH];

public:
	CCommunityId(const char *pCommunityId)
	{
		str_copy(m_aId, pCommunityId);
	}

	const char *Id() const { return m_aId; }

	bool operator==(const CCommunityId &Other) const
	{
		return str_comp(Id(), Other.Id()) == 0;
	}

	bool operator<(const CCommunityId &Other) const
	{
		return str_comp(Id(), Other.Id()) < 0;
	}
};

template<>
struct std::hash<CCommunityId>
{
	size_t operator()(const CCommunityId &Elem) const noexcept
	{
		return str_quickhash(Elem.Id());
	}
};

struct SServerBrowserStringHash
{
	using is_transparent = void;
	size_t operator()(std::string_view Id) const noexcept { return std::hash<std::string_view>{}(Id); }
};

// 列表按人数排列。索引只持有 ID 和下标，跟随列表发布，不借用可能被重排的字符数组。
class CServerCommunityList
{
	std::unordered_map<std::string, size_t, SServerBrowserStringHash, std::equal_to<>> m_ById;
	std::vector<CCommunity> m_vEntries;
	friend class CServerBrowser;

	void Append(CCommunity &&Community);
	void Swap(CServerCommunityList &Other) noexcept;
	void Remap(const std::vector<size_t> &vDestination) noexcept;
	CCommunity *Find(const char *pId);

public:
	const std::vector<CCommunity> &Entries() const { return m_vEntries; }
	const CCommunity *Find(const char *pId) const;
};

class CCommunityCountryName
{
	char m_aName[CServerInfo::MAX_COMMUNITY_COUNTRY_LENGTH];

public:
	CCommunityCountryName(const char *pCountryName)
	{
		str_copy(m_aName, pCountryName);
	}

	const char *Name() const { return m_aName; }

	bool operator==(const CCommunityCountryName &Other) const
	{
		return str_comp(Name(), Other.Name()) == 0;
	}

	bool operator<(const CCommunityCountryName &Other) const
	{
		return str_comp(Name(), Other.Name()) < 0;
	}
};

template<>
struct std::hash<CCommunityCountryName>
{
	size_t operator()(const CCommunityCountryName &Elem) const noexcept
	{
		return str_quickhash(Elem.Name());
	}
};

class CCommunityTypeName
{
	char m_aName[CServerInfo::MAX_COMMUNITY_TYPE_LENGTH];

public:
	CCommunityTypeName(const char *pTypeName)
	{
		str_copy(m_aName, pTypeName);
	}

	const char *Name() const { return m_aName; }

	bool operator==(const CCommunityTypeName &Other) const
	{
		return str_comp(Name(), Other.Name()) == 0;
	}

	bool operator<(const CCommunityTypeName &Other) const
	{
		return str_comp(Name(), Other.Name()) < 0;
	}
};

template<>
struct std::hash<CCommunityTypeName>
{
	size_t operator()(const CCommunityTypeName &Elem) const noexcept
	{
		return str_quickhash(Elem.Name());
	}
};

class CCommunityServer
{
	char m_aCommunityId[CServerInfo::MAX_COMMUNITY_ID_LENGTH];
	char m_aCountryName[CServerInfo::MAX_COMMUNITY_COUNTRY_LENGTH];
	char m_aTypeName[CServerInfo::MAX_COMMUNITY_TYPE_LENGTH];

public:
	CCommunityServer(const char *pCommunityId, const char *pCountryName, const char *pTypeName)
	{
		str_copy(m_aCommunityId, pCommunityId);
		str_copy(m_aCountryName, pCountryName);
		str_copy(m_aTypeName, pTypeName);
	}

	const char *CommunityId() const { return m_aCommunityId; }
	const char *CountryName() const { return m_aCountryName; }
	const char *TypeName() const { return m_aTypeName; }
};

class CFavoriteCommunityFilterList : public IFilterList
{
public:
	void Add(const char *pCommunityId) override;
	void Remove(const char *pCommunityId) override;
	void Clear() override;
	bool Filtered(const char *pCommunityId) const override;
	bool Empty() const override;
	void Clean(const std::vector<CCommunity> &vAllowedCommunities);
	uint64_t Revision() const { return m_Revision; }
	void Swap(CFavoriteCommunityFilterList &Other) noexcept
	{
		m_vEntries.swap(Other.m_vEntries);
		++m_Revision;
		++Other.m_Revision;
	}
	void Save(IConfigManager *pConfigManager) const;
	const std::vector<CCommunityId> &Entries() const;

private:
	std::vector<CCommunityId> m_vEntries;
	uint64_t m_Revision = 0;
};

class CExcludedCommunityFilterList : public IFilterList
{
public:
	void Add(const char *pCommunityId) override;
	void Remove(const char *pCommunityId) override;
	void Clear() override;
	bool Filtered(const char *pCommunityId) const override;
	bool Empty() const override;
	void Clean(const std::vector<CCommunity> &vAllowedCommunities);
	uint64_t Revision() const { return m_Revision; }
	void Swap(CExcludedCommunityFilterList &Other) noexcept
	{
		m_Entries.swap(Other.m_Entries);
		++m_Revision;
		++Other.m_Revision;
	}
	void Save(IConfigManager *pConfigManager) const;

private:
	std::set<CCommunityId> m_Entries;
	uint64_t m_Revision = 0;
};

class CExcludedCommunityCountryFilterList : public IFilterList
{
public:
	CExcludedCommunityCountryFilterList(const ICommunityCache *pCommunityCache, const uint64_t *pSelectableRevision = nullptr) :
		m_pCommunityCache(pCommunityCache),
		m_pSelectableRevision(pSelectableRevision)
	{
	}

	void Add(const char *pCountryName) override;
	void Add(const char *pCommunityId, const char *pCountryName);
	void Remove(const char *pCountryName) override;
	void Remove(const char *pCommunityId, const char *pCountryName);
	// 国家筛选是"排除名单"语义：只有名单里的国家被隐藏，其余都算选中。名单由"只看某几个国家"
	// 之类的操作按当时格子里可选的国家写入，之后新出现（或曾被裁剪后重新出现）的国家不在名单里，
	// 就会被当成用户保留的国家，导致筛选结果随时间漂移。这里额外记录"用户保留可见"的基线
	// m_AllowedCountries（随配置持久化），用于把新出现的国家补进排除名单。
	void AddAllowed(const char *pCountryName);
	void AddAllowed(const char *pCommunityId, const char *pCountryName);
	void RemoveAllowed(const char *pCountryName);
	void RemoveAllowed(const char *pCommunityId, const char *pCountryName);
	// 把可选国家里既不在排除名单、也不在保留基线里的国家补进排除名单。
	// 失败时保留原名单并返回 false，后续刷新可重试；仅发布变化时才需要重新过滤。
	bool AutoExcludeNewCountries() noexcept;
	const std::set<CCommunityCountryName> *ActiveExclusions() const;
	void Clear() override;
	bool Filtered(const char *pCountryName) const override;
	bool Empty() const override;
	void Clean(const std::vector<CCommunity> &vAllowedCommunities);
	// Clean 的实现主体：以"当前存在的社区"为输入，便于单测覆盖。
	void CleanCountries(const std::set<CCommunityId> &vExistingCommunityIds);
	uint64_t Revision() const { return m_Revision; }
	void Swap(CExcludedCommunityCountryFilterList &Other) noexcept
	{
		m_Entries.swap(Other.m_Entries);
		m_AllowedCountries.swap(Other.m_AllowedCountries);
		++m_Revision;
		++Other.m_Revision;
		m_CheckedRevision.reset();
		Other.m_CheckedRevision.reset();
	}
	void Save(IConfigManager *pConfigManager) const;

private:
	uint64_t m_Revision = 0;
	// 确保当前 key 存在保留基线：缺失时按"当前可见的可选国家"（可选国家减去排除名单）建立。
	// 供 AutoExcludeNewCountries 与"用户让某国可见"使用，避免基线只包含刚点的那一个国家，
	// 从而在其他国家出现时把它们误当成新国家排除掉。
	void EnsureAllowedBaseline(const CCommunityId &Key);
	bool ReconcileCountries();

	const ICommunityCache *m_pCommunityCache;
	// 与社区缓存同寿命。没有修订号的实现继续每次检查真实数据。
	const uint64_t *m_pSelectableRevision;
	std::optional<uint64_t> m_CheckedRevision;
	std::map<CCommunityId, std::set<CCommunityCountryName>> m_Entries;
	std::map<CCommunityId, std::set<CCommunityCountryName>> m_AllowedCountries;
};

class CExcludedCommunityTypeFilterList : public IFilterList
{
public:
	CExcludedCommunityTypeFilterList(const ICommunityCache *pCommunityCache) :
		m_pCommunityCache(pCommunityCache)
	{
	}

	void Add(const char *pTypeName) override;
	void Add(const char *pCommunityId, const char *pTypeName);
	void Remove(const char *pTypeName) override;
	void Remove(const char *pCommunityId, const char *pTypeName);
	const std::set<CCommunityTypeName> *ActiveExclusions() const;
	void Clear() override;
	bool Filtered(const char *pTypeName) const override;
	bool Empty() const override;
	void Clean(const std::vector<CCommunity> &vAllowedCommunities);
	uint64_t Revision() const { return m_Revision; }
	void Swap(CExcludedCommunityTypeFilterList &Other) noexcept
	{
		++m_Revision;
		++Other.m_Revision;
		m_Entries.swap(Other.m_Entries);
	}
	void Save(IConfigManager *pConfigManager) const;

private:
	uint64_t m_Revision = 0;
	const ICommunityCache *m_pCommunityCache;
	std::map<CCommunityId, std::set<CCommunityTypeName>> m_Entries;
};

class CCommunityCache : public ICommunityCache
{
	friend class CServerBrowser;
	IServerBrowser *m_pServerBrowser;
	std::optional<SHA256_DIGEST> m_InfoSha256;
	int m_LastType = IServerBrowser::NUM_TYPES; // initial value does not appear normally, marking uninitialized cache
	unsigned m_SelectedCommunitiesHash = 0;
	uint64_t m_Revision = 0;
	bool m_UpdateFailed = false;
	std::vector<const CCommunity *> m_vpSelectedCommunities;
	std::vector<const CCommunityCountry *> m_vpSelectableCountries;
	std::vector<const CCommunityType *> m_vpSelectableTypes;
	bool m_AnyRanksAvailable = false;
	bool m_CountryTypesFilterAvailable = false;
	// 社区按人数重排会交换 ID 所在的槽位，筛选键由缓存自己保存。
	char m_aCountryTypeFilterKey[CServerInfo::MAX_COMMUNITY_ID_LENGTH];
	void Prepare(std::vector<const CCommunity *> vpSelected, std::optional<SHA256_DIGEST> InfoSha256, int Type, unsigned CommunitiesHash);
	void Swap(CCommunityCache &Other) noexcept;

public:
	CCommunityCache(IServerBrowser *pServerBrowser) :
		m_pServerBrowser(pServerBrowser)
	{
		str_copy(m_aCountryTypeFilterKey, IServerBrowser::COMMUNITY_ALL);
	}

	void Update(bool Force) override;
	// 作废时立即清除借用指针；下次重建即使失败，也不能再向 UI 返回旧容器中的元素。
	void Invalidate() noexcept
	{
		++m_Revision;
		m_InfoSha256.reset();
		m_LastType = IServerBrowser::NUM_TYPES;
		m_vpSelectedCommunities.clear();
		m_vpSelectableCountries.clear();
		m_vpSelectableTypes.clear();
		m_AnyRanksAvailable = false;
		m_CountryTypesFilterAvailable = false;
	}
	const std::vector<const CCommunity *> &SelectedCommunities() const override { return m_vpSelectedCommunities; }
	const std::vector<const CCommunityCountry *> &SelectableCountries() const override { return m_vpSelectableCountries; }
	const std::vector<const CCommunityType *> &SelectableTypes() const override { return m_vpSelectableTypes; }
	bool AnyRanksAvailable() const override { return m_AnyRanksAvailable; }
	bool CountriesTypesFilterAvailable() const override { return m_CountryTypesFilterAvailable; }
	const char *CountryTypeFilterKey() const override { return m_aCountryTypeFilterKey; }
};

class CServerBrowser : public IServerBrowser
{
public:
	// 注入时钟使用 time_get 的单调刻度；空回调使用生产时钟。
	explicit CServerBrowser(std::function<int64_t()> UpdateClock = {});
	~CServerBrowser() override;

	// interface functions
	void Shutdown() override;
	void Refresh(int Type, bool Force = false) override;
	void RefreshHttpServerList() override;
	bool IsRefreshing() const override;
	bool AwaitingUdpReplies(int64_t Now) const;
	bool IsGettingServerlist() const override;
	bool IsServerlistError() const override;
	bool IsServerlistStale() const override;
	int LoadingProgression() const override;
	uint64_t FriendListRevision() const override { return m_FriendListRevision; }
	uint64_t SortedRowsRevision() const override { return m_SortedRowsRevision; }
	uint64_t SourceRowsRevision() const override { return m_SourceRowsRevision; }
	uint64_t QmClientCountsRevision() const override { return m_QmClientCountsRevision; }
	int GetCurrentClientLocation() const override { return DetermineOwnLocation(); }
	// 可见行补测：同一 IP 的探测去重窗口（秒）。同一 IP 常挂多个端口实例，
	// 窗口内只探测其中一个。
	static constexpr int64_t PING_SAME_IP_DEDUP_SECONDS = 10;
	int64_t RequestServerPing(const NETADDR &Addr) override;
	uint64_t PingRequestRevision() const override { return m_PingRequestRevision; }
	bool IsChineseServer(const CServerInfo &Info) const override;
	void RequestResort()
	{
		m_NeedResort = true;
		m_SortNotBefore = 0;
	}

	int NumServers() const override { return m_vpServerlist.size(); }
	const CServerInfo *Get(int Index) const override;
	int NumHttpServers() const override;
	const CServerInfo *HttpGet(int Index) const override;
	uint64_t HttpListRevision() const override;
	int Players(const CServerInfo &Item) const override;
	int Max(const CServerInfo &Item) const override;
	int NumSortedServers() const override { return m_vSortedServerlist.size(); }
	int NumSortedPlayers() const override { return m_NumSortedPlayers; }
	const CServerInfo *SortedGet(int Index) const override;
	bool SetQmClientServerCounts(const std::unordered_map<std::string, int> &Counts) override;

	const json_value *LoadDDNetInfo();
	// 本地缓存供启动与恢复使用。网络响应只经由下列异步路径进入浏览器。
	bool BeginDDNetInfoUpdate(IEngine &Engine, const std::shared_ptr<IHttpRequest> &pResponse);
	bool DDNetInfoPending() const { return m_pInfoDownload != nullptr; }
	struct SInfoResult
	{
		const json_value *m_pInfo;
		bool m_Changed;
	};
	std::optional<SInfoResult> PollDDNetInfoUpdate(IEngine &Engine);

	// 读取器只在工作线程执行。空读取器移除自定义来源，官方与自定义使用同一套准备和提交逻辑。
	struct SCommunityDocument
	{
		std::shared_ptr<const json_value> m_pInfo;
		std::optional<SHA256_DIGEST> m_Digest;
	};
	using FCustomInfoReader = std::function<SCommunityDocument(const SCommunityDocument &)>;
	bool BeginCustomInfoUpdate(IEngine &Engine, FCustomInfoReader Read, const std::shared_ptr<IHttpRequest> &pResponse, const CCompletionSignal &Signal);
	bool CustomInfoPending() const { return m_pCustomInfoDownload != nullptr; }
	std::optional<SInfoResult> PollCustomInfoUpdate(IEngine &Engine);
	void CancelCustomInfoUpdate();
	void ClearCustomInfo();

	bool LoadDDNetServers();
	void UpdateServerFilteredPlayers(CServerInfo *pInfo) const;
	void UpdateServerFriends(CServerInfo *pInfo) const;
	void UpdateServerCommunity(CServerInfo *pInfo) const;
	void UpdateServerRank(CServerInfo *pInfo) const;
	void UpdateServerLatency(CServerInfo *pInfo, int OwnLocation) const;
	int DetermineOwnLocation() const;
	const char *GetTutorialServer() override;

	const std::vector<CCommunity> &Communities() const override;
	const CCommunity *Community(const char *pCommunityId) const override;
	std::vector<const CCommunity *> SelectedCommunities() const override;
	std::vector<const CCommunity *> FavoriteCommunities() const override;
	std::vector<const CCommunity *> CurrentCommunities() const override;
	unsigned CurrentCommunitiesHash() const override;

	bool DDNetInfoAvailable() const override { return m_pDDNetInfo != nullptr; }
	std::optional<SHA256_DIGEST> DDNetInfoSha256() const override { return m_DDNetInfoSha256; }

	ICommunityCache &CommunityCache() override { return m_CommunityCache; }
	const ICommunityCache &CommunityCache() const override { return m_CommunityCache; }
	CFavoriteCommunityFilterList &FavoriteCommunitiesFilter() override { return m_FavoriteCommunitiesFilter; }
	CExcludedCommunityFilterList &CommunitiesFilter() override { return m_CommunitiesFilter; }
	CExcludedCommunityCountryFilterList &CountriesFilter() override { return m_CountriesFilter; }
	CExcludedCommunityTypeFilterList &TypesFilter() override { return m_TypesFilter; }
	const CFavoriteCommunityFilterList &FavoriteCommunitiesFilter() const override { return m_FavoriteCommunitiesFilter; }
	const CExcludedCommunityFilterList &CommunitiesFilter() const override { return m_CommunitiesFilter; }
	const CExcludedCommunityCountryFilterList &CountriesFilter() const override { return m_CountriesFilter; }
	const CExcludedCommunityTypeFilterList &TypesFilter() const override { return m_TypesFilter; }
	void CleanFilters() override;

	//
	void Update();
	void OnServerInfoUpdate(const NETADDR &Addr, int Token, const CServerInfo *pInfo, const SNetConnlessTiming *pTiming = nullptr);
	void SetHttpInfo(const CServerInfo *pInfo);
	void RequestCurrentServer(const NETADDR &Addr) const;
	// 首次 0.7 查询可能仍在等待令牌。此时返回 -1，收到回复时再匹配实际提交时刻。
	int64_t RequestCurrentServerWithRandomToken(const NETADDR &Addr, int *pBasicToken, int *pToken) const;
	void SetCurrentServerPing(const NETADDR &Addr, int Ping);

	void SetBaseInfo(class CNetClient *pClient, const char *pNetVersion);
	void OnInit();

	bool QueueRequest(CServerEntry *pEntry);
	CServerEntry *Find(const NETADDR &Addr) override;
	// 按完整地址取实测毫秒数。未入表、仅有地区估算或测量无效时返回 -1。
	int MeasuredPing(const NETADDR &Address) const;
	int GetCurrentType() override { return m_ServerlistType; }
	int GetSortColumn() const override;
	int GetSortOrder() const override;
	void SetSort(int Column, int Order) override;
	bool IsRegistered(const NETADDR &Addr);

private:
	friend class CServerBrowserTestAccess;
	class CServerListUpdate;
	struct CSortBackup;
	class CSortUpdate;
	class CCommunityData;
	class CCommunityUpdate;
	class CInfoDownload;

	CNetClient *m_pNetClient = nullptr;
	IConfigManager *m_pConfigManager = nullptr;
	IConsole *m_pConsole = nullptr;
	IEngine *m_pEngine = nullptr;
	IFriends *m_pFriends = nullptr;
	IFavorites *m_pFavorites = nullptr;
	uint64_t m_FavoritesRevision = 0;
	IStorage *m_pStorage = nullptr;
	IHttp *m_pHttpClient = nullptr;
	char m_aNetVersion[128];

	bool m_RefreshingHttp = false;
	bool m_CommunityListDirty = false;
	bool m_HttpUpdateFailed = false;
	int64_t m_HttpUpdateRetryAt = 0;
	std::function<int64_t()> m_UpdateClock;
	uint64_t m_HttpRevision = 0;
	IServerBrowserHttp *m_pHttp = nullptr;
	IServerBrowserPingCache *m_pPingCache = nullptr;

	// Entries are owned by m_ServerlistStorage; m_vpServerlist holds non-owning
	// pointers into it. std::deque keeps element pointers stable across growth,
	// which the request list (m_pPrevReq/m_pNextReq) and m_vpServerlist rely on.
	std::deque<CServerEntry> m_ServerlistStorage;
	std::vector<CServerEntry *> m_vpServerlist;
	std::vector<int> m_vSortedServerlist;
	std::vector<int> m_vNextSorted;
	std::vector<int> m_vNumericSortScratch;
	CServerBrowserFilterCache m_FilterCache;

	// 只保存筛选输入和原始发布顺序。延迟、排序列、排序方向与 Qm 人数不影响成员资格。
	struct SFilteredRows
	{
		bool m_Valid = false;
		int m_Options = 0;
		int m_Type = 0;
		int m_Country = 0;
		bool m_IgnoreClan = false;
		uint64_t m_Friends = 0;
		uint64_t m_ExcludedCommunities = 0;
		std::string m_Address;
		std::string m_Gametype;
		std::vector<CCommunityCountryName> m_vCountries;
		std::vector<CCommunityTypeName> m_vTypes;
		std::vector<int> m_vIndices;
		enum class ERow : unsigned char
		{
			HIDDEN,
			VISIBLE,
			CHANGED,
		};
		std::vector<ERow> m_vRows;
		std::vector<int> m_vChanged;

		bool KeyChanged(int Index);
		void ClearChanges();
	};
	SFilteredRows m_Filtered;
	std::unordered_map<NETADDR, int> m_ByAddr;
	// 主号和分身可轮流查询。只记地址对应的下标（包括未命中），延迟直接读条目。
	struct SMeasuredServer
	{
		NETADDR m_Address{};
		int m_Index = -1;
		bool m_Valid = false;
	};
	mutable SMeasuredServer m_aMeasuredServers[2];
	mutable unsigned m_NextMeasuredServer = 0;
	// 收到首个可用测量结果时再建立。与探测节流不同，回填只忽略端口，保留协议标志。
	struct SPingTarget
	{
		int m_Index;
		size_t m_Next;
	};
	std::unordered_map<NETADDR, size_t> m_PingTargets;
	std::vector<SPingTarget> m_vPingTargets;
	bool m_PingTargetsPrepared = false;
	// 可见行补测延迟：IP（去端口）→ 最近一次探测时间。同一 IP 的多个端口实例
	// 共用一个测量结果，短窗口只用于避免同 IP 并发重复探测；探测失败由条目自身
	// 的 m_PingProbeFailed 记录，不会让无响应的端口长期占住整个 IP 的探测机会。
	// CleanUp 时清空，规模随列表代际有界，不会跨会话无限增长。
	std::unordered_map<NETADDR, int64_t> m_PingRequestTimeByIp;
	std::unordered_map<std::string, int, SServerBrowserStringHash, std::equal_to<>> m_QmClientServerCounts;

	CServerCommunityList m_Communities;
	std::unordered_map<NETADDR, CCommunityServer> m_CommunityServersByAddr;

	int m_OwnLocation = CServerInfo::LOC_UNKNOWN;

	CCommunityCache m_CommunityCache;
	CFavoriteCommunityFilterList m_FavoriteCommunitiesFilter;
	CExcludedCommunityFilterList m_CommunitiesFilter;
	struct SCommunityHash
	{
		int m_Type = IServerBrowser::NUM_TYPES;
		uint64_t m_Favorites = 0;
		uint64_t m_Excluded = 0;
		unsigned m_Value = 0;
	};
	mutable SCommunityHash m_CurrentCommunityHash;
	CExcludedCommunityCountryFilterList m_CountriesFilter;
	CExcludedCommunityTypeFilterList m_TypesFilter;

	std::shared_ptr<const json_value> m_pDDNetInfo;
	std::shared_ptr<CInfoDownload> m_pInfoDownload;
	SCommunityDocument m_CustomInfo;
	std::shared_ptr<CInfoDownload> m_pCustomInfoDownload;
	bool BeginInfoUpdate(IEngine &Engine, const std::shared_ptr<IHttpRequest> &pResponse, bool Custom, FCustomInfoReader Read, const CCompletionSignal &Signal);
	std::optional<SInfoResult> PollInfoUpdate(IEngine &Engine, std::shared_ptr<CInfoDownload> &pCurrent);
	uint64_t m_CommunityRevision = 0;
	std::optional<SHA256_DIGEST> m_DDNetInfoSha256;
	bool m_CommunityUpdateFailed = false;
	int64_t m_CommunityUpdateRetryAt = 0;

	CServerEntry *m_pFirstReqServer; // request list
	CServerEntry *m_pLastReqServer;
	int m_NumRequests;
	int64_t m_RequestDeadline = 0;

	bool m_NeedResort;
	bool m_SortUpdateFailed = false;
	int64_t m_SortUpdateRetryAt = 0;
	int64_t m_SortNotBefore = 0;
	std::unique_ptr<CSortBackup> m_pSortBackup;
	// None 社区页签单独保存用户手动选择的排序，避免写入全局 br_sort 后
	// 污染 DDNet/Axiom 等页签；未手动选择时固定延迟升序。
	int m_NoneSortColumn = IServerBrowser::SORT_PING;
	int m_NoneSortOrder = 0;
	mutable uint64_t m_NoneTabRevision = 0;
	mutable int m_NoneTab = IServerBrowser::NUM_TYPES;
	uint64_t m_FriendListRevision = 0;
	uint64_t m_SortedRowsRevision = 0;
	uint64_t m_QmClientCountsRevision = 0;
	uint64_t m_SourceRowsRevision = 0;
	// 版本只递增，包含原地换服、列表交换和未发出请求的释放。回滚不复用候选条目的身份。
	uint64_t m_PingRequestRevision = 0;
	uint64_t m_ServerInfoRevision = 0;
	int m_Sorthash;

	// used instead of g_Config.br_max_requests to get more servers
	int m_CurrentMaxRequests;

	int m_NumSortedPlayers;

	int m_ServerlistType;
	int64_t m_BroadcastTime;
	unsigned char m_aTokenSeed[16];

	int GenerateToken(const NETADDR &Addr) const;
	static int GetBasicToken(int Token);
	static int GetExtraToken(int Token);
	int QmClientCountForServer(const CServerInfo &Info) const;

	// sorting criteria
	bool SortCompareName(int Index1, int Index2) const;
	bool SortCompareMap(int Index1, int Index2) const;
	bool SortComparePing(int Index1, int Index2) const;
	bool SortCompareGametype(int Index1, int Index2) const;
	bool SortCompareNumPlayers(int Index1, int Index2) const;
	bool SortCompareNumClients(int Index1, int Index2) const;
	bool SortCompareNumFriends(int Index1, int Index2) const;
	bool SortCompareNumPlayersAndPing(int Index1, int Index2) const;
	bool SortCompareFavoritesNumPlayersAndPing(int Index1, int Index2) const;
	bool SortCompareQmClients(int Index1, int Index2) const;
	static bool SortCompareDifficulty(const SQmMapDifficultySortKey &Key1, const SQmMapDifficultySortKey &Key2, bool Descending);

	//
	bool UsesNoneCommunitySort() const;
	int FilterOptions() const;
	bool CanReuseFilter() const;
	void Filter();
	bool MergeChangedRows(int Column, int Order);
	void SortAllRows(int SortColumn, int SortOrder);
	void Sort(bool ReuseFilter = false);
	bool TrySort();
	static std::vector<size_t> SortCommunities(CServerCommunityList &Communities);
	static void ReorderCommunities(CServerCommunityList &Communities, std::vector<size_t> &vDestination) noexcept;
	int SortHash() const;

	void CleanUp();

	void UpdateFromHttp(const CCommunity *pWantedCommunity);
	bool TryUpdateFromHttp();
	int64_t UpdateNow() const;
	CServerEntry *Add(const NETADDR *pAddrs, int NumAddrs);
	CServerEntry *ReplaceEntry(CServerEntry *pEntry, const NETADDR *pAddrs, int NumAddrs);

	bool IsRequestQueued(const CServerEntry *pEntry) const;
	void UpdateRequests(int64_t Now);
	void RemoveRequest(CServerEntry *pEntry);

	int64_t RequestImpl(const NETADDR &Addr, CServerEntry *pEntry, int *pBasicToken, int *pToken, bool RandomToken) const;

	void RegisterCommands();
	static void ConfigSaveCallback(IConfigManager *pConfigManager, void *pUserData);
	static void Con_AddFavoriteCommunity(IConsole::IResult *pResult, void *pUserData);
	static void Con_RemoveFavoriteCommunity(IConsole::IResult *pResult, void *pUserData);
	static void Con_AddExcludedCommunity(IConsole::IResult *pResult, void *pUserData);
	static void Con_RemoveExcludedCommunity(IConsole::IResult *pResult, void *pUserData);
	static void Con_AddExcludedCountry(IConsole::IResult *pResult, void *pUserData);
	static void Con_RemoveExcludedCountry(IConsole::IResult *pResult, void *pUserData);
	static void Con_AddAllowedCountry(IConsole::IResult *pResult, void *pUserData);
	static void Con_RemoveAllowedCountry(IConsole::IResult *pResult, void *pUserData);
	static void Con_AddExcludedType(IConsole::IResult *pResult, void *pUserData);
	static void Con_RemoveExcludedType(IConsole::IResult *pResult, void *pUserData);
	static void Con_LeakIpAddress(IConsole::IResult *pResult, void *pUserData);

	bool ValidateCommunityId(const char *pCommunityId) const;
	bool ValidateCountryName(const char *pCountryName) const;
	bool ValidateTypeName(const char *pTypeName) const;

	void PrepareEntryInfo(CServerInfo &Info) const;
	void SetInfo(CServerEntry *pEntry, const CServerInfo &Info);
	void PreparePingTargets() noexcept;
	void InvalidateAddressLookups() noexcept;
	void SetLatency(NETADDR Addr, int Latency);

	static bool ParseCommunityFinishes(CCommunity *pCommunity, const json_value &Finishes);
	static bool ParseCommunityServers(CCommunity *pCommunity, const json_value &Servers);

	// TClient
	std::function<void(std::vector<json_value *> &)> m_CustomCommunitiesFunction = nullptr;
	void SetCustomCommunitiesSource(std::function<void(std::vector<json_value *> &)> Source)
	{
		CancelCustomInfoUpdate();
		m_CustomInfo = {};
		m_CustomCommunitiesFunction = std::move(Source);
		++m_CommunityRevision;
	}
	friend class CCustomCommunities;

	// QmClient: 难度排序键由客户端注入（Qm 地图难度目录），未注入或未收录返回星级 -1。
	std::function<SQmMapDifficultySortKey(const CServerInfo *)> m_MapDifficultySortKeyFunction = nullptr;
	// QmClient: 文本搜索/排除的扩展匹配（难度类别/星级/游戏类型等），返回 QUICK_* 命中位或是否排除。
	CServerBrowserFilterCache::FQuickSearch m_QuickSearchMatchFunction;
	CServerBrowserFilterCache::FQuickExclude m_QuickExcludeMatchFunction;
	void InvalidateQuickMatches()
	{
		const bool Active = m_FilterCache.InvalidateQuickMatches();
		if(Active)
			m_Filtered.m_Valid = false;
		if(Active || GetSortColumn() == IServerBrowser::SORT_DIFFICULTY)
			RequestResort();
	}
	friend class CMenus;
};

#endif
