#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BESTCLIENT_DETECTION_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BESTCLIENT_DETECTION_H

#include <base/types.h>

#include <engine/shared/protocol.h>

#include <array>
#include <bitset>
#include <chrono>
#include <memory>
#include <optional>
#include <string_view>

class IEngine;
class IHttp;
class IHttpRequest;

namespace bestclient
{
	using TPlayers = std::array<std::array<char, MAX_NAME_LENGTH>, MAX_CLIENTS>;
	using TMatches = std::bitset<MAX_CLIENTS>;
	inline constexpr size_t MAX_BYTES = 8 * 1024 * 1024;
	inline constexpr std::chrono::seconds REFRESH{30};

	// 只返回发起请求时所在服务器的匹配位。空集合有效，解析失败返回空 optional。
	std::optional<TMatches> Parse(std::string_view Json, const NETADDR &Server, const TPlayers &Players);

	class CDetection
	{
		class CParseJob;
		using TTime = std::chrono::nanoseconds;
		std::shared_ptr<IHttpRequest> m_pRequest;
		std::shared_ptr<CParseJob> m_pJob;
		std::weak_ptr<IHttpRequest> m_pCancelling;
		NETADDR m_Server{};
		TPlayers m_Players{};
		TMatches m_StillPresent;
		TMatches m_Matches;
		TTime m_Requested{};
		TTime m_Next{};
		TTime m_ServiceLimit{};
		TTime m_Expires{};
		unsigned m_Failures = 0;

		void Failed(TTime Now, int64_t RetryAfter = 0);

	public:
		void Reset();
		void OnSnapshot(const NETADDR &Server, const TPlayers &Players);
		void Update(const NETADDR *pServer, IHttp &Http, IEngine &Engine, TTime Now);
		bool Matches(int ClientId, std::string_view Name, TTime Now) const;
	};
}

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_BESTCLIENT_DETECTION_H
