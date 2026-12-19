#ifndef GAME_CLIENT_QMUI_QMCHATLINEMENULAYOUT_H
#define GAME_CLIENT_QMUI_QMCHATLINEMENULAYOUT_H

#include "UiSurface.h"
#include "UiTheme.h"
#include "UiTokens.h"

#include <game/client/ui.h>

#include <algorithm>
#include <array>

namespace qm_chat_line_menu
{
	enum EEntry
	{
		COPY,
		ADD_ONE,
		REPLY,
		WHISPER,
		SPECTATE,
		MUTE_PLAYER,
		ADD_BLOCKED_WORD,
		COPY_NAME,
		NUM_ENTRIES,
	};

	constexpr float WIDTH = 200.0f;
	constexpr float CONTENT_INSET = ui_token::spacing::SM;
	constexpr float SCREEN_MARGIN = 5.0f;
	constexpr float HEADER_HEIGHT = 34.0f;
	constexpr float BUTTON_HEIGHT = 23.0f;
	constexpr float BUTTON_SPACING = 1.0f;
	constexpr float DIVIDER_HEIGHT = ui_token::spacing::XS;
	constexpr float DIVIDER_SPACING = DIVIDER_HEIGHT + 2.0f * BUTTON_SPACING;
	constexpr float HEIGHT = 2.0f * CONTENT_INSET + HEADER_HEIGHT + 2.0f * DIVIDER_SPACING +
				 static_cast<float>(NUM_ENTRIES) * BUTTON_HEIGHT + (NUM_ENTRIES - 2) * BUTTON_SPACING;

	inline SPopupMenuProperties PopupProperties(ColorRGBA Background)
	{
		SPopupMenuProperties Props;
		// 底板由调用点传入动态岛背景色与不透明度，菜单不再自行混合弹层主题色。
		Props.m_BackgroundColor = Background;
		Props.m_BorderColor = ui_token::chat::completion::PANEL_BORDER;
		Props.m_CornerRadius = ui_token::radius::CARD;
		// 静态描边跟随全局边框模式：默认无边框，边框模式恢复与补全 HUD 同一档描边。
		Props.m_Borderless = !UiStaticBordersEnabled();
		Props.m_ContentInset = CONTENT_INSET;
		Props.m_AutoReposition = false;
		return Props;
	}

	inline bool DrawEntryHighlight(CUi &Ui, const CUIRect &Button, bool Interactive, ColorRGBA Highlight)
	{
		if(!Interactive || !Ui.VisualMouseHovered(&Button))
			return false;
		DrawRoundedSurface(&Ui, Button, Ui.ScaleControlAlpha(Highlight), ui_token::color::COLOR_TRANSPARENT, ui_token::list::RowRadius(Button.h));
		return true;
	}

	struct SLayout
	{
		CUIRect m_Header;
		CUIRect m_HeaderDivider;
		CUIRect m_GroupDivider;
		std::array<CUIRect, NUM_ENTRIES> m_aButtons;
	};

	inline SLayout LayoutContent(CUIRect View)
	{
		SLayout Layout;
		View.HSplitTop(HEADER_HEIGHT, &Layout.m_Header, &View);
		for(int Entry = 0; Entry < NUM_ENTRIES; ++Entry)
		{
			if(Entry == COPY || Entry == MUTE_PLAYER)
			{
				CUIRect &Divider = Entry == COPY ? Layout.m_HeaderDivider : Layout.m_GroupDivider;
				View.HSplitTop(DIVIDER_SPACING, &Divider, &View);
				Divider.HMargin(BUTTON_SPACING, &Divider);
			}
			else
				View.HSplitTop(BUTTON_SPACING, nullptr, &View);
			View.HSplitTop(BUTTON_HEIGHT, &Layout.m_aButtons[Entry], &View);
		}
		return Layout;
	}

	inline CUIRect PopupRect(vec2 MousePos, const CUIRect &Screen)
	{
		CUIRect Rect{MousePos.x, MousePos.y, WIDTH, HEIGHT};
		const float MinX = Screen.x + SCREEN_MARGIN;
		const float MinY = Screen.y + SCREEN_MARGIN;
		const float MaxX = std::max(MinX, Screen.x + Screen.w - SCREEN_MARGIN - Rect.w);
		const float MaxY = std::max(MinY, Screen.y + Screen.h - SCREEN_MARGIN - Rect.h);
		// 沿用靠边时向左、向上展开，再限制外框位置，四边均保留留白。
		if(Rect.x > MaxX)
			Rect.x -= Rect.w;
		if(Rect.y > MaxY)
			Rect.y -= Rect.h;
		Rect.x = std::clamp(Rect.x, MinX, MaxX);
		Rect.y = std::clamp(Rect.y, MinY, MaxY);
		return Rect;
	}
}

#endif
