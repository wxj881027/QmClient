#include <game/client/components/qmclient/map_history_session.h>

#include <gtest/gtest.h>

#include <array>

TEST(MapHistoryId, CurrentMapMatchesOnlyTheCompleteStoredIdentity)
{
	const auto Path = QmMapHistory::SessionMapIdView("另一名称", "maps/地图.map");
	EXPECT_TRUE(Path.Matches("path:maps/地图.map"));
	EXPECT_FALSE(Path.Matches("name:maps/地图.map"));
	EXPECT_FALSE(Path.Matches("path:maps/地图.map.bak"));
	EXPECT_FALSE(Path.Matches("path:maps/地图"));
	EXPECT_FALSE(Path.Matches("path"));
	EXPECT_FALSE(Path.Matches(""));
}

TEST(MapHistoryId, CurrentNameIsUsedOnlyWhenNoPathIsAvailable)
{
	for(const char *pPath : std::array<const char *, 2>{nullptr, ""})
	{
		const auto Name = QmMapHistory::SessionMapIdView("Map", pPath);
		EXPECT_TRUE(Name.Matches("name:Map"));
		EXPECT_FALSE(Name.Matches("name:map"));
		EXPECT_FALSE(Name.Matches("path:Map"));
	}
	for(const char *pName : std::array<const char *, 2>{nullptr, ""})
	{
		const auto Missing = QmMapHistory::SessionMapIdView(pName, "maps/Map.map");
		EXPECT_TRUE(Missing.Matches(""));
		EXPECT_FALSE(Missing.Matches("path:maps/Map.map"));
	}
}

TEST(MapHistoryId, NonemptyPathKeepsTheExistingPathIdentity)
{
	std::string Output = "old";
	ASSERT_TRUE(QmMapHistory::TrySessionMapId("Map", "maps/Map.map", Output));
	EXPECT_EQ(Output, "path:maps/Map.map");
}

TEST(MapHistoryId, MissingPathUsesTheExistingNameIdentity)
{
	for(const char *pPath : std::array<const char *, 2>{nullptr, ""})
	{
		std::string Output = "old";
		ASSERT_TRUE(QmMapHistory::TrySessionMapId("Map", pPath, Output));
		EXPECT_EQ(Output, "name:Map");
	}
}

TEST(MapHistoryId, MissingNameSuccessfullyClearsTheIdentityEvenWithAPath)
{
	for(const char *pName : std::array<const char *, 2>{nullptr, ""})
	{
		std::string Output = "old";
		ASSERT_TRUE(QmMapHistory::TrySessionMapId(pName, "maps/Map.map", Output));
		EXPECT_TRUE(Output.empty());
	}
}

TEST(MapHistoryId, MapIdentityPreservesUnicodeAndPathBytes)
{
	std::string Output;
	ASSERT_TRUE(QmMapHistory::TrySessionMapId("地图 \"甲\"", "maps/地图 \"甲\".map", Output));
	EXPECT_EQ(Output, "path:maps/地图 \"甲\".map");
}
