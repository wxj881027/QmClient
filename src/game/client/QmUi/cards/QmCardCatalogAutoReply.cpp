#include "QmCardCatalog.h"

#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/shared/localization.h>

#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/SettingsRowReveal.h>
#include <game/client/QmUi/SettingsSearchReveal.h>
#include <game/client/QmUi/UiForms.h>
#include <game/client/QmUi/UiSurface.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/components/menus.h>
#include <game/client/gameclient.h>
#include <game/localization.h>

namespace
{
	void RenderAutoReplyToggle(CMenus *pMenus, const void *pId, const char *pTextId, const char *pText, int *pValue, CUIRect &Row, bool PrewarmOnly, const char *pTooltip = nullptr)
	{
		CMenus::SSettingsFlowToggleSpec Spec;
		Spec.m_Checked = *pValue != 0;
		Spec.m_pFlipValue = pValue;
		Spec.m_pConfigValue = pValue;
		Spec.m_pOverrideValue = pValue;
		Spec.m_pTooltip = pTooltip;
		Spec.m_ProcessInput = !PrewarmOnly;
		pMenus->DoSettingsFlowToggleRect(Row, CMenus::SETTINGS_QMCLIENT, CMenus::QMCLIENT_SETTINGS_TAB_SOCIAL, CMenus::QMCLIENT_SETTINGS_TAB_SOCIAL, pId, pTextId, pText, Spec);
	}
} // namespace

void CMenus::RenderQmFunctionAutoReplyContent(CUIRect &Content, bool PrewarmOnly)
{
	CSettingsContentLayoutFlow Flow(Content);
	const auto &Metrics = CurrentSettingsContentMetrics();
	const float RowGap = ui_token::settings::RowGap(Metrics.m_LineSpacing);
	const float SubRowGap = ui_token::settings::SubRowGap(Metrics.m_LineSpacing);
	IUiContext TextInputCtx = SettingsUiContext("settings_qmclient_auto_reply", Metrics.m_UiScale);
	CUIRect Row, LabelColumn, ControlColumn;
	const auto ReplyInput = [&](const char *pInputId, CLineInput &Reply, const char *pHint) {
		if(!Flow.Control(pInputId, Metrics.m_InputHeight, Row, SubRowGap))
			return;
		Reply.SetEmptyText(pHint);
		const bool Highlight = !m_MenuTextPlanCollecting && qm_settings_reveal::OnRow(pInputId, pHint, Row);
		ui_widget::InputField(TextInputCtx, &Reply, Row, nullptr, Metrics.m_BodySize, nullptr, true);
		if(Highlight)
			DrawRoundedSurface(Ui(), Row, ColorRGBA(), ResolveConfiguredAccentColor(), ui_token::radius::BASE, Ui()->PixelSize());
	};
	const auto StatusReply = [&](const char *pToggleId, const char *pInputId, const char *pLabel, int &Enabled, CLineInput &Reply, const char *pHint) {
		if(Flow.Control(pToggleId, Metrics.m_LineHeight, Row, RowGap))
			RenderAutoReplyToggle(this, &Enabled, pToggleId, pLabel, &Enabled, Row, PrewarmOnly);
		if(const auto ReplyRows = SettingsDependentRows::Reveal(pToggleId, this, Flow, Enabled))
			ReplyInput(pInputId, Reply, pHint);
	};
	static CLineInput s_MutedReply(g_Config.m_QmAutoReplyMutedMessage, sizeof(g_Config.m_QmAutoReplyMutedMessage));
	static CLineInput s_MinimizedReply(g_Config.m_QmAutoReplyMinimizedMessage, sizeof(g_Config.m_QmAutoReplyMinimizedMessage));
	StatusReply("tclient-auto-reply-muted", "tclient-auto-reply-muted-message", Localize("Automatically reply to muted players"), g_Config.m_QmAutoReplyMuted, s_MutedReply, Localize("I muted you"));
	StatusReply("tclient-auto-reply-minimized", "tclient-auto-reply-minimized-message", Localize("Automatically reply while the window is unfocused"), g_Config.m_QmAutoReplyMinimized, s_MinimizedReply, Localize("I am away from the game window"));

	if(Flow.Control("qm-qiafen-enabled", Metrics.m_LineHeight, Row, RowGap))
		RenderAutoReplyToggle(this, &g_Config.m_QmQiaFenEnabled, "qm-qiafen-enabled", Localize("Whisper the Qiafen inviter and append Qia to my name"), &g_Config.m_QmQiaFenEnabled, Row, PrewarmOnly,
			Localize("Matches public invitations only. After sending a whisper, the sending account adds Qia once if its name has room. Both accounts share a 600-second cooldown."));
	if(const auto QiaFenRows = SettingsDependentRows::Reveal("qm-qiafen-enabled", this, Flow, g_Config.m_QmQiaFenEnabled))
	{
		static CLineInput s_QiaFenReply(g_Config.m_QmQiaFenMessage, sizeof(g_Config.m_QmQiaFenMessage));
		ReplyInput("qm-qiafen-message", s_QiaFenReply, Localize("Qiafen whisper text"));
		if(Flow.Control("qm-qiafen-use-dummy", Metrics.m_LineHeight, Row, SubRowGap))
			RenderAutoReplyToggle(this, &g_Config.m_QmQiaFenUseDummy, "qm-qiafen-use-dummy", Localize("Reply with dummy"), &g_Config.m_QmQiaFenUseDummy, Row, PrewarmOnly);
	}

	if(Flow.Control("qm-auto-reply-cooldown", Metrics.m_LineHeight, Row, RowGap))
	{
		SplitSettingsControlRow(Row, Metrics, &LabelColumn, &ControlColumn);
		DoSettingsMenuLabel(SETTINGS_QMCLIENT, QMCLIENT_SETTINGS_TAB_SOCIAL, QMCLIENT_SETTINGS_TAB_SOCIAL, "qm-auto-reply-cooldown", &LabelColumn, Localize("Auto reply cooldown"), Metrics.m_BodySize, TEXTALIGN_ML, {}, (int)LabelColumn.w);
		static int s_QmAutoReplyCooldownInputId;
		RenderQmSettingsSliderWithValueInput(&s_QmAutoReplyCooldownInputId, ControlColumn, &g_Config.m_QmAutoReplyCooldown, 0, 30, "s", PrewarmOnly);
	}
}
