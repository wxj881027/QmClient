#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEY_GUIDE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEY_GUIDE_H

#include "bind_keyboard_2d.h"

#include <algorithm>

namespace qm_bind_studio
{
	struct SKeyGuide
	{
		vec2 m_Anchor{};
		vec2 m_Dock{};

		bool Visible() const { return m_Anchor != m_Dock; }
	};

	// 锚点直接从键面投影，不能用投影包围盒的角，斜视下那个点会落到相邻的键上。
	inline SKeyGuide LayoutKeyGuide(const CUIRect &Canvas, const CUIRect &Panel, const SKeyboard2DCamera &Camera,
		const CUIRect &Key, float Scale)
	{
		using namespace ui_token::bind_studio;
		const float Gap = ui_token::spacing::XS * Scale;
		const float Inset = std::min(RADIUS_CARD, std::min(Panel.w, Panel.h) * 0.25f);
		if(Scale <= 0.0f || Key.w <= 0.0f || Key.h <= 0.0f || Panel.w <= 0.0f || Panel.h <= 0.0f ||
			Canvas.w <= 2.0f * Gap || Canvas.h <= 2.0f * Gap)
			return {};

		const vec2 Center = Camera.Project(Key.Center());
		const float Side = Center.x < Panel.Center().x ? 1.0f : -1.0f;
		const float Rise = Center.y < Panel.y + Inset ? 1.0f : -1.0f;
		const CUIRect Safe = PadRect(Canvas, -Gap, -Gap);
		SKeyGuide Guide;
		bool Found = false;
		// 长键可能只露出一端，浮窗也可能盖住首选的落点。
		for(const float X : {Side, -Side, 0.0f})
		{
			for(const float Y : {Rise, -Rise})
			{
				const vec2 Point = Camera.Project(Key.Center() + vec2(X * Key.w * 0.34f, Y * Key.h * 0.28f));
				if(PointInRect(Safe, Point.x, Point.y) && !PointInRect(Panel, Point.x, Point.y))
				{
					Guide.m_Anchor = Point;
					Found = true;
					break;
				}
			}
			if(Found)
				break;
		}
		if(!Found)
			return {};

		// 取浮窗最近的直边，避开圆角。
		const vec2 Start = Guide.m_Anchor;
		const float Right = Panel.x + Panel.w;
		const float Bottom = Panel.y + Panel.h;
		const float DistanceX = std::max(Panel.x - Start.x, Start.x - Right);
		const float DistanceY = std::max(Panel.y - Start.y, Start.y - Bottom);
		if(DistanceX >= DistanceY)
			Guide.m_Dock = vec2(Start.x < Panel.x ? Panel.x : Right, std::clamp(Start.y, Panel.y + Inset, Bottom - Inset));
		else
			Guide.m_Dock = vec2(std::clamp(Start.x, Panel.x + Inset, Right - Inset), Start.y < Panel.y ? Panel.y : Bottom);
		return Guide;
	}
}

#endif
