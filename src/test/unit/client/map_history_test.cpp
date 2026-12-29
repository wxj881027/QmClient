// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include <game/client/components/qmclient/browser_filter.h>
#include <game/client/components/qmclient/browser_filter_presets.h>
#include <game/client/components/qmclient/map_history_ui.h>
#include <game/client/components/qmclient/map_vote_difficulty.h>
#include <game/client/components/tclient/map_history.h>

#include <gtest/gtest.h>

#include <limits>

using namespace QmMapHistory;

TEST(MapHistoryUi, WorkspaceChromeScalesWithAvailableHeightWithinReadableBounds)
{
	const QmMapHistoryUi::SWorkspaceMetrics Compact = QmMapHistoryUi::WorkspaceMetrics(320.0f);
	const QmMapHistoryUi::SWorkspaceMetrics Standard = QmMapHistoryUi::WorkspaceMetrics(520.0f);
	const QmMapHistoryUi::SWorkspaceMetrics Tall = QmMapHistoryUi::WorkspaceMetrics(900.0f);

	// 页签高度固定取设置页胶囊页签那一档 token：收藏地图页与统计数据页顶部同一种页签，
	// 不随窗口高度浮出一个 22~28 之间的高度。
	EXPECT_FLOAT_EQ(Compact.m_TabHeight, ui_token::settings::TAB_HEIGHT);
	EXPECT_FLOAT_EQ(Standard.m_TabHeight, ui_token::settings::TAB_HEIGHT);
	EXPECT_FLOAT_EQ(Tall.m_TabHeight, ui_token::settings::TAB_HEIGHT);
	// 外缩并入 MainView 的全局安全区：工作区不再自缩一圈，左右边距与服务器列表面板同线。
	EXPECT_FLOAT_EQ(Compact.m_OuterMargin, 0.0f);
	EXPECT_FLOAT_EQ(Tall.m_OuterMargin, 0.0f);
	EXPECT_LT(Compact.m_HeaderHeight, Standard.m_HeaderHeight);
	EXPECT_LT(Standard.m_HeaderHeight, Tall.m_HeaderHeight);
	EXPECT_GE(Compact.m_HeaderHeight, 26.0f);
	EXPECT_LE(Tall.m_HeaderHeight, 32.0f);
}

TEST(MapHistoryUi, CardHeightFillsHistoryPanelWithWholeRows)
{
	EXPECT_EQ(QmMapHistoryUi::VisibleCardRows(116.0f), 2);
	EXPECT_FLOAT_EQ(QmMapHistoryUi::CardRowHeight(116.0f), 58.0f);
	EXPECT_EQ(QmMapHistoryUi::VisibleCardRows(409.4f), 7);
	EXPECT_FLOAT_EQ(QmMapHistoryUi::CardRowHeight(409.4f), 409.4f / 7.0f);
	EXPECT_EQ(QmMapHistoryUi::VisibleCardRows(1001.0f), 14);
	EXPECT_FLOAT_EQ(QmMapHistoryUi::CardRowHeight(1001.0f), 1001.0f / 14.0f);
}

TEST(MapHistoryUi, ResponsiveGridPreservesCompactCardAspect)
{
	EXPECT_EQ(QmMapHistoryUi::GridColumns(224.0f, 60.0f), 1);
	EXPECT_EQ(QmMapHistoryUi::GridColumns(450.0f, 60.0f), 2);
	EXPECT_EQ(QmMapHistoryUi::GridColumns(675.0f, 60.0f), 3);
	EXPECT_EQ(QmMapHistoryUi::GridColumns(900.0f, 60.0f), 4);
	EXPECT_EQ(QmMapHistoryUi::GridColumns(900.0f, 72.0f), 3);
	EXPECT_EQ(QmMapHistoryUi::GridColumns(2000.0f, 60.0f), 8);
	EXPECT_EQ(QmMapHistoryUi::GridColumns(4050.0f, 72.0f), 15);
}

TEST(MapHistoryUi, NarrowControlsStackRelativeToControlHeight)
{
	EXPECT_TRUE(QmMapHistoryUi::StackControls(549.0f, 22.0f));
	EXPECT_FALSE(QmMapHistoryUi::StackControls(550.0f, 22.0f));
}

TEST(MapHistory, RepeatedVisitsAggregateByStableMapId)
{
	CMapHistory History;
	SMapHistoryRecord &First = History.RecordVisit("Kobra", "sha256:a", 100, "2026-07-01");
	First.m_DeathCount = 3;
	History.UpdatePlayTime("sha256:a", 12000);
	History.MarkFinished("sha256:a", 10000, 15000);

	SMapHistoryRecord &Second = History.RecordVisit("Kobra", "sha256:a", 200, "2026-07-02");
	EXPECT_EQ(History.Size(), 1u);
	EXPECT_EQ(&First, &Second);
	EXPECT_EQ(Second.m_LastEnteredAt, 200);
	EXPECT_EQ(Second.m_LastPlayedDate, "2026-07-02");
	EXPECT_EQ(Second.m_DeathCount, 3);
	EXPECT_FALSE(Second.m_Finished);
	EXPECT_EQ(Second.m_FinishTimeMs, 0);
}

TEST(MapHistory, LimitEvictsOldFinishedBeforeUnfinished)
{
	CMapHistory History;
	History.RecordVisit("Finished old", "finished-old", 10, "2026-07-01");
	History.MarkFinished("finished-old", 1000, 1000);
	History.RecordVisit("Unfinished old", "unfinished-old", 20, "2026-07-01");
	History.RecordVisit("Finished new", "finished-new", 30, "2026-07-01");
	History.MarkFinished("finished-new", 1000, 1000);

	History.ApplyLimit(2);
	EXPECT_EQ(History.Find("finished-old"), nullptr);
	EXPECT_NE(History.Find("unfinished-old"), nullptr);
	EXPECT_NE(History.Find("finished-new"), nullptr);

	History.ApplyLimit(1);
	EXPECT_EQ(History.Find("finished-new"), nullptr);
	EXPECT_NE(History.Find("unfinished-old"), nullptr);
}

TEST(MapHistory, DeathsAndFinishUpdateCurrentRecord)
{
	CMapHistory History;
	History.RecordVisit("A", "id-a", 100, "2026-07-01");
	EXPECT_TRUE(History.AddDeath("id-a"));
	EXPECT_TRUE(History.AddDeath("id-a", 2));
	EXPECT_TRUE(History.MarkFinished("id-a", 98765, 100000));

	const SMapHistoryRecord *pRecord = History.Find("id-a");
	ASSERT_NE(pRecord, nullptr);
	EXPECT_EQ(pRecord->m_DeathCount, 3);
	EXPECT_TRUE(pRecord->m_Finished);
	EXPECT_EQ(pRecord->m_FinishTimeMs, 98765);
	EXPECT_EQ(pRecord->m_PlayTimeMs, 100000);
}

TEST(MapHistory, DeathCountSaturatesInsteadOfOverflowing)
{
	CMapHistory History;
	History.RecordVisit("A", "id-a", 100, "2026-07-01");
	EXPECT_TRUE(History.AddDeath("id-a", std::numeric_limits<int>::max()));
	EXPECT_TRUE(History.AddDeath("id-a"));

	const SMapHistoryRecord *pRecord = History.Find("id-a");
	ASSERT_NE(pRecord, nullptr);
	EXPECT_EQ(pRecord->m_DeathCount, std::numeric_limits<int>::max());
}

TEST(MapHistory, JsonRoundTripPreservesRecords)
{
	CMapHistory History;
	History.RecordVisit("A", "id-a", 100, "2026-07-01");
	History.AddDeath("id-a", 4);
	History.UpdatePlayTime("id-a", 7000);
	History.RecordVisit("B", "id-b", 200, "2026-07-02");
	History.MarkFinished("id-b", 60000, 80000);

	const std::string Json = History.ToJson();
	CMapHistory Loaded;
	char aErr[128];
	ASSERT_TRUE(Loaded.FromJson(Json, aErr, sizeof(aErr))) << aErr;
	EXPECT_EQ(Loaded.Size(), 2u);
	const SMapHistoryRecord *pA = Loaded.Find("id-a");
	ASSERT_NE(pA, nullptr);
	EXPECT_FALSE(pA->m_Finished);
	EXPECT_EQ(pA->m_DeathCount, 4);
	EXPECT_EQ(pA->m_PlayTimeMs, 7000);
	const SMapHistoryRecord *pB = Loaded.Find("id-b");
	ASSERT_NE(pB, nullptr);
	EXPECT_TRUE(pB->m_Finished);
	EXPECT_EQ(pB->m_FinishTimeMs, 60000);
}

TEST(MapHistory, FromJsonToleratesMissingFieldsAndRejectsMalformed)
{
	const char *pJson = R"({
		"entries": [
			{"map_name":"Legacy","last_entered":123,"deaths":-5,"finished":false,"finish_time_ms":777},
			{"map_id":"missing-name","last_entered":456},
			{"map_name":"Huge","map_id":"huge","deaths":999999999999},
			{"map_name":"Done","map_id":"done","finished":true,"finish_time_ms":5000}
		]
	})";
	CMapHistory History;
	char aErr[128];
	ASSERT_TRUE(History.FromJson(pJson, aErr, sizeof(aErr))) << aErr;
	EXPECT_NE(History.Find("Legacy"), nullptr);
	EXPECT_EQ(History.Find("missing-name"), nullptr);
	const SMapHistoryRecord *pLegacy = History.Find("Legacy");
	ASSERT_NE(pLegacy, nullptr);
	EXPECT_EQ(pLegacy->m_DeathCount, 0);
	EXPECT_EQ(pLegacy->m_FinishTimeMs, 0);
	const SMapHistoryRecord *pHuge = History.Find("huge");
	ASSERT_NE(pHuge, nullptr);
	EXPECT_EQ(pHuge->m_DeathCount, std::numeric_limits<int>::max());

	CMapHistory Kept;
	Kept.RecordVisit("Keep", "keep", 1, "2026-07-01");
	EXPECT_FALSE(Kept.FromJson("{\"entries\":[", aErr, sizeof(aErr)));
	EXPECT_NE(Kept.Find("keep"), nullptr);
}

TEST(MapHistory, SortedFiltersUnfinishedAndRecent)
{
	CMapHistory History;
	History.RecordVisit("Finished", "finished", 300, "2026-07-03");
	History.MarkFinished("finished", 1000, 1000);
	History.RecordVisit("Unfinished old", "unfinished-old", 100, "2026-07-01");
	History.RecordVisit("Unfinished new", "unfinished-new", 200, "2026-07-02");

	const std::vector<SMapHistoryRecord> Unfinished = History.Sorted(EMapHistoryFilter::UNFINISHED);
	ASSERT_EQ(Unfinished.size(), 2u);
	EXPECT_EQ(Unfinished[0].m_MapId, "unfinished-new");
	EXPECT_EQ(Unfinished[1].m_MapId, "unfinished-old");

	const std::vector<SMapHistoryRecord> Recent = History.Sorted(EMapHistoryFilter::RECENT);
	ASSERT_EQ(Recent.size(), 3u);
	EXPECT_EQ(Recent[0].m_MapId, "finished");
	EXPECT_EQ(Recent[1].m_MapId, "unfinished-new");
	EXPECT_EQ(Recent[2].m_MapId, "unfinished-old");
}

TEST(MapHistory, SortedIndicesKeepFilterAndTieOrderWithoutMovingRecords)
{
	CMapHistory History;
	History.RecordVisit("Zulu", "z", 200, "2026-09-20");
	History.RecordVisit("Old", "old", 100, "2026-09-19");
	History.RecordVisit("Alpha", "a", 200, "2026-09-20");
	History.MarkFinished("z", 1000, 1000);
	std::vector<size_t> vIndices;

	History.SortedIndices(EMapHistoryFilter::RECENT, vIndices);
	EXPECT_EQ(vIndices, (std::vector<size_t>{2, 0, 1}));
	EXPECT_EQ(History.Entries()[0].m_MapId, "z");
	History.SortedIndices(EMapHistoryFilter::UNFINISHED, vIndices);
	EXPECT_EQ(vIndices, (std::vector<size_t>{2, 1}));
	History.SortedIndices(EMapHistoryFilter::FINISHED, vIndices);
	EXPECT_EQ(vIndices, (std::vector<size_t>{0}));
}

TEST(MapHistory, SortedIndicesReuseStorageAndReadCurrentCounters)
{
	CMapHistory History;
	History.RecordVisit(std::string(128, 'a'), "a", 100, "2026-09-20");
	History.RecordVisit(std::string(128, 'b'), "b", 200, "2026-09-20");
	std::vector<size_t> vIndices;
	History.SortedIndices(EMapHistoryFilter::RECENT, vIndices);
	const size_t Capacity = vIndices.capacity();
	const size_t *pStorage = vIndices.data();
	History.AddDeath("b", 3);
	History.UpdatePlayTime("b", 42000);
	History.SortedIndices(EMapHistoryFilter::RECENT, vIndices);
	ASSERT_EQ(vIndices.size(), 2u);
	EXPECT_EQ(vIndices.data(), pStorage);
	EXPECT_EQ(vIndices.capacity(), Capacity);
	EXPECT_EQ(History.Entries()[vIndices[0]].m_DeathCount, 3);
	EXPECT_EQ(History.Entries()[vIndices[0]].m_PlayTimeMs, 42000);
}

TEST(MapHistory, SortedIndicesRebuildAfterRemovalAndClear)
{
	CMapHistory History;
	History.RecordVisit("A", "a", 100, "2026-09-20");
	History.RecordVisit("B", "b", 200, "2026-09-20");
	std::vector<size_t> vIndices;
	History.SortedIndices(EMapHistoryFilter::RECENT, vIndices);
	ASSERT_TRUE(History.Remove("a"));
	History.SortedIndices(EMapHistoryFilter::RECENT, vIndices);
	ASSERT_EQ(vIndices.size(), 1u);
	EXPECT_EQ(History.Entries()[vIndices[0]].m_MapId, "b");
	History.Clear();
	History.SortedIndices(EMapHistoryFilter::RECENT, vIndices);
	EXPECT_TRUE(vIndices.empty());
}

TEST(MapVoteDifficulty, KeepsFirstValidMatchAndCaseInsensitiveExactNames)
{
	CVoteOptionClient aOptions[5] = {};
	const char *apDescriptions[] = {
		"Alpha by author 9/5",
		"alpha by author 3/5",
		"ALPHA by other 1/5",
		"Alpha Two by author 5/5",
		"Beta by author 0/5",
	};
	for(int i = 0; i < 5; ++i)
	{
		str_copy(aOptions[i].m_aDescription, apDescriptions[i]);
		aOptions[i].m_pNext = i < 4 ? &aOptions[i + 1] : nullptr;
	}
	CQmMapVoteDifficulty Cache;
	EXPECT_EQ(Cache.Find(1, aOptions, "AlPhA"), 3);
	EXPECT_EQ(Cache.Find(1, aOptions, "Alpha Two"), 5);
	EXPECT_EQ(Cache.Find(1, aOptions, "beta"), 0);
	EXPECT_EQ(Cache.Find(1, aOptions, "Alph"), -1);
	EXPECT_EQ(Cache.Find(1, aOptions, ""), -1);
}

TEST(MapVoteDifficulty, RevisionRebuildsAfterSameCountReplacementAndClear)
{
	CVoteOptionClient Option = {};
	str_copy(Option.m_aDescription, "Map by author 2/5");
	CQmMapVoteDifficulty Cache;
	EXPECT_EQ(Cache.Find(4, &Option, "Map"), 2);
	str_copy(Option.m_aDescription, "Other by author 4/5");
	EXPECT_EQ(Cache.Find(4, &Option, "Map"), 2);
	EXPECT_EQ(Cache.Find(5, &Option, "Map"), -1);
	EXPECT_EQ(Cache.Find(5, &Option, "Other"), 4);
	EXPECT_EQ(Cache.Find(6, nullptr, "Other"), -1);
}

TEST(MapVoteDifficulty, PreservesStarParsingAndRejectsMalformedDescriptions)
{
	CQmMapVoteDifficulty Cache;
	CVoteOptionClient Option = {};
	str_copy(Option.m_aDescription, "Map BY author 00000005/5");
	EXPECT_EQ(Cache.Find(1, &Option, "Map"), 0);
	str_copy(Option.m_aDescription, "Map by author /5");
	EXPECT_EQ(Cache.Find(2, &Option, "Map"), -1);
	str_copy(Option.m_aDescription, "Map 3/5");
	EXPECT_EQ(Cache.Find(3, &Option, "Map"), -1);
	str_copy(Option.m_aDescription, "Map by author 6/5");
	EXPECT_EQ(Cache.Find(4, &Option, "Map"), -1);
	str_copy(Option.m_aDescription, "Map by author 2/5 then 4/5");
	EXPECT_EQ(Cache.Find(5, &Option, "Map"), 2);
}

TEST(MapVoteDifficulty, BrowserFilterStarChipsToggleIndependentBits)
{
	EXPECT_FALSE(QmMapVotes::MapBrowserStarSelected(0, 1));
	for(int Star = 1; Star <= 5; ++Star)
	{
		const int Mask = QmMapVotes::ToggleMapBrowserStar(0, Star);
		EXPECT_EQ(Mask, 1 << Star);
		EXPECT_TRUE(QmMapVotes::MapBrowserStarSelected(Mask, Star));
		// 再点一次同一胶囊只取消这一位，配置回到不筛选。
		EXPECT_EQ(QmMapVotes::ToggleMapBrowserStar(Mask, Star), 0);
	}

	// 难度胶囊可任意组合：筛选命中的是掩码里的星级集合，而不是单一档位。
	const int Combined = QmMapVotes::ToggleMapBrowserStar(QmMapVotes::ToggleMapBrowserStar(0, 2), 5);
	EXPECT_EQ(Combined, (1 << 2) | (1 << 5));
	EXPECT_TRUE(QmMapVotes::MapBrowserStarSelected(Combined, 2));
	EXPECT_TRUE(QmMapVotes::MapBrowserStarSelected(Combined, 5));
	EXPECT_FALSE(QmMapVotes::MapBrowserStarSelected(Combined, 3));
	EXPECT_TRUE(QmMapVotes::MatchesFilter(5, nullptr, 7, false, Combined, 0, false, false));
	EXPECT_FALSE(QmMapVotes::MatchesFilter(4, nullptr, 7, false, Combined, 0, false, false));

	// 越界星级不写进掩码，非法配置不会让界面出现无效胶囊。
	EXPECT_EQ(QmMapVotes::ToggleMapBrowserStar(1 << 3, 0), 1 << 3);
	EXPECT_EQ(QmMapVotes::ToggleMapBrowserStar(1 << 3, 6), 1 << 3);
	EXPECT_FALSE(QmMapVotes::MapBrowserStarSelected(1 << 3, 0));
	EXPECT_FALSE(QmMapVotes::MapBrowserStarSelected(1 << 3, 7));
}

TEST(MapVoteDifficulty, BrowserFilterSliderLevelsMapSixSharedTiers)
{
	EXPECT_EQ(QmMapVotes::MapBrowserCategoryLevel(0), 0);
	for(int Level = 1; Level <= 6; ++Level)
	{
		const int Mask = QmMapVotes::MapBrowserCategoryMaskForLevel(Level);
		EXPECT_EQ(Mask, 1 << (Level - 1));
		EXPECT_EQ(QmMapVotes::MapBrowserCategoryLevel(Mask), Level);
		// 滑条档位与右侧面板胶囊共用同一份类别键与位序。
		EXPECT_EQ(QmMapVotes::MapBrowserCategoryBit(QmMapVotes::s_apMapBrowserCategoryKeys[Level - 1]), Level - 1);
	}
	// 多选或侧栏专属类别都不对应单一档位，界面显示「自定义」。
	EXPECT_EQ(QmMapVotes::MapBrowserCategoryLevel((1 << 0) | (1 << 2)), -1);
	EXPECT_EQ(QmMapVotes::MapBrowserCategoryLevel(1 << 6), -1);
	EXPECT_EQ(QmMapVotes::MapBrowserCategoryMaskForLevel(-1), 0);
	EXPECT_EQ(QmMapVotes::MapBrowserCategoryMaskForLevel(7), 0);
}

TEST(MapVoteDifficulty, BrowserFilterFavoriteSwitchIsIndependent)
{
	EXPECT_TRUE(QmMapVotes::MatchesFilter(3, "Brutal", 4, false, 1 << 3, 0, true, true));
	EXPECT_FALSE(QmMapVotes::MatchesFilter(3, "Brutal", 4, false, 1 << 3, 0, true, false));
	EXPECT_TRUE(QmMapVotes::MatchesFilter(3, "Brutal", 4, false, 1 << 3, 0, false, false));
	EXPECT_FALSE(QmMapVotes::MatchesFilter(2, "Brutal", 4, false, 1 << 3, 0, true, true));
}

TEST(MapVoteDifficulty, BrowserFilterKeepsEmptyServersUnlessEmptyOnlyIsOn)
{
	// 「不筛选」档必须保留空服务器：引擎侧只在 empty_only 打开时隐藏有人的服务器，
	// 客户端列表层的二次过滤不能把默认档的空服一并滤掉。
	EXPECT_TRUE(QmMapVotes::MatchesFilter(3, "Brutal", 0, false, 0, 0, false, false));
	EXPECT_TRUE(QmMapVotes::MatchesFilter(-1, nullptr, 0, false, 0, 0, false, false));
	// 打开「只看空服」后：空服保留，有人的服务器隐藏。
	EXPECT_TRUE(QmMapVotes::MatchesFilter(3, "Brutal", 0, true, 0, 0, false, false));
	EXPECT_FALSE(QmMapVotes::MatchesFilter(3, "Brutal", 1, true, 0, 0, false, false));
	// 星级与空服条件叠加时两条都必须满足。
	EXPECT_TRUE(QmMapVotes::MatchesFilter(3, "Brutal", 0, true, 1 << 3, 0, false, false));
	EXPECT_FALSE(QmMapVotes::MatchesFilter(2, "Brutal", 0, true, 1 << 3, 0, false, false));
}

TEST(MapVoteDifficulty, BrowserFilterCategoryHidesUnresolvableServers)
{
	const int BrutalBit = QmMapVotes::MapBrowserCategoryBit("Brutal");
	ASSERT_GE(BrutalBit, 0);
	const int Mask = QmMapVotes::ToggleMapBrowserCategory(0, BrutalBit);
	// 勾选类别后只保留命中所选类别的服务器；判不出类别（Gores 的 kog 服、无目录数据）也隐藏，
	// 否则勾选单一类别时仍会混进整批未分类服务器。
	EXPECT_TRUE(QmMapVotes::MatchesFilter(-1, "Brutal", 3, false, 0, Mask, false, false));
	EXPECT_FALSE(QmMapVotes::MatchesFilter(-1, "Novice", 3, false, 0, Mask, false, false));
	EXPECT_FALSE(QmMapVotes::MatchesFilter(-1, nullptr, 3, false, 0, Mask, false, false));
	EXPECT_FALSE(QmMapVotes::MatchesFilter(-1, "", 3, false, 0, Mask, false, false));
	// 目录侧的点号写法与界面键名必须落到同一位。
	EXPECT_EQ(QmMapVotes::MapBrowserCategoryBit("DDmaX.Next"), QmMapVotes::MapBrowserCategoryBit("DDmaX Next"));
	EXPECT_GE(QmMapVotes::MapBrowserCategoryBit("DDmaX.Next"), 0);
	// 未收录类别名与越界位不改变掩码。
	EXPECT_EQ(QmMapVotes::MapBrowserCategoryBit("Unknown"), -1);
	EXPECT_EQ(QmMapVotes::ToggleMapBrowserCategory(0, -1), 0);
	EXPECT_EQ(QmMapVotes::ToggleMapBrowserCategory(0, QmMapVotes::MAP_BROWSER_CATEGORY_COUNT), 0);
	// 多次勾选累积成集合，再点一次只取消自身。
	const int Combined = QmMapVotes::ToggleMapBrowserCategory(Mask, QmMapVotes::MapBrowserCategoryBit("Fun"));
	EXPECT_TRUE(QmMapVotes::MapBrowserCategorySelected(Combined, BrutalBit));
	EXPECT_TRUE(QmMapVotes::MapBrowserCategorySelected(Combined, QmMapVotes::MapBrowserCategoryBit("Fun")));
	EXPECT_EQ(QmMapVotes::ToggleMapBrowserCategory(Combined, BrutalBit), 1 << QmMapVotes::MapBrowserCategoryBit("Fun"));
}

TEST(MapVoteDifficulty, BrowserFilterCategoryRecognizesLocalizedAndAxiomCategories)
{
	const int DummyBit = QmMapVotes::MapBrowserCategoryBit("Dummy");
	ASSERT_GE(DummyBit, 0);
	const int DummyMask = QmMapVotes::ToggleMapBrowserCategory(0, DummyBit);
	// Axiom 公告与中文来源写中文类别名，必须落到与英文规范键相同的位。
	EXPECT_EQ(QmMapVotes::MapBrowserCategoryBit("分身"), DummyBit);
	EXPECT_EQ(QmMapVotes::MapBrowserCategoryBit("困难"), QmMapVotes::MapBrowserCategoryBit("Brutal"));
	EXPECT_EQ(QmMapVotes::MapBrowserCategoryBit("疯狂"), QmMapVotes::MapBrowserCategoryBit("Insane"));
	EXPECT_EQ(QmMapVotes::MapBrowserCategoryBit("普通"), QmMapVotes::MapBrowserCategoryBit("Novice"));
	EXPECT_EQ(QmMapVotes::MapBrowserCategoryBit("简单"), QmMapVotes::MapBrowserCategoryBit("Novice"));
	EXPECT_EQ(QmMapVotes::MapBrowserCategoryBit("中阶"), QmMapVotes::MapBrowserCategoryBit("Moderate"));
	EXPECT_EQ(QmMapVotes::MapBrowserCategoryBit("高阶"), QmMapVotes::MapBrowserCategoryBit("Brutal"));
	EXPECT_EQ(QmMapVotes::MapBrowserCategoryBit("单人"), QmMapVotes::MapBrowserCategoryBit("Solo"));
	EXPECT_EQ(QmMapVotes::MapBrowserCategoryBit("古典.中阶"), QmMapVotes::MapBrowserCategoryBit("DDmaX"));
	// Axiom 英文类别键按整词匹配，Moderate 不会被 Mod 之类的子串误判。
	EXPECT_EQ(QmMapVotes::MapBrowserCategoryBit("Hard"), QmMapVotes::MapBrowserCategoryBit("Brutal"));
	EXPECT_EQ(QmMapVotes::MapBrowserCategoryBit("Main"), QmMapVotes::MapBrowserCategoryBit("Novice"));
	EXPECT_EQ(QmMapVotes::MapBrowserCategoryBit("Moderate"), QmMapVotes::MapBrowserCategoryBit("Moderate"));
	// Axiom Gores 的 Extreme/Train/Mod 有独立档位，与 DDNet 档位并列可选。
	EXPECT_EQ(QmMapVotes::MapBrowserCategoryBit("极限"), QmMapVotes::MapBrowserCategoryBit("Extreme"));
	EXPECT_EQ(QmMapVotes::MapBrowserCategoryBit("训练"), QmMapVotes::MapBrowserCategoryBit("Train"));
	EXPECT_EQ(QmMapVotes::MapBrowserCategoryBit("模组"), QmMapVotes::MapBrowserCategoryBit("Mod"));
	EXPECT_GE(QmMapVotes::MapBrowserCategoryBit("Extreme"), 0);
	EXPECT_GE(QmMapVotes::MapBrowserCategoryBit("Train"), 0);
	EXPECT_GE(QmMapVotes::MapBrowserCategoryBit("Mod"), 0);
	// 只选分身时，Axiom 的中文类别（困难/普通/疯狂）不再漏进列表。
	EXPECT_TRUE(QmMapVotes::MatchesFilter(-1, "分身", 3, false, 0, DummyMask, false, false));
	EXPECT_FALSE(QmMapVotes::MatchesFilter(-1, "困难", 3, false, 0, DummyMask, false, false));
	EXPECT_FALSE(QmMapVotes::MatchesFilter(-1, "普通", 3, false, 0, DummyMask, false, false));
	EXPECT_FALSE(QmMapVotes::MatchesFilter(-1, "疯狂", 3, false, 0, DummyMask, false, false));
	EXPECT_FALSE(QmMapVotes::MatchesFilter(-1, "Hard", 3, false, 0, DummyMask, false, false));
	// 选 Axiom 独立档位时只保留该档位的服务器。
	const int ExtremeMask = QmMapVotes::ToggleMapBrowserCategory(0, QmMapVotes::MapBrowserCategoryBit("Extreme"));
	EXPECT_TRUE(QmMapVotes::MatchesFilter(-1, "极限", 3, false, 0, ExtremeMask, false, false));
	EXPECT_TRUE(QmMapVotes::MatchesFilter(-1, "Extreme", 3, false, 0, ExtremeMask, false, false));
	EXPECT_FALSE(QmMapVotes::MatchesFilter(-1, "分身", 3, false, 0, ExtremeMask, false, false));
	EXPECT_FALSE(QmMapVotes::MatchesFilter(-1, "训练", 3, false, 0, ExtremeMask, false, false));
	// 未收录类别仍判不出。
	EXPECT_EQ(QmMapVotes::MapBrowserCategoryBit("极限竞速2"), -1);
}

TEST(BrowserFilter, TriStateFillersUseIncludeAndExcludeMasks)
{
	using namespace QmServerFilter;
	SBoolFacts Facts;
	Facts.m_aValue[BOOL_HAS_PLAYERS] = true;
	Facts.m_aValue[BOOL_NOT_FULL] = true;
	Facts.m_aValue[BOOL_HAS_FRIENDS] = false;
	Facts.m_aValue[BOOL_EMPTY_ONLY] = false;

	int States[BOOL_COUNT] = {};
	EXPECT_TRUE(MatchesBoolFilters(States, Facts));

	States[BOOL_HAS_PLAYERS] = TRI_INCLUDE;
	EXPECT_TRUE(MatchesBoolFilters(States, Facts));
	States[BOOL_HAS_PLAYERS] = TRI_EXCLUDE;
	EXPECT_FALSE(MatchesBoolFilters(States, Facts));
	States[BOOL_HAS_PLAYERS] = TRI_OFF;
	States[BOOL_HAS_FRIENDS] = TRI_EXCLUDE;
	EXPECT_TRUE(MatchesBoolFilters(States, Facts));
	Facts.m_aValue[BOOL_HAS_FRIENDS] = true;
	EXPECT_FALSE(MatchesBoolFilters(States, Facts));

	// 左键在包含/未选间切换，右键切排除；排除态左键先回到未选，再次左键才包含。
	EXPECT_EQ(NextTriState(TRI_OFF, false), TRI_INCLUDE);
	EXPECT_EQ(NextTriState(TRI_INCLUDE, false), TRI_OFF);
	EXPECT_EQ(NextTriState(TRI_EXCLUDE, false), TRI_OFF);
	EXPECT_EQ(NextTriState(TRI_OFF, true), TRI_EXCLUDE);
	EXPECT_EQ(NextTriState(TRI_INCLUDE, true), TRI_EXCLUDE);
	EXPECT_EQ(NextTriState(TRI_EXCLUDE, true), TRI_OFF);

	bool Included = true;
	int ExcludeMask = 0;
	ApplyTriState(Included, ExcludeMask, BOOL_NO_PASSWORD, TRI_EXCLUDE);
	EXPECT_FALSE(Included);
	EXPECT_NE(ExcludeMask & (1 << BOOL_NO_PASSWORD), 0);
	EXPECT_EQ(ResolveTriState(Included, ExcludeMask, BOOL_NO_PASSWORD), TRI_EXCLUDE);
	ApplyTriState(Included, ExcludeMask, BOOL_NO_PASSWORD, TRI_INCLUDE);
	EXPECT_TRUE(Included);
	EXPECT_EQ(ExcludeMask & (1 << BOOL_NO_PASSWORD), 0);
}

TEST(BrowserFilter, ExcludeMasksFilterStarsAndCategoriesWithoutHidingUnknownOnExcludeOnly)
{
	using namespace QmMapVotes;
	const int DummyBit = MapBrowserCategoryBit("Dummy");
	const int BrutalBit = MapBrowserCategoryBit("Brutal");
	ASSERT_GE(DummyBit, 0);
	ASSERT_GE(BrutalBit, 0);
	const int DummyMask = 1 << DummyBit;
	const int BrutalExclude = 1 << BrutalBit;
	// 排除困难：分身保留，困难隐藏；未知类别在仅排除时保留。
	EXPECT_TRUE(MatchesFilter(2, "Dummy", 3, false, 0, 0, false, false, 0, BrutalExclude));
	EXPECT_FALSE(MatchesFilter(2, "Brutal", 3, false, 0, 0, false, false, 0, BrutalExclude));
	EXPECT_TRUE(MatchesFilter(-1, nullptr, 3, false, 0, 0, false, false, 0, BrutalExclude));
	// 星级排除与包含叠加。
	const int StarExclude = 1 << 3;
	EXPECT_FALSE(MatchesFilter(3, "Dummy", 3, false, 0, 0, false, false, StarExclude, 0));
	EXPECT_TRUE(MatchesFilter(2, "Dummy", 3, false, 0, 0, false, false, StarExclude, 0));
	EXPECT_FALSE(MatchesFilter(3, "Dummy", 3, false, 1 << 2, 0, false, false, StarExclude, 0));
	// 同一类别同时出现在包含与排除中时排除优先。
	EXPECT_FALSE(MatchesFilter(2, "Dummy", 3, false, 0, DummyMask, false, false, 0, DummyMask));
}

TEST(BrowserFilter, SearchTokensRecognizeCategoryStarsAndGameType)
{
	using namespace QmServerFilter;
	std::vector<STextToken> vTokens;
	ParseTextTokens(" 分身 ; \"Dummy\" ;3★;;", vTokens);
	ASSERT_EQ(vTokens.size(), 3u);
	EXPECT_EQ(vTokens[0].m_Text, "分身");
	EXPECT_FALSE(vTokens[0].m_Exact);
	EXPECT_EQ(vTokens[1].m_Text, "Dummy");
	EXPECT_TRUE(vTokens[1].m_Exact);
	EXPECT_EQ(vTokens[2].m_Text, "3★");

	EXPECT_TRUE(TokenMatchesCategory(vTokens[0], "Dummy"));
	EXPECT_FALSE(TokenMatchesCategory(vTokens[0], "Brutal"));
	int Stars = -1;
	EXPECT_TRUE(ParseStarToken("3★", Stars));
	EXPECT_EQ(Stars, 3);
	EXPECT_TRUE(ParseStarToken("4星", Stars));
	EXPECT_EQ(Stars, 4);
	EXPECT_FALSE(ParseStarToken("困难", Stars));
	EXPECT_EQ(Stars, -1);
	EXPECT_TRUE(TokenMatchesStars(vTokens[2], 3));
	EXPECT_FALSE(TokenMatchesStars(vTokens[2], 4));

	STextToken Gores;
	Gores.m_Text = "Gores";
	const int Hit = MatchExtraFields(Gores, "Gores", "Gores", "Brutal", nullptr, 4);
	EXPECT_NE(Hit & EXTRA_GAMETYPE, 0);
	EXPECT_EQ(Hit & EXTRA_CATEGORY, 0);
	const int CategoryHit = MatchExtraFields(vTokens[0], "Gores", "Gores", "Dummy", nullptr, 2);
	EXPECT_NE(CategoryHit & EXTRA_CATEGORY, 0);
	EXPECT_NE(MatchExtraFields(vTokens[2], "Gores", "Gores", "Dummy", nullptr, 3) & EXTRA_STARS, 0);
	EXPECT_TRUE(TextMayMatchDifficulty("", "分身"));
	EXPECT_TRUE(TextMayMatchDifficulty("3★", ""));
	EXPECT_TRUE(TextMayMatchDifficulty("brut", ""));
	// 本地化类别显示名参与部分匹配，避免非英文 token 漏触发难度补查。
	const char *apExtraNames[] = {"Anfänger"};
	EXPECT_TRUE(TextMayMatchDifficulty("Anf", "", apExtraNames, 1));
	EXPECT_FALSE(TextMayMatchDifficulty("Anf", "", nullptr, 0));
	EXPECT_FALSE(TextMayMatchDifficulty("mulberry", "block"));
}

TEST(BrowserFilter, PresetsRoundTripThroughJsonAndApplyToConfig)
{
	using namespace QmServerFilter;
	CConfig Source{};
	str_copy(Source.m_BrFilterString, "分身;3★");
	str_copy(Source.m_BrExcludeString, "Block");
	str_copy(Source.m_BrFilterGametype, "Gores");
	Source.m_QmMapBrowserStarMask = 1 << 3;
	Source.m_QmMapBrowserStarExcludeMask = 1 << 1;
	Source.m_QmMapBrowserCategoryMask = 1 << QmMapVotes::MapBrowserCategoryBit("Dummy");
	Source.m_QmMapBrowserCategoryExcludeMask = 1 << QmMapVotes::MapBrowserCategoryBit("Solo");
	Source.m_BrFilterEmpty = 1;
	Source.m_QmMapBrowserFilterExcludeMask = 1 << BOOL_NO_PASSWORD;
	Source.m_QmMapBrowserEmptyOnly = 0;
	Source.m_BrFilterSpectators = 1;
	Source.m_BrFilterConnectingPlayers = 0;
	Source.m_QmMapBrowserFavoriteOnly = 1;
	Source.m_BrIndicateFinished = 0;

	SServerBrowserFilterPreset Captured = CaptureFromConfig(Source, "练习");
	ASSERT_TRUE(ValidPresetName(Captured.m_Name.c_str()));
	SServerBrowserFilterPreset DefaultSource = MakeDefaultPreset();
	DefaultSource.m_Search = "默认搜索";
	DefaultSource.m_Exclude = "默认排除";
	EXPECT_EQ(CaptureFromConfig(Source).m_Search, "分身;3★");
	EXPECT_EQ(CaptureFromConfig(Source).m_Exclude, "Block");
	std::vector<SServerBrowserFilterPreset> vSource{Captured};
	std::string Json;
	ASSERT_TRUE(SerializePresets(DefaultSource, vSource, Json));
	SServerBrowserFilterPreset LoadedDefault;
	std::vector<SServerBrowserFilterPreset> vLoaded;
	ASSERT_TRUE(DeserializePresets(Json.c_str(), LoadedDefault, vLoaded));
	EXPECT_TRUE(LoadedDefault.m_Builtin);
	EXPECT_TRUE(LoadedDefault.m_Name.empty());
	EXPECT_TRUE(SamePresetFilters(LoadedDefault, DefaultSource));
	ASSERT_EQ(vLoaded.size(), 1u);
	EXPECT_EQ(vLoaded[0].m_Name, "练习");
	EXPECT_TRUE(SamePresetFilters(vLoaded[0], Captured));

	CConfig Target{};
	ApplyToConfig(vLoaded[0], Target);
	EXPECT_STREQ(Target.m_BrFilterString, "分身;3★");
	EXPECT_STREQ(Target.m_BrExcludeString, "Block");
	EXPECT_EQ(Target.m_QmMapBrowserStarMask, 1 << 3);
	EXPECT_EQ(Target.m_QmMapBrowserStarExcludeMask, 1 << 1);
	EXPECT_EQ(Target.m_QmMapBrowserCategoryExcludeMask, 1 << QmMapVotes::MapBrowserCategoryBit("Solo"));
	EXPECT_EQ(Target.m_BrFilterEmpty, 1);
	EXPECT_EQ(Target.m_BrFilterPw, 0);
	EXPECT_EQ(Target.m_QmMapBrowserFilterExcludeMask, 1 << BOOL_NO_PASSWORD);
	EXPECT_EQ(Target.m_BrFilterSpectators, 1);
	EXPECT_EQ(Target.m_BrFilterConnectingPlayers, 0);
	EXPECT_EQ(Target.m_QmMapBrowserFavoriteOnly, 1);
	EXPECT_EQ(Target.m_BrIndicateFinished, 0);
	EXPECT_TRUE(PresetMatchesConfig(vLoaded[0], Target));
	SServerBrowserFilterPreset BadUtf8;
	BadUtf8.m_Search = "\xFF";
	EXPECT_FALSE(ValidPresetLengths(BadUtf8));

	CConfig DefaultTarget{};
	ApplyToConfig(MakeDefaultPreset(), DefaultTarget);
	EXPECT_STREQ(DefaultTarget.m_BrFilterString, "");
	EXPECT_STREQ(DefaultTarget.m_BrExcludeString, "");
	EXPECT_EQ(DefaultTarget.m_BrFilterConnectingPlayers, 1);
	EXPECT_TRUE(PresetMatchesConfig(MakeDefaultPreset(), DefaultTarget));

	// 损坏或旧格式 JSON 不泄漏半截数据；默认预设回退到出厂值。
	SServerBrowserFilterPreset vInvalidDefault = DefaultSource;
	std::vector<SServerBrowserFilterPreset> vInvalid{Captured};
	EXPECT_FALSE(DeserializePresets("{\"version\":9,\"presets\":[]}", vInvalidDefault, vInvalid));
	EXPECT_TRUE(SamePresetFilters(vInvalidDefault, MakeDefaultPreset()));
	EXPECT_TRUE(vInvalid.empty());
}
