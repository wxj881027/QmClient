#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_SELECTION_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_SELECTION_H

#include <base/str.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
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

	typename TRows::value_type &operator[](size_t Index) { return *m_vOrder[Index]; }
};

// 每次重新筛选、排序或发布服务器信息时随可见列表一起失效。
// 只保存地址和行号，未匹配也可复用，不持有可能被替换的服务器对象。
template<size_t AddressSize>
class CQmBrowserSelection
{
	char m_aAddress[AddressSize];
	int m_VisibleIndex = -1;
	bool m_Ready = false;

public:
	void Invalidate() { m_Ready = false; }

	template<typename F>
	int Find(const char (&aAddress)[AddressSize], const std::vector<int> &vVisibleServerIndices, F &&AddressOf)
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
		m_Ready = true;
		return Selected;
	}
};

// 列表框返回可见行下标，详情和好友高亮使用浏览器排序列表中的下标。
inline int QmBrowserSelectedSortedIndex(const std::vector<int> &vVisibleServerIndices, int VisibleIndex)
{
	if(VisibleIndex < 0 || static_cast<size_t>(VisibleIndex) >= vVisibleServerIndices.size())
		return -1;
	return vVisibleServerIndices[VisibleIndex];
}

#endif
