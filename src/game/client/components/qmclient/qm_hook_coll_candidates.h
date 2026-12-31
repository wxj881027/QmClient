#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_HOOK_COLL_CANDIDATES_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_HOOK_COLL_CANDIDATES_H

#include <engine/shared/protocol.h>

#include <game/client_id_set.h>
#include <game/teamscore.h>

#include <array>
#include <bitset>
#include <cstdint>
#include <vector>

// 快照之间仅更新钩线位置。相同队伍和命中权限共享资格位图，每名发射者首次使用时再去掉自己。
// 分支世界和未发布的场景返回版本 0，下一帧仍重新核对全部资格。
class CQmHookCollCandidates
{
	static constexpr int ALL_TARGETS = NUM_DDRACE_TEAMS;
	static constexpr int SUPER_ONLY = NUM_DDRACE_TEAMS + 1;
	static constexpr int NUM_GROUPS = NUM_DDRACE_TEAMS + 2;
	std::array<CClientIdSet, NUM_GROUPS> m_aGroups;
	std::bitset<NUM_GROUPS> m_GroupsReady;
	std::array<std::vector<int>, MAX_CLIENTS> m_aCandidates;
	std::bitset<MAX_CLIENTS> m_Ready;
	uint64_t m_Revision = 0;
	unsigned m_Generation = 0;
	bool m_TargetsReady = false;
	bool m_Grouped = false;

public:
	void Reset()
	{
		++m_Generation;
		m_TargetsReady = false;
	}

private:
	template<typename TIds, typename P, typename F, typename K>
	const std::vector<int> &Collect(int OwnId, const TIds &Ids, P &&PrepareTargets, bool Grouped, K &&GroupKey, F &&Eligible)
	{
		static const std::vector<int> s_vEmpty;
		if(OwnId < 0 || OwnId >= MAX_CLIENTS)
			return s_vEmpty;

		const unsigned Generation = m_Generation;
		if(!m_TargetsReady)
		{
			const uint64_t Revision = PrepareTargets(m_Revision);
			if(Generation != m_Generation)
				return s_vEmpty;
			if(!Revision || Revision != m_Revision)
			{
				m_Ready.reset();
				m_GroupsReady.reset();
			}
			m_Revision = Revision;
			m_TargetsReady = true;
		}

		if(Grouped != m_Grouped)
		{
			m_Grouped = Grouped;
			m_Ready.reset();
			m_GroupsReady.reset();
		}

		auto &vCandidates = m_aCandidates[OwnId];
		if(!m_Ready[OwnId])
		{
			const int Group = GroupKey(OwnId);
			if(!m_GroupsReady[Group])
			{
				CClientIdSet Members;
				for(const int Id : Ids)
					if(Eligible(Group, Id))
						Members.insert(Id);
				if(Generation != m_Generation)
					return s_vEmpty;
				m_aGroups[Group] = Members;
				m_GroupsReady.set(Group);
			}
			auto Allowed = m_aGroups[Group];
			Allowed.erase(OwnId);
			vCandidates.clear();
			Allowed.VisitSnapshot([&](int Id) { vCandidates.push_back(Id); });
			m_Ready.set(OwnId);
		}
		return vCandidates;
	}

public:
	template<typename TIds, typename P, typename F>
	const std::vector<int> &Get(int OwnId, const TIds &Ids, P &&PrepareTargets, F &&Eligible)
	{
		return Collect(OwnId, Ids, PrepareTargets, false, [](int Id) { return Id; }, [&](int, int Id) { return Id != OwnId && Eligible(Id); });
	}

	template<typename TIds, typename P, typename T, typename C>
	const std::vector<int> &GetShared(int OwnId, const TIds &Ids, P &&PrepareTargets, const T &Targets, const CTeamsCore &Teams, const C &Clients)
	{
		// 练习参与者使用练习世界的标记。发射者不在目标集合时仍需读取本人的权限。
		const auto GroupOf = [&](const auto &Own) {
			return Own.m_Super ? ALL_TARGETS : (Own.m_Solo || Own.m_HookHitDisabled ? SUPER_ONLY : Teams.Team(OwnId));
		};
		const auto GroupKey = [&](int Id) { return Ids.Contains(Id) ? GroupOf(Targets[Id]) : GroupOf(Clients[Id]); };
		return Collect(OwnId, Ids, PrepareTargets, true, GroupKey, [&](int Group, int Id) {
			const auto &Target = Targets[Id];
			// 超级队伍仍受单人和禁钩限制，动态队号由 SameTeam 解释。
			return Target.m_Super || Group == ALL_TARGETS || (Group != SUPER_ONLY && !Target.m_Solo && Teams.SameTeam(Id, OwnId));
		});
	}
};

#endif
