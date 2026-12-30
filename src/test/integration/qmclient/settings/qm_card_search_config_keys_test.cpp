#include <base/str.h>

#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/cards/QmCardCatalog.h>

#include <gtest/gtest.h>

#include <algorithm>

namespace
{
	struct SSearchCase
	{
		const char *m_pConfigKey;
		const char *m_pLegacySearchTerm;
		const char *m_pCard;
	};

	constexpr SSearchCase s_aCases[] = {
		{"dummy_country", "cl_dummy_country", "deck:tee-identity"},
		{"dummy_clan", "cl_dummy_clan", "deck:tee-identity"},
		{"dummy_name", "cl_dummy_name", "deck:tee-identity"},
	};
}

TEST(QmCardSearchConfigKeys, ShowsRegisteredConfigNamesAndUsesThemAsMatchKeys)
{
	qm_card_order::CModel Model;
	Model.SetEntries(qm_card_registry::BuildDefaultEntries());
	for(const auto &Case : s_aCases)
	{
		SCOPED_TRACE(Case.m_pConfigKey);
		const auto vResults = qm_card_registry::SearchCards(Case.m_pConfigKey, Model);
		const auto Result = std::find_if(vResults.begin(), vResults.end(), [&Case](const auto &Candidate) {
			return str_comp(Candidate.m_pStableId, Case.m_pCard) == 0;
		});
		ASSERT_NE(Result, vResults.end());
		EXPECT_NE(std::find(Result->m_vMatches.begin(), Result->m_vMatches.end(), Case.m_pConfigKey), Result->m_vMatches.end());
		EXPECT_NE(std::find(Result->m_vMatchKeys.begin(), Result->m_vMatchKeys.end(), Case.m_pConfigKey), Result->m_vMatchKeys.end());
	}
}

TEST(QmCardSearchConfigKeys, RemovedSettingsDoNotAppearAsControlMatches)
{
	qm_card_order::CModel Model;
	Model.SetEntries(qm_card_registry::BuildDefaultEntries());
	for(const char *pQuery : {"qm_better_scoreboard", "qm_pred_margin_in_freeze", "qm_pred_margin_in_freeze_amount", "qm_warlist_spectate",
		    "qm_voice_agc_enable", "qm_voice_noise_suppress_enable", "qm_voice_noise_suppress_strength",
		    "Frozen prediction margin", "Use a fixed prediction margin while frozen", "Show enemy color in spectator menu",
		    "Auto gain control for mic (AGC, experimental)", "Noise reduction mode", "Simple noise reduction strength"})
	{
		SCOPED_TRACE(pQuery);
		// 卡片标题和相近设置仍可模糊命中，结果不能再指向已删除的控件。
		for(const auto &Result : qm_card_registry::SearchCards(pQuery, Model))
		{
			EXPECT_EQ(std::find(Result.m_vMatchKeys.begin(), Result.m_vMatchKeys.end(), pQuery), Result.m_vMatchKeys.end());
			EXPECT_EQ(std::find(Result.m_vMatches.begin(), Result.m_vMatches.end(), pQuery), Result.m_vMatches.end());
		}
	}
}

TEST(QmCardSearchConfigKeys, FormerSearchTermsUseCurrentConfigNamesAsMatchKeys)
{
	qm_card_order::CModel Model;
	Model.SetEntries(qm_card_registry::BuildDefaultEntries());
	for(const auto &Case : s_aCases)
	{
		SCOPED_TRACE(Case.m_pLegacySearchTerm);
		const auto vResults = qm_card_registry::SearchCards(Case.m_pLegacySearchTerm, Model);
		const auto Result = std::find_if(vResults.begin(), vResults.end(), [&Case](const auto &Candidate) {
			return str_comp(Candidate.m_pStableId, Case.m_pCard) == 0;
		});
		ASSERT_NE(Result, vResults.end());
		EXPECT_STREQ(Result->m_Target.m_pTab, "tee");
		EXPECT_NE(std::find(Result->m_vMatchKeys.begin(), Result->m_vMatchKeys.end(), Case.m_pConfigKey), Result->m_vMatchKeys.end());
	}
}

TEST(QmCardSearchConfigKeys, RetiredPlayerCardsResolveTheEditorForTheActiveProtocol)
{
	qm_card_order::CModel Model;
	Model.SetEntries(qm_card_registry::BuildDefaultEntries());
	EXPECT_TRUE(qm_card_catalog::CatalogPageStableIds("player").empty());
	for(const char *pOldId : {"deck:player-identity", "deck:player-country"})
	{
		const auto *pOld = qm_card_registry::FindByStableId(pOldId);
		ASSERT_NE(pOld, nullptr);
		EXPECT_STREQ(qm_card_registry::ResolveCardNavigationTarget(*pOld, Model).m_pStableId, "deck:tee-identity");
		const auto SixupTarget = qm_card_registry::ResolveCardNavigationTarget(*pOld, Model, true);
		EXPECT_STREQ(SixupTarget.m_pTab, "tee7");
		EXPECT_STREQ(SixupTarget.m_pStableId, "deck:tee7-editor");
	}
	for(const char *pQuery : {"player_name", "cl_dummy_country", "Choose country flag"})
	{
		SCOPED_TRACE(pQuery);
		const auto vResults = qm_card_registry::SearchCards(pQuery, Model, true);
		EXPECT_EQ(std::count_if(vResults.begin(), vResults.end(), [](const auto &Result) {
			return str_comp(Result.m_pStableId, "deck:tee7-editor") == 0 && str_comp(Result.m_Target.m_pTab, "tee7") == 0;
		}),
			1);
	}
}

TEST(QmCardSearchConfigKeys, MovedConfigKeysLocateTheirVisibleControlLabels)
{
	qm_card_order::CModel Model;
	Model.SetEntries(qm_card_registry::BuildDefaultEntries());
	struct SCase
	{
		const char *m_pKey;
		const char *m_pCard;
		const char *m_pTab;
		const char *m_pLabel;
	};
	constexpr SCase aCases[] = {
		{"qm_ui_scale", "deck:graphics-theme", "graphics-visual", "UI scale"},
		{"qm_hook_countdown", "qm:timers", "hud", "Enable hook countdown"},
		{"qm_voice_enable", "qm:voice", "qm-social", "Enable voice"},
		{"cl_run_on_join", "deck:ddnet-miscellaneous", "ddnet", "Run on join"},
		{"qm_cycle_tee_hue", "tclient:rainbow", "tee-effects", "Cycle custom Tee hue"},
		{"qm_emoticon_shadow", "qm:emoticons", "qm-social", "Emoticon shadow"},
		{"qm_steam_auto_launch", "deck:general-client", "general", "Launch Steam automatically when starting externally"},
		{"qm_monitoring_hud_opacity", "deck:graphics-display", "graphics", "Panel opacity"},
		{"qm_hud_island_enabled", "qm:dynamic_island", "hud", "Enable Dynamic Island"},
		{"cl_showquads", "deck:ddnet-background", "ddnet", "Show background quads"},
		{"qm_hud_notifications_enabled", "qm:hud_notifications", "hud", "Enable HUD notification bar"},
		{"qm_hud_notifications_system", "qm:hud_notifications", "hud", "Take over server information"},
		{"qm_hud_notifications_echo", "qm:hud_notifications", "hud", "Take over Echo messages"},
		{"qm_hud_notifications_show_prompts", "qm:hud_notifications", "hud", "Take over important server prompts"},
		{"qm_hud_notifications_show_unknown", "qm:hud_notifications", "hud", "Take over unknown server messages"},
		{"qm_hud_notifications_show_basic_info", "qm:hud_notifications", "hud", "Take over basic server information"},
		{"qm_hud_notifications_show_help_info", "qm:hud_notifications", "hud", "Take over server help and usage messages"},
		{"qm_hud_notifications_hold_ms", "qm:hud_notifications", "hud", "Notification hold time"},
		{"qm_hud_notifications_text_size", "qm:hud_notifications", "hud", "Notification text size"},
		{"qm_hud_notifications_max_visible", "qm:hud_notifications", "hud", "Max visible notifications"},
		{"qm_hud_notifications_edge_margin", "qm:hud_notifications", "hud", "Edge margin"},
		{"qm_hud_notifications_bg_color", "qm:hud_notifications", "hud", "Notification background"},
		{"qm_hud_notifications_anim_type", "qm:hud_notifications", "hud", "Popup animation"},
		{"qm_ui_theme_preset", "deck:graphics-theme", "graphics-visual", "Theme"},
	};
	for(const auto &Case : aCases)
	{
		SCOPED_TRACE(Case.m_pKey);
		const auto vResults = qm_card_registry::SearchCards(Case.m_pKey, Model);
		const auto Result = std::find_if(vResults.begin(), vResults.end(), [&](const auto &Candidate) {
			return str_comp(Candidate.m_pStableId, Case.m_pCard) == 0;
		});
		ASSERT_NE(Result, vResults.end());
		EXPECT_STREQ(Result->m_Target.m_pTab, Case.m_pTab);
		EXPECT_STREQ(Result->m_Target.m_pStableId, Case.m_pCard);
		EXPECT_NE(std::find(Result->m_vMatchKeys.begin(), Result->m_vMatchKeys.end(), Case.m_pKey), Result->m_vMatchKeys.end());
		EXPECT_NE(std::find(Result->m_vMatchKeys.begin(), Result->m_vMatchKeys.end(), Case.m_pLabel), Result->m_vMatchKeys.end());
	}
}

TEST(QmCardSearchConfigKeys, RecordingCardOmitsExportEncodingOptions)
{
	qm_card_order::CModel Model;
	Model.SetEntries(qm_card_registry::BuildDefaultEntries());
	constexpr const char *apQueries[] = {
		"Video quality CRF",
		"cl_video_crf",
		"Recorder FPS",
		"cl_video_recorder_fps",
		"Render preset",
		"cl_video_preset",
		"cl_video_x264_preset",
	};
	for(const char *pQuery : apQueries)
	{
		SCOPED_TRACE(pQuery);
		const auto vResults = qm_card_registry::SearchCards(pQuery, Model);
		EXPECT_TRUE(std::none_of(vResults.begin(), vResults.end(), [](const auto &Candidate) {
			return str_comp(Candidate.m_pStableId, "deck:general-recording") == 0;
		}));
	}
}
