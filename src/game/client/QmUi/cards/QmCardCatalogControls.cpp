#include "QmCardCatalog.h"

#include <base/math.h>
#include <base/perf_timer.h>
#include <base/system.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/shared/localization.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/QmScroll.h>
#include <game/client/QmUi/SettingsCardCollapseState.h>
#include <game/client/QmUi/SettingsCardContentBridge.h>
#include <game/client/QmUi/SettingsCardDeck.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsControlsHistory.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/SettingsRowReveal.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/binds.h>
#include <game/client/components/key_binder.h>
#include <game/client/components/menus.h>
#include <game/client/components/menus_settings_controls.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/ui.h>
#include <game/client/ui_scrollregion.h>
#include <game/localization.h>

#include <algorithm>
#include <functional>
#include <string>
#include <utility>
#include <vector>

using namespace FontIcons;

namespace
{
	constexpr float BIND_REVEAL_MARGIN = 10.0f;
}

void CMenusSettingsControls::SyncBindGroupExpanded(bool *pExpanded)
{
	const qm_card_collapse::CState &CollapseState = qm_card_collapse::CurrentState();
	for(int Index = 0; Index < (int)EBindOptionGroup::NUM; ++Index)
	{
		const EBindOptionGroup Group = static_cast<EBindOptionGroup>(Index);
		pExpanded[Index] = !CollapseState.IsCollapsed(BindGroupCardStableId(Group), Group == EBindOptionGroup::CUSTOM);
	}
}

const char *CMenusSettingsControls::BindGroupCardStableId(EBindOptionGroup Group)
{
	if(Group == EBindOptionGroup::VOTING)
		Group = EBindOptionGroup::MISCELLANEOUS;
	const int Index = std::clamp((int)Group, 0, (int)EBindOptionGroup::NUM - 1);
	return s_apBindGroupCardStableIds[Index];
}

void CMenusSettingsControls::DoSettingsControlsLabel(const char *pTextId, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &LabelProps) const
{
	GameClient()->m_Menus.DoSettingsLabel(CMenus::SETTINGS_CONTROLS, -1, pTextId, pRect, pText, Size, Align, LabelProps);
}

void CMenusSettingsControls::DoSettingsControlsMenuLabel(const char *pTextId, const CUIRect *pRect, const char *pText, float Size, int Align, const SLabelProperties &Props, int MaxWidth) const
{
	GameClient()->m_Menus.DoSettingsMenuLabel(CMenus::SETTINGS_CONTROLS, -1, -1, pTextId, pRect, pText, Size, Align, Props, MaxWidth);
}

int CMenusSettingsControls::DoSettingsControlsCheckBox(const void *pId, const char *pTextId, const char *pText, int Checked, const CUIRect *pRect, const bool ProcessInput) const
{
	return GameClient()->m_Menus.DoSettingsButton_CheckBox(CMenus::SETTINGS_CONTROLS, -1, -1, pId, pTextId, pText, Checked, pRect, SLabelProperties{}, ProcessInput);
}

bool CMenusSettingsControls::DoSettingsControlsNumericField(const char *pTextId, const void *pId, int *pOption, const CUIRect &Rect, const char *pLabel, int Min, int Max, const IScrollbarScale *pScale, unsigned Flags, const char *pSuffix)
{
	const float BodySize = m_CardMetrics.m_BodySize;
	ui_widget::SNumericFieldOptions Options;
	Options.m_pLabel = pLabel;
	Options.m_pSuffix = pSuffix;
	Options.m_pScale = pScale;
	Options.m_Flags = Flags;
	Options.m_FontSize = BodySize;
	Options.m_LabelAlign = TEXTALIGN_ML;
	Options.m_CommitPolicy = (Flags & CUi::SCROLLBAR_OPTION_DELAYUPDATE) != 0 ? ui_widget::EInputCommitPolicy::ON_RELEASE_OR_SUBMIT : ui_widget::EInputCommitPolicy::LIVE;
	if(GameClient()->m_Menus.PrepareSettingsNumericFieldLabel(CMenus::SETTINGS_CONTROLS, -1, -1, pTextId, Rect, pLabel, Flags, Options))
		return false;
	IUiContext Context = GameClient()->m_Menus.SettingsUiContext("settings_controls", BodySize / ui_token::font::BODY);
	return ui_widget::NumericField(Context, GameClient()->m_Menus.GetSettingsNumericFieldState(pId), pId, pOption, Min, Max, Rect, Options);
}

void CMenusSettingsControls::RenderSettingsBinds(EBindOptionGroup Group, CUIRect View, bool ReadOnly)
{
	CSettingsContentLayoutFlow Flow(View);
	if(Group == EBindOptionGroup::FAST_PRACTICE)
	{
		RenderFastPracticeSettings(Flow, ReadOnly);
		Flow.Space(ui_token::settings::SectionGap(m_CardMetrics.m_LineSpacing));
	}
	const bool Interactive = Flow.Input() && !ReadOnly && !Ui()->RenderOnly();
	auto &KeyBinder = GameClient()->m_KeyBinder;
	auto &Binds = GameClient()->m_Binds;
	auto &Tooltips = GameClient()->m_Tooltips;
	for(CBindOption &BindOption : m_vBindOptions)
	{
		if(BindOption.m_Group != Group && !(Group == EBindOptionGroup::MISCELLANEOUS && BindOption.m_Group == EBindOptionGroup::VOTING))
		{
			continue;
		}

		CUIRect KeyReaders;
		const size_t Bound = BindOption.m_vCurrentBinds.size();
		const bool Adding = KeyBinder.PendingFor(&BindOption.m_pEmptyBind->m_KeyReaderButton);
		const size_t Count = Bound + (Bound == 0 || Adding ? 1 : 0);
		const float Padding = 0.5f * ui_token::settings::RowGap(m_CardMetrics.m_LineSpacing);
		const float Height = m_CardMetrics.m_LineHeight * Count + ui_token::settings::RowGap(m_CardMetrics.m_LineSpacing) * (Count - 1) + 2.0f * Padding;
		char aRowId[64];
		str_format(aRowId, sizeof(aRowId), "controls-bind-%d", (int)(&BindOption - m_vBindOptions.data()));
		if(!Flow.Control(aRowId, Height, KeyReaders, ui_token::settings::RowGap(m_CardMetrics.m_LineSpacing)))
			continue;
		if(!ReadOnly && m_pCardScrollRegion != nullptr && !m_pCardScrollRegion->AddRect(KeyReaders) && !m_SearchMatchReveal)
		{
			continue;
		}
		DrawRoundedSurface(Ui(), KeyReaders, ColorRGBA(0.0f, 0.0f, 0.0f, 0.1f), ColorRGBA(), 5.0f);
		KeyReaders.Margin(Padding, &KeyReaders);

		CUIRect Label, AddButton;
		SplitSettingsControlRow(KeyReaders, m_CardMetrics, &Label, &KeyReaders);
		KeyReaders.VSplitLeft(m_CardMetrics.m_LineHeight, &AddButton, &KeyReaders);
		AddButton.HSplitTop(m_CardMetrics.m_LineHeight, &AddButton, nullptr);
		KeyReaders.VSplitLeft(Padding, nullptr, &KeyReaders);
		Label.HSplitTop(m_CardMetrics.m_LineHeight, &Label, nullptr);

		const auto SearchMatch = std::find(m_vSearchMatches.begin(), m_vSearchMatches.end(), &BindOption - m_vBindOptions.data());
		const bool SearchMatchSelected = SearchMatch != m_vSearchMatches.end() && m_CurrentSearchMatch == (int)(SearchMatch - m_vSearchMatches.begin());
		if(Interactive && m_pCardScrollRegion != nullptr && SearchMatchSelected && m_SearchMatchReveal)
		{
			m_SearchMatchReveal = false;
			CUIRect ScrollTarget;
			Label.HMargin(-BIND_REVEAL_MARGIN, &ScrollTarget);
			m_pCardScrollRegion->AddRect(ScrollTarget, true);
		}
		SLabelProperties LabelProps = {.m_MaxWidth = Label.w, .m_EllipsisAtEnd = BindOption.m_Group == EBindOptionGroup::CUSTOM, .m_MinimumFontSize = 9.0f};
		if(SearchMatchSelected)
		{
			LabelProps.SetColor(ColorRGBA(0.1f, 0.1f, 1.0f, 1.0f));
		}
		else if(SearchMatch != m_vSearchMatches.end())
		{
			LabelProps.SetColor(ColorRGBA(0.4f, 0.4f, 0.9f, 1.0f));
		}
		const char *pBindLabel = BindOption.m_Group == EBindOptionGroup::CUSTOM ? BindOption.m_Command.c_str() : Localize(BindOption.m_pLabel, BindOption.m_pLabelContext ? BindOption.m_pLabelContext : "");
		const char *pBindTextId = BindOption.m_Group == EBindOptionGroup::CUSTOM ? BindOption.m_Command.c_str() : BindOption.m_pLabel;
		std::string PresetCommand = BindOption.m_Command;
		if(BindOption.m_Group == EBindOptionGroup::COMMON)
		{
			const char *pEcho = nullptr;
			if(str_comp(BindOption.m_Command.c_str(), qm_bind_overview::PRESET_HDF_MODE) == 0)
				pEcho = Localize("HDF mode");
			else if(str_comp(BindOption.m_Command.c_str(), qm_bind_overview::PRESET_DF_MODE) == 0)
				pEcho = Localize("DF mode");
			else if(str_comp(BindOption.m_Command.c_str(), qm_bind_overview::PRESET_AIM_45) == 0)
				pEcho = Localize("You are using 45-degree aim");
			PresetCommand = qm_bind_overview::FormatPresetBindCommand(BindOption.m_Command.c_str(), g_Config.m_ClMouseMaxDistance, pEcho);
		}
		DoSettingsControlsLabel(pBindTextId, &Label, pBindLabel, m_CardMetrics.m_BodySize, TEXTALIGN_ML, LabelProps);
		if(BindOption.m_pDescription)
		{
			char aTip[768];
			str_format(aTip, sizeof(aTip), "%s\n%s", Localize(BindOption.m_pDescription), PresetCommand.c_str());
			Tooltips.DoToolTipForRect(&BindOption.m_TooltipButtonId, &Label, aTip);
		}
		else
			Tooltips.DoToolTipForRect(&BindOption.m_TooltipButtonId, &Label, PresetCommand.c_str());

		if(Ui()->DoButton_QmIcon(&BindOption.m_AddBindButtonContainer, EQmIcon::PLUS, FONT_ICON_PLUS, 0, &AddButton, BUTTONFLAG_LEFT) &&
			Interactive && !KeyBinder.HasPendingKeyReader())
		{
			KeyBinder.StartKeyReader(&BindOption.m_pEmptyBind->m_KeyReaderButton);
			if(m_pCardScrollRegion != nullptr)
			{
				CUIRect ScrollTarget = KeyReaders;
				ScrollTarget.y += Bound * (m_CardMetrics.m_LineHeight + m_CardMetrics.m_LineSpacing);
				ScrollTarget.h = m_CardMetrics.m_LineHeight;
				ScrollTarget.HMargin(-BIND_REVEAL_MARGIN, &ScrollTarget);
				m_pCardScrollRegion->AddRect(ScrollTarget, true);
			}
		}
		Tooltips.DoToolTipForRect(&BindOption.m_AddBindButtonContainer, &AddButton, Localize("Add"));

		for(size_t Index = 0; Index < Count; ++Index)
		{
			CBindSlotUiElement &CurrentBind = Index < Bound ? BindOption.m_vCurrentBinds[Index] : *BindOption.m_pEmptyBind;
			CUIRect KeyReader;
			KeyReaders.HSplitTop(m_CardMetrics.m_LineHeight, &KeyReader, &KeyReaders);
			KeyReaders.HSplitTop(m_CardMetrics.m_LineSpacing, nullptr, &KeyReaders);
			const CBindSlot Old = CurrentBind.m_Bind;
			const char *pCommand = Old == EMPTY_BIND_SLOT ? PresetCommand.c_str() : Binds.Get(Old);
			Tooltips.DoToolTipForRect(&CurrentBind.m_KeyReaderButton, &KeyReader, pCommand);
			const auto Result = KeyBinder.DoKeyReader(&CurrentBind.m_KeyReaderButton, &CurrentBind.m_KeyResetButton,
				&KeyReader, Old, false, m_CardMetrics.m_BodySize);
			if(!Interactive || Result.m_Aborted || Result.m_Bind == Old)
				continue;
			// 同一动作已占用的键可能附带另一套表情或提示，重复录入不能改写它。
			if(BindOption.GetBindSlotElement(Result.m_Bind) != BindOption.m_vCurrentBinds.end())
				continue;
			auto Edit = qm_controls_history::CEdit::RecordRebind(Binds.Storage(), Old, Result.m_Bind, PresetCommand.c_str(),
				[&](const char *pNewCommand) { return Binds.Rebind(Old, Result.m_Bind, pNewCommand); });
			std::move(Edit).Push(pBindLabel, Binds, g_Config);
		}
	}
}

void CMenusSettingsControls::RenderSettingsMouse(CUIRect View)
{
	CSettingsContentLayoutFlow Flow(View);
	CUIRect Button;
	if(Flow.Control("controls-ingame-mouse-sens-label", m_CardMetrics.m_LineHeight, Button))
		DoSettingsControlsNumericField("controls-ingame-mouse-sens-label", &g_Config.m_InpMousesens, &g_Config.m_InpMousesens, Button, Localize("Ingame mouse sens."), 1, 500, &CUi::ms_LogarithmicScrollbarScale);

	if(Flow.Control("controls-ingame-mouse-min-distance-label", m_CardMetrics.m_LineHeight, Button, ui_token::settings::RowGap(m_CardMetrics.m_LineSpacing)))
		DoSettingsControlsNumericField("controls-ingame-mouse-min-distance-label", &g_Config.m_ClMouseMinDistance, &g_Config.m_ClMouseMinDistance, Button, Localize("Minimum cursor distance"), 0, 5000);

	if(Flow.Control("controls-ingame-mouse-max-distance-label", m_CardMetrics.m_LineHeight, Button, ui_token::settings::RowGap(m_CardMetrics.m_LineSpacing)))
		DoSettingsControlsNumericField("controls-ingame-mouse-max-distance-label", &g_Config.m_ClMouseMaxDistance, &g_Config.m_ClMouseMaxDistance, Button, Localize("Maximum cursor distance"), 0, 5000);

	// 高分辨率下同样手感：最大光标距离按 1000 像素归一化。
	if(Flow.Control("controls-scale-mouse-distance", m_CardMetrics.m_LineHeight, Button, ui_token::settings::RowGap(m_CardMetrics.m_LineSpacing)))
	{
		if(DoSettingsControlsCheckBox(&g_Config.m_QmScaleMouseDistance, "controls-scale-mouse-distance", Localize("Scale cursor distance with resolution"), g_Config.m_QmScaleMouseDistance, &Button))
			g_Config.m_QmScaleMouseDistance ^= 1;
		GameClient()->m_Tooltips.DoToolTip(&g_Config.m_QmScaleMouseDistance, &Button, Localize("Keep the feeling of the maximum cursor distance independent of resolution"));
	}

	if(Flow.Control("controls-limit-mouse", m_CardMetrics.m_LineHeight, Button, ui_token::settings::RowGap(m_CardMetrics.m_LineSpacing)))
	{
		CUIRect Label, DropDown;
		SplitSettingsControlRow(Button, m_CardMetrics, &Label, &DropDown, ESettingsControlWidth::LONG_CHOICE);
		DoSettingsControlsMenuLabel("controls-limit-mouse", &Label, Localize("Limit cursor to game window"), m_CardMetrics.m_BodySize, TEXTALIGN_ML);
		const char *apModes[] = {Localize("No limit"), Localize("Keep inside game window"), Localize("Keep square inside game window")};
		static CUi::SDropDownState s_LimitMouseState;
		static CScrollRegion s_LimitMouseScroll;
		s_LimitMouseState.m_SelectionPopupContext.m_pScrollRegion = &s_LimitMouseScroll;
		const int Mode = std::clamp(g_Config.m_QmLimitMouseToScreen, 0, 2);
		const int NewMode = GameClient()->m_Menus.DoSettingsDropDown(&DropDown, Mode, apModes, 3, s_LimitMouseState, {}, &g_Config.m_QmLimitMouseToScreen, nullptr, &Button);
		if(NewMode != Mode)
			g_Config.m_QmLimitMouseToScreen = NewMode;
	}

	if(Flow.Control("controls-ui-mouse-sens-label", m_CardMetrics.m_LineHeight, Button, ui_token::settings::RowGap(m_CardMetrics.m_LineSpacing)))
		DoSettingsControlsNumericField("controls-ui-mouse-sens-label", &g_Config.m_UiMousesens, &g_Config.m_UiMousesens, Button, Localize("UI mouse sens."), 1, 500, &CUi::ms_LogarithmicScrollbarScale);

	if(Flow.Control("tclient-cursor-scale", m_CardMetrics.m_LineHeight, Button, ui_token::settings::RowGap(m_CardMetrics.m_LineSpacing)))
		DoSettingsControlsNumericField("tclient-cursor-scale", &g_Config.m_QmCursorScale, &g_Config.m_QmCursorScale, Button, Localize("Ingame cursor scale"), 0, 500, &CUi::ms_LinearScrollbarScale, 0, "%");
	if(Flow.Control("tclient-cursor-rotation", m_CardMetrics.m_LineHeight, Button, ui_token::settings::RowGap(m_CardMetrics.m_LineSpacing)))
		DoSettingsControlsNumericField("tclient-cursor-rotation", &g_Config.m_QmCursorRotation, &g_Config.m_QmCursorRotation, Button, Localize("Ingame cursor rotation"), -720, 720, &CUi::ms_LinearScrollbarScale, 0, "deg/s");
}

void CMenusSettingsControls::RenderMobileSpectator(CUIRect View, const bool ReadOnly)
{
	CSettingsContentLayoutFlow Flow(View);
	CUIRect Button;
	if(!Flow.Control("controls-mobile-spectator-mode", m_CardMetrics.m_LineHeight, Button))
		return;
	if(DoSettingsControlsCheckBox(&g_Config.m_QmMobileSpectatorMode, "controls-mobile-spectator-mode", Localize("Treat this device as a spectator client"), g_Config.m_QmMobileSpectatorMode, &Button, !ReadOnly))
	{
		g_Config.m_QmMobileSpectatorMode ^= 1;
		// 热切换：立刻清掉触控与自动进观战的重试状态，下一帧按新值接管。
		GameClient()->m_QmMobileSpectator.OnReset();
	}
}

void CMenusSettingsControls::RenderSettingsJoystick(CUIRect View, bool ReadOnly)
{
	CSettingsContentLayoutFlow Flow(View);
	CUIRect Button;
	const bool HasToggle = Flow.Control("controls-enable-controller", m_CardMetrics.m_LineHeight, Button, ui_token::settings::RowGap(m_CardMetrics.m_LineSpacing));
	if(HasToggle && DoSettingsControlsCheckBox(&g_Config.m_InpControllerEnable, "controls-enable-controller", Localize("Enable controller"), g_Config.m_InpControllerEnable, &Button))
	{
		g_Config.m_InpControllerEnable ^= 1;
	}
	const auto DeviceRows = SettingsDependentRows::Reveal("controller", &GameClient()->m_Menus, Flow, g_Config.m_InpControllerEnable);
	if(!DeviceRows)
	{
		return;
	}

	const int NumJoysticks = Input()->NumJoysticks();
	if(NumJoysticks > 0 && Input()->GetActiveJoystick() != nullptr)
	{
		// show joystick device selection if more than one available or just the joystick name if there is only one
		{
			CUIRect JoystickDropDown;
			if(Flow.Control("controls-device", m_CardMetrics.m_LineHeight, JoystickDropDown, ui_token::settings::RowGap(m_CardMetrics.m_LineSpacing)))
			{
				if(NumJoysticks > 1)
				{
					std::vector<std::string> vJoystickNames;
					std::vector<const char *> vpJoystickNames;
					vJoystickNames.resize(NumJoysticks);
					vpJoystickNames.resize(NumJoysticks);

					for(int i = 0; i < NumJoysticks; ++i)
					{
						char aJoystickName[256];
						str_format(aJoystickName, sizeof(aJoystickName), "%s %d: %s", Localize("Controller"), i, Input()->GetJoystick(i)->GetName());
						vJoystickNames[i] = aJoystickName;
						vpJoystickNames[i] = vJoystickNames[i].c_str();
					}

					const int CurrentJoystick = Input()->GetActiveJoystick()->GetIndex();
					CUi::SDropDownProperties JoystickDropDownProps;
					JoystickDropDownProps.m_pPopupViewport = Ui()->OutermostClipArea();
					const int NewJoystick = GameClient()->m_Menus.DoSettingsDropDown(&JoystickDropDown, CurrentJoystick, vpJoystickNames.data(), vpJoystickNames.size(), m_JoystickDropDownState, JoystickDropDownProps, g_Config.m_InpControllerGUID);
					if(NewJoystick != CurrentJoystick)
					{
						Input()->SetActiveJoystick(NewJoystick);
					}
				}
				else
				{
					char aBuf[256];
					str_format(aBuf, sizeof(aBuf), "%s 0: %s", Localize("Controller"), Input()->GetJoystick(0)->GetName());
					DoSettingsControlsLabel("controls-controller-device-label", &JoystickDropDown, aBuf, m_CardMetrics.m_BodySize, TEXTALIGN_ML);
				}
			}
		}

		CUIRect ModeRow;
		if(Flow.Control("controls-mode", m_CardMetrics.m_LineHeight, ModeRow, ui_token::settings::RowGap(m_CardMetrics.m_LineSpacing)))
			GameClient()->m_Menus.DoSettingsLine_RadioMenu(CMenus::SETTINGS_CONTROLS, -1, -1, ModeRow, "controls-ingame-controller-mode-label", Localize("Ingame controller mode"),
				m_vJoystickIngameModeButtonContainers,
				{"controls-ingame-controller-mode-relative", "controls-ingame-controller-mode-absolute"},
				{Localize("Relative", "Ingame controller mode"), Localize("Absolute", "Ingame controller mode")},
				{0, 1},
				g_Config.m_InpControllerAbsolute,
				ResolveSettingsContentMetrics(View.w));

		if(const auto RelativeRows = SettingsDependentRows::Reveal("relative-sensitivity", &GameClient()->m_Menus, Flow, !g_Config.m_InpControllerAbsolute))
		{
			if(Flow.Control("controls-ingame-controller-sens-label", m_CardMetrics.m_LineHeight, Button, ui_token::settings::RowGap(m_CardMetrics.m_LineSpacing)))
				DoSettingsControlsNumericField("controls-ingame-controller-sens-label", &g_Config.m_InpControllerSens, &g_Config.m_InpControllerSens, Button, Localize("Ingame controller sens."), 1, 500,
					&CUi::ms_LogarithmicScrollbarScale, CUi::SCROLLBAR_OPTION_NOCLAMPVALUE);
		}

		if(Flow.Control("controls-ui-controller-sens-label", m_CardMetrics.m_LineHeight, Button, ui_token::settings::RowGap(m_CardMetrics.m_LineSpacing)))
			DoSettingsControlsNumericField("controls-ui-controller-sens-label", &g_Config.m_UiControllerSens, &g_Config.m_UiControllerSens, Button, Localize("UI controller sens."), 1, 500,
				&CUi::ms_LogarithmicScrollbarScale, CUi::SCROLLBAR_OPTION_NOCLAMPVALUE);

		if(Flow.Control("controls-controller-jitter-tolerance-label", m_CardMetrics.m_LineHeight, Button, ui_token::settings::RowGap(m_CardMetrics.m_LineSpacing)))
			DoSettingsControlsNumericField("controls-controller-jitter-tolerance-label", &g_Config.m_InpControllerTolerance, &g_Config.m_InpControllerTolerance, Button, Localize("Controller jitter tolerance"), 0, 50);

		CUIRect AxisPicker;
		if(Flow.Control("controls-axis-picker", ResolveSettingsControllerAxisPickerHeight(Input()->GetActiveJoystick()->GetNumAxes(), NUM_JOYSTICK_AXES, m_CardMetrics.m_LineHeight, m_CardMetrics.m_LineSpacing), AxisPicker, ui_token::settings::RowGap(m_CardMetrics.m_LineSpacing)) && (ReadOnly || m_pCardScrollRegion == nullptr || m_pCardScrollRegion->AddRect(AxisPicker)))
		{
			DrawRoundedSurface(Ui(), AxisPicker, ColorRGBA(0.0f, 0.0f, 0.0f, 0.1f), ColorRGBA(), 5.0f);
			RenderJoystickAxisPicker(AxisPicker, ReadOnly);
		}
	}
	else
	{
		Flow.Text("controls-no-controller", Localize("No controller found. Plug in a controller."), 0.0f, m_CardMetrics.m_BodySize, 0.0f, [this](const char *pText, float Width, float FontSize) { return TextRender()->TextBoundingBox(FontSize, pText, -1, Width).m_H + FontSize * 0.25f; }, [this](const CUIRect &Row, const char *pText) { CUIRect LabelRect = Row; DoSettingsControlsLabel("controls-no-controller-label", &LabelRect, pText, m_CardMetrics.m_BodySize, TEXTALIGN_ML); }, m_CardMetrics.m_LineHeight);
	}
}

void CMenusSettingsControls::RenderJoystickAxisPicker(CUIRect View, bool ReadOnly)
{
	const float AxisWidth = 0.2f * View.w;
	const float StatusWidth = 0.4f * View.w;
	const float AimBindWidth = 90.0f;
	const float SpacingV = (View.w - AxisWidth - StatusWidth - AimBindWidth) / 2.0f;

	CUIRect Row, Axis, Status, AimBind;
	View.HSplitTop(m_CardMetrics.m_LineSpacing, nullptr, &View);
	ConsumeSettingsControlRow(View, m_CardMetrics, &Row);
	Row.VSplitLeft(AxisWidth, &Axis, &Row);
	Row.VSplitLeft(SpacingV, nullptr, &Row);
	Row.VSplitLeft(StatusWidth, &Status, &Row);
	Row.VSplitLeft(SpacingV, nullptr, &Row);
	Row.VSplitLeft(AimBindWidth, &AimBind, &Row);

	DoSettingsControlsLabel("controls-axis-header", &Axis, Localize("Axis"), m_CardMetrics.m_BodySize, TEXTALIGN_MC);
	DoSettingsControlsLabel("controls-axis-status-header", &Status, Localize("Status"), m_CardMetrics.m_BodySize, TEXTALIGN_MC);
	DoSettingsControlsLabel("controls-axis-aim-bind-header", &AimBind, Localize("Aim bind"), m_CardMetrics.m_BodySize, TEXTALIGN_MC);

	IInput::IJoystick *pJoystick = Input()->GetActiveJoystick();
	for(int i = 0; i < std::min<int>(pJoystick->GetNumAxes(), NUM_JOYSTICK_AXES); i++)
	{
		View.HSplitTop(m_CardMetrics.m_LineSpacing, nullptr, &View);
		ConsumeSettingsControlRow(View, m_CardMetrics, &Row);
		if(!ReadOnly && m_pCardScrollRegion != nullptr && !m_pCardScrollRegion->AddRect(Row))
		{
			continue;
		}
		DrawRoundedSurface(Ui(), Row, ColorRGBA(0.0f, 0.0f, 0.0f, 0.1f), ColorRGBA(), 5.0f);
		Row.VSplitLeft(AxisWidth, &Axis, &Row);
		Row.VSplitLeft(SpacingV, nullptr, &Row);
		Row.VSplitLeft(StatusWidth, &Status, &Row);
		Row.VSplitLeft(SpacingV, nullptr, &Row);
		Row.VSplitLeft(AimBindWidth, &AimBind, &Row);

		const bool Active = g_Config.m_InpControllerX == i || g_Config.m_InpControllerY == i;

		// Axis label
		char aLabel[16];
		str_format(aLabel, sizeof(aLabel), "%d", i + 1);
		char aLabelId[32];
		str_format(aLabelId, sizeof(aLabelId), "controls-axis-%d-label", i + 1);
		SLabelProperties LabelProps;
		if(!Active)
		{
			LabelProps.SetColor(ColorRGBA(0.7f, 0.7f, 0.7f, 1.0f));
		}
		DoSettingsControlsLabel(aLabelId, &Axis, aLabel, m_CardMetrics.m_BodySize, TEXTALIGN_MC, LabelProps);

		// Axis status
		Status.HMargin(7.0f, &Status);
		RenderJoystickBar(&Status, (pJoystick->GetAxisValue(i) + 1.0f) / 2.0f, g_Config.m_InpControllerTolerance / 50.0f, Active);

		// Bind to X/Y
		CUIRect AimBindX, AimBindY;
		AimBind.VSplitMid(&AimBindX, &AimBindY);
		Ui()->DoConfigTooltip(&m_aaJoystickAxisCheckboxIds[i][0], &AimBindX, &g_Config.m_InpControllerX);
		Ui()->DoConfigTooltip(&m_aaJoystickAxisCheckboxIds[i][1], &AimBindY, &g_Config.m_InpControllerY);
		if(GameClient()->m_Menus.DoButton_CheckBox(&m_aaJoystickAxisCheckboxIds[i][0], "X", g_Config.m_InpControllerX == i, &AimBindX, m_CardMetrics.m_BodySize))
		{
			if(g_Config.m_InpControllerY == i)
				g_Config.m_InpControllerY = g_Config.m_InpControllerX;
			g_Config.m_InpControllerX = i;
		}
		if(GameClient()->m_Menus.DoButton_CheckBox(&m_aaJoystickAxisCheckboxIds[i][1], "Y", g_Config.m_InpControllerY == i, &AimBindY, m_CardMetrics.m_BodySize))
		{
			if(g_Config.m_InpControllerX == i)
				g_Config.m_InpControllerX = g_Config.m_InpControllerY;
			g_Config.m_InpControllerY = i;
		}
	}
}

void CMenusSettingsControls::RenderJoystickBar(const CUIRect *pRect, float Current, float Tolerance, bool Active)
{
	CUIRect Handle;
	pRect->VSplitLeft(pRect->h, &Handle, nullptr); // Slider size
	Handle.x += (pRect->w - Handle.w) * Current;

	pRect->Draw(ColorRGBA(1.0f, 1.0f, 1.0f, Active ? 0.25f : 0.125f), IGraphics::CORNER_ALL, pRect->h / 2.0f);

	CUIRect ToleranceArea = *pRect;
	ToleranceArea.w *= Tolerance;
	ToleranceArea.x += (pRect->w - ToleranceArea.w) / 2.0f;
	const ColorRGBA ToleranceColor = Active ? ColorRGBA(0.8f, 0.35f, 0.35f, 1.0f) : ColorRGBA(0.7f, 0.5f, 0.5f, 1.0f);
	ToleranceArea.Draw(ToleranceColor, IGraphics::CORNER_ALL, ToleranceArea.h / 2.0f);

	const ColorRGBA SliderColor = Active ? ColorRGBA(0.95f, 0.95f, 0.95f, 1.0f) : ColorRGBA(0.8f, 0.8f, 0.8f, 1.0f);
	Handle.Draw(SliderColor, IGraphics::CORNER_ALL, Handle.h / 2.0f);
}

void CMenusSettingsControls::PrepareSettingsCards(const SSettingsContentMetrics &Metrics, bool ReadOnly, CScrollRegion *pScrollRegion)
{
	m_CardMetrics = Metrics;
	m_pCardScrollRegion = pScrollRegion;
	SyncBindGroupExpanded(m_aBindGroupExpanded);
	// 卡片仍会刷新交互来源，设备选择器消失时要单独撤销旧选择。
	auto &DropDown = m_JoystickDropDownState;
	if(!ReadOnly && (DropDown.m_DropDownState.IsOpen() || DropDown.m_SelectionPopupContext.m_SelectionIndex >= 0) &&
		(!g_Config.m_InpControllerEnable || Input()->NumJoysticks() < 2 || Input()->GetActiveJoystick() == nullptr))
	{
		Ui()->ClosePopupMenu(&DropDown.m_SelectionPopupContext, false, false);
		DropDown.m_DropDownState.Reset();
		DropDown.m_SelectionPopupContext.Reset();
	}
	if(!ReadOnly && (m_BindOptionsDirty || m_BindOptionsRevision != GameClient()->m_Binds.Revision()))
	{
		UpdateBindOptions();
		m_BindOptionsDirty = false;
		m_BindOptionsRevision = GameClient()->m_Binds.Revision();
	}
}

uint64_t CMenusSettingsControls::SettingsCardsRevision(bool ReadOnly) const
{
	uint64_t CardLayoutRevision = str_quickhash("controls");
	CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ (ReadOnly ? 1u : 0u);
	CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ m_BindLayoutRevision;
	CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ str_quickhash(m_FilterInput.GetString());
	CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ (uint64_t)m_vSearchMatches.size();
	CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ (uint64_t)(g_Config.m_InpControllerEnable != 0);
	CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ (uint64_t)(g_Config.m_InpControllerAbsolute != 0);
	const int NumJoysticks = Input()->NumJoysticks();
	CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ (uint64_t)std::max(0, NumJoysticks);
	if(NumJoysticks > 0)
	{
		const IInput::IJoystick *pActiveJoystick = Input()->GetActiveJoystick();
		if(pActiveJoystick != nullptr)
		{
			CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ (uint64_t)std::max(0, pActiveJoystick->GetIndex());
			CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ (uint64_t)std::max(0, pActiveJoystick->GetNumAxes());
		}
	}
	const bool HasControllerJoystick = NumJoysticks > 0 && Input()->GetActiveJoystick() != nullptr;

	CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ (uint64_t)HasControllerJoystick;
	for(bool Expanded : m_aBindGroupExpanded)
		CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ (Expanded ? 1u : 0u);
	const bool HasCustomBinds = std::any_of(m_vBindOptions.begin(), m_vBindOptions.end(), [](const CBindOption &Option) { return Option.m_Group == EBindOptionGroup::CUSTOM; });
	CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ (HasCustomBinds ? 1u : 0u);

	return CardLayoutRevision;
}

bool CMenusSettingsControls::BuildSettingsCard(const qm_card_catalog::SQmCardBuildContext &Ctx, const char *pStableId, SSettingsCardDefinition &Out)
{
	const auto *pDefault = qm_card_registry::FindByStableId(pStableId);
	if(pDefault == nullptr)
		return false;
	const bool ReadOnly = Ctx.m_ReadOnly;
	Out = {};
	Out.m_Spec = {pDefault->m_pStableId, Localize(pDefault->m_pTitle), qm_card_registry::ResolveLocalizedDescription(*pDefault)};
	Out.m_MeasureRevision = SettingsCardsRevision(ReadOnly);
	const auto UseDeclared = [&] {
		const auto Render = Out.m_Render;
		Out.m_RenderMeasured = [Render](CUIRect &Rect) { Render(Rect); };
		qm_settings_content::UseDeclaredContent(Out, Ui(), TextRender());
	};
	if(str_comp(pStableId, "qm:mobile_spectator_mode") == 0)
	{
		Out.m_Render = [this, ReadOnly](CUIRect Rect) { RenderMobileSpectator(Rect, ReadOnly); };
		UseDeclared();
		return true;
	}
	if(str_comp(pStableId, "deck:controls-mouse") == 0)
	{
		Out.m_Render = [this](CUIRect Rect) { RenderSettingsMouse(Rect); };
		UseDeclared();
		return true;
	}
	if(str_comp(pStableId, "deck:controls-controller") == 0)
	{
		Out.m_Render = [this, ReadOnly](CUIRect Rect) { RenderSettingsJoystick(Rect, ReadOnly); };
		Out.m_HasPendingPreLayoutInput = [this] { return m_JoystickDropDownState.m_SelectionPopupContext.m_SelectionIndex >= 0; };
		UseDeclared();
		return true;
	}
	for(int GroupIndex = 0; GroupIndex < (int)EBindOptionGroup::NUM; ++GroupIndex)
	{
		const EBindOptionGroup Group = static_cast<EBindOptionGroup>(GroupIndex);
		if(Group == EBindOptionGroup::VOTING || str_comp(pStableId, BindGroupCardStableId(Group)) != 0)
			continue;

		Out.m_Render = [this, Group, ReadOnly](CUIRect Rect) { RenderSettingsBinds(Group, Rect, ReadOnly); };
		Out.m_RenderWhenClipped = true;
		Out.m_IsCollapsed = [this, Group] { return !m_aBindGroupExpanded[(int)Group]; };
		if(Group == EBindOptionGroup::CUSTOM)
			Out.m_IsVisible = [this] { return std::any_of(m_vBindOptions.begin(), m_vBindOptions.end(), [](const CBindOption &Option) { return Option.m_Group == EBindOptionGroup::CUSTOM; }); };
		Out.m_PreLayoutHeaderInput = [this, Group](const SSettingsCardFrame &Frame, bool Collapsed) {
			const int Index = (int)Group;
			if(!Ui()->DoButtonLogic(&m_aBindGroupExpandButtons[Index], Collapsed, &Frame.m_HandleRect, BUTTONFLAG_LEFT))
				return false;
			if(!qm_card_collapse::SetCollapsed(BindGroupCardStableId(Group), m_aBindGroupExpanded[Index]))
				return false;
			m_aBindGroupExpanded[Index] = !m_aBindGroupExpanded[Index];
			return true;
		};
		Out.m_HeaderAction = [this, CardCtx = Ctx.m_UiContext, Group](const SSettingsCardFrame &Frame, bool Collapsed) {
			// 折叠动画的节点键必须按分组区分：这一页有 MOVEMENT/WEAPON/CUSTOM 等多张卡，
			// 共用空 id 会让所有箭头共享同一条进度，展开一张时其余一起转。
			RenderSettingsCardCollapseButton(CardCtx, Frame.m_HandleRect, Collapsed, 1.0f, &m_aBindGroupExpandButtons[static_cast<int>(Group)]);
		};
		UseDeclared();
		return true;
	}
	return false;
}

namespace qm_card_catalog
{
	uint64_t QmCardRenderHook::PrepareControlsCards(CMenus *pMenus, float ContentWidth, bool ReadOnly, CScrollRegion *pScrollRegion)
	{
		auto &Controls = pMenus->m_MenusSettingsControls;
		Controls.PrepareSettingsCards(ResolveSettingsContentMetrics(ContentWidth), ReadOnly, pScrollRegion);
		return Controls.SettingsCardsRevision(ReadOnly);
	}

	bool QmCardRenderHook::BuildControlsCard(const SQmCardBuildContext &Ctx, const char *pStableId, SSettingsCardDefinition &Out)
	{
		if(Ctx.m_pMenus == nullptr)
			return false;
		auto &Controls = Ctx.m_pMenus->m_MenusSettingsControls;
		Controls.PrepareSettingsCards(Ctx.m_Metrics, Ctx.m_ReadOnly, Ctx.m_pScrollRegion);
		return Controls.BuildSettingsCard(Ctx, pStableId, Out);
	}
}
