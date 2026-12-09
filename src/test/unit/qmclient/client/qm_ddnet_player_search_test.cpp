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

TEST(QmDdnetPlayerSearchData, ZeroPointsLeavesSubmittedNameAvailableToFollow)
{
	SQmDdnetPlayerSearchResult Result;
	Result.m_Query = "NewbieZero";
	Result.m_Status = QmParseDdnetPlayerSearchResponse(R"({"player":"NewbieZero","points":{"points":0}})", Result);
	const auto Candidate = QmDdnetPlayerFollowCandidate(Result, "NewbieZero");
	EXPECT_STREQ(Candidate.m_pName, "NewbieZero");
	ASSERT_TRUE(Candidate.m_Points.has_value());
	EXPECT_EQ(*Candidate.m_Points, 0);
}

TEST(QmDdnetPlayerSearchData, UnlistedPlayerCanStillBeFollowedBySubmittedName)
{
	SQmDdnetPlayerSearchResult Result;
	Result.m_Query = "Unlisted";
	Result.m_Status = QmParseDdnetPlayerSearchResponse("{}", Result);
	const auto Candidate = QmDdnetPlayerFollowCandidate(Result, " Unlisted ");
	EXPECT_STREQ(Candidate.m_pName, "Unlisted");
	EXPECT_FALSE(Candidate.m_Points.has_value());
	EXPECT_EQ(Candidate.m_Status, EQmDdnetPlayerSearchStatus::NOT_FOUND);
}

TEST(QmDdnetPlayerSearchData, PendingOrFailedLookupDoesNotRemoveLocalCandidate)
{
	for(const auto Status : {EQmDdnetPlayerSearchStatus::FETCHING, EQmDdnetPlayerSearchStatus::HTTP_ERROR, EQmDdnetPlayerSearchStatus::INVALID_RESPONSE})
	{
		SCOPED_TRACE(static_cast<int>(Status));
		SQmDdnetPlayerSearchResult Result;
		Result.m_Query = "LocalTee";
		Result.m_Status = Status;
		const auto Candidate = QmDdnetPlayerFollowCandidate(Result, "LocalTee");
		EXPECT_STREQ(Candidate.m_pName, "LocalTee");
		EXPECT_FALSE(Candidate.m_Points.has_value());
		EXPECT_EQ(Candidate.m_Status, Status);
	}
}

TEST(QmDdnetPlayerSearchData, ChangingInputHidesThePreviousCandidate)
{
	SQmDdnetPlayerSearchResult Result;
	Result.m_Query = "Previous";
	Result.m_Status = EQmDdnetPlayerSearchStatus::FETCHING;
	EXPECT_EQ(QmDdnetPlayerFollowCandidate(Result, "Next").m_pName, nullptr);
	EXPECT_EQ(QmDdnetPlayerFollowCandidate(Result, "").m_pName, nullptr);
	EXPECT_EQ(QmDdnetPlayerFollowCandidate({}, "Never submitted").m_pName, nullptr);
}

TEST(QmDdnetPlayerSearchData, DifferentProfileCannotChangeTheFollowNameOrPoints)
{
	SQmDdnetPlayerSearchResult Result;
	Result.m_Query = "LocalTee";
	Result.m_Status = QmParseDdnetPlayerSearchResponse(R"({"player":"AnotherTee","points":{"points":42}})", Result);
	const auto Candidate = QmDdnetPlayerFollowCandidate(Result, "LocalTee");
	EXPECT_STREQ(Candidate.m_pName, "LocalTee");
	EXPECT_FALSE(Candidate.m_Points.has_value());
	EXPECT_EQ(Candidate.m_Status, EQmDdnetPlayerSearchStatus::INVALID_RESPONSE);
}
