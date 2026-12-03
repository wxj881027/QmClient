#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_AXIOM_SCORES_DATA_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_AXIOM_SCORES_DATA_H

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// 计分板、选图菜单与服务器浏览器共用开放平台的请求额度。
class CQmAxiomRequestBudget
{
	std::deque<int64_t> m_RecentStarts;
	int64_t m_RetryAfter = 0;

public:
	bool TryStart(int64_t Now, bool Authenticated);
	void RateLimited(int64_t Now);
};

enum class EQmAxiomMode
{
	NONE,
	GORES,
	AXRACE,
};

// 判断当前服务器属于 Axiom 的哪个积分模式所需的最小环境信息。
struct SQmAxiomServerContext
{
	const char *m_pCommunityType;
	const char *m_pServerName;
};

// 依据服务器社区分类/名称推断 Axiom 积分模式(无法判定返回 NONE)。
EQmAxiomMode QmResolveAxiomModeFromServerContext(const SQmAxiomServerContext &Context);

enum class EQmAxiomParseResult
{
	SUCCESS,
	NOT_FOUND,
	AMBIGUOUS,
	API_ERROR,
	INVALID_RESPONSE,
};

struct SQmAxiomSearchMatch
{
	int64_t m_UserId = 0;
	std::string m_PlayerName;
	std::string m_DummyName;
};

// 好友面板的按名查询只取用户身份，不触发积分/DDStats 预取。
struct SQmAxiomPlayerSearchMatch
{
	int64_t m_UserId = 0;
	std::string m_PlayerName;
	std::string m_DummyName;
};

struct SQmAxiomDifficultyStats
{
	std::string m_Name;
	int64_t m_Points = 0;
	std::optional<int64_t> m_GlobalRank;
	std::optional<int64_t> m_TeamRank;
	int64_t m_CompletedMaps = 0;
	int64_t m_RemainingMaps = 0;
	std::optional<int64_t> m_TotalPoints;
	std::optional<int64_t> m_TotalMaps;
};

struct SQmAxiomModeScore
{
	std::string m_PlayerName;
	int64_t m_Points = 0;
	std::optional<int64_t> m_GlobalRank;
	std::optional<int64_t> m_TeamRank;
	int64_t m_TotalPlayTime = 0;
	int64_t m_TotalMapsCompleted = 0;
	int64_t m_PerformancePoints = 0;
	int64_t m_Mileage = 0;
	std::vector<SQmAxiomDifficultyStats> m_vDifficulties;
};

struct SQmDdStatsGameType
{
	std::string m_Name;
	int64_t m_PlayTimeSeconds = 0;
};

// 在线与持久化共用类型预算；重复记录另设扫描上限，避免按原始数量扩容。
constexpr unsigned QM_DDSTATS_MAX_GAME_TYPES = 1024;
constexpr unsigned QM_DDSTATS_MAX_GAME_TYPE_RECORDS = 4096;

struct SQmAxiomPopupSize
{
	float m_Width = 0.0f;
	float m_Height = 0.0f;
};

const char *QmAxiomModeName(EQmAxiomMode Mode);
// 把解析结果翻成可显示的简短原因；SUCCESS 返回空串。
const char *QmAxiomParseResultLabel(EQmAxiomParseResult Result);
std::string QmBuildAxiomMapInfoUrl(const char *pMapName, EQmAxiomMode Mode);
std::string QmBuildAxiomPointsUrl(const char *pPlayerName, EQmAxiomMode Mode);
EQmAxiomParseResult QmParseAxiomPointsResponse(const char *pData, size_t DataSize, const char *pPlayerName, EQmAxiomMode Mode, int64_t &OutPoints);
std::string QmBuildAxiomSearchUrl(const char *pPlayerName);
std::string QmBuildAxiomPlayerSearchUrl(const char *pQuery);
std::string QmBuildAxiomClanRankingUrl();
std::string QmBuildAxiomInfoUrl(int64_t UserId, EQmAxiomMode Mode);
std::string QmBuildDdStatsPlayerUrl(const char *pPlayerName);
// 失败保留调用方输出；分配异常按 INVALID_RESPONSE 交给既有失败回退。
EQmAxiomParseResult QmParseAxiomSearchResponse(const char *pData, size_t DataSize, const char *pPlayerName, SQmAxiomSearchMatch &OutMatch) noexcept;
EQmAxiomParseResult QmParseAxiomPlayerSearchResponse(const char *pData, size_t DataSize, std::vector<SQmAxiomPlayerSearchMatch> &OutMatches) noexcept;
EQmAxiomParseResult QmParseAxiomClanRankingResponse(const char *pData, size_t DataSize, const char *pClanName, int64_t &OutMemberCount) noexcept;
EQmAxiomParseResult QmParseAxiomInfoResponse(const char *pData, size_t DataSize, SQmAxiomModeScore &OutScore) noexcept;
EQmAxiomParseResult QmParseDdStatsPlayerResponse(const char *pData, size_t DataSize, const char *pPlayerName, std::vector<SQmDdStatsGameType> &OutGameTypes) noexcept;
bool QmAxiomResponseIsCurrent(uint64_t CurrentGeneration, uint64_t ResponseGeneration, std::string_view CurrentPlayerName, std::string_view ResponsePlayerName);
SQmAxiomPopupSize QmAxiomPopupSize(float ScreenWidth, float ScreenHeight);

#endif
