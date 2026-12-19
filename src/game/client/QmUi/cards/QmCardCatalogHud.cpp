#include "QmCardCatalogInternal.h"

#include <engine/shared/config.h>
#include <engine/shared/localization.h>

#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/SettingsRowReveal.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/components/hud_media_island_logic.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/qm_music_hook_registry.h>
#include <game/client/gameclient.h>
#include <game/client/ui_scrollregion.h>
#include <game/localization.h>

#include <algorithm>
#include <iterator>

// HUD 分类卡片模块（14 张）：卡片的高度测量、重测版本、预布局输入与内容渲染都在这里，
// 页面（栖梦「HUD」页、搜索页）只声明"这一页有这些卡"。
namespace qm_card_catalog
{
	namespace
	{
		using qm_module::EQmModuleId;

		// 开关倒计时显示位置的两个复选框：渲染与卡片预布局必须共用同一组 id，否则同一次点击会被处理两次。
		int s_SwitchCountdownFollowTeeId;
		int s_SwitchCountdownMediaIslandId;

	} // namespace

	void FillLyricsLayoutState(SQmFunctionCardLayoutState &State, const CGameClient &GameClient)
	{
		const auto Source = GameClient.m_MusicAppWatcher.ActiveSource();
		const bool ShowSetup = Source == EQmMusicSource::LX_MUSIC && GameClient.m_LxMusicIntegration.NeedsOpenApiSetup();
		State.m_LyricsSourceRevision = (static_cast<uint64_t>(Source) << 1) | (ShowSetup ? 1u : 0u);
	}

	const void *SwitchCountdownFollowTeeId()
	{
		return &s_SwitchCountdownFollowTeeId;
	}

	const void *SwitchCountdownMediaIslandId()
	{
		return &s_SwitchCountdownMediaIslandId;
	}

	void QmCardRenderHook::RenderQmHudDynamicIslandContent(CMenus *pMenus, CUIRect &Content, float LineHeight, float LineSpacing)
	{
		pMenus->RenderQmHudDynamicIslandContent(Content, LineHeight, LineSpacing);
	}

	void QmCardRenderHook::RenderQmHudTimersContent(CMenus *pMenus, CUIRect &Content)
	{
		pMenus->RenderQmHudTimersContent(Content);
	}

	bool BuildHudCard(const SQmCardBuildContext &Ctx, const EQmModuleId Id, SSettingsCardDefinition &Out)
	{
		CMenus *pMenus = Ctx.m_pMenus;
		const SSettingsContentMetrics Metrics = Ctx.m_Metrics;
		const float LineHeight = Metrics.m_LineHeight;
		const float BodySize = Metrics.m_BodySize;
		const float LineSpacing = Metrics.m_LineSpacing;
		const float LabelWidth = Ctx.m_LabelWidth;
		const bool ReadOnly = Ctx.m_ReadOnly;

		const auto Add = [&](const EQmModuleId ModuleId, const char *pStableId, const char *pTitle, const char *pSubtitle, const FSettingsCardRenderMeasured &Render) {
			MakeModuleCard(
				Ctx,
				ModuleId,
				pStableId,
				pTitle,
				pSubtitle,
				Render,
				Out);
			UseDeclaredModuleContent(Ctx, Out);
		};

		switch(Id)
		{
		case EQmModuleId::DummyMiniView:
			Add(Id, "qm:dummy_miniview", "Dummy Window", "Show a small view of the dummy", [pMenus, LineHeight, BodySize, LineSpacing, LabelWidth, ReadOnly](CUIRect &Content) { qm_card_catalog::QmCardRenderHook::RenderQmHudDummyMiniViewContent(pMenus, Content, LineHeight, BodySize, LineSpacing, LabelWidth, g_Config.m_QmDummyMiniView != 0, ReadOnly); });
			return true;
		case EQmModuleId::Coords:
			Add(Id, "qm:coords", "Show Coordinates", "Show coordinates above players", [pMenus, Metrics, LabelWidth, ReadOnly](CUIRect &Content) { qm_card_catalog::QmCardRenderHook::RenderQmHudCoordsContent(pMenus, Content, Metrics, LabelWidth, ReadOnly); });
			return true;
		case EQmModuleId::PlayerStats:
			Add(Id, "qm:player_stats", "Player data", "Player stats and info display", [pMenus, LineHeight, BodySize, LineSpacing, LabelWidth, ReadOnly](CUIRect &Content) { qm_card_catalog::QmCardRenderHook::RenderQmHudPlayerStatsContent(pMenus, Content, LineHeight, BodySize, LineSpacing, LabelWidth, ReadOnly); });
			return true;
		case EQmModuleId::InputOverlay:
			Add(Id, "qm:input_overlay", "Input overlay", "Input overlay display", [pMenus, Metrics, LabelWidth, ReadOnly](CUIRect &Content) { qm_card_catalog::QmCardRenderHook::RenderQmHudInputOverlayContent(pMenus, Content, Metrics, LabelWidth, ReadOnly); });
			return true;
		case EQmModuleId::HudNotifications:
			Add(Id, "qm:hud_notifications", "HUD notification bar", "Show important server prompts and Echo messages as popups", [pMenus, Metrics, LabelWidth, ReadOnly](CUIRect &Content) {
				qm_card_catalog::QmCardRenderHook::RenderQmHudNotificationsBasicContent(pMenus, Content, Metrics, LabelWidth, ReadOnly);
				// 高级内容自己按 m_QmHudNotificationsShowAdvanced 做显隐与过渡：这里无条件调用，
				// 收起动画才能播完，否则配置一变内容就凭空消失、高度直接塌掉。
				qm_card_catalog::QmCardRenderHook::RenderQmHudNotificationsAdvancedContent(pMenus, Content, Metrics, LabelWidth, ReadOnly);
			});
			return true;
		case EQmModuleId::Voice:
			Add(Id, "qm:voice", "Voice", "Voice chat settings and diagnostics", [pMenus, Metrics, LabelWidth, ReadOnly](CUIRect &Content) { qm_card_catalog::QmCardRenderHook::RenderQmHudVoiceContent(pMenus, Content, Metrics, LabelWidth, ReadOnly); });
			return true;
		case EQmModuleId::DynamicIsland:
			Add(Id, "qm:dynamic_island", "Dynamic Island", "HUD island appearance settings", [pMenus, LineHeight, LineSpacing](CUIRect &Content) { qm_card_catalog::QmCardRenderHook::RenderQmHudDynamicIslandContent(pMenus, Content, LineHeight, LineSpacing); });
			return true;
		case EQmModuleId::Timers:
			Add(Id, "qm:timers", "Timers", "Configure hook and switch countdowns", [pMenus](CUIRect &Content) { QmCardRenderHook::RenderQmHudTimersContent(pMenus, Content); });
			return true;
		case EQmModuleId::Lyrics:
			Add(Id, "qm:lyrics", "Lyrics", "Configure the lyrics display", [pMenus, LineHeight, LineSpacing, ReadOnly](CUIRect &Content) { qm_card_catalog::QmCardRenderHook::RenderQmHudLyricsContent(pMenus, Content, LineHeight, LineSpacing, ReadOnly); });
			return true;
		case EQmModuleId::Background3D:
			Add(Id, "qm:background_3d", "3D Background", "Configure background 3D particle effects", [pMenus, Metrics, LabelWidth, ReadOnly](CUIRect &Content) { qm_card_catalog::QmCardRenderHook::RenderQmHudBackground3DContent(pMenus, Content, Metrics, LabelWidth, ReadOnly); });
			return true;
		case EQmModuleId::GoresDrownBoard:
			Add(Id, "qm:gores_drown_board", "Gores HUD", "Gores drown board and ahead/behind Tees", [pMenus, LineHeight, BodySize, LineSpacing, LabelWidth, ReadOnly](CUIRect &Content) { qm_card_catalog::QmCardRenderHook::RenderQmHudGoresDrownBoardContent(pMenus, Content, LineHeight, BodySize, LineSpacing, LabelWidth, ReadOnly); });
			return true;
		default:
			return false;
		}
	}
} // namespace qm_card_catalog

void CMenus::RenderQmHudInputOverlayContent(CUIRect &Content, const SSettingsContentMetrics &Metrics, float LabelWidth, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	const auto DeclaredCheckbox = [&](CUIRect &, float Height, float Spacing, const void *pId, const char *pTextId, const char *pText, int *pValue) {
		CUIRect Row;
		// 行距由这一行自己声明（A 型），不再行后补 Space：与 HudContent 里的同名 helper 同一套写法。
		const bool Changed = Flow.Control(pTextId, Height, Row, Spacing) && RenderQmHudCheckbox(Row, Height, 0.0f, pId, pTextId, pText, pValue);
		return Changed;
	};
	const float LineHeight = Metrics.m_LineHeight;
	const float BodySize = Metrics.m_BodySize;
	const float LineSpacing = Metrics.m_LineSpacing;
	DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmInputOverlay, "Show inputs", Localize("Show inputs"), &g_Config.m_QmInputOverlay);
	const auto InputOverlayRows = SettingsDependentRows::Reveal("input-overlay", this, Flow, g_Config.m_QmInputOverlay);
	if(!InputOverlayRows)
		return;

	// 与歌词卡片一致的预览区：暗色圆角底板 + 裁剪，实时复用当前布局/配色/透明度。
	CUIRect Preview;
	if(Flow.Control("qm-client-input-overlay-preview", LineHeight * 6.0f, Preview, ui_token::settings::RowGap(LineSpacing)) &&
		Flow.Drawing() && !PrewarmOnly && !Ui()->DrawingSuppressed() && g_Config.m_QmInputOverlay)
	{
		Preview.Draw(ui_token::color::PREVIEW_BACKDROP, IGraphics::CORNER_ALL, ui_token::radius::BASE);
		Ui()->ClipEnable(&Preview);
		GameClient()->m_InputOverlay.RenderPreview(Preview);
		Ui()->ClipDisable();
	}

	DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmInputOverlayBongo, "Bongo Tee", Localize("Bongo Tee"), &g_Config.m_QmInputOverlayBongo);
	if(const auto BongoOptions = SettingsDependentRows::Reveal("input-overlay-bongo-skin", this, Flow, g_Config.m_QmInputOverlayBongo))
	{
		DeclaredCheckbox(Content, LineHeight, ui_token::settings::SubRowGap(LineSpacing), &g_Config.m_QmInputOverlayBongoHideSpec, "Hide while spectating", Localize("Hide while spectating"), &g_Config.m_QmInputOverlayBongoHideSpec);
		DeclaredCheckbox(Content, LineHeight, ui_token::settings::SubRowGap(LineSpacing), &g_Config.m_QmInputOverlayBongoAutoKeys, "Follow key bindings", Localize("Follow key bindings"), &g_Config.m_QmInputOverlayBongoAutoKeys);
		CUIRect SkinRow, Label, Field;
		if(Flow.Control("qmclient-input-overlay-bongo-skin", LineHeight, SkinRow, ui_token::settings::SubRowGap(LineSpacing)))
		{
			SplitSettingsControlRow(SkinRow, Metrics, &Label, &Field);
			RenderQmHudLabel("qmclient-input-overlay-bongo-skin", &Label, Localize("Skin"), BodySize);
			static CLineInput s_BongoSkin(g_Config.m_QmInputOverlayBongoSkin, sizeof(g_Config.m_QmInputOverlayBongoSkin));
			GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&s_BongoSkin, &SkinRow, g_Config.m_QmInputOverlayBongoSkin, &Label);
			ui_widget::InputField(SettingsUiContext("settings_input_overlay_bongo_skin", Metrics.m_UiScale), &s_BongoSkin, Field, Localize("Follow Tee"), BodySize, nullptr, true);
		}
	}
	DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmInputOverlayKeyCounts, "Show key press counts", Localize("Show key press counts"), &g_Config.m_QmInputOverlayKeyCounts);
	CUIRect ResetRow;
	if(Flow.Control("hud-input-overlay-reset-counts", LineHeight, ResetRow, ui_token::settings::RowGap(LineSpacing)))
	{
		static CButtonContainer s_ResetKeyCounts;
		if(DoSettingsButton_Menu(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_HUD, QMCLIENT_SETTINGS_TAB_HUD, &s_ResetKeyCounts, "hud-input-overlay-reset-counts", Localize("Reset key press counts"), 0, &ResetRow, Metrics) && !PrewarmOnly)
			GameClient()->m_InputOverlay.ResetKeyCounts();
	}

	float SectionReveal = 0.0f;
	if(!qm_card_catalog::QmCardRenderHook::PersonalizationReveal(this, Content, "qm:input_overlay", Metrics, &SectionReveal, PrewarmOnly || Ui()->RenderOnly()))
		return;
	const CSettingsContentRevealScope SectionRevealScope(Ui(), Flow, SectionReveal);

	CUIRect Row, LabelColumn, ControlColumn;
	auto RenderValue = [&](const char *pTextId, const char *pText, const void *pInputId, int *pValue, int MinValue, int MaxValue) {
		if(Flow.Control(pTextId, Metrics.m_LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
		{
			SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
			RenderQmHudLabel(pTextId, &LabelColumn, Localize(pText), BodySize);
			RenderQmSettingsSliderWithValueInput(pInputId, ControlColumn, pValue, MinValue, MaxValue, "%", PrewarmOnly);
		}
	};
	static int s_QmInputOverlayScaleInputId;
	static int s_QmInputOverlayMouseScaleInputId;
	static int s_QmInputOverlayOpacityInputId;
	if(const auto BongoRows = SettingsDependentRows::Reveal("input-overlay-bongo", this, Flow, g_Config.m_QmInputOverlayBongo))
	{
		static int s_BongoScaleInputId;
		RenderValue("qmclient-input-overlay-bongo-size", Localizable("Size"), &s_BongoScaleInputId, &g_Config.m_QmInputOverlayBongoScale, 1, 200);
	}
	if(const auto LayoutRows = SettingsDependentRows::Reveal("input-overlay-layout", this, Flow, !g_Config.m_QmInputOverlayBongo))
	{
		RenderValue("qmclient-input-overlay-keyboard-size", Localizable("Keyboard size"), &s_QmInputOverlayScaleInputId, &g_Config.m_QmInputOverlayScale, 1, 200);
		RenderValue("qmclient-input-overlay-mouse-size", Localizable("Mouse size"), &s_QmInputOverlayMouseScaleInputId, &g_Config.m_QmInputOverlayMouseScale, 1, 200);
	}
	RenderValue("qmclient-input-overlay-opacity", Localizable("Opacity"), &s_QmInputOverlayOpacityInputId, &g_Config.m_QmInputOverlayOpacity, 0, 100);
	// 位置统一由 HUD 编辑器拖动/缩放，设置页不再重复暴露位置滑杆。
	static int s_CountSize;
	RenderValue("qmclient-input-overlay-count-size", Localizable("Key press count font size"), &s_CountSize, &g_Config.m_QmInputOverlayCountSize, 50, 200);
	static CButtonContainer s_CountColor;
	{
		CUIRect ColorRow;
		if(Flow.Control("hud-QmInputOverlayCountColor", Metrics.m_ButtonHeight, ColorRow, ui_token::settings::RowGap(LineSpacing)))
		{
			DoLine_ColorPicker(&s_CountColor, Metrics, &ColorRow, Localize("Key press count color"), &g_Config.m_QmInputOverlayCountColor,
				color_cast<ColorRGBA>(ColorHSLA(DefaultConfig::QmInputOverlayCountColor, true)), false, nullptr, true, false);
		}
	}
	if(Flow.Control("qmclient-input-overlay-count-label", CurrentSettingsContentMetrics().m_LineHeight, Row, ui_token::settings::RowGap(CurrentSettingsContentMetrics().m_LineSpacing)))
	{
		SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
		RenderQmHudLabel("qmclient-input-overlay-count-label", &LabelColumn, Localize("Key press count label"), BodySize);
		static CLineInput s_CountLabel(g_Config.m_QmInputOverlayCountLabel, sizeof(g_Config.m_QmInputOverlayCountLabel));
		ui_widget::InputField(SettingsUiContext("settings_input_overlay_count_label", Metrics.m_UiScale), &s_CountLabel, ControlColumn, "", BodySize, nullptr, true);
	}
	if(Flow.Control("hud-input-overlay-reset-appearance", Metrics.m_LineHeight, Row, ui_token::settings::ActionGap(LineSpacing)))
	{
		static CButtonContainer s_CountAppearanceReset;
		if(DoSettingsButton_Menu(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_HUD, QMCLIENT_SETTINGS_TAB_HUD, &s_CountAppearanceReset, "hud-input-overlay-reset-appearance", Localize("Reset count appearance"), 0, &Row, Metrics) && !PrewarmOnly && !Ui()->RenderOnly())
		{
			g_Config.m_QmInputOverlayCountColor = DefaultConfig::QmInputOverlayCountColor;
			g_Config.m_QmInputOverlayCountSize = DefaultConfig::QmInputOverlayCountSize;
			str_copy(g_Config.m_QmInputOverlayCountLabel, DefaultConfig::QmInputOverlayCountLabel);
		}
	}
}

void CMenus::RenderQmHudPlayerStatsContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	const auto DeclaredCheckbox = [&](CUIRect &, float Height, float Spacing, const void *pId, const char *pTextId, const char *pText, int *pValue) {
		CUIRect Row;
		// 行距由这一行自己声明（A 型），不再行后补 Space：与 HudContent 里的同名 helper 同一套写法。
		const bool Changed = Flow.Control(pTextId, Height, Row, Spacing) && RenderQmHudCheckbox(Row, Height, 0.0f, pId, pTextId, pText, pValue);
		return Changed;
	};
	DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmPlayerStatsHud, "Show player stats HUD", Localize("Show player stats HUD"), &g_Config.m_QmPlayerStatsHud);
	DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmPlayerStatsMapProgress, "Map progress bar", Localize("Map progress bar"), &g_Config.m_QmPlayerStatsMapProgress);
	DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmPlayerStatsResetOnJoin, "Reset stats when joining a server", Localize("Reset stats when joining a server"), &g_Config.m_QmPlayerStatsResetOnJoin);
	if(const auto PlayerStatsMapProgressRevealScope = SettingsDependentRows::Reveal("player-stats-map-progress", this, Flow, g_Config.m_QmPlayerStatsMapProgress))
	{
		CUIRect LocationRow, LocationLabel, LocationControl;
		if(Flow.Control("qmclient-map-progress-location", LineHeight, LocationRow))
		{
			SplitSettingsControlRow(LocationRow, CurrentSettingsContentMetrics(), &LocationLabel, &LocationControl);
			RenderQmHudLabel("qmclient-map-progress-location", &LocationLabel, Localize("Progress bar location"), BodySize);
			static CUi::SDropDownState s_MapProgressLocation;
			static CScrollRegion s_MapProgressLocationScroll;
			const char *apLocations[] = {Localize("Standalone"), Localize("Player stats"), Localize("Dynamic Island")};
			s_MapProgressLocation.m_SelectionPopupContext.m_pScrollRegion = &s_MapProgressLocationScroll;
			const int Selection = DoSettingsDropDown(&LocationControl, std::clamp(g_Config.m_QmPlayerStatsMapProgressStyle, 0, 2),
				apLocations, std::size(apLocations), s_MapProgressLocation, {}, &g_Config.m_QmPlayerStatsMapProgressStyle, nullptr, &LocationRow);
			if(!PrewarmOnly && !Ui()->RenderOnly())
				g_Config.m_QmPlayerStatsMapProgressStyle = Selection;
		}
		Flow.Space(ui_token::settings::RowGap(LineSpacing));

		{
			static CButtonContainer s_MapProgressColorId;
			{
				CUIRect ColorRow;
				if(Flow.Control("hud-QmPlayerStatsMapProgressColor", CurrentSettingsContentMetrics().m_ButtonHeight, ColorRow))
				{
					DoLine_ColorPicker(&s_MapProgressColorId, CurrentSettingsContentMetrics(), &ColorRow, Localize("Progress bar color"), &g_Config.m_QmPlayerStatsMapProgressColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_QmPlayerStatsMapProgressColor, true)), false, nullptr, true);
				}
				Flow.Space(ui_token::settings::RowGap(CurrentSettingsContentMetrics().m_LineSpacing));
			}
		}
		if(const auto StandaloneProgressRows = SettingsDependentRows::Reveal("standalone-progress", this, Flow, g_Config.m_QmPlayerStatsMapProgressStyle == 0))
		{
			CUIRect Row, LabelColumn, ControlColumn;
			auto RenderValue = [&](const char *pTextId, const char *pText, const void *pInputId, int *pValue, int MinValue, int MaxValue, const char *pSuffix = "") {
				if(Flow.Control(pTextId, CurrentSettingsContentMetrics().m_LineHeight, Row))
				{
					SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
					RenderQmHudLabel(pTextId, &LabelColumn, Localize(pText), BodySize);
					RenderQmSettingsSliderWithValueInput(pInputId, ControlColumn, pValue, MinValue, MaxValue, pSuffix, PrewarmOnly);
				}
				Flow.Space(ui_token::settings::RowGap(LineSpacing));
			};
			static int s_QmPlayerStatsMapProgressWidthInputId;
			static int s_QmPlayerStatsMapProgressHeightInputId;
			static int s_QmPlayerStatsMapProgressPosXInputId;
			static int s_QmPlayerStatsMapProgressPosYInputId;
			RenderValue("qmclient-player-data-progress-bar-width", Localizable("Progress bar width"), &s_QmPlayerStatsMapProgressWidthInputId, &g_Config.m_QmPlayerStatsMapProgressWidth, 10, 80);
			RenderValue("qmclient-player-data-progress-bar-height", Localizable("Progress bar height"), &s_QmPlayerStatsMapProgressHeightInputId, &g_Config.m_QmPlayerStatsMapProgressHeight, 6, 30);
			RenderValue("qmclient-player-data-horizontal-position", Localizable("Horizontal position"), &s_QmPlayerStatsMapProgressPosXInputId, &g_Config.m_QmPlayerStatsMapProgressPosX, 0, 100, "%");
			RenderValue("qmclient-player-data-vertical-position", Localizable("Vertical position"), &s_QmPlayerStatsMapProgressPosYInputId, &g_Config.m_QmPlayerStatsMapProgressPosY, 0, 100, "%");
		}
		DeclaredCheckbox(Content, LineHeight, LineSpacing, &g_Config.m_QmPlayerStatsMapProgressDbgRoute, "Show dotted map route debug", Localize("Show dotted map route debug"), &g_Config.m_QmPlayerStatsMapProgressDbgRoute);
	}
}
