#ifndef GAME_EDITOR_EDITOR_TOOL_WHEEL_H
#define GAME_EDITOR_EDITOR_TOOL_WHEEL_H

#include "editor_workspace.h"

#include <game/client/QmUi/QmPieMenuGeometry.h>

namespace EditorWorkspace
{
	struct SWheel
	{
		static constexpr int COUNT = 8;
		static constexpr float STEP = 360.0f / COUNT;
		static constexpr float START = -90.0f - STEP / 2;
		static constexpr float SEAM = 1.6f;
		static constexpr int WAIT = -2;
		static constexpr int CANCEL = -1;

		bool m_Commands = false;
		bool m_Held = false;
		bool m_Moved = false;
		vec2 m_Origin{};
		int m_Pressed = WAIT;

		// 屏幕边缘只移动圆盘，不让唤出时的光标直接命中某个工具。
		static CUIRect Bounds(CUIRect Screen, vec2 Cursor)
		{
			const float Size = std::max(0.0f, std::min({12 * ROW, Screen.w - 2 * INSET, Screen.h - 2 * INSET}));
			if(Size <= 0)
				return {};
			return {std::clamp(Cursor.x - Size / 2, Screen.x + INSET, Screen.x + Screen.w - INSET - Size),
				std::clamp(Cursor.y - Size / 2, Screen.y + INSET, Screen.y + Screen.h - INSET - Size), Size, Size};
		}

		static float Outer(CUIRect Box) { return std::min(Box.w, Box.h) / 2 - GAP; }
		static float Inner(CUIRect Box) { return Outer(Box) * 0.38f; }
		static vec2 Direction(int Index)
		{
			const float Angle = (START + (Index + 0.5f) * STEP) * pi / 180.0f;
			return vec2(std::cos(Angle), std::sin(Angle));
		}

		int Hover(CUIRect Box, vec2 Cursor, float Pixel)
		{
			if(!m_Moved && length(Cursor - m_Origin) >= GAP)
				m_Moved = true;
			if(m_Held && !m_Moved)
				return CANCEL;
			vec2 Delta = Cursor - Box.Center();
			const float Radius = Outer(Box);
			// 按住键划向远处也可选中。鼠标点击模式只接收圆盘内部的点击。
			if(m_Held && length(Delta) > Radius - GAP)
				Delta = normalize(Delta) * (Radius - GAP);
			return qm_pie_menu_ui::HoveredSector(Delta, Inner(Box), Radius, START, COUNT, SEAM, Pixel);
		}

		int Decide(int Hovered, bool Cancel, bool Held, bool Clicked, bool Down)
		{
			if(Cancel)
				return CANCEL;
			if(Clicked)
				m_Pressed = Hovered;
			if(m_Pressed != WAIT)
			{
				if(Down)
					return WAIT;
				return m_Pressed == Hovered ? Hovered : CANCEL;
			}
			return m_Held && !Held ? Hovered : WAIT;
		}
	};
}

#endif
