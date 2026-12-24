#include <game/client/components/qmclient/update_catalog.h>
#include <game/client/components/qmclient/update_sources.h>

#include <gtest/gtest.h>

#include <cstring>

TEST(QmUpdateSpeed, ContinuousSlowProgressSwitchesOnlyWhenAnAlternativeExists)
{
	qm_update::CDownloadSpeedMonitor Monitor;
	Monitor.Begin(0);
	EXPECT_FALSE(Monitor.ShouldSwitch(4.9, 4.9 * 40 * 1024, 100 * 1024 * 1024, 1024 * 1024));
	EXPECT_TRUE(Monitor.ShouldSwitch(5, 5 * 40 * 1024, 100 * 1024 * 1024, 1024 * 1024));
	EXPECT_FALSE(Monitor.ShouldSwitch(10, 10 * 40 * 1024, 100 * 1024 * 1024, 0));
}

TEST(QmUpdateSpeed, HealthyLongDownloadsHaveNoTotalTimeLimit)
{
	qm_update::CDownloadSpeedMonitor Monitor;
	Monitor.Begin(0);
	for(int Second = 1; Second <= 2000; ++Second)
		EXPECT_FALSE(Monitor.ShouldSwitch(Second, Second * 512.0 * 1024, 0, 1024 * 1024));
}

TEST(QmUpdateSpeed, ShortPauseAndRecoveryDoNotSwitchSources)
{
	qm_update::CDownloadSpeedMonitor Monitor;
	Monitor.Begin(0);
	EXPECT_FALSE(Monitor.ShouldSwitch(2, 1024 * 1024, 100 * 1024 * 1024, 1024 * 1024));
	EXPECT_FALSE(Monitor.ShouldSwitch(4, 1024 * 1024, 100 * 1024 * 1024, 1024 * 1024));
	EXPECT_FALSE(Monitor.ShouldSwitch(5, 2 * 1024 * 1024, 100 * 1024 * 1024, 1024 * 1024));
	EXPECT_TRUE(Monitor.ShouldSwitch(10, 2.1 * 1024 * 1024, 100 * 1024 * 1024, 1024 * 1024));
}

TEST(QmUpdateSpeed, NearCompletionDoesNotDiscardTheWholePackage)
{
	qm_update::CDownloadSpeedMonitor Monitor;
	Monitor.Begin(0);
	EXPECT_FALSE(Monitor.ShouldSwitch(5, 100 * 1024, 200 * 1024, 1024 * 1024, true));
}

TEST(QmUpdateSpeed, SlowerAlternativeDoesNotDiscardTheCurrentPackage)
{
	qm_update::CDownloadSpeedMonitor Monitor;
	Monitor.Begin(0);
	EXPECT_FALSE(Monitor.ShouldSwitch(5, 5 * 40 * 1024, 100 * 1024 * 1024, 20 * 1024));
	EXPECT_FALSE(Monitor.ShouldSwitch(10, 10 * 40 * 1024, 100 * 1024 * 1024, 80 * 1024));
}

TEST(QmUpdateSpeed, NewTransferStartsWithAFreshWindow)
{
	qm_update::CDownloadSpeedMonitor Monitor;
	Monitor.Begin(0);
	EXPECT_TRUE(Monitor.ShouldSwitch(5, 1024, 0, 1024 * 1024));
	Monitor.Begin(25);
	EXPECT_FALSE(Monitor.ShouldSwitch(29.9, 1024, 0, 1024 * 1024));
	EXPECT_TRUE(Monitor.ShouldSwitch(30, 1024, 0, 1024 * 1024));
}

TEST(QmUpdateSpeed, OfficialBelow100KiBSwitchesWithoutRequiringTwiceTheSpeed)
{
	qm_update::CDownloadSpeedMonitor Monitor;
	Monitor.Begin(0);
	EXPECT_TRUE(Monitor.ShouldSwitch(5, 5 * 99 * 1024, 100 * 1024 * 1024, 100 * 1024, true));
	Monitor.Begin(0);
	EXPECT_FALSE(Monitor.ShouldSwitch(5, 5 * 100 * 1024, 100 * 1024 * 1024, 1024 * 1024, true));
	Monitor.Begin(0);
	EXPECT_FALSE(Monitor.ShouldSwitch(5, 5 * 99 * 1024, 100 * 1024 * 1024, 0, true));
}

TEST(QmUpdateSpeed, SegmentRetryProgressRegressionStartsANewWindow)
{
	qm_update::CDownloadSpeedMonitor Monitor;
	Monitor.Begin(0);
	EXPECT_FALSE(Monitor.ShouldSwitch(5, 5 * 512 * 1024, 0, 1024 * 1024));
	EXPECT_FALSE(Monitor.ShouldSwitch(6, 1024, 0, 1024 * 1024));
	EXPECT_FALSE(Monitor.ShouldSwitch(10.9, 1024, 0, 1024 * 1024));
	EXPECT_TRUE(Monitor.ShouldSwitch(11, 2048, 0, 1024 * 1024));
}

TEST(QmUpdateSpeed, RegressionWithinFirstWindowWaitsFiveSecondsFromCurrentBytes)
{
	qm_update::CDownloadSpeedMonitor Monitor;
	Monitor.Begin(0);
	EXPECT_FALSE(Monitor.ShouldSwitch(4, 800 * 1024, 0, 1024 * 1024));
	EXPECT_FALSE(Monitor.ShouldSwitch(4.1, 0, 0, 1024 * 1024));
	EXPECT_FALSE(Monitor.ShouldSwitch(5, 200 * 1024, 0, 1024 * 1024));
	EXPECT_FALSE(Monitor.ShouldSwitch(9, 200 * 1024, 0, 1024 * 1024));
	EXPECT_TRUE(Monitor.ShouldSwitch(9.1, 200 * 1024, 0, 1024 * 1024));
}

TEST(QmUpdateSpeed, RegressionAbovePreviousWindowBaselineUsesRetainedSegmentBytes)
{
	qm_update::CDownloadSpeedMonitor Monitor;
	Monitor.Begin(0);
	EXPECT_FALSE(Monitor.ShouldSwitch(5, 600 * 1024, 0, 1024 * 1024));
	EXPECT_FALSE(Monitor.ShouldSwitch(8, 1800 * 1024, 0, 1024 * 1024));
	EXPECT_FALSE(Monitor.ShouldSwitch(9, 1200 * 1024, 0, 1024 * 1024));
	EXPECT_FALSE(Monitor.ShouldSwitch(10, 1400 * 1024, 0, 1024 * 1024));
	EXPECT_FALSE(Monitor.ShouldSwitch(13.9, 1400 * 1024, 0, 1024 * 1024));
	EXPECT_TRUE(Monitor.ShouldSwitch(14, 1400 * 1024, 0, 1024 * 1024));
}

TEST(QmUpdateSpeed, ConsecutiveRegressionsRestartWindowUntilProgressStabilizes)
{
	qm_update::CDownloadSpeedMonitor Monitor;
	Monitor.Begin(0);
	EXPECT_FALSE(Monitor.ShouldSwitch(4, 800 * 1024, 0, 1024 * 1024));
	EXPECT_FALSE(Monitor.ShouldSwitch(5, 600 * 1024, 0, 1024 * 1024));
	EXPECT_FALSE(Monitor.ShouldSwitch(9, 400 * 1024, 0, 1024 * 1024));
	EXPECT_FALSE(Monitor.ShouldSwitch(10, 400 * 1024, 0, 1024 * 1024));
	EXPECT_FALSE(Monitor.ShouldSwitch(13, 200 * 1024, 0, 1024 * 1024));
	EXPECT_FALSE(Monitor.ShouldSwitch(17.9, 200 * 1024, 0, 1024 * 1024));
	EXPECT_TRUE(Monitor.ShouldSwitch(18, 200 * 1024, 0, 1024 * 1024));
}

TEST(QmUpdateSpeed, BeginClearsPreviousObservationAndNonzeroWindowBaseline)
{
	qm_update::CDownloadSpeedMonitor Monitor;
	Monitor.Begin(0);
	EXPECT_FALSE(Monitor.ShouldSwitch(5, 600 * 1024, 0, 1024 * 1024));
	EXPECT_FALSE(Monitor.ShouldSwitch(6, 400 * 1024, 0, 1024 * 1024));
	Monitor.Begin(20);
	EXPECT_FALSE(Monitor.ShouldSwitch(24, 100 * 1024, 0, 1024 * 1024));
	EXPECT_TRUE(Monitor.ShouldSwitch(25, 200 * 1024, 0, 1024 * 1024));
}

TEST(QmUpdateSpeed, RegressionWindowPreservesSpeedThresholdAndCompletionBoundary)
{
	qm_update::CDownloadSpeedMonitor Monitor;
	Monitor.Begin(0);
	EXPECT_FALSE(Monitor.ShouldSwitch(4, 800 * 1024, 0, 1024 * 1024, true));
	EXPECT_FALSE(Monitor.ShouldSwitch(5, 200 * 1024, 0, 1024 * 1024, true));
	EXPECT_FALSE(Monitor.ShouldSwitch(10, 700 * 1024, 0, 1024 * 1024, true));
	EXPECT_FALSE(Monitor.ShouldSwitch(15, 1195 * 1024, 1451 * 1024, 1024 * 1024, true));
	EXPECT_TRUE(Monitor.ShouldSwitch(20, 1690 * 1024, 1946 * 1024 + 1, 1024 * 1024, true));
}

TEST(QmUpdateSpeed, DisplaySpeedIgnoresShortFramesAndResetsOnRegression)
{
	qm_update::CDownloadSpeedTracker Tracker;
	Tracker.Update(0, 0);
	Tracker.Update(0.1, 100 * 1024);
	EXPECT_EQ(Tracker.Speed(), 0);
	Tracker.Update(0.5, 500 * 1024);
	EXPECT_DOUBLE_EQ(Tracker.Speed(), 1024000);
	Tracker.Update(1.0, 100 * 1024);
	EXPECT_EQ(Tracker.Speed(), 0);
	Tracker.Update(1.5, 200 * 1024);
	EXPECT_DOUBLE_EQ(Tracker.Speed(), 204800);
	Tracker.Update(2.0, 200 * 1024);
	EXPECT_DOUBLE_EQ(Tracker.Speed(), 122880);
}

TEST(QmUpdateSpeed, DisplaySpeedUsesDecimalMBAndFallsBackToKB)
{
	char aBuffer[32];
	qm_update::FormatDownloadSpeed(0.0, aBuffer, sizeof(aBuffer));
	EXPECT_STREQ(aBuffer, "0 KB/s");
	qm_update::FormatDownloadSpeed(500.0, aBuffer, sizeof(aBuffer));
	EXPECT_STREQ(aBuffer, "0.50 KB/s");
	qm_update::FormatDownloadSpeed(2500.0, aBuffer, sizeof(aBuffer));
	EXPECT_STREQ(aBuffer, "2.5 KB/s");
	qm_update::FormatDownloadSpeed(500000.0, aBuffer, sizeof(aBuffer));
	EXPECT_STREQ(aBuffer, "500.0 KB/s");
	qm_update::FormatDownloadSpeed(1500000.0, aBuffer, sizeof(aBuffer));
	EXPECT_STREQ(aBuffer, "1.50 MB/s");
}

TEST(QmUpdateSources, OnlyOfficialResourcesMayUseSystemOrEnvironmentProxy)
{
	EXPECT_TRUE(qm_update::UpdateUsesSystemProxy("https://github.com/wxj881027/QmClient/releases/download/v3.4/file.exe"));
	EXPECT_TRUE(qm_update::UpdateUsesSystemProxy("https://api.github.com/repos/wxj881027/QmClient/releases/latest"));
	EXPECT_TRUE(qm_update::UpdateUsesSystemProxy("https://raw.githubusercontent.com/wxj881027/QmClient/master/file"));
	EXPECT_FALSE(qm_update::UpdateUsesSystemProxy("https://gh-proxy.com/https://github.com/wxj881027/QmClient/releases/download/v3.4/file.exe"));
}

namespace
{
	const std::string s_Asset = "https://github.com/wxj881027/QmClient/releases/download/v3.4/QmClient-windows.7z";
	const std::string s_Api = "https://api.github.com/repos/wxj881027/QmClient/releases/latest";
}

TEST(QmUpdateSources, SourceModeFiltersOfficialAndMirrorCandidates)
{
	qm_update::CSourceRegistry Sources;
	Sources.SetMode(qm_update::SOURCE_MODE_AUTO);
	EXPECT_EQ(Sources.Candidates(s_Asset, qm_update::RELEASE, 0).size(), 3U);
	Sources.SetMode(qm_update::SOURCE_MODE_OFFICIAL);
	const auto Official = Sources.Candidates(s_Asset, qm_update::RELEASE, 0);
	ASSERT_EQ(Official.size(), 1U);
	EXPECT_TRUE(Official.front().m_Prefix.empty());
	Sources.SetMode(qm_update::SOURCE_MODE_MIRROR);
	const auto Mirrors = Sources.Candidates(s_Asset, qm_update::RELEASE, 0);
	ASSERT_EQ(Mirrors.size(), 2U);
	for(const auto &Mirror : Mirrors)
		EXPECT_FALSE(Mirror.m_Prefix.empty());
}

TEST(QmUpdateSources, GroupsAndDuplicateUrlsAreDeduplicated)
{
	qm_update::CSourceRegistry Sources({{"https://mirror/", "one", 10, qm_update::RELEASE}, {"https://node/", "one", 20, qm_update::RELEASE}, {"https://mirror/", "two", 30, qm_update::RELEASE}});
	const auto Candidates = Sources.Candidates(s_Asset, qm_update::RELEASE, 0);
	ASSERT_EQ(Candidates.size(), 2U);
	EXPECT_EQ(Candidates.front().m_Prefix, "");
	EXPECT_EQ(Candidates.back().m_Prefix, "https://mirror/");
}

TEST(QmUpdateSources, RecentApprovedMirrorCannotDisplaceOfficial)
{
	qm_update::CSourceRegistry Sources;
	Sources.SetRecent("https://gh-proxy.org/");
	const auto Candidates = Sources.Candidates(s_Api, qm_update::API, 0);
	ASSERT_EQ(Candidates.size(), 2U);
	EXPECT_EQ(Candidates.front().m_Group, "github");
	EXPECT_EQ(Candidates[1].m_Prefix, "https://gh-proxy.org/");
}

TEST(QmUpdateSources, DisabledAndUnapprovedRecentSourcesAreNeverUsed)
{
	qm_update::CSourceRegistry Sources;
	for(const auto &Recent : {"https://cdn.gh-proxy.org/", "https://attacker/"})
	{
		Sources.SetRecent(Recent);
		const auto Candidates = Sources.Candidates(s_Api, qm_update::API, 0);
		ASSERT_FALSE(Candidates.empty());
		for(const auto &Candidate : Candidates)
			EXPECT_NE(Candidate.m_Prefix, Recent);
	}
}

TEST(QmUpdateSources, ReleaseOnlyServicesAreNotApiMirrors)
{
	qm_update::CSourceRegistry Sources;
	const auto Candidates = Sources.Candidates(s_Api, qm_update::API, 0);
	ASSERT_EQ(Candidates.size(), 2U);
	EXPECT_EQ(Candidates[0].m_Group, "github");
	EXPECT_EQ(Candidates[1].m_Group, "gh-proxy");
}

TEST(QmUpdateSources, FailureDegradesWholeServiceAndRecoveryRestoresIt)
{
	qm_update::CSourceRegistry Sources;
	const auto Initial = Sources.Candidates(s_Asset, qm_update::RELEASE, 0);
	Sources.Failed(Initial[1], 10, 600);
	const auto Degraded = Sources.Candidates(s_Asset, qm_update::RELEASE, 609);
	ASSERT_EQ(Degraded.size(), 2U);
	for(const auto &Candidate : Degraded)
		EXPECT_NE(Candidate.m_Group, Initial[1].m_Group);
	EXPECT_EQ(Sources.Candidates(s_Asset, qm_update::RELEASE, 610).size(), 3U);
	Sources.Succeeded(Initial[1]);
	EXPECT_EQ(Sources.Candidates(s_Asset, qm_update::RELEASE, 20).size(), 3U);
}

TEST(QmUpdateSources, ProxyNestingCredentialsAndForeignReposAreRejected)
{
	qm_update::CSourceRegistry Sources;
	for(const auto &Url : std::vector<std::string>{"https://gh-proxy.com/" + s_Asset, "https://user:token@github.com/wxj881027/QmClient/releases/download/v3.4/file", "https://api.github.com/repos/wxj881027/QmClient/releases-evil/latest", s_Asset + "\n", s_Asset + "/https://evil/"})
		EXPECT_TRUE(Sources.Candidates(Url, qm_update::RELEASE, 0).empty()) << Url;
}

TEST(QmUpdateSources, CancelledAndExhaustedAttemptsCannotAdvance)
{
	qm_update::CSourceAttempt Attempt;
	qm_update::CSourceRegistry Sources;
	Attempt.Begin(Sources.Candidates(s_Api, qm_update::API, 0));
	Attempt.Cancel();
	EXPECT_FALSE(Attempt.Next());
	EXPECT_EQ(Attempt.Current(), nullptr);
	Attempt.Begin(Sources.Candidates(s_Api, qm_update::API, 0));
	ASSERT_TRUE(Attempt.Next());
	EXPECT_FALSE(Attempt.Next());
	EXPECT_FALSE(Attempt.Next());
}

TEST(QmUpdateSources, ProgressExtendsIdleDeadlineWithoutTotalDownloadLimit)
{
	qm_update::CProgressDeadline Deadline;
	Deadline.Begin(0);
	EXPECT_FALSE(Deadline.Expired(9, 0));
	EXPECT_TRUE(Deadline.Expired(10, 0));
	Deadline.Begin(0);
	for(int Second = 1; Second <= 3600; ++Second)
		ASSERT_FALSE(Deadline.Expired(Second, Second));
	EXPECT_FALSE(Deadline.Expired(3619, 3600));
	EXPECT_TRUE(Deadline.Expired(3620, 3600));
}

TEST(QmUpdateSources, OfficialRateLimitIsHonoredUntilRetryAfterExpires)
{
	qm_update::CSourceRegistry Sources({});
	const auto Initial = Sources.Candidates(s_Api, qm_update::API, 0);
	ASSERT_EQ(Initial.size(), 1U);
	Sources.Failed(Initial.front(), 0, 900);
	EXPECT_TRUE(Sources.Candidates(s_Api, qm_update::API, 899).empty());
	EXPECT_EQ(Sources.Candidates(s_Api, qm_update::API, 900).size(), 1U);
}

TEST(QmUpdateCatalog, ParsesOnlyOkHttpsFullAndBarePathMirrors)
{
	const char *pJson = R"({
		"updatedAt": "2026-12-24T02:59:17Z",
		"mirrors": [
			{"key":"fastgit.cc","status":"ok","base":"https://fastgit.cc/","pathPrefix":"https://github.com","speed":15.31},
			{"key":"api.gitproxy.dev","status":"ok","base":"https://api.gitproxy.dev","pathPrefix":"github.com/","speed":22.83},
			{"key":"dead.test","status":"error","base":"https://dead.test/","pathPrefix":"https://github.com"},
			{"key":"insecure.test","status":"ok","base":"http://insecure.test/","pathPrefix":"https://github.com"},
			{"key":"query.test","status":"ok","base":"https://query.test/?token=x","pathPrefix":"https://github.com"},
			{"key":"wrong-prefix.test","status":"ok","base":"https://wrong-prefix.test/","pathPrefix":"https://gitlab.com"}
		]
	})";
	std::vector<qm_update::CSource> vSources;
	ASSERT_TRUE(qm_update::ParseUpdateMirrorCatalog(pJson, strlen(pJson), vSources));
	ASSERT_EQ(vSources.size(), 2U);
	EXPECT_EQ(vSources[0].m_Prefix, "https://fastgit.cc/");
	EXPECT_EQ(vSources[0].m_Group, "remote:fastgit.cc");
	EXPECT_EQ(vSources[0].m_PathPrefix, "");
	EXPECT_EQ(qm_update::SourceUrl(vSources[0], s_Asset), "https://fastgit.cc/" + s_Asset);
	EXPECT_EQ(vSources[1].m_Prefix, "https://api.gitproxy.dev/");
	EXPECT_EQ(vSources[1].m_PathPrefix, "github.com");
	EXPECT_EQ(qm_update::SourceUrl(vSources[1], s_Asset), "https://api.gitproxy.dev/github.com/wxj881027/QmClient/releases/download/v3.4/QmClient-windows.7z");
	EXPECT_EQ(vSources[0].m_Resources, static_cast<unsigned>(qm_update::RELEASE));
	EXPECT_EQ(vSources[1].m_Resources, static_cast<unsigned>(qm_update::RELEASE));
}

TEST(QmUpdateCatalog, RejectsMalformedCatalogWithoutClearingExistingSources)
{
	std::vector<qm_update::CSource> vSources;
	const char *pNotJson = "not json";
	const char *pEmpty = R"({"mirrors":[]})";
	EXPECT_FALSE(qm_update::ParseUpdateMirrorCatalog(pNotJson, strlen(pNotJson), vSources));
	EXPECT_FALSE(qm_update::ParseUpdateMirrorCatalog(pEmpty, strlen(pEmpty), vSources));
	EXPECT_TRUE(vSources.empty());
}

TEST(QmUpdateSources, RemoteCatalogExtendsReleasePoolWithoutDuplicatingBuiltins)
{
	qm_update::CSourceRegistry Sources;
	const auto Initial = Sources.Candidates(s_Asset, qm_update::RELEASE, 0);
	ASSERT_EQ(Initial.size(), 3U);
	std::vector<qm_update::CSource> vRemote = {
		{"https://fastgit.cc/", "remote:fastgit.cc", 100, qm_update::RELEASE},
		{"https://api.gitproxy.dev/", "remote:api.gitproxy.dev", 101, qm_update::RELEASE, true, "github.com"},
		{"https://gh-proxy.com/", "remote:duplicate", 102, qm_update::RELEASE},
	};
	Sources.SetRemoteSources(std::move(vRemote));
	const auto Candidates = Sources.Candidates(s_Asset, qm_update::RELEASE, 0);
	ASSERT_EQ(Candidates.size(), 5U);
	EXPECT_TRUE(std::any_of(Candidates.begin(), Candidates.end(), [](const qm_update::CSource &Source) { return Source.m_Group == "remote:fastgit.cc"; }));
	EXPECT_TRUE(std::any_of(Candidates.begin(), Candidates.end(), [](const qm_update::CSource &Source) {
		return Source.m_Group == "remote:api.gitproxy.dev" && qm_update::SourceUrl(Source, s_Asset).starts_with("https://api.gitproxy.dev/github.com/");
	}));
	EXPECT_FALSE(std::any_of(Candidates.begin(), Candidates.end(), [](const qm_update::CSource &Source) { return Source.m_Group == "remote:duplicate"; }));
}
