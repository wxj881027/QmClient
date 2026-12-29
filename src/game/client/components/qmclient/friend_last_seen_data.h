#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_FRIEND_LAST_SEEN_DATA_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_FRIEND_LAST_SEEN_DATA_H

#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>

enum class EQmFriendLastSeenStatus
{
	LOADING,
	READY,
	NO_DATA,
	ERROR,
};

struct SQmFriendLastSeenEntry
{
	std::string m_Date;
	std::string m_SkinName;
	bool m_CustomSkinColors = false;
	int m_SkinColorBody = 0;
	int m_SkinColorFeet = 0;
	// 旧版缓存只有日期；读取后允许补查一次完整档案（含皮肤），避免默认头像
	// 一直保留到 24 小时缓存自然过期。
	bool m_ProfileFetched = false;
	EQmFriendLastSeenStatus m_Status = EQmFriendLastSeenStatus::LOADING;
	int64_t m_CheckedAt = 0;
	int64_t m_RetryAt = 0;
	int64_t m_VisibleAt = 0;
	bool m_Queued = false;
};

struct SQmDdStatsPlayerProfile
{
	std::string m_Date;
	std::string m_SkinName;
	bool m_CustomSkinColors = false;
	int m_SkinColorBody = 0;
	int m_SkinColorFeet = 0;
};

struct SQmFriendLastSeenRequest
{
	uint64_t m_Id;
	std::string m_Name;
};

// 空字符串表示没有历史记录，nullopt 表示响应无效；日期保持 DDStats 的 UTC 日精度。
std::optional<std::string> QmParseDdStatsLastSeen(std::string_view Body, const char *pPlayerName);
// 同时解析最近在线日期与最近使用皮肤；同名记录取 last_seen 最新，同日取 seconds_played 更大者。
std::optional<SQmDdStatsPlayerProfile> QmParseDdStatsPlayerProfile(std::string_view Body, const char *pPlayerName);

class CQmFriendLastSeenCache
{
	std::map<std::string, SQmFriendLastSeenEntry, std::less<>> m_Entries;
	std::deque<std::string> m_Queue;
	std::optional<SQmFriendLastSeenRequest> m_ActiveRequest;
	uint64_t m_RequestId = 0;
	int64_t m_NextRequestAt = 0;
	bool m_Dirty = false;

public:
	static constexpr int64_t CACHE_SECONDS = 24 * 60 * 60;
	static constexpr int64_t RETRY_SECONDS = 15 * 60;

	const SQmFriendLastSeenEntry *Get(const char *pName, int64_t Now);
	const SQmFriendLastSeenEntry *Find(const char *pName) const;
	std::optional<SQmFriendLastSeenRequest> NextRequest(int64_t Now);
	const SQmFriendLastSeenRequest *CurrentRequest() const noexcept { return m_ActiveRequest ? &*m_ActiveRequest : nullptr; }
	bool IsCurrent(uint64_t RequestId) const;
	void Complete(uint64_t RequestId, std::optional<std::string> Date, int64_t Now, int64_t RetryAfterSeconds = 0);
	void CompleteProfile(uint64_t RequestId, std::optional<SQmDdStatsPlayerProfile> Profile, int64_t Now, int64_t RetryAfterSeconds = 0);
	void CancelRequests();
	void RetainNames(const std::unordered_set<std::string> &Names);
	std::string Serialize() const;
	bool TrySerialize(std::string &Body) const;
	bool Load(std::string_view Body, int64_t Now);
	bool Pending() const { return !m_Queue.empty() || m_ActiveRequest.has_value(); }
	bool Dirty() const { return m_Dirty; }
};

#endif
