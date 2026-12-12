#ifndef GAME_CLIENT_QMUI_QMISLANDMESSAGE_H
#define GAME_CLIENT_QMUI_QMISLANDMESSAGE_H

#include <game/client/components/qmclient/island_messages/message_state.h>
#include <game/client/ui_rect.h>

#include <algorithm>

class CQmBadgeGeometry;
class CUi;
class IGraphics;
class ITextRender;

// 下方空间不足时放到整组岛上方，避免后续练习提示盖住消息。
inline float QmIslandAttachmentY(const CUIRect &Group, float Height, float ScreenHeight)
{
	constexpr float Gap = 3.5f;
	const float Below = Group.y + Group.h + Gap;
	const float Above = Group.y - Height - Gap;
	const float Y = Below + Height > ScreenHeight && Above >= 0.0f ? Above : Below;
	return std::clamp(Y, 0.0f, std::max(0.0f, ScreenHeight - Height));
}

// 使用主岛经过 HUD 编辑器变换后的实际边界，不受歌词宽度设置和正文长度影响。
inline CUIRect QmIslandMessagePanel(const CUIRect &Main, float ScreenHeight)
{
	const float Height = std::clamp(ScreenHeight, 0.0f, 11.2f);
	return {Main.x, QmIslandAttachmentY(Main, Height, ScreenHeight), std::max(0.0f, Main.w), Height};
}

inline CUIRect QmIslandPracticeAnchor(const CUIRect &Main, const CUIRect &Attached)
{
	const float Top = std::min(Main.y, Attached.y);
	const float Bottom = std::max(Main.y + Main.h, Attached.y + Attached.h);
	return {Attached.x, Top, Attached.w, Bottom - Top};
}

void QmRenderIslandMessage(IGraphics &Graphics, ITextRender &TextRender, CUi &Ui, CUIRect Panel,
	bool Above, const QmIslandMessages::SMessage &Message, const CQmBadgeGeometry &QqIcon);

#endif
