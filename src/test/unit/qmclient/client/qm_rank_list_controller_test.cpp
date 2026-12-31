#include <game/client/components/qmclient/rank_list_controller.h>

#include <gtest/gtest.h>
#include <test/support/rank_manifest_fixture.h>

#include <string>
#include <vector>

namespace
{
	qmclient::rank_demo::SEntry MakeEntry(const char *pDemo, const char *pNames, const char *pTime, int64_t Ts, const char *pKind = "solo")
	{
		qmclient::rank_demo::SEntry Entry;
		Entry.m_Map = "Map";
		Entry.m_Rank = 1;
		Entry.m_Demo = pDemo;
		Entry.m_Names = pNames;
		Entry.m_Time = pTime;
		Entry.m_Ts = Ts;
		Entry.m_Kind = pKind;
		return Entry;
	}

	qmclient::rank_demo::SListSelection SelectDemo(const std::string &Demo, int Index)
	{
		qmclient::rank_demo::SListSelection Selection;
		Selection.m_Demo = Demo;
		Selection.m_Index = Index;
		return Selection;
	}

	qmclient::rank_demo::CManifest MakeManifest(const std::vector<qmclient::rank_demo::SEntry> &vEntries)
	{
		qmclient::rank_demo::CManifest Manifest;
		if(!vEntries.empty())
			EXPECT_TRUE(qmclient::test::ParseFixture(vEntries, Manifest));
		return Manifest;
	}

	qmclient::rank_demo::SListSnapshot MakeSnapshot(const std::vector<qmclient::rank_demo::SEntry> &vEntries, const qmclient::rank_demo::SSortState &Sort, int DisplayLimit, const qmclient::rank_demo::SListSelection &Selection, const char *pMap = "Map", const char *pQuery = "")
	{
		const auto Manifest = MakeManifest(vEntries);
		return qmclient::rank_demo::BuildRankListSnapshot(Manifest, pMap, pQuery, Sort, DisplayLimit, Selection);
	}
} // namespace

TEST(QmRankListController, SelectionFollowsDemoWhenSortFlipsDirection)
{
	std::vector<qmclient::rank_demo::SEntry> vEntries = {
		MakeEntry("a.demo", "Alpha", "60.0", 1),
		MakeEntry("b.demo", "Bravo", "50.0", 2),
		MakeEntry("c.demo", "Charlie", "40.0", 3),
		MakeEntry("d.demo", "Delta", "70.0", 4),
	};
	qmclient::rank_demo::SSortState Sort;
	Sort.m_Column = qmclient::rank_demo::ESortColumn::TIME;

	// 升序：c40, b50, a60, d70 —— b 在第 1 行；降序后 b 应挪到第 2 行。
	const auto First = MakeSnapshot(vEntries, Sort, 0, SelectDemo("b.demo", 1));
	ASSERT_EQ(First.m_vEntries[First.m_SelectedIndex].m_Demo, "b.demo");
	const int FirstIndex = First.m_SelectedIndex;

	Sort.m_Descending = true;
	// 用上一帧的选中身份构造下一帧：行号可能变化，但选中的回放必须还是同一条。
	qmclient::rank_demo::SListSelection Selection;
	Selection.m_Demo = First.m_vEntries[First.m_SelectedIndex].m_Demo;
	Selection.m_Index = First.m_SelectedIndex;
	const auto Second = MakeSnapshot(vEntries, Sort, 0, Selection);

	EXPECT_EQ(Second.m_vEntries[Second.m_SelectedIndex].m_Demo, "b.demo");
	EXPECT_NE(Second.m_SelectedIndex, FirstIndex);
	EXPECT_EQ(Second.m_vEntries[Second.m_SelectedIndex].m_Names, "Bravo");
}

TEST(QmRankListController, SelectionFollowsDemoWhenSearchNarrowsResults)
{
	std::vector<qmclient::rank_demo::SEntry> vEntries = {
		MakeEntry("a.demo", "Alpha", "60.0", 3),
		MakeEntry("b.demo", "Bravo", "50.0", 2),
		MakeEntry("c.demo", "Charlie", "40.0", 1),
	};
	qmclient::rank_demo::SSortState Sort;
	const auto Wide = MakeSnapshot(vEntries, Sort, 0, SelectDemo("c.demo", 2));
	ASSERT_EQ(Wide.m_SelectedIndex, 2);

	// 搜索后只剩 b、c：选中项仍是 c，但行号变为 1。
	const std::vector<qmclient::rank_demo::SEntry> vFiltered = {
		MakeEntry("b.demo", "Bravo", "50.0", 2),
		MakeEntry("c.demo", "Charlie", "40.0", 1),
	};
	qmclient::rank_demo::SListSelection Selection;
	Selection.m_Demo = Wide.m_vEntries[Wide.m_SelectedIndex].m_Demo;
	Selection.m_Index = Wide.m_SelectedIndex;
	const auto Narrow = MakeSnapshot(vFiltered, Sort, 0, Selection);

	ASSERT_EQ(Narrow.m_SelectedIndex, 1);
	EXPECT_EQ(Narrow.m_vEntries[Narrow.m_SelectedIndex].m_Demo, "c.demo");
}

TEST(QmRankListController, SelectionClampsWhenSelectedDemoDisappears)
{
	std::vector<qmclient::rank_demo::SEntry> vEntries = {
		MakeEntry("a.demo", "Alpha", "60.0", 1),
		MakeEntry("b.demo", "Bravo", "50.0", 2),
	};
	const qmclient::rank_demo::SSortState Sort;
	const auto Snapshot = MakeSnapshot(vEntries, Sort, 0, SelectDemo("missing.demo", 5));

	EXPECT_EQ(Snapshot.m_SelectedIndex, 1);
	EXPECT_EQ(Snapshot.m_vEntries[Snapshot.m_SelectedIndex].m_Demo, "a.demo");
}

TEST(QmRankListController, EmptyListKeepsIndexInRangeAndHasNoSelection)
{
	const qmclient::rank_demo::SSortState Sort;
	const auto Snapshot = MakeSnapshot({}, Sort, 100, SelectDemo("a.demo", 3));

	EXPECT_EQ(Snapshot.m_SelectedIndex, 0);
	EXPECT_TRUE(Snapshot.m_vEntries.empty());
	EXPECT_EQ(Snapshot.Selected(), nullptr);
}

TEST(QmRankListController, DisplayLimitAppliesAfterGlobalSort)
{
	// 输入顺序与时间顺序相反：先截断再排序会留下最慢的一批，必须先排序再截断。
	std::vector<qmclient::rank_demo::SEntry> vEntries;
	for(int Index = 0; Index < 150; Index++)
	{
		char aDemo[32];
		char aTime[32];
		str_format(aDemo, sizeof(aDemo), "demo%03d.demo", Index);
		str_format(aTime, sizeof(aTime), "%d.0", 1000 - Index);
		vEntries.push_back(MakeEntry(aDemo, "Player", aTime, Index));
	}
	qmclient::rank_demo::SSortState Sort;
	Sort.m_Column = qmclient::rank_demo::ESortColumn::TIME;
	const auto Snapshot = MakeSnapshot(vEntries, Sort, 100, {});

	ASSERT_EQ(Snapshot.m_vEntries.size(), 100U);
	EXPECT_EQ(Snapshot.m_vEntries.front().m_Demo, "demo149.demo");
	EXPECT_EQ(Snapshot.m_vEntries.back().m_Demo, "demo050.demo");
}

TEST(QmRankListController, NonPositiveLimitKeepsEveryEntry)
{
	std::vector<qmclient::rank_demo::SEntry> vEntries;
	for(int Index = 0; Index < 150; Index++)
	{
		char aDemo[32];
		str_format(aDemo, sizeof(aDemo), "demo%03d.demo", Index);
		vEntries.push_back(MakeEntry(aDemo, "Player", "60.0", Index));
	}
	const qmclient::rank_demo::SSortState Sort;
	EXPECT_EQ(MakeSnapshot(vEntries, Sort, 0, {}).m_vEntries.size(), 150U);
	EXPECT_EQ(MakeSnapshot(vEntries, Sort, -1, {}).m_vEntries.size(), 150U);
}

TEST(QmRankListController, CommitStoresRowReturnedByListBox)
{
	qmclient::rank_demo::SListSelection Selection = SelectDemo("a.demo", 0);
	const std::vector<qmclient::rank_demo::SEntry> vEntries = {
		MakeEntry("a.demo", "Alpha", "60.0", 1),
		MakeEntry("b.demo", "Bravo", "50.0", 2),
	};
	qmclient::rank_demo::CommitListSelection(Selection, vEntries, 1);

	EXPECT_EQ(Selection.m_Demo, "b.demo");
	EXPECT_EQ(Selection.m_Index, 1);
}

TEST(QmRankListController, CommitClearsSelectionWhenListBecomesEmpty)
{
	qmclient::rank_demo::SListSelection Selection = SelectDemo("a.demo", 0);
	qmclient::rank_demo::CommitListSelection(Selection, {}, -1);

	EXPECT_TRUE(Selection.m_Demo.empty());
	EXPECT_EQ(Selection.m_Index, 0);

	// 清空后恢复出条目的第一帧不应把旧 demo 又当成选中项。
	const std::vector<qmclient::rank_demo::SEntry> vEntries = {
		MakeEntry("b.demo", "Bravo", "50.0", 2),
	};
	const auto Snapshot = MakeSnapshot(vEntries, {}, 0, Selection);
	EXPECT_EQ(Snapshot.m_SelectedIndex, 0);
	EXPECT_EQ(Snapshot.m_vEntries[Snapshot.m_SelectedIndex].m_Demo, "b.demo");
}

TEST(QmRankListController, RowActivationDownloadsWhenReplayIsNotCached)
{
	EXPECT_EQ(qmclient::rank_demo::ResolveRowActivation(false, false, false), qmclient::rank_demo::ERowActivation::DOWNLOAD_REPLAY);
	// 影子已激活但回放未缓存时，双击仍然只下载回放。
	EXPECT_EQ(qmclient::rank_demo::ResolveRowActivation(false, true, false), qmclient::rank_demo::ERowActivation::DOWNLOAD_REPLAY);
}

TEST(QmRankListController, RowActivationLoadsGhostWhenReplayIsCached)
{
	EXPECT_EQ(qmclient::rank_demo::ResolveRowActivation(false, false, true), qmclient::rank_demo::ERowActivation::LOAD_GHOST);
	// 已在激活态：双击不重复加载，也不误触下载。
	EXPECT_EQ(qmclient::rank_demo::ResolveRowActivation(false, true, true), qmclient::rank_demo::ERowActivation::NONE);
}

TEST(QmRankListController, RowActivationQueuesUncachedDownloadWhileTaskIsRunning)
{
	EXPECT_EQ(qmclient::rank_demo::ResolveRowActivation(true, false, false), qmclient::rank_demo::ERowActivation::DOWNLOAD_REPLAY);
	EXPECT_EQ(qmclient::rank_demo::ResolveRowActivation(true, true, false), qmclient::rank_demo::ERowActivation::DOWNLOAD_REPLAY);
	EXPECT_EQ(qmclient::rank_demo::ResolveRowActivation(true, false, true), qmclient::rank_demo::ERowActivation::NONE);
	EXPECT_EQ(qmclient::rank_demo::ResolveRowActivation(true, true, true), qmclient::rank_demo::ERowActivation::NONE);
}

TEST(QmRankListController, TopRunsKeepHistoryAndGroupMembersWithoutMixingMaps)
{
	using namespace qmclient::rank_demo;
	auto First = MakeEntry("a", "A", "12", 1);
	auto Second = MakeEntry("b", "B", "13", 2);
	Second.m_Rank = 2;
	auto Other = Second;
	Other.m_Demo = "c";
	Other.m_Map = "Another";
	auto Sixth = Second;
	Sixth.m_Rank = 6;
	Sixth.m_Demo = "d";
	auto Old = First;
	Old.m_Kept = true;
	Old.m_Demo = "old";
	std::vector<SEntry> vEntries{Other, Old, Second, First, Sixth, Second};
	const auto Manifest = MakeManifest(vEntries);
	std::vector<SEntry> vRuns;
	CollectRankEntries(Manifest, "Map", 1, vRuns, TOP_RANK);
	ASSERT_EQ(vRuns.size(), 3u);
	EXPECT_EQ(vRuns[0].m_Demo, "a");
	EXPECT_EQ(vRuns[1].m_Demo, "b");
	EXPECT_EQ(vRuns[2].m_Demo, "old");
	CollectSearchEntries(Manifest, "Map", 1, vRuns, TOP_RANK);
	EXPECT_EQ(vRuns.size(), 3u);
}

TEST(QmRankListController, ComparisonWrapsAndSkipsUnavailableReplays)
{
	using namespace qmclient::rank_demo;
	auto A = MakeEntry("a", "A", "12", 1);
	auto B = MakeEntry("b", "B", "13", 2);
	auto C = MakeEntry("c", "C", "14", 3, "team");
	B.m_HasGhosts = true;
	std::vector<SEntry> vRuns{A, B, C};
	EXPECT_EQ(AdjacentRun(vRuns, "a", 1), "c");
	EXPECT_EQ(AdjacentRun(vRuns, "a", -1), "c");
	EXPECT_EQ(AdjacentRun(vRuns, "c", 1), "a");
	EXPECT_TRUE(AdjacentRun(vRuns, "missing", 1).empty());
	vRuns.pop_back();
	EXPECT_TRUE(AdjacentRun(vRuns, "a", 1).empty());
}

TEST(QmRankListController, CacheReusesEntriesUntilManifestQueryOrSortChanges)
{
	using namespace qmclient::rank_demo;
	CListCache Cache;
	SSortState Sort;
	SListSelection Selection;
	std::vector<SEntry> vSource{MakeEntry("a", "A", "12", 1), MakeEntry("b", "B", "13", 2)};
	const auto Manifest = MakeManifest(vSource);
	const auto &First = Cache.Get(Manifest, 1, "Map", "", Sort, Selection);
	ASSERT_EQ(First.m_vEntries.size(), 2u);
	const auto *pRows = First.m_vEntries.data();
	CommitListSelection(Selection, First.m_vEntries, 1);
	const auto &Again = Cache.Get(Manifest, 1, "Map", "", Sort, Selection);
	EXPECT_EQ(Again.m_vEntries.data(), pRows);
	EXPECT_EQ(Again.m_SelectedIndex, 1);
	ToggleSort(Sort, ESortColumn::TIME);
	EXPECT_EQ(Cache.Get(Manifest, 1, "Map", "", Sort, Selection).m_SelectedIndex, 0);
	EXPECT_TRUE(Cache.Get(Manifest, 1, "Map", "elsewhere", Sort, Selection).m_vEntries.empty());
	EXPECT_TRUE(Cache.Get(qmclient::rank_demo::CManifest{}, 2, "Map", "", Sort, Selection).m_vEntries.empty());
}

TEST(QmRankListController, NullQueryRestoresUntruncatedMapAfterSearch)
{
	using namespace qmclient::rank_demo;
	std::vector<SEntry> vEntries;
	for(int Index = 0; Index < 101; ++Index)
	{
		const std::string Demo = "run" + std::to_string(Index) + ".demo";
		vEntries.push_back(MakeEntry(Demo.c_str(), "Player", "60.0", Index));
	}
	const auto Manifest = MakeManifest(vEntries);
	CListCache Cache;
	ASSERT_EQ(Cache.Get(Manifest, 1, "Map", "map", {}, {}).m_vEntries.size(), 100u);
	const auto &All = Cache.Get(Manifest, 1, "Map", nullptr, {}, {});
	ASSERT_EQ(All.m_vEntries.size(), vEntries.size());

	SListSelection Selection;
	CommitListSelection(Selection, All.m_vEntries, 100);
	const auto &Again = Cache.Get(Manifest, 1, "Map", "", {}, Selection);
	ASSERT_NE(Again.Selected(), nullptr);
	EXPECT_EQ(Again.Selected()->m_Demo, Selection.m_Demo);
}

TEST(QmRankListController, FileStatusExpiresAndCannotLeakToAnotherMap)
{
	using namespace qmclient::rank_demo;
	CListCache Cache;
	std::vector<SEntry> vSource{MakeEntry("a", "A", "12", 1), MakeEntry("b", "B", "13", 2)};
	vSource[1].m_Map = "Other";
	const auto Manifest = MakeManifest(vSource);
	Cache.Get(Manifest, 1, "Map", "", {}, {});
	int Reads = 0;
	bool Cached = true;
	const auto Probe = [&](const SEntry &Entry) {
		++Reads;
		return SReplayFiles{Cached, Entry.m_Demo == "a"};
	};
	EXPECT_TRUE(Cache.Files(0, 10, 5, Probe).m_Demo);
	Cached = false;
	EXPECT_TRUE(Cache.Files(0, 14, 5, Probe).m_Demo);
	EXPECT_EQ(Reads, 1);
	EXPECT_FALSE(Cache.Files(0, 15, 5, Probe).m_Demo);
	Cached = true;
	Cache.InvalidateFiles();
	EXPECT_TRUE(Cache.Files(0, 16, 5, Probe).m_Demo);
	Cache.Get(Manifest, 1, "Other", "", {}, {});
	EXPECT_FALSE(Cache.Files(0, 17, 5, Probe).m_Ghost);
	EXPECT_EQ(Reads, 4);
}
