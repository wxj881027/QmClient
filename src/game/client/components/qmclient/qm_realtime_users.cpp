#include "qm_realtime_users.h"

#include "qm_json_fields.h"
#include "qm_realtime.h"

#include <engine/shared/json.h>

#include <zlib.h>

#include <algorithm>
#include <cstring>
#include <new>
#include <optional>
#include <set>
#include <type_traits>
#include <utility>
#include <vector>

namespace
{
	constexpr size_t MAX_SERVERS = 8192;
	constexpr size_t MAX_PLAYERS = 512;
	constexpr int64_t MAX_REVISION = 9007199254740991LL;
	constexpr int64_t MAX_USERS = 1000000;

	bool Text(const json_value *pValue, std::string &Out, size_t Max, bool Empty = false)
	{
		if(!pValue || pValue->type != json_string || pValue->u.string.length > Max || !qm_json::Text(pValue, Empty))
			return false;
		for(unsigned i = 0; i < pValue->u.string.length; ++i)
			if(static_cast<unsigned char>(pValue->u.string.ptr[i]) < 0x20 || pValue->u.string.ptr[i] == 0x7f)
				return false;
		Out.assign(pValue->u.string.ptr, pValue->u.string.length);
		return true;
	}

	bool Integer(const json_value *pValue, int64_t &Out, int64_t Min, int64_t Max)
	{
		if(!pValue || pValue->type != json_integer || pValue->u.integer < Min || pValue->u.integer > Max)
			return false;
		Out = pValue->u.integer;
		return true;
	}

	bool Array(const json_value *pValue, size_t Max)
	{
		return pValue && pValue->type == json_array && pValue->u.array.length <= Max;
	}
	// 消息只拥有新增、替换和删除的键。读取候选时归并有序区间，成功提交前始终保留原表。
	template<typename T>
	class CChanges
	{
		using TMap = std::map<std::string, T>;
		const TMap &m_Table;
		const bool m_Full;
		std::optional<TMap> m_Updates;
		std::optional<std::set<std::string>> m_Removed;
		size_t m_Size;

	public:
		explicit CChanges(const TMap &Table, bool Full = false) :
			m_Table(Table), m_Full(Full), m_Size(Full ? 0 : Table.size()) {}

		size_t Size() const { return m_Size; }
		bool Changed() const { return m_Full || m_Updates || m_Removed; }

		// 先处理删除，再处理替换。重复键和一边删除一边替换同一键均拒绝。
		bool Remove(std::string Key)
		{
			if(!m_Removed)
				m_Removed.emplace();
			const auto [It, Added] = m_Removed->insert(std::move(Key));
			if(Added && m_Table.contains(*It))
				--m_Size;
			return Added;
		}

		bool Put(std::string Key, T &&Value)
		{
			if(m_Removed && m_Removed->contains(Key))
				return false;
			if(!m_Updates)
				m_Updates.emplace();
			const auto [It, Added] = m_Updates->try_emplace(std::move(Key), std::move(Value));
			if(Added && (m_Full || !m_Table.contains(It->first)))
				++m_Size;
			return Added;
		}

		template<typename F>
		void Visit(const F &Read) const
		{
			auto Original = m_Full ? m_Table.end() : m_Table.begin();
			if(m_Updates)
			{
				for(const auto &[Key, Value] : *m_Updates)
				{
					while(Original != m_Table.end() && Original->first < Key)
					{
						if(!m_Removed || !m_Removed->contains(Original->first))
							Read(Original->second);
						++Original;
					}
					if(Original != m_Table.end() && Original->first == Key)
						++Original;
					Read(Value);
				}
			}
			for(; Original != m_Table.end(); ++Original)
				if(!m_Removed || !m_Removed->contains(Original->first))
					Read(Original->second);
		}

		void Commit(TMap &Table)
		{
			static_assert(std::is_nothrow_move_assignable_v<T>);
			if(m_Full)
			{
				if(m_Updates)
					Table.swap(*m_Updates);
				else
					Table.clear();
				return;
			}
			if(m_Removed)
				for(const auto &Key : *m_Removed)
					Table.erase(Key);
			if(m_Updates)
			{
				// 两张表的分配器相同，直接转移新节点。未转移的是原有键，只覆盖值。
				Table.merge(*m_Updates);
				for(auto &[Key, Value] : *m_Updates)
					Table.find(Key)->second = std::move(Value);
			}
		}
	};

	void PopulateServers(const CChanges<SQmClientServerDistribution> &Servers, SQmClientUsersParseResult &Result, bool IncludeRows)
	{
		if(IncludeRows)
			Result.m_vServerDistribution.reserve(Servers.Size());
		int64_t Users = 0, Dummies = 0;
		Servers.Visit([&](const SQmClientServerDistribution &Server) {
			Users += Server.m_UserCount;
			Dummies += Server.m_DummyCount;
			if(IncludeRows)
				Result.m_vServerDistribution.push_back(Server);
		});
		if(Users + Dummies > MAX_USERS)
		{
			Result.m_Parsed = false;
			return;
		}
		Result.m_OnlineUserCount = static_cast<int>(Users);
		Result.m_OnlineDummyCount = static_cast<int>(Dummies);
		if(IncludeRows)
			std::sort(Result.m_vServerDistribution.begin(), Result.m_vServerDistribution.end(), [](const auto &Left, const auto &Right) {
				if(Left.m_UserCount != Right.m_UserCount)
					return Left.m_UserCount > Right.m_UserCount;
				if(Left.m_DummyCount != Right.m_DummyCount)
					return Left.m_DummyCount > Right.m_DummyCount;
				return Left.m_ServerAddress < Right.m_ServerAddress;
			});
	}

	void PopulatePlayers(const CChanges<SQmClientRecognitionMark> &Players, SQmClientUsersParseResult &Result)
	{
		Result.m_vLocalServerMarks.reserve(Players.Size());
		Players.Visit([&](const SQmClientRecognitionMark &Player) { Result.m_vLocalServerMarks.push_back(Player); });
	}
}

bool ParseQmCompressedUsersMessage(const char *pData, size_t Size, SQmRealtimeMessage &Out)
{
	Out = {};
	if(!pData || Size < 9 || Size > QMCLIENT_USERS_SYNC_MAX_BYTES + 65536 || std::memcmp(pData, "QMU1", 4) != 0)
		return false;
	const auto *pBytes = reinterpret_cast<const unsigned char *>(pData);
	const uint32_t DecodedSize = (uint32_t(pBytes[4]) << 24) | (uint32_t(pBytes[5]) << 16) | (uint32_t(pBytes[6]) << 8) | pBytes[7];
	if(DecodedSize == 0 || DecodedSize > QMCLIENT_USERS_SYNC_MAX_BYTES)
		return false;
	std::string Json;
	try
	{
		Json.assign(DecodedSize, '\0');
	}
	catch(const std::bad_alloc &)
	{
		return false;
	}
	z_stream Stream{};
	Stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(pData + 8));
	Stream.avail_in = static_cast<uInt>(Size - 8);
	Stream.next_out = reinterpret_cast<Bytef *>(Json.data());
	Stream.avail_out = DecodedSize;
	if(inflateInit(&Stream) != Z_OK)
		return false;
	const int Status = inflate(&Stream, Z_FINISH);
	const bool Complete = Status == Z_STREAM_END && Stream.total_in == Size - 8 && Stream.total_out == DecodedSize;
	inflateEnd(&Stream);
	if(!Complete || !ParseQmRealtimeMessage(Json.data(), Json.size(), Out) || Out.m_Event != EQmRealtimeEvent::USERS_SYNC)
	{
		Out = {};
		return false;
	}
	return true;
}

CQmRealtimeUsersState::EApplyResult CQmRealtimeUsersState::Apply(const json_value *pData, const char *pExpectedServer)
{
	return ApplyAndPublish(pData, pExpectedServer, nullptr);
}

CQmRealtimeUsersState::EApplyResult CQmRealtimeUsersState::ApplyCandidate(const json_value *pData, const char *pExpectedServer, const FPublish &Publish, bool HasCurrentServers)
{
	auto Invalid = [this]() {
		m_NeedsFull = true;
		return EApplyResult::RESYNC;
	};
	std::string Address;
	if(!Text(qm_json::Field(pData, "server_address"), Address, 128, true))
		return Invalid();
	if(Address != (pExpectedServer ? pExpectedServer : ""))
		return EApplyResult::IGNORED;
	int64_t Revision, Base, Lease;
	const json_value *pFull = qm_json::Field(pData, "full");
	if(!Integer(qm_json::Field(pData, "revision"), Revision, 1, MAX_REVISION) ||
		!Integer(qm_json::Field(pData, "base_revision"), Base, 0, MAX_REVISION) ||
		!Integer(qm_json::Field(pData, "lease_seconds"), Lease, 1, 20) || !pFull || pFull->type != json_boolean)
		return Invalid();
	const bool Full = pFull->u.boolean;
	if(Full)
	{
		if(Base != 0)
			return Invalid();
		if(m_ServerAddress == Address && (Revision < m_Revision || (Revision == m_Revision && !NeedsFull())))
			return EApplyResult::IGNORED;
	}
	else if(m_Revision == 0 || m_ServerAddress != Address || m_NeedsFull || Base != m_Revision || (Revision != Base && Revision != Base + 1))
		return Invalid();

	const json_value *pServers = qm_json::Field(pData, "servers");
	const json_value *pPlayers = qm_json::Field(pData, "players");
	const json_value *pRemovedServers = qm_json::Field(pData, "removed_servers");
	const json_value *pRemovedPlayers = qm_json::Field(pData, "removed_players");
	if(!Array(pServers, MAX_SERVERS) || !Array(pPlayers, MAX_PLAYERS) || !Array(pRemovedServers, MAX_SERVERS) || !Array(pRemovedPlayers, MAX_PLAYERS))
		return Invalid();
	const bool HasChanges = pServers->u.array.length || pPlayers->u.array.length || pRemovedServers->u.array.length || pRemovedPlayers->u.array.length;
	if((!Full && Revision == Base && HasChanges) || (Full && (pRemovedServers->u.array.length || pRemovedPlayers->u.array.length)) || (Address.empty() && pPlayers->u.array.length))
		return Invalid();
	CChanges<SQmClientServerDistribution> Servers(m_Servers, Full);
	CChanges<SQmClientRecognitionMark> Players(m_Players, Full);
	for(unsigned i = 0; i < pRemovedServers->u.array.length; ++i)
	{
		std::string Key;
		if(!Text(pRemovedServers->u.array.values[i], Key, 128, true) || !Servers.Remove(std::move(Key)))
			return Invalid();
	}
	for(unsigned i = 0; i < pRemovedPlayers->u.array.length; ++i)
	{
		std::string Key;
		if(!Text(pRemovedPlayers->u.array.values[i], Key, 256) || !Players.Remove(std::move(Key)))
			return Invalid();
	}
	for(unsigned i = 0; i < pServers->u.array.length; ++i)
	{
		const json_value *pRow = pServers->u.array.values[i];
		std::string Key;
		int64_t Users, Dummies;
		if(!Array(pRow, 3) || pRow->u.array.length != 3 || !Text(pRow->u.array.values[0], Key, 128, true) ||
			!Integer(pRow->u.array.values[1], Users, 0, MAX_USERS) || !Integer(pRow->u.array.values[2], Dummies, 0, MAX_USERS) ||
			!Servers.Put(Key, {Key, static_cast<int>(Users), static_cast<int>(Dummies)}))
			return Invalid();
	}
	for(unsigned i = 0; i < pPlayers->u.array.length; ++i)
	{
		const json_value *pRow = pPlayers->u.array.values[i];
		std::string Key, Type;
		SQmClientRecognitionMark Mark;
		if(!Array(pRow, 5) || pRow->u.array.length != 5 || !Text(pRow->u.array.values[0], Key, 256) ||
			!Text(pRow->u.array.values[1], Mark.m_Name, 63) || !Text(pRow->u.array.values[2], Type, 8) ||
			(Type != "qm" && Type != "arg") || !Text(pRow->u.array.values[3], Mark.m_Qid, 128, true) ||
			pRow->u.array.values[4]->type != json_boolean)
			return Invalid();
		Mark.m_ClientBrand = Type == "arg" ? EClientBrand::ARG : EClientBrand::QM;
		Mark.m_VoiceSupported = pRow->u.array.values[4]->u.boolean;
		if(!Players.Put(std::move(Key), std::move(Mark)))
			return Invalid();
	}
	if(Servers.Size() > MAX_SERVERS || Players.Size() > MAX_PLAYERS)
		return Invalid();

	SQmClientUsersParseResult Result;
	Result.m_Parsed = true;
	Result.m_KeepPublishedServers = HasCurrentServers && !Servers.Changed();
	if(Servers.Changed() || (Publish && !Result.m_KeepPublishedServers))
		PopulateServers(Servers, Result, static_cast<bool>(Publish));
	else
	{
		Result.m_OnlineUserCount = m_OnlineUsers;
		Result.m_OnlineDummyCount = m_OnlineDummies;
	}
	if(!Result.m_Parsed)
		return Invalid();
	const int Users = Result.m_OnlineUserCount;
	const int Dummies = Result.m_OnlineDummyCount;
	if(Publish)
	{
		PopulatePlayers(Players, Result);
		if(!Publish(std::move(Result), static_cast<int>(Lease)))
			return Invalid();
	}
	Servers.Commit(m_Servers);
	Players.Commit(m_Players);
	m_OnlineUsers = Users;
	m_OnlineDummies = Dummies;
	m_ServerAddress = std::move(Address);
	m_Revision = Revision;
	m_LeaseSeconds = static_cast<int>(Lease);
	m_NeedsFull = false;
	m_LeaseRefreshRequested = false;
	return EApplyResult::APPLIED;
}

SQmClientUsersParseResult CQmRealtimeUsersState::Result() const
{
	SQmClientUsersParseResult Result;
	Result.m_Parsed = m_Revision != 0;
	PopulateServers(CChanges<SQmClientServerDistribution>(m_Servers), Result, true);
	PopulatePlayers(CChanges<SQmClientRecognitionMark>(m_Players), Result);
	return Result;
}

void CQmRealtimeUsersState::Reset()
{
	m_Servers.clear();
	m_Players.clear();
	m_ServerAddress.clear();
	m_Revision = 0;
	m_OnlineUsers = 0;
	m_OnlineDummies = 0;
	m_LeaseSeconds = 0;
	m_NeedsFull = false;
	m_LeaseRefreshRequested = false;
}
