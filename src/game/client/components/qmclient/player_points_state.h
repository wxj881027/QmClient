#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_PLAYER_POINTS_STATE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_PLAYER_POINTS_STATE_H

#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>

enum class EPointsStatus
{
	NOT_REQUESTED,
	FETCHING,
	READY,
	FAILED
};

struct SPlayerPointsResult
{
	EPointsStatus m_Status;
	int m_Points;
};

struct SPlayerPlaytimeResult
{
	EPointsStatus m_Status;
	int64_t m_Hours;
};

class CQmPlayerPointsCache
{
public:
	struct SRequestToken
	{
		uint64_t m_Generation = 0;
		uint64_t m_RequestId = 0;
	};

private:
	struct SEntry
	{
		int m_Points = 0;
		EPointsStatus m_Status = EPointsStatus::NOT_REQUESTED;
		int64_t m_PlaytimeHours = -1;
		EPointsStatus m_PlaytimeStatus = EPointsStatus::NOT_REQUESTED;
		int64_t m_LastSuccessTick = 0;
		int64_t m_LastFailureTick = 0;
		uint64_t m_PendingRequestId = 0;
	};
	// 积分库包含历次入服的玩家。记分板逐帧查当前玩家时只需要精确匹配名字。
	struct SNameHash
	{
		using is_transparent = void;
		size_t operator()(std::string_view Name) const noexcept { return std::hash<std::string_view>{}(Name); }
	};
	std::unordered_map<std::string, SEntry, SNameHash, std::equal_to<>> m_Entries;
	uint64_t m_Generation = 1;
	uint64_t m_RequestId = 0;

	static bool WithinWindow(int64_t Timestamp, int64_t Now, int64_t Frequency, int64_t Seconds, int64_t *pWake)
	{
		if(Timestamp <= 0 || Frequency <= 0 || Now < Timestamp)
			return false;
		constexpr auto MaxTick = std::numeric_limits<int64_t>::max();
		const auto Duration = Frequency > MaxTick / Seconds ? MaxTick : Frequency * Seconds;
		if(Now - Timestamp >= Duration)
			return false;
		if(pWake)
		{
			const auto End = Timestamp > MaxTick - Duration ? MaxTick : Timestamp + Duration;
			if(*pWake > End)
				*pWake = End;
		}
		return true;
	}

	bool IsCurrent(const SEntry &Entry, SRequestToken Token) const
	{
		return Token.m_Generation == m_Generation && Token.m_RequestId != 0 && Entry.m_PendingRequestId == Token.m_RequestId;
	}

public:
	void Load(const std::string &Name, int Points)
	{
		SEntry &Entry = m_Entries[Name];
		Entry = {};
		Entry.m_Points = Points;
		Entry.m_Status = EPointsStatus::READY;
	}

	void LoadPlaytime(const std::string &Name, int64_t Hours)
	{
		if(Hours < 0)
			return;
		Load(Name, 0);
		SEntry &Entry = m_Entries.find(Name)->second;
		Entry.m_PlaytimeHours = Hours;
		Entry.m_PlaytimeStatus = EPointsStatus::READY;
	}

	SPlayerPointsResult Get(std::string_view Name) const
	{
		const auto It = m_Entries.find(Name);
		return It == m_Entries.end() ? SPlayerPointsResult{EPointsStatus::NOT_REQUESTED, 0} : SPlayerPointsResult{It->second.m_Status, It->second.m_Points};
	}

	SPlayerPlaytimeResult GetPlaytime(std::string_view Name) const
	{
		const auto It = m_Entries.find(Name);
		return It == m_Entries.end() ? SPlayerPlaytimeResult{EPointsStatus::NOT_REQUESTED, -1} : SPlayerPlaytimeResult{It->second.m_PlaytimeStatus, It->second.m_PlaytimeHours};
	}

	// 只收紧下次检查时间。请求中的玩家由完成或取消事件唤醒。
	bool ShouldQuery(std::string_view Name, int64_t Now, int64_t Frequency, int64_t *pWake = nullptr) const
	{
		const auto It = m_Entries.find(Name);
		if(It == m_Entries.end())
			return true;
		const SEntry &Entry = It->second;
		if(Entry.m_PendingRequestId != 0 || WithinWindow(Entry.m_LastFailureTick, Now, Frequency, 30, pWake))
			return false;
		return Entry.m_Status != EPointsStatus::READY || !WithinWindow(Entry.m_LastSuccessTick, Now, Frequency, 2 * 60 * 60, pWake);
	}

	SRequestToken BeginRequest(const std::string &Name)
	{
		SEntry &Entry = m_Entries[Name];
		if(Entry.m_Status != EPointsStatus::READY)
			Entry.m_Status = EPointsStatus::FETCHING;
		if(Entry.m_PlaytimeStatus != EPointsStatus::READY)
			Entry.m_PlaytimeStatus = EPointsStatus::FETCHING;
		Entry.m_PendingRequestId = ++m_RequestId;
		return {m_Generation, Entry.m_PendingRequestId};
	}

	bool CompleteSuccess(const std::string &Name, SRequestToken Token, int Points, int64_t Now, int64_t PlaytimeHours = -1)
	{
		auto It = m_Entries.find(Name);
		if(It == m_Entries.end() || !IsCurrent(It->second, Token))
			return false;
		SEntry &Entry = It->second;
		Entry.m_Points = Points;
		Entry.m_Status = EPointsStatus::READY;
		Entry.m_PlaytimeHours = PlaytimeHours;
		Entry.m_PlaytimeStatus = PlaytimeHours >= 0 ? EPointsStatus::READY : EPointsStatus::FAILED;
		Entry.m_LastSuccessTick = Now;
		Entry.m_LastFailureTick = 0;
		Entry.m_PendingRequestId = 0;
		return true;
	}

	bool CompleteFailure(const std::string &Name, SRequestToken Token, int64_t Now)
	{
		auto It = m_Entries.find(Name);
		if(It == m_Entries.end() || !IsCurrent(It->second, Token))
			return false;
		SEntry &Entry = It->second;
		if(Entry.m_Status != EPointsStatus::READY)
			Entry.m_Status = EPointsStatus::FAILED;
		if(Entry.m_PlaytimeStatus != EPointsStatus::READY)
			Entry.m_PlaytimeStatus = EPointsStatus::FAILED;
		Entry.m_LastFailureTick = Now;
		Entry.m_PendingRequestId = 0;
		return true;
	}

	void CancelPendingRequests()
	{
		++m_Generation;
		for(auto &[Name, Entry] : m_Entries)
		{
			Entry.m_PendingRequestId = 0;
			if(Entry.m_Status == EPointsStatus::FETCHING)
				Entry.m_Status = EPointsStatus::NOT_REQUESTED;
			if(Entry.m_PlaytimeStatus == EPointsStatus::FETCHING)
				Entry.m_PlaytimeStatus = EPointsStatus::NOT_REQUESTED;
		}
	}

	void BeginServerSession()
	{
		CancelPendingRequests();
		// 新入服必须刷新，最近成功数据仍供记分板显示。
		for(auto &[Name, Entry] : m_Entries)
		{
			Entry.m_LastSuccessTick = 0;
			Entry.m_LastFailureTick = 0;
		}
	}

	void Clear()
	{
		CancelPendingRequests();
		m_Entries.clear();
	}
};

#endif
