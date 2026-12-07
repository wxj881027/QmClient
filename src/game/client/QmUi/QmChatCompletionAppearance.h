#ifndef GAME_CLIENT_QMUI_QMCHATCOMPLETIONAPPEARANCE_H
#define GAME_CLIENT_QMUI_QMCHATCOMPLETIONAPPEARANCE_H

#include "QmTheme.h"
#include "UiTheme.h"

struct SQmChatCompletionAppearance
{
	ColorRGBA m_Background;
	float m_BackgroundOpacity;
	qm_theme::SImeTheme m_Theme;
};

inline SQmChatCompletionAppearance QmChatCompletionAppearance()
{
	auto Theme = qm_theme::ImeTheme(true);
	Theme.m_PanelBg = ui_token::chat::completion::PANEL_BG;
	Theme.m_PanelBorder = ui_token::chat::completion::PANEL_BORDER;
	Theme.m_PanelShadow = ui_token::chat::completion::PANEL_SHADOW;
	Theme.m_Text = ui_token::chat::completion::TEXT;
	Theme.m_TextMuted = ui_token::chat::completion::TEXT_MUTED;
	Theme.m_TextSelected = ui_token::chat::completion::TEXT_SELECTED;
	// 选中底跟全局强调色走，与控制台命令语法色解耦；22% 与设置页选中行同档。
	Theme.m_SelectedBg = ResolveConfiguredAccentColor().WithAlpha(0.22f);
	return {Theme.m_PanelBg, Theme.m_PanelBg.a, Theme};
}

#endif
