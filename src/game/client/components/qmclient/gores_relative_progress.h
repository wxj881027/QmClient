#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_GORES_RELATIVE_PROGRESS_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_GORES_RELATIVE_PROGRESS_H

#include <engine/shared/protocol.h>

#include <game/client/components/qmclient/map_progress.h>
#include <game/teamscore.h>

#include <algorithm>
#include <array>
#include <span>

namespace QmGoresRelativeProgress
{
	enum class EDisplayMode
	{
		COUNT = 0,
		TEES = 1,
	};

	inline EDisplayMode ResolveDisplayMode(int Mode)
	{
		return Mode == static_cast<int>(EDisplayMode::TEES) ? EDisplayMode::TEES : EDisplayMode::COUNT;
	}

	struct SFilter
	{
		bool m_TeamOnly = false;
		bool m_UnfrozenOnly = false;
		int m_ToleranceTiles = 0;
		bool operator==(const SFilter &) const = default;
	};

	struct SPlayerSample
	{
		int m_ClientId = -1;
		int m_Team = -1;
		int m_DistanceToFinish = -1;
		bool m_Frozen = false;
		bool operator==(const SPlayerSample &) const = default;
	};

	struct SPlayerEntry
	{
		int m_ClientId = -1;
		int m_DistanceDelta = 0;
		bool m_Frozen = false;
	};

	struct SSummary
	{
		std::array<SPlayerEntry, MAX_CLIENTS> m_aAhead{};
		int m_AheadCount = 0;
		std::array<SPlayerEntry, MAX_CLIENTS> m_aBehind{};
		int m_BehindCount = 0;
	};

	inline bool IsValidDistance(int DistanceToFinish)
	{
		return DistanceToFinish >= 0 && DistanceToFinish < QmMapProgress::INF;
	}

	inline bool IsTrackedTeam(int Team, bool TeamOnly)
	{
		return Team >= TEAM_FLOCK && Team < NUM_DDRACE_TEAMS && (!TeamOnly || Team != TEAM_FLOCK);
	}

	inline bool IsPanelVisible(bool GoresGameMode, bool HasReference, int ReferenceTeam, bool TeamOnly)
	{
		return GoresGameMode && HasReference && IsTrackedTeam(ReferenceTeam, TeamOnly);
	}

	inline bool ShouldIncludePlayer(int ReferenceClientId, int ReferenceTeam, const SPlayerSample &Sample, const SFilter &Filter)
	{
		if(Sample.m_ClientId < 0 || Sample.m_ClientId >= MAX_CLIENTS || Sample.m_ClientId == ReferenceClientId)
			return false;
		if(!IsValidDistance(Sample.m_DistanceToFinish))
			return false;
		if(!IsTrackedTeam(ReferenceTeam, Filter.m_TeamOnly) || Sample.m_Team != ReferenceTeam)
			return false;
		if(Filter.m_UnfrozenOnly && Sample.m_Frozen)
			return false;
		return true;
	}

	inline SSummary BuildSummary(int ReferenceClientId, int ReferenceTeam, int ReferenceDistance, std::span<const SPlayerSample> Samples, const SFilter &Filter, int VisibleTees = MAX_CLIENTS)
	{
		SSummary Result;
		if(!IsValidDistance(ReferenceDistance) || !IsTrackedTeam(ReferenceTeam, Filter.m_TeamOnly))
			return Result;

		const auto AddPlayer = [&](auto &aEntries, int &Count, const SPlayerSample &Sample, int DistanceDelta) {
			if(Count >= MAX_CLIENTS)
				return;
			if(VisibleTees > 0)
				aEntries[Count] = {Sample.m_ClientId, DistanceDelta, Sample.m_Frozen};
			++Count;
		};
		const int Tolerance = std::max(0, Filter.m_ToleranceTiles);
		for(const SPlayerSample &Sample : Samples)
		{
			if(!ShouldIncludePlayer(ReferenceClientId, ReferenceTeam, Sample, Filter))
				continue;

			// 距终点更近的在前面，距终点更远的在后面。
			if(Sample.m_DistanceToFinish + Tolerance < ReferenceDistance)
				AddPlayer(Result.m_aAhead, Result.m_AheadCount, Sample, ReferenceDistance - Sample.m_DistanceToFinish);
			else if(Sample.m_DistanceToFinish > ReferenceDistance + Tolerance)
				AddPlayer(Result.m_aBehind, Result.m_BehindCount, Sample, Sample.m_DistanceToFinish - ReferenceDistance);
		}

		const auto OrderByDeltaAsc = [](const SPlayerEntry &Left, const SPlayerEntry &Right) {
			if(Left.m_DistanceDelta != Right.m_DistanceDelta)
				return Left.m_DistanceDelta < Right.m_DistanceDelta;
			return Left.m_ClientId < Right.m_ClientId;
		};
		// 纯人数模式不需要排序，头像模式只保证可见部分按距离排列。
		if(VisibleTees > 0)
		{
			const auto Rank = [&](auto &aEntries, int Count) {
				if(Count <= VisibleTees)
					std::sort(aEntries.begin(), aEntries.begin() + Count, OrderByDeltaAsc);
				else
					std::partial_sort(aEntries.begin(), aEntries.begin() + VisibleTees, aEntries.begin() + Count, OrderByDeltaAsc);
			};
			Rank(Result.m_aAhead, Result.m_AheadCount);
			Rank(Result.m_aBehind, Result.m_BehindCount);
		}
		return Result;
	}

	// 距离场可能在同一快照间建好，死亡消息也可立即改变冻结状态。按实际采样值复用排序。
	class CPanelSummary
	{
	public:
		struct SView
		{
			int m_ReferenceId;
			int m_ReferenceTeam;
			int m_ReferenceDistance;
			SFilter m_Filter;
			int m_VisibleTees;
			bool operator==(const SView &) const = default;
		};

	private:
		SView m_View{};
		std::array<SPlayerSample, MAX_CLIENTS> m_aSamples{};
		int m_Count = -1;
		SSummary m_Summary;

	public:
		template<typename TPlayers, typename TSample>
		const SSummary &Prepare(const SView &View, const TPlayers &Players, TSample Sample)
		{
			bool Changed = View != m_View;
			int Count = 0;
			for(const int Id : Players)
			{
				if(Count == MAX_CLIENTS)
					break;
				const auto Player = Sample(Id);
				if(!Player)
					continue;
				if(m_aSamples[Count] != *Player)
				{
					m_aSamples[Count] = *Player;
					Changed = true;
				}
				++Count;
			}
			if(Changed || Count != m_Count)
			{
				m_View = View;
				m_Count = Count;
				m_Summary = BuildSummary(View.m_ReferenceId, View.m_ReferenceTeam, View.m_ReferenceDistance,
					{m_aSamples.data(), static_cast<size_t>(Count)}, View.m_Filter, View.m_VisibleTees);
			}
			return m_Summary;
		}

		const SSummary &Preview(bool Frozen)
		{
			m_Count = -1;
			m_Summary.m_aAhead[0] = {-1, 10, false};
			m_Summary.m_aAhead[1] = {-1, 20, false};
			m_Summary.m_AheadCount = 2;
			m_Summary.m_aBehind[0] = {-1, 10, false};
			m_Summary.m_aBehind[1] = {-1, 20, false};
			m_Summary.m_aBehind[2] = {-1, 30, Frozen};
			m_Summary.m_BehindCount = 3;
			return m_Summary;
		}
	};
} // namespace QmGoresRelativeProgress

#endif // GAME_CLIENT_COMPONENTS_QMCLIENT_GORES_RELATIVE_PROGRESS_H
