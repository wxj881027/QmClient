// Rank 回放缓存查找与真实隔离 IStorage 协作：验证“demo 浏览器已下载同一场次”
// 的判定按完整条目身份命中，而不是按地图 + 名次取最新文件。
#include <base/system.h>

#include <engine/shared/config.h>
#include <engine/storage.h>

#include <game/client/components/qmclient/rank_demo_cache.h>
#include <game/client/components/qmclient/rank_demo_manifest.h>
#include <game/client/components/qmclient/rank_ghost_fetch.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <limits>
#include <memory>
#include <set>
#include <string>

namespace
{
	class CQmRankDemoCache : public ::testing::Test
	{
	protected:
		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage;
		// CConfig 体积很大，放堆上；值初始化保证 qm_demo_directory 为空（回落到默认 demos/）
		std::unique_ptr<CConfig> m_pConfig;

		void SetUp() override
		{
			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			m_pConfig = std::make_unique<CConfig>();
			ASSERT_TRUE(m_pStorage->CreateFolder("demos", IStorage::TYPE_SAVE));
		}

		void WriteDemo(const std::string &Name)
		{
			const std::string Path = "demos/" + Name;
			IOHANDLE File = m_pStorage->OpenFile(Path.c_str(), IOFLAG_WRITE, IStorage::TYPE_SAVE);
			ASSERT_NE(File, nullptr);
			io_write(File, "TWDEMO\0", 7);
			io_close(File);
		}

		std::string ExpectedName(const qmclient::rank_demo::SEntry &Entry) const
		{
			return qmclient::rank_demo::BrowserDemoFileName(
				Entry.m_Map.c_str(), Entry.m_Demo.c_str(), Entry.m_Ts, Entry.m_Rank);
		}

		bool Find(const qmclient::rank_demo::SEntry &Entry, std::string *pPath)
		{
			char aPath[IO_MAX_PATH_LENGTH];
			if(!qmclient::rank_demo::FindBrowserDownloadedDemo(m_pStorage.get(), *m_pConfig, Entry, aPath, sizeof(aPath)))
				return false;
			if(pPath != nullptr)
				*pPath = aPath;
			return true;
		}
	};

	qmclient::rank_demo::SEntry MakeEntry(const char *pDemo, int64_t Ts)
	{
		qmclient::rank_demo::SEntry Entry;
		Entry.m_Map = "Teleport 2";
		Entry.m_Rank = 1;
		Entry.m_Time = "105.00";
		Entry.m_Demo = pDemo;
		Entry.m_Ts = Ts;
		return Entry;
	}
} // namespace

TEST_F(CQmRankDemoCache, FindsTheExactEntryDownloadedByTheBrowser)
{
	const auto Entry = MakeEntry("uuid-a-hash.demo.gz", 1700);
	const std::string Name = ExpectedName(Entry);
	ASSERT_FALSE(Name.empty());
	WriteDemo(Name);

	std::string Path;
	ASSERT_TRUE(Find(Entry, &Path));
	EXPECT_NE(Path.find(Name), std::string::npos) << Path;
}

TEST_F(CQmRankDemoCache, DoesNotReuseAnotherEntryOfTheSameMap)
{
	// 同地图的另一场历史 Rank 1 已落盘：按地图 + 名次取最新文件的旧逻辑会误命中，
	// 这里必须判定为未下载，请求才会真的去下载玩家点的那一场。
	const auto Cached = MakeEntry("uuid-a-hash.demo.gz", 1700);
	WriteDemo(ExpectedName(Cached));

	const auto Requested = MakeEntry("uuid-b-hash.demo.gz", 1900);
	EXPECT_FALSE(Find(Requested, nullptr));
}

TEST(QmRankGhostDemoIdentity, UsesTheCompleteDemoNameIgnoringSuffixCase)
{
	qmclient::rank_demo::SEntry First;
	First.m_Map = "Kobra";
	First.m_Time = "176.96";
	First.m_Demo = "6227f2fe-84f9-467e-94f3-dc85612cdffd-a.demo.gz";
	qmclient::rank_demo::SEntry Second = First;
	Second.m_Demo = "31e0186c-521d-4024-939a-ac361f2f9ef2-b.demo.gz";

	EXPECT_EQ(qmclient::rank_demo::RankGhostDemoIdentity(First), "6227f2fe-84f9-467e-94f3-dc85612cdffd-a");
	EXPECT_NE(qmclient::rank_demo::RankGhostDemoIdentity(First), qmclient::rank_demo::RankGhostDemoIdentity(Second));

	Second.m_Demo = "6227f2fe-84f9-467e-94f3-dc85612cdffd-a.DEMO.GZ";
	EXPECT_EQ(qmclient::rank_demo::RankGhostDemoIdentity(First), qmclient::rank_demo::RankGhostDemoIdentity(Second));
}

TEST_F(CQmRankDemoCache, MatchesFileNameCaseInsensitively)
{
	const auto Entry = MakeEntry("uuid-a-hash.demo.gz", 1700);
	std::string Name = ExpectedName(Entry);
	ASSERT_FALSE(Name.empty());
	for(char &Char : Name)
	{
		if(Char >= 'a' && Char <= 'z')
			Char = (char)(Char - 'a' + 'A');
	}
	WriteDemo(Name);

	EXPECT_TRUE(Find(Entry, nullptr));
}

namespace
{
	class CQmRankManifestCache : public ::testing::Test
	{
	protected:
		CTestInfo m_Info;
		std::unique_ptr<IStorage> m_pStorage;

		void SetUp() override
		{
			m_pStorage = m_Info.CreateTestStorage();
			ASSERT_NE(m_pStorage, nullptr);
			ASSERT_TRUE(m_pStorage->CreateFolder("rankcache", IStorage::TYPE_SAVE));
		}

		std::string CompletePath(const char *pName) const
		{
			char aPath[IO_MAX_PATH_LENGTH];
			m_pStorage->GetCompletePath(IStorage::TYPE_SAVE, pName, aPath, sizeof(aPath));
			return aPath;
		}

		void WriteText(const char *pName, const std::string &Content) const
		{
			IOHANDLE File = m_pStorage->OpenFile(pName, IOFLAG_WRITE, IStorage::TYPE_SAVE);
			ASSERT_NE(File, nullptr);
			ASSERT_EQ(io_write(File, Content.data(), Content.size()), Content.size());
			ASSERT_EQ(io_close(File), 0);
		}
	};

	constexpr const char *MANIFEST_PATH = "rankcache/watchable.jsonl";
	constexpr const char *META_PATH = "rankcache/watchable.meta";
	constexpr int64_t REMOTE_LAST_MODIFIED = 1798446000;
} // namespace

TEST_F(CQmRankManifestCache, LoadsEntriesAndTrustedMetadata)
{
	const std::string Manifest = R"({"status":"ok","map":"Map","rank":1,"ts":1700,"demo":"demo.demo.gz"})"
				     "\n";
	WriteText(MANIFEST_PATH, Manifest);
	const SHA256_DIGEST Sha = sha256(Manifest.data(), Manifest.size());
	char aMeta[160];
	ASSERT_TRUE(qmclient::rank_demo::FormatManifestMeta(REMOTE_LAST_MODIFIED, Sha, aMeta, sizeof(aMeta)));
	WriteText(META_PATH, aMeta);

	qmclient::rank_demo::SManifestCacheData Cache;
	ASSERT_TRUE(qmclient::rank_demo::LoadManifestCache(
		CompletePath(MANIFEST_PATH).c_str(), CompletePath(META_PATH).c_str(), Cache));
	ASSERT_TRUE(Cache.m_Parsed);
	ASSERT_EQ(Cache.m_vEntries.size(), 1U);
	EXPECT_EQ(Cache.m_vEntries[0].m_Demo, "demo.demo.gz");
	EXPECT_TRUE(Cache.m_HasSha256);
	EXPECT_TRUE(Cache.m_Sha256 == Sha);
	EXPECT_TRUE(Cache.m_HasRemoteLastModified);
	EXPECT_EQ(Cache.m_RemoteLastModified, REMOTE_LAST_MODIFIED);
}

TEST_F(CQmRankManifestCache, IgnoresMetadataWhoseShaDoesNotMatchCachedBody)
{
	const std::string Manifest = R"({"status":"ok","map":"Map","rank":1,"ts":1700,"demo":"demo.demo.gz"})"
				     "\n";
	WriteText(MANIFEST_PATH, Manifest);
	const std::string OtherBody = Manifest + " ";
	const SHA256_DIGEST OtherSha = sha256(OtherBody.data(), OtherBody.size());
	char aMeta[160];
	ASSERT_TRUE(qmclient::rank_demo::FormatManifestMeta(REMOTE_LAST_MODIFIED, OtherSha, aMeta, sizeof(aMeta)));
	WriteText(META_PATH, aMeta);

	qmclient::rank_demo::SManifestCacheData Cache;
	ASSERT_TRUE(qmclient::rank_demo::LoadManifestCache(
		CompletePath(MANIFEST_PATH).c_str(), CompletePath(META_PATH).c_str(), Cache));
	ASSERT_TRUE(Cache.m_Parsed);
	EXPECT_EQ(Cache.m_vEntries.size(), 1U);
	EXPECT_FALSE(Cache.m_HasRemoteLastModified);
	EXPECT_EQ(Cache.m_RemoteLastModified, 0);
}

TEST_F(CQmRankManifestCache, RejectsCorruptCachedBodyAndMalformedMetadata)
{
	WriteText(MANIFEST_PATH, "not json\n");
	WriteText(META_PATH, "QMWM1 -1 deadbeef\n");
	qmclient::rank_demo::SManifestCacheData Cache;
	EXPECT_FALSE(qmclient::rank_demo::LoadManifestCache(
		CompletePath(MANIFEST_PATH).c_str(), CompletePath(META_PATH).c_str(), Cache));
	EXPECT_FALSE(Cache.m_Parsed);

	int64_t ParsedLastModified = 0;
	SHA256_DIGEST Sha{};
	const char aMalformedMeta[] = "QMWM1 -1 0000000000000000000000000000000000000000000000000000000000000000\n";
	EXPECT_FALSE(qmclient::rank_demo::ParseManifestMeta(
		reinterpret_cast<const unsigned char *>(aMalformedMeta), sizeof(aMalformedMeta) - 1, ParsedLastModified, Sha));
	EXPECT_FALSE(qmclient::rank_demo::LoadManifestCache(
		CompletePath("rankcache/missing.jsonl").c_str(), CompletePath(META_PATH).c_str(), Cache));
}

TEST_F(CQmRankManifestCache, KeepsBodyButDropsMissingZeroAndOversizedMetadata)
{
	const std::string Manifest = R"({"status":"ok","map":"Map","rank":1,"ts":1700,"demo":"demo.demo.gz"})"
				     "\n";
	WriteText(MANIFEST_PATH, Manifest);
	const SHA256_DIGEST Sha = sha256(Manifest.data(), Manifest.size());

	// 元数据缺失时清单正文仍可读取，只是不信任 Last-Modified。
	qmclient::rank_demo::SManifestCacheData Cache;
	ASSERT_TRUE(qmclient::rank_demo::LoadManifestCache(
		CompletePath(MANIFEST_PATH).c_str(), CompletePath("rankcache/missing.meta").c_str(), Cache));
	ASSERT_TRUE(Cache.m_Parsed);
	ASSERT_EQ(Cache.m_vEntries.size(), 1U);
	EXPECT_TRUE(Cache.m_HasSha256);
	EXPECT_TRUE(Cache.m_Sha256 == Sha);
	EXPECT_FALSE(Cache.m_HasRemoteLastModified);
	EXPECT_EQ(Cache.m_RemoteLastModified, 0);

	// Last-Modified 为 0 是“无值”哨兵，不能被信任。
	char aMeta[160];
	ASSERT_TRUE(qmclient::rank_demo::FormatManifestMeta(0, Sha, aMeta, sizeof(aMeta)));
	WriteText(META_PATH, aMeta);
	Cache = {};
	ASSERT_TRUE(qmclient::rank_demo::LoadManifestCache(
		CompletePath(MANIFEST_PATH).c_str(), CompletePath(META_PATH).c_str(), Cache));
	ASSERT_TRUE(Cache.m_Parsed);
	EXPECT_FALSE(Cache.m_HasRemoteLastModified);

	// 超长或损坏的元数据同样只丢弃 Last-Modified。
	WriteText(META_PATH, std::string(257, 'x'));
	Cache = {};
	ASSERT_TRUE(qmclient::rank_demo::LoadManifestCache(
		CompletePath(MANIFEST_PATH).c_str(), CompletePath(META_PATH).c_str(), Cache));
	ASSERT_TRUE(Cache.m_Parsed);
	EXPECT_FALSE(Cache.m_HasRemoteLastModified);

	WriteText(META_PATH, "QMWM1 -1 deadbeef\n");
	Cache = {};
	ASSERT_TRUE(qmclient::rank_demo::LoadManifestCache(
		CompletePath(MANIFEST_PATH).c_str(), CompletePath(META_PATH).c_str(), Cache));
	ASSERT_TRUE(Cache.m_Parsed);
	EXPECT_FALSE(Cache.m_HasRemoteLastModified);

	// 有效元数据可被信任；下一次加载失败必须清空旧状态。
	ASSERT_TRUE(qmclient::rank_demo::FormatManifestMeta(REMOTE_LAST_MODIFIED, Sha, aMeta, sizeof(aMeta)));
	WriteText(META_PATH, aMeta);
	Cache = {};
	ASSERT_TRUE(qmclient::rank_demo::LoadManifestCache(
		CompletePath(MANIFEST_PATH).c_str(), CompletePath(META_PATH).c_str(), Cache));
	ASSERT_TRUE(Cache.m_HasRemoteLastModified);
	EXPECT_EQ(Cache.m_RemoteLastModified, REMOTE_LAST_MODIFIED);

	EXPECT_FALSE(qmclient::rank_demo::LoadManifestCache(
		CompletePath("rankcache/missing.jsonl").c_str(), CompletePath(META_PATH).c_str(), Cache));
	EXPECT_FALSE(Cache.m_Parsed);
	EXPECT_TRUE(Cache.m_vEntries.empty());
	EXPECT_FALSE(Cache.m_HasSha256);
	EXPECT_FALSE(Cache.m_HasRemoteLastModified);
	EXPECT_EQ(Cache.m_RemoteLastModified, 0);
}

TEST_F(CQmRankManifestCache, ManifestMetaFfiValidatesBoundsAndRoundTrips)
{
	SHA256_DIGEST Sha{};
	for(size_t Index = 0; Index < sizeof(Sha.data); ++Index)
		Sha.data[Index] = (unsigned char)Index;
	char aBuffer[160];
	EXPECT_FALSE(qmclient::rank_demo::FormatManifestMeta(-1, Sha, aBuffer, sizeof(aBuffer)));
	EXPECT_FALSE(qmclient::rank_demo::FormatManifestMeta(std::numeric_limits<int64_t>::min(), Sha, aBuffer, sizeof(aBuffer)));
	EXPECT_FALSE(qmclient::rank_demo::FormatManifestMeta(100, Sha, nullptr, sizeof(aBuffer)));
	EXPECT_FALSE(qmclient::rank_demo::FormatManifestMeta(100, Sha, aBuffer, 0));

	ASSERT_TRUE(qmclient::rank_demo::FormatManifestMeta(0, Sha, aBuffer, sizeof(aBuffer)));
	const std::string MetaText = aBuffer;
	int64_t LastModified = -1;
	SHA256_DIGEST Parsed{};
	EXPECT_TRUE(qmclient::rank_demo::ParseManifestMeta(
		reinterpret_cast<const unsigned char *>(MetaText.data()), MetaText.size(), LastModified, Parsed));
	EXPECT_EQ(LastModified, 0);
	EXPECT_TRUE(Parsed == Sha);

	// 输出缓冲必须为结尾 NUL 留出空间。
	EXPECT_FALSE(qmclient::rank_demo::FormatManifestMeta(100, Sha, aBuffer, MetaText.size()));

	EXPECT_FALSE(qmclient::rank_demo::ParseManifestMeta(nullptr, 0, LastModified, Parsed));
	const char aEmpty[] = "";
	EXPECT_FALSE(qmclient::rank_demo::ParseManifestMeta(
		reinterpret_cast<const unsigned char *>(aEmpty), 0, LastModified, Parsed));
	const std::string OversizedMeta(257, '0');
	EXPECT_FALSE(qmclient::rank_demo::ParseManifestMeta(
		reinterpret_cast<const unsigned char *>(OversizedMeta.data()), OversizedMeta.size(), LastModified, Parsed));
	const std::string NegativeMeta = "QMWM1 -1 " + std::string(64, '0') + "\n";
	EXPECT_FALSE(qmclient::rank_demo::ParseManifestMeta(
		reinterpret_cast<const unsigned char *>(NegativeMeta.data()), NegativeMeta.size(), LastModified, Parsed));
	const std::string BadHexMeta = "QMWM1 1 " + std::string(63, '0') + "g\n";
	EXPECT_FALSE(qmclient::rank_demo::ParseManifestMeta(
		reinterpret_cast<const unsigned char *>(BadHexMeta.data()), BadHexMeta.size(), LastModified, Parsed));

	// 大写十六进制摘要按同一字节值解析。
	const std::string UpperMeta = "QMWM1 42 " + std::string(64, 'A') + "\n";
	ASSERT_TRUE(qmclient::rank_demo::ParseManifestMeta(
		reinterpret_cast<const unsigned char *>(UpperMeta.data()), UpperMeta.size(), LastModified, Parsed));
	EXPECT_EQ(LastModified, 42);
	EXPECT_EQ(Parsed.data[0], 0xAA);
	EXPECT_EQ(Parsed.data[31], 0xAA);
}

TEST(QmRankDownloadFfi, CandidatePathRejectsInvalidBuffersAndStaysUnique)
{
	char aPath[IO_MAX_PATH_LENGTH];
	EXPECT_FALSE(qm_rank_download_next_candidate(nullptr, aPath, sizeof(aPath)));
	EXPECT_FALSE(qm_rank_download_next_candidate("", aPath, sizeof(aPath)));
	EXPECT_FALSE(qm_rank_download_next_candidate("demos", nullptr, sizeof(aPath)));
	EXPECT_FALSE(qm_rank_download_next_candidate("demos", aPath, 0));
	// 输出缓冲装不下路径和结尾 NUL 时必须拒绝，而不是截断后返回成功。
	EXPECT_FALSE(qm_rank_download_next_candidate("demos", aPath, 4));

	std::set<std::string> Paths;
	for(int Index = 0; Index < 128; ++Index)
	{
		ASSERT_TRUE(qm_rank_download_next_candidate("demos", aPath, sizeof(aPath)));
		const std::string Path = aPath;
		EXPECT_EQ(Path.find("demos/.r"), 0U) << Path;
		EXPECT_TRUE(Paths.insert(Path).second) << Path;
	}
}
