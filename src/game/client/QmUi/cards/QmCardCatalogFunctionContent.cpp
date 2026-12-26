#include "QmCardCatalogInternal.h"
#include "QmFriendGreetingEditor.h"

#include <base/lock.h>
#include <base/log.h>
#include <base/math.h>
#include <base/perf_timer.h>
#include <base/str.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/engine.h>
#include <engine/graphics.h>
#include <engine/keys.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/shared/jobs.h>
#include <engine/shared/localization.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <game/client/QmUi/SettingsBindCache.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/SettingsRowReveal.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/binds.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/bind_index.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/components/qmclient/qm_music_hook_registry.h>
#include <game/client/components/qmclient/qmclient_utils.h>
#include <game/client/components/qmclient/translate/translate_backend.h>
#include <game/client/components/qmclient/translate/translate_ui_common.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/ui_listbox.h>
#include <game/localization.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace FontIcons;

void qm_card_catalog::QmCardRenderHook::RenderModeProfiles(CMenus *pMenus, CUIRect &Content, const SSettingsContentMetrics &Metrics, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	CUIRect Row;
	const float Gap = ui_token::settings::RowGap(Metrics.m_LineSpacing);
	const auto Toggle = [&](const char *pId, const char *pLabel, int &Value) {
		if(Flow.Control(pId, Metrics.m_LineHeight, Row, Gap))
			RenderQmFunctionCheckbox(pMenus, &Value, pId, pLabel, &Value, &Row, PrewarmOnly);
	};
	Toggle("mode-profiles", Localize("Enable game mode profiles"), g_Config.m_QmModeProfiles);
	if(const auto ProfileRows = SettingsDependentRows::Reveal("mode-profile-options", pMenus, Flow, g_Config.m_QmModeProfiles))
	{
		const char *apLabels[] = {Localize("Global"), Localize("Off"), Localize("On")};
		const auto Choice = [&](const char *pId, const char *pLabel, int &Value, CButtonContainer *pButtons) {
			if(!Flow.Control(pId, Metrics.m_LineHeight, Row, Gap))
				return;
			CUIRect Label, Control;
			SplitSettingsControlRow(Row, Metrics, &Label, &Control);
			pMenus->DoSettingsMenuLabel(CMenus::SETTINGS_QMCLIENT, CMenus::QMCLIENT_SETTINGS_TAB_GAMEPLAY, CMenus::QMCLIENT_SETTINGS_TAB_GAMEPLAY, pId, &Label, pLabel, Metrics.m_BodySize, TEXTALIGN_ML, {}, (int)Label.w);
			const int Selected = pMenus->DoSegmentedChoice(pButtons, apLabels, std::size(apLabels), Value, Control, ui_token::radius::BASE, nullptr, Metrics.m_BodySize, &Value);
			if(Flow.Input() && !PrewarmOnly && !pMenus->Ui()->RenderOnly() && Selected >= 0)
				Value = Selected;
		};

		DoSettingsSectionHeading(pMenus->Ui(), Flow, "mode-fng", "FNG", Metrics);
		Toggle("mode-fng-frozen", Localize("Show frozen players per team"), g_Config.m_QmFngFrozenCounts);
		Toggle("mode-fng-freeze-sound", Localize("Freeze sound"), g_Config.m_QmFngFreezeSound);
		Toggle("mode-fng-spree-sound", Localize("Spike streak sounds"), g_Config.m_QmFngSpreeSound);
		Toggle("mode-fng-win-sound", Localize("Victory sound"), g_Config.m_QmFngWinSound);

		DoSettingsSectionHeading(pMenus->Ui(), Flow, "mode-gores", "Gores", Metrics);
		static CButtonContainer s_aBoard[3], s_aRelative[3], s_aGoresProgress[3];
		Choice("mode-gores-board", Localize("Gores drown board"), g_Config.m_QmModeGoresBoard, s_aBoard);
		Toggle("mode-gores-highlight", Localize("Highlight frozen teammates on the board"), g_Config.m_QmGoresHighlightFrozen);
		Choice("mode-gores-relative", Localize("Show ahead/behind Tees"), g_Config.m_QmModeGoresRelative, s_aRelative);
		Choice("mode-gores-progress", Localize("Map progress bar"), g_Config.m_QmModeGoresProgress, s_aGoresProgress);

		DoSettingsSectionHeading(pMenus->Ui(), Flow, "mode-ddrace", "DDRace / AXRace", Metrics);
		static CButtonContainer s_aDdraceProgress[3], s_aGuide[3];
		Choice("mode-ddrace-progress", Localize("Map progress bar"), g_Config.m_QmModeDdraceProgress, s_aDdraceProgress);
		Choice("mode-ddrace-guide", Localize("CP guide"), g_Config.m_QmModeDdraceGuide, s_aGuide);
		Toggle("mode-ddrace-time", Localize("Show elapsed time with checkpoint differences"), g_Config.m_QmDdraceCheckpointTime);
	}
}

void CMenus::RenderQmFunctionGoresActorContent(CUIRect &Content, float LineHeight, float LineSpacing, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	CUIRect Row;
	// 旧配置中总开关和表情开关可能只有一个开启，不能替只发文字的玩家打开表情。
	const bool Enabled = g_Config.m_QmFreezeChatEnabled && g_Config.m_QmFreezeChatEmoticon;
	if(Flow.Control("gores-actor-emoticon", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)) &&
		DoSettingsButton_CheckBox(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY,
			&g_Config.m_QmFreezeChatEnabled, "qmclient-gores-actor-emoticon", Localize("Send emoticon in water"),
			Enabled, &Row, {}, !PrewarmOnly && !Ui()->RenderOnly()))
	{
		g_Config.m_QmFreezeChatEnabled = !Enabled;
		g_Config.m_QmFreezeChatEmoticon = 1;
	}
	if(const auto EmoticonRows = SettingsDependentRows::Reveal("gores-actor-emoticon", this, Flow, g_Config.m_QmFreezeChatEnabled && g_Config.m_QmFreezeChatEmoticon))
	{
		if(Flow.Control("gores-actor-emoticon-id", LineHeight, Row, ui_token::settings::SubRowGap(LineSpacing)))
			DoSettingsScrollbarOption(SETTINGS_QMCLIENT, m_QmClientSettingsTab, m_QmClientSettingsTab, "qmclient-gores-actor-emoticon-id", &g_Config.m_QmFreezeChatEmoticonId, &g_Config.m_QmFreezeChatEmoticonId, &Row, Localize("Emoticon ID"), 0, 15);
	}
	if(Flow.Control("qm-gores-rescue-enabled", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
		RenderQmFunctionCheckbox(&g_Config.m_QmGoresRescueEnabled, "qm-gores-rescue-enabled", Localize("Whisper the nearest unfrozen teammate in Gores"), &g_Config.m_QmGoresRescueEnabled, &Row, PrewarmOnly,
			Localize("After 3 seconds frozen, ask once for help. Both accounts share a 30-second cooldown. No public message is sent."));
	if(const auto RescueRows = SettingsDependentRows::Reveal("qm-gores-rescue-enabled", this, Flow, g_Config.m_QmGoresRescueEnabled))
	{
		const auto &Metrics = CurrentSettingsContentMetrics();
		if(Flow.Control("qm-gores-rescue-message", Metrics.m_InputHeight, Row, ui_token::settings::SubRowGap(LineSpacing)))
		{
			static CLineInput s_RescueMessage(g_Config.m_QmGoresRescueMessage, sizeof(g_Config.m_QmGoresRescueMessage));
			s_RescueMessage.SetEmptyText(Localize("Gores rescue whisper text"));
			IUiContext TextInputCtx = SettingsUiContext("settings_qmclient_gores_rescue", Metrics.m_UiScale);
			ui_widget::InputField(TextInputCtx, &s_RescueMessage, Row, nullptr, Metrics.m_BodySize, nullptr, true);
		}
	}
}

void CMenus::RenderQmFunctionGoresContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	static CButtonContainer s_ReaderButtonGoresToggle, s_ClearButtonGoresToggle;
	CUIRect Row, BindLabel, BindKey;
	// 行距由每行自己声明（声明阶段记到上一行末尾），行后不再补 Space，卡底不会多留一档。
	auto RenderCheckbox = [this, &Flow, &Row, LineHeight, LineSpacing, PrewarmOnly](const void *pId, const char *pTextId, const char *pText, int *pValue) {
		if(Flow.Control(pTextId, LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
			RenderQmFunctionCheckbox(pId, pTextId, Localize(pText), pValue, &Row, PrewarmOnly);
	};
	RenderCheckbox(&g_Config.m_QmGores, "qmclient-gores-enable", "Enable Gores mode", &g_Config.m_QmGores);
	// Gores 选项从属于总开关，仅启用 Gores 模式时才展示，之后才轮到自动启用开关。
	if(const auto GoresOptionsRows = SettingsDependentRows::Reveal("gores-options", this, Flow, g_Config.m_QmGores))
	{
		if(Flow.Control("qmclient-gores-auto-weapon-switch", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
			RenderQmFunctionCheckbox(&g_Config.m_QmGoresAutoWeaponSwitch, "qmclient-gores-auto-weapon-switch", Localize("Auto weapon switch"), &g_Config.m_QmGoresAutoWeaponSwitch, &Row, PrewarmOnly);
		if(Flow.Control("qmclient-gores-fast-input", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
			RenderQmFunctionCheckbox(&g_Config.m_QmGoresFastInput, "qmclient-gores-fast-input", Localize("Auto-toggle fast input"), &g_Config.m_QmGoresFastInput, &Row, PrewarmOnly);
		if(Flow.Control("qmclient-gores-fast-input-others", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
			RenderQmFunctionCheckbox(&g_Config.m_QmGoresFastInputOthers, "qmclient-gores-fast-input-others", Localize("Auto-toggle fast input others"), &g_Config.m_QmGoresFastInputOthers, &Row, PrewarmOnly);
		if(Flow.Control("qmclient-gores-disable-if-weapons", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
			RenderQmFunctionCheckbox(&g_Config.m_QmGoresDisableIfWeapons, "qmclient-gores-disable-if-weapons", Localize("Disable after picking up other weapons"), &g_Config.m_QmGoresDisableIfWeapons, &Row, PrewarmOnly);
		if(Flow.Control("qmclient-gores-disable-dummy-hammer", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
			RenderQmFunctionCheckbox(&g_Config.m_QmGoresDisableDummyHammer, "qmclient-gores-disable-dummy-hammer", Localize("Temporarily disable dummy hammering"), &g_Config.m_QmGoresDisableDummyHammer, &Row, PrewarmOnly);
		if(Flow.Control("qmclient-gores-hide-guides", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
			RenderQmFunctionCheckbox(&g_Config.m_QmGoresHideGuides, "qmclient-gores-hide-guides", Localize("Hide guide lines"), &g_Config.m_QmGoresHideGuides, &Row, PrewarmOnly);
		if(Flow.Control("qmclient-gores-suppress-switch-anim", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
			RenderQmFunctionCheckbox(&g_Config.m_QmGoresSuppressSwitchAnim, "qmclient-gores-suppress-switch-anim", Localize("Skip switch animation when hammering"), &g_Config.m_QmGoresSuppressSwitchAnim, &Row, PrewarmOnly);
	}
	RenderCheckbox(&g_Config.m_QmGoresAutoEnable, "qmclient-gores-auto-enable", "Auto enable in Gores mode", &g_Config.m_QmGoresAutoEnable);

	if(!Flow.Control("qmclient-gores-mode-key", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
		return;
	SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &BindLabel, &BindKey);
	DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, "qmclient-gores-mode-key", &BindLabel, Localize("Gores mode key"), BodySize, TEXTALIGN_ML, {}, (int)BindLabel.w);
	// 直接读绑定表，键位行与主世界控制页看到的是同一份数据。
	const CBindSlot GoresBind = QmLookupCommandBind(GameClient()->m_Binds, "toggle qm_gores 0 1");
	const auto Result = GameClient()->m_KeyBinder.DoKeyReader(&s_ReaderButtonGoresToggle, &s_ClearButtonGoresToggle, &BindKey, GoresBind, false);
	if(!Flow.Input() || PrewarmOnly || Ui()->RenderOnly() || Result.m_Bind == GoresBind)
		return;
	GameClient()->m_Binds.Rebind(GoresBind, Result.m_Bind, "toggle qm_gores 0 1");
	(void)PrewarmOnly;
}

void CMenus::RenderQmFunctionAxiomGoresContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	static ui_widget::SPasswordFieldState s_AxiomMainPasswordState, s_AxiomDummyPasswordState;
	CUIRect Row, LabelColumn, ControlColumn;
	// Axiom 服专属：移动方块/水预测、自动登录与官网入口都集中在这张卡。
	auto RenderCheckbox = [this, &Flow, &Row, LineHeight, LineSpacing, PrewarmOnly](const void *pId, const char *pTextId, const char *pText, int *pValue) {
		if(Flow.Control(pTextId, LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
			RenderQmFunctionCheckbox(pId, pTextId, Localize(pText), pValue, &Row, PrewarmOnly);
	};
	RenderCheckbox(&g_Config.m_QmAxiomQuadPrediction, "qmclient-axiom-gores-quad-prediction", "Moving block and freeze prediction (experimental)", &g_Config.m_QmAxiomQuadPrediction);
	RenderCheckbox(&g_Config.m_QmMovingTilesEntities, "qmclient-axiom-gores-moving-tiles-entities", "Show moving tiles in entities", &g_Config.m_QmMovingTilesEntities);
	RenderCheckbox(&g_Config.m_QmAxiomAutoLogin, "qmclient-axiom-gores-auto-login", "Auto login Axiom server", &g_Config.m_QmAxiomAutoLogin);
	const char *pAxiomHelp = Localize("Your account is your in-game name — register it on the Axiom website. Fill in the registered main and dummy passwords. This option does not register accounts.");
	if(!Flow.Declaring())
		GameClient()->m_Tooltips.DoToolTipForRect(&g_Config.m_QmAxiomAutoLogin, &Row, pAxiomHelp);

	// Axiom 账号密码只在勾上自动登录后出现：收起时整块不声明，展开时按进度长高，
	// 密码行自己带行前间距（A 型），所以这里不需要块外再补一档。
	if(const auto AxiomAutoLoginRevealScope = SettingsDependentRows::Reveal("axiom-gores-auto-login", this, Flow, g_Config.m_QmAxiomAutoLogin))
	{
		IUiContext TextInputCtx = SettingsUiContext("settings_qmclient_axiom_gores_text_inputs", BodySize / ui_token::font::BODY);
		auto RenderPassword = [&](const char *pTextId, const char *pText, CLineInput &Input, ui_widget::SPasswordFieldState &State) {
			if(!Flow.Control(pTextId, LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
				return;
			SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
			DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, pTextId, &LabelColumn, Localize(pText), BodySize, TEXTALIGN_ML, {}, (int)LabelColumn.w);
			GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&Input, &Row, Input.GetString(), &LabelColumn);
			ui_widget::SPasswordFieldOptions Options;
			Options.m_FontSize = BodySize;
			Options.m_TrailingWidth = ControlColumn.h;
			ui_widget::PasswordField(TextInputCtx, &Input, ControlColumn, &State, Options);
		};
		static CLineInput s_AxiomLoginPassword(g_Config.m_QmAxiomLoginPassword, sizeof(g_Config.m_QmAxiomLoginPassword));
		static CLineInput s_AxiomDummyLoginPassword(g_Config.m_QmAxiomDummyLoginPassword, sizeof(g_Config.m_QmAxiomDummyLoginPassword));
		RenderPassword("qmclient-axiom-gores-main-password", "Axiom main account password", s_AxiomLoginPassword, s_AxiomMainPasswordState);
		RenderPassword("qmclient-axiom-gores-dummy-password", "Axiom dummy password", s_AxiomDummyLoginPassword, s_AxiomDummyPasswordState);
	}

	// Axiom 官网入口：注册账号、找回密码都从这里进；按钮贴控制列右边缘。
	if(Flow.Control("qmclient-axiom-gores-website", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
	{
		SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
		DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, "qmclient-axiom-gores-website", &LabelColumn, Localize("Axiom website"), BodySize, TEXTALIGN_ML, {}, (int)LabelColumn.w);
		static CButtonContainer s_AxiomWebsiteButton;
		const float ButtonSize = std::min(ControlColumn.w, ControlColumn.h);
		CUIRect ButtonRect = {ControlColumn.x + ControlColumn.w - ButtonSize, ControlColumn.y, ButtonSize, ControlColumn.h};
		if(Ui()->DoButton_QmIcon(&s_AxiomWebsiteButton, EQmIcon::ARROW_UP_RIGHT_FROM_SQUARE, FONT_ICON_ARROW_UP_RIGHT_FROM_SQUARE, 0, &ButtonRect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL) && Flow.Input() && !PrewarmOnly && !Ui()->RenderOnly())
			Client()->ViewLink("https://axiom.teeworlds.cn/");
	}
}

void CMenus::RenderQmFunctionSoloSplitContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	static CButtonContainer s_ReaderButtonSoloSplit, s_ClearButtonSoloSplit;
	static CButtonContainer s_ReaderButtonSoloSplitEnter, s_ClearButtonSoloSplitEnter;
	static CButtonContainer s_ReaderButtonSoloSplitLeave, s_ClearButtonSoloSplitLeave;
	static const void *s_RestoreTeamInputId = &s_RestoreTeamInputId;
	CUIRect Row, BindLabel, BindKey, LabelColumn, ControlColumn;
	auto RenderCheckbox = [&](const void *pId, const char *pTextId, const char *pText, int *pValue) {
		if(Flow.Control(pTextId, LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
			RenderQmFunctionCheckbox(pId, pTextId, Localize(pText), pValue, &Row, PrewarmOnly);
	};
	RenderCheckbox(&g_Config.m_QmSoloSplitLinkDummy, "qmclient-solo-split-link-dummy", "Auto-connect dummy", &g_Config.m_QmSoloSplitLinkDummy);
	RenderCheckbox(&g_Config.m_QmSoloSplitAutoTeamLock, "qmclient-solo-split-auto-team-lock", "Lock team", &g_Config.m_QmSoloSplitAutoTeamLock);
	if(Flow.Control("qmclient-solo-split-restore-team", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
	{
		SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
		DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, "qmclient-solo-split-restore-team", &LabelColumn, Localize("Team when leaving solo split"), BodySize, TEXTALIGN_ML, {}, (int)LabelColumn.w);
		GameClient()->m_Tooltips.DoSettingsToolTipForConfig(s_RestoreTeamInputId, &Row, &g_Config.m_QmSoloSplitRestoreTeam, &LabelColumn);
		RenderQmSettingsSliderWithValueInput(s_RestoreTeamInputId, ControlColumn, &g_Config.m_QmSoloSplitRestoreTeam, 0, 63, "", PrewarmOnly);
	}

	if(Flow.Control("qmclient-solo-split-key-mode", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
	{
		SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn, ESettingsControlWidth::LONG_CHOICE);
		DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, "qmclient-solo-split-key-mode", &LabelColumn, Localize("Solo split key"), BodySize, TEXTALIGN_ML, {}, (int)LabelColumn.w);
		static CButtonContainer s_aKeyModeButtons[2];
		const char *apModes[] = {Localize("One-key toggle"), Localize("Separate enter and leave keys")};
		const int Selected = DoSegmentedChoice(s_aKeyModeButtons, apModes, 2, g_Config.m_QmSoloSplitKeyMode, ControlColumn, ui_token::radius::BASE, nullptr, BodySize, &g_Config.m_QmSoloSplitKeyMode);
		if(Selected >= 0 && Flow.Input() && !PrewarmOnly && !Ui()->RenderOnly())
			g_Config.m_QmSoloSplitKeyMode = Selected;
	}
	auto RenderBind = [&](const char *pCommand, const char *pTextId, const char *pText, CButtonContainer &Reader, CButtonContainer &Clear) {
		if(!Flow.Control(pTextId, LineHeight, Row, ui_token::settings::SubRowGap(LineSpacing)))
			return;
		SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &BindLabel, &BindKey);
		DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, pTextId, &BindLabel, pText, BodySize, TEXTALIGN_ML, {}, (int)BindLabel.w);
		const CBindSlot Bind = QmLookupCommandBind(GameClient()->m_Binds, pCommand);
		const auto Result = GameClient()->m_KeyBinder.DoKeyReader(&Reader, &Clear, &BindKey, Bind, false);
		if(Flow.Input() && !PrewarmOnly && !Ui()->RenderOnly() && Result.m_Bind != Bind)
			GameClient()->m_Binds.Rebind(Bind, Result.m_Bind, pCommand);
	};
	const bool SeparateKeys = g_Config.m_QmSoloSplitKeyMode != 0;
	if(const auto ToggleRows = SettingsDependentRows::Reveal("solo-split-toggle-key", this, Flow, !SeparateKeys))
		RenderBind("qm_solo_split", "qmclient-solo-split-key", Localize("Solo split toggle key"), s_ReaderButtonSoloSplit, s_ClearButtonSoloSplit);
	if(const auto SeparateRows = SettingsDependentRows::Reveal("solo-split-separate-keys", this, Flow, SeparateKeys))
	{
		RenderBind("qm_solo_split_enter", "qmclient-solo-split-enter-key", Localize("Solo split enter key"), s_ReaderButtonSoloSplitEnter, s_ClearButtonSoloSplitEnter);
		RenderBind("qm_solo_split_leave", "qmclient-solo-split-leave-key", Localize("Solo split leave key"), s_ReaderButtonSoloSplitLeave, s_ClearButtonSoloSplitLeave);
	}
}

void CMenus::RenderQmFunctionJumpHintContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	CUIRect Row, LabelColumn, ControlColumn;
	if(Flow.Control("RenderQmFunctionJumpHintContent-1", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
	{
		RenderQmFunctionCheckbox(&g_Config.m_QmJumpHint, "Position jump hint", Localize("Position jump hint"), &g_Config.m_QmJumpHint, &Row, PrewarmOnly);
	}

	static CButtonContainer s_QmJumpHintColorId;
	// 色块行只按按钮高度占位、行距自己声明：ConsumedHeight 自带的那档行尾间距会和下一行叠成双倍。
	if(Flow.Control("color", CurrentSettingsContentMetrics().m_ButtonHeight, Row, ui_token::settings::RowGap(LineSpacing)))
		DoLine_ColorPicker(&s_QmJumpHintColorId, CurrentSettingsContentMetrics(), &Row, Localize("Text color"), &g_Config.m_QmJumpHintColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_QmJumpHintColor)), false);

	auto RenderValue = [&](const char *pTextId, const char *pText, const void *pInputId, int *pValue, int MinValue, int MaxValue, const char *pSuffix = "") {
		if(Flow.Control(pTextId, LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
		{
			SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
			DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, pTextId, &LabelColumn, Localize(pText), BodySize, TEXTALIGN_ML, {}, (int)LabelColumn.w);
			GameClient()->m_Tooltips.DoSettingsToolTipForConfig(pInputId, &Row, pValue, &LabelColumn);
			RenderQmSettingsSliderWithValueInput(pInputId, ControlColumn, pValue, MinValue, MaxValue, pSuffix, PrewarmOnly);
		}
	};
	static int s_QmJumpHintXInputId;
	static int s_QmJumpHintYInputId;
	static int s_QmJumpHintSizeInputId;
	RenderValue("qmclient-jump-hint-horizontal-position", "Horizontal position", &s_QmJumpHintXInputId, &g_Config.m_QmJumpHintX, 0, 100, "%");
	RenderValue("qmclient-jump-hint-vertical-position", "Vertical position", &s_QmJumpHintYInputId, &g_Config.m_QmJumpHintY, 0, 100, "%");
	RenderValue("qmclient-jump-hint-font-size", "Font size", &s_QmJumpHintSizeInputId, &g_Config.m_QmJumpHintSize, 1, 50);
}

void CMenus::RenderQmFunctionWeaponTrajectoryContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	CUIRect Row, LabelColumn, ControlColumn;
	if(Flow.Control("RenderQmFunctionWeaponTrajectoryContent-1", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
	{
		SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
		CUIElement &DisplayModeLabel = SettingsTextElement(SETTINGS_QMCLIENT, m_QmClientSettingsTab, "qmclient-display-mode");
		DoSettingsLabelStreamed(DisplayModeLabel, &LabelColumn, Localize("Display mode"), BodySize, TEXTALIGN_ML);
		static CButtonContainer s_aWeaponTrajectoryModeButtons[3];
		const char *apModes[] = {Localize("Off"), Localize("Show on key"), Localize("Always show")};
		const int WeaponTrajectoryModeNew = DoSegmentedChoice(s_aWeaponTrajectoryModeButtons, apModes, std::size(apModes), std::clamp(g_Config.m_QmWeaponTrajectory, 0, 2), ControlColumn, ui_token::radius::BASE, nullptr, BodySize, &g_Config.m_QmWeaponTrajectory);
		if(Flow.Input() && !PrewarmOnly && !Ui()->RenderOnly() && WeaponTrajectoryModeNew >= 0 && g_Config.m_QmWeaponTrajectory != WeaponTrajectoryModeNew)
			g_Config.m_QmWeaponTrajectory = WeaponTrajectoryModeNew;
	}
	const auto TrajectoryOptionsRows = SettingsDependentRows::Reveal("trajectory-options", this, Flow, g_Config.m_QmWeaponTrajectory != 0);
	if(!TrajectoryOptionsRows)
		return;

	if(Flow.Control("RenderQmFunctionWeaponTrajectoryContent-2", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
	{
		RenderQmFunctionCheckbox(&g_Config.m_QmWeaponTrajectoryGun, "qmclient-weapon-trajectory-gun", Localize("Pistol guide line"), &g_Config.m_QmWeaponTrajectoryGun, &Row, PrewarmOnly);
	}
	if(Flow.Control("RenderQmFunctionWeaponTrajectoryContent-3", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
	{
		RenderQmFunctionCheckbox(&g_Config.m_QmWeaponTrajectoryNinja, "qmclient-weapon-trajectory-ninja", Localize("Predict ninja path"), &g_Config.m_QmWeaponTrajectoryNinja, &Row, PrewarmOnly);
	}

	float SectionReveal = 0.0f;
	if(!qm_card_catalog::QmCardRenderHook::PersonalizationReveal(this, Content, "qm:weapon_trajectory", CurrentSettingsContentMetrics(), &SectionReveal, PrewarmOnly))
		return;
	const CSettingsContentRevealScope SectionRevealScope(Ui(), Flow, SectionReveal);

	static CButtonContainer s_WeaponTrajectoryColorId;
	// 同上：行距由色块行自己声明，高度只占按钮本身。
	if(Flow.Control("color", CurrentSettingsContentMetrics().m_ButtonHeight, Row, ui_token::settings::RowGap(LineSpacing)))
		DoLine_ColorPicker(&s_WeaponTrajectoryColorId, CurrentSettingsContentMetrics(), &Row, Localize("Guide line color"), &g_Config.m_QmWeaponTrajectoryColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_QmWeaponTrajectoryColor)), false);
	auto RenderValue = [&](const char *pTextId, const char *pText, const void *pInputId, int *pValue, int MinValue, int MaxValue, const char *pSuffix = "") {
		if(Flow.Control(pTextId, LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
		{
			SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
			DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, pTextId, &LabelColumn, Localize(pText), BodySize, TEXTALIGN_ML, {}, (int)LabelColumn.w);
			GameClient()->m_Tooltips.DoSettingsToolTipForConfig(pInputId, &Row, pValue, &LabelColumn);
			RenderQmSettingsSliderWithValueInput(pInputId, ControlColumn, pValue, MinValue, MaxValue, pSuffix, PrewarmOnly);
		}
	};
	static int s_QmWeaponTrajectoryWidthInputId;
	static int s_QmWeaponTrajectoryAlphaInputId;
	RenderValue("qmclient-weapon-trajectory-line-width", "Line width", &s_QmWeaponTrajectoryWidthInputId, &g_Config.m_QmWeaponTrajectoryWidth, 1, 10);
	RenderValue("qmclient-weapon-trajectory-opacity", "Opacity", &s_QmWeaponTrajectoryAlphaInputId, &g_Config.m_QmWeaponTrajectoryAlpha, 0, 100, "%");
}

struct SQmFriendGreetingUiState
{
	CQmFriendGreetingEditor m_Editor;
	CLineInputBuffered<qm_friend_notify::CFriendGreetings::MAX_TEXT_SIZE> m_Input;
	CUi::SDropDownState m_DropDown;
};

void CMenus::RenderQmFunctionFriendNotifyContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	IUiContext TextInputCtx = SettingsUiContext("settings_qmclient_friend_enter_text_inputs", BodySize / ui_token::font::BODY);
	CUIRect Row, LabelColumn, ControlColumn;
	// 行距由行自己声明，行后不再补 Space：组和普通行共用同一条规则。
	auto RenderValue = [&](const char *pTextId, const char *pText, const void *pInputId, int *pValue, int MinValue, int MaxValue, const char *pSuffix = "") {
		if(Flow.Control(pTextId, LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
		{
			SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
			DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, pTextId, &LabelColumn, Localize(pText), BodySize, TEXTALIGN_ML, {}, (int)LabelColumn.w);
			GameClient()->m_Tooltips.DoSettingsToolTipForConfig(pInputId, &Row, pValue, &LabelColumn);
			RenderQmSettingsSliderWithValueInput(pInputId, ControlColumn, pValue, MinValue, MaxValue, pSuffix, PrewarmOnly);
		}
	};
	auto RenderText = [&](const char *pTextId, const char *pText, CLineInput *pInput, const char *pPlaceholder) {
		if(Flow.Control(pTextId, LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
		{
			SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
			DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, pTextId, &LabelColumn, Localize(pText), BodySize, TEXTALIGN_ML, {}, (int)LabelColumn.w);
			pInput->SetEmptyText(Localize(pPlaceholder));
			ui_widget::InputField(TextInputCtx, pInput, ControlColumn, Localize(pPlaceholder), BodySize, nullptr, true);
		}
	};

	auto RenderToggle = [&](const char *pTextId, const char *pText, int *pValue) {
		if(Flow.Control(pTextId, LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
			RenderQmFunctionCheckbox(pValue, pTextId, Localize(pText), pValue, &Row, PrewarmOnly);
	};

	static int s_QmFriendAutoFollowDelayInputId;
	static int s_QmFriendOnlineRefreshSecondsInputId;
	// 从属行紧跟各自父开关声明，不能统一堆到卡底，否则会排在无关开关下面。
	RenderToggle("Show friends' last seen dates (DDStats)", "Show friends' last seen dates (DDStats)", &g_Config.m_QmFriendLastSeen);
	RenderToggle("Notify when friends come online", "Notify when friends come online", &g_Config.m_QmFriendOnlineNotify);
	RenderToggle("Auto refresh server list", "Auto refresh server list", &g_Config.m_QmFriendOnlineAutoRefresh);
	if(const auto RefreshIntervalRows = SettingsDependentRows::Reveal("refresh-interval", this, Flow, g_Config.m_QmFriendOnlineAutoRefresh))
		RenderValue("qmclient-friend-notifications-refresh-interval", "Refresh interval", &s_QmFriendOnlineRefreshSecondsInputId, &g_Config.m_QmFriendOnlineRefreshSeconds, 5, 300, "s");
	RenderToggle("Auto greet friends entering map", "Auto greet friends entering map", &g_Config.m_QmFriendEnterAutoGreet);
	if(const auto FriendGreetingRows = SettingsDependentRows::Reveal("friend-greeting", this, Flow, g_Config.m_QmFriendEnterAutoGreet))
	{
		static CLineInput s_FriendEnterGreetText(g_Config.m_QmFriendEnterGreetText, sizeof(g_Config.m_QmFriendEnterGreetText));
		RenderText("qmclient-friend-notifications-greeting-text", "Greeting text", &s_FriendEnterGreetText, "Only personal greetings");
		if(!m_pFriendGreetingUiState)
			m_pFriendGreetingUiState = std::make_shared<SQmFriendGreetingUiState>();
		auto &State = *m_pFriendGreetingUiState;
		auto &Editor = State.m_Editor;
		auto &Greetings = GameClient()->TClientComponent().FriendGreetings();
		const bool Interactive = Flow.Input() && !PrewarmOnly && !Ui()->RenderOnly() && !Ui()->BackgroundRender() && g_Config.m_QmFriendEnterAutoGreet;
		bool ChangedFriend = Interactive && Editor.Refresh(*GameClient()->Friends());
		const auto &vpOptions = Editor.Options();
		if(Flow.Control("friend-greeting-name", LineHeight, Row, ui_token::settings::SubRowGap(LineSpacing)))
		{
			SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
			DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_SOCIAL, QMCLIENT_SETTINGS_TAB_SOCIAL, "friend-greeting-name", &LabelColumn, Localize("Friend"), BodySize, TEXTALIGN_ML, {}, (int)LabelColumn.w);
			CUi::SDropDownProperties Props;
			Props.m_Searchable = true;
			Props.m_Enabled = !vpOptions.empty() && g_Config.m_QmFriendEnterAutoGreet;
			const char *pNone = Localize("None");
			const int Selected = vpOptions.empty() ?
						     DoSettingsDropDown(&ControlColumn, 0, &pNone, 1, State.m_DropDown, Props) :
						     DoSettingsDropDown(&ControlColumn, Editor.Selected(), vpOptions.data(), static_cast<int>(vpOptions.size()), State.m_DropDown, Props);
			if(Interactive)
				ChangedFriend |= Editor.Select(Selected);
		}
		if(Flow.Control("friend-greeting-personal", LineHeight, Row, ui_token::settings::SubRowGap(LineSpacing)))
		{
			SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
			DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_SOCIAL, QMCLIENT_SETTINGS_TAB_SOCIAL, "friend-greeting-personal", &LabelColumn, Localize("Personal greeting"), BodySize, TEXTALIGN_ML, {}, (int)LabelColumn.w);
			auto &Input = State.m_Input;
			if(ChangedFriend)
			{
				// 同样的文本也要清掉上一位好友的撤销历史和待处理输入。
				Input.Clear();
				Input.WasChanged();
			}
			if(Interactive && !Input.HasPendingChanges() && str_comp(Input.GetString(), Editor.Text(Greetings)) != 0)
				Input.Set(Editor.Text(Greetings));
			ui_widget::SInputFieldOptions Options;
			Options.m_FontSize = BodySize;
			Options.m_pPlaceholder = g_Config.m_QmFriendEnterGreetText[0] ? Localize("Default") : Localize("Off");
			Options.m_ProcessInput = !vpOptions.empty() && g_Config.m_QmFriendEnterAutoGreet && !PrewarmOnly;
			Options.m_Clearable = true;
			if(ui_widget::InputField(TextInputCtx, &Input, ControlColumn, Options).m_Changed && Interactive && !Editor.Commit(Greetings, Input.GetString()))
				Input.Set(Editor.Text(Greetings));
		}
	}
	RenderToggle("Large text announcement for friend joining", "Large text announcement for friend joining", &g_Config.m_QmFriendEnterBroadcast);
	if(const auto FriendAnnouncementRows = SettingsDependentRows::Reveal("friend-announcement", this, Flow, g_Config.m_QmFriendEnterBroadcast))
	{
		static CLineInput s_FriendEnterBroadcastText(g_Config.m_QmFriendEnterBroadcastText, sizeof(g_Config.m_QmFriendEnterBroadcastText));
		RenderText("qmclient-friend-notifications-large-text-content", "Large text content", &s_FriendEnterBroadcastText, "Please use %s as friend name");
	}
	RenderToggle("Follow this friend across servers", "Follow this friend across servers", &g_Config.m_QmFriendAutoFollow);
	if(const auto FriendFollowRows = SettingsDependentRows::Reveal("friend-auto-follow", this, Flow, g_Config.m_QmFriendAutoFollow != 0))
		RenderValue("qmclient-friend-auto-follow-delay", "Auto-follow delay", &s_QmFriendAutoFollowDelayInputId, &g_Config.m_QmFriendAutoFollowDelay, 0, 30, "s");
	// 好友码控件仍是「行后补 Space」的写法，这里补一档边界行距。
	Flow.Space(ui_token::settings::RowGap(LineSpacing));
	qm_card_catalog::QmCardRenderHook::RenderFriendCodeControls(this, Content, PrewarmOnly);
}

void CMenus::RenderQmFunctionEmoticonsContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth)
{
	CSettingsContentLayoutFlow Flow(Content);
	// 自 MiniFeatures 列表迁出（R3）：表情相关开关独立成 qm:emoticons 卡，
	// 避免同一个开关在两张卡里各出现一次。文案 id 沿用本地约定（英文源串作为 textId），
	// 不使用远程的 "qm-emoticons-*" 键，避免 12 语文案整体退回英文。
	static CButtonContainer s_ReaderButtonLaunchEmote;
	static CButtonContainer s_ClearButtonLaunchEmote;
	CUIRect Row;
	if(Flow.Control("emoticon-1", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
		RenderQmFunctionCheckbox(&g_Config.m_QmShowOtherSuperEmotes, "Show other players' large emoticons", Localize("Show other players' large emoticons"), &g_Config.m_QmShowOtherSuperEmotes, &Row, false);
	if(Flow.Control("emoticon-2", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
		RenderQmFunctionCheckbox(&g_Config.m_QmShowOtherLaunchEmotes, "Show other players' launched emoticons", Localize("Show other players' launched emoticons"), &g_Config.m_QmShowOtherLaunchEmotes, &Row, false);
	if(Flow.Control("emoticon-shadow", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
		RenderQmFunctionCheckbox(&g_Config.m_QmEmoticonShadow, "Emoticon shadow", Localize("Emoticon shadow"), &g_Config.m_QmEmoticonShadow, &Row, false, Localize("Draw shadow behind emote"));
	if(Flow.Control("qmclient-emoticon-projectile-duration", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
	{
		CUIRect Label, Control;
		SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &Label, &Control);
		DoSettingsLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_SOCIAL, "qmclient-emoticon-projectile-duration", &Label, Localize("Emoticon projectile duration"), BodySize, TEXTALIGN_ML);
		static int s_ProjectileDurationId;
		GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&s_ProjectileDurationId, &Row, &g_Config.m_QmEmoticonProjectileDuration, &Label);
		RenderQmSettingsSliderWithValueInput(&s_ProjectileDurationId, Control, &g_Config.m_QmEmoticonProjectileDuration, 1, 10, " s", Ui()->RenderOnly());
	}
	if(Flow.Control("emoticon-launch-key", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
		RenderQmHudKeyBindRow(Row, s_ReaderButtonLaunchEmote, s_ClearButtonLaunchEmote,
			Localize("Launch emote key"), "toggle_emote_launcher", LineHeight, BodySize, 0, ResolveSettingsControlRowLayout(Row, CurrentSettingsContentMetrics()).m_ControlRect.x - Row.x);
}

void CMenus::RenderQmFunctionMiniFeaturesContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	DoSettingsToggleGroup(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, Content,
		{{&g_Config.m_QmChatCommandCompletion, "Show command completion in chat", Localize("Show command completion in chat")},
			{&g_Config.m_QmChatEmojiCompletion, "Chat emoji completion", Localize("Chat emoji completion")},
			{&g_Config.m_QmChatInlineEmoji, "Inline emoji suggestions", Localize("Inline emoji suggestions")}},
		CurrentSettingsContentMetrics(), !PrewarmOnly);
	DoSettingsToggleGroup(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, Content,
		{{&g_Config.m_QmAutoAcceptTeamInvite, "Auto-accept team invites", Localize("Auto-accept team invites")}},
		CurrentSettingsContentMetrics(), !PrewarmOnly);
	DoSettingsToggleGroup(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, Content,
		{
			{&g_Config.m_QmClientShowBadge, "Show Qm badge", Localize("Show Qm badge")},
			{&g_Config.m_QmClientAnnounceCcid, "Allow other clients to identify QmClient", Localize("Allow other clients to identify QmClient")},
			{&g_Config.m_QmClientDetectBestclient, "Detect BestClient players", Localize("Detect BestClient players")},
		},
		CurrentSettingsContentMetrics(), !PrewarmOnly);
	DoSettingsToggleGroup(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, Content,
		{},
		CurrentSettingsContentMetrics(), !PrewarmOnly);
	// 计分板选项统一由 qm:better_scoreboard 卡片渲染。
	DoSettingsToggleGroup(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, Content,
		{
			{&g_Config.m_QmHideJoinServerInfo, "Hide server information on join", Localize("Hide server information on join")},
			{&g_Config.m_QmShowTuneZoneColors, "Show tune zone colors", Localize("Show tune zone colors"), nullptr, 0, Localize("Color map tune zones by their tune zone number")},
			{&g_Config.m_QmCheckpointGuide, "CP guide", Localize("CP guide"), nullptr, 0, Localize("Guide to nearby uncollected teleport checkpoints and warn near checkpoint teleporters")},
			{&g_Config.m_QmBlankAssetFallback, "Blank asset auto fallback", Localize("Blank asset auto fallback"), nullptr, 0, Localize("Automatically fall back to the default asset when a custom asset sprite is fully transparent; turn off to keep blank sprites invisible (e.g. to hide effects)")},
		},
		CurrentSettingsContentMetrics(), !PrewarmOnly);
	DoSettingsToggleGroup(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, Content,
		{
			{&g_Config.m_QmMessageMerge, "Message merging", Localize("Message merging")},
			{&g_Config.m_QmShortServerNames, "Short server names", Localize("Short server names")},
		},
		CurrentSettingsContentMetrics(), !PrewarmOnly);
	DoSettingsToggleGroup(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, Content,
		{
			{&g_Config.m_QmRepeatEnabled, "Enable repeat", Localize("Enable repeat")},
			{&g_Config.m_QmRandomEmoteOnHit, "Random emoticon", Localize("Random emoticon")},
		},
		CurrentSettingsContentMetrics(), !PrewarmOnly);
	// 两个表情开关已迁入 qm:emoticons 卡（RenderQmFunctionEmoticonsContent），此处不再重复渲染。
	DoSettingsToggleGroup(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, Content,
		{
			{&g_Config.m_QmSayNoPop, "Hide input emoticon", Localize("Hide input emoticon")},
		},
		CurrentSettingsContentMetrics(), !PrewarmOnly);
	// 关闭赞助提醒时不弹确认框，而是用同样式的灵动岛问一句，
	// 避免把「关掉一个提醒」变成需要连点两次的操作。
	const int SponsorNudgeBefore = g_Config.m_QmSponsorNudge;
	DoSettingsToggleGroup(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, Content,
		{{&g_Config.m_QmSponsorNudge, "Sponsor reminder", Localize("Sponsor reminder")}},
		CurrentSettingsContentMetrics(), !PrewarmOnly);
	if(Flow.Input() && !PrewarmOnly && !Ui()->RenderOnly())
	{
		if(SponsorNudgeBefore != 0 && g_Config.m_QmSponsorNudge == 0)
			GameClient()->ShowSponsorNudgeFarewell();
		else if(SponsorNudgeBefore == 0 && g_Config.m_QmSponsorNudge != 0)
			GameClient()->HideSponsorNudgeFarewell();
	}
}
