#include <base/borrowed_allocator.h>

#include <game/client/components/qmclient/theme_catalog.h>

#include <gtest/gtest.h>
#include <test/support/rejectable_allocation_resource.h>

#include <cstddef>
#include <new>
#include <vector>

TEST(ThemeCatalog, DefaultEntriesPublishBundledChoicesWithExistingIconPaths)
{
	std::vector<CTheme> Themes;
	ASSERT_TRUE(EnsureDefaultThemeEntries(Themes));
	ASSERT_EQ(Themes.size(), 4u);
	EXPECT_EQ(Themes[0].m_Name, "");
	EXPECT_EQ(Themes[0].m_IconPath, "themes/none.png");
	EXPECT_EQ(Themes[1].m_Name, "auto");
	EXPECT_EQ(Themes[1].m_IconPath, "themes/auto.png");
	EXPECT_EQ(Themes[2].m_Name, "auto_day");
	EXPECT_EQ(Themes[2].m_IconPath, "themes/auto.png");
	EXPECT_EQ(Themes[3].m_Name, "rand");
	EXPECT_EQ(Themes[3].m_IconPath, "themes/rand.png");
	for(const auto &Theme : Themes)
	{
		EXPECT_TRUE(Theme.m_HasDay);
		EXPECT_TRUE(Theme.m_HasNight);
		EXPECT_FALSE(Theme.m_IconLoadRequested);
		EXPECT_FALSE(Theme.m_IconLoadFailed);
	}
	EXPECT_TRUE(EnsureDefaultThemeEntries(Themes));
	EXPECT_EQ(Themes.size(), 4u);
}

TEST(ThemeCatalog, ExistingEntriesAndIconStateArePreserved)
{
	std::vector<CTheme> Themes;
	Themes.emplace_back("selected.png", false, true);
	Themes[0].m_IconPath = "selected-icon.png";
	Themes[0].m_IconLoadRequested = true;
	ASSERT_TRUE(EnsureDefaultThemeEntries(Themes));
	ASSERT_EQ(Themes.size(), 1u);
	EXPECT_EQ(Themes[0].m_Name, "selected.png");
	EXPECT_EQ(Themes[0].m_IconPath, "selected-icon.png");
	EXPECT_TRUE(Themes[0].m_IconLoadRequested);
	EXPECT_FALSE(Themes[0].m_HasDay);
}

TEST(ThemeCatalog, AllocationFailureLeavesNoPartialDefaultsAndSameContainerCanRetry)
{
	CRejectableAllocationResource Memory;
	Memory.m_Reject = true;
	std::vector<CTheme, CBorrowedAllocator<CTheme>> Themes(&Memory);
	EXPECT_FALSE(EnsureDefaultThemeEntries(Themes));
	EXPECT_TRUE(Themes.empty());
	// 候选分配失败后保留空目录，恢复该内存域后通过同一入口提交完整列表。
	Memory.m_Reject = false;
	ASSERT_TRUE(EnsureDefaultThemeEntries(Themes));
	ASSERT_EQ(Themes.size(), 4u);
	EXPECT_EQ(Themes[0].m_Name, "");
	EXPECT_EQ(Themes[1].m_Name, "auto");
	EXPECT_EQ(Themes[2].m_Name, "auto_day");
	EXPECT_EQ(Themes[3].m_Name, "rand");
}

TEST(ThemeCatalog, MetadataOnlyCatalogCanClearWithoutGraphicsAndRebuildDefaults)
{
	std::vector<CTheme> Themes;
	ASSERT_TRUE(EnsureDefaultThemeEntries(Themes));
	ASSERT_TRUE(ClearThemeCatalog(Themes, nullptr));
	EXPECT_TRUE(Themes.empty());
	ASSERT_TRUE(EnsureDefaultThemeEntries(Themes));
	ASSERT_EQ(Themes.size(), 4u);
	EXPECT_EQ(Themes[0].m_IconPath, "themes/none.png");
}

namespace
{
	class CThemeCatalogMemory : public IAllocationResource
	{
		void *Allocate(size_t Bytes, size_t Alignment) override
		{
			if(m_AllowedAllocations == 0)
				throw std::bad_alloc();
			if(m_AllowedAllocations > 0)
				--m_AllowedAllocations;
			void *pData = IAllocationResource::AllocateDefault(Bytes, Alignment);
			++m_Allocations;
			return pData;
		}
		void Deallocate(void *pData, size_t Bytes, size_t Alignment) noexcept override
		{
			IAllocationResource::DeallocateDefault(pData, Bytes, Alignment);
		}

	public:
		int m_AllowedAllocations = -1;
		int m_Allocations = 0;
	};
}

TEST(ThemeCatalog, ScanEntriesPublishTogetherAfterReservedChoicesAndSortOnlyTheTail)
{
	std::vector<CTheme> Themes;
	ASSERT_TRUE(EnsureDefaultThemeEntries(Themes));
	Themes.emplace_back("z.map", false, true);
	Themes.back().m_IconLoadRequested = true;
	Themes.back().m_IconPath = "keep.png";
	const std::vector<SThemeFileEntry> Entries{
		{.m_Name = "b.map", .m_HasDay = true, .m_AnyFile = "b.map", .m_IconPath = "b.png", .m_IsBundled = true},
		{.m_Name = "a.map", .m_HasNight = true, .m_AnyFile = "a.map", .m_IconPath = "a.png"},
		{.m_Name = "b.map", .m_HasDay = true, .m_AnyFile = "ignored.map", .m_IconPath = "ignored.png"},
		{.m_Name = "z.map", .m_HasDay = true, .m_AnyFile = "ignored.map", .m_IconPath = "ignored.png"}};
	ASSERT_TRUE(PublishThemeEntries(Themes, 4, [&] { return Entries; }));
	ASSERT_EQ(Themes.size(), 7u);
	EXPECT_EQ(Themes[0].m_Name, "");
	EXPECT_EQ(Themes[0].m_SelectionName, "");
	EXPECT_TRUE(Themes[0].m_IsBundled);
	EXPECT_EQ(Themes[1].m_Name, "auto");
	EXPECT_EQ(Themes[1].m_SelectionName, "auto");
	EXPECT_TRUE(Themes[1].m_IsBundled);
	EXPECT_EQ(Themes[2].m_Name, "auto_day");
	EXPECT_EQ(Themes[2].m_SelectionName, "auto_day");
	EXPECT_TRUE(Themes[2].m_IsBundled);
	EXPECT_EQ(Themes[3].m_Name, "rand");
	EXPECT_EQ(Themes[3].m_SelectionName, "rand");
	EXPECT_TRUE(Themes[3].m_IsBundled);
	EXPECT_EQ(Themes[4].m_Name, "a.map");
	EXPECT_EQ(Themes[4].m_SelectionName, "a.map");
	EXPECT_FALSE(Themes[4].m_IsBundled);
	EXPECT_EQ(Themes[4].m_IconPath, "a.png");
	EXPECT_TRUE(Themes[4].m_HasNight);
	EXPECT_FALSE(Themes[4].m_HasDay);
	EXPECT_EQ(Themes[5].m_Name, "b.map");
	EXPECT_EQ(Themes[5].m_SelectionName, "b.map");
	EXPECT_TRUE(Themes[5].m_IsBundled);
	EXPECT_EQ(Themes[5].m_IconPath, "b.png");
	EXPECT_TRUE(Themes[5].m_HasDay);
	EXPECT_FALSE(Themes[5].m_HasNight);
	EXPECT_EQ(Themes[6].m_Name, "z.map");
	EXPECT_EQ(Themes[6].m_IconPath, "keep.png");
	EXPECT_TRUE(Themes[6].m_IconLoadRequested);
	EXPECT_FALSE(Themes[6].m_HasDay);
}

TEST(ThemeCatalog, SyncRefreshPreservesRetainedStateAndDropsRemovedEntries)
{
	std::vector<CTheme> Themes;
	ASSERT_TRUE(EnsureDefaultThemeEntries(Themes));
	const std::vector<SThemeFileEntry> Initial{
		{.m_Name = "drop", .m_FileType = EThemeFileType::MAP, .m_HasDay = true, .m_HasNight = true, .m_AnyFile = "drop.map", .m_IconPath = "themes/drop.png"},
		{.m_Name = "keep", .m_FileType = EThemeFileType::MAP, .m_HasDay = true, .m_HasNight = true, .m_AnyFile = "keep.map", .m_IconPath = "themes/keep.png"},
	};
	ASSERT_TRUE(PublishThemeEntries(Themes, 4, [&] { return Initial; }));
	auto KeepIt = std::find_if(Themes.begin(), Themes.end(), [](const CTheme &Theme) { return Theme.m_Name == "keep"; });
	ASSERT_NE(KeepIt, Themes.end());
	KeepIt->m_IconLoadRequested = true;
	KeepIt->m_MapPreviewFailed = true;
	const std::vector<SThemeFileEntry> Updated{
		{.m_Name = "added", .m_FileType = EThemeFileType::MAP, .m_HasDay = true, .m_HasNight = true, .m_AnyFile = "added.map", .m_IconPath = "themes/added.png"},
		{.m_Name = "keep", .m_FileType = EThemeFileType::MAP, .m_HasDay = true, .m_HasNight = true, .m_AnyFile = "keep.map", .m_IconPath = "themes/keep-new.png"},
	};
	ASSERT_TRUE(SyncThemeEntries(Themes, 4, [&] { return Updated; }));
	ASSERT_EQ(Themes.size(), 6u);
	EXPECT_EQ(Themes[4].m_Name, "added");
	EXPECT_EQ(Themes[5].m_Name, "keep");
	EXPECT_TRUE(Themes[5].m_IconLoadRequested);
	EXPECT_FALSE(Themes[5].m_MapPreviewFailed);
	EXPECT_EQ(Themes[5].m_IconPath, "themes/keep-new.png");
	EXPECT_TRUE(std::none_of(Themes.begin(), Themes.end(), [](const CTheme &Theme) { return Theme.m_Name == "drop"; }));
}

TEST(ThemeCatalog, UserSelectionNamesKeepExtensionsAndSeparateMapFromImage)
{
	std::vector<CTheme> Themes;
	ASSERT_TRUE(EnsureDefaultThemeEntries(Themes));
	const std::vector<SThemeFileEntry> Entries{
		{.m_Name = "foo", .m_HasDay = true, .m_HasNight = true, .m_DayFile = "foo_day.map", .m_NightFile = "foo_night.map", .m_IconPath = "foo.png"},
		{.m_Name = "foo", .m_FileType = EThemeFileType::PNG, .m_HasDay = true, .m_HasNight = true, .m_AnyFile = "foo.png", .m_IconPath = "foo.png"}};
	ASSERT_TRUE(PublishThemeEntries(Themes, 4, [&] { return Entries; }));
	ASSERT_EQ(Themes.size(), 6u);
	EXPECT_EQ(Themes[4].m_FileType, EThemeFileType::MAP);
	EXPECT_EQ(Themes[4].m_SelectionName, "foo.map");
	EXPECT_EQ(Themes[5].m_FileType, EThemeFileType::PNG);
	EXPECT_EQ(Themes[5].m_SelectionName, "foo.png");
}

TEST(ThemeCatalog, SameBaseVideoKeepsItsOwnSelectionAndResolvesTheExactFile)
{
	std::vector<CTheme> Themes;
	ASSERT_TRUE(EnsureDefaultThemeEntries(Themes));
	const std::vector<SThemeFileEntry> Entries{
		{.m_Name = "风景 (1)", .m_FileType = EThemeFileType::MP4, .m_AnyFile = "风景 (1).MP4"},
		{.m_Name = "风景 (1)", .m_FileType = EThemeFileType::MAP, .m_AnyFile = "风景 (1).map"},
		{.m_Name = "风景 (1)", .m_FileType = EThemeFileType::PNG, .m_AnyFile = "风景 (1).png"}};
	ASSERT_TRUE(PublishThemeEntries(Themes, BUNDLED_THEME_COUNT, [&] { return Entries; }));
	ASSERT_EQ(Themes.size(), BUNDLED_THEME_COUNT + 3);
	const auto &Video = Themes.back();
	ASSERT_EQ(Video.m_FileType, EThemeFileType::MP4);
	EXPECT_EQ(Video.m_SelectionName, "风景 (1).MP4");
	EXPECT_EQ(ResolveThemeEntryFile(Video.m_AnyFile, Video.m_DayFile, Video.m_NightFile, false), Video.m_SelectionName);
	for(const auto &Theme : Themes)
		EXPECT_EQ(ThemeEntryMatchesSelection(Theme.m_Name.c_str(), Theme.m_AnyFile.c_str(), Theme.m_DayFile.c_str(),
				  Theme.m_NightFile.c_str(), Video.m_SelectionName.c_str(), Theme.m_SelectionName.c_str()),
			&Theme == &Video);
}

#if defined(CONF_VIDEORECORDER)
TEST(ThemeCatalog, DayAndNightVideosKeepTheirSuffixAlongsideMaps)
{
	CThemeFileScanner Scan;
	const auto &Entries = Scan.Entries();
	for(const char *pName : {"scene_day.mp4", "scene_night.MP4", "scene_day.mp4", "scene.map"})
		Scan.Add(pName, false);
	std::vector<CTheme> Themes;
	ASSERT_TRUE(PublishThemeEntries(Themes, 0, [&] { return Entries; }));
	ASSERT_EQ(Themes.size(), 2u);
	const auto &Video = Themes.back();
	EXPECT_EQ(Video.m_SelectionName, "scene.mp4");
	EXPECT_EQ(ResolveThemeEntryFile(Video.m_AnyFile, Video.m_DayFile, Video.m_NightFile, true), "scene_day.mp4");
	EXPECT_EQ(ResolveThemeEntryFile(Video.m_AnyFile, Video.m_DayFile, Video.m_NightFile, false), "scene_night.MP4");
}
#endif

TEST(ThemeCatalog, SnapshotAllocationFailureRetainsCatalogAndCanPublishTheSameResultLater)
{
	std::vector<CTheme> Themes;
	ASSERT_TRUE(EnsureDefaultThemeEntries(Themes));
	const auto *pOriginal = Themes.data();
	EXPECT_FALSE(PublishThemeEntries(Themes, 4, []() -> std::vector<SThemeFileEntry> { throw std::bad_alloc(); }));
	EXPECT_EQ(Themes.data(), pOriginal);
	ASSERT_EQ(Themes.size(), 4u);
	EXPECT_EQ(Themes[3].m_Name, "rand");
	const std::vector<SThemeFileEntry> Entries{{.m_Name = "new.map", .m_HasDay = true, .m_HasNight = true, .m_AnyFile = "new.map", .m_IconPath = "new.png"}};
	ASSERT_TRUE(PublishThemeEntries(Themes, 4, [&] { return Entries; }));
	ASSERT_EQ(Themes.size(), 5u);
	EXPECT_EQ(Themes.back().m_Name, "new.map");
}

TEST(ThemeCatalog, EachCandidateVectorAllocationFailurePreservesOriginalStateForRetry)
{
	std::vector<SThemeFileEntry> Entries;
	for(int i = 0; i < 40; ++i)
		Entries.push_back({.m_Name = "theme-" + std::to_string(i) + ".map", .m_HasDay = true, .m_HasNight = true, .m_AnyFile = "theme-" + std::to_string(i) + ".map", .m_IconPath = "icon.png"});
	CThemeCatalogMemory BaselineMemory;
	std::vector<CTheme, CBorrowedAllocator<CTheme>> Baseline(&BaselineMemory);
	ASSERT_TRUE(EnsureDefaultThemeEntries(Baseline));
	const int Before = BaselineMemory.m_Allocations;
	ASSERT_TRUE(PublishThemeEntries(Baseline, 4, [&] { return Entries; }));
	const int Allocations = BaselineMemory.m_Allocations - Before;
	ASSERT_GT(Allocations, 0);
	// 按生产调用观察到的容器分配逐点注入，不依赖特定vector扩容倍率。
	for(int Allowed = 0; Allowed < Allocations; ++Allowed)
	{
		SCOPED_TRACE(Allowed);
		CThemeCatalogMemory Memory;
		std::vector<CTheme, CBorrowedAllocator<CTheme>> Themes(&Memory);
		ASSERT_TRUE(EnsureDefaultThemeEntries(Themes));
		Themes[1].m_IconLoadFailed = true;
		const auto *pOriginal = Themes.data();
		Memory.m_AllowedAllocations = Allowed;
		EXPECT_FALSE(PublishThemeEntries(Themes, 4, [&] { return Entries; }));
		EXPECT_EQ(Themes.data(), pOriginal);
		ASSERT_EQ(Themes.size(), 4u);
		EXPECT_TRUE(Themes[1].m_IconLoadFailed);
		Memory.m_AllowedAllocations = -1;
		ASSERT_TRUE(PublishThemeEntries(Themes, 4, [&] { return Entries; }));
		EXPECT_EQ(Themes.get_allocator().Resource(), &Memory);
		ASSERT_EQ(Themes.size(), 44u);
		EXPECT_TRUE(Themes[1].m_IconLoadFailed);
		EXPECT_TRUE(Themes[4].m_HasDay);
	}
}

TEST(ThemeCatalog, RepeatedPublicationKeepsExistingMetadataAndDoesNotDuplicateNames)
{
	std::vector<CTheme> Themes;
	ASSERT_TRUE(EnsureDefaultThemeEntries(Themes));
	const std::vector<SThemeFileEntry> Entries{{.m_Name = "selected.png", .m_FileType = EThemeFileType::PNG, .m_HasDay = true, .m_HasNight = true, .m_AnyFile = "selected.png", .m_IconPath = "icon.png"}};
	ASSERT_TRUE(PublishThemeEntries(Themes, 4, [&] { return Entries; }));
	Themes.back().m_IconLoadFailed = true;
	Themes.back().m_IconPath = "retained.png";
	ASSERT_TRUE(PublishThemeEntries(Themes, 4, [&] { return Entries; }));
	ASSERT_EQ(Themes.size(), 5u);
	EXPECT_TRUE(Themes.back().m_IconLoadFailed);
	EXPECT_EQ(Themes.back().m_IconPath, "retained.png");
	const std::vector<SThemeFileEntry> Empty;
	ASSERT_TRUE(PublishThemeEntries(Themes, 4, [&] { return Empty; }));
	EXPECT_EQ(Themes.size(), 5u);
}

TEST(ThemeCatalog, PendingPreviewFollowsRetainedSourceAndDropsReplacedMap)
{
	std::vector<CTheme> Themes;
	auto &Theme = Themes.emplace_back("lake", true, true);
	Theme.m_SelectionName = "lake.map";
	Theme.m_AnyFile = "lake.map";
	Theme.m_IconPath = "themes/lake.png";
	Theme.m_pMapPreview = std::make_shared<CQmThemeIconLoadJob::SPreview>(CQmThemeIconLoadJob::SPreview{"themes/lake.map", "cache.png"});
	CQmThemeIconQueue Icons;
	Icons.Rebind(Themes);
	EXPECT_EQ(Icons.NextPreview(Themes), 0u);
	std::vector<SThemeFileEntry> Entries{
		{.m_Name = "beach", .m_AnyFile = "beach.map", .m_IconPath = "themes/beach.png"},
		{.m_Name = "lake", .m_AnyFile = "lake.map", .m_IconPath = "themes/lake.png"}};
	ASSERT_TRUE(SyncThemeEntries(Themes, 0, [&] { return Entries; }));
	Icons.Rebind(Themes);
	ASSERT_EQ(Icons.NextPreview(Themes), 1u);
	EXPECT_EQ(Themes[1].m_pMapPreview->m_CachePath, "cache.png");
	Entries[1].m_AnyFile.clear();
	Entries[1].m_NightFile = "lake_night.map";
	ASSERT_TRUE(SyncThemeEntries(Themes, 0, [&] { return Entries; }));
	Icons.Rebind(Themes);
	EXPECT_EQ(Icons.NextPreview(Themes), SIZE_MAX);
	EXPECT_FALSE(Themes[1].m_pMapPreview);
}
