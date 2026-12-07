#include <game/client/components/qmclient/ddnet_player_search_data.h>

#include <gtest/gtest.h>
#include <test/test.h>

#include <string_view>

TEST(QmDdnetPlayerSearchData, BuildsEncodedOfficialUrl)
{
	EXPECT_EQ(QmBuildDdnetPlayerSearchUrl("DoN"), "https://ddnet.org/players/?json2=DoN");
	EXPECT_EQ(QmBuildDdnetPlayerSearchUrl("wolf test&dummy"), "https://ddnet.org/players/?json2=wolf%20test%26dummy");
}

TEST(QmDdnetPlayerSearchData, ParsesExactPlayerAndTotalPoints)
{
	constexpr std::string_view Json = R"({"player":"DoN","points":{"rank":25673,"points":1493,"total":33865}})";
	SQmDdnetPlayerSearchResult Result;
	EXPECT_EQ(QmParseDdnetPlayerSearchResponse(Json, Result), EQmDdnetPlayerSearchStatus::READY);
	EXPECT_EQ(Result.m_PlayerName, "DoN");
	EXPECT_EQ(Result.m_Points, 1493);
}

TEST(QmDdnetPlayerSearchData, EmptyObjectMeansNotFound)
{
	SQmDdnetPlayerSearchResult Result;
	EXPECT_EQ(QmParseDdnetPlayerSearchResponse("{}", Result), EQmDdnetPlayerSearchStatus::NOT_FOUND);
	EXPECT_TRUE(Result.m_PlayerName.empty());
}

TEST(QmDdnetPlayerSearchData, RejectsMissingPointsAndInvalidJson)
{
	SQmDdnetPlayerSearchResult Result;
	EXPECT_EQ(QmParseDdnetPlayerSearchResponse(R"({"player":"DoN"})", Result), EQmDdnetPlayerSearchStatus::INVALID_RESPONSE);
	EXPECT_EQ(QmParseDdnetPlayerSearchResponse("not json", Result), EQmDdnetPlayerSearchStatus::INVALID_RESPONSE);
}
