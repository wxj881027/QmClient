#include "friend_last_seen_data.h"

#include "qm_json_fields.h"

#include <base/system.h>

#include <engine/friends.h>
#include <engine/shared/json.h>
#include <engine/shared/jsonwriter.h>

#include <algorithm>
#include <charconv>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <utility>

namespace
{
	bool ValidName(const char *pName)
	{
		return pName && pName[0] != '\0' && str_length(pName) < MAX_NAME_LENGTH && str_utf8_check(pName);
	}

	bool ValidDate(std::string_view Date)
	{
		if(Date.size() != 10 || Date[4] != '-' || Date[7] != '-')
			return false;
		for(size_t i = 0; i < Date.size(); ++i)
			if(i != 4 && i != 7 && (Date[i] < '0' || Date[i] > '9'))
				return false;
		const int Year = (Date[0] - '0') * 1000 + (Date[1] - '0') * 100 + (Date[2] - '0') * 10 + Date[3] - '0';
		const int Month = (Date[5] - '0') * 10 + Date[6] - '0';
		const int Day = (Date[8] - '0') * 10 + Date[9] - '0';
		if(Year < 1970 || Month < 1 || Month > 12)
			return false;
		constexpr int s_aDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
		const bool LeapYear = Year % 4 == 0 && (Year % 100 != 0 || Year % 400 == 0);
		return Day >= 1 && Day <= s_aDays[Month - 1] + (Month == 2 && LeapYear ? 1 : 0);
	}

	using TJson = std::unique_ptr<json_value, decltype(&json_value_free)>;

	json_value *ParseJson(std::string_view Body)
	{
		json_settings Settings{};
		Settings.max_memory = 32 * 1024 * 1024;
		return JsonParseEx(&Settings, Body.data(), Body.size(), nullptr);
	}

	bool ReadSkinName(const json_value *pValue, std::string &Out)
	{
		Out.clear();
		if(pValue == &json_value_none || pValue->type == json_null)
			return true;
		constexpr size_t MAX_SKIN_NAME_BYTES = 128;
		if(pValue->type != json_string || pValue->u.string.ptr == nullptr || pValue->u.string.length > MAX_SKIN_NAME_BYTES ||
			std::memchr(pValue->u.string.ptr, '\0', pValue->u.string.length) != nullptr ||
			!str_utf8_check(pValue->u.string.ptr))
			return false;
		Out.assign(pValue->u.string.ptr, pValue->u.string.length);
		return true;
	}

	bool ReadSkinColor(const json_value *pValue, bool &HasValue, int &Out)
	{
		HasValue = false;
		if(pValue == &json_value_none || pValue->type == json_null)
			return true;
		if(pValue->type != json_integer || pValue->u.integer < std::numeric_limits<int>::min() || pValue->u.integer > std::numeric_limits<int>::max())
			return false;
		HasValue = true;
		Out = static_cast<int>(pValue->u.integer);
		return true;
	}

	bool ReadSecondsPlayed(const json_value *pValue, int64_t &Out)
	{
		Out = 0;
		if(pValue == &json_value_none || pValue->type == json_null)
			return true;
		if(pValue->type != json_integer || pValue->u.integer < 0)
			return false;
		Out = pValue->u.integer;
		return true;
	}
}

std::optional<std::string> QmParseDdStatsLastSeen(std::string_view Body, const char *pPlayerName)
{
	const auto Profile = QmParseDdStatsPlayerProfile(Body, pPlayerName);
	return Profile.has_value() ? std::optional<std::string>(Profile->m_Date) : std::nullopt;
}

std::optional<SQmDdStatsPlayerProfile> QmParseDdStatsPlayerProfile(std::string_view Body, const char *pPlayerName)
{
	if(!ValidName(pPlayerName) || Body.empty() || Body.size() > 8 * 1024 * 1024)
		return std::nullopt;
	const TJson pRoot(ParseJson(Body), json_value_free);
	if(!pRoot || pRoot->type != json_object)
		return std::nullopt;
	const json_value *pInfo = qm_json::Field(pRoot.get(), "recent_player_info");
	if(pInfo->type != json_array)
		return std::nullopt;
	std::optional<SQmDdStatsPlayerProfile> Best;
	int64_t BestSecondsPlayed = 0;
	for(unsigned i = 0; i < pInfo->u.array.length; ++i)
	{
		const json_value *pEntry = pInfo->u.array.values[i];
		if(pEntry->type != json_object)
			return std::nullopt;
		const json_value *pName = qm_json::Field(pEntry, "name");
		const json_value *pDate = qm_json::Field(pEntry, "last_seen");
		if(pName->type != json_string || pName->u.string.length != static_cast<unsigned>(str_length(pPlayerName)) || str_comp(json_string_get(pName), pPlayerName) != 0 || pDate->type != json_string || !ValidDate(std::string_view(json_string_get(pDate), pDate->u.string.length)))
			return std::nullopt;

		SQmDdStatsPlayerProfile Candidate;
		Candidate.m_Date.assign(json_string_get(pDate), pDate->u.string.length);
		if(!ReadSkinName(qm_json::Field(pEntry, "skin_name"), Candidate.m_SkinName))
			return std::nullopt;
		bool HasBodyColor = false;
		bool HasFeetColor = false;
		if(!ReadSkinColor(qm_json::Field(pEntry, "skin_color_body"), HasBodyColor, Candidate.m_SkinColorBody) ||
			!ReadSkinColor(qm_json::Field(pEntry, "skin_color_feet"), HasFeetColor, Candidate.m_SkinColorFeet))
			return std::nullopt;
		Candidate.m_CustomSkinColors = !Candidate.m_SkinName.empty() && HasBodyColor && HasFeetColor;
		int64_t SecondsPlayed = 0;
		if(!ReadSecondsPlayed(qm_json::Field(pEntry, "seconds_played"), SecondsPlayed))
			return std::nullopt;

		// 同一名字可能有多套皮肤或战队记录，不能依赖返回顺序；同日取游玩时间更长者。
		if(!Best.has_value() || Candidate.m_Date > Best->m_Date ||
			(Candidate.m_Date == Best->m_Date && SecondsPlayed > BestSecondsPlayed))
		{
			Best = std::move(Candidate);
			BestSecondsPlayed = SecondsPlayed;
		}
	}
	return Best.value_or(SQmDdStatsPlayerProfile{});
}

const SQmFriendLastSeenEntry *CQmFriendLastSeenCache::Find(const char *pName) const
{
	const auto It = m_Entries.find(pName ? pName : "");
	return It == m_Entries.end() ? nullptr : &It->second;
}

const SQmFriendLastSeenEntry *CQmFriendLastSeenCache::Get(const char *pName, int64_t Now)
{
	if(!ValidName(pName))
		return nullptr;
	auto It = m_Entries.find(pName);
	bool Inserted = false;
	const auto Failed = [&]() noexcept -> const SQmFriendLastSeenEntry * {
		if(Inserted)
		{
			m_Entries.erase(It);
			return nullptr;
		}
		return It == m_Entries.end() ? nullptr : &It->second;
	};
	try
	{
		if(It == m_Entries.end())
		{
			if(m_Entries.size() >= IFriends::MAX_FRIENDS)
				return nullptr;
			It = m_Entries.emplace(pName, SQmFriendLastSeenEntry{}).first;
			Inserted = true;
		}
		auto &Entry = It->second;
		const bool Fresh = Entry.m_CheckedAt > 0 && Now >= Entry.m_CheckedAt && Now - Entry.m_CheckedAt < CACHE_SECONDS;
		if((!Fresh || !Entry.m_ProfileFetched) && Now >= Entry.m_RetryAt && !Entry.m_Queued && (!m_ActiveRequest || m_ActiveRequest->m_Name != pName))
		{
			m_Queue.emplace_back(pName);
			Entry.m_Queued = true;
		}
		Entry.m_VisibleAt = Now;
		return &Entry;
	}
	catch(const std::bad_alloc &)
	{
		return Failed();
	}
	catch(const std::length_error &)
	{
		return Failed();
	}
}

std::optional<SQmFriendLastSeenRequest> CQmFriendLastSeenCache::NextRequest(int64_t Now)
try
{
	if(m_ActiveRequest || Now < m_NextRequestAt)
		return std::nullopt;
	while(!m_Queue.empty())
	{
		const std::string &Name = m_Queue.front();
		const auto It = m_Entries.find(Name);
		if(It == m_Entries.end())
		{
			m_Queue.pop_front();
			continue;
		}
		// 离开好友页或滚出视口后，不继续下载先前排队的玩家档案。
		if(Now - It->second.m_VisibleAt > 2)
		{
			It->second.m_Queued = false;
			m_Queue.pop_front();
			continue;
		}
		SQmFriendLastSeenRequest Candidate{m_RequestId + 1, Name};
		std::optional<SQmFriendLastSeenRequest> Result{Candidate};
		m_ActiveRequest = std::move(Candidate);
		m_RequestId = m_ActiveRequest->m_Id;
		m_NextRequestAt = Now + 2;
		It->second.m_Queued = false;
		m_Queue.pop_front();
		return Result;
	}
	return std::nullopt;
}
catch(const std::bad_alloc &)
{
	return std::nullopt;
}
catch(const std::length_error &)
{
	return std::nullopt;
}

bool CQmFriendLastSeenCache::IsCurrent(uint64_t RequestId) const
{
	return m_ActiveRequest && m_ActiveRequest->m_Id == RequestId;
}

void CQmFriendLastSeenCache::Complete(uint64_t RequestId, std::optional<std::string> Date, int64_t Now, int64_t RetryAfterSeconds)
{
	std::optional<SQmDdStatsPlayerProfile> Profile;
	if(Date)
	{
		Profile.emplace();
		Profile->m_Date = std::move(*Date);
	}
	CompleteProfile(RequestId, std::move(Profile), Now, RetryAfterSeconds);
}

void CQmFriendLastSeenCache::CompleteProfile(uint64_t RequestId, std::optional<SQmDdStatsPlayerProfile> Profile, int64_t Now, int64_t RetryAfterSeconds)
{
	if(!IsCurrent(RequestId))
		return;
	auto &Entry = m_Entries.at(m_ActiveRequest->m_Name);
	if(Profile && (Profile->m_Date.empty() || ValidDate(Profile->m_Date)))
	{
		Entry.m_Date = std::move(Profile->m_Date);
		Entry.m_SkinName = std::move(Profile->m_SkinName);
		Entry.m_CustomSkinColors = Profile->m_CustomSkinColors;
		Entry.m_SkinColorBody = Profile->m_SkinColorBody;
		Entry.m_SkinColorFeet = Profile->m_SkinColorFeet;
		Entry.m_ProfileFetched = true;
		Entry.m_Status = Entry.m_Date.empty() ? EQmFriendLastSeenStatus::NO_DATA : EQmFriendLastSeenStatus::READY;
		Entry.m_CheckedAt = Now;
		Entry.m_RetryAt = 0;
		m_Dirty = true;
	}
	else
	{
		Entry.m_Status = EQmFriendLastSeenStatus::ERROR;
		Entry.m_RetryAt = Now + RETRY_SECONDS;
		// 站点失败时暂停整个队列，并尊重服务端的 Retry-After。
		m_NextRequestAt = Now + std::clamp<int64_t>(RetryAfterSeconds, 60, CACHE_SECONDS);
	}
	m_ActiveRequest.reset();
}

void CQmFriendLastSeenCache::CancelRequests()
{
	for(const auto &Name : m_Queue)
	{
		const auto It = m_Entries.find(Name);
		if(It != m_Entries.end())
			It->second.m_Queued = false;
	}
	m_Queue.clear();
	m_ActiveRequest.reset();
}

void CQmFriendLastSeenCache::RetainNames(const std::unordered_set<std::string> &Names)
{
	for(auto It = m_Entries.begin(); It != m_Entries.end();)
	{
		if(Names.find(It->first) == Names.end())
		{
			if(m_ActiveRequest && m_ActiveRequest->m_Name == It->first)
				m_ActiveRequest.reset();
			It = m_Entries.erase(It);
			m_Dirty = true;
		}
		else
			++It;
	}
	m_Queue.erase(std::remove_if(m_Queue.begin(), m_Queue.end(), [&](const std::string &Name) { return Names.find(Name) == Names.end(); }), m_Queue.end());
}

std::string CQmFriendLastSeenCache::Serialize() const
{
	CJsonStringWriter Writer;
	Writer.BeginObject();
	Writer.WriteAttribute("version");
	Writer.WriteIntValue(1);
	Writer.WriteAttribute("players");
	Writer.BeginArray();
	for(const auto &[Name, Entry] : m_Entries)
	{
		if(Entry.m_CheckedAt <= 0)
			continue;
		Writer.BeginObject();
		Writer.WriteAttribute("name");
		Writer.WriteStrValue(Name.c_str());
		Writer.WriteAttribute("date");
		Writer.WriteStrValue(Entry.m_Date.c_str());
		Writer.WriteAttribute("profile_checked");
		Writer.WriteBoolValue(Entry.m_ProfileFetched);
		if(!Entry.m_SkinName.empty())
		{
			Writer.WriteAttribute("skin_name");
			Writer.WriteStrValue(Entry.m_SkinName.c_str());
			if(Entry.m_CustomSkinColors)
			{
				Writer.WriteAttribute("skin_color_body");
				Writer.WriteIntValue(Entry.m_SkinColorBody);
				Writer.WriteAttribute("skin_color_feet");
				Writer.WriteIntValue(Entry.m_SkinColorFeet);
			}
		}
		Writer.WriteAttribute("checked_at");
		Writer.WriteStrValue(std::to_string(Entry.m_CheckedAt).c_str());
		Writer.EndObject();
	}
	Writer.EndArray();
	Writer.EndObject();
	return Writer.GetOutputString();
}

bool CQmFriendLastSeenCache::TrySerialize(std::string &Body) const
try
{
	std::string Candidate = Serialize();
	Body.swap(Candidate);
	return true;
}
catch(const std::bad_alloc &)
{
	return false;
}
catch(const std::length_error &)
{
	return false;
}

bool CQmFriendLastSeenCache::Load(std::string_view Body, int64_t Now)
try
{
	if(Body.empty() || Body.size() > 1024 * 1024)
		return false;
	const TJson pRoot(ParseJson(Body), json_value_free);
	if(!pRoot || pRoot->type != json_object)
		return false;
	const json_value *pVersion = qm_json::Field(pRoot.get(), "version");
	if(pVersion->type != json_integer || pVersion->u.integer != 1)
		return false;
	const json_value *pPlayers = qm_json::Field(pRoot.get(), "players");
	if(pPlayers->type != json_array || pPlayers->u.array.length > IFriends::MAX_FRIENDS)
		return false;
	decltype(m_Entries) Entries;
	for(unsigned i = 0; i < pPlayers->u.array.length; ++i)
	{
		const json_value *pPlayer = pPlayers->u.array.values[i];
		if(pPlayer->type != json_object)
			return false;
		const json_value *pName = qm_json::Field(pPlayer, "name");
		const json_value *pDate = qm_json::Field(pPlayer, "date");
		const json_value *pChecked = qm_json::Field(pPlayer, "checked_at");
		if(pName->type != json_string || !ValidName(json_string_get(pName)) || pName->u.string.length != static_cast<unsigned>(str_length(json_string_get(pName))) || pDate->type != json_string || pChecked->type != json_string)
			return false;
		const std::string_view Date(json_string_get(pDate), pDate->u.string.length);
		if(!Date.empty() && !ValidDate(Date))
			return false;
		SQmFriendLastSeenEntry Entry;
		Entry.m_Date.assign(Date);
		const json_value *pProfileChecked = qm_json::Field(pPlayer, "profile_checked");
		if(pProfileChecked != &json_value_none && pProfileChecked->type != json_boolean)
			return false;
		Entry.m_ProfileFetched = pProfileChecked->type == json_boolean ? pProfileChecked->u.boolean != 0 : false;
		if(!ReadSkinName(qm_json::Field(pPlayer, "skin_name"), Entry.m_SkinName))
			return false;
		// 兼容只带 skin_name、尚未写入标记的中途版本缓存。
		if(!Entry.m_SkinName.empty())
			Entry.m_ProfileFetched = true;
		const json_value *pCustomSkinColors = qm_json::Field(pPlayer, "skin_color_body");
		const json_value *pSkinColorFeet = qm_json::Field(pPlayer, "skin_color_feet");
		if(!Entry.m_SkinName.empty() && pCustomSkinColors->type == json_integer && pSkinColorFeet->type == json_integer)
		{
			if(pCustomSkinColors->u.integer < std::numeric_limits<int>::min() || pCustomSkinColors->u.integer > std::numeric_limits<int>::max() ||
				pSkinColorFeet->u.integer < std::numeric_limits<int>::min() || pSkinColorFeet->u.integer > std::numeric_limits<int>::max())
				return false;
			Entry.m_CustomSkinColors = true;
			Entry.m_SkinColorBody = static_cast<int>(pCustomSkinColors->u.integer);
			Entry.m_SkinColorFeet = static_cast<int>(pSkinColorFeet->u.integer);
		}
		else if(pCustomSkinColors != &json_value_none || pSkinColorFeet != &json_value_none)
			return false;
		const char *pCheckedAt = json_string_get(pChecked);
		const auto Parsed = std::from_chars(pCheckedAt, pCheckedAt + pChecked->u.string.length, Entry.m_CheckedAt);
		if(Parsed.ec != std::errc{} || Parsed.ptr != pCheckedAt + pChecked->u.string.length || Entry.m_CheckedAt <= 0 || Entry.m_CheckedAt > Now)
			return false;
		Entry.m_Status = Entry.m_Date.empty() ? EQmFriendLastSeenStatus::NO_DATA : EQmFriendLastSeenStatus::READY;
		if(!Entries.emplace(json_string_get(pName), std::move(Entry)).second)
			return false;
	}
	CancelRequests();
	m_Entries.swap(Entries);
	m_Dirty = false;
	return true;
}
catch(const std::bad_alloc &)
{
	return false;
}
catch(const std::length_error &)
{
	return false;
}
