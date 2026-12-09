#include "ddnet_player_search_data.h"

#include <base/system.h>

#include <engine/http.h>
#include <engine/shared/json.h>
#include <engine/shared/protocol.h>

#include <memory>
#include <utility>

namespace
{
	constexpr size_t MAX_DDNET_PLAYER_SEARCH_NAME_BYTES = 128;
	// json2 返回完整玩家档案（含所有地图），高积分玩家的响应可超过 1 MB。
	constexpr size_t MAX_DDNET_PLAYER_SEARCH_JSON_BYTES = 2 * 1024 * 1024;

	const json_value *JsonField(const json_value *pObject, const char *pName)
	{
		return pObject != nullptr && pObject->type == json_object ? json_object_get(pObject, pName) : nullptr;
	}

	bool ReadText(const json_value *pValue, size_t MaxBytes, std::string &Out)
	{
		if(pValue == nullptr || pValue->type != json_string || pValue->u.string.length > MaxBytes || pValue->u.string.ptr == nullptr)
			return false;
		Out.assign(pValue->u.string.ptr, pValue->u.string.length);
		return true;
	}
}

SQmDdnetPlayerFollowCandidate QmDdnetPlayerFollowCandidate(const SQmDdnetPlayerSearchResult &Result, const char *pInput)
{
	if(Result.m_Query.empty() || Result.m_Query.size() >= MAX_NAME_LENGTH || !str_utf8_check(Result.m_Query.c_str()))
		return {};
	char aInput[MAX_NAME_LENGTH];
	str_copy(aInput, str_utf8_skip_whitespaces(pInput != nullptr ? pInput : ""));
	str_utf8_trim_right(aInput);
	if(Result.m_Query != aInput)
		return {};

	SQmDdnetPlayerFollowCandidate Candidate{Result.m_Query.c_str(), std::nullopt, Result.m_Status};
	if(Result.m_Status == EQmDdnetPlayerSearchStatus::READY)
	{
		if(Result.m_PlayerName == Result.m_Query)
			Candidate.m_Points = Result.m_Points;
		else
			Candidate.m_Status = EQmDdnetPlayerSearchStatus::INVALID_RESPONSE;
	}
	return Candidate;
}

std::string QmBuildDdnetPlayerSearchUrl(const char *pPlayerName)
{
	char aEncodedName[512];
	EscapeUrl(aEncodedName, sizeof(aEncodedName), pPlayerName != nullptr ? pPlayerName : "");
	std::string Url = "https://ddnet.org/players/?json2=";
	Url.append(aEncodedName);
	return Url;
}

EQmDdnetPlayerSearchStatus QmParseDdnetPlayerSearchResponse(std::string_view Response, SQmDdnetPlayerSearchResult &OutResult) noexcept
try
{
	OutResult.m_PlayerName.clear();
	OutResult.m_Points = 0;
	OutResult.m_ErrorDetail.clear();

	if(Response.empty() || Response.size() > MAX_DDNET_PLAYER_SEARCH_JSON_BYTES)
		return EQmDdnetPlayerSearchStatus::INVALID_RESPONSE;

	json_settings Settings{};
	char aError[json_error_max] = {};
	const std::unique_ptr<json_value, decltype(&json_value_free)> pRoot(
		JsonParseEx(&Settings, Response.data(), Response.size(), aError), json_value_free);
	if(!pRoot || pRoot->type != json_object)
		return EQmDdnetPlayerSearchStatus::INVALID_RESPONSE;

	const json_value *pPlayer = JsonField(pRoot.get(), "player");
	std::string PlayerName;
	if(!ReadText(pPlayer, MAX_DDNET_PLAYER_SEARCH_NAME_BYTES, PlayerName) || PlayerName.empty())
		return EQmDdnetPlayerSearchStatus::NOT_FOUND;

	const json_value *pPoints = JsonField(pRoot.get(), "points");
	const json_value *pTotalPoints = JsonField(pPoints, "points");
	if(pTotalPoints == nullptr || pTotalPoints->type != json_integer || pTotalPoints->u.integer < 0)
		return EQmDdnetPlayerSearchStatus::INVALID_RESPONSE;

	OutResult.m_PlayerName = std::move(PlayerName);
	OutResult.m_Points = pTotalPoints->u.integer;
	return EQmDdnetPlayerSearchStatus::READY;
}
catch(...)
{
	return EQmDdnetPlayerSearchStatus::INVALID_RESPONSE;
}
