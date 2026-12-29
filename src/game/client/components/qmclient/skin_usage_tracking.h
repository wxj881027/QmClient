#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_USAGE_TRACKING_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_USAGE_TRACKING_H

#include <base/str.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <list>
#include <optional>
#include <type_traits>
#include <vector>

// 主线程一次释放、回收或设备恢复期间，玩家资料不会被网络包改写。
// 仅在第一次查询时借用活跃名称，批次结束即失效。包括尚未发布到场景的 0.7 玩家。
template<size_t Capacity>
class CQmActiveSkinNames
{
	std::array<const char *, Capacity> m_apNames;
	size_t m_Count = 0;
	bool m_Collected = false;
	bool m_Indexed = false;

	static bool Less(const char *pLeft, const char *pRight) { return str_comp_nocase(pLeft, pRight) < 0; }

public:
	template<typename TClient>
	bool Contains(const TClient (&aClients)[Capacity], const char *pName)
	{
		if(!pName || !*pName)
			return false;
		if(!m_Collected)
		{
			for(const auto &Client : aClients)
				if(Client.m_Active && Client.m_aSkinName[0])
					m_apNames[m_Count++] = Client.m_aSkinName;
			m_Collected = true;
		}
		else if(!m_Indexed && m_Count >= 12)
		{
			// 单条释放、小房间直接比较，只有同批多次查询才建立有序索引。
			std::sort(m_apNames.begin(), m_apNames.begin() + m_Count, Less);
			m_Indexed = true;
		}
		const auto End = m_apNames.begin() + m_Count;
		if(m_Indexed)
			return std::binary_search(m_apNames.begin(), End, pName, Less);
		return std::any_of(m_apNames.begin(), End, [&](const char *pOther) { return str_comp_nocase(pOther, pName) == 0; });
	}
};

// 已有使用节点直接移到队首，不重新分配或失效其引用。
template<typename TList, typename TEntry>
void QmTouchSkinUsageEntry(TList &Usage, std::optional<typename TList::iterator> &Entry,
	TList &Background, std::optional<typename TList::iterator> &BackgroundEntry, TEntry Value)
{
	if(Entry.has_value())
		Usage.splice(Usage.begin(), Usage, Entry.value());
	else
	{
		// 只有新节点成功后才能撤销旧后台身份；分配异常保留原记录。
		Usage.emplace_front(Value);
		Entry = Usage.begin();
	}
	if(BackgroundEntry.has_value())
	{
		Background.erase(BackgroundEntry.value());
		BackgroundEntry.reset();
	}
}

// SetState 和 OnSkinUpdate 会重排节点。快照只借用容器地址，回调期间不持有链表迭代器。
template<typename T>
const std::vector<T *> &QmSkinUsageSnapshot(const std::list<T *> &Queue, std::vector<T *> &vScratch, bool Reverse = false)
{
	vScratch.clear();
	vScratch.reserve(Queue.size());
	if(Reverse)
	{
		for(auto It = Queue.rbegin(); It != Queue.rend(); ++It)
			vScratch.push_back(*It);
	}
	else
	{
		for(auto *pContainer : Queue)
			vScratch.push_back(pContainer);
	}
	return vScratch;
}

// 优先队列的发布可能把后台项提升为可见项，因此必须在前一阶段结束后再拍后台快照。
// 预算中断或策略要求推迟时返回 false，调用方也不得继续未登记项的兜底扫描。
template<typename T, typename TVisit, typename TDefer, typename TFirst = std::nullptr_t>
bool QmVisitTrackedSkinUploads(const std::list<T *> &Usage, const std::list<T *> &Background,
	std::vector<T *> &vScratch, TVisit &&Visit, TDefer &&Defer, TFirst First = nullptr)
{
	if constexpr(std::is_same_v<TFirst, std::nullptr_t>)
		QmSkinUsageSnapshot(Usage, vScratch);
	else
	{
		// 回调会改变优先级。先确定整批顺序，两端填入同一块缓冲，再恢复后半段的原顺序。
		vScratch.resize(Usage.size());
		auto Front = vScratch.begin();
		auto Back = vScratch.end();
		for(auto *pContainer : Usage)
		{
			if(First(pContainer))
				*Front++ = pContainer;
			else
				*--Back = pContainer;
		}
		std::reverse(Back, vScratch.end());
	}
	for(auto *pContainer : vScratch)
		if(!Visit(pContainer, true))
			return false;
	if(Defer())
		return false;
	for(auto *pContainer : QmSkinUsageSnapshot(Background, vScratch))
		if(!Visit(pContainer, false))
			return false;
	return true;
}

#endif
