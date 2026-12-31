#include <game/client/components/qmclient/spectator_tele_search.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <vector>

namespace
{
	CTeleTile MakeTele(int Number, int Type)
	{
		CTeleTile Tile{};
		Tile.m_Number = Number;
		Tile.m_Type = Type;
		return Tile;
	}
} // namespace

TEST(QmSpectatorTeleSearch, GridListsOnlySearchableNumbersOnceInAscendingOrder)
{
	const CTeleTile aTiles[] = {
		MakeTele(255, TILE_TELECHECKOUT), MakeTele(3, TILE_TELEIN), MakeTele(3, TILE_TELEOUT),
		MakeTele(1, TILE_TELECHECK), MakeTele(0, TILE_TELEIN), MakeTele(2, TILE_AIR),
		MakeTele(42, TILE_TELECHECKIN), MakeTele(43, TILE_TELECHECKINEVIL)};
	qm_spectator_tele::CNumberGrid Grid;
	Grid.Load(aTiles, 4, 2);
	ASSERT_EQ(Grid.Count(), 3);
	EXPECT_EQ(Grid.PageCount(), 1);
	EXPECT_EQ(Grid.NumberAt(0), 1);
	EXPECT_EQ(Grid.NumberAt(1), 3);
	EXPECT_EQ(Grid.NumberAt(2), 255);
	EXPECT_EQ(Grid.NumberAt(3), 0);
	EXPECT_EQ(Grid.Select(2, aTiles, 4, 2), 0);
	EXPECT_EQ(Grid.SelectedNumber(), 255);
	EXPECT_FALSE(Grid.ShowCycleHint());
}

TEST(QmSpectatorTeleSearch, RepeatedClicksCycleAndChangingNumberRestartsAtFirstLocation)
{
	std::vector<CTeleTile> vTiles(12, MakeTele(0, TILE_AIR));
	vTiles[0] = MakeTele(17, TILE_TELEIN);
	vTiles[1] = MakeTele(17, TILE_TELEIN);
	vTiles[10] = MakeTele(17, TILE_TELEOUT);
	vTiles[11] = MakeTele(42, TILE_TELECHECK);
	qm_spectator_tele::CNumberGrid Grid;
	Grid.Load(vTiles.data(), 12, 1);
	EXPECT_EQ(Grid.Select(0, vTiles.data(), 12, 1), 0);
	EXPECT_TRUE(Grid.ShowCycleHint());
	EXPECT_EQ(Grid.Select(0, vTiles.data(), 12, 1), 10);
	EXPECT_EQ(Grid.Select(0, vTiles.data(), 12, 1), 0);
	EXPECT_EQ(Grid.Select(1, vTiles.data(), 12, 1), 11);
	EXPECT_EQ(Grid.SelectedNumber(), 42);
	EXPECT_FALSE(Grid.ShowCycleHint());
	EXPECT_EQ(Grid.Select(0, vTiles.data(), 12, 1), 0);
}

TEST(QmSpectatorTeleSearch, LabelsFollowPagingAndMapReplacement)
{
	std::vector<CTeleTile> vTiles;
	for(int Number = 1; Number <= 16; ++Number)
		vTiles.push_back(MakeTele(Number, TILE_TELEIN));
	vTiles.push_back(MakeTele(255, TILE_TELEOUT));
	qm_spectator_tele::CNumberGrid Grid;
	Grid.Load(vTiles.data(), 17, 1);
	EXPECT_STREQ(Grid.PageLabel(), "1 / 2");
	EXPECT_STREQ(Grid.LabelAt(15), "16");
	Grid.ChangePage(-1);
	EXPECT_STREQ(Grid.PageLabel(), "2 / 2");
	EXPECT_STREQ(Grid.LabelAt(0), "255");
	EXPECT_STREQ(Grid.LabelAt(1), "");
	EXPECT_STREQ(Grid.LabelAt(-1), "");
	Grid.Load(vTiles.data(), 1, 1);
	EXPECT_STREQ(Grid.PageLabel(), "");
	EXPECT_STREQ(Grid.LabelAt(0), "1");
	EXPECT_STREQ(Grid.LabelAt(15), "");
}

TEST(QmSpectatorTeleSearch, PagingReaches255AndEmptyLastSlotDoesNotChangeSelection)
{
	std::vector<CTeleTile> vTiles;
	for(int Number = 1; Number <= 255; ++Number)
		vTiles.push_back(MakeTele(Number, TILE_TELEIN));
	qm_spectator_tele::CNumberGrid Grid;
	Grid.Load(vTiles.data(), 255, 1);
	EXPECT_EQ(Grid.PageCount(), 16);
	Grid.ChangePage(-1);
	EXPECT_EQ(Grid.Page(), 15);
	EXPECT_EQ(Grid.Select(14, vTiles.data(), 255, 1), 254);
	EXPECT_EQ(Grid.Select(15, vTiles.data(), 255, 1), -1);
	EXPECT_EQ(Grid.SelectedNumber(), 255);
	Grid.ChangePage(1);
	EXPECT_EQ(Grid.Page(), 0);
	EXPECT_EQ(Grid.NumberAt(0), 1);
	EXPECT_EQ(Grid.NumberAt(16), 0);
	EXPECT_EQ(Grid.SelectedNumber(), 255);
}

TEST(QmSpectatorTeleSearch, PagingAwayHidesTheHintAndReturningContinuesAtNextLocation)
{
	std::vector<CTeleTile> vTiles;
	for(int Number = 1; Number <= 17; ++Number)
		vTiles.push_back(MakeTele(Number, TILE_TELEIN));
	vTiles.push_back(MakeTele(1, TILE_TELEOUT));
	qm_spectator_tele::CNumberGrid Grid;
	Grid.Load(vTiles.data(), 18, 1);
	ASSERT_EQ(Grid.Select(0, vTiles.data(), 18, 1), 0);
	EXPECT_TRUE(Grid.ShowCycleHint());
	Grid.ChangePage(1);
	EXPECT_FALSE(Grid.ShowCycleHint());
	Grid.ChangePage(-1);
	EXPECT_TRUE(Grid.ShowCycleHint());
	EXPECT_EQ(Grid.Select(0, vTiles.data(), 18, 1), 17);
}

TEST(QmSpectatorTeleSearch, ReloadDropsPageAndSelectionEvenWithoutATeleLayer)
{
	std::vector<CTeleTile> vTiles;
	for(int Number = 1; Number <= 17; ++Number)
		vTiles.push_back(MakeTele(Number, TILE_TELEOUT));
	qm_spectator_tele::CNumberGrid Grid;
	Grid.Load(vTiles.data(), 17, 1);
	Grid.ChangePage(1);
	ASSERT_EQ(Grid.Select(0, vTiles.data(), 17, 1), 16);
	Grid.Load(nullptr, 17, 1);
	Grid.ChangePage(-1);
	EXPECT_EQ(Grid.Count(), 0);
	EXPECT_EQ(Grid.PageCount(), 0);
	EXPECT_EQ(Grid.Page(), 0);
	EXPECT_EQ(Grid.SelectedNumber(), 0);
	EXPECT_EQ(Grid.Select(0, nullptr, 17, 1), -1);
	const CTeleTile Tile = MakeTele(88, TILE_TELEINHOOK);
	Grid.Load(&Tile, 1, 1);
	EXPECT_EQ(Grid.NumberAt(0), 88);
	EXPECT_EQ(Grid.NumberAt(1), 0);
}

TEST(QmSpectatorTeleSearch, FindNextSkipsNearbySameNumbersAndWrapsAround)
{
	// 宽度 12 保证两处同编号格相距 10，足以验证编辑器的距离规则。
	std::vector<CTeleTile> vTiles(12, MakeTele(0, TILE_AIR));
	vTiles[0] = MakeTele(3, TILE_TELEIN);
	vTiles[5] = MakeTele(3, TILE_TELEIN);
	vTiles[10] = MakeTele(3, TILE_TELEIN);

	// 首次查找定位到第一处。
	EXPECT_EQ(qm_spectator_tele::FindNext(vTiles.data(), 12, 1, 3, -1), 0);
	// 从第一处继续：距 1 格的 5 号被跳过，距 10 格的 10 号才是下一个目标。
	EXPECT_EQ(qm_spectator_tele::FindNext(vTiles.data(), 12, 1, 3, 0), 10);
	// 到末尾后回绕到地图起点处的第一格。
	EXPECT_EQ(qm_spectator_tele::FindNext(vTiles.data(), 12, 1, 3, 10), 0);
}

TEST(QmSpectatorTeleSearch, FindNextRejectsInvalidLayerAndNumber)
{
	std::vector<CTeleTile> vTiles(12, MakeTele(0, TILE_AIR));
	vTiles[3] = MakeTele(9, TILE_TELEIN);

	EXPECT_EQ(qm_spectator_tele::FindNext(nullptr, 12, 1, 9, -1), -1);
	EXPECT_EQ(qm_spectator_tele::FindNext(vTiles.data(), 0, 1, 9, -1), -1);
	EXPECT_EQ(qm_spectator_tele::FindNext(vTiles.data(), 12, 1, 0, -1), -1);

	// 地图上没有该编号时不应误报位置。
	EXPECT_EQ(qm_spectator_tele::FindNext(vTiles.data(), 12, 1, 7, -1), -1);
}
