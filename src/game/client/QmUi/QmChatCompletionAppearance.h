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
	// 补全面板与聊天行菜单共用动态岛背景色/不透明度，避免两个 HUD 出现两套底色；
	// 静态描边由各 HUD 外层通过 ResolveUiStaticBorder 过滤，内部分隔线仍用 token 本身。
	Theme.m_PanelBg = ResolveConfiguredHudIslandBackground();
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
