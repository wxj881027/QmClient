#include "QmCardCatalogInternal.h"
#include "QmMediaDirectorySettings.h"
#include "QmRecordingCardLayout.h"

#include <base/str.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/SettingsRow.h>
#include <game/client/QmUi/SettingsRowControl.h>
#include <game/client/QmUi/SettingsRowInput.h>
#include <game/client/QmUi/SettingsRowReveal.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/menu_background.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/mobile_spectator_controls.h>
#include <game/client/components/qmclient/screenshot_clipboard.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

#include <algorithm>

namespace qm_card_catalog
{
	void QmCardRenderHook::RenderScreenshotWatermarkSettings(const SQmCardBuildContext &Ctx, CUIRect Content, bool ShowEnable)
	{
		CMenus *pMenus = Ctx.m_pMenus;
		const auto &Metrics = Ctx.m_Metrics;
		CSettingsContentLayoutFlow Flow(Content);
		SLabelProperties LabelProps;
		LabelProps.m_DisallowNewline = true;
		LabelProps.m_StopAtEnd = true;
		LabelProps.m_MinimumFontSize = 6.0f;
		const float ParentGap = ui_token::settings::RowGap(Metrics.m_LineSpacing);
		if(ShowEnable)
		{
			CMenus::SSettingsFlowToggleSpec Spec;
			Spec.m_Checked = g_Config.m_QmScreenshotWatermark != 0;
			Spec.m_pFlipValue = &g_Config.m_QmScreenshotWatermark;
			Spec.m_pConfigValue = &g_Config.m_QmScreenshotWatermark;
			Spec.m_pOverrideValue = &g_Config.m_QmScreenshotWatermark;
			Spec.m_LabelProps = LabelProps;
			Spec.m_FontSize = Metrics.m_BodySize;
			pMenus->DoSettingsFlowToggleRow(Flow, CMenus::SETTINGS_GENERAL, -1, -1, &g_Config.m_QmScreenshotWatermark, "screenshot-watermark", Localize("Automatically add a watermark to screenshots"), Metrics.m_LineHeight, Spec);
		}
		// 从属行统一走公共显隐组件：关闭父项时平滑收起，下面的内容跟着让位。
		if(const auto WatermarkRows = qm_settings_row::RevealGroup("screenshot-watermark-details", pMenus, Flow, g_Config.m_QmScreenshotWatermark != 0))
		{
			const auto DoToggle = [&](int *pOption, const char *pId, const char *pText) {
				CMenus::SSettingsFlowToggleSpec Spec;
				Spec.m_Checked = *pOption != 0;
				Spec.m_pFlipValue = pOption;
				Spec.m_pConfigValue = pOption;
				Spec.m_pOverrideValue = pOption;
				Spec.m_pRowId = pId;
				Spec.m_LabelProps = LabelProps;
				Spec.m_FontSize = Metrics.m_BodySize;
				Spec.m_SpacingBefore = ui_token::settings::row::SUB.m_Spacing;
				pMenus->DoSettingsFlowToggleRow(Flow, CMenus::SETTINGS_GENERAL, -1, -1, pOption, pId, pText, Metrics.m_LineHeight, Spec);
			};
			DoToggle(&g_Config.m_QmScreenshotWatermarkTimestamp, "screenshot-watermark-timestamp", Localize("Show timestamp on screenshots"));
			DoToggle(&g_Config.m_QmScreenshotWatermarkMap, "screenshot-watermark-map", Localize("Show map name on screenshots"));
			{
				static CLineInput s_WatermarkTextInput(g_Config.m_QmScreenshotWatermarkText, sizeof(g_Config.m_QmScreenshotWatermarkText));
				qm_settings_row::SSettingsInputRowOptions InputRowOptions;
				InputRowOptions.m_Height = Metrics.m_LineHeight;
				InputRowOptions.m_SpacingBefore = ui_token::settings::row::SUB.m_Spacing;
				InputRowOptions.m_pLabel = Localize("Custom watermark text");
				InputRowOptions.m_LabelFontSize = Metrics.m_BodySize;
				InputRowOptions.m_UseMenuLabel = false;
				InputRowOptions.m_Input.m_pPlaceholder = Localize("E.g. @yourname");
				InputRowOptions.m_Input.m_FontSize = Metrics.m_BodySize;
				InputRowOptions.m_Input.m_Clearable = true;
				qm_settings_row::SettingsInputRow(pMenus, Ctx.m_UiContext, Flow, "watermark-text", &s_WatermarkTextInput, Metrics, InputRowOptions);
			}
			qm_settings_row::SSettingsControlRowOptions PositionRowOptions;
			PositionRowOptions.m_Height = Metrics.m_LineHeight;
			PositionRowOptions.m_SpacingBefore = ui_token::settings::row::SUB.m_Spacing;
			PositionRowOptions.m_pLabel = Localize("Watermark position");
			PositionRowOptions.m_LabelFontSize = Metrics.m_BodySize;
			PositionRowOptions.m_UseMenuLabel = false;
			qm_settings_row::SettingsControlRow(pMenus, Flow, "watermark-position", Metrics, PositionRowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
				static CUi::SDropDownState s_PositionState;
				const char *apPositions[] = {Localize("Bottom left"), Localize("Bottom right"), Localize("Top left"), Localize("Top right")};
				const int Position = std::clamp(g_Config.m_QmScreenshotWatermarkPosition, 0, 3);
				CUIRect FieldRect = Declared.m_ControlRect;
				const int NewPosition = pMenus->DoSettingsDropDown(&FieldRect, Position, apPositions, std::size(apPositions), s_PositionState, {}, &g_Config.m_QmScreenshotWatermarkPosition);
				if(NewPosition >= 0 && NewPosition < 4)
					g_Config.m_QmScreenshotWatermarkPosition = NewPosition;
			});
		}
		Flow.Space(ParentGap);
	}

	bool QmCardRenderHook::BuildGeneralCard(const SQmCardBuildContext &Ctx, const char *pStableId, SSettingsCardDefinition &Out)
	{
		if(Ctx.m_pMenus == nullptr || pStableId == nullptr)
			return false;
		const auto *pDefault = qm_card_registry::FindByStableId(pStableId);
		if(pDefault == nullptr)
			return false;
		CMenus *pMenus = Ctx.m_pMenus;
		const IUiContext GeneralCardCtx = Ctx.m_UiContext;
		const SSettingsContentMetrics GeneralMetrics = Ctx.m_Metrics;
		const float BodySize = GeneralMetrics.m_BodySize;
		const SSettingsListCardGeometry GeneralLanguageGeometry = ResolveSettingsGeneralLanguageListGeometry(g_Localization.LanguageSelectionRowCount(), GeneralMetrics);
		const SSettingsListCardGeometry GeneralThemeGeometry = ResolveSettingsGeneralThemeListGeometry((int)pMenus->GameClient()->m_MenuBackground.GetThemes().size(), GeneralMetrics);
		const float GeneralLanguageListHeight = GeneralLanguageGeometry.m_ContentHeight;
		const float GeneralThemeListHeight = GeneralThemeGeometry.m_ContentHeight;
		const auto DoNumericField = [pMenus, GeneralCardCtx, BodySize](const char *pTextId, const void *pId, int *pOption, const CUIRect &Rect, const char *pLabel, int Min, int Max, unsigned Flags, const char *pSuffix = "") {
			ui_widget::SNumericFieldOptions Options;
			Options.m_pLabel = pLabel;
			Options.m_pSuffix = pSuffix;
			Options.m_pScale = &CUi::ms_LinearScrollbarScale;
			Options.m_Flags = Flags;
			Options.m_FontSize = BodySize;
			Options.m_LabelAlign = TEXTALIGN_ML;
			Options.m_CommitPolicy = (Flags & CUi::SCROLLBAR_OPTION_DELAYUPDATE) != 0 ? ui_widget::EInputCommitPolicy::ON_RELEASE_OR_SUBMIT : ui_widget::EInputCommitPolicy::LIVE;
			if(pMenus->PrepareSettingsNumericFieldLabel(CMenus::SETTINGS_GENERAL, -1, -1, pTextId, Rect, pLabel, Flags, Options))
				return false;
			return ui_widget::NumericField(GeneralCardCtx, pMenus->GetSettingsNumericFieldState(pId), pId, pOption, Min, Max, Rect, Options);
		};

		Out = {};
		Out.m_Spec = {pDefault->m_pStableId, Localize(pDefault->m_pTitle), qm_card_registry::ResolveLocalizedDescription(*pDefault)};
		const auto UseDeclared = [&] {
			const auto Render = Out.m_Render;
			Out.m_RenderMeasured = [Render](CUIRect &Content) { Render(Content); };
			UseDeclaredModuleContent(Ctx, Out);
		};
		if(str_comp(pStableId, "deck:general-game") == 0)
		{
			Out.m_Render = [pMenus, GeneralMetrics](CUIRect Content) {
				CSettingsContentLayoutFlow Flow(Content);
				{
					CMenus::SSettingsFlowToggleSpec Spec;
					Spec.m_Checked = g_Config.m_ClDyncam || g_Config.m_ClMouseFollowfactor > 0;
					Spec.m_pConfigValue = &g_Config.m_ClDyncam;
					Spec.m_pOverrideValue = &g_Config.m_ClDyncam;
					Spec.m_pfnToggle = [](void *) {
						if(g_Config.m_ClDyncam || g_Config.m_ClMouseFollowfactor > 0)
						{
							g_Config.m_ClDyncam = 0;
							g_Config.m_ClMouseFollowfactor = 0;
						}
						else
							g_Config.m_ClDyncam = 1;
					};
					pMenus->DoSettingsFlowToggleRow(Flow, CMenus::SETTINGS_GENERAL, -1, -1, &g_Config.m_ClDyncam, "general-dynamic-camera", Localize("Dynamic Camera"), GeneralMetrics.m_LineHeight, Spec);
				}
				if(const auto SmoothDynamicCameraRevealScope = qm_settings_row::RevealGroup("smooth-dynamic-camera", pMenus, Flow, g_Config.m_ClDyncam || g_Config.m_ClMouseFollowfactor > 0))
				{
					CMenus::SSettingsFlowToggleSpec Spec;
					Spec.m_Checked = g_Config.m_ClDyncamSmoothness != 0;
					Spec.m_pConfigValue = &g_Config.m_ClDyncamSmoothness;
					Spec.m_pOverrideValue = &g_Config.m_ClDyncamSmoothness;
					Spec.m_pfnToggle = [](void *) {
						if(g_Config.m_ClDyncamSmoothness)
							g_Config.m_ClDyncamSmoothness = 0;
						else
						{
							g_Config.m_ClDyncamSmoothness = 50;
							g_Config.m_ClDyncamStabilizing = 50;
						}
					};
					pMenus->DoSettingsFlowToggleRow(Flow, CMenus::SETTINGS_GENERAL, -1, -1, &g_Config.m_ClDyncamSmoothness, "general-smooth-dynamic-camera", Localize("Smooth Dynamic Camera"), GeneralMetrics.m_LineHeight, Spec);
				}
				pMenus->DoSettingsFlowToggleRow(Flow, CMenus::SETTINGS_GENERAL, -1, -1, &g_Config.m_ClAutoswitchWeapons, "general-switch-weapon-pickup", Localize("Switch weapon on pickup"), &g_Config.m_ClAutoswitchWeapons, GeneralMetrics.m_LineHeight);
				pMenus->DoSettingsFlowToggleRow(Flow, CMenus::SETTINGS_GENERAL, -1, -1, &g_Config.m_ClAutoswitchWeaponsOutOfAmmo, "general-switch-weapon-out-of-ammo", Localize("Switch weapon when out of ammo"), &g_Config.m_ClAutoswitchWeaponsOutOfAmmo, GeneralMetrics.m_LineHeight);
				qm_settings_row::SSettingsControlRowOptions WeaponRowOptions;
				WeaponRowOptions.m_Height = GeneralMetrics.m_LineHeight;
				WeaponRowOptions.m_pLabel = Localize("Respawn default weapon (when owned)");
				WeaponRowOptions.m_LabelFontSize = GeneralMetrics.m_BodySize;
				WeaponRowOptions.m_UseMenuLabel = false;
				qm_settings_row::SettingsControlRow(pMenus, Flow, "general-spawn-weapon", GeneralMetrics, WeaponRowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
					static CUi::SDropDownState s_SpawnWeaponState;
					const char *apWeapons[] = {Localize("Off"), Localize("Hammer"), Localize("Pistol"), Localize("Shotgun"), Localize("Grenade"), Localize("Laser")};
					CUIRect FieldRect = Declared.m_ControlRect;
					const int Weapon = pMenus->DoSettingsDropDown(&FieldRect, g_Config.m_QmSpawnWeapon, apWeapons, std::size(apWeapons), s_SpawnWeaponState, {}, &g_Config.m_QmSpawnWeapon);
					if(Weapon >= 0 && Weapon < (int)std::size(apWeapons))
						g_Config.m_QmSpawnWeapon = Weapon;
				});
			};
			UseDeclared();
			return true;
		}
		if(str_comp(pStableId, "deck:general-language") == 0)
		{
			Out.m_Render = [pMenus, GeneralMetrics, GeneralLanguageListHeight](CUIRect Content) {
				CSettingsContentLayoutFlow Flow(Content);
				CUIRect List;
				if(Flow.Control("general-language-list", GeneralLanguageListHeight, List))
				{
					pMenus->PrepareLanguagePageCache(List.w, false, &GeneralMetrics);
					pMenus->RenderLanguageSelection(List, &GeneralMetrics);
				}
			};

			UseDeclared();
			return true;
		}
		if(str_comp(pStableId, "deck:general-client") == 0)
		{
			Out.m_Render = [pMenus, GeneralMetrics, GeneralThemeListHeight](CUIRect Content) {
				CSettingsContentLayoutFlow Flow(Content);
				pMenus->DoSettingsFlowToggleRow(Flow, CMenus::SETTINGS_GENERAL, -1, -1, &g_Config.m_ClSkipStartMenu, "general-skip-main-menu", Localize("Skip the main menu"), &g_Config.m_ClSkipStartMenu, GeneralMetrics.m_LineHeight);
				CUIRect OnboardingRow;
				if(Flow.Control("general-onboarding", GeneralMetrics.m_ButtonHeight, OnboardingRow))
				{
					static CButtonContainer s_OnboardingButton;
					if(pMenus->DoSettingsButton_Menu(CMenus::SETTINGS_GENERAL, -1, -1, &s_OnboardingButton, "general-onboarding", Localize("Replay onboarding guide"), 0, &OnboardingRow, GeneralMetrics))
						pMenus->StartQmOnboarding();
				}
				CUIRect SettingsOnboardingRow;
				if(Flow.Control("general-settings-onboarding", GeneralMetrics.m_ButtonHeight, SettingsOnboardingRow))
				{
					static CButtonContainer s_SettingsOnboardingButton;
					if(pMenus->DoSettingsButton_Menu(CMenus::SETTINGS_GENERAL, -1, -1, &s_SettingsOnboardingButton, "general-settings-onboarding", Localize("Replay settings guide"), 0, &SettingsOnboardingRow, GeneralMetrics))
						pMenus->StartQmOnboarding(qm_onboarding::TOUR_SETTINGS);
				}
				CUIRect ThemeList;
				if(Flow.Control("general-theme-list", GeneralThemeListHeight, ThemeList, ui_token::settings::SectionGap(GeneralMetrics.m_LineSpacing)))
					pMenus->RenderThemeSelection(ThemeList, &GeneralMetrics);
				pMenus->RenderQmSteamSettings(Flow, GeneralMetrics);
			};

			UseDeclared();
			return true;
		}
		if(str_comp(pStableId, "deck:general-update") == 0)
		{
			Out.m_Render = [pMenus, GeneralMetrics, GeneralCardCtx](CUIRect Content) {
				CSettingsContentLayoutFlow Flow(Content);
				auto &Update = pMenus->GameClient()->m_QmUpdateClient;
				qm_settings_row::SSettingsControlRowOptions ChannelRowOptions;
				ChannelRowOptions.m_Height = GeneralMetrics.m_LineHeight;
				ChannelRowOptions.m_SpacingBefore = ui_token::settings::SectionGap(GeneralMetrics.m_LineSpacing);
				ChannelRowOptions.m_Page = CMenus::SETTINGS_GENERAL;
				ChannelRowOptions.m_Tab = -1;
				ChannelRowOptions.m_Subtab = -1;
				ChannelRowOptions.m_pLabel = Localize("Update channel");
				ChannelRowOptions.m_LabelFontSize = GeneralMetrics.m_BodySize;
				qm_settings_row::SettingsControlRow(pMenus, Flow, "general-update-channel", GeneralMetrics, ChannelRowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
					static CButtonContainer s_aUpdateChannelButtons[2];
					const char *apChannelLabels[] = {Localize("Stable"), Localize("Preview")};
					const int CurrentChannel = Update.UsePreviewUpdateChannel() ? 1 : 0;
					const int NewChannel = pMenus->DoSegmentedChoice(s_aUpdateChannelButtons, apChannelLabels, 2, CurrentChannel, Declared.m_ControlRect, ui_token::radius::BASE, nullptr, GeneralMetrics.m_BodySize, &g_Config.m_QmUpdatePreviewChannel);
					if(NewChannel >= 0 && NewChannel != CurrentChannel && !Update.IsUpdateDownloading())
					{
						g_Config.m_QmUpdatePreviewChannel = NewChannel;
						// 换通道后立刻重查，否则面板里还是另一条通道的结果。
						Update.RequestQmClientUpdateCheck();
					}
				});
				qm_settings_row::SSettingsControlRowOptions SourceRowOptions;
				SourceRowOptions.m_Height = GeneralMetrics.m_LineHeight;
				SourceRowOptions.m_Page = CMenus::SETTINGS_GENERAL;
				SourceRowOptions.m_Tab = -1;
				SourceRowOptions.m_Subtab = -1;
				SourceRowOptions.m_pLabel = Localize("Update source");
				SourceRowOptions.m_LabelFontSize = GeneralMetrics.m_BodySize;
				qm_settings_row::SettingsControlRow(pMenus, Flow, "general-update-source", GeneralMetrics, SourceRowOptions, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
					static CButtonContainer s_aUpdateSourceButtons[3];
					const char *apSourceLabels[] = {Localize("Auto"), Localize("Official GitHub"), Localize("Mirror")};
					const int CurrentSource = std::clamp(g_Config.m_QmUpdateSourceMode, 0, 2);
					const int NewSource = pMenus->DoSegmentedChoice(s_aUpdateSourceButtons, apSourceLabels, 3, CurrentSource, Declared.m_ControlRect, ui_token::radius::BASE, nullptr, GeneralMetrics.m_BodySize, &g_Config.m_QmUpdateSourceMode);
					if(NewSource >= 0 && NewSource != CurrentSource && !Update.IsUpdateDownloading())
					{
						g_Config.m_QmUpdateSourceMode = NewSource;
						Update.UpdateSources().SetMode(NewSource);
					}
				});
				pMenus->DoSettingsFlowToggleRow(Flow, CMenus::SETTINGS_GENERAL, -1, -1, &g_Config.m_QmUpdateUseProxy, "general-update-proxy", Localize("Use proxy for updates"), &g_Config.m_QmUpdateUseProxy, GeneralMetrics.m_LineHeight);
				qm_settings_row::RevealRow(pMenus, Flow, "general-update-proxy-details", g_Config.m_QmUpdateUseProxy != 0, [&](float) {
					static CLineInput s_UpdateProxyInput(g_Config.m_QmUpdateProxy, sizeof(g_Config.m_QmUpdateProxy));
					qm_settings_row::SSettingsInputRowOptions InputRowOptions;
					InputRowOptions.m_Height = GeneralMetrics.m_LineHeight;
					InputRowOptions.m_SpacingBefore = ui_token::settings::row::SUB.m_Spacing;
					InputRowOptions.m_Page = CMenus::SETTINGS_GENERAL;
					InputRowOptions.m_Tab = -1;
					InputRowOptions.m_Subtab = -1;
					InputRowOptions.m_pTextId = "general-update-proxy-url";
					InputRowOptions.m_pLabel = Localize("Manual update proxy");
					InputRowOptions.m_LabelFontSize = GeneralMetrics.m_BodySize;
					InputRowOptions.m_Input.m_pPlaceholder = Localize("Empty uses system proxy; e.g. http://127.0.0.1:7890");
					InputRowOptions.m_Input.m_FontSize = GeneralMetrics.m_BodySize;
					InputRowOptions.m_Input.m_Clearable = true;
					qm_settings_row::SettingsInputRow(pMenus, GeneralCardCtx, Flow, "general-update-proxy-url", &s_UpdateProxyInput, GeneralMetrics, InputRowOptions);
				});
				if(pMenus->DoSettingsFlowToggleRow(Flow, CMenus::SETTINGS_GENERAL, -1, -1, &g_Config.m_QmUpdateAutoCheck, "general-update-auto-check", Localize("Check for updates automatically"), &g_Config.m_QmUpdateAutoCheck, GeneralMetrics.m_LineHeight))
				{
					if(g_Config.m_QmUpdateAutoCheck)
						Update.RequestQmClientUpdateCheck();
				}
				if(pMenus->DoSettingsFlowToggleRow(Flow, CMenus::SETTINGS_GENERAL, -1, -1, &g_Config.m_QmUpdateAutoDownload, "general-update-auto-download", Localize("Download updates automatically"), &g_Config.m_QmUpdateAutoDownload, GeneralMetrics.m_LineHeight))
				{
					if(g_Config.m_QmUpdateAutoDownload)
					{
						// 自动下载依赖检查：打开自动下载时若后台检查关闭则一并打开，
						// 避免设置看起来生效但永远等不到自动检查，并立即发起一次检查。
						const bool AutoCheckWasOff = g_Config.m_QmUpdateAutoCheck == 0;
						if(AutoCheckWasOff)
							g_Config.m_QmUpdateAutoCheck = 1;
						if(Update.CanDownloadQmClientUpdate() && !Update.UpdateReady() && !Update.IsUpdateDownloading())
							Update.RequestQmClientUpdateDownload();
						else if((AutoCheckWasOff || !Update.FetchedUpdateInfo()) && !Update.IsUpdateChecking() && !Update.IsUpdateDownloading() && !Update.UpdateReady())
							Update.RequestQmClientUpdateCheck();
					}
				}
				pMenus->DoSettingsFlowToggleRow(Flow, CMenus::SETTINGS_GENERAL, -1, -1, &g_Config.m_QmUpdateAutoRestart, "general-update-auto-restart", Localize("Restart to update automatically"), &g_Config.m_QmUpdateAutoRestart, GeneralMetrics.m_LineHeight);
				pMenus->DoSettingsFlowToggleRow(Flow, CMenus::SETTINGS_GENERAL, -1, -1, &g_Config.m_QmUpdateInstallOnExit, "general-update-install-on-exit", Localize("Install downloaded updates when quitting"), &g_Config.m_QmUpdateInstallOnExit, GeneralMetrics.m_LineHeight);
				CUIRect StatusRow, StatusLabel, UpdateButtonRect;
				if(Flow.Control("general-update-status", GeneralMetrics.m_LineHeight, StatusRow))
				{
					static CButtonContainer s_CheckUpdateButton;
					static ui_widget::SSettingsActionGroupState s_UpdateStatusWidths;
					const char *apActions[] = {Localize("Check for updates")};
					const auto Actions = ui_widget::PrepareSettingsActionGroup(*pMenus->Ui(), s_UpdateStatusWidths, StatusRow, apActions, 1, GeneralMetrics, ESettingsActionGroupWidth::CONTENT);
					UpdateButtonRect = Actions.m_aButtons[0];
					// 动作组默认从行首排（FILL 用），这里只有一个按钮，必须自己贴右，
					// 否则会和左侧状态文字叠在同一段像素上。
					UpdateButtonRect.x = StatusRow.x + std::max(0.0f, StatusRow.w - UpdateButtonRect.w);
					StatusLabel = StatusRow;
					StatusLabel.w = std::max(0.0f, StatusRow.w - UpdateButtonRect.w - GeneralMetrics.m_LineSpacing);
					SLabelProperties Props;
					Props.m_MaxWidth = StatusLabel.w;
					Props.m_EllipsisAtEnd = true;
					pMenus->DoSettingsMenuLabel(CMenus::SETTINGS_GENERAL, -1, -1, "general-update-status", &StatusLabel, Update.QmClientUpdateStatusText(), GeneralMetrics.m_BodySize, TEXTALIGN_ML, Props);
					if(pMenus->DoSettingsButton_Menu(CMenus::SETTINGS_GENERAL, -1, -1, &s_CheckUpdateButton, "general-update-open", Localize("Check for updates"), 0, &UpdateButtonRect, GeneralMetrics))
						pMenus->ShowQmUpdatePopup();
				}
			};

			UseDeclared();
			return true;
		}
		if(str_comp(pStableId, "deck:general-recording") == 0)
		{
			Out.m_Render = [pMenus, DoNumericField, GeneralMetrics, GeneralCardCtx](CUIRect Content) {
				CSettingsContentLayoutFlow Flow(Content);
				CUIRect Button;
				// 迁移任务跨帧运行；轮询放在折叠判定之前，收起区块也能收取结果。
				// 测量/后台绘制只回放布局，不能在这里消费“使用此文件夹”请求，
				// 否则确认弹窗会在 RenderOnly 帧被丢弃，表现为路径和文件都没变化。
				if(!pMenus->Ui()->RenderOnly())
					qm_media_directory::Poll(pMenus);
				const float RowGap = ui_token::settings::RowGap(GeneralMetrics.m_LineSpacing);
				const auto DrawToggle = [&](int *pEnabled, const char *pId, const char *pText, const CUIRect &Row) {
					CMenus::SSettingsFlowToggleSpec Spec;
					Spec.m_Checked = *pEnabled != 0;
					Spec.m_pFlipValue = pEnabled;
					Spec.m_pConfigValue = pEnabled;
					Spec.m_pOverrideValue = pEnabled;
					Spec.m_pRowId = pId;
					Spec.m_ProcessInput = Flow.Input();
					pMenus->DoSettingsFlowToggleRect(Row, CMenus::SETTINGS_GENERAL, -1, -1, pEnabled, pId, pText, Spec);
				};
				const auto DoToggle = [&](int *pEnabled, const char *pId, const char *pText, float LeadingGap) {
					if(Flow.Control(pId, GeneralMetrics.m_LineHeight, Button, LeadingGap))
						DrawToggle(pEnabled, pId, pText, Button);
				};
				qm_recording_card::RenderRetentionRows(Flow, GeneralMetrics, g_Config, DrawToggle, [&](int *pMax, const char *pId, const char *pText, const CUIRect &Row) { DoNumericField(pId, pMax, pMax, Row, pText, 1, 1000, CUi::SCROLLBAR_OPTION_INFINITE); }, [&](const char *pId, bool Enabled) { return qm_settings_row::RevealGroup(pId, pMenus, Flow, Enabled); }, [&] {
						if(const auto AutoDemoRows = qm_settings_row::RevealGroup("auto-demo", pMenus, Flow, g_Config.m_ClAutoDemoRecord != 0))
						{
							{
								CMenus::SSettingsFlowToggleSpec Spec;
								Spec.m_Checked = g_Config.m_ClAutoDemoOnConnect != 0;
								Spec.m_pFlipValue = &g_Config.m_ClAutoDemoOnConnect;
								Spec.m_pConfigValue = &g_Config.m_ClAutoDemoOnConnect;
								Spec.m_pOverrideValue = &g_Config.m_ClAutoDemoOnConnect;
								Spec.m_SpacingBefore = ui_token::settings::row::SUB.m_Spacing;
								pMenus->DoSettingsFlowToggleRow(Flow, CMenus::SETTINGS_GENERAL, -1, -1, &g_Config.m_ClAutoDemoOnConnect, "general-auto-demo-on-connect", Localize("Start recording only on connect"), GeneralMetrics.m_LineHeight, Spec);
							}
						}
						DoToggle(&g_Config.m_ClAutoRaceRecord, "general-auto-race-record", Localize("Save the best demo of each race"), RowGap); });
				if(qm_screenshot_clipboard::Supported())
				{
					DoToggle(&g_Config.m_QmScreenshotClipboard, "general-screenshot-clipboard", Localize("Automatically copy manual screenshots to clipboard"), RowGap);
				}
				DoToggle(&g_Config.m_QmScreenshotWatermark, "screenshot-watermark", Localize("Automatically add a watermark to screenshots"), RowGap);
				// 姿势截图的像素预算只影响「渲染 .poses」那一次抓帧，属于出图参数，
				// 已放到合影渲染弹窗（输出格式 / 分辨率倍数 / 锐化 同一组），这里不再常驻一行。
				if(qm_mobile_spectator::PlatformSupported())
				{
					CUIRect MediaRow;
					if(Flow.Control("general-mobile-media", GeneralMetrics.m_ButtonHeight, MediaRow))
					{
						CUIRect Demos, Videos;
						MediaRow.VSplitMid(&Demos, &Videos, GeneralMetrics.m_LineSpacing);
						static CButtonContainer s_Demos, s_Videos;
						if(pMenus->DoSettingsButton_Menu(CMenus::SETTINGS_GENERAL, -1, -1, &s_Demos, "general-mobile-demos", Localize("Demos directory"), 0, &Demos, GeneralMetrics))
							pMenus->GameClient()->m_QmMobileSpectator.ShowMediaFiles(false);
						if(pMenus->DoSettingsButton_Menu(CMenus::SETTINGS_GENERAL, -1, -1, &s_Videos, "general-mobile-videos", Localize("Videos directory"), 0, &Videos, GeneralMetrics))
							pMenus->GameClient()->m_QmMobileSpectator.ShowMediaFiles(true);
					}
					Flow.Space(GeneralMetrics.m_SectionGap);
				}
				qm_recording_card::RenderPersonalization(pMenus->Ui(), Flow, [&](float *pReveal) { return PersonalizationReveal(pMenus, Content, "deck:general-recording", GeneralMetrics, pReveal); }, [&] {
						qm_media_directory::Render(pMenus, Flow, GeneralMetrics, GeneralCardCtx);
						if(qm_mobile_spectator::PlatformSupported())
						{
							CUIRect MediaRow;
							if(Flow.Control("general-mobile-media", GeneralMetrics.m_ButtonHeight, MediaRow))
							{
								// 手机上的文件位置交给系统文件管理器；导出的文件统一在「下载/QmClient」。
								static CButtonContainer s_Downloads;
								if(pMenus->DoSettingsButton_Menu(CMenus::SETTINGS_GENERAL, -1, -1, &s_Downloads, "general-mobile-downloads", Localize("Open downloads folder"), 0, &MediaRow, GeneralMetrics))
									pMenus->GameClient()->m_QmMobileSpectator.ShowMediaFiles(false);
							}
							Flow.Space(GeneralMetrics.m_SectionGap);
						}
						SQmCardBuildContext WatermarkCtx;
						WatermarkCtx.m_pMenus = pMenus;
						WatermarkCtx.m_UiContext = GeneralCardCtx;
						WatermarkCtx.m_Metrics = GeneralMetrics;
						RenderScreenshotWatermarkSettings(WatermarkCtx, Content, false); });
			};

			UseDeclared();
			return true;
		}
		if(str_comp(pStableId, "deck:tclient-info-files") == 0)
		{
			return BuildConfigFilesCard(Ctx, Out);
		}
		return false;
	}
} // namespace qm_card_catalog
