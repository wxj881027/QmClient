#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_SELECTION_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BROWSER_SELECTION_H

#include <base/str.h>

#include <cstddef>
#include <cstring>
#include <vector>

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
