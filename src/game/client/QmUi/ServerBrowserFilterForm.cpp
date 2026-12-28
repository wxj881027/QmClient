/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "QmEntryListEditor.h"
#include "QmToast.h"
#include "SecondaryPanel.h"
#include "ServerBrowserFilterLayout.h"
#include "SettingsCard.h"
#include "SettingsPageLayout.h"
#include "UiButtons.h"
#include "UiForms.h"

#include <engine/client.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/components/countryflags.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/browser_filter.h>
#include <game/client/components/qmclient/browser_filter_presets.h>
#include <game/client/components/qmclient/browser_status_layout.h>
#include <game/client/components/qmclient/map_vote_difficulty.h>
#include <game/client/gameclient.h>
#include <game/client/lineinput.h>
#include <game/client/ui.h>
#include <game/client/ui_listbox.h>
#include <game/localization.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace
{
	using QmServerFilter::SServerBrowserFilterPreset;

	std::vector<SServerBrowserFilterPreset> s_vUserFilterPresets;
	SServerBrowserFilterPreset s_DefaultFilterPreset = QmServerFilter::MakeDefaultPreset();
	char s_aFilterPresetJson[sizeof(g_Config.m_QmServerFilterPresets)] = {};
	bool s_FilterPresetJsonLoaded = false;
	bool s_FilterPresetsExpanded = false;
	bool s_EditingFilterPreset = false;
	bool s_FocusFilterPresetName = false;
	CLineInputBuffered<QmServerFilter::MAX_PRESET_NAME_LENGTH + 1> s_FilterPresetNameInput;
	CButtonContainer s_PresetCollapseButton;
	CButtonContainer s_SavePresetButton;
	CButtonContainer s_ResetPresetButton;
	CButtonContainer s_AddPresetButton;
	CButtonContainer s_ConfirmPresetButton;
	CButtonContainer s_CancelPresetButton;

	bool SyncFilterPresetsFromConfig()
	{
		if(s_FilterPresetJsonLoaded && str_comp(s_aFilterPresetJson, g_Config.m_QmServerFilterPresets) == 0)
			return false;
		QmServerFilter::DeserializePresets(g_Config.m_QmServerFilterPresets, s_DefaultFilterPreset, s_vUserFilterPresets);
		str_copy(s_aFilterPresetJson, g_Config.m_QmServerFilterPresets);
		s_FilterPresetJsonLoaded = true;
		return true;
	}

	bool SaveFilterPresetsToConfig()
	{
		std::string Json;
		if(!QmServerFilter::SerializePresets(s_DefaultFilterPreset, s_vUserFilterPresets, Json))
			return false;
		if(Json.size() >= sizeof(g_Config.m_QmServerFilterPresets))
			return false;
		str_copy(g_Config.m_QmServerFilterPresets, Json.c_str());
		str_copy(s_aFilterPresetJson, Json.c_str());
		s_FilterPresetJsonLoaded = true;
		return true;
	}

	void NotifyPresetSaveFailed()
	{
		qm_ui::Toast(EQmToastKind::FAILED, Localize("Could not save preset. Filter text is invalid or preset storage is full."));
	}

	bool HasUserFilterPresetName(const char *pName)
	{
		for(const auto &Preset : s_vUserFilterPresets)
		{
			if(str_comp_nocase(Preset.m_Name.c_str(), pName) == 0)
				return true;
		}
		return false;
	}

	const char *FilterPresetNameError(const char *pName)
	{
		if(pName == nullptr || pName[0] == '\0')
			return Localize("Enter a preset name");
		if(str_comp_nocase(pName, Localize("Default preset")) == 0 || HasUserFilterPresetName(pName))
			return Localize("A preset with this name already exists");
		if((int)s_vUserFilterPresets.size() >= QmServerFilter::MAX_PRESET_COUNT)
			return Localize("Preset limit reached");
		if(!QmServerFilter::ValidPresetName(pName))
			return Localize("Enter a preset name");
		return nullptr;
	}
}

void CMenus::RenderServerbrowserFilterPresets(CUIRect &View)
{
	SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(Ui()->Screen()->w);
	Metrics.m_LineHeight = ui_token::server_filter::LINE_HEIGHT;
	Metrics.m_BodySize = ui_token::server_filter::BODY_FONT_SIZE * CUi::ms_FontmodHeight;
	Metrics.m_LineSpacing = ui_token::server_filter::LINE_SPACING;
	Metrics.m_InputHeight = ui_token::server_filter::CONTROL_HEIGHT;
	Metrics.m_SectionGap = ui_token::server_filter::SECTION_GAP;

	if(SyncFilterPresetsFromConfig())
	{
		m_ServerFilterSelectedPreset = 0;
		if(!QmServerFilter::PresetMatchesConfig(s_DefaultFilterPreset, g_Config))
		{
			for(size_t Index = 0; Index < s_vUserFilterPresets.size(); ++Index)
			{
				if(QmServerFilter::PresetMatchesConfig(s_vUserFilterPresets[Index], g_Config))
				{
					m_ServerFilterSelectedPreset = (int)Index + 1;
					break;
				}
			}
		}
	}
	const int NumPresets = 1 + (int)s_vUserFilterPresets.size();
	if(m_ServerFilterSelectedPreset < 0 || m_ServerFilterSelectedPreset >= NumPresets)
		m_ServerFilterSelectedPreset = 0;

	const int64_t PresetNow = time_get();
	const int64_t PresetFreq = std::max<int64_t>(1, time_freq());
	const float PresetTarget = s_FilterPresetsExpanded ? 1.0f : 0.0f;
	static SLocalEasedProgress s_PresetExpandProgress;
	static bool s_PresetExpandInitialized = false;
	static qm_entry_list_editor::SState s_PresetListState;
	if(!s_PresetExpandInitialized)
	{
		s_PresetExpandProgress.SnapTo(PresetTarget);
		s_PresetExpandInitialized = true;
	}
	if(!Ui()->RenderOnly() && !Ui()->MeasurementOnly() && s_PresetExpandProgress.m_To != PresetTarget)
		s_PresetExpandProgress.Retarget(PresetTarget, PresetNow, PresetFreq);
	float ExpandT = g_Config.m_QmUiMotionLevel > 0 && !Ui()->MeasurementOnly() ? s_PresetExpandProgress.Current(PresetNow, PresetFreq) : PresetTarget;

	const float IconSize = Metrics.m_InputHeight;
	const float IconGap = ui_token::spacing::XS;
	CUIRect Header;
	View.HSplitTop(IconSize, &Header, &View);

	const auto HeaderAction = [&](CButtonContainer *pButton, EQmIcon Icon, const char *pFallbackIcon, const CUIRect &Rect, const bool Enabled, const char *pTooltip) {
		const ColorRGBA PreviousTextColor = TextRender()->GetTextColor();
		TextRender()->TextColor(ui_token::color::TEXT_PRIMARY);
		const bool Clicked = ui_widget::DoIconButton(SettingsUiContext("server_browser_filter_presets"), pButton, Icon, pFallbackIcon, 0, Rect, BUTTONFLAG_LEFT,
					     IGraphics::CORNER_ALL, Enabled, std::nullopt, true, nullptr, nullptr, Rect.h * 0.5f) != 0;
		TextRender()->TextColor(PreviousTextColor);
		if(pTooltip != nullptr)
			GameClient()->m_Tooltips.DoToolTipForRectDelayed(pButton, &Rect, pTooltip);
		return Enabled && Clicked;
	};

	CUIRect AddRect, ResetRect, SaveRect, CollapseRect, TitleRect = Header;
	TitleRect.VSplitLeft(IconSize, &CollapseRect, &TitleRect);
	TitleRect.VSplitLeft(IconGap, nullptr, &TitleRect);
	TitleRect.VSplitRight(IconSize, &TitleRect, &AddRect);
	TitleRect.VSplitRight(IconGap, &TitleRect, nullptr);
	TitleRect.VSplitRight(IconSize, &TitleRect, &ResetRect);
	TitleRect.VSplitRight(IconGap, &TitleRect, nullptr);
	TitleRect.VSplitRight(IconSize, &TitleRect, &SaveRect);
	TitleRect.VSplitRight(IconGap, &TitleRect, nullptr);
	TitleRect.w = std::max(0.0f, TitleRect.w);

	const char *pPresetTitle = Localize("Filter presets");
	SLabelProperties TitleProps;
	TitleProps.m_MaxWidth = std::max(1.0f, TitleRect.w);
	TitleProps.m_EnableWidthCheck = false;
	TitleProps.m_EllipsisAtEnd = true;
	TitleProps.SetColor(ui_token::color::TEXT_PRIMARY);
	Ui()->DoLabel(&TitleRect, pPresetTitle, Metrics.m_BodySize, TEXTALIGN_ML, TitleProps);
	static int s_PresetTitleTooltipId;
	GameClient()->m_Tooltips.DoToolTipForRect(&s_PresetTitleTooltipId, &TitleRect, pPresetTitle);

	IUiContext CollapseCtx = ui_widget::ControlContext(Ui());
	CollapseCtx.m_pTooltips = &GameClient()->m_Tooltips;
	RenderSettingsCardCollapseButton(CollapseCtx, CollapseRect, !s_FilterPresetsExpanded, 1.0f, &s_PresetCollapseButton);
	if(Ui()->DoButtonLogic(&s_PresetCollapseButton, 0, &CollapseRect, BUTTONFLAG_LEFT))
	{
		s_FilterPresetsExpanded = !s_FilterPresetsExpanded;
		if(!s_FilterPresetsExpanded && s_EditingFilterPreset)
		{
			s_EditingFilterPreset = false;
			Ui()->ReleaseActiveTextInput(&s_FilterPresetNameInput);
		}
	}

	const SServerBrowserFilterPreset *pSelectedPreset = m_ServerFilterSelectedPreset == 0 ? &s_DefaultFilterPreset :
							    (m_ServerFilterSelectedPreset >= 1 && m_ServerFilterSelectedPreset <= (int)s_vUserFilterPresets.size()) ?
												&s_vUserFilterPresets[m_ServerFilterSelectedPreset - 1] :
												nullptr;
	const bool CanSavePreset = !s_EditingFilterPreset && pSelectedPreset != nullptr && !QmServerFilter::PresetMatchesConfig(*pSelectedPreset, g_Config);
	const bool CanAddPreset = !s_EditingFilterPreset && (int)s_vUserFilterPresets.size() < QmServerFilter::MAX_PRESET_COUNT;
	const char *pAddTooltip = (int)s_vUserFilterPresets.size() >= QmServerFilter::MAX_PRESET_COUNT ? Localize("Preset limit reached") : Localize("Create preset");
	const bool SaveClicked = HeaderAction(&s_SavePresetButton, EQmIcon::CHECK, FontIcons::FONT_ICON_CHECK, SaveRect, CanSavePreset, Localize("Save changes back to this preset"));
	const bool ResetClicked = HeaderAction(&s_ResetPresetButton, EQmIcon::ARROW_ROTATE_LEFT, FontIcons::FONT_ICON_ARROW_ROTATE_LEFT, ResetRect, !s_EditingFilterPreset, Localize("Reset filter"));
	const bool AddClicked = HeaderAction(&s_AddPresetButton, EQmIcon::PLUS, FontIcons::FONT_ICON_PLUS, AddRect, CanAddPreset, pAddTooltip);

	if(SaveClicked && pSelectedPreset != nullptr)
	{
		SServerBrowserFilterPreset Captured = QmServerFilter::CaptureFromConfig(g_Config);
		bool Saved = false;
		if(QmServerFilter::ValidPresetLengths(Captured))
		{
			if(m_ServerFilterSelectedPreset == 0)
			{
				SServerBrowserFilterPreset Old = s_DefaultFilterPreset;
				Captured.m_Name.clear();
				Captured.m_Builtin = true;
				s_DefaultFilterPreset = std::move(Captured);
				Saved = SaveFilterPresetsToConfig();
				if(!Saved)
					s_DefaultFilterPreset = std::move(Old);
			}
			else
			{
				const int UserIndex = m_ServerFilterSelectedPreset - 1;
				SServerBrowserFilterPreset Old = s_vUserFilterPresets[UserIndex];
				Captured.m_Name = Old.m_Name;
				Captured.m_Builtin = false;
				s_vUserFilterPresets[UserIndex] = std::move(Captured);
				Saved = SaveFilterPresetsToConfig();
				if(!Saved)
					s_vUserFilterPresets[UserIndex] = std::move(Old);
			}
		}
		if(!Saved)
			NotifyPresetSaveFailed();
	}
	if(ResetClicked)
	{
		ResetServerbrowserFilters();
		s_PresetListState.ScrollToSelected();
	}
	if(AddClicked)
	{
		s_EditingFilterPreset = true;
		s_FocusFilterPresetName = true;
		s_FilterPresetsExpanded = true;
		s_PresetExpandProgress.SnapTo(1.0f);
		ExpandT = 1.0f;
		s_FilterPresetNameInput.Set("");
	}

	View.HSplitTop(ui_token::spacing::XS, nullptr, &View);
	{
		CUIRect Divider;
		View.HSplitTop(ui_token::server_filter::DIVIDER_HEIGHT, &Divider, &View);
		ui_widget::DrawFadeDivider(Ui(), Divider);
	}
	View.HSplitTop(ui_token::spacing::XS, nullptr, &View);

	const float PresetRowHeight = Metrics.m_InputHeight + ui_token::spacing::XS;
	const qm_entry_list_editor::SMetrics PresetMetrics{
		.m_UiScale = 1.0f,
		.m_HeaderHeight = 0.0f,
		.m_RowHeight = PresetRowHeight,
		.m_BodySize = Metrics.m_BodySize,
		.m_SmallSize = Metrics.m_SmallSize,
		.m_HeaderGap = 0.0f,
	};
	qm_entry_list_editor::SOptions PresetOptions;
	PresetOptions.m_ShowHeader = false;
	PresetOptions.m_MaxVisibleRows = ui_token::list::DEFAULT_MAX_VISIBLE_ROWS;
	PresetOptions.m_AllowAdd = false;
	PresetOptions.m_AllowDelete = true;
	PresetOptions.m_AlwaysShowDelete = true;
	PresetOptions.m_pDeleteTooltip = Localize("Delete this preset");

	static std::vector<std::string> s_vPresetLabels;
	static std::vector<qm_entry_list_editor::SItem> s_vPresetItems;
	s_vPresetLabels.resize(NumPresets);
	s_vPresetItems.clear();
	s_vPresetItems.reserve(NumPresets);
	s_vPresetLabels[0] = Localize("Default preset");
	s_vPresetItems.push_back({s_vPresetLabels[0].c_str(), nullptr, false});
	for(size_t Index = 0; Index < s_vUserFilterPresets.size(); ++Index)
	{
		s_vPresetLabels[Index + 1] = s_vUserFilterPresets[Index].m_Name;
		s_vPresetItems.push_back({s_vPresetLabels[Index + 1].c_str(), nullptr, true});
	}
	const float PresetListHeight = qm_entry_list_editor::ResolveHeight(PresetMetrics, NumPresets, PresetOptions);
	const float EditorHeight = s_EditingFilterPreset ? Metrics.m_InputHeight : 0.0f;
	const float BodyHeight = PresetListHeight + (s_EditingFilterPreset ? ui_token::spacing::XS + EditorHeight : 0.0f);
	const float AnimatedBodyHeight = BodyHeight * ExpandT;
	const float BodyTop = View.y;
	View.HSplitTop(AnimatedBodyHeight, nullptr, &View);
	if(ExpandT > 0.001f)
	{
		CUIRect VisibleBody{View.x, BodyTop, View.w, AnimatedBodyHeight};
		CUIRect BodyContent{View.x, BodyTop, View.w, BodyHeight};
		// 仅展开/收起动画中裁剪；静止展开交给外层滚动容器裁剪，避免焦点描边和按钮边缘被内层矩形切掉。
		const bool AnimatedClip = ExpandT < 0.999f || s_EditingFilterPreset && BodyHeight > AnimatedBodyHeight + 0.01f;
		if(AnimatedClip)
			Ui()->ClipEnable(&VisibleBody);
		CUiScopedPointerInputSuppression InputSuppression(Ui(), AnimatedClip);

		CUIRect PresetListView;
		BodyContent.HSplitTop(PresetListHeight, &PresetListView, &BodyContent);
		s_PresetListState.m_List.SetWheelOwnerPriority(EUiWheelOwnerPriority::COMPOSITE_CONTROL);
		const bool ListEnabled = ExpandT >= 0.999f && !s_EditingFilterPreset;
		const qm_entry_list_editor::SResult Result = qm_entry_list_editor::Do(SettingsUiContext("server_browser_filter_presets"),
			s_PresetListState, PresetListView, PresetMetrics, "", s_vPresetItems, m_ServerFilterSelectedPreset, ListEnabled, PresetOptions);

		if(Result.m_Delete >= 1 && Result.m_Delete <= (int)s_vUserFilterPresets.size())
		{
			const int DeleteIndex = Result.m_Delete;
			const int OldSelected = m_ServerFilterSelectedPreset;
			const std::vector<SServerBrowserFilterPreset> vOldPresets = s_vUserFilterPresets;
			s_vUserFilterPresets.erase(s_vUserFilterPresets.begin() + (DeleteIndex - 1));
			if(!SaveFilterPresetsToConfig())
			{
				s_vUserFilterPresets = vOldPresets;
				NotifyPresetSaveFailed();
			}
			else
			{
				if(OldSelected == DeleteIndex)
				{
					ResetServerbrowserFilters();
				}
				else if(OldSelected > DeleteIndex)
					--m_ServerFilterSelectedPreset;
				s_PresetListState.ScrollToSelected();
			}
		}
		else if(Result.m_ItemClicked && Result.m_Selected >= 0 && Result.m_Selected < 1 + (int)s_vUserFilterPresets.size())
		{
			m_ServerFilterSelectedPreset = Result.m_Selected;
			if(m_ServerFilterSelectedPreset == 0)
			{
				ResetServerbrowserFilters();
			}
			else
			{
				const bool WasIndicatingFinished = g_Config.m_BrIndicateFinished != 0;
				QmServerFilter::ApplyToConfig(s_vUserFilterPresets[m_ServerFilterSelectedPreset - 1], g_Config);
				SyncServerBrowserSearchInputs();
				if(WasIndicatingFinished != (g_Config.m_BrIndicateFinished != 0))
					ServerBrowser()->Refresh(ServerBrowser()->GetCurrentType());
				Client()->ServerBrowserUpdate();
			}
		}

		if(s_EditingFilterPreset)
		{
			BodyContent.HSplitTop(ui_token::spacing::XS, nullptr, &BodyContent);
			CUIRect ActionRow;
			BodyContent.HSplitTop(EditorHeight, &ActionRow, &BodyContent);
			// 给输入框的聚焦描边/光晕留出裁剪余量，避免贴着滚动容器左缘被切平。
			const float FocusAllowance = std::min(ui_token::glow::FOCUS_CLIP_ALLOWANCE, ActionRow.w * 0.25f);
			ActionRow.x += FocusAllowance;
			ActionRow.w = std::max(0.0f, ActionRow.w - 2.0f * FocusAllowance);
			const SSettingsInputActionsLayout Actions = ResolveSettingsInputActionsLayout(ActionRow, 2, Metrics);
			if(s_FocusFilterPresetName && !Ui()->RenderOnly() && !Ui()->MeasurementOnly() && !Ui()->IsPopupOpen())
			{
				Ui()->SetActiveItem(&s_FilterPresetNameInput);
				s_FilterPresetNameInput.Activate(EInputPriority::UI);
				s_FilterPresetNameInput.SelectAll();
				s_FocusFilterPresetName = false;
			}
			ui_widget::SInputFieldOptions NameOptions;
			NameOptions.m_pPlaceholder = Localize("New preset name");
			NameOptions.m_FontSize = Metrics.m_BodySize;
			// 回车由本行统一提交，避免输入框释放焦点后再次消费同一个回车。
			NameOptions.m_ReleaseFocusOnEnter = false;
			ui_widget::InputField(ui_widget::ControlContext(Ui()), &s_FilterPresetNameInput, Actions.m_Input, NameOptions);
			const char *pError = FilterPresetNameError(s_FilterPresetNameInput.GetString());
			const CUIRect &ConfirmRect = Actions.m_Actions.m_aButtons[0];
			const CUIRect &CancelRect = Actions.m_Actions.m_aButtons[1];
			const bool ConfirmClicked = Ui()->DoButton_QmIcon(&s_ConfirmPresetButton, EQmIcon::CHECK, FontIcons::FONT_ICON_CHECK, 0, &ConfirmRect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, pError == nullptr) != 0;
			bool Confirm = pError == nullptr && ConfirmClicked;
			if(s_FilterPresetNameInput.IsActive() && Ui()->ConsumeHotkey(CUi::HOTKEY_ENTER))
				Confirm = pError == nullptr;
			const bool Cancel = Ui()->DoButton_QmIcon(&s_CancelPresetButton, EQmIcon::CLOSE, FontIcons::FONT_ICON_XMARK, 0, &CancelRect, BUTTONFLAG_LEFT);
			if(pError != nullptr)
				GameClient()->m_Tooltips.DoToolTip(&s_FilterPresetNameInput, &Actions.m_Input, pError);
			GameClient()->m_Tooltips.DoToolTip(&s_ConfirmPresetButton, &ConfirmRect, pError != nullptr ? pError : Localize("Create preset"));
			GameClient()->m_Tooltips.DoToolTip(&s_CancelPresetButton, &CancelRect, Localize("Cancel"));
			if(Confirm)
			{
				SServerBrowserFilterPreset NewPreset = QmServerFilter::CaptureFromConfig(g_Config, s_FilterPresetNameInput.GetString());
				if(QmServerFilter::ValidPresetLengths(NewPreset))
				{
					s_vUserFilterPresets.push_back(NewPreset);
					if(SaveFilterPresetsToConfig())
					{
						m_ServerFilterSelectedPreset = (int)s_vUserFilterPresets.size();
						s_EditingFilterPreset = false;
						Ui()->ReleaseActiveTextInput(&s_FilterPresetNameInput);
						s_PresetListState.ScrollToSelected();
					}
					else
					{
						s_vUserFilterPresets.pop_back();
						NotifyPresetSaveFailed();
					}
				}
				else
					NotifyPresetSaveFailed();
			}
			else if(Cancel)
			{
				s_EditingFilterPreset = false;
				Ui()->ReleaseActiveTextInput(&s_FilterPresetNameInput);
			}
		}
		if(AnimatedClip)
			Ui()->ClipDisable();
	}
}

void CMenus::RenderServerbrowserFilterForm(CUIRect &View)
{
	SSettingsContentMetrics Metrics = ResolveSettingsContentMetrics(Ui()->Screen()->w);
	// 字号、行高、组间距与胶囊度量统一来自 ui_token::server_filter，
	// 面板里不再出现 18 / 14 / 3 / 6 / 24 / 26 这类字面量。
	Metrics.m_LineHeight = ui_token::server_filter::LINE_HEIGHT;
	Metrics.m_BodySize = ui_token::server_filter::BODY_FONT_SIZE * CUi::ms_FontmodHeight;
	Metrics.m_LineSpacing = ui_token::server_filter::LINE_SPACING;
	Metrics.m_InputHeight = ui_token::server_filter::CONTROL_HEIGHT;
	Metrics.m_SectionGap = ui_token::server_filter::SECTION_GAP;
	const auto LabelHeight = [&](const char *pText, float Size) {
		return std::max(Size, TextRender()->TextBoundingBox(Size, pText, -1, std::max(1.0f, View.w)).m_H);
	};
	// 标签只负责分组，不再和内容抢注意力：标题用主文本色 + 略大字号，小节标题降一档用次文本色。
	const auto DrawLabel = [&](const char *pText, float Size, const ColorRGBA &Color) {
		CUIRect Label;
		View.HSplitTop(LabelHeight(pText, Size), &Label, &View);
		SLabelProperties Props;
		Props.m_MaxWidth = Label.w;
		Props.m_EnableWidthCheck = false;
		Props.m_MinimumFontSize = std::min(Size, Metrics.m_BodySize);
		Props.SetColor(Color);
		Ui()->DoLabel(&Label, pText, Size, TEXTALIGN_ML, Props);
	};
	// 组间距必须明显大于组内间距（内容行 4px），否则整页读起来是同一层信息。
	// 分割线两端渐隐、不拉满宽：贴在标题下面就成下划线，所以线本身要离开标题一行。
	const auto DrawFadeDivider = [&]() {
		CUIRect Line;
		View.HSplitTop(ui_token::server_filter::DIVIDER_HEIGHT, &Line, &View);
		const float Inset = std::min(Line.w * ui_token::server_filter::DIVIDER_INSET_RATIO, ui_token::server_filter::DIVIDER_INSET_MAX);
		CUIRect Bar{Line.x + Inset, Line.y + 0.5f, std::max(0.0f, Line.w - 2.0f * Inset), ui_token::server_filter::DIVIDER_THICKNESS};
		const ColorRGBA Peak = ui_token::color::TEXT_SECONDARY.WithAlpha(0.18f);
		const ColorRGBA Edge = Peak.WithAlpha(0.0f);
		const float Half = Bar.w * 0.5f;
		Graphics()->DrawRect4(Bar.x, Bar.y, Half, Bar.h, Edge, Peak, Edge, Peak, IGraphics::CORNER_NONE, 0.0f);
		Graphics()->DrawRect4(Bar.x + Half, Bar.y, Bar.w - Half, Bar.h, Peak, Edge, Peak, Edge, IGraphics::CORNER_NONE, 0.0f);
	};
	const auto DrawSection = [&](const char *pText) {
		View.HSplitTop(ui_token::spacing::MD, nullptr, &View);
		DrawLabel(pText, Metrics.m_BodySize * ui_token::server_filter::SECTION_TITLE_SCALE, ui_token::color::TEXT_PRIMARY);
		View.HSplitTop(ui_token::spacing::XS, nullptr, &View);
		DrawFadeDivider();
		View.HSplitTop(ui_token::spacing::XS, nullptr, &View);
	};
	// 小节标题用于模式里的 DDmaX （比组间距小、比行间距大），让「子类」读起来属于上一组。
	const auto DrawSubsection = [&](const char *pText) {
		View.HSplitTop(ui_token::spacing::SM, nullptr, &View);
		DrawLabel(pText, Metrics.m_BodySize, ui_token::color::TEXT_SECONDARY);
		View.HSplitTop(ui_token::spacing::XS, nullptr, &View);
	};
	// 左键包含 / 右键排除：同一颗三态胶囊贯穿所有布尔、星级与类别筛选项。
	{
		char aCommonFiltersTitle[256];
		str_format(aCommonFiltersTitle, sizeof(aCommonFiltersTitle), "%s · %s", Localize("Common filters"), Localize("Left click to include, right click to exclude"));
		DrawSection(aCommonFiltersTitle);
	}
	{
		int *aValues[] = {&g_Config.m_BrFilterEmpty, &g_Config.m_BrFilterFull, &g_Config.m_BrFilterFriends, &g_Config.m_BrFilterPw, &g_Config.m_BrFilterLogin};
		const int aBoolIndices[] = {QmServerFilter::BOOL_HAS_PLAYERS, QmServerFilter::BOOL_NOT_FULL, QmServerFilter::BOOL_HAS_FRIENDS, QmServerFilter::BOOL_NO_PASSWORD, QmServerFilter::BOOL_NO_LOGIN};
		const char *apLabels[] = {Localize("Has people playing"), Localize("Server not full"), Localize("Show friends only"), Localize("No password"), Localize("No login required")};
		static int s_aQuickChipIds[6];
		const IUiContext ChipContext = SettingsUiContext("server_browser_filter_quick_toggle");
		const SQmBrowserChipGrid Chips = QmBrowserChipGrid(View, 6, ui_token::server_filter::CHIP_LABEL_MIN_WIDTH,
			ui_token::server_filter::CONTROL_HEIGHT, ui_token::server_filter::CHIP_GAP);
		bool Changed = false;
		for(int Index = 0; Index < 5 && Index < Chips.m_Count; ++Index)
		{
			const int State = QmServerFilter::ResolveTriState(*aValues[Index] != 0, g_Config.m_QmMapBrowserFilterExcludeMask, aBoolIndices[Index]);
			const auto Action = ui_widget::TriStateFilterChip(ChipContext, &s_aQuickChipIds[Index], Chips.m_aRects[Index], apLabels[Index],
				State == QmServerFilter::TRI_INCLUDE, State == QmServerFilter::TRI_EXCLUDE, true, Metrics.m_BodySize);
			if(Action != ui_widget::ETriStateChipAction::NONE)
			{
				bool Included = *aValues[Index] != 0;
				QmServerFilter::ApplyTriState(Included, g_Config.m_QmMapBrowserFilterExcludeMask, aBoolIndices[Index],
					QmServerFilter::NextTriState(State, Action == ui_widget::ETriStateChipAction::SECONDARY));
				*aValues[Index] = Included ? 1 : 0;
				Changed = true;
			}
		}
		if(Chips.m_Count > 5 && ui_widget::FilterChip(ChipContext, &s_aQuickChipIds[5], Chips.m_aRects[5], Localize("Only show favorite maps"),
						g_Config.m_QmMapBrowserFavoriteOnly != 0, true, Metrics.m_BodySize))
		{
			g_Config.m_QmMapBrowserFavoriteOnly = g_Config.m_QmMapBrowserFavoriteOnly != 0 ? 0 : 1;
			Changed = true;
		}
		View.HSplitTop(Chips.m_ContentHeight, nullptr, &View);
		if(Changed)
			Client()->ServerBrowserUpdate();
	}

	// 按地址筛选列表。注意与底部「服务器地址」输入框区分：那个是要连接的地址，这个只过滤列表，
	// 不复用 m_UiServerAddress；它是引擎里 m_BrFilterServerAddress 的唯一入口。
	{
		View.HSplitTop(ui_token::spacing::XS, nullptr, &View);
		CUIRect Input;
		View.HSplitTop(Metrics.m_InputHeight, &Input, &View);
		if(m_ServerBrowserAddressFilterInput.GetString() == nullptr)
			m_ServerBrowserAddressFilterInput.SetBuffer(g_Config.m_BrFilterServerAddress, sizeof(g_Config.m_BrFilterServerAddress));
		CLineInput &AddressFilterInput = m_ServerBrowserAddressFilterInput;
		ui_widget::SInputFieldOptions AddressFilterOptions;
		AddressFilterOptions.m_FontSize = Metrics.m_BodySize;
		AddressFilterOptions.m_Clearable = true;
		AddressFilterOptions.m_pPlaceholder = Localize("Server address filter");
		if(ui_widget::InputField(SettingsUiContext("server_browser_filter_address"), &AddressFilterInput, Input, AddressFilterOptions).m_Changed)
			Client()->ServerBrowserUpdate();
		GameClient()->m_Tooltips.DoToolTip(&AddressFilterInput, &Input,
			Localize("Filter by address; partial match supported. e.g. 127.0.0.1:8303"));
	}

	DrawSection(Localize("Player count"));
	{
		// 「0 玩家」与底部快捷筛选共用同一份配置：右侧面板也要能设置只看空服。
		char aEmptyOnlyLabel[32];
		str_format(aEmptyOnlyLabel, sizeof(aEmptyOnlyLabel), "0 %s", Localize("Players"));
		static int s_aPlayerCountChipIds[3];
		const IUiContext ChipContext = SettingsUiContext("server_browser_filter_player_count");
		const SQmBrowserChipGrid Chips = QmBrowserChipGrid(View, 3, ui_token::server_filter::CHIP_LABEL_MIN_WIDTH,
			ui_token::server_filter::CONTROL_HEIGHT, ui_token::server_filter::CHIP_GAP);
		int *pPlainValues[] = {&g_Config.m_BrFilterSpectators, &g_Config.m_BrFilterConnectingPlayers};
		const char *pLabels[] = {Localize("Count players only"), Localize("Filter connecting players"), aEmptyOnlyLabel};
		bool EmptyOnlyChanged = false;
		for(int Index = 0; Index < Chips.m_Count && Index < 2; ++Index)
		{
			if(ui_widget::FilterChip(ChipContext, &s_aPlayerCountChipIds[Index], Chips.m_aRects[Index], pLabels[Index], *pPlainValues[Index] != 0, true, Metrics.m_BodySize))
				*pPlainValues[Index] ^= 1;
		}
		if(Chips.m_Count > 2)
		{
			const int State = QmServerFilter::ResolveTriState(g_Config.m_QmMapBrowserEmptyOnly != 0, g_Config.m_QmMapBrowserFilterExcludeMask, QmServerFilter::BOOL_EMPTY_ONLY);
			const auto Action = ui_widget::TriStateFilterChip(ChipContext, &s_aPlayerCountChipIds[2], Chips.m_aRects[2], pLabels[2],
				State == QmServerFilter::TRI_INCLUDE, State == QmServerFilter::TRI_EXCLUDE, true, Metrics.m_BodySize);
			if(Action != ui_widget::ETriStateChipAction::NONE)
			{
				bool Included = g_Config.m_QmMapBrowserEmptyOnly != 0;
				QmServerFilter::ApplyTriState(Included, g_Config.m_QmMapBrowserFilterExcludeMask, QmServerFilter::BOOL_EMPTY_ONLY,
					QmServerFilter::NextTriState(State, Action == ui_widget::ETriStateChipAction::SECONDARY));
				g_Config.m_QmMapBrowserEmptyOnly = Included ? 1 : 0;
				EmptyOnlyChanged = true;
			}
		}
		if(EmptyOnlyChanged)
			Client()->ServerBrowserUpdate();
		View.HSplitTop(Chips.m_ContentHeight, nullptr, &View);
	}

	if(ServerBrowser()->CommunityCache().AnyRanksAvailable())
	{
		DrawSection(Localize("Map progress"));
		const bool WasIndicatingFinished = g_Config.m_BrIndicateFinished != 0;
		if(WasIndicatingFinished)
		{
			const IUiContext ChipContext = SettingsUiContext("server_browser_filter_quick_toggle");
			const SQmBrowserChipGrid Chips = QmBrowserChipGrid(View, 2, ui_token::server_filter::CHIP_LABEL_MIN_WIDTH,
				ui_token::server_filter::CONTROL_HEIGHT, ui_token::server_filter::CHIP_GAP);
			static int s_aProgressChipIds[2];
			if(ui_widget::FilterChip(ChipContext, &s_aProgressChipIds[0], Chips.m_aRects[0], Localize("Indicate map finish"), g_Config.m_BrIndicateFinished != 0, true, Metrics.m_BodySize))
				g_Config.m_BrIndicateFinished = 0;
			const int State = QmServerFilter::ResolveTriState(g_Config.m_BrFilterUnfinishedMap != 0, g_Config.m_QmMapBrowserFilterExcludeMask, QmServerFilter::BOOL_UNFINISHED);
			const auto Action = ui_widget::TriStateFilterChip(ChipContext, &s_aProgressChipIds[1], Chips.m_aRects[1], Localize("Unfinished map"),
				State == QmServerFilter::TRI_INCLUDE, State == QmServerFilter::TRI_EXCLUDE, true, Metrics.m_BodySize);
			if(Action != ui_widget::ETriStateChipAction::NONE)
			{
				bool Included = g_Config.m_BrFilterUnfinishedMap != 0;
				QmServerFilter::ApplyTriState(Included, g_Config.m_QmMapBrowserFilterExcludeMask, QmServerFilter::BOOL_UNFINISHED,
					QmServerFilter::NextTriState(State, Action == ui_widget::ETriStateChipAction::SECONDARY));
				g_Config.m_BrFilterUnfinishedMap = Included ? 1 : 0;
			}
			View.HSplitTop(Chips.m_ContentHeight, nullptr, &View);
		}
		else
		{
			const IUiContext ChipContext = SettingsUiContext("server_browser_filter_quick_toggle");
			const SQmBrowserChipGrid Chips = QmBrowserChipGrid(View, 1, ui_token::server_filter::CHIP_LABEL_MIN_WIDTH,
				ui_token::server_filter::CONTROL_HEIGHT, ui_token::server_filter::CHIP_GAP);
			static int s_aProgressChipId;
			if(ui_widget::FilterChip(ChipContext, &s_aProgressChipId, Chips.m_aRects[0], Localize("Indicate map finish"), false, true, Metrics.m_BodySize))
				g_Config.m_BrIndicateFinished = 1;
			View.HSplitTop(Chips.m_ContentHeight, nullptr, &View);
		}
		if(!g_Config.m_BrIndicateFinished)
		{
			const bool ProgressFilterActive = g_Config.m_BrFilterUnfinishedMap != 0 ||
							  (g_Config.m_QmMapBrowserFilterExcludeMask & (1 << QmServerFilter::BOOL_UNFINISHED)) != 0;
			g_Config.m_BrFilterUnfinishedMap = 0;
			g_Config.m_QmMapBrowserFilterExcludeMask &= ~(1 << QmServerFilter::BOOL_UNFINISHED);
			if(ProgressFilterActive)
				Client()->ServerBrowserUpdate();
		}
		if(WasIndicatingFinished != (g_Config.m_BrIndicateFinished != 0))
			ServerBrowser()->Refresh(ServerBrowser()->GetCurrentType());
	}

	// 星级与类别写入同一份浏览器筛选，与底部快捷条共用状态：任一入口改动另一处立即同步。
	DrawSection(Localize("Difficulty"));
	{
		static int s_aStarChipIds[6];
		const IUiContext ChipContext = SettingsUiContext("server_browser_filter_stars");
		const SQmBrowserChipGrid Chips = QmBrowserChipGrid(View, 6, ui_token::server_filter::CHIP_STAR_MIN_WIDTH, ui_token::server_filter::CONTROL_HEIGHT, ui_token::server_filter::CHIP_GAP);
		int StarMask = g_Config.m_QmMapBrowserStarMask;
		int StarExcludeMask = g_Config.m_QmMapBrowserStarExcludeMask;
		bool StarMaskChanged = false;
		if(ui_widget::FilterChip(ChipContext, &s_aStarChipIds[0], Chips.m_aRects[0], Localize("All"), StarMask == 0 && StarExcludeMask == 0, true, Metrics.m_BodySize))
		{
			StarMask = 0;
			StarExcludeMask = 0;
			StarMaskChanged = true;
		}
		for(int Star = 1; Star <= 5; ++Star)
		{
			char aLabel[16];
			str_format(aLabel, sizeof(aLabel), "%d★", Star);
			const bool Included = QmMapVotes::MapBrowserStarSelected(StarMask, Star);
			const bool Excluded = QmMapVotes::MapBrowserStarSelected(StarExcludeMask, Star);
			const auto Action = ui_widget::TriStateFilterChip(ChipContext, &s_aStarChipIds[Star], Chips.m_aRects[Star], aLabel, Included, Excluded, true, Metrics.m_BodySize);
			if(Action != ui_widget::ETriStateChipAction::NONE)
			{
				const int State = Excluded ? QmServerFilter::TRI_EXCLUDE : Included ? QmServerFilter::TRI_INCLUDE :
												      QmServerFilter::TRI_OFF;
				const int NewState = QmServerFilter::NextTriState(State, Action == ui_widget::ETriStateChipAction::SECONDARY);
				const int Bit = 1 << Star;
				StarMask = NewState == QmServerFilter::TRI_INCLUDE ? (StarMask | Bit) : (StarMask & ~Bit);
				StarExcludeMask = NewState == QmServerFilter::TRI_EXCLUDE ? (StarExcludeMask | Bit) : (StarExcludeMask & ~Bit);
				StarMaskChanged = true;
			}
		}
		if(StarMaskChanged)
		{
			g_Config.m_QmMapBrowserStarMask = StarMask;
			g_Config.m_QmMapBrowserStarExcludeMask = StarExcludeMask;
			Client()->ServerBrowserUpdate();
		}
		View.HSplitTop(Chips.m_ContentHeight, nullptr, &View);
	}

	DrawSection(Localize("Types"));
	{
		// 常用类别为普通模式，标签走翻译；DDmaX 族单独成小节，见下方。
		static const char *const s_apCategoryKeys[] = {"Novice", "Moderate", "Brutal", "Insane", "Dummy", "Solo", "Oldschool", "Event", "Fun", "Race"};
		// DDmaX 的四个子系列名是专有名，不参与翻译：「Next」这类键会命中别的界面文案（下一个）。
		static const char *const s_apDdmxKeys[] = {"DDmaX Easy", "DDmaX Next", "DDmaX Pro", "DDmaX Nut"};
		static const char *const s_apDdmxLabels[] = {"Easy", "Next", "Pro", "Nut"};
		// Axiom Gores 自有难度档位（极限/训练/模组），单独成小节。
		static const char *const s_apGoresKeys[] = {"Extreme", "Train", "Mod"};
		constexpr int NumCategories = (int)(sizeof(s_apCategoryKeys) / sizeof(s_apCategoryKeys[0]));
		constexpr int NumDdmx = (int)(sizeof(s_apDdmxKeys) / sizeof(s_apDdmxKeys[0]));
		constexpr int NumGores = (int)(sizeof(s_apGoresKeys) / sizeof(s_apGoresKeys[0]));
		static int s_aCategoryChipIds[NumCategories + NumDdmx + NumGores];
		const IUiContext ChipContext = SettingsUiContext("server_browser_filter_categories");
		int CategoryMask = g_Config.m_QmMapBrowserCategoryMask;
		int CategoryExcludeMask = g_Config.m_QmMapBrowserCategoryExcludeMask;
		bool CategoryMaskChanged = false;
		const auto DrawChipGroup = [&](const char *const *ppKeys, const char *const *ppLabels, int Count, int IdOffset, bool Translate, const char *pContext = "") {
			// 分类两两成对（Novice/Moderate、Brutal/Insane…）时四格一行正好排出两对，
			// 五格一行会把族内配对拆开，反而更难扫。
			const SQmBrowserChipGrid Chips = QmBrowserChipGrid(View, Count, ui_token::server_filter::CHIP_LABEL_MIN_WIDTH, ui_token::server_filter::CONTROL_HEIGHT, ui_token::server_filter::CHIP_GAP, ui_token::server_filter::CHIP_LABEL_PER_ROW);
			for(int Index = 0; Index < Chips.m_Count; ++Index)
			{
				const int Bit = QmMapVotes::MapBrowserCategoryBit(ppKeys[Index]);
				const bool Included = QmMapVotes::MapBrowserCategorySelected(CategoryMask, Bit);
				const bool Excluded = QmMapVotes::MapBrowserCategorySelected(CategoryExcludeMask, Bit);
				const auto Action = ui_widget::TriStateFilterChip(ChipContext, &s_aCategoryChipIds[IdOffset + Index], Chips.m_aRects[Index],
					Translate ? Localize(ppLabels[Index], pContext) : ppLabels[Index], Included, Excluded, true, Metrics.m_BodySize);
				if(Action != ui_widget::ETriStateChipAction::NONE)
				{
					const int State = Excluded ? QmServerFilter::TRI_EXCLUDE : Included ? QmServerFilter::TRI_INCLUDE :
													      QmServerFilter::TRI_OFF;
					const int NewState = QmServerFilter::NextTriState(State, Action == ui_widget::ETriStateChipAction::SECONDARY);
					// 直接按目标状态写位，避免在包含与排除之间切换时残留旧位。
					if(Bit >= 0 && Bit < QmMapVotes::MAP_BROWSER_CATEGORY_COUNT)
					{
						const int BitValue = 1 << Bit;
						CategoryMask = NewState == QmServerFilter::TRI_INCLUDE ? (CategoryMask | BitValue) : (CategoryMask & ~BitValue);
						CategoryExcludeMask = NewState == QmServerFilter::TRI_EXCLUDE ? (CategoryExcludeMask | BitValue) : (CategoryExcludeMask & ~BitValue);
						CategoryMaskChanged = true;
					}
				}
			}
			View.HSplitTop(Chips.m_ContentHeight, nullptr, &View);
		};
		DrawChipGroup(s_apCategoryKeys, s_apCategoryKeys, NumCategories, 0, true);
		// DDmaX 子系列：中文族名「古典」后面保留规范英文族名，既不再误用「经典」，
		// 也避免只剩「古典」时和工坊的 Classic 变体混淆。非中文语言族名本身
		// 就是 DDmaX，不再重复成「DDmaX · DDmaX」。
		const char *pDdmxFamily = Localize("DDmaX");
		char aDdmxTitle[64];
		if(str_comp(pDdmxFamily, "DDmaX") == 0)
		{
			DrawSubsection(pDdmxFamily);
		}
		else
		{
			str_format(aDdmxTitle, sizeof(aDdmxTitle), "%s · DDmaX", pDdmxFamily);
			DrawSubsection(aDdmxTitle);
		}
		DrawChipGroup(s_apDdmxKeys, s_apDdmxLabels, NumDdmx, NumCategories, false);
		// Gores 小节：标题沿用产品里已有的「Gores」译名，胶囊走 Axiom 难度上下文翻译。
		DrawSubsection(Localize("Gores"));
		DrawChipGroup(s_apGoresKeys, s_apGoresKeys, NumGores, NumCategories + NumDdmx, true, "Axiom map difficulty");
		if(CategoryMaskChanged)
		{
			g_Config.m_QmMapBrowserCategoryMask = CategoryMask;
			g_Config.m_QmMapBrowserCategoryExcludeMask = CategoryExcludeMask;
			Client()->ServerBrowserUpdate();
		}
	}
}
