#include <game/client/components/qmclient/map_history_rows.h>

#include <gtest/gtest.h>

#include <vector>

namespace
{
	class CQmMapHistoryRowsTest : public ::testing::Test
	{
	protected:
		QmMapHistory::CMapHistory m_History;
		std::vector<size_t> m_vIndices;
		std::vector<int> m_vIds;
		std::vector<CButtonContainer> m_vButtons;
		void SetUp() override
		{
			m_History.RecordVisit("Zulu", "z", 200, "2026-11-01");
			m_History.RecordVisit("Old", "old", 100, "2026-11-01");
			m_History.RecordVisit("Alpha", "a", 200, "2026-11-01");
			m_History.MarkFinished("z", 1000, 1000);
		}
		bool Prepare(QmMapHistory::EMapHistoryFilter Filter = QmMapHistory::EMapHistoryFilter::RECENT)
		{
			return QmMapHistoryUi::PrepareRows(m_History, Filter, m_vIndices, m_vIds, m_vButtons);
		}
	};
}

TEST_F(CQmMapHistoryRowsTest, FiltersAndTieOrderProduceMatchingInteractiveRowCounts)
{
	ASSERT_TRUE(Prepare());
	EXPECT_EQ(m_vIndices, (std::vector<size_t>{2, 0, 1}));
	EXPECT_EQ(m_vIds.size(), 3u);
	EXPECT_EQ(m_vButtons.size(), 3u);
	ASSERT_TRUE(Prepare(QmMapHistory::EMapHistoryFilter::UNFINISHED));
	EXPECT_EQ(m_vIndices, (std::vector<size_t>{2, 1}));
	EXPECT_EQ(m_vIds.size(), 2u);
	EXPECT_EQ(m_vButtons.size(), 2u);
	ASSERT_TRUE(Prepare(QmMapHistory::EMapHistoryFilter::FINISHED));
	EXPECT_EQ(m_vIndices, (std::vector<size_t>{0}));
	EXPECT_EQ(m_vIds.size(), 1u);
	EXPECT_EQ(m_vButtons.size(), 1u);
}

TEST_F(CQmMapHistoryRowsTest, RepeatedFramesKeepInteractiveAddressesWithinCachedCapacity)
{
	ASSERT_TRUE(Prepare());
	const int *pIds = m_vIds.data();
	const CButtonContainer *pButtons = m_vButtons.data();
	ASSERT_TRUE(Prepare());
	EXPECT_EQ(m_vIds.data(), pIds);
	EXPECT_EQ(m_vButtons.data(), pButtons);
	ASSERT_TRUE(Prepare(QmMapHistory::EMapHistoryFilter::UNFINISHED));
	ASSERT_TRUE(Prepare());
	EXPECT_EQ(m_vIds.data(), pIds);
	EXPECT_EQ(m_vButtons.data(), pButtons);
}

TEST_F(CQmMapHistoryRowsTest, RemovalRebuildsIndicesAgainstTheCurrentCollection)
{
	ASSERT_TRUE(Prepare());
	ASSERT_TRUE(m_History.Remove("z"));
	ASSERT_TRUE(Prepare());
	ASSERT_EQ(m_vIndices.size(), 2u);
	EXPECT_EQ(m_History.Entries()[m_vIndices[0]].m_MapId, "a");
	EXPECT_EQ(m_History.Entries()[m_vIndices[1]].m_MapId, "old");
	EXPECT_EQ(m_vIds.size(), 2u);
	EXPECT_EQ(m_vButtons.size(), 2u);
}

TEST_F(CQmMapHistoryRowsTest, RowCacheKeepsLiveMetricsWithoutResortingUntilMembershipOrOrderChanges)
{
	using CCache = QmMapHistoryUi::CRowCache;
	using EFilter = QmMapHistory::EMapHistoryFilter;
	using EResult = CCache::EResult;
	CCache Cache;
	EXPECT_EQ(Cache.FinishedCount(m_History, 1), 1);
	ASSERT_EQ(Cache.Prepare(m_History, EFilter::RECENT, 1), EResult::REBUILT);
	ASSERT_EQ(Cache.Indices(), (std::vector<size_t>{2, 0, 1}));
	const auto *pId = Cache.ItemId(0);
	ASSERT_TRUE(m_History.AddDeath("a"));
	ASSERT_TRUE(m_History.UpdatePlayTime("a", 765));
	EXPECT_EQ(Cache.Prepare(m_History, EFilter::RECENT, 1), EResult::UNCHANGED);
	EXPECT_EQ(Cache.ItemId(0), pId);
	EXPECT_EQ(m_History.Entries()[Cache.Indices()[0]].m_DeathCount, 1);
	EXPECT_EQ(m_History.Entries()[Cache.Indices()[0]].m_PlayTimeMs, 765);
	ASSERT_TRUE(m_History.MarkFinished("a", 900, 910));
	EXPECT_EQ(Cache.FinishedCount(m_History, 1), 2);
	ASSERT_EQ(Cache.Prepare(m_History, EFilter::FINISHED, 1), EResult::REBUILT);
	EXPECT_EQ(Cache.Indices(), (std::vector<size_t>{2, 0}));
	m_History.RecordVisit("Zulu", "z", 500, "");
	ASSERT_EQ(Cache.Prepare(m_History, EFilter::FINISHED, 1), EResult::REBUILT);
	EXPECT_EQ(Cache.Indices(), (std::vector<size_t>{2}));
	ASSERT_EQ(Cache.Prepare(m_History, EFilter::RECENT, 1), EResult::REBUILT);
	EXPECT_EQ(Cache.Indices(), (std::vector<size_t>{0, 2, 1}));
	m_History.RecordVisit("Old", "old", 600, "");
	ASSERT_EQ(Cache.Prepare(m_History, EFilter::RECENT, 1), EResult::REBUILT);
	EXPECT_EQ(Cache.Indices(), (std::vector<size_t>{1, 0, 2}));
	EXPECT_EQ(Cache.Prepare(m_History, EFilter::RECENT, 2), EResult::REBUILT);
}

TEST_F(CQmMapHistoryRowsTest, RowCacheRechecksClearsAndPublishesOnlySuccessfulReloads)
{
	using CCache = QmMapHistoryUi::CRowCache;
	using EResult = CCache::EResult;
	CCache Cache;
	const auto Refresh = [&] { return Cache.Prepare(m_History, QmMapHistory::EMapHistoryFilter::RECENT, 1); };
	const auto Original = m_History.ToJson();
	ASSERT_EQ(Refresh(), EResult::REBUILT);
	EXPECT_EQ(Cache.FinishedCount(m_History, 1), 1);
	ASSERT_EQ(m_History.ClearFinished(), 1);
	ASSERT_EQ(Refresh(), EResult::REBUILT);
	EXPECT_EQ(Cache.Indices(), (std::vector<size_t>{1, 0}));
	ASSERT_FALSE(m_History.FromJson("{"));
	EXPECT_EQ(Refresh(), EResult::UNCHANGED);
	ASSERT_TRUE(m_History.FromJson(Original));
	ASSERT_EQ(Refresh(), EResult::REBUILT);
	EXPECT_EQ(Cache.Indices(), (std::vector<size_t>{2, 0, 1}));
	m_History.ApplyLimit(2);
	EXPECT_EQ(Refresh(), EResult::REBUILT);
	EXPECT_EQ(Cache.FinishedCount(m_History, 1), 0);
	ASSERT_TRUE(m_History.Remove("old"));
	EXPECT_EQ(Refresh(), EResult::REBUILT);
	EXPECT_EQ(Cache.Indices(), (std::vector<size_t>{0}));
	m_History.Clear();
	EXPECT_EQ(Refresh(), EResult::REBUILT);
	EXPECT_TRUE(Cache.Indices().empty());
}

TEST_F(CQmMapHistoryRowsTest, EmptyModelOrFilterKeepsTheExistingUnusedIdStorage)
{
	ASSERT_TRUE(Prepare());
	const int *pIds = m_vIds.data();
	const CButtonContainer *pButtons = m_vButtons.data();
	m_History.Clear();
	ASSERT_TRUE(Prepare());
	EXPECT_TRUE(m_vIndices.empty());
	EXPECT_EQ(m_vIds.size(), 3u);
	EXPECT_EQ(m_vButtons.size(), 3u);
	m_History.RecordVisit("New unfinished", "new", 1, "2026-11-01");
	ASSERT_TRUE(Prepare(QmMapHistory::EMapHistoryFilter::FINISHED));
	EXPECT_TRUE(m_vIndices.empty());
	EXPECT_EQ(m_vIds.data(), pIds);
	EXPECT_EQ(m_vButtons.data(), pButtons);
	EXPECT_EQ(m_vIds.size(), 3u);
	EXPECT_EQ(m_vButtons.size(), 3u);
}
