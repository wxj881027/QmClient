#include <game/client/components/qmclient/rank_demo_manifest.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

TEST(QmRankDemoManifest, SelectsLatestRankOneEntryCaseInsensitively)
{
	const std::string Manifest =
		std::string(R"({"status":"ok","map":"Teleport 2","rank":1,"ts":1700,"time":"105.00","demo":"old.demo.gz","cid":1,"names":["old"]})") +
		"\n" + R"({"status":"ok","map":"Teleport 2","rank":1,"ts":1800,"time":"104.14","demo":"26f401bb-dee0-4874-8c58-ea4dd24a66b7-bc9084494e74caeb.demo.gz","cid":0,"names":["Markus777777","Namzar"]})" +
		"\n" + R"({"status":"ok","map":"Teleport 2","rank":2,"ts":1900,"demo":"rank2.demo.gz"})";
	std::vector<qmclient::rank_demo::SEntry> Entries;
	ASSERT_TRUE(qmclient::rank_demo::ParseManifest(reinterpret_cast<const unsigned char *>(Manifest.data()), Manifest.size(), Entries));
	ASSERT_EQ(Entries.size(), 3U);
	const auto *pEntry = qmclient::rank_demo::FindLatest(Entries, "teleport 2", 1);
	ASSERT_NE(pEntry, nullptr);
	EXPECT_EQ(pEntry->m_Demo, "26f401bb-dee0-4874-8c58-ea4dd24a66b7-bc9084494e74caeb.demo.gz");
	EXPECT_EQ(pEntry->m_Names, "Markus777777, Namzar");
}

TEST(QmRankDemoManifest, RejectsNonOkEntriesAndUnsafeDemoNames)
{
	const std::string Manifest =
		R"({"status":"failed","map":"Map","rank":1,"ts":4,"demo":"failed.demo.gz"})
{"status":"ok","map":"Map","rank":1,"ts":5,"demo":"../escape.demo.gz"}
{"status":"ok","map":"Map","rank":1,"ts":6,"demo":"safe.demo.gz"})";
	std::vector<qmclient::rank_demo::SEntry> Entries;
	ASSERT_TRUE(qmclient::rank_demo::ParseManifest(reinterpret_cast<const unsigned char *>(Manifest.data()), Manifest.size(), Entries));
	ASSERT_EQ(Entries.size(), 1U);
	EXPECT_EQ(Entries[0].m_Demo, "safe.demo.gz");
}

TEST(QmRankDemoManifest, AcceptsManifestWithoutTrailingNewline)
{
	const std::string Manifest = R"({"status":"ok","map":"Map","rank":1,"ts":1,"demo":"map.demo.gz"})";
	std::vector<qmclient::rank_demo::SEntry> Entries;
	EXPECT_TRUE(qmclient::rank_demo::ParseManifest(reinterpret_cast<const unsigned char *>(Manifest.data()), Manifest.size(), Entries));
	ASSERT_EQ(Entries.size(), 1U);
	EXPECT_EQ(Entries[0].m_Map, "Map");
}

TEST(QmRankDemoManifest, AcceptsLeadingBomAndWhitespace)
{
	const std::string Manifest = "\xef\xbb\xbf  \t{\"status\":\"ok\",\"map\":\"Map\",\"rank\":1,\"ts\":1,\"demo\":\"map.demo.gz\"} \r\n";
	std::vector<qmclient::rank_demo::SEntry> Entries;
	EXPECT_TRUE(qmclient::rank_demo::ParseManifest(reinterpret_cast<const unsigned char *>(Manifest.data()), Manifest.size(), Entries));
	ASSERT_EQ(Entries.size(), 1U);
	EXPECT_EQ(Entries[0].m_Demo, "map.demo.gz");
}

TEST(QmRankDemoManifest, ParsesKindTeamFinishersAndUuid)
{
	const std::string Manifest = std::string(R"({"kind":"team","map":"Map","names":["a","b"],"time":"120.5","ts":1700,"uuid":"4830765d-9d84-49ee-8dfe-5672e924c6ab","rank":1,"status":"ok","cid":8,"team":7,"finishers":[4,8],"demo":"team.demo.gz","rev":"13a314d0099f"})") +
				     "\n" + R"({"kind":"solo","map":"Map","names":["c"],"time":"80.5","ts":1800,"rank":1,"status":"ok","cid":0,"team":0,"finishers":[0],"demo":"solo.demo.gz"})";
	std::vector<qmclient::rank_demo::SEntry> Entries;
	ASSERT_TRUE(qmclient::rank_demo::ParseManifest(reinterpret_cast<const unsigned char *>(Manifest.data()), Manifest.size(), Entries));
	ASSERT_EQ(Entries.size(), 2U);

	EXPECT_TRUE(qmclient::rank_demo::IsTeamEntry(Entries[0]));
	EXPECT_EQ(Entries[0].m_Team, 7);
	EXPECT_EQ(Entries[0].m_Uuid, "4830765d-9d84-49ee-8dfe-5672e924c6ab");
	EXPECT_EQ(Entries[0].m_Rev, "13a314d0099f");
	ASSERT_EQ(Entries[0].m_vFinishers.size(), 2U);
	EXPECT_EQ(Entries[0].m_vFinishers[0], 4);
	EXPECT_EQ(Entries[0].m_vFinishers[1], 8);

	EXPECT_FALSE(qmclient::rank_demo::IsTeamEntry(Entries[1]));
}

TEST(QmRankDemoManifest, ParsesPlayableGhostSetAndKeepsLegacyEntriesCompatible)
{
	const std::string Manifest =
		std::string(R"({"status":"ok","map":"Map","rank":1,"ts":1700,"demo":"a.demo.gz","cid":0,"ghosts":[0,4]})") +
		"\n" + R"({"status":"ok","map":"Map","rank":1,"ts":1600,"demo":"b.demo.gz","cid":0,"ghosts":[]})" +
		"\n" + R"({"status":"ok","map":"Map","rank":1,"ts":1500,"demo":"c.demo.gz","cid":0})";
	std::vector<qmclient::rank_demo::SEntry> Entries;
	ASSERT_TRUE(qmclient::rank_demo::ParseManifest(reinterpret_cast<const unsigned char *>(Manifest.data()), Manifest.size(), Entries));
	ASSERT_EQ(Entries.size(), 3U);

	EXPECT_TRUE(Entries[0].m_HasGhosts);
	ASSERT_EQ(Entries[0].m_vGhosts.size(), 2U);
	EXPECT_EQ(Entries[0].m_vGhosts[0], 0);
	EXPECT_EQ(Entries[0].m_vGhosts[1], 4);

	EXPECT_TRUE(Entries[1].m_HasGhosts);
	EXPECT_TRUE(Entries[1].m_vGhosts.empty());

	EXPECT_FALSE(Entries[2].m_HasGhosts);
	EXPECT_TRUE(Entries[2].m_vGhosts.empty());
}

TEST(QmRankDemoManifest, CollectRankEntriesMergesMembersAndSortsSoloFirst)
{
	const std::string Manifest =
		std::string(R"({"kind":"team","map":"Map","names":["alice"],"time":"200.0","ts":1700,"uuid":"uuid-team","rank":1,"status":"ok","cid":1,"team":3,"finishers":[1,2],"demo":"team.demo.gz"})") +
		"\n" + R"({"kind":"team","map":"Map","names":["bob"],"time":"200.0","ts":1700,"uuid":"uuid-team","rank":1,"status":"ok","cid":2,"team":3,"finishers":[1,2],"demo":"team.demo.gz"})" +
		"\n" + R"({"kind":"solo","map":"Map","names":["carol"],"time":"100.0","ts":1600,"uuid":"uuid-solo","rank":1,"status":"ok","cid":0,"team":0,"finishers":[0],"demo":"solo.demo.gz"})" +
		"\n" + R"({"kind":"solo","map":"Map","names":["dave"],"time":"90.0","ts":1500,"uuid":"uuid-solo","rank":1,"status":"ok","cid":3,"team":0,"finishers":[3],"demo":"solo.demo.gz"})" +
		"\n" + R"({"kind":"solo","map":"Other","names":["eve"],"time":"1.0","ts":1400,"rank":1,"status":"ok","cid":4,"finishers":[4],"demo":"other.demo.gz"})" +
		"\n" + R"({"kind":"solo","map":"Map","names":["frank"],"time":"99.0","ts":1499,"rank":2,"status":"ok","cid":5,"finishers":[5],"demo":"rank2.demo.gz"})";
	qmclient::rank_demo::CManifest ManifestHandle;
	std::vector<qmclient::rank_demo::SEntry> Entries;
	ASSERT_TRUE(qmclient::rank_demo::ParseManifestHandle(reinterpret_cast<const unsigned char *>(Manifest.data()), Manifest.size(), ManifestHandle, Entries));

	std::vector<qmclient::rank_demo::SEntry> Collected;
	qmclient::rank_demo::CollectRankEntries(ManifestHandle, "map", 1, Collected);
	ASSERT_EQ(Collected.size(), 2U);

	// solo 在前，且同一 demo 的成员记录已合并
	ASSERT_FALSE(qmclient::rank_demo::IsTeamEntry(Collected[0]));
	EXPECT_EQ(Collected[0].m_Demo, "solo.demo.gz");
	EXPECT_EQ(Collected[0].m_Names, "carol, dave");
	EXPECT_EQ(Collected[0].m_Ts, 1600);

	ASSERT_TRUE(qmclient::rank_demo::IsTeamEntry(Collected[1]));
	EXPECT_EQ(Collected[1].m_Demo, "team.demo.gz");
	EXPECT_EQ(Collected[1].m_Names, "alice, bob");
	ASSERT_EQ(Collected[1].m_vFinishers.size(), 2U);

	// 其他地图与名次的记录不混入
	EXPECT_EQ(std::count_if(Collected.begin(), Collected.end(), [](const qmclient::rank_demo::SEntry &Entry) { return Entry.m_Demo == "other.demo.gz" || Entry.m_Demo == "rank2.demo.gz"; }), 0);
}

TEST(QmRankDemoManifest, CollectRankEntriesHandlesEmptyInputs)
{
	std::vector<qmclient::rank_demo::SEntry> Collected;
	qmclient::rank_demo::CollectRankEntries(qmclient::rank_demo::CManifest{}, "Map", 1, Collected);
	EXPECT_TRUE(Collected.empty());

	const char *pManifest = R"({"status":"ok","map":"Map","rank":1,"demo":"demo.gz"})";
	qmclient::rank_demo::CManifest Manifest;
	ASSERT_TRUE(Manifest.Parse(reinterpret_cast<const unsigned char *>(pManifest), strlen(pManifest)));
	qmclient::rank_demo::CollectRankEntries(Manifest, nullptr, 1, Collected);
	EXPECT_TRUE(Collected.empty());
	qmclient::rank_demo::CollectRankEntries(Manifest, "", 1, Collected);
	EXPECT_TRUE(Collected.empty());
}

TEST(QmRankDemoManifest, BrowserDemoFileNameUsesFullEntryIdentity)
{
	// 浏览器落盘名必须带 ts 与 demo 名：只按地图前缀复用会把同图其它场次当成当前条目。
	EXPECT_EQ(qmclient::rank_demo::BrowserDemoFileName("Map", "uuid-a-hash.demo.gz", 1700, 1),
		"Map_rank1_1700_uuid-a-hash.demo");
	EXPECT_NE(qmclient::rank_demo::BrowserDemoFileName("Map", "uuid-a-hash.demo.gz", 1700, 1),
		qmclient::rank_demo::BrowserDemoFileName("Map", "uuid-b-hash.demo.gz", 1700, 1));

	// 地图与 demo 名中的非法文件名字符统一替换为空格，后缀只去掉一次。
	EXPECT_EQ(qmclient::rank_demo::BrowserDemoFileName("A/B:C", "u?x.demo", 0, 1),
		"A B C_rank1_0_u x.demo");

	// manifest 缺 ts 时按 0 兜底，避免生成异常文件名。
	EXPECT_EQ(qmclient::rank_demo::BrowserDemoFileName("Map", "demo.demo.gz", std::numeric_limits<int64_t>::min(), 1),
		"Map_rank1_0_demo.demo");

	EXPECT_TRUE(qmclient::rank_demo::BrowserDemoFileName(nullptr, "demo.demo.gz", 1, 1).empty());
	EXPECT_TRUE(qmclient::rank_demo::BrowserDemoFileName("", "demo.demo.gz", 1, 1).empty());
	EXPECT_TRUE(qmclient::rank_demo::BrowserDemoFileName("Map", "", 1, 1).empty());
}

TEST(QmRankDemoManifest, BrowserDemoFileNameStripsSuffixIgnoringCase)
{
	// 旧版浏览器用 str_endswith_nocase 剥离后缀：大小写不同的 demo 名必须算出
	// 同一个落盘名，否则升级后同一场次的旧缓存永远命不中，会被重复下载。
	EXPECT_EQ(qmclient::rank_demo::BrowserDemoFileName("Map", "uuid.demo.gz", 1700, 1),
		qmclient::rank_demo::BrowserDemoFileName("Map", "uuid.DEMO.GZ", 1700, 1));
	EXPECT_EQ(qmclient::rank_demo::BrowserDemoFileName("Map", "uuid.DEMO.GZ", 1700, 1),
		"Map_rank1_1700_uuid.demo");
	// 只剥一层：单独以 .demo 结尾时不再当成 .gz
	EXPECT_EQ(qmclient::rank_demo::BrowserDemoFileName("Map", "uuid.demo", 1700, 1),
		"Map_rank1_1700_uuid.demo");
}

TEST(QmRankDemoManifest, NamePrefixDoesNotSuppressADifferentMember)
{
	std::string Names = "Alice2, Bob";
	qmclient::rank_demo::AppendUniqueName(Names, "Alice");
	EXPECT_EQ(Names, "Alice2, Bob, Alice");

	Names = "张三丰, 李四";
	qmclient::rank_demo::AppendUniqueName(Names, "张三");
	EXPECT_EQ(Names, "张三丰, 李四, 张三");
}

TEST(QmRankDemoManifest, NameSuffixDoesNotSuppressADifferentMember)
{
	std::string Names = "Alice, SuperBob";
	qmclient::rank_demo::AppendUniqueName(Names, "Bob");
	EXPECT_EQ(Names, "Alice, SuperBob, Bob");

	Names = "张三, 小李四";
	qmclient::rank_demo::AppendUniqueName(Names, "李四");
	EXPECT_EQ(Names, "张三, 小李四, 李四");
}

TEST(QmRankDemoManifest, ExactMemberIsNotRepeatedAtAnyListPosition)
{
	for(const std::string Name : {"Alice", "Bob", "Carol"})
	{
		SCOPED_TRACE(Name);
		std::string Names = "Alice, Bob, Carol";
		qmclient::rank_demo::AppendUniqueName(Names, Name);
		EXPECT_EQ(Names, "Alice, Bob, Carol");
	}
}

TEST(QmRankDemoManifest, EmptyMemberDoesNotAddASeparator)
{
	for(std::string Names : {"", "Alice"})
	{
		SCOPED_TRACE(Names);
		const std::string Previous = Names;
		qmclient::rank_demo::AppendUniqueName(Names, "");
		EXPECT_EQ(Names, Previous);
	}
}

TEST(QmRankDemoManifest, FirstMemberAndCaseDistinctNamesKeepTheirText)
{
	std::string Names;
	qmclient::rank_demo::AppendUniqueName(Names, "Alice");
	EXPECT_EQ(Names, "Alice");
	qmclient::rank_demo::AppendUniqueName(Names, "Alice");
	EXPECT_EQ(Names, "Alice");
	qmclient::rank_demo::AppendUniqueName(Names, "alice");
	EXPECT_EQ(Names, "Alice, alice");
}

TEST(QmRankDemoManifest, TeamRecordMergeRetainsSimilarMembersAndSkipsExactDuplicates)
{
	const std::string Manifest =
		R"({"status":"ok","kind":"team","map":"Map","rank":1,"demo":"team.demo.gz","ts":10,"names":["Alice2","SuperBob"],"finishers":[1,2]})"
		"\n"
		R"({"status":"ok","kind":"team","map":"Map","rank":1,"demo":"team.demo.gz","ts":20,"names":["Alice","Bob"],"finishers":[3,4]})"
		"\n"
		R"({"status":"ok","kind":"team","map":"Map","rank":1,"demo":"team.demo.gz","ts":30,"names":["Alice2","Alice","Bob"],"finishers":[1,3,4]})";
	qmclient::rank_demo::CManifest ManifestHandle;
	std::vector<qmclient::rank_demo::SEntry> Entries;
	ASSERT_TRUE(qmclient::rank_demo::ParseManifestHandle(reinterpret_cast<const unsigned char *>(Manifest.data()), Manifest.size(), ManifestHandle, Entries));
	std::vector<qmclient::rank_demo::SEntry> Collected;
	qmclient::rank_demo::CollectRankEntries(ManifestHandle, "Map", 1, Collected);

	ASSERT_EQ(Collected.size(), 1U);
	EXPECT_EQ(Collected[0].m_Names, "Alice2, SuperBob, Alice, Bob");
	EXPECT_EQ(Collected[0].m_vFinishers, (std::vector<int>{1, 2, 3, 4}));
	EXPECT_EQ(Collected[0].m_Ts, 30);
	EXPECT_EQ(Collected[0].m_Demo, "team.demo.gz");
}

TEST(QmRankDemoManifest, ParseManifestClearsOutputOnEmptyTruncatedAndOversizedInput)
{
	std::vector<qmclient::rank_demo::SEntry> Entries;
	auto SeedStale = [&Entries]() {
		Entries.clear();
		Entries.push_back({"Stale", 1, "1.0", "stale.demo.gz", "stale", 0, 1});
	};

	SeedStale();
	EXPECT_FALSE(qmclient::rank_demo::ParseManifest(nullptr, 0, Entries));
	EXPECT_TRUE(Entries.empty());

	SeedStale();
	EXPECT_FALSE(qmclient::rank_demo::ParseManifest(nullptr, 16, Entries));
	EXPECT_TRUE(Entries.empty());

	const std::string Truncated = R"({"status":"ok","map":"Map","rank":1,"ts":1,"demo":"map.demo.gz")";
	SeedStale();
	EXPECT_FALSE(qmclient::rank_demo::ParseManifest(reinterpret_cast<const unsigned char *>(Truncated.data()), Truncated.size(), Entries));
	EXPECT_TRUE(Entries.empty());

	// 超过大小上限的输入必须在 FFI 边界拒绝，不能扫描整个缓冲区。
	const std::vector<unsigned char> Oversized(16U * 1024U * 1024U + 1U, ' ');
	SeedStale();
	EXPECT_FALSE(qmclient::rank_demo::ParseManifest(Oversized.data(), Oversized.size(), Entries));
	EXPECT_TRUE(Entries.empty());

	// 合法输入仍能正常解析，确认上面的失败不会污染后续状态。
	const std::string Valid = R"({"status":"ok","map":"Map","rank":1,"ts":1,"demo":"map.demo.gz"})";
	EXPECT_TRUE(qmclient::rank_demo::ParseManifest(reinterpret_cast<const unsigned char *>(Valid.data()), Valid.size(), Entries));
	ASSERT_EQ(Entries.size(), 1U);
	EXPECT_EQ(Entries[0].m_Demo, "map.demo.gz");
}

TEST(QmRankDemoManifest, IdentifiesKeptRunsWithoutMarkingOlderManifestsAsHistory)
{
	const std::string Manifest = R"({"status":"ok","map":"Map","rank":2,"kept":true,"demo":"history.demo.gz"}
{"status":"ok","map":"Map","rank":2,"demo":"current.demo.gz"})";
	std::vector<qmclient::rank_demo::SEntry> vEntries;
	ASSERT_TRUE(qmclient::rank_demo::ParseManifest(reinterpret_cast<const unsigned char *>(Manifest.data()), Manifest.size(), vEntries));
	ASSERT_EQ(vEntries.size(), 2u);
	EXPECT_TRUE(vEntries[0].m_Kept);
	EXPECT_FALSE(vEntries[1].m_Kept);
}
