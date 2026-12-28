#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_USAGE_TRACKING_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_USAGE_TRACKING_H

#include <list>
#include <optional>
#include <vector>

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
template<typename T, typename TVisit, typename TDefer>
bool QmVisitTrackedSkinUploads(const std::list<T *> &Usage, const std::list<T *> &Background,
	std::vector<T *> &vScratch, TVisit &&Visit, TDefer &&Defer)
{
	for(auto *pContainer : QmSkinUsageSnapshot(Usage, vScratch))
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
