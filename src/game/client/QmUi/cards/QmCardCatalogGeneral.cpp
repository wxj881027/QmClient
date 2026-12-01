#include "QmCardCatalogInternal.h"

#include <base/str.h>
#include <base/system.h>

#include <engine/client.h>
#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/chat.h>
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
		CUIRect Row;
		SLabelProperties LabelProps;
		LabelProps.m_DisallowNewline = true;
		LabelProps.m_StopAtEnd = true;
		LabelProps.m_MinimumFontSize = 6.0f;
		const auto DoToggle = [&](int *pOption, const char *pId, const char *pText) {
			const bool HasRow = Flow.Control(pId, Metrics.m_LineHeight, Row);
			Flow.Space(ui_token::settings::RowGap(Metrics.m_LineSpacing));
			if(!HasRow)
				return;
			if(pMenus->DoSettingsButton_CheckBox(CMenus::SETTINGS_GENERAL, -1, -1, pOption, pId, pText, *pOption, &Row, LabelProps, true, Metrics.m_BodySize))
				*pOption ^= 1;
		};
		if(ShowEnable)
			DoToggle(&g_Config.m_QmScreenshotWatermark, "screenshot-watermark", Localize("Automatically add a watermark to screenshots"));
		DoToggle(&g_Config.m_QmScreenshotWatermarkTimestamp, "screenshot-watermark-timestamp", Localize("Timestamp"));
		DoToggle(&g_Config.m_QmScreenshotWatermarkMap, "screenshot-watermark-map", Localize("Map name"));
		if(Flow.Control("watermark-text", Metrics.m_LineHeight, Row))
		{
			static CLineInput s_WatermarkTextInput(g_Config.m_QmScreenshotWatermarkText, sizeof(g_Config.m_QmScreenshotWatermarkText));
			ui_widget::SInputFieldOptions InputOptions;
			InputOptions.m_pPlaceholder = Localize("Custom watermark text");
			InputOptions.m_FontSize = Metrics.m_BodySize;
			ui_widget::InputField(Ctx.m_UiContext, &s_WatermarkTextInput, Row, InputOptions);
		}
		if(Flow.Control("watermark-position", Metrics.m_LineHeight, Row, ui_token::settings::RowGap(Metrics.m_LineSpacing)))
		{
			static CUi::SDropDownState s_PositionState;
			const char *apPositions[] = {Localize("Bottom left"), Localize("Bottom right"), Localize("Top left"), Localize("Top right")};
			const int Position = std::clamp(g_Config.m_QmScreenshotWatermarkPosition, 0, 3);
			const int NewPosition = pMenus->DoSettingsDropDown(&Row, Position, apPositions, std::size(apPositions), s_PositionState, {}, &g_Config.m_QmScreenshotWatermarkPosition);
			if(NewPosition >= 0 && NewPosition < 4)
				g_Config.m_QmScreenshotWatermarkPosition = NewPosition;
		}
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
		const SSettingsListCardGeometry GeneralLanguageGeometry = ResolveSettingsGeneralLanguageListGeometry((int)g_Localization.Languages().size(), GeneralMetrics);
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
				CUIRect Button;
				if(Flow.Control("general-dynamic-camera", GeneralMetrics.m_LineHeight, Button))
				{
					const bool IsDyncam = g_Config.m_ClDyncam || g_Config.m_ClMouseFollowfactor > 0;
					if(pMenus->DoSettingsButton_CheckBox(CMenus::SETTINGS_GENERAL, -1, &g_Config.m_ClDyncam, "general-dynamic-camera", Localize("Dynamic Camera"), IsDyncam, &Button))
					{
						g_Config.m_ClDyncam = IsDyncam ? 0 : 1;
						if(IsDyncam)
							g_Config.m_ClMouseFollowfactor = 0;
					}
				}
				static CSettingsConditionalRows s_SmoothDynamicCameraRows;
				if(s_SmoothDynamicCameraRows.Update(g_Config.m_ClDyncam || g_Config.m_ClMouseFollowfactor > 0, pMenus->GameClient()->UiRuntimeV2()->FrameDt(), g_Config.m_QmUiMotionLevel))
				{
					const CSettingsContentRevealScope SmoothDynamicCameraRevealScope(pMenus->Ui(), Flow, s_SmoothDynamicCameraRows.Fade(g_Config.m_QmUiMotionLevel));
					if(Flow.Control("general-smooth-dynamic-camera", GeneralMetrics.m_LineHeight, Button, ui_token::settings::RowGap(GeneralMetrics.m_LineSpacing)) && pMenus->DoSettingsButton_CheckBox(CMenus::SETTINGS_GENERAL, -1, &g_Config.m_ClDyncamSmoothness, "general-smooth-dynamic-camera", Localize("Smooth Dynamic Camera"), g_Config.m_ClDyncamSmoothness, &Button))
					{
						if(g_Config.m_ClDyncamSmoothness)
							g_Config.m_ClDyncamSmoothness = 0;
						else
						{
							g_Config.m_ClDyncamSmoothness = 50;
							g_Config.m_ClDyncamStabilizing = 50;
						}
					}
				}
				if(Flow.Control("general-switch-weapon-pickup", GeneralMetrics.m_LineHeight, Button, ui_token::settings::RowGap(GeneralMetrics.m_LineSpacing)) && pMenus->DoSettingsButton_CheckBox(CMenus::SETTINGS_GENERAL, -1, &g_Config.m_ClAutoswitchWeapons, "general-switch-weapon-pickup", Localize("Switch weapon on pickup"), g_Config.m_ClAutoswitchWeapons, &Button))
					g_Config.m_ClAutoswitchWeapons ^= 1;
				if(Flow.Control("general-switch-weapon-out-of-ammo", GeneralMetrics.m_LineHeight, Button, ui_token::settings::RowGap(GeneralMetrics.m_LineSpacing)) && pMenus->DoSettingsButton_CheckBox(CMenus::SETTINGS_GENERAL, -1, &g_Config.m_ClAutoswitchWeaponsOutOfAmmo, "general-switch-weapon-out-of-ammo", Localize("Switch weapon when out of ammo"), g_Config.m_ClAutoswitchWeaponsOutOfAmmo, &Button))
					g_Config.m_ClAutoswitchWeaponsOutOfAmmo ^= 1;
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
				CUIRect Button;
				if(Flow.Control("general-map-tags", GeneralMetrics.m_LineHeight, Button) && pMenus->DoSettingsButton_CheckBox(CMenus::SETTINGS_GENERAL, -1, &g_Config.m_QmMapTags, "general-map-tags", Localize("Show community map tags"), g_Config.m_QmMapTags, &Button))
					g_Config.m_QmMapTags ^= 1;
				if(Flow.Control("general-skip-main-menu", GeneralMetrics.m_LineHeight, Button, ui_token::settings::RowGap(GeneralMetrics.m_LineSpacing)))
				{
					if(pMenus->DoSettingsButton_CheckBox(CMenus::SETTINGS_GENERAL, -1, &g_Config.m_ClSkipStartMenu, "general-skip-main-menu", Localize("Skip the main menu"), g_Config.m_ClSkipStartMenu, &Button))
						g_Config.m_ClSkipStartMenu ^= 1;
				}
				// 更新频率与渲染帧率上限都挪到图像页：那里才有「画多少帧」的上下文，
				// 两行放在一起玩家才能看懂两者的区别。
				if(Flow.Control("general-crash-report-on-startup", GeneralMetrics.m_LineHeight, Button, ui_token::settings::RowGap(GeneralMetrics.m_LineSpacing)))
				{
					if(pMenus->DoSettingsButton_CheckBox(CMenus::SETTINGS_GENERAL, -1, &g_Config.m_QmCrashReportOnStartup, "general-crash-report-on-startup", Localize("Show pending crash reports on startup"), g_Config.m_QmCrashReportOnStartup, &Button))
						g_Config.m_QmCrashReportOnStartup ^= 1;
				}
				Flow.Space(GeneralMetrics.m_SectionGap);
				static CButtonContainer s_SettingsButtonId, s_SavesButtonId, s_ConfigButtonId, s_ThemesButtonId;
				const auto DoOpenButton = [pMenus, GeneralMetrics](CButtonContainer &Id, const char *pTextId, const char *pText, const char *pPath, bool CreateDirectory, const char *pTooltip, const CUIRect &ButtonRect) {
					if(pMenus->DoSettingsButton_Menu(CMenus::SETTINGS_GENERAL, -1, -1, &Id, pTextId, pText, 0, &ButtonRect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, ui_token::radius::BASE, ColorRGBA(1.0f, 1.0f, 1.0f, 0.5f), 0.0f, GeneralMetrics.m_BodySize))
					{
						char aPath[IO_MAX_PATH_LENGTH];
						pMenus->Storage()->GetCompletePath(IStorage::TYPE_SAVE, pPath, aPath, sizeof(aPath));
						if(CreateDirectory)
							pMenus->Storage()->CreateFolder(pPath, IStorage::TYPE_SAVE);
						pMenus->Client()->ViewFile(aPath);
					}
					pMenus->GameClient()->m_Tooltips.DoToolTip(&Id, &ButtonRect, pTooltip);
				};
				for(int RowIndex = 0; RowIndex < 2; ++RowIndex)
				{
					CUIRect Row, LeftButton, RightButton;
					if(!Flow.Control(RowIndex == 0 ? "general-config-files" : "general-directories", GeneralMetrics.m_LineHeight, Row))
					{
						if(RowIndex == 0)
							Flow.Space(ui_token::settings::RowGap(GeneralMetrics.m_LineSpacing));
						continue;
					}
					static ui_widget::SSettingsActionGroupState s_aDirectoryWidths[2];
					const char *apLabels[] = {RowIndex == 0 ? Localize("Settings file") : Localize("Config directory"), RowIndex == 0 ? Localize("Saves file") : Localize("Themes directory")};
					const auto Actions = ui_widget::PrepareSettingsActionGroup(*pMenus->Ui(), s_aDirectoryWidths[RowIndex], Row, apLabels, 2, GeneralMetrics, ESettingsActionGroupWidth::FILL);
					LeftButton = Actions.m_aButtons[0];
					RightButton = Actions.m_aButtons[1];
					if(RowIndex == 0)
					{
						DoOpenButton(s_SettingsButtonId, "general-settings-file", Localize("Settings file"), s_aConfigDomains[ConfigDomain::QMCLIENT].m_aConfigPath, false, Localize("Open the settings file"), LeftButton);
						DoOpenButton(s_SavesButtonId, "general-saves-file", Localize("Saves file"), SAVES_FILE, false, Localize("Open the saves file"), RightButton);
					}
					else
					{
						DoOpenButton(s_ConfigButtonId, "general-config-directory", Localize("Config directory"), "", false, Localize("Open the directory that contains the configuration and user files"), LeftButton);
						DoOpenButton(s_ThemesButtonId, "general-themes-directory", Localize("Themes directory"), "themes", true, Localize("Open the directory to add custom themes"), RightButton);
					}
					if(RowIndex == 0)
						Flow.Space(ui_token::settings::RowGap(GeneralMetrics.m_LineSpacing));
				}
				CUIRect ThemeList;
				if(Flow.Control("general-theme-list", GeneralThemeListHeight, ThemeList, GeneralMetrics.m_SectionGap))
					pMenus->RenderThemeSelection(ThemeList, &GeneralMetrics);
				// 更新设置收在客户端卡里：通道、自动检查、退出安装都是「客户端行为」，
				// 更新弹窗只留状态与下载/安装动作，不再塞配置。
				auto &Update = pMenus->GameClient()->m_TClient;
				Flow.Space(GeneralMetrics.m_SectionGap);
				CUIRect UpdateRow;
				if(Flow.Control("general-update-channel", GeneralMetrics.m_LineHeight, UpdateRow))
				{
					CUIRect UpdateLabel, UpdateControl;
					SplitSettingsControlRow(UpdateRow, GeneralMetrics, &UpdateLabel, &UpdateControl);
					SLabelProperties Props;
					Props.m_MaxWidth = UpdateLabel.w;
					pMenus->DoSettingsMenuLabel(CMenus::SETTINGS_GENERAL, -1, -1, "general-update-channel", &UpdateLabel, Localize("Update channel"), GeneralMetrics.m_BodySize, TEXTALIGN_ML, Props);
					static CButtonContainer s_aUpdateChannelButtons[2];
					const char *apChannelLabels[] = {Localize("Stable"), Localize("Preview")};
					const int CurrentChannel = Update.UsePreviewUpdateChannel() ? 1 : 0;
					const int NewChannel = pMenus->DoSegmentedChoice(s_aUpdateChannelButtons, apChannelLabels, 2, CurrentChannel, UpdateControl, ui_token::radius::BASE, nullptr, GeneralMetrics.m_BodySize, &g_Config.m_QmUpdatePreviewChannel);
					if(NewChannel >= 0 && NewChannel != CurrentChannel && !Update.IsUpdateDownloading())
					{
						g_Config.m_QmUpdatePreviewChannel = NewChannel;
						// 换通道后立刻重查，否则面板里还是另一条通道的结果。
						Update.RequestQmClientUpdateCheck();
					}
				}
				Flow.Space(ui_token::settings::RowGap(GeneralMetrics.m_LineSpacing));
				if(Flow.Control("general-update-auto-check", GeneralMetrics.m_LineHeight, Button) &&
					pMenus->DoSettingsButton_CheckBox(CMenus::SETTINGS_GENERAL, -1, &g_Config.m_QmUpdateAutoCheck, "general-update-auto-check", Localize("Check for updates automatically"), g_Config.m_QmUpdateAutoCheck, &Button))
				{
					g_Config.m_QmUpdateAutoCheck ^= 1;
					if(g_Config.m_QmUpdateAutoCheck)
						Update.RequestQmClientUpdateCheck();
				}
				Flow.Space(ui_token::settings::RowGap(GeneralMetrics.m_LineSpacing));
				if(Flow.Control("general-update-install-on-exit", GeneralMetrics.m_LineHeight, Button) &&
					pMenus->DoSettingsButton_CheckBox(CMenus::SETTINGS_GENERAL, -1, &g_Config.m_QmUpdateInstallOnExit, "general-update-install-on-exit", Localize("Install downloaded updates when quitting"), g_Config.m_QmUpdateInstallOnExit, &Button))
					g_Config.m_QmUpdateInstallOnExit ^= 1;
				Flow.Space(ui_token::settings::RowGap(GeneralMetrics.m_LineSpacing));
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
					pMenus->DoSettingsMenuLabel(CMenus::SETTINGS_GENERAL, -1, -1, "general-update-status", &StatusLabel, Update.QmClientUpdateStatusText(), GeneralMetrics.m_SmallSize, TEXTALIGN_ML, Props);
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
				const auto DoToggle = [&](int *pEnabled, const char *pId, const char *pText) {
					if(Flow.Control(pId, GeneralMetrics.m_LineHeight, Button) && pMenus->DoSettingsButton_CheckBox(CMenus::SETTINGS_GENERAL, -1, -1, pEnabled, pId, pText, *pEnabled, &Button))
						*pEnabled ^= 1;
					Flow.Space(ui_token::settings::RowGap(GeneralMetrics.m_LineSpacing));
				};
				DoToggle(&g_Config.m_ClAutoDemoRecord, "general-auto-demo-record", Localize("Automatically record demos"));
				DoToggle(&g_Config.m_ClAutoScreenshot, "general-auto-screenshot", Localize("Automatically take game over screenshot"));
				DoToggle(&g_Config.m_ClAutoStatboardScreenshot, "general-auto-statboard-screenshot", Localize("Automatically take statboard screenshot"));
				DoToggle(&g_Config.m_ClAutoCSV, "general-auto-csv", Localize("Automatically create statboard csv"));
				if(qm_screenshot_clipboard::Supported())
				{
					if(Flow.Control("general-screenshot-clipboard", GeneralMetrics.m_LineHeight, Button) && pMenus->DoSettingsButton_CheckBox(CMenus::SETTINGS_GENERAL, -1, -1, &g_Config.m_QmScreenshotClipboard, "general-screenshot-clipboard", Localize("Automatically copy manual screenshots to clipboard"), g_Config.m_QmScreenshotClipboard, &Button))
						g_Config.m_QmScreenshotClipboard ^= 1;
					Flow.Space(ui_token::settings::RowGap(GeneralMetrics.m_LineSpacing));
				}
				DoToggle(&g_Config.m_QmScreenshotWatermark, "screenshot-watermark", Localize("Automatically add a watermark to screenshots"));
				// 姿势截图的像素预算只影响「渲染 .poses」那一次抓帧，属于出图参数，
				// 已放到合影渲染弹窗（输出格式 / 分辨率倍数 / 锐化 同一组），这里不再常驻一行。
				if(qm_mobile_spectator::Enabled())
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
				float SectionReveal = 0.0f;
				if(!PersonalizationReveal(pMenus, Content, "deck:general-recording", GeneralMetrics, &SectionReveal))
					return;
				const CSettingsContentRevealScope SectionRevealScope(pMenus->Ui(), Flow, SectionReveal);
				const auto DoRetention = [&](bool Enabled, int *pMax, const char *pId, const char *pText) {
					if(!Enabled)
						return;
					// 行距归这一行自己声明；旧写法在行尾补一格、下面再补分区档，会叠成 3×。
					if(Flow.Control(pId, GeneralMetrics.m_LineHeight, Button, ui_token::settings::RowGap(GeneralMetrics.m_LineSpacing)))
						DoNumericField(pId, pMax, pMax, Button, pText, 1, 1000, CUi::SCROLLBAR_OPTION_INFINITE);
				};
				DoRetention(g_Config.m_ClAutoDemoRecord, &g_Config.m_ClAutoDemoMax, "general-auto-demo-max", Localize("Max demos"));
				DoRetention(g_Config.m_ClAutoScreenshot, &g_Config.m_ClAutoScreenshotMax, "general-auto-screenshot-max", Localize("Max Screenshots"));
				DoRetention(g_Config.m_ClAutoStatboardScreenshot, &g_Config.m_ClAutoStatboardScreenshotMax, "general-auto-statboard-screenshot-max", Localize("Max Screenshots"));
				DoRetention(g_Config.m_ClAutoCSV, &g_Config.m_ClAutoCSVMax, "general-auto-csv-max", Localize("Max CSVs"));
				Flow.Space(GeneralMetrics.m_SectionGap);
				static CLineInput s_DemoDirectoryInput(g_Config.m_QmDemoDirectory, sizeof(g_Config.m_QmDemoDirectory));
				static CLineInput s_VideoDirectoryInput(g_Config.m_QmVideoDirectory, sizeof(g_Config.m_QmVideoDirectory));
				static CLineInput s_ScreenshotDirectoryInput(g_Config.m_QmScreenshotDirectory, sizeof(g_Config.m_QmScreenshotDirectory));
				const auto DoDirectory = [&](CLineInput &Input, const char *pId, const char *pLabel, const char *pDefault) {
					if(Flow.Control(pId, GeneralMetrics.m_LineHeight, Button))
						pMenus->Ui()->DoLabel(&Button, pLabel, GeneralMetrics.m_BodySize, TEXTALIGN_ML);
					char aInputId[128];
					str_format(aInputId, sizeof(aInputId), "%s-input", pId);
					if(Flow.Control(aInputId, GeneralMetrics.m_LineHeight, Button, ui_token::settings::RowGap(GeneralMetrics.m_LineSpacing)))
					{
						ui_widget::SInputFieldOptions Options;
						Options.m_pPlaceholder = pDefault;
						Options.m_FontSize = GeneralMetrics.m_BodySize;
						ui_widget::InputField(GeneralCardCtx, &Input, Button, Options);
					}
					Flow.Space(ui_token::settings::RowGap(GeneralMetrics.m_LineSpacing));
				};
				DoDirectory(s_DemoDirectoryInput, "general-demo-directory", Localize("Demo directory"), "demos");
				DoDirectory(s_VideoDirectoryInput, "general-video-directory", Localize("Video directory"), "videos");
				DoDirectory(s_ScreenshotDirectoryInput, "general-screenshot-directory", Localize("Screenshot directory"), "screenshots");
				Flow.Text("general-directory-help", Localize("Leave empty to use the default directory. Relative paths use the config directory."), 0.0f, GeneralMetrics.m_SmallSize, GeneralMetrics.m_SectionGap, [pMenus](const char *pText, float Width, float Size) { return pMenus->TextRender()->TextBoundingBox(Size, pText, -1, Width).m_H + Size * 0.25f; }, [pMenus, GeneralMetrics](const CUIRect &Row, const char *pText) { SLabelProperties Props; Props.m_MaxWidth = Row.w; pMenus->Ui()->DoLabel(&Row, pText, GeneralMetrics.m_SmallSize, TEXTALIGN_ML, Props); }, GeneralMetrics.m_LineHeight);
				if(qm_mobile_spectator::Enabled())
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
				RenderScreenshotWatermarkSettings(WatermarkCtx, Content, false);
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
