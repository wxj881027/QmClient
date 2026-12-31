#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_SELECTION_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_SELECTION_H

#include <base/str.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <new>
#include <optional>
#include <set>
#include <string>
#include <vector>

struct SQmBrowserVisibleItems
{
	int m_Begin;
	int m_End;
};

// 列表与卡片网格均按整行跳过，保留上下各一行供滚动动画、边缘命中和裁剪。
inline SQmBrowserVisibleItems QmBrowserVisibleItems(int Count, int Columns, float RowStep, float ScrollY, float Height, bool VisitAll = false)
{
	if(Count <= 0)
		return {0, 0};
	if(VisitAll || Columns <= 0 || RowStep <= 0.0f || !std::isfinite(RowStep) || !std::isfinite(ScrollY) || !std::isfinite(Height))
		return {0, Count};
	const int Rows = 1 + (Count - 1) / Columns;
	const auto FirstItem = [&](float Row) {
		return Row >= static_cast<float>(Rows) ? Count : static_cast<int>(Row) * Columns;
	};
	ScrollY = std::max(0.0f, ScrollY);
	const int Begin = FirstItem(std::max(0.0f, std::floor(ScrollY / RowStep) - 1.0f));
	const int End = FirstItem(std::ceil((ScrollY + std::max(0.0f, Height)) / RowStep) + 1.0f);
	return {Begin, std::max(Begin, End)};
}

// 控件身份跟随地图名，顺序索引只在收藏成员变化时维护，滚动时可以直接定位可见行。
template<typename TRow>
class CQmBrowserFavoriteRows
{
	using TRows = std::map<std::string, TRow>;
	TRows m_Rows;
	std::vector<typename TRows::value_type *> m_vOrder;
	const std::set<std::string> *m_pSource = nullptr;
	uint64_t m_Revision = 0;

public:
	CQmBrowserFavoriteRows() = default;
	CQmBrowserFavoriteRows(const CQmBrowserFavoriteRows &) = delete;
	CQmBrowserFavoriteRows &operator=(const CQmBrowserFavoriteRows &) = delete;

	bool Update(const std::set<std::string> &Maps, uint64_t Revision)
	{
		if(m_pSource == &Maps && m_Revision == Revision)
			return false;
		m_pSource = nullptr;
		m_vOrder.clear();
		m_vOrder.reserve(Maps.size());
		bool Changed = false;
		auto It = m_Rows.begin();
		for(const auto &Name : Maps)
		{
			while(It != m_Rows.end() && It->first < Name)
			{
				It = m_Rows.erase(It);
				Changed = true;
			}
			if(It == m_Rows.end() || It->first != Name)
			{
				It = m_Rows.try_emplace(It, Name);
				Changed = true;
			}
			m_vOrder.push_back(&*It);
			++It;
		}
		if(It != m_Rows.end())
		{
			m_Rows.erase(It, m_Rows.end());
			Changed = true;
		}
		m_pSource = &Maps;
		m_Revision = Revision;
		return Changed;
	}

	TRows::value_type &operator[](size_t Index) { return *m_vOrder[Index]; }
};

// 引擎排序后未开启地图筛选时，行号即排序下标。补查独立保存待处理项，
// 不必为了重试再次分类整个列表，开启星级筛选后不可见的地图仍然能被补查。
class CQmBrowserServerRows
{
public:
	struct SFilter
	{
		uint64_t m_SortedRevision;
		uint64_t m_CatalogRevision;
		uint64_t m_FavoriteRevision;
		int m_Count;
		int m_StarMask;
		int m_CategoryMask;
		bool m_EmptyOnly;
		bool m_FavoriteOnly;
		bool m_SortDifficulty;
		int m_StarExcludeMask = 0;
		int m_CategoryExcludeMask = 0;
		int m_BoolIncludes = 0;
		int m_BoolExcludes = 0;
		bool m_SearchDifficulty = false;
		bool NeedsDifficulty() const { return m_StarMask || m_CategoryMask || m_StarExcludeMask || m_CategoryExcludeMask || m_SortDifficulty || m_SearchDifficulty; }
		bool Filtered() const { return m_StarMask || m_CategoryMask || m_StarExcludeMask || m_CategoryExcludeMask || m_EmptyOnly || m_FavoriteOnly || m_BoolIncludes || m_BoolExcludes; }
		bool operator==(const SFilter &) const = default;
	};
	struct SMatch
	{
		bool m_Visible;
		bool m_Official;
		bool m_Request;
	};

private:
	struct SCheck
	{
		int m_Index;
		bool m_Ratings;
		bool m_Request;
	};
	struct SClassification
	{
		uint64_t m_SourceRevision = 0;
		uint64_t m_Generation = 0;
		bool m_Populated = false;
		SMatch m_Match{};
	};
	std::vector<SClassification> m_vClassifications;
	SFilter m_ClassificationFilter{};
	uint64_t m_Generation = 0;
	SFilter m_Filter{};
	std::vector<int> m_vIndices;
	std::vector<SCheck> m_vChecks;
	bool m_Ready = false;
	bool m_Checked = false;
	int64_t m_LastCheck = 0;
	uint64_t m_RequestRevision = 0;
	int m_VisiblePlayers = 0;
	int64_t m_VisibleQmClients = 0;
	std::optional<uint64_t> m_QmClientCountsRevision;

	static SFilter RelevantFilter(SFilter Filter)
	{
		if(!Filter.m_FavoriteOnly)
			Filter.m_FavoriteRevision = 0;
		if(!Filter.NeedsDifficulty())
			Filter.m_CatalogRevision = 0;
		return Filter;
	}

public:
	// 引擎只移动排序下标时，复用原服务器的分类；仍按本次完整顺序生成可见索引和补查顺序。
	template<typename TBrowser, typename F>
	bool UpdateServers(SFilter Filter, const TBrowser &Browser, F &&Classify)
	{
		return UpdateServers(Filter, Browser, Classify, [](const auto &) { return true; });
	}

	template<typename TBrowser, typename F, typename TVisible>
	bool UpdateServers(SFilter Filter, const TBrowser &Browser, F &&Classify, TVisible &&Visible)
	{
		Filter = RelevantFilter(Filter);
		if(m_Ready && m_Filter == Filter)
			return false;
		const bool Cache = Filter.NeedsDifficulty() || Filter.m_FavoriteOnly;
		if(Cache && Filter.m_Count > 0)
		{
			SFilter Key = Filter;
			Key.m_SortedRevision = 0;
			Key.m_Count = 0;
			// 好友、人数等三态条件只在重建可见顺序时求值，不改变地图的静态分类。
			Key.m_BoolIncludes = 0;
			Key.m_BoolExcludes = 0;
			if(Key != m_ClassificationFilter)
			{
				m_ClassificationFilter = Key;
				++m_Generation;
			}
			try
			{
				const int Count = Browser.NumServers();
				if(Count > 0 && static_cast<size_t>(Count) <= m_vClassifications.max_size())
					m_vClassifications.resize(Count);
			}
			catch(const std::bad_alloc &)
			{
				// 缓存空间不足的编号仍走完整分类。
			}
		}
		else if(!Cache || Browser.NumServers() == 0)
		{
			// 临时筛到零行仍保留分类，关闭筛选或清空服务器列表时释放大列表占用。
			std::vector<SClassification>().swap(m_vClassifications);
		}

		int Players = 0;
		int64_t QmClients = 0;
		const bool Rebuilt = Update(Filter, [&](int SortedIndex) -> SMatch {
			const auto *pServer = Browser.SortedGet(SortedIndex);
			if(!pServer)
				return {};
			const int Id = pServer->m_ServerIndex;
			SMatch Match;
			if(!Cache || !pServer->m_BrowserRevision || Id < 0 || static_cast<size_t>(Id) >= m_vClassifications.size())
				Match = Classify(*pServer);
			else
			{
				// 地址更换或原位更新会发布新版本。重新排序不为整张表复制地图和社区文本。
				auto &Row = m_vClassifications[Id];
				const bool Populated = Filter.m_EmptyOnly && pServer->m_NumFilteredPlayers != 0;
				if(Row.m_Generation != m_Generation || Row.m_Populated != Populated || Row.m_SourceRevision != pServer->m_BrowserRevision)
				{
					Row.m_Match = Classify(*pServer);
					Row.m_SourceRevision = pServer->m_BrowserRevision;
					Row.m_Populated = Populated;
					Row.m_Generation = m_Generation;
				}
				Match = Row.m_Match;
			}
			if(Match.m_Visible && Filter.Filtered())
			{
				Match.m_Visible = Visible(*pServer);
				if(Match.m_Visible)
					Players += pServer->m_NumFilteredPlayers;
			}
			if(!Filter.Filtered() || Match.m_Visible)
				QmClients += pServer->m_QmClientCount;
			return Match;
		});
		if(Rebuilt)
		{
			m_VisiblePlayers = Players;
			// 已经在访问排序行时一并汇总。无筛选的直通路径留到状态卡可见时才读取。
			if(Filter.Filtered() || Filter.NeedsDifficulty())
			{
				m_VisibleQmClients = QmClients;
				m_QmClientCountsRevision = Browser.QmClientCountsRevision();
			}
		}
		return Rebuilt;
	}

	template<typename F>
	bool Update(SFilter Filter, F &&Classify)
	{
		Filter = RelevantFilter(Filter);
		if(m_Ready && m_Filter == Filter)
			return false;

		m_Ready = false;
		m_QmClientCountsRevision.reset();
		m_vIndices.clear();
		m_vChecks.clear();
		if(Filter.Filtered())
			m_vIndices.reserve(Filter.m_Count);
		if(Filter.Filtered() || Filter.NeedsDifficulty())
		{
			bool HasRatings = false;
			for(int Index = 0; Index < Filter.m_Count; ++Index)
			{
				const SMatch Match = Classify(Index);
				if(Filter.Filtered() && Match.m_Visible)
					m_vIndices.push_back(Index);
				const bool Ratings = !HasRatings && Match.m_Official;
				HasRatings |= Ratings;
				if(Filter.NeedsDifficulty() && (Ratings || Match.m_Request))
					m_vChecks.push_back({Index, Ratings, Match.m_Request});
			}
		}
		m_Filter = Filter;
		m_Checked = false;
		m_Ready = true;
		return true;
	}

	template<typename F>
	void RequestDue(int64_t Now, int64_t Frequency, uint64_t Revision, F &&Request)
	{
		// 补测延迟仍触发原有的提前重试，只重访候选项，不重做分类和选中定位。
		if(m_vChecks.empty() || (m_Checked && m_RequestRevision == Revision && Now - m_LastCheck < Frequency))
			return;
		for(const auto &Check : m_vChecks)
			Request(Check.m_Index, Check.m_Ratings, Check.m_Request);
		m_LastCheck = Now;
		m_RequestRevision = Revision;
		m_Checked = true;
	}

	// 难度文本可能在目录就绪前筛掉全部服务器。只在列表变化或重试到期后扫描原始名单。
	bool ColdScanDue(int64_t Now, int64_t Frequency, uint64_t Revision)
	{
		if(!m_Ready || m_Filter.m_Count || !m_Filter.NeedsDifficulty() ||
			(m_Checked && m_RequestRevision == Revision && Now - m_LastCheck < Frequency))
			return false;
		m_LastCheck = Now;
		m_RequestRevision = Revision;
		m_Checked = true;
		return true;
	}

	template<typename TBrowser>
	int64_t VisibleQmClients(const TBrowser &Browser)
	{
		const uint64_t Revision = Browser.QmClientCountsRevision();
		if(m_QmClientCountsRevision != Revision)
		{
			int64_t Total = 0;
			for(size_t Row = 0; Row < size(); ++Row)
			{
				if(const auto *pServer = Browser.SortedGet((*this)[Row]))
					Total += pServer->m_QmClientCount;
			}
			m_VisibleQmClients = Total;
			m_QmClientCountsRevision = Revision;
		}
		return m_VisibleQmClients;
	}

	int VisiblePlayers(int SortedPlayers) const { return m_Filter.Filtered() ? m_VisiblePlayers : SortedPlayers; }
	size_t size() const { return m_Filter.Filtered() ? m_vIndices.size() : static_cast<size_t>(m_Filter.m_Count); }
	int operator[](size_t Index) const { return m_Filter.Filtered() ? m_vIndices[Index] : static_cast<int>(Index); }
};

// 收藏页沿排序顺序分帧采集地图类别。相同行数的更新不反复打断当前轮，
// 记住开始时的版本，确保扫描中变动过的列表会再完整采集一次。
class CQmBrowserMapCategoryScan
{
	uint64_t m_StartRevision = 0;
	int m_Count = -1;
	int m_Cursor = 0;
	float m_NextScan = 0.0f;
	bool m_Complete = false;

public:
	template<typename F>
	void Advance(int Count, uint64_t Revision, float Now, bool Enabled, F &&Visit)
	{
		if(Count != m_Count)
		{
			m_Count = Count;
			m_Cursor = 0;
			m_NextScan = 0.0f;
			m_Complete = false;
		}
		if(!Enabled || Count <= 0)
			return;
		if(m_Cursor == 0)
		{
			if((m_Complete && Revision == m_StartRevision) || Now < m_NextScan)
				return;
			m_StartRevision = Revision;
		}
		constexpr int ServersPerFrame = 64;
		const int End = m_Cursor + std::min(Count - m_Cursor, ServersPerFrame);
		for(; m_Cursor < End; ++m_Cursor)
			Visit(m_Cursor);
		if(m_Cursor == Count)
		{
			m_Cursor = 0;
			m_NextScan = Now + 2.0f;
			m_Complete = true;
		}
	}
};

// 每次重新筛选、排序或发布服务器信息时随可见列表一起失效。
// 只保存地址、首个行号和后续行的匹配状态，未命中也可复用，不借用条目地址。
template<size_t AddressSize>
class CQmBrowserSelection
{
	char m_aAddress[AddressSize];
	int m_VisibleIndex = -1;
	bool m_Ready = false;
	enum class EMatch : unsigned char
	{
		UNKNOWN,
		DIFFERENT_ADDRESS,
		SAME_ADDRESS,
	};
	std::vector<EMatch> m_vLaterMatches;

public:
	void Invalidate() { m_Ready = false; }

	template<typename TRows, typename F>
	int Find(const char (&aAddress)[AddressSize], const TRows &vVisibleServerIndices, F &&AddressOf)
	{
		if(m_Ready && str_comp(m_aAddress, aAddress) == 0)
			return m_VisibleIndex;

		int Selected = -1;
		for(size_t Index = 0; Index < vVisibleServerIndices.size(); ++Index)
		{
			const char *pAddress = AddressOf(vVisibleServerIndices[Index]);
			if(pAddress != nullptr && str_comp(pAddress, aAddress) == 0)
			{
				Selected = (int)Index;
				break;
			}
		}
		std::memcpy(m_aAddress, aAddress, std::strlen(aAddress) + 1);
		m_VisibleIndex = Selected;
		m_vLaterMatches.clear();
		m_Ready = true;
		return Selected;
	}

	// 定位和键盘滚动始终使用首个命中。相同地址还能在后面的行出现，列表框仍按原顺序接收选中状态。
	bool IsSelected(int VisibleIndex, const char *pAddress)
	{
		if(!m_Ready || m_VisibleIndex < 0 || VisibleIndex < m_VisibleIndex)
			return false;
		if(VisibleIndex == m_VisibleIndex)
			return true;

		const size_t Offset = static_cast<size_t>(VisibleIndex - m_VisibleIndex - 1);
		if(Offset >= m_vLaterMatches.size())
		{
			try
			{
				m_vLaterMatches.resize(Offset + 1, EMatch::UNKNOWN);
			}
			catch(const std::bad_alloc &)
			{
				return str_comp(m_aAddress, pAddress) == 0;
			}
		}
		EMatch &Match = m_vLaterMatches[Offset];
		if(Match == EMatch::UNKNOWN)
			Match = str_comp(m_aAddress, pAddress) == 0 ? EMatch::SAME_ADDRESS : EMatch::DIFFERENT_ADDRESS;
		return Match == EMatch::SAME_ADDRESS;
	}
};

// 列表框返回可见行下标，详情和好友高亮使用浏览器排序列表中的下标。
template<typename TRows = std::vector<int>>
inline int QmBrowserSelectedSortedIndex(const TRows &vVisibleServerIndices, int VisibleIndex)
{
	if(VisibleIndex < 0 || static_cast<size_t>(VisibleIndex) >= vVisibleServerIndices.size())
		return -1;
	return vVisibleServerIndices[VisibleIndex];
}

#endif
