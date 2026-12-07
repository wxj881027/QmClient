#include <game/map/qm_entity_neighbors.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <vector>

namespace
{
	struct SGrid
	{
		std::array<int, 9> m_aTiles{1, 2, 7, 3, 4, 5, 7, 6, 0};
		int m_Reads = 0;
		int Get(int X, int Y)
		{
			++m_Reads;
			return m_aTiles[std::clamp(Y, 0, 2) * 3 + std::clamp(X, 0, 2)] & 7;
		}
	};
}

TEST(QmOutlineNeighbors, CachePreservesPriorityAndVirtualMapEdges)
{
	SGrid Grid;
	const auto Get = [&](int X, int Y) { return Grid.Get(X, Y); };
	EXPECT_EQ(QmOutlineCachedNeighbors(Grid.m_aTiles[4], 1, 1, 3, 3, Get), 116);
	EXPECT_EQ(Grid.m_Reads, 8);
	for(int Frame = 0; Frame < 240; ++Frame)
		EXPECT_EQ(QmOutlineCachedNeighbors(Grid.m_aTiles[4], 1, 1, 3, 3, Get), 116);
	EXPECT_EQ(Grid.m_Reads, 8);
	EXPECT_EQ(QmOutlineCachedNeighbors(Grid.m_aTiles[5], 2, 1, 3, 3, Get), 54);
	const int CachedEdge = Grid.m_aTiles[5];
	EXPECT_EQ(QmOutlineCachedNeighbors(Grid.m_aTiles[5], 3, 1, 3, 3, Get), 31);
	EXPECT_EQ(Grid.m_aTiles[5], CachedEdge);
	EXPECT_EQ(QmOutlineCachedNeighbors(Grid.m_aTiles[5], 2, 1, 3, 3, Get), 54);
	EXPECT_EQ(Grid.m_Reads, 24);
}

TEST(QmOutlineNeighbors, VirtualCoordinatesNeverPublishAClampedCellCache)
{
	SGrid Grid;
	const auto Get = [&](int X, int Y) { return Grid.Get(X, Y); };
	EXPECT_EQ(QmOutlineCachedNeighbors(Grid.m_aTiles[5], 3, 1, 3, 3, Get), 31);
	EXPECT_EQ(Grid.m_aTiles[5], 5);
	EXPECT_EQ(QmOutlineCachedNeighbors(Grid.m_aTiles[5], 4, 1, 3, 3, Get), 31);
	EXPECT_EQ(Grid.m_aTiles[5], 5);
	EXPECT_EQ(Grid.m_Reads, 16);
}

TEST(QmOutlineNeighbors, NewMapTypesInvalidateThePreviousMapCache)
{
	SGrid Grid;
	const auto Get = [&](int X, int Y) { return Grid.Get(X, Y); };
	ASSERT_EQ(QmOutlineCachedNeighbors(Grid.m_aTiles[4], 1, 1, 3, 3, Get), 116);
	Grid.m_aTiles.fill(4);
	Grid.m_Reads = 0;
	EXPECT_EQ(QmOutlineCachedNeighbors(Grid.m_aTiles[4], 1, 1, 3, 3, Get), 255);
	EXPECT_EQ(Grid.m_Reads, 8);
}

TEST(QmOutlineNeighbors, CallbackFailureDoesNotPublishAPartialCacheAndCanRetry)
{
	SGrid Grid;
	bool Fail = true;
	int Calls = 0;
	const auto Get = [&](int X, int Y) {
		++Calls;
		if(Fail && Calls == 4)
			throw 17;
		return Grid.Get(X, Y);
	};
	EXPECT_THROW(QmOutlineCachedNeighbors(Grid.m_aTiles[4], 1, 1, 3, 3, Get), int);
	EXPECT_EQ(Grid.m_aTiles[4], 4);
	EXPECT_EQ(Calls, 4);
	Fail = false;
	Calls = 0;
	EXPECT_EQ(QmOutlineCachedNeighbors(Grid.m_aTiles[4], 1, 1, 3, 3, Get), 116);
	EXPECT_EQ(Calls, 8);
}

TEST(QmOutlineNeighbors, NeighborBitsMatchTheConsumersCornerAndEdgeOrder)
{
	const std::array<std::array<int, 2>, 8> aCases{{{0, 1}, {1, 2}, {2, 4}, {3, 8}, {5, 16}, {6, 32}, {7, 64}, {8, 128}}};
	for(const auto &Case : aCases)
	{
		SCOPED_TRACE(Case[0]);
		SGrid Grid;
		Grid.m_aTiles.fill(3);
		Grid.m_aTiles[4] = 4;
		Grid.m_aTiles[Case[0]] = 5;
		EXPECT_EQ(QmOutlineCachedNeighbors(Grid.m_aTiles[4], 1, 1, 3, 3, [&](int X, int Y) { return Grid.Get(X, Y); }), Case[1]);
	}
}

TEST(QmOutlineNeighbors, VirtualColumnsKeepTheirWorldPositionsAndDistinctRealEdgeMasks)
{
	// 中间行从左到右优先级上升。右侧延伸列与真实右边缘的八邻域不同。
	std::array<int, 9> aGrid{1, 2, 7, 3, 4, 5, 7, 6, 0};
	std::vector<std::array<int, 3>> vSeen;
	const auto Visit = [&](int Start, int End) {
		QmVisitOutlineRow(aGrid, 3, 3, 1, Start, End, [](int, int, int) { return true; }, [&](int X, int Type, int Mask) { vSeen.push_back({X, Type, Mask}); });
	};
	Visit(-2, 5);
	const std::vector<std::array<int, 3>> vExpected{{-2, 3, 248}, {-1, 3, 248}, {0, 3, 248}, {1, 4, 116}, {2, 5, 54}, {3, 5, 31}, {4, 5, 31}};
	EXPECT_EQ(vSeen, vExpected);
	vSeen.clear();
	Visit(4, 6);
	EXPECT_EQ(vSeen, (std::vector<std::array<int, 3>>{{4, 5, 31}, {5, 5, 31}}));
}

TEST(QmOutlineNeighbors, DisabledTypesAndFullyEnclosedCellsProduceNoEdges)
{
	std::array<int, 3> aGrid{8, 8, 7};
	std::vector<int> vColumns;
	for(const int Y : {-2, 0, 2})
	{
		vColumns.clear();
		QmVisitOutlineRow(aGrid, 3, 1, Y, -5, 7, [](int Type, int, int) { return Type == 8; }, [&](int X, int, int) { vColumns.push_back(X); });
		EXPECT_EQ(vColumns, (std::vector<int>{1}));
	}
}
