#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_AXIOM_SCORES_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_AXIOM_SCORES_H

#include "axiom_scores_data.h"

#include <engine/http.h>
#include <engine/shared/protocol.h>

#include <game/client/component.h>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>

class CJsonWriter;
class CQmAxiomDdStatsParseJob;

class IQmAxiomHttpRequest
{
public:
	virtual ~IQmAxiomHttpRequest() = default;
	virtual bool Done() const = 0;
	virtual bool TransportSucceeded() const = 0;
	virtual int StatusCode() const = 0;
	virtual void Result(const unsigned char **ppData, size_t *pDataSize) const = 0;
	virtual void Abort() = 0;
	// 传输失败的简短原因（如 "timeout" / "aborted" / "http 500"），
	// 供统计页把「为什么没同步上」显示给用户；成功时返回空串。
	virtual const char *ErrorDetail() const { return ""; }
};

class IQmAxiomHttp
{
public:
	virtual ~IQmAxiomHttp() = default;
	virtual std::shared_ptr<IQmAxiomHttpRequest> Get(const char *pUrl, const char *pApiKey, int ConnectTimeoutMs, int TimeoutMs, int64_t MaxResponseBytes) = 0;
};

enum class EQmAxiomScoreStatus
{
	NOT_REQUESTED,
	FETCHING,
	READY,
	NOT_FOUND,
	AMBIGUOUS,
	HTTP_ERROR,
	API_ERROR,
	INVALID_RESPONSE,
};

// 记分板按玩家名查询当前模式的里程分。
struct SQmAxiomLookupResult
{
	EQmAxiomScoreStatus m_Status = EQmAxiomScoreStatus::NOT_REQUESTED;
	int64_t m_Points = 0;
};

struct SQmAxiomModeResult
{
	EQmAxiomScoreStatus m_Status = EQmAxiomScoreStatus::NOT_REQUESTED;
	bool m_HasData = false;
	SQmAxiomModeScore m_Score;
	// 最近一次失败的具体原因（HTTP 超时 / 非 200 / 解析错误），成功时清空。
	std::string m_ErrorDetail;
};

struct SQmAxiomPlayerResult
{
	EQmAxiomScoreStatus m_SearchStatus = EQmAxiomScoreStatus::NOT_REQUESTED;
	SQmAxiomSearchMatch m_Match;
	std::array<SQmAxiomModeResult, 2> m_aModes;
	// 搜索阶段最近一次失败的具体原因；搜索成功后清空。
	std::string m_SearchErrorDetail;

	const SQmAxiomModeResult &Mode(EQmAxiomMode Mode) const;
};

// 好友面板身份查询：只确认名字并返回规范化后的角色名，不预取积分数据。
struct SQmAxiomPlayerIdentitySearchResult
{
	EQmAxiomScoreStatus m_Status = EQmAxiomScoreStatus::NOT_REQUESTED;
	std::string m_Query;
	std::vector<SQmAxiomPlayerSearchMatch> m_vMatches;
	std::string m_ExactPlayerName;
	std::string m_ErrorDetail;
};

// 当前战队在 Axiom 战队榜里的总成员数；仅用于好友分类标题的 0/X 展示。
struct SQmAxiomClanSummaryResult
{
	EQmAxiomScoreStatus m_Status = EQmAxiomScoreStatus::NOT_REQUESTED;
	std::string m_ClanName;
	int64_t m_MemberCount = -1;
	std::string m_ErrorDetail;
};

class CQmAxiomScores : public COnDemandUpdateComponent
{
	struct SPointsEntry
	{
		SQmAxiomLookupResult m_Lookup;
		int64_t m_LastSuccess = 0;
		int64_t m_LastFailure = 0;
		int m_Failures = 0;
	};

	struct SCacheEntry
	{
		SQmAxiomPlayerResult m_Result;
		std::array<SPointsEntry, 2> m_aPoints;
		int64_t m_LastSearchSuccessTick = 0;
		int64_t m_LastSearchFailureTick = 0;
		std::array<int64_t, 2> m_aLastModeSuccessTick{};
		std::array<int64_t, 2> m_aLastModeFailureTick{};
		std::array<int64_t, 2> m_aDdStatsPlayTime{};
		std::array<bool, 2> m_aHasDdStatsPlayTime{};
		std::array<int64_t, 2> m_aAxiomPlayTime{};
		std::array<bool, 2> m_aHasAxiomPlayTime{};
		std::vector<SQmDdStatsGameType> m_vDdStatsGameTypes;
		int64_t m_LastDdStatsSuccessTick = 0;
		int64_t m_LastDdStatsFailureTick = 0;
		// 连续失败次数，用于失败重试的指数退避；任一来源成功即清零。
		int m_SearchFailureCount = 0;
		std::array<int, 2> m_aModeFailureCount{};
		int m_DdStatsFailureCount = 0;
		int64_t m_LastAccessTick = 0;
		// 同一帧内 Tick 相同，LRU 用单调访问序号打破平局。
		uint64_t m_LastAccessOrder = 0;
	};

	struct SRequestSlot
	{
		std::shared_ptr<IQmAxiomHttpRequest> m_pRequest;
		uint64_t m_Generation = 0;
		std::string m_PlayerName;
	};

	using TCache = std::map<std::string, SCacheEntry, std::less<>>;
	TCache m_Cache;
	// 借用稳定的 map 节点，玩家改名必须重新匹配。节点淘汰和断开连接时撤销所有相关借用。
	std::array<TCache::value_type *, MAX_CLIENTS> m_apScoreboardEntries{};
	// 统计页一次只查询一个玩家。记录本次无需发起任何请求的最短剩余时间。
	struct SQueryWindow
	{
		TCache::value_type *m_pEntry = nullptr;
		int64_t m_Start = 0;
		int64_t m_Duration = 0;
	};
	SQueryWindow m_QueryWindow;
	TCache::value_type *BoundScoreboardEntry(int ClientId, const char *pPlayerName) const noexcept;
	uint64_t m_AccessOrderClock = 0;
	SRequestSlot m_SearchRequest;
	std::array<SRequestSlot, 2> m_aModeRequests;
	SRequestSlot m_DdStatsRequest;
	SRequestSlot m_PlayerSearchRequest;
	SRequestSlot m_ClanSummaryRequest;
	std::shared_ptr<CQmAxiomDdStatsParseJob> m_pDdStatsParseJob;
	std::shared_ptr<CHttpResponseBufferBudget> m_pResponseBufferBudget;
	std::string m_ActivePlayerName;
	std::map<std::string, std::shared_ptr<IQmAxiomHttpRequest>, std::less<>> m_PointsRequests;
	EQmAxiomMode m_Mode = EQmAxiomMode::NONE;
	CQmAxiomRequestBudget m_OpenApiBudget;
	uint64_t m_Generation = 0;
	uint64_t m_PlayerSearchGeneration = 0;
	uint64_t m_ClanSummaryGeneration = 0;
	SQmAxiomPlayerIdentitySearchResult m_PlayerSearchResult;
	SQmAxiomClanSummaryResult m_ClanSummaryResult;
	int64_t m_ClanSummaryLastSuccessTick = 0;
	int64_t m_ClanSummaryLastFailureTick = 0;
	IQmAxiomHttp *m_pHttpOverride = nullptr;
	bool m_PersistentCacheDirty = false;
	bool m_DdStatsEnabled = true;
	int64_t m_LastSuccessfulSyncTimestamp = 0;

	static bool IsFailureStatus(EQmAxiomScoreStatus Status);
	static int ModeIndex(EQmAxiomMode Mode);
	static EQmAxiomMode ModeFromIndex(int Index);
	static bool IsWithinWindow(int64_t Timestamp, int64_t Now, int64_t WindowMs, int64_t *pRemaining = nullptr);
	// 连续失败按 2 的幂退避：Base、2×Base、4×Base……直到 MaxMs。
	static int64_t FailureRetryWindowMs(int ConsecutiveFailures);
	static void RecordFailure(int &ConsecutiveFailures);
	static void ClearFailure(int &ConsecutiveFailures);

	void AbortActiveRequests(bool ResetFetchingStates) noexcept;
	void AbortSocialRequests(bool ResetFetchingStates) noexcept;
	void BeginActiveQuery(const char *pPlayerName);
	void StartSearchRequest(const char *pPlayerName, SCacheEntry &Entry) noexcept;
	void StartModeRequest(const char *pPlayerName, SCacheEntry &Entry, EQmAxiomMode Mode) noexcept;
	void StartDdStatsRequest(const char *pPlayerName, SCacheEntry &Entry) noexcept;
	void ProcessSearchRequest();
	void ProcessPlayerSearchRequest();
	void ProcessClanSummaryRequest();
	void ProcessModeRequests();
	void ProcessDdStatsRequest();
	void FinishActiveQueryIfIdle();
	TCache::iterator FindOrCreateCacheEntry(const char *pPlayerName);
	void ProcessScoreboardRequests();
	void AbortScoreboardRequests() noexcept;
	std::shared_ptr<IQmAxiomHttpRequest> StartRequest(const char *pUrl, int TimeoutMs, const char *pApiKey = "") noexcept;
	void FailSearchRequest(SCacheEntry &Entry, const char *pReason) noexcept;
	void FailModeRequest(SCacheEntry &Entry, EQmAxiomMode Mode, const char *pReason) noexcept;
	void FailDdStatsRequest(SCacheEntry &Entry) noexcept;

protected:
	virtual int64_t CurrentTick() const noexcept;
	virtual const char *StatisticsPlayerName() const;
	virtual std::shared_ptr<IHttpRequest> CreateNativeRequest(const char *pUrl);
	virtual void SubmitNativeRequest(const std::shared_ptr<IHttpRequest> &pRequest);
	virtual bool SubmitDdStatsParseJob(const std::shared_ptr<CQmAxiomDdStatsParseJob> &pJob);

public:
	CQmAxiomScores() = default;
	explicit CQmAxiomScores(IQmAxiomHttp *pHttpOverride) :
		m_pHttpOverride(pHttpOverride)
	{
	}
	int Sizeof() const override { return sizeof(*this); }
	void OnUpdate() override;
	void OnReset() override;
	void OnShutdown() override;
	void OnStateChange(int NewState, int OldState) override;

	// 切换记分板模式只中止该模式的在途预取，保留另一模式和统计页缓存。
	void SetMode(EQmAxiomMode Mode);
	EQmAxiomMode Mode() const { return m_Mode; }

	void EnsureScoreboardQueried(const char *pPlayerName, int ClientId = -1) noexcept;
	// 玩家名精确查询：输入/回车触发，不跟随每次键盘输入自动请求。
	void SearchPlayerIdentity(const char *pQuery) noexcept;
	const SQmAxiomPlayerIdentitySearchResult &PlayerIdentitySearch() const { return m_PlayerSearchResult; }
	// 好友页打开或当前战队变更时调用；内部按 TTL 缓存。
	void EnsureClanSummary(const char *pClanName) noexcept;
	const SQmAxiomClanSummaryResult &ClanSummary() const { return m_ClanSummaryResult; }
	CQmAxiomRequestBudget &OpenApiBudget() { return m_OpenApiBudget; }
	// 统计页需要完整的双模式数据和 DDStats 时长。
	void EnsureQueried(const char *pPlayerName) noexcept;
	SQmAxiomLookupResult GetLookup(const char *pPlayerName, int ClientId = -1) const;
	void Refresh(const char *pPlayerName);
	// 测试可关闭外部 DDStats 请求，避免旧的 Axiom 请求断言被额外请求干扰。
	void SetDdStatsEnabled(bool Enabled)
	{
		if(Enabled != m_DdStatsEnabled)
			m_QueryWindow = {};
		m_DdStatsEnabled = Enabled;
	}
	const SQmAxiomPlayerResult *GetResult(const char *pPlayerName) const;
	const std::vector<SQmDdStatsGameType> *GetDdStatsGameTypes(const char *pPlayerName) const;
	// 该玩家是否有 Axiom 请求在飞（搜索或模式）。
	// 首次查询时缓存条目可能刚建立，UI 不能再依赖 GetResult() 非空来判定「正在同步」。
	bool IsFetchingPlayer(const char *pPlayerName) const;
	// 该玩家 Axiom 侧是否处于失败态（搜索或任一模式）。
	bool IsPlayerFailed(const char *pPlayerName) const;
	int64_t LastSuccessfulSyncTimestamp() const { return m_LastSuccessfulSyncTimestamp; }
	void LoadPersistentCache(const json_value *pRoot) noexcept;
	void WritePersistentCache(CJsonWriter &Writer) const;
	bool PersistentCacheDirty() const { return m_PersistentCacheDirty; }
	void ClearPersistentCacheDirty() { m_PersistentCacheDirty = false; }
};

#endif
