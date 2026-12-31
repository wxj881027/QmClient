#include <game/client/components/theme_scan.h>

#include <gtest/gtest.h>

TEST(ThemeScan, FileCandidateDetection)
{
	for(const char *pName : {"heavens.map", "HEAVENS.MAP", "heavens.png", "HEAVENS.PNG", "heavens.webp", "heavens.mp4", "HEAVENS.MP4", "heavens.webm", "heavens.mov", "heavens.mkv"})
		EXPECT_TRUE(IsThemeFileCandidate(pName)) << pName;
#if defined(CONF_VIDEORECORDER)
	for(const char *pName : {"heavens.jpg", "HEAVENS.JPEG", "heavens.jfif", "heavens.bmp", "heavens.tga", "heavens.tif", "heavens.tiff", "heavens.gif"})
		EXPECT_TRUE(IsThemeFileCandidate(pName)) << pName;
#else
	for(const char *pName : {"heavens.jpg", "heavens.jpeg", "heavens.jfif", "heavens.bmp", "heavens.tga", "heavens.tif", "heavens.tiff", "heavens.gif"})
		EXPECT_FALSE(IsThemeFileCandidate(pName)) << pName;
#endif
}

TEST(ThemeScan, UnsupportedFilesAndEmptyNamesAreRejected)
{
	for(const char *pName : {"heavens.txt", "themes", ".map", ".png", ".jpeg", ".mp4", ""})
		EXPECT_FALSE(IsThemeFileCandidate(pName)) << pName;
	EXPECT_FALSE(IsThemeFileCandidate(nullptr));
}

TEST(ThemeScan, ScanCandidateIncludesMp4AlongsidePngAndMap)
{
	for(const char *pName : {"autumn.map", "AUTUMN.MAP", "photo.png", "Photo.PNG", "autumn.mp4", "录像 (1).MP4"})
		EXPECT_TRUE(IsThemeScanCandidate(pName)) << pName;
	for(const char *pName : {"autumn.webp", "autumn.webm", "autumn.jpg", "notes.txt", "themes", ".map", ".png", ".mp4", ""})
		EXPECT_FALSE(IsThemeScanCandidate(pName)) << pName;
	EXPECT_FALSE(IsThemeScanCandidate(nullptr));
}

TEST(ThemeScan, Mp4SelectionRequiresVideoPlaybackAndAFile)
{
	EXPECT_FALSE(IsSelectableThemeFile("folder.mp4", true, false));
#if defined(CONF_VIDEORECORDER)
	EXPECT_TRUE(IsSelectableThemeFile("clip.MP4", false, false));
#else
	EXPECT_FALSE(IsSelectableThemeFile("clip.MP4", false, false));
#endif
}

TEST(ThemeScan, BundledCoverImagesAreNotSelectableThemes)
{
	EXPECT_FALSE(IsSelectableThemeFile("autumn.png", false, true));
	EXPECT_FALSE(IsSelectableThemeFile("rand.png", false, true));
	EXPECT_TRUE(IsSelectableThemeFile("autumn.map", false, true));
	EXPECT_TRUE(IsSelectableThemeFile("autumn_day.map", false, true));
	EXPECT_TRUE(IsSelectableThemeFile("photo.png", false, false));
	EXPECT_FALSE(IsSelectableThemeFile("folder.png", true, false));
}

TEST(ThemeScan, BundledCoverDoesNotProduceAThemeEntry)
{
	CThemeFileScanner EntriesScan;
	const auto &Entries = EntriesScan.Entries();
	EntriesScan.Add("autumn.png", false, true);
	EntriesScan.Add("rand.png", false, true);
	EntriesScan.Add("autumn_day.map", false, true);
	ASSERT_EQ(Entries.size(), 1u);
	EXPECT_EQ(Entries[0].m_Name, "autumn");
	EXPECT_EQ(Entries[0].m_FileType, EThemeFileType::MAP);
	EXPECT_TRUE(Entries[0].m_IsBundled);
	EXPECT_EQ(Entries[0].m_DayFile, "autumn_day.map");
	EXPECT_EQ(Entries[0].m_IconPath, "themes/autumn.png");
}

TEST(ThemeScan, UserDirectoryImagesRemainSelectableThemes)
{
	CThemeFileScanner EntriesScan;
	const auto &Entries = EntriesScan.Entries();
	EntriesScan.Add("photo.png", false, false);
	ASSERT_EQ(Entries.size(), 1u);
	EXPECT_EQ(Entries[0].m_Name, "photo");
	EXPECT_EQ(Entries[0].m_FileType, EThemeFileType::PNG);
	EXPECT_FALSE(Entries[0].m_IsBundled);
	EXPECT_EQ(Entries[0].m_AnyFile, "photo.png");
}

TEST(ThemeScan, RandomSelectionOnlyUsesScannedThemes)
{
	EXPECT_EQ(SelectRandomThemeIndex(0, 4, 0), SIZE_MAX);
	EXPECT_EQ(SelectRandomThemeIndex(4, 4, 0), SIZE_MAX);
	EXPECT_EQ(SelectRandomThemeIndex(3, 4, 123), SIZE_MAX);
	EXPECT_EQ(SelectRandomThemeIndex(5, 4, 0), 4u);
	EXPECT_EQ(SelectRandomThemeIndex(5, 4, 999), 4u);
	EXPECT_EQ(SelectRandomThemeIndex(7, 4, 0), 4u);
	EXPECT_EQ(SelectRandomThemeIndex(7, 4, 1), 5u);
	EXPECT_EQ(SelectRandomThemeIndex(7, 4, 2), 6u);
	EXPECT_EQ(SelectRandomThemeIndex(7, 4, 3), 4u);
	EXPECT_EQ(SelectRandomThemeIndex(2, 0, 0), 0u);
	EXPECT_EQ(SelectRandomThemeIndex(2, 0, 1), 1u);
}

TEST(ThemeScan, CandidatePathBuilding)
{
	EXPECT_EQ(BuildThemeCandidatePath("themes/autumn_night", ".map"), "themes/autumn_night.map");
	EXPECT_EQ(BuildThemeCandidatePath("themes/jungle_day", ".png"), "themes/jungle_day.png");
}

TEST(ThemeScan, IconPathMapping)
{
	EXPECT_EQ(ThemeIconPathFromName(""), "themes/none.png");
	EXPECT_EQ(ThemeIconPathFromName("auto"), "themes/auto.png");
	EXPECT_EQ(ThemeIconPathFromName("auto_day"), "themes/auto.png");
	EXPECT_EQ(ThemeIconPathFromName("rand"), "themes/rand.png");
	EXPECT_EQ(ThemeIconPathFromName("autumn.map"), "themes/autumn.png");
	EXPECT_EQ(ThemeIconPathFromName("autumn_day.map"), "themes/autumn.png");
	EXPECT_EQ(ThemeIconPathFromName("autumn_night.map"), "themes/autumn.png");
	EXPECT_EQ(ThemeIconPathFromName("autumn.png"), "themes/autumn.png");
	EXPECT_EQ(ThemeIconPathFromName("AUTUMN.PNG"), "themes/AUTUMN.PNG");
	EXPECT_EQ(ThemeIconPathFromName("autumn_day.png"), "themes/autumn_day.png");
}

TEST(ThemeScan, ReservedBuiltinNamesAreNotSelectableFiles)
{
	CThemeFileScanner EntriesScan;
	const auto &Entries = EntriesScan.Entries();
	for(const char *pName : {"none.png", "auto.png", "auto_day.png", "rand.png", "autumn.png"})
		EntriesScan.Add(pName, false);
	// 内置项名称保留给功能主题，同名 png 不能成为独立背景。
	ASSERT_EQ(Entries.size(), 1u);
	EXPECT_EQ(Entries[0].m_Name, "autumn");
	EXPECT_EQ(Entries[0].m_FileType, EThemeFileType::PNG);
	EXPECT_EQ(Entries[0].m_IconPath, "themes/autumn.png");
}

TEST(ThemeScan, DayNightMapVariantsMergeIntoOneEntry)
{
	CThemeFileScanner EntriesScan;
	const auto &Entries = EntriesScan.Entries();
	EntriesScan.Add("autumn_night.map", false);
	EntriesScan.Add("autumn_day.map", false);
	ASSERT_EQ(Entries.size(), 1u);
	const auto &Entry = Entries[0];
	EXPECT_EQ(Entry.m_Name, "autumn");
	EXPECT_EQ(Entry.m_FileType, EThemeFileType::MAP);
	EXPECT_TRUE(Entry.m_HasDay);
	EXPECT_TRUE(Entry.m_HasNight);
	EXPECT_TRUE(Entry.m_AnyFile.empty());
	EXPECT_EQ(Entry.m_DayFile, "autumn_day.map");
	EXPECT_EQ(Entry.m_NightFile, "autumn_night.map");
	EXPECT_EQ(ResolveThemeEntryFile(Entry, true), "autumn_day.map");
	EXPECT_EQ(ResolveThemeEntryFile(Entry, false), "autumn_night.map");
}

TEST(ThemeScan, MapAndImageWithSameBaseStaySeparate)
{
	CThemeFileScanner EntriesScan;
	const auto &Entries = EntriesScan.Entries();
	EntriesScan.Add("autumn_day.map", false);
	EntriesScan.Add("autumn.png", false);
	ASSERT_EQ(Entries.size(), 2u);
	EXPECT_EQ(Entries[0].m_Name, "autumn");
	EXPECT_EQ(Entries[0].m_FileType, EThemeFileType::MAP);
	EXPECT_EQ(Entries[1].m_Name, "autumn");
	EXPECT_EQ(Entries[1].m_FileType, EThemeFileType::PNG);
}

TEST(ThemeScan, NonDayNightFileServesBothTimes)
{
	CThemeFileScanner EntriesScan;
	const auto &Entries = EntriesScan.Entries();
	EntriesScan.Add("autumn.map", false);
	ASSERT_EQ(Entries.size(), 1u);
	EXPECT_EQ(Entries[0].m_AnyFile, "autumn.map");
	EXPECT_EQ(ResolveThemeEntryFile(Entries[0], true), "autumn.map");
	EXPECT_EQ(ResolveThemeEntryFile(Entries[0], false), "autumn.map");
}

TEST(ThemeScan, SingleVariantFallsBackToOtherTime)
{
	CThemeFileScanner EntriesScan;
	const auto &Entries = EntriesScan.Entries();
	EntriesScan.Add("winter_day.map", false);
	ASSERT_EQ(Entries.size(), 1u);
	EXPECT_EQ(ResolveThemeEntryFile(Entries[0], false), "winter_day.map");
}

TEST(ThemeScan, DuplicateFilesAcrossStoragePathsProduceOneEntry)
{
	CThemeFileScanner EntriesScan;
	const auto &Entries = EntriesScan.Entries();
	EntriesScan.Add("autumn_day.map", false);
	EntriesScan.Add("autumn_day.map", false);
	EntriesScan.Add("autumn.png", false);
	EntriesScan.Add("autumn.png", false);
	ASSERT_EQ(Entries.size(), 2u);
	EXPECT_EQ(Entries[0].m_FileType, EThemeFileType::MAP);
	EXPECT_EQ(Entries[1].m_FileType, EThemeFileType::PNG);
}

TEST(ThemeScan, UnsupportedThemeFormatsAndDirectoriesAreIgnored)
{
	CThemeFileScanner EntriesScan;
	const auto &Entries = EntriesScan.Entries();
	EntriesScan.Add("autumn.webp", false);
	EntriesScan.Add("autumn.webm", false);
	EntriesScan.Add("notes.txt", false);
	EntriesScan.Add("folder.map", true);
	EntriesScan.Add(nullptr, false);
	EXPECT_TRUE(Entries.empty());
}

TEST(ThemeScan, DiscoveryPreservesCaseAndImagePreviewPath)
{
	CThemeFileScanner EntriesScan;
	const auto &Entries = EntriesScan.Entries();
	EntriesScan.Add("Desert_DAY.MAP", false);
	EntriesScan.Add("Photo.PNG", false);
	ASSERT_EQ(Entries.size(), 2u);
	EXPECT_EQ(Entries[0].m_Name, "Desert");
	EXPECT_EQ(Entries[0].m_FileType, EThemeFileType::MAP);
	EXPECT_EQ(Entries[1].m_Name, "Photo");
	EXPECT_EQ(Entries[1].m_FileType, EThemeFileType::PNG);
	EXPECT_EQ(Entries[1].m_IconPath, "themes/Photo.PNG");
}

TEST(ThemeScan, FreshScanOnlyContainsRemainingFiles)
{
	CThemeFileScanner BeforeScan;
	const auto &Before = BeforeScan.Entries();
	BeforeScan.Add("autumn_day.map", false);
	BeforeScan.Add("autumn.png", false);
	CThemeFileScanner RefreshedScan;
	const auto &Refreshed = RefreshedScan.Entries();
	RefreshedScan.Add("autumn.png", false);
	ASSERT_EQ(Refreshed.size(), 1u);
	EXPECT_EQ(Refreshed[0].m_Name, "autumn");
	EXPECT_EQ(Refreshed[0].m_FileType, EThemeFileType::PNG);
	EXPECT_EQ(Before.size(), 2u);
}

TEST(ThemeScan, DisplayNamesUseBuiltinLabelsAndCapitalizedBaseNames)
{
	EXPECT_EQ(ThemeDisplayName(""), "None");
	EXPECT_EQ(ThemeDisplayName("auto"), "Seasons");
	EXPECT_EQ(ThemeDisplayName("auto_day"), "Seasons Day");
	EXPECT_EQ(ThemeDisplayName("rand"), "Random");
	EXPECT_EQ(ThemeDisplayName("autumn"), "Autumn");
	EXPECT_EQ(ThemeDisplayName("desert"), "Desert");
	EXPECT_EQ(ThemeDisplayName("My (theme)"), "My (theme)");
	EXPECT_EQ(ThemeDisplayName("中文主题"), "中文主题");
}

TEST(ThemeScan, DisplayNamesKeepExtensionsForUserThemesOnly)
{
	EXPECT_EQ(ThemeDisplayName("autumn", false, EThemeFileType::MAP), "Autumn.map");
	EXPECT_EQ(ThemeDisplayName("autumn", false, EThemeFileType::PNG), "Autumn.png");
	EXPECT_EQ(ThemeDisplayName("autumn", false, EThemeFileType::MP4), "Autumn.mp4");
	EXPECT_EQ(ThemeDisplayName("autumn", true, EThemeFileType::MP4), "Autumn.mp4");
	EXPECT_EQ(ThemeDisplayName("autumn", true, EThemeFileType::MAP), "Autumn");
	EXPECT_EQ(ThemeDisplayName("autumn", true, EThemeFileType::PNG), "Autumn");
	EXPECT_EQ(ThemeDisplayName("", true, EThemeFileType::MAP), "None");
	EXPECT_EQ(ThemeDisplayName("auto", true, EThemeFileType::MAP), "Seasons");
}

TEST(ThemeScan, EntryMatchesLegacyFileNamesAndBaseName)
{
	const SThemeFileEntry Entry{"autumn", EThemeFileType::MAP, true, true, "", "autumn_day.map", "autumn_night.map", "themes/autumn.png"};
	EXPECT_TRUE(ThemeEntryMatchesSelection(Entry.m_Name.c_str(), Entry.m_AnyFile.c_str(), Entry.m_DayFile.c_str(), Entry.m_NightFile.c_str(), "autumn"));
	EXPECT_TRUE(ThemeEntryMatchesSelection(Entry.m_Name.c_str(), Entry.m_AnyFile.c_str(), Entry.m_DayFile.c_str(), Entry.m_NightFile.c_str(), "autumn_day.map"));
	EXPECT_TRUE(ThemeEntryMatchesSelection(Entry.m_Name.c_str(), Entry.m_AnyFile.c_str(), Entry.m_DayFile.c_str(), Entry.m_NightFile.c_str(), "autumn_night.map"));
	EXPECT_FALSE(ThemeEntryMatchesSelection(Entry.m_Name.c_str(), Entry.m_AnyFile.c_str(), Entry.m_DayFile.c_str(), Entry.m_NightFile.c_str(), "autumn.png"));
	EXPECT_FALSE(ThemeEntryMatchesSelection(Entry.m_Name.c_str(), Entry.m_AnyFile.c_str(), Entry.m_DayFile.c_str(), Entry.m_NightFile.c_str(), nullptr));
}

TEST(ThemeScan, SelectionNameSeparatesSameBaseMapAndImage)
{
	EXPECT_TRUE(ThemeEntryMatchesSelection("foo", "", "foo_day.map", "foo_night.map", "foo.map", "foo.map"));
	EXPECT_FALSE(ThemeEntryMatchesSelection("foo", "", "foo_day.map", "foo_night.map", "foo.png", "foo.map"));
	EXPECT_TRUE(ThemeEntryMatchesSelection("foo", "foo.png", "", "", "foo.png", "foo.png"));
	EXPECT_TRUE(ThemeEntryMatchesSelection("foo", "foo.png", "", "", "foo", nullptr));
}

TEST(ThemeScan, SeasonsUsesDayFileAndSeasonsDayFollowsLocalTime)
{
	EXPECT_TRUE(ThemeUsesDaytimeFile("auto", 22));
	EXPECT_TRUE(ThemeUsesDaytimeFile("auto", 2));
	EXPECT_FALSE(ThemeUsesDaytimeFile("auto_day", 22));
	EXPECT_TRUE(ThemeUsesDaytimeFile("auto_day", 12));
	EXPECT_FALSE(ThemeUsesDaytimeFile("autumn", 22));
	EXPECT_TRUE(ThemeUsesDaytimeFile("autumn", 12));
	EXPECT_FALSE(ThemeUsesDaytimeFile(nullptr, 22));
}

TEST(ThemeScan, ExplicitSelectionKeepsTheChosenFileInEitherTimeOfDay)
{
	for(bool IsDaytime : {false, true})
	{
		SCOPED_TRACE(IsDaytime);
		for(const char *pName : {"", "auto", "auto_day", "rand", "autumn_day.map", "autumn_night.map", "autumn.png", "autumn.mp4"})
			EXPECT_EQ(ResolveThemeSelectionMatch(pName, pName, IsDaytime), EThemeSelectionMatch::EXACT) << pName;
		EXPECT_EQ(ResolveThemeSelectionMatch("autumn_day.map", "autumn_night.map", IsDaytime), EThemeSelectionMatch::NONE);
		EXPECT_EQ(ResolveThemeSelectionMatch("autumn.map", "autumn.png", IsDaytime), EThemeSelectionMatch::NONE);
		EXPECT_EQ(ResolveThemeSelectionMatch("autumn.png", "autumn.mp4", IsDaytime), EThemeSelectionMatch::NONE);
	}
}

TEST(ThemeScan, LegacyBaseNamePrefersCurrentTimeThenBaseThenOtherTime)
{
	EXPECT_EQ(ResolveThemeSelectionMatch("autumn_day.map", "autumn", true), EThemeSelectionMatch::PREFERRED_TIME);
	EXPECT_EQ(ResolveThemeSelectionMatch("autumn_night.map", "autumn", false), EThemeSelectionMatch::PREFERRED_TIME);
	EXPECT_EQ(ResolveThemeSelectionMatch("autumn.map", "autumn", true), EThemeSelectionMatch::ANY_TIME);
	EXPECT_EQ(ResolveThemeSelectionMatch("autumn_night.map", "autumn", true), EThemeSelectionMatch::OTHER_TIME);
	EXPECT_EQ(ResolveThemeSelectionMatch("autumn_day.map", "autumn", false), EThemeSelectionMatch::OTHER_TIME);
	EXPECT_EQ(ResolveThemeSelectionMatch("Desert_DAY.MAP", "Desert", true), EThemeSelectionMatch::PREFERRED_TIME);
	EXPECT_EQ(ResolveThemeSelectionMatch("foo_day_day.map", "foo_day", true), EThemeSelectionMatch::PREFERRED_TIME);
	EXPECT_EQ(ResolveThemeSelectionMatch("foo_day.map", "foo_day", true), EThemeSelectionMatch::ANY_TIME);
	EXPECT_GT(EThemeSelectionMatch::EXACT, EThemeSelectionMatch::PREFERRED_TIME);
	EXPECT_GT(EThemeSelectionMatch::PREFERRED_TIME, EThemeSelectionMatch::ANY_TIME);
	EXPECT_GT(EThemeSelectionMatch::ANY_TIME, EThemeSelectionMatch::OTHER_TIME);
	EXPECT_GT(EThemeSelectionMatch::OTHER_TIME, EThemeSelectionMatch::NONE);
}

TEST(ThemeScan, LegacyBaseNameDoesNotSelectUnrelatedOrPreviewFiles)
{
	EXPECT_EQ(ResolveThemeSelectionMatch("autumn.png", "autumn", true), EThemeSelectionMatch::NONE);
	EXPECT_EQ(ResolveThemeSelectionMatch("autumn.mp4", "autumn", true), EThemeSelectionMatch::NONE);
	EXPECT_EQ(ResolveThemeSelectionMatch("autumn_festival.map", "autumn", true), EThemeSelectionMatch::NONE);
	EXPECT_EQ(ResolveThemeSelectionMatch("winter_day.map", "autumn", true), EThemeSelectionMatch::NONE);
	EXPECT_EQ(ResolveThemeSelectionMatch("autumn_day.map", "", true), EThemeSelectionMatch::NONE);
}
