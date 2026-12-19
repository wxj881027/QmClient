#include <base/system.h>

#include <game/client/components/assets_resource_registry.h>
#include <game/client/components/background.h>
#include <game/client/components/menus.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <unordered_map>

namespace
{
	bool ContainsWorkshopName(const SAssetResourceCategory *pCategory, const char *pWorkshopName)
	{
		if(pCategory == nullptr || pWorkshopName == nullptr)
			return false;

		if(pCategory->m_pWorkshopCategory != nullptr && std::string_view(pCategory->m_pWorkshopCategory) == pWorkshopName)
			return true;
		if(pCategory->m_pWorkshopCategoryAlt != nullptr && std::string_view(pCategory->m_pWorkshopCategoryAlt) == pWorkshopName)
			return true;

		return std::any_of(pCategory->m_vWorkshopCategoryAliases.begin(), pCategory->m_vWorkshopCategoryAliases.end(), [pWorkshopName](const char *pAlias) {
			return pAlias != nullptr && std::string_view(pAlias) == pWorkshopName;
		});
	}
}

TEST(AssetsResourceRegistry, IncludesAllApprovedCategories)
{
	EXPECT_NE(FindAssetResourceCategory("gui_cursor"), nullptr);
	EXPECT_NE(FindAssetResourceCategory("arrow"), nullptr);
	EXPECT_NE(FindAssetResourceCategory("strong_weak"), nullptr);
	EXPECT_NE(FindAssetResourceCategory("entity_bg"), nullptr);
	EXPECT_NE(FindAssetResourceCategory("extras"), nullptr);
}

TEST(AssetsResourceRegistry, LegacyImportUsesBareNameWhenAvailable)
{
	EXPECT_EQ(NextLegacyAssetName({}), "legacy");
	const std::vector<std::string> Names{"other", "legacy_2"};
	EXPECT_EQ(NextLegacyAssetName(Names), "legacy");
}

TEST(AssetsResourceRegistry, LegacyImportFindsFirstGapWithoutReorderingOrRemovingDuplicateNames)
{
	const std::vector<std::string> Names{"legacy_4", "legacy_2", "legacy", "legacy_2"};
	const auto Before = Names;
	EXPECT_EQ(NextLegacyAssetName(Names), "legacy_3");
	EXPECT_EQ(Names, Before);
}

TEST(AssetsResourceRegistry, NoncanonicalSuffixesDoNotOccupyCanonicalLegacyCandidate)
{
	const std::vector<std::string> Names{"legacy", "legacy_02", "legacy_1", "legacy_-2", "legacy_2extra", "LEGACY_2"};
	EXPECT_EQ(NextLegacyAssetName(Names), "legacy_2");
}

TEST(AssetsResourceRegistry, MigrationUsesLocalSuffixThenFirstAvailableNumber)
{
	const auto *pCategory = FindAssetResourceCategory("arrow");
	ASSERT_NE(pCategory, nullptr);
	EXPECT_EQ(NextReservedNamedSingleFileMigrationName(*pCategory, "arrow", {}), "arrow_local");
	const std::vector<std::string> Names{"arrow_local_4", "arrow_local", "arrow_local_2"};
	EXPECT_EQ(NextReservedNamedSingleFileMigrationName(*pCategory, "arrow", Names), "arrow_local_3");
}

TEST(AssetsResourceRegistry, MigrationExcludesCategoryReservedBareAndNumberedNames)
{
	const auto *pArrow = FindAssetResourceCategory("arrow");
	ASSERT_NE(pArrow, nullptr);
	SAssetResourceCategory Category = *pArrow;
	Category.m_pId = "arrow_local";
	EXPECT_EQ(NextReservedNamedSingleFileMigrationName(Category, "arrow", {}), "arrow_local_2");
	Category.m_pId = "arrow_local_2";
	const std::vector<std::string> Names{"arrow_local"};
	EXPECT_EQ(NextReservedNamedSingleFileMigrationName(Category, "arrow", Names), "arrow_local_3");
}

TEST(AssetsResourceRegistry, MigrationKeepsExactCaseAndCanonicalNumberSpelling)
{
	const auto *pCategory = FindAssetResourceCategory("arrow");
	ASSERT_NE(pCategory, nullptr);
	const std::vector<std::string> Names{"arrow_local", "arrow_local_02", "ARROW_LOCAL_2"};
	EXPECT_EQ(NextReservedNamedSingleFileMigrationName(*pCategory, "arrow", Names), "arrow_local_2");
}

TEST(AssetsResourceRegistry, ContiguousOccupiedNamesContinueBeyondSmallSuffixes)
{
	const auto *pCategory = FindAssetResourceCategory("arrow");
	ASSERT_NE(pCategory, nullptr);
	std::vector<std::string> Legacy{"legacy"}, Migration{"arrow_local"};
	for(int Suffix = 2; Suffix <= 256; ++Suffix)
	{
		Legacy.push_back("legacy_" + std::to_string(Suffix));
		Migration.push_back("arrow_local_" + std::to_string(Suffix));
	}
	EXPECT_EQ(NextLegacyAssetName(Legacy), "legacy_257");
	EXPECT_EQ(NextReservedNamedSingleFileMigrationName(*pCategory, "arrow", Migration), "arrow_local_257");
}

TEST(AssetsResourceRegistry, LocalOnlyCategoriesExposeBadgeFlag)
{
	const SAssetResourceCategory *pGuiCursor = FindAssetResourceCategory("gui_cursor");
	const SAssetResourceCategory *pEntityBg = FindAssetResourceCategory("entity_bg");
	const SAssetResourceCategory *pHud = FindAssetResourceCategory("hud");

	ASSERT_NE(pGuiCursor, nullptr);
	ASSERT_NE(pEntityBg, nullptr);
	ASSERT_NE(pHud, nullptr);

	EXPECT_FALSE(pGuiCursor->m_LocalOnlyBadge);
	EXPECT_FALSE(pEntityBg->m_LocalOnlyBadge);
	EXPECT_FALSE(pHud->m_LocalOnlyBadge);
}

TEST(AssetsResourceRegistry, KeepsLegacyWorkshopCategoryNames)
{
	const SAssetResourceCategory *pHud = FindAssetResourceCategory("hud");
	const SAssetResourceCategory *pEntities = FindAssetResourceCategory("entities");
	const SAssetResourceCategory *pGame = FindAssetResourceCategory("game");
	const SAssetResourceCategory *pEmoticons = FindAssetResourceCategory("emoticons");
	const SAssetResourceCategory *pParticles = FindAssetResourceCategory("particles");

	ASSERT_NE(pHud, nullptr);
	ASSERT_NE(pEntities, nullptr);
	ASSERT_NE(pGame, nullptr);
	ASSERT_NE(pEmoticons, nullptr);
	ASSERT_NE(pParticles, nullptr);

	EXPECT_TRUE(ContainsWorkshopName(pHud, "HUD"));
	EXPECT_TRUE(ContainsWorkshopName(pHud, "界面（HUD）"));

	EXPECT_TRUE(ContainsWorkshopName(pEntities, "实体层"));
	EXPECT_TRUE(ContainsWorkshopName(pEntities, "实体（Entities）"));
	EXPECT_TRUE(ContainsWorkshopName(pEntities, "实体（ENTITIES）"));

	EXPECT_TRUE(ContainsWorkshopName(pGame, "游戏"));
	EXPECT_TRUE(ContainsWorkshopName(pGame, "游戏（Game）"));
	EXPECT_TRUE(ContainsWorkshopName(pGame, "游戏（GAME）"));

	EXPECT_TRUE(ContainsWorkshopName(pEmoticons, "表情"));
	EXPECT_TRUE(ContainsWorkshopName(pEmoticons, "表情（Emoticons）"));
	EXPECT_TRUE(ContainsWorkshopName(pEmoticons, "表情（EMOTICONS）"));

	EXPECT_TRUE(ContainsWorkshopName(pParticles, "粒子"));
	EXPECT_TRUE(ContainsWorkshopName(pParticles, "粒子（Particles）"));
	EXPECT_TRUE(ContainsWorkshopName(pParticles, "粒子（PARTICLES）"));
}

TEST(AssetsResourceRegistry, EntityBgWorkshopInstallFolderUsesAssetsDirectory)
{
	const SAssetResourceCategory *pEntityBg = FindAssetResourceCategory("entity_bg");
	ASSERT_NE(pEntityBg, nullptr);
	EXPECT_STREQ(pEntityBg->m_pInstallFolder, "assets/entity_bg");
}

TEST(AssetsResourceRegistry, BlankAssetIsVirtualProtectedEntryOrderedAfterDefault)
{
	EXPECT_TRUE(IsBlankAssetName("blank"));
	EXPECT_FALSE(IsBlankAssetName("default"));
	EXPECT_TRUE(IsProtectedAssetName("blank"));
	EXPECT_TRUE(IsProtectedAssetName("default"));
	EXPECT_FALSE(IsProtectedAssetName("my_pack"));

	std::vector<std::string> vNames = {"my_pack", "default"};
	EnsureBlankAssetVisible(vNames);
	ASSERT_EQ(vNames.size(), 3u);
	EXPECT_EQ(vNames[0], "default");
	EXPECT_EQ(vNames[1], "blank");
	EXPECT_EQ(vNames[2], "my_pack");

	// 幂等：已有 blank 时不重复插入。
	EnsureBlankAssetVisible(vNames);
	EXPECT_EQ(vNames.size(), 3u);
}

TEST(AssetsResourceRegistry, BlankAssetIsOfferedForImageCategoriesOnly)
{
	const SAssetResourceCategory *pHud = FindAssetResourceCategory("hud");
	const SAssetResourceCategory *pArrow = FindAssetResourceCategory("arrow");
	const SAssetResourceCategory *pEntities = FindAssetResourceCategory("entities");
	const SAssetResourceCategory *pEntityBg = FindAssetResourceCategory("entity_bg");
	ASSERT_NE(pHud, nullptr);
	ASSERT_NE(pArrow, nullptr);
	ASSERT_NE(pEntities, nullptr);
	ASSERT_NE(pEntityBg, nullptr);

	EXPECT_TRUE(AssetResourceSupportsBlank(*pHud));
	EXPECT_TRUE(AssetResourceSupportsBlank(*pArrow));
	EXPECT_TRUE(AssetResourceSupportsBlank(*pEntities));
	EXPECT_FALSE(AssetResourceSupportsBlank(*pEntityBg));
}

TEST(AssetsResourceRegistry, NamedSingleFileAssetCandidatesPreferCategoryAssetThenLegacyThenBuiltin)
{
	const auto aCandidates = BuildNamedSingleFileAssetCandidates("gui_cursor", "legacy");

	EXPECT_EQ(aCandidates[0], "assets/gui_cursor/legacy.png");
	EXPECT_EQ(aCandidates[1], "assets/gui_cursor/legacy/gui_cursor.png");
	EXPECT_EQ(aCandidates[2], "gui_cursor.png");
	EXPECT_TRUE(aCandidates[3].empty());
}

TEST(AssetsResourceRegistry, NamedSingleFileAssetCandidatesUseBuiltinNamesForDefault)
{
	const auto aGuiCursorCandidates = BuildNamedSingleFileAssetCandidates("gui_cursor", "default");
	const auto aArrowCandidates = BuildNamedSingleFileAssetCandidates("arrow", "default");
	const auto aStrongWeakCandidates = BuildNamedSingleFileAssetCandidates("strong_weak", "default");

	EXPECT_EQ(aGuiCursorCandidates[0], "gui_cursor.png");
	EXPECT_TRUE(aGuiCursorCandidates[1].empty());
	EXPECT_TRUE(aGuiCursorCandidates[2].empty());

	EXPECT_EQ(aArrowCandidates[0], "arrow.png");
	EXPECT_TRUE(aArrowCandidates[1].empty());
	EXPECT_TRUE(aArrowCandidates[2].empty());

	EXPECT_EQ(aStrongWeakCandidates[0], "strong_weak.png");
	EXPECT_TRUE(aStrongWeakCandidates[1].empty());
	EXPECT_TRUE(aStrongWeakCandidates[2].empty());
}

TEST(AssetsResourceRegistry, NamedSingleFileAssetReservedNamesCoverBuiltinAndDefaultAliases)
{
	const SAssetResourceCategory *pArrow = FindAssetResourceCategory("arrow");
	const SAssetResourceCategory *pStrongWeak = FindAssetResourceCategory("strong_weak");
	ASSERT_NE(pArrow, nullptr);
	ASSERT_NE(pStrongWeak, nullptr);

	EXPECT_TRUE(IsReservedNamedSingleFileAssetName(*pArrow, "default"));
	EXPECT_TRUE(IsReservedNamedSingleFileAssetName(*pArrow, "arrow"));
	EXPECT_TRUE(IsReservedNamedSingleFileAssetName(*pStrongWeak, "strong_weak"));
	EXPECT_FALSE(IsReservedNamedSingleFileAssetName(*pArrow, "arrow_pack"));
	EXPECT_FALSE(IsReservedNamedSingleFileAssetName(*pStrongWeak, "strong_weak_pack"));
}

TEST(AssetsResourceRegistry, EnsureDefaultAssetVisibleInjectsAndSortsDefaultFirst)
{
	std::vector<std::string> vAssetNames = {"entity_bg/demo", "entity_bg/alpha"};

	EnsureDefaultAssetVisible(vAssetNames);

	ASSERT_EQ(vAssetNames.size(), 3u);
	EXPECT_EQ(vAssetNames[0], "default");
	EXPECT_EQ(vAssetNames[1], "entity_bg/alpha");
	EXPECT_EQ(vAssetNames[2], "entity_bg/demo");
}

TEST(AssetsResourceRegistry, EnsureDefaultAssetVisibleDoesNotDuplicateDefault)
{
	std::vector<std::string> vAssetNames = {"entity_bg/demo", "default", "entity_bg/alpha"};

	EnsureDefaultAssetVisible(vAssetNames);

	ASSERT_EQ(vAssetNames.size(), 3u);
	EXPECT_EQ(vAssetNames[0], "default");
	EXPECT_EQ(vAssetNames[1], "entity_bg/alpha");
	EXPECT_EQ(vAssetNames[2], "entity_bg/demo");
}

TEST(AssetsResourceRegistry, EntityBgHierarchyViewBuildsFolderEntriesAndShortFileNames)
{
	const std::vector<std::string> vAssetNames = {
		"default",
		"entity_bg/castle/day",
		"entity_bg/castle/night",
		"entity_bg/forest",
		"local_folder/demo",
		"outside",
	};
	const std::unordered_map<std::string, EEntityBgHierarchyEntrySource> vSources = {
		{"default", EEntityBgHierarchyEntrySource::LOCAL},
		{"entity_bg/castle/day", EEntityBgHierarchyEntrySource::WORKSHOP},
		{"entity_bg/castle/night", EEntityBgHierarchyEntrySource::WORKSHOP},
		{"entity_bg/forest", EEntityBgHierarchyEntrySource::WORKSHOP},
		{"local_folder/demo", EEntityBgHierarchyEntrySource::LOCAL},
		{"outside", EEntityBgHierarchyEntrySource::LOCAL},
	};

	const auto vRootEntries = BuildEntityBgHierarchyEntries(vAssetNames, "", true, &vSources);
	EXPECT_TRUE(vRootEntries.size() == 4u);
	EXPECT_TRUE(std::string_view(vRootEntries[0].m_aName) == "//entity_bg");
	EXPECT_TRUE(vRootEntries[0].m_IsDirectory);
	EXPECT_TRUE(std::string_view(vRootEntries[0].m_aDisplayName) == "entity_bg (Workshop)");
	EXPECT_TRUE(std::string_view(vRootEntries[1].m_aName) == "/local_folder");
	EXPECT_TRUE(vRootEntries[1].m_IsDirectory);
	EXPECT_TRUE(std::string_view(vRootEntries[1].m_aDisplayName) == "local_folder");
	EXPECT_TRUE(std::string_view(vRootEntries[2].m_aName) == "default");
	EXPECT_FALSE(vRootEntries[2].m_IsDirectory);
	EXPECT_TRUE(std::string_view(vRootEntries[2].m_aDisplayName) == "default");
	EXPECT_TRUE(std::string_view(vRootEntries[3].m_aName) == "outside");
	EXPECT_FALSE(vRootEntries[3].m_IsDirectory);
	EXPECT_TRUE(std::string_view(vRootEntries[3].m_aDisplayName) == "outside");

	const auto vWorkshopEntries = BuildEntityBgHierarchyEntries(vAssetNames, "entity_bg", true, &vSources);
	EXPECT_TRUE(vWorkshopEntries.size() == 3u);
	EXPECT_TRUE(std::string_view(vWorkshopEntries[0].m_aName) == "/");
	EXPECT_TRUE(vWorkshopEntries[0].m_IsDirectory);
	EXPECT_TRUE(std::string_view(vWorkshopEntries[1].m_aName) == "//entity_bg/castle");
	EXPECT_TRUE(vWorkshopEntries[1].m_IsDirectory);
	EXPECT_TRUE(std::string_view(vWorkshopEntries[1].m_aDisplayName) == "castle");
	EXPECT_TRUE(std::string_view(vWorkshopEntries[2].m_aName) == "entity_bg/forest");
	EXPECT_FALSE(vWorkshopEntries[2].m_IsDirectory);
	EXPECT_TRUE(std::string_view(vWorkshopEntries[2].m_aDisplayName) == "forest");

	const auto vNestedEntries = BuildEntityBgHierarchyEntries(vAssetNames, "entity_bg/castle", true, &vSources);
	EXPECT_TRUE(vNestedEntries.size() == 3u);
	EXPECT_TRUE(std::string_view(vNestedEntries[0].m_aName) == "/");
	EXPECT_TRUE(vNestedEntries[0].m_IsDirectory);
	EXPECT_TRUE(std::string_view(vNestedEntries[0].m_aDisplayName) == "..");
	EXPECT_TRUE(std::string_view(vNestedEntries[1].m_aName) == "entity_bg/castle/day");
	EXPECT_FALSE(vNestedEntries[1].m_IsDirectory);
	EXPECT_TRUE(std::string_view(vNestedEntries[1].m_aDisplayName) == "day");
	EXPECT_TRUE(std::string_view(vNestedEntries[2].m_aName) == "entity_bg/castle/night");
	EXPECT_FALSE(vNestedEntries[2].m_IsDirectory);
	EXPECT_TRUE(std::string_view(vNestedEntries[2].m_aDisplayName) == "night");

	const auto vLocalFolderEntries = BuildEntityBgHierarchyEntries(vAssetNames, "local_folder", true, &vSources);
	EXPECT_TRUE(vLocalFolderEntries.size() == 2u);
	EXPECT_TRUE(std::string_view(vLocalFolderEntries[0].m_aName) == "/");
	EXPECT_TRUE(vLocalFolderEntries[0].m_IsDirectory);
	EXPECT_TRUE(std::string_view(vLocalFolderEntries[1].m_aName) == "local_folder/demo");
	EXPECT_FALSE(vLocalFolderEntries[1].m_IsDirectory);
	EXPECT_TRUE(std::string_view(vLocalFolderEntries[1].m_aDisplayName) == "demo");
}

TEST(AssetsResourceRegistry, EntityBgLocalAssetPinOrderKeepsStoreFolderAndNavigationFirst)
{
	EXPECT_EQ(EntityBgLocalAssetPinOrder(true, "/"), 0);
	EXPECT_EQ(EntityBgLocalAssetPinOrder(true, "//entity_bg"), 1);
	// 本地存在同名目录时也不能误判为商店目录。
	EXPECT_EQ(EntityBgLocalAssetPinOrder(true, "/entity_bg"), -1);
	EXPECT_EQ(EntityBgLocalAssetPinOrder(false, "default"), 2);
	EXPECT_EQ(EntityBgLocalAssetPinOrder(false, "entity_bg"), -1);
	EXPECT_EQ(EntityBgLocalAssetPinOrder(false, "dm9"), -1);
	EXPECT_EQ(EntityBgLocalAssetPinOrder(false, nullptr), -1);
}

TEST(AssetsResourceRegistry, EntityBgHierarchyViewUsesRootPriorityAndEntrySources)
{
	const std::vector<std::string> vAssetNames = {
		"zeta",
		"default",
		"entity_bg/workshop_item",
		"local_folder/folder_item",
		"beta",
	};
	const std::unordered_map<std::string, EEntityBgHierarchyEntrySource> vSources = {
		{"zeta", EEntityBgHierarchyEntrySource::LOCAL},
		{"default", EEntityBgHierarchyEntrySource::LOCAL},
		{"entity_bg/workshop_item", EEntityBgHierarchyEntrySource::WORKSHOP},
		{"local_folder/folder_item", EEntityBgHierarchyEntrySource::LOCAL},
		{"beta", EEntityBgHierarchyEntrySource::LOCAL},
	};

	const auto vRootEntries = BuildEntityBgHierarchyEntries(vAssetNames, "", true, &vSources);

	ASSERT_EQ(vRootEntries.size(), 5u);
	EXPECT_STREQ(vRootEntries[0].m_aName, "//entity_bg");
	EXPECT_EQ(vRootEntries[0].m_Source, EEntityBgHierarchyEntrySource::WORKSHOP);
	EXPECT_TRUE(vRootEntries[0].m_IsDirectory);

	EXPECT_STREQ(vRootEntries[1].m_aName, "/local_folder");
	EXPECT_EQ(vRootEntries[1].m_Source, EEntityBgHierarchyEntrySource::LOCAL);
	EXPECT_TRUE(vRootEntries[1].m_IsDirectory);

	EXPECT_STREQ(vRootEntries[2].m_aName, "default");
	EXPECT_EQ(vRootEntries[2].m_Source, EEntityBgHierarchyEntrySource::LOCAL);
	EXPECT_FALSE(vRootEntries[2].m_IsDirectory);

	EXPECT_STREQ(vRootEntries[3].m_aName, "beta");
	EXPECT_EQ(vRootEntries[3].m_Source, EEntityBgHierarchyEntrySource::LOCAL);
	EXPECT_FALSE(vRootEntries[3].m_IsDirectory);

	EXPECT_STREQ(vRootEntries[4].m_aName, "zeta");
	EXPECT_EQ(vRootEntries[4].m_Source, EEntityBgHierarchyEntrySource::LOCAL);
	EXPECT_FALSE(vRootEntries[4].m_IsDirectory);
}

TEST(AssetsResourceRegistry, EntityBgHierarchyViewCanHideWorkshopFolderAtRoot)
{
	const std::vector<std::string> vAssetNames = {
		"default",
		"entity_bg/workshop_item",
		"local_folder/demo",
	};
	const std::unordered_map<std::string, EEntityBgHierarchyEntrySource> vSources = {
		{"default", EEntityBgHierarchyEntrySource::LOCAL},
		{"entity_bg/workshop_item", EEntityBgHierarchyEntrySource::WORKSHOP},
		{"local_folder/demo", EEntityBgHierarchyEntrySource::LOCAL},
	};

	EXPECT_TRUE(HasEntityBgWorkshopFolder(vAssetNames, &vSources));

	const auto vHiddenWorkshopEntries = BuildEntityBgHierarchyEntries(vAssetNames, "", false, &vSources);

	ASSERT_EQ(vHiddenWorkshopEntries.size(), 2u);
	EXPECT_STREQ(vHiddenWorkshopEntries[0].m_aName, "/local_folder");
	EXPECT_STREQ(vHiddenWorkshopEntries[1].m_aName, "default");
}

TEST(AssetsResourceRegistry, EntityBgHierarchyViewCanForceWorkshopFolderAtRootWithoutInstalledAssets)
{
	const std::vector<std::string> vAssetNames = {
		"default",
		"local_folder/demo",
	};
	const std::unordered_map<std::string, EEntityBgHierarchyEntrySource> vSources = {
		{"default", EEntityBgHierarchyEntrySource::LOCAL},
		{"local_folder/demo", EEntityBgHierarchyEntrySource::LOCAL},
	};

	EXPECT_FALSE(HasEntityBgWorkshopFolder(vAssetNames, &vSources));

	const auto vRootEntries = BuildEntityBgHierarchyEntries(vAssetNames, "", true, &vSources, true);

	ASSERT_EQ(vRootEntries.size(), 3u);
	EXPECT_STREQ(vRootEntries[0].m_aName, "//entity_bg");
	EXPECT_EQ(vRootEntries[0].m_Source, EEntityBgHierarchyEntrySource::WORKSHOP);
	EXPECT_TRUE(vRootEntries[0].m_IsDirectory);
	EXPECT_STREQ(vRootEntries[0].m_aDisplayName, "entity_bg (Workshop)");
	EXPECT_STREQ(vRootEntries[1].m_aName, "/local_folder");
	EXPECT_STREQ(vRootEntries[2].m_aName, "default");
}

TEST(AssetsResourceRegistry, EntityBgHierarchyViewKeepsManagedLocalAssetsVisibleWhenWorkshopIsHidden)
{
	const std::vector<std::string> vAssetNames = {
		"default",
		"entity_bg/local_folder/day",
		"entity_bg/local_item",
		"entity_bg/workshop_item",
	};
	const std::unordered_map<std::string, EEntityBgHierarchyEntrySource> vSources = {
		{"default", EEntityBgHierarchyEntrySource::LOCAL},
		{"entity_bg/local_folder/day", EEntityBgHierarchyEntrySource::LOCAL},
		{"entity_bg/local_item", EEntityBgHierarchyEntrySource::LOCAL},
		{"entity_bg/workshop_item", EEntityBgHierarchyEntrySource::WORKSHOP},
	};

	const auto vRootEntries = BuildEntityBgHierarchyEntries(vAssetNames, "", false, &vSources);
	ASSERT_EQ(vRootEntries.size(), 3u);
	EXPECT_STREQ(vRootEntries[0].m_aName, "/local_folder");
	EXPECT_EQ(vRootEntries[0].m_Source, EEntityBgHierarchyEntrySource::LOCAL);
	EXPECT_TRUE(vRootEntries[0].m_IsDirectory);
	EXPECT_STREQ(vRootEntries[1].m_aName, "default");
	EXPECT_EQ(vRootEntries[1].m_Source, EEntityBgHierarchyEntrySource::LOCAL);
	EXPECT_STREQ(vRootEntries[2].m_aName, "entity_bg/local_item");
	EXPECT_EQ(vRootEntries[2].m_Source, EEntityBgHierarchyEntrySource::LOCAL);
	EXPECT_FALSE(vRootEntries[2].m_IsDirectory);

	const auto vFolderEntries = BuildEntityBgHierarchyEntries(vAssetNames, "local_folder", false, &vSources);
	ASSERT_EQ(vFolderEntries.size(), 2u);
	EXPECT_STREQ(vFolderEntries[0].m_aName, "/");
	EXPECT_STREQ(vFolderEntries[1].m_aName, "entity_bg/local_folder/day");
	EXPECT_EQ(vFolderEntries[1].m_Source, EEntityBgHierarchyEntrySource::LOCAL);
	EXPECT_STREQ(vFolderEntries[1].m_aDisplayName, "day");
}

TEST(AssetsResourceRegistry, EntityBgHierarchyViewKeepsInstalledWorkshopAssetsInsideWorkshopFolder)
{
	const std::vector<std::string> vAssetNames = {
		"default",
		"entity_bg/11",
		"entity_bg/coverage",
	};
	const std::unordered_map<std::string, EEntityBgHierarchyEntrySource> vSources = {
		{"default", EEntityBgHierarchyEntrySource::LOCAL},
		{"entity_bg/11", EEntityBgHierarchyEntrySource::WORKSHOP},
		{"entity_bg/coverage", EEntityBgHierarchyEntrySource::WORKSHOP},
	};

	const auto vRootEntries = BuildEntityBgHierarchyEntries(vAssetNames, "", true, &vSources);
	ASSERT_EQ(vRootEntries.size(), 2u);
	EXPECT_STREQ(vRootEntries[0].m_aName, "//entity_bg");
	EXPECT_EQ(vRootEntries[0].m_Source, EEntityBgHierarchyEntrySource::WORKSHOP);
	EXPECT_TRUE(vRootEntries[0].m_IsDirectory);
	EXPECT_STREQ(vRootEntries[1].m_aName, "default");

	const auto vWorkshopEntries = BuildEntityBgHierarchyEntries(vAssetNames, "entity_bg", true, &vSources);
	ASSERT_EQ(vWorkshopEntries.size(), 3u);
	EXPECT_STREQ(vWorkshopEntries[0].m_aName, "/");
	EXPECT_STREQ(vWorkshopEntries[1].m_aName, "entity_bg/11");
	EXPECT_EQ(vWorkshopEntries[1].m_Source, EEntityBgHierarchyEntrySource::WORKSHOP);
	EXPECT_STREQ(vWorkshopEntries[2].m_aName, "entity_bg/coverage");
	EXPECT_EQ(vWorkshopEntries[2].m_Source, EEntityBgHierarchyEntrySource::WORKSHOP);
}

TEST(AssetsResourceRegistry, EntityBgHierarchyViewKeepsLocalSourceWhenWorkshopSharesSameName)
{
	const std::vector<std::string> vAssetNames = {
		"default",
		"entity_bg/shared",
	};
	const std::unordered_map<std::string, EEntityBgHierarchyEntrySource> vSources = {
		{"default", EEntityBgHierarchyEntrySource::LOCAL},
		{"entity_bg/shared", EEntityBgHierarchyEntrySource::LOCAL},
	};

	const auto vHiddenWorkshopEntries = BuildEntityBgHierarchyEntries(vAssetNames, "", false, &vSources);
	ASSERT_EQ(vHiddenWorkshopEntries.size(), 2u);
	EXPECT_STREQ(vHiddenWorkshopEntries[0].m_aName, "default");
	EXPECT_STREQ(vHiddenWorkshopEntries[1].m_aName, "entity_bg/shared");
	EXPECT_EQ(vHiddenWorkshopEntries[1].m_Source, EEntityBgHierarchyEntrySource::LOCAL);
}

TEST(AssetsResourceRegistry, LocalDirectoryAndMapWithTheSameStemKeepSeparateIdentities)
{
	std::vector<std::string> vNames = {"foo", "foo/bar"};
	for(const bool Reverse : {false, true})
	{
		SCOPED_TRACE(Reverse);
		if(Reverse)
			std::reverse(vNames.begin(), vNames.end());
		const auto vRoot = BuildEntityBgHierarchyEntries(vNames, "");
		ASSERT_EQ(vRoot.size(), 2U);
		EXPECT_STREQ(vRoot[0].m_aName, "/foo");
		EXPECT_STREQ(vRoot[0].m_aDisplayName, "foo");
		EXPECT_TRUE(vRoot[0].m_IsDirectory);
		EXPECT_STREQ(vRoot[1].m_aName, "foo");
		EXPECT_FALSE(vRoot[1].m_IsDirectory);
		const auto vChild = BuildEntityBgHierarchyEntries(vNames, vRoot[0].m_aName);
		ASSERT_EQ(vChild.size(), 2U);
		EXPECT_STREQ(vChild[0].m_aName, "/");
		EXPECT_STREQ(vChild[1].m_aName, "foo/bar");
		EXPECT_STREQ(vChild[1].m_aDisplayName, "bar");
		EXPECT_FALSE(vChild[1].m_IsDirectory);
	}
}

TEST(AssetsResourceRegistry, LocalEntityBgDirectoryDoesNotAliasTheWorkshopRoot)
{
	const std::vector<std::string> vNames = {"entity_bg/entity_bg/local", "entity_bg/workshop"};
	const std::unordered_map<std::string, EEntityBgHierarchyEntrySource> Sources = {
		{vNames[0], EEntityBgHierarchyEntrySource::LOCAL},
		{vNames[1], EEntityBgHierarchyEntrySource::WORKSHOP},
	};
	const auto vRoot = BuildEntityBgHierarchyEntries(vNames, "", true, &Sources);
	ASSERT_EQ(vRoot.size(), 2U);
	EXPECT_TRUE(IsEntityBgWorkshopRootEntry(vRoot[0]));
	EXPECT_STREQ(vRoot[0].m_aName, "//entity_bg");
	EXPECT_STREQ(vRoot[1].m_aName, "/entity_bg");
	EXPECT_EQ(vRoot[1].m_Source, EEntityBgHierarchyEntrySource::LOCAL);
	EXPECT_FALSE(IsEntityBgWorkshopFolderPath(vRoot[1].m_aName));
	const auto vLocal = BuildEntityBgHierarchyEntries(vNames, vRoot[1].m_aName, true, &Sources);
	ASSERT_EQ(vLocal.size(), 2U);
	EXPECT_STREQ(vLocal[1].m_aName, vNames[0].c_str());
	EXPECT_EQ(vLocal[1].m_Source, EEntityBgHierarchyEntrySource::LOCAL);
	const auto vWorkshop = BuildEntityBgHierarchyEntries(vNames, vRoot[0].m_aName, true, &Sources);
	ASSERT_EQ(vWorkshop.size(), 2U);
	EXPECT_STREQ(vWorkshop[1].m_aName, vNames[1].c_str());
	EXPECT_EQ(vWorkshop[1].m_Source, EEntityBgHierarchyEntrySource::WORKSHOP);
}

TEST(AssetsResourceRegistry, HiddenWorkshopKeepsLocalEntityBgSubdirectoriesReachable)
{
	const std::vector<std::string> vNames = {"entity_bg/entity_bg/deep/local", "entity_bg/workshop"};
	const std::unordered_map<std::string, EEntityBgHierarchyEntrySource> Sources = {
		{vNames[0], EEntityBgHierarchyEntrySource::LOCAL},
		{vNames[1], EEntityBgHierarchyEntrySource::WORKSHOP},
	};
	const auto vRoot = BuildEntityBgHierarchyEntries(vNames, "", false, &Sources);
	ASSERT_EQ(vRoot.size(), 1U);
	EXPECT_STREQ(vRoot[0].m_aName, "/entity_bg");
	const auto vChild = BuildEntityBgHierarchyEntries(vNames, vRoot[0].m_aName, false, &Sources);
	ASSERT_EQ(vChild.size(), 2U);
	EXPECT_STREQ(vChild[1].m_aName, "/entity_bg/deep");
	EXPECT_TRUE(vChild[1].m_IsDirectory);
	const auto vLeaf = BuildEntityBgHierarchyEntries(vNames, vChild[1].m_aName, false, &Sources);
	ASSERT_EQ(vLeaf.size(), 2U);
	EXPECT_STREQ(vLeaf[1].m_aName, vNames[0].c_str());
	EXPECT_FALSE(vLeaf[1].m_IsDirectory);
}

TEST(AssetsResourceRegistry, LegacyBareLocalFolderAndNavigationTokenSelectTheSameChildren)
{
	const std::vector<std::string> vNames = {"local_folder/nested/leaf", "local_folder/file"};
	for(const char *pFolder : {"local_folder", "/local_folder"})
	{
		SCOPED_TRACE(pFolder);
		const auto vChildren = BuildEntityBgHierarchyEntries(vNames, pFolder);
		ASSERT_EQ(vChildren.size(), 3U);
		EXPECT_STREQ(vChildren[0].m_aName, "/");
		EXPECT_STREQ(vChildren[1].m_aName, "/local_folder/nested");
		EXPECT_TRUE(vChildren[1].m_IsDirectory);
		EXPECT_STREQ(vChildren[2].m_aName, "local_folder/file");
		EXPECT_FALSE(vChildren[2].m_IsDirectory);
	}
}

TEST(AssetsResourceRegistry, NavigationTokensFitTheBoundedRelativeResourceName)
{
	const std::string Directory(IO_MAX_PATH_LENGTH - 3, 'a');
	const std::string Name = Directory + "/x";
	const auto vRoot = BuildEntityBgHierarchyEntries({Name}, "");
	ASSERT_EQ(vRoot.size(), 1U);
	EXPECT_EQ(std::string(vRoot[0].m_aName), "/" + Directory);
	const auto vChild = BuildEntityBgHierarchyEntries({Name}, vRoot[0].m_aName);
	ASSERT_EQ(vChild.size(), 2U);
	EXPECT_EQ(std::string(vChild[1].m_aName), Name);
	EXPECT_STREQ(vChild[1].m_aDisplayName, "x");
	const std::string WorkshopDirectory(IO_MAX_PATH_LENGTH - 13, 'b');
	const std::string WorkshopName = "entity_bg/" + WorkshopDirectory + "/x";
	const std::unordered_map<std::string, EEntityBgHierarchyEntrySource> Sources = {{WorkshopName, EEntityBgHierarchyEntrySource::WORKSHOP}};
	const auto vWorkshop = BuildEntityBgHierarchyEntries({WorkshopName}, "//entity_bg", true, &Sources);
	ASSERT_EQ(vWorkshop.size(), 2U);
	EXPECT_EQ(std::string(vWorkshop[1].m_aName), "//entity_bg/" + WorkshopDirectory);
	const auto vWorkshopChild = BuildEntityBgHierarchyEntries({WorkshopName}, vWorkshop[1].m_aName, true, &Sources);
	ASSERT_EQ(vWorkshopChild.size(), 2U);
	EXPECT_EQ(std::string(vWorkshopChild[1].m_aName), WorkshopName);
	EXPECT_STREQ(vWorkshopChild[1].m_aDisplayName, "x");
}

TEST(AssetsResourceRegistry, ParentNavigationKeepsLocalTokensSeparateFromWorkshopPaths)
{
	char aParent[IO_MAX_PATH_LENGTH];
	BuildEntityBgParentFolder("/foo/bar", aParent, sizeof(aParent));
	EXPECT_STREQ(aParent, "/foo");
	BuildEntityBgParentFolder("/foo", aParent, sizeof(aParent));
	EXPECT_STREQ(aParent, "");
	BuildEntityBgParentFolder("/entity_bg/deep", aParent, sizeof(aParent));
	EXPECT_STREQ(aParent, "/entity_bg");
	BuildEntityBgParentFolder("/entity_bg", aParent, sizeof(aParent));
	EXPECT_STREQ(aParent, "");
	BuildEntityBgParentFolder("entity_bg/deep", aParent, sizeof(aParent));
	EXPECT_STREQ(aParent, "entity_bg");
	BuildEntityBgParentFolder("entity_bg", aParent, sizeof(aParent));
	EXPECT_STREQ(aParent, "");
	BuildEntityBgParentFolder("//entity_bg/deep", aParent, sizeof(aParent));
	EXPECT_STREQ(aParent, "//entity_bg");
	BuildEntityBgParentFolder("//entity_bg", aParent, sizeof(aParent));
	EXPECT_STREQ(aParent, "");
}

TEST(AssetsResourceRegistry, WorkshopRootDoesNotHideTheRelativeMapNamedEntityBg)
{
	const std::vector<std::string> vNames = {"entity_bg", "entity_bg/installed"};
	const std::unordered_map<std::string, EEntityBgHierarchyEntrySource> Sources = {
		{vNames[0], EEntityBgHierarchyEntrySource::LOCAL},
		{vNames[1], EEntityBgHierarchyEntrySource::WORKSHOP},
	};
	const auto vRoot = BuildEntityBgHierarchyEntries(vNames, "", true, &Sources);
	ASSERT_EQ(vRoot.size(), 2U);
	EXPECT_STREQ(vRoot[0].m_aName, "//entity_bg");
	EXPECT_TRUE(IsEntityBgWorkshopRootEntry(vRoot[0]));
	EXPECT_STREQ(vRoot[1].m_aName, "entity_bg");
	EXPECT_FALSE(vRoot[1].m_IsDirectory);
	for(const char *pFolder : {"//entity_bg", "entity_bg"})
	{
		SCOPED_TRACE(pFolder);
		const auto vChild = BuildEntityBgHierarchyEntries(vNames, pFolder, true, &Sources);
		ASSERT_EQ(vChild.size(), 2U);
		EXPECT_STREQ(vChild[0].m_aName, "/");
		EXPECT_STREQ(vChild[1].m_aName, "entity_bg/installed");
		EXPECT_FALSE(vChild[1].m_IsDirectory);
	}
}

TEST(AssetsResourceRegistry, ParentNavigationDoesNotHideTheRelativeMapNamedDotDot)
{
	const std::vector<std::string> vNames = {"..", "folder/..", "folder/child"};
	const auto vRoot = BuildEntityBgHierarchyEntries(vNames, "");
	ASSERT_EQ(vRoot.size(), 2U);
	EXPECT_STREQ(vRoot[0].m_aName, "/folder");
	EXPECT_STREQ(vRoot[1].m_aName, "..");
	EXPECT_FALSE(vRoot[1].m_IsDirectory);
	EXPECT_FALSE(IsEntityBgParentFolderPath(vRoot[1].m_aName));
	const auto vChild = BuildEntityBgHierarchyEntries(vNames, vRoot[0].m_aName);
	ASSERT_EQ(vChild.size(), 3U);
	EXPECT_STREQ(vChild[0].m_aName, "/");
	EXPECT_STREQ(vChild[0].m_aDisplayName, "..");
	EXPECT_TRUE(vChild[0].m_IsDirectory);
	EXPECT_TRUE(IsEntityBgParentFolderPath(vChild[0].m_aName));
	EXPECT_STREQ(vChild[1].m_aName, "folder/..");
	EXPECT_STREQ(vChild[1].m_aDisplayName, "..");
	EXPECT_FALSE(vChild[1].m_IsDirectory);
	EXPECT_STREQ(vChild[2].m_aName, "folder/child");
}

TEST(AssetsResourceRegistry, WorkshopDirectoryAndSameStemLeafKeepSeparateIdentities)
{
	const std::vector<std::string> vNames = {"entity_bg/foo", "entity_bg/foo/child"};
	const std::unordered_map<std::string, EEntityBgHierarchyEntrySource> Sources = {
		{vNames[0], EEntityBgHierarchyEntrySource::WORKSHOP},
		{vNames[1], EEntityBgHierarchyEntrySource::WORKSHOP},
	};
	const auto vRoot = BuildEntityBgHierarchyEntries(vNames, "//entity_bg", true, &Sources);
	ASSERT_EQ(vRoot.size(), 3U);
	EXPECT_STREQ(vRoot[0].m_aName, "/");
	EXPECT_STREQ(vRoot[1].m_aName, "//entity_bg/foo");
	EXPECT_TRUE(vRoot[1].m_IsDirectory);
	EXPECT_STREQ(vRoot[2].m_aName, "entity_bg/foo");
	EXPECT_FALSE(vRoot[2].m_IsDirectory);
	for(const char *pFolder : {"//entity_bg/foo", "entity_bg/foo"})
	{
		SCOPED_TRACE(pFolder);
		const auto vChild = BuildEntityBgHierarchyEntries(vNames, pFolder, true, &Sources);
		ASSERT_EQ(vChild.size(), 2U);
		EXPECT_STREQ(vChild[0].m_aName, "/");
		EXPECT_STREQ(vChild[1].m_aName, "entity_bg/foo/child");
		EXPECT_FALSE(vChild[1].m_IsDirectory);
	}
}

TEST(AssetsResourceRegistry, WorkshopPredicatesAndDownloadMatchingAcceptNewAndLegacyFolderTokens)
{
	for(const char *pRoot : {"//entity_bg", "entity_bg"})
	{
		SCOPED_TRACE(pRoot);
		EXPECT_TRUE(IsEntityBgWorkshopFolderPath(pRoot));
		EXPECT_TRUE(IsEntityBgWorkshopFolderOrChildPath(pRoot));
		EXPECT_TRUE(EntityBgWorkshopAssetMatchesFolder("entity_bg/asset", pRoot));
		EXPECT_TRUE(EntityBgWorkshopAssetMatchesFolder("entity_bg/deep/asset", pRoot));
	}
	for(const char *pFolder : {"//entity_bg/deep", "entity_bg/deep"})
	{
		SCOPED_TRACE(pFolder);
		EXPECT_FALSE(IsEntityBgWorkshopFolderPath(pFolder));
		EXPECT_TRUE(IsEntityBgWorkshopFolderOrChildPath(pFolder));
		EXPECT_TRUE(EntityBgWorkshopAssetMatchesFolder("entity_bg/deep/asset", pFolder));
		EXPECT_FALSE(EntityBgWorkshopAssetMatchesFolder("entity_bg/deep", pFolder));
		EXPECT_FALSE(EntityBgWorkshopAssetMatchesFolder("entity_bg/deeper/asset", pFolder));
		EXPECT_FALSE(EntityBgWorkshopAssetMatchesFolder("entity_bg/de", pFolder));
	}
	for(const char *pLocal : {"/entity_bg", "/entity_bg/deep", "/"})
	{
		SCOPED_TRACE(pLocal);
		EXPECT_FALSE(IsEntityBgWorkshopFolderOrChildPath(pLocal));
		EXPECT_FALSE(EntityBgWorkshopAssetMatchesFolder("entity_bg/deep/asset", pLocal));
	}
	EXPECT_TRUE(IsEntityBgParentFolderPath("/"));
	EXPECT_FALSE(IsEntityBgParentFolderPath(".."));
	EXPECT_FALSE(IsEntityBgParentFolderPath(nullptr));
	EXPECT_FALSE(IsEntityBgWorkshopFolderOrChildPath(nullptr));
	EXPECT_FALSE(EntityBgWorkshopAssetMatchesFolder("entity_bg/asset", nullptr));
}

TEST(AssetsResourceRegistry, RebuildEntityBgWorkshopLocalNameRestoresLocalNameFromInstallPath)
{
	EXPECT_EQ(RebuildEntityBgWorkshopLocalName("assets/entity_bg/castle-night.map"), "entity_bg/castle-night");
	EXPECT_EQ(RebuildEntityBgWorkshopLocalName("assets/entity_bg/folder/demo.map"), "entity_bg/folder/demo");
	EXPECT_TRUE(RebuildEntityBgWorkshopLocalName("assets/game/demo.png").empty());
}

TEST(AssetsResourceRegistry, NormalizeEntityBgWorkshopInstallPathForcesMapExtension)
{
	EXPECT_EQ(NormalizeEntityBgWorkshopInstallPath("assets/entity_bg/demo.png"), "assets/entity_bg/demo.map");
	EXPECT_EQ(NormalizeEntityBgWorkshopInstallPath("assets/entity_bg/folder/demo.webp"), "assets/entity_bg/folder/demo.map");
	EXPECT_EQ(NormalizeEntityBgWorkshopInstallPath("assets/entity_bg/demo.map"), "assets/entity_bg/demo.map");
	EXPECT_TRUE(NormalizeEntityBgWorkshopInstallPath("assets/game/demo.png").empty());
}

TEST(AssetsResourceRegistry, EntityBgHierarchyEntryLessKeepsParentBeforeFoldersAndDefault)
{
	SEntityBgHierarchyEntry ParentEntry;
	str_copy(ParentEntry.m_aName, "/");
	str_copy(ParentEntry.m_aDisplayName, "..");
	ParentEntry.m_IsDirectory = true;
	ParentEntry.m_Source = EEntityBgHierarchyEntrySource::NAVIGATION;

	SEntityBgHierarchyEntry FolderEntry;
	str_copy(FolderEntry.m_aName, "alpha");
	str_copy(FolderEntry.m_aDisplayName, "alpha");
	FolderEntry.m_IsDirectory = true;
	FolderEntry.m_Source = EEntityBgHierarchyEntrySource::LOCAL;

	SEntityBgHierarchyEntry DefaultEntry;
	str_copy(DefaultEntry.m_aName, "default");
	str_copy(DefaultEntry.m_aDisplayName, "default");
	DefaultEntry.m_IsDirectory = false;
	DefaultEntry.m_Source = EEntityBgHierarchyEntrySource::LOCAL;

	SEntityBgHierarchyEntry FileEntry;
	str_copy(FileEntry.m_aName, "beta");
	str_copy(FileEntry.m_aDisplayName, "beta");
	FileEntry.m_IsDirectory = false;
	FileEntry.m_Source = EEntityBgHierarchyEntrySource::LOCAL;

	EXPECT_TRUE(EntityBgHierarchyEntryLess(ParentEntry, FolderEntry));
	EXPECT_TRUE(EntityBgHierarchyEntryLess(FolderEntry, DefaultEntry));
	EXPECT_TRUE(EntityBgHierarchyEntryLess(DefaultEntry, FileEntry));
	EXPECT_FALSE(EntityBgHierarchyEntryLess(FileEntry, DefaultEntry));
}

TEST(AssetsResourceRegistry, EntityBgHierarchyEntryLessPinsWorkshopFolderBeforeOtherRootFolders)
{
	SEntityBgHierarchyEntry WorkshopFolderEntry;
	str_copy(WorkshopFolderEntry.m_aName, "//entity_bg");
	str_copy(WorkshopFolderEntry.m_aDisplayName, "entity_bg (Workshop)");
	WorkshopFolderEntry.m_IsDirectory = true;
	WorkshopFolderEntry.m_Source = EEntityBgHierarchyEntrySource::WORKSHOP;

	SEntityBgHierarchyEntry LocalFolderEntry;
	str_copy(LocalFolderEntry.m_aName, "alpha");
	str_copy(LocalFolderEntry.m_aDisplayName, "alpha");
	LocalFolderEntry.m_IsDirectory = true;
	LocalFolderEntry.m_Source = EEntityBgHierarchyEntrySource::LOCAL;

	EXPECT_TRUE(IsEntityBgWorkshopRootEntry(WorkshopFolderEntry));
	EXPECT_FALSE(IsEntityBgWorkshopRootEntry(LocalFolderEntry));
	EXPECT_TRUE(EntityBgHierarchyEntryLess(WorkshopFolderEntry, LocalFolderEntry));
	EXPECT_FALSE(EntityBgHierarchyEntryLess(LocalFolderEntry, WorkshopFolderEntry));
}

TEST(AssetsResourceRegistry, MergeEntityBgHierarchyEntrySourcePrefersWorkshopOverLocal)
{
	EXPECT_EQ(MergeEntityBgHierarchyEntrySource(EEntityBgHierarchyEntrySource::LOCAL, EEntityBgHierarchyEntrySource::WORKSHOP), EEntityBgHierarchyEntrySource::WORKSHOP);
	EXPECT_EQ(MergeEntityBgHierarchyEntrySource(EEntityBgHierarchyEntrySource::WORKSHOP, EEntityBgHierarchyEntrySource::LOCAL), EEntityBgHierarchyEntrySource::WORKSHOP);
	EXPECT_EQ(MergeEntityBgHierarchyEntrySource(EEntityBgHierarchyEntrySource::WORKSHOP, EEntityBgHierarchyEntrySource::WORKSHOP), EEntityBgHierarchyEntrySource::WORKSHOP);
	EXPECT_EQ(MergeEntityBgHierarchyEntrySource(EEntityBgHierarchyEntrySource::NAVIGATION, EEntityBgHierarchyEntrySource::LOCAL), EEntityBgHierarchyEntrySource::LOCAL);
}

TEST(AssetsResourceRegistry, MergeEntityBgHierarchyEntrySourcePreservesWorkshopAcrossRefreshRescan)
{
	EEntityBgHierarchyEntrySource Source = EEntityBgHierarchyEntrySource::WORKSHOP;
	Source = MergeEntityBgHierarchyEntrySource(Source, EEntityBgHierarchyEntrySource::LOCAL);
	EXPECT_EQ(Source, EEntityBgHierarchyEntrySource::WORKSHOP);
}

TEST(AssetsResourceRegistry, WorkshopAliasesCoverNewResourceTabs)
{
	const SAssetResourceCategory *pGuiCursor = FindAssetResourceCategory("gui_cursor");
	const SAssetResourceCategory *pArrow = FindAssetResourceCategory("arrow");
	const SAssetResourceCategory *pStrongWeak = FindAssetResourceCategory("strong_weak");
	const SAssetResourceCategory *pEntityBg = FindAssetResourceCategory("entity_bg");
	const SAssetResourceCategory *pExtras = FindAssetResourceCategory("extras");

	ASSERT_NE(pGuiCursor, nullptr);
	ASSERT_NE(pArrow, nullptr);
	ASSERT_NE(pStrongWeak, nullptr);
	ASSERT_NE(pEntityBg, nullptr);
	ASSERT_NE(pExtras, nullptr);

	EXPECT_TRUE(ContainsWorkshopName(pGuiCursor, "鼠标"));
	EXPECT_TRUE(ContainsWorkshopName(pGuiCursor, "gui_cursor"));
	EXPECT_TRUE(ContainsWorkshopName(pGuiCursor, "mouse"));
	EXPECT_TRUE(ContainsWorkshopName(pArrow, "方向键"));
	EXPECT_TRUE(ContainsWorkshopName(pArrow, "arrow"));
	EXPECT_TRUE(ContainsWorkshopName(pStrongWeak, "强弱钩"));
	EXPECT_TRUE(ContainsWorkshopName(pStrongWeak, "strong_weak"));
	EXPECT_TRUE(ContainsWorkshopName(pEntityBg, "实体层背景图"));
	EXPECT_TRUE(ContainsWorkshopName(pEntityBg, "entity_bg"));
	EXPECT_TRUE(ContainsWorkshopName(pExtras, "其他"));
	EXPECT_TRUE(ContainsWorkshopName(pExtras, "extras"));
}

TEST(AssetsResourceRegistry, WorkshopAliasesAcceptInternalIdsForNewResourceTabs)
{
	const SAssetResourceCategory *pGuiCursor = FindAssetResourceCategory("gui_cursor");
	const SAssetResourceCategory *pArrow = FindAssetResourceCategory("arrow");
	const SAssetResourceCategory *pStrongWeak = FindAssetResourceCategory("strong_weak");
	const SAssetResourceCategory *pEntityBg = FindAssetResourceCategory("entity_bg");
	const SAssetResourceCategory *pExtras = FindAssetResourceCategory("extras");

	ASSERT_NE(pGuiCursor, nullptr);
	ASSERT_NE(pArrow, nullptr);
	ASSERT_NE(pStrongWeak, nullptr);
	ASSERT_NE(pEntityBg, nullptr);
	ASSERT_NE(pExtras, nullptr);

	ASSERT_STREQ(pGuiCursor->m_pWorkshopCategory, "gui_cursor");
	ASSERT_STREQ(pArrow->m_pWorkshopCategory, "arrow");
	ASSERT_STREQ(pStrongWeak->m_pWorkshopCategory, "strong_weak");
	ASSERT_STREQ(pEntityBg->m_pWorkshopCategory, "entity_bg");
	ASSERT_STREQ(pExtras->m_pWorkshopCategory, "extras");

	EXPECT_TRUE(ContainsWorkshopName(pGuiCursor, "gui_cursor"));
	EXPECT_TRUE(ContainsWorkshopName(pArrow, "arrow"));
	EXPECT_TRUE(ContainsWorkshopName(pStrongWeak, "strong_weak"));
	EXPECT_TRUE(ContainsWorkshopName(pEntityBg, "entity_bg"));
	EXPECT_TRUE(ContainsWorkshopName(pExtras, "extras"));
}

TEST(BackgroundEntitiesValue, NormalizesLeadingSlashAndMapsPrefix)
{
	char aNormalized[IO_MAX_PATH_LENGTH];
	NormalizeBackgroundEntitiesValue("/maps/entity_bg/demo.map", aNormalized, sizeof(aNormalized));
	EXPECT_STREQ(aNormalized, "entity_bg/demo.map");

	NormalizeBackgroundEntitiesValue("assets/entity_bg/demo.map", aNormalized, sizeof(aNormalized));
	EXPECT_STREQ(aNormalized, "entity_bg/demo.map");
}

TEST(BackgroundEntitiesValue, ExtractsAssetNameFromMapConfig)
{
	char aAssetName[IO_MAX_PATH_LENGTH];
	ASSERT_TRUE(TryGetBackgroundEntitiesAssetName("maps/entity_bg/demo.map", aAssetName, sizeof(aAssetName)));
	EXPECT_STREQ(aAssetName, "entity_bg/demo");
}

TEST(BackgroundEntitiesValue, RejectsDefaultAndCurrentMapValues)
{
	char aAssetName[IO_MAX_PATH_LENGTH];
	EXPECT_FALSE(TryGetBackgroundEntitiesAssetName("", aAssetName, sizeof(aAssetName)));
	EXPECT_FALSE(TryGetBackgroundEntitiesAssetName(CURRENT_MAP, aAssetName, sizeof(aAssetName)));
	ASSERT_TRUE(TryGetBackgroundEntitiesAssetName("entity_bg/demo.png", aAssetName, sizeof(aAssetName)));
	EXPECT_STREQ(aAssetName, "entity_bg/demo.png");
	ASSERT_TRUE(TryGetBackgroundEntitiesAssetName("entity_bg/demo.mp4", aAssetName, sizeof(aAssetName)));
	EXPECT_STREQ(aAssetName, "entity_bg/demo.mp4");
}

TEST(BackgroundEntitiesValue, BuildsConfigValueFromAssetName)
{
	char aConfigValue[IO_MAX_PATH_LENGTH];
	BuildBackgroundEntitiesValueFromAsset("entity_bg/demo", aConfigValue, sizeof(aConfigValue));
	EXPECT_STREQ(aConfigValue, "entity_bg/demo.map");

	BuildBackgroundEntitiesValueFromAsset("default", aConfigValue, sizeof(aConfigValue));
	EXPECT_STREQ(aConfigValue, "");
}

TEST(BackgroundEntitiesValue, PreservesManualMapInputWithoutAssetCoercion)
{
	char aConfigValue[IO_MAX_PATH_LENGTH];

	BuildBackgroundEntitiesValueFromInput("entity_bg/custom.map", aConfigValue, sizeof(aConfigValue));
	EXPECT_STREQ(aConfigValue, "entity_bg/custom.map");

	BuildBackgroundEntitiesValueFromInput("assets/entity_bg/custom.map", aConfigValue, sizeof(aConfigValue));
	EXPECT_STREQ(aConfigValue, "entity_bg/custom.map");

	BuildBackgroundEntitiesValueFromInput("maps/folder/demo.map", aConfigValue, sizeof(aConfigValue));
	EXPECT_STREQ(aConfigValue, "folder/demo.map");

	BuildBackgroundEntitiesValueFromInput(CURRENT_MAP, aConfigValue, sizeof(aConfigValue));
	EXPECT_STREQ(aConfigValue, CURRENT_MAP);
}

TEST(BackgroundEntitiesValue, BuildsCommittedValueAndDetectsChanges)
{
	char aCommittedValue[IO_MAX_PATH_LENGTH];

	EXPECT_TRUE(BuildBackgroundEntitiesCommitValueFromInput("maps/entity_bg/demo.map", CURRENT_MAP, aCommittedValue, sizeof(aCommittedValue)));
	EXPECT_STREQ(aCommittedValue, "entity_bg/demo.map");
}

TEST(BackgroundEntitiesValue, IgnoresEquivalentNormalizedConfigDuringCommit)
{
	char aCommittedValue[IO_MAX_PATH_LENGTH];

	EXPECT_FALSE(BuildBackgroundEntitiesCommitValueFromInput("maps/folder/demo.map", "folder/demo.map", aCommittedValue, sizeof(aCommittedValue)));
	EXPECT_STREQ(aCommittedValue, "folder/demo.map");
}

TEST(BackgroundEntitiesValue, RequestsCommitWhenBlurLeavesPendingEditedValue)
{
	EXPECT_TRUE(ShouldCommitBackgroundEntitiesInputOnBlur(true, false, "maps/entity_bg/demo.map", CURRENT_MAP));
	EXPECT_FALSE(ShouldCommitBackgroundEntitiesInputOnBlur(true, true, "maps/entity_bg/demo.map", CURRENT_MAP));
	EXPECT_FALSE(ShouldCommitBackgroundEntitiesInputOnBlur(false, false, "maps/entity_bg/demo.map", CURRENT_MAP));
	EXPECT_FALSE(ShouldCommitBackgroundEntitiesInputOnBlur(true, false, "maps/entity_bg/demo.map", "entity_bg/demo.map"));
}

TEST(AssetsResourceRegistry, EntityBgDirectoryCardsHidePathSubtitle)
{
	EXPECT_FALSE(ShouldShowEntityBgDirectorySubtitle(true));
	EXPECT_TRUE(ShouldShowEntityBgDirectorySubtitle(false));
}

TEST(AssetsResourceRegistry, EntityBgParentFolderReturnsToRootFromFirstLevelFolder)
{
	char aParent[IO_MAX_PATH_LENGTH];

	BuildEntityBgParentFolder("entity_bg/castle", aParent, sizeof(aParent));
	EXPECT_STREQ(aParent, "entity_bg");

	BuildEntityBgParentFolder("entity_bg/castle/day", aParent, sizeof(aParent));
	EXPECT_STREQ(aParent, "entity_bg/castle");

	BuildEntityBgParentFolder("", aParent, sizeof(aParent));
	EXPECT_STREQ(aParent, "");
}

TEST(AssetsResourceRegistry, AssetCardAuthorRowHiddenForDirectoriesAndEmptyAuthors)
{
	EXPECT_FALSE(ShouldShowAssetCardAuthorRow(false, false));
	EXPECT_FALSE(ShouldShowAssetCardAuthorRow(true, true));
	EXPECT_TRUE(ShouldShowAssetCardAuthorRow(true, false));
}

TEST(AssetsEditorColorOverride, MultipliesRgbAndAlphaChannels)
{
	const ColorRGBA Base(0.50f, 0.25f, 1.00f, 0.80f);
	const ColorRGBA Tint(0.40f, 1.00f, 0.50f, 0.25f);

	const ColorRGBA Result = CMenus::AssetsEditorMultiplyColor(Base, Tint);

	EXPECT_NEAR(Result.r, 0.20f, 0.01f);
	EXPECT_NEAR(Result.g, 0.25f, 0.01f);
	EXPECT_NEAR(Result.b, 0.50f, 0.01f);
	EXPECT_NEAR(Result.a, 0.20f, 0.01f);
}

TEST(AssetsEditorColorOverride, DetectsDefaultWhiteTint)
{
	EXPECT_FALSE(CMenus::AssetsEditorHasColorOverride(ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f)));
	EXPECT_TRUE(CMenus::AssetsEditorHasColorOverride(ColorRGBA(1.0f, 0.9f, 1.0f, 1.0f)));
	EXPECT_FALSE(CMenus::AssetsEditorHasColorOverride(ColorRGBA(1.0f, 1.0f, 1.0f, 0.9f)));
	EXPECT_TRUE(CMenus::AssetsEditorHasColorOverride(ColorRGBA(1.0f, 1.0f, 1.0f, 1.0f), CMenus::ASSETS_EDITOR_COLOR_BLEND_SCREEN));
	EXPECT_FALSE(CMenus::AssetsEditorHasColorOverride(ColorRGBA(1.0f, 0.0f, 0.0f, 0.0f), CMenus::ASSETS_EDITOR_COLOR_BLEND_NORMAL));
}
