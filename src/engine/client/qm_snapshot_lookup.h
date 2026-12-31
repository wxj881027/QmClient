#ifndef ENGINE_CLIENT_QM_SNAPSHOT_LOOKUP_H
#define ENGINE_CLIENT_QM_SNAPSHOT_LOOKUP_H

#include <engine/shared/snapshot.h>
#include <engine/shared/uuid_manager.h>

#include <array>
#include <optional>
#include <utility>

// 类型编号只在一份快照内有效。缓存声明所在的条目下标，回放标记无效后重新按原顺序解析。
class CQmSnapshotTypes
{
	struct SMapping
	{
		int m_Input;
		int m_Output;
		int m_Description;

		constexpr SMapping() noexcept :
			m_Input(-1), m_Output(-1), m_Description(-1) {}

		bool Matches(const CSnapshot &Snapshot, int Internal) const
		{
			return m_Description < 0 ||
			       (m_Description < Snapshot.NumItems() && Snapshot.GetItem(m_Description)->Key() == Internal);
		}
	};

	using TMappings = std::array<SMapping, 32>;
	const CSnapshot *m_pSource;
	mutable std::optional<TMappings> m_External;
	mutable std::optional<TMappings> m_Internal;
	mutable std::optional<CSnapshotItemIndex> m_Index;
	mutable bool m_Searched = false;

	const CSnapshotItemIndex *Index() const
	{
		if(m_Index)
			return &*m_Index;
		if(m_pSource->NumItems() < 12 || m_pSource->NumItems() > CSnapshot::MAX_ITEMS)
			return nullptr;
		// 只读一次的快照直接查找。再次查找时才付出建表成本。
		if(!m_Searched)
		{
			m_Searched = true;
			return nullptr;
		}
		return &m_Index.emplace(*m_pSource);
	}

public:
	explicit CQmSnapshotTypes(const CSnapshot *pSource) :
		m_pSource(pSource) {}

	int ItemType(const CSnapshot &Snapshot, int Internal) const
	{
		if(Internal < CSnapshot::OFFSET_UUID_TYPE)
			return Internal;
		if(&Snapshot != m_pSource)
			return Snapshot.GetExternalItemType(Internal);
		if(!m_External)
			m_External.emplace();
		auto &Entry = (*m_External)[Internal % m_External->size()];
		if(Entry.m_Input != Internal || !Entry.Matches(Snapshot, Internal))
		{
			Entry.m_Input = Internal;
			Entry.m_Output = Snapshot.GetExternalItemType(Internal, &Entry.m_Description, Index());
		}
		return Entry.m_Output;
	}

	const void *Find(const CSnapshot &Snapshot, int Type, int Id) const
	{
		if(&Snapshot != m_pSource)
			return Snapshot.FindItem(Type, Id);
		if(Type < 0 || Id < 0 || Id > CSnapshot::MAX_ID)
			return nullptr;
		int Internal = Type;
		if(Type >= OFFSET_UUID)
		{
			if(!m_Internal)
				m_Internal.emplace();
			auto &Entry = (*m_Internal)[Type % m_Internal->size()];
			if(Entry.m_Input != Type || !Entry.Matches(Snapshot, Entry.m_Output))
			{
				Entry.m_Input = Type;
				Entry.m_Output = Snapshot.GetInternalItemType(Type, &Entry.m_Description);
			}
			Internal = Entry.m_Output;
			if(Internal < 0)
				return nullptr;
		}
		const int Key = static_cast<int>((static_cast<unsigned>(Internal) << 16) | static_cast<unsigned>(Id));
		const auto *pIndex = Index();
		const int Item = pIndex ? pIndex->Find(Snapshot, Key) : Snapshot.GetItemIndex(Key);
		return Item < 0 ? nullptr : Snapshot.GetItem(Item)->Data();
	}
};

// 跟随两个展示游标的索引。推进时只翻转槽号，原当前快照变成上一份时继续复用已解析的结果。
// 不能只比较地址，网络历史、回放跳转和合影都可能在旧地址写入新内容。
class CQmSnapshotLookup
{
	const CSnapshot *m_pCurrent = nullptr;
	const CSnapshot *m_pPrevious = nullptr;
	unsigned m_CurrentSlot = 0;
	mutable std::array<std::optional<CQmSnapshotTypes>, 2> m_aViews;

	const CQmSnapshotTypes *Types(const CSnapshot &Snapshot) const
	{
		if(&Snapshot != m_pCurrent && &Snapshot != m_pPrevious)
			return nullptr;
		auto &View = m_aViews[&Snapshot == m_pCurrent ? m_CurrentSlot : m_CurrentSlot ^ 1u];
		if(!View)
			View.emplace(&Snapshot);
		return &*View;
	}

public:
	// 发布可能触发嵌套回调。外层退出以前，接收流不得归还旧快照持有的内存。
	class CScope
	{
		const CQmSnapshotLookup *&m_pActive;
		const CQmSnapshotLookup *m_pOuter;

	public:
		CScope(const CQmSnapshotLookup *&pActive, const CQmSnapshotLookup &Lookup) :
			m_pActive(pActive),
			m_pOuter(std::exchange(pActive, &Lookup)) {}
		CScope(const CScope &) = delete;
		CScope &operator=(const CScope &) = delete;
		~CScope() { m_pActive = m_pOuter; }
	};

	CQmSnapshotLookup() = default;
	CQmSnapshotLookup(const CQmSnapshotLookup &) = delete;
	CQmSnapshotLookup &operator=(const CQmSnapshotLookup &) = delete;

	void Reset(const CSnapshot *pCurrent = nullptr, const CSnapshot *pPrevious = nullptr)
	{
		m_pCurrent = pCurrent;
		m_pPrevious = pPrevious;
		m_CurrentSlot = 0;
		for(auto &View : m_aViews)
			View.reset();
	}

	void Advance(const CSnapshot *pCurrent)
	{
		m_pPrevious = m_pCurrent;
		m_pCurrent = pCurrent;
		m_CurrentSlot ^= 1u;
		m_aViews[m_CurrentSlot].reset();
	}

	int ItemType(const CSnapshot &Snapshot, int Internal) const
	{
		if(Internal < CSnapshot::OFFSET_UUID_TYPE)
			return Internal;
		const auto *pTypes = Types(Snapshot);
		return pTypes ? pTypes->ItemType(Snapshot, Internal) : Snapshot.GetExternalItemType(Internal);
	}

	const void *Find(const CSnapshot &Snapshot, int Type, int Id) const
	{
		const auto *pTypes = Types(Snapshot);
		return pTypes ? pTypes->Find(Snapshot, Type, Id) : Snapshot.FindItem(Type, Id);
	}
};

#endif
