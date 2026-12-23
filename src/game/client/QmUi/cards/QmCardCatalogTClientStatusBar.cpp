#include <base/log.h>
#include <base/math.h>
#include <base/perf_timer.h>
#include <base/str.h>
#include <base/system.h>
#include <base/types.h>

#include <engine/engine.h>
#include <engine/graphics.h>
#include <engine/http.h>
#include <engine/image.h>
#include <engine/keys.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/shared/config_tags.h>
#include <engine/shared/jobs.h>
#include <engine/shared/json.h>
#include <engine/shared/localization.h>
#include <engine/storage.h>
#include <engine/textrender.h>
#include <engine/warning.h>

#include <game/client/QmUi/QmCardOrderModel.h>
#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/QmDropdown.h>
#include <game/client/QmUi/QmUiPerf.h>
#include <game/client/QmUi/SecondaryPanel.h>
#include <game/client/QmUi/SettingsCard.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsFontSelection.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiNavigation.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTextRenderState.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/QmUi/cards/QmCardCatalog.h>
#include <game/client/QmUi/cards/QmCardCatalogTClientInternal.h>
#include <game/client/animstate.h>
#include <game/client/components/binds.h>
#include <game/client/components/chat.h>
#include <game/client/components/countryflags.h>
#include <game/client/components/menu_background.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/font_download_storage.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/components/section_loader.h>
#include <game/client/components/skins.h>
#include <game/client/components/tclient/bindwheel.h>
#include <game/client/components/tclient/trails.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/render.h>
#include <game/client/skin.h>
#include <game/client/ui.h>
#include <game/client/ui_listbox.h>
#include <game/client/ui_scrollregion.h>
#include <game/localization.h>

#include <SDL3/SDL_audio.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

using namespace FontIcons;
using namespace qm_tclient_cards;

qm_card_catalog::STClientCardResult CMenus::RunTClientStatusBarCard(const qm_card_catalog::SQmCardBuildContext &Ctx, const char *pStableId, CUIRect &Content, qm_card_catalog::ETClientCardPass Pass)
{
	CUIRect MainView = Ctx.m_Page.m_ContentViewport;
	const CTClientCardMetricsScope CardMetrics(Ctx.m_Metrics);
	const bool ReadOnly = Ctx.m_ReadOnly || Pass != qm_card_catalog::ETClientCardPass::RENDER;
	std::unique_ptr<CUiRenderOnlyGuard> pRenderOnlyGuard;
	if(ReadOnly && !Ui()->RenderOnly())
		pRenderOnlyGuard = std::make_unique<CUiRenderOnlyGuard>(Ui());
	const float UiScale = SettingsPageUiScale(MainView.w);
	IUiContext TClientStatusSchemeTextInputCtx = SettingsUiContext("settings_tclient_status_scheme_text_inputs", UiScale);
	if(ReadOnly)
	{
		TClientStatusSchemeTextInputCtx.m_pAnim = nullptr;
		TClientStatusSchemeTextInputCtx.m_pTree = nullptr;
	}

	static int s_SelectedItem = -1;
	static int s_TypeSelectedOld = -1;
	static CLineInput s_StatusScheme(g_Config.m_QmStatusBarScheme, sizeof(g_Config.m_QmStatusBarScheme));
	const int StatusBarCodeCount = (int)GameClient()->m_StatusBar.m_vpStatusItemTypes.size();
	const float StatusBarPreviewHeight = LineSize + RowSpacing * ui_token::tclient::statusbar::PREVIEW_ROW_GAP_COUNT;

	auto GetStatusBarEditorLabel = [](const CStatusItem *pItem) {
		return str_comp(pItem->m_aName, "Space") == 0 ? pItem->m_aName : pItem->m_aDisplayName;
	};
	// 卡片内分区标题统一走 §9.1 的字号/字色，同时保留 DoSettingsLabel 的文本缓存与搜索收集。
	const auto DoStatusHeading = [this](const char *pTextId, const CUIRect &HeadingRect, const char *pText) {
		const CUiScopedTextRenderState TextState(*TextRender());
		TextRender()->TextColor(ui_token::settings::SECTION_HEADING_COLOR);
		DoSettingsLabel(SETTINGS_TCLIENT, TCLIENT_TAB_STATUSBAR, pTextId, &HeadingRect, pText, HeadlineFontSize, TEXTALIGN_ML);
	};
	auto RenderStatusBarPreview = [&](CUIRect PreviewRect, int MaxItems = -1) {
		DrawRoundedSurface(Ui(), PreviewRect, ui_token::status_bar::TRACK, ui_token::color::COLOR_TRANSPARENT, ui_token::status_bar::RADIUS);
		PreviewRect.VSplitLeft(MarginExtraSmall, nullptr, &PreviewRect);
		const int TotalCount = (int)GameClient()->m_StatusBar.m_StatusBarItems.size();
		const int PreviewCount = MaxItems > 0 ? std::min(TotalCount, MaxItems) : TotalCount;
		if(TotalCount <= 0 || PreviewCount <= 0)
		{
			PreviewRect.Margin(ui_token::tclient::statusbar::PREVIEW_MARGIN, &PreviewRect);
			DoSettingsLabel(SETTINGS_TCLIENT, TCLIENT_TAB_STATUSBAR, "tclient-statusbar-empty-preview", &PreviewRect, Localize("No status bar items"), FontSize, TEXTALIGN_ML);
			return;
		}

		const float ItemWidth = (PreviewRect.w - RowSpacing) / (float)PreviewCount;
		CUIRect PreviewItem;
		for(int i = 0; i < PreviewCount; ++i)
		{
			PreviewRect.VSplitLeft(ItemWidth, &PreviewItem, &PreviewRect);
			PreviewItem.HMargin(RowSpacing, &PreviewItem);
			PreviewItem.VMargin(MarginExtraSmall, &PreviewItem);
			DrawRoundedSurface(Ui(), PreviewItem, ui_token::status_bar::ITEM_FILL, ui_token::color::COLOR_TRANSPARENT, ui_token::status_bar::RADIUS);
			DoSettingsMenuLabel(SETTINGS_TCLIENT, m_TClientSettingsTab, m_TClientSettingsTab, nullptr, &PreviewItem, Localize(GetStatusBarEditorLabel(GameClient()->m_StatusBar.m_StatusBarItems[i])), FontSize, TEXTALIGN_MC);
		}
	};
	auto RenderStatusBarCodes = [&](CUIRect View) {
		static std::vector<std::string> s_vCodeStorage;
		static std::vector<const char *> s_vCodes;
		static char s_aCodeLanguage[sizeof(g_Config.m_ClLanguagefile)] = {};
		if(s_vCodeStorage.size() != GameClient()->m_StatusBar.m_vpStatusItemTypes.size() || str_comp(s_aCodeLanguage, g_Config.m_ClLanguagefile) != 0)
		{
			s_vCodeStorage.clear();
			s_vCodes.clear();
			s_vCodeStorage.reserve(GameClient()->m_StatusBar.m_vpStatusItemTypes.size());
			s_vCodes.reserve(GameClient()->m_StatusBar.m_vpStatusItemTypes.size());
			for(const CStatusItem *pItem : GameClient()->m_StatusBar.m_vpStatusItemTypes)
			{
				char aCode[256];
				const char *pLetters = str_comp(pItem->m_aName, "Space") == 0 ? "_ or ' '" : pItem->m_aLetters;
				str_format(aCode, sizeof(aCode), "%s = %s", pLetters, Localize(GetStatusBarEditorLabel(pItem)));
				s_vCodeStorage.emplace_back(aCode);
			}
			for(const std::string &Code : s_vCodeStorage)
				s_vCodes.push_back(Code.c_str());
			str_copy(s_aCodeLanguage, g_Config.m_ClLanguagefile);
		}
		const char *const *apCodes = s_vCodes.data();
		CUIRect Label;
		if(View.w > ui_token::tclient::statusbar::WIDE_LAYOUT_MIN_WIDTH)
		{
			CUIRect LeftCodes, RightCodes;
			View.VSplitMid(&LeftCodes, &RightCodes, RowSpacing);
			const int LeftCount = (StatusBarCodeCount + 1) / 2;
			for(int i = 0; i < StatusBarCodeCount; ++i)
			{
				CUIRect &Column = i < LeftCount ? LeftCodes : RightCodes;
				Column.HSplitTop(LineSize, &Label, &Column);
				Ui()->DoLabel(&Label, apCodes[i], FontSize, TEXTALIGN_ML);
				if(i + 1 < (i < LeftCount ? LeftCount : StatusBarCodeCount))
					Column.HSplitTop(RowSpacing, nullptr, &Column);
			}
		}
		else
		{
			for(int i = 0; i < StatusBarCodeCount; ++i)
			{
				View.HSplitTop(LineSize, &Label, &View);
				Ui()->DoLabel(&Label, apCodes[i], FontSize, TEXTALIGN_ML);
				if(i + 1 < StatusBarCodeCount)
					View.HSplitTop(RowSpacing, nullptr, &View);
			}
		}
	};
	const auto MeasureItems = [StatusBarCodeCount](const float ContentWidth) {
		const int Rows = ResolveSettingsStatusCodeRows(StatusBarCodeCount, ContentWidth);
		return Rows * LineSize + std::max(0, Rows - 1) * RowSpacing;
	};

	const auto RenderSettings = [this, ReadOnly, &DoStatusHeading](CUIRect &View) {
		CPerfTimer SectionsTimer;
		CUIRect CheckBoxRect, Button, Label;
		CSettingsContentLayoutFlow Flow(View);
		if(Flow.Control("tclient-statusbar-show", LineSize, CheckBoxRect, RowSpacing))
		{
			// 禅模式接管状态栏时：灰化、拒绝点击并提示接管来源。
			const char *pStatusBarOverrideTooltip = TemporaryOverrideTooltip(&g_Config.m_QmStatusBar);
			SLabelProperties StatusBarLabelProps;
			if(pStatusBarOverrideTooltip != nullptr)
			{
				StatusBarLabelProps.SetColor(ui_token::color::TEXT_DISABLED);
				if(!m_MenuTextPlanCollecting)
				{
					// 接管时该行只画标签、没有控件占 hover，先补一次只读按钮逻辑让提示能激活。
					Ui()->DoButtonLogic(&g_Config.m_QmStatusBar, 0, &CheckBoxRect, BUTTONFLAG_LEFT);
					GameClient()->m_Tooltips.DoToolTip(&g_Config.m_QmStatusBar, &CheckBoxRect, pStatusBarOverrideTooltip);
				}
			}
			if(pStatusBarOverrideTooltip == nullptr && DoSettingsButton_CheckBox(SETTINGS_TCLIENT, TCLIENT_TAB_STATUSBAR, TCLIENT_TAB_STATUSBAR, &g_Config.m_QmStatusBar, "tclient-statusbar-show", Localize("Show status bar"), g_Config.m_QmStatusBar, &CheckBoxRect) && !ReadOnly && !Ui()->RenderOnly())
				g_Config.m_QmStatusBar ^= 1;
			else if(pStatusBarOverrideTooltip != nullptr)
				DoSettingsLabel(SETTINGS_TCLIENT, TCLIENT_TAB_STATUSBAR, "tclient-statusbar-show", &CheckBoxRect, Localize("Show status bar"), FontSize, TEXTALIGN_ML, StatusBarLabelProps, true, true, false);
		}
		{
			if(Flow.Control("tclient-statusbar-show-labels", LineSize, CheckBoxRect, RowSpacing))
			{
				if(DoSettingsButton_CheckBox(SETTINGS_TCLIENT, TCLIENT_TAB_STATUSBAR, TCLIENT_TAB_STATUSBAR, &g_Config.m_QmStatusBarLabels, "tclient-statusbar-show-labels", Localize("Show labels on status bar items"), g_Config.m_QmStatusBarLabels, &CheckBoxRect) && !ReadOnly && !Ui()->RenderOnly())
					g_Config.m_QmStatusBarLabels ^= 1;
			}
			if(Flow.Control("tclient-statusbar-height", LineSize, Button, RowSpacing))
			{
				DoSettingsScrollbarOption(SETTINGS_TCLIENT, TCLIENT_TAB_STATUSBAR, "tclient-statusbar-height", &g_Config.m_QmStatusBarHeight, &g_Config.m_QmStatusBarHeight, &Button, Localize("Status bar height"), 1, 16);
			}
			if(Flow.Control("tclient-statusbar-local-time-title", HeadlineHeight, Label, ui_token::settings::SectionGap(RowSpacing)))
			{
				DoStatusHeading("tclient-statusbar-local-time-title", Label, Localize("Local Time"));
			}
			if(Flow.Control("tclient-statusbar-12-hour-clock", LineSize, CheckBoxRect, RowSpacing))
			{
				if(DoSettingsButton_CheckBox(SETTINGS_TCLIENT, TCLIENT_TAB_STATUSBAR, TCLIENT_TAB_STATUSBAR, &g_Config.m_QmStatusBar12HourClock, "tclient-statusbar-12-hour-clock", Localize("Use 12 hour clock"), g_Config.m_QmStatusBar12HourClock, &CheckBoxRect) && !ReadOnly && !Ui()->RenderOnly())
					g_Config.m_QmStatusBar12HourClock ^= 1;
			}
			if(Flow.Control("tclient-statusbar-seconds", LineSize, CheckBoxRect, RowSpacing))
			{
				if(DoSettingsButton_CheckBox(SETTINGS_TCLIENT, TCLIENT_TAB_STATUSBAR, TCLIENT_TAB_STATUSBAR, &g_Config.m_QmStatusBarLocalTimeSeconds, "tclient-statusbar-seconds", Localize("Show seconds on clock"), g_Config.m_QmStatusBarLocalTimeSeconds, &CheckBoxRect) && !ReadOnly && !Ui()->RenderOnly())
					g_Config.m_QmStatusBarLocalTimeSeconds ^= 1;
			}
			if(Flow.Control("tclient-statusbar-colors-title", HeadlineHeight, Label, ui_token::settings::SectionGap(RowSpacing)))
			{
				DoStatusHeading("tclient-statusbar-colors-title", Label, Localize("Colors"));
			}

			static CButtonContainer s_StatusbarColor, s_StatusbarTextColor;
			CUIRect ColorRow;
			if(Flow.Control("tclient-statusbar-color", ColorPickerLineSize, ColorRow, RowSpacing))
			{
				DoLine_ColorPicker(&s_StatusbarColor, CurrentSettingsContentMetrics(), &ColorRow, Localize("Status bar color"), &g_Config.m_QmStatusBarColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_QmStatusBarColor)), false);
			}
			if(Flow.Control("tclient-statusbar-text-color", ColorPickerLineSize, ColorRow, RowSpacing))
			{
				DoLine_ColorPicker(&s_StatusbarTextColor, CurrentSettingsContentMetrics(), &ColorRow, Localize("Text color"), &g_Config.m_QmStatusBarTextColor, color_cast<ColorRGBA>(ColorHSLA(CConfig::ms_QmStatusBarTextColor)), false);
			}

			if(Flow.Control("tclient-statusbar-alpha", LineSize, Button, RowSpacing))
			{
				DoSettingsScrollbarOption(SETTINGS_TCLIENT, TCLIENT_TAB_STATUSBAR, "tclient-statusbar-alpha", &g_Config.m_QmStatusBarAlpha, &g_Config.m_QmStatusBarAlpha, &Button, Localize("Status bar alpha"), 0, 100, &CUi::ms_LinearScrollbarScale, 0, "%");
			}
			if(Flow.Control("tclient-statusbar-text-alpha", LineSize, Button, RowSpacing))
			{
				DoSettingsScrollbarOption(SETTINGS_TCLIENT, TCLIENT_TAB_STATUSBAR, "tclient-statusbar-text-alpha", &g_Config.m_QmStatusBarTextAlpha, &g_Config.m_QmStatusBarTextAlpha, &Button, Localize("Text alpha"), 0, 100, &CUi::ms_LinearScrollbarScale, 0, "%");
			}
		}

		LogTClientPerfStageEx("tclient_statusbar", "sections", ETClientSettingsPerfStage::INTERACTIVE_LAYER, SectionsTimer.ElapsedMs());
	};
	const auto RenderPreview = [this, &TClientStatusSchemeTextInputCtx, &GetStatusBarEditorLabel, &RenderStatusBarCodes, &RenderStatusBarPreview, &MeasureItems, &DoStatusHeading, ReadOnly, StatusBarPreviewHeight](CUIRect &PreviewContent) {
		CPerfTimer EditorTimer;
		CSettingsContentLayoutFlow Flow(PreviewContent);
		const int StatusItemTypeCount = (int)GameClient()->m_StatusBar.m_vpStatusItemTypes.size();
		if(Flow.Input() && !Ui()->RenderOnly())
		{
			if(s_TypeSelectedOld >= StatusItemTypeCount)
				s_TypeSelectedOld = -1;
			if(s_SelectedItem >= (int)GameClient()->m_StatusBar.m_StatusBarItems.size())
				s_SelectedItem = -1;
		}
		CUIRect StatusScheme, StatusButtons, ItemLabel, CodesTitle, StatusBar, Codes;
		if(s_SelectedItem >= 0 && s_SelectedItem < (int)GameClient()->m_StatusBar.m_StatusBarItems.size() && s_TypeSelectedOld >= 0 && s_TypeSelectedOld < StatusItemTypeCount)
		{
			// 行距由行自己声明（这张卡其它行都是这个规则），不在行后补 Space。
			if(Flow.Control("tclient-statusbar-item-description", LineSize, ItemLabel, RowSpacing))
				Ui()->DoLabel(&ItemLabel, Localize(GameClient()->m_StatusBar.m_vpStatusItemTypes[s_TypeSelectedOld]->m_aDesc), FontSize, TEXTALIGN_ML);
		}
		const bool HasPreview = Flow.Control("tclient-statusbar-drag-preview", StatusBarPreviewHeight, StatusBar, RowSpacing);
		const bool HasButtons = Flow.Control("tclient-statusbar-item-actions", LineSize, StatusButtons, RowSpacing);
		const bool HasScheme = Flow.Control("tclient-statusbar-scheme", LineSize, StatusScheme, RowSpacing);
		const bool HasTitle = Flow.Control("tclient-statusbar-codes-title", HeadlineHeight, CodesTitle, ui_token::settings::SectionGap(RowSpacing));
		const bool HasCodes = Flow.Control("tclient-statusbar-codes", MeasureItems(PreviewContent.w), Codes, RowSpacing);
		if(Flow.Declaring())
			return;

		CUIRect DropDownRect, AddButton, RemoveButton;
		static CButtonContainer s_ApplyButton, s_AddButton, s_RemoveButton;
		if(HasScheme)
		{
			CUIRect SchemeLabel, SchemeInput, ApplyButton;
			const float SchemeLabelWidth = std::min(StatusScheme.w * ui_token::tclient::statusbar::SCHEME_LABEL_MAX_RATIO, LineSize * ui_token::tclient::statusbar::SCHEME_LABEL_MIN_ROWS);
			StatusScheme.VSplitLeft(SchemeLabelWidth, &SchemeLabel, &StatusScheme);
			StatusScheme.VSplitLeft(RowSpacing, nullptr, &StatusScheme);
			const float ApplyWidth = std::min(StatusScheme.w * ui_token::tclient::statusbar::APPLY_MAX_RATIO, std::max(LineSize * ui_token::tclient::statusbar::APPLY_MIN_ROWS, StatusScheme.w * ui_token::tclient::statusbar::APPLY_MIN_RATIO));
			StatusScheme.VSplitRight(ApplyWidth, &SchemeInput, &ApplyButton);
			SchemeInput.VSplitRight(RowSpacing, &SchemeInput, nullptr);
			if(DoSettingsButton_Menu(SETTINGS_TCLIENT, TCLIENT_TAB_STATUSBAR, TCLIENT_TAB_STATUSBAR, &s_ApplyButton, "tclient-statusbar-apply-scheme", Localize("Apply"), 0, &ApplyButton) && !ReadOnly && !Ui()->RenderOnly())
			{
				GameClient()->m_StatusBar.ApplyStatusBarScheme(g_Config.m_QmStatusBarScheme);
				GameClient()->m_StatusBar.UpdateStatusBarScheme(g_Config.m_QmStatusBarScheme);
				s_SelectedItem = -1;
			}
			DoSettingsMenuLabel(SETTINGS_TCLIENT, TCLIENT_TAB_STATUSBAR, TCLIENT_TAB_STATUSBAR, "tclient-statusbar-scheme-label", &SchemeLabel, Localize("Status Scheme:"), FontSize, TEXTALIGN_MR);
			s_StatusScheme.SetEmptyText("");
			ui_widget::InputField(TClientStatusSchemeTextInputCtx, &s_StatusScheme, SchemeInput, nullptr, EditBoxFontSize, nullptr, true);
		}
		if(HasButtons)
		{
			StatusButtons.VSplitMid(&DropDownRect, &StatusButtons, RowSpacing);
			StatusButtons.VSplitMid(&AddButton, &RemoveButton, RowSpacing);
			static std::vector<std::string> s_DropDownNameStorage;
			static std::vector<const char *> s_DropDownNames;
			static char s_aDropDownLanguage[sizeof(g_Config.m_ClLanguagefile)] = {};
			if(s_DropDownNameStorage.size() != GameClient()->m_StatusBar.m_vpStatusItemTypes.size() || str_comp(s_aDropDownLanguage, g_Config.m_ClLanguagefile) != 0)
			{
				s_DropDownNameStorage.clear();
				s_DropDownNames.clear();
				s_DropDownNameStorage.reserve(GameClient()->m_StatusBar.m_vpStatusItemTypes.size());
				s_DropDownNames.reserve(GameClient()->m_StatusBar.m_vpStatusItemTypes.size());
				for(const CStatusItem *pStatusItemType : GameClient()->m_StatusBar.m_vpStatusItemTypes)
				{
					s_DropDownNameStorage.emplace_back(Localize(GetStatusBarEditorLabel(pStatusItemType)));
				}
				for(const std::string &Name : s_DropDownNameStorage)
					s_DropDownNames.push_back(Name.c_str());
				str_copy(s_aDropDownLanguage, g_Config.m_ClLanguagefile);
			}
			{
				static CUi::SDropDownState s_DropDownState;
				static CScrollRegion s_DropDownScrollRegion;
				s_DropDownState.m_SelectionPopupContext.m_pScrollRegion = &s_DropDownScrollRegion;
				CUi::SDropDownProperties DropDownProps;
				DropDownProps.m_pPopupViewport = &m_SettingsPopupViewport;
				const int TypeSelectedNew = DoSettingsDropDown(&DropDownRect, s_TypeSelectedOld, s_DropDownNames.data(), s_DropDownNames.size(), s_DropDownState, DropDownProps, g_Config.m_QmStatusBarScheme);
				if(Flow.Input() && !ReadOnly && !Ui()->RenderOnly() && s_TypeSelectedOld != TypeSelectedNew)
				{
					s_TypeSelectedOld = TypeSelectedNew;
					if(s_SelectedItem >= 0 && s_TypeSelectedOld >= 0 && s_TypeSelectedOld < StatusItemTypeCount)
					{
						GameClient()->m_StatusBar.m_StatusBarItems[s_SelectedItem] = GameClient()->m_StatusBar.m_vpStatusItemTypes[s_TypeSelectedOld];
						GameClient()->m_StatusBar.UpdateStatusBarScheme(g_Config.m_QmStatusBarScheme);
					}
				}
			}
			const size_t NumItems = GameClient()->m_StatusBar.m_StatusBarItems.size();
			if(DoSettingsButton_Menu(SETTINGS_TCLIENT, TCLIENT_TAB_STATUSBAR, TCLIENT_TAB_STATUSBAR, &s_AddButton, "tclient-statusbar-add-item", Localize("Add Item"), 0, &AddButton) && !ReadOnly && !Ui()->RenderOnly() && s_TypeSelectedOld >= 0 && s_TypeSelectedOld < StatusItemTypeCount && NumItems < 128)
			{
				GameClient()->m_StatusBar.m_StatusBarItems.push_back(GameClient()->m_StatusBar.m_vpStatusItemTypes[s_TypeSelectedOld]);
				GameClient()->m_StatusBar.UpdateStatusBarScheme(g_Config.m_QmStatusBarScheme);
				s_SelectedItem = (int)GameClient()->m_StatusBar.m_StatusBarItems.size() - 1;
			}
			if(DoSettingsButton_Menu(SETTINGS_TCLIENT, TCLIENT_TAB_STATUSBAR, TCLIENT_TAB_STATUSBAR, &s_RemoveButton, "tclient-statusbar-remove-item", Localize("Remove Item"), 0, &RemoveButton) && !ReadOnly && !Ui()->RenderOnly() && s_SelectedItem >= 0)
			{
				if(s_SelectedItem < (int)GameClient()->m_StatusBar.m_StatusBarItems.size())
				{
					GameClient()->m_StatusBar.m_StatusBarItems.erase(GameClient()->m_StatusBar.m_StatusBarItems.begin() + s_SelectedItem);
					GameClient()->m_StatusBar.UpdateStatusBarScheme(g_Config.m_QmStatusBarScheme);
				}
				s_SelectedItem = -1;
			}
		}
		if(HasPreview)
		{
			const int ItemCount = (int)GameClient()->m_StatusBar.m_StatusBarItems.size();
			if(ItemCount <= 0)
				RenderStatusBarPreview(StatusBar);
			else
			{
				DrawRoundedSurface(Ui(), StatusBar, ui_token::status_bar::TRACK, ui_token::color::COLOR_TRANSPARENT, ui_token::status_bar::RADIUS);
				const float ItemWidth = (StatusBar.w - RowSpacing) / (float)ItemCount;
				StatusBar.VSplitLeft(MarginExtraSmall, nullptr, &StatusBar);
				static std::vector<CButtonContainer *> s_pItemButtons;
				static std::vector<CButtonContainer> s_ItemButtons;
				static vec2 s_ActivePos = vec2(0.0f, 0.0f);
				class CSwapItem
				{
				public:
					vec2 m_InitialPosition = vec2(0.0f, 0.0f);
					float m_Duration = 0.0f;
				};
				static std::vector<CSwapItem> s_ItemSwaps;
				if((int)s_ItemButtons.size() != ItemCount)
				{
					s_ItemSwaps.resize(ItemCount);
					s_pItemButtons.resize(ItemCount);
					s_ItemButtons.resize(ItemCount);
					for(int i = 0; i < ItemCount; ++i)
						s_pItemButtons[i] = &s_ItemButtons[i];
				}
				bool StatusItemActive = false;
				int HotStatusIndex = 0;
				if(!ReadOnly)
				{
					for(int i = 0; i < ItemCount; ++i)
					{
						if(Ui()->ActiveItem() == s_pItemButtons[i])
						{
							StatusItemActive = true;
							HotStatusIndex = i;
						}
					}
				}
				CUIRect StatusItemButton;
				for(int i = 0; i < ItemCount; ++i)
				{
					StatusBar.VSplitLeft(ItemWidth, &StatusItemButton, &StatusBar);
					StatusItemButton.HMargin(RowSpacing, &StatusItemButton);
					StatusItemButton.VMargin(MarginExtraSmall, &StatusItemButton);
					CStatusItem *pStatusItem = GameClient()->m_StatusBar.m_StatusBarItems[i];
					const ColorRGBA Color = s_SelectedItem == i ? ui_token::status_bar::ITEM_LABEL_SELECTED : ui_token::status_bar::ITEM_LABEL;
					CUIRect TempItemButton = StatusItemButton;
					if(!ReadOnly && StatusItemActive && Ui()->ActiveItem() != s_pItemButtons[i])
					{
						CUIRect FullHeightItemButton = StatusItemButton;
						FullHeightItemButton.y = 0.0f;
						FullHeightItemButton.h = ui_token::tclient::statusbar::FULL_HEIGHT;
						if(Ui()->MouseInside(&FullHeightItemButton))
						{
							std::swap(s_pItemButtons[i], s_pItemButtons[HotStatusIndex]);
							std::swap(GameClient()->m_StatusBar.m_StatusBarItems[i], GameClient()->m_StatusBar.m_StatusBarItems[HotStatusIndex]);
							s_SelectedItem = -2;
							s_ItemSwaps[HotStatusIndex].m_InitialPosition = vec2(StatusItemButton.x, StatusItemButton.y);
							s_ItemSwaps[HotStatusIndex].m_Duration = ui_token::tclient::statusbar::ITEM_SWAP_SEC;
							s_ItemSwaps[i].m_InitialPosition = vec2(s_ActivePos.x, s_ActivePos.y);
							s_ItemSwaps[i].m_Duration = ui_token::tclient::statusbar::ITEM_SWAP_SEC;
							GameClient()->m_StatusBar.UpdateStatusBarScheme(g_Config.m_QmStatusBarScheme);
						}
					}
					if(!ReadOnly)
					{
						s_ItemSwaps[i].m_Duration = std::max(0.0f, s_ItemSwaps[i].m_Duration - GameClient()->UiRuntimeV2()->FrameClock().m_RenderDt);
						if(s_ItemSwaps[i].m_Duration > 0.0f)
						{
							const float Progress = std::pow(ui_token::tclient::statusbar::ITEM_SWAP_BASE, -ui_token::tclient::statusbar::ITEM_SWAP_STEEPNESS * (1.0 - s_ItemSwaps[i].m_Duration / ui_token::tclient::statusbar::ITEM_SWAP_SEC));
							TempItemButton.x = mix(TempItemButton.x, s_ItemSwaps[i].m_InitialPosition.x, Progress);
						}
					}
					if(DoButtonLineSize_Menu(s_pItemButtons[i], Localize(GetStatusBarEditorLabel(pStatusItem)), 0, &TempItemButton, LineSize, false, 0, IGraphics::CORNER_ALL, ui_token::radius::BASE, 0.0f, Color) && !ReadOnly && !Ui()->RenderOnly())
					{
						if(s_SelectedItem == -2)
						{
							s_SelectedItem++;
						}
						else if(s_SelectedItem != i)
						{
							s_SelectedItem = i;
							for(int TypeIndex = 0; TypeIndex < StatusItemTypeCount; ++TypeIndex)
								if(str_comp(GameClient()->m_StatusBar.m_vpStatusItemTypes[TypeIndex]->m_aName, pStatusItem->m_aName) == 0)
									s_TypeSelectedOld = TypeIndex;
						}
						else
						{
							s_SelectedItem = -1;
							s_TypeSelectedOld = -1;
						}
					}
					if(!ReadOnly && Ui()->ActiveItem() == s_pItemButtons[i])
						s_ActivePos = vec2(StatusItemButton.x, StatusItemButton.y);
				}
				if(!ReadOnly && !StatusItemActive)
					s_SelectedItem = std::max(-1, s_SelectedItem);
			}
		}
		if(HasTitle)
			DoStatusHeading("tclient-statusbar-codes-title", CodesTitle, Localize("Status Bar Codes"));
		if(HasCodes)
			RenderStatusBarCodes(Codes);
		LogTClientPerfStageEx("tclient_statusbar", "editor", ETClientSettingsPerfStage::STATIC_LAYER, EditorTimer.ElapsedMs());
	};
	const uint64_t StatusLayoutRevision = ((uint64_t)GameClient()->m_StatusBar.m_vpStatusItemTypes.size() << 32) ^
					      (uint64_t)GameClient()->m_StatusBar.m_StatusBarItems.size() ^
					      ((uint64_t)(s_SelectedItem + 2) << 16) ^ (uint64_t)(s_TypeSelectedOld + 2);
	const uint64_t CardRevision = StatusLayoutRevision;
	if(Pass == qm_card_catalog::ETClientCardPass::REVISION)
		return {0.0f, CardRevision};
	if(str_comp(pStableId, "deck:tclient-status-bar-settings") == 0)
	{
		const float SavedY = Content.y;
		RenderSettings(Content);
		return {Content.y - SavedY, CardRevision};
	}
	if(str_comp(pStableId, "deck:tclient-status-bar-preview") == 0)
	{
		const float SavedY = Content.y;
		RenderPreview(Content);
		return {Content.y - SavedY, CardRevision};
	}
	return {0.0f, CardRevision};
}
