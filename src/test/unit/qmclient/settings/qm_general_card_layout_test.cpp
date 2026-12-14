#include <engine/shared/config.h>

#include <game/client/QmUi/SettingsPersonalization.h>
#include <game/client/QmUi/cards/QmCardCatalog.h>
#include <game/client/QmUi/cards/QmRecordingCardLayout.h>

#include <gtest/gtest.h>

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
		qm_recording_card::RenderPersonalization(nullptr, Flow,
			[&](float *pReveal) {
				const bool Expanded = SettingsPersonalizationSectionEx(m_Personalization, Content, "deck:general-recording", m_Metrics, false, false,
					[](const void *, const CUIRect &, bool, bool) { return false; });
				*pReveal = Expanded ? 1.0f : 0.0f;
				return Expanded;
			},
			[&] {
				CUIRect Row;
				Flow.Control("general-demo-directory", m_Metrics.m_LineHeight, Row, ui_token::settings::RowGap(m_Metrics.m_LineSpacing));
			});
	}

	std::shared_ptr<const CSettingsContentLayout> MeasureRecording(float FrameDt = 0.0f, int MotionLevel = 0)
	{
		auto &vRows = m_RecordingLayout.ScratchDeclarations();
		const CSettingsContentLayoutScope Scope(vRows, &m_RecordingLayout.Animations());
		RecordingRows({0.0f, 0.0f, 320.0f, 0.0f}, FrameDt, MotionLevel, [](int *, const char *, const char *, const CUIRect &) {});
		return m_RecordingLayout.Resolve(vRows, 320.0f, 0, {});
	}
};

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
