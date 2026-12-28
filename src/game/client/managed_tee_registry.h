#ifndef GAME_CLIENT_MANAGED_TEE_REGISTRY_H
#define GAME_CLIENT_MANAGED_TEE_REGISTRY_H

#include "components/qmclient/skin_name_index.h"
#include "render.h"

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

// 聊天行、玩家、回放和预览分别持有自己的渲染信息。目录不延长使用期，只在资源事件到达时查询。
class CManagedTeeRegistry
{
	using TInfo = CManagedTeeRenderInfo;
	using TEntry = std::pair<size_t, size_t>;
	static constexpr size_t INDEX_THRESHOLD = 16;
	std::vector<std::weak_ptr<TInfo>> m_vEntries;
	std::vector<TEntry> m_vNames;
	bool m_NamesReady = false;
	size_t m_SweepAt = INDEX_THRESHOLD;
	unsigned m_Depth = 0;

	class CVisit
	{
		unsigned &m_Depth;

	public:
		explicit CVisit(unsigned &Depth) : m_Depth(Depth) { ++m_Depth; }
		~CVisit() { --m_Depth; }
	};

	void Sweep()
	{
		if(m_Depth)
			return;
		if(std::erase_if(m_vEntries, [](const auto &pInfo) { return pInfo.expired(); }))
			m_NamesReady = false;
		m_SweepAt = m_vEntries.size() + std::max(INDEX_THRESHOLD, m_vEntries.size() / 2);
	}

	void IndexNames()
	{
		if(m_NamesReady)
			return;
		Sweep();
		m_vNames.clear();
		m_vNames.reserve(m_vEntries.size());
		for(size_t i = 0; i < m_vEntries.size(); ++i)
		{
			const auto pInfo = m_vEntries[i].lock();
			if(pInfo && (pInfo->SkinDescriptor().m_Flags & CSkinDescriptor::FLAG_SIX))
				m_vNames.emplace_back(CSkinNameIndex::Hash(pInfo->SkinDescriptor().m_aSkinName), i);
		}
		std::sort(m_vNames.begin(), m_vNames.end());
		m_NamesReady = true;
	}

public:
	void Add(const std::shared_ptr<TInfo> &pInfo)
	{
		if(m_vEntries.size() >= m_SweepAt)
			Sweep();
		m_vEntries.emplace_back(pInfo);
		m_NamesReady = false;
	}

	bool Rebind(TInfo &Info, const CSkinDescriptor &Descriptor)
	{
		if(Info.SkinDescriptor() == Descriptor)
			return false;
		Info.m_SkinDescriptor = Descriptor;
		Info.SetDescriptorRenderInfoReady(false);
		m_NamesReady = false;
		return true;
	}

	template<typename F>
	void VisitUsedNames(F &&Use)
	{
		Visit([&](const auto &pInfo) {
			const auto &Descriptor = pInfo->SkinDescriptor();
			if((Descriptor.m_Flags & CSkinDescriptor::FLAG_SIX) && CSkin::IsValidName(Descriptor.m_aSkinName))
				Use(Descriptor.m_aSkinName);
		});
	}

	template<typename F>
	void Visit(F &&Use)
	{
		bool Expired = false;
		{
			CVisit Guard(m_Depth);
			// 回调可释放其它对象，也可注册新对象或嵌套刷新。只访问开始时已有的槽位。
			const size_t End = m_vEntries.size();
			for(size_t i = 0; i < End; ++i)
			{
				if(const auto pInfo = m_vEntries[i].lock())
					Use(pInfo);
				else
					Expired = true;
			}
		}
		if(Expired)
			Sweep();
	}

	template<typename F>
	void VisitName(const char *pName, const char *pBaseName, F &&Use)
	{
		const auto Match = [&](const std::shared_ptr<TInfo> &pInfo) {
			const auto &Descriptor = pInfo->SkinDescriptor();
			if((Descriptor.m_Flags & CSkinDescriptor::FLAG_SIX) &&
				(str_utf8_comp_nocase(Descriptor.m_aSkinName, pName) == 0 ||
					(pBaseName && str_utf8_comp_nocase(Descriptor.m_aSkinName, pBaseName) == 0)))
				Use(pInfo);
		};
		if(m_Depth || m_vEntries.size() < INDEX_THRESHOLD)
		{
			Visit(Match);
			return;
		}

		IndexNames();
		CVisit Guard(m_Depth);
		// 名称与去前缀名称按注册次序归并，哈希只用于缩小范围，最终核实完整名称。
		const size_t Hash = CSkinNameIndex::Hash(pName);
		const size_t Base = pBaseName ? CSkinNameIndex::Hash(pBaseName) : Hash;
		const auto End = m_vNames.end();
		auto A = std::lower_bound(m_vNames.begin(), End, TEntry{Hash, 0});
		auto B = Base == Hash ? End : std::lower_bound(m_vNames.begin(), End, TEntry{Base, 0});
		while((A != End && A->first == Hash) || (B != End && B->first == Base))
		{
			const bool TakeA = A != End && A->first == Hash && (B == End || B->first != Base || A->second < B->second);
			const size_t Slot = TakeA ? (A++)->second : (B++)->second;
			if(const auto pInfo = m_vEntries[Slot].lock())
				Match(pInfo);
		}
	}
};

#endif
