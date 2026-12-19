#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_ASSETS_LIBRARY_SORT_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_ASSETS_LIBRARY_SORT_H

#include <base/str.h>

#include <cstring>

enum class EAssetsLibrarySortField
{
	NAME = 0,
	AUTHOR = 1,
};

struct SAssetsLibrarySortState
{
	EAssetsLibrarySortField m_Field = EAssetsLibrarySortField::NAME;
	bool m_Ascending = true;
};

struct SAssetsLibrarySortItem
{
	const char *m_pDisplayName = nullptr;
	const char *m_pName = nullptr;
	const char *m_pAuthor = nullptr;
	// 固定置顶序号（-1 不置顶）：内置 default / blank 等条目不参与当前排序与方向。
	int m_PinOrder = -1;
};

// 资源页排序比较：作者为空按 "--" 处理，主字段相等时始终用名称升序兜底，
// 保证同字段条目顺序稳定；方向只作用于主字段，不把并列条目也倒过来。
inline bool AssetsLibrarySortBefore(const SAssetsLibrarySortItem &Left, const SAssetsLibrarySortItem &Right, const SAssetsLibrarySortState &Sort)
{
	const int LeftPin = Left.m_PinOrder >= 0 ? Left.m_PinOrder : 0x7FFFFFFF;
	const int RightPin = Right.m_PinOrder >= 0 ? Right.m_PinOrder : 0x7FFFFFFF;
	if(LeftPin != RightPin)
		return LeftPin < RightPin;
	if(Left.m_PinOrder >= 0)
		return false;
	const auto DisplayName = [](const SAssetsLibrarySortItem &Item) {
		return Item.m_pDisplayName != nullptr && Item.m_pDisplayName[0] != '\0' ? Item.m_pDisplayName : (Item.m_pName != nullptr ? Item.m_pName : "");
	};
	const auto FileName = [](const SAssetsLibrarySortItem &Item) {
		return Item.m_pName != nullptr ? Item.m_pName : "";
	};
	const auto Author = [](const SAssetsLibrarySortItem &Item) {
		return Item.m_pAuthor != nullptr && Item.m_pAuthor[0] != '\0' ? Item.m_pAuthor : "--";
	};
	const auto CompareName = [&](const SAssetsLibrarySortItem &A, const SAssetsLibrarySortItem &B) {
		const int DisplayCmp = str_utf8_comp_nocase(DisplayName(A), DisplayName(B));
		if(DisplayCmp != 0)
			return DisplayCmp;
		return str_comp(FileName(A), FileName(B));
	};
	int Primary = 0;
	if(Sort.m_Field == EAssetsLibrarySortField::AUTHOR)
	{
		Primary = str_utf8_comp_nocase(Author(Left), Author(Right));
		if(Primary == 0)
			return CompareName(Left, Right) < 0;
	}
	else
	{
		Primary = CompareName(Left, Right);
	}
	return Sort.m_Ascending ? Primary < 0 : Primary > 0;
}

#endif
