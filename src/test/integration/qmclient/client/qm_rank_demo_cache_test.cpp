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

#include <algorithm>
#include <memory>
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
	class CQmRankDemoGzip : public ::testing::Test
	{
	protected:
		const std::string m_Demo = std::string(150000, 'a') + "end";
		std::string m_Gzip;
		std::string m_Output;

		void SetUp() override
		{
			z_stream Stream{};
			ASSERT_EQ(deflateInit2(&Stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, MAX_WBITS + 16, 8, Z_DEFAULT_STRATEGY), Z_OK);
			std::unique_ptr<z_stream, decltype(&deflateEnd)> pEnd(&Stream, deflateEnd);
			std::string Input = m_Demo;
			m_Gzip.resize(deflateBound(&Stream, static_cast<uLong>(Input.size())));
			Stream.next_in = reinterpret_cast<Bytef *>(Input.data());
			Stream.avail_in = static_cast<uInt>(Input.size());
			Stream.next_out = reinterpret_cast<Bytef *>(m_Gzip.data());
			Stream.avail_out = static_cast<uInt>(m_Gzip.size());
			ASSERT_EQ(deflate(&Stream, Z_FINISH), Z_STREAM_END);
			m_Gzip.resize(Stream.total_out);
		}

		bool Unpack(size_t Limit, bool CancelAfterWrite = false)
		{
			size_t Offset = 0;
			const auto Read = [&](unsigned char *pData, unsigned Size) {
				const size_t Bytes = std::min<size_t>({Size, 17, m_Gzip.size() - Offset});
				mem_copy(pData, m_Gzip.data() + Offset, Bytes);
				Offset += Bytes;
				return static_cast<unsigned>(Bytes);
			};
			const auto Write = [&](const unsigned char *pData, unsigned Size) {
				m_Output.append(reinterpret_cast<const char *>(pData), Size);
				return true;
			};
			return rank_ghost_fetch::UnpackDemo(Read, Write, [&] { return CancelAfterWrite && !m_Output.empty(); }, Limit);
		}
	};
}

TEST_F(CQmRankDemoGzip, ReassemblesShortReadsAtExactSizeLimit)
{
	ASSERT_TRUE(Unpack(m_Demo.size()));
	EXPECT_EQ(m_Output, m_Demo);
}

TEST_F(CQmRankDemoGzip, NeverWritesBeyondLimit)
{
	EXPECT_FALSE(Unpack(m_Demo.size() - 1));
	EXPECT_LT(m_Output.size(), m_Demo.size());
}

TEST_F(CQmRankDemoGzip, RejectsMissingTrailer)
{
	m_Gzip.pop_back();
	EXPECT_FALSE(Unpack(m_Demo.size()));
}

TEST_F(CQmRankDemoGzip, RejectsTrailingBytes)
{
	m_Gzip.push_back('x');
	EXPECT_FALSE(Unpack(m_Demo.size()));
}

TEST_F(CQmRankDemoGzip, CancellationStopsBeforeNextWrite)
{
	EXPECT_FALSE(Unpack(m_Demo.size(), true));
	EXPECT_FALSE(m_Output.empty());
	EXPECT_LT(m_Output.size(), m_Demo.size());
}
