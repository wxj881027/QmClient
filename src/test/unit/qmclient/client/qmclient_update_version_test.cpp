// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include <game/client/components/qmclient/update_version.h>

#include <gtest/gtest.h>

TEST(QmClientUpdateVersion, TreatsHigherRemoteVersionAsUpdate)
{
	EXPECT_TRUE(IsQmClientRemoteVersionNewer("2.62.6", "2.62.5"));
	EXPECT_TRUE(IsQmClientRemoteVersionNewer("v2.62.6", "2.62.5"));
}

TEST(QmClientUpdateVersion, DoesNotTreatEqualOrLowerRemoteVersionAsUpdate)
{
	EXPECT_FALSE(IsQmClientRemoteVersionNewer("2.62.5", "2.62.5"));
	EXPECT_FALSE(IsQmClientRemoteVersionNewer("2.62.4", "2.62.5"));
	EXPECT_FALSE(IsQmClientRemoteVersionNewer("v2.62.4 ", " 2.62.5"));
}

TEST(QmClientUpdateVersion, SupportsCompactAndFourPartVersions)
{
	EXPECT_FALSE(IsQmClientRemoteVersionNewer("3", "3.0"));
	EXPECT_TRUE(IsQmClientRemoteVersionNewer("v3.1", "3"));
	EXPECT_FALSE(IsQmClientRemoteVersionNewer("2.62", "2.62.0"));
	EXPECT_TRUE(IsQmClientRemoteVersionNewer("2.62.5.1", "2.62.5.0"));
}

TEST(QmClientUpdateVersion, DevelopmentBuildCanUpdateToMatchingStableBaseline)
{
	EXPECT_TRUE(IsQmClientRemoteVersionNewer("v3", "3", true, EQmClientUpdateBuild::DEVELOPMENT));
	EXPECT_TRUE(IsQmClientRemoteVersionNewer("3.1", "3", true, EQmClientUpdateBuild::DEVELOPMENT));
	EXPECT_FALSE(IsQmClientRemoteVersionNewer("3", "3", false));
	EXPECT_FALSE(IsQmClientRemoteVersionNewer("3", "3.1", true, EQmClientUpdateBuild::DEVELOPMENT));
}

TEST(QmClientUpdateVersion, IgnoresInvalidOrOverflowingRemoteVersions)
{
	EXPECT_FALSE(IsQmClientRemoteVersionNewer("2.62-beta", "2.62.4"));
	EXPECT_FALSE(IsQmClientRemoteVersionNewer("3.0.0-rc1", "2.62.4"));
	EXPECT_FALSE(IsQmClientRemoteVersionNewer("3.0.", "2.62.4"));
	EXPECT_FALSE(IsQmClientRemoteVersionNewer("999999999999", "2.62.4"));
	EXPECT_FALSE(IsQmClientRemoteVersionNewer("3.999999999999.0", "2.62.4"));
	EXPECT_FALSE(IsQmClientRemoteVersionNewer(nullptr, "2.62.4"));
}

TEST(QmClientUpdateVersion, PreviewUpdatesStayInTheirOptedInChannel)
{
	EXPECT_FALSE(IsQmClientRemoteVersionNewer("3.4-preview.1", "3.3"));
	EXPECT_TRUE(IsQmClientRemoteVersionNewer("3.4-preview.2", "3.4-preview.1", true));
	EXPECT_FALSE(IsQmClientRemoteVersionNewer("3.4-preview.2", "3.4-preview.2", true));
	EXPECT_FALSE(IsQmClientRemoteVersionNewer("3.4-preview.1", "3.4-preview.2", true));
}

TEST(QmClientUpdateVersion, FormalReleaseFollowsEveryPreviewOfTheSameVersion)
{
	EXPECT_TRUE(IsQmClientRemoteVersionNewer("3.3", "3.3-preview.99", true));
	EXPECT_FALSE(IsQmClientRemoteVersionNewer("3.3-preview.99", "3.3", true));
	EXPECT_FALSE(IsQmClientRemoteVersionNewer("3.3", "3.4-preview.1", true));
	EXPECT_TRUE(IsQmClientRemoteVersionNewer("3.10", "3.9"));
}

TEST(QmClientUpdateVersion, CandidateCanPromoteToMatchingStableButDoesNotRepeatItself)
{
	EXPECT_TRUE(IsQmClientRemoteVersionNewer("3.4", "3.4", false, EQmClientUpdateBuild::CANDIDATE, false));
	EXPECT_FALSE(IsQmClientRemoteVersionNewer("3.4", "3.4", false, EQmClientUpdateBuild::CANDIDATE, true));
	EXPECT_FALSE(IsQmClientRemoteVersionNewer("3.4", "3.4", false, EQmClientUpdateBuild::STABLE, true));
	EXPECT_TRUE(IsQmClientRemoteVersionNewer("3.5", "3.4", false, EQmClientUpdateBuild::CANDIDATE, true));
	EXPECT_FALSE(IsQmClientRemoteVersionNewer("3.4-preview.1", "3.4", false, EQmClientUpdateBuild::CANDIDATE, false));
}

TEST(QmClientUpdateVersion, PreviewSubscriptionDoesNotChangeInstalledBuild)
{
	EXPECT_FALSE(IsQmClientRemoteVersionNewer("v4.0", "4.0", true));
	EXPECT_FALSE(IsQmClientRemoteVersionNewer("4.0", "4.0", true, EQmClientUpdateBuild::STABLE, true));
	EXPECT_FALSE(IsQmClientRemoteVersionNewer("4.0", "4.0", true, EQmClientUpdateBuild::CANDIDATE, true));
	EXPECT_TRUE(IsQmClientRemoteVersionNewer("4.0", "4.0", true, EQmClientUpdateBuild::CANDIDATE));
	EXPECT_TRUE(IsQmClientRemoteVersionNewer("4.1-preview.1", "4.0", true));
}

TEST(QmClientUpdateVersion, RejectsMalformedPreviewVersions)
{
	for(const char *pVersion : {"3-preview.1", "3.3.0-preview.1", "3.3-preview.0", "3.3-preview.01", "3.3-preview.-1", "3.3-preview.2147483648", "3.3-preview.1junk"})
	{
		SQmClientVersion Version;
		EXPECT_FALSE(ParseQmClientVersion(pVersion, Version)) << pVersion;
	}
}
