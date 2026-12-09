#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_DDNET_PLAYER_SEARCH_DATA_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_DDNET_PLAYER_SEARCH_DATA_H

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

enum class EQmDdnetPlayerSearchStatus
{
	NOT_REQUESTED,
	FETCHING,
	READY,
	NOT_FOUND,
	HTTP_ERROR,
	INVALID_RESPONSE,
};

struct SQmDdnetPlayerSearchResult
{
	EQmDdnetPlayerSearchStatus m_Status = EQmDdnetPlayerSearchStatus::NOT_REQUESTED;
	std::string m_Query;
	std::string m_PlayerName;
	int64_t m_Points = 0;
	std::string m_ErrorDetail;
};

struct SQmDdnetPlayerFollowCandidate
{
	const char *m_pName = nullptr;
	std::optional<int64_t> m_Points;
	EQmDdnetPlayerSearchStatus m_Status = EQmDdnetPlayerSearchStatus::NOT_REQUESTED;
};

// 名字取自已提交的输入，DDNet 只补充该名字的积分。返回的名字借用 Result。
SQmDdnetPlayerFollowCandidate QmDdnetPlayerFollowCandidate(const SQmDdnetPlayerSearchResult &Result, const char *pInput);

// 官方 DDNet 只按精确名字返回一个玩家对象；空对象表示查无此人。
std::string QmBuildDdnetPlayerSearchUrl(const char *pPlayerName);
EQmDdnetPlayerSearchStatus QmParseDdnetPlayerSearchResponse(std::string_view Response, SQmDdnetPlayerSearchResult &OutResult) noexcept;

#endif
