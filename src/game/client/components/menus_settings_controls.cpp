/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "menus_settings_controls.h"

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
#include <game/client/QmUi/SettingsCardDeck.h>
#include <game/client/QmUi/SettingsControlsHistory.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiNavigation.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/QmUi/cards/QmCardCatalog.h>
#include <game/client/components/binds.h>
#include <game/client/components/key_binder.h>
#include <game/client/components/menus.h>
#include <game/client/components/qmclient/perf_logging.h>
#include <game/client/components/tclient/bindwheel.h>
#include <game/client/gameclient.h>
#include <game/client/qm_icon.h>
#include <game/client/ui.h>
#include <game/client/ui_scrollregion.h>
#include <game/localization.h>

#include <algorithm>
#include <functional>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

using namespace FontIcons;

namespace
{
	void LogControlsPerfStage(IClient *pClient, const char *pStage, double DurationMs, bool Force = false, const char *pExtra = nullptr)
	{
		QmPerfLogStage("perf/menu", pStage, DurationMs, Force, pClient, nullptr, nullptr, pExtra);
	}

}

bool CBindSlotUiElement::operator<(const CBindSlotUiElement &Other) const
{
	return (m_Bind.m_ModifierMask != Other.m_Bind.m_ModifierMask) ? (m_Bind.m_ModifierMask < Other.m_Bind.m_ModifierMask) : (m_Bind.m_Key < Other.m_Bind.m_Key);
}

std::vector<CBindSlotUiElement>::iterator CBindOption::GetBindSlotElement(const CBindSlot &BindSlot)
{
	return std::find_if(m_vCurrentBinds.begin(), m_vCurrentBinds.end(), [&](const CBindSlotUiElement &BindSlotUiElement) {
		return BindSlotUiElement.m_Bind == BindSlot;
	});
}

const char *CBindOption::LabelText() const
{
	if(!m_LabelOverride.empty())
		return Localize(m_LabelOverride.c_str(), m_pLabelContext ? m_pLabelContext : "");
	if(m_Group == EBindOptionGroup::CUSTOM)
		return m_Command.c_str();
	return m_pLabel != nullptr ? Localize(m_pLabel, m_pLabelContext ? m_pLabelContext : "") : "";
}

bool CBindOption::MatchesSearch(const char *pSearch) const
{
	return str_utf8_find_nocase(LabelText(), pSearch) != nullptr ||
	       str_utf8_find_nocase(m_Command.c_str(), pSearch) != nullptr;
}

void CMenusSettingsControls::OnInterfacesInit(CGameClient *pClient)
{
	CComponentInterfaces::OnInterfacesInit(pClient);

	// 预定义动作来自 bind_overview.h 的共享已知动作表（Bind 一览卡使用同一份表归类）。
	for(const SKnownBindAction &Action : s_aKnownBindActions)
		m_vBindOptions.push_back({Action.m_Group, Action.m_pLabel, Action.m_pCommand, Action.m_pDescription, Action.m_pLabelContext});
	m_NumPredefinedBindOptions = m_vBindOptions.size();
	// 绑定菜单卡片的行来自预设栏轮盘，再追加练习 HUD 触发键；两者都在动态段里。
	RebuildDynamicBindOptions();

	// 此时配置文件尚未加载；持久状态在 Render 中同步，避免提前完成旧配置迁移。
	std::fill(std::begin(m_aBindGroupExpanded), std::end(m_aBindGroupExpanded), true);
	m_aBindGroupExpanded[(int)EBindOptionGroup::CUSTOM] = false;

	m_JoystickDropDownState.m_SelectionPopupContext.m_pScrollRegion = &m_JoystickDropDownScrollRegion;
}

void CMenusSettingsControls::SetTab(ETab Tab)
{
	if(m_Tab != Tab)
	{
		if(!Ui()->RenderOnly())
			qm_ui_undo::Clear();
		m_Tab = Tab;
	}
}

void CMenusSettingsControls::Render(CUIRect MainView)
{
	const bool ReadOnly = Ui()->RenderOnly();
	CPerfTimer ShellTimer;
	PrepareSettingsCards(ResolveSettingsContentMetrics(MainView.w), ReadOnly, Ui()->MeasurementOnly() ? nullptr : &m_SettingsScrollRegion);
	LogControlsPerfStage(GameClient()->Client(), "controls_tab_shell", ShellTimer.ElapsedMs(), false, "page=controls");

	const SSettingsSubTabLayoutFrame SubTabs = ResolveSettingsSubTabLayout(MainView, m_CardMetrics.m_UiScale);
	CUIRect TabBar = SubTabs.m_TabBarRect;
	MainView = SubTabs.m_ContentRect;
	CUIRect aTabSlots[static_cast<size_t>(ETab::NUM)];
	CUIRect TabRemainder = TabBar;
	const float TabWidth = std::max(0.0f, TabBar.w) / static_cast<float>(ETab::NUM);
	for(size_t Index = 0; Index < static_cast<size_t>(ETab::NUM); ++Index)
		TabRemainder.VSplitLeft(TabWidth, &aTabSlots[Index], &TabRemainder);
	const int ActiveTab = static_cast<int>(m_Tab);
	const int SelectedTab = ui_widget::CapsuleTabBar(GameClient()->m_Menus.TabBarUiContext(), MakeUiScopeHash("settings_controls_tabs_capsule"), aTabSlots, static_cast<int>(ETab::NUM), ActiveTab, GameClient()->m_Menus.SettingsCapsuleTabBarStyle());
	if(!ReadOnly && SelectedTab >= 0 && SelectedTab != ActiveTab)
	{
		SetTab(static_cast<ETab>(SelectedTab));
		auto &Menus = GameClient()->m_Menus;
		if(Menus.m_SettingsCardDeckDisplayState.EnterView(Menus.CurrentSettingsCardDisplayViewKey()))
			Menus.m_SettingsCardDeck.BeginDisplayCycle(++Menus.m_SettingsCardDeckDisplayCycle, true);
		Menus.m_SettingsTextContextTab = SelectedTab;
		Menus.m_SettingsTextContextSubtab = SelectedTab;
	}
	static CButtonContainer s_aControlsTabs[static_cast<size_t>(ETab::NUM)] = {};
	// 选中态由 CapsuleTabBar 的滑块承担，DoButton_MenuTab 只负责文字与 hover 反馈。
	const char *const apTabLabels[] = {Localize("Controls / Bindings"), Localize("Config"), Localize("Command Workshop"), Localize("CFG")};
	static_assert(sizeof(apTabLabels) / sizeof(apTabLabels[0]) == static_cast<size_t>(ETab::NUM), "control tab labels must match ETab");
	for(size_t Index = 0; Index < static_cast<size_t>(ETab::NUM); ++Index)
		GameClient()->m_Menus.DoButton_MenuTab(&s_aControlsTabs[Index], apTabLabels[Index], m_Tab == static_cast<ETab>(Index), &aTabSlots[Index], IGraphics::CORNER_ALL, nullptr, nullptr, nullptr, nullptr, 4.0f, nullptr, nullptr, ui_token::settings::TAB_FONT_SIZE, true);

	if(m_Tab != ETab::CONTROLS)
	{
		switch(m_Tab)
		{
		case ETab::CONFIGS:
			GameClient()->m_Menus.RenderSettingsCatalogPage(MainView, "controls-configs", ReadOnly);
			break;
		case ETab::WORKSHOP:
			GameClient()->m_Menus.RenderSettingsBindWorkshop(MainView, ReadOnly);
			break;
		case ETab::CFG_EDITOR:
			GameClient()->m_Menus.RenderSettingsBindCfgEditor(MainView, EMPTY_BIND_SLOT, nullptr, ReadOnly);
			break;
		default:
			break;
		}
		return;
	}

	CPerfTimer InteractiveTimer;
	CUIRect Row;
	MainView.HSplitBottom(m_CardMetrics.m_LineHeight, &MainView, &Row);
	MainView.HSplitBottom(ui_token::settings::SectionGap(m_CardMetrics.m_LineSpacing), &MainView, nullptr);
	const auto Footer = ResolveControlsFooterLayout(Row, m_CardMetrics);
	const bool CanEdit = !ReadOnly && !Ui()->IsPopupOpen() && !GameClient()->m_GameConsole.IsActive() && !GameClient()->m_KeyBinder.HasPendingKeyReader();
	const auto HistoryButton = [&](CButtonContainer &Button, const CUIRect &Rect, EQmIcon Icon, const char *pGlyph, const char *pLabel, const char *pShortcut, bool Available) {
		const bool Clicked = Ui()->DoButton_QmIcon(&Button, Icon, pGlyph, 0, &Rect, BUTTONFLAG_LEFT, IGraphics::CORNER_ALL, Available) != 0;
		char aTip[128];
		str_format(aTip, sizeof(aTip), "%s (%s)", pLabel, pShortcut);
		GameClient()->m_Tooltips.DoToolTipForRect(&Button, &Rect, aTip);
		return CanEdit && Clicked;
	};
	if(HistoryButton(m_UndoButton, Footer.m_Undo, EQmIcon::UNDO, FONT_ICON_UNDO, Localize("Undo"), "Ctrl+Z", qm_ui_undo::CanUndo()))
		qm_ui_undo::Undo();
	if(HistoryButton(m_RedoButton, Footer.m_Redo, EQmIcon::REDO, FONT_ICON_REDO, Localize("Redo"), "Ctrl+Y", qm_ui_undo::CanRedo()))
		qm_ui_undo::Redo();

	// Quick search
	IUiContext ControlsSearchCtx = GameClient()->m_Menus.SettingsUiContext("settings_controls_search", m_CardMetrics.m_BodySize / ui_token::font::BODY);
	if(!ReadOnly && ui_widget::InputField(ControlsSearchCtx, &m_FilterInput, Footer.m_Search, m_CardMetrics.m_BodySize, CanEdit))
	{
		m_CurrentSearchMatch = 0;
		UpdateSearchMatches();
		m_SearchMatchReveal = true;
	}
	else if(!ReadOnly && !m_vSearchMatches.empty() && (Ui()->ConsumeHotkey(CUi::EHotkey::HOTKEY_ENTER) || Ui()->ConsumeHotkey(CUi::EHotkey::HOTKEY_TAB)))
	{
		UpdateSearchMatches();
		m_CurrentSearchMatch += Input()->ShiftIsPressed() ? -1 : 1;
		if(m_CurrentSearchMatch >= (int)m_vSearchMatches.size())
		{
			m_CurrentSearchMatch = 0;
		}
		if(m_CurrentSearchMatch < 0)
		{
			m_CurrentSearchMatch = m_vSearchMatches.size() - 1;
		}
		m_SearchMatchReveal = true;
	}

	if(!m_FilterInput.IsEmpty() && Footer.m_Matches.w > 0.0f)
	{
		const SLabelProperties Props{.m_MaxWidth = Footer.m_Matches.w, .m_EllipsisAtEnd = true};
		if(!m_vSearchMatches.empty())
		{
			char aSearchMatchLabel[64];
			str_format(aSearchMatchLabel, sizeof(aSearchMatchLabel), Localize("Match %d of %d"), m_CurrentSearchMatch + 1, (int)m_vSearchMatches.size());
			DoSettingsControlsLabel("controls-search-match-label", &Footer.m_Matches, aSearchMatchLabel, m_CardMetrics.m_BodySize, TEXTALIGN_MC, Props);
		}
		else
		{
			DoSettingsControlsLabel("controls-no-results-label", &Footer.m_Matches, Localize("No results"), m_CardMetrics.m_BodySize, TEXTALIGN_MC, Props);
		}
	}

	// Reset to default button
	static CUi::SConfirmPopupContext s_ResetControlsConfirm;
	static bool s_ResetControlsPending = false;
	GameClient()->m_Tooltips.DoToolTipForRect(&m_ResetToDefaultButton, &Footer.m_Reset, Localize("Reset to defaults"));
	if(Ui()->DoButton_QmIcon(&m_ResetToDefaultButton, EQmIcon::ARROW_ROTATE_LEFT, FONT_ICON_ARROW_ROTATE_LEFT, 0, &Footer.m_Reset, BUTTONFLAG_LEFT) && CanEdit)
	{
		// 重置会丢掉现有绑定：Cancel/OK + 危险色，正文说明后果。
		s_ResetControlsConfirm.Reset();
		s_ResetControlsConfirm.DefaultButtons();
		s_ResetControlsConfirm.m_Tone = CUi::SConfirmPopupContext::ETone::DANGER;
		str_copy(s_ResetControlsConfirm.m_aMessage, Localize("Are you sure that you want to reset the controls to their defaults?"), sizeof(s_ResetControlsConfirm.m_aMessage));
		GameClient()->m_Menus.Ui()->ShowPopupConfirm(GameClient()->m_Menus.Ui()->MouseX(), GameClient()->m_Menus.Ui()->MouseY(), &s_ResetControlsConfirm);
		s_ResetControlsPending = true;
	}
	// 结果下一帧轮询：确认后才重置，取消或被页面切换收掉时不动作。
	if(!ReadOnly && s_ResetControlsPending)
	{
		if(s_ResetControlsConfirm.m_Result == CUi::SConfirmPopupContext::CONFIRMED)
		{
			s_ResetControlsPending = false;
			auto &Binds = GameClient()->m_Binds;
			auto Edit = qm_controls_history::CEdit::Reset(Binds.Storage(), g_Config, [&Binds] { Binds.SetDefaults(); });
			std::move(Edit).Push(Localize("Reset to defaults"), Binds, g_Config);
		}
		else if(s_ResetControlsConfirm.m_Result == CUi::SConfirmPopupContext::CANCELED || !GameClient()->m_Menus.Ui()->IsPopupOpen(&s_ResetControlsConfirm))
		{
			s_ResetControlsPending = false;
		}
	}
	// 底栏操作可以一次改变多个分组，构建本帧卡片前同步绑定和搜索结果。
	if(!ReadOnly && m_BindOptionsRevision != GameClient()->m_Binds.Revision())
		PrepareSettingsCards(m_CardMetrics, false, &m_SettingsScrollRegion);
	LogControlsPerfStage(GameClient()->Client(), "controls_interactive_layer", InteractiveTimer.ElapsedMs(), false, "page=controls section=interactive");
	LogControlsPerfStage(GameClient()->Client(), "controls_text_cache", ShellTimer.ElapsedMs(), false, "page=controls section=text_cache");

	if(!ReadOnly)
	{
		CQmScrollState &ScrollState = m_SettingsScrollRegion.State();
		(void)ScrollState;
	}
	const float UiScale = GameClient()->m_Menus.SettingsPageUiScale(MainView.w);
	const SSettingsPageLayoutFrame Page = GameClient()->m_Menus.SettingsPageLayout(MainView, UiScale);
	const IUiContext CardCtx = GameClient()->m_Menus.SettingsUiContext("settings_controls", UiScale);
	const SSettingsCardDeckVisualOptions VisualOptions = GameClient()->m_Menus.SettingsCardDeckVisualOptions();
	CPerfTimer BindListTimer;
	uint64_t CardLayoutRevision = SettingsCardsRevision(ReadOnly);
	qm_card_catalog::SQmCardBuildContext CardBuild;
	CardBuild.m_pMenus = &GameClient()->m_Menus;
	CardBuild.m_ReadOnly = ReadOnly;
	CardBuild.m_Page = Page;
	CardBuild.m_Metrics = m_CardMetrics;
	CardBuild.m_UiContext = CardCtx;
	CardBuild.m_pScrollRegion = Ui()->MeasurementOnly() ? nullptr : &m_SettingsScrollRegion;
	const auto &vCardIds = qm_card_catalog::CatalogPageStableIds("controls");
	CardLayoutRevision = CardLayoutRevision * 1099511628211ULL ^ qm_card_catalog::QmCardRenderHook::PrepareTClientCards(CardBuild, vCardIds);
	const uint64_t DefinitionsRevision = ResolveSettingsCardDefinitionsRevision(GameClient()->m_Menus.m_SettingsCardDeckDisplayCycle, GameClient()->m_Menus.m_MenuTextPoolGeneration, MainView.w, CardLayoutRevision);
	const auto BuildDefinitions = [CardBuild, &vCardIds](std::vector<SSettingsCardDefinition> &vCards) {
		qm_card_catalog::BuildCards(CardBuild, vCardIds, vCards);
	};
	if(!ReadOnly && m_SearchMatchReveal && !m_vSearchMatches.empty() && m_CurrentSearchMatch >= 0 && m_CurrentSearchMatch < (int)m_vSearchMatches.size())
	{
		const EBindOptionGroup Group = m_vBindOptions[m_vSearchMatches[m_CurrentSearchMatch]].m_Group;
		GameClient()->m_Menus.m_SettingsCardDeck.RequestReveal(BindGroupCardStableId(Group));
	}
	const SQmScrollRequest ScrollRequest{EQmScrollProfile::SETTINGS_OUTER};
	const SQmResolvedScrollPolicy ScrollPolicy = QmResolveScrollPolicy(ScrollRequest, UiScale, 0.0f);
	CScrollRegionParams ScrollParams = QmScrollRegionParamsFromPolicy(ScrollPolicy);
	SSettingsCardDeckInput InputState;
	InputState.m_pScrollParams = Ui()->MeasurementOnly() ? nullptr : &ScrollParams;
	if(!ReadOnly)
	{
		InputState.m_MouseX = Ui()->MouseX();
		InputState.m_MouseY = Ui()->MouseY();
		InputState.m_MousePressed = Ui()->MouseButtonClicked(0);
		InputState.m_MouseDown = Ui()->MouseButton(0);
		InputState.m_MouseReleased = !InputState.m_MouseDown && Ui()->LastMouseButton(0);
		InputState.m_CtrlPressed = Input()->ModifierIsPressed();
		InputState.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();
		InputState.m_pScrollParams = &ScrollParams;
	}
	const SSettingsCardDeckResult DeckResult = GameClient()->m_Menus.SettingsCardDeckForRenderPass().RenderCached(CardCtx, Page, "controls", DefinitionsRevision, BuildDefinitions, GameClient()->m_Menus.SettingsCardOrderModelForRenderPass(), Ui()->MeasurementOnly() ? nullptr : &m_SettingsScrollRegion, InputState, GameClient()->m_Menus.SettingsCardMotionSpec(), VisualOptions);
	if(!ReadOnly && DeckResult.m_OrderChanged)
		GameClient()->m_Menus.SaveSettingsCardOrderModel();
	LogControlsPerfStage(GameClient()->Client(), "controls_bind_list", BindListTimer.ElapsedMs(), false, "page=controls section=bind_list");
}

void CMenusSettingsControls::RebuildDynamicBindOptions()
{
	const size_t StaticCount = std::size(s_aKnownBindActions);
	const CBindWheel &BindWheel = GameClient()->m_BindWheel;
	const size_t OldEnd = std::min(std::max(m_NumPredefinedBindOptions, StaticCount), m_vBindOptions.size());
	for(size_t Index = StaticCount; Index < OldEnd; ++Index)
	{
		for(CBindSlotUiElement &Slot : m_vBindOptions[Index].m_vCurrentBinds)
		{
			if(GameClient()->m_KeyBinder.PendingFor(&Slot.m_KeyReaderButton))
				GameClient()->m_KeyBinder.AbortPendingKey();
		}
	}
	m_vBindOptions.erase(m_vBindOptions.begin() + StaticCount, m_vBindOptions.begin() + OldEnd);

	std::vector<CBindOption> vDynamic;
	vDynamic.reserve(BindWheel.m_vWheels.size() + 1);
	for(const CBindWheel::CWheel &Wheel : BindWheel.m_vWheels)
	{
		CBindOption Option;
		Option.m_Group = EBindOptionGroup::BIND_MENU;
		Option.m_pLabel = nullptr;
		Option.m_LabelOverride = Wheel.m_aName;
		char aCommand[BINDWHEEL_MAX_ID + 16];
		str_format(aCommand, sizeof(aCommand), "+bindmenu %s", Wheel.m_aId);
		Option.m_Command = aCommand;
		vDynamic.push_back(std::move(Option));
	}
	// 练习 HUD 触发键也应在「绑定菜单」卡片中可编辑；复用同一命令的真实绑定行，
	// 独立于 Fast practice 分组里的同名动作，保持两处视图都可操作。
	m_PracticeHudBindOptionIndex = StaticCount + vDynamic.size();
	vDynamic.push_back({EBindOptionGroup::BIND_MENU, Localizable("Practice HUD"),
		qm_bind_menu::TriggerCommand(qm_bind_menu::EMenu::PRACTICE),
		Localizable("Hold to open the practice menu. Fast practice is a superset of the common practice entries."), nullptr});
	m_vBindOptions.insert(m_vBindOptions.begin() + StaticCount, std::make_move_iterator(vDynamic.begin()), std::make_move_iterator(vDynamic.end()));
	m_NumPredefinedBindOptions = StaticCount + vDynamic.size();
	m_BindWheelRevision = BindWheel.WheelsRevision();
}

void CMenusSettingsControls::UpdateBindOptions()
{
	if(m_BindWheelRevision != GameClient()->m_BindWheel.WheelsRevision())
		RebuildDynamicBindOptions();
	// 重置或撤销可能一次移除多条自定义命令，按分组和命令保留当前匹配项；
	// 同一命令可同时出现在不同分组（如 Practice HUD 与练习菜单），不能只按命令回选。
	bool HasSelectedOption = false;
	EBindOptionGroup SelectedGroup = EBindOptionGroup::CUSTOM;
	std::string SelectedCommand;
	if(m_CurrentSearchMatch >= 0 && m_CurrentSearchMatch < (int)m_vSearchMatches.size())
	{
		const CBindOption &SelectedOption = m_vBindOptions[m_vSearchMatches[m_CurrentSearchMatch]];
		HasSelectedOption = true;
		SelectedGroup = SelectedOption.m_Group;
		SelectedCommand = SelectedOption.m_Command;
	}

	for(CBindOption &Option : m_vBindOptions)
	{
		for(CBindSlotUiElement &BindSlot : Option.m_vCurrentBinds)
		{
			// 外部改键会移动槽位，不能把尚未提交的录入交给复用同一地址的另一行。
			if(GameClient()->m_KeyBinder.PendingFor(&BindSlot.m_KeyReaderButton))
				GameClient()->m_KeyBinder.AbortPendingKey();
			BindSlot.m_ToBeDeleted = true;
		}
	}

	const auto AddBindToOption = [](CBindOption &Option, const CBindSlot &BindSlot) {
		auto ExistingBindSlot = Option.GetBindSlotElement(BindSlot);
		if(ExistingBindSlot == Option.m_vCurrentBinds.end())
		{
			CBindSlotUiElement BindSlotUiElement = {BindSlot};
			Option.m_vCurrentBinds.insert(
				std::upper_bound(Option.m_vCurrentBinds.begin(), Option.m_vCurrentBinds.end(), BindSlotUiElement),
				BindSlotUiElement);
		}
		else
		{
			ExistingBindSlot->m_ToBeDeleted = false;
		}
	};
	const char *pPracticeHudCommand = qm_bind_menu::TriggerCommand(qm_bind_menu::EMenu::PRACTICE);
	for(int Mod = KeyModifier::NONE; Mod < KeyModifier::COMBINATION_COUNT; Mod++)
	{
		for(int KeyId = KEY_FIRST; KeyId < KEY_LAST; KeyId++)
		{
			const CBindSlot BindSlot = CBindSlot(KeyId, Mod);
			const char *pBind = GameClient()->m_Binds.Get(BindSlot);
			if(!pBind[0])
			{
				continue;
			}

			const auto *pAction = qm_bind_overview::FindKnownAction(pBind);
			auto ExistingOption = pAction ?
						      m_vBindOptions.begin() + (pAction - s_aKnownBindActions.data()) :
						      std::find_if(m_vBindOptions.begin() + std::size(s_aKnownBindActions), m_vBindOptions.end(), [pBind](const CBindOption &Option) {
							      return str_comp(pBind, Option.m_Command.c_str()) == 0;
						      });
			if(ExistingOption == m_vBindOptions.end())
			{
				// Bind option not found for command, add custom bind option.
				CBindOption NewOption = {EBindOptionGroup::CUSTOM, nullptr, pBind};
				ExistingOption = m_vBindOptions.insert(
					std::upper_bound(m_vBindOptions.begin() + m_NumPredefinedBindOptions, m_vBindOptions.end(), NewOption, [&](const CBindOption &Option1, const CBindOption &Option2) {
						return str_utf8_comp_nocase(Option1.m_Command.c_str(), Option2.m_Command.c_str()) < 0;
					}),
					std::move(NewOption));
			}
			AddBindToOption(*ExistingOption, BindSlot);
			if(m_PracticeHudBindOptionIndex < m_vBindOptions.size() && str_comp(pBind, pPracticeHudCommand) == 0)
				AddBindToOption(m_vBindOptions[m_PracticeHudBindOptionIndex], BindSlot);
		}
	}

	for(CBindOption &Option : m_vBindOptions)
		std::erase_if(Option.m_vCurrentBinds, [](const CBindSlotUiElement &Slot) { return Slot.m_ToBeDeleted; });
	std::erase_if(m_vBindOptions, [](const CBindOption &Option) {
		return Option.m_Group == EBindOptionGroup::CUSTOM && Option.m_vCurrentBinds.empty();
	});
	if(!m_FilterInput.IsEmpty() || !m_vSearchMatches.empty())
	{
		UpdateSearchMatches(false);
		if(HasSelectedOption)
		{
			const auto Match = std::find_if(m_vSearchMatches.begin(), m_vSearchMatches.end(), [&](int Index) {
				const CBindOption &Option = m_vBindOptions[Index];
				return Option.m_Group == SelectedGroup && Option.m_Command == SelectedCommand;
			});
			if(Match != m_vSearchMatches.end())
				m_CurrentSearchMatch = (int)(Match - m_vSearchMatches.begin());
		}
	}
	++m_BindLayoutRevision;
}

void CMenusSettingsControls::UpdateSearchMatches(bool ExpandMatches)
{
	m_vSearchMatches.clear();

	if(!m_FilterInput.IsEmpty())
	{
		for(CBindOption &Option : m_vBindOptions)
		{
			if(!Option.MatchesSearch(m_FilterInput.GetString()))
			{
				continue;
			}

			if(ExpandMatches)
			{
				qm_card_collapse::SetCollapsed(BindGroupCardStableId(Option.m_Group), false);
				m_aBindGroupExpanded[(int)Option.m_Group] = !qm_card_collapse::IsCollapsed(BindGroupCardStableId(Option.m_Group), Option.m_Group == EBindOptionGroup::CUSTOM);
			}
			m_vSearchMatches.emplace_back(&Option - m_vBindOptions.data());
		}
	}

	if(m_vSearchMatches.empty())
	{
		m_CurrentSearchMatch = 0;
	}
	else if(m_CurrentSearchMatch >= (int)m_vSearchMatches.size())
	{
		m_CurrentSearchMatch = m_vSearchMatches.size() - 1;
	}
}
