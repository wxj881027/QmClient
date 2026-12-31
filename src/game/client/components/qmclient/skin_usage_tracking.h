#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_USAGE_TRACKING_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_SKIN_USAGE_TRACKING_H

#include <base/dbg.h>
#include <base/str.h>

#include <engine/completion_signal.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <list>
#include <optional>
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

// 目录可以有上万项，实际在解码或分帧上传的项很少。节点随皮肤容器生存，
// 挂上和撤销任务都不分配内存。只有主线程读写链与次序，后台只发完成通知。
template<typename T>
class CQmSkinUploads
{
public:
	struct SEntry
	{
		T *m_pNext = nullptr;
		T *m_pPrevious = nullptr;
		size_t m_ReadyIndex = 0;
		int64_t m_Order = 0;
	};

private:
	enum class EGroup
	{
		VISIBLE,
		PRIORITY,
		BACKGROUND,
		UNTRACKED,
	};
	struct SReady
	{
		T *m_pItem;
		EGroup m_Group;
		int64_t m_Order;
	};
	T *m_pHead = nullptr;
	int64_t m_Order = 0;
	CCompletionEvent m_Completed;
	bool m_Continue = false;
	std::vector<SReady> m_vReady;

public:
	const CCompletionSignal &Signal() const { return m_Completed.Signal(); }
	// 使用队列由新到旧，后台队列由旧到新，未登记的内置皮肤排在最后。
	void Touch(T *pItem, bool Priority)
	{
		++m_Order;
		pItem->m_Upload.m_Order = Priority ? m_Order : -m_Order;
	}
	void ClearOrder(T *pItem) { pItem->m_Upload.m_Order = 0; }
	void Add(T *pItem)
	{
		auto &Entry = pItem->m_Upload;
		dbg_assert(!Entry.m_pNext && !Entry.m_pPrevious && m_pHead != pItem, "Duplicate skin upload");
		Entry.m_pNext = m_pHead;
		if(m_pHead)
			m_pHead->m_Upload.m_pPrevious = pItem;
		m_pHead = pItem;
	}
	void Remove(T *pItem)
	{
		// 上传顺序通常与解码入队顺序不同，完成每一项都应能直接摘除。
		auto &Entry = pItem->m_Upload;
		dbg_assert(Entry.m_pPrevious || m_pHead == pItem, "Missing skin upload");
		if(Entry.m_pPrevious)
			Entry.m_pPrevious->m_Upload.m_pNext = Entry.m_pNext;
		else
			m_pHead = Entry.m_pNext;
		if(Entry.m_pNext)
			Entry.m_pNext->m_Upload.m_pPrevious = Entry.m_pPrevious;
		Entry.m_pPrevious = Entry.m_pNext = nullptr;
		// 前项的发布回调可以撤销后项，连同本轮快照里的借用一并解除。
		if(Entry.m_ReadyIndex < m_vReady.size() && m_vReady[Entry.m_ReadyIndex].m_pItem == pItem)
			m_vReady[Entry.m_ReadyIndex].m_pItem = nullptr;
		if(!m_pHead)
			m_Continue = false;
	}
	template<typename F>
	void ForEach(F &&Read) const
	{
		for(T *pItem = m_pHead; pItem; pItem = pItem->m_Upload.m_pNext)
			Read(pItem);
	}

	bool Pending()
	{
		if(!m_pHead)
			return false;
		if(m_Completed.Take())
			m_Continue = true;
		return m_Continue;
	}

	template<typename TReady, typename TFirst, typename TVisit, typename TDefer>
	bool Visit(TReady &&Ready, TFirst &&First, TVisit &&Publish, TDefer &&Defer)
	{
		// 先拍下已就绪的顺序。发布回调可以解除任务或调整另一个皮肤的优先级。
		m_Continue = true;
		m_vReady.clear();
		ForEach([&](T *pItem) {
			if(!Ready(pItem))
				return;
			const int64_t Order = pItem->m_Upload.m_Order;
			const EGroup Group = Order > 0 ? (First(pItem) ? EGroup::VISIBLE : EGroup::PRIORITY) :
							 (Order < 0 ? EGroup::BACKGROUND : EGroup::UNTRACKED);
			m_vReady.push_back({pItem, Group, Order});
		});
		std::sort(m_vReady.begin(), m_vReady.end(), [](const SReady &A, const SReady &B) {
			return A.m_Group != B.m_Group ? A.m_Group < B.m_Group : A.m_Order > B.m_Order;
		});
		for(size_t i = 0; i < m_vReady.size(); ++i)
			m_vReady[i].m_pItem->m_Upload.m_ReadyIndex = i;
		bool CheckBudget = true;
		bool Promoted = false;
		for(const auto &Item : m_vReady)
		{
			if(!Item.m_pItem)
				continue;
			const bool Priority = Item.m_Group <= EGroup::PRIORITY;
			if(!Priority && CheckBudget)
			{
				if(Defer())
					return false;
				CheckBudget = false;
			}
			if(!Ready(Item.m_pItem))
				continue;
			// 发布前排时刚提升的皮肤要按新视窗顺序上传，不能占用本次后台名额。
			if(!Priority && Item.m_pItem->m_Upload.m_Order > 0)
			{
				Promoted = true;
				continue;
			}
			if(!Publish(Item.m_pItem, Priority))
				return false;
		}
		m_Continue = Promoted;
		return true;
	}
};

#endif
