#include <game/client/components/hud_editor.h>
#include <game/client/components/qmclient/gores_component.h>
#include <game/client/components/qmclient/gores_relative_progress.h>
#include <game/client/components/qmclient/map_progress.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <optional>

namespace
{
	QmMapProgress::CMap MakeProgressLine(int Width)
	{
		QmMapProgress::CMap Map(Width, 1);
		for(int Index = 0; Index < Width; ++Index)
			Map.SetTile(Index, QmMapProgress::MakeTile(Index == 0 ? TILE_START : (Index == Width - 1 ? TILE_FINISH : TILE_AIR)));
		return Map;
	}

	QmMapProgress::SEstimate MoveProgressPlayer(QmMapProgress::CPlayer &Player, const QmMapProgress::CMap &Map, int Index, int TeleCheckpoint = 0, bool UseTimeCheckpoints = true)
	{
		Player.Observe(Map.Tile(Index), Index);
		// 小地图也分多次推进，以覆盖换段和回传后重建距离场的行为。
		for(int Step = 0; Step < 128; ++Step)
			Player.Update(Map, Index, TeleCheckpoint, 128, UseTimeCheckpoints);
		return Player.Estimate();
	}
}

TEST(QmMapProgressTarget, ExplicitSpectatorTargetTakesPriorityOverLocalPlayer)
{
	EXPECT_EQ(QmMapProgress::ResolveClientId(3, true, 17), 17);
	EXPECT_EQ(QmMapProgress::ResolveClientId(-1, true, 17), 17);
	EXPECT_EQ(QmMapProgress::ResolveClientId(3, true, 18), 18);
}

TEST(QmMapProgressTarget, FreeviewAndInvalidTargetsKeepTheLocalPlayer)
{
	for(const int SpectatorId : std::array<int, 3>{-1, MAX_CLIENTS, MAX_CLIENTS + 1})
	{
		SCOPED_TRACE(SpectatorId);
		EXPECT_EQ(QmMapProgress::ResolveClientId(3, true, SpectatorId), 3);
	}
	EXPECT_EQ(QmMapProgress::ResolveClientId(3, false, 17), 3);
}

TEST(QmMapProgressPosition, FullCharacterTakesPriorityOverSpectatorCoordinates)
{
	const auto Position = QmMapProgress::ResolvePosition(vec2(16, 32), vec2(48, 64), vec2(80, 96));
	ASSERT_TRUE(Position);
	EXPECT_EQ(*Position, vec2(16, 32));
}

TEST(QmMapProgressPosition, MissingFullCharacterUsesSpecCharacter)
{
	const auto Position = QmMapProgress::ResolvePosition(std::nullopt, vec2(48, 64), vec2(80, 96));
	ASSERT_TRUE(Position);
	EXPECT_EQ(*Position, vec2(48, 64));
}

TEST(QmMapProgressPosition, SpectatorCoordinatesRemainUsableWithoutCharacterSnapshots)
{
	const auto Position = QmMapProgress::ResolvePosition(std::nullopt, std::nullopt, vec2(0, 0));
	ASSERT_TRUE(Position);
	EXPECT_EQ(*Position, vec2(0, 0));
}

TEST(QmMapProgressPosition, MissingAllSourcesStaysUnknown)
{
	EXPECT_FALSE(QmMapProgress::ResolvePosition(std::nullopt, std::nullopt, std::nullopt));
}

TEST(QmMapProgressPosition, SpectatorCoordinatesDriveProgressAndRouteFromTheSameTile)
{
	auto Map = MakeProgressLine(11);
	Map.Finalize();
	const auto Position = QmMapProgress::ResolvePosition(std::nullopt, std::nullopt, vec2(6 * 32 + 16, 16));
	ASSERT_TRUE(Position);
	QmMapProgress::CPlayer Player;
	const auto Estimate = MoveProgressPlayer(Player, Map, (int)(Position->x / 32), 0, false);
	ASSERT_TRUE(Estimate.m_Valid);
	EXPECT_FLOAT_EQ(Estimate.m_Progress, 0.6f);
	std::vector<int> vRoute;
	ASSERT_TRUE(Player.BuildRoute(vRoute));
	ASSERT_FALSE(vRoute.empty());
	EXPECT_EQ(vRoute.front(), 6);
	EXPECT_EQ(vRoute.back(), 10);
}

TEST(QmMapProgressDistance, MidRunObservationUsesRemainingDistanceAndCanMoveBackwards)
{
	const auto MidRun = QmMapProgress::EstimateDistance(40, 100);
	ASSERT_TRUE(MidRun.m_Valid);
	EXPECT_FLOAT_EQ(MidRun.m_Progress, 0.6f);
	EXPECT_FLOAT_EQ(QmMapProgress::EstimateDistance(70, 100).m_Progress, 0.3f);
	EXPECT_FLOAT_EQ(QmMapProgress::EstimateDistance(0, 100).m_Progress, 1.0f);
	EXPECT_FLOAT_EQ(QmMapProgress::EstimateDistance(100, 100).m_Progress, 0.0f);
	EXPECT_FLOAT_EQ(QmMapProgress::EstimateDistance(150, 100).m_Progress, 0.0f);
}

TEST(QmMapProgressDistance, MissingRouteOrStartDistanceStaysUnknown)
{
	EXPECT_FALSE(QmMapProgress::EstimateDistance(QmMapProgress::INF, 100).m_Valid);
	EXPECT_FALSE(QmMapProgress::EstimateDistance(-1, 100).m_Valid);
	EXPECT_FALSE(QmMapProgress::EstimateDistance(40, -1).m_Valid);
	EXPECT_FALSE(QmMapProgress::EstimateDistance(40, 0).m_Valid);
	EXPECT_FALSE(QmMapProgress::EstimateDistance(40, QmMapProgress::INF).m_Valid);
}

TEST(QmMapProgress, SpectatorUsesDistanceToFinishWithoutCheckpointHistory)
{
	auto Map = MakeProgressLine(11);
	Map.SetTile(2, QmMapProgress::MakeTile(TILE_TIME_CHECKPOINT_FIRST));
	Map.SetTile(8, QmMapProgress::MakeTile(TILE_TIME_CHECKPOINT_FIRST + 1));
	Map.Finalize();
	QmMapProgress::CPlayer Player;
	const auto MidRun = MoveProgressPlayer(Player, Map, 6, 0, false);
	ASSERT_TRUE(MidRun.m_Valid);
	EXPECT_FLOAT_EQ(MidRun.m_Progress, 0.6f);
	MoveProgressPlayer(Player, Map, 8, 0, false);
	EXPECT_FLOAT_EQ(MoveProgressPlayer(Player, Map, 5, 0, false).m_Progress, 0.5f);
	EXPECT_FLOAT_EQ(MoveProgressPlayer(Player, Map, 2, 0, false).m_Progress, 0.2f);
	EXPECT_FLOAT_EQ(MoveProgressPlayer(Player, Map, 1, 0, false).m_Progress, 0.1f);
	EXPECT_FALSE(Player.UsesSegmentRoute());
}

TEST(QmMapProgress, DragThroughFreezeUsesRouteLengthAndCanGoBack)
{
	auto Map = MakeProgressLine(11);
	for(int Index = 4; Index <= 6; ++Index)
		Map.SetTile(Index, QmMapProgress::MakeTile(TILE_FREEZE));
	Map.Finalize();
	QmMapProgress::CPlayer Player;
	EXPECT_FLOAT_EQ(MoveProgressPlayer(Player, Map, 0).m_Progress, 0.0f);
	const auto InWater = MoveProgressPlayer(Player, Map, 5);
	ASSERT_TRUE(InWater.m_Valid);
	EXPECT_FLOAT_EQ(InWater.m_Progress, 0.5f);
	EXPECT_FLOAT_EQ(MoveProgressPlayer(Player, Map, 7).m_Progress, 0.7f);
	EXPECT_FLOAT_EQ(MoveProgressPlayer(Player, Map, 3).m_Progress, 0.3f);
	EXPECT_FLOAT_EQ(MoveProgressPlayer(Player, Map, 10).m_Progress, 1.0f);
	EXPECT_FLOAT_EQ(MoveProgressPlayer(Player, Map, 0).m_Progress, 0.0f);
}

TEST(QmMapProgress, SafeDetourStillWinsButPenaltyDoesNotBecomeLength)
{
	QmMapProgress::CMap Map(5, 2);
	for(int Index = 0; Index < 10; ++Index)
		Map.SetTile(Index, QmMapProgress::MakeTile(TILE_AIR));
	Map.SetTile(0, QmMapProgress::MakeTile(TILE_START));
	Map.SetTile(4, QmMapProgress::MakeTile(TILE_FINISH));
	Map.SetTile(1, QmMapProgress::MakeTile(TILE_FREEZE));
	Map.SetTile(2, QmMapProgress::MakeTile(TILE_FREEZE));
	Map.Finalize();
	QmMapProgress::CField Field;
	Field.Start(Map, 0);
	while(!Field.Complete())
		Field.Step(Map, 1);
	EXPECT_EQ(Field.Length(0), 6);
	EXPECT_EQ(Field.Next(0), 5);
}

TEST(QmMapProgress, OneWetTileNeverWinsAgainstAnEntirelyDryDetour)
{
	QmMapProgress::CMap Map(3, 7);
	Map.SetTile(0, QmMapProgress::MakeTile(TILE_START));
	Map.SetTile(1, QmMapProgress::MakeTile(TILE_FREEZE));
	Map.SetTile(2, QmMapProgress::MakeTile(TILE_FINISH));
	for(int Row = 1; Row < 6; ++Row)
		Map.SetTile(3 * Row + 1, QmMapProgress::MakeTile(TILE_SOLID));
	Map.Finalize();
	QmMapProgress::CField Field;
	Field.Start(Map, 0);
	while(!Field.Complete())
		Field.Step(Map, 1);
	EXPECT_EQ(Field.Cost(0).m_Risk, 0);
	EXPECT_EQ(Field.Length(0), 14);
	EXPECT_EQ(Field.Next(0), 3);
}

TEST(QmMapProgress, StandingCorridorUnderDeathRemainsReachableAndRiskDoesNotStack)
{
	QmMapProgress::CMap Map(5, 3);
	for(int X = 0; X < 5; ++X)
	{
		Map.SetTile(X, QmMapProgress::MakeTile(TILE_AIR, TILE_DEATH));
		Map.SetTile(10 + X, QmMapProgress::MakeTile(TILE_NOHOOK));
	}
	Map.SetTile(5, QmMapProgress::MakeTile(TILE_START));
	Map.SetTile(7, QmMapProgress::MakeTile(TILE_AIR, TILE_FREEZE));
	Map.SetTile(9, QmMapProgress::MakeTile(TILE_FINISH));
	Map.Finalize();
	EXPECT_TRUE(Map.Tile(6).m_Grounded);
	EXPECT_TRUE(Map.Tile(6).m_NearDeath);
	EXPECT_FALSE(Map.Tile(7).m_Grounded);
	QmMapProgress::CField Field;
	Field.Start(Map, 0);
	while(!Field.Complete())
		Field.Step(Map, 1);
	EXPECT_EQ(Field.Cost(5).m_Risk, 4);
	EXPECT_EQ(Field.Cost(5).m_Water, 1);
	EXPECT_EQ(Field.Length(5), 4);
	EXPECT_EQ(Field.Next(5), 6);
	EXPECT_EQ(Field.Length(0), -1);
}

TEST(QmMapProgress, EqualExposurePrefersDryAndThenGroundedRoutes)
{
	for(bool Hazards : {false, true})
	{
		SCOPED_TRACE(Hazards);
		QmMapProgress::CMap Map(5, 6);
		for(int Index = 0; Index < Map.Size(); ++Index)
			Map.SetTile(Index, QmMapProgress::MakeTile(TILE_SOLID));
		for(int Index : {6, 7, 8, 16, 17, 18})
			Map.SetTile(Index, QmMapProgress::MakeTile(TILE_AIR));
		Map.SetTile(11, QmMapProgress::MakeTile(TILE_START));
		Map.SetTile(13, QmMapProgress::MakeTile(TILE_FINISH));
		if(Hazards)
		{
			// 同为一格风险时，让干路多绕两步，且下面没有地面，以区分各项优先级。
			Map.SetTile(7, QmMapProgress::MakeTile(TILE_FREEZE));
			Map.SetTile(17, QmMapProgress::MakeTile(TILE_SOLID));
			Map.SetTile(25, QmMapProgress::MakeTile(TILE_DEATH));
			for(int Index : {21, 22, 23, 26, 27, 28})
				Map.SetTile(Index, QmMapProgress::MakeTile(TILE_AIR));
		}
		Map.Finalize();
		QmMapProgress::CField Field;
		Field.Start(Map, 0);
		while(!Field.Complete())
			Field.Step(Map, 1);
		EXPECT_EQ(Field.Cost(11).m_Risk, Hazards ? 1 : 0);
		EXPECT_EQ(Field.Cost(11).m_Water, 0);
		EXPECT_EQ(Field.Length(11), Hazards ? 6 : 4);
		EXPECT_EQ(Field.Next(11), 16);
	}
}

TEST(QmMapProgress, StandingOnStopperAndDeathProximityAtMapEdge)
{
	QmMapProgress::CMap Map(3, 2);
	Map.SetTile(2, QmMapProgress::MakeTile(TILE_DEATH));
	Map.SetTile(3, QmMapProgress::MakeTile(TILE_AIR, TILE_AIR, 0, 0, CANTMOVE_DOWN));
	Map.Finalize();
	EXPECT_FALSE(Map.Tile(3).m_NearDeath);
	EXPECT_TRUE(Map.Tile(4).m_NearDeath);
	EXPECT_TRUE(Map.Tile(3).m_Grounded);
	EXPECT_FALSE(Map.Tile(4).m_Grounded);
}

TEST(QmMapProgress, DeepFreezeIsPassableButDeathAndSolidAreNot)
{
	for(const int Tile : {TILE_DFREEZE, TILE_LFREEZE, TILE_DEATH, TILE_SOLID, TILE_NOHOOK})
	{
		auto Map = MakeProgressLine(5);
		Map.SetTile(2, QmMapProgress::MakeTile(Tile));
		Map.Finalize();
		QmMapProgress::CField Field;
		Field.Start(Map, 0);
		while(!Field.Complete())
			Field.Step(Map, 1);
		EXPECT_EQ(Field.Length(0), Tile == TILE_DFREEZE || Tile == TILE_LFREEZE ? 4 : -1);
	}
}

TEST(QmMapProgress, DirectTeleportLinksRoomsWithoutCountingItsWorldDistance)
{
	auto Map = MakeProgressLine(9);
	Map.SetTile(2, QmMapProgress::MakeTile(TILE_AIR, TILE_AIR, TILE_TELEINEVIL, 17));
	Map.SetTile(3, QmMapProgress::MakeTile(TILE_SOLID));
	Map.SetTile(6, QmMapProgress::MakeTile(TILE_AIR, TILE_AIR, TILE_TELEOUT, 17));
	Map.Finalize();
	QmMapProgress::CField Field;
	Field.Start(Map, 0);
	while(!Field.Complete())
		Field.Step(Map, 1);
	EXPECT_EQ(Field.Length(0), 4);
	EXPECT_EQ(Field.Next(2), 6);
	EXPECT_EQ(Field.Length(2), Field.Length(6));
}

TEST(QmMapProgress, TeleportLandingCountsRiskButNotDistance)
{
	auto Map = MakeProgressLine(9);
	Map.SetTile(2, QmMapProgress::MakeTile(TILE_AIR, TILE_AIR, TILE_TELEIN, 17));
	Map.SetTile(3, QmMapProgress::MakeTile(TILE_SOLID));
	Map.SetTile(6, QmMapProgress::MakeTile(TILE_AIR, TILE_FREEZE, TILE_TELEOUT, 17));
	Map.Finalize();
	QmMapProgress::CField Field;
	Field.Start(Map, 0);
	while(!Field.Complete())
		Field.Step(Map, 1);
	EXPECT_EQ(Field.Cost(0).m_Risk, 1);
	EXPECT_EQ(Field.Cost(2).m_Water, 1);
	EXPECT_EQ(Field.Length(2), Field.Length(6));
	EXPECT_EQ(Field.Next(2), 6);
}

TEST(QmMapProgress, CheckpointReturnUsesRecordedNumberAndFallsBackToEarlierExit)
{
	auto Map = MakeProgressLine(9);
	Map.SetTile(1, QmMapProgress::MakeTile(ENTITY_OFFSET + ENTITY_SPAWN));
	Map.SetTile(2, QmMapProgress::MakeTile(TILE_AIR, TILE_AIR, TILE_TELECHECKINEVIL, 0));
	Map.SetTile(3, QmMapProgress::MakeTile(TILE_SOLID));
	Map.SetTile(6, QmMapProgress::MakeTile(TILE_AIR, TILE_AIR, TILE_TELECHECKOUT, 2));
	Map.Finalize();
	QmMapProgress::CField Field;
	Field.Start(Map, 4);
	while(!Field.Complete())
		Field.Step(Map, 1);
	EXPECT_EQ(Field.Next(2), 6);
	EXPECT_EQ(Field.Length(0), 4);
	Field.Start(Map, 1);
	while(!Field.Complete())
		Field.Step(Map, 1);
	EXPECT_EQ(Field.Length(0), -1);
}

TEST(QmMapProgress, CheckpointReturnWithoutExitGoesToSpawn)
{
	auto Map = MakeProgressLine(9);
	Map.SetTile(2, QmMapProgress::MakeTile(TILE_AIR, TILE_AIR, TILE_TELECHECKIN, 0));
	Map.SetTile(3, QmMapProgress::MakeTile(TILE_SOLID));
	Map.SetTile(6, QmMapProgress::MakeTile(ENTITY_OFFSET + ENTITY_SPAWN));
	Map.Finalize();
	QmMapProgress::CField Field;
	Field.Start(Map, 0);
	while(!Field.Complete())
		Field.Step(Map, 1);
	EXPECT_EQ(Field.Next(2), 6);
	EXPECT_EQ(Field.Length(0), 4);
}

TEST(QmMapProgress, TimeCheckpointsDivideStagesAndBacktrackingDecreasesProgress)
{
	auto Map = MakeProgressLine(11);
	Map.SetTile(2, QmMapProgress::MakeTile(TILE_AIR, TILE_TIME_CHECKPOINT_FIRST));
	Map.SetTile(8, QmMapProgress::MakeTile(TILE_TIME_CHECKPOINT_FIRST + 1));
	Map.Finalize();
	ASSERT_EQ(Map.CheckpointCount(), 2);
	QmMapProgress::CPlayer Player;
	MoveProgressPlayer(Player, Map, 0);
	EXPECT_NEAR(MoveProgressPlayer(Player, Map, 2).m_Progress, 1.0f / 3.0f, 0.001f);
	EXPECT_NEAR(MoveProgressPlayer(Player, Map, 5).m_Progress, 0.5f, 0.001f);
	EXPECT_NEAR(MoveProgressPlayer(Player, Map, 8).m_Progress, 2.0f / 3.0f, 0.001f);
	EXPECT_NEAR(MoveProgressPlayer(Player, Map, 9).m_Progress, 5.0f / 6.0f, 0.001f);
	MoveProgressPlayer(Player, Map, 8);
	EXPECT_NEAR(MoveProgressPlayer(Player, Map, 7).m_Progress, 11.0f / 18.0f, 0.001f);
	EXPECT_NEAR(MoveProgressPlayer(Player, Map, 3).m_Progress, 7.0f / 18.0f, 0.001f);
	MoveProgressPlayer(Player, Map, 2);
	EXPECT_NEAR(MoveProgressPlayer(Player, Map, 1).m_Progress, 1.0f / 6.0f, 0.001f);
}

TEST(QmMapProgress, MissingAndReversedCheckpointOrderFallBackToWholeMap)
{
	for(const bool Reversed : {false, true})
	{
		auto Map = MakeProgressLine(11);
		Map.SetTile(2, QmMapProgress::MakeTile(TILE_TIME_CHECKPOINT_FIRST + 1));
		if(Reversed)
			Map.SetTile(8, QmMapProgress::MakeTile(TILE_TIME_CHECKPOINT_FIRST));
		Map.Finalize();
		QmMapProgress::CPlayer Player;
		MoveProgressPlayer(Player, Map, 0);
		const auto Estimate = MoveProgressPlayer(Player, Map, 5);
		ASSERT_TRUE(Estimate.m_Valid);
		EXPECT_FLOAT_EQ(Estimate.m_Progress, 0.5f);
	}
}

TEST(QmMapProgress, MidRunEnableCanEstimateWithoutHavingSeenStart)
{
	auto Map = MakeProgressLine(11);
	Map.Finalize();
	QmMapProgress::CPlayer Player;
	const auto Estimate = MoveProgressPlayer(Player, Map, 6);
	ASSERT_TRUE(Estimate.m_Valid);
	EXPECT_FLOAT_EQ(Estimate.m_Progress, 0.6f);
}

TEST(QmMapProgress, MainAndDummyCheckpointStatesAreIndependent)
{
	auto Map = MakeProgressLine(9);
	Map.SetTile(1, QmMapProgress::MakeTile(ENTITY_OFFSET + ENTITY_SPAWN));
	Map.SetTile(2, QmMapProgress::MakeTile(TILE_AIR, TILE_AIR, TILE_TELECHECKIN, 0));
	Map.SetTile(3, QmMapProgress::MakeTile(TILE_SOLID));
	Map.SetTile(6, QmMapProgress::MakeTile(TILE_AIR, TILE_AIR, TILE_TELECHECKOUT, 2));
	Map.Finalize();
	QmMapProgress::CPlayer Main;
	QmMapProgress::CPlayer Dummy;
	EXPECT_TRUE(MoveProgressPlayer(Main, Map, 1, 2).m_Valid);
	EXPECT_FALSE(MoveProgressPlayer(Dummy, Map, 1, 0).m_Valid);
	EXPECT_FALSE(MoveProgressPlayer(Main, Map, 1, 0).m_Valid);
	EXPECT_TRUE(MoveProgressPlayer(Dummy, Map, 1, 2).m_Valid);
}

TEST(QmMapProgress, OneWayRestrictionsAreRespectedAndEmptyMapsStayUnknown)
{
	auto Map = MakeProgressLine(5);
	Map.SetTile(2, QmMapProgress::MakeTile(TILE_AIR, TILE_AIR, 0, 0, CANTMOVE_RIGHT));
	Map.Finalize();
	QmMapProgress::CField Field;
	Field.Start(Map, 0);
	while(!Field.Complete())
		Field.Step(Map, 1);
	EXPECT_EQ(Field.Length(0), -1);
	QmMapProgress::CMap Empty(1, 1);
	Empty.Finalize();
	QmMapProgress::CPlayer Player;
	EXPECT_FALSE(MoveProgressPlayer(Player, Empty, 0).m_Valid);
}

TEST(QmMapTerrain, CubicFalloffUsesExactEuclideanDistanceAndInclusiveRadius)
{
	QmMapProgress::CMap Map(25, 6);
	Map.SetTile(0, QmMapProgress::MakeTile(TILE_AIR, TILE_FREEZE));
	Map.Finalize();
	EXPECT_EQ(Map.Tile(0).m_Penalty, 500000);
	EXPECT_EQ(Map.Tile(1).m_Penalty, 100000);
	EXPECT_EQ(Map.Tile(26).m_Penalty, 88081);
	EXPECT_EQ(Map.Tile(27).m_Penalty, 67313);
	EXPECT_EQ(Map.Tile(4 * 25 + 3).m_Penalty, 21600);
	EXPECT_EQ(Map.Tile(10).m_Penalty, 100);
	EXPECT_EQ(Map.Tile(25 + 10).m_Penalty, 0);
}

TEST(QmMapTerrain, StrongestHazardWinsWithoutStackingOrDoubleCountingRisk)
{
	QmMapProgress::CMap Map(24, 3);
	Map.SetTile(0, QmMapProgress::MakeTile(TILE_DEATH));
	Map.SetTile(1, QmMapProgress::MakeTile(TILE_LFREEZE));
	Map.SetTile(24, QmMapProgress::MakeTile(TILE_DFREEZE));
	Map.SetTile(26, QmMapProgress::MakeTile(TILE_NOHOOK));
	Map.Finalize();
	EXPECT_EQ(Map.Tile(1).m_Penalty, 1000000);
	EXPECT_EQ(Map.Tile(24).m_Penalty, 1000000);
	EXPECT_EQ(Map.Tile(20).m_Penalty, 125);
	EXPECT_EQ(Map.Tile(21).m_Penalty, 0);

	auto Line = MakeProgressLine(5);
	Line.SetTile(1, QmMapProgress::MakeTile(TILE_FREEZE));
	Line.SetTile(3, QmMapProgress::MakeTile(TILE_AIR, TILE_DFREEZE));
	Line.Finalize();
	EXPECT_EQ(Line.Tile(2).m_Penalty, 100000);
}

TEST(QmMapTerrain, FloorsDoNotRepelAndCeilingsAndSideWallsDo)
{
	QmMapProgress::CMap Map(10, 3);
	Map.SetTile(10, QmMapProgress::MakeTile(TILE_START));
	Map.SetTile(19, QmMapProgress::MakeTile(TILE_FINISH));
	for(int X = 0; X < 10; ++X)
		Map.SetTile(20 + X, QmMapProgress::MakeTile(X % 2 ? TILE_SOLID : TILE_NOHOOK));
	Map.Finalize();
	QmMapProgress::CField Field;
	Field.Start(Map, 0);
	Field.Step(Map, 100);
	EXPECT_EQ(Field.Cost(10).m_Effort, 9000);
	EXPECT_EQ(Field.Cost(10).m_Unsupported, 0);
	EXPECT_EQ(Field.Length(10), 9);

	QmMapProgress::CMap Wall(10, 3);
	Wall.SetTile(10, QmMapProgress::MakeTile(TILE_AIR, TILE_NOHOOK));
	Wall.Finalize();
	EXPECT_EQ(Wall.Tile(0).m_Penalty, 0);
	EXPECT_EQ(Wall.Tile(1).m_Penalty, 0);
	EXPECT_EQ(Wall.Tile(11).m_Penalty, 10000);
	EXPECT_EQ(Wall.Tile(20).m_Penalty, 10000);
	EXPECT_EQ(Wall.Tile(15).m_Penalty, 80);
	EXPECT_EQ(Wall.Tile(16).m_Penalty, 0);
}

TEST(QmMapTerrain, UnfreezeTilesAndStopperDoNotAddTerrainCost)
{
	auto Map = MakeProgressLine(5);
	Map.SetTile(1, QmMapProgress::MakeTile(TILE_UNFREEZE, TILE_DUNFREEZE));
	Map.SetTile(2, QmMapProgress::MakeTile(TILE_LUNFREEZE, TILE_AIR, 0, 0, CANTMOVE_DOWN));
	Map.Finalize();
	QmMapProgress::CField Field;
	Field.Start(Map, 0);
	Field.Step(Map, 10);
	EXPECT_EQ(Field.Cost(0).m_Effort, 4000);
	EXPECT_EQ(Field.Cost(0).m_Unsupported, 3);
}

TEST(QmMapTerrain, SlightlyLongerDryRouteAvoidsTheWaterEdge)
{
	QmMapProgress::CMap Map(9, 3);
	Map.SetTile(9, QmMapProgress::MakeTile(TILE_START));
	Map.SetTile(17, QmMapProgress::MakeTile(TILE_FINISH));
	for(int X = 1; X < 8; ++X)
		Map.SetTile(X, QmMapProgress::MakeTile(TILE_FREEZE));
	Map.Finalize();
	QmMapProgress::CField Field;
	Field.Start(Map, 0);
	Field.Step(Map, 128);
	EXPECT_EQ(Field.Length(9), 10);
	EXPECT_EQ(Field.Next(9), 18);
	EXPECT_EQ(Field.Cost(9).m_Risk, 0);
	EXPECT_EQ(Field.Cost(9).m_Water, 0);
}

TEST(QmMapTerrain, WideCorridorMovesAwayFromBothBanksAcrossBudgetsAndBlockEdges)
{
	constexpr int Width = 530;
	const auto MakeCorridor = [] {
		QmMapProgress::CMap Map(Width, 13);
		for(int X = 0; X < Width; ++X)
		{
			Map.SetTile(X, QmMapProgress::MakeTile(TILE_FREEZE));
			Map.SetTile(12 * Width + X, QmMapProgress::MakeTile(TILE_LFREEZE));
		}
		Map.SetTile(Width, QmMapProgress::MakeTile(TILE_START));
		Map.SetTile(2 * Width - 1, QmMapProgress::MakeTile(TILE_FINISH));
		return Map;
	};
	auto Map = MakeCorridor();
	auto Sliced = MakeCorridor();
	Map.Finalize();
	for(int I = 0; I < Sliced.Size() * 4 && !Sliced.Finalized(); ++I)
		Sliced.FinalizeStep(1);
	ASSERT_TRUE(Sliced.Ready());
	QmMapProgress::CField Full, Partial;
	Full.Start(Map, 0);
	Partial.Start(Sliced, 0);
	Full.Step(Map, Map.Size() * 5);
	for(int I = 0; I < Sliced.Size() * 5 && !Partial.Complete(); ++I)
		Partial.Step(Sliced, 1);
	std::vector<int> vFull, vPartial;
	ASSERT_TRUE(Full.BuildRoute(Width, vFull));
	ASSERT_TRUE(Partial.BuildRoute(Width, vPartial));
	EXPECT_EQ(vFull, vPartial);
	EXPECT_EQ(Full.Cost(Width), Partial.Cost(Width));
	EXPECT_NE(std::find(vFull.begin(), vFull.end(), 6 * Width + 256), vFull.end());
	EXPECT_EQ(Full.Length(Width), Width - 1 + 10);
}

TEST(QmMapTerrain, OneWayPassageThroughFreezeCountsOnlyEnteredTiles)
{
	auto Map = MakeProgressLine(5);
	Map.SetTile(1, QmMapProgress::MakeTile(TILE_AIR, TILE_AIR, 0, 0, CANTMOVE_LEFT));
	Map.SetTile(2, QmMapProgress::MakeTile(TILE_DFREEZE));
	Map.Finalize();
	QmMapProgress::CField Field;
	Field.Start(Map, 0);
	Field.Step(Map, 32);
	EXPECT_EQ(Field.Length(0), 4);
	EXPECT_EQ(Field.Cost(0).m_Water, 1);
	EXPECT_EQ(Field.Cost(1).m_Effort - Field.Cost(2).m_Effort, 501000);
	EXPECT_EQ(Field.Cost(2).m_Effort - Field.Cost(3).m_Effort, 101000);
	EXPECT_EQ(Field.Cost(2).m_Risk, 0);
	EXPECT_EQ(Field.Cost(4), QmMapProgress::SRouteCost::Zero());
}

TEST(QmMapTerrain, MultiExitTeleportPaysOnlyLandingPenaltyAndCannotWalkPastInput)
{
	auto Map = MakeProgressLine(15);
	Map.SetTile(1, QmMapProgress::MakeTile(TILE_AIR, TILE_AIR, TILE_TELEIN, 3));
	Map.SetTile(2, QmMapProgress::MakeTile(TILE_FINISH));
	Map.SetTile(3, QmMapProgress::MakeTile(TILE_SOLID));
	Map.SetTile(4, QmMapProgress::MakeTile(TILE_AIR, TILE_AIR, TILE_TELEOUT, 3));
	Map.SetTile(8, QmMapProgress::MakeTile(TILE_FREEZE, TILE_AIR, TILE_TELEOUT, 3));
	Map.Finalize();
	QmMapProgress::CField Field;
	Field.Start(Map, 0);
	for(int I = 0; I < 64 && !Field.Complete(); ++I)
		Field.Step(Map, 1);
	ASSERT_EQ(Field.Next(1), 8);
	EXPECT_EQ(Field.Cost(1).m_Effort - Field.Cost(8).m_Effort, 500000);
	EXPECT_EQ(Field.Length(1), Field.Length(8));
	EXPECT_EQ(Field.Length(0), 7);
}

TEST(QmMapTerrain, EffortAndLengthSaturateBeforeOverflow)
{
	using QmMapProgress::SRouteCost;
	const SRouteCost Infinite;
	EXPECT_EQ(Infinite.AddTile(false, false, 0, true), Infinite);
	auto Cost = SRouteCost::Zero();
	Cost.m_Effort = QmMapProgress::EFFORT_INF - 1000;
	EXPECT_EQ(Cost.AddTile(false, false, 0, false), Infinite);
	EXPECT_EQ(Cost.AddTile(false, false, 0, false, true), Cost);
	Cost = SRouteCost::Zero();
	Cost.m_Length = QmMapProgress::INF - 1;
	EXPECT_EQ(Cost.AddTile(false, false, 0, true), Infinite);
	Cost = SRouteCost::Zero();
	for(int I = 0; I < 5000; ++I)
		Cost = Cost.AddTile(true, true, 1000000, false);
	EXPECT_EQ(Cost.m_Effort, 5005000000LL);
	EXPECT_EQ(Cost.m_Risk, 5000);
	EXPECT_EQ(Cost.m_Water, 5000);
}

TEST(QmGoresRelativeProgress, DistanceViewRejectsUnreachableAndOutOfBoundsTiles)
{
	const int aDistances[]{0, QmMapProgress::INF, 37};
	CQmGores::SGoresDistanceView View;
	EXPECT_FALSE(View);
	EXPECT_EQ(View.DistanceAt(0), -1);
	View.m_Distances = aDistances;
	EXPECT_EQ(View.DistanceAt(-1), -1);
	EXPECT_EQ(View.DistanceAt(0), 0);
	EXPECT_EQ(View.DistanceAt(1), -1);
	EXPECT_EQ(View.DistanceAt(2), 37);
	EXPECT_EQ(View.DistanceAt(3), -1);
}

TEST(QmGoresRelativeProgress, PanelTracksRelativeOrderDeathsAndPreviewExitWithoutWaitingForSnapshot)
{
	using namespace QmGoresRelativeProgress;
	CPanelSummary Panel;
	CPanelSummary::SView View{0, 1, 50, {}, 1};
	const std::array<int, 3> aIds{1, 3, 5};
	std::array<int, 6> aDistance{0, 43, 0, 48, 0, 55};
	bool Frozen = false;
	const auto Read = [&](int Id) -> std::optional<SPlayerSample> {
		if(aDistance[Id] < 0)
			return std::nullopt;
		return SPlayerSample{Id, 1, aDistance[Id], Id == 3 && Frozen};
	};
	const auto &First = Panel.Prepare(View, aIds, Read);
	ASSERT_EQ(First.m_AheadCount, 2);
	EXPECT_EQ(First.m_aAhead[0].m_ClientId, 3);
	EXPECT_EQ(Panel.Prepare(View, aIds, Read).m_BehindCount, 1);
	Frozen = true;
	EXPECT_TRUE(Panel.Prepare(View, aIds, Read).m_aAhead[0].m_Frozen);
	View.m_Filter.m_UnfrozenOnly = true;
	EXPECT_EQ(Panel.Prepare(View, aIds, Read).m_AheadCount, 1);
	aDistance[1] = -1;
	EXPECT_EQ(Panel.Prepare(View, aIds, Read).m_AheadCount, 0);
	View.m_ReferenceDistance = 60;
	View.m_VisibleTees = 0;
	EXPECT_EQ(Panel.Prepare(View, aIds, Read).m_AheadCount, 1);
	View.m_VisibleTees = 1;
	EXPECT_EQ(Panel.Prepare(View, aIds, Read).m_aAhead[0].m_ClientId, 5);
	EXPECT_EQ(Panel.Preview(true).m_BehindCount, 3);
	const auto &Resumed = Panel.Prepare(View, aIds, Read);
	EXPECT_EQ(Resumed.m_BehindCount, 0);
	EXPECT_EQ(Resumed.m_aAhead[0].m_ClientId, 5);
}

TEST(QmGoresRelativeProgress, VisibilityRespectsGoresModeAndTeamOnly)
{
	EXPECT_FALSE(QmGoresRelativeProgress::IsPanelVisible(false, true, 1, false));
	EXPECT_FALSE(QmGoresRelativeProgress::IsPanelVisible(true, false, 1, false));
	EXPECT_FALSE(QmGoresRelativeProgress::IsPanelVisible(true, true, -1, false));
	EXPECT_FALSE(QmGoresRelativeProgress::IsPanelVisible(true, true, NUM_DDRACE_TEAMS, false));
	EXPECT_TRUE(QmGoresRelativeProgress::IsPanelVisible(true, true, TEAM_FLOCK, false));
	EXPECT_FALSE(QmGoresRelativeProgress::IsPanelVisible(true, true, TEAM_FLOCK, true));
	EXPECT_TRUE(QmGoresRelativeProgress::IsPanelVisible(true, true, 1, true));
}

TEST(QmGoresRelativeProgress, SplitsAndOrdersAheadAndBehindByDistanceDelta)
{
	const QmGoresRelativeProgress::SPlayerSample aSamples[] = {
		{0, 1, 50, false}, // 自己：排除
		{1, 1, 20, false}, // 前面 30
		{2, 1, 40, false}, // 前面 10
		{3, 1, 50, false}, // 同距：不计
		{4, 1, 80, true}, // 后面 30（冻结）
		{5, 1, 60, false}, // 后面 10
		{6, 2, 10, false}, // 其他队：排除
		{7, 1, -1, false}, // 无效距离：排除
		{8, 1, QmMapProgress::INF, false}, // 不可达：排除
	};
	QmGoresRelativeProgress::SFilter Filter;
	Filter.m_TeamOnly = true;
	Filter.m_UnfrozenOnly = false;

	const auto Summary = QmGoresRelativeProgress::BuildSummary(0, 1, 50, aSamples, Filter);
	ASSERT_EQ(Summary.m_AheadCount, 2);
	EXPECT_EQ(Summary.m_aAhead[0].m_ClientId, 2);
	EXPECT_EQ(Summary.m_aAhead[0].m_DistanceDelta, 10);
	EXPECT_EQ(Summary.m_aAhead[1].m_ClientId, 1);
	EXPECT_EQ(Summary.m_aAhead[1].m_DistanceDelta, 30);

	ASSERT_EQ(Summary.m_BehindCount, 2);
	EXPECT_EQ(Summary.m_aBehind[0].m_ClientId, 5);
	EXPECT_EQ(Summary.m_aBehind[0].m_DistanceDelta, 10);
	EXPECT_FALSE(Summary.m_aBehind[0].m_Frozen);
	EXPECT_EQ(Summary.m_aBehind[1].m_ClientId, 4);
	EXPECT_EQ(Summary.m_aBehind[1].m_DistanceDelta, 30);
	EXPECT_TRUE(Summary.m_aBehind[1].m_Frozen);
}

TEST(QmGoresRelativeProgress, UnfrozenOnlyFilterExcludesFrozenTees)
{
	const QmGoresRelativeProgress::SPlayerSample aSamples[] = {
		{1, TEAM_FLOCK, 15, true},
		{2, TEAM_FLOCK, 25, false},
		{3, TEAM_FLOCK, 70, true},
		{4, TEAM_FLOCK, 80, false},
	};
	QmGoresRelativeProgress::SFilter Filter;
	Filter.m_TeamOnly = false;
	Filter.m_UnfrozenOnly = true;

	const auto Summary = QmGoresRelativeProgress::BuildSummary(0, TEAM_FLOCK, 50, aSamples, Filter);
	ASSERT_EQ(Summary.m_AheadCount, 1);
	EXPECT_EQ(Summary.m_aAhead[0].m_ClientId, 2);
	ASSERT_EQ(Summary.m_BehindCount, 1);
	EXPECT_EQ(Summary.m_aBehind[0].m_ClientId, 4);
}

TEST(QmGoresRelativeProgress, DisplayModeAndHudEditorTokenRoundTrip)
{
	EXPECT_EQ(QmGoresRelativeProgress::ResolveDisplayMode(0), QmGoresRelativeProgress::EDisplayMode::COUNT);
	EXPECT_EQ(QmGoresRelativeProgress::ResolveDisplayMode(1), QmGoresRelativeProgress::EDisplayMode::TEES);
	EXPECT_EQ(QmGoresRelativeProgress::ResolveDisplayMode(99), QmGoresRelativeProgress::EDisplayMode::COUNT);

	const char *pToken = QmHudEditor::ElementToken(EHudEditorElement::GoresRelativeProgress);
	EXPECT_STREQ(pToken, "gores_relative_progress");
	EXPECT_EQ(QmHudEditor::ElementFromToken(pToken), static_cast<int>(EHudEditorElement::GoresRelativeProgress));
}

TEST(QmMapProgress, SparseScanKeepsDefaultAirAcrossUnwrittenRowsAndRestarts)
{
	constexpr int Width = 2101;
	QmMapProgress::CMap Map(Width, 1);
	Map.SetTile(4, QmMapProgress::MakeTile(TILE_FINISH));
	Map.SetTile(0, QmMapProgress::MakeTile(TILE_START));
	EXPECT_FALSE(Map.Tile(Width - 1).Blocked());
	Map.FinalizeStep(5);
	ASSERT_FALSE(Map.Finalized());
	Map.Finalize();
	ASSERT_TRUE(Map.Ready());

	QmMapProgress::CField Field;
	Field.Start(Map, 0);
	Field.Step(Map, Width);
	ASSERT_TRUE(Field.Settled(Width - 1));
	EXPECT_EQ(Field.Length(Width - 1), Width - 5);
	Field.Start(Map, 1);
	EXPECT_FALSE(Field.Settled(Width - 1));
	EXPECT_EQ(Field.Next(Width - 1), -1);
	Field.Step(Map, 8);
	EXPECT_TRUE(Field.Settled(4));
	EXPECT_EQ(Field.Length(Width - 1), -1);
	Field.Step(Map, Width);
	std::vector<int> vRoute;
	ASSERT_TRUE(Field.BuildRoute(Width - 1, vRoute));
	EXPECT_EQ(vRoute.size(), (size_t)Width - 4);
	EXPECT_EQ(vRoute.back(), 4);
}

TEST(QmGoresRelativeProgress, LimitedAvatarRowsKeepFullCountsAndNearestPlayers)
{
	const QmGoresRelativeProgress::SPlayerSample aSamples[] = {
		{1, 2, 20}, {2, 2, 48, true}, {3, 2, 60}, {4, 2, 52}, {5, 1, 51}};
	const auto Counts = QmGoresRelativeProgress::BuildSummary(0, 2, 50, aSamples, {}, 0);
	EXPECT_EQ(Counts.m_AheadCount, 2);
	EXPECT_EQ(Counts.m_BehindCount, 2);
	const auto Avatars = QmGoresRelativeProgress::BuildSummary(0, 2, 50, aSamples, {}, 1);
	EXPECT_EQ(Avatars.m_AheadCount, 2);
	EXPECT_EQ(Avatars.m_BehindCount, 2);
	EXPECT_EQ(Avatars.m_aAhead[0].m_ClientId, 2);
	EXPECT_TRUE(Avatars.m_aAhead[0].m_Frozen);
	EXPECT_EQ(Avatars.m_aBehind[0].m_ClientId, 4);
}
