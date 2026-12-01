#ifndef GAME_CLIENT_QMUI_QMCHATCOMPLETIONAPPEARANCE_H
#define GAME_CLIENT_QMUI_QMCHATCOMPLETIONAPPEARANCE_H

#include "QmTheme.h"

#include <game/client/components/qmclient/console_appearance.h>

struct SQmChatCompletionAppearance
{
	ColorRGBA m_Background;
	float m_BackgroundOpacity;
	qm_theme::SImeTheme m_Theme;
};

inline SQmChatCompletionAppearance QmChatCompletionAppearance(const CConfig &Config)
{
	const auto Palette = QmConsoleAppearance::Palette(Config);
	auto Theme = qm_theme::ImeTheme(true);
	Theme.m_PanelBg = Palette.m_aColors[QmConsoleAppearance::BACKGROUND];
	Theme.m_PanelBorder = Palette.m_Border;
	Theme.m_PanelShadow = Palette.m_Shadow;
	Theme.m_Text = Palette.m_aColors[QmConsoleAppearance::TEXT];
	Theme.m_TextMuted = Palette.m_MutedText;
	Theme.m_TextSelected = Palette.m_aColors[QmConsoleAppearance::COMMAND];
	Theme.m_SelectedBg = Theme.m_TextSelected.WithAlpha(0.20f);
	return {Theme.m_PanelBg, Theme.m_PanelBg.a, Theme};
}

#endif
