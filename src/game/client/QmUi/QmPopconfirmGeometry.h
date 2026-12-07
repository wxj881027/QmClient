#ifndef GAME_CLIENT_QMUI_QMPOPCONFIRMGEOMETRY_H
#define GAME_CLIENT_QMUI_QMPOPCONFIRMGEOMETRY_H

#include "QmDialogLayout.h"

#include <algorithm>

// 气泡确认的定位规则：优先挂在触发控件下方（右缘对齐），下方放不下翻到上方，
// 最后整体夹紧到视口内。纯几何、不依赖渲染上下文，便于行为测试。
namespace qm_popconfirm_layout
{
	inline CUIRect ResolveRect(const CUIRect &Anchor, float Width, float Height, const CUIRect &Bounds)
	{
		const CUIRect Available = qm_dialog::InsetBounds(Bounds, ui_token::popconfirm::VIEWPORT_MARGIN);
		CUIRect Rect;
		Rect.w = std::clamp(Width, 0.0f, Available.w);
		Rect.h = std::clamp(Height, 0.0f, Available.h);
		Rect.x = Anchor.x + Anchor.w - Rect.w;
		Rect.y = Anchor.y + Anchor.h + ui_token::popconfirm::ANCHOR_GAP;
		if(Rect.y + Rect.h > Available.y + Available.h)
			Rect.y = Anchor.y - Rect.h - ui_token::popconfirm::ANCHOR_GAP;
		Rect.x = std::clamp(Rect.x, Available.x, Available.x + (Available.w - Rect.w));
		Rect.y = std::clamp(Rect.y, Available.y, Available.y + (Available.h - Rect.h));
		return Rect;
	}
} // namespace qm_popconfirm_layout

#endif // GAME_CLIENT_QMUI_QMPOPCONFIRMGEOMETRY_H
