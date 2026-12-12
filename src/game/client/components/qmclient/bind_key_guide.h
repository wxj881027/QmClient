#ifndef GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEY_GUIDE_H
#define GAME_CLIENT_COMPONENTS_QMCLIENT_BIND_KEY_GUIDE_H

#include "bind_keyboard_2d.h"

#include <algorithm>
#include <cmath>

namespace qm_bind_studio
{
	struct SKeyGuide
	{
		vec2 m_Anchor{};
		vec2 m_Bend{};
		vec2 m_Dock{};
		CUIRect m_Label{};

		bool Visible() const { return m_Label.w > 0.0f; }
	};

	// 锚点直接从键面投影，不能用投影包围盒的角，斜视下那个点会落到相邻的键上。
	inline SKeyGuide LayoutKeyGuide(const CUIRect &Canvas, const CUIRect &Panel, const SKeyboard2DCamera &Camera,
		const CUIRect &Key, float TextWidth, float Scale)
	{
		using namespace ui_token::bind_studio;
		const float Gap = 4.0f * Scale;
		const float Height = GUIDE_LABEL_HEIGHT * Scale;
		const float Lift = GUIDE_LIFT * Scale;
		const float Padding = GUIDE_LABEL_PADDING * Scale;
		const float Width = std::min(TextWidth + 2.0f * Padding, GUIDE_MAX_WIDTH * Scale);
		const float Inset = std::min(RADIUS_CARD, std::min(Panel.w, Panel.h) * 0.25f);
		if(Scale <= 0.0f || Key.w <= 0.0f || Key.h <= 0.0f || Panel.w <= 0.0f || Panel.h <= 0.0f ||
			Canvas.w < 2.0f * Padding + 4.0f * Gap || Canvas.h < 2.0f * (Height + 2.0f * Gap))
			return {};

		const vec2 Center = Camera.Project(Key.Center());
		const float Side = Center.x < Panel.Center().x ? 1.0f : -1.0f;
		const float Top = Panel.y + Inset;
		const float Bottom = Panel.y + Panel.h - Inset;
		const float Rise = Center.y - Top >= Lift ? -1.0f : 1.0f;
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

		const vec2 Start = Guide.m_Anchor;
		const float Right = Panel.x + Panel.w;
		if(Start.x >= Panel.x && Start.x <= Right)
		{
			// 拖到键的正上方或正下方时改接近边，文字沿水平段放在键旁边。
			const bool Above = Start.y < Panel.y;
			const float DockY = Above ? Panel.y : Panel.y + Panel.h;
			const float Available = Above ? DockY - Safe.y : Safe.y + Safe.h - DockY;
			if(Available < Height + Gap)
				return {};
			const bool ToRight = Start.x <= Panel.Center().x;
			const float DockX = ToRight ? Right - Inset : Panel.x + Inset;
			Guide.m_Bend = vec2(DockX, Start.y);
			Guide.m_Dock = vec2(DockX, DockY);
			const float W = std::min(Width, std::abs(DockX - Start.x) - 2.0f * Gap);
			if(W < 2.0f * Padding + Gap)
				return {};
			const float Y = Above ? std::max(Safe.y, Start.y - Height - Gap) :
						std::min(Safe.y + Safe.h - Height, Start.y + Gap);
			Guide.m_Label = {ToRight ? Start.x + Gap : Start.x - W - Gap, Y, W, Height};
			return Guide;
		}

		const bool FromLeft = Start.x < Panel.x;
		const float DockX = FromLeft ? Panel.x : Right;
		const float MinX = FromLeft ? Safe.x : DockX + Gap;
		const float MaxX = FromLeft ? DockX - Gap : Safe.x + Safe.w;
		const float W = std::min(Width, MaxX - MinX);
		if(W < 2.0f * Padding + Gap)
			return {};

		// 靠近顶栏时向下折。短距离允许折点向外让出文字宽度，长命令只在标签内省略。
		const bool Up = Start.y - Lift >= Top;
		const float Y = std::clamp(Start.y + (Up ? -Lift : Lift), Top, Bottom);
		const float IdealX = FromLeft ? Start.x + Lift + Gap : Start.x - Lift - Gap - W;
		const float X = std::clamp(IdealX, MinX, MaxX - W);
		const float BendX = FromLeft ? std::max(Safe.x, X - Gap) : std::min(Safe.x + Safe.w, X + W + Gap);
		Guide.m_Bend = vec2(BendX, Y);
		Guide.m_Dock = vec2(DockX, Y);
		Guide.m_Label = {X, std::clamp(Up ? Y - Height - Gap : Y + Gap, Safe.y, Safe.y + Safe.h - Height), W, Height};
		return Guide;
	}
}

#endif
