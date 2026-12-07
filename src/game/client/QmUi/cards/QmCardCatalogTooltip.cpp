#include "QmCardCatalogInternal.h"

#include <engine/shared/config.h>
#include <engine/textrender.h>

#include <game/client/QmUi/SettingsContentLayout.h>
#include <game/client/QmUi/SettingsPageLayout.h>
#include <game/client/QmUi/SettingsRowReveal.h>
#include <game/client/QmUi/UiButtons.h>
#include <game/client/QmUi/UiTheme.h>
#include <game/client/components/menus.h>
#include <game/client/gameclient.h>
#include <game/client/ui.h>
#include <game/localization.h>

#include <algorithm>

void CMenus::RenderQmTooltipSettings(CSettingsContentLayoutFlow &Flow, const SSettingsContentMetrics &Metrics)
{
	const bool ReadOnly = !Flow.Input() || Ui()->RenderOnly();
	DoSettingsSectionHeading(Ui(), Flow, "tooltip-heading", Localize("Tooltips"), Metrics);
	CUIRect Row, Label, Control;
	const float PreviewFontSize = static_cast<float>(g_Config.m_QmTooltipFontSize);
	if(Flow.Control("tooltip-animation", Metrics.m_LineHeight, Row, ui_token::settings::RowGap(Metrics.m_LineSpacing)))
		RenderQmFunctionCheckbox(&g_Config.m_QmTooltipAnimation, "Tooltip bounce animation", Localize("Tooltip bounce animation"), &g_Config.m_QmTooltipAnimation, &Row, ReadOnly);
	if(Flow.Control("tooltip-preview", std::max(Metrics.m_LineHeight, PreviewFontSize + Metrics.m_LineSpacing * 2.0f), Row, ui_token::settings::RowGap(Metrics.m_LineSpacing)))
	{
		const SUiTheme Theme = ResolveConfiguredSecondaryPanelTheme();
		Row.Draw(Theme.m_Surface, IGraphics::CORNER_ALL, ui_token::tooltip::RADIUS * Metrics.m_UiScale);
		const ColorRGBA PreviousColor = TextRender()->GetTextColor();
		TextRender()->TextColor(Theme.m_TextBody);
		Row.HMargin(std::min(ui_token::spacing::XS * Metrics.m_UiScale, Row.w / 2.0f), &Row);
		const SLabelProperties Props{.m_MaxWidth = Row.w, .m_DisallowNewline = true, .m_EllipsisAtEnd = true};
		Ui()->DoLabel(&Row, Localize("Tooltip preview"), PreviewFontSize, TEXTALIGN_MC, Props);
		TextRender()->TextColor(PreviousColor);
	}

	if(Flow.Control("tooltip-font-size", Metrics.m_LineHeight, Row, ui_token::settings::RowGap(Metrics.m_LineSpacing)))
	{
		SplitSettingsControlRow(Row, Metrics, &Label, &Control);
		const SLabelProperties Props{.m_MaxWidth = Label.w, .m_DisallowNewline = true, .m_EllipsisAtEnd = true};
		DoSettingsMenuLabel(SETTINGS_GRAPHICS, GRAPHICS_TAB_VISUAL, GRAPHICS_TAB_VISUAL, "tooltip-font-size", &Label, Localize("Tooltip font size"), Metrics.m_BodySize, TEXTALIGN_ML, Props);
		static int s_FontSize;
		GameClient()->m_Tooltips.DoSettingsToolTipForConfig(&s_FontSize, &Row, &g_Config.m_QmTooltipFontSize, &Label);
		RenderQmSettingsSliderWithValueInput(&s_FontSize, Control, &g_Config.m_QmTooltipFontSize, 10, 24, "", ReadOnly);
	}
	static CButtonContainer s_Reset;
	if(Flow.Control("tooltip-reset", Metrics.m_LineHeight, Row, ui_token::settings::ActionGap(Metrics.m_LineSpacing)) && ui_widget::SecondaryButton(SettingsUiContext("settings_tooltip", Metrics.m_UiScale), &s_Reset, Localize("Reset tooltip appearance"), Row, ReadOnly) && !ReadOnly)
	{
		g_Config.m_QmTooltipFontSize = DefaultConfig::QmTooltipFontSize;
		g_Config.m_QmTooltipAnimation = DefaultConfig::QmTooltipAnimation;
	}
}
