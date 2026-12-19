#include <game/client/components/qmclient/assets_library_sort.h>

#include <gtest/gtest.h>

namespace
{
	SAssetsLibrarySortItem Item(const char *pDisplayName, const char *pFileName, const char *pAuthor)
	{
		return {pDisplayName, pFileName, pAuthor};
	}
}

TEST(QmAssetsLibrarySort, NameSortIsCaseInsensitiveAndRespectsDirection)
{
	const SAssetsLibrarySortItem Alpha = Item("alpha", "alpha", "Bob");
	const SAssetsLibrarySortItem Beta = Item("Beta", "Beta", "alice");
	const SAssetsLibrarySortState Ascending{EAssetsLibrarySortField::NAME, true};
	const SAssetsLibrarySortState Descending{EAssetsLibrarySortField::NAME, false};

	EXPECT_TRUE(AssetsLibrarySortBefore(Alpha, Beta, Ascending));
	EXPECT_FALSE(AssetsLibrarySortBefore(Beta, Alpha, Ascending));
	EXPECT_TRUE(AssetsLibrarySortBefore(Beta, Alpha, Descending));
	EXPECT_FALSE(AssetsLibrarySortBefore(Alpha, Beta, Descending));
}

TEST(QmAssetsLibrarySort, DisplayNameDrivesOrderWithFileNameTieBreak)
{
	const SAssetsLibrarySortItem First = Item("Display", "z_file", "author");
	const SAssetsLibrarySortItem Second = Item("display", "a_file", "author");
	const SAssetsLibrarySortState Ascending{EAssetsLibrarySortField::NAME, true};
	const SAssetsLibrarySortState Descending{EAssetsLibrarySortField::NAME, false};

	// 显示名忽略大小写相同后，按真实文件名稳定兜底。
	EXPECT_FALSE(AssetsLibrarySortBefore(First, Second, Ascending));
	EXPECT_TRUE(AssetsLibrarySortBefore(Second, First, Ascending));
	EXPECT_FALSE(AssetsLibrarySortBefore(Second, First, Descending));
}

TEST(QmAssetsLibrarySort, AuthorSortGroupsByAuthorAndFallsBackToName)
{
	const SAssetsLibrarySortItem AlphaByBob = Item("alpha", "alpha", "Bob");
	const SAssetsLibrarySortItem ZetaByBob = Item("zeta", "zeta", "Bob");
	const SAssetsLibrarySortItem BetaByAlice = Item("beta", "beta", "alice");
	const SAssetsLibrarySortItem EmptyAuthor = Item("empty", "empty", "");
	const SAssetsLibrarySortState Ascending{EAssetsLibrarySortField::AUTHOR, true};
	const SAssetsLibrarySortState Descending{EAssetsLibrarySortField::AUTHOR, false};

	EXPECT_TRUE(AssetsLibrarySortBefore(AlphaByBob, ZetaByBob, Ascending));
	EXPECT_TRUE(AssetsLibrarySortBefore(BetaByAlice, AlphaByBob, Ascending));
	EXPECT_TRUE(AssetsLibrarySortBefore(AlphaByBob, ZetaByBob, Descending));
	EXPECT_TRUE(AssetsLibrarySortBefore(AlphaByBob, BetaByAlice, Descending));
	EXPECT_TRUE(AssetsLibrarySortBefore(ZetaByBob, EmptyAuthor, Descending));
}

TEST(QmAssetsLibrarySort, PinnedItemsStayAheadInFixedOrderForEverySort)
{
	const SAssetsLibrarySortItem DefaultAsset{"default", "default", "", 0};
	const SAssetsLibrarySortItem BlankAsset{"blank", "blank", "", 1};
	const SAssetsLibrarySortItem Alpha{"alpha", "alpha", "Alice"};
	const SAssetsLibrarySortState NameAsc{EAssetsLibrarySortField::NAME, true};
	const SAssetsLibrarySortState NameDesc{EAssetsLibrarySortField::NAME, false};
	const SAssetsLibrarySortState AuthorAsc{EAssetsLibrarySortField::AUTHOR, true};
	const SAssetsLibrarySortState AuthorDesc{EAssetsLibrarySortField::AUTHOR, false};

	// default 固定第一、空白第二；方向只影响其余资源。
	for(const SAssetsLibrarySortState &Sort : {NameAsc, NameDesc, AuthorAsc, AuthorDesc})
	{
		EXPECT_TRUE(AssetsLibrarySortBefore(DefaultAsset, BlankAsset, Sort));
		EXPECT_FALSE(AssetsLibrarySortBefore(BlankAsset, DefaultAsset, Sort));
		EXPECT_TRUE(AssetsLibrarySortBefore(DefaultAsset, Alpha, Sort));
		EXPECT_TRUE(AssetsLibrarySortBefore(BlankAsset, Alpha, Sort));
		EXPECT_FALSE(AssetsLibrarySortBefore(Alpha, DefaultAsset, Sort));
		EXPECT_FALSE(AssetsLibrarySortBefore(Alpha, BlankAsset, Sort));
	}
}

TEST(QmAssetsLibrarySort, EntityBgWorkshopFolderStaysAheadForEverySort)
{
	const SAssetsLibrarySortItem Parent{"..", "/", "", 0};
	const SAssetsLibrarySortItem Workshop{"entity_bg (Workshop)", "//entity_bg", "", 1};
	const SAssetsLibrarySortItem DefaultAsset{"default", "default", "", 2};
	const SAssetsLibrarySortItem Alpha{"alpha", "alpha", "Alice"};
	const SAssetsLibrarySortState NameAsc{EAssetsLibrarySortField::NAME, true};
	const SAssetsLibrarySortState NameDesc{EAssetsLibrarySortField::NAME, false};
	const SAssetsLibrarySortState AuthorAsc{EAssetsLibrarySortField::AUTHOR, true};
	const SAssetsLibrarySortState AuthorDesc{EAssetsLibrarySortField::AUTHOR, false};

	// 置顶序号按数值决定先后，不随名称/作者排序与升降序移动；未置顶条目仍在末尾。
	for(const SAssetsLibrarySortState &Sort : {NameAsc, NameDesc, AuthorAsc, AuthorDesc})
	{
		EXPECT_TRUE(AssetsLibrarySortBefore(Parent, Workshop, Sort));
		EXPECT_TRUE(AssetsLibrarySortBefore(Workshop, DefaultAsset, Sort));
		EXPECT_TRUE(AssetsLibrarySortBefore(DefaultAsset, Alpha, Sort));
		EXPECT_FALSE(AssetsLibrarySortBefore(Workshop, Parent, Sort));
		EXPECT_FALSE(AssetsLibrarySortBefore(Alpha, Workshop, Sort));
	}
}
