#include "QmCardCatalogInternal.h"

#include <base/system.h>

#include <engine/shared/config.h>
#include <engine/shared/localization.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/SettingsRow.h>
#include <game/client/QmUi/SettingsRowControl.h>
#include <game/client/QmUi/SettingsRowReveal.h>
#include <game/client/QmUi/UiTextRenderState.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/menus.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

// 自动开启只改运行态；卡片显示当前开关状态，并保留玩家保存的默认值。
void CMenus::RenderQmSelfKillProtectionContent(CUIRect &Content, float LineHeight, float BodySize, float LineSpacing, float LabelWidth, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	CUIRect Row, LabelColumn, ControlColumn;
	const float HintSize = CurrentSettingsContentMetrics().m_SmallSize;
	const auto MeasureHint = [this](const char *pText, float Width, float FontSize) {
		return TextRender()->TextBoundingBox(FontSize, pText, -1, Width).m_H + FontSize * 0.25f;
	};
	const auto DrawHint = [this, HintSize](const CUIRect &Hint, const char *pText) {
		SLabelProperties Props;
		Props.m_MaxWidth = Hint.w;
		Props.m_EnableWidthCheck = false;
		ITextRender &Text = *TextRender();
		const CUiScopedTextRenderState TextState(Text);
		Text.TextColor(ui_token::color::TEXT_TIP);
		Ui()->DoLabel(&Hint, pText, HintSize, TEXTALIGN_ML, Props);
	};

	// 卡内直接提供开关与两行绑定控件，交互与绑定卡/功能卡键位行一致（点击改键、Esc 取消、垃圾桶清除）。
	// 自动开启后显示为勾选。过起点之前，开启的保护暂不拦截。
	static const void *s_EnabledToggleId = &s_EnabledToggleId;
	if(Flow.Control("self-kill-protection-enabled", LineHeight, Row))
	{
		bool Changed;
		bool Enabled;
		{
			// 控件用配置地址解析提示。即使渲染提前退出，也要恢复玩家保存的默认值。
			struct SRestoreDefault
			{
				int m_Value = g_Config.m_QmSelfKillEnabled;
				~SRestoreDefault() { g_Config.m_QmSelfKillEnabled = m_Value; }
			} RestoreDefault;
			g_Config.m_QmSelfKillEnabled = GameClient()->m_QmSelfKillProtection.Enabled() ? 1 : 0;
			CMenus::SSettingsFlowToggleSpec Spec;
			Spec.m_Checked = g_Config.m_QmSelfKillEnabled != 0;
			Spec.m_pFlipValue = &g_Config.m_QmSelfKillEnabled;
			Spec.m_pConfigValue = &g_Config.m_QmSelfKillEnabled;
			Spec.m_pOverrideValue = &g_Config.m_QmSelfKillEnabled;
			Spec.m_ProcessInput = !Ui()->MeasurementOnly() && (!PrewarmOnly || Ui()->BackgroundRender());
			Changed = DoSettingsFlowToggleRect(Row, SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, s_EnabledToggleId, "self-kill-protection-enabled", Localize("Enable self-kill protection"), Spec);
			Enabled = g_Config.m_QmSelfKillEnabled != 0;
		}
		if(Changed)
			GameClient()->SetQmSelfKillProtection(Enabled, false);
	}

	if(const auto ModeRows = SettingsDependentRows::Reveal("self-kill-protection-mode-rows", this, Flow, GameClient()->m_QmSelfKillProtection.Enabled()))
	{
		{
			qm_settings_row::SSettingsControlRowOptions Options;
			Options.m_Height = LineHeight;
			Options.m_ControlWidth = ESettingsControlWidth::LONG_CHOICE;
			Options.m_Page = SETTINGS_QMCLIENT;
			Options.m_Tab = QMCLIENT_SETTINGS_TAB_GAMEPLAY;
			Options.m_Subtab = QMCLIENT_SETTINGS_TAB_GAMEPLAY;
			Options.m_pLabel = Localize("Protection mode");
			Options.m_LabelFontSize = BodySize;
			qm_settings_row::SettingsControlRow(this, Flow, "self-kill-protection-mode", CurrentSettingsContentMetrics(), Options, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
				static CButtonContainer s_aModeButtons[2];
				const char *apModes[] = {Localize("Block", "Self-kill protection"), Localize("Confirm with repeated presses")};
				const int CurrentMode = g_Config.m_QmSelfKillMode != 0;
				const int Selected = DoSegmentedChoice(s_aModeButtons, apModes, 2, CurrentMode, Declared.m_ControlRect, ui_token::radius::BASE, nullptr, BodySize, &g_Config.m_QmSelfKillMode);
				if(Selected >= 0 && Selected != CurrentMode && Flow.Input() && !PrewarmOnly && !Ui()->RenderOnly())
					g_Config.m_QmSelfKillMode = Selected;
			});
		}

		const bool BlockMode = g_Config.m_QmSelfKillMode == 0;
		if(const auto BlockRows = SettingsDependentRows::Reveal("self-kill-protection-block-rows", this, Flow, BlockMode))
		{
			static CButtonContainer s_ReaderButtonSelfKillOff, s_ClearButtonSelfKillOff;
			static CButtonContainer s_ReaderButtonSelfKillOn, s_ClearButtonSelfKillOn;
			qm_settings_row::SettingsCustomRow(Flow, "self-kill-protection-bind-on", LineHeight, qm_settings_row::AUTO_SPACING, [&](CUIRect BindRow) {
				RenderQmHudKeyBindRow(BindRow, s_ReaderButtonSelfKillOn, s_ClearButtonSelfKillOn, Localize("Protection on key"), "qm_self_kill_on", LineHeight, BodySize, 0.0f, LabelWidth);
			});
			qm_settings_row::SettingsCustomRow(Flow, "self-kill-protection-bind-off", LineHeight, qm_settings_row::AUTO_SPACING, [&](CUIRect BindRow) {
				RenderQmHudKeyBindRow(BindRow, s_ReaderButtonSelfKillOff, s_ClearButtonSelfKillOff, Localize("Protection off key"), "qm_self_kill_off", LineHeight, BodySize, 0.0f, LabelWidth);
			});
		}
		if(const auto CountRows = SettingsDependentRows::Reveal("self-kill-confirmation", this, Flow, !BlockMode))
		{
			qm_settings_row::SSettingsControlRowOptions Options;
			Options.m_Height = LineHeight;
			Options.m_Page = SETTINGS_QMCLIENT;
			Options.m_Tab = QMCLIENT_SETTINGS_TAB_GAMEPLAY;
			Options.m_Subtab = QMCLIENT_SETTINGS_TAB_GAMEPLAY;
			Options.m_pLabel = Localize("Presses to confirm");
			Options.m_LabelFontSize = BodySize;
			qm_settings_row::SettingsControlRow(this, Flow, "self-kill-press-count", CurrentSettingsContentMetrics(), Options, [&](const qm_settings_row::SSettingsControlRowResult &Declared) {
				GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&g_Config.m_QmSelfKillPressCount, &Declared.m_Row, &g_Config.m_QmSelfKillPressCount, &Declared.m_LabelRect);
				RenderQmSettingsSliderWithValueInput(&g_Config.m_QmSelfKillPressCount, Declared.m_ControlRect, &g_Config.m_QmSelfKillPressCount, 2, 10, "", PrewarmOnly);
			});
		}
	}

	static CButtonContainer s_ReaderButtonToggle, s_ClearButtonToggle;
	qm_settings_row::SettingsCustomRow(Flow, "self-kill-protection-toggle-key", LineHeight, qm_settings_row::AUTO_SPACING, [&](CUIRect BindRow) {
		RenderQmHudKeyBindRow(BindRow, s_ReaderButtonToggle, s_ClearButtonToggle, Localize("Toggle: Self-kill protection", "Self-kill protection"), "qm_self_kill_toggle", LineHeight, BodySize, 0.0f, LabelWidth);
	});

	// 自动开启：0 = 永不自动开启（默认），大于 0 表示进图后第几分钟自动拦下 K 键。
	// 与其它卡的数值行同一套标签 + 滑杆 + 数值输入布局。
	static int s_AutoDelayInputId;
	qm_settings_row::SettingsCustomRow(Flow, "self-kill-protection-auto-delay", LineHeight, qm_settings_row::AUTO_SPACING, [&](CUIRect AutoDelayRow) {
		SplitSettingsControlRow(AutoDelayRow, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
		const char *pHint = Localize("0 = never");
		const float HintWidth = std::min(LabelColumn.w * 0.35f, TextRender()->TextWidth(HintSize, pHint));
		CUIRect HintColumn;
		LabelColumn.VSplitRight(HintWidth + HintSize * 0.25f, &LabelColumn, &HintColumn);
		DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, "self-kill-protection-auto-delay", &LabelColumn, Localize("Auto-enable after joining"), BodySize, TEXTALIGN_ML, {}, (int)LabelColumn.w);
		if(Flow.Drawing())
			DoSettingsInlineHint(Ui(), "self-kill-protection-auto-delay", HintColumn, 0.0f, pHint, HintSize);
		GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&s_AutoDelayInputId, &AutoDelayRow, &g_Config.m_QmSelfKillAutoDelay, &LabelColumn);
		RenderQmSettingsSliderWithValueInput(&s_AutoDelayInputId, ControlColumn, &g_Config.m_QmSelfKillAutoDelay, 0, 60, "min", PrewarmOnly);
	});
	qm_settings_row::NoteRow(Flow, "self-kill-protection-hint", Localize("Protection only applies after crossing the start line. Fast practice still resets normally."), 0.0f, HintSize, MeasureHint, DrawHint);
}

namespace qm_card_catalog
{
	bool BuildSelfKillProtectionCard(const SQmCardBuildContext &Ctx, SSettingsCardDefinition &Out)
	{
		if(Ctx.m_pMenus == nullptr)
			return false;

		CMenus *pMenus = Ctx.m_pMenus;
		const float LineHeight = Ctx.m_Metrics.m_LineHeight;
		const float BodySize = Ctx.m_Metrics.m_BodySize;
		const float LineSpacing = Ctx.m_Metrics.m_LineSpacing;
		const float LabelWidth = Ctx.m_LabelWidth;
		const bool ReadOnly = Ctx.m_ReadOnly;
		const auto Render = [pMenus, LineHeight, BodySize, LineSpacing, LabelWidth](CUIRect &Content, const bool PrewarmOnly) {
			QmCardRenderHook::RenderQmSelfKillProtectionContent(pMenus, Content, LineHeight, BodySize, LineSpacing, LabelWidth, PrewarmOnly);
		};

		Out = {};
		Out.m_Spec = {"qm:self_kill_protection", Localize("Client-side self-kill protection"), qm_card_registry::ResolveLocalizedDescription("qm:self_kill_protection")};
		Out.m_Render = [Render, ReadOnly](CUIRect Content) { Render(Content, ReadOnly); };
		Out.m_RenderMeasured = [Render, ReadOnly](CUIRect &Content) { Render(Content, ReadOnly); };
		UseDeclaredModuleContent(Ctx, Out);
		return true;
	}
} // namespace qm_card_catalog
