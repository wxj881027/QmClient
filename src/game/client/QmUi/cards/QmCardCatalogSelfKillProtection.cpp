#include "QmCardCatalogInternal.h"

#include <base/system.h>

#include <engine/shared/config.h>
#include <engine/shared/localization.h>
#include <engine/textrender.h>

#include <game/client/QmUi/QmCardRegistry.h>
#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/UiTextRenderState.h>
#include <game/client/QmUi/UiTokens.h>
#include <game/client/components/menus.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

// 自杀保护独立卡片（qm:self_kill_protection）：开关 + 整体切换键 + 模式 + 绑定行 + 自动开启延迟。
// 状态本体是 qm_self_kill_enabled（默认关闭），可用卡内开关或绑定命令
// qm_self_kill_off / qm_self_kill_on 手动切换（带 Echo 回显）。
// 模式只在保护开启后出现；模式自己的参数（Block 的按键行、Triple 的窗口）跟在同一层缩进里（不再叠加第二层 TAB）。
// 自动开启是可选项：默认 0 分钟 = 永不自动开启，只有玩家显式设了分钟数，
// 才会在进图后到点自动拦截；自动开启在保护关闭时仍然可见，方便预先配置。
// 本卡只负责渲染，不含决策逻辑。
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
	// 开关显示的是"现在是否真的在拦"，而不只是配置里的默认值：
	// 自动开启把保护打开之后，卡片必须同步显示成勾选状态，否则玩家会以为它没生效。
	static const void *s_EnabledCheckboxId = &s_EnabledCheckboxId;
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
			Changed = RenderQmFunctionCheckbox(s_EnabledCheckboxId, "self-kill-protection-enabled", Localize("Enable self-kill protection"), &g_Config.m_QmSelfKillEnabled, &Row, PrewarmOnly);
			Enabled = g_Config.m_QmSelfKillEnabled != 0;
		}
		if(Changed)
			GameClient()->SetQmSelfKillProtection(Enabled, false);
	}

	// 模式是启用开关的从属行：保护关闭时不存在，开启后只缩进一层。
	// 模式自己的参数走互斥分支，分支缩进为 0，视觉上与模式行同缩进，不出现第二层 TAB。
	const bool ProtectionEnabled = GameClient()->m_QmSelfKillProtection.Enabled();
	if(const auto ModeRows = SettingsDependentRows::Reveal("self-kill-protection-mode", this, Flow, ProtectionEnabled))
	{
		CUIRect ModeRow;
		if(Flow.Control("self-kill-protection-mode", LineHeight, ModeRow, ui_token::settings::SubRowGap(LineSpacing)))
		{
			CUIRect ModeLabel, ModeSegments;
			SplitSettingsControlRow(ModeRow, CurrentSettingsContentMetrics(), &ModeLabel, &ModeSegments, ESettingsControlWidth::LONG_CHOICE);
			DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, "self-kill-protection-mode", &ModeLabel, Localize("Protection mode"), BodySize, TEXTALIGN_ML, {}, (int)ModeLabel.w);
			static CButtonContainer s_aModeButtons[2];
			const char *apModeLabels[] = {
				Localize("Block", "Self-kill protection"),
				Localize("Triple press", "Self-kill protection"),
			};
			const int CurrentMode = g_Config.m_QmSelfKillMode == static_cast<int>(EQmSelfKillMode::TRIPLE_PRESS) ? static_cast<int>(EQmSelfKillMode::TRIPLE_PRESS) : static_cast<int>(EQmSelfKillMode::BLOCK);
			const int NewMode = DoSegmentedChoice(s_aModeButtons, apModeLabels, 2, CurrentMode, ModeSegments, ui_token::radius::BASE, nullptr, BodySize, &g_Config.m_QmSelfKillMode);
			if(NewMode >= 0 && NewMode != CurrentMode && Flow.Input() && !PrewarmOnly && !Ui()->RenderOnly())
				g_Config.m_QmSelfKillMode = NewMode;
		}

		// 模式参数：每种模式各是一组从属行，切换胶囊时用与其它从属行相同的弹簧展开/折叠。
		// 缩进显式覆盖为 0：参数与模式行同层，不再叠加第二层 TAB。
		Flow.Space(ui_token::settings::SubRowGap(LineSpacing));
		const int CurrentMode = g_Config.m_QmSelfKillMode == static_cast<int>(EQmSelfKillMode::TRIPLE_PRESS) ? static_cast<int>(EQmSelfKillMode::TRIPLE_PRESS) : static_cast<int>(EQmSelfKillMode::BLOCK);
		const bool BlockMode = CurrentMode == static_cast<int>(EQmSelfKillMode::BLOCK);
		const auto *pRuntime = GameClient()->UiRuntimeV2();
		const SSettingsContentMetrics ModeMetrics = CurrentSettingsContentMetrics();
		const float ModeRevealDt = Ui()->RenderOnly() ? 0.0f : pRuntime->FrameDt();
		const uint64_t ModeRevealFrame = pRuntime->FrameClock().m_FrameId;
		if(const auto BlockRows = SettingsDependentRows::Reveal("self-kill-protection-block-rows", Ui(), Flow, BlockMode, ModeRevealDt, g_Config.m_QmUiMotionLevel, ModeMetrics.m_UiScale, ModeRevealFrame, 0.0f))
		{
			Flow.Text("self-kill-protection-block-hint", Localize("K and kill stay ignored until you press the \"Self-kill on\" key.", "Self-kill protection"), 0.0f, HintSize, ui_token::settings::SubRowGap(LineSpacing), MeasureHint, DrawHint);
			static CButtonContainer s_ReaderButtonSelfKillOff, s_ClearButtonSelfKillOff;
			static CButtonContainer s_ReaderButtonSelfKillOn, s_ClearButtonSelfKillOn;
			// 命令的开关指保护状态，按键行写的是客户端自杀是否可用。
			if(Flow.Control("self-kill-protection-bind-on", LineHeight, Row))
				RenderQmHudKeyBindRow(Row, s_ReaderButtonSelfKillOn, s_ClearButtonSelfKillOn, Localize("Self-kill off"), "qm_self_kill_on", LineHeight, BodySize, 0.0f, LabelWidth);
			if(Flow.Control("self-kill-protection-bind-off", LineHeight, Row, ui_token::settings::SubRowGap(LineSpacing)))
				RenderQmHudKeyBindRow(Row, s_ReaderButtonSelfKillOff, s_ClearButtonSelfKillOff, Localize("Self-kill on"), "qm_self_kill_off", LineHeight, BodySize, 0.0f, LabelWidth);
		}
		if(const auto TripleRows = SettingsDependentRows::Reveal("self-kill-protection-triple-rows", Ui(), Flow, !BlockMode, ModeRevealDt, g_Config.m_QmUiMotionLevel, ModeMetrics.m_UiScale, ModeRevealFrame, 0.0f))
		{
			static int s_TripleWindowInputId;
			if(Flow.Control("self-kill-protection-triple-window", LineHeight, Row))
			{
				SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
				DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, "self-kill-protection-triple-window", &LabelColumn, Localize("Press window"), BodySize, TEXTALIGN_ML, {}, (int)LabelColumn.w);
				GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&s_TripleWindowInputId, &Row, &g_Config.m_QmSelfKillTripleWindow, &LabelColumn);
				RenderQmSettingsSliderWithValueInput(&s_TripleWindowInputId, ControlColumn, &g_Config.m_QmSelfKillTripleWindow, 1, 5, "s", PrewarmOnly);
			}
			Flow.Text("self-kill-protection-triple-hint", Localize("Press kill 3 times within the window to confirm; the count resets when the window expires.", "Self-kill protection"), 0.0f, HintSize, 0.0f, MeasureHint, DrawHint);
		}
	}

	// 与顶部开关并列的整体切换键：两种模式下都能用，保护关闭时也可先绑定。
	static CButtonContainer s_ReaderButtonToggle, s_ClearButtonToggle;
	if(Flow.Control("self-kill-protection-toggle-key", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
		RenderQmHudKeyBindRow(Row, s_ReaderButtonToggle, s_ClearButtonToggle, Localize("Toggle: Self-kill protection", "Self-kill protection"), "qm_self_kill_toggle", LineHeight, BodySize, 0.0f, LabelWidth);

	// 自动开启：0 = 永不自动开启（默认），大于 0 表示进图后第几分钟自动拦下 K 键。
	// 与其它卡的数值行同一套标签 + 滑杆 + 数值输入布局。
	static int s_AutoDelayInputId;
	if(Flow.Control("self-kill-protection-auto-delay", LineHeight, Row, ui_token::settings::RowGap(LineSpacing)))
	{
		SplitSettingsControlRow(Row, CurrentSettingsContentMetrics(), &LabelColumn, &ControlColumn);
		DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_GAMEPLAY, QMCLIENT_SETTINGS_TAB_GAMEPLAY, "self-kill-protection-auto-delay", &LabelColumn, Localize("Auto-enable after"), BodySize, TEXTALIGN_ML, {}, (int)LabelColumn.w);
		GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&s_AutoDelayInputId, &Row, &g_Config.m_QmSelfKillAutoDelay, &LabelColumn);
		RenderQmSettingsSliderWithValueInput(&s_AutoDelayInputId, ControlColumn, &g_Config.m_QmSelfKillAutoDelay, 0, 60, "min", PrewarmOnly);
	}
	Flow.Space(ui_token::settings::RowGap(LineSpacing));

	Flow.Text("self-kill-protection-auto-delay-hint", Localize("0 = never"), 0.0f, HintSize, ui_token::settings::RowGap(LineSpacing), MeasureHint, DrawHint);
	Flow.Text("self-kill-protection-hint", Localize("Only client-initiated K / kill is affected; server commands and map deaths are not.", "Self-kill protection"), 0.0f, HintSize, 0.0f, MeasureHint, DrawHint);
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
