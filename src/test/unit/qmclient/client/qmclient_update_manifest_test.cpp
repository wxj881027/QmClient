// 请抬头享受阳光｜日子很好 我很我---------致咩子
#include <base/system.h>

#include <engine/shared/jsonwriter.h>

#include <game/client/components/qmclient/update_manifest.h>

#include <gtest/gtest.h>

#include <utility>

TEST(QmClientUpdateStatus, OpeningAfterCancelledCheckDoesNotRestartIt)
{
	EXPECT_TRUE(ShouldStartQmClientUpdateCheckOnOpen(false, false, false, false));
	EXPECT_FALSE(ShouldStartQmClientUpdateCheckOnOpen(true, false, false, false));
	EXPECT_FALSE(ShouldStartQmClientUpdateCheckOnOpen(false, true, false, false));
	EXPECT_FALSE(ShouldStartQmClientUpdateCheckOnOpen(false, false, true, false));
	EXPECT_FALSE(ShouldStartQmClientUpdateCheckOnOpen(false, false, false, true));
}

TEST(QmClientUpdateStatus, DownloadCompletionWaitsForVerificationAndPreparation)
{
	EXPECT_EQ(ResolveQmClientUpdateStatus(false, true, false, false, false, false, false, true, true), EQmClientUpdateStatus::SELECTING_SOURCE);
	EXPECT_EQ(ResolveQmClientUpdateStatus(false, true, true, false, false, false, false, true, true), EQmClientUpdateStatus::DOWNLOADING);
	EXPECT_EQ(ResolveQmClientUpdateStatus(false, true, true, true, false, false, false, true, true), EQmClientUpdateStatus::VERIFYING);
	EXPECT_EQ(ResolveQmClientUpdateStatus(false, false, false, false, true, false, false, true, true), EQmClientUpdateStatus::READY);
	EXPECT_EQ(ResolveQmClientUpdateStatus(false, false, false, false, true, true, false, true, true), EQmClientUpdateStatus::INSTALLING);
}

TEST(QmClientUpdateStatus, CheckDistinguishesAvailableReleaseFromCurrentVersion)
{
	EXPECT_EQ(ResolveQmClientUpdateStatus(false, false, false, false, false, false, false, false, false), EQmClientUpdateStatus::IDLE);
	EXPECT_EQ(ResolveQmClientUpdateStatus(true, false, false, false, false, false, false, false, false), EQmClientUpdateStatus::CHECKING);
	EXPECT_EQ(ResolveQmClientUpdateStatus(false, false, false, false, false, false, false, true, true), EQmClientUpdateStatus::AVAILABLE);
	EXPECT_EQ(ResolveQmClientUpdateStatus(false, false, false, false, false, false, false, true, false), EQmClientUpdateStatus::CURRENT);
}

TEST(QmClientUpdateStatus, FailureOverridesStaleMetadataAndRetryOverridesFailure)
{
	EXPECT_EQ(ResolveQmClientUpdateStatus(false, false, false, false, false, false, true, true, true), EQmClientUpdateStatus::FAILED);
	EXPECT_EQ(ResolveQmClientUpdateStatus(true, false, false, false, false, false, true, true, true), EQmClientUpdateStatus::CHECKING);
	EXPECT_EQ(ResolveQmClientUpdateStatus(false, true, true, false, false, false, true, true, true), EQmClientUpdateStatus::DOWNLOADING);
}

TEST(QmClientUpdateAction, MetadataWithoutNewVersionOnlyOffersCheck)
{
	EXPECT_EQ(ResolveQmClientUpdateAction(false, false, true, false, false), EQmClientUpdateAction::CHECK);
	EXPECT_EQ(ResolveQmClientUpdateAction(false, false, false, false, true), EQmClientUpdateAction::CHECK);
}

TEST(QmClientUpdateAction, CompatibleNewVersionOffersDownloadBeforeInstall)
{
	EXPECT_EQ(ResolveQmClientUpdateAction(false, false, true, false, true), EQmClientUpdateAction::DOWNLOAD);
	EXPECT_EQ(ResolveQmClientUpdateAction(true, false, true, false, true), EQmClientUpdateAction::CANCEL);
	EXPECT_EQ(ResolveQmClientUpdateAction(false, true, true, false, true), EQmClientUpdateAction::INSTALL);
}

TEST(QmClientUpdateAutoDownload, AutoDownloadRequiresNewDownloadableRelease)
{
	EXPECT_TRUE(ShouldDownloadQmClientUpdateAfterInfo(true, false, true, true));
	EXPECT_FALSE(ShouldDownloadQmClientUpdateAfterInfo(true, false, true, false));
	EXPECT_FALSE(ShouldDownloadQmClientUpdateAfterInfo(false, false, true, true));
	EXPECT_FALSE(ShouldDownloadQmClientUpdateAfterInfo(true, false, false, true));
	EXPECT_TRUE(ShouldDownloadQmClientUpdateAfterInfo(true, true, false, false));
}

TEST(QmClientUpdateDownloadWindow, OnlyRunsInIdleMenuOutsideGameplay)
{
	EXPECT_TRUE(CanRunQmClientUpdateDownload(true, true));
	EXPECT_FALSE(CanRunQmClientUpdateDownload(true, false));
	EXPECT_FALSE(CanRunQmClientUpdateDownload(false, true));
	EXPECT_FALSE(CanRunQmClientUpdateDownload(false, false));
}

TEST(QmClientUpdateAutoRestart, RequiresIdleMenuWithoutUnsavedWork)
{
	EXPECT_TRUE(CanAutoRestartQmClientUpdate(true, true, false, false, false));
	EXPECT_FALSE(CanAutoRestartQmClientUpdate(false, true, false, false, false));
	EXPECT_FALSE(CanAutoRestartQmClientUpdate(true, false, false, false, false));
	EXPECT_FALSE(CanAutoRestartQmClientUpdate(true, true, true, false, false));
	EXPECT_FALSE(CanAutoRestartQmClientUpdate(true, true, false, true, false));
	EXPECT_FALSE(CanAutoRestartQmClientUpdate(true, true, false, false, true));
}

TEST(QmClientUpdateShutdown, BackgroundAutoDownloadOnlyWaitsWhenInstallOnExitEnabled)
{
	EXPECT_TRUE(ShouldWaitForQmClientUpdateDuringShutdown(true, false, false, false, false));
	EXPECT_TRUE(ShouldWaitForQmClientUpdateDuringShutdown(true, false, false, false, true));
	EXPECT_FALSE(ShouldWaitForQmClientUpdateDuringShutdown(true, false, false, true, false));
	EXPECT_TRUE(ShouldWaitForQmClientUpdateDuringShutdown(true, false, false, true, true));
	EXPECT_TRUE(ShouldWaitForQmClientUpdateDuringShutdown(false, true, true, false, false));
	EXPECT_FALSE(ShouldWaitForQmClientUpdateDuringShutdown(false, true, false, false, true));
	EXPECT_FALSE(ShouldWaitForQmClientUpdateDuringShutdown(false, false, false, false, true));
}

TEST(QmClientUpdateAutoHint, DistinguishesAutoCheckFromInstallOnExit)
{
	// 各自动开关独立：只开自动检查时标题栏只能说「在查版本」，不能说成会自动下载安装。
	EXPECT_EQ(ResolveQmClientUpdateAutoHint(true, false, false, false, false), EQmClientUpdateAutoHint::AUTO_CHECK);
	EXPECT_EQ(ResolveQmClientUpdateAutoHint(false, false, false, true, false), EQmClientUpdateAutoHint::INSTALL_ON_EXIT);
	EXPECT_EQ(ResolveQmClientUpdateAutoHint(true, false, false, true, false), EQmClientUpdateAutoHint::AUTO_CHECK_AND_INSTALL_ON_EXIT);
	EXPECT_EQ(ResolveQmClientUpdateAutoHint(false, false, false, false, false), EQmClientUpdateAutoHint::NONE);
	EXPECT_EQ(ResolveQmClientUpdateAutoHint(true, true, false, false, false), EQmClientUpdateAutoHint::AUTO_DOWNLOAD);
	EXPECT_EQ(ResolveQmClientUpdateAutoHint(true, false, true, false, false), EQmClientUpdateAutoHint::AUTO_RESTART);
	// 下载中优先于开关说明，且手动下载时也提示（与自动检查无关）。
	EXPECT_EQ(ResolveQmClientUpdateAutoHint(true, false, false, true, true), EQmClientUpdateAutoHint::DOWNLOADING);
	EXPECT_EQ(ResolveQmClientUpdateAutoHint(false, false, false, false, true), EQmClientUpdateAutoHint::DOWNLOADING);
}

TEST(QmClientUpdateAction, FailureOffersRetryAndRecoveredMetadataOffersDownload)
{
	EXPECT_EQ(ResolveQmClientUpdateAction(false, false, true, true, true), EQmClientUpdateAction::RETRY);
	EXPECT_EQ(ResolveQmClientUpdateAction(false, false, true, false, true), EQmClientUpdateAction::DOWNLOAD);
}

namespace
{
	void WriteRelease(CJsonWriter &Writer, const char *pTag, bool Prerelease, bool Draft = false, bool Complete = true)
	{
		Writer.BeginObject();
		Writer.WriteAttribute("tag_name");
		Writer.WriteStrValue(pTag);
		Writer.WriteAttribute("draft");
		Writer.WriteBoolValue(Draft);
		Writer.WriteAttribute("prerelease");
		Writer.WriteBoolValue(Prerelease);
		Writer.WriteAttribute("assets");
		Writer.BeginArray();
		for(const char *pName : {"QmClient-windows.zip", "QmClient-windows.zip.sig", "QmClient-windows-update.json", "QmClient-windows-update.json.sig"})
		{
			if(!Complete)
				break;
			Writer.BeginObject();
			Writer.WriteAttribute("name");
			Writer.WriteStrValue(pName);
			Writer.WriteAttribute("browser_download_url");
			const std::string Url = std::string("https://github.com/wxj881027/QmClient/releases/download/") + pTag + "/" + pName;
			Writer.WriteStrValue(Url.c_str());
			Writer.EndObject();
		}
		Writer.EndArray();
		Writer.EndObject();
	}
}

TEST(QmClientUpdateManifest, AcceptsSignedManifestShapeForNewerStableVersion)
{
	const char *pJson = R"({"schema":1,"version":"2.80.0","package":{"name":"QmClient-windows.zip","size":123,"sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"},"files":[]})";
	SQmClientUpdateManifest Manifest;
	char aError[256];
	ASSERT_TRUE(ParseQmClientUpdateManifest(pJson, str_length(pJson), "2.79.21", Manifest, aError, sizeof(aError))) << aError;
	EXPECT_STREQ(Manifest.m_aVersion, "2.80.0");
	EXPECT_EQ(Manifest.m_PackageSize, 123);
}

TEST(QmClientUpdateManifest, RejectsUnexpectedAssetOrInvalidHash)
{
	for(const char *pJson : {
		    R"({"schema":1,"version":"2.80.0","package":{"name":"other.zip","size":123,"sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"},"files":[]})",
		    R"({"schema":1,"version":"2.80.0","package":{"name":"QmClient-windows.zip","size":123,"sha256":"not-a-hash"},"files":[]})"})
	{
		SQmClientUpdateManifest Manifest;
		char aError[256];
		EXPECT_FALSE(ParseQmClientUpdateManifest(pJson, str_length(pJson), "2.79.21", Manifest, aError, sizeof(aError)));
	}
}

TEST(QmClientUpdateManifest, RejectsEqualOlderPrereleaseAndOversizedPackages)
{
	for(const char *pVersion : {"2.79.21", "2.79.20", "2.80.0-rc1"})
	{
		char aJson[512];
		str_format(aJson, sizeof(aJson), R"({"schema":1,"version":"%s","package":{"name":"QmClient-windows.zip","size":123,"sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"},"files":[]})", pVersion);
		SQmClientUpdateManifest Manifest;
		char aError[256];
		EXPECT_FALSE(ParseQmClientUpdateManifest(aJson, str_length(aJson), "2.79.21", Manifest, aError, sizeof(aError)));
	}

	const char *pOversized = R"({"schema":1,"version":"2.80.0","package":{"name":"QmClient-windows.zip","size":5368709121,"sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"},"files":[]})";
	SQmClientUpdateManifest Manifest;
	char aError[256];
	EXPECT_FALSE(ParseQmClientUpdateManifest(pOversized, str_length(pOversized), "2.79.21", Manifest, aError, sizeof(aError)));
}

TEST(QmClientUpdateManifest, DevelopmentBuildCanInstallMatchingFormalVersion)
{
	const char *pJson = R"({"schema":1,"version":"3","package":{"name":"QmClient-windows.zip","size":123,"sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"},"files":[]})";
	SQmClientUpdateManifest Manifest;
	char aError[256];
	ASSERT_TRUE(ParseQmClientUpdateManifest(pJson, str_length(pJson), "3", Manifest, aError, sizeof(aError), true, false, false, false, false, EQmClientUpdateBuild::DEVELOPMENT)) << aError;
	EXPECT_STREQ(Manifest.m_aVersion, "3");
}

TEST(QmClientUpdateManifest, CandidateCanInstallMatchingStableManifest)
{
	const char *pJson = R"({"schema":1,"version":"3.4","package":{"name":"QmClient-windows.zip","size":123,"sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"},"files":[]})";
	SQmClientUpdateManifest Manifest;
	char aError[256];
	EXPECT_FALSE(ParseQmClientUpdateManifest(pJson, str_length(pJson), "3.4", Manifest, aError, sizeof(aError)));
	EXPECT_FALSE(ParseQmClientUpdateManifest(pJson, str_length(pJson), "3.4", Manifest, aError, sizeof(aError), true));
	ASSERT_TRUE(ParseQmClientUpdateManifest(pJson, str_length(pJson), "3.4", Manifest, aError, sizeof(aError), false, false, false, false, false, EQmClientUpdateBuild::CANDIDATE)) << aError;
	EXPECT_STREQ(Manifest.m_aVersion, "3.4");
}

TEST(QmClientUpdateRelease, AcceptsStableReleaseWithExactlyRequiredAssets)
{
	const char *pJson = R"({"tag_name":"v2.80.0","draft":false,"prerelease":false,"assets":[{"name":"QmClient-windows.zip","browser_download_url":"https://github.com/wxj881027/QmClient/releases/download/v2.80.0/QmClient-windows.zip"},{"name":"QmClient-windows.zip.sig","browser_download_url":"https://github.com/wxj881027/QmClient/releases/download/v2.80.0/QmClient-windows.zip.sig"},{"name":"QmClient-windows-update.json","browser_download_url":"https://github.com/wxj881027/QmClient/releases/download/v2.80.0/QmClient-windows-update.json"},{"name":"QmClient-windows-update.json.sig","browser_download_url":"https://github.com/wxj881027/QmClient/releases/download/v2.80.0/QmClient-windows-update.json.sig"}]})";
	SQmClientUpdateRelease Release;
	char aError[256];
	ASSERT_TRUE(ParseQmClientUpdateRelease(pJson, str_length(pJson), "2.79.21", Release, aError, sizeof(aError))) << aError;
	EXPECT_STREQ(Release.m_aVersion, "2.80.0");
	EXPECT_TRUE(str_endswith(Release.m_aManifestSignatureUrl, "QmClient-windows-update.json.sig"));
}

TEST(QmClientUpdateRelease, AcceptsMajorOnlyFormalReleaseForDevelopmentBuild)
{
	const char *pJson = R"({"tag_name":"v3","draft":false,"prerelease":false,"assets":[{"name":"QmClient-windows.zip","browser_download_url":"https://github.com/wxj881027/QmClient/releases/download/v3/QmClient-windows.zip"},{"name":"QmClient-windows.zip.sig","browser_download_url":"https://github.com/wxj881027/QmClient/releases/download/v3/QmClient-windows.zip.sig"},{"name":"QmClient-windows-update.json","browser_download_url":"https://github.com/wxj881027/QmClient/releases/download/v3/QmClient-windows-update.json"},{"name":"QmClient-windows-update.json.sig","browser_download_url":"https://github.com/wxj881027/QmClient/releases/download/v3/QmClient-windows-update.json.sig"}]})";
	SQmClientUpdateRelease Release;
	char aError[256];
	ASSERT_TRUE(ParseQmClientUpdateRelease(pJson, str_length(pJson), "3", Release, aError, sizeof(aError), true, false, false, EQmClientUpdateBuild::DEVELOPMENT)) << aError;
	EXPECT_STREQ(Release.m_aVersion, "3");
}

TEST(QmClientUpdateRelease, RejectsPrereleaseMissingAssetAndForeignDownloadUrl)
{
	for(const char *pJson : {
		    R"({"tag_name":"v2.80.0","draft":false,"prerelease":true,"assets":[]})",
		    R"({"tag_name":"v2.80.0","draft":false,"prerelease":false,"assets":[]})",
		    R"({"tag_name":"v2.80.0","draft":false,"prerelease":false,"assets":[{"name":"QmClient-windows.zip","browser_download_url":"https://example.com/QmClient-windows.zip"},{"name":"QmClient-windows.zip.sig","browser_download_url":"https://github.com/wxj881027/QmClient/releases/download/v2.80.0/QmClient-windows.zip.sig"},{"name":"QmClient-windows-update.json","browser_download_url":"https://github.com/wxj881027/QmClient/releases/download/v2.80.0/QmClient-windows-update.json"},{"name":"QmClient-windows-update.json.sig","browser_download_url":"https://github.com/wxj881027/QmClient/releases/download/v2.80.0/QmClient-windows-update.json.sig"}]})"})
	{
		SQmClientUpdateRelease Release;
		char aError[256];
		EXPECT_FALSE(ParseQmClientUpdateRelease(pJson, str_length(pJson), "2.79.21", Release, aError, sizeof(aError)));
	}
}

TEST(QmClientUpdateRelease, PreviewChannelIgnoresDraftIncompleteAndOlderNightly)
{
	CJsonStringWriter Writer;
	Writer.BeginArray();
	WriteRelease(Writer, "v3.4", true);
	WriteRelease(Writer, "v3.3", false);
	WriteRelease(Writer, "v3.4-preview.99", true);
	WriteRelease(Writer, "v3.5", true, false, false);
	WriteRelease(Writer, "v3.4", false);
	WriteRelease(Writer, "v3.6-preview.100", true, true);
	Writer.EndArray();
	const std::string Json = Writer.GetOutputString();
	SQmClientUpdateRelease Release;
	char aError[256];
	ASSERT_TRUE(ParseQmClientUpdateRelease(Json.c_str(), Json.size(), "3.3-preview.1", Release, aError, sizeof(aError), true)) << aError;
	EXPECT_STREQ(Release.m_aVersion, "3.4");
	EXPECT_FALSE(Release.m_Candidate);
	ASSERT_TRUE(ParseQmClientUpdateRelease(Json.c_str(), Json.size(), "3.2", Release, aError, sizeof(aError), true)) << aError;
	EXPECT_STREQ(Release.m_aVersion, "3.4");
	EXPECT_FALSE(Release.m_Candidate);
}

TEST(QmClientUpdateRelease, PreviewChannelPrefersNewestNightlyAndFallsBackToLatestStable)
{
	CJsonStringWriter Writer;
	Writer.BeginArray();
	WriteRelease(Writer, "v3.3", false);
	WriteRelease(Writer, "v3.4", true);
	WriteRelease(Writer, "v3.5-preview.99", true);
	Writer.EndArray();
	const std::string Json = Writer.GetOutputString();
	SQmClientUpdateRelease Release;
	char aError[256];
	ASSERT_TRUE(ParseQmClientUpdateRelease(Json.c_str(), Json.size(), "3.2-preview.1", Release, aError, sizeof(aError), true)) << aError;
	EXPECT_STREQ(Release.m_aVersion, "3.5-preview.99");
	EXPECT_FALSE(Release.m_Candidate);
	EXPECT_TRUE(Release.m_NewVersion);

	// 列表里没有 nightly/候选时，预览通道回落到最新正式版。
	CJsonStringWriter StableWriter;
	StableWriter.BeginArray();
	WriteRelease(StableWriter, "v3.3", false);
	StableWriter.EndArray();
	const std::string StableJson = StableWriter.GetOutputString();
	ASSERT_TRUE(ParseQmClientReleaseInfo(StableJson.c_str(), StableJson.size(), "3.3", Release, aError, sizeof(aError), false)) << aError;
	EXPECT_STREQ(Release.m_aVersion, "3.3");
	EXPECT_FALSE(Release.m_Candidate);
	EXPECT_FALSE(Release.m_NewVersion);
}

TEST(QmClientUpdateRelease, CandidateDoesNotRepeatButCanPromoteToMatchingStable)
{
	CJsonStringWriter Writer;
	Writer.BeginArray();
	WriteRelease(Writer, "v3.4", true);
	Writer.EndArray();
	const std::string CandidateJson = Writer.GetOutputString();
	SQmClientUpdateRelease Release;
	char aError[256];
	ASSERT_TRUE(ParseQmClientReleaseInfo(CandidateJson.c_str(), CandidateJson.size(), "3.4", Release, aError, sizeof(aError), false, false, false, EQmClientUpdateBuild::CANDIDATE)) << aError;
	EXPECT_STREQ(Release.m_aVersion, "3.4");
	EXPECT_TRUE(Release.m_Candidate);
	EXPECT_FALSE(Release.m_NewVersion);

	// 同一个 Tag 晋级为正式版后，候选客户端应当再收一次同版本更新。
	CJsonStringWriter PromotedWriter;
	PromotedWriter.BeginArray();
	WriteRelease(PromotedWriter, "v3.4", true);
	WriteRelease(PromotedWriter, "v3.4", false);
	PromotedWriter.EndArray();
	const std::string PromotedJson = PromotedWriter.GetOutputString();
	ASSERT_TRUE(ParseQmClientUpdateRelease(PromotedJson.c_str(), PromotedJson.size(), "3.4", Release, aError, sizeof(aError), false, false, false, EQmClientUpdateBuild::CANDIDATE)) << aError;
	EXPECT_STREQ(Release.m_aVersion, "3.4");
	EXPECT_FALSE(Release.m_Candidate);
	EXPECT_TRUE(Release.m_NewVersion);
}

TEST(QmClientUpdateRelease, PreviewChannelDoesNotOfferTheInstalledPackageAgain)
{
	for(const bool Candidate : {false, true})
	{
		CJsonStringWriter Writer;
		Writer.BeginArray();
		WriteRelease(Writer, "v4.0", Candidate);
		WriteRelease(Writer, "v4.0-preview.206", true);
		Writer.EndArray();
		const std::string Json = Writer.GetOutputString();
		const auto Build = Candidate ? EQmClientUpdateBuild::CANDIDATE : EQmClientUpdateBuild::STABLE;
		SQmClientUpdateRelease Release;
		char aError[256];
		ASSERT_TRUE(ParseQmClientReleaseInfo(Json.c_str(), Json.size(), "4.0", Release, aError, sizeof(aError), true, false, false, Build)) << aError;
		EXPECT_STREQ(Release.m_aVersion, "4.0");
		EXPECT_FALSE(Release.m_NewVersion);
		EXPECT_FALSE(CanDownloadQmClientRelease(Release, false, false));
		EXPECT_FALSE(ParseQmClientUpdateRelease(Json.c_str(), Json.size(), "4.0", Release, aError, sizeof(aError), true, false, false, Build));
	}
}

TEST(QmClientUpdateRelease, CandidatePromotionStopsAfterInstallingStableOnPreviewChannel)
{
	CJsonStringWriter Writer;
	Writer.BeginArray();
	WriteRelease(Writer, "v4.0", false);
	WriteRelease(Writer, "v4.0", true);
	Writer.EndArray();
	const std::string Json = Writer.GetOutputString();
	SQmClientUpdateRelease Release;
	char aError[256];
	ASSERT_TRUE(ParseQmClientReleaseInfo(Json.c_str(), Json.size(), "4.0", Release, aError, sizeof(aError), true, false, false, EQmClientUpdateBuild::CANDIDATE)) << aError;
	EXPECT_FALSE(Release.m_Candidate);
	EXPECT_TRUE(Release.m_NewVersion);
	ASSERT_TRUE(ParseQmClientReleaseInfo(Json.c_str(), Json.size(), "4.0", Release, aError, sizeof(aError), true)) << aError;
	EXPECT_FALSE(Release.m_Candidate);
	EXPECT_FALSE(Release.m_NewVersion);
}

TEST(QmClientUpdateRelease, MatchingFormalReleaseTakesPriorityOverItsPreviewBuilds)
{
	CJsonStringWriter Writer;
	Writer.BeginArray();
	WriteRelease(Writer, "v3.3", false);
	WriteRelease(Writer, "v3.3-preview.10", true);
	Writer.EndArray();
	const std::string Json = Writer.GetOutputString();
	SQmClientUpdateRelease Release;
	char aError[256];
	ASSERT_TRUE(ParseQmClientUpdateRelease(Json.c_str(), Json.size(), "3.3-preview.1", Release, aError, sizeof(aError), true)) << aError;
	EXPECT_STREQ(Release.m_aVersion, "3.3");
}

TEST(QmClientUpdateRelease, RejectsNightlyWithoutPrereleaseMetadata)
{
	CJsonStringWriter Writer;
	WriteRelease(Writer, "v3.3-preview.1", false);
	const std::string Json = Writer.GetOutputString();
	SQmClientUpdateRelease Release;
	char aError[256];
	EXPECT_FALSE(ParseQmClientUpdateRelease(Json.c_str(), Json.size(), "3.2-preview.1", Release, aError, sizeof(aError), true));
}

TEST(QmClientUpdateRelease, CandidateRequiresPreviewChannelOrCandidateIdentity)
{
	CJsonStringWriter Writer;
	WriteRelease(Writer, "v3.4", true);
	const std::string Json = Writer.GetOutputString();
	SQmClientUpdateRelease Release;
	char aError[256];
	EXPECT_FALSE(ParseQmClientUpdateRelease(Json.c_str(), Json.size(), "3.3", Release, aError, sizeof(aError), false));
	ASSERT_TRUE(ParseQmClientUpdateRelease(Json.c_str(), Json.size(), "3.3", Release, aError, sizeof(aError), true)) << aError;
	EXPECT_TRUE(Release.m_Candidate);
	ASSERT_TRUE(ParseQmClientUpdateRelease(Json.c_str(), Json.size(), "3.3", Release, aError, sizeof(aError), false, false, false, EQmClientUpdateBuild::CANDIDATE)) << aError;
	EXPECT_TRUE(Release.m_Candidate);
}

TEST(QmClientUpdateManifest, PreviewManifestRequiresAnOptedInClientAndNewerBatch)
{
	const char *pJson = R"({"schema":1,"version":"3.4-preview.2","package":{"name":"QmClient-windows.zip","size":123,"sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"},"files":[]})";
	SQmClientUpdateManifest Manifest;
	char aError[256];
	EXPECT_FALSE(ParseQmClientUpdateManifest(pJson, str_length(pJson), "3.3", Manifest, aError, sizeof(aError)));
	ASSERT_TRUE(ParseQmClientUpdateManifest(pJson, str_length(pJson), "3.4-preview.1", Manifest, aError, sizeof(aError), true)) << aError;
	EXPECT_STREQ(Manifest.m_aVersion, "3.4-preview.2");
	EXPECT_FALSE(ParseQmClientUpdateManifest(pJson, str_length(pJson), "3.4-preview.2", Manifest, aError, sizeof(aError), true));
}

TEST(QmClientUpdateManifest, SetupSelectionRequiresInstalledMarkerAndCompleteAssets)
{
	SQmClientUpdateRelease Release;
	EXPECT_FALSE(UseQmClientSetupUpdate(true, Release));
	str_copy(Release.m_aSetupUrl, "setup");
	str_copy(Release.m_aSetupSignatureUrl, "signature");
	str_copy(Release.m_aSetupManifestUrl, "manifest");
	EXPECT_FALSE(UseQmClientSetupUpdate(true, Release));
	str_copy(Release.m_aSetupManifestSignatureUrl, "manifest-signature");
	EXPECT_TRUE(UseQmClientSetupUpdate(true, Release));
	EXPECT_FALSE(UseQmClientSetupUpdate(false, Release));
}

TEST(QmClientUpdateManifest, SetupManifestCannotBeUsedAsZipAndMustBeNewer)
{
	const std::string Json = R"({"schema":1,"version":"3.4","package":{"name":"QmClient-Setup.exe","size":10,"sha256":")" + std::string(64, 'a') + R"("},"files":[]})";
	SQmClientUpdateManifest Manifest;
	char aError[256];
	EXPECT_TRUE(ParseQmClientUpdateManifest(Json.c_str(), Json.size(), "3.3", Manifest, aError, sizeof(aError), false, true));
	EXPECT_EQ(Manifest.m_PackageSize, 10u);
	EXPECT_FALSE(ParseQmClientUpdateManifest(Json.c_str(), Json.size(), "3.3", Manifest, aError, sizeof(aError)));
	EXPECT_FALSE(ParseQmClientUpdateManifest(Json.c_str(), Json.size(), "3.4", Manifest, aError, sizeof(aError), false, true));
}

TEST(QmClientUpdateManifest, ReleaseFindsSetupAssetsAlongsideLegacyZip)
{
	CJsonStringWriter Writer;
	WriteRelease(Writer, "v3.4", false);
	std::string Json = Writer.GetOutputString();
	const size_t ArrayEnd = Json.rfind(']');
	ASSERT_NE(ArrayEnd, std::string::npos);
	std::string Assets;
	for(const char *pName : {"QmClient-Setup.exe", "QmClient-Setup.exe.sig", "QmClient-windows-setup-update.json", "QmClient-windows-setup-update.json.sig"})
		Assets += std::string(",{\"name\":\"") + pName + "\",\"browser_download_url\":\"https://github.com/wxj881027/QmClient/releases/download/v3.4/" + pName + "\"}";
	Json.insert(ArrayEnd, Assets);
	SQmClientUpdateRelease Release;
	char aError[256];
	ASSERT_TRUE(ParseQmClientUpdateRelease(Json.c_str(), Json.size(), "3.3", Release, aError, sizeof(aError)));
	EXPECT_TRUE(Release.HasSetup());
	EXPECT_NE(str_find(Release.m_aPackageUrl, "QmClient-windows.zip"), nullptr);
	EXPECT_NE(str_find(Release.m_aSetupUrl, "QmClient-Setup.exe"), nullptr);
}

TEST(QmClientUpdateManifest, PortableManifestCannotCrossNormalPackageBoundary)
{
	const char *pJson = R"({"schema":1,"version":"2.80.0","package":{"name":"QmClient-windows-portable.zip","size":123,"sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"},"files":[]})";
	SQmClientUpdateManifest Manifest;
	char aError[256];
	EXPECT_TRUE(ParseQmClientUpdateManifest(pJson, str_length(pJson), "2.79.21", Manifest, aError, sizeof(aError), false, false, true));
	EXPECT_FALSE(ParseQmClientUpdateManifest(pJson, str_length(pJson), "2.79.21", Manifest, aError, sizeof(aError)));
}

TEST(QmClientUpdateManifest, PortableReleaseRequiresPortableAssetsAndNeverUsesSetup)
{
	CJsonStringWriter Writer;
	WriteRelease(Writer, "v2.80.0", false);
	std::string Json = Writer.GetOutputString();
	SQmClientUpdateRelease Release;
	char aError[256];
	EXPECT_FALSE(ParseQmClientUpdateRelease(Json.c_str(), Json.size(), "2.79.21", Release, aError, sizeof(aError), false, true));
	size_t Offset = 0;
	while((Offset = Json.find("QmClient-windows", Offset)) != std::string::npos)
	{
		Json.insert(Offset + 16, "-portable");
		Offset += 25;
	}
	ASSERT_TRUE(ParseQmClientUpdateRelease(Json.c_str(), Json.size(), "2.79.21", Release, aError, sizeof(aError), false, true)) << aError;
	EXPECT_NE(std::string(Release.m_aPackageUrl).find("QmClient-windows-portable.zip"), std::string::npos);
	str_copy(Release.m_aSetupUrl, "setup");
	str_copy(Release.m_aSetupSignatureUrl, "signature");
	str_copy(Release.m_aSetupManifestUrl, "manifest");
	str_copy(Release.m_aSetupManifestSignatureUrl, "signature");
	EXPECT_FALSE(UseQmClientSetupUpdate(true, Release, true));
}

TEST(QmClientUpdateManifest, SignedSevenZipIsPreferredAndPortableUsesSeparateManifest)
{
	for(bool Portable : {false, true})
	{
		CJsonStringWriter Writer;
		WriteRelease(Writer, "v3.4", false);
		std::string Json = Writer.GetOutputString();
		const std::string Stem = Portable ? "QmClient-windows-portable" : "QmClient-windows";
		if(Portable)
		{
			size_t Offset = 0;
			while((Offset = Json.find("QmClient-windows", Offset)) != std::string::npos)
			{
				Json.insert(Offset + 16, "-portable");
				Offset += 25;
			}
		}
		std::string Assets;
		for(const auto &Suffix : {".7z", ".7z.sig", "-7z-update.json", "-7z-update.json.sig"})
			Assets += ",{\"name\":\"" + Stem + Suffix + "\",\"browser_download_url\":\"https://github.com/wxj881027/QmClient/releases/download/v3.4/" + Stem + Suffix + "\"}";
		Json.insert(Json.rfind(']'), Assets);
		SQmClientUpdateRelease Release;
		char aError[256];
		ASSERT_TRUE(ParseQmClientUpdateRelease(Json.c_str(), Json.size(), "3.3", Release, aError, sizeof(aError), false, Portable)) << aError;
		EXPECT_TRUE(Release.m_SevenZip);
		EXPECT_NE(std::string(Release.m_aPackageUrl).find(Stem + ".7z"), std::string::npos);
		EXPECT_NE(std::string(Release.m_aManifestUrl).find(Stem + "-7z-update.json"), std::string::npos);
	}
}

TEST(QmClientUpdateManifest, IncompleteSevenZipFallsBackToCompleteZipUntilAllAssetsArePublished)
{
	for(bool Portable : {false, true})
	{
		CJsonStringWriter Writer;
		WriteRelease(Writer, "v3.4", false);
		std::string Json = Writer.GetOutputString();
		const std::string Stem = Portable ? "QmClient-windows-portable" : "QmClient-windows";
		if(Portable)
		{
			size_t Offset = 0;
			while((Offset = Json.find("QmClient-windows", Offset)) != std::string::npos)
			{
				Json.insert(Offset + 16, "-portable");
				Offset += 25;
			}
		}
		int Published = 0;
		for(const char *pSuffix : {".7z", ".7z.sig", "-7z-update.json", "-7z-update.json.sig"})
		{
			const std::string Asset = ",{\"name\":\"" + Stem + pSuffix + "\",\"browser_download_url\":\"https://github.com/wxj881027/QmClient/releases/download/v3.4/" + Stem + pSuffix + "\"}";
			Json.insert(Json.rfind(']'), Asset);
			SQmClientUpdateRelease Release;
			char aError[256];
			SCOPED_TRACE(Stem + pSuffix);
			ASSERT_TRUE(ParseQmClientReleaseInfo(Json.c_str(), Json.size(), "3.3", Release, aError, sizeof(aError), false, Portable)) << aError;
			EXPECT_TRUE(Release.m_PackageAvailable);
			EXPECT_EQ(Release.m_SevenZip, ++Published == 4);
			EXPECT_EQ(std::string(Release.m_aPackageUrl), "https://github.com/wxj881027/QmClient/releases/download/v3.4/" + Stem + (Published == 4 ? ".7z" : ".zip"));
			EXPECT_TRUE(ParseQmClientUpdateRelease(Json.c_str(), Json.size(), "3.3", Release, aError, sizeof(aError), false, Portable)) << aError;
		}
	}
}

TEST(QmClientUpdateManifest, SevenZipManifestCannotCrossPortableOrSetupBoundary)
{
	const std::string Json = R"({"schema":1,"version":"3.4","package":{"name":"QmClient-windows-portable.7z","size":10,"sha256":")" + std::string(64, 'a') + R"("},"files":[]})";
	SQmClientUpdateManifest Manifest;
	char aError[256];
	EXPECT_TRUE(ParseQmClientUpdateManifest(Json.c_str(), Json.size(), "3.3", Manifest, aError, sizeof(aError), false, false, true, true));
	EXPECT_FALSE(ParseQmClientUpdateManifest(Json.c_str(), Json.size(), "3.3", Manifest, aError, sizeof(aError), false, false, false, true));
	EXPECT_FALSE(ParseQmClientUpdateManifest(Json.c_str(), Json.size(), "3.3", Manifest, aError, sizeof(aError), false, true, true, true));
}

TEST(QmClientUpdateManifest, EmptyOrMalformedPreviewListIsFailureNotLatest)
{
	for(const char *pJson : {"[]", "[{}]", R"([{"tag_name":"v3.5-preview.1","draft":false,"prerelease":true,"assets":[]}])"})
	{
		SQmClientUpdateRelease Release;
		char aError[256];
		EXPECT_FALSE(ParseQmClientUpdateRelease(pJson, str_length(pJson), "3.4-preview.1", Release, aError, sizeof(aError), true));
		EXPECT_STREQ(aError, "Invalid GitHub release metadata");
	}
}

TEST(QmClientUpdateManifest, OlderIncompleteReleaseIsFailureNotLatest)
{
	const char *pJson = R"({"tag_name":"v3.3","draft":false,"prerelease":false,"assets":[]})";
	SQmClientUpdateRelease Release;
	char aError[256];
	EXPECT_FALSE(ParseQmClientUpdateRelease(pJson, str_length(pJson), "3.4", Release, aError, sizeof(aError)));
	EXPECT_STRNE(aError, "GitHub release version is not newer");
}

TEST(QmClientUpdateManifest, LargeDuplicateSevenZipAssetListIsRejected)
{
	std::string Json = R"({"tag_name":"v3.4","draft":false,"prerelease":false,"assets":[)";
	const std::string Asset = R"({"name":"QmClient-windows.7z","browser_download_url":"https://github.com/wxj881027/QmClient/releases/download/v3.4/QmClient-windows.7z"},)";
	for(int Index = 0; Index < 5000; ++Index)
		Json += Asset;
	Json += R"({"name":"QmClient-windows.7z.sig","browser_download_url":"https://github.com/wxj881027/QmClient/releases/download/v3.4/QmClient-windows.7z.sig"}]})";
	SQmClientUpdateRelease Release;
	char aError[256];
	EXPECT_FALSE(ParseQmClientUpdateRelease(Json.c_str(), Json.size(), "3.3", Release, aError, sizeof(aError)));
	EXPECT_STRNE(aError, "GitHub release version is not newer");
}

TEST(QmClientUpdateRelease, EqualAndOlderNormalOnlyReleaseDoesNotRequirePortableDownloadAssets)
{
	CJsonStringWriter Writer;
	WriteRelease(Writer, "v3.3", false);
	const std::string Json = Writer.GetOutputString();
	for(const char *pCurrentVersion : {"3.3", "3.4"})
	{
		SCOPED_TRACE(pCurrentVersion);
		SQmClientUpdateRelease Release;
		char aError[256];
		EXPECT_FALSE(ParseQmClientUpdateRelease(Json.c_str(), Json.size(), pCurrentVersion, Release, aError, sizeof(aError), false, true));
		EXPECT_STREQ(aError, "GitHub release version is not newer");
		EXPECT_STREQ(Release.m_aPackageUrl, "");
	}
}

TEST(QmClientUpdateRelease, NewerNormalOnlyReleaseStillRejectsPortableUpdate)
{
	CJsonStringWriter Writer;
	WriteRelease(Writer, "v3.4", false);
	const std::string Json = Writer.GetOutputString();
	SQmClientUpdateRelease Release;
	char aError[256];
	EXPECT_FALSE(ParseQmClientUpdateRelease(Json.c_str(), Json.size(), "3.3", Release, aError, sizeof(aError), false, true));
	EXPECT_STREQ(aError, "GitHub release is missing a required update asset");
}

TEST(QmClientUpdateRelease, OlderMalformedMetadataCannotBecomeNoUpdate)
{
	for(const char *pJson : {
		    R"({"tag_name":"v3.3","draft":false,"assets":[]})",
		    R"({"tag_name":"v3.3","draft":false,"prerelease":false,"assets":[{"name":"QmClient-windows.zip"}]})",
		    R"({"tag_name":"v3.3","draft":false,"prerelease":false,"assets":[{"name":"QmClient-windows.zip","browser_download_url":"https://example.com/file"}]})"})
	{
		SCOPED_TRACE(pJson);
		SQmClientUpdateRelease Release;
		char aError[256];
		EXPECT_FALSE(ParseQmClientUpdateRelease(pJson, str_length(pJson), "3.4", Release, aError, sizeof(aError), false, true));
		EXPECT_STRNE(aError, "GitHub release version is not newer");
	}
}

TEST(QmClientUpdateRelease, PreviewListRecognizesEqualNormalOnlyReleaseForPortableClient)
{
	CJsonStringWriter Writer;
	Writer.BeginArray();
	WriteRelease(Writer, "v3.3", false);
	Writer.EndArray();
	const std::string Json = Writer.GetOutputString();
	SQmClientUpdateRelease Release;
	char aError[256];
	EXPECT_FALSE(ParseQmClientUpdateRelease(Json.c_str(), Json.size(), "3.3", Release, aError, sizeof(aError), false, true));
	EXPECT_STREQ(aError, "GitHub release version is not newer");
}

TEST(QmClientReleaseInfo, EqualNormalReleaseRetainsNotesAndReportsPortablePackageUnavailable)
{
	const char *pJson = R"({"tag_name":"v3.3","draft":false,"prerelease":false,"body":"## Changes\nFixed update checks","assets":[{"name":"QmClient-windows.zip","browser_download_url":"https://github.com/wxj881027/QmClient/releases/download/v3.3/QmClient-windows.zip"}]})";
	SQmClientUpdateRelease Release;
	char aError[256];
	ASSERT_TRUE(ParseQmClientReleaseInfo(pJson, str_length(pJson), "3.3", Release, aError, sizeof(aError), false, true)) << aError;
	EXPECT_STREQ(Release.m_aVersion, "3.3");
	EXPECT_EQ(Release.m_Notes, "## Changes\nFixed update checks");
	EXPECT_FALSE(Release.m_NewVersion);
	EXPECT_FALSE(Release.m_PackageAvailable);
	EXPECT_FALSE(CanDownloadQmClientRelease(Release, false, true));
}

TEST(QmClientReleaseInfo, NewerReleaseWithoutMatchingPackageIsInformationSuccessAndCannotDownload)
{
	CJsonStringWriter Writer;
	WriteRelease(Writer, "v3.4", false);
	const std::string Json = Writer.GetOutputString();
	SQmClientUpdateRelease Release;
	char aError[256];
	ASSERT_TRUE(ParseQmClientReleaseInfo(Json.c_str(), Json.size(), "3.3", Release, aError, sizeof(aError), false, true)) << aError;
	EXPECT_TRUE(Release.m_NewVersion);
	EXPECT_FALSE(Release.m_PackageAvailable);
	EXPECT_FALSE(CanDownloadQmClientRelease(Release, true, true));
	EXPECT_STREQ(aError, "");
	EXPECT_STREQ(Release.m_aPackageUrl, "");
}

TEST(QmClientReleaseInfo, NewerEmptyAssetReleaseStillExposesVersionAndNotes)
{
	const char *pJson = R"({"tag_name":"v3.4","draft":false,"prerelease":false,"body":"Packages will follow","assets":[]})";
	SQmClientUpdateRelease Release;
	char aError[256];
	ASSERT_TRUE(ParseQmClientReleaseInfo(pJson, str_length(pJson), "3.3", Release, aError, sizeof(aError))) << aError;
	EXPECT_TRUE(Release.m_NewVersion);
	EXPECT_EQ(Release.m_Notes, "Packages will follow");
	EXPECT_FALSE(CanDownloadQmClientRelease(Release, false, false));
}

TEST(QmClientReleaseInfo, CompleteSignedReleaseCanDownloadOnlyWhenNewer)
{
	CJsonStringWriter Writer;
	WriteRelease(Writer, "v3.4", false);
	const std::string Json = Writer.GetOutputString();
	SQmClientUpdateRelease Release;
	char aError[256];
	ASSERT_TRUE(ParseQmClientReleaseInfo(Json.c_str(), Json.size(), "3.3", Release, aError, sizeof(aError))) << aError;
	EXPECT_TRUE(Release.m_PackageAvailable);
	EXPECT_TRUE(CanDownloadQmClientRelease(Release, false, false));
	ASSERT_TRUE(ParseQmClientReleaseInfo(Json.c_str(), Json.size(), "3.4", Release, aError, sizeof(aError))) << aError;
	EXPECT_TRUE(Release.m_PackageAvailable);
	EXPECT_FALSE(CanDownloadQmClientRelease(Release, false, false));
}

TEST(QmClientReleaseInfo, MissingSignatureCannotAuthorizeDownload)
{
	const char *pJson = R"({"tag_name":"v3.4","draft":false,"prerelease":false,"assets":[{"name":"QmClient-windows.zip","browser_download_url":"https://github.com/wxj881027/QmClient/releases/download/v3.4/QmClient-windows.zip"}]})";
	SQmClientUpdateRelease Release;
	char aError[256];
	ASSERT_TRUE(ParseQmClientReleaseInfo(pJson, str_length(pJson), "3.3", Release, aError, sizeof(aError))) << aError;
	EXPECT_FALSE(Release.m_PackageAvailable);
	EXPECT_FALSE(CanDownloadQmClientRelease(Release, false, false));
}

TEST(QmClientReleaseInfo, MalformedMetadataNotesAndForeignAssetsRemainFailures)
{
	for(const char *pJson : {
		    "<html>gateway error</html>",
		    R"({"tag_name":"v3.3","draft":false,"assets":[]})",
		    R"({"tag_name":"v3.3","draft":false,"prerelease":false,"body":{},"assets":[]})",
		    R"({"tag_name":"v3.3","draft":false,"prerelease":false,"assets":[{"name":"QmClient-windows.zip"}]})",
		    R"({"tag_name":"v3.3","draft":false,"prerelease":false,"assets":[{"name":"QmClient-windows.zip","browser_download_url":"https://example.com/file"}]})"})
	{
		SCOPED_TRACE(pJson);
		SQmClientUpdateRelease Release;
		char aError[256];
		EXPECT_FALSE(ParseQmClientReleaseInfo(pJson, str_length(pJson), "3.4", Release, aError, sizeof(aError), false, true));
	}
}

TEST(QmClientReleaseInfo, PreviewListKeepsNewestCandidateEvenWhenItsPackageIsNotPublished)
{
	CJsonStringWriter Writer;
	Writer.BeginArray();
	WriteRelease(Writer, "v3.4", true);
	WriteRelease(Writer, "v3.5", true, false, false);
	Writer.EndArray();
	const std::string Json = Writer.GetOutputString();
	SQmClientUpdateRelease Release;
	char aError[256];
	ASSERT_TRUE(ParseQmClientReleaseInfo(Json.c_str(), Json.size(), "3.3-preview.1", Release, aError, sizeof(aError), true)) << aError;
	EXPECT_STREQ(Release.m_aVersion, "3.5");
	EXPECT_TRUE(Release.m_Candidate);
	EXPECT_TRUE(Release.m_NewVersion);
	EXPECT_FALSE(Release.m_PackageAvailable);
}

TEST(QmClientReleaseInfo, CompleteSetupWithoutArchiveRequiresExistingNormalSetupInstallation)
{
	const char *pJson = R"({"tag_name":"v3.4","draft":false,"prerelease":false,"assets":[{"name":"QmClient-Setup.exe","browser_download_url":"https://github.com/wxj881027/QmClient/releases/download/v3.4/QmClient-Setup.exe"},{"name":"QmClient-Setup.exe.sig","browser_download_url":"https://github.com/wxj881027/QmClient/releases/download/v3.4/QmClient-Setup.exe.sig"},{"name":"QmClient-windows-setup-update.json","browser_download_url":"https://github.com/wxj881027/QmClient/releases/download/v3.4/QmClient-windows-setup-update.json"},{"name":"QmClient-windows-setup-update.json.sig","browser_download_url":"https://github.com/wxj881027/QmClient/releases/download/v3.4/QmClient-windows-setup-update.json.sig"}]})";
	SQmClientUpdateRelease Release;
	char aError[256];
	ASSERT_TRUE(ParseQmClientReleaseInfo(pJson, str_length(pJson), "3.3", Release, aError, sizeof(aError))) << aError;
	EXPECT_FALSE(Release.m_PackageAvailable);
	EXPECT_TRUE(CanDownloadQmClientRelease(Release, true, false));
	EXPECT_FALSE(CanDownloadQmClientRelease(Release, false, false));
	EXPECT_FALSE(CanDownloadQmClientRelease(Release, true, true));
}

TEST(QmClientReleaseInfo, OptionalNotesAcceptMissingNullAndStringsInInformationAndInstallParsers)
{
	struct SCase
	{
		const char *m_pField;
		const char *m_pNotes;
	};
	for(const auto &Case : {SCase{"", ""}, SCase{",\"body\":null", ""}, SCase{",\"body\":\"\"", ""}, SCase{",\"body\":\"Release notes\"", "Release notes"}})
	{
		SCOPED_TRACE(Case.m_pField);
		CJsonStringWriter Writer;
		WriteRelease(Writer, "v3.4", false);
		std::string Json = Writer.GetOutputString();
		Json.insert(Json.rfind('}'), Case.m_pField);
		SQmClientUpdateRelease Release;
		char aError[256];
		ASSERT_TRUE(ParseQmClientReleaseInfo(Json.c_str(), Json.size(), "3.3", Release, aError, sizeof(aError))) << aError;
		EXPECT_EQ(Release.m_Notes, Case.m_pNotes);
		ASSERT_TRUE(ParseQmClientUpdateRelease(Json.c_str(), Json.size(), "3.3", Release, aError, sizeof(aError))) << aError;
		EXPECT_EQ(Release.m_Notes, Case.m_pNotes);
	}
}

TEST(QmClientReleaseInfo, OptionalNotesRejectNonStringValuesInInformationAndInstallParsers)
{
	for(const char *pField : {",\"body\":{}", ",\"body\":[]", ",\"body\":42", ",\"body\":true"})
	{
		SCOPED_TRACE(pField);
		CJsonStringWriter Writer;
		WriteRelease(Writer, "v3.4", false);
		std::string Json = Writer.GetOutputString();
		Json.insert(Json.rfind('}'), pField);
		SQmClientUpdateRelease Release;
		char aError[256];
		EXPECT_FALSE(ParseQmClientReleaseInfo(Json.c_str(), Json.size(), "3.3", Release, aError, sizeof(aError)));
		EXPECT_FALSE(ParseQmClientUpdateRelease(Json.c_str(), Json.size(), "3.3", Release, aError, sizeof(aError)));
	}
}

TEST(QmClientReleaseInfo, Arm64ReleaseUsesArchSuffixedSetupAssets)
{
	// ARM64 只发布安装器通道，附件名带架构后缀；x64 客户端不应把这些附件当成自己的包。
	const char *pJson =
		"{\"tag_name\":\"v3.4-preview.200\",\"draft\":false,\"prerelease\":true,\"body\":\"\",\"assets\":["
		"{\"name\":\"QmClient-Setup-arm64.exe\",\"browser_download_url\":\"https://github.com/wxj881027/QmClient/releases/download/v3.4-preview.200/QmClient-Setup-arm64.exe\"},"
		"{\"name\":\"QmClient-Setup-arm64.exe.sig\",\"browser_download_url\":\"https://github.com/wxj881027/QmClient/releases/download/v3.4-preview.200/QmClient-Setup-arm64.exe.sig\"},"
		"{\"name\":\"QmClient-windows-setup-arm64-update.json\",\"browser_download_url\":\"https://github.com/wxj881027/QmClient/releases/download/v3.4-preview.200/QmClient-windows-setup-arm64-update.json\"},"
		"{\"name\":\"QmClient-windows-setup-arm64-update.json.sig\",\"browser_download_url\":\"https://github.com/wxj881027/QmClient/releases/download/v3.4-preview.200/QmClient-windows-setup-arm64-update.json.sig\"}"
		"]}";
	SQmClientUpdateRelease Release;
	char aError[256];
	ASSERT_TRUE(ParseQmClientReleaseInfo(pJson, str_length(pJson), "3.4-preview.100", Release, aError, sizeof(aError), true, false, true)) << aError;
	EXPECT_TRUE(Release.HasSetup());
	// ARM64 没有 7z/ZIP 附件，可用性只由 Setup 通道决定。
	EXPECT_FALSE(Release.m_PackageAvailable);
	EXPECT_TRUE(CanDownloadQmClientRelease(Release, false, false, true));
	EXPECT_FALSE(CanDownloadQmClientRelease(Release, false, false, false));
}
