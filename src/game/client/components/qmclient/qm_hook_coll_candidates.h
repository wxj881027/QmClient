#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_QM_HOOK_COLL_CANDIDATES_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_QM_HOOK_COLL_CANDIDATES_H

#include <engine/shared/protocol.h>

#include <array>
#include <bitset>
#include <cstdint>
#include <vector>

// 钩子提示线的目标位置每帧首次求交时采集，按发射者区分的资格表随队伍和快照失效。
// 分支世界和未发布的场景返回版本 0，下一帧仍重新核对全部资格。
class CQmHookCollCandidates
{
	std::array<std::vector<int>, MAX_CLIENTS> m_aCandidates;
	std::bitset<MAX_CLIENTS> m_Ready;
	uint64_t m_Revision = 0;
	bool m_TargetsReady = false;

public:
	void Reset() { m_TargetsReady = false; }

	template<typename TIds, typename P, typename F>
	const std::vector<int> &Get(int OwnId, const TIds &Ids, P &&PrepareTargets, F &&Eligible)
	{
		if(OwnId < 0 || OwnId >= MAX_CLIENTS)
		{
			static const std::vector<int> s_vEmpty;
			return s_vEmpty;
		}
		if(!m_TargetsReady)
		{
			const uint64_t Revision = PrepareTargets(m_Revision);
			if(!Revision || Revision != m_Revision)
				m_Ready.reset();
			m_Revision = Revision;
			m_TargetsReady = true;
		}

		auto &vCandidates = m_aCandidates[OwnId];
		if(!m_Ready[OwnId])
		{
			vCandidates.clear();
			for(const int Id : Ids)
			{
				if(Id != OwnId && Eligible(Id))
					vCandidates.push_back(Id);
			}
			m_Ready.set(OwnId);
		}
		return vCandidates;
	}
};

#endif
