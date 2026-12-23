#include <engine/shared/config.h>

#include <game/client/QmUi/SettingsPersonalization.h>
#include <game/client/QmUi/cards/QmCardCatalog.h>
#include <game/client/QmUi/cards/QmFeatureModules.h>
#include <game/client/QmUi/cards/QmRecordingCardLayout.h>

#include <gtest/gtest.h>

#include <string>

class CQmGeneralCardLayoutTest : public ::testing::Test
{
	CConfig m_OriginalConfig;

protected:
	CSettingsContentLayoutCache m_RecordingLayout;
	CSettingsPersonalizationState m_Personalization;
	SSettingsContentMetrics m_Metrics{};

	void SetUp() override
	{
		m_OriginalConfig = g_Config;
		g_Config.m_ClAutoDemoRecord = 0;
		g_Config.m_ClAutoScreenshot = 0;
		g_Config.m_ClAutoStatboardScreenshot = 0;
		g_Config.m_ClAutoCSV = 0;
		g_Config.m_ClDyncam = 0;
		g_Config.m_ClMouseFollowfactor = 0;
		m_Metrics.m_LineHeight = 20.0f;
		m_Metrics.m_LineSpacing = 4.0f;
		m_Metrics.m_UiScale = 1.0f;
	}

	void TearDown() override
	{
		g_Config = m_OriginalConfig;
	}

	template<typename TLimit>
	void RecordingRows(CUIRect Content, float FrameDt, int MotionLevel, TLimit &&DrawLimit)
	{
		CSettingsContentLayoutFlow Flow(Content);
		qm_recording_card::RenderRetentionRows(Flow, m_Metrics, g_Config, [](int *, const char *, const char *, const CUIRect &) {}, std::forward<TLimit>(DrawLimit), [&](const char *pId, bool Enabled) { return SettingsDependentRows::Reveal(pId, nullptr, Flow, Enabled, FrameDt, MotionLevel, m_Metrics.m_UiScale, UINT64_MAX, -1.0f, m_Metrics.m_LineSpacing); }, [] {});
		qm_recording_card::RenderPersonalization(nullptr, Flow, [&](float *pReveal) {
				const bool Expanded = SettingsPersonalizationSectionEx(m_Personalization, Content, "deck:general-recording", m_Metrics, false, false,
					[](const void *, const CUIRect &, bool, bool) { return false; });
				*pReveal = Expanded ? 1.0f : 0.0f;
				return Expanded; }, [&] {
				CUIRect Row;
				Flow.Control("general-demo-directory", m_Metrics.m_LineHeight, Row, ui_token::settings::RowGap(m_Metrics.m_LineSpacing)); });
	}

	std::string FeatureDetails(CSettingsContentLayoutCache &Cache, const qm_feature_modules::SActivity &Activity, const char *pId)
	{
		auto &vRows = Cache.ScratchDeclarations();
		CUIRect Rect{0, 0, 300, 0};
		{
			const CSettingsContentLayoutScope Declare(vRows);
			CSettingsContentLayoutFlow Flow(Rect);
			qm_feature_modules::RenderRows(Flow, m_Metrics, g_Config, Activity, true,
				[](const auto &, const CUIRect &, bool) { return false; }, {}, [](const CUIRect &, const char *) {});
		}
		const auto pLayout = Cache.Resolve(vRows, Rect.w, 0, {});
		const auto *pRow = pLayout->Find(pId);
		return pRow ? pRow->m_Declaration.m_Text : "";
	}

	std::shared_ptr<const CSettingsContentLayout> MeasureRecording(float FrameDt = 0.0f, int MotionLevel = 0)
	{
		auto &vRows = m_RecordingLayout.ScratchDeclarations();
		const CSettingsContentLayoutScope Scope(vRows, &m_RecordingLayout.Animations());
		RecordingRows({0.0f, 0.0f, 320.0f, 0.0f}, FrameDt, MotionLevel, [](int *, const char *, const char *, const CUIRect &) {});
		return m_RecordingLayout.Resolve(vRows, 320.0f, 0, {});
	}
};

TEST_F(CQmGeneralCardLayoutTest, FeatureSwitchesOnlyCommitInputAndKeepPersonalSettings)
{
	g_Config.m_Qm3DParticles = 0;
	g_Config.m_QmVoiceEnable = 0;
	g_Config.m_QmSmtcEnable = 1;
	g_Config.m_QmLyricsEnable = 1;
	g_Config.m_Qm3DParticlesCount = 37;
	g_Config.m_QmLyricsLanguage = 2;
	g_Config.m_QmSmtcShowHud = 0;
	g_Config.m_QmVoiceStereo = 1;
	g_Config.m_QmTeeTrail = 0;
	g_Config.m_QmTeeTrailLength = 82;
	g_Config.m_QmTeeTrailOthers = 0;
	g_Config.m_QmHudIslandEnabled = 1;
	g_Config.m_QmHudIslandBgOpacity = 49;
	qm_feature_modules::SActivity Activity{};
	Activity.m_MediaSupported = true;
	Activity.m_VoiceSupported = true;
	Activity.m_LyricsSupported = true;
	const auto Render = [&](const char *pClicked, bool ReadOnly) {
		CUIRect Rect{0, 0, 240, 600};
		CSettingsContentLayoutFlow Flow(Rect);
		qm_feature_modules::RenderRows(Flow, m_Metrics, g_Config, Activity, ReadOnly,
			[pClicked](const auto &Feature, const CUIRect &, bool) { return str_comp(Feature.m_pId, pClicked) == 0; },
			{}, [](const CUIRect &, const char *) {});
	};
	CSettingsContentLayoutCache Cache;
	auto &vRows = Cache.ScratchDeclarations();
	{
		const CSettingsContentLayoutScope Declare(vRows);
		Render("feature-voice", false);
	}
	const auto pLayout = Cache.Resolve(vRows, 240, 0, {});
	{
		const CSettingsContentLayoutScope Draw(*pLayout, ESettingsContentPass::DRAW);
		Render("feature-voice", false);
	}
	const CSettingsContentLayoutScope Input(*pLayout, ESettingsContentPass::INPUT);
	Render("feature-voice", true);
	EXPECT_EQ(g_Config.m_QmVoiceEnable, 0);
	Render("feature-media", false);
	EXPECT_EQ(g_Config.m_QmSmtcEnable, 0);
	EXPECT_EQ(g_Config.m_QmLyricsEnable, 1);
	Render("feature-lyrics", false);
	EXPECT_EQ(g_Config.m_QmLyricsEnable, 0);
	Render("feature-media", false);
	EXPECT_EQ(g_Config.m_QmSmtcEnable, 1);
	EXPECT_EQ(g_Config.m_QmLyricsEnable, 0);
	Render("feature-particles", false);
	EXPECT_EQ(g_Config.m_Qm3DParticles, 1);
	Render("feature-trails", true);
	EXPECT_EQ(g_Config.m_QmTeeTrail, 0);
	Render("feature-trails", false);
	EXPECT_EQ(g_Config.m_QmTeeTrail, 1);
	Render("feature-trails", false);
	EXPECT_EQ(g_Config.m_QmTeeTrail, 0);
	EXPECT_EQ(g_Config.m_QmTeeTrailLength, 82);
	EXPECT_EQ(g_Config.m_QmTeeTrailOthers, 0);
	Render("feature-island", false);
	EXPECT_EQ(g_Config.m_QmHudIslandEnabled, 0);
	EXPECT_EQ(g_Config.m_QmSmtcEnable, 1);
	EXPECT_EQ(g_Config.m_QmLyricsEnable, 0);
	Render("feature-island", false);
	EXPECT_EQ(g_Config.m_QmHudIslandEnabled, 1);
	EXPECT_EQ(g_Config.m_QmHudIslandBgOpacity, 49);
	Render("feature-voice", false);
	EXPECT_EQ(g_Config.m_QmVoiceEnable, 1);
	Activity.m_MediaSupported = false;
	Render("feature-media", false);
	EXPECT_EQ(g_Config.m_QmSmtcEnable, 1);
	EXPECT_EQ(g_Config.m_Qm3DParticlesCount, 37);
	EXPECT_EQ(g_Config.m_QmLyricsLanguage, 2);
	EXPECT_EQ(g_Config.m_QmSmtcShowHud, 0);
	EXPECT_EQ(g_Config.m_QmVoiceStereo, 1);
}

TEST_F(CQmGeneralCardLayoutTest, MediaStatusFollowsTheWorkerWhileReenableIsPending)
{
	CSettingsContentLayoutCache Cache;
	qm_feature_modules::SActivity Activity{};
	Activity.m_MediaSupported = true;
	g_Config.m_QmSmtcEnable = 1;
	const auto MediaDetails = [&] { return FeatureDetails(Cache, Activity, "feature-media-info"); };
	EXPECT_EQ(MediaDetails().find(Localize("Idle")), 0u);
	Activity.m_MediaRunning = true;
	EXPECT_EQ(MediaDetails().find(Localize("Running")), 0u);
	Activity.m_MediaRunning = false;
	Activity.m_MediaStopping = true;
	g_Config.m_QmSmtcEnable = 0;
	EXPECT_EQ(MediaDetails().find(Localize("Stopping…")), 0u);
	g_Config.m_QmSmtcEnable = 1;
	EXPECT_EQ(MediaDetails().find(Localize("Stopping…")), 0u);
	Activity.m_MediaStopping = false;
	Activity.m_MediaRunning = true;
	EXPECT_EQ(MediaDetails().find(Localize("Running")), 0u);
}

TEST_F(CQmGeneralCardLayoutTest, TrailStatusDistinguishesWaitingForGameplayFromAnActiveSession)
{
	CSettingsContentLayoutCache Cache;
	const auto TrailDetails = [&](bool Active) -> std::string {
		qm_feature_modules::SActivity Activity{};
		Activity.m_TrailsActive = Active;
		return FeatureDetails(Cache, Activity, "feature-trails-info");
	};
	g_Config.m_QmTeeTrail = 1;
	EXPECT_EQ(TrailDetails(false).find(Localize("Idle")), 0u);
	EXPECT_EQ(TrailDetails(true).find(Localize("Running")), 0u);
	g_Config.m_QmTeeTrail = 0;
	EXPECT_EQ(TrailDetails(true).find(Localize("Off")), 0u);
}

TEST_F(CQmGeneralCardLayoutTest, IslandStatusRequiresAVisibleMainIsland)
{
	CSettingsContentLayoutCache Cache;
	qm_feature_modules::SActivity Activity{};
	const auto Details = [&] { return FeatureDetails(Cache, Activity, "feature-island-info"); };
	g_Config.m_QmHudIslandEnabled = 1;
	EXPECT_EQ(Details().find(Localize("Idle")), 0u);
	Activity.m_IslandActive = true;
	EXPECT_EQ(Details().find(Localize("Running")), 0u);
	g_Config.m_QmHudIslandEnabled = 0;
	EXPECT_EQ(Details().find(Localize("Off")), 0u);
}

TEST_F(CQmGeneralCardLayoutTest, FeatureDetailsWrapBeforeTheNextSwitchInNarrowColumns)
{
	CSettingsContentLayoutCache Cache;
	auto &vRows = Cache.ScratchDeclarations();
	CUIRect Rect{0, 0, 132, 0};
	{
		const CSettingsContentLayoutScope Declare(vRows);
		CSettingsContentLayoutFlow Flow(Rect);
		qm_feature_modules::RenderRows(Flow, m_Metrics, g_Config, {}, false,
			[](const auto &, const CUIRect &, bool) { return false; }, {}, [](const CUIRect &, const char *) {});
	}
	const auto pLayout = Cache.Resolve(vRows, Rect.w, 0, [](const char *, float, float Size) { return Size * 4; });
	const auto *pDetails = pLayout->Find("feature-particles-info");
	const auto *pNext = pLayout->Find("feature-voice");
	ASSERT_NE(pDetails, nullptr);
	ASSERT_NE(pNext, nullptr);
	EXPECT_GE(pDetails->m_Rect.h, m_Metrics.m_SmallSize * 4);
	EXPECT_LE(pDetails->m_Rect.y + pDetails->m_Rect.h, pNext->m_Rect.y);
	EXPECT_LE(pNext->m_Rect.x + pNext->m_Rect.w, Rect.w);
}

TEST_F(CQmGeneralCardLayoutTest, RevealingASettingsRowInvalidatesSharedCardDefinitions)
{
	struct SCase
	{
		const char *m_pName;
		int *m_pSetting;
	};
	const SCase aCases[] = {
		{"cl_auto_demo_record", &g_Config.m_ClAutoDemoRecord},
		{"cl_auto_screenshot", &g_Config.m_ClAutoScreenshot},
		{"cl_auto_statboard_screenshot", &g_Config.m_ClAutoStatboardScreenshot},
		{"cl_auto_csv", &g_Config.m_ClAutoCSV},
		{"cl_dyncam", &g_Config.m_ClDyncam},
		{"cl_mouse_followfactor", &g_Config.m_ClMouseFollowfactor},
	};
	for(const auto &Case : aCases)
	{
		SCOPED_TRACE(Case.m_pName);
		const uint64_t Before = qm_card_catalog::MeasureContentRevision(8, 8);
		*Case.m_pSetting = 1;
		EXPECT_NE(qm_card_catalog::MeasureContentRevision(8, 8), Before);
		*Case.m_pSetting = 0;
	}
}

TEST_F(CQmGeneralCardLayoutTest, EditingRefreshRateDoesNotRecreateCardDefinitions)
{
	g_Config.m_ClRefreshRate = 60;
	const uint64_t Before = qm_card_catalog::MeasureContentRevision(8, 8);
	g_Config.m_ClRefreshRate = 480;
	EXPECT_EQ(qm_card_catalog::MeasureContentRevision(8, 8), Before);
}

TEST_F(CQmGeneralCardLayoutTest, LoadingMoreThemesInvalidatesSharedCardDefinitions)
{
	const uint64_t Before = qm_card_catalog::MeasureContentRevision(8, 3);
	EXPECT_NE(qm_card_catalog::MeasureContentRevision(8, 7), Before);
}

TEST_F(CQmGeneralCardLayoutTest, UpdatingTheLanguageListInvalidatesSharedCardDefinitions)
{
	const uint64_t Before = qm_card_catalog::MeasureContentRevision(3, 8);
	EXPECT_NE(qm_card_catalog::MeasureContentRevision(7, 8), Before);
}

TEST_F(CQmGeneralCardLayoutTest, EachRetentionLimitFollowsItsOwnToggleWithPersonalizationClosed)
{
	struct SCase
	{
		int *m_pEnabled;
		const char *m_pToggleId;
		const char *m_pLimitId;
	};
	const SCase aCases[] = {
		{&g_Config.m_ClAutoDemoRecord, "general-auto-demo-record", "general-auto-demo-max"},
		{&g_Config.m_ClAutoScreenshot, "general-auto-screenshot", "general-auto-screenshot-max"},
		{&g_Config.m_ClAutoStatboardScreenshot, "general-auto-statboard-screenshot", "general-auto-statboard-screenshot-max"},
		{&g_Config.m_ClAutoCSV, "general-auto-csv", "general-auto-csv-max"},
	};
	const auto pAllOff = MeasureRecording();
	const float SubRowGap = ui_token::settings::SubRowGap(m_Metrics.m_LineSpacing);
	for(const auto &Case : aCases)
	{
		SCOPED_TRACE(Case.m_pLimitId);
		EXPECT_EQ(pAllOff->Find(Case.m_pLimitId), nullptr);
		*Case.m_pEnabled = 1;
		const auto pOpen = MeasureRecording();
		const auto *pToggle = pOpen->Find(Case.m_pToggleId);
		const auto *pLimit = pOpen->Find(Case.m_pLimitId);
		ASSERT_NE(pToggle, nullptr);
		ASSERT_NE(pLimit, nullptr);
		EXPECT_FLOAT_EQ(pLimit->m_Rect.y, pToggle->m_Rect.y + pToggle->m_Rect.h + SubRowGap);
		EXPECT_FLOAT_EQ(pOpen->Height(), pAllOff->Height() + m_Metrics.m_LineHeight + SubRowGap);
		EXPECT_EQ(pOpen->Find("general-demo-directory"), nullptr);
		for(const auto &Other : aCases)
			EXPECT_EQ(pOpen->Find(Other.m_pLimitId) != nullptr, Other.m_pEnabled == Case.m_pEnabled);
		*Case.m_pEnabled = 0;
		const auto pClosed = MeasureRecording();
		EXPECT_EQ(pClosed->Find(Case.m_pLimitId), nullptr);
		EXPECT_FLOAT_EQ(pClosed->Height(), pAllOff->Height());
	}
}

TEST_F(CQmGeneralCardLayoutTest, ClosingRetentionLimitAnimatesItsHeightWithoutReplayingInput)
{
	constexpr float FrameDt = 1.0f / 60.0f;
	const auto pClosed = MeasureRecording(FrameDt, 2);
	const auto AdvanceFrame = [&](const CSettingsContentLayout &Layout) {
		const CSettingsContentLayoutScope Scope(Layout, ESettingsContentPass::INPUT);
		RecordingRows({0.0f, 0.0f, 320.0f, Layout.Height()}, FrameDt, 2,
			[](int *, const char *, const char *, const CUIRect &) {});
	};
	g_Config.m_ClAutoCSV = 1;
	AdvanceFrame(*pClosed);
	const auto pOpening = MeasureRecording(FrameDt, 2);
	const auto *pOpeningLimit = pOpening->FindReveal("general-auto-csv-max");
	ASSERT_NE(pOpeningLimit, nullptr);
	EXPECT_GT(pOpeningLimit->m_Progress, 0.0f);
	EXPECT_LT(pOpeningLimit->m_Progress, 1.0f);
	auto pOpen = pOpening;
	for(int Frame = 0; Frame < 60; ++Frame)
	{
		AdvanceFrame(*pOpen);
		pOpen = MeasureRecording(FrameDt, 2);
	}
	const auto *pOpenLimit = pOpen->Find("general-auto-csv-max");
	ASSERT_NE(pOpenLimit, nullptr);
	EXPECT_FLOAT_EQ(pOpenLimit->m_Rect.h, m_Metrics.m_LineHeight);
	{
		const CSettingsContentLayoutScope Scope(*pOpen, ESettingsContentPass::INPUT);
		int Calls = 0;
		const auto DrawLimit = [&](int *pValue, const char *, const char *, const CUIRect &) {
			EXPECT_EQ(pValue, &g_Config.m_ClAutoCSVMax);
			++Calls;
		};
		const CUIRect Content{0.0f, 0.0f, 320.0f, pOpen->Height()};
		RecordingRows(Content, FrameDt, 2, DrawLimit);
		EXPECT_EQ(Calls, 1);

		g_Config.m_ClAutoCSV = 0;
		RecordingRows(Content, FrameDt, 2, DrawLimit);
		EXPECT_EQ(Calls, 1);
	}
	const auto pClosing = MeasureRecording(FrameDt, 2);
	EXPECT_LT(pClosing->Height(), pOpen->Height());
	EXPECT_GT(pClosing->Height(), pClosed->Height());
	auto pSettled = pClosing;
	for(int Frame = 0; Frame < 60; ++Frame)
	{
		AdvanceFrame(*pSettled);
		pSettled = MeasureRecording(FrameDt, 2);
	}
	EXPECT_EQ(pSettled->Find("general-auto-csv-max"), nullptr);
	EXPECT_FLOAT_EQ(pSettled->Height(), pClosed->Height());
}

TEST_F(CQmGeneralCardLayoutTest, RecordingDirectoriesStartOneRowGapBelowThePersonalizationFold)
{
	m_Personalization.Section("deck:general-recording") = true;
	const auto pLayout = MeasureRecording();
	const auto *pFold = pLayout->Find("personalization");
	const auto *pDirectory = pLayout->Find("general-demo-directory");
	ASSERT_NE(pFold, nullptr);
	ASSERT_NE(pDirectory, nullptr);
	const float Gap = ui_token::settings::RowGap(m_Metrics.m_LineSpacing);
	EXPECT_FLOAT_EQ(pDirectory->m_Rect.y, pFold->m_Rect.y + pFold->m_Rect.h + Gap);
}
