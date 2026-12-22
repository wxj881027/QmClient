#include "bestclient_detection.h"

#include "qm_json_fields.h"

#include <base/log.h>
#include <base/secure.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/engine.h>
#include <engine/http.h>
#include <engine/shared/jobs.h>
#include <engine/shared/json.h>

#include <algorithm>
#include <cstring>
#include <utility>

namespace bestclient
{
	// BestProjectTeam/BestClient 的 clientindicator/indicator_server_ca.h，IP SAN 为 150.241.70.188。
	static constexpr char URL[] = "https://150.241.70.188:8779/users.json";
	static constexpr char CA[] = R"PEM(-----BEGIN CERTIFICATE-----
MIIFJDCCAwygAwIBAgIUDIQypHi5dY9BpJSB8kOkjIW7rnkwDQYJKoZIhvcNAQEL
BQAwGTEXMBUGA1UEAwwOMTUwLjI0MS43MC4xODgwHhcNMjYxMDIwMTQ0NDI4WhcN
MzYxMDE3MTQ0NDI4WjAZMRcwFQYDVQQDDA4xNTAuMjQxLjcwLjE4ODCCAiIwDQYJ
KoZIhvcNAQEBBQADggIPADCCAgoCggIBAM9vg24fKTLqcBu5ejC8onRSkK3MYUCt
DFSn3VGK5Jk61O82hy9yBYrV+KueSyHzYCLbzOxbQMZKONUdKicZdRYE8GbIhnXX
U4Rhrnxrcpn5Azyrs4hrwpo2GWHYNoU5mHWqaVQcIiRj2bQgtmT+uxSVRWSmwZ0H
54uJSkc4ai1HXYZAm2FZTencT4pyYTr/o93Vg7db35oj1yfYCd+JSI0W4GP9yVbO
3BgJWLCiJ3m9lIdNjbxOdYWXPK9kFO+xoKS5u7Ztc/Xn6cq7ZAST0mFTY8QO0pKT
aS7xaaNRMIGi8XdAP9hFPDZ4Wb8sGqAcbz+bDWBYYYW/4c8tDj2wsfLDFMn7vxXI
NOFhyMEVnOM3vD1tnUwBhnx7+rMIhN55VI35RtAX8HyilQhUujx/a+ze+M5rltBF
S6OalOa2vwdTQ2Pq2ircmllWCBNSYRkQ1lmBEMZU5EhDp+p5QlnQQqfaFYCN8n9k
qMSCsEICNJyB4x8KspSyC8+ITTz+nyI8Y0m5qCcXS8H5Fa2zAx7VXhBx5wdICaud
YMAD0QPVVIigEahaf7s06ozOD5VN/8fYbzeDYgD59fhtlaXka3F/mZIfW5honMt7
/mjY4Sm9y1IcXKwPHu1eVlHvBzmWBiq+x28AO62HYYtivhA5FsF7+0xwfkqBJz8y
d4k5f0UwHV0bAgMBAAGjZDBiMB0GA1UdDgQWBBQ0Q6cJ0iuiUTHQ0Adoz9fxOT6L
aDAfBgNVHSMEGDAWgBQ0Q6cJ0iuiUTHQ0Adoz9fxOT6LaDAPBgNVHRMBAf8EBTAD
AQH/MA8GA1UdEQQIMAaHBJbxRrwwDQYJKoZIhvcNAQELBQADggIBAM2HyodvTKpc
9oTXbGeh32An3zZQtlJeOUjV4qyy1FyvxTVdr1AF3zhkO/t+zOWgrRncldqOQp6V
634YCaDxqq0iqewodBVV63AoC4l5hxxW8dhIpfB3JVTQrTn4ady2OsUVS/8GvV5F
bunqXpr3dMYSSakFX/wbEYWAqXBKVw9+SEyXrAKfE012TMbAdUiV9NKySFd90UeJ
lMkXtusbEsyyEGTH/2SaqzDA+ybd8//X49aWf1OMw46RrU1q0LgnoXOCQCO5rzWY
eGKxD74YrH4K2sMPZUgYlgKjmtLbn9ofLkx+NSiy0rDJB2qoOj6dF3b5m/elaHAD
VnDp59iCzio7Qu9PLfaWl2k+9uhJkWvszIj2F/SpMYxGgq0rut5sjmExHEr7jPku
VYz1W2dWgXNG3mKD5eVPQvNvv8nVR1Orm1ZtR4Su/ijQrFWcZkVbFWcEQ2+Dko2v
GMB9g9BxkvVZ015jrat7BJ3T2jfkOnIlabml/3987OXKi4WGlvPYPTBKXmyzk52k
FVpnwxmgbxQOZ+R2kkb2Uh9M7F+CLXbfmADLwhYzzufZsXkXr5wQocz2q1MsjOPX
wp+kS8/0njYJ0Wqpu4dpnPKkJ0PjuweI6plnBuBYLfA7AhjBGw1/rV8tbSryTbqk
JMRF32qui2SI+JV7fIUf3FAHP03CB7Q6
-----END CERTIFICATE-----
)PEM";

	static constexpr unsigned MAX_RECORDS = 5000;

	// 与 DDNet 的地址解析共用同一套 IPv4/IPv6 规则。地址不能靠 DNS 推测或省略端口。
	static std::optional<NETADDR> Address(std::string_view Value)
	{
		if(Value.empty() || Value.size() > 128 || Value.back() == ',' || Value.find('\0') != Value.npos)
			return {};
		std::optional<NETADDR> Result;
		while(!Value.empty())
		{
			const auto Comma = Value.find(',');
			auto Token = Value.substr(0, Comma);
			const auto Start = Token.find_first_not_of(" \r\n\t");
			if(Start == Token.npos)
				return {};
			Token = Token.substr(Start, Token.find_last_not_of(" \r\n\t") + 1 - Start);
			char aText[129]{};
			std::memcpy(aText, Token.data(), Token.size());
			NETADDR Parsed;
			if(net_addr_from_url(&Parsed, aText, nullptr, 0) && net_addr_from_str(&Parsed, aText))
				return {};
			Parsed.type &= ~NETTYPE_TW7;
			if(!Parsed.port || (Result && Parsed != *Result))
				return {};
			Result = Parsed;
			if(Comma == Value.npos)
				break;
			Value.remove_prefix(Comma + 1);
		}
		return Result;
	}

	class CReader
	{
		NETADDR m_Server;
		const TPlayers &m_Players;
		unsigned m_Count = 0;
		TMatches m_Seen;
		TMatches m_Matched;

		bool Add(bool Here, std::string_view Name, bool Valid = true)
		{
			if(++m_Count > MAX_RECORDS || Name.size() > 64 || Name.find('\0') != Name.npos)
				return false;
			if(!Here || Name.empty() || Name.size() >= MAX_NAME_LENGTH)
				return true;
			int Found = -1;
			for(int Id = 0; Id < MAX_CLIENTS; ++Id)
			{
				if(Name != m_Players[Id].data())
					continue;
				if(Found >= 0)
					return true;
				Found = Id;
			}
			if(Found >= 0)
			{
				m_Matched[Found] = Valid && !m_Seen[Found];
				m_Seen.set(Found);
			}
			return true;
		}

		// 不让重复字段靠出现顺序决定身份。子对象声明的服务器也必须与所在分组一致。
		bool CheckFields(const json_value &Object, bool Here) const
		{
			constexpr std::string_view aFields[] = {"server", "address", "server_address", "name", "player_name", "players", "fake"};
			unsigned Seen = 0;
			for(unsigned i = 0; i < Object.u.object.length; ++i)
			{
				const auto &Entry = Object.u.object.values[i];
				const std::string_view Key(Entry.name, Entry.name_length);
				for(unsigned j = 0; j < std::size(aFields); ++j)
				{
					if(Key != aFields[j])
						continue;
					if(Seen & (1u << j))
						return false;
					Seen |= 1u << j;
					if(Here && j < 3 && (!qm_json::Text(Entry.value, false) || Address(Entry.value->u.string.ptr) != m_Server))
						return false;
					break;
				}
			}
			return true;
		}

		bool NamedPlayer(bool Here, const json_value &Object)
		{
			if(!CheckFields(Object, Here))
				return false;
			const auto *pName = qm_json::Field(&Object, "name");
			const auto *pAlias = qm_json::Field(&Object, "player_name");
			const auto *pFake = qm_json::Field(&Object, "fake");
			if(pName->type == json_none)
				pName = pAlias;
			if(!qm_json::Text(pName, false) || (pAlias->type != json_none && !qm_json::Text(pAlias, false)))
				return false;
			if(pAlias->type != json_none && !qm_json::TextEquals(pAlias, pName->u.string.ptr))
				return Add(Here, pName->u.string.ptr, false) && Add(Here, pAlias->u.string.ptr, false);
			const bool Eligible = pFake->type == json_none || (pFake->type == json_boolean && !pFake->u.boolean);
			return Add(Here, pName->u.string.ptr, Eligible);
		}

		static bool HasName(const json_value &Object)
		{
			return qm_json::Field(&Object, "name")->type != json_none || qm_json::Field(&Object, "player_name")->type != json_none;
		}

		bool Player(bool Here, const json_value &Value)
		{
			if(Value.type == json_string)
				return qm_json::Text(&Value, false) && Add(Here, Value.u.string.ptr);
			if(Value.type != json_object || Value.u.object.length > MAX_RECORDS)
				return false;
			if(HasName(Value))
				return NamedPlayer(Here, Value);
			if(!CheckFields(Value, Here))
				return false;
			for(unsigned i = 0; i < Value.u.object.length; ++i)
			{
				const auto &Entry = Value.u.object.values[i];
				const std::string_view Key(Entry.name, Entry.name_length);
				if(Key == "version" || Key == "developer" || Key == "fake" || Key == "light" ||
					Key == "address" || Key == "server" || Key == "server_address" || Key == "players")
					continue;
				const auto &Item = *Entry.value;
				if(Item.type == json_object)
				{
					if(!NamedPlayer(Here, Item))
						return false;
				}
				else if(Item.type == json_string)
				{
					if(!qm_json::Text(&Item, false) || !Add(Here, Item.u.string.ptr))
						return false;
				}
				else if(!Add(Here, Key, Item.type == json_boolean && Item.u.boolean))
					return false;
			}
			return true;
		}

		bool Players(bool Here, const json_value &Value)
		{
			if(Value.type == json_object)
			{
				const auto *pNested = qm_json::Field(&Value, "players");
				if(pNested->type == json_none)
					return Player(Here, Value);
				if(!CheckFields(Value, Here))
					return false;
				if(pNested->type == json_object)
					return Player(Here, *pNested);
				return pNested->type == json_array && Players(Here, *pNested);
			}
			if(Value.type != json_array || Value.u.array.length > MAX_RECORDS)
				return false;
			for(unsigned i = 0; i < Value.u.array.length; ++i)
				if(!Player(Here, *Value.u.array.values[i]))
					return false;
			return true;
		}

		bool ServerEntry(const json_value &Entry)
		{
			std::optional<NETADDR> Server;
			for(const char *pKey : {"server_address", "address", "server"})
			{
				const auto *pAddress = qm_json::Field(&Entry, pKey);
				if(pAddress->type == json_none)
					continue;
				if(!qm_json::Text(pAddress, false))
					return false;
				const auto Parsed = Address(pAddress->u.string.ptr);
				if(!Parsed || (Server && Server != Parsed))
					return false;
				Server = Parsed;
			}
			if(!Server)
				return false;
			const auto *pPlayers = qm_json::Field(&Entry, "players");
			const bool Here = *Server == m_Server;
			if(pPlayers->type != json_none && (!CheckFields(Entry, Here) || !Players(Here, *pPlayers)))
				return false;
			return HasName(Entry) ? NamedPlayer(Here, Entry) : pPlayers->type != json_none;
		}

	public:
		CReader(NETADDR Server, const TPlayers &Players) :
			m_Server(Server), m_Players(Players)
		{
			m_Server.type &= ~NETTYPE_TW7;
		}

		std::optional<TMatches> Read(const json_value &Root)
		{
			if(Root.type == json_array && Root.u.array.length <= MAX_RECORDS)
			{
				for(unsigned i = 0; i < Root.u.array.length; ++i)
					if(!ServerEntry(*Root.u.array.values[i]))
						return {};
			}
			else if(Root.type == json_object && Root.u.object.length <= MAX_RECORDS)
			{
				for(unsigned i = 0; i < Root.u.object.length; ++i)
				{
					const auto &Entry = Root.u.object.values[i];
					const auto Server = Address({Entry.name, Entry.name_length});
					if(!Server || !Players(*Server == m_Server, *Entry.value))
						return {};
				}
			}
			else
				return {};
			return m_Matched;
		}
	};

	std::optional<TMatches> Parse(std::string_view Json, const NETADDR &Server, const TPlayers &Players)
	{
		if(Json.empty() || Json.size() > MAX_BYTES || !Server.port)
			return {};
		json_settings Settings{};
		Settings.max_memory = 16 * 1024 * 1024;
		const std::unique_ptr<json_value, decltype(&json_value_free)> pRoot(
			JsonParseEx(&Settings, Json.data(), Json.size(), nullptr), json_value_free);
		if(!pRoot)
			return {};
		return CReader(Server, Players).Read(*pRoot);
	}

	class CDetection::CParseJob final : public IJob
	{
		std::shared_ptr<IHttpRequest> m_pRequest;
		const NETADDR m_Server;
		const TPlayers m_Players;

		void Run() override
		{
			const auto pRequest = std::move(m_pRequest);
			unsigned char *pData;
			size_t Length;
			pRequest->Result(&pData, &Length);
			if(pData && State() != STATE_ABORTED)
				m_Result = Parse({reinterpret_cast<const char *>(pData), Length}, m_Server, m_Players);
		}

	public:
		std::optional<TMatches> m_Result;
		CParseJob(std::shared_ptr<IHttpRequest> pRequest, const NETADDR &Server, const TPlayers &Players) :
			m_pRequest(std::move(pRequest)), m_Server(Server), m_Players(Players)
		{
			Abortable(true);
		}
	};

	void CDetection::Reset()
	{
		if(!m_Server.type)
			return;
		// 只有当前持有的请求和作业才能发布。重连同一地址也先解除旧持有关系。
		if(m_pRequest)
		{
			m_pRequest->Abort();
			m_pCancelling = m_pRequest;
			m_pRequest.reset();
		}
		if(m_pJob)
		{
			m_pJob->Abort();
			m_pJob.reset();
		}
		m_Server = {};
		m_Players = {};
		m_StillPresent.reset();
		m_Matches.reset();
		m_Next = m_Expires = {};
		m_Failures = 0;
	}

	void CDetection::OnSnapshot(const NETADDR &Server, const TPlayers &Players)
	{
		if(Server != m_Server)
		{
			Reset();
			m_Server = Server;
		}
		if(m_Players == Players)
			return;

		// 同名、改名、离开均撤销已发布和在途结果，原槽位同名重进也要等下一轮。
		for(int Id = 0; Id < MAX_CLIENTS; ++Id)
		{
			if(Players[Id] != m_Players[Id] ||
				(Players[Id][0] && std::count(Players.begin(), Players.end(), Players[Id]) != 1))
			{
				m_StillPresent.reset(Id);
				m_Matches.reset(Id);
			}
		}
		m_Players = Players;
	}

	bool CDetection::Matches(int ClientId, std::string_view Name, TTime Now) const
	{
		return ClientId >= 0 && ClientId < MAX_CLIENTS && Now < m_Expires &&
		       m_Matches[ClientId] && Name == m_Players[ClientId].data();
	}

	static auto Jitter()
	{
		return std::chrono::milliseconds(secure_rand_below(3001));
	}

	void CDetection::Failed(TTime Now, int64_t RetryAfter)
	{
		m_Next = Now + REFRESH * (1 << m_Failures) + Jitter();
		m_Failures = std::min(4u, m_Failures + 1);
		if(RetryAfter > 0)
			m_ServiceLimit = Now + std::chrono::seconds(std::min<int64_t>(RetryAfter, 86400));
		// 失败不延长上一份名单的过期时间。
	}

	void CDetection::Update(const NETADDR *pServer, IHttp &Http, IEngine &Engine, TTime Now)
	{
		if(!pServer || *pServer != m_Server || !m_Server.type || !m_Server.port)
		{
			Reset();
			return;
		}
		if(m_pJob)
		{
			if(!m_pJob->Done())
				return;
			const auto pJob = std::move(m_pJob);
			if(pJob->State() != IJob::STATE_DONE || !pJob->m_Result)
			{
				log_warn("bestclient", "Invalid or unavailable player list");
				Failed(Now);
				return;
			}
			m_Matches = *pJob->m_Result & m_StillPresent;
			m_Expires = m_Requested + REFRESH * 2;
			m_Next = Now + REFRESH + Jitter();
			m_Failures = 0;
			return;
		}
		if(m_pRequest)
		{
			if(!m_pRequest->Done())
				return;
			const auto pRequest = std::move(m_pRequest);
			if(pRequest->State() != EHttpState::DONE || pRequest->StatusCode() != 200)
			{
				Failed(Now, pRequest->ResultRetryAfterSeconds().value_or(0));
				return;
			}
			const auto Age = pRequest->ResultAgeSeconds().value_or(0);
			if(Age >= 2 * REFRESH.count())
			{
				Failed(Now);
				return;
			}
			m_Requested = std::min(m_Requested, Now - std::chrono::seconds(Age));
			try
			{
				auto pJob = std::make_shared<CParseJob>(pRequest, m_Server, m_Players);
				if(Engine.TryAddJob(pJob))
				{
					m_pJob = std::move(pJob);
					return;
				}
			}
			catch(const std::bad_alloc &)
			{
				// 调度失败与服务不可用使用相同退避。
			}
			Failed(Now);
			return;
		}
		if(Now < m_Next || Now < m_ServiceLimit)
			return;
		if(const auto pOld = m_pCancelling.lock(); pOld && !pOld->Done())
			return;

		m_ServiceLimit = Now + std::chrono::seconds(2);
		try
		{
			std::shared_ptr<IHttpRequest> pRequest = HttpGet(URL);
			pRequest->RequireHttpsWithCa(CA);
			pRequest->MaxResponseSize(MAX_BYTES);
			pRequest->Timeout({5000, 12000, 500, 5});
			pRequest->LogProgress(HTTPLOG::FAILURE);
			Http.Run(pRequest);
			m_pRequest = std::move(pRequest);
			m_Requested = Now;
			m_StillPresent.set();
		}
		catch(const std::bad_alloc &)
		{
			Failed(Now);
		}
	}
}
