#ifndef GAME_CLIENT_QMUI_QMISLANDMESSAGE_H
#define GAME_CLIENT_QMUI_QMISLANDMESSAGE_H

#include <game/client/components/qmclient/island_messages/message_state.h>
#include <game/client/ui_rect.h>

#include <algorithm>

class CUi;
class IGraphics;
class ITextRender;

// 在歌词和练习提示之后排布。靠近下边缘时优先放到整组岛的上面。
inline CUIRect QmIslandMessagePanel(const CUIRect &Anchor, float GroupTop, float ScreenWidth, float ScreenHeight, float ContentWidth)
{
	constexpr float Gap = 3.5f;
	const float Margin = std::clamp(ScreenWidth * 0.5f, 0.0f, 4.0f);
	const float Width = std::min(std::max(0.0f, ScreenWidth - Margin * 2.0f), std::clamp(ContentWidth, 54.0f, 205.0f));
	const float Height = std::clamp(ScreenHeight, 0.0f, 11.2f);
	const float X = std::clamp(Anchor.x + (Anchor.w - Width) * 0.5f, Margin, std::max(Margin, ScreenWidth - Margin - Width));
	const float Below = Anchor.y + Anchor.h + Gap;
	const float Above = GroupTop - Height - Gap;
	const float Y = Below + Height > ScreenHeight && Above >= 0.0f ? Above : Below;
	return {X, std::clamp(Y, 0.0f, std::max(0.0f, ScreenHeight - Height)), Width, Height};
}

void QmRenderIslandMessage(IGraphics &Graphics, ITextRender &TextRender, CUi &Ui, const CUIRect &Anchor,
	float GroupTop, float ScreenWidth, float ScreenHeight, const QmIslandMessages::SMessage &Message);

#endif
