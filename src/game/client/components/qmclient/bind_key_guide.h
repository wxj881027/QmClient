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
		CUIRect m_Label{};

		bool Visible() const { return m_Anchor != m_Dock; }
	};

	// 标签避开投影后的键帽和直线。空间不足时只收起标签。
	inline CUIRect LayoutGuideLabel(const CUIRect &Safe, const CUIRect &Key, vec2 Start, vec2 Dock, bool ToSide, float TextWidth, float Scale)
	{
		using namespace ui_token::bind_studio;
		const float Gap = ui_token::spacing::XS * Scale;
		const float Height = GUIDE_LABEL_HEIGHT * Scale;
		const float Padding = GUIDE_LABEL_PADDING * Scale;
		const float MinWidth = 2.0f * Padding + Gap;
		const float Width = std::clamp(TextWidth + 2.0f * Padding, MinWidth, GUIDE_MAX_WIDTH * Scale);
		if(!ToSide)
		{
			// 浮窗在键帽上下时，标签放在连线较宽裕的一侧。
			const float Top = Start.y < Dock.y ? Safe.y : Dock.y + Gap;
			const float Bottom = Start.y < Dock.y ? Dock.y - Gap : Safe.y + Safe.h;
			const float Left = std::min(Key.x, Dock.x) - Gap;
			const float Right = std::max(Key.x + Key.w, Dock.x) + Gap;
			const float RoomLeft = Left - Safe.x;
			const float RoomRight = Safe.x + Safe.w - Right;
			const float W = std::min(Width, std::max(RoomLeft, RoomRight));
			if(W < MinWidth || Bottom - Height < Top)
				return {};
			const float Y = std::clamp((Start.y + Dock.y - Height) * 0.5f, Top, Bottom - Height);
			return {RoomRight >= RoomLeft ? Right : Left - W, Y, W, Height};
		}

		const bool FromLeft = Start.x < Dock.x;
		const float Left = FromLeft ? Safe.x : Dock.x + Gap;
		const float Right = FromLeft ? Dock.x - Gap : Safe.x + Safe.w;
		const float W = std::min(Width, Right - Left);
		if(W < MinWidth)
			return {};
		const float IdealX = FromLeft ? Key.x + Key.w + Gap : Key.x - Gap - W;
		const float X = std::clamp(IdealX, Left, std::max(Left, Right - W));
		// 只看标签横跨的那一段，斜连时文字也能贴近线条。
		const auto LineY = [&](float AtX) {
			const float T = std::clamp((AtX - Start.x) / (Dock.x - Start.x), 0.0f, 1.0f);
			return Start.y + T * (Dock.y - Start.y);
		};
		const float Y0 = LineY(X);
		const float Y1 = LineY(X + W);
		float Top = std::min(Y0, Y1);
		float Bottom = std::max(Y0, Y1);
		if(X < Key.x + Key.w && X + W > Key.x)
		{
			Top = std::min(Top, Key.y);
			Bottom = std::max(Bottom, Key.y + Key.h);
		}
		if(Top - Height - Gap >= Safe.y)
			return {X, Top - Height - Gap, W, Height};
		if(Bottom + Height + Gap <= Safe.y + Safe.h)
			return {X, Bottom + Gap, W, Height};
		return {};
	}

	// 锚点直接从键面投影，不能用投影包围盒的角，斜视下那个点会落到相邻的键上。
	inline SKeyGuide LayoutKeyGuide(const CUIRect &Canvas, const CUIRect &Panel, const SKeyboard2DCamera &Camera,
		const CUIRect &Key, float TextWidth, float Scale)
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

		// 取浮窗最近的直边，避开圆角。文本长度只影响标签，拖动时两端始终直连。
		const vec2 Start = Guide.m_Anchor;
		const float Right = Panel.x + Panel.w;
		const float Bottom = Panel.y + Panel.h;
		const float DistanceX = std::max(Panel.x - Start.x, Start.x - Right);
		const float DistanceY = std::max(Panel.y - Start.y, Start.y - Bottom);
		const bool ToSide = DistanceX >= DistanceY;
		if(ToSide)
			Guide.m_Dock = vec2(Start.x < Panel.x ? Panel.x : Right, std::clamp(Start.y, Panel.y + Inset, Bottom - Inset));
		else
			Guide.m_Dock = vec2(std::clamp(Start.x, Panel.x + Inset, Right - Inset), Start.y < Panel.y ? Panel.y : Bottom);
		Guide.m_Label = LayoutGuideLabel(Safe, Camera.Bounds(Key), Start, Guide.m_Dock, ToSide, TextWidth, Scale);
		return Guide;
	}
}

#endif
