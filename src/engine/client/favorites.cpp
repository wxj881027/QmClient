#include <base/log.h>
#include <base/system.h>

#include <engine/favorites.h>
#include <engine/shared/config.h>
#include <engine/shared/protocol.h>

#include <algorithm>
#include <exception>
#include <unordered_map>
#include <vector>

namespace
{

	class CFavorites : public IFavorites
	{
	protected:
		void OnConfigSave(IConfigManager *pConfigManager) override;

	public:
		uint64_t Revision() const override { return m_Revision; }
		SStatus GetStatus(const NETADDR *pAddrs, int NumAddrs) const override;
		TRISTATE IsFavorite(const NETADDR *pAddrs, int NumAddrs) const override;
		TRISTATE IsPingAllowed(const NETADDR *pAddrs, int NumAddrs) const override;
		void Add(const NETADDR *pAddrs, int NumAddrs) override;
		void AllowPing(const NETADDR *pAddrs, int NumAddrs, bool AllowPing) override;
		void Remove(const NETADDR *pAddrs, int NumAddrs) override;
		void AllEntries(const CEntry **ppEntries, int *pNumEntries) override;

	private:
		uint64_t m_Revision = 1;
		std::vector<CEntry> m_vEntries;
		std::unordered_map<NETADDR, int> m_ByAddr;

		CEntry *Entry(const NETADDR &Addr);
		const CEntry *Entry(const NETADDR &Addr) const;
		// `pEntry` must come from the `m_vEntries` vector.
		void RemoveEntry(CEntry *pEntry);
	};

	void CFavorites::OnConfigSave(IConfigManager *pConfigManager)
	{
		for(const auto &Entry : m_vEntries)
		{
			if(Entry.m_NumAddrs > 1)
			{
				pConfigManager->WriteLine("begin_favorite_group");
			}
			for(int i = 0; i < Entry.m_NumAddrs; i++)
			{
				// 0.7 地址会加 `tw-0.7+udp://` 前缀，缓冲区要留出前缀长度。
				char aAddr[NETADDR_MAXSTRSIZE + 16];
				char aBuffer[128];
				net_addr_str(&Entry.m_aAddrs[i], aBuffer, sizeof(aBuffer), true);

				if(Entry.m_aAddrs[i].type & NETTYPE_TW7)
				{
					str_format(
						aAddr,
						sizeof(aAddr),
						"tw-0.7+udp://%s",
						aBuffer);
				}
				else
				{
					str_copy(aAddr, aBuffer);
				}

				if(!Entry.m_AllowPing)
				{
					str_format(aBuffer, sizeof(aBuffer), "add_favorite %s", aAddr);
				}
				else
				{
					// Add quotes to the first parameter for backward
					// compatibility with versions that took a `r` console
					// parameter.
					str_format(aBuffer, sizeof(aBuffer), "add_favorite \"%s\" allow_ping", aAddr);
				}
				pConfigManager->WriteLine(aBuffer);
			}
			if(Entry.m_NumAddrs > 1)
			{
				pConfigManager->WriteLine("end_favorite_group");
			}
		}
	}

	IFavorites::SStatus CFavorites::GetStatus(const NETADDR *pAddrs, int NumAddrs) const
	{
		// 允许测延迟只看收藏地址。空地址组或没有任何收藏地址时，对应的全称判断为真。
		int Favorites = 0;
		int Allowed = 0;
		for(int i = 0; i < NumAddrs; ++i)
		{
			if(const CEntry *pEntry = Entry(pAddrs[i]))
			{
				++Favorites;
				if(pEntry->m_AllowPing)
					++Allowed;
			}
		}
		const auto State = [](int Matching, int Total) {
			return Matching == Total ? TRISTATE::ALL : Matching == 0 ? TRISTATE::NONE : TRISTATE::SOME;
		};
		return {State(Favorites, std::max(NumAddrs, 0)), State(Allowed, Favorites)};
	}

	TRISTATE CFavorites::IsFavorite(const NETADDR *pAddrs, int NumAddrs) const
	{
		return GetStatus(pAddrs, NumAddrs).m_Favorite;
	}

	TRISTATE CFavorites::IsPingAllowed(const NETADDR *pAddrs, int NumAddrs) const
	{
		return GetStatus(pAddrs, NumAddrs).m_AllowPing;
	}

	void CFavorites::Add(const NETADDR *pAddrs, int NumAddrs)
	{
		if(NumAddrs <= 0)
		{
			log_error("client", "discarding empty favorite group");
			return;
		}
		// 先保存并去重地址，避免压缩旧分组后再次访问同一条目或借用的地址数组。
		CEntry NewEntry{};
		const int InputCount = std::min(NumAddrs, (int)std::size(NewEntry.m_aAddrs));
		for(int i = 0; i < InputCount; i++)
		{
			const auto pEnd = NewEntry.m_aAddrs + NewEntry.m_NumAddrs;
			if(std::find(NewEntry.m_aAddrs, pEnd, pAddrs[i]) == pEnd)
				NewEntry.m_aAddrs[NewEntry.m_NumAddrs++] = pAddrs[i];
		}
		// 先分配新索引和条目容量，准备失败时旧分组和索引保持可用。
		constexpr int UNASSIGNED_ENTRY = -1;
		try
		{
			for(int i = 0; i < NewEntry.m_NumAddrs; i++)
				m_ByAddr.try_emplace(NewEntry.m_aAddrs[i], UNASSIGNED_ENTRY);
			if(m_vEntries.size() == m_vEntries.capacity())
				m_vEntries.reserve(m_vEntries.size() + std::max<size_t>(1, m_vEntries.size() / 2));
		}
		catch(const std::exception &)
		{
			for(int i = 0; i < NewEntry.m_NumAddrs; i++)
			{
				const auto It = m_ByAddr.find(NewEntry.m_aAddrs[i]);
				if(It != m_ByAddr.end() && It->second == UNASSIGNED_ENTRY)
					m_ByAddr.erase(It);
			}
			log_error("client", "could not allocate favorite group");
			return;
		}

		for(int i = 0; i < NewEntry.m_NumAddrs; i++)
		{
			const NETADDR &Addr = NewEntry.m_aAddrs[i];
			const int OldIndex = m_ByAddr.at(Addr);
			if(OldIndex == UNASSIGNED_ENTRY)
				continue;

			CEntry *pEntry = &m_vEntries[OldIndex];
			for(int j = 0; j < pEntry->m_NumAddrs; j++)
			{
				if(pEntry->m_aAddrs[j] == Addr)
				{
					pEntry->m_aAddrs[j] = pEntry->m_aAddrs[--pEntry->m_NumAddrs];
					break;
				}
			}
			if(pEntry->m_NumAddrs == 0)
				RemoveEntry(pEntry);
		}

		const int NewIndex = m_vEntries.size();
		for(int i = 0; i < NewEntry.m_NumAddrs; i++)
			m_ByAddr.at(NewEntry.m_aAddrs[i]) = NewIndex;
		m_vEntries.push_back(NewEntry);
		++m_Revision;
	}

	void CFavorites::AllowPing(const NETADDR *pAddrs, int NumAddrs, bool AllowPing)
	{
		for(int i = 0; i < NumAddrs; i++)
		{
			CEntry *pEntry = Entry(pAddrs[i]);
			if(pEntry == nullptr || pEntry->m_AllowPing == AllowPing)
			{
				continue;
			}
			pEntry->m_AllowPing = AllowPing;
			++m_Revision;
		}
	}

	void CFavorites::Remove(const NETADDR *pAddrs, int NumAddrs)
	{
		// AllEntries 可借出组内地址。删除首个分组会让尾组占用原槽位，先固定这组查询。
		NETADDR aAddresses[MAX_SERVER_ADDRESSES];
		if(NumAddrs > 1 && NumAddrs <= (int)std::size(aAddresses))
		{
			std::copy_n(pAddrs, NumAddrs, aAddresses);
			pAddrs = aAddresses;
		}
		for(int i = 0; i < NumAddrs; i++)
		{
			CEntry *pEntry = Entry(pAddrs[i]);
			if(pEntry == nullptr)
			{
				continue;
			}
			for(int j = 0; j < pEntry->m_NumAddrs; j++)
			{
				m_ByAddr.erase(pEntry->m_aAddrs[j]);
			}
			RemoveEntry(pEntry);
			++m_Revision;
		}
	}

	void CFavorites::AllEntries(const CEntry **ppEntries, int *pNumEntries)
	{
		*ppEntries = m_vEntries.data();
		*pNumEntries = m_vEntries.size();
	}

	CFavorites::CEntry *CFavorites::Entry(const NETADDR &Addr)
	{
		auto Entry = m_ByAddr.find(Addr);
		if(Entry == m_ByAddr.end())
		{
			return nullptr;
		}
		return &m_vEntries[Entry->second];
	}

	const CFavorites::CEntry *CFavorites::Entry(const NETADDR &Addr) const
	{
		auto Entry = m_ByAddr.find(Addr);
		if(Entry == m_ByAddr.end())
		{
			return nullptr;
		}
		return &m_vEntries[Entry->second];
	}

	void CFavorites::RemoveEntry(CEntry *pEntry)
	{
		// Replace the entry
		int Index = pEntry - m_vEntries.data();
		*pEntry = m_vEntries[m_vEntries.size() - 1];
		m_vEntries.pop_back();
		if(Index != (int)m_vEntries.size())
		{
			for(int i = 0; i < pEntry->m_NumAddrs; i++)
			{
				m_ByAddr.at(pEntry->m_aAddrs[i]) = Index;
			}
		}
	}

} // namespace

void IFavorites::ConfigSaveCallback(IConfigManager *pConfigManager, void *pUserData)
{
	((IFavorites *)pUserData)->OnConfigSave(pConfigManager);
}

std::unique_ptr<IFavorites> CreateFavorites()
{
	return std::make_unique<CFavorites>();
}
