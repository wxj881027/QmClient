#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_HOOK_COLL_CANDIDATES_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_HOOK_COLL_CANDIDATES_H

#include <engine/shared/protocol.h>

#include <game/teamscore.h>

#include <algorithm>
#include <array>
#include <vector>

// 仅用于钩子提示线：同一轮绘制的逐 tick 模拟共享可命中玩家名单。
class CQmHookCollCandidates
{
	static constexpr int ALL_TARGETS = NUM_DDRACE_TEAMS;
	static constexpr int SUPER_ONLY = NUM_DDRACE_TEAMS + 1;
	static constexpr int NUM_GROUPS = NUM_DDRACE_TEAMS + 2;

	enum class EList : unsigned char
	{
		EMPTY,
		OWNER,
		GROUP,
	};

	std::array<std::vector<int>, NUM_GROUPS> m_aCandidates;
	std::array<EList, NUM_GROUPS> m_aReady{};
	unsigned m_Generation = 0;
	bool m_TargetsReady = false;
	int m_LastOwner = -1;
	std::vector<int> m_vWithoutOwner;

	template<typename P>
	bool Prepare(P &&PrepareTargets)
	{
		if(!m_TargetsReady)
		{
			const auto Generation = m_Generation;
			PrepareTargets();
			if(Generation != m_Generation)
				return false;
			m_TargetsReady = true;
		}
		return true;
	}

	template<typename F>
	const std::vector<int> &Collect(int Key, EList Kind, F &&Eligible)
	{
		auto &vCandidates = m_aCandidates[Key];
		if(m_aReady[Key] != Kind)
		{
			m_aReady[Key] = EList::EMPTY;
			vCandidates.clear();
			for(int Id = 0; Id < MAX_CLIENTS; ++Id)
			{
				if(Eligible(Id))
					vCandidates.push_back(Id);
			}
			m_aReady[Key] = Kind;
		}
		return vCandidates;
	}

public:
	void Reset()
	{
		++m_Generation;
		m_aReady.fill(EList::EMPTY);
		m_vWithoutOwner.clear();
		m_TargetsReady = false;
		m_LastOwner = -1;
	}

	template<typename P, typename F>
	const std::vector<int> &Get(int OwnId, P &&PrepareTargets, F &&Eligible)
	{
		if(!Prepare(PrepareTargets))
			return m_vWithoutOwner;
		return Collect(OwnId, EList::OWNER, [&](int Id) { return Id != OwnId && Eligible(Id); });
	}

	// 同一条提示线逐段消费返回值。查询其他玩家或 Reset 后不再借用这份名单。
	template<typename P, typename T>
	const std::vector<int> &GetShared(int OwnId, P &&PrepareTargets, const T &Targets, const CTeamsCore &Teams)
	{
		if(m_LastOwner == OwnId)
			return m_vWithoutOwner;

		if(!Prepare(PrepareTargets))
			return m_vWithoutOwner;
		const auto &Own = Targets[OwnId];
		// 超级玩家跳过所有限制。超级队伍仍受单人和禁钩限制，动态队号由 SameTeam 解释。
		const int Group = Own.m_Super ? ALL_TARGETS : (Own.m_Solo || Own.m_HookHitDisabled ? SUPER_ONLY : Teams.Team(OwnId));
		const auto &vGroup = Collect(Group, EList::GROUP, [&](int Id) {
			const auto &Target = Targets[Id];
			return Target.m_Valid && (Target.m_Super || Group == ALL_TARGETS ||
							 (Group != SUPER_ONLY && !Target.m_Solo && Teams.SameTeam(Id, OwnId)));
		});

		// 在空间筛选前排除自己，保留候选数量、升序和直接扫描的切换条件。
		auto Self = std::lower_bound(vGroup.begin(), vGroup.end(), OwnId);
		m_vWithoutOwner.reserve(vGroup.size());
		m_LastOwner = -1;
		m_vWithoutOwner.assign(vGroup.begin(), Self);
		if(Self != vGroup.end() && *Self == OwnId)
			++Self;
		m_vWithoutOwner.insert(m_vWithoutOwner.end(), Self, vGroup.end());
		m_LastOwner = OwnId;
		return m_vWithoutOwner;
	}
};

#endif
