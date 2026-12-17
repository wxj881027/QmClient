#include "axiom_scores_data.h"

#include "qm_json_fields.h"

#include <base/math.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/http.h>
#include <engine/map.h>
#include <engine/shared/json.h>

#include <algorithm>
#include <limits>
#include <map>
#include <memory>

namespace
{
	constexpr float AXIOM_POPUP_HEIGHT = 390.0f;
	constexpr float AXIOM_POPUP_WIDTH = 360.0f;
	constexpr float AXIOM_POPUP_SCREEN_MARGIN = 5.0f;
	constexpr size_t MAX_AXIOM_JSON_BYTES = 8 * 1024 * 1024;
	constexpr unsigned long MAX_AXIOM_JSON_MEMORY = 32 * 1024 * 1024;
	constexpr unsigned MAX_AXIOM_SEARCH_RESULTS = 64;
	constexpr unsigned MAX_AXIOM_CLAN_RESULTS = 4096;
	constexpr unsigned MAX_AXIOM_DIFFICULTIES = 128;
	constexpr size_t MAX_AXIOM_PLAYER_NAME_BYTES = 256;
	constexpr size_t MAX_AXIOM_DIFFICULTY_NAME_BYTES = 192;
	constexpr size_t MAX_DDSTATS_GAMETYPE_NAME_BYTES = 256;

	// DDNet 社区信息里 Axiom 的服务器分类名，正好对应两个积分模式。
	constexpr const char *AXIOM_COMMUNITY_TYPE_GORES = "Gores";
	constexpr const char *AXIOM_COMMUNITY_TYPE_OTHER = "Other";
	// 分类缺失时的兜底：AXRace 服务器的名字里带 AXRace，Gores 服务器不带。
	constexpr const char *AXIOM_SERVER_NAME_MARKER = "AXRace";

	json_value *ParseResponse(const char *pData, size_t DataSize)
	{
		json_settings Settings{};
		Settings.max_memory = MAX_AXIOM_JSON_MEMORY;
		return JsonParseEx(&Settings, pData, DataSize, nullptr);
	}

	const json_value *JsonField(const json_value *pObject, const char *pName)
	{
		if(!pObject || pObject->type != json_object)
			return &json_value_none;
		const size_t NameLength = str_length(pName);
		for(unsigned Index = 0; Index < pObject->u.object.length; ++Index)
		{
			const auto &Entry = pObject->u.object.values[Index];
			if(Entry.name_length == NameLength && str_comp(Entry.name, pName) == 0)
				return Entry.value;
		}
		return &json_value_none;
	}

	bool ReadNonNegativeInteger(const json_value *pObject, const char *pName, int64_t &Out)
	{
		const json_value *pValue = JsonField(pObject, pName);
		if(pValue->type != json_integer || pValue->u.integer < 0)
			return false;
		Out = pValue->u.integer;
		return true;
	}

	bool ReadOptionalNonNegativeInteger(const json_value *pObject, const char *pName, std::optional<int64_t> &Out)
	{
		const json_value *pValue = JsonField(pObject, pName);
		// Axiom 对没有数据的难度会返回 null，缺失与 null 都表示「没有该统计」。
		if(pValue == &json_value_none || pValue->type == json_null)
		{
			Out.reset();
			return true;
		}
		if(pValue->type != json_integer || pValue->u.integer < 0)
			return false;
		Out = pValue->u.integer;
		return true;
	}

	bool ReadOptionalRank(const json_value *pObject, const char *pName, std::optional<int64_t> &Out)
	{
		const json_value *pValue = JsonField(pObject, pName);
		if(pValue == &json_value_none || pValue->type == json_null)
		{
			Out.reset();
			return true;
		}
		if(pValue->type != json_integer || pValue->u.integer <= 0)
			return false;
		Out = pValue->u.integer;
		return true;
	}

	bool ReadString(const json_value *pObject, const char *pName, std::string &Out, size_t MaxBytes, bool AllowEmpty = false)
	{
		const json_value *pValue = JsonField(pObject, pName);
		if(pValue->type != json_string)
			return false;
		const char *pText = json_string_get(pValue);
		if(!pText || (!AllowEmpty && pValue->u.string.length == 0) || pValue->u.string.length > MaxBytes || (size_t)str_length(pText) != pValue->u.string.length || !str_utf8_check(pText))
			return false;
		Out = pText;
		return true;
	}

	bool ReadOptionalString(const json_value *pObject, const char *pName, std::string &Out)
	{
		const json_value *pValue = JsonField(pObject, pName);
		if(pValue == &json_value_none || pValue->type == json_null)
		{
			Out.clear();
			return true;
		}
		return ReadString(pObject, pName, Out, MAX_AXIOM_PLAYER_NAME_BYTES, true);
	}

	EQmAxiomParseResult ParseSearchRoot(const json_value *pRoot, const char *pPlayerName, SQmAxiomSearchMatch &OutMatch)
	{
		if(!pRoot || pRoot->type != json_object || !pPlayerName || pPlayerName[0] == '\0' || !str_utf8_check(pPlayerName))
			return EQmAxiomParseResult::INVALID_RESPONSE;

		const json_value *pCode = JsonField(pRoot, "code");
		if(pCode->type != json_integer)
			return EQmAxiomParseResult::INVALID_RESPONSE;
		if(pCode->u.integer != 200)
			return EQmAxiomParseResult::API_ERROR;

		const json_value *pData = JsonField(pRoot, "data");
		const json_value *pResults = JsonField(pData, "results");
		if(pData->type != json_object || pResults->type != json_array || pResults->u.array.length > MAX_AXIOM_SEARCH_RESULTS)
			return EQmAxiomParseResult::INVALID_RESPONSE;

		bool Found = false;
		SQmAxiomSearchMatch Match;
		for(unsigned i = 0; i < pResults->u.array.length; ++i)
		{
			const json_value *pEntry = pResults->u.array.values[i];
			if(!pEntry || pEntry->type != json_object)
				continue;

			std::string PlayerName;
			std::string DummyName;
			if(!ReadString(pEntry, "player_name", PlayerName, MAX_AXIOM_PLAYER_NAME_BYTES) || !ReadOptionalString(pEntry, "dummy_name", DummyName))
				continue;
			if(PlayerName != pPlayerName && DummyName != pPlayerName)
				continue;

			const json_value *pUserId = JsonField(pEntry, "user_id");
			if(pUserId->type != json_integer || pUserId->u.integer <= 0)
				return EQmAxiomParseResult::INVALID_RESPONSE;

			if(Found && Match.m_UserId != pUserId->u.integer)
				return EQmAxiomParseResult::AMBIGUOUS;

			Found = true;
			Match.m_UserId = pUserId->u.integer;
			Match.m_PlayerName = std::move(PlayerName);
			Match.m_DummyName = std::move(DummyName);
		}

		if(!Found)
			return EQmAxiomParseResult::NOT_FOUND;

		OutMatch = std::move(Match);
		return EQmAxiomParseResult::SUCCESS;
	}

	EQmAxiomParseResult ParsePlayerSearchRoot(const json_value *pRoot, std::vector<SQmAxiomPlayerSearchMatch> &OutMatches)
	{
		if(!pRoot || pRoot->type != json_object)
			return EQmAxiomParseResult::INVALID_RESPONSE;

		const json_value *pCode = JsonField(pRoot, "code");
		if(pCode->type != json_integer)
			return EQmAxiomParseResult::INVALID_RESPONSE;
		if(pCode->u.integer != 200)
			return EQmAxiomParseResult::API_ERROR;

		const json_value *pData = JsonField(pRoot, "data");
		const json_value *pItems = JsonField(pData, "items");
		if(pData->type != json_object || pItems->type != json_array || pItems->u.array.length > MAX_AXIOM_SEARCH_RESULTS)
			return EQmAxiomParseResult::INVALID_RESPONSE;

		std::vector<SQmAxiomPlayerSearchMatch> vMatches;
		vMatches.reserve(pItems->u.array.length);
		for(unsigned Index = 0; Index < pItems->u.array.length; ++Index)
		{
			const json_value *pItem = pItems->u.array.values[Index];
			if(!pItem || pItem->type != json_object)
				return EQmAxiomParseResult::INVALID_RESPONSE;

			const json_value *pUser = JsonField(pItem, "user");
			const json_value *pUserId = JsonField(pUser, "user_id");
			if(pUser->type != json_object || pUserId->type != json_integer || pUserId->u.integer <= 0)
				return EQmAxiomParseResult::INVALID_RESPONSE;

			SQmAxiomPlayerSearchMatch Match;
			Match.m_UserId = pUserId->u.integer;
			if(!ReadOptionalString(JsonField(pUser, "player"), "name", Match.m_PlayerName) ||
				!ReadOptionalString(JsonField(pUser, "dummy"), "name", Match.m_DummyName))
			{
				return EQmAxiomParseResult::INVALID_RESPONSE;
			}
			if(Match.m_PlayerName.empty() && Match.m_DummyName.empty())
				continue;

			const bool Duplicate = std::any_of(vMatches.begin(), vMatches.end(), [&](const SQmAxiomPlayerSearchMatch &Existing) {
				return Existing.m_UserId == Match.m_UserId;
			});
			if(!Duplicate)
				vMatches.push_back(std::move(Match));
		}

		if(vMatches.empty())
			return EQmAxiomParseResult::NOT_FOUND;
		OutMatches.swap(vMatches);
		return EQmAxiomParseResult::SUCCESS;
	}

	EQmAxiomParseResult ParseClanRankingRoot(const json_value *pRoot, const char *pClanName, int64_t &OutMemberCount)
	{
		if(!pRoot || pRoot->type != json_object || !pClanName || pClanName[0] == '\0' || !str_utf8_check(pClanName))
			return EQmAxiomParseResult::INVALID_RESPONSE;

		const json_value *pCode = JsonField(pRoot, "code");
		if(pCode->type != json_integer)
			return EQmAxiomParseResult::INVALID_RESPONSE;
		if(pCode->u.integer != 200)
			return EQmAxiomParseResult::API_ERROR;

		const json_value *pData = JsonField(pRoot, "data");
		const json_value *pItems = JsonField(pData, "items");
		if(pData->type != json_object || pItems->type != json_array || pItems->u.array.length > MAX_AXIOM_CLAN_RESULTS)
			return EQmAxiomParseResult::INVALID_RESPONSE;

		for(unsigned Index = 0; Index < pItems->u.array.length; ++Index)
		{
			const json_value *pItem = pItems->u.array.values[Index];
			std::string Name;
			std::optional<int64_t> MemberCount;
			if(!pItem || pItem->type != json_object ||
				!ReadString(pItem, "name", Name, MAX_AXIOM_PLAYER_NAME_BYTES) ||
				!ReadOptionalNonNegativeInteger(pItem, "member_count", MemberCount))
			{
				return EQmAxiomParseResult::INVALID_RESPONSE;
			}
			if(str_comp_nocase(Name.c_str(), pClanName) != 0)
				continue;
			if(!MemberCount)
				return EQmAxiomParseResult::INVALID_RESPONSE;
			OutMemberCount = *MemberCount;
			return EQmAxiomParseResult::SUCCESS;
		}
		return EQmAxiomParseResult::NOT_FOUND;
	}

	EQmAxiomParseResult ParseInfoRoot(const json_value *pRoot, SQmAxiomModeScore &OutScore)
	{
		if(!pRoot || pRoot->type != json_object)
			return EQmAxiomParseResult::INVALID_RESPONSE;

		const json_value *pCode = JsonField(pRoot, "code");
		if(pCode->type != json_integer)
			return EQmAxiomParseResult::INVALID_RESPONSE;
		if(pCode->u.integer != 200)
			return EQmAxiomParseResult::API_ERROR;

		const json_value *pData = JsonField(pRoot, "data");
		const json_value *pPlayer = JsonField(pData, "player");
		const json_value *pDifficultyData = JsonField(pData, "difficultyData");
		if(pData->type != json_object || pPlayer->type != json_object || pDifficultyData->type != json_object || pDifficultyData->u.object.length > MAX_AXIOM_DIFFICULTIES)
			return EQmAxiomParseResult::INVALID_RESPONSE;

		SQmAxiomModeScore Score;
		if(!ReadString(pPlayer, "player_name", Score.m_PlayerName, MAX_AXIOM_PLAYER_NAME_BYTES) ||
			!ReadNonNegativeInteger(pPlayer, "points", Score.m_Points) ||
			!ReadOptionalRank(pPlayer, "global_rank", Score.m_GlobalRank) ||
			!ReadOptionalRank(pPlayer, "team_rank", Score.m_TeamRank) ||
			!ReadNonNegativeInteger(pPlayer, "total_play_time", Score.m_TotalPlayTime) ||
			!ReadNonNegativeInteger(pPlayer, "total_maps_completed", Score.m_TotalMapsCompleted) ||
			!ReadNonNegativeInteger(pPlayer, "performance_points", Score.m_PerformancePoints) ||
			!ReadNonNegativeInteger(pPlayer, "mileage", Score.m_Mileage))
		{
			return EQmAxiomParseResult::INVALID_RESPONSE;
		}

		Score.m_vDifficulties.reserve(pDifficultyData->u.object.length);
		for(unsigned i = 0; i < pDifficultyData->u.object.length; ++i)
		{
			const auto &Entry = pDifficultyData->u.object.values[i];
			const char *pName = Entry.name;
			const json_value *pDifficulty = Entry.value;
			if(!pName || Entry.name_length == 0 || Entry.name_length > MAX_AXIOM_DIFFICULTY_NAME_BYTES || (size_t)str_length(pName) != Entry.name_length || !str_utf8_check(pName) || !pDifficulty || pDifficulty->type != json_object)
				return EQmAxiomParseResult::INVALID_RESPONSE;

			const json_value *pStats = JsonField(pDifficulty, "stats");
			SQmAxiomDifficultyStats Difficulty;
			Difficulty.m_Name = pName;
			if(pStats->type != json_object ||
				!ReadNonNegativeInteger(pStats, "points", Difficulty.m_Points) ||
				!ReadOptionalRank(pStats, "global_rank", Difficulty.m_GlobalRank) ||
				!ReadOptionalRank(pStats, "team_rank", Difficulty.m_TeamRank) ||
				!ReadNonNegativeInteger(pStats, "completed_maps", Difficulty.m_CompletedMaps) ||
				!ReadNonNegativeInteger(pStats, "remaining_maps", Difficulty.m_RemainingMaps) ||
				!ReadOptionalNonNegativeInteger(pStats, "total_points", Difficulty.m_TotalPoints) ||
				!ReadOptionalNonNegativeInteger(pStats, "total_maps", Difficulty.m_TotalMaps))
			{
				return EQmAxiomParseResult::INVALID_RESPONSE;
			}
			Score.m_vDifficulties.push_back(std::move(Difficulty));
		}

		OutScore = std::move(Score);
		return EQmAxiomParseResult::SUCCESS;
	}

	EQmAxiomParseResult ParseDdStatsRoot(const json_value *pRoot, const char *pPlayerName, std::vector<SQmDdStatsGameType> &OutGameTypes)
	{
		if(!pRoot || pRoot->type != json_object || !pPlayerName || pPlayerName[0] == '\0' || !str_utf8_check(pPlayerName))
			return EQmAxiomParseResult::INVALID_RESPONSE;

		const json_value *pProfile = JsonField(pRoot, "profile");
		std::string ProfileName;
		if(!ReadString(pProfile, "name", ProfileName, MAX_AXIOM_PLAYER_NAME_BYTES) || str_comp_nocase(ProfileName.c_str(), pPlayerName) != 0)
			return EQmAxiomParseResult::INVALID_RESPONSE;

		const json_value *pGameTypes = JsonField(pRoot, "most_played_gametypes");
		if(pGameTypes->type != json_array || pGameTypes->u.array.length > QM_DDSTATS_MAX_GAME_TYPE_RECORDS)
			return EQmAxiomParseResult::INVALID_RESPONSE;

		OutGameTypes.clear();
		OutGameTypes.reserve(std::min(pGameTypes->u.array.length, QM_DDSTATS_MAX_GAME_TYPES));
		const auto Less = [](std::string_view Left, std::string_view Right) {
			return str_comp_nocase(Left.data(), Right.data()) < 0;
		};
		// 完整预留保证名字地址稳定；索引只在候选构建期间借用它们。
		std::map<std::string_view, size_t, decltype(Less)> Indices(Less);
		for(unsigned Index = 0; Index < pGameTypes->u.array.length; ++Index)
		{
			const json_value *pGameType = pGameTypes->u.array.values[Index];
			std::string Name;
			int64_t Seconds = 0;
			if(!ReadString(pGameType, "key", Name, MAX_DDSTATS_GAMETYPE_NAME_BYTES) || !ReadNonNegativeInteger(pGameType, "seconds_played", Seconds))
				return EQmAxiomParseResult::INVALID_RESPONSE;
			SQmDdStatsGameType GameType;
			GameType.m_Name = std::move(Name);
			GameType.m_PlayTimeSeconds = Seconds;
			const auto Existing = Indices.find(GameType.m_Name);
			if(Existing == Indices.end())
			{
				if(OutGameTypes.size() >= QM_DDSTATS_MAX_GAME_TYPES)
					return EQmAxiomParseResult::INVALID_RESPONSE;
				OutGameTypes.push_back(std::move(GameType));
				Indices.emplace(OutGameTypes.back().m_Name, OutGameTypes.size() - 1);
			}
			else
				OutGameTypes[Existing->second].m_PlayTimeSeconds = Seconds;
		}

		return EQmAxiomParseResult::SUCCESS;
	}
}

bool CQmAxiomRequestBudget::TryStart(int64_t Now, bool Authenticated)
{
	while(!m_RecentStarts.empty() && Now - m_RecentStarts.front() >= time_freq())
		m_RecentStarts.pop_front();
	if(Now < m_RetryAfter || m_RecentStarts.size() >= (Authenticated ? 10u : 3u))
		return false;
	m_RecentStarts.push_back(Now);
	return true;
}

void CQmAxiomRequestBudget::RateLimited(int64_t Now)
{
	m_RetryAfter = Now + time_freq();
}

const char *QmAxiomModeName(EQmAxiomMode Mode)
{
	switch(Mode)
	{
	case EQmAxiomMode::NONE:
		return "";
	case EQmAxiomMode::GORES:
		return "Gores";
	case EQmAxiomMode::AXRACE:
		return "AXRace";
	}
	return "";
}

EQmAxiomMode QmResolveAxiomModeFromServerContext(const SQmAxiomServerContext &Context)
{
	const char *pCommunityType = Context.m_pCommunityType;
	if(pCommunityType != nullptr && pCommunityType[0] != '\0')
	{
		if(str_comp_nocase(pCommunityType, AXIOM_COMMUNITY_TYPE_GORES) == 0)
			return EQmAxiomMode::GORES;
		if(str_comp_nocase(pCommunityType, AXIOM_COMMUNITY_TYPE_OTHER) == 0)
			return EQmAxiomMode::AXRACE;
	}

	const char *pServerName = Context.m_pServerName;
	if(pServerName != nullptr && str_find_nocase(pServerName, AXIOM_SERVER_NAME_MARKER) != nullptr)
		return EQmAxiomMode::AXRACE;

	return EQmAxiomMode::GORES;
}

const char *QmAxiomParseResultLabel(EQmAxiomParseResult Result)
{
	switch(Result)
	{
	case EQmAxiomParseResult::SUCCESS:
		return "";
	case EQmAxiomParseResult::NOT_FOUND:
		return "player not found";
	case EQmAxiomParseResult::AMBIGUOUS:
		return "ambiguous player name";
	case EQmAxiomParseResult::API_ERROR:
		return "api error";
	case EQmAxiomParseResult::INVALID_RESPONSE:
		return "invalid response";
	}
	return "";
}

std::string QmBuildAxiomMapInfoUrl(const char *pMapName, EQmAxiomMode Mode)
{
	char aEscaped[MAX_MAP_LENGTH * 3];
	EscapeUrl(aEscaped, pMapName);
	return std::string("https://api.axiom.teeworlds.cn/v1/open/map/info?mode=") + (Mode == EQmAxiomMode::GORES ? "gores" : "axrace") + "&map=" + aEscaped;
}

std::string QmBuildAxiomPointsUrl(const char *pPlayerName, EQmAxiomMode Mode)
{
	char aEncodedName[1024];
	EscapeUrl(aEncodedName, sizeof(aEncodedName), pPlayerName);
	char aUrl[1200];
	str_format(aUrl, sizeof(aUrl), "https://api.axiom.teeworlds.cn/v1/open/user/points?mode=%s&name=%s", Mode == EQmAxiomMode::GORES ? "gores" : "axrace", aEncodedName);
	return aUrl;
}

EQmAxiomParseResult QmParseAxiomPointsResponse(const char *pData, size_t DataSize, const char *pPlayerName, EQmAxiomMode Mode, int64_t &OutPoints)
try
{
	if(!pData || DataSize == 0 || DataSize > MAX_AXIOM_JSON_BYTES || !pPlayerName || pPlayerName[0] == '\0')
		return EQmAxiomParseResult::INVALID_RESPONSE;
	const std::unique_ptr<json_value, decltype(&json_value_free)> pRoot(ParseResponse(pData, DataSize), json_value_free);
	const json_value *pCode = JsonField(pRoot.get(), "code");
	if(pCode->type != json_integer)
		return EQmAxiomParseResult::INVALID_RESPONSE;
	if(pCode->u.integer == 404)
		return EQmAxiomParseResult::NOT_FOUND;
	if(pCode->u.integer != 200)
		return EQmAxiomParseResult::API_ERROR;
	const json_value *pPayload = JsonField(pRoot.get(), "data");
	const json_value *pUser = JsonField(pPayload, "user");
	const json_value *pMain = JsonField(JsonField(pUser, "player"), "name");
	const json_value *pDummy = JsonField(JsonField(pUser, "dummy"), "name");
	const bool NameMatches = qm_json::TextEquals(pMain, pPlayerName) || qm_json::TextEquals(pDummy, pPlayerName);
	const json_value *pMode = JsonField(pPayload, "mode");
	if(!NameMatches || !qm_json::Text(pMode, false) || str_comp_nocase(json_string_get(pMode), QmAxiomModeName(Mode)) != 0 ||
		!ReadNonNegativeInteger(pPayload, "points", OutPoints))
		return EQmAxiomParseResult::INVALID_RESPONSE;
	return EQmAxiomParseResult::SUCCESS;
}
catch(...)
{
	return EQmAxiomParseResult::INVALID_RESPONSE;
}

std::string QmBuildAxiomSearchUrl(const char *pPlayerName)
{
	char aEncodedName[1024];
	EscapeUrl(aEncodedName, sizeof(aEncodedName), pPlayerName ? pPlayerName : "");
	char aUrl[1400];
	str_format(aUrl, sizeof(aUrl), "https://api.axiom.teeworlds.cn/v1/query/search?q=%s&search_type=player&page=1&limit=18", aEncodedName);
	return aUrl;
}

std::string QmBuildAxiomPlayerSearchUrl(const char *pQuery)
{
	char aEncodedQuery[1024];
	EscapeUrl(aEncodedQuery, sizeof(aEncodedQuery), pQuery ? pQuery : "");
	char aUrl[1400];
	str_format(aUrl, sizeof(aUrl), "https://api.axiom.teeworlds.cn/v1/open/search?q=%s&page=1&limit=18", aEncodedQuery);
	return aUrl;
}

std::string QmBuildAxiomClanRankingUrl()
{
	// 开放接口没有按名称查战队的参数；一次取完整榜单，客户端按名称精确匹配并缓存。
	return "https://api.axiom.teeworlds.cn/v1/open/ranking/clan/top?mode=gores&page=1&limit=500";
}

std::string QmBuildAxiomInfoUrl(int64_t UserId, EQmAxiomMode Mode)
{
	char aUrl[256];
	str_format(aUrl, sizeof(aUrl), "https://api.axiom.teeworlds.cn/v1/query/user/info?user_id=%lld&mode=%s", (long long)UserId, QmAxiomModeName(Mode));
	return aUrl;
}

std::string QmBuildDdStatsPlayerUrl(const char *pPlayerName)
{
	char aEncodedName[1024];
	EscapeUrl(aEncodedName, sizeof(aEncodedName), pPlayerName ? pPlayerName : "");
	char aUrl[1400];
	str_format(aUrl, sizeof(aUrl), "https://ddstats.tw/player/json?player=%s", aEncodedName);
	return aUrl;
}

EQmAxiomParseResult QmParseAxiomSearchResponse(const char *pData, size_t DataSize, const char *pPlayerName, SQmAxiomSearchMatch &OutMatch) noexcept
try
{
	if(!pData || DataSize == 0 || DataSize > MAX_AXIOM_JSON_BYTES)
		return EQmAxiomParseResult::INVALID_RESPONSE;
	const std::unique_ptr<json_value, decltype(&json_value_free)> pRoot(ParseResponse(pData, DataSize), json_value_free);
	if(!pRoot)
		return EQmAxiomParseResult::INVALID_RESPONSE;
	return ParseSearchRoot(pRoot.get(), pPlayerName, OutMatch);
}
catch(...)
{
	return EQmAxiomParseResult::INVALID_RESPONSE;
}

EQmAxiomParseResult QmParseAxiomPlayerSearchResponse(const char *pData, size_t DataSize, std::vector<SQmAxiomPlayerSearchMatch> &OutMatches) noexcept
try
{
	if(!pData || DataSize == 0 || DataSize > MAX_AXIOM_JSON_BYTES)
		return EQmAxiomParseResult::INVALID_RESPONSE;
	const std::unique_ptr<json_value, decltype(&json_value_free)> pRoot(ParseResponse(pData, DataSize), json_value_free);
	if(!pRoot)
		return EQmAxiomParseResult::INVALID_RESPONSE;
	return ParsePlayerSearchRoot(pRoot.get(), OutMatches);
}
catch(...)
{
	return EQmAxiomParseResult::INVALID_RESPONSE;
}

EQmAxiomParseResult QmParseAxiomClanRankingResponse(const char *pData, size_t DataSize, const char *pClanName, int64_t &OutMemberCount) noexcept
try
{
	if(!pData || DataSize == 0 || DataSize > MAX_AXIOM_JSON_BYTES)
		return EQmAxiomParseResult::INVALID_RESPONSE;
	const std::unique_ptr<json_value, decltype(&json_value_free)> pRoot(ParseResponse(pData, DataSize), json_value_free);
	if(!pRoot)
		return EQmAxiomParseResult::INVALID_RESPONSE;
	return ParseClanRankingRoot(pRoot.get(), pClanName, OutMemberCount);
}
catch(...)
{
	return EQmAxiomParseResult::INVALID_RESPONSE;
}

EQmAxiomParseResult QmParseAxiomInfoResponse(const char *pData, size_t DataSize, SQmAxiomModeScore &OutScore) noexcept
try
{
	if(!pData || DataSize == 0 || DataSize > MAX_AXIOM_JSON_BYTES)
		return EQmAxiomParseResult::INVALID_RESPONSE;
	const std::unique_ptr<json_value, decltype(&json_value_free)> pRoot(ParseResponse(pData, DataSize), json_value_free);
	if(!pRoot)
		return EQmAxiomParseResult::INVALID_RESPONSE;
	return ParseInfoRoot(pRoot.get(), OutScore);
}
catch(...)
{
	return EQmAxiomParseResult::INVALID_RESPONSE;
}

EQmAxiomParseResult QmParseDdStatsPlayerResponse(const char *pData, size_t DataSize, const char *pPlayerName, std::vector<SQmDdStatsGameType> &OutGameTypes) noexcept
try
{
	if(!pData || DataSize == 0 || DataSize > MAX_AXIOM_JSON_BYTES)
		return EQmAxiomParseResult::INVALID_RESPONSE;
	const std::unique_ptr<json_value, decltype(&json_value_free)> pRoot(ParseResponse(pData, DataSize), json_value_free);
	if(!pRoot)
		return EQmAxiomParseResult::INVALID_RESPONSE;
	// 先准备完整候选；后续条目非法或分配失败时不发布半份列表。
	std::vector<SQmDdStatsGameType> vGameTypes;
	const EQmAxiomParseResult Result = ParseDdStatsRoot(pRoot.get(), pPlayerName, vGameTypes);
	if(Result == EQmAxiomParseResult::SUCCESS)
		OutGameTypes.swap(vGameTypes);
	return Result;
}
catch(...)
{
	return EQmAxiomParseResult::INVALID_RESPONSE;
}

bool QmAxiomResponseIsCurrent(uint64_t CurrentGeneration, uint64_t ResponseGeneration, std::string_view CurrentPlayerName, std::string_view ResponsePlayerName)
{
	return CurrentGeneration == ResponseGeneration && CurrentPlayerName == ResponsePlayerName;
}

SQmAxiomPopupSize QmAxiomPopupSize(float ScreenWidth, float ScreenHeight)
{
	const float MaxWidth = std::max(0.0f, ScreenWidth - AXIOM_POPUP_SCREEN_MARGIN * 2.0f);
	const float MaxHeight = std::max(0.0f, ScreenHeight - AXIOM_POPUP_SCREEN_MARGIN * 2.0f);
	return {std::min(AXIOM_POPUP_WIDTH, MaxWidth), std::min(AXIOM_POPUP_HEIGHT, MaxHeight)};
}
