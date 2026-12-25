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
#include <game/client/QmUi/SecondaryPanel.h>
#include <game/client/QmUi/SettingsCard.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsFontSelection.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/SettingsRow.h>
#include <game/client/QmUi/SettingsRowControl.h>
#include <game/client/QmUi/SettingsRowInput.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiNavigation.h>
#include <game/client/QmUi/UiSurface.h>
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

namespace
{
	void DoBoundedTClientNumericField(CMenus &Menus, const IUiContext &InputCtx, int Tab, const char *pTextId, int &Value, const CUIRect &Rect, int Min, int Max, ui_widget::SNumericFieldOptions Options, int Page = CMenus::SETTINGS_TCLIENT)
	{
		Options.m_Flags = CUi::SCROLLBAR_OPTION_NOCLAMPVALUE;
		// 保留超出滑条范围的合法配置值，提交时最多放宽到配置项本身的边界。
		if(Value >= ui_widget::SliderInputStoredMinimum(Min, Options.m_ValueMultiplier))
			Options.m_InputMin = -1;
		if(Value <= ui_widget::SliderInputStoredMaximum(Max, Options.m_ValueMultiplier))
			Options.m_InputMax = -1;
		if(Menus.PrepareSettingsNumericFieldLabel(Page, Tab, Tab, pTextId, Rect, Options.m_pLabel, Options.m_Flags, Options))
			return;
		ui_widget::NumericField(InputCtx, Menus.GetSettingsNumericFieldState(&Value), &Value, &Value, Min, Max, Rect, Options);
	}
}

float CMenus::LayoutTClientInputCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render)
{
	const CTClientCardMetricsScope CardMetrics(Ctx.m_Metrics);
	const float StartY = Content.y;
	std::vector<SSettingsContentRowDeclaration> vRows;
	std::optional<CSettingsContentLayoutScope> MeasureScope;
	if(!Render && CSettingsContentLayoutScope::Current() == nullptr)
		MeasureScope.emplace(vRows);
	CSettingsContentLayoutFlow Flow(Content);
	CUIRect Button;
	auto ToggleRow = [this, &Flow](const char *pRowId, const char *pTextId, const char *pText, int *pValue) {
		CMenus::SSettingsFlowToggleSpec Spec;
		Spec.m_Checked = *pValue != 0;
		Spec.m_pFlipValue = pValue;
		Spec.m_pConfigValue = pValue;
		Spec.m_pOverrideValue = pValue;
		Spec.m_LabelProps.m_DisallowNewline = true;
		Spec.m_LabelProps.m_StopAtEnd = true;
		Spec.m_LabelProps.m_MinimumFontSize = ui_token::tclient::page::MIN_LABEL_FONT_SIZE;
		Spec.m_FontSize = CurrentSettingsContentMetrics().m_BodySize;
		Spec.m_pRowId = pRowId;
		DoSettingsFlowToggleRow(Flow, SETTINGS_TCLIENT, m_TClientSettingsTab, -1, pValue, pTextId, pText, LineSize, Spec);
	};
	ToggleRow("fast-input", "tclient-fast-input", Localize("Fast input (reduce visual latency)"), &g_Config.m_QmFastInput);
	ToggleRow("auto-margin", "qm-auto-margin", Localize("Auto margin"), &g_Config.m_QmAutoMargin);
	if(Flow.Control("input-amount", LineSize, Button))
	{
		const float BodySize = CurrentSettingsContentMetrics().m_BodySize;
		const IUiContext InputCtx = SettingsUiContext("tclient_slider_input", BodySize / ui_token::font::BODY);
		DoBoundedTClientNumericField(*this, InputCtx, m_TClientSettingsTab, nullptr, g_Config.m_QmFastInputAmount, Button, 1, 40,
			{.m_pLabel = Localize("Amount"), .m_pSuffix = "ms", .m_FontSize = BodySize, .m_InputMin = 1, .m_InputMax = 100});
	}
	ToggleRow("fast-input-others", "tclient-fast-input-others", Localize("Fast input others"), &g_Config.m_QmFastInputOthers);
	ToggleRow("sub-tick", "tclient-sub-tick-aiming", Localize("Sub-Tick aiming"), &g_Config.m_ClSubTickAiming);
	if(MeasureScope)
	{
		CSettingsContentLayoutCache Cache;
		return Cache.Resolve(vRows, Content.w, 0, {})->Height();
	}
	return Content.y - StartY;
}

float CMenus::LayoutTClientAntiLatencyToolsCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render)
{
	const CTClientCardMetricsScope CardMetrics(Ctx.m_Metrics);
	const float StartY = Content.y;
	std::vector<SSettingsContentRowDeclaration> vRows;
	std::optional<CSettingsContentLayoutScope> MeasureScope;
	if(!Render && CSettingsContentLayoutScope::Current() == nullptr)
		MeasureScope.emplace(vRows);
	CSettingsContentLayoutFlow Flow(Content);
	auto ToggleRow = [this, &Flow](const char *pRowId, const char *pTextId, const char *pText, int *pValue) {
		CMenus::SSettingsFlowToggleSpec Spec;
		Spec.m_Checked = *pValue != 0;
		Spec.m_pFlipValue = pValue;
		Spec.m_pConfigValue = pValue;
		Spec.m_pOverrideValue = pValue;
		Spec.m_LabelProps.m_DisallowNewline = true;
		Spec.m_LabelProps.m_StopAtEnd = true;
		Spec.m_LabelProps.m_MinimumFontSize = ui_token::tclient::page::MIN_LABEL_FONT_SIZE;
		Spec.m_FontSize = CurrentSettingsContentMetrics().m_BodySize;
		Spec.m_pRowId = pRowId;
		DoSettingsFlowToggleRow(Flow, SETTINGS_TCLIENT, m_TClientSettingsTab, -1, pValue, pTextId, pText, LineSize, Spec);
	};
	ToggleRow("remove-anti", "tclient-remove-anti-freeze", Localize("Reduce prediction while frozen"), &g_Config.m_QmRemoveAnti);
	if(const auto RemoveAntiRevealScope = qm_settings_row::RevealGroup("remove-anti", this, Flow, g_Config.m_QmRemoveAnti))
	{
		CUIRect AmountButton, DelayButton;
		if(Flow.Input() && !Ui()->RenderOnly() && g_Config.m_QmUnfreezeLagDelayTicks < g_Config.m_QmUnfreezeLagTicks)
			g_Config.m_QmUnfreezeLagDelayTicks = g_Config.m_QmUnfreezeLagTicks;
		if(Flow.Control("maximum-reduction", LineSize, AmountButton))
		{
			const float BodySize = CurrentSettingsContentMetrics().m_BodySize;
			const IUiContext InputCtx = SettingsUiContext("tclient_slider_input", BodySize / ui_token::font::BODY);
			DoBoundedTClientNumericField(*this, InputCtx, m_TClientSettingsTab, nullptr, g_Config.m_QmUnfreezeLagTicks, AmountButton, 100, 300,
				{.m_pLabel = Localize("Maximum reduction"), .m_pSuffix = "ms", .m_FontSize = BodySize, .m_ValueMultiplier = 20, .m_InputMin = 0, .m_InputMax = 20});
		}
		if(Flow.Control("reduction-delay", LineSize, DelayButton))
			DoSliderWithScaledValue(&g_Config.m_QmUnfreezeLagDelayTicks, &g_Config.m_QmUnfreezeLagDelayTicks, &DelayButton, Localize("Delay before reduction"), 100, 3000, 20, &CUi::ms_LinearScrollbarScale, 0, "ms");
	}
	ToggleRow("unpred-others", "tclient-unpred-others-in-freeze", Localize("Dont predict other players if you are frozen"), &g_Config.m_QmUnpredOthersInFreeze);
	ToggleRow("frozen-margin-toggle", "tclient-pred-margin-in-freeze", Localize("Use a fixed prediction margin while frozen"), &g_Config.m_QmPredMarginInFreeze);
	if(const auto PredMarginInFreezeRevealScope = qm_settings_row::RevealGroup("pred-margin-in-freeze", this, Flow, g_Config.m_QmPredMarginInFreeze))
	{
		qm_settings_row::SettingsScrollbarRow(this, Flow, SETTINGS_TCLIENT, m_TClientSettingsTab, m_TClientSettingsTab, "frozen-margin", "tclient-frozen-margin", Localize("Frozen prediction margin"), &g_Config.m_QmPredMarginInFreezeAmount, LineSize, 0, 100, &CUi::ms_LinearScrollbarScale, 0, "ms");
	}
	if(MeasureScope)
	{
		CSettingsContentLayoutCache Cache;
		return Cache.Resolve(vRows, Content.w, 0, {})->Height();
	}
	return Content.y - StartY;
}

float CMenus::LayoutTClientAntiPingSmoothingCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render)
{
	const CTClientCardMetricsScope CardMetrics(Ctx.m_Metrics);
	const float StartY = Content.y;
	std::vector<SSettingsContentRowDeclaration> vRows;
	std::optional<CSettingsContentLayoutScope> MeasureScope;
	if(!Render && CSettingsContentLayoutScope::Current() == nullptr)
		MeasureScope.emplace(vRows);
	CSettingsContentLayoutFlow Flow(Content);
	CUIRect Button;
	auto ToggleSpec = [this](int *pValue) {
		CMenus::SSettingsFlowToggleSpec Spec;
		Spec.m_Checked = *pValue != 0;
		Spec.m_pFlipValue = pValue;
		Spec.m_pConfigValue = pValue;
		Spec.m_pOverrideValue = pValue;
		Spec.m_LabelProps.m_DisallowNewline = true;
		Spec.m_LabelProps.m_StopAtEnd = true;
		Spec.m_LabelProps.m_MinimumFontSize = ui_token::tclient::page::MIN_LABEL_FONT_SIZE;
		Spec.m_FontSize = CurrentSettingsContentMetrics().m_BodySize;
		return Spec;
	};
	auto RenderToggle = [this, &Flow, &ToggleSpec](const char *pRowId, const char *pTextId, const char *pText, int *pValue) {
		CMenus::SSettingsFlowToggleSpec Spec = ToggleSpec(pValue);
		Spec.m_pRowId = pRowId;
		DoSettingsFlowToggleRow(Flow, SETTINGS_TCLIENT, m_TClientSettingsTab, -1, pValue, pTextId, pText, LineSize, Spec);
	};
	RenderToggle("new-smoothing", "tclient-antiping-improved", Localize("Use new smoothing algorithm"), &g_Config.m_QmAntiPingImproved);
	RenderToggle("stable-direction", "tclient-antiping-stable-direction", Localize("Optimistic prediction along stable direction"), &g_Config.m_QmAntiPingStableDirection);
	qm_settings_row::SettingsCustomRow(Flow, "negative-buffer", LineSize, qm_settings_row::AUTO_SPACING, [this, &Flow, &ToggleSpec, &Ctx](CUIRect Row) {
		// 行尾说明挂在开关左侧的标签列右端：整行右缘就是开关本身，贴过去会互相压住。
		// 开关只画本行顶部 LineSize 那一档，且下面的按钮调用会消耗 Row，所以先量出这一列。
		const CUIRect HintColumn = ui_widget::ResolveSwitchRowLabelColumn(CUIRect{Row.x, Row.y, Row.w, LineSize}, Ctx.m_Metrics.m_BodySize);
		const CMenus::SSettingsFlowToggleSpec Spec = ToggleSpec(&g_Config.m_QmAntiPingNegativeBuffer);
		DoSettingsFlowToggleRect(Row, SETTINGS_TCLIENT, m_TClientSettingsTab, -1, &g_Config.m_QmAntiPingNegativeBuffer, "tclient-antiping-negative-buffer", Localize("Negative stability buffer"), Spec);
		// 约定 B：原来的括号注解塞在标签里，改成同一行的行尾说明——标签只留正题，
		// 注解常显、小一档字号、次要色，且不占独立行高。
		if(Flow.Drawing())
			DoSettingsInlineHint(Ui(), "negative-buffer", HintColumn, 0.0f, Localize("for Gores"), Ctx.m_Metrics.m_SmallSize);
	});
	if(Flow.Control("uncertainty", LineSize, Button))
	{
		const float BodySize = CurrentSettingsContentMetrics().m_BodySize;
		const IUiContext InputCtx = SettingsUiContext("settings_slider_input", BodySize / ui_token::font::BODY);
		DoBoundedTClientNumericField(*this, InputCtx, m_TClientSettingsTab, "tclient-antiping-uncertainty-scale", g_Config.m_QmAntiPingUncertaintyScale, Button, 50, 400,
			{.m_pLabel = Localize("Uncertainty duration"), .m_pSuffix = "%", .m_FontSize = BodySize, .m_InputMin = 25, .m_InputMax = 400});
	}
	if(MeasureScope)
	{
		CSettingsContentLayoutCache Cache;
		return Cache.Resolve(vRows, Content.w, 0, {})->Height();
	}
	return Content.y - StartY;
}

void CMenus::RenderDDNetJoinCommands(CSettingsContentLayoutFlow &Flow, const SSettingsContentMetrics &Metrics)
{
	DoSettingsSectionHeading(Ui(), Flow, "ddnet-join-commands", Localize("Execute on join"), Metrics);
	const IUiContext InputCtx = SettingsUiContext("settings_ddnet_join_commands", Metrics.m_UiScale);
	const float Gap = ui_token::settings::RowGap(Metrics.m_LineSpacing);
	const auto CommandRow = [&](const char *pId, const char *pLabel, CLineInput &Input, const char *pConfig, const char *pPlaceholder) {
		qm_settings_row::SSettingsInputRowOptions Options;
		Options.m_Height = Metrics.m_LineHeight;
		Options.m_Page = SETTINGS_DDNET;
		Options.m_Tab = DDNET_TAB_GENERAL;
		Options.m_pLabel = pLabel;
		Options.m_LabelFontSize = Metrics.m_BodySize;
		Options.m_Input.m_pPlaceholder = pPlaceholder;
		Options.m_Input.m_FontSize = Metrics.m_BodySize;
		Options.m_Input.m_Clearable = true;
		const auto InputRow = qm_settings_row::SettingsInputRow(this, InputCtx, Flow, pId, &Input, Metrics, Options);
		if(InputRow)
			GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&Input, &InputRow.m_Row, pConfig, &InputRow.m_LabelRect);
	};
	static CLineInput s_BeforeConnect(g_Config.m_QmExecuteOnConnect, sizeof(g_Config.m_QmExecuteOnConnect));
	static CLineInput s_OnConnect(g_Config.m_QmExecuteOnJoin, sizeof(g_Config.m_QmExecuteOnJoin));
	static CLineInput s_RunOnJoinInput(g_Config.m_ClRunOnJoin, sizeof(g_Config.m_ClRunOnJoin));
	CommandRow("before-connect", Localize("Execute before connecting"), s_BeforeConnect, g_Config.m_QmExecuteOnConnect, Localize("Console command"));
	CommandRow("on-connect", Localize("Execute on connect"), s_OnConnect, g_Config.m_QmExecuteOnJoin, Localize("Console command"));
	CUIRect Row;
	if(Flow.Control("join-delay", Metrics.m_LineHeight, Row))
		DoBoundedTClientNumericField(*this, InputCtx, DDNET_TAB_GENERAL, "join-delay", g_Config.m_QmExecuteOnJoinDelay, Row, 140, 2000,
			{.m_pLabel = Localize("Delay"), .m_pSuffix = "ms", .m_FontSize = Metrics.m_BodySize, .m_ValueMultiplier = 20, .m_InputMin = 7, .m_InputMax = 50000}, SETTINGS_DDNET);
	CommandRow("run-on-join-input", Localize("Run on join"), s_RunOnJoinInput, g_Config.m_ClRunOnJoin, Localize("Chat command (e.g. showall 1)"));
}

float CMenus::LayoutTClientVotingCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render)
{
	const CTClientCardMetricsScope CardMetrics(Ctx.m_Metrics);
	const float StartY = Content.y;
	std::vector<SSettingsContentRowDeclaration> vRows;
	std::optional<CSettingsContentLayoutScope> MeasureScope;
	if(!Render && CSettingsContentLayoutScope::Current() == nullptr)
		MeasureScope.emplace(vRows);
	CSettingsContentLayoutFlow Flow(Content);
	CUIRect Button, Label;
	CUIRect VoteMessage;
	IUiContext TClientVotingTextInputCtx;
	TClientVotingTextInputCtx.m_pUi = Ui();
	TClientVotingTextInputCtx.m_pAnim = &GameClient()->UiRuntimeV2()->AnimRuntime();
	TClientVotingTextInputCtx.m_pTree = &GameClient()->UiRuntimeV2()->Tree();
	TClientVotingTextInputCtx.m_ScopeHash = MakeUiScopeHash("settings_tclient_voting_text_inputs");
	TClientVotingTextInputCtx.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();
	const SSettingsContentMetrics ContentMetrics = Ctx.m_Metrics;
	const float AutoVoteHeight = ResolveSettingsRadioRowLayout(Content, 3, ContentMetrics).m_Height;
	CUIRect Row;
	if(Flow.Control("map-vote", AutoVoteHeight, Row))
	{
		static std::vector<CButtonContainer> s_vAutoMapVoteButtons = {{}, {}, {}};
		int AutoMapVote = std::clamp(g_Config.m_QmAutoVoteWhenFar, 0, 2);
		if(DoSettingsLine_RadioMenu(SETTINGS_TCLIENT, m_TClientSettingsTab, m_TClientSettingsTab, Row, "tclient-auto-map-vote-label", Localize("Auto map vote"), s_vAutoMapVoteButtons, {"tclient-auto-map-vote-off", "tclient-auto-map-vote-agree", "tclient-auto-map-vote-reject"}, {Localize("Off"), Localize("Auto agree vote"), Localize("Auto reject vote")}, {0, 2, 1}, AutoMapVote, ContentMetrics, nullptr, &g_Config.m_QmAutoVoteWhenFar))
			g_Config.m_QmAutoVoteWhenFar = AutoMapVote;
	}
	if(Flow.Control("min-time", LineSize, Button))
	{
		const float BodySize = CurrentSettingsContentMetrics().m_BodySize;
		const IUiContext InputCtx = SettingsUiContext("settings_slider_input", BodySize / ui_token::font::BODY);
		DoBoundedTClientNumericField(*this, InputCtx, m_TClientSettingsTab, "tclient-auto-vote-minimum-time", g_Config.m_QmAutoVoteWhenFarTime, Button, 1, 20,
			{.m_pLabel = Localize("Minimum time"), .m_pSuffix = Localize(" min"), .m_FontSize = BodySize, .m_InputMin = 0, .m_InputMax = 20});
	}

	if(Flow.Control("vote-message", LineSize, VoteMessage))
	{
		VoteMessage.VSplitMid(&Label, &VoteMessage);
		DoSettingsMenuLabel(SETTINGS_TCLIENT, m_TClientSettingsTab, m_TClientSettingsTab, nullptr, &Label, Localize("Message to send in chat:"), FontSize, TEXTALIGN_ML);
		static CLineInput s_VoteMessage(g_Config.m_QmAutoVoteWhenFarMessage, sizeof(g_Config.m_QmAutoVoteWhenFarMessage));
		ui_widget::InputField(TClientVotingTextInputCtx, &s_VoteMessage, VoteMessage, Localize("Leave empty to disable"), EditBoxFontSize, nullptr, true);
	}
	if(MeasureScope)
	{
		CSettingsContentLayoutCache Cache;
		return Cache.Resolve(vRows, Content.w, 0, {})->Height();
	}
	return Content.y - StartY;
}

float CMenus::LayoutTClientFinishNameCard(const qm_card_catalog::SQmCardBuildContext &Ctx, CUIRect &Content, bool Render)
{
	const CTClientCardMetricsScope CardMetrics(Ctx.m_Metrics);
	const float StartY = Content.y;
	std::vector<SSettingsContentRowDeclaration> vRows;
	std::optional<CSettingsContentLayoutScope> MeasureScope;
	if(!Render && CSettingsContentLayoutScope::Current() == nullptr)
		MeasureScope.emplace(vRows);
	CSettingsContentLayoutFlow Flow(Content);
	CUIRect Button, Label;
	CUIRect FinishNameBox;
	IUiContext TClientFinishNameTextInputCtx;
	TClientFinishNameTextInputCtx.m_pUi = Ui();
	TClientFinishNameTextInputCtx.m_pAnim = &GameClient()->UiRuntimeV2()->AnimRuntime();
	TClientFinishNameTextInputCtx.m_pTree = &GameClient()->UiRuntimeV2()->Tree();
	TClientFinishNameTextInputCtx.m_ScopeHash = MakeUiScopeHash("settings_tclient_finish_name_text_inputs");
	TClientFinishNameTextInputCtx.m_FrameDt = GameClient()->UiRuntimeV2()->FrameDt();
	{
		CMenus::SSettingsFlowToggleSpec Spec;
		Spec.m_Checked = g_Config.m_QmChangeNameNearFinish != 0;
		Spec.m_pFlipValue = &g_Config.m_QmChangeNameNearFinish;
		Spec.m_pConfigValue = &g_Config.m_QmChangeNameNearFinish;
		Spec.m_pOverrideValue = &g_Config.m_QmChangeNameNearFinish;
		Spec.m_LabelProps.m_DisallowNewline = true;
		Spec.m_LabelProps.m_StopAtEnd = true;
		Spec.m_LabelProps.m_MinimumFontSize = ui_token::tclient::page::MIN_LABEL_FONT_SIZE;
		Spec.m_FontSize = CurrentSettingsContentMetrics().m_BodySize;
		Spec.m_pRowId = "finish-name-toggle";
		DoSettingsFlowToggleRow(Flow, SETTINGS_TCLIENT, m_TClientSettingsTab, -1, &g_Config.m_QmChangeNameNearFinish, "tclient-change-name-near-finish", Localize("Attempt to change your name when near finish"), LineSize, Spec);
	}
	if(const auto FinishNameRevealScope = qm_settings_row::RevealGroup("finish-name", this, Flow, g_Config.m_QmChangeNameNearFinish))
	{
		if(Flow.Control("finish-name", LineSize, FinishNameBox))
		{
			FinishNameBox.VSplitMid(&Label, &Button);
			DoSettingsMenuLabel(SETTINGS_TCLIENT, m_TClientSettingsTab, m_TClientSettingsTab, nullptr, &Label, Localize("Finish Name:"), FontSize, TEXTALIGN_ML);
			static CLineInput s_FinishName(g_Config.m_QmFinishName, sizeof(g_Config.m_QmFinishName));
			ui_widget::InputField(TClientFinishNameTextInputCtx, &s_FinishName, Button, nullptr, EditBoxFontSize, nullptr, true);
		}
	}
	if(MeasureScope)
	{
		CSettingsContentLayoutCache Cache;
		return Cache.Resolve(vRows, Content.w, 0, {})->Height();
	}
	return Content.y - StartY;
}
