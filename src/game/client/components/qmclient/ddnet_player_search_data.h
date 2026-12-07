#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_DDNET_PLAYER_SEARCH_DATA_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_DDNET_PLAYER_SEARCH_DATA_H

#include <cstdint>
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

// 官方 DDNet 只按精确名字返回一个玩家对象；空对象表示查无此人。
std::string QmBuildDdnetPlayerSearchUrl(const char *pPlayerName);
EQmDdnetPlayerSearchStatus QmParseDdnetPlayerSearchResponse(std::string_view Response, SQmDdnetPlayerSearchResult &OutResult) noexcept;

#endif
